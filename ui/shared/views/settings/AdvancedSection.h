#pragma once

// Settings panel section: hidden "Advanced" tab, revealed via the "Advanced"
// button on the About tab. Three groups:
//   "Timeline"  - "Show state events in the timeline" checkbox
//   "Calls"     - "Join calls using the new Matrix 2.0 format" checkbox
//   "Developer" - a developer-mode checkbox (off by default; gates Copy event
//                 source), a dependent "Show unhandled events in the timeline"
//                 checkbox (greyed out while developer mode is off) and the
//                 "Open Activity Monitor" button

#include "SettingBinder.h"
#include "SettingsPage.h"

#include "tk/controls.h"

#include <functional>

namespace tesseract::views
{

class AdvancedSection : public SettingsPage
{
public:
    explicit AdvancedSection(SettingBinder& binder);
    ~AdvancedSection() override = default;

    void paint_before_children(tk::PaintCtx& ctx) override;

    // Fired by the "Open Activity Monitor" button.
    std::function<void()> on_open_activity_monitor;

    // Used by tests to simulate a click.
    tk::CheckButton* strict_call_spec_checkbox() const
    {
        return strict_call_spec_cb_;
    }

private:
    tk::CheckButton* developer_mode_cb_ = nullptr;
    tk::CheckButton* show_unhandled_events_cb_ = nullptr;
    tk::CheckButton* show_state_events_cb_ = nullptr;
    tk::CheckButton* strict_call_spec_cb_ = nullptr;
    // Cached from paint for the checkbox's tooltip.
    tk::Host* host_ = nullptr;
};

} // namespace tesseract::views
