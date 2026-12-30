#pragma once

// InviteCard — full-panel widget shown when the selected room list entry is
// a pending room invitation.
//
// Two variants driven by InviteInfo::is_direct:
//
//   DM variant (is_direct == true):
//     80 px avatar of the inviter, display name, @user_id, then three buttons:
//     Accept (primary), Decline (subtle), Block (destructive).
//
//   Group variant (is_direct == false):
//     64 px avatar of the room, room name, topic (1-line ellipsis), "Invited
//     by <name>" line, then two buttons: Accept (primary), Decline (subtle).
//
// The widget is invisible (paints nothing, captures no input) until
// set_invite() has been called. Call clear() to return to that state.
//
// Avatar lookup: on each paint, the provider is called once with the mxc URL;
// it returns the decoded image from the shell's avatar cache, or nullptr on a
// cache miss. The shell kicks an async fetch on miss and triggers a surface
// repaint when the bytes arrive (same pattern as UserProfilePanel and
// JoinRoomView).

#include "tk/canvas.h"
#include "tk/controls.h"
#include "tk/widget.h"

#include <tesseract/types.h>

#include <functional>
#include <optional>
#include <string>

namespace tesseract::views
{

class InviteCard : public tk::Widget
{
public:
    // Synchronous avatar lookup — returns from the shell's tk_avatars_ cache.
    // Matches the typedef used by UserProfilePanel and JoinRoomView.
    using ImageProvider = std::function<const tk::Image*(const std::string& mxc)>;

    InviteCard();
    ~InviteCard() override = default;

    // Populate the card and make it visible.
    void set_invite(const tesseract::InviteInfo& info, ImageProvider provider);

    // Clear all state; widget becomes invisible.
    void clear();

    // True from Accept until the outcome is known.
    bool accepting() const
    {
        return accepting_;
    }
    // Accepting did not work: the buttons can be used again.
    void accept_failed();

    bool has_invite() const
    {
        return invite_.has_value();
    }

    // Accept / Decline fire for both DM and group invitations.
    std::function<void()> on_accept;
    std::function<void()> on_decline;
    // Block fires only in the DM variant (is_direct == true).
    std::function<void()> on_block;

    // tk::Widget overrides
    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint_before_children(tk::PaintCtx&) override;

    // Accessibility: a Group announcing who invited you and to what (all
    // canvas-painted); Accept / Decline / Block attach under it.
    tk::Role access_role() const override
    {
        return invite_ ? tk::Role::Group : tk::Role::None;
    }
    std::string access_name() const override;

private:
    // Offsets from the top of the centred content block.
    struct Flow
    {
        float top = 0, name_y = 0, secondary_y = 0, invited_by_y = 0;
        float reason_y = 0, buttons_y = 0;
    };
    Flow flow_(tk::CanvasFactory& factory);

    static std::string who_(const tesseract::InviteInfo& i);

    std::optional<tesseract::InviteInfo> invite_;
    ImageProvider image_provider_;

    // Child widgets (borrowed — owned by widget tree via add_child).
    void set_accepting_(bool on);
    bool accepting_ = false;

    tk::Button* accept_btn_ = nullptr;
    tk::Button* decline_btn_ = nullptr;
    tk::Button* block_btn_ = nullptr; // only shown in DM variant

    // Cached text layouts (rebuilt lazily in paint when invite changes).
    mutable tk::CachedTextLayout name_layout_;
    mutable tk::CachedTextLayout secondary_layout_;  // @uid or topic
    mutable tk::CachedTextLayout invited_by_layout_; // group variant only
    mutable tk::CachedTextLayout reason_layout_;     // shown when non-empty

    // Layout constants
    static constexpr float kMinW = 320.0f;
    static constexpr float kMinH = 280.0f;
    static constexpr float kAvatarD_DM = 80.0f;
    static constexpr float kAvatarD_GR = 64.0f;
    static constexpr float kPadX = 24.0f;
    static constexpr float kPadY = 20.0f;
    static constexpr float kGap = 8.0f;
    static constexpr float kBtnH = 36.0f;
    static constexpr float kBtnGap = 8.0f;
    static constexpr float kContentW = 280.0f;

    void reset_layouts();
};

} // namespace tesseract::views
