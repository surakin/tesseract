#pragma once
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace tesseract
{
class Client;
}

// Transport-independent half of the Linux UnifiedPush connectors. The Qt6
// (QtDBus) and GTK4 (GDBus) shells each keep only their D-Bus plumbing and
// delegate pusher bookkeeping, endpoint validation and payload parsing here.
namespace tesseract::up
{

inline constexpr const char* kPusherAppId = "im.gnomos.tesseract";
inline constexpr const char* kPusherAppName = "Tesseract";
inline constexpr const char* kPusherDeviceName = "Linux Desktop";
inline constexpr const char* kPusherLang = "en";

// The registration token used before they were random: alphanumerics kept,
// every other character replaced with '_'. Only for retiring one.
std::string sanitize_token(const std::string& user_id);

// The endpoint comes from the UnifiedPush distributor over D-Bus and is
// untrusted. Requires an https URL with a non-empty host, no userinfo and no
// whitespace/control characters; an explicit port is kept. Path, query and
// fragment are discarded and replaced with the Matrix push gateway path.
// Returns nullopt when the endpoint is rejected.
std::optional<std::string> normalize_gateway_url(const std::string& endpoint);

// The D-Bus name the connector owns. A named profile has its own, so its
// pushes don't go to (or get blocked by) the default instance.
std::string connector_bus_name(std::string_view profile_suffix);

// UnifiedPush distributors own a name under this prefix.
bool is_distributor_name(std::string_view name);

// Extracts notification.room_id from a Matrix push payload; nullopt if the
// payload isn't JSON or the field is missing, non-string or empty.
std::optional<std::string> extract_push_room_id(std::string_view payload);

// Per-account state shared by both connectors.
class PusherCore
{
public:
    // Returns false if already started. Reads the persisted Notifications
    // toggle so a user who disabled push isn't silently re-registered.
    bool begin(tesseract::Client* client, const std::string& user_id);
    void end()
    {
        client_ = nullptr;
    }
    bool active() const
    {
        return client_ != nullptr;
    }
    // The secret that shows a call comes from the distributor: random, and
    // kept with the account.
    const std::string& token() const
    {
        return token_;
    }

    // The guessable token to unregister, once, when token() replaced it just
    // now; empty otherwise.
    const std::string& retired_token() const
    {
        return retired_token_;
    }

    // What the homeserver sends the gateway to say where to deliver: the full
    // endpoint. Empty until the distributor supplies one.
    const std::string& pushkey() const
    {
        return pushkey_;
    }

    // Where the homeserver requests run. They are blocking, so a connector
    // hands in its worker pool; unset, they run inline.
    using Runner = std::function<void(std::function<void()>)>;
    void set_runner(Runner runner)
    {
        runner_ = std::move(runner);
    }

    // Blocks until no request is queued or running; false on timeout. The one
    // member that may be called from another thread: the jobs use the client.
    bool wait_idle(std::chrono::milliseconds timeout);

    void on_new_endpoint(const std::string& endpoint);
    void set_enabled(bool enabled);
    void remove_pusher();
    void on_message(std::string_view payload);

private:
    // Requests in the order they were made, drained by one job at a time: a
    // remove must not overtake the register before it.
    struct Queue
    {
        std::mutex mutex;
        std::condition_variable idle;
        std::deque<std::function<void()>> pending;
        bool running = false;
    };
    void request_(std::function<void()> fn);
    void register_();
    void unregister_(const std::string& pushkey);

    Runner runner_;
    std::shared_ptr<Queue> queue_ = std::make_shared<Queue>();
    tesseract::Client* client_ = nullptr;
    std::string token_;
    std::string retired_token_;
    // Last gateway URL derived from a distributor endpoint. Cached so a
    // re-enable after the user toggled notifications off can re-register the
    // pusher without waiting for a fresh distributor callback.
    std::string gateway_url_;
    std::string pushkey_;
    bool enabled_ = true;
};

} // namespace tesseract::up
