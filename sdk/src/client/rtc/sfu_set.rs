//! The set of LiveKit SFU connections of one call.
//!
//! In multi-SFU mode (Element Call's `compatibility`/`matrix_2_0` modes) each
//! member publishes on its own homeserver's SFU. We publish on ours (the
//! primary connection) and additionally connect, subscribe-only, to the SFU of
//! every other member so we receive their media.

use std::{
    collections::{BTreeMap, BTreeSet, HashMap, HashSet},
    sync::{
        atomic::{AtomicBool, Ordering},
        Arc,
    },
    time::{Duration, Instant},
};

use matrix_sdk::ruma::{OwnedServerName, RoomId};
use parking_lot::Mutex as PLMutex;
use tracing::{info, warn};

use super::{
    call_mode::{request_homeserver_token, TokenError},
    e2ee::SecretBytes,
    livekit_room::{LiveKitRoom, MemberTransports, RemoteSfuRoom, SharedKeys},
    members::{same_sfu_url, RemoteSfu},
    session::get_openid_token,
    transport::{decode_jwt_sub, fetch_livekit_jwt},
    RtcEventSink,
};

/// How long a remote SFU stays connected after its last member left, so a
/// member rejoining (or a briefly stale state read) doesn't cause churn.
const DROP_GRACE: Duration = Duration::from_secs(10);

/// Most foreign SFUs one call will connect to. Their URLs come from other
/// members' state events, so a member could otherwise make us dial an
/// unbounded number of servers.
const MAX_REMOTE_SFUS: usize = 16;

/// Whether a remote member's advertised `livekit_service_url` may receive our
/// OpenID token: plain https, no credentials in the URL, and not an
/// IP-literal loopback/private/link-local/metadata address. Hostnames are
/// vetted at connect time by the guarded client's resolver.
pub(crate) fn remote_service_url_ok(raw: &str) -> bool {
    let Ok(url) = reqwest::Url::parse(raw) else {
        return false;
    };
    url.scheme() == "https"
        && url.username().is_empty()
        && url.password().is_none()
        && crate::net_guard::url_is_fetchable(&url)
}

/// The LiveKit websocket URL a remote service returned (also untrusted):
/// `wss` only, public host.
pub(crate) fn remote_ws_url_to_check(raw: &str) -> Option<reqwest::Url> {
    let url = reqwest::Url::parse(raw).ok()?;
    if url.scheme() != "wss" || !url.username().is_empty() || url.password().is_some() {
        return None;
    }
    // The guard speaks http(s); the host and port are what matter.
    let https = reqwest::Url::parse(&format!(
        "https://{}{}",
        url.host_str()?,
        url.port().map(|p| format!(":{p}")).unwrap_or_default()
    ))
    .ok()?;
    crate::net_guard::url_is_fetchable(&https).then_some(https)
}

/// Whether there is an allowed way to reach `sfu`: a public `wss` URL our
/// homeserver can give a token for, or a public https token service.
fn remote_sfu_ok(sfu: &RemoteSfu) -> bool {
    sfu.url
        .as_deref()
        .is_some_and(|u| remote_ws_url_to_check(u).is_some())
        || sfu
            .service_url
            .as_deref()
            .is_some_and(remote_service_url_ok)
}

/// What is needed to obtain a token and connect to another SFU.
pub struct SfuContext {
    pub client: matrix_sdk::Client,
    pub room_id: String,
    pub slot_id: String,
    pub member_id: String,
    pub device_id: String,
    pub user_id: String,
    pub session_id: u64,
    pub sink: Option<Arc<dyn RtcEventSink>>,
    pub use_e2ee: bool,
    pub members: MemberTransports,
    /// The WebSocket URL of our own SFU.
    pub own_url: String,
}

struct Remote {
    room: Arc<RemoteSfuRoom>,
    unused_since: Option<Instant>,
}

struct Retry {
    failures: u32,
    next_attempt: Instant,
}

pub struct SfuSet {
    ctx: SfuContext,
    pub primary: Arc<LiveKitRoom>,
    keys: SharedKeys,
    remotes: PLMutex<HashMap<String, Remote>>,
    retries: PLMutex<HashMap<String, Retry>>,
    /// Connections being made, so that the caller of `reconcile` (which also
    /// delivers frame keys) never waits on another server.
    connects: PLMutex<tokio::task::JoinSet<()>>,
    connecting: PLMutex<HashSet<String>>,
    /// Set once the call is left; guarded by the `remotes` lock.
    closed: AtomicBool,
}

/// SFUs to connect to and SFUs no longer wanted.
pub fn diff_sfus(
    current: &BTreeSet<String>,
    desired: &BTreeSet<String>,
) -> (Vec<String>, Vec<String>) {
    (
        desired.difference(current).cloned().collect(),
        current.difference(desired).cloned().collect(),
    )
}

/// Wait before the next connection attempt after `failures` consecutive failures.
pub fn backoff(failures: u32) -> Duration {
    Duration::from_secs(match failures {
        0 | 1 => 5,
        2 => 15,
        _ => 60,
    })
}

impl SfuSet {
    pub fn new(ctx: SfuContext, primary: Arc<LiveKitRoom>, keys: SharedKeys) -> Self {
        Self {
            ctx,
            primary,
            keys,
            remotes: PLMutex::new(HashMap::new()),
            retries: PLMutex::new(HashMap::new()),
            connects: Default::default(),
            connecting: Default::default(),
            closed: AtomicBool::new(false),
        }
    }

    /// Store a peer's frame key and apply it to every connection.
    pub fn apply_key(
        &self,
        sender_user_id: &str,
        sender_device_id: &str,
        index: i32,
        raw_key: SecretBytes,
    ) {
        self.keys
            .store(sender_user_id, sender_device_id, index, raw_key.clone());
        let mut applied =
            self.primary
                .apply_peer_key(sender_user_id, sender_device_id, index, &raw_key);
        for remote in self.remotes.lock().values() {
            applied +=
                remote
                    .room
                    .apply_peer_key(sender_user_id, sender_device_id, index, &raw_key);
        }
        if applied == 0 {
            info!(
                "e2ee: queued key for {sender_user_id}/{sender_device_id} index={index} \
                 (participant not yet connected)"
            );
        }
    }

    /// Forget the stored keys of devices that left the call.
    pub fn forget_departed_keys(&self, live: &std::collections::HashSet<(String, String)>) {
        self.keys.retain_members(live);
    }

    /// Apply every stored key to the participants of every connection.
    pub fn apply_all_keys(&self) {
        self.primary.apply_all_peer_keys();
        for remote in self.remotes.lock().values() {
            remote.room.apply_all_peer_keys();
        }
    }

    /// Show remote-SFU participants whose membership has synced since they
    /// joined, and retract ones that are no longer members publishing there.
    pub fn recheck_participants(&self) {
        self.primary.recheck_participants();
        for remote in self.remotes.lock().values() {
            remote.room.recheck_participants();
        }
    }

    /// Connect to newly needed SFUs and drop the ones nobody publishes on.
    pub async fn reconcile(self: &Arc<Self>, sfus: &BTreeMap<String, RemoteSfu>) {
        let desired: BTreeSet<String> = sfus.keys().cloned().collect();
        // Backoff state only for URLs still in use, or ones abandoned by their
        // members would count against the cap for the rest of the call.
        self.retries.lock().retain(|url, _| desired.contains(url));
        // A connection that died is dropped here, which retracts its
        // participants; still desired, it is then connected again below.
        let dead: Vec<(String, Arc<RemoteSfuRoom>)> = {
            let mut remotes = self.remotes.lock();
            let urls: Vec<String> = remotes
                .iter()
                .filter(|(_, r)| r.room.is_dead())
                .map(|(url, _)| url.clone())
                .collect();
            urls.into_iter()
                .filter_map(|url| remotes.remove(&url).map(|r| (url, r.room)))
                .collect()
        };
        for (url, room) in dead {
            warn!("rtc: lost the connection to remote SFU {url}");
            room.disconnect().await;
        }

        let (to_connect, to_drop) = {
            let mut remotes = self.remotes.lock();
            let current: BTreeSet<String> = remotes.keys().cloned().collect();
            let (to_connect, to_drop) = diff_sfus(&current, &desired);
            for (url, remote) in remotes.iter_mut() {
                if desired.contains(url) {
                    remote.unused_since = None;
                }
            }
            (to_connect, to_drop)
        };

        let mut dropped = Vec::new();
        {
            let mut remotes = self.remotes.lock();
            for url in to_drop {
                let Some(remote) = remotes.get_mut(&url) else {
                    continue;
                };
                let since = *remote.unused_since.get_or_insert_with(Instant::now);
                if since.elapsed() >= DROP_GRACE {
                    if let Some(r) = remotes.remove(&url) {
                        dropped.push((url, r.room));
                    }
                }
            }
        }
        for (url, room) in dropped {
            info!("rtc: dropping SFU {url}: no members publish there any more");
            room.disconnect().await;
        }

        let mut connects = self.connects.lock();
        while connects.try_join_next().is_some() {}
        for key in to_connect {
            let Some(sfu) = sfus.get(&key).cloned() else {
                continue;
            };
            if self.may_connect(&key, &sfu) {
                let set = Arc::clone(self);
                connects.spawn(async move { set.connect_remote(key, sfu).await });
            }
        }
    }

    /// Whether to start connecting to the SFU named `service_url` now; if so it
    /// is marked as being connected.
    fn may_connect(&self, service_url: &str, sfu: &RemoteSfu) -> bool {
        // Refused for good: not an attempt, so it takes no retry slot.
        if !remote_sfu_ok(sfu) {
            return false;
        }
        {
            let retries = self.retries.lock();
            if retries
                .get(service_url)
                .is_some_and(|r| Instant::now() < r.next_attempt)
            {
                return false;
            }
            // Bound the bookkeeping a member can force with distinct URLs.
            if !retries.contains_key(service_url) && retries.len() >= MAX_REMOTE_SFUS * 4 {
                return false;
            }
        }
        let mut connecting = self.connecting.lock();
        if connecting.contains(service_url) {
            return false;
        }
        if self.remotes.lock().len() + connecting.len() >= MAX_REMOTE_SFUS {
            warn!("rtc: not connecting to remote SFU {service_url}: too many remote SFUs");
            return false;
        }
        connecting.insert(service_url.to_owned());
        true
    }

    async fn connect_remote(&self, url: String, sfu: RemoteSfu) {
        let service_url = url.as_str();
        info!("rtc: connecting to remote SFU {service_url}");
        match self.try_connect_remote(service_url, &sfu).await {
            Ok(room) => {
                self.retries.lock().remove(service_url);
                room.apply_all_peer_keys();
                let room = Arc::new(room);
                let left = {
                    let mut remotes = self.remotes.lock();
                    let left = self.closed.load(Ordering::Acquire);
                    if !left {
                        remotes.insert(
                            url.clone(),
                            Remote {
                                room: Arc::clone(&room),
                                unused_since: None,
                            },
                        );
                    }
                    left
                };
                if left {
                    room.disconnect().await;
                }
            }
            Err(e) => {
                let mut retries = self.retries.lock();
                let failures = retries.get(service_url).map_or(0, |r| r.failures) + 1;
                let wait = backoff(failures);
                warn!(
                    "rtc: connecting to remote SFU {service_url} failed (attempt {failures}, \
                     retry in {wait:?}): {e:#}"
                );
                retries.insert(
                    service_url.to_owned(),
                    Retry {
                        failures,
                        next_attempt: Instant::now() + wait,
                    },
                );
            }
        }
        self.connecting.lock().remove(service_url);
    }

    /// `key` is the name members are matched to this connection by.
    async fn try_connect_remote(
        &self,
        key: &str,
        sfu: &RemoteSfu,
    ) -> anyhow::Result<RemoteSfuRoom> {
        let c = &self.ctx;
        // Spec mode: our homeserver gets the token, the other server never
        // sees anything of ours but what the homeserver relays.
        if let Some(url) = &sfu.url {
            // The URL is another member's choice: public `wss` only.
            self.check_ws_url(url).await?;
            match self.homeserver_token(url, &sfu.server_names).await {
                Ok(jwt) => return self.join_remote(url, &jwt, key).await,
                Err(TokenError::Unrecognised) if sfu.service_url.is_some() => {}
                Err(TokenError::Unrecognised) => {
                    anyhow::bail!("no token endpoint for the remote SFU")
                }
                Err(TokenError::Failed(e)) => return Err(e),
            }
        }
        let service_url = sfu
            .service_url
            .as_deref()
            .ok_or_else(|| anyhow::anyhow!("the remote SFU names no token service"))?;
        // The URL is another member's choice and is sent our OpenID token, so
        // it must be a public https service, reached through the guarded
        // client (no redirects, resolver refuses internal addresses).
        if !remote_service_url_ok(service_url) {
            anyhow::bail!("remote SFU service URL rejected");
        }
        let http = crate::net_guard::guarded_client(Duration::from_secs(20))
            .ok_or_else(|| anyhow::anyhow!("could not build the guarded HTTP client"))?;
        let openid = get_openid_token(&c.client).await?;
        let transport = fetch_livekit_jwt(
            &http,
            service_url,
            &c.room_id,
            &c.slot_id,
            &openid.access_token,
            openid.expires_in,
            &openid.matrix_server_name,
            &c.member_id,
            &c.device_id,
            &c.user_id,
        )
        .await?;
        // The service also chooses the websocket we then connect to.
        self.check_ws_url(&transport.server_url).await?;
        // A second connection under our identity would throw the first one out.
        if same_sfu_url(&transport.server_url, &c.own_url)
            && decode_jwt_sub(&transport.jwt).as_deref() == Some(self.primary.local_identity())
        {
            anyhow::bail!("the remote SFU is our own");
        }
        self.join_remote(&transport.server_url, &transport.jwt, key)
            .await
    }

    async fn check_ws_url(&self, url: &str) -> anyhow::Result<()> {
        let ws_host = remote_ws_url_to_check(url)
            .ok_or_else(|| anyhow::anyhow!("remote SFU returned a disallowed LiveKit URL"))?;
        if !crate::net_guard::host_is_safe(&ws_host).await {
            anyhow::bail!("remote SFU LiveKit host resolves to a disallowed address");
        }
        Ok(())
    }

    /// A token for the SFU at `url` from our homeserver, trying each server it
    /// may belong to.
    async fn homeserver_token(
        &self,
        url: &str,
        server_names: &[String],
    ) -> Result<String, TokenError> {
        let c = &self.ctx;
        let room =
            <&RoomId>::try_from(c.room_id.as_str()).map_err(|e| TokenError::Failed(e.into()))?;
        let mut last = TokenError::Failed(anyhow::anyhow!("the remote SFU names no server"));
        for name in server_names {
            let Ok(name) = OwnedServerName::try_from(name.as_str()) else {
                continue;
            };
            match request_homeserver_token(&c.client, url, room, &c.member_id, Some(name)).await {
                Ok(jwt) => return Ok(jwt),
                Err(TokenError::Unrecognised) => return Err(TokenError::Unrecognised),
                Err(e) => last = e,
            }
        }
        Err(last)
    }

    async fn join_remote(
        &self,
        server_url: &str,
        jwt: &str,
        key: &str,
    ) -> anyhow::Result<RemoteSfuRoom> {
        let c = &self.ctx;
        if self.closed.load(Ordering::Acquire) {
            anyhow::bail!("the call ended while connecting");
        }
        RemoteSfuRoom::connect(
            server_url,
            jwt,
            c.session_id,
            c.sink.clone(),
            c.use_e2ee,
            self.keys.clone(),
            key,
            c.members.clone(),
        )
        .await
    }

    /// The call is over: nothing any connection still receives reaches the UI.
    pub fn end_events(&self) {
        self.ctx.members.end();
    }

    /// Stop sending anything of ours (mic, camera, screen share) and receiving
    /// into the UI, at once and without waiting for the network. Needs a tokio
    /// runtime context.
    pub fn stop_media(&self) {
        self.end_events();
        self.primary.stop_local_media();
    }

    /// Leave every SFU, concurrently, without waiting longer than a few
    /// seconds (this runs on the runtime, in a hang-up's teardown or when the
    /// connection to our SFU is lost).
    pub async fn disconnect_all(&self) {
        // Connects still under way are left to finish: each sees `closed` and
        // leaves its room. Aborted part-way, a room would be dropped unleft.
        let remotes: Vec<Arc<RemoteSfuRoom>> = {
            let mut remotes = self.remotes.lock();
            self.closed.store(true, Ordering::Release);
            remotes.drain().map(|(_, r)| r.room).collect()
        };
        let primary = Arc::clone(&self.primary);
        let all = async move {
            let mut tasks = vec![tokio::spawn(async move { primary.disconnect().await })];
            for r in remotes {
                tasks.push(tokio::spawn(async move { r.disconnect().await }));
            }
            for t in tasks {
                let _ = t.await;
            }
        };
        if tokio::time::timeout(Duration::from_secs(3), all)
            .await
            .is_err()
        {
            warn!("rtc: timed out disconnecting from SFUs");
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn set(items: &[&str]) -> BTreeSet<String> {
        items.iter().map(|s| (*s).to_owned()).collect()
    }

    #[test]
    fn remote_service_urls_must_be_public_https() {
        assert!(remote_service_url_ok("https://lk-jwt.example.org"));
        assert!(remote_service_url_ok(
            "https://lk-jwt.example.org:8443/path"
        ));
        for bad in [
            "http://lk-jwt.example.org",
            "https://127.0.0.1/",
            "https://[::1]/",
            "https://10.0.0.5/",
            "https://169.254.169.254/latest/meta-data",
            "https://user:pw@lk-jwt.example.org",
            "ftp://lk-jwt.example.org",
            "not a url",
            "",
        ] {
            assert!(!remote_service_url_ok(bad), "{bad}");
        }
    }

    #[test]
    fn remote_livekit_urls_must_be_public_wss() {
        assert!(remote_ws_url_to_check("wss://sfu.example.org").is_some());
        assert!(remote_ws_url_to_check("wss://sfu.example.org:7881/rtc").is_some());
        for bad in [
            "ws://sfu.example.org",
            "https://sfu.example.org",
            "wss://127.0.0.1",
            "wss://192.168.1.10:7881",
            "wss://u:p@sfu.example.org",
            "",
        ] {
            assert!(remote_ws_url_to_check(bad).is_none(), "{bad}");
        }
    }

    #[test]
    fn a_remote_sfu_needs_a_public_url_or_token_service() {
        let sfu = |url: Option<&str>, service: Option<&str>| RemoteSfu {
            url: url.map(str::to_owned),
            server_names: Vec::new(),
            service_url: service.map(str::to_owned),
        };
        assert!(remote_sfu_ok(&sfu(Some("wss://sfu.example.org"), None)));
        assert!(remote_sfu_ok(&sfu(None, Some("https://jwt.example.org"))));
        for bad in [
            sfu(None, None),
            sfu(Some("ws://sfu.example.org"), None),
            sfu(Some("wss://127.0.0.1"), Some("https://10.0.0.1")),
        ] {
            assert!(!remote_sfu_ok(&bad), "{bad:?}");
        }
    }

    #[test]
    fn diff_connects_new_and_drops_stale() {
        let (c, d) = diff_sfus(&set(&["a", "b"]), &set(&["b", "c"]));
        assert_eq!(c, vec!["c".to_owned()]);
        assert_eq!(d, vec!["a".to_owned()]);
    }

    #[test]
    fn diff_of_equal_sets_is_empty() {
        let (c, d) = diff_sfus(&set(&["a"]), &set(&["a"]));
        assert!(c.is_empty() && d.is_empty());
    }

    #[test]
    fn backoff_grows_then_caps() {
        assert_eq!(backoff(1), Duration::from_secs(5));
        assert_eq!(backoff(2), Duration::from_secs(15));
        assert_eq!(backoff(3), Duration::from_secs(60));
        assert_eq!(backoff(50), Duration::from_secs(60));
    }

    #[test]
    fn diff_from_empty_connects_everything() {
        let (c, d) = diff_sfus(&set(&[]), &set(&["b", "a"]));
        assert_eq!(c, vec!["a".to_owned(), "b".to_owned()]);
        assert!(d.is_empty());
    }

    #[test]
    fn diff_to_empty_drops_everything() {
        let (c, d) = diff_sfus(&set(&["x", "y"]), &set(&[]));
        assert!(c.is_empty());
        assert_eq!(d, vec!["x".to_owned(), "y".to_owned()]);
    }

    #[test]
    fn backoff_zero_failures_uses_first_step() {
        assert_eq!(backoff(0), Duration::from_secs(5));
        assert_eq!(backoff(u32::MAX), Duration::from_secs(60));
    }
}
