#include "MessageListView.h"
#include "platform/timezone.h"
#include "views/poll_logic.h"
#include "views/sdk_text.h"
#include "views/send_block.h"
#include "SlashCommands.h"
#include "StateEventPhrases.h"
#include "format.h"
#include "html_spans.h"
#include "IrcFormat.h"
#include "MessageRowGeometry.h"
#include "PopupMenu.h"
#include "map_tiles.h"
#include "media_utils.h"
#include "shortcut_registry.h"

#include "icons.h"
#include "tk/animator.h"
#include "tk/hash_combine.h"
#include "tk/i18n.h"
#include "tk/loading_spinner.h"
#include "tk/pill.h"
#include "tk/siphash.h"
#include "tk/svg.h"
#include "tk/theme.h"
#include <tesseract/client.h>
#include <tesseract/settings.h>
#include <tesseract/visual.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace tesseract::views
{

// ── Multi-click selection helpers ────────────────────────────────────────────

static std::string spans_to_plain(const std::vector<tk::TextSpan>& spans)
{
    std::string out;
    for (const auto& s : spans)
    {
        out += s.is_image ? s.image_alt : s.text;
    }
    return out;
}

// Locate the table cell under `world` within a Table section. Returns the
// cell (or nullptr) and, via `local_out`, the point in the cell layout's own
// coordinate space (text_dx removed).
static const TableCellBox* table_cell_at(const SectionLayout& sec, tk::Point world,
                                         tk::Point& local_out)
{
    for (const auto& cb : sec.cells)
    {
        const float rx = sec.origin.x + cb.rect.x;
        const float ry = sec.origin.y + cb.rect.y;
        if (world.x >= rx && world.x < rx + cb.rect.w && world.y >= ry && world.y < ry + cb.rect.h)
        {
            local_out = {world.x - rx - cb.text_dx, world.y - ry};
            return &cb;
        }
    }
    return nullptr;
}

// The cell at (row, col) within a Table section, or nullptr.
static const TableCellBox* cell_of(const SectionLayout& sec, int row, int col)
{
    for (const auto& cb : sec.cells)
    {
        if (cb.row == row && cb.col == col)
        {
            return &cb;
        }
    }
    return nullptr;
}

// The full bounding box of a Table section in world space.
static tk::Rect table_bounds(const SectionLayout& sec)
{
    if (sec.col_w.empty())
    {
        return {};
    }
    const float w = sec.col_x.back() + sec.col_w.back() + kTableBorder;
    return {sec.origin.x, sec.origin.y, w, sec.height};
}

// Row/column band a world point falls into, clamped to the grid — so a drag
// that leaves the table still resolves to an edge cell.
static std::pair<int, int> table_row_col_at(const SectionLayout& sec, tk::Point world)
{
    const int nr = static_cast<int>(sec.row_h.size());
    const int nc = static_cast<int>(sec.col_w.size());
    const float ly = world.y - sec.origin.y;
    const float lx = world.x - sec.origin.x;
    int row = nr - 1;
    for (int r = 0; r < nr; ++r)
    {
        if (ly < sec.row_y[r] + sec.row_h[r])
        {
            row = r;
            break;
        }
    }
    int col = nc - 1;
    for (int c = 0; c < nc; ++c)
    {
        if (lx < sec.col_x[c] + sec.col_w[c])
        {
            col = c;
            break;
        }
    }
    return {std::clamp(row, 0, std::max(0, nr - 1)), std::clamp(col, 0, std::max(0, nc - 1))};
}

// Long code blocks: more than kCodeCollapseMinLines lines collapse to their
// first kCodeCollapsedLines with an Expand / Collapse button below the panel.
constexpr int kCodeCollapseMinLines = 15;
constexpr int kCodeCollapsedLines = 10;
constexpr float kCodePanelPad = 4.0f;  // code_bg panel overhang, top/bottom
constexpr float kCodeToggleGap = 4.0f; // panel bottom to button top
constexpr float kCodeTogglePadX = 12.0f;
constexpr float kCodeTogglePadY = 4.0f;

// True when every span of a (non-empty) block is fenced-code text.
static bool is_code_block_spans(const std::vector<tk::TextSpan>& spans)
{
    if (spans.empty())
    {
        return false;
    }
    for (const auto& sp : spans)
    {
        if (!sp.code_block)
        {
            return false;
        }
    }
    return true;
}

// For a shaped code block with more than kCodeCollapseMinLines VISUAL (wrapped)
// lines, the y of the top of line kCodeCollapsedLines + 1, i.e. the height of
// the collapsed head; -1 when the block is short.
static float code_collapse_clip_h(const std::vector<tk::TextSpan>& spans, tk::TextLayout& layout)
{
    int len = 0;
    for (const auto& sp : spans)
    {
        len += static_cast<int>(sp.text.size());
    }
    std::vector<float> tops;
    for (const tk::Rect& r : layout.selection_rects(0, len))
    {
        tops.push_back(r.y);
    }
    std::sort(tops.begin(), tops.end());
    std::vector<float> lines;
    for (float t : tops)
    {
        if (lines.empty() || t - lines.back() > 1.0f)
        {
            lines.push_back(t);
        }
    }
    if (static_cast<int>(lines.size()) <= kCodeCollapseMinLines)
    {
        return -1.0f;
    }
    return lines[static_cast<std::size_t>(kCodeCollapsedLines)];
}

// Height of a section's selectable/hit-testable text: a collapsed code block
// only exposes its visible head, and a code block's `height` also covers the
// Expand / Collapse button row.
static float section_text_h(const SectionLayout& sec)
{
    if (sec.code_block < 0)
    {
        return sec.height;
    }
    return sec.collapsed ? sec.clip_h : sec.layout->measure().h;
}

// The Expand / Collapse button under the pointer, if any (needs the
// paint-stamped section origins).
static const SectionLayout* code_toggle_at(const LinkLayout& le, tk::Point world)
{
    for (const auto& sec : le.sections)
    {
        if (sec.code_block < 0)
        {
            continue;
        }
        const tk::Rect r{sec.origin.x + sec.toggle_btn.x, sec.origin.y + sec.toggle_btn.y,
                         sec.toggle_btn.w, sec.toggle_btn.h};
        if (rect_contains(r, world))
        {
            return &sec;
        }
    }
    return nullptr;
}

// Section-aware hit-testing: check sections first, fall back to flat layout.
static std::string link_at_world(const LinkLayout& le, tk::Point world)
{
    if (!le.sections.empty())
    {
        for (const auto& sec : le.sections)
        {
            if (sec.kind == BodyBlock::Kind::Table)
            {
                tk::Point ll{};
                const TableCellBox* cb = table_cell_at(sec, world, ll);
                if (cb && cb->layout)
                {
                    std::string url = cb->layout->link_at(ll);
                    if (!url.empty())
                    {
                        return url;
                    }
                }
                continue;
            }
            if (!sec.layout)
            {
                continue;
            }
            tk::Point ll{world.x - sec.origin.x, world.y - sec.origin.y};
            if (ll.y < 0.0f || ll.y >= section_text_h(sec))
            {
                continue;
            }
            std::string url = sec.layout->link_at(ll);
            if (!url.empty())
            {
                return url;
            }
        }
        return {};
    }
    if (!le.layout)
    {
        return {};
    }
    tk::Point ll{world.x - le.origin.x, world.y - le.origin.y};
    // Qt's FuzzyHit hit-test (canvas_qpainter.cpp) matches the nearest
    // character regardless of distance, so an unbounded call here would
    // resolve clicks anywhere below a caption's origin (e.g. on the image
    // itself) to whatever link is nearest. Bound to the layout's own height,
    // matching the sections branch above.
    if (ll.y < 0.0f || ll.y >= le.layout->measure().h)
    {
        return {};
    }
    return le.layout->link_at(ll);
}

// Hit-test result for an inline MSC2545 custom emoji under the pointer:
// its world-space box and its ":shortcode:" text (TextSpan::image_alt).
// `shortcode` is empty when no emoji span is under the point.
struct EmojiHit
{
    tk::Rect rect;
    std::string shortcode;
};

// Section-aware hit-test mirroring paint_span_images' box walk: for each
// is_image span, look up its glyph box(es) via selection_rects() over the
// span's byte range and check whether `world` falls inside one.
static EmojiHit emoji_at_world(const LinkLayout& le, tk::Point world)
{
    auto scan = [&](const std::vector<tk::TextSpan>& spans, tk::TextLayout* layout,
                    tk::Point origin) -> EmojiHit
    {
        if (!layout)
        {
            return {};
        }
        int boff = 0;
        for (const auto& sp : spans)
        {
            int len = static_cast<int>(sp.text.size());
            if (sp.is_image && len > 0)
            {
                for (const tk::Rect& r : layout->selection_rects(boff, boff + len))
                {
                    tk::Rect world_r{r.x + origin.x, r.y + origin.y, r.w, r.h};
                    if (rect_contains(world_r, world))
                    {
                        return {world_r, sp.image_alt};
                    }
                }
            }
            boff += len;
        }
        return {};
    };

    if (!le.sections.empty())
    {
        for (const auto& sec : le.sections)
        {
            if (sec.kind == BodyBlock::Kind::Table)
            {
                for (const auto& cb : sec.cells)
                {
                    tk::Point o{sec.origin.x + cb.rect.x + cb.text_dx, sec.origin.y + cb.rect.y};
                    EmojiHit hit = scan(cb.spans, cb.layout.get(), o);
                    if (!hit.shortcode.empty())
                    {
                        return hit;
                    }
                }
                continue;
            }
            EmojiHit hit = scan(sec.spans, sec.layout.get(), sec.origin);
            if (!hit.shortcode.empty())
            {
                return hit;
            }
        }
        return {};
    }
    return scan(le.spans, le.layout.get(), le.origin);
}

// Hit-test result for an inline hyperlink span under the pointer: its
// world-space box, target URL, display text, and whether it's a
// matrix.to mention pill (PillKind::User/Room/Event).
struct LinkHit
{
    tk::Rect rect;
    std::string url;
    std::string text;
    bool is_mention = false;
};

// Section-aware hit-test mirroring emoji_at_world's box walk, but scanning
// for TextSpan::url (any span with a non-empty link target) instead of
// TextSpan::is_image.
static LinkHit link_span_at_world(const LinkLayout& le, tk::Point world)
{
    auto scan = [&](const std::vector<tk::TextSpan>& spans, tk::TextLayout* layout,
                    tk::Point origin) -> LinkHit
    {
        if (!layout)
        {
            return {};
        }
        int boff = 0;
        for (const auto& sp : spans)
        {
            int len = static_cast<int>(sp.text.size());
            if (!sp.url.empty())
            {
                for (const tk::Rect& r : layout->selection_rects(boff, boff + len))
                {
                    tk::Rect world_r{r.x + origin.x, r.y + origin.y, r.w, r.h};
                    if (rect_contains(world_r, world))
                    {
                        return {world_r, sp.url, sp.text, sp.is_mention};
                    }
                }
            }
            boff += len;
        }
        return {};
    };

    if (!le.sections.empty())
    {
        for (const auto& sec : le.sections)
        {
            if (sec.kind == BodyBlock::Kind::Table)
            {
                for (const auto& cb : sec.cells)
                {
                    tk::Point o{sec.origin.x + cb.rect.x + cb.text_dx, sec.origin.y + cb.rect.y};
                    LinkHit hit = scan(cb.spans, cb.layout.get(), o);
                    if (!hit.url.empty())
                    {
                        return hit;
                    }
                }
                continue;
            }
            LinkHit hit = scan(sec.spans, sec.layout.get(), sec.origin);
            if (!hit.url.empty())
            {
                return hit;
            }
        }
        return {};
    }
    return scan(le.spans, le.layout.get(), le.origin);
}

static int char_at_world(const LinkLayout& le, tk::Point world)
{
    if (!le.sections.empty())
    {
        for (const auto& sec : le.sections)
        {
            // Table sections are not char-selectable (in-cell text selection
            // is unsupported); link and emoji hit-testing use their own
            // walkers. `sec.layout` is null for a table, so this skips it.
            if (!sec.layout)
            {
                continue;
            }
            tk::Point ll{world.x - sec.origin.x, world.y - sec.origin.y};
            if (ll.y < 0.0f || ll.y >= section_text_h(sec))
            {
                continue;
            }
            int idx = sec.layout->char_index_at(ll);
            // Section-local → message-global (an offset into le.plain), so
            // the selection knows which section it's in.
            if (idx >= 0)
            {
                return sec.plain_base + idx;
            }
        }
        return -1;
    }
    if (!le.layout)
    {
        return -1;
    }
    return le.layout->char_index_at({world.x - le.origin.x, world.y - le.origin.y});
}

// True when `ll` (layout-local) lies inside one of the layout's line boxes:
// each rect from selection_rects() over the whole text spans a line's full
// height and the width of its text. Per-character boxes flicker between
// glyphs and words, and char_index_at() returns the nearest character even
// far from any text, so neither works for the hover cursor.
static bool over_text_line(const tk::TextLayout& layout, tk::Point ll)
{
    constexpr int kWholeText = 1 << 30; // backends clamp to the text length
    for (const auto& r : layout.selection_rects(0, kWholeText))
    {
        if (ll.x >= r.x && ll.x < r.x + r.w && ll.y >= r.y && ll.y < r.y + r.h)
        {
            return true;
        }
    }
    return false;
}

// Hover-cursor counterpart of char_at_world(): true only directly over text.
static bool text_at_world(const LinkLayout& le, tk::Point world)
{
    if (!le.sections.empty())
    {
        for (const auto& sec : le.sections)
        {
            if (!sec.layout)
            {
                continue;
            }
            tk::Point ll{world.x - sec.origin.x, world.y - sec.origin.y};
            if (ll.y < 0.0f || ll.y >= section_text_h(sec))
            {
                continue;
            }
            if (over_text_line(*sec.layout, ll))
            {
                return true;
            }
        }
        return false;
    }
    if (!le.layout)
    {
        return false;
    }
    return over_text_line(*le.layout, {world.x - le.origin.x, world.y - le.origin.y});
}

// If `url` is a matrix.to (or matrix:) *user* permalink, return the Matrix
// user id (e.g. "@alice:example.org"); otherwise return "". Delegates to
// Client::parse_matrix_link so decoding/validation matches the pill-kind
// classification in html_spans.cpp exactly — some senders percent-encode the
// whole mxid (e.g. "%40alice%3Aexample.org"), and a partial decode here would
// leave a literal "%3A" in the id shown to the user.
static std::string mention_user_id_from_url(const std::string& url)
{
    using Kind = tesseract::Client::MatrixLink::Kind;
    auto link = tesseract::Client::parse_matrix_link(url);
    return link.kind == Kind::User ? link.primary : std::string{};
}

// Relabel mention pills with the real target's name: a user's display name
// (else the Matrix id), a room's name (else its id/alias). Event pills take
// the name of the room they point into. A pill's anchor text is whatever the
// sender wrote, so "[Alice](https://matrix.to/#/@bob:x)" would otherwise read
// as Alice. The @room self-mention has no url and keeps its own label.
void relabel_mention_pills(std::vector<tk::TextSpan>& spans,
                           const std::function<std::string(const std::string&)>& user_name,
                           const std::function<std::string(const std::string&)>& room_name)
{
    using Kind = tesseract::Client::MatrixLink::Kind;
    for (auto& sp : spans)
    {
        if (!sp.is_mention || sp.url.empty() || sp.pill_kind == tk::PillKind::Generic)
        {
            continue;
        }
        const auto link = tesseract::Client::parse_matrix_link(sp.url);
        if (link.primary.empty())
        {
            continue;
        }
        std::string name;
        if (link.kind == Kind::User)
        {
            name = user_name ? user_name(link.primary) : std::string{};
        }
        else
        {
            name = room_name ? room_name(sp.url) : std::string{};
        }
        if (name.empty())
        {
            name = link.primary;
        }
        // An event pill reads "<room> › message" so it can't pass for a room.
        sp.image_alt = link.kind == Kind::Event
                           ? tk::trf(tk::tr("{0} › message"), {std::move(name)})
                           : std::move(name);
    }
}

std::vector<tk::TextSpan> topic_html_to_spans(std::string_view html, bool dark)
{
    auto spans = html_to_spans(html, dark);
    relabel_mention_pills(spans, {}, {});
    return spans;
}

static std::pair<int, int> word_range_in_text(const std::string& text, int byte_offset)
{
    int n = static_cast<int>(text.size());
    byte_offset = std::clamp(byte_offset, 0, n);
    auto is_word = [](unsigned char c)
    {
        return c >= 0x80 || std::isalnum(c) || c == '_';
    };
    int lo = byte_offset;
    while (lo > 0 && is_word(static_cast<unsigned char>(text[lo - 1])))
    {
        --lo;
    }
    int hi = byte_offset;
    while (hi < n && is_word(static_cast<unsigned char>(text[hi])))
    {
        ++hi;
    }
    if (lo == hi) // on a non-word char: select just that char
    {
        hi = std::min(hi + 1, n);
    }
    return {lo, hi};
}

static std::pair<int, int> line_range_in_text(const std::string& text, int byte_offset)
{
    int n = static_cast<int>(text.size());
    byte_offset = std::clamp(byte_offset, 0, n);
    int lo = byte_offset;
    while (lo > 0 && text[lo - 1] != '\n')
    {
        --lo;
    }
    int hi = byte_offset;
    while (hi < n && text[hi] != '\n')
    {
        ++hi;
    }
    return {lo, hi};
}

static int64_t steady_ms_now()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// ─────────────────────────────────────────────────────────────────────────────

constexpr std::size_t kMaxStatusEmojiBytes = 32;

LiveLocationPhase live_location_phase(const MessageRowData& m, std::uint64_t now_ms)
{
    if (!m.location_live_share)
    {
        return LiveLocationPhase::NotLive;
    }
    const bool active = m.location_live && now_ms < m.location_live_expires_ms;
    if (!active)
    {
        return LiveLocationPhase::Ended;
    }
    return m.location_awaiting_fix ? LiveLocationPhase::Waiting : LiveLocationPhase::Live;
}

bool live_location_has_map(const MessageRowData& m)
{
    return !(m.location_live_share && m.location_awaiting_fix);
}

std::string live_location_status_text(const MessageRowData& m, std::uint64_t now_ms)
{
    switch (live_location_phase(m, now_ms))
    {
    case LiveLocationPhase::Live:
        return tk::trf(tk::tr("Live location \xc2\xb7 updated {0}"),
                       {format_hhmm(m.location_updated_ms)});
    case LiveLocationPhase::Waiting:
        return tk::tr("Waiting for location\xe2\x80\xa6");
    case LiveLocationPhase::Ended:
        return tk::tr("Live location ended");
    case LiveLocationPhase::NotLive:
        break;
    }
    return {};
}

MapViewport next_map_viewport(const MessageRowData& old_row, const MessageRowData& new_row)
{
    const bool same_share = old_row.kind == MessageRowData::Kind::Location &&
                            new_row.kind == MessageRowData::Kind::Location &&
                            old_row.event_id == new_row.event_id;
    return same_share && old_row.map_viewport_touched ? old_row.map_viewport : new_row.map_viewport;
}

static std::uint64_t live_now_ms()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::system_clock::now().time_since_epoch())
                                          .count());
}

std::string MessageRowData::member_label() const
{
    if (sender_name.empty() || !sender_name_ambiguous)
    {
        return member_name();
    }
    return tk::trf(tk::tr("{0} ({1})"), {sender_name, sender});
}

namespace
{
// MSC2530: `body` is a caption only beside a file name it doesn't repeat.
bool is_caption(const std::string& filename, const std::string& body)
{
    return !filename.empty() && filename != body;
}
} // namespace

MessageRowData make_row_data(const tesseract::Event& ev, const std::string& my_user_id)
{
    using Kind = MessageRowData::Kind;
    MessageRowData row;
    row.event_id = ev.event_id;
    row.sender = ev.sender;
    row.sender_name = ev.sender_name;
    row.sender_name_ambiguous = ev.sender_name_ambiguous;
    row.sender_avatar_url = ev.sender_avatar_url;
    row.profile_id = ev.profile_id;
    row.profile_name = ev.profile_name;
    row.profile_avatar_set = ev.profile_avatar_set;
    row.profile_avatar_key = ev.profile_avatar_token();
    // The status emoji is a free string drawn right after the name, so only
    // accept pure emoji — otherwise "(admin)" could pass for part of the name.
    // A rejected status is dropped whole (no tooltip, not announced).
    // MSC4426 caps the emoji at 32 bytes; a longer run would squeeze the name.
    if (ev.sender_status_emoji.size() <= kMaxStatusEmojiBytes &&
        tk::is_emoji_only(ev.sender_status_emoji))
    {
        row.sender_status_emoji = ev.sender_status_emoji;
        row.sender_status_text = ev.sender_status_text;
    }
    row.body = ev.body;
    row.formatted_body = ev.formatted_body;
    row.timestamp_ms = ev.timestamp;
    row.is_own = !my_user_id.empty() && ev.sender == my_user_id;
    row.reactions = ev.reactions;
    row.read_receipts = ev.read_receipts;

    // MSC4095 bundled URL previews. Carried straight through; the shell reads
    // `bundled_previews_present` to decide whether to run the legacy
    // homeserver-preview fetch for `first_url`.
    row.bundled_previews_present = ev.bundled_url_previews_present;
    row.bundled_previews.reserve(ev.bundled_url_previews.size());
    for (const auto& p : ev.bundled_url_previews)
    {
        UrlPreviewData d;
        d.title = p.title;
        d.description = p.description;
        d.matched_url = p.matched_url;
        d.canonical_url = p.canonical_url;
        d.image_source = p.image;
        d.image_w = p.image_w;
        d.image_h = p.image_h;
        row.bundled_previews.push_back(std::move(d));
    }

    row.in_reply_to_id = ev.in_reply_to_id;
    row.in_reply_to_sender_name = ev.in_reply_to_sender_name;
    row.in_reply_to_formatted_body = ev.in_reply_to_formatted_body;
    row.in_reply_to_deleted = ev.in_reply_to_deleted;
    // Collapse newlines to spaces: the quote card has a fixed height and no
    // clip rect, so hard line-breaks in a multiline original message cause
    // the text to render outside the card bounds.
    {
        std::string flat;
        flat.reserve(ev.in_reply_to_body.size());
        for (char c : sdk_text::localize(ev.in_reply_to_body))
        {
            flat += (c == '\n' || c == '\r') ? ' ' : c;
        }
        row.in_reply_to_body = std::move(flat);
    }
    if (!ev.in_reply_to_image_url.empty())
    {
        row.in_reply_to_image_source =
            ev.in_reply_to_image_encrypted_json.empty()
                ? tesseract::MediaSource::plain(ev.in_reply_to_image_url)
                : tesseract::MediaSource::encrypted(ev.in_reply_to_image_url,
                                                    ev.in_reply_to_image_encrypted_json);
    }
    row.is_edited = ev.is_edited;
    row.forwarded = ev.forwarded;
    row.forwarded_sender = ev.forwarded_sender;
    row.forwarded_sender_name = ev.forwarded_sender_name;
    row.forwarded_room_id = ev.forwarded_room_id;
    row.forwarded_event_id = ev.forwarded_event_id;
    row.bot_command_display =
        tesseract::format_bot_command_display(ev.bot_command, ev.bot_command_arguments_json);

    row.thread_root_id = ev.thread_root_id;
    row.is_thread_root = ev.is_thread_root;
    row.thread_reply_count = ev.thread_reply_count;
    row.thread_latest_sender_name = ev.thread_latest_sender_name;
    row.thread_latest_body = sdk_text::localize(ev.thread_latest_body);
    row.thread_latest_ts = ev.thread_latest_ts;

    if (ev.pending_state == "sending")
    {
        row.pending_state = MessageRowData::PendingState::Sending;
    }
    else if (ev.pending_state == "failed")
    {
        row.pending_state = MessageRowData::PendingState::Failed;
    }
    else
    {
        row.pending_state = MessageRowData::PendingState::None;
    }
    row.pending_txn_id = ev.pending_txn_id;
    row.pending_error = ev.pending_error;
    row.pending_error_users = ev.pending_error_users;
    row.pending_recoverable = ev.pending_recoverable;

    switch (ev.type)
    {
    case tesseract::EventType::Text:
        row.kind = Kind::Text;
        break;
    case tesseract::EventType::Notice:
        row.kind = Kind::Notice;
        break;
    case tesseract::EventType::Emote:
        row.kind = Kind::Emote;
        break;
    case tesseract::EventType::Image:
    {
        row.kind = Kind::Image;
        const auto& img = static_cast<const tesseract::ImageEvent&>(ev);
        row.source = img.source;
        row.thumbnail = img.thumbnail;
        row.media_w = static_cast<int>(img.width);
        row.media_h = static_cast<int>(img.height);
        row.has_filename_caption = is_caption(img.filename, img.body);
        row.media_filename = img.filename.empty() ? img.body : img.filename;
        row.media_mime = img.mime_type;
        row.blurhash = img.blurhash;
        row.image_animated = img.animated;
        break;
    }
    case tesseract::EventType::Sticker:
    {
        row.kind = Kind::Sticker;
        const auto& s = static_cast<const tesseract::StickerEvent&>(ev);
        row.source = s.source;
        row.thumbnail = s.thumbnail;
        row.media_w = static_cast<int>(s.width);
        row.media_h = static_cast<int>(s.height);
        row.blurhash = s.blurhash;
        row.sticker_info_json = s.info_json;
        row.image_animated = s.animated;
        break;
    }
    case tesseract::EventType::File:
    {
        row.kind = Kind::File;
        const auto& f = static_cast<const tesseract::FileEvent&>(ev);
        row.file_source = f.source;
        row.file_name = f.filename.empty() ? f.body : f.filename;
        row.file_size = f.file_size;
        row.has_filename_caption = is_caption(f.filename, f.body);
        row.media_mime = f.mime_type;
        break;
    }
    case tesseract::EventType::Audio:
    {
        row.kind = Kind::Audio;
        const auto& a = static_cast<const tesseract::AudioEvent&>(ev);
        row.audio_source = a.source;
        row.audio_mime = a.mime_type;
        row.duration_ms = a.duration_ms;
        row.file_name = a.filename;
        row.file_size = a.file_size;
        row.has_filename_caption = is_caption(a.filename, a.body);
        break;
    }
    case tesseract::EventType::Voice:
    {
        row.kind = Kind::Voice;
        const auto& v = static_cast<const tesseract::VoiceEvent&>(ev);
        row.audio_source = v.source;
        row.audio_mime = v.mime_type;
        row.duration_ms = v.duration_ms;
        row.waveform = v.waveform;
        break;
    }
    case tesseract::EventType::Video:
    {
        row.kind = Kind::Video;
        const auto& vid = static_cast<const tesseract::VideoEvent&>(ev);
        row.source = vid.source;
        // When the server omits a thumbnail, the client-side first-frame
        // generator fills image_provider_ under a "thumb::<event_id>" key.
        // Store it as a PlainMediaSource so fetch_token() / image provider
        // lookups are uniform.  mxc_url() on this sentinel returns a non-mxc
        // string — it must only be used as a cache key, never sent to a server.
        row.thumbnail =
            vid.thumbnail ? vid.thumbnail : tesseract::MediaSource::plain("thumb::" + ev.event_id);
        row.video_has_server_thumbnail = static_cast<bool>(vid.thumbnail);
        row.video_mime = vid.mime_type;
        row.media_w = static_cast<int>(vid.width);
        row.media_h = static_cast<int>(vid.height);
        row.duration_ms = vid.duration_ms;
        row.has_filename_caption = is_caption(vid.filename, vid.body);
        row.media_filename = vid.filename.empty() ? vid.body : vid.filename;
        row.video_autoplay = vid.autoplay;
        row.video_loop = vid.loop;
        row.video_no_audio = vid.no_audio;
        row.video_hide_controls = vid.hide_controls;
        row.video_gif = vid.gif;
        row.blurhash = vid.blurhash;
        break;
    }
    case tesseract::EventType::Location:
    {
        const auto& loc = static_cast<const tesseract::LocationEvent&>(ev);
        row.kind = Kind::Location;
        row.location_lat = loc.lat;
        row.location_lon = loc.lon;
        row.location_description = loc.description;
        row.map_viewport = {loc.lat, loc.lon, 15};
        row.location_live_share = loc.live_share;
        row.location_live = loc.live;
        row.location_awaiting_fix = loc.awaiting_fix;
        row.location_live_expires_ms = loc.live_expires_ms;
        row.location_updated_ms = loc.updated_ms;
        break;
    }
    case tesseract::EventType::Poll:
    {
        const auto& p = static_cast<const tesseract::PollEvent&>(ev);
        row.kind = Kind::Poll;
        row.poll_max_selections = std::max<std::uint32_t>(1, p.max_selections);
        row.poll_ended = p.ended;
        row.poll_results_visible = p.results_visible;
        row.poll_total_votes = p.total_votes;
        for (const auto& a : p.answers)
        {
            row.poll_answers.push_back({a.id, a.text, a.votes, a.mine});
        }
        break;
    }
    case tesseract::EventType::Redacted:
        row.kind = Kind::Redacted;
        break;
    case tesseract::EventType::Utd:
        row.kind = Kind::Utd;
        row.body = sdk_text::localize(ev.body); // the SDK sends a reason code
        break;
    case tesseract::EventType::Unhandled:
        row.kind = Kind::Unhandled;
        break;
    case tesseract::EventType::DevUnhandled:
        row.kind = Kind::DevUnhandled; // `body` is the event type
        break;
    case tesseract::EventType::DaySeparator:
        row.kind = Kind::DaySeparator;
        break;
    case tesseract::EventType::ReadMarker:
        row.kind = Kind::ReadMarker;
        break;
    case tesseract::EventType::TimelineStart:
        row.kind = Kind::TimelineStart;
        break;
    case tesseract::EventType::PinnedEvent:
        row.kind = Kind::PinnedEvent;
        row.body = sdk_text::localize(ev.body); // the SDK sends an action code
        break;
    case tesseract::EventType::CallNotification:
        row.kind = Kind::CallNotification;
        break;
    case tesseract::EventType::Membership:
    {
        row.kind = Kind::Membership;
        const auto& mem = static_cast<const tesseract::MembershipStateEvent&>(ev);
        row.membership_action = mem.action;
        row.membership_target_user_id = mem.target_user_id;
        row.membership_target_name = mem.target_display_name;
        row.membership_target_old_name = mem.target_old_display_name;
        row.membership_target_avatar_url = mem.target_avatar_url;
        row.membership_reason = mem.reason;
        break;
    }
    case tesseract::EventType::StateEvent:
    {
        const auto& st = static_cast<const tesseract::StateEvent&>(ev);
        row.kind = Kind::StateEvent;
        row.state_type = st.state_type;
        row.state_key = st.state_key;
        row.state_change = st.change;
        row.state_params = st.params;
        break;
    }
    case tesseract::EventType::RoomTopic:
        row.kind = Kind::RoomTopic; // `body` is the new topic
        break;
    case tesseract::EventType::RoomTombstone:
    {
        row.kind = Kind::RoomTombstone;
        row.replacement_room_id =
            static_cast<const tesseract::RoomTombstoneStateEvent&>(ev).replacement_room_id;
        break;
    }
    case tesseract::EventType::RoomName:
    {
        row.kind = Kind::RoomName;
        const auto& rn = static_cast<const tesseract::RoomNameStateEvent&>(ev);
        row.room_name_new = rn.new_name;
        row.room_name_old = rn.old_name;
        break;
    }
    case tesseract::EventType::Gallery:
    {
        row.kind = Kind::Gallery;
        const auto& gal = static_cast<const tesseract::GalleryEvent&>(ev);
        row.gallery_total = gal.items.size();
        const std::size_t keep = std::min(gal.items.size(), MessageRowData::kMaxGalleryViewerItems);
        row.gallery_items.reserve(keep);
        for (std::size_t gi_idx = 0; gi_idx < keep; ++gi_idx)
        {
            const auto& gi = gal.items[gi_idx];
            MessageRowData::GalleryItemRow item_row;
            switch (gi.kind)
            {
            case tesseract::GalleryItem::Kind::Image:
                item_row.kind = MessageRowData::GalleryItemRow::Kind::Image;
                break;
            case tesseract::GalleryItem::Kind::Video:
                item_row.kind = MessageRowData::GalleryItemRow::Kind::Video;
                break;
            case tesseract::GalleryItem::Kind::Audio:
                item_row.kind = MessageRowData::GalleryItemRow::Kind::Audio;
                break;
            case tesseract::GalleryItem::Kind::File:
                item_row.kind = MessageRowData::GalleryItemRow::Kind::File;
                break;
            }
            item_row.body = gi.body;
            item_row.source = gi.source;
            item_row.thumbnail = gi.thumbnail;
            item_row.media_w = static_cast<int>(gi.width);
            item_row.media_h = static_cast<int>(gi.height);
            item_row.mime_type = gi.mime_type;
            item_row.filename = gi.filename;
            item_row.file_size = gi.file_size;
            item_row.duration_ms = gi.duration_ms;
            item_row.waveform = gi.waveform;
            item_row.blurhash = gi.blurhash;
            item_row.animated = gi.animated;
            row.gallery_items.push_back(std::move(item_row));
        }
        break;
    }
    }

    // Extract the first URL from text messages for preview card display.
    if (row.kind == Kind::Text || row.kind == Kind::Notice || row.kind == Kind::Emote ||
        row.kind == Kind::Unhandled)
    {
        row.first_url = first_preview_url(row.formatted_body, row.body);
    }

    return row;
}

namespace
{
// Any state row (generic state event, room name, topic) can join a membership group
// (when it sits next to another group member).
bool is_state_row(const MessageRowData& m)
{
    using Kind = MessageRowData::Kind;
    return m.kind == Kind::StateEvent || m.kind == Kind::RoomName || m.kind == Kind::RoomTopic;
}

// The state type a state row counts as when a group decides whether it spans several types.
std::string state_row_type(const MessageRowData& m)
{
    switch (m.kind)
    {
    case MessageRowData::Kind::RoomName:
        return "m.room.name";
    case MessageRowData::Kind::RoomTopic:
        return "m.room.topic";
    default:
        return m.state_type;
    }
}

bool is_membership_or_state(const MessageRowData& m)
{
    return m.kind == MessageRowData::Kind::Membership || is_state_row(m);
}
} // namespace

bool is_membership_group_member(const std::vector<MessageRowData>& msgs, std::size_t index)
{
    if (msgs[index].kind == MessageRowData::Kind::Membership)
    {
        return true;
    }
    if (!is_state_row(msgs[index]))
    {
        return false;
    }
    return (index > 0 && is_membership_or_state(msgs[index - 1])) ||
           (index + 1 < msgs.size() && is_membership_or_state(msgs[index + 1]));
}

bool is_moderation_action(tesseract::MembershipAction a)
{
    using tesseract::MembershipAction;
    switch (a)
    {
    case MembershipAction::Banned:
    case MembershipAction::Unbanned:
    case MembershipAction::Kicked:
    case MembershipAction::KickedAndBanned:
    case MembershipAction::InvitationRevoked:
    case MembershipAction::KnockDenied:
        return true;
    default:
        return false;
    }
}

bool is_membership_group_start(const std::vector<MessageRowData>& msgs, std::size_t index)
{
    if (!is_membership_group_member(msgs, index))
    {
        return false;
    }
    if (index == 0)
    {
        return true;
    }
    return !is_membership_group_member(msgs, index - 1);
}

std::size_t membership_group_end(const std::vector<MessageRowData>& msgs, std::size_t start)
{
    std::size_t j = start + 1;
    while (j < msgs.size() && is_membership_group_member(msgs, j))
    {
        ++j;
    }
    return j;
}

namespace
{
// Space links read differently when added and removed, so those runs are also keyed by change.
bool is_space_link(const MessageRowData& m)
{
    return m.state_type == "m.space.child" || m.state_type == "m.space.parent";
}
} // namespace

std::vector<MembershipActionRun> membership_group_actions(const std::vector<MessageRowData>& msgs,
                                                          std::size_t start, std::size_t end)
{
    std::vector<MembershipActionRun> runs;
    std::vector<std::string> state_types;
    for (std::size_t i = start; i < end; ++i)
    {
        const bool state = is_state_row(msgs[i]);
        const std::string type = state ? state_row_type(msgs[i]) : std::string();
        if (state && std::find(state_types.begin(), state_types.end(), type) == state_types.end())
        {
            state_types.push_back(type);
        }
        auto it = std::find_if(
            runs.begin(), runs.end(),
            [&](const auto& r)
            {
                return state ? (r.state_type == type &&
                                (!is_space_link(msgs[i]) || r.state_change == msgs[i].state_change))
                             : (r.state_type.empty() && r.action == msgs[i].membership_action);
            });
        if (it == runs.end())
        {
            MembershipActionRun run;
            run.action = state ? tesseract::MembershipAction{} : msgs[i].membership_action;
            run.state_type = type;
            run.state_change =
                state && is_space_link(msgs[i]) ? msgs[i].state_change : std::string();
            runs.push_back(std::move(run));
            it = std::prev(runs.end());
        }
        it->rows.push_back(i);
    }
    if (state_types.size() >= 2)
    {
        // Two or more state types: every state row reads as one summary line.
        MembershipActionRun summary;
        summary.state_summary = true;
        summary.state_type = state_types.front();
        std::vector<MembershipActionRun> kept;
        for (auto& r : runs)
        {
            if (r.state_type.empty())
            {
                kept.push_back(std::move(r));
            }
            else
            {
                summary.rows.insert(summary.rows.end(), r.rows.begin(), r.rows.end());
            }
        }
        std::sort(summary.rows.begin(), summary.rows.end());
        // The summary takes the place of the first state run (timeline order when not expandable).
        auto first_state = std::find_if(runs.begin(), runs.end(),
                                        [](const auto& r)
                                        {
                                            return !r.state_type.empty();
                                        });
        std::size_t pos = 0;
        for (auto it = runs.begin(); it != first_state; ++it)
        {
            ++pos;
        }
        kept.insert(kept.begin() + static_cast<std::ptrdiff_t>(pos), std::move(summary));
        runs = std::move(kept);
    }
    // Expandable groups list moderation lines first, then presence lines
    // (first-appearance order within each class). Otherwise each line is the
    // only display of its event, so the rows keep their timeline order.
    if (end - start > runs.size())
    {
        std::stable_partition(runs.begin(), runs.end(),
                              [](const auto& r)
                              {
                                  return !r.state_type.empty() || is_moderation_action(r.action);
                              });
    }
    return runs;
}

bool membership_group_expandable(const std::vector<MessageRowData>& msgs, std::size_t start)
{
    const std::size_t end = membership_group_end(msgs, start);
    return end - start > membership_group_actions(msgs, start, end).size();
}

std::size_t membership_group_start_of(const std::vector<MessageRowData>& msgs, std::size_t index)
{
    while (!is_membership_group_start(msgs, index))
    {
        --index;
    }
    return index;
}

namespace
{
// Event type and state key of a developer row body ("type" or "type [state_key]").
std::pair<std::string, std::string> split_dev_body(const std::string& body)
{
    const auto cut = body.find(" [");
    return cut == std::string::npos ? std::pair{body, std::string{}}
                                    : std::pair{body.substr(0, cut), body.substr(cut)};
}

bool is_bridge_info_row(const MessageRowData& m)
{
    if (m.kind != MessageRowData::Kind::DevUnhandled)
    {
        return false;
    }
    const std::string type = split_dev_body(m.body).first;
    return type == "m.bridge" || type == "uk.half-shot.bridge";
}
} // namespace

bool is_absorbed_bridge_info_row(const std::vector<MessageRowData>& msgs, std::size_t index)
{
    if (index == 0 || !is_bridge_info_row(msgs[index]) || !is_bridge_info_row(msgs[index - 1]))
    {
        return false;
    }
    return msgs[index].sender == msgs[index - 1].sender &&
           split_dev_body(msgs[index].body).second == split_dev_body(msgs[index - 1].body).second;
}

namespace
{

constexpr float kMsgListPadX = tesseract::visual::kSpaceMD;           // 12
constexpr float kMsgListPadY = tesseract::visual::kMsgRowVerticalPad; // 6
// Row hover-highlight cross-fade duration (see Adapter::update_hover_fade).
constexpr float kRowHoverFadeMs = 110.0f;
// Reaction-chip click "pop" settle duration (see chip_press_scale_).
constexpr float kChipPopMs = 160.0f;
constexpr float kMsgListAvatarSize = tesseract::visual::kMsgAvatarSize;   // 32
constexpr float kMsgListAvatarGap = tesseract::visual::kMsgAvatarGap;     // 8
constexpr float kSenderHBase = tesseract::visual::kMsgSenderNameHeight;   // 16
constexpr float kTimestampHBase = tesseract::visual::kMsgTimestampHeight; // 14
// Sized for the default fonts; grown in step with the user's font config.
inline float sender_h()
{
    return std::ceil(kSenderHBase * tk::font_height_scale(tk::FontRole::SenderName));
}
inline float timestamp_h()
{
    return std::ceil(kTimestampHBase * tk::font_height_scale(tk::FontRole::Timestamp));
}
constexpr float kMsgListChipPadX = 10.0f;

// Block-level rendering constants.
constexpr float kSectionGap = 4.0f;        // vertical gap between body sections
constexpr float kRulePad = 4.0f;           // above and below an <hr>
constexpr float kBlockquoteIndent = 12.0f; // x-indent per blockquote nesting level
constexpr float kBlockquoteBarW = 3.0f;    // width of the blockquote accent bar
constexpr float kBlockquoteBarGap = 6.0f;  // gap between bar right edge and text
constexpr float kListIndent = 20.0f;       // x-indent per list nesting level
constexpr float kBulletGap = 10.0f;        // gap between bullet/number right edge and text
constexpr float kHeadingRuleGap = 4.0f;    // space below h1/h2 text before rule

// Read-receipt avatar cluster — painted at the bottom-right of each row,
// inside the existing bounds. Discs overlap by (kReceiptSize - kReceiptStride)
// so a busy room's receipts stay narrow. Anything above `kReceiptCap` collapses
// into a small "+N" pill anchored to the left of the cluster.
constexpr float kReceiptSize = MessageListView::kReceiptAvatarSize;
constexpr float kReceiptStride = 11.0f; // 5 px overlap
constexpr std::size_t kReceiptCap = 5;
constexpr float kReceiptOverflowGap = 4.0f; // gap between "+N" pill and discs

// Reaction-chip-only geometry (the reaction strip + the trailing "+react"
// chip). Deliberately NOT shared with the action-icon toolbar or the
// read-receipt "+N" overflow pill below — see kActionToolbarCellSide.
inline float chip_h()
{
    // Sized for the default fonts; grown with the user's reaction emoji size.
    return std::ceil(static_cast<float>(tesseract::Settings::instance().reaction_chip_height) *
                     tk::font_height_scale(tk::FontRole::ReactionEmoji));
}
inline float chip_gap()
{
    return static_cast<float>(tesseract::Settings::instance().reaction_chip_gap);
}
// Fixed, deliberately not fully-rounded (rectangle with soft corners) —
// unlike chip_h()/2, this does not scale with reaction_chip_height.
constexpr float kReactionChipRadius = tesseract::visual::kRadiusMD;
inline float reaction_chip_pad_x()
{
    return static_cast<float>(tesseract::Settings::instance().reaction_chip_pad_x);
}

// The action-icon toolbar (react/reply/thread/edit/more, painted top-right on
// hover) and the read-receipt "+N" overflow pill used to size themselves off
// chip_h()/chip_radius() — the same helpers as the reaction strip. Now that
// reaction chips have their own independent height/radius/padding, the
// toolbar keeps the old fixed values so it doesn't change shape/size.
constexpr float kActionToolbarCellSide = 28.0f;
constexpr float kImageMaxW = tesseract::visual::kMaxInlineImageWidth;  // 320
constexpr float kImageMaxH = tesseract::visual::kMaxInlineImageHeight; // 200
constexpr float kStickerSize = tesseract::visual::kStickerSize;        // 256
constexpr float kFileCardH = 56.0f;
constexpr float kFileCardW = 280.0f;

// MSC4274 gallery grid. Smaller than RoomMediaView's kCellSize (120) since
// this tiles inline inside a narrow message column, not a full-width
// browsing overlay.
constexpr float kGalleryCellSize = 90.0f;
constexpr float kGalleryCellSpacing = 3.0f;

// URL preview card height accounting. The card's internal layout dimensions
// (width / thumb / padding) live with the paint in UrlPreviewCardDisplay;
// these two drive the Adapter's row-height math only.
constexpr float kMsgListPreviewCardH = 72.0f;
constexpr float kPreviewCardGapTop = 6.0f;
constexpr float kFileIconSize = 36.0f;
constexpr float kFileIconPadL = 10.0f;
constexpr float kFileTextOffX = kFileIconPadL + kFileIconSize + 8.0f; // 54px

// MSC3245 voice card. Same width as the file card so the timeline stays
// visually aligned, slightly shorter because there's no second line of
// metadata. Play button is a 32 px circle on the left; remaining width
// is split between the waveform strip and the right-justified duration
// label.
constexpr float kVoiceCardH = 48.0f;
constexpr float kVoiceCardW = 280.0f;

// Audio card (plain m.audio, no waveform): two-row layout.
// Row 1: play/pause + linear progress track + time label.
// Row 2: filename · file size.
constexpr float kAudioCardH = 64.0f;
constexpr float kAudioCardW = 280.0f;
constexpr float kMsgListAudioPlayBtnSize = 32.0f;
constexpr float kMsgListAudioCardPadX = 8.0f;
constexpr float kMsgListAudioTrackH = 4.0f; // progress track height
constexpr float kMsgListVoicePlayBtnSize = 32.0f;
constexpr float kMsgListVoiceCardPadX = 8.0f;
constexpr float kMsgListVoiceBarW = 3.0f;
constexpr float kMsgListVoiceBarGap = 2.0f;
constexpr float kMsgListVoiceBarMinH = 3.0f;     // placeholder bar height
constexpr float kMsgListVoiceDurationW = 40.0f;  // reserved for "0:00" label
constexpr float kMsgListVoiceSpeedPillW = 30.0f; // "1×" / "1.5×" / "2×"
constexpr float kMsgListVoiceSpeedPillH = 20.0f;

// Reply quote block — painted above the body block when m.has_reply().
constexpr float kQuoteBlockH = 44.0f;                    // total height of the quote band
constexpr float kQuoteImageBlockH = kQuoteBlockH * 2.0f; // quote block for image replies
constexpr float kQuoteAccentW = 3.0f;                    // left accent stripe width
constexpr float kQuotePadX = 8.0f;
constexpr float kQuoteGapAfter = 4.0f; // gap between quote and body
// "Forwarded from …" attribution line (MSC4553) — painted above the reply
// context and body of a forwarded message.
constexpr float kForwardIconPx = 12.0f;  // forward glyph, drawn in text_muted
constexpr float kForwardIconGap = 4.0f;  // glyph -> label
constexpr float kForwardGapAfter = 4.0f; // gap between the line and what follows
// Received bot command line (MSC4391) — glyph + muted label above the body.
constexpr float kBotCommandIconPx = 12.0f;
constexpr float kBotCommandIconGap = 4.0f;
constexpr float kBotCommandGapAfter = 4.0f;
// Reply hover button ("↩") — right-aligned in the chip strip.
constexpr float kReplyBtnW = 28.0f;
constexpr float kReplyBtnPadX = 8.0f;
// Edit hover button ("✏") — left of the reply button in the chip strip.
constexpr float kEditBtnW = 28.0f;
// "(edited)" badge — appended after the body text of an edited message.
constexpr float kEditedBadgeGap = 4.0f;
// Reduced top padding for continuation rows (no avatar/sender chrome).
constexpr float kContPadY = 2.0f;

// Thread preview chip ("N replies — latest reply preview") — painted at the
// bottom of thread-root rows that have at least one reply. Click fires
// MessageListView::on_thread_preview_clicked.
constexpr float kThreadChipH = 28.0f;
constexpr float kThreadChipGap = 4.0f; // gap between row body and chip
constexpr float kThreadChipPadX = 10.0f;
constexpr float kThreadChipRadius = tesseract::visual::kRadiusSM;

// Virtual timeline item heights.
constexpr float kDaySepH = 28.0f;
constexpr float kReadMarkerH = 20.0f;
constexpr float kTimelineStartH = 20.0f;
// Extra height under the "start of conversation" label for the "View older
// messages" button when the room replaced an older one.
constexpr float kPredecessorLinkH = 28.0f;
constexpr float kPinnedEventH = 24.0f; // m.room.pinned_events state row
// Diameter of the target avatar on a single membership line. Shared by paint
// and membership_avatar_hit so they can't drift apart.
constexpr float kMembershipAvatarD = 18.0f;
constexpr float kTypingRowH = 20.0f;

// Floating date badge — rounded pill fixed to the top-center of the
// viewport while browsing history (see MessageListView::date_badge_()).
constexpr float kDateBadgeH = 24.0f;
constexpr float kDateBadgeTopInset = 10.0f;
constexpr float kDateBadgePadX = 10.0f;
// Reserved slot for the back-pagination spinner directly below the badge,
// so the two never overlap when both are showing at once.
constexpr float kDateBadgeSpinnerGap = 18.0f;

// Duration to display "just sent" highlight on own messages before auto-clearing.
constexpr int kJustSentHighlightMs = 2000;

// Jump-highlight flash timing (see MessageListView::start_jump_highlight):
// quick fade in, a hold at full opacity, then a slower fade out.
constexpr float kJumpHighlightFadeInMs = 150.0f;
constexpr float kJumpHighlightFadeOutMs = 400.0f;
constexpr int kJumpHighlightHoldMs = 1600;
// Peak tint alpha — stronger than the search-match tint's 25 so a jump flash
// is unmistakably distinct from mere search highlighting or row hover.
constexpr std::uint8_t kJumpHighlightPeakAlpha = 70;

std::string format_mmss(std::uint64_t ms)
{
    if (ms == 0)
    {
        return "0:00";
    }
    std::uint64_t total_s = ms / 1000;
    std::uint64_t mm = total_s / 60;
    std::uint64_t ss = total_s % 60;
    char buf[48]; // worst case: two 20-digit uint64 fields + ':' + NUL
    std::snprintf(buf, sizeof(buf), "%llu:%02llu", static_cast<unsigned long long>(mm),
                  static_cast<unsigned long long>(ss));
    return std::string(buf);
}

// Distinct from tesseract::views::format_size (format.h) — this variant
// truncates to whole units for the file-attachment card's compact size
// label, rather than that helper's one-decimal MB/GB precision.
std::string format_size_terse(std::uint64_t bytes)
{
    return tk::format_size(bytes);
}

struct FileIconInfo
{
    tk::Color color;
    std::string label; // uppercase extension, ≤4 chars
};

FileIconInfo file_icon_info(std::string_view filename)
{
    auto dot = filename.rfind('.');
    std::string ext;
    if (dot != std::string_view::npos)
    {
        ext = std::string(filename.substr(dot + 1));
        for (auto& c : ext)
        {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
    }

    std::string label = ext.empty() ? tk::tr("FILE") : ext;
    for (auto& c : label)
    {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    // Cut between code points, not inside one.
    std::size_t cut = 0;
    for (int chars = 0; chars < 4 && cut < label.size(); ++chars)
    {
        do
        {
            ++cut;
        } while (cut < label.size() && (static_cast<unsigned char>(label[cut]) & 0xC0) == 0x80);
    }
    if (!ext.empty())
    {
        label.resize(cut);
    }

    static const std::unordered_map<std::string, tk::Color> map = {
        // images
        {"png", tk::Color::rgb(0x22A062)},
        {"jpg", tk::Color::rgb(0x22A062)},
        {"jpeg", tk::Color::rgb(0x22A062)},
        {"webp", tk::Color::rgb(0x22A062)},
        {"gif", tk::Color::rgb(0x22A062)},
        {"bmp", tk::Color::rgb(0x22A062)},
        {"svg", tk::Color::rgb(0x22A062)},
        {"avif", tk::Color::rgb(0x22A062)},
        // documents
        {"pdf", tk::Color::rgb(0x2B7DD4)},
        {"doc", tk::Color::rgb(0x2B7DD4)},
        {"docx", tk::Color::rgb(0x2B7DD4)},
        {"odt", tk::Color::rgb(0x2B7DD4)},
        {"txt", tk::Color::rgb(0x2B7DD4)},
        {"rtf", tk::Color::rgb(0x2B7DD4)},
        {"epub", tk::Color::rgb(0x2B7DD4)},
        // spreadsheets
        {"xls", tk::Color::rgb(0x2E8B4A)},
        {"xlsx", tk::Color::rgb(0x2E8B4A)},
        {"ods", tk::Color::rgb(0x2E8B4A)},
        {"csv", tk::Color::rgb(0x2E8B4A)},
        // presentations
        {"ppt", tk::Color::rgb(0xC0572B)},
        {"pptx", tk::Color::rgb(0xC0572B)},
        {"odp", tk::Color::rgb(0xC0572B)},
        {"key", tk::Color::rgb(0xC0572B)},
        // archives
        {"zip", tk::Color::rgb(0xE07B1E)},
        {"tar", tk::Color::rgb(0xE07B1E)},
        {"gz", tk::Color::rgb(0xE07B1E)},
        {"bz2", tk::Color::rgb(0xE07B1E)},
        {"xz", tk::Color::rgb(0xE07B1E)},
        {"7z", tk::Color::rgb(0xE07B1E)},
        {"rar", tk::Color::rgb(0xE07B1E)},
        {"zst", tk::Color::rgb(0xE07B1E)},
        // audio
        {"mp3", tk::Color::rgb(0x7C54C8)},
        {"wav", tk::Color::rgb(0x7C54C8)},
        {"ogg", tk::Color::rgb(0x7C54C8)},
        {"flac", tk::Color::rgb(0x7C54C8)},
        {"m4a", tk::Color::rgb(0x7C54C8)},
        {"aac", tk::Color::rgb(0x7C54C8)},
        {"opus", tk::Color::rgb(0x7C54C8)},
        // video
        {"mp4", tk::Color::rgb(0xD13030)},
        {"mkv", tk::Color::rgb(0xD13030)},
        {"avi", tk::Color::rgb(0xD13030)},
        {"mov", tk::Color::rgb(0xD13030)},
        {"webm", tk::Color::rgb(0xD13030)},
        {"m4v", tk::Color::rgb(0xD13030)},
        // code
        {"py", tk::Color::rgb(0x1A8F8A)},
        {"js", tk::Color::rgb(0x1A8F8A)},
        {"ts", tk::Color::rgb(0x1A8F8A)},
        {"cpp", tk::Color::rgb(0x1A8F8A)},
        {"h", tk::Color::rgb(0x1A8F8A)},
        {"rs", tk::Color::rgb(0x1A8F8A)},
        {"java", tk::Color::rgb(0x1A8F8A)},
        {"json", tk::Color::rgb(0x1A8F8A)},
        {"xml", tk::Color::rgb(0x1A8F8A)},
        {"html", tk::Color::rgb(0x1A8F8A)},
        {"css", tk::Color::rgb(0x1A8F8A)},
        {"go", tk::Color::rgb(0x1A8F8A)},
        {"sh", tk::Color::rgb(0x1A8F8A)},
        {"rb", tk::Color::rgb(0x1A8F8A)},
    };
    constexpr tk::Color kGeneric = tk::Color::rgb(0x7A7A8E);
    auto it = map.find(ext);
    return {it != map.end() ? it->second : kGeneric, std::move(label)};
}

float body_text_max_width(float row_width)
{
    return std::max(0.0f, row_width - kMsgListPadX - kMsgListAvatarSize - kMsgListAvatarGap -
                              kMsgListPadX);
}

// Width to reserve on the right of the body column for a read-receipt cluster.
// Returns 0 when there are no receipts or when reactions are present (the
// cluster then floats beside the chip strip, not overlapping body text).
// Includes the "+N" overflow pill's own width when the row has more than
// kReceiptCap receipts — otherwise body text can wrap underneath it.
inline float receipt_reserve_width(const MessageRowData& m, tk::CanvasFactory& factory)
{
    if (m.read_receipts.empty() || !m.reactions.empty())
    {
        return 0.0f;
    }
    const std::size_t total = m.read_receipts.size();
    const std::size_t n = std::min(total, kReceiptCap);
    float w = kReceiptSize + static_cast<float>(n - 1) * kReceiptStride + chip_gap();

    const std::size_t overflow = total - n;
    if (overflow > 0)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::UiSemibold;
        auto layout = factory.build_text(std::string("+") + std::to_string(overflow), st);
        if (layout)
        {
            w += layout->measure().w + kMsgListChipPadX + kReceiptOverflowGap;
        }
    }
    return w;
}

namespace
{
// Local calendar day as yyyymmdd, so that days compare as numbers.
long local_day(std::uint64_t timestamp_ms)
{
    const std::time_t t = static_cast<std::time_t>(timestamp_ms / 1000);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return (tm.tm_year + 1900) * 10000L + (tm.tm_mon + 1) * 100L + tm.tm_mday;
}

long today_day()
{
    return local_day(static_cast<std::uint64_t>(std::time(nullptr)) * 1000);
}
} // namespace

std::string format_day_label(std::uint64_t timestamp_ms)
{
    if (timestamp_ms == 0)
    {
        return {};
    }
    std::time_t now_t = std::time(nullptr);
    std::time_t t = static_cast<std::time_t>(timestamp_ms / 1000);
    std::tm now_tm{}, sep_tm{};
#if defined(_WIN32)
    localtime_s(&now_tm, &now_t);
    localtime_s(&sep_tm, &t);
#else
    localtime_r(&now_t, &now_tm);
    localtime_r(&t, &sep_tm);
#endif
    if (sep_tm.tm_year == now_tm.tm_year && sep_tm.tm_mon == now_tm.tm_mon &&
        sep_tm.tm_mday == now_tm.tm_mday)
    {
        return tk::tr("Today");
    }
    std::time_t yest_t = now_t - 86400;
    std::tm yest_tm{};
#if defined(_WIN32)
    localtime_s(&yest_tm, &yest_t);
#else
    localtime_r(&yest_t, &yest_tm);
#endif
    if (sep_tm.tm_year == yest_tm.tm_year && sep_tm.tm_mon == yest_tm.tm_mon &&
        sep_tm.tm_mday == yest_tm.tm_mday)
    {
        return tk::tr("Yesterday");
    }
    if (now_t > t && std::cmp_less(now_t - t, 7u * 86400u))
    {
        return tk::format_date(sep_tm, "%A");
    }
    // TRANSLATORS: date separator pattern, see tk::format_date.
    return tk::format_date(sep_tm, tk::tr("%B %-d, %Y"));
}

std::string membership_expanded_phrase_base(const MessageRowData& m);
std::string room_name_change_phrase(const MessageRowData& m);
std::string room_topic_change_phrase(const MessageRowData& m);
} // namespace

// Per-event expanded-line phrase for a single m.room.member row, e.g.
// "Alice joined the room" or "Bob was removed by Alice". The "by {actor}"
// clause is included only when the sender differs from the target (i.e.
// an admin acted on someone else) — self-service transitions (join, leave,
// accept, reject, knock, retract) never show an actor since sender==target.
// Rust never sends English prose here (see membership_action_str in
// sdk/src/client/timeline_convert.rs) — this is the sole place that
// composes the display string, entirely through tk::tr()/tk::trf().
std::string membership_expanded_phrase(const MessageRowData& m)
{
    if (m.kind == MessageRowData::Kind::StateEvent)
    {
        return state_event_phrase(m);
    }
    if (m.kind == MessageRowData::Kind::RoomName)
    {
        return room_name_change_phrase(m);
    }
    if (m.kind == MessageRowData::Kind::RoomTopic)
    {
        return room_topic_change_phrase(m);
    }
    return with_membership_reason(membership_expanded_phrase_base(m), m);
}

namespace
{

std::string membership_expanded_phrase_base(const MessageRowData& m)
{
    using A = tesseract::MembershipAction;
    const std::string t =
        m.membership_target_name.empty() ? m.membership_target_user_id : m.membership_target_name;
    const std::string s = m.member_label();
    const bool by_actor = m.sender != m.membership_target_user_id;
    switch (m.membership_action)
    {
    case A::Joined:
        return tk::trf(tk::tr("{0} joined the room"), {t});
    case A::Left:
        return tk::trf(tk::tr("{0} left the room"), {t});
    case A::Banned:
        return by_actor ? tk::trf(tk::tr("{0} was banned by {1}"), {t, s})
                        : tk::trf(tk::tr("{0} was banned"), {t});
    case A::Unbanned:
        return by_actor ? tk::trf(tk::tr("{0} was unbanned by {1}"), {t, s})
                        : tk::trf(tk::tr("{0} is no longer banned"), {t});
    case A::Kicked:
        return by_actor ? tk::trf(tk::tr("{0} was removed by {1}"), {t, s})
                        : tk::trf(tk::tr("{0} was removed"), {t});
    case A::Invited:
        return by_actor ? tk::trf(tk::tr("{0} was invited by {1}"), {t, s})
                        : tk::trf(tk::tr("{0} received an invitation"), {t});
    case A::KickedAndBanned:
        return by_actor ? tk::trf(tk::tr("{0} was removed and banned by {1}"), {t, s})
                        : tk::trf(tk::tr("{0} was kicked and banned"), {t});
    case A::InvitationAccepted:
        return tk::trf(tk::tr("{0} has accepted the invitation"), {t});
    case A::InvitationRejected:
        return tk::trf(tk::tr("{0} has rejected the invitation"), {t});
    case A::InvitationRevoked:
        return by_actor ? tk::trf(tk::tr("{0}'s invitation was revoked by {1}"), {t, s})
                        : tk::trf(tk::tr("{0}'s invitation was revoked"), {t});
    case A::Knocked:
        return tk::trf(tk::tr("{0} requested to join"), {t});
    case A::KnockAccepted:
        return by_actor ? tk::trf(tk::tr("{0}'s request to join was approved by {1}"), {t, s})
                        : tk::trf(tk::tr("{0}'s join request was approved"), {t});
    case A::KnockRetracted:
        return tk::trf(tk::tr("{0} withdrew {1} request to join"), {t, m.target_pronoun});
    case A::KnockDenied:
        return by_actor ? tk::trf(tk::tr("{0}'s request to join was denied by {1}"), {t, s})
                        : tk::trf(tk::tr("{0}'s join request was denied"), {t});
    case A::AvatarChanged:
        return tk::trf(tk::tr("{0} changed their avatar"), {t});
    case A::AvatarRemoved:
        return tk::trf(tk::tr("{0} removed their avatar"), {t});
    case A::DisplayNameChanged:
        // Named by the old name; the Matrix ID when there was none.
        return tk::trf(tk::tr("{0} changed their display name to {1}"),
                       {m.membership_target_old_name.empty() ? m.membership_target_user_id
                                                             : m.membership_target_old_name,
                        t});
    case A::DisplayNameRemoved:
        return tk::trf(tk::tr("{0} removed their display name"),
                       {m.membership_target_old_name.empty() ? t : m.membership_target_old_name});
    case A::ProfileChanged:
        return tk::trf(tk::tr("{0} changed their display name and avatar"), {t});
    }
    return t;
}

// Per-event phrase for an m.room.name state-event row, e.g. "Alice changed
// the room name to Welcome Lounge". Rust never sends English prose here
// (see timeline_convert.rs) — this composes the display string entirely
// through tk::tr()/tk::trf().
std::string room_name_change_phrase(const MessageRowData& m)
{
    const std::string s = m.member_label();
    if (m.room_name_new.empty())
    {
        return tk::trf(tk::tr("{0} removed the room name"), {s});
    }
    if (m.room_name_old.empty())
    {
        return tk::trf(tk::tr("{0} set the room name to {1}"), {s, m.room_name_new});
    }
    return tk::trf(tk::tr("{0} changed the room name to {1}"), {s, m.room_name_new});
}

// Per-event phrase for an m.room.topic row, e.g. "Alice changed the topic to
// Welcome!". The row is one line, so line breaks in the topic collapse to
// spaces; the accessible name carries the same text.
std::string room_topic_change_phrase(const MessageRowData& m)
{
    const std::string s = m.member_label();
    std::string topic;
    topic.reserve(m.body.size());
    bool pending_space = false;
    for (const char c : m.body)
    {
        if (c == '\n' || c == '\r' || c == '\t' || c == ' ')
        {
            pending_space = !topic.empty();
            continue;
        }
        if (pending_space)
        {
            topic.push_back(' ');
            pending_space = false;
        }
        topic.push_back(c);
    }
    if (topic.empty())
    {
        return tk::trf(tk::tr("{0} removed the topic"), {s});
    }
    return tk::trf(tk::tr("{0} changed the topic to {1}"), {s, topic});
}

// Per-event phrase for an m.room.tombstone row, e.g. "Alice upgraded this
// room: moving to the new version".
std::string room_tombstone_phrase(const MessageRowData& m)
{
    const std::string s = m.member_label();
    std::string line = tk::trf(tk::tr("{0} upgraded this room"), {s});
    if (!m.body.empty())
    {
        line = tk::trf(tk::tr("{0}: {1}"), {line, m.body});
    }
    return line;
}

// Phrase for a developer row; `body` is the event type. Event types Tesseract understands read
// as a room-state update, the rest as an unhandled event.
std::string dev_unhandled_phrase(const MessageRowData& m)
{
    const std::string s = m.member_label();
    if (const std::string label = known_state_label(m.body); !label.empty())
    {
        if (s.empty())
        {
            return tk::trf(tk::tr("Room state updated: {0}"), {label});
        }
        return tk::trf(tk::tr("{0} updated the room state: {1}"), {s, label});
    }
    if (s.empty())
    {
        return tk::trf(tk::tr("Unhandled event: {0}"), {m.body});
    }
    return tk::trf(tk::tr("{0} sent an unhandled event: {1}"), {s, m.body});
}

// Build the "Alice, Bob and 3 others" style name list for a collapsed
// membership-group summary.
std::string membership_names_label(const std::vector<std::string>& names)
{
    if (names.empty())
    {
        return {};
    }
    if (names.size() == 1)
    {
        return names[0];
    }
    if (names.size() == 2)
    {
        return tk::trf(tk::tr("{0} and {1}"), {names[0], names[1]});
    }
    const long others = static_cast<long>(names.size() - 2);
    return tk::trf(tk::trn("{0}, {1} and {2} other", "{0}, {1} and {2} others", others),
                   {names[0], names[1], std::to_string(others)});
}

// Collapsed-summary phrase for a membership group, e.g. "Alice, Bob and 3
// others joined the room". Pluralised via tk::trn() on the member count.
// `singleton_pronoun` (default "their") is only ever consumed by the
// singular form of a template below, which `trn` only selects when
// names.size() == 1 — a mixed multi-person group has no single gender to
// reflect, so its plural template never references it.
std::string membership_summary_phrase(tesseract::MembershipAction action,
                                      const std::vector<std::string>& names,
                                      const std::string& singleton_pronoun = "their")
{
    const std::string label = membership_names_label(names);
    const long n = static_cast<long>(names.size());
    using A = tesseract::MembershipAction;
    switch (action)
    {
    case A::Joined:
        return tk::trf(tk::tr("{0} joined the room"), {label});
    case A::Left:
        return tk::trf(tk::tr("{0} left the room"), {label});
    case A::Banned:
        return tk::trf(tk::trn("{0} was banned from the room", "{0} were banned from the room", n),
                       {label});
    case A::Unbanned:
        return tk::trf(tk::trn("{0} was unbanned", "{0} were unbanned", n), {label});
    case A::Kicked:
        return tk::trf(
            tk::trn("{0} was removed from the room", "{0} were removed from the room", n), {label});
    case A::Invited:
        return tk::trf(tk::trn("{0} was invited", "{0} were invited", n), {label});
    case A::KickedAndBanned:
        return tk::trf(tk::trn("{0} was removed and banned", "{0} were removed and banned", n),
                       {label});
    case A::InvitationAccepted:
        return tk::trf(tk::trn("{0} accepted the invitation", "{0} accepted their invitations", n),
                       {label});
    case A::InvitationRejected:
        return tk::trf(tk::trn("{0} rejected the invitation", "{0} rejected their invitations", n),
                       {label});
    case A::InvitationRevoked:
        return tk::trf(
            tk::trn("{0} had {1} invitation revoked", "{0} had {1} invitations revoked", n),
            {label, singleton_pronoun});
    case A::Knocked:
        return tk::trf(tk::tr("{0} requested to join"), {label});
    case A::KnockAccepted:
        return tk::trf(tk::trn("{0}'s request to join was approved",
                               "{0}'s requests to join were approved", n),
                       {label});
    case A::KnockRetracted:
        return tk::trf(
            tk::trn("{0} cancelled {1} request to join", "{0} cancelled {1} requests to join", n),
            {label, singleton_pronoun});
    case A::KnockDenied:
        return tk::trf(
            tk::trn("{0}'s request to join was denied", "{0}'s requests to join were denied", n),
            {label});
    case A::AvatarChanged:
        return tk::trf(tk::trn("{0} updated their avatar", "{0} updated their avatars", n),
                       {label});
    case A::AvatarRemoved:
        return tk::trf(tk::trn("{0} cleared their avatar", "{0} cleared their avatars", n),
                       {label});
    case A::DisplayNameChanged:
        return tk::trf(
            tk::trn("{0} updated their display name", "{0} updated their display names", n),
            {label});
    case A::DisplayNameRemoved:
        return tk::trf(
            tk::trn("{0} cleared their display name", "{0} cleared their display names", n),
            {label});
    case A::ProfileChanged:
        return tk::trf(tk::trn("{0} updated their display name and avatar",
                               "{0} updated their display names and avatars", n),
                       {label});
    }
    return label;
}

std::string membership_target_label(const MessageRowData& m)
{
    return m.membership_target_name.empty() ? m.membership_target_user_id
                                            : m.membership_target_name;
}

// Bubbles layout with the "Center system messages" option on.
bool system_messages_centered()
{
    const auto& settings = tesseract::Settings::instance();
    return settings.message_layout == tesseract::Settings::MessageLayout::Bubbles &&
           settings.system_message_timeline_alignment ==
               tesseract::Settings::SystemMessageTimelineAlignment::Center;
}

} // namespace

bool membership_avatar_hit(tk::Rect row_rect, tk::Point world)
{
    const float r = kMembershipAvatarD * 0.5f;
    const float dx = world.x - (row_rect.x + kMsgListPadX + r);
    const float dy = world.y - (row_rect.y + kPinnedEventH * 0.5f);
    return dx * dx + dy * dy <= r * r;
}

// One collapsed-summary line: the phrase for every row of `run`. People are
// counted once however many rows they have (John changing his avatar twice
// reads "John changed their avatar", not "John and John …"). A line about a
// single row keeps the target's pronoun and the event's reason; one person
// with several rows keeps the pronoun but no reason (it belongs to one event).
std::string membership_run_phrase(const std::vector<MessageRowData>& msgs,
                                  const MembershipActionRun& run)
{
    if (!run.state_type.empty())
    {
        const std::size_t n = run.rows.size();
        const MessageRowData& first_state = msgs[run.rows.front()];
        const bool one_sender = std::all_of(run.rows.begin(), run.rows.end(),
                                            [&](std::size_t i)
                                            {
                                                return msgs[i].sender == first_state.sender;
                                            });
        if (run.state_summary)
        {
            return state_summary_run_phrase(one_sender ? first_state.member_label() : std::string(),
                                            n);
        }
        if (n == 1 || first_state.kind != MessageRowData::Kind::StateEvent)
        {
            // A repeated name/topic reads as its newest event.
            return membership_expanded_phrase(msgs[run.rows.back()]);
        }
        return state_event_run_phrase(one_sender ? first_state.member_label() : std::string(),
                                      first_state.state_type, n, msgs[run.rows.back()]);
    }
    std::vector<std::string> names;
    std::vector<std::string> seen_ids;
    names.reserve(run.rows.size());
    for (std::size_t i : run.rows)
    {
        const MessageRowData& m = msgs[i];
        const std::string& id = m.membership_target_user_id;
        // Rows without a target id (shouldn't happen) are never merged.
        if (!id.empty() && std::find(seen_ids.begin(), seen_ids.end(), id) != seen_ids.end())
        {
            continue;
        }
        seen_ids.push_back(id);
        names.push_back(membership_target_label(m));
    }
    const MessageRowData& first = msgs[run.rows.front()];
    if (run.rows.size() == 1)
    {
        return with_membership_reason(
            membership_summary_phrase(run.action, names, first.target_pronoun), first);
    }
    if (names.size() == 1)
    {
        return membership_summary_phrase(run.action, names, first.target_pronoun);
    }
    return membership_summary_phrase(run.action, names, "their");
}

static bool is_virtual_event(MessageRowData::Kind k)
{
    using Kind = MessageRowData::Kind;
    return k == Kind::DaySeparator || k == Kind::ReadMarker || k == Kind::TimelineStart ||
           k == Kind::PinnedEvent || k == Kind::CallNotification || k == Kind::Membership ||
           k == Kind::RoomName || k == Kind::RoomTombstone || k == Kind::DevUnhandled ||
           k == Kind::StateEvent || k == Kind::RoomTopic;
}

bool is_day_separator_newer(const std::vector<MessageRowData>& msgs, std::size_t index)
{
    if (index >= msgs.size() || msgs[index].timestamp_ms == 0)
    {
        return true;
    }
    const long day = local_day(msgs[index].timestamp_ms);
    const long today = today_day();
    for (std::size_t i = 0; i < index; ++i)
    {
        const auto& r = msgs[i];
        if (is_virtual_event(r.kind) || r.timestamp_ms == 0)
        {
            continue;
        }
        const long above = local_day(r.timestamp_ms);
        if (above >= day && above <= today)
        {
            return false;
        }
    }
    return true;
}

std::uint64_t latest_day_timestamp(const std::vector<MessageRowData>& msgs, std::size_t index)
{
    if (index >= msgs.size())
    {
        return 0;
    }
    const long today = today_day();
    std::uint64_t latest = msgs[index].timestamp_ms;
    for (std::size_t i = 0; i < index; ++i)
    {
        const std::uint64_t ts = msgs[i].timestamp_ms;
        if (!is_virtual_event(msgs[i].kind) && ts > latest && local_day(ts) <= today)
        {
            latest = ts;
        }
    }
    return latest;
}

// Kinds whose body/caption can be edited in place. Image/File/Video carry an
// MSC2530 caption in `body` (rendered via `has_filename_caption`), editable
// exactly like a text message. Audio/Voice are excluded: their cards never
// render a caption line today (see TimelineMediaController::paint_audio_card /
// paint_voice_card), so an edit affordance there would prefill and submit
// text the user can never see rendered — a separate pre-existing gap, not
// something to paper over here. Sticker is excluded (no user-supplied
// caption); Notice/Emote stay excluded, matching existing text-editability
// behavior.
static bool is_editable_kind(MessageRowData::Kind k)
{
    using Kind = MessageRowData::Kind;
    return k == Kind::Text || k == Kind::Image || k == Kind::File || k == Kind::Video;
}

// "{profile} via {member}" for a row with an MSC4144 profile name.
static std::string speaker_label(const MessageRowData& m)
{
    return tk::trf(tk::tr("{0} via {1}"), {m.display_name(), m.member_label()});
}

// Name a row is attributed to: "cat via Alice" for a profile row, else the
// member's name (or mxid), with the mxid added when the name is shared.
static std::string speaker_name(const MessageRowData& m)
{
    return m.shows_via() ? speaker_label(m) : m.member_label();
}

// Key the sender name colour is hashed from: per profile, so personas relayed
// through one account look different.
static std::string sender_color_key(const MessageRowData& m)
{
    return m.has_profile() ? m.sender + '\n' + m.profile_id : m.sender;
}

// Name an emote row ("* Alice waves") attributes the action to. A forwarded
// (MSC4553) emote is the *original* author's, never the forwarder's; the
// generic label stands in when the forward names nobody.
static std::string emote_author_name(const MessageRowData& m)
{
    if (m.forwarded)
    {
        const std::string& who = m.forwarded_author();
        return who.empty() ? tk::tr("Sender") : who;
    }
    return speaker_name(m);
}

std::string irc_emote_actor(const MessageRowData& m)
{
    if (!m.forwarded)
    {
        return speaker_name(m);
    }
    const std::string& author = m.forwarded_author();
    return author.empty() ? tk::trf(tk::tr("{0} forwarded:"), {speaker_name(m)})
                          : tk::trf(tk::tr("{0} forwarded: {1}"), {speaker_name(m), author});
}

// ─────────────────────────────────────────────────────────────────────────
// Row layout strategy. A real message row's measure + paint is delegated to
// one of two implementations (ClassicRowRenderer / BubbleRowRenderer,
// defined after the Adapter class) selected from
// Settings::message_layout. Both call straight back into
// MessageListView::Adapter's private helpers, so every font cache, hit-test
// rect and animation lives in one place — the renderer only decides the
// horizontal geometry / anchors and whether to draw a bubble.
// ─────────────────────────────────────────────────────────────────────────

struct RowMeasureCtx
{
    MessageListView::Adapter& ad;
    const MessageRowData& m;
    tk::LayoutCtx& ctx;
    std::size_t index;
    float width;
    bool cont;
};

struct RowPaintCtx
{
    MessageListView::Adapter& ad;
    const MessageRowData& m;
    tk::PaintCtx& ctx;
    tk::Rect bounds;
    std::size_t index = 0;
    bool hovered = false;
    bool cont = false;
};

class MessageRowRenderer
{
public:
    using Adapter = MessageListView::Adapter;

    virtual ~MessageRowRenderer() = default;
    virtual float measure(const RowMeasureCtx&) = 0;
    virtual void paint(const RowPaintCtx&) = 0;
    virtual const char* name() const = 0;

    // ── Layout traits consulted by the shared Adapter helpers ────────────
    // Each has a Classic/Bubble default here; only IrcRowRenderer overrides.
    // The two defaults that need a complete Adapter are defined out-of-line
    // after the Adapter class (this declaration precedes it).

    // Message body renders in the platform monospace face.
    virtual bool monospace_body() const
    {
        return false;
    }

    // Membership rows draw the target user's avatar (clickable → profile).
    virtual bool membership_avatars() const
    {
        return true;
    }

    // "[HH:MM] <nick> " spans baked onto the front of a flat single-section
    // body so wrapped lines fall flush-left (mIRC). Empty = no prefix.
    virtual std::vector<tk::TextSpan> body_prefix_spans(const MessageRowData&, bool /*dark*/) const
    {
        return {};
    }
    // Plain form of the above, mixed into the body-layout cache key.
    virtual std::string body_prefix_key(const MessageRowData&) const
    {
        return {};
    }

    // Spans for an m.emote ("/me") row.
    virtual std::vector<tk::TextSpan> emote_spans(const MessageRowData&, bool revealed, bool dark,
                                                  const Adapter&) const;

    // Virtual/system rows. Return true when handled; false → the Adapter
    // draws its default (Classic/Bubble) rendering.
    virtual bool paint_day_separator(const MessageRowData&, tk::PaintCtx&, tk::Rect,
                                     const Adapter&) const
    {
        return false;
    }
    virtual bool paint_read_marker(tk::PaintCtx&, tk::Rect, const Adapter&) const
    {
        return false;
    }
    virtual bool paint_membership_line(std::size_t, const MessageRowData&, tk::PaintCtx&, tk::Rect,
                                       const Adapter&) const
    {
        return false;
    }
    virtual bool paint_membership_summary(std::size_t /*start*/, std::size_t /*end*/, tk::PaintCtx&,
                                          tk::Rect, const Adapter&) const
    {
        return false;
    }

    // Forward attribution — "Forwarded from …" above a forwarded (MSC4553)
    // row, before the reply context. Defaults (defined after the Adapter) draw
    // the glyph + muted label; IRC overrides with a plain scrollback line.
    virtual float measure_forward_context(const MessageRowData& m, tk::LayoutCtx&, float col_w,
                                          const Adapter&) const;
    virtual float paint_forward_context(const MessageRowData& m, tk::PaintCtx&, float x, float y,
                                        float col_w, const Adapter&) const;

    // Bot command line — the MSC4391 invocation a row carries, after the
    // forward line. Defaults draw glyph + muted label; IRC draws a plain line.
    virtual float measure_bot_command_context(const MessageRowData& m, tk::LayoutCtx&, float col_w,
                                              const Adapter&) const;
    virtual float paint_bot_command_context(const MessageRowData& m, tk::PaintCtx&, float x,
                                            float y, float col_w, const Adapter&) const;

    // Reply context — the message this row is a reply to.
    virtual float measure_reply_context(const MessageRowData& m, tk::LayoutCtx&, float /*col_w*/,
                                        const Adapter&) const
    {
        if (!m.has_reply())
        {
            return 0.0f;
        }
        return (m.has_reply_image() ? kQuoteImageBlockH : kQuoteBlockH) + kQuoteGapAfter;
    }
    virtual float paint_reply_context(const MessageRowData& m, tk::PaintCtx&, float x, float y,
                                      float col_w, const Adapter&) const;
};

std::unique_ptr<MessageRowRenderer> make_row_renderer(tesseract::Settings::MessageLayout);

// Screen-reader description of a message's content (not its sender):
// deleted / undecryptable text, the media kind or caption, the file name,
// or the plain body. Shared with RoomMediaView's thumbnails.
std::string message_access_body(const MessageRowData& m, bool hide_spoilers)
{
    using Kind = MessageRowData::Kind;
    // The plain body repeats what a spoiler hides.
    if (hide_spoilers && m.formatted_body.find("data-mx-spoiler") != std::string::npos)
    {
        std::string text;
        bool in_spoiler = false;
        for (const auto& sp : html_to_spans(m.formatted_body, false))
        {
            if (!sp.spoiler)
            {
                text += sp.is_image ? sp.image_alt : sp.text;
            }
            else if (!in_spoiler)
            {
                text += tk::tr("[Spoiler]");
            }
            in_spoiler = sp.spoiler;
        }
        return text;
    }
    switch (m.kind)
    {
    case Kind::Redacted:
        return tk::tr("Message deleted");
    case Kind::Utd:
        return tk::tr("Unable to decrypt message");
    case Kind::Image:
        return m.has_filename_caption && !m.body.empty() ? m.body : tk::tr("Image");
    case Kind::Sticker:
        return tk::tr("Sticker");
    case Kind::File:
        return m.file_name.empty() ? tk::tr("File") : m.file_name;
    case Kind::Audio:
        return tk::tr("Audio message");
    case Kind::Voice:
        return tk::tr("Voice message");
    case Kind::Video:
        return m.has_filename_caption && !m.body.empty() ? m.body : tk::tr("Video");
    case Kind::Location:
        if (!m.location_description.empty())
        {
            return m.location_description;
        }
        if (m.location_live_share)
        {
            return live_location_status_text(m, live_now_ms());
        }
        return tk::tr("Location");
    case Kind::Poll:
        return m.body.empty() ? tk::tr("Poll") : m.body;
    default:
        break;
    }
    // A formatted body with a table reads as its text with each table
    // summarised ("Table, 3 rows, 2 columns: a, b; c, d") instead of the
    // raw Markdown source in `body`.
    if (m.formatted_body.find("<table") != std::string::npos)
    {
        // Parsed once per distinct body: the access tree is rebuilt often
        // while a screen reader is attached, and every row is named on each
        // rebuild. UI-thread only; keyed by a 128-bit SipHash (random
        // per-process key, so a sender can't craft a colliding body) so the
        // cache never retains the (arbitrarily large) bodies themselves, and
        // bounded by a crude clear-when-full.
        static std::unordered_map<tk::SipDigest, std::string, tk::SipDigestHash> table_text_cache;
        static const tk::SipKey sip_key = tk::random_sip_key();
        const tk::SipDigest body_key = tk::siphash128(sip_key, m.formatted_body);
        if (auto it = table_text_cache.find(body_key); it != table_text_cache.end())
        {
            return it->second.empty() ? m.body : it->second;
        }
        if (table_text_cache.size() > 256)
        {
            table_text_cache.clear();
        }
        std::string& cached = table_text_cache[body_key];
        auto spans_text = [](const std::vector<tk::TextSpan>& spans)
        {
            std::string t;
            for (const auto& sp : spans)
            {
                t += sp.text;
            }
            return t;
        };
        std::string out;
        for (const auto& block : html_to_blocks(m.formatted_body))
        {
            std::string piece;
            if (block.kind == BodyBlock::Kind::Rule)
            {
                piece = "---";
            }
            else if (block.kind == BodyBlock::Kind::Table)
            {
                const auto& rows = block.table.rows;
                const std::size_t cols = block.table.col_align.size();
                std::string cells;
                for (std::size_t r = 0; r < rows.size(); ++r)
                {
                    std::string line;
                    for (std::size_t c = 0; c < rows[r].size(); ++c)
                    {
                        line += (c ? tk::tr(", ") : std::string()) + spans_text(rows[r][c].spans);
                    }
                    cells += (r ? tk::tr("; ") : std::string()) + line;
                }
                piece =
                    tk::trf(tk::tr("Table, {0}, {1}: {2}"),
                            {tk::trf(tk::trn("{0} row", "{0} rows", static_cast<long>(rows.size())),
                                     {std::to_string(rows.size())}),
                             tk::trf(tk::trn("{0} column", "{0} columns", static_cast<long>(cols)),
                                     {std::to_string(cols)}),
                             cells});
            }
            else
            {
                piece = spans_text(block.spans);
            }
            if (!piece.empty())
            {
                out += (out.empty() ? std::string() : std::string(" ")) + piece;
            }
        }
        cached = out;
        if (!out.empty())
        {
            return out;
        }
    }
    return m.body;
}

class MessageListView::Adapter : public tk::ListAdapter, public tk::ListAdapterAccessibility
{
public:
    explicit Adapter(MessageListView& owner) : owner_(owner)
    {
    }

    // The optional trailing typing row is a synthetic UI row that is NOT
    // part of messages_ (which mirrors the SDK timeline 1:1). It always
    // sits at index == messages_.size() when active, so it scrolls with
    // the tail and is naturally outside the viewport when the user scrolls
    // up — exactly the requested behaviour.
    bool is_typing_index(std::size_t i) const
    {
        return i == owner_.messages_.size();
    }

    // Returns true if at least one real content row (not DaySeparator,
    // ReadMarker, or TimelineStart) exists after `index`.
    bool has_content_after(std::size_t index) const
    {
        for (std::size_t j = index + 1; j < owner_.messages_.size(); ++j)
        {
            if (!is_virtual_event(owner_.messages_[j].kind))
            {
                return true;
            }
        }
        return false;
    }

    // Returns true only if there is at least one real content row between
    // this index and the next DaySeparator (or the end of the list). Used to
    // suppress day separators that have no visible events beneath them, so
    // consecutive empty-day separators collapse to just the last one.
    bool has_content_before_next_separator(std::size_t index) const
    {
        for (std::size_t j = index + 1; j < owner_.messages_.size(); ++j)
        {
            const MessageRowData::Kind k = owner_.messages_[j].kind;
            if (k == MessageRowData::Kind::DaySeparator)
            {
                return false;
            }
            if (!is_virtual_event(k))
            {
                return true;
            }
        }
        return false;
    }

    bool day_separator_shown(std::size_t index) const
    {
        return has_content_before_next_separator(index) &&
               tesseract::views::is_day_separator_newer(owner_.messages_, index);
    }

    // Thin delegates over owner_.messages_ — the actual logic lives in the
    // free functions of the same name (declared in MessageListView.h) so it
    // is unit-testable without a live MessageListView/Adapter.
    bool is_membership_group_start(std::size_t index) const
    {
        return tesseract::views::is_membership_group_start(owner_.messages_, index);
    }
    std::size_t membership_group_end(std::size_t start) const
    {
        return tesseract::views::membership_group_end(owner_.messages_, start);
    }
    std::size_t membership_group_start_of(std::size_t index) const
    {
        return tesseract::views::membership_group_start_of(owner_.messages_, index);
    }
    std::vector<MembershipActionRun> membership_group_actions(std::size_t start,
                                                              std::size_t end) const
    {
        return tesseract::views::membership_group_actions(owner_.messages_, start, end);
    }
    bool membership_group_expandable(std::size_t start) const
    {
        return tesseract::views::membership_group_expandable(owner_.messages_, start);
    }
    // Whether row `index` takes part in a membership group: any Membership
    // row, and a state row only next to another Membership/state row.
    // An ungrouped state row keeps its standalone one-line path.
    bool membership_row_grouped(std::size_t index) const
    {
        return tesseract::views::is_membership_group_member(owner_.messages_, index);
    }
    // Whether run `i` of `runs` occupies a slot in the avatar-hit lists
    // (centered_avatar_offsets / membership_avatar_rows). A state run has
    // no avatar, but while a non-state line follows it the slot is kept as an
    // inert placeholder so line indices still match the painted lines.
    static bool run_has_avatar_slot(const std::vector<MembershipActionRun>& runs, std::size_t i)
    {
        if (runs[i].state_type.empty())
        {
            return true;
        }
        for (std::size_t j = i + 1; j < runs.size(); ++j)
        {
            if (runs[j].state_type.empty())
            {
                return true;
            }
        }
        return false;
    }
    // A group start row shows its collapsed summary (one line per action)
    // when it can't be expanded or isn't expanded right now.
    bool membership_group_collapsed(std::size_t start) const
    {
        return !membership_group_expandable(start) ||
               !owner_.membership_groups_.is_expanded(owner_.messages_[start].event_id);
    }

    // Whether Membership row `index` is actually painted (a group start, or a
    // member of an expanded group) — mirrors the dispatch in paint.
    bool membership_row_painted(std::size_t index) const
    {
        if (is_membership_group_start(index))
        {
            return true;
        }
        return owner_.membership_groups_.is_expanded(
            owner_.messages_[membership_group_start_of(index)].event_id);
    }
    // The rows (indices into messages_) whose target avatar painted row
    // `index` shows as clickable, one per painted line in top-to-bottom
    // order: the row itself for a single line, one per action for the
    // summary of a non-expandable group (each of its lines is exactly one
    // event). An expandable collapsed summary has none — a click there
    // expands it — and so does any row on a renderer without avatars.
    std::vector<std::size_t> membership_avatar_rows(std::size_t index) const
    {
        if (!row_renderer_->membership_avatars() || !membership_row_painted(index))
        {
            return {};
        }
        // A state row has no avatar of its own; only a collapsed group start
        // (whose summary lines include the other runs) can yield rows.
        if (is_state_row(owner_.messages_[index]) &&
            !(is_membership_group_start(index) && membership_group_collapsed(index)))
        {
            return {};
        }
        if (!is_membership_group_start(index) || !membership_group_collapsed(index))
        {
            return {index};
        }
        if (membership_group_expandable(index))
        {
            return {};
        }
        std::vector<std::size_t> rows;
        const auto runs = membership_group_actions(index, membership_group_end(index));
        for (std::size_t i = 0; i < runs.size(); ++i)
        {
            // A state line pushes its own (userless) row: no avatar to hit.
            if (run_has_avatar_slot(runs, i))
            {
                rows.push_back(runs[i].rows.front());
            }
        }
        return rows;
    }

    bool membership_avatar_hit_at(std::size_t index, std::size_t line_index, tk::Rect line,
                                  tk::Point world) const
    {
        if (!system_messages_centered())
        {
            return membership_avatar_hit(line, world);
        }
        if (index >= layout_cache_.size() ||
            line_index >= layout_cache_[index].centered_avatar_offsets.size() ||
            !rect_contains(line, world))
        {
            return false;
        }
        const float radius = kMembershipAvatarD * 0.5f;
        const float dx =
            world.x - (line.x + layout_cache_[index].centered_avatar_offsets[line_index] + radius);
        const float dy = world.y - (line.y + kPinnedEventH * 0.5f);
        return dx * dx + dy * dy <= radius * radius;
    }

    std::size_t count() const override
    {
        return owner_.messages_.size() + 1; // +1 for always-present typing row
    }

    // Stable identity so ListView's scroll anchor can relocate the anchored
    // row after a prepend or media-driven height change shifts indices. Real
    // events use their event_id. Virtual rows (separators, markers) and local
    // echoes without an id get a synthetic key combining their kind with the
    // nearest preceding real event_id — stable because a prepend only adds
    // rows above. If that still cannot be matched, locate_anchor_ falls back
    // to the captured index. The \x01 prefix keeps synthetic keys from
    // colliding with real event ids.
    std::string row_key(std::size_t index) const override
    {
        if (is_typing_index(index))
        {
            return "\x01typing";
        }
        if (index >= owner_.messages_.size())
        {
            return {};
        }
        const auto& m = owner_.messages_[index];
        if (!m.event_id.empty())
        {
            return m.event_id;
        }
        std::string nbr;
        for (std::size_t j = index; j-- > 0;)
        {
            if (!owner_.messages_[j].event_id.empty())
            {
                nbr = owner_.messages_[j].event_id;
                break;
            }
        }
        return "\x01" + std::to_string(static_cast<int>(m.kind)) + ":" +
               (nbr.empty() ? std::to_string(index) : nbr);
    }

    // True when `index` is a continuation of the previous row: same
    // sender, not a reply, within the grouping window. Continuation
    // rows suppress the avatar and sender name.
    bool is_cont(std::size_t index) const
    {
        if (index == 0)
        {
            return false;
        }
        const auto& curr = owner_.messages_[index];
        // Virtual rows are never continuations; nor is the row after one.
        using Kind = MessageRowData::Kind;
        if (is_virtual_event(curr.kind))
        {
            return false;
        }
        if (curr.has_reply() || curr.forwarded)
        {
            return false;
        }
        // When the read marker is suppressed (waiting for the SDK to move
        // it after a new message), skip over it so a message from the same
        // sender is still treated as a continuation rather than a new group.
        std::size_t prev_idx = index - 1;
        if (owner_.suppress_read_marker_)
        {
            while (prev_idx > 0 && owner_.messages_[prev_idx].kind == Kind::ReadMarker)
            {
                --prev_idx;
            }
            if (owner_.messages_[prev_idx].kind == Kind::ReadMarker)
            {
                return false;
            }
        }
        const auto& prev = owner_.messages_[prev_idx];
        if (is_virtual_event(prev.kind))
        {
            return false;
        }
        if (prev.sender != curr.sender || prev.profile_id != curr.profile_id)
        {
            return false;
        }
        int interval_s = tesseract::Settings::instance().message_group_interval_s;
        if (interval_s <= 0)
        {
            return false;
        }
        if (curr.timestamp_ms < prev.timestamp_ms)
        {
            return false;
        }
        return (curr.timestamp_ms - prev.timestamp_ms) <=
               static_cast<std::uint64_t>(interval_s) * 1000;
    }

    // Rows here are not independent: a row's height depends on its predecessor
    // (continuation grouping via is_cont) and adjacent virtual rows' visibility
    // depends on neighbouring content (day separators, read markers). So a
    // change at `i` can also change the row after it and any virtual rows
    // immediately before it. Widen the targeted-invalidation span to cover
    // that bounded neighbourhood. (Rare visibility flips of a *distant* trailing
    // read marker self-heal on the next full rebuild — width/theme change or
    // set_messages — and any read-marker update forces a full rebuild anyway.)
    void height_dependency_span(std::size_t i, std::size_t& lo, std::size_t& hi) const override
    {
        const auto& msgs = owner_.messages_;
        const std::size_t n = msgs.size();
        if (n == 0)
        {
            lo = 0;
            hi = 0;
            return;
        }
        if (i >= n)
        {
            i = n - 1;
        }
        auto is_virtual = [](MessageRowData::Kind k)
        {
            return is_virtual_event(k);
        };
        // Backward: consecutive virtual rows immediately before i (their
        // visibility flips exactly when content appears/disappears beside them).
        std::size_t a = i;
        while (a > 0 && is_virtual(msgs[a - 1].kind))
        {
            --a;
        }
        // Forward: the next content row's continuation depends on row i; step
        // over any virtual rows (a suppressed read marker is skipped by is_cont)
        // to reach it.
        std::size_t b = i + 1;
        while (b < n && is_virtual(msgs[b].kind))
        {
            ++b;
        }
        if (b < n)
        {
            ++b; // include that next content row
        }
        // Out of date order, row i can also hide a separator far below it.
        if (!is_virtual(msgs[i].kind) && msgs[i].timestamp_ms != 0)
        {
            const long day = local_day(msgs[i].timestamp_ms);
            for (std::size_t j = b; j < n; ++j)
            {
                if (msgs[j].kind == MessageRowData::Kind::DaySeparator &&
                    local_day(msgs[j].timestamp_ms) <= day)
                {
                    b = j + 1;
                }
            }
        }
        lo = a;
        hi = b;
    }

    float measure_row_height(std::size_t index, tk::LayoutCtx& ctx, float width) override
    {
        // Keep row_renderer_ current before any helper (including the
        // virtual-row height math and the shared body helpers) consults it.
        sync_row_renderer_();
        note_theme_(ctx.theme);
        if (is_typing_index(index))
        {
            return kTypingRowH;
        }
        if (index >= owner_.messages_.size())
        {
            return 0;
        }
        const auto& m = owner_.messages_[index];
        using Kind = MessageRowData::Kind;
        if (m.kind == Kind::DaySeparator)
        {
            return day_separator_shown(index) ? kDaySepH : 0.0f;
        }
        if (m.kind == Kind::ReadMarker)
        {
            return (owner_.suppress_read_marker_ || !has_content_after(index)) ? 0.0f
                                                                               : kReadMarkerH;
        }
        if (m.kind == Kind::TimelineStart)
        {
            return kTimelineStartH + (owner_.predecessor_available_ ? kPredecessorLinkH : 0.0f);
        }
        if (m.kind == Kind::PinnedEvent)
        {
            return kPinnedEventH;
        }
        if (m.kind == Kind::CallNotification)
        {
            return kPinnedEventH;
        }
        if (is_absorbed_bridge_info_row(owner_.messages_, index))
        {
            return 0.0f; // grouped into the previous bridge-information row
        }
        const bool grouped_acl = is_state_row(m) && membership_row_grouped(index);
        if (m.kind == Kind::RoomTombstone || m.kind == Kind::DevUnhandled ||
            (is_state_row(m) && !grouped_acl))
        {
            return kPinnedEventH;
        }
        if (m.kind == Kind::Membership || grouped_acl)
        {
            auto& avatar_offsets = cache_for(index).centered_avatar_offsets;
            avatar_offsets.clear();
            if (system_messages_centered())
            {
                const float column_w = owner_.column_for_(width).w;
                if (is_membership_group_start(index) && membership_group_collapsed(index))
                {
                    const auto runs = membership_group_actions(index, membership_group_end(index));
                    for (std::size_t i = 0; i < runs.size(); ++i)
                    {
                        const auto& run = runs[i];
                        auto line = centered_system_message_layout_(
                            ctx.factory, column_w, membership_run_phrase(owner_.messages_, run),
                            !run.state_type.empty() ? 0 : std::min<std::size_t>(run.rows.size(), 3),
                            {});
                        if (run_has_avatar_slot(runs, i))
                        {
                            avatar_offsets.push_back(line.avatar_x);
                        }
                    }
                }
                else if (!is_state_row(m) && membership_row_painted(index))
                {
                    auto line = centered_system_message_layout_(ctx.factory, column_w,
                                                                membership_expanded_phrase(m), 1,
                                                                format_hhmm(m.timestamp_ms));
                    avatar_offsets.push_back(line.avatar_x);
                }
            }
            // A collapsed group-start row is one line per distinct action
            // (the summary); expanded, it's the first member's own line.
            // Non-start rows are 0 height while their group is collapsed
            // (absorbed into the start row's summary) and one line tall
            // once expanded.
            if (is_membership_group_start(index))
            {
                if (!membership_group_collapsed(index))
                {
                    return kPinnedEventH;
                }
                const std::size_t lines =
                    membership_group_actions(index, membership_group_end(index)).size();
                return kPinnedEventH * static_cast<float>(lines);
            }
            std::size_t start = membership_group_start_of(index);
            return owner_.membership_groups_.is_expanded(owner_.messages_[start].event_id)
                       ? kPinnedEventH
                       : 0.0f;
        }
        return row_renderer_->measure(
            {*this, m, ctx, index, owner_.column_for_(width).w, is_cont(index)});
    }

    // Historical message-row height math. ClassicRowRenderer::measure
    // delegates straight here; BubbleRowRenderer computes its own. The
    // paint-side counterpart is render_classic_row_.
    float measure_classic_row_(const RowMeasureCtx& mc)
    {
        const MessageRowData& m = mc.m;
        tk::LayoutCtx& ctx = mc.ctx;
        const float width = mc.width;
        const bool cont = mc.cont;
        float body_w =
            std::max(0.0f, body_text_max_width(width) - receipt_reserve_width(m, ctx.factory));
        float body_h = measure_body_block_height(m, ctx, body_w);
        float eff_chip_h = chip_h();
        float chips_h = !m.reactions.empty() ? eff_chip_h : 0.0f;
        float top_pad = cont ? kContPadY : kMsgListPadY;
        float header_h = cont ? 0.0f : kMsgListAvatarSize;
        float raw_h = top_pad + header_h + body_h + chips_h + kMsgListPadY;
        // The row is NOT inflated to fit the 28 px hover action pill: the
        // pill always sits flush above the row's own top edge and overflows
        // upward into whatever is painted above it (see
        // paint_hover_action_pill_).
        // Thread preview chip ("N replies"): adds a small band under any
        // thread-root row that has at least one reply. Click fires
        // on_thread_preview_clicked.
        if (m.is_thread_root && m.thread_reply_count > 0)
        {
            raw_h += kThreadChipH + kThreadChipGap;
        }
        return raw_h;
    }

    static tk::Color sender_color(const std::string& name, const tk::Theme& theme)
    {
        if (theme.high_contrast)
        {
            return theme.palette.text_primary;
        }
        const tk::ThemeMode mode = theme.mode;
        static constexpr tk::Color kLight[] = {
            tk::Color::rgb(0xC0392B), tk::Color::rgb(0xD35400), tk::Color::rgb(0x6E7D00),
            tk::Color::rgb(0x1E8449), tk::Color::rgb(0x117A65), tk::Color::rgb(0x1565C0),
            tk::Color::rgb(0x6A1B9A), tk::Color::rgb(0xAD1457),
        };
        static constexpr tk::Color kDark[] = {
            tk::Color::rgb(0xFF8A80), tk::Color::rgb(0xFFAB40), tk::Color::rgb(0xD4E157),
            tk::Color::rgb(0x69F0AE), tk::Color::rgb(0x4DD0E1), tk::Color::rgb(0x82B1FF),
            tk::Color::rgb(0xCE93D8), tk::Color::rgb(0xF48FB1),
        };
        // FNV-1a: std::hash<std::string> differs between standard libraries,
        // which would give one sender a different colour on each platform.
        std::uint32_t h = 2166136261u;
        for (const unsigned char c : name)
        {
            h ^= c;
            h *= 16777619u;
        }
        if (mode == tk::ThemeMode::Dark)
        {
            return kDark[h % std::size(kDark)];
        }
        return kLight[h % std::size(kLight)];
    }

    void paint_row(std::size_t index, tk::PaintCtx& ctx, tk::Rect bounds, bool /*selected*/,
                   bool hovered) override
    {
        // Keep row_renderer_ current before any helper (including the
        // virtual-row system-line painters) consults it.
        sync_row_renderer_();
        note_theme_(ctx.theme);
        // Everything but a day separator lays out inside the content column.
        if (index >= owner_.messages_.size() ||
            owner_.messages_[index].kind != MessageRowData::Kind::DaySeparator)
        {
            bounds = owner_.column_rect_(bounds);
        }
        if (is_typing_index(index))
        {
            paint_typing_row(ctx, bounds);
            return;
        }
        if (index >= owner_.messages_.size())
        {
            return;
        }
        const auto& m = owner_.messages_[index];

        // Virtual items get their own minimal rendering — no avatar/body layout.
        using Kind = MessageRowData::Kind;
        if (m.kind == Kind::DaySeparator)
        {
            if (day_separator_shown(index))
            {
                paint_day_separator(m, ctx, bounds);
            }
            return;
        }
        if (m.kind == Kind::ReadMarker)
        {
            if (!owner_.suppress_read_marker_ && has_content_after(index))
            {
                paint_read_marker(ctx, bounds);
            }
            return;
        }
        if (m.kind == Kind::TimelineStart)
        {
            paint_timeline_start(ctx, bounds);
            return;
        }
        if (m.kind == Kind::PinnedEvent)
        {
            paint_pinned_event(m, ctx, bounds);
            return;
        }
        if (m.kind == Kind::CallNotification)
        {
            paint_call_notification(m, ctx, bounds);
            return;
        }
        const bool grouped_acl = is_state_row(m) && membership_row_grouped(index);
        if (m.kind == Kind::RoomName && !grouped_acl)
        {
            paint_room_name_change(m, ctx, bounds);
            return;
        }
        if (m.kind == Kind::RoomTombstone)
        {
            paint_room_name_change(m, ctx, bounds, room_tombstone_phrase(m));
            return;
        }
        if (m.kind == Kind::RoomTopic && !grouped_acl)
        {
            paint_room_name_change(m, ctx, bounds, room_topic_change_phrase(m));
            return;
        }
        if (m.kind == Kind::DevUnhandled)
        {
            if (is_absorbed_bridge_info_row(owner_.messages_, index))
            {
                return; // grouped into the previous bridge-information row
            }
            paint_room_name_change(m, ctx, bounds, dev_unhandled_phrase(m));
            return;
        }
        if (m.kind == Kind::StateEvent && !grouped_acl)
        {
            paint_room_name_change(m, ctx, bounds, state_event_phrase(m));
            return;
        }
        if (m.kind == Kind::Membership || grouped_acl)
        {
            // An expanded state row is a plain pinned-style line, no avatar.
            auto paint_member_line = [&]
            {
                if (grouped_acl)
                {
                    paint_room_name_change(m, ctx, bounds, membership_expanded_phrase(m));
                }
                else
                {
                    paint_membership_line(index, m, ctx, bounds);
                }
            };
            if (is_membership_group_start(index))
            {
                if (membership_group_collapsed(index))
                {
                    paint_membership_summary(index, membership_group_end(index), ctx, bounds);
                }
                else
                {
                    paint_member_line();
                }
            }
            else
            {
                std::size_t start = membership_group_start_of(index);
                if (owner_.membership_groups_.is_expanded(owner_.messages_[start].event_id))
                {
                    paint_member_line();
                }
            }
            return;
        }

        row_renderer_->paint({*this, m, ctx, bounds, index, hovered, is_cont(index)});
    }

    // Historical message-row paint. ClassicRowRenderer::paint delegates
    // straight here; BubbleRowRenderer drives the same helpers with
    // bubble-relative anchors. Every anchor here is the pre-bubble value.
    void render_classic_row_(const RowPaintCtx& rp)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool cont = rp.cont;

        paint_row_tints_(rp);
        begin_row_hover_capture_(rp);

        // Avatar column centre — also the hover-timestamp centre.
        const float avatar_cx = bounds.x + kMsgListPadX + kMsgListAvatarSize * 0.5f;
        const float avatar_cy = bounds.y + kMsgListPadY + kMsgListAvatarSize * 0.5f;
        // Right-of-avatar body column (same indent for cont + non-cont).
        const float col_x = bounds.x + kMsgListPadX + kMsgListAvatarSize + kMsgListAvatarGap;
        const float col_w = std::max(0.0f, bounds.x + bounds.w - col_x - kMsgListPadX -
                                               receipt_reserve_width(m, ctx.factory));

        paint_avatar_and_sender_(rp, avatar_cx, avatar_cy, col_x, col_w);

        const float body_top =
            cont ? (bounds.y + kContPadY) : (bounds.y + kMsgListPadY + kMsgListAvatarSize);
        const float cursor = paint_body_block(m, ctx, col_x, body_top, col_w);

        const float right_edge_base = bounds.x + bounds.w - kMsgListPadX;
        paint_hover_action_pill_(rp, right_edge_base);
        const float disc_cy = paint_reaction_strip_(rp, col_x, cursor);
        paint_read_receipts_(rp, right_edge_base, disc_cy);
        paint_pending_indicator_(rp, right_edge_base, cursor);
        paint_hover_timestamp_(rp, avatar_cx);

        if (m.is_thread_root && m.thread_reply_count > 0)
        {
            paint_thread_chip(m, ctx, bounds, col_x, col_w);
        }
    }

    // ── Shared per-row paint helpers ─────────────────────────────────────
    // Bodies moved verbatim from the old paint_row; both renderers call
    // them, passing their own anchors. Classic passes the historical
    // hardcoded values so its output is unchanged.

    // Search-match / hover cross-fade / jump-flash tints behind the row.
    void paint_row_tints_(const RowPaintCtx& rp)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool hovered = rp.hovered;

        // Highlight rect — inset a few px from the row's left/right edges
        // and rounded, so hover/search-match tint float within the row
        // rather than touching the timeline edges (matches the room-list
        // treatment and Slack/Discord message-hover conventions).
        const tk::Rect highlight_bounds{bounds.x + tesseract::visual::kSpaceXS, bounds.y,
                                        bounds.w - 2.0f * tesseract::visual::kSpaceXS, bounds.h};

        // Search match tint — subtle accent fill behind the row.
        // Painted before the hover highlight so hover layers on top.
        if (!owner_.search_match_ids_.empty() && !m.event_id.empty() &&
            owner_.search_match_ids_.contains(m.event_id))
        {
            ctx.canvas.fill_rounded_rect(highlight_bounds, tesseract::visual::kRadiusSM,
                                         ctx.theme.palette.accent.with_alpha(25));
        }

        const float row_hover_fade = update_hover_fade(m.event_id, hovered);
        if (row_hover_fade > 0.0f)
        {
            const tk::Color subtle = ctx.theme.palette.subtle_hover;
            ctx.canvas.fill_rounded_rect(highlight_bounds, tesseract::visual::kRadiusSM,
                                         subtle.with_alpha(static_cast<std::uint8_t>(
                                             row_hover_fade * static_cast<float>(subtle.a))));
        }

        // Jump-highlight flash — brief accent tint on the row just landed on
        // by a quote-click or scroll_to_event_id() jump (see
        // start_jump_highlight). Painted after the hover tint so hovering
        // the jumped-to row doesn't visually cancel the flash.
        if (!owner_.jump_highlight_event_id_.empty() &&
            m.event_id == owner_.jump_highlight_event_id_)
        {
            const float duration_ms = (owner_.jump_highlight_fade_.target() > 0.5f)
                                          ? kJumpHighlightFadeInMs
                                          : kJumpHighlightFadeOutMs;
            const float fade = owner_.jump_highlight_fade_.step(duration_ms);
            if (owner_.jump_highlight_fade_.still_animating() && owner_.request_repaint_)
            {
                owner_.request_repaint_();
            }
            if (fade > 0.0f)
            {
                ctx.canvas.fill_rounded_rect(
                    highlight_bounds, tesseract::visual::kRadiusSM,
                    ctx.theme.palette.accent.with_alpha(
                        static_cast<std::uint8_t>(fade * kJumpHighlightPeakAlpha)));
            }
        }
    }

    // Reset the hover-geometry record for the row about to be painted.
    void begin_row_hover_capture_(const RowPaintCtx& rp)
    {
        const tk::Rect bounds = rp.bounds;
        const std::size_t index = rp.index;
        const bool hovered = rp.hovered;

        if (hovered)
        {
            owner_.hovered_row_geom_.row_index = index;
            owner_.hovered_row_geom_.row_bounds = bounds;
            owner_.hovered_row_geom_.chips.clear();
            owner_.hovered_row_geom_.receipt_discs.clear();
            owner_.hovered_row_geom_.add_button = tk::Rect{};
            owner_.hovered_row_geom_.add_visible = false;
            owner_.hovered_row_geom_.react_button = tk::Rect{};
            owner_.hovered_row_geom_.reply_button = tk::Rect{};
            owner_.hovered_row_geom_.thread_button = tk::Rect{};
            owner_.hovered_row_geom_.failed_marker = tk::Rect{};
            owner_.hovered_row_geom_.edit_button = tk::Rect{};
            owner_.hovered_row_geom_.more_button = tk::Rect{};
            owner_.hovered_row_geom_.retry_button = tk::Rect{};
            owner_.hovered_row_geom_.abort_button = tk::Rect{};
            owner_.hovered_row_geom_.receipt_overflow = tk::Rect{};
            owner_.hovered_row_geom_.status_emoji = tk::Rect{};
            owner_.hovered_row_geom_.action_pill_bounds = tk::Rect{};
        }
    }

    // Avatar disc + sender name. Self-guards on !cont; the caller decides
    // whether to invoke it at all (Bubble skips it for the local user).
    // `sender_x` is where the name is drawn; `sender_max_w` is how wide it may
    // be before ellipsising. In bubble mode the two differ from the body
    // column — the name gets the full row width, not the hugged bubble width.
    void paint_avatar_and_sender_(const RowPaintCtx& rp, float avatar_cx, float avatar_cy,
                                  float sender_x, float sender_max_w, bool draw_name = true,
                                  bool right_align = false)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const std::size_t index = rp.index;
        const bool cont = rp.cont;

        if (!cont)
        {
            // Avatar disc / initials.
            const tk::Image* avatar = nullptr;
            if (owner_.avatar_provider_ && !m.display_avatar_key().empty())
            {
                avatar = owner_.avatar_provider_(m.display_avatar_key());
            }
            draw_avatar(ctx.canvas, avatar, {avatar_cx, avatar_cy}, kMsgListAvatarSize,
                        m.display_name(), ctx.theme.palette.avatar_initials_bg,
                        ctx.theme.palette.avatar_initials_text);
            auto& hit = owner_.sender_geom_[index];
            hit.avatar = {avatar_cx - kMsgListAvatarSize * 0.5f,
                          avatar_cy - kMsgListAvatarSize * 0.5f, kMsgListAvatarSize,
                          kMsgListAvatarSize};
            if (!draw_name)
            {
                return;
            }
            // right_align: sender_x is the RIGHT edge of name+status.

            // Sender name — vertically centered against the avatar disc.
            float sender_y = bounds.y + kMsgListPadY + (kMsgListAvatarSize - sender_h()) * 0.5f;
            auto& rc = cache_for(index);
            const std::string skey = m.display_label();
            // The name colour is per persona (sender + profile id).
            const tk::Color name_col = sender_color(sender_color_key(m), ctx.theme);

            // Opt-in MSC4426 status emoji after the name. Built first so the
            // name can be ellipsised to leave room for it. It belongs to the
            // real account, so it is hidden on profile rows.
            constexpr float kStatusGap = 4.0f;
            const std::string status_key =
                tesseract::Settings::instance().show_sender_status_in_timeline && !m.has_profile()
                    ? m.sender_status_emoji
                    : std::string{};
            if (rc.status_key != status_key)
            {
                rc.status.reset();
                rc.status_key = status_key;
                if (!status_key.empty())
                {
                    tk::TextStyle ts{};
                    ts.role = tk::FontRole::SenderName;
                    rc.status = ctx.factory.build_text(status_key, ts);
                }
                rc.sender_col_w = -1; // name width depends on the emoji width
            }
            const std::string tz_key =
                tesseract::Settings::instance().show_sender_timezone_in_timeline
                    ? owner_.sender_tz_diff_(m.sender)
                    : std::string{};
            if (rc.tz_key != tz_key)
            {
                rc.tz.reset();
                rc.tz_key = tz_key;
                if (!tz_key.empty())
                {
                    tk::TextStyle ts{};
                    ts.role = tk::FontRole::Small;
                    rc.tz = ctx.factory.build_text(tz_key, ts);
                }
                rc.sender_col_w = -1;
            }
            // MSC4144 "via {member}" after the profile name, at most half the
            // sender column.
            const std::string via_key =
                m.shows_via() ? tk::trf(tk::tr("via {0}"), {m.member_label()}) : std::string{};
            const float via_max_w = std::max(0.0f, sender_max_w * 0.5f);
            if (rc.via_key != via_key || (rc.via && rc.via_col_w != via_max_w))
            {
                rc.via.reset();
                rc.via_key = via_key;
                rc.via_col_w = via_max_w;
                if (!via_key.empty())
                {
                    tk::TextStyle ts{};
                    ts.role = tk::FontRole::Small;
                    ts.trim = tk::TextTrim::Ellipsis;
                    ts.max_width = via_max_w;
                    rc.via = ctx.factory.build_text(via_key, ts);
                }
                rc.sender_col_w = -1;
            }
            const float status_w = rc.status ? rc.status->measure().w + kStatusGap : 0.0f;
            const float tz_w = rc.tz ? rc.tz->measure().w + kStatusGap : 0.0f;
            const float via_w = rc.via ? rc.via->measure().w + kStatusGap : 0.0f;
            const float name_max_w = std::max(0.0f, sender_max_w - status_w - via_w - tz_w);

            if (!rc.sender || rc.sender_key != skey || rc.sender_col_w != name_max_w)
            {
                tk::TextStyle s{};
                s.role = tk::FontRole::SenderName;
                s.trim = tk::TextTrim::Ellipsis;
                s.max_width = name_max_w;
                rc.sender = ctx.factory.build_text(skey, s);
                rc.sender_key = skey;
                rc.sender_col_w = name_max_w;
            }
            // Painted width of the whole line, for right-alignment and for
            // the sender hit-test.
            rc.sender_line_w = rc.sender
                                   ? rc.sender->measure().w +
                                         (rc.status ? kStatusGap + rc.status->measure().w : 0.0f) +
                                         (rc.via ? kStatusGap + rc.via->measure().w : 0.0f) +
                                         (rc.tz ? kStatusGap + rc.tz->measure().w : 0.0f)
                                   : 0.0f;
            if (right_align && rc.sender)
            {
                sender_x -= rc.sender_line_w;
            }
            if (rc.sender)
            {
                ctx.canvas.draw_text(*rc.sender, {sender_x, sender_y}, name_col);
                hit.name = {sender_x, sender_y, rc.sender_line_w, sender_h()};
            }
            if (rc.sender && rc.via)
            {
                const tk::Size vsz = rc.via->measure();
                const float vx = sender_x + rc.sender->measure().w +
                                 (rc.status ? kStatusGap + rc.status->measure().w : 0.0f) +
                                 kStatusGap;
                const float vy = sender_y + (sender_h() - vsz.h) * 0.5f;
                ctx.canvas.draw_text(*rc.via, {vx, vy}, ctx.theme.palette.text_secondary);
            }
            if (rc.sender && rc.status)
            {
                const tk::Size nsz = rc.sender->measure();
                const tk::Size esz = rc.status->measure();
                const float ex = sender_x + nsz.w + kStatusGap;
                const float ey = sender_y + (sender_h() - esz.h) * 0.5f;
                ctx.canvas.draw_text(*rc.status, {ex, ey}, name_col);
                if (rp.hovered)
                {
                    owner_.hovered_row_geom_.status_emoji =
                        tk::Rect{ex, sender_y, esz.w, sender_h()};
                }
            }
            if (rc.sender && rc.tz)
            {
                const tk::Size nsz = rc.sender->measure();
                const tk::Size tsz = rc.tz->measure();
                const float tx = sender_x + nsz.w +
                                 (rc.status ? kStatusGap + rc.status->measure().w : 0.0f) +
                                 (rc.via ? kStatusGap + rc.via->measure().w : 0.0f) + kStatusGap;
                const float ty = sender_y + (sender_h() - tsz.h) * 0.5f;
                ctx.canvas.draw_text(*rc.tz, {tx, ty}, ctx.theme.palette.text_secondary);
            }
        }
    }

    // Top-right hover action pill. Always anchored flush above the row's own
    // top edge (may overflow upward into whatever is painted above it — rows
    // are deliberately not inflated to make room, see measure_classic_row_)
    // and right-aligned to `right_edge_base`, a fixed row-edge inset supplied
    // by the caller. One rule for every layout and every row shape (own/
    // other, continuation or not, with or without reactions) — previously
    // each layout picked its own vertical anchor (bottom/centred/top-band)
    // and Bubble's own-message case additionally tracked the bubble's
    // dynamic left edge instead of a fixed inset, which is what made the
    // pill's position "wildly inconsistent" across layouts.
    void paint_hover_action_pill_(const RowPaintCtx& rp, float right_edge_base)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool hovered = rp.hovered;

        // ── Action pill (top-right, all hovered rows) ───────────────────────
        // One compact pill of square cells — react / reply / thread / edit /
        // delete / pin — anchored to the top-right of the row. Each enabled
        // action is a w==h cell separated by a 1px divider; the whole strip
        // uses one rounded background and one outer stroke. The trailing +
        // chip at the end of the reactions strip (painted below) is a
        // secondary entry point to the same reaction picker.
        if (hovered && m.pending_state == MessageRowData::PendingState::None)
        {
            static_cache_.ensure(ctx.factory);

            // Cell list in display order. Conditions match the original
            // per-button gates (own/text for edit, own/non-redacted for
            // delete, can_pin_ for pin, thread visibility + MSC3440 for
            // thread). react is the leftmost cell on any row that can accept
            // reactions; reply is unconditional.
            // Lucide line icons, tinted to the secondary text colour so they
            // read as quiet affordances and adapt to the theme. Each cell holds
            // its IconCache + svg; the icon is drawn (centred) once the cell
            // rect is known below.
            constexpr float kActionIconPx = 16.0f;
            const tk::Color action_tint = ctx.theme.palette.text_secondary;
            struct ActionCell
            {
                tk::IconCache* cache;
                std::span<const std::uint8_t> svg;
                tk::Rect* geom_out;
            };
            std::vector<ActionCell> cells;
            cells.reserve(6);
            // One list feeds the pill, the "⋯" overflow, the right-click
            // menu and the accessibility group (see MessageActions.h).
            bool has_overflow = false;
            for (const auto& act : owner_.actions_for_row_(m))
            {
                using Id = tesseract::views::MessageActionId;
                if (!act.in_pill)
                {
                    has_overflow = true;
                    continue;
                }
                switch (act.id)
                {
                case Id::React:
                    cells.push_back({&ic_react_, act.svg, &owner_.hovered_row_geom_.react_button});
                    break;
                case Id::Reply:
                    cells.push_back({&ic_reply_, act.svg, &owner_.hovered_row_geom_.reply_button});
                    break;
                case Id::ReplyInThread:
                    cells.push_back(
                        {&ic_thread_, act.svg, &owner_.hovered_row_geom_.thread_button});
                    break;
                case Id::Edit:
                    cells.push_back({&ic_edit_, act.svg, &owner_.hovered_row_geom_.edit_button});
                    break;
                default:
                    break;
                }
            }
            if (has_overflow)
            {
                cells.push_back({&ic_more_, kMoreSvg, &owner_.hovered_row_geom_.more_button});
            }

            if (!cells.empty())
            {
                const float cell_side = kActionToolbarCellSide;
                const float div_w = 1.0f;
                const float pill_w = cell_side * static_cast<float>(cells.size()) +
                                     div_w * static_cast<float>(cells.size() - 1);
                const float pill_h = cell_side;
                const float pill_r = kActionToolbarCellSide * 0.5f;

                // Flush above the row's own top edge, always — no more
                // per-layout/per-row-shape branching. The pill no longer
                // shares a vertical band with the read-receipt cluster or
                // pending indicator (both bottom-anchored), so it no longer
                // needs to dodge them horizontally either.
                const float pill_y = bounds.y - pill_h;
                float right_edge = right_edge_base - pill_r;
                // Floor: don't let the pill draw left of the row's own edge
                // inset when the row itself is narrower than the pill (e.g.
                // the thread side panel with several action buttons enabled).
                const float min_pill_x = bounds.x + kMsgListPadX + pill_r;
                tk::Rect pill{std::max(min_pill_x, right_edge - pill_w), pill_y, pill_w, pill_h};
                tk::Rect pill_visual{pill.x - pill_r, pill.y, pill.w + 2.0f * pill_r, pill.h};
                // Record the pill's full bounds so on_pointer_move can hold
                // the hover on this row while the pointer is over the pill,
                // which always sits above the row's own bounds.
                owner_.hovered_row_geom_.action_pill_bounds = pill_visual;

                // Opaque fill (chrome_bg, same solid floating-chrome surface
                // the scroll-to-bottom pill uses): the pill always overflows
                // above the hovered row into whatever is painted above it,
                // most commonly the row above's read-receipt cluster — a
                // translucent fill would let those receipts show straight
                // through, which is exactly what must never happen.
                ctx.canvas.fill_rounded_rect(pill_visual, pill_r, ctx.theme.palette.chrome_bg);

                // Pointer in world-coords for per-cell hover detection.
                // The reply/edit/delete/pin/thread cells use press_*_btn_
                // rather than HoverTarget, so the hover indicator can't be
                // derived from hover_target_ — read the latest pointer
                // position directly.
                const tk::Point world_ptr{owner_.last_pointer_local_.x + owner_.bounds().x,
                                          owner_.last_pointer_local_.y + owner_.bounds().y};

                for (std::size_t i = 0; i < cells.size(); ++i)
                {
                    tk::Rect cell_rect{pill.x + static_cast<float>(i) * (cell_side + div_w), pill.y,
                                       cell_side, pill.h};

                    if (rect_contains(cell_rect, world_ptr))
                    {
                        ctx.canvas.fill_rect(cell_rect, ctx.theme.palette.subtle_pressed);
                    }

                    if (cells[i].cache)
                    {
                        cells[i].cache->draw(ctx.canvas, ctx.factory, cells[i].svg, cell_rect,
                                             kActionIconPx, action_tint);
                    }
                    *cells[i].geom_out = cell_rect;
                }

                // 1px dividers between cells. Use border colour at reduced
                // alpha so they read as subtle separators rather than the
                // pill's own outline.
                const tk::Color div_col = ctx.theme.palette.border.with_alpha(
                    static_cast<std::uint8_t>(ctx.theme.palette.border.a * 0.6f));
                for (std::size_t i = 1; i < cells.size(); ++i)
                {
                    float x = pill.x + static_cast<float>(i) * cell_side +
                              static_cast<float>(i - 1) * div_w;
                    ctx.canvas.fill_rect({x, pill.y + 2.0f, div_w, pill.h - 4.0f}, div_col);
                }

                ctx.canvas.stroke_rounded_rect(pill_visual, pill_r, ctx.theme.palette.border, 1.0f);
            }
        }
    }

    // Reaction chip strip + trailing "+" chip. Returns the read-receipt
    // disc centre Y (chip-strip centre when chips exist, else just above
    // `cursor`). `chip_x` is the strip's left edge.
    float paint_reaction_strip_(const RowPaintCtx& rp, float col_x, float cursor)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const std::size_t index = rp.index;
        const bool hovered = rp.hovered;
        float eff_chip_h = chip_h();
        float eff_chip_r = kReactionChipRadius;

        // Disc centre Y for receipts. Receipts always overlay the row — they
        // never expand it. Default: centre in the bottom kMsgListPadY strip (cursor
        // is its top edge). When reactions are present the block below
        // overrides this to align with the chip strip centre.
        float receipt_disc_cy = cursor - kReceiptSize * 0.5f;

        // ── Bottom chip strip (reactions) ────────────────────────────────────
        // Only created when there are persistent reaction chips to show.
        if (!m.reactions.empty())
        {
            float chip_y = cursor;
            float chip_x = col_x;
            receipt_disc_cy = chip_y + eff_chip_h * 0.5f;
            for (std::size_t ri = 0; ri < m.reactions.size(); ++ri)
            {
                const auto& r = m.reactions[ri];
                constexpr float kChipInnerGap = 4.0f;
                constexpr float kImgPad = 4.0f;
                const bool is_img = r.source != nullptr;

                auto& rc = cache_for(index);
                if (rc.reactions.size() <= ri)
                {
                    rc.reactions.resize(ri + 1);
                }
                auto& rxc = rc.reactions[ri];
                if (rxc.key != r.key || std::cmp_not_equal(rxc.count, r.count))
                {
                    rxc.key = r.key;
                    rxc.count = static_cast<int>(r.count);
                    tk::TextStyle cst{};
                    cst.role = tk::FontRole::UiSemibold;
                    rxc.count_layout = ctx.factory.build_text(std::to_string(r.count), cst);
                    rxc.glyph_runs.clear();
                    if (r.source == nullptr)
                    {
                        // Reaction keys aren't always emoji — MSC4027/plain
                        // Matrix reactions can carry arbitrary text. Split
                        // into emoji vs. text runs (same idiom as message
                        // bodies) so emoji stay the reference size and any
                        // text renders proportionally smaller.
                        tk::TextSpan whole;
                        whole.text = r.key;
                        for (auto& seg : segment_emoji_runs(whole))
                        {
                            tk::TextStyle est{};
                            est.role = seg.is_emoji_run ? tk::FontRole::ReactionEmoji
                                                        : tk::FontRole::ReactionText;
                            if (auto lo = ctx.factory.build_text(seg.text, est))
                            {
                                rxc.glyph_runs.push_back({std::move(lo), seg.is_emoji_run});
                            }
                        }
                    }
                }
                const auto& count_layout = rxc.count_layout;
                if (!count_layout)
                {
                    if (hovered)
                    {
                        owner_.hovered_row_geom_.chips.push_back({});
                    }
                    continue;
                }
                const bool show_count = (r.count > 1);
                tk::Size csz = show_count ? count_layout->measure() : tk::Size{};

                float glyph_total_w = 0.0f;
                float content_w;
                if (is_img)
                {
                    float img_side = eff_chip_h - kImgPad * 2;
                    content_w = img_side + (show_count ? kChipInnerGap + csz.w : 0.0f);
                }
                else
                {
                    if (rxc.glyph_runs.empty())
                    {
                        if (hovered)
                        {
                            owner_.hovered_row_geom_.chips.push_back({});
                        }
                        continue;
                    }
                    for (const auto& run : rxc.glyph_runs)
                    {
                        glyph_total_w += run.layout->measure().w;
                    }
                    content_w = glyph_total_w + (show_count ? kChipInnerGap + csz.w : 0.0f);
                }
                float w = std::max(content_w + reaction_chip_pad_x() * 2, eff_chip_h + 8.0f);
                tk::Rect pill{chip_x, chip_y, w, eff_chip_h};

                // Click "pop" — brief scale-up eased back to normal. Looked
                // up (not inserted) so chips that were never clicked don't
                // grow the map.
                {
                    auto pop_it = owner_.chip_press_scale_.find(m.event_id + "|" + r.key);
                    if (pop_it != owner_.chip_press_scale_.end())
                    {
                        const float scale = pop_it->second.step(kChipPopMs);
                        if (pop_it->second.still_animating() && owner_.request_repaint_)
                        {
                            owner_.request_repaint_();
                        }
                        if (scale != 1.0f)
                        {
                            const float ccx = pill.x + pill.w * 0.5f;
                            const float ccy = pill.y + pill.h * 0.5f;
                            const float sw = pill.w * scale;
                            const float sh = pill.h * scale;
                            pill = {ccx - sw * 0.5f, ccy - sh * 0.5f, sw, sh};
                        }
                    }
                }

                bool chip_hovered = hovered && owner_.hover_target_ == HoverTarget::Chip &&
                                    std::cmp_equal(owner_.hover_chip_idx_, ri);
                tk::Color bg =
                    r.reacted_by_me ? ctx.theme.palette.chip_bg_me : ctx.theme.palette.chip_bg;
                tk::Color border = r.reacted_by_me ? ctx.theme.palette.chip_border_me
                                                   : ctx.theme.palette.chip_border;
                tk::Color text =
                    r.reacted_by_me ? ctx.theme.palette.chip_text_me : ctx.theme.palette.chip_text;
                if (chip_hovered)
                {
                    border = ctx.theme.palette.accent;
                }
                ctx.canvas.fill_rounded_rect(pill, eff_chip_r, bg);
                ctx.canvas.stroke_rounded_rect(pill, eff_chip_r, border,
                                               chip_hovered ? 1.5f : 1.0f);

                // Centre the content block within the pill rather than
                // anchoring it at the left padding: when a single narrow
                // glyph (e.g. one emoji) is smaller than the pill's own
                // eff_chip_h+8 minimum-width floor, left-anchoring would
                // leave the padding on the right side lopsided.
                float left_x = pill.x + (pill.w - content_w) * 0.5f;
                float count_y = pill.y + (pill.h - csz.h) * 0.5f;
                if (is_img)
                {
                    float img_side = eff_chip_h - kImgPad * 2;
                    tk::Rect img_dst{left_x, pill.y + kImgPad, img_side, img_side};
                    const tk::Image* img = (owner_.image_provider_ && r.source)
                                               // Reaction-pill custom emoji have no hover
                                               // surface of their own; always play (out of
                                               // scope for low-power-mode animation gating).
                                               ? owner_.image_provider_(r.source->fetch_token(),
                                                                        /*hovered=*/true)
                                               : nullptr;
                    if (img)
                    {
                        ctx.canvas.draw_image(*img, img_dst);
                    }
                    else
                    {
                        ctx.canvas.fill_rect(img_dst, ctx.theme.high_contrast
                                                          ? ctx.theme.palette.text_disabled
                                                          : tk::Color{0xCC, 0xCC, 0xCC});
                    }
                    if (show_count)
                    {
                        ctx.canvas.draw_text(*count_layout,
                                             {left_x + img_side + kChipInnerGap, count_y}, text);
                    }
                }
                else
                {
                    // Reference run: the first emoji run if any, else the
                    // sole (pure-text) run. Its ascent anchors vertical
                    // centering for the whole glyph cluster — centre by
                    // ascent() rather than full line-height because the
                    // colour-emoji font's descent region is empty.
                    const RowLayoutCache::GlyphRun* reference = rxc.glyph_runs.data();
                    for (const auto& run : rxc.glyph_runs)
                    {
                        if (run.is_emoji)
                        {
                            reference = &run;
                            break;
                        }
                    }
                    float ref_h = reference->layout->measure().h;
                    float emoji_y = pill.y + (pill.h - reference->layout->ascent()) * 0.5f;
                    float run_x = left_x;
                    for (const auto& run : rxc.glyph_runs)
                    {
                        // A smaller text run beside emoji is centred against
                        // the reference (emoji) run's own box rather than
                        // sharing its ascent-based baseline.
                        float run_y = (&run == reference)
                                          ? emoji_y
                                          : emoji_y + (ref_h - run.layout->measure().h) * 0.5f;
                        ctx.canvas.draw_text(*run.layout, {run_x, run_y}, text);
                        run_x += run.layout->measure().w;
                    }
                    if (show_count)
                    {
                        ctx.canvas.draw_text(
                            *count_layout, {left_x + glyph_total_w + kChipInnerGap, count_y}, text);
                    }
                }
                if (hovered)
                {
                    owner_.hovered_row_geom_.chips.push_back(pill);
                }
                chip_x += w + chip_gap();
            }

            // Trailing "+" pseudo-chip: only painted while the row is
            // hovered. Reads as a discoverable affordance, not a real
            // reaction — muted background, subtle border. The other action
            // buttons live in the top-right action pill (painted above);
            // only the +react chip belongs at the end of the reactions row.
            // Redacted and UTD rows can't accept reactions, so the affordance
            // would be misleading on those.
            if (hovered && m.kind != MessageRowData::Kind::Utd &&
                m.kind != MessageRowData::Kind::Redacted)
            {
                static_cache_.ensure(ctx.factory);
                constexpr float kAddIconPx = 16.0f;
                float w = eff_chip_h + 8.0f;
                tk::Rect pill{chip_x, chip_y, w, eff_chip_h};
                bool add_hovered = owner_.hover_target_ == HoverTarget::AddButton;
                tk::Color bg =
                    add_hovered ? ctx.theme.palette.subtle_pressed : ctx.theme.palette.subtle_hover;
                tk::Color border =
                    add_hovered ? ctx.theme.palette.accent : ctx.theme.palette.border;
                ctx.canvas.fill_rounded_rect(pill, eff_chip_r, bg);
                ctx.canvas.stroke_rounded_rect(pill, eff_chip_r, border, add_hovered ? 1.5f : 1.0f);
                ic_add_reaction_.draw(ctx.canvas, ctx.factory, kPlusSvg, pill, kAddIconPx,
                                      ctx.theme.palette.text_secondary);
                owner_.hovered_row_geom_.add_button = pill;
                owner_.hovered_row_geom_.add_visible = true;
            }
        }
        return receipt_disc_cy;
    }

    // Read-receipt avatar cluster + "+N" overflow pill.
    void paint_read_receipts_(const RowPaintCtx& rp, float right_edge_base, float receipt_disc_cy)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool hovered = rp.hovered;

        // ── Read-receipt cluster ──────────────────────────────────────────────
        // Painted at the bottom-right of the body block — no extra row height.
        // Discs are centred at the bottom edge of the body so they sit at the
        // same vertical level as the last line of text.
        if (!m.read_receipts.empty())
        {
            const std::size_t total = m.read_receipts.size();
            const std::size_t visible = std::min(total, kReceiptCap);
            const std::size_t overflow = total - visible;
            const float disc_cy = receipt_disc_cy;

            // Measure the "+N" overflow badge (if any) up front so the
            // cluster's full on-screen span is known before it is placed.
            const tk::TextLayout* overflow_layout = nullptr;
            float overflow_pill_w = 0.0f;
            if (overflow > 0)
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::UiSemibold;
                char label[24];
                std::snprintf(label, sizeof(label), "+%zu", overflow);
                overflow_layout = cache_for(rp.index).overflow.get(ctx.factory, label, st);
                if (overflow_layout)
                {
                    overflow_pill_w = overflow_layout->measure().w + kMsgListChipPadX;
                }
            }
            const float disc_span = kReceiptSize + static_cast<float>(visible - 1) * kReceiptStride;
            const float cluster_span =
                disc_span + (overflow_layout ? kReceiptOverflowGap + overflow_pill_w : 0.0f);

            // Never let the cluster draw left of the row's own edge inset —
            // own-message bubbles anchor furniture to their dynamic left
            // edge, which collapses to ~0 when a long message hugs the full
            // row width in a narrow panel (e.g. the thread side panel).
            const float right_edge =
                std::max(right_edge_base, bounds.x + kMsgListPadX + cluster_span);

            for (std::size_t i = 0; i < visible; ++i)
            {
                // m.read_receipts is newest-first; paint them in that
                // order so the most-recent receipt sits on top of the stack.
                const auto& rr = m.read_receipts[i];
                float cx =
                    right_edge - kReceiptSize * 0.5f - static_cast<float>(i) * kReceiptStride;
                tk::Point centre{cx, disc_cy};
                if (hovered)
                {
                    owner_.hovered_row_geom_.receipt_discs.push_back(
                        {centre.x - kReceiptSize * 0.5f, centre.y - kReceiptSize * 0.5f,
                         kReceiptSize, kReceiptSize});
                }
                const tk::Image* img = nullptr;
                if (owner_.avatar_provider_ && !rr.avatar_url.empty())
                {
                    img = owner_.avatar_provider_(rr.avatar_url);
                }
                draw_avatar(ctx.canvas, img, centre, kReceiptSize,
                            rr.display_name.empty() ? rr.user_id : rr.display_name,
                            ctx.theme.palette.avatar_initials_bg,
                            ctx.theme.palette.avatar_initials_text);
            }

            // "+N" overflow pill — anchored just to the left of the
            // leftmost disc in the cluster.
            if (overflow_layout)
            {
                const auto& layout = overflow_layout;
                tk::Size sz = layout->measure();
                float pill_w = overflow_pill_w;
                float pill_h = kReceiptSize;
                float cluster_left = right_edge - disc_span;
                tk::Rect pill{
                    cluster_left - kReceiptOverflowGap - pill_w,
                    disc_cy - pill_h * 0.5f,
                    pill_w,
                    pill_h,
                };
                if (hovered)
                {
                    owner_.hovered_row_geom_.receipt_overflow = pill;
                }
                ctx.canvas.fill_rounded_rect(pill, pill_h * 0.5f, ctx.theme.palette.chip_bg);
                ctx.canvas.draw_text(
                    *layout, {pill.x + (pill_w - sz.w) * 0.5f, pill.y + (pill_h - sz.h) * 0.5f},
                    ctx.theme.palette.text_secondary);
            }
        }
    }

    // Pending-send indicator (own messages). `cursor` is the baseline the
    // glyphs sit above.
    void paint_pending_indicator_(const RowPaintCtx& rp, float right_edge_base, float cursor)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool hovered = rp.hovered;

        // ── Pending send indicator (own messages only) ──────────────────────
        // Painted at the bottom-right of the message body, below it, in the
        // same zone as read receipts. Never expands the row — stays inside
        // the existing bounds. Text uses FontRole::Small.
        //   None / just_sent  → "✓"  (accent colour)
        //   Sending           → "◷"  (text_muted)
        //   Failed recoverable → "⚠" + "Retry" (red + accent, Retry rect stored)
        //   Failed unrecoverable → "⚠" + "✕"   (red + red, abort rect stored)
        if (m.is_own)
        {
            using PS = MessageRowData::PendingState;
            const bool show_check = m.just_sent;
            const bool show_clock = (m.pending_state == PS::Sending && !m.just_sent);
            const bool show_failed = (m.pending_state == PS::Failed);
            if (show_check || show_clock || show_failed)
            {
                constexpr float kPendingInsetX = 4.0f;
                constexpr float kPendingGap = 4.0f; // gap between ⚠ and button

                float right_edge = right_edge_base;
                // Reserve space for receipts if they are present (same
                // logic as the hover-button path above), including the
                // "+N" overflow pill's own width so this indicator doesn't
                // overlap it.
                if (!m.read_receipts.empty())
                {
                    const std::size_t total = m.read_receipts.size();
                    const std::size_t n = std::min(total, kReceiptCap);
                    float cluster_w = kReceiptSize + static_cast<float>(n - 1) * kReceiptStride;
                    right_edge -= cluster_w + chip_gap();

                    const std::size_t overflow = total - n;
                    if (overflow > 0)
                    {
                        tk::TextStyle ov_st{};
                        ov_st.role = tk::FontRole::UiSemibold;
                        char ov_label[24];
                        std::snprintf(ov_label, sizeof(ov_label), "+%zu", overflow);
                        const tk::TextLayout* ov_layout =
                            cache_for(rp.index).overflow.get(ctx.factory, ov_label, ov_st);
                        if (ov_layout)
                        {
                            const float overflow_pill_w = ov_layout->measure().w + kMsgListChipPadX;
                            right_edge -= overflow_pill_w + kReceiptOverflowGap;
                        }
                    }
                }
                right_edge -= kPendingInsetX;

                tk::TextStyle small_st{};
                small_st.role = tk::FontRole::Small;
                small_st.wrap = false;

                // Never let a glyph draw left of the row's own edge inset —
                // own-message bubbles anchor furniture to their dynamic left
                // edge, which collapses to ~0 when a long message hugs the
                // full row width in a narrow panel (e.g. the thread panel).
                const float min_edge_x = bounds.x + kMsgListPadX;

                if (show_check)
                {
                    // ✓
                    auto lo = ctx.factory.build_text("\xE2\x9C\x93", small_st);
                    if (lo)
                    {
                        tk::Size sz = lo->measure();
                        float tx = std::max(min_edge_x, right_edge - sz.w);
                        float ty = cursor - sz.h;
                        ctx.canvas.draw_text(*lo, {tx, ty}, ctx.theme.palette.accent);
                    }
                }
                else if (show_clock)
                {
                    // ◷
                    auto lo = ctx.factory.build_text("\xE2\x97\xB7", small_st);
                    if (lo)
                    {
                        tk::Size sz = lo->measure();
                        float tx = std::max(min_edge_x, right_edge - sz.w);
                        float ty = cursor - sz.h;
                        ctx.canvas.draw_text(*lo, {tx, ty}, ctx.theme.palette.text_muted);
                    }
                }
                else if (show_failed)
                {
                    // ⚠
                    auto warn_lo = ctx.factory.build_text("\xE2\x9A\xA0", small_st);
                    const tk::Color kRed = ctx.theme.high_contrast ? ctx.theme.palette.text_error
                                                                   : tk::Color::rgb(0xE53935);
                    float cur_right = right_edge;

                    if (m.pending_recoverable)
                    {
                        // "Retry" button
                        auto btn_lo = ctx.factory.build_text(tk::tr("Retry"), small_st);
                        if (btn_lo)
                        {
                            tk::Size bsz = btn_lo->measure();
                            float bx = std::max(min_edge_x, cur_right - bsz.w);
                            float by = cursor - bsz.h;
                            tk::Rect btn_rect{bx, by, bsz.w, bsz.h};
                            ctx.canvas.draw_text(*btn_lo, {bx, by}, ctx.theme.palette.accent);
                            if (hovered)
                            {
                                owner_.hovered_row_geom_.retry_button = btn_rect;
                            }
                            cur_right = bx;
                        }
                    }
                    else
                    {
                        // ✕ abort button
                        auto btn_lo = ctx.factory.build_text("\xE2\x9C\x95", small_st);
                        if (btn_lo)
                        {
                            tk::Size bsz = btn_lo->measure();
                            float bx = std::max(min_edge_x, cur_right - bsz.w);
                            float by = cursor - bsz.h;
                            tk::Rect btn_rect{bx, by, bsz.w, bsz.h};
                            ctx.canvas.draw_text(*btn_lo, {bx, by}, kRed);
                            if (hovered)
                            {
                                owner_.hovered_row_geom_.abort_button = btn_rect;
                            }
                            cur_right = bx;
                        }
                    }

                    if (warn_lo)
                    {
                        tk::Size wsz = warn_lo->measure();
                        float wx = std::max(min_edge_x, cur_right - kPendingGap - wsz.w);
                        float wy = cursor - wsz.h;
                        ctx.canvas.draw_text(*warn_lo, {wx, wy}, kRed);
                        if (hovered)
                        {
                            owner_.hovered_row_geom_.failed_marker = tk::Rect{wx, wy, wsz.w, wsz.h};
                        }
                    }
                }
            }
        }
    }

    // Left-gutter event timestamp (always on the group's first row, on
    // hover for continuations). `avatar_cx` is the horizontal centre.
    void paint_hover_timestamp_(const RowPaintCtx& rp, float avatar_cx)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool hovered = rp.hovered;
        const bool cont = rp.cont;

        // Event timestamp, painted in the left column centred on the avatar
        // column. The first message of a group (the full row, which draws the
        // avatar) always shows it tucked beneath the disc; continuation rows
        // show it only on hover, centred against the message body line.
        if (!cont || hovered)
        {
            std::string ts = format_hhmm(m.timestamp_ms);
            if (!ts.empty())
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Timestamp;
                const tk::TextLayout* layout =
                    cache_for(rp.index).timestamp.get(ctx.factory, ts, st);
                if (layout)
                {
                    tk::Size sz = layout->measure();
                    float tx = avatar_cx - sz.w * 0.5f;
                    float ty;
                    if (cont)
                    {
                        // Centre against the first line of the message body
                        // (the only thing in a continuation row).
                        static_cache_.ensure(ctx.factory);
                        float line_h =
                            static_cache_.body_line_h > 0.0f ? static_cache_.body_line_h : sz.h;
                        ty = bounds.y + kContPadY + (line_h - sz.h) * 0.5f;
                    }
                    else
                    {
                        ty = bounds.y + kMsgListPadY + kMsgListAvatarSize + 2.0f;
                    }
                    ctx.canvas.draw_text(*layout, {tx, ty}, ctx.theme.palette.text_muted);
                }
            }
        }
    }

    // ── Bubble layout (Settings::message_layout == Bubbles) ──────────────

    // Intrinsic body width used to "hug" the bubble to its content. Flat
    // single-layout bodies report their longest wrapped line; multi-section
    // bodies (tables/lists/quotes) fill the bubble; URL preview cards and
    // media widen it to their own width (body_block_natural_width_).
    float body_text_natural_width_(const MessageRowData& m, tk::LayoutCtx& ctx, float w) const
    {
        const bool dark = ctx.theme.mode == tk::ThemeMode::Dark;
        const bool revealed = owner_.spoilers_.is_revealed(m.event_id);
        LinkLayout& e = body_layout_for(m, ctx.factory, w, dark, revealed);
        if (!e.sections.empty())
        {
            return w; // multi-section bodies (tables/lists/quotes) fill the bubble
        }
        if (!e.spans.empty())
        {
            // Rich body (mentions, bold, links, inline emoji, …). A
            // constrained rich layout's measure().w is the widest *wrapped*
            // line — and on Qt it is max_width outright. Re-shape the prepared
            // spans unconstrained once to get the true single-line width, so
            // the bubble hugs its content and the measure/paint heights still
            // agree (col_w only ever >= every wrapped line). Cached per
            // (content, theme) on the cache entry.
            if (e.natural_w < 0.0f)
            {
                tk::TextStyle st = body_style(-1.0f, e.emoji_only);
                auto nat = ctx.factory.build_rich_text(e.spans, st);
                e.natural_w = nat ? nat->measure().w : (e.layout ? e.layout->measure().w : 0.0f);
            }
            return std::min(e.natural_w, w);
        }
        return e.layout ? e.layout->measure().w : 0.0f; // plain: already tight
    }

    float body_block_natural_width_(const MessageRowData& m, tk::LayoutCtx& ctx, float w) const
    {
        using Kind = MessageRowData::Kind;
        float nat = w;
        switch (m.kind)
        {
        case Kind::Text:
        case Kind::Notice:
        case Kind::Unhandled:
            nat = body_text_natural_width_(m, ctx, w);
            if (m.is_edited)
            {
                if (auto lo = ctx.factory.build_text(tk::tr("(edited)"), body_style(w, false)))
                {
                    nat = std::max(nat, lo->measure().w);
                }
            }
            break;
        case Kind::Emote:
        {
            // Emote rows aren't shaped through body_layout_for, so the generic
            // text path would hug the bubble to m.body's width without the
            // "* SenderName " prefix (and without the forced italic) — leaving
            // the bubble too narrow, so the painted line wraps below a
            // one-line-tall bubble. Measure the real emote spans unconstrained
            // instead (mirrors the reshape trick in body_text_natural_width_).
            const bool dark = ctx.theme.mode == tk::ThemeMode::Dark;
            const bool revealed = owner_.spoilers_.is_revealed(m.event_id);
            auto spans = row_renderer_->emote_spans(m, revealed, dark, *this);
            nat = 0.0f;
            if (!spans.empty())
            {
                if (auto lo = ctx.factory.build_rich_text(spans, body_style(-1.0f)))
                {
                    nat = std::min(lo->measure().w, w);
                }
            }
            if (m.is_edited)
            {
                if (auto lo = ctx.factory.build_text(tk::tr("(edited)"), body_style(w, false)))
                {
                    nat = std::max(nat, lo->measure().w);
                }
            }
            break;
        }
        case Kind::Image:
        {
            float max_w = std::min(w, kImageMaxW);
            tk::Size sz = fit_media(m.media_w, m.media_h, max_w, kImageMaxH);
            nat = sz.w > 0.0f ? sz.w : max_w;
            if (m.has_filename_caption && !m.body.empty())
            {
                nat = std::max(nat, body_text_natural_width_(m, ctx, w));
            }
            break;
        }
        case Kind::Sticker:
        {
            // Hug the bubble to the sticker's real aspect-fitted width, from
            // the same source (and with the same constant kStickerSize height
            // cap) the measure/paint passes use — see sticker_fit_box_.
            nat = sticker_fit_box_(m, std::min(w, kStickerSize)).w;
            break;
        }
        case Kind::Video:
        {
            float max_w = std::min(w, kImageMaxW);
            tk::Size sz = fit_media(m.media_w, m.media_h, max_w, kImageMaxH);
            nat = sz.w > 0.0f ? sz.w : max_w;
            if (m.has_filename_caption && !m.body.empty())
            {
                nat = std::max(nat, body_text_natural_width_(m, ctx, w));
            }
            break;
        }
        case Kind::File:
            nat = std::min(kFileCardW, w);
            if (m.has_filename_caption && !m.body.empty())
            {
                nat = std::max(nat, body_text_natural_width_(m, ctx, w));
            }
            break;
        case Kind::Audio:
            nat = std::min(kAudioCardW, w);
            if (m.has_filename_caption && !m.body.empty())
            {
                nat = std::max(nat, body_text_natural_width_(m, ctx, w));
            }
            break;
        case Kind::Voice:
            nat = std::min(kVoiceCardW, w);
            break;
        case Kind::Location:
            nat = std::min(w, 320.0f);
            break;
        case Kind::Poll:
            nat = owner_.polls_.width(w);
            break;
        default:
            nat = w;
            break;
        }
        nat = std::max(nat, owner_.previews_.stack_width(m, w));
        if (m.has_reply())
        {
            nat = std::max(nat, msgbubble::kQuoteMinW);
        }
        if (m.forwarded)
        {
            nat = std::max(nat, forward_natural_width_(m, ctx, w));
        }
        if (!m.bot_command_display.empty())
        {
            nat = std::max(nat, bot_command_natural_width_(m, ctx, w));
        }
        // No lower bound: the bubble hugs its content (see msgbubble::layout).
        return std::min(nat, w);
    }

    float measure_bubble_row_(const RowMeasureCtx& mc)
    {
        const MessageRowData& m = mc.m;
        tk::LayoutCtx& ctx = mc.ctx;
        const bool cont = mc.cont;
        const bool right = bubble_right_(m);
        const bool own_av = own_avatar_shown_(m);
        const float shp = msgbubble::shaping_width(mc.width, right,
                                                   receipt_reserve_width(m, ctx.factory), own_av);
        const float body_h = measure_body_block_height(m, ctx, shp);
        const float chips_h = m.reactions.empty() ? 0.0f : chip_h();
        const float top_pad = cont ? kContPadY : kMsgListPadY;
        const float header_h = (cont || (right && !own_av)) ? 0.0f : kMsgListAvatarSize;
        float raw_h =
            top_pad + header_h + 2.0f * msgbubble::kBubblePadY + body_h + chips_h + kMsgListPadY;
        // Not inflated to fit the hover action pill — see measure_classic_row_.
        if (m.is_thread_root && m.thread_reply_count > 0)
        {
            raw_h += kThreadChipH + kThreadChipGap;
        }
        return raw_h;
    }

    // Bubbles layout: draw the local user's avatar in the right gutter.
    bool own_avatar_shown_(const MessageRowData& m) const
    {
        return bubble_right_(m) && tesseract::Settings::instance().bubbles_show_own_avatar;
    }

    // Own rows are right-anchored, except while a side panel is open: the
    // timeline is then narrow and own rows lay out on the left like others'.
    bool bubble_right_(const MessageRowData& m) const
    {
        return m.is_own && !owner_.side_panel_open_;
    }

    void render_bubble_row_(const RowPaintCtx& rp)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool cont = rp.cont;

        paint_row_tints_(rp);
        begin_row_hover_capture_(rp);

        const bool right = bubble_right_(m);
        const bool own_av = own_avatar_shown_(m);
        const float shp = msgbubble::shaping_width(bounds.w, right,
                                                   receipt_reserve_width(m, ctx.factory), own_av);
        tk::LayoutCtx lc{ctx.factory, ctx.theme};
        const float natural_w = body_block_natural_width_(m, lc, shp);
        const msgbubble::Box box = msgbubble::layout(bounds.w, right, cont, natural_w, own_av);

        const float col_x = bounds.x + box.content_x;
        const float col_w = box.content_w;
        // Full available row width from the content column to the row's
        // right padding. Unlike col_w (hugged to the body's natural width),
        // furniture that should fill the row rather than the bubble — the
        // sender name, the thread-reply chip — sizes against this instead.
        const float row_max_w = std::max(0.0f, bounds.x + bounds.w - col_x - kMsgListPadX);
        const float right_edge_base = bounds.x + box.furniture_right_x;
        const float avatar_cx =
            right ? bounds.x + bounds.w - msgbubble::kEdgePadX - msgbubble::kAvatarSize * 0.5f
                  : bounds.x + msgbubble::kEdgePadX + msgbubble::kAvatarSize * 0.5f;
        const float avatar_cy = bounds.y + kMsgListPadY + msgbubble::kAvatarSize * 0.5f;

        const float top_pad = cont ? kContPadY : kMsgListPadY;
        const float body_top = bounds.y + top_pad + box.header_h + msgbubble::kBubblePadY;

        if (box.draw_avatar || box.draw_sender)
        {
            // The name is drawn at the bubble's content-left but may run the
            // full row width — it is not clipped to the (possibly narrow)
            // hugged bubble.
            if (right)
            {
                const float name_right =
                    bounds.x + box.bubble_x + box.bubble_w - msgbubble::kBubblePadX;
                paint_avatar_and_sender_(
                    rp, avatar_cx, avatar_cy, name_right,
                    std::max(0.0f, name_right - bounds.x - msgbubble::kEdgePadX),
                    /*draw_name=*/true, /*right_align=*/true);
            }
            else
            {
                paint_avatar_and_sender_(rp, avatar_cx, avatar_cy, col_x, row_max_w);
            }
        }

        // Subtle bubble fill behind the body block. Height is the body
        // measured at the shaping width (col_w only ever narrows it, and
        // every wrapped line already fits col_w, so the height is stable).
        {
            const float body_h = measure_body_block_height(m, lc, shp);
            const tk::Rect bubble{bounds.x + box.bubble_x, body_top - msgbubble::kBubblePadY,
                                  box.bubble_w, body_h + 2.0f * msgbubble::kBubblePadY};
            const tk::Color fill =
                m.is_own ? ctx.theme.palette.bubble_bg_me : ctx.theme.palette.bubble_bg;
            ctx.canvas.fill_rounded_rect(bubble, msgbubble::kBubbleRadius, fill);
        }

        const float cursor = paint_body_block(m, ctx, col_x, body_top, col_w);

        // Unlike right_edge_base (which tracks the bubble's own dynamic edge
        // for receipts/pending, deliberately — see furniture_right_x), the
        // action pill anchors to the row's fixed right inset regardless of
        // own/other or bubble width, same as Classic/IRC.
        const float pill_right_edge = bounds.x + bounds.w - msgbubble::kEdgePadX;
        paint_hover_action_pill_(rp, pill_right_edge);
        const float disc_cy = paint_reaction_strip_(rp, bounds.x + box.chip_x, cursor);
        paint_read_receipts_(rp, right_edge_base, disc_cy);
        paint_pending_indicator_(rp, right_edge_base, cursor);
        if (!right)
        {
            paint_hover_timestamp_(rp, avatar_cx);
        }

        if (m.is_thread_root && m.thread_reply_count > 0)
        {
            // Own bubbles hug their content and are right-anchored, so
            // box.chip_x (== content_x) sits close to the row's right edge
            // and leaves almost no room to its right. The bubble's *right*
            // edge, unlike its left, is always pinned to the row's padding
            // regardless of hugging — anchor the chip there and hug it
            // leftward instead.
            if (right)
            {
                const float gutter = own_av ? msgbubble::kAvatarSize + msgbubble::kAvatarGap : 0.0f;
                const float avail = std::max(0.0f, bounds.w - 2.0f * msgbubble::kEdgePadX - gutter);
                const float right_edge = bounds.x + bounds.w - msgbubble::kEdgePadX - gutter;
                paint_thread_chip(m, ctx, bounds, right_edge, avail,
                                  /*right_align=*/true);
            }
            else
            {
                paint_thread_chip(m, ctx, bounds, bounds.x + box.chip_x, row_max_w);
            }
        }
    }

    // ── IRC layout (Settings::message_layout == Irc) ─────────────────────
    // One flat monospaced left-aligned column. Text rows carry the
    // "[HH:MM] <nick> " prefix baked into their wrapped body layout so
    // continuation lines fall flush to the left edge (mIRC style, see
    // body_layout_for + IrcFormat.h). Media / multi-section rows get a
    // standalone prefix line drawn above the body instead.

    // Leading "[HH:MM] <nick> " spans: a muted timestamp run then the nick
    // in its per-person colour. `kind` picks the delimiter (<nick> / -nick-).
    static std::vector<tk::TextSpan>
    irc_prefix_spans_(const MessageRowData& m, tk::ThemeMode mode,
                      msgirc::PrefixKind kind = msgirc::PrefixKind::Message)
    {
        std::vector<tk::TextSpan> out;
        const std::string ts = msgirc::timestamp_part(format_hhmm(m.timestamp_ms));
        if (!ts.empty())
        {
            tk::TextSpan t;
            t.text = ts;
            t.has_color = true;
            t.color = tk::Color::rgb(0x8A8F98); // legible on light + dark
            out.push_back(std::move(t));
        }
        tk::TextSpan n;
        n.text = msgirc::nick_part(speaker_name(m), kind);
        n.has_color = true;
        n.color = msgirc::nick_color(sender_color_key(m), mode);
        out.push_back(std::move(n));
        return out;
    }

    // Plain "[HH:MM] <nick> " string (the concatenation of the spans above).
    static std::string irc_prefix_plain_(const MessageRowData& m, msgirc::PrefixKind kind)
    {
        return msgirc::line_prefix(format_hhmm(m.timestamp_ms), speaker_name(m), kind);
    }

    // Which nick delimiter this row uses.
    static msgirc::PrefixKind irc_prefix_kind_(const MessageRowData& m)
    {
        using K = MessageRowData::Kind;
        if (m.kind == K::Emote)
        {
            return msgirc::PrefixKind::Action;
        }
        if (m.kind == K::Notice)
        {
            return msgirc::PrefixKind::Notice;
        }
        return msgirc::PrefixKind::Message;
    }

    // True when the prefix is baked into the body's own wrapped layout
    // (flush-wrap). Text-ish flat bodies only; media / tables / lists fall
    // back to a standalone prefix line.
    bool irc_prefix_is_inline_(const MessageRowData& m, tk::CanvasFactory& f, float col_w,
                               bool dark, bool revealed) const
    {
        using K = MessageRowData::Kind;
        if (m.kind != K::Text && m.kind != K::Notice && m.kind != K::Unhandled)
        {
            return false;
        }
        return body_layout_for(m, f, col_w, dark, revealed).sections.empty();
    }

    float measure_irc_row_(const RowMeasureCtx& mc)
    {
        const MessageRowData& m = mc.m;
        tk::LayoutCtx& ctx = mc.ctx;
        const bool dark = ctx.theme.mode == tk::ThemeMode::Dark;
        const bool revealed = owner_.spoilers_.is_revealed(m.event_id);
        const float col_w = std::max(0.0f, mc.width - 2.0f * msgirc::kIrcPadX -
                                               receipt_reserve_width(m, ctx.factory));

        float prefix_h = 0.0f;
        // Emote rows carry the prefix inside their own spans (build_emote_
        // spans); every other non-inline kind gets a standalone prefix line.
        if (m.kind != MessageRowData::Kind::Emote &&
            !irc_prefix_is_inline_(m, ctx.factory, col_w, dark, revealed))
        {
            static_cache_.ensure(ctx.factory);
            prefix_h = (static_cache_.mono_line_h > 0.0f ? static_cache_.mono_line_h : 16.0f) +
                       msgirc::kIrcPrefixGap;
        }

        // measure_body_block_height already includes the reply-context height
        // via the renderer's measure_reply_context hook (the mIRC scrollback
        // line for this layout).
        const float body_h = measure_body_block_height(m, ctx, col_w);
        const float chips_h = m.reactions.empty() ? 0.0f : chip_h();
        float raw_h = msgirc::kIrcRowGapY + prefix_h + body_h + chips_h + msgirc::kIrcRowGapY;
        // Not inflated to fit the hover action pill — see measure_classic_row_.
        if (m.is_thread_root && m.thread_reply_count > 0)
        {
            raw_h += kThreadChipH + kThreadChipGap;
        }
        return raw_h;
    }

    float mono_char_w_ = 0.0f;

    void render_irc_row_(const RowPaintCtx& rp)
    {
        const MessageRowData& m = rp.m;
        tk::PaintCtx& ctx = rp.ctx;
        const tk::Rect bounds = rp.bounds;
        const bool dark = ctx.theme.mode == tk::ThemeMode::Dark;
        const bool revealed = owner_.spoilers_.is_revealed(m.event_id);

        paint_row_tints_(rp);
        begin_row_hover_capture_(rp);

        const float col_x = bounds.x + msgirc::kIrcPadX;
        const float col_w = std::max(0.0f, bounds.w - 2.0f * msgirc::kIrcPadX -
                                               receipt_reserve_width(m, ctx.factory));
        const float right_edge_base = bounds.x + bounds.w - msgirc::kIrcPadX;

        float body_top = bounds.y + msgirc::kIrcRowGapY;

        // Standalone "[HH:MM] <nick>" line for rows whose body can't carry
        // an inlined prefix (media, tables, lists, redacted, …).
        if (!irc_prefix_is_inline_(m, ctx.factory, col_w, dark, revealed) &&
            m.kind != MessageRowData::Kind::Emote)
        {
            auto spans = irc_prefix_spans_(m, ctx.theme.mode, irc_prefix_kind_(m));
            if (ctx.theme.high_contrast)
            {
                flatten_span_colours(spans);
            }
            tk::TextStyle st{};
            st.role = tk::FontRole::Body;
            st.monospace = true;
            st.wrap = false;
            if (auto lo = ctx.factory.build_rich_text(spans, st))
            {
                ctx.canvas.draw_text(*lo, {col_x, body_top}, ctx.theme.palette.text_primary);
                static_cache_.ensure(ctx.factory);
                body_top += (static_cache_.mono_line_h > 0.0f ? static_cache_.mono_line_h
                                                              : lo->measure().h) +
                            msgirc::kIrcPrefixGap;
            }
        }

        // The "[HH:MM] <nick>" prefix, standalone or leading the body, opens
        // the sender's profile. It is monospace, so its width is a count.
        if (m.kind != MessageRowData::Kind::Emote)
        {
            if (mono_char_w_ <= 0.0f)
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Body;
                st.monospace = true;
                if (auto lo = ctx.factory.build_text("0000000000", st))
                {
                    mono_char_w_ = lo->measure().w / 10.0f;
                }
            }
            std::size_t chars = 0;
            for (const auto& sp : irc_prefix_spans_(m, ctx.theme.mode, irc_prefix_kind_(m)))
            {
                for (const char c : sp.text)
                {
                    chars += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
                }
            }
            static_cache_.ensure(ctx.factory);
            const float line_h =
                static_cache_.mono_line_h > 0.0f ? static_cache_.mono_line_h : 16.0f;
            owner_.sender_geom_[rp.index].name = {col_x, bounds.y + msgirc::kIrcRowGapY,
                                                  mono_char_w_ * static_cast<float>(chars), line_h};
        }

        const float cursor = paint_body_block(m, ctx, col_x, body_top, col_w);

        paint_hover_action_pill_(rp, right_edge_base);
        const float disc_cy = paint_reaction_strip_(rp, col_x, cursor);
        paint_read_receipts_(rp, right_edge_base, disc_cy);
        paint_pending_indicator_(rp, right_edge_base, cursor);

        if (m.is_thread_root && m.thread_reply_count > 0)
        {
            paint_thread_chip(m, ctx, bounds, col_x, col_w);
        }
    }

    // ── tk::ListAdapterAccessibility ─────────────────────────────────────
    // "Flattened bubble" mapping (see the accessibility plan doc): one
    // accessible name per message row combining sender + a description of
    // its content, rather than a subtree with individually-actionable
    // reactions/read-receipts — that richer structure is a deferred
    // follow-up needing per-row child nodes, a mechanism this doesn't have
    // yet. Mirrors paint_row's exact Kind dispatch and suppression
    // conditions (has_content_after, has_content_before_next_separator,
    // suppress_read_marker_, membership grouping) so the accessible tree
    // never announces a row that isn't actually painted.

    tk::Role access_role_for_row(std::size_t index) const override
    {
        if (access_name_for_row(index).empty())
        {
            return tk::Role::None;
        }
        // Typing row and out-of-range both read as static text / None —
        // row_role_ itself indexes owner_.messages_[index] unconditionally,
        // so it must never be called for either (the typing row's index
        // equals owner_.messages_.size(), one past the end).
        if (is_typing_index(index) || index >= owner_.messages_.size())
        {
            return tk::Role::StaticText;
        }
        return row_role_(index);
    }

    std::string access_name_for_row(std::size_t index) const override
    {
        if (is_typing_index(index))
        {
            return owner_.typing_text_;
        }
        if (index >= owner_.messages_.size())
        {
            return {};
        }

        using Kind = MessageRowData::Kind;
        const auto& m = owner_.messages_[index];

        switch (m.kind)
        {
        case Kind::DaySeparator:
            return day_separator_shown(index) ? format_day_label(m.timestamp_ms) : std::string{};
        case Kind::ReadMarker:
            return (!owner_.suppress_read_marker_ && has_content_after(index))
                       ? tk::tr("New messages")
                       : std::string{};
        case Kind::TimelineStart:
            return owner_.predecessor_available_
                       ? tk::tr("This room continues an older conversation.")
                       : tk::tr("Start of conversation");
        case Kind::PinnedEvent:
            return m.sender_name.empty() ? m.body
                                         : tk::trf(tk::tr("{0} {1}"), {m.member_label(), m.body});
        case Kind::CallNotification:
        {
            const bool is_video = (m.body == "video");
            const std::string intent = is_video
                                           ? tk::tr("started a video call")
                                           : (m.body == "audio" ? tk::tr("started a voice call")
                                                                : tk::tr("started a call"));
            return m.sender_name.empty() ? intent
                                         : tk::trf(tk::tr("{0} {1}"), {m.member_label(), intent});
        }
        case Kind::RoomTombstone:
            return room_tombstone_phrase(m);
        case Kind::DevUnhandled:
            return dev_unhandled_phrase(m);
        case Kind::RoomName:
        case Kind::RoomTopic:
        case Kind::StateEvent:
            if (!membership_row_grouped(index))
            {
                return m.kind == Kind::RoomName    ? room_name_change_phrase(m)
                       : m.kind == Kind::RoomTopic ? room_topic_change_phrase(m)
                                                   : state_event_phrase(m);
            }
            [[fallthrough]];
        case Kind::Membership:
        {
            if (is_membership_group_start(index))
            {
                if (membership_group_collapsed(index))
                {
                    // Every per-action summary line, read as one sentence
                    // list.
                    std::string text;
                    for (const auto& run :
                         membership_group_actions(index, membership_group_end(index)))
                    {
                        std::string phrase = membership_run_phrase(owner_.messages_, run);
                        text = text.empty() ? std::move(phrase)
                                            : tk::trf(tk::tr("{0}; {1}"), {text, phrase});
                    }
                    return text;
                }
                return membership_expanded_phrase(m);
            }
            std::size_t start = membership_group_start_of(index);
            if (owner_.membership_groups_.is_expanded(owner_.messages_[start].event_id))
            {
                return membership_expanded_phrase(m);
            }
            return {};
        }
        default:
            break;
        }

        // Real content rows: "{sender}: {body}", then the context extras —
        // reply target, edited, time, thread replies, reactions — so the
        // message itself is heard first when arrowing through (flattened-
        // bubble approach; interactive parts are the subtree below). Each
        // piece is its own translatable phrase, joined by a translatable
        // separator.
        const std::string body = message_row_access_body_(m);
        // "cat via Alice" for an MSC4144 profile row, else the member's name.
        const std::string speaker =
            m.shows_via() ? speaker_label(m)
                          : (m.sender_name.empty() ? std::string{} : m.member_label());
        std::string name = speaker.empty() ? body : tk::trf(tk::tr("{0}: {1}"), {speaker, body});
        // Opt-in sender status (emoji is only drawn, so announce it too; it is
        // not drawn on profile rows).
        if (!speaker.empty() && !m.has_profile() &&
            tesseract::Settings::instance().show_sender_status_in_timeline &&
            tesseract::Settings::instance().message_layout !=
                tesseract::Settings::MessageLayout::Irc && // IRC doesn't draw it
            (!m.sender_status_emoji.empty() || !m.sender_status_text.empty()))
        {
            const std::string status =
                m.sender_status_text.empty() ? m.sender_status_emoji
                : m.sender_status_emoji.empty()
                    ? m.sender_status_text
                    : tk::trf(tk::tr("{0} {1}"), {m.sender_status_emoji, m.sender_status_text});
            name = tk::trf(tk::tr("{0} ({1}): {2}"), {speaker, status, body});
        }
        if (!speaker.empty() && tesseract::Settings::instance().show_sender_timezone_in_timeline &&
            tesseract::Settings::instance().message_layout !=
                tesseract::Settings::MessageLayout::Irc)
        {
            if (const auto it = owner_.sender_tz_diffs_.find(m.sender);
                it != owner_.sender_tz_diffs_.end() && !it->second.empty())
            {
                name = tk::trf(tk::tr("{0} ({1} from you): {2}"), {speaker, it->second, body});
            }
        }
        std::vector<std::string> extras;
        if (m.pending_state == MessageRowData::PendingState::Failed)
        {
            extras.push_back(tk::tr("not sent"));
        }
        else if (m.pending_state == MessageRowData::PendingState::Sending)
        {
            extras.push_back(tk::tr("sending"));
        }
        if (m.has_reply())
        {
            extras.push_back(m.in_reply_to_sender_name.empty()
                                 ? tk::tr("in reply")
                                 : tk::trf(tk::tr("replying to {0}"), {m.in_reply_to_sender_name}));
        }
        if (m.forwarded)
        {
            extras.push_back(m.forwarded_author().empty()
                                 ? tk::tr("forwarded message")
                                 : tk::trf(tk::tr("forwarded from {0}"), {m.forwarded_author()}));
        }
        if (!m.bot_command_display.empty())
        {
            extras.push_back(tk::trf(tk::tr("bot command {0}"), {m.bot_command_display}));
        }
        if (m.is_edited)
        {
            extras.push_back(tk::tr("edited"));
        }
        if (m.timestamp_ms != 0)
        {
            extras.push_back(format_hhmm(m.timestamp_ms));
        }
        if (m.thread_reply_count > 0)
        {
            extras.push_back(tk::trf(tk::trn("{0} reply in thread", "{0} replies in thread",
                                             static_cast<long>(m.thread_reply_count)),
                                     {std::to_string(m.thread_reply_count)}));
        }
        if (!m.reactions.empty())
        {
            std::uint64_t total = 0;
            for (const auto& r : m.reactions)
            {
                total += r.count;
            }
            extras.push_back(
                tk::trf(tk::trn("{0} reaction", "{0} reactions", static_cast<long>(total)),
                        {std::to_string(total)}));
        }
        for (const auto& e : extras)
        {
            name = tk::trf(tk::tr("{0}, {1}"), {name, e});
        }
        return name;
    }

    tk::AccessState access_state_for_row(std::size_t) const override
    {
        return {}; // no expand/select/checked state applies to message rows
    }

    // Interactive per-message subtree: reactions (toggle group), the hover-
    // action pill (React / Reply / Reply in thread / Edit / More), and read
    // receipts. Built only for rows near the viewport so the tree stays
    // bounded on a long timeline; off-screen rows keep just their flattened
    // name node. Each child carries an `activate` closure routing through the
    // exact same callback the mouse path fires.
    static tk::AccessNode action_node_(std::string name, std::function<bool()> activate)
    {
        tk::AccessNode n;
        n.role = tk::Role::Button;
        n.name = std::move(name);
        n.activate = std::move(activate);
        return n;
    }

    std::vector<tk::AccessNode> access_subtree_for_row(std::size_t index) const override
    {
        std::vector<tk::AccessNode> out;
        if (index >= owner_.messages_.size())
        {
            return out;
        }
        auto [first, last] = owner_.visible_range();
        if (first < 0 || static_cast<int>(index) + 4 < first || static_cast<int>(index) > last + 4)
        {
            return out;
        }

        const MessageRowData& m = owner_.messages_[index];
        if (m.kind == MessageRowData::Kind::Membership || membership_row_grouped(index))
        {
            // Lines with a clickable target avatar; expandable summaries
            // expand instead.
            MessageListView* v = &owner_;
            for (std::size_t r : membership_avatar_rows(index))
            {
                const MessageRowData& t = owner_.messages_[r];
                if (t.membership_target_user_id.empty())
                {
                    continue;
                }
                out.push_back(action_node_(
                    tk::trf(tk::tr("View profile of {0}"), {membership_target_label(t)}),
                    [v, uid = t.membership_target_user_id, name = t.membership_target_name,
                     av = t.membership_target_avatar_url]
                    {
                        if (!v->on_sender_clicked)
                        {
                            return false;
                        }
                        v->on_sender_clicked(uid, name, av);
                        return true;
                    }));
            }
            return out;
        }
        if (is_virtual_event(m.kind))
        {
            return out;
        }
        using Kind = MessageRowData::Kind;
        MessageListView* v = &owner_;
        const std::string ev = m.event_id;

        // ── Sender ─────────────────────────────────────────────────────
        if (!m.sender.empty() && owner_.on_sender_clicked)
        {
            const std::string who = m.member_label();
            out.push_back(
                action_node_(tk::trf(tk::tr("View profile of {0}"), {who}),
                             [v, uid = m.sender, name = m.sender_name, av = m.sender_avatar_url]
                             {
                                 if (!v->on_sender_clicked)
                                 {
                                     return false;
                                 }
                                 v->on_sender_clicked(uid, name, av);
                                 return true;
                             }));
        }

        // ── Content: reply quote, links, preview cards, thread, media ──
        // Each opens exactly what the corresponding click does.
        if (m.formatted_body.find("data-mx-spoiler") != std::string::npos &&
            !owner_.spoilers_.is_revealed(ev))
        {
            out.push_back(action_node_(tk::tr("Reveal spoiler"),
                                       [v, ev]
                                       {
                                           v->spoilers_.reveal(ev);
                                           v->invalidate_data();
                                           return true;
                                       }));
        }
        if (const LinkLayout* cle = owner_.link_cache_.peek(ev))
        {
            for (const SectionLayout& sec : cle->sections)
            {
                if (sec.code_block >= 0)
                {
                    out.push_back(action_node_(sec.collapsed ? tk::tr("Expand code block")
                                                             : tk::tr("Collapse code block"),
                                               [v, ev, blk = sec.code_block]
                                               {
                                                   v->code_blocks_.toggle(ev, blk);
                                                   v->invalidate_data();
                                                   return true;
                                               }));
                }
            }
        }
        if (v->reply_jump_available_(m))
        {
            out.push_back(action_node_(tk::tr("Jump to replied message"),
                                       [v, ev]
                                       {
                                           return v->jump_to_reply_original_(ev);
                                       }));
        }
        if (m.has_forward_link() && owner_.on_forward_origin_clicked)
        {
            out.push_back(action_node_(tk::tr("View original message"),
                                       [v, rid = m.forwarded_room_id, eid = m.forwarded_event_id]
                                       {
                                           if (!v->on_forward_origin_clicked)
                                           {
                                               return false;
                                           }
                                           v->on_forward_origin_clicked(rid, eid);
                                           return true;
                                       }));
        }

        if (m.kind == Kind::Text || m.kind == Kind::Notice || m.kind == Kind::Emote)
        {
            const std::vector<tk::TextSpan> spans = m.formatted_body.empty()
                                                        ? autolink_plain_to_spans(m.body)
                                                        : html_to_spans(m.formatted_body);
            for (const auto& sp : spans)
            {
                if (sp.url.empty() || sp.spoiler) // a name would give it away
                {
                    continue;
                }
                tk::AccessNode link = action_node_(sp.text.empty() ? sp.url : sp.text,
                                                   [v, url = sp.url]
                                                   {
                                                       return v->open_link_(url);
                                                   });
                link.role = tk::Role::Link;
                out.push_back(std::move(link));
            }
        }

        for (const UrlPreviewData* card : owner_.previews_.cards_for(m))
        {
            if (!card)
            {
                continue;
            }
            const std::string url = !card->matched_url.empty() ? card->matched_url : m.first_url;
            if (url.empty())
            {
                continue;
            }
            tk::AccessNode node = action_node_(
                card->title.empty() ? tk::trf(tk::tr("Link preview: {0}"), {url})
                                    : tk::trf(tk::tr("Link preview: {0}"), {card->title}),
                [v, url]
                {
                    if (!v->on_link_clicked)
                    {
                        return false;
                    }
                    v->on_link_clicked(url);
                    return true;
                });
            node.role = tk::Role::Link;
            out.push_back(std::move(node));
        }

        if (m.is_thread_root && m.thread_reply_count > 0)
        {
            tk::AccessNode chip =
                action_node_(tk::trf(tk::trn("Open thread, {0} reply", "Open thread, {0} replies",
                                             static_cast<long>(m.thread_reply_count)),
                                     {std::to_string(m.thread_reply_count)}),
                             [v, ev]
                             {
                                 if (!v->on_thread_preview_clicked)
                                 {
                                     return false;
                                 }
                                 v->on_thread_preview_clicked(ev);
                                 return true;
                             });
            chip.subtree_id = "thread";
            out.push_back(std::move(chip));
        }

        const bool hidden_media = owner_.media_is_hidden_by_eid_(ev);
        if (hidden_media &&
            (m.kind == Kind::Image || m.kind == Kind::Video || m.kind == Kind::Gallery))
        {
            out.push_back(action_node_(tk::tr("Show hidden media"),
                                       [v, ev]
                                       {
                                           if (!v->on_reveal_media)
                                           {
                                               return false;
                                           }
                                           v->on_reveal_media(ev);
                                           return true;
                                       }));
        }
        else if (m.kind == Kind::Image)
        {
            out.push_back(action_node_(tk::tr("Open image"),
                                       [v, ev]
                                       {
                                           auto it = v->image_geom_.find(ev);
                                           if (it == v->image_geom_.end() || !v->on_image_clicked)
                                           {
                                               return false;
                                           }
                                           v->on_image_clicked(it->second);
                                           return true;
                                       }));
        }
        else if (m.kind == Kind::Gallery)
        {
            out.push_back(action_node_(tk::tr("Open gallery"),
                                       [v, ev]
                                       {
                                           return v->fire_gallery_clicked_(ev, 0);
                                       }));
        }
        else if (m.kind == Kind::Video)
        {
            out.push_back(action_node_(tk::tr("Play video"),
                                       [v, ev]
                                       {
                                           auto it = v->video_geom_.find(ev);
                                           if (it == v->video_geom_.end() || !v->on_video_clicked)
                                           {
                                               return false;
                                           }
                                           v->on_video_clicked(it->second);
                                           return true;
                                       }));
        }
        else if (m.kind == Kind::File)
        {
            out.push_back(action_node_(tk::tr("Open file"),
                                       [v, ev]
                                       {
                                           auto it = v->file_geom_.find(ev);
                                           if (it == v->file_geom_.end() || !v->on_file_clicked)
                                           {
                                               return false;
                                           }
                                           v->on_file_clicked(it->second);
                                           return true;
                                       }));
        }
        else if (m.kind == Kind::Audio || m.kind == Kind::Voice)
        {
            const bool playing = owner_.media_.playing_event_id() == ev;
            tk::AccessNode play = action_node_(playing ? tk::tr("Pause") : tk::tr("Play"),
                                               [v, ev, voice = m.kind == Kind::Voice]
                                               {
                                                   for (const auto& row : v->messages_)
                                                   {
                                                       if (row.event_id != ev)
                                                       {
                                                           continue;
                                                       }
                                                       if (voice)
                                                       {
                                                           v->media_.handle_voice_play_click(row);
                                                       }
                                                       else
                                                       {
                                                           v->media_.handle_audio_play_click(row);
                                                       }
                                                       return true;
                                                   }
                                                   return false;
                                               });
            play.subtree_id = "media:play";
            out.push_back(std::move(play));
        }

        // ── Reactions ──────────────────────────────────────────────────
        if (!m.reactions.empty())
        {
            tk::AccessNode group;
            group.role = tk::Role::Group;
            group.name = tk::tr("Reactions");
            group.subtree_id = "reactions";
            for (const auto& r : m.reactions)
            {
                tk::AccessNode chip;
                chip.role = tk::Role::Switch;
                chip.subtree_id = "reaction:" + r.key;
                chip.state.checked = r.reacted_by_me;
                chip.name = tk::trf(
                    tk::trn("{0}, {1} reaction", "{0}, {1} reactions", static_cast<int>(r.count)),
                    {r.key, std::to_string(r.count)});
                if (r.reacted_by_me)
                {
                    chip.name = tk::trf(tk::tr("{0}, {1}"), {chip.name, tk::tr("reacted by you")});
                }
                const std::string key = r.key;
                const std::string src = r.source ? r.source->mxc_url() : std::string{};
                chip.activate = [v, ev, key, src]
                {
                    if (!v->on_reaction_toggled)
                    {
                        return false;
                    }
                    v->on_reaction_toggled(ev, key, src);
                    return true;
                };
                group.children.push_back(std::move(chip));
            }
            out.push_back(std::move(group));
        }

        // ── Poll options ───────────────────────────────────────────────
        if (m.kind == Kind::Poll && !m.poll_answers.empty())
        {
            // Always exposed (read-only polls too) so screen readers get the
            // options and results; activation is attached only when interactive.
            const bool interactive = poll_card_interactive(m, static_cast<bool>(v->on_poll_vote));
            tk::AccessNode group;
            group.role = tk::Role::Group;
            group.name = m.body.empty() ? tk::tr("Poll") : m.body;
            group.description = poll_status_text(m);
            group.subtree_id = "poll";
            std::vector<std::string> mine;
            for (const auto& a : m.poll_answers)
            {
                if (a.mine)
                {
                    mine.push_back(a.id);
                }
            }
            std::size_t idx = 0;
            for (const auto& a : m.poll_answers)
            {
                tk::AccessNode opt;
                opt.role = m.poll_max_selections > 1 ? tk::Role::CheckBox : tk::Role::RadioButton;
                // Index (not answer id) keeps foreign polls with duplicate ids distinct.
                opt.subtree_id = "poll:" + std::to_string(idx++) + ":" + a.id;
                opt.state.checked = a.mine;
                opt.name =
                    m.poll_results_visible
                        ? tk::trf(
                              tk::tr("{0}, {1}%"),
                              {a.text, std::to_string(poll_percent(a.votes, m.poll_total_votes))})
                        : a.text;
                if (interactive)
                {
                    const std::string aid = a.id;
                    const auto max = m.poll_max_selections;
                    opt.activate = [v, ev, mine, aid, max]
                    {
                        auto next = next_poll_selection(mine, aid, max);
                        if (!next || !v->on_poll_vote)
                        {
                            return false;
                        }
                        v->on_poll_vote(ev, std::move(*next));
                        return true;
                    };
                }
                group.children.push_back(std::move(opt));
            }
            if (interactive && owner_.poll_end_shown_(m))
            {
                tk::AccessNode end = action_node_(tk::tr("End poll"),
                                                  [v, ev]
                                                  {
                                                      if (!v->on_poll_end_requested)
                                                      {
                                                          return false;
                                                      }
                                                      v->on_poll_end_requested(ev);
                                                      return true;
                                                  });
                end.subtree_id = "poll:end";
                group.children.push_back(std::move(end));
            }
            out.push_back(std::move(group));
        }

        // ── Message actions — the same list the pill and right-click menu use ──
        tk::AccessNode actions;
        actions.role = tk::Role::Group;
        actions.name = tk::tr("Message actions");
        {
            using Id = tesseract::views::MessageActionId;
            bool has_overflow = false;
            for (const auto& act : owner_.actions_for_row_(m))
            {
                if (!act.in_pill)
                {
                    has_overflow = true;
                    continue;
                }
                const Id id = act.id;
                actions.children.push_back(action_node_(act.label,
                                                        [v, ev, id]
                                                        {
                                                            return v->invoke_message_action(
                                                                id, ev, v->anchor_for_event_(ev));
                                                        }));
            }
            if (has_overflow)
            {
                actions.children.push_back(action_node_(tk::tr("More options"),
                                                        [v, ev]
                                                        {
                                                            return v->open_actions_menu_(
                                                                v->message_index_of(ev),
                                                                v->anchor_for_event_(ev),
                                                                /*full=*/false, false, false);
                                                        }));
                actions.children.back().subtree_id = "action:more";
            }
        }
        if (m.pending_state == MessageRowData::PendingState::Failed && !m.pending_txn_id.empty())
        {
            if (m.pending_recoverable)
            {
                actions.children.push_back(action_node_(tk::tr("Retry sending"),
                                                        [v, txn = m.pending_txn_id]
                                                        {
                                                            if (!v->on_retry_send)
                                                            {
                                                                return false;
                                                            }
                                                            v->on_retry_send(txn);
                                                            return true;
                                                        }));
            }
            actions.children.push_back(action_node_(tk::tr("Cancel sending"),
                                                    [v, txn = m.pending_txn_id]
                                                    {
                                                        if (!v->on_abort_send)
                                                        {
                                                            return false;
                                                        }
                                                        v->on_abort_send(txn);
                                                        return true;
                                                    }));
        }
        if (!actions.children.empty())
        {
            out.push_back(std::move(actions));
        }

        // ── Read receipts ─────────────────────────────────────────────
        if (!m.read_receipts.empty())
        {
            std::string names;
            for (const auto& rr : m.read_receipts)
            {
                if (!names.empty())
                {
                    names += ", ";
                }
                names += rr.display_name.empty() ? rr.user_id : rr.display_name;
            }
            tk::AccessNode rr_node;
            rr_node.role = tk::Role::StaticText;
            rr_node.subtree_id = "receipts";
            rr_node.name = tk::trf(tk::tr("Read by {0}"), {names});
            // The "+N" overflow pill's popup, for the receipts beyond the
            // painted disc cluster.
            if (m.read_receipts.size() > kReceiptCap && owner_.on_receipt_overflow_clicked)
            {
                rr_node.role = tk::Role::Button;
                rr_node.activate =
                    [v, ev,
                     hidden = std::vector<tesseract::ReadReceipt>(
                         m.read_receipts.begin() + kReceiptCap, m.read_receipts.end())]
                {
                    if (!v->on_receipt_overflow_clicked)
                    {
                        return false;
                    }
                    v->on_receipt_overflow_clicked(ev, v->anchor_for_event_(ev), hidden);
                    return true;
                };
            }
            out.push_back(std::move(rr_node));
        }
        return out;
    }

    // Helper: render the "N replies — <latest sender>: <snippet>" chip and
    // register its hit rect. Called from paint_row when a row is a thread
    // root with reply_count > 0. Chip height/gap are reserved in
    // measure_row_height so the chip lives in row-local padding (no overlap
    // with the body block or the read-receipt cluster above).
    //
    // The chip hugs its measured text content (up to `max_w`) rather than
    // always filling `max_w` — a short preview gets a short chip. `anchor_x`
    // is the chip's left edge normally, or its right edge when `right_align`
    // is set (own/right-anchored bubbles, whose bubble hugs from the right).
    void paint_thread_chip(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect bounds,
                           float anchor_x, float max_w, bool right_align = false)
    {
        max_w = std::min(max_w, 360.0f);
        if (max_w <= 0.0f)
        {
            return;
        }

        // Right-side reply-count label ("N replies") — measured first so the
        // left-side preview knows how much room it has left.
        const std::string count_buf =
            tk::trf(tk::trn("{0} reply", "{0} replies", static_cast<long>(m.thread_reply_count)),
                    {std::to_string(m.thread_reply_count)});
        tk::TextStyle cs{};
        cs.role = tk::FontRole::Small;
        cs.wrap = false;
        auto count_layout = ctx.factory.build_text(count_buf, cs);
        float count_w = 0.0f;
        if (count_layout)
        {
            count_w = count_layout->measure().w;
        }

        // Left-side preview: "<sender>: <body snippet…>".
        // Truncate the body to ~80 chars (UTF-8-safe: clip at byte 80 and back
        // off until we land on a UTF-8 start byte) before letting the text
        // backend ellipsise on width.
        std::string preview;
        if (!m.thread_latest_sender_name.empty())
        {
            preview = m.thread_latest_sender_name + ": ";
        }
        {
            std::string body = m.thread_latest_body;
            // Collapse newlines (chip is one line).
            for (char& c : body)
            {
                if (c == '\n' || c == '\r')
                {
                    c = ' ';
                }
            }
            constexpr std::size_t kMaxBodyBytes = 80;
            if (body.size() > kMaxBodyBytes)
            {
                std::size_t cut = kMaxBodyBytes;
                // Back off into a UTF-8 start byte.
                while (cut > 0 && (static_cast<unsigned char>(body[cut]) & 0xC0) == 0x80)
                {
                    --cut;
                }
                body.resize(cut);
                body += "...";
            }
            preview += body;
        }

        const float gap_w = count_w > 0.0f ? 8.0f : 0.0f;
        const float preview_max = std::max(0.0f, max_w - 2.0f * kThreadChipPadX - count_w - gap_w);
        std::unique_ptr<tk::TextLayout> p_layout;
        float preview_w = 0.0f;
        if (!preview.empty())
        {
            tk::TextStyle ps{};
            ps.role = tk::FontRole::Small;
            ps.wrap = false;
            ps.trim = tk::TextTrim::Ellipsis;
            ps.max_width = preview_max;
            p_layout = ctx.factory.build_text(preview, ps);
            if (p_layout)
            {
                preview_w = p_layout->measure().w;
            }
        }

        // Hug the measured content instead of always filling max_w.
        const float content_w =
            2.0f * kThreadChipPadX + count_w + (preview_w > 0.0f ? gap_w + preview_w : 0.0f);
        const float chip_w = std::min(content_w, max_w);
        const float chip_x = right_align ? anchor_x - chip_w : anchor_x;
        tk::Rect chip{chip_x, bounds.y + bounds.h - kMsgListPadY - kThreadChipH, chip_w,
                      kThreadChipH};

        // Background — slightly darker when the list is dimmed so the chip
        // stays distinguishable from the dim overlay.
        tk::Color bg =
            owner_.dimmed_ ? ctx.theme.palette.subtle_pressed : ctx.theme.palette.subtle_hover;
        ctx.canvas.fill_rounded_rect(chip, kThreadChipRadius, bg);
        ctx.canvas.stroke_rounded_rect(chip, kThreadChipRadius, ctx.theme.palette.border, 1.0f);

        if (count_layout)
        {
            tk::Size csz = count_layout->measure();
            float cx = chip.x + chip.w - kThreadChipPadX - csz.w;
            float cy = chip.y + (chip.h - csz.h) * 0.5f;
            ctx.canvas.draw_text(*count_layout, {cx, cy}, ctx.theme.palette.text_secondary);
        }
        if (p_layout)
        {
            tk::Size psz = p_layout->measure();
            float py = chip.y + (chip.h - psz.h) * 0.5f;
            ctx.canvas.draw_text(*p_layout, {chip.x + kThreadChipPadX, py},
                                 ctx.theme.palette.text_primary);
        }

        owner_.chip_hit_rects_.push_back({m.event_id, chip});
    }

    // Cache management — called from MessageListView mutation methods.
    void clear_layout_cache()
    {
        layout_cache_.clear();
        static_cache_.clear();
        mono_char_w_ = 0.0f; // the font may have changed
    }
    // Test hook: the ellipsise width the cached sender-name layout for `index`
    // was last built at (-1 when none). Used to guard against the bubble's
    // hugged content width leaking into the sender name.
    float sender_name_max_w_for_test(std::size_t index) const
    {
        if (index >= layout_cache_.size() || !layout_cache_[index].sender)
        {
            return -1.0f;
        }
        return layout_cache_[index].sender_col_w;
    }
    // Width of the sender line (name + via + status + timezone) as last
    // painted for `index`; 0 when none. Widens the sender hit-test.
    float sender_line_w(std::size_t index) const
    {
        return index < layout_cache_.size() ? layout_cache_[index].sender_line_w : 0.0f;
    }
    void insert_layout_cache_at(std::size_t index)
    {
        if (index <= layout_cache_.size())
        {
            layout_cache_.emplace(layout_cache_.begin() + index);
        }
    }
    void erase_layout_cache_at(std::size_t index)
    {
        if (index < layout_cache_.size())
        {
            layout_cache_.erase(layout_cache_.begin() + index);
        }
    }
    void invalidate_layout_cache_at(std::size_t index)
    {
        if (index < layout_cache_.size())
        {
            layout_cache_[index].clear();
        }
    }

private:
    // Role for a row known (via access_name_for_row) to actually paint
    // something — the structural/virtual kinds read as static text, real
    // messages as list items.
    tk::Role row_role_(std::size_t index) const
    {
        using Kind = MessageRowData::Kind;
        const auto& m = owner_.messages_[index];
        switch (m.kind)
        {
        case Kind::DaySeparator:
        case Kind::ReadMarker:
        case Kind::TimelineStart:
        case Kind::PinnedEvent:
        case Kind::CallNotification:
        case Kind::Membership:
        case Kind::RoomName:
        case Kind::RoomTombstone:
        case Kind::DevUnhandled:
        case Kind::StateEvent:
        case Kind::RoomTopic:
            return tk::Role::StaticText;
        default:
            return tk::Role::ListItem;
        }
    }

    // Plain-text description of a content row's body, independent of the
    // sender-name prefix access_name_for_row adds. Falls back to a generic
    // type description for media kinds with no caption.
    std::string message_row_access_body_(const MessageRowData& m) const
    {
        return message_access_body(m, !owner_.spoilers_.is_revealed(m.event_id));
    }

    // ── Row hover-highlight cross-fade (see paint_row) ──────────────────────
    // Same tk::FloatTween-based approach as RoomListView's room-row hover;
    // keyed by event_id (stable across index reshuffles from pagination).
    std::unordered_map<std::string, tk::FloatTween> hover_fade_;

    float update_hover_fade(const std::string& key, bool target_on)
    {
        if (key.empty())
        {
            return target_on ? 1.0f : 0.0f;
        }
        auto& tween = hover_fade_[key];
        tween.set_target(target_on ? 1.0f : 0.0f);
        const float value = tween.step(kRowHoverFadeMs);
        if (tween.still_animating() && owner_.request_repaint_)
        {
            owner_.request_repaint_();
        }
        // A row that has faded back out at rest needs no entry. Without this
        // every row ever painted kept one, for the life of the list.
        if (!target_on && !tween.still_animating())
        {
            hover_fade_.erase(key);
        }
        return value;
    }

    // ── Virtual timeline item paint helpers ──────────────────────────────────

    void paint_day_separator(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        std::string label = format_day_label(m.timestamp_ms);
        if (label.empty())
        {
            return;
        }
        if (row_renderer_->paint_day_separator(m, ctx, bounds, *this))
        {
            return;
        }
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        auto lo = ctx.factory.build_text(label, st);
        if (!lo)
        {
            return;
        }
        tk::Size sz = lo->measure();
        constexpr float kLabelPadX = 8.0f;
        float cx = bounds.x + bounds.w * 0.5f;
        float cy = bounds.y + kDaySepH * 0.5f;
        float label_l = cx - sz.w * 0.5f - kLabelPadX;
        float label_r = cx + sz.w * 0.5f + kLabelPadX;
        float line_y = std::round(cy);
        if (label_l > bounds.x + kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {bounds.x + kMsgListPadX, line_y, label_l - bounds.x - kMsgListPadX, 1.0f},
                ctx.theme.palette.border);
        }
        if (label_r < bounds.x + bounds.w - kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {label_r, line_y, bounds.x + bounds.w - kMsgListPadX - label_r, 1.0f},
                ctx.theme.palette.border);
        }
        ctx.canvas.draw_text(*lo, {cx - sz.w * 0.5f, cy - sz.h * 0.5f},
                             ctx.theme.palette.text_muted);
    }

    void paint_read_marker(tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        if (row_renderer_->paint_read_marker(ctx, bounds, *this))
        {
            return;
        }
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        auto lo = ctx.factory.build_text(tk::tr("New messages"), st);
        if (!lo)
        {
            return;
        }
        tk::Size sz = lo->measure();
        constexpr float kLabelPadX = 8.0f;
        float cx = bounds.x + bounds.w * 0.5f;
        float cy = bounds.y + kReadMarkerH * 0.5f;
        float lx = cx - sz.w * 0.5f - kLabelPadX;
        float rx = cx + sz.w * 0.5f + kLabelPadX;
        float ly = std::round(cy);
        if (lx > bounds.x + kMsgListPadX)
        {
            ctx.canvas.fill_rect({bounds.x + kMsgListPadX, ly, lx - bounds.x - kMsgListPadX, 1.0f},
                                 ctx.theme.palette.accent);
        }
        if (rx < bounds.x + bounds.w - kMsgListPadX)
        {
            ctx.canvas.fill_rect({rx, ly, bounds.x + bounds.w - kMsgListPadX - rx, 1.0f},
                                 ctx.theme.palette.accent);
        }
        ctx.canvas.draw_text(*lo, {cx - sz.w * 0.5f, cy - sz.h * 0.5f}, ctx.theme.palette.accent);
    }

    void paint_timeline_start(tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        auto lo = ctx.factory.build_text(owner_.predecessor_available_
                                             ? tk::tr("This room continues an older conversation.")
                                             : tk::tr("Start of conversation"),
                                         st);
        if (!lo)
        {
            return;
        }
        tk::Size sz = lo->measure();
        float cx = bounds.x + bounds.w * 0.5f;
        float cy = bounds.y + kTimelineStartH * 0.5f;
        ctx.canvas.draw_text(*lo, {cx - sz.w * 0.5f, cy - sz.h * 0.5f},
                             ctx.theme.palette.text_muted);
    }

    static void paint_pinned_event(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect bounds)
    {
        // "{sender_name} {body}" e.g. "Alice pinned a message"
        std::string label = m.sender_name.empty() ? m.body : m.member_label() + " " + m.body;
        if (label.empty())
        {
            return;
        }
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = std::max(0.0f, bounds.w - kMsgListPadX * 2);
        auto lo = ctx.factory.build_text(label, st);
        if (!lo)
        {
            return;
        }
        tk::Size sz = lo->measure();
        constexpr float kLabelPadX = 8.0f;
        float cx = bounds.x + bounds.w * 0.5f;
        float cy = bounds.y + kPinnedEventH * 0.5f;
        float label_l = cx - sz.w * 0.5f - kLabelPadX;
        float label_r = cx + sz.w * 0.5f + kLabelPadX;
        float line_y = std::round(cy);
        if (label_l > bounds.x + kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {bounds.x + kMsgListPadX, line_y, label_l - bounds.x - kMsgListPadX, 1.0f},
                ctx.theme.palette.border);
        }
        if (label_r < bounds.x + bounds.w - kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {label_r, line_y, bounds.x + bounds.w - kMsgListPadX - label_r, 1.0f},
                ctx.theme.palette.border);
        }
        ctx.canvas.draw_text(*lo, {cx - sz.w * 0.5f, cy - sz.h * 0.5f},
                             ctx.theme.palette.text_muted);
    }

    static void paint_room_name_change(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect bounds,
                                       std::string label = {})
    {
        if (label.empty())
        {
            label = room_name_change_phrase(m);
        }
        if (label.empty())
        {
            return;
        }
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = std::max(0.0f, bounds.w - kMsgListPadX * 2);
        auto lo = ctx.factory.build_text(label, st);
        if (!lo)
        {
            return;
        }
        tk::Size sz = lo->measure();
        constexpr float kLabelPadX = 8.0f;
        float cx = bounds.x + bounds.w * 0.5f;
        float cy = bounds.y + kPinnedEventH * 0.5f;
        float label_l = cx - sz.w * 0.5f - kLabelPadX;
        float label_r = cx + sz.w * 0.5f + kLabelPadX;
        float line_y = std::round(cy);
        if (label_l > bounds.x + kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {bounds.x + kMsgListPadX, line_y, label_l - bounds.x - kMsgListPadX, 1.0f},
                ctx.theme.palette.border);
        }
        if (label_r < bounds.x + bounds.w - kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {label_r, line_y, bounds.x + bounds.w - kMsgListPadX - label_r, 1.0f},
                ctx.theme.palette.border);
        }
        ctx.canvas.draw_text(*lo, {cx - sz.w * 0.5f, cy - sz.h * 0.5f},
                             ctx.theme.palette.text_muted);
    }

    void paint_call_notification(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        const bool is_video = (m.body == "video");

        const std::string intent_label =
            is_video
                ? tk::tr("started a video call")
                : (m.body == "audio" ? tk::tr("started a voice call") : tk::tr("started a call"));
        const std::string label =
            m.sender_name.empty() ? intent_label : m.member_label() + " " + intent_label;

        constexpr float kIconSz = 12.0f;
        constexpr float kIconGap = 4.0f;
        constexpr float kLabelPadX = 8.0f;

        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = std::max(0.0f, bounds.w - kMsgListPadX * 2 - kIconSz - kIconGap);
        auto lo = ctx.factory.build_text(label, st);
        if (!lo)
        {
            return;
        }

        const tk::Size sz = lo->measure();
        const float content_w = kIconSz + kIconGap + sz.w;
        const float cx = bounds.x + bounds.w * 0.5f;
        const float cy = bounds.y + kPinnedEventH * 0.5f;
        const float icon_x = cx - content_w * 0.5f;
        const float text_x = icon_x + kIconSz + kIconGap;
        const float label_l = cx - content_w * 0.5f - kLabelPadX;
        const float label_r = cx + content_w * 0.5f + kLabelPadX;
        const float line_y = std::round(cy);

        if (label_l > bounds.x + kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {bounds.x + kMsgListPadX, line_y, label_l - bounds.x - kMsgListPadX, 1.0f},
                ctx.theme.palette.border);
        }
        if (label_r < bounds.x + bounds.w - kMsgListPadX)
        {
            ctx.canvas.fill_rect(
                {label_r, line_y, bounds.x + bounds.w - kMsgListPadX - label_r, 1.0f},
                ctx.theme.palette.border);
        }

        const tk::Rect icon_rect{icon_x, cy - kIconSz * 0.5f, kIconSz, kIconSz};
        if (is_video)
        {
            ic_call_video_.draw(ctx.canvas, ctx.factory, kVideoSvg, icon_rect, kIconSz,
                                ctx.theme.palette.text_muted);
        }
        else
        {
            ic_call_phone_.draw(ctx.canvas, ctx.factory, kPhoneSvg, icon_rect, kIconSz,
                                ctx.theme.palette.text_muted);
        }
        ctx.canvas.draw_text(*lo, {text_x, cy - sz.h * 0.5f}, ctx.theme.palette.text_muted);
    }

    // A one-line monospace system row for the IRC layout: left-aligned text
    // at the IRC column, vertically centred, with an optional 1px rule
    // filling the rest of the row (used by the day / read-marker separators).
    static void paint_irc_system_line_(tk::PaintCtx& ctx, tk::Rect bounds, float row_h,
                                       const std::string& text, tk::Color color, bool rule)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.monospace = true;
        st.wrap = false;
        st.trim = tk::TextTrim::Ellipsis;
        const float x = bounds.x + msgirc::kIrcPadX;
        st.max_width = std::max(0.0f, bounds.x + bounds.w - msgirc::kIrcPadX - x);
        auto lo = ctx.factory.build_text(text, st);
        if (!lo)
        {
            return;
        }
        const tk::Size sz = lo->measure();
        const float cy = bounds.y + row_h * 0.5f;
        ctx.canvas.draw_text(*lo, {x, cy - sz.h * 0.5f}, color);
        if (rule)
        {
            const float rx = x + sz.w + 8.0f;
            const float rr = bounds.x + bounds.w - msgirc::kIrcPadX;
            if (rr > rx)
            {
                ctx.canvas.fill_rect({rx, std::round(cy), rr - rx, 1.0f}, color);
            }
        }
    }

    struct CenteredSystemMessageLayout
    {
        std::unique_ptr<tk::TextLayout> text;
        std::unique_ptr<tk::TextLayout> timestamp;
        float avatar_x = 0.0f;
        float text_x = 0.0f;
        float timestamp_x = 0.0f;
    };

    static CenteredSystemMessageLayout centered_system_message_layout_(tk::CanvasFactory& factory,
                                                                       float width,
                                                                       const std::string& text,
                                                                       std::size_t avatar_count,
                                                                       const std::string& timestamp)
    {
        constexpr float kGap = 6.0f;
        constexpr float kStride = 12.0f;
        const float available = std::max(0.0f, width - kMsgListPadX * 2);
        const float avatars_width =
            avatar_count ? kMembershipAvatarD + static_cast<float>(avatar_count - 1) * kStride : 0;
        CenteredSystemMessageLayout result;
        tk::TextStyle ts_style{};
        ts_style.role = tk::FontRole::Timestamp;
        ts_style.wrap = false;
        ts_style.trim = tk::TextTrim::Ellipsis;
        ts_style.max_width = std::max(0.0f, available - avatars_width - kGap);
        if (!timestamp.empty() && ts_style.max_width > 0.0f)
        {
            result.timestamp = factory.build_text(timestamp, ts_style);
        }
        const float ts_width =
            result.timestamp ? std::min(result.timestamp->measure().w, ts_style.max_width) : 0.0f;
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = std::max(0.0f, available - avatars_width - kGap -
                                          (result.timestamp ? ts_width + kGap : 0.0f));
        if (st.max_width > 0.0f)
        {
            result.text = factory.build_text(text, st);
        }
        const float text_width = result.text ? std::min(result.text->measure().w, st.max_width) : 0;
        const float group_width = avatars_width + (result.text ? kGap + text_width : 0.0f) +
                                  (result.timestamp ? kGap + ts_width : 0.0f);
        result.avatar_x = (width - group_width) * 0.5f;
        result.text_x = result.avatar_x + avatars_width + kGap;
        result.timestamp_x =
            result.avatar_x + avatars_width + (result.text ? kGap + text_width : 0.0f) + kGap;
        return result;
    }

    void paint_centered_system_message_(const std::vector<std::size_t>& rows,
                                        const std::string& text, const std::string& timestamp,
                                        tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        constexpr float kStride = 12.0f;
        const std::size_t count = std::min<std::size_t>(rows.size(), 3);
        auto layout =
            centered_system_message_layout_(ctx.factory, bounds.w, text, count, timestamp);
        tk::ClipScope clip(ctx.canvas, bounds);
        const float cy = bounds.y + kPinnedEventH * 0.5f;
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto& m = owner_.messages_[rows[i]];
            const tk::Image* img = nullptr;
            if (owner_.avatar_provider_ && !m.membership_target_avatar_url.empty())
            {
                img = owner_.avatar_provider_(m.membership_target_avatar_url);
            }
            draw_avatar(ctx.canvas, img,
                        {bounds.x + layout.avatar_x + kMembershipAvatarD * 0.5f +
                             static_cast<float>(i) * kStride,
                         cy},
                        kMembershipAvatarD, membership_target_label(m),
                        ctx.theme.palette.avatar_initials_bg,
                        ctx.theme.palette.avatar_initials_text);
        }
        if (layout.text)
        {
            const tk::Size sz = layout.text->measure();
            ctx.canvas.draw_text(*layout.text, {bounds.x + layout.text_x, cy - sz.h * 0.5f},
                                 ctx.theme.palette.text_muted);
        }
        if (layout.timestamp)
        {
            const tk::Size sz = layout.timestamp->measure();
            ctx.canvas.draw_text(*layout.timestamp,
                                 {bounds.x + layout.timestamp_x, cy - sz.h * 0.5f},
                                 ctx.theme.palette.text_muted);
        }
    }

    void paint_centered_system_message_line_(std::size_t index, const MessageRowData& m,
                                             tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        if (!m.pronoun_resolved &&
            m.membership_action == tesseract::MembershipAction::KnockRetracted &&
            !m.membership_target_user_id.empty() && owner_.on_member_pronoun_needed)
        {
            owner_.on_member_pronoun_needed(m.membership_target_user_id);
        }

        paint_centered_system_message_({index}, membership_expanded_phrase(m),
                                       format_hhmm(m.timestamp_ms), ctx, bounds);
    }

    void paint_centered_system_message_summary_(std::size_t start, std::size_t end,
                                                tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        float y = bounds.y;
        for (const auto& run : membership_group_actions(start, end))
        {
            const auto& first = owner_.messages_[run.rows.front()];
            if (!run.state_type.empty())
            {
                paint_room_name_change(first, ctx, {bounds.x, y, bounds.w, kPinnedEventH},
                                       membership_run_phrase(owner_.messages_, run));
                y += kPinnedEventH;
                continue;
            }
            const bool uses_pronoun =
                run.state_type.empty() && run.rows.size() == 1 &&
                (run.action == tesseract::MembershipAction::InvitationRevoked ||
                 run.action == tesseract::MembershipAction::KnockRetracted);
            if (uses_pronoun && !first.pronoun_resolved &&
                !first.membership_target_user_id.empty() && owner_.on_member_pronoun_needed)
            {
                owner_.on_member_pronoun_needed(first.membership_target_user_id);
            }

            paint_centered_system_message_(!run.state_type.empty() ? std::vector<std::size_t>{}
                                                                   : run.rows,
                                           membership_run_phrase(owner_.messages_, run), {}, ctx,
                                           {bounds.x, y, bounds.w, kPinnedEventH});
            y += kPinnedEventH;
        }
    }

    // One expanded membership-group member: a small target avatar, the
    // per-event phrase (see membership_expanded_phrase), and the event
    // timestamp right-aligned. Left-aligned like a compact row header
    // (rather than the pinned/call-notification centred-banner style) so a
    // stack of these reads naturally as a small list.
    void paint_membership_line(std::size_t index, const MessageRowData& m, tk::PaintCtx& ctx,
                               tk::Rect bounds) const
    {
        if (row_renderer_->paint_membership_line(index, m, ctx, bounds, *this))
        {
            return;
        }

        constexpr float kAvatarD = kMembershipAvatarD;
        constexpr float kGap = 6.0f;
        const float cy = bounds.y + kPinnedEventH * 0.5f;

        const tk::Image* img = nullptr;
        if (owner_.avatar_provider_ && !m.membership_target_avatar_url.empty())
        {
            img = owner_.avatar_provider_(m.membership_target_avatar_url);
        }
        draw_avatar(ctx.canvas, img, {bounds.x + kMsgListPadX + kAvatarD * 0.5f, cy}, kAvatarD,
                    m.membership_target_name.empty() ? m.membership_target_user_id
                                                     : m.membership_target_name,
                    ctx.theme.palette.avatar_initials_bg, ctx.theme.palette.avatar_initials_text);

        const float text_x = bounds.x + kMsgListPadX + kAvatarD + kGap;

        const std::string ts = format_hhmm(m.timestamp_ms);
        tk::TextStyle ts_st{};
        ts_st.role = tk::FontRole::Timestamp;
        auto ts_layout = ts.empty() ? nullptr : ctx.factory.build_text(ts, ts_st);
        const float ts_w = ts_layout ? ts_layout->measure().w + kMsgListPadX : 0.0f;

        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = std::max(0.0f, bounds.x + bounds.w - kMsgListPadX - ts_w - text_x);
        // Lazily resolve the target's pronoun — gated to the one action
        // whose expanded phrase actually uses one (KnockRetracted), and only
        // while this row is actually being painted (i.e. visible). Never a
        // room-wide prefetch: see ShellBase::request_member_pronoun_ui_'s
        // own cache/inflight dedup for why repeated calls here are cheap.
        if (!m.pronoun_resolved &&
            m.membership_action == tesseract::MembershipAction::KnockRetracted &&
            !m.membership_target_user_id.empty() && owner_.on_member_pronoun_needed)
        {
            owner_.on_member_pronoun_needed(m.membership_target_user_id);
        }
        auto lo = ctx.factory.build_text(membership_expanded_phrase(m), st);
        if (lo)
        {
            tk::Size sz = lo->measure();
            ctx.canvas.draw_text(*lo, {text_x, cy - sz.h * 0.5f}, ctx.theme.palette.text_muted);
        }
        if (ts_layout)
        {
            tk::Size tsz = ts_layout->measure();
            ctx.canvas.draw_text(*ts_layout,
                                 {bounds.x + bounds.w - kMsgListPadX - tsz.w, cy - tsz.h * 0.5f},
                                 ctx.theme.palette.text_muted);
        }
    }

    // Collapsed membership-group summary covering rows [start, end) of
    // messages_: one line per distinct action, in first-appearance order,
    // each with up to 3 stacked target avatars and a pluralised phrase
    // (e.g. "Alice, Bob and 3 others joined the room").
    void paint_membership_summary(std::size_t start, std::size_t end, tk::PaintCtx& ctx,
                                  tk::Rect bounds) const
    {
        if (row_renderer_->paint_membership_summary(start, end, ctx, bounds, *this))
        {
            return;
        }

        float y = bounds.y;
        for (const auto& run : membership_group_actions(start, end))
        {
            paint_membership_summary_line_(run, ctx, {bounds.x, y, bounds.w, kPinnedEventH});
            y += kPinnedEventH;
        }
    }

    void paint_membership_summary_line_(const MembershipActionRun& run, tk::PaintCtx& ctx,
                                        tk::Rect bounds) const
    {
        const auto& msgs = owner_.messages_;
        if (!run.state_type.empty())
        {
            // Same look as a lone state-event row (centered, with the rule).
            paint_room_name_change(msgs[run.rows.front()], ctx, bounds,
                                   membership_run_phrase(msgs, run));
            return;
        }
        constexpr float kAvatarD = kMembershipAvatarD;
        constexpr float kStride = 12.0f;
        constexpr std::size_t kCap = 3;
        const std::size_t total = run.rows.size();
        const std::size_t visible = std::min(total, kCap);
        const float cy = bounds.y + kPinnedEventH * 0.5f;

        float cx = bounds.x + kMsgListPadX + kAvatarD * 0.5f;
        for (std::size_t i = 0; i < visible; ++i)
        {
            const auto& mm = msgs[run.rows[i]];
            const tk::Image* img = nullptr;
            if (owner_.avatar_provider_ && !mm.membership_target_avatar_url.empty())
            {
                img = owner_.avatar_provider_(mm.membership_target_avatar_url);
            }
            draw_avatar(ctx.canvas, img, {cx, cy}, kAvatarD, membership_target_label(mm),
                        ctx.theme.palette.avatar_initials_bg,
                        ctx.theme.palette.avatar_initials_text);
            cx += kStride;
        }

        const float text_x = bounds.x + kMsgListPadX + kAvatarD +
                             (visible > 1 ? static_cast<float>(visible - 1) * kStride : 0.0f) +
                             6.0f;

        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = std::max(0.0f, bounds.x + bounds.w - kMsgListPadX - text_x);
        // Lazily resolve the pronoun only for a single-member line (one
        // named person) whose template actually uses one — a multi-person
        // line has no single gender to reflect, so it's never gated here.
        // Same visible-row-only, cache/inflight-deduped fetch as the
        // expanded-phrase case above.
        using A = tesseract::MembershipAction;
        const auto& first = msgs[run.rows.front()];
        const bool singleton_uses_pronoun =
            total == 1 && (run.action == A::InvitationRevoked || run.action == A::KnockRetracted);
        if (singleton_uses_pronoun && !first.pronoun_resolved &&
            !first.membership_target_user_id.empty() && owner_.on_member_pronoun_needed)
        {
            owner_.on_member_pronoun_needed(first.membership_target_user_id);
        }
        auto lo = ctx.factory.build_text(membership_run_phrase(msgs, run), st);
        if (lo)
        {
            tk::Size sz = lo->measure();
            ctx.canvas.draw_text(*lo, {text_x, cy - sz.h * 0.5f}, ctx.theme.palette.text_muted);
        }
    }

    // Trailing synthetic "X is typing…" row. Left-aligned + ellipsized
    // muted text, matching the look the old RoomView strip had.
    void paint_typing_row(tk::PaintCtx& ctx, tk::Rect bounds) const
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width = std::max(0.0f, bounds.w - kMsgListPadX * 2);
        auto lo = ctx.factory.build_text(owner_.typing_text_, st);
        if (!lo)
        {
            return;
        }
        tk::Size sz = lo->measure();
        ctx.canvas.draw_text(*lo, {bounds.x + kMsgListPadX, bounds.y + (kTypingRowH - sz.h) * 0.5f},
                             ctx.theme.palette.text_muted);
    }

    // ── Message row paint helpers ─────────────────────────────────────────────

    // MSC4278: label shown on the suppressed-media "Load …" pill, keyed by
    // the row's media kind (Image/Sticker/Video/Gallery).
    static std::string hidden_media_label(MessageRowData::Kind kind)
    {
        if (kind == MessageRowData::Kind::Video)
        {
            return tk::tr("Load video");
        }
        if (kind == MessageRowData::Kind::Sticker)
        {
            return tk::tr("Load sticker");
        }
        if (kind == MessageRowData::Kind::Gallery)
        {
            return tk::tr("Load gallery");
        }
        return tk::tr("Load image");
    }

    // Minimum tile size needed to draw the "Load …" pill (label + padding,
    // matching the geometry in paint_hidden_media_placeholder) without
    // clipping. Shared by the measure and paint passes so a hidden-media
    // tile is never reserved/drawn smaller than the button it must contain.
    static tk::Size hidden_media_pill_size(tk::CanvasFactory& factory, MessageRowData::Kind kind)
    {
        tk::TextStyle ts{};
        ts.role = tk::FontRole::UiSemibold;
        auto lo = factory.build_text(hidden_media_label(kind), ts);
        if (!lo)
        {
            return {0.0f, 0.0f};
        }
        tk::Size lsz = lo->measure();
        constexpr float kPillPadX = 12.0f, kPillPadY = 7.0f;
        return {lsz.w + kPillPadX * 2.0f, lsz.h + kPillPadY * 2.0f};
    }

    // Aspect-fitted on-screen size for a sticker, given the width cap `max_w`
    // (the height cap is always the constant kStickerSize). Prefers the
    // decoded image's real dimensions, then the event's intrinsic size, then
    // a square placeholder. Called from both measure_body_block_height and
    // paint_body_block so the row height reserved always matches what is
    // drawn — including when the bubble column is hugged narrower than
    // kStickerSize for a portrait sticker.
    tk::Size sticker_fit_box_(const MessageRowData& m, float max_w) const
    {
        // Prefer the event's own stable, content-derived dimensions over
        // whatever's currently decoded: the same mxc can be independently
        // decoded (and cached) at more than one target size when a
        // different MediaKind elsewhere requests the same content (e.g.
        // Sticker's 256x256 vs the default MediaImage 320x200 box) — since
        // AnimImageCache/PixmapCache hold one entry per plain key, whichever
        // decode most recently landed wins, and sizing from img->width()/
        // height() directly would make the box flicker between the two as
        // that race resolves back and forth. m.media_w/media_h come from the
        // event's own metadata (StickerEvent/ImageEvent width/height) and
        // never change after the row is built, so preferring them keeps the
        // box stable regardless of decode timing. Only fall back to the
        // decoded image's own size when the event didn't provide one.
        if (m.media_w > 0 && m.media_h > 0)
        {
            return fit_media(m.media_w, m.media_h, max_w, kStickerSize);
        }
        const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
        const std::string sticker_key = look ? look->fetch_token() : std::string{};
        const auto& provider = owner_.sticker_image_provider_ ? owner_.sticker_image_provider_
                                                              : owner_.image_provider_;
        const tk::Image* img = (provider && !sticker_key.empty())
                                   // Measurement-only lookup: paint_inline_media's own call
                                   // (further down the paint pass, for this same key) is what
                                   // actually gates low-power-mode playback on hover.
                                   ? provider(sticker_key, /*hovered=*/true)
                                   : nullptr;
        if (img && img->width() > 0 && img->height() > 0)
        {
            return fit_media(img->width(), img->height(), max_w, kStickerSize);
        }
        return {max_w, max_w};
    }

    float measure_body_block_height(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w) const
    {
        // The renderer owns how a reply's context is shown (framed card vs
        // mIRC scrollback line) and its height.
        // The forward attribution (MSC4553) sits above the reply context.
        float quote_h = row_renderer_->measure_forward_context(m, ctx, col_w, *this) +
                        row_renderer_->measure_bot_command_context(m, ctx, col_w, *this) +
                        row_renderer_->measure_reply_context(m, ctx, col_w, *this);
        switch (m.kind)
        {
        case MessageRowData::Kind::Text:
        case MessageRowData::Kind::Notice:
        case MessageRowData::Kind::Unhandled:
        {
            float th = measure_body_text(m, ctx, col_w);
            float badge_h = 0.0f;
            if (m.is_edited)
            {
                badge_h = kEditedBadgeGap + measure_text_height(tk::tr("(edited)"), ctx, col_w);
            }
            float preview_h = 0.0f;
            if (float sh = owner_.previews_.stack_height(m, ctx.factory, col_w); sh > 0.0f)
            {
                preview_h = kPreviewCardGapTop + sh;
            }
            return quote_h + th + badge_h + preview_h;
        }
        case MessageRowData::Kind::Redacted:
            return quote_h + measure_text_height(
                                 m.body.empty() ? tk::tr("(empty message)") : m.body, ctx, col_w);

        case MessageRowData::Kind::Utd:
            return quote_h + measure_text_height(m.body, ctx, col_w);

        case MessageRowData::Kind::Image:
        {
            float max_w = std::min(col_w, kImageMaxW);
            const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
            const std::string img_key = look ? look->fetch_token() : std::string{};
            const tk::Image* img = (owner_.image_provider_ && !img_key.empty())
                                       // Sizing-only lookup: paint_inline_media's own call
                                       // (measure pass, or later in the same paint pass) is
                                       // what actually gates low-power-mode playback.
                                       ? owner_.image_provider_(img_key, /*hovered=*/true)
                                       : nullptr;
            // Prefer the event's own stable media_w/media_h over the
            // currently-decoded image's dimensions — see sticker_fit_box_'s
            // doc comment for why: the same mxc can be decoded/cached at
            // more than one size if a different MediaKind elsewhere
            // requests the same content, and sizing from a volatile decode
            // would make the box flicker as that race resolves.
            tk::Size sz = (m.media_w > 0 && m.media_h > 0)
                              ? fit_media(m.media_w, m.media_h, max_w, kImageMaxH)
                          : (img && img->width() > 0 && img->height() > 0)
                              ? fit_media(img->width(), img->height(), max_w, kImageMaxH)
                              : fit_media(m.media_w, m.media_h, max_w, kImageMaxH);
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                sz.w = std::max(sz.w, std::min(pill_min.w, max_w));
                sz.h = std::max(sz.h, std::min(pill_min.h, kImageMaxH));
            }
            float h = sz.h;
            if (m.has_filename_caption && !m.body.empty())
            {
                h += 4.0f + measure_body_text(m, ctx, col_w);
                if (m.is_edited)
                {
                    h += kEditedBadgeGap + measure_text_height(tk::tr("(edited)"), ctx, col_w);
                }
            }
            return quote_h + h;
        }
        case MessageRowData::Kind::Sticker:
        {
            // Only the width cap follows col_w; the height cap stays the
            // constant kStickerSize so this measure pass and paint_body_block
            // agree even when the bubble column has been hugged narrow (see
            // sticker_fit_box_).
            float max_w = std::min(col_w, kStickerSize);
            tk::Size sz = sticker_fit_box_(m, max_w);
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                sz.w = std::max(sz.w, std::min(pill_min.w, max_w));
                sz.h = std::max(sz.h, std::min(pill_min.h, kStickerSize));
            }
            return quote_h + sz.h;
        }
        case MessageRowData::Kind::File:
        {
            float h = kFileCardH;
            if (m.has_filename_caption && !m.body.empty())
            {
                h += 4.0f + measure_body_text(m, ctx, col_w);
                if (m.is_edited)
                {
                    h += kEditedBadgeGap + measure_text_height(tk::tr("(edited)"), ctx, col_w);
                }
            }
            return quote_h + h;
        }
        case MessageRowData::Kind::Audio:
        {
            float h = kAudioCardH;
            if (m.has_filename_caption && !m.body.empty())
            {
                h += 4.0f + measure_body_text(m, ctx, col_w);
                if (m.is_edited)
                {
                    h += kEditedBadgeGap + measure_text_height(tk::tr("(edited)"), ctx, col_w);
                }
            }
            return quote_h + h;
        }
        case MessageRowData::Kind::Voice:
            return quote_h + kVoiceCardH;
        case MessageRowData::Kind::Video:
        {
            int vw = m.media_w, vh = m.media_h;
            tk::Size sz = (vw > 0 && vh > 0)
                              ? fit_media(vw, vh, std::min(col_w, kImageMaxW), kImageMaxH)
                              : tk::Size{std::min(col_w, kImageMaxW),
                                         std::min(col_w, kImageMaxW) * 9.0f / 16.0f};
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                sz.w = std::max(sz.w, std::min({pill_min.w, col_w, kImageMaxW}));
                sz.h = std::max(sz.h, std::min(pill_min.h, kImageMaxH));
            }
            float h = sz.h;
            if (m.has_filename_caption && !m.body.empty())
            {
                h += 4.0f + measure_body_text(m, ctx, col_w);
                if (m.is_edited)
                {
                    h += kEditedBadgeGap + measure_text_height(tk::tr("(edited)"), ctx, col_w);
                }
            }
            return quote_h + h;
        }
        case MessageRowData::Kind::Emote:
        {
            bool revealed = owner_.spoilers_.is_revealed(m.event_id);
            auto spans = row_renderer_->emote_spans(m, revealed,
                                                    ctx.theme.mode == tk::ThemeMode::Dark, *this);
            float th = 0.0f;
            if (!spans.empty())
            {
                auto layout = ctx.factory.build_rich_text(spans, body_style(col_w));
                if (layout)
                {
                    th = layout->measure().h;
                }
            }
            float badge_h =
                m.is_edited ? kEditedBadgeGap + measure_text_height(tk::tr("(edited)"), ctx, col_w)
                            : 0.0f;
            float preview_h = 0.0f;
            if (float sh = owner_.previews_.stack_height(m, ctx.factory, col_w); sh > 0.0f)
            {
                preview_h = kPreviewCardGapTop + sh;
            }
            return quote_h + th + badge_h + preview_h;
        }
        case MessageRowData::Kind::Location:
        {
            constexpr float kMapRowH = 240.0f;
            const std::uint64_t now_ms = live_now_ms();
            const std::string live_status = live_location_status_text(m, now_ms);
            float status_h = 0.0f;
            if (!live_status.empty())
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Small;
                st.max_width = col_w;
                if (auto lo = ctx.factory.build_text(live_status, st))
                {
                    status_h = lo->measure().h;
                }
            }
            if (!live_location_has_map(m))
            {
                // No fix yet: no map, just the status line.
                return quote_h + status_h;
            }
            float desc_h = 0.0f;
            if (!m.location_description.empty())
            {
                desc_h = measure_text_height(m.location_description, ctx, col_w) + kMsgListPadY;
            }
            if (!live_status.empty())
            {
                desc_h += status_h + kMsgListPadY;
            }
            return quote_h + kMapRowH + desc_h;
        }
        case MessageRowData::Kind::Poll:
            return quote_h + owner_.polls_.height(m, ctx.factory, col_w, owner_.poll_end_shown_(m));
        case MessageRowData::Kind::Gallery:
        {
            float max_w = std::min(col_w, kImageMaxW);
            int n = static_cast<int>(m.gallery_painted_count());
            int cols = std::max(1, static_cast<int>((max_w + kGalleryCellSpacing) /
                                                    (kGalleryCellSize + kGalleryCellSpacing)));
            cols = std::min(cols, std::max(n, 1));
            int rows = (n + cols - 1) / cols;
            rows = std::max(rows, 1);
            float grid_h = static_cast<float>(rows) * kGalleryCellSize +
                           static_cast<float>(std::max(0, rows - 1)) * kGalleryCellSpacing;
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                grid_h = std::max(grid_h, std::min(pill_min.h, kImageMaxH));
            }
            float h = grid_h;
            if (!m.body.empty())
            {
                h += 4.0f + measure_body_text(m, ctx, col_w);
            }
            return quote_h + h;
        }
        // Virtual items are handled before this function is called.
        case MessageRowData::Kind::DaySeparator:
        case MessageRowData::Kind::ReadMarker:
        case MessageRowData::Kind::TimelineStart:
        case MessageRowData::Kind::PinnedEvent:
        case MessageRowData::Kind::CallNotification:
        case MessageRowData::Kind::Membership:
        case MessageRowData::Kind::RoomName:
        case MessageRowData::Kind::RoomTombstone:
        case MessageRowData::Kind::DevUnhandled:
        case MessageRowData::Kind::StateEvent:
        case MessageRowData::Kind::RoomTopic:
            return 0.0f;
        }
        return quote_h;
    }

    float paint_body_block(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                           float col_w) const
    {
        if (m.forwarded)
        {
            y = row_renderer_->paint_forward_context(m, ctx, x, y, col_w, *this);
        }
        if (!m.bot_command_display.empty())
        {
            y = row_renderer_->paint_bot_command_context(m, ctx, x, y, col_w, *this);
        }
        if (m.has_reply())
        {
            y = row_renderer_->paint_reply_context(m, ctx, x, y, col_w, *this);
        }
        switch (m.kind)
        {
        case MessageRowData::Kind::Text:
        case MessageRowData::Kind::Unhandled:
        {
            float h = paint_body_text(m, ctx, x, y, col_w, ctx.theme.palette.text_primary);
            float end_y = y + h;
            // "(edited)" badge on a new inline line below the body.
            if (m.is_edited)
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Small;
                st.trim = tk::TextTrim::Ellipsis;
                st.max_width = col_w;
                auto lo = ctx.factory.build_text(tk::tr("(edited)"), st);
                if (lo)
                {
                    ctx.canvas.draw_text(*lo, {x, end_y + kEditedBadgeGap},
                                         ctx.theme.palette.text_muted);
                    end_y += kEditedBadgeGap + lo->measure().h;
                }
            }
            if (float sh = owner_.previews_.stack_height(m, ctx.factory, col_w); sh > 0.0f)
            {
                end_y += kPreviewCardGapTop;
                owner_.previews_.paint_cards(m, ctx, x, end_y, col_w);
                end_y += sh;
            }
            return end_y;
        }
        case MessageRowData::Kind::Notice:
        {
            float h = paint_body_text(m, ctx, x, y, col_w, ctx.theme.palette.text_muted);
            float end_y = y + h;
            if (m.is_edited)
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Small;
                st.trim = tk::TextTrim::Ellipsis;
                st.max_width = col_w;
                auto lo = ctx.factory.build_text(tk::tr("(edited)"), st);
                if (lo)
                {
                    ctx.canvas.draw_text(*lo, {x, end_y + kEditedBadgeGap},
                                         ctx.theme.palette.text_muted);
                    end_y += kEditedBadgeGap + lo->measure().h;
                }
            }
            if (float sh = owner_.previews_.stack_height(m, ctx.factory, col_w); sh > 0.0f)
            {
                end_y += kPreviewCardGapTop;
                owner_.previews_.paint_cards(m, ctx, x, end_y, col_w);
                end_y += sh;
            }
            return end_y;
        }
        case MessageRowData::Kind::Emote:
        {
            bool revealed = owner_.spoilers_.is_revealed(m.event_id);
            auto spans = row_renderer_->emote_spans(m, revealed,
                                                    ctx.theme.mode == tk::ThemeMode::Dark, *this);
            float end_y = y;
            if (!spans.empty())
            {
                auto layout = ctx.factory.build_rich_text(spans, body_style(col_w));
                if (layout)
                {
                    ctx.canvas.draw_text(*layout, {x, y}, ctx.theme.palette.text_primary);
                    end_y = y + layout->measure().h;
                    // Emote bodies aren't routed through body_layout_for; this
                    // entry exists only for link/selection hit-testing. Tag it
                    // with a fresh LRU tick so the shared cache's eviction does
                    // not reclaim a still-visible row's layout.
                    owner_.link_cache_.put_unkeyed(m.event_id,
                                                   [&](LinkLayout& le)
                                                   {
                                                       le.layout = std::move(layout);
                                                       le.origin = {x, y};
                                                       le.plain = spans_to_plain(spans);
                                                       le.spans.clear();
                                                   });
                }
            }
            if (m.is_edited)
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Small;
                st.trim = tk::TextTrim::Ellipsis;
                st.max_width = col_w;
                auto lo = ctx.factory.build_text(tk::tr("(edited)"), st);
                if (lo)
                {
                    ctx.canvas.draw_text(*lo, {x, end_y + kEditedBadgeGap},
                                         ctx.theme.palette.text_muted);
                    end_y += kEditedBadgeGap + lo->measure().h;
                }
            }
            if (float sh = owner_.previews_.stack_height(m, ctx.factory, col_w); sh > 0.0f)
            {
                end_y += kPreviewCardGapTop;
                owner_.previews_.paint_cards(m, ctx, x, end_y, col_w);
                end_y += sh;
            }
            return end_y;
        }
        case MessageRowData::Kind::Redacted:
        {
            float h = paint_wrapped_text(tk::tr("Message deleted"), ctx, x, y, col_w,
                                         ctx.theme.palette.text_muted);
            return y + h;
        }
        case MessageRowData::Kind::Utd:
        {
            // `body` already carries the cause-aware reason from the Rust
            // converter (e.g. "🔒 Unable to decrypt"). Render muted, single
            // line — same style as the redacted tombstone above.
            float h = paint_wrapped_text(m.body, ctx, x, y, col_w, ctx.theme.palette.text_muted);
            return y + h;
        }
        case MessageRowData::Kind::Image:
        {
            float max_w = std::min(col_w, kImageMaxW);
            const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
            const std::string img_key = look ? look->fetch_token() : std::string{};
            const tk::Image* img = (owner_.image_provider_ && !img_key.empty())
                                       // Sizing-only lookup: paint_inline_media's own call
                                       // (measure pass, or later in the same paint pass) is
                                       // what actually gates low-power-mode playback.
                                       ? owner_.image_provider_(img_key, /*hovered=*/true)
                                       : nullptr;
            // Prefer the event's own stable media_w/media_h over the
            // currently-decoded image's dimensions — see sticker_fit_box_'s
            // doc comment for why: the same mxc can be decoded/cached at
            // more than one size if a different MediaKind elsewhere
            // requests the same content, and sizing from a volatile decode
            // would make the box flicker as that race resolves.
            tk::Size sz = (m.media_w > 0 && m.media_h > 0)
                              ? fit_media(m.media_w, m.media_h, max_w, kImageMaxH)
                          : (img && img->width() > 0 && img->height() > 0)
                              ? fit_media(img->width(), img->height(), max_w, kImageMaxH)
                              : fit_media(m.media_w, m.media_h, max_w, kImageMaxH);
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                sz.w = std::max(sz.w, std::min(pill_min.w, max_w));
                sz.h = std::max(sz.h, std::min(pill_min.h, kImageMaxH));
            }
            tk::Rect r{x, y, sz.w, sz.h};
            paint_inline_media(m, ctx, r);
            // GIF badge for animated images (MSC4230).
            if (m.image_animated && !owner_.media_is_hidden_(m))
            {
                tk::TextStyle ts{};
                ts.role = tk::FontRole::Timestamp;
                std::shared_ptr<tk::TextLayout> lo = ctx.factory.build_text("GIF", ts);
                if (lo)
                {
                    tk::Size lsz = lo->measure();
                    constexpr float kBadgeLblPadX = 6.0f, kBadgeLblPadY = 3.0f;
                    float bx = r.x + r.w - lsz.w - kBadgeLblPadX * 2 - 4.0f;
                    float by = r.y + r.h - lsz.h - kBadgeLblPadY * 2 - 4.0f;
                    tk::Rect badge{bx, by, lsz.w + kBadgeLblPadX * 2, lsz.h + kBadgeLblPadY * 2};
                    auto paint_badge = [lo, badge](tk::Canvas& canvas)
                    {
                        canvas.fill_rounded_rect(badge, 4.0f, tk::Color{0, 0, 0, 140});
                        canvas.draw_text(*lo, {badge.x + kBadgeLblPadX, badge.y + kBadgeLblPadY},
                                         tk::Color{255, 255, 255, 230});
                    };
                    const auto* shown = m.thumbnail ? m.thumbnail.get() : m.source.get();
                    if (ctx.anim_damage && shown)
                    {
                        ctx.anim_damage->paint_decoration(tk::CacheKey::media(shown->fetch_token()),
                                                          ctx.canvas, std::move(paint_badge));
                    }
                    else
                    {
                        paint_badge(ctx.canvas);
                    }
                }
            }
            if (!m.event_id.empty())
            {
                // Prefer the ORIGINAL (sender-supplied) dimensions so
                // the viewer opens at true 1:1 of the full image, not
                // the downscaled inline thumbnail. Fall back to the
                // decoded size only when metadata is absent.
                int iw = (m.media_w > 0) ? m.media_w : (img ? img->width() : 0);
                int ih = (m.media_h > 0) ? m.media_h : (img ? img->height() : 0);
                owner_.image_geom_[m.event_id] = MessageListView::ImageHit{
                    m.event_id, m.source, m.thumbnail,      m.body,      iw,
                    ih,         r,        m.media_filename, m.media_mime};
            }
            float cursor = y + sz.h;
            if (m.has_filename_caption && !m.body.empty())
            {
                cursor += 4.0f;
                float ch =
                    paint_body_text(m, ctx, x, cursor, col_w, ctx.theme.palette.text_primary);
                cursor += ch;
                if (m.is_edited)
                {
                    tk::TextStyle st{};
                    st.role = tk::FontRole::Small;
                    st.trim = tk::TextTrim::Ellipsis;
                    st.max_width = col_w;
                    auto lo = ctx.factory.build_text(tk::tr("(edited)"), st);
                    if (lo)
                    {
                        ctx.canvas.draw_text(*lo, {x, cursor + kEditedBadgeGap},
                                             ctx.theme.palette.text_muted);
                        cursor += kEditedBadgeGap + lo->measure().h;
                    }
                }
            }
            return cursor;
        }
        case MessageRowData::Kind::Sticker:
        {
            // Width cap follows col_w; height cap is the constant kStickerSize
            // — must match measure_body_block_height exactly (see
            // sticker_fit_box_), or a hugged portrait sticker draws shorter
            // than its reserved row height and leaves blank space below.
            float max_w = std::min(col_w, kStickerSize);
            const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
            const std::string sticker_key = look ? look->fetch_token() : std::string{};
            const auto& sticker_provider = owner_.sticker_image_provider_
                                               ? owner_.sticker_image_provider_
                                               : owner_.image_provider_;
            const tk::Image* sticker_img = (sticker_provider && !sticker_key.empty())
                                               // Sizing-only lookup: paint_inline_media's own call
                                               // (below) is what actually gates low-power playback.
                                               ? sticker_provider(sticker_key, /*hovered=*/true)
                                               : nullptr;
            tk::Size sz = sticker_fit_box_(m, max_w);
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                sz.w = std::max(sz.w, std::min(pill_min.w, max_w));
                sz.h = std::max(sz.h, std::min(pill_min.h, kStickerSize));
            }
            tk::Rect r{x, y, sz.w, sz.h};
            paint_inline_media(m, ctx, r);
            if (!m.event_id.empty())
            {
                owner_.sticker_geom_[m.event_id] = MessageListView::StickerHit{
                    m.event_id, m.source, m.body, m.sticker_info_json, r};
                int iw =
                    (sticker_img && sticker_img->width() > 0) ? sticker_img->width() : m.media_w;
                int ih =
                    (sticker_img && sticker_img->height() > 0) ? sticker_img->height() : m.media_h;
                owner_.image_geom_[m.event_id] =
                    MessageListView::ImageHit{m.event_id, m.source, m.thumbnail, m.body, iw, ih, r};
            }
            return y + sz.h;
        }
        case MessageRowData::Kind::File:
        {
            float card_w = std::min(kFileCardW, col_w);
            tk::Rect r{x, y, card_w, kFileCardH};
            paint_file_card(m, ctx, r);
            if (!m.event_id.empty())
            {
                owner_.file_geom_[m.event_id] = MessageListView::FileHit{
                    m.event_id, m.file_source, m.file_name, m.file_size, r, m.media_mime};
            }
            float cursor = y + kFileCardH;
            if (m.has_filename_caption && !m.body.empty())
            {
                cursor += 4.0f;
                float ch =
                    paint_body_text(m, ctx, x, cursor, col_w, ctx.theme.palette.text_primary);
                cursor += ch;
                if (m.is_edited)
                {
                    tk::TextStyle st{};
                    st.role = tk::FontRole::Small;
                    st.trim = tk::TextTrim::Ellipsis;
                    st.max_width = col_w;
                    auto lo = ctx.factory.build_text(tk::tr("(edited)"), st);
                    if (lo)
                    {
                        ctx.canvas.draw_text(*lo, {x, cursor + kEditedBadgeGap},
                                             ctx.theme.palette.text_muted);
                        cursor += kEditedBadgeGap + lo->measure().h;
                    }
                }
            }
            return cursor;
        }
        case MessageRowData::Kind::Audio:
        {
            float card_w = std::min(kAudioCardW, col_w);
            tk::Rect r{x, y, card_w, kAudioCardH};
            paint_audio_card(m, ctx, r);
            float cursor = y + kAudioCardH;
            if (m.has_filename_caption && !m.body.empty())
            {
                cursor += 4.0f;
                float ch =
                    paint_body_text(m, ctx, x, cursor, col_w, ctx.theme.palette.text_primary);
                cursor += ch;
                if (m.is_edited)
                {
                    tk::TextStyle st{};
                    st.role = tk::FontRole::Small;
                    st.trim = tk::TextTrim::Ellipsis;
                    st.max_width = col_w;
                    auto lo = ctx.factory.build_text(tk::tr("(edited)"), st);
                    if (lo)
                    {
                        ctx.canvas.draw_text(*lo, {x, cursor + kEditedBadgeGap},
                                             ctx.theme.palette.text_muted);
                        cursor += kEditedBadgeGap + lo->measure().h;
                    }
                }
            }
            return cursor;
        }
        case MessageRowData::Kind::Voice:
        {
            float card_w = std::min(kVoiceCardW, col_w);
            tk::Rect r{x, y, card_w, kVoiceCardH};
            paint_voice_card(m, ctx, r);
            return y + kVoiceCardH;
        }
        case MessageRowData::Kind::Video:
        {
            int vw = m.media_w, vh = m.media_h;
            tk::Size sz = (vw > 0 && vh > 0)
                              ? fit_media(vw, vh, std::min(col_w, kImageMaxW), kImageMaxH)
                              : tk::Size{std::min(col_w, kImageMaxW),
                                         std::min(col_w, kImageMaxW) * 9.0f / 16.0f};
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                sz.w = std::max(sz.w, std::min({pill_min.w, col_w, kImageMaxW}));
                sz.h = std::max(sz.h, std::min(pill_min.h, kImageMaxH));
            }
            tk::Rect r{x, y, sz.w, sz.h};
            paint_video_card(m, ctx, r);
            if (!m.event_id.empty())
            {
                owner_.video_geom_[m.event_id] = MessageListView::VideoHit{m.event_id,
                                                                           m.source,
                                                                           m.thumbnail,
                                                                           m.video_mime,
                                                                           m.media_w,
                                                                           m.media_h,
                                                                           m.duration_ms,
                                                                           m.video_autoplay,
                                                                           m.video_loop,
                                                                           m.video_no_audio,
                                                                           m.video_hide_controls,
                                                                           m.video_gif,
                                                                           r,
                                                                           m.media_filename};
            }
            float cursor = y + sz.h;
            if (m.has_filename_caption && !m.body.empty())
            {
                cursor += 4.0f;
                float ch =
                    paint_body_text(m, ctx, x, cursor, col_w, ctx.theme.palette.text_primary);
                cursor += ch;
                if (m.is_edited)
                {
                    tk::TextStyle st{};
                    st.role = tk::FontRole::Small;
                    st.trim = tk::TextTrim::Ellipsis;
                    st.max_width = col_w;
                    auto lo = ctx.factory.build_text(tk::tr("(edited)"), st);
                    if (lo)
                    {
                        ctx.canvas.draw_text(*lo, {x, cursor + kEditedBadgeGap},
                                             ctx.theme.palette.text_muted);
                        cursor += kEditedBadgeGap + lo->measure().h;
                    }
                }
            }
            return cursor;
        }
        case MessageRowData::Kind::Location:
        {
            constexpr float kMapRowH = 240.0f;
            const std::uint64_t now_ms = live_now_ms();
            const std::string live_status = live_location_status_text(m, now_ms);
            const bool waiting = !live_location_has_map(m);
            float bottom = y;
            if (!waiting)
            {
                tk::Rect map_rect{x, y, std::min(col_w, kImageMaxW), kMapRowH};
                paint_location_map(m, ctx, map_rect);
                bottom = y + kMapRowH;
                if (!live_status.empty())
                {
                    bottom += kMsgListPadY;
                }
            }
            if (!live_status.empty())
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Small;
                st.max_width = col_w;
                if (auto lo = ctx.factory.build_text(live_status, st))
                {
                    ctx.canvas.draw_text(*lo, {x, bottom}, ctx.theme.palette.text_muted);
                    bottom += lo->measure().h;
                }
            }
            return waiting ? bottom : (live_status.empty() ? y + kMapRowH : bottom);
        }
        case MessageRowData::Kind::Poll:
            return owner_.polls_.paint(m, ctx, x, y, col_w, owner_.poll_interactive_(m),
                                       owner_.poll_end_shown_(m));
        case MessageRowData::Kind::Gallery:
        {
            float max_w = std::min(col_w, kImageMaxW);
            int n = static_cast<int>(m.gallery_painted_count());
            int cols = std::max(1, static_cast<int>((max_w + kGalleryCellSpacing) /
                                                    (kGalleryCellSize + kGalleryCellSpacing)));
            cols = std::min(cols, std::max(n, 1));
            int rows = (n + cols - 1) / cols;
            rows = std::max(rows, 1);
            float grid_w = static_cast<float>(cols) * kGalleryCellSize +
                           static_cast<float>(std::max(0, cols - 1)) * kGalleryCellSpacing;
            float grid_h = static_cast<float>(rows) * kGalleryCellSize +
                           static_cast<float>(std::max(0, rows - 1)) * kGalleryCellSpacing;

            float cursor;
            if (owner_.media_is_hidden_(m))
            {
                tk::Size pill_min = hidden_media_pill_size(ctx.factory, m.kind);
                grid_h = std::max(grid_h, std::min(pill_min.h, kImageMaxH));
                tk::Rect r{x, y, std::max(grid_w, std::min(pill_min.w, max_w)), grid_h};
                paint_hidden_media_placeholder(m, ctx, r);
                if (!m.event_id.empty())
                {
                    // Recorded as item 0 so a click on the placeholder reveals.
                    owner_.gallery_item_geom_[m.event_id + "#0"] = MessageListView::GalleryItemHit{
                        m.event_id,
                        0,
                        n > 0 ? m.gallery_items[0].kind : MessageRowData::GalleryItemRow::Kind::Image,
                        nullptr,
                        nullptr,
                        0,
                        r};
                }
                cursor = y + r.h;
            }
            else
            {
                for (int i = 0; i < n; ++i)
                {
                    int row_i = i / cols;
                    int col_i = i % cols;
                    float cx =
                        x + static_cast<float>(col_i) * (kGalleryCellSize + kGalleryCellSpacing);
                    float cy =
                        y + static_cast<float>(row_i) * (kGalleryCellSize + kGalleryCellSpacing);
                    tk::Rect cell{cx, cy, kGalleryCellSize, kGalleryCellSize};
                    paint_gallery_cell(m, ctx, cell, static_cast<std::size_t>(i));
                }
                cursor = y + grid_h;
            }
            if (!m.body.empty())
            {
                cursor += 4.0f;
                float ch =
                    paint_body_text(m, ctx, x, cursor, col_w, ctx.theme.palette.text_primary);
                cursor += ch;
            }
            return cursor;
        }
        // Virtual items are handled before this function is called.
        case MessageRowData::Kind::DaySeparator:
        case MessageRowData::Kind::ReadMarker:
        case MessageRowData::Kind::TimelineStart:
        case MessageRowData::Kind::PinnedEvent:
        case MessageRowData::Kind::CallNotification:
        case MessageRowData::Kind::Membership:
        case MessageRowData::Kind::RoomName:
        case MessageRowData::Kind::RoomTombstone:
        case MessageRowData::Kind::DevUnhandled:
        case MessageRowData::Kind::StateEvent:
        case MessageRowData::Kind::RoomTopic:
            break;
        }
        return y;
    }

    // ── Forward attribution (MSC4553) ───────────────────────────────────
    // "Forwarded from Alice" (display name, else mxid), or the nameless form
    // when the forward carried no sender. Always about the *original* author,
    // never the forwarder.
    static std::string forward_label_(const MessageRowData& m)
    {
        const std::string& who = m.forwarded_author();
        return who.empty() ? tk::tr("Forwarded message")
                           : tk::trf(tk::tr("Forwarded from {0}"), {who});
    }

    // Classic/Bubble line: glyph + one muted Small label, ellipsized to
    // `col_w`. A negative `col_w` asks for the unconstrained label.
    static std::unique_ptr<tk::TextLayout> forward_layout_(const MessageRowData& m,
                                                           tk::CanvasFactory& f, float col_w)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width =
            col_w < 0.0f ? -1.0f : std::max(0.0f, col_w - kForwardIconPx - kForwardIconGap);
        return f.build_text(forward_label_(m), st);
    }

    // Height of the line plus the gap that follows it.
    static float forward_line_height_(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w)
    {
        auto lo = forward_layout_(m, ctx.factory, col_w);
        return std::max(lo ? lo->measure().h : 0.0f, kForwardIconPx) + kForwardGapAfter;
    }

    // Width the line wants when it has all the room it needs (bubble hugging).
    static float forward_natural_width_(const MessageRowData& m, tk::LayoutCtx& ctx, float w)
    {
        if (!m.forwarded)
        {
            return 0.0f;
        }
        auto lo = forward_layout_(m, ctx.factory, -1.0f);
        return std::min(w, kForwardIconPx + kForwardIconGap + (lo ? lo->measure().w : 0.0f));
    }

    // Registers the clickable rect of a forwarded row's attribution when the
    // forward names its origin (on_forward_origin_clicked jumps there).
    void record_forward_geom_(const MessageRowData& m, tk::Rect r) const
    {
        if (m.has_forward_link() && owner_.on_forward_origin_clicked)
        {
            owner_.forward_line_geom_[m.event_id] = r;
        }
    }

    // Paints the line at (x, y); returns the y directly below it, gap included.
    float paint_forward_line_(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                              float col_w) const
    {
        if (!m.forwarded)
        {
            return y;
        }
        auto lo = forward_layout_(m, ctx.factory, col_w);
        const float text_h = lo ? lo->measure().h : 0.0f;
        const float text_w = lo ? lo->measure().w : 0.0f;
        const float h = std::max(text_h, kForwardIconPx);
        const tk::Color col = ctx.theme.palette.text_muted;
        ic_forward_.draw(ctx.canvas, ctx.factory, kForwardSvg,
                         {x, y + (h - kForwardIconPx) * 0.5f, kForwardIconPx, kForwardIconPx},
                         kForwardIconPx, col);
        if (lo)
        {
            ctx.canvas.draw_text(
                *lo, {x + kForwardIconPx + kForwardIconGap, y + (h - text_h) * 0.5f}, col);
        }
        record_forward_geom_(m,
                             {x, y, std::min(col_w, kForwardIconPx + kForwardIconGap + text_w), h});
        return y + h + kForwardGapAfter;
    }

    // IRC: a plain dim scrollback line ("-> Forwarded from Alice") in the
    // monospace body face, wrapped flush-left like the reply context line.
    static std::string irc_forward_text_(const MessageRowData& m)
    {
        return "-> " + forward_label_(m);
    }

    float irc_forward_height_(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w) const
    {
        auto lo = ctx.factory.build_text(irc_forward_text_(m), body_style(col_w));
        return (lo ? lo->measure().h : 0.0f) + msgirc::kIrcPrefixGap;
    }

    float paint_irc_forward_(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                             float col_w) const
    {
        auto lo = ctx.factory.build_text(irc_forward_text_(m), body_style(col_w));
        const float h = lo ? lo->measure().h : 0.0f;
        if (lo)
        {
            ctx.canvas.draw_text(*lo, {x, y}, ctx.theme.palette.text_muted);
        }
        record_forward_geom_(m, {x, y, lo ? std::min(col_w, lo->measure().w) : col_w, h});
        return y + h + msgirc::kIrcPrefixGap;
    }

    // ── Bot command line (MSC4391) ──────────────────────────────────────
    static std::string bot_command_label_(const MessageRowData& m)
    {
        return tk::trf(tk::tr("Bot command: {0}"), {m.bot_command_display});
    }

    static std::unique_ptr<tk::TextLayout> bot_command_layout_(const MessageRowData& m,
                                                               tk::CanvasFactory& f, float col_w)
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.trim = tk::TextTrim::Ellipsis;
        st.max_width =
            col_w < 0.0f ? -1.0f : std::max(0.0f, col_w - kBotCommandIconPx - kBotCommandIconGap);
        return f.build_text(bot_command_label_(m), st);
    }

    static float bot_command_line_height_(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w)
    {
        auto lo = bot_command_layout_(m, ctx.factory, col_w);
        return std::max(lo ? lo->measure().h : 0.0f, kBotCommandIconPx) + kBotCommandGapAfter;
    }

    static float bot_command_natural_width_(const MessageRowData& m, tk::LayoutCtx& ctx, float w)
    {
        auto lo = bot_command_layout_(m, ctx.factory, -1.0f);
        return std::min(w, kBotCommandIconPx + kBotCommandIconGap + (lo ? lo->measure().w : 0.0f));
    }

    float paint_bot_command_line_(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                                  float col_w) const
    {
        auto lo = bot_command_layout_(m, ctx.factory, col_w);
        const float text_h = lo ? lo->measure().h : 0.0f;
        const float h = std::max(text_h, kBotCommandIconPx);
        const tk::Color col = ctx.theme.palette.text_muted;
        ic_bot_command_.draw(
            ctx.canvas, ctx.factory, kTerminalSvg,
            {x, y + (h - kBotCommandIconPx) * 0.5f, kBotCommandIconPx, kBotCommandIconPx},
            kBotCommandIconPx, col);
        if (lo)
        {
            ctx.canvas.draw_text(
                *lo, {x + kBotCommandIconPx + kBotCommandIconGap, y + (h - text_h) * 0.5f}, col);
        }
        return y + h + kBotCommandGapAfter;
    }

    // IRC: a plain dim scrollback line ("-> Bot command: /ban ...").
    float irc_bot_command_height_(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w) const
    {
        auto lo = ctx.factory.build_text("-> " + bot_command_label_(m), body_style(col_w));
        return (lo ? lo->measure().h : 0.0f) + msgirc::kIrcPrefixGap;
    }

    float paint_irc_bot_command_(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                                 float col_w) const
    {
        auto lo = ctx.factory.build_text("-> " + bot_command_label_(m), body_style(col_w));
        const float h = lo ? lo->measure().h : 0.0f;
        if (lo)
        {
            ctx.canvas.draw_text(*lo, {x, y}, ctx.theme.palette.text_muted);
        }
        return y + h + msgirc::kIrcPrefixGap;
    }

    // Paint the reply quote block (left accent stripe + sender + snippet/image).
    // Returns the y-coordinate directly below the block.
    float paint_quote_block(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                            float col_w) const
    {
        const float block_h = m.has_reply_image() ? kQuoteImageBlockH : kQuoteBlockH;
        tk::Rect card{x, y, col_w, block_h};

        // Record world-coord rect so on_pointer_down can hit-test it.
        if (owner_.reply_jump_available_(m))
        {
            owner_.quote_block_geom_[m.event_id] = card;
        }

        // Background + border
        ctx.canvas.fill_rounded_rect(card, 4.0f, ctx.theme.palette.subtle_hover);
        ctx.canvas.stroke_rounded_rect(card, 4.0f, ctx.theme.palette.border, 1.0f);

        // Left accent stripe (3 px, full height of the card, rounded left edge)
        tk::Rect stripe{x, y, kQuoteAccentW, block_h};
        ctx.canvas.fill_rounded_rect(stripe, 4.0f, ctx.theme.palette.accent);

        // Text column starts to the right of the stripe + gap
        float tx = x + kQuoteAccentW + kQuotePadX;
        float tw = std::max(0.0f, col_w - kQuoteAccentW - kQuotePadX * 2);

        const bool unresolved = m.in_reply_to_sender_name.empty();

        if (m.has_reply_image())
        {
            // Image reply: sender name at the top, image thumbnail below.
            constexpr float kPadT = 8.0f;
            constexpr float kGap = 4.0f;
            constexpr float kPadB = 6.0f;

            const std::string sname = unresolved ? std::string{} : m.in_reply_to_sender_name;
            tk::TextStyle name_st{};
            name_st.role = tk::FontRole::UiSemibold;
            name_st.trim = tk::TextTrim::Ellipsis;
            name_st.max_width = tw;
            auto name_lo = sname.empty() ? nullptr : ctx.factory.build_text(sname, name_st);

            float name_h = name_lo ? name_lo->measure().h : 0.0f;
            if (name_lo)
            {
                ctx.canvas.draw_text(*name_lo, {tx, y + kPadT}, ctx.theme.palette.text_secondary);
            }

            float img_y = y + kPadT + name_h + kGap;
            float img_h = std::max(0.0f, (y + block_h) - img_y - kPadB);
            tk::Rect img_rect{tx, img_y, tw, img_h};

            const auto* look = m.in_reply_to_image_source.get();
            const std::string fetch_key = look ? look->fetch_token() : std::string{};
            const tk::Image* img = nullptr;
            // MSC4278: a quote must not show what its original hides.
            const auto* quoted = owner_.row_for_event_id(m.in_reply_to_id);
            const bool quote_hidden =
                owner_.media_hidden_ &&
                owner_.media_hidden_(m.in_reply_to_id, quoted && quoted->is_own);
            if (owner_.image_provider_ && !fetch_key.empty() && !quote_hidden)
            {
                // Reply-quote thumbnail: no hover surface, always play.
                img = owner_.image_provider_(fetch_key, /*hovered=*/true);
            }

            if (img)
            {
                float iw = static_cast<float>(img->width());
                float ih = static_cast<float>(img->height());
                float s =
                    (iw > 0.0f && ih > 0.0f) ? std::min(img_rect.w / iw, img_rect.h / ih) : 1.0f;
                float dw = iw * s;
                float dh = ih * s;
                tk::Rect fit{img_rect.x, img_rect.y + (img_rect.h - dh) * 0.5f, dw, dh};
                tk::ClipScope clip(ctx.canvas, img_rect, 4.0f);
                ctx.canvas.draw_image(*img, fit);
            }
            else
            {
                ctx.canvas.fill_rounded_rect(img_rect, 4.0f, ctx.theme.palette.chrome_bg);
                ctx.canvas.stroke_rounded_rect(img_rect, 4.0f, ctx.theme.palette.border, 1.0f);
            }
        }
        else
        {
            // Text reply: vertically centre sender name + body snippet.
            // When the replied-to event isn't in the local timeline cache the
            // SDK sends empty sender_name + body — fall back to a single muted
            // placeholder line instead of showing the raw event id.
            const std::string sname = unresolved ? std::string{} : m.in_reply_to_sender_name;
            const std::string sbody =
                unresolved ? tk::tr("Original message unavailable") : m.in_reply_to_body;

            tk::TextStyle name_st{};
            name_st.role = tk::FontRole::UiSemibold;
            name_st.trim = tk::TextTrim::Ellipsis;
            name_st.max_width = tw;
            auto name_lo = sname.empty() ? nullptr : ctx.factory.build_text(sname, name_st);

            tk::TextStyle body_st{};
            body_st.role = tk::FontRole::Body;
            body_st.trim = tk::TextTrim::Ellipsis;
            body_st.max_width = tw;
            // Render inline formatting (bold/italic/code/links/…) from the
            // replied-to message's HTML when it had one; the card is a single
            // fixed-height line, so flatten any hard breaks to spaces first.
            std::unique_ptr<tk::TextLayout> body_lo;
            std::vector<tk::TextSpan> spans;
            const bool dark = ctx.theme.mode == tk::ThemeMode::Dark;
            if (!unresolved && !m.in_reply_to_formatted_body.empty())
            {
                spans = html_to_spans(m.in_reply_to_formatted_body, dark);
                relabel_mention_pills(spans, owner_.mention_name_provider_,
                                      owner_.mention_room_name_provider_);
                if (ctx.theme.high_contrast)
                {
                    flatten_span_colours(spans);
                }
                // The quote never reveals a spoiler.
                merge_spoiler_runs(spans);
                for (auto& sp : spans)
                {
                    if (sp.spoiler)
                    {
                        sp.text = sp.spoiler_reason.empty()
                                      ? tk::tr("[Spoiler]")
                                      : tk::trf(tk::tr("[Spoiler: {0}]"), {sp.spoiler_reason});
                        sp.bold = true;
                        sp.italic = false;
                        sp.strikethrough = false;
                        sp.url = {};
                    }
                    for (char& ch : sp.text)
                    {
                        if (ch == '\n' || ch == '\r')
                        {
                            ch = ' ';
                        }
                    }
                }
                // Reserve inline object boxes for mention pills the same way
                // prepare_spans() does for the main body — otherwise the
                // classified is_image spans keep empty text, no box gets
                // reserved by the layout, and paint_span_images() below has
                // nowhere to draw the pill bitmap.
                substitute_image_placeholders(spans);
                body_lo = ctx.factory.build_rich_text(spans, body_st);
            }
            if (!body_lo && !sbody.empty())
            {
                // Plain-text reply target (no formatted_body): still
                // pill-ify a literal "@room", matching the main body's
                // plain-text fallback (see split_room_mentions's doc
                // comment / assemble_emote_spans_()).
                tk::TextSpan whole;
                whole.text = sbody;
                spans = split_room_mentions({std::move(whole)}, dark);
                substitute_image_placeholders(spans);
                body_lo = ctx.factory.build_rich_text(spans, body_st);
                if (!body_lo)
                {
                    body_lo = ctx.factory.build_text(sbody, body_st);
                }
            }

            constexpr float kLineGap = 2.0f;
            float name_h = name_lo ? name_lo->measure().h : 0.0f;
            float body_h = body_lo ? body_lo->measure().h : 0.0f;
            float total_h = name_h + (body_h > 0.0f ? kLineGap + body_h : 0.0f);
            float text_y = y + (block_h - total_h) * 0.5f;

            if (name_lo)
            {
                ctx.canvas.draw_text(*name_lo, {tx, text_y}, ctx.theme.palette.text_secondary);
            }
            if (body_lo)
            {
                ctx.canvas.draw_text(*body_lo, {tx, text_y + name_h + kLineGap},
                                     ctx.theme.palette.text_muted);
                paint_span_images(spans, *body_lo, ctx, tx, text_y + name_h + kLineGap, tx + tw);
            }
        }

        return y + block_h;
    }

    // ── IRC layout: reply context line ──────────────────────────────────
    // Instead of the quote card, the IRC renderer shows the replied-to
    // message as a plain dim line above the reply (mIRC scrollback style):
    //   <alice> the original message, wrapped flush-left
    //   [14:23] <bob> the reply

    // "<nick> body" for the context line, or the muted fallback when the
    // replied-to event isn't in the local timeline cache.
    static std::string irc_quote_text_(const MessageRowData& m)
    {
        if (m.in_reply_to_sender_name.empty())
        {
            return tk::tr("Original message unavailable");
        }
        // in_reply_to_body is already newline-flattened by the row builder;
        // it also carries the SDK's "(image)" / "(file)" / … sentinels for
        // non-text originals, so no media special-casing is needed here.
        return "<" + m.in_reply_to_sender_name + "> " + m.in_reply_to_body;
    }

    // Wrapped monospace height of the context line + its trailing gap.
    float irc_quote_height_(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w) const
    {
        auto lo = ctx.factory.build_text(irc_quote_text_(m), body_style(col_w));
        return (lo ? lo->measure().h : 0.0f) + msgirc::kIrcPrefixGap;
    }

    // Paints the context line at (x, y); returns the y directly below it
    // (including the trailing kIrcPrefixGap). Registers the block's world
    // rect so the existing quote:// hover-cursor and press_quote_ jump hit
    // tests work unchanged.
    float paint_irc_quote_(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                           float col_w) const
    {
        auto lo = ctx.factory.build_text(irc_quote_text_(m), body_style(col_w));
        const float h = lo ? lo->measure().h : 0.0f;
        if (lo)
        {
            ctx.canvas.draw_text(*lo, {x, y}, ctx.theme.palette.text_secondary);
        }
        if (owner_.reply_jump_available_(m))
        {
            owner_.quote_block_geom_[m.event_id] = tk::Rect{x, y, col_w, h};
        }
        return y + h + msgirc::kIrcPrefixGap;
    }

    tk::TextStyle body_style(float w, bool emoji_only = false) const
    {
        tk::TextStyle s{};
        s.role = emoji_only ? tk::FontRole::BigEmoji : tk::FontRole::Body;
        s.wrap = true;
        s.max_width = w;
        // The IRC renderer renders every body path (flat / rich / sections /
        // tables / emote) in the platform monospace face. on_display_prefs_
        // changed() clears link_cache_ on the switch, so nothing leaks.
        s.monospace = row_renderer_ && row_renderer_->monospace_body();
        return s;
    }

    float measure_text_height(const std::string& text, tk::LayoutCtx& ctx, float w,
                              bool emoji_only = false) const
    {
        if (text.empty())
        {
            return 0;
        }
        auto layout = ctx.factory.build_text(text, body_style(w, emoji_only));
        return layout ? layout->measure().h : 0;
    }

    static bool has_spoilers(const MessageRowData& m)
    {
        return m.formatted_body.find("data-mx-spoiler") != std::string::npos;
    }

    // No link, pill or picture survives from a hidden run.
    static void conceal_span(tk::TextSpan& sp)
    {
        sp.url = {};
        sp.is_image = false;
        sp.image_mxc = {};
        sp.image_alt = {};
        sp.is_mention = false;
        sp.pill_kind = tk::PillKind::Generic;
        sp.has_background = false;
        sp.has_color = false;
    }

    // Pre-process spans for rendering: when unrevealed, replace hidden spoiler
    // text with a bold label so the content is hidden but the span is visible.
    std::vector<tk::TextSpan> prepare_spans(const MessageRowData& m, bool revealed, bool dark) const
    {
        auto spans = html_to_spans(m.formatted_body, dark);
        relabel_mention_pills(spans, owner_.mention_name_provider_,
                              owner_.mention_room_name_provider_);
        if (hc_)
        {
            flatten_span_colours(spans);
        }
        if (!revealed)
        {
            merge_spoiler_runs(spans);
            for (auto& sp : spans)
            {
                if (!sp.spoiler)
                {
                    continue;
                }
                sp.text = sp.spoiler_reason.empty()
                              ? tk::tr("[Spoiler]")
                              : tk::trf(tk::tr("[Spoiler: {0}]"), {sp.spoiler_reason});
                sp.bold = true;
                sp.italic = false;
                sp.strikethrough = false;
                conceal_span(sp);
            }
        }
        substitute_image_placeholders(spans);
        // Segment each span into emoji/text sub-spans for InlineEmoji sizing.
        std::vector<tk::TextSpan> segmented;
        segmented.reserve(spans.size());
        for (const auto& sp : spans)
        {
            for (auto& sub : segment_emoji_runs(sp))
            {
                segmented.push_back(std::move(sub));
            }
        }
        return segmented;
    }

    // html_spans.cpp leaves an is_image span's text empty (it carries no
    // text content of its own — only image_mxc/image_alt). Give it exactly
    // one U+FFFC OBJECT REPLACEMENT CHARACTER — the standard Unicode
    // convention for "one code unit stands in for an embedded object" (this
    // codebase already uses it the same way for RichEdit's embedded OLE
    // objects) — as a carrier code unit for each backend's native inline-
    // object mechanism (IDWriteInlineObject / PangoAttrShape /
    // QTextObjectInterface / CTRunDelegate) to attach to in build_rich_text.
    // That mechanism reserves an app-defined box and never considers any
    // font's fallback glyph for the range, so nothing is ever drawn there
    // by the normal text pass — paint_span_images draws the resolved bitmap
    // into the same box afterward. This must run before
    // apply_emoji_segmentation()/segment_emoji_runs(): U+FFFC isn't
    // classified as an emoji codepoint, so segment_emoji_runs' early-return
    // path leaves the span otherwise untouched, which is what we want here
    // (sizing comes from the inline object's metrics, not FontRole::
    // InlineEmoji's font-size bump).
    static void substitute_image_placeholders(std::vector<tk::TextSpan>& spans)
    {
        // Before the carriers are filled in, so text cannot supply one.
        neutralize_literal_carriers(spans);
        for (auto& sp : spans)
        {
            if (sp.is_image && sp.text.empty())
            {
                sp.text = "\xEF\xBF\xBC"; // U+FFFC OBJECT REPLACEMENT CHARACTER
            }
        }
    }

    std::vector<BodyBlock> prepare_blocks(const MessageRowData& m, bool revealed, bool dark) const
    {
        auto blocks = html_to_blocks(m.formatted_body, dark);
        if (hc_)
        {
            flatten_block_colours(blocks);
        }
        auto prep_spans = [&](std::vector<tk::TextSpan>& spans)
        {
            relabel_mention_pills(spans, owner_.mention_name_provider_,
                                  owner_.mention_room_name_provider_);
            if (!revealed)
            {
                for (auto& sp : spans)
                {
                    if (!sp.spoiler)
                    {
                        continue;
                    }
                    sp.text = sp.spoiler_reason.empty()
                                  ? tk::tr("[Spoiler]")
                                  : tk::trf(tk::tr("[Spoiler: {0}]"), {sp.spoiler_reason});
                    sp.bold = true;
                    sp.italic = false;
                    sp.strikethrough = false;
                    conceal_span(sp);
                }
            }
            substitute_image_placeholders(spans);
            apply_emoji_segmentation(spans);
        };
        for (auto& block : blocks)
        {
            if (block.kind == BodyBlock::Kind::Table)
            {
                for (auto& row : block.table.rows)
                {
                    for (auto& c : row)
                    {
                        prep_spans(c.spans);
                    }
                }
            }
            else
            {
                prep_spans(block.spans);
            }
        }
        return blocks;
    }

    // Build italic TextSpan vector for an m.emote row:
    // "* SenderName body_text": assemble an m.emote row from a `prefix` and
    // the message body, applying one italic / colour choice uniformly. The
    // prefix + style decisions belong to the renderer (MessageRowRenderer::
    // emote_spans); this is the layout-agnostic span assembly.
    std::vector<tk::TextSpan> assemble_emote_spans_(const MessageRowData& m, bool revealed,
                                                    bool dark, std::string prefix, bool italic,
                                                    bool force_color, tk::Color color) const
    {
        const auto tint = [&](tk::TextSpan& s)
        {
            s.italic = italic;
            if (force_color && !s.has_color)
            {
                s.has_color = true;
                s.color = color;
            }
        };
        std::vector<tk::TextSpan> result;
        tk::TextSpan pfx;
        pfx.text = std::move(prefix);
        if (!m.formatted_body.empty())
        {
            auto body = prepare_spans(m, revealed, dark);
            tint(pfx);
            result.push_back(std::move(pfx));
            for (auto& s : body)
            {
                tint(s);
                result.push_back(std::move(s));
            }
        }
        else
        {
            tint(pfx);
            result.push_back(std::move(pfx));
            // A plain m.text @room mention (no formatted_body) still needs
            // to pill-ify, same as the formatted_body branch above.
            tk::TextSpan body_sp;
            body_sp.text = m.body.empty() ? tk::tr("(empty message)") : m.body;
            auto mentioned = split_room_mentions({std::move(body_sp)}, dark);
            substitute_image_placeholders(mentioned);
            for (auto& s : mentioned)
            {
                tint(s);
                result.push_back(std::move(s));
            }
        }
        if (hc_)
        {
            flatten_span_colours(result);
        }
        return result;
    }

    // Hash the inputs that determine a body's shaped text (so an edit or a
    // formatting change invalidates the cached layout).
    std::size_t hash_body(const MessageRowData& m) const
    {
        std::size_t key = m.body_hash();
        // When the renderer bakes a line prefix ("[HH:MM] <nick> ") into the
        // shaped body, that prefix text is part of what was shaped.
        const std::string pfx = row_renderer_ ? row_renderer_->body_prefix_key(m) : std::string{};
        if (!pfx.empty())
        {
            key = tk::hash_combine(key, std::hash<std::string>{}(pfx));
        }
        // Expanding / collapsing a long code block re-lays out that message.
        if (const std::size_t cs = owner_.code_blocks_.state_hash(m.event_id))
        {
            key = tk::hash_combine(key, cs);
        }
        return key;
    }

    // Build-or-reuse the shaped body layout for a message. Both the measure
    // and paint paths funnel through here so a body is shaped at most once per
    // (content, width, theme, spoiler) state and shared across repaints. The
    // returned entry is owned by link_cache_ (also used for link/selection
    // hit-testing); callers must not move its layout out.
    //
    // The cache (validity-key check, LRU bump + eviction, max size) lives in
    // LinkLayoutCache; this method supplies the build pipeline as the builder
    // callback so the span machinery stays on the view.
    // Compute the x-indentation for a block section.
    static float section_x_offset(const BodyBlock& b)
    {
        switch (b.kind)
        {
        case BodyBlock::Kind::Blockquote:
            return static_cast<float>(b.level) * kBlockquoteIndent;
        case BodyBlock::Kind::UnorderedItem:
        case BodyBlock::Kind::OrderedItem:
            return static_cast<float>(b.level) * kListIndent;
        case BodyBlock::Kind::Table: // grid uses the full body width
        default:
            return 0.0f;
        }
    }

    LinkLayout& body_layout_for(const MessageRowData& m, tk::CanvasFactory& f, float w, bool dark,
                                bool revealed) const
    {
        LinkLayoutCache::Key key{w, dark, revealed, hash_body(m)};
        return owner_.link_cache_.get_or_build(
            m.event_id, key,
            [&](LinkLayout& slot)
            {
                bool eo = is_emoji_only(m.body);
                slot.layout.reset();
                slot.spans.clear();
                slot.plain.clear();
                slot.sections.clear();
                slot.natural_w = -1.0f;
                slot.emoji_only = eo;

                if (!m.formatted_body.empty())
                {
                    auto blocks = prepare_blocks(m, revealed, dark);

                    // Use block-section path when there is real block structure
                    // (more than a single Paragraph, or a non-Paragraph block).
                    bool has_structure = false;
                    if (blocks.size() > 1)
                    {
                        has_structure = true;
                    }
                    else if (blocks.size() == 1 && blocks[0].kind != BodyBlock::Kind::Paragraph)
                    {
                        has_structure = true;
                    }
                    // A collapsible code block needs its own section (for the
                    // clip and the button), even in a code-only message. Whether
                    // it is long depends on wrapping, so shape it at body width.
                    if (!has_structure && blocks.size() == 1 &&
                        is_code_block_spans(blocks[0].spans))
                    {
                        auto probe = f.build_rich_text(blocks[0].spans, body_style(w));
                        if (probe && code_collapse_clip_h(blocks[0].spans, *probe) > 0.0f)
                        {
                            has_structure = true;
                        }
                    }

                    // m.body's plain-text fallback can't see MSC2545 custom
                    // emoticons (they're TextSpan::is_image leaves in the
                    // parsed formatted-body spans, not emoji codepoints), so
                    // a single-paragraph body made up solely of custom and/or
                    // native emoji needs a second, span-level check here to
                    // also qualify for BigEmoji sizing.
                    if (!eo && !has_structure && blocks.size() == 1)
                    {
                        eo = tk::is_emoji_only_spans(blocks[0].spans);
                    }
                    slot.emoji_only = eo;

                    if (has_structure)
                    {
                        float y_off = 0.0f;
                        std::string plain_all;
                        int code_idx = 0;
                        for (auto& b : blocks)
                        {
                            if (b.kind == BodyBlock::Kind::Rule)
                            {
                                SectionLayout sec;
                                sec.kind = b.kind;
                                sec.y_offset = y_off;
                                sec.height = 2.0f * kRulePad + 1.0f;
                                y_off += sec.height + kSectionGap;
                                plain_all += "---\n";
                                slot.sections.push_back(std::move(sec));
                                continue;
                            }
                            if (b.kind == BodyBlock::Kind::Table)
                            {
                                TableGrid tg = compute_table_layout(b.table, w, f, body_style(w));
                                if (tg.cells.empty())
                                {
                                    continue;
                                }
                                SectionLayout sec;
                                sec.kind = b.kind;
                                sec.x_offset = 0.0f;
                                sec.y_offset = y_off;
                                sec.header_rows = tg.header_rows;
                                sec.cells = std::move(tg.cells);
                                sec.col_x = std::move(tg.col_x);
                                sec.col_w = std::move(tg.col_w);
                                sec.row_y = std::move(tg.row_y);
                                sec.row_h = std::move(tg.row_h);
                                sec.height = tg.size.h;
                                y_off += sec.height + kSectionGap;
                                plain_all += table_to_gfm(b.table);
                                slot.sections.push_back(std::move(sec));
                                continue;
                            }

                            float xo = section_x_offset(b);
                            float avw = std::max(1.0f, w - xo);
                            SectionLayout sec;
                            sec.kind = b.kind;
                            sec.level = b.level;
                            sec.index = b.index;
                            sec.x_offset = xo;
                            sec.y_offset = y_off;
                            sec.spans = b.spans;
                            // An empty list item (`<li></li>`, MSC4313) has no
                            // spans; shape a lone space so it still gets one
                            // line of height and its number/bullet is drawn.
                            // sec.spans stays empty so plain offsets are
                            // unaffected.
                            if (b.spans.empty())
                            {
                                tk::TextSpan blank;
                                blank.text = " ";
                                sec.layout = f.build_rich_text({&blank, 1}, body_style(avw));
                            }
                            else
                            {
                                sec.layout = f.build_rich_text(b.spans, body_style(avw));
                            }
                            if (!sec.layout)
                            {
                                continue;
                            }
                            float sh = sec.layout->measure().h;
                            // h1/h2 need extra room for the horizontal rule.
                            if (b.kind == BodyBlock::Kind::Heading && b.level <= 2)
                            {
                                sh += kHeadingRuleGap + 1.0f;
                            }
                            if (is_code_block_spans(b.spans))
                            {
                                const int cidx = code_idx++;
                                const float clip = code_collapse_clip_h(b.spans, *sec.layout);
                                if (clip > 0.0f && clip < sh - 1.0f)
                                {
                                    sec.code_block = cidx;
                                    sec.collapsed =
                                        !owner_.code_blocks_.is_expanded(m.event_id, cidx);
                                    sec.clip_h = clip;
                                    tk::TextStyle ts{};
                                    ts.role = tk::FontRole::UiSemibold;
                                    auto lbl = f.build_text(
                                        sec.collapsed ? tk::tr("Expand") : tk::tr("Collapse"), ts);
                                    const tk::Size ls = lbl ? lbl->measure() : tk::Size{40, 14};
                                    const float vis = sec.collapsed ? clip : sh;
                                    const float bw = ls.w + 2.0f * kCodeTogglePadX;
                                    sec.toggle_btn = {std::max(0.0f, (avw - bw) * 0.5f),
                                                      vis + kCodePanelPad + kCodeToggleGap, bw,
                                                      ls.h + 2.0f * kCodeTogglePadY};
                                    sh = sec.toggle_btn.y + sec.toggle_btn.h;
                                }
                            }
                            sec.height = sh;
                            y_off += sh + kSectionGap;

                            // Plain text for clipboard — annotate structure.
                            switch (b.kind)
                            {
                            case BodyBlock::Kind::UnorderedItem:
                                plain_all += "• ";
                                break;
                            case BodyBlock::Kind::OrderedItem:
                                plain_all += std::to_string(b.index) + ". ";
                                break;
                            case BodyBlock::Kind::Blockquote:
                                plain_all +=
                                    std::string(static_cast<std::size_t>(b.level), '>') + " ";
                                break;
                            default:
                                break;
                            }
                            sec.plain_base = static_cast<int>(plain_all.size());
                            plain_all += spans_to_plain(b.spans);
                            plain_all += '\n';
                            slot.sections.push_back(std::move(sec));
                        }
                        if (!slot.sections.empty())
                        {
                            slot.plain = std::move(plain_all);
                            // Leave slot.layout null; sections path is active.
                            return;
                        }
                    }

                    // Fallback: single-block or empty — use flat span path.
                    if (!blocks.empty())
                    {
                        auto& b = blocks.front();
                        if (!b.spans.empty())
                        {
                            slot.layout = f.build_rich_text(b.spans, body_style(w, eo));
                            if (slot.layout)
                            {
                                slot.plain = spans_to_plain(b.spans);
                                slot.spans = std::move(b.spans);
                            }
                        }
                    }
                }
                // Plain text: autolink bare URLs so they render as rich text.
                if (!slot.layout && slot.sections.empty() && !eo && !m.body.empty())
                {
                    auto link_spans = autolink_plain_to_spans(m.body);
                    if (!link_spans.empty())
                    {
                        // A plain m.text @room mention (no formatted_body)
                        // still needs to pill-ify — see split_room_mentions's
                        // doc comment.
                        link_spans = split_room_mentions(std::move(link_spans), dark);
                        link_spans = pillify_matrix_links(std::move(link_spans), dark);
                        relabel_mention_pills(link_spans, owner_.mention_name_provider_,
                                              owner_.mention_room_name_provider_);
                        substitute_image_placeholders(link_spans);
                        apply_emoji_segmentation(link_spans);
                        slot.layout = f.build_rich_text(link_spans, body_style(w, eo));
                        if (slot.layout)
                        {
                            slot.plain = m.body;
                            slot.spans = std::move(link_spans);
                        }
                    }
                }
                // Plain text with no URLs: try emoji-segmented rich text so
                // inline emoji render at InlineEmoji size, then fall back to
                // the plain flat layout (e.g. for emoji-only messages already
                // handled by BigEmoji, or when segmentation finds no emoji).
                if (!slot.layout && slot.sections.empty())
                {
                    std::string plain_text = m.body.empty() ? tk::tr("(empty message)") : m.body;
                    if (!eo && !plain_text.empty())
                    {
                        tk::TextSpan whole;
                        whole.text = plain_text;
                        // A plain m.text @room mention (no formatted_body,
                        // no URL) still needs to pill-ify.
                        auto mentioned = split_room_mentions({whole}, dark);
                        substitute_image_placeholders(mentioned);
                        std::vector<tk::TextSpan> segs;
                        for (auto& sp : mentioned)
                        {
                            for (auto& sub : segment_emoji_runs(sp))
                            {
                                segs.push_back(std::move(sub));
                            }
                        }
                        bool has_emoji_or_pill = false;
                        for (const auto& s : segs)
                        {
                            if (s.is_emoji_run || s.is_mention)
                            {
                                has_emoji_or_pill = true;
                                break;
                            }
                        }
                        if (has_emoji_or_pill)
                        {
                            slot.layout = f.build_rich_text(segs, body_style(w, eo));
                            if (slot.layout)
                            {
                                slot.plain = plain_text;
                                slot.spans = std::move(segs);
                            }
                        }
                    }
                    if (!slot.layout)
                    {
                        slot.layout = f.build_text(plain_text, body_style(w, eo));
                        slot.plain = std::move(plain_text);
                        slot.spans.clear();
                    }
                }

                // The renderer may bake a line prefix ("[HH:MM] <nick> ") onto
                // the front of a flat body so wrapped lines fall flush to the
                // left edge (mIRC style). Flat bodies only — multi-section
                // bodies keep a standalone prefix line (see render_irc_row_);
                // the renderer returns {} for non-prefixed kinds.
                auto combined = row_renderer_ ? row_renderer_->body_prefix_spans(m, dark)
                                              : std::vector<tk::TextSpan>{};
                if (hc_)
                {
                    flatten_span_colours(combined);
                }
                if (!combined.empty() && slot.sections.empty())
                {
                    std::string pfx_plain;
                    for (const auto& sp : combined)
                    {
                        pfx_plain += sp.text;
                    }

                    if (!slot.spans.empty())
                    {
                        combined.insert(combined.end(), slot.spans.begin(), slot.spans.end());
                    }
                    else
                    {
                        tk::TextSpan body_sp;
                        body_sp.text = slot.plain.empty() ? tk::tr("(empty message)") : slot.plain;
                        combined.push_back(std::move(body_sp));
                    }
                    if (auto lay = f.build_rich_text(combined, body_style(w, false)))
                    {
                        slot.layout = std::move(lay);
                        slot.plain = pfx_plain + slot.plain;
                        slot.spans = std::move(combined);
                        slot.natural_w = -1.0f;
                        slot.emoji_only = false;
                    }
                }
            });
    }

    // Measure height for a text message body — uses the shared body layout
    // cache so the row is shaped at most once per content/width/theme state.
    float measure_body_text(const MessageRowData& m, tk::LayoutCtx& ctx, float w) const
    {
        const bool dark = ctx.theme.mode == tk::ThemeMode::Dark;
        const bool revealed = owner_.spoilers_.is_revealed(m.event_id);
        LinkLayout& e = body_layout_for(m, ctx.factory, w, dark, revealed);
        if (!e.sections.empty())
        {
            const SectionLayout& last = e.sections.back();
            return last.y_offset + last.height;
        }
        return e.layout ? e.layout->measure().h : 0.0f;
    }

    float paint_wrapped_text(const std::string& text, tk::PaintCtx& ctx, float x, float y, float w,
                             tk::Color color, bool emoji_only = false) const
    {
        if (text.empty())
        {
            return 0;
        }
        auto layout = ctx.factory.build_text(text, body_style(w, emoji_only));
        if (!layout)
        {
            return 0;
        }
        ctx.canvas.draw_text(*layout, {x, y}, color);
        return layout->measure().h;
    }

    // Paint span backgrounds (mention pills, code blocks, inline code) for one
    // rich-text section at world-space origin (ox, oy).
    // Draws mention-pill / code-block / inline-code backgrounds. Must run
    // BEFORE the layout's own text draw — these are meant to sit behind the
    // glyphs. Image spans are handled separately by paint_span_images()
    // (see its comment for why they can't share this pass).
    static void paint_span_backgrounds(const std::vector<tk::TextSpan>& spans,
                                       tk::TextLayout& layout, tk::PaintCtx& ctx, float ox,
                                       float oy, float code_clip_h = -1.0f)
    {
        // code_clip_h >= 0: a collapsed code block, panel ends at that y.
        int boff = 0;
        for (std::size_t si = 0; si < spans.size();)
        {
            const auto& sp = spans[si];
            int len = static_cast<int>(sp.text.size());
            if (sp.is_image && len > 0)
            {
                // Mention pills are is_image leaves now too (see
                // html_spans.cpp) — the whole pill (background, avatar,
                // label) is one rasterized bitmap drawn by paint_span_images,
                // so there's nothing for this background-only pass to add.
                boff += len;
                ++si;
            }
            else if (sp.code_block)
            {
                int run_start = boff;
                while (si < spans.size() && spans[si].code_block)
                {
                    boff += static_cast<int>(spans[si].text.size());
                    ++si;
                }
                bool any = false;
                tk::Rect u{};
                for (const tk::Rect& r : layout.selection_rects(run_start, boff))
                {
                    if (!any)
                    {
                        u = r;
                        any = true;
                        continue;
                    }
                    float x0 = std::min(u.x, r.x);
                    float y0 = std::min(u.y, r.y);
                    float x1 = std::max(u.x + u.w, r.x + r.w);
                    float y1 = std::max(u.y + u.h, r.y + r.h);
                    u = {x0, y0, x1 - x0, y1 - y0};
                }
                if (any && code_clip_h >= 0.0f && u.y + u.h > code_clip_h)
                {
                    u.h = std::max(0.0f, code_clip_h - u.y);
                }
                if (any)
                {
                    tk::Rect panel{u.x + ox - 6.0f, u.y + oy - 4.0f, u.w + 12.0f, u.h + 8.0f};
                    ctx.canvas.fill_rounded_rect(panel, 6.0f, ctx.theme.palette.code_bg);
                }
            }
            else if (sp.code && len > 0)
            {
                for (const tk::Rect& r : layout.selection_rects(boff, boff + len))
                {
                    ctx.canvas.fill_rect({r.x + ox - 2.0f, r.y + oy - 1.0f, r.w + 4.0f, r.h + 2.0f},
                                         ctx.theme.palette.code_bg);
                }
                boff += len;
                ++si;
            }
            else
            {
                boff += len;
                ++si;
            }
        }
    }

    // Draws resolved bitmaps for is_image spans: MSC2545 custom emoticons
    // (unchanged — one decoded image drawn via image_provider_) and mention
    // pills (new — the whole pill, background + optional avatar + label,
    // rasterized via tk::render_pill_bitmap_cached, the exact same shared
    // renderer the composer's NativeTextArea backends use, so a pill looks
    // pixel-identical whether it's drawn here or inserted there). Runs after
    // the layout's own text draw, purely by convention matching
    // paint_span_backgrounds' call sites — the text pass itself never draws
    // anything at this span's position in the first place (see
    // substitute_image_placeholders' comment: each backend's native inline-
    // object mechanism reserves the box without considering any fallback
    // glyph), so there's nothing to paint over here.
    void paint_span_images(const std::vector<tk::TextSpan>& spans, tk::TextLayout& layout,
                           tk::PaintCtx& ctx, float ox, float oy, float max_right = 0.0f) const
    {
        // max_right > 0: skip any inline image whose box would end past this
        // x — backstop for elided single-line layouts (reply quote card) on a
        // backend that still reports rects for text hidden by the ellipsis.
        auto past_right = [&](float x, float w)
        {
            return max_right > 0.0f && x + w > max_right + 0.5f;
        };
        // Deliberately NOT layout.ascent(): for a wrapped (multi-line) body
        // — the common case — TextLayout::ascent() has no single "this
        // line's ascent" to report and instead returns the *whole layout's*
        // total height across every line (see e.g. CTLayout::ascent() on
        // macOS, non-elided path). Feeding that into descent = r.h - ascent
        // goes deeply negative, clamps to 0, and sizes the pill from the
        // wrong (much larger) height — mismatching the box canvas_cg.cpp et
        // al. already reserved at layout time from the role's own font
        // metrics, which stretches the rendered bitmap into it. Rebuild
        // those same line-count-independent metrics here instead, exactly
        // like the composer's own render_mention_pill already does. Lazy:
        // only spent on rows that actually contain a pill.
        float ascent = 12.0f, descent = 4.0f;
        bool have_pill_metrics = false;
        auto ensure_pill_metrics = [&]()
        {
            if (have_pill_metrics)
            {
                return;
            }
            have_pill_metrics = true;
            const tk::LineMetrics lm = tk::role_line_metrics(ctx.factory, tk::FontRole::Body);
            if (lm.ascent > 0.0f || lm.descent > 0.0f)
            {
                ascent = lm.ascent;
                descent = lm.descent;
            }
        };
        int boff = 0;
        for (const auto& sp : spans)
        {
            int len = static_cast<int>(sp.text.size());
            if (sp.is_image && len > 0)
            {
                if (sp.pill_kind != tk::PillKind::Generic)
                {
                    const tk::Image* avatar = nullptr;
                    if (sp.pill_kind == tk::PillKind::User && owner_.mention_avatar_provider_)
                    {
                        std::string uid = mention_user_id_from_url(sp.url);
                        if (!uid.empty())
                        {
                            avatar = owner_.mention_avatar_provider_(uid);
                        }
                    }
                    else if (sp.pill_kind != tk::PillKind::User && !sp.url.empty())
                    {
                        // A permalink to a room (or an event in one): that
                        // room's avatar, joined or not.
                        if (owner_.mention_room_avatar_provider_)
                        {
                            avatar = owner_.mention_room_avatar_provider_(sp.url);
                        }
                    }
                    else if (sp.pill_kind == tk::PillKind::Room && sp.url.empty() &&
                             owner_.room_avatar_provider_)
                    {
                        // A Room-kind pill with no url is the @room self-
                        // mention (html_spans.cpp clears url for both its
                        // plain-text and link spellings) — show the
                        // current room's own avatar. A Room-kind pill WITH
                        // a url is a permalink to some other room and gets
                        // no avatar.
                        avatar = owner_.room_avatar_provider_();
                    }
                    tk::PillSpec spec;
                    spec.text = sp.image_alt;
                    spec.kind = sp.pill_kind;
                    spec.image = avatar;
                    // Must match the layout-time reservation (canvas_cg.cpp
                    // et al. set this from pill_kind alone, since they can't
                    // know yet whether the avatar will resolve by paint
                    // time). Leaving this false here whenever `avatar` is
                    // still null would size *this* bitmap narrower than the
                    // box already reserved for it — draw_image then
                    // stretches the narrower bitmap to fill the wider box,
                    // smearing the label sideways until the avatar arrives.
                    // Reserving the same slot regardless of resolution state
                    // keeps the bitmap's width constant; an unresolved (or
                    // absent) avatar gets an initials disc in that slot.
                    spec.reserve_leading_visual = tk::pill_reserves_leading_visual(sp.pill_kind);
                    // A permalink to a room shows initials of its name while
                    // the avatar loads; only the @room self-mention gets "@".
                    spec.initials_from_text = sp.pill_kind != tk::PillKind::User && !sp.url.empty();
                    // The theme's live accent colors, not sp.background/
                    // sp.color (html_spans.cpp's hardcoded dark/light blue,
                    // kept there only for has_background/has_color gating
                    // and existing tests) — this is what the composer's
                    // pills use (ComposeBar::on_theme_changed), so a mention
                    // is the same color everywhere regardless of the user's
                    // configured accent, rather than the timeline being
                    // stuck on one fixed blue while the composer follows
                    // the theme.
                    spec.bg = ctx.theme.palette.accent;
                    spec.fg = ctx.theme.palette.text_on_accent;
                    spec.initials_bg = ctx.theme.palette.avatar_initials_bg;
                    spec.initials_fg = ctx.theme.palette.avatar_initials_text;
                    ensure_pill_metrics();
                    // Size the destination rect from the pill's own measured
                    // width/height (identical to what render_pill_bitmap_cached
                    // rasterized), not from `r` (the box the native layout
                    // engine reserved at layout time) — drawing into r
                    // directly would stretch the bitmap to whatever size the
                    // layout engine happened to report, silently distorting
                    // the pill whenever that size doesn't exactly match this
                    // paint pass's own measurement. `r`'s origin still anchors
                    // the pill at the correct place in the line; only its
                    // extent is replaced.
                    const tk::PillMetrics pm = tk::measure_pill(ctx.factory, spec, ascent, descent);
                    for (const tk::Rect& r : layout.selection_rects(boff, boff + len))
                    {
                        tk::ImageRef bmp = tk::render_pill_bitmap_cached(
                            ctx.factory, owner_.pill_bitmap_cache_, spec, ascent, descent,
                            ctx.canvas.scale_factor());
                        if (bmp)
                        {
                            // Draw at the *baked bitmap's own* pixel size
                            // divided by scale, not pm.width/pm.height (the
                            // pre-bake logical estimate handed to
                            // create_offscreen). create_offscreen ceil()s
                            // logical size * scale to get whole device
                            // pixels, so the real bitmap can be up to 1
                            // device pixel larger per axis than
                            // pm.width*scale / pm.height*scale exactly —
                            // drawing into a rect sized from the pre-ceil
                            // estimate forces a fractional-pixel resample of
                            // an otherwise crisp bitmap, which is what made
                            // the timeline's pills look pixelated next to
                            // the composer's (host_macos.mm's insert_mention
                            // already sizes its NSImage this same way, from
                            // pinned->width()/height() rather than
                            // measure_pill's estimate).
                            const float scale = ctx.canvas.scale_factor();
                            const float dst_w =
                                scale > 0.0f ? static_cast<float>(bmp->width()) / scale : pm.width;
                            const float dst_h = scale > 0.0f
                                                    ? static_cast<float>(bmp->height()) / scale
                                                    : pm.height;
                            // Bottom-align the pill's box with `r` (the run's
                            // own reserved box, as this specific layout
                            // engine actually placed it — including any
                            // leading it adds above the text ascent, which
                            // `ascent`/`descent` alone don't capture) rather
                            // than top-aligning or guessing a fixed fraction
                            // of ascent/descent. A line box's descent — and
                            // so its bottom edge — sits flush with the text
                            // baseline's descender area regardless of how
                            // much extra leading the engine adds above the
                            // ascent, so matching bottom edges lines up the
                            // pill's label with the surrounding text's
                            // baseline using this row's own real numbers
                            // instead of an assumed constant.
                            const float dy = std::max(0.0f, r.h - dst_h);
                            // Snap the destination origin to a whole device
                            // pixel before drawing, on top of the size fix
                            // above — an `r`/`ox`/`oy` origin that lands on a
                            // fractional device pixel (routine — text layout
                            // positions are rarely pixel-aligned) would still
                            // force a resample even at the right size.
                            const float dst_x =
                                scale > 0.0f ? std::round((r.x + ox) * scale) / scale : r.x + ox;
                            const float dst_y = scale > 0.0f
                                                    ? std::round((r.y + oy + dy) * scale) / scale
                                                    : r.y + oy + dy;
                            if (past_right(dst_x, dst_w))
                            {
                                continue;
                            }
                            ctx.canvas.draw_image(*bmp, {dst_x, dst_y, dst_w, dst_h});
                        }
                    }
                }
                else
                {
                    const tk::Image* img =
                        owner_.image_provider_
                            // Inline text-span custom emoji: no hover surface,
                            // always play.
                            ? owner_.image_provider_(sp.image_mxc, /*hovered=*/true)
                            : nullptr;
                    if (img)
                    {
                        for (const tk::Rect& r : layout.selection_rects(boff, boff + len))
                        {
                            if (past_right(r.x + ox, r.w))
                            {
                                continue;
                            }
                            ctx.canvas.draw_image(*img, {r.x + ox, r.y + oy, r.w, r.h});
                        }
                    }
                }
            }
            boff += len;
        }
    }

    // Draw a Markdown table section: full grid (outer box + every cell
    // border), an optional header-row tint + stronger under-rule, then each
    // cell's shaped text. Everything is clipped to the table's box so an
    // over-tight column can't spill into the row below.
    void paint_table_section(const SectionLayout& sec, tk::PaintCtx& ctx, float ox, float oy,
                             tk::Color color, const std::string& event_id, int section_idx) const
    {
        const auto& pal = ctx.theme.palette;
        const std::size_t nc = sec.col_w.size();
        const std::size_t nr = sec.row_h.size();
        if (nc == 0 || nr == 0)
        {
            return;
        }

        // Text-selection highlight for this section, if any.
        const auto& s = owner_.sel_;
        const bool sel_here = s && s->in_table && s->head_event_id == event_id &&
                              s->table_section == section_idx && owner_.has_selection();
        const bool sel_single =
            sel_here && s->anchor_row == s->head_row && s->anchor_col == s->head_col;
        const int sel_lo = sel_single ? std::min(s->anchor_byte, s->head_byte) : 0;
        const int sel_hi = sel_single ? std::max(s->anchor_byte, s->head_byte) : 0;
        const int block_r0 = sel_here ? std::min(s->anchor_row, s->head_row) : 0;
        const int block_r1 = sel_here ? std::max(s->anchor_row, s->head_row) : -1;
        const int block_c0 = sel_here ? std::min(s->anchor_col, s->head_col) : 0;
        const int block_c1 = sel_here ? std::max(s->anchor_col, s->head_col) : -1;

        const float tw = sec.col_x.back() + sec.col_w.back() + kTableBorder;
        const float th = sec.height;
        auto snap = [](float v)
        {
            return std::round(v);
        };

        tk::ClipScope clip(ctx.canvas, {ox, oy, tw, th});

        // Header-row tint (behind everything).
        if (sec.header_rows > 0 && std::cmp_less_equal(sec.header_rows, nr))
        {
            const float top = oy + sec.row_y[0];
            const std::size_t hlast = static_cast<std::size_t>(sec.header_rows) - 1;
            const float bot = oy + sec.row_y[hlast] + sec.row_h[hlast];
            ctx.canvas.fill_rect({ox + kTableBorder, top, tw - 2.0f * kTableBorder, bot - top},
                                 pal.code_bg);
        }

        // Grid lines.
        ctx.canvas.fill_rect({snap(ox), oy, kTableBorder, th}, pal.separator);
        for (std::size_t c = 0; c < nc; ++c)
        {
            ctx.canvas.fill_rect({snap(ox + sec.col_x[c] + sec.col_w[c]), oy, kTableBorder, th},
                                 pal.separator);
        }
        ctx.canvas.fill_rect({ox, snap(oy), tw, kTableBorder}, pal.separator);
        for (std::size_t r = 0; r < nr; ++r)
        {
            const bool under_header =
                sec.header_rows > 0 && r == static_cast<std::size_t>(sec.header_rows) - 1;
            ctx.canvas.fill_rect({ox, snap(oy + sec.row_y[r] + sec.row_h[r]), tw, kTableBorder},
                                 under_header ? pal.border : pal.separator);
        }

        // Rectangular block selection — fill whole selected cells (including
        // empty ones), drawn over the grid lines.
        if (sel_here && !sel_single)
        {
            for (int r = block_r0; r <= block_r1 && std::cmp_less(r, nr); ++r)
            {
                for (int c = block_c0; c <= block_c1 && std::cmp_less(c, nc); ++c)
                {
                    ctx.canvas.fill_rect({ox + sec.col_x[static_cast<std::size_t>(c)],
                                          oy + sec.row_y[static_cast<std::size_t>(r)],
                                          sec.col_w[static_cast<std::size_t>(c)],
                                          sec.row_h[static_cast<std::size_t>(r)]},
                                         pal.selection);
                }
            }
        }

        // Cell content.
        for (const auto& cb : sec.cells)
        {
            if (!cb.layout)
            {
                continue;
            }
            const float cox = ox + cb.rect.x + cb.text_dx;
            const float coy = oy + cb.rect.y;
            if (sel_single && cb.row == s->anchor_row && cb.col == s->anchor_col)
            {
                for (const tk::Rect& r : cb.layout->selection_rects(sel_lo, sel_hi))
                {
                    ctx.canvas.fill_rect({r.x + cox, r.y + coy, r.w, r.h}, pal.selection);
                }
            }
            paint_span_backgrounds(cb.spans, *cb.layout, ctx, cox, coy);
            const bool cell_block_selected = ctx.theme.high_contrast && sel_here && !sel_single &&
                                             cb.row >= block_r0 && cb.row <= block_r1 &&
                                             cb.col >= block_c0 && cb.col <= block_c1;
            ctx.canvas.draw_text(*cb.layout, {cox, coy},
                                 cell_block_selected ? pal.selection_text : color);
            if (ctx.theme.high_contrast && sel_single && cb.row == s->anchor_row &&
                cb.col == s->anchor_col)
            {
                for (const tk::Rect& r : cb.layout->selection_rects(sel_lo, sel_hi))
                {
                    tk::ClipScope rect_clip(ctx.canvas, {r.x + cox, r.y + coy, r.w, r.h});
                    ctx.canvas.draw_text(*cb.layout, {cox, coy}, pal.selection_text);
                }
            }
            paint_span_images(cb.spans, *cb.layout, ctx, cox, coy);
        }
    }

    // Paint a text message body — uses rich text when formatted_body is
    // present, otherwise falls back to plain text.
    float paint_body_text(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y, float w,
                          tk::Color color) const
    {
        const bool dark = ctx.theme.mode == tk::ThemeMode::Dark;
        const bool revealed = owner_.spoilers_.is_revealed(m.event_id);
        LinkLayout& e = body_layout_for(m, ctx.factory, w, dark, revealed);

        auto ord = owner_.selection_ordered();
        int msg_idx = owner_.message_index_of(m.event_id);
        // `base` is where `lay`'s text starts within the message's selection
        // byte space (SectionLayout::plain_base; 0 for the flat path) and
        // `plain_len` its length; the selection is clipped to that window.
        auto draw_with_selection =
            [&](tk::TextLayout& lay, float ox, float oy, int plain_len, int base = 0)
        {
            std::vector<tk::Rect> sel_world;
            if (ord && msg_idx >= 0 && msg_idx >= ord->lo_idx && msg_idx <= ord->hi_idx)
            {
                int lo_b = (msg_idx == ord->lo_idx) ? ord->lo_byte - base : 0;
                int hi_b = (msg_idx == ord->hi_idx) ? ord->hi_byte - base : plain_len;
                lo_b = std::clamp(lo_b, 0, plain_len);
                hi_b = std::clamp(hi_b, 0, plain_len);
                if (lo_b < hi_b)
                {
                    for (const tk::Rect& r : lay.selection_rects(lo_b, hi_b))
                    {
                        const tk::Rect wr{r.x + ox, r.y + oy, r.w, r.h};
                        ctx.canvas.fill_rect(wr, ctx.theme.palette.selection);
                        sel_world.push_back(wr);
                    }
                }
            }
            ctx.canvas.draw_text(lay, {ox, oy}, color);
            // High Contrast: the selection fill is opaque, so the selected
            // glyphs are redrawn in the selection text colour.
            if (ctx.theme.high_contrast)
            {
                for (const tk::Rect& wr : sel_world)
                {
                    tk::ClipScope clip(ctx.canvas, wr);
                    ctx.canvas.draw_text(lay, {ox, oy}, ctx.theme.palette.selection_text);
                }
            }
        };

        // ── Multi-section path (block structure: headings, lists, etc.) ───────
        if (!e.sections.empty())
        {
            float total_h = 0.0f;
            int si = -1;
            for (SectionLayout& sec : e.sections)
            {
                ++si;
                if (sec.kind == BodyBlock::Kind::Table)
                {
                    const float ox = x + sec.x_offset;
                    const float oy = y + sec.y_offset;
                    sec.origin = {ox, oy};
                    paint_table_section(sec, ctx, ox, oy, color, m.event_id, si);
                    total_h = sec.y_offset + sec.height;
                    continue;
                }
                if (sec.kind == BodyBlock::Kind::Rule)
                {
                    sec.origin = {x, y + sec.y_offset};
                    ctx.canvas.fill_rect({x, y + sec.y_offset + kRulePad, w, 1.0f},
                                         ctx.theme.palette.separator);
                    total_h = sec.y_offset + sec.height;
                    continue;
                }
                if (!sec.layout)
                {
                    continue;
                }
                const float ox = x + sec.x_offset;
                const float oy = y + sec.y_offset;
                sec.origin = {ox, oy};
                const float sh = sec.layout->measure().h;

                // Span backgrounds.
                const bool collapsed_code = sec.code_block >= 0 && sec.collapsed;
                paint_span_backgrounds(sec.spans, *sec.layout, ctx, ox, oy,
                                       collapsed_code ? sec.clip_h : -1.0f);

                // Block decoration (behind text).
                switch (sec.kind)
                {
                case BodyBlock::Kind::Blockquote:
                {
                    tk::Rect bar{ox - kBlockquoteBarGap - kBlockquoteBarW, oy, kBlockquoteBarW, sh};
                    ctx.canvas.fill_rounded_rect(bar, kBlockquoteBarW * 0.5f,
                                                 ctx.theme.palette.separator);
                    break;
                }
                case BodyBlock::Kind::UnorderedItem:
                {
                    tk::TextSpan bullet;
                    bullet.text = "\xe2\x80\xa2"; // U+2022 BULLET
                    std::vector<tk::TextSpan> bspans{bullet};
                    tk::TextStyle st;
                    st.role = tk::FontRole::Body;
                    st.wrap = false;
                    st.max_width = kListIndent;
                    auto blay = ctx.factory.build_rich_text(bspans, st);
                    if (blay)
                    {
                        ctx.canvas.draw_text(*blay, {ox - kBulletGap - blay->measure().w, oy},
                                             color);
                    }
                    break;
                }
                case BodyBlock::Kind::OrderedItem:
                {
                    tk::TextSpan num_span;
                    num_span.text = std::to_string(sec.index) + ".";
                    std::vector<tk::TextSpan> nspans{num_span};
                    tk::TextStyle st;
                    st.role = tk::FontRole::Body;
                    st.wrap = false;
                    st.max_width = kListIndent;
                    auto nlay = ctx.factory.build_rich_text(nspans, st);
                    if (nlay)
                    {
                        ctx.canvas.draw_text(*nlay, {ox - kBulletGap - nlay->measure().w, oy},
                                             color);
                    }
                    break;
                }
                default:
                    break;
                }

                {
                    // A collapsed code block paints only its first lines.
                    std::optional<tk::ClipScope> head_clip;
                    if (collapsed_code)
                    {
                        head_clip.emplace(ctx.canvas, tk::Rect{ox - 8.0f, oy - kCodePanelPad,
                                                               w - sec.x_offset + 16.0f,
                                                               sec.clip_h + kCodePanelPad});
                    }
                    draw_with_selection(*sec.layout, ox, oy,
                                        static_cast<int>(spans_to_plain(sec.spans).size()),
                                        sec.plain_base);
                    paint_span_images(sec.spans, *sec.layout, ctx, ox, oy);
                }
                if (sec.code_block >= 0)
                {
                    tk::TextStyle ts{};
                    ts.role = tk::FontRole::UiSemibold;
                    auto lbl = ctx.factory.build_text(
                        sec.collapsed ? tk::tr("Expand") : tk::tr("Collapse"), ts);
                    const tk::Rect br{ox + sec.toggle_btn.x, oy + sec.toggle_btn.y,
                                      sec.toggle_btn.w, sec.toggle_btn.h};
                    const bool hov = owner_.hover_code_toggle_block_ == sec.code_block &&
                                     owner_.hover_code_toggle_eid_ == m.event_id;
                    ctx.canvas.fill_rounded_rect(br, br.h * 0.5f,
                                                 hov ? ctx.theme.palette.subtle_pressed
                                                     : ctx.theme.palette.subtle_hover);
                    ctx.canvas.stroke_rounded_rect(
                        br, br.h * 0.5f, hov ? ctx.theme.palette.accent : ctx.theme.palette.border,
                        hov ? 1.5f : 1.0f);
                    if (lbl)
                    {
                        const tk::Size ls = lbl->measure();
                        ctx.canvas.draw_text(
                            *lbl, {br.x + (br.w - ls.w) * 0.5f, br.y + (br.h - ls.h) * 0.5f},
                            ctx.theme.palette.text_secondary);
                    }
                }

                // Post-text decoration: horizontal rule below h1/h2.
                if (sec.kind == BodyBlock::Kind::Heading && sec.level <= 2)
                {
                    float rule_y = oy + sh + kHeadingRuleGap * 0.5f;
                    ctx.canvas.fill_rect({x, rule_y, w, 1.0f}, ctx.theme.palette.separator);
                }

                total_h = sec.y_offset + sec.height;
            }
            return total_h;
        }

        // ── Flat path (plain/autolink/single-paragraph) ───────────────────────
        if (!e.layout)
        {
            return 0.0f;
        }
        tk::TextLayout& layout = *e.layout;
        e.origin = {x, y};

        if (!e.spans.empty())
        {
            paint_span_backgrounds(e.spans, layout, ctx, x, y);
        }

        draw_with_selection(layout, x, y, static_cast<int>(e.plain.size()));

        if (!e.spans.empty())
        {
            paint_span_images(e.spans, layout, ctx, x, y);
        }
        return layout.measure().h;
    }

    // MSC4278: draw a suppressed-media tile (blurhash if decoded, else a
    // neutral box) with a centred "Load …" pill. The whole tile is the
    // click target (handled via the existing image/video hit geometry, which
    // fires on_reveal_media when the row is hidden).
    void paint_hidden_media_placeholder(const MessageRowData& m, tk::PaintCtx& ctx,
                                        tk::Rect dst) const
    {
        const tk::Image* bh_img = nullptr;
        if (!m.blurhash.empty() && owner_.image_provider_)
        {
            bh_img = owner_.image_provider_("blurhash::" + m.event_id,
                                            /*hovered=*/true);
        }
        if (bh_img)
        {
            tk::ClipScope clip(ctx.canvas, dst, 8.0f);
            ctx.canvas.draw_image(*bh_img, dst);
        }
        else
        {
            ctx.canvas.fill_rounded_rect(dst, 8.0f, ctx.theme.palette.chrome_bg);
            ctx.canvas.stroke_rounded_rect(dst, 8.0f, ctx.theme.palette.border, 1.0f);
        }
        // Dim scrim so the pill reads over any blurhash.
        ctx.canvas.fill_rounded_rect(dst, 8.0f, tk::Color{0, 0, 0, 90});

        std::string label = hidden_media_label(m.kind);
        tk::TextStyle ts{};
        ts.role = tk::FontRole::UiSemibold;
        auto lo = ctx.factory.build_text(label, ts);
        if (!lo)
        {
            return;
        }
        tk::Size lsz = lo->measure();
        tk::Size pill_sz = hidden_media_pill_size(ctx.factory, m.kind);
        float pw = pill_sz.w;
        float ph = pill_sz.h;
        // Keep the pill inside the tile. The measure/paint passes already
        // raise the tile floor to fit the pill (see hidden_media_pill_size),
        // but clamp+clip here too as a safety net against any undersized dst.
        pw = std::min(pw, dst.w);
        ph = std::min(ph, dst.h);
        tk::Rect pill{dst.x + (dst.w - pw) * 0.5f, dst.y + (dst.h - ph) * 0.5f, pw, ph};
        tk::ClipScope clip(ctx.canvas, dst, 8.0f);
        ctx.canvas.fill_rounded_rect(pill, ph * 0.5f, ctx.theme.palette.accent);
        ctx.canvas.draw_text(*lo, {pill.x + (pw - lsz.w) * 0.5f, pill.y + (ph - lsz.h) * 0.5f},
                             ctx.theme.palette.text_on_accent);
    }

    void paint_inline_media(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect dst) const
    {
        if (owner_.media_is_hidden_(m))
        {
            paint_hidden_media_placeholder(m, ctx, dst);
            return;
        }
        const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
        const std::string display_key = look ? look->fetch_token() : std::string{};
        const bool is_sticker = m.kind == MessageRowData::Kind::Sticker;
        const auto& provider = (is_sticker && owner_.sticker_image_provider_)
                                   ? owner_.sticker_image_provider_
                                   : owner_.image_provider_;
        // The one call in the whole paint pass that actually determines
        // whether this item's animation plays in low-power mode — see
        // hovered_media_event_id_'s doc comment. Every other lookup of this
        // same key (measurement, GIF-badge sizing, etc.) passes hovered=true
        // and is harmless since this call runs last and wins.
        const bool hovered = !m.event_id.empty() && m.event_id == owner_.hovered_media_event_id_;
        const tk::Image* img = nullptr;
        if (provider && !display_key.empty())
        {
            img = provider(display_key, hovered);
        }
        if (img)
        {
            if (!(ctx.anim_damage &&
                  ctx.anim_damage->draws_on_own_layer(tk::CacheKey::media(display_key), dst)))
            {
                tk::ClipScope clip(ctx.canvas, dst, 8.0f);
                ctx.canvas.draw_image(*img, dst);
            }
            if (ctx.anim_damage)
            {
                ctx.anim_damage->note_image(tk::CacheKey::media(display_key), dst);
            }
        }
        else
        {
            const tk::Image* bh_img = nullptr;
            if (!m.blurhash.empty() && owner_.image_provider_)
            {
                bh_img = owner_.image_provider_("blurhash::" + m.event_id,
                                                /*hovered=*/true);
            }
            if (bh_img)
            {
                tk::ClipScope clip(ctx.canvas, dst, 8.0f);
                ctx.canvas.draw_image(*bh_img, dst);
            }
            else
            {
                ctx.canvas.fill_rounded_rect(dst, 8.0f, ctx.theme.palette.chrome_bg);
                ctx.canvas.stroke_rounded_rect(dst, 8.0f, ctx.theme.palette.border, 1.0f);
            }
        }
    }

    // Paint one cell of a Kind::Gallery grid. Adapted from
    // RoomMediaView::paint_cell_ (same thumbnail-resolution + video-badge
    // pattern) but keyed off GalleryItemRow rather than a flat MessageRowData
    // per-item row, since a gallery item isn't a standalone timeline row.
    void paint_gallery_cell(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect cell,
                            std::size_t index) const
    {
        const auto& item = m.gallery_items[index];
        auto& cv = ctx.canvas;
        const auto& pal = ctx.theme.palette;
        using ItemKind = MessageRowData::GalleryItemRow::Kind;

        {
            tk::ClipScope clip(cv, cell, 6.0f);
            cv.fill_rounded_rect(cell, 6.0f, pal.chrome_bg);

            const auto* look = item.thumbnail ? item.thumbnail.get() : item.source.get();
            const std::string key = look ? look->fetch_token() : std::string{};
            const tk::Image* img =
                (owner_.image_provider_ && !key.empty())
                    ? owner_.image_provider_(key, m.event_id == owner_.hovered_media_event_id_)
                    : nullptr;
            if (img && img->width() > 0 && img->height() > 0)
            {
                tk::Size fitted = fit_media(static_cast<float>(img->width()),
                                            static_cast<float>(img->height()), cell.w, cell.h);
                tk::Rect dst{cell.x + (cell.w - fitted.w) * 0.5f,
                             cell.y + (cell.h - fitted.h) * 0.5f, fitted.w, fitted.h};
                cv.draw_image(*img, dst);
            }
            else
            {
                cv.stroke_rounded_rect(cell, 6.0f, pal.border, 1.0f);
            }

            if (item.kind == ItemKind::Video)
            {
                tk::TextStyle st{};
                st.role = tk::FontRole::Title;
                auto glyph = ctx.factory.build_text("\xE2\x96\xB6", st); // ▶
                if (glyph)
                {
                    tk::Size sz = glyph->measure();
                    tk::Rect badge{cell.x + (cell.w - sz.w) * 0.5f - 8.0f,
                                   cell.y + (cell.h - sz.h) * 0.5f - 4.0f, sz.w + 16.0f,
                                   sz.h + 8.0f};
                    cv.fill_rounded_rect(badge, 6.0f, tk::Color{0, 0, 0, 140});
                    cv.draw_text(*glyph,
                                 {cell.x + (cell.w - sz.w) * 0.5f, cell.y + (cell.h - sz.h) * 0.5f},
                                 tk::Color{255, 255, 255, 255});
                }
            }
            else if (!img)
            {
                // File/audio items (or an image/video whose thumbnail hasn't
                // arrived yet) have no thumbnail to paint — a short glyph label
                // beats an empty tile.
                tk::TextStyle st{};
                st.role = tk::FontRole::Small;
                std::string label =
                    (item.kind == ItemKind::Audio) ? tk::tr("Audio") : tk::tr("File");
                auto lo = ctx.factory.build_text(label, st);
                if (lo)
                {
                    tk::Size sz = lo->measure();
                    cv.draw_text(*lo,
                                 {cell.x + (cell.w - sz.w) * 0.5f, cell.y + (cell.h - sz.h) * 0.5f},
                                 pal.text_muted);
                }
            }
            if (index + 1 == m.gallery_painted_count() &&
                m.gallery_total > m.gallery_painted_count())
            {
                // Items beyond the render cap: dim the last cell and say how many
                // more there are.
                cv.fill_rounded_rect(cell, 6.0f, tk::Color{0, 0, 0, 150});
                tk::TextStyle st{};
                st.role = tk::FontRole::Title;
                auto lo = ctx.factory.build_text(
                    tk::trf(tk::tr("+{0}"),
                            {std::to_string(m.gallery_total - m.gallery_painted_count())}),
                    st);
                if (lo)
                {
                    tk::Size sz = lo->measure();
                    cv.draw_text(*lo,
                                 {cell.x + (cell.w - sz.w) * 0.5f, cell.y + (cell.h - sz.h) * 0.5f},
                                 tk::Color{255, 255, 255, 255});
                }
            }
        }

        if (!m.event_id.empty())
        {
            owner_.gallery_item_geom_[m.event_id + "#" + std::to_string(index)] =
                MessageListView::GalleryItemHit{m.event_id,  index,          item.kind,
                                                item.source, item.thumbnail, item.file_size,
                                                cell};
        }
    }

    // Paint a slippy-map tile composite for a Kind::Location row.
    // `map_rect` is the bounding box for the map canvas area (pre-clipped).
    // The pan/zoom/tooltip + tile-fetch logic lives in LocationMapPanner;
    // this just delegates (the panner records the hit-test rect).
    void paint_location_map(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect map_rect) const
    {
        // A hidden preview (media previews off or restricted for this room) must
        // not make the app contact the map server on its own.
        const bool hidden = owner_.media_hidden_ && !m.event_id.empty() &&
                            owner_.media_hidden_(m.event_id, m.is_own);
        owner_.map_panner_.paint(m, ctx, map_rect, /*fetch_tiles=*/!hidden);
    }

    static void paint_file_card(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect dst)
    {
        ctx.canvas.fill_rounded_rect(dst, 8.0f, ctx.theme.palette.chrome_bg);
        ctx.canvas.stroke_rounded_rect(dst, 8.0f, ctx.theme.palette.border, 1.0f);

        const std::string name = m.file_name.empty() ? m.body : m.file_name;
        const auto icon = file_icon_info(name);

        // Coloured icon box, vertically centred in the card.
        const float icon_y = dst.y + (dst.h - kFileIconSize) * 0.5f;
        const tk::Rect icon_rect{dst.x + kFileIconPadL, icon_y, kFileIconSize, kFileIconSize};
        ctx.canvas.fill_rounded_rect(
            icon_rect, 6.0f, ctx.theme.high_contrast ? ctx.theme.palette.accent : icon.color);

        // Extension label centred inside the icon box.
        tk::TextStyle ls{};
        ls.role = tk::FontRole::UiSemibold;
        ls.halign = tk::TextHAlign::Center;
        ls.max_width = kFileIconSize;
        auto label_lo = ctx.factory.build_text(icon.label, ls);
        if (label_lo)
        {
            // UiSemibold ~11 pt; approximate cap-height ~13 px at 96 dpi.
            const float label_y = icon_y + (kFileIconSize - 13.0f) * 0.5f;
            ctx.canvas.draw_text(*label_lo, {icon_rect.x, label_y},
                                 tk::accent_foreground(ctx.theme));
        }

        // Filename + size shifted right of the icon box.
        const float text_x = dst.x + kFileTextOffX;
        const float text_w = dst.w - kFileTextOffX - 8.0f;

        tk::TextStyle ns{};
        ns.role = tk::FontRole::UiSemibold;
        ns.trim = tk::TextTrim::Ellipsis;
        ns.max_width = text_w;
        auto name_lo = ctx.factory.build_text(name, ns);

        tk::TextStyle ss{};
        ss.role = tk::FontRole::Timestamp;
        auto size_lo = ctx.factory.build_text(format_size_terse(m.file_size), ss);

        if (name_lo)
        {
            ctx.canvas.draw_text(*name_lo, {text_x, dst.y + 10.0f}, ctx.theme.palette.text_primary);
        }
        if (size_lo)
        {
            ctx.canvas.draw_text(*size_lo, {text_x, dst.y + 30.0f},
                                 ctx.theme.palette.text_secondary);
        }
    }

    void paint_voice_card(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect dst) const
    {
        // Card draw + geometry capture live in the playback controller; the
        // icon cache stays Adapter-local (one rasterised glyph per backend).
        owner_.media_.paint_voice_card(m, ctx, dst, ic_play_voice_);
    }

    void paint_audio_card(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect dst) const
    {
        owner_.media_.paint_audio_card(m, ctx, dst, ic_play_audio_);
    }

    void paint_video_card(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect dst) const
    {
        if (owner_.media_is_hidden_(m))
        {
            paint_hidden_media_placeholder(m, ctx, dst);
            return;
        }
        // Mark for the video GC (and wake the player if a sweep put it to
        // sleep while the row was off-screen).
        owner_.video_playlist_.touch(m.event_id);
        // Live inline player frame takes priority over the static thumbnail.
        const tk::Image* live_frame = owner_.video_playlist_.live_frame(m.event_id);

        // Thumbnail fallback (or placeholder when neither is available).
        const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
        const std::string thumb_key = look ? look->fetch_token() : std::string{};
        const tk::Image* thumb = nullptr;
        if (!live_frame && owner_.image_provider_ && !thumb_key.empty())
        {
            // Video poster thumbnail: not animated, always play.
            thumb = owner_.image_provider_(thumb_key, /*hovered=*/true);
        }
        // The generic image_provider_ above only knows how to re-fetch real
        // mxc:// sources on a miss — it can't regenerate the "thumb::"
        // sentinel used here when there's no server thumbnail. Ask the host
        // to regenerate directly so a mid-air cache eviction (TTL/budget)
        // self-heals on the next paint instead of showing the placeholder
        // forever.
        if (!live_frame && !thumb && !m.video_has_server_thumbnail && m.source &&
            owner_.on_video_thumbnail_needed)
        {
            owner_.on_video_thumbnail_needed(m.event_id, m.source->fetch_token());
        }

        // True once a real visual (live frame, thumbnail, or BlurHash) is
        // drawn; false for the blank bordered-card fallback, which shows the
        // video icon instead of a play button (nothing to "play" over yet).
        bool has_visual = true;
        if (live_frame)
        {
            tk::ClipScope clip(ctx.canvas, dst, 8.0f);
            ctx.canvas.draw_image(*live_frame, dst);
        }
        else if (thumb)
        {
            tk::ClipScope clip(ctx.canvas, dst, 8.0f);
            ctx.canvas.draw_image(*thumb, dst);
        }
        else
        {
            const tk::Image* bh_img = nullptr;
            if (!m.blurhash.empty() && owner_.image_provider_)
            {
                bh_img = owner_.image_provider_("blurhash::" + m.event_id,
                                                /*hovered=*/true);
            }
            if (bh_img)
            {
                tk::ClipScope clip(ctx.canvas, dst, 8.0f);
                ctx.canvas.draw_image(*bh_img, dst);
            }
            else
            {
                has_visual = false;
                ctx.canvas.fill_rounded_rect(dst, 8.0f, ctx.theme.palette.chrome_bg);
                ctx.canvas.stroke_rounded_rect(dst, 8.0f, ctx.theme.palette.border, 1.0f);
            }
        }

        // Autoplay / GIF-mode clips play immediately — no play button needed.
        const bool animated = m.video_gif || m.video_autoplay;

        if (!has_visual)
        {
            // Blank placeholder: a generously-sized Lucide video icon reading
            // as the card's dominant content, rather than a play button
            // implying a preview that isn't there yet.
            const float icon_d = std::min(dst.w, dst.h) * 0.4f;
            const float icon_cx = dst.x + dst.w * 0.5f;
            const float icon_cy = dst.y + dst.h * 0.5f;
            tk::Rect icon_rect{icon_cx - icon_d * 0.5f, icon_cy - icon_d * 0.5f, icon_d, icon_d};
            ic_video_placeholder_.draw(ctx.canvas, ctx.factory, kVideoSvg, icon_rect, icon_d,
                                       ctx.theme.palette.text_secondary);
        }
        else if (!animated)
        {
            // Centred play disc over a real visual — omitted for animated clips.
            constexpr float kDiscD = 48.0f;
            const float disc_cx = dst.x + dst.w * 0.5f;
            const float disc_cy = dst.y + dst.h * 0.5f;
            tk::Rect disc{disc_cx - kDiscD * 0.5f, disc_cy - kDiscD * 0.5f, kDiscD, kDiscD};
            ctx.canvas.fill_rounded_rect(disc, kDiscD * 0.5f, tk::Color{0, 0, 0, 120});

            // Play glyph (▶): Lucide play icon, near-white over the dark disc.
            ic_play_video_.draw(ctx.canvas, ctx.factory, kPlaySvg, disc, kDiscD * 0.5f,
                                tk::Color{255, 255, 255, 230});
        }

        // Duration badge at bottom-right — omitted for animated or hide_controls clips.
        if (!animated && !m.video_hide_controls && m.duration_ms > 0)
        {
            std::string label = format_mmss(m.duration_ms);
            tk::TextStyle ts{};
            ts.role = tk::FontRole::Timestamp;
            auto lo = ctx.factory.build_text(label, ts);
            if (lo)
            {
                tk::Size lsz = lo->measure();
                constexpr float kBadgeLblPadX = 6.0f, kBadgeLblPadY = 3.0f;
                float bx = dst.x + dst.w - lsz.w - kBadgeLblPadX * 2 - 4.0f;
                float by = dst.y + dst.h - lsz.h - kBadgeLblPadY * 2 - 4.0f;
                tk::Rect badge{bx, by, lsz.w + kBadgeLblPadX * 2, lsz.h + kBadgeLblPadY * 2};
                ctx.canvas.fill_rounded_rect(badge, 4.0f, tk::Color{0, 0, 0, 140});
                ctx.canvas.draw_text(*lo, {bx + kBadgeLblPadX, by + kBadgeLblPadY},
                                     tk::Color{255, 255, 255, 230});
            }
        }
    }

    // ── Layout caches ───────────────────────────────────────────────────────

    // Glyphs that never change across rows — built once on first paint. The
    // hover-bar action icons moved to SVG (see ic_* CachedIcon members); only
    // the reaction "+" chip remains a text glyph here.
    struct StaticLayouts
    {
        // Height of a single line of body text — used to vertically centre the
        // gutter timestamp against the message line on continuation rows.
        float body_line_h = 0.0f;
        // Same, in the IRC layout's monospace face (standalone prefix line).
        float mono_line_h = 0.0f;
        bool ensured = false;

        void ensure(tk::CanvasFactory& f)
        {
            if (ensured)
            {
                return;
            }
            ensured = true;
            tk::TextStyle bst{};
            bst.role = tk::FontRole::Body;
            if (auto bl = f.build_text("Ag", bst))
            {
                body_line_h = bl->measure().h;
            }
            bst.monospace = true;
            if (auto ml = f.build_text("Ag", bst))
            {
                mono_line_h = ml->measure().h;
            }
        }
        void clear()
        {
            ensured = false;
        }
    };

    // Per-row cache: sender name layout + per-reaction count/glyph layouts.
    struct RowLayoutCache
    {
        std::vector<float> centered_avatar_offsets;
        std::string sender_key;
        float sender_col_w = -1;
        std::unique_ptr<tk::TextLayout> sender;
        // Status emoji after the name (opt-in); empty key == none.
        std::string status_key;
        std::unique_ptr<tk::TextLayout> status;
        // Timezone difference after the name (opt-in); empty key == none.
        std::string tz_key;
        std::unique_ptr<tk::TextLayout> tz;
        // MSC4144 "via {member}" suffix after the name; empty key == none.
        std::string via_key;
        float via_col_w = -1;
        std::unique_ptr<tk::TextLayout> via;
        // Painted width of the whole sender line (name + via + status + tz).
        float sender_line_w = 0.0f;

        // One glyph run: either an emoji grapheme cluster (drawn at the
        // reference FontRole::ReactionEmoji size) or a plain-text run (drawn
        // smaller, at FontRole::ReactionText) — see segment_emoji_runs().
        struct GlyphRun
        {
            std::unique_ptr<tk::TextLayout> layout;
            bool is_emoji = false;
        };
        struct ReactionEntry
        {
            std::string key;
            int count = -1;
            std::unique_ptr<tk::TextLayout> count_layout;
            std::vector<GlyphRun> glyph_runs; // empty for image reactions
        };
        std::vector<ReactionEntry> reactions;

        // A short static label shaped once and reused across paints. The slot's
        // style is fixed by its owner, so the text alone is the key.
        struct TextSlot
        {
            std::string key;
            std::unique_ptr<tk::TextLayout> layout;
            const tk::TextLayout* get(tk::CanvasFactory& f, const std::string& text,
                                      const tk::TextStyle& st)
            {
                if (!layout || key != text)
                {
                    layout = f.build_text(text, st);
                    key = text;
                }
                return layout.get();
            }
            void reset()
            {
                key.clear();
                layout.reset();
            }
        };
        TextSlot timestamp; // hover / gutter timestamp (FontRole::Timestamp)
        TextSlot overflow;  // "+N" read-receipt overflow (FontRole::UiSemibold)

        void clear()
        {
            timestamp.reset();
            overflow.reset();
            centered_avatar_offsets.clear();
            sender_key.clear();
            sender_col_w = -1;
            sender.reset();
            status_key.clear();
            status.reset();
            tz_key.clear();
            tz.reset();
            via_key.clear();
            via_col_w = -1;
            via.reset();
            sender_line_w = 0.0f;
            reactions.clear();
        }
    };

    // Returns a writable reference to the cache entry for `index`,
    // growing the vector on demand (default-constructs new entries).
    RowLayoutCache& cache_for(std::size_t index) const
    {
        if (index >= layout_cache_.size())
        {
            layout_cache_.resize(index + 1);
        }
        return layout_cache_[index];
    }

    mutable StaticLayouts static_cache_;
    mutable std::vector<RowLayoutCache> layout_cache_;

    // Hover-bar action icons (tinted text_secondary) + play glyphs for the
    // voice / audio / inline-video cards (tinted per their disc colour). Each
    // tk::IconCache is tint-aware, so they recolor on theme switch and stay
    // crisp across DPI.
    mutable tk::IconCache ic_react_, ic_reply_, ic_thread_, ic_edit_, ic_more_;
    mutable tk::IconCache ic_play_voice_, ic_play_audio_, ic_play_video_;
    mutable tk::IconCache ic_video_placeholder_;
    mutable tk::IconCache ic_call_phone_, ic_call_video_;
    mutable tk::IconCache ic_add_reaction_;
    mutable tk::IconCache ic_forward_;
    mutable tk::IconCache ic_bot_command_;

    MessageListView& owner_;

    // ── Row layout strategy ──────────────────────────────────────────────
    // measure_row_height / paint_row dispatch every real message row here.
    // ClassicRowRenderer reproduces the historical layout exactly;
    // BubbleRowRenderer right-aligns own messages in a subtle bubble.
    // Rebuilt lazily when Settings::message_layout changes (the shell
    // also calls MessageListView::on_display_prefs_changed() to force a
    // relayout). Both renderers are friends so they can call the
    // measure_classic_row_ / render_classic_row_ / paint_*_ helpers.
    friend class MessageRowRenderer;
    friend class ClassicRowRenderer;
    friend class BubbleRowRenderer;
    friend class IrcRowRenderer;
    mutable std::unique_ptr<MessageRowRenderer> row_renderer_;
    // High Contrast flag of the last theme seen. Cached body layouts bake in
    // syntax colours, so a change drops them.
    mutable bool hc_ = false;
    void note_theme_(const tk::Theme& t) const
    {
        if (t.high_contrast != hc_)
        {
            hc_ = t.high_contrast;
            owner_.link_cache_.clear();
        }
    }
    mutable tesseract::Settings::MessageLayout row_renderer_mode_ =
        tesseract::Settings::MessageLayout::Classic;
    void sync_row_renderer_() const
    {
        const auto want = tesseract::Settings::instance().message_layout;
        if (!row_renderer_ || want != row_renderer_mode_)
        {
            row_renderer_ = make_row_renderer(want);
            row_renderer_mode_ = want;
        }
    }
};

// ─────────────────────────────────────────────────────────────────────────
// Row layout strategies (see MessageRowRenderer above the Adapter class).
// ─────────────────────────────────────────────────────────────────────────

// MessageRowRenderer defaults that need a complete Adapter (Classic/Bubble
// behaviour; IrcRowRenderer overrides both).

inline std::vector<tk::TextSpan> MessageRowRenderer::emote_spans(const MessageRowData& m,
                                                                 bool revealed, bool dark,
                                                                 const Adapter& ad) const
{
    std::string prefix = "* " + emote_author_name(m) + " ";
    return ad.assemble_emote_spans_(m, revealed, dark, std::move(prefix),
                                    /*italic=*/true, /*force_color=*/false, tk::Color{});
}

inline float MessageRowRenderer::measure_forward_context(const MessageRowData& m,
                                                         tk::LayoutCtx& ctx, float col_w,
                                                         const Adapter& ad) const
{
    return m.forwarded ? ad.forward_line_height_(m, ctx, col_w) : 0.0f;
}

inline float MessageRowRenderer::paint_forward_context(const MessageRowData& m, tk::PaintCtx& ctx,
                                                       float x, float y, float col_w,
                                                       const Adapter& ad) const
{
    return ad.paint_forward_line_(m, ctx, x, y, col_w);
}

inline float MessageRowRenderer::measure_bot_command_context(const MessageRowData& m,
                                                             tk::LayoutCtx& ctx, float col_w,
                                                             const Adapter& ad) const
{
    return m.bot_command_display.empty() ? 0.0f : ad.bot_command_line_height_(m, ctx, col_w);
}

inline float MessageRowRenderer::paint_bot_command_context(const MessageRowData& m,
                                                           tk::PaintCtx& ctx, float x, float y,
                                                           float col_w, const Adapter& ad) const
{
    return ad.paint_bot_command_line_(m, ctx, x, y, col_w);
}

inline float MessageRowRenderer::paint_reply_context(const MessageRowData& m, tk::PaintCtx& ctx,
                                                     float x, float y, float col_w,
                                                     const Adapter& ad) const
{
    return ad.paint_quote_block(m, ctx, x, y, col_w) + kQuoteGapAfter;
}

// The historical layout: avatar in the left gutter, one left-aligned
// full-width body column, no bubble. Pixel-identical to pre-strategy code —
// it is a thin adapter over MessageListView::Adapter's two classic helpers.
class ClassicRowRenderer final : public MessageRowRenderer
{
public:
    float measure(const RowMeasureCtx& mc) override
    {
        return mc.ad.measure_classic_row_(mc);
    }
    void paint(const RowPaintCtx& rp) override
    {
        rp.ad.render_classic_row_(rp);
    }
    const char* name() const override
    {
        return "classic";
    }
};

// Subtle-bubble layout: the local user's messages align right inside a
// faint rounded bubble (avatar dropped); everyone else keeps the left
// avatar column with a bubble behind the body. See MessageRowGeometry.h.
class BubbleRowRenderer final : public MessageRowRenderer
{
public:
    float measure(const RowMeasureCtx& mc) override
    {
        return mc.ad.measure_bubble_row_(mc);
    }
    void paint(const RowPaintCtx& rp) override
    {
        rp.ad.render_bubble_row_(rp);
    }
    const char* name() const override
    {
        return "bubble";
    }

    bool paint_membership_line(std::size_t index, const MessageRowData& m, tk::PaintCtx& ctx,
                               tk::Rect bounds, const Adapter& ad) const override
    {
        if (!system_messages_centered())
        {
            return false;
        }
        ad.paint_centered_system_message_line_(index, m, ctx, bounds);
        return true;
    }
    bool paint_membership_summary(std::size_t start, std::size_t end, tk::PaintCtx& ctx,
                                  tk::Rect bounds, const Adapter& ad) const override
    {
        if (!system_messages_centered())
        {
            return false;
        }
        ad.paint_centered_system_message_summary_(start, end, ctx, bounds);
        return true;
    }
};

// mIRC look-alike: one flat monospaced left-aligned column, every line
// "[HH:MM] <nick> …", per-nick colours, no avatars/bubbles. See IrcFormat.h.
class IrcRowRenderer final : public MessageRowRenderer
{
public:
    float measure(const RowMeasureCtx& mc) override
    {
        return mc.ad.measure_irc_row_(mc);
    }
    void paint(const RowPaintCtx& rp) override
    {
        rp.ad.render_irc_row_(rp);
    }
    const char* name() const override
    {
        return "irc";
    }

    // ── Layout traits ───────────────────────────────────────────────────
    bool monospace_body() const override
    {
        return true;
    }
    bool membership_avatars() const override
    {
        return false;
    }

    std::vector<tk::TextSpan> body_prefix_spans(const MessageRowData& m, bool dark) const override
    {
        if (!bakes_prefix_(m))
        {
            return {};
        }
        return Adapter::irc_prefix_spans_(m, dark ? tk::ThemeMode::Dark : tk::ThemeMode::Light,
                                          prefix_kind_(m));
    }
    std::string body_prefix_key(const MessageRowData& m) const override
    {
        return bakes_prefix_(m) ? Adapter::irc_prefix_plain_(m, prefix_kind_(m)) : std::string{};
    }

    std::vector<tk::TextSpan> emote_spans(const MessageRowData& m, bool revealed, bool dark,
                                          const Adapter& ad) const override
    {
        // Coloured by the row's sender (the forwarder, for a forward): the
        // line starts with their name.
        const tk::Color col = msgirc::nick_color(sender_color_key(m),
                                                 dark ? tk::ThemeMode::Dark : tk::ThemeMode::Light);
        return ad.assemble_emote_spans_(m, revealed, dark,
                                        msgirc::line_prefix(format_hhmm(m.timestamp_ms),
                                                            irc_emote_actor(m),
                                                            msgirc::PrefixKind::Action),
                                        /*italic=*/false, /*force_color=*/true, col);
    }

    bool paint_day_separator(const MessageRowData& m, tk::PaintCtx& ctx, tk::Rect bounds,
                             const Adapter& ad) const override
    {
        ad.paint_irc_system_line_(ctx, bounds, kDaySepH,
                                  "--- " + format_day_label(m.timestamp_ms) + " ---",
                                  ctx.theme.palette.text_muted, /*rule=*/true);
        return true;
    }
    bool paint_read_marker(tk::PaintCtx& ctx, tk::Rect bounds, const Adapter& ad) const override
    {
        ad.paint_irc_system_line_(ctx, bounds, kReadMarkerH,
                                  "--- " + tk::tr("New messages") + " ---",
                                  ctx.theme.palette.accent, /*rule=*/true);
        return true;
    }
    bool paint_membership_line(std::size_t, const MessageRowData& m, tk::PaintCtx& ctx,
                               tk::Rect bounds, const Adapter& ad) const override
    {
        // membership_expanded_phrase already leads with the target name, so
        // just prefix the mIRC "* " action marker + timestamp.
        ad.paint_irc_system_line_(ctx, bounds, kPinnedEventH,
                                  msgirc::timestamp_part(format_hhmm(m.timestamp_ms)) + "* " +
                                      membership_expanded_phrase(m),
                                  ctx.theme.palette.text_muted, /*rule=*/false);
        return true;
    }
    bool paint_membership_summary(std::size_t start, std::size_t end, tk::PaintCtx& ctx,
                                  tk::Rect bounds, const Adapter& ad) const override
    {
        // One "* …" line per distinct action, stamped with the time of
        // that action's first event.
        const auto& msgs = ad.owner_.messages();
        float y = bounds.y;
        for (const auto& run : membership_group_actions(msgs, start, end))
        {
            if (!run.state_type.empty())
            {
                ad.paint_room_name_change(msgs[run.rows.front()], ctx,
                                          {bounds.x, y, bounds.w, kPinnedEventH},
                                          membership_run_phrase(msgs, run));
                y += kPinnedEventH;
                continue;
            }
            ad.paint_irc_system_line_(
                ctx, {bounds.x, y, bounds.w, kPinnedEventH}, kPinnedEventH,
                msgirc::timestamp_part(format_hhmm(msgs[run.rows.front()].timestamp_ms)) + "* " +
                    membership_run_phrase(msgs, run),
                ctx.theme.palette.text_muted, /*rule=*/false);
            y += kPinnedEventH;
        }
        return true;
    }

    float measure_forward_context(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w,
                                  const Adapter& ad) const override
    {
        return m.forwarded ? ad.irc_forward_height_(m, ctx, col_w) : 0.0f;
    }
    float paint_forward_context(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                                float col_w, const Adapter& ad) const override
    {
        return m.forwarded ? ad.paint_irc_forward_(m, ctx, x, y, col_w) : y;
    }

    float measure_bot_command_context(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w,
                                      const Adapter& ad) const override
    {
        return m.bot_command_display.empty() ? 0.0f : ad.irc_bot_command_height_(m, ctx, col_w);
    }
    float paint_bot_command_context(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                                    float col_w, const Adapter& ad) const override
    {
        return m.bot_command_display.empty() ? y : ad.paint_irc_bot_command_(m, ctx, x, y, col_w);
    }

    float measure_reply_context(const MessageRowData& m, tk::LayoutCtx& ctx, float col_w,
                                const Adapter& ad) const override
    {
        return m.has_reply() ? ad.irc_quote_height_(m, ctx, col_w) : 0.0f;
    }
    float paint_reply_context(const MessageRowData& m, tk::PaintCtx& ctx, float x, float y,
                              float col_w, const Adapter& ad) const override
    {
        return ad.paint_irc_quote_(m, ctx, x, y, col_w);
    }

private:
    // The renderer bakes "[HH:MM] <nick> " onto the front of these flat body
    // kinds; Emote goes through emote_spans, everything else gets a
    // standalone prefix line (see Adapter::render_irc_row_).
    static bool bakes_prefix_(const MessageRowData& m)
    {
        using K = MessageRowData::Kind;
        return m.kind == K::Text || m.kind == K::Notice || m.kind == K::Unhandled;
    }
    static msgirc::PrefixKind prefix_kind_(const MessageRowData& m)
    {
        return m.kind == MessageRowData::Kind::Notice ? msgirc::PrefixKind::Notice
                                                      : msgirc::PrefixKind::Message;
    }
};

std::unique_ptr<MessageRowRenderer> make_row_renderer(tesseract::Settings::MessageLayout layout)
{
    using ML = tesseract::Settings::MessageLayout;
    switch (layout)
    {
    case ML::Bubbles:
        return std::make_unique<BubbleRowRenderer>();
    case ML::Irc:
        return std::make_unique<IrcRowRenderer>();
    case ML::Classic:
        break;
    }
    return std::make_unique<ClassicRowRenderer>();
}

// ─────────────────────────────────────────────────────────────────────────
// Scroll-to-bottom pill — floats over the bottom-right corner of the
// message list. Lives in the widget child tree so dispatch_pointer_move
// naturally routes events to it, preventing hover from leaking to rows
// painted beneath the pill.
// ─────────────────────────────────────────────────────────────────────────

struct ScrollPillWidget : tk::Widget
{
    bool pressed_ = false;
    std::function<void()> on_clicked;

    void set_bounds(tk::Rect b)
    {
        bounds_ = b;
    }

    bool on_pointer_move(tk::Point) override
    {
        return true;
    }
    bool on_pointer_down(tk::Point) override
    {
        pressed_ = true;
        return true;
    }
    void on_pointer_up(tk::Point, bool inside) override
    {
        bool was = std::exchange(pressed_, false);
        if (was && inside && on_clicked)
        {
            on_clicked();
        }
    }
    void on_pointer_leave() override
    {
        pressed_ = false;
    }
    tk::Size measure(tk::LayoutCtx&, tk::Size s) override
    {
        return s;
    }
    void arrange(tk::LayoutCtx&, tk::Rect b) override
    {
        bounds_ = b;
    }

    void paint(tk::PaintCtx& ctx) override
    {
        constexpr float kSz = 36.0f;
        auto bg = pressed_ ? ctx.theme.palette.subtle_pressed : ctx.theme.palette.chrome_bg;
        ctx.canvas.fill_rounded_rect(bounds_, kSz * 0.5f, bg);
        ctx.canvas.stroke_rounded_rect(bounds_, kSz * 0.5f, ctx.theme.palette.border, 1.0f);
        ic_arrow_.draw(ctx.canvas, ctx.factory, kArrowDownSvg, bounds_, 18.0f,
                       ctx.theme.palette.text_primary);
    }

    tk::IconCache ic_arrow_;
};

// ─────────────────────────────────────────────────────────────────────────
// "Jump to first unread" pill — floats top-centre while the "New messages"
// divider is above the viewport. The label half jumps; the trailing × half
// dismisses it for this room visit. A child widget for the same reason as
// ScrollPillWidget: hover over it must not leak to the rows beneath.
// ─────────────────────────────────────────────────────────────────────────

constexpr float kUnreadPillH = 28.0f;
constexpr float kUnreadPillPadX = 10.0f;
constexpr float kUnreadPillIconPx = 14.0f;
constexpr float kUnreadPillGap = 6.0f;
constexpr float kUnreadPillCloseW = 26.0f;

struct UnreadPillWidget : tk::Widget
{
    enum class Part
    {
        None,
        Jump,
        Dismiss
    };
    Part pressed_ = Part::None;
    Part hovered_ = Part::None;
    std::function<void()> on_jump;
    std::function<void()> on_dismiss;

    // Pill width for the label, measured with the same layout paint()
    // draws (built once, dropped on a theme change).
    float width_for(tk::CanvasFactory& factory)
    {
        float w = kUnreadPillPadX + kUnreadPillIconPx + kUnreadPillGap + kUnreadPillCloseW;
        if (const tk::TextLayout* lo = label(factory))
        {
            w += lo->measure().w;
        }
        return w;
    }

    void set_bounds(tk::Rect b)
    {
        bounds_ = b;
    }

    // `local` is relative to the pill's top-left, as pointer callbacks get it.
    Part part_at(tk::Point local) const
    {
        if (local.x < 0 || local.x >= bounds_.w || local.y < 0 || local.y >= bounds_.h)
        {
            return Part::None;
        }
        return local.x >= bounds_.w - kUnreadPillCloseW ? Part::Dismiss : Part::Jump;
    }

    bool on_pointer_move(tk::Point p) override
    {
        if (const Part part = part_at(p); part != hovered_)
        {
            hovered_ = part;
            if (auto* h = host())
            {
                h->request_repaint();
            }
        }
        return true; // also swallows hover so it can't leak to rows below
    }
    bool on_pointer_down(tk::Point p) override
    {
        pressed_ = part_at(p);
        if (auto* h = host())
        {
            h->request_repaint();
        }
        return true;
    }
    void on_pointer_up(tk::Point p, bool inside) override
    {
        const Part was = std::exchange(pressed_, Part::None);
        if (auto* h = host())
        {
            h->request_repaint();
        }
        if (!inside || was == Part::None || part_at(p) != was)
        {
            return;
        }
        if (was == Part::Jump && on_jump)
        {
            on_jump();
        }
        else if (was == Part::Dismiss && on_dismiss)
        {
            on_dismiss();
        }
    }
    void on_pointer_leave() override
    {
        pressed_ = Part::None;
        hovered_ = Part::None;
        if (auto* h = host())
        {
            h->request_repaint();
        }
    }
    tk::Size measure(tk::LayoutCtx&, tk::Size s) override
    {
        return s;
    }
    void arrange(tk::LayoutCtx&, tk::Rect b) override
    {
        bounds_ = b;
    }

    void paint(tk::PaintCtx& ctx) override
    {
        const auto& pal = ctx.theme.palette;
        const float r = kUnreadPillH * 0.5f;
        ctx.canvas.fill_rounded_rect(bounds_, r, pal.chrome_bg);
        // Pressed/hover tint per half, clipped to the pill's own shape by
        // drawing the same rounded rect inside a half-width clip.
        auto tint_part = [&](Part part, tk::Color c)
        {
            const float split = bounds_.x + bounds_.w - kUnreadPillCloseW;
            tk::Rect clip = part == Part::Jump
                                ? tk::Rect{bounds_.x, bounds_.y, split - bounds_.x, bounds_.h}
                                : tk::Rect{split, bounds_.y, kUnreadPillCloseW, bounds_.h};
            tk::ClipScope part_clip(ctx.canvas, clip);
            ctx.canvas.fill_rounded_rect(bounds_, r, c);
        };
        if (pressed_ != Part::None)
        {
            tint_part(pressed_, pal.subtle_pressed);
        }
        else if (hovered_ != Part::None)
        {
            tint_part(hovered_, pal.subtle_hover);
        }
        ctx.canvas.stroke_rounded_rect(bounds_, r, pal.border, 1.0f);

        float x = bounds_.x + kUnreadPillPadX;
        ic_arrow_.draw(ctx.canvas, ctx.factory, kArrowUpSvg,
                       {x, bounds_.y, kUnreadPillIconPx, bounds_.h}, kUnreadPillIconPx,
                       pal.text_primary);
        x += kUnreadPillIconPx + kUnreadPillGap;
        if (const tk::TextLayout* lo = label(ctx.factory))
        {
            const tk::Size sz = lo->measure();
            ctx.canvas.draw_text(*lo, {x, bounds_.y + (bounds_.h - sz.h) * 0.5f}, pal.text_primary);
        }
        ic_close_.draw(ctx.canvas, ctx.factory, kCloseSvg,
                       {bounds_.x + bounds_.w - kUnreadPillCloseW, bounds_.y,
                        kUnreadPillCloseW - 4.0f, bounds_.h},
                       kUnreadPillIconPx, pal.text_secondary);
    }

    void on_theme_changed(const tk::Theme&) override
    {
        label_.reset(); // font scale may have changed
    }

    tk::IconCache ic_arrow_;
    tk::IconCache ic_close_;

private:
    const tk::TextLayout* label(tk::CanvasFactory& factory)
    {
        if (!label_)
        {
            tk::TextStyle st{};
            st.role = tk::FontRole::Small;
            st.wrap = false;
            label_ = factory.build_text(tk::tr("Jump to first unread"), st);
        }
        return label_.get();
    }

    std::unique_ptr<tk::TextLayout> label_;
};

// ─────────────────────────────────────────────────────────────────────────

MessageListView::~MessageListView()
{
    // Invalidate the liveness sentinel BEFORE any member is torn down. Deferred
    // UI-thread callbacks (post_delayed_ timers, async media-fetch results)
    // capture a weak handle and bail before touching `this`. (The inline
    // video players own their own sentinel inside video_playlist_.)
    // Invalidating here — rather than relying on the sentinel's own
    // destruction at the end of member teardown — closes the window in which
    // a callback could observe a half-destroyed object while earlier-declared
    // members are still being destroyed.
    invalidate_weak_self();
}

MessageListView::MessageListView() : adapter_(std::make_unique<Adapter>(*this))
{
    set_adapter(adapter_.get());
    // A room switch shows the cached tail immediately and back-paginates only on
    // scroll (Element X behaviour) — never auto-fill a partly-filled viewport
    // with a /messages gap resolution. And when the cached tail is shorter than
    // the viewport, pin it to the bottom (empty space above) as chat expects.
    set_autofill_only_when_empty(true);
    set_anchor_content_bottom(true);
    on_row_clicked = [this](int idx)
    {
        if (idx < 0 || static_cast<std::size_t>(idx) >= messages_.size())
        {
            return;
        }
        if (on_message_clicked)
        {
            on_message_clicked(messages_[idx].event_id);
        }
    };

    // Wire the location-map panner to MessageListView's (later-assigned)
    // callbacks through indirection so RoomView's assignment of the public
    // tile/tooltip callbacks and set_image_provider() are picked up.
    map_panner_.set_tile_image_provider(
        [this](const std::string& key) -> const tk::Image*
        {
            // Map tiles are never animated: always play.
            return image_provider_ ? image_provider_(key, true) : nullptr;
        });
    map_panner_.set_tile_request(
        [this](int z, int x, int y)
        {
            if (on_tile_needed)
            {
                on_tile_needed(z, x, y);
            }
        });
    map_panner_.set_tooltip_callbacks(
        [this](std::string text, tk::Rect anchor)
        {
            if (host_)
            {
                host_->show_tooltip(&map_panner_, std::move(text), anchor);
            }
        },
        [this]
        {
            if (host_)
            {
                host_->hide_tooltip(&map_panner_);
            }
        });

    // The preview card draws its thumbnail via the same image provider as the
    // rest of the timeline. Wire it through indirection so RoomView's later
    // set_image_provider() is reflected (matching the historical live read of
    // image_provider_ inside the card paint).
    previews_.set_image_provider(
        [this](const std::string& k) -> const tk::Image*
        {
            // URL-preview thumbnails have no hover surface: always play.
            return image_provider_ ? image_provider_(k, true) : nullptr;
        });

    previews_.set_row_hidden_predicate(
        [this](const MessageRowData& m)
        {
            return media_hidden_ && !m.event_id.empty() && media_hidden_(m.event_id, m.is_own);
        });

    // Wire the room-switch gate keeper through indirection so RoomView's
    // later assignment of the providers / repaint / post_delayed callbacks is
    // always reflected. The keeper owns the gate state machine; this view
    // drives evaluate()/try_reveal() from paint().
    room_switch_gate_.set_providers(
        [this](const std::string& k) -> const tk::Image*
        {
            // Room-switch reveal snapshot: always play.
            return image_provider_ ? image_provider_(k, true) : nullptr;
        },
        [this](const std::string& url) -> const UrlPreviewData*
        {
            return previews_.lookup(url);
        });
    room_switch_gate_.set_avatar_provider(
        [this](const std::string& mxc) -> const tk::Image*
        {
            return avatar_provider_ ? avatar_provider_(mxc) : nullptr;
        });
    room_switch_gate_.set_scroll_callbacks(
        [this](const std::string& event_id)
        {
            scroll_to_event_id(event_id);
        },
        [this]
        {
            scroll_to_bottom();
        });
    room_switch_gate_.set_post_delayed(
        [this](int ms, std::function<void()> cb)
        {
            if (post_delayed_)
            {
                post_delayed_(ms, std::move(cb));
            }
        });
    room_switch_gate_.set_repaint(
        [this]
        {
            if (request_repaint_)
            {
                request_repaint_();
            }
        });
    room_switch_gate_.set_alive(weak_flag());

    auto pw = std::make_unique<ScrollPillWidget>();
    scroll_pill_ = pw.get();
    scroll_pill_->set_visible(false);
    scroll_pill_->on_clicked = [this]
    {
        if (historical_mode_ && on_return_to_live)
        {
            on_return_to_live();
        }
        else
        {
            scroll_to_bottom();
        }
    };
    add_child(std::move(pw));

    auto uw = std::make_unique<UnreadPillWidget>();
    unread_pill_ = uw.get();
    unread_pill_->set_visible(false);
    unread_pill_->on_jump = [this]
    {
        jump_to_first_unread();
    };
    unread_pill_->on_dismiss = [this]
    {
        unread_pill_dismissed_ = true;
        if (request_repaint_)
        {
            request_repaint_();
        }
    };
    add_child(std::move(uw));

    // "View older messages" — a real button, positioned over the
    // start-of-timeline row at paint time (see paint()).
    auto pl = tk::create_widget<tk::Button>(this, tk::tr("View older messages"),
                                            std::function<void()>{}, tk::Button::Variant::Link);
    pl->set_on_click(
        [this]
        {
            if (on_open_predecessor)
            {
                on_open_predecessor();
            }
        });
    pl->set_visible(false);
    predecessor_link_ = add_child(std::move(pl));
}

void MessageListView::set_predecessor_available(bool available)
{
    if (predecessor_available_ == available)
    {
        return;
    }
    predecessor_available_ = available;
    if (!available && predecessor_link_)
    {
        predecessor_link_->set_visible(false);
    }
    // The start-of-timeline row changes height.
    invalidate_data();
}

std::optional<MessageListView::StickerHit> MessageListView::sticker_hit_at(tk::Point world) const
{
    // Sticker geometry is recorded by paint_row in world coordinates each
    // paint pass. We linearly search — a sticker viewport rarely exceeds
    // a handful of visible rows so a hash lookup by point isn't worth it.
    for (const auto& [event_id, hit] : sticker_geom_)
    {
        if (world.x >= hit.world_rect.x && world.y >= hit.world_rect.y &&
            world.x < hit.world_rect.x + hit.world_rect.w &&
            world.y < hit.world_rect.y + hit.world_rect.h)
        {
            return hit;
        }
    }
    return std::nullopt;
}

std::optional<MessageListView::ImageHit> MessageListView::image_hit_at(tk::Point world) const
{
    for (const auto& [eid, hit] : image_geom_)
    {
        if (world.x >= hit.world_rect.x && world.y >= hit.world_rect.y &&
            world.x < hit.world_rect.x + hit.world_rect.w &&
            world.y < hit.world_rect.y + hit.world_rect.h)
        {
            return hit;
        }
    }
    return std::nullopt;
}

std::optional<MessageListView::VideoHit> MessageListView::video_hit_at(tk::Point world) const
{
    for (const auto& [eid, hit] : video_geom_)
    {
        if (world.x >= hit.world_rect.x && world.y >= hit.world_rect.y &&
            world.x < hit.world_rect.x + hit.world_rect.w &&
            world.y < hit.world_rect.y + hit.world_rect.h)
        {
            return hit;
        }
    }
    return std::nullopt;
}

std::optional<MessageListView::GalleryItemHit>
MessageListView::gallery_item_hit_at(tk::Point world) const
{
    for (const auto& [key, hit] : gallery_item_geom_)
    {
        if (rect_contains(hit.world_rect, world))
        {
            return hit;
        }
    }
    return std::nullopt;
}

std::optional<MessageListView::FileHit> MessageListView::file_hit_at(tk::Point world) const
{
    for (const auto& [eid, hit] : file_geom_)
    {
        if (world.x >= hit.world_rect.x && world.y >= hit.world_rect.y &&
            world.x < hit.world_rect.x + hit.world_rect.w &&
            world.y < hit.world_rect.y + hit.world_rect.h)
        {
            return hit;
        }
    }
    return std::nullopt;
}

void MessageListView::set_messages(std::vector<MessageRowData> msgs, bool room_switch)
{
    // The new room's content has arrived — leave the room-switch loading state
    // (clean background + delayed spinner) and bump the epoch so any pending
    // delayed-spinner timer from the switch is neutralised. The gate armed below
    // takes over from here for height-stability holding.
    if (switch_loading_)
    {
        switch_loading_ = false;
        switch_spinner_due_ = false;
        ++switch_epoch_;
    }
    // Defence-in-depth: any timeline reset cancels a pending nav-load overlay.
    if (nav_loading_)
    {
        nav_loading_ = false;
        nav_spinner_due_ = false;
        ++nav_epoch_;
    }
    // Defence-in-depth: a room switch invalidates any carried-over pagination
    // spinner state from the previous room (the new room's shell path manages
    // its own paginating flag via set_paginating()).
    if (room_switch && paginating_)
    {
        paginating_ = false;
    }

    // Defence-in-depth: drop any in-thread replies. The main timeline
    // shows only top-level events + thread roots; in-thread replies are
    // rendered in the ThreadPanel. ShellBase already routes inserts away
    // from this view, but we strip again here in case a caller bypasses
    // that path (tests, future code).
    msgs.erase(std::remove_if(msgs.begin(), msgs.end(),
                              [](const MessageRowData& m)
                              {
                                  return !m.thread_root_id.empty();
                              }),
               msgs.end());

    video_playlist_.clear();
    // What the reader opened or selected survives a reset of the same room:
    // event ids are stable.
    if (room_switch)
    {
        spoilers_.clear();
        code_blocks_.clear();
        membership_groups_.clear();
    }
    // NB: do NOT clear link_cache_ here. It is the content-addressed body-text
    // layout cache (keyed by {width, theme, revealed, hash_body}), so retaining
    // it across a room switch lets a return to a previously-viewed room reuse
    // the already-shaped bodies instead of re-shaping every visible line; its
    // 128-entry LRU bounds memory. The adapter's layout_cache_ below is
    // index-aligned to messages_, so it must still be cleared on a full replace.
    adapter_->clear_layout_cache();
    suppress_read_marker_ = false;
    watched_arrivals_.clear();
    unread_scan_dirty_();
    if (room_switch)
    {
        sel_.reset();
        sel_is_dragging_ = false;
        press_sel_ = false;
        selection_started_notified_ = false;
    }
    pending_scroll_event_id_.clear();
    // Don't let an in-flight jump flash bleed into a different room's
    // freshly loaded rows.
    jump_highlight_event_id_.clear();
    jump_highlight_fade_.reset(0.0f);
    if (room_switch)
    {
        // Discard any voice/audio play armed in the previous room so a clip
        // whose fetch is still in flight can't auto-start here.
        media_.reset_pending_play();
        // Stop a clip that is actively playing in the previous room — only
        // discarding the *pending* state above (see reset_pending_play) left
        // an already-started voice/audio clip playing indefinitely behind
        // the newly-shown room.
        media_.stop_active_playback();
        // Do NOT clear pinned_event_ids_/can_pin_/can_redact_others_ here:
        // ShellBase already pushed the new room's correct values via
        // set_pinned_event_ids() / set_can_pin() / set_can_redact_others()
        // (refresh_pinned_for_current_room_(), called synchronously on room
        // switch, before this async timeline-reset callback can land).
        // Clearing them here would clobber that correct state back to "no
        // pin/redact permission, nothing pinned" until the next unrelated
        // room-list refresh happens to run.
        for (const auto& r : msgs)
        {
            r.reset_body_hash();
            arm_live_location_expiry_(r);
        }
        messages_ = std::move(msgs);
        invalidate_data();
        scroll_to_bottom();
    }
    else
    {
        // Backfill: capture the scroll anchor against the *current* model
        // before swapping, so the row the user is looking at is located by key
        // before its index shifts under the prepended history. The swap lives
        // inside the lambda; arrange() restores the anchor once the new heights
        // are measured.
        preserve_top_through(
            [&]
            {
                for (const auto& r : msgs)
                {
                    r.reset_body_hash();
                    arm_live_location_expiry_(r);
                }
                messages_ = std::move(msgs);
                invalidate_data();
            });
    }
    // Start inline players for animated video rows near the bottom (most
    // recently received), up to the cap.
    for (auto it = messages_.rbegin(); it != messages_.rend(); ++it)
    {
        if (video_playlist_.size() >= TimelineVideoPlaylist::kMaxInlinePlayers)
        {
            break;
        }
        if (it->kind == MessageRowData::Kind::Video && (it->video_autoplay || it->video_gif))
        {
            start_inline_video(*it);
        }
    }

    if (messages_.empty())
    {
        room_switch_gate_.clear();
        return; // nothing to show, nothing to gate
    }
    if (!room_switch)
    {
        // A same-room reset (subscribe_room's initial snapshot followed by
        // paginate_back_with_status's refill) can land while the gate armed
        // by the original switch is still pending — re-arm rather than
        // tearing it down, so an unresolved dependency still holds the list.
        // No-op if no gate is active (ordinary backfill on an
        // already-revealed room).
        room_switch_gate_.reset_within_switch();
        return;
    }
    // Supersede any prior gate (rapid re-switch) and arm a fresh gate + its
    // 400ms timeout fallback. Dependencies are collected on the first paint
    // (the visible band needs a measure pass).
    room_switch_gate_.begin_room_switch();
}

void MessageListView::begin_focused_gate(const std::string& focus_event_id)
{
    room_switch_gate_.set_focus_event(focus_event_id);
}

bool MessageListView::edit_last_own()
{
    if (!on_edit_requested)
    {
        return false;
    }
    // Newest first. Same editability rule as the hover ✏ button: own,
    // editable kind, fully sent (not a Sending/Failed local echo), real id.
    for (auto it = messages_.rbegin(); it != messages_.rend(); ++it)
    {
        const MessageRowData& m = *it;
        // A forward can't be edited (MSC4553): receivers ignore the edit.
        if (m.is_own && is_editable_kind(m.kind) && !m.forwarded &&
            m.pending_state == MessageRowData::PendingState::None && !m.event_id.empty())
        {
            on_edit_requested(m.event_id, m.body, m.kind != MessageRowData::Kind::Text);
            return true;
        }
    }
    return false;
}

void MessageListView::set_post_delayed(std::function<void(int, std::function<void()>)> f)
{
    post_delayed_ = std::move(f);
}

void MessageListView::insert_message(std::size_t index, MessageRowData msg)
{
    // Defence-in-depth: drop in-thread replies (handled by ThreadPanel).
    if (!msg.thread_root_id.empty())
    {
        return;
    }
    index = std::min(index, messages_.size());
    msg.reset_body_hash();

    const bool animated =
        msg.kind == MessageRowData::Kind::Video && (msg.video_autoplay || msg.video_gif);

    arm_live_location_expiry_(msg);
    unread_scan_dirty_();
    const bool at_bottom = scroll_y() + bounds().h + 1.0f >= content_height();
    bool suppress_flipped = false;
    if (!is_virtual_event(msg.kind))
    {
        suppress_flipped = suppress_read_marker_for_insert_(index, at_bottom, msg.event_id);
    }
    else if (msg.kind == MessageRowData::Kind::ReadMarker && !suppress_read_marker_ &&
             marker_above_watched_arrival_(index))
    {
        // The SDK places the marker (m.fully_read is deferred) right above
        // a message the user watched arrive: don't show "New messages"
        // over something already seen. The deferred m.fully_read moves it
        // on, and remove_message() lifts this.
        suppress_read_marker_ = true;
        suppress_flipped = true;
    }

    // Insertion at (or past) the end is an append: follow the live tail
    // when the user is already pinned there.
    if (index == messages_.size())
    {
        if (animated)
        {
            start_inline_video(msg);
        }
        messages_.push_back(std::move(msg));
        insert_row(messages_.size() - 1); // targeted: only the new tail row
        if (suppress_flipped)
        {
            // Flipping suppress_read_marker_ (or giving an empty divider
            // content to sit above) changes every row's is_cont skip-over
            // and the read marker's height — a global effect the targeted
            // insert above cannot cover.
            invalidate_data();
        }
        if (at_bottom)
        {
            scroll_to_bottom();
        }
        return;
    }

    // Insertion above (or at) the viewport's first visible row: anchor
    // the existing rows so the user's visual position stays put. For
    // mid-viewport inserts the same preserve-top math is a benign no-op
    // (the row the user is looking at stays under their cursor because
    // its row offset shifts by the new row's height, which is what
    // preserve_top_through compensates for).
    if (animated)
    {
        start_inline_video(msg);
    }
    adapter_->insert_layout_cache_at(index);
    preserve_top_through(
        [&]
        {
            messages_.insert(messages_.begin() + index, std::move(msg));
            insert_row(index); // targeted: re-measure only the inserted gap
            if (suppress_flipped)
            {
                invalidate_data(); // global read-marker effect
            }
        });
}

void MessageListView::update_message(std::size_t index, MessageRowData msg)
{
    // Defence-in-depth: in-thread replies don't live in this view.
    if (!msg.thread_root_id.empty())
    {
        return;
    }
    if (index == kRowByEventId)
    {
        const auto it = std::find_if(messages_.begin(), messages_.end(),
                                     [&msg](const MessageRowData& row)
                                     {
                                         return row.event_id == msg.event_id;
                                     });
        index = static_cast<std::size_t>(it - messages_.begin());
    }
    if (index >= messages_.size())
    {
        return;
    }
    // A local echo that just failed to send: say so (the row's red marker
    // is visual only).
    if (msg.pending_state == MessageRowData::PendingState::Failed &&
        messages_[index].pending_state != MessageRowData::PendingState::Failed && host())
    {
        const std::string why = failed_send_reason_(msg);
        host()->announce(why.empty() ? tk::tr("Message not sent")
                                     : tk::trf(tk::tr("Message not sent: {0}"), {why}),
                         tk::Host::Politeness::Assertive);
    }
    if (msg.kind == MessageRowData::Kind::ReadMarker)
    {
        suppress_read_marker_ = false;
    }
    unread_scan_dirty_();
    // A resolved quote releases this row's room-switch-gate entry (keyed by
    // the reply row's own event_id). Done here rather than by each caller so
    // every list — main timeline, thread panel, pop-outs — gets it; the
    // thread paths never called notify_reply_ready, so a thread with a reply
    // in view always waited out the gate's full timeout.
    if (!msg.in_reply_to_id.empty() && !msg.in_reply_to_sender_name.empty())
    {
        room_switch_gate_.notify_loaded(msg.event_id);
    }
    // Copy, not reference: messages_[index] is reassigned below.
    const std::string old_eid = messages_[index].event_id;
    // A read marker moving (in or out of this row) flips suppress_read_marker_
    // and the is_cont skip-over logic for *other* rows, so it needs a full
    // rebuild rather than a targeted one.
    const bool touches_read_marker = msg.kind == MessageRowData::Kind::ReadMarker ||
                                     messages_[index].kind == MessageRowData::Kind::ReadMarker;
    const bool was_animated = messages_[index].kind == MessageRowData::Kind::Video &&
                              (messages_[index].video_autoplay || messages_[index].video_gif);
    const bool now_animated =
        msg.kind == MessageRowData::Kind::Video && (msg.video_autoplay || msg.video_gif);
    // Erase the old player when it no longer applies — also when the
    // event_id changed, otherwise the old keyed player would leak (and
    // could exceed the inline-player cap for the view's lifetime).
    if ((was_animated && !now_animated) || old_eid != msg.event_id)
    {
        video_playlist_.drop(old_eid);
    }
    // On a local-echo -> remote event_id swap, drop the body-layout cache entry
    // keyed by the old id so it doesn't occupy an LRU slot (the new layout will
    // be cached under msg.event_id).
    if (old_eid != msg.event_id)
    {
        link_cache_.invalidate(old_eid);
    }
    if (now_animated && !video_playlist_.has(msg.event_id))
    {
        start_inline_video(msg);
    }
    adapter_->invalidate_layout_cache_at(index);

    // Detect Sending → None transition for own messages: set just_sent and
    // schedule a 2-second timer to clear it.
    using PS = MessageRowData::PendingState;
    const bool was_sending = messages_[index].pending_state == PS::Sending;
    const bool now_none = msg.pending_state == PS::None;
    if (was_sending && now_none && messages_[index].is_own)
    {
        msg.just_sent = true;
        if (on_just_sent)
        {
            on_just_sent(msg.event_id);
        }
        if (post_delayed_)
        {
            const std::string eid = msg.event_id;
            post_delayed_(kJustSentHighlightMs, guarded(
                                                    [this, eid]
                                                    {
                                                        clear_just_sent(eid);
                                                    }));
        }
    }

    msg.map_viewport = next_map_viewport(messages_[index], msg);
    msg.map_viewport_touched = messages_[index].map_viewport_touched &&
                               msg.kind == MessageRowData::Kind::Location &&
                               messages_[index].event_id == msg.event_id;
    arm_live_location_expiry_(msg);
    msg.reset_body_hash();
    messages_[index] = std::move(msg);
    if (touches_read_marker)
    {
        invalidate_data(); // global effect — full rebuild
    }
    else
    {
        invalidate_row(index); // targeted: this row + its dependency span
    }
}

std::string MessageListView::failed_send_reason_(const MessageRowData& m) const
{
    std::string why = send_block::reason(m.pending_error, m.pending_error_users, user_name_for);
    return why.empty() ? m.pending_error : why;
}

void MessageListView::clear_just_sent(const std::string& event_id)
{
    for (auto& row : messages_)
    {
        if (row.event_id == event_id && row.just_sent)
        {
            row.just_sent = false;
            invalidate_data();
            return;
        }
    }
}

void MessageListView::remove_message(std::size_t index)
{
    if (index >= messages_.size())
    {
        return;
    }
    video_playlist_.drop(messages_[index].event_id);
    adapter_->erase_layout_cache_at(index);
    unread_scan_dirty_();
    // The SDK moves the read marker by removing and re-inserting it, which
    // only happens once m.fully_read has moved: whatever suppression was
    // waiting on the catch-up is over.
    const bool marker_removed = messages_[index].kind == MessageRowData::Kind::ReadMarker &&
                                std::exchange(suppress_read_marker_, false);
    preserve_top_through(
        [&]
        {
            messages_.erase(messages_.begin() + index);
            erase_row(index); // targeted: re-measure only around the gap
            if (marker_removed)
            {
                invalidate_data(); // global read-marker effect
            }
        });
}

bool MessageListView::suppress_read_marker_for_insert_(std::size_t index, bool at_bottom,
                                                       const std::string& event_id)
{
    // Arriving at the live tail while the user is pinned there: the SDK
    // inserts the read marker right above this row next (m.fully_read is
    // deferred), and insert_message() suppresses it.
    const bool watched = at_bottom && !historical_mode_ && index >= messages_.size();
    if (watched)
    {
        note_watched_arrival_(event_id);
    }
    // An existing marker is affected only when this real row lands after one
    // that currently has nothing real after it (drawn as nothing).
    int marker = -1;
    for (int i = static_cast<int>(messages_.size()) - 1; i >= 0; --i)
    {
        const auto kind = messages_[static_cast<std::size_t>(i)].kind;
        if (kind == MessageRowData::Kind::ReadMarker)
        {
            marker = i;
            break;
        }
        if (!is_virtual_event(kind))
        {
            return false; // no marker, or one already showing: keep it
        }
    }
    if (marker < 0 || std::cmp_less_equal(index, marker) || suppress_read_marker_)
    {
        return false;
    }
    // The empty marker gains content: hidden above a watched row, otherwise
    // re-measured to show.
    suppress_read_marker_ = watched;
    return true;
}

void MessageListView::note_watched_arrival_(const std::string& event_id)
{
    if (event_id.empty())
    {
        return;
    }
    // Only the newest few matter: the SDK places the marker above the
    // first unread arrival right after it lands.
    constexpr std::size_t kMaxWatched = 64;
    if (watched_arrivals_.size() >= kMaxWatched)
    {
        watched_arrivals_.erase(watched_arrivals_.begin());
    }
    watched_arrivals_.push_back(event_id);
}

bool MessageListView::marker_above_watched_arrival_(std::size_t index) const
{
    for (std::size_t j = index; j < messages_.size(); ++j)
    {
        if (is_virtual_event(messages_[j].kind))
        {
            continue;
        }
        const std::string& eid = messages_[j].event_id;
        return !eid.empty() && std::find(watched_arrivals_.begin(), watched_arrivals_.end(), eid) !=
                                   watched_arrivals_.end();
    }
    return false;
}

void MessageListView::arm_live_location_expiry_(const MessageRowData& m)
{
    if (!post_delayed_ || m.kind != MessageRowData::Kind::Location)
    {
        return;
    }
    const std::uint64_t now = live_now_ms();
    const auto phase = live_location_phase(m, now);
    if (phase != LiveLocationPhase::Live && phase != LiveLocationPhase::Waiting)
    {
        return;
    }
    const std::string key = m.event_id + ":" + std::to_string(m.location_live_expires_ms);
    if (live_expiry_armed_.contains(key) || live_expiry_armed_.size() >= kMaxArmedLiveExpiryTimers)
    {
        return; // already armed, or the view's timers are full
    }
    live_expiry_armed_.insert(key);
    // phase is Live/Waiting so now < expires. Each timer waits at most an hour:
    // the expiry callback re-arms for the rest, so a long share never parks one
    // timer for days (a Windows post_delayed is a thread that sleeps the whole time).
    const std::uint64_t remaining = m.location_live_expires_ms - now;
    const int delay =
        static_cast<int>(std::clamp<std::uint64_t>(remaining, 1, kMaxLiveExpiryTimerMs));
    const std::string eid = m.event_id;
    post_delayed_(delay, guarded(
                             [this, eid, key]
                             {
                                 live_expiry_armed_.erase(key);
                                 for (std::size_t i = 0; i < messages_.size(); ++i)
                                 {
                                     if (messages_[i].event_id == eid)
                                     {
                                         // A share longer than INT_MAX ms re-arms here.
                                         const auto& row = messages_[i];
                                         adapter_->invalidate_layout_cache_at(i);
                                         invalidate_row(i);
                                         arm_live_location_expiry_(row);
                                         break;
                                     }
                                 }
                                 // A slot is free again: arm the live shares the cap left out.
                                 for (const auto& other : messages_)
                                 {
                                     if (live_expiry_armed_.size() >= kMaxArmedLiveExpiryTimers)
                                     {
                                         break;
                                     }
                                     if (other.kind == MessageRowData::Kind::Location &&
                                         other.event_id != eid)
                                     {
                                         arm_live_location_expiry_(other);
                                     }
                                 }
                             }));
}

void MessageListView::append_message(MessageRowData msg)
{
    insert_message(messages_.size(), std::move(msg));
}

void MessageListView::set_dimmed(bool dimmed)
{
    if (dimmed_ == dimmed)
    {
        return;
    }
    dimmed_ = dimmed;
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::set_side_panel_open(bool open)
{
    if (side_panel_open_ == open)
    {
        return;
    }
    side_panel_open_ = open;
    // Only the Bubbles layout lays rows out differently while a panel is open.
    if (tesseract::Settings::instance().message_layout ==
        tesseract::Settings::MessageLayout::Bubbles)
    {
        on_display_prefs_changed();
    }
}

void MessageListView::set_highlighted_event(const std::string& event_id)
{
    if (highlighted_event_id_ == event_id)
    {
        return;
    }
    highlighted_event_id_ = event_id;
    if (request_repaint_)
    {
        request_repaint_();
    }
}

bool MessageListView::reply_jump_available_(const MessageRowData& m)
{
    return m.has_reply() &&
           (!m.in_reply_to_deleted || tesseract::Settings::instance().show_deleted_messages);
}

bool MessageListView::jump_to_reply_original_(const std::string& reply_event_id)
{
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        if (messages_[i].event_id != reply_event_id)
        {
            continue;
        }
        const std::string orig_id = messages_[i].in_reply_to_id;
        if (orig_id.empty() || !reply_jump_available_(messages_[i]))
        {
            return false;
        }
        for (std::size_t j = 0; j < messages_.size(); ++j)
        {
            if (messages_[j].event_id == orig_id)
            {
                scroll_to_index(static_cast<int>(j));
                start_jump_highlight(orig_id);
                return true;
            }
        }
        if (on_scroll_to_original)
        {
            on_scroll_to_original(orig_id);
            return true;
        }
        return false;
    }
    return false;
}

bool MessageListView::open_link_(const std::string& url) const
{
    // A matrix.to user link is a mention pill — open the profile panel
    // instead of a browser.
    const std::string uid = mention_user_id_from_url(url);
    if (!uid.empty() && on_mention_clicked)
    {
        on_mention_clicked(uid);
        return true;
    }
    if (on_link_clicked)
    {
        on_link_clicked(url);
        return true;
    }
    return false;
}

void MessageListView::start_jump_highlight(const std::string& event_id)
{
    if (event_id.empty())
    {
        return;
    }
    jump_highlight_event_id_ = event_id;
    jump_highlight_fade_.reset(0.0f);
    jump_highlight_fade_.set_target(1.0f);
    if (request_repaint_)
    {
        request_repaint_();
    }
    if (post_delayed_)
    {
        post_delayed_(static_cast<int>(kJumpHighlightFadeInMs) + kJumpHighlightHoldMs,
                      guarded(
                          [this, event_id]
                          {
                              // A newer jump superseded this one — don't fade
                              // out the wrong row's tween.
                              if (jump_highlight_event_id_ != event_id)
                              {
                                  return;
                              }
                              jump_highlight_fade_.set_target(0.0f);
                              if (request_repaint_)
                              {
                                  request_repaint_();
                              }
                          }));
    }
}

void MessageListView::set_search_matches(std::unordered_set<std::string> ids)
{
    if (ids == search_match_ids_)
    {
        return;
    }
    search_match_ids_ = std::move(ids);
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::clear_search_matches()
{
    if (search_match_ids_.empty())
    {
        return;
    }
    search_match_ids_.clear();
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::set_pinned_event_ids(std::unordered_set<std::string> ids)
{
    if (pinned_event_ids_ == ids)
    {
        return;
    }
    pinned_event_ids_ = std::move(ids);
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::set_can_pin(bool can_pin)
{
    if (can_pin_ == can_pin)
    {
        return;
    }
    can_pin_ = can_pin;
    if (request_repaint_)
    {
        request_repaint_();
    }
}

bool MessageListView::poll_interactive_(const MessageRowData& m) const
{
    return poll_card_interactive(m, static_cast<bool>(on_poll_vote));
}

bool MessageListView::poll_end_shown_(const MessageRowData& m) const
{
    return poll_interactive_(m) && poll_show_end_button(m, can_redact_others_) &&
           static_cast<bool>(on_poll_end_requested);
}

void MessageListView::fire_poll_hit_(const PollCardDisplay::Hit& hit)
{
    if (hit.type == PollCardDisplay::Hit::Type::EndButton)
    {
        if (on_poll_end_requested)
        {
            on_poll_end_requested(hit.event_id);
        }
        return;
    }
    if (!on_poll_vote)
    {
        return;
    }
    for (const auto& m : messages_)
    {
        if (m.event_id != hit.event_id || m.kind != MessageRowData::Kind::Poll)
        {
            continue;
        }
        std::vector<std::string> mine;
        for (const auto& a : m.poll_answers)
        {
            if (a.mine)
            {
                mine.push_back(a.id);
            }
        }
        if (auto next = next_poll_selection(mine, hit.answer_id, m.poll_max_selections))
        {
            on_poll_vote(hit.event_id, std::move(*next));
        }
        return;
    }
}

void MessageListView::set_can_redact_others(bool can_redact_others)
{
    if (can_redact_others_ == can_redact_others)
    {
        return;
    }
    can_redact_others_ = can_redact_others;
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::set_typing_text(std::string text)
{
    if (text == typing_text_)
    {
        return;
    }
    bool was_empty = typing_text_.empty();
    typing_text_ = std::move(text);
    // Snap to bottom when the indicator first appears so the user sees it
    // without scrolling, but only when already near the bottom — avoids
    // hijacking scroll position while browsing paginated history.
    if (was_empty && !typing_text_.empty())
    {
        if (scroll_y() + bounds().h + kTypingRowH + 1.0f >= content_height())
        {
            scroll_to_bottom();
        }
    }
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::set_avatar_provider(ImageProvider p)
{
    avatar_provider_ = std::move(p);
}

void MessageListView::set_shortcode_provider(ShortcodeProvider p)
{
    shortcode_provider_ = std::move(p);
}

void MessageListView::set_image_provider(MediaImageProvider p)
{
    image_provider_ = std::move(p);
}

void MessageListView::set_media_failed_provider(std::function<bool(const std::string&)> p)
{
    room_switch_gate_.set_failed_provider(std::move(p));
}

void MessageListView::set_sticker_image_provider(MediaImageProvider p)
{
    sticker_image_provider_ = std::move(p);
}

bool MessageListView::media_is_hidden_(const MessageRowData& m) const
{
    if (!media_hidden_ || m.event_id.empty())
    {
        return false;
    }
    switch (m.kind)
    {
    case MessageRowData::Kind::Image:
    case MessageRowData::Kind::Sticker:
    case MessageRowData::Kind::Video:
    case MessageRowData::Kind::Gallery:
        return media_hidden_(m.event_id, m.is_own);
    default:
        return false;
    }
}

bool MessageListView::fire_gallery_clicked_(const std::string& event_id, std::size_t index) const
{
    if (!on_gallery_item_clicked)
    {
        return false;
    }
    const MessageRowData* row = row_for_event_id(event_id);
    if (!row || row->kind != MessageRowData::Kind::Gallery || row->gallery_items.empty())
    {
        return false;
    }
    GalleryHit hit;
    hit.event_id = event_id;
    hit.caption = row->body;
    hit.items = row->gallery_items;
    hit.index = std::min(index, hit.items.size() - 1);
    on_gallery_item_clicked(hit);
    return true;
}

bool MessageListView::media_is_hidden_by_eid_(const std::string& event_id) const
{
    if (!media_hidden_ || event_id.empty())
    {
        return false;
    }
    for (const auto& m : messages_)
    {
        if (m.event_id == event_id)
        {
            return media_is_hidden_(m);
        }
    }
    return false;
}

std::string MessageListView::row_image_key_(const MessageRowData& m) const
{
    using Kind = MessageRowData::Kind;
    // Hidden media has no image to wait for or to ask for.
    if (media_hidden_ && !m.event_id.empty() && media_hidden_(m.event_id, m.is_own))
    {
        return {};
    }
    switch (m.kind)
    {
    case Kind::Image:
    case Kind::Sticker:
    case Kind::Video:
    {
        const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
        return look ? look->fetch_token() : std::string{};
    }
    // Deliberately falls to the empty-key default below: a gallery has N
    // sources, and this function's contract is "one key per row". Callers
    // (cache-eviction pinning, the old/new-key change check) treat Gallery
    // rows the same as text/audio/file rows for now — no per-row image
    // pinning, so gallery thumbnails may evict more eagerly under memory
    // pressure than a singular Image row would. A parallel
    // row_gallery_image_keys_() returning all N keys is the natural fix,
    // not yet built (v1 scope).
    default:
        break;
    }
    // URL-preview image(s): a bundled preview's image, or the homeserver-fetched
    // preview for first_url. Return the first one that has an image; this key
    // only drives scroll-priority ordering.
    for (const auto* p : previews_.cards_for(m))
    {
        if (p->image_source)
        {
            return p->image_source->fetch_token();
        }
    }
    return std::string{};
}

void MessageListView::set_preview_provider(PreviewProvider p)
{
    previews_.set_provider(std::move(p));
}

void MessageListView::reset_hovered_row_geom_()
{
    hovered_row_geom_ = RowChipGeom{};
}

void MessageListView::clear_scroll_hit_geometry_()
{
    clear_hit_geometry_();
    reset_hovered_row_geom_();
    hover_target_ = HoverTarget::None;
    hover_chip_idx_ = -1;
}

void MessageListView::on_anchored_relayout_()
{
    if (gate_blocks_input_())
    {
        return;
    }
    // Only re-resolve hover when the pointer is already over a row. If nothing
    // was hovered, last_pointer_local_ is stale and re-running the hit-test
    // would establish a phantom highlight. (A hovered row is also exactly the
    // case the anchor preserved, so this is where re-resolution matters.)
    if (hovered_row_index() < 0)
    {
        return;
    }
    // The anchored row kept its screen position, but its index may have
    // shifted (prepend) and the hovered-row geometry is stale. Re-resolve the
    // hovered row from the last pointer position; the post-paint chip-hit
    // re-evaluation then restores the chip target once geometry is repainted.
    refresh_hover_at(last_pointer_local_);
    reset_hovered_row_geom_();
    hover_target_ = HoverTarget::None;
    hover_chip_idx_ = -1;
}

void MessageListView::notify_url_preview_ready(const std::string& url)
{
    room_switch_gate_.notify_loaded(url);
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        if (messages_[i].first_url == url)
        {
            // Anchor unconditionally: the card grows the row downward, so a
            // card loading anywhere above the anchored row would otherwise
            // push the viewport. preserve_top_through still no-ops on
            // stick-to-bottom / at-top, preserving live-tail and top-reveal.
            preserve_top_through(
                [&]
                {
                    invalidate_data();
                });
            return;
        }
    }
    invalidate_data();
}

void MessageListView::notify_media_failed(const std::string& url)
{
    room_switch_gate_.notify_loaded(url);
}

void MessageListView::notify_image_ready(const std::string& url)
{
    room_switch_gate_.notify_loaded(url);
    std::vector<std::size_t> matched_indices;
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        // Match either the full-res token or the thumbnail token.
        // ShellBase pre-fetches whichever is present (thumbnail wins), so an
        // Image/Sticker row whose only cached representation is the thumbnail
        // would otherwise never remeasure when bytes arrive.
        auto& m = messages_[i];
        const bool src_match = m.source && m.source->fetch_token() == url;
        const bool thumb_match = m.thumbnail && m.thumbnail->fetch_token() == url;
        const bool fsrc_match = m.file_source && m.file_source->fetch_token() == url;
        // Preview-image rows carry their image under a key the media-source
        // match above does not see; check it only when nothing else matched.
        // Match against ANY bundled preview card's image token, not just
        // row_image_key_(m) (which only returns the first card with an
        // image_source, by design — fine for its own scroll-priority-
        // ordering use, but a message with 2+ bundled cards would otherwise
        // never remeasure when the 2nd/later card's image arrives).
        const auto cards = previews_.cards_for(m);
        const bool preview_match =
            !src_match && !thumb_match && !fsrc_match && !m.first_url.empty() && !url.empty() &&
            std::any_of(cards.begin(), cards.end(),
                        [&](const UrlPreviewData* p)
                        {
                            return p->image_source && p->image_source->fetch_token() == url;
                        });
        // MSC2545 inline custom emoticons (<img data-mx-emoticon src=mxc>)
        // live inside the message's own HTML body, not as a tracked
        // attachment/preview field — none of the matches above can see them.
        // A substring check against the raw HTML is sufficient: html_spans.cpp
        // only ever treats a src as a renderable emoticon when it's an exact
        // mxc:// URL, so a match here can't be a false positive from
        // surrounding markup.
        const bool emoticon_match = !src_match && !thumb_match && !fsrc_match && !preview_match &&
                                    !url.empty() && m.formatted_body.find(url) != std::string::npos;
        if (src_match || thumb_match || fsrc_match || preview_match || emoticon_match)
        {
            matched_indices.push_back(i);
        }
    }
    if (matched_indices.empty())
    {
        return;
    }
    // Targeted invalidation — re-measure only the rows whose image just
    // arrived (invalidate_row widens to each adapter's declared
    // height_dependency_span, e.g. day-separator/continuation coupling, but
    // that's still far narrower than every row). A blanket invalidate_data()
    // here forces a full re-measure of the entire timeline — including
    // rebuilding any not-already-cached row's text layout — on every single
    // image completion. That's fine for a couple of images loading as the
    // user reads, but with many completions landing in a burst (e.g. the
    // room media gallery pre-fetching thumbnails, several of which are also
    // rows already sitting in the loaded timeline window) it's a full
    // re-measure per completion — a real, user-visible freeze.
    //
    // Anchor unconditionally: a decoded image grows its row downward, so an
    // image loading anywhere above the anchored row would otherwise push the
    // viewport. preserve_top_through no-ops on stick-to-bottom / at-top.
    preserve_top_through(
        [&]
        {
            for (std::size_t i : matched_indices)
            {
                invalidate_row(i);
            }
        });
}

void MessageListView::notify_reply_ready(const std::string& event_id)
{
    room_switch_gate_.notify_loaded(event_id);
}

void MessageListView::update_voice_waveform(const std::string& event_id,
                                            std::vector<std::uint16_t> waveform)
{
    for (auto& msg : messages_)
    {
        if (msg.kind == MessageRowData::Kind::Voice && msg.event_id == event_id &&
            msg.waveform.empty())
        {
            msg.waveform = std::move(waveform);
            // Anchor unconditionally: the waveform fills in the voice card and
            // can change row height; keep the anchored row pixel-stable.
            preserve_top_through(
                [this]
                {
                    invalidate_data();
                });
            return;
        }
    }
}

void MessageListView::update_member_pronoun(const std::string& user_id, std::string pronoun)
{
    std::vector<std::size_t> matched_indices;
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        auto& m = messages_[i];
        if (m.kind == MessageRowData::Kind::Membership && m.membership_target_user_id == user_id &&
            !m.pronoun_resolved)
        {
            m.target_pronoun = pronoun;
            m.pronoun_resolved = true;
            matched_indices.push_back(i);
        }
    }
    if (matched_indices.empty())
    {
        return;
    }
    // Re-measure only the rows whose pronoun just resolved — mirrors the
    // sender-avatar re-pin scan above (targeted invalidate_row, no blanket
    // invalidate_data()). A collapsed group draws every member's phrase on
    // its start row, so that row is re-measured too.
    preserve_top_through(
        [&]
        {
            for (std::size_t i : matched_indices)
            {
                invalidate_row(i);
                const std::size_t start = adapter_->membership_group_start_of(i);
                if (start != i)
                {
                    invalidate_row(start);
                }
            }
        });
}

const std::string& MessageListView::sender_tz_diff_(const std::string& user_id) const
{
    static const std::string kNone;
    if (const auto it = sender_tz_diffs_.find(user_id); it != sender_tz_diffs_.end())
    {
        return it->second;
    }
    if (on_sender_timezone_needed && sender_tz_asked_.insert(user_id).second)
    {
        on_sender_timezone_needed(user_id);
    }
    return kNone;
}

void MessageListView::update_sender_timezone(const std::string& user_id, const std::string& tz)
{
    std::string diff;
    if (!tz.empty())
    {
        const auto now = std::chrono::system_clock::now();
        const auto theirs = tk::timezone_utc_offset_minutes(tz, now);
        const auto mine = tk::timezone_utc_offset_minutes(tk::system_timezone(), now);
        if (theirs && mine)
        {
            diff = tk::format_offset_diff(*theirs - *mine);
        }
    }
    sender_tz_asked_.insert(user_id);
    auto& slot = sender_tz_diffs_[user_id];
    if (slot == diff)
    {
        return;
    }
    slot = std::move(diff);
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::update_member_profile(const std::string& user_id,
                                            const std::optional<std::string>& display_name,
                                            const std::optional<std::string>& avatar_url)
{
    std::vector<std::size_t> matched;
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        auto& m = messages_[i];
        if (m.sender != user_id)
        {
            continue;
        }
        bool changed = false;
        // Only the real member's fields are patched; an MSC4144 per-message
        // profile (profile_*) is part of the event and must stay untouched.
        // sender_name_ambiguous is left as-is: matrix-sdk-ui re-sends the row
        // with a fresh flag whenever ambiguity changes, so a stale flag only
        // errs toward showing the mxid.
        if (display_name && m.sender_name != *display_name)
        {
            m.sender_name = *display_name;
            changed = true;
        }
        if (avatar_url && m.sender_avatar_url != *avatar_url)
        {
            m.sender_avatar_url = *avatar_url;
            changed = true;
        }
        if (changed)
        {
            matched.push_back(i);
        }
    }
    if (matched.empty())
    {
        return;
    }
    // The visible-range diff would otherwise see an unchanged row set and
    // never request the new avatar.
    reset_visible_avatar_tracking();
    if (display_name)
    {
        preserve_top_through(
            [&]
            {
                for (std::size_t i : matched)
                {
                    invalidate_row(i);
                }
            });
    }
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::set_audio_player(std::unique_ptr<tk::AudioPlayer> player)
{
    // Ownership + the on_progress wiring move into the playback controller.
    media_.set_player(std::move(player));
    media_.set_next_voice_lookup(
        [this](const std::string& eid)
        {
            return find_next_voice_from_same_sender_(eid);
        });
}

const MessageRowData*
MessageListView::find_next_voice_from_same_sender_(const std::string& finished_event_id) const
{
    auto it = std::find_if(messages_.begin(), messages_.end(),
                           [&](const MessageRowData& r)
                           {
                               return r.event_id == finished_event_id;
                           });
    if (it == messages_.end() || it->kind != MessageRowData::Kind::Voice)
    {
        return nullptr;
    }
    const std::string& sender = it->sender;
    for (auto next = std::next(it); next != messages_.end(); ++next)
    {
        if (next->kind == MessageRowData::Kind::Voice && next->sender == sender)
        {
            return &*next;
        }
    }
    return nullptr;
}

void MessageListView::set_voice_bytes_provider(VoiceBytesProvider provider)
{
    media_.set_bytes_provider(std::move(provider));
}

void MessageListView::set_repaint_requester(std::function<void()> request_repaint)
{
    request_repaint_ = request_repaint;
    // The inline video players drive their own repaints on each new frame.
    video_playlist_.set_repaint(request_repaint);
    // The playback controller drives its own repaints (play/pause/scrub/speed
    // and the on_progress tick), so hand it the same requester.
    media_.set_repaint(std::move(request_repaint));
}

void MessageListView::set_video_player_factory(VideoPlayerFactory f)
{
    video_playlist_.set_player_factory(std::move(f));
}

void MessageListView::set_video_fetch_provider(VideoFetchProvider f)
{
    video_playlist_.set_fetch_provider(std::move(f));
}

void MessageListView::set_video_playback_suspended(bool suspended)
{
    if (suspended)
    {
        video_playlist_.pause_all();
        return;
    }
    auto [first, last] = visible_range();
    const int actual_last = std::min(last, static_cast<int>(messages_.size()) - 1);
    video_playlist_.resume_all(
        [this, first, actual_last](const std::string& event_id)
        {
            if (first < 0 || actual_last < first)
            {
                return false;
            }
            for (int i = first; i <= actual_last; ++i)
            {
                if (messages_[static_cast<std::size_t>(i)].event_id == event_id)
                {
                    return true;
                }
            }
            return false;
        });
}

void MessageListView::start_inline_video(const MessageRowData& m)
{
    // MSC4278: don't auto-play a clip whose preview is suppressed. This guard
    // depends on view-private visibility state, so it stays here; the playlist
    // applies the remaining gates (active / already-playing / cap).
    if (media_is_hidden_(m))
    {
        return;
    }
    VideoSourceInfo info;
    info.event_id = m.event_id;
    info.source_token = m.source ? m.source->fetch_token() : std::string{};
    info.mime = m.video_mime;
    info.autoplay = m.video_autoplay;
    info.loop = m.video_loop;
    info.muted = m.video_no_audio;
    video_playlist_.ensure_playing(info);
}

void MessageListView::set_pending_scroll_event_id(const std::string& event_id)
{
    pending_scroll_event_id_ = event_id;
}

void MessageListView::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    if (relayout_suppressed_)
    {
        // Fully covered by another overlay (e.g. the room media gallery) —
        // skip the expensive base ListView::arrange(), which would
        // re-measure any row a mutation marked dirty while suppressed
        // (rebuilding text layouts for content nobody can currently see).
        // Just keep bounds_ current for hit-testing consistency; the left
        // behind dirty state is picked up and processed in a single pass
        // by the next real arrange() once suppression lifts.
        bounds_ = bounds;
        return;
    }
    set_near_top_threshold_px(bounds.h);
    tk::ListView::arrange(ctx, bounds);
    // Apply any deferred scroll now that row_offsets_ are rebuilt and the
    // anchor-adjustment (preserve_top_through) has run. Only clear on success
    // so that if the event hasn't arrived yet (paginating in) we retry next pass.
    if (!pending_scroll_event_id_.empty())
    {
        if (scroll_to_event_id(pending_scroll_event_id_))
        {
            pending_scroll_event_id_.clear();
        }
    }
    // A voice/audio play click on a not-yet-cached clip arms a pending play.
    // The fetch's on_ready re-runs measure + arrange (this pass), by which
    // point the bytes are warm — start playback so a single click suffices.
    // But arrange() also runs on scroll / new messages, so only retry while the
    // armed clip is still on screen: if the user scrolled away before the bytes
    // warmed, abandon the pending play rather than auto-starting audio for a
    // clip they are no longer looking at. Auto-advance-armed plays skip this
    // check — the user never looked at that row to begin with, and the whole
    // point is to keep playing regardless of what's currently scrolled into view.
    if (media_.has_pending_play())
    {
        if (media_.pending_play_skip_visibility_gate() ||
            is_event_visible_(media_.pending_play_event_id()))
        {
            media_.retry_pending_voice_play();
        }
        else
        {
            media_.reset_pending_play();
        }
    }
}

bool MessageListView::is_event_visible_(const std::string& event_id) const
{
    if (event_id.empty())
    {
        return false;
    }
    auto [first, last] = visible_range();
    int actual_last = std::min(last, static_cast<int>(messages_.size()) - 1);
    for (int i = std::max(first, 0); i <= actual_last; ++i)
    {
        if (messages_[static_cast<std::size_t>(i)].event_id == event_id)
        {
            return true;
        }
    }
    return false;
}

bool MessageListView::on_wheel(tk::Point local, float dx, float dy, bool is_touchpad)
{
    if (gate_blocks_input_())
    {
        return false; // list not painted yet
    }
    if (nav_loading_)
    {
        return false;
    }

    // Map zoom: intercept wheel over a Kind::Location map tile area.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        std::size_t ri = hovered_row_geom_.row_index;
        if (ri < messages_.size() && messages_[ri].kind == MessageRowData::Kind::Location)
        {
            const tk::Rect* g = map_panner_.geom_at(messages_[ri].event_id);
            if (g && rect_contains(*g, world))
            {
                // Fire at most one zoom step per wheel event so a physical
                // mouse wheel (dy ≈ 90) doesn't jump many levels at once.
                if (map_panner_.zoom(dy, messages_[ri].map_viewport))
                {
                    messages_[ri].map_viewport_touched = true;
                    // The row's height doesn't change: no re-measuring.
                    if (auto* h = host())
                    {
                        h->request_repaint();
                    }
                }
                return true;
            }
        }
    }

    const float before = scroll_y();
    const bool scrolled = tk::ListView::on_wheel(local, dx, dy, is_touchpad);
    if (scrolled && scroll_y() != before)
    {
        clear_scroll_hit_geometry_();
        if (request_repaint_)
        {
            request_repaint_();
        }
    }
    return scrolled;
}

void MessageListView::on_pointer_drag(tk::Point local)
{
    if (gate_blocks_input_())
    {
        return;
    }
    if (nav_loading_)
    {
        return;
    }
    if (press_audio_kind_ == AudioPressKind::ProgressTrack && !press_audio_event_id_.empty())
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& row : messages_)
        {
            if (row.event_id == press_audio_event_id_ && row.kind == MessageRowData::Kind::Audio)
            {
                media_.handle_audio_scrub_at(row, world.x);
                break;
            }
        }
        return;
    }

    if (press_sel_ && sel_ && sel_->in_table)
    {
        // Extend the table selection: within the anchor cell it tracks the
        // byte offset; once the pointer reaches another cell it becomes a
        // rectangular block of whole cells.
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const LinkLayout* le = link_cache_.peek(sel_->anchor_event_id);
        if (le && sel_->table_section >= 0 &&
            std::cmp_less(sel_->table_section, le->sections.size()))
        {
            const SectionLayout& sec = le->sections[sel_->table_section];
            auto [hr, hc] = table_row_col_at(sec, world);
            int hb = sel_->head_byte;
            if (hr == sel_->anchor_row && hc == sel_->anchor_col)
            {
                if (const TableCellBox* cb = cell_of(sec, hr, hc); cb && cb->layout)
                {
                    const float cx = sec.origin.x + cb->rect.x + cb->text_dx;
                    const float cy = sec.origin.y + cb->rect.y;
                    int idx = cb->layout->char_index_at({world.x - cx, world.y - cy});
                    hb = idx >= 0
                             ? idx
                             : (world.x < cx ? 0
                                             : static_cast<int>(spans_to_plain(cb->spans).size()));
                }
            }
            else
            {
                hb = 0; // multi-cell block: byte offset unused
            }
            if (hr != sel_->head_row || hc != sel_->head_col || hb != sel_->head_byte)
            {
                sel_->head_row = hr;
                sel_->head_col = hc;
                sel_->head_byte = hb;
                sel_is_dragging_ = has_selection();
                notify_selection_started_if_active_();
                if (request_repaint_)
                {
                    request_repaint_();
                }
            }
        }
        return;
    }

    if (press_sel_ && sel_)
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        int row_idx = index_at(local);
        if (row_idx >= 0 && std::cmp_less(row_idx, messages_.size()))
        {
            const auto& m = messages_[static_cast<std::size_t>(row_idx)];
            if (m.kind == MessageRowData::Kind::Text || m.kind == MessageRowData::Kind::Notice ||
                m.kind == MessageRowData::Kind::Emote)
            {
                const LinkLayout* le = link_cache_.peek(m.event_id);
                if (le)
                {
                    int idx = char_at_world(*le, world);
                    if (idx >= 0)
                    {
                        bool changed =
                            (sel_->head_event_id != m.event_id || sel_->head_byte != idx);
                        sel_->head_event_id = m.event_id;
                        sel_->head_byte = idx;
                        sel_is_dragging_ = (sel_->head_event_id != sel_->anchor_event_id ||
                                            sel_->head_byte != sel_->anchor_byte);
                        notify_selection_started_if_active_();
                        if (changed && request_repaint_)
                        {
                            request_repaint_();
                        }
                    }
                }
            }
        }
        return;
    }

    if (press_voice_kind_ != VoicePressKind::Waveform)
    {
        const float before = scroll_y();
        tk::ListView::on_pointer_drag(local);
        if (scroll_y() != before)
        {
            clear_scroll_hit_geometry_();
            if (request_repaint_)
            {
                request_repaint_();
            }
        }
        return;
    }
    if (press_voice_event_id_.empty())
    {
        return;
    }
    tk::Point world{local.x + bounds().x, local.y + bounds().y};
    for (const auto& row : messages_)
    {
        if (row.event_id == press_voice_event_id_ && row.kind == MessageRowData::Kind::Voice)
        {
            media_.handle_voice_scrub_at(row, world.x);
            break;
        }
    }
}

// Resolve which chip (if any) is under a widget-local point. `local`
// is in widget-local coordinates (relative to MessageListView::bounds_);
// the cached geometry is in world coordinates, so we add the widget
// origin back before comparing.
static MessageListView::HoverTarget chip_hit_at(const MessageListView::RowChipGeom& g,
                                                tk::Rect widget_bounds, tk::Point local,
                                                int& out_chip_idx)
{
    out_chip_idx = -1;
    if (g.row_index == MessageListView::RowChipGeom::kNoRow)
    {
        return MessageListView::HoverTarget::None;
    }
    tk::Point world{local.x + widget_bounds.x, local.y + widget_bounds.y};
    if (!rect_contains(g.row_bounds, world))
    {
        return MessageListView::HoverTarget::None;
    }
    for (std::size_t i = 0; i < g.chips.size(); ++i)
    {
        if (g.chips[i].w <= 0)
        {
            continue;
        }
        if (rect_contains(g.chips[i], world))
        {
            out_chip_idx = static_cast<int>(i);
            return MessageListView::HoverTarget::Chip;
        }
    }
    if (g.add_visible && rect_contains(g.add_button, world))
    {
        return MessageListView::HoverTarget::AddButton;
    }
    if (g.retry_button.w > 0 && rect_contains(g.retry_button, world))
    {
        return MessageListView::HoverTarget::RetryButton;
    }
    if (g.abort_button.w > 0 && rect_contains(g.abort_button, world))
    {
        return MessageListView::HoverTarget::AbortButton;
    }
    if (g.receipt_overflow.w > 0 && rect_contains(g.receipt_overflow, world))
    {
        return MessageListView::HoverTarget::ReceiptOverflow;
    }
    for (std::size_t i = 0; i < g.receipt_discs.size(); ++i)
    {
        if (rect_contains(g.receipt_discs[i], world))
        {
            out_chip_idx = static_cast<int>(i);
            return MessageListView::HoverTarget::Receipt;
        }
    }
    return MessageListView::HoverTarget::None;
}

// Index of the action-pill cell under the pointer (-1 for none). Paint
// highlights the cell under last_pointer_local_, so a move between cells (or
// onto/off the pill) is a visual change even when no other hover state moves.
static int pill_cell_at(const MessageListView::RowChipGeom& g, tk::Point world)
{
    const tk::Rect* cells[] = {&g.react_button, &g.reply_button, &g.thread_button, &g.edit_button,
                               &g.more_button};
    for (int i = 0; i < 5; ++i)
    {
        if (cells[i]->w > 0.0f && rect_contains(*cells[i], world))
        {
            return i;
        }
    }
    return -1;
}

bool MessageListView::on_pointer_move(tk::Point local)
{
    if (gate_blocks_input_())
    {
        return false;
    }
    if (nav_loading_)
    {
        return false;
    }

    // Snapshot everything paint derives from the pointer. A move that changes
    // none of it needs no repaint; returning true on every move would starve
    // the Win32 WM_TIMER that drives animation playback.
    const int before_row = hovered_row_index();
    const HoverTarget before_target = hover_target_;
    const int before_chip = hover_chip_idx_;
    const std::string before_media = hovered_media_event_id_;
    const std::string before_link = hover_link_url_;
    const int before_cell = pill_cell_at(hovered_row_geom_, {last_pointer_local_.x + bounds().x,
                                                             last_pointer_local_.y + bounds().y});
    last_pointer_local_ = local;

    // While the pointer is over the currently-hovered row's action pill —
    // which always sits above the row's own bounds, overlapping whatever is
    // painted above it — keep that row hovered. Handing the hover to the row
    // underneath the pill would make the pill vanish out from under the
    // pointer.
    const tk::Point pill_probe{local.x + bounds().x, local.y + bounds().y};
    const bool over_active_pill = hovered_row_index() >= 0 &&
                                  hovered_row_geom_.action_pill_bounds.w > 0.0f &&
                                  rect_contains(hovered_row_geom_.action_pill_bounds, pill_probe);
    if (!over_active_pill && !hover_locked_)
    {
        tk::ListView::on_pointer_move(local);
    }

    // Map pan: apply drag delta while a pan is active.
    if (map_panner_.panning() && map_panner_.active_row() < messages_.size())
    {
        map_panner_.drag_pan(local, messages_[map_panner_.active_row()].map_viewport);
        messages_[map_panner_.active_row()].map_viewport_touched = true;
        if (!hover_link_url_.empty())
        {
            hover_link_url_.clear();
            if (on_link_hovered)
            {
                on_link_hovered("");
            }
        }
        if (auto* h = host())
        {
            h->request_repaint();
        }
        return true;
    }

    // Row hover may have changed; if the new hovered row is different
    // from the one we have geometry for, invalidate so paint_row will
    // rebuild it. (Paint will populate hovered_row_geom_ on its next
    // frame; until then chip hit-tests will return None.)
    int row = hovered_row_index();
    if (row < 0 || std::cmp_not_equal(row, hovered_row_geom_.row_index))
    {
        reset_hovered_row_geom_();
    }
    int chip_idx = -1;
    HoverTarget t = chip_hit_at(hovered_row_geom_, bounds(), local, chip_idx);
    if (t != hover_target_ || chip_idx != hover_chip_idx_)
    {
        hover_target_ = t;
        hover_chip_idx_ = chip_idx;
    }

    // Animated-media hover: image_geom_ covers both Kind::Image and
    // Kind::Sticker rects (paint_row populates it for both), so a single
    // image_hit_at() resolves either. See hovered_media_event_id_'s doc
    // comment for why paint_inline_media needs this.
    {
        tk::Point media_world{local.x + bounds().x, local.y + bounds().y};
        auto hit = image_hit_at(media_world);
        hovered_media_event_id_ = hit ? hit->event_id : std::string{};
    }

    // Inline hyperlink hover — detect URL under pointer and fire
    // on_link_hovered when it changes so the shell can set the cursor.
    // Also fires a synthetic token when hovering a map tile area so the
    // shell switches to the pointing-hand cursor there too.
    std::string new_link_url;
    std::string new_code_eid;
    int new_code_block = -1;
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        std::size_t hrow = hovered_row_geom_.row_index;
        if (hrow < messages_.size())
        {
            const auto& m = messages_[hrow];
            // Map hover: report as a non-empty token so the shell shows a
            // grab cursor. Use a sentinel that is never a real URL.
            if (m.kind == MessageRowData::Kind::Location && live_location_has_map(m))
            {
                const tk::Rect* painted = map_panner_.geom_at(m.event_id);
                if (painted && rect_contains(*painted, world))
                {
                    new_link_url = "map://";
                }
            }
            // Inline hyperlink (overrides map sentinel when a link is found).
            const LinkLayout* le = link_cache_.peek(m.event_id);
            if (le)
            {
                std::string lurl = link_at_world(*le, world);
                if (!lurl.empty())
                {
                    new_link_url = std::move(lurl);
                }
                else if (const SectionLayout* cs = code_toggle_at(*le, world))
                {
                    new_link_url = "codetoggle://";
                    new_code_eid = m.event_id;
                    new_code_block = cs->code_block;
                }
            }
        }
        // File card hover: reuse on_link_hovered with a "file://" sentinel
        // so the shell switches to the pointing-hand cursor.
        if (new_link_url.empty())
        {
            for (const auto& [eid, hit] : file_geom_)
            {
                if (rect_contains(hit.world_rect, world))
                {
                    new_link_url = "file://";
                    break;
                }
            }
        }
        // URL preview card hover: clicking the card opens the URL in the
        // browser (see on_pointer_up's press_preview_ branch), so report
        // the URL on hover too — the shell switches to the pointing-hand
        // cursor the same way it does for inline hyperlinks.
        if (new_link_url.empty())
        {
            for (const auto& hit : previews_.geometry())
            {
                if (!hit.url.empty() && rect_contains(hit.rect, world))
                {
                    new_link_url = hit.url;
                    break;
                }
            }
        }
        // Poll answer / End poll hover: same pointing-hand treatment.
        if (new_link_url.empty() && polls_.hit_test(world))
        {
            new_link_url = "poll://";
        }
        // Quote block hover: clicking jumps to the original message, so show
        // the pointing-hand cursor the same way file and preview cards do.
        if (new_link_url.empty())
        {
            for (const auto& [eid, rect] : quote_block_geom_)
            {
                if (rect_contains(rect, world))
                {
                    new_link_url = "quote://";
                    break;
                }
            }
        }
        // "Forwarded from …" attribution: clicking opens the original.
        if (new_link_url.empty())
        {
            for (const auto& [eid, rect] : forward_line_geom_)
            {
                if (rect_contains(rect, world))
                {
                    new_link_url = "forward://";
                    break;
                }
            }
        }
        // Selectable body text: a press here starts a drag-selection (same
        // predicate on_pointer_down uses), so report the text sentinel and
        // let the shell show an I-beam. Keep it while a selection drag is in
        // progress so the cursor doesn't flicker as the pointer leaves text.
        if (new_link_url.empty())
        {
            bool over_text = press_sel_;
            std::size_t hrow_idx = hovered_row_geom_.row_index;
            if (!over_text && !over_active_pill && hrow_idx < messages_.size())
            {
                const LinkLayout* le = link_cache_.peek(messages_[hrow_idx].event_id);
                over_text = le && text_at_world(*le, world);
            }
            if (over_text)
            {
                new_link_url = std::string{kTextHoverToken};
            }
        }
    }
    if (new_code_eid != hover_code_toggle_eid_ || new_code_block != hover_code_toggle_block_)
    {
        hover_code_toggle_eid_ = new_code_eid;
        hover_code_toggle_block_ = new_code_block;
        if (request_repaint_)
        {
            request_repaint_();
        }
    }
    if (new_link_url != hover_link_url_)
    {
        hover_link_url_ = new_link_url;
        if (on_link_hovered)
        {
            on_link_hovered(hover_link_url_);
        }
    }

    // Location description tooltip: show when hovering over the map area.
    {
        bool want_tooltip = false;
        tk::Rect anchor{};
        std::string desc;
        int hov_row = hovered_row_index();
        if (hov_row >= 0 && static_cast<std::size_t>(hov_row) < messages_.size())
        {
            const auto& m = messages_[static_cast<std::size_t>(hov_row)];
            if (m.kind == MessageRowData::Kind::Location && !m.location_description.empty())
            {
                if (const tk::Rect* g = map_panner_.geom_at(m.event_id))
                {
                    tk::Point world{local.x + bounds().x, local.y + bounds().y};
                    if (rect_contains(*g, world))
                    {
                        want_tooltip = true;
                        anchor = *g;
                        desc = m.location_description;
                    }
                }
            }
        }
        if (want_tooltip)
        {
            map_panner_.show_tooltip(desc, anchor);
        }
        else
        {
            map_panner_.hide_tooltip();
        }
    }

    // Action pill button tooltips — same change-on-transition pattern as ComposeBar.
    {
        const tk::Point world{local.x + bounds().x, local.y + bounds().y};
        ActionTooltip next = ActionTooltip::None;
        tk::Rect tip_anchor{};

        if (hovered_row_geom_.row_index != RowChipGeom::kNoRow)
        {
            struct
            {
                const tk::Rect& rect;
                ActionTooltip btn;
            } checks[] = {
                {hovered_row_geom_.react_button, ActionTooltip::React},
                {hovered_row_geom_.reply_button, ActionTooltip::Reply},
                {hovered_row_geom_.thread_button, ActionTooltip::Thread},
                {hovered_row_geom_.edit_button, ActionTooltip::Edit},
                {hovered_row_geom_.more_button, ActionTooltip::More},
                {hovered_row_geom_.failed_marker, ActionTooltip::SendFailed},
            };
            for (const auto& c : checks)
            {
                if (c.rect.w > 0.0f && rect_contains(c.rect, world))
                {
                    next = c.btn;
                    tip_anchor = c.rect;
                    break;
                }
            }
        }

        if (next != action_tooltip_)
        {
            if (action_tooltip_ != ActionTooltip::None && host_)
            {
                host_->hide_tooltip(this);
            }
            action_tooltip_ = next;
            if (next != ActionTooltip::None && host_)
            {
                if (next == ActionTooltip::SendFailed)
                {
                    const std::size_t ri = hovered_row_geom_.row_index;
                    const std::string tip =
                        ri < messages_.size() ? failed_send_reason_(messages_[ri]) : std::string();
                    if (!tip.empty())
                    {
                        host_->show_tooltip(this, tip, tip_anchor);
                    }
                }
                else
                {
                    const char* src = next == ActionTooltip::React    ? tk::N_("Add reaction")
                                      : next == ActionTooltip::Reply  ? tk::N_("Reply")
                                      : next == ActionTooltip::Thread ? tk::N_("Reply in thread")
                                      : next == ActionTooltip::Edit   ? tk::N_("Edit")
                                                                      : tk::N_("More");
                    host_->show_tooltip(this, tk::tr(src), tip_anchor);
                }
            }
        }

        // Inline custom-emoji shortcode tooltip — only when no action pill
        // button is hovered (they take priority; see `next` above).
        std::string emoji_sc;
        tk::Rect emoji_rect{};
        int erow = -1;
        const LinkLayout* le = nullptr;
        if (next == ActionTooltip::None)
        {
            erow = hovered_row_index();
            if (erow >= 0 && static_cast<std::size_t>(erow) < messages_.size())
            {
                const auto& em = messages_[static_cast<std::size_t>(erow)];
                le = link_cache_.peek(em.event_id);
                if (le)
                {
                    EmojiHit hit = emoji_at_world(*le, world);
                    emoji_sc = std::move(hit.shortcode);
                    emoji_rect = hit.rect;
                }
            }
        }
        if (!emoji_sc.empty())
        {
            if (host_)
            {
                host_->show_tooltip(this, emoji_sc, emoji_rect);
            }
            hover_emoji_tooltip_ = true;
        }
        else if (hover_emoji_tooltip_)
        {
            if (host_ && next == ActionTooltip::None)
            {
                host_->hide_tooltip(this);
            }
            hover_emoji_tooltip_ = false;
        }

        // Inline hyperlink tooltip (real target URL) — lowest priority:
        // only when no action button and no emoji shortcode is hovered.
        // Skipped for spans whose display text already is the URL
        // (autolinked plain URLs); a user mention pill shows its Matrix id.
        std::string link_tip_url;
        tk::Rect link_tip_rect{};
        if (next == ActionTooltip::None && emoji_sc.empty() && le)
        {
            LinkHit hit = link_span_at_world(*le, world);
            if (!hit.url.empty() && hit.is_mention)
            {
                // A user pill shows the real Matrix id, whatever the label.
                link_tip_url = mention_user_id_from_url(hit.url);
                link_tip_rect = hit.rect;
            }
            else if (!hit.url.empty() && hit.text != hit.url)
            {
                link_tip_url = hit.url;
                link_tip_rect = hit.rect;
            }
        }
        if (!link_tip_url.empty())
        {
            if (host_)
            {
                host_->show_tooltip(this, link_tip_url, link_tip_rect);
            }
            hover_link_tooltip_ = true;
        }
        else if (hover_link_tooltip_)
        {
            if (host_ && next == ActionTooltip::None)
            {
                host_->hide_tooltip(this);
            }
            hover_link_tooltip_ = false;
        }

        // Sender status emoji tooltip (the status text).
        std::string status_tip;
        if (next == ActionTooltip::None && hovered_row_geom_.status_emoji.w > 0.0f &&
            rect_contains(hovered_row_geom_.status_emoji, world))
        {
            const int srow = hovered_row_index();
            if (srow >= 0 && static_cast<std::size_t>(srow) < messages_.size())
            {
                status_tip = messages_[static_cast<std::size_t>(srow)].sender_status_text;
            }
        }
        if (!status_tip.empty())
        {
            if (host_)
            {
                host_->show_tooltip(this, status_tip, hovered_row_geom_.status_emoji);
            }
            hover_status_tooltip_ = true;
        }
        else if (hover_status_tooltip_)
        {
            // An action-pill tooltip shown above replaced this one already.
            if (host_ && next == ActionTooltip::None)
            {
                host_->hide_tooltip(this);
            }
            hover_status_tooltip_ = false;
        }
    }
    const int after_cell = pill_cell_at(hovered_row_geom_, pill_probe);
    return hovered_row_index() != before_row || hover_target_ != before_target ||
           hover_chip_idx_ != before_chip || hovered_media_event_id_ != before_media ||
           hover_link_url_ != before_link || after_cell != before_cell;
}

tk::Widget* MessageListView::dispatch_pointer_move(tk::Point world, bool* dirty)
{
    tk::Widget* result = tk::Widget::dispatch_pointer_move(world, dirty);
    // If a child widget (the pill) absorbed the event, ListView::on_pointer_move
    // was skipped — hovered_index_ retains its old value. Clear it so no row
    // shows the action bar while the mouse is inside the pill.
    if (result && result != this && hovered_row_index() >= 0)
    {
        clear_hover_();
        reset_hovered_row_geom_();
        if (dirty)
        {
            *dirty = true;
        }
    }
    return result;
}

void MessageListView::on_pointer_leave()
{
    if (gate_blocks_input_())
    {
        return;
    }
    if (nav_loading_)
    {
        return;
    }
    if (hover_locked_)
    {
        return;
    }
    tk::ListView::on_pointer_leave();
    hovered_row_geom_.row_index = RowChipGeom::kNoRow;
    hovered_row_geom_.chips.clear();
    hovered_row_geom_.receipt_discs.clear();
    hovered_row_geom_.add_visible = false;
    hovered_row_geom_.retry_button = tk::Rect{};
    hovered_row_geom_.abort_button = tk::Rect{};
    hovered_row_geom_.receipt_overflow = tk::Rect{};
    hovered_row_geom_.status_emoji = tk::Rect{};
    hover_target_ = HoverTarget::None;
    hover_chip_idx_ = -1;
    hovered_media_event_id_.clear();
    if (hover_code_toggle_block_ >= 0)
    {
        hover_code_toggle_eid_.clear();
        hover_code_toggle_block_ = -1;
        if (request_repaint_)
        {
            request_repaint_();
        }
    }
    map_panner_.hide_tooltip();
    if (action_tooltip_ != ActionTooltip::None)
    {
        if (host_)
        {
            host_->hide_tooltip(this);
        }
        action_tooltip_ = ActionTooltip::None;
    }
    if (hover_emoji_tooltip_)
    {
        if (host_)
        {
            host_->hide_tooltip(this);
        }
        hover_emoji_tooltip_ = false;
    }
    if (hover_link_tooltip_)
    {
        if (host_)
        {
            host_->hide_tooltip(this);
        }
        hover_link_tooltip_ = false;
    }
    if (hover_status_tooltip_)
    {
        if (host_)
        {
            host_->hide_tooltip(this);
        }
        hover_status_tooltip_ = false;
    }
}

bool MessageListView::should_show_pill() const
{
    if (historical_mode_)
    {
        return true;
    }
    if (content_height() <= bounds().h)
    {
        return false;
    }
    return scroll_y() + bounds().h + 1.0f < content_height();
}

const MessageListView::UnreadScan& MessageListView::unread_scan_() const
{
    if (unread_scan_valid_)
    {
        return unread_scan_cache_;
    }
    UnreadScan scan{};
    bool fully_read_loaded = unread_marker_event_id_.empty();
    std::uint64_t oldest_ts = 0;
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        const auto& m = messages_[i];
        if (m.kind == MessageRowData::Kind::ReadMarker)
        {
            // Same rule the row painter uses: a divider with no real content
            // after it is drawn as nothing. The SDK keeps at most one.
            scan.marker_row = static_cast<int>(i);
            scan.content_after = false;
            continue;
        }
        if (!is_virtual_event(m.kind))
        {
            scan.content_after = true;
            if (oldest_ts == 0)
            {
                oldest_ts = m.timestamp_ms;
            }
        }
        if (!fully_read_loaded && m.event_id == unread_marker_event_id_)
        {
            fully_read_loaded = true;
        }
    }
    // An m.fully_read event no older than the oldest loaded row is inside
    // the window, only not rendered (a reaction, an edit): caught up.
    const bool inside_window =
        unread_marker_ts_ms_ != 0 && oldest_ts != 0 && unread_marker_ts_ms_ >= oldest_ts;
    scan.fully_read_unloaded =
        !messages_.empty() && scan.marker_row < 0 && !fully_read_loaded && !inside_window;
    unread_scan_cache_ = scan;
    unread_scan_valid_ = true;
    return unread_scan_cache_;
}

int MessageListView::shown_read_marker_index_() const
{
    if (suppress_read_marker_)
    {
        return -1;
    }
    const UnreadScan& scan = unread_scan_();
    return scan.content_after ? scan.marker_row : -1;
}

bool MessageListView::unread_marker_unloaded_() const
{
    return unread_scan_().fully_read_unloaded;
}

bool MessageListView::should_show_unread_pill() const
{
    if (unread_pill_dismissed_ || historical_mode_ || switch_loading_)
    {
        return false;
    }
    if (const int marker = shown_read_marker_index_(); marker >= 0)
    {
        const auto [first, last] = visible_range();
        if (marker < first)
        {
            return true;
        }
        if (marker <= last)
        {
            // The divider is on screen: the user has seen where the unread
            // messages start, so don't offer it again this visit.
            unread_pill_dismissed_ = true;
        }
        // Below the viewport (scrolled up past it): nothing to jump up to,
        // but it hasn't been seen yet either.
        return false;
    }
    return unread_marker_unloaded_() && on_jump_to_unread != nullptr;
}

void MessageListView::set_unread_marker_event_id(std::string event_id, std::uint64_t ts_ms)
{
    if (unread_marker_event_id_ == event_id && unread_marker_ts_ms_ == ts_ms)
    {
        return;
    }
    unread_marker_event_id_ = std::move(event_id);
    unread_marker_ts_ms_ = ts_ms;
    unread_scan_dirty_();
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::reset_unread_pill()
{
    unread_marker_event_id_.clear();
    unread_marker_ts_ms_ = 0;
    unread_scan_dirty_();
    unread_pill_dismissed_ = false;
}

bool MessageListView::jump_to_first_unread()
{
    if (const int marker = shown_read_marker_index_(); marker >= 0)
    {
        unread_pill_dismissed_ = true;
        // Deferred: a caller may have just inserted rows (RoomPane revealing
        // withheld history), leaving row offsets stale until the next pass.
        scroll_to_index_deferred(marker, /*align_top=*/true);
        clear_scroll_hit_geometry_();
        if (request_repaint_)
        {
            request_repaint_();
        }
        return true;
    }
    if (unread_marker_unloaded_() && on_jump_to_unread)
    {
        unread_pill_dismissed_ = true;
        if (request_repaint_)
        {
            request_repaint_();
        }
        on_jump_to_unread(unread_marker_event_id_);
        return true;
    }
    return false;
}

MessageListView::DateBadge MessageListView::date_badge_() const
{
    using Kind = MessageRowData::Kind;
    DateBadge b;
    if (!should_show_pill() || messages_.empty())
    {
        return b;
    }

    auto [first, last] = visible_range();
    (void)last;
    if (first < 0 || static_cast<std::size_t>(first) >= messages_.size())
    {
        return b;
    }

    b.label = format_day_label(latest_day_timestamp(messages_, static_cast<std::size_t>(first)));
    if (b.label.empty())
    {
        return b;
    }

    const float list_top = bounds_.y + kDateBadgeTopInset;
    float world_y = list_top;

    // Push the pill up as the next real DaySeparator row approaches the top,
    // so it converges to fully off-screen right as the real separator takes
    // its place — mirrors RoomListView::sticky_header_()'s push math.
    for (int i = first + 1; std::cmp_less(i, messages_.size()); ++i)
    {
        // A separator that isn't shown has no height and pushes nothing.
        if (messages_[static_cast<std::size_t>(i)].kind == Kind::DaySeparator &&
            row_world_rect(i).h > 0.0f)
        {
            const float next_y = row_world_rect(i).y;
            if (next_y < list_top + kDateBadgeH)
            {
                world_y = next_y - kDateBadgeH;
            }
            break;
        }
    }

    b.show = true;
    b.world_y = world_y;
    return b;
}

bool MessageListView::scroll_to_event_id(const std::string& event_id)
{
    if (event_id.empty())
    {
        return false;
    }
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        if (messages_[i].event_id == event_id)
        {
            scroll_to_index(static_cast<int>(i), /*align_top=*/false);
            start_jump_highlight(event_id);
            clear_scroll_hit_geometry_();
            if (request_repaint_)
            {
                request_repaint_();
            }
            return true;
        }
    }
    return false;
}

void MessageListView::set_historical_mode(bool historical)
{
    historical_mode_ = historical;
    invalidate_data();
}

void MessageListView::on_display_prefs_changed()
{
    // Body layouts are keyed by the width they were shaped at, which the
    // bubble/classic switch changes; drop them so every row re-shapes.
    // Anchor on the currently visible row so the height changes between
    // layout styles don't shift what's on screen.
    preserve_top_through(
        [&]
        {
            link_cache_.clear();
            adapter_->clear_layout_cache();
            invalidate_data();
        });
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::set_content_column_enabled(bool enabled)
{
    if (content_column_enabled_ == enabled)
    {
        return;
    }
    content_column_enabled_ = enabled;
    on_display_prefs_changed();
}

TimelineColumn MessageListView::column_for_(float row_w) const
{
    const auto& s = tesseract::Settings::instance();
    if (!content_column_enabled_ || s.message_layout == tesseract::Settings::MessageLayout::Irc)
    {
        return {0.0f, row_w};
    }
    return timeline_column(row_w, s.timeline_column_pct, s.timeline_column_anchor);
}

tk::Rect MessageListView::column_rect_(tk::Rect row) const
{
    const TimelineColumn c = column_for_(row.w);
    return {row.x + c.x, row.y, c.w, row.h};
}

tk::Rect MessageListView::content_row_rect_(int idx) const
{
    const tk::Rect full = row_world_rect(idx);
    if (idx >= 0 && static_cast<std::size_t>(idx) < messages_.size() &&
        messages_[static_cast<std::size_t>(idx)].kind == MessageRowData::Kind::DaySeparator)
    {
        return full;
    }
    return column_rect_(full);
}

float MessageListView::sender_name_max_w_for_test(std::size_t index) const
{
    return adapter_->sender_name_max_w_for_test(index);
}

void MessageListView::prepend_messages(std::vector<MessageRowData> rows)
{
    if (rows.empty())
    {
        return;
    }
    const std::size_t n = rows.size();
    for (const auto& r : rows)
    {
        r.reset_body_hash();
        arm_live_location_expiry_(r);
    }
    for (std::size_t i = 0; i < n; ++i)
    {
        adapter_->insert_layout_cache_at(0);
    }
    unread_scan_dirty_();
    preserve_top_through(
        [&]
        {
            messages_.insert(messages_.begin(), rows.begin(), rows.end());
            invalidate_data();
        });
}

void MessageListView::append_messages(std::vector<MessageRowData> rows)
{
    if (rows.empty())
    {
        return;
    }
    // Drop in-thread replies (defence-in-depth; callers should not send them).
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [](const MessageRowData& r)
                              {
                                  return !r.thread_root_id.empty();
                              }),
               rows.end());
    if (rows.empty())
    {
        return;
    }

    // While browsing history (forward-pagination results, not a live tail),
    // don't follow the appended rows down — the "near bottom" trigger that
    // requested this page fires exactly when the user is at/near the bottom
    // of the loaded window, so at_bottom would almost always be true here
    // and yank the view to the new bottom instead of leaving it in place.
    const bool at_bottom = !historical_mode_ && scroll_y() + bounds().h + 1.0f >= content_height();
    unread_scan_dirty_();
    bool marker_changed = false;
    for (auto& row : rows)
    {
        row.reset_body_hash();
        if (!is_virtual_event(row.kind))
        {
            marker_changed |=
                suppress_read_marker_for_insert_(messages_.size(), at_bottom, row.event_id);
        }
        const bool animated =
            row.kind == MessageRowData::Kind::Video && (row.video_autoplay || row.video_gif);
        if (animated)
        {
            start_inline_video(row);
        }
        arm_live_location_expiry_(row);
        messages_.push_back(std::move(row));
        insert_row(messages_.size() - 1);
    }
    if (marker_changed)
    {
        invalidate_data(); // global read-marker effect
    }
    if (at_bottom)
    {
        scroll_to_bottom();
    }
}

void MessageListView::set_paginating(bool paginating)
{
    if (paginating_ == paginating)
    {
        return;
    }
    paginating_ = paginating;
    if (paginating)
    {
        paginate_start_ = std::chrono::steady_clock::now();
    }
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::draw_pagination_spinner_(tk::PaintCtx& ctx, float center_y)
{
    // Top-of-viewport indicator while a back-paginate is in flight.
    draw_spinner_dots_(ctx, bounds_.x + bounds_.w * 0.5f, center_y, paginate_start_,
                       /*radius=*/10.0f, /*dot_r=*/2.5f);
}

void MessageListView::clear_hit_geometry_()
{
    sticker_geom_.clear();
    image_geom_.clear();
    video_geom_.clear();
    sender_geom_.clear();
    file_geom_.clear();
    gallery_item_geom_.clear();
    media_.clear_geometry();
    map_panner_.clear_geometry();
    quote_block_geom_.clear();
    forward_line_geom_.clear();
    previews_.clear_geometry();
    polls_.clear_geometry();
    chip_hit_rects_.clear();
}

void MessageListView::begin_switch_loading()
{
    // Supersede any prior loading state / display gate, and bump the epoch so an
    // outstanding delayed-spinner timer from a previous switch is neutralised.
    ++switch_epoch_;
    switch_loading_ = true;
    switch_spinner_due_ = false;
    switch_spinner_start_ = std::chrono::steady_clock::now();
    room_switch_gate_.clear();

    // Clear the previous room's rows and hit-test geometry immediately.
    // The animation-tick guard added in c2157add skips the paint-time clear
    // when anim_damage != nullptr, so an ongoing animation can leave stale
    // geometry from the old room alive past a switch — clearing here ensures
    // no old entry survives to misdirect a click in the new room.
    messages_.clear();
    watched_arrivals_.clear();
    unread_scan_dirty_();
    clear_hit_geometry_();
    adapter_->clear_layout_cache();
    video_playlist_.clear();
    invalidate_data();

    // Arm the delayed spinner: only surface it if the load outlasts the delay,
    // so fast / warm switches show nothing transient. Guarded by weak_flag()
    // (the view may be destroyed before the timer fires) and the epoch.
    if (post_delayed_)
    {
        const std::uint64_t ep = switch_epoch_;
        post_delayed_(kSwitchSpinnerDelayMs, guarded(
                                                 [this, ep]()
                                                 {
                                                     if (ep != switch_epoch_ || !switch_loading_)
                                                     {
                                                         return;
                                                     }
                                                     switch_spinner_due_ = true;
                                                     switch_spinner_start_ =
                                                         std::chrono::steady_clock::now();
                                                     if (request_repaint_)
                                                     {
                                                         request_repaint_();
                                                     }
                                                 }));
    }
}

void MessageListView::end_switch_loading()
{
    if (!switch_loading_)
    {
        return;
    }
    // Bump the epoch so any pending delayed-spinner timer is neutralised, then
    // settle on the (already-empty) row set. No populated snapshot is coming.
    ++switch_epoch_;
    switch_loading_ = false;
    switch_spinner_due_ = false;
    invalidate_data();
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::begin_nav_loading()
{
    ++nav_epoch_;
    nav_loading_ = true;
    nav_spinner_due_ = false;
    if (request_repaint_)
    {
        request_repaint_();
    }

    if (post_delayed_)
    {
        const std::uint64_t ep = nav_epoch_;
        post_delayed_(kNavSpinnerDelayMs, guarded(
                                              [this, ep]()
                                              {
                                                  if (ep != nav_epoch_ || !nav_loading_)
                                                  {
                                                      return;
                                                  }
                                                  nav_spinner_due_ = true;
                                                  nav_spinner_start_ =
                                                      std::chrono::steady_clock::now();
                                                  if (request_repaint_)
                                                  {
                                                      request_repaint_();
                                                  }
                                              }));
    }
}

void MessageListView::end_nav_loading()
{
    if (!nav_loading_)
    {
        return;
    }
    ++nav_epoch_;
    nav_loading_ = false;
    nav_spinner_due_ = false;
    if (request_repaint_)
    {
        request_repaint_();
    }
}

void MessageListView::draw_nav_spinner_(tk::PaintCtx& ctx)
{
    draw_spinner_dots_(ctx, bounds_.x + bounds_.w * 0.5f, bounds_.y + bounds_.h * 0.5f,
                       nav_spinner_start_,
                       /*radius=*/12.0f, /*dot_r=*/3.0f);
}

void MessageListView::draw_spinner_dots_(tk::PaintCtx& ctx, float cx, float cy,
                                         std::chrono::steady_clock::time_point start, float radius,
                                         float dot_r)
{
    const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now() - start)
                                .count();
    const float phase = static_cast<float>(elapsed_ms % 1000) / 1000.0f;
    tk::draw_spinner_dots(ctx.canvas, {cx, cy}, phase, radius, dot_r, ctx.theme.palette.text_muted);
    if (request_repaint_)
    {
        request_repaint_(); // self-animate the next frame while visible
    }
}

void MessageListView::draw_switch_spinner_(tk::PaintCtx& ctx)
{
    draw_spinner_dots_(ctx, bounds_.x + bounds_.w * 0.5f, bounds_.y + bounds_.h * 0.5f,
                       switch_spinner_start_,
                       /*radius=*/12.0f, /*dot_r=*/3.0f);
}

int MessageListView::message_index_of(const std::string& event_id) const
{
    for (int i = 0; std::cmp_less(i, messages_.size()); ++i)
    {
        if (messages_[i].event_id == event_id)
        {
            return i;
        }
    }
    return -1;
}

std::optional<MessageListView::OrderedSel> MessageListView::selection_ordered() const
{
    if (!sel_)
    {
        return std::nullopt;
    }
    int ai = message_index_of(sel_->anchor_event_id);
    int hi = message_index_of(sel_->head_event_id);
    if (ai < 0 || hi < 0)
    {
        return std::nullopt;
    }
    if (ai < hi || (ai == hi && sel_->anchor_byte <= sel_->head_byte))
    {
        return OrderedSel{ai, sel_->anchor_byte, hi, sel_->head_byte};
    }
    return OrderedSel{hi, sel_->head_byte, ai, sel_->anchor_byte};
}

bool MessageListView::has_selection() const
{
    if (!sel_)
    {
        return false;
    }
    if (sel_->in_table)
    {
        return sel_->anchor_row != sel_->head_row || sel_->anchor_col != sel_->head_col ||
               sel_->anchor_byte != sel_->head_byte;
    }
    if (sel_->anchor_event_id != sel_->head_event_id)
    {
        return true;
    }
    return sel_->anchor_byte != sel_->head_byte;
}

void MessageListView::notify_selection_started_if_active_()
{
    if (selection_started_notified_ || !has_selection())
    {
        return;
    }
    selection_started_notified_ = true;
    if (on_selection_started)
    {
        on_selection_started();
    }
}

void MessageListView::copy_selection()
{
    if (!has_selection() || !on_set_clipboard)
    {
        return;
    }
    auto ord = selection_ordered();
    if (!ord)
    {
        return;
    }

    // Table selection: a byte range within one cell, or a rectangular block
    // of whole cells serialized as tab/newline TSV.
    if (sel_->in_table)
    {
        const LinkLayout* le = link_cache_.peek(sel_->anchor_event_id);
        if (le && sel_->table_section >= 0 &&
            std::cmp_less(sel_->table_section, le->sections.size()))
        {
            const SectionLayout& sec = le->sections[sel_->table_section];
            std::string out;
            if (sel_->anchor_row == sel_->head_row && sel_->anchor_col == sel_->head_col)
            {
                if (const TableCellBox* cb = cell_of(sec, sel_->anchor_row, sel_->anchor_col);
                    cb && cb->layout)
                {
                    out = cb->layout->text_range(std::min(sel_->anchor_byte, sel_->head_byte),
                                                 std::max(sel_->anchor_byte, sel_->head_byte));
                }
            }
            else
            {
                const int r0 = std::min(sel_->anchor_row, sel_->head_row);
                const int r1 = std::max(sel_->anchor_row, sel_->head_row);
                const int c0 = std::min(sel_->anchor_col, sel_->head_col);
                const int c1 = std::max(sel_->anchor_col, sel_->head_col);
                for (int r = r0; r <= r1; ++r)
                {
                    if (r > r0)
                    {
                        out += '\n';
                    }
                    for (int c = c0; c <= c1; ++c)
                    {
                        if (c > c0)
                        {
                            out += '\t';
                        }
                        if (const TableCellBox* cb = cell_of(sec, r, c))
                        {
                            out += spans_to_plain(cb->spans);
                        }
                    }
                }
            }
            if (!out.empty())
            {
                on_set_clipboard(out);
            }
        }
        return;
    }

    std::string result;
    for (int i = ord->lo_idx; i <= ord->hi_idx; ++i)
    {
        const auto& m = messages_[static_cast<std::size_t>(i)];
        const LinkLayout* le = link_cache_.peek(m.event_id);
        if (!le)
        {
            continue;
        }
        int lo_b = (i == ord->lo_idx) ? ord->lo_byte : 0;
        int hi_b = (i == ord->hi_idx) ? ord->hi_byte : static_cast<int>(le->plain.size());
        // Block-structure bodies (headings, lists, blockquotes, tables) keep
        // their text in `plain` and leave `layout` null; their selection
        // offsets index `plain` directly (see SectionLayout::plain_base).
        std::string seg;
        if (le->layout)
        {
            seg = le->layout->text_range(lo_b, hi_b);
        }
        else
        {
            const int n = static_cast<int>(le->plain.size());
            lo_b = std::clamp(lo_b, 0, n);
            hi_b = std::clamp(hi_b, lo_b, n);
            seg = le->plain.substr(static_cast<std::size_t>(lo_b),
                                   static_cast<std::size_t>(hi_b - lo_b));
        }
        if (!result.empty() && result.back() != '\n')
        {
            result += '\n';
        }
        result += std::move(seg);
    }
    if (!result.empty())
    {
        on_set_clipboard(result);
    }
}

void MessageListView::clear_selection()
{
    if (!sel_)
    {
        return;
    }
    sel_.reset();
    sel_is_dragging_ = false;
    press_sel_ = false;
    selection_started_notified_ = false;
    if (request_repaint_)
    {
        request_repaint_();
    }
}

bool MessageListView::on_right_click(tk::Point local)
{
    context_link_url_.clear();
    if (gate_blocks_input_() || nav_loading_)
    {
        return false;
    }
    const tk::Point world{local.x + bounds().x, local.y + bounds().y};
    // The row under the pointer, not the hover state: hover can be stale or
    // locked (a popup is open) when the click lands.
    int idx = -1;
    for (std::size_t i = 0; i < messages_.size(); ++i)
    {
        const tk::Rect r = content_row_rect_(static_cast<int>(i));
        if (r.w > 0 && rect_contains(r, world))
        {
            idx = static_cast<int>(i);
            break;
        }
    }
    const bool selection = has_selection();
    if (!selection && idx >= 0)
    {
        if (const LinkLayout* le =
                link_cache_.peek(messages_[static_cast<std::size_t>(idx)].event_id))
        {
            context_link_url_ = link_at_world(*le, world);
        }
    }
    if (idx < 0)
    {
        // Between rows: a selection can still be copied.
        if (!selection)
        {
            return false;
        }
        copy_selection();
        return true;
    }
    if (is_virtual_event(messages_[static_cast<std::size_t>(idx)].kind) &&
        messages_[static_cast<std::size_t>(idx)].kind != MessageRowData::Kind::DevUnhandled &&
        !selection && context_link_url_.empty())
    {
        return false;
    }
    // Opens like the member-list menu: right of the pointer.
    return open_actions_menu_(idx, {world.x, world.y, 0.0f, 0.0f},
                              /*full=*/true, selection, !context_link_url_.empty());
}

std::vector<tesseract::views::MessageAction>
MessageListView::actions_for_row_(const MessageRowData& m) const
{
    using Kind = MessageRowData::Kind;
    tesseract::views::MessageActionInputs in;
    in.redacted = m.kind == Kind::Redacted;
    in.utd = m.kind == Kind::Utd;
    in.poll = m.kind == Kind::Poll;
    in.editable_kind = is_editable_kind(m.kind);
    in.forwarded = m.forwarded;
    in.is_own = m.is_own;
    in.pending = m.pending_state != MessageRowData::PendingState::None;
    in.can_thread = m.is_thread_root || m.thread_root_id.empty();
    in.thread_button_visible = thread_button_visible_;
    in.can_redact_others = can_redact_others_;
    in.can_pin = can_pin_;
    in.is_pinned = pinned_event_ids_.contains(m.event_id);
    in.developer_mode = tesseract::Settings::instance().developer_mode;
    in.unhandled = m.kind == Kind::DevUnhandled;
    in.saveable_sticker =
        m.kind == Kind::Sticker && m.source && on_save_sticker_requested &&
        !(is_sticker_saved && is_sticker_saved(m.source->fetch_token(), m.sticker_info_json));
    in.copyable_image =
        (m.kind == Kind::Image || m.kind == Kind::Sticker) && m.source && on_copy_image_requested;
    return tesseract::views::build_message_actions(in);
}

bool MessageListView::open_actions_menu_(int idx, tk::Rect anchor, bool full, bool copy_sel,
                                         bool copy_link)
{
    if (idx < 0 || std::cmp_greater_equal(idx, messages_.size()) || !on_actions_menu_requested)
    {
        return false;
    }
    const MessageRowData& m = messages_[static_cast<std::size_t>(idx)];
    // Rows still sending/failed have no actions of their own to offer.
    MessageMenuRequest req;
    req.event_id = m.event_id;
    req.anchor = anchor;
    if (m.pending_state == MessageRowData::PendingState::None)
    {
        for (auto& act : actions_for_row_(m))
        {
            if (full || !act.in_pill)
            {
                req.actions.push_back(std::move(act));
            }
        }
    }
    req.copy_selection = copy_sel;
    req.copy_link = copy_link;
    if (req.actions.empty() && !copy_sel && !copy_link)
    {
        return false;
    }
    on_actions_menu_requested(req);
    return true;
}

bool MessageListView::invoke_message_action(tesseract::views::MessageActionId id,
                                            const std::string& event_id, tk::Rect anchor)
{
    using Id = tesseract::views::MessageActionId;
    const int idx = message_index_of(event_id);
    // Reply and edit read the row's text; the rest only need the event id.
    const MessageRowData* rowp = idx >= 0 ? &messages_[static_cast<std::size_t>(idx)] : nullptr;
    if ((id == Id::Reply || id == Id::Edit) && !rowp)
    {
        return false;
    }
    if (id == Id::Edit && rowp->forwarded)
    {
        return false;
    }
    switch (id)
    {
    case Id::React:
        if (!on_add_reaction_requested)
        {
            return false;
        }
        on_add_reaction_requested(event_id, anchor);
        return true;
    case Id::Reply:
        if (!on_reply_requested)
        {
            return false;
        }
        on_reply_requested(event_id, rowp->member_label(), rowp->body);
        return true;
    case Id::ReplyInThread:
        if (!on_thread_preview_clicked)
        {
            return false;
        }
        on_thread_preview_clicked(event_id);
        return true;
    case Id::Edit:
        if (!on_edit_requested)
        {
            return false;
        }
        on_edit_requested(event_id, rowp->body, rowp->kind != MessageRowData::Kind::Text);
        return true;
    case Id::SaveSticker:
        if (!on_save_sticker_requested || !rowp || !rowp->source)
        {
            return false;
        }
        // The token, not the URL: an encrypted sticker is decrypted and
        // re-uploaded, which needs its keys.
        on_save_sticker_requested(rowp->source->fetch_token(), rowp->body, rowp->sticker_info_json);
        return true;
    case Id::CopyImage:
        if (!on_copy_image_requested || !rowp || !rowp->source)
        {
            return false;
        }
        on_copy_image_requested(rowp->source->fetch_token());
        return true;
    default:
        if (!on_overflow_action_requested)
        {
            return false;
        }
        on_overflow_action_requested(id, event_id);
        return true;
    }
}

bool MessageListView::copy_context_link()
{
    if (context_link_url_.empty() || !on_set_clipboard)
    {
        return false;
    }
    on_set_clipboard(context_link_url_);
    context_link_url_.clear();
    return true;
}

bool MessageListView::on_pointer_down(tk::Point local)
{
    // A click may move the base selection; drop the keyboard cursor's
    // identity and chosen part so a later Enter can't fire a part the user
    // never saw announced on the clicked row.
    kbd_event_id_.clear();
    kbd_part_key_.clear();
    context_link_url_.clear();
    if (gate_blocks_input_())
    {
        return false; // list not painted yet
    }
    if (nav_loading_)
    {
        return false;
    }

    // Scrollbar thumb wins any hit test — it overlaps row content visually.
    if (thumb_hit(local))
    {
        return tk::ListView::on_pointer_down(local);
    }

    // Any new press outside a text-body selection clears the old selection.
    if (sel_ && !press_sel_)
    {
        const bool was_active = has_selection();
        sel_.reset();
        sel_is_dragging_ = false;
        selection_started_notified_ = false;
        if (was_active && on_selection_cleared)
        {
            on_selection_cleared();
        }
        if (request_repaint_)
        {
            request_repaint_();
        }
    }

    // Thread-preview chip hit: fires on_thread_preview_clicked(root_event_id)
    // and consumes the event so the message-row click handler doesn't also
    // see it. World coordinates because chip_hit_rects_ is recorded in
    // world space by paint_row.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& hit : chip_hit_rects_)
        {
            if (rect_contains(hit.rect, world))
            {
                if (on_thread_preview_clicked)
                {
                    on_thread_preview_clicked(hit.root_event_id);
                }
                return true;
            }
        }
    }

    // Map pan: start drag on Kind::Location rows.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        std::size_t ri = hovered_row_geom_.row_index;
        if (ri < messages_.size() && messages_[ri].kind == MessageRowData::Kind::Location &&
            live_location_has_map(messages_[ri])) // no-fix rows draw no map
        {
            // Where the map was painted: below the sender and any quote, and no
            // wider than a picture.
            const tk::Rect* painted = map_panner_.geom_at(messages_[ri].event_id);
            const tk::Rect map_rect = painted ? *painted : tk::Rect{};
            // The hover action pill (react/reply/thread/edit/more/retry/
            // abort) floats on top of the map thumbnail — let those
            // specific hit-tests further down claim the click instead of
            // starting a pan underneath them (which on release would be
            // read as a map click and open the browser instead).
            const auto over_button = [&](const tk::Rect& btn)
            {
                return btn.w > 0 && rect_contains(btn, world);
            };
            bool over_action_pill = over_button(hovered_row_geom_.react_button) ||
                                    over_button(hovered_row_geom_.reply_button) ||
                                    over_button(hovered_row_geom_.thread_button) ||
                                    over_button(hovered_row_geom_.edit_button) ||
                                    over_button(hovered_row_geom_.more_button) ||
                                    over_button(hovered_row_geom_.retry_button) ||
                                    over_button(hovered_row_geom_.abort_button);
            if (!over_action_pill && rect_contains(map_rect, world))
            {
                map_panner_.begin_pan(ri, local, messages_[ri].map_viewport);
                return true;
            }
        }
    }

    // Voice card hit-test — handled before chips because the voice
    // controls sit in the body block, separate from the trailing chips
    // strip. Check pill (small) then play button then waveform strip.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [event_id, geom] : media_.voice_geom())
        {
            if (geom.speed_pill.w > 0 && rect_contains(geom.speed_pill, world))
            {
                press_voice_event_id_ = event_id;
                press_voice_kind_ = VoicePressKind::SpeedPill;
                return true;
            }
            if (rect_contains(geom.play_button, world))
            {
                press_voice_event_id_ = event_id;
                press_voice_kind_ = VoicePressKind::PlayButton;
                return true;
            }
            if (rect_contains(geom.waveform_strip, world))
            {
                press_voice_event_id_ = event_id;
                press_voice_kind_ = VoicePressKind::Waveform;
                // Immediate seek on press for snappy scrub-start, then
                // subsequent on_pointer_drag callbacks follow the finger.
                for (const auto& row : messages_)
                {
                    if (row.event_id == event_id && row.kind == MessageRowData::Kind::Voice)
                    {
                        media_.handle_voice_scrub_at(row, world.x);
                        break;
                    }
                }
                return true;
            }
        }
    }

    // Audio card hit-test — play button or progress track.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [event_id, geom] : media_.audio_geom())
        {
            if (rect_contains(geom.play_button, world))
            {
                press_audio_event_id_ = event_id;
                press_audio_kind_ = AudioPressKind::PlayButton;
                return true;
            }
            if (geom.progress_track.w > 0 && rect_contains(geom.progress_track, world))
            {
                press_audio_event_id_ = event_id;
                press_audio_kind_ = AudioPressKind::ProgressTrack;
                for (const auto& row : messages_)
                {
                    if (row.event_id == event_id && row.kind == MessageRowData::Kind::Audio)
                    {
                        media_.handle_audio_scrub_at(row, world.x);
                        break;
                    }
                }
                return true;
            }
        }
    }

    // React button hit-test — leftmost cell of the action pill. Checked
    // before reaction chips so the pill cell wins over an underlying chip.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const tk::Rect& rkb = hovered_row_geom_.react_button;
        if (rkb.w > 0 && rect_contains(rkb, world))
        {
            std::size_t row = hovered_row_geom_.row_index;
            if (row < messages_.size())
            {
                press_react_btn_ = true;
                press_react_event_id_ = messages_[row].event_id;
                return true;
            }
        }
    }

    // Reply button hit-test — check before reaction chips so it has priority.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const tk::Rect& rb = hovered_row_geom_.reply_button;
        if (rb.w > 0 && rect_contains(rb, world))
        {
            std::size_t row = hovered_row_geom_.row_index;
            if (row < messages_.size())
            {
                press_reply_btn_ = true;
                press_reply_event_id_ = messages_[row].event_id;
                return true;
            }
        }
    }

    // Thread button hit-test.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const tk::Rect& tb = hovered_row_geom_.thread_button;
        if (tb.w > 0 && rect_contains(tb, world))
        {
            std::size_t row = hovered_row_geom_.row_index;
            if (row < messages_.size())
            {
                press_thread_btn_ = true;
                press_thread_event_id_ = messages_[row].event_id;
                return true;
            }
        }
    }

    // Edit button hit-test.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const tk::Rect& eb = hovered_row_geom_.edit_button;
        if (eb.w > 0 && rect_contains(eb, world))
        {
            std::size_t row = hovered_row_geom_.row_index;
            if (row < messages_.size())
            {
                press_edit_btn_ = true;
                press_edit_event_id_ = messages_[row].event_id;
                return true;
            }
        }
    }

    // More (⋯) button hit-test.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const tk::Rect& mb = hovered_row_geom_.more_button;
        if (mb.w > 0 && rect_contains(mb, world))
        {
            std::size_t row = hovered_row_geom_.row_index;
            if (row < messages_.size())
            {
                press_more_btn_ = true;
                press_more_event_id_ = messages_[row].event_id;
                return true;
            }
        }
    }

    // Retry/abort pending send buttons.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        if (hovered_row_geom_.retry_button.w > 0 &&
            rect_contains(hovered_row_geom_.retry_button, world))
        {
            std::size_t ri = hovered_row_geom_.row_index;
            if (ri < messages_.size())
            {
                press_retry_btn_ = true;
                press_pending_txn_id_ = messages_[ri].pending_txn_id;
            }
            return true;
        }
        if (hovered_row_geom_.abort_button.w > 0 &&
            rect_contains(hovered_row_geom_.abort_button, world))
        {
            std::size_t ri = hovered_row_geom_.row_index;
            if (ri < messages_.size())
            {
                press_abort_btn_ = true;
                press_pending_txn_id_ = messages_[ri].pending_txn_id;
            }
            return true;
        }
    }

    // Quote-block hit-test — lets the user jump to the original message.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [eid, rect] : quote_block_geom_)
        {
            if (rect_contains(rect, world))
            {
                press_quote_ = true;
                press_quote_event_id_ = eid;
                return true;
            }
        }
    }

    // Forward-attribution hit-test — lets the user open the original message.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [eid, rect] : forward_line_geom_)
        {
            if (rect_contains(rect, world))
            {
                press_forward_ = true;
                press_forward_event_id_ = eid;
                return true;
            }
        }
    }

    // Poll card hit-test (geometry only exists for interactive cards).
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        if (const auto* hit = polls_.hit_test(world))
        {
            press_poll_ = true;
            press_poll_hit_ = *hit;
            return true;
        }
    }

    // URL preview card hit-test.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& hit : previews_.geometry())
        {
            if (rect_contains(hit.rect, world))
            {
                press_preview_ = true;
                press_preview_url_ = hit.url;
                return true;
            }
        }
    }

    // Inline hyperlink hit-test — capture press if pointer lands on a link
    // glyph in a rich-text body (avoids swallowing the event for non-links).
    {
        press_link_url_.clear();
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        std::size_t row = hovered_row_geom_.row_index;
        if (row < messages_.size())
        {
            const auto& m = messages_[row];
            const LinkLayout* le = link_cache_.peek(m.event_id);
            if (le)
            {
                press_link_url_ = link_at_world(*le, world);
                if (!press_link_url_.empty())
                {
                    return true;
                }
            }
        }
    }

    // Gallery cell click-to-view hit-test (before video/image: a gallery row
    // never records those, but the cells are the more specific target).
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [key, hit] : gallery_item_geom_)
        {
            if (rect_contains(hit.world_rect, world))
            {
                press_gallery_ = true;
                press_gallery_key_ = key;
                return true;
            }
        }
    }

    // Video thumbnail click-to-view hit-test (before image so it wins when
    // video_geom_ and image_geom_ happen to overlap for the same event_id).
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [eid, hit] : video_geom_)
        {
            if (rect_contains(hit.world_rect, world))
            {
                press_video_ = true;
                press_video_eid_ = eid;
                return true;
            }
        }
    }

    // Image / sticker click-to-view hit-test.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [eid, hit] : image_geom_)
        {
            if (rect_contains(hit.world_rect, world))
            {
                press_image_ = true;
                press_image_eid_ = eid;
                return true;
            }
        }
    }

    // File card click-to-download hit-test.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        for (const auto& [eid, hit] : file_geom_)
        {
            if (rect_contains(hit.world_rect, world))
            {
                press_file_ = true;
                press_file_eid_ = eid;
                return true;
            }
        }
    }

    // Sender avatar / name hit-test. Resolves the row from the click point
    // (index_at) so we don't depend on hovered_row_geom_ being repopulated by
    // a paint pass after the last hover change. Continuation status comes
    // straight from Adapter::is_cont — the same function paint uses to decide
    // whether to draw the avatar+name strip at all — so the hit-test rect
    // exactly matches what's on screen, including the time-window regrouping
    // that the previous heuristic ignored.
    {
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        int ri_int = index_at(local);
        if (ri_int >= 0 && adapter_)
        {
            std::size_t ri = static_cast<std::size_t>(ri_int);
            if (ri < messages_.size())
            {
                const auto& m = messages_[ri];
                const bool is_virtual = is_virtual_event(m.kind);
                if (!is_virtual && !adapter_->is_cont(ri) && !m.sender.empty())
                {
                    // Only what was painted: each layout puts (or omits) the
                    // avatar and name in its own place.
                    const auto hit = sender_geom_.find(ri);
                    if (hit != sender_geom_.end())
                    {
                        if (rect_contains(hit->second.avatar, world) ||
                            rect_contains(hit->second.name, world))
                        {
                            press_sender_ = true;
                            press_sender_user_id_ = m.sender;
                            press_sender_display_name_ = m.sender_name;
                            press_sender_avatar_url_ = m.sender_avatar_url;
                            return true;
                        }
                    }
                }
            }
        }
    }

    int chip_idx = -1;
    HoverTarget t = chip_hit_at(hovered_row_geom_, bounds(), local, chip_idx);
    if (t == HoverTarget::None)
    {
        // Spoiler reveal + text-selection anchor: capture click on the row
        // at the click point. Uses index_at(local) instead of
        // hovered_row_geom_.row_index because on_pointer_move() invalidates
        // the geom to (size_t)-1 on every hovered-row change and only the
        // next paint repopulates it — so a click landing before that next
        // paint would read SIZE_MAX and silently skip both blocks.
        int row_at = index_at(local);
        std::size_t row = row_at >= 0 ? static_cast<std::size_t>(row_at) : messages_.size();
        if (row < messages_.size())
        {
            const auto& m = messages_[row];
            if (m.kind == MessageRowData::Kind::Membership || adapter_->membership_row_grouped(row))
            {
                // A click on a line's target avatar opens that user's
                // profile, same as a message sender's avatar.
                const tk::Point world{local.x + bounds().x, local.y + bounds().y};
                tk::Rect line = content_row_rect_(row_at);
                line.h = kPinnedEventH;
                std::size_t line_index = 0;
                for (std::size_t r : adapter_->membership_avatar_rows(row))
                {
                    const auto& member_row = messages_[r];
                    if (!member_row.membership_target_user_id.empty() &&
                        adapter_->membership_avatar_hit_at(row, line_index, line, world))
                    {
                        press_sender_ = true;
                        press_sender_user_id_ = member_row.membership_target_user_id;
                        press_sender_display_name_ = member_row.membership_target_name;
                        press_sender_avatar_url_ = member_row.membership_target_avatar_url;
                        return true;
                    }
                    line.y += kPinnedEventH;
                    ++line_index;
                }
                std::size_t start = adapter_->membership_group_start_of(row);
                // Groups whose collapsed summary already shows every event
                // (one per action) have nothing to expand; leave the click
                // unconsumed (falls through, same as other system rows).
                if (adapter_->membership_group_expandable(start))
                {
                    press_membership_group_ = true;
                    press_membership_group_key_ = messages_[start].event_id;
                    return true;
                }
            }
            if (m.formatted_body.find("data-mx-spoiler") != std::string::npos &&
                !spoilers_.is_revealed(m.event_id))
            {
                press_spoiler_ = true;
                press_spoiler_eid_ = m.event_id;
                return true;
            }

            // Expand / Collapse button under a long code block.
            if (m.kind == MessageRowData::Kind::Text || m.kind == MessageRowData::Kind::Notice ||
                m.kind == MessageRowData::Kind::Emote)
            {
                const tk::Point cw{local.x + bounds().x, local.y + bounds().y};
                const LinkLayout* cle = link_cache_.peek(m.event_id);
                if (const SectionLayout* cs = cle ? code_toggle_at(*cle, cw) : nullptr)
                {
                    press_code_toggle_ = true;
                    press_code_toggle_eid_ = m.event_id;
                    press_code_toggle_block_ = cs->code_block;
                    return true;
                }
            }

            // Text selection anchor: single/double/triple click on text bodies.
            if (m.kind == MessageRowData::Kind::Text || m.kind == MessageRowData::Kind::Notice ||
                m.kind == MessageRowData::Kind::Emote)
            {
                tk::Point world{local.x + bounds().x, local.y + bounds().y};
                const LinkLayout* le = link_cache_.peek(m.event_id);
                if (le)
                {
                    auto bump_click = [&]()
                    {
                        int64_t now_ms = steady_ms_now();
                        float dx = world.x - last_down_pt_.x;
                        float dy = world.y - last_down_pt_.y;
                        bool same_spot = (dx * dx + dy * dy) < 64.0f;
                        click_count_ =
                            (now_ms - last_down_time_ms_ < 500 && same_spot) ? click_count_ + 1 : 1;
                        last_down_time_ms_ = now_ms;
                        last_down_pt_ = world;
                    };

                    // A Markdown table: anchor a selection at the cell under
                    // the pointer (or the nearest cell if the click landed in
                    // padding / a border). Dragging extends it into a
                    // rectangular block of cells.
                    for (int si = 0; std::cmp_less(si, le->sections.size()); ++si)
                    {
                        const SectionLayout& sec = le->sections[si];
                        if (sec.kind != BodyBlock::Kind::Table ||
                            !rect_contains(table_bounds(sec), world))
                        {
                            continue;
                        }

                        auto [ar, ac] = table_row_col_at(sec, world);
                        const TableCellBox* cb = cell_of(sec, ar, ac);
                        int cidx = 0;
                        if (cb && cb->layout)
                        {
                            const float clx = world.x - sec.origin.x - cb->rect.x - cb->text_dx;
                            const float cly = world.y - sec.origin.y - cb->rect.y;
                            int idx = cb->layout->char_index_at({clx, cly});
                            cidx = idx >= 0
                                       ? idx
                                       : (clx <= 0.0f
                                              ? 0
                                              : static_cast<int>(spans_to_plain(cb->spans).size()));
                        }
                        bump_click();
                        const std::string cplain = cb ? spans_to_plain(cb->spans) : std::string{};
                        Selection s;
                        s.anchor_event_id = m.event_id;
                        s.head_event_id = m.event_id;
                        s.in_table = true;
                        s.table_section = si;
                        s.anchor_row = s.head_row = ar;
                        s.anchor_col = s.head_col = ac;
                        if (click_count_ >= 3)
                        {
                            auto [lo, hi] = line_range_in_text(cplain, cidx);
                            s.anchor_byte = lo;
                            s.head_byte = hi;
                            sel_is_dragging_ = true;
                        }
                        else if (click_count_ == 2)
                        {
                            auto [lo, hi] = word_range_in_text(cplain, cidx);
                            s.anchor_byte = lo;
                            s.head_byte = hi;
                            sel_is_dragging_ = true;
                        }
                        else
                        {
                            s.anchor_byte = cidx;
                            s.head_byte = cidx;
                            sel_is_dragging_ = false;
                        }
                        sel_ = s;
                        press_sel_ = true;
                        notify_selection_started_if_active_();
                        if (request_repaint_)
                        {
                            request_repaint_();
                        }
                        return true;
                    }

                    int idx = char_at_world(*le, world);
                    if (idx >= 0)
                    {
                        bump_click();

                        const std::string& plain = le->plain;
                        if (click_count_ >= 3)
                        {
                            auto [lo, hi] = line_range_in_text(plain, idx);
                            sel_ = Selection{m.event_id, lo, m.event_id, hi};
                            sel_is_dragging_ = true;
                        }
                        else if (click_count_ == 2)
                        {
                            auto [lo, hi] = word_range_in_text(plain, idx);
                            sel_ = Selection{m.event_id, lo, m.event_id, hi};
                            sel_is_dragging_ = true;
                        }
                        else
                        {
                            sel_ = Selection{m.event_id, idx, m.event_id, idx};
                            sel_is_dragging_ = false;
                        }
                        press_sel_ = true;
                        notify_selection_started_if_active_();
                        if (request_repaint_)
                        {
                            request_repaint_();
                        }
                        return true;
                    }
                }
            }
        }
        return tk::ListView::on_pointer_down(local);
    }
    std::size_t row = hovered_row_geom_.row_index;
    if (row >= messages_.size())
    {
        return tk::ListView::on_pointer_down(local);
    }
    press_target_ = t;
    press_chip_idx_ = chip_idx;
    press_event_id_ = messages_[row].event_id;
    return true;
}

void MessageListView::on_pointer_up(tk::Point local, bool inside_self)
{
    if (gate_blocks_input_())
    {
        return;
    }
    if (nav_loading_)
    {
        return;
    }

    // Selection drag ended.
    if (press_sel_)
    {
        press_sel_ = false;
        if (!sel_is_dragging_)
        {
            // Single click on text body: clear any selection and propagate as
            // a normal message click so on_message_clicked still fires.
            std::string fire_eid = (inside_self && sel_) ? sel_->anchor_event_id : std::string{};
            sel_.reset();
            selection_started_notified_ = false;
            if (request_repaint_)
            {
                request_repaint_();
            }
            sel_is_dragging_ = false;
            tk::ListView::on_pointer_up(local, inside_self);
            if (!fire_eid.empty() && on_message_clicked)
            {
                on_message_clicked(fire_eid);
            }
            return;
        }
        sel_is_dragging_ = false;
        tk::ListView::on_pointer_up(local, inside_self);
        return;
    }

    // Map pan: end drag. A release with no meaningful movement is treated
    // as a click. When the location's body is itself a maps URL (e.g. one
    // sent via the "send maps links as location" composer feature), open
    // that verbatim so every recipient lands on the exact link the sender
    // pasted; otherwise fall back to a synthesized openstreetmap.org view.
    if (map_panner_.panning())
    {
        std::size_t ri = map_panner_.active_row();
        bool was_click = map_panner_.end_pan(local);
        tk::ListView::on_pointer_up(local, inside_self);
        if (was_click && inside_self && ri < messages_.size() && on_link_clicked)
        {
            const MessageRowData& m = messages_[ri];
            on_link_clicked(location_click_url(m.location_description, m.location_lat,
                                               m.location_lon, m.map_viewport.zoom));
        }
        return;
    }

    if (press_spoiler_)
    {
        bool fire = inside_self && !press_spoiler_eid_.empty();
        std::string eid = std::move(press_spoiler_eid_);
        press_spoiler_ = false;
        press_spoiler_eid_.clear();
        if (fire)
        {
            spoilers_.reveal(eid);
            invalidate_data();
        }
        return;
    }
    if (press_code_toggle_)
    {
        const bool fire = inside_self && !press_code_toggle_eid_.empty();
        std::string eid = std::move(press_code_toggle_eid_);
        const int block = press_code_toggle_block_;
        press_code_toggle_ = false;
        press_code_toggle_eid_.clear();
        press_code_toggle_block_ = -1;
        if (fire)
        {
            code_blocks_.toggle(eid, block);
            invalidate_data();
        }
        return;
    }
    if (press_membership_group_)
    {
        bool fire = inside_self && !press_membership_group_key_.empty();
        std::string key = std::move(press_membership_group_key_);
        press_membership_group_ = false;
        press_membership_group_key_.clear();
        if (fire)
        {
            membership_groups_.toggle(key);
            int start_idx = message_index_of(key);
            if (start_idx >= 0)
            {
                std::size_t start = static_cast<std::size_t>(start_idx);
                std::size_t end = adapter_->membership_group_end(start);
                invalidate_rows(start, end);
            }
            else
            {
                invalidate_data();
            }
        }
        return;
    }
    if (press_sender_)
    {
        std::string uid = std::move(press_sender_user_id_);
        std::string name = std::move(press_sender_display_name_);
        std::string aurl = std::move(press_sender_avatar_url_);
        press_sender_ = false;
        press_sender_user_id_.clear();
        press_sender_display_name_.clear();
        press_sender_avatar_url_.clear();
        if (inside_self && on_sender_clicked)
        {
            on_sender_clicked(std::move(uid), std::move(name), std::move(aurl));
        }
        return;
    }
    if (press_audio_kind_ != AudioPressKind::None)
    {
        AudioPressKind kind = press_audio_kind_;
        std::string ev = std::move(press_audio_event_id_);
        press_audio_kind_ = AudioPressKind::None;
        press_audio_event_id_.clear();
        if (!inside_self || ev.empty())
        {
            return;
        }
        // Track scrub already moved the playhead on pointer-down/drag.
        if (kind == AudioPressKind::ProgressTrack)
        {
            return;
        }
        // PlayButton — confirm pointer is still over the button.
        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const auto* geom = media_.audio_geom_at(ev);
        if (!geom)
        {
            return;
        }
        if (!rect_contains(geom->play_button, world))
        {
            return;
        }
        for (const auto& row : messages_)
        {
            if (row.event_id == ev && row.kind == MessageRowData::Kind::Audio)
            {
                media_.handle_audio_play_click(row);
                return;
            }
        }
        return;
    }
    if (press_voice_kind_ != VoicePressKind::None)
    {
        VoicePressKind kind = press_voice_kind_;
        std::string ev = std::move(press_voice_event_id_);
        press_voice_kind_ = VoicePressKind::None;
        press_voice_event_id_.clear();
        if (!inside_self || ev.empty())
        {
            return;
        }
        // Scrub presses already moved the playhead in-flight; nothing left
        // to confirm on release.
        if (kind == VoicePressKind::Waveform)
        {
            return;
        }

        tk::Point world{local.x + bounds().x, local.y + bounds().y};
        const auto* geom = media_.voice_geom_at(ev);
        if (!geom)
        {
            return;
        }
        const tk::Rect& target =
            (kind == VoicePressKind::PlayButton) ? geom->play_button : geom->speed_pill;
        if (target.w <= 0 || !rect_contains(target, world))
        {
            return;
        }
        if (kind == VoicePressKind::SpeedPill)
        {
            media_.handle_voice_speed_click();
            return;
        }
        // PlayButton.
        for (const auto& row : messages_)
        {
            if (row.event_id == ev && row.kind == MessageRowData::Kind::Voice)
            {
                media_.handle_voice_play_click(row);
                return;
            }
        }
        return;
    }
    if (press_react_btn_)
    {
        bool fire = inside_self && !press_react_event_id_.empty();
        std::string ev = std::move(press_react_event_id_);
        press_react_btn_ = false;
        press_react_event_id_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const tk::Rect& rkb = hovered_row_geom_.react_button;
            if (rkb.w > 0 && rect_contains(rkb, world))
            {
                if (on_add_reaction_requested)
                {
                    on_add_reaction_requested(ev, rkb);
                }
            }
        }
        return;
    }
    if (press_reply_btn_)
    {
        bool fire = inside_self && !press_reply_event_id_.empty();
        std::string ev = std::move(press_reply_event_id_);
        press_reply_btn_ = false;
        press_reply_event_id_.clear();
        if (fire)
        {
            // Confirm the pointer is still over the reply button.
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const tk::Rect& rb = hovered_row_geom_.reply_button;
            if (rb.w > 0 && rect_contains(rb, world))
            {
                // Find the row to get sender_name + body_preview.
                for (const auto& row : messages_)
                {
                    if (row.event_id == ev)
                    {
                        if (on_reply_requested)
                        {
                            on_reply_requested(ev, row.member_label(), row.body);
                        }
                        break;
                    }
                }
            }
        }
        return;
    }
    if (press_thread_btn_)
    {
        bool fire = inside_self && !press_thread_event_id_.empty();
        std::string ev = std::move(press_thread_event_id_);
        press_thread_btn_ = false;
        press_thread_event_id_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const tk::Rect& tb = hovered_row_geom_.thread_button;
            if (tb.w > 0 && rect_contains(tb, world))
            {
                if (on_thread_preview_clicked)
                {
                    on_thread_preview_clicked(ev);
                }
            }
        }
        return;
    }
    if (press_edit_btn_)
    {
        bool fire = inside_self && !press_edit_event_id_.empty();
        std::string ev = std::move(press_edit_event_id_);
        press_edit_btn_ = false;
        press_edit_event_id_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const tk::Rect& eb = hovered_row_geom_.edit_button;
            if (eb.w > 0 && rect_contains(eb, world))
            {
                for (const auto& row : messages_)
                {
                    if (row.event_id == ev)
                    {
                        if (on_edit_requested)
                        {
                            on_edit_requested(ev, row.body, row.kind != MessageRowData::Kind::Text);
                        }
                        break;
                    }
                }
            }
        }
        return;
    }
    if (press_more_btn_)
    {
        bool fire = inside_self && !press_more_event_id_.empty();
        std::string ev = std::move(press_more_event_id_);
        press_more_btn_ = false;
        press_more_event_id_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const tk::Rect& mb = hovered_row_geom_.more_button;
            if (mb.w > 0 && rect_contains(mb, world))
            {
                open_actions_menu_(message_index_of(ev), mb, /*full=*/false, false, false);
            }
        }
        return;
    }
    if (press_retry_btn_)
    {
        bool fire = inside_self && !press_pending_txn_id_.empty();
        std::string txn = std::move(press_pending_txn_id_);
        press_retry_btn_ = false;
        press_pending_txn_id_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const tk::Rect& rb = hovered_row_geom_.retry_button;
            if (rb.w > 0 && rect_contains(rb, world))
            {
                const MessageRowData* blocked = nullptr;
                for (const auto& row : messages_)
                {
                    if (row.pending_txn_id == txn && send_block::is_block_code(row.pending_error))
                    {
                        blocked = &row;
                        break;
                    }
                }
                if (blocked && on_retry_blocked_send)
                {
                    on_retry_blocked_send(txn, blocked->pending_error,
                                          blocked->pending_error_users);
                }
                else if (on_retry_send)
                {
                    on_retry_send(txn);
                }
            }
        }
        return;
    }
    if (press_abort_btn_)
    {
        bool fire = inside_self && !press_pending_txn_id_.empty();
        std::string txn = std::move(press_pending_txn_id_);
        press_abort_btn_ = false;
        press_pending_txn_id_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const tk::Rect& ab = hovered_row_geom_.abort_button;
            if (ab.w > 0 && rect_contains(ab, world))
            {
                if (on_abort_send)
                {
                    on_abort_send(txn);
                }
            }
        }
        return;
    }
    if (press_quote_)
    {
        bool fire = inside_self && !press_quote_event_id_.empty();
        std::string ev = std::move(press_quote_event_id_);
        press_quote_ = false;
        press_quote_event_id_.clear();
        if (fire)
        {
            jump_to_reply_original_(ev);
        }
        return;
    }

    if (press_forward_)
    {
        const bool fire = inside_self && !press_forward_event_id_.empty();
        std::string ev = std::move(press_forward_event_id_);
        press_forward_ = false;
        press_forward_event_id_.clear();
        if (fire && on_forward_origin_clicked)
        {
            const int idx = message_index_of(ev);
            if (idx >= 0 && messages_[static_cast<std::size_t>(idx)].has_forward_link())
            {
                const MessageRowData& row = messages_[static_cast<std::size_t>(idx)];
                // Copies: the callback may rebuild the list under us.
                const std::string rid = row.forwarded_room_id;
                const std::string eid = row.forwarded_event_id;
                on_forward_origin_clicked(rid, eid);
            }
        }
        return;
    }

    if (!press_link_url_.empty())
    {
        std::string url = std::move(press_link_url_);
        press_link_url_.clear();
        if (inside_self)
        {
            open_link_(url);
        }
        return;
    }

    if (press_poll_)
    {
        const PollCardDisplay::Hit pressed = std::move(press_poll_hit_);
        press_poll_ = false;
        press_poll_hit_ = {};
        if (inside_self)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            const auto* now = polls_.hit_test(world);
            if (now && now->type == pressed.type && now->event_id == pressed.event_id &&
                now->answer_id == pressed.answer_id)
            {
                fire_poll_hit_(*now);
            }
        }
        return;
    }

    if (press_preview_)
    {
        bool fire = inside_self && !press_preview_url_.empty();
        std::string url = std::move(press_preview_url_);
        press_preview_ = false;
        press_preview_url_.clear();
        if (fire)
        {
            // Confirm pointer is still inside the card rect on release.
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            for (const auto& hit : previews_.geometry())
            {
                if (hit.url == url && rect_contains(hit.rect, world))
                {
                    if (on_link_clicked)
                    {
                        on_link_clicked(url);
                    }
                    break;
                }
            }
        }
        return;
    }

    if (press_gallery_)
    {
        const bool fire = inside_self && !press_gallery_key_.empty();
        std::string key = std::move(press_gallery_key_);
        press_gallery_ = false;
        press_gallery_key_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            auto it = gallery_item_geom_.find(key);
            if (it != gallery_item_geom_.end() && rect_contains(it->second.world_rect, world))
            {
                const std::string eid = it->second.event_id;
                const std::size_t index = it->second.item_index;
                if (media_is_hidden_by_eid_(eid))
                {
                    // MSC4278: reveal a suppressed gallery instead of opening it.
                    if (on_reveal_media)
                    {
                        on_reveal_media(eid);
                    }
                }
                else
                {
                    fire_gallery_clicked_(eid, index);
                }
            }
        }
        return;
    }

    if (press_video_)
    {
        bool fire = inside_self && !press_video_eid_.empty();
        std::string eid = std::move(press_video_eid_);
        press_video_ = false;
        press_video_eid_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            auto it = video_geom_.find(eid);
            if (it != video_geom_.end() && rect_contains(it->second.world_rect, world))
            {
                // MSC4278: reveal a suppressed video instead of opening it.
                if (media_is_hidden_by_eid_(eid))
                {
                    if (on_reveal_media)
                    {
                        on_reveal_media(eid);
                    }
                }
                else if (on_video_clicked)
                {
                    on_video_clicked(it->second);
                }
            }
        }
        return;
    }

    if (press_image_)
    {
        bool fire = inside_self && !press_image_eid_.empty();
        std::string eid = std::move(press_image_eid_);
        press_image_ = false;
        press_image_eid_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            auto it = image_geom_.find(eid);
            if (it != image_geom_.end() && rect_contains(it->second.world_rect, world))
            {
                // MSC4278: a click on a suppressed-media tile reveals it
                // instead of opening the viewer.
                if (media_is_hidden_by_eid_(eid))
                {
                    if (on_reveal_media)
                    {
                        on_reveal_media(eid);
                    }
                }
                else if (on_image_clicked)
                {
                    on_image_clicked(it->second);
                }
            }
        }
        return;
    }

    if (press_file_)
    {
        bool fire = inside_self && !press_file_eid_.empty();
        std::string eid = std::move(press_file_eid_);
        press_file_ = false;
        press_file_eid_.clear();
        if (fire)
        {
            tk::Point world{local.x + bounds().x, local.y + bounds().y};
            auto it = file_geom_.find(eid);
            if (it != file_geom_.end() && rect_contains(it->second.world_rect, world) &&
                on_file_clicked)
            {
                on_file_clicked(it->second);
            }
        }
        return;
    }

    if (press_target_ == HoverTarget::None)
    {
        tk::ListView::on_pointer_up(local, inside_self);
        return;
    }
    HoverTarget t = press_target_;
    int idx = press_chip_idx_;
    std::string ev = std::move(press_event_id_);
    press_target_ = HoverTarget::None;
    press_chip_idx_ = -1;
    press_event_id_.clear();
    if (!inside_self)
    {
        return;
    }

    if (t == HoverTarget::Chip)
    {
        // Confirm the release still lands on the same chip.
        int now_idx = -1;
        HoverTarget now_t = chip_hit_at(hovered_row_geom_, bounds(), local, now_idx);
        if (now_t != HoverTarget::Chip || now_idx != idx)
        {
            return;
        }
        // Resolve the row by the event_id captured at press, NOT by the
        // positional row_index painted into hovered_row_geom_: an SDK
        // insert/remove between paint and this release can shift rows, and
        // a stale positional index would read the reaction key off the
        // wrong message.
        if (ev.empty())
        {
            return;
        }
        const MessageRowData* mrow = nullptr;
        for (const auto& m : messages_)
        {
            if (m.event_id == ev)
            {
                mrow = &m;
                break;
            }
        }
        if (!mrow)
        {
            return;
        }
        const auto& reactions = mrow->reactions;
        if (idx < 0 || static_cast<std::size_t>(idx) >= reactions.size())
        {
            return;
        }
        if (on_reaction_toggled)
        {
            const auto& r = reactions[idx];
            const std::string src = r.source ? r.source->mxc_url() : std::string();
            auto& pop = chip_press_scale_[ev + "|" + r.key];
            pop.reset(1.15f);
            pop.set_target(1.0f);
            if (request_repaint_)
            {
                request_repaint_();
            }
            on_reaction_toggled(ev, r.key, src);
        }
    }
    else if (t == HoverTarget::AddButton)
    {
        // Re-confirm the release lands on the in-strip + chip before firing.
        int now_idx = -1;
        HoverTarget now_t = chip_hit_at(hovered_row_geom_, bounds(), local, now_idx);
        if (now_t != HoverTarget::AddButton)
        {
            return;
        }
        if (on_add_reaction_requested)
        {
            on_add_reaction_requested(ev, hovered_row_geom_.add_button);
        }
    }
    else if (t == HoverTarget::ReceiptOverflow)
    {
        // Re-confirm the release still lands on the pill.
        int now_idx = -1;
        HoverTarget now_t = chip_hit_at(hovered_row_geom_, bounds(), local, now_idx);
        if (now_t != HoverTarget::ReceiptOverflow)
        {
            return;
        }
        if (ev.empty() || !on_receipt_overflow_clicked)
        {
            return;
        }
        for (const auto& m : messages_)
        {
            if (m.event_id != ev)
            {
                continue;
            }
            const std::size_t visible = std::min(m.read_receipts.size(), kReceiptCap);
            std::vector<tesseract::ReadReceipt> hidden(m.read_receipts.begin() +
                                                           static_cast<std::ptrdiff_t>(visible),
                                                       m.read_receipts.end());
            on_receipt_overflow_clicked(ev, hovered_row_geom_.receipt_overflow, std::move(hidden));
            break;
        }
    }
}

std::string MessageListView::newest_visible_real_event_id() const
{
    auto [first, last] = visible_range();
    // Clamp: the adapter count includes the virtual typing row at index
    // messages_.size(), so visible_range() can return last == messages_.size().
    int actual_last = std::min(last, static_cast<int>(messages_.size()) - 1);
    if (actual_last < 0)
    {
        return {};
    }
    using Kind = MessageRowData::Kind;
    for (int i = actual_last; i >= first; --i)
    {
        const auto& row = messages_[static_cast<std::size_t>(i)];
        if (row.kind != Kind::DaySeparator && row.kind != Kind::ReadMarker &&
            row.kind != Kind::TimelineStart && !row.event_id.empty())
        {
            return row.event_id;
        }
    }
    return {};
}

void MessageListView::maybe_notify_receipt_() const
{
    if (!on_receipt_needed)
    {
        return;
    }
    auto eid = newest_visible_real_event_id();
    if (!receipt_tracker_.should_fire(eid))
    {
        return;
    }
    receipt_tracker_.mark(eid);
    on_receipt_needed(eid);
}

std::vector<std::string> MessageListView::collect_visible_media_keys_() const
{
    std::vector<std::string> keys;
    auto [first, last] = visible_range();
    // visible_range() can return last == messages_.size() (the virtual typing
    // row); clamp to the real rows.
    int actual_last = std::min(last, static_cast<int>(messages_.size()) - 1);
    if (first < 0 || actual_last < first)
    {
        return keys;
    }
    using Kind = MessageRowData::Kind;
    for (int i = first; i <= actual_last; ++i)
    {
        const auto& m = messages_[static_cast<std::size_t>(i)];
        if (m.kind == Kind::DaySeparator || m.kind == Kind::ReadMarker ||
            m.kind == Kind::TimelineStart)
        {
            continue;
        }
        // The image provider displays thumbnail-if-present, else the source;
        // its fetch_token() is exactly the key the shell registered for the
        // fetch, so this is the token to re-prioritize.
        const auto* look = m.thumbnail ? m.thumbnail.get() : m.source.get();
        if (look)
        {
            std::string tok = look->fetch_token();
            if (!tok.empty())
            {
                keys.push_back(std::move(tok));
            }
        }
    }
    return keys;
}

std::vector<std::string> MessageListView::collect_visible_avatar_urls_() const
{
    std::vector<std::string> urls;
    auto [first, last] = visible_range();
    int actual_last = std::min(last, static_cast<int>(messages_.size()) - 1);
    if (first < 0 || actual_last < first)
    {
        return urls;
    }
    std::unordered_set<std::string> seen;
    for (int i = first; i <= actual_last; ++i)
    {
        const auto& m = messages_[static_cast<std::size_t>(i)];
        if (!m.sender_avatar_url.empty() && seen.insert(m.sender_avatar_url).second)
        {
            urls.push_back(m.sender_avatar_url);
        }
        // MSC4144 profile avatar (the row draws this one, not the member's).
        if (const std::string& dk = m.display_avatar_key(); !dk.empty() && seen.insert(dk).second)
        {
            urls.push_back(dk);
        }
        if (!m.membership_target_avatar_url.empty() &&
            seen.insert(m.membership_target_avatar_url).second)
        {
            urls.push_back(m.membership_target_avatar_url);
        }
        for (const auto& rr : m.read_receipts)
        {
            if (!rr.avatar_url.empty() && seen.insert(rr.avatar_url).second)
            {
                urls.push_back(rr.avatar_url);
            }
        }
    }
    return urls;
}

std::vector<tk::MediaPrefetchKey> MessageListView::collect_prefetchable_media_keys() const
{
    std::vector<tk::MediaPrefetchKey> keys;
    auto [first, last] = visible_range();
    int actual_last = std::min(last, static_cast<int>(messages_.size()) - 1);
    if (first < 0 || actual_last < first)
    {
        return keys;
    }
    using Kind = MessageRowData::Kind;
    // Dedups avatar mxcs across rows (a sender/reply-target/read-receipt
    // avatar commonly repeats), mirroring collect_visible_avatar_urls_()'s
    // own dedup — avoids redundant disk reads/decodes for the same mxc
    // within one batch (run_media_prefetch_impl_'s "already warm" check
    // only catches a key already in the DECODED cache, not a duplicate
    // appearing twice in this collector's own output).
    std::unordered_set<std::string> seen_avatars;
    auto push_avatar = [&](const std::string& mxc)
    {
        if (!mxc.empty() && seen_avatars.insert(mxc).second)
        {
            keys.push_back({tk::CacheKey::thumbnail(mxc, tesseract::visual::kAvatarCacheSize,
                                                    tesseract::visual::kAvatarCacheSize),
                            tk::MediaKind::UserAvatar});
        }
    };
    for (int i = first; i <= actual_last; ++i)
    {
        const auto& m = messages_[static_cast<std::size_t>(i)];
        push_avatar(m.sender_avatar_url);
        push_avatar(m.display_avatar_key());
        push_avatar(m.membership_target_avatar_url);
        for (const auto& rr : m.read_receipts)
        {
            push_avatar(rr.avatar_url);
        }
        // Mirrors ShellBase::ensure_row_media_'s per-kind fetch decisions —
        // same tokens, same MediaKind tags, same requested sizes — so the
        // disk key this pass warms matches exactly what the real fetch
        // path (and, for MediaThumbnail, run_media_prefetch_impl_'s
        // thumb_key derivation) would use.
        if (m.kind == Kind::Image)
        {
            if (m.thumbnail)
            {
                if (std::string tok = m.thumbnail->fetch_token(); !tok.empty())
                {
                    keys.push_back(
                        {tk::CacheKey::thumbnail(tok, tesseract::visual::kMaxInlineImageWidth,
                                                 tesseract::visual::kMaxInlineImageHeight),
                         tk::MediaKind::MediaThumbnail});
                }
            }
            if (m.source)
            {
                if (std::string tok = m.source->fetch_token(); !tok.empty())
                {
                    keys.push_back(
                        {tk::CacheKey::media(std::move(tok)), tk::MediaKind::MediaImage});
                }
            }
        }
        else if (m.kind == Kind::Sticker)
        {
            // Both thumbnail and source use MediaKind::Sticker (not
            // MediaThumbnail) — see ensure_row_media_'s Sticker branch.
            if (m.thumbnail)
            {
                if (std::string tok = m.thumbnail->fetch_token(); !tok.empty())
                {
                    keys.push_back({tk::CacheKey::media(std::move(tok)), tk::MediaKind::Sticker});
                }
            }
            if (m.source)
            {
                if (std::string tok = m.source->fetch_token(); !tok.empty())
                {
                    keys.push_back({tk::CacheKey::media(std::move(tok)), tk::MediaKind::Sticker});
                }
            }
        }
        else if (m.kind == Kind::Video && m.video_has_server_thumbnail && m.thumbnail)
        {
            // A video with no server thumbnail uses the client-generated
            // "thumb::" sentinel instead (see video_has_server_thumbnail's
            // doc comment) — that path is excluded by
            // run_media_prefetch_impl_'s sentinel skip, not handled here.
            if (std::string tok = m.thumbnail->fetch_token(); !tok.empty())
            {
                keys.push_back(
                    {tk::CacheKey::thumbnail(tok, tesseract::visual::kMaxInlineImageWidth,
                                             tesseract::visual::kMaxInlineImageHeight),
                     tk::MediaKind::MediaThumbnail});
            }
        }
        for (const auto& r : m.reactions)
        {
            if (r.source)
            {
                if (std::string tok = r.source->fetch_token(); !tok.empty())
                {
                    keys.push_back({tk::CacheKey::media(std::move(tok)), tk::MediaKind::Reaction});
                }
            }
        }
    }
    return keys;
}

void MessageListView::maybe_notify_visible_range_() const
{
    if (on_visible_range_changed)
    {
        auto keys = collect_visible_media_keys_();
        if (keys != last_visible_media_keys_)
        {
            last_visible_media_keys_ = keys;
            if (!keys.empty())
            {
                on_visible_range_changed(keys);
            }
        }
    }
    if (on_visible_avatars_changed)
    {
        auto urls = collect_visible_avatar_urls_();
        if (urls != last_visible_avatar_urls_)
        {
            last_visible_avatar_urls_ = urls;
            if (!urls.empty())
            {
                on_visible_avatars_changed(urls);
            }
        }
    }
}

void MessageListView::paint(tk::PaintCtx& ctx)
{
    host_ = ctx.host;
    // Geometry maps are rebuilt by Adapter::paint_row for every painted row.
    // Skip the clear during a partial repaint (the incoming clip is smaller
    // than our own bounds, e.g. a small OS-invalidated region around an
    // animated-image tick): the clip covers only the dirty region, so rows
    // outside it aren't repainted this pass and would otherwise lose their
    // hit-test entries until the next full repaint. (ctx.anim_damage is not
    // this signal — every Host passes a non-null AnimDamageSink on every
    // paint, full or partial — so the clip rect is the only reliable test.)
    const tk::Rect paint_clip = ctx.canvas.clip_rect();
    const bool full_repaint = paint_clip.x <= bounds().x && paint_clip.y <= bounds().y &&
                              paint_clip.right() >= bounds().right() &&
                              paint_clip.bottom() >= bounds().bottom();
    if (full_repaint)
    {
        clear_hit_geometry_();
    }

    // Room-switch loading: the old room's rows were cleared on the click; show a
    // clean background until the new room's snapshot lands (set_messages cancels
    // this). A centered spinner appears only once the delay has elapsed, so fast
    // / warm switches show nothing transient. Mutually exclusive with the gate
    // below (begin_switch_loading clears the gate; set_messages re-arms it).
    if (switch_loading_)
    {
        ctx.canvas.fill_rect(bounds(), background_color(ctx.theme));
        if (switch_spinner_due_)
        {
            draw_switch_spinner_(ctx);
        }
        return;
    }

    // Room-switch gate: hold the list invisible until the rows that will
    // be visible have their height-affecting content loaded + measured, so
    // the room appears once, already correct, instead of reflowing as
    // async media / preview cards arrive.
    if (room_switch_gate_.active())
    {
        // Heights must be measured to know the visible band; this also
        // re-snaps to the bottom as async content grows it.
        tk::ListView::ensure_measured(ctx);
        // First-paint dependency scan over the visible band. The keeper owns
        // the gate state + per-Kind dep check; we feed it the visible rows
        // (it can't see visible_range()/messages_).
        room_switch_gate_.evaluate(
            [this](const std::function<void(const MessageRowData&)>& visit)
            {
                auto [first, last] = visible_range();
                if (first < 0 || last < first)
                {
                    return; // nothing visible → reveal
                }
                for (int i = first; i <= last && std::cmp_less(i, messages_.size()); ++i)
                {
                    visit(messages_[static_cast<std::size_t>(i)]);
                }
            });
        // Kick off avatar/media fetches for the newly-visible band now, even
        // though the gate is about to hold the list invisible below — the
        // ordinary call at the bottom of paint() is unreachable while
        // blocking() is true, so without this, avatar fetches for a
        // switched-to room would never start until the gate gives up
        // waiting. Both callbacks inside dedupe against the last-notified
        // key sets, so the later call at the bottom of paint() (once
        // revealed) is a no-op unless the visible band actually changed.
        maybe_notify_visible_range_();
        if (room_switch_gate_.blocking())
        {
            // Paint only the background tk::ListView::paint would draw,
            // then skip the rows + every overlay below.
            ctx.canvas.fill_rect(bounds(), background_color(ctx.theme));
            return;
        }
        room_switch_gate_.try_reveal(); // deps resolved (or timed out)
    }

    tk::ListView::paint(ctx);

    // Floating date badge: computed here (before the pagination spinner) so
    // the spinner can reserve space below it, but actually painted later
    // (see below) so it lands on top of the scrims painted in between.
    const DateBadge date_badge = date_badge_();
    date_badge_visible_ = date_badge.show;
    date_badge_label_ = date_badge.label;

    // Back-pagination spinner: 8-dot rotating indicator at the top of the
    // viewport while a back-paginate request is in flight. Shifted down
    // when the date badge is showing so the two don't overlap.
    if (paginating_)
    {
        const float spinner_cy =
            date_badge.show ? bounds_.y + kDateBadgeTopInset + kDateBadgeH + kDateBadgeSpinnerGap
                            : bounds_.y + 20.0f;
        tk::ClipScope clip(ctx.canvas, bounds_);
        draw_pagination_spinner_(ctx, spinner_cy);
    }

    // Focused-thread dim. Painted above rows / below scroll-pill + hover
    // tooltips. When highlighted_event_id_ is set we punch the matching row
    // out of the scrim so it reads at full brightness — the un-dimmed row
    // is what visually anchors the open thread panel to the main timeline.
    if (dimmed_)
    {
        const tk::Rect B = bounds();
        const tk::Color scrim = tk::Color::rgba(0, 0, 0, 60);

        tk::Rect cutout{};
        if (!highlighted_event_id_.empty())
        {
            for (std::size_t i = 0; i < messages_.size(); ++i)
            {
                if (messages_[i].event_id != highlighted_event_id_)
                {
                    continue;
                }
                const tk::Rect r = content_row_rect_(static_cast<int>(i));
                // Clip the row rect into the list bounds so a partially
                // scrolled row punches only its visible slice.
                const float x0 = std::max(B.x, r.x);
                const float y0 = std::max(B.y, r.y);
                const float x1 = std::min(B.right(), r.right());
                const float y1 = std::min(B.bottom(), r.bottom());
                if (x1 > x0 && y1 > y0)
                {
                    cutout = {x0, y0, x1 - x0, y1 - y0};
                }
                break;
            }
        }

        if (cutout.empty())
        {
            ctx.canvas.fill_rect(B, scrim);
        }
        else
        {
            const float top_h = cutout.y - B.y;
            const float bot_y = cutout.bottom();
            const float bot_h = B.bottom() - bot_y;
            const float left_w = cutout.x - B.x;
            const float right_x = cutout.right();
            const float right_w = B.right() - right_x;
            if (top_h > 0)
            {
                ctx.canvas.fill_rect({B.x, B.y, B.w, top_h}, scrim);
            }
            if (bot_h > 0)
            {
                ctx.canvas.fill_rect({B.x, bot_y, B.w, bot_h}, scrim);
            }
            if (left_w > 0)
            {
                ctx.canvas.fill_rect({B.x, cutout.y, left_w, cutout.h}, scrim);
            }
            if (right_w > 0)
            {
                ctx.canvas.fill_rect({right_x, cutout.y, right_w, cutout.h}, scrim);
            }
        }
    }

    // Nav-loading overlay: dim + spinner while subscribe_room_at rebuilds the
    // focused timeline. Spinner deferred kNavSpinnerDelayMs; fast resolves show
    // nothing. Rows beneath remain visible through the scrim.
    //
    // Skip the scrim fill when dimmed_ is already active (the thread panel is
    // open): the thread dim above already covers the whole viewport (with a
    // cutout around the thread root, when there is one). A second
    // full-opacity scrim on top would both double-darken the timeline and
    // paper over that cutout with a plain fill that has no cutout logic of
    // its own — defeating the "thread root stays bright" treatment for as
    // long as the fetch takes. The spinner alone is enough loading feedback
    // in that case.
    if (nav_loading_ && nav_spinner_due_)
    {
        if (!dimmed_)
        {
            ctx.canvas.fill_rect(bounds(), tk::Color::rgba(0, 0, 0, 60));
        }
        draw_nav_spinner_(ctx);
    }

    // Search match outline — 2px accent stroke around the focused match row.
    // Only drawn when there is an active search (search_match_ids_ non-empty)
    // and a focused match (highlighted_event_id_ non-empty).
    if (!highlighted_event_id_.empty() && !search_match_ids_.empty())
    {
        for (std::size_t i = 0; i < messages_.size(); ++i)
        {
            if (messages_[i].event_id != highlighted_event_id_)
            {
                continue;
            }
            const tk::Rect B = bounds();
            const tk::Rect r = content_row_rect_(static_cast<int>(i));
            const float x0 = std::max(B.x, r.x);
            const float y0 = std::max(B.y, r.y);
            const float x1 = std::min(B.right(), r.right());
            const float y1 = std::min(B.bottom(), r.bottom());
            if (x1 > x0 && y1 > y0)
            {
                ctx.canvas.stroke_rect({x0, y0, x1 - x0, y1 - y0}, ctx.theme.palette.accent, 2.0f);
            }
            break;
        }
    }

    maybe_notify_receipt_();
    maybe_notify_visible_range_();

    // After paint_row() has repopulated hovered_row_geom_, re-evaluate the
    // hover target in case it became stale. This fixes the receipt-disc tooltip
    // on platforms (Qt6) where multiple pointer-move events can arrive before a
    // repaint: each move clears receipt_discs when entering a new row, so
    // chip_hit_at returns None even though the pointer is over a disc. Once
    // the geom is fresh we correct the state here so the tooltip paints in the
    // same frame without needing another mouse event.
    if (hover_target_ == HoverTarget::None && hovered_row_geom_.row_index != RowChipGeom::kNoRow)
    {
        int re_idx = -1;
        HoverTarget re_t = chip_hit_at(hovered_row_geom_, bounds(), last_pointer_local_, re_idx);
        if (re_t != HoverTarget::None)
        {
            hover_target_ = re_t;
            hover_chip_idx_ = re_idx;
        }
    }

    // Floating date badge — a rounded pill fixed to the top-center of the
    // viewport, showing which day the top-visible row belongs to. Painted
    // here (after the dim/nav-loading scrims and search outline above) so
    // it isn't dimmed out when a scrim is active, same reasoning as why the
    // scroll-to-bottom pill below also paints this late.
    if (date_badge.show)
    {
        tk::ClipScope clip(ctx.canvas, bounds());
        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        if (auto lo = ctx.factory.build_text(date_badge.label, st))
        {
            tk::Size sz = lo->measure();
            const float pill_w = sz.w + kDateBadgePadX * 2;
            tk::Rect pill{bounds_.x + (bounds_.w - pill_w) * 0.5f, date_badge.world_y, pill_w,
                          kDateBadgeH};
            date_badge_rect_ = pill;
            ctx.canvas.fill_rounded_rect(pill, kDateBadgeH * 0.5f, ctx.theme.palette.chrome_bg);
            ctx.canvas.stroke_rounded_rect(pill, kDateBadgeH * 0.5f, ctx.theme.palette.border,
                                           1.0f);
            ctx.canvas.draw_text(*lo,
                                 {pill.x + (pill.w - sz.w) * 0.5f, pill.y + (pill.h - sz.h) * 0.5f},
                                 ctx.theme.palette.text_primary);
        }
    }
    else
    {
        date_badge_rect_ = {};
    }

    // Scroll-to-bottom pill — overlays the bottom-right corner of the
    // viewport when the user is not pinned to the live tail. Painted
    // before the chip tooltip so the tooltip (rare, hover-only) wins on
    // any geometric overlap. Click handling lives in on_pointer_*.
    pill_visible_ = should_show_pill();
    scroll_pill_->set_visible(pill_visible_);
    if (pill_visible_)
    {
        constexpr float kSz = 36.0f, kInsetR = 12.0f, kInsetB = 16.0f;
        tk::Rect v = bounds();
        pill_rect_ = {v.x + v.w - kSz - kInsetR, v.y + v.h - kSz - kInsetB, kSz, kSz};
        scroll_pill_->set_bounds(pill_rect_);
        scroll_pill_->paint(ctx);
    }
    else
    {
        pill_rect_ = {};
    }

    // "Jump to first unread" pill — top-centre, below the date badge when
    // that is showing too.
    unread_pill_visible_ = should_show_unread_pill();
    unread_pill_->set_visible(unread_pill_visible_);
    if (unread_pill_visible_)
    {
        constexpr float kGap = 6.0f;
        tk::Rect v = bounds();
        const float w = std::min(unread_pill_->width_for(ctx.factory), v.w - 16.0f);
        const float top = date_badge.show ? v.y + kDateBadgeTopInset + kDateBadgeH + kGap
                                          : v.y + kDateBadgeTopInset;
        unread_pill_rect_ = {v.x + (v.w - w) * 0.5f, top, w, kUnreadPillH};
        unread_pill_->set_bounds(unread_pill_rect_);
        unread_pill_->paint(ctx);
    }
    else
    {
        unread_pill_rect_ = {};
    }

    // "View older messages" — sits under the start-of-timeline label while that
    // row is on screen; hidden (so it neither paints nor takes input) whenever
    // the row is scrolled partly out of view.
    if (predecessor_link_)
    {
        bool show = false;
        if (predecessor_available_)
        {
            const std::size_t scan = std::min<std::size_t>(messages_.size(), 3);
            for (std::size_t i = 0; i < scan && !show; ++i)
            {
                if (messages_[i].kind != MessageRowData::Kind::TimelineStart)
                {
                    continue;
                }
                const tk::Rect row = content_row_rect_(static_cast<int>(i));
                const tk::Rect v = bounds();
                const tk::Rect slot{row.x, row.y + kTimelineStartH, row.w, kPredecessorLinkH};
                if (slot.y >= v.y && slot.y + slot.h <= v.y + v.h)
                {
                    tk::LayoutCtx lctx{ctx.factory, ctx.theme};
                    const float w =
                        std::min(predecessor_link_->measure(lctx, {slot.w, slot.h}).w, slot.w);
                    predecessor_link_->set_visible(true);
                    predecessor_link_->arrange(lctx,
                                               {slot.x + (slot.w - w) * 0.5f, slot.y, w, slot.h});
                    predecessor_link_->paint(ctx);
                    show = true;
                }
            }
        }
        if (!show)
        {
            predecessor_link_->set_visible(false);
        }
    }

    // Tooltip overlay: paint a small panel listing senders of the
    // hovered reaction chip, or the display name of the hovered read-receipt
    // disc. We paint after rows so the panel sits on top of subsequent rows.
    if (hover_target_ == HoverTarget::Receipt)
    {
        if (hover_chip_idx_ < 0)
        {
            return;
        }
        std::size_t row = hovered_row_geom_.row_index;
        if (row >= messages_.size())
        {
            return;
        }
        const auto& rrs = messages_[row].read_receipts;
        const std::size_t total = rrs.size();
        const std::size_t visible = std::min(total, kReceiptCap);
        if (std::cmp_greater_equal(hover_chip_idx_, visible))
        {
            return;
        }
        // rrs is newest-first, so receipt_discs[i] corresponds to rrs[i].
        const auto& rr = rrs[static_cast<std::size_t>(hover_chip_idx_)];
        std::string label = rr.display_name.empty() ? rr.user_id : rr.display_name;
        const std::string ts = format_hhmm(rr.timestamp_ms);
        if (!ts.empty())
        {
            label += "  " + ts;
        }

        tk::TextStyle st{};
        st.role = tk::FontRole::Small;
        st.wrap = false;
        auto layout = ctx.factory.build_text(label, st);
        if (!layout)
        {
            return;
        }
        tk::Size sz = layout->measure();

        constexpr float kTipPadX = 8.0f;
        constexpr float kTipPadY = 6.0f;
        float panel_w = sz.w + kTipPadX * 2;
        float panel_h = sz.h + kTipPadY * 2;

        tk::Rect disc = hovered_row_geom_.receipt_discs[hover_chip_idx_];
        tk::Rect view = bounds();

        float panel_y = disc.y - panel_h - 4.0f;
        if (panel_y < view.y)
        {
            panel_y = disc.y + disc.h + 4.0f;
        }
        float panel_x = disc.x + disc.w * 0.5f - panel_w * 0.5f;
        if (panel_x + panel_w > view.x + view.w)
        {
            panel_x = view.x + view.w - panel_w - 4.0f;
        }
        panel_x = std::max(panel_x, view.x + 4.0f);

        tk::Rect panel{panel_x, panel_y, panel_w, panel_h};
        ctx.canvas.fill_rounded_rect(panel, 6.0f, ctx.theme.palette.chrome_bg);
        ctx.canvas.stroke_rounded_rect(panel, 6.0f, ctx.theme.palette.border, 1.0f);
        ctx.canvas.draw_text(*layout, {panel.x + kTipPadX, panel.y + kTipPadY},
                             ctx.theme.palette.text_primary);
        return;
    }

    if (hover_target_ != HoverTarget::Chip)
    {
        return;
    }
    if (hover_chip_idx_ < 0)
    {
        return;
    }
    std::size_t row = hovered_row_geom_.row_index;
    if (row >= messages_.size())
    {
        return;
    }
    const auto& reactions = messages_[row].reactions;
    if (static_cast<std::size_t>(hover_chip_idx_) >= reactions.size())
    {
        return;
    }
    const auto& r = reactions[hover_chip_idx_];
    if (r.senders.empty())
    {
        return;
    }

    // Build one TextLayout per line. Canvas backends measure single-line
    // text via advance width / font height; a multi-line string returns
    // single-line dimensions even though draw renders the newlines, which
    // would clip the panel. Stacking per-line layouts gives the panel an
    // accurate height and correct max width across all backends.
    std::vector<std::string> lines;
    lines.reserve(r.senders.size() + 1);
    {
        // MSC4027 custom-image reactions: `r.key` IS the mxc:// URI (matrix-
        // sdk aggregates by raw key, not by per-event shortcode). Resolve
        // the shortcode from the local emoticon packs so we render
        // `:shortcode:` instead of the raw mxc string; fall back to plain
        // "Reacted by:" when the mxc isn't in any of the user's packs.
        std::string header;
        if (r.source && shortcode_provider_)
        {
            std::string sc = shortcode_provider_(r.source->mxc_url());
            if (!sc.empty())
            {
                // Shortcode already supplies its trailing ':' so we don't
                // append the extra punctuation colon the Unicode branch uses.
                header = tk::trf(tk::tr("Reacted with {0}"), {":" + sc + ":"});
            }
        }
        if (header.empty())
        {
            if (r.source)
            {
                header = tk::tr("Reacted by:");
            }
            else
            {
                header = tk::trf(tk::tr("Reacted with {0}:"), {r.key});
            }
        }
        lines.push_back(std::move(header));
    }
    // Hundreds of names would draw a panel taller than the window.
    constexpr std::size_t kMaxSenderLines = 15;
    const std::size_t shown = std::min(r.senders.size(), kMaxSenderLines);
    lines.insert(lines.end(), r.senders.begin(), r.senders.begin() + shown);
    if (const std::size_t more = r.senders.size() - shown; more > 0)
    {
        lines.push_back(tk::trf(tk::trn("and {0} other", "and {0} others", static_cast<long>(more)),
                                {std::to_string(more)}));
    }

    tk::TextStyle st{};
    st.role = tk::FontRole::Small;
    // wrap = true (with no max_width) avoids the backends' !wrap single-line
    // height clamp, which reports the nominal (non-emoji) line height even
    // when a run is drawn taller at FontRole::InlineEmoji — with several of
    // these layouts stacked vertically below, that clamp made an emoji-
    // bearing header line (e.g. "Reacted with X:") visually spill into the
    // next line instead of reserving its true height.
    st.wrap = true;

    struct LineLayout
    {
        std::unique_ptr<tk::TextLayout> layout;
        tk::Size size{};
    };
    std::vector<LineLayout> ls;
    ls.reserve(lines.size());
    float max_w = 0.0f;
    float total_h = 0.0f;
    for (const auto& line : lines)
    {
        auto layout = ctx.factory.build_text(line, st);
        if (!layout)
        {
            return;
        }
        tk::Size sz = layout->measure();
        max_w = std::max(max_w, sz.w);
        total_h += sz.h;
        ls.push_back({std::move(layout), sz});
    }

    constexpr float kTipPadX = 8.0f;
    constexpr float kTipPadY = 6.0f;
    float panel_w = max_w + kTipPadX * 2;
    float panel_h = total_h + kTipPadY * 2;

    tk::Rect chip = hovered_row_geom_.chips[hover_chip_idx_];
    tk::Rect view = bounds();

    // Prefer above the chip; flip below if it would clip the top.
    float panel_y = chip.y - panel_h - 4.0f;
    if (panel_y < view.y)
    {
        panel_y = chip.y + chip.h + 4.0f;
    }
    float panel_x = chip.x;
    if (panel_x + panel_w > view.x + view.w)
    {
        panel_x = view.x + view.w - panel_w - 4.0f;
    }
    panel_x = std::max(panel_x, view.x + 4.0f);

    tk::Rect panel{panel_x, panel_y, panel_w, panel_h};
    ctx.canvas.fill_rounded_rect(panel, 6.0f, ctx.theme.palette.chrome_bg);
    ctx.canvas.stroke_rounded_rect(panel, 6.0f, ctx.theme.palette.border, 1.0f);

    float y = panel.y + kTipPadY;
    for (const auto& line : ls)
    {
        ctx.canvas.draw_text(*line.layout, {panel.x + kTipPadX, y}, ctx.theme.palette.text_primary);
        y += line.size.h;
    }
}

std::string with_membership_reason(std::string phrase, const MessageRowData& m)
{
    using A = tesseract::MembershipAction;
    if (m.membership_reason.empty())
    {
        return phrase;
    }
    switch (m.membership_action)
    {
    case A::Kicked:
    case A::Banned:
    case A::KickedAndBanned:
        return tk::trf(tk::tr("{0}. Reason: {1}"), {phrase, m.membership_reason});
    default:
        return phrase;
    }
}

// ── Keyboard model (a11y Phase 5) ─────────────────────────────────────────
// See focusable()'s doc comment in MessageListView.h for the key map.

namespace
{
// Depth-first flatten of the activatable nodes in a row's access subtree
// (reactions sit inside a "Reactions" group, actions inside "Message
// actions").
void collect_activatable(const std::vector<tk::AccessNode>& nodes, std::vector<tk::AccessNode>& out)
{
    for (const auto& n : nodes)
    {
        if (n.activate)
        {
            out.push_back(n);
        }
        collect_activatable(n.children, out);
    }
}
} // namespace

bool MessageListView::focusable() const
{
    return enabled() && !messages_.empty();
}

bool MessageListView::kbd_row_navigable_(int idx) const
{
    if (idx < 0 || std::cmp_greater_equal(idx, messages_.size()))
    {
        return false;
    }
    const auto i = static_cast<std::size_t>(idx);
    // Rows folded into a collapsed group (or otherwise not laid out) have no
    // height — nothing to land on.
    if (row_world_rect(idx).h < 1.0f)
    {
        return false;
    }
    if (!is_virtual_event(messages_[i].kind))
    {
        return true;
    }
    return adapter_->is_membership_group_start(i) && adapter_->membership_group_expandable(i);
}

int MessageListView::kbd_step_row_(int from, int dir) const
{
    for (int i = from + dir; i >= 0 && std::cmp_less(i, messages_.size()); i += dir)
    {
        if (kbd_row_navigable_(i))
        {
            return i;
        }
    }
    return -1;
}

void MessageListView::kbd_select_row_(int idx)
{
    if (idx < 0)
    {
        return;
    }
    kbd_part_key_.clear();
    kbd_event_id_ = messages_[static_cast<std::size_t>(idx)].event_id;
    set_selected_index(idx);
    reveal_index(idx); // fires the near-top pagination hook like a wheel scroll
    if (auto* h = host())
    {
        h->request_repaint();
    }
}

void MessageListView::kbd_ensure_cursor_()
{
    // The cursor follows its message, not its row number: history prepends,
    // resets and removals shift indices underneath it.
    if (!kbd_event_id_.empty())
    {
        const int idx = message_index_of(kbd_event_id_);
        if (idx < 0)
        {
            kbd_event_id_.clear();
            kbd_part_key_.clear();
        }
        else if (idx != selected_index())
        {
            set_selected_index(idx);
        }
    }
    const auto [first, last] = visible_range();
    const int sel = selected_index();
    if (kbd_row_navigable_(sel) && sel >= first && sel <= last)
    {
        kbd_event_id_ = messages_[static_cast<std::size_t>(sel)].event_id;
        return;
    }
    int pick = -1;
    for (int i = std::min(last, static_cast<int>(messages_.size()) - 1); i >= std::max(first, 0);
         --i)
    {
        if (kbd_row_navigable_(i))
        {
            pick = i;
            break;
        }
    }
    if (pick < 0)
    {
        pick = kbd_step_row_(static_cast<int>(messages_.size()), -1);
    }
    if (pick >= 0)
    {
        kbd_part_key_.clear();
        kbd_event_id_ = messages_[static_cast<std::size_t>(pick)].event_id;
        set_selected_index(pick);
    }
}

std::vector<std::string> MessageListView::kbd_part_keys_(const std::vector<tk::AccessNode>& parts)
{
    // A part's identity: its subtree_id when it has one (reactions, thread,
    // More, ...), else its name plus which occurrence of that name it is
    // (two links with the same text stay distinct).
    std::vector<std::string> keys;
    keys.reserve(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i)
    {
        if (!parts[i].subtree_id.empty())
        {
            keys.push_back(parts[i].subtree_id);
            continue;
        }
        int nth = 0;
        for (std::size_t j = 0; j < i; ++j)
        {
            if (parts[j].subtree_id.empty() && parts[j].name == parts[i].name)
            {
                ++nth;
            }
        }
        keys.push_back(parts[i].name + "#" + std::to_string(nth));
    }
    return keys;
}

int MessageListView::kbd_part_index_(const std::vector<tk::AccessNode>& parts) const
{
    if (kbd_part_key_.empty())
    {
        return -1;
    }
    const auto keys = kbd_part_keys_(parts);
    for (std::size_t i = 0; i < keys.size(); ++i)
    {
        if (keys[i] == kbd_part_key_)
        {
            return static_cast<int>(i);
        }
    }
    return -1; // the chosen part is gone — nothing is chosen any more
}

int MessageListView::keyboard_part_index() const
{
    return kbd_part_index_(kbd_parts_());
}

std::vector<tk::AccessNode> MessageListView::kbd_parts_() const
{
    std::vector<tk::AccessNode> out;
    const int sel = selected_index();
    if (sel < 0 || std::cmp_greater_equal(sel, messages_.size()))
    {
        return out;
    }
    collect_activatable(adapter_->access_subtree_for_row(static_cast<std::size_t>(sel)), out);
    return out;
}

std::vector<std::string> MessageListView::keyboard_part_names() const
{
    std::vector<std::string> names;
    for (const auto& n : kbd_parts_())
    {
        names.push_back(n.name);
    }
    return names;
}

tk::Rect MessageListView::anchor_for_event_(const std::string& event_id) const
{
    const int idx = message_index_of(event_id);
    tk::Rect r = idx >= 0 ? content_row_rect_(idx) : tk::Rect{};
    const float top = std::max(r.y, bounds_.y);
    const float bottom = std::min(r.y + r.h, bounds_.y + bounds_.h);
    if (r.w <= 0.0f || bottom <= top)
    {
        return {bounds_.x + bounds_.w * 0.5f, bounds_.y + bounds_.h * 0.5f, 0.0f, 0.0f};
    }
    // A thin strip at the row's right edge: popups open beside the message
    // the way they do from the hover pill.
    return {r.x + r.w - 48.0f, top, 40.0f, std::min(bottom - top, 32.0f)};
}

bool MessageListView::kbd_open_more_()
{
    const int sel = selected_index();
    if (sel < 0 || std::cmp_greater_equal(sel, messages_.size()))
    {
        return false;
    }
    return open_actions_menu_(sel,
                              anchor_for_event_(messages_[static_cast<std::size_t>(sel)].event_id),
                              /*full=*/true, has_selection(), false);
}

std::vector<std::size_t> MessageListView::membership_avatar_rows_for_test(std::size_t index) const
{
    return adapter_->membership_avatar_rows(index);
}

void MessageListView::kbd_toggle_membership_group_(int idx)
{
    const std::string key = messages_[static_cast<std::size_t>(idx)].event_id;
    membership_groups_.toggle(key);
    const auto start = static_cast<std::size_t>(idx);
    invalidate_rows(start, adapter_->membership_group_end(start));
}

bool MessageListView::on_key_down(const tk::KeyEvent& e)
{
    if (!has_focus() || messages_.empty())
    {
        return false;
    }
    kbd_ensure_cursor_();
    const int sel = selected_index();
    if (sel < 0)
    {
        return false;
    }
    const bool plain = !e.ctrl && !e.alt && !e.meta;

    // Ctrl/Cmd+C is RoomView's: it copies any text selection (this list's
    // or the thread panel's) first, and only then this cursor's message
    // via copy_keyboard_cursor_message().
    if (!plain)
    {
        return false;
    }

    if (matches(ShortcutId::TimelineFirstUnread, e))
    {
        // Put the cursor on the first unread message, then pin the divider
        // to the top (the cursor move alone only scrolls it into view).
        const int marker = shown_read_marker_index_();
        if (marker >= 0)
        {
            if (const int first = kbd_step_row_(marker, 1); first >= 0)
            {
                kbd_select_row_(first);
            }
        }
        if (jump_to_first_unread())
        {
            return true;
        }
        // Nothing unread: fall through so Shift+PageUp still pages up.
    }

    switch (e.key)
    {
    case tk::Key::Up:
    case tk::Key::Down:
    {
        const int next = kbd_step_row_(sel, e.key == tk::Key::Down ? 1 : -1);
        if (next >= 0)
        {
            kbd_select_row_(next);
        }
        return true; // at an edge: stay put rather than escape the list
    }
    case tk::Key::PageUp:
    case tk::Key::PageDown:
    {
        const auto [first, last] = visible_range();
        const int page = std::max(1, last - first);
        const int dir = e.key == tk::Key::PageDown ? 1 : -1;
        int target = sel;
        for (int i = 0; i < page; ++i)
        {
            const int step = kbd_step_row_(target, dir);
            if (step < 0)
            {
                break;
            }
            target = step;
        }
        kbd_select_row_(target);
        return true;
    }
    case tk::Key::Home:
        kbd_select_row_(kbd_step_row_(-1, 1));
        return true;
    case tk::Key::End:
        kbd_select_row_(kbd_step_row_(static_cast<int>(messages_.size()), -1));
        if (on_return_to_live && historical_mode_)
        {
            on_return_to_live();
        }
        return true;
    case tk::Key::Left:
    case tk::Key::Right:
    {
        const auto parts = kbd_parts_();
        if (parts.empty())
        {
            return true;
        }
        const int n = static_cast<int>(parts.size());
        int part = kbd_part_index_(parts);
        if (part < 0)
        {
            part = e.key == tk::Key::Right ? 0 : n - 1;
        }
        else
        {
            part = (part + (e.key == tk::Key::Right ? 1 : -1) + n) % n;
        }
        kbd_part_key_ = kbd_part_keys_(parts)[static_cast<std::size_t>(part)];
        if (auto* h = host())
        {
            h->show_tooltip(
                this,
                tk::trf(tk::tr("{0} ({1} of {2})"), {parts[static_cast<std::size_t>(part)].name,
                                                     std::to_string(part + 1), std::to_string(n)}),
                anchor_for_event_(messages_[static_cast<std::size_t>(sel)].event_id));
            h->request_repaint();
        }
        return true;
    }
    case tk::Key::Enter:
    case tk::Key::Space:
    {
        const auto parts = kbd_parts_();
        if (const int part = kbd_part_index_(parts); part >= 0)
        {
            const auto node = parts[static_cast<std::size_t>(part)];
            node.activate();
            return true;
        }
        kbd_part_key_.clear(); // a vanished part never falls through to another
        if (is_virtual_event(messages_[static_cast<std::size_t>(sel)].kind) &&
            messages_[static_cast<std::size_t>(sel)].kind != MessageRowData::Kind::DevUnhandled)
        {
            kbd_toggle_membership_group_(sel);
            return true;
        }
        kbd_open_more_();
        return true;
    }
    case tk::Key::Escape:
        if (!kbd_part_key_.empty())
        {
            kbd_part_key_.clear();
            return true;
        }
        if (on_keyboard_exit)
        {
            on_keyboard_exit();
            return true;
        }
        return false;
    default:
        return false;
    }
}

bool MessageListView::copy_keyboard_cursor_message()
{
    if (!has_focus() || !on_set_clipboard || messages_.empty())
    {
        return false;
    }
    kbd_ensure_cursor_();
    const int sel = selected_index();
    if (sel < 0 || std::cmp_greater_equal(sel, messages_.size()))
    {
        return false;
    }
    on_set_clipboard(message_access_body(messages_[static_cast<std::size_t>(sel)]));
    return true;
}

bool MessageListView::on_context_menu_key()
{
    if (!has_focus())
    {
        return false;
    }
    kbd_ensure_cursor_();
    return kbd_open_more_();
}

void MessageListView::on_focus_gained()
{
    kbd_ensure_cursor_();
}

void MessageListView::on_focus_lost()
{
    kbd_part_key_.clear();
}

void MessageListView::paint_own_focus_ring(tk::PaintCtx& ctx)
{
    const int sel = selected_index();
    if (sel < 0)
    {
        tk::Widget::paint_own_focus_ring(ctx);
        return;
    }
    tk::Rect r = content_row_rect_(sel);
    const float top = std::max(r.y, bounds_.y) + 1.0f;
    const float bottom = std::min(r.y + r.h, bounds_.y + bounds_.h) - 1.0f;
    if (bottom <= top)
    {
        return; // cursor row scrolled out of view
    }
    tk::paint_focus_ring(ctx, {r.x + 4.0f, top, r.w - 8.0f, bottom - top}, 6.0f);
}

} // namespace tesseract::views
