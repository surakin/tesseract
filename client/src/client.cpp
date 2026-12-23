#include "tesseract/sdk_localizer.h"
#include "tesseract/child_env.h"
#include "tesseract/client.h"
#include "tesseract/utf8.h"
#include "tesseract/event_handler_bridge.h"
#include "tesseract/markdown.h"
#include "tesseract/paths.h"
#include "tesseract/settings.h"
#include "detached_launch.h"

// cxx-generated header (produced by corrosion_add_cxxbridge)
#include "ffi_convert.h"

#include <atomic>
#include <nlohmann/json.hpp>

#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include "tesseract/win32.h"
#include "tesseract/win32/windows_enable.h"
#include <shellapi.h>
#include "tesseract/win32/windows_disable.h"
#elif defined(__APPLE__)
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#endif

namespace tesseract
{

namespace
{

std::string& log_filter_override_storage()
{
    static std::string filter;
    return filter;
}

} // namespace

void set_log_filter_override(std::string filter)
{
    log_filter_override_storage() = std::move(filter);
}

// ---------------------------------------------------------------------------
// Pimpl
// ---------------------------------------------------------------------------
struct Client::Impl
{
    rust::Box<tesseract_ffi::ClientFfi> ffi;
    // Used without ffi_mu: a sign-in holds it exclusively while it starts.
    rust::Box<tesseract_ffi::LoginAbort> login_abort;
    // Shared, mutex-guarded slot holding the IEventHandler the sync bridge
    // dispatches to. Created on demand in start_sync and detached in stop_sync
    // so a sync-task callback that fires after stop_sync() (tokio abort only
    // *requests* cancellation) observes a null handler and drops, instead of
    // dereferencing the about-to-be-destroyed handler. See HandlerSlot.
    std::shared_ptr<tesseract_ffi::HandlerSlot> handler_slot;
    // Guards EVERY call that crosses the cxx boundary into ClientFfi, as a
    // reader/writer lock. The receiver of each bridge method decides the mode:
    //
    //   * `&mut ClientFfi` methods  -> MUT_FFI (unique_lock, exclusive).
    //   * `&ClientFfi`     methods  -> SH_FFI  (shared_lock, concurrent).
    //
    // Soundness: cxx maps `&self` to a shared `&` borrow of the boxed ClientFfi;
    // any number of those may overlap because every field a `&self` method
    // touches is `Sync` and mutated only through interior-mutability primitives
    // (parking_lot RwLock/Mutex, atomics, Arc<Mutex<…>>) on the Rust side. cxx
    // maps `&mut self` to a `&mut` borrow, which aliased with ANY other borrow
    // is undefined behaviour — hence those keep the exclusive lock.
    //
    // Why this matters (the bug it fixes): the lock is held across blocking
    // `block_on` calls (e.g. subscribe_room building a timeline on a worker).
    // Previously a single coarse mutex serialised everything, so a worker mid-
    // block_on blocked the UI thread the instant it did a cheap read
    // (list_room_threads / subscribe_room_threads during a room switch) — a
    // visible freeze. Those reads are now `&self`/shared and run concurrently
    // with the worker's `&self`/shared block_on, so they no longer block.
    //
    // Residual: a handful of genuine writers still do a long block_on under the
    // unique lock — restore_session, oauth_begin/await, start_sync, stop_sync,
    // clear_caches, logout. All are rare/one-shot and off the room-switch path,
    // so they are acceptable; do not add new long-blocking `&mut self` methods.
    //
    // `mutable` so the lock can be taken inside `const` reader methods.
    mutable std::shared_mutex ffi_mu;

    explicit Impl()
        : ffi(tesseract_ffi::client_create(Settings::instance().sdk_log_level.c_str(),
                                           log_filter_override_storage().c_str())),
          login_abort(ffi->login_abort_handle())
    {
    }
};

// Exclusive lock for wrappers that call a `&mut ClientFfi` bridge method.
#define MUT_FFI std::unique_lock<std::shared_mutex> _fmu_(impl_->ffi_mu)
// Shared lock for wrappers that call a `&ClientFfi` bridge method — these run
// concurrently with each other (and never block behind a shared block_on).
#define SH_FFI std::shared_lock<std::shared_mutex> _fsu_(impl_->ffi_mu)

namespace
{
// cxx maps `&Vec<String>` params to `const rust::Vec<rust::String>&`.
rust::Vec<rust::String> to_rust_strings(const std::vector<std::string>& in)
{
    rust::Vec<rust::String> out;
    out.reserve(in.size());
    for (const auto& s : in)
    {
        out.push_back(s);
    }
    return out;
}
} // namespace

// ---------------------------------------------------------------------------

Client::Client() : impl_(std::make_unique<Impl>())
{
}

Client::~Client() = default;

Client::Client(Client&&) noexcept = default;
Client& Client::operator=(Client&&) noexcept = default;

// ---------------------------------------------------------------------------

void Client::set_data_dir(const std::string& path)
{
    MUT_FFI;
    impl_->ffi->set_data_dir(utf8_lossy(path));
}

void Client::set_store_key(const std::vector<uint8_t>& key)
{
    MUT_FFI;
    rust::Slice<const std::uint8_t> slice{key.data(), key.size()};
    impl_->ffi->set_store_key(slice);
}

std::vector<uint8_t> Client::store_key() const
{
    SH_FFI;
    auto v = impl_->ffi->store_key();
    return std::vector<uint8_t>(v.begin(), v.end());
}

Client::OAuthFlow Client::begin_oauth(const std::string& homeserver, bool register_account,
                                      const std::string& user_id_hint, OAuthRedirect redirect)
{
    MUT_FFI;
    auto r = impl_->ffi->oauth_begin(homeserver, register_account, user_id_hint,
                                     redirect == OAuthRedirect::External);
    return OAuthFlow{
        .ok = r.ok,
        .message = tesseract::localize_sdk_message(std::string(r.message)),
        .auth_url = std::string(r.auth_url),
        .redirect_uri = std::string(r.redirect_uri),
    };
}

bool Client::homeserver_supports_registration(const std::string& homeserver)
{
    SH_FFI;
    return impl_->ffi->homeserver_supports_registration(homeserver);
}

bool Client::homeserver_supports_oauth(const std::string& homeserver)
{
    SH_FFI;
    return impl_->ffi->homeserver_supports_oauth(homeserver);
}

// The browser and QR waits run in slices of about 50 ms, each under the shared
// FFI lock. The lock is released between slices, so a writer queued behind a wait
// gets in, and cancel_oauth() / cancel_qr_grant() can reach the flow.
namespace
{
constexpr auto kWaitGap = std::chrono::milliseconds(10);

template <typename Slice>
auto run_slices(Slice slice)
{
    for (;;)
    {
        auto step = slice();
        if (!step.pending)
        {
            return step;
        }
        std::this_thread::sleep_for(kWaitGap);
    }
}
} // namespace

Result Client::await_oauth()
{
    // Waits in slices (see run_slices). Each slice holds the shared lock only for
    // its own duration, so cancel_oauth() gets in between slices and ends the wait.
    // Storing the Client needs the exclusive lock, so that step runs once the
    // wait has succeeded.
    const auto step = run_slices(
        [this]
        {
            SH_FFI;
            return impl_->ffi->oauth_await_slice();
        });
    if (!step.ok)
    {
        return {false, tesseract::localize_sdk_message(std::string(step.message))};
    }
    MUT_FFI;
    return from_ffi(impl_->ffi->oauth_commit());
}

Result Client::deliver_oauth_callback(const std::string& url)
{
    // SH_FFI: runs between await slices, like cancel_oauth().
    SH_FFI;
    return from_ffi(impl_->ffi->oauth_deliver_callback(url));
}

void Client::reset_login_cancel()
{
    impl_->login_abort->reset();
}

void Client::cancel_oauth()
{
    // A sign-in that is still starting holds the lock: end it first.
    impl_->login_abort->abort();
    // SH_FFI: each await slice holds the shared lock only briefly, so this gets in
    // between slices.
    SH_FFI;
    impl_->ffi->oauth_cancel();
}

#ifdef TESSERACT_LEGACY_LOGIN_ENABLED
Result Client::login_password(const std::string& homeserver, const std::string& username,
                              const std::string& password)
{
    MUT_FFI;
    return from_ffi(impl_->ffi->login_password(homeserver, username, password));
}

Client::OAuthFlow Client::begin_sso(const std::string& homeserver, const std::string& idp_id,
                                    OAuthRedirect redirect)
{
    MUT_FFI;
    auto r = impl_->ffi->sso_begin(homeserver, idp_id, redirect == OAuthRedirect::External);
    return OAuthFlow{
        .ok = r.ok,
        .message = tesseract::localize_sdk_message(std::string(r.message)),
        .auth_url = std::string(r.auth_url),
        .redirect_uri = std::string(r.redirect_uri),
    };
}

std::vector<std::uint8_t> Client::fetch_login_icon(const std::string& homeserver,
                                                   const std::string& mxc)
{
    // Free FFI function: touches no ClientFfi state, so no lock is taken and a
    // slow icon never blocks a writer (set_data_dir on the UI thread).
    auto v = tesseract_ffi::fetch_login_icon(homeserver, mxc);
    return std::vector<std::uint8_t>(v.begin(), v.end());
}
#endif

Client::QrGrantBitmap Client::begin_qr_grant()
{
    {
        MUT_FFI;
        auto started = impl_->ffi->qr_grant_start();
        if (!started.pending)
        {
            return from_ffi(started);
        }
    }
    // Waits in slices (see run_slices), so that nothing else is held up.
    return from_ffi(run_slices(
        [this]
        {
            SH_FFI;
            return impl_->ffi->qr_grant_wait_bitmap();
        }));
}

Result Client::await_qr_scanned()
{
    const auto step = run_slices(
        [this]
        {
            SH_FFI;
            return impl_->ffi->qr_grant_wait_scanned();
        });
    return {step.ok, tesseract::localize_sdk_message(std::string(step.message))};
}

Result Client::submit_qr_check_code(uint8_t code)
{
    SH_FFI;
    return from_ffi(impl_->ffi->qr_grant_submit_check_code(code));
}

Client::QrGrantAuth Client::await_qr_auth()
{
    const auto step = run_slices(
        [this]
        {
            SH_FFI;
            return impl_->ffi->qr_grant_wait_auth();
        });
    return {
        .ok = step.ok,
        .message = tesseract::localize_sdk_message(std::string(step.message)),
        .verification_uri = std::string(step.verification_uri),
    };
}

Result Client::await_qr_complete()
{
    const auto step = run_slices(
        [this]
        {
            SH_FFI;
            return impl_->ffi->qr_grant_wait_complete();
        });
    return {step.ok, tesseract::localize_sdk_message(std::string(step.message))};
}

void Client::cancel_qr_grant()
{
    SH_FFI;
    impl_->ffi->qr_grant_cancel();
}

static std::atomic<bool> g_exclude_insecure_applied{false};

void Client::set_exclude_insecure_devices(bool enabled)
{
    g_exclude_insecure_applied.store(enabled);
    tesseract_ffi::set_exclude_insecure_devices(enabled);
}

static std::atomic<bool> g_block_sends_applied{true};

void Client::set_block_sends_on_unverified_devices(bool enabled)
{
    g_block_sends_applied.store(enabled);
    tesseract_ffi::set_block_sends_on_unverified_devices(enabled);
}

bool Client::exclude_insecure_devices_applied()
{
    return g_exclude_insecure_applied.load();
}

bool Client::block_sends_on_unverified_devices_applied()
{
    return g_block_sends_applied.load();
}

bool Client::set_proxy(Settings::ProxyMode mode, const std::string& url)
{
    remember_launch_proxy_env(); // the call below edits it
    const std::uint8_t m = mode == Settings::ProxyMode::None     ? 1
                           : mode == Settings::ProxyMode::Manual ? 2
                                                                 : 0;
    return tesseract_ffi::set_proxy(m, rust::Str(url.data(), url.size()));
}

bool Client::set_proxy_live(Settings::ProxyMode mode, const std::string& url)
{
    const std::uint8_t m = mode == Settings::ProxyMode::None     ? 1
                           : mode == Settings::ProxyMode::Manual ? 2
                                                                 : 0;
    return tesseract_ffi::set_proxy_live(m, rust::Str(url.data(), url.size()));
}

bool Client::is_valid_proxy_url(const std::string& url)
{
    return tesseract_ffi::validate_proxy_url(rust::Str(url.data(), url.size()));
}

bool Client::is_valid_matrix_id(char sigil, const std::string& id)
{
    return tesseract_ffi::is_valid_matrix_id(static_cast<std::uint8_t>(sigil),
                                             rust::Str(id.data(), id.size()));
}

bool Client::is_launchable_url(std::string_view url)
{
    auto has_prefix_ci = [url](std::string_view prefix)
    {
        if (url.size() < prefix.size())
        {
            return false;
        }
        for (std::size_t i = 0; i < prefix.size(); ++i)
        {
            if (std::tolower(static_cast<unsigned char>(url[i])) != prefix[i])
            {
                return false;
            }
        }
        return true;
    };
    if (!has_prefix_ci("http://") && !has_prefix_ci("https://"))
    {
        return false;
    }
    for (unsigned char c : url)
    {
        if (c <= 0x20 || c == 0x7F || c == '"')
        {
            return false;
        }
    }
    return true;
}

Client::MediaTypeCheck Client::check_media_file(const std::string& filename,
                                                const std::string& declared_mime,
                                                const std::vector<std::uint8_t>& head)
{
    const auto r = tesseract_ffi::check_media_file(
        rust::Str(utf8_lossy(filename)), rust::Str(declared_mime.data(), declared_mime.size()),
        rust::Slice<const std::uint8_t>(head.data(), head.size()));
    MediaTypeCheck out;
    out.verdict = static_cast<MediaTypeVerdict>(r.verdict);
    out.ext = std::string(r.ext);
    out.declared_mime = std::string(r.declared_mime);
    out.sniffed_mime = std::string(r.sniffed_mime);
    out.suggested_ext = std::string(r.suggested_ext);
    out.safe_filename = std::string(r.safe_filename);
    out.renamed_filename = std::string(r.renamed_filename);
    out.effective_mime = std::string(r.effective_mime);
    return out;
}

std::string Client::sanitize_filename(const std::string& raw)
{
    if (raw.empty())
    {
        return {};
    }
    return std::string(tesseract_ffi::sanitize_filename_or_empty(rust::Str(utf8_lossy(raw))));
}

bool Client::open_in_browser(const std::string& url)
{
    if (!is_launchable_url(url))
    {
        std::fprintf(stderr, "[open_in_browser] refused a non-http(s) URL\n");
        return false;
    }
#if defined(_WIN32)
    // ShellExecuteA reads the URL in the ANSI code page, which mangles IDN and
    // other non-ASCII bytes. Convert the UTF-8 to UTF-16 for the wide API.
    const int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.c_str(),
                                         static_cast<int>(url.size()), nullptr, 0);
    if (wlen <= 0)
    {
        return false;
    }
    std::wstring wurl(static_cast<std::size_t>(wlen), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, url.c_str(), static_cast<int>(url.size()),
                        wurl.data(), wlen);
    return shell_open(wurl);
#else
    // Dispatches the launch and does not wait on the opener; see
    // detached_launch.cpp. We can only report that the launch was dispatched,
    // not its eventual exit code (which is fine: `xdg-open` returning does not
    // mean the page is up anyway).
#if defined(__APPLE__)
    const char* opener = "open";
#else
    const char* opener = "xdg-open";
#endif
    return detail::launch_detached(opener, url);
#endif
}

Client::MatrixLink Client::parse_matrix_link(const std::string& uri)
{
    auto r = tesseract_ffi::parse_matrix_link(rust::Str(utf8_lossy(uri)));
    std::vector<std::string> via;
    via.reserve(r.via.size());
    for (const auto& s : r.via)
    {
        via.emplace_back(s);
    }
    return MatrixLink{
        static_cast<MatrixLink::Kind>(r.kind),
        std::string(r.primary),
        std::string(r.event_id),
        std::move(via),
    };
}

Result Client::restore_session(const std::string& session_json)
{
    MUT_FFI;
    return from_ffi(impl_->ffi->restore_session(session_json));
}

std::string Client::export_session() const
{
    SH_FFI;
    return std::string(impl_->ffi->export_session());
}

Result Client::logout()
{
    MUT_FFI;
    return from_ffi(impl_->ffi->logout());
}

// detach() waits for callbacks that are running through a slot, and such a
// callback may call back into this Client and want the shared FFI lock. So a
// slot is only ever detached with the FFI lock released.
void Client::start_sync(IEventHandler* handler)
{
    std::shared_ptr<tesseract_ffi::HandlerSlot> retired;
    {
        MUT_FFI;
        // Retire any prior slot (e.g. a previous start_sync without an
        // intervening stop_sync) so its bridge stops dispatching, then publish
        // a fresh slot — unless it already routes to this same handler
        // (attach_event_handler + start_encryption_sync during a gated login):
        // callbacks registered then (the incoming-verification handler, an
        // in-flight verification's watchers) hold that slot's bridge and must
        // keep working after the handover.
        if (!impl_->handler_slot || !impl_->handler_slot->routes_to(handler))
        {
            retired = std::move(impl_->handler_slot);
            impl_->handler_slot = std::make_shared<tesseract_ffi::HandlerSlot>(handler);
        }
        impl_->ffi->start_sync(
            std::make_unique<tesseract_ffi::EventHandlerBridge>(impl_->handler_slot));
    }
    if (retired)
    {
        retired->detach();
    }
}

void Client::attach_event_handler(IEventHandler* handler)
{
    std::shared_ptr<tesseract_ffi::HandlerSlot> retired;
    {
        MUT_FFI;
        retired = std::move(impl_->handler_slot);
        impl_->handler_slot = std::make_shared<tesseract_ffi::HandlerSlot>(handler);
        impl_->ffi->attach_event_handler(
            std::make_unique<tesseract_ffi::EventHandlerBridge>(impl_->handler_slot));
    }
    if (retired)
    {
        retired->detach();
    }
}

void Client::start_encryption_sync()
{
    MUT_FFI;
    impl_->ffi->start_encryption_sync();
}

void Client::request_stop()
{
    // Shared, not exclusive: unlike stop_sync(), this must not queue behind
    // an in-flight send_message/subscribe_room's block_on — it's the part
    // that has to win that race so the session gets flushed and any
    // cancellable network call gives up immediately on Ctrl+C/quit, instead
    // of the whole app freezing until that call's own timeout expires.
    SH_FFI;
    impl_->ffi->request_stop();
}

void Client::stop_sync()
{
    // Sever the handler link *before* aborting the Rust tasks: a callback
    // already in flight on the sync-task thread will then observe a null
    // handler (under the slot mutex) and drop, even though tokio's abort()
    // only requests cancellation and cannot wait for that callback to finish.
    // Done without the FFI lock held (see start_sync).
    std::shared_ptr<tesseract_ffi::HandlerSlot> slot;
    {
        SH_FFI;
        slot = impl_->handler_slot;
    }
    if (slot)
    {
        slot->detach();
    }
    MUT_FFI;
    impl_->ffi->stop_sync();
}

tesseract::Result Client::clear_caches()
{
    MUT_FFI;
    return from_ffi(impl_->ffi->clear_caches());
}

tesseract::Result Client::reload_client()
{
    MUT_FFI;
    return from_ffi(impl_->ffi->reload_client());
}

std::uint32_t Client::in_flight_count() const
{
    SH_FFI;
    return impl_->ffi->in_flight_count();
}

std::vector<InviteInfo> Client::list_invites() const
{
    SH_FFI;
    return ffi_vec<InviteInfo>(impl_->ffi->list_invites());
}

void Client::accept_invite_async(std::uint64_t request_id, const std::string& room_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->accept_invite_async(request_id, room_id);
}

void Client::decline_invite_async(std::uint64_t request_id, const std::string& room_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->decline_invite_async(request_id, room_id);
}

void Client::block_invite_async(std::uint64_t request_id, const std::string& room_id,
                                const std::string& inviter_user_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->block_invite_async(request_id, room_id, inviter_user_id);
}

void Client::knock_room_async(std::uint64_t request_id, const std::string& room_id_or_alias,
                              const std::string& reason, const std::vector<std::string>& via)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    const auto vs = to_rust_strings(via);
    impl_->ffi->knock_room_async(request_id, room_id_or_alias, reason, vs);
}

std::vector<KnockedRoomInfo> Client::list_my_knocks() const
{
    SH_FFI;
    return ffi_vec<KnockedRoomInfo>(impl_->ffi->list_my_knocks());
}

std::optional<RoomInfo> Client::room_info(const std::string& room_id) const
{
    SH_FFI;
    auto v = ffi_vec<RoomInfo>(impl_->ffi->room_info_by_id(room_id));
    if (v.empty())
    {
        return std::nullopt;
    }
    return std::move(v.front());
}

Result Client::subscribe_room_knock_requests(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->subscribe_room_knock_requests(room_id));
}

void Client::unsubscribe_room_knock_requests(const std::string& room_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->unsubscribe_room_knock_requests(room_id);
}

std::vector<KnockRequestInfo> Client::list_knock_requests(const std::string& room_id) const
{
    SH_FFI;
    return ffi_vec<KnockRequestInfo>(impl_->ffi->list_knock_requests(room_id));
}

void Client::accept_knock_request_async(std::uint64_t request_id, const std::string& room_id,
                                        const std::string& user_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->accept_knock_request_async(request_id, room_id, user_id);
}

void Client::decline_knock_request_async(std::uint64_t request_id, const std::string& room_id,
                                         const std::string& user_id, const std::string& reason)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->decline_knock_request_async(request_id, room_id, user_id, reason);
}

void Client::decline_and_ban_knock_request_async(std::uint64_t request_id,
                                                 const std::string& room_id,
                                                 const std::string& user_id,
                                                 const std::string& reason)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->decline_and_ban_knock_request_async(request_id, room_id, user_id, reason);
}

Result Client::subscribe_room(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->subscribe_room(room_id));
}

void Client::unsubscribe_room(const std::string& room_id)
{
    SH_FFI;
    impl_->ffi->unsubscribe_room(room_id);
}

PaginateResult Client::paginate_back_with_status(const std::string& room_id, std::uint16_t count)
{
    SH_FFI;
    return from_ffi(impl_->ffi->paginate_back_with_status(room_id, count));
}

void Client::paginate_back_async(std::uint64_t request_id, const std::string& room_id,
                                 std::uint16_t count)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->paginate_back_async(request_id, room_id, count);
}

void Client::paginate_media_view_back_async(std::uint64_t request_id, const std::string& room_id,
                                            std::uint16_t count)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->paginate_media_view_back_async(request_id, room_id, count);
}

void Client::cancel_paginate_back(std::uint64_t request_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->cancel_paginate_back(request_id);
}

void Client::start_room_export_async(std::uint64_t request_id, const std::string& room_id,
                                     const RoomExportOptions& options)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->start_room_export_async(request_id, room_id, to_ffi(options));
}

void Client::cancel_room_export(std::uint64_t request_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->cancel_room_export(request_id);
}

void Client::stop_room_export(std::uint64_t request_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->stop_room_export(request_id);
}

RoomExportCheckpoint Client::room_export_checkpoint(const std::string& room_id)
{
    if (!impl_)
    {
        return RoomExportCheckpoint{};
    }
    SH_FFI;
    return from_ffi(impl_->ffi->room_export_checkpoint(room_id));
}

void Client::clear_room_export_checkpoint(const std::string& room_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->clear_room_export_checkpoint(room_id);
}

void Client::paginate_forward_async(std::uint64_t request_id, const std::string& room_id,
                                    std::uint16_t count)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->paginate_forward_async(request_id, room_id, count);
}

Result Client::timestamp_to_event(const std::string& room_id, uint64_t ts_ms,
                                  const std::string& dir)
{
    SH_FFI;
    if (!impl_)
    {
        return {false, "client not initialised"};
    }
    return from_ffi(impl_->ffi->timestamp_to_event(room_id, ts_ms, dir));
}

Result Client::subscribe_room_at(const std::string& room_id, const std::string& focus_event_id)
{
    SH_FFI;
    if (!impl_)
    {
        return {false, "client not initialised"};
    }
    return from_ffi(impl_->ffi->subscribe_room_at(room_id, focus_event_id));
}

Result Client::subscribe_thread(const std::string& room_id, const std::string& root_event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->subscribe_thread(room_id, root_event_id));
}

void Client::unsubscribe_thread(const std::string& room_id, const std::string& root_event_id)
{
    SH_FFI;
    impl_->ffi->unsubscribe_thread(room_id, root_event_id);
}

PaginateResult Client::paginate_thread_back(const std::string& room_id,
                                            const std::string& root_event_id, std::uint16_t count)
{
    SH_FFI;
    return from_ffi(impl_->ffi->paginate_thread_back(room_id, root_event_id, count));
}

Result Client::subscribe_room_threads(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->subscribe_room_threads(room_id));
}

void Client::unsubscribe_room_threads(const std::string& room_id)
{
    SH_FFI;
    impl_->ffi->unsubscribe_room_threads(room_id);
}

std::vector<ThreadInfo> Client::list_room_threads(const std::string& room_id)
{
    // Reads the plain (un-synchronised) self.thread_lists HashMap on the Rust
    // side, which subscribe_room_threads / unsubscribe_room_threads / drop
    // mutate under &mut self. Take ffi_mu so this read serialises with those
    // writers (no data race on the HashMap). Cheap: the underlying items()
    // call is an in-memory snapshot, not a network round-trip.
    SH_FFI;
    return ffi_vec<ThreadInfo>(impl_->ffi->list_room_threads(room_id));
}

PaginateResult Client::paginate_room_threads(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->paginate_room_threads(room_id));
}

Result Client::start_background_backfill(const std::vector<std::string>& room_ids)
{
    // Bookkeeping-only &self on the Rust side (self.backfill_task is a
    // Mutex<Option<AbortHandle>>) — SH_FFI so this never blocks a concurrent
    // UI-thread SH_FFI read (e.g. list_room_threads) behind it.
    SH_FFI;
    return from_ffi(impl_->ffi->start_background_backfill(to_rust_strings(room_ids)));
}

Result Client::start_background_backfill_all_uncached()
{
    SH_FFI;
    return from_ffi(impl_->ffi->start_background_backfill_all_uncached());
}

void Client::stop_background_backfill()
{
    SH_FFI;
    impl_->ffi->stop_background_backfill();
}

void Client::stop_visible_backfill()
{
    SH_FFI;
    impl_->ffi->stop_visible_backfill();
}

Result Client::start_bridge_status_check(const std::vector<std::string>& room_ids)
{
    SH_FFI;
    return from_ffi(impl_->ffi->start_bridge_status_check(to_rust_strings(room_ids)));
}

Result Client::start_unread_prefetch(const std::vector<std::string>& room_ids)
{
    SH_FFI;
    return from_ffi(impl_->ffi->start_unread_prefetch(to_rust_strings(room_ids)));
}

void Client::stop_unread_prefetch()
{
    SH_FFI;
    impl_->ffi->stop_unread_prefetch();
}

// Single markdown chokepoint for every outgoing text send (all four shells'
// main windows + RoomWindowBase pop-outs). When the caller did not supply an
// explicit `formatted_body`, derive it from `body` via markdown_to_html
// (returns "" when there are no markdown markers — plain text stays plain).
// An explicitly supplied non-empty formatted_body is passed through
// verbatim, preserving the future custom-HTML send paths (e.g. emoticons).
static std::string derive_formatted(const std::string& body, const std::string& formatted_body)
{
    if (!formatted_body.empty())
    {
        return formatted_body;
    }
    return markdown_to_html(body).formatted_body;
}

Result Client::send_message(const std::string& room_id, const std::string& body,
                            const std::string& formatted_body, const std::string& url_previews_json)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_message(room_id, body, derive_formatted(body, formatted_body),
                                             url_previews_json));
}

Result Client::send_emote(const std::string& room_id, const std::string& body,
                          const std::string& formatted_body)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_emote(room_id, body, derive_formatted(body, formatted_body)));
}

Result Client::send_bot_command(const std::string& room_id, const std::string& body,
                                const std::string& formatted_body,
                                const std::vector<std::string>& mentioned_user_ids,
                                const std::string& command, const std::string& arguments_json)
{
    SH_FFI;
    rust::Vec<rust::String> ids;
    ids.reserve(mentioned_user_ids.size());
    for (const auto& id : mentioned_user_ids)
    {
        ids.push_back(id);
    }
    return from_ffi(impl_->ffi->send_bot_command(
        room_id, body, derive_formatted(body, formatted_body), ids, command, arguments_json));
}

Result Client::retry_send(const std::string& room_id, const std::string& txn_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->retry_send(room_id, txn_id));
}

Result Client::abort_send(const std::string& room_id, const std::string& txn_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->abort_send(room_id, txn_id));
}

void Client::send_typing_notice(const std::string& room_id, bool typing)
{
    SH_FFI;
    impl_->ffi->send_typing_notice(room_id, typing);
}

Result Client::send_image(const std::string& room_id, const std::vector<uint8_t>& bytes,
                          const std::string& mime_type, const std::string& filename,
                          const std::string& caption, std::uint32_t width, std::uint32_t height,
                          bool is_animated, const std::string& reply_event_id,
                          const std::string& thread_root)
{
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    return from_ffi(impl_->ffi->send_image(room_id, slice, mime_type, utf8_lossy(filename), caption,
                                           width, height, is_animated, reply_event_id,
                                           thread_root));
}

Result Client::send_video(const std::string& room_id, const std::vector<uint8_t>& bytes,
                          const std::string& mime_type, const std::string& filename,
                          const std::string& caption, std::uint32_t width, std::uint32_t height,
                          const std::vector<uint8_t>& thumb_bytes, std::uint32_t thumb_width,
                          std::uint32_t thumb_height, std::uint64_t duration_ms,
                          const std::string& reply_event_id, const std::string& thread_root)
{
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    rust::Slice<const std::uint8_t> thumb_slice{thumb_bytes.data(), thumb_bytes.size()};
    return from_ffi(impl_->ffi->send_video(room_id, slice, mime_type, utf8_lossy(filename), caption,
                                           width, height, thumb_slice, thumb_width, thumb_height,
                                           duration_ms, reply_event_id, thread_root));
}

Result Client::send_audio(const std::string& room_id, const std::vector<uint8_t>& bytes,
                          const std::string& mime_type, const std::string& filename,
                          const std::string& caption, std::uint64_t duration_ms,
                          const std::string& reply_event_id, const std::string& thread_root)
{
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    return from_ffi(impl_->ffi->send_audio(room_id, slice, mime_type, utf8_lossy(filename), caption,
                                           duration_ms, reply_event_id, thread_root));
}

Result Client::send_file(const std::string& room_id, const std::vector<uint8_t>& bytes,
                         const std::string& mime_type, const std::string& filename,
                         const std::string& caption, const std::string& reply_event_id,
                         const std::string& thread_root)
{
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    return from_ffi(impl_->ffi->send_file(room_id, slice, mime_type, utf8_lossy(filename), caption,
                                          reply_event_id, thread_root));
}

void Client::send_image_async(std::uint64_t request_id, const std::string& room_id,
                              const std::vector<uint8_t>& bytes, const std::string& mime_type,
                              const std::string& filename, const std::string& caption,
                              const std::string& formatted_caption, std::uint32_t width,
                              std::uint32_t height, bool is_animated,
                              const std::string& reply_event_id, const std::string& thread_root)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    impl_->ffi->send_image_async(request_id, room_id, slice, mime_type, utf8_lossy(filename),
                                 caption, formatted_caption, width, height, is_animated,
                                 reply_event_id, thread_root);
}

void Client::send_video_async(std::uint64_t request_id, const std::string& room_id,
                              const std::vector<uint8_t>& bytes, const std::string& mime_type,
                              const std::string& filename, const std::string& caption,
                              const std::string& formatted_caption, std::uint32_t width,
                              std::uint32_t height, const std::vector<uint8_t>& thumb_bytes,
                              std::uint32_t thumb_width, std::uint32_t thumb_height,
                              std::uint64_t duration_ms, const std::string& reply_event_id,
                              const std::string& thread_root)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    rust::Slice<const std::uint8_t> thumb_slice{thumb_bytes.data(), thumb_bytes.size()};
    impl_->ffi->send_video_async(request_id, room_id, slice, mime_type, utf8_lossy(filename),
                                 caption, formatted_caption, width, height, thumb_slice,
                                 thumb_width, thumb_height, duration_ms, reply_event_id,
                                 thread_root);
}

namespace
{
rust::String gallery_item_kind_str(GalleryItemOut::Kind kind)
{
    switch (kind)
    {
    case GalleryItemOut::Kind::Image:
        return "image";
    case GalleryItemOut::Kind::Video:
        return "video";
    case GalleryItemOut::Kind::Audio:
        return "audio";
    case GalleryItemOut::Kind::File:
        return "file";
    }
    return "file";
}

rust::Vec<std::uint8_t> to_rust_vec(const std::vector<std::uint8_t>& bytes)
{
    return tesseract_ffi::copy_bytes(rust::Slice<const std::uint8_t>{bytes.data(), bytes.size()});
}
} // namespace

void Client::send_gallery_async(std::uint64_t request_id, const std::string& room_id,
                                const std::vector<GalleryItemOut>& items,
                                const std::string& caption, const std::string& formatted_caption,
                                const std::string& reply_event_id, const std::string& thread_root)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    rust::Vec<tesseract_ffi::GalleryItemOutFfi> ffi_items;
    ffi_items.reserve(items.size());
    for (const auto& item : items)
    {
        ffi_items.push_back(tesseract_ffi::GalleryItemOutFfi{
            .kind = gallery_item_kind_str(item.kind),
            .bytes = to_rust_vec(item.bytes),
            .mime_type = item.mime_type,
            .filename = utf8_lossy(item.filename),
            .width = item.width,
            .height = item.height,
            .is_animated = item.is_animated,
            .thumbnail_bytes = to_rust_vec(item.thumbnail_bytes),
            .thumb_width = item.thumb_width,
            .thumb_height = item.thumb_height,
            .duration_ms = item.duration_ms,
        });
    }
    impl_->ffi->send_gallery_async(request_id, room_id, std::move(ffi_items), caption,
                                   formatted_caption, reply_event_id, thread_root);
}

void Client::send_audio_async(std::uint64_t request_id, const std::string& room_id,
                              const std::vector<uint8_t>& bytes, const std::string& mime_type,
                              const std::string& filename, const std::string& caption,
                              const std::string& formatted_caption, std::uint64_t duration_ms,
                              const std::string& reply_event_id, const std::string& thread_root)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    impl_->ffi->send_audio_async(request_id, room_id, slice, mime_type, utf8_lossy(filename),
                                 caption, formatted_caption, duration_ms, reply_event_id,
                                 thread_root);
}

void Client::send_file_async(std::uint64_t request_id, const std::string& room_id,
                             const std::vector<uint8_t>& bytes, const std::string& mime_type,
                             const std::string& filename, const std::string& caption,
                             const std::string& formatted_caption,
                             const std::string& reply_event_id, const std::string& thread_root)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{bytes.data(), bytes.size()};
    impl_->ffi->send_file_async(request_id, room_id, slice, mime_type, utf8_lossy(filename),
                                caption, formatted_caption, reply_event_id, thread_root);
}

Result Client::send_voice(const std::string& room_id, const std::uint8_t* pcm, std::size_t pcm_size,
                          std::uint64_t duration_ms, const std::vector<std::uint16_t>& waveform,
                          const std::string& caption, const std::string& reply_event_id,
                          const std::string& thread_root)
{
    SH_FFI;
    rust::Slice<const std::uint8_t> pcm_slice{pcm, pcm_size};
    rust::Slice<const std::uint16_t> wf_slice{waveform.data(), waveform.size()};
    return from_ffi(impl_->ffi->send_voice(room_id, pcm_slice, duration_ms, wf_slice, caption,
                                           reply_event_id, thread_root));
}

void Client::send_voice_async(std::uint64_t request_id, const std::string& room_id,
                              const std::uint8_t* pcm, std::size_t pcm_size,
                              std::uint64_t duration_ms, const std::vector<std::uint16_t>& waveform,
                              const std::string& caption, const std::string& reply_event_id,
                              const std::string& thread_root)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    rust::Slice<const std::uint8_t> pcm_slice(pcm, pcm_size);
    rust::Slice<const std::uint16_t> waveform_slice(waveform.data(), waveform.size());
    impl_->ffi->send_voice_async(request_id, room_id, pcm_slice, duration_ms, waveform_slice,
                                 caption, reply_event_id, thread_root);
}

std::uint64_t Client::media_upload_limit()
{
    SH_FFI;
    return impl_->ffi->media_upload_limit();
}

Result Client::send_read_receipt(const std::string& room_id, const std::string& event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_read_receipt(room_id, event_id));
}

Result Client::mark_room_as_read(const std::string& room_id, bool include_fully_read)
{
    SH_FFI;
    return from_ffi(impl_->ffi->mark_room_as_read(room_id, include_fully_read));
}

Result Client::set_fully_read_marker(const std::string& room_id, const std::string& event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_fully_read_marker(room_id, event_id));
}

FullyReadMarker Client::fully_read_marker(const std::string& room_id)
{
    SH_FFI;
    auto m = impl_->ffi->fully_read_marker(room_id);
    return FullyReadMarker{std::string(m.event_id), m.ts_ms};
}

std::uint64_t Client::last_content_event_ts(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->last_content_event_ts(room_id);
}

Result Client::send_thread_read_receipt(const std::string& room_id,
                                        const std::string& thread_root_id,
                                        const std::string& event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_thread_read_receipt(room_id, thread_root_id, event_id));
}

std::string Client::thread_root_for_event(const std::string& room_id, const std::string& event_id)
{
    SH_FFI;
    return std::string(impl_->ffi->thread_root_for_event(room_id, event_id));
}

bool Client::thread_subscriptions_enabled()
{
    SH_FFI;
    return impl_->ffi->thread_subscriptions_enabled();
}

bool Client::is_thread_followed(const std::string& room_id, const std::string& thread_root_id)
{
    SH_FFI;
    return impl_->ffi->is_thread_followed(room_id, thread_root_id);
}

Result Client::set_thread_followed(const std::string& room_id, const std::string& thread_root_id,
                                   bool follow)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_thread_followed(room_id, thread_root_id, follow));
}

Result Client::mark_all_threads_read(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->mark_all_threads_read(room_id));
}

Result Client::send_reaction(const std::string& room_id, const std::string& event_id,
                             const std::string& key)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_reaction(room_id, event_id, key));
}

Result Client::send_reaction_custom(const std::string& room_id, const std::string& event_id,
                                    const std::string& key, const std::string& shortcode)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_reaction_custom(room_id, event_id, key, shortcode));
}

Result Client::redact_event(const std::string& room_id, const std::string& event_id,
                            const std::string& reason)
{
    SH_FFI;
    return from_ffi(impl_->ffi->redact_event(room_id, event_id, reason));
}

Result Client::report_event(const std::string& room_id, const std::string& event_id,
                            const std::string& reason)
{
    SH_FFI;
    return from_ffi(impl_->ffi->report_event(room_id, event_id, reason));
}

Result Client::send_reply(const std::string& room_id, const std::string& event_id,
                          const std::string& body, const std::string& formatted_body,
                          const std::string& url_previews_json)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_reply(
        room_id, event_id, body, derive_formatted(body, formatted_body), url_previews_json));
}

Result Client::send_thread_message(const std::string& room_id, const std::string& thread_root,
                                   const std::string& body, const std::string& formatted_body,
                                   const std::string& url_previews_json)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_thread_message(
        room_id, thread_root, body, derive_formatted(body, formatted_body), url_previews_json));
}

Result Client::send_thread_reply(const std::string& room_id, const std::string& thread_root,
                                 const std::string& in_reply_to_event_id, const std::string& body,
                                 const std::string& formatted_body,
                                 const std::string& url_previews_json)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_thread_reply(room_id, thread_root, in_reply_to_event_id, body,
                                                  derive_formatted(body, formatted_body),
                                                  url_previews_json));
}

Result Client::fetch_reply_details(const std::string& room_id, const std::string& event_id,
                                   const std::string& thread_root)
{
    SH_FFI;
    return from_ffi(impl_->ffi->fetch_reply_details(room_id, thread_root, event_id));
}

MapsLinkClassification Client::resolve_maps_shortlink(const std::string& url,
                                                      std::uint64_t timeout_ms)
{
    SH_FFI;
    auto r = impl_->ffi->resolve_maps_shortlink(url, timeout_ms);
    MapsLinkClassification out;
    out.matched = r.matched;
    out.needs_resolve = r.needs_resolve;
    out.lat = r.lat;
    out.lon = r.lon;
    out.shortlink_url = std::string(r.shortlink_url);
    return out;
}

Result Client::send_location(const std::string& room_id, double lat, double lon,
                             const std::string& body)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_location(room_id, lat, lon, body));
}

Result Client::send_poll(const std::string& room_id, const std::string& question,
                         const std::vector<std::string>& answers, std::uint32_t max_selections,
                         bool disclosed)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_poll(room_id, question, to_rust_strings(answers),
                                          max_selections, disclosed));
}

Result Client::send_poll_response(const std::string& room_id, const std::string& poll_event_id,
                                  const std::vector<std::string>& answer_ids)
{
    SH_FFI;
    return from_ffi(
        impl_->ffi->send_poll_response(room_id, poll_event_id, to_rust_strings(answer_ids)));
}

Result Client::end_poll(const std::string& room_id, const std::string& poll_event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->end_poll(room_id, poll_event_id));
}

Result Client::send_edit(const std::string& room_id, const std::string& event_id,
                         const std::string& new_body, const std::string& formatted_body,
                         const std::string& url_previews_json)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_edit(room_id, event_id, new_body,
                                          derive_formatted(new_body, formatted_body),
                                          url_previews_json));
}

Result Client::send_caption_edit(const std::string& room_id, const std::string& event_id,
                                 const std::string& new_caption,
                                 const std::string& formatted_caption)
{
    SH_FFI;
    return from_ffi(
        impl_->ffi->send_caption_edit(room_id, event_id, new_caption, formatted_caption));
}

void Client::forward_event(std::uint64_t request_id, const std::string& source_room_id,
                           const std::string& event_id, const std::string& target_room_id)
{
    SH_FFI;
    impl_->ffi->forward_event(request_id, source_room_id, event_id, target_room_id);
}

std::string Client::get_event_source(const std::string& room_id, const std::string& event_id)
{
    SH_FFI;
    return std::string(impl_->ffi->get_event_source(room_id, event_id));
}

std::string Client::load_prefs_json()
{
    SH_FFI;
    return std::string(impl_->ffi->load_prefs());
}

void Client::save_prefs_json(const std::string& json)
{
    SH_FFI;
    impl_->ffi->save_prefs(json);
}

Result Client::save_prefs_json_blocking(const std::string& json)
{
    SH_FFI;
    return from_ffi(impl_->ffi->save_prefs_blocking(json));
}

void Client::save_media_preview_config(MediaPreviewConfig::Mode media_previews, bool invite_avatars)
{
    SH_FFI;
    impl_->ffi->set_media_preview_config(static_cast<std::uint8_t>(media_previews), invite_avatars);
}

Result Client::save_room_media_preview_override(const std::string& room_id, bool has_override,
                                                MediaPreviewConfig::Mode media_previews)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_media_preview_override(
        room_id, has_override, static_cast<std::uint8_t>(media_previews)));
}

std::vector<std::string> Client::recent_emoji_top(std::uint32_t n)
{
    SH_FFI;
    // cxx returns rust::Vec<rust::String>; copy each into std::string so
    // callers don't have to know about the cxx types.
    auto raw = impl_->ffi->recent_emoji_top(n);
    std::vector<std::string> out;
    out.reserve(raw.size());
    for (const auto& s : raw)
    {
        out.emplace_back(std::string(s));
    }
    return out;
}

void Client::recent_emoji_bump(const std::string& glyph)
{
    SH_FFI;
    impl_->ffi->recent_emoji_bump(glyph);
}

std::string Client::get_user_id() const
{
    SH_FFI;
    return std::string(impl_->ffi->user_id());
}

std::string Client::get_display_name() const
{
    SH_FFI;
    return std::string(impl_->ffi->current_user_display_name());
}

std::string Client::get_avatar_url() const
{
    SH_FFI;
    return std::string(impl_->ffi->current_user_avatar_url());
}

Result Client::set_display_name(const std::string& name)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_display_name(name));
}

Result Client::upload_avatar(const std::vector<uint8_t>& bytes, const std::string& mime_type)
{
    SH_FFI;
    auto slice = rust::Slice<const uint8_t>{bytes.data(), bytes.size()};
    return from_ffi(impl_->ffi->upload_avatar(slice, mime_type));
}

Result Client::upload_media(const std::vector<uint8_t>& bytes, const std::string& mime_type)
{
    SH_FFI;
    auto slice = rust::Slice<const uint8_t>{bytes.data(), bytes.size()};
    return from_ffi(impl_->ffi->upload_media(slice, mime_type));
}

Result Client::remove_avatar()
{
    SH_FFI;
    return from_ffi(impl_->ffi->remove_avatar());
}

std::string Client::get_device_id() const
{
    SH_FFI;
    return std::string(impl_->ffi->device_id());
}

std::vector<Client::Device> Client::list_devices() const
{
    SH_FFI;
    auto ffi_devices = impl_->ffi->list_devices();
    std::vector<Device> out;
    out.reserve(ffi_devices.size());
    for (const auto& d : ffi_devices)
    {
        Device dev;
        dev.id = std::string(d.device_id);
        dev.display_name = std::string(d.display_name);
        dev.last_seen_ip = std::string(d.last_seen_ip);
        dev.last_seen_ts = d.last_seen_ts;
        dev.verification = (d.verification_state == 2)   ? DeviceVerification::Verified
                           : (d.verification_state == 1) ? DeviceVerification::Unverified
                                                         : DeviceVerification::Unknown;
        dev.is_current = d.is_current;
        out.push_back(std::move(dev));
    }
    return out;
}

Result Client::set_device_display_name(const std::string& device_id, const std::string& name)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_device_display_name(device_id, name));
}

Client::DeleteDeviceBegin Client::begin_delete_device(const std::string& device_id)
{
    SH_FFI;
    auto r = impl_->ffi->begin_delete_device(device_id);
    DeleteDeviceBegin out;
    out.ok = r.ok;
    out.message = tesseract::localize_sdk_message(std::string(r.message));
    out.needs_uia = r.needs_uia;
    out.fallback_url = std::string(r.fallback_url);
    out.session = std::string(r.session);
    out.needs_password = r.needs_password;
    return out;
}

Result Client::complete_delete_device_with_password(const std::string& device_id,
                                                    const std::string& session,
                                                    const std::string& password)
{
    SH_FFI;
    return from_ffi(impl_->ffi->complete_delete_device_with_password(device_id, session, password));
}

Result Client::complete_delete_device(const std::string& device_id, const std::string& session)
{
    SH_FFI;
    return from_ffi(impl_->ffi->complete_delete_device(device_id, session));
}

Result Client::set_presence(PresenceState state)
{
    SH_FFI;
    // Map the C++ enum (Online=0, Unavailable=1, Offline=2) to the 1/2/3 wire
    // encoding the Rust FFI accepts (matches event_handler_bridge's inverse).
    std::uint8_t byte = 3;
    switch (state)
    {
    case PresenceState::Online:
        byte = 1;
        break;
    case PresenceState::Unavailable:
        byte = 2;
        break;
    case PresenceState::Offline:
        byte = 3;
        break;
    }
    return from_ffi(impl_->ffi->set_presence(byte));
}

void Client::set_presence_async(PresenceState state)
{
    SH_FFI;
    std::uint8_t byte = 3;
    switch (state)
    {
    case PresenceState::Online:
        byte = 1;
        break;
    case PresenceState::Unavailable:
        byte = 2;
        break;
    case PresenceState::Offline:
        byte = 3;
        break;
    }
    impl_->ffi->set_presence_async(byte);
}

std::vector<uint8_t> Client::fetch_source_bytes(const std::string& source)
{
    SH_FFI;
    auto v = impl_->ffi->fetch_source_bytes(source);
    return std::vector<uint8_t>(v.begin(), v.end());
}

void Client::fetch_source_bytes_async(std::uint64_t request_id, const std::string& source_json,
                                      std::uint64_t group_id)
{
    SH_FFI;
    impl_->ffi->fetch_source_bytes_async(request_id, group_id, source_json);
}

std::vector<uint8_t> Client::fetch_source_prefix_bytes(const std::string& source,
                                                       std::uint64_t max_bytes)
{
    SH_FFI;
    auto v = impl_->ffi->fetch_source_prefix_bytes(source, max_bytes);
    return std::vector<uint8_t>(v.begin(), v.end());
}

void Client::fetch_source_prefix_async(std::uint64_t request_id, const std::string& source_json,
                                       std::uint64_t max_bytes)
{
    SH_FFI;
    impl_->ffi->fetch_source_prefix_async(request_id, source_json, max_bytes);
}

void Client::fetch_source_stream_async(std::uint64_t request_id, const std::string& source_json,
                                       std::uint64_t group_id)
{
    SH_FFI;
    impl_->ffi->fetch_source_stream_async(request_id, group_id, source_json);
}

std::uint8_t Client::classify_media_container(const std::vector<std::uint8_t>& prefix)
{
    SH_FFI;
    rust::Slice<const std::uint8_t> slice{prefix.data(), prefix.size()};
    return impl_->ffi->classify_media_container(slice);
}

// ---------------------------------------------------------------------------
// Async media downloads (dispatch returns immediately; the actual download
// runs on a Rust worker pool). The dispatch call reaches `&ClientFfi`, so it
// takes the shared lock (SH_FFI) and never blocks concurrent readers.
// ---------------------------------------------------------------------------

void Client::fetch_media_async(std::uint64_t request_id, std::uint64_t group_id, MediaReqKind kind,
                               const std::string& source, std::uint32_t w, std::uint32_t h,
                               bool animated, MediaPriority priority)
{
    SH_FFI;
    impl_->ffi->fetch_media_async(request_id, group_id, static_cast<std::uint8_t>(priority),
                                  static_cast<std::uint8_t>(kind), source, w, h, animated);
}

void Client::prioritize_media(std::uint64_t group_id, const std::vector<std::uint64_t>& request_ids)
{
    if (request_ids.empty())
    {
        return;
    }
    SH_FFI;
    rust::Slice<const std::uint64_t> ids{request_ids.data(), request_ids.size()};
    impl_->ffi->prioritize_media(group_id, ids);
}

void Client::cancel_media_group(std::uint64_t group_id)
{
    SH_FFI;
    impl_->ffi->cancel_media_group(group_id);
}

void Client::cancel_space_summaries(const std::string& space_id)
{
    SH_FFI;
    impl_->ffi->cancel_space_summaries(space_id);
}

void Client::get_url_preview_async(std::uint64_t request_id, std::uint64_t group_id,
                                   const std::string& url)
{
    SH_FFI;
    impl_->ffi->get_url_preview_async(request_id, group_id, url);
}

void Client::fetch_url_async(std::uint64_t request_id, std::uint64_t group_id,
                             const std::string& url)
{
    SH_FFI;
    impl_->ffi->fetch_url_async(request_id, group_id, url);
}

Client::UpdateResult Client::check_for_update(const std::string& repo,
                                              const std::string& current_version)
{
    SH_FFI;
    auto r = impl_->ffi->check_for_update(repo, current_version);
    return {r.has_update, std::string(r.version), std::string(r.url)};
}

#ifdef TESSERACT_SERVER_BROWSER_ENABLED
Client::ServerList Client::load_server_list()
{
    SH_FFI;
    auto r = impl_->ffi->load_server_list(tesseract::cache_dir().string());
    ServerList out;
    out.ok = r.ok;
    out.from_cache = r.from_cache;
    out.source_name = std::string(r.source_name);
    out.source_url = std::string(r.source_url);
    out.entries.reserve(r.entries.size());
    for (const auto& e : r.entries)
    {
        ServerListEntry s;
        s.name = std::string(e.name);
        s.client_domain = std::string(e.client_domain);
        s.homepage = std::string(e.homepage);
        s.description = std::string(e.description);
        s.jurisdiction = std::string(e.jurisdiction);
        for (const auto& l : e.languages)
        {
            s.languages.emplace_back(std::string(l));
        }
        s.software = std::string(e.software);
        s.reg_method = std::string(e.reg_method);
        s.reg_link = std::string(e.reg_link);
        s.rules = std::string(e.rules);
        s.privacy = std::string(e.privacy);
        s.longstanding = e.longstanding;
        s.online = e.online;
        s.is_public = e.is_public;
        out.entries.push_back(std::move(s));
    }
    return out;
}

std::vector<std::uint8_t> Client::fetch_server_icon(const std::string& homepage)
{
    SH_FFI;
    auto r = impl_->ffi->fetch_server_icon(homepage);
    return std::vector<std::uint8_t>(r.begin(), r.end());
}
#endif // TESSERACT_SERVER_BROWSER_ENABLED

Client::UpdateResult Client::check_for_aur_update(const std::string& pkgname,
                                                  const std::string& current_version)
{
    SH_FFI;
    auto r = impl_->ffi->check_for_aur_update(pkgname, current_version);
    return {r.has_update, std::string(r.version), std::string(r.url)};
}

void Client::gif_search(std::uint64_t request_id, const std::string& query,
                        const std::string& api_key, const std::string& client_key,
                        std::uint32_t limit)
{
    SH_FFI;
    impl_->ffi->gif_search_async(request_id, query, api_key, client_key, limit);
}

void Client::set_search_indexing_enabled(bool enabled)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->set_search_indexing_enabled(enabled);
}

void Client::search_messages(std::uint64_t request_id, const std::string& query,
                             const std::string& room_id, const std::string& thread_root_id,
                             std::uint32_t limit)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->search_messages_async(request_id, query, room_id, thread_root_id, limit);
}

SearchIndexStats Client::search_index_stats() const
{
    if (!impl_)
    {
        return {};
    }
    SH_FFI;
    return from_ffi(impl_->ffi->search_index_stats());
}

void Client::search_room_directory(std::uint64_t request_id, const std::string& filter,
                                   const std::string& server)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->room_directory_search_start_async(request_id, filter, server);
}

void Client::room_directory_next_page(std::uint64_t request_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->room_directory_next_page_async(request_id);
}

void Client::cancel_room_directory_search(std::uint64_t request_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->cancel_room_directory_search(request_id);
}

void Client::load_room_media_page(std::uint64_t request_id, const std::string& room_id,
                                  std::uint64_t before_ts_ms, const std::string& before_event_id,
                                  std::uint32_t limit)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->load_room_media_page_async(request_id, room_id, before_ts_ms, before_event_id,
                                           limit);
}

std::uint64_t Client::room_media_count(const std::string& room_id) const
{
    if (!impl_)
    {
        return 0;
    }
    SH_FFI;
    return impl_->ffi->room_media_count(room_id);
}

std::uint64_t Client::search_index_size_bytes() const
{
    if (!impl_)
    {
        return 0;
    }
    SH_FFI;
    return impl_->ffi->search_index_size_bytes();
}

std::vector<ActivityEntry> Client::activity_snapshot() const
{
    if (!impl_)
    {
        return {};
    }
    SH_FFI;
    auto ffi_vec = impl_->ffi->activity_snapshot();
    std::vector<ActivityEntry> out;
    out.reserve(ffi_vec.size());
    for (const auto& e : ffi_vec)
    {
        out.push_back(from_ffi(e));
    }
    return out;
}

std::vector<MediaBackoffEntry> Client::load_media_backoff() const
{
    if (!impl_)
    {
        return {};
    }
    SH_FFI;
    auto ffi_vec = impl_->ffi->load_media_backoff();
    std::vector<MediaBackoffEntry> out;
    out.reserve(ffi_vec.size());
    for (const auto& e : ffi_vec)
    {
        out.push_back(from_ffi(e));
    }
    return out;
}

void Client::note_media_backoff_failed(const std::string& url, std::uint32_t attempts,
                                       std::int64_t deadline_secs)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->note_media_backoff_failed(url, attempts, deadline_secs);
}

void Client::note_media_backoff_ok(const std::string& url)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->note_media_backoff_ok(url);
}

void Client::clear_media_backoff_db()
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->clear_media_backoff_db();
}

std::vector<RoomSummaryBackoffEntry> Client::load_room_summary_backoff() const
{
    if (!impl_)
    {
        return {};
    }
    SH_FFI;
    auto ffi_vec = impl_->ffi->load_room_summary_backoff();
    std::vector<RoomSummaryBackoffEntry> out;
    out.reserve(ffi_vec.size());
    for (const auto& e : ffi_vec)
    {
        out.push_back(from_ffi(e));
    }
    return out;
}

void Client::note_room_summary_backoff_failed(const std::string& room_id, std::uint32_t attempts,
                                              std::int64_t deadline_secs)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->note_room_summary_backoff_failed(room_id, attempts, deadline_secs);
}

void Client::note_room_summary_backoff_ok(const std::string& room_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->note_room_summary_backoff_ok(room_id);
}

Result Client::send_gif_video(const std::string& room_id, const std::vector<uint8_t>& mp4_bytes,
                              const std::string& mime_type, const std::string& body,
                              std::uint32_t width, std::uint32_t height, std::uint64_t duration_ms,
                              const std::vector<uint8_t>& thumb_bytes,
                              const std::string& thumb_mime, std::uint32_t thumb_width,
                              std::uint32_t thumb_height, const std::string& reply_event_id,
                              const std::string& thread_root)
{
    SH_FFI;
    rust::Slice<const std::uint8_t> mp4{mp4_bytes.data(), mp4_bytes.size()};
    rust::Slice<const std::uint8_t> thumb{thumb_bytes.data(), thumb_bytes.size()};
    return from_ffi(impl_->ffi->send_gif_video(room_id, mp4, mime_type, body, width, height,
                                               duration_ms, thumb, thumb_mime, thumb_width,
                                               thumb_height, reply_event_id, thread_root));
}

void Client::send_gif_from_urls_async(std::uint64_t request_id, const std::string& room_id,
                                      const std::string& image_url, const std::string& image_mime,
                                      const std::string& body, std::uint32_t width,
                                      std::uint32_t height, const std::string& preview_url,
                                      std::uint32_t preview_w, std::uint32_t preview_h,
                                      const std::string& reply_event_id,
                                      const std::string& thread_root)
{
    SH_FFI;
    impl_->ffi->send_gif_from_urls_async(request_id, room_id, image_url, image_mime, body, width,
                                         height, preview_url, preview_w, preview_h, reply_event_id,
                                         thread_root);
}

// ---------------------------------------------------------------------------
// URL preview
// ---------------------------------------------------------------------------

namespace
{

// Parse `json` into an nlohmann object, returning an empty object on any parse
// error or when the top level is not an object. Callers then read fields with
// the typed accessors below, which all degrade to their defaults on a missing
// or wrong-typed key — so a malformed blob yields the same all-defaults result
// the previous hand-rolled scanners produced. nlohmann handles UTF-8 escapes
// and UTF-16 surrogate pairs internally, so the bespoke decoder is gone.
nlohmann::json parse_json_obj(const std::string& json)
{
    try
    {
        auto j = nlohmann::json::parse(json);
        if (j.is_object())
        {
            return j;
        }
    }
    catch (const nlohmann::json::exception&)
    {
        // Unparseable: fall through to the empty object below.
    }
    return nlohmann::json::object();
}

// String field, or "" if absent/non-string.
std::string js_str(const nlohmann::json& j, const char* key)
{
    auto it = j.find(key);
    if (it != j.end() && it->is_string())
    {
        return it->get<std::string>();
    }
    return {};
}

// Unsigned field saturated to 32 bits. Accepts either a JSON number or a
// numeric string (some OpenGraph servers quote og:image:width); a negative or
// out-of-range value saturates at 0xFFFFFFFF, mirroring the old digit scanner.
uint32_t js_uint(const nlohmann::json& j, const char* key)
{
    auto it = j.find(key);
    if (it == j.end())
    {
        return 0;
    }
    uint64_t v = 0;
    if (it->is_number_unsigned())
    {
        v = it->get<uint64_t>();
    }
    else if (it->is_number_integer())
    {
        auto s = it->get<int64_t>();
        v = s < 0 ? 0 : static_cast<uint64_t>(s);
    }
    else if (it->is_number_float())
    {
        double d = it->get<double>();
        v = d < 0 ? 0 : static_cast<uint64_t>(d);
    }
    else if (it->is_string())
    {
        for (char c : it->get_ref<const std::string&>())
        {
            if (c < '0' || c > '9')
            {
                break;
            }
            v = v * 10 + static_cast<uint64_t>(c - '0');
            if (v >= 0xFFFFFFFFull)
            {
                return 0xFFFFFFFFu;
            }
        }
    }
    else
    {
        return 0;
    }
    return v >= 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<uint32_t>(v);
}

// Array field of {language, summary, grammatical_gender} objects, or an
// empty vector if absent/malformed. Entries missing "summary" are skipped.
std::vector<PronounEntry> js_pronoun_entries(const nlohmann::json& j, const char* key)
{
    std::vector<PronounEntry> entries;
    auto it = j.find(key);
    if (it == j.end() || !it->is_array())
    {
        return entries;
    }
    for (const auto& o : *it)
    {
        if (!o.is_object())
        {
            continue;
        }
        PronounEntry e;
        e.summary = js_str(o, "summary");
        if (e.summary.empty())
        {
            continue;
        }
        e.language = js_str(o, "language");
        e.grammatical_gender = js_str(o, "grammatical_gender");
        entries.push_back(std::move(e));
    }
    return entries;
}

// Bool field, or `default_val` if absent/non-bool.
bool js_bool(const nlohmann::json& j, const char* key, bool default_val)
{
    auto it = j.find(key);
    if (it != j.end() && it->is_boolean())
    {
        return it->get<bool>();
    }
    return default_val;
}

} // namespace

// ---------------------------------------------------------------------------
// MSC3266 room summary / join
// ---------------------------------------------------------------------------

static RoomSummary parse_room_summary_json(const std::string& json)
{
    if (json.empty())
    {
        return {};
    }
    nlohmann::json j = parse_json_obj(json);
    RoomSummary s;
    s.room_id = js_str(j, "room_id");
    s.canonical_alias = js_str(j, "canonical_alias");
    s.name = js_str(j, "name");
    s.topic = js_str(j, "topic");
    s.avatar_url = js_str(j, "avatar_url");
    s.num_joined_members = js_uint(j, "num_joined_members");
    s.join_rule = js_str(j, "join_rule");
    s.world_readable = js_bool(j, "world_readable", false);
    s.guest_can_join = js_bool(j, "guest_can_join", false);
    s.encryption = js_str(j, "encryption");
    s.is_space = js_bool(j, "is_space", false);
    s.is_call_room = js_bool(j, "is_call_room", false);
    s.membership = js_str(j, "membership");
    return s;
}

RoomSummary Client::get_room_summary(const std::string& room_id_or_alias,
                                     const std::vector<std::string>& via)
{
    SH_FFI;
    const auto vs = to_rust_strings(via);
    return parse_room_summary_json(std::string(impl_->ffi->get_room_summary(room_id_or_alias, vs)));
}

std::optional<tesseract::RoomSummary> Client::get_space_child_summary(const std::string& space_id,
                                                                      const std::string& room_id)
{
    SH_FFI;
    const std::string json = std::string(impl_->ffi->get_space_child_summary(space_id, room_id));
    if (json.empty())
    {
        return std::nullopt;
    }
    try
    {
        return parse_room_summary_json(json);
    }
    catch (...)
    {
        return std::nullopt;
    }
}

void Client::get_space_child_summary_async(std::uint64_t request_id, const std::string& space_id,
                                           const std::string& room_id)
{
    SH_FFI;
    impl_->ffi->get_space_child_summary_async(request_id, space_id, room_id);
}

void Client::get_server_info_async(std::uint64_t request_id)
{
    SH_FFI;
    impl_->ffi->get_server_info_async(request_id);
}

void Client::media_preview_config_async(std::uint64_t request_id)
{
    SH_FFI;
    impl_->ffi->media_preview_config_async(request_id);
}

void Client::room_media_preview_override_async(std::uint64_t request_id, const std::string& room_id)
{
    SH_FFI;
    impl_->ffi->room_media_preview_override_async(request_id, room_id);
}

void Client::fetch_room_security_state_async(std::uint64_t request_id, const std::string& room_id)
{
    SH_FFI;
    impl_->ffi->fetch_room_security_state_async(request_id, room_id);
}

std::optional<tesseract::RoomSummary>
Client::get_cached_room_summary(const std::string& room_id) const
{
    if (!impl_)
    {
        return std::nullopt;
    }
    SH_FFI;
    const std::string json = std::string(impl_->ffi->get_cached_room_summary(room_id));
    if (json.empty())
    {
        return std::nullopt;
    }
    try
    {
        return parse_room_summary_json(json);
    }
    catch (...)
    {
        return std::nullopt;
    }
}

std::string Client::join_room(const std::string& room_id_or_alias,
                              const std::vector<std::string>& via)
{
    SH_FFI;
    const auto vs = to_rust_strings(via);
    return std::string(impl_->ffi->join_room(room_id_or_alias, vs));
}

void Client::join_room_async(std::uint64_t request_id, const std::string& room_id_or_alias,
                             const std::vector<std::string>& via)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    const auto vs = to_rust_strings(via);
    impl_->ffi->join_room_async(request_id, room_id_or_alias, vs);
}

std::string Client::create_room(const RoomCreateOptions& options)
{
    SH_FFI;
    return std::string(impl_->ffi->create_room(to_ffi(options)));
}

void Client::create_room_async(std::uint64_t request_id, const RoomCreateOptions& options)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->create_room_async(request_id, to_ffi(options));
}

Result Client::leave_room(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->leave_room(room_id));
}

void Client::leave_room_async(std::uint64_t request_id, const std::string& room_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->leave_room_async(request_id, room_id);
}

void Client::invite_user_async(std::uint64_t request_id, const std::string& room_id,
                               const std::string& user_id, const std::string& reason)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->invite_user_async(request_id, room_id, user_id, reason);
}

void Client::kick_user_async(std::uint64_t request_id, const std::string& room_id,
                             const std::string& user_id, const std::string& reason)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->kick_user_async(request_id, room_id, user_id, reason);
}

void Client::ban_user_async(std::uint64_t request_id, const std::string& room_id,
                            const std::string& user_id, const std::string& reason)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->ban_user_async(request_id, room_id, user_id, reason);
}

void Client::unban_user_async(std::uint64_t request_id, const std::string& room_id,
                              const std::string& user_id, const std::string& reason)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->unban_user_async(request_id, room_id, user_id, reason);
}

void Client::set_user_power_level_async(std::uint64_t request_id, const std::string& room_id,
                                        const std::string& user_id, std::int64_t level)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->set_user_power_level_async(request_id, room_id, user_id, level);
}

std::vector<RoomMember> Client::get_room_members(const std::string& room_id)
{
    SH_FFI;
    auto raw = impl_->ffi->get_room_members(room_id);
    std::vector<RoomMember> out;
    out.reserve(raw.size());
    for (const auto& m : raw)
    {
        out.push_back({std::string(m.user_id), std::string(m.display_name),
                       std::string(m.avatar_url), m.power_level, m.is_service_member});
    }
    return out;
}

uint64_t Client::room_joined_member_count(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->room_joined_member_count(room_id);
}

BannedMemberList Client::get_banned_members(const std::string& room_id)
{
    SH_FFI;
    auto raw = impl_->ffi->get_banned_members(room_id);
    BannedMemberList out;
    out.complete = raw.complete;
    out.members.reserve(raw.members.size());
    for (const auto& m : raw.members)
    {
        out.members.push_back({std::string(m.user_id), std::string(m.display_name),
                               std::string(m.avatar_url), std::string(m.reason),
                               std::string(m.banned_by), m.can_unban});
    }
    return out;
}

Result Client::set_room_topic(const std::string& room_id, const std::string& topic)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_topic(room_id, topic));
}

Result Client::set_user_room_display_name(const std::string& room_id, const std::string& name)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_user_room_display_name(room_id, name));
}

Result Client::set_user_room_avatar(const std::string& room_id, const std::string& mxc_uri)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_user_room_avatar(room_id, mxc_uri));
}

Result Client::set_user_room_avatar_from_url(const std::string& room_id, const std::string& url)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_user_room_avatar_from_url(room_id, url));
}

Result Client::reset_user_room_avatar(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->reset_user_room_avatar(room_id));
}

std::string Client::own_room_avatar(const std::string& room_id)
{
    SH_FFI;
    return std::string(impl_->ffi->own_room_avatar(room_id));
}

Result Client::set_room_display_name(const std::string& room_id, const std::string& name)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_display_name(room_id, name));
}

Result Client::set_room_avatar(const std::string& room_id, const std::string& mxc_uri)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_avatar(room_id, mxc_uri));
}

Result Client::set_room_encryption(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_encryption(room_id));
}

Result Client::set_room_join_rule(const std::string& room_id, const std::string& join_rule)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_join_rule(room_id, join_rule));
}

Result Client::set_room_guest_access(const std::string& room_id, bool allow)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_guest_access(room_id, allow));
}

Result Client::set_room_history_visibility(const std::string& room_id,
                                           const std::string& visibility)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_history_visibility(room_id, visibility));
}

Result Client::pin_event(const std::string& room_id, const std::string& event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->pin_event(room_id, event_id));
}

Result Client::unpin_event(const std::string& room_id, const std::string& event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->unpin_event(room_id, event_id));
}

bool Client::can_pin_in_room(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_pin_in_room(room_id);
}

bool Client::can_redact_in_room(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_redact_in_room(room_id);
}

bool Client::can_join_call_in_room(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_join_call_in_room(room_id);
}

void Client::decline_call_invite_async(const std::string& room_id,
                                       const std::string& invite_event_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->rtc_decline_invite_async(room_id, invite_event_id);
}

bool Client::can_start_call_in_room(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_start_call_in_room(room_id);
}

bool Client::can_set_room_name(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_name(room_id);
}

bool Client::can_set_room_topic(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_topic(room_id);
}

bool Client::can_set_room_avatar(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_avatar(room_id);
}

bool Client::can_set_room_encryption(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_encryption(room_id);
}

bool Client::can_set_room_join_rules(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_join_rules(room_id);
}

bool Client::can_set_room_guest_access(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_guest_access(room_id);
}

bool Client::can_set_room_history_visibility(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_history_visibility(room_id);
}

bool Client::can_invite_users(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_invite_users(room_id);
}

bool Client::can_kick_users(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_kick_users(room_id);
}

bool Client::can_ban_users(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_ban_users(room_id);
}

bool Client::can_kick_user(const std::string& room_id, const std::string& target_user_id)
{
    SH_FFI;
    return impl_->ffi->can_kick_user(room_id, target_user_id);
}

bool Client::can_ban_user(const std::string& room_id, const std::string& target_user_id)
{
    SH_FFI;
    return impl_->ffi->can_ban_user(room_id, target_user_id);
}

bool Client::can_change_user_power_level(const std::string& room_id,
                                         const std::string& target_user_id)
{
    SH_FFI;
    return impl_->ffi->can_change_user_power_level(room_id, target_user_id);
}

bool Client::can_set_room_power_levels(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_power_levels(room_id);
}

bool Client::can_set_room_image_packs(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_image_packs(room_id);
}

bool Client::can_set_room_world(const std::string& room_id)
{
    SH_FFI;
    return impl_->ffi->can_set_room_world(room_id);
}

namespace
{
std::optional<RoomWorld> room_world_from_ffi(const tesseract_ffi::RoomWorldFfi& w)
{
    if (!w.present)
    {
        return std::nullopt;
    }
    return RoomWorld{std::string(w.name),
                     std::string(w.hash),
                     std::string(w.url),
                     std::string(w.sender),
                     w.size,
                     w.format};
}
} // namespace

namespace
{
RoomWorldRead read_from_ffi(const tesseract_ffi::RoomWorldFfi& w)
{
    RoomWorldRead r;
    if (w.present)
    {
        r.kind = RoomWorldRead::Kind::World;
        r.world = *room_world_from_ffi(w);
    }
    else if (!w.error.empty())
    {
        r.kind = RoomWorldRead::Kind::Error;
        r.error = std::string(w.error);
        r.format = w.format;
    }
    return r;
}
} // namespace

RoomWorldRead parse_room_world_read(const std::string& content_json, const std::string& sender)
{
    return read_from_ffi(tesseract_ffi::world_event_parse(content_json, sender));
}

WorldBundleExtract extract_world_bundle(const std::vector<std::uint8_t>& bytes,
                                        const std::string& dest)
{
    rust::Slice<const uint8_t> slice(bytes.data(), bytes.size());
    auto r = tesseract_ffi::world_bundle_extract(slice, dest);
    return WorldBundleExtract{r.ok, std::string(r.error), std::string(r.manifest_json)};
}

WorldBundlePack pack_world_bundle(const std::string& dir)
{
    auto r = tesseract_ffi::world_bundle_pack(dir);
    WorldBundlePack out;
    out.ok = r.ok;
    out.error = std::string(r.error);
    if (r.ok)
    {
        out.bytes.assign(r.bytes.begin(), r.bytes.end());
    }
    return out;
}

std::string world_bundle_hash(const std::vector<std::uint8_t>& bytes)
{
    rust::Slice<const uint8_t> slice(bytes.data(), bytes.size());
    return std::string(tesseract_ffi::world_bundle_hash(slice));
}

Result Client::set_room_world(const std::string& room_id, const std::string& name,
                              const std::vector<std::uint8_t>& bundle_bytes)
{
    SH_FFI;
    rust::Slice<const uint8_t> slice(bundle_bytes.data(), bundle_bytes.size());
    return from_ffi(impl_->ffi->set_room_world(room_id, name, slice));
}

RoomWorldRead Client::room_world(const std::string& room_id)
{
    SH_FFI;
    return read_from_ffi(impl_->ffi->room_world(room_id));
}

Result Client::download_world_bundle(const RoomWorld& world, std::vector<std::uint8_t>& out)
{
    SH_FFI;
    out.clear();
    tesseract_ffi::RoomWorldFfi w{true,
                                  rust::String(),
                                  rust::String(world.name),
                                  rust::String(world.hash),
                                  rust::String(world.url),
                                  rust::String(world.sender),
                                  world.size,
                                  world.format};
    auto r = impl_->ffi->download_world_bundle(w);
    if (!r.ok)
    {
        return Result{false, std::string(r.error)};
    }
    out.assign(r.bytes.begin(), r.bytes.end());
    return Result{true, {}};
}

Result Client::remove_room_world(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->remove_room_world(room_id));
}

RoomPermissions Client::room_power_levels(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->room_power_levels(room_id));
}

Result Client::set_room_power_levels(const std::string& room_id, const RoomPermissions& levels)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_room_power_levels(room_id, to_ffi(levels)));
}

RoomOwnPowerLevel Client::room_own_power_level(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->room_own_power_level(room_id));
}

RoomOwnPowerLevel Client::room_best_other_power_level(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->room_best_other_power_level(room_id));
}

std::string Client::get_room_notification_mode(const std::string& room_id) const
{
    SH_FFI;
    return std::string(impl_->ffi->get_room_notification_mode(room_id));
}

void Client::set_room_notification_mode(const std::string& room_id, const std::string& mode)
{
    SH_FFI;
    impl_->ffi->set_room_notification_mode(room_id, mode);
}

bool Client::get_mentions_enabled() const
{
    SH_FFI;
    return impl_->ffi->get_mentions_enabled();
}

bool Client::set_mentions_enabled(bool enabled)
{
    SH_FFI;
    return impl_->ffi->set_mentions_enabled(enabled);
}

bool Client::get_room_mentions_enabled() const
{
    SH_FFI;
    return impl_->ffi->get_room_mentions_enabled();
}

bool Client::set_room_mentions_enabled(bool enabled)
{
    SH_FFI;
    return impl_->ffi->set_room_mentions_enabled(enabled);
}

bool Client::get_default_notify_all_messages() const
{
    SH_FFI;
    return impl_->ffi->get_default_notify_all_messages();
}

bool Client::set_default_notify_all_messages(bool all_messages)
{
    SH_FFI;
    return impl_->ffi->set_default_notify_all_messages(all_messages);
}

bool Client::get_notify_on_keywords_enabled() const
{
    SH_FFI;
    return impl_->ffi->get_notify_on_keywords_enabled();
}

bool Client::set_notify_on_keywords_enabled(bool enabled)
{
    SH_FFI;
    return impl_->ffi->set_notify_on_keywords_enabled(enabled);
}

std::vector<std::string> Client::get_notification_keywords() const
{
    SH_FFI;
    // cxx returns rust::Vec<rust::String>; copy each into std::string so
    // callers don't have to know about the cxx types.
    auto raw = impl_->ffi->get_notification_keywords();
    std::vector<std::string> out;
    out.reserve(raw.size());
    for (const auto& s : raw)
    {
        out.emplace_back(std::string(s));
    }
    return out;
}

bool Client::add_notification_keyword(const std::string& keyword)
{
    SH_FFI;
    return impl_->ffi->add_notification_keyword(keyword);
}

bool Client::remove_notification_keyword(const std::string& keyword)
{
    SH_FFI;
    return impl_->ffi->remove_notification_keyword(keyword);
}

void Client::set_room_favourite(const std::string& room_id, bool value)
{
    SH_FFI;
    impl_->ffi->set_room_favourite(room_id, value);
}

void Client::set_room_low_priority(const std::string& room_id, bool value)
{
    SH_FFI;
    impl_->ffi->set_room_low_priority(room_id, value);
}

void Client::ignore_user_async(const std::string& user_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->ignore_user_async(user_id);
}

void Client::unignore_user_async(const std::string& user_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->unignore_user_async(user_id);
}

std::string Client::get_or_create_dm(const std::string& user_id, const std::string& reason)
{
    SH_FFI;
    return std::string(impl_->ffi->get_or_create_dm(user_id, reason));
}

void Client::set_or_delete_profile_field_async(std::uint64_t request_id, const std::string& key,
                                               const std::string& value_json)
{
    SH_FFI;
    impl_->ffi->set_or_delete_profile_field_async(request_id, key, value_json);
}

void Client::get_extended_profile_async(std::uint64_t request_id, const std::string& user_id)
{
    SH_FFI;
    impl_->ffi->get_extended_profile_async(request_id, user_id);
}

void Client::get_mutual_rooms_async(std::uint64_t request_id, const std::string& user_id,
                                    const std::string& from)
{
    SH_FFI;
    impl_->ffi->get_mutual_rooms_async(request_id, user_id, from);
}

void Client::resolve_user_profile_async(std::uint64_t request_id, const std::string& user_id)
{
    SH_FFI;
    impl_->ffi->resolve_user_profile_async(request_id, user_id);
}

Client::DiscoveryResult Client::discover_homeserver(const std::string& server_name_or_mxid)
{
    SH_FFI;
    return parse_discovery_json(std::string(impl_->ffi->discover_homeserver(server_name_or_mxid)));
}

Client::DiscoveryResult Client::parse_discovery_json(const std::string& json)
{
    nlohmann::json j = parse_json_obj(json);
    std::string base_url = js_str(j, "base_url");
    std::string error = js_str(j, "error");
    DiscoveryResult result;
    result.ok = error.empty() && !base_url.empty();
    result.base_url = std::move(base_url);
    result.error = std::move(error);
#ifdef TESSERACT_LEGACY_LOGIN_ENABLED
    result.supports_password = js_bool(j, "supports_password", false);
    result.supports_sso = js_bool(j, "supports_sso", false);
    if (j.contains("identity_providers") && j["identity_providers"].is_array())
    {
        for (const auto& p : j["identity_providers"])
        {
            if (!p.is_object())
            {
                continue;
            }
            result.identity_providers.push_back({
                .id = js_str(p, "id"),
                .name = js_str(p, "name"),
                .icon_mxc = js_str(p, "icon"),
                .brand = js_str(p, "brand"),
            });
        }
    }
#endif
    return result;
}

// ---------------------------------------------------------------------------
// ServerInfo
// ---------------------------------------------------------------------------

ServerInfo Client::get_server_info() const
{
    SH_FFI;
    return from_ffi(impl_->ffi->get_server_info());
}

// RoomSummary
// ---------------------------------------------------------------------------

RoomSummary RoomSummary::from_json(const std::string& json)
{
    if (json.empty())
    {
        return {};
    }
    nlohmann::json j = parse_json_obj(json);
    RoomSummary s;
    s.room_id = js_str(j, "room_id");
    if (s.room_id.empty())
    {
        return {};
    }
    s.canonical_alias = js_str(j, "canonical_alias");
    s.name = js_str(j, "name");
    s.topic = js_str(j, "topic");
    s.avatar_url = js_str(j, "avatar_url");
    s.num_joined_members = js_uint(j, "num_joined_members");
    s.join_rule = js_str(j, "join_rule");
    s.world_readable = js_bool(j, "world_readable", false);
    s.is_space = js_bool(j, "is_space", false);
    s.is_call_room = js_bool(j, "is_call_room", false);
    s.membership = js_str(j, "membership");
    return s;
}

UserProfile UserProfile::from_json(const std::string& json)
{
    UserProfile p;
    if (json.empty())
    {
        return p;
    }
    auto j = parse_json_obj(json);
    p.exists = j.value("exists", false);
    p.user_id = js_str(j, "user_id");
    p.display_name = js_str(j, "display_name");
    p.avatar_url = js_str(j, "avatar_url");
    p.pronouns = js_pronoun_entries(j, "pronouns");
    p.tz = js_str(j, "tz");
    p.biography = js_str(j, "biography");
    p.status_emoji = js_str(j, "status_emoji");
    p.status_text = js_str(j, "status_text");
    if (auto it = j.find("call_joined_ts"); it != j.end() && it->is_number_unsigned())
    {
        p.call_joined_ts = it->get<std::uint64_t>();
    }
    return p;
}

void ExtendedProfile::apply_field(const std::string& key, const std::string& value_json)
{
    nlohmann::json v;
    try
    {
        v = nlohmann::json::parse(value_json);
    }
    catch (const nlohmann::json::exception&)
    {
        return;
    }

    if (key == "m.tz" || key == "us.cloke.msc4175.tz")
    {
        tz = v.is_string() ? v.get<std::string>() : std::string();
    }
    else if (key == "gay.fomx.biography")
    {
        biography.clear();
        if (v.is_object())
        {
            auto texts = v.find("m.text");
            if (texts != v.end() && texts->is_array() && !texts->empty() && (*texts)[0].is_object())
            {
                biography = js_str((*texts)[0], "body");
            }
        }
    }
    else if (key == "io.fsky.nyx.pronouns")
    {
        pronouns.clear();
        if (v.is_array())
        {
            for (const auto& o : v)
            {
                if (!o.is_object())
                {
                    continue;
                }
                PronounEntry e;
                e.summary = js_str(o, "summary");
                if (e.summary.empty())
                {
                    continue;
                }
                e.language = js_str(o, "language");
                e.grammatical_gender = js_str(o, "grammatical_gender");
                pronouns.push_back(std::move(e));
            }
        }
    }
    else if (key == "org.matrix.msc4426.status")
    {
        // Wire value: {"text": "...", "emoji": "..."} or JSON null to clear.
        status_emoji.clear();
        status_text.clear();
        if (v.is_object())
        {
            status_emoji = js_str(v, "emoji");
            status_text = js_str(v, "text");
        }
    }
}

MediaPreviewConfig MediaPreviewConfig::from_json(const std::string& json)
{
    MediaPreviewConfig cfg;
    if (json.empty())
    {
        return cfg;
    }
    auto j = parse_json_obj(json);
    // Use nlohmann .value() so missing keys yield the MSC defaults (On / true).
    auto raw = j.value("media_previews", static_cast<uint32_t>(2));
    cfg.media_previews =
        raw <= 2 ? static_cast<MediaPreviewConfig::Mode>(raw) : MediaPreviewConfig::Mode::On;
    cfg.invite_avatars = j.value("invite_avatars", true);
    return cfg;
}

MediaPreviewOverride MediaPreviewOverride::from_json(const std::string& json)
{
    MediaPreviewOverride ov;
    if (json.empty())
    {
        return ov;
    }
    auto j = parse_json_obj(json);
    ov.has_media_previews = j.value("has_media_previews", false);
    auto raw = j.value("media_previews", static_cast<uint32_t>(2));
    ov.media_previews =
        raw <= 2 ? static_cast<MediaPreviewConfig::Mode>(raw) : MediaPreviewConfig::Mode::On;
    ov.join_rule = js_str(j, "join_rule");
    return ov;
}

Client::UrlPreview Client::parse_url_preview(const std::string& json)
{
    if (json.empty())
    {
        UrlPreview p;
        p.failed = true;
        return p;
    }
    nlohmann::json j = parse_json_obj(json);
    UrlPreview p;
    p.title = js_str(j, "og:title");
    p.description = js_str(j, "og:description");
    p.image_mxc = js_str(j, "og:image");
    p.image_w = static_cast<int>(js_uint(j, "og:image:width"));
    p.image_h = static_cast<int>(js_uint(j, "og:image:height"));
    if (!p.has_content())
    {
        p.failed = true;
    }
    return p;
}

// ---------------------------------------------------------------------------
// MSC4391 in-room bot commands
// ---------------------------------------------------------------------------

std::vector<CommandDescription> Client::list_room_bot_commands(const std::string& room_id) const
{
    SH_FFI;
    return ffi_vec<CommandDescription>(impl_->ffi->list_room_bot_commands(room_id));
}

BotCommandMatchResult Client::match_bot_command_arguments(const CommandDescription& desc,
                                                          const std::vector<std::string>& tokens)
{
    BotCommandMatchResult r;
    const auto& params = desc.parameters;
    if (tokens.size() > params.size())
    {
        r.error = "too many arguments";
        return r;
    }
    // Trailing-optional convention: once we run out of tokens, every
    // remaining declared parameter must be optional.
    for (std::size_t i = tokens.size(); i < params.size(); ++i)
    {
        if (!params[i].optional)
        {
            r.error = "missing required argument: " + params[i].key;
            r.error_parameter_key = params[i].key;
            return r;
        }
    }
    r.tokens_by_parameter.resize(params.size());
    for (std::size_t i = 0; i < tokens.size(); ++i)
    {
        r.tokens_by_parameter[i] = tokens[i];
    }
    r.ok = true;
    return r;
}

// ---------------------------------------------------------------------------
// MSC2545 image packs
// ---------------------------------------------------------------------------

std::vector<ImagePack> Client::list_image_packs() const
{
    SH_FFI;
    return ffi_vec<ImagePack>(impl_->ffi->list_image_packs());
}

std::vector<ImagePack> Client::list_known_room_packs() const
{
    SH_FFI;
    return ffi_vec<ImagePack>(impl_->ffi->list_known_room_packs());
}

void Client::set_active_room(const std::string& room_id)
{
    SH_FFI;
    impl_->ffi->set_active_room(room_id);
}

std::vector<ImagePackImage> Client::list_pack_images(const std::string& pack_id,
                                                     PackUsageFilter filter) const
{
    SH_FFI;
    return ffi_vec<ImagePackImage>(
        impl_->ffi->list_pack_images(pack_id, pack_usage_filter_to_str(filter)));
}

std::vector<ImagePackImage> Client::list_favorite_stickers() const
{
    SH_FFI;
    return ffi_vec<ImagePackImage>(impl_->ffi->list_favorite_stickers());
}

Result Client::send_sticker(const std::string& room_id, const std::string& body,
                            const std::string& image_url, const std::string& info_json,
                            const std::string& reply_event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_sticker(room_id, body, image_url, info_json, reply_event_id));
}

Result Client::send_thread_sticker(const std::string& room_id, const std::string& thread_root,
                                   const std::string& body, const std::string& image_url,
                                   const std::string& info_json, const std::string& reply_event_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->send_thread_sticker(room_id, thread_root, body, image_url,
                                                    info_json, reply_event_id));
}

Result Client::save_sticker_to_user_pack(const std::string& shortcode, const std::string& body,
                                         const std::string& image_url, const std::string& info_json)
{
    SH_FFI;
    return from_ffi(impl_->ffi->save_sticker_to_user_pack(shortcode, body, image_url, info_json));
}

bool Client::user_pack_has_sticker(const std::string& image_url, const std::string& info_json) const
{
    SH_FFI;
    return impl_->ffi->user_pack_has_sticker(image_url, info_json);
}

Result Client::toggle_favorite_sticker(const std::string& image_url)
{
    SH_FFI;
    return from_ffi(impl_->ffi->toggle_favorite_sticker(image_url));
}

Result Client::save_user_pack(const std::vector<PackImageInput>& images,
                              const std::vector<std::string>& removed_urls)
{
    SH_FFI;
    rust::Vec<tesseract_ffi::PackImageInputFfi> ffi_images;
    for (const auto& img : images)
    {
        ffi_images.push_back(tesseract_ffi::PackImageInputFfi{
            .shortcode = img.shortcode,
            .url = img.url,
            .body = img.body,
            .info_json = img.info_json,
        });
    }
    rust::Vec<rust::String> ffi_removed;
    for (const auto& url : removed_urls)
    {
        ffi_removed.push_back(rust::String(url));
    }
    return from_ffi(impl_->ffi->save_user_pack(std::move(ffi_images), std::move(ffi_removed)));
}

Result Client::remove_user_pack_image(const std::string& shortcode)
{
    SH_FFI;
    return from_ffi(impl_->ffi->remove_user_pack_image(shortcode));
}

Result Client::rename_user_pack_image(const std::string& old_shortcode,
                                      const std::string& new_shortcode)
{
    SH_FFI;
    return from_ffi(impl_->ffi->rename_user_pack_image(old_shortcode, new_shortcode));
}

Result Client::set_pack_room_subscribed(const std::string& room_id, const std::string& state_key,
                                        bool subscribed)
{
    SH_FFI;
    return from_ffi(impl_->ffi->set_pack_room_subscribed(room_id, state_key, subscribed));
}

Result Client::save_room_pack(const std::string& room_id, const std::string& state_key, bool is_new,
                              const std::string& display_name, std::uint8_t usage_mask,
                              const std::vector<PackImageInput>& images)
{
    SH_FFI;
    rust::Vec<tesseract_ffi::PackImageInputFfi> ffi_images;
    for (const auto& img : images)
    {
        ffi_images.push_back(tesseract_ffi::PackImageInputFfi{
            .shortcode = img.shortcode,
            .url = img.url,
            .body = img.body,
            .info_json = img.info_json,
        });
    }
    return from_ffi(impl_->ffi->save_room_pack(room_id, state_key, is_new, display_name, usage_mask,
                                               std::move(ffi_images)));
}

Result Client::remove_room_pack(const std::string& room_id, const std::string& state_key)
{
    SH_FFI;
    return from_ffi(impl_->ffi->remove_room_pack(room_id, state_key));
}

std::vector<std::string> Client::space_children(const std::string& space_id) const
{
    SH_FFI;
    auto raw = impl_->ffi->space_children(space_id);
    std::vector<std::string> result;
    result.reserve(raw.size());
    for (const auto& s : raw)
    {
        result.push_back(std::string(s));
    }
    return result;
}

std::vector<std::string> Client::space_children_all(const std::string& space_id) const
{
    SH_FFI;
    auto raw = impl_->ffi->space_children_all(space_id);
    std::vector<std::string> result;
    result.reserve(raw.size());
    for (const auto& s : raw)
    {
        result.push_back(std::string(s));
    }
    return result;
}

bool Client::can_edit_space_children(const std::string& space_id) const
{
    SH_FFI;
    return impl_->ffi->can_edit_space_children(space_id);
}

void Client::add_room_to_space_async(std::uint64_t request_id, const std::string& space_id,
                                     const std::string& room_id,
                                     const std::vector<std::string>& via)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    const auto vs = to_rust_strings(via);
    impl_->ffi->add_room_to_space_async(request_id, space_id, room_id, vs);
}

void Client::remove_room_from_space_async(std::uint64_t request_id, const std::string& space_id,
                                          const std::string& room_id)
{
    if (!impl_)
    {
        return;
    }
    SH_FFI;
    impl_->ffi->remove_room_from_space_async(request_id, space_id, room_id);
}

bool Client::needs_recovery() const
{
    SH_FFI;
    return impl_->ffi->needs_recovery();
}

Result Client::recover(const std::string& key_or_passphrase)
{
    SH_FFI;
    return from_ffi(impl_->ffi->recover(key_or_passphrase));
}

BackupProgress Client::backup_state() const
{
    SH_FFI;
    return from_ffi(impl_->ffi->backup_state());
}

uint8_t Client::recovery_state() const
{
    if (!impl_)
    {
        return 0;
    }
    SH_FFI;
    return impl_->ffi->recovery_state();
}

bool Client::own_identity_exists() const
{
    if (!impl_)
    {
        return false;
    }
    SH_FFI;
    return impl_->ffi->own_identity_exists();
}

bool Client::device_verified() const
{
    if (!impl_)
    {
        return false;
    }
    SH_FFI;
    return impl_->ffi->device_verified();
}

bool Client::have_cross_signing_keys() const
{
    if (!impl_)
    {
        return false;
    }
    SH_FFI;
    return impl_->ffi->have_cross_signing_keys();
}

bool Client::has_devices_to_verify_against() const
{
    if (!impl_)
    {
        return false;
    }
    SH_FFI;
    return impl_->ffi->has_devices_to_verify_against();
}

Result Client::enable_recovery(const std::string& passphrase, bool replace_existing_backup)
{
    if (!impl_)
    {
        return {false, "not logged in"};
    }
    SH_FFI;
    return from_ffi(impl_->ffi->enable_recovery(passphrase, replace_existing_backup));
}

Result Client::disable_recovery()
{
    if (!impl_)
    {
        return {false, "not logged in"};
    }
    SH_FFI;
    return from_ffi(impl_->ffi->disable_recovery());
}

std::optional<bool> Client::backup_disabled_by_user()
{
    if (!impl_)
    {
        return std::nullopt;
    }
    SH_FFI;
    switch (impl_->ffi->backup_disabled_by_user())
    {
    case 0:
        return false;
    case 1:
        return true;
    default:
        return std::nullopt;
    }
}

Result Client::export_room_keys(const std::string& path, const std::string& passphrase)
{
    SH_FFI;
    return from_ffi(impl_->ffi->export_room_keys(utf8_lossy(path), passphrase));
}

Result Client::import_room_keys(const std::string& path, const std::string& passphrase)
{
    SH_FFI;
    return from_ffi(impl_->ffi->import_room_keys(utf8_lossy(path), passphrase));
}

Client::CryptoResetBegin Client::begin_reset_crypto_identity()
{
    MUT_FFI;
    auto r = impl_->ffi->begin_reset_crypto_identity();
    CryptoResetBegin out;
    out.ok = r.ok;
    out.message = tesseract::localize_sdk_message(std::string(r.message));
    out.needs_approval = r.needs_approval;
    out.approval_url = std::string(r.approval_url);
    out.needs_password = r.needs_password;
    return out;
}

Result Client::reset_crypto_identity_with_password(const std::string& password)
{
    MUT_FFI;
    return from_ffi(impl_->ffi->reset_crypto_identity_with_password(password));
}

void Client::cancel_reset_crypto_identity()
{
    MUT_FFI;
    impl_->ffi->cancel_reset_crypto_identity();
}

void Client::set_presence_polling_enabled(bool enabled)
{
    SH_FFI;
    impl_->ffi->set_presence_polling_enabled(enabled);
}

void Client::set_low_power_mode(bool active)
{
    SH_FFI;
    impl_->ffi->set_low_power_mode(active);
}

void Client::set_show_membership_events(bool enabled)
{
    SH_FFI;
    impl_->ffi->set_show_membership_events(enabled);
}

void Client::set_show_unhandled_events(bool enabled)
{
    SH_FFI;
    impl_->ffi->set_show_unhandled_events(enabled);
}

void Client::set_show_state_events(bool enabled)
{
    SH_FFI;
    impl_->ffi->set_show_state_events(enabled);
}

void Client::set_show_redacted_events(bool enabled)
{
    SH_FFI;
    impl_->ffi->set_show_redacted_events(enabled);
}

void Client::set_bundled_url_previews(bool enabled, bool direct)
{
    SH_FFI;
    impl_->ffi->set_bundled_url_previews(enabled, direct);
}

std::string Client::generate_url_previews(const std::string& room_id, const std::string& body)
{
    SH_FFI;
    return std::string(impl_->ffi->generate_url_previews(room_id, body));
}

void Client::set_msc2545_legacy_compat(bool enabled)
{
    SH_FFI;
    impl_->ffi->set_msc2545_legacy_compat(enabled);
}

void Client::poll_presence_now()
{
    SH_FFI;
    impl_->ffi->poll_presence_now();
}

Result Client::request_self_verification()
{
    SH_FFI;
    return from_ffi(impl_->ffi->request_self_verification());
}

Result Client::request_user_verification(const std::string& user_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->request_user_verification(user_id));
}

UserTrust Client::get_user_trust(const std::string& user_id)
{
    SH_FFI;
    const std::uint8_t code = impl_->ffi->get_user_trust(user_id);
    return code <= 3 ? static_cast<UserTrust>(code) : UserTrust::Unknown;
}

Result Client::pin_user_identity(const std::string& user_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->pin_user_identity(user_id));
}

Result Client::withdraw_user_verification(const std::string& user_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->withdraw_user_verification(user_id));
}

Result Client::accept_verification(const std::string& flow_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->accept_verification(flow_id));
}

Result Client::start_sas(const std::string& flow_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->start_sas(flow_id));
}

Result Client::confirm_sas(const std::string& flow_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->confirm_sas(flow_id));
}

Result Client::cancel_verification(const std::string& flow_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->cancel_verification(flow_id));
}

VerificationSas Client::get_sas(const std::string& flow_id) const
{
    SH_FFI;
    return from_ffi(impl_->ffi->get_sas(flow_id));
}

Result Client::register_pusher(const std::string& pushkey, const std::string& app_id,
                               const std::string& app_display_name,
                               const std::string& device_display_name,
                               const std::string& endpoint_url, const std::string& lang)
{
    SH_FFI;
    return from_ffi(impl_->ffi->register_pusher(pushkey, app_id, app_display_name,
                                                device_display_name, endpoint_url, lang));
}

Result Client::remove_pusher(const std::string& pushkey, const std::string& app_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->remove_pusher(pushkey, app_id));
}

Result Client::hint_push_room(const std::string& room_id)
{
    SH_FFI;
    return from_ffi(impl_->ffi->hint_push_room(room_id));
}

RtcStartResult Client::rtc_start_call(const std::string& room_id, const std::string& slot_id,
                                      bool audio_only)
{
    // Returns at once (the setup runs on the SDK's runtime): the lock is held
    // only to hand over the previous call.
    MUT_FFI;
    return from_ffi(impl_->ffi->rtc_start_call(room_id, slot_id, audio_only));
}

void Client::rtc_end_call()
{
    // Returns at once: the lock is held only to take the session, never while
    // the leave runs on the SDK's runtime.
    MUT_FFI;
    impl_->ffi->rtc_end_call();
}

void Client::rtc_end_call_wait()
{
    MUT_FFI;
    impl_->ffi->rtc_end_call_wait();
}

void Client::rtc_set_audio_muted(bool muted)
{
    SH_FFI;
    impl_->ffi->rtc_set_audio_muted(muted);
}

void Client::rtc_set_world_available(bool available)
{
    SH_FFI;
    impl_->ffi->rtc_set_world_available(available);
}

void Client::rtc_send_world_frame(const std::uint8_t* payload, std::size_t size)
{
    SH_FFI;
    impl_->ffi->rtc_send_world_frame(rust::Slice<const std::uint8_t>{payload, size});
}

void Client::rtc_set_video_muted(bool muted)
{
    SH_FFI;
    impl_->ffi->rtc_set_video_muted(muted);
}

void Client::rtc_push_video_frame_i420(const std::uint8_t* y, const std::uint8_t* u,
                                       const std::uint8_t* v, std::uint32_t width,
                                       std::uint32_t height, std::uint32_t stride_y,
                                       std::uint32_t stride_u, std::uint32_t stride_v)
{
    // Basic sanity: reject degenerate or implausibly large frames.
    // 8192 cap exceeds any real camera resolution and bounds the slice sizes.
    if (width == 0 || height == 0 || stride_y < width || stride_u < (width + 1) / 2 ||
        stride_v < (width + 1) / 2 || width > 8192 || height > 8192)
    {
        return;
    }

    SH_FFI;
    const std::size_t h_uv = (static_cast<std::size_t>(height) + 1) / 2;
    const std::size_t y_size = static_cast<std::size_t>(stride_y) * height;
    const std::size_t u_size = static_cast<std::size_t>(stride_u) * h_uv;
    const std::size_t v_size = static_cast<std::size_t>(stride_v) * h_uv;
    impl_->ffi->rtc_push_video_frame_i420(
        rust::Slice<const std::uint8_t>{y, y_size}, rust::Slice<const std::uint8_t>{u, u_size},
        rust::Slice<const std::uint8_t>{v, v_size}, width, height, stride_y, stride_u, stride_v);
}

Result Client::rtc_start_screen_share()
{
    SH_FFI;
    return from_ffi(impl_->ffi->rtc_start_screen_share());
}

void Client::rtc_stop_screen_share()
{
    SH_FFI;
    impl_->ffi->rtc_stop_screen_share();
}

void Client::rtc_push_screen_frame_i420(const std::uint8_t* y, const std::uint8_t* u,
                                        const std::uint8_t* v, std::uint32_t width,
                                        std::uint32_t height, std::uint32_t stride_y,
                                        std::uint32_t stride_u, std::uint32_t stride_v)
{
    if (!y || !u || !v || width == 0 || height == 0)
    {
        return;
    }
    const std::uint32_t h_uv = (height + 1) / 2;
    const std::size_t y_size = static_cast<std::size_t>(stride_y) * height;
    const std::size_t u_size = static_cast<std::size_t>(stride_u) * h_uv;
    const std::size_t v_size = static_cast<std::size_t>(stride_v) * h_uv;
    SH_FFI;
    impl_->ffi->rtc_push_screen_frame_i420(
        rust::Slice<const std::uint8_t>{y, y_size}, rust::Slice<const std::uint8_t>{u, u_size},
        rust::Slice<const std::uint8_t>{v, v_size}, width, height, stride_y, stride_u, stride_v);
}

#undef MUT_FFI
#undef SH_FFI

} // namespace tesseract
