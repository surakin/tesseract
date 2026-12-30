//! Room list / invites / room management (join, leave, members, topic,
//! room summary, space children).
//!
//! Split out of `client.rs` in the modularization refactor; behavior unchanged.

#[cfg(not(test))]
use super::ok;
use super::{err, ClientFfi};
#[cfg(not(test))]
use std::future::IntoFuture;

use crate::ffi::OpResult;

#[cfg(not(test))]
use std::sync::Arc;

#[cfg(not(test))]
use super::{
    build_invite_infos, build_knocked_room_infos, build_room_info_unfiltered, require_room,
    stop_fut, try_op,
};

#[cfg(not(test))]
use matrix_sdk::ruma::OwnedRoomId;

/// Serialisation target for `get_room_summary` / `get_space_child_summaries_batch`.
/// Matches the JSON shape consumed by `parse_room_summary_json` in client.cpp.
#[cfg(not(test))]
#[derive(serde::Serialize)]
struct RoomSummaryJson {
    room_id: String,
    canonical_alias: String,
    name: String,
    topic: String,
    avatar_url: String,
    num_joined_members: u64,
    join_rule: String,
    world_readable: bool,
    is_space: bool,
    is_call_room: bool,
    membership: String,
}

#[cfg(not(test))]
impl From<matrix_sdk::room_preview::RoomPreview> for RoomSummaryJson {
    fn from(p: matrix_sdk::room_preview::RoomPreview) -> Self {
        use matrix_sdk::ruma::room::RoomType;
        use matrix_sdk_base::RoomState;

        let room_type = p.room_type.as_ref();
        RoomSummaryJson {
            room_id: p.room_id.to_string(),
            canonical_alias: p.canonical_alias.map(|a| a.to_string()).unwrap_or_default(),
            name: p.name.unwrap_or_default(),
            topic: p.topic.unwrap_or_default(),
            avatar_url: p.avatar_url.map(|u| u.to_string()).unwrap_or_default(),
            num_joined_members: p.num_joined_members,
            join_rule: p
                .join_rule
                .as_ref()
                .map(|j| j.as_str().to_owned())
                .unwrap_or_else(|| "public".to_owned()),
            world_readable: p.is_world_readable.unwrap_or(false),
            is_space: matches!(room_type, Some(RoomType::Space)),
            // MSC3417: creation_content.type == "org.matrix.msc3417.call".
            is_call_room: matches!(room_type, Some(RoomType::Call)),
            membership: match p.state {
                Some(RoomState::Joined) => "join".to_owned(),
                Some(RoomState::Left) => "leave".to_owned(),
                Some(RoomState::Invited) => "invite".to_owned(),
                Some(RoomState::Knocked) => "knock".to_owned(),
                Some(RoomState::Banned) => "ban".to_owned(),
                None => String::new(),
            },
        }
    }
}

type SpaceSummaryTasks = std::sync::Arc<
    parking_lot::Mutex<std::collections::HashMap<String, Vec<(u64, tokio::task::AbortHandle)>>>,
>;

/// Register a `get_space_child_summary_async` task's abort handle under
/// `space_id` so `abort_space_summary_group` can abort it later. Prunes
/// already-finished handles first to keep the per-space `Vec` from growing
/// unbounded across a long browsing session. Not `ClientFfi`-specific, so it's
/// unit-testable without a real client (see `tests` module below).
fn register_space_summary_task(
    map: &SpaceSummaryTasks,
    space_id: String,
    request_id: u64,
    handle: tokio::task::AbortHandle,
) {
    let mut m = map.lock();
    let v = m.entry(space_id).or_default();
    v.retain(|(_, h)| !h.is_finished());
    v.push((request_id, handle));
}

/// Abort and drop every task registered under `space_id`, if any.
fn abort_space_summary_group(map: &SpaceSummaryTasks, space_id: &str) {
    let mut m = map.lock();
    if let Some(v) = m.remove(space_id) {
        for (_, h) in v {
            h.abort();
        }
    }
}

/// Read the `via` server list from a Space's `m.space.child` state event for
/// `child`. Local state only — no network. Returns an empty vec if the space
/// has no child entry for that room (or the entry carries no `via`).
#[cfg(not(test))]
async fn space_child_via(
    space: &matrix_sdk::Room,
    child: &matrix_sdk::ruma::RoomId,
) -> Vec<matrix_sdk::ruma::OwnedServerName> {
    use matrix_sdk::deserialized_responses::SyncOrStrippedState;
    use matrix_sdk::ruma::events::space::child::SpaceChildEventContent;
    use matrix_sdk::ruma::events::SyncStateEvent;

    space
        .get_state_events_static::<SpaceChildEventContent>()
        .await
        .ok()
        .and_then(|evs| {
            evs.into_iter().find_map(|ev| match ev.deserialize() {
                Ok(SyncOrStrippedState::Sync(SyncStateEvent::Original(e)))
                    if e.state_key == child =>
                {
                    Some(e.content.via)
                }
                Ok(SyncOrStrippedState::Stripped(e)) if e.state_key == child => {
                    Some(e.content.via.unwrap_or_default())
                }
                _ => None,
            })
        })
        .unwrap_or_default()
}

/// Parse caller-supplied server-name strings (e.g. a permalink's `?via=`
/// params), silently dropping any that aren't valid server names.
#[cfg(not(test))]
fn parse_server_names(raw: &[String]) -> Vec<matrix_sdk::ruma::OwnedServerName> {
    raw.iter()
        .filter_map(|s| matrix_sdk::ruma::OwnedServerName::try_from(s.as_str()).ok())
        .collect()
}

/// Best-effort list of servers to route a federated join/knock through, highest
/// priority first:
///  1. `seed` — caller-supplied hints (a matrix.to / `matrix:` permalink's
///     `?via=` params), then
///  2. servers named in a joined Space's `m.space.child` event for this room
///     (the curated hint Element uses when you join a room from a space), then
///  3. the room-id / alias domain itself.
///
/// Without this our homeserver has no route to a room it doesn't already know —
/// the normal case for an unjoined space child or a permalink to a room on
/// another server — and the join fails. The space scan is local state-store
/// reads only; no network I/O.
#[cfg(not(test))]
pub(super) async fn resolve_route_via(
    client: &matrix_sdk::Client,
    target: &matrix_sdk::ruma::RoomOrAliasId,
    seed: Vec<matrix_sdk::ruma::OwnedServerName>,
) -> Vec<matrix_sdk::ruma::OwnedServerName> {
    let mut via: Vec<matrix_sdk::ruma::OwnedServerName> = Vec::new();

    for s in seed {
        if !via.contains(&s) {
            via.push(s);
        }
    }

    if let Ok(room_id) = <&matrix_sdk::ruma::RoomId>::try_from(target) {
        for space in client.joined_rooms().into_iter().filter(|r| r.is_space()) {
            for s in space_child_via(&space, room_id).await {
                if !via.contains(&s) {
                    via.push(s);
                }
            }
        }
    }

    if let Some(s) = target.server_name() {
        if !via.iter().any(|v| v == s) {
            via.push(s.to_owned());
        }
    }

    // Room v12 IDs (`!hash`) carry no server part, so nothing above may have
    // produced a route. Fall back to our own homeserver, which can reach any
    // room we are joined to.
    let own = client.user_id().map(|u| u.server_name().to_owned());
    with_fallback_via(via, own)
}

/// `via` unchanged when it already routes somewhere, otherwise just `fallback`.
fn with_fallback_via<T>(via: Vec<T>, fallback: Option<T>) -> Vec<T> {
    if via.is_empty() {
        fallback.into_iter().collect()
    } else {
        via
    }
}

/// Which moderation call `moderate_user_async` makes.
#[cfg(not(test))]
#[derive(Clone, Copy)]
enum Moderation {
    Kick,
    Ban,
    Unban,
}

/// How long a room preview may take before it counts as unavailable.
#[cfg(not(test))]
const SUMMARY_DEADLINE: std::time::Duration = std::time::Duration::from_secs(20);

/// Report a fire-and-forget room action's outcome.
#[cfg(not(test))]
fn deliver_room_action(
    handler: &Option<std::sync::Arc<parking_lot::Mutex<super::SendHandler>>>,
    request_id: u64,
    result: Result<(), String>,
) {
    let (ok, message) = match &result {
        Ok(()) => (true, ""),
        Err(e) => {
            tracing::warn!("room action failed: {e}");
            (false, e.as_str())
        }
    };
    if let Some(h) = handler {
        h.lock()
            .on_room_action_complete(request_id, ok, "", message);
    }
}

impl ClientFfi {
    /// See the FFI declaration: one joined room's info, ignoring the
    /// tombstone-hiding filter.
    pub fn room_info_by_id(&self, room_id: &str) -> Vec<crate::ffi::RoomInfo> {
        #[cfg(not(test))]
        {
            let Some(client) = self.client.clone() else {
                return Vec::new();
            };
            let Ok(rid) = matrix_sdk::ruma::RoomId::parse(room_id) else {
                return Vec::new();
            };
            let Some(room) = client.get_room(&rid) else {
                return Vec::new();
            };
            if room.state() != matrix_sdk::RoomState::Joined {
                return Vec::new();
            }
            self.rt
                .block_on(build_room_info_unfiltered(
                    &client,
                    &room,
                    &self.app_cache_db,
                ))
                .into_iter()
                .collect()
        }
        #[cfg(test)]
        {
            let _ = room_id;
            Vec::new()
        }
    }

    /// Snapshot of all pending room invitations. Reads the local SDK cache —
    /// no network roundtrip. Blocks — call from a worker thread.
    #[cfg(not(test))]
    pub fn list_invites(&self) -> Vec<crate::ffi::InviteInfo> {
        let Some(client) = self.client.clone() else {
            return Vec::new();
        };
        self.rt.block_on(build_invite_infos(&client))
    }

    #[cfg(test)]
    pub fn list_invites(&self) -> Vec<crate::ffi::InviteInfo> {
        Vec::new()
    }

    /// Snapshot of every room the current user has knocked on (MSC2403) and
    /// is still awaiting a decision for. Reads the local SDK cache — no
    /// network roundtrip. Blocks — call from a worker thread.
    #[cfg(not(test))]
    pub fn list_my_knocks(&self) -> Vec<crate::ffi::KnockedRoomInfo> {
        let Some(client) = self.client.clone() else {
            return Vec::new();
        };
        self.rt.block_on(build_knocked_room_infos(&client))
    }

    #[cfg(test)]
    pub fn list_my_knocks(&self) -> Vec<crate::ffi::KnockedRoomInfo> {
        Vec::new()
    }

    pub fn space_children_all(&self, space_id: &str) -> Vec<String> {
        #[cfg(not(test))]
        {
            let Some(client) = self.client.as_ref() else {
                return vec![];
            };
            let Ok(room_id) = OwnedRoomId::try_from(space_id) else {
                return vec![];
            };
            let Some(space_room) = client.get_room(&room_id) else {
                return vec![];
            };

            self.rt.block_on(async move {
                use matrix_sdk::deserialized_responses::SyncOrStrippedState;
                use matrix_sdk::ruma::events::space::child::SpaceChildEventContent;
                use matrix_sdk::ruma::events::SyncStateEvent;

                let Ok(events) = space_room
                    .get_state_events_static::<SpaceChildEventContent>()
                    .await
                else {
                    return vec![];
                };

                // Mirror the pattern used by Room::parent_spaces() in matrix-sdk.
                // SpaceChildEventContent has state_key_type = OwnedRoomId, so
                // e.state_key is already typed — no JSON access needed.
                events
                    .into_iter()
                    .filter_map(|ev| match ev.deserialize() {
                        Ok(SyncOrStrippedState::Sync(SyncStateEvent::Original(e))) => {
                            if e.content.via.is_empty() {
                                None
                            } else {
                                Some(e.state_key.to_owned())
                            }
                        }
                        Ok(SyncOrStrippedState::Sync(SyncStateEvent::Redacted(_))) => None,
                        Ok(SyncOrStrippedState::Stripped(e)) => {
                            if e.content.via.as_ref().map_or(true, |v| v.is_empty()) {
                                None
                            } else {
                                Some(e.state_key.to_owned())
                            }
                        }
                        Err(_) => None,
                    })
                    .map(|id| id.to_string())
                    .collect()
            })
        }
        #[cfg(test)]
        {
            let _ = space_id;
            vec![]
        }
    }

    pub fn space_children(&self, space_id: &str) -> Vec<String> {
        #[cfg(not(test))]
        {
            let Some(client) = self.client.as_ref() else {
                return vec![];
            };
            use matrix_sdk_base::RoomState;

            self.space_children_all(space_id)
                .into_iter()
                .filter(|id| {
                    if let Ok(rid) = OwnedRoomId::try_from(id.as_str()) {
                        client
                            .get_room(&rid)
                            .is_some_and(|r| r.state() == RoomState::Joined)
                    } else {
                        false
                    }
                })
                .collect()
        }
        #[cfg(test)]
        {
            let _ = space_id;
            vec![]
        }
    }

    #[cfg(not(test))]
    pub fn get_room_summary(&self, room_id_or_alias: &str, via: &Vec<String>) -> String {
        use matrix_sdk::ruma::OwnedRoomOrAliasId;

        let Some(client) = self.client.clone() else {
            return String::new();
        };
        if room_id_or_alias.is_empty() {
            return String::new();
        }

        let id: OwnedRoomOrAliasId = match room_id_or_alias.try_into() {
            Ok(id) => id,
            Err(_) => return String::new(),
        };
        let seed = parse_server_names(via);

        let stop_rx = self.stop_rx.clone();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/get_summary".to_string(),
        );
        let json = self.rt.block_on(async move {
            // Route the MSC3266 preview through the same server hints the join
            // will use, so a federated room our homeserver doesn't know can
            // still be previewed. See `resolve_route_via`.
            let via = resolve_route_via(&client, &id, seed).await;
            tokio::select! {
                result = client.get_room_preview(&id, via) => {
                    match result {
                        Ok(preview) => serde_json::to_string(&RoomSummaryJson::from(preview))
                            .unwrap_or_default(),
                        Err(_) => String::new(),
                    }
                }
                _ = stop_fut(stop_rx) => String::new(),
                // A dead server named by a link must not hold the caller's
                // worker for as long as the request timeouts add up to.
                _ = tokio::time::sleep(SUMMARY_DEADLINE) => String::new(),
            }
        });
        if !json.is_empty() {
            use std::time::{SystemTime, UNIX_EPOCH};
            let now = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map(|d| d.as_secs() as i64)
                .unwrap_or(0);
            if let Some(ref conn) = *self.app_cache_db.lock() {
                super::backfill::store_room_summary_conn(conn, room_id_or_alias, &json, now);
            }
        }
        json
    }

    /// Fetch the MSC3266 room preview for a single unjoined space child.
    /// Returns a JSON-serialised `RoomSummaryJson`, or an empty string on
    /// failure (timeout after 30 s, server error, or stop signal).
    #[cfg(not(test))]
    pub fn get_space_child_summary(&self, space_id: &str, room_id: &str) -> String {
        use matrix_sdk::ruma::{OwnedRoomId, OwnedRoomOrAliasId};

        let Some(client) = self.client.clone() else {
            return String::new();
        };
        let Ok(rid) = OwnedRoomId::try_from(room_id) else {
            return String::new();
        };
        let Ok(space_room_id) = OwnedRoomId::try_from(space_id) else {
            return String::new();
        };
        let room_id_or_alias: OwnedRoomOrAliasId = rid.clone().into();
        let stop_rx = self.stop_rx.clone();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            format!("room_list/space_child/{}", room_id),
        );

        // Per-request deadline: a homeserver that never replies would otherwise
        // block block_on — and the C++ worker thread it runs on — forever.
        const PREVIEW_TIMEOUT_SECS: u64 = 30;

        let json = self.rt.block_on(async move {
            // Read via-server list from local space state — no network.
            let via = match client.get_room(&space_room_id) {
                Some(space_room) => space_child_via(&space_room, &rid).await,
                None => Vec::new(),
            };

            let result = tokio::select! {
                timed = tokio::time::timeout(
                    std::time::Duration::from_secs(PREVIEW_TIMEOUT_SECS),
                    client.get_room_preview(&room_id_or_alias, via),
                ) => timed.ok().and_then(|r| r.ok()).map(RoomSummaryJson::from),
                _ = stop_fut(stop_rx) => None,
            };

            match result {
                Some(s) => serde_json::to_string(&s).unwrap_or_default(),
                None => String::new(),
            }
        });
        if !json.is_empty() {
            use std::time::{SystemTime, UNIX_EPOCH};
            let now = SystemTime::now()
                .duration_since(UNIX_EPOCH)
                .map(|d| d.as_secs() as i64)
                .unwrap_or(0);
            if let Some(ref conn) = *self.app_cache_db.lock() {
                super::backfill::store_room_summary_conn(conn, room_id, &json, now);
            }
        }
        json
    }

    /// Async counterpart of `get_space_child_summary`. Spawns the fetch on the
    /// tokio runtime and fires `on_space_child_summary_ready(request_id, json)`
    /// on completion (empty string on failure or timeout). Does not pin a thread.
    #[cfg(not(test))]
    pub fn get_space_child_summary_async(&self, request_id: u64, space_id: &str, room_id: &str) {
        use matrix_sdk::ruma::{OwnedRoomId, OwnedRoomOrAliasId};

        let deliver = |json: String| {
            if let Some(ref h) = self.handler {
                let g = h.lock();
                g.on_space_child_summary_ready(request_id, &json);
            }
        };

        let Some(client) = self.client.clone() else {
            deliver(String::new());
            return;
        };
        let Ok(rid) = OwnedRoomId::try_from(room_id) else {
            deliver(String::new());
            return;
        };
        let Ok(space_room_id) = OwnedRoomId::try_from(space_id) else {
            deliver(String::new());
            return;
        };
        let room_id_or_alias: OwnedRoomOrAliasId = rid.clone().into();

        let handler = self.handler.clone();
        let stop_rx = self.stop_rx.clone();
        let app_cache_db = self.app_cache_db.clone();
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = self.in_flight_urls.clone();
        let room_id_owned = room_id.to_owned();
        let space_id_owned = space_id.to_owned();

        let handle = self.rt.spawn(async move {
            let json = {
                let _guard = super::InFlightGuard::new(
                    &in_flight,
                    &handler,
                    #[cfg(debug_assertions)]
                    &in_flight_urls,
                    #[cfg(debug_assertions)]
                    format!("room_list/space_child/{}", room_id_owned),
                );

                const PREVIEW_TIMEOUT_SECS: u64 = 30;

                let via = match client.get_room(&space_room_id) {
                    Some(space_room) => space_child_via(&space_room, &rid).await,
                    None => Vec::new(),
                };

                let result = tokio::select! {
                    timed = tokio::time::timeout(
                        std::time::Duration::from_secs(PREVIEW_TIMEOUT_SECS),
                        client.get_room_preview(&room_id_or_alias, via),
                    ) => timed.ok().and_then(|r| r.ok()).map(RoomSummaryJson::from),
                    _ = stop_fut(stop_rx) => None,
                };

                match result {
                    Some(s) => serde_json::to_string(&s).unwrap_or_default(),
                    None => String::new(),
                }
            }; // _guard drops here; inflight count decrements before callback

            if !json.is_empty() {
                use std::time::{SystemTime, UNIX_EPOCH};
                let now = SystemTime::now()
                    .duration_since(UNIX_EPOCH)
                    .map(|d| d.as_secs() as i64)
                    .unwrap_or(0);
                if let Some(ref conn) = *app_cache_db.lock() {
                    super::backfill::store_room_summary_conn(conn, &room_id_owned, &json, now);
                }
            }

            if let Some(h) = handler {
                let g = h.lock();
                g.on_space_child_summary_ready(request_id, &json);
            }
        });

        register_space_summary_task(
            &self.space_summary_tasks,
            space_id_owned,
            request_id,
            handle.abort_handle(),
        );
    }

    /// Abort every still-running `get_space_child_summary_async` fetch
    /// registered under `space_id`. Called when the user navigates away from a
    /// space so its still-pending unjoined-room preview fetches stop hitting
    /// the homeserver once their results can no longer be used.
    #[cfg(not(test))]
    pub fn cancel_space_summaries(&self, space_id: &str) {
        abort_space_summary_group(&self.space_summary_tasks, space_id);
    }

    #[cfg(test)]
    pub fn cancel_space_summaries(&self, _space_id: &str) {}

    #[cfg(test)]
    pub fn get_room_summary(&self, _room_id_or_alias: &str, _via: &Vec<String>) -> String {
        String::new()
    }

    #[cfg(test)]
    pub fn get_space_child_summary(&self, _space_id: &str, _room_id: &str) -> String {
        String::new()
    }

    #[cfg(test)]
    pub fn get_space_child_summary_async(&self, _request_id: u64, _space_id: &str, _room_id: &str) {
    }

    #[cfg(not(test))]
    pub fn get_cached_room_summary(&self, room_id: &str) -> String {
        let guard = self.app_cache_db.lock();
        let Some(ref conn) = *guard else {
            return String::new();
        };
        super::backfill::load_room_summary_conn(conn, room_id)
    }

    #[cfg(test)]
    pub fn get_cached_room_summary(&self, _room_id: &str) -> String {
        String::new()
    }

    #[cfg(not(test))]
    pub fn join_room(&self, room_id_or_alias: &str, via: &Vec<String>) -> String {
        use matrix_sdk::ruma::OwnedRoomOrAliasId;

        let Some(client) = self.client.clone() else {
            return String::new();
        };
        if room_id_or_alias.is_empty() {
            return String::new();
        }

        let id: OwnedRoomOrAliasId = match room_id_or_alias.try_into() {
            Ok(id) => id,
            Err(_) => return String::new(),
        };
        let seed = parse_server_names(via);
        let stop_rx = self.stop_rx.clone();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/join".to_string(),
        );
        self.rt.block_on(async move {
            let via = resolve_route_via(&client, &id, seed).await;
            tokio::select! {
                result = client.join_room_by_id_or_alias(&id, &via) => {
                    match result {
                        Ok(room) => room.room_id().to_string(),
                        Err(_)   => String::new(),
                    }
                }
                _ = stop_fut(stop_rx) => String::new(),
            }
        })
    }

    #[cfg(test)]
    pub fn join_room(&self, _room_id_or_alias: &str, _via: &Vec<String>) -> String {
        String::new()
    }

    /// Builds the ruma create-room request from `RoomCreateOptionsFfi`.
    /// Mirrors `Client::create_dm`'s own initial_state pattern for
    /// encryption (there's no `visibility`/`preset`/`room_alias_name` field
    /// on create_room's Request that maps to "encrypted" — it's set via an
    /// m.room.encryption initial_state event instead).
    ///
    /// `include_invite` lets the caller decide the invite strategy rather
    /// than this function guessing from `opts.invite_reason`: the two-step
    /// fallback (no MSC4491 support) needs `invite` left empty so those
    /// users are invited afterward via `invite_pending_with_reason` instead
    /// (createRoom's `invite` array has no per-invite reason slot — ruma's
    /// `Request` is `#[non_exhaustive]` with a fixed field list); the
    /// MSC4491 atomic path (`build_msc4491_create_room_body`) wants `invite`
    /// populated normally, since the reason rides along as an extra JSON key
    /// merged onto this same request's serialized body.
    fn build_create_room_request(
        opts: &crate::ffi::RoomCreateOptionsFfi,
        include_invite: bool,
    ) -> Result<matrix_sdk::ruma::api::client::room::create_room::v3::Request, String> {
        use matrix_sdk::ruma::api::client::room::{
            create_room::v3::{CreationContent, Request, RoomPreset},
            Visibility,
        };
        use matrix_sdk::ruma::events::{
            room::encryption::RoomEncryptionEventContent, InitialStateEvent,
        };
        use matrix_sdk::ruma::room::RoomType;
        use matrix_sdk::ruma::serde::Raw;
        use matrix_sdk::ruma::OwnedUserId;

        let mut invite = Vec::new();
        if include_invite {
            invite.reserve(opts.invite.len());
            for uid in &opts.invite {
                invite.push(
                    OwnedUserId::try_from(uid.as_str())
                        .map_err(|_| crate::client::text_code("invalid_user"))?,
                );
            }
        }

        let mut initial_state = Vec::new();
        if opts.encrypted {
            initial_state.push(
                InitialStateEvent::with_empty_state_key(
                    RoomEncryptionEventContent::with_recommended_defaults(),
                )
                .to_raw_any(),
            );
        }

        // MSC4196: private rooms start with calls enabled (an open m.call slot).
        // Not for public rooms, and a space is not somewhere to hold a call.
        if opts.visibility != "public" && !opts.is_space {
            initial_state.push(
                crate::client::rtc::mrtc_membership::slot_initial_state_event(opts.encrypted),
            );
        }

        let (visibility, preset) = if opts.visibility == "public" {
            (Visibility::Public, RoomPreset::PublicChat)
        } else {
            // Not TrustedPrivateChat, which gives every invitee the creator's
            // power level. That one is for DMs only.
            (Visibility::Private, RoomPreset::PrivateChat)
        };

        // `Request` is #[non_exhaustive] (from the `#[request]` macro), so
        // it can't be built with struct-literal syntax outside this crate —
        // even with a `..base` — only via Request::new() + field mutation.
        let mut request = Request::new();
        request.name = (!opts.name.is_empty()).then(|| opts.name.clone());
        request.topic = (!opts.topic.is_empty()).then(|| opts.topic.clone());
        request.room_alias_name =
            (!opts.room_alias_local_part.is_empty()).then(|| opts.room_alias_local_part.clone());
        request.visibility = visibility;
        request.preset = Some(preset);
        request.invite = invite;
        request.initial_state = initial_state;
        // `is_space`/`is_call_room` both map to creation_content.type — at
        // most one is ever set from the UI (CreateRoomView's combo picks
        // one mode), but if both were somehow set, a space room_type wins
        // since it's the one exposed as a user-facing choice.
        // MSC3417: mark this as a dedicated call room via
        // creation_content.type. Unstable prefix "org.matrix.msc3417.call"
        // until the MSC stabilises (ruma's RoomType::Call, behind the
        // "unstable-msc3417" feature).
        if opts.is_space || opts.is_call_room {
            let mut creation_content = CreationContent::new();
            creation_content.room_type = Some(if opts.is_space {
                RoomType::Space
            } else {
                RoomType::Call
            });
            request.creation_content =
                Some(Raw::new(&creation_content).map_err(|e| e.to_string())?);
        }
        Ok(request)
    }

    /// Builds the JSON body for an atomic MSC4491 createRoom call: the same
    /// fields `build_create_room_request` would set (with `invite`
    /// populated normally), plus the one extra unstable key the MSC adds.
    /// Pure/no I/O — the actual HTTP send lives in
    /// `send_msc4491_create_room`.
    ///
    /// `create_room::v3::Request` itself only derives `Serialize` behind
    /// ruma's `client`/`server` request-macro feature split (not enabled
    /// for our dependency on `ruma-client-api`), so the whole struct can't
    /// be serialized directly — confirmed by trying exactly that and
    /// getting a compile error. Its individual field *types*
    /// (`Visibility`, `RoomPreset`, `Vec<OwnedUserId>`,
    /// `Vec<Raw<AnyInitialStateEvent>>`) serialize unconditionally, though
    /// (they come from ruma's separate, always-on `StringEnum`/`Raw`
    /// machinery), so this builds the request via `build_create_room_request`
    /// as usual and then re-serializes it field-by-field instead of as one
    /// aggregate value.
    fn build_msc4491_create_room_body(
        opts: &crate::ffi::RoomCreateOptionsFfi,
    ) -> Result<serde_json::Value, String> {
        let request = Self::build_create_room_request(opts, true)?;
        let mut body = serde_json::json!({
            "visibility": request.visibility,
            "invite": request.invite,
            "initial_state": request.initial_state,
        });
        if let Some(name) = &request.name {
            body["name"] = serde_json::json!(name);
        }
        if let Some(topic) = &request.topic {
            body["topic"] = serde_json::json!(topic);
        }
        if let Some(alias) = &request.room_alias_name {
            body["room_alias_name"] = serde_json::json!(alias);
        }
        if let Some(preset) = &request.preset {
            body["preset"] = serde_json::json!(preset);
        }
        if let Some(creation_content) = &request.creation_content {
            body["creation_content"] = serde_json::json!(creation_content);
        }
        body["uk.timedout.msc4491.invite_reason"] = serde_json::json!(opts.invite_reason);
        Ok(body)
    }

    /// Sends an already-built MSC4491 createRoom body (see
    /// `build_msc4491_create_room_body`), bypassing `matrix_sdk::Client::send`'s
    /// typed path (which has no field for the unstable key) via the same raw
    /// `reqwest::Client` this crate already uses for other unstable/custom
    /// endpoints (see `profile_fields.rs`, `session.rs`). Returns the new
    /// room's ID, or an error message on any non-2xx response or network
    /// failure — deliberately no fallback to the two-step path here: a
    /// failure from a server that just advertised support is a real error,
    /// not a signal to switch strategies. Body-building is kept separate
    /// (and synchronous, at the call site) so an invalid invitee ID fails
    /// fast without spawning a task, matching this file's other async
    /// methods (e.g. `invite_user_async`).
    ///
    /// `pub(super)` — generic enough (client/http/body in, room-id-or-error
    /// out) to be reused as-is by `account.rs`'s DM-with-reason path, same
    /// cross-module visibility rationale as `invite_user_with_reason`.
    #[cfg(not(test))]
    pub(super) async fn send_msc4491_create_room(
        client: &matrix_sdk::Client,
        http: &reqwest::Client,
        body: serde_json::Value,
    ) -> Result<String, String> {
        let base = client.homeserver().to_string();
        let base = base.trim_end_matches('/');
        let access_token = client.access_token().unwrap_or_default();

        let resp = http
            .post(format!("{base}/_matrix/client/v3/createRoom"))
            .bearer_auth(&access_token)
            .json(&body)
            .send()
            .await
            .map_err(|e| crate::client::text_code_arg("network_error", e))?;

        if !resp.status().is_success() {
            let status = resp.status();
            let text = resp.text().await.unwrap_or_default();
            return Err(crate::client::text_code_arg(
                "server_error",
                format!("{status}: {text}"),
            ));
        }

        let resp_json: serde_json::Value = resp.json().await.map_err(|e| e.to_string())?;
        resp_json["room_id"]
            .as_str()
            .map(str::to_owned)
            .ok_or_else(|| "createRoom response missing room_id".to_owned())
    }

    /// Invites `user_id` to `room` with a visible `reason`, following the
    /// stable, already-implemented `POST /rooms/{roomId}/invite` field
    /// (`InviteUserId::reason`) — `matrix_sdk::Room::invite_user_by_id`
    /// doesn't expose a reason parameter (unlike its `ban_user`/`kick_user`
    /// siblings), so this hand-rolls the equivalent request. Behaviorally
    /// equivalent to `invite_user_by_id`: the one thing it skips,
    /// `share_room_history`, is only ever invoked when
    /// `enable_share_history_on_invite` is set on the `Client`, which this
    /// crate never does; `mark_members_missing()` (the other post-invite
    /// step, guarding against UTDs from a stale member list) is still called
    /// here since it's `pub` on `matrix_sdk_base::room::Room`, reachable
    /// through `matrix_sdk::Room`'s `Deref`.
    ///
    /// `pub(super)` — also called directly from `invite_user_async` below,
    /// and from `account.rs`'s DM-with-reason path (a sibling module of
    /// `room_list` under `client`, hence a descendant of `client` and
    /// covered by this visibility).
    #[cfg(not(test))]
    pub(super) async fn invite_user_with_reason(
        room: &matrix_sdk::Room,
        user_id: &matrix_sdk::ruma::UserId,
        reason: &str,
    ) -> matrix_sdk::Result<()> {
        use matrix_sdk::ruma::api::client::membership::invite_user::v3::{
            InvitationRecipient, InviteUserId, Request,
        };

        // `InviteUserId` is #[non_exhaustive] like `Request` above — build via
        // `::new()` then mutate the field.
        let mut invitee = InviteUserId::new(user_id.to_owned());
        invitee.reason = Some(reason.to_owned());
        let request = Request::new(
            room.room_id().to_owned(),
            InvitationRecipient::UserId(invitee),
        );
        room.client().send(request).await?;
        room.mark_members_missing();
        Ok(())
    }

    /// Invites everyone in `opts.invite` to `room` with `opts.invite_reason`,
    /// once the room itself has already been created. No-op if `invite` or
    /// `invite_reason` is empty (the invitees were already included in the
    /// createRoom request in that case — see `build_create_room_request`).
    /// Per-invitee failures (bad user ID, homeserver rejection) are swallowed
    /// rather than failing the whole creation, matching `invite_user_async`'s
    /// existing fire-and-forget tolerance.
    #[cfg(not(test))]
    async fn invite_pending_with_reason(
        room: &matrix_sdk::Room,
        opts: &crate::ffi::RoomCreateOptionsFfi,
    ) {
        use matrix_sdk::ruma::UserId;

        if opts.invite_reason.is_empty() {
            return;
        }
        for uid in &opts.invite {
            if let Ok(user_id) = UserId::parse(uid.as_str()) {
                let _ = Self::invite_user_with_reason(room, &user_id, &opts.invite_reason).await;
            }
        }
    }

    /// Create a new room. Returns the canonical room ID on success, or an
    /// empty string on error (invalid options / invitee ID / homeserver
    /// rejection). Blocks the calling thread — call from a worker thread.
    #[cfg(not(test))]
    pub fn create_room(&self, options: crate::ffi::RoomCreateOptionsFfi) -> String {
        let Some(client) = self.client.clone() else {
            return String::new();
        };

        if !options.invite_reason.is_empty() && *self.supports_invite_reason.read().unwrap() {
            let Ok(body) = Self::build_msc4491_create_room_body(&options) else {
                return String::new();
            };
            let http = self.http_client.clone();
            let _guard = super::InFlightGuard::new(
                &self.in_flight,
                &self.handler,
                #[cfg(debug_assertions)]
                &self.in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/create_room".to_string(),
            );
            return self.rt.block_on(async move {
                Self::send_msc4491_create_room(&client, &http, body)
                    .await
                    .unwrap_or_default()
            });
        }

        let Ok(request) =
            Self::build_create_room_request(&options, options.invite_reason.is_empty())
        else {
            return String::new();
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/create_room".to_string(),
        );
        self.rt.block_on(async move {
            match client.create_room(request).await {
                Ok(room) => {
                    Self::invite_pending_with_reason(&room, &options).await;
                    room.room_id().to_string()
                }
                Err(_) => String::new(),
            }
        })
    }

    #[cfg(test)]
    pub fn create_room(&self, _options: crate::ffi::RoomCreateOptionsFfi) -> String {
        String::new()
    }

    /// Non-blocking counterpart. Spawns the create as a tokio task; result
    /// delivered via `IEventHandler::on_room_action_complete(request_id, ok,
    /// created_room_id, message)` — reuses join's callback shape since it
    /// fits exactly (ok/room_id/message, no extra data needed for v1).
    #[cfg(not(test))]
    pub fn create_room_async(&self, request_id: u64, options: crate::ffi::RoomCreateOptionsFfi) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();
        let deliver = move |ok: bool, room_id: &str, msg: &str| {
            if let Some(h) = &handler {
                let g = h.lock();
                g.on_room_action_complete(request_id, ok, room_id, msg);
            }
        };

        if !options.invite_reason.is_empty() && *self.supports_invite_reason.read().unwrap() {
            let body = match Self::build_msc4491_create_room_body(&options) {
                Ok(b) => b,
                Err(e) => {
                    deliver(false, "", &e);
                    return;
                }
            };
            let http = self.http_client.clone();
            let in_flight = self.in_flight.clone();
            #[cfg(debug_assertions)]
            let in_flight_urls = Arc::clone(&self.in_flight_urls);
            let handler_for_guard = self.handler.clone();
            self.rt.spawn(async move {
                let _guard = super::InFlightGuard::new(
                    &in_flight,
                    &handler_for_guard,
                    #[cfg(debug_assertions)]
                    &in_flight_urls,
                    #[cfg(debug_assertions)]
                    "room_list/create_room".to_string(),
                );
                match Self::send_msc4491_create_room(&client, &http, body).await {
                    Ok(room_id) => deliver(true, &room_id, ""),
                    Err(e) => deliver(false, "", &e),
                }
            });
            return;
        }

        let request =
            match Self::build_create_room_request(&options, options.invite_reason.is_empty()) {
                Ok(r) => r,
                Err(e) => {
                    deliver(false, "", &e);
                    return;
                }
            };

        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/create_room".to_string(),
            );
            match client.create_room(request).await {
                Ok(room) => {
                    Self::invite_pending_with_reason(&room, &options).await;
                    deliver(true, &room.room_id().to_string(), "");
                }
                Err(e) => deliver(false, "", &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn create_room_async(&self, _request_id: u64, _options: crate::ffi::RoomCreateOptionsFfi) {}

    // -----------------------------------------------------------------------
    // Room management
    // -----------------------------------------------------------------------

    /// Leave a room. Blocks the calling thread — call from a worker thread.
    #[cfg(not(test))]
    pub fn leave_room(&self, room_id: &str) -> OpResult {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/leave".to_string(),
        );
        match self.rt.block_on(room.leave()) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn leave_room(&self, _room_id: &str) -> OpResult {
        err("not logged in")
    }

    // ------------------------------------------------------------------
    // Non-blocking async variants — frees the calling C++ thread immediately
    // ------------------------------------------------------------------

    #[cfg(not(test))]
    pub fn accept_invite_async(&self, request_id: u64, room_id: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();
        let room_id_str = room_id.to_owned();

        let deliver = {
            let handler = handler.clone();
            move |ok: bool, joined: &str, msg: &str| {
                if let Some(h) = &handler {
                    {
                        let g = h.lock();
                        g.on_room_action_complete(request_id, ok, joined, msg);
                    }
                }
            }
        };

        let room_id_parsed: OwnedRoomId = match room_id_str.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, "", &format!("invalid room id: {e}"));
                return;
            }
        };

        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/accept_invite".to_string(),
            );
            let Some(room) = client.get_room(&room_id_parsed) else {
                deliver(false, "", &crate::client::text_code("room_not_found"));
                return;
            };
            let was_direct = room.is_direct().await.unwrap_or(false);
            match room.join().await {
                Ok(_) => {
                    if was_direct {
                        let _ = room.set_is_direct(true).await;
                    }
                    deliver(true, &room_id_str, "");
                }
                Err(e) => deliver(false, "", &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn accept_invite_async(&self, _request_id: u64, _room_id: &str) {}

    #[cfg(not(test))]
    pub fn decline_invite_async(&self, request_id: u64, room_id: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let room_id_parsed: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => return,
        };
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        let handler = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/decline_invite".to_string(),
            );
            let result = match client.get_room(&room_id_parsed) {
                Some(room) => room.leave().await.map_err(|e| e.to_string()),
                None => Err(crate::client::text_code("room_not_found")),
            };
            deliver_room_action(&handler, request_id, result);
        });
    }

    #[cfg(test)]
    pub fn decline_invite_async(&self, _request_id: u64, _room_id: &str) {}

    #[cfg(not(test))]
    pub fn block_invite_async(&self, request_id: u64, room_id: &str, inviter_user_id: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let room_id_parsed: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => return,
        };
        let Ok(uid) = matrix_sdk::ruma::UserId::parse(inviter_user_id) else {
            return;
        };
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        let handler = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/block_invite".to_string(),
            );
            let left = match client.get_room(&room_id_parsed) {
                Some(room) => room.leave().await.map_err(|e| e.to_string()),
                None => Err(crate::client::text_code("room_not_found")),
            };
            // Ignore the sender even when leaving failed.
            let ignored = client
                .account()
                .ignore_user(&uid)
                .await
                .map_err(|e| e.to_string());
            deliver_room_action(&handler, request_id, left.and(ignored));
        });
    }

    #[cfg(test)]
    pub fn block_invite_async(&self, _request_id: u64, _room_id: &str, _inviter_user_id: &str) {}

    // ------------------------------------------------------------------
    // Knock request actions (MSC2403, admin side) — accept/decline mirror
    // accept_invite_async/decline_invite_async above, but act on a specific
    // `user_id` who knocked rather than on the caller's own invite.
    // ------------------------------------------------------------------

    /// Non-blocking accept: invites `user_id` into `room_id` (the same
    /// effect as matrix-sdk's `KnockRequest::accept()`). Delivers the
    /// result via `on_room_action_complete`.
    #[cfg(not(test))]
    pub fn accept_knock_request_async(&self, request_id: u64, room_id: &str, user_id: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();
        let room_id_str = room_id.to_owned();

        let deliver = move |ok: bool, joined: &str, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_room_action_complete(request_id, ok, joined, msg);
                }
            }
        };

        let room_id_parsed: OwnedRoomId = match room_id_str.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, "", &format!("invalid room id: {e}"));
                return;
            }
        };
        let Ok(uid) = matrix_sdk::ruma::UserId::parse(user_id) else {
            deliver(false, "", &crate::client::text_code("invalid_user"));
            return;
        };

        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/accept_knock".to_string(),
            );
            let Some(room) = client.get_room(&room_id_parsed) else {
                deliver(false, "", &crate::client::text_code("room_not_found"));
                return;
            };
            match room.invite_user_by_id(&uid).await {
                Ok(_) => deliver(true, &room_id_str, ""),
                Err(e) => deliver(false, "", &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn accept_knock_request_async(&self, _request_id: u64, _room_id: &str, _user_id: &str) {}

    /// Non-blocking decline: kicks `user_id` from `room_id` with an optional
    /// reason (the same effect as matrix-sdk's `KnockRequest::decline()`).
    /// Spawns as a tokio task; no callback — failures are logged internally,
    /// mirroring `decline_invite_async`.
    #[cfg(not(test))]
    pub fn decline_knock_request_async(
        &self,
        request_id: u64,
        room_id: &str,
        user_id: &str,
        reason: &str,
    ) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let room_id_parsed: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => return,
        };
        let Ok(uid) = matrix_sdk::ruma::UserId::parse(user_id) else {
            return;
        };
        let reason_owned = (!reason.is_empty()).then(|| reason.to_owned());
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        let handler = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/decline_knock".to_string(),
            );
            let result = match client.get_room(&room_id_parsed) {
                Some(room) => room
                    .kick_user(&uid, reason_owned.as_deref())
                    .await
                    .map_err(|e| e.to_string()),
                None => Err(crate::client::text_code("room_not_found")),
            };
            deliver_room_action(&handler, request_id, result);
        });
    }

    #[cfg(test)]
    pub fn decline_knock_request_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _user_id: &str,
        _reason: &str,
    ) {
    }

    /// Non-blocking decline-and-ban: bans `user_id` from `room_id` with an
    /// optional reason (the same effect as matrix-sdk's
    /// `KnockRequest::decline_and_ban()`). Spawns as a tokio task; no
    /// callback — the outcome arrives as `on_room_action_complete`.
    #[cfg(not(test))]
    pub fn decline_and_ban_knock_request_async(
        &self,
        request_id: u64,
        room_id: &str,
        user_id: &str,
        reason: &str,
    ) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let room_id_parsed: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => return,
        };
        let Ok(uid) = matrix_sdk::ruma::UserId::parse(user_id) else {
            return;
        };
        let reason_owned = (!reason.is_empty()).then(|| reason.to_owned());
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        let handler = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/decline_and_ban_knock".to_string(),
            );
            let result = match client.get_room(&room_id_parsed) {
                Some(room) => room
                    .ban_user(&uid, reason_owned.as_deref())
                    .await
                    .map_err(|e| e.to_string()),
                None => Err(crate::client::text_code("room_not_found")),
            };
            deliver_room_action(&handler, request_id, result);
        });
    }

    #[cfg(test)]
    pub fn decline_and_ban_knock_request_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _user_id: &str,
        _reason: &str,
    ) {
    }

    #[cfg(not(test))]
    pub fn join_room_async(&self, request_id: u64, room_id_or_alias: &str, via: &Vec<String>) {
        use matrix_sdk::ruma::OwnedRoomOrAliasId;

        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();
        let id_str = room_id_or_alias.to_owned();
        let seed = parse_server_names(via);
        let stop_rx = self.stop_rx.clone();

        let deliver = move |ok: bool, joined: &str, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_room_action_complete(request_id, ok, joined, msg);
                }
            }
        };

        let id: OwnedRoomOrAliasId = match id_str.as_str().try_into() {
            Ok(id) => id,
            Err(_) => {
                deliver(false, "", &crate::client::text_code("invalid_room"));
                return;
            }
        };

        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/join".to_string(),
            );
            // Route the join through the permalink's `?via=` hints, the
            // space's `m.space.child` servers, and the room/alias domain so a
            // room our homeserver doesn't already know is still reachable —
            // see `resolve_route_via`.
            let via = resolve_route_via(&client, &id, seed).await;
            let result = tokio::select! {
                r = client.join_room_by_id_or_alias(&id, &via) => match r {
                    Ok(room) => Ok(room.room_id().to_string()),
                    // Surface the homeserver's real error (M_NOT_FOUND, "No
                    // known servers", …) — the only diagnostic the UI shows.
                    Err(e) => Err(e.to_string()),
                },
                _ = stop_fut(stop_rx) => Err("cancelled".to_string()),
            };
            match result {
                Ok(joined_id) => deliver(true, &joined_id, ""),
                Err(msg) => deliver(false, "", &msg),
            }
        });
    }

    #[cfg(test)]
    pub fn join_room_async(&self, _request_id: u64, _room_id_or_alias: &str, _via: &Vec<String>) {}

    /// Non-blocking knock (MSC2403). Mirrors `join_room_async` exactly,
    /// except it calls `Client::knock` instead of `join_room_by_id_or_alias`
    /// and forwards the caller-supplied reason. Delivers the result via
    /// `on_room_action_complete`.
    #[cfg(not(test))]
    pub fn knock_room_async(
        &self,
        request_id: u64,
        room_id_or_alias: &str,
        reason: &str,
        via: &Vec<String>,
    ) {
        use matrix_sdk::ruma::OwnedRoomOrAliasId;

        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();
        let id_str = room_id_or_alias.to_owned();
        let reason_opt = if reason.is_empty() {
            None
        } else {
            Some(reason.to_owned())
        };
        let seed = parse_server_names(via);
        let stop_rx = self.stop_rx.clone();

        let deliver = move |ok: bool, room_id: &str, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_room_action_complete(request_id, ok, room_id, msg);
                }
            }
        };

        let id: OwnedRoomOrAliasId = match id_str.as_str().try_into() {
            Ok(id) => id,
            Err(_) => {
                deliver(false, "", &crate::client::text_code("invalid_room"));
                return;
            }
        };
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/knock".to_string(),
            );
            // `via` tells our own homeserver which server to route the
            // federated knock through when it doesn't already know the room
            // (the common case for a knock). Sources, priority order: the
            // permalink's `?via=` params, the space's `m.space.child` servers,
            // then the room id/alias domain. Without this, knocking on a room
            // our server has no prior knowledge of fails silently server-side.
            let via = resolve_route_via(&client, &id, seed).await;
            let result = tokio::select! {
                r = client.knock(id, reason_opt, via) => Some(r),
                _ = stop_fut(stop_rx) => None,
            };
            match result {
                Some(Ok(room)) => deliver(true, &room.room_id().to_string(), ""),
                // Surface the SDK's actual error (usually the homeserver's
                // M_FORBIDDEN/M_UNSUPPORTED_ROOM_VERSION message) instead of
                // a generic string — this is the only diagnostic the UI ever
                // shows for a failed knock.
                Some(Err(e)) => deliver(false, "", &e.to_string()),
                None => deliver(false, "", "cancelled"),
            }
        });
    }

    #[cfg(test)]
    pub fn knock_room_async(
        &self,
        _request_id: u64,
        _room_id_or_alias: &str,
        _reason: &str,
        _via: &Vec<String>,
    ) {
    }

    #[cfg(not(test))]
    pub fn leave_room_async(&self, request_id: u64, room_id: &str) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();
        let room_id_str = room_id.to_owned();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_room_action_complete(request_id, ok, "", msg);
                }
            }
        };

        let room_id_parsed: OwnedRoomId = match room_id_str.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, &format!("invalid room id: {e}"));
                return;
            }
        };

        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/leave".to_string(),
            );
            let Some(room) = client.get_room(&room_id_parsed) else {
                deliver(false, &crate::client::text_code("room_not_found"));
                return;
            };
            match room.leave().await {
                Ok(_) => deliver(true, ""),
                Err(e) => deliver(false, &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn leave_room_async(&self, _request_id: u64, _room_id: &str) {}

    /// True iff the current user's power level meets the requirement for
    /// sending m.space.child in this space (not the child room). Cached
    /// read — no network round-trip. False on any uncertainty (not a
    /// space, not logged in, room not found). Used to gate the
    /// drag-drop/add-remove UI before attempting a mutation — the
    /// homeserver remains the actual enforcement point. Mirrors
    /// can_set_room_power_levels.
    #[cfg(not(test))]
    pub fn can_edit_space_children(&self, space_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(space_id_parsed) = space_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&space_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::SpaceChild),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_edit_space_children(&self, _space_id: &str) -> bool {
        false
    }

    /// Add `room_id` as a child of `space_id` by sending an m.space.child
    /// state event (state_key = room_id) with a non-empty `via` list — or
    /// update an existing child's via list if one is already present.
    /// `via` supplies extra routing server-name hints (e.g. from a
    /// permalink); resolved through the same priority order
    /// (caller-supplied seed, then a joined space's existing hints, then
    /// the room's own domain) join_room_async/knock_room_async already
    /// use, via resolve_route_via. Requires permission to send
    /// m.space.child in the space (not the child room) — see
    /// can_edit_space_children for a cheap client-side pre-check; the
    /// homeserver remains the actual enforcement point. Non-blocking;
    /// result delivered via IEventHandler::on_room_action_complete(
    /// request_id, ok, "", message).
    #[cfg(not(test))]
    pub fn add_room_to_space_async(
        &self,
        request_id: u64,
        space_id: &str,
        room_id: &str,
        via: &Vec<String>,
    ) {
        use matrix_sdk::ruma::events::space::child::SpaceChildEventContent;
        use matrix_sdk::ruma::RoomOrAliasId;

        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                let g = h.lock();
                g.on_room_action_complete(request_id, ok, "", msg);
            }
        };

        let space_room_id: OwnedRoomId = match space_id.parse() {
            Ok(id) => id,
            Err(_) => {
                deliver(false, "invalid space id");
                return;
            }
        };
        let child_room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => {
                deliver(false, "invalid room id");
                return;
            }
        };
        let Some(space_room) = client.get_room(&space_room_id) else {
            deliver(false, &crate::client::text_code("space_not_found"));
            return;
        };

        let seed = parse_server_names(via);
        let in_flight = self.in_flight.clone();
        let handler_for_guard = self.handler.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);

        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/add_space_child".to_string(),
            );

            // Route hints: caller-supplied seed, then the child room's own
            // domain (resolve_route_via also scans joined spaces' existing
            // via hints, which is harmless here even though this *is* the
            // space doing the adding).
            let target: &RoomOrAliasId = (&*child_room_id).into();
            let resolved_via = resolve_route_via(&client, target, seed).await;
            // An m.space.child with an empty `via` is a removal; never send one
            // as an "add" (the server accepts it silently).
            if resolved_via.is_empty() {
                deliver(false, &crate::client::text_code("no_route_server"));
                return;
            }
            let content = SpaceChildEventContent::new(resolved_via);

            match space_room
                .send_state_event_for_key(&child_room_id, content)
                .await
            {
                Ok(_) => deliver(true, ""),
                Err(e) => deliver(false, &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn add_room_to_space_async(
        &self,
        _request_id: u64,
        _space_id: &str,
        _room_id: &str,
        _via: &Vec<String>,
    ) {
    }

    /// Remove `room_id` as a child of `space_id` by sending an
    /// m.space.child state event (state_key = room_id) with an empty via
    /// list — per the Matrix spec this invalidates the child, identically
    /// to how space_children_all already treats via.is_empty() as "not a
    /// child" (no raw-JSON escape hatch needed; SpaceChildEventContent's
    /// `via` field has no skip_serializing_if). Requires permission to
    /// send m.space.child in the space. Non-blocking; result delivered via
    /// IEventHandler::on_room_action_complete(request_id, ok, "",
    /// message).
    #[cfg(not(test))]
    pub fn remove_room_from_space_async(&self, request_id: u64, space_id: &str, room_id: &str) {
        use matrix_sdk::ruma::events::space::child::SpaceChildEventContent;

        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                let g = h.lock();
                g.on_room_action_complete(request_id, ok, "", msg);
            }
        };

        let space_room_id: OwnedRoomId = match space_id.parse() {
            Ok(id) => id,
            Err(_) => {
                deliver(false, "invalid space id");
                return;
            }
        };
        let child_room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => {
                deliver(false, "invalid room id");
                return;
            }
        };
        let Some(space_room) = client.get_room(&space_room_id) else {
            deliver(false, &crate::client::text_code("space_not_found"));
            return;
        };

        let in_flight = self.in_flight.clone();
        let handler_for_guard = self.handler.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);

        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/remove_space_child".to_string(),
            );

            let content = SpaceChildEventContent::new(Vec::new());
            match space_room
                .send_state_event_for_key(&child_room_id, content)
                .await
            {
                Ok(_) => deliver(true, ""),
                Err(e) => deliver(false, &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn remove_room_from_space_async(&self, _request_id: u64, _space_id: &str, _room_id: &str) {}

    #[cfg(not(test))]
    pub fn invite_user_async(&self, request_id: u64, room_id: &str, user_id: &str, reason: &str) {
        use matrix_sdk::ruma::UserId;
        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_room_action_complete(request_id, ok, "", msg);
                }
            }
        };

        let room_id_parsed: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, &format!("invalid room id: {e}"));
                return;
            }
        };
        let uid = match UserId::parse(user_id) {
            Ok(uid) => uid,
            Err(_) => {
                deliver(false, &crate::client::text_code("invalid_user"));
                return;
            }
        };
        let reason = reason.to_owned();
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/invite_user".to_string(),
            );
            let Some(room) = client.get_room(&room_id_parsed) else {
                deliver(false, &crate::client::text_code("room_not_found"));
                return;
            };
            let result = if reason.is_empty() {
                room.invite_user_by_id(&uid).await
            } else {
                Self::invite_user_with_reason(&room, &uid, &reason).await
            };
            match result {
                Ok(_) => deliver(true, ""),
                Err(e) => deliver(false, &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn invite_user_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _user_id: &str,
        _reason: &str,
    ) {
    }

    /// Non-blocking kick. Spawns as a tokio task; result delivered via
    /// on_room_action_complete(request_id, ok, "", message). `reason` empty =
    /// no reason.
    #[cfg(not(test))]
    pub fn kick_user_async(&self, request_id: u64, room_id: &str, user_id: &str, reason: &str) {
        self.moderate_user_async(request_id, room_id, user_id, reason, Moderation::Kick);
    }

    #[cfg(test)]
    pub fn kick_user_async(&self, _request_id: u64, _room_id: &str, _user_id: &str, _reason: &str) {
    }

    /// Non-blocking ban. Same delivery contract as `kick_user_async`.
    #[cfg(not(test))]
    pub fn ban_user_async(&self, request_id: u64, room_id: &str, user_id: &str, reason: &str) {
        self.moderate_user_async(request_id, room_id, user_id, reason, Moderation::Ban);
    }

    #[cfg(test)]
    pub fn ban_user_async(&self, _request_id: u64, _room_id: &str, _user_id: &str, _reason: &str) {}

    /// Non-blocking unban. Same delivery contract as `kick_user_async`.
    #[cfg(not(test))]
    pub fn unban_user_async(&self, request_id: u64, room_id: &str, user_id: &str, reason: &str) {
        self.moderate_user_async(request_id, room_id, user_id, reason, Moderation::Unban);
    }

    #[cfg(test)]
    pub fn unban_user_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _user_id: &str,
        _reason: &str,
    ) {
    }

    /// Shared body of kick_user_async/ban_user_async/unban_user_async.
    #[cfg(not(test))]
    fn moderate_user_async(
        &self,
        request_id: u64,
        room_id: &str,
        user_id: &str,
        reason: &str,
        action: Moderation,
    ) {
        use matrix_sdk::ruma::UserId;
        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_room_action_complete(request_id, ok, "", msg);
                }
            }
        };

        let room_id_parsed: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, &format!("invalid room id: {e}"));
                return;
            }
        };
        let uid = match UserId::parse(user_id) {
            Ok(uid) => uid,
            Err(_) => {
                deliver(false, &crate::client::text_code("invalid_user"));
                return;
            }
        };
        let reason_owned = (!reason.is_empty()).then(|| reason.to_owned());
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                match action {
                    Moderation::Kick => "room_list/kick_user",
                    Moderation::Ban => "room_list/ban_user",
                    Moderation::Unban => "room_list/unban_user",
                }
                .to_string(),
            );
            let Some(room) = client.get_room(&room_id_parsed) else {
                deliver(false, &crate::client::text_code("room_not_found"));
                return;
            };
            let reason = reason_owned.as_deref();
            let result = match action {
                Moderation::Kick => room.kick_user(&uid, reason).await,
                Moderation::Ban => room.ban_user(&uid, reason).await,
                Moderation::Unban => room.unban_user(&uid, reason).await,
            };
            match result {
                Ok(_) => deliver(true, ""),
                Err(e) => deliver(false, &e.to_string()),
            }
        });
    }

    /// Non-blocking change of one member's power level (a level equal to
    /// `users_default` removes the explicit entry). Spawns as a tokio task;
    /// result delivered via on_room_action_complete(request_id, ok, "",
    /// message).
    #[cfg(not(test))]
    pub fn set_user_power_level_async(
        &self,
        request_id: u64,
        room_id: &str,
        user_id: &str,
        level: i64,
    ) {
        use matrix_sdk::ruma::{Int, UserId};
        let Some(client) = self.client.clone() else {
            return;
        };
        let handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_room_action_complete(request_id, ok, "", msg);
                }
            }
        };

        let room_id_parsed: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, &format!("invalid room id: {e}"));
                return;
            }
        };
        let uid = match UserId::parse(user_id) {
            Ok(uid) => uid,
            Err(_) => {
                deliver(false, &crate::client::text_code("invalid_user"));
                return;
            }
        };
        let Some(int) = Int::new(level) else {
            deliver(false, "invalid power level");
            return;
        };
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/set_user_power_level".to_string(),
            );
            let Some(room) = client.get_room(&room_id_parsed) else {
                deliver(false, &crate::client::text_code("room_not_found"));
                return;
            };
            // Edit the server's copy: the cached one can lag another admin's
            // change, which writing it back would revert.
            let content = async {
                use matrix_sdk::ruma::api::client::state::get_state_event_for_key;
                use matrix_sdk::ruma::events::room::power_levels::RoomPowerLevelsEventContent;
                use matrix_sdk::ruma::events::StateEventType;
                let request = get_state_event_for_key::v3::Request::new(
                    room_id_parsed.clone(),
                    StateEventType::RoomPowerLevels,
                    String::new(),
                );
                let response = client.send(request).await.map_err(|e| e.to_string())?;
                serde_json::from_str::<RoomPowerLevelsEventContent>(response.event_or_content.get())
                    .map_err(|e| e.to_string())
            };
            let mut content = match content.await {
                Ok(c) => c,
                Err(e) => return deliver(false, &e),
            };
            if int == content.users_default {
                content.users.remove(&uid);
            } else {
                content.users.insert(uid, int);
            }
            match room.send_state_event(content).await {
                Ok(_) => deliver(true, ""),
                Err(e) => deliver(false, &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn set_user_power_level_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _user_id: &str,
        _level: i64,
    ) {
    }

    /// Fetch the joined member list for a room. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn get_room_members(&self, room_id: &str) -> Vec<crate::ffi::RoomMember> {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return Vec::new();
        };
        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => return Vec::new(),
        };
        let Some(room) = client.get_room(&room_id) else {
            return Vec::new();
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/get_members".to_string(),
        );
        // `members_no_sync`, never `members`: the latter calls `sync_members()`
        // first, which fires a `GET /rooms/{id}/members` with no timeout when the
        // lazy-loaded member list is incomplete (every freshly joined room). This
        // runs in a serial per-room sweep (`build_known_users_roster_`) under the
        // shared FFI lock, so one stalled fetch there freezes the whole UI. The
        // roster is a best-effort local convenience — cache-only is correct here;
        // members fill in as sync progresses.
        use matrix_sdk::ruma::events::room::power_levels::UserPowerLevel;

        let service_members = room.service_members().unwrap_or_default();
        match self
            .rt
            .block_on(room.members_no_sync(matrix_sdk::RoomMemberships::JOIN))
        {
            Ok(members) => members
                .into_iter()
                .map(|m| {
                    // `RoomMember::power_level()` delegates to ruma's
                    // `RoomPowerLevels::for_user` internally (NOT a hand-rolled
                    // `users`/`users_default` lookup — see `room_own_power_level`
                    // above for why that matters for room v12+ creators).
                    let power_level = match m.power_level() {
                        UserPowerLevel::Infinite => i64::MAX,
                        UserPowerLevel::Int(v) => i64::from(v),
                        _ => i64::MAX,
                    };
                    crate::ffi::RoomMember {
                        user_id: m.user_id().to_string(),
                        display_name: m
                            .display_name()
                            .map(str::to_owned)
                            .unwrap_or_else(|| m.user_id().localpart().to_string()),
                        avatar_url: m.avatar_url().map(|u| u.to_string()).unwrap_or_default(),
                        power_level,
                        is_service_member: service_members.contains(m.user_id()),
                    }
                })
                .collect(),
            Err(_) => Vec::new(),
        }
    }

    #[cfg(test)]
    pub fn get_room_members(&self, _room_id: &str) -> Vec<crate::ffi::RoomMember> {
        Vec::new()
    }

    /// Joined-member count of a room, from its cached summary. Builds no member
    /// list, so a caller can skip a large room before paying for its members.
    /// 0 when the room is unknown.
    #[cfg(not(test))]
    pub fn room_joined_member_count(&self, room_id: &str) -> u64 {
        let Some(client) = self.client.as_ref() else {
            return 0;
        };
        let Ok(room_id) = room_id.parse::<OwnedRoomId>() else {
            return 0;
        };
        client
            .get_room(&room_id)
            .map_or(0, |room| room.joined_members_count())
    }

    #[cfg(test)]
    pub fn room_joined_member_count(&self, _room_id: &str) -> u64 {
        0
    }

    /// Banned members of a room (Room Settings → Moderation). Unlike
    /// `get_room_members`, this does sync the member list first: with lazy
    /// loading, ban events for users who never spoke aren't in the local
    /// store. The sync is bounded by a timeout so a stalled
    /// `GET /rooms/{id}/members` can't hold the FFI lock indefinitely; on
    /// timeout/error it falls back to whatever the store already has.
    /// Blocks — worker thread.
    #[cfg(not(test))]
    pub fn get_banned_members(&self, room_id: &str) -> crate::ffi::BannedMemberList {
        use crate::ffi::BannedMemberList;
        let _enter = self.rt.enter();
        let unknown = || BannedMemberList {
            members: Vec::new(),
            complete: false,
        };
        let Some(client) = self.client.as_ref() else {
            return unknown();
        };
        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => return unknown(),
        };
        let Some(room) = client.get_room(&room_id) else {
            return unknown();
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/get_banned_members".to_string(),
        );
        // A timeout or a failed sync leaves the cache as it is, which may not
        // hold every ban yet; the caller is told so it can say the list is partial.
        let synced = self.rt.block_on(tokio::time::timeout(
            std::time::Duration::from_secs(10),
            room.sync_members(),
        ));
        let complete = matches!(synced, Ok(Ok(())));
        let own = client.user_id().map(ToOwned::to_owned);
        let power_levels = self.rt.block_on(room.power_levels()).ok();
        match self
            .rt
            .block_on(room.members_no_sync(matrix_sdk::RoomMemberships::BAN))
        {
            Ok(members) => BannedMemberList {
                members: members
                    .into_iter()
                    .map(|m| {
                        let event = m.event();
                        let can_unban = match (&own, &power_levels) {
                            (Some(own), Some(pl)) => pl.user_can_unban_user(own, m.user_id()),
                            _ => false,
                        };
                        crate::ffi::BannedMember {
                            user_id: m.user_id().to_string(),
                            display_name: m
                                .display_name()
                                .map(str::to_owned)
                                .unwrap_or_else(|| m.user_id().localpart().to_string()),
                            avatar_url: m.avatar_url().map(|u| u.to_string()).unwrap_or_default(),
                            reason: event.reason().unwrap_or_default().to_owned(),
                            banned_by: event.sender().to_string(),
                            can_unban,
                        }
                    })
                    .collect(),
                complete,
            },
            Err(_) => unknown(),
        }
    }

    #[cfg(test)]
    pub fn get_banned_members(&self, _room_id: &str) -> crate::ffi::BannedMemberList {
        crate::ffi::BannedMemberList {
            members: Vec::new(),
            complete: false,
        }
    }

    /// Send an m.room.topic state event. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_room_topic(&self, room_id: &str, topic: &str) -> OpResult {
        let _enter = self.rt.enter();
        use matrix_sdk::ruma::events::room::topic::RoomTopicEventContent;

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let content = RoomTopicEventContent::new(topic.to_owned());
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_topic".to_string(),
        );
        match self.rt.block_on(room.send_state_event(content)) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_topic(&self, _room_id: &str, _topic: &str) -> OpResult {
        err("not logged in")
    }

    /// Enable encryption for a room by sending m.room.encryption. No-op if
    /// already encrypted. There is no counterpart to disable encryption —
    /// no such operation exists anywhere in matrix-sdk. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_room_encryption(&self, room_id: &str) -> OpResult {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_room_encryption".to_string(),
        );
        match self.rt.block_on(room.enable_encryption()) {
            Ok(()) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_encryption(&self, _room_id: &str) -> OpResult {
        err("not logged in")
    }

    /// Send an m.room.join_rules state event. `join_rule` must be one of
    /// "public"/"invite"/"knock" — any other value (including
    /// "restricted"/"knock_restricted", which carry an allow-list this
    /// client doesn't manage) is rejected as defense-in-depth against a
    /// stale staged value, since the UI never offers them as editable
    /// choices. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_room_join_rule(&self, room_id: &str, join_rule: &str) -> OpResult {
        let _enter = self.rt.enter();
        use matrix_sdk::ruma::events::room::join_rules::{JoinRule, RoomJoinRulesEventContent};

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let rule = match join_rule {
            "public" => JoinRule::Public,
            "invite" => JoinRule::Invite,
            "knock" => JoinRule::Knock,
            other => return err(format!("unsupported join rule: {other}")),
        };
        let content = RoomJoinRulesEventContent::new(rule);
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_room_join_rule".to_string(),
        );
        match self.rt.block_on(room.send_state_event(content)) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_join_rule(&self, _room_id: &str, _join_rule: &str) -> OpResult {
        err("not logged in")
    }

    /// Send an m.room.guest_access state event. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_room_guest_access(&self, room_id: &str, allow: bool) -> OpResult {
        let _enter = self.rt.enter();
        use matrix_sdk::ruma::events::room::guest_access::{
            GuestAccess, RoomGuestAccessEventContent,
        };

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let content = RoomGuestAccessEventContent::new(if allow {
            GuestAccess::CanJoin
        } else {
            GuestAccess::Forbidden
        });
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_room_guest_access".to_string(),
        );
        match self.rt.block_on(room.send_state_event(content)) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_guest_access(&self, _room_id: &str, _allow: bool) -> OpResult {
        err("not logged in")
    }

    /// Send an m.room.history_visibility state event. `visibility` must be
    /// one of "world_readable"/"shared"/"invited"/"joined". Blocks — worker
    /// thread.
    #[cfg(not(test))]
    pub fn set_room_history_visibility(&self, room_id: &str, visibility: &str) -> OpResult {
        let _enter = self.rt.enter();
        use matrix_sdk::ruma::events::room::history_visibility::{
            HistoryVisibility, RoomHistoryVisibilityEventContent,
        };

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let hv = match visibility {
            "world_readable" => HistoryVisibility::WorldReadable,
            "shared" => HistoryVisibility::Shared,
            "invited" => HistoryVisibility::Invited,
            "joined" => HistoryVisibility::Joined,
            other => return err(format!("unsupported history visibility: {other}")),
        };
        let content = RoomHistoryVisibilityEventContent::new(hv);
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_room_history_visibility".to_string(),
        );
        match self.rt.block_on(room.send_state_event(content)) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_history_visibility(&self, _room_id: &str, _visibility: &str) -> OpResult {
        err("not logged in")
    }

    /// Read the room's current power levels, narrowed to the 10 fields the
    /// Permissions room-settings tab edits. Synchronous — Room::power_levels()
    /// is a cached local read with no network round-trip, unlike the fields
    /// the Security & Privacy tab needs an async GET /state fetch for (see
    /// fetch_room_security_state_async's doc comment for that distinction).
    /// Returns Matrix spec defaults on any error. Blocks briefly — worker
    /// thread.
    #[cfg(not(test))]
    pub fn room_power_levels(&self, room_id: &str) -> crate::ffi::RoomPowerLevelsFfi {
        fn defaults() -> crate::ffi::RoomPowerLevelsFfi {
            crate::ffi::RoomPowerLevelsFfi {
                default_role: 0,
                send_messages: 0,
                invite_users: 0,
                change_settings: 50,
                kick_users: 50,
                ban_users: 50,
                remove_messages: 50,
                notify_everyone: 50,
                change_permissions: 50,
                start_calls: 50,
                join_calls: 50,
            }
        }
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return defaults();
        };
        let Ok((_, room)) = require_room(client, room_id) else {
            return defaults();
        };
        let Ok(pl) = self.rt.block_on(room.power_levels()) else {
            return defaults();
        };
        let change_permissions = pl
            .events
            .get(&matrix_sdk::ruma::events::TimelineEventType::from(
                "m.room.power_levels",
            ))
            .map(|v| i64::from(*v))
            .unwrap_or_else(|| i64::from(pl.state_default));
        let (start_calls, join_calls) =
            call_permission_levels(&pl.events, i64::from(pl.state_default));
        crate::ffi::RoomPowerLevelsFfi {
            default_role: i64::from(pl.users_default),
            send_messages: i64::from(pl.events_default),
            invite_users: i64::from(pl.invite),
            change_settings: i64::from(pl.state_default),
            kick_users: i64::from(pl.kick),
            ban_users: i64::from(pl.ban),
            remove_messages: i64::from(pl.redact),
            notify_everyone: i64::from(pl.notifications.room),
            change_permissions,
            start_calls,
            join_calls,
        }
    }

    #[cfg(test)]
    pub fn room_power_levels(&self, _room_id: &str) -> crate::ffi::RoomPowerLevelsFfi {
        crate::ffi::RoomPowerLevelsFfi::default()
    }

    /// Send an updated m.room.power_levels state event with the 10 fields
    /// from `levels`. Re-fetches the server's copy of the event right before
    /// editing it: the room's cached copy can lag a concurrent change, and
    /// building the event from it would silently revert that change. Only the
    /// 10 fields the Permissions tab exposes are written; per-user overrides
    /// and other per-event-type overrides are kept as the server holds them.
    /// Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_room_power_levels(
        &self,
        room_id: &str,
        levels: crate::ffi::RoomPowerLevelsFfi,
    ) -> OpResult {
        let _enter = self.rt.enter();
        use matrix_sdk::ruma::api::client::state::get_state_event_for_key;
        use matrix_sdk::ruma::events::room::power_levels::RoomPowerLevelsEventContent;
        use matrix_sdk::ruma::events::StateEventType;

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (id, room) = try_op!(require_room(client, room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_room_power_levels".to_string(),
        );
        let request = get_state_event_for_key::v3::Request::new(
            id,
            StateEventType::RoomPowerLevels,
            String::new(),
        );
        let response = match self.rt.block_on(async { client.send(request).await }) {
            Ok(r) => r,
            Err(e) => return err(e.to_string()),
        };
        let mut content: RoomPowerLevelsEventContent =
            match serde_json::from_str(response.event_or_content.get()) {
                Ok(c) => c,
                Err(e) => return err(e.to_string()),
            };
        if let Err(msg) = apply_power_level_levels(&mut content, &levels) {
            return err(msg);
        }
        match self.rt.block_on(room.send_state_event(content)) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_power_levels(
        &self,
        _room_id: &str,
        _levels: crate::ffi::RoomPowerLevelsFfi,
    ) -> OpResult {
        err("not logged in")
    }

    /// The current user's own effective power level in this room, via
    /// ruma's `RoomPowerLevels::for_user` — NOT hand-rolled from the
    /// `users`/`users_default` fields, because room versions 12+ give room
    /// creators an "infinite" power level that never appears in the
    /// `users` map at all (`explicitly_privilege_room_creators`); reading
    /// `users`/`users_default` directly would misreport a creator as
    /// having only `users_default`'s (often 0) power. `has_explicit_override`
    /// is true when the level is fixed regardless of a staged
    /// `users_default` change — i.e. a privileged creator (Infinite) or an
    /// explicit `users` entry — false when it simply mirrors the current
    /// `users_default`. `level` uses i64::MAX for Infinite, which sorts
    /// above any valid Matrix power level (ruma's `Int` is a JS-safe
    /// integer, far below i64::MAX). Synchronous — Room::power_levels() is
    /// a cached local read with no network round-trip. Returns level 0 /
    /// no override on any error. Blocks briefly — worker thread.
    #[cfg(not(test))]
    pub fn room_own_power_level(&self, room_id: &str) -> crate::ffi::RoomOwnPowerLevelFfi {
        use matrix_sdk::ruma::events::room::power_levels::UserPowerLevel;

        fn defaults() -> crate::ffi::RoomOwnPowerLevelFfi {
            crate::ffi::RoomOwnPowerLevelFfi {
                level: 0,
                has_explicit_override: false,
            }
        }
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return defaults();
        };
        let Ok((_, room)) = require_room(client, room_id) else {
            return defaults();
        };
        let Some(user_id) = client.user_id() else {
            return defaults();
        };
        let Ok(pl) = self.rt.block_on(room.power_levels()) else {
            return defaults();
        };
        let (level, is_infinite) = match pl.for_user(user_id) {
            UserPowerLevel::Infinite => (i64::MAX, true),
            UserPowerLevel::Int(v) => (i64::from(v), false),
            // #[non_exhaustive] enum — treat any future variant as the
            // safest fallback: fixed and maximally privileged, same as
            // Infinite, rather than silently reading as an unprivileged 0.
            _ => (i64::MAX, true),
        };
        let has_explicit_override = is_infinite || pl.users.contains_key(user_id);
        crate::ffi::RoomOwnPowerLevelFfi {
            level,
            has_explicit_override,
        }
    }

    #[cfg(test)]
    pub fn room_own_power_level(&self, _room_id: &str) -> crate::ffi::RoomOwnPowerLevelFfi {
        crate::ffi::RoomOwnPowerLevelFfi::default()
    }

    /// The highest effective power level among every OTHER joined member of
    /// this room, in the same shape as `room_own_power_level` — used to warn
    /// (not block) when a staged Permissions change would leave no one but
    /// the current user able to send `m.room.power_levels`. Returns the
    /// zero-value default (least-privileged) when there are no other joined
    /// members, which is the correct reading for a solo-admin room: no one
    /// else can manage it. `members_no_sync`, not `members`, for the same
    /// reason `get_members` uses it above — cache-only, no blocking
    /// GET /rooms/{id}/members. Synchronous — Room::power_levels() is a
    /// cached local read with no network round-trip. Blocks briefly —
    /// worker thread.
    #[cfg(not(test))]
    pub fn room_best_other_power_level(&self, room_id: &str) -> crate::ffi::RoomOwnPowerLevelFfi {
        use matrix_sdk::ruma::events::room::power_levels::UserPowerLevel;

        fn defaults() -> crate::ffi::RoomOwnPowerLevelFfi {
            crate::ffi::RoomOwnPowerLevelFfi {
                level: 0,
                has_explicit_override: false,
            }
        }
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return defaults();
        };
        let Ok((_, room)) = require_room(client, room_id) else {
            return defaults();
        };
        let Some(own_user_id) = client.user_id() else {
            return defaults();
        };
        let Ok(pl) = self.rt.block_on(room.power_levels()) else {
            return defaults();
        };
        let Ok(members) = self
            .rt
            .block_on(room.members_no_sync(matrix_sdk::RoomMemberships::JOIN))
        else {
            return defaults();
        };

        let mut best = defaults();
        for member in members {
            let user_id = member.user_id();
            if user_id == own_user_id {
                continue;
            }
            let (level, is_infinite) = match pl.for_user(user_id) {
                UserPowerLevel::Infinite => (i64::MAX, true),
                UserPowerLevel::Int(v) => (i64::from(v), false),
                _ => (i64::MAX, true),
            };
            if level > best.level {
                best = crate::ffi::RoomOwnPowerLevelFfi {
                    level,
                    has_explicit_override: is_infinite || pl.users.contains_key(user_id),
                };
            }
        }
        best
    }

    #[cfg(test)]
    pub fn room_best_other_power_level(&self, _room_id: &str) -> crate::ffi::RoomOwnPowerLevelFfi {
        crate::ffi::RoomOwnPowerLevelFfi::default()
    }

    /// Fetch the room's current m.room.encryption/m.room.join_rules/
    /// m.room.guest_access/m.room.history_visibility state directly from the
    /// homeserver via GET /rooms/{id}/state, bypassing the local sync cache
    /// entirely. Needed because guest_access is never delivered via sliding
    /// sync (absent from matrix-sdk-ui's hardcoded required_state list, with
    /// no app-level hook to add it — confirmed by inspecting the vendored
    /// crate source) and because join_rules/encryption/history_visibility
    /// are subject to a separate update-notification filter that can leave
    /// the locally cached values stale after a state-event write. Mirrors
    /// the same on-demand-fetch precedent already used for bridge detection
    /// (start_bridge_status_check, backfill.rs) for exactly this class of
    /// problem — state that sync doesn't reliably keep fresh.
    ///
    /// Async — does not block. Calls back via on_room_security_state_ready
    /// with a RoomSecurityStateFfi — fields default to the MSC-safe defaults
    /// (mirroring build_room_info's own fallback shapes) if the
    /// corresponding event is missing or the fetch fails outright.
    #[cfg(not(test))]
    pub fn fetch_room_security_state_async(&self, request_id: u64, room_id: &str) {
        fn defaults() -> crate::ffi::RoomSecurityStateFfi {
            crate::ffi::RoomSecurityStateFfi {
                is_encrypted: false,
                join_rule: String::new(),
                guest_access: false,
                history_visibility: "shared".to_string(),
            }
        }
        let Some(client) = self.client.clone() else {
            if let Some(ref h) = self.handler {
                h.lock()
                    .on_room_security_state_ready(request_id, &defaults());
            }
            return;
        };
        let Ok(rid) = matrix_sdk::ruma::RoomId::parse(room_id) else {
            if let Some(ref h) = self.handler {
                h.lock()
                    .on_room_security_state_ready(request_id, &defaults());
            }
            return;
        };
        let handler = self.handler.clone();
        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = self.in_flight_urls.clone();
        let room_state_cache = Arc::clone(&self.room_state_cache);
        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/fetch_room_security_state".to_string(),
            );

            let mut is_encrypted = false;
            let mut join_rule = String::new();
            let mut guest_access = false;
            let mut history_visibility = "shared".to_string();

            {
                // The settings view takes this as the current values, so a
                // copy from when the room was opened won't do.
                super::invalidate_room_state_cache(&room_state_cache, &rid);
                let room_state = super::fetch_room_state_cached(&client, &room_state_cache, &rid)
                    .await
                    .unwrap_or_default();
                for raw in room_state.iter() {
                    let Ok(Some(ty)) = raw.get_field::<String>("type") else {
                        continue;
                    };
                    match ty.as_str() {
                        // GET /state only lists an event type if it is the
                        // room's CURRENT state — presence alone means encryption
                        // is on (there is no valid "off" content for this type).
                        "m.room.encryption" => is_encrypted = true,
                        "m.room.join_rules" => {
                            if let Ok(Some(content)) = raw.get_field::<serde_json::Value>("content")
                            {
                                join_rule = content
                                    .get("join_rule")
                                    .and_then(|v| v.as_str())
                                    .unwrap_or_default()
                                    .to_string();
                            }
                        }
                        "m.room.guest_access" => {
                            if let Ok(Some(content)) = raw.get_field::<serde_json::Value>("content")
                            {
                                guest_access = content.get("guest_access").and_then(|v| v.as_str())
                                    == Some("can_join");
                            }
                        }
                        "m.room.history_visibility" => {
                            if let Ok(Some(content)) = raw.get_field::<serde_json::Value>("content")
                            {
                                history_visibility = content
                                    .get("history_visibility")
                                    .and_then(|v| v.as_str())
                                    .unwrap_or("shared")
                                    .to_string();
                            }
                        }
                        _ => {}
                    }
                }
            }

            let state = crate::ffi::RoomSecurityStateFfi {
                is_encrypted,
                join_rule,
                guest_access,
                history_visibility,
            };

            if let Some(h) = handler {
                h.lock().on_room_security_state_ready(request_id, &state);
            }
        });
    }

    #[cfg(test)]
    pub fn fetch_room_security_state_async(&self, _request_id: u64, _room_id: &str) {}

    /// Set the current user's display name in a specific room (m.room.member
    /// state event). Preserves all other existing member event fields. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_user_room_display_name(&self, room_id: &str, name: &str) -> OpResult {
        use matrix_sdk::ruma::events::room::member::{MembershipState, RoomMemberEventContent};

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let Some(user_id) = client.user_id() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_display_name".to_string(),
        );

        // Our own membership is always stored; asking the server for the
        // member list could fail, and a blank event would drop the rest.
        let member = match self.rt.block_on(room.get_member_no_sync(user_id)) {
            Ok(Some(m)) => m,
            Ok(None) => return err(crate::client::text_code("membership_missing")),
            Err(e) => return err(e.to_string()),
        };
        let mut content = match member.event().as_sync() {
            Some(e) => e.as_original().map(|o| o.content.clone()),
            None => None,
        }
        .unwrap_or_else(|| RoomMemberEventContent::new(MembershipState::Join));

        content.displayname = if name.is_empty() {
            None
        } else {
            Some(name.to_owned())
        };

        match self
            .rt
            .block_on(room.send_state_event_for_key(user_id, content))
        {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_user_room_display_name(&self, _room_id: &str, _name: &str) -> OpResult {
        err("not logged in")
    }

    /// Set the current user's avatar in a specific room (m.room.member state
    /// event). Preserves all other existing member event fields. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_user_room_avatar(&self, room_id: &str, mxc_uri: &str) -> OpResult {
        use matrix_sdk::ruma::OwnedMxcUri;

        let mxc: OwnedMxcUri = match mxc_uri.try_into() {
            Ok(u) => u,
            Err(_) => return err("invalid mxc URI"),
        };
        self.send_own_member_avatar(room_id, Some(mxc), "room_list/set_avatar")
    }

    /// Reset the current user's avatar in `room_id` to their account (profile)
    /// avatar — what the room shows when no room-specific avatar was ever set.
    /// An account without an avatar clears the room avatar. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn reset_user_room_avatar(&self, room_id: &str) -> OpResult {
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let _in_flight = self.in_flight_guard("reset-room-avatar");
        let account_avatar = match self.rt.block_on(client.account().get_avatar_url()) {
            Ok(a) => a,
            Err(e) => return err(e.to_string()),
        };
        self.send_own_member_avatar(room_id, account_avatar, "room_list/reset_avatar")
    }

    /// Shared body of set/reset: rewrite the own `m.room.member` content with
    /// `avatar_url` (None clears it), keeping every other field.
    #[cfg(not(test))]
    fn send_own_member_avatar(
        &self,
        room_id: &str,
        avatar: Option<matrix_sdk::ruma::OwnedMxcUri>,
        label: &str,
    ) -> OpResult {
        use matrix_sdk::ruma::events::room::member::{MembershipState, RoomMemberEventContent};

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let Some(user_id) = client.user_id() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            label.to_string(),
        );
        #[cfg(not(debug_assertions))]
        let _ = label;

        // Our own membership is always stored; asking the server for the
        // member list could fail, and a blank event would drop the rest.
        let member = match self.rt.block_on(room.get_member_no_sync(user_id)) {
            Ok(Some(m)) => m,
            Ok(None) => return err(crate::client::text_code("membership_missing")),
            Err(e) => return err(e.to_string()),
        };
        let mut content = match member.event().as_sync() {
            Some(e) => e.as_original().map(|o| o.content.clone()),
            None => None,
        }
        .unwrap_or_else(|| RoomMemberEventContent::new(MembershipState::Join));

        content.avatar_url = avatar;

        match self
            .rt
            .block_on(room.send_state_event_for_key(user_id, content))
        {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_user_room_avatar(&self, _room_id: &str, _mxc_uri: &str) -> OpResult {
        err("not logged in")
    }

    #[cfg(test)]
    pub fn reset_user_room_avatar(&self, _room_id: &str) -> OpResult {
        err("not logged in")
    }

    /// `/myroomavatar <http(s) url>`: fetch the image through the SSRF-guarded
    /// client, make it a square avatar of at most 512x512 (animations stay
    /// animated as WebP), upload it and set it as the user's avatar in
    /// `room_id`. Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_user_room_avatar_from_url(&self, room_id: &str, url: &str) -> OpResult {
        use crate::net_guard::{guarded_client, guarded_get};

        const AVATAR_MAX_SIDE: u32 = 512;
        const AVATAR_FETCH_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(20);
        const AVATAR_MAX_FETCH_BYTES: usize = 20 * 1024 * 1024;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let parsed = match url::Url::parse(url) {
            Ok(u) if matches!(u.scheme(), "http" | "https") => u,
            _ => return err(crate::client::text_code("bad_url")),
        };
        let Some(http) = guarded_client(AVATAR_FETCH_TIMEOUT) else {
            return err("could not create HTTP client");
        };
        let mxc = {
            let _guard = super::InFlightGuard::new(
                &self.in_flight,
                &self.handler,
                #[cfg(debug_assertions)]
                &self.in_flight_urls,
                #[cfg(debug_assertions)]
                "room_list/set_avatar_from_url".to_string(),
            );
            let fetched = self.block_on_cancellable(async {
                let (resp, _) = guarded_get(&http, parsed).await?;
                let bytes = super::media::read_body_capped(resp, url, AVATAR_MAX_FETCH_BYTES).await;
                (!bytes.is_empty()).then_some(bytes)
            });
            let bytes = match fetched {
                None => return err("cancelled"),
                Some(None) => return err(crate::client::text_code("image_download_failed")),
                Some(Some(b)) => b,
            };
            let (data, mime_str) =
                match crate::avatar_image::make_square_avatar(&bytes, AVATAR_MAX_SIDE) {
                    Ok(r) => r,
                    Err(e) => return err(e),
                };
            let mime: mime::Mime = match mime_str.parse() {
                Ok(m) => m,
                Err(_) => return err(format!("invalid mime type: {mime_str}")),
            };
            match self.block_on_cancellable(super::account::upload_bytes(&client, data, &mime)) {
                None => return err("cancelled"),
                Some(Ok(m)) => m.to_string(),
                Some(Err(e)) => return err(e.to_string()),
            }
        };
        self.set_user_room_avatar(room_id, &mxc)
    }

    #[cfg(test)]
    pub fn set_user_room_avatar_from_url(&self, _room_id: &str, _url: &str) -> OpResult {
        err("not logged in")
    }

    /// The current user's own avatar (mxc://) in `room_id`, from the local
    /// store only (no network). Empty when the room is unknown, the member
    /// event isn't cached, or the user has no per-room avatar.
    #[cfg(not(test))]
    pub fn own_room_avatar(&self, room_id: &str) -> String {
        let Some(client) = self.client.as_ref() else {
            return String::new();
        };
        let Some(user_id) = client.user_id() else {
            return String::new();
        };
        let Some(room) = super::parse_room_id(room_id)
            .ok()
            .and_then(|rid| client.get_room(&rid))
        else {
            return String::new();
        };
        match self.rt.block_on(room.get_member_no_sync(user_id)) {
            Ok(Some(m)) => m.avatar_url().map(|u| u.to_string()).unwrap_or_default(),
            _ => String::new(),
        }
    }

    #[cfg(test)]
    pub fn own_room_avatar(&self, _room_id: &str) -> String {
        String::new()
    }

    /// Send an m.room.name state event to set the room's own display name
    /// (visible to all members) — distinct from set_user_room_display_name,
    /// which only sets the current user's per-room member override. Blocks —
    /// worker thread.
    #[cfg(not(test))]
    pub fn set_room_display_name(&self, room_id: &str, name: &str) -> OpResult {
        let _enter = self.rt.enter();
        use matrix_sdk::ruma::events::room::name::RoomNameEventContent;

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let content = RoomNameEventContent::new(name.to_owned());
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_room_name".to_string(),
        );
        match self.rt.block_on(room.send_state_event(content)) {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_display_name(&self, _room_id: &str, _name: &str) -> OpResult {
        err("not logged in")
    }

    /// Set or clear the room's m.room.avatar state event (visible to all
    /// members) — distinct from set_user_room_avatar, which only sets the
    /// current user's per-room member override. Pass an empty mxc_uri to
    /// clear the room avatar (sends an empty `{}` content object rather than
    /// `{"url":null}` — RoomAvatarEventContent::url has no
    /// skip_serializing_if, so a literal `None` would serialize an explicit
    /// null, which some homeservers may reject). Blocks — worker thread.
    #[cfg(not(test))]
    pub fn set_room_avatar(&self, room_id: &str, mxc_uri: &str) -> OpResult {
        let _enter = self.rt.enter();
        use matrix_sdk::ruma::{events::room::avatar::RoomAvatarEventContent, OwnedMxcUri};

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "room_list/set_room_avatar".to_string(),
        );

        let result = if mxc_uri.is_empty() {
            self.rt
                .block_on(
                    room.send_state_event_raw("m.room.avatar", "", serde_json::json!({}))
                        .into_future(),
                )
                .map(|_| ())
        } else {
            let mxc: OwnedMxcUri = match mxc_uri.try_into() {
                Ok(u) => u,
                Err(_) => return err("invalid mxc URI"),
            };
            // RoomAvatarEventContent is #[non_exhaustive] outside its
            // defining crate — build via new() then set the field, rather
            // than a struct literal (which would not compile here).
            let mut content = RoomAvatarEventContent::new();
            content.url = Some(mxc);
            self.rt.block_on(room.send_state_event(content)).map(|_| ())
        };

        match result {
            Ok(()) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn set_room_avatar(&self, _room_id: &str, _mxc_uri: &str) -> OpResult {
        err("not logged in")
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.name in this room. Cached read — no network
    /// round-trip. False on any uncertainty. Mirrors can_pin_in_room
    /// (pins.rs).
    #[cfg(not(test))]
    pub fn can_set_room_name(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomName),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_name(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.topic in this room. Cached read — no network
    /// round-trip. False on any uncertainty. Mirrors can_pin_in_room
    /// (pins.rs).
    #[cfg(not(test))]
    pub fn can_set_room_topic(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomTopic),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_topic(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.avatar in this room. Cached read — no network
    /// round-trip. False on any uncertainty. Mirrors can_pin_in_room
    /// (pins.rs).
    #[cfg(not(test))]
    pub fn can_set_room_avatar(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomAvatar),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_avatar(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.encryption in this room. Cached read — no network
    /// round-trip. False on any uncertainty. Mirrors can_set_room_name.
    #[cfg(not(test))]
    pub fn can_set_room_encryption(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomEncryption),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_encryption(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.join_rules in this room. Cached read — no network
    /// round-trip. False on any uncertainty. Mirrors can_set_room_name.
    #[cfg(not(test))]
    pub fn can_set_room_join_rules(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomJoinRules),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_join_rules(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.guest_access in this room. Cached read — no network
    /// round-trip. False on any uncertainty. Mirrors can_set_room_name.
    #[cfg(not(test))]
    pub fn can_set_room_guest_access(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomGuestAccess),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_guest_access(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.history_visibility in this room. Cached read — no
    /// network round-trip. False on any uncertainty. Mirrors can_set_room_name.
    #[cfg(not(test))]
    pub fn can_set_room_history_visibility(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomHistoryVisibility),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_history_visibility(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level lets them invite other users
    /// into this room (gates accepting a knock request, which invites the
    /// requester). Cached read — no network round-trip. False on any
    /// uncertainty.
    #[cfg(not(test))]
    pub fn can_invite_users(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_invite(user_id),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_invite_users(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level lets them kick other users
    /// from this room (gates declining a knock request, which kicks the
    /// requester). Cached read — no network round-trip. False on any
    /// uncertainty.
    #[cfg(not(test))]
    pub fn can_kick_users(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_kick(user_id),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_kick_users(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level lets them ban other users
    /// from this room (gates the "Deny & Ban" knock-request action). Cached
    /// read — no network round-trip. False on any uncertainty.
    #[cfg(not(test))]
    pub fn can_ban_users(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_ban(user_id),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_ban_users(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user may kick `target_user_id` specifically:
    /// meets the kick level AND outranks the target (ruma's
    /// `user_can_kick_user`, which also accounts for room-v12 privileged
    /// creators). False for the user themselves and on any uncertainty.
    /// Cached read — no network round-trip.
    #[cfg(not(test))]
    pub fn can_kick_user(&self, room_id: &str, target_user_id: &str) -> bool {
        self.can_moderate_user(room_id, target_user_id, false)
    }

    #[cfg(test)]
    pub fn can_kick_user(&self, _room_id: &str, _target_user_id: &str) -> bool {
        false
    }

    /// Ban counterpart of `can_kick_user`.
    #[cfg(not(test))]
    pub fn can_ban_user(&self, room_id: &str, target_user_id: &str) -> bool {
        self.can_moderate_user(room_id, target_user_id, true)
    }

    #[cfg(test)]
    pub fn can_ban_user(&self, _room_id: &str, _target_user_id: &str) -> bool {
        false
    }

    #[cfg(not(test))]
    fn can_moderate_user(&self, room_id: &str, target_user_id: &str, ban: bool) -> bool {
        use matrix_sdk::ruma::{OwnedRoomId, UserId};

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Ok(target) = UserId::parse(target_user_id) else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        if user_id == target {
            return false;
        }
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) if ban => pl.user_can_ban_user(user_id, &target),
            Ok(pl) => pl.user_can_kick_user(user_id, &target),
            Err(_) => false,
        }
    }

    /// True iff the current user may change `target_user_id`'s power level:
    /// may send m.room.power_levels AND outranks the target (ruma's
    /// `user_can_change_user_power_level`, which also refuses room-v12
    /// privileged creators). False for the user themselves and on any
    /// uncertainty. Cached read — no network round-trip.
    #[cfg(not(test))]
    pub fn can_change_user_power_level(&self, room_id: &str, target_user_id: &str) -> bool {
        use matrix_sdk::ruma::{OwnedRoomId, UserId};

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Ok(target) = UserId::parse(target_user_id) else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        if user_id == target {
            return false;
        }
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_change_user_power_level(user_id, &target),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_change_user_power_level(&self, _room_id: &str, _target_user_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending m.room.power_levels in this room — the single all-or-nothing
    /// gate for the whole Permissions tab (Matrix has no finer granularity
    /// than this; the server itself rejects attempts to grant a level above
    /// the sender's own). Cached read — no network round-trip. False on any
    /// uncertainty. Mirrors can_set_room_name.
    #[cfg(not(test))]
    pub fn can_set_room_power_levels(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => pl.user_can_send_state(user_id, StateEventType::RoomPowerLevels),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_power_levels(&self, _room_id: &str) -> bool {
        false
    }

    /// True iff the current user's power level meets the requirement for
    /// sending either the stable or unstable MSC2545 room image-pack state
    /// event type in this room (see image_packs::ROOM_PACK_TYPES — a room's
    /// packs may live under either type, so permission to send *either* is
    /// enough to edit them). Cached read — no network round-trip. False on
    /// any uncertainty. Mirrors can_set_room_name.
    #[cfg(not(test))]
    pub fn can_set_room_image_packs(&self, room_id: &str) -> bool {
        use matrix_sdk::ruma::events::StateEventType;
        use matrix_sdk::ruma::OwnedRoomId;

        let Some(client) = self.client.as_ref() else {
            return false;
        };
        let Ok(room_id_parsed) = room_id.parse::<OwnedRoomId>() else {
            return false;
        };
        let Some(room) = client.get_room(&room_id_parsed) else {
            return false;
        };
        let Some(user_id) = client.user_id() else {
            return false;
        };
        let legacy_compat = self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed);
        match self.rt.block_on(room.power_levels()) {
            Ok(pl) => crate::image_packs::room_pack_types(legacy_compat)
                .iter()
                .any(|t| pl.user_can_send_state(user_id, StateEventType::from(*t))),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_set_room_image_packs(&self, _room_id: &str) -> bool {
        false
    }
}

/// Writes the 10 Permissions-tab fields of `levels` into `pl`. Every other
/// field (per-user overrides, other per-event-type overrides) is left as the
/// server sent it.
fn apply_power_level_levels(
    pl: &mut matrix_sdk::ruma::events::room::power_levels::RoomPowerLevelsEventContent,
    levels: &crate::ffi::RoomPowerLevelsFfi,
) -> Result<(), String> {
    use matrix_sdk::ruma::events::TimelineEventType;
    use matrix_sdk::ruma::Int;

    let to_int = |val: i64| Int::new(val).ok_or_else(|| format!("power level {val} out of range"));
    pl.users_default = to_int(levels.default_role)?;
    pl.events_default = to_int(levels.send_messages)?;
    pl.invite = to_int(levels.invite_users)?;
    pl.state_default = to_int(levels.change_settings)?;
    pl.kick = to_int(levels.kick_users)?;
    pl.ban = to_int(levels.ban_users)?;
    pl.redact = to_int(levels.remove_messages)?;
    pl.notifications.room = to_int(levels.notify_everyone)?;
    pl.events.insert(
        TimelineEventType::from("m.room.power_levels"),
        to_int(levels.change_permissions)?,
    );
    let start_calls_level = to_int(levels.start_calls)?;
    pl.events.insert(
        TimelineEventType::from("org.matrix.msc3401.call"),
        start_calls_level,
    );
    pl.events.insert(
        TimelineEventType::from("org.matrix.msc4143.rtc.slot"),
        start_calls_level,
    );
    let join_calls_level = to_int(levels.join_calls)?;
    pl.events.insert(
        TimelineEventType::from("org.matrix.msc4143.rtc.member"),
        join_calls_level,
    );
    pl.events.insert(
        TimelineEventType::from("org.matrix.msc3401.call.member"),
        join_calls_level,
    );
    Ok(())
}

/// The levels needed to start and to join a call, as the gate that decides
/// whether we may (`may_start_call`, `may_join_call`) reads them: the legacy
/// `call.member` state event for joining, plus the legacy `call` event for
/// starting, each falling back to the room's default state level. The
/// MatrixRTC `rtc.slot` / `rtc.member` types are no part of the gate (a session
/// that may not write them runs legacy-only), so the tab must not show them: a
/// level the tab shows is the level that is enforced. The tab writes both
/// families, so rooms it has edited agree either way.
fn call_permission_levels(
    events: &std::collections::BTreeMap<
        matrix_sdk::ruma::events::TimelineEventType,
        matrix_sdk::ruma::Int,
    >,
    state_default: i64,
) -> (i64, i64) {
    use matrix_sdk::ruma::events::TimelineEventType;
    let level = |key: &str| {
        events
            .get(&TimelineEventType::from(key))
            .map(|v| i64::from(*v))
            .unwrap_or(state_default)
    };
    let join = level("org.matrix.msc3401.call.member");
    (join.max(level("org.matrix.msc3401.call")), join)
}

// ---------------------------------------------------------------------------
// Tests (content-shape only — state-event sends require a live homeserver).
// Mirrors the style of pins.rs's `mod tests`.
// ---------------------------------------------------------------------------

#[cfg(test)]
mod fallback_via_tests {
    use super::with_fallback_via;

    #[test]
    fn empty_via_falls_back_to_own_server() {
        let v: Vec<String> = Vec::new();
        assert_eq!(
            with_fallback_via(v, Some("home.example".to_owned())),
            vec!["home.example".to_owned()]
        );
    }

    #[test]
    fn existing_via_is_kept() {
        let v = vec!["a.example".to_owned()];
        assert_eq!(
            with_fallback_via(v.clone(), Some("home.example".to_owned())),
            v
        );
    }

    #[test]
    fn empty_stays_empty_without_fallback() {
        assert!(with_fallback_via(Vec::<String>::new(), None).is_empty());
    }
}

#[cfg(test)]
mod create_room_tests {
    use super::ClientFfi;

    fn opts(invite: Vec<String>, invite_reason: &str) -> crate::ffi::RoomCreateOptionsFfi {
        crate::ffi::RoomCreateOptionsFfi {
            name: String::new(),
            topic: String::new(),
            room_alias_local_part: String::new(),
            visibility: "private".to_owned(),
            encrypted: false,
            is_space: false,
            is_call_room: false,
            invite,
            invite_reason: invite_reason.to_owned(),
        }
    }

    #[test]
    fn invite_baked_into_request_when_included() {
        let o = opts(vec!["@alice:example.org".to_owned()], "");
        let request = ClientFfi::build_create_room_request(&o, true).unwrap();
        assert_eq!(request.invite.len(), 1);
        assert_eq!(request.invite[0].as_str(), "@alice:example.org");
    }

    #[test]
    fn invitees_do_not_get_the_creator_power_level() {
        use matrix_sdk::ruma::api::client::room::create_room::v3::RoomPreset;
        for (is_space, is_call_room) in [(false, false), (true, false), (false, true)] {
            let mut o = opts(vec!["@alice:example.org".to_owned()], "");
            o.is_space = is_space;
            o.is_call_room = is_call_room;
            let request = ClientFfi::build_create_room_request(&o, true).unwrap();
            assert_eq!(request.preset, Some(RoomPreset::PrivateChat));
        }
    }

    #[test]
    fn invite_left_empty_on_request_when_excluded() {
        // The critical invariant for the two-step fallback (no MSC4491
        // support): invite must stay empty regardless of what's in
        // opts.invite, or a follow-up invite-with-reason call would 403 as
        // "already invited".
        let o = opts(vec!["@alice:example.org".to_owned()], "join us!");
        let request = ClientFfi::build_create_room_request(&o, false).unwrap();
        assert!(request.invite.is_empty());
    }

    #[test]
    fn invalid_user_id_rejected_only_when_invite_included() {
        let o = opts(vec!["not-a-user-id".to_owned()], "");
        assert!(ClientFfi::build_create_room_request(&o, true).is_err());

        // Same invalid ID doesn't fail request-building when invite is
        // excluded, since it's never parsed in that branch.
        let o = opts(vec!["not-a-user-id".to_owned()], "join us!");
        assert!(ClientFfi::build_create_room_request(&o, false).is_ok());
    }

    #[test]
    fn call_room_sets_creation_content_type() {
        let mut o = opts(vec![], "");
        o.is_call_room = true;
        let request = ClientFfi::build_create_room_request(&o, true).unwrap();
        let creation_content = request.creation_content.expect("creation_content set");
        let value: serde_json::Value = creation_content.deserialize_as().unwrap();
        assert_eq!(value["type"], "org.matrix.msc3417.call");
    }

    #[test]
    fn non_call_room_leaves_creation_content_unset() {
        let o = opts(vec![], "");
        let request = ClientFfi::build_create_room_request(&o, true).unwrap();
        assert!(request.creation_content.is_none());
    }

    // --- build_msc4491_create_room_body ---

    #[test]
    fn msc4491_body_includes_invite_and_reason() {
        let o = opts(vec!["@alice:example.org".to_owned()], "join us!");
        let body = ClientFfi::build_msc4491_create_room_body(&o).unwrap();
        assert_eq!(body["invite"], serde_json::json!(["@alice:example.org"]));
        assert_eq!(body["uk.timedout.msc4491.invite_reason"], "join us!");
    }

    #[test]
    fn msc4491_body_reflects_other_options() {
        let mut o = opts(vec![], "a reason");
        o.name = "My Room".to_owned();
        o.visibility = "public".to_owned();
        let body = ClientFfi::build_msc4491_create_room_body(&o).unwrap();
        assert_eq!(body["name"], "My Room");
        assert_eq!(body["visibility"], "public");
        assert_eq!(body["preset"], "public_chat");
        // No invite in this case, but the key is present as an empty array
        // (create_room::v3::Request's `invite` has no skip_serializing_if,
        // unlike `name`/`topic`/etc.).
        assert_eq!(body["invite"], serde_json::json!([]));
    }

    #[test]
    fn msc4491_body_encryption_initial_state() {
        let mut o = opts(vec![], "a reason");
        o.encrypted = true;
        let body = ClientFfi::build_msc4491_create_room_body(&o).unwrap();
        let initial_state = body["initial_state"].as_array().unwrap();
        // The encryption event first, then the call slot.
        assert_eq!(initial_state.len(), 2);
        assert_eq!(initial_state[0]["type"], "m.room.encryption");
        assert_eq!(
            initial_state[0]["content"]["algorithm"],
            "m.megolm.v1.aes-sha2"
        );
        assert_eq!(initial_state[1]["type"], "org.matrix.msc4143.rtc.slot");
    }

    fn slot_events(
        request: &matrix_sdk::ruma::api::client::room::create_room::v3::Request,
    ) -> Vec<serde_json::Value> {
        request
            .initial_state
            .iter()
            .filter_map(|e| serde_json::from_str::<serde_json::Value>(e.json().get()).ok())
            .filter(|v| v["type"] == "org.matrix.msc4143.rtc.slot")
            .collect()
    }

    #[test]
    fn private_room_is_created_with_an_open_call_slot() {
        let o = opts(vec![], "");
        let slots = slot_events(&ClientFfi::build_create_room_request(&o, true).unwrap());
        assert_eq!(slots.len(), 1);
        assert_eq!(slots[0]["state_key"], "m.call#room");
        assert_eq!(slots[0]["content"]["status"], "open");
        assert_eq!(slots[0]["content"]["application"]["type"], "m.call");
        assert!(slots[0]["content"].get("encryption").is_none());
    }

    #[test]
    fn slot_declares_per_member_encryption_iff_the_room_is_encrypted() {
        let mut o = opts(vec![], "");
        o.encrypted = true;
        let slots = slot_events(&ClientFfi::build_create_room_request(&o, true).unwrap());
        assert_eq!(slots[0]["content"]["encryption"]["type"], "m.per_member");
    }

    #[test]
    fn public_rooms_and_spaces_get_no_call_slot() {
        let mut o = opts(vec![], "");
        o.visibility = "public".to_owned();
        assert!(slot_events(&ClientFfi::build_create_room_request(&o, true).unwrap()).is_empty());
        let mut sp = opts(vec![], "");
        sp.is_space = true;
        assert!(slot_events(&ClientFfi::build_create_room_request(&sp, true).unwrap()).is_empty());
    }

    #[test]
    fn call_rooms_get_the_slot_too() {
        let mut o = opts(vec![], "");
        o.is_call_room = true;
        assert_eq!(
            slot_events(&ClientFfi::build_create_room_request(&o, true).unwrap()).len(),
            1
        );
    }

    #[test]
    fn msc4491_body_rejects_invalid_user_id() {
        let o = opts(vec!["not-a-user-id".to_owned()], "a reason");
        assert!(ClientFfi::build_msc4491_create_room_body(&o).is_err());
    }

    #[test]
    fn msc4491_body_includes_creation_content_for_call_room() {
        let mut o = opts(vec![], "a reason");
        o.is_call_room = true;
        let body = ClientFfi::build_msc4491_create_room_body(&o).unwrap();
        assert_eq!(body["creation_content"]["type"], "org.matrix.msc3417.call");
    }
}

#[cfg(test)]
mod room_settings_tests {
    use matrix_sdk::ruma::events::room::{
        avatar::RoomAvatarEventContent, name::RoomNameEventContent,
    };

    #[test]
    fn room_name_content_serializes_name() {
        let c = RoomNameEventContent::new("My Room".to_owned());
        let v = serde_json::to_value(&c).unwrap();
        assert_eq!(v["name"], "My Room");
    }

    #[test]
    fn clear_avatar_content_has_no_url_key() {
        // Mirrors what set_room_avatar sends for an empty mxc_uri: a bare
        // `{}` rather than `{"url": null}`.
        let v = serde_json::json!({});
        assert!(v.get("url").is_none());
    }

    #[test]
    fn set_avatar_content_serializes_url() {
        let mxc: matrix_sdk::ruma::OwnedMxcUri = "mxc://example.org/abc".into();
        let mut c = RoomAvatarEventContent::new();
        c.url = Some(mxc);
        let v = serde_json::to_value(&c).unwrap();
        assert_eq!(v["url"], "mxc://example.org/abc");
        // info was never set — must be omitted, not null, per its
        // skip_serializing_if.
        assert!(v.get("info").is_none());
    }
}

#[cfg(test)]
mod room_power_levels_tests {
    use super::{apply_power_level_levels, call_permission_levels};
    use crate::ffi::RoomPowerLevelsFfi;
    use matrix_sdk::ruma::events::room::power_levels::RoomPowerLevelsEventContent;
    use matrix_sdk::ruma::events::TimelineEventType;

    // The server's copy: a per-user override and an event-type override the
    // Permissions tab does not expose. Both must survive the edit.
    fn server_content() -> RoomPowerLevelsEventContent {
        serde_json::from_value(serde_json::json!({
            "users": { "@mod:example.org": 50 },
            "users_default": 0,
            "events": { "m.room.name": 50 },
            "events_default": 0,
            "state_default": 50,
            "ban": 50,
            "kick": 50,
            "redact": 50,
            "invite": 0,
            "notifications": { "room": 50 }
        }))
        .unwrap()
    }

    fn event_level(pl: &RoomPowerLevelsEventContent, event_type: &str) -> i64 {
        i64::from(pl.events[&TimelineEventType::from(event_type)])
    }

    fn levels() -> RoomPowerLevelsFfi {
        RoomPowerLevelsFfi {
            default_role: 0,
            send_messages: 0,
            invite_users: 25,
            change_settings: 100,
            kick_users: 75,
            ban_users: 100,
            remove_messages: 50,
            notify_everyone: 20,
            change_permissions: 100,
            start_calls: 0,
            join_calls: 0,
        }
    }

    #[test]
    fn edit_writes_the_tab_fields_and_keeps_the_rest() {
        let mut pl = server_content();
        apply_power_level_levels(&mut pl, &levels()).unwrap();

        assert_eq!(i64::from(pl.invite), 25);
        assert_eq!(i64::from(pl.state_default), 100);
        assert_eq!(i64::from(pl.kick), 75);
        assert_eq!(i64::from(pl.notifications.room), 20);
        assert_eq!(event_level(&pl, "m.room.power_levels"), 100);
        assert_eq!(event_level(&pl, "org.matrix.msc3401.call.member"), 0);

        assert_eq!(i64::from(pl.users["@mod:example.org"]), 50);
        assert_eq!(event_level(&pl, "m.room.name"), 50);
    }

    #[test]
    fn call_levels_follow_the_legacy_events_the_gate_reads() {
        let mut pl = server_content();
        // MatrixRTC types alone do not set the levels shown: they are not enforced.
        for (k, v) in [
            ("org.matrix.msc4143.rtc.slot", 25),
            ("org.matrix.msc4143.rtc.member", 10),
        ] {
            pl.events.insert(TimelineEventType::from(k), v.into());
        }
        assert_eq!(
            call_permission_levels(&pl.events, i64::from(pl.state_default)),
            (50, 50)
        );
        for (k, v) in [
            ("org.matrix.msc3401.call", 30),
            ("org.matrix.msc3401.call.member", 10),
        ] {
            pl.events.insert(TimelineEventType::from(k), v.into());
        }
        assert_eq!(
            call_permission_levels(&pl.events, i64::from(pl.state_default)),
            (30, 10)
        );
    }

    #[test]
    fn starting_a_call_needs_at_least_the_level_of_joining_it() {
        let mut pl = server_content();
        pl.events.insert(
            TimelineEventType::from("org.matrix.msc3401.call"),
            10.into(),
        );
        pl.events.insert(
            TimelineEventType::from("org.matrix.msc3401.call.member"),
            40.into(),
        );
        assert_eq!(
            call_permission_levels(&pl.events, i64::from(pl.state_default)),
            (40, 40)
        );
    }

    #[test]
    fn call_levels_fall_back_to_the_state_default() {
        let mut pl = server_content();
        pl.events.insert(
            TimelineEventType::from("org.matrix.msc3401.call"),
            40.into(),
        );
        let (start, join) = call_permission_levels(&pl.events, i64::from(pl.state_default));
        assert_eq!(join, i64::from(pl.state_default));
        assert_eq!(
            start,
            i64::from(pl.state_default),
            "joining needs 50, so starting does too"
        );
    }

    #[test]
    fn edit_writes_both_call_event_families() {
        let mut pl = server_content();
        let mut l = levels();
        l.start_calls = 20;
        l.join_calls = 5;
        apply_power_level_levels(&mut pl, &l).unwrap();
        for k in ["org.matrix.msc3401.call", "org.matrix.msc4143.rtc.slot"] {
            assert_eq!(event_level(&pl, k), 20, "{k}");
        }
        for k in [
            "org.matrix.msc3401.call.member",
            "org.matrix.msc4143.rtc.member",
        ] {
            assert_eq!(event_level(&pl, k), 5, "{k}");
        }
    }

    #[test]
    fn out_of_range_level_is_refused() {
        let mut pl = server_content();
        let mut bad = levels();
        bad.kick_users = i64::MAX;
        let msg = apply_power_level_levels(&mut pl, &bad).unwrap_err();
        assert!(msg.contains("out of range"), "{msg}");
    }
}

#[cfg(test)]
mod space_summary_task_tests {
    use super::{abort_space_summary_group, register_space_summary_task, SpaceSummaryTasks};

    fn new_map() -> SpaceSummaryTasks {
        std::sync::Arc::new(parking_lot::Mutex::new(std::collections::HashMap::new()))
    }

    #[tokio::test]
    async fn abort_group_aborts_only_that_spaces_tasks() {
        let map = new_map();
        let rt = tokio::runtime::Handle::current();

        let a1 = rt.spawn(std::future::pending::<()>());
        let a2 = rt.spawn(std::future::pending::<()>());
        let b1 = rt.spawn(std::future::pending::<()>());
        register_space_summary_task(&map, "space-a".to_string(), 1, a1.abort_handle());
        register_space_summary_task(&map, "space-a".to_string(), 2, a2.abort_handle());
        register_space_summary_task(&map, "space-b".to_string(), 3, b1.abort_handle());

        abort_space_summary_group(&map, "space-a");

        assert!(a1.await.unwrap_err().is_cancelled());
        assert!(a2.await.unwrap_err().is_cancelled());
        assert!(map.lock().get("space-a").is_none());

        // space-b's task is untouched.
        assert!(map.lock().get("space-b").is_some());
        b1.abort();
    }

    #[tokio::test]
    async fn register_prunes_already_finished_handles() {
        let map = new_map();
        let rt = tokio::runtime::Handle::current();

        let finished = rt.spawn(async {});
        let finished_abort = finished.abort_handle();
        finished.await.unwrap();
        register_space_summary_task(&map, "space-a".to_string(), 1, finished_abort);
        assert_eq!(map.lock().get("space-a").unwrap().len(), 1);

        // `finished`'s entry is already done, so registering a second task
        // under the same space should prune it rather than accumulate it.
        let live = rt.spawn(std::future::pending::<()>());
        register_space_summary_task(&map, "space-a".to_string(), 2, live.abort_handle());
        {
            let m = map.lock();
            let v = m.get("space-a").unwrap();
            assert_eq!(v.len(), 1);
            assert_eq!(v[0].0, 2);
        }

        abort_space_summary_group(&map, "space-a");
        assert!(live.await.unwrap_err().is_cancelled());
    }
}

// Content-shape only for add/remove_room_to/from_space_async — the actual
// state-event sends require a live homeserver (join_room_async and friends
// are tested the same way, i.e. not at all beyond this level, elsewhere in
// this file). Confirms this repo's usage of SpaceChildEventContent produces
// the same wire shape ruma's own space_child_serialization /
// space_child_empty_serialization tests assert.
#[cfg(test)]
mod space_child_content_tests {
    use matrix_sdk::ruma::{events::space::child::SpaceChildEventContent, owned_server_name};

    #[test]
    fn add_content_serializes_with_via() {
        let content = SpaceChildEventContent::new(vec![owned_server_name!("example.org")]);
        let value = serde_json::to_value(&content).unwrap();
        assert_eq!(value, serde_json::json!({"via": ["example.org"]}));
    }

    #[test]
    fn remove_content_serializes_with_empty_via() {
        // This is exactly what remove_room_from_space_async sends: an empty
        // `via` list, which space_children_all's reader (space_child_via /
        // the via.is_empty() check) already treats as "not a child."
        let content = SpaceChildEventContent::new(Vec::new());
        let value = serde_json::to_value(&content).unwrap();
        assert_eq!(value, serde_json::json!({"via": []}));
    }
}
