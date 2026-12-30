//! Message and media sending: text, replies, threads, reactions, edits,
//! redactions, read receipts, stickers, images, files, audio/voice, and video.
//!
//! Split out of `client/mod.rs` in the modularization refactor; behavior unchanged.

use crate::ffi::OpResult;

#[cfg(not(test))]
use super::{err, ok, send_both_receipts, send_fully_read, try_op, ClientFfi};

#[cfg(test)]
use super::{err, ok, ClientFfi};

#[cfg(not(test))]
use super::{encode_voice_ogg, parse_room_id, require_room};

#[cfg(not(test))]
use matrix_sdk::ruma::{events::room::message::RoomMessageEventContent, OwnedRoomId};

#[cfg(not(test))]
use matrix_sdk_ui::timeline::TimelineEventItemId;

#[cfg(not(test))]
use super::url_preview_gen::{parse_url_previews_json, set_url_previews};

#[cfg(not(test))]
use std::sync::atomic::Ordering;
#[cfg(not(test))]
use std::sync::Arc;

use super::strip_meta::StripScope;

/// Resolve the `room_id` / `event_id` references in a bot-command invocation's
/// arguments: aliases become room ids and every reference gets a `via` list
/// (the spec routing algorithm for joined rooms, `resolve_route_via` otherwise).
/// The rewrite itself is the pure `bot_commands::resolve_reference_arguments`;
/// this only performs the lookups it needs.
#[cfg(not(test))]
async fn resolve_bot_command_references(
    client: &matrix_sdk::Client,
    arguments: &mut serde_json::Value,
) -> Result<(), String> {
    use matrix_sdk::ruma::{RoomAliasId, RoomId, RoomOrAliasId};
    use std::collections::HashMap;

    let mut aliases: HashMap<String, Result<(String, Vec<String>), String>> = HashMap::new();
    for a in crate::bot_commands::reference_aliases(arguments) {
        if aliases.contains_key(&a) {
            continue;
        }
        let looked_up = match RoomAliasId::parse(&a) {
            Err(e) => Err(format!("Invalid room alias {a}: {e}")),
            Ok(alias) => client
                .resolve_room_alias(&alias)
                .await
                .map(|r| {
                    (
                        r.room_id.to_string(),
                        r.servers.iter().map(|s| s.to_string()).collect(),
                    )
                })
                .map_err(|e| format!("Could not resolve room alias {a}: {e}")),
        };
        aliases.insert(a, looked_up);
    }
    let mut lookup_alias = |a: &str| {
        aliases
            .get(a)
            .cloned()
            .unwrap_or_else(|| Err(format!("Could not resolve room alias {a}")))
    };

    // Dry run to learn which rooms still need a `via` once aliases resolve.
    let mut needed: Vec<String> = Vec::new();
    let mut probe = arguments.clone();
    crate::bot_commands::resolve_reference_arguments(&mut probe, &mut lookup_alias, &mut |r| {
        if !needed.iter().any(|n| n == r) {
            needed.push(r.to_owned());
        }
        Vec::new()
    })?;

    let mut routes: HashMap<String, Vec<String>> = HashMap::new();
    for rid in needed {
        let Ok(id) = RoomId::parse(&rid) else {
            continue;
        };
        let servers = match client.get_room(&id) {
            Some(room) if room.state() == matrix_sdk::RoomState::Joined => {
                room.route().await.unwrap_or_default()
            }
            _ => {
                let target: &RoomOrAliasId = (&*id).into();
                super::room_list::resolve_route_via(client, target, Vec::new()).await
            }
        };
        routes.insert(rid, servers.iter().map(|s| s.to_string()).collect());
    }

    crate::bot_commands::resolve_reference_arguments(arguments, &mut lookup_alias, &mut |r| {
        routes.get(r).cloned().unwrap_or_default()
    })
}

#[cfg(not(test))]
fn begin_upload_progress(
    handler: &Option<Arc<parking_lot::Mutex<super::SendHandler>>>,
    request_id: u64,
    expected_total: usize,
) -> (
    eyeball::SharedObservable<matrix_sdk::TransmissionProgress>,
    tokio::task::JoinHandle<()>,
) {
    let progress: eyeball::SharedObservable<matrix_sdk::TransmissionProgress> =
        eyeball::SharedObservable::default();
    let mut subscriber = progress.subscribe();
    let handler = handler.clone();

    if request_id != 0 {
        if let Some(h) = &handler {
            h.lock()
                .0
                .on_upload_progress(request_id, 0, expected_total as u64);
        }
    }

    let watcher = tokio::spawn(async move {
        while let Some(p) = subscriber.next().await {
            if request_id == 0 || p.total == 0 {
                continue;
            }
            if let Some(h) = &handler {
                // The SDK aggregates an optional video thumbnail (and, for
                // encrypted rooms, framing overhead) into this observable.
                // Clamp both values to the selected payload size so those
                // secondary bytes never expand the taskbar denominator.
                let total = if expected_total == 0 {
                    p.total
                } else {
                    expected_total
                };
                let current = p.current.min(total);
                h.lock()
                    .0
                    .on_upload_progress(request_id, current as u64, total as u64);
            }
        }
    });
    (progress, watcher)
}

// ---------------------------------------------------------------------------
// Free helpers (shared by the send methods below and called from tests in
// `mod.rs`).
// ---------------------------------------------------------------------------

/// `bytes` with the privacy-sensitive metadata of photo formats removed; the
/// original is returned untouched when there is nothing to remove or the file
/// cannot be confidently parsed (the C++ send policy refuses unstrippable
/// images before they get here). `scope` decides how much may be rewritten, see
/// [`StripScope`].
pub(crate) fn strip_owned(bytes: Vec<u8>, mime_type: &str, scope: StripScope) -> Vec<u8> {
    match super::strip_meta::strip_for_upload(&bytes, mime_type, scope) {
        std::borrow::Cow::Owned(v) => v,
        std::borrow::Cow::Borrowed(_) => bytes,
    }
}

/// Metadata-stripped bytes for one gallery item. An "image" item is a picture
/// the user meant to share as such (full stripper); a "file" item only loses
/// metadata if it is a photo container; audio and video are stripped separately
/// by [`strip_av_owned`] (they can be refused).
/// Content-based, so the declared mime is only a fallback hint.
pub(crate) fn strip_gallery_item_bytes(
    kind: &str,
    bytes: Vec<u8>,
    mime_type: &str,
) -> Result<Vec<u8>, String> {
    match kind {
        "image" => Ok(strip_owned(bytes, mime_type, StripScope::Image)),
        "file" => strip_file_owned(bytes, mime_type),
        _ => Ok(bytes),
    }
}

/// `bytes` of a file upload: a photo loses its metadata, and is refused when
/// that can't be done (the file path has no earlier check, unlike images);
/// anything else is sent byte-identical.
fn strip_file_owned(bytes: Vec<u8>, mime_type: &str) -> Result<Vec<u8>, String> {
    let stripped = super::strip_meta::strip_file(&bytes, mime_type)
        .ok_or_else(|| "metadata can't be removed from this file".to_owned())?;
    Ok(match stripped {
        std::borrow::Cow::Owned(v) => v,
        std::borrow::Cow::Borrowed(_) => bytes,
    })
}

/// `bytes` of an audio or video upload with its tags, GPS atoms and comments
/// removed. Err when the container can't be verifiably stripped: the original
/// is never uploaded in its place.
pub(crate) fn strip_av_owned(bytes: Vec<u8>) -> Result<Vec<u8>, String> {
    match super::strip_av::strip_av_for_upload(&bytes) {
        Some(std::borrow::Cow::Owned(v)) => Ok(v),
        Some(std::borrow::Cow::Borrowed(_)) => Ok(bytes),
        None => Err("metadata can't be removed from this file".to_owned()),
    }
}

/// Turn a media caption and its optional HTML into the caption content
/// matrix-sdk attaches to a media event, plus the intentional `m.mentions`
/// derived from the HTML (see [`derive_mentions`]). `None` when `caption` is
/// empty: no caption is sent, whatever `formatted_caption` holds. An empty
/// `formatted_caption` (or one that is empty once `derive_mentions` has run)
/// gives a plain caption.
pub(crate) fn build_caption(
    caption: &str,
    formatted_caption: &str,
) -> Option<(
    matrix_sdk::ruma::events::room::message::TextMessageEventContent,
    Option<matrix_sdk::ruma::events::Mentions>,
)> {
    use matrix_sdk::ruma::events::room::message::TextMessageEventContent;
    if caption.is_empty() {
        return None;
    }
    let (mentions, html) = derive_mentions(formatted_caption);
    let content = if html.is_empty() {
        TextMessageEventContent::plain(caption)
    } else {
        TextMessageEventContent::html(caption, html)
    };
    Some((content, mentions))
}

/// Add the HTML caption fields (`format`, `formatted_body`, `m.mentions`) to a
/// hand-built media `content` object. Does nothing when `caption` is empty or
/// `formatted_caption` has no HTML, so a plain caption stays `body` only.
pub(crate) fn apply_caption_html(
    content: &mut serde_json::Value,
    caption: &str,
    formatted_caption: &str,
) {
    let Some((caption_content, mentions)) = build_caption(caption, formatted_caption) else {
        return;
    };
    let Some(formatted) = caption_content.formatted else {
        return;
    };
    content["format"] = serde_json::json!("org.matrix.custom.html");
    content["formatted_body"] = serde_json::json!(formatted.body);
    if let Some(m) = mentions {
        if let Ok(v) = serde_json::to_value(m) {
            content["m.mentions"] = v;
        }
    }
}

/// Build the raw `m.room.message` content object for an animated image
/// (GIF/WebP). Carries the MSC4230 `org.matrix.msc4230.is_animated` flag and
/// the `fi.mau.gif` vendor hint so capable clients autoplay/loop the
/// animation. `body` is the caption when one is supplied, otherwise the
/// filename; the dedicated MSC2530 `filename` field is only added when a
/// caption is present (matching the rest of the send path). `width`/`height`
/// of 0 are omitted from `info`. A non-empty `reply_event_id` adds an
/// `m.in_reply_to` relation. When `thread_root` is non-empty the relation is
/// emitted as a full MSC3440 `m.thread` block instead of a bare
/// `m.in_reply_to`. A non-empty `caption` with HTML in `formatted_caption`
/// also carries `format`/`formatted_body` and the derived `m.mentions`.
pub(crate) fn build_animated_image_content(
    media: super::gif::GifMedia,
    filename: &str,
    caption: &str,
    formatted_caption: &str,
    mime_type: &str,
    width: u32,
    height: u32,
    size: usize,
    reply_event_id: &str,
    thread_root: &str,
) -> serde_json::Value {
    use super::gif::GifMedia;
    let body = if caption.is_empty() {
        filename
    } else {
        caption
    };
    let mut info = serde_json::json!({
        "mimetype": mime_type,
        "size": size,
        "fi.mau.gif": true,
    });
    if width != 0 {
        info["w"] = serde_json::json!(width);
    }
    if height != 0 {
        info["h"] = serde_json::json!(height);
    }
    let mut content = serde_json::json!({
        "msgtype": "m.image",
        "body": body,
        "info": info,
        "org.matrix.msc4230.is_animated": true,
    });
    // Plaintext rooms carry an `mxc://` URL; encrypted rooms carry a serialized
    // EncryptedFile `file` block (mirrors build_gif_video_content).
    match media {
        GifMedia::Plain(mxc) => content["url"] = serde_json::json!(mxc),
        GifMedia::Encrypted(file) => content["file"] = file,
    }
    if !caption.is_empty() {
        content["filename"] = serde_json::json!(filename);
        apply_caption_html(&mut content, caption, formatted_caption);
    }
    if !thread_root.is_empty() {
        // MSC3440 thread relation.
        let in_reply_to_id = if reply_event_id.is_empty() {
            thread_root
        } else {
            reply_event_id
        };
        let mut relates = serde_json::json!({
            "rel_type": "m.thread",
            "event_id": thread_root,
            "m.in_reply_to": { "event_id": in_reply_to_id },
        });
        if reply_event_id.is_empty() {
            relates["is_falling_back"] = serde_json::json!(true);
        }
        content["m.relates_to"] = relates;
    } else if !reply_event_id.is_empty() {
        content["m.relates_to"] = serde_json::json!({
            "m.in_reply_to": { "event_id": reply_event_id }
        });
    }
    content
}

/// Synthesize a fallback `body` for an outgoing `m.gallery` (MSC4274) event.
/// `GalleryMessageEventContent.body` is a required field, and per the MSC it
/// doubles as the description non-supporting clients fall back to — so an
/// empty user caption still needs *some* text, not an empty string. The shells
/// pass a localised "Sent N items" as the caption, so this English default is
/// only a safety net.
pub(crate) fn gallery_fallback_body(caption: &str, item_count: usize) -> String {
    if !caption.is_empty() {
        return caption.to_owned();
    }
    if item_count == 1 {
        "Sent 1 item".to_owned()
    } else {
        format!("Sent {item_count} items")
    }
}

/// Compute the optional `Reply` to attach to a media send. Returns `Ok(None)`
/// when neither `reply_event_id` nor `thread_root` is set (no reply needed),
/// `Ok(Some(reply))` with the appropriate `EnforceThread` variant, or
/// `Err(message)` when an event ID fails to parse.
///
/// Semantics:
/// - `thread_root` empty → same as before: reply only when `reply_event_id`
///   is set, and it uses `EnforceThread::Unthreaded`.
/// - `thread_root` non-empty → always attach a reply:
///   `event_id = reply_event_id` (when non-empty) or `thread_root`,
///   `enforce_thread = EnforceThread::Threaded(ReplyWithinThread::Yes/No)`.
pub(super) fn build_media_reply(
    reply_event_id: &str,
    thread_root: &str,
) -> Result<Option<matrix_sdk::room::reply::Reply>, String> {
    use matrix_sdk::room::reply::{EnforceThread, Reply};
    use matrix_sdk::ruma::events::room::message::{AddMentions, ReplyWithinThread};
    if thread_root.is_empty() {
        if reply_event_id.is_empty() {
            return Ok(None);
        }
        let id = reply_event_id
            .parse()
            .map_err(|e| format!("invalid reply event id: {e}"))?;
        return Ok(Some(Reply {
            event_id: id,
            enforce_thread: EnforceThread::Unthreaded,
            add_mentions: AddMentions::Yes,
        }));
    }
    // Only a real reply mentions its author; the thread fallback doesn't.
    let (target, within, add_mentions) = if reply_event_id.is_empty() {
        (thread_root, ReplyWithinThread::No, AddMentions::No)
    } else {
        (reply_event_id, ReplyWithinThread::Yes, AddMentions::Yes)
    };
    let id = target
        .parse()
        .map_err(|e| format!("invalid reply event id: {e}"))?;
    Ok(Some(Reply {
        event_id: id,
        enforce_thread: EnforceThread::Threaded(within),
        add_mentions,
    }))
}

/// Build the `AttachmentConfig` shared by every `send_image`/`send_file`/
/// `send_audio`/`send_video` path (and their `_async` twins). Wires the
/// per-type `AttachmentInfo`, an optional video `Thumbnail`, the MSC2530
/// caption (only when non-empty, HTML and `m.mentions` from
/// `formatted_caption` when given), and the `m.in_reply_to` / `m.thread`
/// relation resolved by `build_media_reply`. The only per-type input is
/// `info` (and `thumbnail`, video-only); everything else is identical across
/// the eight methods.
#[cfg(not(test))]
pub(super) fn build_attachment_config(
    info: matrix_sdk::attachment::AttachmentInfo,
    thumbnail: Option<matrix_sdk::attachment::Thumbnail>,
    caption: &str,
    formatted_caption: &str,
    reply_event_id: &str,
    thread_root: &str,
) -> Result<matrix_sdk::attachment::AttachmentConfig, String> {
    use matrix_sdk::attachment::AttachmentConfig;

    let mut config = AttachmentConfig::new().info(info);
    if let Some(thumb) = thumbnail {
        config = config.thumbnail(Some(thumb));
    }
    if let Some((caption_content, mentions)) = build_caption(caption, formatted_caption) {
        config = config.caption(Some(caption_content)).mentions(mentions);
    }
    if let Some(reply) = build_media_reply(reply_event_id, thread_root)? {
        config = config.reply(Some(reply));
    }
    Ok(config)
}

/// Shared send core for the media-send paths: upload `bytes` and post the
/// attachment built into `config`. Returns the error as a `String` so both
/// the blocking (`OpResult`) and async (`deliver`) callers can shape the
/// result however they need. This is the awaitable body the sync and async
/// twins share — the sync caller drives it with `block_on`, the async caller
/// awaits it inside its spawned task.
#[cfg(not(test))]
pub(super) async fn do_send_attachment(
    room: matrix_sdk::Room,
    filename: String,
    mime: mime::Mime,
    bytes: Vec<u8>,
    config: matrix_sdk::attachment::AttachmentConfig,
) -> Result<(), String> {
    room.send_attachment(filename, &mime, bytes, config)
        .await
        .map(|_| ())
        .map_err(|e| e.to_string())
}

#[cfg(not(test))]
async fn do_send_attachment_with_progress(
    room: matrix_sdk::Room,
    filename: String,
    mime: mime::Mime,
    bytes: Vec<u8>,
    config: matrix_sdk::attachment::AttachmentConfig,
    handler: &Option<Arc<parking_lot::Mutex<super::SendHandler>>>,
    request_id: u64,
) -> Result<(), String> {
    let expected_total = bytes.len();
    let (progress, watcher) = begin_upload_progress(handler, request_id, expected_total);
    let result = room
        .send_attachment(filename, &mime, bytes, config)
        .with_send_progress_observable(progress.clone())
        .await
        .map(|_| ())
        .map_err(|e| e.to_string());
    drop(progress);
    watcher.abort();
    result
}

/// Strip the `https://matrix.to/#/` (or `http://`) prefix from an href and
/// return the permalink target (e.g. `@user:server` or `@room`). Trailing
/// query/fragment params (`?via=…`) are dropped. Returns `None` for non
/// matrix.to links.
pub(super) fn matrix_to_target(href: &str) -> Option<&str> {
    for prefix in ["https://matrix.to/#/", "http://matrix.to/#/"] {
        if let Some(rest) = href.strip_prefix(prefix) {
            return Some(rest.split('?').next().unwrap_or(rest));
        }
    }
    None
}

/// Find the next `<a` opening-tag start (the tag name must be exactly `a`,
/// i.e. followed by whitespace or `>` — not `<abbr` etc.).
pub(super) fn find_anchor_open(s: &str) -> Option<usize> {
    let b = s.as_bytes();
    let mut i = 0usize;
    while i + 1 < b.len() {
        if b[i] == b'<' && (b[i + 1] == b'a' || b[i + 1] == b'A') {
            match b.get(i + 2).copied() {
                Some(c) if c == b' ' || c == b'\t' || c == b'\n' || c == b'\r' || c == b'>' => {
                    return Some(i)
                }
                _ => {}
            }
        }
        i += 1;
    }
    None
}

/// Extract the `href` attribute value from an `<a …>` opening tag.
pub(super) fn extract_href(open_tag: &str) -> Option<String> {
    let idx = open_tag.find("href=")?;
    let after = &open_tag[idx + 5..];
    let q = after.chars().next()?;
    if q == '"' || q == '\'' {
        let end = after[1..].find(q)?;
        Some(after[1..1 + end].to_string())
    } else {
        let end = after.find([' ', '>', '\t']).unwrap_or(after.len());
        Some(after[..end].to_string())
    }
}

/// Derive the intentional `m.mentions` (MSC3952 / spec §user-and-room-mentions)
/// from an outgoing HTML `formatted_body`, and return the (possibly rewritten)
/// HTML.
///
/// - `matrix.to/#/@user:server` anchors contribute their user id to
///   `mentions.user_ids` and are kept verbatim.
/// - The `@room` sentinel anchor (`matrix.to/#/@room`, no domain) sets
///   `mentions.room = true` AND is rewritten to its plain inner text, so
///   receivers get spec-standard `@room` output rather than a bogus link.
///
/// This runs on HTML *we* generated (lowercase tags), so anchor matching is
/// case-sensitive on the closing `</a>`.
pub(crate) fn derive_mentions(
    formatted_body: &str,
) -> (Option<matrix_sdk::ruma::events::Mentions>, String) {
    use matrix_sdk::ruma::UserId;
    use std::collections::BTreeSet;

    let mut user_ids: BTreeSet<matrix_sdk::ruma::OwnedUserId> = BTreeSet::new();
    let mut room = false;
    let mut out = String::with_capacity(formatted_body.len());
    let mut rest = formatted_body;

    while let Some(start) = find_anchor_open(rest) {
        out.push_str(&rest[..start]);
        let after = &rest[start..];
        let Some(gt) = after.find('>') else {
            out.push_str(after);
            return (finish(user_ids, room), out);
        };
        let open_tag = &after[..=gt];
        let inner_and_rest = &after[gt + 1..];
        let Some(close_rel) = inner_and_rest.find("</a>") else {
            // Malformed (no closing tag): keep the open tag, continue scanning.
            out.push_str(open_tag);
            rest = inner_and_rest;
            continue;
        };
        let inner = &inner_and_rest[..close_rel];
        if find_anchor_open(inner).is_some() {
            // Another anchor opens before this one closes: the `</a>` found
            // belongs to that inner anchor, so this one is unclosed.
            out.push_str(open_tag);
            rest = inner_and_rest;
            continue;
        }
        let after_close = &inner_and_rest[close_rel + "</a>".len()..];

        match extract_href(open_tag).as_deref().and_then(matrix_to_target) {
            Some("@room") => {
                room = true;
                out.push_str(inner); // strip the sentinel anchor
            }
            Some(target) => {
                // The composer percent-encodes `?`, `#`, `%` and spaces.
                if let Ok(uid) = UserId::parse(crate::matrix_uri::percent_decode(target)) {
                    user_ids.insert(uid);
                }
                out.push_str(open_tag);
                out.push_str(inner);
                out.push_str("</a>");
            }
            None => {
                out.push_str(open_tag);
                out.push_str(inner);
                out.push_str("</a>");
            }
        }
        rest = after_close;
    }
    out.push_str(rest);
    (finish(user_ids, room), out)
}

/// Whom a reply to `event_id` should mention: its sender, unless that is us.
///
/// Bounded: an event outside the local cache is a network fetch, and an offline
/// or slow reply must still be queued. The event came from the server, so only
/// a user the room already knows as a member is mentioned, never an arbitrary
/// id it names.
#[cfg(not(test))]
async fn reply_author(
    room: &matrix_sdk::Room,
    event_id: &matrix_sdk::ruma::EventId,
    own_id: Option<&matrix_sdk::ruma::UserId>,
) -> Option<matrix_sdk::ruma::OwnedUserId> {
    let author = tokio::time::timeout(
        std::time::Duration::from_secs(2),
        room.event(event_id, None),
    )
    .await
    .ok()
    .and_then(|r| r.ok())
    .and_then(|ev| {
        ev.raw()
            .get_field::<matrix_sdk::ruma::OwnedUserId>("sender")
            .ok()
            .flatten()
    })?;
    if Some(&*author) == own_id {
        return None;
    }
    matches!(room.get_member_no_sync(&author).await, Ok(Some(_))).then_some(author)
}

/// A sticker reply's content with its `m.mentions`: the sticker content type
/// has no field for them.
fn sticker_reply_content(
    content: impl serde::Serialize,
    author: Option<matrix_sdk::ruma::OwnedUserId>,
) -> serde_json::Value {
    let mut value = serde_json::to_value(content).unwrap_or_default();
    if let Some(map) = value.as_object_mut() {
        let users: Vec<_> = author.into_iter().collect();
        let mentions = if users.is_empty() {
            serde_json::json!({})
        } else {
            serde_json::json!({ "user_ids": users })
        };
        map.insert("m.mentions".to_owned(), mentions);
    }
    value
}

/// Queue a reply that is an `m.sticker`, mentioning the author it replies to.
#[cfg(not(test))]
async fn queue_sticker_reply(
    room: &matrix_sdk::Room,
    content: impl serde::Serialize,
    reply_to: &matrix_sdk::ruma::EventId,
) -> Result<(), String> {
    let client = room.client();
    let author = reply_author(room, reply_to, client.user_id()).await;
    let raw = matrix_sdk::ruma::serde::Raw::new(&sticker_reply_content(content, author))
        .map_err(|e| e.to_string())?
        .cast_unchecked();
    room.send_queue()
        .send_raw(raw, "m.sticker".to_owned())
        .await
        .map(drop)
        .map_err(|e| e.to_string())
}

/// Assemble a `Mentions` from collected ids/room flag.
fn finish(
    user_ids: std::collections::BTreeSet<matrix_sdk::ruma::OwnedUserId>,
    room: bool,
) -> Option<matrix_sdk::ruma::events::Mentions> {
    // Sent even when empty: without `m.mentions` recipients fall back to the
    // legacy rules that ping on a display name or "@room" in the text.
    let mut m = matrix_sdk::ruma::events::Mentions::new();
    m.user_ids = user_ids;
    m.room = room;
    Some(m)
}

/// Build an `m.room.message` content carrying an `m.thread` relation, used by
/// the `send_thread_inner` fallback when no thread Timeline is subscribed
/// (the subscribed path goes through `Timeline::send` / `Timeline::send_reply`,
/// which apply the relation themselves). When `in_reply_to` is `Some` the
/// relation is a true threaded reply (`is_falling_back: false`); otherwise it
/// is a plain thread message with the recommended `m.in_reply_to → thread_root`
/// fallback for clients that don't yet implement MSC3440
/// (`is_falling_back: true`).
pub(crate) fn build_thread_message_content(
    body: &str,
    formatted_body: &str,
    thread_root: matrix_sdk::ruma::OwnedEventId,
    in_reply_to: Option<matrix_sdk::ruma::OwnedEventId>,
) -> matrix_sdk::ruma::events::room::message::RoomMessageEventContent {
    use matrix_sdk::ruma::events::relation::Thread;
    use matrix_sdk::ruma::events::room::message::{Relation, RoomMessageEventContent};

    let (mentions, html) = derive_mentions(formatted_body);
    let mut msg = if html.is_empty() {
        RoomMessageEventContent::text_plain(body)
    } else {
        RoomMessageEventContent::text_html(body, &html)
    };
    msg.mentions = mentions;

    let thread = match in_reply_to {
        Some(reply_id) => Thread::reply(thread_root, reply_id),
        None => Thread::plain(thread_root.clone(), thread_root),
    };
    msg.relates_to = Some(Relation::Thread(thread));
    msg
}

// ---------------------------------------------------------------------------
// ClientFfi send methods
// ---------------------------------------------------------------------------

/// A width or height for event info: 0 means unknown, which is left out.
fn dimension(px: u32) -> Option<matrix_sdk::ruma::UInt> {
    (px != 0).then(|| matrix_sdk::ruma::UInt::from(px))
}

impl ClientFfi {
    /// Find the matrix-sdk-ui `Timeline` that currently carries `event_id`
    /// in `room_id`. Searches every subscribed thread Timeline for the room
    /// first (their items aren't visible from the room Timeline because
    /// `hide_threaded_events: true` filters in-thread replies out), then
    /// falls back to the live room Timeline. Returns `None` when no
    /// subscribed Timeline has the event — caller decides what to do (the
    /// thread root will always be found in the room Timeline if subscribed).
    ///
    /// Used by `send_reaction` and `redact_event` because matrix-sdk-ui's
    /// `Timeline::toggle_reaction` / `Timeline::redact` require the target
    /// event to live in *that* Timeline's items vector — they derive
    /// toggle / local-echo state from there.
    #[cfg(not(test))]
    pub(crate) async fn timeline_for_event(
        &self,
        room_id: &matrix_sdk::ruma::OwnedRoomId,
        event_id: &matrix_sdk::ruma::EventId,
    ) -> Option<Arc<matrix_sdk_ui::Timeline>> {
        let candidates: Vec<Arc<matrix_sdk_ui::Timeline>> = {
            let mut out = Vec::new();
            // Thread Timelines for this room first.
            for ((rid, _root), handle) in self.thread_timelines.read().iter() {
                if rid == room_id {
                    out.push(Arc::clone(&handle.timeline));
                }
            }
            // Room Timeline last (fallback for non-threaded events).
            {
                let guard = self.timelines.read();
                if let Some(handle) = guard.get(room_id) {
                    out.push(Arc::clone(&handle.timeline));
                }
            }
            out
        };
        for tl in candidates {
            if tl.item_by_event_id(event_id).await.is_some() {
                return Some(tl);
            }
        }
        None
    }

    /// Shared send path: client lookup, room_id parse, live-timeline routing
    /// with local-echo, and fallback to Room::send for unsubscribed rooms.
    /// `pub(crate)` so other `client::` submodules (e.g. `maps`) can reuse it
    /// for their own `RoomMessageEventContent`-based sends.
    #[cfg(not(test))]
    pub(crate) fn dispatch_room_msg_(
        &self,
        room_id: &str,
        content: RoomMessageEventContent,
    ) -> OpResult {
        self.dispatch_room_content_(room_id, content.into(), "send/message")
    }

    /// Send arbitrary message-like content to a room: through the live
    /// timeline when subscribed (local echo), else straight via `Room::send`.
    #[cfg(not(test))]
    #[cfg_attr(not(debug_assertions), allow(unused_variables))]
    pub(crate) fn dispatch_room_content_(
        &self,
        room_id: &str,
        content: matrix_sdk::ruma::events::AnyMessageLikeEventContent,
        label: &str,
    ) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let room_id = try_op!(parse_room_id(room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            label.to_string(),
        );
        // Use the live timeline if subscribed — local echo fires immediately.
        {
            let maybe_tl = {
                let guard = self.timelines.read();
                guard.get(&room_id).map(|h| h.timeline.clone())
            };
            if let Some(timeline) = maybe_tl {
                return match self.block_on_send(async move { timeline.send(content).await }) {
                    Some(Ok(_)) => ok(""),
                    Some(Err(e)) => err(e.to_string()),
                    None => err("cancelled"),
                };
            }
        }
        // Fallback: no timeline subscribed for this room.
        let room = try_op!(client
            .get_room(&room_id)
            .ok_or_else(|| err("room not found")));
        match self.block_on_send(async move { room.send(content).await }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(not(test))]
    pub fn send_message(
        &self,
        room_id: &str,
        body: &str,
        formatted_body: &str,
        url_previews_json: &str,
    ) -> OpResult {
        let (mentions, html) = derive_mentions(formatted_body);
        let mut content = if html.is_empty() {
            RoomMessageEventContent::text_plain(body)
        } else {
            RoomMessageEventContent::text_html(body, &html)
        };
        content.mentions = mentions;
        set_url_previews(&mut content, parse_url_previews_json(url_previews_json));
        self.dispatch_room_msg_(room_id, content)
    }

    #[cfg(test)]
    pub fn send_message(
        &self,
        _room_id: &str,
        _body: &str,
        _formatted_body: &str,
        _url_previews_json: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Send an `m.emote` (the `/me` slash command). Callers strip the
    /// `/me ` prefix before invoking this.
    #[cfg(not(test))]
    pub fn send_emote(&self, room_id: &str, body: &str, formatted_body: &str) -> OpResult {
        let (mentions, html) = derive_mentions(formatted_body);
        let mut content = if html.is_empty() {
            RoomMessageEventContent::emote_plain(body)
        } else {
            RoomMessageEventContent::emote_html(body, &html)
        };
        content.mentions = mentions;
        self.dispatch_room_msg_(room_id, content)
    }

    #[cfg(test)]
    pub fn send_emote(&self, _room_id: &str, _body: &str, _formatted_body: &str) -> OpResult {
        err("not logged in")
    }

    /// Send an MSC4391 bot command invocation — see the FFI decl's doc
    /// comment in bridge.rs for the full contract. `arguments_json` must
    /// already be schema-conformant (validated client-side before this is
    /// called); this only assembles and sends the event. Unlike
    /// `send_message`, this bypasses the live-timeline local-echo path used
    /// by `dispatch_room_msg_` and sends via `Room::send_raw` directly
    /// (same as the animated-image/sticker raw-content sends elsewhere in
    /// this file) because the extra `m.bot.command`/
    /// `org.matrix.msc4391.command` top-level content keys can't be carried
    /// by ruma's typed `RoomMessageEventContent`.
    #[cfg(not(test))]
    pub fn send_bot_command(
        &self,
        room_id: &str,
        body: &str,
        formatted_body: &str,
        mentioned_user_ids: &Vec<String>,
        command: &str,
        arguments_json: &str,
    ) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));

        let mut arguments: serde_json::Value = match serde_json::from_str(arguments_json) {
            Ok(v) => v,
            Err(e) => return err(format!("invalid arguments JSON: {e}")),
        };

        let (mentions, html) = derive_mentions(formatted_body);
        let mut mention_ids: Vec<String> = mentioned_user_ids.to_vec();
        let mut mention_room = false;
        if let Some(m) = &mentions {
            for uid in &m.user_ids {
                let s = uid.to_string();
                if !mention_ids.contains(&s) {
                    mention_ids.push(s);
                }
            }
            mention_room = m.room;
        }
        let formatted = (!html.is_empty()).then_some(html.as_str());

        let formatted = formatted.map(str::to_owned);
        let body = body.to_owned();
        let command = command.to_owned();

        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/bot_command".to_string(),
        );
        match self.block_on_send(async move {
            if let Err(e) = resolve_bot_command_references(&client, &mut arguments).await {
                return Err(e);
            }
            let content = crate::bot_commands::build_invocation_content(
                &body,
                formatted.as_deref(),
                &mention_ids,
                mention_room,
                &command,
                arguments,
            );
            room.send_raw("m.room.message", content)
                .await
                .map(|_| ())
                .map_err(|e| e.to_string())
        }) {
            Some(Ok(())) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_bot_command(
        &self,
        _room_id: &str,
        _body: &str,
        _formatted_body: &str,
        _mentioned_user_ids: &Vec<String>,
        _command: &str,
        _arguments_json: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// The timeline with the local echo `txn_id`: a thread's, which the room
    /// timeline hides, or else the room's.
    #[cfg(not(test))]
    fn timeline_holding(
        &self,
        room_id: &OwnedRoomId,
        txn_id: &matrix_sdk::ruma::TransactionId,
    ) -> Option<Arc<matrix_sdk_ui::Timeline>> {
        let threads: Vec<_> = self
            .thread_timelines
            .read()
            .iter()
            .filter(|((rid, _), _)| rid == room_id)
            .map(|(_, h)| Arc::clone(&h.timeline))
            .collect();
        let in_thread = self.rt.block_on(async {
            for timeline in threads {
                let holds = timeline.items().await.iter().any(|it| {
                    it.as_event()
                        .is_some_and(|ev| ev.transaction_id() == Some(txn_id))
                });
                if holds {
                    return Some(timeline);
                }
            }
            None
        });
        in_thread.or_else(|| {
            self.timelines
                .read()
                .get(room_id)
                .map(|h| Arc::clone(&h.timeline))
        })
    }

    #[cfg(not(test))]
    pub fn retry_send(&self, room_id: &str, txn_id: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (parsed_room_id, room) = try_op!(require_room(&client, room_id));
        if !txn_id.is_empty() {
            let txn_id: matrix_sdk::ruma::OwnedTransactionId = txn_id.into();
            if let Some(timeline) = self.timeline_holding(&parsed_room_id, &txn_id) {
                let unwedged = self.rt.block_on(async move {
                    let items = timeline.items().await;
                    let handle = items.iter().find_map(|it| {
                        let ev = it.as_event()?;
                        (ev.transaction_id() == Some(&*txn_id))
                            .then(|| ev.local_echo_send_handle())
                            .flatten()
                    });
                    match handle {
                        Some(h) => h.unwedge().await.map_err(|e| e.to_string()),
                        None => Ok(()),
                    }
                });
                if let Err(e) = unwedged {
                    // Still re-enable the queue: the room's other pending
                    // messages shouldn't stay stuck on this one's failure.
                    room.send_queue().set_enabled(true);
                    return err(e);
                }
            }
        }
        room.send_queue().set_enabled(true);
        ok("")
    }

    #[cfg(test)]
    pub fn retry_send(&self, _room_id: &str, _txn_id: &str) -> OpResult {
        ok("")
    }

    #[cfg(not(test))]
    pub fn abort_send(&self, room_id: &str, txn_id: &str) -> OpResult {
        let room_id = try_op!(parse_room_id(room_id));
        let txn_id: matrix_sdk::ruma::OwnedTransactionId = txn_id.into();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/abort".to_string(),
        );
        let Some(timeline) = self.timeline_holding(&room_id, &txn_id) else {
            return err("no timeline for room");
        };
        let item_id = TimelineEventItemId::TransactionId(txn_id);
        match self.block_on_send(async move { timeline.redact(&item_id, None).await }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn abort_send(&self, _room_id: &str, _txn_id: &str) -> OpResult {
        ok("")
    }

    /// Send a typing notice to `room_id`. Fire-and-forget; errors are swallowed.
    #[cfg(not(test))]
    pub fn send_typing_notice(&self, room_id: &str, typing: bool) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let room_id: OwnedRoomId = match room_id.parse() {
            Ok(id) => id,
            Err(_) => return,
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
                "send/typing".to_string(),
            );
            let Some(room) = client.get_room(&room_id) else {
                return;
            };
            let _ = room.typing_notice(typing).await;
        });
    }

    #[cfg(test)]
    pub fn send_typing_notice(&self, _room_id: &str, _typing: bool) {}

    /// Send `body` as an `m.text` reply to `event_id` in `room_id`. Builds the
    /// `m.in_reply_to` relation and queues it on the room's send queue. Does not
    /// require `subscribe_room`. Does not add the plain-text fallback body (Tesseract
    /// renders its own quote block).
    #[cfg(not(test))]
    pub fn send_reply(
        &self,
        room_id: &str,
        event_id: &str,
        body: &str,
        formatted_body: &str,
        url_previews_json: &str,
    ) -> OpResult {
        use matrix_sdk::ruma::events::relation::{InReplyTo, Reply};
        use matrix_sdk::ruma::events::room::message::Relation;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/reply".to_string(),
        );
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };
        let (mentions, html) = derive_mentions(formatted_body);
        let mut content = if html.is_empty() {
            RoomMessageEventContent::text_plain(body)
        } else {
            RoomMessageEventContent::text_html(body, &html)
        };
        content.mentions = mentions;
        content.relates_to = Some(Relation::Reply(Reply::new(InReplyTo::new(
            event_id.clone(),
        ))));
        set_url_previews(&mut content, parse_url_previews_json(url_previews_json));
        let own_id = client.user_id().map(|u| u.to_owned());
        match self.block_on_send(async move {
            // Mention the author being replied to, as Element does, so the reply
            // notifies them even when the text has no pill.
            let author = reply_author(&room, &event_id, own_id.as_deref()).await;
            if let Some(author) = author {
                content
                    .mentions
                    .get_or_insert_with(matrix_sdk::ruma::events::Mentions::new)
                    .user_ids
                    .insert(author);
            }
            // Through the send queue, like any other message: it shows at once,
            // waits out an outage and can be retried.
            room.send_queue().send(content.into()).await
        }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_reply(
        &self,
        _room_id: &str,
        _event_id: &str,
        _body: &str,
        _formatted_body: &str,
        _url_previews_json: &str,
    ) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn send_thread_message(
        &self,
        room_id: &str,
        thread_root: &str,
        body: &str,
        formatted_body: &str,
        url_previews_json: &str,
    ) -> OpResult {
        self.send_thread_inner(
            room_id,
            thread_root,
            "",
            body,
            formatted_body,
            url_previews_json,
        )
    }

    #[cfg(not(test))]
    pub fn send_thread_reply(
        &self,
        room_id: &str,
        thread_root: &str,
        in_reply_to_event_id: &str,
        body: &str,
        formatted_body: &str,
        url_previews_json: &str,
    ) -> OpResult {
        if in_reply_to_event_id.is_empty() {
            return err("in_reply_to_event_id required");
        }
        self.send_thread_inner(
            room_id,
            thread_root,
            in_reply_to_event_id,
            body,
            formatted_body,
            url_previews_json,
        )
    }

    #[cfg(not(test))]
    fn send_thread_inner(
        &self,
        room_id: &str,
        thread_root: &str,
        in_reply_to: &str,
        body: &str,
        formatted_body: &str,
        url_previews_json: &str,
    ) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let room_id = try_op!(parse_room_id(room_id));
        let root: matrix_sdk::ruma::OwnedEventId = match thread_root.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid thread root id: {e}")),
        };
        if !in_reply_to.is_empty()
            && in_reply_to
                .parse::<matrix_sdk::ruma::OwnedEventId>()
                .is_err()
        {
            return err("invalid in_reply_to id");
        }
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/thread_message".to_string(),
        );
        // When the thread timeline is subscribed, route through it so the
        // local echo arrives via on_thread_inserted immediately:
        // - plain thread send → timeline.send (thread focus auto-tags the relation),
        // - reply within thread → timeline.send_reply (auto-applies
        //   EnforceThread::Threaded(ReplyWithinThread::Yes) on a threaded timeline,
        //   so the event lands with m.relates_to → m.thread + m.in_reply_to and
        //   gets observed by the subscribed timeline).
        let key = (room_id.clone(), root.clone());
        // Clone the timeline Arc out from under the read guard so it is not held
        // across the `block_on` below (that would risk a deadlock).
        let thread_timeline = self
            .thread_timelines
            .read()
            .get(&key)
            .map(|h| h.timeline.clone());
        if let Some(timeline) = thread_timeline {
            let (mentions, html) = derive_mentions(formatted_body);
            let mut msg = if html.is_empty() {
                RoomMessageEventContent::text_plain(body)
            } else {
                RoomMessageEventContent::text_html(body, &html)
            };
            msg.mentions = mentions;
            set_url_previews(&mut msg, parse_url_previews_json(url_previews_json));
            if in_reply_to.is_empty() {
                return match self.block_on_send(async move { timeline.send(msg.into()).await }) {
                    Some(Ok(_)) => ok(""),
                    Some(Err(e)) => err(e.to_string()),
                    None => err("cancelled"),
                };
            }
            let reply_id: matrix_sdk::ruma::OwnedEventId = match in_reply_to.parse() {
                Ok(id) => id,
                Err(e) => return err(format!("invalid in_reply_to id: {e}")),
            };
            return match self
                .block_on_send(async move { timeline.send_reply(msg.into(), reply_id).await })
            {
                Some(Ok(_)) => ok(""),
                Some(Err(e)) => err(e.to_string()),
                None => err("cancelled"),
            };
        }
        // Fallback: no active thread timeline subscription — build the typed
        // RoomMessageEventContent with an m.thread relation and use
        // `Room::send` so matrix-sdk handles the type tag and the local-echo
        // queue. The hand-rolled JSON path used to live here; `Relation::Thread`
        // matches the same wire shape.
        let room = try_op!(client
            .get_room(&room_id)
            .ok_or_else(|| err("room not found")));
        let reply_owned: Option<matrix_sdk::ruma::OwnedEventId> = if in_reply_to.is_empty() {
            None
        } else {
            in_reply_to.parse().ok()
        };
        let mut content = build_thread_message_content(body, formatted_body, root, reply_owned);
        set_url_previews(&mut content, parse_url_previews_json(url_previews_json));
        match self.block_on_send(async move { room.send(content).await }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_thread_message(
        &self,
        _room_id: &str,
        _thread_root: &str,
        _body: &str,
        _formatted_body: &str,
        _url_previews_json: &str,
    ) -> OpResult {
        err("not logged in")
    }

    #[cfg(test)]
    pub fn send_thread_reply(
        &self,
        _room_id: &str,
        _thread_root: &str,
        _in_reply_to_event_id: &str,
        _body: &str,
        _formatted_body: &str,
        _url_previews_json: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Trigger an async fetch of the replied-to event's details for all
    /// timeline items in `room_id` (or, when `thread_root` is non-empty, in
    /// that thread's own subscribed timeline) that reference `event_id` via
    /// `m.in_reply_to`. When the data arrives, the SDK re-emits every
    /// affected item as an `on_message_updated`/`on_thread_updated` callback
    /// so the UI can paint the quote block with the resolved sender name and
    /// body snippet. Requires `subscribe_room` (or `subscribe_thread` when
    /// `thread_root` is given). The call spawns a tokio task and returns
    /// immediately — it never blocks the UI thread.
    #[cfg(not(test))]
    pub fn fetch_reply_details(
        &self,
        room_id: &str,
        thread_root: &str,
        event_id: &str,
    ) -> OpResult {
        let room_id = try_op!(parse_room_id(room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };
        let tl = if thread_root.is_empty() {
            let guard = self.timelines.read();
            let Some(handle) = guard.get(&room_id) else {
                return err("room not subscribed");
            };
            Arc::clone(&handle.timeline)
        } else {
            let root: matrix_sdk::ruma::OwnedEventId = match thread_root.parse() {
                Ok(id) => id,
                Err(e) => return err(format!("invalid thread root id: {e}")),
            };
            let guard = self.thread_timelines.read();
            let Some(handle) = guard.get(&(room_id, root)) else {
                return err("thread not subscribed");
            };
            Arc::clone(&handle.timeline)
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
                "send/fetch_reply_details".to_string(),
            );
            let _ = tl.fetch_details_for_event(&event_id).await;
        });
        ok("")
    }

    #[cfg(test)]
    pub fn fetch_reply_details(&self, _: &str, _: &str, _: &str) -> OpResult {
        err("not logged in")
    }

    /// Upload `bytes` (already encoded as `mime_type`) and send an `m.image`
    /// event. Caption/filename handling follows MSC2530 — see the FFI doc
    /// comment in `bridge.rs`. Returns `OpResult` with `ok=false` for
    /// invalid IDs, unknown rooms, bad mime strings, upload failures, or
    /// send failures. `width`/`height` of 0 are passed through unset.
    /// When `is_animated` is true the image is sent as a raw `m.image`
    /// event carrying the MSC4230 `org.matrix.msc4230.is_animated` flag and
    /// the `fi.mau.gif` vendor hint so animated GIFs/WebPs autoplay
    /// and loop on capable clients (the standard `send_attachment` path
    /// strips these fields).
    #[cfg(not(test))]
    pub fn send_image(
        &self,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        width: u32,
        height: u32,
        is_animated: bool,
        reply_event_id: &str,
        thread_root: &str,
    ) -> OpResult {
        use matrix_sdk::attachment::{AttachmentInfo, BaseImageInfo};
        use matrix_sdk::ruma::UInt;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));
        let mime: mime::Mime = match mime_type.parse() {
            Ok(m) => m,
            Err(e) => return err(format!("invalid mime: {e}")),
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/image".to_string(),
        );
        let bytes = &*super::strip_meta::strip_for_upload(bytes, mime_type, StripScope::Image);

        // Animated GIF/WebP path: `send_attachment` strips the MSC4230
        // `is_animated` flag and the `fi.mau.gif` vendor hint, so we
        // upload the media ourselves and post a raw `m.image` event whose
        // `info` carries those fields. In encrypted rooms we encrypt the bytes
        // (EncryptedFile `file` block) instead of uploading them plaintext —
        // mirrors send_gif_video.
        if is_animated {
            use super::gif::GifMedia;
            let mime_owned = mime.clone();
            let mime_str = mime_type.to_owned();
            let filename = filename.to_owned();
            let caption = caption.to_owned();
            let reply_event_id = reply_event_id.to_owned();
            let thread_root = thread_root.to_owned();
            let size = bytes.len();
            let bytes_owned = bytes.to_vec();
            let result: Option<Result<(), String>> = self.block_on_send(async move {
                let media = if room
                    .latest_encryption_state()
                    .await
                    .map_err(|e| e.to_string())?
                    .is_encrypted()
                {
                    let mut cur = std::io::Cursor::new(bytes_owned);
                    let file = client
                        .upload_encrypted_file(&mut cur)
                        .await
                        .map_err(|e| e.to_string())?;
                    GifMedia::Encrypted(serde_json::to_value(&file).map_err(|e| e.to_string())?)
                } else {
                    let mxc_uri = super::account::upload_bytes(&client, bytes_owned, &mime_owned)
                        .await
                        .map_err(|e| e.to_string())?
                        .to_string();
                    GifMedia::Plain(mxc_uri)
                };
                let content = build_animated_image_content(
                    media,
                    &filename,
                    &caption,
                    "",
                    &mime_str,
                    width,
                    height,
                    size,
                    &reply_event_id,
                    &thread_root,
                );
                room.send_raw("m.room.message", content)
                    .await
                    .map_err(|e| e.to_string())?;
                Ok(())
            });
            return match result {
                Some(Ok(())) => ok(""),
                Some(Err(e)) => err(e),
                None => err("cancelled"),
            };
        }

        let info = AttachmentInfo::Image(BaseImageInfo {
            width: if width != 0 {
                UInt::new(width as u64)
            } else {
                None
            },
            height: if height != 0 {
                UInt::new(height as u64)
            } else {
                None
            },
            size: UInt::new(bytes.len() as u64),
            blurhash: None,
            is_animated: None,
        });
        let config =
            match build_attachment_config(info, None, caption, "", reply_event_id, thread_root) {
                Ok(c) => c,
                Err(e) => return err(e),
            };

        let data = bytes.to_vec();
        let filename = filename.to_owned();

        match self.block_on_send(do_send_attachment(room, filename, mime, data, config)) {
            Some(Ok(())) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_image(
        &self,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _width: u32,
        _height: u32,
        _is_animated: bool,
        _reply_event_id: &str,
        _thread_root: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Upload `bytes` as-is and send an `m.file` event. See the FFI doc
    /// comment in `bridge.rs` for caption/filename framing.
    /// `AttachmentInfo::File` carries `size` so the homeserver includes it in
    /// the `m.file` `info` block. Encryption is handled transparently for E2EE rooms.
    #[cfg(not(test))]
    pub fn send_file(
        &self,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        reply_event_id: &str,
        thread_root: &str,
    ) -> OpResult {
        use matrix_sdk::attachment::{AttachmentInfo, BaseFileInfo};
        use matrix_sdk::ruma::UInt;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));
        let mime: mime::Mime = match mime_type.parse() {
            Ok(m) => m,
            Err(e) => return err(format!("invalid mime: {e}")),
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/file".to_string(),
        );
        let Some(bytes) = super::strip_meta::strip_file(bytes, mime_type) else {
            return err("metadata can't be removed from this file");
        };
        let bytes = &*bytes;

        let info = AttachmentInfo::File(BaseFileInfo {
            size: UInt::new(bytes.len() as u64),
        });
        let config =
            match build_attachment_config(info, None, caption, "", reply_event_id, thread_root) {
                Ok(c) => c,
                Err(e) => return err(e),
            };

        let data = bytes.to_vec();
        let filename = filename.to_owned();

        match self.block_on_send(do_send_attachment(room, filename, mime, data, config)) {
            Some(Ok(())) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_file(
        &self,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _reply_event_id: &str,
        _thread_root: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Upload `bytes` and send a plain `m.audio` event (not MSC3245 voice).
    /// `duration_ms` populates `info.duration`; pass 0 when unknown.
    /// `caption` / `reply_event_id` follow the same MSC2530 / m.in_reply_to
    /// framing as `send_image` and `send_file`.
    #[cfg(not(test))]
    pub fn send_audio(
        &self,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        duration_ms: u64,
        reply_event_id: &str,
        thread_root: &str,
    ) -> OpResult {
        use matrix_sdk::attachment::{AttachmentInfo, BaseAudioInfo};
        use matrix_sdk::ruma::UInt;
        use std::time::Duration;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));
        let mime: mime::Mime = match mime_type.parse() {
            Ok(m) => m,
            Err(e) => return err(format!("invalid mime: {e}")),
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/audio".to_string(),
        );

        let bytes = match strip_av_owned(bytes.to_vec()) {
            Ok(v) => v,
            Err(e) => return err(e),
        };
        let info = AttachmentInfo::Audio(BaseAudioInfo {
            duration: if duration_ms > 0 {
                Some(Duration::from_millis(duration_ms))
            } else {
                None
            },
            size: UInt::new(bytes.len() as u64),
            waveform: None,
        });
        let config =
            match build_attachment_config(info, None, caption, "", reply_event_id, thread_root) {
                Ok(c) => c,
                Err(e) => return err(e),
            };

        let data = bytes;
        let filename = filename.to_owned();

        match self.block_on_send(do_send_attachment(room, filename, mime, data, config)) {
            Some(Ok(())) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_audio(
        &self,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _duration_ms: u64,
        _reply_event_id: &str,
        _thread_root: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Send a video file to `room_id` as an `m.video` event. `width`/`height`
    /// are the video source dimensions; `thumb_bytes` is a JPEG first-frame
    /// thumbnail (empty slice if unavailable); `thumb_width`/`thumb_height`
    /// are its dimensions; `duration_ms` populates `info.duration`. The SDK
    /// uploads the thumbnail as a separate media item and sets
    /// `info.thumbnail_url`. E2EE rooms are handled transparently.
    #[cfg(not(test))]
    pub fn send_video(
        &self,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        width: u32,
        height: u32,
        thumb_bytes: &[u8],
        thumb_width: u32,
        thumb_height: u32,
        duration_ms: u64,
        reply_event_id: &str,
        thread_root: &str,
    ) -> OpResult {
        use matrix_sdk::attachment::{AttachmentInfo, BaseVideoInfo, Thumbnail};
        use matrix_sdk::ruma::UInt;
        use std::time::Duration;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));
        let mime: mime::Mime = match mime_type.parse() {
            Ok(m) => m,
            Err(e) => return err(format!("invalid mime: {e}")),
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/video".to_string(),
        );

        let bytes = match strip_av_owned(bytes.to_vec()) {
            Ok(v) => v,
            Err(e) => return err(e),
        };
        let info = AttachmentInfo::Video(BaseVideoInfo {
            duration: if duration_ms > 0 {
                Some(Duration::from_millis(duration_ms))
            } else {
                None
            },
            height: dimension(height),
            width: dimension(width),
            size: UInt::new(bytes.len() as u64),
            blurhash: None,
        });
        let thumbnail = (!thumb_bytes.is_empty()).then(|| Thumbnail {
            data: thumb_bytes.to_vec(),
            content_type: mime::IMAGE_JPEG,
            height: UInt::new(thumb_height as u64).unwrap_or_default(),
            width: UInt::new(thumb_width as u64).unwrap_or_default(),
            size: UInt::new(thumb_bytes.len() as u64).unwrap_or_default(),
        });
        let config = match build_attachment_config(
            info,
            thumbnail,
            caption,
            "",
            reply_event_id,
            thread_root,
        ) {
            Ok(c) => c,
            Err(e) => return err(e),
        };

        let data = bytes;
        let filename = filename.to_owned();

        match self.block_on_send(do_send_attachment(room, filename, mime, data, config)) {
            Some(Ok(())) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_video(
        &self,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _width: u32,
        _height: u32,
        _thumb_bytes: &[u8],
        _thumb_width: u32,
        _thumb_height: u32,
        _duration_ms: u64,
        _reply_event_id: &str,
        _thread_root: &str,
    ) -> OpResult {
        err("not logged in")
    }

    // ------------------------------------------------------------------
    // Non-blocking async upload variants
    // ------------------------------------------------------------------

    #[cfg(not(test))]
    pub fn send_image_async(
        &self,
        request_id: u64,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        formatted_caption: &str,
        width: u32,
        height: u32,
        is_animated: bool,
        reply_event_id: &str,
        thread_root: &str,
    ) {
        use matrix_sdk::attachment::{AttachmentInfo, BaseImageInfo};
        use matrix_sdk::ruma::UInt;

        let Some(client) = self.client.clone() else {
            // Not logged in: resolve the upload, or its pending entry never clears.
            if let Some(h) = &self.handler {
                h.lock()
                    .on_upload_complete(request_id, false, "not logged in");
            }
            return;
        };
        let handler = self.handler.clone();
        let progress_handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_upload_complete(request_id, ok, msg);
                }
            }
        };

        let room_id_str = room_id.to_owned();
        let bytes = bytes.to_vec();
        let mime_type = mime_type.to_owned();
        let filename = filename.to_owned();
        let caption = caption.to_owned();
        let formatted_caption = formatted_caption.to_owned();
        let reply_event_id = reply_event_id.to_owned();
        let thread_root = thread_root.to_owned();

        let in_flight = self.in_flight_ctx();
        self.rt.spawn(async move {
            let _in_flight = in_flight.guard("upload/image");
            let (_, room) = match require_room(&client, &room_id_str) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e.message);
                    return;
                }
            };
            let mime: mime::Mime = match mime_type.parse() {
                Ok(m) => m,
                Err(e) => {
                    deliver(false, &format!("invalid mime: {e}"));
                    return;
                }
            };
            // The UI sends the original bytes whenever re-encoding would not
            // help (animated images, recompression off, not smaller), so the
            // metadata is removed here, for every branch below.
            let bytes = strip_owned(bytes, &mime_type, StripScope::Image);

            if is_animated {
                use super::gif::GifMedia;
                let mime_owned = mime.clone();
                let size = bytes.len();
                let (progress, watcher) =
                    begin_upload_progress(&progress_handler, request_id, size);
                let result: Result<(), String> = async {
                    let media = if room
                        .latest_encryption_state()
                        .await
                        .map_err(|e| e.to_string())?
                        .is_encrypted()
                    {
                        let mut cur = std::io::Cursor::new(bytes.clone());
                        let file = client
                            .upload_encrypted_file(&mut cur)
                            .with_send_progress_observable(progress.clone())
                            .await
                            .map_err(|e| e.to_string())?;
                        GifMedia::Encrypted(serde_json::to_value(&file).map_err(|e| e.to_string())?)
                    } else {
                        let mxc_uri = client
                            .media()
                            .upload(&mime_owned, bytes.clone(), None)
                            .with_send_progress_observable(progress.clone())
                            .await
                            .map_err(|e| e.to_string())?
                            .content_uri
                            .to_string();
                        GifMedia::Plain(mxc_uri)
                    };
                    let content = build_animated_image_content(
                        media,
                        &filename,
                        &caption,
                        &formatted_caption,
                        &mime_type,
                        width,
                        height,
                        size,
                        &reply_event_id,
                        &thread_root,
                    );
                    room.send_raw("m.room.message", content)
                        .await
                        .map_err(|e| e.to_string())?;
                    Ok(())
                }
                .await;
                drop(progress);
                watcher.abort();
                match result {
                    Ok(()) => deliver(true, ""),
                    Err(e) => deliver(false, &e),
                }
                return;
            }

            let info = AttachmentInfo::Image(BaseImageInfo {
                // 0 means unknown, as the synchronous path maps it.
                width: if width != 0 {
                    UInt::new(width as u64)
                } else {
                    None
                },
                height: if height != 0 {
                    UInt::new(height as u64)
                } else {
                    None
                },
                size: UInt::new(bytes.len() as u64),
                blurhash: None,
                is_animated: None,
            });
            let config = match build_attachment_config(
                info,
                None,
                &caption,
                &formatted_caption,
                &reply_event_id,
                &thread_root,
            ) {
                Ok(c) => c,
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            };
            match do_send_attachment_with_progress(
                room,
                filename,
                mime,
                bytes,
                config,
                &progress_handler,
                request_id,
            )
            .await
            {
                Ok(()) => deliver(true, ""),
                Err(e) => deliver(false, &e),
            }
        });
    }

    #[cfg(test)]
    pub fn send_image_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _formatted_caption: &str,
        _width: u32,
        _height: u32,
        _is_animated: bool,
        _reply_event_id: &str,
        _thread_root: &str,
    ) {
    }

    #[cfg(not(test))]
    pub fn send_file_async(
        &self,
        request_id: u64,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        formatted_caption: &str,
        reply_event_id: &str,
        thread_root: &str,
    ) {
        use matrix_sdk::attachment::{AttachmentInfo, BaseFileInfo};
        use matrix_sdk::ruma::UInt;

        let Some(client) = self.client.clone() else {
            // Not logged in: resolve the upload, or its pending entry never clears.
            if let Some(h) = &self.handler {
                h.lock()
                    .on_upload_complete(request_id, false, "not logged in");
            }
            return;
        };
        let handler = self.handler.clone();
        let progress_handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_upload_complete(request_id, ok, msg);
                }
            }
        };

        let room_id_str = room_id.to_owned();
        let bytes = bytes.to_vec();
        let mime_type = mime_type.to_owned();
        let filename = filename.to_owned();
        let caption = caption.to_owned();
        let formatted_caption = formatted_caption.to_owned();
        let reply_event_id = reply_event_id.to_owned();
        let thread_root = thread_root.to_owned();

        let in_flight = self.in_flight_ctx();
        self.rt.spawn(async move {
            let _in_flight = in_flight.guard("upload/file");
            let (_, room) = match require_room(&client, &room_id_str) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e.message);
                    return;
                }
            };
            let mime: mime::Mime = match mime_type.parse() {
                Ok(m) => m,
                Err(e) => {
                    deliver(false, &format!("invalid mime: {e}"));
                    return;
                }
            };
            // A photo sent as a file must not keep its EXIF/GPS; anything that
            // is not a photo container is sent byte-identical.
            let bytes = match strip_file_owned(bytes, &mime_type) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            };
            let info = AttachmentInfo::File(BaseFileInfo {
                size: UInt::new(bytes.len() as u64),
            });
            let config = match build_attachment_config(
                info,
                None,
                &caption,
                &formatted_caption,
                &reply_event_id,
                &thread_root,
            ) {
                Ok(c) => c,
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            };
            match do_send_attachment_with_progress(
                room,
                filename,
                mime,
                bytes,
                config,
                &progress_handler,
                request_id,
            )
            .await
            {
                Ok(()) => deliver(true, ""),
                Err(e) => deliver(false, &e),
            }
        });
    }

    #[cfg(test)]
    pub fn send_file_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _formatted_caption: &str,
        _reply_event_id: &str,
        _thread_root: &str,
    ) {
    }

    #[cfg(not(test))]
    pub fn send_audio_async(
        &self,
        request_id: u64,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        formatted_caption: &str,
        duration_ms: u64,
        reply_event_id: &str,
        thread_root: &str,
    ) {
        use matrix_sdk::attachment::{AttachmentInfo, BaseAudioInfo};
        use matrix_sdk::ruma::UInt;
        use std::time::Duration;

        let Some(client) = self.client.clone() else {
            // Not logged in: resolve the upload, or its pending entry never clears.
            if let Some(h) = &self.handler {
                h.lock()
                    .on_upload_complete(request_id, false, "not logged in");
            }
            return;
        };
        let handler = self.handler.clone();
        let progress_handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_upload_complete(request_id, ok, msg);
                }
            }
        };

        let room_id_str = room_id.to_owned();
        let bytes = bytes.to_vec();
        let mime_type = mime_type.to_owned();
        let filename = filename.to_owned();
        let caption = caption.to_owned();
        let formatted_caption = formatted_caption.to_owned();
        let reply_event_id = reply_event_id.to_owned();
        let thread_root = thread_root.to_owned();

        let in_flight = self.in_flight_ctx();
        self.rt.spawn(async move {
            let _in_flight = in_flight.guard("upload/audio");
            let (_, room) = match require_room(&client, &room_id_str) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e.message);
                    return;
                }
            };
            let mime: mime::Mime = match mime_type.parse() {
                Ok(m) => m,
                Err(e) => {
                    deliver(false, &format!("invalid mime: {e}"));
                    return;
                }
            };
            let bytes = match strip_av_owned(bytes) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            };
            let info = AttachmentInfo::Audio(BaseAudioInfo {
                duration: if duration_ms > 0 {
                    Some(Duration::from_millis(duration_ms))
                } else {
                    None
                },
                size: UInt::new(bytes.len() as u64),
                waveform: None,
            });
            let config = match build_attachment_config(
                info,
                None,
                &caption,
                &formatted_caption,
                &reply_event_id,
                &thread_root,
            ) {
                Ok(c) => c,
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            };
            match do_send_attachment_with_progress(
                room,
                filename,
                mime,
                bytes,
                config,
                &progress_handler,
                request_id,
            )
            .await
            {
                Ok(()) => deliver(true, ""),
                Err(e) => deliver(false, &e),
            }
        });
    }

    #[cfg(test)]
    pub fn send_audio_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _formatted_caption: &str,
        _duration_ms: u64,
        _reply_event_id: &str,
        _thread_root: &str,
    ) {
    }

    #[cfg(not(test))]
    pub fn send_video_async(
        &self,
        request_id: u64,
        room_id: &str,
        bytes: &[u8],
        mime_type: &str,
        filename: &str,
        caption: &str,
        formatted_caption: &str,
        width: u32,
        height: u32,
        thumb_bytes: &[u8],
        thumb_width: u32,
        thumb_height: u32,
        duration_ms: u64,
        reply_event_id: &str,
        thread_root: &str,
    ) {
        use matrix_sdk::attachment::{AttachmentInfo, BaseVideoInfo, Thumbnail};
        use matrix_sdk::ruma::UInt;
        use std::time::Duration;

        let Some(client) = self.client.clone() else {
            // Not logged in: resolve the upload, or its pending entry never clears.
            if let Some(h) = &self.handler {
                h.lock()
                    .on_upload_complete(request_id, false, "not logged in");
            }
            return;
        };
        let handler = self.handler.clone();
        let progress_handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                {
                    let g = h.lock();
                    g.on_upload_complete(request_id, ok, msg);
                }
            }
        };

        let room_id_str = room_id.to_owned();
        let bytes = bytes.to_vec();
        let thumb_bytes = thumb_bytes.to_vec();
        let mime_type = mime_type.to_owned();
        let filename = filename.to_owned();
        let caption = caption.to_owned();
        let formatted_caption = formatted_caption.to_owned();
        let reply_event_id = reply_event_id.to_owned();
        let thread_root = thread_root.to_owned();

        let in_flight = self.in_flight_ctx();
        self.rt.spawn(async move {
            let _in_flight = in_flight.guard("upload/video");
            let (_, room) = match require_room(&client, &room_id_str) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e.message);
                    return;
                }
            };
            let mime: mime::Mime = match mime_type.parse() {
                Ok(m) => m,
                Err(e) => {
                    deliver(false, &format!("invalid mime: {e}"));
                    return;
                }
            };
            let bytes = match strip_av_owned(bytes) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            };
            let info = AttachmentInfo::Video(BaseVideoInfo {
                duration: if duration_ms > 0 {
                    Some(Duration::from_millis(duration_ms))
                } else {
                    None
                },
                height: dimension(height),
                width: dimension(width),
                size: UInt::new(bytes.len() as u64),
                blurhash: None,
            });
            let thumbnail = (!thumb_bytes.is_empty()).then(|| {
                // Capture the length before `data` moves thumb_bytes; matches the
                // blocking send_video path (which uses thumb_bytes.len()).
                let thumb_size = thumb_bytes.len() as u64;
                Thumbnail {
                    data: thumb_bytes,
                    content_type: mime::IMAGE_JPEG,
                    height: UInt::new(thumb_height as u64).unwrap_or_default(),
                    width: UInt::new(thumb_width as u64).unwrap_or_default(),
                    size: UInt::new(thumb_size).unwrap_or_default(),
                }
            });
            let config = match build_attachment_config(
                info,
                thumbnail,
                &caption,
                &formatted_caption,
                &reply_event_id,
                &thread_root,
            ) {
                Ok(c) => c,
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            };
            match do_send_attachment_with_progress(
                room,
                filename,
                mime,
                bytes,
                config,
                &progress_handler,
                request_id,
            )
            .await
            {
                Ok(()) => deliver(true, ""),
                Err(e) => deliver(false, &e),
            }
        });
    }

    #[cfg(test)]
    pub fn send_video_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _bytes: &[u8],
        _mime_type: &str,
        _filename: &str,
        _caption: &str,
        _formatted_caption: &str,
        _width: u32,
        _height: u32,
        _thumb_bytes: &[u8],
        _thumb_width: u32,
        _thumb_height: u32,
        _duration_ms: u64,
        _reply_event_id: &str,
        _thread_root: &str,
    ) {
    }

    /// Non-blocking gallery send (MSC4274 `m.gallery`). Uploads every item
    /// in `items` via `RoomSendQueue::send_gallery` and posts one event
    /// carrying all of them under a single shared `caption`. Unlike the four
    /// scalar `send_*_async` methods (which `await room.send_attachment`
    /// directly and only resolve once the upload+send genuinely finished),
    /// `send_gallery` enqueues and returns immediately, with the real upload
    /// work happening in a background task — so `on_upload_complete` fires
    /// on successful *enqueue*, not delivery. Mirrors the same enqueue-is-done
    /// semantics `send_edit`/`send_caption_edit` already use above; the
    /// timeline's existing local-echo pending/retry machinery (already wired
    /// for edits via the same send-queue path) covers eventual delivery
    /// failures.
    ///
    /// Known upstream bug (matrix-sdk 0.18.0–0.19.1, see ROADMAP.md): if a
    /// homeserver's content dedup returns an `mxc://` URI that's already in
    /// the local media cache (i.e. this exact file content was already
    /// uploaded once before, e.g. resending the same test image), the
    /// send-queue's post-upload cache-key rename hits a SQLite UNIQUE
    /// constraint and that dependent request is retried forever — every
    /// queue tick, persisted across restarts — with no user-visible error.
    /// Not something we can fix from this call site; documented here so a
    /// future "gallery send silently does nothing" report finds this fast.
    #[cfg(not(test))]
    pub fn send_gallery_async(
        &self,
        request_id: u64,
        room_id: &str,
        items: Vec<crate::ffi::GalleryItemOutFfi>,
        caption: &str,
        formatted_caption: &str,
        reply_event_id: &str,
        thread_root: &str,
    ) {
        use matrix_sdk::attachment::{
            AttachmentInfo, BaseAudioInfo, BaseFileInfo, BaseImageInfo, BaseVideoInfo,
            GalleryConfig, GalleryItemInfo, Thumbnail,
        };
        use matrix_sdk::ruma::events::room::message::TextMessageEventContent;
        use matrix_sdk::ruma::UInt;
        use std::time::Duration;

        let Some(client) = self.client.clone() else {
            // Not logged in: resolve the upload, or its pending entry never clears.
            if let Some(h) = &self.handler {
                h.lock()
                    .on_upload_complete(request_id, false, "not logged in");
            }
            return;
        };
        let handler = self.handler.clone();

        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                let g = h.lock();
                g.on_upload_complete(request_id, ok, msg);
            }
        };

        let room_id_str = room_id.to_owned();
        let caption = caption.to_owned();
        let formatted_caption = formatted_caption.to_owned();
        let reply_event_id = reply_event_id.to_owned();
        let thread_root = thread_root.to_owned();
        let item_count = items.len();

        self.rt.spawn(async move {
            let (_, room) = match require_room(&client, &room_id_str) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e.message);
                    return;
                }
            };

            let mut gallery_items = Vec::with_capacity(items.len());
            for mut item in items {
                // Originals can be sent unmodified, so strip EXIF/GPS/XMP here
                // as the single-image and file paths do (content-based).
                item.bytes = match strip_gallery_item_bytes(
                    &item.kind,
                    std::mem::take(&mut item.bytes),
                    &item.mime_type,
                ) {
                    Ok(v) => v,
                    Err(e) => {
                        deliver(false, &e);
                        return;
                    }
                };
                if matches!(item.kind.as_str(), "audio" | "video") {
                    match strip_av_owned(std::mem::take(&mut item.bytes)) {
                        Ok(v) => item.bytes = v,
                        Err(e) => {
                            deliver(false, &e);
                            return;
                        }
                    }
                }
                let mime: mime::Mime = match item.mime_type.parse() {
                    Ok(m) => m,
                    Err(e) => {
                        deliver(false, &format!("invalid mime: {e}"));
                        return;
                    }
                };
                let size = UInt::new(item.bytes.len() as u64);
                let (attachment_info, thumbnail) = match item.kind.as_str() {
                    "image" => (
                        AttachmentInfo::Image(BaseImageInfo {
                            width: dimension(item.width),
                            height: dimension(item.height),
                            size,
                            blurhash: None,
                            is_animated: Some(item.is_animated),
                        }),
                        None,
                    ),
                    "video" => {
                        let thumb = (!item.thumbnail_bytes.is_empty()).then(|| {
                            let thumb_size = item.thumbnail_bytes.len() as u64;
                            Thumbnail {
                                data: item.thumbnail_bytes,
                                content_type: mime::IMAGE_JPEG,
                                height: UInt::new(item.thumb_height as u64).unwrap_or_default(),
                                width: UInt::new(item.thumb_width as u64).unwrap_or_default(),
                                size: UInt::new(thumb_size).unwrap_or_default(),
                            }
                        });
                        (
                            AttachmentInfo::Video(BaseVideoInfo {
                                duration: (item.duration_ms > 0)
                                    .then(|| Duration::from_millis(item.duration_ms)),
                                height: dimension(item.height),
                                width: dimension(item.width),
                                size,
                                blurhash: None,
                            }),
                            thumb,
                        )
                    }
                    "audio" => (
                        AttachmentInfo::Audio(BaseAudioInfo {
                            duration: (item.duration_ms > 0)
                                .then(|| Duration::from_millis(item.duration_ms)),
                            size,
                            waveform: None,
                        }),
                        None,
                    ),
                    // "file" and any unrecognized kind fall back to a plain
                    // file item.
                    _ => (AttachmentInfo::File(BaseFileInfo { size }), None),
                };
                gallery_items.push(GalleryItemInfo {
                    filename: item.filename,
                    content_type: mime,
                    data: item.bytes,
                    attachment_info,
                    // v1 supports one gallery-level caption only, not
                    // per-item captions.
                    caption: None,
                    thumbnail,
                    extra_content: None,
                });
            }

            let mut config = GalleryConfig::new();
            for gi in gallery_items {
                config = config.add_item(gi);
            }
            // GalleryConfig::caption feeds GalleryMessageEventContent.body
            // directly (required field) — must always be Some, or the
            // matrix-sdk send path defaults it to an empty string.
            // The synthesized fallback stays plain: no HTML, no mentions.
            let (caption_content, mentions) = build_caption(&caption, &formatted_caption)
                .unwrap_or_else(|| {
                    let body = gallery_fallback_body(&caption, item_count);
                    (TextMessageEventContent::plain(body), None)
                });
            config = config.caption(Some(caption_content)).mentions(mentions);
            match build_media_reply(&reply_event_id, &thread_root) {
                Ok(Some(reply)) => config = config.reply(Some(reply)),
                Ok(None) => {}
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            }

            match room.send_queue().send_gallery(config).await {
                Ok(_) => deliver(true, ""),
                Err(e) => deliver(false, &e.to_string()),
            }
        });
    }

    #[cfg(test)]
    pub fn send_gallery_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _items: Vec<crate::ffi::GalleryItemOutFfi>,
        _caption: &str,
        _formatted_caption: &str,
        _reply_event_id: &str,
        _thread_root: &str,
    ) {
    }

    /// Encode `pcm` (raw signed 16-bit mono 48 kHz samples as a byte slice,
    /// little-endian) into an Ogg/Opus stream and send it as an MSC3245
    /// `m.voice` event in `room_id`. `waveform` carries the MSC1767 waveform
    /// samples (clamped to 256 values of 0–1024; stored as f32 normalised to
    /// 0.0–1.0 in the audio info). `duration_ms` populates `info.duration`.
    /// `caption` / `reply_event_id` follow the same MSC2530 / m.in_reply_to
    /// framing as `send_image` and `send_file`.
    #[cfg(not(test))]
    pub fn send_voice(
        &self,
        room_id: &str,
        pcm: &[u8],
        duration_ms: u64,
        waveform: &[u16],
        caption: &str,
        reply_event_id: &str,
        thread_root: &str,
    ) -> OpResult {
        use matrix_sdk::attachment::{AttachmentConfig, AttachmentInfo, BaseAudioInfo};
        use matrix_sdk::ruma::events::room::message::TextMessageEventContent;
        use matrix_sdk::ruma::UInt;
        use std::time::Duration;

        if pcm.is_empty() {
            return err("empty PCM");
        }
        if !pcm.len().is_multiple_of(2) {
            return err("PCM byte count must be even");
        }

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));

        // Decode the little-endian PCM byte stream into i16 samples. A
        // `Vec<u8>` only guarantees 1-byte alignment, so reinterpreting its
        // buffer as `*const i16` was undefined behavior (i16 needs 2-byte
        // alignment) and also assumed host endianness. `chunks_exact(2)` +
        // `from_le_bytes` is safe and endian-explicit; pcm has even length
        // (checked above) so there is no remainder.
        let samples: Vec<i16> = pcm
            .chunks_exact(2)
            .map(|b| i16::from_le_bytes([b[0], b[1]]))
            .collect();

        let ogg_bytes = match encode_voice_ogg(&samples, waveform, duration_ms) {
            Ok(b) => b,
            Err(e) => return err(format!("encode failed: {e}")),
        };

        let waveform_f32 = normalise_waveform(waveform);

        let size = UInt::new(ogg_bytes.len() as u64);
        let dur = if duration_ms > 0 {
            Some(Duration::from_millis(duration_ms))
        } else {
            None
        };
        let info = BaseAudioInfo {
            duration: dur,
            size,
            waveform: if waveform_f32.is_empty() {
                None
            } else {
                Some(waveform_f32)
            },
        };
        let mut config = AttachmentConfig::new().info(AttachmentInfo::Voice(info));

        if !caption.is_empty() {
            config = config.caption(Some(TextMessageEventContent::plain(caption)));
        }
        match build_media_reply(reply_event_id, thread_root) {
            Ok(Some(reply)) => config = config.reply(Some(reply)),
            Ok(None) => {}
            Err(e) => return err(e),
        }

        let mime: mime::Mime = "audio/ogg; codecs=opus".parse().unwrap();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "send/voice".to_string(),
        );

        match self.block_on_send(async move {
            room.send_attachment("voice-message.ogg".to_owned(), &mime, ogg_bytes, config)
                .await
        }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_voice(
        &self,
        _room_id: &str,
        _pcm: &[u8],
        _duration_ms: u64,
        _waveform: &[u16],
        _caption: &str,
        _reply_event_id: &str,
        _thread_root: &str,
    ) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn send_voice_async(
        &self,
        request_id: u64,
        room_id: &str,
        pcm: &[u8],
        duration_ms: u64,
        waveform: &[u16],
        caption: &str,
        reply_event_id: &str,
        thread_root: &str,
    ) {
        use matrix_sdk::attachment::{AttachmentConfig, AttachmentInfo, BaseAudioInfo};
        use matrix_sdk::ruma::events::room::message::TextMessageEventContent;
        use matrix_sdk::ruma::UInt;
        use std::time::Duration;

        let handler = self.handler.clone();
        let progress_handler = self.handler.clone();
        let deliver = move |ok: bool, msg: &str| {
            if let Some(h) = &handler {
                h.lock().0.on_upload_complete(request_id, ok, msg);
            }
        };

        let Some(client) = self.client.clone() else {
            deliver(false, "not logged in");
            return;
        };
        let room_id = room_id.to_owned();
        let pcm = pcm.to_vec();
        let waveform = waveform.to_vec();
        let caption = caption.to_owned();
        let reply_event_id = reply_event_id.to_owned();
        let thread_root = thread_root.to_owned();

        let in_flight = self.in_flight_ctx();
        self.rt.spawn(async move {
            let _in_flight = in_flight.guard("upload/voice");
            if pcm.is_empty() {
                deliver(false, "empty PCM");
                return;
            }
            if !pcm.len().is_multiple_of(2) {
                deliver(false, "PCM byte count must be even");
                return;
            }
            let (_, room) = match require_room(&client, &room_id) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &e.message);
                    return;
                }
            };
            let samples: Vec<i16> = pcm
                .chunks_exact(2)
                .map(|b| i16::from_le_bytes([b[0], b[1]]))
                .collect();
            let ogg_bytes = match encode_voice_ogg(&samples, &waveform, duration_ms) {
                Ok(v) => v,
                Err(e) => {
                    deliver(false, &format!("encode failed: {e}"));
                    return;
                }
            };
            let waveform_f32 = normalise_waveform(&waveform);
            let info = BaseAudioInfo {
                duration: (duration_ms > 0).then(|| Duration::from_millis(duration_ms)),
                size: UInt::new(ogg_bytes.len() as u64),
                waveform: (!waveform_f32.is_empty()).then_some(waveform_f32),
            };
            let mut config = AttachmentConfig::new().info(AttachmentInfo::Voice(info));
            if !caption.is_empty() {
                config = config.caption(Some(TextMessageEventContent::plain(caption)));
            }
            match build_media_reply(&reply_event_id, &thread_root) {
                Ok(Some(reply)) => config = config.reply(Some(reply)),
                Ok(None) => {}
                Err(e) => {
                    deliver(false, &e);
                    return;
                }
            }
            let mime: mime::Mime = "audio/ogg; codecs=opus".parse().unwrap();
            match do_send_attachment_with_progress(
                room,
                "voice-message.ogg".to_owned(),
                mime,
                ogg_bytes,
                config,
                &progress_handler,
                request_id,
            )
            .await
            {
                Ok(()) => deliver(true, ""),
                Err(e) => deliver(false, &e),
            }
        });
    }

    #[cfg(test)]
    pub fn send_voice_async(
        &self,
        _request_id: u64,
        _room_id: &str,
        _pcm: &[u8],
        _duration_ms: u64,
        _waveform: &[u16],
        _caption: &str,
        _reply_event_id: &str,
        _thread_root: &str,
    ) {
    }

    /// Returns the cached homeserver upload limit, lazily fetching it on the
    /// first call after login. The query (`/_matrix/media/v3/config`) is
    /// blocking but happens at most once per session.
    /// Returns 0 when unknown, the server doesn't advertise a limit, or the
    /// client is not logged in.
    #[cfg(not(test))]
    pub fn media_upload_limit(&self) -> u64 {
        let cached = self.media_upload_limit.load(Ordering::Relaxed);
        if cached != 0 {
            return cached;
        }

        let Some(client) = self.client.clone() else {
            return 0;
        };
        // Asked from the drop and paste paths on the UI thread, so never
        // wait for the server: unknown this time, cached for the next.
        let cache = Arc::clone(&self.media_upload_limit);
        self.rt.spawn(async move {
            if let Ok(limit) = client.load_or_fetch_max_upload_size().await {
                cache.store(u64::from(limit), Ordering::Relaxed);
            }
        });
        0
    }

    #[cfg(test)]
    pub fn media_upload_limit(&self) -> u64 {
        0
    }

    /// Toggle the current user's `key` reaction on `event_id` in `room_id`.
    /// First call adds the reaction; second redacts it. Requires that
    /// `room_id` is currently subscribed via `subscribe_room` — we look up
    /// its `Timeline` handle to invoke `toggle_reaction`.
    #[cfg(not(test))]
    pub fn send_reaction(&self, room_id: &str, event_id: &str, key: &str) -> OpResult {
        let _in_flight = self.in_flight_guard("reaction");
        if self.client.is_none() {
            return err("not logged in");
        }
        if key.is_empty() {
            return err("reaction key is empty");
        }

        let room_id = try_op!(parse_room_id(room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };

        // Thread replies live only in their thread Timeline (the room
        // Timeline filters them out), so we have to route the toggle to
        // whichever Timeline currently holds the event.
        let tl = match self
            .rt
            .block_on(async { self.timeline_for_event(&room_id, &event_id).await })
        {
            Some(tl) => tl,
            None => return err("event not found in any subscribed timeline"),
        };
        let item_id = TimelineEventItemId::EventId(event_id);
        let key = key.to_owned();

        match self.block_on_send(async move { tl.toggle_reaction(&item_id, &key).await }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_reaction(&self, _room_id: &str, _event_id: &str, _key: &str) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn send_reaction_custom(
        &self,
        room_id: &str,
        event_id: &str,
        key: &str,
        shortcode: &str,
    ) -> OpResult {
        let _in_flight = self.in_flight_guard("reaction");
        if self.client.is_none() {
            return err("not logged in");
        }
        if key.is_empty() {
            return err("reaction key is empty");
        }

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));

        // Already reacted with this image: toggle (redact) like a Unicode
        // chip instead of sending a duplicate annotation.
        if let (Ok(rid), Ok(eid), Some(me)) = (
            room_id.parse::<matrix_sdk::ruma::OwnedRoomId>(),
            event_id.parse::<matrix_sdk::ruma::OwnedEventId>(),
            client.user_id(),
        ) {
            let existing = self.rt.block_on(async {
                let tl = self.timeline_for_event(&rid, &eid).await?;
                let item = tl.item_by_event_id(&eid).await?;
                let mine = item
                    .reactions()
                    .get(key)
                    .is_some_and(|by_sender| by_sender.contains_key(me));
                mine.then_some(tl)
            });
            if let Some(tl) = existing {
                let item_id = TimelineEventItemId::EventId(eid);
                let key = key.to_owned();
                return match self
                    .block_on_send(async move { tl.toggle_reaction(&item_id, &key).await })
                {
                    Some(Ok(_)) => ok(""),
                    Some(Err(e)) => err(e.to_string()),
                    None => err("cancelled"),
                };
            }
        }

        let event_id = event_id.to_owned();
        let key = key.to_owned();
        let shortcode = shortcode.to_owned();

        match self.block_on_send(async move {
            let mut content = serde_json::json!({
                "m.relates_to": {
                    "rel_type": "m.annotation",
                    "event_id": event_id,
                    "key": key,
                }
            });
            if !shortcode.is_empty() {
                content["com.beeper.reaction.shortcode"] = serde_json::Value::String(shortcode);
            }
            room.send_raw("m.reaction", content).await
        }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_reaction_custom(
        &self,
        _room_id: &str,
        _event_id: &str,
        _key: &str,
        _shortcode: &str,
    ) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn send_read_receipt(&self, room_id: &str, event_id: &str) -> OpResult {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };
        match self.block_on_cancellable(send_both_receipts(&room, event_id, false)) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_read_receipt(&self, _room_id: &str, _event_id: &str) -> OpResult {
        err("not logged in")
    }

    /// Move the `m.fully_read` marker (the "New messages" divider) to
    /// `event_id` in `room_id`.
    #[cfg(not(test))]
    pub fn set_fully_read_marker(&self, room_id: &str, event_id: &str) -> OpResult {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };
        match self.block_on_cancellable(send_fully_read(&room, event_id)) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn set_fully_read_marker(&self, _room_id: &str, _event_id: &str) -> OpResult {
        err("not logged in")
    }

    /// The room's `m.fully_read` marker: the event id it points at (empty
    /// when there is none, or the client is not logged in) and that event's
    /// timestamp when the event cache holds it (0 otherwise). The timestamp
    /// lets the UI tell an event older than its loaded window apart from one
    /// inside it that the timeline doesn't render (a reaction, an edit).
    #[cfg(not(test))]
    pub fn fully_read_marker(&self, room_id: &str) -> crate::ffi::FullyReadMarkerFfi {
        use matrix_sdk::ruma::events::fully_read::FullyReadEventContent;
        let none = || crate::ffi::FullyReadMarkerFfi {
            event_id: String::new(),
            ts_ms: 0,
        };
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return none();
        };
        let Ok((_, room)) = require_room(client, room_id) else {
            return none();
        };
        let fut = async {
            let event_id = room
                .account_data_static::<FullyReadEventContent>()
                .await
                .ok()
                .flatten()
                .and_then(|raw| raw.deserialize().ok())
                .map(|ev| ev.content.event_id)?;
            let ts_ms = match super::room_event_cache(&room).await {
                Some((cache, _handles)) => cache
                    .find_event(&event_id)
                    .await
                    .ok()
                    .flatten()
                    .and_then(|ev| ev.timestamp())
                    .map(|ts| u64::from(ts.get()))
                    .unwrap_or(0),
                None => 0,
            };
            Some(crate::ffi::FullyReadMarkerFfi {
                event_id: event_id.to_string(),
                ts_ms,
            })
        };
        self.block_on_cancellable(fut)
            .flatten()
            .unwrap_or_else(none)
    }

    #[cfg(test)]
    pub fn fully_read_marker(&self, _room_id: &str) -> crate::ffi::FullyReadMarkerFfi {
        crate::ffi::FullyReadMarkerFfi {
            event_id: String::new(),
            ts_ms: 0,
        }
    }

    /// Timestamp (ms) of the newest content event in the room's in-memory
    /// event cache, or 0 when there is none / the client is not logged in.
    /// Caps the jump-to-date picker (see `is_dated_content_event`).
    #[cfg(not(test))]
    pub fn last_content_event_ts(&self, room_id: &str) -> u64 {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return 0;
        };
        let Ok((_, room)) = require_room(client, room_id) else {
            return 0;
        };
        let fut = async {
            let (cache, _handles) = super::room_event_cache(&room).await?;
            cache
                .rfind_map_event_in_memory_by(|ev| {
                    is_dated_content_event(ev).then(|| ev.timestamp().map(|ts| u64::from(ts.get())))
                })
                .await
                .ok()
                .flatten()
                .flatten()
        };
        self.block_on_cancellable(fut).flatten().unwrap_or(0)
    }

    #[cfg(test)]
    pub fn last_content_event_ts(&self, _room_id: &str) -> u64 {
        0
    }

    /// Send public `m.read` and private `m.read.private` receipts for the
    /// latest cached event in `room_id`, plus `m.fully_read` when
    /// `include_fully_read` is set. Clears the unread count without
    /// requiring the room to be subscribed via `subscribe_room`.
    #[cfg(not(test))]
    pub fn mark_room_as_read(&self, room_id: &str, include_fully_read: bool) -> OpResult {
        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(client, room_id));
        // Deref to the base room type to get the synchronous `latest_event()`
        // with `event_id()`. The `RoomExt` trait (from matrix-sdk-ui, in scope
        // for timeline features) would otherwise shadow it with an async version
        // that doesn't carry the event ID.
        let event_id = match std::ops::Deref::deref(&room).latest_event().event_id() {
            Some(id) => id.to_owned(),
            None => return ok(""),
        };
        match self.block_on_cancellable(send_both_receipts(&room, event_id, include_fully_read)) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn mark_room_as_read(&self, _room_id: &str, _include_fully_read: bool) -> OpResult {
        err("not logged in")
    }

    /// Send public + private MSC3771 **threaded** (`ReceiptThread::Thread`)
    /// read receipts for the thread rooted at `thread_root_id` in `room_id`.
    /// This is the only path that clears the per-thread unread dot —
    /// Tesseract's other receipt calls (`send_read_receipt`,
    /// `mark_room_as_read`) are all unthreaded and, with threading support
    /// enabled, do not advance a thread's read position.
    ///
    /// `event_id` is the reply the user has actually read up to. When
    /// non-empty it is used verbatim as the receipt target so the receipt
    /// lands on a real in-thread reply. When empty, the target falls back to
    /// the subscribed thread list's latest known reply, and finally to the
    /// thread root — a last resort, because a threaded receipt whose target
    /// is the root (which lives in the main timeline, not the thread) may not
    /// be stored by the homeserver as a thread receipt at all.
    ///
    /// Also writes an optimistic local marker so `list_room_threads` reports
    /// the thread as read immediately, and re-fires `on_threads_updated` so
    /// the C++ side re-queries — `send_single_receipt` only issues the HTTP
    /// request; the local store is not updated until the receipt echoes back
    /// through sync.
    #[cfg(not(test))]
    pub fn send_thread_read_receipt(
        &self,
        room_id: &str,
        thread_root_id: &str,
        event_id: &str,
    ) -> OpResult {
        use matrix_sdk::ruma::{OwnedEventId, OwnedRoomId};

        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (rid, room): (OwnedRoomId, _) = try_op!(require_room(client, room_id));
        let root: OwnedEventId = match thread_root_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid thread root id: {e}")),
        };

        // The reply the user read up to, if the caller knows it. Its
        // timestamp (for the optimistic marker) is looked up from the
        // subscribed thread list when available, else left 0.
        let acked: Option<OwnedEventId> = if event_id.is_empty() {
            None
        } else {
            match event_id.parse() {
                Ok(id) => Some(id),
                Err(e) => return err(format!("invalid event id: {e}")),
            }
        };

        // Target: the caller's acked reply when given; otherwise the thread's
        // latest known reply; otherwise the root itself as a last resort.
        let list_latest: Option<(OwnedEventId, u64)> = self
            .thread_lists
            .read()
            .get(&rid)
            .map(|h| h.service.clone())
            .and_then(|svc| {
                svc.items().iter().find_map(|it| {
                    (it.root_event.event_id == root).then(|| {
                        it.latest_event
                            .as_ref()
                            .map(|e| (e.event_id.clone(), u64::from(e.timestamp.get())))
                    })
                })
            })
            .flatten();

        let (target, target_ts): (OwnedEventId, u64) = pick_thread_receipt_target(
            &root,
            acked.as_deref(),
            list_latest.as_ref().map(|(e, t)| (e.as_ref(), *t)),
        );

        let room_task = room.clone();
        let target_task = target.clone();
        let root_task = root.clone();
        let result = self.block_on_cancellable(async move {
            send_thread_receipt_pair(&room_task, root_task, target_task).await
        });
        match result {
            Some(Ok(())) => {
                // Optimistic marker (keyed by thread root, matching
                // `list_room_threads`) + re-query ping so the dot clears now.
                let stamp = if target_ts != 0 {
                    target_ts
                } else {
                    u64::from(matrix_sdk::ruma::MilliSecondsSinceUnixEpoch::now().get())
                };
                self.thread_read_markers
                    .write()
                    .insert((rid.clone(), root.clone()), stamp);
                // Persist so the dot stays cleared across a restart — the
                // homeserver does not reliably echo our own threaded receipt
                // back into the state store on the live sliding-sync path
                // (see `thread_read_db` docs).
                if let Some(conn) = self.thread_read_db.lock().as_ref() {
                    super::backfill::upsert_thread_read_marker_conn(
                        conn,
                        rid.as_str(),
                        root.as_str(),
                        stamp as i64,
                    );
                }
                if let Some(h) = self.handler.clone() {
                    h.lock().on_threads_updated(rid.as_str());
                }
                ok("")
            }
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_thread_read_receipt(
        &self,
        _room_id: &str,
        _thread_root_id: &str,
        _event_id: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Send MSC3771 threaded read receipts for **every** thread in `room_id`
    /// that has an unread foreign reply — the "mark all threads as read"
    /// action in the thread-list panel. Best-effort: individual receipt
    /// failures don't fail the call. Writes optimistic `thread_read_markers`
    /// entries and fires `on_threads_updated` once so the panel + header dot
    /// clear immediately. No-op if the room's thread list isn't subscribed.
    #[cfg(not(test))]
    pub fn mark_all_threads_read(&self, room_id: &str) -> OpResult {
        use matrix_sdk::ruma::{MilliSecondsSinceUnixEpoch, OwnedEventId, OwnedRoomId};

        let _enter = self.rt.enter();
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let (rid, room): (OwnedRoomId, _) = try_op!(require_room(client, room_id));

        let Some(service) = self
            .thread_lists
            .read()
            .get(&rid)
            .map(|h| h.service.clone())
        else {
            return ok(""); // panel not open / not subscribed — nothing to do
        };

        // (root, latest-reply event id, latest-reply ts) for every thread with
        // a foreign latest reply we haven't already optimistically marked.
        let markers = self.thread_read_markers.read().clone();
        let targets: Vec<(OwnedEventId, OwnedEventId, u64)> = service
            .items()
            .iter()
            .filter_map(|it| {
                let latest = it.latest_event.as_ref()?;
                if latest.is_own {
                    return None;
                }
                let root = it.root_event.event_id.clone();
                let ts = u64::from(latest.timestamp.get());
                if markers
                    .get(&(rid.clone(), root.clone()))
                    .is_some_and(|m| *m >= ts && ts != 0)
                {
                    return None;
                }
                Some((root, latest.event_id.clone(), ts))
            })
            .collect();

        if targets.is_empty() {
            return ok("");
        }

        let room_task = room.clone();
        let roots_and_targets: Vec<(OwnedEventId, OwnedEventId)> = targets
            .iter()
            .map(|(root, target, _)| (root.clone(), target.clone()))
            .collect();
        let ran = self.block_on_cancellable(async move {
            let futs = roots_and_targets.into_iter().map(|(root, target)| {
                let room = room_task.clone();
                async move { send_thread_receipt_pair(&room, root, target).await }
            });
            futures_util::future::join_all(futs).await;
        });
        if ran.is_none() {
            return err("cancelled");
        }

        // Optimistically mark every attempted thread regardless of individual
        // send outcome — a transient failure shouldn't leave a stale dot, and
        // the real receipt (or a retry on the next view) will reconcile.
        // Persist too (see `thread_read_db`): the homeserver does not reliably
        // echo our own threaded receipts back, so these markers must survive a
        // restart.
        {
            let now = u64::from(MilliSecondsSinceUnixEpoch::now().get());
            let stamps: Vec<((OwnedRoomId, OwnedEventId), u64)> = targets
                .iter()
                .map(|(root, _, ts)| {
                    (
                        (rid.clone(), root.clone()),
                        if *ts != 0 { *ts } else { now },
                    )
                })
                .collect();
            {
                let mut w = self.thread_read_markers.write();
                for (key, stamp) in &stamps {
                    w.insert(key.clone(), *stamp);
                }
            }
            if let Some(conn) = self.thread_read_db.lock().as_ref() {
                for ((room, root), stamp) in &stamps {
                    super::backfill::upsert_thread_read_marker_conn(
                        conn,
                        room.as_str(),
                        root.as_str(),
                        *stamp as i64,
                    );
                }
            }
        }
        if let Some(h) = self.handler.clone() {
            h.lock().on_threads_updated(rid.as_str());
        }
        ok("")
    }

    #[cfg(test)]
    pub fn mark_all_threads_read(&self, _room_id: &str) -> OpResult {
        err("not logged in")
    }

    /// Redact (delete) `event_id` in `room_id`. `reason` may be empty.
    /// Wraps matrix-sdk-ui's `Timeline::redact`. The room must currently
    /// be subscribed via `subscribe_room`. Server-side permission errors
    /// (e.g. trying to redact someone else's message without power) surface
    /// as `OpResult { ok: false, message: ... }`.
    #[cfg(not(test))]
    pub fn redact_event(&self, room_id: &str, event_id: &str, reason: &str) -> OpResult {
        let _in_flight = self.in_flight_guard("redact");
        if self.client.is_none() {
            return err("not logged in");
        }

        let room_id = try_op!(parse_room_id(room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };

        // Same Timeline-routing rule as `send_reaction`: in-thread replies
        // live in their thread Timeline only.
        let tl = match self
            .rt
            .block_on(async { self.timeline_for_event(&room_id, &event_id).await })
        {
            Some(tl) => tl,
            None => return err("event not found in any subscribed timeline"),
        };
        let item_id = TimelineEventItemId::EventId(event_id);
        let reason_opt = if reason.is_empty() {
            None
        } else {
            Some(reason.to_owned())
        };

        match self.block_on_send(async move { tl.redact(&item_id, reason_opt.as_deref()).await }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn redact_event(&self, _room_id: &str, _event_id: &str, _reason: &str) -> OpResult {
        err("not logged in")
    }

    /// Report `event_id` in `room_id` to the homeserver administrators
    /// (`POST /rooms/{roomId}/report/{eventId}`). `reason` may be empty. The
    /// room must be joined; the event need not be in a subscribed timeline.
    /// Room moderators are not notified — that is server-side policy.
    #[cfg(not(test))]
    pub fn report_event(&self, room_id: &str, event_id: &str, reason: &str) -> OpResult {
        let _in_flight = self.in_flight_guard("report");
        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };

        let room_id = try_op!(parse_room_id(room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };
        let Some(room) = client.get_room(&room_id) else {
            return err("room not found");
        };
        let reason_opt = if reason.is_empty() {
            None
        } else {
            Some(reason.to_owned())
        };

        match self.block_on_send(async move { room.report_content(event_id, reason_opt).await }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn report_event(&self, _room_id: &str, _event_id: &str, _reason: &str) -> OpResult {
        err("not logged in")
    }

    /// True iff the current user's power level meets the room's
    /// m.room.power_levels `redact` threshold, i.e. they may redact events
    /// sent by OTHER users in this room. Own events are always redactable
    /// regardless of this (see redact_event) — the UI combines this with an
    /// is-own check rather than using it as the sole "can delete" predicate.
    /// Reads cached m.room.power_levels — no network round-trip. Returns
    /// false on any uncertainty.
    #[cfg(not(test))]
    pub fn can_redact_in_room(&self, room_id: &str) -> bool {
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
            Ok(pl) => pl.user_can_redact_event_of_other(user_id),
            Err(_) => false,
        }
    }

    #[cfg(test)]
    pub fn can_redact_in_room(&self, _room_id: &str) -> bool {
        false
    }

    /// Edit `event_id` in `room_id` replacing its body with `new_body`.
    /// Uses `Room::make_edit_event` (builds the `m.replace` Replacement
    /// relation) then sends via `RoomSendQueue`. Only own `m.text` events
    /// can be edited; the SDK returns an error for non-own or non-text
    /// events. Does not require `subscribe_room`.
    #[cfg(not(test))]
    pub fn send_edit(
        &self,
        room_id: &str,
        event_id: &str,
        new_body: &str,
        formatted_body: &str,
        url_previews_json: &str,
    ) -> OpResult {
        let _in_flight = self.in_flight_guard("edit");
        use matrix_sdk::room::edit::EditedContent;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };
        // Same mention handling as a send: a mention added in an edit notifies,
        // and an @room anchor becomes the room mention rather than a stray link.
        let (mentions, html) = derive_mentions(formatted_body);
        let mut new_content = if html.is_empty() {
            RoomMessageEventContent::text_plain(new_body)
        } else {
            RoomMessageEventContent::text_html(new_body, &html)
        };
        new_content.mentions = mentions;
        set_url_previews(&mut new_content, parse_url_previews_json(url_previews_json));
        match self.block_on_send(async move {
            let edit_event = room
                .make_edit_event(&event_id, EditedContent::RoomMessage(new_content.into()))
                .await
                .map_err(|e| e.to_string())?;
            room.send_queue()
                .send(edit_event)
                .await
                .map_err(|e| e.to_string())
        }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_edit(
        &self,
        _room_id: &str,
        _event_id: &str,
        _new_body: &str,
        _formatted_body: &str,
        _url_previews_json: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Edit the caption of an image/file/video/audio/voice event. Uses
    /// `EditedContent::MediaCaption`, which preserves the original media
    /// content (url/info/msgtype) and patches only `body`/`filename`/
    /// `formatted`. An empty `new_caption` removes the caption. A non-empty
    /// `formatted_caption` is sent as the HTML caption, with user mentions
    /// derived from it. Does not require `subscribe_room`.
    #[cfg(not(test))]
    pub fn send_caption_edit(
        &self,
        room_id: &str,
        event_id: &str,
        new_caption: &str,
        formatted_caption: &str,
    ) -> OpResult {
        let _in_flight = self.in_flight_guard("edit");
        use matrix_sdk::room::edit::EditedContent;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));
        let event_id: matrix_sdk::ruma::OwnedEventId = match event_id.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid event id: {e}")),
        };
        let (caption, formatted_caption, mentions) =
            match build_caption(new_caption, formatted_caption) {
                Some((content, mentions)) => (Some(content.body), content.formatted, mentions),
                None => (None, None, None),
            };
        match self.block_on_send(async move {
            let edit_event = room
                .make_edit_event(
                    &event_id,
                    EditedContent::MediaCaption {
                        caption,
                        formatted_caption,
                        mentions,
                    },
                )
                .await
                .map_err(|e| e.to_string())?;
            room.send_queue()
                .send(edit_event)
                .await
                .map_err(|e| e.to_string())
        }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_caption_edit(
        &self,
        _room_id: &str,
        _event_id: &str,
        _new_caption: &str,
        _formatted_caption: &str,
    ) -> OpResult {
        err("not logged in")
    }
    fn parse_image_info(info_json: &str) -> matrix_sdk::ruma::events::room::ImageInfo {
        use matrix_sdk::ruma::events::room::ImageInfo;
        if info_json.is_empty() || info_json == "{}" {
            ImageInfo::new()
        } else {
            serde_json::from_str(info_json).unwrap_or_else(|_| ImageInfo::new())
        }
    }

    /// Send an `m.sticker` event to `room_id`. Wraps
    /// `room.send(StickerEventContent { .. })`. matrix-sdk encrypts in E2EE
    /// rooms transparently; outgoing stickers always carry a plain
    /// `mxc://` source.
    #[cfg(not(test))]
    pub fn send_sticker(
        &self,
        room_id: &str,
        body: &str,
        image_url: &str,
        info_json: &str,
        reply_event_id: &str,
    ) -> OpResult {
        let _in_flight = self.in_flight_guard("sticker");
        use matrix_sdk::ruma::events::relation::{InReplyTo, Reply};
        use matrix_sdk::ruma::events::room::message::Relation;
        use matrix_sdk::ruma::events::sticker::{StickerEventContent, StickerMediaSource};
        use matrix_sdk::ruma::OwnedMxcUri;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let (_, room) = try_op!(require_room(&client, room_id));

        if image_url.is_empty() {
            return err("image_url is empty");
        }
        let uri = OwnedMxcUri::from(image_url);
        if !uri.is_valid() {
            return err("image_url is not a valid mxc:// uri");
        }

        let info = Self::parse_image_info(info_json);

        // ruma's StickerEventContent::new takes a plain mxc URI directly;
        // matrix-sdk handles E2EE rooms transparently when sending. The
        // `StickerMediaSource` enum (Plain / Encrypted) is only meaningful
        // for received events (parsed under the `compat-encrypted-stickers`
        // feature).
        let _ = StickerMediaSource::Plain(uri.clone()); // keep import path used
        let mut content = StickerEventContent::new(body.to_owned(), info, uri);
        let mut reply_to = None;
        if !reply_event_id.is_empty() {
            let id: matrix_sdk::ruma::OwnedEventId = match reply_event_id.parse() {
                Ok(id) => id,
                Err(e) => return err(format!("invalid reply event id: {e}")),
            };
            content.relates_to = Some(Relation::Reply(Reply::new(InReplyTo::new(id.clone()))));
            reply_to = Some(id);
        }

        match self.block_on_send(async move {
            match reply_to {
                Some(id) => queue_sticker_reply(&room, content, &id).await,
                None => room
                    .send(content)
                    .await
                    .map(drop)
                    .map_err(|e| e.to_string()),
            }
        }) {
            Some(Ok(())) => ok(""),
            Some(Err(e)) => err(e),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_sticker(
        &self,
        _room_id: &str,
        _body: &str,
        _image_url: &str,
        _info_json: &str,
        _reply_event_id: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Send `m.sticker` into the MSC3440 thread rooted at `thread_root`.
    /// Uses the subscribed thread timeline when available (so the local echo
    /// fires via `on_thread_inserted`, not the room timeline). Falls back to
    /// `room.send_raw` with a manual `m.thread` relation when not subscribed.
    #[cfg(not(test))]
    pub fn send_thread_sticker(
        &self,
        room_id: &str,
        thread_root: &str,
        body: &str,
        image_url: &str,
        info_json: &str,
        reply_event_id: &str,
    ) -> OpResult {
        let _in_flight = self.in_flight_guard("sticker");
        use matrix_sdk::ruma::events::relation::Thread;
        use matrix_sdk::ruma::events::room::message::Relation;
        use matrix_sdk::ruma::events::sticker::StickerEventContent;
        use matrix_sdk::ruma::OwnedMxcUri;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let room_id_parsed = try_op!(parse_room_id(room_id));
        let root: matrix_sdk::ruma::OwnedEventId = match thread_root.parse() {
            Ok(id) => id,
            Err(e) => return err(format!("invalid thread root id: {e}")),
        };
        if image_url.is_empty() {
            return err("image_url is empty");
        }
        let uri = OwnedMxcUri::from(image_url);
        if !uri.is_valid() {
            return err("image_url is not a valid mxc:// uri");
        }
        let reply_id = if reply_event_id.is_empty() {
            None
        } else {
            match reply_event_id.parse::<matrix_sdk::ruma::OwnedEventId>() {
                Ok(id) => Some(id),
                Err(e) => return err(format!("invalid reply event id: {e}")),
            }
        };
        let info = Self::parse_image_info(info_json);

        // A reply mentions its author, which the typed content can't carry.
        if let Some(reply_id) = reply_id.clone() {
            let room = try_op!(client
                .get_room(&room_id_parsed)
                .ok_or_else(|| err("room not found")));
            let mut content = StickerEventContent::new(body.to_owned(), info, uri);
            content.relates_to = Some(Relation::Thread(Thread::reply(root, reply_id.clone())));
            return match self
                .block_on_send(async move { queue_sticker_reply(&room, content, &reply_id).await })
            {
                Some(Ok(())) => ok(""),
                Some(Err(e)) => err(e),
                None => err("cancelled"),
            };
        }

        // Prefer the subscribed thread timeline so the local echo fires via
        // on_thread_inserted (not the room timeline, which would show the
        // sticker in the main message list instead of the thread view).
        let key = (room_id_parsed.clone(), root.clone());
        // Clone the timeline Arc out from under the read guard so it is not held
        // across the `block_on` below.
        let thread_timeline = self
            .thread_timelines
            .read()
            .get(&key)
            .map(|h| h.timeline.clone());
        if let Some(timeline) = thread_timeline {
            let mut content = StickerEventContent::new(body.to_owned(), info, uri);
            // Set relates_to explicitly rather than relying on
            // Timeline::send's auto-tagging: AnyMessageLikeEventContent's
            // relation() always returns None for Sticker content (ruma
            // treats it as an opaque catch-all), so the auto-tag branch's
            // own precondition is trivially satisfied, but it still depends
            // on Timeline::infer_reply resolving a fallback target — which
            // was observed to silently fail to thread stickers in practice,
            // sending them to the room instead. Threaded text sends don't
            // hit this because they route through Room::make_reply_event
            // instead. Building the relation ourselves removes that
            // dependency entirely.
            content.relates_to = Some(Relation::Thread(Thread::without_fallback(root)));
            return match self.block_on_send(async move { timeline.send(content.into()).await }) {
                Some(Ok(_)) => ok(""),
                Some(Err(e)) => err(e.to_string()),
                None => err("cancelled"),
            };
        }

        // Fallback: send via room with manual m.thread relation.
        let room = try_op!(client
            .get_room(&room_id_parsed)
            .ok_or_else(|| err("room not found")));
        let info_val = serde_json::to_value(&info).unwrap_or(serde_json::json!({}));
        let content = serde_json::json!({
            "body": body,
            "url": image_url,
            "info": info_val,
            "m.relates_to": {
                "rel_type": "m.thread",
                "event_id": thread_root,
                "m.in_reply_to": { "event_id": thread_root },
                "is_falling_back": true
            },
            "m.mentions": {}
        });
        match self.block_on_send(async move { room.send_raw("m.sticker", content).await }) {
            Some(Ok(_)) => ok(""),
            Some(Err(e)) => err(e.to_string()),
            None => err("cancelled"),
        }
    }

    #[cfg(test)]
    pub fn send_thread_sticker(
        &self,
        _room_id: &str,
        _thread_root: &str,
        _body: &str,
        _image_url: &str,
        _info_json: &str,
        _reply_event_id: &str,
    ) -> OpResult {
        err("not logged in")
    }

    /// Forward `event_id` from `source_room_id` to `target_room_id`.
    /// Fetches the event (decrypting if the source room is E2EE) and sends it
    /// to the target room as a free-standing new event. Messages and stickers
    /// are sent as MSC4553 forwards (attribution plus, unless the target room
    /// is bridged, a text fallback); polls are sent as a plain copy.
    /// Non-blocking: result delivered via on_forward_done / on_forward_failed.
    #[cfg(not(test))]
    pub fn forward_event(
        &self,
        request_id: u64,
        source_room_id: &str,
        event_id: &str,
        target_room_id: &str,
    ) {
        let Some(client) = self.client.clone() else {
            if let Some(h) = &self.handler {
                let g = h.lock();
                g.on_forward_failed(request_id, "not logged in");
            }
            return;
        };
        let source_room_id = source_room_id.to_owned();
        let target_room_id = target_room_id.to_owned();
        let event_id_str = event_id.to_owned();

        let in_flight = self.in_flight.clone();
        #[cfg(debug_assertions)]
        let in_flight_urls = Arc::clone(&self.in_flight_urls);
        let handler_for_guard = self.handler.clone();
        let handler = self.handler.clone();
        let app_cache_db = Arc::clone(&self.app_cache_db);

        self.rt.spawn(async move {
            let _guard = super::InFlightGuard::new(
                &in_flight,
                &handler_for_guard,
                #[cfg(debug_assertions)]
                &in_flight_urls,
                #[cfg(debug_assertions)]
                "send/forward".to_string(),
            );

            let result: Result<(), String> = async {
                let (_, source_room) =
                    require_room(&client, &source_room_id).map_err(|e| e.message)?;
                let (_, target_room) =
                    require_room(&client, &target_room_id).map_err(|e| e.message)?;
                let event_id: matrix_sdk::ruma::OwnedEventId =
                    event_id_str
                        .parse()
                        .map_err(|e: matrix_sdk::ruma::IdParseError| {
                            format!("invalid event id: {e}")
                        })?;
                let tl_event = source_room
                    .event(&event_id, None)
                    .await
                    .map_err(|e| e.to_string())?;
                let json_str = tl_event.raw().json().get();
                let mut envelope: serde_json::Value =
                    serde_json::from_str(json_str).map_err(|e| e.to_string())?;
                // The forward points back at the original, so it needs both ids.
                envelope["room_id"] = envelope
                    .get("room_id")
                    .cloned()
                    .unwrap_or_else(|| source_room_id.as_str().into());
                envelope["event_id"] = envelope
                    .get("event_id")
                    .cloned()
                    .unwrap_or_else(|| event_id.as_str().into());
                // The server-bundled edit is not covered by E2EE: keep it only if
                // it is a valid replacement, as the timeline does.
                let edit_encryption = tl_event
                    .kind
                    .unsigned_encryption_map()
                    .and_then(|m| {
                        m.get(&matrix_sdk::deserialized_responses::UnsignedEventLocation::RelationsReplace)
                    })
                    .and_then(|r| r.encryption_info());
                crate::event_json::drop_invalid_bundled_edit(
                    &mut envelope,
                    tl_event.encryption_info().map(|i| &**i),
                    edit_encryption.map(|i| &**i),
                );
                let (event_type, content) = match envelope["type"].as_str() {
                    Some("m.room.message" | "m.sticker") => {
                        // Bridges relay the top-level text to the other network, so a
                        // bridged room gets the forward without the text fallback.
                        let bridged =
                            super::backfill::room_is_bridged(&client, &target_room, &app_cache_db)
                                .await;
                        let ctx = if bridged {
                            None
                        } else {
                            Some(forward_fallback_ctx(&source_room, &envelope).await)
                        };
                        let encrypted = target_room
                            .latest_encryption_state()
                            .await
                            .map_err(|e| e.to_string())?
                            .is_encrypted();
                        crate::msc::msc4553::build_forward(&envelope, ctx.as_ref(), encrypted)?
                    }
                    _ => forwardable_content(&envelope)?,
                };
                target_room
                    .send_raw(&event_type, content)
                    .await
                    .map_err(|e| e.to_string())
                    .map(|_| ())
            }
            .await;

            if let Some(h) = &handler {
                let g = h.lock();
                match result {
                    Ok(()) => g.on_forward_done(request_id),
                    Err(msg) => g.on_forward_failed(request_id, &msg),
                }
            }
        });
    }

    #[cfg(test)]
    pub fn forward_event(
        &self,
        _request_id: u64,
        _source_room_id: &str,
        _event_id: &str,
        _target_room_id: &str,
    ) {
    }

    /// Read the raw, pretty-printed JSON of `event_id`'s *original* event
    /// (not a later edit) from `room_id`'s already-loaded timeline state.
    /// No network roundtrip — only works for an event currently held in
    /// the room's subscribed timeline's item list; returns an empty
    /// string otherwise (room not subscribed, event not in the loaded
    /// window, or any ID-parse/JSON-parse failure).
    #[cfg(not(test))]
    pub fn get_event_source(&self, room_id: &str, event_id: &str) -> String {
        let Ok(room_id): Result<matrix_sdk::ruma::OwnedRoomId, _> = room_id.parse() else {
            return String::new();
        };
        let Ok(event_id): Result<matrix_sdk::ruma::OwnedEventId, _> = event_id.parse() else {
            return String::new();
        };
        // Clone the Arc and drop the read guard before the first .await —
        // parking_lot's guard isn't held across await points.
        let Some(timeline) = self
            .timelines
            .read()
            .get(&room_id)
            .map(|h| h.timeline.clone())
        else {
            return String::new();
        };
        self.rt.block_on(async move {
            let items = timeline.items().await;
            let Some(raw) = items.iter().find_map(|item| {
                let ev = item.as_event()?;
                if ev.event_id().map(|e| e.as_str()) == Some(event_id.as_str()) {
                    ev.original_json()
                } else {
                    None
                }
            }) else {
                return String::new();
            };
            let json_str = raw.json().get();
            serde_json::from_str::<serde_json::Value>(json_str)
                .and_then(|v| serde_json::to_string_pretty(&v))
                .unwrap_or_else(|_| json_str.to_owned())
        })
    }

    #[cfg(test)]
    pub fn get_event_source(&self, _room_id: &str, _event_id: &str) -> String {
        String::new()
    }
}

/// Pick `(target, target_ts)` for a threaded read receipt.
///
/// - `acked` — the reply the C++ side reports the user has read up to, when
///   known. Used verbatim as the target (it is guaranteed to be a real
///   in-thread reply); its timestamp is taken from `list_latest` only when it
///   is that same event, else `0` (the caller then stamps the optimistic
///   marker with `now()`).
/// - `list_latest` — the thread's latest known reply from a subscribed
///   `ThreadListService`, if any.
/// - `root` — the thread root, the last-resort target when nothing else is
///   known. A threaded receipt whose target is the root (which lives in the
///   main timeline, not the thread) may not be stored as a thread receipt by
///   the homeserver at all, so this really is a fallback.
pub(crate) fn pick_thread_receipt_target(
    root: &matrix_sdk::ruma::EventId,
    acked: Option<&matrix_sdk::ruma::EventId>,
    list_latest: Option<(&matrix_sdk::ruma::EventId, u64)>,
) -> (matrix_sdk::ruma::OwnedEventId, u64) {
    match acked {
        Some(id) => {
            let ts = list_latest
                .filter(|(eid, _)| *eid == id)
                .map(|(_, ts)| ts)
                .unwrap_or(0);
            (id.to_owned(), ts)
        }
        None => match list_latest {
            Some((eid, ts)) => (eid.to_owned(), ts),
            None => (root.to_owned(), 0),
        },
    }
}

/// Send the public (`m.read`) and private (`m.read.private`) MSC3771
/// **threaded** read receipts for `target` in the thread rooted at `root`.
/// Shared by `send_thread_read_receipt` (one thread) and
/// `mark_all_threads_read` (every thread).
#[cfg(not(test))]
async fn send_thread_receipt_pair(
    room: &matrix_sdk::Room,
    root: matrix_sdk::ruma::OwnedEventId,
    target: matrix_sdk::ruma::OwnedEventId,
) -> matrix_sdk::Result<()> {
    use matrix_sdk::ruma::api::client::receipt::create_receipt::v3::ReceiptType;
    use matrix_sdk::ruma::events::receipt::ReceiptThread;

    room.send_single_receipt(
        ReceiptType::Read,
        ReceiptThread::Thread(root.clone()),
        target.clone(),
    )
    .await?;
    room.send_single_receipt(
        ReceiptType::ReadPrivate,
        ReceiptThread::Thread(root),
        target,
    )
    .await
}

/// Whether `ev` is a message-like event the user would call content: a
/// message (any msgtype except a verification request, edits included), a
/// sticker, or an undecryptable event. State events, reactions, redactions,
/// redacted events, polls and call notifications are not.
fn is_dated_content_event(ev: &matrix_sdk::deserialized_responses::TimelineEvent) -> bool {
    use matrix_sdk::deserialized_responses::TimelineEventKind;
    use matrix_sdk::ruma::events::{
        room::message::MessageType, AnyMessageLikeEventContent, AnySyncTimelineEvent,
    };

    if matches!(ev.kind, TimelineEventKind::UnableToDecrypt { .. }) {
        return true;
    }
    let Ok(AnySyncTimelineEvent::MessageLike(ev)) = ev.raw().deserialize() else {
        return false;
    };
    match ev.original_content() {
        Some(AnyMessageLikeEventContent::RoomMessage(c)) => {
            !matches!(c.msgtype, MessageType::VerificationRequest(_))
        }
        Some(AnyMessageLikeEventContent::Sticker(_))
        | Some(AnyMessageLikeEventContent::RoomEncrypted(_)) => true,
        _ => false,
    }
}

#[cfg(test)]
mod content_event_tests {
    use super::is_dated_content_event;
    use matrix_sdk::deserialized_responses::TimelineEvent;
    use matrix_sdk::ruma::serde::Raw;

    fn ev(json: serde_json::Value) -> TimelineEvent {
        let mut v = json;
        v["event_id"] = "$e:x".into();
        v["sender"] = "@a:x".into();
        v["origin_server_ts"] = 1_700_000_000_000u64.into();
        TimelineEvent::from_plaintext(Raw::from_json_string(v.to_string()).unwrap())
    }
    fn msg(content: serde_json::Value) -> TimelineEvent {
        ev(serde_json::json!({"type": "m.room.message", "content": content}))
    }

    #[test]
    fn messages_stickers_and_edits_count() {
        assert!(is_dated_content_event(&msg(
            serde_json::json!({"msgtype": "m.text", "body": "hi"})
        )));
        assert!(is_dated_content_event(&msg(
            serde_json::json!({"msgtype": "m.image", "body": "a.png", "url": "mxc://x/y"})
        )));
        assert!(is_dated_content_event(&msg(serde_json::json!({
            "msgtype": "m.text", "body": "* hi",
            "m.new_content": {"msgtype": "m.text", "body": "hi"},
            "m.relates_to": {"rel_type": "m.replace", "event_id": "$o:x"}
        }))));
        assert!(is_dated_content_event(&ev(serde_json::json!({
            "type": "m.sticker",
            "content": {"body": "s", "url": "mxc://x/s", "info": {}}
        }))));
    }

    #[test]
    fn encrypted_counts() {
        assert!(is_dated_content_event(&ev(serde_json::json!({
            "type": "m.room.encrypted",
            "content": {"algorithm": "m.megolm.v1.aes-sha2", "ciphertext": "x",
                        "sender_key": "k", "device_id": "D", "session_id": "S"}
        }))));
    }

    #[test]
    fn non_content_is_ignored() {
        assert!(!is_dated_content_event(&msg(serde_json::json!({
            "msgtype": "m.key.verification.request", "body": "v",
            "from_device": "D", "methods": [], "to": "@b:x"
        }))));
        assert!(!is_dated_content_event(&ev(serde_json::json!({
            "type": "m.reaction",
            "content": {"m.relates_to": {"rel_type": "m.annotation", "event_id": "$o:x", "key": "x"}}
        }))));
        assert!(!is_dated_content_event(&ev(serde_json::json!({
            "type": "m.room.redaction", "content": {}, "redacts": "$o:x"
        }))));
        // Redacted message: content stripped.
        assert!(!is_dated_content_event(&ev(serde_json::json!({
            "type": "m.room.message", "content": {},
            "unsigned": {"redacted_because": {"type": "m.room.redaction", "content": {},
                "event_id": "$r:x", "sender": "@a:x", "origin_server_ts": 1, "redacts": "$e:x"}}
        }))));
        assert!(!is_dated_content_event(&ev(serde_json::json!({
            "type": "m.room.member", "state_key": "@a:x", "content": {"membership": "join"}
        }))));
        assert!(!is_dated_content_event(&ev(serde_json::json!({
            "type": "org.matrix.msc3381.poll.start",
            "content": {"org.matrix.msc3381.poll.start": {"question": {"org.matrix.msc1767.text": "q"},
                "kind": "org.matrix.msc3381.poll.disclosed", "max_selections": 1,
                "answers": [{"id": "a", "org.matrix.msc1767.text": "a"}]},
                "org.matrix.msc1767.text": "q"}
        }))));
    }
}

#[cfg(test)]
mod helper_tests {
    use super::*;
    use matrix_sdk::room::reply::EnforceThread;
    use matrix_sdk::ruma::events::room::message::{MessageType, Relation, ReplyWithinThread};
    use matrix_sdk::ruma::{event_id, EventId};

    // -- matrix_to_target ----------------------------------------------------

    #[test]
    fn matrix_to_target_strips_prefix_and_query() {
        assert_eq!(
            matrix_to_target("https://matrix.to/#/@a:x.org"),
            Some("@a:x.org")
        );
        assert_eq!(
            matrix_to_target("http://matrix.to/#/!room:x.org?via=x.org&via=y.org"),
            Some("!room:x.org")
        );
        assert_eq!(matrix_to_target("https://matrix.to/#/"), Some(""));
    }

    #[test]
    fn matrix_to_target_rejects_other_links() {
        assert_eq!(matrix_to_target("https://example.org/#/@a:x.org"), None);
        assert_eq!(matrix_to_target("https://matrix.to/@a:x.org"), None);
        assert_eq!(matrix_to_target("matrix.to/#/@a:x.org"), None);
        assert_eq!(matrix_to_target(""), None);
    }

    // -- find_anchor_open ----------------------------------------------------

    #[test]
    fn find_anchor_open_requires_exact_tag_name() {
        assert_eq!(find_anchor_open("x <a href=\"u\">y"), Some(2));
        assert_eq!(find_anchor_open("<a>"), Some(0));
        assert_eq!(find_anchor_open("<A\thref=u>"), Some(0));
        assert_eq!(find_anchor_open("<a\nhref=u>"), Some(0));
        assert_eq!(find_anchor_open("<abbr>text</abbr>"), None);
        assert_eq!(find_anchor_open("<a"), None);
        assert_eq!(find_anchor_open("<"), None);
        assert_eq!(find_anchor_open(""), None);
    }

    #[test]
    fn find_anchor_open_skips_lookalikes_to_the_real_anchor() {
        assert_eq!(find_anchor_open("<abbr>x</abbr><a href=u>"), Some(14));
        assert_eq!(find_anchor_open("a < a <a>"), Some(6));
    }

    // -- extract_href --------------------------------------------------------

    #[test]
    fn extract_href_handles_each_quoting_style() {
        assert_eq!(
            extract_href(r#"<a href="https://x/y">"#).as_deref(),
            Some("https://x/y")
        );
        assert_eq!(
            extract_href("<a href='https://x/y'>").as_deref(),
            Some("https://x/y")
        );
        assert_eq!(
            extract_href("<a href=https://x/y>").as_deref(),
            Some("https://x/y")
        );
        assert_eq!(
            extract_href("<a href=https://x/y rel=nofollow>").as_deref(),
            Some("https://x/y")
        );
        assert_eq!(
            extract_href(r#"<a class="c" href="u">"#).as_deref(),
            Some("u")
        );
    }

    #[test]
    fn extract_href_returns_none_without_a_usable_href() {
        assert_eq!(extract_href("<a>"), None);
        assert_eq!(extract_href("<a name=\"x\">"), None);
        assert_eq!(extract_href("<a href="), None);
        // Unterminated quoted value.
        assert_eq!(extract_href("<a href=\"oops>"), None);
    }

    #[test]
    fn extract_href_empty_quoted_value_is_empty_string() {
        assert_eq!(extract_href("<a href=\"\">").as_deref(), Some(""));
    }

    // -- derive_mentions edge cases beyond mod.rs ---------------------------

    #[test]
    fn derive_mentions_dedups_repeated_user() {
        let html = r#"<a href="https://matrix.to/#/@a:x.org">A</a> and <a href="https://matrix.to/#/@a:x.org">A</a>"#;
        let (m, out) = derive_mentions(html);
        let m = m.unwrap();
        assert_eq!(m.user_ids.len(), 1);
        assert!(!m.room);
        assert_eq!(out, html);
    }

    #[test]
    fn derive_mentions_ignores_room_and_event_permalinks() {
        let html = r#"<a href="https://matrix.to/#/!room:x.org">r</a><a href="https://matrix.to/#/#alias:x.org">a</a>"#;
        let (m, out) = derive_mentions(html);
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert_eq!(out, html);
    }

    #[test]
    fn derive_mentions_accepts_single_quoted_and_unquoted_hrefs() {
        let (m, _) = derive_mentions("<a href='https://matrix.to/#/@a:x.org'>A</a>");
        assert_eq!(m.unwrap().user_ids.len(), 1);
        let (m, _) = derive_mentions("<a href=https://matrix.to/#/@b:x.org>B</a>");
        assert_eq!(m.unwrap().user_ids.len(), 1);
    }

    #[test]
    fn derive_mentions_room_sentinel_keeps_surrounding_text() {
        let (m, out) =
            derive_mentions(r#"hey <a href="https://matrix.to/#/@room">@room</a>, look"#);
        assert!(m.unwrap().room);
        assert_eq!(out, "hey @room, look");
    }

    #[test]
    fn derive_mentions_invalid_user_id_adds_no_mention_but_keeps_anchor() {
        let html = r#"<a href="https://matrix.to/#/@not a user">x</a>"#;
        let (m, out) = derive_mentions(html);
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert_eq!(out, html);
    }

    #[test]
    fn derive_mentions_unterminated_open_tag_is_preserved() {
        let (m, out) = derive_mentions("text <a href=\"x\"");
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert_eq!(out, "text <a href=\"x\"");
    }

    #[test]
    fn derive_mentions_unclosed_anchor_still_scans_the_rest() {
        let html = r#"<a href="u">no close <a href="https://matrix.to/#/@room">@room</a>"#;
        let (m, out) = derive_mentions(html);
        // The first anchor is never closed; its would-be </a> belongs to the
        // sentinel, which must still be recognised and rewritten.
        assert!(m.unwrap().room);
        assert_eq!(out, r#"<a href="u">no close @room"#);
    }

    #[test]
    fn derive_mentions_empty_input() {
        let (m, out) = derive_mentions("");
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
        assert_eq!(out, "");
    }

    // -- build_thread_message_content ---------------------------------------

    fn root() -> matrix_sdk::ruma::OwnedEventId {
        event_id!("$root:x.org").to_owned()
    }

    #[test]
    fn thread_content_plain_body_has_fallback_relation() {
        let msg = build_thread_message_content("hi", "", root(), None);
        assert!(
            matches!(msg.msgtype, MessageType::Text(ref t) if t.body == "hi" && t.formatted.is_none())
        );
        let Some(Relation::Thread(t)) = &msg.relates_to else {
            panic!("expected thread relation");
        };
        assert_eq!(t.event_id, root());
        let in_reply = t.in_reply_to.as_ref().expect("fallback in_reply_to");
        assert_eq!(in_reply.event_id, root());
        assert!(t.is_falling_back);
        assert!(msg
            .mentions
            .is_some_and(|m| m.user_ids.is_empty() && !m.room));
    }

    #[test]
    fn thread_content_reply_is_not_a_fallback() {
        let reply = event_id!("$reply:x.org").to_owned();
        let msg = build_thread_message_content("hi", "", root(), Some(reply.clone()));
        let Some(Relation::Thread(t)) = &msg.relates_to else {
            panic!("expected thread relation");
        };
        assert_eq!(t.event_id, root());
        assert_eq!(t.in_reply_to.as_ref().unwrap().event_id, reply);
        assert!(!t.is_falling_back);
    }

    #[test]
    fn thread_content_derives_mentions_and_uses_rewritten_html() {
        let html = r#"<a href="https://matrix.to/#/@a:x.org">A</a> <a href="https://matrix.to/#/@room">@room</a>"#;
        let msg = build_thread_message_content("A @room", html, root(), None);
        let m = msg.mentions.expect("mentions derived");
        assert!(m.room);
        assert_eq!(m.user_ids.len(), 1);
        let MessageType::Text(t) = msg.msgtype else {
            panic!("expected text");
        };
        let formatted = t.formatted.expect("html body").body;
        assert!(formatted.contains("@room") && !formatted.contains("matrix.to/#/@room"));
        assert!(formatted.contains("matrix.to/#/@a:x.org"));
    }

    #[test]
    fn a_media_reply_mentions_the_author_but_a_thread_fallback_does_not() {
        use matrix_sdk::ruma::events::room::message::AddMentions;
        let mentions = |reply: &str, root: &str| {
            matches!(
                build_media_reply(reply, root)
                    .unwrap()
                    .unwrap()
                    .add_mentions,
                AddMentions::Yes
            )
        };
        assert!(mentions("$e:x.org", ""));
        assert!(mentions("$e:x.org", "$root:x.org"));
        assert!(!mentions("", "$root:x.org"));
    }

    #[test]
    fn a_sticker_reply_carries_the_author_mention() {
        let author = matrix_sdk::ruma::user_id!("@a:x.org").to_owned();
        let v = sticker_reply_content(serde_json::json!({ "body": "s" }), Some(author));
        assert_eq!(v["m.mentions"]["user_ids"], serde_json::json!(["@a:x.org"]));
        assert_eq!(v["body"], "s");
        let v = sticker_reply_content(serde_json::json!({}), None);
        assert_eq!(v["m.mentions"], serde_json::json!({}));
    }

    // -- build_media_reply ---------------------------------------------------

    #[test]
    fn media_reply_none_when_neither_reply_nor_thread() {
        assert!(build_media_reply("", "").unwrap().is_none());
    }

    #[test]
    fn media_reply_plain_reply_is_unthreaded() {
        let r = build_media_reply("$e:x.org", "").unwrap().unwrap();
        assert_eq!(r.event_id.as_str(), "$e:x.org");
        assert!(matches!(r.enforce_thread, EnforceThread::Unthreaded));
    }

    #[test]
    fn media_reply_thread_without_reply_targets_the_root_not_within_thread() {
        let r = build_media_reply("", "$root:x.org").unwrap().unwrap();
        assert_eq!(r.event_id.as_str(), "$root:x.org");
        assert!(matches!(
            r.enforce_thread,
            EnforceThread::Threaded(ReplyWithinThread::No)
        ));
    }

    #[test]
    fn media_reply_thread_with_reply_targets_the_reply_within_thread() {
        let r = build_media_reply("$reply:x.org", "$root:x.org")
            .unwrap()
            .unwrap();
        assert_eq!(r.event_id.as_str(), "$reply:x.org");
        assert!(matches!(
            r.enforce_thread,
            EnforceThread::Threaded(ReplyWithinThread::Yes)
        ));
    }

    #[test]
    fn media_reply_rejects_malformed_event_ids() {
        for (reply, thread) in [
            ("not an event id", ""),
            ("", "not an event id"),
            ("bad id", "$r:x"),
        ] {
            let e = build_media_reply(reply, thread).err().expect("must fail");
            assert!(e.starts_with("invalid reply event id"), "{e}");
        }
    }

    // -- parse_image_info ----------------------------------------------------

    #[test]
    fn parse_image_info_empty_and_braces_give_defaults() {
        for input in ["", "{}"] {
            let i = ClientFfi::parse_image_info(input);
            assert!(i.width.is_none() && i.height.is_none() && i.mimetype.is_none());
        }
    }

    #[test]
    fn parse_image_info_reads_standard_fields() {
        let i =
            ClientFfi::parse_image_info(r#"{"w":640,"h":480,"mimetype":"image/png","size":123}"#);
        assert_eq!(i.width.map(u64::from), Some(640));
        assert_eq!(i.height.map(u64::from), Some(480));
        assert_eq!(i.mimetype.as_deref(), Some("image/png"));
        assert_eq!(i.size.map(u64::from), Some(123));
    }

    #[test]
    fn parse_image_info_invalid_json_falls_back_to_defaults() {
        for input in ["not json", "[1,2]", r#"{"w":"wide"}"#] {
            let i = ClientFfi::parse_image_info(input);
            assert!(i.width.is_none() && i.mimetype.is_none(), "{input}");
        }
    }

    // -- pick_thread_receipt_target extras -----------------------------------

    #[test]
    fn receipt_target_acked_unrelated_to_list_latest_has_zero_ts() {
        let root: &EventId = event_id!("$root:x.org");
        let acked: &EventId = event_id!("$acked:x.org");
        let latest: &EventId = event_id!("$latest:x.org");
        let (t, ts) = pick_thread_receipt_target(root, Some(acked), Some((latest, 99)));
        assert_eq!(t, acked);
        assert_eq!(ts, 0);
    }

    #[test]
    fn receipt_target_with_nothing_known_is_the_root_at_ts_zero() {
        let root: &EventId = event_id!("$root:x.org");
        let (t, ts) = pick_thread_receipt_target(root, None, None);
        assert_eq!(t, root);
        assert_eq!(ts, 0);
    }
}

#[cfg(test)]
mod gallery_fallback_body_tests {
    use super::gallery_fallback_body;

    #[test]
    fn uses_caption_when_present() {
        assert_eq!(gallery_fallback_body("vacation pics", 5), "vacation pics");
    }

    #[test]
    fn synthesizes_singular_when_no_caption() {
        assert_eq!(gallery_fallback_body("", 1), "Sent 1 item");
    }

    #[test]
    fn synthesizes_plural_when_no_caption() {
        assert_eq!(gallery_fallback_body("", 5), "Sent 5 items");
    }
}

#[cfg(test)]
mod gallery_strip_tests {
    use super::{strip_gallery_item_bytes, strip_owned, StripScope};

    const TIFF: &[u8] = include_bytes!("../../tests/fixtures/meta/meta.tif");
    const SVG: &[u8] = include_bytes!("../../tests/fixtures/meta/meta.svg");

    fn has(b: &[u8], needle: &[u8]) -> bool {
        b.windows(needle.len()).any(|w| w == needle)
    }

    #[test]
    fn gallery_images_are_stripped_files_only_if_photos_audio_video_never() {
        assert!(has(TIFF, b"SECRETMAKE"));
        // An image item gets the full stripper (content decides, not the mime).
        assert!(!has(
            &strip_gallery_item_bytes("image", TIFF.to_vec(), "application/octet-stream").unwrap(),
            b"SECRETMAKE"
        ));
        // A photo container that can't be parsed is refused, not sent as is.
        let broken = b"\xFF\xD8\xFF\xE1\xFF\xFFGPS".to_vec();
        assert!(strip_gallery_item_bytes("file", broken, "image/jpeg").is_err());
        // A file item that is not a photo container is sent byte-identical.
        assert_eq!(
            strip_gallery_item_bytes("file", TIFF.to_vec(), "image/tiff").unwrap(),
            TIFF
        );
        assert_eq!(
            strip_gallery_item_bytes("file", SVG.to_vec(), "image/svg+xml").unwrap(),
            SVG
        );
        for kind in ["audio", "video"] {
            assert_eq!(
                strip_gallery_item_bytes(kind, TIFF.to_vec(), "image/tiff").unwrap(),
                TIFF,
                "{kind}"
            );
        }
        // Nothing to strip: bytes come back unchanged.
        assert_eq!(
            strip_gallery_item_bytes("image", b"plain".to_vec(), "image/png").unwrap(),
            b"plain"
        );
    }

    #[test]
    fn upload_helper_scopes_match_the_send_paths() {
        // send_image_async / send_file_async both go through strip_owned.
        assert!(!has(
            &strip_owned(TIFF.to_vec(), "image/tiff", StripScope::Image),
            b"SECRETMAKE"
        ));
        assert_eq!(
            strip_owned(TIFF.to_vec(), "image/tiff", StripScope::File),
            TIFF
        );
    }
}

/// The fallback names and links for forwarding `envelope`, resolved for the
/// message the forward points at: the original's when `envelope` is itself a
/// forward. The sender's name comes from the source room's member store (no
/// network), else it is the user ID.
///
/// Only the source room is consulted. A received forward's origin room ID is
/// whatever its sender wrote, so looking that room up would let a crafted
/// forward pull names and `via` servers out of any room we're in and into the
/// room we forward to.
#[cfg(not(test))]
async fn forward_fallback_ctx(
    source_room: &matrix_sdk::Room,
    envelope: &serde_json::Value,
) -> crate::msc::msc4553::FallbackCtx {
    use matrix_sdk::ruma::{OwnedEventId, OwnedRoomId, OwnedUserId};

    let origin = crate::msc::msc4553::origin_of(envelope);
    let origin_room_id = origin.room_id.and_then(|r| r.parse::<OwnedRoomId>().ok());
    let origin_is_source = origin_room_id.as_deref() == Some(source_room.room_id());

    let sender = origin
        .sender
        .as_deref()
        .and_then(|s| s.parse::<OwnedUserId>().ok());
    let sender_label = match (&sender, &origin.sender) {
        (Some(uid), _) => {
            let name = match source_room.get_member_no_sync(uid).await {
                Ok(Some(member)) => member.display_name().map(str::to_owned),
                _ => None,
            };
            Some(name.unwrap_or_else(|| uid.to_string()))
        }
        (None, raw) => raw.clone(),
    };
    let sender_label = sender_label.map(|n| crate::text_utils::strip_bidi_overrides(&n));
    // A received forward's claim of who wrote it is only its sender's word.
    // Check it against the source room before repeating it.
    let claimed_id = origin
        .event_id
        .as_deref()
        .and_then(|e| e.parse::<OwnedEventId>().ok());
    let original = match &claimed_id {
        Some(id) if origin_is_source && !crate::msc::msc4553::may_name_origin(envelope, None) => {
            source_room.event(id, None).await.ok().and_then(|ev| {
                serde_json::from_str::<serde_json::Value>(ev.raw().json().get()).ok()
            })
        }
        _ => None,
    };
    let verified = crate::msc::msc4553::may_name_origin(envelope, original.as_ref());
    let sender_label = sender_label.filter(|_| verified);

    let event_id = origin.event_id.and_then(|e| e.parse::<OwnedEventId>().ok());
    let event_permalink = match (origin_room_id, event_id) {
        (Some(room_id), Some(event_id)) => {
            // `via` servers only for the room being forwarded from; any other
            // origin gets a plain link.
            let routed = if origin_is_source {
                source_room
                    .matrix_to_event_permalink(event_id.clone())
                    .await
                    .ok()
            } else {
                None
            };
            Some(routed.unwrap_or_else(|| room_id.matrix_to_event_uri(event_id)))
        }
        _ => None,
    };
    crate::msc::msc4553::FallbackCtx {
        sender_label,
        sender_permalink: sender
            .filter(|_| verified)
            .map(|u| u.matrix_to_uri().to_string()),
        event_permalink: event_permalink.map(|u| u.to_string()),
    }
}

/// What `forward_event` sends for a source event that is not a message or
/// sticker (those go through `msc4553::build_forward`): its type and content.
///
/// In practice that is polls, which are copied plainly. An edited poll sends
/// the newest edit's `m.new_content` (the bundled edit under
/// `unsigned.m.relations.m.replace`, already validated by `forward_event`),
/// not the original. `m.mentions` is
/// dropped so the forward doesn't ping the original recipients again. An
/// undecrypted `m.room.encrypted` event is refused rather than forwarded as
/// ciphertext.
fn forwardable_content(
    envelope: &serde_json::Value,
) -> Result<(String, serde_json::Value), String> {
    let event_type = envelope["type"]
        .as_str()
        .ok_or_else(|| "missing event type".to_owned())?;
    match event_type {
        "m.room.message" | "m.sticker" | "m.poll.start" => {}
        "m.room.encrypted" => {
            return Err("this message could not be decrypted, so it can't be forwarded".into())
        }
        other => return Err(format!("{other} events can't be forwarded")),
    }

    let mut content = crate::event_json::latest_content(envelope);
    if let Some(obj) = content.as_object_mut() {
        obj.remove("m.relates_to");
        obj.remove("m.mentions");
    }
    Ok((event_type.to_owned(), content))
}

/// MSC1767 waveform samples (0–1024) as f32 in 0.0–1.0. A sample above 1024 is
/// clamped to 1024 first, so no value leaves above 1.0. At most 256 samples are kept.
fn normalise_waveform(waveform: &[u16]) -> Vec<f32> {
    waveform
        .iter()
        .take(256)
        .map(|&v| f32::from(v.min(1024)) / 1024.0)
        .collect()
}

#[cfg(test)]
mod waveform_tests {
    use super::normalise_waveform;

    #[test]
    fn values_are_scaled_clamped_and_capped() {
        assert_eq!(normalise_waveform(&[0, 512, 1024]), vec![0.0, 0.5, 1.0]);
        // Above the documented range: clamped, never above 1.0.
        assert_eq!(normalise_waveform(&[4096, 2000]), vec![1.0, 1.0]);
        // At most 256 samples are kept.
        let long = vec![1u16; 300];
        assert_eq!(normalise_waveform(&long).len(), 256);
        assert!(normalise_waveform(&[]).is_empty());
    }
}

#[cfg(test)]
mod forwardable_content_tests {
    use super::forwardable_content;
    use serde_json::json;

    #[test]
    fn edited_message_forwards_the_latest_text_without_mentions() {
        let ev = json!({
            "type": "m.room.message",
            "content": { "msgtype": "m.text", "body": "* new", "m.relates_to": { "rel_type": "m.replace", "event_id": "$o" },
                         "m.new_content": { "msgtype": "m.text", "body": "new", "m.mentions": { "user_ids": ["@a:x"] } } },
            "sender": "@o:x",
            "unsigned": { "m.relations": { "m.replace": { "sender": "@o:x", "content": { "m.new_content": { "msgtype": "m.text", "body": "newest", "m.mentions": { "user_ids": ["@a:x"] } } } } } }
        });
        let (ty, content) = forwardable_content(&ev).unwrap();
        assert_eq!(ty, "m.room.message");
        assert_eq!(content["body"], "newest");
        assert!(content.get("m.mentions").is_none());
        assert!(content.get("m.relates_to").is_none());
    }

    #[test]
    fn plain_message_keeps_its_content_and_loses_mentions() {
        let ev = json!({
            "type": "m.room.message",
            "content": { "msgtype": "m.text", "body": "hi", "m.mentions": { "user_ids": ["@a:x"] } }
        });
        let (_, content) = forwardable_content(&ev).unwrap();
        assert_eq!(content, json!({ "msgtype": "m.text", "body": "hi" }));
    }

    #[test]
    fn undecrypted_and_other_event_types_are_refused() {
        let enc = json!({ "type": "m.room.encrypted", "content": { "ciphertext": "x" } });
        assert!(forwardable_content(&enc).is_err());
        let call = json!({ "type": "org.matrix.msc3401.call.member", "content": {} });
        assert!(forwardable_content(&call).is_err());
        let redaction = json!({ "type": "m.reaction", "content": {} });
        assert!(forwardable_content(&redaction).is_err());
    }

    #[test]
    fn a_bundled_edit_by_someone_else_is_not_forwarded() {
        let ev = json!({
            "type": "m.room.message",
            "sender": "@o:x",
            "content": { "msgtype": "m.text", "body": "original" },
            "unsigned": { "m.relations": { "m.replace": { "sender": "@evil:x", "content": {
                "m.new_content": { "msgtype": "m.text", "body": "forged" } } } } }
        });
        assert_eq!(forwardable_content(&ev).unwrap().1["body"], "original");
    }

    #[test]
    fn sticker_and_poll_are_forwarded() {
        let sticker =
            json!({ "type": "m.sticker", "content": { "body": "s", "url": "mxc://x/y" } });
        assert_eq!(forwardable_content(&sticker).unwrap().0, "m.sticker");
        let poll = json!({ "type": "m.poll.start", "content": { "m.poll": {} } });
        assert_eq!(forwardable_content(&poll).unwrap().0, "m.poll.start");
    }
}

#[cfg(test)]
mod caption_tests {
    use super::{apply_caption_html, build_caption};
    use serde_json::json;

    const ALICE: &str = r#"<a href="https://matrix.to/#/@alice:x.org">Alice</a>"#;

    #[test]
    fn empty_caption_has_no_caption() {
        assert!(build_caption("", "").is_none());
        assert!(build_caption("", "<b>x</b>").is_none());
    }

    #[test]
    fn plain_caption_without_html() {
        let (c, m) = build_caption("hello", "").unwrap();
        assert_eq!(c.body, "hello");
        assert!(c.formatted.is_none());
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
    }

    #[test]
    fn markdown_html_is_kept() {
        let (c, m) = build_caption("**hi**", "<strong>hi</strong>").unwrap();
        assert_eq!(c.body, "**hi**");
        assert_eq!(c.formatted.unwrap().body, "<strong>hi</strong>");
        assert!(m.is_some_and(|m| m.user_ids.is_empty() && !m.room));
    }

    #[test]
    fn user_mention_anchor_yields_mentions() {
        let html = format!("{ALICE}: hi");
        let (c, m) = build_caption("Alice: hi", &html).unwrap();
        assert_eq!(c.formatted.unwrap().body, html);
        let ids: Vec<String> = m.unwrap().user_ids.iter().map(|u| u.to_string()).collect();
        assert_eq!(ids, ["@alice:x.org"]);
    }

    #[test]
    fn room_mention_sets_room_and_strips_sentinel() {
        let (c, m) = build_caption(
            "@room hi",
            r#"<a href="https://matrix.to/#/@room">@room</a> hi"#,
        )
        .unwrap();
        assert!(m.unwrap().room);
        assert_eq!(c.formatted.unwrap().body, "@room hi");
    }

    #[test]
    fn apply_caption_html_adds_format_and_mentions() {
        let mut content = json!({ "msgtype": "m.image", "body": "Alice: hi" });
        apply_caption_html(&mut content, "Alice: hi", &format!("{ALICE}: hi"));
        assert_eq!(content["format"], "org.matrix.custom.html");
        assert_eq!(content["formatted_body"], format!("{ALICE}: hi"));
        assert_eq!(content["m.mentions"]["user_ids"], json!(["@alice:x.org"]));
    }

    #[test]
    fn apply_caption_html_without_mentions_attaches_an_empty_set() {
        let mut content = json!({ "body": "**hi**" });
        apply_caption_html(&mut content, "**hi**", "<strong>hi</strong>");
        assert_eq!(content["formatted_body"], "<strong>hi</strong>");
        assert_eq!(content["m.mentions"], json!({}));
    }

    #[test]
    fn apply_caption_html_is_a_no_op_for_plain_or_empty() {
        let mut content = json!({ "body": "hi" });
        apply_caption_html(&mut content, "hi", "");
        apply_caption_html(&mut content, "", "<b>x</b>");
        assert_eq!(content, json!({ "body": "hi" }));
    }
}

#[cfg(test)]
mod encoded_mention_tests {
    #[test]
    fn a_percent_encoded_user_id_is_mentioned() {
        let (mentions, _) =
            super::derive_mentions(r#"<a href="https://matrix.to/#/@a%3Fb:x.org">A</a>"#);
        let ids = mentions.expect("a mention").user_ids;
        assert_eq!(ids.iter().next().map(|u| u.as_str()), Some("@a?b:x.org"));
    }
}
