//! One background pass at a time, keeping only the newest work requested while
//! it runs.

use tokio::task::AbortHandle;

pub(crate) struct Coalescer<T> {
    state: parking_lot::Mutex<State<T>>,
}

struct State<T> {
    task: Option<AbortHandle>,
    /// True until the task has found nothing left to do. Checked under the same
    /// lock as `next`, so work cannot be queued for a task that is leaving.
    running: bool,
    next: Option<T>,
    /// Tells a replaced or stopped task that the queue is no longer its own.
    generation: u64,
}

impl<T> Default for Coalescer<T> {
    fn default() -> Self {
        Self {
            state: parking_lot::Mutex::new(State {
                task: None,
                running: false,
                next: None,
                generation: 0,
            }),
        }
    }
}

impl<T> Coalescer<T> {
    /// Queues `work` if a task is running. Otherwise `spawn` starts one, with
    /// the generation to pass to [`Self::take_next`]; `None` means there was
    /// nothing to do after all.
    pub(super) fn submit(&self, work: T, spawn: impl FnOnce(T, u64) -> Option<AbortHandle>) {
        let mut s = self.state.lock();
        if s.running && s.task.as_ref().is_some_and(|t| !t.is_finished()) {
            s.next = Some(work);
            return;
        }
        s.generation += 1;
        s.next = None;
        s.task = spawn(work, s.generation);
        s.running = s.task.is_some();
    }

    /// The running task's next work. `None` marks it finished.
    pub(super) fn take_next(&self, generation: u64) -> Option<T> {
        let mut s = self.state.lock();
        if s.generation != generation {
            return None;
        }
        let next = s.next.take();
        s.running = next.is_some();
        next
    }

    pub(super) fn stop(&self) {
        let mut s = self.state.lock();
        if let Some(task) = s.task.take() {
            task.abort();
        }
        s.running = false;
        s.next = None;
        s.generation += 1;
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pending(rt: &tokio::runtime::Runtime) -> AbortHandle {
        rt.spawn(std::future::pending::<()>()).abort_handle()
    }

    #[test]
    fn work_submitted_while_running_is_queued_newest_only() {
        let rt = tokio::runtime::Runtime::new().unwrap();
        let c = Coalescer::default();
        let mut generation = 0;
        c.submit(1, |_, g| {
            generation = g;
            Some(pending(&rt))
        });
        c.submit(2, |_, _| panic!("already running"));
        c.submit(3, |_, _| panic!("already running"));
        assert_eq!(c.take_next(generation), Some(3));
        assert_eq!(c.take_next(generation), None);
    }

    #[test]
    fn work_submitted_after_the_last_take_starts_a_new_task() {
        let rt = tokio::runtime::Runtime::new().unwrap();
        let c = Coalescer::default();
        let mut generation = 0;
        c.submit(1, |_, g| {
            generation = g;
            Some(pending(&rt))
        });
        assert_eq!(c.take_next(generation), None);
        // The task has not exited yet, but it will not look again.
        let mut spawned = false;
        c.submit(2, |_, _| {
            spawned = true;
            Some(pending(&rt))
        });
        assert!(spawned);
    }

    #[test]
    fn a_stopped_task_cannot_take_newer_work() {
        let rt = tokio::runtime::Runtime::new().unwrap();
        let c = Coalescer::default();
        let mut old = 0;
        c.submit(1, |_, g| {
            old = g;
            Some(pending(&rt))
        });
        c.stop();
        c.submit(2, |_, _| Some(pending(&rt)));
        c.submit(3, |_, _| panic!("already running"));
        assert_eq!(c.take_next(old), None);
    }
}

/// How long our own user-pack write has been waiting for its echo.
/// `pending_since` is kept by the caller between rebuilds.
pub(super) fn echo_waited(
    pending_since: &mut Option<std::time::Instant>,
    write_pending: bool,
    now: std::time::Instant,
) -> std::time::Duration {
    if !write_pending {
        *pending_since = None;
        return std::time::Duration::ZERO;
    }
    now.duration_since(*pending_since.get_or_insert(now))
}

#[cfg(test)]
mod echo_wait_tests {
    use super::echo_waited;
    use std::time::{Duration, Instant};

    #[test]
    fn the_wait_starts_with_the_write_not_with_an_earlier_rebuild() {
        let start = Instant::now();
        let later = start + Duration::from_secs(120);
        let mut since = None;
        assert_eq!(echo_waited(&mut since, false, start), Duration::ZERO);
        assert_eq!(echo_waited(&mut since, true, later), Duration::ZERO);
        let after = later + Duration::from_secs(5);
        assert_eq!(echo_waited(&mut since, true, after), Duration::from_secs(5));
    }
}
