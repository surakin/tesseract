//! Which MatrixRTC protocol a call speaks, chosen once before anything is
//! announced by the `strict_call_spec` setting, and never both:
//!
//! - **Spec** (MSC4143 / 4354 / 4195 / 4196): a sticky `m.rtc.member`, a token
//!   from our homeserver's `/rtc/livekit/get_token`, and the hashed LiveKit
//!   identity.
//! - **Legacy** (MSC3401): the `call.member` state event and the token service's
//!   `/sfu/get`.
//!
//! Legacy is the default; with the setting on a call is a spec one or fails.
//! Announcing both made clients that read both show one device twice.

use std::sync::atomic::{AtomicBool, Ordering};

use matrix_sdk::ruma::{
    api::{client::rtc::RtcTransport, error::ErrorKind},
    OwnedServerName, RoomId,
};
use serde_json::Value;

use super::{
    identity::{classify_identity, IdentityShape},
    model::CALL_SLOT_ID,
    mrtc_membership::SlotPlan,
    session::get_openid_token,
    transport::{decode_jwt_sub, fetch_livekit_jwt, fetch_livekit_service_url},
};

static STRICT_CALL_SPEC: AtomicBool = AtomicBool::new(false);

/// The process-wide "join calls using the new Matrix 2.0 format" setting. A
/// change applies to the next call.
pub fn set_strict_call_spec(enabled: bool) {
    STRICT_CALL_SPEC.store(enabled, Ordering::Relaxed);
}

pub fn strict_call_spec() -> bool {
    STRICT_CALL_SPEC.load(Ordering::Relaxed)
}

/// Our homeserver's `m.livekit` transport, as it advertises it.
#[derive(Clone, Debug, PartialEq)]
pub struct AdvertisedTransport {
    /// The SFU WebSocket URL.
    pub url: String,
    /// The token service older clients use, when the server still names it.
    pub service_url: Option<String>,
    /// The whole object: MSC4195 has the member event include the same one.
    pub object: Value,
}

/// The first `m.livekit` transport that names an SFU `url`.
pub fn advertised_transport(transports: &[RtcTransport]) -> Option<AdvertisedTransport> {
    transports.iter().find_map(|t| {
        let RtcTransport::LiveKit(info) = t else {
            return None;
        };
        if info.url.is_empty() {
            return None;
        }
        #[allow(deprecated)]
        let service_url = info.service_url.clone().filter(|u| !u.is_empty());
        Some(AdvertisedTransport {
            url: info.url.clone(),
            service_url,
            object: serde_json::to_value(t).ok()?,
        })
    })
}

/// Why a spec-mode call cannot be made. The text is shown to the user.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum SpecUnavailable {
    NoStickyEvents,
    NoSpecTransport,
    SlotUnusable,
    MayNotSendMember,
    NoTokenEndpoint,
}

impl std::fmt::Display for SpecUnavailable {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.write_str(match self {
            Self::NoStickyEvents => "your server does not support sticky events",
            Self::NoSpecTransport => "your server does not offer a call server",
            Self::SlotUnusable => "calls are turned off or cannot be set up in this room",
            Self::MayNotSendMember => "you are not allowed to join calls in this room",
            Self::NoTokenEndpoint => "your server cannot issue call tokens",
        })
    }
}

impl std::error::Error for SpecUnavailable {}

/// What a spec-mode call needs before its token is asked for.
pub fn spec_prerequisites(
    sticky_supported: bool,
    transport: Option<AdvertisedTransport>,
    slot: SlotPlan,
    can_send_member: bool,
) -> Result<AdvertisedTransport, SpecUnavailable> {
    if !sticky_supported {
        return Err(SpecUnavailable::NoStickyEvents);
    }
    let transport = transport.ok_or(SpecUnavailable::NoSpecTransport)?;
    if slot == SlotPlan::Skip {
        return Err(SpecUnavailable::SlotUnusable);
    }
    if !can_send_member {
        return Err(SpecUnavailable::MayNotSendMember);
    }
    Ok(transport)
}

/// The mode of one call, with what only that mode has.
pub enum CallMode {
    Spec {
        transport: AdvertisedTransport,
        jwt: String,
    },
    Legacy {
        /// The token service of our SFU.
        service_url: String,
        /// The SFU WebSocket URL it returned.
        server_url: String,
        jwt: String,
    },
}

/// The one kind of membership a call announces.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Announcement {
    /// The sticky `m.rtc.member`.
    Sticky,
    /// The `call.member` state event.
    Legacy,
}

impl CallMode {
    pub fn announcement(&self) -> Announcement {
        match self {
            Self::Spec { .. } => Announcement::Sticky,
            Self::Legacy { .. } => Announcement::Legacy,
        }
    }

    pub fn is_spec(&self) -> bool {
        self.announcement() == Announcement::Sticky
    }

    /// The `(member.id, member_id)` of our key events: the MatrixRTC member id
    /// twice in spec mode, else the LiveKit identity (`user:device`) alone.
    pub fn key_ids(&self, member_id: &str, lk_identity: &str) -> (String, Option<String>) {
        match self {
            Self::Spec { .. } => (member_id.to_owned(), Some(member_id.to_owned())),
            Self::Legacy { .. } => (lk_identity.to_owned(), None),
        }
    }
}

/// Why the homeserver gave no token.
#[derive(Debug)]
pub enum TokenError {
    /// It does not have the endpoint.
    Unrecognised,
    Failed(anyhow::Error),
}

/// `M_UNRECOGNIZED`, or a bare 404 from something that does not know the path.
pub fn is_unrecognised_endpoint(status: Option<u16>, kind: Option<&ErrorKind>) -> bool {
    matches!(kind, Some(ErrorKind::Unrecognized)) || (status == Some(404) && kind.is_none())
}

/// The token of a spec-mode call.
pub fn token_verdict(result: Result<String, TokenError>) -> anyhow::Result<String> {
    match result {
        Ok(jwt) => Ok(jwt),
        Err(TokenError::Unrecognised) => Err(SpecUnavailable::NoTokenEndpoint.into()),
        Err(TokenError::Failed(e)) => Err(e),
    }
}

/// Ask our homeserver for a token for the SFU at `url` (MSC4195), in the
/// room's call slot, as member `member_id`. `server_name` is the server the
/// SFU belongs to, `None` for our own.
pub async fn request_homeserver_token(
    client: &matrix_sdk::Client,
    url: &str,
    room_id: &RoomId,
    member_id: &str,
    server_name: Option<OwnedServerName>,
) -> Result<String, TokenError> {
    client
        .rtc_livekit_get_token(
            url.to_owned(),
            room_id.to_owned(),
            CALL_SLOT_ID.to_owned(),
            member_id.to_owned(),
            server_name,
        )
        .await
        .map(|r| r.jwt)
        .map_err(|e| {
            let status = e.as_client_api_error().map(|x| x.status_code.as_u16());
            if is_unrecognised_endpoint(status, e.client_api_error_kind()) {
                TokenError::Unrecognised
            } else {
                // The kind only: an error's body is the other server's text.
                TokenError::Failed(anyhow::anyhow!(
                    "the homeserver gave no call token (status {status:?}, {:?})",
                    e.client_api_error_kind()
                ))
            }
        })
}

/// Peers find our tracks by the hash of our user and member id, so a spec-mode
/// call cannot run under any other LiveKit identity.
pub fn require_hashed_identity(
    identity: Option<&str>,
    user_id: &str,
    device_id: &str,
    member_id: &str,
) -> anyhow::Result<()> {
    match identity.map(|i| classify_identity(i, user_id, device_id, member_id)) {
        Some(IdentityShape::Hashed) => Ok(()),
        _ => anyhow::bail!("the call server gave an unexpected participant identity"),
    }
}

/// What [`prepare_mode`] decides on.
pub struct ModeRequest<'a> {
    /// The setting, as it was when the call started.
    pub strict_spec: bool,
    pub sticky_supported: bool,
    pub slot_plan: SlotPlan,
    pub can_send_member: bool,
    pub room_id: &'a RoomId,
    pub member_id: &'a str,
}

/// The call's mode, with its token for our own homeserver's SFU: the one we
/// publish on, whatever the other members use (multi-SFU). Nothing is
/// announced or written here, so a failure leaves nothing behind.
pub async fn prepare_mode(
    client: &matrix_sdk::Client,
    http: &reqwest::Client,
    req: ModeRequest<'_>,
) -> anyhow::Result<CallMode> {
    let user_id = client
        .user_id()
        .ok_or_else(|| anyhow::anyhow!("not logged in"))?;
    let device_id = client
        .device_id()
        .ok_or_else(|| anyhow::anyhow!("device id not available"))?;

    if req.strict_spec {
        let advertised = if req.sticky_supported {
            discover_spec_transport(client).await
        } else {
            None
        };
        let transport = spec_prerequisites(
            req.sticky_supported,
            advertised,
            req.slot_plan,
            req.can_send_member,
        )?;
        let asked =
            request_homeserver_token(client, &transport.url, req.room_id, req.member_id, None)
                .await;
        let jwt = token_verdict(asked)?;
        require_hashed_identity(
            decode_jwt_sub(&jwt).as_deref(),
            user_id.as_str(),
            device_id.as_str(),
            req.member_id,
        )?;
        return Ok(CallMode::Spec { transport, jwt });
    }

    let service_url = fetch_livekit_service_url(client, http).await?;
    let openid = get_openid_token(client).await?;
    let token = fetch_livekit_jwt(
        http,
        &service_url,
        req.room_id.as_str(),
        CALL_SLOT_ID,
        &openid.access_token,
        openid.expires_in,
        &openid.matrix_server_name,
        req.member_id,
        device_id.as_str(),
        user_id.as_str(),
    )
    .await?;
    Ok(CallMode::Legacy {
        service_url,
        server_url: token.server_url,
        jwt: token.jwt,
    })
}

/// Whether the homeserver can run spec-mode calls: sticky events and an
/// `m.livekit` transport. The token endpoint is only known once asked.
pub async fn server_supports_spec_calls(client: &matrix_sdk::Client) -> bool {
    client.supports_sticky_events().await.unwrap_or(false)
        && discover_spec_transport(client).await.is_some()
}

/// Our homeserver's `m.livekit` transport, if it advertises one.
pub async fn discover_spec_transport(client: &matrix_sdk::Client) -> Option<AdvertisedTransport> {
    match client.discover_rtc_transports().await {
        Ok(found) => found.as_deref().and_then(advertised_transport),
        Err(e) => {
            tracing::warn!("rtc: /rtc/transports discovery failed: {e}");
            None
        }
    }
}

#[cfg(test)]
mod tests {
    use std::sync::Arc;

    use super::*;
    use crate::client::rtc::identity::livekit_participant_identity;
    use crate::client::test_server::{
        logged_in, logged_in_asking_versions, serve_post, serve_with,
    };
    use base64ct::{Base64UrlUnpadded, Encoding};
    use serde_json::json;

    fn transports(v: Value) -> Vec<RtcTransport> {
        serde_json::from_value(v).unwrap()
    }

    fn advertised() -> AdvertisedTransport {
        advertised_transport(&transports(json!([
            {"type": "m.livekit", "url": "wss://sfu.example.org"}
        ])))
        .unwrap()
    }

    #[test]
    fn only_an_m_livekit_transport_with_a_url_is_a_spec_one() {
        assert!(advertised_transport(&transports(json!([
            {"type": "livekit", "livekit_service_url": "https://jwt.example.org"},
            {"type": "something.else"},
        ])))
        .is_none());
        let t = advertised_transport(&transports(json!([
            {"type": "livekit", "livekit_service_url": "https://old.example.org"},
            {"type": "m.livekit", "url": "wss://sfu.example.org",
             "livekit_service_url": "https://jwt.example.org"},
        ])))
        .unwrap();
        assert_eq!(t.url, "wss://sfu.example.org");
        assert_eq!(t.service_url.as_deref(), Some("https://jwt.example.org"));
        // Published as advertised, nothing added or dropped.
        assert_eq!(
            t.object,
            json!({"type": "m.livekit", "url": "wss://sfu.example.org",
                   "livekit_service_url": "https://jwt.example.org"})
        );
        assert_eq!(
            advertised().object,
            json!({"type": "m.livekit", "url": "wss://sfu.example.org"})
        );
    }

    #[test]
    fn spec_mode_needs_every_prerequisite() {
        use SpecUnavailable::*;
        let t = || Some(advertised());
        for slot in [SlotPlan::Use, SlotPlan::Write] {
            assert_eq!(spec_prerequisites(true, t(), slot, true), Ok(advertised()));
        }
        for (got, why) in [
            (
                spec_prerequisites(false, t(), SlotPlan::Use, true),
                NoStickyEvents,
            ),
            (
                spec_prerequisites(true, None, SlotPlan::Use, true),
                NoSpecTransport,
            ),
            (
                spec_prerequisites(true, t(), SlotPlan::Skip, true),
                SlotUnusable,
            ),
            (
                spec_prerequisites(true, t(), SlotPlan::Use, false),
                MayNotSendMember,
            ),
        ] {
            assert_eq!(got, Err(why));
        }
    }

    #[test]
    fn a_missing_token_endpoint_fails_a_spec_call() {
        assert_eq!(token_verdict(Ok("J".into())).unwrap(), "J");
        let missing = token_verdict(Err(TokenError::Unrecognised)).unwrap_err();
        assert_eq!(
            missing.downcast_ref(),
            Some(&SpecUnavailable::NoTokenEndpoint)
        );
        assert!(token_verdict(Err(TokenError::Failed(anyhow::anyhow!("403")))).is_err());

        assert!(is_unrecognised_endpoint(
            Some(404),
            Some(&ErrorKind::Unrecognized)
        ));
        assert!(is_unrecognised_endpoint(
            Some(405),
            Some(&ErrorKind::Unrecognized)
        ));
        assert!(is_unrecognised_endpoint(Some(404), None));
        assert!(!is_unrecognised_endpoint(
            Some(404),
            Some(&ErrorKind::NotFound)
        ));
        assert!(!is_unrecognised_endpoint(
            Some(403),
            Some(&ErrorKind::Forbidden)
        ));
        assert!(!is_unrecognised_endpoint(Some(500), None));
        assert!(!is_unrecognised_endpoint(None, None));
    }

    /// A homeserver that can run both kinds of call.
    async fn both_kinds_server() -> (String, Arc<parking_lot::Mutex<Vec<String>>>) {
        let jwt = format!(
            "h.{}.s",
            Base64UrlUnpadded::encode_string(
                json!({"sub": livekit_participant_identity("@me:example.org", "mid")})
                    .to_string()
                    .as_bytes()
            )
        );
        serve_with(move |request| {
            let host = request
                .lines()
                .find_map(|l| l.strip_prefix("host: "))
                .unwrap_or_default();
            let leak = |body: Value| -> &'static str { body.to_string().leak() };
            let path = request.split(' ').nth(1).unwrap_or_default();
            if path.ends_with("/versions") {
                (
                    200,
                    r#"{"versions":["v1.11"],"unstable_features":{"org.matrix.msc4143":true}}"#,
                )
            } else if path.ends_with("/rtc/transports") {
                (
                    200,
                    leak(json!({"rtc_transports": [
                        {"type": "livekit", "livekit_service_url": format!("http://{host}")},
                        {"type": "m.livekit", "url": "wss://sfu.example.org"},
                    ]})),
                )
            } else if path.ends_with("/openid/request_token") {
                (
                    200,
                    leak(json!({"access_token": "o", "token_type": "Bearer",
                                "matrix_server_name": "example.org", "expires_in": 60})),
                )
            } else if path == "/sfu/get" {
                (
                    200,
                    leak(json!({"url": "wss://legacy.example.org", "jwt": "L"})),
                )
            } else if path.ends_with("/rtc/livekit/get_token") {
                (200, leak(json!({"jwt": jwt})))
            } else {
                (404, r#"{"errcode":"M_UNRECOGNIZED","error":"no"}"#)
            }
        })
        .await
    }

    async fn mode_against_both(
        strict_spec: bool,
        sticky_supported: bool,
    ) -> (anyhow::Result<CallMode>, Vec<String>) {
        let (base, seen) = both_kinds_server().await;
        let client = logged_in_asking_versions(&base).await;
        let got = prepare_mode(
            &client,
            &reqwest::Client::new(),
            ModeRequest {
                strict_spec,
                sticky_supported,
                slot_plan: SlotPlan::Use,
                can_send_member: true,
                room_id: <&RoomId>::try_from("!r:example.org").unwrap(),
                member_id: "mid",
            },
        )
        .await;
        let seen = seen.lock().clone();
        (got, seen)
    }

    #[tokio::test]
    async fn the_setting_alone_chooses_the_mode() {
        // Off: legacy, though the server could run a spec call.
        let (got, seen) = mode_against_both(false, true).await;
        assert!(!got.unwrap().is_spec());
        assert!(!seen.iter().any(|r| r.contains("/rtc/livekit/get_token")));

        let (got, seen) = mode_against_both(true, true).await;
        assert!(got.unwrap().is_spec());
        assert!(!seen.iter().any(|r| r.contains("/sfu/get")));

        // On without a prerequisite: an error, not a legacy call.
        let (got, seen) = mode_against_both(true, false).await;
        assert_eq!(
            got.err().unwrap().downcast_ref(),
            Some(&SpecUnavailable::NoStickyEvents)
        );
        assert!(!seen.iter().any(|r| r.contains("/sfu/get")));
    }

    #[test]
    fn a_call_announces_one_membership_and_names_it_in_its_keys() {
        let spec = CallMode::Spec {
            transport: advertised(),
            jwt: "J".into(),
        };
        let legacy = CallMode::Legacy {
            service_url: "https://jwt".into(),
            server_url: "wss://sfu".into(),
            jwt: "J".into(),
        };
        assert_eq!(spec.announcement(), Announcement::Sticky);
        assert_eq!(legacy.announcement(), Announcement::Legacy);
        assert_eq!(
            spec.key_ids("mid", "hash"),
            ("mid".to_owned(), Some("mid".to_owned()))
        );
        assert_eq!(
            legacy.key_ids("mid", "@a:x:DEV"),
            ("@a:x:DEV".to_owned(), None)
        );
    }

    #[test]
    fn a_spec_call_runs_only_under_the_hashed_identity() {
        let hashed = livekit_participant_identity("@a:x", "mid");
        assert!(require_hashed_identity(Some(&hashed), "@a:x", "D", "mid").is_ok());
        assert!(require_hashed_identity(Some("@a:x:D"), "@a:x", "D", "mid").is_err());
        assert!(require_hashed_identity(Some(&hashed), "@a:x", "D", "other").is_err());
        assert!(require_hashed_identity(None, "@a:x", "D", "mid").is_err());
    }

    async fn token_against(post: (u16, &'static str)) -> (Result<String, TokenError>, Vec<String>) {
        let (base, seen) = serve_post((200, "{}"), post).await;
        let client = logged_in(&base).await;
        let room = <&RoomId>::try_from("!r:example.org").unwrap();
        let got =
            request_homeserver_token(&client, "wss://sfu.example.org", room, "mid", None).await;
        let posts = seen
            .lock()
            .iter()
            .filter(|r| r.starts_with("POST "))
            .cloned()
            .collect();
        (got, posts)
    }

    #[tokio::test]
    async fn the_token_is_asked_for_in_the_rooms_call_slot() {
        let (got, posts) = token_against((200, r#"{"jwt":"J"}"#)).await;
        assert_eq!(got.unwrap(), "J");
        assert!(posts[0].contains("/rtc/livekit/get_token"), "{}", posts[0]);
        let body: Value = serde_json::from_str(posts[0].split("\r\n\r\n").nth(1).unwrap()).unwrap();
        assert_eq!(
            body,
            json!({"url": "wss://sfu.example.org", "room_id": "!r:example.org",
                   "slot_id": "m.call#room", "member_id": "mid"})
        );
    }

    #[tokio::test]
    async fn an_unknown_token_endpoint_is_told_from_a_refusal() {
        let (got, _) = token_against((
            404,
            r#"{"errcode":"M_UNRECOGNIZED","error":"Unrecognized"}"#,
        ))
        .await;
        assert!(matches!(got, Err(TokenError::Unrecognised)), "{got:?}");
        let (got, _) = token_against((
            400,
            r#"{"errcode":"M_INVALID_PARAM","error":"no such SFU"}"#,
        ))
        .await;
        assert!(matches!(got, Err(TokenError::Failed(_))), "{got:?}");
    }
}
