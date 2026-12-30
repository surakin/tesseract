#include <catch2/catch_test_macros.hpp>

#include "tk/key_chord.h"
#include "tk/theme.h"
#include "tk_test_host.h"
#include "tk_test_surface.h"
#include "views/ComposeBar.h"
#include "views/ComposerPreviewPanel.h"
#include "views/MainAppWidget.h"
#include "views/RoomView.h"
#include "views/composer_format.h"
#include "views/shortcut_registry.h"

#include <tesseract/settings.h>

#include <memory>
#include <string>
#include <utility>

using tesseract::views::composer_format;
using F = tesseract::views::ComposerFormat;

namespace
{

// "a[bc]d" marks the selection, "a|b" a bare caret.
std::string apply(const std::string& marked, F format)
{
    std::string text;
    int start = -1;
    int end = -1;
    for (const char c : marked)
    {
        const int at = static_cast<int>(text.size());
        if (c == '{')
        {
            start = at;
        }
        else if (c == '}')
        {
            end = at;
        }
        else if (c == '|')
        {
            start = end = at;
        }
        else
        {
            text += c;
        }
    }
    const auto r = composer_format(text, start, end, format);
    for (const auto& e : r.edits)
    {
        text.replace(static_cast<std::size_t>(e.start), static_cast<std::size_t>(e.end - e.start),
                     e.text);
    }
    if (r.sel_start == r.sel_end)
    {
        text.insert(static_cast<std::size_t>(r.sel_start), "|");
    }
    else
    {
        text.insert(static_cast<std::size_t>(r.sel_end), "}");
        text.insert(static_cast<std::size_t>(r.sel_start), "{");
    }
    return text;
}

} // namespace

TEST_CASE("format shortcuts wrap the selection and keep it selected", "[composer][format]")
{
    CHECK(apply("a {word} b", F::Bold) == "a **{word}** b");
    CHECK(apply("{word}", F::Italic) == "*{word}*");
    CHECK(apply("{word}", F::Strikethrough) == "~~{word}~~");
    CHECK(apply("{word}", F::InlineCode) == "`{word}`");
    // Markdown needs the markers against the text, not the spaces.
    CHECK(apply("a{ word }b", F::Bold) == "a **{word}** b");
}

TEST_CASE("format shortcuts with no selection leave the caret between markers",
          "[composer][format]")
{
    CHECK(apply("a |", F::Bold) == "a **|**");
    CHECK(apply("a **|**", F::Bold) == "a |");
    CHECK(apply("|", F::Italic) == "*|*");
}

TEST_CASE("using a format shortcut again removes the formatting", "[composer][format]")
{
    CHECK(apply("**{word}**", F::Bold) == "{word}");
    CHECK(apply("{**word**}", F::Bold) == "{word}");
    CHECK(apply("~~{word}~~", F::Strikethrough) == "{word}");
    CHECK(apply("`{word}`", F::InlineCode) == "{word}");
}

TEST_CASE("italic and bold don't undo each other", "[composer][format]")
{
    CHECK(apply("**{word}**", F::Italic) == "***{word}***");
    CHECK(apply("***{word}***", F::Italic) == "**{word}**");
    CHECK(apply("***{word}***", F::Bold) == "*{word}*");
    CHECK(apply("*{word}*", F::Bold) == "***{word}***");
}

TEST_CASE("the link shortcut selects what is left to fill in", "[composer][format]")
{
    CHECK(apply("see {docs}", F::Link) == "see [docs]({url})");
    CHECK(apply("see |", F::Link) == "see [|](url)");
    CHECK(apply("{https://example.org}", F::Link) == "[|](https://example.org)");
    CHECK(apply("see [{docs}](https://example.org)", F::Link) == "see {docs}");
}

TEST_CASE("the code block shortcut puts fences on their own lines", "[composer][format]")
{
    CHECK(apply("{x = 1}", F::CodeBlock) == "```\n{x = 1}\n```");
    CHECK(apply("run {x} now", F::CodeBlock) == "run \n```\n{x}\n```\n now");
    CHECK(apply("```\n{x}\n```", F::CodeBlock) == "{x}");
    CHECK(apply("|", F::CodeBlock) == "```\n|\n```");
}

TEST_CASE("the quote shortcut works on whole lines", "[composer][format]")
{
    CHECK(apply("on{e\ntw}o\nthree", F::Quote) == "{> one\n> two}\nthree");
    CHECK(apply("> on|e", F::Quote) == "on|e");
    CHECK(apply("{> one\n> two}", F::Quote) == "{one\ntwo}");
    CHECK(apply("|", F::Quote) == "> |");
}

namespace
{

tk::KeyEvent chord(const std::string& ch, bool shift = false)
{
    tk::KeyEvent e;
    e.key = tk::Key::Character;
    e.text = ch;
    e.shift = shift;
    if (tk::current_platform() == tk::Platform::MacOS)
    {
        e.meta = true;
    }
    else
    {
        e.ctrl = true;
    }
    return e;
}

struct BarStage
{
    StubHost host;
    std::unique_ptr<tesseract::views::ComposeBar> bar =
        tk::create_root_widget<tesseract::views::ComposeBar>(&host);

    StubTextArea& area()
    {
        // The text area creates its native control on first layout.
        if (host.areas_created.empty())
        {
            tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
            bar->arrange(lc, {0, 0, 640, bar->measure(lc, {640, 800}).h});
        }
        return *host.areas_created.front();
    }

    std::unique_ptr<TestSurface> surface = TestSurface::create(640, 800);
};

} // namespace

TEST_CASE("format shortcuts edit the composer's selection", "[composer][format][view]")
{
    BarStage s;
    s.area().text_ = "a word";
    s.area().selection_ = {2, 6};
    REQUIRE(s.area().on_shortcut);

    CHECK(s.area().on_shortcut(chord("b"), true));
    CHECK(s.area().text_ == "a **word**");
    CHECK(s.area().selection_ == std::pair<int, int>{4, 8});
}

TEST_CASE("asking whether a chord is a format shortcut changes nothing", "[composer][format][view]")
{
    BarStage s;
    s.area().text_ = "word";
    s.area().selection_ = {0, 4};

    CHECK(s.area().on_shortcut(chord("i"), false));
    CHECK(s.area().on_shortcut(chord(">", true), false));
    CHECK_FALSE(s.area().on_shortcut(chord("k"), false)); // quick switcher
    CHECK_FALSE(s.area().on_shortcut(chord("b", true), false));
    CHECK(s.area().text_ == "word");
}

TEST_CASE("the room info chord is italic while the composer has focus", "[composer][format][view]")
{
    StubHost host;
    auto surface = TestSurface::create(1000, 700);
    auto app = tk::create_root_widget<tesseract::views::MainAppWidget>(&host);
    tesseract::RoomInfo room;
    room.id = "!room:example.org";
    room.name = "Room";
    app->room_view()->set_room(room);
    tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
    app->measure(lc, {1000, 700});
    app->arrange(lc, {0, 0, 1000, 700});

    auto* bar = app->room_view()->compose_bar();
    REQUIRE(bar->text_area());
    bar->text_area()->set_text("word");
    bar->text_area()->set_selection_byte_range(0, 4);
    bar->text_area()->set_focused(true);

    CHECK(app->dispatch_key_down(chord("i")));
    CHECK(bar->text_area()->text() == "*word*");
}

namespace
{

tk::Button* button_named(tk::Widget& w, const std::string& name)
{
    for (auto& ch : w.children())
    {
        if (auto* b = dynamic_cast<tk::Button*>(ch.get()); b && b->access_name() == name)
        {
            return b;
        }
    }
    return nullptr;
}

struct ButtonsOn
{
    ButtonsOn()
    {
        tesseract::Settings::instance().show_formatting_buttons = true;
    }
    ~ButtonsOn()
    {
        tesseract::Settings::instance().show_formatting_buttons = false;
    }
};

float layout_bar(BarStage& s, float width = 640.0f)
{
    tk::LayoutCtx lc{s.surface->factory(), tk::Theme::light()};
    const float h = s.bar->measure(lc, {width, 800}).h;
    s.bar->arrange(lc, {0, 0, width, h});
    return h;
}

const char* const kButtonNames[] = {"Bold",       "Italic", "Strikethrough", "Inline code",
                                    "Code block", "Link",   "Quote"};

} // namespace

TEST_CASE("formatting buttons are off unless turned on", "[composer][format][view]")
{
    REQUIRE_FALSE(tesseract::Settings::instance().show_formatting_buttons);
    BarStage s;
    const float off = layout_bar(s);
    for (const char* name : kButtonNames)
    {
        REQUIRE(button_named(*s.bar, name));
        CHECK_FALSE(button_named(*s.bar, name)->visible());
    }

    ButtonsOn on;
    CHECK(layout_bar(s) > off + 20.0f);
    for (const char* name : kButtonNames)
    {
        CHECK(button_named(*s.bar, name)->visible());
    }
}

TEST_CASE("formatting buttons and preview sit above the message box", "[composer][format][view]")
{
    BarStage s;
    layout_bar(s);
    const float box_h = s.bar->card_rect().h;

    ButtonsOn on;
    s.bar->set_current_text("**hello**");
    const float h = layout_bar(s);
    const tk::Rect box = s.bar->card_rect();
    const tk::Rect button = button_named(*s.bar, "Bold")->bounds();
    REQUIRE(s.bar->preview()->visible());
    const tk::Rect preview = s.bar->preview()->bounds();

    CHECK(preview.y + preview.h <= button.y);
    CHECK(button.y + button.h <= box.y);
    CHECK(preview.x == box.x);
    CHECK(preview.w == box.w);
    // The box itself is the same as without either.
    CHECK(box.h == box_h);
    CHECK(box.y + box.h <= h);
}

TEST_CASE("a formatting button edits the selection and leaves focus alone",
          "[composer][format][view]")
{
    ButtonsOn on;
    BarStage s;
    layout_bar(s);
    s.area().text_ = "word";
    s.area().selection_ = {0, 4};
    auto* bold = button_named(*s.bar, "Bold");
    CHECK_FALSE(bold->focus_on_click());

    const tk::Rect r = bold->bounds();
    bold->on_pointer_down({r.w * 0.5f, r.h * 0.5f});
    bold->on_pointer_up({r.w * 0.5f, r.h * 0.5f}, true);
    CHECK(s.area().text_ == "**word**");
    CHECK(s.area().selection_ == std::pair<int, int>{2, 6});
}

TEST_CASE("formatting buttons that don't fit are dropped from the right",
          "[composer][format][view]")
{
    ButtonsOn on;
    BarStage s;
    layout_bar(s, 190.0f);
    CHECK(button_named(*s.bar, "Bold")->visible());
    CHECK_FALSE(button_named(*s.bar, "Quote")->visible());
}

TEST_CASE("formatting a selection with formatting inside merges it", "[composer][format]")
{
    CHECK(apply("{**a** and **b**}", F::Bold) == "**{a and b}**");
    CHECK(apply("**{a** and **b}**", F::Bold) == "**{a and b}**");
    CHECK(apply("{x **a** y}", F::Bold) == "**{x a y}**");
    CHECK(apply("{`a` b}", F::InlineCode) == "`{a b}`");
    // Italic leaves bold inside it alone.
    CHECK(apply("{a **b** c}", F::Italic) == "*{a **b** c}*");
    // A lone marker is text, not formatting.
    CHECK(apply("{2**3}", F::Bold) == "**{2**3}**");
}

TEST_CASE("the code block shortcut removes a block that names a language", "[composer][format]")
{
    CHECK(apply("```rust\n{code}\n```", F::CodeBlock) == "{code}");
    CHECK(apply("a\n```c++\n{x}\n```\nb", F::CodeBlock) == "a\n{x}\nb");
}

TEST_CASE("inline code has its own chord on macOS", "[composer][format][shortcuts]")
{
    using tesseract::views::ShortcutId;
    const auto& mac =
        tesseract::views::shortcut(ShortcutId::ComposerInlineCode, tk::Platform::MacOS);
    CHECK(mac.chords.front().text == "c"); // ⌘E is the emoji picker there
    CHECK(mac.chords.front().mods == (tk::ModPrimary | tk::ModShift));
    CHECK(tesseract::views::shortcut(ShortcutId::ComposerInlineCode, tk::Platform::Linux)
              .chords.front()
              .text == "e");
}

TEST_CASE("a format shortcut is one edit, so one undo takes it back", "[composer][format][view]")
{
    BarStage s;
    s.area().text_ = "a word";
    s.area().selection_ = {2, 6};
    s.area().replace_calls = 0;

    CHECK(s.area().on_shortcut(chord("b"), true));
    CHECK(s.area().text_ == "a **word**");
    CHECK(s.area().replace_calls == 1);
}

TEST_CASE("formatting around a pill never replaces it", "[composer][format][view]")
{
    BarStage s;
    layout_bar(s);
    auto& area = s.area();
    tesseract::MentionSeg pill;
    pill.kind = tesseract::MentionSeg::Kind::Mention;
    pill.user_id = "@bob:example.org";
    pill.display_name = "Bob";
    area.draft_ = {pill};
    area.text_ = "\xEF\xBF\xBC"; // the pill's placeholder
    area.selection_ = {0, 3};
    area.replace_calls = 0;

    CHECK(area.on_shortcut(chord("b"), true));
    CHECK(area.text_ == "**\xEF\xBF\xBC**");
    CHECK(area.replace_calls == 2);
    CHECK(area.groups_begun == 1);
    CHECK(area.groups_ended == 1);
}

TEST_CASE("code block between two fenced blocks leaves their fences alone", "[composer][format]")
{
    CHECK(apply("```\na\n```\n{foo}\n```\nb\n```", F::CodeBlock) ==
          "```\na\n```\n```\n{foo}\n```\n```\nb\n```");
}

TEST_CASE("removing a link with parentheses in its URL removes all of it", "[composer][format]")
{
    CHECK(apply("[{x}](https://en.wikipedia.org/wiki/Foo_(bar)) y", F::Link) == "{x} y");
}

TEST_CASE("the recording waveform shows the newest bars once it is full", "[composer][voice]")
{
    using tesseract::views::ComposeBar;
    CHECK(ComposeBar::first_waveform_bar(10, 500.0f) == 0);
    CHECK(ComposeBar::first_waveform_bar(150, 500.0f) == 50);
    CHECK(ComposeBar::first_waveform_bar(3, 0.0f) == 3);
}
