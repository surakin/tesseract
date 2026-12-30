//! Local full-text message search index.
//!
//! matrix-sdk ships no search, and the Matrix server-side `/search` endpoint
//! cannot see into encrypted rooms. The only way to search E2EE history is to
//! index the already-decrypted message bodies locally. This module owns a
//! SQLite FTS5 index living in the per-account `search_index.db` (created in
//! `backfill::open_search_db`).
//!
//! The functions here are pure over a `&rusqlite::Connection` so they unit-test
//! against an in-memory DB without the live client (mirrors the `#[cfg(test)]`
//! split used throughout `client/`). Indexing is gated by an opt-in setting at
//! the `ClientFfi` layer; this module just reads and writes the tables.

use parking_lot::Mutex;
use rusqlite::Connection;
use std::sync::atomic::{AtomicBool, Ordering};
#[cfg(not(test))]
use std::sync::Arc;

/// One search hit returned to the FFI/UI layer. Mirrors the `SearchHit` shared
/// struct declared in the cxx bridge; the room display name is resolved by the
/// caller (this module only knows the room id).
#[derive(Debug, Clone, Default, PartialEq)]
pub struct SearchHit {
    pub event_id: String,
    pub room_id: String,
    pub sender: String,
    pub sender_name: String,
    pub body: String,
    pub timestamp_ms: u64,
}

/// Create the index schema if absent. Safe to call on every DB open.
///
/// `message_index` is the source-of-truth row table; `message_fts` is an
/// external-content FTS5 table mirroring `body`, kept in sync by triggers so
/// edits (`UPDATE`) and redactions (`DELETE`) stay O(1) and we can still
/// `SELECT` full metadata back out by joining on rowid.
pub fn ensure_schema(conn: &Connection) -> rusqlite::Result<()> {
    conn.execute_batch(
        "CREATE TABLE IF NOT EXISTS message_index (
             event_id    TEXT NOT NULL PRIMARY KEY,
             room_id     TEXT NOT NULL,
             sender      TEXT NOT NULL DEFAULT '',
             sender_name TEXT NOT NULL DEFAULT '',
             ts          INTEGER NOT NULL,
             body        TEXT NOT NULL
         );
         CREATE INDEX IF NOT EXISTS idx_msg_room ON message_index(room_id);
         CREATE VIRTUAL TABLE IF NOT EXISTS message_fts USING fts5(
             body,
             content='message_index',
             content_rowid='rowid',
             tokenize='unicode61 remove_diacritics 2'
         );
         CREATE TRIGGER IF NOT EXISTS message_ai AFTER INSERT ON message_index BEGIN
             INSERT INTO message_fts(rowid, body) VALUES (new.rowid, new.body);
         END;
         CREATE TRIGGER IF NOT EXISTS message_ad AFTER DELETE ON message_index BEGIN
             INSERT INTO message_fts(message_fts, rowid, body)
                 VALUES('delete', old.rowid, old.body);
         END;
         CREATE TRIGGER IF NOT EXISTS message_au AFTER UPDATE ON message_index BEGIN
             INSERT INTO message_fts(message_fts, rowid, body)
                 VALUES('delete', old.rowid, old.body);
             INSERT INTO message_fts(rowid, body) VALUES (new.rowid, new.body);
         END;
         -- One-row table tracking whether the one-time history backfill has run
         -- to completion, so an interrupted crawl resumes on the next enable
         -- rather than being mistaken for 'done' the moment it writes a row.
         CREATE TABLE IF NOT EXISTS search_state (
             id            INTEGER PRIMARY KEY CHECK (id = 0),
             backfill_done INTEGER NOT NULL DEFAULT 0
         );
         INSERT OR IGNORE INTO search_state (id, backfill_done) VALUES (0, 0);",
    )?;
    ensure_thread_root_column(conn)
}

/// Migration for DBs created before thread-scoped search existed: adds the
/// `thread_root_id` column to `message_index` if it isn't already there.
/// `ALTER TABLE ADD COLUMN` errors on a column that already exists, so this
/// checks first via `PRAGMA table_info` rather than trying and ignoring the
/// error. Pre-migration rows get the column's default (empty string, i.e.
/// "not in a thread") until they're next re-indexed — they simply won't
/// surface in a thread-scoped search until then, no worse than not being
/// indexed at all.
fn ensure_thread_root_column(conn: &Connection) -> rusqlite::Result<()> {
    let mut stmt = conn.prepare("PRAGMA table_info(message_index)")?;
    let has_column = stmt
        .query_map([], |row| row.get::<_, String>(1))?
        .filter_map(Result::ok)
        .any(|name| name == "thread_root_id");
    drop(stmt);
    if !has_column {
        conn.execute(
            "ALTER TABLE message_index ADD COLUMN thread_root_id TEXT NOT NULL DEFAULT ''",
            [],
        )?;
    }
    Ok(())
}

/// True when the one-time history backfill has previously run to completion.
pub fn is_backfill_complete(conn: &Connection) -> bool {
    conn.query_row(
        "SELECT backfill_done FROM search_state WHERE id = 0",
        [],
        |r| r.get::<_, i64>(0),
    )
    .map(|n| n != 0)
    .unwrap_or(false)
}

/// Record that the history backfill finished a full pass.
pub fn mark_backfill_complete(conn: &Connection) -> rusqlite::Result<()> {
    conn.execute("UPDATE search_state SET backfill_done = 1 WHERE id = 0", [])?;
    Ok(())
}

/// Summary stats for the Settings panel: how much is indexed and whether the
/// one-time history crawl has finished.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct IndexStats {
    pub message_count: u64,
    pub room_count: u64,
    /// Timestamp (ms) of the oldest indexed message, or 0 when the index is
    /// empty. Drives the "covers messages since <month year>" line.
    pub oldest_ts_ms: u64,
    pub backfill_done: bool,
}

/// On-disk space consumed by the search index tables and the FTS5 shadow tables.
///
/// Uses the `dbstat` virtual table, which counts live SQLite pages. This is a
/// full B-tree walk (O(pages)), so it should only be called when the Settings
/// panel first opens — not on every 2-second refresh tick.
pub fn index_size_bytes(conn: &Connection) -> u64 {
    conn.query_row(
        "SELECT COALESCE(SUM(pgsize), 0) FROM dbstat \
         WHERE name IN ('message_index', 'search_state') OR name LIKE 'message_fts%'",
        [],
        |r| r.get::<_, i64>(0),
    )
    .map(|n| n.max(0) as u64)
    .unwrap_or(0)
}

/// Compute index stats in a single table scan.
pub fn stats(conn: &Connection) -> IndexStats {
    let (message_count, room_count, oldest_ts_ms) = conn
        .query_row(
            "SELECT COUNT(*), COUNT(DISTINCT room_id), COALESCE(MIN(ts), 0) \
             FROM message_index",
            [],
            |r| {
                Ok((
                    r.get::<_, i64>(0)?,
                    r.get::<_, i64>(1)?,
                    r.get::<_, i64>(2)?,
                ))
            },
        )
        .unwrap_or((0, 0, 0));
    IndexStats {
        message_count: message_count.max(0) as u64,
        room_count: room_count.max(0) as u64,
        oldest_ts_ms: oldest_ts_ms.max(0) as u64,
        backfill_done: is_backfill_complete(conn),
    }
}

/// Upsert one message into the index. Re-indexing the same `event_id` (an edit
/// arriving as `m.replace`) updates the stored body in place via the conflict
/// clause, which fires the `message_au` trigger to refresh the FTS row.
/// `thread_root_id` is empty for messages outside any thread.
pub fn index_record(
    conn: &Connection,
    event_id: &str,
    room_id: &str,
    sender: &str,
    sender_name: &str,
    ts_ms: u64,
    body: &str,
    thread_root_id: &str,
) -> rusqlite::Result<()> {
    conn.execute(
        "INSERT INTO message_index
             (event_id, room_id, sender, sender_name, ts, body, thread_root_id)
             VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7)
         ON CONFLICT(event_id) DO UPDATE SET
             room_id        = excluded.room_id,
             sender         = excluded.sender,
             sender_name    = excluded.sender_name,
             ts             = excluded.ts,
             body           = excluded.body,
             thread_root_id = excluded.thread_root_id",
        rusqlite::params![
            event_id,
            room_id,
            sender,
            sender_name,
            ts_ms as i64,
            body,
            thread_root_id
        ],
    )?;
    Ok(())
}

/// Remove one message from the index (redaction / removal diff). No-op if the
/// event was never indexed.
pub fn remove_record(conn: &Connection, event_id: &str) -> rusqlite::Result<()> {
    conn.execute(
        "DELETE FROM message_index WHERE event_id = ?1",
        rusqlite::params![event_id],
    )?;
    Ok(())
}

/// Drop everything from the index (privacy toggle turned off) and reset the
/// backfill-complete marker so re-enabling re-crawls history.
pub fn clear(conn: &Connection) -> rusqlite::Result<()> {
    // Turning the index off must leave no message text behind. A plain DELETE
    // keeps the old text in freed pages and in the WAL until something
    // overwrites them, and the FTS index keeps every deleted word as a
    // tombstone until it is merged away. So: zero freed pages on delete, empty
    // the FTS index (it is rebuilt from the, now empty, content table), rewrite
    // the file, then truncate the WAL.
    conn.execute_batch("PRAGMA secure_delete = ON;")?;
    // Deleting the rows fires the AD trigger per row, keeping the FTS table in
    // sync; the rebuild below then drops the tombstones that leaves behind.
    conn.execute_batch(
        "DELETE FROM message_index;
         UPDATE search_state SET backfill_done = 0 WHERE id = 0;
         INSERT INTO message_fts(message_fts) VALUES('rebuild');",
    )?;
    conn.execute_batch("VACUUM;")?;
    // A reader on another connection can make the truncating checkpoint report
    // busy, so it is retried until it goes through.
    for attempt in 0..20 {
        let busy: i64 = conn.query_row("PRAGMA wal_checkpoint(TRUNCATE)", [], |r| r.get(0))?;
        if busy == 0 {
            return Ok(());
        }
        if attempt < 19 {
            std::thread::sleep(std::time::Duration::from_millis(250));
        }
    }
    Err(rusqlite::Error::SqliteFailure(
        rusqlite::ffi::Error::new(rusqlite::ffi::SQLITE_BUSY),
        Some("the WAL could not be truncated".to_owned()),
    ))
}

/// [`clear`] on a connection of its own to the index at `path`, so the shared
/// connection (and the lock around it) is not held for the duration of a large
/// delete.
pub fn clear_file(path: &std::path::Path) -> rusqlite::Result<()> {
    let conn = Connection::open(path)?;
    conn.busy_timeout(std::time::Duration::from_secs(10))?;
    conn.execute_batch("PRAGMA journal_mode=WAL;")?;
    ensure_schema(&conn)?;
    clear(&conn)
}

/// Turn arbitrary user input into a safe FTS5 MATCH expression.
///
/// Raw user text fed to `MATCH` is a query language: bare punctuation,
/// unbalanced quotes, or operator words (`AND`, `OR`, `NEAR`, `*`) throw a SQL
/// error or do something surprising. Each whitespace-separated word becomes one
/// quoted phrase of its alphanumeric (any script) runs, split where the
/// `unicode61` tokenizer split the indexed text. A trailing `*` on the final
/// phrase lets partial words match as the user types.
/// Returns `None` when nothing searchable remains.
pub fn build_match_query(input: &str) -> Option<String> {
    let phrases: Vec<String> = input
        .split_whitespace()
        .filter_map(|word| {
            let parts: Vec<&str> = word
                .split(|c: char| !c.is_alphanumeric())
                .filter(|p| !p.is_empty())
                .collect();
            // No quote survives the split, so none needs escaping.
            (!parts.is_empty()).then(|| format!("\"{}\"", parts.join(" ")))
        })
        .collect();
    (!phrases.is_empty()).then(|| phrases.join(" ") + "*")
}

/// Scripts written without spaces: `unicode61` indexes a whole run as one word.
fn is_cjk(c: char) -> bool {
    matches!(c,
        '\u{3040}'..='\u{30FF}'      // kana
        | '\u{3400}'..='\u{4DBF}'    // CJK extension A
        | '\u{4E00}'..='\u{9FFF}'    // CJK ideographs
        | '\u{F900}'..='\u{FAFF}'
        | '\u{FF66}'..='\u{FF9F}'    // half-width kana
        | '\u{20000}'..='\u{3FFFF}')
}

/// `LIKE` patterns for a query containing such a script: every word as a
/// substring. `None` for other queries, which use the word index.
fn substring_patterns(input: &str) -> Option<Vec<String>> {
    input.chars().any(is_cjk).then(|| {
        input
            .split_whitespace()
            .map(|w| {
                let w = w
                    .replace('\\', "\\\\")
                    .replace('%', "\\%")
                    .replace('_', "\\_");
                format!("%{w}%")
            })
            .collect()
    })
}

/// Full-text search. `room_filter` of `Some(id)` scopes to one room (in-room
/// find bar); `None` searches the whole account (global overlay).
/// `thread_filter` of `Some(root_event_id)` additionally restricts to
/// messages in that one thread (find-in-thread); `None` doesn't filter by
/// thread. Results are ranked by FTS5 relevance, then most-recent-first,
/// capped at `limit`.
pub fn search(
    conn: &Connection,
    query: &str,
    room_filter: Option<&str>,
    thread_filter: Option<&str>,
    limit: u32,
) -> rusqlite::Result<Vec<SearchHit>> {
    let patterns = substring_patterns(query);
    let match_expr = match (&patterns, build_match_query(query)) {
        (Some(_), _) => String::new(),
        (None, Some(expr)) => expr,
        (None, None) => return Ok(Vec::new()),
    };

    let mut sql = String::from(
        "SELECT mi.event_id, mi.room_id, mi.sender, mi.sender_name, mi.ts, mi.body
             FROM message_fts f
             JOIN message_index mi ON mi.rowid = f.rowid
             WHERE f.body MATCH :query",
    );
    let names: Vec<String> = (0..patterns.as_ref().map_or(0, Vec::len))
        .map(|i| format!(":like{i}"))
        .collect();
    if patterns.is_some() {
        sql = String::from(
            "SELECT mi.event_id, mi.room_id, mi.sender, mi.sender_name, mi.ts, mi.body
                 FROM message_index mi WHERE 1",
        );
        for name in &names {
            sql.push_str(&format!(" AND mi.body LIKE {name} ESCAPE '\\'"));
        }
    }
    if room_filter.is_some() {
        sql.push_str(" AND mi.room_id = :room");
    }
    if thread_filter.is_some() {
        sql.push_str(" AND mi.thread_root_id = :thread");
    }
    sql.push_str(if patterns.is_some() {
        " ORDER BY mi.ts DESC LIMIT :limit"
    } else {
        " ORDER BY f.rank, mi.ts DESC LIMIT :limit"
    });

    let mut stmt = conn.prepare(&sql)?;
    let mut params: Vec<(&str, &dyn rusqlite::ToSql)> = Vec::new();
    match &patterns {
        Some(patterns) => {
            for (name, pattern) in names.iter().zip(patterns) {
                params.push((name.as_str(), pattern));
            }
        }
        None => params.push((":query", &match_expr)),
    }
    if let Some(room) = room_filter.as_ref() {
        params.push((":room", room));
    }
    if let Some(thread) = thread_filter.as_ref() {
        params.push((":thread", thread));
    }
    params.push((":limit", &limit));

    let rows = stmt
        .query_map(params.as_slice(), |row| {
            Ok(SearchHit {
                event_id: row.get(0)?,
                room_id: row.get(1)?,
                sender: row.get(2)?,
                sender_name: row.get(3)?,
                timestamp_ms: row.get::<_, i64>(4)? as u64,
                body: row.get(5)?,
            })
        })?
        .collect::<rusqlite::Result<Vec<_>>>()?;
    Ok(rows)
}

/// True when an event of this `msg_type` carries searchable text. Redacted /
/// undecryptable events and virtual timeline items (day dividers, read markers,
/// timeline-start) carry nothing to index. Everything else — `m.text`,
/// `m.notice`, `m.emote`, and media events whose `body` holds a caption — is
/// indexable when its body is non-empty (checked separately).
#[cfg(not(test))]
fn is_indexable(msg_type: &str) -> bool {
    !(msg_type.starts_with("virtual.")
        || msg_type == "m.redacted"
        || msg_type == "m.utd"
        || msg_type == "m.room.member")
}

/// Run `write` on the index only while indexing is on. The gate is read under
/// the connection lock: turning indexing off takes that lock before clearing, so
/// no write can land after the clear.
fn index_if_enabled(
    db: &Mutex<Option<Connection>>,
    enabled: &AtomicBool,
    write: impl FnOnce(&Connection),
) {
    let guard = db.lock();
    if !enabled.load(Ordering::Relaxed) {
        return;
    }
    if let Some(conn) = guard.as_ref() {
        write(conn);
    }
}

/// Handle to the per-account index plus the opt-in gate, cloned into the
/// timeline streaming/pagination/backfill tasks so they can index events
/// without holding `&ClientFfi`. Cheap to clone (two `Arc`s).
#[cfg(not(test))]
#[derive(Clone)]
pub(crate) struct SearchIndexCtx {
    pub(crate) db: Arc<Mutex<Option<Connection>>>,
    pub(crate) enabled: Arc<AtomicBool>,
}

#[cfg(not(test))]
impl SearchIndexCtx {
    /// Index one converted timeline event. No-op when indexing is disabled or
    /// the DB isn't open. For an event that is *not* indexable (a redaction
    /// arriving as a `Set` to an `m.redacted` placeholder, or an edit blanking
    /// the body) this instead *removes* any previously-indexed row, so stale
    /// plaintext never lingers after a message is redacted.
    pub(crate) fn index_event(&self, ev: &crate::ffi::TimelineEvent) {
        if !self.enabled.load(Ordering::Relaxed) {
            return;
        }
        let guard = self.db.lock();
        if !self.enabled.load(Ordering::Relaxed) {
            return;
        }
        let Some(conn) = guard.as_ref() else { return };
        // A local echo has no event id yet. Indexing it would write one
        // `event_id = ''` row that the next echo overwrites and nothing ever
        // removes; the real event, once it arrives, is indexed under its id.
        if ev.event_id.is_empty() {
            return;
        }
        if is_indexable(&ev.msg_type) && !ev.body.trim().is_empty() {
            let _ = index_record(
                conn,
                &ev.event_id,
                &ev.room_id,
                &ev.sender,
                &ev.sender_name,
                ev.timestamp,
                &ev.body,
                &ev.thread_root_id,
            );
        } else {
            let _ = remove_record(conn, &ev.event_id);
        }
    }

    /// Remove a previously-indexed event by id. Used when a timeline slot that
    /// held an indexed message converts to something non-renderable for the
    /// channel (a `Set` whose new value yields `None`), so stale plaintext does
    /// not linger. No-op when indexing is disabled or the id was never indexed.
    pub(crate) fn remove_event(&self, event_id: &str) {
        if event_id.is_empty() || !self.enabled.load(Ordering::Relaxed) {
            return;
        }
        let guard = self.db.lock();
        if let Some(conn) = guard.as_ref() {
            let _ = remove_record(conn, event_id);
        }
    }
}

// ── Live FFI entry points ─────────────────────────────────────────────────

#[cfg(not(test))]
use super::{ClientFfi, SendHandler};

/// Deliver an async search outcome to C++ via the event handler. Tolerates a
/// detached handler (shutdown) by dropping.
#[cfg(not(test))]
fn deliver_search(
    handler: &Option<Arc<Mutex<SendHandler>>>,
    request_id: u64,
    result: Result<Vec<crate::ffi::SearchHit>, String>,
) {
    let Some(h) = handler else { return };
    let g = h.lock();
    match result {
        Ok(hits) => g.on_search_results(request_id, &hits),
        Err(e) => g.on_search_failed(request_id, &e),
    }
}

/// Walk one room's locally-available timeline (paginating back up to `target`
/// events) and index every text-bearing event. Used by the lazy backfill that
/// runs when indexing is first enabled, so existing history becomes searchable
/// without a foreground subscribe. Bails early if the gate is flipped off.
#[cfg(not(test))]
async fn index_room_history(
    room: &matrix_sdk::Room,
    db: &Arc<Mutex<Option<Connection>>>,
    enabled: &AtomicBool,
    me: Option<&matrix_sdk::ruma::UserId>,
    target: usize,
) {
    use super::timeline_convert::timeline_item_to_ffi;
    use matrix_sdk_ui::timeline::{RoomExt, TimelineItemKind};

    let Ok(timeline) = room.timeline().await else {
        return;
    };
    let (initial, _stream) = timeline.subscribe().await;
    let mut have = initial
        .iter()
        .filter(|i| matches!(i.kind(), TimelineItemKind::Event(_)))
        .count();
    while have < target {
        if !enabled.load(Ordering::Relaxed) {
            return;
        }
        match timeline.paginate_backwards(100).await {
            Ok(true) => break, // reached the start
            Ok(false) => {}
            Err(_) => break,
        }
        let new_have = timeline
            .items()
            .await
            .iter()
            .filter(|i| matches!(i.kind(), TimelineItemKind::Event(_)))
            .count();
        if new_have == have {
            break; // no forward progress; avoid spinning
        }
        have = new_have;
    }

    let room_id = room.room_id().as_str().to_owned();
    let items = timeline.items().await;
    for item in items.iter() {
        if !enabled.load(Ordering::Relaxed) {
            return;
        }
        if let Some(ev) = timeline_item_to_ffi(item, &room_id, room, me).await {
            if is_indexable(&ev.msg_type) && !ev.body.trim().is_empty() {
                index_if_enabled(&db, &enabled, |conn| {
                    let _ = index_record(
                        conn,
                        &ev.event_id,
                        &ev.room_id,
                        &ev.sender,
                        &ev.sender_name,
                        ev.timestamp,
                        &ev.body,
                        &ev.thread_root_id,
                    );
                });
            }
        }
    }
}

#[cfg(not(test))]
impl ClientFfi {
    /// Build the indexing context handed to the timeline streaming/pagination
    /// tasks. Always `Some` once constructed — the per-write `enabled` check
    /// inside `SearchIndexCtx` is what actually gates indexing — so callers can
    /// pass it unconditionally.
    pub(super) fn search_index_ctx(&self) -> Option<SearchIndexCtx> {
        Some(SearchIndexCtx {
            db: Arc::clone(&self.search_db),
            enabled: Arc::clone(&self.search_indexing_enabled),
        })
    }

    /// Flip the opt-in indexing gate. Enabling kicks off a one-shot lazy
    /// backfill that indexes existing history; disabling clears the on-disk
    /// index so no decrypted plaintext remains at rest. No-op if unchanged.
    pub fn set_search_indexing_enabled(&self, enabled: bool) {
        let was = self
            .search_indexing_enabled
            .swap(enabled, Ordering::Relaxed);
        if was == enabled {
            return;
        }
        // Ends a backfill from before this toggle.
        self.search_generation.fetch_add(1, Ordering::SeqCst);
        if enabled {
            // The backfill checks the completion marker off-thread and skips a
            // crawl that has already finished.
            self.spawn_index_backfill();
        } else {
            // Clear the on-disk index off the UI thread: a large DELETE + the
            // per-row FTS 'delete' trigger cascade (and lock contention with
            // the indexing/search tasks) must not block the settings window.
            // The delete runs on a connection of its own, so indexing and
            // searches on the shared one are not held up behind it.
            let path = self.data_dir.join("search_index.db");
            let shared = Arc::clone(&self.search_db);
            let clear = self.rt.spawn_blocking(move || {
                // Let a write that passed the gate just before it closed finish.
                drop(shared.lock());
                let _job = super::activity::begin(
                    "search-index-clear",
                    "Search",
                    super::activity::JobKind::OneShot,
                );
                if path.exists() {
                    if let Err(e) = clear_file(&path) {
                        tracing::warn!("clearing the search index failed: {e}");
                    }
                }
            });
            *self.search_clear_task.lock() = Some(clear);
        }
    }

    /// On-disk size of the search index tables — a `dbstat` B-tree walk. Must
    /// only be called once when the Settings panel opens (not on the 2s poll).
    pub fn search_index_size_bytes(&self) -> u64 {
        let guard = self.search_db.lock();
        match guard.as_ref() {
            Some(conn) => index_size_bytes(conn),
            None => 0,
        }
    }

    /// Synchronous index-stats read for the Settings panel. A single aggregate
    /// scan, called only while that panel is open (one-shot + a slow poll), so
    /// it is not on any hot path. Returns zeros when the DB isn't open.
    pub fn search_index_stats(&self) -> crate::ffi::SearchIndexStats {
        let guard = self.search_db.lock();
        match guard.as_ref() {
            Some(conn) => {
                let s = stats(conn);
                crate::ffi::SearchIndexStats {
                    message_count: s.message_count,
                    room_count: s.room_count,
                    oldest_ts_ms: s.oldest_ts_ms,
                    backfill_done: s.backfill_done,
                    index_bytes: 0, // populated C++-side from search_index_size_bytes
                }
            }
            None => crate::ffi::SearchIndexStats {
                message_count: 0,
                room_count: 0,
                oldest_ts_ms: 0,
                backfill_done: false,
                index_bytes: 0,
            },
        }
    }

    /// Spawn a bounded-concurrency pass that indexes the recent history of every
    /// joined room. Shares `warm_semaphore` with the other warm-up tasks so the
    /// combined pagination load stays bounded. Rooms with a live foreground
    /// timeline aren't paginated (that would push history into the stream the
    /// user is viewing), only their current messages indexed. Runs only once per index — the
    /// completion marker, set after a full pass, makes re-enables a no-op while
    /// still resuming an interrupted crawl. Waits (bounded) for the room list
    /// to populate before crawling, so a call right after `clear_caches` +
    /// `start_sync` (state store wiped, `joined_rooms()` briefly empty) still
    /// indexes history instead of marking an empty pass complete.
    fn spawn_index_backfill(&self) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let db = Arc::clone(&self.search_db);
        let enabled = Arc::clone(&self.search_indexing_enabled);
        let semaphore = Arc::clone(&self.warm_semaphore);
        let low_power = Arc::clone(&self.low_power_mode);
        let me = client.user_id().map(|u| u.to_owned());
        // Fast in-memory snapshot of the foreground rooms to skip.
        let skip: std::collections::HashSet<matrix_sdk::ruma::OwnedRoomId> =
            self.timelines.read().keys().cloned().collect();

        // A clear still running must finish first, or this would read the old
        // completion marker and then have its rows wiped.
        let pending_clear = self.search_clear_task.lock().take();
        let generations = Arc::clone(&self.search_generation);
        let generation = generations.load(Ordering::SeqCst);
        self.rt.spawn(async move {
            if let Some(clear) = pending_clear {
                let _ = clear.await;
            }
            let _job = super::activity::begin(
                "search-index-backfill",
                "Search",
                super::activity::JobKind::Loop,
            );
            // Completion check off the UI thread — skip a crawl that already
            // finished in a prior session.
            {
                let guard = db.lock();
                if let Some(conn) = guard.as_ref() {
                    if is_backfill_complete(conn) {
                        return;
                    }
                }
            }

            // After a cache clear the state store is wiped, so `joined_rooms()`
            // is empty until the first sync response repopulates it. Wait a
            // bounded while rather than "completing" a zero-room crawl and
            // marking the backfill done. On an ordinary enable the room list is
            // already warm from the SDK cache and this check passes on the
            // first iteration with no delay.
            let mut rooms = client.joined_rooms();
            if rooms.is_empty() {
                for _ in 0..60 {
                    tokio::time::sleep(std::time::Duration::from_millis(500)).await;
                    if !enabled.load(Ordering::Relaxed) {
                        return;
                    }
                    rooms = client.joined_rooms();
                    if !rooms.is_empty() {
                        break;
                    }
                }
            }
            if rooms.is_empty() {
                // Still nothing after the grace period — leave `backfill_done`
                // unset so the next enable / app launch retries once rooms exist.
                return;
            }

            // Low power mode: pause the crawl between rooms rather than skip
            // them. `mark_backfill_complete` only fires after a full pass, so a
            // skipped room would never be revisited — a pause keeps the crawl
            // resumable without losing coverage.
            async fn wait_out_low_power(low_power: &AtomicBool, enabled: &AtomicBool) -> bool {
                while low_power.load(Ordering::Relaxed) {
                    if !enabled.load(Ordering::Relaxed) {
                        return false;
                    }
                    tokio::time::sleep(std::time::Duration::from_secs(30)).await;
                }
                enabled.load(Ordering::Relaxed)
            }

            let mut joinset = tokio::task::JoinSet::new();
            for room in rooms {
                if !wait_out_low_power(&low_power, &enabled).await {
                    break;
                }
                // A room on screen isn't paginated, only what it already
                // holds is indexed: the live path sees just what arrives.
                let target = if skip.contains(room.room_id()) {
                    0
                } else {
                    500
                };
                let db = Arc::clone(&db);
                let enabled = Arc::clone(&enabled);
                let low_power = Arc::clone(&low_power);
                let sem = semaphore.clone();
                let me = me.clone();
                joinset.spawn(async move {
                    let _permit = match sem.acquire_owned().await {
                        Ok(p) => p,
                        Err(_) => return,
                    };
                    if !wait_out_low_power(&low_power, &enabled).await {
                        return;
                    }
                    index_room_history(&room, &db, &enabled, me.as_deref(), target).await;
                });
            }
            while joinset.join_next().await.is_some() {}

            // Mark complete only if we finished a full pass without being
            // disabled mid-crawl, so an interrupted crawl is retried next time.
            if enabled.load(Ordering::Relaxed) && generations.load(Ordering::SeqCst) == generation {
                let guard = db.lock();
                if let Some(conn) = guard.as_ref() {
                    let _ = mark_backfill_complete(conn);
                }
            }
        });
    }

    /// Non-blocking full-text search. Spawns the FTS query on the runtime,
    /// resolves room display names, and fires `on_search_results(request_id, …)`
    /// (or `on_search_failed`) on completion. The C++ controller debounces and
    /// drops stale `request_id`s. `thread_root_id` non-empty additionally
    /// restricts results to that one thread (find-in-thread); empty searches
    /// the whole room (or account, if `room_id` is also empty) as before.
    pub fn search_messages_async(
        &self,
        request_id: u64,
        query: &str,
        room_id: &str,
        thread_root_id: &str,
        limit: u32,
    ) {
        let handler = self.handler.clone();
        let db = Arc::clone(&self.search_db);
        let query = query.to_owned();
        let room_filter = if room_id.is_empty() {
            None
        } else {
            Some(room_id.to_owned())
        };
        let thread_filter = if thread_root_id.is_empty() {
            None
        } else {
            Some(thread_root_id.to_owned())
        };
        let limit = limit.clamp(1, 500);

        self.rt.spawn(async move {
            // Pure synchronous FTS read — no room-name resolution here. The C++
            // shell fills SearchHit::room_name from its already-cached room list
            // (RoomInfo.name) so we avoid a per-result member-store walk on every
            // keystroke. room_name is left empty on the bridge.
            let result: Result<Vec<crate::ffi::SearchHit>, String> = {
                let guard = db.lock();
                match guard.as_ref() {
                    Some(conn) => search(
                        conn,
                        &query,
                        room_filter.as_deref(),
                        thread_filter.as_deref(),
                        limit,
                    )
                    .map(|hits| {
                        hits.into_iter()
                            .map(|h| crate::ffi::SearchHit {
                                event_id: h.event_id,
                                room_id: h.room_id,
                                room_name: String::new(),
                                sender: h.sender,
                                sender_name: h.sender_name,
                                body: h.body,
                                timestamp_ms: h.timestamp_ms,
                            })
                            .collect()
                    })
                    .map_err(|e| e.to_string()),
                    None => Err("search index not open".to_string()),
                }
            };
            deliver_search(&handler, request_id, result);
        });
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn db() -> Connection {
        let conn = Connection::open_in_memory().unwrap();
        ensure_schema(&conn).unwrap();
        conn
    }

    #[test]
    fn nothing_is_written_once_indexing_is_off() {
        let db = Mutex::new(Some(db()));
        let on = AtomicBool::new(false);
        index_if_enabled(&db, &on, |conn| {
            idx(conn, "$e1", "!r:x", "@a:x", "A", 1, "zanzibar").unwrap();
        });
        let guard = db.lock();
        let hits = search(guard.as_ref().unwrap(), "zanzibar", None, None, 10).unwrap();
        assert!(hits.is_empty());
    }

    #[test]
    fn fts5_is_available() {
        // The smoke test the plan calls for: if the linked SQLite lacks FTS5,
        // `ensure_schema` fails here and the whole feature is a non-starter.
        let conn = Connection::open_in_memory().unwrap();
        ensure_schema(&conn).expect("FTS5 must be compiled into the linked SQLite");
    }

    // Thin wrapper over index_record for tests that don't care about thread
    // scoping — indexes as a non-thread message.
    fn idx(
        conn: &Connection,
        event_id: &str,
        room_id: &str,
        sender: &str,
        sender_name: &str,
        ts_ms: u64,
        body: &str,
    ) -> rusqlite::Result<()> {
        index_record(
            conn,
            event_id,
            room_id,
            sender,
            sender_name,
            ts_ms,
            body,
            "",
        )
    }

    // Thin wrapper over search for tests that don't care about thread
    // scoping.
    fn search_room(
        conn: &Connection,
        query: &str,
        room_filter: Option<&str>,
        limit: u32,
    ) -> rusqlite::Result<Vec<SearchHit>> {
        search(conn, query, room_filter, None, limit)
    }

    #[test]
    fn indexes_and_finds_a_message() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "Alice", 1000, "hello world").unwrap();
        let hits = search_room(&conn, "hello", None, 10).unwrap();
        assert_eq!(hits.len(), 1);
        assert_eq!(hits[0].event_id, "$e1");
        assert_eq!(hits[0].body, "hello world");
    }

    #[test]
    fn match_is_case_and_diacritic_insensitive() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "Café Crème").unwrap();
        assert_eq!(search_room(&conn, "cafe", None, 10).unwrap().len(), 1);
        assert_eq!(search_room(&conn, "CREME", None, 10).unwrap().len(), 1);
    }

    #[test]
    fn words_with_punctuation_are_found() {
        let conn = db();
        let body = "don't e-mail @alice:example.org about foo_bar";
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, body).unwrap();
        for q in [
            "don't",
            "e-mail",
            "example.org",
            "example.o",
            "@alice:example.org",
            "foo_bar",
        ] {
            assert_eq!(search_room(&conn, q, None, 10).unwrap().len(), 1, "{q}");
        }
        assert_eq!(search_room(&conn, "mail-e", None, 10).unwrap().len(), 0);
    }

    #[test]
    fn prefix_matches_final_token() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "deployment pipeline").unwrap();
        // Typing "deploy" should already surface "deployment".
        assert_eq!(search_room(&conn, "deploy", None, 10).unwrap().len(), 1);
    }

    #[test]
    fn room_filter_scopes_results() {
        let conn = db();
        idx(&conn, "$e1", "!a:x", "@u:x", "U", 1, "shared token").unwrap();
        idx(&conn, "$e2", "!b:x", "@u:x", "U", 2, "shared token").unwrap();
        assert_eq!(search_room(&conn, "shared", None, 10).unwrap().len(), 2);
        let scoped = search_room(&conn, "shared", Some("!a:x"), 10).unwrap();
        assert_eq!(scoped.len(), 1);
        assert_eq!(scoped[0].room_id, "!a:x");
    }

    #[test]
    fn thread_filter_scopes_results() {
        let conn = db();
        index_record(
            &conn,
            "$e1",
            "!r:x",
            "@u:x",
            "U",
            1,
            "shared token",
            "$root1",
        )
        .unwrap();
        index_record(
            &conn,
            "$e2",
            "!r:x",
            "@u:x",
            "U",
            2,
            "shared token",
            "$root2",
        )
        .unwrap();
        index_record(&conn, "$e3", "!r:x", "@u:x", "U", 3, "shared token", "").unwrap();
        // No thread filter: all three match.
        assert_eq!(search(&conn, "shared", None, None, 10).unwrap().len(), 3);
        // Scoped to $root1: only the message indexed under that thread.
        let scoped = search(&conn, "shared", None, Some("$root1"), 10).unwrap();
        assert_eq!(scoped.len(), 1);
        assert_eq!(scoped[0].event_id, "$e1");
        // Room filter and thread filter combine.
        let combined = search(&conn, "shared", Some("!r:x"), Some("$root2"), 10).unwrap();
        assert_eq!(combined.len(), 1);
        assert_eq!(combined[0].event_id, "$e2");
    }

    #[test]
    fn edit_reindexes_in_place() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "original text").unwrap();
        // Same event id, new body (an m.replace edit).
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "edited content").unwrap();
        assert!(search_room(&conn, "original", None, 10).unwrap().is_empty());
        assert_eq!(search_room(&conn, "edited", None, 10).unwrap().len(), 1);
    }

    #[test]
    fn redaction_removes_from_index() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "secret message").unwrap();
        remove_record(&conn, "$e1").unwrap();
        assert!(search_room(&conn, "secret", None, 10).unwrap().is_empty());
    }

    #[test]
    fn clear_empties_the_index() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "alpha").unwrap();
        idx(&conn, "$e2", "!r:x", "@a:x", "A", 2, "beta").unwrap();
        clear(&conn).unwrap();
        assert!(search_room(&conn, "alpha", None, 10).unwrap().is_empty());
        assert!(search_room(&conn, "beta", None, 10).unwrap().is_empty());
    }

    #[test]
    fn clear_file_leaves_no_message_text_on_disk() {
        let dir = std::env::temp_dir().join(format!("tess-clear-file-{}", std::process::id()));
        std::fs::create_dir_all(&dir).unwrap();
        let path = dir.join("search_index.db");
        {
            let conn = Connection::open(&path).unwrap();
            conn.execute_batch("PRAGMA journal_mode=WAL;").unwrap();
            ensure_schema(&conn).unwrap();
            idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "zanzibarqwerty").unwrap();
            // The reader keeps the shared connection open while the file is cleared.
            clear_file(&path).unwrap();
            assert!(search_room(&conn, "zanzibarqwerty", None, 10)
                .unwrap()
                .is_empty());
            assert!(!is_backfill_complete(&conn));
        }
        for name in ["search_index.db", "search_index.db-wal"] {
            if let Ok(bytes) = std::fs::read(dir.join(name)) {
                assert!(
                    !bytes.windows(14).any(|w| w == b"zanzibarqwerty"),
                    "{name} still holds the message text"
                );
            }
        }
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn clear_zeroes_freed_pages() {
        // The index must not keep deleted message text: secure_delete is on for
        // the connection that clears it.
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "zanzibar").unwrap();
        clear(&conn).unwrap();
        let secure: i64 = conn
            .query_row("PRAGMA secure_delete", [], |r| r.get(0))
            .unwrap();
        assert_eq!(secure, 1);
    }

    #[test]
    fn clear_leaves_no_message_text_in_the_database_file() {
        let path =
            std::env::temp_dir().join(format!("tesseract-search-clear-{}.db", std::process::id()));
        let _ = std::fs::remove_file(&path);
        {
            let conn = Connection::open(&path).unwrap();
            ensure_schema(&conn).unwrap();
            idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "zanzibarquux").unwrap();
            clear(&conn).unwrap();
        }
        let bytes = std::fs::read(&path).unwrap();
        let _ = std::fs::remove_file(&path);
        let needle = b"zanzibarquux";
        assert!(!bytes.windows(needle.len()).any(|w| w == needle));
    }

    #[test]
    fn punctuation_query_does_not_error() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "ship it now").unwrap();
        // A query of pure punctuation reduces to no tokens → empty result, no SQL error.
        assert!(search_room(&conn, "!@#$%", None, 10).unwrap().is_empty());
        // Mixed punctuation + word still matches the word.
        assert_eq!(search_room(&conn, "ship!!!", None, 10).unwrap().len(), 1);
    }

    #[test]
    fn ranks_then_orders_recent_first() {
        let conn = db();
        // Two equally-ranked single-term matches; the newer one should sort first.
        idx(&conn, "$old", "!r:x", "@a:x", "A", 100, "release notes").unwrap();
        idx(&conn, "$new", "!r:x", "@a:x", "A", 200, "release notes").unwrap();
        let hits = search_room(&conn, "release", None, 10).unwrap();
        assert_eq!(hits.len(), 2);
        assert_eq!(hits[0].event_id, "$new");
    }

    #[test]
    fn empty_query_returns_nothing() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "content").unwrap();
        assert!(search_room(&conn, "   ", None, 10).unwrap().is_empty());
    }

    #[test]
    fn backfill_marker_defaults_false_and_can_be_set() {
        let conn = db();
        assert!(!is_backfill_complete(&conn));
        mark_backfill_complete(&conn).unwrap();
        assert!(is_backfill_complete(&conn));
    }

    #[test]
    fn stats_counts_messages_rooms_and_oldest() {
        let conn = db();
        assert_eq!(stats(&conn), IndexStats::default());
        idx(&conn, "$e1", "!a:x", "@u:x", "U", 100, "alpha").unwrap();
        idx(&conn, "$e2", "!a:x", "@u:x", "U", 300, "beta").unwrap();
        idx(&conn, "$e3", "!b:x", "@u:x", "U", 200, "gamma").unwrap();
        let s = stats(&conn);
        assert_eq!(s.message_count, 3);
        assert_eq!(s.room_count, 2);
        assert_eq!(s.oldest_ts_ms, 100);
        assert!(!s.backfill_done);
        mark_backfill_complete(&conn).unwrap();
        assert!(stats(&conn).backfill_done);
    }

    #[test]
    fn clear_resets_backfill_marker() {
        let conn = db();
        idx(&conn, "$e1", "!r:x", "@a:x", "A", 1, "alpha").unwrap();
        mark_backfill_complete(&conn).unwrap();
        assert!(is_backfill_complete(&conn));
        clear(&conn).unwrap();
        // Index emptied AND the marker reset, so a re-enable re-crawls history.
        assert!(search_room(&conn, "alpha", None, 10).unwrap().is_empty());
        assert!(!is_backfill_complete(&conn));
    }

    #[test]
    fn ensure_schema_migrates_a_pre_thread_search_db() {
        // Simulate a DB created before thread_root_id existed: build the
        // original schema by hand (no thread_root_id column), insert a row
        // the old way, then confirm ensure_schema() upgrades it in place
        // without losing data and thread-scoped search works from then on.
        let conn = Connection::open_in_memory().unwrap();
        conn.execute_batch(
            "CREATE TABLE message_index (
                 event_id    TEXT NOT NULL PRIMARY KEY,
                 room_id     TEXT NOT NULL,
                 sender      TEXT NOT NULL DEFAULT '',
                 sender_name TEXT NOT NULL DEFAULT '',
                 ts          INTEGER NOT NULL,
                 body        TEXT NOT NULL
             );
             CREATE VIRTUAL TABLE message_fts USING fts5(
                 body, content='message_index', content_rowid='rowid',
                 tokenize='unicode61 remove_diacritics 2'
             );
             INSERT INTO message_index (event_id, room_id, sender, sender_name, ts, body)
                 VALUES ('$old', '!r:x', '@a:x', 'A', 1, 'premigration message');
             INSERT INTO message_fts(rowid, body)
                 SELECT rowid, body FROM message_index;",
        )
        .unwrap();

        ensure_schema(&conn).expect("migration must add thread_root_id without erroring");

        // Old data survives, with the new column defaulting to empty.
        let hits = search_room(&conn, "premigration", None, 10).unwrap();
        assert_eq!(hits.len(), 1);
        assert_eq!(hits[0].event_id, "$old");
        let scoped = search(&conn, "premigration", None, Some("$anyroot"), 10).unwrap();
        assert!(scoped.is_empty());

        // Newly indexed rows can now carry a thread scope.
        index_record(
            &conn,
            "$new",
            "!r:x",
            "@a:x",
            "A",
            2,
            "postmigration message",
            "$root",
        )
        .unwrap();
        let scoped = search(&conn, "postmigration", None, Some("$root"), 10).unwrap();
        assert_eq!(scoped.len(), 1);
        assert_eq!(scoped[0].event_id, "$new");

        // Calling ensure_schema again (every DB open) is a no-op, not an error.
        ensure_schema(&conn).expect("re-running ensure_schema must stay idempotent");
    }
}

#[cfg(test)]
mod cjk_tests {
    use super::substring_patterns;

    #[test]
    fn cjk_queries_match_inside_a_run() {
        assert_eq!(
            substring_patterns("京都 a_b").unwrap(),
            ["%京都%", "%a\\_b%"]
        );
        assert!(substring_patterns("kyoto").is_none());
    }
}
