#include "html_spans.h"

#include "tesseract/autolink.h"
#include "tesseract/client.h"
#include "tesseract/highlight.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <string>
#include <string_view>

namespace tesseract::views
{

namespace
{

// ── UTF-8 encoding ────────────────────────────────────────────────────────

// Map a numeric character reference to a safe Unicode scalar value, following
// the HTML spec's "numeric character reference end state" sanitisation: reject
// non-scalar values so we never emit invalid UTF-8 that the text backends
// (Pango / DirectWrite / CoreText) could mishandle.
//   - NUL, surrogates (U+D800–U+DFFF) and > U+10FFFF → U+FFFD.
//   - C0 controls are disallowed except TAB/LF/CR (the spec also permits FF,
//     but mapping it to U+FFFD is harmless here) → U+FFFD.
// Everything else passes through unchanged.
uint32_t sanitize_codepoint(uint32_t cp)
{
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
    {
        return 0xFFFD;
    }
    if (cp < 0x20 && cp != 0x09 && cp != 0x0A && cp != 0x0D)
    {
        return 0xFFFD;
    }
    return cp;
}

void append_codepoint(std::string& out, uint32_t cp)
{
    cp = sanitize_codepoint(cp);
    if (cp < 0x80)
    {
        out += static_cast<char>(cp);
    }
    else if (cp < 0x800)
    {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else if (cp < 0x10000)
    {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
    else if (cp <= 0x10FFFF)
    {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

// ── Entity decoding ───────────────────────────────────────────────────────

// Decode one HTML entity starting at `p` (pointing at '&').
// Appends decoded text to `out` and advances `p` past the entity.
void decode_entity(const char*& p, const char* end, std::string& out)
{
    const char* start = p; // points at '&'
    ++p;                   // skip '&'
    if (p >= end)
    {
        out += '&';
        return;
    }

    if (*p == '#')
    {
        ++p;
        if (p >= end)
        {
            out += '&';
            p = start + 1;
            return;
        }
        uint32_t cp = 0;
        if (*p == 'x' || *p == 'X')
        {
            ++p;
            const char* hex_start = p;
            while (p < end && std::isxdigit(static_cast<unsigned char>(*p)))
            {
                if (cp <= 0x10FFFF)
                {
                    cp = cp * 16u;
                    if (std::isdigit(static_cast<unsigned char>(*p)))
                    {
                        cp += static_cast<uint32_t>(*p - '0');
                    }
                    else
                    {
                        cp += static_cast<uint32_t>(std::tolower(static_cast<unsigned char>(*p)) -
                                                    'a' + 10);
                    }
                }
                // else: keep consuming digits but stop accumulating so the
                // uint32_t can't silently wrap into a small valid codepoint.
                ++p;
            }
            if (p == hex_start)
            {
                out += '&';
                p = start + 1;
                return;
            }
        }
        else
        {
            const char* dec_start = p;
            while (p < end && std::isdigit(static_cast<unsigned char>(*p)))
            {
                if (cp <= 0x10FFFF)
                {
                    cp = cp * 10u + static_cast<uint32_t>(*p - '0');
                }
                ++p;
            }
            if (p == dec_start)
            {
                out += '&';
                p = start + 1;
                return;
            }
        }
        if (p < end && *p == ';')
        {
            ++p;
        }
        append_codepoint(out, cp);
        return;
    }

    // Named entity — scan up to ';'
    const char* name_start = p;
    while (p < end && *p != ';' && *p != '<' && *p != '&' &&
           !std::isspace(static_cast<unsigned char>(*p)))
    {
        ++p;
    }
    std::string_view ent(name_start, static_cast<std::size_t>(p - name_start));
    const bool had_semicolon = (p < end && *p == ';');
    if (had_semicolon)
    {
        ++p;
    }

    if (ent == "amp")
    {
        out += '&';
    }
    else if (ent == "lt")
    {
        out += '<';
    }
    else if (ent == "gt")
    {
        out += '>';
    }
    else if (ent == "quot")
    {
        out += '"';
    }
    else if (ent == "apos")
    {
        out += '\'';
    }
    else if (ent == "nbsp")
    {
        out += '\xc2';
        out += '\xa0';
    } // U+00A0
    // Unknown entity: emit the literal source back, preserving the original
    // terminator state. A bare '&' or '&word' with no ';' must NOT gain one
    // (e.g. "AT&T" stays "AT&T", "Tom & Jerry" stays unchanged).
    else
    {
        out += '&';
        out += std::string(ent);
        if (had_semicolon)
        {
            out += ';';
        }
    }
}

// ── Tag scanning ──────────────────────────────────────────────────────────

struct Tag
{
    std::string name;            // lower-cased tag name
    std::string href;            // non-empty only for <a href="http(s)://...">
    std::string spoiler_reason;  // value of data-mx-spoiler (may be empty)
    std::string code_lang;       // language token from class="language-X" on pre/code
    std::string img_src;         // <img src="..."> (MSC2545 inline emoticon)
    std::string img_alt;         // <img alt="..."> falling back to title="..."
    bool has_spoiler = false;    // true when data-mx-spoiler attribute present
    bool is_mx_emoticon = false; // <img data-mx-emoticon> attribute present
    bool closing = false;
    bool self_closing = false;
    int list_start = 1; // <ol start="N">, clamped; 1 when absent or unparsable
    TableAlign cell_align = TableAlign::Default; // <td>/<th> text-align
};

// Parse a horizontal alignment from a <td>/<th> `style="text-align:…"` value
// (pulldown-cmark's form) or a legacy `align="…"` attribute. Case-insensitive;
// anything other than left/center/right (e.g. `justify`) yields Default.
TableAlign parse_cell_align(std::string_view style, std::string_view align_attr)
{
    auto classify = [](std::string_view v) -> TableAlign
    {
        // Trim ASCII whitespace.
        while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front())))
        {
            v.remove_prefix(1);
        }
        while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back())))
        {
            v.remove_suffix(1);
        }
        std::string lc;
        lc.reserve(v.size());
        for (char c : v)
        {
            lc += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (lc == "left")
        {
            return TableAlign::Left;
        }
        if (lc == "center" || lc == "centre")
        {
            return TableAlign::Center;
        }
        if (lc == "right")
        {
            return TableAlign::Right;
        }
        return TableAlign::Default;
    };

    // Scan the style declarations for `text-align`.
    std::size_t i = 0;
    while (i < style.size())
    {
        const std::size_t semi = style.find(';', i);
        std::string_view decl =
            style.substr(i, semi == std::string_view::npos ? std::string_view::npos : semi - i);
        const std::size_t colon = decl.find(':');
        if (colon != std::string_view::npos)
        {
            std::string_view prop = decl.substr(0, colon);
            while (!prop.empty() && std::isspace(static_cast<unsigned char>(prop.front())))
            {
                prop.remove_prefix(1);
            }
            while (!prop.empty() && std::isspace(static_cast<unsigned char>(prop.back())))
            {
                prop.remove_suffix(1);
            }
            std::string prop_lc;
            for (char c : prop)
            {
                prop_lc += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
            if (prop_lc == "text-align")
            {
                TableAlign a = classify(decl.substr(colon + 1));
                if (a != TableAlign::Default)
                {
                    return a;
                }
            }
        }
        if (semi == std::string_view::npos)
        {
            break;
        }
        i = semi + 1;
    }

    return classify(align_attr);
}

// Extract the language token from a class attribute value, e.g.
// "language-rust" or "lang-py hljs" → "rust"/"py". The class may carry several
// space-separated tokens. The result is lower-cased and restricted to a safe
// charset so it is never interpreted as markup downstream.
std::string lang_from_class(std::string_view cls)
{
    std::size_t i = 0;
    while (i < cls.size())
    {
        while (i < cls.size() && std::isspace(static_cast<unsigned char>(cls[i])))
        {
            ++i;
        }
        std::size_t j = i;
        while (j < cls.size() && !std::isspace(static_cast<unsigned char>(cls[j])))
        {
            ++j;
        }
        std::string_view tok = cls.substr(i, j - i);
        std::string_view prefix;
        if (tok.starts_with("language-"))
        {
            prefix = "language-";
        }
        else if (tok.starts_with("lang-"))
        {
            prefix = "lang-";
        }
        if (!prefix.empty())
        {
            std::string out;
            for (char c : tok.substr(prefix.size()))
            {
                unsigned char uc = static_cast<unsigned char>(c);
                if (std::isalnum(uc) || c == '+' || c == '#' || c == '.' || c == '-' || c == '_')
                {
                    out += static_cast<char>(std::tolower(uc));
                }
            }
            return out;
        }
        i = j;
    }
    return {};
}

static std::string decode_entities(std::string_view s)
{
    std::string out;
    const char* p = s.data();
    const char* end = p + s.size();
    while (p < end)
    {
        if (*p == '&')
        {
            decode_entity(p, end, out);
        }
        else
        {
            out += *p++;
        }
    }
    return out;
}

// Scan [p, end) for the attribute named `target` (case-insensitive).
// Returns the attribute value when found (empty string for boolean attributes
// with no value), or std::nullopt when the attribute is absent entirely.
std::optional<std::string> extract_attr(const char* p, const char* end, const char* target)
{
    const std::size_t tlen = std::strlen(target);
    while (p < end)
    {
        // Skip whitespace between attributes.
        while (p < end && std::isspace(static_cast<unsigned char>(*p)))
        {
            ++p;
        }
        if (p >= end || *p == '>' || *p == '/')
        {
            break;
        }

        // Read attribute name.
        const char* name_start = p;
        while (p < end && *p != '=' && *p != '>' && *p != '/' &&
               !std::isspace(static_cast<unsigned char>(*p)))
        {
            ++p;
        }
        const std::size_t name_len = static_cast<std::size_t>(p - name_start);

        // Skip optional whitespace + '='.
        while (p < end && std::isspace(static_cast<unsigned char>(*p)))
        {
            ++p;
        }
        bool has_value = (p < end && *p == '=');
        if (has_value)
        {
            ++p; // skip '='
            while (p < end && std::isspace(static_cast<unsigned char>(*p)))
            {
                ++p;
            }
        }

        // Read (quoted) value.
        std::string value;
        if (has_value && p < end && (*p == '"' || *p == '\''))
        {
            char qch = *p++;
            while (p < end && *p != qch)
            {
                value += *p++;
            }
            if (p < end)
            {
                ++p; // closing quote
            }
        }
        else if (has_value)
        {
            // Unquoted value.
            while (p < end && !std::isspace(static_cast<unsigned char>(*p)) && *p != '>' &&
                   *p != '/')
            {
                value += *p++;
            }
        }

        // Case-insensitive name comparison.
        if (name_len == tlen)
        {
            bool match = true;
            for (std::size_t i = 0; i < tlen && match; ++i)
            {
                match = (std::tolower(static_cast<unsigned char>(name_start[i])) ==
                         static_cast<unsigned char>(target[i]));
            }
            if (match)
            {
                return decode_entities(value);
            }
        }
    }
    return std::nullopt;
}

// Parse one tag starting at `p` (pointing at '<'). Advances `p` past '>'.
Tag parse_tag(const char*& p, const char* end)
{
    Tag t{};
    ++p; // skip '<'
    if (p < end && *p == '/')
    {
        t.closing = true;
        ++p;
    }
    if (p < end && *p == '!')
    {
        // An HTML comment ends at "-->", not the first '>': a '>' inside the
        // comment (e.g. within a quoted attribute) must not terminate it early
        // and leak the tail as visible text. DOCTYPE / other "<!…>"
        // declarations have no such body and end at the first '>'.
        if (end - p >= 3 && p[1] == '-' && p[2] == '-')
        {
            p += 3; // skip "!--"
            while (p < end)
            {
                if (end - p >= 3 && p[0] == '-' && p[1] == '-' && p[2] == '>')
                {
                    p += 3;
                    break;
                }
                ++p;
            }
        }
        else
        {
            while (p < end && *p != '>')
            {
                ++p;
            }
            if (p < end)
            {
                ++p;
            }
        }
        return t;
    }

    while (p < end && (std::isalnum(static_cast<unsigned char>(*p)) || *p == '-'))
    {
        t.name += static_cast<char>(std::tolower(static_cast<unsigned char>(*p++)));
    }

    // Record attribute start for href extraction on <a> tags.
    const char* attr_start = p;

    // Skip attributes, detect '/>' self-close.
    bool in_quote = false;
    char quote_ch = 0;
    while (p < end)
    {
        char c = *p++;
        if (in_quote)
        {
            if (c == quote_ch)
            {
                in_quote = false;
            }
        }
        else if (c == '"' || c == '\'')
        {
            in_quote = true;
            quote_ch = c;
        }
        else if (c == '/' && p < end && *p == '>')
        {
            t.self_closing = true;
        }
        else if (c == '>')
        {
            break;
        }
    }

    const char* attr_end = p - 1; // points just before '>'

    // For opening <a> tags extract the href attribute.
    if (t.name == "a" && !t.closing)
    {
        auto href = extract_attr(attr_start, attr_end, "href");
        if (href && (href->starts_with("http://") || href->starts_with("https://")))
        {
            t.href = std::move(*href);
        }
    }

    // For opening <ol> tags read the start attribute (MSC4313). Follows HTML's
    // "rules for parsing integers": leading whitespace, optional sign, digits,
    // trailing junk ignored. HTML allows 0 and negative values.
    if (t.name == "ol" && !t.closing)
    {
        if (auto start = extract_attr(attr_start, attr_end, "start"))
        {
            std::string_view v = *start;
            while (!v.empty() && std::isspace(static_cast<unsigned char>(v.front())))
            {
                v.remove_prefix(1);
            }
            if (!v.empty() && v.front() == '+')
            {
                v.remove_prefix(1);
            }
            long long n = 0;
            const char* b = v.data();
            const char* e = v.data() + v.size();
            auto r = std::from_chars(b, e, n);
            if (r.ec == std::errc{} && r.ptr != b)
            {
                t.list_start =
                    static_cast<int>(std::clamp<long long>(n, -1'000'000'000LL, 1'000'000'000LL));
            }
            else if (r.ec == std::errc::result_out_of_range)
            {
                // Digits too large for long long: saturate by sign.
                t.list_start = *b == '-' ? -1'000'000'000 : 1'000'000'000;
            }
        }
    }

    // For opening <span> tags detect data-mx-spoiler (MSC2010).
    if (t.name == "span" && !t.closing)
    {
        auto v = extract_attr(attr_start, attr_end, "data-mx-spoiler");
        if (v.has_value())
        {
            t.has_spoiler = true;
            // Every span under the spoiler carries a copy of the reason.
            constexpr std::size_t kMaxReason = 256;
            std::size_t n = std::min(v->size(), kMaxReason);
            while (n > 0 && n < v->size() && (static_cast<unsigned char>((*v)[n]) & 0xC0) == 0x80)
            {
                --n; // don't cut a UTF-8 character in half
            }
            v->resize(n);
            t.spoiler_reason = std::move(*v);
        }
    }

    // For opening <pre>/<code> tags read the highlight language from
    // class="language-X" (the Matrix convention is on the inner <code>).
    if ((t.name == "pre" || t.name == "code") && !t.closing)
    {
        auto cls = extract_attr(attr_start, attr_end, "class");
        if (cls.has_value())
        {
            t.code_lang = lang_from_class(*cls);
        }
    }

    // <img data-mx-emoticon src="mxc://..." alt=":shortcode:" title="..."> —
    // MSC2545 inline custom emoticon. A void element: never has a closing
    // tag, whether written self-closed ("<img .../>") or bare ("<img ...>").
    if (t.name == "img" && !t.closing)
    {
        t.is_mx_emoticon = extract_attr(attr_start, attr_end, "data-mx-emoticon").has_value();
        if (auto src = extract_attr(attr_start, attr_end, "src"))
        {
            t.img_src = std::move(*src);
        }
        auto alt = extract_attr(attr_start, attr_end, "alt");
        if (!alt || alt->empty())
        {
            alt = extract_attr(attr_start, attr_end, "title");
        }
        if (alt)
        {
            t.img_alt = std::move(*alt);
        }
    }

    // For opening <td>/<th> tags read column alignment from
    // style="text-align:…" (pulldown-cmark / the SDK sanitizer's canonical
    // form) or a legacy align="…" attribute.
    if ((t.name == "td" || t.name == "th") && !t.closing)
    {
        const std::string style =
            extract_attr(attr_start, attr_end, "style").value_or(std::string{});
        const std::string align =
            extract_attr(attr_start, attr_end, "align").value_or(std::string{});
        t.cell_align = parse_cell_align(style, align);
    }

    return t;
}

// ── Formatting state ──────────────────────────────────────────────────────

struct FmtState
{
    std::string url;
    std::string spoiler_reason;
    bool spoiler = false;
    bool bold = false;
    bool semibold = false;
    bool italic = false;
    bool code = false;
    bool strikethrough = false;
    bool is_mention = false;
    tk::PillKind pill_kind = tk::PillKind::Generic;
};

// The literal "https://matrix.to/#/@room" link isn't valid per MSC2312 (no
// server part) — canonical `@room` mentions arrive as plain text, handled
// by split_room_mentions() below — but some senders still emit it as a
// link. Shared by pill_kind_for_link() (classification) and both `<a>`
// tag-handling call sites (which additionally clear the span's `url` for
// this case, matching split_room_mentions' plain-text treatment: there's no
// real navigation target, and it lets the Matrix-agnostic tk layer's
// "pill_kind==Room && url.empty()" rule apply uniformly to both spellings
// of a room self-mention — see MessageListView::paint_span_images).
bool is_room_mention_sentinel_href(const std::string& href)
{
    return href == "https://matrix.to/#/@room" || href == "http://matrix.to/#/@room";
}

// Maps a matrix.to/matrix: link to the pill kind it should render as, or
// tk::PillKind::Generic when the URL isn't a recognized Matrix permalink at
// all (an ordinary http(s) link stays a plain, non-pill link). Backed by the
// same parser ShellBase::open_matrix_link() uses for click dispatch, so
// "what renders as a pill" and "what's clickable as a Matrix link" never
// drift apart.
tk::PillKind pill_kind_for_link(const std::string& url)
{
    // parse_matrix_link() correctly rejects the @room sentinel as
    // Kind::Unknown (see is_room_mention_sentinel_href's comment); special-
    // case it to match the plain-text heuristic rather than silently
    // dropping back to a plain, non-pill link.
    if (is_room_mention_sentinel_href(url))
    {
        return tk::PillKind::Room;
    }

    using Kind = tesseract::Client::MatrixLink::Kind;
    switch (tesseract::Client::parse_matrix_link(url).kind)
    {
    case Kind::User:
        return tk::PillKind::User;
    case Kind::Room:
    case Kind::RoomAlias:
        return tk::PillKind::Room;
    case Kind::Event:
        return tk::PillKind::Event;
    default:
        return tk::PillKind::Generic;
    }
}

// A pill's rounded shape already conveys "this is a mention" — a leading '@'
// in the label is redundant now (and inconsistent with how the composer's
// own freshly-typed pills read). Only strips a literal leading '@'; anchor
// text a sender chose without one (the common case for user mentions) is
// untouched. Applied to the *displayed* label only — outgoing messages this
// client sends still spell the conventional "@room" in the wire HTML
// (client/src/mentions.cpp), so other clients see the usual text.
std::string strip_leading_at(std::string s)
{
    if (!s.empty() && s.front() == '@')
    {
        s.erase(0, 1);
    }
    return s;
}

} // namespace

// Bare http(s):// and matrix: URLs in HTML text nodes (senders such as Element
// leave them unwrapped in formatted_body). Only plain text runs are split;
// existing links, code, pills and images are left alone.
std::vector<tk::TextSpan> pillify_matrix_links(std::vector<tk::TextSpan> spans, bool dark)
{
    for (auto& sp : spans)
    {
        if (sp.url.empty() || sp.is_mention || sp.is_image || sp.code || sp.text.empty())
        {
            continue;
        }
        const tk::PillKind kind = pill_kind_for_link(sp.url);
        if (kind == tk::PillKind::Generic)
        {
            continue;
        }
        // Same shape as an <a> mention: an is_image leaf whose label (the URL
        // text; MessageListView relabels it with the real target's name).
        sp.is_mention = true;
        sp.pill_kind = kind;
        sp.is_image = true;
        sp.image_alt = strip_leading_at(sp.text);
        sp.text.clear();
        sp.has_color = true;
        sp.color = dark ? tk::Color{0xA8, 0xC5, 0xFF, 0xFF} : tk::Color{0x1B, 0x4A, 0xC2, 0xFF};
        sp.has_background = true;
        sp.background =
            dark ? tk::Color{0x2E, 0x3B, 0x5E, 0xFF} : tk::Color{0xDB, 0xE5, 0xFF, 0xFF};
        if (is_room_mention_sentinel_href(sp.url))
        {
            sp.url.clear();
        }
    }
    return spans;
}

static std::vector<tk::TextSpan> linkify_bare_urls(std::vector<tk::TextSpan> spans, bool dark)
{
    std::vector<tk::TextSpan> out;
    out.reserve(spans.size());
    for (auto& sp : spans)
    {
        if (!sp.url.empty() || sp.code || sp.is_image || sp.is_mention || sp.text.empty())
        {
            out.push_back(std::move(sp));
            continue;
        }
        const auto found = tesseract::find_url_spans(sp.text);
        if (found.empty())
        {
            out.push_back(std::move(sp));
            continue;
        }
        // Taken out of the span so copying it below doesn't give every piece a
        // buffer the size of the whole text.
        const std::string text = std::exchange(sp.text, std::string{});
        auto piece = [&](std::size_t from, std::size_t to, const std::string& url)
        {
            tk::TextSpan n = sp;
            n.text = text.substr(from, to - from);
            n.url = url;
            out.push_back(std::move(n));
        };
        std::size_t pos = 0;
        for (const auto& us : found)
        {
            if (us.start > pos)
            {
                piece(pos, us.start, {});
            }
            piece(us.start, us.end, us.url);
            pos = us.end;
        }
        if (pos < text.size())
        {
            piece(pos, text.size(), {});
        }
    }
    return pillify_matrix_links(std::move(out), dark);
}

// Each span costs layout work, so everything past the limit becomes one plain
// run. It stays hidden if any of it was a spoiler.
static void cap_spans(std::vector<tk::TextSpan>& spans)
{
    constexpr std::size_t kMaxSpans = 1000;
    if (spans.size() <= kMaxSpans)
    {
        return;
    }
    tk::TextSpan tail;
    for (std::size_t i = kMaxSpans - 1; i < spans.size(); ++i)
    {
        const tk::TextSpan& sp = spans[i];
        tail.spoiler |= sp.spoiler;
        if (!sp.is_image)
        {
            tail.text += sp.text;
        }
        else if (!sp.image_alt.empty())
        {
            tail.text += sp.image_alt;
        }
    }
    spans.resize(kMaxSpans - 1);
    spans.push_back(std::move(tail));
}

// Split plain (non-link, non-code) spans on a word-bounded literal "@room"
// token, flagging that token as a mention pill. `@room` mentions arrive as
// plain text (per spec — the SDK rewrites the sentinel anchor to text and sets
// m.mentions.room), so there is no link to key off; this is a heuristic.
// Declared in html_spans.h — also called directly on plain (non-HTML)
// m.body spans by MessageListView, so a plain m.text @room mention (no
// formatted_body) still renders as a pill.
std::vector<tk::TextSpan> split_room_mentions(std::vector<tk::TextSpan> spans, bool dark)
{
    auto is_word = [](unsigned char ch)
    {
        return std::isalnum(ch) != 0 || ch == '_';
    };
    std::vector<tk::TextSpan> out;
    out.reserve(spans.size());
    for (auto& sp : spans)
    {
        if (sp.is_mention || sp.code || !sp.url.empty() ||
            sp.text.find("@room") == std::string::npos)
        {
            out.push_back(std::move(sp));
            continue;
        }
        const std::string t = std::exchange(sp.text, std::string{}); // as above
        std::size_t i = 0;
        std::size_t emitted = 0;
        while (true)
        {
            std::size_t pos = t.find("@room", i);
            if (pos == std::string::npos)
            {
                break;
            }
            std::size_t after = pos + 5;
            bool left_ok = (pos == 0) || !is_word(static_cast<unsigned char>(t[pos - 1]));
            bool right_ok = (after >= t.size()) || !is_word(static_cast<unsigned char>(t[after]));
            if (left_ok && right_ok)
            {
                if (pos > emitted)
                {
                    tk::TextSpan pre = sp;
                    pre.text = t.substr(emitted, pos - emitted);
                    out.push_back(std::move(pre));
                }
                // Emitted as an is_image leaf (empty text, filled with the
                // U+FFFC placeholder by substitute_image_placeholders, exactly
                // like an MSC2545 custom emoticon) rather than colored text —
                // MessageListView paints the whole pill (background + label,
                // and an avatar for User kind) as one rasterized bitmap via
                // tk::render_pill_bitmap, the same renderer the composer uses,
                // so a pill looks identical everywhere instead of merely
                // sharing constants between two separate drawing paths.
                tk::TextSpan m = sp;
                m.text.clear();
                m.url.clear();
                m.is_mention = true;
                m.pill_kind = tk::PillKind::Room;
                m.is_image = true;
                m.image_alt = "room"; // the pill shape conveys "mention", not the '@'
                m.has_color = true;
                m.color =
                    dark ? tk::Color{0xA8, 0xC5, 0xFF, 0xFF} : tk::Color{0x1B, 0x4A, 0xC2, 0xFF};
                m.has_background = true;
                m.background =
                    dark ? tk::Color{0x2E, 0x3B, 0x5E, 0xFF} : tk::Color{0xDB, 0xE5, 0xFF, 0xFF};
                out.push_back(std::move(m));
                emitted = after;
                i = after;
            }
            else
            {
                i = pos + 1;
            }
        }
        if (emitted < t.size())
        {
            tk::TextSpan rest = sp;
            rest.text = t.substr(emitted);
            out.push_back(std::move(rest));
        }
    }
    cap_spans(out);
    return out;
}

// Whether a block being built already shows something.
bool has_visible_content(const std::vector<tk::TextSpan>& spans, std::string_view pending)
{
    constexpr std::string_view kBlank = " \t\r\n";
    if (pending.find_first_not_of(kBlank) != std::string_view::npos)
    {
        return true;
    }
    return std::any_of(spans.begin(), spans.end(),
                       [](const tk::TextSpan& s)
                       {
                           return s.is_image ||
                                  s.text.find_first_not_of(" \t\r\n") != std::string::npos;
                       });
}

bool is_line_tag(std::string_view name)
{
    return name == "div" || name == "details" || name == "summary";
}

// ── Main parser ───────────────────────────────────────────────────────────

std::vector<tk::TextSpan> html_to_spans(std::string_view html, bool dark)
{
    std::vector<tk::TextSpan> spans;
    if (html.empty())
    {
        return spans;
    }

    const char* p = html.data();
    const char* end = p + html.size();

    // Formatting stack: bottom entry = no formatting. Capped so a hostile
    // body of deeply nested tags (<b><b><b>… ×100k) can't grow it without
    // bound and exhaust the heap; past the cap, opening tags are flattened
    // (no formatting change) rather than pushed.
    constexpr std::size_t kMaxTagDepth = 64;
    std::vector<FmtState> stack;
    stack.push_back(FmtState{});

    // Number of opening tags that were *flattened* (not pushed) because the
    // depth cap was already reached. Their matching close tags must be
    // absorbed here rather than popping a legitimate outer frame — otherwise
    // text after an over-deep section would render with the wrong styling.
    std::size_t dropped_opens = 0;

    std::string cur_text;
    bool first_block = true;
    // Set right after a forced line break (a <br> or a <p> boundary) is
    // appended to cur_text; cleared on the next real character. Lets the
    // whitespace-collapse branch below drop collapsible whitespace at the
    // start of a new line instead of turning it into a stray leading space.
    bool just_broke_line = false;

    // Flush accumulated text as a span under the current formatting state.
    auto flush = [&]()
    {
        if (cur_text.empty())
        {
            return;
        }
        const FmtState& s = stack.back();
        if (!spans.empty())
        {
            tk::TextSpan& prev = spans.back();
            // Never append text into an image span — it's a leaf run with
            // no text content of its own, not a compatible formatting run
            // to merge with, even when the surrounding formatting matches.
            if (!prev.is_image && prev.url == s.url && prev.spoiler == s.spoiler &&
                prev.spoiler_reason == s.spoiler_reason && prev.bold == s.bold &&
                prev.semibold == s.semibold && prev.italic == s.italic && prev.code == s.code &&
                prev.strikethrough == s.strikethrough && prev.is_mention == s.is_mention &&
                prev.pill_kind == s.pill_kind)
            {
                prev.text += cur_text;
                cur_text.clear();
                return;
            }
        }
        tk::TextSpan sp;
        sp.url = s.url;
        sp.spoiler = s.spoiler;
        sp.spoiler_reason = s.spoiler_reason;
        sp.bold = s.bold;
        sp.semibold = s.semibold;
        sp.italic = s.italic;
        sp.code = s.code;
        sp.strikethrough = s.strikethrough;
        if (s.is_mention)
        {
            // Emitted as an is_image leaf (empty text, filled with the
            // U+FFFC placeholder by substitute_image_placeholders, exactly
            // like an MSC2545 custom emoticon) rather than colored text —
            // MessageListView paints the whole pill (background + label,
            // and an avatar for User kind) as one rasterized bitmap via
            // tk::render_pill_bitmap, the same renderer the composer uses,
            // so a pill looks identical everywhere. `cur_text` (the sender's
            // original anchor text, e.g. "Alice") moves to image_alt — the
            // same field that already carries plain-text/clipboard fallback
            // text for custom emoticons.
            sp.is_mention = true;
            sp.pill_kind = s.pill_kind;
            sp.is_image = true;
            sp.image_alt = strip_leading_at(cur_text);
            sp.has_color = true;
            sp.color = dark ? tk::Color{0xA8, 0xC5, 0xFF, 0xFF} : tk::Color{0x1B, 0x4A, 0xC2, 0xFF};
            sp.has_background = true;
            sp.background =
                dark ? tk::Color{0x2E, 0x3B, 0x5E, 0xFF} : tk::Color{0xDB, 0xE5, 0xFF, 0xFF};
        }
        else
        {
            sp.text = cur_text;
        }
        spans.push_back(std::move(sp));
        cur_text.clear();
    };

    // Code-block capture: between <pre> and </pre> we collect the raw (entity-
    // decoded) source text and, if a language is known, run it through the
    // syntax highlighter to emit per-token colored spans. Unknown/empty
    // language → a single uncolored monospace span (the legacy behaviour).
    bool in_code_block = false;
    std::string code_buf;
    std::string code_lang;

    auto emit_code_block = [&]()
    {
        std::vector<tesseract::HighlightSpan> hl;
        if (!code_lang.empty())
        {
            hl = tesseract::highlight_code(code_buf, code_lang, dark);
        }
        if (hl.empty())
        {
            tk::TextSpan sp;
            sp.text = code_buf;
            sp.code = true;
            sp.code_block = true;
            spans.push_back(std::move(sp));
        }
        else
        {
            for (auto& h : hl)
            {
                tk::TextSpan sp;
                sp.text = std::move(h.text);
                sp.code = true;
                sp.code_block = true;
                sp.has_color = true;
                sp.color = tk::Color{h.r, h.g, h.b, 255};
                spans.push_back(std::move(sp));
            }
        }
        code_buf.clear();
        code_lang.clear();
    };

    while (p < end)
    {
        if (in_code_block)
        {
            if (*p == '<')
            {
                Tag tag = parse_tag(p, end);
                if (tag.closing && tag.name == "pre")
                {
                    emit_code_block();
                    in_code_block = false;
                }
                else if (!tag.closing && tag.name == "code" && code_lang.empty())
                {
                    // Language carried on the inner <code class="language-X">.
                    code_lang = tag.code_lang;
                }
                // Any other tag inside a code block is ignored.
                continue;
            }
            if (*p == '&')
            {
                decode_entity(p, end, code_buf);
                continue;
            }
            code_buf += *p++;
            continue;
        }

        if (*p == '<')
        {
            Tag tag = parse_tag(p, end);
            if (tag.name.empty())
            {
                continue;
            }

            // <img> is a void element — never has a closing tag, whether
            // self-closed or bare — so it must be handled before the
            // opening/self-closing/closing dispatch below: a bare (non-self-
            // closed) <img> would otherwise fall into the generic "opening
            // tag" branch and get pushed onto the formatting stack expecting
            // a </img> that never arrives, silently corrupting later tag
            // nesting. Only a recognised MSC2545 emoticon with a valid mxc:
            // source becomes an image span; anything else (a plain <img>, or
            // one with an unsafe/missing src) falls back to its alt text so
            // no untrusted image source is ever rendered.
            if (!tag.closing && tag.name == "img")
            {
                if (tag.is_mx_emoticon && tag.img_src.starts_with("mxc://"))
                {
                    flush();
                    tk::TextSpan sp;
                    sp.is_image = true;
                    sp.image_mxc = tag.img_src;
                    sp.image_alt = tag.img_alt;
                    sp.spoiler = stack.back().spoiler;
                    sp.spoiler_reason = stack.back().spoiler_reason;
                    spans.push_back(std::move(sp));
                }
                else if (!tag.img_alt.empty())
                {
                    cur_text += tag.img_alt;
                }
                continue;
            }

            // <br> is also a void element — same reasoning as <img> above.
            // Real-world formatted_body has usually been round-tripped
            // through an HTML5 sanitizer (matrix-sdk-ui's Timeline sanitizer,
            // or sdk/src/html_sanitize.rs's re-sanitization pass) by the time
            // it reaches here, which re-serializes self-closed `<br />` as
            // bare `<br>` — without this check, a bare <br> falls into the
            // generic "opening tag" branch below (since !closing && !self_
            // closing is true for it) and never emits the line break at all;
            // it just pushes a redundant formatting frame that no </br> ever
            // pops. Handling both forms here, before that dispatch, is what
            // makes <br>-separated lines actually render as multiple lines.
            if (is_line_tag(tag.name))
            {
                flush();
                if (!spans.empty() && !spans.back().text.ends_with('\n'))
                {
                    cur_text += '\n';
                    just_broke_line = true;
                }
                continue;
            }

            if (!tag.closing && (tag.name == "br" || tag.name == "hr"))
            {
                flush();
                cur_text += '\n';
                just_broke_line = true;
                continue;
            }

            if (!tag.closing && !tag.self_closing)
            {
                // Opening tag — compute new formatting state.
                FmtState ns = stack.back();
                if (tag.name == "b" || tag.name == "strong")
                {
                    ns.bold = true;
                }
                else if (tag.name == "i" || tag.name == "em")
                {
                    ns.italic = true;
                }
                else if (tag.name == "code")
                {
                    ns.code = true;
                }
                else if (tag.name == "pre")
                {
                    // Enter code-block capture instead of pushing a formatting
                    // frame; the matching </pre> emits the (highlighted) span(s).
                    flush();
                    in_code_block = true;
                    code_buf.clear();
                    code_lang = tag.code_lang; // inner <code> may set it later
                    continue;
                }
                else if (tag.name == "del" || tag.name == "s" || tag.name == "strike")
                {
                    ns.strikethrough = true;
                }
                else if (tag.name == "a" && !tag.href.empty())
                {
                    ns.url = tag.href;
                    ns.pill_kind = pill_kind_for_link(tag.href);
                    if (ns.pill_kind != tk::PillKind::Generic)
                    {
                        ns.is_mention = true;
                    }
                    if (is_room_mention_sentinel_href(tag.href))
                    {
                        ns.url.clear();
                    }
                }
                else if (tag.name == "span" && tag.has_spoiler)
                {
                    ns.spoiler = true;
                    ns.spoiler_reason = tag.spoiler_reason;
                }
                else if (tag.name == "p")
                {
                    // Paragraph separator — blank line between paras.
                    if (!first_block || has_visible_content(spans, cur_text))
                    {
                        flush();
                        cur_text += '\n';
                        just_broke_line = true;
                    }
                    first_block = false;
                    if (stack.size() < kMaxTagDepth)
                    {
                        stack.push_back(ns);
                    }
                    else
                    {
                        ++dropped_opens;
                    }
                    continue;
                }
                // All other opening tags (u, span, h1-h6, li, …): preserve
                // text content without changing formatting.
                flush();
                if (stack.size() < kMaxTagDepth)
                {
                    stack.push_back(ns);
                }
                else
                {
                    ++dropped_opens;
                }
            }
            else if (tag.self_closing || tag.name == "br")
            {
                flush();
                cur_text += '\n';
                just_broke_line = true;
            }
            else
            {
                // Closing tag.
                if (tag.name == "p")
                {
                    flush();
                    cur_text += '\n';
                    just_broke_line = true;
                    flush();
                }
                else
                {
                    flush();
                }
                // Absorb a flattened (dropped) open before touching the real
                // stack, so the close of an over-deep tag can't pop a
                // legitimate outer formatting frame.
                if (dropped_opens > 0)
                {
                    --dropped_opens;
                }
                else if (stack.size() > 1)
                {
                    stack.pop_back();
                }
            }
        }
        else if (*p == '&')
        {
            just_broke_line = false;
            decode_entity(p, end, cur_text);
        }
        else
        {
            const char c = *p++;
            if (!stack.back().code && (c == ' ' || c == '\t' || c == '\r' || c == '\n'))
            {
                // Collapse HTML whitespace (CSS white-space:normal): any run of
                // whitespace in a text node becomes at most one space — unless
                // we just emitted a forced line break (just_broke_line), in
                // which case collapsible whitespace at the start of the new
                // line vanishes entirely instead of becoming a stray leading
                // space. Browsers do this too — it's why the same
                // pretty-printed "<br />\n" markdown->HTML output renders
                // cleanly in Element but was gaining a leading space per line
                // here.
                if (!just_broke_line && (cur_text.empty() || cur_text.back() != ' '))
                {
                    cur_text += ' ';
                }
            }
            else
            {
                just_broke_line = false;
                cur_text += c;
            }
        }
    }

    // Emit a code block left open by malformed HTML (missing </pre>).
    if (in_code_block)
    {
        emit_code_block();
    }

    flush();

    // Trim trailing newlines from the last span. An image span legitimately
    // has empty text (it carries no text content of its own) — never drop
    // it here, only text spans left empty by trailing-newline trimming.
    if (!spans.empty() && !spans.back().is_image)
    {
        std::string& t = spans.back().text;
        while (!t.empty() && t.back() == '\n')
        {
            t.pop_back();
        }
        if (t.empty())
        {
            spans.pop_back();
        }
    }

    return split_room_mentions(linkify_bare_urls(std::move(spans), dark), dark);
}

// ── URL extraction helpers ────────────────────────────────────────────────

// matrix.to permalinks (https://matrix.to/#/@user:s, #!room:s, $event, etc.)
// are Matrix entity references, not web pages — skip them for URL preview.
static bool is_matrix_to_url(const std::string& url)
{
    for (const std::string_view base : {"https://matrix.to", "http://matrix.to"})
    {
        if (url.starts_with(base) &&
            (url.size() == base.size() || url[base.size()] == '/' || url[base.size()] == '#'))
        {
            return true;
        }
    }
    return false;
}

// Decode every HTML entity in `s` (attribute values reach us undecoded).

// Compare form of a URL for "is the link text the URL itself": no scheme, no
// trailing slash, surrounding whitespace trimmed.
static std::string_view url_compare_form(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
    {
        s.remove_prefix(1);
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
    {
        s.remove_suffix(1);
    }
    for (std::string_view scheme : {"https://", "http://"})
    {
        if (s.starts_with(scheme))
        {
            s.remove_prefix(scheme.size());
            break;
        }
    }
    while (!s.empty() && s.back() == '/')
    {
        s.remove_suffix(1);
    }
    return s;
}

// Walk the HTML for the first <a href="http(s)://..."> whose visible text is
// the URL itself (an autolinked bare URL), skipping matrix.to permalinks and
// links inside <pre>/<code> (a URL shown as code was not meant as a link to
// preview; Tesseract's own renderer never emits one, another client could).
// The href of every link with other text (Markdown `[text](url)`) is added to
// `embedded`: the author chose to hide that URL, so it gets no preview.
static std::string first_bare_url_from_html(std::string_view html,
                                            std::vector<std::string>& embedded)
{
    const char* p = html.data();
    const char* end = p + html.size();
    int code_depth = 0;
    std::string href; // href of the <a> being read; empty outside one
    std::string text; // its visible text so far
    while (p < end)
    {
        if (*p == '<')
        {
            Tag tag = parse_tag(p, end);
            if (tag.name == "pre" || tag.name == "code")
            {
                if (tag.closing)
                {
                    if (code_depth > 0)
                    {
                        --code_depth;
                    }
                }
                else
                {
                    ++code_depth;
                }
                continue;
            }
            if (tag.name != "a")
            {
                continue;
            }
            if (!tag.closing)
            {
                href.clear();
                text.clear();
                if (code_depth == 0 && !tag.href.empty() && !is_matrix_to_url(tag.href))
                {
                    href = tag.href;
                }
            }
            else if (!href.empty())
            {
                if (url_compare_form(text) == url_compare_form(href))
                {
                    return href;
                }
                embedded.push_back(std::move(href));
                href.clear();
            }
        }
        else if (!href.empty() && *p == '&')
        {
            decode_entity(p, end, text);
        }
        else
        {
            if (!href.empty())
            {
                text += *p;
            }
            ++p;
        }
    }
    return {};
}

std::string first_preview_url(std::string_view html, std::string_view body)
{
    std::vector<std::string> embedded;
    // With spoilers only a link outside them gets a card, and the plain body
    // (which repeats the hidden ones) is not consulted.
    if (html.find("data-mx-spoiler") != std::string_view::npos)
    {
        for (const auto& sp : html_to_spans(html, false))
        {
            if (sp.spoiler)
            {
                continue;
            }
            for (const auto& found :
                 tesseract::find_preview_url_spans(sp.url.empty() ? sp.text : sp.url))
            {
                if (!is_matrix_to_url(found.url))
                {
                    return found.url;
                }
            }
        }
        return {};
    }
    if (!html.empty())
    {
        std::string url = first_bare_url_from_html(html, embedded);
        if (!url.empty())
        {
            return url;
        }
    }
    // The plain body still carries embedded links' URLs (`[text](url)`, or a
    // `text (url)` fallback), so those are skipped here too.
    for (const auto& s : tesseract::find_preview_url_spans(body))
    {
        if (is_matrix_to_url(s.url))
        {
            continue;
        }
        if (std::find(embedded.begin(), embedded.end(), s.url) != embedded.end())
        {
            continue;
        }
        return s.url;
    }
    return {};
}

void merge_spoiler_runs(std::vector<tk::TextSpan>& spans)
{
    const auto end =
        std::unique(spans.begin(), spans.end(),
                    [](const tk::TextSpan& a, const tk::TextSpan& b)
                    {
                        return a.spoiler && b.spoiler && a.spoiler_reason == b.spoiler_reason;
                    });
    spans.erase(end, spans.end());
}

std::vector<tk::TextSpan> autolink_plain_to_spans(std::string_view text)
{
    auto url_spans = tesseract::find_url_spans(text);
    if (url_spans.empty())
    {
        return {};
    }

    std::vector<tk::TextSpan> spans;
    std::size_t pos = 0;
    for (const auto& us : url_spans)
    {
        if (us.start > pos)
        {
            tk::TextSpan s;
            s.text = std::string(text.substr(pos, us.start - pos));
            spans.push_back(std::move(s));
        }
        tk::TextSpan link;
        link.text = std::string(text.substr(us.start, us.end - us.start));
        link.url = us.url;
        spans.push_back(std::move(link));
        pos = us.end;
    }
    if (pos < text.size())
    {
        tk::TextSpan s;
        s.text = std::string(text.substr(pos));
        spans.push_back(std::move(s));
    }
    return spans;
}

// ── Block-level parser ───────────────────────────────────────────────────────
//
// Parses a Matrix HTML formatted_body into a vector of BodyBlocks.  Each
// block-level element (heading, list item, blockquote, table row, paragraph)
// becomes its own BodyBlock; inline formatting within each block works
// identically to html_to_spans().

// Drops leading spans that are only spaces and trims the spaces off the first
// remaining one, so every text-layout backend shares the same byte offsets
// (Qt's HTML parser strips block-start spaces; Pango/CoreText/D2D do not). An
// image span carries no text of its own and is never dropped. The blank spans
// are erased in one go: erasing them one at a time is quadratic in their count.
static void trim_leading_blank_spans(std::vector<tk::TextSpan>& spans)
{
    std::size_t drop = 0;
    while (drop < spans.size() && !spans[drop].is_image)
    {
        std::string& t = spans[drop].text;
        const auto nsp = t.find_first_not_of(' ');
        if (nsp == std::string::npos)
        {
            ++drop;
            continue;
        }
        if (nsp > 0)
        {
            t.erase(0, nsp);
        }
        break;
    }
    spans.erase(spans.begin(), spans.begin() + static_cast<std::ptrdiff_t>(drop));
}

std::vector<BodyBlock> html_to_blocks(std::string_view html, bool dark)
{
    if (html.empty())
    {
        return {};
    }

    std::vector<BodyBlock> blocks;

    // ── Block-context stack ──────────────────────────────────────────────────
    // Tracks open <ul>, <ol>, <blockquote> so nesting depth and list counters
    // are maintained as we descend into nested structures.
    struct BlockCtx
    {
        enum Kind
        {
            BQ,
            UL,
            OL
        };
        Kind kind;
        int level;   // 1-based nesting depth
        int counter; // next item number for OL; unused for BQ/UL
        // Opened past kMaxBlockNesting: kept so its closing tag still matches,
        // but it adds no indent and no list of its own.
        bool flattened = false;
    };
    // Nesting past this is flattened, so a message of nested <blockquote>s or
    // lists cannot make the indents and counters grow without bound.
    constexpr std::size_t kMaxBlockNesting = 16;
    std::vector<BlockCtx> bctx;

    // ── Table accumulation ───────────────────────────────────────────────────
    // A <table> is collected whole into `tbl` and emitted as a single
    // BodyBlock{Kind::Table} on </table>. While inside a cell the shared
    // inline machinery (flush(), the format stack, cur.spans / cur_text) is
    // reused as scratch; commit_cell() moves the result into cur_row.
    int table_depth = 0;   // >0 inside <table>; >1 = nested (flattened)
    bool in_thead = false; // inside <thead>
    BodyTable tbl;
    std::vector<TableCell> cur_row;
    bool cur_row_is_header = false;
    // Padded-cell budget shared by every table in this message.
    std::size_t table_cells_left = kMaxTableCells;

    // Suppress leading paragraph separator inside each block.
    bool first_in_block = true;

    // Current block being assembled.
    BodyBlock cur;
    cur.kind = BodyBlock::Kind::Paragraph;
    cur.level = 0;
    cur.index = 0;

    // ── Inline formatting stack ──────────────────────────────────────────────
    // Mirrors html_to_spans() exactly so inline formatting works per-block.
    constexpr std::size_t kMaxTagDepth = 64;
    std::vector<FmtState> stack;
    stack.push_back(FmtState{});
    std::size_t dropped_opens = 0;

    std::string cur_text;
    // See the identical flag in html_to_spans() above — suppresses a stray
    // leading space when collapsible whitespace immediately follows a
    // forced line break.
    bool just_broke_line = false;

    // flush() — emit accumulated text as a span into cur.spans.
    auto flush = [&]()
    {
        if (cur_text.empty())
        {
            return;
        }
        const FmtState& s = stack.back();
        if (!cur.spans.empty())
        {
            tk::TextSpan& prev = cur.spans.back();
            // Never append text into an image span — see html_to_spans()'s
            // identical guard.
            if (!prev.is_image && prev.url == s.url && prev.spoiler == s.spoiler &&
                prev.spoiler_reason == s.spoiler_reason && prev.bold == s.bold &&
                prev.semibold == s.semibold && prev.italic == s.italic && prev.code == s.code &&
                prev.strikethrough == s.strikethrough && prev.is_mention == s.is_mention &&
                prev.pill_kind == s.pill_kind)
            {
                prev.text += cur_text;
                cur_text.clear();
                return;
            }
        }
        tk::TextSpan sp;
        sp.url = s.url;
        sp.spoiler = s.spoiler;
        sp.spoiler_reason = s.spoiler_reason;
        sp.bold = s.bold;
        sp.semibold = s.semibold;
        sp.italic = s.italic;
        sp.code = s.code;
        sp.strikethrough = s.strikethrough;
        if (s.is_mention)
        {
            // See html_to_spans()'s identical flush() for why mentions are
            // is_image leaves now (image_alt carries the label) rather than
            // colored text.
            sp.is_mention = true;
            sp.pill_kind = s.pill_kind;
            sp.is_image = true;
            sp.image_alt = strip_leading_at(cur_text);
            sp.has_color = true;
            sp.color = dark ? tk::Color{0xA8, 0xC5, 0xFF, 0xFF} : tk::Color{0x1B, 0x4A, 0xC2, 0xFF};
            sp.has_background = true;
            sp.background =
                dark ? tk::Color{0x2E, 0x3B, 0x5E, 0xFF} : tk::Color{0xDB, 0xE5, 0xFF, 0xFF};
        }
        else
        {
            sp.text = cur_text;
        }
        cur.spans.push_back(std::move(sp));
        cur_text.clear();
    };

    // Return current blockquote nesting depth (0 if not in any).
    auto bq_depth = [&]() -> int
    {
        int d = 0;
        for (const auto& c : bctx)
        {
            if (c.kind == BlockCtx::BQ && !c.flattened)
            {
                ++d;
            }
        }
        return d;
    };

    // True from a list item's <li> until the item block is committed; lets an
    // empty <li></li> survive commit_block() so its number still shows (MSC4313).
    bool li_pending = false;

    // commit_block() — trim, @room-split, and push cur to blocks; reset cur.
    auto commit_block = [&]()
    {
        const bool keep_empty_item = li_pending && (cur.kind == BodyBlock::Kind::OrderedItem ||
                                                    cur.kind == BodyBlock::Kind::UnorderedItem);
        li_pending = false;
        flush();
        if (!cur.spans.empty() && !cur.spans.back().is_image)
        {
            // Trim trailing newlines from the last span. An image span
            // legitimately has empty text (it carries no text content of its
            // own) — never drop it here, only text spans left empty by
            // trailing-newline trimming.
            std::string& t = cur.spans.back().text;
            while (!t.empty() && t.back() == '\n')
            {
                t.pop_back();
            }
            if (t.empty())
            {
                cur.spans.pop_back();
            }
        }
        // Trim CSS-collapsible leading whitespace from the first span so that
        // all text-layout backends share identical byte offsets in
        // paint_span_backgrounds/selection_rects.  Qt's HTML parser strips
        // block-start spaces; Pango/CoreText/D2D do not — this normalises them.
        trim_leading_blank_spans(cur.spans);
        if (!cur.spans.empty())
        {
            cur.spans = split_room_mentions(linkify_bare_urls(std::move(cur.spans), dark), dark);
            blocks.push_back(std::move(cur));
        }
        else if (keep_empty_item)
        {
            blocks.push_back(std::move(cur));
        }
        cur = BodyBlock{};
        // What follows is still inside any open quote.
        const int quoted = bq_depth();
        cur.kind = quoted > 0 ? BodyBlock::Kind::Blockquote : BodyBlock::Kind::Paragraph;
        cur.level = quoted;
        cur.index = 0;
    };

    // commit_cell() — finish the current <td>/<th> and append it to cur_row.
    // Mirrors commit_block()'s span trimming exactly so the four text-layout
    // backends agree on per-cell byte offsets (see the comment in
    // commit_block()).
    auto commit_cell = [&]()
    {
        flush();
        if (!cur.spans.empty() && !cur.spans.back().is_image)
        {
            std::string& t = cur.spans.back().text;
            while (!t.empty() && t.back() == '\n')
            {
                t.pop_back();
            }
            if (t.empty())
            {
                cur.spans.pop_back();
            }
        }
        trim_leading_blank_spans(cur.spans);
        TableCell cell;
        if (!cur.spans.empty())
        {
            cell.spans = split_room_mentions(linkify_bare_urls(std::move(cur.spans), dark), dark);
        }
        cur_row.push_back(std::move(cell));
        cur.spans.clear();
        cur_text.clear();
        just_broke_line = false;
    };

    // finalize_table() — emit the accumulated <table> as one Kind::Table block.
    auto finalize_table = [&]()
    {
        if (!cur_row.empty()) // unclosed final <tr>
        {
            tbl.rows.push_back(std::move(cur_row));
            if (cur_row_is_header)
            {
                ++tbl.header_rows;
            }
            cur_row.clear();
        }
        std::size_t ncols = 0;
        for (const auto& r : tbl.rows)
        {
            ncols = std::max(ncols, r.size());
        }
        bool truncated = false;
        if (ncols > kMaxTableCols)
        {
            ncols = kMaxTableCols;
            truncated = true;
        }
        if (ncols != 0)
        {
            const std::size_t max_rows = table_cells_left / ncols;
            if (tbl.rows.size() > max_rows)
            {
                tbl.rows.resize(max_rows);
                truncated = true;
            }
        }
        if (ncols != 0 && !tbl.rows.empty())
        {
            for (auto& r : tbl.rows)
            {
                r.resize(ncols); // pads short rows and trims wide ones
            }
            tbl.col_align.resize(ncols, TableAlign::Default);
            tbl.header_rows = std::min(tbl.header_rows, static_cast<int>(tbl.rows.size()));
            table_cells_left -= tbl.rows.size() * ncols;
            BodyBlock b;
            b.kind = BodyBlock::Kind::Table;
            b.table = std::move(tbl);
            blocks.push_back(std::move(b));
        }
        if (truncated)
        {
            BodyBlock m;
            m.kind = BodyBlock::Kind::Paragraph;
            tk::TextSpan sp;
            sp.text = "\xE2\x80\xA6";
            m.spans.push_back(std::move(sp));
            blocks.push_back(std::move(m));
        }
        tbl = BodyTable{};
        cur_row.clear();
        cur_row_is_header = false;
        in_thead = false;
        cur = BodyBlock{};
        cur.kind = BodyBlock::Kind::Paragraph;
        first_in_block = true;
    };

    // Code-block capture — same as html_to_spans().
    bool in_code_block = false;
    std::string code_buf;
    std::string code_lang;

    auto emit_code_block = [&]()
    {
        // Flush any preceding inline content as its own block first. A list
        // item with nothing yet is the code's own block, so it stays numbered
        // and indented.
        if (!li_pending || has_visible_content(cur.spans, cur_text))
        {
            commit_block();
        }
        else
        {
            cur.spans.clear();
            cur_text.clear();
        }
        // Build the code-block block.
        std::vector<tesseract::HighlightSpan> hl;
        if (!code_lang.empty())
        {
            hl = tesseract::highlight_code(code_buf, code_lang, dark);
        }
        if (hl.empty())
        {
            tk::TextSpan sp;
            sp.text = code_buf;
            sp.code = true;
            sp.code_block = true;
            cur.spans.push_back(std::move(sp));
        }
        else
        {
            for (auto& h : hl)
            {
                tk::TextSpan sp;
                sp.text = std::move(h.text);
                sp.code = true;
                sp.code_block = true;
                sp.has_color = true;
                sp.color = tk::Color{h.r, h.g, h.b, 255};
                cur.spans.push_back(std::move(sp));
            }
        }
        commit_block(); // push the code block
        code_buf.clear();
        code_lang.clear();
    };

    // ── Helpers ──────────────────────────────────────────────────────────────

    // Return the innermost list context or nullptr.
    auto inner_list = [&]() -> BlockCtx*
    {
        for (int i = static_cast<int>(bctx.size()) - 1; i >= 0; --i)
        {
            if (!bctx[i].flattened &&
                (bctx[i].kind == BlockCtx::UL || bctx[i].kind == BlockCtx::OL))
            {
                return &bctx[i];
            }
        }
        return nullptr;
    };

    // Return current list nesting depth (0 if not in any).
    auto list_depth = [&]() -> int
    {
        int d = 0;
        for (const auto& c : bctx)
        {
            if ((c.kind == BlockCtx::UL || c.kind == BlockCtx::OL) && !c.flattened)
            {
                ++d;
            }
        }
        return d;
    };

    // True when inside a list item, blockquote, or table cell — a context
    // where a <p> is a line separator within the current block rather than
    // the start of a new one.
    auto in_block_container = [&]() -> bool
    {
        return !bctx.empty() || table_depth > 0;
    };

    // ── Main loop ─────────────────────────────────────────────────────────────

    const char* p = html.data();
    const char* end = p + html.size();

    while (p < end)
    {
        // ── Code-block capture ───────────────────────────────────────────────
        if (in_code_block)
        {
            if (*p == '<')
            {
                Tag tag = parse_tag(p, end);
                if (tag.closing && tag.name == "pre")
                {
                    emit_code_block();
                    in_code_block = false;
                    first_in_block = true;
                }
                else if (!tag.closing && tag.name == "code" && code_lang.empty())
                {
                    code_lang = tag.code_lang;
                }
                continue;
            }
            if (*p == '&')
            {
                decode_entity(p, end, code_buf);
                continue;
            }
            code_buf += *p++;
            continue;
        }

        if (*p != '<')
        {
            if (*p == '&')
            {
                just_broke_line = false;
                decode_entity(p, end, cur_text);
            }
            else
            {
                const char c = *p++;
                if (!stack.back().code && (c == ' ' || c == '\t' || c == '\r' || c == '\n'))
                {
                    // See html_to_spans()'s identical branch for why
                    // just_broke_line also gates this collapse.
                    if (!just_broke_line && (cur_text.empty() || cur_text.back() != ' '))
                    {
                        cur_text += ' ';
                    }
                }
                else
                {
                    just_broke_line = false;
                    cur_text += c;
                }
            }
            continue;
        }

        // ── Tag dispatch ─────────────────────────────────────────────────────
        Tag tag = parse_tag(p, end);
        if (tag.name.empty())
        {
            continue;
        }

        // ── Block-level tags ─────────────────────────────────────────────────

        // Inside a table cell the Matrix HTML subset still allows block-level
        // content (<ul>, <blockquote>, <h*>, <pre>, nested <p>) that GFM
        // tables never produce. Their handlers below call commit_block(),
        // which would emit stray blocks mid-table and corrupt the grid — so
        // swallow the structural tags here and let the text flow inline into
        // the cell. <p> is handled as a soft line break by the inline branch
        // (see in_block_container()); <div> already is (generic inline tag).
        if (table_depth > 0 && (tag.name == "blockquote" || tag.name == "ul" || tag.name == "ol" ||
                                tag.name == "li" || tag.name == "pre" ||
                                (tag.name.size() == 2 && tag.name[0] == 'h' && tag.name[1] >= '1' &&
                                 tag.name[1] <= '6')))
        {
            if (tag.name == "li" && !tag.closing && (!cur.spans.empty() || !cur_text.empty()))
            {
                // Keep list items on separate lines within the cell.
                flush();
                cur_text += '\n';
                just_broke_line = true;
            }
            continue;
        }

        // Headings.
        if (tag.name.size() == 2 && tag.name[0] == 'h' && tag.name[1] >= '1' && tag.name[1] <= '6')
        {
            if (!tag.closing)
            {
                commit_block();
                cur.kind = BodyBlock::Kind::Heading;
                cur.level = tag.name[1] - '0';
                // Push semibold so all heading text is semibold.
                FmtState ns = stack.back();
                ns.semibold = true;
                if (stack.size() < kMaxTagDepth)
                {
                    stack.push_back(ns);
                }
                else
                {
                    ++dropped_opens;
                }
                first_in_block = true;
            }
            else
            {
                commit_block();
                if (dropped_opens > 0)
                {
                    --dropped_opens;
                }
                else if (stack.size() > 1)
                {
                    stack.pop_back();
                }
                first_in_block = true;
            }
            continue;
        }

        // Blockquote.
        if (tag.name == "blockquote")
        {
            if (!tag.closing)
            {
                if (bctx.size() >= kMaxBlockNesting)
                {
                    bctx.push_back({BlockCtx::BQ, 0, 0, true});
                    continue;
                }
                commit_block();
                int depth = bq_depth() + 1;
                bctx.push_back({BlockCtx::BQ, depth, 0});
                cur.kind = BodyBlock::Kind::Blockquote;
                cur.level = depth;
                first_in_block = true;
            }
            else
            {
                commit_block();
                for (int i = static_cast<int>(bctx.size()) - 1; i >= 0; --i)
                {
                    if (bctx[i].kind == BlockCtx::BQ)
                    {
                        bctx.erase(bctx.begin() + i);
                        break;
                    }
                }
                // Restore block kind from remaining context.
                if (bq_depth() > 0)
                {
                    cur.kind = BodyBlock::Kind::Blockquote;
                    cur.level = bq_depth();
                }
                else
                {
                    cur.kind = BodyBlock::Kind::Paragraph;
                    cur.level = 0;
                }
                first_in_block = true;
            }
            continue;
        }

        // Unordered list.
        if (tag.name == "ul")
        {
            if (!tag.closing)
            {
                if (bctx.size() >= kMaxBlockNesting)
                {
                    bctx.push_back({BlockCtx::UL, 0, 0, true});
                    continue;
                }
                int depth = list_depth() + 1;
                bctx.push_back({BlockCtx::UL, depth, 0});
            }
            else
            {
                for (int i = static_cast<int>(bctx.size()) - 1; i >= 0; --i)
                {
                    if (bctx[i].kind == BlockCtx::UL)
                    {
                        bctx.erase(bctx.begin() + i);
                        break;
                    }
                }
            }
            continue;
        }

        // Ordered list.
        if (tag.name == "ol")
        {
            if (!tag.closing)
            {
                if (bctx.size() >= kMaxBlockNesting)
                {
                    bctx.push_back({BlockCtx::OL, 0, 0, true});
                    continue;
                }
                int depth = list_depth() + 1;
                bctx.push_back({BlockCtx::OL, depth, tag.list_start - 1});
            }
            else
            {
                for (int i = static_cast<int>(bctx.size()) - 1; i >= 0; --i)
                {
                    if (bctx[i].kind == BlockCtx::OL)
                    {
                        bctx.erase(bctx.begin() + i);
                        break;
                    }
                }
            }
            continue;
        }

        // List item.
        if (tag.name == "li")
        {
            if (!tag.closing)
            {
                commit_block();
                BlockCtx* lc = inner_list();
                if (lc && lc->kind == BlockCtx::OL)
                {
                    cur.kind = BodyBlock::Kind::OrderedItem;
                    cur.index = ++lc->counter;
                    cur.level = lc->level;
                }
                else
                {
                    cur.kind = BodyBlock::Kind::UnorderedItem;
                    cur.index = 0;
                    cur.level = lc ? lc->level : 1;
                }
                li_pending = true;
                first_in_block = true;
            }
            else
            {
                commit_block();
                first_in_block = true;
            }
            continue;
        }

        // ── Table ────────────────────────────────────────────────────────────
        // A whole <table> is collected into `tbl` and emitted as one
        // Kind::Table block on </table>. Nested tables (table_depth > 1) are
        // not modelled: their tr/td/th fall through as no-ops so the inner
        // text flattens into the containing cell.
        if (tag.name == "table")
        {
            if (!tag.closing)
            {
                if (table_depth == 0)
                {
                    commit_block();
                    tbl = BodyTable{};
                    cur_row.clear();
                    cur_row_is_header = false;
                    in_thead = false;
                    cur.spans.clear();
                    cur_text.clear();
                }
                ++table_depth;
            }
            else if (table_depth > 0)
            {
                if (--table_depth == 0)
                {
                    finalize_table();
                }
            }
            continue;
        }

        if (tag.name == "caption")
        {
            // Shown as a paragraph above the table.
            if (tag.closing && table_depth == 1)
            {
                commit_block();
            }
            continue;
        }

        if (tag.name == "tbody" || tag.name == "colgroup" || tag.name == "col")
        {
            continue; // structural / non-content — no action
        }

        if (tag.name == "thead")
        {
            if (table_depth == 1)
            {
                in_thead = !tag.closing;
            }
            continue;
        }

        if (tag.name == "tr")
        {
            if (table_depth == 1)
            {
                if (!tag.closing)
                {
                    cur_row.clear();
                    cur_row_is_header = in_thead;
                    cur.spans.clear();
                    cur_text.clear();
                    just_broke_line = false;
                    first_in_block = true;
                }
                else if (!cur_row.empty())
                {
                    tbl.rows.push_back(std::move(cur_row));
                    if (cur_row_is_header)
                    {
                        ++tbl.header_rows;
                    }
                    cur_row.clear();
                    cur.spans.clear();
                    cur_text.clear();
                }
            }
            continue;
        }

        if (tag.name == "td" || tag.name == "th")
        {
            if (table_depth == 1)
            {
                if (!tag.closing)
                {
                    const std::size_t col = cur_row.size();
                    if (tbl.col_align.size() <= col)
                    {
                        tbl.col_align.resize(col + 1, TableAlign::Default);
                    }
                    if (tag.cell_align != TableAlign::Default &&
                        tbl.col_align[col] == TableAlign::Default)
                    {
                        tbl.col_align[col] = tag.cell_align;
                    }

                    cur.spans.clear();
                    cur_text.clear();
                    just_broke_line = false;
                    first_in_block = true;

                    if (tag.name == "th")
                    {
                        FmtState ns = stack.back();
                        ns.bold = true;
                        if (stack.size() < kMaxTagDepth)
                        {
                            stack.push_back(ns);
                        }
                        else
                        {
                            ++dropped_opens;
                        }
                    }
                }
                else
                {
                    commit_cell();
                    if (tag.name == "th")
                    {
                        if (dropped_opens > 0)
                        {
                            --dropped_opens;
                        }
                        else if (stack.size() > 1)
                        {
                            stack.pop_back();
                        }
                    }
                }
            }
            continue;
        }

        // ── Inline-level tags (same logic as html_to_spans()) ────────────────

        // See html_to_spans()'s identical check for why this must come
        // before the opening/self-closing/closing dispatch below.
        if (!tag.closing && tag.name == "img")
        {
            if (tag.is_mx_emoticon && tag.img_src.starts_with("mxc://"))
            {
                flush();
                tk::TextSpan sp;
                sp.is_image = true;
                sp.image_mxc = tag.img_src;
                sp.image_alt = tag.img_alt;
                sp.spoiler = stack.back().spoiler;
                sp.spoiler_reason = stack.back().spoiler_reason;
                cur.spans.push_back(std::move(sp));
            }
            else if (!tag.img_alt.empty())
            {
                cur_text += tag.img_alt;
            }
            continue;
        }

        // <br> is also a void element — same reasoning as <img> above, and
        // as html_to_spans()'s identical check. Real-world formatted_body
        // has usually been round-tripped through an HTML5 sanitizer
        // (matrix-sdk-ui's Timeline sanitizer, or sdk/src/html_sanitize.rs's
        // re-sanitization pass) by the time it reaches here, which
        // re-serializes self-closed `<br />` as bare `<br>` — without this
        // check a bare <br> falls into the generic "opening tag" branch
        // below and never emits the line break at all.
        if (!tag.closing && tag.name == "hr")
        {
            // Splitting a quote, list or table in two would lose its context,
            // so there a rule is only a line break.
            if (table_depth == 0 && !in_block_container())
            {
                commit_block();
                BodyBlock rule;
                rule.kind = BodyBlock::Kind::Rule;
                blocks.push_back(std::move(rule));
                first_in_block = true;
            }
            else
            {
                flush();
                cur_text += '\n';
            }
            just_broke_line = true;
            continue;
        }

        if (is_line_tag(tag.name))
        {
            flush();
            if (!cur.spans.empty() && !cur.spans.back().text.ends_with('\n'))
            {
                cur_text += '\n';
                just_broke_line = true;
            }
            continue;
        }

        if (!tag.closing && tag.name == "br")
        {
            flush();
            cur_text += '\n';
            just_broke_line = true;
            continue;
        }

        if (!tag.closing && !tag.self_closing)
        {
            FmtState ns = stack.back();
            if (tag.name == "b" || tag.name == "strong")
            {
                ns.bold = true;
            }
            else if (tag.name == "i" || tag.name == "em")
            {
                ns.italic = true;
            }
            else if (tag.name == "code")
            {
                ns.code = true;
            }
            else if (tag.name == "pre")
            {
                flush();
                in_code_block = true;
                code_buf.clear();
                code_lang = tag.code_lang;
                continue;
            }
            else if (tag.name == "del" || tag.name == "s" || tag.name == "strike")
            {
                ns.strikethrough = true;
            }
            else if (tag.name == "a" && !tag.href.empty())
            {
                ns.url = tag.href;
                ns.pill_kind = pill_kind_for_link(tag.href);
                if (ns.pill_kind != tk::PillKind::Generic)
                {
                    ns.is_mention = true;
                }
                if (is_room_mention_sentinel_href(tag.href))
                {
                    ns.url.clear();
                }
            }
            else if (tag.name == "span" && tag.has_spoiler)
            {
                ns.spoiler = true;
                ns.spoiler_reason = tag.spoiler_reason;
            }
            else if (tag.name == "p")
            {
                if (in_block_container())
                {
                    // Inside a list item / blockquote: treat <p> as a line
                    // separator within the block, not a new block.
                    if (!first_in_block || has_visible_content(cur.spans, cur_text))
                    {
                        flush();
                        cur_text += '\n';
                        just_broke_line = true;
                    }
                    first_in_block = false;
                }
                else
                {
                    // Top-level <p>: start a new paragraph block.
                    commit_block();
                    cur.kind = BodyBlock::Kind::Paragraph;
                    first_in_block = true;
                }
                if (stack.size() < kMaxTagDepth)
                {
                    stack.push_back(ns);
                }
                else
                {
                    ++dropped_opens;
                }
                continue;
            }
            flush();
            first_in_block = false;
            if (stack.size() < kMaxTagDepth)
            {
                stack.push_back(ns);
            }
            else
            {
                ++dropped_opens;
            }
        }
        else if (tag.self_closing || tag.name == "br")
        {
            flush();
            cur_text += '\n';
            just_broke_line = true;
        }
        else
        {
            // Closing tag.
            if (tag.name == "p")
            {
                flush();
                if (in_block_container())
                {
                    cur_text += '\n';
                }
                else
                {
                    cur_text += '\n'; // paragraph end newline
                }
                just_broke_line = true;
                flush();
            }
            else
            {
                flush();
            }
            if (dropped_opens > 0)
            {
                --dropped_opens;
            }
            else if (stack.size() > 1)
            {
                stack.pop_back();
            }
        }
    }

    // Flush any open code block (missing </pre>).
    if (in_code_block)
    {
        emit_code_block();
    }

    // Flush an unclosed <table>.
    if (table_depth > 0)
    {
        table_depth = 0;
        finalize_table();
    }

    commit_block();
    return blocks;
}

void flatten_span_colours(std::vector<tk::TextSpan>& spans)
{
    for (auto& sp : spans)
    {
        if (sp.is_mention || sp.is_image)
        {
            continue;
        }
        sp.has_color = false;
        sp.has_background = false;
    }
}

void flatten_block_colours(std::vector<BodyBlock>& blocks)
{
    for (auto& b : blocks)
    {
        flatten_span_colours(b.spans);
        for (auto& row : b.table.rows)
        {
            for (auto& cell : row)
            {
                flatten_span_colours(cell.spans);
            }
        }
    }
}

void neutralize_literal_carriers(std::vector<tk::TextSpan>& spans)
{
    static constexpr std::string_view kCarrier = "\xEF\xBF\xBC";     // U+FFFC
    static constexpr std::string_view kReplacement = "\xEF\xBF\xBD"; // U+FFFD
    for (auto& sp : spans)
    {
        if (sp.is_image)
        {
            continue;
        }
        for (std::size_t pos = sp.text.find(kCarrier); pos != std::string::npos;
             pos = sp.text.find(kCarrier, pos + kReplacement.size()))
        {
            sp.text.replace(pos, kCarrier.size(), kReplacement);
        }
    }
}

} // namespace tesseract::views
