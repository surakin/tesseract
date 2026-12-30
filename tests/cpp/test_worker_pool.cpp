#include <catch2/catch_test_macros.hpp>

#include "app/WorkerPool.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#include <memory>
#include <future>

using namespace std::chrono_literals;

TEST_CASE("a task that throws neither stops the pool nor blocks wait_idle", "[worker_pool]")
{
    tesseract::WorkerPool pool(1);
    std::atomic<bool> ran{false};
    pool.post(
        []
        {
            throw std::runtime_error("boom");
        });
    pool.post(
        [&]
        {
            ran = true;
        });

    CHECK(pool.wait_idle(2000ms));
    CHECK(ran.load());
    CHECK(pool.idle());
}

TEST_CASE("wait_idle does not take the wake-up meant for a worker", "[worker_pool]")
{
    // One worker is held by a blocking task while another thread waits in
    // wait_idle(). The second worker is idle, so the new task must run on it
    // even though the first is still blocked.
    tesseract::WorkerPool pool(2);

    std::mutex m;
    std::condition_variable release_cv;
    bool release = false;
    pool.post(
        [&]
        {
            std::unique_lock<std::mutex> lk(m);
            release_cv.wait(lk,
                            [&]
                            {
                                return release;
                            });
        });

    std::thread waiter(
        [&]
        {
            (void)pool.wait_idle(5000ms);
        });
    std::this_thread::sleep_for(50ms);

    std::atomic<bool> ran{false};
    pool.post(
        [&]
        {
            ran = true;
        });

    const auto deadline = std::chrono::steady_clock::now() + 2000ms;
    while (!ran.load() && std::chrono::steady_clock::now() < deadline)
    {
        std::this_thread::sleep_for(5ms);
    }
    CHECK(ran.load());

    {
        std::lock_guard<std::mutex> lk(m);
        release = true;
    }
    release_cv.notify_all();
    waiter.join();
    CHECK(pool.wait_idle(2000ms));
}

TEST_CASE("wait_idle returns only once a task's captures are gone", "[worker_pool]")
{
    struct SlowToDie
    {
        std::atomic<bool>& gone;
        ~SlowToDie()
        {
            std::this_thread::sleep_for(50ms);
            gone = true;
        }
    };
    std::atomic<bool> gone{false};
    tesseract::WorkerPool pool(1);
    pool.post([keep = std::make_shared<SlowToDie>(gone)] {});

    REQUIRE(pool.wait_idle(2000ms));
    CHECK(gone.load());
}

TEST_CASE("run_all_and_wait gives up on a stuck task", "[worker_pool]")
{
    tesseract::WorkerPool pool(2);
    std::atomic<bool> quick{false};
    std::promise<void> release;
    std::vector<std::function<void()>> tasks;
    tasks.push_back(
        [&]
        {
            quick = true;
        });
    tasks.push_back(
        [f = release.get_future().share()]
        {
            f.wait();
        });

    CHECK_FALSE(tesseract::run_all_and_wait(pool, std::move(tasks), 100ms));
    CHECK(quick.load());
    release.set_value();
}
