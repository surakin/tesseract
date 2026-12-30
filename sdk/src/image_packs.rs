//! MSC2545 image pack aggregation.
//!
//! Surfaces four sources as a single `Vec<ImagePack>` cache:
//!   * account_data `im.ponies.user_emotes` / `m.image_pack` — the user's
//!     personal pack (de facto extension; not in merged MSC2545 text but used
//!     by Element/Cinny and our "Saved Stickers" feature relies on it).
//!   * account_data `im.ponies.emote_rooms` / `m.image_pack.rooms` — the list
//!     of (room_id, state_key) pairs the user has globally enabled.
//!   * room state `im.ponies.room_emotes` / `m.room.image_pack` at each
//!     referenced state_key.
//!   * room state `im.ponies.room_emotes` / `m.room.image_pack` from ALL other
//!     joined rooms (implicit membership packs, deduped against the explicit
//!     subscription list above). Display name falls back to the room name when
//!     the pack doesn't carry its own `pack.display_name`.
//!
//! Per spec: when `pack.usage` is absent/empty, BOTH `sticker` and `emoticon`
//! are allowed. Ruma's stabilization of MSC2545 (as `m.room.image_pack`)
//! dropped the pre-stabilization per-image `usage` override field, so a
//! per-image `usage` key (still written by some older `im.ponies.*` clients)
//! is no longer read on the way in — only pack-level `usage` applies.
//!
//! Every pair above has a stable and an unstable (`im.ponies.*`) event type.
//! Reads load BOTH and combine them via [`merge_pack_contents`] rather than
//! stopping at the first one found, so a room or account that has only
//! partially migrated from the unstable name to the stable one (or vice
//! versa) never loses images that live under just one of the two.

use ruma::events::room::image_pack::{
    ImagePackImage as RumaPackImage, ImagePackMeta as RumaPackInfo, PackUsage as RumaPackUsage,
};
use ruma::MxcUri;
use serde::{Deserialize, Serialize};
use serde_json::Value;
use std::collections::BTreeSet;

fn empty_object() -> Value {
    Value::Object(serde_json::Map::new())
}

/// `mxc://server/media-id` validator, delegating to ruma's spec-compliant
/// grammar check (server-name syntax, non-empty media-id) rather than a
/// hand-rolled non-empty-string check. Pack URLs come from arbitrary
/// (possibly hostile) homeservers and flow over the FFI to the C++ image
/// cache; anything that is not a well-formed mxc URI (`http://`,
/// `javascript:`, …) must never reach that layer.
pub fn is_valid_mxc(s: &str) -> bool {
    <&MxcUri>::from(s).is_valid()
}

/// Wire representation of a single image entry in an MSC2545 image pack
/// (`images.<shortcode>`). Unknown keys are round-tripped through `extra`
/// so data written by other clients survives a Tesseract upsert.
#[derive(Debug, Clone, Serialize, Deserialize, Default)]
pub struct PackImage {
    pub url: String,

    #[serde(skip_serializing_if = "String::is_empty", default)]
    pub body: String,

    #[serde(default = "empty_object")]
    pub info: Value,

    #[serde(skip_serializing_if = "Option::is_none", default)]
    pub usage: Option<Vec<String>>,

    #[serde(
        rename = "im.tesseract.favorite",
        skip_serializing_if = "Option::is_none",
        default
    )]
    pub favorite: Option<bool>,

    #[serde(flatten)]
    pub extra: serde_json::Map<String, Value>,
}

fn decode_usage<'a>(iter: impl Iterator<Item = &'a str>) -> u8 {
    let mask = iter.fold(0u8, |m, s| match s {
        "sticker" => m | USAGE_STICKER,
        "emoticon" => m | USAGE_EMOTICON,
        _ => m,
    });
    if mask == 0 {
        USAGE_ANY
    } else {
        mask
    }
}

pub const USAGE_STICKER: u8 = 1 << 0;
pub const USAGE_EMOTICON: u8 = 1 << 1;
pub const USAGE_ANY: u8 = USAGE_STICKER | USAGE_EMOTICON;

/// Inverse of `decode_usage`/`usage_set_to_mask` — encodes a usage bitmask
/// back into MSC2545's `pack.usage` array shape. Empty for `USAGE_ANY`
/// (rather than `["sticker","emoticon"]`), matching the spec's "missing/
/// empty means any" convention on the way out, not just on read.
pub fn usage_mask_to_strs(mask: u8) -> Vec<&'static str> {
    if mask & USAGE_STICKER != 0 && mask & USAGE_EMOTICON != 0 {
        return Vec::new();
    }
    let mut out = Vec::new();
    if mask & USAGE_STICKER != 0 {
        out.push("sticker");
    }
    if mask & USAGE_EMOTICON != 0 {
        out.push("emoticon");
    }
    out
}

// MSC2545 (merged) defines stable types for the per-room pack and the
// enabled-rooms list, each with an `im.ponies.*` unstable equivalent. It
// does NOT define a personal account-data pack at all — `im.ponies.user_emotes`
// is a de-facto Element/Cinny extension with no stable name, so it has a
// single identifier.
pub const TYPE_USER_PACK: &str = "im.ponies.user_emotes";

pub const TYPE_EMOTE_ROOMS_STABLE: &str = "m.image_pack.rooms";
pub const TYPE_EMOTE_ROOMS_UNSTABLE: &str = "im.ponies.emote_rooms";
pub const TYPE_ROOM_PACK_STABLE: &str = "m.room.image_pack";
pub const TYPE_ROOM_PACK_UNSTABLE: &str = "im.ponies.room_emotes";

/// The two MSC2545 types that have a stable form. Reads probe both and
/// combine the results with [`merge_pack_contents`] — **unstable first** as
/// the merge's `primary` side, since most homeservers and rooms still only
/// carry the `im.ponies.*` names and it keeps existing shortcode-collision
/// behavior unchanged. Switch the order once the ecosystem has broadly
/// adopted `m.image_pack.*` / `m.room.image_pack`.
pub const EMOTE_ROOMS_TYPES: [&str; 2] = [TYPE_EMOTE_ROOMS_UNSTABLE, TYPE_EMOTE_ROOMS_STABLE];
pub const ROOM_PACK_TYPES: [&str; 2] = [TYPE_ROOM_PACK_UNSTABLE, TYPE_ROOM_PACK_STABLE];

const ROOM_PACK_TYPES_STABLE_ONLY: [&str; 1] = [TYPE_ROOM_PACK_STABLE];
const EMOTE_ROOMS_TYPES_STABLE_ONLY: [&str; 1] = [TYPE_EMOTE_ROOMS_STABLE];

/// Which room-pack event type(s) to read/write. `legacy_compat = true`
/// (default — the "Use historical MSC2545 compatibility" setting) probes/
/// writes both `im.ponies.room_emotes` and `m.room.image_pack`, matching
/// pre-flag behavior. `false` is a stricter stable-only mode.
pub fn room_pack_types(legacy_compat: bool) -> &'static [&'static str] {
    if legacy_compat {
        &ROOM_PACK_TYPES
    } else {
        &ROOM_PACK_TYPES_STABLE_ONLY
    }
}

/// Same as [`room_pack_types`] for the `m.image_pack.rooms` /
/// `im.ponies.emote_rooms` subscription-list account data.
pub fn emote_rooms_types(legacy_compat: bool) -> &'static [&'static str] {
    if legacy_compat {
        &EMOTE_ROOMS_TYPES
    } else {
        &EMOTE_ROOMS_TYPES_STABLE_ONLY
    }
}

/// Tesseract-private flag stored alongside image entries to mark favorites.
/// Spec is open about unknown keys; other clients ignore it.
pub const FAVORITE_KEY: &str = "im.tesseract.favorite";

#[derive(Debug, Clone, PartialEq, Eq)]
pub enum PackSource {
    User,
    Room { room_id: String, state_key: String },
}

#[derive(Debug, Clone, PartialEq)]
pub struct ImageEntry {
    pub shortcode: String,
    pub url: String,
    pub body: String,
    /// JSON-serialised `info` object — `"{}"` when the entry has no info.
    pub info_json: String,
    /// Bitmask of `USAGE_STICKER` and `USAGE_EMOTICON`. Always non-zero.
    pub usage: u8,
    pub favorite: bool,
}

#[derive(Debug, Clone, PartialEq)]
pub struct ImagePack {
    pub id: String,
    pub display_name: String,
    pub avatar_url: String,
    pub attribution: String,
    pub usage: u8,
    pub source: PackSource,
    pub images: Vec<ImageEntry>,
    /// True only for `PackSource::Room` packs whose `(room_id, state_key)`
    /// appears in the user's explicit `m.image_pack.rooms` /
    /// `im.ponies.emote_rooms` account data, as opposed to being visible
    /// only because the user is joined to the source room. Always `false`
    /// for `PackSource::User` (subscription has no meaning there).
    pub is_subscribed: bool,
    /// Which room-pack event type(s) contributed to this pack's (merged)
    /// content. Both `false` for the personal pack, which has no stable form.
    pub from_stable: bool,
    pub from_unstable: bool,
    /// Ids of stable packs whose images are a superset of this
    /// unstable-only pack's images, filled by [`mark_unstable_duplicates`].
    /// Pickers hide this pack when one of them is shown alongside it.
    pub covered_by: Vec<String>,
}

impl ImagePack {
    pub fn source_kind(&self) -> &'static str {
        match self.source {
            PackSource::User => "user",
            PackSource::Room { .. } => "room",
        }
    }
    pub fn source_room(&self) -> &str {
        match &self.source {
            PackSource::Room { room_id, .. } => room_id,
            _ => "",
        }
    }
    pub fn source_state_key(&self) -> &str {
        match &self.source {
            PackSource::Room { state_key, .. } => state_key,
            _ => "",
        }
    }
}

/// Decode ruma's typed `PackUsage` set into a bitmask — used for pack-level
/// `usage`, parsed via ruma's `ImagePackMeta` below. An empty set is "any
/// usage allowed" per spec. `PackUsage` is a forwards-compatible
/// `StringEnum` (`_Custom` catches unrecognized values), so an
/// unknown-only set also falls through to `USAGE_ANY` via `decode_usage`.
fn usage_set_to_mask(set: &BTreeSet<RumaPackUsage>) -> u8 {
    if set.is_empty() {
        return USAGE_ANY;
    }
    decode_usage(set.iter().filter_map(|u| match u {
        RumaPackUsage::Emoticon => Some("emoticon"),
        RumaPackUsage::Sticker => Some("sticker"),
        _ => None,
    }))
}

/// Parse the `content` of an image pack event (user account_data, or
/// `m.room.image_pack` state) into an `ImagePack`.
///
/// Returns `None` when `images` is missing or not an object — per spec
/// `images` is required; a content lacking it is malformed and the pack is
/// discarded rather than surfaced as empty.
///
/// Pack-level metadata (`display_name`/`avatar_url`/`attribution`/`usage`)
/// is parsed via ruma's typed `room::image_pack::ImagePackMeta` (stable
/// `m.room.image_pack`) rather than hand-rolled `Value` digging — there's no
/// Tesseract-private extension at this level, so ruma's type is a safe
/// drop-in.
///
/// Per-image parsing uses ruma's typed `ImagePackImage` for `url`/`body`/
/// `info` only. Two things it does NOT cover, both intentional:
///   * `favorite` (`im.tesseract.favorite`) has no ruma equivalent, but no
///     code path can ever set it true: save_sticker_to_user_pack always
///     passes favorite=None, and toggle_favorite_sticker (the only
///     function that CAN set it true) has zero UI call sites in any
///     shell. So a permanently-false projection here is not a behavior
///     change, just an honest reflection of dead functionality.
///   * per-image `usage` — the stabilized `ImagePackImage` type has no such
///     field at all (dropped when MSC2545 was merged as `m.room.image_pack`),
///     so a per-image override is no longer read; only pack-level `usage`
///     applies to every image in the pack.
/// `info` round-trips through ruma's typed `ImageInfo` rather than a raw
/// Value — fine because `ImageEntry::info_json` is pass-through data for an
/// OUTGOING m.sticker send (see send_sticker call sites), never displayed or
/// parsed by Tesseract itself, and ImageInfo covers every well-known field a
/// sticker's info block would carry.
pub fn parse_pack_content(id: String, source: PackSource, content: &Value) -> Option<ImagePack> {
    let images_obj = content.get("images")?.as_object()?;
    let pack_info: Option<RumaPackInfo> = content
        .get("pack")
        .and_then(|p| serde_json::from_value(p.clone()).ok());

    let display_name = pack_info
        .as_ref()
        .and_then(|p| p.display_name.clone())
        .unwrap_or_default();
    let avatar_url = pack_info
        .as_ref()
        .and_then(|p| p.avatar_url.as_ref())
        .map(|u| u.to_string())
        .filter(|u| is_valid_mxc(u))
        .unwrap_or_default();
    let attribution = pack_info
        .as_ref()
        .and_then(|p| p.attribution.clone())
        .unwrap_or_default();
    let pack_usage = pack_info
        .as_ref()
        .map(|p| usage_set_to_mask(&p.usage))
        .unwrap_or(USAGE_ANY);

    // The WRITE path (upsert_image_into_user_pack, below) is unaffected and
    // keeps Tesseract's own flatten-preserving PackImage — merging a new/
    // updated entry into an existing JSON blob must not drop unknown fields
    // another client wrote for that same image, which is an independent
    // concern from anything above.
    let mut entries: Vec<ImageEntry> = Vec::with_capacity(images_obj.len());
    for (shortcode, img) in images_obj {
        // An `info` another client wrote off-spec costs the info, not the image.
        let parsed = serde_json::from_value::<RumaPackImage>(img.clone()).or_else(|e| {
            let mut bare = img.clone();
            if let Some(map) = bare.as_object_mut() {
                map.remove("info");
            }
            serde_json::from_value(bare).map_err(|_| e)
        });
        let Ok(pack_img) = parsed else {
            continue;
        };
        let url = pack_img.url.to_string();
        if !is_valid_mxc(&url) {
            continue;
        }
        let info_json = pack_img
            .info
            .as_ref()
            .and_then(|i| serde_json::to_string(i).ok())
            .unwrap_or_else(|| "{}".to_owned());
        entries.push(ImageEntry {
            shortcode: shortcode.clone(),
            url,
            body: pack_img.body.unwrap_or_default(),
            info_json,
            usage: pack_usage,
            favorite: false,
        });
    }

    Some(ImagePack {
        id,
        display_name,
        avatar_url,
        attribution,
        usage: pack_usage,
        source,
        images: entries,
        is_subscribed: false,
        from_stable: false,
        from_unstable: false,
        covered_by: Vec::new(),
    })
}

/// One image as the pack editor hands it back.
pub struct PackImageEdit {
    pub shortcode: String,
    pub url: String,
    pub body: String,
    /// The image's `info` object as JSON; `{}` when unknown.
    pub info_json: String,
}

/// Keys of an `ImageInfo` that earlier versions wrote at entry level.
const INFO_KEYS: [&str; 6] = [
    "w",
    "h",
    "mimetype",
    "size",
    "thumbnail_url",
    "thumbnail_info",
];

/// A room pack's new state content: `images` is the complete new set, while
/// whatever the editor does not show (avatar, attribution, per-image usage,
/// unknown keys) is carried over from `existing`. Images are matched by URL,
/// so a renamed shortcode keeps its entry.
pub fn build_room_pack_content(
    existing: Option<Value>,
    display_name: &str,
    usage_mask: u8,
    images: &[PackImageEdit],
) -> Value {
    let mut content = match existing {
        Some(Value::Object(m)) => m,
        _ => serde_json::Map::new(),
    };
    let old_images = match content.remove("images") {
        Some(Value::Object(m)) => m,
        _ => serde_json::Map::new(),
    };
    let mut images_obj = serde_json::Map::new();
    for img in images {
        let mut entry = old_images
            .values()
            .find(|e| e.get("url").and_then(Value::as_str) == Some(img.url.as_str()))
            .and_then(Value::as_object)
            .cloned()
            .unwrap_or_default();
        let misplaced: serde_json::Map<String, Value> = INFO_KEYS
            .iter()
            .filter_map(|k| entry.remove(*k).map(|v| ((*k).to_owned(), v)))
            .collect();
        match serde_json::from_str::<Value>(&img.info_json) {
            Ok(Value::Object(info)) if !info.is_empty() => {
                entry.insert("info".to_owned(), Value::Object(info));
            }
            _ if !misplaced.is_empty() && !entry.contains_key("info") => {
                entry.insert("info".to_owned(), Value::Object(misplaced));
            }
            _ => {}
        }
        entry.insert("url".to_owned(), Value::String(img.url.clone()));
        if img.body.is_empty() {
            entry.remove("body");
        } else {
            entry.insert("body".to_owned(), Value::String(img.body.clone()));
        }
        // The editor lets images be dropped with no shortcode, and every
        // untitled image in one drop shares the empty string: give each its
        // own so they don't collapse into one.
        let shortcode = if img.shortcode.is_empty() || images_obj.contains_key(&img.shortcode) {
            suggest_shortcode(&img.body, &images_obj)
        } else {
            img.shortcode.clone()
        };
        images_obj.insert(shortcode, Value::Object(entry));
    }
    let mut pack = match content.remove("pack") {
        Some(Value::Object(m)) => m,
        _ => serde_json::Map::new(),
    };
    pack.insert("display_name".to_owned(), Value::from(display_name));
    pack.insert(
        "usage".to_owned(),
        Value::from(usage_mask_to_strs(usage_mask)),
    );
    content.insert("pack".to_owned(), Value::Object(pack));
    content.insert("images".to_owned(), Value::Object(images_obj));
    Value::Object(content)
}

/// The personal pack's new content from the editor's staged list. As
/// [`build_room_pack_content`], except that `pack` is left as it was and an
/// image the editor neither lists nor removed (saved since it loaded) stays.
pub fn build_user_pack_content(
    existing: Option<Value>,
    images: &[PackImageEdit],
    removed_urls: &[String],
) -> Value {
    let existing = existing.unwrap_or_else(|| Value::Object(serde_json::Map::new()));
    let pack = existing.get("pack").cloned();
    let added_elsewhere: Vec<(String, Value)> = existing
        .get("images")
        .and_then(Value::as_object)
        .into_iter()
        .flatten()
        .filter(|(_, e)| {
            let url = e.get("url").and_then(Value::as_str).unwrap_or_default();
            !images.iter().any(|i| i.url == url) && !removed_urls.iter().any(|u| u == url)
        })
        .map(|(k, e)| (k.clone(), e.clone()))
        .collect();

    let mut content = build_room_pack_content(Some(existing), "Saved Stickers", 0, images);
    let obj = content.as_object_mut().expect("builder returns an object");
    obj.insert(
        "pack".to_owned(),
        pack.unwrap_or_else(|| serde_json::json!({ "display_name": "Saved Stickers" })),
    );
    if let Some(all) = obj.get_mut("images").and_then(Value::as_object_mut) {
        for (shortcode, entry) in added_elsewhere {
            let shortcode = if all.contains_key(&shortcode) {
                loop_suffixed_shortcode(all, &shortcode)
            } else {
                shortcode
            };
            all.insert(shortcode, entry);
        }
    }
    content
}

/// Bit for content read from the stable `m.room.image_pack` type.
pub const SRC_STABLE: u8 = 1 << 0;
/// Bit for content read from the unstable `im.ponies.room_emotes` type.
pub const SRC_UNSTABLE: u8 = 1 << 1;

/// The `SRC_*` bit for a room-pack event type, 0 for anything else.
pub fn room_pack_type_bits(ev_type: &str) -> u8 {
    match ev_type {
        TYPE_ROOM_PACK_STABLE => SRC_STABLE,
        TYPE_ROOM_PACK_UNSTABLE => SRC_UNSTABLE,
        _ => 0,
    }
}

impl ImagePack {
    /// Record which event types (`SRC_*` bits) the pack's content came from.
    pub fn set_source_bits(&mut self, bits: u8) {
        self.from_stable = bits & SRC_STABLE != 0;
        self.from_unstable = bits & SRC_UNSTABLE != 0;
    }
}

/// Fill `covered_by` on every pack that exists only under the unstable
/// room-pack type: the ids of the stable packs that each hold every one of
/// its image URLs (shortcodes ignored). Packs read from both types at the
/// same state key are already merged into one and never marked; an
/// unstable pack covered only by the union of several stable packs is not
/// marked either. Whether a marked pack is actually hidden is up to the
/// picker, which needs one of the covering packs to be shown too.
pub fn mark_unstable_duplicates(packs: &mut [ImagePack]) {
    use std::collections::HashSet;
    let stable: Vec<(String, HashSet<String>)> = packs
        .iter()
        .filter(|p| p.from_stable)
        .map(|p| {
            (
                p.id.clone(),
                p.images.iter().map(|i| i.url.clone()).collect(),
            )
        })
        .collect();
    for pack in packs.iter_mut() {
        pack.covered_by.clear();
        if !pack.from_unstable || pack.from_stable || pack.images.is_empty() {
            continue;
        }
        pack.covered_by = stable
            .iter()
            .filter(|(id, urls)| {
                *id != pack.id && pack.images.iter().all(|i| urls.contains(&i.url))
            })
            .map(|(id, _)| id.clone())
            .collect();
    }
}

/// Merge two MSC2545 pack `content` JSON blobs representing the stable and
/// unstable copies of the same logical pack (same room+state_key, or the
/// same rooms-pointer account-data slot), so a partially migrated pack never
/// silently loses images. `images` are unioned by shortcode — on a collision
/// `primary` wins, preserving the existing unstable-first precedence.
/// Pack-level metadata (`display_name`/`avatar_url`/`attribution`/`usage`)
/// takes `primary`'s value when present, filled in from `secondary`
/// otherwise.
pub fn merge_pack_contents(primary: Option<Value>, secondary: Option<Value>) -> Option<Value> {
    let (p, s) = match (primary, secondary) {
        (None, None) => return None,
        (Some(p), None) => return Some(p),
        (None, Some(s)) => return Some(s),
        (Some(p), Some(s)) => (p, s),
    };

    let mut out = serde_json::Map::new();

    let mut images = serde_json::Map::new();
    if let Some(obj) = s.get("images").and_then(Value::as_object) {
        images.extend(obj.clone());
    }
    if let Some(obj) = p.get("images").and_then(Value::as_object) {
        images.extend(obj.clone());
    }
    out.insert("images".to_owned(), Value::Object(images));

    let p_pack = p.get("pack").and_then(Value::as_object);
    let s_pack = s.get("pack").and_then(Value::as_object);
    if p_pack.is_some() || s_pack.is_some() {
        let mut pack = serde_json::Map::new();
        for key in ["display_name", "avatar_url", "attribution", "usage"] {
            let val = p_pack
                .and_then(|m| m.get(key))
                .cloned()
                .or_else(|| s_pack.and_then(|m| m.get(key)).cloned());
            if let Some(v) = val {
                pack.insert(key.to_owned(), v);
            }
        }
        out.insert("pack".to_owned(), Value::Object(pack));
    }

    Some(Value::Object(out))
}

/// Iterate every `(room_id, state_key)` pair referenced by an
/// `im.ponies.emote_rooms` / `m.image_pack.rooms` content. Tolerates both the
/// formal MSC2545 shape (`rooms: { "!room": { "state_key": {} } }`) and the
/// degenerate shape some clients write where the inner value is `null`.
pub fn iter_emote_rooms(content: &Value) -> Vec<(String, String)> {
    let mut out = Vec::new();
    let Some(rooms) = content.get("rooms").and_then(Value::as_object) else {
        return out;
    };
    for (room_id, val) in rooms {
        if let Some(inner) = val.as_object() {
            for state_key in inner.keys() {
                out.push((room_id.clone(), state_key.clone()));
            }
        } else {
            // Non-object inner value — treat as a single empty-state-key
            // reference. Element historically wrote this shape briefly.
            out.push((room_id.clone(), String::new()));
        }
    }
    out
}

/// Add `(room_id, state_key)` to an `im.ponies.emote_rooms` /
/// `m.image_pack.rooms` content's `rooms` map. Idempotent — a pair already
/// present is left unchanged.
pub fn add_room_pack_subscription(mut content: Value, room_id: &str, state_key: &str) -> Value {
    if !content.is_object() {
        content = empty_object();
    }
    let obj = content.as_object_mut().expect("just ensured object");
    let rooms_entry = obj.entry("rooms").or_insert_with(empty_object);
    if !rooms_entry.is_object() {
        *rooms_entry = empty_object();
    }
    let rooms = rooms_entry.as_object_mut().expect("just ensured object");
    let room_entry = rooms.entry(room_id.to_owned()).or_insert_with(empty_object);
    if !room_entry.is_object() {
        *room_entry = empty_object();
    }
    let state_keys = room_entry.as_object_mut().expect("just ensured object");
    state_keys
        .entry(state_key.to_owned())
        .or_insert_with(empty_object);
    content
}

/// Remove `(room_id, state_key)` from an `im.ponies.emote_rooms` /
/// `m.image_pack.rooms` content's `rooms` map. Idempotent — a pair already
/// absent is a no-op. Drops the room's entry entirely once its last
/// state_key is removed, so an unsubscribe never leaves a dangling empty
/// `{}` behind.
pub fn remove_room_pack_subscription(mut content: Value, room_id: &str, state_key: &str) -> Value {
    let Some(obj) = content.as_object_mut() else {
        return content;
    };
    let Some(rooms) = obj.get_mut("rooms").and_then(Value::as_object_mut) else {
        return content;
    };
    let mut drop_room = false;
    if let Some(state_keys) = rooms.get_mut(room_id).and_then(Value::as_object_mut) {
        state_keys.remove(state_key);
        drop_room = state_keys.is_empty();
    }
    if drop_room {
        rooms.remove(room_id);
    }
    content
}

/// Remove `images.<shortcode>` from a user-pack content. No-op (content
/// returned unchanged) if the key doesn't exist.
pub fn remove_image_from_user_pack(mut content: Value, shortcode: &str) -> Value {
    if let Some(images) = content
        .as_object_mut()
        .and_then(|obj| obj.get_mut("images"))
        .and_then(Value::as_object_mut)
    {
        images.remove(shortcode);
    }
    content
}

/// Rename `old_shortcode` to `new_shortcode` in a user-pack content's
/// `images` map. If `new_shortcode` already exists, a numeric suffix is
/// appended (mirrors `suggest_shortcode`'s collision handling) — the
/// actually-applied shortcode is returned alongside the mutated content so
/// the caller can report it back. No-op (returns the original shortcode)
/// if `old_shortcode` doesn't exist.
pub fn rename_image_in_user_pack(
    mut content: Value,
    old_shortcode: &str,
    new_shortcode: &str,
) -> (Value, String) {
    let Some(images) = content
        .as_object_mut()
        .and_then(|obj| obj.get_mut("images"))
        .and_then(Value::as_object_mut)
    else {
        return (content, old_shortcode.to_owned());
    };
    if !images.contains_key(old_shortcode) {
        return (content, old_shortcode.to_owned());
    }
    if old_shortcode == new_shortcode {
        return (content, old_shortcode.to_owned());
    }
    let mut applied = new_shortcode.to_owned();
    if images.contains_key(&applied) {
        applied = loop_suffixed_shortcode(images, new_shortcode);
    }
    let entry = images
        .remove(old_shortcode)
        .expect("just checked contains_key");
    images.insert(applied.clone(), entry);
    (content, applied)
}

/// Shared numeric-suffix collision resolver for renaming — same shape as
/// `suggest_shortcode`'s loop, factored out so both can use it.
fn loop_suffixed_shortcode(existing: &serde_json::Map<String, Value>, base: &str) -> String {
    for n in 2..=10_000 {
        let candidate = format!("{base}_{n}");
        if !existing.contains_key(&candidate) {
            return candidate;
        }
    }
    format!(
        "{base}_{}",
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0)
    )
}

/// Assign a collision-free state_key for a brand-new room image pack.
/// Unlike shortcodes, Matrix state keys are arbitrary UTF-8 with no
/// character-set restriction, so a new pack's display_name is used
/// directly as its state_key when free, else suffixed like
/// `loop_suffixed_shortcode`/`suggest_shortcode`.
pub fn loop_suffixed_state_key(
    existing_keys: &std::collections::BTreeSet<String>,
    base: &str,
) -> String {
    if !existing_keys.contains(base) {
        return base.to_owned();
    }
    for n in 2..=10_000 {
        let candidate = format!("{base}_{n}");
        if !existing_keys.contains(&candidate) {
            return candidate;
        }
    }
    format!(
        "{base}_{}",
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0)
    )
}

/// Move `room_id` to the front of `list` (a small most-recently-active-room
/// LRU used to decide which rooms' image packs `rebuild_image_packs` should
/// keep fetched), inserting it if absent and truncating to `cap` entries.
/// No-op for an empty `room_id`. Returns `true` iff `room_id` was not
/// already present (a genuinely new room, distinct from just re-visiting
/// one already tracked) — callers use this to decide whether a pack rebuild
/// is actually needed.
pub fn push_active_room(list: &mut Vec<String>, room_id: &str, cap: usize) -> bool {
    if room_id.is_empty() {
        return false;
    }
    let was_present = if let Some(pos) = list.iter().position(|r| r == room_id) {
        list.remove(pos);
        true
    } else {
        false
    };
    list.insert(0, room_id.to_owned());
    list.truncate(cap);
    !was_present
}

/// Build a synthetic pack id. `user` for the global user pack; `room:!id/key`
/// for room packs so each (room, state_key) maps to a unique id stable across
/// rebuilds.
pub fn pack_id_for(source: &PackSource) -> String {
    match source {
        PackSource::User => "user".to_owned(),
        PackSource::Room { room_id, state_key } => {
            // Length-prefix room_id so no (room_id, state_key) pair can be
            // confused with another even when state_key contains the
            // separator. (Matrix room IDs never contain `/`, but state keys
            // are arbitrary UTF-8.)
            format!("room:{}:{}/{}", room_id.len(), room_id, state_key)
        }
    }
}

/// The `info` to store for a sticker re-uploaded in the clear. The sender's one
/// describes their media and can carry an encrypted thumbnail's keys, which
/// account data would hold unencrypted, so only descriptive fields are kept.
pub fn republished_sticker_info(original: &str, mimetype: &str, size: usize) -> String {
    const KEPT: [&str; 6] = [
        "w",
        "h",
        "is_animated",
        "xyz.amorgan.blurhash",
        "xyz.amorgan.thumbhash",
        "fi.mau.bridged_sticker",
    ];
    let mut info: serde_json::Map<String, Value> =
        serde_json::from_str(original).unwrap_or_default();
    info.retain(|key, _| KEPT.contains(&key.as_str()));
    info.insert("mimetype".to_owned(), mimetype.into());
    info.insert("size".to_owned(), size.into());
    Value::Object(info).to_string()
}

/// Merge an image into the user-pack JSON content under `shortcode`, creating
/// the `images` and `pack` objects when absent. Sets `pack.display_name` to
/// `default_pack_name` when the user pack does not already carry one — this
/// implements the "Saved Stickers" pack name from the user-facing flow.
///
/// Used by both `save_sticker_to_user_pack` and `toggle_favorite_sticker`.
/// Returns the mutated JSON.
pub fn upsert_image_into_user_pack(
    mut content: Value,
    shortcode: &str,
    url: &str,
    body: &str,
    info_json: &str,
    favorite: Option<bool>,
    default_pack_name: &str,
) -> Value {
    let info: Value =
        serde_json::from_str(info_json).unwrap_or_else(|_| Value::Object(serde_json::Map::new()));

    if !content.is_object() {
        content = Value::Object(serde_json::Map::new());
    }
    let obj = content.as_object_mut().expect("just ensured object");

    // Ensure `pack.display_name` is set on first write.
    {
        let pack_entry = obj
            .entry("pack")
            .or_insert_with(|| Value::Object(serde_json::Map::new()));
        if let Some(pack) = pack_entry.as_object_mut() {
            pack.entry("display_name")
                .or_insert_with(|| Value::String(default_pack_name.to_owned()));
        }
    }

    let images_entry = obj
        .entry("images")
        .or_insert_with(|| Value::Object(serde_json::Map::new()));
    let Some(images) = images_entry.as_object_mut() else {
        return content;
    };

    // Read the existing entry so unknown keys written by other clients survive
    // the round-trip. Then overwrite only the fields we own.
    let mut pack_img: PackImage = images
        .get(shortcode)
        .and_then(|v| serde_json::from_value(v.clone()).ok())
        .unwrap_or_default();

    pack_img.url = url.to_owned();
    if !body.is_empty() {
        pack_img.body = body.to_owned();
    }
    pack_img.info = info;
    if let Some(fav) = favorite {
        pack_img.favorite = Some(fav);
    }

    images.insert(
        shortcode.to_owned(),
        serde_json::to_value(pack_img).expect("PackImage is always serialisable"),
    );

    content
}

/// Return true if any entry in the `images` map of `content` already has `url`.
pub fn pack_contains_url(content: &Value, url: &str) -> bool {
    content
        .get("images")
        .and_then(Value::as_object)
        .map(|imgs| {
            imgs.values()
                .any(|v| v.get("url").and_then(Value::as_str) == Some(url))
        })
        .unwrap_or(false)
}

/// Reverse operation of `upsert_image_into_user_pack` for the favorite flag.
/// Toggles `im.tesseract.favorite` on the first entry whose `url` matches.
/// Returns `(new_content, new_state)`. When no matching entry exists, the
/// content is returned unchanged with `false`.
pub fn toggle_favorite_in_user_pack(mut content: Value, url: &str) -> (Value, bool) {
    let Some(obj) = content.as_object_mut() else {
        return (content, false);
    };
    let Some(images) = obj.get_mut("images").and_then(Value::as_object_mut) else {
        return (content, false);
    };
    let mut new_state = false;
    for (_short, img) in images.iter_mut() {
        let Some(img_obj) = img.as_object_mut() else {
            continue;
        };
        let Some(entry_url) = img_obj.get("url").and_then(Value::as_str) else {
            continue;
        };
        if entry_url != url {
            continue;
        }
        let cur = img_obj
            .get(FAVORITE_KEY)
            .and_then(Value::as_bool)
            .unwrap_or(false);
        new_state = !cur;
        img_obj.insert(FAVORITE_KEY.to_owned(), Value::Bool(new_state));
        return (content, new_state);
    }
    (content, new_state)
}

/// Suggest a slugified, collision-free shortcode for a sticker being added
/// to the user pack. Mostly lowercase ASCII alnum + underscore; falls back to
/// `sticker_N` when the body is empty/non-ASCII.
pub fn suggest_shortcode(body: &str, existing: &serde_json::Map<String, Value>) -> String {
    // The sender chooses the body, and the result is stored and listed.
    let base: String = body
        .chars()
        .filter_map(|c| {
            if c.is_ascii_alphanumeric() {
                Some(c.to_ascii_lowercase())
            } else if c == ' ' || c == '_' || c == '-' {
                Some('_')
            } else {
                None
            }
        })
        .take(64)
        .collect();
    let base = if base.is_empty() {
        "sticker".to_owned()
    } else {
        base
    };
    if !existing.contains_key(&base) {
        return base;
    }
    for n in 2..=10_000 {
        let candidate = format!("{base}_{n}");
        if !existing.contains_key(&candidate) {
            return candidate;
        }
    }
    // Pathological pack (10k collisions). Fall back to a value that cannot
    // already exist rather than overwriting an entry or looping for billions
    // of iterations.
    format!(
        "{base}_{}",
        std::time::SystemTime::now()
            .duration_since(std::time::UNIX_EPOCH)
            .map(|d| d.as_nanos())
            .unwrap_or(0)
    )
}

// ---------------------------------------------------------------------------

#[cfg(test)]
mod room_pack_content_tests {
    use super::{build_room_pack_content, parse_pack_content, PackImageEdit, PackSource};
    use serde_json::json;

    fn edit(shortcode: &str, url: &str, info: &str) -> PackImageEdit {
        PackImageEdit {
            shortcode: shortcode.to_owned(),
            url: url.to_owned(),
            body: String::new(),
            info_json: info.to_owned(),
        }
    }

    #[test]
    fn image_info_stays_under_info() {
        let c = build_room_pack_content(
            None,
            "P",
            1,
            &[edit("a", "mxc://x/a", r#"{"w":32,"mimetype":"image/png"}"#)],
        );
        assert_eq!(c["images"]["a"]["info"]["w"], 32);
        assert!(c["images"]["a"].get("w").is_none());
        let source = PackSource::User;
        let read = parse_pack_content("p".to_owned(), source, &c).unwrap();
        assert!(read.images[0].info_json.contains("image/png"));
    }

    #[test]
    fn what_the_editor_does_not_show_survives() {
        let old = json!({
            "pack": { "display_name": "Old", "avatar_url": "mxc://x/av", "attribution": "me" },
            "images": { "a": { "url": "mxc://x/a", "usage": ["sticker"], "org.custom": 1 } },
            "org.extra": true,
        });
        let c = build_room_pack_content(Some(old), "New", 1, &[edit("b", "mxc://x/a", "{}")]);
        assert_eq!(c["pack"]["display_name"], "New");
        assert_eq!(c["pack"]["avatar_url"], "mxc://x/av");
        assert_eq!(c["pack"]["attribution"], "me");
        assert_eq!(c["org.extra"], true);
        assert_eq!(c["images"]["b"]["org.custom"], 1);
        assert_eq!(c["images"]["b"]["usage"][0], "sticker");
        assert!(c["images"].get("a").is_none());
    }

    #[test]
    fn info_written_at_entry_level_by_earlier_versions_is_moved_back() {
        let old = json!({ "images": { "a": { "url": "mxc://x/a", "w": 32, "h": 16 } } });
        let c = build_room_pack_content(Some(old), "P", 1, &[edit("a", "mxc://x/a", "{}")]);
        assert_eq!(c["images"]["a"]["info"]["w"], 32);
        assert!(c["images"]["a"].get("h").is_none());
    }
}

#[cfg(test)]
mod tests {
    #[test]
    fn an_off_spec_info_does_not_hide_the_image() {
        let content = serde_json::json!({ "images": { "cat": {
            "url": "mxc://x.org/cat", "info": { "w": "32", "size": 1.5 }
        }}});
        let pack = parse_pack_content("p".into(), PackSource::User, &content).unwrap();
        assert_eq!(pack.images.len(), 1);
        assert_eq!(pack.images[0].info_json, "{}");
    }

    use super::*;
    use serde_json::json;

    fn dup_pack(room: &str, key: &str, bits: u8, urls: &[&str]) -> ImagePack {
        let source = if room.is_empty() {
            PackSource::User
        } else {
            PackSource::Room {
                room_id: room.to_owned(),
                state_key: key.to_owned(),
            }
        };
        let mut p = ImagePack {
            id: pack_id_for(&source),
            display_name: String::new(),
            avatar_url: String::new(),
            attribution: String::new(),
            usage: USAGE_ANY,
            source,
            images: urls
                .iter()
                .enumerate()
                .map(|(n, u)| ImageEntry {
                    shortcode: format!("s{n}"),
                    url: (*u).to_owned(),
                    body: String::new(),
                    info_json: "{}".to_owned(),
                    usage: USAGE_ANY,
                    favorite: false,
                })
                .collect(),
            is_subscribed: false,
            from_stable: false,
            from_unstable: false,
            covered_by: Vec::new(),
        };
        p.set_source_bits(bits);
        p
    }

    #[test]
    fn mark_dupes_hides_unstable_subset_of_stable() {
        let mut packs = vec![
            dup_pack("!r:h", "cats", SRC_STABLE, &["mxc://h/a", "mxc://h/b"]),
            dup_pack(
                "!r:h",
                "cats (unstable)",
                SRC_UNSTABLE,
                &["mxc://h/b", "mxc://h/a"],
            ),
        ];
        mark_unstable_duplicates(&mut packs);
        assert!(packs[0].covered_by.is_empty());
        assert_eq!(packs[1].covered_by, vec![packs[0].id.clone()]);
    }

    #[test]
    fn mark_dupes_partial_overlap_kept() {
        let mut packs = vec![
            dup_pack("!r:h", "s", SRC_STABLE, &["mxc://h/a"]),
            dup_pack("!r:h", "u", SRC_UNSTABLE, &["mxc://h/a", "mxc://h/extra"]),
        ];
        mark_unstable_duplicates(&mut packs);
        assert!(packs[1].covered_by.is_empty());
    }

    #[test]
    fn mark_dupes_cross_room() {
        let mut packs = vec![
            dup_pack("!u:h", "", SRC_UNSTABLE, &["mxc://h/a"]),
            dup_pack("!s:h", "", SRC_STABLE, &["mxc://h/a", "mxc://h/b"]),
        ];
        mark_unstable_duplicates(&mut packs);
        assert_eq!(packs[0].covered_by, vec![packs[1].id.clone()]);
    }

    #[test]
    fn mark_dupes_merged_pack_never_marked() {
        let mut packs = vec![
            dup_pack("!r:h", "", SRC_STABLE | SRC_UNSTABLE, &["mxc://h/a"]),
            dup_pack("!r:h", "other", SRC_STABLE, &["mxc://h/a"]),
        ];
        mark_unstable_duplicates(&mut packs);
        assert!(packs[0].covered_by.is_empty());
    }

    #[test]
    fn mark_dupes_empty_pack_never_marked() {
        let mut packs = vec![
            dup_pack("!r:h", "s", SRC_STABLE, &["mxc://h/a"]),
            dup_pack("!r:h", "u", SRC_UNSTABLE, &[]),
        ];
        mark_unstable_duplicates(&mut packs);
        assert!(packs[1].covered_by.is_empty());
    }

    #[test]
    fn mark_dupes_user_pack_never_marked() {
        let mut packs = vec![
            dup_pack("", "", 0, &["mxc://h/a"]),
            dup_pack("!r:h", "s", SRC_STABLE, &["mxc://h/a"]),
        ];
        mark_unstable_duplicates(&mut packs);
        assert!(packs[0].covered_by.is_empty());
    }

    #[test]
    fn mark_dupes_union_of_two_stable_does_not_count() {
        let mut packs = vec![
            dup_pack("!r:h", "s1", SRC_STABLE, &["mxc://h/a"]),
            dup_pack("!r:h", "s2", SRC_STABLE, &["mxc://h/b"]),
            dup_pack("!r:h", "u", SRC_UNSTABLE, &["mxc://h/a", "mxc://h/b"]),
        ];
        mark_unstable_duplicates(&mut packs);
        assert!(packs[2].covered_by.is_empty());
    }

    #[test]
    fn mark_dupes_clears_stale_marks() {
        let mut packs = vec![dup_pack("!r:h", "u", SRC_UNSTABLE, &["mxc://h/a"])];
        packs[0].covered_by = vec!["gone".to_owned()];
        mark_unstable_duplicates(&mut packs);
        assert!(packs[0].covered_by.is_empty());
    }

    #[test]
    fn room_pack_type_bits_maps_types() {
        assert_eq!(room_pack_type_bits(TYPE_ROOM_PACK_STABLE), SRC_STABLE);
        assert_eq!(room_pack_type_bits(TYPE_ROOM_PACK_UNSTABLE), SRC_UNSTABLE);
        assert_eq!(room_pack_type_bits("m.room.name"), 0);
    }

    #[test]
    fn room_pack_types_legacy_compat_true_returns_both() {
        assert_eq!(room_pack_types(true), &ROOM_PACK_TYPES);
    }

    #[test]
    fn room_pack_types_legacy_compat_false_returns_stable_only() {
        assert_eq!(room_pack_types(false), [TYPE_ROOM_PACK_STABLE]);
    }

    #[test]
    fn emote_rooms_types_legacy_compat_true_returns_both() {
        assert_eq!(emote_rooms_types(true), &EMOTE_ROOMS_TYPES);
    }

    #[test]
    fn emote_rooms_types_legacy_compat_false_returns_stable_only() {
        assert_eq!(emote_rooms_types(false), [TYPE_EMOTE_ROOMS_STABLE]);
    }

    #[test]
    fn type_slices_prefer_unstable_then_stable() {
        // MSC2545: unstable `im.ponies.*` first, stable `m.image_pack.*` /
        // `m.room.image_pack` second. Both are read and combined (see
        // client.rs's ROOM_PACK_TYPES loop and merge_pack_contents); the
        // order here only decides which side wins a shortcode collision.
        assert_eq!(
            EMOTE_ROOMS_TYPES,
            ["im.ponies.emote_rooms", "m.image_pack.rooms"]
        );
        assert_eq!(
            ROOM_PACK_TYPES,
            ["im.ponies.room_emotes", "m.room.image_pack"]
        );
        // MSC2545 defines no personal pack → single de-facto identifier,
        // no stable name to prefer.
        assert_eq!(TYPE_USER_PACK, "im.ponies.user_emotes");
    }

    #[test]
    fn missing_usage_is_any() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        let p = parse_pack_content("p".into(), PackSource::User, &c).unwrap();
        assert_eq!(p.usage, USAGE_ANY);
        assert_eq!(p.images[0].usage, USAGE_ANY);
    }

    #[test]
    fn empty_usage_array_is_any() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a", "usage": [] } }, "pack": { "usage": [] } });
        let p = parse_pack_content("p".into(), PackSource::User, &c).unwrap();
        assert_eq!(p.usage, USAGE_ANY);
        assert_eq!(p.images[0].usage, USAGE_ANY);
    }

    #[test]
    fn explicit_sticker_only() {
        let c = json!({
            "images": { "a": { "url": "mxc://h/a" } },
            "pack":   { "usage": ["sticker"] }
        });
        let p = parse_pack_content("p".into(), PackSource::User, &c).unwrap();
        assert_eq!(p.usage, USAGE_STICKER);
        // Inherited from pack.
        assert_eq!(p.images[0].usage, USAGE_STICKER);
    }

    #[test]
    fn per_image_usage_key_is_ignored_pack_usage_applies() {
        // Ruma's stabilized `ImagePackImage` (m.room.image_pack) has no
        // per-image `usage` field, so a stray `usage` key on an image (as
        // some older im.ponies.* clients still write) is ignored — every
        // image in the pack takes the pack-level usage.
        let c = json!({
            "images": {
                "a": { "url": "mxc://h/a", "usage": ["emoticon"] },
                "b": { "url": "mxc://h/b" }
            },
            "pack": { "usage": ["sticker"] }
        });
        let p = parse_pack_content("p".into(), PackSource::User, &c).unwrap();
        assert_eq!(p.images.len(), 2);
        let a = p.images.iter().find(|i| i.shortcode == "a").unwrap();
        let b = p.images.iter().find(|i| i.shortcode == "b").unwrap();
        assert_eq!(a.usage, USAGE_STICKER);
        assert_eq!(b.usage, USAGE_STICKER);
    }

    #[test]
    fn missing_images_object_returns_none() {
        let c = json!({ "pack": { "display_name": "x" } });
        assert!(parse_pack_content("p".into(), PackSource::User, &c).is_none());
    }

    #[test]
    fn entries_without_url_are_dropped() {
        let c = json!({ "images": { "a": {}, "b": { "url": "" }, "c": { "url": "mxc://h/c" } } });
        let p = parse_pack_content("p".into(), PackSource::User, &c).unwrap();
        assert_eq!(p.images.len(), 1);
        assert_eq!(p.images[0].shortcode, "c");
    }

    #[test]
    fn iter_emote_rooms_yields_all_state_keys() {
        let c = json!({
            "rooms": {
                "!a:h": { "": {}, "pack1": {} },
                "!b:h": { "main": {} }
            }
        });
        let mut out = iter_emote_rooms(&c);
        out.sort();
        assert_eq!(
            out,
            vec![
                ("!a:h".into(), "".into()),
                ("!a:h".into(), "pack1".into()),
                ("!b:h".into(), "main".into()),
            ]
        );
    }

    #[test]
    fn iter_emote_rooms_handles_null_inner() {
        let c = json!({ "rooms": { "!a:h": null } });
        let out = iter_emote_rooms(&c);
        assert_eq!(out, vec![("!a:h".into(), "".into())]);
    }

    #[test]
    fn push_active_room_empty_id_is_noop() {
        let mut list: Vec<String> = vec!["!a:h".into()];
        assert!(!push_active_room(&mut list, "", 8));
        assert_eq!(list, vec!["!a:h".to_owned()]);
    }

    #[test]
    fn push_active_room_new_id_moves_to_front_and_returns_true() {
        let mut list: Vec<String> = vec!["!a:h".into()];
        assert!(push_active_room(&mut list, "!b:h", 8));
        assert_eq!(list, vec!["!b:h".to_owned(), "!a:h".to_owned()]);
    }

    #[test]
    fn push_active_room_existing_id_moves_to_front_without_duplicating() {
        let mut list: Vec<String> = vec!["!a:h".into(), "!b:h".into(), "!c:h".into()];
        assert!(!push_active_room(&mut list, "!b:h", 8));
        assert_eq!(
            list,
            vec!["!b:h".to_owned(), "!a:h".to_owned(), "!c:h".to_owned()]
        );
    }

    #[test]
    fn push_active_room_truncates_at_cap() {
        let mut list: Vec<String> = vec!["!a:h".into(), "!b:h".into()];
        assert!(push_active_room(&mut list, "!c:h", 2));
        assert_eq!(list, vec!["!c:h".to_owned(), "!a:h".to_owned()]);
    }

    #[test]
    fn pack_id_user_is_stable() {
        assert_eq!(pack_id_for(&PackSource::User), "user");
        assert_eq!(
            pack_id_for(&PackSource::Room {
                room_id: "!a:h".into(),
                state_key: "k".into()
            }),
            "room:4:!a:h/k"
        );
        // Length prefix keeps ambiguous (room_id, state_key) splits distinct.
        assert_ne!(
            pack_id_for(&PackSource::Room {
                room_id: "!a:h".into(),
                state_key: "b/c".into()
            }),
            pack_id_for(&PackSource::Room {
                room_id: "!a:h/b".into(),
                state_key: "c".into()
            }),
        );
    }

    #[test]
    fn upsert_creates_pack_and_image() {
        let content = upsert_image_into_user_pack(
            Value::Null,
            "happy",
            "mxc://h/happy",
            "Happy",
            r#"{"w":256,"h":256}"#,
            None,
            "Saved Stickers",
        );
        let pack = content.get("pack").unwrap().as_object().unwrap();
        assert_eq!(
            pack.get("display_name").unwrap().as_str().unwrap(),
            "Saved Stickers"
        );
        let img = content
            .pointer("/images/happy")
            .unwrap()
            .as_object()
            .unwrap();
        assert_eq!(img.get("url").unwrap().as_str().unwrap(), "mxc://h/happy");
        assert_eq!(img.get("body").unwrap().as_str().unwrap(), "Happy");
        assert_eq!(
            img.get("info").unwrap().get("w").unwrap().as_u64().unwrap(),
            256
        );
    }

    #[test]
    fn upsert_preserves_existing_pack_name() {
        let initial = json!({ "pack": { "display_name": "Existing" }, "images": {} });
        let content = upsert_image_into_user_pack(
            initial,
            "x",
            "mxc://h/x",
            "",
            "{}",
            None,
            "Saved Stickers",
        );
        assert_eq!(
            content
                .pointer("/pack/display_name")
                .unwrap()
                .as_str()
                .unwrap(),
            "Existing"
        );
    }

    #[test]
    fn favorite_toggle_round_trip() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        let (c, on) = toggle_favorite_in_user_pack(c, "mxc://h/a");
        assert!(on);
        assert_eq!(
            c.pointer("/images/a/im.tesseract.favorite")
                .unwrap()
                .as_bool()
                .unwrap(),
            true
        );
        let (c, on) = toggle_favorite_in_user_pack(c, "mxc://h/a");
        assert!(!on);
        assert_eq!(
            c.pointer("/images/a/im.tesseract.favorite")
                .unwrap()
                .as_bool()
                .unwrap(),
            false
        );
    }

    #[test]
    fn favorite_toggle_unknown_url_is_noop() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        let (c2, on) = toggle_favorite_in_user_pack(c.clone(), "mxc://h/zzz");
        assert!(!on);
        assert_eq!(c2, c);
    }

    #[test]
    fn suggest_shortcode_uses_body_when_unique() {
        let m = serde_json::Map::new();
        assert_eq!(suggest_shortcode("Happy Face", &m), "happy_face");
    }

    #[test]
    fn suggest_shortcode_caps_the_length() {
        let m = serde_json::Map::new();
        assert_eq!(suggest_shortcode(&"a".repeat(5_000), &m).len(), 64);
    }

    #[test]
    fn suggest_shortcode_appends_suffix_on_collision() {
        let mut m = serde_json::Map::new();
        m.insert("happy".into(), Value::Null);
        m.insert("happy_2".into(), Value::Null);
        assert_eq!(suggest_shortcode("happy", &m), "happy_3");
    }

    #[test]
    fn loop_suffixed_state_key_uses_base_when_free() {
        let existing = std::collections::BTreeSet::new();
        assert_eq!(loop_suffixed_state_key(&existing, "Stickers"), "Stickers");
    }

    #[test]
    fn loop_suffixed_state_key_appends_suffix_on_one_collision() {
        let mut existing = std::collections::BTreeSet::new();
        existing.insert("Stickers".to_owned());
        assert_eq!(loop_suffixed_state_key(&existing, "Stickers"), "Stickers_2");
    }

    #[test]
    fn loop_suffixed_state_key_appends_suffix_past_multiple_collisions() {
        let mut existing = std::collections::BTreeSet::new();
        existing.insert("Stickers".to_owned());
        existing.insert("Stickers_2".to_owned());
        existing.insert("Stickers_3".to_owned());
        assert_eq!(loop_suffixed_state_key(&existing, "Stickers"), "Stickers_4");
    }

    #[test]
    fn pack_contains_url_detects_existing() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        assert!(pack_contains_url(&c, "mxc://h/a"));
        assert!(!pack_contains_url(&c, "mxc://h/b"));
    }

    #[test]
    fn merge_pack_contents_unions_disjoint_shortcodes() {
        let primary = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        let secondary = json!({ "images": { "b": { "url": "mxc://h/b" } } });
        let merged = merge_pack_contents(Some(primary), Some(secondary)).unwrap();
        let images = merged.get("images").unwrap().as_object().unwrap();
        assert_eq!(images.len(), 2);
        assert_eq!(
            images
                .get("a")
                .unwrap()
                .get("url")
                .unwrap()
                .as_str()
                .unwrap(),
            "mxc://h/a"
        );
        assert_eq!(
            images
                .get("b")
                .unwrap()
                .get("url")
                .unwrap()
                .as_str()
                .unwrap(),
            "mxc://h/b"
        );
    }

    #[test]
    fn merge_pack_contents_primary_wins_shortcode_collision() {
        let primary = json!({ "images": { "a": { "url": "mxc://h/primary" } } });
        let secondary = json!({ "images": { "a": { "url": "mxc://h/secondary" } } });
        let merged = merge_pack_contents(Some(primary), Some(secondary)).unwrap();
        let images = merged.get("images").unwrap().as_object().unwrap();
        assert_eq!(images.len(), 1);
        assert_eq!(
            images
                .get("a")
                .unwrap()
                .get("url")
                .unwrap()
                .as_str()
                .unwrap(),
            "mxc://h/primary"
        );
    }

    #[test]
    fn merge_pack_contents_pack_metadata_fills_from_secondary() {
        let primary = json!({
            "images": {},
            "pack": { "display_name": "Primary Name" }
        });
        let secondary = json!({
            "images": {},
            "pack": { "display_name": "Secondary Name", "avatar_url": "mxc://h/avatar" }
        });
        let merged = merge_pack_contents(Some(primary), Some(secondary)).unwrap();
        let pack = merged.get("pack").unwrap().as_object().unwrap();
        assert_eq!(
            pack.get("display_name").unwrap().as_str().unwrap(),
            "Primary Name"
        );
        assert_eq!(
            pack.get("avatar_url").unwrap().as_str().unwrap(),
            "mxc://h/avatar"
        );
    }

    #[test]
    fn merge_pack_contents_one_sided_passes_through() {
        let primary = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        assert_eq!(
            merge_pack_contents(Some(primary.clone()), None).unwrap(),
            primary
        );
        assert_eq!(
            merge_pack_contents(None, Some(primary.clone())).unwrap(),
            primary
        );
    }

    #[test]
    fn merge_pack_contents_both_none_is_none() {
        assert!(merge_pack_contents(None, None).is_none());
    }

    #[test]
    fn pack_contains_url_empty_pack() {
        assert!(!pack_contains_url(
            &Value::Object(serde_json::Map::new()),
            "mxc://h/a"
        ));
        assert!(!pack_contains_url(&Value::Null, "mxc://h/a"));
    }

    #[test]
    fn suggest_shortcode_handles_empty_body() {
        let m = serde_json::Map::new();
        assert_eq!(suggest_shortcode("", &m), "sticker");
        assert_eq!(suggest_shortcode("🎉🎉🎉", &m), "sticker");
    }

    #[test]
    fn add_room_pack_subscription_round_trips_through_iter_emote_rooms() {
        let content = add_room_pack_subscription(Value::Null, "!a:h", "main");
        let pairs = iter_emote_rooms(&content);
        assert_eq!(pairs, vec![("!a:h".into(), "main".into())]);
        // Idempotent.
        let content2 = add_room_pack_subscription(content, "!a:h", "main");
        assert_eq!(
            iter_emote_rooms(&content2),
            vec![("!a:h".into(), "main".into())]
        );
    }

    #[test]
    fn remove_room_pack_subscription_drops_pair_and_empty_room() {
        let content = add_room_pack_subscription(Value::Null, "!a:h", "main");
        let content = remove_room_pack_subscription(content, "!a:h", "main");
        assert!(iter_emote_rooms(&content).is_empty());
        // The room entry itself should be gone, not left as `{}`.
        assert!(content.pointer("/rooms/!a:h").is_none());
    }

    #[test]
    fn remove_room_pack_subscription_absent_pair_is_noop() {
        let content = json!({ "rooms": { "!a:h": { "main": {} } } });
        let out = remove_room_pack_subscription(content.clone(), "!b:h", "other");
        assert_eq!(out, content);
    }

    #[test]
    fn remove_room_pack_subscription_keeps_sibling_state_keys() {
        let content = json!({ "rooms": { "!a:h": { "main": {}, "second": {} } } });
        let out = remove_room_pack_subscription(content, "!a:h", "main");
        let mut pairs = iter_emote_rooms(&out);
        pairs.sort();
        assert_eq!(pairs, vec![("!a:h".into(), "second".into())]);
    }

    #[test]
    fn remove_image_from_user_pack_removes_shortcode() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" }, "b": { "url": "mxc://h/b" } } });
        let out = remove_image_from_user_pack(c, "a");
        assert!(out.pointer("/images/a").is_none());
        assert!(out.pointer("/images/b").is_some());
    }

    #[test]
    fn remove_image_from_user_pack_absent_shortcode_is_noop() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        let out = remove_image_from_user_pack(c.clone(), "missing");
        assert_eq!(out, c);
    }

    #[test]
    fn build_user_pack_content_applies_renames_and_reused_shortcodes() {
        let current = json!({
            "pack": { "display_name": "Mine", "x": 1 },
            "images": {
                "a": { "url": "mxc://h/a", "im.tesseract.favorite": true },
                "b": { "url": "mxc://h/b" },
                "elsewhere": { "url": "mxc://h/e" }
            }
        });
        let edit = |shortcode: &str, url: &str| PackImageEdit {
            shortcode: shortcode.to_owned(),
            url: url.to_owned(),
            body: String::new(),
            info_json: "{}".to_owned(),
        };
        // "a" renamed to "Kätzchen", "b" removed and its name given to a new one.
        let out = build_user_pack_content(
            Some(current),
            &[edit("Kätzchen", "mxc://h/a"), edit("b", "mxc://h/new")],
            &["mxc://h/b".to_owned()],
        );
        let images = out["images"].as_object().unwrap();
        assert_eq!(images.len(), 3);
        assert_eq!(images["Kätzchen"]["url"], "mxc://h/a");
        assert_eq!(images["Kätzchen"]["im.tesseract.favorite"], true);
        assert_eq!(images["b"]["url"], "mxc://h/new");
        assert_eq!(images["elsewhere"]["url"], "mxc://h/e");
        assert_eq!(out["pack"], json!({ "display_name": "Mine", "x": 1 }));
    }

    #[test]
    fn rename_image_in_user_pack_renames_key() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        let (out, applied) = rename_image_in_user_pack(c, "a", "b");
        assert_eq!(applied, "b");
        assert!(out.pointer("/images/a").is_none());
        assert_eq!(
            out.pointer("/images/b/url").unwrap().as_str().unwrap(),
            "mxc://h/a"
        );
    }

    #[test]
    fn rename_image_in_user_pack_collision_appends_suffix() {
        let c = json!({
            "images": {
                "a": { "url": "mxc://h/a" },
                "b": { "url": "mxc://h/b" }
            }
        });
        let (out, applied) = rename_image_in_user_pack(c, "a", "b");
        assert_eq!(applied, "b_2");
        assert!(out.pointer("/images/a").is_none());
        assert_eq!(
            out.pointer("/images/b/url").unwrap().as_str().unwrap(),
            "mxc://h/b"
        );
        assert_eq!(
            out.pointer("/images/b_2/url").unwrap().as_str().unwrap(),
            "mxc://h/a"
        );
    }

    #[test]
    fn rename_image_in_user_pack_absent_shortcode_is_noop() {
        let c = json!({ "images": { "a": { "url": "mxc://h/a" } } });
        let (out, applied) = rename_image_in_user_pack(c.clone(), "missing", "b");
        assert_eq!(out, c);
        assert_eq!(applied, "missing");
    }

    #[test]
    fn republished_sticker_info_drops_media_references() {
        let original = r#"{"w":4,"h":5,"size":1,"mimetype":"image/x","is_animated":true,
            "xyz.amorgan.blurhash":"abc","fi.mau.bridged_sticker":{"network":"n"},
            "thumbnail_file":{"key":{"k":"secret"}},"thumbnail_url":"mxc://x/t",
            "thumbnail_info":{"w":1},"unknown":"x"}"#;
        let clean: Value =
            serde_json::from_str(&republished_sticker_info(original, "image/png", 9)).unwrap();
        assert_eq!(
            clean,
            serde_json::json!({"w":4,"h":5,"size":9,"mimetype":"image/png","is_animated":true,
                "xyz.amorgan.blurhash":"abc","fi.mau.bridged_sticker":{"network":"n"}})
        );
    }
}
