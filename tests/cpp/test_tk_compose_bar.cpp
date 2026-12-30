#include <catch2/catch_test_macros.hpp>

#include "tk/canvas.h"
#include "tk/controls.h"
#include "tk/theme.h"
#include "views/ComposeBar.h"
#include "views/MessageListView.h"
#include "views/RoomView.h"
#include "tk_test_host.h"
#include "tk_test_surface.h"

#include <memory>
#include <string>

using namespace tk;
using tesseract::views::ComposeBar;

namespace
{

struct TkComposeBarStage
{
    std::unique_ptr<TestSurface> surface = TestSurface::create(640, 200);
    LayoutCtx layout_ctx() const
    {
        return LayoutCtx{surface->factory(), Theme::light()};
    }
    PaintCtx paint_ctx() const
    {
        return PaintCtx{surface->canvas(), surface->factory(), Theme::light()};
    }
    void run(Widget& root, Rect bounds) const
    {
        auto lc = layout_ctx();
        root.measure(lc, {bounds.w, bounds.h});
        root.arrange(lc, bounds);
        auto pc = paint_ctx();
        root.paint(pc);
    }
};

Button* find_button_compose_bar(Widget& w, const std::string& label)
{
    for (auto& ch : w.children())
    {
        if (auto* b = dynamic_cast<Button*>(ch.get()))
        {
            if (b->label() == label)
            {
                return b;
            }
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("ComposeBar reserves a text-area rect between the emoji and send buttons",
          "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});
    Rect r = bar.text_area_rect();
    CHECK(r.w > 100.0f);
    CHECK(r.h > 0.0f);
    // Sits inside the bar (not flush with the left/right edges).
    // Emoji/sticker/send buttons are on the right; text area starts at
    // card_left + kPadX = bounds.x + 2*kPadX = 16.
    CHECK(r.x > 0.0f);
    CHECK(r.x + r.w < 640.0f - 30.0f);
}

TEST_CASE("ComposeBar without a Host has no text_area", "[tk][view][compose]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    CHECK(bar.text_area() == nullptr);
}

TEST_CASE("ComposeBar with a Host self-owns a text_area positioned at "
          "text_area_rect",
          "[tk][view][compose]")
{
    StubHost host;
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(&host);
    ComposeBar& bar = *bar_owner;
    REQUIRE(bar.text_area() != nullptr);

    // Native creation is now deferred (see TextArea::ensure_native_) —
    // arrange() is the reliable general-case trigger.
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});
    REQUIRE(host.areas_created.size() == 1);

    CHECK(bar.text_area()->visible());
    Rect field_bounds = bar.text_area()->bounds();
    Rect rect = bar.text_area_rect();
    CHECK(field_bounds.x == rect.x);
    CHECK(field_bounds.w == rect.w);
}

TEST_CASE("ComposeBar's text_area routes image paste into add_pending_image", "[tk][view][compose]")
{
    StubHost host;
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(&host);
    ComposeBar& bar = *bar_owner;
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});

    REQUIRE(host.areas_created.size() == 1);
    REQUIRE(host.areas_created[0]->on_image_paste);
    host.areas_created[0]->on_image_paste({1, 2, 3}, "image/png");

    CHECK(bar.has_pending());
    REQUIRE(bar.pending_for_test() != nullptr);
    CHECK(bar.pending_for_test()->kind == ComposeBar::PendingAttachment::Kind::Image);
}

TEST_CASE("ComposeBar with recording=true hides its self-owned text_area", "[tk][view][compose]")
{
    StubHost host;
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(&host);
    ComposeBar& bar = *bar_owner;
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});
    REQUIRE(bar.text_area()->visible());

    bar.set_recording(true);
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});
    CHECK_FALSE(bar.text_area()->visible());
    CHECK(bar.text_area_rect().empty());
}

TEST_CASE("ComposeBar starts with the send button disabled until text appears",
          "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});

    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    CHECK_FALSE(send->enabled());

    bar.set_current_text("hello");
    CHECK(send->enabled());

    // Whitespace-only counts as empty.
    bar.set_current_text("   \n\t");
    CHECK_FALSE(send->enabled());
}

TEST_CASE("ComposeBar send-button click fires on_send with the current text", "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    std::string got;
    bar.on_send = [&](const std::string& t)
    {
        got = t;
    };
    bar.set_current_text("hi there");
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});

    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    REQUIRE(send->enabled());
    send->click();
    CHECK(got == "hi there");
}

TEST_CASE("ComposeBar Enter on blank text keeps reply and edit mode", "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    int replies = 0;
    int edits = 0;
    bar.on_send_reply = [&](const std::string&, const std::string&)
    {
        ++replies;
    };
    bar.on_send_edit = [&](const std::string&, const std::string&, bool)
    {
        ++edits;
    };
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});

    bar.set_reply_to("$reply", "Alice", "hi");
    bar.set_current_text(" \n\t ");
    bar.trigger_send();
    CHECK(replies == 0);
    CHECK(bar.has_reply());

    bar.set_current_text("thanks");
    bar.trigger_send();
    CHECK(replies == 1);
    CHECK_FALSE(bar.has_reply());

    bar.set_editing("$edit", false);
    bar.set_current_text("   ");
    bar.trigger_send();
    CHECK(edits == 0);
    CHECK(bar.has_editing());

    // A caption may be cleared, so an empty caption edit still goes out.
    bar.set_editing("$caption", true);
    bar.set_current_text("");
    bar.trigger_send();
    CHECK(edits == 1);
    CHECK_FALSE(bar.has_editing());
}

TEST_CASE("ComposeBar holds Send while a video's metadata is loading", "[tk][view][compose][media]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});

    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);

    bar.add_pending_video({0x00, 0x01}, "video/mp4", "clip.mp4");
    CHECK_FALSE(send->enabled());

    // Enter does not get past the held Send: the attachment stays queued.
    bar.trigger_send();
    REQUIRE(bar.has_pending());
    CHECK(bar.pending_for_test()->loading);

    tesseract::views::MediaInfo info;
    info.pending_gen = bar.pending_gen();
    info.video_w = 640;
    info.video_h = 480;
    info.duration_ms = 1000;
    bar.update_pending_attachment(info);
    CHECK_FALSE(bar.pending_for_test()->loading);
    CHECK(send->enabled());
}

TEST_CASE("ComposeBar emoji-button click fires on_emoji", "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    int hits = 0;
    bar.on_emoji = [&](tk::Rect)
    {
        ++hits;
    };
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});

    Button* emoji = find_button_compose_bar(bar, "\xF0\x9F\x98\x80"); // its glyph label
    REQUIRE(emoji);
    emoji->click();
    CHECK(hits == 1);
}

TEST_CASE("ComposeBar natural_height grows with the text-area content height",
          "[tk][view][compose]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    CHECK(bar.natural_height() == ComposeBar::kMinHeight);

    bar.set_text_area_natural_height(200.0f);
    // Clamps to kMaxHeight; padding pushes it to the ceiling.
    CHECK(bar.natural_height() == ComposeBar::kMaxHeight);

    bar.set_text_area_natural_height(0.0f);
    CHECK(bar.natural_height() == ComposeBar::kMinHeight);
}

TEST_CASE("ComposeBar pending image floats above bar and enables send "
          "without text",
          "[tk][view][compose]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    const float baseline = bar.natural_height();
    CHECK_FALSE(bar.has_pending());

    int size_changes = 0;
    bar.on_size_changed = [&]
    {
        ++size_changes;
    };

    // Tiny 1×1 PNG generated by hand (deflate level 0). Decoder-agnostic
    // enough for QImage / GdkPixbufLoader / WIC / ImageIO.
    static const unsigned char kPng1x1[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
        0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x62, 0x00, 0x01, 0x00, 0x00, 0x05, 0x00, 0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00,
        0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    bar.add_pending_image(std::vector<std::uint8_t>(std::begin(kPng1x1), std::end(kPng1x1)),
                          "image/png");
    CHECK(bar.has_pending());
    // Image previews float above the bar bounds — bar height stays unchanged.
    CHECK(bar.natural_height() == baseline);
    CHECK(size_changes == 1);

    // Send button enables even when the text field is empty.
    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    CHECK(send->enabled());

    bar.clear_pending();
    CHECK_FALSE(bar.has_pending());
    CHECK(bar.natural_height() == baseline);
    CHECK(size_changes == 2);
    CHECK_FALSE(send->enabled());
}

TEST_CASE("ComposeBar send with pending image fires on_send_image and clears "
          "the attachment",
          "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;

    bool image_fired = false;
    std::string got_mime, got_caption, got_filename;
    bar.on_send_image = [&](std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                            std::string caption, std::uint32_t, std::uint32_t, bool, std::string)
    {
        image_fired = true;
        got_mime = std::move(mime);
        got_caption = std::move(caption);
        got_filename = std::move(filename);
        (void)bytes;
    };
    int plain_send = 0;
    bar.on_send = [&](const std::string&)
    {
        ++plain_send;
    };

    static const unsigned char kPng1x1[] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
        0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x62, 0x00, 0x01, 0x00, 0x00, 0x05, 0x00, 0x01, 0x0D, 0x0A, 0x2D, 0xB4, 0x00,
        0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82,
    };
    bar.add_pending_image(std::vector<std::uint8_t>(std::begin(kPng1x1), std::end(kPng1x1)),
                          "image/png");
    bar.set_current_text("look at this");

    st.run(bar, {0, 0, 640, bar.natural_height()});

    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    REQUIRE(send->enabled());
    send->click();

    CHECK(image_fired);
    CHECK(got_mime == "image/png");
    CHECK(got_caption == "look at this");
    CHECK(got_filename.rfind("clipboard-", 0) == 0);
    CHECK(plain_send == 0);
    CHECK_FALSE(bar.has_pending());
}

TEST_CASE("ComposeBar add_pending_image preserves an explicit filename", "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;

    std::string got_filename;
    bar.on_send_image = [&](std::vector<std::uint8_t> bytes, std::string /*mime*/,
                            std::string filename, std::string /*caption*/, std::uint32_t,
                            std::uint32_t, bool, std::string)
    {
        got_filename = std::move(filename);
        (void)bytes;
    };

    // Drop path: caller passes the original filename. The widget must
    // forward it verbatim instead of synthesising a "clipboard-…" name.
    bar.add_pending_image(std::vector<std::uint8_t>{0x89, 0x50, 0x4E, 0x47}, "image/png",
                          "my-cat.png");

    st.run(bar, {0, 0, 640, bar.natural_height()});
    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    send->click();

    CHECK(got_filename == "my-cat.png");
}

TEST_CASE("ComposeBar second pending image replaces the first", "[tk][view][compose]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    bar.add_pending_image(std::vector<std::uint8_t>{0x89, 0x50, 0x4E, 0x47}, "image/png");
    REQUIRE(bar.has_pending());
    int changes = 0;
    bar.on_size_changed = [&]
    {
        ++changes;
    };
    bar.add_pending_image(std::vector<std::uint8_t>{0xFF, 0xD8, 0xFF, 0xE0}, "image/jpeg");
    CHECK(bar.has_pending());
    // Replacement still fires on_size_changed even though height bucket
    // stays the same, so the host can refresh its envelope.
    CHECK(changes == 1);
}

TEST_CASE("ComposeBar add_pending_file shows the file chip and enables send "
          "without text",
          "[tk][view][compose][file]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    const float baseline = bar.natural_height();
    CHECK_FALSE(bar.has_pending());

    int size_changes = 0;
    bar.on_size_changed = [&]
    {
        ++size_changes;
    };

    std::vector<std::uint8_t> payload(128, 0xAB);
    bar.add_pending_file(std::move(payload), "application/pdf", "report.pdf");
    CHECK(bar.has_pending());
    // File band is shorter than the image band, but still grows past baseline.
    CHECK(bar.natural_height() > baseline);
    CHECK(bar.natural_height() < baseline + ComposeBar::kPreviewBandH);
    CHECK(size_changes == 1);

    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    CHECK(send->enabled());

    // The chip layout is built lazily in arrange(); ensure that path runs
    // without crashing the test surface.
    st.run(bar, {0, 0, 640, bar.natural_height()});
}

TEST_CASE("ComposeBar send with pending file fires on_send_file with caption",
          "[tk][view][compose][file]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;

    bool fired = false;
    std::string got_mime, got_filename, got_caption;
    std::size_t got_size = 0;
    bar.on_send_file = [&](std::vector<std::uint8_t> bytes, std::string mime, std::string filename,
                           std::string caption, std::string)
    {
        fired = true;
        got_size = bytes.size();
        got_mime = std::move(mime);
        got_filename = std::move(filename);
        got_caption = std::move(caption);
    };
    int image_fires = 0;
    bar.on_send_image = [&](std::vector<std::uint8_t>, std::string, std::string, std::string,
                            std::uint32_t, std::uint32_t, bool, std::string)
    {
        ++image_fires;
    };
    int plain_send = 0;
    bar.on_send = [&](const std::string&)
    {
        ++plain_send;
    };

    std::vector<std::uint8_t> payload(2048, 0x42);
    bar.add_pending_file(std::move(payload), "application/octet-stream", "blob.bin");
    bar.set_current_text("here you go");
    st.run(bar, {0, 0, 640, bar.natural_height()});

    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    REQUIRE(send->enabled());
    send->click();

    CHECK(fired);
    CHECK(got_mime == "application/octet-stream");
    CHECK(got_filename == "blob.bin");
    CHECK(got_caption == "here you go");
    CHECK(got_size == 2048);
    CHECK(image_fires == 0);
    CHECK(plain_send == 0);
    CHECK_FALSE(bar.has_pending());
}

TEST_CASE("ComposeBar pending image followed by pending file appends a second attachment",
          "[tk][view][compose][file]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    bar.add_pending_image(std::vector<std::uint8_t>{0x89, 0x50, 0x4E, 0x47}, "image/png");
    REQUIRE(bar.pending_count() == 1);
    // Single-attachment image preview floats above the bar (no height change).
    const float h_with_image = bar.natural_height();

    bar.add_pending_file(std::vector<std::uint8_t>(64, 0x11), "application/zip", "archive.zip");
    // Appends, doesn't replace — both attachments are queued.
    REQUIRE(bar.pending_count() == 2);
    const auto* p0 = bar.pending_for_test(0);
    const auto* p1 = bar.pending_for_test(1);
    REQUIRE(p0 != nullptr);
    REQUIRE(p1 != nullptr);
    CHECK(p0->kind == ComposeBar::PendingAttachment::Kind::Image);
    CHECK(p1->kind == ComposeBar::PendingAttachment::Kind::File);
    // Multi-attachment mode also floats above the bar like the single-image
    // case (no bar-height growth) — see recompute_height().
    CHECK(bar.natural_height() == h_with_image);
}

TEST_CASE("ComposeBar clear_pending discards a pending file too", "[tk][view][compose][file]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    const float baseline = bar.natural_height();
    bar.add_pending_file(std::vector<std::uint8_t>(16, 0x00), "application/json", "data.json");
    REQUIRE(bar.has_pending());
    bar.clear_pending();
    CHECK_FALSE(bar.has_pending());
    CHECK(bar.natural_height() == baseline);
}

TEST_CASE("ComposeBar set_enabled(false) gates the send button regardless of text",
          "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    bar.set_current_text("ready");
    bar.set_enabled(false);
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});

    Button* send = find_button_compose_bar(bar, "Send");
    REQUIRE(send);
    CHECK_FALSE(send->enabled());

    bar.set_enabled(true);
    CHECK(send->enabled());
}

TEST_CASE("ComposeBar mic unavailable: natural_height unchanged, mic_btn hidden",
          "[tk][view][compose][voice]")
{
    TkComposeBarStage st;
    auto cb = tk::create_root_widget<ComposeBar>(nullptr);
    float baseline = cb->natural_height();
    cb->set_mic_available(false);
    st.run(*cb, {0, 0, 640, 200});
    REQUIRE(!cb->mic_available());
    // Height must not change just because the mic button is hidden.
    REQUIRE(cb->natural_height() == baseline);
}

TEST_CASE("ComposeBar recording: natural_height unchanged on set_recording",
          "[tk][view][compose][voice]")
{
    TkComposeBarStage st;
    auto cb = tk::create_root_widget<ComposeBar>(nullptr);
    float idle_height = cb->natural_height();
    cb->set_recording(true);
    st.run(*cb, {0, 0, 640, 200});
    REQUIRE(cb->natural_height() == idle_height);
}

TEST_CASE("ComposeBar recording: push_amplitude no-op before set_recording",
          "[tk][view][compose][voice]")
{
    TkComposeBarStage st;
    auto cb = tk::create_root_widget<ComposeBar>(nullptr);
    for (int i = 0; i < 10; ++i)
    {
        cb->push_amplitude(512);
    }
    REQUIRE(cb->natural_height() == ComposeBar::kMinHeight);
}

TEST_CASE("ComposeBar recording: push_amplitude accepted during recording",
          "[tk][view][compose][voice]")
{
    TkComposeBarStage st;
    auto cb = tk::create_root_widget<ComposeBar>(nullptr);
    cb->set_recording(true);
    for (int i = 0; i < 10; ++i)
    {
        cb->push_amplitude(static_cast<std::uint16_t>(i * 100));
    }
    REQUIRE(cb->natural_height() == ComposeBar::kMinHeight);
}

TEST_CASE("ComposeBar recording: set_recording false resets state", "[tk][view][compose][voice]")
{
    TkComposeBarStage st;
    auto cb = tk::create_root_widget<ComposeBar>(nullptr);
    cb->set_recording(true);
    for (int i = 0; i < 5; ++i)
    {
        cb->push_amplitude(800);
    }
    cb->set_recording(false);
    REQUIRE(!cb->is_recording());
    cb->push_amplitude(999); // must not crash
}

TEST_CASE("ComposeBar::set_text updates the mirrored text without sending", "[tk][view][compose]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    int sends = 0;
    bar.on_send = [&](const std::string&)
    {
        ++sends;
    };
    bar.set_text("draft");
    CHECK(bar.current_text() == "draft");
    bar.set_text({});
    CHECK(bar.current_text().empty());
    CHECK(sends == 0);
}

TEST_CASE("ComposeBar::set_text pushes the text into the native area", "[tk][view][compose]")
{
    StubHost host;
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(&host);
    ComposeBar& bar = *bar_owner;
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});
    REQUIRE(host.areas_created.size() == 1);
    bar.set_text("draft");
    CHECK(host.areas_created[0]->text_ == "draft");
    CHECK(bar.current_text() == "draft");
}

TEST_CASE("starting a message edit fills and focuses the composer; cancelling clears it",
          "[tk][view][compose]")
{
    StubHost host;
    TkComposeBarStage st;
    auto view_owner = tk::create_root_widget<tesseract::views::RoomView>(&host);
    auto& view = *view_owner;
    tesseract::RoomInfo info;
    info.id = "!r:x";
    info.name = "R";
    view.set_room(info);
    st.run(view, {0, 0, 640, 480});

    view.message_list()->on_edit_requested("$e", "old text", false);
    // The composer is the native area that received the prefill.
    StubTextArea* composer = nullptr;
    for (auto* a : host.areas_created)
    {
        if (a->text_ == "old text")
        {
            composer = a;
        }
    }
    REQUIRE(composer != nullptr);
    CHECK(composer->focused_);
    CHECK(view.compose_bar()->has_editing());

    // What the banner's "×" does: clear the editing state, then notify.
    view.compose_bar()->clear_editing();
    view.compose_bar()->on_edit_cancelled();
    CHECK_FALSE(view.compose_bar()->has_editing());
    CHECK(composer->text_.empty());
}

TEST_CASE("Sending while editing edits, whatever is attached", "[tk][view][compose]")
{
    TkComposeBarStage st;
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;
    int edits = 0;
    int images = 0;
    bar.on_send_edit = [&](const std::string&, const std::string&, bool)
    {
        ++edits;
    };
    bar.on_send_image = [&](auto&&...)
    {
        ++images;
    };
    st.run(bar, {0, 0, 640, ComposeBar::kMinHeight});
    bar.add_pending_image({1, 2, 3}, "image/png");
    bar.set_editing("$edit", false);
    bar.set_current_text("fixed typo");
    bar.trigger_send();
    CHECK(edits == 1);
    CHECK(images == 0);
    CHECK(bar.has_pending()); // still there for the next message
}

TEST_CASE("ComposeBar: replying leaves edit mode and drops the edited text", "[tk][view][compose]")
{
    auto bar_owner = tk::create_root_widget<ComposeBar>(nullptr);
    ComposeBar& bar = *bar_owner;

    bar.set_editing("$old", false);
    bar.set_current_text("the message being edited");
    bar.set_reply_to("$other", "Alice", "hi");

    CHECK_FALSE(bar.has_editing());
    CHECK(bar.has_reply());
    CHECK(bar.current_text().empty());
}
