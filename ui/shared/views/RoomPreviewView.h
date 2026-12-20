#pragma once

// RoomPreviewView — full-panel widget shown in the chat area when the user
// clicks an unjoined room in a space's "Available to Join" section.
//
// Displays avatar, name, alias, topic, member count, join-rule label and a
// "Join" button. Invisible until set_summary() is called.

#include "tk/canvas.h"
#include "tk/controls.h"
#include "tk/widget.h"

#include <tesseract/types.h>

#include <functional>
#include <optional>
#include <string>

namespace tesseract::views
{

class RoomPreviewView : public tk::Widget
{
public:
    enum class State
    {
        Idle,
        Joining
    };

    using AvatarProvider = std::function<const tk::Image*(const std::string& mxc)>;

    RoomPreviewView();
    ~RoomPreviewView() override = default;

    void set_summary(const tesseract::RoomSummary& s);
    void clear();
    void set_state(State s);
    void set_avatar_provider(AvatarProvider p);

    // Fired when user clicks Join; room_id is RoomSummary::room_id.
    std::function<void(const std::string& room_id)> on_join;
    // Fired when the user dismisses the preview without joining.
    std::function<void()> on_dismiss;
    // Shell should kick an avatar fetch on miss and repaint.
    std::function<void(const std::string& mxc)> on_avatar_needed;

    // Width of the name, alias, topic and member line for a panel this wide:
    // 80% of it, but no narrower than the button row unless the panel is.
    static float text_width_for(float panel_w);

    // Test helpers.
    bool join_button_enabled() const;
    // Lines the painted room name takes; 0 before the first paint.
    int name_line_count_for_test() const
    {
        return name_layout_ ? name_layout_->line_count() : 0;
    }
    void trigger_join_for_test();

    // tk::Widget overrides.
    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint_before_children(tk::PaintCtx& ctx) override;

    // Accessibility: a Group summarising the (canvas-painted) room name +
    // member count + topic; Join / Dismiss attach under it. Mirrors
    // JoinRoomView::access_name().
    tk::Role access_role() const override
    {
        return summary_ ? tk::Role::Group : tk::Role::None;
    }
    std::string access_name() const override;

private:
    std::optional<tesseract::RoomSummary> summary_;
    State state_ = State::Idle;
    AvatarProvider avatar_provider_;

    tk::Button* join_btn_ = nullptr;
    tk::Button* dismiss_btn_ = nullptr;

    mutable tk::CachedTextLayout name_layout_;
    mutable tk::CachedTextLayout alias_layout_;
    mutable tk::CachedTextLayout topic_layout_;
    mutable tk::CachedTextLayout meta_layout_;
    mutable tk::CanvasFactory* factory_seen_ = nullptr;
    mutable float last_bounds_h_ = -1.0f;
    mutable float last_text_w_ = -1.0f;

    static constexpr float kAvatarD = 72.0f;
    static constexpr float kContentW = 300.0f;
    static constexpr float kTextWidthFraction = 0.8f;
    static constexpr float kPadX = 16.0f;
    static constexpr int kNameMaxLines = 3;
    static constexpr float kPadY = 32.0f;
    static constexpr float kGap = 12.0f;
    static constexpr float kBtnH = 36.0f;
    static constexpr float kBtnGap = 8.0f;

    std::string join_rule_label_() const;
    void reset_layouts_();
    static std::unique_ptr<tk::TextLayout>
    build_name_(tk::CanvasFactory& factory, const std::string& name, const tk::TextStyle& style);
    void on_fonts_changed() override
    {
        factory_seen_ = nullptr;
    }
    void fire_join_();
    // True when summary_'s join_rule requires a knock (MSC2403) rather than
    // a direct join. Cosmetic here (button label only) — the actual
    // join-vs-knock dispatch decision is made in
    // ShellBase::join_room_command_ from the live cached summary.
    bool wants_knock_() const;
};

} // namespace tesseract::views
