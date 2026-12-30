#include "LinuxUpConnectorGtk.h"
#include <tesseract/paths.h>
#include <tesseract/client.h>
#include <cstring>
#include <string_view>
#include <unordered_map>

namespace
{
// A hung service must not hold the UI thread for D-Bus's default 25 s.
constexpr int kUpBusTimeoutMs = 2000;
} // namespace

// ---------------------------------------------------------------------------
// Introspection XML for org.unifiedpush.Connector1
// ---------------------------------------------------------------------------

static std::string bus_name()
{
    return tesseract::up::connector_bus_name(tesseract::profile_suffix());
}

static const char kConnector1Xml[] = R"(
<node>
  <interface name="org.unifiedpush.Connector1">
    <method name="Message">
      <arg type="s" name="token"   direction="in"/>
      <arg type="ay" name="message" direction="in"/>
      <arg type="s" name="id"      direction="in"/>
    </method>
    <method name="NewEndpoint">
      <arg type="s" name="token"    direction="in"/>
      <arg type="s" name="endpoint" direction="in"/>
    </method>
    <method name="Unregistered">
      <arg type="s" name="token" direction="in"/>
    </method>
  </interface>
</node>
)";

// D-Bus RequestName reply codes.
static constexpr guint32 kNamePrimaryOwner = 1;

// DBUS_NAME_FLAG_DO_NOT_QUEUE — do not queue if name is taken.
static constexpr guint32 kFlagDoNotQueue = 0x4;

// ---------------------------------------------------------------------------
// UpSharedBusGtk — process singleton (mirrors UpSharedBusQt for GDBus).
// ---------------------------------------------------------------------------

struct UpSharedBusGtk
{
    static UpSharedBusGtk& get()
    {
        static UpSharedBusGtk inst;
        return inst;
    }

    // Request bus_name(); returns false if taken by another process.
    bool acquire(GDBusConnection* bus);
    void release(GDBusConnection* bus);

    void add_route(const std::string& token, LinuxUpConnectorGtk* conn)
    {
        routes_[token] = conn;
    }
    void remove_route(const std::string& token)
    {
        routes_.erase(token);
    }

    static std::string find_distributor(GDBusConnection* bus);
    static void distributor_call(GDBusConnection* bus, const char* method, const char* svc,
                                 const std::string& token);

    void dispatch_new_endpoint(GDBusConnection* bus, const char* sender, const char* token,
                               const char* endpoint)
    {
        if (auto* conn = route_from(bus, sender, token))
        {
            conn->on_new_endpoint(endpoint);
        }
    }
    void dispatch_unregistered(GDBusConnection* bus, const char* sender, const char* token)
    {
        if (auto* conn = route_from(bus, sender, token))
        {
            conn->on_unregistered();
        }
    }
    void dispatch_message(GDBusConnection* bus, const char* sender, const char* token,
                          const guint8* data, gsize len)
    {
        if (auto* conn = route_from(bus, sender, token))
        {
            conn->on_message(data, len);
        }
    }

    // The connector for `token`, if `sender` is its distributor.
    LinuxUpConnectorGtk* route_from(GDBusConnection* bus, const char* sender, const char* token)
    {
        auto it = routes_.find(token);
        return it != routes_.end() && it->second->is_distributor(bus, sender) ? it->second
                                                                              : nullptr;
    }

private:
    UpSharedBusGtk() = default;

    int ref_ = 0;
    bool active_ = false;
    guint reg_id_ = 0;
    std::unordered_map<std::string, LinuxUpConnectorGtk*> routes_;
};

// ---------------------------------------------------------------------------
// GDBus vtable — dispatches incoming method calls to UpSharedBusGtk.
// ---------------------------------------------------------------------------

static void handle_method_call(GDBusConnection* conn, const gchar* sender,
                               const gchar* /*object_path*/, const gchar* /*iface*/,
                               const gchar* method_name, GVariant* params,
                               GDBusMethodInvocation* invocation, gpointer /*user_data*/)
{
    UpSharedBusGtk& bus = UpSharedBusGtk::get();

    if (std::strcmp(method_name, "NewEndpoint") == 0)
    {
        const char* token = nullptr;
        const char* endpoint = nullptr;
        g_variant_get(params, "(&s&s)", &token, &endpoint);
        bus.dispatch_new_endpoint(conn, sender, token, endpoint);
    }
    else if (std::strcmp(method_name, "Unregistered") == 0)
    {
        const char* token = nullptr;
        g_variant_get(params, "(&s)", &token);
        bus.dispatch_unregistered(conn, sender, token);
    }
    else if (std::strcmp(method_name, "Message") == 0)
    {
        const char* token = nullptr;
        GVariant* msg_v = nullptr;
        g_variant_get(params, "(&s@ay&s)", &token, &msg_v, nullptr);
        if (msg_v)
        {
            gsize len = 0;
            const guint8* data =
                static_cast<const guint8*>(g_variant_get_fixed_array(msg_v, &len, 1));
            bus.dispatch_message(conn, sender, token, data, len);
            g_variant_unref(msg_v);
        }
    }
    g_dbus_method_invocation_return_value(invocation, nullptr);
}

static const GDBusInterfaceVTable kConnector1Vtable = {handle_method_call, nullptr, nullptr};

// ---------------------------------------------------------------------------
// UpSharedBusGtk method bodies
// ---------------------------------------------------------------------------

bool UpSharedBusGtk::acquire(GDBusConnection* bus)
{
    // Only a successful acquisition is counted: a failed one is retried.
    if (ref_ > 0)
    {
        ++ref_;
        return true;
    }

    // RequestName with DBUS_NAME_FLAG_DO_NOT_QUEUE — synchronous, returns fast.
    GVariant* result = g_dbus_connection_call_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new("(su)", bus_name().c_str(), kFlagDoNotQueue), G_VARIANT_TYPE("(u)"),
        G_DBUS_CALL_FLAGS_NONE, kUpBusTimeoutMs, nullptr, nullptr);

    if (!result)
    {
        return false;
    }
    guint32 reply = 0;
    g_variant_get(result, "(u)", &reply);
    g_variant_unref(result);

    active_ = (reply == kNamePrimaryOwner);
    if (!active_)
    {
        return false;
    }

    GError* err = nullptr;
    GDBusNodeInfo* info = g_dbus_node_info_new_for_xml(kConnector1Xml, &err);
    if (!info)
    {
        g_error_free(err);
        return false;
    }

    reg_id_ =
        g_dbus_connection_register_object(bus, "/org/unifiedpush/Connector", info->interfaces[0],
                                          &kConnector1Vtable, nullptr, nullptr, &err);
    g_dbus_node_info_unref(info);

    if (!reg_id_)
    {
        g_error_free(err);
        active_ = false;
        GVariant* rel = g_dbus_connection_call_sync(
            bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
            "ReleaseName", g_variant_new("(s)", bus_name().c_str()), G_VARIANT_TYPE("(u)"),
            G_DBUS_CALL_FLAGS_NONE, kUpBusTimeoutMs, nullptr, nullptr);
        if (rel)
        {
            g_variant_unref(rel);
        }
        return false;
    }
    ref_ = 1;
    return true;
}

void UpSharedBusGtk::release(GDBusConnection* bus)
{
    if (--ref_ <= 0)
    {
        ref_ = 0;
        if (active_)
        {
            if (reg_id_)
            {
                g_dbus_connection_unregister_object(bus, reg_id_);
            }
            reg_id_ = 0;
            active_ = false;
            GVariant* rel = g_dbus_connection_call_sync(
                bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
                "ReleaseName", g_variant_new("(s)", bus_name().c_str()), G_VARIANT_TYPE("(u)"),
                G_DBUS_CALL_FLAGS_NONE, kUpBusTimeoutMs, nullptr, nullptr);
            if (rel)
            {
                g_variant_unref(rel);
            }
        }
    }
}

std::string UpSharedBusGtk::find_distributor(GDBusConnection* bus)
{
    // Running services first, then ones the bus can start on demand.
    std::string found;
    for (const char* method : {"ListNames", "ListActivatableNames"})
    {
        if (!found.empty())
        {
            break;
        }
        GVariant* result = g_dbus_connection_call_sync(
            bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", method,
            nullptr, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, kUpBusTimeoutMs, nullptr,
            nullptr);
        if (!result)
        {
            continue;
        }

        GVariant* names_v = g_variant_get_child_value(result, 0);
        gsize n = g_variant_n_children(names_v);
        for (gsize i = 0; i < n && found.empty(); ++i)
        {
            GVariant* sv = g_variant_get_child_value(names_v, i);
            const char* svc = g_variant_get_string(sv, nullptr);
            if (!tesseract::up::is_distributor_name(svc))
            {
                g_variant_unref(sv);
                continue; // don't call into unrelated services
            }

            // Check for Distributor1 interface at the standard path.
            GVariant* xml_v = g_dbus_connection_call_sync(
                bus, svc, "/org/unifiedpush/Distributor", "org.freedesktop.DBus.Introspectable",
                "Introspect", nullptr, G_VARIANT_TYPE("(s)"), G_DBUS_CALL_FLAGS_NONE, 200 /* ms */,
                nullptr, nullptr);
            if (xml_v)
            {
                const char* xml = nullptr;
                g_variant_get(xml_v, "(&s)", &xml);
                if (xml && std::strstr(xml, "org.unifiedpush.Distributor1"))
                {
                    found = svc;
                }
                g_variant_unref(xml_v);
            }
            g_variant_unref(sv);
        }
        g_variant_unref(names_v);
        g_variant_unref(result);
    }
    return found;
}

void UpSharedBusGtk::distributor_call(GDBusConnection* bus, const char* method, const char* svc,
                                      const std::string& token)
{
    g_dbus_connection_call(bus, svc, "/org/unifiedpush/Distributor", "org.unifiedpush.Distributor1",
                           method,
                           g_variant_new("(sss)", bus_name().c_str(), token.c_str(), "Tesseract"),
                           nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
}

// ---------------------------------------------------------------------------
// LinuxUpConnectorGtk
// ---------------------------------------------------------------------------

LinuxUpConnectorGtk::LinuxUpConnectorGtk() = default;

LinuxUpConnectorGtk::~LinuxUpConnectorGtk()
{
    stop();
}

void LinuxUpConnectorGtk::start(tesseract::Client* client, const std::string& user_id)
{
    if (!core_.begin(client, user_id))
    {
        return;
    }

    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    if (!bus)
    {
        core_.end();
        return;
    }

    UpSharedBusGtk& shared = UpSharedBusGtk::get();
    if (!shared.acquire(bus))
    {
        g_object_unref(bus);
        core_.end();
        return;
    }

    shared.add_route(core_.token(), this);

    std::string dist = shared.find_distributor(bus);
    if (!dist.empty())
    {
        distributor_service_ = dist;
        if (!core_.retired_token().empty())
        {
            g_dbus_connection_call(bus, dist.c_str(), "/org/unifiedpush/Distributor",
                                   "org.unifiedpush.Distributor1", "Unregister",
                                   g_variant_new("(s)", core_.retired_token().c_str()), nullptr,
                                   G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
        }
        shared.distributor_call(bus, "Register", dist.c_str(), core_.token());
    }
    g_object_unref(bus);
}

void LinuxUpConnectorGtk::stop()
{
    if (!core_.active())
    {
        return;
    }
    GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
    UpSharedBusGtk& shared = UpSharedBusGtk::get();
    shared.remove_route(core_.token());
    distributor_service_.clear();
    if (bus)
    {
        shared.release(bus);
        g_object_unref(bus);
    }
    core_.end();
}

void LinuxUpConnectorGtk::logout()
{
    if (!core_.active())
    {
        return;
    }
    if (!distributor_service_.empty())
    {
        GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        if (bus)
        {
            g_dbus_connection_call(bus, distributor_service_.c_str(),
                                   "/org/unifiedpush/Distributor", "org.unifiedpush.Distributor1",
                                   "Unregister", g_variant_new("(s)", core_.token().c_str()),
                                   nullptr, G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr, nullptr);
            g_object_unref(bus);
        }
    }
    core_.remove_pusher();
    stop();
}

bool LinuxUpConnectorGtk::is_distributor(GDBusConnection* bus, const char* sender) const
{
    if (distributor_service_.empty() || !sender)
    {
        return false;
    }
    GVariant* reply = g_dbus_connection_call_sync(
        bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "GetNameOwner", g_variant_new("(s)", distributor_service_.c_str()), G_VARIANT_TYPE("(s)"),
        G_DBUS_CALL_FLAGS_NONE, kUpBusTimeoutMs, nullptr, nullptr);
    if (!reply)
    {
        return false;
    }
    const char* owner = nullptr;
    g_variant_get(reply, "(&s)", &owner);
    const bool same = std::strcmp(owner, sender) == 0;
    g_variant_unref(reply);
    return same;
}

void LinuxUpConnectorGtk::on_new_endpoint(const std::string& endpoint)
{
    core_.on_new_endpoint(endpoint);
}

void LinuxUpConnectorGtk::set_enabled(bool enabled)
{
    core_.set_enabled(enabled);
}

void LinuxUpConnectorGtk::on_unregistered()
{
    if (!core_.active())
    {
        return;
    }
    core_.remove_pusher();
    if (!distributor_service_.empty())
    {
        GDBusConnection* bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        if (bus)
        {
            UpSharedBusGtk::get().distributor_call(bus, "Register", distributor_service_.c_str(),
                                                   core_.token());
            g_object_unref(bus);
        }
    }
}

void LinuxUpConnectorGtk::on_message(const guint8* data, gsize len)
{
    core_.on_message(std::string_view(reinterpret_cast<const char*>(data), len));
}
