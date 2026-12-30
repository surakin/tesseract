#include <catch2/catch_test_macros.hpp>

#include "views/MessageListView.h"
#include "views/html_spans.h"

#include <tesseract/client.h>

using tesseract::views::autolink_plain_to_spans;
using tesseract::views::first_preview_url;
using tesseract::views::BodyBlock;
using tesseract::views::html_to_blocks;
using tesseract::views::html_to_spans;
using tesseract::views::split_room_mentions;
using tesseract::views::BodyTable;
using tesseract::views::TableAlign;
using tesseract::views::TableCell;

namespace
{
// Find the span whose text matches `needle` (or the first mention span).
const tk::TextSpan* mention_span(const std::vector<tk::TextSpan>& spans)
{
    for (const auto& s : spans)
    {
        if (s.is_mention)
        {
            return &s;
        }
    }
    return nullptr;
}

// Concatenate the text of every span — the decoded plain text of the body.
std::string joined_text(const std::vector<tk::TextSpan>& spans)
{
    std::string out;
    for (const auto& s : spans)
    {
        out += s.text;
    }
    return out;
}

// True when any span carries a (clickable) url — i.e. the body was linkified.
bool any_link(const std::vector<tk::TextSpan>& spans)
{
    for (const auto& s : spans)
    {
        if (!s.url.empty())
        {
            return true;
        }
    }
    return false;
}

// Concatenate the text of every span across every block — the decoded plain
// text of a whole html_to_blocks() result.
std::string joined_block_text(const std::vector<BodyBlock>& blocks)
{
    std::string out;
    for (const auto& b : blocks)
    {
        out += joined_text(b.spans);
    }
    return out;
}

// The UTF-8 encoding of U+FFFD REPLACEMENT CHARACTER.
constexpr const char* kReplacement = "\xEF\xBF\xBD";
} // namespace

// autolink_plain_to_spans turns bare http(s):// URLs in a plain-text body
// into hyperlink spans (url set) so MessageListView can hit-test and fire
// on_link_clicked. Returning {} signals "no link — use the cheap path".

TEST_CASE("autolink: no URL returns empty (cheap-path signal)", "[html_spans][autolink]")
{
    CHECK(autolink_plain_to_spans("just some text, no link").empty());
    CHECK(autolink_plain_to_spans("").empty());
    CHECK(autolink_plain_to_spans("ftp://example.org not http").empty());
}

TEST_CASE("autolink: a bare URL becomes a single hyperlink span", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("https://example.org/path");
    REQUIRE(s.size() == 1);
    CHECK(s[0].text == "https://example.org/path");
    CHECK(s[0].url == "https://example.org/path");
}

TEST_CASE("autolink: text around a URL splits into plain + link + plain", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("see https://example.org now");
    REQUIRE(s.size() == 3);
    CHECK(s[0].text == "see ");
    CHECK(s[0].url.empty());
    CHECK(s[1].text == "https://example.org");
    CHECK(s[1].url == "https://example.org");
    CHECK(s[2].text == " now");
    CHECK(s[2].url.empty());
}

TEST_CASE("autolink: trailing prose punctuation stays out of the link", "[html_spans][autolink]")
{
    // The stripped '.' must remain as visible (non-link) trailing text.
    auto s = autolink_plain_to_spans("look at https://example.org/x.");
    REQUIRE(s.size() == 3);
    CHECK(s[0].text == "look at ");
    CHECK(s[0].url.empty());
    CHECK(s[1].text == "https://example.org/x");
    CHECK(s[1].url == "https://example.org/x");
    CHECK(s[2].text == ".");
    CHECK(s[2].url.empty());

    auto s2 = autolink_plain_to_spans("(https://example.org)");
    REQUIRE(s2.size() == 3);
    CHECK(s2[0].text == "(");
    CHECK(s2[1].text == "https://example.org");
    CHECK(s2[1].url == "https://example.org");
    CHECK(s2[2].text == ")");
}

TEST_CASE("autolink: word-boundary guard rejects mid-token schemes", "[html_spans][autolink]")
{
    // "https://" embedded inside a larger token must not be linked.
    CHECK(autolink_plain_to_spans("ahttps://example.org").empty());
    CHECK(autolink_plain_to_spans("x123https://example.org").empty());
}

TEST_CASE("autolink: http:// works and a scheme with no host does not", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("http://example.org");
    REQUIRE(s.size() == 1);
    CHECK(s[0].url == "http://example.org");

    CHECK(autolink_plain_to_spans("http://").empty());
    CHECK(autolink_plain_to_spans("https:// not a link").empty());
}

TEST_CASE("autolink: multiple URLs each become their own span", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("https://a.org and https://b.org");
    REQUIRE(s.size() == 3);
    CHECK(s[0].url == "https://a.org");
    CHECK(s[1].text == " and ");
    CHECK(s[1].url.empty());
    CHECK(s[2].url == "https://b.org");
}

// --- matrix: URIs -------------------------------------------------------

TEST_CASE("autolink: bare matrix:u/ URI is linkified", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("join matrix:u/alice:example.org today");
    REQUIRE(s.size() == 3);
    CHECK(s[1].url == "matrix:u/alice:example.org");
    CHECK(s[1].text == "matrix:u/alice:example.org");
}

TEST_CASE("autolink: matrix:r/ room alias is linkified", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("try matrix:r/general:example.org");
    REQUIRE(s.size() == 2);
    CHECK(s[1].url == "matrix:r/general:example.org");
}

TEST_CASE("autolink: matrix:roomid/ room ID is linkified", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("matrix:roomid/abc123:example.com");
    REQUIRE(s.size() == 1);
    CHECK(s[0].url == "matrix:roomid/abc123:example.com");
}

TEST_CASE("autolink: matrix: word boundary guard — preceded by alphanumeric not linked",
          "[html_spans][autolink]")
{
    CHECK(autolink_plain_to_spans("xmatrix:r/general:example.org").empty());
    CHECK(autolink_plain_to_spans("1matrix:r/general:example.org").empty());
}

TEST_CASE("autolink: matrix: URI trailing punctuation stripped", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("see matrix:r/general:example.org.");
    REQUIRE(!s.empty());
    bool found = false;
    for (const auto& span : s)
    {
        if (!span.url.empty())
        {
            CHECK(span.url == "matrix:r/general:example.org");
            found = true;
        }
    }
    CHECK(found);
}

TEST_CASE("autolink: unknown matrix: segment not linked", "[html_spans][autolink]")
{
    CHECK(autolink_plain_to_spans("matrix:bogus/whatever").empty());
}

TEST_CASE("autolink: mixed http and matrix: URIs each become spans", "[html_spans][autolink]")
{
    auto s = autolink_plain_to_spans("see https://example.org and matrix:u/alice:example.org");
    REQUIRE(s.size() >= 2);
    bool has_http = false, has_matrix = false;
    for (const auto& span : s)
    {
        if (span.url == "https://example.org")
        {
            has_http = true;
        }
        if (span.url == "matrix:u/alice:example.org")
        {
            has_matrix = true;
        }
    }
    CHECK(has_http);
    CHECK(has_matrix);
}

// --- mention pills ------------------------------------------------------

TEST_CASE("mention: matrix.to user link is flagged as a mention pill", "[html_spans][mention]")
{
    auto s =
        html_to_spans("hi <a href=\"https://matrix.to/#/@alice:example.org\">Alice</a>", false);
    const tk::TextSpan* m = mention_span(s);
    REQUIRE(m != nullptr);
    // Mentions are is_image leaves (empty text; the sender's original anchor
    // text lives in image_alt) so MessageListView can paint the whole pill —
    // background, avatar, label — as one rasterized bitmap via the shared
    // tk::render_pill_bitmap renderer, identical to the composer's pills.
    CHECK(m->is_image);
    CHECK(m->image_alt == "Alice");
    CHECK(m->is_mention);
    CHECK(m->pill_kind == tk::PillKind::User);
    CHECK(m->has_background);
    CHECK(m->has_color);
    // The url is retained for hit-testing.
    CHECK(m->url == "https://matrix.to/#/@alice:example.org");
}

TEST_CASE("mention: @room sentinel link is a mention pill", "[html_spans][mention]")
{
    auto s = html_to_spans("<a href=\"https://matrix.to/#/@room\">@room</a>", false);
    const tk::TextSpan* m = mention_span(s);
    REQUIRE(m != nullptr);
    CHECK(m->is_mention);
    CHECK(m->pill_kind == tk::PillKind::Room);
    // The sentinel link carries no real navigation target — url is cleared
    // to match the plain-text @room spelling below, so both spellings are
    // indistinguishable to a Matrix-agnostic consumer (e.g. the tk-layer
    // pill-avatar-reservation rule in MessageListView::paint_span_images).
    CHECK(m->url.empty());
}

TEST_CASE("mention: room/event/alias permalinks render as pills too", "[html_spans][mention]")
{
    // Room id (!), alias (#) and event ($) links now render as pills too,
    // tagged with the matching PillKind, alongside the existing user-mention
    // support — matching what ShellBase::open_matrix_link already does for
    // click dispatch (switch room / offer to join / jump to event).
    auto room = html_to_spans("<a href=\"https://matrix.to/#/!abc:example.org\">room</a>", false);
    const tk::TextSpan* rm = mention_span(room);
    REQUIRE(rm != nullptr);
    CHECK(rm->has_background);
    CHECK(rm->pill_kind == tk::PillKind::Room);
    CHECK(rm->url == "https://matrix.to/#/!abc:example.org");

    auto alias =
        html_to_spans("<a href=\"https://matrix.to/#/#general:example.org\">#general</a>", false);
    const tk::TextSpan* am = mention_span(alias);
    REQUIRE(am != nullptr);
    CHECK(am->pill_kind == tk::PillKind::Room);

    auto ev = html_to_spans("<a href=\"https://matrix.to/#/!r:e.org/$evt\">link</a>", false);
    const tk::TextSpan* em = mention_span(ev);
    REQUIRE(em != nullptr);
    CHECK(em->pill_kind == tk::PillKind::Event);
}

TEST_CASE("mention: a fully percent-encoded matrix.to user link still "
          "classifies as a user pill",
          "[html_spans][mention]")
{
    // Some senders percent-encode the whole mxid, colon included
    // ("%40alice%3Aexample.org" instead of "@alice:example.org"). Pill
    // classification must key off the decoded id, not the raw href.
    auto s =
        html_to_spans("hi <a href=\"https://matrix.to/#/%40alice%3Aexample.org\">Alice</a>", false);
    const tk::TextSpan* m = mention_span(s);
    REQUIRE(m != nullptr);
    CHECK(m->pill_kind == tk::PillKind::User);
}

TEST_CASE("Client::parse_matrix_link decodes a percent-encoded colon in the "
          "mxid",
          "[client][mention]")
{
    // Regression: the mxid shown on click/avatar lookup used to keep a
    // literal "%3A" instead of ":" when a sender percent-encoded the whole
    // target (colon included), because MessageListView's URL→mxid helper
    // only special-cased a leading "%40". It now delegates to this parser,
    // which decodes the full target before validating it.
    using Kind = tesseract::Client::MatrixLink::Kind;
    auto link = tesseract::Client::parse_matrix_link("https://matrix.to/#/%40alice%3Aexample.org");
    REQUIRE(link.kind == Kind::User);
    CHECK(link.primary == "@alice:example.org");
    CHECK(link.primary.find("%3A") == std::string::npos);
}

TEST_CASE("mention: ordinary http links are NOT mentions", "[html_spans][mention]")
{
    auto s = html_to_spans("see <a href=\"https://example.org/x\">this</a>", false);
    const tk::TextSpan* m = mention_span(s);
    CHECK(m == nullptr);
    // But it's still a link span.
    bool has_link = false;
    for (const auto& sp : s)
    {
        if (sp.url == "https://example.org/x")
        {
            has_link = true;
        }
    }
    CHECK(has_link);
}

TEST_CASE("mention: literal @room becomes a mention pill", "[html_spans][mention]")
{
    auto s = html_to_spans("heads up @room please", false);
    const tk::TextSpan* m = mention_span(s);
    REQUIRE(m != nullptr);
    CHECK(m->is_image);
    // The '@' is dropped from the displayed label — the pill's rounded shape
    // already conveys "mention" (see strip_leading_at in html_spans.cpp) —
    // even though the sender's original plain text said "@room".
    CHECK(m->image_alt == "room");
    CHECK(m->is_mention);
    CHECK(m->pill_kind == tk::PillKind::Room);
    CHECK(m->url.empty());
    CHECK(m->has_background);
    // Surrounding text is preserved as separate, non-mention spans.
    std::string joined;
    for (const auto& sp : s)
    {
        if (!sp.is_image)
        {
            joined += sp.text;
        }
    }
    CHECK(joined == "heads up  please");
}

TEST_CASE("mention: @room inside a word is NOT a pill", "[html_spans][mention]")
{
    auto s = html_to_spans("my @roommate is here", false);
    CHECK(mention_span(s) == nullptr);
}

// Regression coverage for a plain m.text @room mention with no
// formatted_body at all — split_room_mentions() must work directly on a
// bare plain-text TextSpan list, not just as an internal helper of
// html_to_spans()/html_to_blocks(). See MessageListView.cpp's
// body_layout_for()/assemble_emote_spans_() plain-text branches, which now
// call this directly.
TEST_CASE("mention: split_room_mentions pill-ifies a bare plain span", "[html_spans][mention]")
{
    tk::TextSpan s;
    s.text = "heads up @room please";
    auto out = split_room_mentions({s}, false);
    const tk::TextSpan* m = mention_span(out);
    REQUIRE(m != nullptr);
    CHECK(m->pill_kind == tk::PillKind::Room);
}

TEST_CASE("mention: @room next to a bare URL still becomes a pill once "
          "autolinked",
          "[html_spans][mention]")
{
    auto spans = autolink_plain_to_spans("@room see https://example.com/x");
    REQUIRE(!spans.empty());
    spans = split_room_mentions(std::move(spans), false);
    const tk::TextSpan* m = mention_span(spans);
    REQUIRE(m != nullptr);
    CHECK(m->pill_kind == tk::PillKind::Room);
}

TEST_CASE("mention: dark theme uses different pill colours than light", "[html_spans][mention]")
{
    const char* html = "<a href=\"https://matrix.to/#/@a:b.org\">A</a>";
    auto light = html_to_spans(html, false);
    auto dark = html_to_spans(html, true);
    const tk::TextSpan* lm = mention_span(light);
    const tk::TextSpan* dm = mention_span(dark);
    REQUIRE(lm != nullptr);
    REQUIRE(dm != nullptr);
    bool differ = lm->background.r != dm->background.r || lm->background.g != dm->background.g ||
                  lm->background.b != dm->background.b;
    CHECK(differ);
}

// --- Gap 1: invalid numeric character references --------------------------
//
// Numeric character references that name a non-scalar Unicode value (lone
// surrogate, NUL, codepoint > U+10FFFF, or a disallowed C0 control) must be
// mapped to U+FFFD rather than emitted as invalid/unsafe UTF-8.

TEST_CASE("entity: lone surrogate decodes to U+FFFD", "[html_spans][entity]")
{
    // &#xD800; is the low end of the surrogate range.
    CHECK(joined_text(html_to_spans("&#xD800;", false)) == kReplacement);
    // &#xDFFF; the high end.
    CHECK(joined_text(html_to_spans("&#xDFFF;", false)) == kReplacement);
    // Decimal form of a surrogate (55296 == 0xD800).
    CHECK(joined_text(html_to_spans("&#55296;", false)) == kReplacement);
}

TEST_CASE("entity: NUL decodes to U+FFFD", "[html_spans][entity]")
{
    auto t = joined_text(html_to_spans("&#0;", false));
    CHECK(t == kReplacement);
    // It must NOT be an embedded NUL byte.
    CHECK(t.find('\0') == std::string::npos);
}

TEST_CASE("entity: out-of-range codepoint decodes to U+FFFD", "[html_spans][entity]")
{
    // &#x110000; is one past the highest Unicode scalar (U+10FFFF).
    CHECK(joined_text(html_to_spans("&#x110000;", false)) == kReplacement);
    // A wildly out-of-range value as well.
    CHECK(joined_text(html_to_spans("&#x7FFFFFFF;", false)) == kReplacement);
}

TEST_CASE("entity: disallowed C0 control decodes to U+FFFD", "[html_spans][entity]")
{
    // &#7; is BEL — a disallowed C0 control.
    CHECK(joined_text(html_to_spans("&#7;", false)) == kReplacement);
    // U+001B ESC.
    CHECK(joined_text(html_to_spans("&#x1B;", false)) == kReplacement);
}

TEST_CASE("entity: allowed whitespace controls survive intact", "[html_spans][entity]")
{
    // Tab, newline and carriage return are legal and must pass through.
    // (A non-letter sentinel keeps the LF/CR off the trailing edge, where
    // html_to_spans intentionally trims newlines.)
    CHECK(joined_text(html_to_spans("&#9;", false)) == "\t");
    CHECK(joined_text(html_to_spans("a&#10;b", false)) == "a\nb");
    CHECK(joined_text(html_to_spans("a&#13;b", false)) == "a\rb");
    // A normal ASCII character is unaffected.
    CHECK(joined_text(html_to_spans("&#65;", false)) == "A");
    // A valid astral codepoint (U+1F600 GRINNING FACE) is unaffected.
    CHECK(joined_text(html_to_spans("&#x1F600;", false)) == "\xF0\x9F\x98\x80");
}

TEST_CASE("whitespace: raw newlines and spaces in text nodes collapse", "[html_spans][whitespace]")
{
    // Literal \n between words collapses to a single space.
    CHECK(joined_text(html_to_spans("a\nb", false)) == "a b");
    // Multiple spaces/newlines collapse to one space.
    CHECK(joined_text(html_to_spans("a\n   b", false)) == "a b");
    // Newlines around inline tags are preserved as inter-word spacing.
    CHECK(joined_text(html_to_spans("pushed\n        <a href=\"https://x\">1 commit</a>\n    to",
                                    false)) == "pushed 1 commit to");
    // Trailing whitespace in the last span is emitted but gets trimmed by the
    // existing trailing-newline cleanup only if it is a '\n' — a trailing
    // space that collapsed from raw whitespace is left as-is (harmless).
    CHECK(joined_text(html_to_spans("hello ", false)) == "hello ");
}

TEST_CASE("br: self-closed and bare forms both produce a line break", "[html_spans][br]")
{
    // Real formatted_body is round-tripped through an HTML5 sanitizer
    // (matrix-sdk-ui's Timeline sanitizer, or sdk/src/html_sanitize.rs) by
    // the time it reaches here, which re-serializes self-closed <br /> as
    // bare <br> — both forms must produce an embedded '\n', not just the
    // self-closed one Tesseract's own composer happens to send.
    CHECK(joined_text(html_to_spans("A<br />B", false)) == "A\nB");
    CHECK(joined_text(html_to_spans("A<br>B", false)) == "A\nB");
    CHECK(joined_block_text(html_to_blocks("A<br />B", false)) == "A\nB");
    CHECK(joined_block_text(html_to_blocks("A<br>B", false)) == "A\nB");

    // The exact repro: three lines, pretty-printed with a literal '\n' right
    // after each <br /> (this is what markdown_to_html actually emits). The
    // collapsible whitespace at the start of each new line must vanish, not
    // become a stray leading space in front of the next line's text.
    const char* repro = "A<br />\nA<br />\nA";
    CHECK(joined_text(html_to_spans(repro, false)) == "A\nA\nA");
    CHECK(joined_block_text(html_to_blocks(repro, false)) == "A\nA\nA");

    // Same repro, but as it actually arrives after HTML5 sanitization strips
    // the self-closing slash.
    const char* repro_bare = "A<br>\nA<br>\nA";
    CHECK(joined_text(html_to_spans(repro_bare, false)) == "A\nA\nA");
    CHECK(joined_block_text(html_to_blocks(repro_bare, false)) == "A\nA\nA");

    // A bare <br> must not be mistaken for an opening tag awaiting a </br>
    // that never arrives — text after it keeps default (unstyled) formatting
    // rather than picking up some corrupted stack state.
    auto spans = html_to_spans("A<br>B<br>C", false);
    for (const auto& s : spans)
    {
        CHECK_FALSE(s.bold);
        CHECK_FALSE(s.italic);
    }
}

// --- Gap 2: formatting-stack balance under the depth cap ------------------
//
// Opening tags past kMaxTagDepth (64) are flattened rather than pushed, but
// their matching close tags used to still pop a real frame — corrupting the
// styling of text that follows the over-deep section. The over-deep input
// must yield the same trailing styling as a shallow baseline.

TEST_CASE("depth-cap: dropped opens do not pop legitimate outer frames", "[html_spans][depth]")
{
    // Outer <b> wraps a deeply nested run of <i> opens that overflow the
    // depth cap, then all the <i> close. Text after the nested section,
    // still inside <b>, must remain bold.
    std::string html = "<b>start ";
    constexpr int kOverflow = 200; // well past kMaxTagDepth (64)
    for (int i = 0; i < kOverflow; ++i)
    {
        html += "<i>";
    }
    html += "deep";
    for (int i = 0; i < kOverflow; ++i)
    {
        html += "</i>";
    }
    html += " tail</b>";

    auto spans = html_to_spans(html, false);

    // The text after the nested section ("tail") must still be bold.
    bool found_tail = false;
    for (const auto& s : spans)
    {
        if (s.text.find("tail") != std::string::npos)
        {
            found_tail = true;
            CHECK(s.bold); // would be false under the bug
        }
    }
    CHECK(found_tail);

    // And "start" (before the overflow) is bold too — sanity baseline.
    for (const auto& s : spans)
    {
        if (s.text.find("start") != std::string::npos)
        {
            CHECK(s.bold);
        }
    }
}

TEST_CASE("depth-cap: pathological nesting stays bounded and never crashes", "[html_spans][depth]")
{
    // The parser is iterative (no recursion) and the formatting stack is
    // hard-capped at kMaxTagDepth, so even a hostile body of tens of
    // thousands of tags must complete in bounded memory without a stack
    // overflow. Reaching the end of each CHECK is the assertion.
    constexpr int kHuge = 100000;

    // A massive UNCLOSED nest — the worst case for an unbounded formatting
    // stack (every open would push a frame).
    {
        std::string html;
        html.reserve(static_cast<std::size_t>(kHuge) * 3 + 4);
        for (int i = 0; i < kHuge; ++i)
        {
            html += "<b>";
        }
        html += "deep";
        CHECK_NOTHROW(html_to_spans(html, false));
    }

    // A massive balanced nest, then trailing text — exercises both the push
    // cap and the matching-close absorption at scale.
    {
        std::string html;
        html.reserve(static_cast<std::size_t>(kHuge) * 7 + 8);
        for (int i = 0; i < kHuge; ++i)
        {
            html += "<i>";
        }
        html += 'x';
        for (int i = 0; i < kHuge; ++i)
        {
            html += "</i>";
        }
        html += "tail";
        auto spans = html_to_spans(html, false);
        // The body is still rendered (text survives the over-deep section).
        CHECK(joined_text(spans).find("tail") != std::string::npos);
    }

    // Far more CLOSE tags than opens must not underflow the stack (it never
    // pops below the base frame).
    {
        std::string html = "<b>x</b>";
        for (int i = 0; i < kHuge; ++i)
        {
            html += "</b>";
        }
        html += "after";
        CHECK_NOTHROW(html_to_spans(html, false));
    }
}

// --- Gap 3: hostile <a href> schemes are never linkified ------------------
//
// The renderer emits inert text spans (it is not a web view), so the one
// place an incoming body can smuggle an actionable payload is the href of a
// link the user might click. parse_tag keeps href ONLY when it begins with
// http:// or https:// — every other scheme must be dropped so the run is
// plain, unclickable text. A regression here would let a crafted message ship
// a `javascript:` / `data:` link straight to on_link_clicked.

TEST_CASE("hostile: javascript: href is not turned into a link", "[html_spans][hostile]")
{
    auto s = html_to_spans("<a href=\"javascript:alert(1)\">click</a>", false);
    CHECK_FALSE(any_link(s));         // no clickable url survives
    CHECK(joined_text(s) == "click"); // the visible text is preserved, inert
}

TEST_CASE("hostile: data:, vbscript:, file: and relative hrefs are dropped",
          "[html_spans][hostile]")
{
    const char* hostile[] = {
        "<a href=\"data:text/html,<script>alert(1)</script>\">x</a>",
        "<a href=\"vbscript:msgbox(1)\">x</a>",
        "<a href=\"file:///etc/passwd\">x</a>",
        "<a href=\"/relative/path\">x</a>",
        "<a href=\"mailto:a@b.org\">x</a>",
        // Leading whitespace must not sneak a scheme past the http(s) prefix
        // check (the value is taken verbatim from the attribute).
        "<a href=\" javascript:alert(1)\">x</a>",
    };
    for (const char* h : hostile)
    {
        auto s = html_to_spans(h, false);
        INFO(h);
        CHECK_FALSE(any_link(s));
    }
}

TEST_CASE("hostile: a legitimate https link still works (fail-open is narrow)",
          "[html_spans][hostile]")
{
    // The allowlist must not be so tight it breaks ordinary links.
    auto s = html_to_spans("<a href=\"https://example.org/x\">ok</a>", false);
    REQUIRE(any_link(s));
    bool found = false;
    for (const auto& sp : s)
    {
        if (sp.url == "https://example.org/x" && sp.text.find("ok") != std::string::npos)
        {
            found = true;
        }
    }
    CHECK(found);
}

TEST_CASE("hostile: entity-encoded scheme stays inert (attrs are not decoded)",
          "[html_spans][hostile]")
{
    // extract_attr returns the raw attribute bytes; it does NOT run HTML
    // entity decoding, so an encoded "javascript:" never resolves to the
    // real scheme and can't be linkified.
    auto s = html_to_spans("<a href=\"&#106;avascript:alert(1)\">x</a>", false);
    CHECK_FALSE(any_link(s));
}

// --- Gap 4: dangerous/unknown tags are stripped, content stays inert -------
//
// <script>, <style>, <iframe>, <img onerror=…> etc. are not in the allowlist.
// Unknown tags are dropped while their text content is preserved as plain
// text — crucially WITHOUT any url, color, or other actionable attribute. The
// payload becomes visible inert text, never something the UI acts on.

TEST_CASE("hostile: <script> body is preserved as inert plain text", "[html_spans][hostile]")
{
    auto s = html_to_spans("<script>alert(1)</script>", false);
    CHECK_FALSE(any_link(s));
    // The unknown tag is stripped; its text content remains, harmless.
    CHECK(joined_text(s) == "alert(1)");
}

TEST_CASE("hostile: <img onerror> / <iframe> carry nothing actionable", "[html_spans][hostile]")
{
    auto img = html_to_spans("<img src=\"x\" onerror=\"alert(1)\">caption", false);
    CHECK_FALSE(any_link(img));
    CHECK(joined_text(img) == "caption");

    auto frame = html_to_spans("<iframe src=\"javascript:alert(1)\">fallback</iframe>", false);
    CHECK_FALSE(any_link(frame));
    CHECK(joined_text(frame) == "fallback");
}

TEST_CASE("hostile: <style> content is not linkified", "[html_spans][hostile]")
{
    auto s = html_to_spans("<style>a{background:url(javascript:alert(1))}</style>body", false);
    CHECK_FALSE(any_link(s));
    // The trailing real body text survives.
    CHECK(joined_text(s).find("body") != std::string::npos);
}

TEST_CASE("hostile: HTML comments and DOCTYPE are skipped without leaking", "[html_spans][hostile]")
{
    auto s = html_to_spans("<!-- <a href=\"javascript:alert(1)\">x</a> -->visible", false);
    CHECK_FALSE(any_link(s));
    CHECK(joined_text(s) == "visible");

    auto d = html_to_spans("<!DOCTYPE html>hi", false);
    CHECK(joined_text(d) == "hi");
}

// --- Gap 5: malformed / truncated input is panic-safe ---------------------
//
// Incoming formatted_body is fully attacker-controlled and may be malformed.
// The parser must never read past the buffer, loop forever, or crash on
// unterminated tags, unbalanced quotes, or truncated entities. Reaching the
// end of each CHECK (no crash / hang) IS the assertion; we also assert the
// safety invariant that no hostile href slipped through.

TEST_CASE("malformed: unterminated tags and stray '<' do not crash", "[html_spans][malformed]")
{
    // No closing '>' on the tag — parse_tag must stop at end, not overrun.
    CHECK_NOTHROW(html_to_spans("<a href=\"http://x", false));
    CHECK_NOTHROW(html_to_spans("<b>bold but never closed", false));
    CHECK_NOTHROW(html_to_spans("a < b < c", false));
    CHECK_NOTHROW(html_to_spans("<<<<>>>>", false));
    CHECK_NOTHROW(html_to_spans("<", false));
    CHECK_NOTHROW(html_to_spans("</", false));
    // Unbalanced quote inside an attribute must not run off the end.
    CHECK_NOTHROW(html_to_spans("<a href=\"http://x>still text", false));
}

TEST_CASE("malformed: an unterminated http href is not exposed as a link",
          "[html_spans][malformed]")
{
    // The tag never closes, so it should not yield a usable link span.
    auto s = html_to_spans("<a href=\"javascript:alert(1)", false);
    CHECK_FALSE(any_link(s));
}

TEST_CASE("malformed: truncated and empty entities do not crash", "[html_spans][malformed]")
{
    CHECK_NOTHROW(html_to_spans("&", false));
    CHECK_NOTHROW(html_to_spans("&#", false));
    CHECK_NOTHROW(html_to_spans("&#x", false));
    CHECK_NOTHROW(html_to_spans("&#;", false));
    CHECK_NOTHROW(html_to_spans("&#x;", false));
    CHECK_NOTHROW(html_to_spans("&;", false));
    CHECK_NOTHROW(html_to_spans("&#x110000", false)); // no terminating ';'
    CHECK_NOTHROW(html_to_spans("&nosuchentity;", false));
    // A bare, undecodable '&' is emitted literally.
    CHECK(joined_text(html_to_spans("AT&T", false)) == "AT&T");
}

TEST_CASE("malformed: unterminated <pre> code block is still emitted", "[html_spans][malformed]")
{
    // A <pre> with no closing </pre> must flush its buffer at end-of-input
    // rather than silently dropping the captured text.
    auto s = html_to_spans("<pre>let x = 1;", false);
    CHECK(joined_text(s).find("let x = 1;") != std::string::npos);
}

// ── html_to_blocks ────────────────────────────────────────────────────────────
//
// Tests for the block-level parser that drives structured rendering of
// headings, lists, blockquotes, and tables.

namespace
{
// Concatenate the text of every span in a block.
std::string joined_block_text(const BodyBlock& b)
{
    std::string out;
    for (const auto& sp : b.spans)
    {
        out += sp.text;
    }
    return out;
}

// Find the first block of the given kind, or nullptr.
const BodyBlock* find_block(const std::vector<BodyBlock>& blocks, BodyBlock::Kind kind)
{
    for (const auto& b : blocks)
    {
        if (b.kind == kind)
        {
            return &b;
        }
    }
    return nullptr;
}
} // namespace

TEST_CASE("blocks: plain paragraph produces one Paragraph block", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("hello world", false);
    REQUIRE(blocks.size() == 1);
    CHECK(blocks[0].kind == BodyBlock::Kind::Paragraph);
    CHECK(joined_block_text(blocks[0]) == "hello world");
}

TEST_CASE("blocks: empty HTML produces no blocks", "[html_spans][blocks]")
{
    CHECK(html_to_blocks("", false).empty());
}

TEST_CASE("blocks: h1 produces a Heading block with level 1", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<h1>Title</h1>", false);
    const BodyBlock* h = find_block(blocks, BodyBlock::Kind::Heading);
    REQUIRE(h != nullptr);
    CHECK(h->level == 1);
    CHECK(joined_block_text(*h) == "Title");
}

TEST_CASE("blocks: h1 through h6 produce correct levels", "[html_spans][blocks]")
{
    for (int lv = 1; lv <= 6; ++lv)
    {
        std::string html = "<h" + std::to_string(lv) + ">H</h" + std::to_string(lv) + ">";
        auto blocks = html_to_blocks(html, false);
        const BodyBlock* h = find_block(blocks, BodyBlock::Kind::Heading);
        REQUIRE(h != nullptr);
        CHECK(h->level == lv);
    }
}

TEST_CASE("blocks: heading spans are semibold", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<h2>Semibold heading</h2>", false);
    const BodyBlock* h = find_block(blocks, BodyBlock::Kind::Heading);
    REQUIRE(h != nullptr);
    REQUIRE_FALSE(h->spans.empty());
    for (const auto& sp : h->spans)
    {
        if (!sp.text.empty())
        {
            CHECK(sp.semibold);
        }
    }
}

TEST_CASE("blocks: heading followed by paragraph produces two blocks", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<h1>Title</h1><p>body</p>", false);
    bool has_heading = false, has_para = false;
    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::Heading)
        {
            has_heading = true;
        }
        if (b.kind == BodyBlock::Kind::Paragraph)
        {
            has_para = true;
        }
    }
    CHECK(has_heading);
    CHECK(has_para);
}

TEST_CASE("blocks: unordered list produces UnorderedItem blocks", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<ul><li>one</li><li>two</li></ul>", false);
    int count = 0;
    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::UnorderedItem)
        {
            ++count;
        }
    }
    REQUIRE(count == 2);
    // Text of each item is preserved.
    bool saw_one = false, saw_two = false;
    for (const auto& b : blocks)
    {
        if (b.kind != BodyBlock::Kind::UnorderedItem)
        {
            continue;
        }
        std::string t = joined_block_text(b);
        if (t.find("one") != std::string::npos)
        {
            saw_one = true;
        }
        if (t.find("two") != std::string::npos)
        {
            saw_two = true;
        }
    }
    CHECK(saw_one);
    CHECK(saw_two);
}

TEST_CASE("blocks: ordered list produces OrderedItem blocks with 1-based indices",
          "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<ol><li>first</li><li>second</li><li>third</li></ol>", false);
    int idx = 1;
    for (const auto& b : blocks)
    {
        if (b.kind != BodyBlock::Kind::OrderedItem)
        {
            continue;
        }
        CHECK(b.index == idx++);
    }
    CHECK(idx == 4); // consumed all 3 items
}

namespace
{
std::vector<int> ordered_indices(const std::string& html)
{
    std::vector<int> out;
    for (const auto& b : html_to_blocks(html, false))
    {
        if (b.kind == BodyBlock::Kind::OrderedItem)
        {
            out.push_back(b.index);
        }
    }
    return out;
}
} // namespace

TEST_CASE("blocks: <ol start> sets the first item number (MSC4313)", "[html_spans][blocks]")
{
    const std::string items = "<li>a</li><li>b</li><li>c</li></ol>";
    CHECK(ordered_indices("<ol start=\"5\">" + items) == std::vector<int>{5, 6, 7});
    CHECK(ordered_indices("<ol start=\"0\">" + items) == std::vector<int>{0, 1, 2});
    CHECK(ordered_indices("<ol start=\"-2\">" + items) == std::vector<int>{-2, -1, 0});
    CHECK(ordered_indices("<ol start=\"abc\">" + items) == std::vector<int>{1, 2, 3});
    CHECK(ordered_indices("<ol start=\" 3 \">" + items) == std::vector<int>{3, 4, 5});
    CHECK(ordered_indices("<ol start=\"4x\">" + items) == std::vector<int>{4, 5, 6});
    CHECK(ordered_indices("<ol start=\"99999999999999999999\">" + items).front() == 1'000'000'000);
}

TEST_CASE("blocks: nested <ol start> numbers independently", "[html_spans][blocks]")
{
    auto blocks =
        html_to_blocks("<ol start=\"2\"><li>a<ol start=\"10\"><li>b</li><li>c</li></ol></li>"
                       "<li>d</li></ol>",
                       false);
    std::vector<int> idx;
    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::OrderedItem)
        {
            idx.push_back(b.index);
        }
    }
    CHECK(idx == std::vector<int>{2, 10, 11, 3});
}

TEST_CASE("blocks: an empty list item yields one empty item (MSC4313)", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<ol start=\"2\"><li></li></ol>", false);
    REQUIRE(blocks.size() == 1);
    CHECK(blocks[0].kind == BodyBlock::Kind::OrderedItem);
    CHECK(blocks[0].index == 2);
    CHECK(blocks[0].spans.empty());

    auto ul = html_to_blocks("<ul><li></li></ul>", false);
    REQUIRE(ul.size() == 1);
    CHECK(ul[0].kind == BodyBlock::Kind::UnorderedItem);
    CHECK(ul[0].spans.empty());
}

TEST_CASE("blocks: list items produce no spurious empty blocks", "[html_spans][blocks]")
{
    auto count_items = [](const std::string& html)
    {
        int n = 0;
        for (const auto& b : html_to_blocks(html, false))
        {
            if (b.kind == BodyBlock::Kind::OrderedItem || b.kind == BodyBlock::Kind::UnorderedItem)
            {
                ++n;
            }
        }
        return n;
    };
    CHECK(count_items("<ol><li>a</li><li>b</li></ol>") == 2);
    CHECK(count_items("<ol>\n<li>a</li>\n<li>b</li>\n</ol>") == 2);
    CHECK(count_items("<ol><li>a<ol><li>b</li></ol></li></ol>") == 2);
    CHECK(count_items("<ul><li>a<ul><li>b</li></ul>tail</li></ul>") == 2);
    for (const auto& b : html_to_blocks("<ol>\n<li>a</li>\n</ol>", false))
    {
        CHECK_FALSE(b.spans.empty());
    }
}

TEST_CASE("blocks: list items carry the nesting level", "[html_spans][blocks]")
{
    // Top-level items are level 1; nested items are level 2.
    auto blocks = html_to_blocks("<ul><li>outer<ul><li>inner</li></ul></li></ul>", false);
    int depth1 = 0, depth2 = 0;
    for (const auto& b : blocks)
    {
        if (b.kind != BodyBlock::Kind::UnorderedItem)
        {
            continue;
        }
        if (b.level == 1)
        {
            ++depth1;
        }
        if (b.level == 2)
        {
            ++depth2;
        }
    }
    CHECK(depth1 >= 1);
    CHECK(depth2 >= 1);
}

TEST_CASE("blocks: blockquote produces a Blockquote block", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<blockquote>quoted text</blockquote>", false);
    const BodyBlock* bq = find_block(blocks, BodyBlock::Kind::Blockquote);
    REQUIRE(bq != nullptr);
    CHECK(joined_block_text(*bq).find("quoted") != std::string::npos);
}

TEST_CASE("blocks: blockquote level is 1 for a top-level quote", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<blockquote>q</blockquote>", false);
    const BodyBlock* bq = find_block(blocks, BodyBlock::Kind::Blockquote);
    REQUIRE(bq != nullptr);
    CHECK(bq->level == 1);
}

TEST_CASE("blocks: nested blockquote produces level-2 block", "[html_spans][blocks]")
{
    auto blocks =
        html_to_blocks("<blockquote>outer<blockquote>inner</blockquote></blockquote>", false);
    const BodyBlock* inner = nullptr;
    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::Blockquote && b.level == 2)
        {
            inner = &b;
        }
    }
    REQUIRE(inner != nullptr);
    CHECK(joined_block_text(*inner).find("inner") != std::string::npos);
}

TEST_CASE("blocks: deep blockquote nesting is capped, and its closes balance",
          "[html_spans][blocks]")
{
    std::string html;
    for (int i = 0; i < 40; ++i)
    {
        html += "<blockquote>";
    }
    html += "deep";
    for (int i = 0; i < 40; ++i)
    {
        html += "</blockquote>";
    }
    html += "tail";
    auto blocks = html_to_blocks(html, false);

    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::Blockquote)
        {
            CHECK(b.level <= 16);
        }
    }
    // Text past the nest is back at top level: the flattened opens were closed.
    const BodyBlock* tail = nullptr;
    for (const auto& b : blocks)
    {
        if (joined_block_text(b).find("tail") != std::string::npos)
        {
            tail = &b;
        }
    }
    REQUIRE(tail != nullptr);
    CHECK(tail->kind == BodyBlock::Kind::Paragraph);
    CHECK(tail->level == 0);
}

TEST_CASE("blocks: blockquote with inner <p> (pulldown-cmark output) works", "[html_spans][blocks]")
{
    // pulldown-cmark wraps blockquote body in <p>…</p>.
    auto blocks = html_to_blocks("<blockquote>\n<p>quoted</p>\n</blockquote>", false);
    const BodyBlock* bq = find_block(blocks, BodyBlock::Kind::Blockquote);
    REQUIRE(bq != nullptr);
    CHECK(joined_block_text(*bq).find("quoted") != std::string::npos);
}

TEST_CASE("blocks: inline formatting within list items is preserved", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<ul><li><b>bold</b> text</li></ul>", false);
    const BodyBlock* item = find_block(blocks, BodyBlock::Kind::UnorderedItem);
    REQUIRE(item != nullptr);
    bool has_bold = false;
    for (const auto& sp : item->spans)
    {
        if (sp.bold)
        {
            has_bold = true;
        }
    }
    CHECK(has_bold);
}

TEST_CASE("blocks: inline formatting within blockquote is preserved", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<blockquote><em>italic</em></blockquote>", false);
    const BodyBlock* bq = find_block(blocks, BodyBlock::Kind::Blockquote);
    REQUIRE(bq != nullptr);
    bool has_italic = false;
    for (const auto& sp : bq->spans)
    {
        if (sp.italic)
        {
            has_italic = true;
        }
    }
    CHECK(has_italic);
}

namespace
{
// Concatenate the text of every span in a table cell.
std::string cell_text(const TableCell& c)
{
    std::string out;
    for (const auto& sp : c.spans)
    {
        out += sp.text;
    }
    return out;
}
} // namespace

TEST_CASE("blocks: a table produces one Table block with a cell grid", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><tr><td>A</td><td>B</td></tr></table>", false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    CHECK(t->spans.empty());
    REQUIRE(t->table.rows.size() == 1);
    REQUIRE(t->table.rows[0].size() == 2);
    CHECK(cell_text(t->table.rows[0][0]) == "A");
    CHECK(cell_text(t->table.rows[0][1]) == "B");
    CHECK(t->table.col_align.size() == 2);
    // No separator spans in the new model.
    CHECK(cell_text(t->table.rows[0][0]).find("\xe2\x94\x82") == std::string::npos);
}

TEST_CASE("blocks: table <thead> rows are counted and bolded", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><thead><tr><th>Name</th><th>Age</th></tr></thead>"
                                 "<tbody><tr><td>Bob</td><td>42</td></tr></tbody></table>",
                                 false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    REQUIRE(t->table.rows.size() == 2);
    CHECK(t->table.header_rows == 1);
    bool has_bold = false;
    for (const auto& sp : t->table.rows[0][0].spans)
    {
        if (sp.bold)
        {
            has_bold = true;
        }
    }
    CHECK(has_bold);
    // Body cells are not bold.
    for (const auto& sp : t->table.rows[1][0].spans)
    {
        CHECK_FALSE(sp.bold);
    }
}

TEST_CASE("blocks: multi-row body table keeps every row", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><tr><td>1</td><td>2</td></tr>"
                                 "<tr><td>3</td><td>4</td></tr>"
                                 "<tr><td>5</td><td>6</td></tr></table>",
                                 false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    REQUIRE(t->table.rows.size() == 3);
    CHECK(t->table.header_rows == 0);
    CHECK(cell_text(t->table.rows[2][1]) == "6");
}

TEST_CASE("blocks: ragged table rows are padded to the widest row", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><tr><td>a</td><td>b</td><td>c</td></tr>"
                                 "<tr><td>d</td></tr></table>",
                                 false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    REQUIRE(t->table.rows.size() == 2);
    CHECK(t->table.rows[0].size() == 3);
    CHECK(t->table.rows[1].size() == 3);
    CHECK(cell_text(t->table.rows[1][0]) == "d");
    CHECK(cell_text(t->table.rows[1][1]).empty());
    CHECK(t->table.col_align.size() == 3);
}

TEST_CASE("blocks: table column alignment comes from cell text-align", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><thead><tr>"
                                 "<th style=\"text-align:left\">l</th>"
                                 "<th style=\"text-align:center\">c</th>"
                                 "<th style=\"text-align:right\">r</th>"
                                 "<th>d</th>"
                                 "</tr></thead>"
                                 "<tbody><tr>"
                                 "<td style=\"text-align:left\">1</td>"
                                 "<td style=\"text-align:center\">2</td>"
                                 "<td style=\"text-align:right\">3</td>"
                                 "<td>4</td>"
                                 "</tr></tbody></table>",
                                 false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    REQUIRE(t->table.col_align.size() == 4);
    CHECK(t->table.col_align[0] == TableAlign::Left);
    CHECK(t->table.col_align[1] == TableAlign::Center);
    CHECK(t->table.col_align[2] == TableAlign::Right);
    CHECK(t->table.col_align[3] == TableAlign::Default);
}

TEST_CASE("blocks: legacy align attribute and justify handling", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><tr>"
                                 "<td align=\"right\">1</td>"
                                 "<td style=\"text-align:justify\">2</td>"
                                 "</tr></table>",
                                 false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    CHECK(t->table.col_align[0] == TableAlign::Right);
    CHECK(t->table.col_align[1] == TableAlign::Default); // justify → Default
}

TEST_CASE("blocks: a table between two paragraphs keeps block order", "[html_spans][blocks]")
{
    auto blocks =
        html_to_blocks("<p>before</p><table><tr><td>x</td></tr></table><p>after</p>", false);
    REQUIRE(blocks.size() == 3);
    CHECK(blocks[0].kind == BodyBlock::Kind::Paragraph);
    CHECK(joined_block_text(blocks[0]) == "before");
    CHECK(blocks[1].kind == BodyBlock::Kind::Table);
    CHECK(blocks[2].kind == BodyBlock::Kind::Paragraph);
    CHECK(joined_block_text(blocks[2]) == "after");
}

TEST_CASE("blocks: inline formatting and links survive inside table cells", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><tr>"
                                 "<td>plain <b>bold</b> <code>x</code></td>"
                                 "<td><a href=\"https://example.com\">link</a></td>"
                                 "</tr></table>",
                                 false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    REQUIRE(t->table.rows.size() == 1);
    const auto& c0 = t->table.rows[0][0].spans;
    bool has_bold = false, has_code = false;
    for (const auto& sp : c0)
    {
        if (sp.bold)
        {
            has_bold = true;
        }
        if (sp.code)
        {
            has_code = true;
        }
    }
    CHECK(has_bold);
    CHECK(has_code);
    const auto& c1 = t->table.rows[0][1].spans;
    REQUIRE_FALSE(c1.empty());
    CHECK(c1[0].url == "https://example.com");
}

TEST_CASE("blocks: cell text is leading-trimmed like a block", "[html_spans][blocks]")
{
    // Leading CSS-collapsible whitespace inside a cell must be trimmed so the
    // four text backends agree on byte offsets (Qt strips block-start spaces;
    // Pango/CoreText/D2D do not). This mirrors commit_block().
    auto blocks = html_to_blocks("<table><tr><td>   hi</td><td>x</td></tr></table>", false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    REQUIRE_FALSE(t->table.rows[0][0].spans.empty());
    CHECK(t->table.rows[0][0].spans.front().text == "hi");
}

TEST_CASE("blocks: cell trailing newlines are trimmed", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><tr><td>hi<br></td><td>x</td></tr></table>", false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    REQUIRE_FALSE(t->table.rows[0][0].spans.empty());
    CHECK(t->table.rows[0][0].spans.back().text == "hi");
}

TEST_CASE("blocks: nested tables are flattened into the containing cell", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table><tr><td>outer "
                                 "<table><tr><td>inner</td></tr></table>"
                                 "</td></tr></table>",
                                 false);
    // Exactly one Table block; the inner text is absorbed into the outer cell.
    int n_tables = 0;
    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::Table)
        {
            ++n_tables;
        }
    }
    CHECK(n_tables == 1);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    CHECK(cell_text(t->table.rows[0][0]).find("outer") != std::string::npos);
    CHECK(cell_text(t->table.rows[0][0]).find("inner") != std::string::npos);
}

TEST_CASE("blocks: an empty table emits no block", "[html_spans][blocks]")
{
    auto blocks = html_to_blocks("<table></table>", false);
    CHECK(find_block(blocks, BodyBlock::Kind::Table) == nullptr);
}

namespace
{
// Sum of rows * cols over every Table block.
std::size_t total_table_cells(const std::vector<BodyBlock>& blocks)
{
    std::size_t n = 0;
    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::Table)
        {
            n += b.table.rows.size() * b.table.col_align.size();
        }
    }
    return n;
}

std::size_t count_ellipsis_paragraphs(const std::vector<BodyBlock>& blocks)
{
    std::size_t n = 0;
    for (const auto& b : blocks)
    {
        if (b.kind == BodyBlock::Kind::Paragraph && joined_block_text(b) == "\xE2\x80\xA6")
        {
            ++n;
        }
    }
    return n;
}
} // namespace

TEST_CASE("blocks: an over-wide, over-long table is capped", "[html_spans][blocks]")
{
    std::string html = "<table><tr>";
    for (int i = 0; i < 200; ++i)
    {
        html += "<td>x</td>";
    }
    html += "</tr>";
    for (int i = 0; i < 3000; ++i)
    {
        html += "<tr><td>y</td></tr>";
    }
    html += "</table>";

    auto blocks = html_to_blocks(html, false);
    REQUIRE(blocks.size() == 2);
    const BodyBlock& t = blocks[0];
    REQUIRE(t.kind == BodyBlock::Kind::Table);
    CHECK(t.table.col_align.size() == tesseract::views::kMaxTableCols);
    for (const auto& row : t.table.rows)
    {
        CHECK(row.size() == t.table.col_align.size());
    }
    CHECK(t.table.rows.size() * t.table.col_align.size() <= tesseract::views::kMaxTableCells);
    CHECK(blocks[1].kind == BodyBlock::Kind::Paragraph);
    CHECK(joined_block_text(blocks[1]) == "\xE2\x80\xA6");
}

TEST_CASE("blocks: pathological table from a single small message stays bounded",
          "[html_spans][blocks]")
{
    std::string html = "<table><tr>";
    for (int i = 0; i < 8000; ++i)
    {
        html += "<td></td>";
    }
    html += "</tr>";
    for (int i = 0; i < 4000; ++i)
    {
        html += "<tr><td></td></tr>";
    }
    html += "</table>";

    auto blocks = html_to_blocks(html, false);
    CHECK(total_table_cells(blocks) <= tesseract::views::kMaxTableCells);
    CHECK(count_ellipsis_paragraphs(blocks) >= 1);
}

TEST_CASE("blocks: the table cell budget is shared across tables in one message",
          "[html_spans][blocks]")
{
    std::string one = "<table>";
    for (int r = 0; r < 100; ++r)
    {
        one += "<tr>";
        for (int c = 0; c < 64; ++c)
        {
            one += "<td>a</td>";
        }
        one += "</tr>";
    }
    one += "</table>";

    std::string html;
    for (int i = 0; i < 5; ++i)
    {
        html += one;
    }

    auto blocks = html_to_blocks(html, false);
    CHECK(total_table_cells(blocks) <= tesseract::views::kMaxTableCells);
    CHECK(count_ellipsis_paragraphs(blocks) >= 1);
}

TEST_CASE("blocks: header_rows never exceeds the kept rows", "[html_spans][blocks]")
{
    std::string html = "<table><thead>";
    for (int r = 0; r < 300; ++r)
    {
        html += "<tr>";
        for (int c = 0; c < 64; ++c)
        {
            html += "<th>h</th>";
        }
        html += "</tr>";
    }
    html += "</thead></table>";

    auto blocks = html_to_blocks(html, false);
    const BodyBlock* t = find_block(blocks, BodyBlock::Kind::Table);
    REQUIRE(t != nullptr);
    CHECK(t->table.header_rows >= 0);
    CHECK(static_cast<std::size_t>(t->table.header_rows) <= t->table.rows.size());
    CHECK(total_table_cells(blocks) <= tesseract::views::kMaxTableCells);
}

TEST_CASE("blocks: block content inside a cell stays in the cell", "[html_spans][blocks]")
{
    // The Matrix HTML subset permits <ul>/<p>/<blockquote> inside a <td>
    // (GFM never produces it). Their handlers must not commit_block()
    // mid-table and emit stray blocks before the Table.
    auto blocks = html_to_blocks("<p>before</p>"
                                 "<table><tr>"
                                 "<td><ul><li>a</li><li>b</li></ul></td>"
                                 "<td><p>one</p><p>two</p></td>"
                                 "</tr></table>"
                                 "<p>after</p>",
                                 false);

    REQUIRE(blocks.size() == 3);
    CHECK(blocks[0].kind == BodyBlock::Kind::Paragraph);
    CHECK(joined_block_text(blocks[0]) == "before");
    CHECK(blocks[1].kind == BodyBlock::Kind::Table);
    CHECK(blocks[2].kind == BodyBlock::Kind::Paragraph);
    CHECK(joined_block_text(blocks[2]) == "after");

    const BodyTable& t = blocks[1].table;
    REQUIRE(t.rows.size() == 1);
    REQUIRE(t.rows[0].size() == 2);
    const std::string c0 = cell_text(t.rows[0][0]);
    CHECK(c0.find("a\nb") != std::string::npos); // list items on their own lines
    const std::string c1 = cell_text(t.rows[0][1]);
    CHECK(c1.find("one") != std::string::npos);
    CHECK(c1.find("two") != std::string::npos);
}

TEST_CASE("blocks: link within a list item survives as a hyperlink span", "[html_spans][blocks]")
{
    auto blocks =
        html_to_blocks("<ul><li><a href=\"https://example.org\">link</a></li></ul>", false);
    const BodyBlock* item = find_block(blocks, BodyBlock::Kind::UnorderedItem);
    REQUIRE(item != nullptr);
    bool has_url = false;
    for (const auto& sp : item->spans)
    {
        if (!sp.url.empty())
        {
            has_url = true;
        }
    }
    CHECK(has_url);
}

TEST_CASE("blocks: indented list-item content has no leading space span", "[html_spans][blocks]")
{
    // Indented HTML whitespace (\n + spaces) between <li> and the first
    // inline element must be stripped so that all canvas backends share
    // the same byte offsets when painting span backgrounds.
    auto blocks =
        html_to_blocks("<ul><li>\n    <a href=\"https://example.org\"><code>abc</code></a>"
                       "\n</li></ul>",
                       false);
    const BodyBlock* item = find_block(blocks, BodyBlock::Kind::UnorderedItem);
    REQUIRE(item != nullptr);
    REQUIRE(!item->spans.empty());
    CHECK(item->spans.front().text.front() != ' ');
}

// ── <img data-mx-emoticon> (MSC2545 inline custom emoticon) ─────────────────

TEST_CASE("img: self-closed MSC2545 emoticon becomes an image span", "[html_spans][img]")
{
    auto s = html_to_spans("hi <img data-mx-emoticon src=\"mxc://x.org/abc\" alt=\":wave:\" "
                           "title=\":wave:\" height=\"32\"/> there",
                           false);
    bool found = false;
    for (const auto& sp : s)
    {
        if (sp.is_image)
        {
            found = true;
            CHECK(sp.image_mxc == "mxc://x.org/abc");
            CHECK(sp.image_alt == ":wave:");
            CHECK(sp.text.empty());
        }
    }
    CHECK(found);
}

TEST_CASE("img: bare (non-self-closed) MSC2545 emoticon is also recognised "
          "and does not corrupt later tag nesting",
          "[html_spans][img]")
{
    // A bare <img> (no trailing slash) must not be pushed onto the
    // formatting stack expecting a </img> that never arrives — confirmed by
    // checking that <b> after it still toggles bold correctly.
    auto s = html_to_spans("<img data-mx-emoticon src=\"mxc://x.org/abc\" alt=\":wave:\"> "
                           "<b>bold</b> plain",
                           false);
    bool found_image = false;
    bool found_bold = false;
    bool found_plain = false;
    for (const auto& sp : s)
    {
        if (sp.is_image)
        {
            found_image = true;
            CHECK(sp.image_mxc == "mxc://x.org/abc");
        }
        if (sp.bold && sp.text == "bold")
        {
            found_bold = true;
        }
        if (!sp.bold && sp.text.find("plain") != std::string::npos)
        {
            found_plain = true;
        }
    }
    CHECK(found_image);
    CHECK(found_bold);
    CHECK(found_plain);
}

TEST_CASE("img: without data-mx-emoticon falls back to alt text", "[html_spans][img]")
{
    auto s = html_to_spans("<img src=\"mxc://x.org/abc\" alt=\"a plain image\"/>", false);
    for (const auto& sp : s)
    {
        CHECK_FALSE(sp.is_image);
    }
    CHECK(joined_text(s).find("a plain image") != std::string::npos);
}

TEST_CASE("img: a block-leading emoticon (no preceding text, no <p> "
          "wrapper) is not silently dropped by commit_block()'s leading-"
          "whitespace trim",
          "[html_spans][img][blocks]")
{
    // Regression test for a real Element-sent message: commit_block() trims
    // CSS-collapsible leading whitespace from the first span in a block by
    // checking find_first_not_of(' ') == npos — which an EMPTY string also
    // satisfies vacuously, so an image span (legitimately empty text) with
    // nothing before it was being erased outright before ever reaching
    // paint.
    auto blocks =
        html_to_blocks("<img data-mx-emoticon "
                       "src=\"mxc://gnomos.org/7237e619d21c4054078c8bf4c915574705d69081\" "
                       "alt=\":cacodemon:\" title=\":cacodemon:\" height=\"32\"/> oh",
                       false);
    REQUIRE(!blocks.empty());
    bool found_image = false;
    for (auto& b : blocks)
    {
        for (auto& sp : b.spans)
        {
            if (sp.is_image)
            {
                found_image = true;
            }
        }
    }
    CHECK(found_image);
}

TEST_CASE("img: non-mxc src is rejected even with data-mx-emoticon", "[html_spans][img]")
{
    auto s = html_to_spans("<img data-mx-emoticon src=\"https://evil.example/x.png\" "
                           "alt=\":wave:\"/>",
                           false);
    for (const auto& sp : s)
    {
        CHECK_FALSE(sp.is_image);
    }
    CHECK(joined_text(s).find(":wave:") != std::string::npos);
}

TEST_CASE("img: alt falls back to title when alt is absent", "[html_spans][img]")
{
    auto s =
        html_to_spans("<img data-mx-emoticon src=\"mxc://x.org/abc\" title=\":smile:\"/>", false);
    bool found = false;
    for (const auto& sp : s)
    {
        if (sp.is_image)
        {
            found = true;
            CHECK(sp.image_alt == ":smile:");
        }
    }
    CHECK(found);
}

TEST_CASE("img: recognised inside html_to_blocks paragraphs too", "[html_spans][img][blocks]")
{
    auto blocks = html_to_blocks("<p>hi <img data-mx-emoticon src=\"mxc://x.org/abc\" "
                                 "alt=\":wave:\"/></p>",
                                 false);
    const BodyBlock* p = find_block(blocks, BodyBlock::Kind::Paragraph);
    REQUIRE(p != nullptr);
    bool found = false;
    for (const auto& sp : p->spans)
    {
        if (sp.is_image)
        {
            found = true;
        }
    }
    CHECK(found);
}

// ── is_emoji_only / segment_emoji_runs / find_emoji_byte_ranges ───────────

using tesseract::views::find_emoji_byte_ranges;
using tesseract::views::is_emoji_only;
using tesseract::views::is_emoji_only_spans;
using tesseract::views::segment_emoji_runs;

TEST_CASE("is_emoji_only: single emoji is emoji-only", "[html_spans][emoji]")
{
    CHECK(is_emoji_only("\xF0\x9F\x98\x80")); // 😀
}

TEST_CASE("is_emoji_only: ZWJ family sequence is emoji-only", "[html_spans][emoji]")
{
    // 👨‍👩‍👧‍👦
    CHECK(is_emoji_only("\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9\xE2\x80"
                        "\x8D\xF0\x9F\x91\xA7\xE2\x80\x8D\xF0\x9F\x91\xA6"));
}

TEST_CASE("is_emoji_only: skin-tone modifier is emoji-only", "[html_spans][emoji]")
{
    CHECK(is_emoji_only("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD")); // 👍🏽
}

TEST_CASE("is_emoji_only: keycap sequence is emoji-only", "[html_spans][emoji]")
{
    CHECK(is_emoji_only("1\xEF\xB8\x8F\xE2\x83\xA3")); // 1️⃣
}

TEST_CASE("is_emoji_only: emoji with surrounding whitespace still emoji-only",
          "[html_spans][emoji]")
{
    CHECK(is_emoji_only("  \xF0\x9F\x98\x80  \t\n"));
}

TEST_CASE("is_emoji_only: mixed text and emoji is not emoji-only", "[html_spans][emoji]")
{
    CHECK_FALSE(is_emoji_only("hi \xF0\x9F\x98\x80"));
}

TEST_CASE("is_emoji_only: text dingbats are not emoji, emoji dingbats are", "[html_spans][emoji]")
{
    CHECK_FALSE(is_emoji_only("\xE2\x9C\xBF")); // ✿ U+273F
    CHECK_FALSE(is_emoji_only("\xE2\x97\x86")); // ◆ U+25C6
    CHECK(is_emoji_only("\xE2\x9D\xA4"));       // ❤ U+2764
    CHECK(is_emoji_only("\xE2\xAD\x90"));       // ⭐ U+2B50
}

TEST_CASE("is_emoji_only: bare digit is not emoji-only", "[html_spans][emoji]")
{
    CHECK_FALSE(is_emoji_only("1"));
}

TEST_CASE("is_emoji_only: plain text is not emoji-only", "[html_spans][emoji]")
{
    CHECK_FALSE(is_emoji_only("hello"));
}

TEST_CASE("is_emoji_only: empty string is not emoji-only", "[html_spans][emoji]")
{
    CHECK_FALSE(is_emoji_only(""));
}

TEST_CASE("is_emoji_only: whitespace-only string is not emoji-only", "[html_spans][emoji]")
{
    CHECK_FALSE(is_emoji_only("   \t\n"));
}

TEST_CASE("is_emoji_cluster: toned, VS16, ZWJ and keycap clusters are emoji", "[html_spans][emoji]")
{
    CHECK(tk::is_emoji_cluster("\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD"));             // 👍🏽
    CHECK(tk::is_emoji_cluster("\xE2\x9D\xA4\xEF\xB8\x8F"));                     // ❤️
    CHECK(tk::is_emoji_cluster("\xF0\x9F\x91\xA9\xE2\x80\x8D\xF0\x9F\x92\xBB")); // 👩‍💻
    CHECK(tk::is_emoji_cluster("1\xEF\xB8\x8F\xE2\x83\xA3"));                    // 1️⃣
}

TEST_CASE("is_emoji_cluster: letters, combining marks and lone modifiers "
          "are not emoji",
          "[html_spans][emoji]")
{
    CHECK_FALSE(tk::is_emoji_cluster("e\xCC\x81")); // e + U+0301
    CHECK_FALSE(tk::is_emoji_cluster("1"));
    CHECK_FALSE(tk::is_emoji_cluster("\xF0\x9F\x8F\xBD")); // lone 🏽
    CHECK_FALSE(tk::is_emoji_cluster("\n"));
    CHECK_FALSE(tk::is_emoji_cluster(""));
}

TEST_CASE("is_emoji_only_spans: custom-emoticon-only span list is emoji-only",
          "[html_spans][emoji]")
{
    tk::TextSpan img;
    img.is_image = true;
    img.image_mxc = "mxc://example.org/party";
    img.image_alt = ":party:";
    CHECK(is_emoji_only_spans({img}));
}

TEST_CASE("is_emoji_only_spans: custom emoji with whitespace text between "
          "spans is emoji-only",
          "[html_spans][emoji]")
{
    tk::TextSpan img;
    img.is_image = true;
    tk::TextSpan ws;
    ws.text = "  \n";
    CHECK(is_emoji_only_spans({img, ws, img}));
}

TEST_CASE("is_emoji_only_spans: native + custom emoji mixed, no other text, "
          "is emoji-only",
          "[html_spans][emoji]")
{
    tk::TextSpan native;
    native.text = "\xF0\x9F\x98\x80"; // 😀
    tk::TextSpan img;
    img.is_image = true;
    CHECK(is_emoji_only_spans({native, img}));
}

TEST_CASE("is_emoji_only_spans: custom emoji alongside real text is not "
          "emoji-only",
          "[html_spans][emoji]")
{
    tk::TextSpan img;
    img.is_image = true;
    tk::TextSpan text;
    text.text = "nice one";
    CHECK_FALSE(is_emoji_only_spans({img, text}));
}

TEST_CASE("is_emoji_only_spans: a mention pill is not emoji-only", "[html_spans][emoji]")
{
    tk::TextSpan img;
    img.is_image = true;
    tk::TextSpan pill;
    pill.is_image = true;
    pill.pill_kind = tk::PillKind::User;
    CHECK_FALSE(is_emoji_only_spans({img, pill}));
}

TEST_CASE("is_emoji_only_spans: empty span list is not emoji-only", "[html_spans][emoji]")
{
    CHECK_FALSE(is_emoji_only_spans({}));
}

TEST_CASE("segment_emoji_runs: plain text stays a single unsplit span", "[html_spans][emoji]")
{
    tk::TextSpan src;
    src.text = "hello";
    auto out = segment_emoji_runs(src);
    REQUIRE(out.size() == 1);
    CHECK(out[0].text == "hello");
    CHECK_FALSE(out[0].is_emoji_run);
}

TEST_CASE("segment_emoji_runs: emoji-only text is a single tagged span", "[html_spans][emoji]")
{
    tk::TextSpan src;
    src.text = "\xF0\x9F\x98\x80"; // 😀
    auto out = segment_emoji_runs(src);
    REQUIRE(out.size() == 1);
    CHECK(out[0].text == src.text);
    CHECK(out[0].is_emoji_run);
}

TEST_CASE("segment_emoji_runs: mixed text splits into text/emoji sub-spans", "[html_spans][emoji]")
{
    tk::TextSpan src;
    src.text = "hi \xF0\x9F\x98\x80 there"; // "hi 😀 there"
    auto out = segment_emoji_runs(src);
    REQUIRE(out.size() == 3);
    CHECK(out[0].text == "hi ");
    CHECK_FALSE(out[0].is_emoji_run);
    CHECK(out[1].text == "\xF0\x9F\x98\x80");
    CHECK(out[1].is_emoji_run);
    CHECK(out[2].text == " there");
    CHECK_FALSE(out[2].is_emoji_run);
}

TEST_CASE("segment_emoji_runs: multiple emoji runs are each tagged", "[html_spans][emoji]")
{
    tk::TextSpan src;
    src.text = "\xF0\x9F\x98\x80 hi \xF0\x9F\x8E\x89"; // "😀 hi 🎉"
    auto out = segment_emoji_runs(src);
    REQUIRE(out.size() == 3);
    CHECK(out[0].is_emoji_run);
    CHECK_FALSE(out[1].is_emoji_run);
    CHECK(out[2].is_emoji_run);
}

TEST_CASE("segment_emoji_runs: code spans are never split", "[html_spans][emoji]")
{
    tk::TextSpan src;
    src.text = "x \xF0\x9F\x98\x80 y";
    src.code = true;
    auto out = segment_emoji_runs(src);
    REQUIRE(out.size() == 1);
    CHECK(out[0].text == src.text);
    CHECK_FALSE(out[0].is_emoji_run);
}

TEST_CASE("segment_emoji_runs: code_block spans are never split", "[html_spans][emoji]")
{
    tk::TextSpan src;
    src.text = "x \xF0\x9F\x98\x80 y";
    src.code_block = true;
    auto out = segment_emoji_runs(src);
    REQUIRE(out.size() == 1);
    CHECK(out[0].text == src.text);
    CHECK_FALSE(out[0].is_emoji_run);
}

TEST_CASE("segment_emoji_runs: non-emoji formatting is inherited by sub-spans",
          "[html_spans][emoji]")
{
    tk::TextSpan src;
    src.text = "hi \xF0\x9F\x98\x80";
    src.bold = true;
    src.url = "https://example.org";
    auto out = segment_emoji_runs(src);
    REQUIRE(out.size() == 2);
    for (const auto& sp : out)
    {
        CHECK(sp.bold);
        CHECK(sp.url == "https://example.org");
    }
}

TEST_CASE("find_emoji_byte_ranges: empty string yields no ranges", "[html_spans][emoji]")
{
    CHECK(find_emoji_byte_ranges("").empty());
}

TEST_CASE("find_emoji_byte_ranges: plain text yields no ranges", "[html_spans][emoji]")
{
    CHECK(find_emoji_byte_ranges("hello").empty());
}

TEST_CASE("find_emoji_byte_ranges: single emoji yields one full-string range",
          "[html_spans][emoji]")
{
    const std::string s = "\xF0\x9F\x98\x80"; // 😀, 4 bytes
    auto ranges = find_emoji_byte_ranges(s);
    REQUIRE(ranges.size() == 1);
    CHECK(ranges[0].start_byte == 0);
    CHECK(ranges[0].end_byte == s.size());
}

TEST_CASE("find_emoji_byte_ranges: mixed text yields byte-accurate ranges", "[html_spans][emoji]")
{
    const std::string s = "hi \xF0\x9F\x98\x80 there"; // "hi 😀 there"
    auto ranges = find_emoji_byte_ranges(s);
    REQUIRE(ranges.size() == 1);
    CHECK(ranges[0].start_byte == 3);
    CHECK(ranges[0].end_byte == 7); // "hi " is 3 bytes, emoji is 4 bytes
    CHECK(s.substr(ranges[0].start_byte, ranges[0].end_byte - ranges[0].start_byte) ==
          "\xF0\x9F\x98\x80");
}

TEST_CASE("utf16_indices_for_byte_offsets: maps ASCII, BMP and astral text in one pass",
          "[html_spans][emoji]")
{
    // "a" (1 byte, 1 unit), "é" (2 bytes, 1 unit), "😀" (4 bytes, 2 units), "b".
    const std::string s = "a\xC3\xA9\xF0\x9F\x98\x80"
                          "b";
    using tk::utf16_indices_for_byte_offsets;
    // Out of order, with one past the end: results follow the request order.
    CHECK(utf16_indices_for_byte_offsets(s, {7, 0, 3, 1, 8, 99}) ==
          std::vector<std::size_t>{4, 0, 2, 1, 5, 5});
    // Inside the emoji's code point: maps to the index just after it.
    CHECK(utf16_indices_for_byte_offsets(s, {5}) == std::vector<std::size_t>{4});
    CHECK(utf16_indices_for_byte_offsets("", {0, 3}) == std::vector<std::size_t>{0, 0});
}

TEST_CASE("find_emoji_byte_ranges: multiple runs are returned in order", "[html_spans][emoji]")
{
    const std::string s = "\xF0\x9F\x98\x80 hi \xF0\x9F\x8E\x89"; // "😀 hi 🎉"
    auto ranges = find_emoji_byte_ranges(s);
    REQUIRE(ranges.size() == 2);
    CHECK(ranges[0].start_byte < ranges[1].start_byte);
    CHECK(ranges[0].end_byte <= ranges[1].start_byte);
}

TEST_CASE("neutralize_literal_carriers turns a literal U+FFFC in text into U+FFFD", "[html_spans]")
{
    using tesseract::views::neutralize_literal_carriers;
    tk::TextSpan text;
    text.text = "a\xEF\xBF\xBC"
                "b\xEF\xBF\xBC";
    tk::TextSpan pill;
    pill.is_image = true; // an image span's carrier is filled in later
    std::vector<tk::TextSpan> spans{text, pill};

    neutralize_literal_carriers(spans);

    CHECK(spans[0].text == "a\xEF\xBF\xBD"
                           "b\xEF\xBF\xBD");
    CHECK(spans[1].is_image);
    CHECK(spans[1].text.empty());
}

TEST_CASE("autolink: a bare URL in formatted_body becomes a link", "[html_spans][autolink]")
{
    auto s = html_to_spans("see https://example.org/p/1 now", false);
    REQUIRE(s.size() == 3);
    CHECK(s[0].text == "see ");
    CHECK(s[1].text == "https://example.org/p/1");
    CHECK(s[1].url == "https://example.org/p/1");
    CHECK(s[2].url.empty());
}

TEST_CASE("autolink: a bare URL in a block body becomes a link", "[html_spans][autolink]")
{
    auto b = html_to_blocks("<ul><li>go to https://example.org</li></ul>", false);
    bool found = false;
    for (const auto& blk : b)
    {
        found = found || any_link(blk.spans);
    }
    CHECK(found);
}

TEST_CASE("autolink: URLs in <a> and <code> keep their existing treatment",
          "[html_spans][autolink]")
{
    auto a = html_to_spans("<a href=\"https://a.example\">https://b.example</a>", false);
    REQUIRE(a.size() == 1);
    CHECK(a[0].url == "https://a.example");

    auto c = html_to_spans("<code>https://example.org</code>", false);
    CHECK_FALSE(any_link(c));
}

TEST_CASE("first_preview_url: an autolinked bare URL is previewed", "[html_spans][url_preview]")
{
    CHECK(first_preview_url("see <a href=\"https://example.org/\">example.org</a>",
                            "see example.org") == "https://example.org/");
    CHECK(first_preview_url("<a href=\"https://e.org/?a=1&amp;b=2\">"
                            "https://e.org/?a=1&amp;b=2</a>",
                            "https://e.org/?a=1&b=2") == "https://e.org/?a=1&b=2");
    CHECK(first_preview_url("", "go to https://example.org now") == "https://example.org");
}

TEST_CASE("first_preview_url: an embedded link is not previewed", "[html_spans][url_preview]")
{
    CHECK(first_preview_url("read <a href=\"https://example.org\">the docs</a>",
                            "read [the docs](https://example.org)")
              .empty());
    // Another client's plain fallback that spells the URL out.
    CHECK(first_preview_url("read <a href=\"https://example.org\">the docs</a>",
                            "read the docs (https://example.org)")
              .empty());
}

TEST_CASE("first_preview_url: a bare URL next to an embedded link wins",
          "[html_spans][url_preview]")
{
    CHECK(first_preview_url("<a href=\"https://a.example\">docs</a> and "
                            "<a href=\"https://b.example\">https://b.example</a>",
                            "[docs](https://a.example) and https://b.example") ==
          "https://b.example");
    // A formatted_body that left the bare URL unlinked falls back to the body.
    CHECK(first_preview_url("<a href=\"https://a.example\">docs</a> and https://b.example",
                            "[docs](https://a.example) and https://b.example") ==
          "https://b.example");
}

TEST_CASE("first_preview_url: code and matrix.to links are not previewed",
          "[html_spans][url_preview]")
{
    CHECK(first_preview_url("<code><a href=\"https://e.org\">https://e.org</a></code>",
                            "`https://e.org`")
              .empty());
    CHECK(first_preview_url("<a href=\"https://matrix.to/#/!r:s\">"
                            "https://matrix.to/#/!r:s</a>",
                            "https://matrix.to/#/!r:s")
              .empty());
}

TEST_CASE("blocks: a long run of blank leading spans is trimmed away", "[html_spans][blocks]")
{
    std::string html;
    for (int i = 0; i < 20000; ++i)
    {
        html += "<b> </b><i> </i>";
    }
    html += "<u>hello</u>";
    const auto blocks = html_to_blocks(html, false);
    REQUIRE(blocks.size() == 1);
    std::string text;
    for (const auto& sp : blocks[0].spans)
    {
        text += sp.text;
    }
    CHECK(text == "hello");
}

TEST_CASE("html_to_blocks makes a top-level <hr> a rule block", "[html][blocks]")
{
    using tesseract::views::BodyBlock;
    for (const char* html : {"<p>a</p><hr><p>b</p>", "<p>a</p>\n<hr />\n<p>b</p>"})
    {
        const auto blocks = tesseract::views::html_to_blocks(html);
        REQUIRE(blocks.size() == 3);
        CHECK(blocks[1].kind == BodyBlock::Kind::Rule);
        CHECK(blocks[1].spans.empty());
        CHECK(blocks[2].kind == BodyBlock::Kind::Paragraph);
        REQUIRE_FALSE(blocks[2].spans.empty());
        CHECK(blocks[2].spans.front().text.find('b') != std::string::npos);
    }
    // Inside a quote the quote carries on.
    const auto quoted = tesseract::views::html_to_blocks("<blockquote>a<hr>b</blockquote>");
    REQUIRE(quoted.size() == 1);
    CHECK(quoted[0].kind == BodyBlock::Kind::Blockquote);
}

TEST_CASE("splitting a long message doesn't keep a full copy in every piece", "[html_spans]")
{
    std::string body;
    for (int i = 0; i < 2000; ++i)
    {
        body += "@room http://a.io ";
    }
    const auto spans = tesseract::views::html_to_spans(body, false);
    std::size_t held = 0;
    for (const auto& sp : spans)
    {
        held += sp.text.capacity();
    }
    CHECK(held < 4 * body.size());
}

TEST_CASE("a message has a bounded number of spans and spoiler reason", "[html_spans]")
{
    std::string html = "<span data-mx-spoiler=\"" + std::string(5000, 'r') + "\">";
    for (int i = 0; i < 3000; ++i)
    {
        html += "<b>a</b>b";
    }
    html += "</span>";
    const auto spans = tesseract::views::html_to_spans(html, false);
    REQUIRE(spans.size() <= 1000);
    std::size_t text = 0;
    for (const auto& sp : spans)
    {
        text += sp.text.size();
        CHECK(sp.spoiler); // folding the tail must not reveal it
        CHECK(sp.spoiler_reason.size() <= 256);
    }
    CHECK(text == 6000);
}

TEST_CASE("a link's address has its entities decoded", "[html_spans]")
{
    const auto spans =
        tesseract::views::html_to_spans("<a href=\"https://x.org/?a=1&amp;b=2\">report</a>", false);
    REQUIRE_FALSE(spans.empty());
    CHECK(spans.front().url == "https://x.org/?a=1&b=2");
}

TEST_CASE("a spoiler hides its emoticons and links", "[html_spans][spoiler]")
{
    const std::string html =
        "<span data-mx-spoiler>the end https://example.com/ending "
        "<img data-mx-emoticon src=\"mxc://x/y\" alt=\":y:\"></span> see https://example.org/ok";
    bool seen = false;
    for (const auto& sp : tesseract::views::html_to_spans(html, false))
    {
        if (sp.is_image)
        {
            seen = true;
            CHECK(sp.spoiler);
        }
    }
    CHECK(seen);
    CHECK(tesseract::views::first_preview_url(html, "https://example.com/ending") ==
          "https://example.org/ok");

    tesseract::views::MessageRowData m;
    m.formatted_body = "Bob dies: <span data-mx-spoiler>on page 3</span>";
    m.body = "Bob dies: on page 3";
    const auto hidden = tesseract::views::message_access_body(m, /*hide_spoilers=*/true);
    CHECK(hidden.find("page 3") == std::string::npos);
    CHECK(hidden.find("Bob dies:") != std::string::npos);
    CHECK(tesseract::views::message_access_body(m) == m.body);
}

TEST_CASE("a spoiler holding formatting and a link is one hidden run", "[html_spans][spoiler]")
{
    auto spans = html_to_spans("x <span data-mx-spoiler>a <b>b</b> https://x.org c</span> y");
    tesseract::views::merge_spoiler_runs(spans);
    int hidden = 0;
    for (const auto& s : spans)
    {
        hidden += s.spoiler ? 1 : 0;
    }
    CHECK(hidden == 1);
}

namespace
{
std::string joined(const std::vector<tk::TextSpan>& spans)
{
    std::string out;
    for (const auto& s : spans)
    {
        out += s.text;
    }
    return out;
}
} // namespace

TEST_CASE("text after a code block or a list stays inside its quote", "[html_spans][block]")
{
    for (const char* html : {"<blockquote><pre><code>x</code></pre>tail</blockquote>",
                             "<blockquote><ul><li>a</li></ul>tail</blockquote>",
                             "<blockquote><h1>h</h1>tail</blockquote>"})
    {
        const auto blocks = html_to_blocks(html);
        REQUIRE_FALSE(blocks.empty());
        CHECK(blocks.back().kind == BodyBlock::Kind::Blockquote);
        CHECK(joined(blocks.back().spans) == "tail");
    }
}

TEST_CASE("a list item holding only code is one numbered block", "[html_spans][block]")
{
    const auto blocks = html_to_blocks("<ol><li><pre><code>x</code></pre></li></ol>");
    REQUIRE(blocks.size() == 1);
    CHECK(blocks[0].kind == BodyBlock::Kind::OrderedItem);
    CHECK(joined(blocks[0].spans) == "x");
}

TEST_CASE("inline code keeps its whitespace", "[html_spans]")
{
    CHECK(joined(html_to_spans("<code>a  b</code>")) == "a  b");
    CHECK(joined(html_to_blocks("<code>a  b</code>").at(0).spans) == "a  b");
}

TEST_CASE("divs, summaries and the first paragraph start new lines", "[html_spans]")
{
    CHECK(joined(html_to_spans("text<p>para</p>")).starts_with("text\npara"));
    CHECK(joined(html_to_spans("<div>a</div><div>b</div>")).starts_with("a\nb"));
    CHECK(joined(html_to_spans("<details><summary>s</summary>d</details>")).starts_with("s\nd"));
}

TEST_CASE("a table caption is kept", "[html_spans][block]")
{
    const auto blocks =
        html_to_blocks("<table><caption>Title</caption><tr><td>1</td></tr></table>");
    REQUIRE(blocks.size() == 2);
    CHECK(joined(blocks[0].spans) == "Title");
}

TEST_CASE("a slash in an unquoted attribute does not self-close", "[html_spans]")
{
    CHECK(joined(html_to_spans("<b title=a/b>x</b>y")) == "xy");
}

TEST_CASE("only matrix.to itself is treated as a permalink", "[html_spans]")
{
    CHECK(tesseract::views::first_preview_url(
              "<a href=\"https://matrix.tools/x\">https://matrix.tools/x</a>", "") ==
          "https://matrix.tools/x");
}
