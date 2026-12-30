#include "KnockStatusCard.h"
#include "media_utils.h"

#include "tk/i18n.h"
#include "tk/theme.h"

#include <tesseract/visual.h>

#include <algorithm>
#include <string>

namespace tesseract::views
{

namespace
{

// Estimate text-row heights (used in arrange before we have a real layout).
// Prefixed kKnockCard* — this file is compiled into a Unity build alongside
// InviteCard.cpp/JoinRoomView.cpp, whose anonymous-namespace constants would
// otherwise collide with unprefixed names like kKnockCardNameH/kKnockCardReasonH.
constexpr float kKnockCardNameH = 24.0f;   // 18 pt bold — Title role
constexpr float kKnockCardTopicH = 18.0f;  // 13 pt — Body role
constexpr float kKnockCardStatusH = 18.0f; // 12 pt — Small role
constexpr float kKnockCardReasonH = 18.0f; // 12 pt — Small role

} // namespace

// ── constructor ───────────────────────────────────────────────────────────

std::string KnockStatusCard::access_name() const
{
    if (!knock_)
    {
        return {};
    }
    const std::string& room = knock_->room_name.empty() ? knock_->room_id : knock_->room_name;
    return tk::trf(tk::tr("{0}: {1}"), {room, tk::tr("Request pending")});
}

std::string KnockStatusCard::access_description() const
{
    if (!knock_)
    {
        return {};
    }
    std::string desc = knock_->room_topic;
    if (!knock_->reason.empty())
    {
        const std::string reason = tk::trf(tk::tr("Reason: {0}"), {knock_->reason});
        desc = desc.empty() ? reason : tk::trf(tk::tr("{0}. {1}"), {desc, reason});
    }
    return desc;
}

KnockStatusCard::KnockStatusCard()
{
    auto cancel = tk::create_widget<tk::Button>(
        this, tk::tr("Cancel Request"), std::function<void()>{}, tk::Button::Variant::Subtle);
    cancel->set_on_click(
        [this]()
        {
            if (on_cancel)
            {
                on_cancel();
            }
        });
    cancel_btn_ = add_child(std::move(cancel));

    set_visible(false);
}

// ── public API ────────────────────────────────────────────────────────────

void KnockStatusCard::set_knock(const tesseract::KnockedRoomInfo& info, ImageProvider provider)
{
    knock_ = info;
    image_provider_ = std::move(provider);
    reset_layouts();
    set_visible(true);
}

void KnockStatusCard::clear()
{
    knock_.reset();
    image_provider_ = nullptr;
    reset_layouts();
    set_visible(false);
}

void KnockStatusCard::reset_layouts()
{
    name_layout_.reset();
    topic_layout_.reset();
    status_layout_.reset();
    reason_layout_.reset();
}

// ── layout ────────────────────────────────────────────────────────────────

tk::Size KnockStatusCard::measure(tk::LayoutCtx&, tk::Size constraints)
{
    // Fill the available space; the content block is centred inside.
    return constraints;
}

// Builds whatever layouts are missing and places the card from their measured
// heights, so the buttons never cover text drawn in a larger font.
KnockStatusCard::Flow KnockStatusCard::flow_(tk::CanvasFactory& factory)
{
    auto line = [&](tk::CachedTextLayout& slot, tk::FontRole role, const std::string& text)
    {
        if (!slot && !text.empty())
        {
            tk::TextStyle ts{};
            ts.role = role;
            ts.trim = tk::TextTrim::Ellipsis;
            ts.max_width = kContentW;
            slot = factory.build_text(text, ts);
        }
    };
    line(name_layout_, tk::FontRole::Title,
         knock_->room_name.empty() ? knock_->room_id : knock_->room_name);
    line(status_layout_, tk::FontRole::Body, tk::tr("Request pending"));
    line(topic_layout_, tk::FontRole::Small, knock_->room_topic);
    if (!knock_->reason.empty())
    {
        line(reason_layout_, tk::FontRole::Small, tk::trf(tk::tr("Reason: {0}"), {knock_->reason}));
    }

    auto height = [](const tk::CachedTextLayout& slot, float fallback)
    {
        return slot ? slot->measure().h : fallback;
    };
    Flow f;
    float y = kAvatarD + kGap;
    f.name_y = y;
    y += height(name_layout_, kKnockCardNameH) + kGap * 0.5f;
    f.status_y = y;
    y += height(status_layout_, kKnockCardStatusH) + kGap;
    if (!knock_->room_topic.empty())
    {
        f.topic_y = y;
        y += height(topic_layout_, kKnockCardTopicH) + kGap;
    }
    if (!knock_->reason.empty())
    {
        f.reason_y = y;
        y += height(reason_layout_, kKnockCardReasonH) + kGap;
    }
    f.buttons_y = y;
    const float total = y + kBtnH + kPadY;
    f.top = bounds_.y + std::max(0.0f, (bounds_.h - total) * 0.5f);
    return f;
}

void KnockStatusCard::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    tk::Widget::arrange(lc, bounds);

    if (!knock_.has_value())
    {
        return;
    }

    const Flow f = flow_(lc.factory);
    const float cx = bounds.x + (bounds.w - kContentW) * 0.5f;
    const float cy = f.top + f.buttons_y;

    if (cancel_btn_)
    {
        cancel_btn_->arrange(lc, {cx, cy, kContentW, kBtnH});
    }
}

// ── paint ─────────────────────────────────────────────────────────────────

void KnockStatusCard::paint_before_children(tk::PaintCtx& ctx)
{
    if (!knock_.has_value())
    {
        return;
    }

    const auto& pal = ctx.theme.palette;
    auto& cv = ctx.canvas;

    // Background.
    cv.fill_rect(bounds_, pal.bg);

    const Flow f = flow_(ctx.factory);
    const float cx = bounds_.x + (bounds_.w - kContentW) * 0.5f;
    const float cy = f.top;

    // ── Avatar ───────────────────────────────────────────────────────────

    const tk::Point av_centre{cx + kContentW * 0.5f, cy + kAvatarD * 0.5f};
    const tk::Image* av_img = nullptr;
    if (image_provider_ && !knock_->room_avatar_url.empty())
    {
        av_img = image_provider_(knock_->room_avatar_url);
    }

    {
        const std::string& fallback_name =
            knock_->room_name.empty() ? knock_->room_id : knock_->room_name;
        std::string_view disp =
            fallback_name.empty() ? std::string_view("#") : std::string_view(fallback_name);
        draw_avatar(cv, av_img, av_centre, kAvatarD, disp, pal.accent,
                    tk::accent_foreground(ctx.theme));
    }

    if (name_layout_)
    {
        const float tx = cx + (kContentW - name_layout_->measure().w) * 0.5f;
        cv.draw_text(*name_layout_, {tx, cy + f.name_y}, pal.text_primary);
    }
    if (status_layout_)
    {
        const float tx = cx + (kContentW - status_layout_->measure().w) * 0.5f;
        cv.draw_text(*status_layout_, {tx, cy + f.status_y}, pal.text_muted);
    }
    if (topic_layout_)
    {
        const float tx = cx + (kContentW - topic_layout_->measure().w) * 0.5f;
        cv.draw_text(*topic_layout_, {tx, cy + f.topic_y}, pal.text_muted);
    }
    if (reason_layout_)
    {
        const float tx = cx + (kContentW - reason_layout_->measure().w) * 0.5f;
        cv.draw_text(*reason_layout_, {tx, cy + f.reason_y}, pal.text_muted);
    }
}

} // namespace tesseract::views
