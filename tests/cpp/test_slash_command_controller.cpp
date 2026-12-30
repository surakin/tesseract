#include <catch2/catch_test_macros.hpp>

#include "tk/text_area.h"
#include "tk_test_host.h"
#include "views/SlashCommandController.h"

#include <tesseract/client.h>

#include <string>
#include <vector>

using namespace tesseract::views;

namespace
{

struct Rig
{
    TestHost host{nullptr};
    std::unique_ptr<tk::TextArea> area = tk::create_root_widget<tk::TextArea>(&host, 40.0f);
    SlashCommandPopup popup;
    std::vector<std::string> sent;
    std::vector<std::string> failures;
    int cleared = 0;
    bool suppressed = false;
    tesseract::Result send_result{true, ""};
    std::unique_ptr<SlashCommandController> ctl;

    void build(bool with_send_command)
    {
        SlashCommandController::Hooks h;
        h.suppressed = [this]
        {
            return suppressed;
        };
        h.show = [](tk::Rect, int) {};
        h.hide = [] {};
        h.repaint = [] {};
        h.room_id = []
        {
            return std::string{"!r:x"};
        };
        h.clear_composer = [this]
        {
            ++cleared;
        };
        h.on_command_failed = [this](std::string e)
        {
            failures.push_back(e);
        };
        if (with_send_command)
        {
            h.send_command = [this](const std::string& b)
            {
                sent.push_back(b);
                return send_result;
            };
        }
        ctl = std::make_unique<SlashCommandController>(area.get(), &popup, std::move(h));
    }
    bool type_and_submit(const std::string& text) const
    {
        area->set_text(text);
        REQUIRE(ctl->on_text_changed(text, static_cast<int>(text.size())));
        return ctl->on_submit();
    }
};

} // namespace

TEST_CASE("SlashCommandController: no-arg builtins go through send_command",
          "[slash_command_controller]")
{
    for (const char* name : {"poll", "leave", "shrug", "selfie", "location"})
    {
        Rig r;
        r.build(true);
        CHECK(r.type_and_submit(std::string("/") + name));
        REQUIRE(r.sent.size() == 1);
        CHECK(r.sent[0] == std::string("/") + name);
        CHECK(r.area->text().empty());
        CHECK(r.cleared == 1);
    }
}

TEST_CASE("SlashCommandController: failed send_command reports the error",
          "[slash_command_controller]")
{
    Rig r;
    r.send_result = tesseract::Result{false, "nope"};
    r.build(true);
    r.type_and_submit("/leave");
    REQUIRE(r.failures.size() == 1);
    CHECK(r.failures[0] == "nope");
}

TEST_CASE("SlashCommandController: without send_command an arg-less accept sends nothing",
          "[slash_command_controller]")
{
    Rig r;
    r.build(false);
    CHECK(r.type_and_submit("/poll"));
    CHECK(r.sent.empty());
    CHECK(r.failures.empty());
}

TEST_CASE("SlashCommandController: arg hint stays on a parameter inside an open quote",
          "[slash][bot_commands]")
{
    Rig rig;
    rig.build(true);
    rig.ctl.reset();
    // Rebuild with a bot command exposing two string parameters.
    SlashCommandController::Hooks h;
    h.show = [](tk::Rect, int) {};
    h.hide = [] {};
    h.repaint = [] {};
    h.bot_commands = []
    {
        tesseract::CommandDescription d;
        d.command = "zzbot";
        d.valid = true;
        d.sender = "@bot:h";
        for (const char* key : {"first", "second"})
        {
            tesseract::CommandParameter p;
            p.key = key;
            p.schema.kind = tesseract::ParamSchemaKind::Primitive;
            p.schema.primitive_type = tesseract::ParamPrimitiveType::String;
            d.parameters.push_back(p);
        }
        return std::vector<tesseract::CommandDescription>{d};
    };
    rig.ctl = std::make_unique<SlashCommandController>(rig.area.get(), &rig.popup, std::move(h));

    rig.area->set_text("/zzbot");
    REQUIRE(rig.ctl->on_text_changed("/zzbot", 6));
    REQUIRE(rig.ctl->on_submit());
    REQUIRE(rig.ctl->collecting_bot_command_args());

    auto hint = [&](const std::string& text)
    {
        REQUIRE(rig.ctl->on_text_changed(text, static_cast<int>(text.size())));
        return rig.popup.access_name_for_widget_row(0);
    };
    CHECK(hint("/zzbot ").starts_with("first"));
    CHECK(hint("/zzbot hel").starts_with("first"));
    CHECK(hint("/zzbot \"hello ").starts_with("first"));
    CHECK(hint("/zzbot \"hello wor").starts_with("first"));
    CHECK(hint("/zzbot \"hello world\"").starts_with("first"));
    CHECK(hint("/zzbot \"hello world\" ").starts_with("second"));
    CHECK(hint("/zzbot hello ").starts_with("second"));
    CHECK(hint("/zzbot 'a b' 'c ").starts_with("second"));
}

TEST_CASE("SlashCommandController: Enter leaves an unknown command to be sent",
          "[slash_command_controller]")
{
    Rig r;
    r.build(true);
    CHECK_FALSE(r.type_and_submit("/tableflip"));
    CHECK(r.area->text() == "/tableflip");
    CHECK(r.sent.empty());
}

TEST_CASE("SlashCommandController: Enter on part of a name completes it first",
          "[slash_command_controller]")
{
    Rig r;
    r.build(true);
    CHECK(r.type_and_submit("/shr"));
    CHECK(r.sent.empty());
    CHECK(r.cleared == 0); // the composer keeps the completed command
}

TEST_CASE("SlashCommandController: no commands while a thread is open",
          "[slash_command_controller]")
{
    Rig r;
    r.build(true);
    r.suppressed = true;
    r.area->set_text("/shrug");
    CHECK_FALSE(r.ctl->on_text_changed("/shrug", 6));
    CHECK_FALSE(r.ctl->on_submit());
    CHECK(r.sent.empty());
}

TEST_CASE("SlashCommandController: a bot command is sent off the UI thread",
          "[slash][bot_commands]")
{
    Rig rig;
    tesseract::Client client;
    std::function<void(tesseract::Result)> finish;
    SlashCommandController::Hooks h;
    h.show = [](tk::Rect, int) {};
    h.hide = [] {};
    h.repaint = [] {};
    h.room_id = []
    {
        return std::string{"!r:x"};
    };
    h.client = [&client]
    {
        return &client;
    };
    h.on_command_failed = [&rig](std::string e)
    {
        rig.failures.push_back(e);
    };
    h.run_send = [&finish](std::function<tesseract::Result(tesseract::Client&)>,
                           std::function<void(tesseract::Result)> done)
    {
        finish = std::move(done);
    };
    h.bot_commands = []
    {
        tesseract::CommandDescription d;
        d.command = "zzbot";
        d.valid = true;
        d.sender = "@bot:h";
        tesseract::CommandParameter p;
        p.key = "first";
        p.schema.kind = tesseract::ParamSchemaKind::Primitive;
        p.schema.primitive_type = tesseract::ParamPrimitiveType::String;
        d.parameters.push_back(p);
        return std::vector<tesseract::CommandDescription>{d};
    };
    rig.ctl = std::make_unique<SlashCommandController>(rig.area.get(), &rig.popup, std::move(h));

    rig.area->set_text("/zzbot");
    REQUIRE(rig.ctl->on_text_changed("/zzbot", 6));
    REQUIRE(rig.ctl->on_submit());
    rig.area->set_text("/zzbot hello");
    REQUIRE(rig.ctl->on_submit());

    REQUIRE(finish);
    CHECK(rig.area->text().empty());
    CHECK_FALSE(rig.ctl->collecting_bot_command_args());

    // A server refusal is reported and the typed line comes back.
    finish(tesseract::Result{false, "forbidden"});
    REQUIRE(rig.failures.size() == 1);
    CHECK(rig.failures[0] == "forbidden");
    CHECK(rig.area->text() == "/zzbot hello");
}
