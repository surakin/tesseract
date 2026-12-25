#pragma once

#include <tesseract/mentions.h>

#include <optional>
#include <string>
#include <vector>

namespace tesseract::views
{

// Which send path the composer's text is about to take.
enum class ComposerPreviewMode
{
    NewMessage, // slash commands apply
    Verbatim,   // replies, edits, thread messages, captions: sent as typed
};

// What the composer's draft would look like once sent.
struct ComposerPreview
{
    std::string body;
    std::string formatted_body; // empty for plain text
    bool emote = false;         // "/me"
    bool has_markdown = false;  // the draft contains complete markdown
};

// nullopt when there is nothing to show: a blank draft, a command, markers that
// render as nothing, or a draft too long to preview while typing.
std::optional<ComposerPreview> composer_preview(const std::vector<tesseract::MentionSeg>& draft,
                                                ComposerPreviewMode mode);

} // namespace tesseract::views
