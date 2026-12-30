//! Bounded-concurrency image download pass for "include images" HTML
//! export. Called once per window — over exactly that window's message
//! images, and separately over that window's not-yet-fetched sender
//! avatars — bounding memory the same way the rest of the windowed walk
//! does. Never interleaved with the pagination calls themselves, so a
//! slow or failing download can't stall or corrupt the text walk.
//!
//! Deliberately uses a plain `tokio::sync::Semaphore` rather than the
//! existing `media_gate_fg`/`media_gate_bulk` `PriorityGate`s: the goal
//! here is just "an export can never occupy every slot those gates offer
//! the rest of the app," which a small dedicated semaphore guarantees
//! without pulling in `PriorityGate`'s AIMD/stall-reclamation machinery,
//! which is tuned for the interactive scroll/thumbnail workload, not a
//! one-shot bulk pass.

use std::collections::HashSet;
use std::path::Path;
#[cfg(not(test))]
use std::sync::atomic::{AtomicBool, Ordering};
#[cfg(not(test))]
use std::sync::Arc;

#[cfg(not(test))]
use futures_util::{stream, StreamExt};
#[cfg(not(test))]
use matrix_sdk::Client;

/// One image event's download descriptor, collected while converting a
/// window's events.
pub(super) struct ImageDescriptor {
    pub event_id: String,
    /// Whatever `download_media` should be given as `source`: the plain
    /// `mxc://` URI, or (for encrypted media) the JSON-serialized
    /// `MediaSource` blob — i.e. `split_source`'s `encrypted_json` when
    /// non-empty, else its `url`.
    pub source: String,
    pub original_name: String,
}

pub(super) enum ImageOutcome {
    Saved { rel_path: String },
    Skipped,
    TooLarge,
    Failed,
}

/// Downloads every descriptor into `media_dir` (created if absent), at most
/// `max_concurrent` at a time. Returns one outcome per input descriptor, in
/// the same order, so the caller can look up each event's outcome by index.
/// `used_names` is the caller's collision-avoidance set. It must persist across
/// the whole export, for message images and avatars alike: they share one media
/// directory, and two different senders' "photo" or "Alice" fetched in different
/// windows must not collide.
/// Gated `#[cfg(not(test))]` because it calls into `client::media`'s
/// network-touching helpers, which are gated the same way — the pure
/// `sanitize_component`/`unique_file_name` helpers below stay un-gated so
/// they remain unit-testable without a live client.
#[cfg(not(test))]
pub(super) async fn download_images(
    client: &Client,
    media_dir: &Path,
    descriptors: Vec<ImageDescriptor>,
    max_concurrent: usize,
    cancel: &Arc<AtomicBool>,
    used_names: &mut HashSet<String>,
) -> Vec<(ImageDescriptor, ImageOutcome)> {
    if descriptors.is_empty() {
        return Vec::new();
    }
    if let Err(e) = crate::private_fs::create_dir_all(media_dir) {
        tracing::warn!("history export: failed to create media dir {media_dir:?}: {e}");
        return descriptors
            .into_iter()
            .map(|d| (d, ImageOutcome::Failed))
            .collect();
    }

    // Pre-assign filenames sequentially (cheap, no I/O) so the concurrent
    // downloads below never race on collision-avoidance bookkeeping.
    let planned: Vec<(ImageDescriptor, String)> = descriptors
        .into_iter()
        .map(|d| {
            // A sender controls the name, so its extension is never kept: the
            // on-disk extension comes from the downloaded bytes (below).
            let stem = unique_file_name(&extensionless_stem(&d.original_name), used_names);
            (d, stem)
        })
        .collect();

    stream::iter(planned)
        .map(|(desc, stem)| {
            let client = client.clone();
            let media_dir = media_dir.to_path_buf();
            let cancel = Arc::clone(cancel);
            async move {
                if cancel.load(Ordering::Relaxed) {
                    return (desc, ImageOutcome::Skipped);
                }
                match super::super::media::download_media_outcome(
                    &client,
                    super::super::media::MEDIA_KIND_SOURCE_FULL,
                    &desc.source,
                    0,
                    0,
                    false,
                )
                .await
                {
                    super::super::media::MediaFetchOutcome::Failed => (desc, ImageOutcome::Failed),
                    super::super::media::MediaFetchOutcome::TooLarge => {
                        (desc, ImageOutcome::TooLarge)
                    }
                    super::super::media::MediaFetchOutcome::Ok(bytes) => {
                        // `download_media_outcome` returns raw bytes, no
                        // content-type. A sender chooses the name, so a
                        // "photo.html" or "x.svg" must never be written out
                        // under that extension (the export links straight to
                        // the saved file): the extension is derived from the
                        // magic bytes, and anything that isn't a browser-safe
                        // raster image is not saved at all.
                        let Some(ext) = sniff_image_extension(&bytes) else {
                            return (desc, ImageOutcome::Failed);
                        };
                        let final_name = format!("{stem}.{ext}");
                        match crate::private_fs::write(&media_dir.join(&final_name), &bytes).await {
                            Ok(()) => (
                                desc,
                                ImageOutcome::Saved {
                                    rel_path: final_name,
                                },
                            ),
                            Err(_) => (desc, ImageOutcome::Failed),
                        }
                    }
                }
            }
        })
        .buffered(max_concurrent.max(1))
        .collect()
        .await
}

/// Images are saved under their original filename by default. Only on an
/// actual collision (two images in the room share the same original name)
/// does a disambiguating number get added — appended before the
/// extension, e.g. "photo.jpg" -> "photo-1.jpg", not as some ID-based
/// prefix on every file regardless of whether it's ever needed.
fn unique_file_name(original_name: &str, used: &mut HashSet<String>) -> String {
    let base_name = if original_name.is_empty() {
        "file".to_string()
    } else {
        sanitize_component(original_name)
    };
    // Collisions are checked case-insensitively: the default filesystems on
    // Windows and macOS treat `Photo.jpg` and `photo.JPG` as one file.
    if used.insert(base_name.to_lowercase()) {
        return base_name;
    }
    let mut n = 1u32;
    loop {
        let alt = insert_disambiguator(&base_name, n);
        if used.insert(alt.to_lowercase()) {
            return alt;
        }
        n += 1;
    }
}

/// Lower-cased stems of the files already in `media_dir` (empty when it does
/// not exist), to seed [`unique_file_name`]'s set when an export resumes.
pub(super) fn saved_stems(media_dir: &Path) -> HashSet<String> {
    let Ok(rd) = std::fs::read_dir(media_dir) else {
        return HashSet::new();
    };
    rd.flatten()
        .filter_map(|e| {
            let name = e.file_name().to_string_lossy().to_lowercase();
            Some(
                name.rsplit_once('.')
                    .map_or(name.clone(), |(s, _)| s.to_owned()),
            )
        })
        .collect()
}

/// Inserts "-{n}" before the last '.'-delimited extension, or appends it
/// if there's no extension (or the "extension" is the whole name, e.g. a
/// dotfile-style ".jpg" with nothing before the dot).
fn insert_disambiguator(name: &str, n: u32) -> String {
    match name.rfind('.') {
        Some(idx) if idx > 0 => format!("{}-{n}{}", &name[..idx], &name[idx..]),
        _ => format!("{name}-{n}"),
    }
}

/// A sender-supplied name made safe to use as a file stem: sanitized, with
/// every '.' replaced so no sender-chosen extension survives
/// ("invoice.html" -> "invoice_html"; the real extension is added from the
/// downloaded bytes).
fn extensionless_stem(original_name: &str) -> String {
    sanitize_component(original_name).replace('.', "_")
}

/// Sniffs a browser-safe raster image extension from its magic bytes. This is
/// the only source of the saved file's extension (`download_media_outcome`
/// returns raw bytes with no content-type, and the sender's name is
/// untrusted). Deliberately has no SVG/HTML entry: those can carry script.
fn sniff_image_extension(bytes: &[u8]) -> Option<&'static str> {
    if bytes.starts_with(b"\x89PNG\r\n\x1a\n") {
        Some("png")
    } else if bytes.starts_with(b"\xFF\xD8\xFF") {
        Some("jpg")
    } else if bytes.starts_with(b"GIF87a") || bytes.starts_with(b"GIF89a") {
        Some("gif")
    } else if bytes.len() >= 12 && &bytes[0..4] == b"RIFF" && &bytes[8..12] == b"WEBP" {
        Some("webp")
    } else if bytes.len() >= 12
        && &bytes[4..8] == b"ftyp"
        && (&bytes[8..12] == b"avif" || &bytes[8..12] == b"avis")
    {
        Some("avif")
    } else if bytes.starts_with(b"BM") && bytes.len() >= 26 {
        Some("bmp")
    } else {
        None
    }
}

/// Windows device names: a file whose stem is one of these (any case, any
/// extension) can't be created normally on Windows.
const WINDOWS_RESERVED_STEMS: [&str; 22] = [
    "CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8",
    "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9",
];

/// Strips characters illegal (or awkward) in a filename on Windows, macOS,
/// or Linux, and caps length so a long caption-derived name can't exceed
/// filesystem limits.
fn sanitize_component(s: &str) -> String {
    let cleaned: String = s
        .chars()
        .map(|c| match c {
            '/' | '\\' | ':' | '*' | '?' | '"' | '<' | '>' | '|' | '\0' => '_',
            c if c.is_control() => '_',
            c => c,
        })
        .collect();
    let trimmed = cleaned.trim().trim_matches('.');
    // Truncation can end on a dot or space, which Windows silently strips.
    // Name limits count bytes (255 on ext4 and APFS); leave room for a suffix.
    let mut capped = String::new();
    for c in trimmed.chars() {
        if capped.len() + c.len_utf8() > 200 || capped.chars().count() == 120 {
            break;
        }
        capped.push(c);
    }
    let capped = capped.trim_end_matches(['.', ' ']).to_string();
    if capped.is_empty() {
        return "file".to_string();
    }
    let stem = capped.split('.').next().unwrap_or("").trim_end();
    if WINDOWS_RESERVED_STEMS
        .iter()
        .any(|r| r.eq_ignore_ascii_case(stem))
    {
        format!("_{capped}")
    } else {
        capped
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sniff_image_extension_recognizes_png() {
        let mut bytes = vec![0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A];
        bytes.extend_from_slice(&[0, 0, 0, 0]);
        assert_eq!(sniff_image_extension(&bytes), Some("png"));
    }

    #[test]
    fn sniff_image_extension_recognizes_jpeg() {
        assert_eq!(
            sniff_image_extension(&[0xFF, 0xD8, 0xFF, 0xE0]),
            Some("jpg")
        );
    }

    #[test]
    fn sniff_image_extension_recognizes_gif() {
        assert_eq!(sniff_image_extension(b"GIF89a...."), Some("gif"));
    }

    #[test]
    fn sniff_image_extension_recognizes_webp() {
        let mut bytes = b"RIFF".to_vec();
        bytes.extend_from_slice(&[0, 0, 0, 0]); // file size, irrelevant here
        bytes.extend_from_slice(b"WEBP");
        assert_eq!(sniff_image_extension(&bytes), Some("webp"));
    }

    #[test]
    fn sniff_image_extension_unknown_bytes_returns_none() {
        assert_eq!(sniff_image_extension(b"not an image"), None);
    }

    #[test]
    fn saved_stems_seed_the_name_set_for_a_resumed_export() {
        let dir = std::env::temp_dir().join(format!("tess-stems-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        std::fs::write(dir.join("Photo.JPG"), b"x").unwrap();
        let mut used = saved_stems(&dir);
        assert!(used.contains("photo"));
        assert_eq!(unique_file_name("photo", &mut used), "photo-1");
        let _ = std::fs::remove_dir_all(&dir);
        assert!(saved_stems(&dir).is_empty());
    }

    #[test]
    fn extensionless_stem_drops_sender_chosen_extensions() {
        assert_eq!(extensionless_stem("invoice.html"), "invoice_html");
        assert_eq!(extensionless_stem("x.svg"), "x_svg");
        assert_eq!(extensionless_stem("evil.exe.png"), "evil_exe_png");
        assert_eq!(extensionless_stem("Dr. Smith"), "Dr_ Smith");
        assert_eq!(extensionless_stem("Alice"), "Alice");
        assert_eq!(extensionless_stem("../../etc/passwd"), "____etc_passwd");
    }

    #[test]
    fn extensionless_stems_stay_unique_across_different_sender_extensions() {
        // "a.png" and "a.html" used to be distinct names; once the extension
        // comes from the bytes they must still not collide.
        let mut used = HashSet::new();
        let a = unique_file_name(&extensionless_stem("a.png"), &mut used);
        let b = unique_file_name(&extensionless_stem("a.html"), &mut used);
        assert_ne!(a, b);
    }

    #[test]
    fn sniff_image_extension_has_no_svg_or_html() {
        assert_eq!(
            sniff_image_extension(b"<svg xmlns='http://www.w3.org/2000/svg'/>"),
            None
        );
        assert_eq!(
            sniff_image_extension(b"<html><script>alert(1)</script>"),
            None
        );
    }

    #[test]
    fn sniff_image_extension_recognizes_avif_and_bmp() {
        let mut avif = vec![0, 0, 0, 0x1c];
        avif.extend_from_slice(b"ftypavif");
        assert_eq!(sniff_image_extension(&avif), Some("avif"));
        let mut bmp = b"BM".to_vec();
        bmp.resize(30, 0);
        assert_eq!(sniff_image_extension(&bmp), Some("bmp"));
    }

    #[test]
    fn sanitize_component_strips_illegal_characters() {
        assert_eq!(
            sanitize_component("a/b\\c:d*e?f\"g<h>i|j"),
            "a_b_c_d_e_f_g_h_i_j"
        );
    }

    #[test]
    fn sanitize_component_avoids_windows_reserved_names() {
        assert_eq!(sanitize_component("CON"), "_CON");
        assert_eq!(sanitize_component("nul.txt"), "_nul.txt");
        assert_eq!(sanitize_component("Com1.jpg"), "_Com1.jpg");
        assert_eq!(sanitize_component("console.txt"), "console.txt");
        assert_eq!(sanitize_component("LPT10"), "LPT10");
    }

    #[test]
    fn sanitize_component_caps_length() {
        let long = "x".repeat(500);
        assert_eq!(sanitize_component(&long).chars().count(), 120);
    }

    #[test]
    fn sanitize_component_empty_falls_back_to_file() {
        assert_eq!(sanitize_component(""), "file");
        assert_eq!(sanitize_component("..."), "file");
    }

    #[test]
    fn sanitize_component_drops_a_dot_left_by_the_length_cap() {
        let name = format!("{}. b", "a".repeat(119));
        assert_eq!(sanitize_component(&name), "a".repeat(119));
    }

    #[test]
    fn unique_file_name_collides_case_insensitively() {
        let mut used = HashSet::new();
        assert_eq!(unique_file_name("Photo.jpg", &mut used), "Photo.jpg");
        assert_eq!(unique_file_name("photo.JPG", &mut used), "photo-1.JPG");
    }

    #[test]
    fn unique_file_name_uses_original_name_by_default() {
        let mut used = HashSet::new();
        assert_eq!(unique_file_name("photo.jpg", &mut used), "photo.jpg");
    }

    #[test]
    fn unique_file_name_dedupes_on_collision_by_numbering_before_extension() {
        let mut used = HashSet::new();
        let a = unique_file_name("photo.jpg", &mut used);
        let b = unique_file_name("photo.jpg", &mut used);
        let c = unique_file_name("photo.jpg", &mut used);
        assert_eq!(a, "photo.jpg");
        assert_eq!(b, "photo-1.jpg");
        assert_eq!(c, "photo-2.jpg");
    }

    #[test]
    fn unique_file_name_empty_original_name_falls_back_to_file() {
        let mut used = HashSet::new();
        assert_eq!(unique_file_name("", &mut used), "file");
    }

    #[test]
    fn unique_file_name_collision_without_extension_just_appends() {
        let mut used = HashSet::new();
        let a = unique_file_name("attachment", &mut used);
        let b = unique_file_name("attachment", &mut used);
        assert_eq!(a, "attachment");
        assert_eq!(b, "attachment-1");
    }

    #[test]
    fn insert_disambiguator_handles_leading_dot_as_no_extension() {
        // A name like ".jpg" has nothing before the dot to treat as a
        // basename, so it's not a real "extension" to preserve.
        assert_eq!(insert_disambiguator(".jpg", 1), ".jpg-1");
    }

    #[test]
    fn long_non_ascii_names_fit_a_filesystem_name() {
        let name = sanitize_component(&"\u{4f60}".repeat(120));
        assert!(name.len() <= 200, "{} bytes", name.len());
        assert!(!name.is_empty());
    }
}
