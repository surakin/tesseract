#pragma once
/// A dedicated single-thread writer that offloads session persistence off the
/// matrix-sdk sync/worker thread.
///
/// Why this exists: matrix-sdk's save_session_callback (reached via the
/// persist_session FFI) runs synchronously on a runtime worker thread. The
/// underlying SessionStore::save_account does a platform credential-store write
/// (Keychain / libsecret / Windows Credential Manager — any of which can be
/// slow or even *prompt* the user) plus an fsync'd atomic file write. Doing
/// that work inline can stall Matrix sync. This queue lets persist_session
/// enqueue the job and return promptly.
///
/// Correctness: multiple refreshes for the SAME user_id may arrive in quick
/// succession; only the newest token must survive. The queue therefore
/// coalesces per user_id (last-write-wins): a pending job for a user_id has its
/// json replaced rather than appended, which also bounds the queue under rapid
/// token rotation. Distinct user_ids are independent and preserve arrival order
/// among themselves.
///
/// Durability: a rotated refresh token is single-use, so a session that fails to
/// write (a locked keyring, a full disk) is kept in memory and retried with a
/// growing delay until it lands, a newer one replaces it, or the account is
/// signed out.

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace tesseract
{

/// Called (on the writer thread) with the account's user id when a session
/// write has failed several times in a row (it is still being retried). The handler must be quick: it runs
/// under the lock that set_session_save_failed_handler() takes, so clearing
/// the handler also waits for a call in progress. Pass an empty function to
/// clear.
void set_session_save_failed_handler(std::function<void(const std::string& user_id)> handler);

/// Invokes the handler set above, if any.
void report_session_save_failed(const std::string& user_id);

class SessionPersistQueue
{
public:
    /// The function that actually performs the (blocking) persistence for one
    /// job. Pulled out as a parameter purely so the coalescing/ordering logic
    /// is unit-testable without touching the real credential store / disk.
    /// Returns false (or throws) when nothing was saved.
    using Writer = bool (*)(const std::string& user_id, const std::string& json);

    /// A failed write is retried after `first_retry`, then four times as long
    /// after each further failure, up to `max_retry`. Each retry may raise a
    /// keyring unlock prompt, hence the steep growth.
    explicit SessionPersistQueue(Writer writer,
                                 std::chrono::milliseconds first_retry = std::chrono::seconds(1),
                                 std::chrono::milliseconds max_retry = std::chrono::minutes(10));
    ~SessionPersistQueue();

    SessionPersistQueue(const SessionPersistQueue&) = delete;
    SessionPersistQueue& operator=(const SessionPersistQueue&) = delete;

    /// Enqueue (or coalesce) a persistence job and return immediately. If a job
    /// for `user_id` is already pending, its json is replaced (last-write-wins);
    /// otherwise a new job is appended. Never blocks on I/O.
    void enqueue(std::string user_id, std::string json);

    /// Give every pending and unsaved job one write attempt, and block until
    /// they are done or `timeout` passes (a keyring prompt can block a write
    /// indefinitely). Used by SessionStore::flush_session_updates() at
    /// shutdown, and by tests.
    void drain(std::chrono::milliseconds timeout = std::chrono::seconds(10));

    /// Drop every pending job for `user_id` and, if one is being written
    /// right now, wait for it to finish. Called before an account's
    /// credentials are cleared on logout, so a queued write can't land
    /// afterwards and recreate them. Later enqueue() calls for `user_id` are
    /// refused until revive() is called.
    void discard(const std::string& user_id);

    /// Accept enqueue() calls for `user_id` again. Called on a fresh login,
    /// after discard() had refused that account's writes.
    void revive(const std::string& user_id);

    /// Whether `user_id` is between discard() and revive().
    bool is_discarded(const std::string& user_id);

    /// Number of jobs waiting to be picked up (excludes one in flight).
    /// Test seam.
    std::size_t pending();

    /// Number of sessions that failed to write and are waiting for a retry.
    std::size_t unsaved();

private:
    struct Job
    {
        std::string user_id;
        std::string json;
        int failures = 0;
    };
    struct Unsaved
    {
        std::string json;
        int failures;
        std::chrono::steady_clock::time_point due;
    };

    void run();
    // Both need mutex_ held.
    void queue_unsaved_(std::chrono::steady_clock::time_point due_by);
    std::chrono::milliseconds retry_delay_(int failures) const;

    Writer writer_;
    std::chrono::milliseconds first_retry_;
    std::chrono::milliseconds max_retry_;

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<Job> queue_; // distinct user_ids, FIFO among themselves
    bool busy_ = false;     // a job is currently being written
    std::string busy_user_; // user_id of that job, when busy_
    // Users discard()ed and not yet revive()d. A late token refresh for one of
    // them must not recreate its credentials.
    std::set<std::string> tombstones_;
    std::map<std::string, Unsaved> unsaved_;
    bool stop_ = false;
    std::thread thread_;
};

/// Process-wide singleton used by persist_session(). Constructed on first use
/// and intentionally leaked (function-local static with a leaked thread) to
/// sidestep static-destruction-order hazards: the matrix-sdk runtime may still
/// be firing save callbacks while C++ statics are being torn down at exit, and
/// joining the writer thread there would deadlock or use freed state. Draining
/// is best-effort at exit only.
SessionPersistQueue& session_persist_queue();

} // namespace tesseract
