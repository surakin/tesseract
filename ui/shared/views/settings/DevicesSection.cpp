#include "DevicesSection.h"

#include "SettingsGroup.h"

#include "tesseract/settings.h"
#include "tk/controls.h"
#include "tk/i18n.h"
#include "tk/layout.h"
#include "tk/scrollable_base.h"
#include "tk/theme.h"
#include "tk/widget.h"

#include <tesseract/visual.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

namespace tesseract::views
{

namespace
{

constexpr float kRowPadX = 12.0f;
constexpr float kRowPadY = 10.0f;
constexpr float kRowMinH = 64.0f;
constexpr float kDevicesSectionChipPadX = 8.0f;
constexpr float kChipH = 18.0f;
constexpr float kChipGap = 6.0f;
constexpr float kDevicesSectionLineGap = 4.0f;
constexpr float kDevicesSectionErrorGap = 4.0f;
constexpr float kButtonGap = 8.0f;
constexpr float kRowRadius = tesseract::visual::kRadiusSM;
// Share of the tab's viewport height the device list may occupy before it scrolls.
constexpr float kDeviceListViewportFraction = 0.5f;

std::string format_relative_ts(std::uint64_t ts_ms)
{
    if (ts_ms == 0)
    {
        return tk::tr("never");
    }

    using namespace std::chrono;
    const auto now = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    if (static_cast<std::int64_t>(ts_ms) > now + 60'000)
    {
        return tk::tr("in the future"); // clock skew
    }

    const auto delta_ms =
        std::cmp_greater(now, ts_ms) ? (now - static_cast<std::int64_t>(ts_ms)) : 0;
    const auto secs = delta_ms / 1000;
    if (secs < 60)
    {
        return tk::tr("just now");
    }
    // Same short units as the Activity Monitor ("5m", "3h", "2d").
    std::string span;
    if (secs < 3600)
    {
        span = tk::trf(tk::tr("{0}m"), {std::to_string(secs / 60)});
    }
    else if (secs < 86400)
    {
        span = tk::trf(tk::tr("{0}h"), {std::to_string(secs / 3600)});
    }
    else if (secs < 86400 * 30)
    {
        span = tk::trf(tk::tr("{0}d"), {std::to_string(secs / 86400)});
    }
    else
    {
        span = tk::trf(tk::tr("{0}mo"), {std::to_string(secs / (86400 * 30))});
    }
    return tk::trf(tk::tr("{0} ago"), {span});
}

std::string compose_subline(const tesseract::Client::Device& d)
{
    std::string out = d.id;
    if (!d.last_seen_ip.empty())
    {
        out += "  •  ";
        out += d.last_seen_ip;
    }
    if (d.last_seen_ts != 0)
    {
        out += "  •  ";
        out += format_relative_ts(d.last_seen_ts);
    }
    return out;
}

} // namespace

std::string url_destination_host(const std::string& url)
{
    const auto scheme_end = url.find("://");
    if (scheme_end == std::string::npos)
    {
        return {};
    }
    const std::size_t start = scheme_end + 3;
    const std::size_t end = url.find_first_of("/?#", start);
    std::string authority =
        url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (const auto at = authority.rfind('@'); at != std::string::npos)
    {
        authority.erase(0, at + 1);
    }
    return authority;
}

// ---------------------------------------------------------------------------
// DeviceRow — one device's row. Owns its action buttons as children and paints
// its own text + chips. Switches between "normal" (Sign out) and "UIA pending"
// (Confirm in browser / I've confirmed / Cancel) states.
// ---------------------------------------------------------------------------

class DevicesSection::DeviceRow : public tk::Widget
{
public:
    DeviceRow(tesseract::Client::Device device, std::function<void(std::string)> on_delete,
              std::function<void(std::string, std::string)> on_confirm,
              std::function<void(std::string)> on_cancel);

    const std::string& device_id() const
    {
        return device_.id;
    }

    void set_busy(bool busy);
    void set_error(std::string err);
    void enter_uia(std::string fallback_url, std::string session);
    void clear_uia();
    bool in_uia() const
    {
        return uia_;
    }
    const std::string& uia_url() const
    {
        return uia_fallback_url_;
    }
    const std::string& uia_session() const
    {
        return uia_session_;
    }

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint_before_children(tk::PaintCtx&) override;

    // Accessibility: a named Group so a screen reader hears the device name +
    // verification + last-seen (all canvas-painted) before tabbing into the
    // row's action buttons.
    tk::Role access_role() const override
    {
        return tk::Role::Group;
    }
    std::string access_name() const override
    {
        std::string n = device_.display_name.empty() ? tk::tr("(no name)") : device_.display_name;
        if (device_.is_current)
        {
            n = tk::trf(tk::tr("{0}, {1}"), {n, tk::tr("This device")});
        }
        if (device_.verification == tesseract::Client::DeviceVerification::Verified)
        {
            n = tk::trf(tk::tr("{0}, {1}"), {n, tk::tr("Confirmed")});
        }
        else if (device_.verification == tesseract::Client::DeviceVerification::Unverified)
        {
            n = tk::trf(tk::tr("{0}, {1}"), {n, tk::tr("Unconfirmed")});
        }
        return tk::trf(tk::tr("{0}, {1}"), {n, compose_subline(device_)});
    }

private:
    void rebuild_buttons_();
    void invalidate_text_();
    // Shapes what is missing for a row `width` wide and returns its height.
    float build_text_(tk::LayoutCtx& ctx, float width);

    tesseract::Client::Device device_;

    bool busy_ = false;
    std::string error_;
    bool uia_ = false;
    std::string uia_fallback_url_;
    std::string uia_session_;

    std::function<void(std::string)> on_delete_;
    std::function<void(std::string, std::string)> on_confirm_;
    std::function<void(std::string)> on_cancel_;

    // Borrowed pointers; ownership lives with this widget's child slots.
    tk::Button* signout_btn_ = nullptr;
    tk::Button* open_btn_ = nullptr;
    tk::Button* confirm_btn_ = nullptr;
    tk::Button* cancel_btn_ = nullptr;

    // Cached text layouts. Rebuilt when content or width changes.
    tk::CachedTextLayout name_layout_;
    tk::CachedTextLayout sub_layout_;
    tk::CachedTextLayout verif_layout_;
    tk::CachedTextLayout this_dev_layout_;
    tk::CachedTextLayout uia_hint_layout_;
    tk::CachedTextLayout error_layout_;
    tk::CachedTextLayout busy_layout_;
    float cached_w_ = -1;
};

DevicesSection::DeviceRow::DeviceRow(tesseract::Client::Device device,
                                     std::function<void(std::string)> on_delete,
                                     std::function<void(std::string, std::string)> on_confirm,
                                     std::function<void(std::string)> on_cancel)
    : device_(std::move(device)), on_delete_(std::move(on_delete)),
      on_confirm_(std::move(on_confirm)), on_cancel_(std::move(on_cancel))
{
    rebuild_buttons_();
}

void DevicesSection::DeviceRow::rebuild_buttons_()
{
    // Drop the old buttons and rebuild from current state. Cheap; this only
    // runs on state transitions (Sign out → UIA, UIA → normal).
    clear_children();
    signout_btn_ = nullptr;
    open_btn_ = nullptr;
    confirm_btn_ = nullptr;
    cancel_btn_ = nullptr;

    if (uia_)
    {
        // The page is on the homeserver's own host and asks for credentials, so
        // the destination is named on the button before the user opens it.
        const std::string url = uia_fallback_url_;
        const std::string host = url_destination_host(url);
        const std::string open_label = host.empty()
                                           ? tk::tr("Open in browser")
                                           : tk::trf(tk::tr("Open in browser ({0})"), {host});
        auto open = tk::create_widget<tk::Button>(this, open_label, std::function<void()>{},
                                                  tk::Button::Variant::Subtle);
        open->set_on_click(
            [url]
            {
                tesseract::Client::open_in_browser(url);
            });
        open_btn_ = add_child(std::move(open));

        auto confirm =
            tk::create_widget<tk::Button>(this, tk::tr("I've confirmed"), std::function<void()>{},
                                          tk::Button::Variant::Destructive);
        confirm->set_on_click(
            [this]
            {
                if (on_confirm_)
                {
                    on_confirm_(device_.id, uia_session_);
                }
            });
        confirm_btn_ = add_child(std::move(confirm));

        auto cancel = tk::create_widget<tk::Button>(this, tk::tr("Cancel"), std::function<void()>{},
                                                    tk::Button::Variant::Subtle);
        const std::string id_for_cancel = device_.id;
        auto on_cancel = on_cancel_;
        cancel->set_on_click(
            [on_cancel, id_for_cancel]
            {
                if (on_cancel)
                {
                    on_cancel(id_for_cancel);
                }
            });
        cancel_btn_ = add_child(std::move(cancel));
    }
    else if (!device_.is_current)
    {
        auto signout = tk::create_widget<tk::Button>(
            this, tk::tr("Sign out"), std::function<void()>{}, tk::Button::Variant::Destructive);
        signout->set_on_click(
            [this]
            {
                if (busy_)
                {
                    return;
                }
                if (on_delete_)
                {
                    on_delete_(device_.id);
                }
            });
        signout->set_enabled(!busy_);
        signout_btn_ = add_child(std::move(signout));
    }
}

void DevicesSection::DeviceRow::invalidate_text_()
{
    name_layout_.reset();
    sub_layout_.reset();
    verif_layout_.reset();
    this_dev_layout_.reset();
    uia_hint_layout_.reset();
    error_layout_.reset();
    busy_layout_.reset();
    cached_w_ = -1;
}

void DevicesSection::DeviceRow::set_busy(bool busy)
{
    if (busy_ == busy)
    {
        return;
    }
    busy_ = busy;
    if (signout_btn_)
    {
        signout_btn_->set_enabled(!busy_);
    }
    busy_layout_.reset();
}

void DevicesSection::DeviceRow::set_error(std::string err)
{
    error_ = std::move(err);
    error_layout_.reset();
}

void DevicesSection::DeviceRow::enter_uia(std::string fallback_url, std::string session)
{
    uia_fallback_url_ = std::move(fallback_url);
    uia_session_ = std::move(session);
    uia_ = true;
    error_.clear();
    invalidate_text_();
    rebuild_buttons_();
}

void DevicesSection::DeviceRow::clear_uia()
{
    if (!uia_)
    {
        return;
    }
    uia_ = false;
    uia_fallback_url_.clear();
    uia_session_.clear();
    busy_ = false;
    invalidate_text_();
    rebuild_buttons_();
}

float DevicesSection::DeviceRow::build_text_(tk::LayoutCtx& ctx, float width)
{
    float buttons_w = 0.0f;
    for (tk::Button* btn : {cancel_btn_, confirm_btn_, open_btn_, signout_btn_})
    {
        if (btn)
        {
            buttons_w += btn->measure(ctx, {width, kRowMinH}).w + kButtonGap;
        }
    }
    const float text_w = std::max(40.0f, width - 2.0f * kRowPadX - buttons_w);
    if (text_w != cached_w_)
    {
        invalidate_text_();
        cached_w_ = text_w;
    }

    // Lazily build each text layout independently — set_busy/set_error/
    // enter_uia/clear_uia reset just the affected cache, so we can't gate
    // every rebuild behind `if (!name_layout_)`.
    if (!sub_layout_)
    {
        tk::TextStyle sub_st;
        sub_st.role = tk::FontRole::Small;
        sub_st.trim = tk::TextTrim::Ellipsis;
        sub_st.max_width = text_w;
        sub_layout_ = ctx.factory.build_text(compose_subline(device_), sub_st);
    }
    if (!verif_layout_)
    {
        tk::TextStyle chip_st;
        chip_st.role = tk::FontRole::UiSemibold;
        std::string verif_label = tk::tr("Unknown");
        if (device_.verification == tesseract::Client::DeviceVerification::Verified)
        {
            verif_label = tk::tr("Confirmed");
        }
        else if (device_.verification == tesseract::Client::DeviceVerification::Unverified)
        {
            verif_label = tk::tr("Unconfirmed");
        }
        verif_layout_ = ctx.factory.build_text(verif_label, chip_st);
    }
    if (device_.is_current && !this_dev_layout_)
    {
        tk::TextStyle chip_st;
        chip_st.role = tk::FontRole::UiSemibold;
        this_dev_layout_ = ctx.factory.build_text(tk::tr("This device"), chip_st);
    }
    float chips_w = 0.0f;
    for (const auto* chip : {&this_dev_layout_, &verif_layout_})
    {
        if (*chip)
        {
            chips_w += (*chip)->measure().w + 2.0f * kDevicesSectionChipPadX + kChipGap;
        }
    }
    const float name_w = std::max(40.0f, text_w - chips_w);
    if (!name_layout_)
    {
        tk::TextStyle name_st;
        name_st.role = tk::FontRole::Title;
        name_st.trim = tk::TextTrim::Ellipsis;
        name_st.max_width = name_w;
        name_layout_ = ctx.factory.build_text(
            device_.display_name.empty() ? tk::tr("(no name)") : device_.display_name, name_st);
    }
    if (uia_ && !uia_hint_layout_)
    {
        tk::TextStyle hint_st;
        hint_st.role = tk::FontRole::Small;
        hint_st.wrap = true;
        hint_st.max_width = text_w;
        uia_hint_layout_ =
            ctx.factory.build_text(tk::tr("Complete sign-out in the browser, then click \"I've "
                                          "confirmed\"."),
                                   hint_st);
    }
    if (!error_.empty() && !error_layout_)
    {
        tk::TextStyle err_st;
        err_st.role = tk::FontRole::Small;
        err_st.wrap = true;
        err_st.max_width = text_w;
        error_layout_ = ctx.factory.build_text(error_, err_st);
    }
    if (busy_ && !busy_layout_)
    {
        tk::TextStyle busy_st;
        busy_st.role = tk::FontRole::Small;
        busy_layout_ = ctx.factory.build_text(tk::tr("Working…"), busy_st);
    }

    float h = 2.0f * kRowPadY;
    const tk::CachedTextLayout* third = uia_              ? &uia_hint_layout_
                                        : !error_.empty() ? &error_layout_
                                        : busy_           ? &busy_layout_
                                                          : nullptr;
    for (const tk::CachedTextLayout* line :
         {static_cast<const tk::CachedTextLayout*>(&name_layout_),
          static_cast<const tk::CachedTextLayout*>(&sub_layout_), third})
    {
        if (line && *line)
        {
            h += (*line)->measure().h + kDevicesSectionLineGap;
        }
    }
    return std::max(kRowMinH, h - kDevicesSectionLineGap);
}

tk::Size DevicesSection::DeviceRow::measure(tk::LayoutCtx& ctx, tk::Size constraints)
{
    // Content-driven height, with a floor so short rows still look like rows.
    return {constraints.w, build_text_(ctx, constraints.w)};
}

void DevicesSection::DeviceRow::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;

    build_text_(ctx, bounds.w);

    // Arrange buttons along the right edge at the row's vertical centre.
    auto place_button = [&](tk::Button* btn, float right_x, float& used)
    {
        if (!btn)
        {
            return;
        }
        tk::Size sz = btn->measure(ctx, {bounds.w, kRowMinH});
        const float w = sz.w;
        const float h = std::min(sz.h, kRowMinH - 2.0f * 4.0f);
        const float x = right_x - used - w;
        const float y = bounds.y + (bounds.h - h) * 0.5f;
        btn->arrange(ctx, {x, y, w, h});
        used += w + kButtonGap;
    };
    const float right_x = bounds.x + bounds.w - kRowPadX;
    float used = 0.0f;
    place_button(cancel_btn_, right_x, used);
    place_button(confirm_btn_, right_x, used);
    place_button(open_btn_, right_x, used);
    place_button(signout_btn_, right_x, used);
}

void DevicesSection::DeviceRow::paint_before_children(tk::PaintCtx& ctx)
{
    const auto& pal = ctx.theme.palette;

    // Subtle row card.
    ctx.canvas.fill_rounded_rect(bounds_, kRowRadius, pal.compose_card_bg);

    const float left = bounds_.x + kRowPadX;
    float y = bounds_.y + kRowPadY;
    const float right = bounds_.x + bounds_.w - kRowPadX;

    // First line: name + chips.
    if (name_layout_)
    {
        tk::Size sz = name_layout_->measure();
        ctx.canvas.draw_text(*name_layout_, {left, y}, pal.text_primary);

        float chip_x = left + sz.w + kChipGap;
        const float chip_y = y + 2.0f;

        // "This device" chip.
        if (this_dev_layout_)
        {
            tk::Size cs = this_dev_layout_->measure();
            const tk::Rect chip = {chip_x, chip_y, cs.w + 2.0f * kDevicesSectionChipPadX, kChipH};
            ctx.canvas.fill_rounded_rect(chip, kChipH * 0.5f, pal.accent);
            ctx.canvas.draw_text(
                *this_dev_layout_,
                {chip_x + kDevicesSectionChipPadX, chip_y + (kChipH - cs.h) * 0.5f},
                pal.text_on_accent);
            chip_x += chip.w + kChipGap;
        }

        // Verification chip (colour by state).
        if (verif_layout_)
        {
            tk::Size cs = verif_layout_->measure();
            const tk::Rect chip = {chip_x, chip_y, cs.w + 2.0f * kDevicesSectionChipPadX, kChipH};
            tk::Color bg = pal.chip_bg;
            tk::Color fg = pal.chip_text;
            if (device_.verification == tesseract::Client::DeviceVerification::Verified)
            {
                bg = pal.accent;
                fg = pal.text_on_accent;
            }
            else if (device_.verification == tesseract::Client::DeviceVerification::Unverified)
            {
                bg = pal.destructive;
                fg = pal.text_on_accent;
            }
            // Clip to avoid overlapping with action buttons on narrow rows.
            const float max_right = right - 2.0f * kDevicesSectionChipPadX;
            if (chip.x + chip.w <= max_right)
            {
                ctx.canvas.fill_rounded_rect(chip, kChipH * 0.5f, bg);
                ctx.canvas.draw_text(
                    *verif_layout_,
                    {chip_x + kDevicesSectionChipPadX, chip_y + (kChipH - cs.h) * 0.5f}, fg);
            }
        }

        y += sz.h + kDevicesSectionLineGap;
    }

    // Second line: device id • last seen.
    if (sub_layout_)
    {
        ctx.canvas.draw_text(*sub_layout_, {left, y}, pal.text_muted);
        y += sub_layout_->measure().h + kDevicesSectionLineGap;
    }

    // UIA hint or error or busy text.
    if (uia_ && uia_hint_layout_)
    {
        ctx.canvas.draw_text(*uia_hint_layout_, {left, y}, pal.text_secondary);
    }
    else if (!error_.empty() && error_layout_)
    {
        ctx.canvas.draw_text(*error_layout_, {left, y}, pal.destructive);
    }
    else if (busy_ && busy_layout_)
    {
        ctx.canvas.draw_text(*busy_layout_, {left, y}, pal.text_muted);
    }
}
// ---------------------------------------------------------------------------
// DeviceList — the "Devices" group's scrollable body. Owns a VBox of rows (or
// the loading / empty label) and measures to min(content, cap), where the cap
// is half the tab's viewport but never less than kMinVisibleRows rows. Wheel
// events it can't use (content fits, or it is pinned at an edge) return false
// so Widget::dispatch_wheel falls through to the outer SettingsPage.
// Mirrors KnownPacksList.
// ---------------------------------------------------------------------------

class DevicesSection::DeviceList : public tk::ScrollableBase
{
public:
    DeviceList()
    {
        auto content = tk::create_widget<tk::VBox>(this);
        content->set_spacing(kRowSpacing);
        content_ = add_child(std::move(content));
    }

    tk::VBox* content()
    {
        return content_;
    }

    void set_max_height(float h)
    {
        max_height_ = h;
    }

    // Natural height of one row stack of `kMinVisibleRows` rows.
    static constexpr float min_height()
    {
        return kMinVisibleRows * kRowMinH + (kMinVisibleRows - 1) * kRowSpacing;
    }

    tk::Size measure(tk::LayoutCtx& ctx, tk::Size constraints) override
    {
        const float natural = content_->measure(ctx, {constraints.w, kUnbounded}).h;
        const float cap = std::max(max_height_, min_height());
        return {constraints.w, std::min(natural, cap)};
    }

    void arrange(tk::LayoutCtx& ctx, tk::Rect bounds) override
    {
        bounds_ = bounds; // required: otherwise pointer events are dropped

        content_height_ = content_->measure(ctx, {bounds.w, kUnbounded}).h;
        clamp_scroll();
        const float laid_h = std::max(bounds.h, content_height_);
        content_->arrange(ctx, {bounds.x, bounds.y - scroll_y_, bounds.w, laid_h});
    }

    void paint_before_children(tk::PaintCtx& ctx) override
    {
        step_kinetic();
        // A wheel event only repaints, so re-place content at the live offset.
        tk::LayoutCtx lc{ctx.factory, ctx.theme};
        const float laid_h = std::max(bounds_.h, content_height_);
        content_->arrange(lc, {bounds_.x, bounds_.y - scroll_y_, bounds_.w, laid_h});
        ctx.canvas.push_clip_rect(bounds_);
    }

    void paint_after_children(tk::PaintCtx& ctx) override
    {
        ctx.canvas.pop_clip();
        paint_scrollbar(ctx);
    }

    bool on_wheel(tk::Point, float, float dy, bool is_touchpad) override
    {
        return on_wheel_scroll(dy, is_touchpad);
    }

    tk::Widget* dispatch_pointer_down(tk::Point world) override
    {
        if (!visible() || !contains_world(world))
        {
            return nullptr;
        }
        const tk::Point local = world_to_local(world);
        if (thumb_hit(local) && scrollbar_on_pointer_down(local))
        {
            return this;
        }
        return tk::Widget::dispatch_pointer_down(world);
    }
    void on_pointer_drag(tk::Point local) override
    {
        scrollbar_on_pointer_drag(local);
    }
    void on_pointer_up(tk::Point, bool) override
    {
        scrollbar_on_pointer_up();
    }

    float max_height_for_testing() const
    {
        return std::max(max_height_, min_height());
    }
    float scroll_y_for_testing() const
    {
        return scroll_y_;
    }
    float content_height_for_testing() const
    {
        return content_height_;
    }

protected:
    float content_height() const override
    {
        return content_height_;
    }

private:
    static constexpr float kRowSpacing = 6.0f; // matches SettingsGroup's row spacing
    static constexpr int kMinVisibleRows = 3;
    static constexpr float kUnbounded = 1.0e6f;

    tk::VBox* content_ = nullptr;
    float content_height_ = 0.0f;
    float max_height_ = 0.0f;
};

// ---------------------------------------------------------------------------
// DevicesSection
// ---------------------------------------------------------------------------

DevicesSection::DevicesSection(SettingBinder& binder)
{
    using S = tesseract::Settings;
    const auto& s = S::instance();

    auto* devices_group = add_group(tk::tr("Devices"));
    list_ = devices_group->add_widget(tk::create_widget<DeviceList>(this));

    // ── Encryption ────────────────────────────────────────────────────────────
    auto* enc_group = add_group(tk::tr("Encryption"));

    auto note = tk::create_widget<tk::Label>(
        this, tk::tr("No keyring was available: your sign-in details are saved "
                     "unencrypted on this computer."));
    note->set_wrap(true);
    note->set_visible(false);
    secrets_note_ = enc_group->add_widget(std::move(note));

    auto exclude_cb = tk::create_widget<tk::CheckButton>(
        this, tk::tr("Exclude unconfirmed devices"), s.exclude_insecure_devices);
    exclude_insecure_cb_ = enc_group->add_widget(std::move(exclude_cb));
    binder.bind(exclude_insecure_cb_, &S::exclude_insecure_devices, SettingKey::ExcludeInsecure);
    exclude_insecure_cb_->on_hover_enter = [this]
    {
        if (host_)
        {
            host_->show_tooltip(
                exclude_insecure_cb_,
                tk::tr("Only send encrypted messages to devices their owner has "
                       "confirmed, and hide messages sent from devices that aren't. "
                       "This device must be confirmed to send, and people whose "
                       "clients don't confirm their devices won't see your messages."),
                exclude_insecure_cb_->bounds());
        }
    };
    exclude_insecure_cb_->on_hover_leave = [this]
    {
        if (host_)
        {
            host_->hide_tooltip(exclude_insecure_cb_);
        }
    };

    auto block_cb = tk::create_widget<tk::CheckButton>(
        this, tk::tr("Don't send to people with unconfirmed devices"),
        s.block_sends_on_unverified_devices);
    block_unverified_cb_ = enc_group->add_widget(std::move(block_cb));
    binder.bind(block_unverified_cb_, &S::block_sends_on_unverified_devices,
                SettingKey::BlockOnUnverified);
    block_unverified_cb_->on_hover_enter = [this]
    {
        if (host_)
        {
            host_->show_tooltip(
                block_unverified_cb_,
                tk::tr("Refuse to send a message while someone you confirmed has a "
                       "device they haven't confirmed, or their digital identity has "
                       "changed. Turn this off to send to every device regardless; "
                       "you will no longer be warned about identity changes when "
                       "sending."),
                block_unverified_cb_->bounds());
        }
    };
    block_unverified_cb_->on_hover_leave = [this]
    {
        if (host_)
        {
            host_->hide_tooltip(block_unverified_cb_);
        }
    };

    // ── Message keys ──────────────────────────────────────────────────────────
    auto* keys_group = add_group(tk::tr("Message keys"));

    keys_group->add_widget(tk::create_widget<tk::Button>(this, tk::tr("Export message keys…"),
                                                         [this]
                                                         {
                                                             if (on_export_keys)
                                                             {
                                                                 on_export_keys();
                                                             }
                                                         }));

    keys_group->add_widget(tk::create_widget<tk::Button>(this, tk::tr("Import message keys…"),
                                                         [this]
                                                         {
                                                             if (on_import_keys)
                                                             {
                                                                 on_import_keys();
                                                             }
                                                         }));

    // ── Danger zone ───────────────────────────────────────────────────────────
    auto* danger_group = add_group(tk::tr("Danger zone"));

    danger_group->add_widget(tk::create_widget<tk::Button>(
        this, tk::tr("Reset digital identity…"),
        [this]
        {
            if (on_reset_identity)
            {
                on_reset_identity();
            }
        },
        tk::Button::Variant::Destructive));
}

void DevicesSection::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    // The list may take up to half of the visible tab; set before the base lays out.
    list_->set_max_height(bounds.h * kDeviceListViewportFraction);
    SettingsPage::arrange(ctx, bounds);
}

void DevicesSection::paint_before_children(tk::PaintCtx& ctx)
{
    host_ = ctx.host;
    SettingsPage::paint_before_children(ctx);
}

DevicesSection::~DevicesSection() = default;

void DevicesSection::set_loading(bool loading)
{
    if (loading_ == loading)
    {
        return;
    }
    loading_ = loading;
    rebuild_();
}

void DevicesSection::set_secrets_unprotected(bool unprotected)
{
    secrets_note_->set_visible(unprotected);
}

void DevicesSection::set_current_device_id(std::string id)
{
    if (current_device_id_ == id)
    {
        return;
    }
    current_device_id_ = std::move(id);
    // Update is_current on the cached devices so the list re-renders correctly
    // when set_current_device_id arrives before/after set_devices.
    for (auto& d : devices_)
    {
        d.is_current = (d.id == current_device_id_);
    }
    rebuild_();
}

void DevicesSection::set_devices(std::vector<tesseract::Client::Device> devices)
{
    devices_ = std::move(devices);
    if (!current_device_id_.empty())
    {
        for (auto& d : devices_)
        {
            d.is_current = (d.id == current_device_id_);
        }
    }
    loading_ = false;
    rebuild_();
}

void DevicesSection::set_device_busy(const std::string& device_id, bool busy)
{
    for (auto* row : rows_)
    {
        if (row && row->device_id() == device_id)
        {
            row->set_busy(busy);
        }
    }
}

void DevicesSection::set_device_error(const std::string& device_id, std::string error)
{
    for (auto* row : rows_)
    {
        if (row && row->device_id() == device_id)
        {
            row->set_error(std::move(error));
            return; // device ids are unique; `error` has been moved
        }
    }
}

void DevicesSection::enter_uia_state(const std::string& device_id, std::string fallback_url,
                                     std::string session)
{
    for (auto* row : rows_)
    {
        if (row && row->device_id() == device_id)
        {
            row->enter_uia(std::move(fallback_url), std::move(session));
            return; // device ids are unique; the arguments have been moved
        }
    }
}

bool DevicesSection::in_uia_state_for_testing(const std::string& device_id) const
{
    return std::any_of(rows_.begin(), rows_.end(),
                       [&](const DeviceRow* row)
                       {
                           return row && row->device_id() == device_id && row->in_uia();
                       });
}

void DevicesSection::clear_uia_state(const std::string& device_id)
{
    for (auto* row : rows_)
    {
        if (row && row->device_id() == device_id)
        {
            row->clear_uia();
        }
    }
}

tk::Rect DevicesSection::list_bounds_for_testing() const
{
    return list_->bounds();
}
float DevicesSection::list_scroll_y_for_testing() const
{
    return list_->scroll_y_for_testing();
}
float DevicesSection::list_content_height_for_testing() const
{
    return list_->content_height_for_testing();
}
float DevicesSection::list_max_height_for_testing() const
{
    return list_->max_height_for_testing();
}

void DevicesSection::rebuild_()
{
    // A sign-out waiting for its browser confirmation keeps its buttons across
    // a reload: its slot stays held until it is confirmed or cancelled.
    struct Pending
    {
        std::string id, url, session;
    };
    std::vector<Pending> pending;
    for (auto* row : rows_)
    {
        if (row && row->in_uia())
        {
            pending.push_back({row->device_id(), row->uia_url(), row->uia_session()});
        }
    }
    // Repopulate the list's content VBox; scroll is re-clamped on the next layout.
    list_->content()->clear_children();
    rows_.clear();
    loading_label_ = nullptr;
    empty_label_ = nullptr;

    if (loading_)
    {
        auto lbl = tk::create_widget<tk::Label>(this, tk::tr("Loading devices…"));
        loading_label_ = list_->content()->add_child(std::move(lbl));
        return;
    }

    if (devices_.empty())
    {
        auto lbl = tk::create_widget<tk::Label>(this, tk::tr("No devices."));
        empty_label_ = list_->content()->add_child(std::move(lbl));
        return;
    }

    for (const auto& d : devices_)
    {
        auto row = std::make_unique<DeviceRow>(
            d,
            [this](std::string id)
            {
                if (on_delete_requested)
                {
                    on_delete_requested(std::move(id));
                }
            },
            [this](std::string id, std::string session)
            {
                if (on_uia_confirmed)
                {
                    on_uia_confirmed(std::move(id), std::move(session));
                }
            },
            [this](std::string id)
            {
                if (on_uia_cancelled)
                {
                    on_uia_cancelled(std::move(id));
                }
            });
        rows_.push_back(list_->content()->add_child(std::move(row)));
    }
    for (auto& u : pending)
    {
        enter_uia_state(u.id, std::move(u.url), std::move(u.session));
    }
}

} // namespace tesseract::views
