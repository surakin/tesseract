#include "RoomPreviewView.h"
#include "media_utils.h"

#include "tk/i18n.h"
#include "tk/theme.h"

#include <algorithm>
#include <string>

namespace tesseract::views
{

namespace
{
// True when the code point at byte `i` belongs to the character before it:
// a combining mark, a joiner or what follows one, a variation selector, a skin
// tone, a tag, or the second half of a flag.
bool joins_cluster(const std::string& s, std::size_t i)
{
    auto decode = [&](std::size_t at) -> char32_t
    {
        const auto lead = static_cast<unsigned char>(s[at]);
        const int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
        char32_t c = extra ? lead & (0x3F >> extra) : lead;
        for (int k = 1; k <= extra && at + k < s.size(); ++k)
        {
            c = (c << 6) | (static_cast<unsigned char>(s[at + k]) & 0x3F);
        }
        return c;
    };
    auto previous = [&](std::size_t at)
    {
        do
        {
            --at;
        } while (at > 0 && (static_cast<unsigned char>(s[at]) & 0xC0) == 0x80);
        return at;
    };
    if (i == 0)
    {
        return false;
    }
    const char32_t c = decode(i);
    if (c == 0x200D || (c >= 0x300 && c <= 0x36F) || (c >= 0x20D0 && c <= 0x20FF) ||
        (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1F3FB && c <= 0x1F3FF) ||
        (c >= 0xE0020 && c <= 0xE007F) || decode(previous(i)) == 0x200D)
    {
        return true;
    }
    auto flag_letter = [](char32_t x)
    {
        return x >= 0x1F1E6 && x <= 0x1F1FF;
    };
    if (!flag_letter(c))
    {
        return false;
    }
    int before = 0;
    for (std::size_t at = i; at > 0; ++before)
    {
        at = previous(at);
        if (!flag_letter(decode(at)))
        {
            break;
        }
    }
    return before % 2 == 1;
}
} // namespace

// ── constructor ─────────────────────────────────────────────────────────────

RoomPreviewView::RoomPreviewView()
{
    auto join = tk::create_widget<tk::Button>(this, tk::tr("Join"), std::function<void()>{},
                                              tk::Button::Variant::Primary);
    join->set_on_click(
        [this]()
        {
            fire_join_();
        });
    join_btn_ = add_child(std::move(join));

    auto dismiss = tk::create_widget<tk::Button>(this, tk::tr("Dismiss"), std::function<void()>{},
                                                 tk::Button::Variant::Subtle);
    dismiss->set_on_click(
        [this]()
        {
            if (on_dismiss)
            {
                on_dismiss();
            }
        });
    dismiss_btn_ = add_child(std::move(dismiss));

    set_visible(false);
}

// ── public API ──────────────────────────────────────────────────────────────

void RoomPreviewView::set_summary(const tesseract::RoomSummary& s)
{
    summary_ = s;
    state_ = State::Idle;
    reset_layouts_();
    if (join_btn_)
    {
        join_btn_->set_enabled(s.membership != "ban");
        // Cosmetic only — fire_join_() still calls on_join() unconditionally;
        // ShellBase::join_room_command_ is what actually redirects
        // knock-required rooms to a knock request.
        join_btn_->set_label(wants_knock_() ? tk::tr("Request to Join") : tk::tr("Join"));
    }
    set_visible(true);
}

void RoomPreviewView::clear()
{
    summary_.reset();
    reset_layouts_();
    set_visible(false);
}

void RoomPreviewView::set_state(State s)
{
    state_ = s;
    if (join_btn_)
    {
        join_btn_->set_enabled(s == State::Idle && summary_ && summary_->membership != "ban");
    }
}

void RoomPreviewView::set_avatar_provider(AvatarProvider p)
{
    avatar_provider_ = std::move(p);
}

bool RoomPreviewView::join_button_enabled() const
{
    return join_btn_ && join_btn_->enabled();
}

void RoomPreviewView::trigger_join_for_test()
{
    fire_join_();
}

// ── private helpers ─────────────────────────────────────────────────────────

std::string RoomPreviewView::join_rule_label_() const
{
    if (!summary_)
    {
        return {};
    }
    const auto& jr = summary_->join_rule;
    if (jr == "public")
    {
        return tk::tr("Public");
    }
    if (jr == "knock")
    {
        return tk::tr("Knock to join");
    }
    if (jr == "invite")
    {
        return tk::tr("Invite-only");
    }
    if (jr == "restricted")
    {
        return tk::tr("Restricted");
    }
    if (jr == "knock_restricted")
    {
        return tk::tr("Knock (restricted)");
    }
    return tk::tr("Private");
}

// The name is remote-controlled and can be huge, so it is cut to kNameMaxLines.
// Done on the string: not every backend honours max_height on wrapped text.
std::unique_ptr<tk::TextLayout> RoomPreviewView::build_name_(tk::CanvasFactory& factory,
                                                             const std::string& name,
                                                             const tk::TextStyle& style)
{
    auto full = factory.build_text(name, style);
    if (!full || full->line_count() <= kNameMaxLines)
    {
        return full;
    }

    // Byte offsets where a UTF-8 code point starts, i.e. the possible cuts.
    std::vector<std::size_t> cuts;
    for (std::size_t i = 0; i < name.size(); ++i)
    {
        if ((static_cast<unsigned char>(name[i]) & 0xC0) != 0x80 && !joins_cluster(name, i))
        {
            cuts.push_back(i);
        }
    }

    // Longest prefix that still fits with the ellipsis.
    std::unique_ptr<tk::TextLayout> best;
    std::size_t lo = 0;
    std::size_t hi = cuts.size();
    while (lo < hi)
    {
        const std::size_t mid = lo + (hi - lo) / 2;
        auto candidate = factory.build_text(name.substr(0, cuts[mid]) + "\xe2\x80\xa6", style);
        if (candidate && candidate->line_count() <= kNameMaxLines)
        {
            best = std::move(candidate);
            lo = mid + 1;
        }
        else
        {
            hi = mid;
        }
    }
    return best;
}

void RoomPreviewView::reset_layouts_()
{
    name_layout_.reset();
    alias_layout_.reset();
    topic_layout_.reset();
    meta_layout_.reset();
    factory_seen_ = nullptr;
    last_bounds_h_ = -1.0f;
}

void RoomPreviewView::fire_join_()
{
    if (!summary_)
    {
        return;
    }
    if (on_join)
    {
        on_join(summary_->room_id);
    }
}

bool RoomPreviewView::wants_knock_() const
{
    if (!summary_)
    {
        return false;
    }
    return (summary_->join_rule == "knock" || summary_->join_rule == "knock_restricted") &&
           summary_->membership != "join" && summary_->membership != "knock";
}

// ── layout ───────────────────────────────────────────────────────────────────

float RoomPreviewView::text_width_for(float panel_w)
{
    const float avail = std::max(0.0f, panel_w - 2.0f * kPadX);
    return std::min(avail, std::max(kContentW, panel_w * kTextWidthFraction));
}

tk::Size RoomPreviewView::measure(tk::LayoutCtx&, tk::Size constraints)
{
    return constraints;
}

void RoomPreviewView::arrange(tk::LayoutCtx& lc, tk::Rect bounds)
{
    bounds_ = bounds;
    if (!summary_)
    {
        return;
    }

    // Pin buttons to the bottom of the panel so the topic can grow freely.
    const float row_w = std::min(kContentW, std::max(0.0f, bounds.w - 2.0f * kPadX));
    const float cx = bounds.x + (bounds.w - row_w) * 0.5f;
    const float btn_y = bounds.y + bounds.h - kPadY - kBtnH;
    const float btn_w = std::max(0.0f, (row_w - kBtnGap) * 0.5f);
    if (join_btn_)
    {
        join_btn_->arrange(lc, {cx, btn_y, btn_w, kBtnH});
    }
    if (dismiss_btn_)
    {
        dismiss_btn_->arrange(lc, {cx + btn_w + kBtnGap, btn_y, btn_w, kBtnH});
    }
}

// ── paint ────────────────────────────────────────────────────────────────────

void RoomPreviewView::paint_before_children(tk::PaintCtx& ctx)
{
    if (!summary_)
    {
        return;
    }

    const auto& pal = ctx.theme.palette;
    const auto& s = *summary_;
    auto& cv = ctx.canvas;

    cv.fill_rect(bounds_, pal.bg);

    const float text_w = text_width_for(bounds_.w);
    if (&ctx.factory != factory_seen_ || text_w != last_text_w_)
    {
        reset_layouts_();
        factory_seen_ = &ctx.factory;
        last_text_w_ = text_w;
    }

    // Fixed single-line layouts (don't depend on available height).
    if (!name_layout_)
    {
        tk::TextStyle name_style{};
        name_style.role = tk::FontRole::Title;
        name_style.wrap = true;
        name_style.max_width = text_w;
        const std::string& nm = s.name.empty() ? s.room_id : s.name;
        name_layout_ = build_name_(ctx.factory, nm, name_style);

        tk::TextStyle meta_style{};
        meta_style.role = tk::FontRole::SidebarPreview;
        meta_style.trim = tk::TextTrim::Ellipsis;
        meta_style.max_width = text_w;
        const std::string meta = tk::trf(
            tk::tr("{0} \xc2\xb7 {1}"),
            {tk::trf(tk::trn("{0} member", "{0} members", static_cast<long>(s.num_joined_members)),
                     {std::to_string(s.num_joined_members)}),
             join_rule_label_()});
        meta_layout_ = ctx.factory.build_text(meta, meta_style);

        if (!s.canonical_alias.empty())
        {
            tk::TextStyle alias_style{};
            alias_style.role = tk::FontRole::Body;
            alias_style.trim = tk::TextTrim::Ellipsis;
            alias_style.max_width = text_w;
            alias_layout_ = ctx.factory.build_text(s.canonical_alias, alias_style);
        }
    }

    // Topic layout depends on available vertical space; rebuild when height changes.
    if (!s.topic.empty() && (bounds_.h != last_bounds_h_ || !topic_layout_))
    {
        last_bounds_h_ = bounds_.h;
        topic_layout_.reset();

        // Compute how far down the content starts at the topic row.
        float cy_topic = bounds_.y + kPadY + kAvatarD + kGap;
        if (name_layout_)
        {
            cy_topic += name_layout_->measure().h + kGap * 0.5f;
        }
        if (alias_layout_)
        {
            cy_topic += alias_layout_->measure().h + kGap * 0.5f;
        }

        // Reserve space below: gap + meta + gap + buttons + bottom pad.
        const float meta_h = meta_layout_ ? meta_layout_->measure().h : 16.0f;
        const float btn_y = bounds_.y + bounds_.h - kPadY - kBtnH;
        const float max_h = btn_y - kGap - meta_h - kGap - cy_topic;

        tk::TextStyle ts{};
        ts.role = tk::FontRole::Body;
        ts.trim = tk::TextTrim::Ellipsis;
        ts.wrap = true;
        ts.max_width = text_w;
        ts.max_height = std::max(16.0f, max_h);
        topic_layout_ = ctx.factory.build_text(s.topic, ts);
    }

    const float cx = bounds_.x + (bounds_.w - text_w) * 0.5f;
    float cy = bounds_.y + kPadY;

    // ── Avatar ────────────────────────────────────────────────────────────

    const tk::Point av_centre{cx + text_w * 0.5f, cy + kAvatarD * 0.5f};
    const tk::Image* av_img =
        (!s.avatar_url.empty() && avatar_provider_) ? avatar_provider_(s.avatar_url) : nullptr;
    if (!av_img && !s.avatar_url.empty() && on_avatar_needed)
    {
        on_avatar_needed(s.avatar_url);
    }

    const std::string& initials_src = s.name.empty() ? s.room_id : s.name;
    draw_avatar(cv, av_img, av_centre, kAvatarD, initials_src, pal.avatar_initials_bg,
                pal.avatar_initials_text);
    cy += kAvatarD + kGap;

    // ── Name ──────────────────────────────────────────────────────────────

    if (name_layout_)
    {
        const auto nm = name_layout_->measure();
        cv.draw_text(*name_layout_, {cx + (text_w - nm.w) * 0.5f, cy}, pal.text_primary);
        cy += nm.h + kGap * 0.5f;
    }

    // ── Alias ─────────────────────────────────────────────────────────────

    if (alias_layout_)
    {
        const auto al = alias_layout_->measure();
        cv.draw_text(*alias_layout_, {cx + (text_w - al.w) * 0.5f, cy}, pal.text_secondary);
        cy += al.h + kGap * 0.5f;
    }

    // ── Topic ─────────────────────────────────────────────────────────────

    if (topic_layout_)
    {
        const auto tp = topic_layout_->measure();
        cv.draw_text(*topic_layout_, {cx + (text_w - tp.w) * 0.5f, cy}, pal.text_secondary);
        cy += tp.h + kGap;
    }

    // ── Meta: member count + join rule ────────────────────────────────────
    // Pinned just above the button row so it stays anchored to the bottom
    // regardless of how much vertical space the topic occupies.

    if (meta_layout_)
    {
        const auto mt = meta_layout_->measure();
        const float btn_y = bounds_.y + bounds_.h - kPadY - kBtnH;
        cv.draw_text(*meta_layout_, {cx + (text_w - mt.w) * 0.5f, btn_y - kGap - mt.h},
                     pal.text_secondary);
    }
}

std::string RoomPreviewView::access_name() const
{
    if (!summary_)
    {
        return {};
    }
    const auto& s = *summary_;
    std::string name =
        s.name.empty() ? (s.canonical_alias.empty() ? s.room_id : s.canonical_alias) : s.name;
    name += ", " +
            tk::trf(tk::trn("{0} member", "{0} members", static_cast<long>(s.num_joined_members)),
                    {std::to_string(s.num_joined_members)});
    if (!s.topic.empty())
    {
        name += ": " + s.topic;
    }
    return name;
}

} // namespace tesseract::views
