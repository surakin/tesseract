#include "LinuxScreenLockGtk.h"

namespace gtk4
{

namespace
{
constexpr const char* kService = tesseract::screenlock::kLogindService;
constexpr const char* kSessIf = tesseract::screenlock::kSessionIface;
constexpr const char* kSessObj = tesseract::screenlock::kSessionPath;
} // namespace

LinuxScreenLockGtk::LinuxScreenLockGtk()
{
    bus_ = g_bus_get_sync(G_BUS_TYPE_SYSTEM, nullptr, nullptr);
    refresh_locked_hint();
}

void LinuxScreenLockGtk::refresh_locked_hint() const
{
    if (!bus_)
    {
        return;
    }

    GError* err = nullptr;
    GVariant* reply = g_dbus_connection_call_sync(
        bus_, kService, kSessObj, "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", kSessIf, "LockedHint"), G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE,
        500, nullptr, &err);
    if (reply)
    {
        GVariant* boxed = nullptr;
        g_variant_get(reply, "(v)", &boxed);
        if (boxed)
        {
            if (g_variant_is_of_type(boxed, G_VARIANT_TYPE_BOOLEAN))
            {
                state_.set_initial(g_variant_get_boolean(boxed));
            }
            g_variant_unref(boxed);
        }
        g_variant_unref(reply);
    }
    else if (err)
    {
        g_error_free(err);
    }
}

LinuxScreenLockGtk::~LinuxScreenLockGtk()
{
    if (bus_)
    {
        g_object_unref(bus_);
    }
}

} // namespace gtk4
