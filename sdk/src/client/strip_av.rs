//! Removal of privacy-sensitive metadata (GPS atoms, tags, comments, XMP)
//! from audio and video uploads: MP4/MOV/M4A/3GP, WebM/Matroska, WAV/AVI,
//! MP3/AAC (ID3, APE, Lyrics3), FLAC and Ogg (Vorbis/Opus/Theora).
//!
//! The container formats whose payload holds absolute offsets (MP4 `stco`,
//! AVI indexes, Matroska seeks) are rewritten size-preserving: the unwanted
//! box/chunk/element is overwritten with a `free`/`JUNK`/`Void` of the same
//! length, so nothing after it moves. Streams without offsets are rebuilt.
//! Media streams are never touched. Anything unrecognised or unparseable is
//! `None`; callers refuse the upload rather than send the original.

use super::strip_meta::{iso_boxes, IsoBox};
use std::borrow::Cow;

/// The stripped bytes (borrowed when there was nothing to remove), or None
/// when the file cannot be confidently stripped. A parser panic is None too.
pub(super) fn strip_av_for_upload(bytes: &[u8]) -> Option<Cow<'_, [u8]>> {
    let out = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| strip_inner(bytes)))
        .ok()
        .flatten()?;
    Some(if out == bytes {
        Cow::Borrowed(bytes)
    } else {
        Cow::Owned(out)
    })
}

fn strip_inner(b: &[u8]) -> Option<Vec<u8>> {
    if b.len() >= 12 && &b[4..8] == b"ftyp" {
        strip_iso(b)
    } else if b.starts_with(&[0x1A, 0x45, 0xDF, 0xA3]) {
        strip_ebml(b)
    } else if b.len() >= 12 && &b[..4] == b"RIFF" {
        strip_riff(b)
    } else if b.starts_with(b"OggS") {
        strip_ogg(b)
    } else {
        let head = id3v2_len(b)?;
        let rest = &b[head..];
        if rest.starts_with(b"fLaC") {
            strip_flac(rest)
        } else {
            strip_mpeg_audio(rest)
        }
    }
}

// ---------------------------------------------------------------------------
// ISO base media (MP4, MOV, M4A, 3GP)
// ---------------------------------------------------------------------------

/// Overwrites a box with a same-sized `free` box.
fn blank_box(out: &mut [u8], bx: &IsoBox) {
    out[bx.start + 4..bx.start + 8].copy_from_slice(b"free");
    out[bx.payload..bx.end].fill(0);
}

/// `udta` (©xyz location, tags), `meta` (iTunes/Apple keys), `uuid` (XMP and
/// vendor data), `XMP_`, and the slack in `free`/`skip` boxes.
fn is_iso_metadata(ty: &[u8; 4]) -> bool {
    matches!(
        ty,
        b"udta" | b"meta" | b"uuid" | b"XMP_" | b"free" | b"skip"
    )
}

fn strip_iso(b: &[u8]) -> Option<Vec<u8>> {
    let mut out = b.to_vec();
    let mut saw_moov = false;
    let mut saw_fragment = false;
    let mut saw_data_track = false;
    let boxes = iso_boxes(b, 0, b.len())?;
    let fragmented = boxes.iter().any(|bx| &bx.ty == b"moof");
    for bx in boxes {
        saw_fragment |= &bx.ty == b"moof";
        if &bx.ty == b"moov" {
            saw_moov = true;
            for child in iso_boxes(b, bx.payload, bx.end)? {
                if is_iso_metadata(&child.ty) {
                    blank_box(&mut out, &child);
                } else if &child.ty == b"mvhd" {
                    zero_header_times(&mut out, &child);
                } else if &child.ty == b"trak" {
                    saw_data_track |= strip_track(b, &mut out, &child, fragmented)?;
                    for t in iso_boxes(b, child.payload, child.end)? {
                        if is_iso_metadata(&t.ty) {
                            blank_box(&mut out, &t);
                        }
                    }
                }
            }
        } else if is_iso_metadata(&bx.ty) {
            blank_box(&mut out, &bx);
        }
    }
    // A fragmented file keeps its sample tables elsewhere, so a data track in
    // one can't be blanked here: refuse it rather than upload it.
    (saw_moov && !(saw_fragment && saw_data_track)).then_some(out)
}

/// Zeroes the creation and modification times of an `mvhd`/`tkhd`/`mdhd`.
fn zero_header_times(out: &mut [u8], bx: &IsoBox) {
    let len = match out.get(bx.payload) {
        Some(0) => 8,
        Some(1) => 16,
        _ => return,
    };
    if let Some(times) = out[..bx.end].get_mut(bx.payload + 4..bx.payload + 4 + len) {
        times.fill(0);
    }
}

fn child_box(b: &[u8], parent: &IsoBox, ty: &[u8; 4]) -> Option<Option<IsoBox>> {
    Some(
        iso_boxes(b, parent.payload, parent.end)?
            .into_iter()
            .find(|c| &c.ty == ty),
    )
}

/// Blanks a track's header times and the samples of data tracks: GoPro, DJI
/// and camera-motion telemetry carry GPS. Video, audio and timecode are kept,
/// and so are subtitles and chapters unless they read like a position log (DJI
/// writes one as subtitles). Returns whether samples were treated as data;
/// `None` when they can't be located.
fn strip_track(b: &[u8], out: &mut [u8], trak: &IsoBox, fragmented: bool) -> Option<bool> {
    if let Some(tkhd) = child_box(b, trak, b"tkhd")? {
        zero_header_times(out, &tkhd);
    }
    let Some(mdia) = child_box(b, trak, b"mdia")? else {
        return Some(false);
    };
    if let Some(mdhd) = child_box(b, &mdia, b"mdhd")? {
        zero_header_times(out, &mdhd);
    }
    let Some(hdlr) = child_box(b, &mdia, b"hdlr")? else {
        return Some(false);
    };
    // version/flags, pre_defined, handler_type
    let handler = b[..hdlr.end].get(hdlr.payload + 8..hdlr.payload + 12)?;
    if matches!(handler, b"vide" | b"soun" | b"tmcd") {
        return Some(false);
    }
    let minf = child_box(b, &mdia, b"minf")??;
    let stbl = child_box(b, &minf, b"stbl")??;
    let mut ranges = Vec::new();
    sample_ranges(b, &stbl, &mut ranges)?;
    // Text that can't all be read counts as data.
    if !fragmented
        && matches!(handler, b"text" | b"sbtl" | b"subt" | b"clcp")
        && !ranges.is_empty()
        && !ranges
            .iter()
            .any(|r| b.get(r.clone()).is_some_and(has_position))
    {
        return Some(false);
    }
    for range in ranges {
        out.get_mut(range)?.fill(0);
    }
    Some(true)
}

/// Whether a text sample may be a position log. A guess, erring towards yes:
/// a subtitle it blanks is a smaller loss than a location it sends.
fn has_position(sample: &[u8]) -> bool {
    // Dropping zero bytes reads UTF-16 text that is plain ASCII too.
    let utf16 = sample
        .windows(2)
        .any(|w| w == [0xFE, 0xFF] || w == [0xFF, 0xFE]);
    let text: Vec<u8> = sample
        .iter()
        .filter(|&&c| c != 0)
        .map(u8::to_ascii_lowercase)
        .collect();
    let has = |word: &[u8]| text.windows(word.len()).any(|w| w == word);
    // Four or more decimals: a coordinate in degrees.
    let precise = text
        .split(|c| !c.is_ascii_digit() && *c != b'.')
        .any(|number| {
            number.iter().position(|&c| c == b'.').is_some_and(|dot| {
                dot > 0
                    && number[dot + 1..]
                        .iter()
                        .take_while(|c| c.is_ascii_digit())
                        .count()
                        >= 4
            })
        });
    // tx3g samples start with a two-byte length, which may look like letters.
    let words = |t: &[u8]| {
        t.split(|c| !c.is_ascii_alphabetic())
            .any(|w| matches!(w, b"lat" | b"lon" | b"lng"))
    };
    precise
        || [
            &b"gps"[..],
            b"latitude",
            b"longitude",
            b"$gp",
            b"$gn",
            b"$gl",
            "\u{b0}".as_bytes(),
        ]
        .iter()
        .any(|w| has(w))
        || (utf16 && has(&[0xB0]))
        || words(&text)
        || words(text.get(1..).unwrap_or_default())
}

/// Collects where every sample the table `stbl` points at lies.
fn sample_ranges(b: &[u8], stbl: &IsoBox, out: &mut Vec<std::ops::Range<usize>>) -> Option<()> {
    let u32_at = |bx: &IsoBox, pos: usize| -> Option<usize> {
        let v = b[..bx.end].get(bx.payload + pos..bx.payload + pos + 4)?;
        Some(u32::from_be_bytes(v.try_into().ok()?) as usize)
    };
    let (offsets, wide) = match child_box(b, stbl, b"stco")? {
        Some(bx) => (bx, false),
        None => (child_box(b, stbl, b"co64")??, true),
    };
    let chunk_count = u32_at(&offsets, 4)?;
    if chunk_count == 0 {
        return Some(()); // empty table (a fragmented file's moov)
    }
    let stsz = child_box(b, stbl, b"stsz")??;
    let stsc = child_box(b, stbl, b"stsc")??;
    let fixed_size = u32_at(&stsz, 4)?;
    let sample_count = u32_at(&stsz, 8)?;
    let runs = u32_at(&stsc, 4)?;
    let mut sample = 0usize;
    let mut run = 0usize;
    for chunk in 0..chunk_count {
        // stsc runs are (first_chunk, samples_per_chunk, description), 1-based.
        while run + 1 < runs && u32_at(&stsc, 8 + (run + 1) * 12)? <= chunk + 1 {
            run += 1;
        }
        let per_chunk = u32_at(&stsc, 8 + run * 12 + 4)?;
        let mut len = 0usize;
        for _ in 0..per_chunk {
            if sample >= sample_count {
                break;
            }
            len = len.checked_add(match fixed_size {
                0 => u32_at(&stsz, 12 + sample * 4)?,
                n => n,
            })?;
            sample += 1;
        }
        let at = if wide {
            let hi = u32_at(&offsets, 8 + chunk * 8)? as u64;
            let lo = u32_at(&offsets, 12 + chunk * 8)? as u64;
            usize::try_from(hi << 32 | lo).ok()?
        } else {
            u32_at(&offsets, 8 + chunk * 4)?
        };
        let end = at.checked_add(len).filter(|&e| e <= b.len())?;
        out.push(at..end);
    }
    Some(())
}

// ---------------------------------------------------------------------------
// Matroska / WebM (EBML)
// ---------------------------------------------------------------------------

const EBML_SEGMENT: u32 = 0x1853_8067;
const EBML_INFO: u32 = 0x1549_A966;
const EBML_TITLE: u32 = 0x7BA9;
const EBML_CLUSTER: u32 = 0x1F43_B675;
const EBML_VOID: u8 = 0xEC;
/// Tags, Chapters, Attachments (cover art and fonts can carry anything).
const EBML_DROP: [u32; 3] = [0x1254_C367, 0x1043_A770, 0x1941_A469];

/// An element ID (marker bits kept) and its encoded length.
fn ebml_id(b: &[u8], pos: usize) -> Option<(u32, usize)> {
    let first = *b.get(pos)?;
    let len = first.leading_zeros() as usize + 1;
    if len > 4 {
        return None;
    }
    let mut v = 0u32;
    for i in 0..len {
        v = (v << 8) | *b.get(pos + i)? as u32;
    }
    Some((v, len))
}

/// An element size (None = unknown) and its encoded length.
fn ebml_size(b: &[u8], pos: usize) -> Option<(Option<u64>, usize)> {
    let first = *b.get(pos)?;
    let len = first.leading_zeros() as usize + 1;
    if len > 8 {
        return None;
    }
    let mut v = (first as u64) & ((1u64 << (8 - len)) - 1);
    let mut all_ones = v == (1u64 << (8 - len)) - 1;
    for i in 1..len {
        let byte = *b.get(pos + i)?;
        all_ones &= byte == 0xFF;
        v = (v << 8) | byte as u64;
    }
    Some((if all_ones { None } else { Some(v) }, len))
}

/// Overwrites `[start, end)` with one Void element.
fn ebml_void(out: &mut [u8], start: usize, end: usize) -> Option<()> {
    let total = end - start;
    if total < 2 {
        return None;
    }
    out[start] = EBML_VOID;
    if total - 2 <= 126 {
        out[start + 1] = 0x80 | (total - 2) as u8;
        out[start + 2..end].fill(0);
    } else if total - 3 <= 16382 {
        let n = (total - 3) as u16 | 0x4000;
        out[start + 1..start + 3].copy_from_slice(&n.to_be_bytes());
        out[start + 3..end].fill(0);
    } else {
        let n = (total - 9) as u64;
        out[start + 1] = 0x01;
        out[start + 2..start + 9].copy_from_slice(&n.to_be_bytes()[1..]);
        out[start + 9..end].fill(0);
    }
    Some(())
}

/// Walks the children of `[start, end)`, voiding what `drop` selects and
/// calling `descend` for elements to look inside. A live-stream Cluster of
/// unknown size is walked child by child, so that what follows it is still
/// seen; any other unknown size is refused.
fn ebml_walk(
    out: &mut [u8],
    start: usize,
    end: usize,
    drop: &dyn Fn(u32) -> bool,
    descend: &dyn Fn(&mut [u8], u32, usize, usize) -> Option<()>,
) -> Option<()> {
    let mut pos = start;
    while pos < end {
        let (id, il) = ebml_id(out, pos)?;
        let (size, sl) = ebml_size(out, pos + il)?;
        let payload = pos + il + sl;
        let Some(size) = size else {
            if id != EBML_CLUSTER {
                return None;
            }
            pos = payload;
            continue;
        };
        let elem_end = payload.checked_add(usize::try_from(size).ok()?)?;
        if elem_end > end {
            return None;
        }
        if drop(id) {
            ebml_void(out, pos, elem_end)?;
        } else {
            descend(out, id, payload, elem_end)?;
        }
        pos = elem_end;
    }
    Some(())
}

fn strip_ebml(b: &[u8]) -> Option<Vec<u8>> {
    let mut out = b.to_vec();
    let len = out.len();
    let mut saw_segment = false;
    let in_info = |out: &mut [u8], _id: u32, s: usize, e: usize| {
        ebml_walk(out, s, e, &|id| id == EBML_TITLE, &|_, _, _, _| Some(()))
    };
    let in_segment = |out: &mut [u8], id: u32, s: usize, e: usize| {
        if id == EBML_INFO {
            in_info(out, id, s, e)
        } else {
            Some(())
        }
    };
    let top = |out: &mut [u8], id: u32, s: usize, e: usize| {
        if id == EBML_SEGMENT {
            ebml_walk(out, s, e, &|id| EBML_DROP.contains(&id), &in_segment)
        } else {
            Some(())
        }
    };
    // A Segment of unknown size runs to the end of the file.
    let mut pos = 0;
    while pos < len {
        let (id, il) = ebml_id(&out, pos)?;
        let (size, sl) = ebml_size(&out, pos + il)?;
        let payload = pos + il + sl;
        let elem_end = match size {
            Some(n) => payload.checked_add(usize::try_from(n).ok()?)?,
            None if id == EBML_SEGMENT => len,
            None => return None,
        };
        if elem_end > len {
            return None;
        }
        if id == EBML_SEGMENT {
            saw_segment = true;
        }
        top(&mut out, id, payload, elem_end)?;
        pos = elem_end;
    }
    saw_segment.then_some(out)
}

// ---------------------------------------------------------------------------
// RIFF (WAV, AVI)
// ---------------------------------------------------------------------------

fn strip_riff(b: &[u8]) -> Option<Vec<u8>> {
    let is_wave = &b[8..12] == b"WAVE";
    if !is_wave && &b[8..12] != b"AVI " {
        return None; // WebP and other RIFF forms are not audio/video
    }
    let riff_end = (u32::from_le_bytes(b[4..8].try_into().ok()?) as usize).checked_add(8)?;
    if riff_end > b.len() || riff_end < 12 {
        return None;
    }
    // OpenDML continues a large AVI in further RIFF chunks: cutting there
    // would send half the video.
    if b[riff_end..].starts_with(b"RIFF") {
        return None;
    }
    // Data after the declared end is dropped, like appended image data.
    let mut out = b[..riff_end].to_vec();
    let mut pos = 12;
    while pos + 8 <= riff_end {
        let id: [u8; 4] = b[pos..pos + 4].try_into().ok()?;
        let size = u32::from_le_bytes(b[pos + 4..pos + 8].try_into().ok()?) as usize;
        let payload = pos + 8;
        let end = payload.checked_add(size)?;
        if end > riff_end {
            return None;
        }
        let drop = if is_wave {
            !matches!(&id, b"fmt " | b"data" | b"fact")
        } else {
            match &id {
                b"LIST" => b.get(payload..payload + 4) == Some(b"INFO"),
                b"JUNK" | b"id3 " | b"ID3 " | b"iXML" | b"_PMX" | b"XMP_" => true,
                _ => false,
            }
        };
        if drop {
            out[pos..pos + 4].copy_from_slice(b"JUNK");
            out[payload..end].fill(0);
        }
        pos = end + (size & 1);
    }
    Some(out)
}

// ---------------------------------------------------------------------------
// MP3 / AAC, FLAC
// ---------------------------------------------------------------------------

/// Length of the ID3v2 tag(s) at the start of `b` (0 when there is none).
fn id3v2_len(b: &[u8]) -> Option<usize> {
    let mut pos = 0;
    while b[pos..].starts_with(b"ID3") {
        let h = b.get(pos..pos + 10)?;
        if h[6..10].iter().any(|v| v & 0x80 != 0) {
            return None;
        }
        let size = h[6..10].iter().fold(0usize, |a, v| (a << 7) | *v as usize);
        let footer = if h[5] & 0x10 != 0 { 10 } else { 0 };
        pos = pos.checked_add(10 + size + footer)?;
        if pos > b.len() {
            return None;
        }
    }
    Some(pos)
}

fn strip_mpeg_audio(b: &[u8]) -> Option<Vec<u8>> {
    // Padding between the tag and the first frame.
    let start = b.iter().position(|v| *v != 0)?;
    let mut end = b.len();
    if !(b[start] == 0xFF && b.get(start + 1)? & 0xE0 == 0xE0) {
        return None;
    }
    loop {
        let t = &b[start..end];
        if t.ends_with(b"LYRICSEND") {
            return None; // Lyrics3 v1 has no length to cut by
        } else if t.len() >= 128 && &t[t.len() - 128..t.len() - 125] == b"TAG" {
            end -= 128;
        } else if t.len() >= 21 && t.ends_with(b"LYRICS200") {
            let digits = t.get(t.len() - 21..t.len() - 15)?;
            let n: usize = std::str::from_utf8(digits).ok()?.parse().ok()?;
            end = end.checked_sub(n + 15)?;
        } else if t.len() >= 32 && &t[t.len() - 32..t.len() - 24] == b"APETAGEX" {
            let f = &t[t.len() - 32..];
            let size = u32::from_le_bytes(f[12..16].try_into().ok()?) as usize;
            let has_header = u32::from_le_bytes(f[20..24].try_into().ok()?) & 0x8000_0000 != 0;
            end = end.checked_sub(size + if has_header { 32 } else { 0 })?;
        } else {
            break;
        }
        if end <= start {
            return None;
        }
    }
    Some(b[start..end].to_vec())
}

/// Keeps STREAMINFO and SEEKTABLE, drops comments, pictures, application
/// blocks, cue sheets and padding.
fn strip_flac(b: &[u8]) -> Option<Vec<u8>> {
    let mut kept: Vec<&[u8]> = Vec::new();
    let mut pos = 4;
    loop {
        let h = b.get(pos..pos + 4)?;
        let len = ((h[1] as usize) << 16) | ((h[2] as usize) << 8) | h[3] as usize;
        let end = pos.checked_add(4 + len)?;
        if end > b.len() {
            return None;
        }
        if matches!(h[0] & 0x7F, 0 | 3) {
            kept.push(&b[pos..end]);
        }
        pos = end;
        if h[0] & 0x80 != 0 {
            break;
        }
    }
    if kept.first()?[0] & 0x7F != 0 {
        return None; // STREAMINFO must come first
    }
    let mut out = Vec::with_capacity(b.len());
    out.extend_from_slice(b"fLaC");
    let last = kept.len() - 1;
    for (i, blk) in kept.iter().enumerate() {
        let mut first = blk[0] & 0x7F;
        if i == last {
            first |= 0x80;
        }
        out.push(first);
        out.extend_from_slice(&blk[1..]);
    }
    out.extend_from_slice(&b[pos..]);
    Some(out)
}

// ---------------------------------------------------------------------------
// Ogg (Vorbis, Opus, Theora)
// ---------------------------------------------------------------------------

fn ogg_crc(data: &[u8]) -> u32 {
    let mut crc = 0u32;
    for &byte in data {
        crc ^= (byte as u32) << 24;
        for _ in 0..8 {
            crc = if crc & 0x8000_0000 != 0 {
                (crc << 1) ^ 0x04C1_1DB7
            } else {
                crc << 1
            };
        }
    }
    crc
}

/// An empty comment header of the codec `pkt` starts as; None for codecs
/// without a known layout (Speex, FLAC-in-Ogg).
fn empty_comment_packet(pkt: &[u8]) -> Option<Vec<u8>> {
    let (magic, framing): (&[u8], bool) = if pkt.starts_with(b"OpusTags") {
        (b"OpusTags", false)
    } else if pkt.starts_with(b"\x03vorbis") {
        (b"\x03vorbis", true)
    } else if pkt.starts_with(b"\x81theora") {
        (b"\x81theora", false)
    } else {
        return None;
    };
    let mut v = magic.to_vec();
    v.extend_from_slice(&[0; 8]); // empty vendor string, zero comments
    if framing {
        v.push(1);
    }
    Some(v)
}

/// One Ogg page, and which of its segments belong to a comment packet.
struct OggPage<'a> {
    header: &'a [u8],
    table: &'a [u8],
    data: &'a [u8],
    serial: [u8; 4],
    comment: Option<std::ops::Range<usize>>,
    comment_starts: bool,
}

/// Replaces the comment header (the second packet) of every stream with an
/// empty one. It may span pages (cover art) and streams may be multiplexed
/// (video with sound); lacing tables, sequence numbers and checksums are
/// rebuilt.
fn strip_ogg(b: &[u8]) -> Option<Vec<u8>> {
    #[derive(Default)]
    struct Stream {
        packet: usize, // index of the packet in progress
        comment: Vec<u8>,
        replacement: Option<Vec<u8>>,
        dropped: u32, // pages removed so far
    }
    let mut streams: std::collections::HashMap<[u8; 4], Stream> = Default::default();
    let mut pages = Vec::new();
    let mut pos = 0;
    while pos < b.len() {
        let header = b.get(pos..pos + 27)?;
        if &header[..4] != b"OggS" || header[4] != 0 {
            return None;
        }
        let nseg = header[26] as usize;
        let table = b.get(pos + 27..pos + 27 + nseg)?;
        let data_start = pos + 27 + nseg;
        let data_len: usize = table.iter().map(|v| *v as usize).sum();
        let data = b.get(data_start..data_start.checked_add(data_len)?)?;
        let serial: [u8; 4] = header[14..18].try_into().ok()?;
        // A second stream reusing a serial would slip through unstripped.
        if header[5] & 2 != 0 && streams.contains_key(&serial) {
            return None;
        }
        let stream = streams.entry(serial).or_default();
        let mut page = OggPage {
            header,
            table,
            data,
            serial,
            comment: None,
            comment_starts: false,
        };
        let mut at = 0;
        for (i, lace) in table.iter().enumerate() {
            let len = *lace as usize;
            if stream.packet == 1 {
                if page.comment.is_none() {
                    page.comment_starts = stream.comment.is_empty();
                    page.comment = Some(i..i);
                }
                page.comment.as_mut()?.end = i + 1;
                stream.comment.extend_from_slice(&data[at..at + len]);
            }
            at += len;
            if *lace < 255 {
                if stream.packet == 1 {
                    stream.replacement = Some(empty_comment_packet(&stream.comment)?);
                }
                stream.packet += 1;
            }
        }
        pages.push(page);
        pos = data_start + data_len;
    }
    if streams.is_empty() || streams.values().any(|s| s.replacement.is_none()) {
        return None;
    }

    let mut out = Vec::with_capacity(b.len());
    for page in pages {
        let stream = streams.get_mut(&page.serial)?;
        let len = |segs: &[u8]| segs.iter().map(|v| *v as usize).sum::<usize>();
        let mut header = page.header[..22].to_vec();
        let mut lacing = page.table.to_vec();
        let mut data = page.data.to_vec();
        if let Some(range) = page.comment.clone() {
            let before = len(&page.table[..range.start]);
            let old = len(&page.table[range.clone()]);
            let (new_lacing, new_data) = if page.comment_starts {
                let pkt = stream.replacement.as_deref()?;
                let mut l = vec![255u8; pkt.len() / 255];
                l.push((pkt.len() % 255) as u8);
                // No packet used to end here; header pages carry position 0.
                if header[6..14] == [0xFF; 8] {
                    header[6..14].fill(0);
                }
                (l, pkt)
            } else {
                header[5] &= !1; // no longer continues anything
                (Vec::new(), &[][..])
            };
            lacing.splice(range, new_lacing);
            data.splice(before..before + old, new_data.iter().copied());
        }
        if lacing.is_empty() {
            stream.dropped += 1;
            continue;
        }
        if lacing.len() > 255 {
            return None;
        }
        let seq = u32::from_le_bytes(header[18..22].try_into().ok()?);
        header[18..22].copy_from_slice(&seq.wrapping_sub(stream.dropped).to_le_bytes());
        let page_start = out.len();
        out.extend_from_slice(&header);
        out.extend_from_slice(&[0; 4]); // checksum, filled below
        out.push(lacing.len() as u8);
        out.extend_from_slice(&lacing);
        out.extend_from_slice(&data);
        let crc = ogg_crc(&out[page_start..]);
        out[page_start + 22..page_start + 26].copy_from_slice(&crc.to_le_bytes());
    }
    Some(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn iso_box(ty: &[u8; 4], payload: &[u8]) -> Vec<u8> {
        let mut v = ((payload.len() + 8) as u32).to_be_bytes().to_vec();
        v.extend_from_slice(ty);
        v.extend_from_slice(payload);
        v
    }

    fn has(hay: &[u8], needle: &[u8]) -> bool {
        hay.windows(needle.len()).any(|w| w == needle)
    }

    #[test]
    fn mp4_location_atoms_are_blanked_without_moving_anything() {
        let udta = iso_box(b"udta", &iso_box(b"\xA9xyz", b"+48.8584+002.2945/"));
        let trak = iso_box(
            b"trak",
            &[iso_box(b"tkhd", &[1; 8]), iso_box(b"udta", b"SECRET")].concat(),
        );
        let moov = iso_box(b"moov", &[iso_box(b"mvhd", &[2; 20]), udta, trak].concat());
        let mdat = iso_box(b"mdat", b"MEDIAMEDIA");
        let file = [iso_box(b"ftyp", b"isom\0\0\0\0isom"), moov, mdat].concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert_eq!(out.len(), file.len());
        assert!(!has(&out, b"+48.8584"));
        assert!(!has(&out, b"SECRET"));
        assert!(has(&out, b"MEDIAMEDIA"));
        assert!(has(&out, &[2; 20]));
    }

    fn full_box(ty: &[u8; 4], words: &[u32]) -> Vec<u8> {
        let body: Vec<u8> = words.iter().flat_map(|w| w.to_be_bytes()).collect();
        iso_box(ty, &body)
    }

    fn track(handler: &[u8; 4], offset: u32, size: u32) -> Vec<u8> {
        let hdlr = iso_box(b"hdlr", &[&[0u8; 8][..], handler, &[0u8; 12]].concat());
        let stbl = iso_box(
            b"stbl",
            &[
                full_box(b"stsz", &[0, size, 1]),
                full_box(b"stsc", &[0, 1, 1, 1, 1]),
                full_box(b"stco", &[0, 1, offset]),
            ]
            .concat(),
        );
        let mdhd = full_box(b"mdhd", &[0, 0x1111_1111, 0x2222_2222, 1000, 10]);
        let mdia = iso_box(b"mdia", &[mdhd, hdlr, iso_box(b"minf", &stbl)].concat());
        iso_box(b"trak", &mdia)
    }

    fn mp4_with_telemetry(tail: &[u8]) -> Vec<u8> {
        let ftyp = iso_box(b"ftyp", b"isom\0\0\0\0isom");
        let mdat = iso_box(b"mdat", b"FRAMESGPS:48.85,2.29");
        let data = (ftyp.len() + 8) as u32;
        let moov = iso_box(
            b"moov",
            &[track(b"vide", data, 6), track(b"meta", data + 6, 14)].concat(),
        );
        [ftyp, mdat, moov, tail.to_vec()].concat()
    }

    #[test]
    fn mp4_telemetry_samples_and_header_times_are_zeroed() {
        let file = mp4_with_telemetry(&[]);
        let out = strip_av_for_upload(&file).unwrap();
        assert_eq!(out.len(), file.len());
        assert!(has(&out, b"FRAMES"));
        assert!(!has(&out, b"48.85"));
        assert!(!has(&out, &0x1111_1111u32.to_be_bytes()));
        assert!(!has(&out, &0x2222_2222u32.to_be_bytes()));
    }

    #[test]
    fn mp4_subtitles_and_timecode_are_kept_unless_they_log_positions() {
        let file = |handler: &[u8; 4], text: &[u8]| {
            let ftyp = iso_box(b"ftyp", b"isom\0\0\0\0isom");
            let data = (ftyp.len() + 8) as u32;
            let moov = iso_box(
                b"moov",
                &[
                    track(b"vide", data, 6),
                    track(handler, data + 6, text.len() as u32),
                ]
                .concat(),
            );
            [ftyp, iso_box(b"mdat", &[b"FRAMES", text].concat()), moov].concat()
        };
        for handler in [b"sbtl", b"text", b"subt", b"clcp", b"tmcd"] {
            let input = file(handler, b"Hello there");
            let out = strip_av_for_upload(&input).unwrap();
            assert!(has(&out, b"Hello there"));
        }
        let utf16: Vec<u8> = "GPS 48".encode_utf16().flat_map(u16::to_be_bytes).collect();
        for log in [
            &b"GPS (2.29, 48.85)"[..],
            b"[latitude: 48.85]",
            b"lat 48.85 lon 2.29",
            b"$GPGGA,123519,4807.038,N",
            "48\u{b0}51' N".as_bytes(),
            &utf16,
        ] {
            let input = file(b"sbtl", log);
            let out = strip_av_for_upload(&input).unwrap();
            assert!(!has(&out, log));
        }
        // Its later samples can't be read, so a fragmented file is refused.
        let mut fragmented = file(b"text", b"Hello there");
        fragmented.extend(iso_box(b"moof", &[]));
        assert!(strip_av_for_upload(&fragmented).is_none());
    }

    #[test]
    fn fragmented_mp4_with_a_data_track_is_refused() {
        let file = mp4_with_telemetry(&iso_box(b"moof", &[]));
        assert!(strip_av_for_upload(&file).is_none());
    }

    #[test]
    fn mp4_without_moov_is_refused() {
        let file = [
            iso_box(b"ftyp", b"isom\0\0\0\0isom"),
            iso_box(b"mdat", b"x"),
        ]
        .concat();
        assert!(strip_av_for_upload(&file).is_none());
    }

    #[test]
    fn truncated_mp4_is_refused() {
        let mut file = [
            iso_box(b"ftyp", b"isom\0\0\0\0isom"),
            iso_box(b"moov", &[0; 16]),
        ]
        .concat();
        file.truncate(file.len() - 3);
        assert!(strip_av_for_upload(&file).is_none());
    }

    fn ebml_elem(id: &[u8], payload: &[u8]) -> Vec<u8> {
        let mut v = id.to_vec();
        v.push(0x80 | payload.len() as u8);
        v.extend_from_slice(payload);
        v
    }

    #[test]
    fn webm_tags_and_title_are_voided() {
        let info = ebml_elem(
            &[0x15, 0x49, 0xA9, 0x66],
            &ebml_elem(&[0x7B, 0xA9], b"MyTitle"),
        );
        let tags = ebml_elem(&[0x12, 0x54, 0xC3, 0x67], b"GPSTAG");
        let cluster = ebml_elem(&[0x1F, 0x43, 0xB6, 0x75], b"FRAMES");
        let segment = ebml_elem(&[0x18, 0x53, 0x80, 0x67], &[info, tags, cluster].concat());
        let file = [ebml_elem(&[0x1A, 0x45, 0xDF, 0xA3], b"webm"), segment].concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert_eq!(out.len(), file.len());
        assert!(!has(&out, b"MyTitle"));
        assert!(!has(&out, b"GPSTAG"));
        assert!(has(&out, b"FRAMES"));
    }

    #[test]
    fn wav_extra_chunks_become_junk() {
        let chunk = |id: &[u8; 4], d: &[u8]| {
            let mut v = id.to_vec();
            v.extend_from_slice(&(d.len() as u32).to_le_bytes());
            v.extend_from_slice(d);
            if d.len() % 2 == 1 {
                v.push(0);
            }
            v
        };
        let body = [
            b"WAVE".to_vec(),
            chunk(b"fmt ", &[1; 16]),
            chunk(b"LIST", b"INFOIART\x04\0\0\0Bob\0"),
            chunk(b"data", b"PCMPCM"),
        ]
        .concat();
        let mut file = b"RIFF".to_vec();
        file.extend_from_slice(&(body.len() as u32).to_le_bytes());
        file.extend_from_slice(&body);
        let out = strip_av_for_upload(&file).unwrap();
        assert_eq!(out.len(), file.len());
        assert!(!has(&out, b"IART"));
        assert!(has(&out, b"PCMPCM"));
    }

    #[test]
    fn tags_after_an_unknown_size_cluster_are_voided() {
        let mut cluster = vec![0x1F, 0x43, 0xB6, 0x75, 0xFF]; // size unknown
        cluster.extend(ebml_elem(&[0xA3], b"FRAMES"));
        let tags = ebml_elem(&[0x12, 0x54, 0xC3, 0x67], b"GPSTAG");
        let segment = ebml_elem(&[0x18, 0x53, 0x80, 0x67], &[cluster, tags].concat());
        let file = [ebml_elem(&[0x1A, 0x45, 0xDF, 0xA3], b"webm"), segment].concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert!(!has(&out, b"GPSTAG"));
        assert!(has(&out, b"FRAMES"));
    }

    #[test]
    fn avi_continuing_in_a_second_riff_is_refused() {
        let riff = |form: &[u8]| {
            let mut v = b"RIFF\x04\0\0\0".to_vec();
            v.extend_from_slice(form);
            v
        };
        let file = [riff(b"AVI "), riff(b"AVIX")].concat();
        assert!(strip_av_for_upload(&file).is_none());
    }

    #[test]
    fn mp3_tags_are_cut_from_both_ends() {
        let mut file = b"ID3\x03\0\0\0\0\0\x0A".to_vec();
        file.extend_from_slice(b"SECRETSECR");
        file.extend_from_slice(&[0xFF, 0xFB, 0x90, 0x00, 1, 2, 3, 4]);
        let mut v1 = vec![0u8; 128];
        v1[..3].copy_from_slice(b"TAG");
        v1[3..9].copy_from_slice(b"SECRET");
        file.extend_from_slice(&v1);
        let out = strip_av_for_upload(&file).unwrap();
        assert_eq!(&*out, &[0xFF, 0xFB, 0x90, 0x00, 1, 2, 3, 4]);
    }

    #[test]
    fn unknown_audio_is_refused() {
        assert!(strip_av_for_upload(b"just some bytes").is_none());
        assert!(strip_av_for_upload(&[]).is_none());
    }

    #[test]
    fn flac_comment_and_picture_blocks_are_dropped() {
        let block = |ty: u8, last: bool, d: &[u8]| {
            let mut v = vec![ty | if last { 0x80 } else { 0 }, 0, 0, d.len() as u8];
            v.extend_from_slice(d);
            v
        };
        let file = [
            b"fLaC".to_vec(),
            block(0, false, &[7; 34]),
            block(4, false, b"ARTIST=Bob"),
            block(6, true, b"COVERART"),
            b"FRAMES".to_vec(),
        ]
        .concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert!(!has(&out, b"ARTIST"));
        assert!(!has(&out, b"COVERART"));
        assert_eq!(out[4], 0x80, "STREAMINFO becomes the last block");
        assert!(out.ends_with(b"FRAMES"));
    }

    fn ogg_page_raw(seq: u32, flags: u8, table: &[u8], data: &[u8]) -> Vec<u8> {
        let mut v = b"OggS\0".to_vec();
        v.push(flags);
        v.extend_from_slice(&0u64.to_le_bytes());
        v.extend_from_slice(&[9, 9, 9, 9]);
        v.extend_from_slice(&seq.to_le_bytes());
        v.extend_from_slice(&[0; 4]);
        v.push(table.len() as u8);
        v.extend_from_slice(table);
        v.extend_from_slice(data);
        let crc = ogg_crc(&v);
        v[22..26].copy_from_slice(&crc.to_le_bytes());
        v
    }

    fn ogg_page(seq: u32, flags: u8, packets: &[&[u8]]) -> Vec<u8> {
        let mut table = Vec::new();
        let mut data = Vec::new();
        for p in packets {
            table.extend(std::iter::repeat_n(255u8, p.len() / 255));
            table.push((p.len() % 255) as u8);
            data.extend_from_slice(p);
        }
        ogg_page_raw(seq, flags, &table, &data)
    }

    #[test]
    fn opus_tags_are_replaced_and_pages_stay_valid() {
        let mut tags = b"OpusTags".to_vec();
        tags.extend_from_slice(&5u32.to_le_bytes());
        tags.extend_from_slice(b"SECRE");
        tags.extend_from_slice(&0u32.to_le_bytes());
        let file = [
            ogg_page(0, 2, &[b"OpusHead0000000000"]),
            ogg_page(1, 0, &[&tags]),
            ogg_page(2, 0, &[b"AUDIOAUDIO"]),
        ]
        .concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert!(!has(&out, b"SECRE"));
        assert!(has(&out, b"AUDIOAUDIO"));
        // Every page's stored checksum matches its content.
        let mut pos = 0;
        while pos < out.len() {
            let nseg = out[pos + 26] as usize;
            let len: usize = out[pos + 27..pos + 27 + nseg]
                .iter()
                .map(|v| *v as usize)
                .sum();
            let end = pos + 27 + nseg + len;
            let mut page = out[pos..end].to_vec();
            let stored = u32::from_le_bytes(page[22..26].try_into().unwrap());
            page[22..26].fill(0);
            assert_eq!(ogg_crc(&page), stored);
            pos = end;
        }
    }

    #[test]
    fn vorbis_comment_sharing_a_page_with_setup_is_replaced() {
        let mut comment = b"\x03vorbis".to_vec();
        comment.extend_from_slice(&6u32.to_le_bytes());
        comment.extend_from_slice(b"SECRET");
        comment.extend_from_slice(&0u32.to_le_bytes());
        comment.push(1);
        let file = [
            ogg_page(0, 2, &[b"\x01vorbis-ident"]),
            ogg_page(1, 0, &[&comment, b"\x05vorbis-setup"]),
        ]
        .concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert!(!has(&out, b"SECRET"));
        assert!(has(&out, b"\x05vorbis-setup"));
    }

    /// The checksum, sequence number and continued flag of every page.
    fn ogg_check_pages(out: &[u8]) -> Vec<(u32, u8)> {
        let mut seen = Vec::new();
        let mut pos = 0;
        while pos < out.len() {
            let nseg = out[pos + 26] as usize;
            let len: usize = out[pos + 27..pos + 27 + nseg]
                .iter()
                .map(|v| *v as usize)
                .sum();
            let end = pos + 27 + nseg + len;
            let mut page = out[pos..end].to_vec();
            let stored = u32::from_le_bytes(page[22..26].try_into().unwrap());
            page[22..26].fill(0);
            assert_eq!(ogg_crc(&page), stored);
            let seq = u32::from_le_bytes(page[18..22].try_into().unwrap());
            seen.push((seq, page[5]));
            pos = end;
        }
        seen
    }

    #[test]
    fn a_comment_spanning_pages_is_replaced_and_pages_renumbered() {
        let mut tags = b"OpusTags".to_vec();
        tags.extend_from_slice(&[b'x'; 600]);
        let file = [
            ogg_page(0, 2, &[b"OpusHead"]),
            ogg_page_raw(1, 0, &[255], &tags[..255]),
            ogg_page_raw(2, 1, &[255], &tags[255..510]),
            ogg_page(3, 1, &[&tags[510..]]),
            ogg_page(4, 0, &[b"AUDIOAUDIO"]),
        ]
        .concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert!(!has(&out, b"xxxxxxxx"));
        assert!(has(&out, b"AUDIOAUDIO"));
        // The pages that only carried the old comment are gone.
        assert_eq!(ogg_check_pages(&out), vec![(0, 2), (1, 0), (2, 0)]);
    }

    #[test]
    fn multiplexed_video_and_audio_comments_are_both_replaced() {
        fn page(serial: u8, seq: u32, flags: u8, packet: &[u8]) -> Vec<u8> {
            let mut v = ogg_page(seq, flags, &[packet]);
            v[14..18].fill(serial);
            v[22..26].fill(0);
            let crc = ogg_crc(&v);
            v[22..26].copy_from_slice(&crc.to_le_bytes());
            v
        }
        let comment = |magic: &[u8], secret: &[u8]| {
            let mut c = magic.to_vec();
            c.extend_from_slice(&(secret.len() as u32).to_le_bytes());
            c.extend_from_slice(secret);
            c.extend_from_slice(&0u32.to_le_bytes());
            c.push(1);
            c
        };
        let file = [
            page(1, 0, 2, b"\x80theora-ident"),
            page(2, 0, 2, b"\x01vorbis-ident"),
            page(1, 1, 0, &comment(b"\x81theora", b"VIDEOSECRET")),
            page(2, 1, 0, &comment(b"\x03vorbis", b"AUDIOSECRET")),
            page(1, 2, 0, b"FRAMES"),
        ]
        .concat();
        let out = strip_av_for_upload(&file).unwrap();
        assert!(!has(&out, b"SECRET"));
        assert!(has(&out, b"FRAMES"));
        ogg_check_pages(&out);
    }
}
