#include "AdvancedSection.h"

#include "SettingsGroup.h"

#include "tesseract/settings.h"
#include "tk/host.h"
#include "tk/i18n.h"

#include <memory>

namespace tesseract::views
{

AdvancedSection::AdvancedSection(SettingBinder& binder)
{
    using S = tesseract::Settings;
    const auto& s = S::instance();

    auto* timeline_group = add_group(tk::tr("Timeline"));
    show_state_events_cb_ = timeline_group->add_widget(tk::create_widget<tk::CheckButton>(
        this, tk::tr("Show state events in the timeline"), s.show_state_events));
    binder.bind(show_state_events_cb_, &S::show_state_events, SettingKey::ShowStateEvents);

    auto* call_group = add_group(tk::tr("Calls"));
    auto strict_cb = tk::create_widget<tk::CheckButton>(
        this, tk::tr("Join calls using the new Matrix 2.0 format (experimental)"),
        s.strict_call_spec);
    strict_call_spec_cb_ = call_group->add_widget(std::move(strict_cb));
    binder.bind(strict_call_spec_cb_, &S::strict_call_spec, SettingKey::StrictCallSpec);
    strict_call_spec_cb_->on_hover_enter = [this]
    {
        if (host_)
        {
            host_->show_tooltip(
                strict_call_spec_cb_,
                tk::tr(
                    "Leave this off unless the people you call use the new "
                    "format too. With it on, Element X users may not see or hear you "
                    "in encrypted rooms, and calls won't work if your server doesn't support it."),
                strict_call_spec_cb_->bounds());
        }
    };
    strict_call_spec_cb_->on_hover_leave = [this]
    {
        if (host_)
        {
            host_->hide_tooltip(strict_call_spec_cb_);
        }
    };

    auto* dev_group = add_group(tk::tr("Developer"));

    auto dev_cb =
        tk::create_widget<tk::CheckButton>(this, tk::tr("Enable developer mode"), s.developer_mode);
    developer_mode_cb_ = dev_group->add_widget(std::move(dev_cb));

    auto unhandled_cb = tk::create_widget<tk::CheckButton>(
        this, tk::tr("Show unhandled events in the timeline"), s.show_unhandled_events);
    show_unhandled_events_cb_ = dev_group->add_widget(std::move(unhandled_cb));
    show_unhandled_events_cb_->set_enabled(s.developer_mode);
    binder.bind(show_unhandled_events_cb_, &S::show_unhandled_events,
                SettingKey::ShowUnhandledEvents);

    // Bound after the dependent checkbox exists: `local` greys it out live
    // when developer mode is switched off (its saved value is kept).
    binder.bind(developer_mode_cb_, &S::developer_mode, SettingKey::DeveloperMode,
                [this](bool on)
                {
                    show_unhandled_events_cb_->set_enabled(on);
                });

    dev_group->add_widget(tk::create_widget<tk::Button>(
        this, tk::tr("Open Activity Monitor"),
        [this]
        {
            if (on_open_activity_monitor)
            {
                on_open_activity_monitor();
            }
        },
        tk::Button::Variant::Subtle));
}

void AdvancedSection::paint_before_children(tk::PaintCtx& ctx)
{
    host_ = ctx.host;
    SettingsPage::paint_before_children(ctx);
}

} // namespace tesseract::views
