#include "InviteCard.h"
#include "media_utils.h"

#include "tk/i18n.h"
#include "tk/theme.h"

#include <tesseract/settings.h>
#include <tesseract/visual.h>

#include <algorithm>
#include <string>

namespace tesseract::views
{

namespace
{

constexpr float kInviteCardRadius = tesseract::visual::kRadiusMD;
constexpr float kInviteCardBorderW = 1.0f;

// Estimate text-row heights (used in arrange before we have a real layout).
constexpr float kInviteCardNameH = 24.0f; // 18 pt bold — Title role
constexpr float kSecondaryH = 18.0f;      // 13 pt — Body role
constexpr float kInvitedByH = 18.0f;      // 12 pt — Small role
constexpr float kReasonH = 18.0f;         // 12 pt — Small role

} // namespace

// ── constructor ───────────────────────────────────────────────────────────

InviteCard::InviteCard()
{
    auto accept = tk::create_widget<tk::Button>(this, tk::tr("Accept"), std::function<void()>{},
                                                tk::Button::Variant::Primary);
    accept->set_on_click(
        [this]()
        {
            set_accepting_(true);
            if (on_accept)
            {
                on_accept();
            }
        });
    accept_btn_ = add_child(std::move(accept));

    auto decline = tk::create_widget<tk::Button>(this, tk::tr("Decline"), std::function<void()>{},
                                                 tk::Button::Variant::Subtle);
    decline->set_on_click(
        [this]()
        {
            if (on_decline)
            {
                on_decline();
            }
        });
    decline_btn_ = add_child(std::move(decline));

    auto block = tk::create_widget<tk::Button>(this, tk::tr("Block"), std::function<void()>{},
                                               tk::Button::Variant::Destructive);
    block->set_on_click(
        [this]()
        {
            if (on_block)
            {
                on_block();
            }
        });
    block_btn_ = add_child(std::move(block));

    set_visible(false);
}

// ── public API ────────────────────────────────────────────────────────────

void InviteCard::set_invite(const tesseract::InviteInfo& info, ImageProvider provider)
{
    invite_ = info;
    image_provider_ = std::move(provider);
    reset_layouts();

    set_accepting_(false); // a previous click may have disabled the buttons

    // Block button only appears in the DM variant.
    if (block_btn_)
    {
        block_btn_->set_visible(info.is_direct);
    }

    set_visible(true);
}

void InviteCard::accept_failed()
{
    set_accepting_(false);
}

void InviteCard::set_accepting_(bool on)
{
    accepting_ = on;
    for (tk::Button* b : {accept_btn_, decline_btn_, block_btn_})
    {
        if (b)
        {
            b->set_enabled(!on);
        }
    }
}

void InviteCard::clear()
{
    accepting_ = false;
    invite_.reset();
    image_provider_ = nullptr;
    reset_layouts();
    set_visible(false);
}

void InviteCard::reset_layouts()
{
    name_layout_.reset();
    secondary_layout_.reset();
    invited_by_layout_.reset();
    reason_layout_.reset();
}

// ── layout ────────────────────────────────────────────────────────────────

tk::Size InviteCard::measure(tk::LayoutCtx&, tk::Size constraints)
{
    // Fill the available space; the content block is centred inside.
    return constraints;
}

// Builds whatever layouts are missing and places the card from their measured
// heights, so the buttons never cover text drawn in a larger font.
InviteCard::Flow InviteCard::flow_(tk::CanvasFactory& factory)
{
    const bool is_dm = invite_->is_direct;
    const float av_d = is_dm ? kAvatarD_DM : kAvatarD_GR;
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
         is_dm ? (invite_->inviter_display_name.empty() ? invite_->inviter_user_id
                                                        : invite_->inviter_display_name)
               : (invite_->room_name.empty() ? invite_->room_id : invite_->room_name));
    line(secondary_layout_, tk::FontRole::Body,
         is_dm ? invite_->inviter_user_id : invite_->room_topic);
    if (!is_dm)
    {
        line(invited_by_layout_, tk::FontRole::Small,
             tk::trf(tk::tr("Invited by {0}"), {who_(*invite_)}));
    }
    if (!invite_->reason.empty())
    {
        line(reason_layout_, tk::FontRole::Small,
             tk::trf(tk::tr("Reason: {0}"), {invite_->reason}));
    }

    auto height = [](const tk::CachedTextLayout& slot, float fallback)
    {
        return slot ? slot->measure().h : fallback;
    };
    Flow f;
    float y = av_d + kGap;
    f.name_y = y;
    y += height(name_layout_, kInviteCardNameH) + kGap * 0.5f;
    f.secondary_y = y;
    y += height(secondary_layout_, kSecondaryH) + kGap;
    if (!is_dm)
    {
        f.invited_by_y = y;
        y += height(invited_by_layout_, kInvitedByH) + kGap;
    }
    if (!invite_->reason.empty())
    {
        f.reason_y = y;
        y += height(reason_layout_, kReasonH) + kGap;
    }
    f.buttons_y = y;
    const float total = y + kBtnH + kPadY;
    f.top = bounds_.y + std::max(0.0f, (bounds_.h - total) * 0.5f);
    return f;
}

void InviteCard::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    tk::Widget::arrange(lc, bounds);

    if (!invite_.has_value())
    {
        return;
    }

    const bool is_dm = invite_->is_direct;
    const float btn_w = (kContentW - (is_dm ? kBtnGap * 2.0f : kBtnGap)) / (is_dm ? 3.0f : 2.0f);

    const Flow f = flow_(lc.factory);
    const float cx = bounds.x + (bounds.w - kContentW) * 0.5f;
    const float cy = f.top + f.buttons_y;

    // Button row.
    float bx = cx;
    if (accept_btn_)
    {
        accept_btn_->arrange(lc, {bx, cy, btn_w, kBtnH});
        bx += btn_w + kBtnGap;
    }
    if (decline_btn_)
    {
        decline_btn_->arrange(lc, {bx, cy, btn_w, kBtnH});
        bx += btn_w + kBtnGap;
    }
    if (block_btn_ && is_dm)
    {
        block_btn_->arrange(lc, {bx, cy, btn_w, kBtnH});
    }
}

// ── paint ─────────────────────────────────────────────────────────────────

void InviteCard::paint_before_children(tk::PaintCtx& ctx)
{
    if (!invite_.has_value())
    {
        return;
    }

    const auto& pal = ctx.theme.palette;
    auto& cv = ctx.canvas;
    const bool is_dm = invite_->is_direct;
    const float av_d = is_dm ? kAvatarD_DM : kAvatarD_GR;

    // Background.
    cv.fill_rect(bounds_, pal.bg);

    const Flow f = flow_(ctx.factory);
    const float cx = bounds_.x + (bounds_.w - kContentW) * 0.5f;
    const float cy = f.top;

    // ── Avatar ─────────────────────────────────────────────────────────────

    const std::string& av_mxc = is_dm ? invite_->inviter_avatar_url : invite_->room_avatar_url;
    const std::string& fallback_name = is_dm ? invite_->inviter_display_name : invite_->room_name;

    const tk::Point av_centre{cx + kContentW * 0.5f, cy + av_d * 0.5f};
    const tk::Image* av_img = nullptr;
    // MSC4278: when invite avatars are disabled, never resolve the avatar —
    // fall through to the initials circle for both the room (group) and
    // inviter (DM) avatar.
    if (image_provider_ && !av_mxc.empty() && tesseract::Settings::instance().invite_avatars)
    {
        av_img = image_provider_(av_mxc);
    }

    {
        std::string_view disp =
            fallback_name.empty() ? std::string_view("?") : std::string_view(fallback_name);
        draw_avatar(cv, av_img, av_centre, av_d, disp, pal.accent,
                    tk::accent_foreground(ctx.theme));
    }

    if (name_layout_)
    {
        const float tx = cx + (kContentW - name_layout_->measure().w) * 0.5f;
        cv.draw_text(*name_layout_, {tx, cy + f.name_y}, pal.text_primary);
    }
    if (secondary_layout_)
    {
        const float tx = cx + (kContentW - secondary_layout_->measure().w) * 0.5f;
        cv.draw_text(*secondary_layout_, {tx, cy + f.secondary_y}, pal.text_muted);
    }
    if (invited_by_layout_)
    {
        const float tx = cx + (kContentW - invited_by_layout_->measure().w) * 0.5f;
        cv.draw_text(*invited_by_layout_, {tx, cy + f.invited_by_y}, pal.text_muted);
    }
    if (reason_layout_)
    {
        const float tx = cx + (kContentW - reason_layout_->measure().w) * 0.5f;
        cv.draw_text(*reason_layout_, {tx, cy + f.reason_y}, pal.text_muted);
    }
}

// "@bob:x (Bob)": the name is the inviter's choice, so the id comes first
// where trimming cannot take it.
std::string InviteCard::who_(const tesseract::InviteInfo& i)
{
    if (i.inviter_display_name.empty() || i.inviter_display_name == i.inviter_user_id)
    {
        return i.inviter_user_id;
    }
    if (i.inviter_user_id.empty())
    {
        return i.inviter_display_name;
    }
    return tk::trf(tk::tr("{0} ({1})"), {i.inviter_user_id, i.inviter_display_name});
}

std::string InviteCard::access_name() const
{
    if (!invite_)
    {
        return {};
    }
    const auto& i = *invite_;
    // A group invite's card shows no id of its own, unlike a direct one.
    const std::string inviter =
        i.is_direct && !i.inviter_display_name.empty() ? i.inviter_display_name : who_(i);
    if (i.is_direct)
    {
        return tk::trf(tk::tr("{0} invited you to a direct message"), {inviter});
    }
    const std::string rn = i.room_name.empty() ? i.room_id : i.room_name;
    return tk::trf(tk::tr("{0} invited you to {1}"), {inviter, rn});
}

} // namespace tesseract::views
