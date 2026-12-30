#pragma once

// Options → progress overlay for a room's full-history export. Modeled on
// ConfirmDialog for the card+backdrop shell, but unlike ConfirmDialog it is
// dismissible without cancelling whatever it's showing (the export keeps
// running after the dialog is closed — see ShellBase's status-bar re-entry
// hook), and it carries no direct reference to HistoryExportController:
// whoever mounts this dialog (ShellBase, via RoomView) wires its
// on_* request callbacks to the actual controller and feeds results back
// through set_resume_checkpoint()/show_progress()/show_finished(), the same
// decoupled-from-the-app-layer shape RoomInfoPanel and ConfirmDialog already
// use.

#include "tesseract/client.h"
#include "tk/canvas.h"
#include "tk/combobox.h"
#include "tk/controls.h"
#include "tk/widget.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace tesseract::views
{

class ExportHistoryDialog : public tk::Widget
{
public:
    enum class Format
    {
        Text,
        Html,
    };

    struct Request
    {
        std::string room_id;
        Format format = Format::Html;
        bool include_images = false;
        bool zip_output = false;
        // Oldest event to include, Unix ms. 0 = all history.
        std::uint64_t stop_at_ts_ms = 0;
        std::string resume_from_event_id; // non-empty when resuming
        std::string resume_out_path;      // the folder the resumed run used
    };

    ExportHistoryDialog();
    ~ExportHistoryDialog() override = default;

    // Opens into the Options state for `room_id` (or BusyElsewhere if
    // `busy_other_room_id` is non-empty — i.e. a different room's export
    // is already active) and fires on_query_resume(room_id) so the caller
    // can populate set_resume_checkpoint() once the async probe returns.
    void open(std::string room_id, std::string room_display_name);

    // Skips straight to BusyElsewhere: another room's export is active.
    const std::string& room_id() const
    {
        return room_id_;
    }
    void open_busy_elsewhere(std::string busy_room_id, std::string busy_room_display_name,
                             const tesseract::RoomExportProgress& last_progress);

    // Skips straight to InProgress for `room_id`, seeded from
    // `last_progress` — used when re-opening (room-info button or status
    // bar click) while this room's own export is still running.
    void open_in_progress(std::string room_id, std::string room_display_name,
                          const tesseract::RoomExportProgress& last_progress);

    // Hides the dialog WITHOUT cancelling an in-progress export — the
    // export keeps running; control moves to the status bar.
    void close();
    bool is_open() const
    {
        return open_;
    }

    // A modal dialog named by the step title, described by its body (the
    // resume prompt, export target, or output path / error).
    tk::Role access_role() const override
    {
        return tk::Role::Dialog;
    }
    std::string access_name() const override;
    std::string access_description() const override;
    bool access_modal() const override
    {
        return open_ && visible();
    }

    // Populates the Options state's resume-vs-new choice. No-op if the
    // dialog isn't currently showing Options for the room the checkpoint
    // is for (e.g. the user already navigated away).
    void set_resume_checkpoint(tesseract::RoomExportCheckpoint checkpoint);

    // Progress tick for the room currently shown (Options→InProgress
    // transition on the first tick after Export/Resume is clicked, or a
    // running update while already in InProgress).
    void show_progress(const tesseract::RoomExportProgress& progress);

    // Terminal state. Shows a brief result with a Close button.
    void show_finished(bool ok, bool cancelled, std::string out_path, std::uint64_t events_written,
                       std::string error);

    // Fires when the dialog opens/closes/changes size, so the shell can
    // re-query native-overlay rects (mirrors ConfirmDialog::on_layout_changed).
    std::function<void()> on_layout_changed;

    // Fired once per open() with the room to probe a checkpoint for.
    std::function<void(std::string room_id)> on_query_resume;
    // Fired when the user clicks Export/Resume in the Options state.
    std::function<void(Request)> on_export_requested;
    // Fired when the user clicks Cancel in the InProgress state.
    std::function<void()> on_cancel_requested;
    // Fired when the user clicks Stop in the InProgress state.
    std::function<void()> on_stop_requested;
    // Fired from the BusyElsewhere state's "Go to that export" action.
    std::function<void(std::string room_id)> on_go_to_other_export;

    // tk::Widget overrides
    tk::Size measure(tk::LayoutCtx&, tk::Size constraints) override;
    void arrange(tk::LayoutCtx&, tk::Rect bounds) override;
    void paint_before_children(tk::PaintCtx&) override;
    bool on_pointer_down(tk::Point local) override;
    // Modal: the wheel must not scroll what is behind it.
    bool on_wheel(tk::Point, float, float, bool = false) override
    {
        return visible();
    }
    void on_pointer_up(tk::Point local, bool inside_self) override;

    // Pure: no Client, no UI calls — safe to unit-test directly (see
    // HistoryExportController::build_labels()/suggested_folder_name() for
    // the same pattern). `nullopt` means "show indeterminate": no
    // room-creation timestamp is known yet and assembly hasn't started, so
    // there's nothing to compute a fraction against.
    static std::optional<float> compute_progress_fraction(const tesseract::RoomExportProgress& p);
    // "YYYY-MM-DD", local time — locale-neutral (no month-name
    // translation needed) and matches the convention the exported
    // document's own text uses (UTC there; local here, since this is a
    // live on-screen display and users think in their own timezone).
    static std::string format_short_date(std::uint64_t ts_ms);
    // Which timestamp the "now at {date}" caption should show. Once
    // gathering is authoritatively done (reached_start), this is the
    // room-creation date — matching the "Exporting back to {0}" body line
    // — rather than the true oldest *message*'s date, which is often later
    // than the room's actual creation (a room can sit quiet for a while
    // before the first message).
    static std::uint64_t select_progress_display_ts(const tesseract::RoomExportProgress& p);
    // Resolves a time-range preset key ("all", "24h", "7d", "30d", "90d",
    // "365d") against `now_ms` into the `stop_at_ts_ms` cutoff to send.
    // `now_ms` is a parameter rather than read internally so this stays
    // pure/testable like the other statics above.
    static std::uint64_t resolve_stop_at_ts_ms(const std::string& range_key, std::uint64_t now_ms);

private:
    enum class State
    {
        Options,
        InProgress,
        BusyElsewhere,
        Done,
    };

    void reset_for_room_(std::string room_id, std::string room_display_name);
    void enter_in_progress_();
    void update_child_visibility_();
    void set_format_(Format f);
    // Actually mutates state into Done and updates visibility/layout —
    // factored out so show_finished() can either call it immediately or
    // defer it (see kMinInProgressDurationMs).
    void apply_finished_(bool ok, bool cancelled, std::string out_path,
                         std::uint64_t events_written, std::string error);

    bool open_ = false;
    std::pair<std::string, std::string> title_and_body_() const;
    State state_ = State::Options;

    std::string room_id_;
    std::string room_display_name_;
    tesseract::RoomExportCheckpoint checkpoint_;
    bool resume_available_ = false;

    Format format_ = Format::Html;
    bool include_images_ = false;
    bool zip_output_ = false;
    std::string time_range_ = "all";

    tesseract::RoomExportProgress last_progress_;
    bool finished_ok_ = false;
    bool finished_cancelled_ = false;
    std::string finished_out_path_;
    std::uint64_t finished_events_ = 0;
    std::string finished_error_;

    // Once pagination reaches the room's true start, the finalizing→done
    // tail can complete in well under 100ms regardless of how long
    // gathering itself took (confirmed: 47ms on a real room) — held
    // visible for at least this long from whichever is the most recent of
    // entering InProgress or finalizing first starting, so the user
    // actually sees that final state rather than a jump straight to Done.
    // Deliberately NOT measured from entering InProgress alone — gathering
    // can run for many seconds on its own (real network round-trips), so
    // that baseline is long since exhausted by the time the fast tail
    // happens. `finish_generation_` invalidates a deferred show_finished()
    // call if a new export starts before the delay elapses.
    static constexpr int kMinInProgressDurationMs = 500;
    std::chrono::steady_clock::time_point in_progress_started_at_;
    std::chrono::steady_clock::time_point finalizing_started_at_;
    bool finalizing_started_ = false;
    int finish_generation_ = 0;

    // Some steps behind a progress tick are single opaque async calls with
    // no way to get an intermediate signal out of them (confirmed: a
    // one-time encryption-key download and, unpredictably, any single
    // pagination round can each take several seconds on a real room) — the
    // bar would otherwise sit static and look frozen for that whole
    // stretch. `show_progress()` bumps `silence_watch_generation_` and
    // reschedules this watchdog on every real tick; if it fires without a
    // newer tick having arrived since, the bar switches to its
    // self-animating indeterminate mode (kept as-is otherwise) without
    // touching the caption, which stays accurate regardless.
    static constexpr int kSilenceWatchMs = 1000;
    int silence_watch_generation_ = 0;

    std::string busy_room_id_;
    std::string busy_room_display_name_;

    // Options-state controls.
    tk::ComboBox* format_combo_ = nullptr;
    tk::ComboBox* range_combo_ = nullptr;
    tk::CheckButton* include_images_btn_ = nullptr;
    tk::CheckButton* zip_output_btn_ = nullptr;
    tk::Button* export_btn_ = nullptr;
    tk::Button* resume_btn_ = nullptr;
    tk::Button* start_new_btn_ = nullptr;

    // InProgress-state controls.
    tk::ProgressBar* progress_bar_ = nullptr;
    tk::Button* stop_btn_ = nullptr;
    tk::Button* cancel_btn_ = nullptr;

    // BusyElsewhere-state controls.
    tk::Button* go_to_other_btn_ = nullptr;

    // Done-state controls.
    tk::Button* close_btn_ = nullptr;

    tk::Rect backdrop_rect_{};
    tk::Rect card_rect_{};
    bool press_backdrop_ = false;

    tk::CachedTextLayout title_layout_;
    tk::CachedTextLayout body_layout_;

    static constexpr float kCardW = 400.0f;
    static constexpr float kCardPad = 20.0f;
    static constexpr float kRowH = 32.0f;
    static constexpr float kRowGap = 8.0f;
    static constexpr float kBtnH = 36.0f;
    static constexpr float kTitleH = 22.0f;
    static constexpr float kTitleGap = 12.0f;
};

} // namespace tesseract::views
