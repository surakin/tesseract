#include "views/composer_format.h"

#include <algorithm>
#include <vector>

namespace tesseract::views
{

namespace
{

using Result = ComposerFormatResult;

bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

// How many `c` end at `pos` / start at `pos`.
int run_before(std::string_view t, int pos, char c)
{
    int n = 0;
    while (pos - n > 0 && t[static_cast<std::size_t>(pos - n - 1)] == c)
    {
        ++n;
    }
    return n;
}

int run_after(std::string_view t, int pos, char c)
{
    int n = 0;
    while (pos + n < static_cast<int>(t.size()) && t[static_cast<std::size_t>(pos + n)] == c)
    {
        ++n;
    }
    return n;
}

// Whether a run of `run` marker characters on each side already includes this
// format: "*" is italic when the run is odd, so it isn't confused with bold.
bool has_marker(int run, int len, char c)
{
    return c == '*' && len == 1 ? run % 2 == 1 : run >= len;
}

// Where the marker is used as formatting within [s, e): the start of each such
// run. An odd count means at least one is plain text, so none are reported.
std::vector<int> inner_markers(std::string_view t, int s, int e, int len, char c)
{
    std::vector<int> at;
    for (int i = s; i < e;)
    {
        int n = 0;
        while (i + n < e && t[static_cast<std::size_t>(i + n)] == c)
        {
            ++n;
        }
        if (n > 0 && has_marker(n, len, c))
        {
            at.push_back(i);
        }
        i += std::max(n, 1);
    }
    if (at.size() % 2 != 0)
    {
        at.clear();
    }
    return at;
}

Result wrap(std::string_view t, int s, int e, std::string_view marker)
{
    const int len = static_cast<int>(marker.size());
    const char c = marker.front();
    const std::string m(marker);

    const bool outside = has_marker(std::min(run_before(t, s, c), run_after(t, e, c)), len, c);
    const bool inside =
        e - s >= 2 * len && has_marker(std::min(run_after(t, s, c), run_before(t, e, c)), len, c);
    // Markers in between mean the ones at the ends belong to separate pairs,
    // as in "**a** and **b**": those merge instead of coming off.
    const std::vector<int> inner = inner_markers(t, inside ? s + run_after(t, s, c) : s,
                                                 inside ? e - run_before(t, e, c) : e, len, c);

    if (outside && inner.empty())
    {
        return {{{e, e + len, ""}, {s - len, s, ""}}, s - len, e - len};
    }
    if (inside && inner.empty())
    {
        return {{{e - len, e, ""}, {s, s + len, ""}}, s, e - 2 * len};
    }
    if (s == e)
    {
        return {{{s, s, m + m}}, s + len, s + len};
    }

    // Drop the markers inside the selection (the ones at its ends included),
    // then add one pair around it unless it's already there.
    std::vector<int> drop = inner;
    if (inside)
    {
        drop.insert(drop.begin(), s);
        drop.push_back(e - len);
    }
    const int open = outside ? 0 : len;
    Result out{{}, s + open, e + open - len * static_cast<int>(drop.size())};
    if (!outside)
    {
        out.edits.push_back({e, e, m});
    }
    for (auto it = drop.rbegin(); it != drop.rend(); ++it)
    {
        out.edits.push_back({*it, *it + len, ""});
    }
    if (!outside)
    {
        out.edits.push_back({s, s, m});
    }
    return out;
}

// Whether the last fence line of `before` opens a block rather than closes one.
bool ends_inside_fence(std::string_view before)
{
    bool inside = false;
    for (std::size_t line = 0; line < before.size();)
    {
        if (before.substr(line).starts_with("```"))
        {
            inside = !inside;
        }
        const auto nl = before.find('\n', line);
        line = nl == std::string_view::npos ? before.size() : nl + 1;
    }
    return inside;
}

Result code_block(std::string_view t, int s, int e)
{
    const std::string_view before = t.substr(0, static_cast<std::size_t>(s));
    const std::string_view after = t.substr(static_cast<std::size_t>(e));
    const bool fenced = after.starts_with("\n```") && ends_inside_fence(before);
    if (before.ends_with("```\n") && fenced)
    {
        return {{{e, e + 4, ""}, {s - 4, s, ""}}, s - 4, e - 4};
    }
    // An opening fence that names a language.
    if (before.size() > 3 && before.back() == '\n' && fenced)
    {
        const auto prev = before.rfind('\n', before.size() - 2);
        const std::size_t line = prev == std::string_view::npos ? 0 : prev + 1;
        const std::string_view fence = before.substr(line);
        if (fence.starts_with("```") && fence.find('`', 3) == std::string_view::npos)
        {
            const int at = static_cast<int>(line);
            return {{{e, e + 4, ""}, {at, s, ""}}, at, at + (e - s)};
        }
    }
    std::string open = "```\n";
    std::string close = "\n```";
    if (!before.empty() && before.back() != '\n')
    {
        open.insert(0, "\n");
    }
    if (!after.empty() && after.front() != '\n')
    {
        close += "\n";
    }
    const int shift = static_cast<int>(open.size());
    if (s == e)
    {
        return {{{s, s, open + close}}, s + shift, s + shift};
    }
    return {{{e, e, close}, {s, s, open}}, s + shift, e + shift};
}

Result link(std::string_view t, int s, int e)
{
    // Already a link's text: drop the brackets and the target.
    if (s > 0 && t[static_cast<std::size_t>(s - 1)] == '[' &&
        t.substr(static_cast<std::size_t>(e)).starts_with("]("))
    {
        // The target may hold parentheses of its own.
        auto close = static_cast<std::size_t>(e) + 2;
        for (int depth = 0; close < t.size(); ++close)
        {
            if (t[close] == '(')
            {
                ++depth;
            }
            else if (t[close] == ')' && depth-- == 0)
            {
                break;
            }
        }
        if (close < t.size())
        {
            return {{{e, static_cast<int>(close) + 1, ""}, {s - 1, s, ""}}, s - 1, e - 1};
        }
    }
    const std::string_view sel =
        t.substr(static_cast<std::size_t>(s), static_cast<std::size_t>(e - s));
    if (sel.starts_with("https://") || sel.starts_with("http://"))
    {
        return {{{e, e, ")"}, {s, s, "[]("}}, s + 1, s + 1};
    }
    if (s == e)
    {
        return {{{s, s, "[](url)"}}, s + 1, s + 1};
    }
    return {{{e, e, "](url)"}, {s, s, "["}}, e + 3, e + 6};
}

Result quote(std::string_view t, int s, int e)
{
    std::vector<int> starts;
    int first = s;
    while (first > 0 && t[static_cast<std::size_t>(first - 1)] != '\n')
    {
        --first;
    }
    starts.push_back(first);
    for (int i = first; i < e; ++i)
    {
        if (t[static_cast<std::size_t>(i)] == '\n' && i + 1 < e)
        {
            starts.push_back(i + 1);
        }
    }
    const bool quoted =
        std::all_of(starts.begin(), starts.end(),
                    [t](int at)
                    {
                        return t.substr(static_cast<std::size_t>(at)).starts_with("> ");
                    });

    Result r;
    for (auto it = starts.rbegin(); it != starts.rend(); ++it)
    {
        r.edits.push_back(quoted ? ComposerEdit{*it, *it + 2, ""} : ComposerEdit{*it, *it, "> "});
    }
    const int lines = static_cast<int>(starts.size());
    const int delta = quoted ? -2 : 2;
    if (s == e)
    {
        r.sel_start = r.sel_end = std::max(first, s + delta);
    }
    else
    {
        // Whole lines stay selected, so the same shortcut acts on them again.
        const auto eol = t.find('\n', static_cast<std::size_t>(starts.back()));
        r.sel_start = first;
        r.sel_end =
            static_cast<int>(eol == std::string_view::npos ? t.size() : eol) + delta * lines;
    }
    return r;
}

} // namespace

ComposerFormatResult composer_format(std::string_view text, int sel_start, int sel_end,
                                     ComposerFormat format)
{
    const int size = static_cast<int>(text.size());
    int s = std::clamp(std::min(sel_start, sel_end), 0, size);
    int e = std::clamp(std::max(sel_start, sel_end), 0, size);

    if (format == ComposerFormat::Quote)
    {
        return quote(text, s, e);
    }
    // Markers go against the text, not the spaces around it.
    while (s < e && is_space(text[static_cast<std::size_t>(s)]))
    {
        ++s;
    }
    while (e > s && is_space(text[static_cast<std::size_t>(e - 1)]))
    {
        --e;
    }
    switch (format)
    {
    case ComposerFormat::Bold:
        return wrap(text, s, e, "**");
    case ComposerFormat::Italic:
        return wrap(text, s, e, "*");
    case ComposerFormat::Strikethrough:
        return wrap(text, s, e, "~~");
    case ComposerFormat::InlineCode:
        return wrap(text, s, e, "`");
    case ComposerFormat::CodeBlock:
        return code_block(text, s, e);
    case ComposerFormat::Link:
        return link(text, s, e);
    case ComposerFormat::Quote:
        break;
    }
    return {{}, s, e};
}

} // namespace tesseract::views
