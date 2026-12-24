#include "views/composer_preview.h"

#include "views/SlashCommands.h"

#include <tesseract/markdown.h>

#include <string_view>

namespace tesseract::views
{

namespace
{

constexpr std::size_t kMaxPreviewBytes = 8000;

// False for markup with no text, image or rule in it (a lone "#" or "-").
bool renders_something(std::string_view html)
{
    if (html.find("<img") != std::string_view::npos || html.find("<hr") != std::string_view::npos)
    {
        return true;
    }
    bool in_tag = false;
    for (const char c : html)
    {
        if (c == '<')
        {
            in_tag = true;
        }
        else if (c == '>')
        {
            in_tag = false;
        }
        else if (!in_tag && c != ' ' && c != '\t' && c != '\n' && c != '\r')
        {
            return true;
        }
    }
    return false;
}

// Markdown detection that ignores what the pills add to the HTML: each one
// stands in as a plain letter, so "**@bob**" counts and "@bob" alone doesn't.
bool draft_has_markdown(const std::vector<tesseract::MentionSeg>& draft, std::size_t skip)
{
    std::string text;
    for (const auto& seg : draft)
    {
        text += seg.kind == tesseract::MentionSeg::Kind::Text ? seg.text : std::string("x");
    }
    text.erase(0, skip);
    return !tesseract::markdown_to_html(text).formatted_body.empty();
}

} // namespace

std::optional<ComposerPreview> composer_preview(const std::vector<tesseract::MentionSeg>& draft,
                                                ComposerPreviewMode mode)
{
    const std::string plain = tesseract::plain_composer_text(draft);
    if (plain.find_first_not_of(" \t\r\n") == std::string::npos || plain.size() > kMaxPreviewBytes)
    {
        return std::nullopt;
    }

    ComposerPreview out;
    std::size_t skip = 0; // bytes of command prefix
    auto msg = tesseract::build_mention_message(draft);
    out.body = std::move(msg.body);
    out.formatted_body = std::move(msg.formatted_body);
    if (mode == ComposerPreviewMode::NewMessage)
    {
        if (const auto cmd = tesseract::parse_slash_command(plain, out.body, out.formatted_body))
        {
            if (cmd->name != "me" || cmd->args_text.empty())
            {
                return std::nullopt;
            }
            out.emote = true;
            skip = 3; // "/me"
            out.body.erase(0, out.body.find_first_not_of(' ', skip));
            out.formatted_body = tesseract::strip_command_from_html(out.formatted_body, "me");
        }
    }
    out.has_markdown = draft_has_markdown(draft, skip);

    if (out.has_markdown && !renders_something(out.formatted_body))
    {
        return std::nullopt;
    }
    return out;
}

} // namespace tesseract::views
