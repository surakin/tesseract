#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "tk/access_tree.h"
#include "tk/canvas.h"
#include "tk/theme.h"
#include "tk/widget.h"
#include "views/MessageListView.h"
#include "tk_test_surface.h"

#include <tesseract/settings.h>
#include <tesseract/types.h>

#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

using tesseract::views::MessageListView;
using tesseract::views::MessageRowData;

namespace
{

// Wraps a real CanvasFactory, forwarding every call but counting how many
// text layouts get built. Lets a test observe whether the message list
// re-shapes a body on each paint (no cache) or reuses a cached layout.
struct CountingFactory : tk::CanvasFactory
{
    tk::CanvasFactory& inner;
    // build_text is a non-virtual shim over build_rich_text, so every text
    // layout the row builds — body, sender name, timestamp, dividers — lands
    // in build_rich_text() below. `rich` is the raw call count; `shapes`
    // dedups on (role, flattened-text) so a per-frame re-build of the same
    // chrome string doesn't inflate a "the body was re-shaped once" check.
    int rich = 0;
    std::set<std::pair<int, std::string>> shapes;
    int distinct_shapes() const
    {
        return static_cast<int>(shapes.size());
    }
    bool saw_image_span = false;
    bool saw_bold_span = false;
    std::string last_image_span_text; // the actual text fed to the backend
    explicit CountingFactory(tk::CanvasFactory& f) : inner(f)
    {
    }

    std::unique_ptr<tk::Image> decode_image(std::span<const std::uint8_t> b) override
    {
        return inner.decode_image(b);
    }
    std::unique_ptr<tk::Image> create_image_rgba(const std::uint8_t* p, int w, int h) override
    {
        return inner.create_image_rgba(p, w, h);
    }
    std::unique_ptr<tk::Image> scale_image(const tk::Image& s, int mw, int mh) override
    {
        return inner.scale_image(s, mw, mh);
    }
    std::unique_ptr<tk::AnimatedImage> decode_animated_image(std::span<const std::uint8_t> b,
                                                             int mp) override
    {
        return inner.decode_animated_image(b, mp);
    }
    std::unique_ptr<tk::TextLayout> build_rich_text(std::span<const tk::TextSpan> sp,
                                                    const tk::TextStyle& s) override
    {
        ++rich;
        std::string flat;
        for (const auto& span : sp)
        {
            flat += span.text;
            if (span.is_image)
            {
                saw_image_span = true;
                last_image_span_text = span.text;
            }
            if (span.bold)
            {
                saw_bold_span = true;
            }
        }
        shapes.emplace(static_cast<int>(s.role), std::move(flat));
        return inner.build_rich_text(sp, s);
    }
};

MessageRowData make_rich(const std::string& id, const std::string& body)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::Text;
    r.event_id = id;
    r.sender = "@alice:example.org";
    r.sender_name = "Alice";
    r.body = body;
    // A formatted_body forces the rich-text path, so build_rich_text counts
    // are attributable solely to the message body (no reactions/quotes here).
    r.formatted_body = body;
    return r;
}

struct TkMessageListLayoutCacheStage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(600, 400);
    CountingFactory cf{surface->factory()};

    void run(tk::Widget& root, tk::Rect bounds)
    {
        tk::LayoutCtx lc{cf, tk::Theme::light()};
        root.measure(lc, {bounds.w, bounds.h});
        root.arrange(lc, bounds);
        tk::PaintCtx pc{surface->canvas(), cf, tk::Theme::light()};
        root.paint(pc);
    }
};

} // namespace

TEST_CASE("MessageListView reuses the body layout across repeated renders",
          "[message_list][layout_cache]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages({make_rich("$a", "hello world")}, false);

    st.run(v, {0, 0, 600, 400});
    const int after_first = st.cf.distinct_shapes();
    REQUIRE(after_first >= 1); // the body was shaped at least once

    st.run(v, {0, 0, 600, 400});
    const int after_second = st.cf.distinct_shapes();

    // A second render of unchanged content must not re-shape anything.
    CHECK(after_second == after_first);
}

TEST_CASE("MessageListView re-shapes the body when its content changes",
          "[message_list][layout_cache]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages({make_rich("$a", "hello world")}, false);

    st.run(v, {0, 0, 600, 400});
    st.run(v, {0, 0, 600, 400}); // settle: now cached
    const int base = st.cf.distinct_shapes();

    v.update_message(0, make_rich("$a", "different body text"));
    st.run(v, {0, 0, 600, 400});

    // Exactly one new shape for the new body text, then cached again.
    CHECK(st.cf.distinct_shapes() == base + 1);
}

TEST_CASE("MessageListView re-shapes when an already-hashed row copy is edited",
          "[message_list][layout_cache]")
{
    // The body hash is memoized on the row; a copy that carries a valid memo
    // and is then edited must not reuse the old hash.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    MessageRowData row = make_rich("$a", "hello world");
    v.set_messages({row}, false);
    st.run(v, {0, 0, 600, 400});
    st.run(v, {0, 0, 600, 400});
    const int base = st.cf.distinct_shapes();

    MessageRowData edited = row;
    (void)edited.body_hash(); // memo now valid on the copy
    edited.body = "edited text";
    edited.formatted_body = "edited text";
    v.update_message(0, edited);
    st.run(v, {0, 0, 600, 400});

    CHECK(st.cf.distinct_shapes() == base + 1);
}

TEST_CASE("MessageRowData body hash tracks body and formatted_body after a reset",
          "[message_list][layout_cache]")
{
    MessageRowData a;
    a.body = "x";
    const std::size_t h1 = a.body_hash();
    CHECK(a.body_hash() == h1);
    a.body = "y";
    a.reset_body_hash();
    CHECK(a.body_hash() != h1);
    MessageRowData b;
    b.body = "y";
    CHECK(a.body_hash() == b.body_hash());
}

TEST_CASE("MessageListView paints a real Element-sent MSC2545 emoticon "
          "message as an image span, not literal shortcode text",
          "[message_list][layout_cache][img]")
{
    // Exact event content reported not to render: an <img data-mx-emoticon>
    // as the very first thing in formatted_body, no <p> wrapper, no leading
    // text — the case commit_block()'s leading-whitespace trim used to drop.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    MessageRowData m;
    m.kind = MessageRowData::Kind::Text;
    m.event_id = "$a";
    m.sender = "@surak:gnomos.org";
    m.sender_name = "surak";
    m.body = ":cacodemon: oh";
    m.formatted_body = "<img data-mx-emoticon "
                       "src=\"mxc://gnomos.org/7237e619d21c4054078c8bf4c915574705d69081\" "
                       "alt=\":cacodemon:\" title=\":cacodemon:\" height=\"32\"/> oh";
    v.set_messages({m}, false);

    st.run(v, {0, 0, 600, 400});

    REQUIRE(st.cf.rich >= 1);
    CHECK(st.cf.saw_image_span);
}

TEST_CASE("MessageListView renders a literal @room in a plain m.text body "
          "(no formatted_body) as a mention pill",
          "[message_list][layout_cache][mention]")
{
    // Some Matrix clients send an @room mention as a plain m.text event
    // (relying on MSC3952 m.mentions.room) instead of HTML markup — deliberately
    // NOT using make_rich() here, which always sets formatted_body.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    MessageRowData m;
    m.kind = MessageRowData::Kind::Text;
    m.event_id = "$a";
    m.sender = "@other:example.org";
    m.sender_name = "Other";
    m.body = "heads up @room please";
    v.set_messages({m}, false);

    st.run(v, {0, 0, 600, 400});

    REQUIRE(st.cf.rich >= 1);
    CHECK(st.cf.saw_image_span);
}

TEST_CASE("inserting a message keeps an existing read marker", "[message_list][layout_cache]")
{
    // m.fully_read is deferred, so a divider already on screen must stay put
    // while new messages arrive below it rather than collapse.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::vector<MessageRowData> msgs;
    msgs.push_back(make_rich("$a", "hello"));
    MessageRowData rm;
    rm.kind = MessageRowData::Kind::ReadMarker;
    rm.event_id = "$rm";
    msgs.push_back(rm);
    msgs.push_back(make_rich("$b", "world"));
    v.set_messages(std::move(msgs), false);
    st.run(v, {0, 0, 600, 400});

    REQUIRE(v.messages().size() == 3);
    const float marker_h = v.row_world_rect(1).h;
    REQUIRE(marker_h > 0.0f); // marker visible (content after it)

    v.insert_message(3, make_rich("$c", "again")); // append content row
    st.run(v, {0, 0, 600, 400});

    CHECK(v.row_world_rect(1).h == marker_h);
}

TEST_CASE("a live-tail message keeps an empty read marker collapsed",
          "[message_list][layout_cache]")
{
    // A divider with nothing after it is drawn as nothing. A message the user
    // watches arrive at the tail must not grow it into a "New messages" line
    // above that message.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::vector<MessageRowData> msgs;
    msgs.push_back(make_rich("$a", "hello"));
    MessageRowData rm;
    rm.kind = MessageRowData::Kind::ReadMarker;
    rm.event_id = "$rm";
    msgs.push_back(rm);
    v.set_messages(std::move(msgs), false);
    st.run(v, {0, 0, 600, 400});
    REQUIRE(v.row_world_rect(1).h == 0.0f);

    v.insert_message(2, make_rich("$b", "live")); // at the bottom: watched
    st.run(v, {0, 0, 600, 400});

    CHECK(v.row_world_rect(1).h == 0.0f);
}

TEST_CASE("MessageListView retains the body layout across a room switch and back",
          "[message_list][layout_cache]")
{
    // Switching rooms (room_switch=true) must not discard the content-addressed
    // body layout cache: returning to a previously-viewed room should reuse the
    // already-shaped bodies instead of re-shaping every visible line.
    TkMessageListLayoutCacheStage st;
    MessageListView v;

    // Switch INTO room A and render — shapes "hello world" at least once.
    v.set_messages({make_rich("$a", "hello world")}, true);
    st.run(v, {0, 0, 600, 400});
    REQUIRE(st.cf.distinct_shapes() >= 1);

    // Switch to room B and render.
    v.set_messages({make_rich("$b", "a different room body")}, true);
    st.run(v, {0, 0, 600, 400});
    const int before_return = st.cf.distinct_shapes();

    // Switch BACK to room A with identical content and render. With the cache
    // retained across switches the body is reused — no new shape.
    v.set_messages({make_rich("$a", "hello world")}, true);
    st.run(v, {0, 0, 600, 400});

    CHECK(st.cf.distinct_shapes() == before_return);
}

TEST_CASE("MessageListView body layout cache is memory-bounded", "[message_list][layout_cache]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::vector<MessageRowData> many;
    many.reserve(400);
    for (int i = 0; i < 400; ++i)
    {
        many.push_back(make_rich("$m" + std::to_string(i), "body number " + std::to_string(i)));
    }
    v.set_messages(std::move(many), false);
    st.run(v, {0, 0, 600, 400});

    // Measuring 400 rows must not retain 400 shaped layouts.
    CHECK(v.body_layout_cache_size_for_test() < 400u);
}

namespace
{
MessageRowData make_table_row(const std::string& id, const std::string& formatted)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::Text;
    r.event_id = id;
    r.sender = "@alice:example.org";
    r.sender_name = "Alice";
    r.body = "table";
    r.formatted_body = formatted;
    return r;
}

constexpr const char* kTableHtml = "<table><thead><tr><th>Name</th><th>Role</th></tr></thead>"
                                   "<tbody><tr><td>Alice</td><td>Admin</td></tr>"
                                   "<tr><td>Bob</td><td>Moderator</td></tr></tbody></table>";
} // namespace

TEST_CASE("MessageListView renders a Markdown table without crashing",
          "[message_list][layout_cache][table]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages({make_table_row("$t", kTableHtml)}, false);
    st.run(v, {0, 0, 600, 400});
    st.run(v, {0, 0, 600, 400});

    // A 3-row table row is clearly taller than a single line of body text.
    TkMessageListLayoutCacheStage plain;
    MessageListView pv;
    pv.set_messages({make_rich("$p", "one line")}, false);
    plain.run(pv, {0, 0, 600, 400});

    CHECK(v.row_world_rect(0).h > pv.row_world_rect(0).h * 1.6f);
}

TEST_CASE("MessageListView reuses a table body layout across renders",
          "[message_list][layout_cache][table]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages({make_table_row("$t", kTableHtml)}, false);

    st.run(v, {0, 0, 600, 400});
    const int after_first = st.cf.distinct_shapes();
    REQUIRE(after_first >= 4); // 4 cells shaped at least once

    st.run(v, {0, 0, 600, 400});
    // The block-structure cache must serve the table unchanged — no re-shape.
    CHECK(st.cf.distinct_shapes() == after_first);
}

TEST_CASE("MessageListView re-shapes a table when its content changes",
          "[message_list][layout_cache][table]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages({make_table_row("$t", kTableHtml)}, false);
    st.run(v, {0, 0, 600, 400});
    st.run(v, {0, 0, 600, 400});
    const int base = st.cf.distinct_shapes();

    v.update_message(0, make_table_row("$t", "<table><tr><td>only</td><td>one</td></tr></table>"));
    st.run(v, {0, 0, 600, 400});

    CHECK(st.cf.distinct_shapes() > base); // rebuilt
}

TEST_CASE("MessageListView copy_selection spanning a table does not crash",
          "[message_list][layout_cache][table]")
{
    // A table (and any block-structure body) leaves LinkLayout::layout null;
    // copy_selection must fall back to `plain` instead of dereferencing it.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::string clip;
    v.on_set_clipboard = [&](std::string_view s)
    {
        clip = std::string(s);
    };
    v.set_messages(
        {make_rich("$a", "alpha"), make_table_row("$t", kTableHtml), make_rich("$z", "omega")},
        false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect r0 = v.row_world_rect(0);
    const tk::Rect r2 = v.row_world_rect(2);
    // Anchor a selection in the first message, drag the head into the third
    // so the ordered range covers the table row in the middle.
    bool anchored = false;
    for (float dy = 6.0f; dy < r0.h && !anchored; dy += 3.0f)
    {
        v.on_pointer_down({r0.x + 60.0f, r0.y + dy});
        anchored = v.on_pointer_down({r0.x + 60.0f, r0.y + dy}); // 2nd = word sel
    }
    REQUIRE(anchored);
    // has_selection() is already true from the word-select anchor above (it
    // only checks anchor_byte != head_byte), so it can't be used to detect
    // "the drag reached row 2" — walk the whole row instead of breaking
    // early. Sweep top to bottom so the head ends below the text and on the
    // row's right edge (not a fixed small x): it then lands past the end of
    // "omega" rather than at the start of the row or partway into it.
    for (float dy = 1.0f; dy < r2.h - 1.0f; dy += 3.0f)
    {
        v.on_pointer_drag({r2.x + r2.w - 4.0f, r2.y + dy});
    }
    REQUIRE(v.has_selection());

    v.copy_selection(); // must not crash on the null-layout table message
    CHECK(clip.find("alpha") != std::string::npos);
    CHECK(clip.find('|') != std::string::npos); // table GFM
    CHECK(clip.find("omega") != std::string::npos);
}

TEST_CASE("MessageListView double-click selects a word inside a table cell",
          "[message_list][layout_cache][table]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::string clip;
    v.on_set_clipboard = [&](std::string_view s)
    {
        clip = std::string(s);
    };
    v.set_messages({make_table_row("$t", kTableHtml)}, false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect rr = v.row_world_rect(0);
    static const std::string words[] = {"Name", "Role", "Alice", "Admin", "Bob", "Moderator"};
    bool ok = false;
    for (float dy = 4.0f; dy < rr.h && !ok; dy += 2.0f)
    {
        for (float dx = 40.0f; dx < rr.x + rr.w * 0.5f && !ok; dx += 3.0f)
        {
            v.on_pointer_down({rr.x + dx, rr.y + dy});
            if (!v.on_pointer_down({rr.x + dx, rr.y + dy})) // 2nd click
            {
                continue;
            }
            if (!v.has_selection())
            {
                continue;
            }
            clip.clear();
            v.copy_selection();
            for (const auto& w : words)
            {
                if (clip == w)
                {
                    ok = true;
                }
            }
        }
    }
    CHECK(ok);
}

TEST_CASE("MessageListView selects a rectangular block across table cells",
          "[message_list][layout_cache][table]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::string clip;
    v.on_set_clipboard = [&](std::string_view s)
    {
        clip = std::string(s);
    };
    v.set_messages({make_table_row("$t", kTableHtml)}, false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect rr = v.row_world_rect(0);
    // Anchor near the top-left of the grid, drag toward the bottom-right so
    // the block covers more than one cell.
    bool ok = false;
    for (float dy = 4.0f; dy < rr.h * 0.5f && !ok; dy += 3.0f)
    {
        for (float dx = 40.0f; dx < rr.w * 0.4f && !ok; dx += 3.0f)
        {
            if (!v.on_pointer_down({rr.x + dx, rr.y + dy}))
            {
                continue;
            }
            v.on_pointer_drag({rr.x + rr.w - 6.0f, rr.y + rr.h - 4.0f});
            if (!v.has_selection())
            {
                v.on_pointer_up({rr.x, rr.y + rr.h + 50.0f}, false);
                continue;
            }
            clip.clear();
            v.copy_selection();
            // TSV: tab between columns, newline between rows, no GFM pipes.
            ok = clip.find('|') == std::string::npos && clip.find('\t') != std::string::npos &&
                 clip.find('\n') != std::string::npos && clip.find("Name") != std::string::npos &&
                 clip.find("Moderator") != std::string::npos;
        }
    }
    CHECK(ok);
}

TEST_CASE("MessageListView renders the reply-quote body with inline formatting",
          "[message_list][layout_cache][reply]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    MessageRowData m;
    m.kind = MessageRowData::Kind::Text;
    m.event_id = "$r";
    m.sender = "@alice:example.org";
    m.sender_name = "Alice";
    m.body = "sure"; // plain main body — no rich build
    m.in_reply_to_id = "$orig";
    m.in_reply_to_sender_name = "Bob";
    m.in_reply_to_formatted_body = "<strong>Ship it</strong> by <code>fri</code>";
    v.set_messages({m}, false);
    st.run(v, {0, 0, 600, 400});

    CHECK(st.cf.saw_bold_span); // the quote body rendered as rich text
}

TEST_CASE("MessageListView reply-quote falls back to plain body without HTML",
          "[message_list][layout_cache][reply]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    MessageRowData m;
    m.kind = MessageRowData::Kind::Text;
    m.event_id = "$r";
    m.sender = "@alice:example.org";
    m.sender_name = "Alice";
    m.body = "sure";
    m.in_reply_to_id = "$orig";
    m.in_reply_to_sender_name = "Bob";
    m.in_reply_to_body = "**Ship it** by `fri`";
    v.set_messages({m}, false);
    st.run(v, {0, 0, 600, 400});

    CHECK_FALSE(st.cf.saw_bold_span);
}

TEST_CASE("MessageListView hit-tests a hyperlink inside a table cell",
          "[message_list][layout_cache][table]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::string hovered;
    v.on_link_hovered = [&](const std::string& u)
    {
        hovered = u;
    };
    v.set_messages({make_table_row("$t", "<table><tr>"
                                         "<td><a href=\"https://example.com\">site</a></td>"
                                         "<td>plain</td></tr></table>")},
                   false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect rr = v.row_world_rect(0);
    // Establish the hovered row, then re-paint so hovered_row_geom_ is
    // captured (the inline-link hit-test keys off it).
    v.on_pointer_move({rr.x + rr.w * 0.5f, rr.y + rr.h * 0.5f});
    st.run(v, {0, 0, 600, 400});

    bool saw = false;
    for (float dy = 2.0f; dy < rr.h && !saw; dy += 2.0f)
    {
        for (float dx = 2.0f; dx < rr.w && !saw; dx += 2.0f)
        {
            v.on_pointer_move({rr.x + dx, rr.y + dy});
            if (hovered == "https://example.com")
            {
                saw = true;
            }
        }
    }
    CHECK(saw);
}

TEST_CASE("MessageListView reports a text hover token over selectable body text",
          "[message_list][layout_cache][cursor]")
{
    using HC = MessageListView::HoverCursor;
    CHECK(MessageListView::hover_cursor_for("") == HC::Default);
    CHECK(MessageListView::hover_cursor_for("https://example.com") == HC::Pointer);
    CHECK(MessageListView::hover_cursor_for("text://") == HC::Text);

    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::string hovered;
    v.on_link_hovered = [&](const std::string& u)
    {
        hovered = u;
    };
    MessageRowData m;
    m.kind = MessageRowData::Kind::Text;
    m.event_id = "$t";
    m.sender = "@alice:example.org";
    m.sender_name = "Alice";
    m.body = "hello selectable world";
    v.set_messages({m}, false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect rr = v.row_world_rect(0);
    v.on_pointer_move({rr.x + rr.w * 0.5f, rr.y + rr.h * 0.5f});
    st.run(v, {0, 0, 600, 400});

    bool saw_text = false;
    for (float dy = 2.0f; dy < rr.h && !saw_text; dy += 2.0f)
    {
        for (float dx = 2.0f; dx < rr.w && !saw_text; dx += 2.0f)
        {
            v.on_pointer_move({rr.x + dx, rr.y + dy});
            if (hovered == "text://")
            {
                saw_text = true;
            }
        }
    }
    CHECK(saw_text);

    // The empty right-hand side of the row is not selectable text.
    v.on_pointer_move({rr.x + rr.w - 5.0f, rr.y + rr.h * 0.5f});
    CHECK(hovered != "text://");
}

// ── message_layout ──────────────────────────────────────────────────────

namespace
{
// RAII: force a message layout for the test body, always restore.
struct BubbleModeGuard
{
    using ML = tesseract::Settings::MessageLayout;
    ML prev = tesseract::Settings::instance().message_layout;
    explicit BubbleModeGuard(bool bubbles)
    {
        tesseract::Settings::instance().message_layout = bubbles ? ML::Bubbles : ML::Classic;
    }
    ~BubbleModeGuard()
    {
        tesseract::Settings::instance().message_layout = prev;
    }
};

// RAII: force any specific message layout for the test body.
struct LayoutGuard
{
    using ML = tesseract::Settings::MessageLayout;
    ML prev = tesseract::Settings::instance().message_layout;
    explicit LayoutGuard(ML m)
    {
        tesseract::Settings::instance().message_layout = m;
    }
    ~LayoutGuard()
    {
        tesseract::Settings::instance().message_layout = prev;
    }
};

// A reply row: `body` from a made-up sender, replying to `parent_sender`'s
// `parent_body`.
inline MessageRowData make_reply(const std::string& id, const std::string& body,
                                 const std::string& parent_sender, const std::string& parent_body)
{
    MessageRowData r = make_rich(id, body);
    r.in_reply_to_id = "$parent";
    r.in_reply_to_sender_name = parent_sender;
    r.in_reply_to_body = parent_body;
    return r;
}

MessageRowData make_own(const std::string& id, const std::string& body)
{
    MessageRowData r = make_rich(id, body);
    r.sender = "@me:example.org";
    r.sender_name = "Me";
    r.is_own = true;
    return r;
}

// An own video message with an MSC2530 filename caption (plain body, no
// formatted_body — exercises the plain build_text layout path).
MessageRowData make_own_video(const std::string& id, const std::string& caption)
{
    MessageRowData r;
    r.kind = MessageRowData::Kind::Video;
    r.event_id = id;
    r.sender = "@me:example.org";
    r.sender_name = "Me";
    r.is_own = true;
    r.media_w = 640;
    r.media_h = 360;
    r.has_filename_caption = true;
    r.body = caption;
    return r;
}

// An own message whose formatted body carries a matrix.to user mention —
// forces the rich (build_rich_text) layout path.
MessageRowData make_own_mention(const std::string& id, const std::string& plain,
                                const std::string& formatted)
{
    MessageRowData r = make_own(id, plain);
    r.formatted_body = formatted;
    return r;
}
} // namespace

TEST_CASE("bubble mode renders own + other rows without crashing", "[message_list][bubble]")
{
    const auto rows = []
    {
        return std::vector<MessageRowData>{make_rich("$a", "from alice"),
                                           make_own("$b", "from me")};
    };

    // These assertions cover the avatar-less own bubble.
    struct OwnAvatarOff
    {
        bool v = tesseract::Settings::instance().bubbles_show_own_avatar;
        OwnAvatarOff()
        {
            tesseract::Settings::instance().bubbles_show_own_avatar = false;
        }
        ~OwnAvatarOff()
        {
            tesseract::Settings::instance().bubbles_show_own_avatar = v;
        }
    } own_avatar_off;
    BubbleModeGuard g{true};
    TkMessageListLayoutCacheStage bub;
    MessageListView bv;
    bv.set_messages(rows(), false);
    bub.run(bv, {0, 0, 600, 400});
    bub.run(bv, {0, 0, 600, 400}); // second paint must be cache-clean

    REQUIRE(bv.messages().size() == 2);
    const float other_bubble_h = bv.row_world_rect(0).h;
    const float own_bubble_h = bv.row_world_rect(1).h;
    CHECK(other_bubble_h > 0.0f);
    CHECK(own_bubble_h > 0.0f);

    BubbleModeGuard off{false};
    TkMessageListLayoutCacheStage cls;
    MessageListView cv;
    cv.set_messages(rows(), false);
    cls.run(cv, {0, 0, 600, 400});

    // Other-user bubble keeps the avatar band and adds vertical padding → taller.
    CHECK(other_bubble_h > cv.row_world_rect(0).h);
    // Own bubble drops the avatar band (net shorter despite the padding).
    CHECK(own_bubble_h < cv.row_world_rect(1).h);
}

TEST_CASE("bubble own alignment updates live without moving other rows",
          "[message_list][layout_cache][bubble]")
{
    auto& settings = tesseract::Settings::instance();
    struct Restore
    {
        tesseract::Settings& s;
        bool align = s.bubbles_align_own_messages_right;
        bool avatar = s.bubbles_show_own_avatar;
        ~Restore()
        {
            s.bubbles_align_own_messages_right = align;
            s.bubbles_show_own_avatar = avatar;
        }
    } restore{settings};
    using ML = tesseract::Settings::MessageLayout;
    for (ML layout : {ML::Bubbles, ML::Classic, ML::Irc})
    {
        LayoutGuard layout_guard{layout};
        for (bool avatar : {false, true})
        {
            settings.bubbles_show_own_avatar = avatar;
            settings.bubbles_align_own_messages_right = true;
            TkMessageListLayoutCacheStage stage;
            MessageListView list;
            list.set_messages({make_rich("$other", "hello"), make_own("$own", "hello")}, false);
            stage.run(list, {0, 0, 600, 400});
            const float own_right = list.body_origin_x_for_test("$own");
            const float other_before = list.body_origin_x_for_test("$other");
            REQUIRE(own_right >= 0);
            REQUIRE(other_before >= 0);

            settings.bubbles_align_own_messages_right = false;
            list.on_display_prefs_changed();
            stage.run(list, {0, 0, 600, 400});
            const float own_left = list.body_origin_x_for_test("$own");
            const float other_after = list.body_origin_x_for_test("$other");
            CHECK(other_after == Catch::Approx(other_before));
            if (layout == ML::Bubbles)
            {
                CHECK(own_left < own_right);
                CHECK(own_left == Catch::Approx(other_after));
            }
            else
            {
                CHECK(own_left == Catch::Approx(own_right));
            }
            settings.bubbles_align_own_messages_right = true;
            list.on_display_prefs_changed();
            stage.run(list, {0, 0, 600, 400});
            CHECK(list.body_origin_x_for_test("$own") == Catch::Approx(own_right));
        }
    }
}

TEST_CASE("on_display_prefs_changed re-measures the timeline for bubble mode",
          "[message_list][bubble]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages({make_rich("$a", "other user line")}, false);

    {
        BubbleModeGuard off{false};
        st.run(v, {0, 0, 600, 400});
    }
    const float classic_h = v.row_world_rect(0).h;

    BubbleModeGuard on{true};
    v.on_display_prefs_changed();
    st.run(v, {0, 0, 600, 400});

    // The renderer swapped live; the other-user row is now a taller bubble.
    CHECK(v.row_world_rect(0).h > classic_h);
}

TEST_CASE("bubble hugs a short own message that contains a mention", "[message_list][bubble]")
{
    BubbleModeGuard g{true};
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    // The pill reads the member's name (not the sender's link text); keep it short.
    v.set_mention_name_provider(
        [](const std::string&)
        {
            return std::string("X");
        });
    // Same short visible text: one plain, one with a mention pill.
    v.set_messages({make_own("$plain", "ok ta"),
                    make_own_mention("$ment", "ok X",
                                     "ok <a href=\"https://matrix.to/#/@x:example.org\">X</a>")},
                   false);
    st.run(v, {0, 0, 600, 400});
    st.run(v, {0, 0, 600, 400});

    const float plain_x = v.body_origin_x_for_test("$plain");
    const float ment_x = v.body_origin_x_for_test("$ment");
    REQUIRE(plain_x > 0.0f);
    REQUIRE(ment_x > 0.0f);

    // Both hug to the right edge of a 600px row — the mention body must not
    // blow the bubble out to full width (regression: rich measure().w used
    // to report the shaping-width constraint).
    CHECK(plain_x > 300.0f);
    CHECK(ment_x > 300.0f);
    CHECK(std::abs(ment_x - plain_x) < 60.0f);
}

TEST_CASE("a user mention pill shows the member's real name, not the sender's anchor text",
          "[message_list][bubble][mention]")
{
    BubbleModeGuard g{true};
    TkMessageListLayoutCacheStage st;
    const auto ment_x = [&](const std::function<std::string(const std::string&)>& names)
    {
        MessageListView v;
        v.set_mention_name_provider(names);
        // The anchor claims to be "X"; the link points at @x:example.org.
        v.set_messages(
            {make_own_mention("$m", "ok X",
                              "ok <a href=\"https://matrix.to/#/@x:example.org\">X</a>")},
            false);
        st.run(v, {0, 0, 600, 400});
        st.run(v, {0, 0, 600, 400});
        return v.body_origin_x_for_test("$m");
    };
    // Without a name the pill reads the Matrix id ("@x:example.org"), never
    // the sender's "X".
    const float unknown = ment_x(nullptr);
    const float empty_name = ment_x(
        [](const std::string&)
        {
            return std::string{};
        });
    const float real_name = ment_x(
        [](const std::string&)
        {
            return std::string("Bartholomew Longname");
        });
    const float short_name = ment_x(
        [](const std::string&)
        {
            return std::string("X");
        });
    REQUIRE(unknown > 0.0f);
    CHECK(empty_name == unknown);
    // The bubble hugs the right edge, so a wider label moves its origin left.
    CHECK(real_name < unknown);
    CHECK(short_name > unknown);
}

TEST_CASE("bubble does not clip the sender name to the hugged bubble width",
          "[message_list][bubble]")
{
    BubbleModeGuard g{true};
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    MessageRowData m;
    m.kind = MessageRowData::Kind::Text;
    m.event_id = "$a";
    m.sender = "@somebody:example.org";
    m.sender_name = "Somebody With A Fairly Long Display Name";
    m.body = "hi";
    m.formatted_body = "hi";
    v.set_messages({m}, false);
    st.run(v, {0, 0, 600, 400});

    // The one-char body hugs to a tiny bubble; the name must still get a
    // generous ellipsise width (near the full row), not that tiny width.
    const float name_w = v.sender_name_max_w_for_test(0);
    REQUIRE(name_w > 0.0f);
    CHECK(name_w > 300.0f);
}

TEST_CASE("bubble hugs a video row to fit a long caption, not just the thumbnail",
          "[message_list][bubble]")
{
    BubbleModeGuard g{true};
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages(
        {make_own_video("$short", "ok"),
         make_own_video("$long", "This caption is deliberately long so its wrapped width at the "
                                 "full bubble shaping width clearly exceeds the fixed video "
                                 "thumbnail width, which used to be all body_block_natural_width_ "
                                 "considered for Kind::Video.")},
        false);
    st.run(v, {0, 0, 600, 400});
    st.run(v, {0, 0, 600, 400}); // second paint must be cache-clean

    const float short_x = v.body_origin_x_for_test("$short");
    const float long_x = v.body_origin_x_for_test("$long");
    REQUIRE(short_x > 0.0f);
    REQUIRE(long_x > 0.0f);

    // Regression: Kind::Video's hug width used to ignore the caption
    // entirely (unlike Kind::Image), so both bubbles clamped to the same
    // fixed thumbnail width. That made the row's *measured* height (which
    // does account for the caption, wrapped at the full shaping width)
    // disagree with the narrower width the caption was actually *painted*
    // at, so a long caption wrapped to more lines than were reserved and
    // overflowed into the next row. Own bubbles are right-aligned, so a
    // bubble that widens to fit the caption shifts its content origin left.
    CHECK(long_x < short_x - 40.0f);
}

// ── hover action pill vertical anchor ───────────────────────────────────

namespace
{
// Two messages from the same sender at the same instant → row 1 is a
// continuation (see Adapter::is_cont). Single-line bodies, no reactions.
std::vector<MessageRowData> grouped_pair()
{
    auto a = make_rich("$a", "first line");
    auto b = make_rich("$b", "ok");
    a.timestamp_ms = 1000;
    b.timestamp_ms = 1000;
    return {a, b};
}
} // namespace

TEST_CASE("hover pill sits flush above the row's own top edge", "[message_list][layout_cache]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages(grouped_pair(), false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect row1 = v.row_world_rect(1);
    REQUIRE(row1.h > 0.0f);
    // A one-line continuation row plus its 8px of padding is shorter than the
    // 28px action pill. Rows are deliberately not inflated to seat it.
    CHECK(row1.h < 28.0f);

    // Hover the row, then repaint so the pill geometry is recorded.
    v.on_pointer_move({row1.x + row1.w * 0.5f, row1.y + row1.h * 0.5f});
    st.run(v, {0, 0, 600, 400});

    const auto& g = v.hovered_row_geom();
    REQUIRE(g.row_index == 1);
    REQUIRE(g.reply_button.h > 0.0f);
    // The pill rests flush above the row's own top edge...
    CHECK(std::abs(g.reply_button.bottom() - row1.y) < 0.5f);
    // ...and therefore extends further up still, into whatever is above it.
    CHECK(g.reply_button.y < row1.y);
}

TEST_CASE("pointer move reports dirty only when hover state changes", "[message_list][hover]")
{
    // Returning true on every move repaints the window per mouse event, which
    // starves the Win32 WM_TIMER animation clock.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages(grouped_pair(), false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect row0 = v.row_world_rect(0);
    const tk::Rect row1 = v.row_world_rect(1);

    // Entering a row changes the hovered row.
    CHECK(v.on_pointer_move({row1.x + 5.0f, row1.y + row1.h * 0.5f}));
    st.run(v, {0, 0, 600, 400});
    // Moving within the same row, away from any hover target, changes nothing.
    CHECK_FALSE(v.on_pointer_move({row1.x + 8.0f, row1.y + row1.h * 0.5f}));
    CHECK_FALSE(v.on_pointer_move({row1.x + 12.0f, row1.y + row1.h * 0.5f}));
    // Moving to another row does.
    CHECK(v.on_pointer_move({row0.x + 5.0f, row0.y + row0.h * 0.5f}));
}

TEST_CASE("pointer move over the action pill reports dirty only on a cell change",
          "[message_list][hover]")
{
    // The pill cell under the pointer is highlighted, so crossing between
    // cells is a visual change even though no other hover state moves.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages(grouped_pair(), false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect row1 = v.row_world_rect(1);
    v.on_pointer_move({row1.x + 5.0f, row1.y + row1.h * 0.5f});
    st.run(v, {0, 0, 600, 400}); // records the pill geometry

    const auto& g = v.hovered_row_geom();
    REQUIRE(g.row_index == 1);
    REQUIRE(g.react_button.w > 0.0f);
    REQUIRE(g.reply_button.w > 0.0f);
    const auto centre = [](const tk::Rect& r)
    {
        return tk::Point{r.x + r.w * 0.5f, r.y + r.h * 0.5f};
    };
    const tk::Point on_react = centre(g.react_button);
    const tk::Point on_reply = centre(g.reply_button);

    CHECK(v.on_pointer_move(on_react)); // onto the first cell
    st.run(v, {0, 0, 600, 400});
    CHECK_FALSE(v.on_pointer_move({on_react.x + 1.0f, on_react.y}));
    CHECK(v.on_pointer_move(on_reply)); // across to the next cell
    st.run(v, {0, 0, 600, 400});
    CHECK_FALSE(v.on_pointer_move({on_reply.x + 1.0f, on_reply.y}));
}

TEST_CASE("hover pill position is unaffected by reactions on the row",
          "[message_list][layout_cache]")
{
    // The pill used to share the row's bottom band with the reaction chip
    // strip and had to dodge it (a centred anchor instead of bottom-flush).
    // Now that the pill always sits above the row, reactions occupying the
    // bottom band must not move it relative to its own row at all. (Compared
    // relative to each row's own top, not in absolute screen coordinates —
    // added content height shifts the whole list under anchor-content-bottom,
    // which is unrelated to the pill fix this test targets.)
    TkMessageListLayoutCacheStage st;

    MessageListView plain;
    plain.set_messages(grouped_pair(), false);
    st.run(plain, {0, 0, 600, 400});
    const tk::Rect prow1 = plain.row_world_rect(1);
    plain.on_pointer_move({prow1.x + prow1.w * 0.5f, prow1.y + prow1.h * 0.5f});
    st.run(plain, {0, 0, 600, 400});

    MessageListView reacted;
    auto rows = grouped_pair();
    tesseract::Reaction rx;
    rx.key = "\xF0\x9F\x91\x8D"; // 👍
    rx.count = 1;
    rows[1].reactions.push_back(rx);
    reacted.set_messages(rows, false);
    st.run(reacted, {0, 0, 600, 400});
    const tk::Rect rrow1 = reacted.row_world_rect(1);
    reacted.on_pointer_move({rrow1.x + rrow1.w * 0.5f, rrow1.y + rrow1.h * 0.5f});
    st.run(reacted, {0, 0, 600, 400});

    const auto& gp = plain.hovered_row_geom();
    const auto& gr = reacted.hovered_row_geom();
    REQUIRE(gp.row_index == 1);
    REQUIRE(gr.row_index == 1);
    REQUIRE(gp.reply_button.h > 0.0f);
    REQUIRE(gr.reply_button.h > 0.0f);
    CHECK(std::abs(gp.reply_button.bottom() - prow1.y) < 0.5f);
    CHECK(std::abs(gr.reply_button.bottom() - rrow1.y) < 0.5f);
}

TEST_CASE("hover pill anchors above the row identically in every layout",
          "[message_list][layout_cache][bubble]")
{
    using ML = tesseract::Settings::MessageLayout;
    for (ML layout : {ML::Classic, ML::Bubbles, ML::Irc})
    {
        LayoutGuard g{layout};
        TkMessageListLayoutCacheStage st;
        MessageListView v;
        v.on_display_prefs_changed();
        v.set_messages(grouped_pair(), false);
        st.run(v, {0, 0, 600, 400});

        const tk::Rect row1 = v.row_world_rect(1);
        v.on_pointer_move({row1.x + row1.w * 0.5f, row1.y + row1.h * 0.5f});
        st.run(v, {0, 0, 600, 400});

        const auto& gm = v.hovered_row_geom();
        REQUIRE(gm.row_index == 1);
        REQUIRE(gm.reply_button.h > 0.0f);
        // Same rule everywhere now: flush above the row's own top edge, not
        // bottom/centred/top-avatar-band depending on layout.
        CHECK(std::abs(gm.reply_button.bottom() - row1.y) < 0.5f);
    }
}

TEST_CASE("hover pill anchors above the row for a non-continuation row too",
          "[message_list][layout_cache]")
{
    // Previously only continuation rows rested flush; a first-in-group row
    // (with its avatar/sender header) took the centred or top-avatar-band
    // anchor instead. Now every row shape gets the same rule.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages({make_rich("$a", "hello")}, false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect row0 = v.row_world_rect(0);
    v.on_pointer_move({row0.x + row0.w * 0.5f, row0.y + row0.h * 0.5f});
    st.run(v, {0, 0, 600, 400});

    const auto& g = v.hovered_row_geom();
    REQUIRE(g.row_index == 0);
    REQUIRE(g.reply_button.h > 0.0f);
    CHECK(std::abs(g.reply_button.bottom() - row0.y) < 0.5f);
}

TEST_CASE("pointer over the pill keeps the row hovered instead of the row above",
          "[message_list][layout_cache]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.set_messages(grouped_pair(), false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect row1 = v.row_world_rect(1);
    // Hover row 1, repaint so the pill geometry is recorded.
    v.on_pointer_move({row1.x + row1.w * 0.5f, row1.y + row1.h * 0.5f});
    st.run(v, {0, 0, 600, 400});

    const tk::Rect pill = v.hovered_row_geom().action_pill_bounds;
    REQUIRE(pill.w > 0.0f);
    // The pill sits above row 1's top edge, geometrically inside row 0.
    REQUIRE(pill.y < row1.y);

    // Probe a point over the pill — geometrically inside row 0.
    const float probe_x = pill.x + pill.w - 4.0f;
    const float probe_y = pill.y + pill.h * 0.5f;
    REQUIRE(v.row_world_rect(0).bottom() > probe_y); // sanity: it's over row 0
    v.on_pointer_move({probe_x, probe_y});
    st.run(v, {0, 0, 600, 400});

    // Row 1 stays hovered — hovering the pill must not hand hover to
    // whatever row it's floating over.
    const auto& g = v.hovered_row_geom();
    CHECK(g.row_index == 1);
    CHECK(g.reply_button.h > 0.0f);

    // Moving clear of the pill, still within row 0, hands hover to row 0.
    const tk::Rect row0 = v.row_world_rect(0);
    v.on_pointer_move({row0.x + 20.0f, row0.y + 4.0f});
    st.run(v, {0, 0, 600, 400});
    CHECK(v.hovered_row_geom().row_index == 0);
}

TEST_CASE("hover pill is opaque, so the row above's read receipts never show "
          "through it",
          "[message_list][layout_cache]")
{
    // The pill's fill used to be deliberately translucent (a tint over
    // message content). Since it now always overflows above the hovered row
    // into whatever the row above painted — most commonly that row's own
    // read-receipt cluster, which sits right at its bottom edge — a
    // translucent fill let those receipts show straight through. Verify by
    // actual pixel sampling that the receipt disc is fully obscured once the
    // row below is hovered.
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    auto rows = grouped_pair();
    rows[0].read_receipts.push_back(
        tesseract::ReadReceipt{"@alice:example.org", "Alice", "", 1000});
    v.set_messages(rows, false);
    st.run(v, {0, 0, 600, 400});

    // Hover row 0 first purely to read back its receipt disc's geometry —
    // painting position doesn't depend on hover state, only hit-test
    // recording does.
    const tk::Rect row0 = v.row_world_rect(0);
    v.on_pointer_move({row0.x + row0.w * 0.5f, row0.y + row0.h * 0.5f});
    st.run(v, {0, 0, 600, 400});
    REQUIRE(v.hovered_row_geom().row_index == 0);
    REQUIRE_FALSE(v.hovered_row_geom().receipt_discs.empty());
    const tk::Rect disc = v.hovered_row_geom().receipt_discs[0];

    // Now hover row 1: its pill overflows upward past its own (short,
    // continuation) top edge, into row 0's bottom band where the disc sits.
    const tk::Rect row1 = v.row_world_rect(1);
    REQUIRE(disc.bottom() > row1.y - 28.0f); // sanity: geometrically inside the overflow band
    v.on_pointer_move({row1.x + row1.w * 0.5f, row1.y + row1.h * 0.5f});
    st.run(v, {0, 0, 600, 400}); // last paint: read_pixel below ends the painter

    const auto px = st.surface->read_pixel(static_cast<int>(disc.x + disc.w * 0.5f),
                                           static_cast<int>(disc.y + disc.h * 0.5f));
    const tk::Color chrome_bg = tk::Theme::light().palette.chrome_bg;
    CHECK(px.r == chrome_bg.r);
    CHECK(px.g == chrome_bg.g);
    CHECK(px.b == chrome_bg.b);
}

TEST_CASE("hover pill right edge is fixed for an own bubble regardless of "
          "message length",
          "[message_list][layout_cache][bubble]")
{
    // Regression: the pill used to anchor to the bubble's dynamic left edge
    // (bubble_x - kFurnitureGap) for own messages only, which collapsed to
    // ~0 when a long message hugged the full row width in a narrow panel —
    // the pill then drew to the left of the row entirely. It now anchors to
    // the row's fixed right inset unconditionally, so its right edge must be
    // identical for a short and a long own message.
    BubbleModeGuard g{true};
    const tk::Rect bounds{0, 0, 320, 400};

    TkMessageListLayoutCacheStage st_short;
    MessageListView v_short;
    v_short.set_messages({make_own("$a", "ok")}, false);
    st_short.run(v_short, bounds);
    const tk::Rect row_short = v_short.row_world_rect(0);
    v_short.on_pointer_move({row_short.x + row_short.w * 0.5f, row_short.y + row_short.h * 0.5f});
    st_short.run(v_short, bounds);
    const tk::Rect pill_short = v_short.hovered_row_geom().action_pill_bounds;
    REQUIRE(pill_short.w > 0.0f);

    TkMessageListLayoutCacheStage st_long;
    MessageListView v_long;
    v_long.set_messages({make_own("$b", "This own message is deliberately long so its bubble hugs "
                                        "the full available width of a narrow panel, leaving no "
                                        "room for the hover pill in the gap to its left.")},
                        false);
    st_long.run(v_long, bounds);
    const tk::Rect row_long = v_long.row_world_rect(0);
    v_long.on_pointer_move({row_long.x + row_long.w * 0.5f, row_long.y + row_long.h * 0.5f});
    st_long.run(v_long, bounds);
    const tk::Rect pill_long = v_long.hovered_row_geom().action_pill_bounds;
    REQUIRE(pill_long.w > 0.0f);

    CHECK(pill_short.right() == Catch::Approx(pill_long.right()));
    CHECK(pill_long.x >= bounds.x - 0.5f);
}

TEST_CASE("hover pill right edge matches between own and other messages in "
          "bubble layout",
          "[message_list][layout_cache][bubble]")
{
    // Own and other bubbles used to anchor their furniture completely
    // differently (dynamic bubble edge vs. fixed row edge) — the pill now
    // uses the same fixed row-edge inset for both.
    BubbleModeGuard g{true};
    const tk::Rect bounds{0, 0, 600, 400};

    TkMessageListLayoutCacheStage st_own;
    MessageListView v_own;
    v_own.set_messages({make_own("$a", "hello")}, false);
    st_own.run(v_own, bounds);
    const tk::Rect row_own = v_own.row_world_rect(0);
    v_own.on_pointer_move({row_own.x + row_own.w * 0.5f, row_own.y + row_own.h * 0.5f});
    st_own.run(v_own, bounds);
    const tk::Rect pill_own = v_own.hovered_row_geom().action_pill_bounds;
    REQUIRE(pill_own.w > 0.0f);

    TkMessageListLayoutCacheStage st_other;
    MessageListView v_other;
    v_other.set_messages({make_rich("$b", "hello")}, false);
    st_other.run(v_other, bounds);
    const tk::Rect row_other = v_other.row_world_rect(0);
    v_other.on_pointer_move({row_other.x + row_other.w * 0.5f, row_other.y + row_other.h * 0.5f});
    st_other.run(v_other, bounds);
    const tk::Rect pill_other = v_other.hovered_row_geom().action_pill_bounds;
    REQUIRE(pill_other.w > 0.0f);

    CHECK(pill_own.right() == Catch::Approx(pill_other.right()));
}

// ── IRC reply context (renderer-owned) ─────────────────────────────────

namespace
{
float row0_height_for_layout(tesseract::Settings::MessageLayout layout, const MessageRowData& row)
{
    LayoutGuard g{layout};
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.on_display_prefs_changed();
    v.set_messages({row}, false);
    st.run(v, {0, 0, 600, 400});
    return v.row_world_rect(0).h;
}
} // namespace

TEST_CASE("IRC renders a reply as a scrollback line, not the quote card",
          "[message_list][layout_cache][irc]")
{
    using ML = tesseract::Settings::MessageLayout;
    const auto plain = make_rich("$a", "hello");
    const auto reply = make_reply("$a", "hello", "Bob", "the original message text");

    const float irc_delta =
        row0_height_for_layout(ML::Irc, reply) - row0_height_for_layout(ML::Irc, plain);
    const float classic_delta =
        row0_height_for_layout(ML::Classic, reply) - row0_height_for_layout(ML::Classic, plain);

    // Both layouts grow to show the reply context...
    CHECK(irc_delta > 0.0f);
    CHECK(classic_delta > 0.0f);
    // ...but Classic adds the full ~44px framed card while IRC adds only a
    // wrapped monospace line.
    CHECK(classic_delta >= 40.0f);
    CHECK(irc_delta < classic_delta);
}

TEST_CASE("IRC reply context line is click-to-jump", "[message_list][layout_cache][irc]")
{
    LayoutGuard g{tesseract::Settings::MessageLayout::Irc};
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    std::string hovered;
    v.on_link_hovered = [&](const std::string& u)
    {
        hovered = u;
    };
    v.on_display_prefs_changed();
    v.set_messages({make_reply("$a", "my reply", "Bob", "the quoted original message text here")},
                   false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect rr = v.row_world_rect(0);
    // Establish the hovered row, then repaint so quote_block_geom_ is captured.
    v.on_pointer_move({rr.x + rr.w * 0.5f, rr.y + rr.h * 0.5f});
    st.run(v, {0, 0, 600, 400});

    bool saw_quote = false;
    for (float dy = 2.0f; dy < rr.h && !saw_quote; dy += 2.0f)
    {
        v.on_pointer_move({rr.x + 24.0f, rr.y + dy});
        if (hovered == "quote://")
        {
            saw_quote = true;
        }
    }
    CHECK(saw_quote);
}

// ── per-message interactive subtree (reactions / actions / receipts) ────

TEST_CASE("a hovered message row exposes reaction + action subtree nodes",
          "[message_list][accessibility]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;

    int reacted = 0, replied = 0;
    v.on_reaction_toggled = [&](const std::string&, const std::string& key, const std::string&)
    {
        if (key == "\xF0\x9F\x91\x8D")
        {
            ++reacted;
        }
    };
    v.on_reply_requested = [&](const std::string&, const std::string&, const std::string&)
    {
        ++replied;
    };

    auto m = make_rich("$a", "hello");
    tesseract::Reaction rx;
    rx.key = "\xF0\x9F\x91\x8D"; // 👍
    rx.count = 2;
    rx.reacted_by_me = true;
    m.reactions.push_back(rx);
    v.set_messages({m}, false);
    st.run(v, {0, 0, 600, 400});

    tk::AccessNode tree = tk::build_access_tree(&v);

    const tk::AccessNode* row = nullptr;
    std::function<void(const tk::AccessNode&)> find = [&](const tk::AccessNode& n)
    {
        if (n.role == tk::Role::ListItem && !n.children.empty())
        {
            row = &n;
        }
        for (const auto& c : n.children)
        {
            find(c);
        }
    };
    find(tree);
    REQUIRE(row != nullptr);

    // Reactions group with one checked Switch, and a Message-actions group.
    const tk::AccessNode* reactions = nullptr;
    const tk::AccessNode* actions = nullptr;
    for (const auto& g : row->children)
    {
        if (g.role == tk::Role::Group && !g.children.empty() &&
            g.children[0].role == tk::Role::Switch)
        {
            reactions = &g;
        }
        else if (g.role == tk::Role::Group)
        {
            actions = &g;
        }
    }
    REQUIRE(reactions != nullptr);
    REQUIRE(actions != nullptr);
    CHECK(reactions->children[0].state.checked);

    CHECK(tk::invoke_default_action(reactions->children[0]));
    CHECK(reacted == 1);

    const tk::AccessNode* reply = nullptr;
    for (const auto& a : actions->children)
    {
        if (a.name == "Reply")
        {
            reply = &a;
        }
    }
    REQUIRE(reply != nullptr);
    CHECK(tk::invoke_default_action(*reply));
    CHECK(replied == 1);
}

TEST_CASE("bubble layout draws a portrait sticker at full height with no slack",
          "[message_list][layout_cache][bubble][sticker]")
{
    auto& settings = tesseract::Settings::instance();
    const auto saved = settings.message_layout;
    settings.message_layout = tesseract::Settings::MessageLayout::Bubbles;
    struct Restore
    {
        tesseract::Settings::MessageLayout v;
        ~Restore()
        {
            tesseract::Settings::instance().message_layout = v;
        }
    } restore{saved};
    const bool saved_av = settings.bubbles_show_own_avatar;
    settings.bubbles_show_own_avatar = false; // measures the avatar-less own bubble
    struct RestoreAv
    {
        bool v;
        ~RestoreAv()
        {
            tesseract::Settings::instance().bubbles_show_own_avatar = v;
        }
    } restore_av{saved_av};

    TkMessageListLayoutCacheStage st;
    MessageListView v;

    MessageRowData m;
    m.kind = MessageRowData::Kind::Sticker;
    m.event_id = "$s";
    m.sender = "@me:example.org";
    m.sender_name = "Me";
    m.is_own = true; // right-aligned bubble, no avatar band
    m.body = "wave";
    m.media_w = 512; // portrait: the aspect fit is height-bound (→ 256)
    m.media_h = 900;
    v.set_messages({m}, false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect row = v.row_world_rect(0);
    std::optional<MessageListView::StickerHit> hit;
    for (float dy = 4.0f; dy < row.h && !hit; dy += 6.0f)
    {
        for (float dx = 4.0f; dx < row.w && !hit; dx += 6.0f)
        {
            hit = v.sticker_hit_at({row.x + dx, row.y + dy});
        }
    }
    REQUIRE(hit.has_value());

    // Drawn as tall as the aspect fit into the 256px sticker box — not the
    // collapsed square the pre-fix paint pass produced from the hugged bubble
    // width (which was ~146, leaving ~110px of blank space below).
    CHECK(hit->world_rect.h == Catch::Approx(256.0f).margin(1.0f));
    // The row reserves only the sticker plus a little bubble padding.
    CHECK(row.h - hit->world_rect.h < 40.0f);
}

// ── sender status emoji ─────────────────────────────────────────────────

namespace
{
struct SenderStatusGuard
{
    bool prev = tesseract::Settings::instance().show_sender_status_in_timeline;
    explicit SenderStatusGuard(bool on)
    {
        tesseract::Settings::instance().show_sender_status_in_timeline = on;
    }
    ~SenderStatusGuard()
    {
        tesseract::Settings::instance().show_sender_status_in_timeline = prev;
    }
};

// Hover row 0 of a single status-bearing message and return the recorded
// status-emoji rect (0-area when not painted).
tk::Rect status_rect_for(tesseract::Settings::MessageLayout layout, bool setting_on,
                         const std::string& emoji, float* name_max_w = nullptr)
{
    LayoutGuard lg{layout};
    SenderStatusGuard sg{setting_on};
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.on_display_prefs_changed();
    auto m = make_rich("$a", "hello");
    m.sender_status_emoji = emoji;
    m.sender_status_text = "On holiday";
    v.set_messages({m}, false);
    st.run(v, {0, 0, 600, 400});

    const tk::Rect row0 = v.row_world_rect(0);
    v.on_pointer_move({row0.x + row0.w * 0.5f, row0.y + row0.h * 0.5f});
    st.run(v, {0, 0, 600, 400});
    if (name_max_w)
    {
        *name_max_w = v.sender_name_max_w_for_test(0);
    }
    return v.hovered_row_geom().status_emoji;
}
} // namespace

TEST_CASE("sender status emoji is not drawn while the setting is off",
          "[message_list][layout_cache][status]")
{
    using ML = tesseract::Settings::MessageLayout;
    CHECK(status_rect_for(ML::Classic, false, "🌴").w == 0.0f);
}

TEST_CASE("sender status emoji sits right of the name and shrinks its width",
          "[message_list][layout_cache][status]")
{
    using ML = tesseract::Settings::MessageLayout;
    for (ML layout : {ML::Classic, ML::Bubbles})
    {
        float w_off = 0.0f, w_on = 0.0f;
        status_rect_for(layout, false, "🌴", &w_off);
        const tk::Rect r = status_rect_for(layout, true, "🌴", &w_on);
        REQUIRE(r.w > 0.0f);
        REQUIRE(r.h > 0.0f);
        CHECK(w_on < w_off);
    }
}

TEST_CASE("sender status emoji is not drawn in the IRC layout or when empty",
          "[message_list][layout_cache][status]")
{
    using ML = tesseract::Settings::MessageLayout;
    CHECK(status_rect_for(ML::Irc, true, "🌴").w == 0.0f);
    CHECK(status_rect_for(ML::Classic, true, "").w == 0.0f);
}

// ── forwarded messages (MSC4553) ────────────────────────────────────────

namespace
{
// A forward from Bob of Carol's message, with a link to the original.
MessageRowData make_forward(const std::string& id, const std::string& body,
                            const std::string& original_author = "Carol")
{
    MessageRowData r = make_rich(id, body);
    r.sender = "@bob:example.org";
    r.sender_name = "Bob";
    r.forwarded = true;
    r.forwarded_sender = "@carol:example.org";
    r.forwarded_sender_name = original_author;
    r.forwarded_room_id = "!orig:example.org";
    r.forwarded_event_id = "$orig";
    return r;
}

float content_height_in(tesseract::Settings::MessageLayout layout, const MessageRowData& row)
{
    LayoutGuard g{layout};
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    v.on_display_prefs_changed();
    v.set_messages({row}, false);
    st.run(v, {0, 0, 600, 400});
    return v.content_height();
}
} // namespace

TEST_CASE("a forwarded row is taller than the same row unforwarded in every layout",
          "[message_list][layout_cache][forward]")
{
    using ML = tesseract::Settings::MessageLayout;
    for (ML layout : {ML::Classic, ML::Bubbles, ML::Irc})
    {
        MessageRowData plain = make_forward("$a", "hello world");
        plain.forwarded = false;
        const float base = content_height_in(layout, plain);

        CHECK(content_height_in(layout, make_forward("$a", "hello world")) > base);

        // No known author: the nameless "Forwarded message" line still shows.
        MessageRowData anon = make_forward("$a", "hello world");
        anon.forwarded_sender.clear();
        anon.forwarded_sender_name.clear();
        CHECK(content_height_in(layout, anon) > base);
    }
}

TEST_CASE("a forwarded media row also gains the attribution line",
          "[message_list][layout_cache][forward]")
{
    using ML = tesseract::Settings::MessageLayout;
    for (ML layout : {ML::Classic, ML::Bubbles, ML::Irc})
    {
        MessageRowData img;
        img.kind = MessageRowData::Kind::Image;
        img.event_id = "$i";
        img.sender = "@bob:example.org";
        img.sender_name = "Bob";
        img.source = tesseract::MediaSource::plain("mxc://example.org/pic");
        img.media_w = 400;
        img.media_h = 300;
        MessageRowData fwd = img;
        fwd.forwarded = true;
        fwd.forwarded_sender_name = "Carol";
        CHECK(content_height_in(layout, fwd) > content_height_in(layout, img));
    }
}

TEST_CASE("a bubble is at least as wide as the forward attribution",
          "[message_list][layout_cache][forward][bubble]")
{
    using ML = tesseract::Settings::MessageLayout;
    auto own_forward = [](const std::string& id)
    {
        MessageRowData r = make_forward(id, "ok", "A Rather Long Display Name Indeed");
        r.sender = "@me:example.org";
        r.sender_name = "Me";
        r.is_own = true;
        return r;
    };
    auto run = [&](ML layout, const MessageRowData& row, tk::Rect* rect, float* origin_x)
    {
        LayoutGuard g{layout};
        TkMessageListLayoutCacheStage st;
        MessageListView v;
        v.on_display_prefs_changed();
        v.on_forward_origin_clicked = [](const std::string&, const std::string&) {};
        v.set_messages({row}, false);
        st.run(v, {0, 0, 600, 400});
        *rect = v.forward_line_rect_for_test(row.event_id);
        *origin_x = v.body_origin_x_for_test(row.event_id);
    };

    tk::Rect classic_rect, bubble_rect;
    float classic_x = 0.0f, bubble_x = 0.0f, plain_x = 0.0f;
    tk::Rect unused;
    run(ML::Classic, own_forward("$a"), &classic_rect, &classic_x);
    run(ML::Bubbles, own_forward("$a"), &bubble_rect, &bubble_x);
    MessageRowData plain = own_forward("$a");
    plain.forwarded = false;
    run(ML::Bubbles, plain, &unused, &plain_x);

    REQUIRE(classic_rect.w > 0.0f);
    // Not ellipsized: the bubble hugged the attribution, not the short "ok".
    CHECK(bubble_rect.w == Catch::Approx(classic_rect.w));
    // A right-anchored bubble that grew to fit the line starts further left.
    CHECK(bubble_x < plain_x);
}

TEST_CASE("clicking the forward attribution reports the origin room and event",
          "[message_list][layout_cache][forward]")
{
    using ML = tesseract::Settings::MessageLayout;
    for (ML layout : {ML::Classic, ML::Bubbles, ML::Irc})
    {
        LayoutGuard g{layout};
        TkMessageListLayoutCacheStage st;
        MessageListView v;
        v.on_display_prefs_changed();
        std::string room, event, hovered;
        v.on_forward_origin_clicked = [&](const std::string& r, const std::string& e)
        {
            room = r;
            event = e;
        };
        v.on_link_hovered = [&](const std::string& u)
        {
            hovered = u;
        };
        v.set_messages({make_forward("$a", "hello world")}, false);
        st.run(v, {0, 0, 600, 400});

        const tk::Rect line = v.forward_line_rect_for_test("$a");
        REQUIRE(line.w > 0.0f);
        REQUIRE(line.h > 0.0f);
        const tk::Point at{line.x + line.w * 0.5f, line.y + line.h * 0.5f};

        const tk::Rect rr = v.row_world_rect(0);
        v.on_pointer_move({rr.x + rr.w * 0.5f, rr.y + rr.h * 0.5f});
        st.run(v, {0, 0, 600, 400});
        v.on_pointer_move(at);
        CHECK(hovered == "forward://");

        REQUIRE(v.on_pointer_down(at));
        v.on_pointer_up(at, true);
        CHECK(room == "!orig:example.org");
        CHECK(event == "$orig");
    }
}

TEST_CASE("a forward without origin ids has no clickable attribution",
          "[message_list][layout_cache][forward]")
{
    TkMessageListLayoutCacheStage st;
    MessageListView v;
    bool fired = false;
    v.on_forward_origin_clicked = [&](const std::string&, const std::string&)
    {
        fired = true;
    };
    MessageRowData row = make_forward("$a", "hello world");
    row.forwarded_event_id.clear();
    v.set_messages({row}, false);
    st.run(v, {0, 0, 600, 400});
    CHECK(v.forward_line_rect_for_test("$a").w == 0.0f);
    CHECK_FALSE(fired);
}

TEST_CASE("a forwarded emote names the original sender; only the IRC line also names the forwarder",
          "[message_list][layout_cache][forward]")
{
    using ML = tesseract::Settings::MessageLayout;
    auto emote_texts = [](ML layout, const MessageRowData& row)
    {
        LayoutGuard g{layout};
        TkMessageListLayoutCacheStage st;
        MessageListView v;
        v.on_display_prefs_changed();
        v.set_messages({row}, false);
        st.run(v, {0, 0, 600, 400});
        std::vector<std::string> out;
        out.reserve(st.cf.shapes.size());
        for (const auto& s : st.cf.shapes)
        {
            out.push_back(s.second);
        }
        return out;
    };
    auto any_with =
        [](const std::vector<std::string>& v, const std::string& a, const std::string& b)
    {
        for (const auto& s : v)
        {
            if (s.find(a) != std::string::npos && s.find(b) != std::string::npos)
            {
                return true;
            }
        }
        return false;
    };

    for (ML layout : {ML::Classic, ML::Bubbles, ML::Irc})
    {
        MessageRowData row = make_forward("$e", "waves");
        row.kind = MessageRowData::Kind::Emote;
        row.formatted_body.clear();

        // The IRC emote line has no sender header, so it names the forwarder
        // first ("Bob forwarded: Carol waves"); the other layouts show the
        // forwarder in the row header and keep the line to the original author.
        const bool irc = layout == ML::Irc;

        auto texts = emote_texts(layout, row);
        CHECK(any_with(texts, "Carol", "waves"));
        CHECK(any_with(texts, "Bob forwarded: Carol", "waves") == irc);
        CHECK(any_with(texts, "Bob", "waves") == irc);

        // The mxid stands in for an unknown display name.
        row.forwarded_sender_name.clear();
        texts = emote_texts(layout, row);
        CHECK(any_with(texts, "@carol:example.org", "waves"));

        // No sender at all: the original author is left out. The IRC line still
        // names the forwarder; the others use a generic label, not the forwarder.
        row.forwarded_sender.clear();
        texts = emote_texts(layout, row);
        if (irc)
        {
            CHECK(any_with(texts, "Bob forwarded:", "waves"));
            CHECK_FALSE(any_with(texts, "Sender", "waves"));
        }
        else
        {
            CHECK(any_with(texts, "Sender", "waves"));
            CHECK_FALSE(any_with(texts, "Bob", "waves"));
        }
    }
}

TEST_CASE("a forwarded row does not continue the previous sender's group",
          "[message_list][layout_cache][forward]")
{
    LayoutGuard g{tesseract::Settings::MessageLayout::Classic};
    auto height_of = [](MessageRowData second)
    {
        TkMessageListLayoutCacheStage st;
        MessageListView v;
        v.on_display_prefs_changed();
        MessageRowData first = make_rich("$1", "first");
        first.sender = second.sender;
        first.sender_name = second.sender_name;
        v.set_messages({first, second}, false);
        st.run(v, {0, 0, 600, 400});
        return v.content_height();
    };
    MessageRowData plain = make_forward("$2", "second");
    plain.forwarded = false;
    // As a continuation the plain row drops its header; the forward keeps it
    // (plus the attribution line), so it must be strictly taller.
    CHECK(height_of(make_forward("$2", "second")) > height_of(plain));
}

TEST_CASE("a different per-message profile id breaks the group (MSC4144)",
          "[message_list][layout_cache][profile]")
{
    LayoutGuard g{tesseract::Settings::MessageLayout::Classic};
    auto height_of = [](const std::string& first_profile, const std::string& second_profile)
    {
        TkMessageListLayoutCacheStage st;
        MessageListView v;
        v.on_display_prefs_changed();
        MessageRowData first = make_rich("$1", "first");
        MessageRowData second = make_rich("$2", "second");
        first.sender = second.sender;
        first.sender_name = second.sender_name;
        first.profile_id = first_profile;
        second.profile_id = second_profile;
        v.set_messages({first, second}, false);
        st.run(v, {0, 0, 600, 400});
        return v.content_height();
    };
    const float grouped = height_of("", "");
    // A header is a taller row than a continuation.
    CHECK(height_of("cat", "dog") > grouped);
    CHECK(height_of("cat", "") > grouped);
    CHECK(height_of("", "cat") > grouped);
    CHECK(height_of("cat", "cat") == grouped);
}
