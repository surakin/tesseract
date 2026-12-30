#pragma once
#include "screen_lock_state.h"
#include <tesseract/screen_lock.h>
#include <gio/gio.h>

namespace gtk4
{

// IScreenLock impl backed by systemd-logind over GDBus. Reads the caller
// session's `LockedHint` property each time it is asked: logind emits its
// signals on the session's real object path, not on the "auto" alias.
// Best-effort: if logind / D-Bus is unavailable it stays "unlocked" (the app is running
// interactively, so notifications keep working) rather than the Null
// fail-safe.
class LinuxScreenLockGtk final : public tesseract::IScreenLock
{
public:
    LinuxScreenLockGtk();
    ~LinuxScreenLockGtk() override;

    LinuxScreenLockGtk(const LinuxScreenLockGtk&) = delete;
    LinuxScreenLockGtk& operator=(const LinuxScreenLockGtk&) = delete;

    bool is_locked() const override
    {
        refresh_locked_hint();
        return state_.is_locked();
    }

private:
    void refresh_locked_hint() const;

    GDBusConnection* bus_ = nullptr; // owned (g_object_unref)
    mutable tesseract::screenlock::State state_;
};

} // namespace gtk4
