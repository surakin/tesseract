#pragma once
#include "tk/canvas.h"
#include "tk/emoji_segmentation.h"
#include <functional>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace tesseract::views
{

// Parse the Matrix HTML formatted_body subset into a flat list of TextSpans.
//
// Recognised inline tags: <b>/<strong>, <i>/<em>, <code>, <del>/<s>/<strike>,
//   <a href="http(s)://..."> (text kept; url field populated on the span),
//   <span data-mx-spoiler[="reason"]> (MSC2010; spoiler+spoiler_reason set),
//   <u> (no underline yet, text kept).
// Block tags: <p> (paragraph break as '\n'), <br> (line break as '\n'),
//   <pre> (code block; an inner <code class="language-X"> selects the syntax
//   highlighter — see below).
// Unknown tags are stripped; their text content is preserved.
// HTML entities decoded: &amp; &lt; &gt; &quot; &apos; &#N; &#xN;
//
// Code blocks: when a <pre>/<code> carries class="language-X" and the language
// is recognized, the block is tokenized and emitted as per-token colored spans
// (TextSpan::has_color/color set). `dark` selects the light vs dark highlight
// palette. Unknown/absent languages fall back to a single uncolored monospace
// span. Topic/non-message callers may leave `dark` at its default.
//
// Returns a single plain-text span when `html` is empty.
std::vector<tk::TextSpan> html_to_spans(std::string_view html, bool dark = false);

// Relabel mention pills with the real target's name (else its id): a pill's
// anchor text is whatever the sender wrote. Either lookup may be empty.
void relabel_mention_pills(
    std::vector<tk::TextSpan>& spans,
    const std::function<std::string(const std::string& user_id)>& user_name,
    const std::function<std::string(const std::string& link_url)>& room_name);

// A spoiler with formatting or a link inside arrives as several spans: keep
// the first of each run, so hiding it shows one label.
void merge_spoiler_runs(std::vector<tk::TextSpan>& spans);

// html_to_spans for a room topic, which anyone allowed to set it writes.
std::vector<tk::TextSpan> topic_html_to_spans(std::string_view html, bool dark = false);

// Return the URL a message's preview card should show: the first bare
// http(s) URL in the HTML `formatted_body` (a link whose visible text is the
// URL itself), else the first in the plain `body`. Embedded links whose text
// differs (Markdown `[text](url)`), matrix.to permalinks and URLs in code get
// no preview. Either argument may be empty; returns empty when none is found.
std::string first_preview_url(std::string_view html, std::string_view body);

// Convert a plain-text body into TextSpans, turning bare http(s):// URLs
// (at a word boundary) into hyperlink spans — the `url` field is set and
// the visible text is the URL itself. Surrounding text becomes plain
// spans. Returns an empty vector when `text` contains no linkable URL, so
// callers can keep the cheaper plain-text layout path in that common case.
std::vector<tk::TextSpan> autolink_plain_to_spans(std::string_view text);

// Turns every plain link span whose URL is a matrix.to / matrix: permalink
// (user, room, alias, event) into a mention pill, like an <a> mention in
// formatted_body. For message bodies only — the caller must run
// substitute_image_placeholders() afterward. Other links are untouched.
std::vector<tk::TextSpan> pillify_matrix_links(std::vector<tk::TextSpan> spans, bool dark);

// Split a plain-text TextSpan list on word-bounded literal "@room" tokens,
// turning each match into a Room-kind mention pill (is_mention/is_image
// set, text cleared — the caller must run substitute_image_placeholders()
// afterward to fill the U+FFFC carrier before shaping, exactly like
// html_to_spans()'s own internal use of this function). Used internally by
// html_to_spans()/html_to_blocks(), and directly by callers building spans
// from plain m.body text (no formatted_body) so a literal "@room" in a
// plain m.text event still renders as a pill, matching the HTML path.
std::vector<tk::TextSpan> split_room_mentions(std::vector<tk::TextSpan> spans, bool dark);

// Replaces a literal U+FFFC in the text of every non-image span with U+FFFD.
// U+FFFC is the inline-image carrier, and a renderer pairs each image span
// with the next carrier it finds, so text from a message must not supply one.
void neutralize_literal_carriers(std::vector<tk::TextSpan>& spans);

// Parse the Matrix HTML formatted_body into a list of BodyBlocks, one per
// block-level element (paragraph, heading, list item, blockquote, table row).
// This preserves block structure for proper indentation, bullet markers, and
// visual decorations (blockquote bar, heading rule) in the renderer.
//
// Block kinds:
//   Paragraph    — default inline content between block-level elements
//   Heading      — <h1>–<h6>; level = 1–6; spans are bold
//   Blockquote   — <blockquote>; level = nesting depth (1-based)
//   UnorderedItem — <ul><li>; level = list nesting depth (1-based)
//   OrderedItem  — <ol><li>; level = list nesting depth; index = item number (honours <ol start>; may be 0 or negative)
//   Table        — <table>; one block per table. `table` holds the cell grid,
//                  per-column alignment and the header-row count; `spans` is
//                  empty. Nested tables are flattened into the containing cell.
//
// Inline formatting within each block (bold, italic, code, links, spoilers)
// works identically to html_to_spans(). @room mention detection is applied
// per-block (and per table cell). Empty blocks (no spans after trimming) are
// dropped.

// Column alignment for a Markdown table — from the delimiter row
// (`|:--|` left, `|:-:|` centre, `|--:|` right), carried on each cell as
// `style="text-align:…"`. Default lets the renderer choose (left).
enum class TableAlign
{
    Default,
    Left,
    Center,
    Right,
};

// One table cell: inline content only (Markdown tables never nest block
// elements). Spans are trimmed exactly like a BodyBlock.
struct TableCell
{
    std::vector<tk::TextSpan> spans;
};

// Caps on the padded table grid. html_to_blocks() clamps every Table block to
// at most kMaxTableCols columns, and all tables of one call to at most
// kMaxTableCells padded cells in total, adding a "…" paragraph after a
// truncated table. Padding ragged rows is rows x cols, which a small input
// would otherwise inflate quadratically.
inline constexpr std::size_t kMaxTableCols = 64;
inline constexpr std::size_t kMaxTableCells = 500;

// A parsed Markdown table, populated only on BodyBlock::Kind::Table.
// `rows` is rectangular: every row has `col_align.size()` cells, short
// rows padded with empty cells. The grid is capped at kMaxTableCols columns
// and kMaxTableCells cells per message (see above). The first `header_rows`
// rows came from <thead>.
struct BodyTable
{
    std::vector<TableAlign> col_align;
    std::vector<std::vector<TableCell>> rows;
    int header_rows = 0;
};

struct BodyBlock
{
    enum class Kind
    {
        Paragraph,
        Heading,
        Blockquote,
        UnorderedItem,
        OrderedItem,
        Table,
        Rule, // <hr>; no spans
    };
    Kind kind = Kind::Paragraph;
    int level = 0; // heading: 1–6; blockquote/list: nesting depth (1-based)
    int index = 0; // ordered list: item number (honours <ol start>, so not necessarily 1-based)
    std::vector<tk::TextSpan> spans; // empty when kind == Table
    BodyTable table;                 // populated only when kind == Table
};

std::vector<BodyBlock> html_to_blocks(std::string_view html, bool dark = false);

// High Contrast: drop syntax and author colours from every run except mention
// pills and inline images, so text uses the theme's text colour.
void flatten_span_colours(std::vector<tk::TextSpan>& spans);
void flatten_block_colours(std::vector<BodyBlock>& blocks);

// Emoji classification + run segmentation moved to tk/emoji_segmentation.h
// (pure text utilities, no HTML-parser dependency). Re-exported here so the
// view-layer callers keep using tesseract::views::* unchanged.
using tk::apply_emoji_segmentation;
using tk::EmojiByteRange;
using tk::find_emoji_byte_ranges;
using tk::is_emoji_only;
using tk::is_emoji_only_spans;
using tk::segment_emoji_runs;

} // namespace tesseract::views
