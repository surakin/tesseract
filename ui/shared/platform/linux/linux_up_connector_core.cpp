#include "platform/linux/linux_up_connector_core.h"

#include <tesseract/client.h>
#include <tesseract/session_store.h>
#include <tesseract/settings.h>

#include <nlohmann/json.hpp>

#include <cctype>
#include <cstdio>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <random>
#include <unistd.h>

namespace tesseract::up
{

std::string sanitize_token(const std::string& user_id)
{
    std::string t;
    t.reserve(user_id.size());
    for (char c : user_id)
    {
        t += (std::isalnum(static_cast<unsigned char>(c)) ? c : '_');
    }
    return t;
}

namespace
{

// Bracketed IPv6 literal (hex digits, ':' and '.' only, at least one ':'), or
// a reg-name / IPv4 host of [A-Za-z0-9._-] with no empty label and no leading
// '-' or '.'.
bool is_valid_gateway_host(const std::string& host)
{
    if (host.front() == '[')
    {
        if (host.size() < 3 || host.back() != ']')
        {
            return false;
        }
        bool colon = false;
        for (std::size_t i = 1; i + 1 < host.size(); ++i)
        {
            const char c = host[i];
            colon = colon || c == ':';
            if (c != ':' && c != '.' && !std::isxdigit(static_cast<unsigned char>(c)))
            {
                return false;
            }
        }
        return colon;
    }
    if (host.front() == '-' || host.front() == '.' || host.find("..") != std::string::npos)
    {
        return false;
    }
    for (char c : host)
    {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '-' && c != '_')
        {
            return false;
        }
    }
    return true;
}

} // namespace

std::optional<std::string> normalize_gateway_url(const std::string& endpoint)
{
    for (char c : endpoint)
    {
        const auto u = static_cast<unsigned char>(c);
        if (u <= 0x20 || u == 0x7f || c == '\\')
        {
            return std::nullopt;
        }
    }

    constexpr std::string_view kScheme = "https://";
    if (endpoint.size() < kScheme.size())
    {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < kScheme.size(); ++i)
    {
        if (std::tolower(static_cast<unsigned char>(endpoint[i])) != kScheme[i])
        {
            return std::nullopt;
        }
    }

    const std::size_t auth_begin = kScheme.size();
    const std::size_t auth_end = endpoint.find_first_of("/?#", auth_begin);
    const std::string authority = endpoint.substr(
        auth_begin, auth_end == std::string::npos ? std::string::npos : auth_end - auth_begin);
    if (authority.empty() || authority.find('@') != std::string::npos)
    {
        return std::nullopt;
    }

    // Split host from an optional :port (bracketed IPv6 literals keep their
    // inner colons).
    std::string host = authority;
    std::string port;
    if (authority.front() == '[')
    {
        const auto close = authority.find(']');
        if (close == std::string::npos)
        {
            return std::nullopt;
        }
        host = authority.substr(0, close + 1);
        if (close + 1 < authority.size())
        {
            if (authority[close + 1] != ':')
            {
                return std::nullopt;
            }
            port = authority.substr(close + 2);
        }
        if (host.size() <= 2)
        {
            return std::nullopt;
        }
    }
    else if (const auto colon = authority.find(':'); colon != std::string::npos)
    {
        host = authority.substr(0, colon);
        port = authority.substr(colon + 1);
    }
    if (host.empty() || !is_valid_gateway_host(host))
    {
        return std::nullopt;
    }
    if (authority.find(':', host.size()) != std::string::npos)
    {
        // A port was given; it must be 1-5 digits in 1..65535.
        if (port.empty() || port.size() > 5)
        {
            return std::nullopt;
        }
        int value = 0;
        for (char c : port)
        {
            if (!std::isdigit(static_cast<unsigned char>(c)))
            {
                return std::nullopt;
            }
            value = value * 10 + (c - '0');
        }
        if (value < 1 || value > 65535)
        {
            return std::nullopt;
        }
    }

    // Matrix HTTP pushers require the URL path to be /_matrix/push/v1/notify.
    // By UP convention the push provider exposes a Matrix gateway at that path.
    return "https://" + authority + "/_matrix/push/v1/notify";
}

std::optional<std::string> extract_push_room_id(std::string_view payload)
{
    const auto doc =
        nlohmann::json::parse(payload.begin(), payload.end(), nullptr, /*allow_exceptions=*/false);
    if (!doc.is_object())
    {
        return std::nullopt;
    }
    const auto note = doc.find("notification");
    if (note == doc.end() || !note->is_object())
    {
        return std::nullopt;
    }
    const auto room = note->find("room_id");
    if (room == note->end() || !room->is_string())
    {
        return std::nullopt;
    }
    auto id = room->get<std::string>();
    if (id.empty())
    {
        return std::nullopt;
    }
    return id;
}

namespace
{

constexpr std::size_t kTokenLength = 32;

std::string read_token(const std::filesystem::path& path)
{
    std::ifstream in(path);
    std::string token;
    in >> token;
    const bool valid = token.size() == kTokenLength &&
                       token.find_first_not_of("0123456789abcdef") == std::string::npos;
    return valid ? token : std::string{};
}

std::string new_token()
{
    std::random_device random;
    std::string token;
    token.reserve(kTokenLength);
    for (std::size_t i = 0; i < kTokenLength; ++i)
    {
        token += "0123456789abcdef"[random() & 0xf];
    }
    return token;
}

// Owner-only from the start. A failed write only means a new token next run.
void write_private(const std::filesystem::path& path, const std::string& content)
{
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0)
    {
        return;
    }
    if (::write(fd, content.data(), content.size()) != static_cast<ssize_t>(content.size()))
    {
        std::filesystem::remove(path, ec);
    }
    ::close(fd);
}

} // namespace

std::string connector_bus_name(std::string_view profile_suffix)
{
    std::string name = "im.gnomos.Tesseract";
    if (!profile_suffix.empty())
    {
        // A bus name element takes only letters, digits and '_'.
        name += '.';
        for (const char c : profile_suffix)
        {
            const bool ok =
                (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
            name += ok ? c : '_';
        }
    }
    return name;
}

bool is_distributor_name(std::string_view name)
{
    return name.starts_with("org.unifiedpush.Distributor.");
}

bool PusherCore::begin(tesseract::Client* client, const std::string& user_id)
{
    if (client_)
    {
        return false; // already started
    }
    client_ = client;
    const auto path = tesseract::SessionStore::account_dir(user_id) / "up_token";
    token_ = read_token(path);
    retired_token_.clear();
    if (token_.empty())
    {
        token_ = new_token();
        write_private(path, token_);
        retired_token_ = sanitize_token(user_id);
    }
    // Honour the persisted Notifications toggle on startup so a user who
    // disabled push isn't silently re-registered every launch.
    enabled_ = tesseract::Settings::instance().notifications_enabled;
    // Earlier versions registered the pusher under that token; the homeserver
    // would keep it, and keep posting to the gateway for it.
    if (!retired_token_.empty())
    {
        unregister_(retired_token_);
    }
    return true;
}

void PusherCore::request_(std::function<void()> fn)
{
    if (!runner_)
    {
        fn();
        return;
    }
    {
        std::lock_guard lock(queue_->mutex);
        queue_->pending.push_back(std::move(fn));
        if (queue_->running)
        {
            return;
        }
        queue_->running = true;
    }
    // A pool being drained drops queued jobs without running them; the queue
    // must not be left waiting for one that will never come.
    struct Claim
    {
        std::shared_ptr<Queue> queue;
        bool ran = false;
        ~Claim()
        {
            if (!ran)
            {
                std::lock_guard lock(queue->mutex);
                queue->pending.clear();
                queue->running = false;
                queue->idle.notify_all();
            }
        }
    };
    auto claim = std::make_shared<Claim>();
    claim->queue = queue_;
    runner_(
        [queue = queue_, claim]
        {
            claim->ran = true;
            for (;;)
            {
                std::function<void()> next;
                {
                    std::lock_guard lock(queue->mutex);
                    if (queue->pending.empty())
                    {
                        queue->running = false;
                        queue->idle.notify_all();
                        return;
                    }
                    next = std::move(queue->pending.front());
                    queue->pending.pop_front();
                }
                next();
            }
        });
}

bool PusherCore::wait_idle(std::chrono::milliseconds timeout)
{
    std::unique_lock lock(queue_->mutex);
    return queue_->idle.wait_for(lock, timeout,
                                 [this]
                                 {
                                     return !queue_->running;
                                 });
}

// The client is taken by pointer: sign-out calls wait_idle() before destroying
// it.
void PusherCore::register_()
{
    request_(
        [client = client_, pushkey = pushkey_, gateway = gateway_url_]
        {
            client->register_pusher(pushkey, kPusherAppId, kPusherAppName, kPusherDeviceName,
                                    gateway, kPusherLang);
        });
}

void PusherCore::unregister_(const std::string& pushkey)
{
    request_(
        [client = client_, pushkey]
        {
            client->remove_pusher(pushkey, kPusherAppId);
        });
}

void PusherCore::on_new_endpoint(const std::string& endpoint)
{
    if (!client_)
    {
        return;
    }
    auto gateway = normalize_gateway_url(endpoint);
    if (!gateway)
    {
        // Log scheme + authority only: never the path or query string.
        const auto end = endpoint.find_first_of(
            "/?#", endpoint.find("://") == std::string::npos ? 0 : endpoint.find("://") + 3);
        std::fprintf(stderr, "[up] rejected push endpoint: %.100s\n",
                     endpoint.substr(0, end).c_str());
        return;
    }
    gateway_url_ = std::move(*gateway);
    if (!pushkey_.empty() && pushkey_ != endpoint)
    {
        unregister_(pushkey_);
    }
    pushkey_ = endpoint;
    if (!enabled_)
    {
        // Notifications are off. Keep the endpoint for later, and remove what
        // an earlier run may have registered under it.
        unregister_(pushkey_);
        return;
    }
    register_();
}

void PusherCore::set_enabled(bool enabled)
{
    if (enabled_ == enabled)
    {
        return;
    }
    enabled_ = enabled;
    if (!client_)
    {
        return; // not started yet; honour the flag when begin() runs
    }
    if (enabled)
    {
        if (!gateway_url_.empty())
        {
            register_();
        }
    }
    else
    {
        // remove_pusher is idempotent on the homeserver, so calling it when
        // no pusher exists is harmless.
        if (!pushkey_.empty())
        {
            unregister_(pushkey_);
        }
    }
}

void PusherCore::remove_pusher()
{
    if (!client_ || pushkey_.empty())
    {
        return;
    }
    unregister_(pushkey_);
}

void PusherCore::on_message(std::string_view payload)
{
    if (!client_)
    {
        return;
    }
    if (auto room = extract_push_room_id(payload))
    {
        client_->hint_push_room(*room);
    }
}

} // namespace tesseract::up
