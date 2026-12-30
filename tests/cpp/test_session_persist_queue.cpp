// Focused tests for SessionPersistQueue's coalescing / last-write-wins logic.
//
// The queue's blocking writer is injected (Writer function pointer), so these
// tests exercise the ordering and coalescing semantics WITHOUT touching the
// real credential store or disk — no [keychain] tag, fully parallel-safe.

#include "session_persist_queue.h"

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

using tesseract::SessionPersistQueue;

namespace
{
// A single recording sink shared by the injected writer. The queue's Writer is
// a plain function pointer (no captures), so the sink is process-global; the
// tests run serially within this TU but we guard it anyway and reset per-test.
struct Sink
{
    std::mutex m;
    std::condition_variable cv;
    std::vector<std::pair<std::string, std::string>> calls; // (user, json) in order
    std::unordered_map<std::string, std::string> latest;    // user -> last json
    int total = 0;
    // Deterministic gate: when `gate_first` is set, the writer signals
    // `entered` as it begins the FIRST job and then blocks until `release` is
    // set. This lets a test reliably keep job #1 in-flight while it enqueues a
    // burst that must coalesce, with no reliance on sleeps/timing.
    bool gate_first = false;
    bool entered = false;
    bool release = false;
    int started = 0;

    void reset()
    {
        std::lock_guard<std::mutex> lk(m);
        calls.clear();
        latest.clear();
        total = 0;
        gate_first = false;
        entered = false;
        release = false;
        started = 0;
    }
};

Sink& sink()
{
    static Sink s;
    return s;
}

bool recording_writer(const std::string& user, const std::string& json)
{
    std::unique_lock<std::mutex> lk(sink().m);
    const bool gate = sink().gate_first && sink().started == 0;
    ++sink().started;
    if (gate)
    {
        sink().entered = true;
        sink().cv.notify_all();
        sink().cv.wait(lk,
                       []
                       {
                           return sink().release;
                       });
    }
    sink().calls.emplace_back(user, json);
    sink().latest[user] = json;
    ++sink().total;
    sink().cv.notify_all();
    return true;
}

// Fails the next `failures` writes; records every attempt's json.
struct Flaky
{
    std::mutex m;
    std::condition_variable cv;
    int failures = 0;
    std::vector<std::string> attempts;

    void reset(int n)
    {
        std::lock_guard<std::mutex> lk(m);
        failures = n;
        attempts.clear();
    }
    bool wait_for_attempts(std::size_t n)
    {
        std::unique_lock<std::mutex> lk(m);
        return cv.wait_for(lk, std::chrono::seconds(5),
                           [&]
                           {
                               return attempts.size() >= n;
                           });
    }
    std::size_t count()
    {
        std::lock_guard<std::mutex> lk(m);
        return attempts.size();
    }
};

Flaky& flaky()
{
    static Flaky f;
    return f;
}

bool flaky_writer(const std::string&, const std::string& json)
{
    std::lock_guard<std::mutex> lk(flaky().m);
    flaky().attempts.push_back(json);
    flaky().cv.notify_all();
    if (flaky().failures > 0)
    {
        --flaky().failures;
        return false;
    }
    return true;
}

using std::chrono::milliseconds;
} // namespace

TEST_CASE("SessionPersistQueue writes a single enqueued job", "[session_persist_queue]")
{
    sink().reset();
    SessionPersistQueue q(&recording_writer);
    q.enqueue("@a:hs", "tok1");
    q.drain();

    std::lock_guard<std::mutex> lk(sink().m);
    REQUIRE(sink().calls.size() == 1);
    REQUIRE(sink().calls[0].first == "@a:hs");
    REQUIRE(sink().calls[0].second == "tok1");
}

TEST_CASE("SessionPersistQueue coalesces pending jobs for the same user "
          "(last-write-wins)",
          "[session_persist_queue]")
{
    sink().reset();
    {
        std::lock_guard<std::mutex> lk(sink().m);
        sink().gate_first = true; // pin job #1 in-flight until we release it
    }

    SessionPersistQueue q(&recording_writer);
    q.enqueue("@a:hs", "tok1"); // worker picks this up and blocks in-writer

    // Wait until the writer is actually inside job #1, so the burst below is
    // guaranteed to queue *behind* it and coalesce into a single pending job.
    {
        std::unique_lock<std::mutex> lk(sink().m);
        sink().cv.wait(lk,
                       []
                       {
                           return sink().entered;
                       });
    }
    q.enqueue("@a:hs", "tok2");
    q.enqueue("@a:hs", "tok3");
    q.enqueue("@a:hs", "tok4"); // tok2/tok3 coalesced away; only tok4 survives

    // Release job #1 so the worker can drain the coalesced tail.
    {
        std::lock_guard<std::mutex> lk(sink().m);
        sink().release = true;
    }
    sink().cv.notify_all();
    q.drain();

    std::lock_guard<std::mutex> lk(sink().m);
    // Exactly two writes: the in-flight tok1, then the single coalesced tail.
    REQUIRE(sink().total == 2);
    REQUIRE(sink().calls.size() == 2);
    REQUIRE(sink().calls[0].second == "tok1");
    REQUIRE(sink().calls[1].second == "tok4");
    // The authoritative last value for the user is the newest token.
    REQUIRE(sink().latest["@a:hs"] == "tok4");
}

TEST_CASE("SessionPersistQueue keeps distinct users independent", "[session_persist_queue]")
{
    sink().reset();
    {
        std::lock_guard<std::mutex> lk(sink().m);
        sink().gate_first = true;
    }

    SessionPersistQueue q(&recording_writer);
    q.enqueue("@a:hs", "a1"); // in-flight (gated)
    {
        std::unique_lock<std::mutex> lk(sink().m);
        sink().cv.wait(lk,
                       []
                       {
                           return sink().entered;
                       });
    }
    // While @a's first write is pinned, queue work for both users. @b coalesces
    // b1 -> b2; @a's a2 queues behind the in-flight a1.
    q.enqueue("@b:hs", "b1");
    q.enqueue("@b:hs", "b2");
    q.enqueue("@a:hs", "a2");
    {
        std::lock_guard<std::mutex> lk(sink().m);
        sink().release = true;
    }
    sink().cv.notify_all();
    q.drain();

    std::lock_guard<std::mutex> lk(sink().m);
    // Each user's newest token must be the persisted one.
    REQUIRE(sink().latest["@a:hs"] == "a2");
    REQUIRE(sink().latest["@b:hs"] == "b2");
}

TEST_CASE("SessionPersistQueue drains all pending work on destruction", "[session_persist_queue]")
{
    sink().reset();
    {
        SessionPersistQueue q(&recording_writer);
        q.enqueue("@a:hs", "x");
        q.enqueue("@b:hs", "y");
        // No explicit drain — the destructor must finish queued work.
    }
    std::lock_guard<std::mutex> lk(sink().m);
    REQUIRE(sink().total == 2);
}

TEST_CASE("SessionPersistQueue discard drops pending jobs and waits for the "
          "in-flight one",
          "[session_persist_queue]")
{
    sink().reset();
    {
        std::lock_guard<std::mutex> lk(sink().m);
        sink().gate_first = true;
    }

    SessionPersistQueue q(&recording_writer);
    q.enqueue("@a:hs", "a1"); // in-flight (gated)
    {
        std::unique_lock<std::mutex> lk(sink().m);
        sink().cv.wait(lk,
                       []
                       {
                           return sink().entered;
                       });
    }
    q.enqueue("@a:hs", "a2"); // pending — must never be written
    q.enqueue("@b:hs", "b1"); // another account — unaffected

    REQUIRE(q.pending() == 2);
    std::thread discarder(
        [&]
        {
            q.discard("@a:hs");
        });
    // discard() removes a2 immediately, then blocks on the in-flight a1.
    // Release a1 only after that, so the worker can't pick a2 up first.
    while (q.pending() != 1)
    {
        std::this_thread::yield();
    }
    {
        std::lock_guard<std::mutex> lk(sink().m);
        sink().release = true;
    }
    sink().cv.notify_all();
    discarder.join(); // returns only once a1 has finished writing

    {
        std::lock_guard<std::mutex> lk(sink().m);
        REQUIRE(sink().latest["@a:hs"] == "a1");
    }
    q.drain();

    std::lock_guard<std::mutex> lk(sink().m);
    REQUIRE(sink().latest["@a:hs"] == "a1");
    REQUIRE(sink().latest["@b:hs"] == "b1");
    REQUIRE(sink().total == 2);
}

TEST_CASE("a failed write is retried until it succeeds", "[session_persist_queue]")
{
    flaky().reset(2);
    SessionPersistQueue q(&flaky_writer, milliseconds(1), milliseconds(5));
    q.enqueue("@a:hs", "tok1");

    REQUIRE(flaky().wait_for_attempts(3));
    q.drain();
    CHECK(flaky().count() == 3);
    CHECK(q.unsaved() == 0);
}

TEST_CASE("a newer session replaces one that couldn't be written", "[session_persist_queue]")
{
    flaky().reset(1);
    SessionPersistQueue q(&flaky_writer, milliseconds(60000), milliseconds(60000));
    q.enqueue("@a:hs", "tok1");
    REQUIRE(flaky().wait_for_attempts(1));
    q.enqueue("@a:hs", "tok2");
    REQUIRE(flaky().wait_for_attempts(2));
    q.drain();

    CHECK(flaky().attempts == std::vector<std::string>{"tok1", "tok2"});
    CHECK(q.unsaved() == 0);
}

TEST_CASE("drain tries an unsaved session once more and still returns", "[session_persist_queue]")
{
    flaky().reset(100);
    SessionPersistQueue q(&flaky_writer, milliseconds(60000), milliseconds(60000));
    q.enqueue("@a:hs", "tok1");
    REQUIRE(flaky().wait_for_attempts(1));
    q.drain();

    CHECK(flaky().count() == 2);
    CHECK(q.unsaved() == 1);
}

TEST_CASE("discard drops an unsaved session", "[session_persist_queue]")
{
    flaky().reset(100);
    SessionPersistQueue q(&flaky_writer, milliseconds(60000), milliseconds(60000));
    q.enqueue("@a:hs", "tok1");
    REQUIRE(flaky().wait_for_attempts(1));
    q.drain();
    q.discard("@a:hs");

    CHECK(q.unsaved() == 0);
    q.drain();
    CHECK(flaky().count() == 2);
}

TEST_CASE("a session that keeps failing is reported once", "[session_persist_queue]")
{
    flaky().reset(6);
    std::atomic<int> reports{0};
    tesseract::set_session_save_failed_handler(
        [&](const std::string&)
        {
            ++reports;
        });
    {
        SessionPersistQueue q(&flaky_writer, milliseconds(1), milliseconds(2));
        q.enqueue("@a:hs", "tok1");
        REQUIRE(flaky().wait_for_attempts(7));
        q.drain();
    }
    tesseract::set_session_save_failed_handler({});
    CHECK(reports == 1);
}
