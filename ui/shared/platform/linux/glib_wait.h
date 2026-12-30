#pragma once

#pragma push_macro("signals")
#undef signals
#include <gio/gio.h>
#pragma pop_macro("signals")

namespace tesseract::platform
{

// Iterates `ctx` until `done`, the deadline (g_get_monotonic_time) or the
// cancel. A blocking iteration only returns when a source fires, so the last
// two need sources of their own.
inline void wait_on_context(GMainContext* ctx, GCancellable* cancel, gint64 deadline,
                            const bool& done)
{
    const gint64 left = deadline - g_get_monotonic_time();
    GSource* timer = g_timeout_source_new(left > 0 ? static_cast<guint>(left / 1000 + 1) : 0);
    g_source_set_callback(
        timer,
        [](gpointer) -> gboolean
        {
            return G_SOURCE_REMOVE;
        },
        nullptr, nullptr);
    g_source_attach(timer, ctx);

    GSource* cancelled = g_cancellable_source_new(cancel);
    const GCancellableSourceFunc on_cancel = [](GCancellable*, gpointer) -> gboolean
    {
        return G_SOURCE_REMOVE;
    };
    g_source_set_callback(cancelled, G_SOURCE_FUNC(on_cancel), nullptr, nullptr);
    g_source_attach(cancelled, ctx);

    while (!done && !g_cancellable_is_cancelled(cancel) && g_get_monotonic_time() < deadline)
    {
        g_main_context_iteration(ctx, TRUE);
    }

    g_source_destroy(cancelled);
    g_source_unref(cancelled);
    g_source_destroy(timer);
    g_source_unref(timer);
}

} // namespace tesseract::platform
