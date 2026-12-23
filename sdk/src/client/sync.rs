//! Long-lived sync orchestration extracted from `mod.rs`.
//!
//! `start_sync` spawns every background watcher task the running session
//! needs (session-refresh, notification handlers, presence polling, room/pack
//! watcher, recovery/backup/imported-key watchers, room-list state watcher,
//! verification state + request handlers, and the SyncService monitor with
//! reconnect backoff). `stop_sync` tears them all down. The presence-polling
//! toggle lives here too because the watcher it gates is set up by `start_sync`.

#![cfg(not(test))]

use super::coalesce::echo_waited;
use super::*;

use matrix_sdk::SessionChange;
use matrix_sdk_ui::sync_service::SyncService;

/// Concurrent `GET /presence/{user}/status` requests per poll pass.
const PRESENCE_POLL_CONCURRENCY: usize = 16;

/// Fetch a room's MSC4391 bot command descriptions, store them in the
/// per-room cache and fire `on_bot_commands_updated`. Shared by
/// `set_active_room`'s first-visit fetch and the live-refresh task in
/// `start_sync`; the caller invalidates the room-state cache first if it
/// needs fresh state.
async fn refresh_room_bot_commands(
    client: &Client,
    room_state_cache: &super::RoomStateCache,
    bot_commands: &Mutex<
        std::collections::HashMap<OwnedRoomId, Vec<crate::bot_commands::CommandDescription>>,
    >,
    handler: Option<&Arc<Mutex<SendHandler>>>,
    in_flight: &super::InFlightCtx,
    room_id: &str,
) {
    let Ok(rid) = room_id.parse::<OwnedRoomId>() else {
        return;
    };
    let commands = {
        let _in_flight = in_flight.guard("bot-commands");
        super::fetch_room_bot_commands(client, room_state_cache, &rid, room_id).await
    };
    bot_commands.lock().insert(rid, commands);
    if let Some(h) = handler {
        let guard = h.lock();
        guard.on_bot_commands_updated(room_id);
    }
}

impl ClientFfi {
    /// Spawn a long-lived sync task and record its abort handle so
    /// `stop_sync` can cancel it before the C++ handler is destroyed.
    fn spawn_tracked<F>(&mut self, name: &'static str, fut: F)
    where
        F: std::future::Future<Output = ()> + Send + 'static,
    {
        let fut = super::activity::track(name, "Sync", super::activity::JobKind::Loop, fut);
        // Keep the JoinHandle itself (not just an AbortHandle) — stop_sync
        // needs to await it after aborting, not just fire the abort and hope.
        let h = self.rt.spawn(fut);
        self.sync_tasks.push(h);
    }

    /// Attach the event-handler bridge only — sets `self.handler` exactly
    /// like `start_sync` does, without spawning any watcher task or the
    /// SyncService loop. Lets handler-routed calls (enable_recovery/recover's
    /// progress callbacks) work while the real sync start is deliberately
    /// withheld. A later `start_sync` call re-attaches over this (harmless —
    /// same wiring) and does the actual spawning.
    pub fn attach_event_handler(&mut self, handler: UniquePtr<EventHandlerBridge>) {
        if self.client.is_none() {
            return;
        }
        let handler = Arc::new(Mutex::new(SendHandler(handler)));
        self.handler = Some(handler);
    }

    /// Register the to-device `m.key.verification.request` handler, once.
    ///
    /// Registers a to-device event handler for `m.key.verification.request`
    /// so the UI is notified when another device initiates a SAS flow with
    /// this one. After the SDK processes the event internally, we retrieve
    /// the `VerificationRequest` object and store the flow_id → user_id
    /// mapping so subsequent API calls can do the lookup.
    ///
    /// Called from both `start_encryption_sync` (a fresh login's gated
    /// phase) and `start_sync`; whichever runs first registers it.
    fn register_verification_request_handler(
        &mut self,
        client: &Client,
        handler: &Arc<Mutex<SendHandler>>,
    ) {
        if self.verification_request_handler_registered {
            return;
        }
        self.verification_request_handler_registered = true;
        {
            use matrix_sdk::ruma::events::{
                key::verification::request::ToDeviceKeyVerificationRequestEventContent,
                ToDeviceEvent,
            };
            let h = Arc::clone(handler);
            let flow_users = Arc::clone(&self.verification_flow_users);
            let sas_cache = Arc::clone(&self.sas_cache);
            let tasks = Arc::clone(&self.verification_tasks);

            self.event_handler_handles.push(client.add_event_handler(
                move |ev: ToDeviceEvent<ToDeviceKeyVerificationRequestEventContent>,
                      client: Client| {
                    let h = Arc::clone(&h);
                    let flow_users = Arc::clone(&flow_users);
                    let sas_cache = Arc::clone(&sas_cache);
                    let tasks = Arc::clone(&tasks);
                    async move {
                        let flow_id = ev.content.transaction_id.to_string();
                        let user_id = ev.sender.as_str().to_owned();
                        let device_id = ev.content.from_device.as_str().to_owned();

                        // Ignore the request this device just broadcast itself.
                        // request_self_verification() sends an
                        // m.key.verification.request to all of our other
                        // sessions; the homeserver can echo that to-device
                        // event back to the sender. Without this guard the echo
                        // is treated as an incoming request and pops a "verify
                        // this device" prompt on the very device that started
                        // the flow. A request is our own echo when it comes
                        // from our user *and* our own device_id.
                        if user_id
                            == client
                                .user_id()
                                .map(|u| u.as_str().to_owned())
                                .unwrap_or_default()
                            && client
                                .device_id()
                                .map(|d| d.as_str() == device_id)
                                .unwrap_or(false)
                        {
                            return;
                        }

                        adopt_incoming_verification_request(
                            client, h, flow_users, sas_cache, tasks, ev.sender, flow_id, device_id,
                        )
                        .await;
                    }
                },
            ));
        }
        {
            // Verification of *users* (not our own devices) is requested
            // in-room: an m.room.message with msgtype m.key.verification.request
            // in the DM, whose event id is the flow id.
            use matrix_sdk::ruma::events::room::message::{
                MessageType, OriginalSyncRoomMessageEvent,
            };
            let h = Arc::clone(handler);
            let flow_users = Arc::clone(&self.verification_flow_users);
            let sas_cache = Arc::clone(&self.sas_cache);
            let tasks = Arc::clone(&self.verification_tasks);

            self.event_handler_handles.push(client.add_event_handler(
                move |ev: OriginalSyncRoomMessageEvent, client: Client| {
                    let h = Arc::clone(&h);
                    let flow_users = Arc::clone(&flow_users);
                    let sas_cache = Arc::clone(&sas_cache);
                    let tasks = Arc::clone(&tasks);
                    async move {
                        let MessageType::VerificationRequest(content) = &ev.content.msgtype else {
                            return;
                        };
                        let Some(me) = client.user_id() else { return };
                        if !verification::is_live_in_room_request_for(
                            me,
                            &ev.sender,
                            &content.to,
                            ev.origin_server_ts.as_secs().into(),
                            now_secs(),
                        ) {
                            return;
                        }
                        let device_id = content.from_device.as_str().to_owned();
                        adopt_incoming_verification_request(
                            client,
                            h,
                            flow_users,
                            sas_cache,
                            tasks,
                            ev.sender.clone(),
                            ev.event_id.to_string(),
                            device_id,
                        )
                        .await;
                    }
                },
            ));
        }
    }

    /// Run an encryption-only sliding sync (to-device + E2EE extensions, no
    /// room lists) while a fresh login's full sync is withheld behind the
    /// encryption dialog. It uploads this device's keys (so other devices can
    /// find it), delivers verification traffic both ways, and receives
    /// shared secrets — without the room-list sync that would slow the
    /// dialog's recovery operations. Same shape as matrix-sdk-ui's
    /// `EncryptionSyncService` (same "encryption" connection id), built from
    /// public API because that type's permit is test-only. Needs the handler
    /// from `attach_event_handler`. `start_sync` / `stop_sync` stop it.
    pub fn start_encryption_sync(&mut self) {
        let (Some(client), Some(handler)) = (self.client.clone(), self.handler.clone()) else {
            return;
        };
        if self.encryption_presync.is_some() {
            return;
        }
        let _rt_guard = self.rt.enter();
        self.register_verification_request_handler(&client, &handler);

        use matrix_sdk::ruma::api::client::sync::sync_events::msc4186 as http;
        use matrix_sdk::ruma::assign;
        let built = self.rt.block_on(async {
            client
                .sliding_sync("encryption")?
                .with_to_device_extension(
                    assign!(http::request::ToDevice::default(), { enabled: true }),
                )
                .with_e2ee_extension(assign!(http::request::E2EE::default(), { enabled: true }))
                .build()
                .await
        });
        let sliding_sync = match built {
            Ok(ss) => ss,
            Err(e) => {
                tracing::warn!("encryption presync: build failed: {e}");
                return;
            }
        };

        let stopping = Arc::new(std::sync::atomic::AtomicBool::new(false));
        let task = {
            let ss = sliding_sync.clone();
            let stopping = Arc::clone(&stopping);
            self.rt.spawn(async move {
                use futures_util::StreamExt;
                use std::sync::atomic::Ordering;
                // `sync()` ends on error or on `stop_sync()`; restart it with a
                // short backoff unless we're being stopped.
                while !stopping.load(Ordering::Acquire) {
                    {
                        let stream = ss.sync();
                        futures_util::pin_mut!(stream);
                        while let Some(res) = stream.next().await {
                            if let Err(e) = res {
                                tracing::warn!("encryption presync: {e}");
                                break;
                            }
                        }
                    }
                    if stopping.load(Ordering::Acquire) {
                        break;
                    }
                    tokio::time::sleep(std::time::Duration::from_secs(2)).await;
                }
            })
        };
        self.encryption_presync = Some(EncryptionPresync {
            sliding_sync,
            stopping,
            task,
        });
    }

    /// Stop the encryption-only presync, if running, and wait (bounded) for
    /// it to wind down — SyncService's own encryption sync reuses the same
    /// sliding-sync connection, so the two must never overlap.
    fn stop_encryption_sync(&mut self) {
        let Some(presync) = self.encryption_presync.take() else {
            return;
        };
        presync
            .stopping
            .store(true, std::sync::atomic::Ordering::Release);
        if let Err(e) = presync.sliding_sync.stop_sync() {
            tracing::warn!("encryption presync: stop failed: {e}");
        }
        let task = presync.task;
        let abort = task.abort_handle();
        let finished = self.rt.block_on(async {
            tokio::time::timeout(std::time::Duration::from_secs(10), task).await
        });
        if finished.is_err() {
            // Dropping the JoinHandle would only detach it; it must not keep
            // polling the connection SyncService is about to take over.
            tracing::warn!("encryption presync: did not stop within 10s; aborting");
            abort.abort();
        }
    }

    pub fn start_sync(&mut self, handler: UniquePtr<EventHandlerBridge>) {
        let Some(client) = self.client.clone() else {
            return;
        };

        // The gated phase's encryption-only sync hands over to SyncService,
        // which runs its own on the same connection.
        self.stop_encryption_sync();

        self.resume_sends();
        // Fetches the upload limit ahead of the first drop or paste.
        self.media_upload_limit();
        // A new run: `request_stop` must work again.
        self.stop_requested
            .store(false, std::sync::atomic::Ordering::SeqCst);
        let (stop_tx, stop_rx) = watch::channel(false);
        let stop_tx_auth = stop_tx.clone();
        self.stop_rx = Some(stop_rx.clone());
        self.stop_tx = Some(stop_tx);

        let handler = Arc::new(Mutex::new(SendHandler(handler)));
        self.handler = Some(Arc::clone(&handler));

        // Session refresh watcher.
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            self.spawn_tracked(
                "session-watcher",
                watch_session_changes(h, client_clone, stop_tx_auth),
            );
        }

        // Wall-clock start of this sync session. The notification handlers
        // ignore anything sent before it. See `emit_notification`.
        let session_start_ms: u64 = std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_millis() as u64)
            .unwrap_or(0);

        // Global notification handler — fires for every room on every sync
        // response, without requiring a per-room subscribe_room call.
        {
            use matrix_sdk::ruma::events::OriginalSyncMessageLikeEvent;
            let h = Arc::clone(&handler);
            let tasks = Arc::clone(&self.notification_tasks);
            let client_clone = client.clone();
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: OriginalSyncMessageLikeEvent<RoomMessageEventContent>,
                      raw: matrix_sdk::event_handler::RawEvent,
                      room: Room| {
                    let h = Arc::clone(&h);
                    let client_clone = client_clone.clone();
                    let raw = raw.get().to_owned();
                    spawn_notification(
                        &tasks,
                        handle_message_notification(
                            ev,
                            raw,
                            room,
                            client_clone,
                            h,
                            session_start_ms,
                        ),
                    );
                    std::future::ready(())
                },
            ));
        }

        // A redacted message must not keep its cached pin preview, or stay in
        // a room's media gallery. Timeline diffs only cover subscribed rooms.
        {
            use matrix_sdk::ruma::events::room::redaction::SyncRoomRedactionEvent;
            let db = Arc::clone(&self.app_cache_db);
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: SyncRoomRedactionEvent, room: Room| {
                    let redacted = ev.as_original().and_then(|o| {
                        o.redacts
                            .as_ref()
                            .or(o.content.redacts.as_ref())
                            .map(ToString::to_string)
                    });
                    if let Some(id) = redacted {
                        super::pinned_cache::invalidate(&id);
                        if let Some(conn) = db.lock().as_ref() {
                            super::room_media_store::delete_event(
                                conn,
                                room.room_id().as_str(),
                                &id,
                            );
                        }
                    }
                    std::future::ready(())
                },
            ));
        }

        // Sticker notification handler. `m.sticker` is a distinct event type
        // (StickerEventContent, not RoomMessageEventContent) so it is invisible
        // to the message handler above — without this, sticker messages never
        // notify at all.
        // Polls, both the unstable and the stable start event.
        {
            use matrix_sdk::ruma::events::poll::start::PollStartEventContent;
            use matrix_sdk::ruma::events::poll::unstable_start::UnstablePollStartEventContent;
            use matrix_sdk::ruma::events::OriginalSyncMessageLikeEvent;
            let h_unstable = Arc::clone(&handler);
            let tasks = Arc::clone(&self.notification_tasks);
            let client_clone = client.clone();
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: OriginalSyncMessageLikeEvent<UnstablePollStartEventContent>,
                      raw: matrix_sdk::event_handler::RawEvent,
                      room: Room| {
                    // An edit replaces a poll that already notified.
                    if let UnstablePollStartEventContent::New(c) = ev.content {
                        spawn_notification(
                            &tasks,
                            handle_poll_notification(
                                c.poll_start.question.text,
                                (ev.sender, ev.event_id, ev.origin_server_ts),
                                raw.get().to_owned(),
                                room,
                                client_clone.clone(),
                                Arc::clone(&h_unstable),
                                session_start_ms,
                            ),
                        );
                    }
                    std::future::ready(())
                },
            ));
            let h_stable = Arc::clone(&handler);
            let tasks = Arc::clone(&self.notification_tasks);
            let client_clone = client.clone();
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: OriginalSyncMessageLikeEvent<PollStartEventContent>,
                      raw: matrix_sdk::event_handler::RawEvent,
                      room: Room| {
                    let question = ev.content.poll.question.text.find_plain();
                    if !matches!(
                        ev.content.relates_to,
                        Some(matrix_sdk::ruma::events::room::message::Relation::Replacement(_))
                    ) {
                        spawn_notification(
                            &tasks,
                            handle_poll_notification(
                                question.unwrap_or_default().to_owned(),
                                (ev.sender, ev.event_id, ev.origin_server_ts),
                                raw.get().to_owned(),
                                room,
                                client_clone.clone(),
                                Arc::clone(&h_stable),
                                session_start_ms,
                            ),
                        );
                    }
                    std::future::ready(())
                },
            ));
        }

        {
            use matrix_sdk::ruma::events::sticker::StickerEventContent;
            use matrix_sdk::ruma::events::OriginalSyncMessageLikeEvent;
            let h = Arc::clone(&handler);
            let tasks = Arc::clone(&self.notification_tasks);
            let client_clone = client.clone();
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: OriginalSyncMessageLikeEvent<StickerEventContent>,
                      raw: matrix_sdk::event_handler::RawEvent,
                      room: Room| {
                    let h = Arc::clone(&h);
                    let client_clone = client_clone.clone();
                    let raw = raw.get().to_owned();
                    spawn_notification(
                        &tasks,
                        handle_sticker_notification(
                            ev,
                            raw,
                            room,
                            client_clone,
                            h,
                            session_start_ms,
                        ),
                    );
                    std::future::ready(())
                },
            ));
        }

        // Global typing-notification handler. Fires for every room whenever
        // the set of typing users changes. Self is filtered out so the UI
        // never shows the local user in the typing bar.
        {
            use matrix_sdk::ruma::events::typing::SyncTypingEvent;
            let h = Arc::clone(&handler);
            let me = client.user_id().map(|u| u.to_owned());
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: SyncTypingEvent, room: Room| {
                    let h = Arc::clone(&h);
                    let me = me.clone();
                    handle_typing_notification(ev, room, h, me)
                },
            ));
        }

        // Presence polling task.
        // SyncService uses SlidingSync (MSC3575) which does not include the
        // presence extension, so add_event_handler(PresenceEvent) never fires.
        // Instead poll GET /_matrix/client/v3/presence/{userId}/status for each
        // DM counterpart every 60 s.
        {
            let h = Arc::clone(&handler);
            let client_p = client.clone();
            let stop_rx_presence = stop_rx.clone();
            let presence_enabled_p = std::sync::Arc::clone(&self.presence_polling_enabled);
            let dm_counterparts = Arc::clone(&self.dm_counterparts);
            let last_poll = Arc::clone(&self.presence_last_poll);
            let forbidden_presence = Arc::clone(&self.forbidden_presence);
            let app_cache_db_p = Arc::clone(&self.app_cache_db);
            self.spawn_tracked(
                "presence-poller",
                watch_presence(
                    h,
                    client_p,
                    stop_rx_presence,
                    presence_enabled_p,
                    dm_counterparts,
                    last_poll,
                    forbidden_presence,
                    app_cache_db_p,
                ),
            );
        }

        // Build SyncService. `with_offline_mode` lets matrix-sdk-ui handle
        // transient transport failures itself: instead of failing into
        // State::Error, the supervisor moves to State::Offline and polls
        // `/_matrix/client/versions` in the background until the server is
        // reachable, then transitions back to State::Running and restarts the
        // sync child tasks — no manual stop/start cycle or exponential
        // backoff needed on our side.
        //
        // The MSC4262 Profiles extension is always on, so global profile
        // changes made on another device (timezone, status, name, avatar)
        // arrive via sync; see the own-profile watcher below.
        let sync_service = match self.rt.block_on(
            SyncService::builder(client.clone())
                .with_offline_mode()
                .build(),
        ) {
            Ok(s) => Arc::new(s),
            Err(e) => {
                {
                    let guard = handler.lock();
                    guard.on_error("sync_init", &e.to_string(), false);
                }
                // Undo the handlers and tasks registered above: the retry
                // registers them again.
                self.stop_sync();
                return;
            }
        };
        self.sync_service = Some(Arc::clone(&sync_service));

        // Mirror this device's MatrixRTC participation into the MSC4426
        // `m.call` profile field (set on joining a call, cleared on leaving
        // the last one). Idempotent across sync restarts.
        client.enable_automatic_call_status(true);

        // Own-profile watcher (MSC4262). Profile fields aren't account data,
        // so none of the account-data watchers see a change made on another
        // device; the Profiles extension enabled above is the only push
        // signal for them. Without server support the stream never emits
        // past its initial value and this task just idles.
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            let stop_rx = stop_rx.clone();
            self.spawn_tracked(
                "own-profile-watcher",
                watch_own_profile(h, client_clone, stop_rx),
            );
        }

        // Room info watcher: maintains a per-room cache and re-emits the room
        // list on every notable update. The notable_update_receiver carries the
        // `room_id` of the room that actually changed; we use that to rebuild
        // only that room's `RoomInfo` instead of walking `joined_rooms()` and
        // fanning out into per-room SQLite queries on every read-receipt /
        // latest-event burst.
        //
        // Changes matrix-sdk does not report as notable updates (`m.call.member`
        // state, ignore-list changes, a DM's member list arriving) send the
        // affected room ID on this channel so the watcher rebuilds that room.
        let (room_rebuild_tx, room_rebuild_rx) =
            tokio::sync::mpsc::unbounded_channel::<OwnedRoomId>();
        let dm_members_rebuild_tx = room_rebuild_tx.clone();
        let call_recheck_tx = room_rebuild_tx.clone();
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            let mut notable_rx = client.room_info_notable_update_receiver();
            // A message edit is not a `RoomInfoNotableUpdateReasons` variant
            // (matrix-sdk-base only flags display-name/membership/encryption/
            // etc. as "notable"), so without this the pinned-messages banner
            // would show the original content forever, even after another
            // notable update forced a rebuild — `resolve_pinned_event`
            // (mod.rs) would just re-fetch the same unedited event again.
            // The generic event-cache stream fires for *any* live sync
            // delta in a room (edits included, since an edit is just a new
            // `m.room.message` timeline event), so it's the resolution
            // source for that fix: filtered below to rooms that currently
            // have pins, it's the trigger that makes the already-correct
            // (post-fix) `resolve_pinned_event` actually get re-run.
            // The event cache is always enabled, so `None` is not expected; if it
            // ever happens the listener simply never fires.
            let mut generic_updates_rx = client
                .event_cache()
                .map(|ec| ec.subscribe_to_room_generic_updates());
            let mut stop_rx_rooms = stop_rx.clone();
            let packs_cache = Arc::clone(&self.image_packs);
            let write_pending = Arc::clone(&self.user_pack_write_pending);
            let packs_dirty = Arc::clone(&self.packs_dirty);
            let active_rooms = Arc::clone(&self.active_rooms);
            let msc2545_legacy_compat = Arc::clone(&self.msc2545_legacy_compat);
            // Open the per-account cache DBs for this session.
            // Load persisted backfill timestamps now so the first
            // on_rooms_updated() already classifies rooms correctly;
            // both connections stay open until the next start_sync
            // (account switch) or app exit.
            {
                // data_dir is already the per-account SDK store dir; only
                // open if we're actually logged in (user_id is known).
                if client.user_id().is_some() {
                    {
                        let mut db = self.app_cache_db.lock();
                        *db = None; // close any previous session's connection
                    }
                    {
                        let mut db = self.search_db.lock();
                        *db = None; // close any previous session's connection
                    }
                    {
                        let mut db = self.thread_read_db.lock();
                        *db = None; // close any previous session's connection
                    }
                    self.sdk_media_fetched.lock().clear();
                    if let Some(conn) = open_app_cache_db(&self.data_dir) {
                        load_backfill_ts_conn(&conn, &self.backfill_previews);
                        // Restore persisted presence-forbidden set so users
                        // that returned 403 in a previous session are not
                        // re-polled after restart.
                        {
                            let persisted = backfill::load_presence_forbidden_conn(&conn);
                            let mut fp = self.forbidden_presence.lock();
                            for uid_str in persisted {
                                if let Ok(uid) = uid_str.parse() {
                                    fp.insert(uid);
                                }
                            }
                        }
                        {
                            let mut db = self.app_cache_db.lock();
                            *db = Some(conn);
                        }
                    }
                    if let Some(conn) = open_search_db(&self.data_dir) {
                        let mut db = self.search_db.lock();
                        *db = Some(conn);
                    }
                    // Restore persisted per-thread read markers so the
                    // thread-unread dot stays cleared across a restart (the
                    // homeserver does not reliably echo our own threaded
                    // receipts back — see `thread_read_db`).
                    if let Some(conn) = open_thread_read_db(&self.data_dir) {
                        {
                            let mut markers = self.thread_read_markers.write();
                            for (room_id, root_id, ts_ms) in load_thread_read_markers_conn(&conn) {
                                if ts_ms <= 0 {
                                    continue;
                                }
                                if let (Ok(rid), Ok(root)) = (
                                    room_id.parse::<matrix_sdk::ruma::OwnedRoomId>(),
                                    root_id.parse::<matrix_sdk::ruma::OwnedEventId>(),
                                ) {
                                    markers.insert((rid, root), ts_ms as u64);
                                }
                            }
                        }
                        let mut db = self.thread_read_db.lock();
                        *db = Some(conn);
                    }
                }
            }
            let previews = Arc::clone(&self.backfill_previews);
            let dm_counterparts_w = Arc::clone(&self.dm_counterparts);
            let app_cache_db_rw = Arc::clone(&self.app_cache_db);
            let room_state_cache_rw = Arc::clone(&self.room_state_cache);
            let mut room_rebuild_rx = room_rebuild_rx;

            let in_flight_rw = self.in_flight_ctx();
            self.spawn_tracked("room-list-cache-fill", async move {
                use matrix_sdk::RoomState;

                // Initial cache fill. `room_info_notable_update_receiver`
                // only fires on *notable* room transitions (display-name,
                // member changes, encryption state, …). After
                // `restore_session()` the matrix-sdk has already
                // repopulated `joined_rooms()` from the SQLite cache, but
                // no notable update is emitted until the server actually
                // sends one — so on a quiet restored session the UI
                // would sit forever on an empty room list. Walk the
                // cached set once into our per-room cache before entering
                // the recv loop. On a fresh login `joined_rooms()` is
                // empty here and we emit an empty list, which is then
                // overwritten as the first sync's notable updates arrive.
                let mut cache: std::collections::HashMap<
                    OwnedRoomId,
                    crate::ffi::RoomInfo,
                > = std::collections::HashMap::new();
                let mut prev_sort_keys = super::room_list_fingerprint(&[]);
                for room in client_clone.joined_rooms() {
                    if let Some(info) = super::build_room_info(&client_clone, &room, &app_cache_db_rw).await {
                        cache.insert(room.room_id().to_owned(), info);
                    }
                }
                refresh_dm_counterparts(&dm_counterparts_w, &cache);
                emit_snapshot(&cache, &previews, &h);

                let mut invites = build_invite_infos(&client_clone).await;
                {
                    let guard = h.lock();
                    guard.on_invites_updated(&invites);
                }
                let mut my_knocks = build_knocked_room_infos(&client_clone).await;
                {
                    let guard = h.lock();
                    guard.on_my_knocks_updated(&my_knocks);
                }
                // Initial prefs snapshot — fired BEFORE on_rooms_updated so
                // the UI has pendingRestoreRoom_ set when the room list
                // arrives and can navigate immediately on first paint.
                let mut prev_prefs = account::read_prefs_json(&client_clone).await;
                {
                    let guard = h.lock();
                    guard.on_account_prefs_updated(&prev_prefs);
                }

                // Initial MSC4278 media-preview config snapshot.
                let mut prev_media_preview =
                    account::read_media_preview_config_json(&client_clone).await;
                {
                    let guard = h.lock();
                    guard.on_media_preview_config_updated(&prev_media_preview);
                }

                // Initial image-pack snapshot, same reasoning as for the
                // room list: piggy-back on the same wakeup channel so
                // both lists arrive together after every notable
                // sync delta.
                //
                // The HTTP fetch cache lives here so it persists across
                // rebuilds for the lifetime of this sync session.  Each
                // (room_id, state_key) pair is fetched at most once —
                // subsequent notable-update rebuilds reuse the result.
                let mut http_pack_cache: super::PackFetchCache = std::collections::HashMap::new();
                let active_rooms_snapshot = active_rooms.lock().clone();
                let legacy_compat = msc2545_legacy_compat.load(std::sync::atomic::Ordering::Relaxed);
                let previous = packs_cache.lock().clone();
                let pks = { let _in_flight = in_flight_rw.guard("image-packs"); rebuild_image_packs(&client_clone, &mut http_pack_cache, &active_rooms_snapshot, &app_cache_db_rw, &room_state_cache_rw, legacy_compat, &previous).await };
                { let mut g = packs_cache.lock(); *g = pks; }
                { let guard = h.lock(); guard.on_image_packs_updated(); }

                // A call membership that lapses sends nothing, so rooms shown
                // with a call are looked at again now and then.
                const CALL_RECHECK: std::time::Duration = std::time::Duration::from_secs(60);
                let mut call_recheck = tokio::time::interval_at(
                    tokio::time::Instant::now() + CALL_RECHECK,
                    CALL_RECHECK,
                );
                call_recheck.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Delay);

                const USER_PACK_ECHO_LIMIT: std::time::Duration = std::time::Duration::from_secs(60);
                // When a user-pack write was first seen waiting for its echo.
                let mut pending_since: Option<std::time::Instant> = None;

                loop {
                    use matrix_sdk_base::RoomInfoNotableUpdateReasons;
                    tokio::select! {
                        _ = stop_rx_rooms.changed() => {
                            if *stop_rx_rooms.borrow() { break; }
                        }
                        _ = call_recheck.tick() => {
                            let in_call: Vec<OwnedRoomId> = cache
                                .iter()
                                .filter(|(_, info)| info.has_active_call)
                                .map(|(id, _)| id.clone())
                                .collect();
                            for room_id in in_call {
                                let _ = call_recheck_tx.send(room_id);
                            }
                        }
                        Some(room_id) = room_rebuild_rx.recv() => {
                            // Something the notable-update stream does not
                            // report changed in this room (call members, the
                            // ignore list, a DM's member list): rebuild its
                            // RoomInfo, then emit.
                            if let Some(room) = client_clone.get_room(&room_id) {
                                if room.state() == RoomState::Joined {
                                    if let Some(info) =
                                        super::build_room_info(&client_clone, &room, &app_cache_db_rw).await
                                    {
                                        cache.insert(room_id, info);
                                    }
                                }
                            }
                            refresh_dm_counterparts(&dm_counterparts_w, &cache);
                            let sort_keys = {
                                let mut tmp: Vec<crate::ffi::RoomInfo> =
                                    cache.values().cloned().collect();
                                apply_backfill_previews(&mut tmp, &previews);
                                super::room_list_fingerprint(&tmp)
                            };
                            if sort_keys != prev_sort_keys {
                                prev_sort_keys = sort_keys;
                                emit_snapshot(&cache, &previews, &h);
                            }
                        }
                        result = async {
                            match generic_updates_rx.as_mut() {
                                Some(rx) => rx.recv().await,
                                None => std::future::pending().await,
                            }
                        } => {
                            use tokio::sync::broadcast::error::RecvError as GenericRecvError;
                            let room_id = match result {
                                Ok(update) => update.room_id,
                                // Lagged just means we missed some
                                // room-generic pings; the room in question
                                // will still get picked up by the next
                                // notable update or generic ping that does
                                // arrive, so there's nothing to recover here
                                // (unlike notable_rx's Lagged, which drives a
                                // full resync because it's also the room
                                // list's only membership/leave signal).
                                Err(GenericRecvError::Lagged(_)) => continue,
                                Err(GenericRecvError::Closed) => continue,
                            };
                            // This stream has no per-event detail, so it
                            // can't tell "an edit landed on the pinned
                            // event" apart from "any other message arrived
                            // in this room" — cheaply filter to rooms that
                            // currently have pins so an unrelated chat
                            // message elsewhere doesn't trigger a rebuild.
                            let has_pins = cache
                                .get(&room_id)
                                .map(|info| !info.pinned_events.is_empty())
                                .unwrap_or(false);
                            if !has_pins {
                                continue;
                            }
                            if let Some(room) = client_clone.get_room(&room_id) {
                                if room.state() == RoomState::Joined {
                                    if let Some(info) =
                                        super::build_room_info(&client_clone, &room, &app_cache_db_rw).await
                                    {
                                        cache.insert(room_id, info);
                                    }
                                }
                            }
                            refresh_dm_counterparts(&dm_counterparts_w, &cache);
                            let sort_keys = {
                                let mut tmp: Vec<crate::ffi::RoomInfo> =
                                    cache.values().cloned().collect();
                                apply_backfill_previews(&mut tmp, &previews);
                                super::room_list_fingerprint(&tmp)
                            };
                            if sort_keys != prev_sort_keys {
                                prev_sort_keys = sort_keys;
                                emit_snapshot(&cache, &previews, &h);
                            }
                        }
                        result = notable_rx.recv() => {
                            use tokio::sync::broadcast::error::{RecvError, TryRecvError};
                            // Accumulate reasons + the set of changed room
                            // IDs across a short debounce window. matrix-sdk
                            // emits 5-30 notable updates per second during
                            // read-receipt / latest-event bursts; we coalesce
                            // them into one apply pass so the UI sees one
                            // emit per burst, not 30. The set is a HashSet
                            // so the same room mentioned multiple times in
                            // the window only triggers one rebuild.
                            let mut combined = RoomInfoNotableUpdateReasons::empty();
                            let mut changed: std::collections::HashSet<OwnedRoomId> =
                                std::collections::HashSet::new();
                            let mut full_resync = false;
                            match result {
                                Ok(update) => {
                                    combined |= update.reasons;
                                    changed.insert(update.room_id);
                                }
                                Err(RecvError::Lagged(_)) => {
                                    // Missed updates — assume the worst so
                                    // we rebuild everything that might
                                    // have changed.
                                    combined = RoomInfoNotableUpdateReasons::all();
                                    full_resync = true;
                                }
                                Err(RecvError::Closed) => break,
                            }
                            tokio::time::sleep(std::time::Duration::from_millis(150)).await;
                            loop {
                                match notable_rx.try_recv() {
                                    Ok(u) => {
                                        combined |= u.reasons;
                                        changed.insert(u.room_id);
                                    }
                                    Err(TryRecvError::Empty)  => break,
                                    Err(TryRecvError::Closed) => break,
                                    Err(TryRecvError::Lagged(_)) => {
                                        combined = RoomInfoNotableUpdateReasons::all();
                                        full_resync = true;
                                    }
                                }
                            }
                            if full_resync {
                                // Recover from a missed-update overflow by
                                // re-walking joined_rooms(). Replaces the
                                // cache wholesale so rooms that left while
                                // we lagged are dropped.
                                changed.clear();
                                for room in client_clone.joined_rooms() {
                                    changed.insert(room.room_id().to_owned());
                                }
                                let stale: Vec<OwnedRoomId> = cache
                                    .keys()
                                    .filter(|rid| !changed.contains(*rid))
                                    .cloned()
                                    .collect();
                                for rid in stale {
                                    cache.remove(&rid);
                                }
                            }
                            // Joining (or leaving) an upgraded room's successor
                            // changes whether its tombstoned predecessor is
                            // listed, though the predecessor itself sees no
                            // update — re-evaluate it alongside.
                            let predecessors: Vec<OwnedRoomId> = changed
                                .iter()
                                .filter_map(|id| client_clone.get_room(id))
                                .filter_map(|r| r.predecessor_room())
                                .map(|p| p.room_id)
                                .collect();
                            changed.extend(predecessors);
                            // Apply: per-room rebuild. Rooms whose membership
                            // moved out of `Joined` (left/kicked) or that were
                            // tombstoned with a joined successor are dropped
                            // from the cache, so the next emit omits them.
                            for room_id in &changed {
                                let room = client_clone.get_room(room_id);
                                let still_joined = room
                                    .as_ref()
                                    .map(|r| r.state() == RoomState::Joined)
                                    .unwrap_or(false);
                                if let (Some(room), true) = (room, still_joined) {
                                    if let Some(info) =
                                        super::build_room_info(&client_clone, &room, &app_cache_db_rw).await
                                    {
                                        cache.insert(room_id.clone(), info);
                                    } else {
                                        // Replaced by a joined successor — exclude from the UI.
                                        cache.remove(room_id);
                                    }
                                } else {
                                    cache.remove(room_id);
                                }
                            }
                            refresh_dm_counterparts(&dm_counterparts_w, &cache);
                            let sort_keys = {
                                let mut tmp: Vec<crate::ffi::RoomInfo> =
                                    cache.values().cloned().collect();
                                apply_backfill_previews(&mut tmp, &previews);
                                super::room_list_fingerprint(&tmp)
                            };
                            if sort_keys != prev_sort_keys {
                                prev_sort_keys = sort_keys;
                                emit_snapshot(&cache, &previews, &h);
                            }

                            // Pushed only on a change: each push rebuilds the room list.
                            let current = build_invite_infos(&client_clone).await;
                            if current != invites {
                                invites = current;
                                h.lock().on_invites_updated(&invites);
                            }
                            let current = build_knocked_room_infos(&client_clone).await;
                            if current != my_knocks {
                                my_knocks = current;
                                h.lock().on_my_knocks_updated(&my_knocks);
                            }
                            // Image packs only change on membership events
                            // (joining/leaving changes which room packs are
                            // visible), when the account-data watcher set
                            // `packs_dirty` (user pack or emote-rooms list
                            // changed via any client), or while our own write
                            // echo is still in flight. Skip the O(all-rooms)
                            // SQLite sweep on pure read-receipt / recency /
                            // typing bursts that only carry the NONE reason —
                            // but the cheap, local-only prefs / global
                            // media-preview checks below still run on every
                            // tick: neither sets a
                            // `RoomInfoNotableUpdateReasons` bit (there isn't
                            // one for generic account-data changes), so
                            // gating them the same way as the image-pack
                            // rebuild would mean a quiet session (no
                            // membership change, no pack activity) could go
                            // arbitrarily long without ever reconciling a
                            // stale local cache against a confirmed server
                            // value.
                            let pack_dirty =
                                packs_dirty.swap(false, std::sync::atomic::Ordering::AcqRel);
                            let membership_changed = combined
                                .contains(RoomInfoNotableUpdateReasons::MEMBERSHIP);
                            let echo_pending =
                                write_pending.load(std::sync::atomic::Ordering::Acquire);
                            let active_rooms_snapshot = active_rooms.lock().clone();
                            if membership_changed || pack_dirty || echo_pending {
                                // Refresh image packs on the same tick.
                                // Account-data and state-event changes that
                                // matter for image packs flow through the
                                // same sync deltas that produce notable
                                // room updates; piggy-backing keeps us off
                                // a polling timer and out of the event
                                // handler machinery.
                                let legacy_compat = msc2545_legacy_compat.load(std::sync::atomic::Ordering::Relaxed);
                                let previous = packs_cache.lock().clone();
                                let pks = { let _in_flight = in_flight_rw.guard("image-packs"); rebuild_image_packs(&client_clone, &mut http_pack_cache, &active_rooms_snapshot, &app_cache_db_rw, &room_state_cache_rw, legacy_compat, &previous).await };
                                let mut g = packs_cache.lock();
                                use std::sync::atomic::Ordering;
                                use crate::image_packs::PackSource;

                                let has_user = pks.iter().any(|p| p.source == PackSource::User);

                                // Keep the cached user pack over the rebuild
                                // while our own write hasn't echoed back: the
                                // state store still holds the older one.
                                let cached_user = g.iter()
                                    .find(|p| p.source == PackSource::User)
                                    .cloned();
                                // Another client's write can replace ours before
                                // the echo, which then never matches: give up.
                                let waited = echo_waited(
                                    &mut pending_since,
                                    write_pending.load(Ordering::Acquire),
                                    std::time::Instant::now(),
                                );
                                let should_preserve = write_pending.load(Ordering::Acquire)
                                    && waited < USER_PACK_ECHO_LIMIT
                                    && cached_user.as_ref().is_some_and(|cached| {
                                        pks.iter().find(|p| p.source == PackSource::User) != Some(cached)
                                    });

                                if should_preserve {
                                    let mut merged: Vec<_> = pks.into_iter()
                                        .filter(|p| p.source != PackSource::User)
                                        .collect();
                                    if let Some(cu) = cached_user {
                                        merged.insert(0, cu);
                                    }
                                    *g = merged;
                                } else {
                                    if has_user {
                                        write_pending.store(false, Ordering::Release);
                                        pending_since = None;
                                    }
                                    *g = pks;
                                }
                                drop(g);
                                let guard = h.lock();
                                guard.on_image_packs_updated();
                            }
                            // Check for prefs changes on the same tick.
                            // `save_prefs` does a fire-and-forget PUT which
                            // echoes back as an account-data event in the
                            // next sync, triggering a notable update.
                            let cur_prefs = account::read_prefs_json(&client_clone).await;
                            if cur_prefs != prev_prefs {
                                {
                                    let guard = h.lock();
                                    guard.on_account_prefs_updated(&cur_prefs);
                                }
                                prev_prefs = cur_prefs;
                            }

                            // MSC4278 media-preview config on the same tick.
                            let cur_media_preview =
                                account::read_media_preview_config_json(&client_clone).await;
                            if cur_media_preview != prev_media_preview {
                                {
                                    let guard = h.lock();
                                    guard.on_media_preview_config_updated(&cur_media_preview);
                                }
                                prev_media_preview = cur_media_preview;
                            }
                        }
                    }
                }
            });
        }

        // The call banner leaves out ignored users, so a change to the ignore
        // list refreshes the rooms that have a call in them.
        {
            let tx = room_rebuild_tx.clone();
            let client_clone = client.clone();
            self.spawn_tracked("ignore-list-call-refresh", async move {
                let mut changes = client_clone.subscribe_to_ignore_user_list_changes();
                while changes.next().await.is_some() {
                    for room in client_clone.joined_rooms() {
                        if super::rtc::sticky::room_has_call_members(&room).await {
                            let _ = tx.send(room.room_id().to_owned());
                        }
                    }
                }
            });
        }

        // Propagate m.call.member state changes into the room-info watcher.
        // matrix-sdk does not emit a RoomInfoNotableUpdate for call-member
        // state events, so without this handler the room list would never
        // refresh has_active_call mid-session (icon persists after call ends).
        {
            use matrix_sdk::ruma::events::{call::member::CallMemberEventContent, SyncStateEvent};
            self.event_handler_handles.push(client.add_event_handler(
                move |_ev: SyncStateEvent<CallMemberEventContent>, room: Room| {
                    let tx = room_rebuild_tx.clone();
                    async move {
                        let _ = tx.send(room.room_id().to_owned());
                    }
                },
            ));
        }

        // A room's world (`dev.tesseract.world`) changed: drop the cached room
        // state so the re-query reads it fresh, then ping the UI.
        #[cfg(any(feature = "world", test))]
        {
            use matrix_sdk::ruma::events::SyncStateEvent;
            let h = Arc::clone(&handler);
            let cache = Arc::clone(&self.room_state_cache);
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: SyncStateEvent<super::world_event::WorldRawEventContent>, room: Room| {
                    let h = Arc::clone(&h);
                    let cache = Arc::clone(&cache);
                    async move {
                        super::invalidate_room_state_cache(&cache, &room.room_id().to_owned());
                        super::world_event::on_world_state_event(
                            ev.state_key(),
                            room.room_id().as_str(),
                            &mut |rid| h.lock().on_room_world_changed(rid),
                        );
                    }
                },
            ));
        }

        // Live refresh of MSC4391 bot command descriptions. Sliding sync never
        // delivers custom state, so `set_active_room`'s fetch is the source of
        // truth; these handlers catch description events and bot membership
        // changes that arrive in a room's timeline afterwards (best effort).
        // They only send the room ID; a debounced task does the refetch.
        {
            use matrix_sdk::ruma::events::{room::member::SyncRoomMemberEvent, SyncStateEvent};
            let (bot_refresh_tx, mut bot_refresh_rx) =
                tokio::sync::mpsc::unbounded_channel::<OwnedRoomId>();

            let tx = bot_refresh_tx.clone();
            self.event_handler_handles.push(client.add_event_handler(
                move |_ev: SyncStateEvent<
                    super::bot_commands::CommandDescriptionStableRawEventContent,
                >,
                      room: Room| {
                    let tx = tx.clone();
                    async move {
                        let _ = tx.send(room.room_id().to_owned());
                    }
                },
            ));
            let tx = bot_refresh_tx.clone();
            self.event_handler_handles.push(client.add_event_handler(
                move |_ev: SyncStateEvent<
                    super::bot_commands::CommandDescriptionUnstableRawEventContent,
                >,
                      room: Room| {
                    let tx = tx.clone();
                    async move {
                        let _ = tx.send(room.room_id().to_owned());
                    }
                },
            ));

            let tx = bot_refresh_tx;
            let cache = Arc::clone(&self.bot_commands);
            // Bots that left and so dropped out of the cached list.
            let departed = Arc::new(Mutex::new(
                std::collections::HashSet::<(OwnedRoomId, String)>::new(),
            ));
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: SyncRoomMemberEvent, room: Room| {
                    let tx = tx.clone();
                    let cache = Arc::clone(&cache);
                    let departed = Arc::clone(&departed);
                    async move {
                        let SyncStateEvent::Original(ev) = ev else {
                            return;
                        };
                        let new = ev.content.membership.as_str();
                        let prev = ev
                            .unsigned
                            .prev_content
                            .as_ref()
                            .map(|c| c.membership.as_str());
                        let needs = {
                            let g = cache.lock();
                            let cached = g.get(room.room_id()).map(|v| v.as_slice());
                            let key = (room.room_id().to_owned(), ev.state_key.to_string());
                            let mut departed = departed.lock();
                            let needs = crate::bot_commands::member_event_needs_refresh(
                                cached,
                                departed.contains(&key),
                                ev.state_key.as_str(),
                                prev,
                                new,
                            );
                            if needs && new != "join" {
                                departed.insert(key);
                            }
                            needs
                        };
                        if needs {
                            let _ = tx.send(room.room_id().to_owned());
                        }
                    }
                },
            ));

            let client_clone = client.clone();
            let room_state_cache = Arc::clone(&self.room_state_cache);
            let bot_commands = Arc::clone(&self.bot_commands);
            let active_rooms = Arc::clone(&self.active_rooms);
            let handler = self.handler.clone();
            let in_flight = self.in_flight_ctx();
            let mut stop_rx_bot = stop_rx.clone();
            self.spawn_tracked("bot-commands-refresh", async move {
                let mut debouncer = crate::bot_commands::RefreshDebouncer::new(
                    crate::bot_commands::REFRESH_DEBOUNCE,
                );
                loop {
                    let sleep = match debouncer.next_deadline() {
                        Some(d) => tokio::time::sleep_until(d.into()),
                        // Nothing pending: park far in the future.
                        None => tokio::time::sleep(std::time::Duration::from_secs(3600)),
                    };
                    tokio::select! {
                        _ = stop_rx_bot.changed() => {
                            if *stop_rx_bot.borrow() { break; }
                        }
                        got = bot_refresh_rx.recv() => {
                            let Some(rid) = got else { break };
                            debouncer.note(rid.to_string(), std::time::Instant::now());
                        }
                        _ = sleep => {
                            for room_id in debouncer.take_due(std::time::Instant::now()) {
                                let Ok(rid) = room_id.parse::<OwnedRoomId>() else { continue };
                                let has_cache = bot_commands.lock().contains_key(&rid);
                                let is_active = active_rooms.lock().iter().any(|r| *r == room_id);
                                if !crate::bot_commands::should_refresh_room(has_cache, is_active) {
                                    continue;
                                }
                                super::invalidate_room_state_cache(&room_state_cache, &rid);
                                refresh_room_bot_commands(
                                    &client_clone,
                                    &room_state_cache,
                                    &bot_commands,
                                    handler.as_ref(),
                                    &in_flight,
                                    &room_id,
                                )
                                .await;
                            }
                        }
                    }
                }
            });
        }

        // Recovery state watcher (Step 6).
        //
        // `client.encryption().recovery().state()` starts as `Unknown` and is
        // only populated once the relevant account-data events arrive during
        // the first sync cycle. Without this watcher, a UI that calls
        // `needs_recovery()` right after `start_sync()` always sees `false`.
        //
        // Every state transition triggers an extra `on_backup_progress` so the
        // UI gets a chance to re-evaluate `needs_recovery()`. Reusing that
        // callback (instead of adding a dedicated one) keeps the FFI small —
        // the UI was already re-checking via this slot.
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            let state_code = Arc::clone(&self.backup_state_code);
            let imported = Arc::clone(&self.imported_keys);
            let stop_rx = stop_rx.clone();

            self.spawn_tracked(
                "recovery-state-watcher",
                watch_recovery_state(h, client_clone, state_code, imported, stop_rx),
            );
        }

        // Backup-state watcher (Step 6).
        //
        // Subscribes to `Backups::state_stream()` for high-level transitions
        // (Unknown → Enabling → Downloading → Enabled, etc.) and emits an
        // `on_backup_progress` callback on every change.
        //
        // `total_keys` is left at 0 because matrix-sdk does not expose a cheap
        // "how many keys does the backup contain" query.
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            let state_code = Arc::clone(&self.backup_state_code);
            let imported = Arc::clone(&self.imported_keys);
            let stop_rx = stop_rx.clone();

            self.spawn_tracked(
                "backup-state-watcher",
                watch_backup_state(h, client_clone, state_code, imported, stop_rx),
            );
        }

        // Imported-room-keys watcher (Step 6).
        //
        // `Encryption::room_keys_received_stream()` only becomes available once
        // the OlmMachine is initialised — which can lag a beat behind login. If
        // we were to call it once at start_sync time it might return `None`,
        // and we'd silently miss every batch (this is exactly what made the
        // recovery dialog show "0 keys imported").
        //
        // So we poll with a short backoff until the stream becomes available,
        // then forward each batch's `.len()` into the shared imported_keys
        // counter and re-emit an `on_backup_progress` so the UI updates live.
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            let state_code = Arc::clone(&self.backup_state_code);
            let imported = Arc::clone(&self.imported_keys);
            let stop_rx = stop_rx.clone();

            self.spawn_tracked(
                "imported-keys-watcher",
                watch_imported_keys(h, client_clone, state_code, imported, stop_rx),
            );
        }

        // RoomListService state watcher.
        //
        // Surfaces the high-level sliding-sync phases (Init → SettingUp →
        // Running, plus Recovering on reconnect) so the UI can show a
        // "Syncing rooms…" status while the joined-room set is still being
        // hydrated. The SyncService itself only exposes Idle/Running/Error;
        // the room-list service is where the actually-interesting transitions
        // live.
        //
        // Emits an initial snapshot before the recv loop so a UI that opens
        // before the first transition still has a starting value, matching
        // the backup-state watcher above.
        {
            let h = Arc::clone(&handler);
            let svc_clone = Arc::clone(&sync_service);
            let stop_rx = stop_rx.clone();

            self.spawn_tracked(
                "room-list-state-watcher",
                watch_room_list_state(h, svc_clone, stop_rx),
            );
        }

        // Load the member list of every DM that never had it loaded, so the DM
        // partner (room-list dot, header presence, avatar fallback) is known.
        {
            let client_clone = client.clone();
            let svc_clone = Arc::clone(&sync_service);
            let stop_rx = stop_rx.clone();
            let tx = dm_members_rebuild_tx;
            self.spawn_tracked(
                "dm-member-fetch",
                fetch_dm_members_once(client_clone, svc_clone, tx, stop_rx),
            );
        }

        // Verification state watcher.
        //
        // Subscribes to `client.encryption().verification_state()` so the UI
        // is notified whenever the cross-signing verified status of the current
        // account changes (Unknown → Unverified → Verified). Fires an initial
        // snapshot on startup so the UI always has a starting value.
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            let stop_rx = stop_rx.clone();

            self.spawn_tracked(
                "verification-state-watcher",
                watch_verification_state(h, client_clone, stop_rx),
            );
        }

        // User identity watcher: reports whose cross-signing identity changed
        // in the crypto store (downloaded keys, a signature we just uploaded
        // after verifying someone, a reset), so an open profile can re-read
        // its trust state.
        {
            let h = Arc::clone(&handler);
            let client_clone = client.clone();
            let stop_rx = stop_rx.clone();
            self.spawn_tracked(
                "user-identity-watcher",
                watch_user_identities(h, client_clone, stop_rx),
            );
        }

        // Incoming verification request handler (no-op when the
        // encryption-only presync already registered it).
        self.register_verification_request_handler(&client, &handler);

        // Account-data image-pack watcher: set `packs_dirty` whenever the user
        // pack or emote-rooms subscription changes so the notable-update loop
        // can rebuild image packs without relying on the catch-all NONE reason
        // (which also fires on read-receipts, typing, and recency stamps).
        {
            use matrix_sdk::ruma::events::AnyGlobalAccountDataEvent;
            let packs_dirty_eh = Arc::clone(&self.packs_dirty);
            self.event_handler_handles.push(client.add_event_handler(
                move |ev: AnyGlobalAccountDataEvent| {
                    let packs_dirty_eh = Arc::clone(&packs_dirty_eh);
                    async move {
                        let type_str = ev.event_type().to_string();
                        if matches!(
                            type_str.as_str(),
                            crate::image_packs::TYPE_USER_PACK
                                | crate::image_packs::TYPE_EMOTE_ROOMS_STABLE
                                | crate::image_packs::TYPE_EMOTE_ROOMS_UNSTABLE
                        ) {
                            packs_dirty_eh.store(true, std::sync::atomic::Ordering::Release);
                        }
                    }
                },
            ));
        }

        // Start SyncService and observe state. Transient transport failures
        // are handled by the supervisor itself (Running → Offline → Running
        // via the `/_matrix/client/versions` poller, enabled by
        // `with_offline_mode` above). A failed sync is not proof the server is
        // unreachable, though: a slow catch-up sync after a long absence times
        // out against a perfectly healthy server. So Offline/Error only arm
        // our own reachability check (see `probe_server_reachable`), and the
        // UI's offline banner follows that check, not the sync state.
        // State::Error is terminal (the offline poller's own `/versions`
        // request returned a non-recoverable error) and is still reported so
        // the shell restarts sync.
        let svc_clone = Arc::clone(&sync_service);
        let h_state = Arc::clone(&handler);
        let mut stop_rx_sv = stop_rx.clone();

        // MatrixRTC: register the CXX event sink (once, keyed to this handler)
        // and the global invitation watcher so incoming call slots surface to the
        // UI even when we haven't joined a call yet.
        {
            use crate::bridge::RtcCxxBridgeSink;
            use crate::client::rtc;
            let sink = std::sync::Arc::new(RtcCxxBridgeSink {
                handler: std::sync::Arc::clone(&handler),
            });
            rtc::register_sink(
                &client.user_id().map(|u| u.to_string()).unwrap_or_default(),
                sink,
            );
            self.rtc_sink_registered
                .store(true, std::sync::atomic::Ordering::Relaxed);
            // Tracked so stop_sync removes them: a sync restart on the same
            // client would otherwise stack a second set and ring twice.
            self.event_handler_handles
                .push(rtc::session::register_msc3401_invitation_handler(&client));
            self.event_handler_handles
                .extend(rtc::session::register_rtc_notification_handler(&client));
            // Announce MatrixRTC invites as the SDK's sticky maps change.
            self.spawn_tracked(
                "rtc-invite-watcher",
                rtc::sticky::watch_invites(client.clone()),
            );
        }

        let client_probe = client.clone();
        self.spawn_tracked("sync-supervisor", async move {
            svc_clone.start().await;

            use matrix_sdk_ui::sync_service::State as SyncServiceState;
            let mut state_stream = svc_clone.state();
            // When the next reachability check is due; `None` while sync is
            // running (no checks then).
            let mut next_probe: Option<tokio::time::Instant> = None;
            // Failed checks in a row, for the retry backoff.
            let mut probe_failures: u32 = 0;
            // Whether this supervisor told the UI the server is unreachable.
            let mut reported_unreachable = false;

            loop {
                tokio::select! {
                    _ = stop_rx_sv.changed() => {
                        // Authoritative SyncService::stop() is owned by
                        // stop_sync(); just exit the observer here so the
                        // service is not stopped twice concurrently.
                        if *stop_rx_sv.borrow() { break; }
                    }
                    Some(state) = state_stream.next() => {
                        match state {
                            SyncServiceState::Running => {
                                next_probe = None;
                                probe_failures = 0;
                                super::activity::set_error("sync-supervisor", None);
                                super::activity::set_detail("sync-supervisor", "running");
                                if reported_unreachable {
                                    reported_unreachable = false;
                                    h_state.lock().on_server_reachability(true);
                                }
                            }
                            SyncServiceState::Offline => {
                                super::activity::set_detail("sync-supervisor", "offline, retrying");
                                if next_probe.is_none() {
                                    next_probe = Some(tokio::time::Instant::now());
                                }
                            }
                            SyncServiceState::Error(e) => {
                                super::activity::set_error("sync-supervisor", Some(e.to_string()));
                                if next_probe.is_none() {
                                    next_probe = Some(tokio::time::Instant::now());
                                }
                                {
                                    let guard = h_state.lock();
                                    guard.on_error(
                                        "sync_error",
                                        &e.to_string(),
                                        false,
                                    );
                                }
                            }
                            _ => {}
                        }
                    }
                    reachable = async {
                        if let Some(at) = next_probe {
                            tokio::time::sleep_until(at).await;
                        }
                        probe_server_reachable(&client_probe).await
                    }, if next_probe.is_some() => {
                        if reachable {
                            next_probe = None;
                            probe_failures = 0;
                            if reported_unreachable {
                                reported_unreachable = false;
                                h_state.lock().on_server_reachability(true);
                            }
                        } else {
                            probe_failures = probe_failures.saturating_add(1);
                            next_probe = Some(
                                tokio::time::Instant::now() + probe_retry_delay(probe_failures),
                            );
                            if !reported_unreachable {
                                reported_unreachable = true;
                                h_state.lock().on_server_reachability(false);
                            }
                        }
                    }
                }
            }
        });
    }

    /// Requests shutdown without needing `&mut self`: flushes the latest
    /// session (OAuth or native) to disk and flips the stop channel so any
    /// task already selecting on `stop_rx` (or a `block_on_cancellable` call)
    /// unblocks immediately. Safe to call concurrently with any in-flight
    /// `&self` FFI call (`send_message`, `subscribe_room`, ...) — it only
    /// needs a *shared* borrow, so unlike `stop_sync` it is never blocked
    /// behind their `block_on`. Idempotent (guarded by `stop_requested`) so
    /// it's safe to call from both C++ (eagerly, before `stop_sync`) and from
    /// `stop_sync` itself (for callers, e.g. `Drop`, that only call that).
    ///
    /// The session-watcher task (spawned in `start_sync`) saves new tokens
    /// whenever `TokensRefreshed` fires, but its `JoinHandle` is discarded so
    /// it may be cancelled mid-flight when the runtime drops. Flushing here,
    /// while the C++ `EventHandler` is still alive, ensures the most recent
    /// refresh token is always persisted on clean shutdown.
    pub fn request_stop(&self) {
        self.cancel_sends();
        self.signal_sync_stop();
    }

    /// The part of `request_stop` that `stop_sync` needs too: it ends syncing
    /// without giving up on messages being sent.
    fn signal_sync_stop(&self) {
        if self
            .stop_requested
            .swap(true, std::sync::atomic::Ordering::AcqRel)
        {
            return; // already flushed/signalled by an earlier call
        }
        if let (Some(client), Some(handler)) = (&self.client, &self.handler) {
            if let Some(envelope) = SessionEnvelope::snapshot(client) {
                if let Ok(json) = serde_json::to_string(&envelope) {
                    {
                        let guard = handler.lock();
                        guard.on_session_refreshed(&json);
                    }
                }
            }
        }
        if let Some(tx) = &self.stop_tx {
            let _ = tx.send(true);
        }
    }

    pub fn stop_sync(&mut self) {
        self.signal_sync_stop();
        self.stop_encryption_sync();
        // Detach the handler so a sync-task callback that fires after this
        // point (tokio abort only *requests* cancellation) observes a null
        // handler and drops, instead of dereferencing the about-to-be-
        // destroyed handler.
        self.handler = None;
        self.stop_tx = None;
        // A new sync service starts with no room subscriptions: forget what
        // the old one had, or re-opening the same room subscribes nothing.
        self.last_sync_room_subscriptions.lock().clear();
        // Remove the global event-handler registrations so the notification /
        // typing / verification handlers stop firing into a handler that is
        // about to be dropped.
        if let Some(client) = &self.client {
            for eh in self.event_handler_handles.drain(..) {
                client.remove_event_handler(eh);
            }
            self.verification_request_handler_registered = false;
        }
        // Every task aborted below is collected here and actually awaited
        // (bounded) at the end of this function — see the block_on at the
        // bottom. `AbortHandle::abort()` / `JoinHandle::abort()` only
        // *request* cancellation at the task's next await point; without
        // awaiting completion there is no guarantee a task has actually
        // unwound — and released whatever it was holding, e.g. a checked-out
        // SQLite connection — by the time this function returns. That gap is
        // exactly what let a just-logged-out account's store files stay
        // locked after every reference to the Client was gone.
        let mut to_join: Vec<tokio::task::JoinHandle<()>> = Vec::new();

        if let Some(h) = self.backfill_task.lock().take() {
            h.abort();
        }
        if let Some(h) = self.uncached_backfill_task.lock().take() {
            h.abort();
        }
        if let Some(h) = self.presence_now_task.lock().take() {
            h.abort();
        }
        // Hard-abort every long-lived sync task. The stop signal above lets
        // the ones that select on it exit cleanly; aborting also cancels the
        // session-refresh watcher (which has no stop-channel arm) and closes
        // the use-after-free window where a task could still call back into
        // the C++ handler after self.handler was taken.
        for h in self.sync_tasks.drain(..) {
            h.abort();
            to_join.push(h);
        }
        // Verification watchers (and their nested SAS watchers) are spawned
        // outside `sync_tasks` because nested spawns happen from inside the
        // running future. Abort them here so an in-flight SAS does not call
        // back into the C++ handler after shutdown.
        for h in lock_or_recover(&self.verification_tasks).drain(..) {
            h.abort();
        }
        let mut notifications = std::mem::take(&mut *self.notification_tasks.lock());
        self.rt.block_on(notifications.shutdown());
        // Async media downloads (fetch_media_async / get_url_preview_async) hold
        // cloned handler Arcs and would call back through on_media_ready after
        // the handler was taken. Abort every group before the slot detaches.
        {
            let mut m = self.media_tasks.lock();
            for (_, v) in m.drain() {
                for (_, h) in v {
                    h.abort();
                }
            }
        }
        // Same use-after-free risk as media_tasks above, for in-flight
        // get_space_child_summary_async fetches.
        {
            let mut m = self.space_summary_tasks.lock();
            for (_, v) in m.drain() {
                for (_, h) in v {
                    h.abort();
                }
            }
        }
        for h in self.room_pack_tasks.get_mut().drain(..) {
            h.abort();
            to_join.push(h);
        }
        // In-flight paginate_back_async / paginate_forward_async tasks would
        // call back through on_paginate_result after the handler was taken;
        // abort them for the same use-after-free reason as media_tasks/
        // space_summary_tasks above. Previously this registry relied solely
        // on the spawned task's own tokio::select! over stop_rx to notice the
        // stop signal, which cannot interrupt a task already past that point
        // (e.g. blocked inside the SQLite write itself) — force-aborting here
        // closes that gap the same way every sibling registry already does.
        {
            let mut m = self.paginate_tasks.lock();
            for (_, h) in m.drain() {
                h.abort();
            }
        }
        // Same use-after-free hazard as `paginate_tasks` above: an in-flight
        // export holds its own clone of `self.handler` and would otherwise
        // keep calling `on_room_export_progress`/`on_room_export_complete`
        // into a handler this shell may be about to destroy. No completion
        // callback fires for these — matching `cancel_paginate_back`'s
        // "torn down, not reported" contract for a hard abort (as opposed
        // to `cancel_room_export`'s cooperative, reported cancel).
        {
            let mut m = self.export_tasks.lock();
            for (_, h) in m.drain() {
                h.abort.abort();
            }
        }
        let svc = self.sync_service.take();
        self.rt.block_on(async move {
            if let Some(svc) = svc {
                // Bounded for the same reason as the join_all below: an
                // unbounded wait here would stall this whole function (and
                // thus everything after it, including Drop's store close()
                // calls) forever if the sync loop's current iteration is
                // itself stuck on something.
                //
                // 30s, not 2s: SyncService::stop() awaits its supervisor
                // task's JoinHandle to completion (matrix-sdk-ui's
                // SyncTaskSupervisor::shutdown), which in turn waits for the
                // room-list (sliding sync, long-polling) and encryption sync
                // loops to notice the termination signal and unwind — which
                // can mean waiting out a slow or long-polling in-flight
                // request (this app configures a 30s request timeout
                // elsewhere). A too-short timeout here doesn't just skip the
                // wait — it abandons the future while the supervisor task
                // and its children keep running fully detached in the
                // background, so they can go on touching the SQLite stores
                // well after this function returns and Drop proceeds to
                // close() them, racing our own cleanup.
                if tokio::time::timeout(std::time::Duration::from_secs(30), svc.stop())
                    .await
                    .is_err()
                {
                    tracing::warn!(
                        "SyncService::stop() timed out after 30s — its \
                         supervisor task may still be running in the \
                         background"
                    );
                }
            }
            // Bounded: give every aborted task a real chance to actually
            // finish unwinding (and release any SQLite connection it was
            // holding) rather than just firing abort() and immediately
            // moving on. A task genuinely stuck past the timeout is no
            // worse than the old fire-and-forget behavior.
            let _ = tokio::time::timeout(
                std::time::Duration::from_millis(2000),
                futures_util::future::join_all(to_join),
            )
            .await;
        });
    }

    // -----------------------------------------------------------------------
    // Presence polling toggle
    // -----------------------------------------------------------------------

    /// Enable or disable background presence polling. Thread-safe — may be
    /// called from the UI thread while the polling task runs on a worker.
    pub fn set_presence_polling_enabled(&self, enabled: bool) {
        self.presence_polling_enabled
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    // -----------------------------------------------------------------------
    // Low power mode toggle
    // -----------------------------------------------------------------------

    /// Enter or leave low power mode. When active, auxiliary background work
    /// (per-room warm-check auto-pagination, the search-index backfill crawl,
    /// proactive image-pack rebuilds) bails out or pauses; the sliding-sync
    /// long-poll, encryption sync and user-driven pagination are unaffected.
    /// Thread-safe — may be called from the UI thread while the tasks run on
    /// workers.
    pub fn set_low_power_mode(&self, active: bool) {
        self.low_power_mode
            .store(active, std::sync::atomic::Ordering::Relaxed);
    }

    // -----------------------------------------------------------------------
    // Membership-change timeline rows toggle
    // -----------------------------------------------------------------------

    /// Enable or disable rendering of room membership-change rows
    /// (join/leave/kick/ban/invite/knock and their accept/reject/revoke
    /// variants) in the timeline. Thread-safe. Takes effect on the next
    /// timeline reset for currently-subscribed rooms — callers should
    /// re-`subscribe_room` the active room after toggling to refresh it
    /// immediately.
    pub fn set_show_membership_events(&self, enabled: bool) {
        self.show_membership_events
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    /// Show or hide state-event rows (server ACL, bridge information, service
    /// members and the like) in room and thread timelines; off by default.
    /// Thread-safe; takes effect on the next timeline reset, so callers
    /// re-`subscribe_room` the active room after toggling.
    pub fn set_show_state_events(&self, enabled: bool) {
        self.show_state_events
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    /// Developer setting: render events the timeline does not otherwise
    /// handle as single-line `dev.unhandled` rows. Thread-safe. matrix-sdk-ui
    /// discards filtered events when they arrive, so a change bumps a
    /// generation counter that makes the next `subscribe_room` rebuild the
    /// live timeline instead of reusing it — callers should re-`subscribe_room`
    /// the open room(s) after toggling.
    pub fn set_show_unhandled_events(&self, enabled: bool) {
        if self
            .show_unhandled_events
            .swap(enabled, std::sync::atomic::Ordering::Relaxed)
            != enabled
        {
            self.unhandled_generation
                .fetch_add(1, std::sync::atomic::Ordering::AcqRel);
        }
    }

    /// Show or hide redacted (deleted) event rows in room and thread
    /// timelines. Thread-safe; takes effect on the next timeline reset, so
    /// callers re-`subscribe_room` the active room after toggling.
    pub fn set_show_redacted_events(&self, enabled: bool) {
        self.show_redacted_events
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    // -----------------------------------------------------------------------
    // Recently-active rooms (image-pack fetch scope)
    // -----------------------------------------------------------------------

    /// Record `room_id` as recently active (main-window tab switch, pop-out
    /// window open) so `rebuild_image_packs` keeps that room's own MSC2545
    /// pack fetched over the network — see `active_rooms`'s field doc.
    /// Thread-safe; no-op for an empty `room_id`. Called from the C++ shell
    /// on every room switch / pop-out open.
    ///
    /// When the room is genuinely new to the LRU, invalidates that room's
    /// cached full state (`invalidate_room_state_cache` — a revisit should
    /// pick up server-side changes) and spawns an immediate background
    /// fetch of every pack the room defines (`refresh_room_packs`) rather
    /// than waiting for `packs_dirty` to be noticed by the next
    /// notable-sync-driven `rebuild_image_packs` pass in `start_sync`'s
    /// loop — that pass only runs when an unrelated sync event happens to
    /// wake it, which can leave a freshly-visited room's packs undiscovered
    /// indefinitely on a quiet account. This call itself stays synchronous/
    /// non-blocking (it's invoked on the UI thread) — the fetch runs on
    /// `self.rt` and reports back via `on_image_packs_updated`.
    pub fn set_active_room(&self, room_id: &str) {
        let newly_added = {
            let mut list = self.active_rooms.lock();
            crate::image_packs::push_active_room(&mut list, room_id, 8)
        };
        if newly_added {
            self.packs_dirty
                .store(true, std::sync::atomic::Ordering::Release);

            if let Some(client) = self.client.clone() {
                let app_cache_db = Arc::clone(&self.app_cache_db);
                let room_state_cache = Arc::clone(&self.room_state_cache);
                let image_packs = Arc::clone(&self.image_packs);
                let bot_commands = Arc::clone(&self.bot_commands);
                let handler = self.handler.clone();
                let room_id = room_id.to_owned();
                let legacy_compat = self
                    .msc2545_legacy_compat
                    .load(std::sync::atomic::Ordering::Relaxed);
                if let Ok(rid) = room_id.parse() {
                    super::invalidate_room_state_cache(&self.room_state_cache, &rid);
                }
                let in_flight = self.in_flight_ctx();
                let task = self.rt.spawn(async move {
                    let _in_flight = in_flight.guard("room-packs");
                    let discovered = super::refresh_room_packs(
                        &client,
                        &app_cache_db,
                        &room_state_cache,
                        &room_id,
                        legacy_compat,
                    )
                    .await;
                    // `None`: the room couldn't be read; keep what's shown.
                    if let Some(discovered) = discovered {
                        let mut g = image_packs.lock();
                        g.retain(|p| p.source_room() != room_id);
                        g.extend(discovered);
                        crate::image_packs::mark_unstable_duplicates(&mut g);
                    }
                    if let Some(h) = &handler {
                        let guard = h.lock();
                        guard.on_image_packs_updated();
                    }

                    // MSC4391 bot commands: reuses the room-state cache the
                    // pack fetch above just warmed (or warms it itself if
                    // there were no packs to discover), same "fetch on first
                    // visit" cadence as image packs — see `bot_commands`
                    // field's doc comment in mod.rs. Live changes after this
                    // are handled by the debounced refresh task in
                    // `start_sync`, which uses the same helper.
                    refresh_room_bot_commands(
                        &client,
                        &room_state_cache,
                        &bot_commands,
                        handler.as_ref(),
                        &in_flight,
                        &room_id,
                    )
                    .await;
                });
                let mut tasks = self.room_pack_tasks.lock();
                tasks.retain(|t| !t.is_finished());
                tasks.push(task);
            }
        }
    }

    /// Issue one immediate round of DM presence polls, regardless of the
    /// 60s interval cadence. Used by the UI shell when the window returns
    /// to focus so contacts don't appear stale for up to a minute after
    /// un-minimize. No-op if sync hasn't been started, presence polling
    /// is disabled, or there are no DM counterparts cached. Thread-safe.
    ///
    /// Takes `&self` (not `&mut self`) so the C++ wrapper holds only the shared
    /// FFI lock: a `&mut self` bridge method needs the exclusive lock, and once
    /// that writer is queued libc++'s writer-preferring `shared_mutex` blocks
    /// every subsequent reader — including the UI thread — until whatever slow
    /// `block_on` is holding a shared lock finishes. The one-off task is tracked
    /// in `presence_now_task` (interior-mutable) so `stop_sync` still aborts it.
    pub fn poll_presence_now(&self) {
        if !self
            .presence_polling_enabled
            .load(std::sync::atomic::Ordering::Relaxed)
        {
            return;
        }
        let Some(handler) = self.handler.as_ref().map(Arc::clone) else {
            return;
        };
        let Some(client) = self.client.clone() else {
            return;
        };
        // Fresh enough already: the data on screen is at most PRESENCE_FRESH old.
        if presence_poll_is_fresh(*self.presence_last_poll.lock(), std::time::Instant::now()) {
            return;
        }
        let dm_counterparts = Arc::clone(&self.dm_counterparts);
        let last_poll = Arc::clone(&self.presence_last_poll);
        let forbidden_presence = Arc::clone(&self.forbidden_presence);
        let app_cache_db = Arc::clone(&self.app_cache_db);
        let h = self.rt.spawn(async move {
            poll_presence_once(
                &client,
                &handler,
                &dm_counterparts,
                &last_poll,
                &forbidden_presence,
                &app_cache_db,
            )
            .await;
        });
        // Supersede any prior kick still in flight; abort only *requests*
        // cancellation, so a poll already past its await points runs to
        // completion (bounded — one presence fan-out).
        if let Some(prev) = self.presence_now_task.lock().replace(h.abort_handle()) {
            prev.abort();
        }
    }
}

/// One pass of the DM presence poll: snapshot the counterpart set, fan out
/// `GET /presence/{user}/status` for each, and deliver `on_presence_changed`
/// callbacks. Records users that return 403 Forbidden into
/// `forbidden_presence` so subsequent passes skip them. The 60s interval
/// loop and `poll_presence_now` both call this.
async fn poll_presence_once(
    client: &matrix_sdk::Client,
    handler: &Arc<Mutex<SendHandler>>,
    dm_counterparts: &Arc<parking_lot::RwLock<std::collections::HashSet<String>>>,
    last_poll: &Arc<parking_lot::Mutex<Option<std::time::Instant>>>,
    forbidden_presence: &Arc<
        parking_lot::Mutex<std::collections::HashSet<matrix_sdk::ruma::OwnedUserId>>,
    >,
    app_cache_db: &Arc<parking_lot::Mutex<Option<rusqlite::Connection>>>,
) {
    use futures_util::StreamExt;
    use matrix_sdk::ruma::api::client::presence::get_presence;
    use matrix_sdk::ruma::presence::PresenceState as RumaPresence;
    if client.user_id().is_none() {
        return;
    }
    // Stamped at the start, so a kick arriving while this pass runs skips.
    *last_poll.lock() = Some(std::time::Instant::now());
    // Snapshot the cached counterpart set under the read lock, then drop
    // the lock before any await. The room-list rebuild path refreshes it from
    // RoomInfo.dm_counterpart_user_id (see `fetch_dm_members_once` for DMs
    // whose member list was not loaded yet).
    let counterparts: Vec<String> = dm_counterparts.read().iter().cloned().collect();
    if counterparts.is_empty() {
        return;
    }
    futures_util::stream::iter(counterparts)
        .for_each_concurrent(PRESENCE_POLL_CONCURRENCY, |uid| {
            let cp = client.clone();
            let h_ref = Arc::clone(handler);
            let forbidden_clone = Arc::clone(forbidden_presence);
            let db_clone = Arc::clone(app_cache_db);
            async move {
                let Ok(user_id) = uid.parse::<matrix_sdk::ruma::OwnedUserId>() else {
                    return;
                };
                // Skip users known to return 403 Forbidden.
                if forbidden_clone.lock().contains(&user_id) {
                    return;
                }
                let req = get_presence::v3::Request::new(user_id.clone());
                match cp.send(req).await {
                    Ok(resp) => {
                        let state: u8 = match resp.presence {
                            RumaPresence::Online => 1,
                            RumaPresence::Unavailable => 2,
                            _ => 3,
                        };
                        tracing::debug!(
                            "presence: {uid} state={state} last_active_ago={:?}",
                            resp.last_active_ago
                        );
                        // `last_active_ago` is "time since the server last saw
                        // activity", so the absolute wall-clock instant is
                        // (now − ago). Zero when the server reported none (a
                        // never-seen user, or presence disabled): the UI hides
                        // the "last seen" line in that case.
                        let last_active_ts = resp.last_active_ago.map_or(0, |ago| {
                            super::rtc::sticky::now_ms().saturating_sub(ago.as_millis() as u64)
                        });
                        let presence = crate::ffi::PresenceFfi {
                            user_id: uid.clone(),
                            state,
                            last_active_ts,
                            currently_active: resp.currently_active.unwrap_or(false),
                            status_msg: resp.status_msg.unwrap_or_default(),
                        };
                        {
                            let g = h_ref.lock();
                            g.on_presence_changed(&presence);
                        }
                    }
                    Err(e) => {
                        if is_presence_forbidden(e.client_api_error_kind()) {
                            {
                                let mut set = forbidden_clone.lock();
                                if set.insert(user_id) {
                                    tracing::info!(
                                        "presence: stopping polls for {uid} \
                                         (homeserver forbids)"
                                    );
                                    // Persist so the user is skipped after restart too.
                                    let db = db_clone.lock();
                                    if let Some(conn) = db.as_ref() {
                                        backfill::upsert_presence_forbidden_conn(conn, &uid);
                                    }
                                }
                            }
                        }
                        // Other transient errors (404, 5xx, network) are
                        // retried on the next tick. Logged at debug so a
                        // homeserver that refuses presence (or a network
                        // hiccup) is visible when diagnosing "no presence
                        // shown" instead of failing completely silently.
                        tracing::debug!("presence: poll of {uid} failed: {e}");
                    }
                }
            }
        })
        .await;
}

// ---------------------------------------------------------------------------
// start_sync watcher / handler helpers (extracted, behavior-preserving)
//
// Each of these is the body of a task spawned by `start_sync`, lifted to
// module scope so the registration routine reads as a sequence of named
// spawns. They take exactly the state the inline body captured.
// ---------------------------------------------------------------------------

/// Refresh the cached DM-counterpart set from the room cache values. The
/// presence polling task reads this snapshot directly so it never has to
/// walk joined_rooms itself.
fn refresh_dm_counterparts(
    cache_w: &parking_lot::RwLock<std::collections::HashSet<String>>,
    cache: &std::collections::HashMap<OwnedRoomId, crate::ffi::RoomInfo>,
) {
    let new_set: std::collections::HashSet<String> = cache
        .values()
        .map(|r| r.dm_counterpart_user_id.clone())
        .filter(|s| !s.is_empty())
        .collect();
    *cache_w.write() = new_set;
}

/// Snapshot helper: clone the cache values into a Vec, apply backfill
/// previews, sort, and push to the UI thread.
fn emit_snapshot(
    cache: &std::collections::HashMap<OwnedRoomId, crate::ffi::RoomInfo>,
    previews: &Mutex<std::collections::HashMap<String, crate::client::backfill::BackfillPreview>>,
    h: &Arc<Mutex<SendHandler>>,
) {
    let mut snapshot: Vec<crate::ffi::RoomInfo> = cache.values().cloned().collect();
    apply_backfill_previews(&mut snapshot, previews);
    super::sort_room_infos(&mut snapshot);
    {
        let guard = h.lock();
        guard.on_rooms_updated(&snapshot);
    }
}

/// Session-refresh watcher: persist refreshed tokens (OAuth or native) and
/// surface an auth error (stopping SyncService) when the token is no longer
/// valid.
async fn watch_session_changes(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    stop_tx_auth: watch::Sender<bool>,
) {
    let mut changes = client.subscribe_to_session_changes();
    loop {
        match changes.recv().await {
            // Lagged means some changes were dropped, not that the stream is
            // over. Persist the current session as for a refresh: the newest
            // tokens are what must survive. Ending the watcher here would stop
            // all later token persistence and the unknown-token check.
            Ok(SessionChange::TokensRefreshed)
            | Err(tokio::sync::broadcast::error::RecvError::Lagged(_)) => {
                let Some(envelope) = SessionEnvelope::snapshot(&client) else {
                    continue;
                };
                let Ok(json) = serde_json::to_string(&envelope) else {
                    continue;
                };
                {
                    let guard = h.lock();
                    guard.on_session_refreshed(&json);
                }
            }
            Ok(SessionChange::UnknownToken(data)) => {
                // Stop SyncService before it can reach State::Error and
                // wipe the SQLite data directory while a fresh login is
                // already in progress.
                let _ = stop_tx_auth.send(true);
                {
                    let guard = h.lock();
                    guard.on_error(
                        "sync_auth_error",
                        "Session token is no longer valid; please log in again.",
                        data.soft_logout,
                    );
                }
                break;
            }
            Err(tokio::sync::broadcast::error::RecvError::Closed) => break,
        }
    }
}

/// The trimmed body of the content a forward (MSC4553) carries; `None` for any
/// other message.
fn forwarded_notification_body(raw_event_json: &str) -> Option<String> {
    use crate::msc::msc4553;
    if !msc4553::might_be_forward(raw_event_json) {
        return None;
    }
    let event: serde_json::Value = serde_json::from_str(raw_event_json).ok()?;
    msc4553::display_body(&event["content"], "m.room.message").map(|b| b.trim().to_owned())
}

/// Notification-handler body for `m.room.message` events. Lifted out of the
/// `add_event_handler` closure; the closure clones the captured state per
/// invocation and forwards it here along with the event/room.
async fn handle_message_notification(
    ev: matrix_sdk::ruma::events::OriginalSyncMessageLikeEvent<RoomMessageEventContent>,
    raw_event_json: String,
    room: Room,
    client: Client,
    h: Arc<Mutex<SendHandler>>,
    session_start_ms: u64,
) {
    use matrix_sdk::ruma::events::room::message::{MessageType, Relation};
    if let Some(Relation::Replacement(edit)) = &ev.content.relates_to {
        super::pinned_cache::invalidate(edit.event_id.as_str());
    }
    // An edit replaces a message that already notified. Its "* new text"
    // fallback body must not notify a second time.
    if matches!(ev.content.relates_to, Some(Relation::Replacement(_))) {
        return;
    }
    let Some(body) = media::message_notification_body(&ev.content.msgtype) else {
        return;
    };
    // A forward (MSC4553) notifies with the content it carries, not the
    // "Forwarded from ..." fallback of its top-level body.
    let body = forwarded_notification_body(&raw_event_json).unwrap_or(body);
    if body.is_empty() {
        return;
    }
    // Image messages carry a preview picture; other msgtypes get none.
    let preview_source = match &ev.content.msgtype {
        MessageType::Image(i) => {
            media::notification_preview(i.source.clone(), i.info.as_ref().and_then(|n| n.size))
        }
        _ => None,
    };
    media::emit_notification(
        &client,
        room,
        &ev.sender,
        &body,
        ev.event_id.as_str(),
        ev.origin_server_ts.get().into(),
        session_start_ms,
        preview_source,
        &raw_event_json,
        &h,
    )
    .await;
}

/// Run `fut` beside sync rather than inside it, dropping finished entries.
fn spawn_notification(
    tasks: &parking_lot::Mutex<tokio::task::JoinSet<()>>,
    fut: impl std::future::Future<Output = ()> + Send + 'static,
) {
    let mut tasks = tasks.lock();
    while tasks.try_join_next().is_some() {}
    tasks.spawn(fut);
}

/// Notification-handler body for poll start events.
async fn handle_poll_notification(
    question: String,
    (sender, event_id, ts): (
        matrix_sdk::ruma::OwnedUserId,
        matrix_sdk::ruma::OwnedEventId,
        matrix_sdk::ruma::MilliSecondsSinceUnixEpoch,
    ),
    raw_event_json: String,
    room: Room,
    client: Client,
    h: Arc<Mutex<SendHandler>>,
    session_start_ms: u64,
) {
    let body = question.trim();
    if body.is_empty() {
        return;
    }
    media::emit_notification(
        &client,
        room,
        &sender,
        body,
        event_id.as_str(),
        ts.get().into(),
        session_start_ms,
        None,
        &raw_event_json,
        &h,
    )
    .await;
}

/// Notification-handler body for `m.sticker` events.
async fn handle_sticker_notification(
    ev: matrix_sdk::ruma::events::OriginalSyncMessageLikeEvent<
        matrix_sdk::ruma::events::sticker::StickerEventContent,
    >,
    raw_event_json: String,
    room: Room,
    client: Client,
    h: Arc<Mutex<SendHandler>>,
    session_start_ms: u64,
) {
    use matrix_sdk::ruma::events::room::MediaSource;
    use matrix_sdk::ruma::events::sticker::StickerMediaSource;
    let body = ev.content.body.trim().to_owned();
    if body.is_empty() {
        return;
    }
    let preview_source = match &ev.content.source {
        StickerMediaSource::Plain(uri) => Some(MediaSource::Plain(uri.clone())),
        StickerMediaSource::Encrypted(f) => Some(MediaSource::Encrypted(f.clone())),
        _ => None,
    };
    let preview_source =
        preview_source.and_then(|src| media::notification_preview(src, ev.content.info.size));
    media::emit_notification(
        &client,
        room,
        &ev.sender,
        &body,
        ev.event_id.as_str(),
        ev.origin_server_ts.get().into(),
        session_start_ms,
        preview_source,
        &raw_event_json,
        &h,
    )
    .await;
}

/// Typing-notification handler body. Filters out self and resolves cached
/// member display names for the typing strip.
async fn handle_typing_notification(
    ev: matrix_sdk::ruma::events::typing::SyncTypingEvent,
    room: Room,
    h: Arc<Mutex<SendHandler>>,
    me: Option<matrix_sdk::ruma::OwnedUserId>,
) {
    let rid = room.room_id().to_string();
    let mut uids: Vec<String> = Vec::new();
    for u in ev.content.user_ids.iter() {
        if me.as_deref() == Some(u.as_ref()) {
            continue;
        }
        // Prefer the cached room-member display name so the typing strip
        // shows a readable name rather than an opaque localpart (e.g.
        // "@78fa3bcde:hs"). Falls back to the localpart when no member
        // profile is cached (no extra network round-trip).
        let name = super::member_display_name_local(&room, u).await;
        uids.push(name);
    }
    {
        let g = h.lock();
        g.on_typing_changed(&rid, &uids);
    }
}

/// Presence polling loop: every `PRESENCE_POLL_INTERVAL`, when enabled, run
/// one DM presence pass.
#[allow(clippy::too_many_arguments)]
async fn watch_presence(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    mut stop_rx_presence: watch::Receiver<bool>,
    presence_enabled: Arc<std::sync::atomic::AtomicBool>,
    dm_counterparts: Arc<parking_lot::RwLock<std::collections::HashSet<String>>>,
    last_poll: Arc<parking_lot::Mutex<Option<std::time::Instant>>>,
    forbidden_presence: Arc<Mutex<std::collections::HashSet<matrix_sdk::ruma::OwnedUserId>>>,
    app_cache_db: Arc<parking_lot::Mutex<Option<rusqlite::Connection>>>,
) {
    // Sliding Sync never delivers presence EDUs (the Rust SDK does not even
    // request the presence extension), so this poll is the only receive path.
    // The cache population (in the room-list rebuild path) means the very
    // first tick reads no users until build_room_infos has finished its
    // initial sweep — that's fine, presence is not load-bearing for the first
    // frame.
    let mut interval = tokio::time::interval(PRESENCE_POLL_INTERVAL);
    interval.set_missed_tick_behavior(tokio::time::MissedTickBehavior::Skip);
    loop {
        tokio::select! {
            _ = stop_rx_presence.changed() => break,
            _ = interval.tick() => {}
        }
        if !presence_enabled.load(std::sync::atomic::Ordering::Relaxed) {
            continue;
        }
        let _job =
            super::activity::begin("presence-poll", "Sync", super::activity::JobKind::Periodic);
        // Zero here answers "why is no presence shown" when the room list has
        // not yet published a DM counterpart.
        tracing::debug!(
            "presence: polling {} DM counterpart(s)",
            dm_counterparts.read().len()
        );
        poll_presence_once(
            &client,
            &h,
            &dm_counterparts,
            &last_poll,
            &forbidden_presence,
            &app_cache_db,
        )
        .await;
    }
}

/// How often the background loop polls every DM counterpart's presence.
const PRESENCE_POLL_INTERVAL: std::time::Duration = std::time::Duration::from_secs(60);
/// A `poll_presence_now` kick within this long of the last pass is skipped.
const PRESENCE_FRESH: std::time::Duration = std::time::Duration::from_secs(15);

/// Whether the last presence pass (if any) is recent enough that an
/// on-demand kick would only repeat it.
fn presence_poll_is_fresh(last: Option<std::time::Instant>, now: std::time::Instant) -> bool {
    last.is_some_and(|t| now.saturating_duration_since(t) < PRESENCE_FRESH)
}

#[cfg(test)]
mod presence_fresh_tests {
    use super::{presence_poll_is_fresh, PRESENCE_FRESH};
    use std::time::{Duration, Instant};

    #[test]
    fn kick_is_skipped_only_shortly_after_a_pass() {
        let now = Instant::now();
        assert!(!presence_poll_is_fresh(None, now));
        assert!(presence_poll_is_fresh(Some(now), now));
        assert!(presence_poll_is_fresh(
            Some(now),
            now + PRESENCE_FRESH - Duration::from_millis(1)
        ));
        assert!(!presence_poll_is_fresh(Some(now), now + PRESENCE_FRESH));
    }
}

/// Recovery-state watcher: on every `Recovery::state_stream()` transition,
/// re-emit a backup-progress snapshot (the UI re-queries needs_recovery()) and
/// fire `on_recovery_state_changed` with the new state.
async fn watch_recovery_state(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    state_code: Arc<std::sync::atomic::AtomicU8>,
    imported: Arc<std::sync::atomic::AtomicU64>,
    mut stop_rx: watch::Receiver<bool>,
) {
    use futures_util::StreamExt;
    let mut rec_stream = client.encryption().recovery().state_stream();
    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { break; }
            }
            Some(state) = rec_stream.next() => {
                // Re-emit a snapshot; the UI re-queries needs_recovery().
                {
                    let guard = h.lock();
                    guard.on_backup_progress(&BackupProgress {
                        state:         state_code.load(Ordering::Relaxed),
                        imported_keys: imported.load(Ordering::Relaxed),
                        total_keys:    0,
                    });
                    // Moves on its own after an emoji verification
                    // (Incomplete → Enabled once the other device's secrets
                    // arrive) or when recovery is set up / reset elsewhere;
                    // the encryption reminder must follow it.
                    guard.on_recovery_state_changed(
                        super::recovery::recovery_state_code(state),
                    );
                }
            }
            else => break,
        }
    }
}

/// Backup-state watcher: emit an initial snapshot, then an
/// `on_backup_progress` on every `Backups::state_stream()` transition.
async fn watch_backup_state(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    state_code: Arc<std::sync::atomic::AtomicU8>,
    imported: Arc<std::sync::atomic::AtomicU64>,
    mut stop_rx: watch::Receiver<bool>,
) {
    use futures_util::StreamExt;
    let mut state_stream = client.encryption().backups().state_stream();

    // Emit an initial snapshot so a UI that opens before the first state
    // change still has a starting value.
    {
        let s = backup_state_code(client.encryption().backups().state());
        state_code.store(s, Ordering::Relaxed);
        {
            let guard = h.lock();
            guard.on_backup_progress(&BackupProgress {
                state: s,
                imported_keys: imported.load(Ordering::Relaxed),
                total_keys: 0,
            });
        }
    }

    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { break; }
            }
            Some(Ok(state)) = state_stream.next() => {
                let s = backup_state_code(state);
                state_code.store(s, Ordering::Relaxed);
                {
                    let guard = h.lock();
                    guard.on_backup_progress(&BackupProgress {
                        state:         s,
                        imported_keys: imported.load(Ordering::Relaxed),
                        total_keys:    0,
                    });
                }
            }
            else => break,
        }
    }
}

/// Own-profile watcher (MSC4262): fire `on_own_profile_changed` whenever the
/// stored global profile for the logged-in user changes during sync. The
/// stream's first item is the stored baseline, not a change, so it is only
/// recorded. The stored profile only holds fields the server has delivered,
/// so name/avatar are forwarded with a presence flag: absent means "unknown",
/// not "unset".
async fn watch_own_profile(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    mut stop_rx: watch::Receiver<bool>,
) {
    use futures_util::StreamExt;
    let stream = match client.subscribe_to_own_profile() {
        Ok(s) => s,
        Err(e) => {
            tracing::warn!("own-profile watcher not started: {e}");
            return;
        }
    };
    let mut stream = std::pin::pin!(stream);

    // UserProfile has no PartialEq; it wraps a BTreeMap, so its JSON form is
    // a stable comparison key.
    let key =
        |p: &matrix_sdk::ruma::profile::UserProfile| serde_json::to_string(p).unwrap_or_default();
    let mut prev: Option<String> = None;

    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { break; }
            }
            Some(profile) = stream.next() => {
                let cur = key(&profile);
                let Some(prev_key) = prev.replace(cur.clone()) else {
                    tracing::info!(
                        "own-profile watcher: stored MSC4262 profile {}",
                        if cur == "{}" { "empty (nothing received yet)" } else { "present" },
                    );
                    continue;
                };
                if prev_key == cur {
                    continue;
                }
                tracing::info!("own-profile watcher: global profile changed via MSC4262");
                let name = profile.get("displayname");
                let avatar = profile.get("avatar_url");
                let guard = h.lock();
                guard.on_own_profile_changed(
                    name.is_some(),
                    name.and_then(|v| v.as_str()).unwrap_or(""),
                    avatar.is_some(),
                    avatar.and_then(|v| v.as_str()).unwrap_or(""),
                );
            }
            else => break,
        }
    }
}

/// Imported-room-keys watcher: poll until `room_keys_received_stream()` is
/// available, then forward each batch's key count into `imported` and re-emit
/// an `on_backup_progress` so the UI updates live.
async fn watch_imported_keys(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    state_code: Arc<std::sync::atomic::AtomicU8>,
    imported: Arc<std::sync::atomic::AtomicU64>,
    mut stop_rx: watch::Receiver<bool>,
) {
    use futures_util::StreamExt;

    let keys_stream = loop {
        if *stop_rx.borrow() {
            return;
        }
        if let Some(s) = client.encryption().room_keys_received_stream().await {
            break s;
        }
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { return; }
            }
            _ = tokio::time::sleep(std::time::Duration::from_millis(500)) => {}
        }
    };
    let mut keys_stream = Box::pin(keys_stream);

    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { break; }
            }
            Some(batch) = keys_stream.next() => {
                if let Ok(keys) = batch {
                    let n = imported.fetch_add(keys.len() as u64, Ordering::Relaxed)
                        + keys.len() as u64;
                    {
                        let guard = h.lock();
                        guard.on_backup_progress(&BackupProgress {
                            state:         state_code.load(Ordering::Relaxed),
                            imported_keys: n,
                            total_keys:    0,
                        });
                    }
                }
            }
            else => break,
        }
    }
}

/// Sliding sync only sends the member events of people in the recent
/// timeline, so a quiet DM can have no member event for its partner and
/// `dm_other_user` then finds nobody. Once the room list is running, fetch
/// the full member list of each DM (an `m.direct` room, or one with exactly
/// two real members) that matrix-sdk has not fully loaded yet, then rebuild
/// that room. matrix-sdk persists the "members loaded" flag, so each room is
/// fetched once, not on every start.
async fn fetch_dm_members_once(
    client: Client,
    svc: Arc<SyncService>,
    rebuild_tx: tokio::sync::mpsc::UnboundedSender<OwnedRoomId>,
    mut stop_rx: watch::Receiver<bool>,
) {
    use futures_util::StreamExt;
    use matrix_sdk_ui::room_list_service::State;

    let mut state_rx = svc.room_list_service().state();
    if !matches!(state_rx.get(), State::Running) {
        loop {
            tokio::select! {
                res = stop_rx.changed() => {
                    if res.is_err() || *stop_rx.borrow() { return; }
                }
                state = state_rx.next() => match state {
                    Some(State::Running) => break,
                    Some(_) => {}
                    None => return,
                },
            }
        }
    }

    let mut rooms = Vec::new();
    for room in client.joined_rooms() {
        if room.is_space() || room.are_members_synced() {
            continue;
        }
        let real = room
            .active_members_count()
            .saturating_sub(room.active_service_members_count().unwrap_or(0));
        if real == 2 || room.is_direct().await.unwrap_or(false) {
            rooms.push(room);
        }
    }
    if rooms.is_empty() {
        return;
    }
    tracing::debug!("loading the member list of {} DM(s)", rooms.len());
    let fetches = futures_util::stream::iter(rooms).for_each_concurrent(
        DM_MEMBER_FETCH_CONCURRENCY,
        |room| {
            let tx = rebuild_tx.clone();
            async move {
                let synced = tokio::time::timeout(
                    std::time::Duration::from_secs(DM_MEMBER_FETCH_TIMEOUT_S),
                    room.sync_members(),
                )
                .await;
                match synced {
                    Ok(Ok(())) => {
                        let _ = tx.send(room.room_id().to_owned());
                    }
                    Ok(Err(e)) => {
                        tracing::debug!("member list of {} failed: {e}", room.room_id());
                    }
                    Err(_) => {
                        tracing::debug!("member list of {} timed out", room.room_id());
                    }
                }
            }
        },
    );
    tokio::select! {
        _ = stop_rx.changed() => {}
        _ = fetches => {}
    }
}

/// How many DM member lists `fetch_dm_members_once` loads at a time.
const DM_MEMBER_FETCH_CONCURRENCY: usize = 4;
/// Give up on one DM's member list after this long; the next start retries.
const DM_MEMBER_FETCH_TIMEOUT_S: u64 = 15;

/// How long one reachability check may take before the server counts as
/// unreachable.
const PROBE_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(10);

/// Wait before the next reachability check after `failures` failed checks in
/// a row: 5 s, 10 s, 20 s, then every 30 s.
fn probe_retry_delay(failures: u32) -> std::time::Duration {
    let secs = 5u64.saturating_mul(1u64 << failures.saturating_sub(1).min(3));
    std::time::Duration::from_secs(secs.min(30))
}

/// One unauthenticated `GET /_matrix/client/versions`, no retries. The server
/// is reachable if it answers at all, except with a 5xx (a reverse proxy in
/// front of a homeserver that is down answers 502/503).
async fn probe_server_reachable(client: &matrix_sdk::Client) -> bool {
    use matrix_sdk::config::RequestConfig;
    let config = RequestConfig::new()
        .timeout(PROBE_TIMEOUT)
        .retry_limit(0)
        .skip_auth();
    match client.fetch_server_versions(Some(config)).await {
        Ok(_) => true,
        Err(e) => e
            .as_client_api_error()
            .is_some_and(|api| !api.status_code.is_server_error()),
    }
}

/// RoomListService state watcher: emit an initial snapshot, then surface each
/// sliding-sync phase transition via `on_room_list_state`.
async fn watch_room_list_state(
    h: Arc<Mutex<SendHandler>>,
    svc: Arc<SyncService>,
    mut stop_rx: watch::Receiver<bool>,
) {
    let rls = svc.room_list_service();
    let mut state_rx = rls.state();

    // Initial snapshot.
    {
        let s = room_list_state_code(&state_rx.next_now());
        {
            let guard = h.lock();
            guard.on_room_list_state(s);
        }
    }

    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { break; }
            }
            Some(state) = state_rx.next() => {
                let s = room_list_state_code(&state);
                {
                    let guard = h.lock();
                    guard.on_room_list_state(s);
                }
            }
            else => break,
        }
    }
}

/// User-identity watcher: tell the UI whose already-known cross-signing
/// identity changed (a signature we uploaded after verifying them came back,
/// or they reset it), so an open profile can re-read its trust row. `new`
/// identities are skipped: that's every tracked user on a first key download,
/// and `get_user_trust` already fetches an unknown identity itself.
async fn watch_user_identities(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    mut stop_rx: watch::Receiver<bool>,
) {
    use futures_util::StreamExt;
    let stream = match client.encryption().user_identities_stream().await {
        Ok(s) => s,
        Err(e) => {
            tracing::warn!("user identity watcher not started: {e}");
            return;
        }
    };
    let mut stream = std::pin::pin!(stream);
    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { break; }
            }
            Some(updates) = stream.next() => {
                let user_ids: Vec<String> =
                    updates.changed.keys().map(|u| u.to_string()).collect();
                if !user_ids.is_empty() {
                    let guard = h.lock();
                    guard.on_user_identities_changed(&user_ids);
                }
            }
            else => break,
        }
    }
}

/// Verification-state watcher: emit an initial snapshot, then notify the UI
/// whenever the cross-signing verified status of this account changes.
async fn watch_verification_state(
    h: Arc<Mutex<SendHandler>>,
    client: Client,
    mut stop_rx: watch::Receiver<bool>,
) {
    use matrix_sdk::encryption::VerificationState;
    let mut state_rx = client.encryption().verification_state();

    // Initial snapshot.
    {
        let s = matches!(state_rx.next_now(), VerificationState::Verified);
        {
            let guard = h.lock();
            guard.on_verification_state_changed(s);
        }
    }

    loop {
        tokio::select! {
            _ = stop_rx.changed() => {
                if *stop_rx.borrow() { break; }
            }
            Some(state) = state_rx.next() => {
                let verified = matches!(state, VerificationState::Verified);
                {
                    let guard = h.lock();
                    guard.on_verification_state_changed(verified);
                }
            }
            else => break,
        }
    }
}

/// Seconds since the Unix epoch, for request-age checks.
fn now_secs() -> u64 {
    std::time::SystemTime::now()
        .duration_since(std::time::UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

/// Wait for matrix-sdk to register an incoming verification request, then
/// record the flow, tell the UI, and watch it. Shared by the to-device (own
/// devices) and in-room (other users) request handlers.
async fn adopt_incoming_verification_request(
    client: Client,
    h: Arc<Mutex<SendHandler>>,
    flow_users: Arc<Mutex<HashMap<String, String>>>,
    sas_cache: verification::SasCache,
    tasks: Arc<Mutex<Vec<tokio::task::AbortHandle>>>,
    sender: matrix_sdk::ruma::OwnedUserId,
    flow_id: String,
    device_id: String,
) {
    let user_id = sender.as_str().to_owned();
    // The OlmMachine processes the event and adds the request to its
    // internal map asynchronously. A single fixed sleep silently drops the
    // request on slow hardware / under sync load, so poll with a bounded
    // backoff (≈ 50+100+200+400+800+1600 ≈ 3.15s total) instead.
    let mut req = None;
    let mut delay_ms = 50u64;
    for _ in 0..6 {
        tokio::time::sleep(std::time::Duration::from_millis(delay_ms)).await;
        req = client
            .encryption()
            .get_verification_request(&sender, &flow_id)
            .await;
        if req.is_some() {
            break;
        }
        delay_ms *= 2;
    }
    let Some(req) = req else {
        tracing::warn!(
            "verification request {flow_id} from {user_id} not visible after retries; dropped",
        );
        return;
    };
    {
        let mut users = lock_or_recover(&flow_users);
        if let Err(refusal) = verification::register_incoming_flow(&mut users, &flow_id, &user_id) {
            tracing::warn!("ignoring verification request {flow_id} from {user_id}: {refusal:?}");
            return;
        }
    }
    {
        let guard = h.lock();
        guard.on_verification_request(&flow_id, &user_id, &device_id, true);
    }
    // Spawn a watcher so we can surface request-level transitions (Done /
    // Cancelled) that occur before start_sas is called.
    let tasks_for_register = Arc::clone(&tasks);
    let handle = tokio::spawn(verification::watch_verification_request(
        req, flow_id, h, flow_users, sas_cache, tasks,
    ));
    lock_or_recover(&tasks_for_register).push(handle.abort_handle());
}
