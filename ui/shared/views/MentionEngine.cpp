#include "views/MentionEngine.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace tesseract::views
{
namespace
{

// A name character: ASCII letters, digits, '_', '-' and '.', or any byte of a
// multi-byte UTF-8 sequence, so a name in another script keeps the token going.
bool is_mention_char(char c)
{
    const auto u = static_cast<unsigned char>(c);
    return std::isalnum(u) || c == '_' || c == '-' || c == '.' || u >= 0x80;
}

bool icontains(std::string_view hay, std::string_view needle)
{
    if (needle.empty())
    {
        return true;
    }
    if (hay.size() < needle.size())
    {
        return false;
    }
    for (std::size_t i = 0; i + needle.size() <= hay.size(); ++i)
    {
        bool ok = true;
        for (std::size_t k = 0; k < needle.size(); ++k)
        {
            if (std::tolower(static_cast<unsigned char>(hay[i + k])) !=
                std::tolower(static_cast<unsigned char>(needle[k])))
            {
                ok = false;
                break;
            }
        }
        if (ok)
        {
            return true;
        }
    }
    return false;
}

// Rank: 0 = exact, 1 = starts-with, 2 = substring, 3 = no match.
int match_rank(std::string_view hay, std::string_view needle)
{
    if (needle.empty())
    {
        return 2;
    }
    auto ieq = [](char a, char b)
    {
        return std::tolower(static_cast<unsigned char>(a)) ==
               std::tolower(static_cast<unsigned char>(b));
    };
    if (hay.size() == needle.size() && std::equal(hay.begin(), hay.end(), needle.begin(), ieq))
    {
        return 0;
    }
    if (hay.size() >= needle.size() && std::equal(needle.begin(), needle.end(), hay.begin(), ieq))
    {
        return 1;
    }
    return icontains(hay, needle) ? 2 : 3;
}

// Localpart of a Matrix user id: "@name:server" -> "name".
std::string_view localpart(std::string_view user_id)
{
    std::string_view s = user_id;
    if (!s.empty() && s.front() == '@')
    {
        s.remove_prefix(1);
    }
    auto colon = s.find(':');
    if (colon != std::string_view::npos)
    {
        s = s.substr(0, colon);
    }
    return s;
}

} // namespace

std::optional<MentionMatch> MentionEngine::find_prefix(std::string_view text, int cursor)
{
    cursor = std::min(cursor, static_cast<int>(text.size()));
    if (cursor < 0)
    {
        return std::nullopt;
    }
    int pos = cursor;
    while (pos > 0 && is_mention_char(text[pos - 1]))
    {
        --pos;
    }
    if (pos == 0 || text[pos - 1] != '@')
    {
        return std::nullopt;
    }
    int at = pos - 1;
    // The '@' must start the text or follow whitespace (avoid e-mail addrs).
    if (at > 0)
    {
        char b = text[at - 1];
        if (b != ' ' && b != '\t' && b != '\n')
        {
            return std::nullopt;
        }
    }
    std::string prefix(text.substr(pos, cursor - pos));
    return MentionMatch{at, cursor, std::move(prefix)};
}

std::vector<MentionCandidate>
MentionEngine::lookup(std::string_view prefix, const std::vector<tesseract::RoomMember>& members,
                      int max_results, bool include_room)
{
    using Ranked = std::pair<int, MentionCandidate>;
    std::vector<Ranked> ranked;
    ranked.reserve(members.size());

    for (const auto& m : members)
    {
        int rn =
            std::min(match_rank(m.display_name, prefix), match_rank(localpart(m.user_id), prefix));
        if (rn >= 3)
        {
            continue;
        }
        MentionCandidate c;
        c.user_id = m.user_id;
        c.display_name = m.display_name.empty() ? m.user_id : m.display_name;
        c.avatar_url = m.avatar_url;
        ranked.emplace_back(rn, std::move(c));
    }

    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const Ranked& a, const Ranked& b)
                     {
                         return a.first < b.first;
                     });

    // @room pings everyone and the first row is preselected: offer it only for
    // a prefix of "room", and behind every name that starts with what was typed.
    const bool offer_room = include_room && (prefix.empty() || match_rank("room", prefix) < 2);
    std::size_t room_at = 0;
    if (!prefix.empty())
    {
        while (room_at < ranked.size() && ranked[room_at].first < 2)
        {
            ++room_at;
        }
    }

    std::vector<MentionCandidate> out;
    for (std::size_t i = 0; i <= ranked.size(); ++i)
    {
        if (offer_room && i == room_at && std::cmp_less(out.size(), max_results))
        {
            MentionCandidate room;
            room.display_name = "@room";
            room.is_room = true;
            out.push_back(std::move(room));
        }
        if (i == ranked.size() || std::cmp_greater_equal(out.size(), max_results))
        {
            break;
        }
        out.push_back(std::move(ranked[i].second));
    }
    return out;
}

} // namespace tesseract::views
