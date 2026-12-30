//! Room timeline subscriptions and pagination, including focused-timeline
//! mode (MSC3030 jump-to-date) and the diff-streaming task that pumps
//! matrix-sdk-ui timeline updates onto the UI thread.
//!
//! Split out of `client/mod.rs` in the modularization refactor; behavior unchanged.

use crate::ffi::OpResult;
#[cfg(not(test))]
use crate::ffi::PaginateResult;
#[cfg(not(test))]
use matrix_sdk::ruma::events::{room::member::RoomMemberEventContent, SyncStateEvent};

#[cfg(not(test))]
use super::{err, ok, ClientFfi, SendHandler, TimelineHandle};

#[cfg(test)]
use super::{err, ClientFfi};

#[cfg(not(test))]
use super::timeline_convert::{timeline_item_to_ffi_opts, RowVisibility, VisibilityFlags};

#[cfg(not(test))]
use crate::ffi::TimelineEvent;

#[cfg(not(test))]
use futures_util::StreamExt;
#[cfg(not(test))]
use matrix_sdk::{ruma::OwnedRoomId, ruma::UInt, ruma::UserId, Client, Room};
#[cfg(not(test))]
use matrix_sdk_ui::{
    eyeball_im::VectorDiff,
    timeline::{RoomExt, TimelineEventFocusThreadMode, TimelineFocus, TimelineItem},
};
#[cfg(not(test))]
use parking_lot::Mutex;
#[cfg(not(test))]
use std::sync::atomic::{AtomicBool, Ordering};
#[cfg(not(test))]
use std::sync::Arc;

// ---------------------------------------------------------------------------
// TimelineChannel, EmitOp, and emit helpers
// ---------------------------------------------------------------------------

#[cfg(not(test))]
#[derive(Clone)]
pub(crate) enum TimelineChannel {
    Room,
    Thread(String), // thread root event id
}

/// Internal (non-FFI) op collected while processing a VectorDiff batch.
/// Emission is deferred to `emit_timeline_batch` so the whole poll's worth
/// of diffs can be coalesced into a single FFI call.
#[cfg(not(test))]
pub(super) enum EmitOp {
    Reset(Vec<TimelineEvent>),
    /// Events in PushFront arrival order (newest-first).  `emit_timeline_batch`
    /// reverses them to oldest-first before calling `on_messages_prepended`.
    Prepended(Vec<TimelineEvent>),
    /// Events in chronological order (oldest-first).
    Appended(Vec<TimelineEvent>),
    /// Mid-list single insert at visible-index `idx` (rare).
    Inserted(u64, TimelineEvent),
    Updated(u64, TimelineEvent),
    Removed(u64),
}

/// Re-apply the thread-list layer (see `thread::ThreadChipOverrides`) to every
/// room-timeline row in `ops` before it crosses the FFI, so a root row that
/// matrix-sdk-ui re-emits with an unloaded latest reply keeps its preview.
/// Thread channels never show the chip.
#[cfg(not(test))]
fn apply_chip_overrides_to_ops(
    ops: &mut [EmitOp],
    ch: &TimelineChannel,
    room_id: &str,
    overrides: &super::thread::ThreadChipOverrides,
) {
    if !matches!(ch, TimelineChannel::Room) {
        return;
    }
    let events = ops
        .iter_mut()
        .flat_map(|op| -> Box<dyn Iterator<Item = &mut TimelineEvent>> {
            match op {
                EmitOp::Reset(evs) | EmitOp::Prepended(evs) | EmitOp::Appended(evs) => {
                    Box::new(evs.iter_mut())
                }
                EmitOp::Inserted(_, ev) | EmitOp::Updated(_, ev) => Box::new(std::iter::once(ev)),
                EmitOp::Removed(_) => Box::new(std::iter::empty()),
            }
        });
    super::thread::apply_thread_chip_overrides(events, room_id, overrides);
}

/// Emit a batch of ops collected from one `stream.next()` poll.
/// Consecutive same-kind ops are coalesced into a single FFI call.
#[cfg(not(test))]
pub(super) fn emit_timeline_batch(
    ops: Vec<EmitOp>,
    handler: &Arc<Mutex<SendHandler>>,
    ch: &TimelineChannel,
    room_id: &str,
) {
    if ops.is_empty() {
        return;
    }

    // Iterate, accumulating runs of the same kind.
    // We process ops one at a time through a small state machine that
    // tracks the pending accumulated batch for the current kind.

    enum Pending {
        None,
        Prepended(Vec<TimelineEvent>),
        Appended(Vec<TimelineEvent>),
        Updated(Vec<u64>, Vec<TimelineEvent>),
    }

    let mut pending = Pending::None;

    let flush = |p: Pending,
                 handler: &Arc<Mutex<SendHandler>>,
                 ch: &TimelineChannel,
                 room_id: &str| {
        match p {
            Pending::None => {}
            Pending::Prepended(mut evs) => {
                evs.reverse(); // arrival order = newest-first; emit oldest-first
                let g = handler.lock();
                match ch {
                    TimelineChannel::Room => g.on_messages_prepended(room_id, &evs),
                    TimelineChannel::Thread(root) => {
                        g.on_thread_messages_prepended(room_id, root, &evs)
                    }
                }
            }
            Pending::Appended(evs) => {
                let g = handler.lock();
                match ch {
                    TimelineChannel::Room => g.on_messages_appended(room_id, &evs),
                    TimelineChannel::Thread(root) => {
                        g.on_thread_messages_appended(room_id, root, &evs)
                    }
                }
            }
            Pending::Updated(indices, evs) => {
                if indices.len() == 1 {
                    let g = handler.lock();
                    match ch {
                        TimelineChannel::Room => g.on_message_updated(room_id, indices[0], &evs[0]),
                        TimelineChannel::Thread(root) => {
                            g.on_thread_updated(room_id, root, indices[0], &evs[0])
                        }
                    }
                } else {
                    let g = handler.lock();
                    match ch {
                        TimelineChannel::Room => {
                            g.on_messages_updated_batch(room_id, &indices, &evs)
                        }
                        // Thread batch-update not yet in the bridge; fall back to singles.
                        TimelineChannel::Thread(root) => {
                            for (idx, ev) in indices.iter().zip(evs.iter()) {
                                g.on_thread_updated(room_id, root, *idx, ev);
                            }
                        }
                    }
                }
            }
        }
    };

    for op in ops {
        match op {
            EmitOp::Reset(snap) => {
                // Flush any accumulated batch before the reset.
                let prev = std::mem::replace(&mut pending, Pending::None);
                flush(prev, handler, ch, room_id);
                let g = handler.lock();
                match ch {
                    TimelineChannel::Room => g.on_timeline_reset(room_id, &snap),
                    TimelineChannel::Thread(root) => g.on_thread_reset(room_id, root, &snap),
                }
            }
            EmitOp::Prepended(evs) => match &mut pending {
                Pending::Prepended(acc) => acc.extend(evs),
                _ => {
                    let prev = std::mem::replace(&mut pending, Pending::Prepended(evs));
                    flush(prev, handler, ch, room_id);
                }
            },
            EmitOp::Appended(evs) => match &mut pending {
                Pending::Appended(acc) => acc.extend(evs),
                _ => {
                    let prev = std::mem::replace(&mut pending, Pending::Appended(evs));
                    flush(prev, handler, ch, room_id);
                }
            },
            EmitOp::Inserted(idx, ev) => {
                let prev = std::mem::replace(&mut pending, Pending::None);
                flush(prev, handler, ch, room_id);
                let g = handler.lock();
                match ch {
                    TimelineChannel::Room => g.on_message_inserted(room_id, idx, &ev),
                    TimelineChannel::Thread(root) => g.on_thread_inserted(room_id, root, idx, &ev),
                }
            }
            EmitOp::Updated(idx, ev) => match &mut pending {
                Pending::Updated(idxs, evs) => {
                    idxs.push(idx);
                    evs.push(ev);
                }
                _ => {
                    let prev =
                        std::mem::replace(&mut pending, Pending::Updated(vec![idx], vec![ev]));
                    flush(prev, handler, ch, room_id);
                }
            },
            EmitOp::Removed(idx) => {
                let prev = std::mem::replace(&mut pending, Pending::None);
                flush(prev, handler, ch, room_id);
                let g = handler.lock();
                match ch {
                    TimelineChannel::Room => g.on_message_removed(room_id, idx),
                    TimelineChannel::Thread(root) => g.on_thread_removed(room_id, root, idx),
                }
            }
        }
    }

    // Flush final accumulated batch.
    flush(pending, handler, ch, room_id);
}

// Legacy single-event emit helpers — kept for the `refresh_receipts` path
// which may still emit individual updates, and for any callers outside the
// main diff loop.
#[cfg(not(test))]
pub(super) fn emit_reset(
    g: &SendHandler,
    ch: &TimelineChannel,
    id: &str,
    snap: &Vec<TimelineEvent>,
) {
    match ch {
        TimelineChannel::Room => g.on_timeline_reset(id, snap),
        TimelineChannel::Thread(root) => g.on_thread_reset(id, root, snap),
    }
}
#[cfg(not(test))]
pub(super) fn emit_updated(
    g: &SendHandler,
    ch: &TimelineChannel,
    id: &str,
    idx: u64,
    ev: &TimelineEvent,
) {
    match ch {
        TimelineChannel::Room => g.on_message_updated(id, idx, ev),
        TimelineChannel::Thread(root) => g.on_thread_updated(id, root, idx, ev),
    }
}

// Count visible (event) items strictly before `raw_index` in the
// visibility mirror — this is the visible index that maps to the C++
// row vector for an op at matrix-sdk-ui slot `raw_index`.
pub(crate) fn visible_index_of(visible: &[bool], raw_index: usize) -> u64 {
    // Clamp instead of slicing directly: a buggy / version-mismatched SDK
    // delivering an out-of-range index must not panic on a tokio task thread
    // (which would silently break timeline tracking for the room).
    let end = raw_index.min(visible.len());
    visible[..end].iter().filter(|b| **b).count() as u64
}

pub(crate) fn visible_len(visible: &[bool]) -> u64 {
    visible.iter().filter(|b| **b).count() as u64
}

/// Events held in the persisted chunks between the newest chunk and the first
/// gap (walking towards older history). Chunks are indexed by identifier, the
/// walk starts at the one with no `next` and follows `previous`; a gap chunk
/// (`num_items == 0`) ends it, as does the oldest chunk. The input order is
/// arbitrary, and the walk is bounded by `chunks.len()` so a corrupt cyclic
/// store cannot spin.
pub(crate) fn events_before_first_gap(chunks: &[matrix_sdk::linked_chunk::ChunkMetadata]) -> usize {
    let by_id: std::collections::HashMap<_, _> = chunks.iter().map(|c| (c.identifier, c)).collect();
    let Some(mut cur) = chunks.iter().find(|c| c.next.is_none()) else {
        return 0;
    };
    let mut total = 0usize;
    for _ in 0..chunks.len() {
        if cur.num_items == 0 {
            break;
        }
        total += cur.num_items;
        match cur.previous.and_then(|p| by_id.get(&p)) {
            Some(prev) => cur = prev,
            None => break,
        }
    }
    total
}

/// How many cached events sit before the room's first gap, read straight from
/// the persisted event-cache store (no network). `None` on any store error:
/// callers treat that as "don't pre-warm".
#[cfg(not(test))]
async fn cached_events_before_gap(client: &Client, room_id: &str) -> Option<usize> {
    use matrix_sdk::linked_chunk::LinkedChunkId;
    use matrix_sdk_base::event_cache::store::EventCacheStoreLockState;

    let rid: OwnedRoomId = room_id.parse().ok()?;
    let chunks = match client.event_cache_store().lock().await {
        Ok(EventCacheStoreLockState::Clean(guard)) | Ok(EventCacheStoreLockState::Dirty(guard)) => {
            guard
                .load_all_chunks_metadata(LinkedChunkId::Room(&rid))
                .await
                .ok()?
        }
        Err(_) => return None,
    };
    Some(events_before_first_gap(&chunks))
}

/// Events the pre-warm tries to have loaded before the first reset.
#[cfg(not(test))]
const PREWARM_TARGET: usize = 30;

// `hide_threaded_events: true` prevents most thread replies from entering the
// room timeline stream, but edge cases in matrix-sdk (initial snapshots, state
// transitions) can still let some through. This filter is the safety net that
// keeps the `visible` index mirror in sync with what C++ actually renders, so
// VectorDiff::Set confirmations land on the right slot and local echoes
// transition from "sending" to "sent" correctly.
#[cfg(not(test))]
pub(super) fn filter_for_channel(
    ev: Option<TimelineEvent>,
    ch: &TimelineChannel,
) -> Option<TimelineEvent> {
    match ch {
        TimelineChannel::Room => ev.filter(|e| e.thread_root_id.is_empty()),
        TimelineChannel::Thread(_) => ev,
    }
}

/// True when an event of this type may be added to the timeline as an
/// "unhandled event" row on top of `default_event_filter`. Reactions and
/// redactions stay with the default logic, and so do the events matrix-sdk-ui
/// folds into another item (poll responses/ends, beacon updates, call
/// declines): they must never become rows of their own.
pub(crate) fn extra_unhandled_type_ok(event_type: &str) -> bool {
    !matches!(
        event_type,
        "m.reaction"
            | "m.room.redaction"
            | "m.poll.response"
            | "m.poll.end"
            | "org.matrix.msc3381.poll.response"
            | "org.matrix.msc3381.poll.end"
            | "m.beacon"
            | "org.matrix.msc3672.beacon"
            | "m.rtc.decline"
            | "org.matrix.msc4310.rtc.decline"
    )
}

/// Event filter for the timeline builders: matrix-sdk-ui's default, widened to
/// every other event (except aggregations) while `show_unhandled` is on.
#[cfg(not(test))]
pub(super) fn unhandled_event_filter(
    show_unhandled: Arc<AtomicBool>,
) -> impl Fn(
    &matrix_sdk::ruma::events::AnySyncTimelineEvent,
    &matrix_sdk::ruma::room_version_rules::RoomVersionRules,
) -> bool
       + Send
       + Sync
       + 'static {
    use matrix_sdk::ruma::events::{
        room::message::Relation, AnyMessageLikeEventContent, AnySyncTimelineEvent,
    };
    move |ev, rules| {
        if matrix_sdk_ui::timeline::default_event_filter(ev, rules) {
            return true;
        }
        if !show_unhandled.load(Ordering::Relaxed) {
            return false;
        }
        // Edits are folded into their target, never rows of their own.
        if let AnySyncTimelineEvent::MessageLike(msg) = ev {
            if let Some(AnyMessageLikeEventContent::RoomMessage(c)) = msg.original_content() {
                if matches!(c.relates_to, Some(Relation::Replacement(_))) {
                    return false;
                }
            }
        }
        extra_unhandled_type_ok(&ev.event_type().to_string())
    }
}

// Runtime-toggleable visibility gate for membership-change rows, applied at
// the same call sites as filter_for_channel so it participates in the
// visible/visible_ids index bookkeeping for free (see visible_index_of).
// `vis` is the membership/redacted/unhandled snapshot (VisibilityFlags::snapshot)
// a timeline task took when it started, so every diff of one task is filtered
// by the same values its `visible` shadow was built under. A toggle takes
// effect when `subscribe_room` restarts the task. Also gates redacted
// ("deleted message") tombstones.
#[cfg(not(test))]
fn filter_visibility(
    ev: Option<TimelineEvent>,
    vis: RowVisibility,
    me: Option<&UserId>,
) -> Option<TimelineEvent> {
    ev.filter(|e| {
        super::timeline_convert::membership_event_visible(
            &e.msg_type,
            &e.membership_action,
            &e.membership_target_user_id,
            vis.membership,
            me.map(|u| u.as_str()),
        ) && super::timeline_convert::redacted_event_visible(&e.msg_type, vis.redacted)
            && super::state_events::state_event_visible(
                &e.msg_type,
                super::state_events::visibility_key(&e.msg_type, &e.body, &e.state_type),
                vis.state_events,
                vis.unhandled,
            )
    })
}

// Cheap, synchronous Image/Video check on a raw matrix-sdk-ui timeline item —
// no async conversion (timeline_item_to_ffi does sender-profile/read-receipt/
// search-index work per event, which is why the diff-streaming task that
// calls it can lag far behind how fast paginate_backwards() itself resolves).
// Used by paginate_media_view_back_async to report an authoritative media
// count synchronously with pagination completion, decoupled from that
// separate, much slower streaming task.
// The count is of media items: a gallery (MSC4274) event holds several.
#[cfg(not(test))]
fn timeline_item_media_count(item: &Arc<TimelineItem>) -> u64 {
    use matrix_sdk::ruma::events::room::message::{GalleryItemType, MessageType};
    use matrix_sdk_ui::timeline::{MsgLikeKind, TimelineItemContent};

    let Some(ev) = item.as_event() else {
        return 0;
    };
    let TimelineItemContent::MsgLike(msg_like) = ev.content() else {
        return 0;
    };
    let MsgLikeKind::Message(message) = &msg_like.kind else {
        return 0;
    };
    match message.msgtype() {
        MessageType::Image(_) | MessageType::Video(_) => 1,
        MessageType::Gallery(g) => g
            .itemtypes
            .iter()
            .filter(|i| matches!(i, GalleryItemType::Image(_) | GalleryItemType::Video(_)))
            .count() as u64,
        _ => 0,
    }
}

/// Process one VectorDiff, mutating `visible`/`visible_ids` in place and
/// pushing the resulting emit operation(s) onto `ops`.  Does **not** cross
/// the FFI boundary — emission is deferred to `emit_timeline_batch` so the
/// caller can coalesce an entire `stream.next()` poll into one FFI call.
#[cfg(not(test))]
pub(super) async fn collect_timeline_ops(
    diff: VectorDiff<Arc<TimelineItem>>,
    visible: &mut Vec<bool>,
    // Event id per slot, parallel to `visible`. Empty string for slots whose
    // converted event has no event id (e.g. virtual day-dividers / read
    // markers, local echoes whose id hasn't been assigned yet) or for slots
    // that are not visible. Used by `refresh_receipts` to verify shadow
    // alignment with matrix-sdk-ui's current `items()` before re-emitting.
    visible_ids: &mut Vec<String>,
    room_id: &str,
    room: &Room,
    me: Option<&UserId>,
    vis: RowVisibility,
    channel: &TimelineChannel,
    cancelled: &AtomicBool,
    search_index: &Option<super::search::SearchIndexCtx>,
    room_media: &Option<super::room_media_store::MediaCtx>,
    ops: &mut Vec<EmitOp>,
) {
    if cancelled.load(Ordering::Acquire) {
        return;
    }
    let show_unhandled = vis.unhandled;
    match diff {
        VectorDiff::Append { values } => {
            // Collect all visible items from the Append batch into one
            // Appended op so the whole group crosses the FFI in a single call.
            let mut batch: Vec<TimelineEvent> = Vec::new();
            for item in values {
                let ev = filter_visibility(
                    filter_for_channel(
                        timeline_item_to_ffi_opts(&item, room_id, room, me, show_unhandled).await,
                        channel,
                    ),
                    vis,
                    me,
                );
                if let Some(ev) = ev {
                    visible.push(true);
                    visible_ids.push(ev.event_id.clone());
                    if let Some(ix) = search_index {
                        ix.index_event(&ev);
                    }
                    if let Some(rm) = room_media {
                        rm.note_event(&ev);
                    }
                    batch.push(ev);
                } else {
                    visible.push(false);
                    visible_ids.push(String::new());
                }
            }
            if !batch.is_empty() {
                ops.push(EmitOp::Appended(batch));
            }
        }
        VectorDiff::PushBack { value } => {
            let ev = filter_visibility(
                filter_for_channel(
                    timeline_item_to_ffi_opts(&value, room_id, room, me, show_unhandled).await,
                    channel,
                ),
                vis,
                me,
            );
            if let Some(ev) = ev {
                visible.push(true);
                visible_ids.push(ev.event_id.clone());
                if let Some(ix) = search_index {
                    ix.index_event(&ev);
                }
                if let Some(rm) = room_media {
                    rm.note_event(&ev);
                }
                ops.push(EmitOp::Appended(vec![ev]));
            } else {
                visible.push(false);
                visible_ids.push(String::new());
            }
        }
        VectorDiff::PushFront { value } => {
            let ev = filter_visibility(
                filter_for_channel(
                    timeline_item_to_ffi_opts(&value, room_id, room, me, show_unhandled).await,
                    channel,
                ),
                vis,
                me,
            );
            if let Some(ev) = ev {
                visible.insert(0, true);
                visible_ids.insert(0, ev.event_id.clone());
                if let Some(ix) = search_index {
                    ix.index_event(&ev);
                }
                if let Some(rm) = room_media {
                    rm.note_event(&ev);
                }
                // Arrival order = newest-first; emit_timeline_batch reverses
                // before calling on_messages_prepended.
                ops.push(EmitOp::Prepended(vec![ev]));
            } else {
                visible.insert(0, false);
                visible_ids.insert(0, String::new());
            }
        }
        VectorDiff::Insert { index, value } => {
            // Vec::insert panics if index > len. matrix-sdk-ui should never
            // emit that, but a bad index on a task thread must not crash
            // timeline tracking — clamp to an append.
            let index = index.min(visible.len());
            let ev = filter_visibility(
                filter_for_channel(
                    timeline_item_to_ffi_opts(&value, room_id, room, me, show_unhandled).await,
                    channel,
                ),
                vis,
                me,
            );
            if let Some(ev) = ev {
                let v_idx = visible_index_of(visible, index);
                visible.insert(index, true);
                visible_ids.insert(index, ev.event_id.clone());
                if let Some(ix) = search_index {
                    ix.index_event(&ev);
                }
                if let Some(rm) = room_media {
                    rm.note_event(&ev);
                }
                if index == 0 {
                    // Treat explicit Insert-at-0 as a prepend, same as PushFront.
                    ops.push(EmitOp::Prepended(vec![ev]));
                } else {
                    ops.push(EmitOp::Inserted(v_idx, ev));
                }
            } else {
                visible.insert(index, false);
                visible_ids.insert(index, String::new());
            }
        }
        VectorDiff::Set { index, value } => {
            // `Set` can change the visibility of the slot in either
            // direction: a virtual item can be replaced by an event item
            // (decryption completes, day-divider repositions), or vice
            // versa. Map the four transitions explicitly.
            if index >= visible.len() {
                // Out-of-range Set means our mirror already disagrees with
                // the SDK's vector. Emitting a phantom insert here would
                // desync the C++ row count further; skip and log instead.
                tracing::error!(
                    "VectorDiff::Set index {} out of range (len {}) for {}",
                    index,
                    visible.len(),
                    room_id,
                );
                return;
            }
            let new_ev = filter_visibility(
                filter_for_channel(
                    timeline_item_to_ffi_opts(&value, room_id, room, me, show_unhandled).await,
                    channel,
                ),
                vis,
                me,
            );
            let was_visible = visible.get(index).copied().unwrap_or(false);
            match (was_visible, new_ev) {
                (true, Some(ev)) => {
                    let v_idx = visible_index_of(visible, index);
                    if let Some(slot) = visible_ids.get_mut(index) {
                        *slot = ev.event_id.clone();
                    }
                    if let Some(ix) = search_index {
                        ix.index_event(&ev);
                    }
                    if let Some(rm) = room_media {
                        rm.note_event(&ev);
                    }
                    ops.push(EmitOp::Updated(v_idx, ev));
                }
                (false, Some(ev)) => {
                    let v_idx = visible_index_of(visible, index);
                    if let Some(slot) = visible.get_mut(index) {
                        *slot = true;
                    }
                    if let Some(slot) = visible_ids.get_mut(index) {
                        *slot = ev.event_id.clone();
                    }
                    if let Some(ix) = search_index {
                        ix.index_event(&ev);
                    }
                    if let Some(rm) = room_media {
                        rm.note_event(&ev);
                    }
                    // Visibility gained — treat as an append or mid-list insert.
                    let len_before = visible_index_of(visible, index); // already updated
                    let _ = len_before; // v_idx computed above is correct
                    ops.push(EmitOp::Inserted(v_idx, ev));
                }
                (true, None) => {
                    let v_idx = visible_index_of(visible, index);
                    if let Some(slot) = visible.get_mut(index) {
                        *slot = false;
                    }
                    // The slot's event is no longer renderable for this channel;
                    // drop any index entry so its plaintext doesn't linger.
                    if let Some(old_id) = visible_ids.get(index) {
                        if let Some(ix) = search_index {
                            ix.remove_event(old_id);
                        }
                        if let Some(rm) = room_media {
                            rm.forget_event(room_id, old_id);
                        }
                    }
                    if let Some(slot) = visible_ids.get_mut(index) {
                        *slot = String::new();
                    }
                    ops.push(EmitOp::Removed(v_idx));
                }
                (false, None) => {}
            }
        }
        VectorDiff::Remove { index } => {
            let was_visible = visible.get(index).copied().unwrap_or(false);
            if was_visible {
                let v_idx = visible_index_of(visible, index);
                visible.remove(index);
                if index < visible_ids.len() {
                    visible_ids.remove(index);
                }
                ops.push(EmitOp::Removed(v_idx));
            } else if index < visible.len() {
                visible.remove(index);
                if index < visible_ids.len() {
                    visible_ids.remove(index);
                }
            }
        }
        VectorDiff::Truncate { length } => {
            // Drop highest indices first so each visible-index we report
            // is still valid when the C++ side applies it.
            while visible.len() > length {
                let raw = visible.len() - 1;
                let was = visible[raw];
                visible.pop();
                visible_ids.pop();
                if was {
                    let v_idx = visible_len(visible);
                    ops.push(EmitOp::Removed(v_idx));
                }
            }
        }
        VectorDiff::PopBack => {
            if let Some(was) = visible.pop() {
                visible_ids.pop();
                if was {
                    let v_idx = visible_len(visible);
                    ops.push(EmitOp::Removed(v_idx));
                }
            }
        }
        VectorDiff::PopFront => {
            if !visible.is_empty() {
                let was = visible.remove(0);
                if !visible_ids.is_empty() {
                    visible_ids.remove(0);
                }
                if was {
                    ops.push(EmitOp::Removed(0));
                }
            }
        }
        VectorDiff::Clear => {
            visible.clear();
            visible_ids.clear();
            ops.push(EmitOp::Reset(Vec::new()));
        }
        VectorDiff::Reset { values } => {
            // Atomic snapshot replace. Build the new visibility mirror +
            // snapshot in one pass before emitting a single Reset op.
            visible.clear();
            visible_ids.clear();
            visible.reserve(values.len());
            visible_ids.reserve(values.len());
            let mut snapshot: Vec<TimelineEvent> = Vec::new();
            for item in &values {
                let ev = filter_visibility(
                    filter_for_channel(
                        timeline_item_to_ffi_opts(item, room_id, room, me, show_unhandled).await,
                        channel,
                    ),
                    vis,
                    me,
                );
                if let Some(ev) = ev {
                    visible.push(true);
                    visible_ids.push(ev.event_id.clone());
                    if let Some(ix) = search_index {
                        ix.index_event(&ev);
                    }
                    if let Some(rm) = room_media {
                        rm.note_event(&ev);
                    }
                    snapshot.push(ev);
                } else {
                    visible.push(false);
                    visible_ids.push(String::new());
                }
            }
            ops.push(EmitOp::Reset(snapshot));
        }
    }
}

// Re-emit `on_message_updated` for every visible event that carries a
// non-empty read-receipt list, using the streaming task's authoritative
// `visible` / `visible_ids` shadow to translate matrix-sdk-ui slot indices
// into the C++ row positions that the UI is currently rendering.
//
// Runs inline in the streaming task (not a separate spawn), so it cannot
// race a diff being applied to the C++ row vector — `tokio::select!` only
// runs one branch at a time. The shadow can still lag matrix-sdk-ui's
// internal vector when `tl.items().await` returns a snapshot newer than
// the most recently consumed `VectorDiff` (matrix-sdk-ui keeps producing
// diffs while we work); we detect any such drift by comparing event ids
// position-by-position and bail out on the first mismatch. The pending
// diffs in `stream` will deliver the necessary updates as they get
// processed, including the receipt details we skipped here.
#[cfg(not(test))]
async fn refresh_receipts(
    tl: &Arc<matrix_sdk_ui::Timeline>,
    visible: &[bool],
    visible_ids: &[String],
    handler: &Arc<Mutex<SendHandler>>,
    room_id: &str,
    room: &Room,
    me: Option<&UserId>,
    vis: RowVisibility,
    channel: &TimelineChannel,
    cancelled: &AtomicBool,
    chip_overrides: &super::thread::ThreadChipOverrides,
) {
    let items = tl.items().await;
    let show_unhandled = vis.unhandled;

    // Collect all receipt-bearing updates first, then emit as a single batch
    // instead of N individual on_message_updated calls.
    let mut batch_indices: Vec<u64> = Vec::new();
    let mut batch_events: Vec<TimelineEvent> = Vec::new();

    for (slot_idx, item) in items.iter().enumerate() {
        if cancelled.load(Ordering::Acquire) {
            return;
        }
        // matrix-sdk-ui's snapshot has more slots than our shadow — the
        // streaming task is behind on inserts. Let it catch up.
        if slot_idx >= visible.len() {
            break;
        }
        // Converting an item looks up profiles, previews and members; only
        // those with receipts are sent.
        if item.as_event().is_none_or(|e| e.read_receipts().is_empty()) {
            continue;
        }

        let ev = filter_visibility(
            filter_for_channel(
                timeline_item_to_ffi_opts(item, room_id, room, me, show_unhandled).await,
                channel,
            ),
            vis,
            me,
        );
        let was_visible_in_shadow = visible[slot_idx];
        let is_visible_now = ev.is_some();
        if was_visible_in_shadow != is_visible_now {
            // Visibility transition pending in the diff stream; bail out and
            // let the streaming task apply it.
            break;
        }
        let Some(ev) = ev else {
            continue;
        };

        // Shadow vs. items() event-id mismatch at the same slot means
        // matrix-sdk-ui has shifted items via Insert/Remove that the
        // streaming task hasn't yet processed. Stop emitting — any further
        // emit would land at the wrong C++ row.
        let shadow_id = &visible_ids[slot_idx];
        if !shadow_id.is_empty() && shadow_id != &ev.event_id {
            break;
        }

        if !ev.read_receipts.is_empty() {
            let v_idx = visible_index_of(visible, slot_idx);
            batch_indices.push(v_idx);
            batch_events.push(ev);
        }
    }

    if batch_indices.is_empty() {
        return;
    }
    if matches!(channel, TimelineChannel::Room) {
        super::thread::apply_thread_chip_overrides(
            batch_events.iter_mut(),
            room_id,
            chip_overrides,
        );
    }

    let g = handler.lock();
    if batch_indices.len() == 1 {
        emit_updated(&g, channel, room_id, batch_indices[0], &batch_events[0]);
    } else {
        match channel {
            TimelineChannel::Room => {
                g.on_messages_updated_batch(room_id, &batch_indices, &batch_events)
            }
            TimelineChannel::Thread(_) => {
                // Thread batch-update not yet in the bridge; emit individually.
                for (idx, ev) in batch_indices.iter().zip(batch_events.iter()) {
                    emit_updated(&g, channel, room_id, *idx, ev);
                }
            }
        }
    }
}

// ---------------------------------------------------------------------------
// ClientFfi timeline methods
// ---------------------------------------------------------------------------

impl ClientFfi {
    /// Spawn the two tasks that are common to both `subscribe_room` and
    /// `subscribe_room_at`: the streaming task that pumps timeline diffs to
    /// the UI, and the `fetch_members` backfill task. Returns their
    /// `AbortHandle`s so the caller can store them in `TimelineHandle`.
    ///
    /// `timeline` and `room` must already be fully constructed; `room_id_str`
    /// is the string form of the room ID used by handler callbacks.
    #[cfg(not(test))]
    pub(super) fn spawn_timeline_tasks(
        timeline: &Arc<matrix_sdk_ui::Timeline>,
        room: &matrix_sdk::Room,
        room_id_str: String,
        handler: &Arc<Mutex<SendHandler>>,
        client: &Client,
        rt: &tokio::runtime::Runtime,
        in_flight: super::InFlightCtx,
        channel: TimelineChannel,
        cancelled: Arc<AtomicBool>,
        index: Option<super::search::SearchIndexCtx>,
        room_media: Option<super::room_media_store::MediaCtx>,
        visibility_flags: VisibilityFlags,
        chip_overrides: super::thread::ThreadChipOverrides,
        prewarm_cached: bool,
    ) -> (tokio::task::AbortHandle, tokio::task::AbortHandle) {
        let tl = Arc::clone(timeline);
        let h = Arc::clone(handler);
        let rid = room_id_str;
        let room_clone = room.clone();
        let me = client.user_id().map(|u| u.to_owned());
        let ch = channel;
        let cancelled_stream = cancelled;
        let client_for_prewarm = client.clone();

        // One-shot signal from the fetch_members task to the streaming task
        // saying "member sync is done, run the receipt-refresh pass". Routing
        // the refresh through the streaming task instead of running it on a
        // separate task is what prevents the duplicate-in-later-row bug:
        // `tokio::select!` only runs one branch at a time, so the refresh
        // computes its emit indices against the same `visible`/`visible_ids`
        // shadow that the diff loop maintains — they can't drift apart.
        let (members_done_tx, members_done_rx) = tokio::sync::mpsc::channel::<()>(1);

        // Names and avatars behind receipts and reactions, kept while the
        // timeline is open and dropped when the member changes. The guard
        // lives in the task, so aborting it removes the handler.
        let members = super::member_cache::MemberCache::default();
        let changed = members.clone();
        let member_guard = client.event_handler_drop_guard(client.add_room_event_handler(
            room.room_id(),
            move |ev: SyncStateEvent<RoomMemberEventContent>| {
                changed.forget(ev.state_key());
                std::future::ready(())
            },
        ));

        let abort = rt
            .spawn(members.scope(async move {
                let _member_guard = member_guard;
                // Load already-persisted older chunks from disk before the
                // first reset so the first paint is full rather than the one
                // event the event cache kept in memory. Only when the cache
                // holds events before its first gap, so this never hits the
                // network; the timeout is a guard, on expiry the SDK finishes
                // the pagination and the rest streams in as diffs.
                if prewarm_cached {
                    let _ = tokio::time::timeout(std::time::Duration::from_millis(500), async {
                        let avail = cached_events_before_gap(&client_for_prewarm, &rid)
                            .await
                            .unwrap_or(0);
                        let target = avail.min(PREWARM_TARGET);
                        for _ in 0..4 {
                            if target == 0 || cancelled_stream.load(Ordering::Acquire) {
                                break;
                            }
                            let have = tl
                                .items()
                                .await
                                .iter()
                                .filter(|i| i.as_event().is_some())
                                .count();
                            if have >= target {
                                break;
                            }
                            match tl.paginate_backwards(50).await {
                                Ok(false) => {}
                                Ok(true) | Err(_) => break,
                            }
                        }
                    })
                    .await;
                }
                let (initial_items, mut stream) = tl.subscribe().await;

                // Build the visibility mirror + initial snapshot in one pass.
                // The mirror is `true` for every matrix-sdk-ui timeline slot
                // whose `timeline_item_to_ffi` yields Some — this covers both
                // real message events and virtual items (day-dividers,
                // read-markers, timeline-start). Membership-change rows are
                // visible only when the membership setting is on, and redacted
                // tombstones only when show-deleted is on; all other state
                // events remain always filtered.
                let mut visible: Vec<bool> = Vec::with_capacity(initial_items.len());
                let mut visible_ids: Vec<String> = Vec::with_capacity(initial_items.len());
                let mut snapshot: Vec<TimelineEvent> = Vec::new();
                let vis = visibility_flags.snapshot();
                let show_unhandled = vis.unhandled;
                for item in initial_items.iter() {
                    let ev = filter_visibility(
                        filter_for_channel(
                            timeline_item_to_ffi_opts(
                                item,
                                &rid,
                                &room_clone,
                                me.as_deref(),
                                show_unhandled,
                            )
                            .await,
                            &ch,
                        ),
                        vis,
                        me.as_deref(),
                    );
                    if let Some(ev) = ev {
                        visible.push(true);
                        visible_ids.push(ev.event_id.clone());
                        snapshot.push(ev);
                    } else {
                        visible.push(false);
                        visible_ids.push(String::new());
                    }
                }
                if matches!(ch, TimelineChannel::Room) {
                    super::thread::apply_thread_chip_overrides(
                        snapshot.iter_mut(),
                        &rid,
                        &chip_overrides,
                    );
                }
                if !cancelled_stream.load(Ordering::Acquire) {
                    {
                        let guard = h.lock();
                        emit_reset(&guard, &ch, &rid, &snapshot);
                    }
                }
                if let Some(ix) = &index {
                    for e in &snapshot {
                        ix.index_event(e);
                    }
                }
                if let Some(rm) = &room_media {
                    for e in &snapshot {
                        rm.note_event(e);
                    }
                }
                drop(snapshot);

                // Holds the receipt-refresh receiver until it has fired once;
                // we then take it to None so the select! branch resolves to
                // `pending()` forever, avoiding a busy-loop on the closed
                // channel.
                let mut members_done_rx: Option<tokio::sync::mpsc::Receiver<()>> =
                    Some(members_done_rx);

                loop {
                    if cancelled_stream.load(Ordering::Acquire) {
                        break;
                    }
                    tokio::select! {
                        // `biased`: drain diffs first so the shadow stays in
                        // step with C++ before any refresh can run.
                        biased;
                        maybe_diffs = stream.next() => {
                            let Some(diffs) = maybe_diffs else { break; };
                            // Collect all ops from this poll batch before
                            // touching the FFI — coalesces N PushFront diffs
                            // (pagination) into a single on_messages_prepended
                            // call instead of N on_message_inserted calls.
                            let mut ops: Vec<EmitOp> = Vec::with_capacity(diffs.len());
                            for diff in diffs {
                                collect_timeline_ops(
                                    diff,
                                    &mut visible,
                                    &mut visible_ids,
                                    &rid,
                                    &room_clone,
                                    me.as_deref(),
                                    vis,
                                    &ch,
                                    &cancelled_stream,
                                    &index,
                                    &room_media,
                                    &mut ops,
                                )
                                .await;
                            }
                            if !cancelled_stream.load(Ordering::Acquire) {
                                apply_chip_overrides_to_ops(&mut ops, &ch, &rid, &chip_overrides);
                                emit_timeline_batch(ops, &h, &ch, &rid);
                            }
                        }
                        sig = async {
                            match members_done_rx.as_mut() {
                                Some(rx) => rx.recv().await,
                                None => std::future::pending::<Option<()>>().await,
                            }
                        } => {
                            // Receipt refresh is one-shot — drop the receiver
                            // so subsequent select! iterations stay parked on
                            // the `pending()` arm.
                            members_done_rx = None;
                            if sig.is_some() {
                                super::member_cache::clear_current();
                                refresh_receipts(
                                    &tl,
                                    &visible,
                                    &visible_ids,
                                    &h,
                                    &rid,
                                    &room_clone,
                                    me.as_deref(),
                                    vis,
                                    &ch,
                                    &cancelled_stream,
                                    &chip_overrides,
                                )
                                .await;
                            }
                        }
                    }
                }
            }))
            .abort_handle();

        // Backfill sender profiles. `matrix-sdk-ui`'s Timeline does not sync
        // member info on its own — `EventTimelineItem::sender_profile()`
        // stays at `TimelineDetails::Pending` for any user whose membership
        // state wasn't included in the initial sync's room delta, so their
        // messages render with an empty name + avatar. `fetch_members()`
        // runs `sync_members()` then patches every affected timeline item
        // in place, which the streaming task above picks up as
        // `VectorDiff::Set` and re-emits to C++. That covers items whose
        // *sender* profile was pending; items whose sender was already
        // resolved but whose read-receipt list referenced users with
        // missing profiles are handled by the receipt-refresh pass that
        // runs inside the streaming task after this signal.
        //
        // We spawn `fetch_members` separately so the initial timeline isn't
        // blocked behind a multi-second member sync on big rooms.
        let tl_for_members = Arc::clone(timeline);
        let fetch_abort = rt
            .spawn(async move {
                let _in_flight = in_flight.guard("members");
                tl_for_members.fetch_members().await;
                let _ = members_done_tx.send(()).await;
            })
            .abort_handle();

        (abort, fetch_abort)
    }

    #[cfg(not(test))]
    pub fn subscribe_room(&self, room_id: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let Some(handler) = self.handler.clone() else {
            return err("sync not started");
        };

        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid room id: {e}")),
        };

        let Some(room) = client.get_room(&room_id) else {
            return err("room not found");
        };

        // Reuse a still-live, non-focused timeline for this room instead of the
        // expensive rebuild. `Timeline::init_focus` (inside `build()`) is the
        // costly part — it collects the cached events into an `imbl::Vector`.
        // Keeping the built `Timeline` and only restarting its streaming task
        // re-emits the current items as a fresh reset to the (already-cleared by
        // begin_switch_loading) UI, then resumes diffs — so returning to a
        // recently-viewed room is instant. Focused (jump-to-event) or already
        // cancelled handles fall through to a clean rebuild below.
        {
            let mut guard = self.timelines.write();
            if let Some(existing) = guard.get_mut(&room_id) {
                // A timeline built before the "show unhandled events" toggle
                // changed has already dropped (or kept) events under the old
                // filter, so it must be rebuilt rather than reused.
                if !existing.is_focused
                    && !existing.cancelled.load(Ordering::Acquire)
                    && existing.unhandled_generation
                        == self.unhandled_generation.load(Ordering::Acquire)
                {
                    // Cancel the OLD tasks' in-flight emissions before aborting:
                    // tokio abort is cooperative, so without this an old streaming
                    // task can emit one more VectorDiff (stale, pre-reset indices)
                    // that races the new task's reset and corrupts the rows. The
                    // respawned tasks get a fresh cancellation flag.
                    existing.cancelled.store(true, Ordering::Release);
                    for h in existing.abort_tasks.drain(..) {
                        h.abort();
                    }
                    let new_cancelled = Arc::new(AtomicBool::new(false));
                    let timeline = Arc::clone(&existing.timeline);
                    let (abort, fetch_abort) = Self::spawn_timeline_tasks(
                        &timeline,
                        &room,
                        room_id.to_string(),
                        &handler,
                        &client,
                        &self.rt,
                        self.in_flight_ctx(),
                        TimelineChannel::Room,
                        Arc::clone(&new_cancelled),
                        self.search_index_ctx(),
                        self.media_ctx(),
                        self.visibility_flags(),
                        Arc::clone(&self.thread_chip_overrides),
                        false,
                    );
                    existing.abort_tasks = vec![abort, fetch_abort];
                    existing
                        .abort_tasks
                        .push(super::identity::spawn_identity_watcher(
                            &room,
                            room_id.to_string(),
                            &handler,
                            &self.rt,
                            Arc::clone(&new_cancelled),
                        ));
                    existing.cancelled = new_cancelled;
                    drop(guard);
                    self.sync_room_subscriptions();
                    let _ = self.subscribe_room_threads(room_id.as_str());
                    return ok("");
                }
            }
        }

        // Drop any previous (focused / cancelled) subscription for this room
        // before building a fresh live timeline.
        {
            let mut guard = self.timelines.write();
            if let Some(prev) = guard.remove(&room_id) {
                prev.cancelled.store(true, Ordering::Release);
                for h in prev.abort_tasks {
                    h.abort();
                }
            }
        }

        // Build the timeline on the blocking pool, not an async worker. Two
        // reasons: (1) `Timeline::init_focus` is CPU-bound — it collects the
        // cached events into an `imbl::Vector` — so running it on an async
        // worker occupies that worker for the whole build and starves
        // matrix-sdk's send-queue / timeline-diff tasks (which share this
        // runtime), delaying a just-sent message's local echo while the user
        // switches rooms. The blocking pool leaves every async worker free.
        // (2) chunk promotion for large `TimelineEvent`s recurses deep enough
        // to overflow the small macOS libdispatch stack of the calling FFI
        // thread (EXC_BAD_ACCESS); blocking-pool threads inherit the widened
        // 8 MB `thread_stack_size` set on the runtime above, so the deep build
        // still gets a large stack.
        let room_for_build = room.clone();
        let handle = self.rt.handle().clone();
        let unhandled_filter = unhandled_event_filter(Arc::clone(&self.show_unhandled_events));
        let unhandled_generation = self.unhandled_generation.load(Ordering::Acquire);
        let timeline = match self.rt.block_on(self.rt.spawn_blocking(move || {
            handle.block_on(async move {
                room_for_build
                    .timeline_builder()
                    .with_focus(TimelineFocus::Live {
                        hide_threaded_events: true,
                    })
                    .event_filter(unhandled_filter)
                    .build()
                    .await
            })
        })) {
            Ok(Ok(t)) => Arc::new(t),
            Ok(Err(e)) => return err(format!("build timeline: {e}")),
            Err(e) => return err(format!("build timeline task: {e}")),
        };

        let room_id_str = room_id.to_string();

        // No synchronous empty reset here: the UI clears the previous room's
        // rows itself the instant the user clicks (begin_switch_loading) and
        // holds a clean loading view, so emitting an empty reset would only add
        // a redundant blank frame. The single populated reset arrives from the
        // streaming task below (it emits before pumping any diff, preserving
        // ordering).

        let cancelled = Arc::new(AtomicBool::new(false));
        let (abort, fetch_abort) = Self::spawn_timeline_tasks(
            &timeline,
            &room,
            room_id_str,
            &handler,
            &client,
            &self.rt,
            self.in_flight_ctx(),
            TimelineChannel::Room,
            Arc::clone(&cancelled),
            self.search_index_ctx(),
            self.media_ctx(),
            self.visibility_flags(),
            Arc::clone(&self.thread_chip_overrides),
            true,
        );

        // A freshly-built timeline renders from whatever's already in the
        // local event cache, which can be empty or thin — e.g. a favorite
        // room proactively subscribed at startup (never opened before, so
        // never backfilled) or a room prefetch never got to. Subscribing
        // alone does not fetch missed history: that only happens on a
        // genuine pagination gap. Kick off a bounded backfill on the live
        // timeline itself right away rather than waiting on the UI to notice
        // an empty list and request it reactively — diffs stream to whatever
        // ends up displaying the room via the task just spawned above, or
        // land straight in the event cache for an instant paint later.
        //
        // The seed-count check and the backfill it may trigger both run
        // inside this one spawned task rather than synchronously here: like
        // the "no synchronous empty reset" note above, subscribe_room must
        // return immediately. subscribe_room runs on the single-thread mut
        // pool shared by every room's subscribe call (the active/restored
        // room included), so a `block_on` here would serialize behind it —
        // measured to be the dominant cost in a cold-start restore, where the
        // room's data genuinely isn't cached yet (a warm, already-open room
        // resolves `.items()` instantly, which is why manual mid-session
        // switches never showed this delay).
        const MIN_WARM_EVENTS: usize = 10;
        let tl = Arc::clone(&timeline);
        let cancelled_for_backfill = Arc::clone(&cancelled);
        // Low power mode: skip proactive warm-check pagination entirely. The
        // room still shows whatever the sliding-sync response seeded it with;
        // the user can scroll up to paginate on demand.
        let low_power = Arc::clone(&self.low_power_mode);
        let in_flight_warm = self.in_flight_ctx();
        let warm_check = self.rt.spawn(async move {
            if low_power.load(Ordering::Relaxed) {
                return;
            }
            let seed_count = tl
                .items()
                .await
                .iter()
                .filter(|i| i.as_event().is_some())
                .count();
            if seed_count >= MIN_WARM_EVENTS {
                return;
            }
            for _ in 0..3 {
                if cancelled_for_backfill.load(Ordering::Acquire)
                    || low_power.load(Ordering::Relaxed)
                {
                    break;
                }
                let _in_flight = in_flight_warm.guard("timeline/warm");
                match tl.paginate_backwards(50).await {
                    Ok(true) => break, // reached the start of the room
                    Ok(false) => {}
                    Err(_) => break, // soft-fail: no point spinning
                }
                let have = tl
                    .items()
                    .await
                    .iter()
                    .filter(|i| i.as_event().is_some())
                    .count();
                if have >= MIN_WARM_EVENTS {
                    break;
                }
            }
        });
        let mut abort_tasks = vec![abort, fetch_abort, warm_check.abort_handle()];
        abort_tasks.push(super::identity::spawn_identity_watcher(
            &room,
            room_id.to_string(),
            &handler,
            &self.rt,
            Arc::clone(&cancelled),
        ));

        self.timelines.write().insert(
            room_id.clone(),
            TimelineHandle {
                timeline,
                abort_tasks,
                is_focused: false,
                cancelled,
                unhandled_generation,
            },
        );

        self.sync_room_subscriptions();
        // Auto-attach the ThreadListService: it drives the per-row "N
        // replies" chip via `apply_thread_chips` inside the watcher task,
        // and it's the same data source the threads panel consumes. Calling
        // it here (idempotent — replaces any prior subscription) means the
        // chip is live even when the user never opens the panel.
        let _ = self.subscribe_room_threads(room_id.as_str());
        ok("")
    }

    #[cfg(not(test))]
    pub fn unsubscribe_room(&self, room_id: &str) {
        if let Ok(id) = room_id.parse::<OwnedRoomId>() {
            if let Some(h) = self.timelines.write().remove(&id) {
                h.cancelled.store(true, Ordering::Release);
                for abort in h.abort_tasks {
                    abort.abort();
                }
            }
        }
        // Tear down the auto-attached ThreadListService watcher so it
        // stops poking the room timeline (which we just unsubscribed).
        self.unsubscribe_room_threads(room_id);
        self.sync_room_subscriptions();
    }

    #[cfg(not(test))]
    pub fn paginate_back_with_status(&self, room_id: &str, count: u16) -> PaginateResult {
        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => {
                return PaginateResult {
                    ok: false,
                    message: format!("invalid room id: {e}"),
                    reached_start: false,
                    reached_end: false,
                }
            }
        };

        let tl = {
            let guard = self.timelines.read();
            let Some(handle) = guard.get(&room_id) else {
                return PaginateResult {
                    ok: false,
                    message: "room not subscribed; call subscribe_room first".into(),
                    reached_start: false,
                    reached_end: false,
                };
            };
            Arc::clone(&handle.timeline)
        };
        let stop_rx = self.stop_rx.clone();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "timeline/paginate".to_string(),
        );

        // Race the network round-trip against the shutdown signal so that
        // `stop_sync()` unblocks any worker threads waiting in this call.
        match self.rt.block_on(async move {
            let paginate = tl.paginate_backwards(count);
            if let Some(mut rx) = stop_rx {
                tokio::select! {
                    result = paginate => result.map(Some),
                    _ = async {
                        loop {
                            match rx.changed().await {
                                Ok(()) => { if *rx.borrow() { return; } }
                                Err(_) => return, // sender dropped = shutdown
                            }
                        }
                    } => Ok(None),
                }
            } else {
                paginate.await.map(Some)
            }
        }) {
            Ok(Some(reached_start)) => PaginateResult {
                ok: true,
                message: String::new(),
                reached_start,
                reached_end: false,
            },
            Ok(None) => PaginateResult {
                ok: false,
                message: "shutdown in progress".into(),
                reached_start: false,
                reached_end: false,
            },
            Err(e) => PaginateResult {
                ok: false,
                message: e.to_string(),
                reached_start: false,
                reached_end: false,
            },
        }
    }

    // -----------------------------------------------------------------------
    // Async (non-blocking) pagination
    // -----------------------------------------------------------------------

    /// Non-blocking paginate-back. Spawns the network call as a tokio task and
    /// delivers the result via `on_paginate_result(request_id, ok,
    /// reached_start, false, message)`. Frees the calling C++ thread
    /// immediately — no worker thread is pinned during the HTTP round-trip.
    #[cfg(not(test))]
    pub fn paginate_back_async(&self, request_id: u64, room_id: &str, count: u16) {
        let handler = self.handler.clone();
        let deliver = move |ok: bool, reached_start: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_paginate_result(request_id, ok, reached_start, false, msg);
                }
            }
        };

        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, false, &format!("invalid room id: {e}"));
                return;
            }
        };

        let tl = {
            let guard = self.timelines.read();
            let Some(handle) = guard.get(&room_id) else {
                deliver(
                    false,
                    false,
                    "room not subscribed; call subscribe_room first",
                );
                return;
            };
            Arc::clone(&handle.timeline)
        };
        let stop_rx = self.stop_rx.clone();
        let handler = self.handler.clone();
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);

        let join = self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "timeline/paginate".to_string(),
            );
            let deliver = move |ok: bool, reached_start: bool, msg: &str| {
                if let Some(h) = &handler {
                    {
                        let g = h.lock();
                        g.on_paginate_result(request_id, ok, reached_start, false, msg);
                    }
                }
            };

            let result = async move {
                let paginate = tl.paginate_backwards(count);
                if let Some(mut rx) = stop_rx {
                    tokio::select! {
                        r = paginate => r.map(Some),
                        _ = async {
                            loop {
                                match rx.changed().await {
                                    Ok(()) => { if *rx.borrow() { return; } }
                                    Err(_) => return,
                                }
                            }
                        } => Ok(None),
                    }
                } else {
                    paginate.await.map(Some)
                }
            }
            .await;

            match result {
                Ok(Some(reached_start)) => deliver(true, reached_start, ""),
                Ok(None) => deliver(false, false, "shutdown in progress"),
                Err(e) => deliver(false, false, &e.to_string()),
            }
        });
        // Opportunistically prune already-finished handles so the map can't
        // grow unbounded over a long session (tasks don't remove themselves —
        // avoids a register/remove race with the insert below). Mirrors
        // `register_media_task` / `register_space_summary_task`.
        {
            let mut m = self.paginate_tasks.lock();
            m.retain(|_, h| !h.is_finished());
            m.insert(request_id, join.abort_handle());
        }
    }

    /// Backward pagination dedicated to the room-media gallery. Identical to
    /// `paginate_back_async` except its completion also reports an
    /// authoritative count of Image/Video timeline items, obtained directly
    /// from `tl.items()` right after `paginate_backwards()` resolves.
    ///
    /// This exists because the gallery's retry/accumulate loop (fire another
    /// round if there isn't enough media yet) previously relied on the
    /// separate diff-streaming task (`spawn_timeline_tasks`) having already
    /// converted and delivered the new rows to C++ — but that task does much
    /// more work per event (sender-profile resolution, formatting, read
    /// receipts, search indexing) than a `paginate_backwards()` round does,
    /// so it can lag far behind dozens of rapid-fire rounds. The retry loop
    /// would race ahead and stop (or keep going) based on stale C++-side
    /// state. Querying `tl.items()` here — cheap, synchronous filtering, no
    /// per-event conversion — gives the retry loop a count that's always
    /// current as of this round's completion, independent of the streaming
    /// task's throughput.
    ///
    /// Delivers `on_media_view_paginate_result(request_id, ok, reached_start,
    /// media_count, message)`. Shares `paginate_tasks` with
    /// `paginate_back_async` so `cancel_paginate_back` cancels either kind.
    #[cfg(not(test))]
    pub fn paginate_media_view_back_async(&self, request_id: u64, room_id: &str, count: u16) {
        let handler = self.handler.clone();
        let deliver = move |ok: bool, reached_start: bool, media_count: u64, msg: &str| {
            if let Some(h) = &handler {
                let g = h.lock();
                g.on_media_view_paginate_result(request_id, ok, reached_start, media_count, msg);
            }
        };

        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, false, 0, &format!("invalid room id: {e}"));
                return;
            }
        };

        let tl = {
            let guard = self.timelines.read();
            let Some(handle) = guard.get(&room_id) else {
                deliver(
                    false,
                    false,
                    0,
                    "room not subscribed; call subscribe_room first",
                );
                return;
            };
            Arc::clone(&handle.timeline)
        };
        let stop_rx = self.stop_rx.clone();
        let handler = self.handler.clone();
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);

        let join = self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "timeline/paginate".to_string(),
            );
            let deliver = move |ok: bool, reached_start: bool, media_count: u64, msg: &str| {
                if let Some(h) = &handler {
                    let g = h.lock();
                    g.on_media_view_paginate_result(
                        request_id,
                        ok,
                        reached_start,
                        media_count,
                        msg,
                    );
                }
            };

            let tl_for_count = Arc::clone(&tl);
            let result = async move {
                let paginate = tl.paginate_backwards(count);
                if let Some(mut rx) = stop_rx {
                    tokio::select! {
                        r = paginate => r.map(Some),
                        _ = async {
                            loop {
                                match rx.changed().await {
                                    Ok(()) => { if *rx.borrow() { return; } }
                                    Err(_) => return,
                                }
                            }
                        } => Ok(None),
                    }
                } else {
                    paginate.await.map(Some)
                }
            }
            .await;

            match result {
                Ok(Some(reached_start)) => {
                    let media_count = tl_for_count
                        .items()
                        .await
                        .iter()
                        .map(timeline_item_media_count)
                        .sum::<u64>();
                    deliver(true, reached_start, media_count, "");
                }
                Ok(None) => deliver(false, false, 0, "shutdown in progress"),
                Err(e) => deliver(false, false, 0, &e.to_string()),
            }
        });
        {
            let mut m = self.paginate_tasks.lock();
            m.retain(|_, h| !h.is_finished());
            m.insert(request_id, join.abort_handle());
        }
    }

    /// Abort an in-flight `paginate_back_async` task if one is still running
    /// under `request_id`. No-op if it already completed or was never
    /// registered. No `on_paginate_result` fires for a cancelled request.
    #[cfg(not(test))]
    pub fn cancel_paginate_back(&self, request_id: u64) {
        if let Some(h) = self.paginate_tasks.lock().remove(&request_id) {
            h.abort();
        }
    }

    #[cfg(test)]
    pub fn cancel_paginate_back(&self, _request_id: u64) {}

    #[cfg(test)]
    pub fn paginate_back_async(&self, _request_id: u64, _room_id: &str, _count: u16) {}

    #[cfg(test)]
    pub fn paginate_media_view_back_async(&self, _request_id: u64, _room_id: &str, _count: u16) {}

    /// Non-blocking paginate-forward. Spawns the network call as a tokio task
    /// and delivers the result via `on_paginate_result(request_id, ok, false,
    /// reached_end, message)`. Frees the calling C++ thread immediately.
    #[cfg(not(test))]
    pub fn paginate_forward_async(&self, request_id: u64, room_id: &str, count: u16) {
        let handler = self.handler.clone();
        let deliver = move |ok: bool, reached_end: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_paginate_result(request_id, ok, false, reached_end, msg);
                }
            }
        };

        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => {
                deliver(false, false, &format!("invalid room id: {e}"));
                return;
            }
        };

        let tl = {
            let guard = self.timelines.read();
            let Some(handle) = guard.get(&room_id) else {
                deliver(
                    false,
                    false,
                    "room not subscribed; call subscribe_room_at first",
                );
                return;
            };
            if !handle.is_focused {
                deliver(false, false, "not in focused mode");
                return;
            }
            Arc::clone(&handle.timeline)
        };
        let stop_rx = self.stop_rx.clone();
        let handler = self.handler.clone();
        let in_flight = Arc::clone(&self.in_flight);
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);

        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "timeline/paginate".to_string(),
            );
            let deliver = move |ok: bool, reached_end: bool, msg: &str| {
                if let Some(h) = &handler {
                    {
                        let g = h.lock();
                        g.on_paginate_result(request_id, ok, false, reached_end, msg);
                    }
                }
            };

            let result = async move {
                let paginate = tl.paginate_forwards(count);
                if let Some(mut rx) = stop_rx {
                    tokio::select! {
                        r = paginate => r.map(Some),
                        _ = async {
                            loop {
                                match rx.changed().await {
                                    Ok(()) => { if *rx.borrow() { return; } }
                                    Err(_) => return,
                                }
                            }
                        } => Ok(None),
                    }
                } else {
                    paginate.await.map(Some)
                }
            }
            .await;

            match result {
                Ok(Some(reached_end)) => deliver(true, reached_end, ""),
                Ok(None) => deliver(false, false, "shutdown in progress"),
                Err(e) => deliver(false, false, &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn paginate_forward_async(&self, _request_id: u64, _room_id: &str, _count: u16) {}

    // -----------------------------------------------------------------------
    // MSC3030 Jump to Date
    // -----------------------------------------------------------------------

    /// MSC3030: resolve a Unix millisecond timestamp to the nearest event ID
    /// in `room_id`. `dir` is `"f"` (forward) or `"b"` (backward).
    /// On success, `OpResult.message` holds the event ID string.
    #[cfg(not(test))]
    pub fn timestamp_to_event(&self, room_id: &str, ts_ms: u64, dir: &str) -> OpResult {
        use matrix_sdk::ruma::{
            api::{client::room::get_event_by_timestamp::v1::Request, Direction},
            MilliSecondsSinceUnixEpoch,
        };

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };

        let room_id: matrix_sdk::ruma::OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid room id: {e}")),
        };

        let direction = match dir {
            "f" => Direction::Forward,
            "b" => Direction::Backward,
            _ => return err(format!("invalid dir {:?}: expected \"f\" or \"b\"", dir)),
        };

        let ts = match UInt::try_from(ts_ms) {
            Ok(u) => MilliSecondsSinceUnixEpoch(u),
            Err(_) => {
                return err(format!(
                    "timestamp {ts_ms} is out of range for MilliSecondsSinceUnixEpoch"
                ))
            }
        };

        let req = Request::new(room_id, ts, direction);
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "timeline/load".to_string(),
        );

        match self.block_on_cancellable(async move { client.send(req).await }) {
            Some(Ok(resp)) => ok(resp.event_id.to_string()),
            Some(Err(e)) => err(e.to_string()),
            None => err("shutting down"),
        }
    }

    #[cfg(test)]
    pub fn timestamp_to_event(&self, _room_id: &str, _ts_ms: u64, _dir: &str) -> OpResult {
        err("not logged in")
    }

    /// MSC3030: subscribe to `room_id`'s timeline focused on `focus_event_id`.
    /// Tears down any previous subscription for this room, then builds a
    /// `TimelineFocus::Event` timeline. Fires `on_timeline_reset` + individual
    /// event callbacks identically to `subscribe_room`. Sets `is_focused = true`
    /// so that `paginate_forward` can gate itself.
    #[cfg(not(test))]
    pub fn subscribe_room_at(&self, room_id: &str, focus_event_id: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let Some(handler) = self.handler.clone() else {
            return err("sync not started");
        };

        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid room id: {e}")),
        };

        let target: matrix_sdk::ruma::OwnedEventId = match focus_event_id.try_into() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };

        let Some(room) = client.get_room(&room_id) else {
            return err("room not found");
        };

        // Pre-fetch the room's backed-up Megolm sessions before building the
        // focused timeline. Jump-to-date builds a `TimelineFocus::Event`
        // timeline whose `/context` events live only in an in-memory
        // `EventFocusedCache` that is never persisted to the store. matrix-sdk's
        // redecryptor ("R2D2") only re-decrypts UTDs it finds in the store or
        // the live room cache, so it never retries the focused cache's historic
        // events when a key arrives later — the passive
        // `AfterDecryptionFailure` path that makes scroll-pagination decrypt
        // does not reach this timeline. Downloading the keys up front (a single
        // bounded `GET /room_keys/keys/{roomId}`, a no-op when backup is not
        // set up) lets the `/context` events decrypt inline during the build.
        // Best-effort: a failure here must not block the jump.
        // Once per room, and only waited for briefly: the download is the
        // room's whole backup and this is the thread that serialises sends.
        // It carries on behind if it takes longer.
        if !matches!(
            room.encryption_state(),
            matrix_sdk::EncryptionState::NotEncrypted
        ) && self.room_keys_fetched.lock().insert(room_id.clone())
        {
            let room_for_keys = room.clone();
            let fetched = Arc::clone(&self.room_keys_fetched);
            let download = self.rt.spawn(async move {
                if let Err(e) = room_for_keys
                    .client()
                    .encryption()
                    .backups()
                    .download_room_keys_for_room(room_for_keys.room_id())
                    .await
                {
                    tracing::warn!("jump-to-date: failed to download backup room keys: {e}");
                    fetched.lock().remove(room_for_keys.room_id());
                }
            });
            self.block_on_cancellable(async move {
                let _ = tokio::time::timeout(std::time::Duration::from_secs(5), download).await;
            });
        }

        let focus = TimelineFocus::Event {
            target,
            num_context_events: 50,
            thread_mode: TimelineEventFocusThreadMode::Automatic {
                hide_threaded_events: true,
            },
        };

        // Build on the blocking pool — see the note in `subscribe_room`: the
        // focused build runs the same CPU-bound imbl `collect()` over cached
        // events, so keep it off the async workers to avoid starving the
        // diff/send-queue tasks, and inherit the widened 8 MB stack.
        let room_for_build = room.clone();
        let handle = self.rt.handle().clone();
        let unhandled_filter = unhandled_event_filter(Arc::clone(&self.show_unhandled_events));
        let unhandled_generation = self.unhandled_generation.load(Ordering::Acquire);
        let build = self.rt.spawn_blocking(move || {
            handle.block_on(async move {
                room_for_build
                    .timeline_builder()
                    .with_focus(focus)
                    .event_filter(unhandled_filter)
                    .build()
                    .await
            })
        });
        let Some(built) = self.block_on_cancellable(build) else {
            return err("shutting down");
        };
        let timeline = match built {
            Ok(Ok(t)) => Arc::new(t),
            Ok(Err(e)) => return err(format!("build focused timeline: {e}")),
            Err(e) => return err(format!("build focused timeline task: {e}")),
        };

        // Only now that the focused timeline exists: a failed build leaves the
        // current one running.
        {
            let mut guard = self.timelines.write();
            if let Some(prev) = guard.remove(&room_id) {
                prev.cancelled.store(true, Ordering::Release);
                for h in prev.abort_tasks {
                    h.abort();
                }
            }
        }

        let room_id_str = room_id.to_string();

        // Synchronously clear the UI for this room (same as subscribe_room).
        {
            let guard = handler.lock();
            let empty: Vec<TimelineEvent> = Vec::new();
            guard.on_timeline_reset(&room_id_str, &empty);
        }

        let cancelled = Arc::new(AtomicBool::new(false));
        let (abort, fetch_abort) = Self::spawn_timeline_tasks(
            &timeline,
            &room,
            room_id_str,
            &handler,
            &client,
            &self.rt,
            self.in_flight_ctx(),
            TimelineChannel::Room,
            Arc::clone(&cancelled),
            self.search_index_ctx(),
            self.media_ctx(),
            self.visibility_flags(),
            Arc::clone(&self.thread_chip_overrides),
            false,
        );

        let mut abort_tasks = vec![abort, fetch_abort];
        abort_tasks.push(super::identity::spawn_identity_watcher(
            &room,
            room_id.to_string(),
            &handler,
            &self.rt,
            Arc::clone(&cancelled),
        ));
        self.timelines.write().insert(
            room_id,
            TimelineHandle {
                timeline,
                abort_tasks,
                is_focused: true,
                cancelled,
                unhandled_generation,
            },
        );

        ok("")
    }

    #[cfg(test)]
    pub fn subscribe_room_at(&self, _room_id: &str, _focus_event_id: &str) -> OpResult {
        err("not logged in")
    }
}

#[cfg(test)]
mod unhandled_filter_tests {
    use super::extra_unhandled_type_ok;

    #[test]
    fn aggregations_and_redactions_stay_hidden() {
        for t in [
            "m.reaction",
            "m.room.redaction",
            "m.poll.response",
            "m.poll.end",
            "m.beacon",
            "m.rtc.decline",
        ] {
            assert!(!extra_unhandled_type_ok(t), "{t}");
        }
    }

    #[test]
    fn custom_events_are_allowed() {
        for t in [
            "com.example.ping",
            "m.room.topic",
            "m.key.verification.done",
        ] {
            assert!(extra_unhandled_type_ok(t), "{t}");
        }
    }
}

#[cfg(test)]
mod visibility_mirror_tests {
    use super::{visible_index_of, visible_len};

    #[test]
    fn visible_len_counts_only_visible_slots() {
        assert_eq!(visible_len(&[]), 0);
        assert_eq!(visible_len(&[false, false]), 0);
        assert_eq!(visible_len(&[true, false, true, true]), 3);
    }

    #[test]
    fn visible_index_of_out_of_range_clamps_to_total_visible() {
        let mirror = [true, false, true];
        assert_eq!(visible_index_of(&mirror, 3), 2);
        assert_eq!(visible_index_of(&mirror, 4), 2);
        assert_eq!(visible_index_of(&mirror, usize::MAX), 2);
        assert_eq!(visible_index_of(&mirror, usize::MAX), visible_len(&mirror));
    }

    #[test]
    fn visible_index_of_is_zero_when_nothing_before_is_visible() {
        let mirror = [false, false, true];
        assert_eq!(visible_index_of(&mirror, 0), 0);
        assert_eq!(visible_index_of(&mirror, 2), 0);
        assert_eq!(visible_index_of(&mirror, 3), 1);
    }

    #[test]
    fn visible_index_of_tracks_an_insert_into_the_mirror() {
        // Mirrors what collect_timeline_ops does: compute the visible index,
        // then insert the new slot. The next lookup must see the shifted slot.
        let mut mirror = vec![true, false, true];
        let idx = visible_index_of(&mirror, 2);
        assert_eq!(idx, 1);
        mirror.insert(2, true);
        assert_eq!(visible_index_of(&mirror, 2), 1);
        assert_eq!(visible_index_of(&mirror, 3), 2);
        assert_eq!(visible_len(&mirror), 3);
    }
}

#[cfg(test)]
mod prewarm_chunk_tests {
    use super::events_before_first_gap;
    use matrix_sdk::linked_chunk::{ChunkIdentifier, ChunkMetadata};

    fn chunk(id: u64, prev: Option<u64>, next: Option<u64>, n: usize) -> ChunkMetadata {
        ChunkMetadata {
            num_items: n,
            previous: prev.map(ChunkIdentifier::new),
            identifier: ChunkIdentifier::new(id),
            next: next.map(ChunkIdentifier::new),
        }
    }

    #[test]
    fn empty_store_has_no_events() {
        assert_eq!(events_before_first_gap(&[]), 0);
    }

    #[test]
    fn single_chunk_counts_its_items() {
        assert_eq!(events_before_first_gap(&[chunk(0, None, None, 7)]), 7);
    }

    #[test]
    fn items_chunks_are_summed_to_the_oldest() {
        let c = [chunk(0, None, Some(1), 20), chunk(1, Some(0), None, 1)];
        assert_eq!(events_before_first_gap(&c), 21);
    }

    #[test]
    fn gap_at_the_tail_yields_zero() {
        let c = [chunk(0, None, Some(1), 20), chunk(1, Some(0), None, 0)];
        assert_eq!(events_before_first_gap(&c), 0);
    }

    #[test]
    fn walk_stops_at_a_gap_in_the_middle() {
        let c = [
            chunk(0, None, Some(1), 50),
            chunk(1, Some(0), Some(2), 0),
            chunk(2, Some(1), Some(3), 4),
            chunk(3, Some(2), None, 3),
        ];
        assert_eq!(events_before_first_gap(&c), 7);
    }

    #[test]
    fn input_order_does_not_matter() {
        let c = [
            chunk(2, Some(1), Some(3), 4),
            chunk(0, None, Some(1), 50),
            chunk(3, Some(2), None, 3),
            chunk(1, Some(0), Some(2), 0),
        ];
        assert_eq!(events_before_first_gap(&c), 7);
    }

    #[test]
    fn cyclic_links_terminate() {
        let c = [chunk(0, Some(1), None, 2), chunk(1, Some(0), Some(0), 3)];
        assert_eq!(events_before_first_gap(&c), 5);
    }
}
