#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "tk/canvas.h"
#include "tk_test_surface.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include <utility>

using tk::Color;
using tk::Point;
using tk::Rect;

namespace
{

// Loose pixel-comparison helper. Different backends will antialias edges
// differently, so exact equality fails at corners; require the dominant
// channel to dominate by a wide margin.
bool nearly_white(Color c)
{
    return c.r > 220 && c.g > 220 && c.b > 220;
}
bool nearly_red(Color c)
{
    return c.r > 220 && c.g < 40 && c.b < 40;
}
bool nearly_black(Color c)
{
    return c.r < 40 && c.g < 40 && c.b < 40;
}

} // namespace

TEST_CASE("Canvas::fill_rect paints the requested rectangle", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    REQUIRE(s);
    auto& c = s->canvas();
    c.clear(Color::rgb(0xffffff));
    c.fill_rect({10, 10, 20, 20}, Color::rgb(0xff0000));

    CHECK(nearly_red(s->read_pixel(15, 15)));
    CHECK(nearly_white(s->read_pixel(5, 5)));
    CHECK(nearly_white(s->read_pixel(32, 32))); // just outside (10+20)
}

TEST_CASE("Canvas::draw_line paints along the line", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.clear(Color::rgb(0xffffff));
    c.draw_line(Point{5, 32}, Point{58, 32}, Color::rgb(0xff0000), 3.0f);

    // A point on the horizontal line, well clear of its endpoints.
    CHECK(nearly_red(s->read_pixel(32, 32)));
    // Off the line (well above it) should remain background.
    CHECK(nearly_white(s->read_pixel(32, 5)));
}

TEST_CASE("Canvas::fill_rounded_rect cuts the corners", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.clear(Color::rgb(0xffffff));
    c.fill_rounded_rect({0, 0, 64, 64}, 12.0f, Color::rgb(0x000000));

    // Top-left corner pixel sits outside the rounded outline → still white.
    CHECK(nearly_white(s->read_pixel(0, 0)));
    // Centre is solidly inside the fill.
    CHECK(nearly_black(s->read_pixel(32, 32)));
    // A pixel along the straight edge, well past the corner radius.
    CHECK(nearly_black(s->read_pixel(32, 0)));
}

TEST_CASE("Canvas::push_clip_rect restricts subsequent paint", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.clear(Color::rgb(0xffffff));
    c.push_clip_rect({20, 20, 10, 10});
    c.fill_rect({0, 0, 64, 64}, Color::rgb(0xff0000));
    c.pop_clip();

    CHECK(nearly_red(s->read_pixel(25, 25)));   // inside the clip
    CHECK(nearly_white(s->read_pixel(5, 5)));   // outside the clip
    CHECK(nearly_white(s->read_pixel(31, 31))); // just outside (20+10)
}

TEST_CASE("Canvas::push_clip_rounded_rect masks corners", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.clear(Color::rgb(0xffffff));
    c.push_clip_rounded_rect({0, 0, 64, 64}, 12.0f);
    c.fill_rect({0, 0, 64, 64}, Color::rgb(0x000000));
    c.pop_clip();

    CHECK(nearly_white(s->read_pixel(0, 0))); // outside rounded corner
    CHECK(nearly_black(s->read_pixel(32, 32)));
}

TEST_CASE("Canvas::clip_rect reports full coverage with no clip pushed", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    Rect r = c.clip_rect();
    // The exact sentinel value is backend-specific (some report the true
    // surface bounds, others a large "unbounded" placeholder), but it must
    // never be empty/zero-area — that's reserved for "nothing is visible".
    CHECK(r.w > 0.0f);
    CHECK(r.h > 0.0f);
}

TEST_CASE("Canvas::clip_rect reflects a single pushed clip", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.push_clip_rect({20, 20, 10, 10});
    Rect r = c.clip_rect();
    c.pop_clip();

    CHECK(r.x == Catch::Approx(20.0f).margin(0.5));
    CHECK(r.y == Catch::Approx(20.0f).margin(0.5));
    CHECK(r.w == Catch::Approx(10.0f).margin(0.5));
    CHECK(r.h == Catch::Approx(10.0f).margin(0.5));
}

TEST_CASE("Canvas::clip_rect intersects nested pushes", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.push_clip_rect({10, 10, 30, 30}); // [10,40) x [10,40)
    c.push_clip_rect({20, 20, 30, 30}); // [20,50) x [20,50)
    Rect r = c.clip_rect();             // intersection: [20,40) x [20,40)
    c.pop_clip();
    c.pop_clip();

    CHECK(r.x == Catch::Approx(20.0f).margin(0.5));
    CHECK(r.y == Catch::Approx(20.0f).margin(0.5));
    CHECK(r.w == Catch::Approx(20.0f).margin(0.5));
    CHECK(r.h == Catch::Approx(20.0f).margin(0.5));
}

TEST_CASE("Canvas::clip_rect on a disjoint nested push is empty", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.push_clip_rect({0, 0, 10, 10});
    c.push_clip_rect({20, 20, 10, 10}); // no overlap with the outer clip
    Rect r = c.clip_rect();
    c.pop_clip();
    c.pop_clip();

    CHECK(r.w <= 0.5f);
    CHECK(r.h <= 0.5f);
}

TEST_CASE("CanvasFactory::build_text returns a measurable layout", "[tk][canvas]")
{
    auto s = TestSurface::create(200, 50);
    auto layout = s->factory().build_text("Hello, world", tk::TextStyle{});
    REQUIRE(layout);
    auto size = layout->measure();
    CHECK(size.w > 0.0f);
    CHECK(size.h > 0.0f);
    CHECK(layout->line_count() >= 1);
}

// build_text is a shim over build_rich_text with one span; a plain call and
// the equivalent one-span rich call must lay out identically.
TEST_CASE("build_text == build_rich_text of a single plain span", "[tk][canvas]")
{
    auto s = TestSurface::create(300, 80);
    auto& f = s->factory();

    for (bool wrap : {false, true})
    {
        tk::TextStyle st{};
        st.role = tk::FontRole::Body;
        st.wrap = wrap;
        st.max_width = 240.0f;

        auto plain = f.build_text("The quick brown fox", st);
        std::vector<tk::TextSpan> one(1);
        one[0].text = "The quick brown fox";
        auto rich = f.build_rich_text(one, st);
        REQUIRE(plain);
        REQUIRE(rich);
        CHECK(plain->measure().w == Catch::Approx(rich->measure().w).margin(1.0));
        CHECK(plain->measure().h == Catch::Approx(rich->measure().h).margin(1.0));
        CHECK(plain->line_count() == rich->line_count());
    }
}

TEST_CASE("build_text layout char_index_at returns valid offset for plain text",
          "[tk][canvas][selection]")
{
    auto s = TestSurface::create(400, 60);
    tk::TextStyle st{};
    st.role = tk::FontRole::Body;
    st.wrap = true;
    st.max_width = 380.0f;
    auto layout = s->factory().build_text("Hello world", st);
    REQUIRE(layout);

    auto sz = layout->measure();
    tk::Point mid{sz.w * 0.5f, sz.h * 0.5f};
    int idx = layout->char_index_at(mid);
    CHECK(idx >= 0);
    CHECK(std::cmp_less_equal(idx, std::string("Hello world").size()));
}

TEST_CASE("build_text layout selection_rects returns non-empty rects", "[tk][canvas][selection]")
{
    auto s = TestSurface::create(400, 60);
    tk::TextStyle st{};
    st.role = tk::FontRole::Body;
    st.wrap = true;
    st.max_width = 380.0f;
    auto layout = s->factory().build_text("Hello world", st);
    REQUIRE(layout);

    auto rects = layout->selection_rects(0, 5); // "Hello"
    CHECK(!rects.empty());
    for (const auto& r : rects)
    {
        CHECK(r.w > 0.0f);
        CHECK(r.h > 0.0f);
    }
}

TEST_CASE("build_text layout text_range extracts correct UTF-8 substring",
          "[tk][canvas][selection]")
{
    auto s = TestSurface::create(400, 60);
    tk::TextStyle st{};
    st.role = tk::FontRole::Body;
    st.wrap = true;
    st.max_width = 380.0f;
    auto layout = s->factory().build_text("Hello world", st);
    REQUIRE(layout);

    CHECK(layout->text_range(0, 5) == "Hello");
    CHECK(layout->text_range(6, 11) == "world");
    CHECK(layout->text_range(3, 3).empty());
}

// A single-line, ellipsis-trimmed rich-text layout must stay on one line and
// report one line's height even when it carries a large inline-emoji run
// (emoji render bigger than the base font — see FontRole::InlineEmoji and the
// per-backend kEmojiSizeAdjust / stock-compensation). Regression guard for the
// Qt6 build_rich_text path, which used to word-wrap the QTextDocument and
// report the wrapped (2-line) height.
TEST_CASE("build_rich_text single-line ellipsis stays one line with a big "
          "emoji run",
          "[tk][canvas][emoji]")
{
    auto s = TestSurface::create(400, 80);
    auto& f = s->factory();

    tk::TextStyle st{};
    st.role = tk::FontRole::Body;
    st.trim = tk::TextTrim::Ellipsis;
    st.wrap = false;
    st.max_width = 100.0f; // deliberately tight

    // Reference: one space, same style — exactly one line of body text.
    std::vector<tk::TextSpan> ref_spans(1);
    ref_spans[0].text = " ";
    auto ref = f.build_rich_text(ref_spans, st);
    REQUIRE(ref);
    const float ref_h = ref->measure().h;
    REQUIRE(ref_h > 0.0f);

    // A short text run + a long emoji run, far wider than max_width. Before
    // the fix the Qt6 QTextDocument wrapped this onto a second line
    // (measure().h ~= 2x ref_h); it must ellipsize on a single line.
    std::string emoji;
    for (int i = 0; i < 16; ++i)
    {
        emoji += "\xF0\x9F\x98\x80"; // 😀
    }
    std::vector<tk::TextSpan> spans(2);
    spans[0].text = "Room ";
    spans[1].text = emoji;
    spans[1].is_emoji_run = true;

    auto lay = f.build_rich_text(spans, st);
    REQUIRE(lay);
    CHECK(lay->line_count() == 1);
    CHECK(lay->measure().h < ref_h * 1.8f);
}

// build_text routes an emoji-bearing plain string through build_rich_text on
// the Linux backends (so inline emoji render larger) — a single-line-ellipsis
// style (a room-list display name) must still come back as one line. This is
// the exact path RoomListView hits for names.
TEST_CASE("build_text with a big emoji run stays one line for an ellipsis "
          "style",
          "[tk][canvas][emoji]")
{
    auto s = TestSurface::create(400, 80);
    auto& f = s->factory();

    tk::TextStyle st{};
    st.role = tk::FontRole::Body;
    st.trim = tk::TextTrim::Ellipsis;
    st.wrap = false;
    st.max_width = 100.0f;

    auto ref = f.build_text(" ", st);
    REQUIRE(ref);
    const float ref_h = ref->measure().h;
    REQUIRE(ref_h > 0.0f);

    std::string name = "Room ";
    for (int i = 0; i < 16; ++i)
    {
        name += "\xF0\x9F\x98\x80"; // 😀
    }

    auto lay = f.build_text(name, st);
    REQUIRE(lay);
    CHECK(lay->line_count() == 1);
    CHECK(lay->measure().h < ref_h * 1.8f);
}

TEST_CASE("Canvas::draw_text writes glyphs into the surface", "[tk][canvas]")
{
    auto s = TestSurface::create(200, 50);
    auto& c = s->canvas();
    c.clear(Color::rgb(0xffffff));

    tk::TextStyle st{};
    st.role = tk::FontRole::Body;
    auto layout = s->factory().build_text("Tx", st);
    REQUIRE(layout);

    c.draw_text(*layout, Point{5, 5}, Color::rgb(0x000000));

    // Sweep the bounding box of the text and require at least one pixel
    // that is clearly not white — proves the glyphs hit the surface.
    auto bounds = layout->measure();
    int w = static_cast<int>(bounds.w) + 1;
    int h = static_cast<int>(bounds.h) + 1;
    bool found_glyph_pixel = false;
    for (int y = 5; y < 5 + h && !found_glyph_pixel; ++y)
    {
        for (int x = 5; x < 5 + w; ++x)
        {
            auto px = s->read_pixel(x, y);
            if (px.r < 180 || px.g < 180 || px.b < 180)
            {
                found_glyph_pixel = true;
                break;
            }
        }
    }
    CHECK(found_glyph_pixel);
}

TEST_CASE("tk::initials_of applies the shared word-split policy", "[tk][canvas][initials]")
{
    using tk::initials_of;

    // Single word → first grapheme only.
    CHECK(initials_of("Alice") == "A");
    // Two words → first grapheme of each.
    CHECK(initials_of("Ada Lovelace") == "AL");
    // Three+ words → still only the first two.
    CHECK(initials_of("Jean Luc Picard") == "JL");
    // Empty / whitespace-only → sentinel.
    CHECK(initials_of("") == "?");
    CHECK(initials_of("   ") == "?");
    // Sigils, brackets and punctuation are skipped within a word.
    CHECK(initials_of("@neo") == "n");
    CHECK(initials_of("#room name") == "rn");
    CHECK(initials_of("!abc:example.org") == "a");
    CHECK(initials_of("(Bob) Smith") == "BS");
    CHECK(initials_of("[Bot] Alice") == "BA");
    CHECK(initials_of("{x}") == "x");
    CHECK(initials_of("<Tag> 'quoted'") == "Tq");
    // A word of nothing but punctuation contributes no initial.
    CHECK(initials_of("Alice - Work") == "AW");
    CHECK(initials_of("Alice | ~ Work") == "AW");
    CHECK(initials_of("()") == "?");
    CHECK(initials_of("-- ...") == "?");
    // Non-ASCII punctuation: curly quotes, em dash, CJK brackets.
    CHECK(initials_of("\xE2\x80\x9CQuoted\xE2\x80\x9D Name") == "QN");
    CHECK(initials_of("Ann \xE2\x80\x94 Lee") == "AL");
    CHECK(initials_of("\xE3\x80\x8C\xE6\x9D\xB1\xE4\xBA\xAC\xE3\x80\x8D") ==
          "\xE6\x9D\xB1"); // 「東京」 → 東
    // Digits count.
    CHECK(initials_of("42 Club") == "4C");

    // The shared policy preserves source case (backends uppercase natively).
    // Lowercase input therefore stays lowercase here.
    CHECK(initials_of("bob smith") == "bs");

    // UTF-8 multibyte: must not split mid-codepoint. "Éric Ñoño" → É + Ñ
    // (each is 2 UTF-8 bytes); verify exact bytes survive intact.
    {
        const std::string r = initials_of("\xC3\x89ric \xC3\x91o\xC3\xB1o");
        CHECK(r == "\xC3\x89\xC3\x91"); // "ÉÑ"
    }
    // A 4-byte code point (emoji) as a single-word name → that whole cluster.
    {
        const std::string r = initials_of("\xF0\x9F\x98\x80 face"); // 😀 face
        CHECK(r == "\xF0\x9F\x98\x80\x66");                         // 😀 + 'f'
    }
    // Multi-code-point emoji keep their whole cluster.
    {
        // 🇫🇷 Paris → both regional indicators + 'P'.
        const std::string flag = "\xF0\x9F\x87\xAB\xF0\x9F\x87\xB7";
        CHECK(initials_of(flag + " Paris") == flag + "P");
        // Scottish flag: black flag + tag sequence + cancel tag.
        const std::string scot = "\xF0\x9F\x8F\xB4\xF3\xA0\x81\xA7\xF3\xA0\x81\xA2"
                                 "\xF3\xA0\x81\xB3\xF3\xA0\x81\xA3\xF3\xA0\x81\xB4"
                                 "\xF3\xA0\x81\xBF";
        CHECK(initials_of(scot + " Scot") == scot + "S");
        // 👍🏽 → thumbs up + skin tone.
        const std::string thumb = "\xF0\x9F\x91\x8D\xF0\x9F\x8F\xBD";
        CHECK(initials_of(thumb + " ok") == thumb + "o");
        // ❤️ → heart + VS16.
        const std::string heart = "\xE2\x9D\xA4\xEF\xB8\x8F";
        CHECK(initials_of(heart + " Love") == heart + "L");
        // 👨‍👩‍👧 → full ZWJ family.
        const std::string family = "\xF0\x9F\x91\xA8\xE2\x80\x8D\xF0\x9F\x91\xA9"
                                   "\xE2\x80\x8D\xF0\x9F\x91\xA7";
        CHECK(initials_of(family + " Fam") == family + "F");
        // An emoji in brackets is still found.
        CHECK(initials_of("(" + heart + ")") == heart);
    }
    // Decomposed accent: 'e' + U+0301 stays together.
    CHECK(initials_of("e\xCC\x81lise") == "e\xCC\x81");
    // NBSP (U+00A0, C2 A0) is treated as a separator.
    CHECK(initials_of("Ada\xC2\xA0Lovelace") == "AL");
}

TEST_CASE("Canvas::draw_initials_circle fills bg and draws letter", "[tk][canvas]")
{
    auto s = TestSurface::create(64, 64);
    auto& c = s->canvas();
    c.clear(Color::rgb(0xffffff));
    c.draw_initials_circle("Alice", Point{32, 32}, /*diameter=*/40.0f,
                           /*bg=*/Color::rgb(0x0084ff),
                           /*fg=*/Color::rgb(0xffffff));

    // A pixel inside the disc and away from the glyph should match the bg.
    auto bg_sample = s->read_pixel(50, 32);
    CHECK(bg_sample.b > 200); // strongly blue
    CHECK(bg_sample.r < 80);

    // The corner sits outside the disc, so it stays white.
    CHECK(nearly_white(s->read_pixel(1, 1)));
}

// One Image drawn on a series of short-lived surfaces, as the process-wide
// avatar-initials cache is. A backend that caches its per-target bitmap by
// raw target pointer can be handed a dead target's bitmap when a new target
// reuses the address, which on D2D drops everything painted after it.
TEST_CASE("Canvas::draw_image keeps working on successive surfaces", "[tk][canvas][image]")
{
    std::vector<std::uint8_t> rgba;
    for (int i = 0; i < 4 * 4; ++i)
    {
        rgba.insert(rgba.end(), {0xff, 0x00, 0x00, 0xff}); // opaque red
    }

    // The image's owner outlives it, as the app's backend outlives every image.
    auto owner = TestSurface::create(4, 4);
    REQUIRE(owner);
    auto img = owner->factory().create_image_rgba(rgba.data(), 4, 4);
    if (!img)
    {
        SKIP("backend has no create_image_rgba");
    }

    for (int round = 0; round < 32; ++round)
    {
        auto s = TestSurface::create(32, 32);
        REQUIRE(s);
        auto& c = s->canvas();
        c.clear(Color::rgb(0xffffff));
        c.draw_image(*img, Rect{0, 0, 8, 8});
        c.fill_rect(Rect{16, 16, 8, 8}, Color::rgb(0xff0000));
        INFO("round " << round);
        CHECK(nearly_red(s->read_pixel(4, 4)));
        CHECK(nearly_red(s->read_pixel(20, 20)));
    }
}

TEST_CASE("decode_image turns a photo the way its EXIF orientation says", "[canvas][exif]")
{
    // 16x8 pixels, orientation 6 (rotate 90 degrees to view).
    static const std::uint8_t kJpeg[] = {
        0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01, 0x01, 0x00, 0x00,
        0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xe1, 0x00, 0x22, 0x45, 0x78, 0x69, 0x66, 0x00, 0x00,
        0x4d, 0x4d, 0x00, 0x2a, 0x00, 0x00, 0x00, 0x08, 0x00, 0x01, 0x01, 0x12, 0x00, 0x03, 0x00,
        0x00, 0x00, 0x01, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
        0x00, 0x14, 0x0e, 0x0f, 0x12, 0x0f, 0x0d, 0x14, 0x12, 0x10, 0x12, 0x17, 0x15, 0x14, 0x18,
        0x1e, 0x32, 0x21, 0x1e, 0x1c, 0x1c, 0x1e, 0x3d, 0x2c, 0x2e, 0x24, 0x32, 0x49, 0x40, 0x4c,
        0x4b, 0x47, 0x40, 0x46, 0x45, 0x50, 0x5a, 0x73, 0x62, 0x50, 0x55, 0x6d, 0x56, 0x45, 0x46,
        0x64, 0x88, 0x65, 0x6d, 0x77, 0x7b, 0x81, 0x82, 0x81, 0x4e, 0x60, 0x8d, 0x97, 0x8c, 0x7d,
        0x96, 0x73, 0x7e, 0x81, 0x7c, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x15, 0x17, 0x17, 0x1e, 0x1a,
        0x1e, 0x3b, 0x21, 0x21, 0x3b, 0x7c, 0x53, 0x46, 0x53, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c,
        0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c,
        0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c,
        0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0x7c, 0xff,
        0xc0, 0x00, 0x11, 0x08, 0x00, 0x08, 0x00, 0x10, 0x03, 0x01, 0x22, 0x00, 0x02, 0x11, 0x01,
        0x03, 0x11, 0x01, 0xff, 0xc4, 0x00, 0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01,
        0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
        0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00, 0x02, 0x01, 0x03,
        0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00, 0x00, 0x01, 0x7d, 0x01, 0x02, 0x03,
        0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71,
        0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24,
        0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
        0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
        0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67,
        0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86,
        0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
        0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9,
        0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6,
        0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1,
        0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00, 0x1f, 0x01, 0x00,
        0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00,
        0xb5, 0x11, 0x00, 0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00,
        0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41,
        0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1,
        0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25,
        0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
        0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
        0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77,
        0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94,
        0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
        0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
        0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4,
        0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
        0xff, 0xda, 0x00, 0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xcc,
        0xa2, 0x8a, 0x2b, 0x90, 0xfa, 0x03, 0xff, 0xd9};
    auto s = TestSurface::create(64, 64);
    auto image = s->factory().decode_image(kJpeg);
    REQUIRE(image);
    CHECK(image->width() == 8);
    CHECK(image->height() == 16);
}

TEST_CASE("OffscreenSurface::finish_bgra returns the drawn pixels as premultiplied BGRA",
          "[tk][canvas][offscreen]")
{
    auto s = TestSurface::create(8, 8);
    auto off = s->factory().create_offscreen({8.0f, 4.0f}, 1.0f);
    if (!off)
    {
        SUCCEED("this backend has no offscreen surface");
        return;
    }
    // Left half red, right half blue: a wrong channel order or row layout shows up at once.
    off->canvas().fill_rect({0, 0, 4, 4}, Color{255, 0, 0, 255});
    off->canvas().fill_rect({4, 0, 4, 4}, Color{0, 0, 255, 255});
    std::vector<std::uint8_t> px;
    std::uint32_t w = 0, h = 0;
    if (!off->finish_bgra(px, w, h))
    {
        SUCCEED("this backend cannot read an offscreen surface back");
        return;
    }
    REQUIRE(w == 8);
    REQUIRE(h == 4);
    REQUIRE(px.size() == std::size_t{8} * 4 * 4);
    auto at = [&](std::size_t x, std::size_t y)
    {
        return &px[(y * 8 + x) * 4];
    };
    for (std::size_t y : {0u, 3u})
    {
        const std::uint8_t* red = at(1, y); // B, G, R, A
        CHECK(red[0] < 40);
        CHECK(red[1] < 40);
        CHECK(red[2] > 220);
        CHECK(red[3] == 255);
        const std::uint8_t* blue = at(6, y);
        CHECK(blue[0] > 220);
        CHECK(blue[1] < 40);
        CHECK(blue[2] < 40);
        CHECK(blue[3] == 255);
    }
}
