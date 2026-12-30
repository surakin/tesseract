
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
