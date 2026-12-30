//! Member names and avatars resolved for an open timeline, so that receipts and
//! reactions don't go back to the state store on every item update.

use std::collections::HashMap;
use std::future::Future;
use std::sync::Arc;

use matrix_sdk::ruma::{OwnedUserId, UserId};

/// `(display name, avatar mxc or empty)`.
pub(super) type Member = (Option<String>, String);

#[derive(Clone, Default)]
pub(super) struct MemberCache(Arc<parking_lot::Mutex<HashMap<OwnedUserId, Member>>>);

tokio::task_local! {
    static CURRENT: MemberCache;
}

impl MemberCache {
    /// Run `fut` with this cache in place for [`cached_member`].
    pub(super) async fn scope<F: Future>(self, fut: F) -> F::Output {
        CURRENT.scope(self, fut).await
    }

    pub(super) fn forget(&self, uid: &UserId) {
        self.0.lock().remove(uid);
    }

    pub(super) fn clear(&self) {
        self.0.lock().clear();
    }
}

/// Forget everything cached for the current task, if it has a cache.
pub(super) fn clear_current() {
    let _ = CURRENT.try_with(MemberCache::clear);
}

/// The member `uid`, from the current task's cache or else from `resolve`.
/// `None` (not known yet) is not remembered: the member may load later.
pub(super) async fn cached_member(
    uid: &UserId,
    resolve: impl Future<Output = Option<Member>>,
) -> Option<Member> {
    if let Ok(Some(hit)) = CURRENT.try_with(|c| c.0.lock().get(uid).cloned()) {
        return Some(hit);
    }
    let found = resolve.await?;
    let _ = CURRENT.try_with(|c| c.0.lock().insert(uid.to_owned(), found.clone()));
    Some(found)
}

#[cfg(test)]
mod tests {
    use super::*;
    use matrix_sdk::ruma::user_id;
    use std::sync::atomic::{AtomicUsize, Ordering};

    async fn look_up(calls: &AtomicUsize, known: bool) -> Option<Member> {
        cached_member(user_id!("@a:x.org"), async {
            calls.fetch_add(1, Ordering::Relaxed);
            known.then(|| (Some("A".to_owned()), String::new()))
        })
        .await
    }

    #[tokio::test]
    async fn a_member_is_resolved_once_until_forgotten() {
        let calls = AtomicUsize::new(0);
        let cache = MemberCache::default();
        cache
            .clone()
            .scope(async {
                look_up(&calls, true).await;
                assert_eq!(look_up(&calls, true).await.unwrap().0.unwrap(), "A");
                assert_eq!(calls.load(Ordering::Relaxed), 1);
                cache.forget(user_id!("@a:x.org"));
                look_up(&calls, true).await;
                assert_eq!(calls.load(Ordering::Relaxed), 2);
                clear_current();
                look_up(&calls, true).await;
                assert_eq!(calls.load(Ordering::Relaxed), 3);
            })
            .await;
    }

    #[tokio::test]
    async fn unknown_members_and_unscoped_lookups_are_not_cached() {
        let calls = AtomicUsize::new(0);
        MemberCache::default()
            .scope(async {
                assert!(look_up(&calls, false).await.is_none());
                assert!(look_up(&calls, false).await.is_none());
            })
            .await;
        look_up(&calls, true).await;
        look_up(&calls, true).await;
        assert_eq!(calls.load(Ordering::Relaxed), 4);
    }
}
