#include "app/ShellBase.h"
#include "app/DeferredTeardown.h"
#include "app/EventHandlerBase.h"
#include "tk/i18n.h"
#include "views/MainAppWidget.h"
#include <tesseract/session_store.h>
#include <tesseract/prefs.h>
#include <algorithm>
#include <chrono>
#include <system_error>

namespace tesseract
{

// Arm the pending-login OAuth flow's temp directory. Installed (via a
// shell-native one-liner lambda) as the LoginView's on-begin-oauth
// callback: the user_id isn't known until await_oauth completes, so the
// OAuth round-trip runs against a per-attempt "pending-<ms>" directory
// that finalize-login later renames to accounts/<sanitized-uid>/.
//
// Idempotent: returns immediately if pending_login_temp_dir_ is already
// set. Computes a unique "pending-<ms>" dir under SessionStore::account_dir,
// creates it, and points pending_login_client_'s data dir at its
// "matrix-store" subdir. Operates on the ShellBase pending_login_* members.
void ShellBase::arm_pending_login_()
{
    if (!pending_login_temp_dir_.empty())
    {
        return;
    }
    // The timestamp only needs to make the temp dir name unique for this login
    // attempt; nothing parses it back, so a portable std::chrono source serves
    // every platform (no need for QDateTime / per-shell clocks).
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::system_clock::now().time_since_epoch())
                        .count();
    pending_login_temp_dir_ = tesseract::SessionStore::account_dir("pending-" + std::to_string(ms));
    std::error_code ec;
    std::filesystem::create_directories(pending_login_temp_dir_, ec);
    pending_login_client_->set_data_dir((pending_login_temp_dir_ / "matrix-store").string());
}

// Blocking half of restore: legacy-layout migration, index load, and per-
// account Client construction / restore_session / identity+prefs fetch,
// plus make_account_bridge_ + start_sync (both confirmed background-safe
// — see RestoredAccountIO). Calls the virtual make_account_bridge_ hook
// (so it can't be static), but otherwise touches only SessionStore
// statics and locally-owned objects — no mutable ShellBase state — so
// it's safe to call from any thread, including mut_pool_'s worker
// thread. This is deliberately where the expensive per-account work
// lives: restore_session and start_sync both block on real Rust-side
// I/O/setup, so keeping them off the UI thread is the whole point of the
// async entry point below.
//
// `network_available` is a pre-computed, UI-thread result of
// tk::Host::is_network_available() (Host isn't reachable from this
// worker-thread-safe method itself — see restore_all_accounts_async_'s
// doc comment). When false, every stored account is short-circuited
// straight to a failed/network_unavailable result without attempting
// the always-network-bound Client::restore_session() call (see
// sdk/src/oauth.rs's build_configured_client(), which performs
// well-known discovery unconditionally). Defaults to true so existing
// callers (tests, restore_all_accounts_()) keep today's always-attempt
// behavior.
ShellBase::RestoreIOResult ShellBase::restore_all_accounts_blocking_(bool network_available)
{
    RestoreIOResult io;

    // One-shot migration from the legacy single-account layout. Runs once per
    // install before any Client is constructed; idempotent on every subsequent
    // launch.
    tesseract::SessionStore::migrate_legacy_layout();

    // Delete any account folder left behind by allocate_account_dir()
    // picking a fresh name instead of colliding with a still-locked
    // leftover from a previous session (see its doc comment). This process
    // has no live handle on anything from a previous run, so an orphaned
    // folder is now safe to delete outright. Same "before any Client
    // exists" timing as the migration above.
    tesseract::SessionStore::sweep_orphaned_account_dirs();

    // Restore every account on disk, in index order, so notifications fire for
    // any of them while the user works in the foreground one.
    auto index = tesseract::SessionStore::load_index();
    io.active_user_id_hint = index.active_user_id;

    for (const auto& uid : index.user_ids)
    {
        if (!network_available)
        {
            io.any_restore_failed = true;
            io.network_unavailable = true;
            continue;
        }

        auto found = tesseract::SessionStore::lookup_account_with_key(uid);
        using Lookup = tesseract::SessionStore::AccountLookup::Status;
        if (found.status != Lookup::Found)
        {
            (found.status == Lookup::Unreadable ? io.unreadable_session_user_ids
                                                : io.missing_session_user_ids)
                .push_back(uid);
            continue;
        }
        const auto* loaded = &found.account;

        RestoredAccountIO acc;
        acc.client = std::make_unique<tesseract::Client>();
        acc.client->set_data_dir(tesseract::SessionStore::sdk_store_dir(uid).string());
        // Empty store_key is a permanent, valid state for any account that
        // predates store encryption — the store just opens unencrypted, same
        // as before this existed. See SessionStore::LoadedAccount.
        if (!loaded->store_key.empty())
        {
            acc.client->set_store_key(loaded->store_key);
        }

        auto res = acc.client->restore_session(loaded->session_json);
        if (!res)
        {
            io.restore_error = res.message;
            io.any_restore_failed = true;
            continue;
        }

        acc.user_id = acc.client->get_user_id();
        acc.display_name = acc.client->get_display_name();
        acc.avatar_url = acc.client->get_avatar_url();
        {
            acc.prefs_json = acc.client->load_prefs_json();
            auto prefs = tesseract::Prefs::parse(acc.prefs_json);
            acc.last_room = prefs.last_room;
            acc.open_rooms = prefs.open_rooms;
            acc.recent_rooms = prefs.recent_rooms;
            acc.bridge_not_bridged_overrides = prefs.bridge_not_bridged_overrides;
            acc.emoji_skin_tone = tesseract::emoji::skin_tone_from_key(prefs.emoji_skin_tone);
        }

        // Bridge construction + start_sync are the expensive part of restore
        // (start_sync blocks on real Rust-side sliding-sync/room-list setup)
        // and are both confirmed background-safe, so they happen here rather
        // than in finish_restore_accounts_ui_() on the UI thread.
        acc.bridge = make_account_bridge_(acc.user_id);
        acc.client->start_sync(acc.bridge.get());

        // Also here, not in finish_restore_accounts_ui_(): measured to block
        // the UI thread for multiple seconds — Client::set_msc2545_legacy_
        // compat synchronously rebuilds the image-pack cache (a per-room
        // network fetch), it is not the cheap flag-flip its old call site
        // assumed.
        apply_account_prefs_(*acc.client);

        io.accounts.push_back(std::move(acc));
    }

    return io;
}

// UI-thread finish half: consumes a RestoreIOResult and does the
// remaining, genuinely UI-thread-affine steps — the pref-apply calls,
// install_account_notifier_ / install_account_up_connector_, and
// account_manager_.add_account. (Bridge construction and start_sync
// already happened in restore_all_accounts_blocking_(), off the UI
// thread.) Mutates account_manager_ and other shell state; UI-thread
// only.
ShellBase::RestoreResult ShellBase::finish_restore_accounts_ui_(RestoreIOResult&& io)
{
    RestoreResult result;
    result.any_restore_failed = io.any_restore_failed;
    result.restore_error = io.restore_error;
    result.network_unavailable = io.network_unavailable;
    result.missing_session_user_ids = std::move(io.missing_session_user_ids);
    result.unreadable_session_user_ids = std::move(io.unreadable_session_user_ids);

    for (auto& acc : io.accounts)
    {
        auto session = std::make_unique<tesseract::AccountSession>();
        session->client = std::move(acc.client);
        session->user_id = acc.user_id;
        session->display_name = acc.display_name;
        session->avatar_url = acc.avatar_url;
        session->last_room = acc.last_room;
        session->open_rooms = std::move(acc.open_rooms);
        session->recent_rooms = std::move(acc.recent_rooms);
        session->bridge_not_bridged_overrides = std::move(acc.bridge_not_bridged_overrides);
        session->emoji_skin_tone = acc.emoji_skin_tone;
        session->prefs_json = std::move(acc.prefs_json);
        {
            const auto parsed = tesseract::Prefs::parse(session->prefs_json);
            session->directory_servers = parsed.directory_servers;
            session->pinned_spaces = parsed.pinned_spaces;
        }

        // Bridge already built + sync already started on the worker thread
        // in restore_all_accounts_blocking_(), which also already applied the
        // search-indexing / membership-events / msc2545-legacy-compat prefs
        // (the last of those blocks on a real network fetch — see its header
        // doc comment — so it must not run here on the UI thread).
        session->bridge = std::move(acc.bridge);
        session->sync_started = true;

        // Per-account notifier (native) and Linux-only UnifiedPush connector.
        install_account_notifier_(*session);
        install_account_up_connector_(*session);

        if (session->user_id == io.active_user_id_hint)
        {
            result.active_uid = session->user_id;
        }
        account_manager_.add_account(std::move(session));
    }

    result.any_accounts = !account_manager_.accounts().empty();
    if (const auto saved = saved_startup_account_(); !saved.empty())
    {
        result.active_uid = saved; // the startup window reopens on its last account
    }
    if (result.active_uid.empty() && result.any_accounts)
    {
        result.active_uid = account_manager_.accounts().front()->user_id;
    }
    return result;
}

// Platform-agnostic startup restore loop, shared by every shell's primary-
// window startup entry (doLogin / do_login / start_login / beginLogin) AFTER
// the is_secondary_window_startup_ gate. Runs the legacy-layout migration,
// loads the account index, and for each stored uid: restores the session
// (skipping + recording failures), caches display name / avatar / prefs,
// builds the per-account event bridge (make_account_bridge_) and starts
// sync, then installs the native per-account notifier
// (install_account_notifier_) and the Linux-only UnifiedPush connector
// (install_account_up_connector_), and adds the account to the manager.
// Returns a RestoreResult; the caller does the native empty-fallback /
// finish-login decision. UI-thread only. Implemented as a composition of
// restore_all_accounts_blocking_() + finish_restore_accounts_ui_() — kept
// as a synchronous single-call entry point for callers (e.g. tests) that
// don't need the async form below.
ShellBase::RestoreResult ShellBase::restore_all_accounts_()
{
    return finish_restore_accounts_ui_(restore_all_accounts_blocking_());
}

void ShellBase::restore_all_accounts_async_(std::function<void(RestoreResult)> done,
                                            bool network_available)
{
    on_startup_restore_progress_ui_(tk::tr("Restoring session\xe2\x80\xa6"));
    show_sync_status_text_(tk::tr("Restoring session\xe2\x80\xa6"));
    run_async_mut_(
        [this, done = std::move(done), network_available]() mutable
        {
            // io holds a move-only std::unique_ptr<Client> per account, so it
            // can't be captured by value into a std::function (which requires
            // its target to be copy-constructible even though it's only ever
            // invoked once here) — shared_ptr sidesteps that.
            auto io = std::make_shared<RestoreIOResult>(
                restore_all_accounts_blocking_(network_available)); // worker thread
            post_to_ui_alive_(
                [this, io, done = std::move(done)]() mutable
                {
                    auto result = finish_restore_accounts_ui_(std::move(*io));
                    on_startup_restore_progress_ui_(""); // clear
                    RestoreResult unreadable;
                    unreadable.any_accounts = result.any_accounts;
                    unreadable.unreadable_session_user_ids = result.unreadable_session_user_ids;
                    done(std::move(result));
                    // After done(): it brings up the main view the notice sits on.
                    notify_unreadable_accounts_(unreadable);
                    // Signed in by now (switch_active_account set "Connected")
                    // or not; if not, the line goes back to "Not logged in".
                    if (!active_account_ && my_user_id_.empty())
                    {
                        refresh_sync_status_();
                    }
                });
        });
}

void ShellBase::notify_unreadable_accounts_(const RestoreResult& restore)
{
    if (!restore.any_accounts || restore.unreadable_session_user_ids.empty())
    {
        return;
    }
    const auto [title, body] =
        views::LoginView::unreadable_session_text(restore.unreadable_session_user_ids);
    if (main_app_ && main_app_->confirm_dialog())
    {
        views::ConfirmDialog::Options opts;
        opts.title = title;
        opts.body = body;
        opts.confirm_label = tk::tr("OK");
        opts.cancel_label.clear();
        main_app_->confirm_dialog()->open(std::move(opts), {});
        return;
    }
    show_status_message_(body, 0);
}

// OAuth has completed, so the homeserver holds a device for this login. When
// finalize fails after that point, nothing else signs the device out, and it
// stays in the user's session list. Restore from the exported session into a
// scratch store and log out. Best effort, and blocking: it runs on the worker
// that finalizes the login.
static void sign_out_abandoned_login(const std::string& session_json,
                                     const std::vector<uint8_t>& store_key)
{
    namespace fs = std::filesystem;
    std::error_code ec;
    // Under the private data dir, not the shared temp dir: the scratch store
    // holds this login's keys.
    const fs::path scratch = tesseract::SessionStore::account_dir(
        "signout-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(scratch, ec);
    {
        tesseract::Client client;
        client.set_data_dir(scratch.string());
        if (!store_key.empty())
        {
            client.set_store_key(store_key);
        }
        if (client.restore_session(session_json))
        {
            (void)client.logout();
        }
    }
    fs::remove_all(scratch, ec);
}

ShellBase::FinalizeLoginIO
ShellBase::finalize_login_blocking_(std::unique_ptr<tesseract::Client> pending_client,
                                    std::filesystem::path pending_temp_dir)
{
    FinalizeLoginIO io;
    FinalizeLoginResult& out = io.result;

    // OAuth completed on pending_client, which the LoginView drove against
    // the temp data dir (pending_temp_dir/matrix-store). The caller already
    // validated get_user_id() is non-empty before handing the client off.
    const std::string user_id = pending_client->get_user_id();
    out.user_id = user_id;

    // Snapshot the session blob before dropping the in-flight Client — re-opening
    // it below restores from this JSON.
    const std::string session_json = pending_client->export_session();
    if (session_json.empty())
    {
        // Close the client's store before deleting its directory.
        pending_client.reset();
        std::error_code ec;
        std::filesystem::remove_all(pending_temp_dir, ec);
        out.error = tk::tr("empty session");
        return io;
    }

    // A brand-new login always generated a fresh store-encryption key (see
    // oauth_begin / login_password); snapshot it too so the fresh Client
    // opened below can reopen the same encrypted store, and so it can be
    // persisted alongside the session.
    const std::vector<uint8_t> store_key = pending_client->store_key();

    // Drop the in-flight Client so its SQLite handles are released before we
    // rename the directory underneath it. (The shell has already cleared any raw
    // login-view alias to this client.)
    pending_client.reset();

    // Move the temp account directory into its final per-user-id home.
    // allocate_account_dir() (not plain account_dir()) picks a fresh,
    // guaranteed-not-already-existing folder — falling back to a
    // "-2"/"-3"/... suffix if the default name is still occupied by a
    // leftover from this same account's previous session (see its doc
    // comment for why that can happen and why colliding with it isn't
    // safe) — so the rename below always lands on a clean destination. The
    // rename is atomic on the same filesystem; on a cross-filesystem move
    // it fails with EXDEV, so fall back to a recursive copy + remove for
    // that unrelated case.
    // If an account is already on record (expired, or unreadable), every
    // failure below has to put it back.
    const auto replacement = tesseract::SessionStore::begin_account_replacement(user_id);
    const std::filesystem::path& final_dir = replacement.dir;
    {
        std::error_code ec;
        std::filesystem::create_directories(final_dir.parent_path(), ec);
        std::filesystem::rename(pending_temp_dir, final_dir, ec);
        if (ec)
        {
            std::error_code ec2;
            std::filesystem::copy(pending_temp_dir, final_dir,
                                  std::filesystem::copy_options::recursive |
                                      std::filesystem::copy_options::overwrite_existing,
                                  ec2);
            if (ec2)
            {
                std::error_code ec3;
                std::filesystem::remove_all(pending_temp_dir, ec3);
                sign_out_abandoned_login(session_json, store_key);
                tesseract::SessionStore::abort_account_replacement(user_id, replacement);
                out.error = tk::trf(tk::tr("couldn't persist matrix store: {0}"), {ec2.message()});
                return io;
            }
            std::filesystem::remove_all(pending_temp_dir, ec2);
        }
    }

    // Persist the session blob (and the store key, if any) into the final
    // per-account dir. A fresh login ends any logout refusal on this account's
    // queued writes, so its token refreshes persist again.
    tesseract::SessionStore::allow_session_updates(user_id);
    if (!tesseract::SessionStore::save_account_with_key(user_id, session_json, store_key))
    {
        sign_out_abandoned_login(session_json, store_key);
        tesseract::SessionStore::abort_account_replacement(user_id, replacement);
        out.error = tk::tr("couldn't persist session");
        return io;
    }

    // Open a fresh Client against the final store path and restore from the
    // just-exported session JSON (matrix-sdk reuses the moved SQLite store
    // transparently — no resync). Must set the same store_key before
    // restoring, or (when one was generated) the store fails to open.
    auto session = std::make_unique<tesseract::AccountSession>();
    session->user_id = user_id;
    session->client = std::make_unique<tesseract::Client>();
    session->client->set_data_dir(tesseract::SessionStore::sdk_store_dir(user_id).string());
    if (!store_key.empty())
    {
        session->client->set_store_key(store_key);
    }
    auto res = session->client->restore_session(session_json);
    if (!res)
    {
        out.error = tk::trf(tk::tr("Could not restore the session: {0}"), {res.message});
        // The login itself succeeded, so its device is live on the server.
        sign_out_abandoned_login(session_json, store_key);
        session->client.reset(); // close the store before its folder is removed
        tesseract::SessionStore::abort_account_replacement(user_id, replacement);
        return io;
    }
    session->display_name = session->client->get_display_name();
    session->avatar_url = session->client->get_avatar_url();
    {
        session->prefs_json = session->client->load_prefs_json();
        auto prefs = tesseract::Prefs::parse(session->prefs_json);
        session->last_room = prefs.last_room;
        session->open_rooms = prefs.open_rooms;
        session->recent_rooms = prefs.recent_rooms;
        session->directory_servers = prefs.directory_servers;
        session->pinned_spaces = prefs.pinned_spaces;
        session->bridge_not_bridged_overrides = prefs.bridge_not_bridged_overrides;
        session->emoji_skin_tone = tesseract::emoji::skin_tone_from_key(prefs.emoji_skin_tone);
    }

    // Per-account event bridge (native type) + background sync. Both are
    // confirmed background-safe (see RestoredAccountIO) and are the
    // expensive part of finalize — this is why finalize_login_blocking_
    // exists as a separate, worker-thread-only step.
    session->bridge = make_account_bridge_(session->user_id);

    // Determine whether recovery/cross-signing needs setting up on this
    // device BEFORE starting sync, so the encryption-setup flow (and any
    // SAS verification the user starts from it) doesn't have to compete
    // with the initial sync for the crypto machine — the race that made
    // verification slow/flaky right after login. recovery_state() is a
    // cheap local read, but can briefly report Unknown while the crypto
    // machine finishes initializing, so poll it for a short bound; if it's
    // still Unknown after that, don't block startup on it — start_sync
    // proceeds normally and check_encryption_setup_() will catch it later,
    // same as the pre-existing (unlocked) behavior.
    uint8_t recovery_state = session->client->recovery_state();
    {
        constexpr auto kPollInterval = std::chrono::milliseconds(50);
        constexpr auto kPollTimeout = std::chrono::milliseconds(2000);
        const auto deadline = std::chrono::steady_clock::now() + kPollTimeout;
        while (recovery_state == 0 /* Unknown */ && std::chrono::steady_clock::now() < deadline)
        {
            std::this_thread::sleep_for(kPollInterval);
            recovery_state = session->client->recovery_state();
        }
    }

    if (recovery_state == 1 /* Disabled */ || recovery_state == 3 /* Incomplete */)
    {
        // Disabled is ambiguous between a truly fresh account (bootstrap a
        // new identity, Fresh) and one whose identity was set up on another
        // device without server-side secret storage (must Recover instead)
        // — same distinction check_encryption_setup_() makes; see
        // foreign_cross_signing_identity_()'s doc comment.
        const bool foreign_identity =
            session->client->own_identity_exists() && !session->client->have_cross_signing_keys();
        out.needs_encryption_setup = true;
        out.encryption_setup_recover_mode = recovery_state == 3 || foreign_identity;
        session->sync_started = false;
        // Attach the handler (without starting the sync loop) so the
        // encryption-setup overlay's enable_recovery/recover progress
        // callbacks — routed through this same handler — actually reach the
        // UI instead of silently vanishing. release_pending_sync_gate_()
        // later calls the real start_sync(), which re-attaches (harmlessly)
        // and spawns the sync tasks this deliberately skips for now.
        session->client->attach_event_handler(session->bridge.get());
        // Keep the crypto side alive meanwhile: uploads this device's keys and
        // carries verification traffic both ways, so "Use another device"
        // and requests from the user's other devices work from the dialog
        // without the room-list sync that slows recovery operations down.
        session->client->start_encryption_sync();
    }
    else
    {
        session->client->start_sync(session->bridge.get());
        session->sync_started = true;
    }
    apply_search_indexing_pref_(*session->client);
    apply_membership_events_pref_(*session->client);
    apply_unhandled_events_pref_(*session->client);
    apply_state_events_pref_(*session->client);
    apply_deleted_messages_pref_(*session->client);
    apply_bundled_url_previews_pref_(*session->client);
    apply_msc2545_legacy_compat_pref_(*session->client);
    apply_low_power_pref_(*session->client);

    out.ok = true;
    io.session = std::move(session);
    return io;
}

void ShellBase::switch_active_account_(const std::string& user_id)
{
    if (!switch_active_account_impl_(user_id))
    {
        return;
    }
    refresh_account_ui_after_switch_();
}

void ShellBase::finish_login_ui_(const std::string& uid)
{
    start_world_probe_(); // once per process; a no-op without the engine
    close_settings_if_open_();
    if (!switch_and_show_main_(uid))
    {
        start_platform_services_ui_();
    }
    restore_open_windows_();
}

bool ShellBase::switch_and_show_main_(const std::string& uid)
{
    main_shown_by_switch_ = false;
    switch_active_account_(uid);
    ensure_settings_controller_();
    ensure_history_export_controller_();
    // A window that starts on an account it already has makes no switch, so the
    // switch's own show step did not run; running it twice would undo whatever
    // the first one replayed (a held --settings).
    if (!main_shown_by_switch_)
    {
        show_main_content_();
    }
    warn_plaintext_secrets_();
    return main_shown_by_switch_;
}

void ShellBase::warn_plaintext_secrets_()
{
    auto* dialog = main_app_ ? main_app_->confirm_dialog() : nullptr;
    if (!dialog || dialog->is_open() || !active_account_ ||
        Settings::instance().plaintext_secrets_notice_shown ||
        !SessionStore::secrets_unprotected(active_account_->user_id))
    {
        return;
    }
    views::ConfirmDialog::Options opts;
    opts.title = tk::tr("Sign-in saved unencrypted");
    opts.body = tk::tr("No keyring was available, so your sign-in details are saved "
                       "unencrypted on this computer. Anyone who gets a copy of your "
                       "Tesseract data folder could use them.");
    opts.confirm_label = tk::tr("OK");
    opts.cancel_label.clear();
    dialog->open(std::move(opts),
                 []
                 {
                     Settings::instance().plaintext_secrets_notice_shown = true;
                     Settings::instance().save_to_disk(config_dir());
                 });
}

void ShellBase::close_settings_if_open_()
{
    if (app_settings_open_)
    {
        close_app_settings_ui_();
    }
}

void ShellBase::clear_messages_()
{
    if (!room_view_)
    {
        return;
    }
    room_view_->clear_room();
    room_view_->set_messages({});
    request_relayout_();
}

// The native-widget-free part of switching accounts: every window shows the
// same empty timeline, the new account's identity, rooms and tabs.
void ShellBase::refresh_account_ui_after_switch_()
{
    // The call banner rosters (names and avatars of a room's call members) were
    // built for the outgoing account's view of its rooms.
    call_banner_rosters_.clear();
    clear_messages_();
    if (room_view_)
    {
        room_view_->set_client(client_);
    }
    if (main_app_)
    {
        main_app_->show_room();
        main_app_->show_encryption_reminder(false);
    }
    refresh_user_strip_();
    refresh_room_list_();
    // Cached rooms are already in rooms_, so the tab session can be restored now
    // instead of waiting for the next rooms push.
    if (!rooms_.empty() && !pending_restore_rooms_.empty() &&
        try_restore_tab_session_(pending_restore_rooms_, pending_restore_rooms_[0]))
    {
        pending_restore_rooms_.clear();
    }
    request_relayout_();
    rebuild_account_picker_();
    handle_verification_state_ui_(active_account_ && !active_account_->unverified);
    // Settings stays open across a cache reset; a real switch comes from the
    // main window, so show it.
    if (!app_settings_open_)
    {
        show_main_content_();
        main_shown_by_switch_ = true;
    }
    start_platform_services_ui_();
}

void ShellBase::begin_add_account()
{
    // The active account, so Cancel can return to it; empty means none.
    add_account_return_uid_ = active_account_ ? active_account_->user_id : std::string{};
    pending_login_is_add_account_ = true;
    reset_pending_login_client_();
    show_login_ui_(views::LoginView::Mode::AddAccount);
    show_status_message_(tk::tr("Add Account"));
}

std::shared_ptr<tesseract::AccountSession> ShellBase::take_add_account_return_()
{
    const std::string uid = std::move(add_account_return_uid_);
    add_account_return_uid_.clear();
    if (uid.empty())
    {
        return nullptr;
    }
    // Another window may have removed or taken the account meanwhile.
    auto sess = account_manager_.find(uid);
    return sess && !account_owned_elsewhere_(uid) ? sess : nullptr;
}

void ShellBase::on_login_succeeded_()
{
    if (!pending_login_client_)
    {
        return;
    }
    detach_login_view_client_ui_();
    login_finalizing_ = true;
    finalize_login_async_(
        [this](FinalizeLoginResult fin)
        {
            on_login_finalized_(fin);
        });
}

void ShellBase::on_login_finalized_(const FinalizeLoginResult& fin)
{
    using Mode = views::LoginView::Mode;
    login_finalizing_ = false;
    if (fin.rejected_duplicate)
    {
        show_status_message_(tk::trf(tk::tr("Already signed in as {0}"), {fin.user_id}));
        if (const auto back = take_add_account_return_())
        {
            pending_login_is_add_account_ = false;
            switch_active_account_(back->user_id);
            show_main_content_();
            return;
        }
        // Nowhere to return to: finalize moved the client away, so the login
        // view needs a fresh one to be usable again.
        reset_pending_login_client_();
        show_login_ui_(pending_login_is_add_account_ ? Mode::AddAccount : Mode::Initial);
        return;
    }

    if (!fin.ok)
    {
        show_status_message_(tk::trf(tk::tr("Sign-in failed: {0}"), {fin.error}), 6000);
        // finalize moved the client away; Sign In needs a fresh one.
        reset_pending_login_client_();
        // Cancel in the finalise window already sent an add-account attempt
        // back to the main content: a plain sign-in page would have no Cancel.
        if (!pending_login_is_add_account_ && active_account_)
        {
            show_main_content_();
            return;
        }
        show_login_ui_(pending_login_is_add_account_ ? Mode::AddAccount : Mode::Initial);
        return;
    }

    close_settings_if_open_();
    const bool services_started = switch_and_show_main_(fin.user_id);
    begin_gated_encryption_setup_if_needed_(fin);
    pending_login_is_add_account_ = false;
    add_account_return_uid_.clear();
    if (!services_started)
    {
        start_platform_services_ui_();
    }
}

void ShellBase::show_login_ui_(views::LoginView::Mode mode)
{
    // Settings opened from the login screen stays on top of it; any other
    // Settings page belongs to the content this replaces.
    if (!settings_from_login_())
    {
        close_settings_if_open_();
    }
    ensure_login_view_();
    if (!login_view_)
    {
        return;
    }
    login_view_->set_client(pending_login_client_.get());
    login_view_->set_mode(mode);
    login_view_->reset();
    show_login_page_ui_();
}

bool ShellBase::open_login_url_ui_(const std::string& url)
{
    return tesseract::Client::open_in_browser(url);
}

void ShellBase::open_login_url_or_show_(views::LoginView& view, const std::string& url)
{
    if (!open_login_url_ui_(url))
    {
        view.set_status_message(tk::tr("Open this URL in your browser:") + "\n" + url);
    }
}

void ShellBase::ensure_login_view_()
{
    if (login_view_)
    {
        return;
    }
    if (login_surface_)
    {
        // Its deferred teardown no longer matches the current surface and
        // never runs: stop the old view's worker and take its page out now.
        if (auto* old = dynamic_cast<views::LoginView*>(login_surface_->root()))
        {
            old->shutdown();
        }
        unmount_login_surface_ui_();
        retired_login_surfaces_.push_back(std::move(login_surface_));
    }
    login_surface_ = create_login_surface_ui_();
    if (!login_surface_)
    {
        return;
    }
    tk::SurfaceBase* surface = login_surface_.get();
    auto view = tk::create_root_widget<views::LoginView>(&surface->host());
    views::LoginView* v = view.get();
    login_view_ = v;
    // Pool tasks call this after blocking network calls: go through a gate
    // that is closed before the surface is freed, never the raw surface.
    auto gate = std::make_shared<std::atomic<tk::Host*>>(&surface->host());
    login_host_gates_.push_back(gate);
    v->set_post_to_ui(
        [gate, alive = v->guarded(
                   [](std::function<void()> f)
                   {
                       f();
                   })](std::function<void()> fn)
        {
            if (tk::Host* host = gate->load())
            {
                host->post_to_ui(
                    [alive, fn = std::move(fn)]() mutable
                    {
                        alive(std::move(fn));
                    });
            }
        });
    v->set_relayout(
        [surface]
        {
            surface->relayout();
        });
    v->set_open_browser(
        [this, v](const std::string& url)
        {
            open_login_url_or_show_(*v, url);
        });
    v->set_web_auth(
        [this]
        {
            return web_auth_session_available_ui_();
        },
        [this](const std::string& auth_url, const std::string& scheme, views::WebAuthDone done)
        {
            return start_web_auth_session_ui_(auth_url, scheme, std::move(done));
        });
    v->set_on_success(
        [this]
        {
            on_login_succeeded_();
        });
    v->set_on_cancel_done(
        [this]
        {
            on_login_cancelled_();
        });
    v->set_on_open_settings(
        [this]
        {
            open_settings_from_login_();
        });
    v->set_on_begin_oauth(
        [this]
        {
            arm_pending_login_();
        });
    // Route the homeserver-discovery debounce through the shell's worker drain
    // so a blocked discover_homeserver call can't outlive the view and corrupt
    // the heap.
    v->set_run_async(
        [this](std::function<void()> fn)
        {
            run_async_(std::move(fn));
        });
    surface->set_root(std::move(view));
    v->finish_init();
#ifdef TESSERACT_LEGACY_LOGIN_ENABLED
    v->finish_password_init();
#endif
    surface->apply_theme(current_theme_);
}

void ShellBase::teardown_login_view_()
{
    if (!login_view_)
    {
        return;
    }
    views::LoginView* view = login_view_;
    view->set_client(nullptr);
    login_view_ = nullptr;
    if (main_host_())
    {
        destroy_login_page_when_idle_(login_surface_.get(), view, 0);
        return;
    }
    // Cancels the sign-in and joins its worker.
    view->shutdown();
    unmount_login_surface_ui_();
    destroy_login_surfaces_();
}

void ShellBase::destroy_login_page_when_idle_(tk::SurfaceBase* doomed, views::LoginView* view,
                                              int delay_ms)
{
    tk::Host* host = main_host_();
    if (!host)
    {
        return;
    }
    std::weak_ptr<bool> alive = weak_flag();
    auto destroy = [this, alive, doomed, view]
    {
        if (alive.expired())
        {
            return;
        }
        // Cancels the sign-in and joins its worker; also makes the pooled
        // discovery tasks drop their results.
        view->shutdown();
        // Those tasks hold the view by raw pointer and may still be inside a
        // network call, so free it only once they are done.
        if (!pool_.idle() || !mut_pool_.idle())
        {
            destroy_login_page_when_idle_(doomed, view, 50);
            return;
        }
        unmount_login_surface_ui_();
        destroy_login_surfaces_();
    };
    auto is_current = [this, alive, doomed]
    {
        return !alive.expired() && login_surface_.get() == doomed;
    };
    schedule_deferred_teardown(*host, std::move(is_current), std::move(destroy), delay_ms);
}

void ShellBase::destroy_login_surfaces_()
{
    for (auto& gate : login_host_gates_)
    {
        gate->store(nullptr);
    }
    login_host_gates_.clear();
    login_surface_.reset();
    retired_login_surfaces_.clear();
}

void ShellBase::release_login_surface_()
{
    if (login_view_)
    {
        login_view_->shutdown();
    }
    login_view_ = nullptr;
    destroy_login_surfaces_();
}

void ShellBase::apply_scale_to_login_surface_(float scale)
{
    if (login_surface_)
    {
        login_surface_->apply_scale_change(scale);
    }
}

void ShellBase::show_login_after_restore_(const RestoreResult& restore, std::function<void()> retry)
{
    pending_login_is_add_account_ = false;
    pending_login_temp_dir_.clear();
    reset_pending_login_client_();
    show_login_ui_(views::LoginView::Mode::Initial);
    if (!restore.unreadable_session_user_ids.empty() && login_view_)
    {
        login_view_->show_unreadable_session_notice(restore.unreadable_session_user_ids);
    }
    if (restore.any_restore_failed && login_view_)
    {
        if (restore.network_unavailable)
        {
            login_view_->show_offline_error(std::move(retry));
        }
        else
        {
            login_view_->show_restore_error(restore.restore_error, std::move(retry));
        }
    }
    else if (restore.unreadable_session_user_ids.empty() &&
             !restore.missing_session_user_ids.empty() && login_view_)
    {
        login_view_->show_missing_session_notice(restore.missing_session_user_ids);
    }
}

void ShellBase::on_login_cancelled_()
{
    // Too late to cancel: the account is being added.
    if (login_finalizing_)
    {
        return;
    }
    detach_login_view_client_ui_();
    // Retired, not destroyed: the login view's workers may still be inside a call
    // on it (see reset_pending_login_client_).
    if (pending_login_client_)
    {
        retired_login_clients_.push_back(std::move(pending_login_client_));
    }
    // The dir is removed with the retired client, not now: its SQLite files may
    // still be open (Windows cannot delete them).
    retired_login_dirs_.add(std::move(pending_login_temp_dir_));
    pending_login_temp_dir_.clear();
    const auto back = take_add_account_return_();
    pending_login_is_add_account_ = false;
    if (back)
    {
        switch_active_account_(back->user_id);
        show_main_content_();
        return;
    }
    // Nothing to go back to: a fresh sign-in screen, so Sign In works again.
    reset_pending_login_client_();
    show_login_ui_(views::LoginView::Mode::Initial);
}

// Async core of on_login_succeeded_(), run after OAuth completes for a newly
// added account on pending_login_client_. On the UI thread: fetches the
// user_id and rejects (rejected_duplicate) if account_manager_.find(uid),
// resolving `done` synchronously in the empty-client and duplicate cases.
// Otherwise moves pending_login_client_ / pending_login_temp_dir_ out and
// dispatches finalize_login_blocking_() onto mut_pool_; the
// post_to_ui_alive_-guarded continuation installs the native notifier and the
// Linux-only UnifiedPush connector, adds the account, updates the on-disk
// index (active = the new uid) and invokes `done`. Touches no native widgets.
// The login view's alias to pending_login_client_ must be cleared first
// (detach_login_view_client_ui_) since the client is moved out here.
// UI-thread only; `done` runs on the UI thread.
// OAuth has already created a device for this login. Sign it out, so it does
// not stay in the user's session list, then remove the temp directory. Off the
// UI thread: logout is a network call.
void ShellBase::abandon_pending_login_()
{
    auto abandoned =
        std::make_shared<std::unique_ptr<tesseract::Client>>(std::move(pending_login_client_));
    pending_login_client_.reset();
    auto temp_dir = pending_login_temp_dir_;
    pending_login_temp_dir_.clear();
    run_async_("login/abandon",
               [abandoned, temp_dir]
               {
                   if (*abandoned)
                   {
                       (void)(*abandoned)->logout(); // best effort
                   }
                   *abandoned = nullptr;
                   std::error_code ec;
                   std::filesystem::remove_all(temp_dir, ec);
               });
}

void ShellBase::finalize_login_async_(std::function<void(FinalizeLoginResult)> done)
{
    if (!pending_login_client_)
    {
        done(FinalizeLoginResult{}); // defensive — !ok, nothing to report
        return;
    }

    // OAuth completed on pending_login_client_, which the LoginView drove against
    // the temp data dir (pending_login_temp_dir_/matrix-store). We don't yet know
    // the user_id; ask the client now (a cheap local accessor, unlike start_sync
    // — safe to call on the UI thread).
    const std::string user_id = pending_login_client_->get_user_id();
    if (user_id.empty())
    {
        FinalizeLoginResult out;
        out.error = tk::tr("no user id");
        done(std::move(out));
        return;
    }

    // If an account with this user_id is already signed in (the user added an
    // account they're already logged into), refuse rather than colliding on disk.
    if (account_manager_.find(user_id))
    {
        FinalizeLoginResult out;
        out.rejected_duplicate = true;
        out.user_id = user_id;
        abandon_pending_login_();
        done(std::move(out));
        return;
    }

    // Second line of defense, independent of how logout_active_account_impl_'s
    // own wait behaved: if this user_id's previous session is still draining
    // (its mut_pool_ teardown barrier hasn't fired yet), wait here too. A
    // no-op in the common case; it only actually blocks when a logout+re-login
    // of the same account races faster than the drain finished.
    if (account_manager_.is_draining(user_id) &&
        !account_manager_.wait_until_drained(user_id, kAccountDrainTimeout))
    {
        // Going on would let that teardown delete the new login's stores.
        abandon_pending_login_();
        FinalizeLoginResult out;
        out.error = tk::tr("Still signing out of this account. Try again in a moment.");
        done(std::move(out));
        return;
    }

    // pending_client holds a move-only std::unique_ptr<Client>, so it can't
    // be captured by value into a std::function (which requires its target
    // to be copy-constructible even though it's only ever invoked once here)
    // — a shared_ptr wrapper sidesteps that, mirroring the io-result trick in
    // restore_all_accounts_async_ above.
    auto pending_client =
        std::make_shared<std::unique_ptr<tesseract::Client>>(std::move(pending_login_client_));
    auto pending_temp_dir = pending_login_temp_dir_;
    pending_login_temp_dir_.clear();

    run_async_mut_(
        [this, pending_client, pending_temp_dir, done = std::move(done)]() mutable
        {
            auto io = std::make_shared<FinalizeLoginIO>(
                finalize_login_blocking_(std::move(*pending_client),
                                         std::move(pending_temp_dir))); // worker thread
            post_to_ui_alive_(
                [this, io, done = std::move(done)]() mutable
                {
                    if (io->result.ok && io->session)
                    {
                        // Per-account notifier (native) and Linux-only UnifiedPush
                        // connector — must run on the UI thread (native toolkit
                        // objects bound to the window/main-loop).
                        install_account_notifier_(*io->session);
                        install_account_up_connector_(*io->session);

                        const std::string added_uid = io->session->user_id;
                        account_manager_.add_account(std::move(io->session));

                        // Update the on-disk index. Active = the account we just added.
                        const auto index_lock = tesseract::SessionStore::lock_index();
                        auto index = tesseract::SessionStore::load_index();
                        if (std::find(index.user_ids.begin(), index.user_ids.end(), added_uid) ==
                            index.user_ids.end())
                        {
                            index.user_ids.push_back(added_uid);
                        }
                        index.active_user_id = added_uid;
                        tesseract::SessionStore::save_index(index);
                    }
                    done(std::move(io->result));
                });
        });
}

// Called by on_login_finalized_() right after it activates the newly-added
// account. A no-op unless `fin.needs_encryption_setup` is set, in
// which case it raises the encryption-setup overlay in the right mode and
// remembers the session so release_pending_sync_gate_() can start its
// sync once the user is done with the overlay.
void ShellBase::begin_gated_encryption_setup_if_needed_(const FinalizeLoginResult& fin)
{
    if (!fin.needs_encryption_setup)
    {
        return;
    }

    auto sess = account_manager_.find(fin.user_id);
    if (!sess)
    {
        return;
    }

    pending_sync_session_ = sess;
    encryption_setup_dismissed_ = false;
    encryption_setup_shown_ = true;
    using Mode = tesseract::views::EncryptionSetupOverlay::Mode;
    if (!fin.encryption_setup_recover_mode)
    {
        // A brand-new account: set recovery up quietly. It's quick on an
        // account with no history, so the gate needn't hold sync for it.
        silent_recovery_new_account_.insert(sess->user_id);
        if (begin_silent_recovery_setup_(sess))
        {
            release_pending_sync_gate_();
            return;
        }
    }
    if (!main_app_)
    {
        return;
    }
    if (fin.encryption_setup_recover_mode)
    {
        // The gate is released by a successful silent unlock, or by closing
        // the Recover dialog it falls back to.
        show_recover_or_silent_unlock_(sess);
        return;
    }
    show_encryption_setup_overlay_(Mode::Fresh);
    request_relayout_();
}

void ShellBase::release_pending_sync_gate_()
{
    auto sess = std::move(pending_sync_session_);
    pending_sync_session_.reset();
    if (!sess || !sess->client || sess->sync_started)
    {
        return;
    }
    run_async_mut_(
        [sess]()
        {
            sess->client->start_sync(sess->bridge.get());
            sess->sync_started = true;
        });
}

// Platform-agnostic account-switch bookkeeping behind switch_active_account_().
// Looks up the target AccountSession; returns false (no-op) if it isn't found or is
// already active with a bound client. Otherwise it:
//   - unsubscribes the previous account's open room when not pinned
//     (room_subscription_refs_.count(current_room_id_) == 0) so the old
//     account's timeline stops streaming after the surface swap — folded in
//     from the Phase-1.2 fix so ALL shells get it;
//   - clears per-account, room-id-keyed state (current_room_id_, tabs_,
//     active_tab_idx_, space_stack_, pagination_, reply_details_requested_)
//     so it can't bleed into the incoming account;
//   - forgets any in-progress interactive verification, resets server
//     info, swaps active_account_ + the client_ / event_handler_ aliases and
//     the my_user_id_ / my_display_name_ / my_avatar_url_ identity;
//   - computes pending_restore_rooms_ from open_rooms / last_room (rotating
//     last_room to [0]) and populate_pending_restore_popouts_();
//   - rebinds settings_controller_ (client + up_connector) when present;
//   - swaps the per_account_rooms_ / per_account_invites_ snapshots into
//     rooms_ / invites_, fires on_invites_updated_(), drops current_invite_;
//   - persists the on-disk index (active = the new uid).
// It does NOT touch native widgets (user strip, room-list view, message
// surface, status bar, tray) — the shell does that in
// refresh_account_ui_after_switch_(). UI-thread only.
bool ShellBase::switch_active_account_impl_(const std::string& user_id)
{
    auto new_session = account_manager_.find(user_id);
    if (!new_session)
    {
        return false;
    }
    if (new_session == active_account_ && client_)
    {
        return false;
    }
    // An account another window shows or keeps pop-outs of: taking its events
    // would leave that window without them.
    if (account_owned_elsewhere_(user_id))
    {
        return false;
    }

    // A call's frames would go to the new account's client while its session
    // lives on the old one. The old client stays alive, so the leave can finish
    // in the background.
    if (call_session_)
    {
        end_call();
    }

    // Park the outgoing account's live tab layout on its session so switching
    // back reopens the tabs as they are now, not as they were at startup. A
    // layout still waiting to be restored (nothing open yet) is already what
    // the session holds.
    if (active_account_ && (!tabs_.empty() || !current_room_id_.empty()))
    {
        active_account_->open_rooms.clear();
        for (const auto& t : tabs_)
        {
            active_account_->open_rooms.push_back(t.room_id);
        }
        active_account_->last_room = current_room_id_;
        persist_room_layout_pref_();
    }

    // Unsubscribe every room timeline the previous account keeps live for
    // this window — the open room, its tabs, the warm LRU and any thread
    // timelines — so none of them keeps streaming events through this shell
    // once the incoming account's rooms are shown. Only the bookkeeping for
    // these used to be cleared below; the SDK subscriptions stayed live.
    // Rooms pinned by a pop-out keep their subscription (pop-outs stay open
    // across a switch). Must happen before client_ is reassigned to the
    // incoming account.
    if (client_)
    {
        auto pinned = [this](const std::string& rid)
        {
            return room_pinned_by_popout_(rid);
        };
        std::unordered_set<std::string> rooms;
        if (!current_room_id_.empty())
        {
            rooms.insert(current_room_id_);
        }
        for (const auto& t : tabs_)
        {
            rooms.insert(t.room_id);
        }
        rooms.insert(visited_lru_.begin(), visited_lru_.end());
        for (const auto& kv : room_last_active_)
        {
            rooms.insert(kv.first);
        }
        // The thread releases are queued on the mutable pool, behind any thread
        // subscribe a panel transition queued there (RoomPane::apply_thread_
        // transition_), so a release cannot overtake the subscribe it follows.
        std::vector<std::pair<std::string, std::string>> thread_drops;
        for (auto it = thread_last_active_.begin(); it != thread_last_active_.end();)
        {
            if (pinned(it->first.first))
            {
                ++it;
                continue;
            }
            thread_drops.push_back(it->first);
            it = thread_last_active_.erase(it);
        }
        if (!thread_drops.empty())
        {
            run_async_mut_(
                [sess = active_account_, drops = std::move(thread_drops)]
                {
                    if (!sess || !sess->client)
                    {
                        return;
                    }
                    for (const auto& [rid, root] : drops)
                    {
                        sess->client->unsubscribe_thread(rid, root);
                    }
                });
        }
        for (const auto& rid : rooms)
        {
            if (rid.empty() || pinned(rid))
            {
                continue;
            }
            client_->unsubscribe_room(rid);
            room_last_active_.erase(rid);
        }
    }

    // Drop per-account, room-id-keyed state so it can't bleed into the next
    // account (a room id present in both accounts would otherwise inherit stale
    // pagination / space-drill / reply-fetch state).
    current_room_id_.clear();
    tabs_.clear();
    active_tab_idx_ = 0;
    if (main_room_pane_)
    {
        main_room_pane_->clear_compose_drafts_();
    }
    space_stack_.clear();
    space_nav_frames_.clear();
    reset_unjoined_fetch_state_();
    // Rooms kept open by the outgoing account's pop-outs stay subscribed, so
    // their scroll-back state stays valid: park it under that account.
    if (active_account_)
    {
        auto& parked = other_account_pagination_[active_account_->user_id];
        for (auto& [rid, st] : pagination_)
        {
            if (room_pinned_by_popout_(rid))
            {
                parked[rid] = st;
            }
        }
    }
    pagination_.clear();
    visited_lru_.clear(); // warm-subscription LRU is per-account
    reply_details_requested_.clear();
    // URL-preview / blurhash-decode / tile-fetch dedup + result caches are
    // keyed by URL, not room, so nothing else prunes them per-room — without
    // this they'd otherwise grow for the life of the process across every
    // account switch. See also clear_all_caches_() and
    // logout_active_account_impl_(), which clear the same set for the
    // explicit "Clear Cache" action and full sign-out respectively.
    url_previews_.clear();
    url_preview_data_.clear();
    url_preview_in_flight_.clear();
    blurhash_attempted_.clear();
    tile_fetch_failed_.clear();
    // Per-member gendered-pronoun cache is keyed by user_id, scoped to
    // whichever account is fetching it — drop it on account switch same as
    // the other per-account caches above.
    member_gender_cache_.clear();
    member_gender_inflight_.clear();
    pending_member_gender_requests_.clear();
    member_tz_cache_.clear();
    member_tz_inflight_.clear();
    pending_member_tz_requests_.clear();
    own_profile_requests_.clear();
    reset_gif_strip_state_();
    // In-flight searches belong to the outgoing account; their responses route
    // to that account's (possibly different) shell, so drop the pending map and
    // any debounced query here rather than leaking entries for them.
    cancel_debounce_(DebounceSlot::MessageSearch);
    search_pending_queries_.clear();

    // An interactive verification belongs to the outgoing account's client:
    // its events stop routing here. Cancel it on that client (still active at
    // this point) and take down the dialog if it's showing it, or its buttons
    // would act on the wrong account.
    // The same goes for a dialog about the outgoing account's recovery key.
    if (auto* o = main_app_ ? main_app_->encryption_setup() : nullptr;
        o && o->visible() &&
        (o->in_verification_step() ||
         o->step() == views::EncryptionSetupOverlay::Step::VerifyFailed ||
         o->mode() == views::EncryptionSetupOverlay::Mode::Verify ||
         o->mode() == views::EncryptionSetupOverlay::Mode::SaveKey ||
         o->mode() == views::EncryptionSetupOverlay::Mode::AutoSetupNotice))
    {
        main_app_->show_encryption_setup(false);
    }
    cancel_sign_out_();
    cancel_active_verification_();
    foreign_identity_known_true_ = false;
    last_device_verified_.reset();

    // Multi-window: release the outgoing account's dedicated mapping if it points
    // at this window; the incoming account is claimed at the tail of the switch.
    if (active_account_ && account_manager_.dedicated_window(active_account_->user_id) == this)
    {
        account_manager_.clear_dedicated(active_account_->user_id);
    }

    // Drop per-account backoff state so it can't bleed into the incoming account.
    media_fetch_failed_.clear();

    reset_server_info_();
    push_own_status_to_strip_(); // blank the strip status until the new fetch
    // Keep the outgoing account's MRU on its session so switching back (or the
    // next save of that account's prefs) sees its latest visits.
    if (active_account_)
    {
        active_account_->recent_rooms = recent_room_ids_;
    }
    if (active_account_)
    {
        encryption_setup_parked_[active_account_->user_id] = {encryption_setup_shown_,
                                                              encryption_setup_dismissed_};
    }
    active_account_ = new_session;
    auto& sess = *active_account_;
    std::tie(encryption_setup_shown_, encryption_setup_dismissed_) =
        encryption_setup_parked_[sess.user_id];
    // ...and bring back the incoming account's own pop-out rooms' state.
    if (auto it = other_account_pagination_.find(sess.user_id);
        it != other_account_pagination_.end())
    {
        pagination_ = std::move(it->second);
        other_account_pagination_.erase(it);
    }

    client_ = sess.client.get();
    event_handler_ = sess.bridge.get(); // keep ShellBase's non-owning alias in sync
    show_account_link_(sess.user_id);

    // Cover the startup race where this account's room list already reached
    // Running (bridge construction + start_sync run on a worker thread ahead
    // of this call, so a fast sync can beat us here) before client_ existed
    // to make the request — push_room_list_state_/EventHandlerBase deferred
    // it in that case (begin_server_info_fetch_ already no-ops on !client_
    // without consuming its own one-shot guard, so it's safe to retry here).
    if (last_room_list_state_ == RoomListState::Running)
    {
        begin_server_info_fetch_();
        if (tesseract::Settings::instance().check_for_updates)
        {
            trigger_update_check_();
        }
    }

    // Restore persisted backoff state for the incoming account (DB is open by
    // the time start_sync returns, which happens before activate_account_).
    for (const auto& entry : client_->load_media_backoff())
    {
        using SC = std::chrono::system_clock;
        using Steady = std::chrono::steady_clock;
        const auto stored = SC::time_point{std::chrono::seconds{entry.deadline_secs}};
        const auto remaining = stored - SC::now();
        MediaFetchBackoff b;
        b.attempts = entry.attempts;
        b.retry_after =
            Steady::now() + std::max(std::chrono::seconds::zero(),
                                     std::chrono::duration_cast<std::chrono::seconds>(remaining));
        media_fetch_failed_[entry.url] = b;
    }
    for (const auto& entry : client_->load_room_summary_backoff())
    {
        using SC = std::chrono::system_clock;
        using Steady = std::chrono::steady_clock;
        const auto stored = SC::time_point{std::chrono::seconds{entry.deadline_secs}};
        const auto remaining = stored - SC::now();
        if (remaining <= std::chrono::seconds::zero())
        {
            client_->note_room_summary_backoff_ok(entry.room_id); // prune expired row
            continue;
        }
        UnjoinedRetryState rs;
        rs.attempts = static_cast<int>(entry.attempts);
        rs.next_retry = Steady::now() + std::chrono::duration_cast<Steady::duration>(remaining);
        unjoined_fetch_retry_[entry.room_id] = rs;
    }

    my_user_id_ = sess.user_id;
    recent_room_ids_ = sess.recent_rooms;
    if (recent_room_ids_.size() > kRecentRoomsMax)
    {
        recent_room_ids_.resize(kRecentRoomsMax);
    }
    my_display_name_ = sess.display_name;
    my_avatar_url_ = sess.avatar_url;
    own_room_avatar_.clear();
    own_room_avatar_in_flight_.clear();
    own_room_avatar_dirty_.clear();
    strip_avatar_room_.clear();
    restore_gate_ticks_ = 0;
    pending_restore_rooms_ =
        sess.open_rooms.empty()
            ? (sess.last_room.empty() ? std::vector<std::string>{}
                                      : std::vector<std::string>{sess.last_room})
            : sess.open_rooms;
    // Rotate last_room to [0] so it opens as the active tab.
    if (!sess.last_room.empty() && !pending_restore_rooms_.empty() &&
        pending_restore_rooms_[0] != sess.last_room)
    {
        auto it =
            std::find(pending_restore_rooms_.begin(), pending_restore_rooms_.end(), sess.last_room);
        if (it != pending_restore_rooms_.end())
        {
            std::rotate(pending_restore_rooms_.begin(), it, it + 1);
        }
    }
    pending_restore_popouts_.clear();
    populate_pending_restore_popouts_();

    if (settings_controller_)
    {
        settings_controller_->set_client(client_, active_account_);
        settings_controller_->set_up_connector(sess.up_connector.get());
    }
    // Same for history export: an export started on the outgoing account is
    // cancelled there, and new requests go through the incoming client.
    if (history_export_controller_)
    {
        history_export_controller_->set_client(client_, active_account_);
    }

    // Use this account's last-known rooms snapshot if cached; otherwise leave
    // rooms_ empty and wait for the next on_rooms_updated_ callback. The native
    // room-list refresh happens in refresh_account_ui_after_switch_().
    auto it = per_account_rooms_.find(my_user_id_);
    rooms_ = (it != per_account_rooms_.end()) ? it->second : std::vector<tesseract::RoomInfo>{};
    // A cached snapshot counts as a received list; otherwise wait for the push.
    room_list_received_ = it != per_account_rooms_.end();
    mark_room_index_dirty_();
    // The space-children maps belong to the outgoing account (or are empty in a
    // freshly spawned window). Drop them, and rebuild from the restored snapshot
    // now: otherwise every space filters to empty until sync next pushes rooms.
    space_children_cache_.clear();
    unjoined_space_children_cache_.clear();
    unjoined_summaries_cache_.clear();
    if (room_list_received_)
    {
        update_space_children_cache_();
    }
    // The known-user roster belongs to the previous account — drop it.
    invalidate_known_users_();
    // The unread-prefetch and bridge-check fingerprints are per-account; reset
    // so the incoming account re-fires on the first push_rooms_ after the switch.
    unread_prefetch_fingerprint_ = 0;
    bridge_check_fingerprint_ = 0;

    // Restore the invite snapshot for the incoming account (parallel to rooms_).
    auto inv_it = per_account_invites_.find(my_user_id_);
    invites_ = (inv_it != per_account_invites_.end()) ? inv_it->second
                                                      : std::vector<tesseract::InviteInfo>{};
    on_invites_updated_();

    // Dismiss any stale InviteCard from the previous account.
    current_invite_.reset();

    // Restore the pending-knock snapshot for the incoming account (parallel
    // to invites_ above).
    auto knocks_it = per_account_my_knocks_.find(my_user_id_);
    my_knocks_ = (knocks_it != per_account_my_knocks_.end())
                     ? knocks_it->second
                     : std::vector<tesseract::KnockedRoomInfo>{};
    on_my_knocks_updated_();

    // Dismiss any stale KnockStatusCard from the previous account. Also
    // drop (without unsubscribing — client_ already points at the new
    // account by this point) any admin-side knock-requests panel state;
    // the previous account's Rust-side watcher, if any, is harmlessly
    // cleaned up when that account's ClientFfi is eventually dropped.
    current_knock_status_room_id_.clear();
    knock_requests_panel_room_id_.clear();
    current_room_knock_requests_.clear();

    // Persist the active selection on disk (active = the new uid).
    const auto index_lock = tesseract::SessionStore::lock_index();
    auto index = tesseract::SessionStore::load_index();
    index.active_user_id = my_user_id_;
    tesseract::SessionStore::save_index(index);
    note_window_account_();

    // Multi-window: this window now owns the incoming account — register it so the
    // account picker raises this window instead of switching in place elsewhere.
    claim_dedicated_for_active_();
    // ...and its events must reach this window (an account this window left, or
    // one whose window is gone, may still be bridged elsewhere).
    rebind_account_bridge_(sess, this);

    // This window's tray label (if it owns the tray) tracks active_account_,
    // which just changed — refresh every window's menu to pick it up.
    broadcast_rebuild_tray_();

    // The status line now describes this account, not the sign-in state it
    // replaced.
    show_connected_status_();

    // MSC4278: the config and per-room choices are per account.
    room_preview_overrides_.clear();
    room_preview_override_in_flight_.clear();
    pending_preview_overrides_.clear();
    revealed_events_.clear();
    if (client_)
    {
        media_preview_config_pending_ = true;
        media_preview_min_request_ = next_request_id_;
        client_->media_preview_config_async(next_request_id_++);
    }

    return true;
}

void ShellBase::rebind_account_bridge_(tesseract::AccountSession& session, ShellBase* win)
{
    // The bridge is stored type-erased as IEventHandler* but is always an
    // EventHandlerBase (every shell's bridge derives it); safe downcast.
    if (session.bridge)
    {
        static_cast<EventHandlerBase*>(session.bridge.get())->set_shell(win);
    }
}

void ShellBase::seed_account_caches_from_(ShellBase* src, const std::string& uid)
{
    if (!src || src == this)
    {
        return;
    }
    auto r = src->per_account_rooms_.find(uid);
    if (r != src->per_account_rooms_.end())
    {
        per_account_rooms_[uid] = r->second;
    }
    auto i = src->per_account_invites_.find(uid);
    if (i != src->per_account_invites_.end())
    {
        per_account_invites_[uid] = i->second;
    }
}

// Shared spawn wiring: hand ownership of `session`'s account to a freshly
// constructed window `win` (whose set_initial_account() has already run, but
// whose deferred doLogin() has NOT). Called from spawn_main_window_() on the
// spawning window. It (1) re-points the account's sole event bridge at `win`
// so every SDK callback now reaches it, (2) seeds `win`'s room/invite caches
// from this window so its list paints immediately instead of waiting for the
// next sync push, (3) marks `win` pinned, and (4) registers `win` as the
// dedicated window for the account.
void ShellBase::hand_account_to_spawned_window_(
    ShellBase* win, const std::shared_ptr<tesseract::AccountSession>& session)
{
    if (!win || !session)
    {
        return;
    }
    // Re-point the account's sole bridge so its SDK callbacks now reach the new
    // owner window instead of this (the spawning) window.
    rebind_account_bridge_(*session, win);
    // Seed the new window's caches from ours so its room list paints immediately;
    // the deferred doLogin()→switch reads per_account_rooms_ for this uid.
    win->seed_account_caches_from_(this, session->user_id);
    win->mark_pinned_window_();
    account_manager_.set_dedicated(session->user_id, win);

    // Remember the window, and reopen it where it was last time if we know.
    win->window_id_ = spawn_entry_id_;
    spawn_entry_id_ = 0;
    auto& wins = Settings::instance().open_windows;
    auto it = std::find_if(wins.begin(), wins.end(),
                           [&](const Settings::WindowEntry& e)
                           {
                               return e.id == win->window_id_ && win->window_id_ != 0;
                           });
    if (it == wins.end())
    {
        int next = 1;
        for (const auto& e : wins)
        {
            next = std::max(next, e.id + 1);
        }
        win->window_id_ = next;
        wins.push_back({next, session->user_id, {}});
        save_settings_debounced_();
    }
    else
    {
        it->user_id = session->user_id;
        if (it->geometry.valid)
        {
            const auto g =
                clamp_to_screens_(it->geometry, 1100, 768, win->get_screen_work_areas_());
            if (g.valid)
            {
                win->set_window_geometry_(g);
            }
        }
    }
}

namespace
{
Settings::WindowEntry* find_window_entry(int id)
{
    for (auto& e : Settings::instance().open_windows)
    {
        if (id != 0 && e.id == id)
        {
            return &e;
        }
    }
    return nullptr;
}
} // namespace

Settings::WindowGeometry* ShellBase::window_geometry_slot_()
{
    if (window_id_ != 0)
    {
        auto* e = find_window_entry(window_id_);
        // null: closed by the user already, and a late resize must not
        // resurrect it
        return e ? &e->geometry : nullptr;
    }
    if (auto& wins = Settings::instance().open_windows; !wins.empty() && !is_pinned_window_)
    {
        return &wins.front().geometry; // startup window, before it registered
    }
    return &Settings::instance().main_window_geometry;
}

void ShellBase::save_window_geometry_(int x, int y, int w, int h, int dpi)
{
    Settings::WindowGeometry* g = window_geometry_slot_();
    if (!g)
    {
        return;
    }
    g->x = x;
    g->y = y;
    g->w = w;
    g->h = h;
    if (dpi > 0)
    {
        g->dpi = dpi;
    }
    g->valid = (w > 0 && h > 0);
    g->maximized = false;
    save_settings_debounced_();
}

void ShellBase::save_window_maximized_()
{
    if (Settings::WindowGeometry* g = window_geometry_slot_(); g && !g->maximized)
    {
        g->maximized = true;
        save_settings_debounced_();
    }
}

Settings::WindowGeometry ShellBase::saved_window_geometry_() const
{
    if (const auto* e = find_window_entry(window_id_))
    {
        return e->geometry;
    }
    const auto& wins = Settings::instance().open_windows;
    if (window_id_ == 0 && !is_pinned_window_ && !wins.empty())
    {
        return wins.front().geometry; // startup window
    }
    return Settings::instance().main_window_geometry;
}

void ShellBase::note_window_account_()
{
    auto* e = find_window_entry(window_id_);
    if (e && active_account_ && e->user_id != active_account_->user_id)
    {
        e->user_id = active_account_->user_id;
        save_settings_debounced_();
    }
}

void ShellBase::forget_window_()
{
    if (window_id_ == 0 || account_manager_.app_quitting() || account_manager_.window_count() <= 1)
    {
        return;
    }
    auto& wins = Settings::instance().open_windows;
    const auto before = wins.size();
    wins.erase(std::remove_if(wins.begin(), wins.end(),
                              [&](const Settings::WindowEntry& e)
                              {
                                  return e.id == window_id_;
                              }),
               wins.end());
    if (wins.size() != before)
    {
        save_settings_debounced_();
    }
}

std::string ShellBase::saved_startup_account_() const
{
    const auto& wins = Settings::instance().open_windows;
    if (!wins.empty() && account_manager_.find(wins.front().user_id))
    {
        return wins.front().user_id;
    }
    return {};
}

void ShellBase::restore_open_windows_()
{
    if (open_windows_restored_ || is_pinned_window_)
    {
        return;
    }
    open_windows_restored_ = true;
    auto& wins = Settings::instance().open_windows;
    if (wins.empty())
    {
        wins.push_back({1, {}, Settings::instance().main_window_geometry});
    }
    window_id_ = wins.front().id;
    wins.front().user_id = active_account_ ? active_account_->user_id : std::string{};

    // spawn_main_window_ -> hand_account_to_spawned_window_ edits the list.
    const auto saved = wins;
    std::vector<int> drop;
    std::vector<std::string> shown{wins.front().user_id};
    for (std::size_t i = 1; i < saved.size(); ++i)
    {
        const auto& e = saved[i];
        auto session = account_manager_.find(e.user_id);
        if (!session || std::find(shown.begin(), shown.end(), e.user_id) != shown.end())
        {
            drop.push_back(e.id); // logged out since, or its account is already open
            continue;
        }
        shown.push_back(e.user_id);
        spawn_entry_id_ = e.id;
        spawn_main_window_(session);
        spawn_entry_id_ = 0;
    }
    if (!drop.empty())
    {
        wins.erase(std::remove_if(wins.begin(), wins.end(),
                                  [&](const Settings::WindowEntry& e)
                                  {
                                      return std::find(drop.begin(), drop.end(), e.id) !=
                                             drop.end();
                                  }),
                   wins.end());
    }
    save_settings_debounced_();
}

void ShellBase::claim_dedicated_for_active_()
{
    if (!active_account_)
    {
        return;
    }
    const std::string& uid = active_account_->user_id;
    // Don't steal the mapping from another live window already showing this
    // account (e.g. a pinned pop-out). A switch can target an owned account via
    // a path that bypasses the picker's raise-existing check — a notification
    // click or logout-to-survivor — and overwriting here would make the picker
    // raise the wrong window and strand the pop-out (whose bridge still owns the
    // account). Only claim when the account is unowned or already ours.
    ShellBase* cur = account_manager_.dedicated_window(uid);
    if (cur && cur != this)
    {
        return;
    }
    account_manager_.set_dedicated(uid, this);
}

void ShellBase::release_dedicated_for_active_()
{
    if (active_account_)
    {
        release_dedicated_(active_account_->user_id);
    }
}

void ShellBase::release_dedicated_(const std::string& uid)
{
    if (account_manager_.dedicated_window(uid) != this)
    {
        return;
    }
    account_manager_.clear_dedicated(uid);
    // Re-point the mapping to another live window still showing this account
    // (prefer a non-pinned / primary window so the picker raises the long-lived
    // one), if any.
    ShellBase* fallback = nullptr;
    for (ShellBase* w : account_manager_.all_windows())
    {
        if (w == this)
        {
            continue;
        }
        auto a = w->active_account_;
        if (a && a->user_id == uid)
        {
            fallback = w;
            if (!w->is_pinned_window())
            {
                break;
            }
        }
    }
    if (fallback)
    {
        account_manager_.set_dedicated(uid, fallback);
    }
}

ShellBase* ShellBase::account_owner_window_(const std::string& uid) const
{
    if (auto* w = account_manager_.dedicated_window(uid); w && w != this)
    {
        return w;
    }
    ShellBase* popout_holder = nullptr;
    for (ShellBase* w : account_manager_.all_windows())
    {
        if (w == this)
        {
            continue;
        }
        if (w->active_account_ && w->active_account_->user_id == uid)
        {
            return w;
        }
        if (!popout_holder && w->has_popout_for_account_(uid))
        {
            popout_holder = w;
        }
    }
    return popout_holder;
}

bool ShellBase::account_owned_elsewhere_(const std::string& uid) const
{
    return account_owner_window_(uid) != nullptr;
}

bool ShellBase::open_room_in_holder_window_(const std::string& uid, const std::string& room_id,
                                            const std::string& event_id)
{
    ShellBase* owner = account_owner_window_(uid);
    if (!owner)
    {
        return false;
    }
    owner->raise_and_activate_();
    if (owner->active_account_ && owner->active_account_->user_id == uid)
    {
        owner->navigate_to_room_(room_id);
        if (!event_id.empty())
        {
            owner->open_notification_thread_(room_id, event_id);
        }
    }
    return true;
}

std::shared_ptr<tesseract::AccountSession> ShellBase::pick_unowned_survivor_() const
{
    for (const auto& sess : account_manager_.accounts())
    {
        if (!account_owned_elsewhere_(sess->user_id))
        {
            return sess;
        }
    }
    return nullptr;
}

void ShellBase::on_window_closing_()
{
    // Flush any pending room-layout save synchronously — but only when this
    // is the last open window (about to end the process): all windows share
    // one UI thread, so blocking here would otherwise stall every other
    // still-open window (e.g. a secondary per-account window) for the sake
    // of a save that isn't actually racing shutdown yet. window_count() still
    // counts `this` at this point (unregister_window runs after), so <= 1
    // means nobody survives this close.
    //
    // schedule_account_data_save_() already covers the steady-state case
    // (debounced saves as the user switches rooms/tabs, so a crash or forced
    // kill loses at most a couple of seconds of changes), but the save that
    // matters most is the very last one — and save_prefs_json's fire-and-
    // forget spawn has no guard against losing its race with the process
    // exit right behind this call. blocking=true skips the write entirely
    // when nothing changed since the last debounced save, and otherwise
    // waits (bounded) for the PUT to actually land before returning.
    const bool is_last_window = account_manager_.window_count() <= 1;
    cancel_qr_grant_(); // quitting waits for the pool it runs on
    forget_window_();
    persist_room_layout_pref_(/*blocking=*/is_last_window);
    window_closing_handled_ = true;
    hand_over_accounts_();
}

ShellBase* ShellBase::live_window_(const AccountManager& windows)
{
    if (ShellBase* primary = windows.primary_window())
    {
        return primary;
    }
    const auto all = windows.all_windows();
    return all.empty() ? nullptr : all.front();
}

void ShellBase::deliver_notification_click_(const AccountManager& windows,
                                            const std::string& user_id, std::string room_id,
                                            std::string event_id, std::string token)
{
    if (ShellBase* window = live_window_(windows))
    {
        window->on_notification_clicked_(user_id, std::move(room_id), std::move(event_id),
                                         std::move(token));
    }
}

void ShellBase::deliver_notification_reply_(const AccountManager& windows,
                                            const std::string& user_id, std::string room_id,
                                            std::string event_id, std::string text)
{
    if (ShellBase* window = live_window_(windows))
    {
        window->send_notification_reply_(user_id, std::move(room_id), std::move(event_id),
                                         std::move(text));
    }
}

void ShellBase::run_async_on_live_window_(const AccountManager& windows, std::function<void()> fn)
{
    if (ShellBase* window = live_window_(windows))
    {
        window->run_async_(std::move(fn));
    }
}

// Hands every account bridge that targets this window (not only the active
// account's: an account this window left stays bridged here) to the primary
// window so SDK callbacks keep reaching a live window after we're destroyed.
// The primary uses hide-to-tray and is never destroyed while secondaries
// live; if the primary itself is closing, any other window will do. Touches
// only AccountManager and sessions, so ~ShellBase may call it.
bool ShellBase::stop_shared_sync_on_close_()
{
    for (ShellBase* window : account_manager_.all_windows())
    {
        if (window != this && !account_manager_.app_quitting())
        {
            return false;
        }
    }
    for (auto& a : account_manager_.accounts())
    {
        if (a && a->client)
        {
            a->client->request_stop();
        }
    }
    for (auto& a : account_manager_.accounts())
    {
        if (a && a->client)
        {
            a->client->stop_sync();
        }
    }
    return true;
}

void ShellBase::hand_over_accounts_()
{
    ShellBase* heir = account_manager_.primary_window();
    if (!heir || heir == this)
    {
        heir = nullptr;
        for (ShellBase* w : account_manager_.all_windows())
        {
            if (w != this)
            {
                heir = w;
                break;
            }
        }
    }
    for (const auto& sess : account_manager_.accounts())
    {
        if (heir && sess->bridge &&
            static_cast<EventHandlerBase*>(sess->bridge.get())->shell() == this)
        {
            rebind_account_bridge_(*sess, heir);
        }
        release_dedicated_(sess->user_id);
    }
    account_manager_.release_tray_owner(this);
    // A shell that owned a tray icon hands it to a window that stays.
    if (release_tray_icon_() && heir)
    {
        heir->start_platform_services_ui_();
    }
}

bool ShellBase::is_account_bridge_target_() const
{
    for (const auto& sess : account_manager_.accounts())
    {
        if (sess->bridge && static_cast<EventHandlerBase*>(sess->bridge.get())->shell() == this)
        {
            return true;
        }
    }
    return false;
}

// Drops everything this window holds for a signed-out account: its room and
// invite snapshots, window mapping, sync-restart and upload-draft state, and
// its pop-outs (they act through the account's Client, so they must close
// before it goes). The uid is flagged draining before it leaves AccountManager
// so there is no window where it is neither findable nor flagged. UI thread.
void ShellBase::forget_account_(const std::string& uid)
{
    per_account_rooms_.erase(uid);
    per_account_invites_.erase(uid);
    on_account_forgotten_(uid);
    drop_call_invites_of_account_(uid);
    account_manager_.clear_dedicated(uid);
    account_manager_.mark_draining(uid);
    account_manager_.remove_account(uid);
    account_links_.erase(uid);
    encryption_setup_parked_.erase(uid);
    sync_error_restarts_.erase(uid);
    for (auto it = upload_drafts_.begin(); it != upload_drafts_.end();)
    {
        it = (it->second && it->second->user_id == uid) ? upload_drafts_.erase(it) : std::next(it);
    }
    close_popouts_for_account_(uid);
    // The cache holds decrypted media, without saying whose: drop it all.
    const auto retired = account_manager_.media_disk_cache().retire_for_clear();
    run_async_(
        [this, retired]
        {
            account_manager_.media_disk_cache().finish_clear(retired);
        });
    // Recompute the tray aggregate so the dot clears (or rolls over to the
    // surviving accounts) immediately; without this the indicator can stick
    // when the only account with unreads was the one just removed.
    notify_tray_unread_();
}

std::shared_ptr<AccountSession> ShellBase::session_owning_(const tesseract::Client* client) const
{
    for (const auto& a : account_manager_.accounts())
    {
        if (a && a->client.get() == client)
        {
            return a;
        }
    }
    return nullptr;
}

// Destroys `sess` (and clears its account dir) once stale workers have let go
// of it, all off the UI thread: the uid stays flagged draining until then.
// UI thread.
void ShellBase::drain_and_destroy_session_(const std::string& uid,
                                           std::shared_ptr<AccountSession> draining_sess,
                                           bool keep_local_data)
{
    // mut_pool_ is a strict single-thread FIFO (see run_async_mut_'s doc
    // comment), so this runs after every mutation task that could hold the
    // session. run_async_ jobs on pool_ can hold it too, or a raw Client*
    // taken from it, so both are waited for here. A Client destroyed under a
    // live SQLite handle would also leave clear_account() unable to delete
    // its files (Windows), and a later sign-in would merge the stale store.
    //
    // All bounded: a stuck worker just means going ahead anyway.
    //
    // The work is a destructor's as well as the job's: quitting drops queued
    // jobs, and a signed-out account's data must not stay behind for that.
    // It runs before mut_pool_ is gone, so pool_ (declared earlier) is alive.
    struct Teardown
    {
        ShellBase* shell = nullptr;
        std::string uid;
        bool keep_local_data = false;
        std::shared_ptr<AccountSession> sess;
        bool done = false;

        ~Teardown()
        {
            run();
        }

        void run()
        {
            if (std::exchange(done, true))
            {
                return;
            }
            const auto deadline = std::chrono::steady_clock::now() + kAccountDrainTimeout;
            shell->pool_.wait_idle(kAccountDrainTimeout);
            while (sess.use_count() > 1 && std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            // Its requests run on whichever window's pool was live.
            if (sess && sess->up_connector &&
                !sess->up_connector->wait_requests(kAccountDrainTimeout))
            {
                // Destroying the client under a running request would crash;
                // leaking a session that is being signed out does not.
                new std::shared_ptr<AccountSession>(std::move(sess));
            }
            sess.reset();
            if (!keep_local_data)
            {
                tesseract::SessionStore::clear_account(uid);
            }
            shell->account_manager_.clear_draining(uid);
        }
    };
    // The notifier and push connector are UI-thread objects (D-Bus signals are
    // delivered to them there), so they go now. A connector with a request
    // still running stays: the worker waits for it.
    draining_sess->notifier.reset();
    if (draining_sess->up_connector &&
        draining_sess->up_connector->wait_requests(std::chrono::milliseconds(0)))
    {
        draining_sess->up_connector.reset();
    }

    auto teardown = std::make_shared<Teardown>();
    teardown->shell = this;
    teardown->uid = uid;
    teardown->keep_local_data = keep_local_data;
    teardown->sess = std::move(draining_sess);
    run_async_mut_(
        [teardown = std::move(teardown)]
        {
            teardown->run();
        });
}

// Platform-agnostic teardown for each shell's logoutActiveAccount /
// logout_active_account / _logoutActiveAccount. Run on the active account; a
// no-op (logged_out=false) when there is none. It:
//   - captures the active uid;
//   - calls client_->request_stop() FIRST, so any run_async_mut_ worker
//     already queued or mid-flight against this client (a cancellable
//     block_on — poll_presence_now, subscribe_room, send_message, ...)
//     unblocks immediately instead of running its own HTTP timeout/retry
//     budget while the drain below waits on it;
//   - unsubscribes the current open room when not pinned by a pop-out
//     (room_subscription_refs_.count(current_room_id_) == 0) — same guard as
//     switch_active_account_impl_, folded in so Qt/Win get it too;
//   - logs out the UnifiedPush connector (when present) and presence;
//   - calls client_->logout() and SURFACES a failure via show_status_message_
//     ("Sign out failed: <msg>") — converged so every shell reports it;
//   - stop_sync() (BEFORE remove_account, per Phase-1 lifetime ordering);
//   - clears the on-disk account (SessionStore::clear_account) and the
//     per_account_rooms_ / per_account_invites_ snapshots;
//   - refreshes the tray aggregate (notify_tray_unread_) so a stale unread dot
//     clears — converged so every shell does it;
//   - marks the uid draining (AccountManager::mark_draining) BEFORE removing
//     it from AccountManager, so there is no window where it's neither
//     findable nor flagged; removes the account, resets active_account_ / the
//     client_ / event_handler_ aliases, and the agnostic visible state
//     (rooms_/invites_/current_invite_/space_stack_/identity/pagination/…);
//   - hands the session to drain_and_destroy_session_, which destroys it on
//     mut_pool_ after every task that could hold it; the uid stays flagged
//     draining meanwhile, and nothing here waits;
//   - updates the on-disk index (removes the logged-out uid; clears
//     active_user_id when none remain);
//   - BRANCHES: if an account no other window holds remains it switches to the
//     first such account via switch_active_account_impl_ +
//     refresh_account_ui_after_switch_ (the shared Task-3.3 path) and returns
//     has_remaining=true / next_uid set; otherwise (no accounts, or all held
//     by other windows) returns has_remaining=false and leaves the native
//     login-view swap to the shell.
// Does NOT touch native widgets in the empty-accounts branch (login view,
// surface visibility) — the shell does that using the returned result.
// UI-thread only.
ShellBase::LogoutResult ShellBase::logout_active_account_impl_()
{
    LogoutResult out;
    if (!active_account_)
    {
        return out; // logged_out=false → shell does nothing
    }
    // A call holds a raw pointer to this account's client, and its capture
    // threads use the shell's client. Hang up before the client is destroyed,
    // and wait for the leave: it would be lost with the client.
    if (call_session_)
    {
        end_call(true);
    }
    cancel_qr_grant_();

    const std::string uid = active_account_->user_id;
    // Signing out because the session expired, not because the user asked.
    const bool expired = uid == expired_sign_out_uid_;
    const bool keep_data = expired && !remove_expired_account_;
    auto& sess = *active_account_;
    out.logged_out = true;
    out.logged_out_uid = uid;

    settle_recovery_key_on_sign_out_(uid);

    // Deferred "New messages" moves go out first: request_stop() below
    // would cancel them.
    flush_pending_fully_read_now_(uid);

    // Signal any run_async_mut_ worker already queued or mid-flight against
    // this client (a cancellable block_on — poll_presence_now, subscribe_room,
    // send_message, ...) to give up immediately, rather than running its own
    // HTTP timeout/retry budget while the drain further down waits on it.
    // SH_FFI — does not itself queue behind whatever it's trying to interrupt.
    abort_pending_media_();
    if (client_)
    {
        client_->request_stop();
    }

    // Unsubscribe the current open room unless it's pinned by a pop-out — the
    // same guard switch_active_account_impl_ uses. Folded in so Qt/Win get it
    // too (they previously skipped this, leaking a streaming timeline sub).
    if (client_ && !current_room_id_.empty() && !room_pinned_by_popout_(current_room_id_))
    {
        client_->unsubscribe_room(current_room_id_);
    }
    current_room_id_.clear();

    // Tear down the per-account UnifiedPush connector + presence, then sign the
    // session out of the homeserver. Surface a failure on every shell.
    if (sess.up_connector)
    {
        sess.up_connector->logout();
    }
    notify_presence_logout_();
    // client_->logout() now also explicitly closes the SQLite-backed stores
    // (state/event-cache/media — see the long comment on ClientFfi::logout in
    // sdk/src/client/session.rs) before returning, which can take several
    // seconds. Dispatch it to mut_pool_ instead of calling it inline: calling
    // it synchronously here froze the UI thread for that whole duration,
    // which is what let a stale queued UI event (e.g. an image-packs-updated
    // notification for this same account, sitting in the queue since before
    // logout was even clicked) get processed only *after* the old Client had
    // already been destroyed — a genuine access-violation use-after-free, not
    // just a slow logout.
    //
    // logout() internally calls stop_sync() as its own first step, so the
    // separate synchronous sess.client->stop_sync() this function used to
    // make right after is now not just redundant but actively harmful: it
    // would contend with the just-backgrounded logout() call for the same
    // exclusive FFI lock, blocking the UI thread anyway while it waits its
    // turn. Removed below in favor of request_stop() (already called above,
    // fast, SH_FFI) having already told every task to give up.
    //
    // Captures its own shared_ptr copy of the session — not the raw client_
    // alias, which this function nulls out further down — so the Client
    // stays alive for exactly as long as this task needs it, independent of
    // whatever ShellBase does with active_account_/client_ afterward.
    // Not for an expired session: there is nothing left to revoke, and
    // Client::logout() deletes the store.
    if (client_ && !expired)
    {
        auto sess_for_logout = active_account_;
        run_async_mut_(
            [this, sess_for_logout]()
            {
                const auto res = sess_for_logout->client->logout();
                if (!res)
                {
                    post_to_ui_alive_(
                        [this, message = res.message]()
                        {
                            show_status_message_(
                                tk::trf(tk::tr("Sign out failed: {0}"), {message}));
                        });
                }
            });
    }
    sess.sync_started = false;

    forget_account_(uid);

    // Cancel any export running on this account and drop the controller's
    // pointer before the Client is handed off for destruction; the
    // remaining-account branch rebinds it in switch_active_account_impl_.
    if (history_export_controller_)
    {
        history_export_controller_->set_client(nullptr);
    }
    // Same for the settings controller: its jobs hold the session while they
    // run, and the drain below waits for exactly those references.
    if (settings_controller_)
    {
        settings_controller_->set_client(nullptr);
    }
    // Move (not reset) so the barrier task posted below — not this function
    // — drops the session's last ShellBase-held reference, off the UI thread.
    auto draining_sess = std::move(active_account_);
    client_ = nullptr;
    event_handler_ = nullptr;

    // Reset the agnostic visible state (native widget clearing stays in the
    // shell: the remaining-account branch repaints via
    // refresh_account_ui_after_switch_, the empty branch via the login view).
    space_stack_.clear();
    space_nav_frames_.clear();
    reset_unjoined_fetch_state_();
    my_user_id_.clear();
    my_display_name_.clear();
    my_avatar_url_.clear();
    own_room_avatar_.clear();
    own_room_avatar_in_flight_.clear();
    own_room_avatar_dirty_.clear();
    strip_avatar_room_.clear();
    // The signed-out account's contacts must not stay searchable.
    invalidate_known_users_();
    rooms_.clear();
    room_list_received_ = false;
    mark_room_index_dirty_();
    invites_.clear();
    current_invite_.reset();
    my_knocks_.clear();
    current_knock_status_room_id_.clear();
    knock_requests_panel_room_id_.clear();
    current_room_knock_requests_.clear();
    pagination_.clear();
    visited_lru_.clear(); // warm-subscription LRU is per-account
    reply_details_requested_.clear();
    // See the matching comment in switch_active_account_impl_().
    url_previews_.clear();
    url_preview_data_.clear();
    url_preview_in_flight_.clear();
    blurhash_attempted_.clear();
    tile_fetch_failed_.clear();
    member_gender_cache_.clear();
    member_gender_inflight_.clear();
    pending_member_gender_requests_.clear();
    member_tz_cache_.clear();
    member_tz_inflight_.clear();
    pending_member_tz_requests_.clear();
    own_profile_requests_.clear();
    reset_gif_strip_state_();
    reset_server_info_();
    push_own_status_to_strip_(); // blank the strip status on logout

    drain_and_destroy_session_(uid, std::move(draining_sess), keep_data);

    // Update the on-disk index: drop the logged-out uid.
    auto index_lock = tesseract::SessionStore::lock_index();
    auto index = tesseract::SessionStore::load_index();
    if (!keep_data)
    {
        index.user_ids.erase(std::remove(index.user_ids.begin(), index.user_ids.end(), uid),
                             index.user_ids.end());
    }

    // The survivor must be an account no other window holds; with none, this
    // window ends up like one with no accounts (the shell shows the login page).
    const auto survivor = pick_unowned_survivor_();
    if (!survivor)
    {
        if (account_manager_.accounts().empty())
        {
            index.active_user_id.clear();
        }
        else if (index.active_user_id == uid)
        {
            index.active_user_id = account_manager_.accounts().front()->user_id;
        }
        tesseract::SessionStore::save_index(index);
        // Unlike the has_remaining branch below, there's no incoming account
        // to re-point this at via switch_active_account_impl_, so it must be
        // nulled out explicitly — otherwise it keeps referencing the Client
        // this function just handed to draining_sess for async destruction.
        // Already null-safe (see test_settings_controller.cpp's stale-result
        // test), so this just prevents a permanently-stale cached pointer,
        // not a crash.
        if (settings_controller_)
        {
            settings_controller_->set_client(nullptr);
        }
        out.has_remaining = false;
        // No survivor to switch_active_account_impl_ into (which would
        // otherwise refresh the tray itself) — this window's now-empty
        // active_account_ still needs to be reflected in every menu.
        broadcast_rebuild_tray_();
        return out;
    }

    // Other accounts remain → switch to the first survivor via the shared
    // Task-3.3 path (it persists the index's active_user_id itself). The native
    // post-switch UI runs inside refresh_account_ui_after_switch_().
    const std::string next_uid = survivor->user_id;
    tesseract::SessionStore::save_index(index); // persist the uid removal first
    index_lock.unlock(); // the switch takes it again, and may wait on workers
    if (switch_active_account_impl_(next_uid))
    {
        refresh_account_ui_after_switch_();
    }
    out.has_remaining = true;
    out.next_uid = next_uid;
    return out;
}

// The sign-out sequence shared by every shell's entry point
// (logoutActiveAccount / logout_active_account / _logoutActiveAccount):
// offer to save an unsaved recovery key first (`retry` re-enters the shell's
// own sign-out once the user has decided), run logout_active_account_impl_(),
// and — when no accounts remain — clear the native-widget-free main UI.
// `on_signed_out` then runs only when an account was actually signed out and
// carries the shell's native follow-up (room-list refresh, relayout, status
// text, login-view swap). The login view is not touched here. UI-thread only.
void ShellBase::sign_out_active_account_(
    std::function<void()> retry, const std::function<void(const LogoutResult&)>& on_signed_out)
{
    // An unsaved recovery key is offered for saving first; this re-enters
    // (via `retry`) once the user has saved it or chosen to sign out anyway.
    if (intercept_sign_out_for_unsaved_key_(std::move(retry)))
    {
        return;
    }

    // Platform-agnostic teardown (unsubscribe the room, up_connector/presence
    // logout, client_->logout() + failure surface, stop_sync, clear account
    // state, tray refresh, index update, and — when other accounts remain — the
    // switch to a survivor) lives in logout_active_account_impl_.
    const auto result = logout_active_account_impl_();
    if (!result.logged_out)
    {
        return;
    }

    // Cleanup of the now-empty surface (the remaining-account branch already
    // repainted via refresh_account_ui_after_switch_).
    if (!result.has_remaining)
    {
        clear_main_ui_after_last_logout_();
    }

    if (on_signed_out)
    {
        on_signed_out(result);
    }
}

void ShellBase::logout_active_account_ui_()
{
    close_settings_if_open_();
    // `retry` re-enters once the user has dealt with the unsaved-key prompt,
    // possibly after this window is gone.
    sign_out_active_account_(guarded(
                                 [this]
                                 {
                                     logout_active_account_ui_();
                                 }),
                             [this](const LogoutResult& result)
                             {
                                 finish_sign_out_ui_(result);
                             });
}

void ShellBase::finish_sign_out_ui_(const LogoutResult& result)
{
    rebuild_account_picker_();
    on_signed_out_ui_(result);
    if (!result.has_remaining)
    {
        refresh_room_list_();
        request_relayout_();
        pending_login_is_add_account_ = false;
        add_account_return_uid_.clear();
        show_sign_in_screen_ui_();
        show_status_message_(tk::tr("Signed out"), 3000);
        return;
    }
    show_status_message_(tk::trf(tk::tr("Signed out of {0}"), {result.logged_out_uid}), 3000);
}

void ShellBase::request_relogin_(const std::string& user_id)
{
    auto* dialog = main_app_ ? main_app_->confirm_dialog() : nullptr;
    // A second report for the account being asked about: the answer is still
    // to come, and signing out now would take "Remove account" from the user.
    if (dialog && dialog->is_open() && relogin_prompt_uid_ == user_id)
    {
        return;
    }
    if (!dialog || dialog->is_open())
    {
        sign_out_expired_account_(user_id, false);
        return;
    }
    // Nothing else can get rid of an account the server ended: signing in
    // again to sign out is impossible once it is deactivated.
    views::ConfirmDialog::Options opts;
    opts.title = tk::tr("Session expired");
    opts.body = tk::trf(tk::tr("The server signed out {0}. You can keep its data on this "
                               "computer, including encryption keys, for the next sign-in, or "
                               "remove the account."),
                        {user_id});
    opts.confirm_label = tk::tr("Remove account");
    opts.cancel_label = tk::tr("Keep data");
    opts.destructive = true;
    opts.on_cancel = guarded(
        [this, user_id]
        {
            relogin_prompt_uid_.clear();
            sign_out_expired_account_(user_id, false);
        });
    dialog->open(std::move(opts), guarded(
                                      [this, user_id]
                                      {
                                          relogin_prompt_uid_.clear();
                                          sign_out_expired_account_(user_id, true);
                                      }));
    relogin_prompt_uid_ = user_id;
}

void ShellBase::sign_out_expired_account_(const std::string& user_id, bool remove)
{
    if (active_account_ && active_account_->user_id == user_id)
    {
        // ShellBase has already shown "Session expired…" and cleared and stopped
        // the account. Not the user's sign-out, so don't offer to save an
        // unsaved recovery key first (it's kept for the next sign-in).
        skip_unsaved_key_check_for_next_sign_out_();
        expired_sign_out_uid_ = user_id;
        remove_expired_account_ = remove;
        logout_active_account_ui_();
        remove_expired_account_ = false;
        expired_sign_out_uid_.clear();
        // The sign-out's own "Signed out" message replaced this one.
        show_status_message_(tk::tr("Session expired; please log in again."));
        return;
    }
    // A non-active account expired: tear it down as a sign-out would (minus
    // the network logout, the token is already dead) without disturbing the
    // foreground account.
    if (auto sess = account_manager_.find(user_id))
    {
        const std::string uid = user_id; // may alias sess->user_id
        cancel_qr_grant_();
        if (sess->client)
        {
            sess->client->request_stop();
        }
        if (sess->up_connector)
        {
            sess->up_connector->logout();
        }
        sess->sync_started = false;
        if (remove)
        {
            settle_recovery_key_on_sign_out_(uid);
        }
        forget_account_(uid);
        drain_and_destroy_session_(uid, std::move(sess), !remove);
        rebuild_account_picker_();
        broadcast_rebuild_tray_();
    }
    const auto index_lock = tesseract::SessionStore::lock_index();
    auto index = tesseract::SessionStore::load_index();
    if (remove)
    {
        index.user_ids.erase(std::remove(index.user_ids.begin(), index.user_ids.end(), user_id),
                             index.user_ids.end());
    }
    if (index.active_user_id == user_id && active_account_)
    {
        index.active_user_id = active_account_->user_id;
    }
    tesseract::SessionStore::save_index(index);
}

void ShellBase::clear_main_ui_after_last_logout_()
{
    if (room_view_)
    {
        room_view_->clear_room();
        room_view_->set_messages({});
        // Drop RoomView's (and its EmojiPicker/StickerPicker's) cached raw
        // Client* — it's never re-pointed once there's no survivor to
        // switch to, and the old Client is about to be destroyed
        // asynchronously by logout_active_account_impl_'s drain barrier.
        room_view_->set_client(nullptr);
    }
    if (main_app_)
    {
        main_app_->clear_content();
        main_app_->show_encryption_reminder(false);
    }
}

Client* ShellBase::reset_pending_login_client_()
{
    // LoginView's discovery/probe workers capture the old client by raw
    // pointer and may still be mid-call on it: retire it instead of
    // destroying it here.
    // idle(), not pending_count(): a worker that is already running (blocked
    // inside a discovery call) is no longer queued but still uses the client.
    if (pool_.idle() && mut_pool_.idle())
    {
        retired_login_clients_.clear();
        retired_login_dirs_.remove_all();
    }
    // An abandoned attempt's pending-* dir goes with its retired client.
    retired_login_dirs_.add(std::move(pending_login_temp_dir_));
    pending_login_temp_dir_.clear();
    if (pending_login_client_)
    {
        retired_login_clients_.push_back(std::move(pending_login_client_));
    }
    pending_login_client_ = std::make_unique<Client>();
    return pending_login_client_.get();
}

void ShellBase::restart_sdk_begin_(
    std::function<void(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t)>
        recompute_callback)
{
    if (!client_ || my_user_id_.empty())
    {
        return;
    }
    // load_account_with_key(), not load_account(): the latter returns the raw
    // SecretStore blob, which for a store-key account is the wrapper
    // {"tesseract_store_key_wrapper":…,"session":…,"store_key":…} — restore_session
    // then chokes on it ("missing field `client_id`"). Mirror the startup
    // restore path (restore_accounts_blocking_).
    auto found = tesseract::SessionStore::current_account_with_key(my_user_id_);
    if (found.status != tesseract::SessionStore::AccountLookup::Status::Found)
    {
        show_status_message_(
            tk::tr("Couldn't clear the cache: this account's session is missing."));
        return;
    }

    // ── Phase A (UI thread): tear the account's UI state down ────────────────

    // Deferred "New messages" moves go out first: request_stop() would
    // cancel them.
    flush_pending_fully_read_now_(my_user_id_);

    // Tell any in-flight run_async_mut_ task to give up before Phase B queues
    // behind it for the exclusive FFI lock.
    abort_pending_media_();
    client_->request_stop();

    // Deselect the active room / thread panel — cached timeline data is going.
    {
        if (main_room_pane_)
        {
            auto _tt = compute_thread_transition_(
                main_room_pane_->thread_panel(), main_room_pane_->thread_panel_prev(),
                main_room_pane_->thread_root(), ThreadTrigger::RoomSwitch, {});
            main_room_pane_->apply_thread_transition_(_tt);
        }
    }

    // Forget the open-tab layout entirely: clear it locally now, and Phase B
    // pushes an empty im.gnomos.tesseract account-data event (while sync is
    // still live) so the resync can't bring the tabs back.
    // Only the layout (and the recent-rooms history) is forgotten — every
    // other synced preference (carried_prefs_()) and any keys this build
    // doesn't write are carried over.
    const auto empty_layout_data = tesseract::Prefs::without_layout(carried_prefs_());
    const std::string empty_layout = tesseract::Prefs::serialize(
        empty_layout_data, active_account_ ? active_account_->prefs_json : std::string{});
    current_room_id_.clear();
    tabs_.clear();
    active_tab_idx_ = 0;
    recent_room_ids_.clear();
    if (active_account_)
    {
        active_account_->open_rooms.clear();
        active_account_->last_room.clear();
        active_account_->recent_rooms.clear();
    }
    account_data_dirty_ = false;
    pending_restore_rooms_.clear();

    // Close every pop-out window for this account and forget them.
    close_popouts_for_account_(my_user_id_);

    // Drop every per-account, room-keyed cache (superset of the account-switch
    // reset in switch_active_account_impl_).
    if (main_room_pane_)
    {
        main_room_pane_->clear_compose_drafts_();
    }
    space_stack_.clear();
    space_nav_frames_.clear();
    reset_unjoined_fetch_state_();
    pagination_.clear();
    other_account_pagination_.clear(); // every pop-out was closed above
    visited_lru_.clear();
    reply_details_requested_.clear();
    // MSC4278 per-account gating state.
    room_preview_overrides_.clear();
    room_preview_override_in_flight_.clear();
    pending_preview_overrides_.clear();
    revealed_events_.clear();
    url_previews_.clear();
    url_preview_data_.clear();
    url_preview_in_flight_.clear();
    blurhash_attempted_.clear();
    tile_fetch_failed_.clear();
    media_fetch_failed_.clear();
    member_gender_cache_.clear();
    member_gender_inflight_.clear();
    pending_member_gender_requests_.clear();
    member_tz_cache_.clear();
    member_tz_inflight_.clear();
    pending_member_tz_requests_.clear();
    own_profile_requests_.clear();
    reset_gif_strip_state_();
    cancel_debounce_(DebounceSlot::MessageSearch);
    search_pending_queries_.clear();

    // Empty the visible room list; sliding sync repopulates it from scratch.
    rooms_.clear();
    room_list_received_ = false;
    per_account_rooms_.erase(my_user_id_);
    mark_room_index_dirty_();

    on_tab_state_changed_ui_();
    show_status_message_(tk::tr("Clearing cache…"), /*auto_clear_ms=*/0);

    // ── Phase B (mut_pool_): blocking SDK wipe + in-place re-restore ─────────

    auto sess = active_account_;
    run_async_mut_(
        [this, sess, session_json = std::move(found.account.session_json),
         store_key = std::move(found.account.store_key), empty_layout,
         recalc = std::move(recompute_callback)]() mutable
        {
            // Push the empty tab layout while the client is still synced.
            sess->client->save_prefs_json_blocking(empty_layout);

            // clear_caches() is self-contained (expires the sliding-sync
            // sessions, stops sync, closes + deletes the stores) — do NOT
            // stop_sync() first.
            sess->client->clear_caches();

            // The store key persists on the reused ClientFfi, but re-set it
            // defensively so a fresh encrypted store opens with the right key
            // (mirrors the startup restore path).
            if (!store_key.empty())
            {
                sess->client->set_store_key(store_key);
            }

            auto res = sess->client->restore_session(session_json);
            if (!res.ok)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                res = sess->client->restore_session(session_json); // retry once
            }
            const bool ok = res.ok;
            if (ok)
            {
                sess->client->start_sync(sess->bridge.get());
                // clear_caches() wiped search_index.db and reset the SDK's
                // indexing gate; re-apply the user's search-indexing
                // preference against the fresh store exactly as the startup
                // restore path does (restore_all_accounts_blocking_). This is
                // now a real off->on transition, so an enabled index re-runs
                // its one-time history backfill.
                apply_search_indexing_pref_(*sess->client);
            }

            // ── Phase C (UI thread): rebuild the UI ──────────────────────────
            post_to_ui_alive_(
                [this, sess, ok, err = res.message, recalc = std::move(recalc)]() mutable
                {
                    sess->sync_started = ok;
                    if (ok)
                    {
                        show_status_message_(tk::tr("Cache cleared."));
                    }
                    else
                    {
                        show_status_message_(tk::trf(tk::tr("Cache cleared, but reloading failed: "
                                                            "{0}"),
                                                     {err}),
                                             /*auto_clear_ms=*/0);
                    }
                    refresh_account_ui_after_switch_();
                    if (recalc)
                    {
                        compute_cache_sizes_(std::move(recalc));
                    }
                });
        });
}

// The per-account preference pushes that a freshly started (or re-started)
// client needs. Worker-thread safe; shared by startup restore and the
// in-place client reload so the two cannot drift.
void ShellBase::apply_account_prefs_(tesseract::Client& client)
{
    apply_search_indexing_pref_(client);
    apply_membership_events_pref_(client);
    apply_unhandled_events_pref_(client);
    apply_state_events_pref_(client);
    apply_deleted_messages_pref_(client);
    apply_bundled_url_previews_pref_(client);
    apply_msc2545_legacy_compat_pref_(client);
    apply_low_power_pref_(client);
}

bool ShellBase::encryption_flags_pending_()
{
    const auto& s = tesseract::Settings::instance();
    return s.exclude_insecure_devices != tesseract::Client::exclude_insecure_devices_applied() ||
           s.block_sends_on_unverified_devices !=
               tesseract::Client::block_sends_on_unverified_devices_applied();
}

// Called when the settings page closes. `from_login` is true when settings
// were opened from the login screen (no client to rebuild, and the main
// surface hosting the busy dialog is not showing): then only the process-wide
// flags are updated, for the next client to be built.
void ShellBase::apply_encryption_flags_after_settings_(bool from_login)
{
    if (!encryption_flags_pending_())
    {
        return;
    }
    // Reset-identity and sign-out paths close settings first and then start
    // their own flow; leave the flags pending (retried on the next close).
    if (!from_login && (encryption_setup_shown_ || encryption_flow_.has_flow()))
    {
        return;
    }
    if (from_login || account_manager_.accounts().empty())
    {
        const auto& s = tesseract::Settings::instance();
        tesseract::Client::set_exclude_insecure_devices(s.exclude_insecure_devices);
        tesseract::Client::set_block_sends_on_unverified_devices(
            s.block_sends_on_unverified_devices);
        return;
    }
    reload_clients_for_encryption_change_();
}

// Rebuild every signed-in account's SDK client in place so the encryption
// flags (read when a client is built) take effect without a restart. Unlike
// restart_sdk_begin_ no store is wiped and the UI (tabs, drafts, open rooms)
// is kept; only the room timelines are re-subscribed. An undismissable busy
// dialog covers the window while the clients reconnect.
void ShellBase::reload_clients_for_encryption_change_()
{
    if (busy_dialog_open_ || !encryption_flags_pending_())
    {
        return;
    }

    // Every window's clients are rebuilt, so every window takes part.
    const auto registered = account_manager_.all_windows();
    std::vector<ShellBase*> windows(registered.begin(), registered.end());
    if (std::find(windows.begin(), windows.end(), this) == windows.end())
    {
        windows.push_back(this);
    }
    if (std::any_of(windows.begin(), windows.end(),
                    [](const ShellBase* w)
                    {
                        return w->active_call() != nullptr;
                    }))
    {
        show_status_message_(tk::tr("Encryption settings will apply once the call ends."));
        return;
    }
    if (encryption_flow_.has_flow())
    {
        show_status_message_(
            tk::tr("Encryption settings will apply once you finish confirming your device."));
        return;
    }

    struct Job
    {
        std::shared_ptr<AccountSession> sess;
        std::string session_json;
        std::vector<std::uint8_t> store_key;
        bool ok = true;
        std::string error;
    };
    std::vector<Job> jobs;
    for (const auto& sess : account_manager_.accounts())
    {
        if (!sess || !sess->client)
        {
            continue;
        }
        auto found = tesseract::SessionStore::current_account_with_key(sess->user_id);
        if (found.status != tesseract::SessionStore::AccountLookup::Status::Found)
        {
            continue;
        }
        jobs.push_back(
            {sess, std::move(found.account.session_json), std::move(found.account.store_key)});
    }

    // The flags must be set before any client is rebuilt (this also keeps the
    // applied-value accessors RoomPane::retry_blocked_send_ reads current).
    {
        const auto& s = tesseract::Settings::instance();
        tesseract::Client::set_exclude_insecure_devices(s.exclude_insecure_devices);
        tesseract::Client::set_block_sends_on_unverified_devices(
            s.block_sends_on_unverified_devices);
    }
    if (jobs.empty())
    {
        return;
    }

    // ── Phase A (UI thread) ─────────────────────────────────────────────────
    for (const auto& j : jobs)
    {
        flush_pending_fully_read_now_(j.sess->user_id);
    }
    // Pop-outs keep their own timeline subscriptions; collect them to restore.
    PopoutSubscriptions popout_subs;
    for (ShellBase* w : windows)
    {
        w->prepare_for_client_reload_(popout_subs);
    }
    for (const auto& j : jobs)
    {
        // Tell any in-flight run_async_mut_ task to give up before the
        // reload below queues behind it for the exclusive FFI lock.
        j.sess->client->request_stop();
    }

    // ── Phase B (mut_pool_): blocking rebuild of every account ──────────────
    run_async_mut_(
        [this, jobs = std::move(jobs), popout_subs = std::move(popout_subs)]() mutable
        {
            for (auto& j : jobs)
            {
                auto& client = *j.sess->client;
                // Self-contained teardown that keeps every on-disk store.
                client.reload_client();
                if (!j.store_key.empty())
                {
                    client.set_store_key(j.store_key);
                }
                auto res = client.restore_session(j.session_json);
                if (!res.ok)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(250));
                    res = client.restore_session(j.session_json); // retry once
                }
                j.ok = res.ok;
                j.error = res.message;
                if (j.ok)
                {
                    client.start_sync(j.sess->bridge.get());
                    apply_account_prefs_(client);
                }
            }
            for (const auto& [sess, rid] : popout_subs)
            {
                for (const auto& j : jobs)
                {
                    if (j.sess == sess && j.ok && sess->client)
                    {
                        sess->client->subscribe_room(rid);
                    }
                }
            }

            // ── Phase C (UI thread) ─────────────────────────────────────────
            post_to_ui_alive_(
                [this, jobs = std::move(jobs)]() mutable
                {
                    std::string first_error;
                    for (const auto& j : jobs)
                    {
                        j.sess->sync_started = j.ok;
                        if (!j.ok && first_error.empty())
                        {
                            first_error = j.error;
                        }
                    }
                    const auto registered = account_manager_.all_windows();
                    std::vector<ShellBase*> windows(registered.begin(), registered.end());
                    if (std::find(windows.begin(), windows.end(), this) == windows.end())
                    {
                        windows.push_back(this);
                    }
                    for (ShellBase* w : windows)
                    {
                        w->finish_client_reload_(first_error);
                    }
                });
        });
}

void ShellBase::prepare_for_client_reload_(PopoutSubscriptions& popout_subs)
{
    busy_dialog_open_ = true;
    if (main_app_ && main_app_->busy_dialog())
    {
        main_app_->busy_dialog()->open(
            tk::tr("Applying encryption settings…"),
            tk::tr("Your accounts are reconnecting. This takes a few seconds."));
        request_relayout_();
    }
    show_status_message_(tk::tr("Applying encryption settings…"), /*auto_clear_ms=*/0);

    // The thread panels and live timeline subscriptions go away with the
    // client; forget their bookkeeping so reopening the room re-subscribes
    // from scratch. Tabs, drafts and recents stay.
    const auto close_thread = [](RoomPane* pane)
    {
        if (pane)
        {
            pane->apply_thread_transition_(
                compute_thread_transition_(pane->thread_panel(), pane->thread_panel_prev(),
                                           pane->thread_root(), ThreadTrigger::RoomSwitch, {}));
        }
    };
    close_thread(main_room_pane_.get());
    visited_lru_.clear();
    room_last_active_.clear();
    thread_last_active_.clear();
    pagination_.clear();
    reply_details_requested_.clear();

    for (const auto& [rid, w] : secondary_windows_)
    {
        if (!w)
        {
            continue;
        }
        close_thread(w->pane());
        if (auto sess = account_manager_.find(w->owner_user_id()))
        {
            popout_subs.emplace_back(std::move(sess), rid);
        }
    }
}

void ShellBase::finish_client_reload_(const std::string& first_error)
{
    busy_dialog_open_ = false;
    if (main_app_ && main_app_->busy_dialog())
    {
        main_app_->busy_dialog()->close();
        request_relayout_();
    }
    if (first_error.empty())
    {
        show_status_message_(tk::tr("Encryption settings applied."));
    }
    else
    {
        show_status_message_(tk::trf(tk::tr("Encryption settings applied, but "
                                            "reloading failed: {0}"),
                                     {first_error}),
                             /*auto_clear_ms=*/0);
    }
    if (active_account_ && client_)
    {
        refresh_account_ui_after_switch_();
        if (!current_room_id_.empty())
        {
            on_room_selected_(current_room_id_);
        }
    }
}

void ShellBase::set_initial_account(std::shared_ptr<AccountSession> account)
{
    active_account_ = std::move(account);
}

// True when this window's startup should reuse the already-restored,
// already-syncing accounts from the shared AccountManager instead of
// re-restoring from disk. A spawned (secondary) window finds the manager
// already populated, has a pinned active_account_ (via set_initial_account),
// and has not bound a client yet. The first (primary) window finds the
// manager empty; the primary re-login path runs with client_ already set.
// Platform startup entries (doLogin / do_login / start_login / beginLogin)
// check this first and, if true, bind the pinned account without restoring.
bool ShellBase::is_secondary_window_startup_() const
{
    return !account_manager_.accounts().empty() && active_account_ && !client_;
}

void ShellBase::on_account_picker_select_(const std::string& uid)
{
    if (account_manager_.dedicated_window(uid) == this)
    {
        return; // already shown here
    }
    // Held by another window (shown there, or kept alive by its pop-outs):
    // raise it rather than take the account away from it.
    if (auto* owner = account_owner_window_(uid))
    {
        owner->raise_and_activate_();
        return;
    }
    if (is_ctrl_held_())
    {
        auto session = account_manager_.find(uid);
        if (session)
        {
            spawn_main_window_(session);
        }
        return;
    }
    if (is_pinned_window_)
    {
        // A popped-out window is bound to one account; open the chosen account in
        // its own window rather than hijacking this one.
        if (auto session = account_manager_.find(uid))
        {
            spawn_main_window_(session);
        }
        return;
    }
    switch_active_account_(uid);
}

// ---------------------------------------------------------------------------
// Sync-error handling (reconnect / soft-logout recovery / relogin)
// ---------------------------------------------------------------------------

void ShellBase::restart_account_sync_(const std::string& user_id)
{
    auto sess = account_manager_.find(user_id);
    if (sess && !sess->sync_started && sess->client)
    {
        sess->sync_started = true;
        run_async_mut_(
            [sess]()
            {
                if (sess && sess->client)
                {
                    sess->client->start_sync(sess->bridge.get());
                }
            });
    }
}

void ShellBase::schedule_sync_restart_(const std::string& user_id, int delay_ms)
{
    // The timer is native (post_to_ui_after_ → QTimer / g_timeout_add /
    // SetTimer / dispatch_after); the body is the shared restart helper.
    post_to_ui_after_(delay_ms,
                      [this, user_id]()
                      {
                          auto activity_scope = activity_.begin("sync-restart", "Sync", "one-shot");
                          restart_account_sync_(user_id);
                      });
}

// Wait before restarting sync after the `attempts`-th failure in a row: 5 s,
// doubling, at most 5 minutes.
static int sync_restart_delay_ms(int attempts)
{
    const int shift = std::min(std::max(attempts - 1, 0), 6);
    return std::min(5000 << shift, 300000);
}

// Agnostic sync-error state machine, shared by every shell. Reacts to the
// SDK sync-error callback's contexts:
//   - "sync_error"       (terminal: the supervisor gave up): nothing else
//     restarts sync, so stop it and restart with a bounded backoff (5 s,
//     doubling, at most 5 min) via schedule_sync_restart_().
//   - "sync_auth_error"  + soft_logout: restore the soft-logged-out session
//     (refresh-token flow), re-fetch display_name / avatar_url onto the
//     AccountSession, re-bind this window's identity strip when the affected
//     account is the active one, and restart sync. If the session can't be
//     restored (or this isn't a soft logout), clear the stored account, stop
//     sync, and ask the shell to relogin via request_relogin_().
//   - "sync_init" / "event_cache_init" (sync never started): show why, persistently,
//     and retry on the same backoff.
//   - else: surface `description` in the status bar.
// Centralizing this fixes prior per-shell drift (notably macOS, which
// skipped the post-refresh display-name/avatar re-fetch + strip re-bind).
void ShellBase::handle_sync_error_impl_(std::string context, std::string user_id,
                                        std::string description, bool soft_logout)
{
    auto affected = account_manager_.find(user_id);

    if (context == "sync_error")
    {
        show_status_message_(tk::tr("Sync error: reconnecting\xe2\x80\xa6"));
        if (affected && affected->client)
        {
            // stop_sync can wait a long time, so it runs on the mutating pool.
            // The restart is queued on the same pool afterwards, so it runs
            // after the stop.
            auto sess = affected;
            run_async_mut_(
                [sess]()
                {
                    if (sess && sess->client)
                    {
                        sess->client->stop_sync();
                    }
                });
            affected->sync_started = false;
            schedule_sync_restart_(
                affected->user_id,
                sync_restart_delay_ms(++sync_error_restarts_[affected->user_id]));
        }
        return;
    }

    if (context == "sync_init" || context == "event_cache_init")
    {
        // start_sync gave up before syncing began (the sync service or the
        // event cache wouldn't start), so nothing is running and nothing else
        // retries. Say why until it works, and try again on the same bounded
        // backoff as a terminal sync error. No stop_sync: nothing was started.
        show_status_message_(
            tk::trf(tk::tr("Couldn't start syncing: {0}. Retrying\xe2\x80\xa6"), {description}), 0);
        if (affected && affected->client)
        {
            affected->sync_started = false;
            schedule_sync_restart_(
                affected->user_id,
                sync_restart_delay_ms(++sync_error_restarts_[affected->user_id]));
        }
        return;
    }

    if (context == "sync_auth_error")
    {
        if (soft_logout && affected && affected->client)
        {
            // load_account_with_key(), not load_account(): the latter returns
            // the raw SecretStore blob, which for a store-key account is the
            // wrapper {"tesseract_store_key_wrapper":…} that restore_session
            // rejects ("missing field `client_id`") — so recovery always failed
            // and fell through to wiping the account's crypto store.
            auto found = tesseract::SessionStore::current_account_with_key(affected->user_id);
            using Lookup = tesseract::SessionStore::AccountLookup::Status;
            if (found.status == Lookup::Unreadable)
            {
                // Both paths below delete the account's store, which may hold
                // the only copy of its keys.
                affected->sync_started = false;
                show_status_message_(tk::tr("Couldn't read your saved sign-in. Unlock your "
                                            "keyring and restart Tesseract."),
                                     0);
                return;
            }
            if (found.status == Lookup::Found)
            {
                show_status_message_(tk::tr("Reconnecting session\xe2\x80\xa6"));
                // All of this is network and SQLite work: off the UI thread, on
                // the serialised pool like the other restore paths.
                run_async_mut_(
                    [this, sess = affected, loaded = std::move(found.account)]() mutable
                    {
                        // Ends the old session's tasks and handlers, or they
                        // would live on beside the restored one.
                        sess->client->stop_sync();
                        if (!loaded.store_key.empty())
                        {
                            sess->client->set_store_key(loaded.store_key);
                        }
                        const bool restored =
                            static_cast<bool>(sess->client->restore_session(loaded.session_json));
                        std::string name, avatar;
                        if (restored)
                        {
                            name = sess->client->get_display_name();
                            avatar = sess->client->get_avatar_url();
                            sess->client->start_sync(sess->bridge.get());
                        }
                        post_to_ui_alive_(
                            [this, sess, restored, name = std::move(name),
                             avatar = std::move(avatar)]
                            {
                                if (!restored)
                                {
                                    // Never wipe the account automatically: the
                                    // failure may just be the network, and the keys
                                    // here may be the only copy. Signing out is the
                                    // user's explicit action.
                                    sess->sync_started = false;
                                    show_status_message_(
                                        tk::tr("Couldn't reconnect your session. Check your "
                                               "connection, or sign out and back in from "
                                               "Settings."));
                                    return;
                                }
                                sess->display_name = name;
                                sess->avatar_url = avatar;
                                // Re-bind this window's identity strip when the
                                // affected account is the one currently shown here.
                                if (active_account_ && sess == active_account_)
                                {
                                    my_user_id_ = sess->user_id;
                                    my_display_name_ = sess->display_name;
                                    my_avatar_url_ = sess->avatar_url;
                                    refresh_user_strip_();
                                }
                                sess->sync_started = true;
                                show_status_message_(tk::tr("Reconnected"));
                            });
                    });
                return;
            }
            // No stored credentials at all: nothing can be restored, so this
            // falls through to the sign-in path below.
        }
        // No usable stored session (or a hard logout, where the server has
        // revoked it): stop sync and relogin. The stored data stays until the
        // new sign-in replaces it.
        if (affected)
        {
            if (affected->client)
            {
                affected->client->request_stop();
                // Can wait a long time: not on the UI thread.
                run_async_mut_(
                    [sess = affected]
                    {
                        sess->client->stop_sync();
                    });
            }
            affected->sync_started = false;
        }
        show_status_message_(tk::tr("Session expired; please log in again."));
        // The sign-out drain waits for this to be the session's last holder.
        affected.reset();
        request_relogin_(user_id);
        return;
    }

    // Any other sync error: surface the description.
    show_status_message_(std::move(description));
}
} // namespace tesseract
