#include "ComposeBar.h"
#include "tk/image_sniff.h"

#include "icons.h"
#include "format.h"
#include "media_utils.h"
#include "views/ComposerPreviewPanel.h"
#include "views/composer_format.h"
#include "views/composer_preview.h"
#include "views/shortcut_registry.h"
#include "tk/i18n.h"
#include "tk/theme.h"

#include <tesseract/settings.h>
#include <tesseract/visual.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <cstdio>
#include <utility>

namespace tesseract::views
{

namespace
{

// Horizontal button-row layout is promoted to tesseract::visual so
// kMinWindowWidth can be derived from the same numbers — see visual.h.
constexpr float kComposeBarPadX = tesseract::visual::kComposeBarPadX;
constexpr float kComposeBarPadY = 8.0f;
constexpr float kButtonSide = tesseract::visual::kComposeButtonSide;
constexpr float kComposeBarGap = tesseract::visual::kComposeBarGap;
// Vertical padding so the emoji/sticker/mic/send buttons — and the text
// area (see text_area_rect_ below) — float within the compose card instead
// of touching its top/bottom edges.
constexpr float kComposeBtnPadY = tesseract::visual::kComposeButtonPadY; // 4
constexpr float kRemoveBtnSide = 24.0f;
constexpr float kRemoveBtnInset = 4.0f;
constexpr float kComposeCardRadius = tesseract::visual::kRadiusSM;
constexpr float kPreviewPad = 4.0f;      // around the formatting preview
constexpr float kPreviewMaxShare = 0.3f; // of the room's height
constexpr int kPreviewHideDelayMs = 400; // no jump while a marker is edited
constexpr float kToolbarH = 30.0f;       // formatting button row
constexpr float kFormatBtnSide = 26.0f;

struct FormatAction
{
    ShortcutId id;
    ComposerFormat format;
    std::span<const std::uint8_t> icon;
};
// The order of the buttons, left to right.
constexpr FormatAction kFormats[] = {
    {ShortcutId::ComposerBold, ComposerFormat::Bold, kBoldSvg},
    {ShortcutId::ComposerItalic, ComposerFormat::Italic, kItalicSvg},
    {ShortcutId::ComposerStrikethrough, ComposerFormat::Strikethrough, kStrikethroughSvg},
    {ShortcutId::ComposerInlineCode, ComposerFormat::InlineCode, kCodeSvg},
    {ShortcutId::ComposerCodeBlock, ComposerFormat::CodeBlock, kCodeBlockSvg},
    {ShortcutId::ComposerLink, ComposerFormat::Link, kLinkSvg},
    {ShortcutId::ComposerQuote, ComposerFormat::Quote, kQuoteSvg},
};
// Icon size for the emoji/sticker/mic SVG glyphs — fits inside the 40×40
// button with an 8px margin. Shared between construction (set_icon) and
// paint() (mic's dynamic recording-state SVG swap).
constexpr float kIconPx = 24.0f;

// Compose-bar background matches the timeline/room-header chrome so the
// bar reads as a continuation of the room surface rather than a distinct
// strip.
inline tk::Color bar_bg(const tk::Theme& t)
{
    return t.palette.chrome_bg;
}
inline tk::Color card_bg(const tk::Theme& t)
{
    return t.palette.compose_card_bg;
}

// Spaces, tabs and line breaks only. The send button and the reply/edit
// send paths both treat such text as empty.
inline bool is_blank_text(const std::string& text)
{
    return std::all_of(text.begin(), text.end(),
                       [](char c)
                       {
                           return c == ' ' || c == '\t' || c == '\n' || c == '\r';
                       });
}

// True while a queued video or audio attachment is still reading its metadata.
inline bool any_loading(const std::vector<ComposeBar::PendingAttachment>& pending)
{
    return std::any_of(pending.begin(), pending.end(),
                       [](const ComposeBar::PendingAttachment& pa)
                       {
                           return pa.loading;
                       });
}

} // namespace

std::string ComposeBar::make_filename(const std::string& mime)
{
    using namespace std::chrono;
    // UTC, not local time: the name is sent in the event, and a local clock
    // would reveal the sender's UTC offset against the server timestamp.
    auto now = system_clock::now();
    std::time_t tt = system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &tt);
#else
    gmtime_r(&tt, &tm);
#endif
    char buf[64];
    std::snprintf(buf, sizeof(buf), "clipboard-%04d%02d%02d-%02d%02d%02d", tm.tm_year + 1900,
                  tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    std::string ext = "bin";
    if (mime == "image/png")
    {
        ext = "png";
    }
    else if (mime == "image/jpeg")
    {
        ext = "jpg";
    }
    else if (mime == "image/webp")
    {
        ext = "webp";
    }
    else if (mime == "image/bmp")
    {
        ext = "bmp";
    }
    else if (mime == "image/gif")
    {
        ext = "gif";
    }
    return std::string(buf) + "." + ext;
}

class ComposeBar::ComposerTextArea : public tk::TextArea
{
protected:
    using tk::TextArea::TextArea; // inherit TextArea(float min_height)
    TK_WIDGET_FACTORY_FRIEND(ComposerTextArea)

public:
    // Pushed by ComposeBar::arrange() every relayout, once compose_card_rect_
    // is recomputed — see that call site for why the whole card (not just
    // this field's own narrow text-column bounds) should read as the focus
    // target.
    void set_card_rect(tk::Rect rect, float radius)
    {
        card_rect_ = rect;
        card_radius_ = radius;
    }

    // The compose text field's keyboard-focus ring traces the whole
    // compose card's rounded-rect outline (matching its static border)
    // instead of this widget's own narrow bounds — the composer should
    // read as one focused unit. The emoji/sticker/mic/send buttons are
    // plain tk::Buttons and keep the base Widget::paint_own_focus_ring
    // default (their own individual ring), unaffected by this override.
    void paint_own_focus_ring(tk::PaintCtx& ctx) override
    {
        tk::paint_focus_ring(ctx, card_rect_, card_radius_);
    }

private:
    tk::Rect card_rect_{};
    float card_radius_ = 4.0f;
};

tk::TextArea* ComposeBar::text_area() const
{
    return text_area_;
}

ComposeBar::ComposeBar()
{
    preview_ = add_child(tk::create_widget<ComposerPreviewPanel>(this));
    preview_->set_visible(false);

    if (host())
    {
        // min_height=1: this widget's own [kMinHeight, kMaxHeight] auto-grow
        // clamp (via recompute_height()) already sizes text_area_rect_
        // correctly — TextArea's own min-height floor must not additionally
        // stretch the control past the (possibly smaller) rect arrange()
        // computes below.
        auto ta = tk::create_widget<ComposerTextArea>(this, 1.0f);
        // Opt out of TextArea's default 2px overlay inset: the composer
        // already insets text_area_rect_ a full kComposeBarPadX inside the
        // card and clips the area's paint to the card (see arrange()/
        // paint()), and recompute_height() sizes the rect to the control's
        // exact natural height — a vertical inset here would clip the last
        // line.
        ta->set_overlay_inset(0.0f);
        ta->set_font_role(tk::FontRole::Body);
        ta->set_placeholder(tk::tr("Message\xe2\x80\xa6"));
        // tk::TextArea requests its own relayout internally on height
        // changes — this only needs to track the natural height for
        // recompute_height()'s own [kMinHeight, kMaxHeight] clamp.
        ta->set_on_height_changed(
            [this](float h)
            {
                set_text_area_natural_height(h);
            });
        ta->set_on_image_paste(
            [this](std::vector<std::uint8_t> bytes, std::string mime)
            {
                add_pending_image(std::move(bytes), std::move(mime));
            });
        ta->set_on_file_paste(
            [this](std::vector<tk::FileDropPayload> files)
            {
                if (on_file_paste)
                {
                    on_file_paste(std::move(files));
                }
            });
        ta->set_on_shortcut(
            [this](const tk::KeyEvent& event, bool run)
            {
                return handle_format_shortcut(event, run);
            });
        text_area_ = add_child(std::move(ta));
    }

    static_assert(std::size(kFormats) == kFormatCount);
    for (std::size_t i = 0; i < kFormatCount; ++i)
    {
        auto b = tk::create_widget<tk::Button>(this, std::string{}, std::function<void()>{},
                                               tk::Button::Variant::Icon);
        b->set_on_click(
            [this, format = kFormats[i].format]
            {
                format_selection_(format);
                if (text_area_)
                {
                    text_area_->set_focused(true);
                }
            });
        b->set_icon(kFormats[i].icon, 16.0f);
        b->set_min_size({kFormatBtnSide, kFormatBtnSide});
        b->set_accessible_name(tk::tr(shortcut(kFormats[i].id).description));
        // A click must not take the text field's focus or selection.
        b->set_focus_on_click(false);
        b->set_visible(false);
        format_btns_[i] = add_child(std::move(b));
    }

    auto emoji = tk::create_widget<tk::Button>(
        this,
        // U+1F600 GRINNING FACE. We keep the glyph as the Button's label
        // (even though Icon variant doesn't paint it) so test scaffolding
        // that scans buttons by label can still find it; the visible icon
        // is the SVG set via set_icon() below, self-painted by the button.
        std::string("\xF0\x9F\x98\x80"), std::function<void()>{}, tk::Button::Variant::Icon);
    emoji->set_on_click(
        [this]
        {
            if (on_emoji)
            {
                on_emoji(emoji_rect_);
            }
        });
    emoji->set_min_size({kButtonSide, kButtonSide});
    emoji->set_icon(kEmojiSvg, kIconPx);
    emoji->set_accessible_name(tk::tr("Emoji"));
    emoji_btn_ = add_child(std::move(emoji));

    // Sticker button. Glyph: U+1F5BC FE0F FRAMED PICTURE — distinct from
    // the emoji face so the two icons are visually unambiguous. Same
    // Icon variant + self-painted SVG icon as the emoji button.
    auto sticker =
        tk::create_widget<tk::Button>(this, std::string("\xF0\x9F\x96\xBC\xEF\xB8\x8F"),
                                      std::function<void()>{}, tk::Button::Variant::Icon);
    sticker->set_on_click(
        [this]
        {
            if (on_sticker)
            {
                on_sticker(sticker_rect_);
            }
        });
    sticker->set_min_size({kButtonSide, kButtonSide});
    sticker->set_icon(kStickerSvg, kIconPx);
    sticker->set_accessible_name(tk::tr("Stickers"));
    sticker_btn_ = add_child(std::move(sticker));

    auto send = tk::create_widget<tk::BusyButton>(this, tk::tr("Send"), std::function<void()>{},
                                                  tk::Button::Variant::Primary);
    send->set_on_click(
        [this]
        {
            trigger_send();
        });
    send->set_min_size({kButtonSide, kButtonSide});
    send->set_icon(kSendSvg, kIconPx);
    send->set_accessible_name(tk::tr("Send"));
    send_btn_ = add_child(std::move(send));

    {
        auto b = tk::create_widget<tk::Button>(this, std::string("\xF0\x9F\x8E\x99"),
                                               std::function<void()>{}, tk::Button::Variant::Icon);
        b->set_on_click(
            [this]
            {
                if (on_mic_clicked)
                {
                    on_mic_clicked();
                }
            });
        b->set_min_size({kButtonSide, kButtonSide});
        b->set_icon(kMicSvg, kIconPx); // recording_ starts false — see paint()
        // Kept in sync with recording_ in set_recording() below — same
        // strings already used for this button's hover tooltip, so the
        // accessible name and the sighted tooltip never say different
        // things.
        b->set_accessible_name(tk::tr("Voice message"));
        mic_btn_ = add_child(std::move(b));
    }

    auto remove = tk::create_widget<tk::Button>(this,
                                                // ✕ small (U+2715)
                                                std::string("\xE2\x9C\x95"),
                                                std::function<void()>{}, tk::Button::Variant::Icon);
    remove->set_on_click(
        [this]
        {
            clear_pending();
        });
    remove->set_min_size({kRemoveBtnSide, kRemoveBtnSide});
    remove->set_visible(false);
    remove->set_accessible_name(tk::tr("Remove attachment"));
    remove_btn_ = add_child(std::move(remove));

    auto make_cancel = [this](std::string name, float icon_px, std::function<void()> on_click)
    {
        auto b = tk::create_widget<tk::Button>(this, std::string{}, std::move(on_click),
                                               tk::Button::Variant::Icon);
        b->set_icon(kCloseSvg, icon_px);
        b->set_accessible_name(std::move(name));
        b->set_visible(false);
        return add_child(std::move(b));
    };
    edit_cancel_btn_ = make_cancel(tk::tr("Cancel editing"), 14.0f,
                                   [this]
                                   {
                                       clear_editing();
                                       if (on_edit_cancelled)
                                       {
                                           on_edit_cancelled();
                                       }
                                   });
    reply_cancel_btn_ = make_cancel(tk::tr("Cancel reply"), 14.0f,
                                    [this]
                                    {
                                        clear_reply();
                                    });
    voice_cancel_btn_ = make_cancel(tk::tr("Cancel recording"), 16.0f,
                                    [this]
                                    {
                                        if (on_cancel_voice)
                                        {
                                            on_cancel_voice();
                                        }
                                    });

    refresh_send_enabled();
}

bool ComposeBar::text_area_focused() const
{
    return text_area_ && host() && host()->focused_widget() == text_area_;
}

bool ComposeBar::handle_format_shortcut(const tk::KeyEvent& event, bool run)
{
    // The platform's own command key only: Ctrl+B and Ctrl+E move the caret
    // on macOS.
    const bool mac = tk::current_platform() == tk::Platform::MacOS;
    if (!text_area_ || recording_ || !(mac ? event.meta : event.ctrl))
    {
        return false;
    }
    for (const auto& [id, format, icon] : kFormats)
    {
        if (!matches(id, event))
        {
            continue;
        }
        if (run)
        {
            format_selection_(format);
        }
        return true;
    }
    return false;
}

void ComposeBar::format_selection_(ComposerFormat format)
{
    if (!text_area_)
    {
        return;
    }
    const auto [start, end] = text_area_->selection_byte_range();
    const auto result = composer_format(text_area_->text(), start, end, format);
    if (result.edits.empty())
    {
        return;
    }

    // Without pills the whole change is one replacement, and so one undo step
    // everywhere. With pills the edits stay separate, around them.
    const auto draft = text_area_->composer_draft();
    const bool has_pills = std::any_of(draft.begin(), draft.end(),
                                       [](const tesseract::MentionSeg& seg)
                                       {
                                           return seg.kind != tesseract::MentionSeg::Kind::Text;
                                       });
    text_area_->begin_edit_group();
    if (has_pills)
    {
        for (const auto& edit : result.edits)
        {
            text_area_->replace_range(edit.start, edit.end, edit.text);
        }
    }
    else
    {
        // Edits come in descending order.
        const int from = result.edits.back().start;
        const int to = result.edits.front().end;
        std::string span = text_area_->text().substr(from, to - from);
        for (const auto& edit : result.edits)
        {
            span.replace(edit.start - from, edit.end - edit.start, edit.text);
        }
        text_area_->replace_range(from, to, span);
    }
    text_area_->end_edit_group();
    text_area_->set_selection_byte_range(result.sel_start, result.sel_end);
}

float ComposeBar::wanted_toolbar_h_() const
{
    return tesseract::Settings::instance().show_formatting_buttons && !recording_ ? kToolbarH
                                                                                  : 0.0f;
}

void ComposeBar::trigger_send()
{
    if (recording_)
    {
        return;
    }
    // A video or audio attachment goes out only once its metadata is in.
    // Enter reaches here without the send button's enabled state, so check again.
    if (any_loading(pending_))
    {
        return;
    }
    // An edit comes first: what is attached waits for the next message.
    if (!has_editing() && pending_.size() == 1)
    {
        std::string reply_id = reply_event_id_;
        PendingAttachment& pa = pending_.front();
        if (pa.kind == PendingAttachment::Kind::Image)
        {
            if (on_send_image)
            {
                // Snapshot scalar fields before moves (evaluation order unspecified).
                std::uint32_t w = pa.width;
                std::uint32_t h = pa.height;
                bool anim = pa.is_animated;
                on_send_image(std::move(pa.bytes), std::move(pa.mime), std::move(pa.filename),
                              current_text_, w, h, anim, std::move(reply_id));
            }
        }
        else if (pa.kind == PendingAttachment::Kind::Video)
        {
            if (on_send_video)
            {
                std::uint32_t w = pa.width;
                std::uint32_t h = pa.height;
                std::uint32_t tw = pa.thumb_width;
                std::uint32_t th = pa.thumb_height;
                std::uint64_t dur = pa.duration_ms;
                on_send_video(std::move(pa.bytes), std::move(pa.mime), std::move(pa.filename),
                              current_text_, w, h, std::move(pa.thumb_bytes_raw), tw, th, dur,
                              std::move(reply_id));
            }
        }
        else if (pa.kind == PendingAttachment::Kind::Audio)
        {
            if (on_send_audio)
            {
                std::uint64_t dur = pa.duration_ms;
                on_send_audio(std::move(pa.bytes), std::move(pa.mime), std::move(pa.filename),
                              current_text_, dur, std::move(reply_id));
            }
        }
        else
        {
            if (on_send_file)
            {
                on_send_file(std::move(pa.bytes), std::move(pa.mime), std::move(pa.filename),
                             current_text_, std::move(reply_id));
            }
        }
        pending_.clear();
        chip_rects_.clear();
        chip_remove_rects_.clear();
        file_name_layout_.reset();
        file_size_layout_.reset();
        file_layout_key_.clear();
        clear_reply();
        recompute_height();
        if (remove_btn_)
        {
            remove_btn_->set_visible(false);
        }
        refresh_send_enabled();
        if (on_size_changed)
        {
            on_size_changed();
        }
    }
    else if (!has_editing() && pending_.size() >= 2)
    {
        std::string reply_id = reply_event_id_;
        std::vector<PendingAttachment> items = std::move(pending_);
        pending_.clear();
        chip_rects_.clear();
        chip_remove_rects_.clear();
        file_name_layout_.reset();
        file_size_layout_.reset();
        file_layout_key_.clear();
        clear_reply();
        recompute_height();
        refresh_send_enabled();
        if (on_size_changed)
        {
            on_size_changed();
        }
        if (on_send_gallery)
        {
            on_send_gallery(std::move(items), current_text_, std::move(reply_id));
        }
    }
    else if (has_editing())
    {
        // Blank text is not sent as a message edit. Keep edit mode so the
        // user is not dropped out of it without a send. A caption may be cleared.
        if (!edit_is_caption_ && is_blank_text(current_text_))
        {
            return;
        }
        std::string ev = edit_event_id_;
        std::string text = current_text_;
        bool is_caption = edit_is_caption_;
        clear_editing();
        if (on_send_edit)
        {
            on_send_edit(ev, text, is_caption);
        }
    }
    else if (has_reply())
    {
        // Same as an edit: blank text keeps reply mode rather than exiting it.
        if (is_blank_text(current_text_))
        {
            return;
        }
        std::string id = reply_event_id_;
        std::string text = current_text_;
        clear_reply();
        if (on_send_reply)
        {
            on_send_reply(id, text);
        }
    }
    else
    {
        if (on_send)
        {
            on_send(current_text_);
        }
    }
}

void ComposeBar::set_text_area_natural_height(float h)
{
    text_area_natural_ = h;
    recompute_height();
}

void ComposeBar::recompute_height()
{
    float text_h = std::clamp(text_area_natural_ + kComposeBarPadY * 2 + kComposeBtnPadY * 2,
                              kMinHeight, kMaxHeight);
    float top_h = 0.0f;
    if (has_editing())
    {
        top_h = kEditBandH + kEditBandGap;
    }
    else if (has_reply())
    {
        top_h = kReplyBandH + kReplyBandGap;
    }
    float band_h = 0.0f;
    if (pending_.size() == 1)
    {
        const PendingAttachment& pa = pending_.front();
        if (pa.kind == PendingAttachment::Kind::File || pa.kind == PendingAttachment::Kind::Audio ||
            (pa.kind == PendingAttachment::Kind::Video && !pa.preview &&
             pa.thumb_bytes_raw.empty()))
        {
            // Image/video-with-thumbnail float above the bar (no extra height).
            // Chips (file, audio, loading video) push the bar up instead.
            band_h = kFileBandH + kPreviewBandGap;
        }
    }
    // Multi-attachment mode (pending_.size() >= 2) always floats above the
    // bar like the image/thumbnailed-video case — band_h stays 0.
    // arrange() insets the first band kComposeBarPadY from the bar's top edge; add
    // that offset once when any band is present so natural_height_ matches
    // the full space that arrange() actually consumes.
    float total_bands = top_h + band_h;
    natural_height_ = text_h + total_bands + (total_bands > 0.0f ? kComposeBarPadY : 0.0f) +
                      preview_h_ + toolbar_h_;
}

void ComposeBar::set_reply_to(std::string event_id, std::string sender_name,
                              std::string body_preview)
{
    reply_event_id_ = std::move(event_id);
    reply_sender_name_ = std::move(sender_name);
    // Collapse newlines to spaces: the reply band has a fixed height, so a
    // multiline original message must render as a single ellipsized line.
    for (char& c : body_preview)
    {
        if (c == '\n' || c == '\r')
        {
            c = ' ';
        }
    }
    reply_body_preview_ = std::move(body_preview);
    // The other half of set_editing's rule. The text is the edited message's,
    // so it goes too, as when the edit is cancelled.
    if (has_editing())
    {
        clear_editing();
        set_text({});
    }
    refresh_preview_();
    notify_size_changed_();
}

void ComposeBar::clear_reply()
{
    if (reply_event_id_.empty())
    {
        return;
    }
    reply_event_id_.clear();
    reply_sender_name_.clear();
    reply_body_preview_.clear();
    reply_band_rect_ = {};
    reply_cancel_rect_ = {};
    refresh_preview_();
    notify_size_changed_();
}

void ComposeBar::set_editing(std::string event_id, bool is_caption)
{
    // Edit mode and reply mode are mutually exclusive — silently drop reply.
    reply_event_id_.clear();
    reply_sender_name_.clear();
    reply_body_preview_.clear();
    reply_band_rect_ = {};
    reply_cancel_rect_ = {};

    edit_event_id_ = std::move(event_id);
    edit_is_caption_ = is_caption;
    refresh_preview_();
    notify_size_changed_();
}

void ComposeBar::clear_editing()
{
    if (edit_event_id_.empty())
    {
        return;
    }
    edit_event_id_.clear();
    edit_is_caption_ = false;
    edit_band_rect_ = {};
    edit_cancel_rect_ = {};
    refresh_preview_();
    notify_size_changed_();
}

void ComposeBar::set_current_text(std::string text)
{
    current_text_ = std::move(text);
    refresh_send_enabled();
    refresh_preview_();
}

void ComposeBar::set_text(std::string text)
{
    if (text_area_)
    {
        text_area_->set_text(text);
        text_area_->set_cursor_byte_pos(static_cast<int>(text.size()));
    }
    set_current_text(std::move(text));
}

void ComposeBar::focus()
{
    if (text_area_)
    {
        text_area_->set_focused(true);
    }
}

void ComposeBar::on_theme_changed(const tk::Theme& t)
{
    // Declared once on ComposeBar itself so text_area_ (and anything else
    // nested under it) inherits the exact color already painted behind it
    // (compose_card_rect_'s fill — see paint()) via Widget::background_color().
    set_background_color(card_bg(t));
    if (text_area_)
    {
        text_area_->set_text_color(t.palette.text_primary);
        text_area_->set_mention_colors({t.palette.accent, t.palette.text_on_accent,
                                        t.palette.avatar_initials_bg,
                                        t.palette.avatar_initials_text});
    }
}

void ComposeBar::set_send_busy(bool busy)
{
    if (!send_btn_ || send_btn_->busy() == busy)
    {
        return;
    }
    send_btn_->set_busy(busy);
    send_btn_->set_accessible_name(busy ? tk::tr("Sending\xe2\x80\xa6") : tk::tr("Send"));
}

void ComposeBar::set_enabled(bool e)
{
    if (e != enabled())
    {
        tk::Widget::set_enabled(e);
        if (emoji_btn_)
        {
            emoji_btn_->set_enabled(e);
        }
        if (sticker_btn_)
        {
            sticker_btn_->set_enabled(e);
        }
        if (remove_btn_)
        {
            remove_btn_->set_enabled(e);
        }
        refresh_send_enabled();
    }
}

void ComposeBar::set_mic_available(bool available)
{
    if (mic_available_ == available)
    {
        return;
    }
    mic_available_ = available;
    if (mic_btn_)
    {
        mic_btn_->set_visible(available);
    }
    recompute_height();
    if (on_size_changed)
    {
        on_size_changed();
    }
}

std::size_t ComposeBar::first_waveform_bar(std::size_t count, float width)
{
    const auto fit = static_cast<std::size_t>(std::max(0.0f, width + 2.0f) / 5.0f); // 3 + 2 gap
    return count > fit ? count - fit : 0;
}

void ComposeBar::set_recording(bool recording)
{
    if (recording_ == recording)
    {
        return;
    }
    recording_ = recording;
    if (recording)
    {
        waveform_samples_.clear();
        recording_start_ms_ =
            static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                           std::chrono::steady_clock::now().time_since_epoch())
                                           .count());
    }
    if (mic_btn_)
    {
        // Same strings as this button's hover tooltip (see the tooltip
        // dispatch further down) — accessible name and sighted tooltip
        // must never say different things.
        mic_btn_->set_accessible_name(recording_ ? tk::tr("Stop recording")
                                                 : tk::tr("Voice message"));
    }
    elapsed_layout_.reset();
    // Fire on_size_changed so the host relayouts and updates the NativeTextArea
    // visibility (hidden while recording, restored when done).
    if (on_size_changed)
    {
        on_size_changed();
    }
}

void ComposeBar::push_amplitude(std::uint16_t amplitude)
{
    if (!recording_)
    {
        return;
    }
    if (waveform_samples_.size() >= kMaxWaveformSamples)
    {
        waveform_samples_.erase(waveform_samples_.begin());
    }
    waveform_samples_.push_back(amplitude);
    // Visual-only change: host repaints on next cycle.
}

void ComposeBar::add_pending_image(std::vector<std::uint8_t> bytes, std::string mime,
                                   std::string filename, bool is_animated)
{
    if (pending_.size() >= kMaxAttachments)
    {
        return;
    }
    PendingAttachment pa;
    pa.kind = PendingAttachment::Kind::Image;
    pa.bytes = std::move(bytes);
    pa.mime = std::move(mime);
    pa.filename = filename.empty() ? make_filename(pa.mime) : std::move(filename);
    pa.is_animated = is_animated;
    pa.gen = ++pending_gen_;
    pending_.push_back(std::move(pa));
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    // Dimensions + preview are filled in lazily on the next arrange()
    // pass (we don't have a CanvasFactory here).
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(pending_.size() == 1);
    }
    refresh_send_enabled();
    refresh_preview_();
    if (on_size_changed)
    {
        on_size_changed();
    }
}

void ComposeBar::add_pending_file(std::vector<std::uint8_t> bytes, std::string mime,
                                  std::string filename)
{
    if (pending_.size() >= kMaxAttachments)
    {
        return;
    }
    PendingAttachment pa;
    pa.kind = PendingAttachment::Kind::File;
    pa.bytes = std::move(bytes);
    pa.mime = std::move(mime);
    pa.filename = std::move(filename);
    pa.gen = ++pending_gen_;
    pending_.push_back(std::move(pa));
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(pending_.size() == 1);
    }
    refresh_send_enabled();
    if (on_size_changed)
    {
        on_size_changed();
    }
    refresh_preview_();
}

void ComposeBar::add_pending_video(std::vector<std::uint8_t> bytes, std::string mime,
                                   std::string filename)
{
    if (pending_.size() >= kMaxAttachments)
    {
        return;
    }
    PendingAttachment pa;
    pa.kind = PendingAttachment::Kind::Video;
    pa.loading = true;
    pa.bytes = std::move(bytes);
    pa.mime = std::move(mime);
    pa.filename = std::move(filename);
    pa.gen = ++pending_gen_;
    pending_.push_back(std::move(pa));
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    video_badge_layout_.reset();
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(pending_.size() == 1);
    }
    refresh_send_enabled();
    if (on_size_changed)
    {
        on_size_changed();
    }
    refresh_preview_();
}

void ComposeBar::add_pending_audio(std::vector<std::uint8_t> bytes, std::string mime,
                                   std::string filename)
{
    if (pending_.size() >= kMaxAttachments)
    {
        return;
    }
    PendingAttachment pa;
    pa.kind = PendingAttachment::Kind::Audio;
    pa.loading = true;
    pa.bytes = std::move(bytes);
    pa.mime = std::move(mime);
    pa.filename = std::move(filename);
    pa.gen = ++pending_gen_;
    pending_.push_back(std::move(pa));
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(pending_.size() == 1);
    }
    refresh_send_enabled();
    if (on_size_changed)
    {
        on_size_changed();
    }
    refresh_preview_();
}

bool ComposeBar::apply_media_info(std::vector<PendingAttachment>& items, const MediaInfo& info)
{
    auto it = std::find_if(items.begin(), items.end(),
                           [&](const PendingAttachment& pa)
                           {
                               return pa.gen == info.pending_gen;
                           });
    if (it == items.end())
    {
        return false;
    }
    PendingAttachment& pa = *it;
    switch (pa.kind)
    {
    case PendingAttachment::Kind::Video:
        pa.width = info.video_w;
        pa.height = info.video_h;
        pa.thumb_bytes_raw = info.thumb_bytes;
        pa.thumb_width = info.thumb_w;
        pa.thumb_height = info.thumb_h;
        pa.duration_ms = info.duration_ms;
        pa.preview.reset();       // decoded lazily from thumb_bytes_raw in arrange()
        pa.decode_failed = false; // new bytes deserve a fresh decode attempt
        break;
    case PendingAttachment::Kind::Audio:
        pa.duration_ms = info.duration_ms;
        break;
    case PendingAttachment::Kind::Image:
        pa.is_animated = info.is_animated;
        break;
    default:
        break;
    }
    pa.loading = false;
    return true;
}

void ComposeBar::update_pending_attachment(const MediaInfo& info)
{
    if (!apply_media_info(pending_, info))
    {
        // Removed meanwhile, or parked in a draft.
        if (on_parked_attachment_info)
        {
            on_parked_attachment_info(info);
        }
        return;
    }
    file_name_layout_.reset(); // force duration text re-layout
    file_size_layout_.reset();
    file_layout_key_.clear();
    refresh_send_enabled(); // Send was held while this item was loading
    notify_size_changed_();
}

void ComposeBar::clear_pending()
{
    if (pending_.empty())
    {
        return;
    }
    ++pending_gen_;
    pending_.clear();
    chip_rects_.clear();
    chip_remove_rects_.clear();
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(false);
    }
    refresh_send_enabled();
    if (on_size_changed)
    {
        on_size_changed();
    }
    refresh_preview_();
}

std::vector<ComposeBar::PendingAttachment> ComposeBar::take_pending()
{
    if (pending_.empty())
    {
        return {};
    }
    std::vector<PendingAttachment> taken = std::move(pending_);
    // A moved-from vector is left in an unspecified (but valid) state, so
    // force it back to a well-defined empty one before resetting the rest
    // of the pending UI/cache state below (mirrors clear_pending(), but
    // that early-returns on an already-empty pending_).
    pending_.clear();
    ++pending_gen_;
    chip_rects_.clear();
    chip_remove_rects_.clear();
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(false);
    }
    refresh_send_enabled();
    if (on_size_changed)
    {
        on_size_changed();
    }
    refresh_preview_();
    return taken;
}

void ComposeBar::restore_pending(std::vector<PendingAttachment> attachments)
{
    if (attachments.empty())
    {
        return;
    }
    ++pending_gen_;
    pending_ = std::move(attachments);
    // Ones rebuilt from a refused send have no id; decodes are matched by it.
    for (auto& pa : pending_)
    {
        if (pa.gen == 0)
        {
            pa.gen = ++pending_gen_;
        }
    }
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    video_badge_layout_.reset();
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(pending_.size() == 1);
    }
    refresh_send_enabled();
    if (on_size_changed)
    {
        on_size_changed();
    }
    refresh_preview_();
}

void ComposeBar::remove_pending(std::size_t index)
{
    if (index >= pending_.size())
    {
        return;
    }
    pending_.erase(pending_.begin() + static_cast<std::ptrdiff_t>(index));
    chip_rects_.clear();
    chip_remove_rects_.clear();
    file_name_layout_.reset();
    file_size_layout_.reset();
    file_layout_key_.clear();
    recompute_height();
    if (remove_btn_)
    {
        remove_btn_->set_visible(pending_.size() == 1);
    }
    refresh_send_enabled();
    if (on_size_changed)
    {
        on_size_changed();
    }
    refresh_preview_();
}

void ComposeBar::notify_size_changed_()
{
    recompute_height();
    if (on_size_changed)
    {
        on_size_changed();
    }
}

void ComposeBar::rebuild_chip_layouts_(tk::LayoutCtx& ctx, const std::string& key,
                                       const std::string& secondary_text)
{
    // Room for the chip's padding and its remove button.
    const float name_w = std::max(0.0f, preview_band_rect_.w - 64.0f);
    if (file_layout_key_ == key && file_layout_w_ == name_w)
    {
        return;
    }
    file_layout_w_ = name_w;
    tk::TextStyle name_style{};
    name_style.role = tk::FontRole::Body;
    name_style.trim = tk::TextTrim::Ellipsis;
    name_style.max_width = name_w;
    file_name_layout_ = ctx.factory.build_text(pending_.front().filename, name_style);
    tk::TextStyle size_style{};
    size_style.role = tk::FontRole::Small;
    file_size_layout_ = ctx.factory.build_text(secondary_text, size_style);
    file_layout_key_ = key;
}

void ComposeBar::paint_two_line_chip_(tk::PaintCtx& ctx) const
{
    if (!file_name_layout_ || !file_size_layout_)
    {
        return;
    }
    constexpr float kChipPadX = 12.0f;
    float text_x = preview_band_rect_.x + kChipPadX;
    tk::Size name_sz = file_name_layout_->measure();
    tk::Size size_sz = file_size_layout_->measure();
    float total_h = name_sz.h + size_sz.h;
    float ty = preview_band_rect_.y + (preview_band_rect_.h - total_h) * 0.5f;
    ctx.canvas.draw_text(*file_name_layout_, {text_x, ty}, ctx.theme.palette.text_primary);
    ctx.canvas.draw_text(*file_size_layout_, {text_x, ty + name_sz.h},
                         ctx.theme.palette.text_secondary);
}

void ComposeBar::paint_gallery_chips_(tk::PaintCtx& ctx) const
{
    for (std::size_t i = 0; i < pending_.size() && i < chip_rects_.size(); ++i)
    {
        const PendingAttachment& pa = pending_[i];
        const tk::Rect& cell = chip_rects_[i];

        ctx.canvas.fill_rounded_rect(cell, 6.0f, card_bg(ctx.theme));
        {
            tk::ClipScope clip(ctx.canvas, cell, 6.0f);
            if (pa.preview)
            {
                tk::Size fitted =
                    fit_media(static_cast<float>(pa.preview->width()),
                              static_cast<float>(pa.preview->height()), cell.w, cell.h);
                tk::Rect dst{cell.x + (cell.w - fitted.w) * 0.5f,
                             cell.y + (cell.h - fitted.h) * 0.5f, fitted.w, fitted.h};
                ctx.canvas.draw_image(*pa.preview, dst);
            }
            else
            {
                // File/audio (no thumbnail) or an image/video whose decode
                // hasn't landed yet — a short kind glyph beats an empty cell.
                std::string glyph = pa.kind == PendingAttachment::Kind::Audio  ? tk::tr("Audio")
                                    : pa.kind == PendingAttachment::Kind::File ? tk::tr("File")
                                                                               : "…";
                tk::TextStyle st{};
                st.role = tk::FontRole::Small;
                if (auto lo = ctx.factory.build_text(glyph, st))
                {
                    tk::Size sz = lo->measure();
                    ctx.canvas.draw_text(
                        *lo, {cell.x + (cell.w - sz.w) * 0.5f, cell.y + (cell.h - sz.h) * 0.5f},
                        ctx.theme.palette.text_muted);
                }
            }
            if (pa.kind == PendingAttachment::Kind::Video)
            {
                tk::TextStyle ts{};
                ts.role = tk::FontRole::Small;
                if (auto lo = ctx.factory.build_text("\xe2\x96\xb6", ts)) // ▶
                {
                    tk::Size sz = lo->measure();
                    tk::Rect badge{cell.x + (cell.w - sz.w) * 0.5f - 6.0f,
                                   cell.y + (cell.h - sz.h) * 0.5f - 3.0f, sz.w + 12.0f,
                                   sz.h + 6.0f};
                    ctx.canvas.fill_rounded_rect(badge, 5.0f, tk::Color::rgba(0, 0, 0, 140));
                    ctx.canvas.draw_text(
                        *lo, {cell.x + (cell.w - sz.w) * 0.5f, cell.y + (cell.h - sz.h) * 0.5f},
                        tk::Color::rgba(255, 255, 255, 220));
                }
            }
        }

        // Per-chip × remove badge, top-right corner (a real Button).
        if (i < chip_remove_btns_.size() && chip_remove_btns_[i]->visible())
        {
            chip_remove_btns_[i]->paint(ctx);
        }
    }
}

void ComposeBar::refresh_send_enabled()
{
    if (!send_btn_)
    {
        return;
    }
    const bool any_text = !is_blank_text(current_text_);
    send_btn_->set_enabled(enabled_ && !any_loading(pending_) && (any_text || !pending_.empty()));
}

void ComposeBar::show_preview_(bool show)
{
    ++preview_hide_gen_;
    preview_hide_pending_ = false;
    if (preview_wanted_ == show)
    {
        return;
    }
    preview_wanted_ = show;
    if (!show)
    {
        preview_->set_visible(false);
        preview_h_ = 0.0f;
        recompute_height();
    }
}

void ComposeBar::preview_context_changed()
{
    refresh_preview_();
}

void ComposeBar::apply_settings()
{
    toolbar_h_ = wanted_toolbar_h_();
    preview_->list()->on_display_prefs_changed();
    refresh_preview_();
    notify_size_changed_();
}

void ComposeBar::refresh_preview_()
{
    const bool was_wanted = preview_wanted_;
    std::optional<ComposerPreview> model;
    PreviewContext who;
    if (tesseract::Settings::instance().show_composer_preview &&
        current_text_.find_first_not_of(" \t\r\n") != std::string::npos)
    {
        who = preview_context ? preview_context() : PreviewContext{};
        std::vector<tesseract::MentionSeg> draft;
        if (text_area_)
        {
            draft = text_area_->composer_draft();
        }
        if (tesseract::plain_composer_text(draft).empty())
        {
            tesseract::MentionSeg seg;
            seg.text = current_text_;
            draft = {std::move(seg)};
        }
        ComposerPreviewMode mode = ComposerPreviewMode::NewMessage;
        if (has_editing() || has_reply() || !pending_.empty() || !who.commands_apply)
        {
            mode = ComposerPreviewMode::Verbatim;
        }
        model = composer_preview(draft, mode);
    }

    if (!model || (!model->has_markdown && !preview_wanted_))
    {
        show_preview_(false);
    }
    else
    {
        MessageRowData row;
        row.kind = model->emote ? MessageRowData::Kind::Emote : MessageRowData::Kind::Text;
        row.event_id = "$composer-preview";
        row.sender = who.sender_id;
        row.sender_name = who.sender_name;
        row.sender_avatar_url = who.avatar_url;
        row.is_own = true;
        row.body = model->body;
        row.formatted_body = model->formatted_body;
        if (has_reply())
        {
            row.in_reply_to_id = reply_event_id_;
            row.in_reply_to_sender_name = reply_sender_name_;
            row.in_reply_to_body = reply_body_preview_;
        }
        preview_->set_message(std::move(row));

        if (model->has_markdown)
        {
            show_preview_(true);
        }
        else if (!preview_post_delayed)
        {
            show_preview_(false);
        }
        else if (!preview_hide_pending_)
        {
            preview_hide_pending_ = true;
            const std::uint64_t gen = ++preview_hide_gen_;
            preview_post_delayed(kPreviewHideDelayMs,
                                 [weak = tk::track(this), gen]
                                 {
                                     const auto self = weak.lock();
                                     if (!self)
                                     {
                                         return;
                                     }
                                     auto* bar = static_cast<ComposeBar*>(self.get());
                                     if (bar->preview_hide_gen_ == gen)
                                     {
                                         bar->show_preview_(false);
                                         bar->notify_size_changed_();
                                     }
                                 });
        }
    }

    // Content or visibility changed: the height is settled by the next layout.
    if (preview_wanted_ || was_wanted)
    {
        notify_size_changed_();
    }
}

tk::Size ComposeBar::measure(tk::LayoutCtx& ctx, tk::Size constraints)
{
    float h = 0.0f;
    if (preview_wanted_ && !recording_ && tesseract::Settings::instance().show_composer_preview)
    {
        const float cap = std::min(kPreviewMaxH, constraints.h * kPreviewMaxShare);
        const float w = std::max(0.0f, constraints.w - 2.0f * kComposeBarPadX);
        h = preview_->preferred_height(ctx, w, cap - kPreviewPad) + kPreviewPad;
    }
    preview_->set_visible(h > 0.0f);
    const float toolbar_h = wanted_toolbar_h_();
    if (h != preview_h_ || toolbar_h != toolbar_h_)
    {
        preview_h_ = h;
        toolbar_h_ = toolbar_h;
        recompute_height();
    }
    return {constraints.w, natural_height_};
}

void ComposeBar::decode_preview_(PendingAttachment& pa, tk::CanvasFactory& factory)
{
    const bool video = pa.kind == PendingAttachment::Kind::Video;
    if (!video && pa.kind != PendingAttachment::Kind::Image)
    {
        return;
    }
    const auto& bytes = video ? pa.thumb_bytes_raw : pa.bytes;
    if (pa.preview || pa.decode_failed || bytes.empty() || decoding_.contains(pa.gen))
    {
        return;
    }
    std::uint32_t& width = video ? pa.thumb_width : pa.width;
    std::uint32_t& height = video ? pa.thumb_height : pa.height;
    // Chip-sized: twenty full-resolution photos would hold about a gigabyte
    // of pixels while staged.
    constexpr int kMaxPx = static_cast<int>(kPreviewBandH) * 4;

    // The send needs the full size, which only the header gives without
    // decoding; a format it can't read is decoded here.
    const auto dims = tk::probe_image_dimensions(bytes);
    if (decode_preview_async && dims)
    {
        width = dims->width;
        height = dims->height;
        // A send can go before the decode answers, so turn a rotated photo now.
        if (tk::exif_swaps_axes(bytes))
        {
            std::swap(width, height);
        }
        decoding_.insert(pa.gen);
        decode_preview_async(
            bytes, kMaxPx,
            [self = std::weak_ptr<ComposeBar*>(self_), gen = pa.gen](std::unique_ptr<tk::Image> img)
            {
                if (auto bar = self.lock())
                {
                    (*bar)->on_preview_decoded_(gen, std::move(img));
                }
            });
        return;
    }

    auto img = factory.decode_image(std::span<const std::uint8_t>(bytes.data(), bytes.size()));
    if (!img)
    {
        pa.decode_failed = true;
        return;
    }
    width = static_cast<std::uint32_t>(img->width());
    height = static_cast<std::uint32_t>(img->height());
    auto scaled = factory.scale_image(*img, kMaxPx, kMaxPx);
    pa.preview = scaled ? std::move(scaled) : std::move(img);
}

void ComposeBar::on_preview_decoded_(std::uint32_t gen, std::unique_ptr<tk::Image> img)
{
    decoding_.erase(gen);
    for (auto& pa : pending_)
    {
        if (pa.gen != gen)
        {
            continue;
        }
        if (!img)
        {
            pa.decode_failed = true;
        }
        else
        {
            const bool video = pa.kind == PendingAttachment::Kind::Video;
            std::uint32_t& width = video ? pa.thumb_width : pa.width;
            std::uint32_t& height = video ? pa.thumb_height : pa.height;
            // The decoder applies a photo's rotation; the header doesn't.
            if ((img->width() > img->height() && width < height) ||
                (img->width() < img->height() && width > height))
            {
                std::swap(width, height);
            }
            pa.preview = std::move(img);
        }
        notify_size_changed_();
        return;
    }
}

void ComposeBar::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;

    // ── Decode the pending image lazily (now that we have a factory) ──
    // (single-attachment mode only — multi-attachment mode's small chip
    // grid decodes lazily per-cell in paint(), see paint_chip_thumbnail_)
    if (pending_.size() == 1)
    {
        PendingAttachment& pa = pending_.front();
        if (pa.kind == PendingAttachment::Kind::Image)
        {
            decode_preview_(pa, ctx.factory);
        }

        // ── Decode animated frames once is_animated is confirmed ────────
        if (pa.kind == PendingAttachment::Kind::Image && pa.is_animated && !pa.anim_preview)
        {
            constexpr int kMaxPx = static_cast<int>(kPreviewBandH) * 4;
            pa.anim_preview = ctx.factory.decode_animated_image(
                std::span<const std::uint8_t>(pa.bytes.data(), pa.bytes.size()), kMaxPx);
            if (pa.anim_preview)
            {
                pa.width = static_cast<std::uint32_t>(pa.anim_preview->width());
                pa.height = static_cast<std::uint32_t>(pa.anim_preview->height());
            }
        }

        // ── Video thumbnail, once extraction fills thumb_bytes_raw ──
        if (pa.kind == PendingAttachment::Kind::Video)
        {
            decode_preview_(pa, ctx.factory);
        }

        // ── Build (or refresh) cached text layouts for file/video/audio chips ──
        if (pa.kind == PendingAttachment::Kind::File)
        {
            std::string key = pa.filename + "|" + std::to_string(pa.bytes.size());
            rebuild_chip_layouts_(ctx, key,
                                  format_size(static_cast<std::uint64_t>(pa.bytes.size())));
        }

        // Video chip: filename + size (no thumbnail yet) or thumbnail (no chip).
        if (pa.kind == PendingAttachment::Kind::Video && !pa.preview)
        {
            std::string key = pa.filename + "|" + std::to_string(pa.bytes.size());
            std::string size_str = format_size(static_cast<std::uint64_t>(pa.bytes.size()));
            rebuild_chip_layouts_(ctx, key, pa.loading ? "…" : size_str);
        }

        // Audio chip: filename + duration (or "…" while loading).
        if (pa.kind == PendingAttachment::Kind::Audio)
        {
            std::string key =
                pa.filename + "|" + std::to_string(pa.duration_ms) + (pa.loading ? "L" : "");
            std::string dur_str;
            if (pa.loading)
            {
                dur_str = "…";
            }
            else if (pa.duration_ms > 0)
            {
                std::uint64_t secs = pa.duration_ms / 1000;
                char buf[48]; // worst case: two 20-digit uint64 fields + ':' + NUL
                std::snprintf(buf, sizeof(buf), "%llu:%02llu",
                              static_cast<unsigned long long>(secs / 60),
                              static_cast<unsigned long long>(secs % 60));
                dur_str = buf;
            }
            rebuild_chip_layouts_(ctx, key, dur_str);
        }
    }
    else if (pending_.size() >= 2)
    {
        // Multi-attachment mode: decode each item's thumbnail lazily.
        for (auto& pa : pending_)
        {
            decode_preview_(pa, ctx.factory);
        }
    }

    // ── Top banner (edit mode XOR reply mode — topmost when active) ──
    float text_top = bounds.y;
    if (has_editing())
    {
        edit_band_rect_ = {bounds.x + kComposeBarPadX, bounds.y + kComposeBarPadY,
                           std::max(0.0f, bounds.w - kComposeBarPadX * 2), kEditBandH};
        constexpr float kCancelSide = 20.0f;
        constexpr float kCancelInsetX = 8.0f;
        edit_cancel_rect_ = {edit_band_rect_.x + edit_band_rect_.w - kCancelSide - kCancelInsetX,
                             edit_band_rect_.y + (kEditBandH - kCancelSide) * 0.5f, kCancelSide,
                             kCancelSide};
        text_top = edit_band_rect_.y + edit_band_rect_.h + kEditBandGap;
        reply_band_rect_ = {};
        reply_cancel_rect_ = {};
    }
    else if (has_reply())
    {
        reply_band_rect_ = {bounds.x + kComposeBarPadX, bounds.y + kComposeBarPadY,
                            std::max(0.0f, bounds.w - kComposeBarPadX * 2), kReplyBandH};
        constexpr float kCancelSide = 20.0f;
        constexpr float kCancelInsetX = 8.0f;
        reply_cancel_rect_ = {reply_band_rect_.x + reply_band_rect_.w - kCancelSide - kCancelInsetX,
                              reply_band_rect_.y + (kReplyBandH - kCancelSide) * 0.5f, kCancelSide,
                              kCancelSide};
        text_top = reply_band_rect_.y + reply_band_rect_.h + kReplyBandGap;
        edit_band_rect_ = {};
        edit_cancel_rect_ = {};
    }
    else
    {
        reply_band_rect_ = {};
        reply_cancel_rect_ = {};
        edit_band_rect_ = {};
        edit_cancel_rect_ = {};
    }
    edit_cancel_btn_->set_visible(!edit_cancel_rect_.empty());
    reply_cancel_btn_->set_visible(!reply_cancel_rect_.empty());
    if (!edit_cancel_rect_.empty())
    {
        edit_cancel_btn_->arrange(ctx, edit_cancel_rect_);
    }
    if (!reply_cancel_rect_.empty())
    {
        reply_cancel_btn_->arrange(ctx, reply_cancel_rect_);
    }

    // ── Attachment band ───────────────────────────────────────────────
    chip_rects_.clear();
    chip_remove_rects_.clear();
    if (pending_.size() == 1)
    {
        const PendingAttachment& pa = pending_.front();
        const bool is_floating = pa.kind == PendingAttachment::Kind::Image ||
                                 (pa.kind == PendingAttachment::Kind::Video && pa.preview);

        if (is_floating)
        {
            // Image / video-with-thumbnail: preview floats ABOVE the bar.
            constexpr float kDisplayH = kPreviewBandH * 1.25f;
            float img_w = static_cast<float>(
                pa.kind == PendingAttachment::Kind::Video ? pa.thumb_width : pa.width);
            float img_h = static_cast<float>(
                pa.kind == PendingAttachment::Kind::Video ? pa.thumb_height : pa.height);
            float max_w = std::max(0.0f, bounds.w - kComposeBarPadX * 2);
            float dw, dh;
            if (img_w <= 0 || img_h <= 0)
            {
                dw = max_w;
                dh = kDisplayH;
            }
            else
            {
                float s = std::min(max_w / img_w, kDisplayH / img_h);
                dw = img_w * s;
                dh = img_h * s;
            }
            preview_band_rect_ = {bounds.x + kComposeBarPadX, bounds.y - dh - kPreviewBandGap, dw,
                                  dh};
            preview_image_rect_ = preview_band_rect_;
            remove_btn_rect_ = {
                preview_band_rect_.x + preview_band_rect_.w - kRemoveBtnSide - kRemoveBtnInset,
                preview_band_rect_.y + kRemoveBtnInset, kRemoveBtnSide, kRemoveBtnSide};
            // text_top is NOT advanced — bar height is unchanged.
        }
        else
        {
            // File / video-loading / audio chip stays inside the bar.
            float band_y = (has_reply() || has_editing()) ? text_top : bounds.y + kComposeBarPadY;
            preview_band_rect_ = {bounds.x + kComposeBarPadX, band_y,
                                  std::max(0.0f, bounds.w - kComposeBarPadX * 2), kFileBandH};
            preview_image_rect_ = {};
            remove_btn_rect_ = {
                preview_band_rect_.x + preview_band_rect_.w - kRemoveBtnSide - kRemoveBtnInset,
                preview_band_rect_.y + (preview_band_rect_.h - kRemoveBtnSide) * 0.5f,
                kRemoveBtnSide, kRemoveBtnSide};
            text_top = preview_band_rect_.y + preview_band_rect_.h + kPreviewBandGap;
        }
    }
    else if (pending_.size() >= 2)
    {
        // Small thumbnail grid, floats ABOVE the bar like the single-image
        // case (no extra bar height — see recompute_height()). Wraps to
        // additional rows as needed; no scrolling (kMaxAttachments=20 keeps
        // the worst case at 4 rows of 5).
        constexpr float kChipSize = 72.0f;
        constexpr float kChipSpacing = 6.0f;
        constexpr int kMaxCols = 5;
        constexpr float kChipRemoveSide = 18.0f;

        float max_w = std::max(0.0f, bounds.w - kComposeBarPadX * 2);
        int n = static_cast<int>(pending_.size());
        int cols = std::max(1, std::min(kMaxCols, static_cast<int>((max_w + kChipSpacing) /
                                                                   (kChipSize + kChipSpacing))));
        cols = std::min(cols, n);
        int rows = (n + cols - 1) / cols;
        float grid_w =
            static_cast<float>(cols) * kChipSize + static_cast<float>(cols - 1) * kChipSpacing;
        float grid_h =
            static_cast<float>(rows) * kChipSize + static_cast<float>(rows - 1) * kChipSpacing;

        preview_band_rect_ = {bounds.x + kComposeBarPadX, bounds.y - grid_h - kPreviewBandGap,
                              grid_w, grid_h};
        preview_image_rect_ = {};
        remove_btn_rect_ = {};

        chip_rects_.reserve(static_cast<std::size_t>(n));
        chip_remove_rects_.reserve(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i)
        {
            int row_i = i / cols, col_i = i % cols;
            float cx =
                preview_band_rect_.x + static_cast<float>(col_i) * (kChipSize + kChipSpacing);
            float cy =
                preview_band_rect_.y + static_cast<float>(row_i) * (kChipSize + kChipSpacing);
            tk::Rect cell{cx, cy, kChipSize, kChipSize};
            chip_rects_.push_back(cell);
            chip_remove_rects_.push_back({cell.x + cell.w - kChipRemoveSide - 2.0f, cell.y + 2.0f,
                                          kChipRemoveSide, kChipRemoveSide});
        }
        // text_top is NOT advanced — bar height is unchanged (floating).
    }
    else
    {
        preview_band_rect_ = {};
        preview_image_rect_ = {};
        remove_btn_rect_ = {};
    }

    sync_chip_remove_buttons_(ctx);

    const float card_left = bounds.x + kComposeBarPadX;
    const float card_right = bounds.x + bounds.w - kComposeBarPadX;

    // The preview and the formatting buttons sit on the bar, above the card.
    if (preview_h_ > 0.0f)
    {
        preview_->arrange(ctx, {card_left, text_top + kComposeBarPadY,
                                std::max(0.0f, card_right - card_left), preview_h_ - kPreviewPad});
    }
    float format_x = card_left;
    for (tk::Button* b : format_btns_)
    {
        const bool fits = toolbar_h_ > 0.0f && format_x + kFormatBtnSide <= card_right;
        b->set_visible(fits);
        b->arrange(ctx, fits ? tk::Rect{format_x,
                                        text_top + kComposeBarPadY + preview_h_ +
                                            (kToolbarH - kFormatBtnSide) * 0.5f,
                                        kFormatBtnSide, kFormatBtnSide}
                             : tk::Rect{});
        format_x += kFormatBtnSide + kComposeBarGap;
    }
    text_top += preview_h_ + toolbar_h_;

    float text_strip_h = bounds.y + bounds.h - text_top;

    // Compose card spans the full bar width — emoji/sticker/mic/send all
    // live inside it now, packed right-to-left.
    compose_card_rect_ = {card_left, text_top + kComposeBarPadY,
                          std::max(0.0f, card_right - card_left),
                          std::max(0.0f, text_strip_h - kComposeBarPadY * 2)};

    // Buttons live inside the card, stacked right-to-left, inset from the
    // card's own right edge by a small padding so send doesn't touch the
    // border, and inset vertically so they float within the card instead
    // of touching its top/bottom edges.
    const float btn_h = std::max(0.0f, kButtonSide - 2.0f * kComposeBtnPadY);
    const float btn_y = text_top + (text_strip_h - btn_h) * 0.5f;
    float inner_right = card_right - kComposeBarPadX;

    send_rect_ = {inner_right - btn_h, btn_y, btn_h, btn_h};
    inner_right = send_rect_.x - kComposeBarGap;

    if (mic_available_)
    {
        mic_btn_rect_ = {inner_right - btn_h, btn_y, btn_h, btn_h};
        inner_right = mic_btn_rect_.x - kComposeBarGap;
    }
    else
    {
        mic_btn_rect_ = {};
    }
    sticker_rect_ = {inner_right - btn_h, btn_y, btn_h, btn_h};
    emoji_rect_ = {sticker_rect_.x - kComposeBarGap - btn_h, btn_y, btn_h, btn_h};

    // Text area occupies the left portion of the card, leaving room for
    // the emoji/sticker/mic/send buttons on the right with a small gap.
    text_area_rect_ = {
        card_left + kComposeBarPadX, text_top + kComposeBarPadY + kComposeBtnPadY,
        std::max(0.0f, emoji_rect_.x - kComposeBarGap - (card_left + kComposeBarPadX)),
        std::max(0.0f, text_strip_h - kComposeBarPadY * 2 - kComposeBtnPadY * 2)};
    if (text_area_)
    {
        text_area_->set_visible(!recording_);
        if (!recording_)
        {
            text_area_->arrange(ctx, text_area_rect_);
            text_area_->set_card_rect(compose_card_rect_, kComposeCardRadius);
        }
    }

    // Waveform strip occupies the card between the × cancel button (left) and
    // the ⏹ stop button (right). Emoji/sticker buttons are hidden while recording.
    constexpr float kVoiceCancelSide = 28.0f;
    voice_cancel_rect_ = {card_left, text_top + (text_strip_h - kVoiceCancelSide) * 0.5f,
                          kVoiceCancelSide, kVoiceCancelSide};
    const float wave_right = (mic_available_ && !mic_btn_rect_.empty())
                                 ? mic_btn_rect_.x - kComposeBarGap
                                 : send_rect_.x - kComposeBarGap;
    voice_cancel_btn_->set_visible(recording_);
    voice_cancel_btn_->arrange(ctx, voice_cancel_rect_);
    waveform_strip_rect_ = {
        card_left + kVoiceCancelSide + kComposeBarGap, text_top + kComposeBarPadY,
        std::max(0.0f, wave_right - card_left - kVoiceCancelSide - kComposeBarGap),
        std::max(0.0f, text_strip_h - kComposeBarPadY * 2)};

    if (emoji_btn_)
    {
        emoji_btn_->set_visible(!recording_);
        emoji_btn_->arrange(ctx, recording_ ? tk::Rect{} : emoji_rect_);
    }
    if (sticker_btn_)
    {
        sticker_btn_->set_visible(!recording_);
        sticker_btn_->arrange(ctx, recording_ ? tk::Rect{} : sticker_rect_);
    }
    if (mic_btn_)
    {
        mic_btn_->set_visible(mic_available_);
        mic_btn_->arrange(ctx, mic_btn_rect_.empty() ? tk::Rect{} : mic_btn_rect_);
    }
    if (send_btn_)
    {
        send_btn_->arrange(ctx, send_rect_);
    }
    if (remove_btn_ && pending_.size() == 1)
    {
        remove_btn_->arrange(ctx, remove_btn_rect_);
    }
}

void ComposeBar::paint(tk::PaintCtx& ctx)
{
    ctx.canvas.fill_rect(bounds_, bar_bg(ctx.theme));

    if (pending_.size() == 1)
    {
        const PendingAttachment& pa = pending_.front();
        // Subtle card behind the preview band, with a thin border.
        ctx.canvas.fill_rounded_rect(preview_band_rect_, 8.0f, card_bg(ctx.theme));
        ctx.canvas.stroke_rounded_rect(preview_band_rect_, 8.0f, ctx.theme.palette.border, 1.0f);
        if (pa.kind == PendingAttachment::Kind::Image)
        {
            constexpr float kImgInset = 1.0f;
            tk::Rect img_rect{preview_image_rect_.x + kImgInset, preview_image_rect_.y + kImgInset,
                              std::max(0.0f, preview_image_rect_.w - kImgInset * 2),
                              std::max(0.0f, preview_image_rect_.h - kImgInset * 2)};

            if (pa.anim_preview)
            {
                ctx.canvas.draw_image(pa.anim_preview->current_frame(), img_rect);
                if (on_request_anim_repaint_)
                {
                    on_request_anim_repaint_(pa.anim_preview->ms_until_next_frame());
                }
            }
            else if (pa.preview)
            {
                ctx.canvas.draw_image(*pa.preview, img_rect);
            }
        }
        else if (pa.kind == PendingAttachment::Kind::Video)
        {
            if (pa.preview)
            {
                // Video thumbnail band (same layout as image).
                constexpr float kImgInset = 1.0f;
                tk::Rect img_rect{preview_image_rect_.x + kImgInset,
                                  preview_image_rect_.y + kImgInset,
                                  std::max(0.0f, preview_image_rect_.w - kImgInset * 2),
                                  std::max(0.0f, preview_image_rect_.h - kImgInset * 2)};
                ctx.canvas.draw_image(*pa.preview, img_rect);

                // ▶ badge: dark rounded rect in bottom-right corner.
                constexpr float kBadgeSize = 20.0f;
                constexpr float kBadgePad = 4.0f;
                tk::Rect badge{img_rect.x + img_rect.w - kBadgeSize - kBadgePad,
                               img_rect.y + img_rect.h - kBadgeSize - kBadgePad, kBadgeSize,
                               kBadgeSize};
                ctx.canvas.fill_rounded_rect(badge, 4.0f, tk::Color::rgba(0, 0, 0, 160));
                if (!video_badge_layout_)
                {
                    tk::TextStyle ts{};
                    ts.role = tk::FontRole::Small;
                    // U+25B6 BLACK RIGHT-POINTING TRIANGLE
                    video_badge_layout_ = ctx.factory.build_text("\xe2\x96\xb6", ts);
                }
                if (video_badge_layout_)
                {
                    tk::Size gs = video_badge_layout_->measure();
                    ctx.canvas.draw_text(
                        *video_badge_layout_,
                        {badge.x + (badge.w - gs.w) * 0.5f, badge.y + (badge.h - gs.h) * 0.5f},
                        tk::Color::rgba(255, 255, 255, 220));
                }
            }
            else
            {
                // Loading chip: filename + size/ellipsis.
                paint_two_line_chip_(ctx);
            }
        }
        else if (pa.kind == PendingAttachment::Kind::Audio)
        {
            // Audio chip: filename + duration (or "…" while loading).
            paint_two_line_chip_(ctx);
        }
        else
        {
            // File chip: filename + size. Layout in arrange().
            paint_two_line_chip_(ctx);
        }
    }
    else if (pending_.size() >= 2)
    {
        paint_gallery_chips_(ctx);
    }

    // ── Edit mode banner ─────────────────────────────────────────────
    if (has_editing() && !edit_band_rect_.empty())
    {
        constexpr float kAccentW = 3.0f;
        constexpr float kEditPadX = 8.0f;

        ctx.canvas.fill_rounded_rect(edit_band_rect_, 6.0f, card_bg(ctx.theme));
        {
            tk::ClipScope clip(ctx.canvas, edit_band_rect_, 6.0f);
            ctx.canvas.fill_rect(
                {edit_band_rect_.x, edit_band_rect_.y, kAccentW, edit_band_rect_.h},
                ctx.theme.palette.accent);
        }

        float text_x = edit_band_rect_.x + kAccentW + kEditPadX;

        tk::TextStyle label_style{};
        label_style.role = tk::FontRole::Small;
        auto label_layout = ctx.factory.build_text(tk::tr("Editing message"), label_style);
        if (label_layout)
        {
            tk::Size sz = label_layout->measure();
            float text_y = edit_band_rect_.y + (edit_band_rect_.h - sz.h) * 0.5f;
            ctx.canvas.draw_text(*label_layout, {text_x, text_y}, ctx.theme.palette.text_secondary);
        }

        if (edit_cancel_btn_->visible())
        {
            edit_cancel_btn_->paint(ctx);
        }
    }

    // ── Reply preview banner ──────────────────────────────────────────
    if (has_reply() && !reply_band_rect_.empty())
    {
        constexpr float kAccentW = 3.0f;
        constexpr float kReplyPadX = 8.0f;

        ctx.canvas.fill_rounded_rect(reply_band_rect_, 6.0f, card_bg(ctx.theme));
        {
            tk::ClipScope clip(ctx.canvas, reply_band_rect_, 6.0f);
            ctx.canvas.fill_rect(
                {reply_band_rect_.x, reply_band_rect_.y, kAccentW, reply_band_rect_.h},
                ctx.theme.palette.accent);
        }

        float text_x = reply_band_rect_.x + kAccentW + kReplyPadX;
        // Keep text clear of the trailing "×" cancel button.
        float text_w = std::max(0.0f, reply_cancel_rect_.x - text_x - kReplyPadX);

        // Build both lines first so we can measure heights and centre the
        // pair vertically within the band. Both are single-line, ellipsized,
        // and width-bounded so a multiline/long original can't overflow.
        tk::TextStyle label_style{};
        label_style.role = tk::FontRole::Caption;
        label_style.trim = tk::TextTrim::Ellipsis;
        label_style.max_width = text_w;
        auto label_layout = ctx.factory.build_text(
            tk::trf(tk::tr("Replying to {0}"), {reply_sender_name_}), label_style);

        tk::TextStyle body_style{};
        body_style.role = tk::FontRole::Caption;
        body_style.trim = tk::TextTrim::Ellipsis;
        body_style.max_width = text_w;
        auto body_layout = ctx.factory.build_text(reply_body_preview_, body_style);

        constexpr float kLineGap = 2.0f;
        float label_h = label_layout ? label_layout->measure().h : 0.0f;
        float body_h = body_layout ? body_layout->measure().h : 0.0f;
        float total_h = label_h + (body_h > 0.0f ? kLineGap + body_h : 0.0f);
        float text_y = reply_band_rect_.y + (kReplyBandH - total_h) * 0.5f;

        if (label_layout)
        {
            ctx.canvas.draw_text(*label_layout, {text_x, text_y}, ctx.theme.palette.text_secondary);
        }
        if (body_layout)
        {
            ctx.canvas.draw_text(*body_layout, {text_x, text_y + label_h + kLineGap},
                                 ctx.theme.palette.text_muted);
        }

        if (reply_cancel_btn_->visible())
        {
            reply_cancel_btn_->paint(ctx);
        }
    }

    // Draw the compose card: a rounded rect that contains the text area
    // (left) and the emoji/sticker/mic/send buttons (right).  The host
    // overlays the NativeTextArea on top of text_area_rect_ which lives
    // inside this card, so the card fill provides the input background.
    if (!compose_card_rect_.empty())
    {
        ctx.canvas.fill_rounded_rect(compose_card_rect_, kComposeCardRadius, card_bg(ctx.theme));
        ctx.canvas.stroke_rounded_rect(compose_card_rect_, kComposeCardRadius,
                                       ctx.theme.palette.border, 1.0f);
    }

    // Icon tint is hover-driven (text_primary while hovered, text_secondary
    // otherwise) rather than Button's own enabled/disabled default, and the
    // mic icon's SVG itself flips with recording state — both must be
    // refreshed every frame before the buttons below paint themselves.
    auto btn_tint = [&](tk::Button* b)
    {
        return (b && b->hovered()) ? ctx.theme.palette.text_primary
                                   : ctx.theme.palette.text_secondary;
    };
    if (emoji_btn_)
    {
        emoji_btn_->set_icon_color_override(btn_tint(emoji_btn_));
    }
    if (sticker_btn_)
    {
        sticker_btn_->set_icon_color_override(btn_tint(sticker_btn_));
    }
    if (mic_btn_)
    {
        mic_btn_->set_icon(recording_ ? std::span<const std::uint8_t>(kVoiceStopSvg)
                                      : std::span<const std::uint8_t>(kMicSvg),
                           kIconPx);
        mic_btn_->set_icon_color_override(btn_tint(mic_btn_));
    }

    // text_area_ paints itself here rather than through the normal
    // paint_children() traversal (ComposeBar's paint() is a full override,
    // same as the button calls below) — was harmless when the native
    // control composited itself directly on screen, independent of
    // tk::TextArea::paint() ever running; now that it's a canvas-drawn
    // image (see NativeTextArea::rendered_image()), omitting this call
    // left the composer's text permanently invisible despite focus/typing/
    // the capture pipeline all working normally underneath.
    if (preview_->visible())
    {
        preview_->paint(ctx);
    }
    for (tk::Button* b : format_btns_)
    {
        if (b->visible())
        {
            b->paint(ctx);
        }
    }
    if (text_area_ && !recording_)
    {
        // Defense-in-depth: text_area_rect_ is inset within compose_card_rect_
        // (see arrange()), but clip to the card here too so a future geometry
        // miscalculation can't paint the native-captured image over the
        // border again — mirrors edit_band_rect_/reply_band_rect_ above.
        tk::ClipScope clip(ctx.canvas, compose_card_rect_, kComposeCardRadius);
        text_area_->paint(ctx);
    }
    if (emoji_btn_ && !recording_)
    {
        emoji_btn_->paint(ctx);
    }
    if (sticker_btn_ && !recording_)
    {
        sticker_btn_->paint(ctx);
    }
    if (mic_btn_ && mic_available_ && !mic_btn_rect_.empty())
    {
        mic_btn_->paint(ctx);
    }
    if (send_btn_)
    {
        send_btn_->paint(ctx);
    }

    // ── Voice recording waveform strip ──────────────────────────────────
    if (recording_ && !waveform_strip_rect_.empty())
    {
        if (voice_cancel_btn_->visible())
        {
            voice_cancel_btn_->paint(ctx);
        }

        // Elapsed timer label
        using namespace std::chrono;
        auto now_ms = static_cast<std::uint64_t>(
            duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
        std::uint64_t elapsed_s =
            (now_ms > recording_start_ms_) ? (now_ms - recording_start_ms_) / 1000 : 0;
        char buf[48]; // worst case: '●' prefix + two 20-digit uint64 + ':' + NUL
        std::snprintf(buf, sizeof(buf), "\xe2\x97\x8f %llu:%02llu",
                      static_cast<unsigned long long>(elapsed_s / 60),
                      static_cast<unsigned long long>(elapsed_s % 60));
        tk::TextStyle timer_style{};
        timer_style.role = tk::FontRole::Body;
        elapsed_layout_ = ctx.factory.build_text(buf, timer_style);
        if (elapsed_layout_)
        {
            float lx = waveform_strip_rect_.right() - elapsed_layout_->measure().w - 4.0f;
            float ly = waveform_strip_rect_.y + waveform_strip_rect_.h / 2.0f -
                       elapsed_layout_->ascent() / 2.0f;
            ctx.canvas.draw_text(*elapsed_layout_, {lx, ly}, ctx.theme.palette.text_secondary);
        }
        // Amplitude bars
        const float center_y = waveform_strip_rect_.y + waveform_strip_rect_.h / 2.0f;
        const float max_h = waveform_strip_rect_.h * 0.8f;
        constexpr float kBarW = 3.0f;
        constexpr float kBarGap = 2.0f;
        std::uint16_t wf_peak = 0;
        for (std::uint16_t v : waveform_samples_)
        {
            wf_peak = std::max(wf_peak, v);
        }
        const float wf_norm = wf_peak > 0 ? 1.0f / static_cast<float>(wf_peak) : 0.0f;

        const float timer_w = elapsed_layout_ ? elapsed_layout_->measure().w + 12.0f : 0.0f;
        const float bars_w = std::max(0.0f, waveform_strip_rect_.w - timer_w);
        float x = waveform_strip_rect_.x;
        for (std::size_t i = first_waveform_bar(waveform_samples_.size(), bars_w);
             i < waveform_samples_.size(); ++i)
        {
            const std::uint16_t amp = waveform_samples_[i];
            float h = std::max(2.0f, static_cast<float>(amp) * wf_norm * max_h);
            ctx.canvas.fill_rect({x, center_y - h / 2.0f, kBarW, h}, ctx.theme.palette.accent);
            x += kBarW + kBarGap;
        }
    }
    if (remove_btn_ && pending_.size() == 1 && !remove_btn_rect_.empty())
    {
        const PendingAttachment& pa = pending_.front();
        const bool on_image = pa.kind == PendingAttachment::Kind::Image ||
                              (pa.kind == PendingAttachment::Kind::Video && pa.preview);
        // Dark semi-transparent badge so the × is legible on any image;
        // std::nullopt for the file-chip case restores the standard
        // Icon-button hover background. The clip (mirrors
        // MediaOverlayBase::paint_chrome_buttons_) shapes the button's own
        // square fill into the circular badge the image case wants.
        remove_btn_->set_fill_override(
            on_image ? std::optional<tk::Button::FillOverride>{{tk::Color::rgba(0, 0, 0, 110),
                                                                tk::Color::rgba(0, 0, 0, 160),
                                                                tk::Color::rgba(0, 0, 0, 160)}}
                     : std::nullopt);
        if (on_image)
        {
            tk::ClipScope clip(ctx.canvas, remove_btn_rect_, kRemoveBtnSide * 0.5f);
            remove_btn_->paint(ctx);
        }
        else
        {
            remove_btn_->paint(ctx);
        }
        const tk::Color tint =
            on_image ? tk::Color::rgba(255, 255, 255, 220) : btn_tint(remove_btn_);
        // kRemoveBtnSide (24px) is smaller than the other Icon buttons
        // (kButtonSide, sized for kIconPx=24 with 8px margin) — a
        // proportionally smaller icon (14px) keeps the same ~20% margin
        // instead of filling the button edge-to-edge.
        constexpr float kRemoveIconPx = 14.0f;
        remove_icon_.draw(ctx.canvas, ctx.factory, kCloseSvg, remove_btn_rect_, kRemoveIconPx,
                          tint);
    }
}

bool ComposeBar::contains_world(tk::Point world) const
{
    if (tk::Widget::contains_world(world))
    {
        return true;
    }
    // Also claim the floating preview panel (image/video thumbnail, or the
    // multi-attachment chip grid) above the bar.
    if (pending_.empty() || preview_band_rect_.empty())
    {
        return false;
    }
    bool is_floating;
    if (pending_.size() == 1)
    {
        const PendingAttachment& pa = pending_.front();
        is_floating = pa.kind == PendingAttachment::Kind::Image ||
                      (pa.kind == PendingAttachment::Kind::Video && pa.preview);
    }
    else
    {
        is_floating = true; // multi-attachment mode always floats
    }
    return is_floating && world.x >= preview_band_rect_.x &&
           world.x < preview_band_rect_.x + preview_band_rect_.w &&
           world.y >= preview_band_rect_.y && world.y < preview_band_rect_.y + preview_band_rect_.h;
}

tk::Widget* ComposeBar::hit_test(tk::Point world)
{
    if (tk::Widget* w = tk::Widget::hit_test(world))
    {
        return w;
    }

    // Extend to the floating preview panel (image/video thumbnail, or the
    // multi-attachment chip grid).
    if (pending_.empty() || preview_band_rect_.empty())
    {
        return nullptr;
    }

    if (pending_.size() >= 2)
    {
        // Multi-attachment mode: each chip's × is a child Button, already
        // found by the base hit_test above — the rest of the band (the
        // thumbnails themselves) just claims itself.
        if (world.x >= preview_band_rect_.x &&
            world.x < preview_band_rect_.x + preview_band_rect_.w &&
            world.y >= preview_band_rect_.y &&
            world.y < preview_band_rect_.y + preview_band_rect_.h)
        {
            return this;
        }
        return nullptr;
    }

    const PendingAttachment& pa = pending_.front();
    const bool is_floating = pa.kind == PendingAttachment::Kind::Image ||
                             (pa.kind == PendingAttachment::Kind::Video && pa.preview);
    if (is_floating && world.x >= preview_band_rect_.x &&
        world.x < preview_band_rect_.x + preview_band_rect_.w && world.y >= preview_band_rect_.y &&
        world.y < preview_band_rect_.y + preview_band_rect_.h)
    {
        if (remove_btn_ && !remove_btn_rect_.empty() && world.x >= remove_btn_rect_.x &&
            world.x < remove_btn_rect_.x + remove_btn_rect_.w && world.y >= remove_btn_rect_.y &&
            world.y < remove_btn_rect_.y + remove_btn_rect_.h)
        {
            return remove_btn_;
        }
        return this;
    }
    return nullptr;
}

void ComposeBar::set_room_name(const std::string& room_name)
{
    if (text_area_)
    {
        text_area_->set_accessible_name(tk::trf(tk::tr("Message {0}"), {room_name}));
    }
}

std::vector<std::pair<std::string, tk::Rect>> ComposeBar::access_texts_() const
{
    std::vector<std::pair<std::string, tk::Rect>> out;
    if (has_editing())
    {
        out.emplace_back(tk::tr("Editing message"), edit_band_rect_);
    }
    else if (has_reply())
    {
        out.emplace_back(reply_body_preview_.empty()
                             ? tk::trf(tk::tr("Replying to {0}"), {reply_sender_name_})
                             : tk::trf(tk::tr("{0}: {1}"),
                                       {tk::trf(tk::tr("Replying to {0}"), {reply_sender_name_}),
                                        reply_body_preview_}),
                         reply_band_rect_);
    }
    if (pending_.size() == 1)
    {
        const PendingAttachment& pa = pending_.front();
        const std::string name = pa.filename.empty() ? tk::tr("Attachment") : pa.filename;
        out.emplace_back(
            tk::trf(tk::tr("Attachment: {0}, {1}"), {name, tk::format_size(pa.bytes.size())}),
            preview_band_rect_);
    }
    else if (pending_.size() > 1)
    {
        out.emplace_back(tk::trf(tk::tr("{0} attachments"), {std::to_string(pending_.size())}),
                         preview_band_rect_);
    }
    return out;
}

void ComposeBar::sync_chip_remove_buttons_(tk::LayoutCtx& ctx)
{
    const std::size_t n = chip_remove_rects_.size();
    while (chip_remove_btns_.size() < n)
    {
        const std::size_t idx = chip_remove_btns_.size();
        auto b = tk::create_widget<tk::Button>(this, std::string{}, std::function<void()>{},
                                               tk::Button::Variant::Icon);
        b->set_icon(kCloseSvg, 10.0f);
        b->set_icon_color_override(tk::Color::rgba(255, 255, 255, 255));
        b->set_fill_override(tk::Button::FillOverride{tk::Color::rgba(0, 0, 0, 150),
                                                      tk::Color::rgba(0, 0, 0, 205),
                                                      tk::Color::rgba(0, 0, 0, 230)});
        b->set_min_size({0.0f, 0.0f});
        b->set_accessible_name(tk::tr("Remove attachment"));
        b->set_on_click(
            [this, idx]
            {
                remove_pending(idx);
            });
        b->set_visible(false);
        chip_remove_btns_.push_back(add_child(std::move(b)));
    }
    for (std::size_t i = 0; i < chip_remove_btns_.size(); ++i)
    {
        tk::Button* b = chip_remove_btns_[i];
        const bool shown = i < n;
        b->set_visible(shown);
        if (shown)
        {
            b->set_corner_radius(chip_remove_rects_[i].h * 0.5f);
            b->arrange(ctx, chip_remove_rects_[i]);
        }
    }
}

bool ComposeBar::on_pointer_down(tk::Point local)
{
    const tk::Point world{bounds_.x + local.x, bounds_.y + local.y};
    // The banner / recording / per-chip "×" buttons are real children the
    // host dispatches directly.
    // (Multi-attachment mode's per-chip × buttons are real children too.)
    // Absorb clicks on the floating preview (image/video thumbnail, or the
    // multi-attachment chip grid).
    if (!pending_.empty() && !preview_band_rect_.empty())
    {
        bool is_floating;
        if (pending_.size() == 1)
        {
            const PendingAttachment& pa = pending_.front();
            is_floating = pa.kind == PendingAttachment::Kind::Image ||
                          (pa.kind == PendingAttachment::Kind::Video && pa.preview);
        }
        else
        {
            is_floating = true;
        }
        if (is_floating && world.x >= preview_band_rect_.x &&
            world.x < preview_band_rect_.x + preview_band_rect_.w &&
            world.y >= preview_band_rect_.y &&
            world.y < preview_band_rect_.y + preview_band_rect_.h)
        {
            return true;
        }
    }
    // Clicks that reach here did not hit any button (child widgets claim button
    // presses before on_pointer_down is reached). Focus the native text area so
    // clicking anywhere in the compose card works as the user expects.
    if (!recording_)
    {
        focus();
    }
    return tk::Widget::on_pointer_down(local);
}

tk::Widget* ComposeBar::dispatch_pointer_move(tk::Point world, bool* dirty)
{
    if (!visible_ || !contains_world(world))
    {
        return nullptr;
    }
    // Buttons are the deepest hit children; the default dispatch would return
    // one of them and skip our on_pointer_move(), so tooltips would never fire.
    // Mirror the RoomHeader fix: delegate first, then always call our own
    // on_pointer_move() so we track hover across all button rects.
    Widget* hit = Widget::dispatch_pointer_move(world, dirty);
    if (hit && hit != this)
    {
        tk::Point local{world.x - bounds_.x, world.y - bounds_.y};
        if (on_pointer_move(local) && dirty)
        {
            *dirty = true;
        }
    }
    // Always returning `this` below hides hit's transitions from Host's own
    // hovered_widget_ tracking, so a child like text_area_ (whose
    // on_pointer_leave() drives the native I-beam cursor) would never be told
    // it stopped being hovered when the pointer moves elsewhere inside
    // ComposeBar. Track it ourselves and forward the leave explicitly.
    // `hit` can be `this` (Widget::dispatch_pointer_move falls through to us
    // when no child matched) — treat that as "no inner child", never track
    // `this` itself, or on_pointer_leave() below would call
    // `this->on_pointer_leave()` on itself and recurse forever.
    Widget* inner_hit = (hit == this) ? nullptr : hit;
    if (inner_hit != inner_hovered_.lock().get())
    {
        if (auto prev = inner_hovered_.lock())
        {
            prev->on_pointer_leave();
        }
        inner_hovered_ = tk::track(inner_hit);
    }
    return this;
}

bool ComposeBar::on_pointer_move(tk::Point local)
{
    const tk::Point world{bounds_.x + local.x, bounds_.y + local.y};

    auto hit = [&](tk::Rect r) -> bool
    {
        return !r.empty() && world.x >= r.x && world.x < r.x + r.w && world.y >= r.y &&
               world.y < r.y + r.h;
    };

    TooltipBtn next = TooltipBtn::None;
    if (!recording_ && emoji_btn_ && hit(emoji_rect_))
    {
        next = TooltipBtn::Emoji;
    }
    else if (!recording_ && sticker_btn_ && hit(sticker_rect_))
    {
        next = TooltipBtn::Sticker;
    }
    else if (mic_btn_ && mic_available_ && hit(mic_btn_rect_))
    {
        next = TooltipBtn::Mic;
    }
    std::size_t format = 0;
    for (std::size_t i = 0; i < kFormatCount; ++i)
    {
        if (format_btns_[i]->visible() && hit(format_btns_[i]->bounds()))
        {
            next = TooltipBtn::Format;
            format = i;
        }
    }

    if (next != tooltip_hover_ || (next == TooltipBtn::Format && format != tooltip_format_))
    {
        if (tooltip_hover_ != TooltipBtn::None && host())
        {
            host()->hide_tooltip(this);
        }
        tooltip_hover_ = next;
        tooltip_format_ = format;
        if (next == TooltipBtn::Format && host())
        {
            const ShortcutId id = kFormats[format].id;
            host()->show_tooltip(this,
                                 tk::trf(tk::tr("{0} ({1})"),
                                         {tk::tr(shortcut(id).description), shortcut_label(id)}),
                                 format_btns_[format]->bounds());
        }
        else if (next != TooltipBtn::None && host())
        {
            const std::string text = next == TooltipBtn::Emoji     ? tk::tr("Emoji")
                                     : next == TooltipBtn::Sticker ? tk::tr("Stickers")
                                     : recording_                  ? tk::tr("Stop recording")
                                                                   : tk::tr("Voice message");
            tk::Rect anchor = next == TooltipBtn::Emoji     ? emoji_rect_
                              : next == TooltipBtn::Sticker ? sticker_rect_
                                                            : mic_btn_rect_;
            host()->show_tooltip(this, text, anchor);
        }
    }
    return true;
}

void ComposeBar::on_pointer_leave()
{
    if (tooltip_hover_ != TooltipBtn::None)
    {
        if (host())
        {
            host()->hide_tooltip(this);
        }
        tooltip_hover_ = TooltipBtn::None;
    }
    // Host calls this when the pointer leaves ComposeBar entirely; forward it
    // to whichever inner child (see dispatch_pointer_move) was last hovered,
    // since Host never learns about that child directly.
    if (auto prev = inner_hovered_.lock())
    {
        prev->on_pointer_leave();
        inner_hovered_.reset();
    }
}

} // namespace tesseract::views
