#pragma once

// CallOverlayWidget — call UI container supporting four display modes:
//
//   Docked        — fixed 220 px strip anchored to the call bar area;
//                   expand button toggles to DockedExpanded.
//   DockedExpanded — fills the available height given by the parent.
//   Floating      — 320×240 window fragment; draggable via top 32 px header.
//   Popout        — fills an entire secondary window; no expand button.
//
// Child ParticipantTile widgets are managed dynamically via add_child /
// remove_child. `tiles_` holds borrowed pointers; ownership lives in the
// widget tree (children_). The grid layout algorithm reuses the column
// heuristic from CallOverlay: 1 tile → 1 col, 2–4 → 2 cols, 5+ → 3 cols.
// A pinned participant receives ~70% of the width; the rest fill a sidebar.
//
// The elapsed-time counter is driven by a 1 s post_delayed_ loop (same
// pattern as CallOverlay). Call stop_timer() before destroying the widget.

#include "ParticipantTile.h"

#include "tk/canvas.h"
#include "tk/controls.h"
#include "tk/keyboard_target.h"
#include "tk/widget.h"

#if TESSERACT_WITH_ENGINE
#include "views/world/WorldView.h"
#endif

#include <tesseract/types.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace tesseract::views
{

class CallOverlayWidget : public tk::Widget
{
public:
    // The duration layout is rebuilt only when its string changes.
    void on_fonts_changed() override
    {
        cached_duration_str_.clear();
    }

    enum class Mode
    {
        Docked,
        DockedExpanded,
        Floating,
        Popout,
    };

    // All mutable UI state that must survive a mode switch. Pass to snapshot()
    // before teardown and restore() after the new widget is mounted.
    struct OverlayState
    {
        double elapsed_seconds = 0.0;
        bool show_video_button = true;
        bool audio_muted = false;
        bool video_muted = false;
        bool screen_sharing = false;
        std::string local_user_id;
        bool world_shown = false; // the user chose World (shown while the mode is large)
    };

    OverlayState snapshot() const;
    void restore(const OverlayState& s);

    CallOverlayWidget();
    ~CallOverlayWidget() override;

    using PostDelayedFn = std::function<void(int, std::function<void()>)>;

    void set_post_delayed(PostDelayedFn fn);
    void set_repaint_requester(std::function<void()> fn);
    // Fired by update_participants() to trigger a full layout pass after tiles
    // are added, removed, or reordered. Distinct from repaint_requester_ so
    // push_video_frame() can stay repaint-only (no layout, full 30fps).
    // Falls back to repaint_requester_ when not set.
    void set_relayout_requester(std::function<void()> fn);
    void set_avatar_provider(std::function<const tk::Image*(const std::string& mxc_url)> fn);
    void set_display_name_provider(std::function<std::string(const std::string& user_id)> fn);

    // Start/stop the elapsed-time counter. Pass initial_seconds to resume a
    // previously-running timer (e.g. after a mode switch). Using double allows
    // mode switches to preserve sub-second precision: elapsed_seconds() returns
    // the true wall-clock offset, not just the integer tick count.
    void start_timer(double initial_seconds = 0.0);
    void stop_timer();
    double elapsed_seconds() const;

    // Diff the incoming participant list against `tiles_` and add/remove/update
    // children accordingly. Requests a repaint.
    void update_participants(const std::vector<tesseract::RtcParticipantInfo>& ps);

    // Deliver a pre-converted premultiplied BGRA video frame for participant_id.
    // Called on the UI thread; bgra is forwarded zero-copy to the matching tile.
    void on_video_frame(const std::string& participant_id, std::uint32_t w, std::uint32_t h,
                        std::shared_ptr<std::vector<std::uint8_t>> bgra);

    // Deliver a screen-share frame. tile_id must include the ":screen" suffix
    // (appended by ShellBase::handle_rtc_screen_frame_ui_ before calling here).
    void on_screen_frame(const std::string& tile_id, std::uint32_t w, std::uint32_t h,
                         std::shared_ptr<std::vector<std::uint8_t>> bgra);

    // The Grid/World toggle. Offered only when `available` (the engine works here), the build has
    // the engine, and the mode is DockedExpanded or Popout. The choice is kept across smaller
    // modes: the scene runs only while the toggle is on AND the mode is large.
    void set_world_available(bool available);
    bool world_shown() const
    {
        return world_shown_;
    }
    // Bytes that arrived from `sender` over the call's data stream, for the world's scripts. Dropped
    // while the world is not up (nothing runs then).
    void on_world_frame(const std::string& sender, const std::vector<std::uint8_t>& bytes);
    // The frames the world's scripts want sent to everyone since the last call.
    std::vector<std::vector<std::uint8_t>> take_world_frames();
    // The room's world, once the loader has decided: starts it in the world view (replacing the
    // running one). Until then the view shows a waiting text, if on_world_wanted is set.
#if TESSERACT_WITH_ENGINE
    void set_world_options(world::EngineScene::Options options);
    // The world view's button bar (Import, Export, ...): `on_activate` hears the id pressed.
    void set_world_actions(std::vector<world::WorldButtonBar::Entry> entries,
                           std::function<void(const std::string& id)> on_activate);
    void set_world_action_enabled(const std::string& id, bool enabled);
    // The bar of the world view, null before set_world_actions.
    world::WorldButtonBar* world_button_bar() const
    {
        return world_view_ ? world_view_->button_bar() : nullptr;
    }
#endif
    // Fires each time the world goes on screen (Grid -> World, or a bigger mode): load it. Unset in
    // tests and when nothing loads worlds: the view then runs the meadow.
    std::function<void()> on_world_wanted;
    // The consent question is open in the main window: the world area says so (pop-out windows
    // may be on top of it).
    void set_world_question_pending(bool on);
    // What the world area says while it waits for the loader; empty when it does not wait.
    std::string world_waiting_text_for_test() const;
    // The banner's Reload.
    std::function<void()> on_world_reload;
    // "The world changed" strip with a Reload button over the world view; `text` is shown as is.
    void show_world_banner(std::string text);
    void hide_world_banner();
    bool world_banner_visible() const
    {
        return world_banner_btn_ && world_banner_btn_->own_visible();
    }
    void click_world_banner_for_test()
    {
        if (world_banner_btn_)
        {
            world_banner_btn_->click();
        }
    }
    // The world cannot run (declined, broken, too new): back to the grid.
    void fall_back_to_grid();
    // Stops the engine now and for good, keeping the choice (the overlay is about to be replaced:
    // a later sync can never restart it, one engine per process).
    void deactivate_world();

    // Reflect local screen-sharing state on the share button icon.
    void set_screen_sharing(bool sharing);

    void set_audio_muted(bool m);
    void set_video_muted(bool m);

    // Hide the video-mute toggle (call once after mounting for audio-only calls).
    void set_show_video_button(bool show);

    // Programmatic equivalents of the visible call controls. Platform shell
    // integrations (for example the Windows thumbnail toolbar) use these so
    // state, callbacks, and repaint behavior cannot diverge.
    void toggle_audio();
    void toggle_video();
    void hang_up() const;

    // Set the local user's Matrix user_id so the self tile can be mirrored.
    void set_local_user_id(std::string id)
    {
        local_user_id_ = std::move(id);
    }

    // Switch to a different display mode. The parent shell must re-arrange
    // after this call.
    void set_mode(Mode m);
    Mode mode() const
    {
        return mode_;
    }

    // Whether the call's room is the one currently being viewed. Docked/
    // DockedExpanded only make sense while true; when false, the expand
    // button is hidden and pip_btn_'s cycle skips those modes in favor of
    // Floating. Defaults to true so callers that don't track room navigation
    // (audio-only test harnesses, etc.) see unchanged behavior.
    void set_room_active(bool active);
    bool room_active() const
    {
        return room_active_;
    }

    // Test-only accessors: exercise the pip/expand buttons' click handlers
    // and visibility without needing real pointer-event dispatch.
    bool expand_button_visible_for_test() const;
    void click_pip_button_for_test();
    bool world_button_visible_for_test() const;
    void click_world_button_for_test();
    bool world_view_active_for_test() const;
    bool world_view_focused_for_test() const;
    int world_frames_for_test() const // frames forwarded to the world view
    {
        return world_frames_;
    }
    tk::Rect self_tile_bounds_for_test() const; // empty unless the world is up

    // Floating mode position (top-left corner, parent-local coordinates).
    void set_float_position(float x, float y);
    tk::Point float_position() const
    {
        return {float_x_, float_y_};
    }

    // Callbacks fired by control buttons and user interaction.
    std::function<void()> on_hang_up;
    std::function<void(bool)> on_toggle_audio;
    std::function<void(bool)> on_toggle_video;
    std::function<void(bool)> on_toggle_screen_share;
    std::function<void()> on_controls_changed;
    std::function<void(Mode)> on_mode_change_requested;
    std::function<void(float, float)> on_float_position_changed;

    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint(tk::PaintCtx&) override;
    bool on_pointer_down(tk::Point local) override;
    void on_pointer_drag(tk::Point local) override;
    void on_pointer_up(tk::Point local, bool cancelled) override;

private:
    void schedule_tick_();

    // Whether the toggle is offered / the world is on screen, for the mode now.
    bool world_toggle_offered_() const;
    bool world_on_screen_() const;
    // Brings the world view, the tiles and the toggle in line with the above.
    void sync_world_();
    // Gives the world view tk focus while World is on screen (engine builds only).
    void focus_world_();
    bool is_self_camera_tile_(std::size_t i) const;

    // ── Providers ─────────────────────────────────────────────────────────────
    PostDelayedFn post_delayed_;
    std::function<void()> repaint_requester_;
    std::function<void()> relayout_requester_;
    std::function<const tk::Image*(const std::string&)> avatar_provider_;
    std::function<std::string(const std::string&)> display_name_provider_;
    // participant_id → user_id from the last update_participants(), for the
    // join / leave announcements.
    std::unordered_map<std::string, std::string> announced_participants_;
    bool participants_known_ = false;
    std::chrono::steady_clock::time_point roster_baseline_at_;
    void announce_participant_changes_(const std::vector<tesseract::RtcParticipantInfo>& ps);

    // ── Timer ─────────────────────────────────────────────────────────────────
    std::uint64_t timer_gen_ = 0;
    bool timer_running_ = false;
    // Wall-clock start point + initial offset: elapsed_seconds() = elapsed_offset_
    // + seconds since start_time_. Storing as double lets mode switches preserve
    // sub-second precision when snapshotting mid-tick.
    double elapsed_offset_ = 0.0;
    std::chrono::steady_clock::time_point start_time_;

    // ── Participant tiles ──────────────────────────────────────────────────────
    // Borrowed pointers into children_; ownership is in the widget tree.
    // tile_ids_ and tile_states_ are parallel to tiles_ and track participant
    // identity and non-video metadata (needed by on_video_frame to rebuild state).
    std::vector<ParticipantTile*> tiles_;
    std::vector<std::string> tile_ids_;
    std::vector<ParticipantTile::State> tile_states_;
    std::string pinned_participant_;
    std::string local_user_id_;

    // ── Mode / float position ─────────────────────────────────────────────────
    Mode mode_ = Mode::Docked;
    float float_x_ = 40.0f;
    float float_y_ = 40.0f;
    bool room_active_ = true; // see set_room_active()

    // ── Drag state (Floating mode only) ───────────────────────────────────────
    bool dragging_ = false;
    tk::Point drag_start_pos_ = {};
    float drag_start_fx_ = 0.0f;
    float drag_start_fy_ = 0.0f;

    // ── Local mute / share state ──────────────────────────────────────────────
    bool audio_muted_ = false;
    bool video_muted_ = false;
    bool show_video_btn_ = true;
    bool screen_sharing_ = false;

    // ── Control buttons (always present, managed by the widget tree) ──────────
    tk::Button* mute_btn_ = nullptr;
    tk::Button* video_btn_ = nullptr;
    tk::Button* screen_btn_ = nullptr; // Share screen toggle
    tk::Button* hangup_btn_ = nullptr;
    tk::Button* expand_btn_ = nullptr; // Docked ↔ DockedExpanded toggle
    tk::Button* pip_btn_ = nullptr;    // Popout (picture-in-picture) window
    tk::Button* world_btn_ = nullptr;  // Grid <-> World toggle

    // ── The 3D world (see set_world_available) ────────────────────────────────
    bool world_available_ = false;
    bool world_shown_ = false;
    bool world_focus_pending_ = false; // restore() wants the world view focused once it can be
#if TESSERACT_WITH_ENGINE
    bool world_wanted_sent_ = false; // on_world_wanted fired for the current time on screen
#endif
    std::string world_banner_text_;
    tk::Button* world_banner_btn_ = nullptr;
    tk::Rect world_banner_rect_{};
    bool world_parked_ = false; // deactivate_world(): this overlay never runs the engine again
    std::string local_participant_id_; // the is_local participant's id; empty until known
    int world_frames_ = 0;
#if TESSERACT_WITH_ENGINE
    world::WorldView* world_view_ = nullptr; // a child, under the tiles
#endif

    // ── Duration label cache ──────────────────────────────────────────────────
    std::string cached_duration_str_;
    tk::CachedTextLayout cached_duration_layout_;

    // ── Cached layout rects ───────────────────────────────────────────────────
    tk::Rect controls_rect_{};
    tk::Rect duration_rect_{};
    tk::Rect grid_rect_{};
    tk::Rect drag_header_rect_{}; // top 32 px strip, Floating mode only
    // Keyboard stand-in for the drag header: arrow keys move the floating
    // bubble (Shift = bigger steps).
    tk::KeyboardTarget* move_target_ = nullptr;
};

} // namespace tesseract::views
