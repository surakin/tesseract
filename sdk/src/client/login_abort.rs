//! Cancelling a sign-in that is still starting. `oauth_begin`, `sso_begin` and
//! `login_password` hold the client exclusively while they talk to the server,
//! so the cancel signal lives in its own handle that needs no access to it.

use tokio::sync::watch;

pub struct LoginAbort(pub(super) watch::Sender<bool>);

impl LoginAbort {
    /// Give up the running sign-in request, and any started before `reset`.
    pub fn abort(&self) {
        self.0.send_replace(true);
    }

    /// Allow a new sign-in attempt.
    pub fn reset(&self) {
        self.0.send_replace(false);
    }
}

/// `fut`'s output, or `None` if the sign-in was aborted first.
pub(super) async fn unless_aborted<F: std::future::Future>(
    abort: &watch::Sender<bool>,
    fut: F,
) -> Option<F::Output> {
    let mut rx = abort.subscribe();
    tokio::select! {
        biased;
        _ = rx.wait_for(|aborted| *aborted) => None,
        v = fut => Some(v),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    #[tokio::test]
    async fn an_abort_ends_a_request_in_flight() {
        let abort = LoginAbort(watch::Sender::new(false));
        let waiting = unless_aborted(&abort.0, std::future::pending::<()>());
        let cancel = async {
            tokio::time::sleep(Duration::from_millis(5)).await;
            abort.abort();
        };
        let (out, ()) = tokio::join!(waiting, cancel);
        assert!(out.is_none());
    }

    #[tokio::test]
    async fn an_abort_lasts_until_reset() {
        let abort = LoginAbort(watch::Sender::new(false));
        abort.abort();
        assert!(unless_aborted(&abort.0, async { 1 }).await.is_none());
        abort.reset();
        assert_eq!(unless_aborted(&abort.0, async { 1 }).await, Some(1));
    }
}
