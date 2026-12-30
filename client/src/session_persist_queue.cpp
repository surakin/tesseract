#include "session_persist_queue.h"

#include "tesseract/session_store.h"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <utility>

namespace tesseract
{

namespace
{
std::mutex g_save_failed_mutex;
std::function<void(const std::string&)> g_save_failed_handler;
} // namespace

void set_session_save_failed_handler(std::function<void(const std::string& user_id)> handler)
{
    std::lock_guard<std::mutex> lk(g_save_failed_mutex);
    g_save_failed_handler = std::move(handler);
}

void report_session_save_failed(const std::string& user_id)
{
    std::lock_guard<std::mutex> lk(g_save_failed_mutex);
    if (g_save_failed_handler)
    {
        g_save_failed_handler(user_id);
    }
}

namespace
{
// Failures in a row before the user is told.
constexpr int kReportAfterFailures = 4;
} // namespace

SessionPersistQueue::SessionPersistQueue(Writer writer, std::chrono::milliseconds first_retry,
                                         std::chrono::milliseconds max_retry)
    : writer_(writer), first_retry_(first_retry), max_retry_(max_retry)
{
    thread_ = std::thread(
        [this]
        {
            run();
        });
}

SessionPersistQueue::~SessionPersistQueue()
{
    {
        std::lock_guard<std::mutex> lk(mutex_);
        stop_ = true;
    }
    cv_.notify_all();
    if (thread_.joinable())
    {
        thread_.join();
    }
}

void SessionPersistQueue::enqueue(std::string user_id, std::string json)
{
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (tombstones_.contains(user_id))
        {
            return; // logged out: a late refresh must not recreate the account
        }
        unsaved_.erase(user_id); // superseded
        // Coalesce: if a job for this user_id is already pending (not yet
        // picked up by the writer), replace its json so only the newest token
        // is written. The in-flight job — if any — is left alone; a job that is
        // currently being written keeps writing its (now-older) blob, and this
        // newer blob is what lands afterwards, so last-write-wins still holds.
        for (auto& j : queue_)
        {
            if (j.user_id == user_id)
            {
                j.json = std::move(json);
                j.failures = 0;
                cv_.notify_one();
                return;
            }
        }
        queue_.push_back(Job{std::move(user_id), std::move(json)});
    }
    cv_.notify_one();
}

std::chrono::milliseconds SessionPersistQueue::retry_delay_(int failures) const
{
    auto delay = first_retry_;
    for (int i = 1; i < failures && delay < max_retry_; ++i)
    {
        delay *= 4;
    }
    return std::min(delay, max_retry_);
}

void SessionPersistQueue::queue_unsaved_(std::chrono::steady_clock::time_point due_by)
{
    for (auto it = unsaved_.begin(); it != unsaved_.end();)
    {
        if (it->second.due <= due_by)
        {
            queue_.push_back(Job{it->first, std::move(it->second.json), it->second.failures});
            it = unsaved_.erase(it);
        }
        else
        {
            ++it;
        }
    }
}

void SessionPersistQueue::run()
{
    std::unique_lock<std::mutex> lk(mutex_);
    for (;;)
    {
        while (!stop_ && queue_.empty())
        {
            if (unsaved_.empty())
            {
                cv_.wait(lk);
                continue;
            }
            auto next = std::chrono::steady_clock::time_point::max();
            for (const auto& [user_id, u] : unsaved_)
            {
                next = std::min(next, u.due);
            }
            if (std::chrono::steady_clock::now() >= next)
            {
                queue_unsaved_(std::chrono::steady_clock::now());
            }
            else
            {
                cv_.wait_until(lk, next);
            }
        }
        if (queue_.empty())
        {
            // stop_ with nothing left to write.
            return;
        }

        Job job = std::move(queue_.front());
        queue_.pop_front();
        busy_ = true;
        busy_user_ = job.user_id;
        lk.unlock();

        // The write itself may block (credential store / fsync); that's the
        // whole point of doing it here and not on the sync callback thread.
        // Mirror persist_session's guard(): a failed write must never escape
        // and kill the writer thread.
        bool saved = false;
        try
        {
            saved = writer_(job.user_id, job.json);
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "[tesseract] session persist write threw: %s\n", e.what());
        }
        catch (...)
        {
            std::fprintf(stderr, "[tesseract] session persist write threw non-exception\n");
        }

        lk.lock();
        bool report = false;
        const bool superseded = std::any_of(queue_.begin(), queue_.end(),
                                            [&](const Job& j)
                                            {
                                                return j.user_id == job.user_id;
                                            });
        if (!saved && !superseded && !tombstones_.contains(job.user_id))
        {
            const int failures = job.failures + 1;
            report = failures == kReportAfterFailures;
            unsaved_[job.user_id] =
                Unsaved{std::move(job.json), failures,
                        std::chrono::steady_clock::now() + retry_delay_(failures)};
        }
        if (report)
        {
            lk.unlock();
            std::fprintf(stderr, "[tesseract] could not save a session after %d attempts\n",
                         kReportAfterFailures);
            report_session_save_failed(job.user_id);
            lk.lock();
        }
        busy_ = false;
        busy_user_.clear();
        cv_.notify_all(); // wake any drain() / discard() waiters
    }
}

void SessionPersistQueue::drain(std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lk(mutex_);
    queue_unsaved_(std::chrono::steady_clock::time_point::max());
    cv_.notify_all();
    cv_.wait_for(lk, timeout,
                 [this]
                 {
                     return queue_.empty() && !busy_;
                 });
}

std::size_t SessionPersistQueue::unsaved()
{
    std::lock_guard<std::mutex> lk(mutex_);
    return unsaved_.size();
}

std::size_t SessionPersistQueue::pending()
{
    std::lock_guard<std::mutex> lk(mutex_);
    return queue_.size();
}

void SessionPersistQueue::discard(const std::string& user_id)
{
    std::unique_lock<std::mutex> lk(mutex_);
    tombstones_.insert(user_id);
    unsaved_.erase(user_id);
    for (auto it = queue_.begin(); it != queue_.end();)
    {
        if (it->user_id == user_id)
        {
            it = queue_.erase(it);
        }
        else
        {
            ++it;
        }
    }
    cv_.wait(lk,
             [this, &user_id]
             {
                 return !(busy_ && busy_user_ == user_id);
             });
}

void SessionPersistQueue::revive(const std::string& user_id)
{
    std::lock_guard<std::mutex> lk(mutex_);
    tombstones_.erase(user_id);
}

bool SessionPersistQueue::is_discarded(const std::string& user_id)
{
    std::lock_guard<std::mutex> lk(mutex_);
    return tombstones_.contains(user_id);
}

namespace
{
bool default_writer(const std::string& user_id, const std::string& json)
{
    // save_session_update, not save_account: this fires on every OAuth
    // token refresh, which must not silently strip a store-encryption key
    // persisted at login time (see SessionStore::save_session_update).
    return SessionStore::save_session_update(user_id, json);
}
} // namespace

SessionPersistQueue& session_persist_queue()
{
    // Leaked on purpose — see header. `new` (never deleted) gives us a stable
    // worker thread for the whole process lifetime without risking a join
    // during static destruction while the SDK runtime may still be live.
    static SessionPersistQueue* instance = new SessionPersistQueue(&default_writer);
    return *instance;
}

} // namespace tesseract
