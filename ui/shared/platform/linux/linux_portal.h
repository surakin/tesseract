#pragma once
#include <cctype>
#include <cstdint>
#include <string>

namespace tesseract::linux_portal
{

// The serialised form of a GBytesIcon, for a notification's "icon".
inline constexpr const char* kBytesIconTag = "bytes";

// XDG portal notification IDs must match [a-zA-Z0-9_-]+. Matrix room IDs
// contain '!', ':' and '.' which are invalid — map them to '_'.
// Returns "_" when the result would otherwise be empty.
inline std::string sanitize_notification_id(const std::string& room_id)
{
    std::string out;
    out.reserve(room_id.size());
    for (unsigned char c : room_id)
    {
        out += (std::isalnum(c) || c == '_' || c == '-') ? static_cast<char>(c) : '_';
    }
    return out.empty() ? std::string("_") : out;
}

// Portal notification ids are chosen by us and ActionInvoked reaches every
// account's notifier, so the id names the account as well as the room.
inline std::string portal_notification_id(const std::string& account_id, const std::string& room_id)
{
    std::uint64_t hash = 1469598103934665603ULL; // FNV-1a
    for (unsigned char c : account_id)
    {
        hash = (hash ^ c) * 1099511628211ULL;
    }
    return sanitize_notification_id(room_id) + "-" + std::to_string(hash);
}

} // namespace tesseract::linux_portal
