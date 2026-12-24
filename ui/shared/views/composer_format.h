#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace tesseract::views
{

enum class ComposerFormat
{
    Bold,
    Italic,
    Strikethrough,
    InlineCode,
    CodeBlock,
    Link,
    Quote,
};

// Replace bytes [start, end) with `text`.
struct ComposerEdit
{
    int start = 0;
    int end = 0;
    std::string text;
};

struct ComposerFormatResult
{
    // Ordered last to first, so each applies with the offsets still valid. The
    // formatted text itself is never replaced, so pills inside it survive.
    std::vector<ComposerEdit> edits;
    int sel_start = 0; // selection once every edit is applied
    int sel_end = 0;
};

// Adds `format`'s Markdown around the selection [sel_start, sel_end) of `text`,
// or removes it when it is already there. Offsets are UTF-8 bytes.
ComposerFormatResult composer_format(std::string_view text, int sel_start, int sel_end,
                                     ComposerFormat format);

} // namespace tesseract::views
