//! Resolved pinned-message previews. Without it every room-info rebuild asks
//! the server for each pin again: the SDK neither caches a fetched event nor
//! skips `/relations` for a cached one.

use std::collections::HashMap;
use std::sync::LazyLock;
use std::time::{Duration, Instant};

/// How long a resolved preview is trusted. Edits and redactions seen by sync
/// drop it sooner.
const FRESH_FOR: Duration = Duration::from_secs(15 * 60);
/// How long before a pin that couldn't be resolved is asked for again.
const RETRY_AFTER: Duration = Duration::from_secs(60);
const MAX_ENTRIES: usize = 2_000;

/// The most pins of one room that are resolved (the newest ones).
pub(crate) const MAX_PINS: usize = 100;

#[derive(Clone, Debug, Default, PartialEq)]
pub(crate) struct Preview {
    pub sender_name: String,
    pub body: String,
    pub timestamp: u64,
}

#[derive(Default)]
struct Cache {
    /// Keyed by (event id, account).
    entries: HashMap<(String, String), (Preview, Instant)>,
}

impl Cache {
    fn get(&self, account: &str, event_id: &str, now: Instant) -> Option<Preview> {
        let (preview, expires) = self
            .entries
            .get(&(event_id.to_owned(), account.to_owned()))?;
        (now < *expires).then(|| preview.clone())
    }

    fn put(&mut self, account: &str, event_id: &str, preview: Preview, now: Instant) {
        // No timestamp means it didn't resolve.
        let life = if preview.timestamp == 0 {
            RETRY_AFTER
        } else {
            FRESH_FOR
        };
        if self.entries.len() >= MAX_ENTRIES {
            self.entries.retain(|_, (_, expires)| now < *expires);
            if self.entries.len() >= MAX_ENTRIES {
                self.entries.clear();
            }
        }
        self.entries.insert(
            (event_id.to_owned(), account.to_owned()),
            (preview, now + life),
        );
    }

    fn invalidate(&mut self, event_id: &str) {
        self.entries.retain(|(id, _), _| id != event_id);
    }
}

static CACHE: LazyLock<parking_lot::Mutex<Cache>> = LazyLock::new(Default::default);

pub(crate) fn get(account: &str, event_id: &str) -> Option<Preview> {
    CACHE.lock().get(account, event_id, Instant::now())
}

pub(crate) fn put(account: &str, event_id: &str, preview: Preview) {
    CACHE.lock().put(account, event_id, preview, Instant::now());
}

/// `event_id` was edited or redacted: resolve it again.
pub(crate) fn invalidate(event_id: &str) {
    CACHE.lock().invalidate(event_id);
}

#[cfg(test)]
mod tests {
    use super::*;

    fn preview(ts: u64) -> Preview {
        Preview {
            sender_name: "A".into(),
            body: "hi".into(),
            timestamp: ts,
        }
    }

    #[test]
    fn a_preview_is_kept_per_account_until_it_expires_or_changes() {
        let mut c = Cache::default();
        let now = Instant::now();
        c.put("@a", "$1", preview(5), now);
        assert_eq!(c.get("@a", "$1", now), Some(preview(5)));
        assert_eq!(c.get("@b", "$1", now), None);
        assert_eq!(c.get("@a", "$1", now + FRESH_FOR), None);
        c.invalidate("$1");
        assert_eq!(c.get("@a", "$1", now), None);
    }

    #[test]
    fn an_unresolved_pin_is_retried_soon() {
        let mut c = Cache::default();
        let now = Instant::now();
        c.put("@a", "$1", preview(0), now);
        assert!(c.get("@a", "$1", now).is_some());
        assert_eq!(c.get("@a", "$1", now + RETRY_AFTER), None);
    }
}
