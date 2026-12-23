#pragma once
#include <tesseract/account_session.h>
#include <tesseract/autostart.h>
#include <tesseract/client.h>
#include <tesseract/event_handler.h>
#include <tesseract/image_pack.h>
#include <tesseract/launch_args.h>
#include <tesseract/paths.h>
#include <tesseract/power_monitor.h>
#include <tesseract/prefs.h>
#include <tesseract/screen_lock.h>
#include <tesseract/secret_store.h>
#include <tesseract/settings.h>
#include <tesseract/types.h>
#include <tesseract/visual.h>
#include <tesseract/waveform_cache.h>
#include "app/AccountLifecycleTypes.h"
#include "app/AccountManager.h"
#include "app/ActivityRegistry.h"
#include "app/AurUpdateChecker.h"
#include "app/GithubUpdateChecker.h"
#include "app/PresenceTracker.h"
#include "app/MediaTypes.h"
#include "app/PowerPolicy.h"
#include "app/HistoryExportController.h"
#include "views/settings/SettingsController.h"
#include "app/status_links.h"
#include "app/EncryptionFlowController.h"
#include "app/ThreadPanelController.h"
#include "app/UpdateChecker.h"
#include "app/WorkerPool.h"
#include "views/SlashCommands.h"
#include "tk/anim_decode_session.h"
#include "tk/audio_capture.h"
#include "tk/audio_playback.h"
#include "tk/i18n.h"
#include <tesseract/call_session.h>
#include "platform/video_capture.h"
#include "platform/screen_capture.h"
#include "platform/location_provider.h"
#include "app/AuxWindowBase.h"
#include "app/CallWindowBase.h"
#include "views/AccountPicker.h"
#include "views/ActivityMonitorView.h"
#include "views/CallOverlayWidget.h"
#include "views/CallType.h"
#include "tk/canvas.h"
#include "tk/inflight_dot.h"
#include "tk/interval_timer.h"
#include "tk/media_kind.h"
#include "tk/theme.h"
#include "tk/weak_self.h"
#include "app/RoomWindowBase.h"
#include "app/SendPipeline.h"
#include "views/ComposeBar.h"
#include "views/EncryptionSetupOverlay.h"
#include "app/ComposerPopups.h"
#include "views/GifController.h"
#include "views/GifPopup.h"
#include "views/LoginView.h"
#include "views/MessageListView.h"
#include "views/QuickSwitcher.h"
#include "views/RoomListView.h"
#include "views/settings/SettingBinder.h"
#include "tk/surface.h"
#ifdef TESSERACT_SCREENSHOT_MODE_ENABLED
#include "app/ScreenshotDirector.h"
#include "app/ScreenshotFixture.h"
#endif
#ifdef TESSERACT_SMOKE_MODE_ENABLED
#include "app/SmokeDirector.h"
namespace tesseract::smoke
{
struct FeatureCheck;
}
#include "views/LoginView.h"
#endif

#include <array>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <atomic>
#include <filesystem>
#include <functional>
#include <chrono>
#include <map>
#include <memory>
#include <mutex>
#include <cmath>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace tk
{
class Host;
class NativeTextField;
} // namespace tk

namespace tesseract
{

class WorldTrustStore;

namespace views
{
class ComposeBar;
class CreatePollDialog;
class InviteDialog;
class MainAppWidget;
class RoomHeader;
class RoomSearchBar;
class RoomSettingsView;
class RoomView;
class SettingsView;
class UserPackEditor;
class UserProfilePanel;
namespace world
{
class WorldLoader;
}
} // namespace views

struct UploadDraft;

// Pure decision for how a room switch should affect an in-progress call.
// Isolated from ShellBase's live state so it's unit-testable without a real
// ShellBase/CallSession/CallOverlayWidget — mirrors classify_room_section's
// (RoomListView.h) role for RoomListView.
enum class CallRoomAction
{
    None,         // no active call; new room isn't a call room either.
    AutoJoin,     // no active call; new room is a call room -> start_call().
    AutoRestore,  // active call's room == new room, was auto-floated ->
                  // restore the user's saved (non-floating) overlay mode.
    LeaveAndJoin, // active call's room != new room, new room is a call room ->
                  // end_call() then start_call() for the new room.
    AutoFloat,    // active call's room != new room, new room isn't a call
                  // room, overlay is currently Docked/DockedExpanded ->
                  // force Floating so it doesn't stay docked to a hidden room.
    NoOp,         // active call's room != new room, new room isn't a call
                  // room, overlay is already Floating/Popout -> nothing to do.
};

CallRoomAction decide_call_room_action(bool has_active_call, bool active_call_room_is_new_room,
                                       bool new_room_is_call_room, bool call_auto_floated,
                                       bool overlay_is_docked);

// Whether the user may enter a call in a room: joining a running call needs
// only the join level, but the first joiner also publishes the call slot
// event, which needs the (higher) start-call level.
inline bool call_entry_permitted(bool has_active_call, bool can_join, bool can_start)
{
    return has_active_call ? can_join : can_start;
}

// ShellBase holds all state and platform-agnostic logic that is identical
// across the Qt6, GTK4, Win32, and macOS shells. Platform-specific concerns
// (UI widget manipulation, image decode, thread-dispatch mechanism) are
// isolated to a small set of pure-virtual hooks that each shell overrides.
//
// Wiring a new shell: inherit publicly from ShellBase, remove the member
// variables it owns, implement the virtual hooks below, and call the
// concrete helpers (ensure_row_media_, push_rooms_, etc.) instead of the
// per-shell duplicates.
class ShellBase : public tk::EnableWeakSelf<ShellBase>
{
    // EventHandlerBase calls post_to_ui_, push_rooms_, push_room_list_state_,
    // and all the handle_*_ui_ / on_room_list_state_ui_ virtuals from lambdas
    // captured on the worker thread — these are protected but EventHandlerBase
    // is not a subclass, so grant friendship.
    friend class EventHandlerBase;
    // RoomWindowBase accesses client_, rooms_, current_room_id_,
    // pagination_, my_user_id_, and post_to_ui_ from its helper methods.
    friend class RoomWindowBase;
    // RoomPane accesses the same protected state as RoomWindowBase above —
    // it's the shared per-room display logic both RoomWindowBase (pop-outs)
    // and ShellBase itself (main window) hold by composition. Once
    // RoomWindowBase is fully retrofitted to delegate to a RoomPane member,
    // the friend class RoomWindowBase grant above can likely be narrowed or
    // removed in favor of this one.
    friend class RoomPane;

public:
    explicit ShellBase(AccountManager& account_manager);
    virtual ~ShellBase();

    // Bring this window to the foreground and give it keyboard focus.
    // Platform implementations: Qt6 = raise()+activateWindow(), GTK4 = gtk_window_present(),
    // Win32 = SetForegroundWindow(), macOS = makeKeyAndOrderFront:.
    virtual void raise_and_activate_() = 0;

    // Put this window into / out of OS full-screen (title bar + taskbar/dock
    // hidden). Driven by the media viewer overlays' full-screen toggle via
    // RoomPane::Deps::set_window_fullscreen. Mirrors raise_and_activate_():
    // Qt6 = showFullScreen()/showNormal(), GTK4 = gtk_window_(un)fullscreen(),
    // Win32 = borderless-to-monitor, macOS = -toggleFullScreen:. Default no-op
    // for shells with no window (tests).
    virtual void set_window_fullscreen_(bool /*on*/)
    {
    }

    // Rebuild the system-tray context menu so it lists one item per
    // logged-in account before the Quit action. Called whenever the account
    // or window registry changes. Default is a no-op (e.g. a shell with no
    // tray).
    virtual void rebuild_tray_()
    {
    }

    // Start a new instance of this app with `args` (argv[1..], UTF-8),
    // detached from this process. Returns false if it couldn't be started.
    // Used by restart_app_(); the new instance waits for this one to exit
    // (see LaunchArgs::relaunch). Default: unsupported.
    virtual bool spawn_relaunch_(const std::vector<std::string>& /*args*/)
    {
        return false;
    }

    // Quit the whole app (every window), bypassing hide-to-tray — the same
    // path as the explicit "Quit" menu item. Default no-op.
    virtual void quit_app_()
    {
    }

    // Broadcast rebuild_tray_() to every window currently in the
    // AccountManager registry. Call this (on a real ShellBase pointer) after
    // register_window / unregister_window so every window's tray reflects the
    // updated set.
    void broadcast_rebuild_tray_();

    // Build the platform-agnostic tray-menu item list: one (label, callback)
    // entry per logged-in account (not per window — a single-window session
    // switching between several accounts must still list all of them), where
    // the label is the account's display name + user id and the callback
    // raises the account's dedicated popout window if it has one, otherwise
    // switches it into this window. Each shell's rebuild_tray_() calls this,
    // then pushes the result to its native OS tray.
    std::vector<std::pair<std::string, std::function<void()>>> build_tray_items_();

    // A single item in the user-strip context menu. An entry whose label is
    // empty is a separator; its callback will be null.
    struct UserMenuItem
    {
        std::string label;
        std::function<void()> callback;
    };

    // Build the canonical user-strip context-menu item list.
    std::vector<UserMenuItem>
    build_user_menu_items_(std::function<void()> open_settings, std::function<void()> add_account,
                           std::function<void()> show_qr_grant, std::function<void()> logout,
                           std::function<void()> quit,
                           std::function<void()> verify_session = nullptr) const;

    // Callback for build_user_menu_items_'s verify_session parameter above:
    // null when the active account is already verified (the item is then
    // omitted), otherwise reopens the same encryption-setup dialog shown
    // right after login (recovery-key entry, or Fresh bootstrap — whichever
    // check_encryption_setup_ picks; it doesn't require another device).
    std::function<void()> verify_session_menu_callback_();

    // Arm the pending-login OAuth flow's temp directory.
    void arm_pending_login_();

    // Returns the active account for this window.
    std::shared_ptr<tesseract::AccountSession> active_account() const
    {
        return active_account_;
    }

    // Pre-set active_account_ for a newly-spawned window before any
    // account-dependent initialization runs. Called by spawn_main_window_()
    // implementations immediately after constructing the window.
    void set_initial_account(std::shared_ptr<tesseract::AccountSession> account);

    // Open room_id in a new native window. If a secondary window for that room
    // is already open, it is raised instead of duplicated. The platform shell
    // must override create_secondary_room_window_() for this to have effect.
    // `on_behalf_of`: the account the new window acts for (a pop-out opening
    // a room for its own account); null means the active account.
    void open_room_in_new_window(const std::string& room_id,
                                 const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // ── MatrixRTC call control (Layer 4) ─────────────────────────────────────
    // start_call creates a CallSession, wires audio (and video if a camera is
    // available) capture routing, and calls rtc_start_call on the client.
    void start_call(const std::string& room_id, const std::string& slot_id = "call#default",
                    views::CallType type = views::CallType::Video, bool start_audio_muted = false,
                    bool start_video_muted = false);
    // End the active call and tear down all call resources. No-op when idle.
    // The leave goes out in the background, so the UI thread is not held up by
    // the network; pass `wait_for_leave` where the client goes away right after
    // (sign-out, quit) so the leave is not lost with it.
    void end_call(bool wait_for_leave = false);
    // Returns the active CallSession, or nullptr when not in a call.
    CallSession* active_call() const
    {
        return call_session_.get();
    }
    // Resolve whichever window (main window or a pop-out) is currently
    // displaying room_id, or nullptr if none — used to target the incoming-
    // call banner (and its dismissal) at the right window instead of
    // assuming room_view_ (the main window's own RoomView).
    views::RoomView* room_view_for_room_(const std::string& room_id) const;

    // ── Tab management (call from the UI thread only) ─────────────────────────

    // Ctrl+click: open room_id in a new tab, or switch to it if already open.
    // Bootstraps a first tab from current_room_id_ if tabs_ is empty.
    void tab_open_room(const std::string& room_id);

    // Normal click: replace the current tab's room if not already open,
    // or switch to the existing tab if it is.
    void tab_select_room(const std::string& room_id);

    // Notification click: replace current tab if only one open;
    // open a new tab if multiple tabs are open.
    // Switches to the existing tab if the room is already open.
    void tab_navigate_room(const std::string& room_id);

    // True if room_id already has a tab open in THIS window (tabs_).
    bool room_open_in_tab(const std::string& room_id) const;

    // True if room_id is already open in a pop-out window (secondary_windows_).
    bool room_open_in_window(const std::string& room_id) const;

    // Room-list row context menu's "Leave room" action: prompts for
    // confirmation (via main_app_'s shared ConfirmDialog) before calling
    // leave_room_command_. room_id need not be the currently-displayed room.
    // `on_behalf_of` is the account the leave runs against (nullptr = active).
    void confirm_leave_room_(const std::string& room_id,
                             const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Where a slash command was typed. `pane` is the composer's own pane (a
    // pop-out's, or the main window's); window-scoped effects (dialogs, the
    // camera overlay, DM navigation) land in it.
    struct SlashCommandContext
    {
        std::string room_id;
        std::shared_ptr<AccountSession> acting;
        RoomPane* pane = nullptr; // never null once dispatched
        const SlashCommandInvocation& inv;
    };
    // UI-thread handler for a built-in command that needs shell state. Returns
    // false when it does not handle this invocation (the command then falls
    // through to its registry `send` handler or a plain send).
    using SlashUiHandler = std::function<bool(const SlashCommandContext&)>;
    // Keyed by command name; entries are registered by register_slash_commands_()
    // for the commands in tesseract::available_commands() that have no `send`.
    std::unordered_map<std::string, SlashUiHandler> slash_ui_handlers_;
    void register_slash_commands_();
    // /leave from a pop-out: confirm in that pane's own window, then leave
    // through the pane's own leave route (which also closes the pop-out).
    void confirm_leave_in_pane_(RoomPane& pane, const std::string& room_id);

    // Close the tab for room_id. No-op if room_id isn't an open tab.
    // Closing the only open tab deselects to the "no active room" empty
    // state (RoomView falls back to showing BrandView) rather than leaving
    // it open — the same state already used on a fresh login, when leaving
    // the last-remaining tab's room, and during account switch/SDK restart.
    void tab_close(const std::string& room_id);

    // Ctrl/⌘+click on a tab: pop the room out into its own native window and
    // close the tab. Closes first so current_room_id_ moves off the room before
    // the new window's acquire_room_subscription_ runs (it then takes its own
    // SDK subscription rather than relying on the main window).
    void tab_popout_room(const std::string& room_id);

    // Navigate to the previous/next room in the global visit history.
    // To be wired to Alt+Left / Alt+Right (Cmd+[ / Cmd+] on macOS).
    void navigate_history_back();
    void navigate_history_forward();

    // Wire room_view_->on_link_clicked to intercept matrix: / matrix.to links
    // in-app and send everything else to the system browser.
    // Call once per shell after room_view_ is set.
    void setup_link_clicked_(views::RoomView* rv);

    // Navigate to the target described by a `https://matrix.to/#/…` URL or a
    // `matrix:` URI (MSC2312).  Safe to call from the UI thread at any time,
    // including before login completes — in that case the URI is stored and
    // replayed once the first rooms-update arrives.
    void open_matrix_link(const std::string& uri);

    // Jump to `event_id` in `room_id` (a permalink's target, or a forwarded
    // message's origin): a listed room is navigated to with the event
    // highlighted; otherwise the room is opened in place (upgraded rooms) or
    // offered in the Join dialog using `via`, with the event remembered.
    void open_room_event_(const std::string& room_id, const std::string& event_id,
                          const std::vector<std::string>& via);

    // ── Debounce ──────────────────────────────────────────────────────────────
    // Independent debounce channels. Each slot tracks its own generation so
    // concurrent debounced actions don't cancel one another.
    enum class DebounceSlot
    {
        RoomSearch,
        SaveSettings,
        MessageSearch,
        SearchStats,
        InRoomSearch,
        AccountDataSave,
        ThreadSearch,
        RoomDirectorySearch,
        ActivityMonitor,
        CacheSizes,
        SyncStatus,
        MarkRead,
        RoomListBackfill,
    };

    // Run fn() on the UI thread `ms` after the most recent call on `slot`,
    // dropping any earlier still-pending call on the same slot. Built on the
    // platform's post_to_ui_after_, with at most one delayed post pending per
    // slot however often it is called (a scroll handler can call it every
    // frame, and a post can cost a thread): a later call only replaces fn and
    // the pending post re-arms itself for the remainder. fn() always runs on
    // the UI thread.
    void debounce_(DebounceSlot slot, int ms, std::function<void()> fn);

    // Drop any pending debounce on `slot` without scheduling a replacement.
    // Use when an action (e.g. clearing the search box) must take effect now
    // and a queued debounce would otherwise clobber it.
    void cancel_debounce_(DebounceSlot slot);

    // ── Thread panel state machine ────────────────────────────────────────────
    // The panel-mode / trigger enums and the ThreadTransition value type, plus
    // the pure transition computation and backfill pagination guards, live in
    // ThreadPanelController. The state itself, and every side-effecting entry
    // point (on_threads_button_clicked, on_thread_open/close_requested,
    // on_thread_send(_reply)_requested, apply_thread_transition_), live on
    // main_room_pane_ (RoomPane) — RoomView's thread-panel callbacks are wired
    // directly to it via RoomPane::wire_room_view_(). These aliases remain for
    // ShellBase.cpp call sites that build a ThreadTransition to hand to
    // main_room_pane_->apply_thread_transition_(), and for the thread-
    // transition / thread-panel tests.
    using ThreadPanel = ThreadPanelController::ThreadPanel;
    using ThreadTrigger = ThreadPanelController::ThreadTrigger;
    using ThreadTransition = ThreadPanelController::ThreadTransition;

    // Pure: returns the next state + the subscription side-effects to apply.
    // No Client calls, no UI calls — safe to call from tests. Thin forwarder to
    // ThreadPanelController::compute_transition.
    static ThreadTransition compute_thread_transition_(ThreadPanel cur, ThreadPanel prev,
                                                       const std::string& current_root,
                                                       ThreadTrigger trigger,
                                                       const std::string& trigger_root)
    {
        return ThreadPanelController::compute_transition(cur, prev, current_root, trigger,
                                                         trigger_root);
    }

    // ── Pinned events public entry points (wired from RoomView callbacks) ──
    // Each forwards to the SDK and logs a failure on error. Idempotent on the
    // SDK side: pin of an already-pinned event / unpin of an already-unpinned
    // event are no-ops.
    void on_pin_requested(const std::string& event_id);
    void on_unpin_requested(const std::string& event_id);

    // Saved room-list state for one level of space navigation.
    // Declared public so all shells (including ObjC++) can name the type.
    struct SpaceNavFrame
    {
        std::array<bool, views::RoomListView::kNumSections> collapsed = {};
        float scroll_fraction = 0.f;

        static SpaceNavFrame capture(views::RoomListView* rlv);
        void restore(views::RoomListView* rlv) const;
        static void enter(views::RoomListView* rlv);
    };

    // For callbacks kept on an AccountSession (notifier, push connector): the
    // account outlives the window that installed them, so they hold the
    // AccountManager and pick a live window when they fire.
    static ShellBase* live_window_(const AccountManager& windows);
    static void deliver_notification_click_(const AccountManager& windows,
                                            const std::string& user_id, std::string room_id,
                                            std::string event_id, std::string token);
    static void deliver_notification_reply_(const AccountManager& windows,
                                            const std::string& user_id, std::string room_id,
                                            std::string event_id, std::string text);
    static void run_async_on_live_window_(const AccountManager& windows, std::function<void()> fn);

protected:
    // Per-slot debounce state (see debounce_). Keyed by
    // static_cast<int>(DebounceSlot).
    struct DebounceState
    {
        std::uint64_t gen = 0; // bumped by every call and cancel
        bool armed = false;    // a delayed post is pending
        int ms = 0;
        std::chrono::steady_clock::time_point last_call;
        std::function<void()> fn; // the latest call's action; empty when cancelled
    };
    std::unordered_map<int, DebounceState> debounce_state_;
    void arm_debounce_(int key, int delay_ms, std::uint64_t gen);
    // A debounced settings save is scheduled and has not run yet. The destructor
    // writes the settings in that case, since a superseded or late fire is dropped.
    bool settings_save_pending_ = false;
    // Set at the top of ~ShellBase() so that any save_settings_debounced_()
    // calls from ~RoomWindowBase() skip the debounce (which calls the pure-
    // virtual post_to_ui_after_()) instead of crashing.
    bool tearing_down_ = false;

    // Thin wrapper around main_room_pane_->refresh_pinned_for_current_room_()
    // — see RoomPane.h for the actual lookup/refresh logic, shared with every
    // pop-out's own on_room_info_updated path. Called from push_rooms_ (per
    // sync tick) and after_active_room_changed_ (per room switch).
    void refresh_pinned_for_current_room_();
    // Compute and apply calls-button visibility for one room header:
    // requires server support, a non-bridged room, and either the current
    // user's PL permitting org.matrix.msc3401.call.member, or the user
    // already being in a call for that room (so they can still hang up if
    // their permission was revoked mid-call).
    void update_call_btn_visibility_(views::RoomHeader* header, const std::string& room_id);
    // Blocks Join in room_id's open call lobby (with the reason) while the
    // user lacks the permission to enter the call; re-run on room-info
    // updates so a power-level change or a call starting lifts it live.
    void update_call_lobby_gate_(const std::string& room_id);

    // Post-switch hook: called by tab_open/tab_select/tab_navigate/tab_close
    // after current_room_id_ has been updated. Subscribes to the new active
    // room's thread list so the threads-button visibility check has up-to-date
    // data, and immediately seeds the button from the local snapshot (empty
    // when this is a first-time visit).
    void after_active_room_changed_();

    // Mark the account-data-backed prefs (currently just the room layout —
    // active room + open tabs — but this debounce+dirty-flag machinery is
    // generic, so future im.gnomos.tesseract fields can reuse it) as changed
    // and (re)start the debounced save timer — see persist_room_layout_pref_().
    void schedule_account_data_save_();

    // True from the moment schedule_account_data_save_() (re)arms the
    // debounce timer until persist_room_layout_pref_()'s save actually
    // executes. Checked at window-close so a graceful shutdown with nothing
    // unsaved skips the network round-trip entirely.
    bool account_data_dirty_ = false;

    // Persist the current room-layout prefs (active room + open tabs) for the
    // logged-in account.
    void persist_room_layout_pref_(bool blocking = false);
    // Every synced preference of the active account that is NOT the room
    // layout (bridge overrides, skin tone, browsed servers, pinned spaces).
    // The one place that decides what survives a prefs rewrite: Prefs::serialize
    // deletes the key of any empty field, so a rewrite that forgets one erases
    // it from the account data. Add new synced fields here.
    tesseract::PrefsData carried_prefs_() const;

    // Room browser's server picker: pushes the active account's saved servers
    // (plus its homeserver and the built-in defaults) into the Browse view,
    // and remembers a typed server once its directory answered.
    void refresh_directory_server_choices_();
    void on_directory_server_validated_(const std::string& server);

    // Drive the SDK subscription for a room switch.
    void start_room_subscription_(const std::string& room_id, std::vector<std::string> visible_ids);

    // ── Multi-account ─────────────────────────────────────────────────────────
    AccountManager& account_manager_;
    std::shared_ptr<AccountSession> active_account_;
    Client* client_ = nullptr;               // non-owning alias
    IEventHandler* event_handler_ = nullptr; // non-owning alias

    std::unordered_map<std::string, std::vector<RoomInfo>> per_account_rooms_;
    // Terminal sync errors seen per account, for the restart backoff in
    // handle_sync_error_impl_. Cleared when the account's room list arrives, as
    // sync is delivering again; the delay is also capped.
    std::unordered_map<std::string, int> sync_error_restarts_;

    // Attachment sends whose outcome isn't known yet, by upload request id
    // (0 = not in flight, restored at once). On a failure the composer content
    // goes back (see restore_failed_upload_); on success it is dropped.
    std::unordered_map<std::uint64_t, std::shared_ptr<UploadDraft>> upload_drafts_;
    // Deletes the "open in external app" files unless another window is open.
    void purge_open_media_if_only_window_();
    void add_save_failure_window_();
    void remove_save_failure_window_();
    // Each shell's destructor calls this: the share picker's thumbnail thread
    // posts through post_to_ui_, which is gone once the derived window is.
    void join_screen_thumb_worker_();
    // Destroys the call window and pop-outs. A shell whose windows reach into
    // its own members calls this from its destructor; else ~ShellBase does.
    void destroy_secondary_windows_();
    // For a window that is hidden instead of closed: hang up its call and close
    // its pop-outs, which would otherwise live on with nothing to show for them.
    void release_hidden_window_();
    void remember_upload_draft_(std::uint64_t request_id, std::shared_ptr<UploadDraft> draft);
    // Put a failed attachment send back where it came from, like
    // report_unsent_message_ does for text: the sender's pop-out or the main
    // composer when it is free, else the room's saved draft.
    void restore_failed_upload_(const std::shared_ptr<UploadDraft>& draft);
    // Room list of account user_id: rooms_ for the active account, else its
    // last per_account_rooms_ snapshot (empty if none yet).
    const std::vector<RoomInfo>& rooms_for_(const std::string& user_id) const
    {
        if (active_account_ && active_account_->user_id == user_id)
        {
            return rooms_;
        }
        static const std::vector<RoomInfo> kNone;
        auto it = per_account_rooms_.find(user_id);
        return it != per_account_rooms_.end() ? it->second : kNone;
    }
    std::unordered_map<std::string, std::vector<InviteInfo>> per_account_invites_;
    std::unordered_map<std::string, std::vector<KnockedRoomInfo>> per_account_my_knocks_;

    // Last tray indicator state pushed to on_tray_unread_changed_().  Used to
    // suppress redundant hook calls (and the per-shell icon repaint they
    // trigger) when a sync tick produces no net change to the aggregate.
    bool last_tray_unread_ = false;
    bool last_tray_highlight_ = false;

    // Last value pushed to on_account_badges_changed_(). Same dedup purpose
    // as last_tray_unread_/last_tray_highlight_ above.
    bool last_other_accounts_unread_ = false;

    // Last dock badge count pushed to on_dock_badge_changed_().  UINT64_MAX
    // is used as a sentinel meaning "never sent" so the first call always fires.
    uint64_t last_dock_badge_count_ = UINT64_MAX;

    // Owns the per-account settings controller. Rebuilt on every login /
    // account switch via ensure_settings_controller_(), which installs the
    // key-dialog hooks (prompt_passphrase_, pick_save_file_, pick_open_file_)
    // and binds the controller to the settings view.
    std::unique_ptr<tesseract::SettingsController> settings_controller_;

    // Owns the per-account history-export controller. Rebuilt on every
    // login/account switch via ensure_history_export_controller_(), which
    // installs the folder picker (pick_folder_) and the export dialog's
    // callbacks.
    std::unique_ptr<tesseract::HistoryExportController> history_export_controller_;
    std::string history_export_room_; // whose export is running or last ran

    std::unique_ptr<Client> pending_login_client_;
    // Pending login clients replaced by reset_pending_login_client_() while a
    // LoginView worker may still be inside a call on them (the workers hold a
    // raw pointer). Freed once the pools are idle, or at shutdown after the
    // pools drain. Their pending-* data dirs wait here too: removed only after
    // the clients (and their open SQLite files) are gone. Declared before the
    // clients so it is destroyed after them.
    tesseract::RetiredLoginDirs retired_login_dirs_;
    std::vector<std::unique_ptr<Client>> retired_login_clients_;
    std::filesystem::path pending_login_temp_dir_;
    bool pending_login_is_add_account_ = false;
    // Account to return to when an add-account attempt ends without a new one.
    std::string add_account_return_uid_;
    // URI from open_matrix_link() deferred until the first rooms-update.
    std::string pending_matrix_link_;
    // Event id to scroll to once a room joined from an event permalink finishes
    // joining, keyed by the permalink's room id (matched against joined_room_id
    // in handle_room_action_complete_ui_). Cleared on consume; a stale entry
    // (user edited the join target) is harmless and tiny.
    std::unordered_map<std::string, std::string> pending_event_scroll_after_join_;
    // Server-name routing hints (`?via=` from a matrix.to / `matrix:` permalink),
    // keyed by the permalink's room id or alias. Stashed by open_matrix_link()
    // and consumed by join_room_command_ / knock_room_command_ /
    // lookup_room_command_ so a federated room the homeserver doesn't already
    // know stays reachable. Every followed link adds one, so the table is capped;
    // see remember_join_via_().
    std::unordered_map<std::string, std::vector<std::string>> pending_join_via_;
    static constexpr std::size_t kMaxPendingJoinVia = 128;
    // Keys of pending_join_via_, oldest first, so the cap drops the stalest hint.
    std::deque<std::string> pending_join_via_order_;
    // Records `via` for `key`. At the cap, the oldest entry is dropped first.
    void remember_join_via_(std::string key, std::vector<std::string> via);

    // ── Active-account identity ───────────────────────────────────────────────
    std::string my_user_id_;
    std::string my_display_name_;
    std::string my_avatar_url_;
    // The user's own avatar per room (m.room.member content), "user_id\nroom_id" → mxc;
    // "" means the room has none (the strip then shows my_avatar_url_). Filled
    // lazily by request_own_room_avatar_, dropped when an own membership event
    // arrives for the room. Cleared on account switch / logout.
    std::unordered_map<std::string, std::string> own_room_avatar_;
    std::unordered_set<std::string> own_room_avatar_in_flight_;
    // Lookups requested while one for the same key was already in flight:
    // re-run once it lands, since its result may predate the change.
    std::unordered_set<std::string> own_room_avatar_dirty_;
    // Every mxc that went through the avatar fetch/decode paths, so toggling
    // "Animate avatars" can evict exactly those entries (the thumbnail and
    // animation caches are shared with timeline thumbnails and stickers).
    std::unordered_set<std::string> avatar_mxcs_;
    std::string strip_avatar_room_; // room the strip last resolved for
    std::string strip_avatar_user_; // ...and for which account
    std::string strip_slot_key_;    // own_room_avatar_ key for those two
    // Bumped whenever the avatar animation mode flips (setting toggled, low
    // power mode entered/left). An avatar fetch remembers the value at
    // dispatch; a delivery from an older generation is dropped and re-fetched
    // in the current mode.
    std::uint32_t avatar_mode_gen_ = 0;

    // ── Tab state ─────────────────────────────────────────────────────────────
    struct TabState
    {
        std::string room_id;
        float scroll_offset = 0.f; // fractional [0,1]: 0=top, 1=bottom
    };
    std::vector<TabState> tabs_;
    size_t active_tab_idx_ = 0;

    // Per-room compose drafts (unsent compose-bar content stashed on room
    // switch) now live on main_room_pane_ — see
    // RoomPane::save_compose_draft_/apply_compose_draft_/clear_compose_drafts_.

    // ── Rooms ─────────────────────────────────────────────────────────────────
    std::vector<RoomInfo> rooms_;
    // True once the active account's room list has arrived at least once. An
    // empty rooms_ is a valid answer (a new account), so it cannot mean "not yet".
    bool room_list_received_ = false;
    // room_id → index into rooms_, for O(1) lookup instead of a linear scan on
    // the room-switch path (space-detection, set_room, tab-bar metadata). rooms_
    // is only ever wholesale-replaced or cleared (never mutated in place), and
    // those writers call mark_room_index_dirty_(); the index is rebuilt lazily on
    // the next room_by_id_() so frequent sync ticks (which re-sort rooms_ without
    // anyone reading the index between them) don't each pay an O(n) rebuild.
    mutable std::unordered_map<std::string, std::size_t> room_index_by_id_;
    mutable bool room_index_dirty_ = true;
    void rebuild_room_index_() const;
    void mark_room_index_dirty_()
    {
        room_index_dirty_ = true;
    }
    // O(1) room lookup by id; nullptr when not present. The returned pointer is
    // valid until rooms_ is next replaced/cleared.
    const RoomInfo* room_by_id_(const std::string& room_id) const;
    // Upgraded (tombstoned) rooms the user is in whose successor is joined too:
    // the room list hides them, but their history stays reachable ("View older
    // messages", old permalinks). Filled on demand by open_room_version_();
    // room_by_id_() falls back to it. Entries are dropped once the room shows up
    // in rooms_ again (push_rooms_). Node-based, so pointers stay valid across
    // unrelated inserts.
    std::unordered_map<std::string, RoomInfo> hidden_rooms_;
    // Open `room_id` — a previous or next version of an upgraded room — in the
    // active tab. Listed rooms navigate directly; a joined-but-unlisted one is
    // looked up in the SDK first; a room the user isn't in is joined using `via`
    // (`join_if_missing`) or offered in the Join dialog instead, as for any other
    // permalink. `highlight_event` is jumped to once the room is open.
    void open_room_version_(const std::string& room_id, const std::vector<std::string>& via,
                            const std::string& highlight_event = {}, bool join_if_missing = true);
    // ── Invites ───────────────────────────────────────────────────────────────
    std::vector<InviteInfo> invites_;
    // ── Room knocking (MSC2403) ──────────────────────────────────────────────
    // Rooms the active account has knocked on and is still awaiting a
    // decision for — mirrors invites_ exactly (global snapshot, refreshed by
    // push_my_knocks_ on every on_my_knocks_updated_ tick).
    std::vector<KnockedRoomInfo> my_knocks_;
    // Pending knock requests for whichever room's admin-side "Requests to
    // join" panel is currently open. Only one room is ever subscribed at a
    // time (subscribe on panel open, unsubscribe on panel close/room
    // switch), so a single cache — not a per-room map — suffices.
    std::string knock_requests_panel_room_id_;
    // Account whose client holds that subscription (a pop-out's may differ
    // from the active one).
    std::weak_ptr<AccountSession> knock_requests_panel_account_;
    // Owner for the RoomWindowBase being constructed by
    // open_room_in_new_window (null: the active account).
    std::shared_ptr<AccountSession> pending_popout_owner_;
    std::vector<KnockRequestInfo> current_room_knock_requests_;
    // Populated asynchronously from update_space_children_cache_(); read
    // synchronously in refresh_room_list_().
    std::unordered_map<std::string, std::vector<std::string>> space_children_cache_;

    // space_id → child room IDs that are NOT in rooms_ (unjoined children).
    // Built alongside space_children_cache_ inside update_space_children_cache_().
    std::unordered_map<std::string, std::vector<std::string>> unjoined_space_children_cache_;

    // space_id → per-room summaries for unjoined children.
    // Entries are initially placeholder (room_id only, name empty); real data
    // is filled in per-room as rows are painted via fetch_single_room_summary_.
    std::unordered_map<std::string, std::vector<tesseract::RoomSummary>> unjoined_summaries_cache_;
    // Per-room exponential backoff for rooms that returned an error (403/404/…).
    // Keyed by room, not space: a room's failure is a property of the room, so
    // it survives space switches (and is seeded from the persisted backoff).
    struct UnjoinedRetryState
    {
        int attempts = 0;
        std::chrono::steady_clock::time_point next_retry;
    };
    std::unordered_map<std::string, UnjoinedRetryState> unjoined_fetch_retry_;
    // In-flight summary fetches for one space. The sidebar and the space-root
    // panel can each be showing a different space, so fetch ownership is per
    // space: cancelling one space never disturbs another's fetches.
    struct UnjoinedFetchState
    {
        // Captured by each fetch_single_room_summary_ call so completions that
        // outlive a cancel are discarded. Never 0 (0 = "no such fetch").
        std::uint64_t gen = 0;
        // Room IDs whose individual summary fetch is currently in flight.
        std::unordered_set<std::string> pending;
    };
    std::unordered_map<std::string, UnjoinedFetchState> unjoined_fetch_;
    std::uint64_t unjoined_fetch_gen_counter_ = 0;
    // Bumped on every lookup_room_command_ call (Join tab of AddRoomView);
    // captured by the posted continuation so a stale get_room_summary()
    // result from a superseded lookup is discarded. Mirrors
    // UnjoinedFetchState::gen's exact idiom.
    std::uint64_t join_room_lookup_gen_ = 0;
    // Monotonically increasing counter for async FFI request IDs. UI-thread-only.
    // Request ids are process-wide: an account's event bridge can move to
    // another window with requests in flight, and replies match on id alone.
    static inline std::atomic<std::uint64_t> next_request_id_{0};
    // request_id → target_room_id for in-flight async forwards.
    std::unordered_map<std::uint64_t, std::string> pending_forwards_;
    // In-flight get_space_child_summary_async requests keyed by request_id.
    struct PendingSummaryRequest
    {
        std::string space_id;
        std::string room_id;
        std::uint64_t gen = 0;
    };
    std::unordered_map<std::uint64_t, PendingSummaryRequest> pending_summaries_;
    std::string current_room_id_;
    // Set while the full-window app-settings page (SettingsView) replaces the
    // main app surface. While set, compose_window_title_() stays plain
    // "Tesseract" instead of "Tesseract - <room>".
    bool app_settings_open_ = false;
    // Narrow single-pane layout currently showing the room list: the title
    // omits the room name (set from MainAppWidget::on_room_pane_hidden_changed).
    bool room_pane_hidden_ = false;
    bool settings_opened_from_login_ = false;
    // Latched by take_settings_from_login_() so set_app_settings_open_(false),
    // which every shell calls right after it, knows settings closed to login.
    bool settings_closed_to_login_ = false;
    // True while the encryption-flag client reload runs (the BusyDialog is up).
    bool busy_dialog_open_ = false;
    bool login_recheck_pending_ = false;
    // Most-recently-visited room IDs in visit order (front = most recent),
    // recorded in after_active_room_changed_(). Feeds the Ctrl+K quick
    // switcher's "Recent" strip and the Ctrl+Tab MRU switcher. Persisted per
    // account as im.gnomos.tesseract "recent_rooms" by
    // persist_room_layout_pref_(); seeded from AccountSession::recent_rooms on
    // account activation.
    std::vector<std::string> recent_room_ids_;
    static constexpr std::size_t kRecentRoomsMax = 8;
    // Navigation history for Alt+Left / Alt+Right back-forward traversal.
    // Separate from recent_room_ids_ (MRU). In-memory only.
    std::vector<std::string> room_nav_history_;
    std::size_t room_nav_history_cursor_ = 0;
    bool room_nav_in_progress_ = false;
    static constexpr std::size_t kNavHistoryMax = 100;
    // Tracks the invite currently shown in the InviteCard so the action
    // callbacks (on_accept / on_decline / on_block) can target the right room.
    struct InviteContext
    {
        std::string room_id;
        std::string inviter_id;
    };
    std::optional<InviteContext> current_invite_;
    // Tracks the knock currently shown in the KnockStatusCard so on_cancel
    // targets the right room. Empty when no card is shown.
    std::string current_knock_status_room_id_;
    /// Rooms to restore on next on_rooms_updated_: [0] is the active tab,
    /// [1..N] are background tabs. Cleared once fully consumed.
    std::vector<std::string> pending_restore_rooms_;
    /// Counts push_rooms_() ticks where pending_restore_rooms_ was still
    /// non-empty (i.e. background-warming dispatches were skipped in favor
    /// of the restore — see push_rooms_'s restore_pending gate). The
    /// previously-active room can legitimately never reappear (left/kicked
    /// from another device since last session), which would otherwise gate
    /// backfill/bridge-check/prefetch for the rest of the session; this caps
    /// how long that gate holds before giving up and letting them resume
    /// regardless. Reset whenever pending_restore_rooms_ is (re)populated.
    int restore_gate_ticks_ = 0;
    static constexpr int kRestoreGateMaxTicks = 20;
    /// Pop-out room IDs to reopen after the room list becomes available.
    /// Populated from Settings::popout_windows at session restore time.
    std::vector<std::string> pending_restore_popouts_;

    // Populate pending_restore_popouts_ from Settings::popout_windows, once
    // per session restore (idempotent: no-op when already populated).
    // Platform shells call this right after setting pending_restore_rooms_.
    void populate_pending_restore_popouts_();
    std::vector<std::string> space_stack_;

    // The space currently shown in main_app_->space_root(), or empty when
    // it isn't showing. Set by show_space_root_(), cleared alongside
    // main_app_->hide_space_root(). Used by refresh_space_root_children_'s
    // callers to avoid rebuilding the room-management section's data for a
    // space that isn't even visible.
    std::string space_root_shown_id_;

    // Current room-list search query (empty when search is inactive). Owned by
    // the shared search-field wiring in wire_main_app_widget_(); read by
    // is_room_search_active_().
    std::string room_search_text_;

    // Saved room-list state for each level of space navigation (parallel to
    // space_stack_). The top entry holds the parent's collapse + scroll state,
    // restored when the user presses back.
    std::vector<SpaceNavFrame> space_nav_frames_;

    bool compose_typing_active_ = false;
    std::chrono::steady_clock::time_point compose_typing_sent_{};
    bool relayout_scheduled_ = false; // a coalesced relayout flush is pending

    // ── Image caches ──────────────────────────────────────────────────────────
    // Bounded, TTL'd image caches. Images stay warm for the TTL window after a
    // room switch / scroll-off, then get reclaimed; widgets pin what they
    // display by holding the ImageRef from acquire() (see PixmapCache).
    //
    // Holds server-scaled thumbnails: avatars (≤80px) and inline static media
    // previews (image/video/url-preview). Separate from image_cache_ so small
    // thumbnails kept resident for scrolling are never evicted by a large
    // full-size image, and vice versa. Thumbnails are NOT pinned by any widget
    // (they are protected while painted by peek() refreshing their TTL). A long
    // TTL keeps them resident across idle periods so returning to a static
    // window does not flash blank avatars; the byte budget still bounds memory.
    bool media_disk_cache_pruned_ = false;
    bool waveform_store_inited_ = false;

    // ── Full-resolution lightbox cache ─────────────────────────────────────────
    // Full-res decodes for the image viewer (main window AND pop-out windows,
    // all four shells). Separate from image_cache_, which on Qt6 holds only the
    // 320px inline-bound decode. Keyed by the PLAIN source token / avatar mxc —
    // the same key the viewer overlay looks up via media_url_ — so the viewer
    // providers can consult it first. Bounded by a simple insertion-order FIFO
    // cap; the lightbox shows one image at a time and recently-viewed ones are
    // cheap to re-decode from the namespaced ("fullres:") disk cache.
    std::unordered_map<tk::CacheKey, std::unique_ptr<tk::Image>, tk::CacheKeyHash> viewer_fullres_;
    std::vector<tk::CacheKey> viewer_fullres_order_; // FIFO eviction order
    std::unordered_set<std::string> viewer_fullres_in_flight_;
    static constexpr std::size_t kViewerFullresCacheMax_ = 6;

    // ── Shared view pointers ──────────────────────────────────────────────────
    // The root MainAppWidget and its RoomView, set once by each shell right
    // after it builds the widget tree and BEFORE sync starts. ShellBase's
    // concrete handle_*_ui_ implementations drive the view through these (the
    // per-shell native surface is repainted via request_relayout_/repaint_).
    views::MainAppWidget* main_app_ = nullptr;
    views::RoomView* room_view_ = nullptr;

    // The main window's own currently-displayed-room pane, sharing the same
    // per-room wiring/SDK-operation logic every pop-out uses via
    // RoomWindowBase. Constructed once (right after wire_main_app_widget_)
    // and retargeted on every tab switch — see RoomPane::retarget(). The sole
    // source of truth for room_view_'s image/video viewer callbacks (the
    // former wire_main_app_viewers_ duplicate was removed).
    std::unique_ptr<RoomPane> main_room_pane_;

    // Last visibility state applied by update_video_playback_suspension_(),
    // so it's a no-op when called redundantly (e.g. from both changeEvent and
    // showEvent on the same transition).
    bool video_playback_suspended_ = false;

    // MSC2545 emoticon flat list — every pack's images, unfiltered by room.
    // Rebuilt on handle_image_packs_updated_ui_. Used only by
    // shortcode_for_mxc_ (rendering an *existing* reaction chip's label,
    // which must resolve regardless of room scope) — the shortcode popup's
    // own candidate list is emoticons_for_room_(), not this.
    std::vector<tesseract::ImagePackImage> cached_emoticons_;
    // Counts image pack updates, of any account, for caches that panes keep.
    std::uint64_t image_packs_generation_ = 1;
    // Same images as cached_emoticons_, grouped by their owning pack — the
    // source emoticons_for_room_ filters per composer without re-fetching
    // from the SDK. Rebuilt alongside cached_emoticons_.
    std::vector<std::pair<tesseract::ImagePack, std::vector<tesseract::ImagePackImage>>>
        emoticon_packs_;

    // ── Media fetch dedup sets ────────────────────────────────────────────────
    std::unordered_set<std::string> voice_prefetched_;
    // Voice/audio playback bytes warmed asynchronously so the play/scrub UI
    // path never blocks on a network fetch. Filled by voice_bytes_or_fetch_
    // when a download lands; consumed (moved out) by the next play/scrub of the
    // clip. Cleared on logout / cache wipe, and capped (see voice_bytes_or_fetch_)
    // so warmed-but-never-replayed clips can't retain audio files unbounded.
    std::unordered_map<std::string, std::vector<std::uint8_t>> voice_bytes_cache_;
    std::unordered_set<std::string> voice_bytes_in_flight_;
    std::unordered_set<std::string> voice_waveform_in_flight_;
    // Waveforms computed this session, for rows rebuilt since (the event itself
    // carries none).
    std::unordered_map<std::string, std::vector<std::uint16_t>> computed_waveforms_;
    // Hands a row the waveform already computed for `src`, if there is one.
    void reuse_computed_waveform_(const std::string& src, const std::string& room_id,
                                  const std::string& event_id);
    std::unordered_set<std::string> video_thumb_in_flight_;
    // Videos no frame could be taken from. Retrying would download the video
    // again on every repaint.
    std::unordered_set<std::string> video_thumb_failed_;
    // Dedup guard for fetch_reply_details, keyed by event_id — not room_id,
    // so unlike pagination_/last_sent_receipt_ it can't be pruned when a
    // room ages out of the warm-subscription LRU. RoomPane::ensure_reply_details_()
    // bounds it directly (full clear once oversized, mirroring
    // voice_bytes_cache_'s cap) instead. Deliberately stays here (rather than
    // moving onto RoomPane along with ensure_reply_details_/
    // retry_stale_reply_previews_ themselves) since it's an account-wide dedup
    // set shared across the main timeline, every open thread, and every
    // pop-out window — RoomPane reaches it via the friend grant below.
    // Entries are reply_details_key_(account, event_id): another account's
    // pop-out of the same room fetches through its own client.
    std::unordered_set<std::string> reply_details_requested_;
    static std::string reply_details_key_(const std::string& user_id, const std::string& event_id)
    {
        return user_id + '\n' + event_id;
    }
    std::unordered_set<std::string> media_fetches_in_flight_;
    // TEMP diagnostic guard (remove once the redundant-decode/reset bug is
    // found — see anim_image_cache.cpp/ShellBase.cpp's other TEMP debug
    // logging): media_fetches_in_flight_ alone isn't enough to dedup a
    // sticker/image DECODE, only the FETCH — its erase_inflight_ callback
    // necessarily fires before the per-shell async decode (dispatched from
    // on_media_bytes_ready_, which is virtual and gives shared code no
    // completion signal to hook) has actually stored anything, leaving a
    // window where a second ensure_media_image_() call — or a
    // run_media_prefetch_impl_() disk-only prefetch pass, which independently
    // decodes via the plain (non-windowed) decode_image_() — sees no guard
    // active and dispatches its own independent decode of the same key. This
    // was confirmed to be the actual cause of an animated sticker's playback
    // getting reset/corrupted by a second, redundant decode racing the
    // first. Self-expiring (checked by deadline, not explicitly cleared)
    // rather than requiring a completion signal from the 4 per-shell decode
    // implementations: url (or run_media_prefetch_impl_'s disk_key, which is
    // the same string for every non-thumbnail kind) -> the monotonic_ms_()
    // deadline after which a fresh decode dispatch for it is allowed again,
    // even if nothing ever explicitly clears this entry. Both
    // ensure_media_image_ and run_media_prefetch_impl_ check AND set this —
    // whichever dispatches first blocks the other for the window.
    static constexpr std::int64_t kDecodePendingWindowMs = 8000;
    std::unordered_map<std::string, std::int64_t> media_decode_pending_until_ms_;
    // Where the bytes now being decoded came from, by decode key.
    std::unordered_map<std::string, tk::CacheKey> decoding_disk_keys_;
    // Single-flight guard for the pre-paint prefetch's disk-only decode tasks
    // (run_media_prefetch_impl_). Deliberately SEPARATE from
    // media_fetches_in_flight_: the prefetch never touches the network, so if
    // it shared that set a cold-cache disk miss would mark the key "in flight"
    // and suppress the lazy path's real (network-capable) fetch — the key
    // would then never actually download. UI-thread-only, same as
    // media_fetches_in_flight_.
    std::unordered_set<std::string> media_prefetch_in_flight_;
    std::unordered_set<std::string> sticker_fetches_in_flight_;
    std::unordered_set<std::string> emoji_fetches_in_flight_;
    std::unordered_set<std::string> tile_fetches_in_flight_;
    // OSM tile URLs that failed to fetch, suppressing retries this session.
    // Cleared on account switch / logout / "Clear Cache" — see the matching
    // comment on url_previews_ below.
    std::unordered_set<std::string> tile_fetch_failed_;
    // Keys for which on_media_bytes_ready_ received non-empty bytes but the
    // platform decoder rejected them (e.g. unsupported format, corrupt data).
    // Guards ensure_media_image_ / ensure_media_thumbnail_ / ensure_*_avatar_
    // from re-queuing fetches that will always fail. Cleared on logout/cache
    // wipe so a re-login or server fix can recover.
    std::unordered_set<std::string> media_decode_failed_;
    // Tracks which event_ids have had ensure_row_media_() called so that the
    // lazy visible-range callback skips events already prepped in build_rows_().
    // Cleared on room switch in after_active_room_changed_().
    std::unordered_set<std::string> media_prepped_event_ids_;

    // Keys whose media fetch returned empty (network error / 5xx / timeout).
    // Unlike media_decode_failed_ (permanent), these back off and recover: a
    // growing cooldown throttles re-requests so a dead-homeserver avatar stops
    // hammering on every sync tick, but a recovered server reloads after the
    // window. Keyed by the same mxc/url the ensure_* guards already use.
    using MediaFetchBackoff = tesseract::MediaFetchBackoff;
    std::unordered_map<std::string, MediaFetchBackoff> media_fetch_failed_;

    bool media_fetch_backed_off_(const std::string& key) const
    {
        auto it = media_fetch_failed_.find(key);
        return it != media_fetch_failed_.end() &&
               std::chrono::steady_clock::now() < it->second.retry_after;
    }
    // True when nothing will resolve `key` soon, so the room-switch gate must
    // not wait on it: a media key in failure backoff or permanently
    // undecodable, a URL whose preview already failed (cached, so never
    // re-requested), or any preview while the server has previews disabled
    // (never requested), or a preview in an encrypted room (never requested
    // either, see url_preview_fetch_allowed_). A failure *event* only fires
    // when a fetch actually runs; this covers revisits where the guards skip
    // the fetch entirely.
    bool media_dep_known_failed_(const std::string& key, const std::string& room_id) const
    {
        if (media_decode_failed_.contains(key) || media_fetch_backed_off_(key))
        {
            return true;
        }
        if (key.starts_with("http://") || key.starts_with("https://"))
        {
            if (!server_info_.preview_url_enabled || !url_preview_fetch_allowed_(room_id))
            {
                return true;
            }
            auto it = url_previews_.find(key);
            return it != url_previews_.end() && it->second.failed;
        }
        return false;
    }
    // `sess` is the account the fetch was issued for. The back-off is stored in
    // that account's cache, not in whichever account is active when it lands.
    void note_media_fetch_failed_(const std::string& key,
                                  const std::shared_ptr<AccountSession>& sess);
    void note_media_fetch_ok_(const std::string& key, const std::shared_ptr<AccountSession>& sess);

    // ── Async media request registry ──────────────────────────────────────────
    // Correlates an outstanding fetch_media_async / get_url_preview_async call
    // (by request_id) with the UI-thread completion to run when on_media_ready /
    // on_url_preview_ready fires. UI-thread-only — on_media_ready arrives via
    // post_to_ui_. A request dropped from the map (room-switch cancel) makes any
    // late callback a no-op. group_id (a non-zero hash of the originating room,
    // or 0 for never-cancelled requests like map tiles) lets cancel_media_group_
    // drop a room's pending requests in bulk and abort their Rust tasks.
    using PendingMediaReq = tesseract::PendingMediaReq;
    std::unordered_map<std::uint64_t, PendingMediaReq> pending_media_;
    static inline std::atomic<std::uint64_t> next_media_req_id_{1};
    // Reverse map: a media display/cache key → the request_id currently fetching
    // it. Lets on_visible_rows_changed_ translate the visible rows' fetch tokens
    // into the request_ids to raise via client_->prioritize_media. At most one
    // in-flight request per key (the dedup sets enforce this), so the mapping is
    // unambiguous. Populated by begin_media_req_, dropped on completion/cancel.
    std::unordered_map<std::string, std::uint64_t> media_key_to_req_;
    // Cancellation group of the currently-active room's timeline media. When the
    // active room changes, after_active_room_changed_ cancels this group's
    // still-pending downloads before adopting the new room's group.
    std::uint64_t active_media_group_ = 0;

    // Cancellation groups of every currently-open room-media gallery (the main
    // window's plus any pop-outs'). A gallery fetches thumbnails under its own
    // salted group (RoomPane::media_view_group_) so closing it cancels only its
    // own downloads; without this set, fetch_media_pipeline_'s should_deliver_
    // gate — which otherwise only passes group 0 or active_media_group_ — would
    // drop every one of those thumbnails as "stale". Maintained by RoomPane
    // open_/close_room_media_view_ (UI thread only). Rarely more than one entry.
    std::unordered_set<std::uint64_t> active_media_view_groups_;

    // The ordinary (non-gallery) media group for every room currently shown
    // by a live pop-out window — i.e. every key of secondary_windows_, mapped
    // through media_group_for_room_. Without this, fetch_media_pipeline_'s
    // should_deliver_ gate only recognizes the main window's current room
    // (active_media_group_) or an open gallery (active_media_view_groups_
    // above), so a pop-out showing any OTHER room had its ordinary timeline
    // media (message thumbnails, not the gallery) silently dropped as "stale"
    // — bytes already in a shared cache (e.g. from an earlier main-window
    // visit) still rendered, masking the bug until the user scrolled up into
    // history that was never fetched before. Maintained by
    // register_room_window_/unregister_room_window_ (UI thread only).
    std::unordered_set<std::uint64_t> active_popout_media_groups_;

    // Stable non-zero group id for a room's media (so a switch cancels the right
    // set). 0 is reserved for ungrouped / never-cancelled requests.
    static std::uint64_t media_group_for_room_(const std::string& room_id)
    {
        return media_group_for_room(room_id);
    }

    // Hand out a fresh non-zero group id for a caller that needs one
    // independent of any room (e.g. a RoomPane's own video-viewer fetch,
    // which must be cancellable without being tied to room-switch
    // cancellation — see RoomPane::vid_fetch_group_).
    std::uint64_t next_media_group_id_ = 1;
    std::uint64_t alloc_media_group_()
    {
        return next_media_group_id_++;
    }

    // Allocate a request_id and register a bytes-completion. Returns the id to
    // pass to client_->fetch_media_async. `on_cancel` clears the caller's dedup
    // key if the request is cancelled before completing.
    std::uint64_t begin_media_req_(std::uint64_t group_id,
                                   std::function<void(std::vector<std::uint8_t>&&)> on_bytes,
                                   std::function<void()> on_cancel = {},
                                   std::string priority_key = {})
    {
        std::uint64_t id = next_media_req_id_++;
        if (!priority_key.empty())
        {
            media_key_to_req_[priority_key] = id;
        }
        pending_media_[id] = PendingMediaReq{
            group_id, std::move(on_bytes), {}, std::move(on_cancel), std::move(priority_key)};
        on_inflight_ui_();
        return id;
    }

    // Allocate a request_id and register a URL-preview completion.
    std::uint64_t begin_url_preview_req_(std::uint64_t group_id,
                                         std::function<void(std::string&&)> on_preview,
                                         std::function<void()> on_cancel = {})
    {
        std::uint64_t id = next_media_req_id_++;
        pending_media_[id] =
            PendingMediaReq{group_id, {}, std::move(on_preview), std::move(on_cancel)};
        on_inflight_ui_();
        return id;
    }

    // Correlates an outstanding fetch_source_stream_async call with its
    // UI-thread callbacks. Deliberately a SEPARATE map from pending_media_:
    // that struct's on_bytes/on_preview tagging already assumes exactly-one
    // completion, and every one-shot caller (avatars, thumbnails, URL tiles,
    // GIFs) would need to reason about a third shape for no benefit. A
    // streaming request instead fires on_chunk zero or more times, then
    // exactly one of on_done/on_failed — never both, never neither, unless
    // the request is cancelled (cancel_media_group_ below erases it with
    // neither running, same "late callback is a no-op" contract as
    // pending_media_).
    using PendingMediaStream = tesseract::PendingMediaStream;
    std::unordered_map<std::uint64_t, PendingMediaStream> pending_media_streams_;

    // Allocate a request_id and register a streaming completion. Returns the
    // id to pass to client_->fetch_source_stream_async. Shares
    // next_media_req_id_'s counter with begin_media_req_/
    // begin_url_preview_req_ so request ids stay globally unique across
    // every pending-request map.
    std::uint64_t begin_media_stream_req_(
        std::uint64_t group_id,
        std::function<void(std::vector<std::uint8_t>&&, std::uint64_t)> on_chunk,
        std::function<void()> on_done, std::function<void(std::uint8_t)> on_failed)
    {
        std::uint64_t id = next_media_req_id_++;
        pending_media_streams_[id] = PendingMediaStream{group_id, std::move(on_chunk),
                                                        std::move(on_done), std::move(on_failed)};
        on_inflight_ui_();
        return id;
    }

    // Call before request_stop(): what it ends comes back empty, and must not
    // be remembered as a failed fetch or preview.
    void abort_pending_media_()
    {
        for (auto& [_, req] : pending_media_)
        {
            req.aborted = true;
        }
    }
    // True while the completion of an aborted request runs.
    bool media_result_aborted_ = false;
    // When a failed URL preview may be asked for again.
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> url_preview_retry_after_;

    // Abort and drop every pending media request in `group_id` (room switch,
    // or a RoomPane's own video-viewer cancel-on-close/cancel-before-reopen).
    // Runs each dropped request's on_cancel so its dedup key is freed and the
    // media can be re-requested when the room is re-entered. Streaming
    // requests are simply dropped with neither on_done nor on_failed run —
    // they have no dedup key to free, and a subsequent late on_media_chunk
    // for this request_id becomes a no-op lookup miss in
    // handle_media_chunk_ui_.
    void cancel_media_group_(std::uint64_t group_id)
    {
        if (group_id == 0 || !client_)
        {
            return;
        }
        client_->cancel_media_group(group_id);
        // A pop-out of another account downloads through that account's client.
        for (const auto& account : account_manager_.accounts())
        {
            if (account && account->client && account->client.get() != client_)
            {
                account->client->cancel_media_group(group_id);
            }
        }
        for (auto it = pending_media_.begin(); it != pending_media_.end();)
        {
            if (it->second.group_id == group_id)
            {
                if (!it->second.priority_key.empty())
                {
                    media_key_to_req_.erase(it->second.priority_key);
                }
                if (it->second.on_cancel)
                {
                    it->second.on_cancel();
                }
                it = pending_media_.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (auto it = pending_media_streams_.begin(); it != pending_media_streams_.end();)
        {
            if (it->second.group_id == group_id)
            {
                it = pending_media_streams_.erase(it);
            }
            else
            {
                ++it;
            }
        }
        on_inflight_ui_();
    }

    // DM creation in-flight guard. Keyed by target user_id.
    std::unordered_set<std::string> dm_in_flight_user_ids_;

    // ── Quick-switcher user mode ("@" → start a DM by mxid) ────────────────────
    // Roster of known users (DM partners + members of joined rooms), keyed by
    // mxid. Built lazily on the worker pool the first time the switcher enters
    // user mode; invalidated on account switch and when the active account's
    // room set changes. Live-resolved unseen users are inserted here too.
    // UI-thread access only.
    std::unordered_map<std::string, tesseract::RoomMember> known_users_;
    bool known_users_built_ = false;
    bool known_users_building_ = false;
    // Order-independent fingerprint (XOR of per-id hashes) of the active
    // account's joined-room-id set, so the roster is invalidated when the set
    // *changes* — including a same-cycle join+leave that leaves the count equal.
    std::size_t known_users_room_set_hash_ = 0;
    // Fingerprint of the capped (top-N most-recently-active) set of quiet-unread
    // rooms — combining each (room_id, unread_count) pair — so the one-shot
    // unread prefetch only re-fires when the *prefetch-relevant* set changes (a
    // new unread room enters the top-N, or an existing one's unread_count grows).
    // Avoids a redundant FFI call on every sync tick. UI-thread access only;
    // reset to 0 on account switch so the incoming account re-fires.
    std::size_t unread_prefetch_fingerprint_ = 0;
    std::size_t bridge_check_fingerprint_ = 0;
    // Accounts whose room list has reached RoomListState::Running this sync
    // session, i.e. delivered its first sync response. Background warming
    // (bridge check, inactive-room backfill, unread prefetch) waits for the
    // active account to be in here, so it does not start before there is a
    // room list to work on. Cleared on RoomListState::Init (sync restart).
    std::unordered_set<std::string> room_list_running_accounts_;
    bool warmup_allowed_() const
    {
        return active_account_ && room_list_running_accounts_.contains(active_account_->user_id);
    }
    void handle_room_list_running_ui_();
    void start_background_warming_();
    void start_bridge_check_();
    // Max unread rooms to one-shot prefetch per reconcile; the rest (lower
    // last_activity_ts) are dropped — this resize *is* the LRU eviction.
    static constexpr std::size_t kUnreadPrefetchCap = 100;
    // The current user-mode needle (query with the leading '@' stripped), so an
    // async profile-resolve can re-emit results against the latest query.
    std::string last_user_query_;
    // Monotonic query generation; bumped on every user-mode query change so a
    // late profile-resolve from a superseded keystroke is dropped. Read from
    // worker threads, written on the UI thread → atomic.
    std::atomic<std::uint64_t> user_resolve_gen_{0};
    // Skip member enumeration for rooms larger than this when building the
    // roster, to keep the one-off build cheap (live-resolve still covers them).
    static constexpr std::size_t kRosterMaxRoomMembers = 512;
    // Emit partial roster results to the switcher after every N rooms scanned,
    // so a long build shows incremental progress instead of nothing-then-all.
    static constexpr std::size_t kRosterEmitBatchRooms = 8;
    // Per-build cancellation token, owned by both the shell and the worker
    // (shared_ptr so it outlives a shell teardown). Flipped to true on account
    // switch / roster invalidation / shell destruction so the worker loop bails
    // between rooms instead of finishing a full sweep (which would block the
    // destructor's thread-pool join). A new build installs a fresh token.
    std::shared_ptr<std::atomic<bool>> roster_build_cancel_;

    // ── MSC4278 media-preview gating ──────────────────────────────────────────
    // Per-room media_previews override + join_rule, keyed by room_id. Populated
    // by ensure_room_preview_override_ (async) on room switch. Absent → use the
    // global Settings value with an unknown (public-treated) join rule.
    std::unordered_map<std::string, tesseract::MediaPreviewOverride> room_preview_overrides_;
    // Set by an account switch until the incoming account's media-preview
    // config has been read: nothing of others' is shown under the old one.
    // Replies to requests older than the switch are dropped.
    bool media_preview_config_pending_ = false;
    std::uint64_t media_preview_min_request_ = 0;
    std::unordered_set<std::string> room_preview_override_in_flight_;
    // request_id → room_id for in-flight room_media_preview_override_async calls.
    std::unordered_map<std::uint64_t, std::string> pending_preview_overrides_;
    // request_id → room_id for in-flight fetch_room_security_state_async calls
    // (Security & Privacy tab: encryption/join_rule/guest_access/history_
    // visibility are either never delivered via sync at all, or subject to
    // room_list_fingerprint staleness — see handle_room_security_state_ready_ui_).
    std::unordered_map<std::uint64_t, std::string> pending_security_state_requests_;
    // request_id → UserProfilePanel* for in-flight get_extended_profile_async
    // (user panel case). Absence = own-profile fetch.
    struct PendingPanelProfile
    {
        views::UserProfilePanel* panel = nullptr;
        std::string user_id; // the panel may show someone else by the reply
    };
    std::unordered_map<std::uint64_t, PendingPanelProfile> pending_user_profiles_;
    // Requests for your own extended profile.
    std::unordered_set<std::uint64_t> own_profile_requests_;
    // request_id → {panel, user} for in-flight get_mutual_rooms_async (MSC2666).
    struct MutualRoomsRequest
    {
        views::UserProfilePanel* panel = nullptr;
        std::string user_id;
        std::weak_ptr<AccountSession> session;
    };
    std::unordered_map<std::uint64_t, MutualRoomsRequest> pending_mutual_rooms_;
    // Paging state per panel: the user whose rooms it lists, the token for the
    // next page (empty when none) and whether a page is already in flight.
    struct MutualRoomsPaging
    {
        std::string user_id;
        std::string next_batch;
        bool in_flight = false;
    };
    std::unordered_map<views::UserProfilePanel*, MutualRoomsPaging> mutual_rooms_paging_;
    // request_id → {mxid, gen} for in-flight resolve_user_profile_async.
    std::unordered_map<std::uint64_t, std::pair<std::string, std::uint64_t>>
        pending_resolve_requests_;
    // Same, for InviteDialog lookups (resolve_invite_user_). gen is 0 for
    // committed (never-superseded) lookups, else invite_resolve_gen_ at the
    // time of the debounced request.
    std::unordered_map<std::uint64_t, std::pair<std::string, std::uint64_t>>
        pending_invite_resolves_;
    // mxids with a committed (non-debounced) lookup in flight — dedups the
    // dialog re-asking on every reconcile.
    std::unordered_set<std::string> invite_resolves_inflight_;
    // Bumped per debounced InviteDialog lookup so only the latest keystroke's
    // lookup fires. Read from worker threads → atomic.
    std::atomic<std::uint64_t> invite_resolve_gen_{0};
    // Event IDs the user explicitly revealed (click-to-load), bypassing the
    // preview gate for that one item. Cleared on logout / account switch.
    std::unordered_set<std::string> revealed_events_;

    // ── URL preview cache ─────────────────────────────────────────────────────
    // Cleared on account switch (switch_active_account_impl_), logout
    // (logout_active_account_impl_), and explicit "Clear Cache"
    // (clear_all_caches_) — otherwise keyed by URL rather than room/account,
    // so nothing else would ever prune these and they'd grow for the life of
    // the process.
    std::unordered_map<std::string, tesseract::Client::UrlPreview> url_previews_;
    std::unordered_set<std::string> url_preview_in_flight_;

    // Decoded UrlPreviewData (title/description/image source + dims) cached for
    // every URL the SDK has resolved via the homeserver preview endpoint.
    // (MSC4095 bundled previews are carried on the row itself, not here.)
    // Populated by each shell's
    // on_url_preview_ready_ and looked up by RoomWindowBase::preview_lookup_
    // for both main-window and pop-out room views. Cleared at the same three
    // checkpoints as url_previews_ above.
    std::unordered_map<std::string, tesseract::views::UrlPreviewData> url_preview_data_;

    // ── BlurHash decode dedup ────────────────────────────────────────────────
    // Cleared at the same three checkpoints as url_previews_ above.
    std::unordered_set<std::string> blurhash_attempted_;

    // ── Server capabilities ───────────────────────────────────────────────────
    tesseract::ServerInfo server_info_;      ///< populated after first sync
    bool server_info_fetch_started_ = false; ///< guards begin_server_info_fetch_
    /// Accounts that lost contact with their homeserver since their server info
    /// was last fetched; the next reconnect re-reads it.
    std::unordered_set<std::string> server_info_stale_accounts_;
    /// Last fetched own extended profile (MSC4133). Populated by
    /// fetch_own_extended_profile_async_() after server_info_ confirms support,
    /// and kept in sync thereafter by handle_profile_field_result_ui_ applying
    /// each successful write directly (see pending_profile_field_writes_)
    /// rather than re-fetching — a re-fetch right after a write isn't
    /// guaranteed to observe it, which was silently reverting sibling fields.
    tesseract::ExtendedProfile own_extended_profile_;
    // request_id → {key, value_json} for in-flight set_or_delete_profile_field_async
    // calls, consumed by handle_profile_field_result_ui_ to apply the write
    // straight into own_extended_profile_ on success.
    std::unordered_map<std::uint64_t, std::pair<std::string, std::string>>
        pending_profile_field_writes_;

    // ── Per-member gendered-pronoun cache (MSC4247 grammatical_gender) ───────
    // Lazily populated — only for user_ids that actually appear in one of the
    // narrow membership-narration cases that use a pronoun (see
    // MessageListView::membership_expanded_phrase's KnockRetracted case and
    // membership_summary_phrase's singleton-group case). Never a room-wide or
    // timeline-wide preload of every member's profile.
    // user_id → resolved possessive pronoun word ("her"/"its"/"their").
    std::unordered_map<std::string, std::string> member_gender_cache_;
    // Dedupes concurrent requests for the same user_id.
    std::unordered_set<std::string> member_gender_inflight_;
    // request_id → user_id for in-flight get_extended_profile_async calls
    // made on behalf of request_member_pronoun_ui_.
    std::unordered_map<std::uint64_t, std::string> pending_member_gender_requests_;

    // ── Per-sender profile timezone cache (timeline timezone difference) ─────
    // Lazily populated for senders whose name is currently on screen; entries
    // expire after an hour so a changed zone eventually shows up.
    struct MemberTz
    {
        std::string tz; // IANA name, empty = none set
        std::chrono::steady_clock::time_point fetched;
    };
    std::unordered_map<std::string, MemberTz> member_tz_cache_;
    std::unordered_set<std::string> member_tz_inflight_;
    std::unordered_map<std::uint64_t, std::string> pending_member_tz_requests_;

    // ── Sync / backup state ───────────────────────────────────────────────────
    RoomListState last_room_list_state_ = RoomListState::Init;
    BackupState last_backup_state_ = BackupState::Unknown;
    std::uint64_t last_imported_keys_ = 0;
    // The same, plus reachability and requests in flight, as each account last
    // reported it. The members above and offline_ show the active account's.
    struct AccountLink
    {
        bool offline = false;
        RoomListState room_list = RoomListState::Init;
        BackupState backup = BackupState::Unknown;
        std::uint64_t imported_keys = 0;
        std::uint32_t inflight = 0;
    };
    std::unordered_map<std::string, AccountLink> account_links_;
    // The record of the account whose event is being dispatched.
    AccountLink& event_link_()
    {
        return account_links_[!event_account_.empty() ? event_account_
                              : active_account_       ? active_account_->user_id
                                                      : my_user_id_];
    }
    // Whether a "reachable" report may have something to clear; handle_online_ui_
    // decides what, by account.
    bool event_account_offline_()
    {
        return offline_ || event_link_().offline;
    }
    // Puts an account's record on the window, when switching to it.
    void show_account_link_(const std::string& user_id);
    // Records the event account's request count; last_inflight_ is the sum.
    void note_inflight_(std::uint32_t count);
    bool sync_progress_shown_ = false;
    // The 300 ms "Syncing rooms…" wait is scheduled and not yet fired.
    bool sync_status_debounce_pending_ = false;
    bool offline_ = false;
    /// Extra in-flight HTTP request count (excludes the sync long-poll).
    std::uint32_t last_inflight_ = 0;
#ifndef NDEBUG
    /// Newline-joined list of active in-flight operation labels (debug builds
    /// only). Set by EventHandlerBase::on_inflight_changed_debug and read by
    /// on_inflight_ui_() to append to the tooltip.
    std::string last_inflight_urls_;
#endif
    /// Accumulated rotation phase [0,1) for the inflight ring animation.
    float spin_accum_phase_ = 0.0f;
    std::int64_t spin_last_tick_ms_ = 0;
    /// Generation counter for show_status_message_ auto-clear: a late-firing
    /// callback only calls on_restore_status_ui_() if the gen still matches.
    std::atomic<std::uint32_t> status_msg_gen_{0};
    // Last status-line text spoken (see show_status_message_) and when.
    std::string last_announced_status_;
    std::chrono::steady_clock::time_point last_announced_status_at_;
    /// True while a persistent (auto_clear_ms=0) status override is active.
    /// refresh_sync_status_() checks this to avoid clobbering the override.
    bool status_override_active_ = false;

    /// Set while the persistent status override has a click action — today,
    /// exactly the "export in progress" message set by
    /// ensure_history_export_controller_(). At most one persistent-status
    /// "owner" exists at a time (the single-export-at-a-time rule), so a
    /// single slot is enough; null means a status-bar click is a no-op.
    /// Each shell's native status-bar click handler calls this directly
    /// when non-null (see e.g. MainWindow.cpp's status_bar_wnd_proc).
    std::function<void()> on_persistent_status_activate_;

    // ── Encryption setup overlay ──────────────────────────────────────────────
    // True once show_encryption_setup_overlay_() has been called this session;
    // guards against raising the overlay a second time on subsequent sync ticks.
    bool encryption_setup_shown_ = false;
    // Set when the user dismisses the overlay (Skip or Done). Prevents it from
    // re-appearing if recovery_state() returns Disabled again.
    bool encryption_setup_dismissed_ = false;
    // Both of the above for the accounts not shown: {shown, dismissed}.
    std::unordered_map<std::string, std::pair<bool, bool>> encryption_setup_parked_;
    // Non-null while a fresh-login's start_sync() was deliberately withheld
    // (see FinalizeLoginResult::needs_encryption_setup) pending the user
    // resolving the encryption-setup overlay. release_pending_sync_gate_()
    // starts sync on it once the user closes the overlay (Skip/Done) or
    // hands off to SAS verification instead.
    std::shared_ptr<AccountSession> pending_sync_session_;

    // ── Cross-signing / SAS device verification ───────────────────────────────
    // The in-progress interactive verification + reminder-strip rules. Every
    // encryption interaction runs through the one dialog
    // (views::EncryptionSetupOverlay); see the "Encryption flow" helpers.
    EncryptionFlowController encryption_flow_;
    bool foreign_identity_known_true_ = false; // see foreign_identity_cached_()
    std::optional<bool> last_device_verified_; // to notice verification changes

    // ── Pagination ────────────────────────────────────────────────────────────
    struct PaginationState
    {
        bool in_flight = false;
        bool reached_start = false;
        bool fwd_in_flight = false; // forward paginate guard
        bool reached_end = false;
        bool is_focused = false;        // true = using with_focus timeline
        bool returning_to_live = false; // snap to bottom on next timeline reset
        std::string focus_event_id;     // scroll target after timeline reset
        // Set once the one-time post-subscribe initial-history fill (see
        // start_room_subscription_) has run for this room's current warm
        // subscription — regardless of whether it reached reached_start.
        // Prevents re-firing that fill on every switch back into an
        // already-subscribed room; cleared along with the rest of this
        // struct when the room ages out of the warm-LRU (prune_warm_
        // subscriptions_), so a fresh subscription gets its own fill.
        bool initial_fill_done = false;
    };
    // The active account's rooms (main window and its pop-outs). The main
    // window and the platform shells use this directly.
    std::unordered_map<std::string, PaginationState> pagination_;
    // Other accounts' pop-out rooms, by account then room: two accounts can
    // show the same room at once, and one reaching the start of its history
    // must not stop the other from loading older messages. An account switch
    // moves the outgoing account's pop-out entries here and brings the
    // incoming account's back into pagination_.
    std::unordered_map<std::string, std::unordered_map<std::string, PaginationState>>
        other_account_pagination_;
    // State for room_id as shown by account user_id (empty: the active one).
    PaginationState& pagination_for_(const std::string& user_id, const std::string& room_id)
    {
        if (user_id.empty() || (active_account_ && active_account_->user_id == user_id))
        {
            return pagination_[room_id];
        }
        return other_account_pagination_[user_id][room_id];
    }
    const PaginationState* find_pagination_(const std::string& user_id,
                                            const std::string& room_id) const
    {
        const auto* map = &pagination_;
        if (!user_id.empty() && !(active_account_ && active_account_->user_id == user_id))
        {
            auto acct = other_account_pagination_.find(user_id);
            if (acct == other_account_pagination_.end())
            {
                return nullptr;
            }
            map = &acct->second;
        }
        auto it = map->find(room_id);
        return it != map->end() ? &it->second : nullptr;
    }

    // Correlation map for in-flight async paginations.
    // request_id → room_id; cleared in handle_paginate_result_ui_.
    // true = backward paginate, false = forward paginate.
    std::unordered_map<std::uint64_t, std::pair<std::string, bool>> pending_paginates_;
    static inline std::atomic<std::uint64_t> next_paginate_id_{1};
    // For a forward pagination: how the pane that asked for it goes back to the
    // live timeline once there is nothing newer.
    std::unordered_map<std::uint64_t, std::function<void()>> paginate_live_callbacks_;

    // request_id -> the RoomPane that issued a paginate_media_view_back_async
    // request (main_room_pane_ or a pop-out's own pane_). Every RoomPane
    // shares this shell's pending_paginates_/next_paginate_id_ above (there's
    // one underlying SDK-side pagination cursor per room regardless of how
    // many UI surfaces are viewing it), but IEventHandler::
    // on_media_view_paginate_result has no per-window addressing of its own
    // — this map exists purely so handle_media_view_paginate_result_ui_ can
    // route the result back to the pane that's actually waiting on it.
    // Entries are removed both on normal resolution and on
    // RoomPane::close_room_media_view_'s cancel path.
    std::unordered_map<std::uint64_t, RoomPane*> media_view_paginate_owners_;

    // ── Async room actions ────────────────────────────────────────────────────
    // These two types are public (stateless descriptors) so tests can name them;
    // MSVC does not honor a derived-class `using` re-export of a protected nested
    // enum the way GCC/Clang do.
public:
    enum class RoomActionKind
    {
        Accept,
        Join,
        Leave,
        Create,
        Knock,
        AcceptKnock,
        LeaveSpace,
        AddSpaceChild,
        RemoveSpaceChild,
        DeclineInvite,
        BlockInvite,
        DeclineKnock,
        BanKnock
    };
    struct PendingRoomAction
    {
        std::string room_id;
        RoomActionKind kind;
        // Only populated for AddSpaceChild/RemoveSpaceChild — the space
        // being mutated (room_id above is the child room, not the space).
        std::string space_id;
        // Only populated for DeclineInvite/BlockInvite: the invite taken off
        // the list ahead of the answer, and whose list it was.
        std::optional<InviteInfo> invite{};
        std::string user_id{};
    };

protected:
    // request_id → action; cleared in handle_room_action_complete_ui_.
    std::unordered_map<std::uint64_t, PendingRoomAction> pending_room_actions_;
    static inline std::atomic<std::uint64_t> next_room_action_id_{1};

    // In-flight invite_user_async requests (the /invite command and
    // InviteDialog), keyed by the same next_room_action_id_ counter since
    // they complete through handle_room_action_complete_ui_ too. `done` is
    // null for /invite (failures go to the status line instead).
    struct PendingInvite
    {
        std::string room_id;
        std::string user_id;
        std::function<void(bool ok, const std::string& message)> done;
    };
    std::unordered_map<std::uint64_t, PendingInvite> pending_invites_;

    // In-flight kick/ban/unban/power-level requests (room info panel's member
    // context menu, Room Settings → Moderation), same request-id counter and
    // completion path as pending_invites_. Failures surface on the status
    // line; success shows up through sync as the membership event (or the
    // m.room.power_levels event for SetPowerLevel). `done` (optional) fires
    // either way, after the status message.
    enum class ModerationAction
    {
        Kick,
        Ban,
        Unban,
        SetPowerLevel
    };
    struct PendingModeration
    {
        std::string user_id;
        std::string display_name;
        ModerationAction action = ModerationAction::Kick;
        std::function<void(bool ok)> done;
    };
    std::unordered_map<std::uint64_t, PendingModeration> pending_moderations_;

    // ── Read receipts ─────────────────────────────────────────────────────────
    // room_id → last event_id for which a receipt was sent in this session.
    // Pruned alongside pagination_ in prune_warm_subscriptions_() when a room
    // ages out of the warm-subscription LRU.
    std::unordered_map<std::string, std::string> last_sent_receipt_;
    // "room_id\x1Fthread_root" → last thread-reply event_id we sent a threaded
    // (MSC3771) read receipt for. Dedups the per-viewport receipt-needed
    // callbacks fired by the open thread panel's message list.
    std::unordered_map<std::string, std::string> last_sent_thread_receipt_;
    // Deferred m.fully_read marker (the timeline's "New messages" divider),
    // keyed "user_id\x1Froom_id". Read receipts go out immediately, but the
    // marker only moves kFullyReadLingerMs after the first receipt of a
    // batch, so the divider stays visible briefly after the user has read
    // past it. Later receipts within the window just advance the target.
    struct PendingFullyRead
    {
        std::string room_id;
        std::string event_id;
        std::shared_ptr<AccountSession> sess;
    };
    std::unordered_map<std::string, PendingFullyRead> pending_fully_read_;
    static constexpr int kFullyReadLingerMs = 10000;
    static constexpr std::uint16_t kPaginationBatch = 50;
    // Larger one-time batch for the initial fill on a room's first subscribe
    // this session (see start_room_subscription_ / PaginationState::
    // initial_fill_done). Pagination is store-first (matrix-sdk only reaches
    // the network at a genuine gap), so a bigger count pulls more already-
    // cached history straight from disk — enough to fill a maximized desktop
    // window, at most one server round-trip. Scroll-up increments keep using
    // kPaginationBatch.
    static constexpr std::uint16_t kInitialFillBatch = 100;

    // Cap on how many of a room-switch's timeline-reset rows are handed to
    // MessageListView::set_messages() at once. Bigger than a realistic
    // viewport's worth of rows (kInitialFillBatch above is the store-backed
    // fill target this is measured against), so the cap is only ever hit on
    // a warm room the user previously scrolled deep into this session — the
    // excess rows are held in RoomPane::withheld_older_rows_ and drained via
    // the ordinary scroll-up pagination path (see request_pagination_back_),
    // one small batch at a time, instead of forcing tk::ListView to measure
    // the entire snapshot synchronously on first paint.
    static constexpr std::size_t kSwitchDisplayCap = 150;

    // ── Secondary (pop-out) room windows ──────────────────────────────────────
    // One window per room_id at most (raise-existing policy).
    // owned_secondary_windows_ holds lifetime; secondary_windows_ is a fast-
    // lookup index into it (raw pointers, always valid while owned_ holds them).
    std::vector<std::unique_ptr<RoomWindowBase>> owned_secondary_windows_;
    // Keyed by room id; a multimap because each signed-in account may have
    // its own pop-out for the same room. Look windows up through
    // find_secondary_(room, account) / find_event_secondary_(room) rather
    // than find(), which would return an arbitrary account's window.
    std::unordered_multimap<std::string, RoomWindowBase*> secondary_windows_;
    // Ref-count of active subscriptions per room_id across all secondary windows.
    // Keyed by subscription_key_(account, room): pop-outs of different
    // accounts subscribe the room on their own account's client.
    std::unordered_map<std::string, int> room_subscription_refs_;

    // ── Warm-subscription LRU ─────────────────────────────────────────────────
    // Rooms stay subscribed after you leave them (their SDK timeline is reused
    // on return — see ShellBase::prune_warm_subscriptions_ + the SDK's
    // subscribe_room reuse). Without a cap a long session would accumulate one
    // live timeline + sliding-sync subscription + streaming task per room ever
    // visited. visited_lru_ tracks recency (front = most recently active); rooms
    // that are the active room, an open tab, or pinned by a pop-out are always
    // kept, and at most kWarmRoomsMax *other* warm rooms are retained — older
    // ones are unsubscribed.
    static constexpr std::size_t kWarmRoomsMax = 4;
    std::vector<std::string> visited_lru_;
    // Move room_id to the front of visited_lru_ (most-recently-active).
    void touch_visited_room_(const std::string& room_id);
    // Pure selection: given the always-keep set and the warm cap, return the
    // rooms to unsubscribe and drop them from visited_lru_. Keeps protected
    // rooms regardless of position; keeps the newest `warm_cap` non-protected.
    std::vector<std::string> select_warm_evictions_(const std::unordered_set<std::string>& keep,
                                                    std::size_t warm_cap);
    // Build the keep-set (active + open tabs + pop-out-pinned) and unsubscribe
    // every room select_warm_evictions_ returns. Cheap; runs on each switch.
    void prune_warm_subscriptions_();

    // ── Idle-TTL timeline eviction ────────────────────────────────────────────
    // Orthogonal to the warm-subscription LRU above: that mechanism permanently
    // exempts the active room, every open tab, every pop-out-pinned room, and
    // every favorite from eviction, so a long session with a few tabs/favorites
    // open still accumulates unbounded live timelines. This tier evicts by
    // elapsed idle time instead of by count, and applies uniformly regardless
    // of tab/favorite/pinned status — the only exemption is genuinely being
    // on-screen right now (the active room in this window, or the room shown
    // in an open pop-out window). Reuses the same teardown primitive as the
    // warm-LRU (unsubscribe_room), so a room evicted here simply does a normal
    // cold resubscribe + initial fill next time it's actually viewed.
    static constexpr std::chrono::minutes kIdleTimelineTtl{30};
    // room_id -> steady_clock time this room was last seen on-screen. Only
    // written by sweep_idle_timelines_ itself, which stamps every currently-
    // visible room on each tick (self-refreshing) — this is what lets a room
    // that's only ever shown via a pop-out (never the main window's active
    // room) still get a real timestamp, so it starts its idle countdown from
    // the moment it's no longer visible rather than being permanently exempt.
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> room_last_active_;
    // (room_id, thread_root_event_id) -> same, for thread_timelines.
    std::map<std::pair<std::string, std::string>, std::chrono::steady_clock::time_point>
        thread_last_active_;
    // Pure selection: rooms in last_active but not in currently_visible whose
    // last-active timestamp is older than `now - ttl`.
    static std::vector<std::string> select_idle_room_evictions_(
        const std::unordered_map<std::string, std::chrono::steady_clock::time_point>& last_active,
        const std::unordered_set<std::string>& currently_visible,
        std::chrono::steady_clock::time_point now, std::chrono::minutes ttl);
    // Same shape as select_idle_room_evictions_, keyed by (room_id, thread_root).
    static std::vector<std::pair<std::string, std::string>> select_idle_thread_evictions_(
        const std::map<std::pair<std::string, std::string>, std::chrono::steady_clock::time_point>&
            last_active,
        const std::set<std::pair<std::string, std::string>>& currently_visible,
        std::chrono::steady_clock::time_point now, std::chrono::minutes ttl);
    // Builds the currently-visible room/thread sets, calls the two selection
    // functions above, unsubscribes every evicted room/thread, and erases
    // their bookkeeping state (pagination_, last_sent_receipt_,
    // room_last_active_ / thread_last_active_).
    void sweep_idle_timelines_();

    // ── Worker thread pools ───────────────────────────────────────────────────
    // Three pools with different concurrency levels:
    //   pool_     — 2 threads for &self work: image decode, disk-cache I/O, and
    //               a handful of blocking &self FFI calls (profile reads, config
    //               reads). The high-volume media downloads (avatars, thumbnails,
    //               full images, stickers/emoji picker images, tiles, URL previews,
    //               voice) run as non-blocking tokio tasks via fetch_media_async
    //               and complete on the on_media_ready callback — they never pin
    //               a pool thread. These hold no C++ mutex; both can run in
    //               parallel.
    //   mut_pool_ — 1 thread for &mut FFI (subscribe_room, send_*, etc.).
    //               Serialised by design so ffi_mu is never contended.
    //   media_prefetch_pool_ — 2 threads, exclusively for the pre-paint
    //               disk-cache prefetch's own disk-read+decode tasks
    //               (run_media_prefetch_impl_). Kept separate from pool_ so a
    //               scroll-triggered burst of prefetch tasks — reading bytes
    //               already on disk, near-instant — never sits queued behind
    //               a slow network-bound media fetch or other run_async_ work
    //               on pool_'s single shared FIFO queue.
    using WorkerPool = tesseract::WorkerPool;
    // std::thread::hardware_concurrency() can report 0 (some sandboxes/
    // platforms don't know); clamp into [2, 8] so a many-core machine
    // doesn't over-thread this light, bursty decode/IO work, and a
    // concurrency-unreported machine still gets more than the old fixed 2.
    // This upper bound is a starting guess, not a profiled number.
    static int pool_thread_count();
    // Declared before the pools so it outlives their worker threads (joined in
    // ~WorkerPool) — labeled tasks hold Scopes into it.
    ActivityRegistry activity_;
    WorkerPool pool_{pool_thread_count()};
    WorkerPool mut_pool_{1};
    WorkerPool media_prefetch_pool_{2};

    // Ordered per-room text sends with an optional read-pool "prepare" step
    // (bundled URL previews), and the per-room busy state behind the send
    // button's spinner. Declared after the pools so it is destroyed first;
    // its worker closures only use copies plus liveness-guarded UI posts.
    SendPipeline send_pipeline_{SendPipeline::Hooks{
        [this](std::function<void()> fn)
        {
            run_async_("send/prepare", std::move(fn));
        },
        [this](std::function<void()> fn)
        {
            run_async_mut_(std::move(fn));
        },
        [this](std::function<void()> fn)
        {
            post_to_ui_alive_(std::move(fn));
        },
        [this](int ms, std::function<void()> fn)
        {
            post_to_ui_after_(ms, guarded(std::move(fn)));
        },
        [this](const std::string&, bool)
        {
            refresh_send_busy_ui_();
        },
    }};

    // MediaKind and MediaPrefetchKey are public (stateless descriptors) so
    // views/*.h's collect_prefetchable_media_keys() methods — implemented
    // outside ShellBase — can name them, mirroring the existing public
    // RoomActionKind/PendingRoomAction precedent above. Both are actually
    // defined in tk/media_kind.h (aliased here), not nested directly in
    // ShellBase, because ShellBase.h includes views/*.h fully — a nested
    // definition here would make it impossible for views/*.h to name the
    // type without a views/ -> app/ include cycle.
public:
    // ── Media kind tag ────────────────────────────────────────────────────────
    using MediaKind = tk::MediaKind;

    using DecodedImage = tesseract::DecodedImage;

    using MediaPrefetchKey = tk::MediaPrefetchKey;

protected:
    using MediaFetchSpec = tesseract::MediaFetchSpec;

    // Run the shared disk-load → UI hop → hit-deliver / miss-fetch → persist →
    // deliver state machine described by `spec`. Preserves the Phase-1
    // alive_-token UI-thread guarding (all continuations route through
    // post_to_ui_alive_). The caller must have already done the in-memory cache
    // check and inserted its in-flight key.
    void run_media_fetch_(MediaFetchSpec spec);

    // ── Pre-paint disk-cache media prefetch ───────────────────────────────────
    // Warms the in-memory decoded caches from the local disk cache only
    // (never the SDK/network — see load_media_bytes_) for whatever media the
    // currently-visible views are about to paint, immediately before that
    // paint runs. Wired as tk::Host's pre-paint hook (see
    // set_pre_paint_hook()) in wire_main_surface_. Best effort:
    // time/count-budgeted, never gates paint; anything not resolved in time
    // falls through to the existing lazy-fetch-at-paint-time path unchanged
    // (worst case == today's behavior).
    //
    // Scope note: only MediaKind::MediaImage/MediaThumbnail/Sticker/
    // Reaction/RoomAvatar/UserAvatar are actually decoded here — these are
    // the kinds whose decode can go through the thread-safe decode_image_()
    // virtual with a uniform (kind → max_w/max_h) mapping (see
    // media_prefetch_decode_clamp_ in ShellBase.cpp) — RoomAvatar/
    // UserAvatar's own production fetch path (ensure_room_avatar_/
    // ensure_user_avatar_) actually decodes via inline, per-platform
    // QImageReader-style code instead, but that code is functionally
    // equivalent to decode_image_(bytes, kAvatarCacheSize, kAvatarCacheSize)
    // — same clamp, same fixed (unscaled) size, still-image only (see
    // store_decoded_media_'s is_avatar branch, which deliberately ignores
    // any animated frames decode_image_ might report for an avatar mxc, to
    // match that existing behavior exactly). MediaKind::Tile decodes inline
    // per platform with no equivalent shared primitive and is filtered out
    // before dispatch, same as an unresolvable key — it keeps today's
    // lazy-fetch behavior unchanged until a follow-up extracts its decode
    // path too.

    using MediaPrefetchBatch = tesseract::MediaPrefetchBatch;

    static constexpr std::chrono::microseconds kMediaPrefetchBudget{2000};
    // Max decode tasks dispatched per frame. Bounds pool_ contention / (on
    // GTK4) concurrent glycin-subprocess load — NOT UI-thread stall time,
    // which the deadline in run_media_prefetch_impl_ already bounds
    // unconditionally regardless of this value (see its doc comment).
    int media_prefetch_max_items_ = 12;

    // Gathers visible-media keys from every mounted, visible media view
    // (guarded by tk::Widget::visible_in_tree()) and hands them to
    // run_media_prefetch_impl_. This is the tk::Host pre-paint hook body.
    void run_media_prefetch_();

    // Testable core: filters `keys` (drops "thumb::"-prefixed sentinels —
    // the client-generated video-thumbnail placeholder key, see
    // wire_main_app_widget_'s image_provider_ — the unsupported Tile kind —
    // see scope note above — and keys already present in the relevant
    // decoded cache), caps the remainder at `max_items`, dispatches one
    // pool_ task per remaining key (disk read + decode, both off the UI
    // thread), then blocks the calling thread on a per-batch condition
    // variable until either every dispatched task has completed or
    // `deadline` passes — whichever comes first. Never touches the
    // SDK/network (only load_media_bytes_(), which is disk-only). Tasks
    // still running when the deadline passes are left alone; they complete
    // later via MediaPrefetchBatch's straggler path, same effect as today's
    // lazy-fetch completion.
    //
    // Each dispatched key is inserted into media_prefetch_in_flight_ (its
    // OWN single-flight set, not media_fetches_in_flight_ — see that field's
    // comment) and erased once its task completes (success or failure,
    // within budget or as a straggler), so the same key isn't redispatched
    // on every subsequent paint pass while its disk task is still running.
    // Keys already in media_fetches_in_flight_ (the lazy/network path is
    // fetching them) are skipped outright: the network fetch will populate
    // the cache and end the redispatch loop on its own, and racing it with
    // duplicate disk-only tasks just starves its decode step on the shared
    // pool_.
    void run_media_prefetch_impl_(const std::vector<MediaPrefetchKey>& keys,
                                  std::chrono::steady_clock::time_point deadline, int max_items);

    // Shared, platform-agnostic store step for the kinds
    // run_media_prefetch_impl_ handles (see scope note above) — picks
    // thumbnail_cache_/image_cache_/anim_cache_ per `kind` and inserts
    // `decoded`, starting the shell's animation tick if an animated entry
    // was stored (never for RoomAvatar/UserAvatar — see its own doc
    // comment). UI-thread only (touches AccountManager's caches the same
    // way on_media_bytes_ready_'s post-decode store does). Returns true iff
    // `cache_key` now has a decoded entry (freshly stored, or already
    // present); false only on a genuine decode failure.
    bool store_decoded_media_(const tk::CacheKey& cache_key, MediaKind kind,
                              DecodedImage&& decoded);

    // (max_w, max_h) decode clamp for the kinds run_media_prefetch_impl_
    // handles — mirrors on_media_bytes_ready_'s MediaImage/
    // MediaThumbnail/Sticker/Reaction branch (which already draws these
    // sizes from the same shared tesseract::visual constants) and the
    // avatar branch's fixed kAvatarCacheSize clamp.
    static std::pair<int, int> media_prefetch_decode_clamp_(MediaKind kind);

    // Decode clamp for bytes delivered to on_media_bytes_ready_ under
    // `cache_key`: a picker-sticker key carries its own size, every other key
    // falls back to media_prefetch_decode_clamp_(kind). The shells use this.
    static std::pair<int, int> media_decode_clamp_(MediaKind kind, const tk::CacheKey& cache_key);

    // Only these kinds decode via the thread-safe decode_image_() virtual
    // with a uniform size clamp — see the scope note above
    // run_media_prefetch_impl_.
    static bool media_prefetch_supports_kind_(MediaKind kind);

    // ── Theme ─────────────────────────────────────────────────────────────────

    // Returns the OS-preferred color scheme. Default: Light.
    // Each platform shell overrides with its native API.
    virtual tk::ThemeMode os_color_scheme_() const
    {
        return tk::ThemeMode::Light;
    }

    // Returns the OS accent colour, or nullopt when this platform/desktop
    // exposes none (AccentTheme::System then renders identically to Blue).
    // Each platform shell overrides with its native API. Called on the UI
    // thread from apply_current_theme_() only.
    virtual std::optional<tk::Color> os_accent_color_() const
    {
        return std::nullopt;
    }

    // Returns the OS High Contrast colours while that mode is on, else
    // nullopt. When set, apply_current_theme_() uses them instead of the
    // theme and accent settings. Called on the UI thread only.
    virtual std::optional<tk::HighContrastColors> os_high_contrast_() const
    {
        return std::nullopt;
    }

    // Apply a theme to the whole window: the OS chrome (apply_native_theme_),
    // every surface (the shell's own through for_each_shell_surface_, and the
    // settings, login, composer-popup, pop-out and call windows owned here),
    // then what depends on the result (after_theme_applied_). UI thread only.
    virtual void apply_theme_ui_(const tk::Theme& t);
    // OS window chrome that follows the theme (dark title bar, link colour).
    // Runs before the surfaces. Default: nothing.
    virtual void apply_native_theme_(const tk::Theme&)
    {
    }
    // Calls `fn` for each surface the shell owns itself (branding, main,
    // account picker). Default: none.
    virtual void for_each_shell_surface_(const std::function<void(tk::SurfaceBase&)>&)
    {
    }
    // What needs the surfaces themed first (status-bar palette and glyph, the
    // OS appearance). Default: nothing.
    virtual void after_theme_applied_(const tk::Theme&)
    {
    }

    // Called by apply_fonts_() after the toolkit has been told about
    // the new fonts and every RootWidget re-measured. A shell overrides this
    // only to refresh native, non-tk state that cached the old fonts (Win32's
    // GDI HFONTs for its status bar and child controls).
    virtual void apply_fonts_ui_()
    {
    }

    // Re-theme every open pop-out room window. apply_theme_ui_() calls this so
    // secondary windows follow the theme setting.
    void apply_theme_to_secondary_windows_(const tk::Theme& t);

    // The theme last resolved by apply_current_theme_(). Lets surfaces
    // created lazily (e.g. a pop-out room window opened while in dark mode,
    // with no subsequent theme change) start out correctly themed.
    tk::Theme current_theme_ = tk::Theme::light();

    // Last OS accent resolved by apply_current_theme_(); lets
    // on_system_accent_changed_() ignore spurious OS notifications that
    // didn't actually change the reported colour.
    std::optional<tk::Color> last_system_accent_;

    // ── Display scale ────────────────────────────────────────────────────────

    // The main window's device-pixel scale, last pushed by
    // set_current_scale_() — used to size thumbnail requests (see
    // ensure_room_avatar_/ensure_user_avatar_/ensure_media_thumbnail_) so
    // they stay sharp on HiDPI displays. Tracks the main window's scale
    // specifically; popout RoomWindow/CallWindow content can legitimately
    // sit on a different-scale monitor (same per-window-scale precedent as
    // tk::Widget::apply_scale_change — see MainWindow.cpp's WM_DPICHANGED
    // handler), so this is deliberately not popout-aware.
    float current_scale_ = 1.0f;

    // Called by each shell once at startup (with a freshly-queried native
    // scale) and again from the main surface's set_on_scale_changed()
    // callback whenever the display's scale changes live.
    void set_current_scale_(float scale);

    // Microphone capture backend. Null when unavailable or unsupported on the
    // current platform. Initialised by wire_room_view_services_().
    std::unique_ptr<tk::AudioCapture> capture_;

    // Wire voice-capture callbacks onto rv.
    void wire_voice_capture_(views::RoomView* rv, std::function<void()> request_repaint,
                             std::function<std::string()> get_room_id,
                             std::function<void()> clear_text_fn);

    // Core handler: fast path (existing DM), in-flight dedup, loading state,
    // async get_or_create_dm, navigate on success. Always called on UI thread.
    void handle_open_dm_(const std::string& user_id, const std::string& reason = "");

    // ── Quick-switcher user mode helpers (all UI-thread unless noted) ──────────
    // Handle a user-mode query ('@'-prefixed): ensure the roster is built, emit
    // local matches now, and live-resolve a fully-typed unseen mxid (debounced).
    void handle_user_query_(const std::string& query);
    // Build the known-users roster (DM partners + room members) on a worker
    // thread, then swap it in and re-emit results. No-op if already building.
    void build_known_users_roster_();
    // Filter known_users_ by `needle` (matches display name + mxid, case-
    // insensitive substring; empty needle = all), sorted and capped for display.
    std::vector<views::QuickSwitcher::UserEntry>
    filter_known_users_(const std::string& needle) const;
    // Push the current filtered roster into the switcher (no-op if not mounted).
    void emit_user_results_();
    // Insert a live-resolved profile into the roster, then re-emit results.
    void merge_resolved_user_(const tesseract::UserProfile& p);
    // Merge one entry into known_users_, keeping the first non-empty name/avatar.
    void merge_roster_entry_(const std::string& id, std::string display_name,
                             const std::string& avatar_url);
    // Drop the cached roster (account switch / room-set change). Bumps the
    // resolve generation so in-flight resolves are discarded.
    void invalidate_known_users_();

    // ── Invite dialog support (UI thread) ─────────────────────────────────
    // Start building the known-users roster if it isn't built/building.
    void ensure_known_users_roster_();
    // Look up an mxid for InviteDialog; the outcome is broadcast to every
    // open InviteDialog via set_resolved_user(). `debounce` coalesces the
    // keystrokes of a still-being-typed mxid (only the latest fires).
    void resolve_invite_user_(const std::string& user_id, bool debounce,
                              const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    // Run fn on the InviteDialog of the main room view and of every pop-out.
    void for_each_invite_dialog_(const std::function<void(views::InviteDialog&)>& fn);
    // Invite each of user_ids to room_id; per_user fires on the UI thread
    // once per user with that invite's outcome.
    void invite_users_(
        const std::string& room_id, const std::vector<std::string>& user_ids,
        std::function<void(const std::string& user_id, bool ok, const std::string& message)>
            per_user,
        const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // ── GNOME Shell / KRunner search-provider registration ─────────────────
    // Registers this shell's rooms/known_users providers + activation
    // callbacks into account_manager_.search_backend() so the Linux D-Bus
    // adapters (GtkSearchProviderGtk, QtKRunnerPlugin — see SearchBackend.h)
    // can query/activate across every open window. Called once from
    // wire_main_app_widget_; unregistered in the destructor.
    void register_search_backend_();
    std::optional<SearchBackend::Handle> search_backend_handle_;

    // Platform screen-lock probe for the notification-image privacy gate.
    // Defaults to the fail-safe Null impl until the concrete shell installs
    // a real one via set_screen_lock_().
    std::unique_ptr<IScreenLock> screen_lock_ = std::make_unique<NullScreenLock>();

    // ── Low power mode ────────────────────────────────────────────────────
    // Platform battery / energy-saver probe. Defaults to the Null impl (both
    // signals false → Auto behaves as "not low power") until the concrete
    // shell installs a real one via set_power_monitor_().
    std::unique_ptr<IPowerMonitor> power_monitor_ = std::make_unique<NullPowerMonitor>();
    // Resolves Settings::low_power_pref + the two monitor signals into the
    // effective "low power mode is active" boolean, with debounce. Must exist
    // from startup so a persisted `On` takes effect on the first sync.
    PowerPolicy power_policy_;
    // Mirrors the window-active bit PresenceTracker also tracks; needed here
    // because resolve_presence_polling_() folds it together with low-power.
    bool last_window_active_ = true;

    // Install the platform power monitor (called once by the concrete shell
    // at startup, mirroring set_screen_lock_()). Wires its change callback and
    // seeds the policy with the current signals.
    void set_power_monitor_(std::unique_ptr<IPowerMonitor> pm);

    bool low_power_active() const
    {
        return power_policy_.active();
    }

    // Whether this machine has a battery — gates whether the Low Power Mode
    // setting is shown at all. False on a desktop / mini PC.
    bool low_power_available() const
    {
        return power_monitor_ && power_monitor_->has_battery();
    }

    // Read power_monitor_ and feed power_policy_; schedule a one-shot tick when
    // a debounce is armed so the flip doesn't wait for the 30 s presence tick.
    void refresh_low_power_signals_();

    // Settings → General → "Low power mode": hand the stored pref to
    // power_policy_ (which applies On/Off immediately).
    void apply_low_power_preference_();

    // power_policy_.on_mode_change target: start / stop the suspendable work
    // across every account.
    void apply_low_power_mode_(bool active);

    // Per-account apply on login: if low power is already active, tell the new
    // account's client to enter it. Mirrors apply_membership_events_pref_.
    void apply_low_power_pref_(tesseract::Client& client);

    // Sole writer of the SDK's DM-presence-poll switch. Folds together the
    // send_presence user setting, window-active state and low-power mode, and
    // asks for an immediate poll while polling is on (the SDK skips it when
    // the last poll is recent).
    void resolve_presence_polling_();

    // True while presence is being polled: the user allows presence, the
    // window is on-screen and low power mode is off. (Showing it only needs
    // the send_presence setting.)
    bool presence_polling_wanted_() const;

    // Re-evaluate the DM presence subtitle of the main pane and every pop-out.
    void refresh_presence_subtitles_();

    // What resolve_presence_polling_() last applied, so the presence line is
    // only refreshed when polling actually turns on or off.
    std::optional<bool> presence_applied_want_;

    // Each shell overrides to show / hide its subtle status-bar indicator;
    // default no-op covers headless / test builds.
    virtual void on_low_power_mode_ui_(bool /*active*/)
    {
    }

    // Sum Image::memory_bytes() over a CacheKey -> unique_ptr<Image> map.
    template <class Map>
    static std::uint64_t sum_image_map_bytes_(const Map& m)
    {
        std::uint64_t total = 0;
        for (const auto& kv : m)
        {
            if (kv.second)
            {
                total += kv.second->memory_bytes();
            }
        }
        return total;
    }

    // Resolve the current ThemePreference to a concrete ThemeMode (calling
    // os_color_scheme_() for System), then call apply_theme_ui_.
    void apply_current_theme_();

    // Re-read the OS accent and re-apply the theme if it actually changed.
    // Platform shells call this from their OS accent-change notification
    // (Win32 WM_DWMCOLORIZATIONCOLORCHANGED/ImmersiveColorSet, Qt6/GTK4
    // portal SettingChanged, macOS NSSystemColorsDidChangeNotification).
    // No-ops unless AccentTheme::System is the active accent selection.
    void on_system_accent_changed_();

    // ── Abstract platform hooks ───────────────────────────────────────────────

    // Returns true if the platform modifier key for "open in new window" is held.
    // Qt6 = Ctrl, GTK4 = Ctrl, Win32 = Ctrl, macOS = Command (⌘).
    virtual bool is_ctrl_held_() const = 0;

    // Switch the active account to `user_id`: runs switch_active_account_impl_,
    // then refresh_account_ui_after_switch_ if it changed anything. Virtual
    // only so test doubles can stub it.
    virtual void switch_active_account_(const std::string& user_id);

    // Platform-agnostic account-switch bookkeeping behind
    // switch_active_account_().
    bool switch_active_account_impl_(const std::string& user_id);

    // Start the "add another account" flow: remember the active account to
    // return to on cancel, give the login view a fresh pending client, and show
    // it (show_login_ui_). UI-thread only.
    void begin_add_account();

    // The login view finished: finalise the new account, then (success) switch to
    // it, show the main content and start the platform services; (duplicate)
    // say so and return to the account the flow started from; (failure) say so
    // and re-arm the login view with a fresh client. UI-thread only.
    void on_login_succeeded_();
    // The user cancelled the login view: return to the account the add-account
    // flow started from, or re-arm the sign-in screen when there is none.
    void on_login_cancelled_();
    // A finished sign-in is being added: too late for Cancel.
    bool login_finalizing_ = false;

    // Show the login view in `mode`: create it if needed, bind it to
    // pending_login_client_, reset it and put its page on screen
    // (show_login_page_ui_).
    virtual void show_login_ui_(views::LoginView::Mode mode);
    // The login view holds a raw alias to pending_login_client_; clear it before
    // the client is moved out.
    virtual void detach_login_view_client_ui_()
    {
        if (login_view_)
        {
            login_view_->set_client(nullptr);
        }
    }

    // Destroys this window's tray icon once another window takes over; true
    // when it had one.
    virtual bool release_tray_icon_()
    {
        return false;
    }

    // The login page. Its surface is owned here and created on first use
    // through create_login_surface_ui_(); login_view_ is its widget tree and is
    // null while the page does not exist.
    std::unique_ptr<tk::SurfaceBase> login_surface_;
    views::LoginView* login_view_ = nullptr;
    // Surfaces replaced before their deferred teardown ran; destroyed with the
    // next teardown or at shutdown.
    std::vector<std::unique_ptr<tk::SurfaceBase>> retired_login_surfaces_;
    // The login view's post-to-UI relays reach their surface's host through
    // these; emptied (set to null) before the surfaces are freed.
    std::vector<std::shared_ptr<std::atomic<tk::Host*>>> login_host_gates_;
    // Create the login page's surface, parent it in the window and leave it
    // hidden. Default: none (test shells).
    virtual std::unique_ptr<tk::SurfaceBase> create_login_surface_ui_()
    {
        return nullptr;
    }
    // Take the page out of the window just before its surface is destroyed.
    virtual void unmount_login_surface_ui_()
    {
    }
    // Make the login page the visible content. Default: nothing.
    virtual void show_login_page_ui_()
    {
    }
    // Open the sign-in URL in the system browser; false when that failed (the
    // login view then shows the URL). Default: Client::open_in_browser.
    virtual bool open_login_url_ui_(const std::string& url);
    // macOS: sign in through the system web-auth sheet instead of a loopback listener.
    virtual bool web_auth_session_available_ui_() const
    {
        return false;
    }
    virtual std::function<void()> start_web_auth_session_ui_(const std::string& auth_url,
                                                             const std::string& callback_scheme,
                                                             views::WebAuthDone done)
    {
        (void)auth_url;
        (void)callback_scheme;
        (void)done;
        return {};
    }
    // Open `url` through open_login_url_ui_(); when that fails, show the URL
    // in the login view so the user can open it by hand.
    void open_login_url_or_show_(views::LoginView& view, const std::string& url);
    void ensure_login_view_();
    // Destroy the login page one tick from now (the view may be tearing itself
    // down from inside one of its own callbacks), and not before the worker
    // pools are idle: their discovery tasks hold the view by raw pointer.
    void teardown_login_view_();
    // One attempt of teardown_login_view_()'s deferred destroy; schedules
    // another when the pools are still busy.
    void destroy_login_page_when_idle_(tk::SurfaceBase* doomed, views::LoginView* view,
                                       int delay_ms);
    // Free every login surface and close their post-to-UI gates.
    void destroy_login_surfaces_();
    // Destroy the login page now. For the shell's destructor, before its own
    // surfaces and windows go.
    void release_login_surface_();
    // Pushes a display-scale change into the login page's surface (the Win32
    // and macOS shells push it per surface; Qt and GTK surfaces track their own).
    void apply_scale_to_login_surface_(float scale);
    // The startup restore found no usable account: show the sign-in screen,
    // with the reason when a restore failed (`retry` runs the startup again).
    void show_login_after_restore_(const RestoreResult& restore, std::function<void()> retry);
    // Make the main content (room list and timeline) the visible page and tear
    // down the login view. Default no-op.
    virtual void show_main_content_()
    {
    }
    // Start what a signed-in window runs once: tray icon, search integration,
    // now-playing, notification authorisation. Each start is a no-op when
    // already running. Default no-op.
    virtual void start_platform_services_ui_()
    {
    }

    // Shared post-switch refresh, run by switch_active_account_ after
    // switch_active_account_impl_ has updated all shared state: user strip, room
    // list, tab session, account picker, then start_platform_services_ui_ (the
    // shells' hook). Virtual only so test doubles can stub it.
    virtual void refresh_account_ui_after_switch_();
    // After the accounts are restored or a window starts on an existing account:
    // make `uid` the active account (refreshing the UI, showing the main content
    // and starting the platform services) and create the account's controllers.
    void finish_login_ui_(const std::string& uid);
    // Switch to `uid`, create its controllers and show the main content unless
    // the switch already did. True when the switch also started the platform
    // services.
    bool switch_and_show_main_(const std::string& uid);
    // Settings belongs to the page being replaced: close it if it is open.
    void close_settings_if_open_();
    // Set by refresh_account_ui_after_switch_() when it showed the main content.
    bool main_shown_by_switch_ = false;
    // Empty the timeline and the room view's current room.
    void clear_messages_();

    // Spawn a new main window pre-assigned to `account`. Called by
    // on_account_picker_select_ on Ctrl+click when no dedicated window exists
    // for the uid yet. Each shell creates its native window, calls
    // set_initial_account, then hand_account_to_spawned_window_() (shared) to take
    // ownership of the account, and shows it.
    virtual void spawn_main_window_(std::shared_ptr<tesseract::AccountSession> account) = 0;

    // Shared spawn wiring: hand ownership of `session`'s account to a freshly
    // constructed window `win` (whose set_initial_account() has already run, but
    // whose deferred doLogin() has NOT).
    void hand_account_to_spawned_window_(ShellBase* win,
                                         const std::shared_ptr<tesseract::AccountSession>& session);

    // Copy this window's cached rooms/invites for `uid` into `*this` from `src`.
    // Used to seed a newly-spawned window for instant paint.
    void seed_account_caches_from_(ShellBase* src, const std::string& uid);

    // Register / release this window as the dedicated owner of its active account
    // so the account picker raises this window instead of switching in place.
    // release_ also re-points the mapping to another live window still showing the
    // account, if any.
    void claim_dedicated_for_active_();
    void release_dedicated_for_active_();
    // Drops this window's dedicated mapping for `uid` (any account, not only the
    // active one), handing it to another live window showing that account.
    void release_dedicated_(const std::string& uid);

    // The other window that holds `uid`: its dedicated window, else one showing
    // it, else one with pop-outs of it (taking the account would starve them).
    // nullptr when no other window holds it; a bridge pointing elsewhere does
    // not count, so this window may take such an account.
    ShellBase* account_owner_window_(const std::string& uid) const;
    // True when another window than this one holds `uid`.
    bool account_owned_elsewhere_(const std::string& uid) const;
    // When another window holds `uid`: raises it, opens `room_id` there (and the
    // thread of `event_id`, if any) when it shows the account, and returns true.
    // False when no other window holds it, so the caller may switch and open it.
    bool open_room_in_holder_window_(const std::string& uid, const std::string& room_id,
                                     const std::string& event_id = {});
    // Consumes add_account_return_uid_: that account, or null when none was
    // recorded, it was removed, or another window holds it.
    std::shared_ptr<tesseract::AccountSession> take_add_account_return_();
    // First account no other window holds, or null. The sign-out survivor.
    std::shared_ptr<tesseract::AccountSession> pick_unowned_survivor_() const;

    // Called from each shell's window-close handler before teardown. Hands every
    // event bridge that targets this window (active or not) to the primary window
    // (so SDK callbacks keep reaching a live window), releases this window's
    // dedicated mappings, and releases tray ownership.
    void on_window_closing_();
    // The account hand-over part of on_window_closing_(). Calls no virtuals, so
    // ~ShellBase runs it for a window destroyed without a close event.
    // Called by a closing window before it drains its pools. The accounts'
    // sync is shared, so it stops only when no other window remains or the app
    // is quitting; then every
    // account is signalled before any is stopped, or a stop would wait for
    // requests nothing has cancelled. Returns whether it stopped them.
    bool stop_shared_sync_on_close_();
    void hand_over_accounts_();
    bool window_closing_handled_ = false;
    // True while any account's event bridge still targets this window, i.e. SDK
    // callbacks can still reach it. A window being destroyed may only be freed
    // when this is false (on_window_closing_ finds no heir for the last window).
    bool is_account_bridge_target_() const;

    // Re-point an account's sole event bridge at `win`. The bridge is stored
    // type-erased as IEventHandler* but is always an EventHandlerBase, so the
    // downcast is safe. Static so close/spawn paths share one definition.
    static void rebind_account_bridge_(tesseract::AccountSession& session, ShellBase* win);

    // True for windows spawned via spawn_main_window_ (pinned to one account,
    // cannot switch the active account in place). The startup window is false.
    bool is_pinned_window_ = false;
    void mark_pinned_window_()
    {
        is_pinned_window_ = true;
    }
    bool is_pinned_window() const
    {
        return is_pinned_window_;
    }

    // ── Open-window persistence ──────────────────────────────────────────────
    // Every open main window has an entry in Settings::open_windows (account +
    // geometry), keyed by this id. 0 = not registered yet.
    int window_id_ = 0;

    // Id the next spawned window adopts (a saved entry being reopened); 0 makes
    // hand_account_to_spawned_window_ append a fresh entry.
    int spawn_entry_id_ = 0;

    // Startup window only: takes the first saved entry (creating one from the
    // legacy main-window geometry if the list is empty), then reopens a window
    // for each remaining entry whose account is restored and not already shown.
    // One-shot: runs when the startup window first shows its account.
    void restore_open_windows_();
    bool open_windows_restored_ = false;

    // The account a saved first entry names, if it is restored; picks the
    // startup window's account ahead of the session index's hint.
    std::string saved_startup_account_() const;

    // Where this window's size and position are saved. Shells call this from
    // their resize/move handlers instead of writing the setting directly.
    void save_window_geometry_(int x, int y, int w, int h, int dpi = 0);

    // Instead of save_window_geometry_ while the window is maximized: remembers
    // that, and keeps the rect it will return to.
    void save_window_maximized_();
    Settings::WindowGeometry* window_geometry_slot_();
    // The saved geometry for this window (see save_window_geometry_), unclamped.
    Settings::WindowGeometry saved_window_geometry_() const;

    // Moves/resizes the native window. Called on a spawned window before it is
    // shown, with geometry already clamped to the connected screens.
    virtual void set_window_geometry_(const Settings::WindowGeometry& /*g*/)
    {
    }

    // Records the account this window now shows in its saved entry.
    void note_window_account_();

    // Drops this window's saved entry unless the app is quitting or this is the
    // last open window (closing that one is quitting).
    void forget_window_();

    // Central picker routing. Each platform's on_select lambda delegates here.
    // Ctrl+click → spawn_main_window_; plain click → switch_active_account_.
    void on_account_picker_select_(const std::string& uid);

    // ── Startup account restore ───────────────────────────────────────────────
    // Outcome of restore_all_accounts_(); see AccountLifecycleTypes.h.
    using RestoreResult = tesseract::RestoreResult;

    // One restored account's blocking-I/O output; see AccountLifecycleTypes.h.
    using RestoredAccountIO = tesseract::RestoredAccountIO;

    // Output of the blocking half of startup restore.
    using RestoreIOResult = tesseract::RestoreIOResult;

    // Blocking half of restore: legacy-layout migration, index load, and per-
    // account Client construction / restore_session / identity+prefs fetch,
    // plus make_account_bridge_ + start_sync (both confirmed background-safe
    // — see RestoredAccountIO).
    RestoreIOResult restore_all_accounts_blocking_(bool network_available = true);

    // UI-thread finish half: consumes a RestoreIOResult and does the
    // remaining, genuinely UI-thread-affine steps — the pref-apply calls,
    // install_account_notifier_ / install_account_up_connector_, and
    // account_manager_.add_account.
    RestoreResult finish_restore_accounts_ui_(RestoreIOResult&& io);

    // Platform-agnostic startup restore loop, shared by every shell's primary-
    // window startup entry (doLogin / do_login / start_login / beginLogin) AFTER
    // the is_secondary_window_startup_ gate.
    RestoreResult restore_all_accounts_();

    // Tell the user about accounts whose saved sign-in couldn't be read, when
    // others restored (otherwise the login screen says so).
    void notify_unreadable_accounts_(const RestoreResult& restore);

    // Async startup entry point: runs restore_all_accounts_blocking_() on
    // mut_pool_ (off the UI thread, so the slow SQLite/crypto-store open
    // during Client::restore_session doesn't freeze the window), then hops
    // back to the UI thread (post_to_ui_alive_-guarded) to run
    // finish_restore_accounts_ui_() and invoke `done` with the resulting
    // RestoreResult — the same shape restore_all_accounts_() returns
    // synchronously. Fires on_startup_restore_progress_ui_() with a status
    // string synchronously before the worker starts, and again with an empty
    // string right before `done` runs. UI-thread only to call; `done` itself
    // runs on the UI thread.
    //
    // `network_available`: see restore_all_accounts_blocking_'s doc comment
    // — callers query tk::Host::is_network_available() on the UI thread
    // themselves (this method never touches Host) and pass the result in.
    // Kept as a trailing defaulted parameter (not leading) so existing
    // single-argument call sites/tests compile unchanged.
    void restore_all_accounts_async_(std::function<void(RestoreResult)> done,
                                     bool network_available = true);

    // Called on the UI thread with a short, localized, generic status string
    // (e.g. "Restoring session…") describing startup account-restore
    // progress; an empty string means "done/clear". No per-account detail —
    // deliberately coarse. Default no-op; shells override to forward the
    // text (and drive a spinner) on their BrandView, the only surface
    // visible during restore. Not to be confused with the unrelated
    // on_restore_status_ui_() below (a status-bar-override-timer clear).
    virtual void on_startup_restore_progress_ui_(const std::string& /*status_text*/)
    {
    }

    // ── Add-account login finalize ────────────────────────────────────────────
    // Outcome of finalize_login_async_(); see AccountLifecycleTypes.h.
    using FinalizeLoginResult = tesseract::FinalizeLoginResult;

    // Blocking half of add-account finalize: exports the pending client's
    // session, drops the pending client (releasing SQLite handles), renames
    // the pending temp dir → the final per-account dir (copy+remove fallback
    // for cross-filesystem), saves the account JSON, reopens a fresh Client
    // at the final path, restore_session + caches display name / avatar /
    // prefs, and builds the per-account bridge (make_account_bridge_) +
    // start_sync — all confirmed background-safe (see RestoredAccountIO),
    // and all genuinely blocking (file I/O, restore_session, start_sync), so
    // this runs on mut_pool_'s worker thread via finalize_login_async_()
    // below. Takes the pending client / temp dir by value (moved in by the
    // caller) rather than reading pending_login_client_ /
    // pending_login_temp_dir_ directly, since the UI thread must not touch
    // those once handed off. On success, io.session holds a fully-populated
    // AccountSession (bridge + client + prefs, sync already started) still
    // missing its native notifier / up_connector and not yet added to
    // account_manager_ — the UI half finishes that. On failure, io.session
    // is null and io.result carries the reason.
    using FinalizeLoginIO = tesseract::FinalizeLoginIO;
    FinalizeLoginIO finalize_login_blocking_(std::unique_ptr<Client> pending_client,
                                             std::filesystem::path pending_temp_dir);

    // Async core of on_login_succeeded_(), run after OAuth completes for a
    // newly added account on pending_login_client_.
    void abandon_pending_login_();
    void finalize_login_async_(std::function<void(FinalizeLoginResult)> done);

    // The outcome of finalize_login_async_(): success, duplicate or failure
    // handling. Split out of on_login_succeeded_() so tests can feed results.
    void on_login_finalized_(const FinalizeLoginResult& fin);

    // Called by on_login_finalized_() right after it activates the
    // newly-added account.
    void begin_gated_encryption_setup_if_needed_(const FinalizeLoginResult& fin);

    // Starts the sync that finalize_login_blocking_ withheld for
    // pending_sync_session_, if any. Wired as the release point from the
    // encryption-setup overlay's on_close / on_request_sas callbacks — both
    // mean "the user is done deciding" (setup finished, skipped, or handed
    // off to SAS verification instead).
    void release_pending_sync_gate_();

    // ── Active-account logout ─────────────────────────────────────────────────
    // Outcome of logout_active_account_impl_(); see AccountLifecycleTypes.h.
    using LogoutResult = tesseract::LogoutResult;

    // Bound on how long logout_active_account_impl_() (and, symmetrically,
    // finalize_login_async_()'s second-line-of-defense check) will block the
    // UI thread waiting for a just-logged-out session's mut_pool_ teardown
    // barrier to fire (see AccountManager::wait_until_drained). mut_pool_'s
    // worker makes progress independently of the UI thread during this wait
    // (a real OS thread, not something the UI event loop needs to pump), so
    // this never risks a deadlock — only a bounded stall, and only when a
    // stale worker was genuinely stuck despite request_stop().
    static constexpr std::chrono::milliseconds kAccountDrainTimeout{2000};

    // Platform-agnostic teardown for each shell's logoutActiveAccount /
    // logout_active_account / _logoutActiveAccount.
    LogoutResult logout_active_account_impl_();

    // The two halves of removing an account's session that the active and
    // non-active (request_relogin_) sign-outs share.
    void forget_account_(const std::string& uid);
    // The signed-in session owning `client`, for a job to hold while it uses
    // the client; null when no account does.
    std::shared_ptr<AccountSession> session_owning_(const tesseract::Client* client) const;
    void drain_and_destroy_session_(const std::string& uid,
                                    std::shared_ptr<AccountSession> draining_sess,
                                    bool keep_local_data = false);

    // The sign-out sequence shared by every shell's entry point
    // (logoutActiveAccount / logout_active_account / _logoutActiveAccount):
    // offer to save an unsaved recovery key first (`retry` re-enters the shell's
    // own sign-out once the user has decided), run logout_active_account_impl_(),
    // and — when no accounts remain — clear the native-widget-free main UI.
    void sign_out_active_account_(std::function<void()> retry,
                                  const std::function<void(const LogoutResult&)>& on_signed_out);

    // Last-account cleanup of the shared views (no native widgets): empties the
    // room view, drops its cached Client*, and resets the main content.
    void clear_main_ui_after_last_logout_();

    // Starts a fresh pending-login attempt: forgets the previous temp dir and
    // replaces pending_login_client_ with a new Client, returned for the shell
    // to hand to its native login view (set_client) alongside
    // set_on_begin_oauth -> arm_pending_login_().
    Client* reset_pending_login_client_();

    // Build the shell's concrete IEventHandler bridge for `uid`, with set_user_id
    // already called. The bridge TYPE is native: EventBridge (Qt6, a QObject so
    // the marshalling QMetaObject::invokeMethod has a receiver), EventHandlerBase
    // (GTK4 / Win32 / macOS). restore_all_accounts_ then calls start_sync on it.
    virtual std::unique_ptr<IEventHandler> make_account_bridge_(const std::string& uid) = 0;

    // Build and store the native per-account notifier on session.notifier. The
    // notifier's on-click closure must capture session.user_id and, when fired,
    // switch the active account to that uid (switch_active_account_) then
    // navigate to the clicked room — with any platform focus token handling
    // (Wayland xdg-activation on Linux). macOS has no in-app notifier, so its
    // override is a no-op. Called once per account during restore.
    virtual void install_account_notifier_(AccountSession& session) = 0;

    // Build, start, and store the native per-account UnifiedPush connector on
    // session.up_connector. Linux-only (registers with the D-Bus distributor);
    // Win32 / macOS have no UnifiedPush, so the default is a no-op.
    virtual void install_account_up_connector_(AccountSession& /*session*/)
    {
    }

    // True when this window's startup should reuse the already-restored,
    // already-syncing accounts from the shared AccountManager instead of
    // re-restoring from disk.
    bool is_secondary_window_startup_() const;

    // Post fn() onto the UI thread.
    // GTK4: g_idle_add   Qt6: QueuedConnection   Win32: PostMessage   macOS: dispatch_async
    virtual void post_to_ui_(std::function<void()> fn) = 0;

    // Liveness-guarded post_to_ui_: only invokes fn() if this ShellBase is
    // still alive when the continuation runs on the UI thread. Use this for
    // any continuation enqueued from a worker body or an SDK callback that
    // dereferences `this`/members, so a continuation queued before a
    // spawned/secondary window (or account-switch) teardown safely no-ops
    // instead of using freed state.
    // Safe from worker threads: the poster was built on the UI thread, so no
    // caller reads the lifetime guard while the destructor resets it.
    void post_to_ui_alive_(std::function<void()> fn)
    {
        (*alive_poster_)(std::move(fn));
    }

    // Post fn() onto the UI thread after `ms` milliseconds (one-shot). Used by
    // debounce_(); shells should not need to call it directly.
    // Qt6: QTimer::singleShot   GTK4: g_timeout_add
    // Win32: SetTimer + a timer-id→closure map drained on WM_TIMER
    // macOS: dispatch_after(dispatch_get_main_queue())
    virtual void post_to_ui_after_(int ms, std::function<void()> fn) = 0;

    // Repaint the main app surface. request_relayout_ also re-runs measure +
    // arrange first (use after a change that affects layout — new/changed rows,
    // shown/hidden widgets); request_repaint_ only schedules a redraw.
    //   Qt6:  mainAppSurface_->relayout() / ->update()
    //   GTK4: main_app_surface_->relayout() / host().request_repaint()
    //   Win32: relayout() / InvalidateRect(...)
    //   macOS: [self _relayoutChatSurface] / _mainAppSurface->host().request_repaint()
    virtual void request_relayout_() = 0;
    virtual void request_repaint_() = 0;

    // Coalescing relayout.
    void schedule_relayout_();

    // Navigate the shell to room_id. Called on the UI thread.
    // Qt6/GTK4/Win32: delegates to navigate_to_room(id).
    // macOS (macos::MainWindow): delegates to tab_navigate_room(id).
    virtual void navigate_to_room_(const std::string& room_id) = 0;

    // Returns true while a room-list search is active (search text is non-empty).
    // Drives refresh_room_list_()'s suppression of space-child filtering during
    // search (all rooms are shown unfiltered). Backed by room_search_text_,
    // which is owned by the shared search-field wiring in wire_main_app_widget_().
    bool is_room_search_active_() const
    {
        return !room_search_text_.empty();
    }

    // Compute the filtered room list and push it to the shared RoomListView.
    // Shells call this directly; it holds the space-child filter and
    // unread-override logic.
    void refresh_room_list_();

    // Wire every SettingsView callback whose body is pure Settings
    // persistence or a forward into an existing ShellBase handler — i.e.
    // everything that does NOT need a Surface/Host/native dialog.
    void wire_settings_view_(views::SettingsView* view);

    // Everything a freshly created SettingsView needs on every shell: the
    // low-power flag, the shared callbacks, close/logout/reset-identity
    // (all leave settings through close_app_settings_ui_), tab relayout, the
    // device lists and the server info. Sets stats_settings_view_.
    void configure_new_settings_view_(views::SettingsView& view);
    // One notice, until acknowledged, that the active account's sign-in is
    // saved unencrypted.
    void warn_plaintext_secrets_();

    // Fill the (new or reopened) SettingsView with the account, the persisted
    // settings, the launch-at-login and tray state, the extended profile and,
    // asynchronously, the cache sizes.
    void populate_settings_view_(views::SettingsView& view);

    // Wire the SettingsView/SettingsController callbacks: avatar
    // upload/remove delegation, profile-field changes, and the non-UI part of
    // SettingsController::on_avatar_changed (the view relayouts itself; the
    // sidebar refresh goes through refresh_user_strip_()).
    void wire_settings_controller_common_(views::SettingsView* view,
                                          tesseract::SettingsController* ctrl);

    // Show the chat-panel root view for a joined space. No-op if the room is
    // unknown or is not a space.
    void show_space_root_(const std::string& space_id);

    // Rebuilds the room-management section's data (SpaceAddRoomList's
    // exclusion set + SpaceChildRoomGrid's children) from the current
    // space_children_cache_/unjoined_space_children_cache_/rooms_ and pushes
    // it into main_app_->space_root().
    void refresh_space_root_children_(const std::string& space_id);

    // Optimistically updates space_children_cache_/unjoined_space_children_cache_
    // and the room-management UI, then fires the async mutation. On
    // failure, handle_room_action_complete_ui_ reverts the cache and
    // refreshes again. See client.h's add_room_to_space_async/
    // remove_room_from_space_async for the underlying API contract.
    void request_add_room_to_space_(const std::string& space_id, const std::string& room_id);
    void request_remove_room_from_space_(const std::string& space_id, const std::string& room_id);

    // Called after rooms_ is updated: refresh the room list and the open room,
    // restore the previous tabs once their rooms are known, and refresh the
    // window title and the pop-out windows' room info.
    virtual void on_rooms_updated_();
    // The tail of on_rooms_updated_, for work only one platform has (the
    // Windows taskbar's next-unread state, the macOS Spotlight reindex).
    // Default: nothing.
    virtual void after_rooms_updated_ui_()
    {
    }

    // Called after the active room is inserted into the shared shell's MRU.
    // Platform integrations may mirror that list into an OS-native surface.
    virtual void on_recent_room_visited_(const RoomInfo&)
    {
    }

    // Raise the encryption dialog in `mode`: reset it, wire it
    // (wire_encryption_setup_callbacks_), show it, relayout. Virtual only so
    // tests can observe it without a MainAppWidget.
    virtual void
    show_encryption_setup_overlay_(tesseract::views::EncryptionSetupOverlay::Mode mode);

    // ── Encryption flow (the dialog + its reminder strip) ────────────────────
    // Show / hide / re-kind the reminder strip from the live recovery and
    // verification state and the per-account snooze. Pass `device_verified`
    // when the caller has just read it (the per-sync-tick path) to skip
    // re-reading it.
    void refresh_encryption_reminder_(std::optional<bool> device_verified = std::nullopt);
    // The recovery state changed (EventHandlerBase nudge): drop cached
    // identity facts and refresh the strip.
    void handle_recovery_state_changed_ui_();
    // foreign_cross_signing_identity_(), remembered once true until the
    // verification or recovery state changes or the account switches — it
    // runs every sync tick on an unconfirmed device and costs two blocking
    // crypto-store reads. A false answer isn't cached: the identity can
    // arrive with a later keys query without any state change.
    bool foreign_identity_cached_();
    // The strip's ✕: hide it for EncryptionFlowController::kSnoozeSeconds.
    void snooze_encryption_reminder_();
    // Ask the SDK (async) whether another verified device exists, and tell
    // the dialog so its Choose step can offer "Use another device".
    void refresh_other_device_availability_();
    // Broadcast a self-verification request to our other devices (async).
    void start_self_verification_();
    // Ask another user to verify (their identity, via the DM; async), opening
    // the encryption dialog on its waiting step. `name` is shown in it.
    void start_user_verification_(const std::string& user_id, const std::string& name);
    // Send the request to encryption_flow_.outgoing_target() (async); the
    // shared body of the two above and of "Try again".
    void start_outgoing_verification_();
    // Cancel the in-progress interactive verification, if any (async).
    void cancel_active_verification_();
    // Wall-clock seconds since the epoch, for the reminder snooze. Virtual so
    // tests can move time.
    virtual std::int64_t wall_clock_s_() const;

    // Start the MSC4108 QR grant login flow: wires all callbacks on QRGrantView
    // and shows the overlay. QRGrantView owns its check-code tk::TextField
    // directly, so no shell-side native-field wiring is needed here.
    void start_qr_grant_overlay();
    // Before the account is torn down or this window closes.
    void cancel_qr_grant_();

    // Called when the forward picker opens: shell focuses its native text field.
    // Called when the forward picker closes: shell hides its native text field.
    virtual void focus_forward_picker_field_()
    {
    }
    virtual void hide_forward_picker_field_()
    {
    }

    // Wires every platform-agnostic callback on the encryption-setup overlay
    // (recovery/verify actions, clipboard, layout/dismiss) — EncryptionSetupOverlay
    // owns its passphrase/key tk::TextFields directly and reads them itself,
    // so this only needs a Host for the clipboard callback. `host` must
    // outlive the overlay.
    void wire_encryption_setup_callbacks_(views::EncryptionSetupOverlay& ov, tk::Host& host);

    // User-initiated "Reset cryptographic identity" (from Settings → Security & Devices).
    // Shows the encryption-setup overlay in its reset-approval wait state,
    // starts the SDK cross-signing reset, opens the browser approval URL, and
    // (on success) hands off to the Fresh recovery-key setup. Shells wire their
    // SettingsView::on_reset_identity to this after closing the settings UI.
    void begin_crypto_identity_reset_();
    // Marshalled result of the in-progress cross-signing reset (from
    // EventHandlerBase::on_crypto_reset_result). Advances the overlay into
    // recovery setup on success, or shows the error on failure / cancellation.
    void handle_crypto_reset_result_ui_(bool ok, std::string message);
    // The identity reset of `sess` wants the account password.
    void ask_reset_password_(const std::shared_ptr<AccountSession>& sess);

    // Returns the current RecoveryState byte from the SDK client.
    // Virtual so tests can inject a stub without a real client_.
    // 0=Unknown, 1=Disabled, 2=Enabled, 3=Incomplete.
    virtual uint8_t read_recovery_state_() const;

    // Whether a cross-signing identity already exists for our user, whether
    // this device is currently verified, and whether the cross-signing PRIVATE
    // keys are present locally. Used to disambiguate the Disabled recovery state
    // (see check_encryption_setup_). Virtual so tests can stub them without a
    // real client_.
    virtual bool read_own_identity_exists_() const;
    virtual bool read_device_verified_() const;
    virtual bool read_have_cross_signing_keys_() const;

    // True when a cross-signing identity exists for our user but its private
    // keys are NOT held locally — i.e. the identity was created on another
    // device and this one must verify/recover against it (vs.
    bool foreign_cross_signing_identity_() const;

    // Called after invites_ is updated. Refreshes the room list's invite
    // section and relayouts; skipped when ui_ready_() is false.
    virtual void on_invites_updated_();

    // Called after my_knocks_ is updated — shell refreshes the "Requests to
    // Join" room-list section. Mirrors on_invites_updated_().
    virtual void on_my_knocks_updated_();

    // Called after current_room_knock_requests_ changes — either a fresh
    // pull from Client::list_knock_requests (handle_knock_requests_updated_ui_)
    // or a local optimistic edit (decline_knock_request_async_ et al).
    void on_knock_requests_panel_updated_();

    // Called on the UI thread when the aggregate unread/highlight state across
    // all signed-in accounts changes. Each shell overrides to forward to its
    // tray icon. Default no-op so shells without a tray (or with a tray that
    // failed to register) silently skip the update.
    virtual void on_tray_unread_changed_(bool /*has_unread*/, bool /*has_highlight*/)
    {
    }

    // Called on the UI thread when whether some *other* signed-in account
    // (not the active one) has an unread notification changes. Sets the
    // sidebar UserInfo's notification dot and relayouts.
    virtual void on_account_badges_changed_(bool other_accounts_unread);

    // Called on the UI thread when the total notification_count across all
    // signed-in accounts changes. Shells that expose a dock/taskbar badge
    // override this; others leave the default no-op.
    virtual void on_dock_badge_changed_(uint64_t /*count*/)
    {
    }

    // Navigate to the highest-priority unread room in the active account,
    // or no-op if none. Call on the UI thread from tray-click handlers.
    // Priority: highlight_count > 0 beats notification-only; ties broken by
    // most-recent last_activity_ts.
    void navigate_tray_unread_();

    // The highest-priority unread room (same selection as navigate_tray_unread_),
    // or nullptr if none. Borrowed; valid only until rooms_ changes.
    const RoomInfo* best_unread_room_() const;

    // If the highest-priority unread room is open in a pop-out window, raise
    // that window and return true. Tray-click handlers call this FIRST and
    // return early on true, so the pop-out is focused instead of the main
    // window. Returns false (no side effect) when there's no unread or it
    // isn't popped out.
    bool focus_tray_unread_popout_();

    // Called on the UI thread when async media bytes arrive. Decodes them into
    // the avatar, image, thumbnail or animation cache and triggers a repaint.
    // Shells customise it through the hooks below, not by overriding it.
    virtual void on_media_bytes_ready_(const tk::CacheKey& cache_key, MediaKind kind,
                                       std::vector<uint8_t> bytes);
    /// First look at arriving bytes, before any decode. Return false to drop
    /// them. Default: accept.
    virtual bool accept_media_bytes_(const tk::CacheKey& /*key*/, MediaKind /*kind*/,
                                     const std::vector<std::uint8_t>& /*bytes*/)
    {
        return true;
    }
    /// Decode an avatar to its cache size (kAvatarCacheSize square at most),
    /// first frame only. Called on a worker thread. Null on failure.
    /// Default: decode_image_ and take the still, or the first frame.
    virtual std::unique_ptr<tk::Image> decode_avatar_(const std::vector<std::uint8_t>& bytes);
    /// Decode and store a map tile in image_cache(), then repaint and
    /// notify_secondary_media_ready_. Platform-specific (thread and decoder
    /// differ per backend). Default: ignore the tile.
    virtual void ingest_tile_media_(const tk::CacheKey& /*key*/,
                                    std::vector<std::uint8_t> /*bytes*/)
    {
    }
    /// A decoded image has just landed in a cache: redraw what shows it. The
    /// view data notifications (room_view_, RoomPane, secondary windows) are
    /// done by the caller. Avatars have a fixed size, so they only repaint (and
    /// refresh the settings page); any other image can change a row's height
    /// and relayouts, and also refreshes the popups that may show it.
    virtual void repaint_after_media_(MediaKind kind, const tk::CacheKey& key);
    /// Repaints the settings page when it is open (a no-op otherwise); GTK
    /// overrides it to queue a draw of its settings widget.
    virtual void repaint_settings_ui_();
    /// Bytes arrived for `key` but nothing could be decoded from them. Default:
    /// remember the key so it is not requested again this session and, for
    /// images, stickers and reactions, drop the cached bytes so the next session
    /// fetches them afresh.
    virtual void on_media_decode_failed_(const tk::CacheKey& key, MediaKind kind);

    // Client-side first-frame generation for m.video when the server provides
    // no thumbnail. Concrete: checks media_disk_cache_ first (so a thumbnail
    // generated in a prior session never re-triggers a video download/decode),
    // and on a miss delegates the platform-specific work to
    // extract_video_first_frame_jpeg_. See ShellBase.cpp for the flow.
    void generate_video_thumbnail_(const std::string& event_id, const std::string& source_token);

    // Dedup wrapper around generate_video_thumbnail_: inserts into
    // video_thumb_in_flight_ and only calls through on a fresh insert. Every
    // caller wanting a video thumbnail generated (initial prefetch, lazy
    // scroll fetch, user reveal, and paint-time cache-miss self-heal) should
    // go through this rather than touching video_thumb_in_flight_ directly.
    void request_video_thumbnail_(const std::string& event_id, const std::string& source_token);

    // Worker-thread helper for generate_video_thumbnail_: persists `bytes`
    // (an encoded still image, JPEG or PNG) to media_disk_cache_ when
    // `persist` is true, decodes it via decode_image_, and stores the result
    // in image_cache_ — both under CacheKey::video_thumbnail(event_id).
    void decode_and_cache_video_thumbnail_(std::string event_id, std::vector<std::uint8_t> bytes,
                                           bool persist);

    // Client-side first-frame extraction behind generate_video_thumbnail_:
    // fetch the video (prefix-first via fetch_source_prefix_async; if the
    // prefix doesn't decode, fall back to the full file), decode frame zero
    // via the platform hook decode_video_first_frame_, and invoke `cb` with
    // the encoded still image (JPEG or PNG — decode_image_ handles either;
    // empty vector on any failure). `cb` may be invoked from any thread (it
    // runs wherever the shell's decode hook completes); generate_video_
    // thumbnail_ re-marshals as needed. Concrete; shells only override
    // decode_video_first_frame_.
    void extract_video_first_frame_jpeg_(const std::string& source_token,
                                         std::function<void(std::vector<std::uint8_t>)> cb);

    // Platform-specific leaf of extract_video_first_frame_jpeg_: decode frame
    // zero of the container `bytes` (a prefix or the whole file) with the
    // platform's native video decoder, encode it to a compact still-image
    // format (JPEG or PNG), and invoke `done` exactly once with those bytes
    // (empty vector on any failure, including a truncated prefix that lacks
    // its container's sample table). Called on the UI thread; `done` may be
    // invoked from any thread. Default invokes done({}) for shells without a
    // video-decode pipeline (test doubles).
    virtual void decode_video_first_frame_(std::vector<std::uint8_t> /*bytes*/,
                                           std::function<void(std::vector<std::uint8_t>)> done)
    {
        done({});
    }

    // Drag-and-drop media probe: for dropped video and audio, extracts a
    // thumbnail + duration off the UI thread, then posts
    // update_pending_attachment() back to `target` (a pop-out window's compose
    // bar, guarded by `alive`) or, when `target` is null, the main window's.
    // Pop-out windows call this through ShellBase so the same probe serves the
    // main and secondary windows. Pairs with views::route_file_drop_to_compose_bar,
    // which invokes it for video/audio (images carry their animation flag from
    // the drop itself). Other mimes do nothing; the work is in the platform
    // hooks below.
    void extract_drop_media_(std::uint32_t pending_gen, std::vector<std::uint8_t> bytes,
                             std::string mime, views::ComposeBar* target = nullptr,
                             std::shared_ptr<bool> alive = nullptr);
    // Platform probes: read the first frame (JPEG), size and duration of a
    // dropped video, or the duration of an audio file, and finish with
    // post_pending_attachment_(info, target, alive) on any thread. Default: no
    // probe (the attachment keeps its placeholder metadata).
    virtual void probe_drop_video_(std::uint32_t /*pending_gen*/,
                                   std::vector<std::uint8_t> /*bytes*/,
                                   views::ComposeBar* /*target*/, std::shared_ptr<bool> /*alive*/)
    {
    }
    virtual void probe_drop_audio_(std::uint32_t /*pending_gen*/,
                                   std::vector<std::uint8_t> /*bytes*/,
                                   views::ComposeBar* /*target*/, std::shared_ptr<bool> /*alive*/)
    {
    }

    // Deliver a dropped file's extracted MediaInfo to the right compose bar.
    void post_pending_attachment_(views::MediaInfo info, views::ComposeBar* target,
                                  std::shared_ptr<bool> alive);

    // Called on the UI thread when a URL preview fetch completes successfully.
    // Concrete: cache the preview, kick the image fetch, ping the message list
    // (main + secondary windows) and relayout. Identical for every shell.
    virtual void on_url_preview_ready_(const std::string& url, const Client::UrlPreview& preview);

    // Called on the UI thread when a URL preview fetch finished but produced
    // no usable card (failed / no metadata). Concrete: ping the message list
    // (main + secondary windows) so its room-switch gate stops waiting on this
    // URL (the row's height is unaffected — it never gained a preview card).
    virtual void on_url_preview_failed_(const std::string& url);

    // MSC2448: store a decoded RGBA8888 buffer as a tk::Image in tk_images_.
    // Default is a no-op; each platform shell overrides with native image creation.
    virtual void cache_rgba_image_(const tk::CacheKey& /*key*/, int /*w*/, int /*h*/,
                                   std::vector<uint8_t> /*rgba*/)
    {
    }

    // Decode `bytes` into a tk::Image (or animated frames). Scaled so the
    // longest side is ≤ max(max_w, max_h). MUST be safe to call on a
    // worker thread (no UI/device context): every backend's decoder is
    // thread-safe; Win32 wraps a device-independent IWICBitmap. Used by
    // ensure_picker_image_ (worker) and on_media_bytes_ready_ (UI).
    virtual DecodedImage decode_image_(const std::vector<uint8_t>& bytes, int max_w, int max_h) = 0;

    // Attempts a streamed decode of an animated image: frame 0 is delivered
    // via `on_first_frame` as soon as it's ready, and each remaining frame
    // via `on_frame` as it's produced — so the caller can anim_cache().store()
    // the first frame immediately (something paints right away) and
    // anim_cache().append_frame() the rest as they arrive, instead of
    // blocking on decode_image_() until the entire animation has decoded.
    // Both callbacks run on the calling (worker) thread — the caller hops to
    // the UI thread itself. Returns false, with neither callback invoked,
    // when the bytes aren't a multi-frame image or the platform backend
    // doesn't (yet) implement streamed decode — the caller should then fall
    // back to the whole-batch decode_image_(). Default: unsupported (false).
    virtual bool decode_image_streamed_(
        const std::vector<uint8_t>& /*bytes*/, int /*max_w*/, int /*max_h*/,
        const std::function<void(std::unique_ptr<tk::Image>, int)>& /*on_first_frame*/,
        const std::function<void(int, std::unique_ptr<tk::Image>, int)>& /*on_frame*/)
    {
        return false;
    }

    // Same contract as decode_image_streamed_ (on_frame delivers the rest of
    // the first resident batch exactly like that function's streaming
    // mode), except `on_first_frame` additionally receives the
    // tk::AnimDecodeSession and total frame count SYNCHRONOUSLY, as
    // parameters, instead of the caller reading them from an out-param
    // after this function returns.
    //
    // This is deliberate, not just a style choice: on_first_frame/on_frame
    // are called from *inside* this function, before it returns — a caller
    // that instead relies on out-params (`out_session`/`out_total_frames`
    // in an earlier version of this interface) assigned only after this
    // function returns has a genuine data race if on_first_frame/on_frame's
    // own implementation posts work to another thread (as
    // make_streamed_decode_callbacks_windowed_'s on_first/on_extra do, via
    // post_to_ui_alive_): those posted tasks can run on the UI thread before the
    // caller's post-return out-param assignment happens — PostMessage's
    // happens-before guarantee covers the posted closure's own captured
    // data, not a separate, later write to a shared out-param slot. Passing
    // session/total_frames as on_first_frame's own arguments means
    // whatever on_first_frame does with them (e.g. stashing them
    // synchronously, before it posts anything) happens strictly before any
    // of on_first_frame/on_frame's own posted work can possibly read them —
    // this bug was real and confirmed (see anim_image_cache.cpp/
    // ShellBase.cpp's TEMP debug logging left in from finding it).
    //
    // `session` is null and `total_frames` is 0 when the animation isn't
    // long enough to be worth windowing (or this is a still image, or the
    // backend has no windowed decoder) — see anim_decode_session.h and
    // AnimImageCache's `session` parameter for what a non-null session
    // means to the caller.
    //
    // Default implementation: no windowing support, delegates entirely to
    // decode_image_streamed_ above (today's full-decode-up-front behavior,
    // unchanged) via an adapter that always passes session=null,
    // total_frames=0. A platform backend overrides this once it has a real
    // AnimDecodeSession implementation; the others keep working exactly as
    // before via this default — this method exists specifically so adding
    // windowed decode to one backend never requires touching the others.
    virtual bool decode_image_streamed_windowed_(
        const std::vector<uint8_t>& bytes, int max_w, int max_h,
        const std::function<void(std::unique_ptr<tk::Image>, int,
                                 std::shared_ptr<tk::AnimDecodeSession>, std::size_t)>&
            on_first_frame,
        const std::function<void(int, std::unique_ptr<tk::Image>, int)>& on_frame)
    {
        auto adapted_first = [&on_first_frame](std::unique_ptr<tk::Image> img, int delay_ms)
        {
            on_first_frame(std::move(img), delay_ms, nullptr, 0);
        };
        return decode_image_streamed_(bytes, max_w, max_h, adapted_first, on_frame);
    }

    using WindowedStreamedDecodeCallbacks = tesseract::WindowedStreamedDecodeCallbacks;

    // The streamed-decode wiring on_media_bytes_ready_ needs, for
    // decode_image_streamed_windowed_. `on_first` boxes frame 0 (tk::Image is
    // move-only; std::function needs it copyable), posts to the UI thread,
    // re-checks the still cache and anim_cache() for a race, stores it as a
    // fresh anim_cache() entry, evicts any still of the key from
    // image_cache(), starts the anim tick and calls `finish_first_frame`.
    // `on_extra` posts later frames as append_frame_from_session(). Posts
    // go through post_to_ui_alive_, so they are dropped once the shell is
    // torn down. `on_first` stashes the session/total_frames it's called with
    // into session_box/total_box SYNCHRONOUSLY — on the calling (worker)
    // thread, before doing anything else, including its own post_to_ui_
    // call — so `on_extra` (which decode_next_batch only ever calls later,
    // from that same synchronous loop, on that same thread) is guaranteed
    // to see them already set by the time it reads them, however much
    // later that read actually happens (here, inside on_extra's own posted
    // UI-thread task). This ordering is what makes the box pattern safe:
    // it previously relied on the top-level *caller* (once
    // decode_image_streamed_windowed_ had fully returned) to fill the box
    // from out-params — by then on_first/on_extra's own posted UI-thread
    // work could already be running, a genuine data race that was the
    // actual cause of an animated sticker's playback getting corrupted
    // (confirmed — see the TEMP debug logging in this file and
    // anim_image_cache.cpp left in from finding it).
    WindowedStreamedDecodeCallbacks
    make_streamed_decode_callbacks_windowed_(tk::CacheKey cache_key, bool is_thumb,
                                             std::function<void()> finish_first_frame)
    {
        auto session_box = std::make_shared<std::shared_ptr<tk::AnimDecodeSession>>();
        auto total_box = std::make_shared<std::size_t>(0);
        WindowedStreamedDecodeCallbacks cb;
        cb.on_first = [this, cache_key, is_thumb, finish_first_frame, session_box,
                       total_box](std::unique_ptr<tk::Image> frame0, int delay0,
                                  std::shared_ptr<tk::AnimDecodeSession> session,
                                  std::size_t total_frames) mutable
        {
            *session_box = std::move(session);
            *total_box = total_frames;

            auto boxed = std::make_shared<std::unique_ptr<tk::Image>>(std::move(frame0));
            post_to_ui_alive_(
                [this, cache_key, is_thumb, delay0, boxed, finish_first_frame, session_box,
                 total_box]() mutable
                {
                    tk::PixmapCache& still_cache = is_thumb ? account_manager_.thumbnail_cache()
                                                            : account_manager_.image_cache();
                    if (still_cache.contains(cache_key) ||
                        account_manager_.anim_cache().has(cache_key))
                    {
                        return;
                    }
                    std::vector<std::unique_ptr<tk::Image>> frames;
                    frames.push_back(std::move(*boxed));
                    account_manager_.anim_cache().store(cache_key, std::move(frames), {delay0},
                                                        monotonic_ms_(), *session_box, *total_box);
                    start_anim_tick_();
                    account_manager_.image_cache().evict(cache_key);
                    finish_first_frame();
                });
        };
        cb.on_extra = [this, cache_key, session_box](int /*frame_index*/,
                                                     std::unique_ptr<tk::Image> frame,
                                                     int delay_ms) mutable
        {
            auto boxed = std::make_shared<std::unique_ptr<tk::Image>>(std::move(frame));
            post_to_ui_alive_(
                [this, cache_key, delay_ms, boxed, session_box]() mutable
                {
                    // append_frame_from_session, not append_frame: if a
                    // redundant concurrent decode for this key won the
                    // race instead (see append_frame_from_session's doc
                    // comment), this decode's session no longer matches
                    // the entry's — these frames must be dropped, not
                    // spliced onto the winner's sequence.
                    account_manager_.anim_cache().append_frame_from_session(
                        cache_key, *session_box, std::move(*boxed), delay_ms);
                });
        };
        return cb;
    }

    // Open a platform image file picker (png/jpg/gif/webp filter) and deliver
    // (bytes, mime) to `cb` on the UI thread. Empty bytes signal cancellation.
    // Called from pick_and_set_room_avatar_ and SettingsController.
    virtual void pick_image_file_(std::function<void(std::vector<uint8_t>, std::string)> cb) = 0;

    // Native dialogs behind the settings controller's message-key export/import
    // and the history export. `cb` runs on the UI thread and is never called on
    // cancel. Defaults do nothing (test shells).
    //
    // Save-file dialog suggesting `suggested_name`; `title` is its translated
    // title. has_save_file_dialog_ says whether the shell has one (the
    // recovery-key "save" offer is only shown if so).
    virtual bool has_save_file_dialog_() const
    {
        return false;
    }
    virtual void pick_save_file_(std::string /*title*/, std::string /*suggested_name*/,
                                 std::function<void(std::string)> /*cb*/)
    {
    }
    // Save-file dialog for the media viewer's Save button. Default: the plain
    // save dialog; a shell with file-type filters overrides it to use `spec`'s.
    virtual void pick_media_save_path_(const views::MediaSaveSpec& spec,
                                       std::function<void(std::string)> cb)
    {
        pick_save_file_(spec.title, spec.suggested_name, std::move(cb));
    }
    virtual void pick_open_file_(std::string /*title*/, std::function<void(std::string)> /*cb*/)
    {
    }
    virtual void pick_folder_(std::string /*title*/, std::function<void(std::string)> /*cb*/)
    {
    }
    // Modal password prompt; `cb` gets the passphrase (never empty).
    virtual void prompt_passphrase_(std::string /*title*/, std::function<void(std::string)> /*cb*/)
    {
    }
    // Informational (or, with `is_error`, warning) message box.
    virtual void show_message_dialog_(std::string /*title*/, std::string /*text*/,
                                      bool /*is_error*/)
    {
    }

    // (Re)construct settings_controller_ with the three standard callbacks
    // (forwarding to post_to_ui_ / run_async_ / pick_image_file_) and wire its
    // UnifiedPush up-connector from the active account (nullptr on platforms
    // without UnifiedPush — a no-op there).
    void ensure_settings_controller_();

    // (Re)construct history_export_controller_ with the two standard
    // callbacks (post_to_ui_ / run_async_).
    void ensure_history_export_controller_();

    // Bind settings_controller_ to the live settings view (stats_settings_view_):
    // the shared controller wiring plus the user image pack's image provider.
    // Called at the tail of ensure_settings_controller_() and again whenever the
    // settings view is created; does nothing while there is no view or controller.
    virtual void bind_settings_controller_();

    // Open a file picker, upload the selected image as raw media, and set it
    // as the current user's avatar in `room_id`. No-op if not logged in.
    // Call from the UI thread (e.g. when /myroomavatar is sent with no args).
    void pick_and_set_room_avatar_(const std::string& room_id,
                                   const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Open the shared "Create poll" form for `room_id` (the /poll command).
    // The create callback is bound here, at open time, so every shell gets
    // the wiring from this one call site.
    // `dialog` is the form to open (a pop-out's own); null = the main window's.
    void open_create_poll_dialog_(const std::string& room_id,
                                  const std::shared_ptr<AccountSession>& on_behalf_of = nullptr,
                                  views::CreatePollDialog* dialog = nullptr);

    // Room Settings view support ------------------------------------------

    // Open a file picker, upload the selected image as raw media (never
    // committing it to any room/profile state), and stage the resulting
    // mxc:// URI into `target` via set_staged_avatar().
    void stage_room_settings_avatar_upload_(
        const std::string& room_id, views::RoomSettingsView* target,
        const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Outcome of a RoomSettingsView Accept commit.
    struct RoomSettingsCommitOutcome
    {
        bool ok = false;
        std::string error; // joined per-field failures, e.g. "name: M_FORBIDDEN"
    };

    // Send a state event for each populated optional field in `changes`,
    // attempting every one even if an earlier call fails so a partial
    // success (e.g. topic saved, avatar denied) isn't silently lost.
    static RoomSettingsCommitOutcome
    apply_room_settings_(tesseract::Client* client, const std::string& room_id,
                         const views::RoomSettingsChanges& changes);

    // Persist the Emojis & Stickers tab's staged changes (see
    // apply_room_settings_'s `changes.image_packs` branch, which calls
    // this): uploads any brand-new image's bytes via `upload_media` first
    // (a single image's upload failure drops only that image, recorded as
    // an error, and does not abort the rest of that pack's save), then
    // calls `Client::save_room_pack` once per staged pack (a wholesale
    // replace, not an upsert — see ImagePackEditorResult's own doc
    // comment) and `Client::remove_room_pack` once per
    // `removed_state_keys` entry. Returns one error string per failure,
    // prefixed `"image_packs.<what>: "`, for the caller to join into the
    // same aggregate error `apply_room_settings_` already builds for every
    // other field. Blocks — call from a worker thread.
    static std::vector<std::string>
    apply_image_pack_changes_(tesseract::Client* client,
                              const views::ImagePackEditorResult& result);

    // Monotonic clock in ms from the SAME epoch the shell's animation
    // timer / anim_cache_.advance() uses (Qt: QDateTime msecs; GTK:
    // g_get_monotonic_time/1000; macOS: NSDate*1000; Win32: GetTickCount64).
    virtual std::int64_t monotonic_ms_() = 0;

    // Start the shell's shared animation frame-tick timer if it is not
    // already running. Default no-op (shells with no animated content).
    virtual void start_anim_tick_()
    {
    }

    // Stop the animation frame-tick timer. Default no-op. (Counterpart of
    // start_anim_tick_; called by tick_anim_ when nothing animated remains
    // visible.)
    virtual void stop_anim_tick_()
    {
    }

    // Repaint what an animation frame changed: the main surface (partially,
    // where the backend reports which rects hold animated images), the /gif
    // popup, the emoji and sticker pickers' image caches, and the settings
    // surface while it is up.
    virtual void repaint_anim_frame_();
    // The shell's own surfaces for repaint_anim_frame_: a call to
    // update_anim_regions() on the main surface, and on the settings surface
    // when it is showing. Default: nothing.
    virtual void update_main_anim_regions_()
    {
    }
    virtual void update_settings_anim_regions_();

    // Start the shell's inflight-spinner tick timer if not already running.
    // Separate from the GIF animation timer so the two concerns are independent.
    virtual void start_inflight_tick_()
    {
    }

    // Stop the inflight-spinner tick timer.
    virtual void stop_inflight_tick_()
    {
    }

    // Repaint only the spinning inflight-dot widget/region. Called by
    // inflight_tick_() each tick. Default no-op; overridden in each shell.
    virtual void repaint_inflight_spinner_()
    {
    }

    // Returns true if the main application window is currently visible and not
    // minimized/iconified. Default: true — conservative, so shells that do not
    // override never accidentally prevent the timer from running.
    virtual bool is_main_window_visible_() const
    {
        return true;
    }

    // True if any shell-owned window (main or any secondary/pop-out window) is
    // currently visible. Used by tick_anim_() to gate the animation timer.
    bool any_window_visible_() const;

    // Edge-detects the main window's visibility (keyed off
    // is_main_window_visible_(), NOT any_window_visible_() — pop-out windows
    // don't report their own visibility yet, so any_window_visible_() would
    // never see the "hidden" edge while one is open) and pauses/resumes the
    // main room view's inline autoplay video accordingly.
    void update_video_playback_suspension_();

    // Concrete shared body of every shell's 60 Hz animation timer callback:
    // stop when nothing animated is on-screen, otherwise advance the frames
    // and repaint. Returns false when the timer was stopped (GTK uses this to
    // return G_SOURCE_REMOVE). Each shell's platform timer callback simply
    // calls this.
    bool tick_anim_();

    // Concrete shared body of every shell's inflight-spinner timer callback.
    // Advances the spin phase and repaints the inflight dot; stops the timer
    // when the dot is no longer needed or all windows are hidden.
    bool inflight_tick_();

    // Repaint whichever picker surfaces are visible: drop the picker image
    // caches, relayout, then repaint_pickers_native_().
    virtual void repaint_pickers_();

    // The native popups a shell owns that show picker images (Qt's shortcode
    // popup). Default no-op.
    virtual void repaint_pickers_native_()
    {
    }

    // ── Main-window title ─────────────────────────────────────────────────────
    // The title for the current state: "Tesseract - <room>" when a room is
    // active and settings is closed; otherwise plain "Tesseract".
    std::string compose_window_title_() const;
    // Recompute compose_window_title_() and push it to the OS window through
    // apply_window_title_ui_(). Call after current_room_id_ changes.
    void refresh_window_title_();
    // Toggle app_settings_open_ and refresh the title.
    void set_app_settings_open_(bool open);
    // Per-shell: set the native OS window title. Default no-op (test shells).
    virtual void apply_window_title_ui_(const std::string& /*title*/)
    {
    }

    // ── Tab state hooks ───────────────────────────────────────────────────────
    // Called after tabs_ and current_room_id_ have been updated.
    virtual void on_tab_state_changed_ui_();
    // Set while a tab change leaves the room on screen as it was.
    bool tabs_only_changed_ = false;

    // ── Room selection ────────────────────────────────────────────────────────
    // Open `room_id` in the main room pane (or drill the room list into it
    // when it is a space). Only called from on_tab_state_changed_ui_: room-list
    // clicks and the quick switcher reach it indirectly, via tab_select_room /
    // tab_open_room updating tabs_ and firing that hook.
    void on_room_selected_(const std::string& room_id);
    // Hide the composer's suggestion popups (slash, shortcode, mention, /gif).
    void hide_compose_popups_()
    {
        if (compose_popups_)
        {
            compose_popups_->hide_all();
        }
    }
    // (Re)arm the one-shot "mark current room read" timer to fire
    // mark_room_read_(current_room_id_) after `delay_ms`, cancelling any
    // pending one.
    void restart_mark_read_timer_(int delay_ms);
    // Runs in on_room_selected_() right after RoomView::set_room(). Default
    // no-op.
    virtual void after_room_set_()
    {
    }

    // Read the current fractional scroll position [0,1] of the message list.
    virtual float get_message_scroll_fraction_();
    // Push a fresh thread reply timeline into the currently-open ThreadView.
    // Default implementations route into room_view_->thread_view() /
    // thread_list_view() when present; shells (Qt6/GTK4/Win32) inherit
    // unchanged. macOS / tests may override to redirect into their own
    // view tree.
    virtual void apply_thread_messages_(const std::string& thread_root,
                                        std::vector<views::MessageRowData> rows, bool room_switch);
    virtual void apply_thread_message_insert_(const std::string& thread_root, std::size_t index,
                                              views::MessageRowData row);
    virtual void apply_thread_message_update_(const std::string& thread_root, std::size_t index,
                                              views::MessageRowData row);
    virtual void apply_thread_message_remove_(const std::string& thread_root, std::size_t index);
    // `subs_supported` is Client::thread_subscriptions_enabled(), which can
    // block on the network; callers fetch it off the UI thread (see
    // fetch_threads_async_) and pass it in.
    virtual void apply_threads_list_(std::vector<ThreadInfo> threads, bool subs_supported = false);

    // A room's thread list plus the MSC4306 support flag.
    struct ThreadsSnapshot
    {
        std::vector<ThreadInfo> threads;
        bool subs_supported = false;
    };
    using ThreadsDone = std::function<void(ThreadsSnapshot)>;

    // Computes `room_id`'s thread list on the worker pool (list_room_threads
    // and thread_subscriptions_enabled both block_on the SDK runtime) and calls
    // `done` with it on the UI thread. Requests for the same room coalesce: one
    // fetch runs at a time, and requests arriving meanwhile share a single
    // follow-up fetch, so a burst of on_threads_updated costs two probes, not N.
    void fetch_threads_async_(const std::shared_ptr<AccountSession>& sess,
                              const std::string& room_id, ThreadsDone done);
    // fetch_threads_async_ for the active account, applied to the main window's
    // room view if `room_id` is still the current room when the result lands.
    void refresh_threads_list_async_(const std::string& room_id);
    void run_threads_fetch_(const std::shared_ptr<AccountSession>& sess, const std::string& key,
                            const std::string& room_id);

    struct ThreadsFetch
    {
        bool running = false;
        std::vector<ThreadsDone> queued;
    };
    std::unordered_map<std::string, ThreadsFetch> threads_fetch_; // UI thread only

    // ── EventHandlerBase UI-thread hooks ─────────────────────────────────────
    // Called on the UI thread by EventHandlerBase after marshaling. Default
    // implementations are no-ops; each shell overrides what it needs.

    // Concrete: rebuild/insert/update/remove rows for the displayed room and
    // dispatch to secondary windows. Drives the view through room_view_ +
    // request_relayout_, so shells that own their RoomView directly (Qt6, GTK4)
    // inherit this. Win32 (message-pump payloads) and macOS (ObjC view) keep
    // their own overrides because they marshal through a platform layer.
    virtual void handle_timeline_reset_ui_(std::string room_id, EventList snapshot);
    virtual void handle_message_inserted_ui_(std::string room_id, std::size_t index,
                                             std::unique_ptr<Event> ev);
    virtual void handle_message_updated_ui_(std::string room_id, std::size_t index,
                                            std::unique_ptr<Event> ev);
    virtual void handle_message_removed_ui_(std::string room_id, std::size_t index);
    virtual void handle_messages_prepended_ui_(std::string room_id, EventList events);
    virtual void handle_messages_appended_ui_(std::string room_id, EventList events);
    virtual void handle_messages_updated_batch_ui_(std::string room_id,
                                                   std::vector<std::size_t> indices,
                                                   EventList events);
    virtual void handle_thread_reset_ui_(std::string room_id, std::string thread_root,
                                         EventList snapshot);
    virtual void handle_thread_inserted_ui_(std::string room_id, std::string thread_root,
                                            std::size_t index, std::unique_ptr<Event> ev);
    virtual void handle_thread_updated_ui_(std::string room_id, std::string thread_root,
                                           std::size_t index, std::unique_ptr<Event> ev);
    virtual void handle_thread_removed_ui_(std::string room_id, std::string thread_root,
                                           std::size_t index);
    virtual void handle_thread_messages_prepended_ui_(std::string room_id, std::string thread_root,
                                                      EventList events);
    virtual void handle_thread_messages_appended_ui_(std::string room_id, std::string thread_root,
                                                     EventList events);
    virtual void handle_threads_updated_ui_(std::string room_id);
    // Called when the knock-request watcher for `room_id` reports a change.
    // Re-fetches via Client::list_knock_requests and refreshes the
    // KnockRequestsPanel if it is currently showing that room; ignored
    // otherwise (a stale poke from a room whose panel was just closed).
    virtual void handle_knock_requests_updated_ui_(std::string room_id);
    // The room's world (`dev.tesseract.world`) changed; re-query via
    // Client::room_world.
    // With the engine: raises the call overlay's "The world changed" banner when it is the call's
    // room and the world differs from the loaded one (ShellBase_calls.cpp).
    virtual void handle_room_world_changed_ui_(std::string room_id);
    // Completion for an async fetch_media_async download. Looks up the pending
    // request by id (ignoring late callbacks for cancelled/superseded requests)
    // and runs its registered bytes-completion. Concrete shared logic.
    void handle_media_ready_ui_(std::uint64_t request_id, std::vector<std::uint8_t> bytes);
    // Delivery for an async fetch_source_stream_async download. Looks up the
    // pending stream by id (ignoring late callbacks for cancelled requests)
    // and runs on_chunk (status 0), or on_done/on_failed and erases the
    // entry on a terminal status (1/2/3). See PendingMediaStream's doc
    // comment.
    void handle_media_chunk_ui_(std::uint64_t request_id, std::vector<std::uint8_t> chunk,
                                std::uint8_t status, std::uint64_t total_size);
    // Completion for an async get_space_child_summary_async fetch. Applies the
    // result (or failure) to unjoined_summaries_cache_ and notifies the view.
    void handle_space_child_summary_ready_ui_(std::uint64_t request_id, std::string summary_json);
    // Completion for an async get_server_info_async fetch. Populates
    // server_info_ and drives the same post-processing as the sync path.
    void handle_server_info_async_ready_ui_(std::uint64_t request_id, tesseract::ServerInfo info);
    // Completion for an async get_url_preview_async fetch.
    void handle_url_preview_ready_ui_(std::uint64_t request_id, std::string preview_json);
    // Completion for an async gif_search: forwarded to the main composer's
    // ComposerPopups, whose controller drops superseded request_ids. Virtual
    // so test doubles can observe it.
    virtual void handle_gif_results_ui_(std::uint64_t request_id, std::vector<GifResult> results);
    virtual void handle_gif_search_failed_ui_(std::uint64_t request_id, std::string message);
    // Forward an async GIF search result/failure to every open pop-out window
    // (in addition to the main window's own handle_gif_results_ui_). request_ids
    // are process-global, so only the pop-out whose GifController issued the
    // search consumes it; the rest drop it. Called by EventHandlerBase on the
    // UI thread.
    void dispatch_gif_to_secondary_windows_(std::uint64_t request_id,
                                            const std::vector<GifResult>& results);
    void dispatch_gif_failed_to_secondary_windows_(std::uint64_t request_id,
                                                   const std::string& message);

    // Render one GIF strip cell: the static preview shows at once and is
    // replaced by the animation once it has been fetched and decoded.
    // `repaint` is invoked (on the UI thread) when either lands so the caller's
    // surface refreshes. Shared by the shell's own GIF strip and every pop-out's
    // strip (a pop-out passes a repaint targeting its own popup surface).
    // Needs make_image_from_bgra_ for MP4 results.
    virtual const tk::Image* gif_strip_image_(const GifResult& result,
                                              const std::function<void()>& repaint);
    // ── Composer popups (@mention, /command, :shortcode:, /gif) ──────────────
    // The main composer's popups, built by create_compose_popups_() once the
    // shell has its main surface, room view and main room pane (the same
    // ComposerPopups the pop-out windows use).
    std::unique_ptr<ComposerPopups> compose_popups_;
    void create_compose_popups_(tk::Host& host);
    // Destroy the popups. ShellBase destroys them after the shell's own
    // members, so a shell whose surfaces must outlive them calls this at the
    // top of its destructor.
    void release_popups_()
    {
        compose_popups_.reset();
        account_picker_ = nullptr;
        account_picker_popup_.reset();
    }

    // The account picker: a popup over the main surface, anchored above the
    // user strip, listing the signed-in accounts. Built on first open.
    std::unique_ptr<tk::PopupSurfaceHandle> account_picker_popup_;
    views::AccountPicker* account_picker_ = nullptr;
    // When the picker was last dismissed by an outside press (monotonic_ms_()).
    std::optional<std::int64_t> account_picker_dismissed_ms_;
    static constexpr std::int64_t kAccountPickerReopenGuardMs = 200;
    // Open it (needs two or more accounts), refresh its rows, close it, or
    // refresh the rows of an open one.
    void open_account_picker_();
    void close_account_picker_();
    void rebuild_account_picker_();
    // Escape on the main surface: closes the account picker (a popup that takes
    // no keyboard focus, so Escape never reaches it), else lets the main app
    // widget dismiss an overlay. True when the key was consumed.
    bool handle_escape_key_();
    // Up, Down, Tab, Shift+Tab, Enter, Space and Escape while the account
    // picker is open: forwarded to the picker's own host, since the popup takes
    // no native keyboard focus. True when the picker consumed the key. Installed
    // as the main host's key prefilter while the picker is open.
    bool handle_account_picker_key_(const tk::KeyEvent& e);
    // Encode a captured selfie (BGRA, stride w*4) as a JPEG. Empty on failure
    // or when the backend cannot. Default: empty.
    virtual std::vector<std::uint8_t> encode_selfie_jpeg_(const std::uint8_t* /*bgra*/,
                                                          std::uint32_t /*w*/, std::uint32_t /*h*/)
    {
        return {};
    }
    // The /selfie command: open the camera overlay over `pane`'s window and
    // attach the captured JPEG to that pane's composer. `pane` null = main pane.
    void open_selfie_camera_(RoomPane* pane);
    /// Wrap a decoded, pre-multiplied BGRA frame (stride w*4) in the backend's
    /// image type. Called on the UI thread; null if the backend cannot (the
    /// frame is skipped). Default: null.
    virtual std::unique_ptr<tk::Image> make_image_from_bgra_(int /*w*/, int /*h*/,
                                                             const std::uint8_t* /*bgra*/)
    {
        return nullptr;
    }
    /// True when make_image_from_bgra_ may run on a worker thread (Qt, GTK,
    /// macOS); the strip then wraps its frames there instead of on the UI
    /// thread. Win32 (D2D bitmaps are made on the UI thread) leaves it false.
    virtual bool make_image_from_bgra_on_worker_() const
    {
        return false;
    }
    /// Decode for an inline image the windowed streamed decoder declined (a
    /// still, or an animation it cannot window). Default: decode_image_. GTK
    /// overrides it with a still-only decode, since its decode_image_ repeats
    /// the animation probe that already ran.
    virtual DecodedImage decode_inline_fallback_(const std::vector<std::uint8_t>& bytes, int max_w,
                                                 int max_h)
    {
        return decode_image_(bytes, max_w, max_h);
    }
    /// Fetch a GIF source (preview or animation) from the media disk cache, or
    /// the network on a miss, and hand the bytes to `on_bytes` on the UI thread
    /// (empty on failure).
    void fetch_gif_source_(const std::string& url,
                           std::function<void(std::vector<std::uint8_t>)> on_bytes);
    /// Static GIF strip thumbnails, and the URLs currently being fetched.
    std::unordered_map<tk::CacheKey, std::unique_ptr<tk::Image>, tk::CacheKeyHash> gif_previews_;
    std::unordered_set<std::string> gif_preview_inflight_;
    std::unordered_set<std::string> gif_anim_inflight_;
    /// Strip animations that finished without frames (undecodable, a still, or
    /// a failed download); not fetched again, or every repaint would redo the
    /// work.
    std::unordered_set<std::string> gif_anim_unavailable_;
    /// Previews that failed to download or decoded to nothing; same reason.
    std::unordered_set<std::string> gif_preview_unavailable_;
    /// Forget the failed-download/decode marks so the next /gif results get a
    /// fresh try (called when a search's results arrive).
    void reset_gif_failures_();
    /// reset_gif_failures_() plus the in-flight sets; for sign-out, account
    /// switch and cache clearing.
    void reset_gif_strip_state_();
    // Source bytes the GIF strip persisted to the media disk cache on fetch,
    // reused by a pop-out's GifController so a selected GIF sends without a
    // second download. Forwards to media_disk_cache_ via gif_src_disk_key_.
    std::vector<std::uint8_t> cached_gif_source_bytes_(const std::string& url) const;
    // Completion for paginate_back_async / paginate_forward_async.
    void handle_paginate_result_ui_(std::uint64_t request_id, bool ok, bool reached_start,
                                    bool reached_end, std::string message);
    // Progress/completion for Client::start_room_export_async, forwarded to
    // history_export_controller_ when present. Non-empty default bodies
    // (not pure virtual) so all four shells keep compiling untouched until
    // they wire the export trigger — see ensure_history_export_controller_().
    void handle_room_export_progress_ui_(const tesseract::RoomExportProgress& progress);
    void handle_room_export_complete_ui_(std::uint64_t request_id, bool ok, bool cancelled,
                                         bool reached_start, std::string out_path,
                                         std::uint64_t events_written, std::uint64_t bytes_written,
                                         std::string message);
    void handle_room_action_complete_ui_(std::uint64_t request_id, bool ok,
                                         std::string joined_room_id, std::string message);
    void handle_upload_complete_ui_(std::uint64_t request_id, bool ok, std::string message);
    void handle_upload_progress_ui_(std::uint64_t request_id, std::uint64_t current_bytes,
                                    std::uint64_t total_bytes);
    virtual void on_upload_progress_ui_(std::uint64_t /*request_id*/,
                                        std::uint64_t /*current_bytes*/,
                                        std::uint64_t /*total_bytes*/)
    {
    }
    virtual void on_upload_finished_ui_(std::uint64_t /*request_id*/, bool /*ok*/)
    {
    }
    virtual void handle_sync_error_ui_(std::string /*context*/, std::string /*user_id*/,
                                       std::string /*description*/, bool /*soft_logout*/)
    {
    }

    // Agnostic sync-error state machine, shared by every shell.
    void handle_sync_error_impl_(std::string context, std::string user_id, std::string description,
                                 bool soft_logout);

    // Restart the named account's sync if it is registered and not already
    // syncing. Called by schedule_sync_restart_'s timer body. Concrete and
    // shared — operates purely on AccountManager + AccountSession.
    void restart_account_sync_(const std::string& user_id);

    // Delayed sync-restart after a transient reconnect error. The timer itself
    // is native; the default implementation routes through post_to_ui_after_
    // (each shell's native one-shot timer) and then restart_account_sync_().
    // A shell may override to use a different native timer, but should not need
    // to. delay_ms is the reconnect backoff (~5s).
    virtual void schedule_sync_restart_(const std::string& user_id, int delay_ms);

    // Re-bind this window's identity strip (user-info widget) from the active
    // account after its profile was re-fetched on a soft-logout recovery.
    // No-op for windows without a strip.
    virtual void refresh_user_strip_();

    // Drive the shell to its login flow after an unrecoverable auth error
    // (session expired / soft-logout recovery failed). The affected account's
    // stored session is already cleared. The active account is signed out (this
    // isn't the user's choice, so no offer to save an unsaved recovery key); any
    // other account is forgotten and dropped from the stored index, without
    // disturbing the foreground one.
    virtual void request_relogin_(const std::string& user_id);
    // Signs out an account the server ended. Its data is kept for the next
    // sign-in unless `remove` is true.
    void sign_out_expired_account_(const std::string& user_id, bool remove);
    bool remove_expired_account_ = false;
    // The account the "Session expired" dialog is asking about.
    std::string relogin_prompt_uid_;

    // Sign the active account out from the UI: the unsaved-key check, the
    // shared teardown, then finish_sign_out_ui_. Virtual so tests can observe it.
    virtual void logout_active_account_ui_();
    // The account request_relogin_() is signing out because the server ended
    // its session: its stored data stays until a new sign-in replaces it.
    std::string expired_sign_out_uid_;
    // What follows a completed sign-out, on the UI thread: with no accounts
    // left, clear the room list and any add-account state and show the sign-in
    // screen; then say "Signed out" (or "Signed out of <uid>" while another
    // account remains).
    void finish_sign_out_ui_(const LogoutResult& result);
    // Show the sign-in screen after the last account signed out: build the
    // login view if needed, point it at a fresh client, put it in its initial
    // mode and make it the visible content.
    virtual void show_sign_in_screen_ui_()
    {
        reset_pending_login_client_();
        show_login_ui_(views::LoginView::Mode::Initial);
    }
    // An account was removed (signed out, or its session expired). For what a
    // shell keeps about rooms outside the account's own store. Default: nothing.
    virtual void on_account_forgotten_(const std::string& /*uid*/)
    {
    }

    // A sign-out finished (called before the above, in both cases). Default:
    // nothing. macOS reindexes Spotlight and refreshes the invite list.
    virtual void on_signed_out_ui_(const LogoutResult& /*result*/)
    {
    }

    // Show the offline connectivity banner in the main app widget and schedule
    // a relayout. Called when the sync service signals a network outage.
    virtual void handle_offline_ui_();

    // Hide the offline banner. Called when RoomListState transitions back to
    // Running after having been offline.
    virtual void handle_online_ui_();
    // Key-download progress for the active account; surfaced by
    // refresh_sync_status_() ("Downloading message keys (N)…").
    virtual void handle_backup_progress_ui_(BackupProgress progress);
    // Forwards encryption-setup progress to the overlay. Identical across all
    // shells, so it lives here (concrete) rather than being re-overridden.
    virtual void handle_enable_recovery_progress_ui_(uint8_t step, std::string recovery_key,
                                                     uint32_t backed_up, uint32_t total);
    // Pack-dependent picker state: parent spaces of the open room, the sticker
    // and emoticon lists, and the picker image caches.
    virtual void refresh_pickers_packs_();
    // Concrete: runs the per-shell picker-refresh prologue, then rebuilds the
    // MSC2545 emoticon flat list (cached_emoticons_).
    virtual void handle_image_packs_updated_ui_();

    // Fired via IEventHandler::on_bot_commands_updated when the cached set
    // of MSC4391 bot commands for `room_id` changes.
    virtual void handle_bot_commands_updated_ui_(std::string room_id);

    // The active room's bot commands changed: refresh the open slash popup.
    virtual void on_active_room_bot_commands_changed_ui_()
    {
        if (compose_popups_)
        {
            compose_popups_->on_bot_commands_changed();
        }
    }

    // Tray icon clicks, shared by every shell. "Show" raises the window (or the
    // pop-out holding the unread room) and opens the unread room; "toggle" hides
    // the window instead when it is already the foreground one and nothing is
    // unread. `token` is a platform activation token (may be empty).
    void tray_activate_(const std::string& token = {});
    void tray_toggle_(const std::string& token = {});
    // The window state behind those clicks. Defaults: not in the foreground,
    // nothing to do (test shells).
    virtual bool main_window_foreground_for_tray_() const
    {
        return false;
    }
    virtual void hide_main_window_for_tray_()
    {
    }
    virtual void show_main_window_for_tray_(const std::string& /*token*/)
    {
    }

    // Look up the bare shortcode (no surrounding colons) for an mxc:// URI
    // by scanning cached_emoticons_. Used by the MSC4027 reaction path so
    // image-reaction chips can be rendered as `:shortcode:` and the chip-
    // re-tap toggle can carry the shortcode out on the wire. Returns an
    // empty string when the mxc isn't in any of the user's emoticon packs.
    std::string shortcode_for_mxc_(const std::string& mxc) const;

    // The shortcode-popup candidate list for a composer showing `room_id`
    // (personal pack + that room's own pack + every ancestor space's own
    // pack + every subscribed room's pack — same visibility rule as
    // views::order_picker_packs, via views::is_pack_picker_visible, but
    // without the picker-tab ordering since shortcode lookup ranks by text
    // match). Computed fresh per call (cheap: at most a few hundred
    // entries, plus a small parent_spaces_for_room_ scan) since different
    // open composers — main window vs. each pop-out — may be showing
    // different rooms; RoomWindowBase::shell_emoticons_() calls this with
    // its own persistent room_id_, not the main window's current_room_id_.
    std::vector<tesseract::ImagePackImage> emoticons_for_room_(const std::string& room_id) const;

    // Per-shell media-prefetch for one row. Default = ensure_row_media_.
    // Qt6 overrides to also record decode-size hints (mediaImageSizes_).
    // Pass fetch_avatars=false when processing a bulk room/thread snapshot so
    // that sender avatars are fetched lazily (only for the visible rows) instead
    // of for the entire history.
    virtual void prep_row_media_(const Event& ev, bool fetch_avatars = true)
    {
        ensure_row_media_(ev, fetch_avatars);
    }
    // Concrete: only the active account's prefs set the pending restore room.
    virtual void handle_account_prefs_updated_ui_(std::string user_id, std::string json);
    // MSC4278: re-read the global media-preview config into the Settings
    // mirror (active account only) and refresh gating + room list.
    virtual void handle_media_preview_config_updated_ui_(std::string user_id, std::string json);
    // MSC4262: own global profile changed during sync (e.g. edited on another
    // device). Active account only: applies name/avatar when delivered and
    // re-fetches the extended profile (tz, status, pronouns, bio).
    void handle_own_profile_changed_ui_(std::string user_id,
                                        std::optional<std::string> display_name,
                                        std::optional<std::string> avatar_url);
    // Callback from media_preview_config_async: parse config_json and apply.
    void handle_media_preview_config_fetched_ui_(std::uint64_t request_id, std::string config_json);
    // Callback from room_media_preview_override_async: store override, fetch media.
    void handle_room_preview_override_ready_ui_(std::uint64_t request_id,
                                                std::string override_json);
    // Callback from on_room_media_preview_override_updated: fires when
    // room_media_preview_override_async's background network verification
    // (see its Rust doc) disagrees with the fast local-cache value it
    // already returned via handle_room_preview_override_ready_ui_ — pushes
    // the corrected value here, moments after the initial (possibly stale)
    // one.
    virtual void handle_room_media_preview_override_updated_ui_(std::string user_id,
                                                                std::string room_id,
                                                                std::string override_json);
    // Callback from fetch_room_security_state_async: push the already-typed
    // state into room_view_'s RoomSettingsView via set_security_state, if
    // that view is still open and showing the room this request was for.
    void handle_room_security_state_ready_ui_(std::uint64_t request_id,
                                              tesseract::RoomSecurityState state);
    // Callback from set_or_delete_profile_field_async.
    void handle_profile_field_result_ui_(std::uint64_t request_id, std::string key, bool ok,
                                         std::string message);
    // Fetch the first (or, with `next_page`, the next) page of rooms shared with
    // `user_id` into `panel`. Hides the section for our own user and when the
    // server lacks MSC2666.
    void fetch_mutual_rooms_async_(const std::string& user_id, views::UserProfilePanel* panel,
                                   bool next_page,
                                   const std::shared_ptr<AccountSession>& session = {});
    // Callback from get_mutual_rooms_async: resolve the room ids against rooms_
    // (unknown ones are skipped) and hand the list to the requesting panel.
    void handle_mutual_rooms_ready_ui_(std::uint64_t request_id, std::string json);
    // Callback from get_extended_profile_async / resolve_user_profile_async.
    // Dispatches to panel (user panel), resolve map (quick-switcher), or own
    // profile based on which pending map contains request_id.
    void handle_extended_profile_ready_ui_(std::uint64_t request_id, std::string profile_json);
    // A message worth a notification arrived. Nothing is shown when the user
    // is already looking at that room (the main window on screen, focused,
    // showing that room of that account). Otherwise the OS is asked for
    // attention if the window isn't focused, and the notification is delivered.
    virtual void handle_notification_ui_(std::string user_id, std::string room_id,
                                         std::string room_name, std::string sender,
                                         std::string body, bool is_mention,
                                         std::vector<uint8_t> avatar_bytes,
                                         std::vector<uint8_t> image_bytes, std::string event_id);
    // True while the main window is the active window. Default: false (so a
    // shell that does not say never suppresses a notification).
    virtual bool is_main_window_focused_() const
    {
        return false;
    }
    // A notification arrived while the main window is not focused: flash the
    // taskbar, bounce the dock icon, and so on. Default: nothing.
    virtual void request_notification_attention_()
    {
    }
    // Show `n` for `user_id`. Default: that account's notifier, if it has one.
    virtual void deliver_notification_(const std::string& user_id,
                                       const tesseract::Notification& n);

    // Called on the UI thread when a locally generated waveform is ready for
    // a voice message that arrived without MSC1767 waveform data. Each shell
    // overrides to call room_view_->message_list()->update_voice_waveform().
    // Concrete: if the waveform is for the displayed room, push it to the
    // message list. Same for every shell, so implemented in the base.
    virtual void handle_voice_waveform_ready_ui_(std::string room_id, std::string event_id,
                                                 std::vector<std::uint16_t> waveform);

    // ── MatrixRTC call event hooks ────────────────────────────────────────────
    // Called on the UI thread by EventHandlerBase after marshalling.
    // Default ShellBase implementations update call_session_ state.
    // Layer 5 shells override to update the call banner / CallOverlay.

    // A call-member event arrived. The call banner is driven by room state, so
    // this only re-evaluates it (see refresh_call_banners_()).
    virtual void handle_rtc_invitation_ui_(std::string room_id, std::string slot_id,
                                           std::string caller_user_id, std::string call_intent,
                                           std::uint64_t lifetime_ms,
                                           std::string notification_event_id);
    virtual void handle_rtc_participant_joined_ui_(std::uint64_t session_id,
                                                   RtcParticipantInfo info);
    virtual void handle_rtc_participant_left_ui_(std::uint64_t session_id,
                                                 std::string participant_id);
    virtual void handle_rtc_participant_updated_ui_(std::uint64_t session_id,
                                                    RtcParticipantInfo info);
    virtual void handle_rtc_session_ended_ui_(std::uint64_t session_id, std::string reason);
    // Whether an SDK call event (id, and account when tagged) belongs to the
    // call we are in now, not to an earlier one or another account's.
    bool is_current_call_event_(std::uint64_t session_id) const;
    // Decoded, pre-multiplied BGRA video frame from a remote participant.
    // bgra was pre-converted from RGBA on the worker thread in EventHandlerBase;
    // the shared_ptr allows zero-copy handoff to ParticipantTile.
    virtual void handle_rtc_video_frame_ui_(std::uint64_t session_id,
                                            const std::string& participant_id, std::uint32_t width,
                                            std::uint32_t height,
                                            std::shared_ptr<std::vector<std::uint8_t>> bgra);

    void note_local_participant_(const RtcParticipantInfo& info);
    void clear_world_();
    // The SDK call start; a seam so tests can drive start_call without a homeserver.
    virtual RtcStartResult rtc_start_call_(const std::string& room_id, const std::string& slot_id,
                                           bool audio_only);
    // The send tick: while a call is up and the world is available, every 50 ms offers
    // the world scripts' frames to the call. Idempotent; stopped by end/session end.
    void start_world_send_tick_();
    void stop_world_send_tick_();
    void world_send_tick_(std::uint64_t gen);
    // Once per process, after the first sign-in/restore: asks the engine whether it can draw
    // here (off the UI thread) and advertises the capability accordingly.
    void start_world_probe_();
    // The 3D world is offered to calls: the engine works here AND the user turned "Enable 3D
    // calls" on. A change of either applies from the next call.
    bool world_effective_() const;
    // Tells the client what world_effective_() is now (the next call's membership reads it).
    void push_world_availability_();
    // Stops the engine of the current call overlay (the choice of World stays).
    void deactivate_world_();
    // A 3D call world frame, already accepted by the SDK. Handed to the world's scripts.
    virtual void handle_rtc_world_frame_ui_(std::uint64_t session_id,
                                            const std::string& participant_id,
                                            std::vector<std::uint8_t> payload);

    // Screen share frame from a remote participant. Routed to the call overlay
    // using participant_id + ":screen" as the tile key.
    virtual void handle_rtc_screen_frame_ui_(std::uint64_t session_id,
                                             const std::string& participant_id, std::uint32_t width,
                                             std::uint32_t height,
                                             std::shared_ptr<std::vector<std::uint8_t>> bgra);

    // Start/stop local screen capture and the LiveKit screen track.
    void start_screen_share_();
    // Test seam for the platform capture backend.
    virtual std::unique_ptr<tk::ScreenCapture> make_screen_capture_();
    void stop_screen_share_();
    // A capture ended on its own (see tk::ScreenCapture::set_failure_callback).
    // Ignored unless `serial` is the share that is currently running.
    void on_screen_capture_failed_(std::uint64_t serial);

    // Camera capture for the active call. Started when the call starts with
    // video and whenever the user turns video back on; stopped when video is
    // turned off, so the camera is released while muted and a device that
    // was busy or absent is retried from scratch on the next toggle.
    void start_call_video_capture_();
    void stop_call_video_capture_();
    // UI thread: the camera failed (absent, busy, denied, died mid-call).
    // Drops the capture, mutes the video track, flips the overlay's video
    // button to off, and tells the user why.
    void handle_call_video_error_(tk::VideoCapture::Error err);

    // Fetch the device's current OS location (tk::LocationProvider) and send
    // it to `room_id` as an m.location event. Called from each shell's
    // on_location hook when the user accepts /location. Reports failure via
    // show_status_message_; sends immediately on success, no confirmation.
    void send_current_location_(std::string room_id,
                                const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Final step of start_screen_share_(): configures and starts the capture
    // object with the chosen source, then wires it to the live session.
    // Called either directly (single source) or from the picker callback.
    // Arms the capture once the track is published. `serial` is the value of
    // screen_share_serial_ at the start; a stop since then changed it.
    void finish_screen_share_start_(std::uint64_t serial, const std::string& source_id,
                                    std::unique_ptr<tk::ScreenCapture> cap,
                                    const Result& published);
    void do_start_screen_share_(const std::string& source_id,
                                std::unique_ptr<tk::ScreenCapture> cap);

    // Thread-safe entry point for incoming PCM audio from the worker thread.
    // AudioPlayback::push_frame() is documented thread-safe; the mutex protects
    // the call_audio_output_ pointer itself from concurrent reset on teardown.
    // Audio of any session but the current call's is dropped: the previous
    // call's room stays connected for a few seconds after a hang-up and must
    // not play into the call that replaced it.
    void push_call_audio_bgnd_(std::uint64_t session_id, const std::int16_t* samples,
                               std::size_t sample_count, std::uint32_t sample_rate,
                               std::uint32_t num_channels);
    // Factory hook: each concrete shell returns its platform audio output sink.
    // Returns nullptr on platforms where playback is not yet implemented.
    virtual std::unique_ptr<tk::AudioPlayback> make_call_audio_output_() = 0;

    // Factory hook: each concrete shell creates a plain secondary top-level
    // window hosting `root`. Default: null (feature unavailable on that shell).
    virtual AuxWindowBase* create_aux_window_(std::string /*title*/,
                                              std::unique_ptr<tk::Widget> /*root*/, int /*width*/,
                                              int /*height*/)
    {
        return nullptr;
    }

    // Factory hook: each concrete shell creates its call pop-out window.
    virtual CallWindowBase* create_call_window_() = 0;

    // Returns the single active CallOverlayWidget regardless of mode
    // (Popout → call_window_, Docked/DockedExpanded/Floating → main_app_).
    views::CallOverlayWidget* active_call_overlay_() const;

    // Tear down the current overlay, switch to the requested mode, remount,
    // rewire all callbacks, and persist the new mode to Settings.
    void on_call_overlay_mode_requested_(views::CallOverlayWidget::Mode m, bool persist = true);

    // Persist the new float position to Settings and request relayout.
    void on_call_float_position_changed_(float x, float y);

    // Resolve the user's persisted CallOverlayMode setting into a Mode, the
    // same mapping start_call() uses to pick the initial mode. Shared so
    // handle_call_room_navigation_()'s auto-restore-from-Floating path
    // restores the user's real preference rather than a hardcoded Docked.
    static views::CallOverlayWidget::Mode overlay_mode_from_settings_();

    // Called from after_active_room_changed_() on every room switch. Drives
    // auto-join (first switch into a call room), auto-leave-and-join
    // (switching directly between an active call and another call room),
    // and the auto-float/auto-restore transition (switching away from /
    // back to the room hosting the active call).
    void handle_call_room_navigation_();

    // Opens room_id's pre-call lobby (camera preview + mic/cam toggles +
    // Join/Cancel) instead of joining directly — the single seam every
    // "start a call" entry point (auto-join, the call banner, the header
    // call button, LeaveAndJoin) now goes through.
    void request_call_(const std::string& room_id, const std::string& slot_id = "call#default",
                       views::CallType type = views::CallType::Video);

    // Overlay configuration that must survive mode switches (docked ↔ floating ↔
    // popout). Initialised at call start; each remount reads from this struct
    // rather than re-deriving state from scattered sources.
    using CallOverlayState = views::CallOverlayWidget::OverlayState;

protected:
    std::unique_ptr<CallSession> call_session_;
    // The local participant's id in this call; empty until its info arrives.
    std::string world_local_id_;
    // The engine works on this machine (set by the probe, which only runs once "Enable 3D calls"
    // is on; never true without the engine).
    bool world_available_ = false;
    // Whether THIS call advertised the world (world_available_ when it started). A probe that
    // finishes mid-call changes the next call, not this one: no toggle, no send tick.
    bool call_world_offered_ = false;
    bool world_probe_started_ = false;
    bool world_tick_running_ = false;
    std::uint64_t world_tick_gen_ = 0;
    // The room's world: loads it when the call overlay puts the world on screen (engine builds
    // only; created on first use, then lives as long as the shell).
    void world_wanted_();
    void ensure_world_loader_();
    // The world view's button bar (Import, Export): installed on the call overlay when it is
    // mounted; Import is enabled while the user may set the call room's world.
    void install_world_actions_();
    void refresh_world_actions_();
    void world_import_(bool zip);
    void world_export_();
    // Runs `work` (the blocking pack/upload/download/extract) off the UI thread behind the busy
    // dialog, then shows its result: `work` returns whether it worked and puts the text to show
    // (the failure reason, or what was done) in its argument.
    void run_world_transfer_(std::string busy_title, std::function<bool(std::string&)> work,
                             std::string success_title);
    std::shared_ptr<views::world::WorldLoader> world_loader_;
    std::shared_ptr<WorldTrustStore> world_trust_;
    // The question of world_loader_ the consent dialog shows now (0: none). A token, not a flag:
    // opening a question dismisses the previous one, and that dismissal must not clear this one.
    std::uint64_t world_consent_token_ = 0;
    std::uint64_t world_consent_seq_ = 0;
    // Test seams: what the loader's blocking services, extraction and worker are (unset in
    // production).
    struct WorldLoadSeams
    {
        std::function<RoomWorldRead(const std::string&)> room_world;
        std::function<Result(const RoomWorld&, std::vector<std::uint8_t>&)> download;
        std::function<bool(const std::string&)> sender_verified;
        // Whether the user may set the call room's world (the Import entries of the bar).
        std::function<bool(const std::string&)> can_set_room_world;
        std::function<WorldBundleExtract(const std::vector<std::uint8_t>&, const std::string&)>
            extract;
        std::function<void(std::function<void()>, std::function<void()>)> run_async;
    };
    std::optional<WorldLoadSeams> world_seams_for_test_;
    // The call is over: pending loads and an open consent question are void.
    void cancel_world_load_();
    // Test seam: runs in on_call_overlay_mode_requested_ after the old overlay's world view is
    // stopped and before it is torn down.
    std::function<void(views::CallOverlayWidget&)> call_overlay_teardown_hook_;
    // The account the live call runs on. Capture threads push frames through
    // this, not through client_, which the UI thread re-points on switch and
    // clears on sign-out. It expires with the account, so frames stop then.
    std::weak_ptr<AccountSession> call_account_;
    std::unique_ptr<tk::VideoCapture> call_video_capture_;
    // Bumped per start_call_video_capture_(); error callbacks posted by an
    // older capture compare against it and drop themselves.
    std::uint64_t call_video_capture_gen_ = 0;
    std::unique_ptr<tk::ScreenCapture> screen_capture_;
    // Bumped for each share started, so a failure from an earlier capture
    // cannot stop the one that replaced it.
    std::uint64_t screen_share_serial_ = 0;
    bool screen_share_starting_ = false; // publishing, on a worker
    std::unique_ptr<tk::LocationProvider> location_provider_;
    // Background worker that fills in screen-picker tile thumbnails (see
    // start_screen_share_()). Joined before starting a new one and in
    // ~ShellBase() — it captures `this` (for post_to_ui_alive_), so it must
    // not be allowed to outlive the object the way a detached thread could.
    std::thread screen_thumb_worker_;
    // Guarded by call_audio_mutex_: accessed by worker threads via
    // push_call_audio_bgnd_() and reset on the UI thread at call teardown.
    std::mutex call_audio_mutex_;
    std::unique_ptr<tk::AudioPlayback> call_audio_output_;
    // The session id of the call whose audio may be played (0: none). Set when
    // the call's session is created and cleared when it ends; read by the
    // audio worker thread, so atomic.
    std::atomic<std::uint64_t> call_audio_session_id_{0};
    std::unique_ptr<CallWindowBase> call_window_;
    CallOverlayState call_overlay_state_;
    // Participants of this call already reported as not having joined it.
    std::set<std::string> call_strangers_warned_;
    // Someone on the media server who hasn't joined the call in the room can
    // hear us: turn our mic, camera and screen share off and ask what to do.
    void warn_of_call_stranger_(const RtcParticipantInfo& info);
    // True iff Tesseract (not the user) forced Floating mode because the
    // user navigated away from the active call's room. Lets
    // handle_call_room_navigation_() tell "returning to a room we auto-
    // floated away from" apart from "the user deliberately chose Floating,"
    // so only the former auto-restores Docked/DockedExpanded.
    bool call_auto_floated_ = false;
    // Room id handle_call_room_navigation_() was called for before rooms_
    // knew about it (e.g. a call room just created via CreateRoomView), so
    // its is_call_room was unknown. The next rooms update that does know it
    // re-runs the navigation once and clears this. Empty = nothing pending.
    std::string pending_call_room_nav_id_;
    // The "call in progress" banner is a state of the room: shown while the
    // room has live call members and this client is not in that call. Applies
    // the rule to the main window's room view and every pop-out.
    void refresh_call_banners_();
    void refresh_call_banner_(views::RoomView* rv, const std::string& room_id);
    // Names and avatar URLs of a room's call members, rebuilt only when the
    // member list changes (get_room_members can be large).
    struct CallBannerRoster
    {
        std::vector<std::string> ids;
        std::vector<std::pair<std::string, std::string>> names;   // user id, display name
        std::unordered_map<std::string, std::string> avatar_urls; // user id -> mxc
    };
    std::unordered_map<std::string, CallBannerRoster> call_banner_rosters_;
    // The unanswered call invites per (account, room): shown as a Decline button
    // on the call banner until they expire, are declined, or the user joins the
    // call. The account is part of the key because two accounts can share a
    // room (the same room id), and each has its own invites. A DM call is
    // signalled twice (a legacy ring under slot "call#default" and a MatrixRTC
    // invite), so a room keeps every active invite by event id and a
    // cancellation removes only its own.
    struct PendingCallInvite
    {
        std::string event_id;
        std::string slot_id;
        std::string caller;
        std::chrono::steady_clock::time_point expires;
    };
    using CallInviteKey = std::pair<std::string, std::string>; // account, room
    std::map<CallInviteKey, std::vector<PendingCallInvite>> pending_call_invites_;
    // Most invites kept across every room and account; when more arrive the
    // soonest to run out is dropped, so a flood cannot grow the table.
    static constexpr std::size_t kMaxPendingCallInvites = 32;
    void decline_pending_call_invite_(const std::string& room_id);
    // The event ids a Decline answers: every given invite, MatrixRTC ones first.
    static std::vector<std::string>
    call_invite_decline_targets_(const std::vector<PendingCallInvite>& invites);
    // The users the call banner lists for a room: its call members, or else
    // the callers of its pending invites.
    static std::vector<std::string> call_banner_ids_(const RoomInfo* room,
                                                     const std::vector<PendingCallInvite>& invites);
    // The invites the banner stands for: those whose caller it lists. Only
    // these show Decline and are answered by it.
    static std::vector<PendingCallInvite>
    call_invites_shown_by_banner_(const std::vector<std::string>& banner_ids,
                                  const std::vector<PendingCallInvite>& invites);
    // Drop expired invites everywhere, then the soonest-to-expire ones beyond
    // kMaxPendingCallInvites (never `keep_event_id`).
    void trim_pending_call_invites_(const std::string& keep_event_id);
    // Forget an account's invites (it signed out or was removed).
    void drop_call_invites_of_account_(const std::string& uid);
    // Forget the invites (and banner rosters) of rooms the account no longer has.
    void drop_call_invites_of_missing_rooms_(const std::string& uid,
                                             const std::vector<RoomInfo>& rooms);
    // Display names and avatar URLs of the active call room's members for the
    // call overlay's per-participant providers, which run on every paint.
    // Rebuilt at most once per kCallOverlayRosterMaxAge, or when the call's
    // room changes; a joiner's name or avatar appears within that window.
    struct CallOverlayRoster
    {
        std::string room_id;
        std::chrono::steady_clock::time_point built_at;
        std::unordered_map<std::string, std::pair<std::string, std::string>>
            people; // user id -> (name, avatar mxc)
    };
    CallOverlayRoster call_overlay_roster_;
    const CallOverlayRoster& call_overlay_roster_for_(const std::string& room_id);

    // Install the platform screen-lock probe (called once by the concrete
    // shell at startup, mirroring the per-account INotifier injection).
    void set_screen_lock_(std::unique_ptr<IScreenLock> sl)
    {
        if (sl)
        {
            screen_lock_ = std::move(sl);
        }
    }

    // Platform "launch at login" registration for the General settings tab.
    // Defaults to the safe Null impl until the concrete shell installs a
    // real one via set_autostart_(); tests/headless builds keep the Null
    // impl and simply can't enable autostart, which is correct for them.
    std::unique_ptr<IAutostart> autostart_ = std::make_unique<NullAutostart>();

    // Install the platform autostart impl (called once by the concrete
    // shell at startup, mirroring set_screen_lock_() above).
    void set_autostart_(std::unique_ptr<IAutostart> autostart)
    {
        if (autostart)
        {
            autostart_ = std::move(autostart);
        }
    }

    // Settings → General → "Launch at login": attempts the OS-level
    // registration/unregistration for the stored value; the persisted bool is
    // only a bookkeeping cache of the OS state (used for early-startup gating,
    // see launch_args.h). On failure, the OS state is left untouched and the
    // actual queried state is re-pushed to the checkbox (and the cache) so the
    // UI never shows a value the OS didn't accept.
    void apply_launch_at_login_()
    {
        auto& s = tesseract::Settings::instance();
        if (!autostart_->set_enabled(s.launch_at_login))
        {
            s.launch_at_login = autostart_->is_enabled();
            on_launch_at_login_pref_ui_(s.launch_at_login);
        }
    }

    // Query the real OS "launch at login" state and push it into the
    // General-tab checkbox. Called each time the Settings view opens so the
    // checkbox self-heals if Settings::launch_at_login (the bookkeeping cache
    // load_persisted_settings() seeds it from) drifted — e.g. the user removed
    // the login item outside the app. IAutostart::is_enabled() can be a
    // synchronous OS/IPC call (macOS SMAppService round-trips to smd), so it
    // runs on the worker pool rather than blocking the UI thread mid-open.
    // autostart_ is installed once at startup and never reassigned, and the
    // pool is drained before ~ShellBase, so the raw `this` capture is safe.
    void refresh_launch_at_login_pref_()
    {
        run_async_(
            [this]
            {
                const bool enabled = autostart_->is_enabled();
                post_to_ui_alive_(
                    [this, enabled]
                    {
                        on_launch_at_login_pref_ui_(enabled);
                    });
            });
    }

    // Push the actual OS launch-at-login state into the Settings General
    // checkbox (after a failed apply_launch_at_login_() or a refresh).
    void on_launch_at_login_pref_ui_(bool enabled);

    // Whether a system tray icon currently exists. Each shell overrides this
    // to report its own ITrayIcon::is_available(); the default says no, which
    // matches a headless/test build with no tray.
    virtual bool tray_available_() const
    {
        return false;
    }

    // Called by push_tray_available_ui_() to forward into the Settings view.
    void on_tray_available_ui_(bool available);

    // Push the live tray-availability state into Settings → General so the
    // close-action dropdown can drop "hide to tray" on a machine without one,
    // and resolve an already-stored HideToTray to Quit. Without this the app
    // could persist a choice whose only outcome — hiding with no way back —
    // is impossible on that system.
    void push_tray_available_ui_()
    {
        const bool available = tray_available_();
        auto& s = tesseract::Settings::instance();
        if (!available && s.close_action == tesseract::Settings::CloseAction::HideToTray)
        {
            s.close_action = tesseract::Settings::CloseAction::Quit;
            s.save_to_disk(tesseract::config_dir());
        }
        on_tray_available_ui_(available);
    }

    // Centralised notification-image privacy gate. Each shell calls this
    // when building the Notification: the message picture is shown only
    // when previews are enabled in settings AND the screen is unlocked.
    // Room avatars are intentionally NOT gated (low-sensitivity room
    // metadata). Returns true → keep image_bytes; false → clear it.
    bool notification_image_allowed_() const
    {
        return tesseract::Settings::instance().notification_image_previews &&
               !(screen_lock_ && screen_lock_->is_locked());
    }

    // Apply all notification-content privacy gates in-place. Call from
    // handle_notification_ui_() before constructing the Notification.
    // Combines:
    //   - image-preview gate (clears image_bytes when disabled / locked)
    //   - hide-content toggle (replaces sender/room/body with generic
    //     strings and clears both avatar_bytes and image_bytes)
    void apply_notification_redaction_(std::string& sender, std::string& room_name,
                                       std::string& body, std::vector<uint8_t>& avatar_bytes,
                                       std::vector<uint8_t>& image_bytes) const
    {
        if (!notification_image_allowed_())
        {
            image_bytes.clear();
        }
        if (tesseract::Settings::instance().notification_hide_content)
        {
            sender = "Tesseract";
            room_name.clear();
            body = tk::tr("New message");
            avatar_bytes.clear();
            image_bytes.clear();
        }
    }
    // Called by a platform notifier's activation/response callback when the
    // user submitted inline reply text from an OS notification.
    void submit_room_send_(const std::shared_ptr<AccountSession>& sess, const std::string& room_id,
                           const std::string& preview_body, SendPipeline::Send send);

    // Push send_pipeline_'s per-room busy state to every visible composer
    // (main pane + pop-outs), keyed by the room each one currently shows.
    void refresh_send_busy_ui_();

    void send_notification_reply_(std::string user_id, std::string room_id, std::string event_id,
                                  std::string text);

    // The window an OS-notification click for `user_id` belongs to: the window
    // that owns the account (dedicated), else any window already showing it,
    // else `this`. The notifier lives on the shared AccountSession, so the
    // window that installed it is not necessarily the one to act.
    ShellBase* notification_target_window_(const std::string& user_id);

    // Notifier click handler shared by every shell: routes to
    // notification_target_window_, switches that window to the account only if
    // needed, hands it the platform activation token, and navigates it to the
    // room. When `event_id` (the message the notification was for) is a thread
    // reply, the thread is then opened in whichever pane shows the room.
    void on_notification_clicked_(const std::string& user_id, std::string room_id,
                                  std::string event_id, std::string token);

    // Resolve `event_id`'s thread root off the UI thread (event cache, then the
    // homeserver) and, if it is a thread reply, open that thread in the
    // room's pane.
    void open_notification_thread_(const std::string& room_id, const std::string& event_id);
    // UI-thread step: open `thread_root` in the pop-out showing `room_id`, else
    // in the main pane if it is the current room. No-op if neither shows it.
    void open_thread_in_visible_pane_(const std::string& room_id, const std::string& thread_root);

    // Platform hook run on the click's target window before navigation:
    // stash the focus token (Wayland xdg-activation) or restore/raise the
    // window. Default does nothing.
    virtual void activate_for_notification_(const std::string& /*token*/)
    {
    }

    // Builds a synthetic failure Notification (reusing the account's
    // existing INotifier::notify(), same as any other notification) to tell
    // the user a quick reply didn't go out. `reason` is the already-
    // localized detail shown as the notification body.
    void notify_reply_failed_(const std::string& user_id, const std::string& room_id,
                              std::string reason);

    // Show `msg` in the platform status bar for `auto_clear_ms` milliseconds,
    // then restore the sync-status text.
    void show_status_message_(std::string msg, int auto_clear_ms = 4000, bool allow_links = false);

    // Segment a status message for the shells' status-bar renderers: links only
    // when the current message opted in (status_message_allows_links_), else a
    // single plain segment. Shells call this instead of parse_status_links so
    // the opt-in gate lives in one place.
    std::vector<tesseract::StatusSegment> parse_status_message_(const std::string& msg) const;
    // Set on the UI thread by show_status_message_ immediately before
    // on_show_status_message_ui_ runs (its only caller), so reading it there is
    // race-free.
    bool status_message_allows_links_ = false;

    // Called by show_status_message_ on the UI thread to display the message.
    virtual void on_show_status_message_ui_(const std::string& /*msg*/)
    {
    }
    // Called when the auto-clear timer fires to restore normal sync status.
    virtual void on_restore_status_ui_()
    {
    }
    // True while a persistent status override is showing; shells check this
    // in refresh_sync_status_() to avoid overwriting it with "Connected".
    bool has_status_override_() const
    {
        return status_override_active_;
    }

    // Called after push_room_list_state_() — shell refreshes its sync-status display.
    virtual void on_room_list_state_ui_()
    {
    }

    // Trigger a one-shot background update check once sync first reaches the
    // Running state. Guarded internally so repeated calls are safe.
    void trigger_update_check_();
    // Called whenever last_inflight_ or last_room_list_state_ changes so the
    // status-bar dot can be repainted with the new combined request count.
    virtual void on_inflight_ui_()
    {
    }

    // True when the inflight ring animation should be running (count >= 2).
    bool inflight_needs_anim_() const
    {
        return inflight_total_() >= 2u;
    }

    // Current rotation phase in [0,1) for the inflight ring.
    float inflight_spin_phase_() const
    {
        return spin_accum_phase_;
    }

    // Advance the ring phase accumulator. Call on every animation tick and
    // whenever the inflight count changes so the phase stays continuous.
    void spin_tick_(std::int64_t now_ms)
    {
        if (spin_last_tick_ms_ > 0 && inflight_needs_anim_())
        {
            const float dt = static_cast<float>(now_ms - spin_last_tick_ms_);
            spin_accum_phase_ = std::fmod(
                spin_accum_phase_ + dt * tk::inflight_revs_per_ms(inflight_total_()), 1.0f);
        }
        spin_last_tick_ms_ = now_ms;
    }

    // Combined in-flight count: extra requests + 1 for the sync long-poll
    // when it is running. Used by both the color helper and tooltip text.
    std::uint32_t inflight_total_() const
    {
        const bool sync_on = last_room_list_state_ == RoomListState::Running ||
                             last_room_list_state_ == RoomListState::Recovering;
        return last_inflight_ + (sync_on ? 1u : 0u);
    }

    // Tooltip text for the in-flight dot: the request count, the media / fetch /
    // send queue depths and, in debug builds, the URLs in flight.
    std::string inflight_tooltip_text_() const;

    // Returns the color for the in-flight dot. Green ≤1 (sync only), amber
    // 2–10 (extra activity), red >10 (heavy load).
    tk::Color inflight_dot_color_() const
    {
        const std::uint32_t total = inflight_total_();
        if (current_theme_.high_contrast)
        {
            const auto& pal = current_theme_.palette;
            if (total <= 1u)
            {
                return pal.presence_online;
            }
            if (total <= 10u)
            {
                return pal.presence_unavailable;
            }
            return pal.destructive;
        }
        if (total <= 1u)
        {
            return tk::Color::rgb(0x40BF4D); // green
        }
        if (total <= 10u)
        {
            return tk::Color::rgb(0xF2B21A); // amber
        }
        return tk::Color::rgb(0xE03838); // red
    }

    // Queue depth helpers for the in-flight tooltip.
    size_t pool_pending_count_() const
    {
        return pool_.pending_count();
    }
    size_t mut_pool_pending_count_() const
    {
        return mut_pool_.pending_count();
    }
    size_t pending_media_count_() const
    {
        return pending_media_.size();
    }

    // Wire both worker pools to re-fire on_inflight_ui_() on every queue-depth
    // change. Call once from each shell's setup, after the UI is constructed.
    void init_pool_callbacks_();

    /// Called on the UI thread after `server_info_` has been populated: pushes
    /// it into the open settings view and the room header, then relayouts.
    /// Virtual only so test doubles can observe it.
    virtual void on_server_info_ready_ui_();

    /// Called on the UI thread after `own_extended_profile_` has been
    /// refreshed: pushes it into the open settings view and relayouts it.
    /// Virtual only so test doubles can observe it.
    virtual void on_own_extended_profile_ready_ui_();

    /// Single UI-thread entry point for "own_extended_profile_ changed":
    /// pushes the MSC4426 status into the shared sidebar strip, then fires
    /// `on_own_extended_profile_ready_ui_()`. Call this instead
    /// of the virtual directly.
    void notify_own_extended_profile_changed_()
    {
        push_own_status_to_strip_();
        on_own_extended_profile_ready_ui_();
    }
    /// Push `own_extended_profile_`'s status into the sidebar `UserInfo`,
    /// along with whether the server can store one (hides the placeholder).
    /// Shared — no per-shell code needed. Safe before `main_app_` is set.
    void push_own_status_to_strip_();

    /// Open the platform settings UI. Overridden by each shell to forward to
    /// its own open-settings method; default no-op (mirrors
    /// `refresh_user_strip_()`).
    virtual void open_app_settings_ui_()
    {
    }
    /// Return from the settings UI to the main content. Counterpart of
    /// `open_app_settings_ui_()`; shells forward to their existing
    /// "show main content" path. Default no-op.
    virtual void close_app_settings_ui_()
    {
    }
    /// Give the login view a freshly built pending-login `Client`
    /// (`reset_pending_login_client_()`), so a proxy change made from the login
    /// screen reaches the HTTP client its sign-in will use. Must only swap the
    /// client: Settings is open on top of the login view, so it must not
    /// refocus or re-run anything there (the homeserver check is re-run by
    /// `take_login_recheck_()` once the login view is shown again). Default no-op.
    virtual void rebind_login_client_ui_()
    {
    }
    /// Open settings and land on the Account tab — wired to the sidebar
    /// status line's `on_status_clicked`.
    void open_settings_to_account_tab_();
    /// Open settings from the login screen (no account yet): the settings
    /// view shows only the account-independent tabs, and leaving it returns
    /// to the login view rather than the main content.
    void open_settings_from_login_();
    /// True while settings was opened from the login screen. Shells pass it
    /// to `SettingsView::set_signed_out_mode` when showing settings.
    bool settings_from_login_() const
    {
        return settings_opened_from_login_;
    }
    /// True once (then cleared) if the login view's client was replaced while
    /// Settings was open, i.e. its homeserver check should be re-run now that
    /// the login view is back on screen.
    bool take_login_recheck_()
    {
        const bool v = login_recheck_pending_;
        login_recheck_pending_ = false;
        return v;
    }
    /// Returns whether settings was opened from login and clears the flag.
    /// Shells call it on every "leave settings" path: true → show the login
    /// view again, false → show the main content.
    bool take_settings_from_login_()
    {
        const bool v = settings_opened_from_login_;
        settings_opened_from_login_ = false;
        settings_closed_to_login_ = v;
        return v;
    }

#ifdef TESSERACT_SCREENSHOT_MODE_ENABLED
    /// Screenshot mode: seed shell state and the shared views from the
    /// fixture and start serving its local media files. `factory` is unused.
    bool seed_screenshot_fixture_([[maybe_unused]] tk::CanvasFactory& factory);
    /// Screenshot mode: build the scene table and start capturing through
    /// `host`, which must outlive the run.
    void start_screenshot_director_(screenshot::ScreenshotHost& host, std::string prefix,
                                    int settle_ms = 300);

private:
    std::vector<screenshot::Scene> make_screenshot_scenes_();

    screenshot::Fixture screenshot_fixture_;
    std::unique_ptr<screenshot::ScreenshotDirector> screenshot_director_;

    // Set once the fixture is seeded; mxc://<absolute path> URLs are then read
    // from disk instead of fetched.
    bool screenshot_local_media_ = false;
    bool screenshot_local_media_url_(const std::string& url) const;
    // Reads the file for `url` on the io pool and completes request `request_id`
    // with its bytes. False (nothing done) when `url` is not a served local file.
    bool serve_screenshot_media_(std::uint64_t request_id, const std::string& url);

protected:
#else
    static bool screenshot_local_media_url_(const std::string&)
    {
        return false;
    }
    static bool serve_screenshot_media_(std::uint64_t, const std::string&)
    {
        return false;
    }
#endif

#ifdef TESSERACT_SMOKE_MODE_ENABLED
    /// Smoke mode (CI): drive the real shell through login, room open,
    /// receive and send against a homeserver, then exit through `host`.
    /// Inputs come from the TESSERACT_SMOKE_* environment
    /// variables; `result_path` receives the result JSON. `host` must outlive
    /// the run.
    void start_smoke_director_(smoke::SmokeHost& host, std::string result_path);
    /// Records what the timeline handlers deliver so the run can see the
    /// received and echoed messages.
    void smoke_observe_(const std::string& room_id, const Event& ev);

private:
    struct SmokeSeen
    {
        std::string room_id;
        std::string sender;
        std::string body;
        std::string event_id;
        std::string pending_state;
    };
    std::vector<SmokeSeen> smoke_seen_;
    std::vector<std::string> smoke_needles_; // bodies worth recording
    /// `features` phase: every delivered event by id, latest state wins so an
    /// edit or redaction replaces the stored copy.
    bool smoke_record_all_ = false;
    std::map<std::string, Event> smoke_events_;
    /// Adds `event:`, `room:`, `order:` and `action:` steps for the manifest checks
    /// at `manifest_path` (ShellBase_smoke_features.cpp).
    void add_smoke_feature_steps_(std::vector<smoke::Step>& steps,
                                  const std::string& manifest_path);
    void add_smoke_room_step_(std::vector<smoke::Step>& steps, const smoke::FeatureCheck& check);
    void add_smoke_order_step_(std::vector<smoke::Step>& steps, const smoke::FeatureCheck& check);
    /// An `action:` step: the app sends, edits, deletes, reacts or replies as a
    /// user would, then waits for the result to come back through the timeline.
    void add_smoke_action_step_(std::vector<smoke::Step>& steps, const smoke::FeatureCheck& check);
    std::unique_ptr<smoke::SmokeDirector> smoke_director_;

protected:
#else
    void smoke_observe_(const std::string&, const Event&)
    {
    }
#endif

    // ── Command-line launch actions ───────────────────────────────────────────
    // `--open-settings`, `--open-quick-switcher`, `--open-message-search` and
    // `--open-room=ID` (Windows Jump List tasks use them too), either from
    // this process's own argv or forwarded by a later launch to the running
    // instance. Shared by every shell; the shell supplies only the native
    // hooks below and calls mark_main_content_ready_() from its
    // show-main-content path.

    /// Act on `action` now, or hold it until mark_main_content_ready_() when
    /// the main UI isn't up yet (still at login / restoring). `room_id` is
    /// used only for LaunchAction::Room.
    void dispatch_launch_action_(LaunchAction action, std::string room_id = {});
    /// The main UI (room list + room view) is showing; runs any held action.
    void mark_main_content_ready_();
    /// Navigate to `room_id` on whichever signed-in account has joined it,
    /// switching accounts if needed. When no account has it yet (restore or
    /// the first room snapshot still in flight) it stays pending and
    /// push_rooms_ retries it — no join prompt.
    void open_launch_room_(const std::string& room_id);
    /// push_rooms_ hook: re-run open_launch_room_ for a still-pending target.
    void retry_pending_launch_room_();

    /// Bring the main window to the front, un-hiding it from the tray.
    virtual void raise_main_window_ui_()
    {
    }

    // ── Sync status line ──────────────────────────────────────────────────────
    // Recompute the status line from the room-list and key-download state
    // ("Syncing rooms…", "Reconnecting…", "Downloading message keys (N)…",
    // "Connected"). "Syncing rooms…" waits 300 ms and shows only if the state is
    // still busy, so a warm restored session (Init to Running in well under
    // that) doesn't flash it. A persistent status override is left alone. Shells
    // call this when last_room_list_state_ or last_backup_state_ changes.
    void refresh_sync_status_();
    // An account just became this window's: say "Connected" at once. The room
    // list state this window last saw (Init until the first push) says nothing
    // about the new account, so refresh_sync_status_ would wrongly show it as
    // still syncing; later room-list and key-download events correct the line.
    void show_connected_status_();
    // Put `text` in the status line (the shell's native label). Default: nothing.
    virtual void show_sync_status_text_(const std::string& /*text*/)
    {
    }
    // refresh_sync_status_ kept a persistent status override on screen instead
    // of writing "Connected". Default: nothing. Qt re-shows its link label.
    virtual void on_sync_status_override_kept_()
    {
    }
    /// False once the native window behind this shell is gone (macOS: the
    /// controller was released). Shared UI-thread handlers return early then.
    virtual bool ui_ready_() const
    {
        return true;
    }
    /// Open the quick switcher / message search (launch actions, shortcuts and
    /// menus). Virtual so a test double can count the calls; the defaults are
    /// open_quick_switch_ / open_message_search_.
    virtual void open_quick_switch_ui_();
    virtual void open_message_search_ui_();

    // ── Window-level overlays (quick switcher, message search, forward
    //    picker, per-room find) ────────────────────────────────────────────
    // The open/close pairs and the Up/Down/Escape + on_close wiring
    // (wire_overlay_nav_, called from wire_main_app_widget_) are identical on
    // every shell; the platform bits are the two hooks below.
    void open_quick_switch_();
    void close_quick_switch_();
    void open_message_search_();
    void close_message_search_();
    void close_forward_picker_();
    void open_find_in_room_();
    void close_find_in_room_();
    void wire_overlay_nav_(views::MainAppWidget* app);
    /// View callbacks that behave the same on every shell (room list, tab
    /// bar, space root, room view, room preview, shortcuts). Called from
    /// wire_main_app_widget_; a shell re-assigns one afterwards only for a
    /// platform effect.
    void wire_view_callbacks_(views::MainAppWidget* app);
    /// True while the "open in a new tab / pop out" click modifier is held
    /// (Ctrl, Cmd on macOS). Defaults to is_ctrl_held_(); GTK reads the
    /// modifier its host captured from the click gesture instead.
    virtual bool click_modifier_held_() const
    {
        return is_ctrl_held_();
    }

    /// An application-scoped shortcut can fire while a pop-out room window has
    /// focus, but the overlays live in the main window: bring it forward (no-op
    /// when it already is). Default: do nothing.
    virtual void bring_main_window_forward_for_overlay_()
    {
    }
    /// An overlay closed: give keyboard focus back to the compose field (or
    /// the window).
    virtual void restore_focus_after_overlay_();

    bool main_content_ready_ = false;
    LaunchAction pending_launch_action_ = LaunchAction::None;
    std::string pending_launch_room_id_;

    /// Called on the UI thread after a set_profile_field / delete_profile_field
    /// call completes: clears the busy state and shows any error in the open
    /// settings view. Virtual only so test doubles can observe it.
    virtual void on_profile_field_result_ui_(const std::string& key, bool ok,
                                             const std::string& error);

    // Called on the UI thread after space_children_cache_ has been refreshed.
    // Each shell overrides to call refresh_room_list_().
    virtual void on_space_children_cache_ready_ui_()
    {
    }

    // Called on the UI thread after unjoined summaries for space_id arrive.
    // Each shell overrides to call refresh_room_list_().
    virtual void on_space_unjoined_summaries_ready_ui_(const std::string& /*space_id*/)
    {
    }

    // Called after handle_room_action_complete_ui_() processes a Join action.
    virtual void on_join_room_outcome_ui_(bool ok, const std::string& room_id,
                                          const std::string& message);

    // Called after handle_room_action_complete_ui_() processes a Create
    // action — the CreateRoomView-flavoured counterpart of
    // on_join_room_outcome_ui_ above. Closes the dialog and navigates to the
    // new room on success, or surfaces the failure in CreateRoomView.
    virtual void on_create_room_outcome_ui_(bool ok, const std::string& room_id,
                                            const std::string& message);

    // Fetch space children for every space in rooms_ on a worker thread and
    // post the result into space_children_cache_, then fire
    // on_space_children_cache_ready_ui_(). Idempotent w.r.t. rooms_ contents.
    void update_space_children_cache_();

    // Every space (direct and ancestor) containing `room_id`, derived by
    // repeatedly inverting space_children_cache_ (space_id -> joined
    // children): find room_id's direct parent space(s), then treat each as
    // a "room" and find *their* parent space(s), and so on, so a Space
    // nested inside another Space is included too.
    std::vector<std::string> parent_spaces_for_room_(const std::string& room_id) const;

    // Fetch MSC3266 summaries for unjoined children of space_id via the
    // worker pool. Stores in unjoined_summaries_cache_ and fires
    // on_space_unjoined_summaries_ready_ui_().
    void fetch_single_room_summary_(const std::string& space_id, const std::string& room_id);

    // Cancel in-flight unjoined-room summary fetches and drop their per-space
    // state, except for the (up to two) spaces named in `keep_a`/`keep_b` —
    // the ones the sidebar and the space-root panel are still showing. With no
    // arguments every space is cancelled.
    void cancel_unjoined_summaries_(const std::string& keep_a = {}, const std::string& keep_b = {});
    // True while `gen` is still the live generation of `space_id`'s fetches.
    bool fetch_gen_current_(const std::string& space_id, std::uint64_t gen) const;
    // Forgets all fetch state (account switch / teardown). Does not touch the
    // room-keyed retry backoff.
    void reset_unjoined_fetch_state_();
    // Starts a summary fetch for (space, room) unless one is already in
    // flight or the room is still backing off.
    void request_summary_fetch_(const std::string& space_id, const std::string& room_id);

    // ── Extended profile (MSC4133) helpers ────────────────────────────────────

    /// Fetch the signed-in user's extended profile on a worker thread.
    /// Stores the result in own_extended_profile_ and fires
    /// on_own_extended_profile_ready_ui_() on the UI thread.
    void fetch_own_extended_profile_async_();

    /// Write (or delete when value_json == "null") a single profile field on
    /// a worker thread. Fires on_profile_field_result_ui_() on the UI thread.
    void handle_profile_field_change_(const std::string& key, const std::string& value_json);

    /// Fetch another user's extended profile on a worker thread and push the
    /// result into panel via set_extended_profile(). panel must outlive the
    /// async call (guaranteed because it is owned by the main widget tree).
    void fetch_user_extended_profile_async_(const std::string& user_id,
                                            views::UserProfilePanel* panel,
                                            const std::shared_ptr<AccountSession>& session = {});
    // Drops the lookups a closing pane asked for.
    void forget_profile_panel_(const views::UserProfilePanel* panel);

    /// Resolve user_id's grammatical-gender pronoun word for gendered
    /// membership-narration text (see the member_gender_cache_ comment
    /// above).
    void request_member_pronoun_ui_(const std::string& user_id);

    /// Resolve user_id's profile timezone for the opt-in timeline timezone
    /// difference (Settings::show_sender_timezone_in_timeline). Served from
    /// member_tz_cache_ while fresh, else fetched lazily; the answer is pushed
    /// to every open message list. Never a bulk preload.
    void request_sender_timezone_ui_(const std::string& user_id);
    void deliver_sender_timezone_(const std::string& user_id, const std::string& tz);

    /// With Settings::auto_detect_timezone on, publish this computer's IANA
    /// timezone to the profile when it differs from the one on the server.
    void sync_detected_timezone_();

    // Returns cached summaries if present; triggers a fetch and returns {}
    // otherwise. Call from refresh_room_list_() while drilled into a space.
    const std::vector<tesseract::RoomSummary>&
    get_cached_unjoined_summaries_(const std::string& space_id);

    // For each space row in `rooms`, replace its notification_count and
    // highlight_count with the aggregate of its children's counts (from
    // space_children_cache_ and rooms_). Non-space rows are left unchanged.
    void apply_space_child_counts_(std::vector<RoomInfo>& rooms) const;

    /// Reset server-info state on logout / account-switch. Call this instead of
    /// touching server_info_ and server_info_fetch_started_ directly from shells.
    void reset_server_info_()
    {
        server_info_fetch_started_ = false;
        server_info_ = tesseract::ServerInfo{};
        own_extended_profile_ = {};
    }

    /// Note that the event account lost contact with its homeserver, so its
    /// server info is re-read once it is back.
    void mark_server_info_stale_();

    /// On reconnect, allow a new server-info fetch if the event account was
    /// marked stale and is the active one. The old info stays until the new
    /// result arrives.
    void refresh_server_info_after_reconnect_();

    /// Fire an async server-info fetch. Result arrives via
    /// handle_server_info_async_ready_ui_(). Fetches once per session, again after a reconnect.
    void begin_server_info_fetch_()
    {
        if (server_info_fetch_started_ || !client_)
        {
            return;
        }
        server_info_fetch_started_ = true;
        client_->get_server_info_async(next_request_id_++);
    }

    // ── Interactive verification events (marshalled by EventHandlerBase) ─────
    // All shared: they drive the encryption dialog and reminder strip, which
    // are the only verification UI. Shells don't override these.
    // `account_uid` is the account whose client received the event (it need
    // not be the active one); `user_id` / `device_id` are the other party.
    void handle_verification_request_ui_(std::string account_uid, std::string flow_id,
                                         std::string user_id, std::string device_id, bool incoming);
    void handle_sas_ready_ui_(std::string flow_id, VerificationSas sas);
    void handle_verification_done_ui_(std::string flow_id);
    void handle_verification_cancelled_ui_(std::string flow_id, std::string cancel_code);
    // Updates the avatar warning dot and the reminder strip.
    void handle_verification_state_ui_(bool is_verified);

    // ── Presence (receive-side) ───────────────────────────────────────────────
    // Maps bare Matrix user ID → last-received presence snapshot.
    // Keyed only on IDs we've ever received a presence event for.
    std::unordered_map<std::string, PresenceInfo> user_presence_;

    // Called on the UI thread by EventHandlerBase. Updates user_presence_ and
    // triggers a room-list repaint when the changed user is a DM counterpart.
    void handle_presence_changed_ui_(const PresenceInfo& info);

    // Look up the presence state for user_id. Returns Offline when unknown.
    PresenceState presence_for_(const std::string& user_id) const;

    // Look up the full presence snapshot for user_id. Returns a default
    // (Offline, no timestamp) snapshot when unknown.
    PresenceInfo presence_info_for_(const std::string& user_id) const;

    // ── Presence (send-side) ──────────────────────────────────────────────────
    // Owned PresenceTracker. Constructed lazily on first
    // `RoomListState::Running` so we only start publishing presence once we're
    // actually synced. Shells feed it activity, focus, periodic ticks, and
    // logout via the public notify_* helpers below.
    std::unique_ptr<PresenceTracker> presence_tracker_;

    // Drives run_image_gc_() every ~2 s (built on post_to_ui_after_, so no
    // per-shell timer wiring). start()ed at the end of wire_main_app_widget_;
    // its dtor (and ~ShellBase) stop it. See tk::IntervalTimer.
    tk::IntervalTimer media_sweep_timer_{[this](int ms, std::function<void()> fn)
                                         {
                                             post_to_ui_after_(ms, std::move(fn));
                                         },
                                         2000,
                                         [this]
                                         {
                                             run_image_gc_();
                                         }};

    // Owned update checker. Created and triggered once when sync first reaches
    // RoomListState::Running; destroyed (and not recreated) on logout.
    std::unique_ptr<IUpdateChecker> update_checker_;
    bool update_check_triggered_ = false;

    // Called by the shell when the user does something in our window —
    // either a Host input event (wired through Host::set_on_user_activity)
    // or any other user-initiated action.
    void notify_user_activity_();

    // Called by the shell on window focus gained/lost.
    void notify_window_active_(bool active);

    // Called periodically (~every 30 s) by the shell. No-op when no tracker.
    void notify_presence_tick_();

    // Generational mark-and-sweep of the decoded (L0) image caches — the
    // on-screen retention mechanism. Driven every ~2 s by media_sweep_timer_
    // (and from notify_presence_tick_ as a backstop). Gated on recent user
    // activity via AccountManager::image_gc_should_run(), which also dedupes
    // across windows. See the impl for the cycle.
    void run_image_gc_();
    // Video GC tuning: a live inline player unseen for this many GC
    // generations is retired; a retired one idle this long is destroyed.
    static constexpr unsigned kVideoKeepGenerations = 2;
    static constexpr std::chrono::milliseconds kVideoRetiredTtl{30000};
    // Invoke fn on this shell's main RoomView and every pop-out's RoomView.
    void for_each_room_view_(const std::function<void(views::RoomView&)>& fn);
    // Resident bytes of inline + lightbox video players in this shell's
    // windows (main and pop-outs).
    std::uint64_t video_memory_bytes_() const;
    // Unclipped full repaint of this shell's main + pop-out surfaces (the GC
    // mark pass — makes every visible widget re-peek() its images).
    void force_full_repaint_all_surfaces_();

    // Called from the shell's logout path before stop_sync(). Synchronously
    // pushes Offline to the homeserver (best-effort, bounded by a short
    // worker-thread timeout) so contacts see us go offline immediately.
    void notify_presence_logout_();

    // Construct presence_tracker_ and fire its initial sync_started transition.
    // Idempotent. Called lazily from notify_user_activity_() once the sliding-
    // sync handshake has settled (RoomListState::Running).
    void start_presence_tracking_();

    // The preference changed in Settings (the new value is already in
    // Settings::instance()): save it and apply whatever the key needs. The one
    // entry point for every SettingsView-bound preference.
    void handle_setting_changed_(views::SettingKey key);

    // The per-window half of handle_setting_changed_: applies `key` to this
    // window's widgets / client / policy. Each main window is its own
    // ShellBase, so handle_setting_changed_ calls this on every registered
    // window. Process-global effects (disk, proxy, font config, ...) stay in
    // handle_setting_changed_ so they run once. New per-window effects go
    // here, not in the once-only switch.
    void apply_setting_to_window_(views::SettingKey key);

    // "Send and receive presence status": enables/disables the Rust polling
    // loop and starts or stops the PresenceTracker.
    void apply_send_presence_();

    // "Index messages for search": calls Client::set_search_indexing_enabled()
    // on every logged-in account (enable → lazy backfill; disable → clear index).
    void apply_index_messages_();

    // "Show room join/leave events": applies it to the active account's client
    // and re-subscribes the currently-open room (when any) so the change is
    // reflected immediately instead of waiting for the next room switch.
    void apply_show_membership_events_();

    // Developer "Show unhandled events": pushes the effective value
    // (developer_mode && show_unhandled_events) to every account's client and
    // re-subscribes the open room and the active account's pop-out rooms so
    // their timelines are rebuilt under the new filter. Callers invoke it only
    // when the effective value changed.
    void apply_show_unhandled_events_();
    // "Show state events in the timeline": pushes the value to every account's
    // client and re-subscribes the open rooms.
    void apply_show_state_events_();
    // Re-subscribes the open room and the active account's pop-out rooms so
    // their timelines are rebuilt under a changed timeline filter.
    void resubscribe_open_rooms_();

    // "Show deleted messages": pushes the value to every account's client and
    // re-subscribes the open rooms.
    void apply_show_deleted_messages_();

    // Sidebar user strip: avatar URL to show now — the user's own avatar in
    // the active room when it has one, else the account avatar. Called from
    // UserInfo's paint via set_avatar_url_provider; a cache read that kicks a
    // one-shot async lookup on a miss or when the active room changed.
    std::string strip_avatar_url_();
    void request_own_room_avatar_(const std::string& room_id);
    // Reacts to a live m.room.member row: re-reads the user's own avatar for
    // the strip, and for a profile-only change (display name / avatar) patches
    // that sender's existing rows in every window showing the room and
    // refreshes the member list behind the room info panel.
    void note_member_event_(const std::string& room_id, const tesseract::Event& ev);
    // Timestamp of the profile change last applied, per room and member.
    std::unordered_map<std::string, std::uint64_t> member_profile_applied_ms_;
    /// Re-reads display prefs in every message list (main, thread, popouts).
    void refresh_all_message_lists_display_prefs_();

    // "Use historical MSC2545 compatibility": calls
    // Client::set_msc2545_legacy_compat() on the active account's client, which
    // synchronously rebuilds the image-pack cache so the change takes effect
    // immediately (no restart needed).
    void apply_msc2545_legacy_compat_();

    // Applies the stored font preferences (Settings → Appearance → Fonts).
    // Re-measures every window; widgets with their own caches drop them from
    // Widget::on_fonts_changed().
    static void apply_fonts_();

    // The room-list density (Normal / Compact) changed.
    void apply_room_list_density_();

    // The two "Link previews" Privacy settings changed: push both to every
    // logged-in account's client.
    void apply_bundled_url_previews_();

    // Resume live search indexing for a freshly-restored account's client if
    // the global "index messages for search" preference is enabled. Called
    // right after restore_session/start_sync, on whichever thread is doing
    // that work (background restore/finalize) — genuinely non-blocking
    // (fire-and-forget spawn on the Rust side), confirmed safe either way.
    static void apply_search_indexing_pref_(tesseract::Client& client);

    // Apply the persisted "show room join/leave events" preference to a
    // freshly-restored account's Rust client. Called right after
    // restore_session/start_sync so the very first room subscription already
    // reflects the setting instead of defaulting to the Rust-side AtomicBool's
    // off default. A plain atomic store on the Rust side — non-blocking.
    static void apply_membership_events_pref_(tesseract::Client& client);

    // Pushes the effective "Show unhandled events" value to a freshly created
    // account client (no re-subscribe: nothing is open yet).
    static void apply_unhandled_events_pref_(tesseract::Client& client);
    // Same for the persisted "show state events" preference.
    static void apply_state_events_pref_(tesseract::Client& client);
    // Same for the persisted "show deleted messages" preference.
    static void apply_deleted_messages_pref_(tesseract::Client& client);

    // Apply the persisted "Link previews" preferences to a freshly-restored
    // account's Rust client, alongside apply_membership_events_pref_.
    static void apply_bundled_url_previews_pref_(tesseract::Client& client);

    // Apply the persisted "Use historical MSC2545 compatibility" preference
    // to a freshly-restored account's Rust client.
    static void apply_msc2545_legacy_compat_pref_(tesseract::Client& client);

    // ── Search-index stats (Settings panel) ───────────────────────────────
    // Each shell points `settings_view_` at its shared SettingsView once, and
    // calls start_/stop_ when its Settings panel opens/closes.
    void start_search_index_stats_poll_();
    void stop_search_index_stats_poll_();
    void refresh_search_index_stats_();
    // Recompute cache sizes into stats_settings_view_ and re-arm every
    // kCacheSizesPollMs while the Settings panel is open on the General tab.
    // Stops itself when the user leaves General; on_storage_tab_shown restarts it.
    void refresh_cache_sizes_poll_();
    // Each tick walks the cache and the SDK store, so the About tab refreshes
    // every 30 s rather than every 5 s; the sizes are a rough gauge anyway.
    static constexpr int kCacheSizesPollMs = 30000;
    // Borrowed pointer to the shell's shared SettingsView (named distinctly so
    // it never shadows a shell's own `settings_view_` member). Set by
    // configure_new_settings_view_, cleared by teardown_settings_view_.
    tesseract::views::SettingsView* stats_settings_view_ = nullptr;
    // Mic/camera choice carried between call lobbies and the call overlay.
    views::CallDeviceState call_devices_;
    // Hand cache sizes to the open settings view, if any. For callbacks that
    // run after the user may have closed Settings.
    void show_cache_sizes_(uint64_t local, uint64_t sdk, uint64_t memory, uint64_t mem_hits,
                           uint64_t mem_misses, uint64_t disk_hits, uint64_t disk_misses);

    // The settings page's surface, owned here and created on first use through
    // create_settings_surface_ui_(). stats_settings_view_ is its widget tree
    // and is null exactly while the surface does not exist.
    std::unique_ptr<tk::SurfaceBase> settings_surface_;
    // Create the settings page's surface, parent it in the window and leave it
    // hidden (a stack page, a child window, a subview). Default: none (test
    // shells), in which case settings never open.
    virtual std::unique_ptr<tk::SurfaceBase> create_settings_surface_ui_()
    {
        return nullptr;
    }
    // Take the page out of the window just before its surface is destroyed.
    virtual void unmount_settings_surface_ui_()
    {
    }
    // Last step of ensure_settings_view_(): per-backend look tweaks on the
    // freshly configured view (e.g. GTK's compact entries). Default: nothing.
    virtual void settings_view_created_ui_(views::SettingsView&)
    {
    }
    // Bumped whenever the settings view is created or torn down, so a deferred
    // teardown can tell its own surface from a newer one at the same address.
    std::uint64_t settings_gen_ = 0;
    // The shell's main surface (the room list and timeline). Popups anchor to
    // it and the deferred teardowns run on its host, which outlives the pages
    // being torn down. Default: none.
    virtual tk::SurfaceBase* main_surface_()
    {
        return nullptr;
    }
    virtual tk::Host* main_host_()
    {
        auto* surface = main_surface_();
        return surface ? &surface->host() : nullptr;
    }
    // Give the main surface keyboard focus (after the lightbox opens). Default:
    // nothing.
    virtual void grab_main_surface_focus_()
    {
    }
    // Build main_room_pane_ and attach it to main_app_'s views. Call once the
    // main surface and main_app_ exist, before wire_main_app_widget_().
    void create_main_room_pane_();
    // Create the main app widget tree on the main surface's host and adopt it as
    // main_app_ / room_view_. The shell then gives it to its surface with
    // set_root(). Needs main_surface_().
    std::unique_ptr<views::MainAppWidget> create_main_app_();
    // Hook the main surface's activity, pre-paint and scale callbacks. Call right
    // after the surface exists; `initial_scale` is its native scale factor.
    void wire_main_surface_(float initial_scale);
    // After the media prefetch, before every main-surface paint. Default: nothing.
    virtual void on_pre_paint_()
    {
    }
    // The main room view's playback and capture services (audio, voice notes,
    // video fetch/player) and its repaint and delayed-post hooks. Needs
    // main_surface_() and main_app_; call once after create_main_room_pane_().
    void wire_room_view_services_();
    // Create the settings view and its surface if they do not exist yet.
    void ensure_settings_view_();
    // Create the settings view if needed, fill it, and bind the controller. The
    // shell then shows the page. False when no settings surface can be created.
    bool prepare_settings_view_();
    // Destroy the settings view and its surface one tick from now (the view
    // may be tearing itself down from inside one of its own callbacks).
    void teardown_settings_view_();
    // Destroy the settings surface now. For the shell's destructor, before its
    // own surfaces and windows go.
    void release_settings_surface_()
    {
        stats_settings_view_ = nullptr;
        ++settings_gen_;
        settings_surface_.reset();
    }
    bool search_stats_panel_open_ = false;

    // ── Activity Monitor window ──────────────────────────────────────────────
    // Single instance; opened from Settings > Advanced. Polls while open.
    void open_activity_monitor_();
    void on_activity_window_closed_();
    void teardown_activity_monitor_();
    void refresh_activity_monitor_();
    std::unique_ptr<AuxWindowBase> activity_window_;
    // Owned by activity_window_'s surface; null whenever the window is closed.
    tesseract::views::ActivityMonitorView* activity_view_ = nullptr;

    // ── Typing notification hooks ─────────────────────────────────────────────
    // Called on the UI thread by EventHandlerBase. Filters by current_room_id_,
    // formats the display text, and calls update_typing_bar_.
    void handle_typing_changed_ui_(std::string room_id, std::vector<std::string> names);

    // Routes a room's identity-change warnings (MSC4153 pinning) to every
    // pane showing that room. UI thread, called by EventHandlerBase.
    void handle_identity_status_changed_ui_(std::string room_id,
                                            std::vector<tesseract::IdentityWarning> warnings);

    // Re-reads the open profile's trust row when its user's identity changed
    // (e.g. the signature from a just-finished verification arrived). UI
    // thread, called by EventHandlerBase.
    void handle_user_identities_changed_ui_(std::vector<std::string> user_ids);
    // Pushes the typing text into room_view_ (empty when no one is typing);
    // shells normally do not override.
    virtual void update_typing_bar_(const std::string& text, bool visible);

    // ── Compose typing send helpers ───────────────────────────────────────────
    // Call from the shell's NativeTextArea on_changed callback.
    void handle_compose_text_changed_(const std::string& text);
    // Call BEFORE updating current_room_id_ on room switch / account switch.
    void handle_compose_room_leaving_(const std::string& old_room_id);

    // ── Secondary window registry ─────────────────────────────────────────────

    // Register/unregister a secondary window. Called by RoomWindowBase.
    void register_room_window_(RoomWindowBase* w);
    void unregister_room_window_(RoomWindowBase* w);

    // If `room_id` is open in a secondary (pop-out) window, raise it and return
    // true so the caller skips opening/selecting the room in the main app.
    bool focus_secondary_window_(const std::string& room_id);
    // Session a helper acts for: `on_behalf_of` (a pop-out's own account)
    // or, when null, the active account.
    std::shared_ptr<AccountSession>
    acting_session_(const std::shared_ptr<AccountSession>& on_behalf_of) const
    {
        return on_behalf_of ? on_behalf_of : active_account_;
    }
    // Its client. Without `on_behalf_of` this is client_, exactly as before
    // (client_ is the active account's client).
    Client* acting_client_(const std::shared_ptr<AccountSession>& on_behalf_of) const
    {
        return on_behalf_of ? on_behalf_of->client.get() : client_;
    }
    // The pop-out showing room_id for account user_id, or nullptr.
    RoomWindowBase* find_secondary_(const std::string& room_id, const std::string& user_id) const;
    // The pop-out showing room_id for the account whose event is being
    // dispatched (event_account_, or the active account when untagged).
    RoomWindowBase* find_event_secondary_(const std::string& room_id) const;
    // A pane that acts for the dispatched event's account, for reply-detail
    // fetches: the main window's pane for the active account, otherwise that
    // account's pop-out of room_id (null if it has none).
    RoomPane* reply_pane_for_(const std::string& room_id) const;
    // (room_id, window) for every pop-out of the active account: the ones
    // that state built from the active account (call buttons, server
    // capabilities, the thread list, ...) may be applied to.
    std::vector<std::pair<std::string, RoomWindowBase*>> active_account_popouts_() const;
    // Account an untagged dispatch belongs to: the active one.
    std::string dispatch_account_() const
    {
        if (!event_account_.empty())
        {
            return event_account_;
        }
        return active_account_ ? active_account_->user_id : std::string{};
    }
    // room_subscription_refs_ key.
    static std::string subscription_key_(const std::string& user_id, const std::string& room_id)
    {
        return user_id + '\n' + room_id;
    }
    // True when a pop-out of the active account keeps room_id subscribed.
    bool room_pinned_by_popout_(const std::string& room_id) const;
    // True when this window has a pop-out that belongs to user_id.
    bool has_popout_for_account_(const std::string& user_id) const;
    // Close every pop-out that belongs to user_id (on its logout, before its
    // Client is destroyed).
    void close_popouts_for_account_(const std::string& user_id);
    // Remove the owning unique_ptr for w from owned_secondary_windows_,
    // destroying the C++ object. Called by RoomWindowBase::schedule_self_close_()
    // via post_to_ui_ so deletion happens outside the window's own message handler.
    void release_owned_window_(RoomWindowBase* w);
    // Close & destroy every owned pop-out window (each ~RoomWindowBase runs
    // unregister_room_window_ + release_room_subscription_) and forget them
    // permanently: drop the Settings::popout_windows entries and clear
    // pending_restore_popouts_ so nothing reopens. Used by the "Clear all
    // caches" reset. UI thread only.
    void close_all_popouts_();

    // Subscription ref-counting for secondary windows.
    void acquire_room_subscription_(const std::shared_ptr<AccountSession>& sess,
                                    const std::string& room_id);
    void release_room_subscription_(const std::shared_ptr<AccountSession>& sess,
                                    const std::string& room_id);

    // Account whose timeline/thread/typing event is being dispatched right
    // now (set by EventHandlerBase through EventAccountScope; empty for
    // everything else). Every account's Client reports through this one
    // shell, and a room shared by two accounts has the same room_id in
    // both, so room_id alone can't tell whose event it is.
    std::string event_account_;

public:
    // The account media is being fetched for: a pop-out keeps its own after
    // the main window switches. `other` false means the active account.
    struct MediaOrigin
    {
        bool other = false;
        std::weak_ptr<AccountSession> account;
    };
    // Fetches started while one of these is alive go through `sess`.
    struct MediaAccountScope
    {
        MediaAccountScope(ShellBase& s, const std::shared_ptr<AccountSession>& sess)
            : shell(s), prev(s.media_scope_)
        {
            shell.media_scope_ = shell.origin_of_(sess);
        }
        MediaAccountScope(ShellBase& s, MediaOrigin origin) : shell(s), prev(s.media_scope_)
        {
            shell.media_scope_ = std::move(origin);
        }
        ~MediaAccountScope()
        {
            shell.media_scope_ = std::move(prev);
        }
        MediaAccountScope(const MediaAccountScope&) = delete;
        MediaAccountScope& operator=(const MediaAccountScope&) = delete;
        ShellBase& shell;
        std::optional<MediaOrigin> prev;
    };
    // From the scope above, else the account of the event being dispatched.
    MediaOrigin media_origin_() const;
    // Null when the origin's account is gone: never fall back to another's.
    tesseract::Client* media_client_(const MediaOrigin& origin) const;

protected:
    MediaOrigin origin_of_(const std::shared_ptr<AccountSession>& sess) const;
    std::optional<MediaOrigin> media_scope_;

    struct EventAccountScope
    {
        EventAccountScope(ShellBase& s, std::string uid)
            : shell(s), prev(std::move(s.event_account_))
        {
            shell.event_account_ = std::move(uid);
        }
        ~EventAccountScope()
        {
            shell.event_account_ = std::move(prev);
        }
        EventAccountScope(const EventAccountScope&) = delete;
        EventAccountScope& operator=(const EventAccountScope&) = delete;
        ShellBase& shell;
        std::string prev;
    };
    // True when the main window shows room_id AND the event being dispatched
    // (if account-tagged) belongs to the active account.
    bool event_is_for_active_account_() const
    {
        return event_account_.empty() ||
               (active_account_ && active_account_->user_id == event_account_);
    }
    bool main_window_shows_(const std::string& room_id) const
    {
        return room_id == current_room_id_ && event_is_for_active_account_();
    }
    // True when pop-out w may receive the event being dispatched: only when w
    // belongs to that account (the active account for untagged dispatches,
    // whose payloads are built from active-account state).
    bool popout_accepts_event_(const RoomWindowBase* w) const;

    // Call fn on the secondary window showing room_id, if one is open (and,
    // during an account-tagged dispatch, owned by that account).
    void dispatch_to_secondary_windows_(const std::string& room_id,
                                        const std::function<void(RoomWindowBase*)>& fn);

    // Notify every open pop-out window that media for cache_key has arrived, so
    // it can invalidate row heights and repaint. Mirrors on_url_preview_ready_'s
    // secondary-window fan-out. cache_key is not room-scoped (the same mxc can
    // appear in several rooms), so notify all secondary windows.
    void notify_secondary_media_ready_(const std::string& cache_key, MediaKind kind);

    // Repaint callbacks of the open /sticker strips (main composer + pop-outs),
    // keyed by owner; run when a sticker image lands. Registered by
    // ComposerPopups through RoomPane.
    std::map<const void*, std::function<void()>> sticker_strip_repaints_;

    // Override in a platform shell to instantiate the concrete RoomWindow
    // subclass. The subclass constructor must call finish_init_() before
    // returning. Default: no-op (secondary windows are inert until a shell
    // overrides this).
    virtual RoomWindowBase* create_secondary_room_window_(const std::string& /*room_id*/)
    {
        return nullptr;
    }

    // Returns the available work areas for all connected screens (usable area
    // excluding dock/taskbar) in a top-left-origin coordinate space.
    // Used by clamp_to_screens_() to validate saved window geometry.
    // Platform shells override this; the default returns an empty list, which
    // causes clamp_to_screens_() to fall back to platform-native centering.
    virtual std::vector<tk::Rect> get_screen_work_areas_() const
    {
        return {};
    }

    // Validate saved geometry against available screens. If the title-bar area
    // ({saved.x, saved.y, saved.w, 50}) doesn't intersect any screen work area,
    // the window is re-centred on screens[0] with the saved (or default) size
    // clamped to 90% of the screen. Returns a geometry with valid=false when
    // saved.valid is false (caller uses its own platform default).
    static Settings::WindowGeometry clamp_to_screens_(const Settings::WindowGeometry& saved,
                                                      int default_w, int default_h,
                                                      const std::vector<tk::Rect>& screens);

    // Debounce a Settings::save_to_disk() call by 500 ms so rapid window
    // resize/move events don't flood the file with tiny writes.
    void save_settings_debounced_();

    // ── Concrete helpers ──────────────────────────────────────────────────────

    // Enqueue fn() on the shared-read pool (pool_, 2 threads).
    // Use for &self FFI calls and CPU/disk work that holds no ffi_mu lock.
    void run_async_(std::function<void()> fn);
    // Same, but the task shows up in the Activity Monitor under `label`.
    void run_async_(const char* label, std::function<void()> fn);

    // Labeled variant of run_async_mut_ (see run_async_(label, fn)).
    void run_async_mut_(const char* label, std::function<void()> fn);

    // Merged Rust + C++ + worker-pool job list for the Activity Monitor.
    // Worker-thread safe (Client::activity_snapshot is a shared-lock read).
    std::vector<tesseract::ActivityEntry> activity_snapshot_(tesseract::Client* client) const;

    // Enqueue fn() on the single-thread mutable pool (mut_pool_, 1 thread).
    // Use for every &mut ClientFfi call (anything that takes MUT_FFI in
    // client.cpp). The 1-thread pool serialises them naturally so ffi_mu
    // is never waited on by more than one thread at a time.
    void run_async_mut_(std::function<void()> fn);

    // Avatar / media prefetch — each method is idempotent (dedup via the
    // media_fetches_in_flight_ set + cache-presence check).
    void ensure_room_avatar_(const RoomInfo& r);
    // group_id = 0 (default) for account-wide callers (quick switcher roster,
    // invites) whose avatars aren't tied to the active room. Timeline-row
    // callers pass the row's room group so leaving the room cancels them.
    void ensure_user_avatar_(const std::string& mxc, std::uint64_t group_id = 0);

    // Animated avatars. True when avatars should be fetched/decoded as
    // animations: the user setting is on and low power mode is not active.
    bool animate_avatars_effective_() const;
    // Display-scaled avatar edge in pixels (what the thumbnail requests use).
    int avatar_px_() const;
    // anim_cache_ key of an animated avatar (CacheUsage::Thumbnail namespace,
    // so it can never collide with a same-mxc sticker / full-image entry).
    // Independent of the display scale: avatar animations are decoded at
    // kAvatarCacheSize whatever the scale, so a scale change keeps them valid.
    static tk::CacheKey avatar_anim_key_(const std::string& mxc);
    // Avatar lookup used by every avatar provider: the current frame of an
    // animated avatar when one is cached (frozen while low power mode is on),
    // else the still from thumbnail_cache_. Pure cache read, never fetches.
    const tk::Image* avatar_image_(const std::string& mxc);
    // Delivery of fetched avatar bytes that are an animation: decodes off the
    // UI thread and stores into anim_cache_ (or the still cache when the
    // decode turns out single-frame). Replaces the shells' still-only branch.
    void deliver_animated_avatar_(const std::string& mxc, MediaKind kind,
                                  std::vector<std::uint8_t> bytes);
    void apply_animate_avatars_();
    // The avatar animation mode flipped (setting toggled, or low power mode
    // entered/left while the setting is on). Bumps avatar_mode_gen_; with
    // `evict`, also drops every avatar cache entry so avatars refetch lazily in
    // the new mode (stills fetched under low power become animations again).
    void on_avatar_animation_mode_changed_(bool evict);
    void evict_avatar_caches_();
    // Make every message list of this window ask for its visible media again.
    void reset_visible_media_tracking_();

    // Non-blocking voice/audio byte provider for the playback path.
    std::vector<std::uint8_t> voice_bytes_or_fetch_(const std::string& token,
                                                    std::function<void()> on_ready);
    // `group_id` is the cancellation group for the download (room switch drops
    // a room's pending media). Defaults to 0 (never cancelled) for non-timeline
    // callers (avatar/preview prefetch); timeline callers pass the room group.
    void ensure_media_image_(const std::string& url, int max_w, int max_h,
                             std::uint64_t group_id = 0, MediaKind kind = MediaKind::MediaImage);

    // Sticker picker cell decode edge in device pixels (cell size × display
    // scale).
    int picker_sticker_px_() const
    {
        return std::max(1,
                        static_cast<int>(std::lround(visual::kStickerPickerCell * current_scale_)));
    }
    tk::CacheKey picker_sticker_key_(const std::string& url) const
    {
        const int px = picker_sticker_px_();
        return tk::CacheKey::picker_sticker(url, px, px);
    }
    // Like ensure_media_image_ for a sticker, but decodes at the picker cell
    // size into its own cache entry (the downloaded bytes are shared with the
    // timeline's), so the picker never holds timeline-sized frames.
    void ensure_picker_sticker_(const std::string& url);

    // Large avatars (profile panel, call tiles) request and decode their
    // server thumbnail at the widget's size (logical_px × display scale), so
    // they are not an upscaled list-size avatar.
    tk::CacheKey sized_avatar_key_(const std::string& mxc, float logical_px) const;
    // Fetch + decode an avatar at logical_px (animated when avatars animate).
    // Idempotent; callers fall back to the list-size avatar meanwhile.
    void ensure_sized_avatar_(const std::string& mxc, float logical_px);
    // Lookup: the sized image when cached (current frame when animated, frozen
    // in low power), else avatar_image_(). Never fetches.
    const tk::Image* sized_avatar_image_(const std::string& mxc, float logical_px);
    // The profile panel's avatar (sized to UserProfilePanel::kAvatarDiameter).
    void ensure_profile_avatar_(const std::string& mxc);
    const tk::Image* profile_avatar_image_(const std::string& mxc);
    // Edge, in logical px, that the call lobby / call tile avatars are fetched at.
    static constexpr float kCallAvatarLogicalPx = 256.0f;
    // Sized avatar for a call tile: starts the fetch if needed and returns the
    // best image available now.
    const tk::Image* call_avatar_image_(const std::string& mxc)
    {
        ensure_sized_avatar_(mxc, kCallAvatarLogicalPx);
        return sized_avatar_image_(mxc, kCallAvatarLogicalPx);
    }

    // Fetch + decode the full-resolution image for the lightbox viewer into
    // viewer_fullres_ (keyed by the plain source token / avatar mxc), then
    // relayout the main surface and every pop-out.
    void ensure_viewer_fullres_(const std::string& url);

    // Worker-thread decode of full-res viewer bytes at kViewerFullresMax, then
    // UI-thread store into viewer_fullres_ (FIFO-evicting) + relayout main
    // surface + every pop-out. `persist` writes the bytes to the namespaced
    // ("fullres:") disk cache (network path) before decoding.
    void decode_fullres_and_store_(std::string url, std::string fkey,
                                   std::vector<std::uint8_t> bytes, bool persist);

    // Shared image-viewer provider: full-res first, then the existing
    // anim → image → thumbnail fallthrough. Used by every RoomPane's
    // media_viewer_ image_provider (main window and pop-outs
    // alike), via RoomPane::shell_image_.
    const tk::Image* viewer_image_lookup_(const std::string& mxc);
    // True once the viewer's image for `mxc` can't be fetched or decoded.
    bool viewer_image_failed_(const std::string& mxc) const;

    // Shared async media pipeline used by the ensure_* helpers.
    void fetch_media_pipeline_(std::string cache_key, tk::CacheKey disk_key,
                               std::string inflight_key, std::uint64_t group_id,
                               tesseract::Client::MediaReqKind kind, std::string source,
                               std::uint32_t w, std::uint32_t h, bool animated, MediaKind out_kind,
                               std::optional<tk::CacheKey> out_key = std::nullopt);

    // Compressed-bytes cache (L1) in front of media_disk_cache_ (L2), keyed by
    // the same disk-cache key.
    std::vector<std::uint8_t> load_media_bytes_(const tk::CacheKey& key) const;
    void store_media_bytes_(const tk::CacheKey& key, const std::vector<std::uint8_t>& bytes) const;
    void evict_media_bytes_(const tk::CacheKey& key) const;

    // Fetch a server-scaled thumbnail (w×h) for an inline media preview into
    // thumbnail_cache_ (or anim_cache_ if it decodes animated). Mirrors
    // ensure_media_image_ but uses the /thumbnail endpoint; the in-flight and
    // media_disk_cache_ keys are size-namespaced via thumb_key() so a thumbnail
    // and a full-size fetch of the same mxc never collide. `animated` requests
    // an animated thumbnail where the server supports it (MSC2705).
    void ensure_media_thumbnail_(const std::string& url, int w, int h, bool animated,
                                 std::uint64_t group_id = 0);

    // Size-namespaced cache key for thumbnail fetches (disk + in-flight set).
    // Canonical format lives in tesseract::visual::thumb_key (also used by
    // the desktop search D-Bus adapters, which aren't ShellBase subclasses).
    static std::string thumb_key(const std::string& key, int w, int h)
    {
        return media_thumb_key(key, w, h);
    }

    // Disk-cache + in-flight key for the full-resolution viewer fetch.
    // Namespaced so it never collides with the inline ensure_media_image_
    // entry (plain url) on media_disk_cache_ or media_fetches_in_flight_.
    static std::string fullres_key_(const std::string& url)
    {
        return media_fullres_key(url);
    }

    // Disk-cache key for a GIF strip's source bytes (the original MP4/WebP/GIF
    // uploaded when the user picks it). Namespaced so a Klipy CDN URL never
    // collides with an mxc:// media key in the shared media_disk_cache_.
    static std::string gif_src_disk_key_(const std::string& url)
    {
        return media_gif_src_disk_key(url);
    }

    // Prefetch avatars for every entry in invites_ (inviter avatar for DMs,
    // room avatar for group invites) so the room-list invite rows render them.
    void ensure_invite_avatars_();

    // Sticker / animated-media lookup: anim_cache_ → tk_images_ fallback.
    // shell_sticker_ kicks an ensure_media_image_(mxc, 64, 64) fetch on miss
    // (used by RoomListView's sticker_provider, where the row hasn't yet
    // pre-warmed the cache).
    const tk::Image* shell_sticker_(const std::string& mxc);

    // Provider-lambda factories. Each shell wires these onto its native
    // pickers / dialogs / popups instead of re-spelling the identical lookup
    // bodies. All capture `this`; safe for the shell's lifetime.

    // Avatar lookup: tk_avatars_ only (used by account picker, join-room
    // dialog, mention popup, settings view).
    std::function<const tk::Image*(const std::string&)> make_avatar_image_provider_()
    {
        return [this](const std::string& mxc) -> const tk::Image*
        {
            return avatar_image_(mxc);
        };
    }

    // Static-image lookup: image_cache_ only (used by the shortcode popup).
    std::function<const tk::Image*(const std::string&)> make_static_image_provider_()
    {
        return [this](const std::string& url) -> const tk::Image*
        {
            return account_manager_.image_cache().peek(tk::CacheKey::media(url));
        };
    }

    // Animated-frame → static-image lookup + fetch-on-miss: like
    // make_static_image_provider_ above, but also kicks off ensure_media_image_
    // as a side effect when the cache misses, and — like
    // make_picker_image_provider_ — checks anim_cache_ first so an animated
    // WebP/GIF resolves to its current frame instead of never rendering (the
    // fetch/decode pipeline behind ensure_media_image_ already detects and
    // decodes multi-frame content into anim_cache_ regardless of caller; this
    // just needs to read it). Used by NativeTextArea::set_image_resolver (the
    // Windows BetterText compose box's inline custom-emoji rendering), which
    // — unlike the shortcode popup — has no separate "prefetch the visible
    // suggestions" step to rely on before the image is actually needed, and by
    // ImagePackEditorView's pack-tile provider (RoomSettingsView's Emojis &
    // Stickers tab).
    std::function<const tk::Image*(const std::string&)>
    make_static_image_provider_with_fetch_(int max_w, int max_h)
    {
        return [this, max_w, max_h](const std::string& url) -> const tk::Image*
        {
            const tk::CacheKey key = tk::CacheKey::media(url);
            if (const auto* f = account_manager_.anim_cache().current_frame(key))
            {
                start_anim_tick_();
                return f;
            }
            if (const auto* img = account_manager_.image_cache().peek(key))
            {
                return img;
            }
            ensure_media_image_(url, max_w, max_h);
            return nullptr;
        };
    }

    // Low-power-mode animation gate: called right before every
    // current_frame() lookup for a key the timeline or a picker is about to
    // paint. Freezes the entry (AnimImageCache::advance() stops ticking it)
    // unless the caller reports the item as currently hovered — with low
    // power mode off, always plays.
    void gate_anim_playback_(const tk::CacheKey& key, bool hovered)
    {
        const bool should_play = hovered || !low_power_active();
        account_manager_.anim_cache().set_paused(key, !should_play);
    }

    // Timeline sticker lookup: like make_static_image_provider_with_fetch_,
    // but always fetches at kStickerSize with MediaKind::Sticker on a cache
    // miss instead of the generic inline-image bound. Used in place of the
    // generic image_provider_ wherever a row is known to be a sticker
    // (MessageListView::set_sticker_image_provider) — the whole reason this
    // exists is that the generic provider's own fetch-on-miss always uses
    // MediaKind::MediaImage, which decodes/caches the same mxc at a
    // different size (320x200 vs 256x256) than every other sticker code
    // path (prefetch, picker, room-list preview) already uses; racing those
    // two sizes against each other for the same plain-keyed cache entry is
    // what caused the sticker size to visibly flicker in the timeline.
    std::function<const tk::Image*(const std::string&, bool)> make_sticker_image_provider_()
    {
        return [this](const std::string& mxc, bool hovered) -> const tk::Image*
        {
            // The client-generated video-thumbnail sentinel (see
            // wire_main_app_widget_'s image_provider_) resolves through its
            // own CacheUsage::VideoThumbnail namespace, never a real mxc://.
            if (mxc.starts_with("thumb::"))
            {
                return account_manager_.image_cache().peek(
                    tk::CacheKey::video_thumbnail(mxc.substr(7)));
            }
            const tk::CacheKey key = tk::CacheKey::media(mxc);
            gate_anim_playback_(key, hovered);
            if (const auto* f = account_manager_.anim_cache().current_frame(key))
            {
                start_anim_tick_();
                return f;
            }
            if (const auto* img = account_manager_.image_cache().peek(key))
            {
                return img;
            }
            if (const auto* img = account_manager_.thumbnail_cache().peek(key))
            {
                return img;
            }
            ensure_media_image_(mxc, visual::kStickerSize, visual::kStickerSize,
                                media_group_for_room_(current_room_id_), MediaKind::Sticker);
            return nullptr;
        };
    }

    // Emoji / sticker picker lookup: animated frame → static → kick an async
    // fetch on miss. The (cache_key, source_token, hovered) signature
    // matches the shared EmojiPicker/StickerPicker ImageProvider alias.
    std::function<const tk::Image*(const std::string&, const std::string&, bool)>
    make_picker_image_provider_(bool is_sticker)
    {
        return [this, is_sticker](const std::string& cache_key, const std::string&,
                                  bool hovered) -> const tk::Image*
        {
            const tk::CacheKey key =
                is_sticker ? picker_sticker_key_(cache_key) : tk::CacheKey::media(cache_key);
            gate_anim_playback_(key, hovered);
            if (const auto* f = account_manager_.anim_cache().current_frame(key))
            {
                start_anim_tick_();
                return f;
            }
            if (const auto* img = account_manager_.image_cache().peek(key))
            {
                return img;
            }
            if (is_sticker)
            {
                // Lazy path like the timeline sticker (animated stickers
                // decode windowed, a few frames resident), but decoded at the
                // picker cell size under its own key.
                ensure_picker_sticker_(cache_key);
            }
            else
            {
                ensure_picker_image_(cache_key, false);
            }
            return nullptr;
        };
    }

    // Wire MainAppWidget-level + RoomListView/RoomView/UserInfo providers
    // that read from tk_avatars_, tk_images_, anim_cache_, and
    // url_preview_data_; the image-pack providers of the room-settings and
    // space-root settings views; and the DM / profile-panel callbacks
    // (setup_dm_callbacks).
    void wire_main_app_widget_(views::MainAppWidget* app);

    // Wire room_view_->on_open_dm / on_has_dm and the user-profile panel's
    // extended-profile and common-rooms fetches. Called from
    // wire_main_app_widget_ once main_app_ and room_view_ are set.
    void setup_dm_callbacks();

    // Shared async picker-image path.
    void ensure_picker_image_(const std::string& url, bool is_sticker);

    // Decode `bytes` for a picker image OFF the UI thread, optionally persisting
    // them to the disk cache first (`persist` — true for a fresh network fetch,
    // false for a disk-cache hit), then post finalize_picker_image_ on the UI
    // thread. Shared by the disk-hit and network-completion branches of
    // ensure_picker_image_.
    void decode_and_finalize_picker_(std::string url, bool is_sticker,
                                     std::vector<std::uint8_t> bytes, bool persist);

    // UI-thread tail of ensure_picker_image_. Erases the in-flight key,
    // routes `d` into anim_cache_ (animated) or tk_images_ (still),
    // calls start_anim_tick_() / repaint_pickers_(). Public-testable
    // logic (see test_picker_image_cache.cpp). Safe if `d.empty()`.
    void finalize_picker_image_(std::string url, bool is_sticker, DecodedImage d);

    /// Fetch an OSM tile (z/x/y) asynchronously. Idempotent — no-op if already
    /// in tk_images_, in-flight, or previously failed. On success: stores bytes
    /// via on_media_bytes_ready_(key, MediaKind::Tile, bytes). On failure:
    /// inserts key into tile_fetch_failed_ to suppress retries this session.
    void ensure_tile_async(int z, int x, int y);

    // Fetch OpenGraph preview metadata for `url` from the homeserver.
    // Idempotent — deduplicates in-flight fetches and skips already-cached URLs.
    // Refuses (without recording a failure) when url_preview_fetch_allowed_()
    // says the room's links must not reach the homeserver.
    void ensure_url_preview_(const std::string& room_id, const std::string& url);

    // Decode the BlurHash for `event_id` and store the result via cache_rgba_image_.
    // Idempotent — skips events already attempted or already cached.
    void ensure_blurhash_image_(const std::string& event_id, const std::string& hash, int media_w,
                                int media_h);

    // Walk all media references in ev and call ensure_*_ for each.
    // Pass fetch_avatars=false in bulk-load paths to suppress avatar prefetch.
    void ensure_row_media_(const Event& ev, bool fetch_avatars = true);
    // Overload for rows that have already been converted to MessageRowData
    // (used by the lazy visible-range callback for off-screen events).
    // `room_id` is the room whose encryption state gates URL previews (a
    // pop-out pane passes its own); empty means current_room_id_.
    void ensure_row_media_(const views::MessageRowData& row, bool fetch_avatars = true,
                           const std::string& room_id = {});

    // The timeline's visible rows changed (scroll / room enter / data update):
    // raise the priority of the still-pending media fetches backing the now-
    // visible rows so they download ahead of the off-screen backlog.
    void on_visible_rows_changed_(const std::vector<std::string>& keys);

    // Map visible media tokens → the request_ids still fetching them, dropping
    // keys with no live request. Split out of on_visible_rows_changed_ so the
    // key→request resolution is unit-testable without a live Client.
    std::vector<std::uint64_t>
    resolve_visible_request_ids_(const std::vector<std::string>& keys) const;

    // ── MSC4278 media-preview gating helpers ──────────────────────────────────
    // True when media in `room_id` should auto-load given the global + per-room
    // config. Resolves Mode::Private against the cached room join_rule (an
    // unknown / public join rule suppresses previews in Private mode).
    bool should_auto_preview_(const std::string& room_id) const;
    // True when a media item in `room_id` should auto-load, given its sender.
    // The user's own media (is_own) is exempt from public-room suppression in
    // Private mode (but not Off — "off means off"); see media_preview_policy.h.
    bool media_allowed_(const std::string& room_id, bool is_own) const;
    // True when a homeserver /preview_url request may be made for a link in
    // `room_id`. False for encrypted or unknown rooms (fail closed) unless
    // Settings::url_previews_in_encrypted_rooms is on.
    bool url_preview_fetch_allowed_(const std::string& room_id) const;
    // Resolve the effective preview mode for `room_id` (global config overlaid
    // with the per-room override) and report its cached join_rule.
    tesseract::Settings::MediaPreviews effective_preview_mode_(const std::string& room_id,
                                                               std::string& join_rule_out) const;
    // True when `event_id` in `room_id` should be rendered as a click-to-load
    // placeholder (preview suppressed AND not individually revealed). `is_own`
    // carries the exemption for the user's own media.
    bool media_preview_hidden_(const std::string& room_id, const std::string& event_id,
                               bool is_own) const;
    // Ensure the per-room override + join_rule for `room_id` is cached; kicks an
    // async fetch on a cache miss. Call on room switch.
    void ensure_room_preview_override_(const std::string& room_id);
    // Kick the media fetch for one revealed row (mirrors ensure_row_media_'s
    // image/sticker/video branch). Called from the message list's reveal click.
    // `room_id` is the row's room; empty means the main window's current one.
    void reveal_media_fetch_(const views::MessageRowData& row, const std::string& room_id = {});
    // Wire the message list's MSC4278 hidden-media predicate + reveal callback.
    // Each shell calls this once after creating room_view_ (and pop-out windows
    // call it on their own list).
    void wire_media_preview_gating_(views::MessageListView* ml);
    // Apply a settings-UI change to the MSC4278 config: write the Settings
    // mirror back to account-data, fetch newly-allowed media, and repaint.
    void apply_media_preview_config_();
    // Called once, on the UI thread, after a successful Accept commit whose
    // RoomSettingsChanges.media_override was populated (see
    // apply_room_settings_, which performs the actual server write on the
    // worker thread).
    void commit_room_media_preview_override_(const std::string& room_id, bool has_override,
                                             tesseract::MediaPreviewConfig::Mode mode);
    // Push the effective per-room override (from room_preview_overrides_,
    // defaulting to "no override" on a cache miss) into RoomSettingsView's
    // Media tab, if that view is currently open and showing `room_id`.
    void seed_room_media_section_(const std::string& room_id);

    // Kick an async GET /state fetch (Client::fetch_room_security_state_
    // async) for the four Security & Privacy tab fields and track its
    // request_id in pending_security_state_requests_.
    void fetch_room_security_state_(const std::string& room_id,
                                    const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // ── Emojis & Stickers tab (ImagePackEditorView), initial-testing
    // placement — see RoomSettingsView::set_image_pack_*.
    void seed_image_pack_tab_(const std::string& room_id, views::RoomSettingsView* target,
                              const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    // Wired (alongside on_accept) to each RoomSettingsView instance's
    // on_image_pack_images_needed — fired once per pack (every pack is
    // shown at once now, not just a single "selected" one) — pushes that
    // pack's images into `target`.
    void handle_image_pack_images_needed_(const std::string& pack_id,
                                          views::RoomSettingsView* target,
                                          const std::shared_ptr<AccountSession>& on_behalf_of = {});
    // Wired to each RoomSettingsView instance's on_image_pack_pending_image_added —
    // decodes a dropped/pasted image off-thread (decode_image_ is safe to
    // call from a worker) and pushes the local preview back into `target`
    // once ready.
    void handle_image_pack_pending_image_added_(std::uint64_t local_id, std::vector<uint8_t> bytes,
                                                std::string mime, views::RoomSettingsView* target);
    // Same decode-off-thread-then-post-back shape as
    // handle_image_pack_pending_image_added_ above, targeting the global
    // Settings "Emojis & Stickers" tab's personal-pack editor instead of a
    // per-room tab.
    void handle_user_pack_pending_image_added_(std::uint64_t local_id, std::vector<uint8_t> bytes,
                                               std::string mime, views::UserPackEditor* target);

    // Estimate how many trailing rows of a freshly-loaded snapshot could
    // plausibly be on screen, for build_rows_()'s synchronous media-prefetch
    // window.
    std::size_t media_prefetch_window_() const;

    // Build MessageRowData rows from an event snapshot: prep media, request
    // reply details, make_row_data. Used by every shell's timeline-reset and
    // message handlers (primary + secondary-window paths). room_id is the
    // room snapshot actually belongs to — NOT necessarily current_room_id_
    // (a pinned-open gallery can be showing a room the user has since
    // navigated away from, and secondary-window dispatch builds rows for
    // whichever room a pop-out displays) — so reply-detail resolution is
    // routed through main_room_pane_'s general (room_id-explicit) overload
    // rather than assuming the current room.
    std::vector<views::MessageRowData> build_rows_(const EventList& snapshot,
                                                   const std::string& room_id);
    // macOS hands primary-path events across the ObjC boundary as raw
    // pointers; this overload serves that path.
    std::vector<views::MessageRowData> build_rows_(const std::vector<Event*>& snapshot,
                                                   const std::string& room_id);

    // Secondary-window fan-out (primary-window mutation stays per-shell).
    void dispatch_timeline_reset_secondary_(const std::string& room_id, const EventList& snapshot);
    void dispatch_message_inserted_secondary_(const std::string& room_id, std::size_t index,
                                              const Event& ev);
    // For a backward-pagination batch (prepend) / live tail-append batch —
    // unlike dispatch_message_inserted_secondary_ above, these carry no SDK
    // index at all (position is always "front"/"back" of what's currently
    // displayed), so there's no index parameter to plumb through.
    void dispatch_message_prepended_secondary_(const std::string& room_id, const Event& ev);
    void dispatch_message_appended_secondary_(const std::string& room_id, const Event& ev);
    void dispatch_message_updated_secondary_(const std::string& room_id, std::size_t index,
                                             const Event& ev);
    void dispatch_message_removed_secondary_(const std::string& room_id, std::size_t index);
    // Refresh open pop-out windows' room metadata from rooms_.
    void update_secondary_room_infos_();

    // Update the rooms cache and call on_rooms_updated_() for the active account.
    void push_rooms_(std::string user_id, std::vector<RoomInfo> rooms);

    // Sets RoomInfo::bridge_overridden on every entry in `rooms` whose id is
    // in `overrides` (the account's bridge_not_bridged_overrides prefs).
    // Called once per push_rooms_ tick so every downstream consumer
    // (call button, threads button, RoomInfoPanel via RoomView::set_room)
    // sees a consistent view without each needing its own override lookup.
    static void apply_bridge_overrides_(std::vector<RoomInfo>& rooms,
                                        const std::vector<std::string>& overrides);

    // Toggles the local "not actually bridged" override for `room_id`,
    // persists it into the active account's im.gnomos.tesseract prefs, and
    // immediately refreshes the in-memory rooms_ cache + dependent UI (call
    // button, threads button, open info panels) without waiting for the next
    // sync tick. Called from RoomGeneralSection's override checkbox.
    // `session` is the account the override belongs to; null means the active one.
    void set_bridge_override_(const std::string& room_id, bool not_bridged,
                              const std::shared_ptr<AccountSession>& session = {});
    // The active account's default emoji skin tone (None when no account).
    // Pickers and :shortcode: autocomplete read it when they open / look up.
    tesseract::emoji::SkinTone emoji_skin_tone_();
    // Adopts a synced tone parked during the post-change echo window once
    // that window has passed (see AccountSession::emoji_skin_tone_set_at).
    void settle_emoji_skin_tone_();
    // Set it from a picker's tone menu and persist it to account data.
    void set_emoji_skin_tone_(tesseract::emoji::SkinTone tone);

    // Re-evaluates call-button / threads-button visibility and refreshes any
    // open info panel for `room_id` (main window + matching pop-outs) after
    // its effective bridged state changed — shared by set_bridge_override_
    // and the sync-echo path in handle_account_prefs_updated_ui_. Assumes
    // rooms_ / per_account_rooms_ have already been updated (apply_bridge_overrides_).
    void refresh_bridge_dependent_ui_(const std::string& room_id);

    // Update the invites cache and call on_invites_updated_() for the active account.
    void push_invites_(std::string user_id, std::vector<InviteInfo> invites);

    // Return a pointer to the InviteInfo for room_id, or nullptr when not found.
    const InviteInfo* find_invite_(const std::string& room_id) const;

    // Accept / decline / block a pending invitation asynchronously.
    // Each dispatches the SDK call on a worker thread and posts the result
    // back to the UI thread. accept navigates to the room on success;
    // decline and block remove the invite from the local list immediately.
    void accept_invite_async_(const std::string& room_id);
    void decline_invite_async_(const std::string& room_id);
    void block_invite_async_(const std::string& room_id, const std::string& inviter_id);

    // Update the my_knocks_ cache and call on_my_knocks_updated_() for the
    // active account. Mirrors push_invites_.
    void push_my_knocks_(std::string user_id, std::vector<KnockedRoomInfo> knocks);

    // Return a pointer to the KnockedRoomInfo for room_id, or nullptr when
    // not found.
    const KnockedRoomInfo* find_my_knock_(const std::string& room_id) const;

    // Send a knock (MSC2403) request for room_id_or_alias with an optional
    // reason. Dispatches on a worker thread; result delivered via
    // handle_room_action_complete_ui_ (RoomActionKind::Knock).
    // `via` supplies extra routing server names (a permalink's `?via=`); when
    // empty, join_room_command_ / knock_room_command_ fall back to any hints
    // stashed by open_matrix_link() for this room id/alias.
    void knock_room_command_(const std::string& room_id_or_alias, const std::string& reason,
                             std::vector<std::string> via = {},
                             const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Retract a pending knock — just leave_room_command_ under the hood,
    // since Room::leave() already handles the Knocked membership state.
    void retract_knock_command_(const std::string& room_id);

    // Subscribe/unsubscribe the admin-side KnockRequestsPanel to room_id's
    // live knock-request watcher. Called on panel open/close and room
    // switch; safe to call unsubscribe when nothing is subscribed.
    void
    subscribe_knock_requests_panel_(const std::string& room_id,
                                    const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    void unsubscribe_knock_requests_panel_();

    // Accept / decline / decline-and-ban a pending knock request
    // asynchronously, mirroring accept_invite_async_/decline_invite_async_.
    // accept has no navigation (the admin isn't joining anything); decline
    // and decline-and-ban remove the request from
    // current_room_knock_requests_ immediately (optimistic UI).
    void accept_knock_request_async_(const std::string& room_id, const std::string& user_id,
                                     const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    void
    decline_knock_request_async_(const std::string& room_id, const std::string& user_id,
                                 const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    void decline_and_ban_knock_request_async_(
        const std::string& room_id, const std::string& user_id, const std::string& reason,
        const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Slash-command async handlers — called from dispatch_room_send_ after the
    // command prefix is identified. Each enqueues async SDK work, so they must
    // run on the UI thread.
    void leave_room_command_(const std::string& room_id,
                             const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    // Shared "step back out" navigation once a Leave completes for a room
    // that was a space: pops space_stack_/space_nav_frames_ and hides the
    // space-root/room-preview panels exactly like the room list's own back
    // button (see each shell's on_space_back), so leaving doesn't strand the
    // UI on the now-gone space's summary.
    void leave_space_navigate_back_(const std::string& space_id);
    // The room list's own "back" button: exits one level of the sidebar's
    // "drilled into a space" browsing (space_stack_/space_nav_frames_).
    void space_back_command_();
    // The space the user is "in": the sidebar's drilled-into space if any,
    // else the main pane's room (empty if neither is meant to be a space).
    const std::string& effective_space_id_() const
    {
        return space_stack_.empty() ? current_room_id_ : space_stack_.back();
    }
    // True while the sidebar is drilled into `space_id`.
    bool sidebar_shows_space_(const std::string& space_id) const;
    // Pushes `space_id`'s cached unjoined summaries into the room list's
    // "Available to join" section, only if the sidebar is inside that space.
    void push_unjoined_to_sidebar_(const std::string& space_id);
    // Hides the space-root panel and forgets which space it was showing.
    void hide_space_root_();

    // ── Space picker sidebar (pinned spaces) ──────────────────────────────
    // Pins are per-account (AccountSession::pinned_spaces, synced in the
    // im.gnomos.tesseract account data). A pinned space gets a tab in the
    // picker column and is hidden from the room list.
    bool is_space_pinned_(const std::string& space_id) const;
    // Pinned *and* the picker is on screen. Without room for the picker
    // (collapsed sidebar, single-pane layout) pins are ignored, so the space
    // stays reachable from the room list.
    bool is_space_pin_active_(const std::string& space_id) const;
    void pin_space_(const std::string& space_id);
    void unpin_space_(const std::string& space_id);
    // Drag-reorder from the picker: moves `space_id` in the pinned list to sit
    // in front of `before_space_id` (empty = last) and saves.
    void reorder_pinned_space_(const std::string& space_id, const std::string& before_space_id);
    // Picker tab click: drill the sidebar into `space_id` (clicking the tab
    // that is already active opens that space's root panel instead).
    void select_picker_space_(const std::string& space_id);
    // Picker Home tab: back to the plain room list.
    void select_picker_home_();
    // Rebuilds the picker's tabs (name, avatar, aggregated unread) and its
    // active tab from the pinned list and `space_stack_`.
    void refresh_space_picker_();
    // Drops pinned spaces from a room-list model.
    void hide_pinned_spaces_(std::vector<RoomInfo>& rooms) const;
    // Tail shared by every "step out of a space" path, after space_stack_ has
    // been popped: re-filters the room list, then restores and pops the
    // matching SpaceNavFrame.
    void finish_space_pop_();
    void join_room_command_(const std::string& room_id_or_alias, std::vector<std::string> via = {},
                            const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    void invite_user_command_(const std::string& room_id, const std::string& user_id,
                              const std::string& reason = "",
                              const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    // Kick / ban / unban user_id in room_id; failures go to the status line
    // (see pending_moderations_). `reason` empty = none.
    void moderate_member_(ModerationAction action, const std::string& room_id,
                          const std::string& user_id, const std::string& display_name,
                          const std::string& reason, std::function<void(bool ok)> done = {},
                          const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    // Set user_id's power level in room_id (room info panel's "Change power
    // level…" dialog); failures go to the status line like moderate_member_.
    void set_member_power_level_(const std::string& room_id, const std::string& user_id,
                                 const std::string& display_name, std::int64_t level,
                                 const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // AddRoomView's Join tab: async MSC3266 room summary lookup (no async
    // get_room_summary exists, so this dispatches the blocking call on a
    // worker thread itself, guarded by join_room_lookup_gen_). Populates
    // main_app_->add_room_view()->join_view() with the result.
    void lookup_room_command_(const std::string& room_id_or_alias);

    // AddRoomView's Create tab: dispatches Client::create_room_async;
    // outcome delivered via on_create_room_outcome_ui_.
    void create_room_command_(const RoomCreateOptions& options);

    // Result of dispatch_room_send_. When `handled_as_command` is true a slash
    // command consumed the input (and `send_result` is unset/default); the
    // caller should clear its composer unconditionally. When false the input
    // was a normal send and `send_result` carries the dispatch_compose_send
    // outcome so the caller can clear on success or surface the error.
    struct RoomSendOutcome
    {
        bool handled_as_command = false;
        tesseract::Result send_result;
    };

    // Unified slash-command dispatch ladder shared by every composer send path
    // (the four shells' on_send handlers and RoomWindowBase::send_message_).
    void report_unsent_message_(const std::string& user_id, const std::string& room_id,
                                const std::string& body, const tesseract::Result& result);
    RoomSendOutcome
    // `command_text` is the plain-text input chat commands parse (mentions as raw
    // IDs); empty means `body`. Only the command ladder reads it: a normal send
    // still uses `body` / `formatted_body`. `origin` is the pane the input came
    // from (null = the main pane).
    dispatch_room_send_(const std::string& room_id, const std::string& body,
                        const std::string& formatted_body,
                        const std::shared_ptr<AccountSession>& on_behalf_of = nullptr,
                        const std::string& command_text = {}, RoomPane* origin = nullptr);

    // Recompute the aggregate from per_account_rooms_ and fire
    // on_tray_unread_changed_ / on_dock_badge_changed_ only when the values
    // differ from the last call.  Called from push_rooms_ and mark_room_read_.
    void notify_tray_unread_();

    // Sum notification_count across every room in every signed-in account.
    uint64_t compute_dock_notification_count_() const;

    // find_existing_dm() against the active account's cached rooms_.
    std::string find_existing_dm_(const std::string& user_id) const;

    // Async: compute cache directory sizes on a worker thread, then invoke
    // callback(local, sdk, memory, mem_hits, mem_misses, disk_hits,
    // disk_misses) on the UI thread. No-op when not signed in.
    void compute_cache_sizes_(
        std::function<void(uint64_t local, uint64_t sdk, uint64_t memory, uint64_t mem_hits,
                           uint64_t mem_misses, uint64_t disk_hits, uint64_t disk_misses)>
            callback);

    // Async: delete all on-disk caches best-effort (media files, waveform DB),
    // clear in-memory image maps, reinit the waveform store, then hand off to
    // restart_sdk_begin_() for the full SDK wipe + in-place re-restore and UI
    // rebuild, which calls recompute_callback with fresh sizes when it lands.
    void clear_all_caches_(
        std::function<void(uint64_t local, uint64_t sdk, uint64_t memory, uint64_t mem_hits,
                           uint64_t mem_misses, uint64_t disk_hits, uint64_t disk_misses)>
            recompute_callback);

    // "Restart now" (e.g. after a language change): start a replacement
    // instance with relaunch_args(), then quit this one. Refuses (status
    // message) during a call, and when the new instance can't be started.
    void restart_app_();

    // "Clear all caches" reset, modelled on a logout+login: tear down the
    // account's whole UI (close pop-outs, forget the tab layout, empty the room
    // list and per-account caches) on the UI thread, then on mut_pool_ run the
    // blocking SDK sequence (push an empty tab layout, stop_sync, clear_caches,
    // restore_session [retried once], start_sync), then rebuild the UI via
    // refresh_account_ui_after_switch_() and recompute the cache sizes. Must be
    // called on the UI thread. No-op when not signed in or the session JSON is
    // missing.
    void restart_sdk_begin_(
        std::function<void(uint64_t local, uint64_t sdk, uint64_t memory, uint64_t mem_hits,
                           uint64_t mem_misses, uint64_t disk_hits, uint64_t disk_misses)>
            recompute_callback);

    // The per-account preference pushes a started client needs; shared by the
    // startup restore and reload_clients_for_encryption_change_(). Worker-safe.
    void apply_account_prefs_(tesseract::Client& client);

    // True when the saved encryption flags differ from the ones the running
    // clients were built with.
    static bool encryption_flags_pending_();

    // Settings just closed: reload the clients if a flag changed (or, from the
    // login screen, only update the flags for the next client).
    void apply_encryption_flags_after_settings_(bool from_login);

    // Rebuild every signed-in account's SDK client in place (no store wipe, UI
    // kept) behind an undismissable BusyDialog so the encryption flags apply
    // without a restart. UI thread only; no-op without a pending change.
    void reload_clients_for_encryption_change_();
    // The per-window halves of the reload: drop what the old client held
    // (collecting this window's pop-out subscriptions), then bring the UI back.
    using PopoutSubscriptions =
        std::vector<std::pair<std::shared_ptr<AccountSession>, std::string>>;
    void prepare_for_client_reload_(PopoutSubscriptions& popout_subs);
    void finish_client_reload_(const std::string& first_error);

public:
    // Pure function: returns {has_unread, has_highlight} computed across every
    // account's room list. has_unread is true iff some room has
    // notification_count > 0; has_highlight is true iff some room has
    // highlight_count > 0. Exposed as a public static so the unit test can
    // exercise it without standing up a real shell.
    static std::pair<bool, bool>
    compute_tray_unread(const std::unordered_map<std::string, std::vector<RoomInfo>>& by_account);

    // Pure function: true iff some room in `rooms` has notification_count > 0.
    // Same predicate compute_tray_unread uses per-account, exposed standalone
    // so callers can ask about a single account's room list (e.g. one
    // AccountPicker row) without aggregating across every signed-in account.
    static bool account_has_unread(const std::vector<RoomInfo>& rooms);

    // True iff some signed-in account *other than* the active one
    // (my_user_id_) has an unread notification. Drives the sidebar
    // UserInfo's notification dot — a hint that a background account has
    // something waiting, distinct from compute_tray_unread's fully
    // cross-account aggregate used for the tray icon.
    bool other_accounts_have_unread() const;

    // True iff `user_id` has a cached room list with an unread notification.
    // False if the account isn't in per_account_rooms_ yet. Public (unlike
    // per_account_rooms_ itself) so AccountPicker entry-building code doesn't
    // need direct access to the map.
    bool account_has_unread_for(const std::string& user_id) const;

    // One AccountPicker row per signed-in account (active flag, unread dot),
    // and a fetch of each avatar. Every shell's picker calls this.
    std::vector<views::AccountEntry> build_account_picker_entries_();

    // Pure function: returns the room id of an existing 1:1 DM with `user_id`
    // (the first room marked direct whose counterpart matches), or empty when
    // none is found. Lets a shell switch to an already-open DM synchronously
    // instead of waiting on the async get_or_create_dm round-trip. Exposed as a
    // public static so the lookup can be unit-tested without a live shell.
    static std::string find_existing_dm(const std::vector<RoomInfo>& rooms,
                                        const std::string& user_id);

    // Invoked by each shell's native status-bar click handling when a click
    // lands on the bar but not on a hyperlink segment. Public (unlike
    // on_persistent_status_activate_ itself) because that click handling is
    // typically a free function tied to a native window class, not a
    // ShellBase member — see e.g. MainWindow.cpp's status_bar_wnd_proc. A
    // no-op when nothing currently claims the persistent-status slot.
    void trigger_persistent_status_click_()
    {
        if (on_persistent_status_activate_)
        {
            auto cb = on_persistent_status_activate_;
            cb();
        }
    }

protected:
    // Fire-and-forget: write per-room notification mode push rules to the server.
    void set_room_notification_mode_(const std::string& room_id, const std::string& mode,
                                     const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Fire-and-forget: toggle the room's m.favourite / m.lowpriority tag.
    // The two are mutually exclusive server-side.
    void set_room_favourite_(const std::string& room_id, bool value,
                             const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    void set_room_low_priority_(const std::string& room_id, bool value,
                                const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Mark pagination as complete for room_id, as shown by account user_id
    // (empty: the active account — the platform shells' main-window path).
    void push_paginate_result_(std::string room_id, bool reached_start,
                               const std::string& user_id = {});

    // Scroll the room message list to event_id, paginating backwards until
    // found. Stores a deferred scroll in the MessageListView so arrange()
    // applies it after row_offsets_ are rebuilt each pass.
    void try_scroll_to_room_event_(const std::string& event_id);

    // ── Message search (Ctrl+Shift+F global overlay) ──────────────────────
    // Issue a global FTS query on the active account (allocates a request_id,
    // tracked in search_pending_queries_). Results land in handle_search_*_ui_.
    void handle_search_query_(const std::string& query);
    void handle_search_results_ui_(std::uint64_t request_id,
                                   std::vector<tesseract::SearchHit> results);
    void handle_search_failed_ui_(std::uint64_t request_id, const std::string& message);

    // ── Room directory browsing (AddRoomView's Browse tab) ────────────────
    void
    handle_room_directory_search_results_ui_(std::uint64_t request_id,
                                             std::vector<tesseract::RoomDirectoryEntry> entries,
                                             bool reached_end);
    void handle_room_directory_search_failed_ui_(std::uint64_t request_id,
                                                 const std::string& message);
    // Open the result's room and scroll/highlight the matching event.
    void handle_forward_done_ui_(std::uint64_t request_id);
    void handle_forward_failed_ui_(std::uint64_t request_id, const std::string& message);
    void handle_search_result_activated_(const std::string& room_id, const std::string& event_id);

    // Monotonic id for the latest issued search; stale responses are dropped.
    std::uint64_t search_request_id_ = 0;
    // request_id → the query string it was issued for (so a response can be
    // tagged for the overlay's stale-drop check); erased on completion.
    std::unordered_map<std::uint64_t, std::string> search_pending_queries_;

    // ── Per-room "find in conversation" search (Ctrl+F / Cmd+F) ──────────
    void
    handle_in_room_search_query_(const std::string& query,
                                 const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);
    void handle_in_room_search_results_ui_(std::uint64_t request_id,
                                           std::vector<tesseract::SearchHit> results);
    void handle_in_room_search_failed_ui_(std::uint64_t request_id, const std::string& message);
    void in_room_search_navigate_(int delta);
    void set_in_room_search_paginate_(bool enabled);
    void in_room_search_focus_current_();
    void in_room_search_maybe_paginate_(bool at_oldest_boundary);
    void in_room_search_apply_highlights_();
    void in_room_search_clear_();
    // Returns the active RoomSearchBar, or nullptr when unavailable.
    views::RoomSearchBar* in_room_search_bar_() const;

    std::uint64_t in_room_search_request_id_ = 0;
    std::unordered_map<std::uint64_t, std::string> in_room_search_pending_;
    std::string in_room_search_room_id_;
    // Account searching; a pop-out's may not be the active one.
    std::weak_ptr<AccountSession> in_room_search_acting_;
    // The searching pop-out's account; null for the main window, which acts
    // with client_.
    std::shared_ptr<AccountSession> in_room_search_session_() const
    {
        return in_room_search_in_popout_() ? in_room_search_acting_.lock() : nullptr;
    }
    // True while a pop-out, not the main window, is searching.
    bool in_room_search_in_popout_() const
    {
        return in_room_search_active_rv_ && in_room_search_active_rv_ != room_view_;
    }
    // Non-null while a popout window's search is active; nullptr means the
    // main window's room_view_ is the search target.
    views::RoomView* in_room_search_active_rv_ = nullptr;
    RoomWindowBase* in_room_search_active_win_ = nullptr;
    std::vector<tesseract::SearchHit> in_room_search_matches_;
    int in_room_search_current_ = -1;
    bool in_room_search_paginate_ = false;
    // Set when pagination was triggered by the in-room search; cleared when
    // handle_paginate_result_ui_ re-runs the query.
    bool in_room_search_rerun_on_paginate_ = false;
    // When true, the next results delivery should focus the oldest match (index 0).
    // Set when UP-at-oldest triggers back-pagination.
    bool in_room_search_goto_oldest_ = false;
    // Set alongside in_room_search_rerun_on_paginate_ so the results handler
    // can detect a paginate-triggered re-run and continue if no new matches.
    bool in_room_search_paginate_rerun_ = false;
    int in_room_search_prev_match_count_ = 0;

    // ── Find-in-thread search (ThreadView's own search bar) ──────────────
    // Deliberately not a generalization of the in-room search machinery
    // above: threads have no equivalent "paginate older history while
    // searching" concept (a thread's messages are already fully loaded via
    // subscribe_thread, not lazily backfilled like the main room), and
    // thread panels never appear in popout windows — so this is a smaller,
    // self-contained state set rather than a third mode threaded through
    // every in_room_search_* function above.
    // `pane` is the window searching; null means the main one.
    void handle_thread_search_query_(const std::string& query, RoomPane* pane = nullptr);
    RoomPane* thread_search_target_() const;
    views::RoomView* thread_search_room_view_() const;
    RoomPane* thread_search_pane_ = nullptr;
    void handle_thread_search_results_ui_(std::uint64_t request_id,
                                          std::vector<tesseract::SearchHit> results);
    void handle_thread_search_failed_ui_(std::uint64_t request_id, const std::string& message);
    void thread_search_navigate_(int delta);
    void thread_search_focus_current_();
    void thread_search_apply_highlights_();
    void thread_search_clear_();
    // Returns the open thread's search bar, or nullptr when unavailable.
    views::RoomSearchBar* thread_search_bar_() const;

    std::uint64_t thread_search_request_id_ = 0;
    std::unordered_map<std::uint64_t, std::string> thread_search_pending_;
    std::vector<tesseract::SearchHit> thread_search_matches_;
    int thread_search_current_ = -1;

    // Event ID we are currently paginating towards (empty when idle).
    std::string pending_scroll_room_event_id_;

    // MSC3030 initiation (begin_focused_subscription_/handle_date_jump_/
    // request_forward_history_/return_to_live_) now lives on RoomPane —
    // see its "MSC3030" section. Every call site routes through
    // main_room_pane_ (any live pane can serve as the entry point for an
    // explicit room_id, same as ensure_reply_details_). The completion-side
    // restore (below, in handle_timeline_reset_ui_) stays main-window-only —
    // see tests/cpp/test_room_switch_gate.cpp for why.

    // MSC3030: clear stale focused-timeline state when (re-)entering a room via
    // the live room-selection path.  Must be called before subscribe_room() so
    // that the subsequent handle_timeline_reset_ui_() sees is_focused == false.
    void clear_focused_state_(const std::string& room_id);

    // Restore a saved tab session: populates tabs_ from room_ids (filtered to
    // those present in rooms_ and not spaces), sets the active tab to
    // active_room_id, then fires on_tab_state_changed_ui_() once.
    // Returns true when at least one tab was found and the session was applied.
    bool try_restore_tab_session_(const std::vector<std::string>& room_ids,
                                  const std::string& active_room_id);

    // ── Room media gallery ("Media (N)" row → RoomMediaView overlay) ──────
    // The gallery reuses the room's already-active Timeline subscription
    // (no dedicated Rust/FFI surface) and filters raw pagination batches to
    // Image/Video client-side, so a single scroll-to-top gesture may need
    // several backend round-trips in a media-sparse room.
    void handle_media_view_paginate_result_ui_(std::uint64_t request_id, bool ok,
                                               bool reached_start, std::uint64_t media_count,
                                               std::string message);

    // Completion callback for load_room_media_page_async. Shares the
    // media_view_paginate_owners_ map + next_paginate_id_ id space with the
    // network path, but a DB-page request is NEVER entered in
    // pending_paginates_ — the two completion paths stay strictly separate so
    // a DB request id can't be misrouted into the network retry loop.
    void handle_room_media_page_ui_(std::uint64_t request_id,
                                    std::vector<tesseract::MediaIndexRow> rows, bool reached_db_end,
                                    std::uint64_t total);

    // Per-gesture safety cap, not the primary stop condition — that's
    // reached_start / kMediaViewMinTotal (see RoomPane::
    // handle_media_view_paginate_result_). A media-sparse-relative-to-
    // volume room can legitimately need far more than a handful of rounds;
    // this cap exists purely to bound a single gesture against a
    // pathological room that never reports reached_start (e.g. an SDK-side
    // edge case), not to limit normal "keep going until there's enough to
    // show" behavior.
    static constexpr int kMediaViewMaxRetries = 200; // 200*kPaginationBatch raw events/gesture
    // Fallback floor used only when RoomMediaView::estimated_capacity()
    // reports 0 — i.e. the widget hasn't been arranged with a real viewport
    // yet (its very first open() this session; see that method's doc
    // comment). Once real geometry is known, the actual target is
    // estimated_capacity() itself (the widget's true grid capacity), not
    // this constant — using a fixed small number as the *real* target was
    // the bug: it stopped pagination as soon as a handful of items turned
    // up, long before the real (often much larger) viewport was full.
    static constexpr std::uint64_t kMediaViewMinTotal = 6;
    // Max allowed gap between RoomPane's own media_view_known_media_count_
    // and the gallery widget's actually-rendered item_count() before the
    // automatic chain pauses firing further rounds. Keeps the slower
    // diff-streaming task (see paginate_media_view_back_async's doc comment
    // — it does per-event async work: sender-profile resolution,
    // formatting, receipts, search indexing, far more than a pagination
    // round's often-local-store-only work) from falling arbitrarily far
    // behind a fast run of rounds. Without this, dozens of rounds' worth of
    // raw events pile up unconverted, rendering looks stalled, then
    // everything appears at once ("huge bunch") once it drains.
    static constexpr std::uint64_t kMediaViewMaxRenderGap = 24;
    // Safety-net upper bound on how long a paused (render-gap-limited) chain
    // waits for RoomPane::feed_gallery_live_/feed_gallery_prepend_batch_ to
    // signal catch-up before firing anyway. Should essentially never trigger
    // in practice — the streaming task always makes forward progress — but
    // bounds worst-case latency against any edge case that stalls rendering
    // entirely.
    static constexpr int kMediaViewPauseFallbackMs = 3000;
    // Cap on concurrent media fetches the gallery's image provider will
    // kick off. A dense thumbnail grid can make dozens of cells newly
    // visible in one paint pass (opening the gallery, a big scroll) — far
    // more than the sparser main timeline ever shows at once. Kicking a
    // fetch for all of them simultaneously floods the disk-read/decode
    // pipeline and lands a burst of UI-thread completions (cache store +
    // repaint) in a tight window, which reads as stutter/freeze even
    // though each individual hop is off-thread. Checked against the
    // *global* media_fetches_in_flight_ size (not gallery-scoped) —
    // simpler than per-group bookkeeping and the goal is just "don't pile
    // more concurrent work onto an already-busy pipeline," regardless of
    // source. Cells beyond the cap stay on the placeholder; each
    // completion's repaint re-evaluates them, so the backlog drains
    // itself in waves as slots free up rather than needing an explicit
    // retry/timer mechanism.
    static constexpr std::size_t kMaxConcurrentMediaFetches = 8;

    // Send public m.read and private m.read.private receipts for event_id in
    // room_id if it differs from the last one sent this session, and schedule
    // the deferred m.fully_read move (see pending_fully_read_). No-op when
    // either arg is empty.
    void maybe_send_read_receipt_(const std::string& room_id, const std::string& event_id,
                                  const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Send the pending m.fully_read for `key` (see pending_fully_read_) now.
    void flush_fully_read_(const std::string& key);
    // Tell every pane showing room_id that its m.fully_read has moved.
    void notify_fully_read_moved_(const std::string& user_id, const std::string& room_id);

    // True when user_id's room_id is on screen (main window or a pop-out).
    bool room_is_shown_(const std::string& user_id, const std::string& room_id) const;

public:
    // Send every pending m.fully_read (only user_id's, when given) now,
    // synchronously. Call before a client stops — app quit, logout, cache
    // wipe — so a divider the user has read past doesn't come back on the
    // next launch or on other clients. UI-thread only.
    void flush_pending_fully_read_now_(const std::string& user_id = {});

protected:
    // Send MSC3771 threaded read receipts for the thread rooted at
    // `thread_root` in `room_id` (targeting the thread's latest reply),
    // deduped on `event_id` — the newest reply currently visible in the
    // open thread panel. Clears that thread's unread dot. No-op on empty
    // args.
    void
    maybe_send_thread_read_receipt_(const std::string& room_id, const std::string& thread_root,
                                    const std::string& event_id,
                                    const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Drop all last_sent_thread_receipt_ dedup entries for `room_id` (called
    // when the room is evicted from the warm/idle LRU, mirroring the
    // last_sent_receipt_ .erase() alongside it).
    void forget_thread_receipts_(const std::string& room_id);

    // Send threaded read receipts for every unread thread in `room_id` — the
    // thread-list panel's "mark all as read" button. Wraps the batched
    // Client::mark_all_threads_read FFI on the worker pool.
    void mark_all_threads_read_(const std::string& room_id,
                                const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Follow / unfollow a thread (MSC4306) via Client::set_thread_followed on
    // the worker pool. The Rust side fires on_threads_updated on success, so
    // the list re-queries without local bookkeeping.
    void set_thread_followed_(const std::string& room_id, const std::string& thread_root_id,
                              bool follow,
                              const std::shared_ptr<AccountSession>& on_behalf_of = nullptr);

    // Optimistically zero the unread count for room_id in the local room list
    // and dispatch mark_room_as_read asynchronously. Call on room open so the
    // unread badge clears immediately without waiting for a sync round-trip.
    // A room that is on screen keeps its m.fully_read marker where it is —
    // the deferred receipt path moves it once the user has seen the divider.
    void mark_room_read_(const std::string& room_id);

    // Update last_room_list_state_.  Shells call refresh_sync_status_() after
    // this to update native UI.
    void push_room_list_state_(RoomListState state);

    // One-time check after push_rooms_(): if recovery is Disabled or Incomplete,
    // raise the encryption-setup overlay. Guards on encryption_setup_shown_ and
    // encryption_setup_dismissed_ so the overlay is shown at most once per session.
    void check_encryption_setup_();

    // Clears the shown/dismissed guards check_encryption_setup_ uses to only
    // raise the overlay once, then re-runs it — letting the user reopen the
    // dialog deliberately (verify_session_menu_callback_ above) rather than
    // waiting for it to reappear on its own.
    void reopen_encryption_setup_();

    // ── Silent encryption setup (new accounts) ────────────────────────────
    // A brand-new account (recovery Disabled, no identity made elsewhere)
    // never sees the setup dialog: Tesseract enables recovery itself, keeps
    // the generated key in the OS keychain and flags it in
    // Settings::recovery_key_unsaved until the user saves it from the
    // SaveKey reminder.
    bool begin_silent_recovery_setup_(const std::shared_ptr<AccountSession>& sess);
    // Progress of a silent enable_recovery for `uid` (step 4 = done with
    // the key, 5 = failed).
    void handle_silent_recovery_progress_(const std::string& uid, uint8_t step,
                                          const std::string& key_or_error);
    void silent_recovery_failed_(const std::string& uid);
    // The account's backup was turned off by the user (seen on the server
    // before a silent setup): record it and don't set it up silently.
    void silent_recovery_declined_(const std::string& uid);
    // A device whose account has recovery but this device lacks its secrets:
    // when the keychain still holds the key Tesseract made (e.g. after the
    // app's data was wiped), unlock with it without asking. Returns true when
    // an attempt started (looking up the key included); `on_failed` runs on
    // the UI thread when there's no stored key or it doesn't unlock.
    bool try_silent_unlock_(const std::shared_ptr<AccountSession>& sess,
                            std::function<void()> on_failed);
    // Silent recovery setup and everything built on it (the key held in
    // secure storage, the SaveKey reminder, the sign-out offer, silent
    // unlock). Defaults to the TESSERACT_ENABLE_SILENT_RECOVERY_SETUP build
    // option; off restores the setup dialog. A member so tests can cover both.
#ifdef TESSERACT_SILENT_RECOVERY_SETUP_ENABLED
    bool silent_recovery_setup_enabled_ = true;
#else
    bool silent_recovery_setup_enabled_ = false;
#endif
    // True while a silent setup for `uid` is in flight or waiting out its
    // retry backoff: nothing should offer (or start) another setup meanwhile.
    bool silent_recovery_pending_(const std::string& uid) const;
    // True once silent setup for `uid` has failed kSilentRecoveryMaxFailures
    // times: only then is the user asked to set recovery up themselves.
    bool silent_recovery_exhausted_(const std::string& uid) const;
    // The Recover dialog for `sess`, unless the key Tesseract keeps for it
    // unlocks the device silently first. Shared by the first-login gate and
    // check_encryption_setup_.
    void show_recover_or_silent_unlock_(const std::shared_ptr<AccountSession>& sess);
    // Reminder strip / SaveKey dialog: show the key Tesseract is holding.
    // `before_sign_out`: the user asked to sign out with the key unsaved.
    void open_save_key_dialog_(bool before_sign_out = false);
    // Forget that `uid` has an unsaved key Tesseract made: the flag, its
    // reminder snooze and dismissal count, and any in-memory copy (not the
    // secure-storage entry — callers decide that).
    void clear_unsaved_recovery_key_state_(const std::string& uid);
    // The SaveKey reminder's own snooze (1, 3, 7, then 14 days).
    void snooze_save_key_reminder_(const std::string& uid);
    // The user confirmed they saved the recovery key: stop reminding, and
    // delete Tesseract's copy unless they opted to keep it on this device.
    void mark_recovery_key_saved_(const std::string& uid, bool keep_on_device);

    // ── Sign-out with an unsaved recovery key ─────────────────────────────
    // Every shell's sign-out entry point calls this first. While the active
    // account's recovery key is unsaved it opens the SaveKey dialog instead
    // and returns true; `proceed` (the shell's own sign-out, re-entered) runs
    // once the user has saved the key or chosen to sign out without saving.
    bool intercept_sign_out_for_unsaved_key_(std::function<void()> proceed);
    // `remove_key`: "Sign out and delete the key" — don't keep an unsaved key
    // on this computer.
    void proceed_sign_out_(bool remove_key = false);
    void cancel_sign_out_();
    // AutoSetupNotice › "Turn off backup": disable recovery (async), forget
    // the held key and remember not to set it up silently again.
    void turn_off_silent_recovery_();
    // The next sign-out isn't the user's choice (an expired session dropping
    // to the login screen): don't offer to save the key first. It's kept for
    // the next sign-in anyway (settle_recovery_key_on_sign_out_).
    void skip_unsaved_key_check_for_next_sign_out_();
    // logout_active_account_impl_: drop the account's stored recovery key and
    // reminder state — unless it's unsaved, when the stored copy is the only
    // one and stays for the next sign-in.
    void settle_recovery_key_on_sign_out_(const std::string& uid);
    std::function<void()> pending_sign_out_;
    std::string pending_sign_out_uid_;
    std::string sign_out_confirmed_uid_;
    // The account being signed out with "Sign out and delete the key".
    std::string sign_out_remove_key_uid_;
    // The account the SaveKey dialog was opened for: its buttons act on it.
    std::string save_key_dialog_uid_;

    // The SDK calls behind the silent paths, and the secure-storage entry
    // (on a worker: the OS keyring can block; results come back on the UI
    // thread). Virtual so tests can run them without a client or keyring.
    virtual void run_silent_enable_recovery_(std::shared_ptr<AccountSession> sess);
    virtual void run_silent_recover_(std::shared_ptr<AccountSession> sess, std::string key,
                                     std::function<void(bool ok)> done);
    virtual void
    load_stored_recovery_key_(const std::string& uid,
                              std::function<void(tesseract::SecretStore::RecoveryKeyLookup)> done);
    virtual void store_recovery_key_(const std::string& uid, const std::string& key,
                                     std::function<void(bool stored)> done);
    virtual void forget_stored_recovery_key_(const std::string& uid);

    // Accounts with a silent enable_recovery in flight.
    std::set<std::string> silent_recovery_in_flight_;
    // Accounts whose silent setup started at their first sign-in here (just
    // registered); any other silently set-up account gets the
    // AutoSetupNotice explaining what happened.
    std::set<std::string> silent_recovery_new_account_;
    // Per account: failed silent attempts, and when the next may start.
    std::map<std::string, int> silent_recovery_failures_;
    std::map<std::string, std::int64_t> silent_recovery_retry_after_;
    // Accounts a silent unlock was already tried for this session.
    std::set<std::string> silent_unlock_tried_;
    // Accounts whose recovery the dialog is setting up (enable_recovery from
    // the dialog, until its step 4/5): their "done" replaces the account's
    // recovery, unlike recover()'s.
    std::set<std::string> dialog_recovery_setup_users_;
    // A generated key the keychain refused, held for this session only.
    std::map<std::string, std::string> unstored_recovery_keys_;
    static constexpr int kSilentRecoveryMaxFailures = 3;
    static constexpr std::int64_t kSilentRecoveryRetrySeconds = 10 * 60;

private:
    // Built by the constructor; see post_to_ui_alive_().
    std::optional<tk::UiPoster<std::function<void(std::function<void()>)>>> alive_poster_;

private:
    // intentionally empty — all other state is protected so shells can reset it
    // on logout / account-switch without needing friend declarations.
};

} // namespace tesseract
