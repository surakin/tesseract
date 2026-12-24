#include <catch2/catch_test_macros.hpp>

#include "tk/theme.h"
#include "shell_test_double.h"
#include "tk_test_host.h"
#include "tk_test_surface.h"
#include "views/ComposeBar.h"
#include "views/ComposerPreviewPanel.h"
#include "views/MainAppWidget.h"
#include "views/MessageListView.h"
#include "views/RoomView.h"
#include "views/settings/SettingBinder.h"
#include "views/composer_preview.h"

#include <tesseract/markdown.h>
#include <tesseract/mentions.h>
#include <tesseract/settings.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

using tesseract::MentionSeg;
using tesseract::views::ComposeBar;
using tesseract::views::composer_preview;
using Mode = tesseract::views::ComposerPreviewMode;

namespace
{

MentionSeg text_seg(std::string t)
{
    MentionSeg s;
    s.kind = MentionSeg::Kind::Text;
    s.text = std::move(t);
    return s;
}

MentionSeg mention_seg()
{
    MentionSeg s;
    s.kind = MentionSeg::Kind::Mention;
    s.user_id = "@bob:example.org";
    s.display_name = "Bob";
    return s;
}

std::vector<MentionSeg> draft(const std::string& t)
{
    return {text_seg(t)};
}

} // namespace

TEST_CASE("composer preview reports complete markdown only", "[composer][preview]")
{
    auto bold = composer_preview(draft("**bold**"), Mode::NewMessage);
    REQUIRE(bold);
    CHECK(bold->has_markdown);
    CHECK_FALSE(bold->emote);

    auto partial = composer_preview(draft("**bo"), Mode::NewMessage);
    REQUIRE(partial);
    CHECK_FALSE(partial->has_markdown);
}

TEST_CASE("composer preview is absent when there is nothing to show", "[composer][preview]")
{
    CHECK_FALSE(composer_preview({}, Mode::NewMessage));
    CHECK_FALSE(composer_preview(draft("  \n "), Mode::NewMessage));
    CHECK_FALSE(composer_preview(draft("#"), Mode::NewMessage));
    CHECK_FALSE(composer_preview(draft("**" + std::string(9000, 'a') + "**"), Mode::NewMessage));
}

TEST_CASE("composer preview shows exactly what would be sent", "[composer][preview]")
{
    const std::vector<MentionSeg> segs{text_seg("**hi** "), mention_seg()};
    const auto sent = tesseract::build_mention_message(segs);
    const auto shown = composer_preview(segs, Mode::NewMessage);
    REQUIRE(shown);
    CHECK(shown->body == sent.body);
    CHECK(shown->formatted_body == sent.formatted_body);
    CHECK(shown->has_markdown);
}

TEST_CASE("a mention alone is not markdown, markdown around one is", "[composer][preview]")
{
    const auto alone = composer_preview({mention_seg()}, Mode::NewMessage);
    REQUIRE(alone);
    CHECK_FALSE(alone->has_markdown);

    const auto wrapped =
        composer_preview({text_seg("**"), mention_seg(), text_seg("**")}, Mode::NewMessage);
    REQUIRE(wrapped);
    CHECK(wrapped->has_markdown);
}

TEST_CASE("composer preview of /me is the emote that will be sent", "[composer][preview]")
{
    const auto me = composer_preview(draft("/me **waves**"), Mode::NewMessage);
    REQUIRE(me);
    CHECK(me->emote);
    CHECK(me->has_markdown);
    CHECK(me->body == "**waves**");
    CHECK(me->formatted_body.find("/me") == std::string::npos);
    CHECK(me->formatted_body.find("<strong>waves</strong>") != std::string::npos);
}

TEST_CASE("other slash commands have no preview", "[composer][preview]")
{
    CHECK_FALSE(composer_preview(draft("/join **x**"), Mode::NewMessage));
    CHECK_FALSE(composer_preview(draft("/me "), Mode::NewMessage));
    // Unknown commands, and commands in replies and edits, are sent as text.
    CHECK(composer_preview(draft("/nope **x**"), Mode::NewMessage));
    CHECK(composer_preview(draft("/join **x**"), Mode::Verbatim));
}

namespace
{

struct PreviewStage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(640, 800);
    TestHost host{nullptr};
    std::unique_ptr<ComposeBar> bar = tk::create_root_widget<ComposeBar>(&host);
    std::vector<std::function<void()>> timers;

    PreviewStage()
    {
        bar->preview_context = []
        {
            return ComposeBar::PreviewContext{"@me:example.org", "Me", {}, true};
        };
        bar->preview_post_delayed = [this](int, std::function<void()> fn)
        {
            timers.push_back(std::move(fn));
        };
    }

    // One layout + paint pass; returns the bar's height.
    float run(float room_h = 800.0f)
    {
        tk::LayoutCtx lc{surface->factory(), tk::Theme::light()};
        const float h = bar->measure(lc, {640.0f, room_h}).h;
        bar->arrange(lc, {0, 0, 640.0f, h});
        tk::PaintCtx pc{surface->canvas(), surface->factory(), tk::Theme::light()};
        bar->paint(pc);
        return h;
    }

    float type(const std::string& t)
    {
        bar->set_current_text(t);
        return run();
    }
};

} // namespace

TEST_CASE("the composer shows a preview only for markdown", "[composer][preview][view]")
{
    PreviewStage s;
    const float plain_h = s.type("hello");
    CHECK_FALSE(s.bar->preview()->visible());

    const float md_h = s.type("**hello**");
    CHECK(s.bar->preview()->visible());
    CHECK(md_h > plain_h + 20.0f);
    REQUIRE(s.bar->preview()->message());
    CHECK(s.bar->preview()->message()->sender_name == "Me");
    CHECK(s.bar->preview()->message()->timestamp_ms == 0);

    // Sending empties the composer: the preview goes at once.
    CHECK(s.type("") == plain_h);
    CHECK_FALSE(s.bar->preview()->visible());
}

TEST_CASE("the composer preview grows with its content up to a cap", "[composer][preview][view]")
{
    PreviewStage s;
    const float one = s.type("- a");
    const float three = s.type("- a\n- b\n- c");
    CHECK(three > one + 20.0f);

    std::string many;
    for (int i = 0; i < 80; ++i)
    {
        many += "- item\n";
    }
    const float tall = s.type(many);
    CHECK(tall <= one + ComposeBar::kPreviewMaxH);
    // A short window keeps most of its height for the timeline.
    CHECK(s.run(300.0f) < tall);
}

TEST_CASE("the composer preview waits before hiding", "[composer][preview][view]")
{
    PreviewStage s;
    s.type("**hello**");
    s.type("**hello");
    CHECK(s.bar->preview()->visible());
    CHECK(s.bar->preview()->message()->body == "**hello");
    REQUIRE_FALSE(s.timers.empty());

    s.timers.back()();
    s.run();
    CHECK_FALSE(s.bar->preview()->visible());
}

TEST_CASE("restored markdown cancels a pending preview hide", "[composer][preview][view]")
{
    PreviewStage s;
    s.type("**hello**");
    s.type("**hello");
    s.type("**hello**");
    for (auto& t : s.timers)
    {
        t();
    }
    s.run();
    CHECK(s.bar->preview()->visible());
}

TEST_CASE("the composer preview follows the composer's mode", "[composer][preview][view]")
{
    PreviewStage s;
    s.type("**hello**");
    s.bar->set_reply_to("$orig", "Alice", "original");
    s.run();
    CHECK(s.bar->preview()->message()->in_reply_to_sender_name == "Alice");
    CHECK(s.bar->preview()->message()->in_reply_to_body == "original");
    s.bar->clear_reply();
    s.run();
    CHECK_FALSE(s.bar->preview()->message()->has_reply());

    s.type("/me **waves**");
    CHECK(s.bar->preview()->message()->kind == tesseract::views::MessageRowData::Kind::Emote);
}

TEST_CASE("the composer preview cannot be interacted with", "[composer][preview][view]")
{
    PreviewStage s;
    s.type("[a link](https://example.org)");
    REQUIRE(s.bar->preview()->visible());
    CHECK_FALSE(s.bar->preview()->list()->enabled());
}

TEST_CASE("the composer preview can be turned off", "[composer][preview][view]")
{
    PreviewStage s;
    auto& settings = tesseract::Settings::instance();
    REQUIRE(settings.show_composer_preview);
    s.type("**hello**");
    REQUIRE(s.bar->preview()->visible());

    settings.show_composer_preview = false;
    s.run();
    CHECK_FALSE(s.bar->preview()->visible());
    s.type("**again**");
    CHECK_FALSE(s.bar->preview()->visible());
    settings.show_composer_preview = true;
}

TEST_CASE("the composer preview is announced to screen readers", "[composer][preview][view]")
{
    PreviewStage s;
    s.type("**hello**");
    CHECK(s.bar->preview()->access_role() == tk::Role::Group);
    CHECK(s.bar->preview()->access_name() == "Preview, not sent");
}

namespace
{

struct SettingShell : tesseract::test::TestShellBase
{
    int relayouts = 0;
    void request_relayout_() override
    {
        ++relayouts;
    }
    using tesseract::ShellBase::handle_setting_changed_;
    using tesseract::ShellBase::main_app_;
};

} // namespace

TEST_CASE("composer settings apply as soon as they change", "[composer][preview][view]")
{
    PreviewStage s;
    int size_changes = 0;
    s.bar->on_size_changed = [&]
    {
        ++size_changes;
    };
    auto& settings = tesseract::Settings::instance();
    settings.show_composer_preview = false;
    const float plain = s.type("**hello**");
    REQUIRE_FALSE(s.bar->preview()->visible());

    // Turned on: the draft is previewed without another keystroke.
    settings.show_composer_preview = true;
    size_changes = 0;
    s.bar->apply_settings();
    CHECK(size_changes > 0);
    CHECK(s.run() > plain);
    CHECK(s.bar->preview()->visible());

    settings.show_formatting_buttons = true;
    const float before = s.bar->natural_height();
    size_changes = 0;
    s.bar->apply_settings();
    CHECK(size_changes > 0);
    CHECK(s.bar->natural_height() > before);
    settings.show_formatting_buttons = false;
}

TEST_CASE("changing a composer setting relays out the window", "[composer][preview][shell]")
{
    SettingShell shell;
    auto app = tk::create_root_widget<tesseract::views::MainAppWidget>(nullptr);
    shell.main_app_ = app.get();
    for (auto key : {tesseract::views::SettingKey::ComposerPreview,
                     tesseract::views::SettingKey::FormattingButtons})
    {
        shell.relayouts = 0;
        shell.handle_setting_changed_(key);
        CHECK(shell.relayouts > 0);
    }
    shell.main_app_ = nullptr;
}

TEST_CASE("the composer preview follows attachments", "[composer][preview][view]")
{
    PreviewStage s;
    using Kind = tesseract::views::MessageRowData::Kind;
    s.type("/me **waves**");
    REQUIRE(s.bar->preview()->message()->kind == Kind::Emote);

    // With a file staged the text goes out verbatim, as its caption.
    s.bar->add_pending_file({1, 2, 3}, "text/plain", "a.txt");
    CHECK(s.bar->preview()->message()->kind == Kind::Text);
    s.bar->clear_pending();
    CHECK(s.bar->preview()->message()->kind == Kind::Emote);

    s.bar->add_pending_file({1, 2, 3}, "text/plain", "a.txt");
    auto taken = s.bar->take_pending();
    CHECK(s.bar->preview()->message()->kind == Kind::Emote);
    s.bar->restore_pending(std::move(taken));
    CHECK(s.bar->preview()->message()->kind == Kind::Text);
    s.bar->remove_pending(0);
    CHECK(s.bar->preview()->message()->kind == Kind::Emote);
}

TEST_CASE("a long composer preview shows the end of the draft", "[composer][preview][view]")
{
    PreviewStage s;
    std::string many;
    for (int i = 0; i < 40; ++i)
    {
        many += "- item\n";
    }
    s.type(many);
    s.type(many + "- last");
    CHECK(s.bar->preview()->list()->scroll_y() > 100.0f);
}

TEST_CASE("the composer preview follows the thread panel", "[composer][preview][view]")
{
    StubHost host;
    auto surface = TestSurface::create(1000, 700);
    auto app = tk::create_root_widget<tesseract::views::MainAppWidget>(&host);
    tesseract::RoomInfo room;
    room.id = "!room:example.org";
    room.name = "Room";
    auto* rv = app->room_view();
    rv->set_room(room);
    rv->set_current_text("/me **waves**");
    auto* preview = rv->compose_bar()->preview();
    using Kind = tesseract::views::MessageRowData::Kind;
    REQUIRE(preview->message());
    REQUIRE(preview->message()->kind == Kind::Emote);

    rv->set_thread_panel(tesseract::views::RoomView::ThreadPanelState::Open, "$root");
    CHECK(preview->message()->kind == Kind::Text);
    rv->set_thread_panel(tesseract::views::RoomView::ThreadPanelState::Closed, {});
    CHECK(preview->message()->kind == Kind::Emote);
}
