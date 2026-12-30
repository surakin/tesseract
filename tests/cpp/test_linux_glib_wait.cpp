#include <catch2/catch_test_macros.hpp>

#include "platform/linux/glib_wait.h"

#include <chrono>
#include <thread>

using tesseract::platform::wait_on_context;
using namespace std::chrono_literals;

TEST_CASE("waiting on a silent context ends at the deadline", "[linux][glib_wait]")
{
    GMainContext* ctx = g_main_context_new();
    GCancellable* cancel = g_cancellable_new();
    const bool done = false;
    const gint64 start = g_get_monotonic_time();
    wait_on_context(ctx, cancel, start + 50 * 1000, done);
    CHECK(g_get_monotonic_time() - start >= 50 * 1000);
    g_object_unref(cancel);
    g_main_context_unref(ctx);
}

TEST_CASE("cancelling wakes a wait on a silent context", "[linux][glib_wait]")
{
    GMainContext* ctx = g_main_context_new();
    GCancellable* cancel = g_cancellable_new();
    const bool done = false;
    std::thread canceller(
        [cancel]
        {
            std::this_thread::sleep_for(50ms);
            g_cancellable_cancel(cancel);
        });
    const gint64 start = g_get_monotonic_time();
    wait_on_context(ctx, cancel, start + 20 * G_USEC_PER_SEC, done);
    CHECK(g_get_monotonic_time() - start < 10 * G_USEC_PER_SEC);
    canceller.join();
    g_object_unref(cancel);
    g_main_context_unref(ctx);
}
