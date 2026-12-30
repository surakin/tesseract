#include "views/settings/SettingsController.h"

#include <algorithm>

#include "tesseract/paths.h"
#include "tk/i18n.h"
#include "tesseract/settings.h"

namespace tesseract
{

SettingsController::SettingsController(
    tesseract::Client* client, std::function<void(std::function<void()>)> post_to_ui,
    std::function<void(std::function<void()>)> run_async,
    std::function<void(std::function<void(std::vector<uint8_t>, std::string)>)> open_file_picker,
    std::function<std::shared_ptr<tk::Image>(const std::vector<uint8_t>&)> decode_avatar_preview,
    std::shared_ptr<void> client_owner)
    : client_(client), client_owner_(std::move(client_owner)), post_to_ui_(std::move(post_to_ui)),
      run_async_(std::move(run_async)), open_file_picker_(std::move(open_file_picker)),
      decode_avatar_preview_(std::move(decode_avatar_preview))
{
}

SettingsController::~SettingsController()
{
    invalidate_weak_self();
}

void SettingsController::set_client(tesseract::Client* client, std::shared_ptr<void> client_owner)
{
    const bool changed = client != client_;
    client_ = client;
    client_owner_ = std::move(client_owner);
    avatar_in_flight_.store(false);
    name_in_flight_.store(false);
    devices_loading_.store(false);
    mentions_loading_.store(false);
    {
        std::lock_guard<std::mutex> lock(device_ops_mu_);
        device_ops_in_flight_.clear();
    }
    if (changed && on_client_changed)
    {
        on_client_changed();
    }
}

void SettingsController::set_up_connector(tesseract::IUpConnector* connector)
{
    up_connector_ = connector;
}

void SettingsController::set_notifications_enabled(bool enabled)
{
    auto& s = tesseract::Settings::instance();
    if (s.notifications_enabled != enabled)
    {
        s.notifications_enabled = enabled;
        s.save_to_disk(tesseract::config_dir());
    }
    // The connector keeps its state on this thread and sends the pusher
    // requests to a worker itself.
    if (up_connector_)
    {
        up_connector_->set_enabled(enabled);
    }
}

bool SettingsController::acquire_device_op_(const std::string& device_id)
{
    std::lock_guard<std::mutex> lock(device_ops_mu_);
    return device_ops_in_flight_.insert(device_id).second;
}

namespace
{
// The SDK reports a few device-deletion outcomes as codes; the catalog lives here.
std::string device_error_text_(std::string message)
{
    if (message == "device_still_signed_in")
    {
        return tk::tr("The device is still signed in. Finish signing it out in the browser first.");
    }
    if (message == "no_account_management_page")
    {
        return tk::tr("The server does not provide an account-management page.");
    }
    return message;
}
} // namespace

void SettingsController::release_device_op_(const std::string& device_id)
{
    std::lock_guard<std::mutex> lock(device_ops_mu_);
    device_ops_in_flight_.erase(device_id);
}

void SettingsController::upload_avatar()
{
    if (avatar_in_flight_.exchange(true))
    {
        return;
    }

    if (!client_)
    {
        avatar_in_flight_.store(false);
        post_to_ui_(guarded(
            [this]()
            {
                if (on_avatar_result)
                {
                    on_avatar_result(false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    // Guard: if the picker callback is destroyed without being invoked (user
    // cancels the dialog), the RAII cleaner fires and clears the in-flight flag.
    // The picker can outlive this controller, so both the cleaner and the
    // callback check liveness before touching members.
    struct FlagCleaner
    {
        std::atomic<bool>& flag;
        std::weak_ptr<bool> alive;
        bool armed = true;
        FlagCleaner(std::atomic<bool>& f, std::weak_ptr<bool> a) : flag(f), alive(std::move(a))
        {
        }
        ~FlagCleaner()
        {
            if (armed && alive.lock())
            {
                flag.store(false);
            }
        }
        void disarm()
        {
            armed = false;
        }
    };
    auto cleaner = std::make_shared<FlagCleaner>(avatar_in_flight_, weak_flag());

    open_file_picker_(guarded(
        [this, client_snap = client_, cleaner](std::vector<uint8_t> bytes, std::string mime) mutable
        {
            // The callback was invoked (cancel sends empty bytes).
            // Disarm the RAII guard — we manage the flag from here.
            cleaner->disarm();

            if (bytes.empty())
            {
                avatar_in_flight_.store(false);
                return;
            }
            if (client_snap != client_)
            {
                avatar_in_flight_.store(false);
                return;
            }

            auto shared_bytes = std::make_shared<std::vector<uint8_t>>(std::move(bytes));

            // Optimistic local preview, decoded off-thread in parallel with
            // (not gated on) the upload below — the account avatar has no
            // staging/cancel concept, so unlike the room-avatar path both
            // happen immediately.
            // UI thread: set when the upload fails, so a preview that decodes
            // late does not show a picture the server never got.
            auto failed = std::make_shared<bool>(false);
            if (decode_avatar_preview_)
            {
                run_async_(
                    [this, client_snap, shared_bytes, failed, decode = decode_avatar_preview_,
                     owner = client_owner_, ui = ui_poster(post_to_ui_)]()
                    {
                        if (!ui.owner_alive()) // owner gone before the job started
                        {
                            return;
                        }
                        auto preview = decode(*shared_bytes);
                        ui(
                            [this, client_snap, failed, preview = std::move(preview)]() mutable
                            {
                                if (*failed || client_snap != client_)
                                {
                                    return;
                                }
                                if (on_avatar_preview)
                                {
                                    on_avatar_preview(std::move(preview));
                                }
                            });
                    });
            }

            run_async_(
                [this, client_snap, shared_bytes, failed, mime = std::move(mime),
                 owner = client_owner_, ui = ui_poster(post_to_ui_)]() mutable
                {
                    if (!ui.owner_alive()) // owner gone before the job started
                    {
                        return;
                    }
                    auto result = client_snap->upload_avatar(*shared_bytes, mime);
                    ui(
                        [this, client_snap, failed, result = std::move(result)]()
                        {
                            avatar_in_flight_.store(false);
                            if (client_snap != client_)
                            {
                                return;
                            }
                            if (!result.ok)
                            {
                                *failed = true;
                                if (on_avatar_preview)
                                {
                                    on_avatar_preview({}); // back to the real one
                                }
                            }
                            if (on_avatar_result)
                            {
                                on_avatar_result(result.ok, result.message);
                            }
                            if (result.ok && on_avatar_changed)
                            {
                                on_avatar_changed(result.message);
                            }
                        });
                });
        }));
}

void SettingsController::remove_avatar()
{
    if (avatar_in_flight_.exchange(true))
    {
        return;
    }

    auto* c = client_;

    if (!c)
    {
        // No client: immediately report error via post_to_ui_.
        avatar_in_flight_.store(false);
        post_to_ui_(guarded(
            [this]()
            {
                if (on_avatar_result)
                {
                    on_avatar_result(false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    run_async_(
        [this, c, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto result = c->remove_avatar();
            ui(
                [this, c, result = std::move(result)]()
                {
                    avatar_in_flight_.store(false);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_avatar_result)
                    {
                        on_avatar_result(result.ok, result.message);
                    }
                    if (result.ok && on_avatar_changed)
                    {
                        on_avatar_changed("");
                    }
                });
        });
}

void SettingsController::load_devices()
{
    if (devices_loading_.exchange(true))
    {
        return;
    }

    auto* c = client_;
    if (!c)
    {
        devices_loading_.store(false);
        post_to_ui_(guarded(
            [this]()
            {
                if (on_devices_loaded)
                {
                    on_devices_loaded({});
                }
            }));
        return;
    }

    run_async_(
        [this, c, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto list = c->list_devices();
            ui(
                [this, c, list = std::move(list)]() mutable
                {
                    devices_loading_.store(false);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_devices_loaded)
                    {
                        on_devices_loaded(std::move(list));
                    }
                });
        });
}

void SettingsController::load_mentions_settings()
{
    if (mentions_loading_.exchange(true))
    {
        return;
    }

    auto* c = client_;
    if (!c)
    {
        mentions_loading_.store(false);
        post_to_ui_(guarded(
            [this]()
            {
                if (on_mentions_settings_loaded)
                {
                    on_mentions_settings_loaded(true, true, true, false, {});
                }
            }));
        return;
    }

    run_async_(
        [this, c, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const bool mentions = c->get_mentions_enabled();
            const bool room_mentions = c->get_room_mentions_enabled();
            const bool all_messages = c->get_default_notify_all_messages();
            const bool notify_on_keywords = c->get_notify_on_keywords_enabled();
            auto keywords = c->get_notification_keywords();
            ui(
                [this, c, mentions, room_mentions, all_messages, notify_on_keywords,
                 keywords = std::move(keywords)]() mutable
                {
                    mentions_loading_.store(false);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_mentions_settings_loaded)
                    {
                        on_mentions_settings_loaded(mentions, room_mentions, all_messages,
                                                    notify_on_keywords, std::move(keywords));
                    }
                });
        });
}

void SettingsController::set_mentions_enabled(bool enabled)
{
    auto* c = client_;
    if (!c)
    {
        return;
    }
    run_async_(
        [this, c, enabled, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const bool ok = c->set_mentions_enabled(enabled);
            ui(
                [this, c, ok, enabled]()
                {
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_mentions_toggle_result)
                    {
                        on_mentions_toggle_result(ok, enabled);
                    }
                });
        });
}

void SettingsController::set_room_mentions_enabled(bool enabled)
{
    auto* c = client_;
    if (!c)
    {
        return;
    }
    run_async_(
        [this, c, enabled, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const bool ok = c->set_room_mentions_enabled(enabled);
            ui(
                [this, c, ok, enabled]()
                {
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_room_mentions_toggle_result)
                    {
                        on_room_mentions_toggle_result(ok, enabled);
                    }
                });
        });
}

void SettingsController::set_notify_all_messages(bool enabled)
{
    auto* c = client_;
    if (!c)
    {
        return;
    }
    run_async_(
        [this, c, enabled, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const bool ok = c->set_default_notify_all_messages(enabled);
            ui(
                [this, c, ok, enabled]()
                {
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_notify_all_messages_result)
                    {
                        on_notify_all_messages_result(ok, enabled);
                    }
                });
        });
}

void SettingsController::set_notify_on_keywords(bool enabled)
{
    auto* c = client_;
    if (!c)
    {
        return;
    }
    run_async_(
        [this, c, enabled, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const bool ok = c->set_notify_on_keywords_enabled(enabled);
            ui(
                [this, c, ok, enabled]()
                {
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_notify_on_keywords_result)
                    {
                        on_notify_on_keywords_result(ok, enabled);
                    }
                });
        });
}

void SettingsController::add_notification_keyword(std::string keyword)
{
    auto* c = client_;
    if (!c)
    {
        return;
    }
    // Deliberately does NOT re-fetch get_notification_keywords() afterward:
    // that reads matrix-sdk's shared in-memory push-rules cache, which a
    // concurrent /sync response can clobber with a stale (pre-our-change)
    // snapshot in the gap between our write and the re-read — homeservers
    // don't reliably echo a client's own change back on the very next sync
    // (the same self-echo class of bug already hit thread read receipts —
    // see project_unread_thread_indicator memory). NotificationsSection
    // applies the keyword to its own list optimistically on click and only
    // reverts it here if `ok` comes back false.
    run_async_(
        [this, c, keyword, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const bool ok = c->add_notification_keyword(keyword);
            ui(
                [this, c, ok, keyword]()
                {
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_keyword_add_result)
                    {
                        on_keyword_add_result(ok, keyword);
                    }
                });
        });
}

void SettingsController::remove_notification_keyword(std::string keyword)
{
    auto* c = client_;
    if (!c)
    {
        return;
    }
    // See add_notification_keyword()'s comment — no re-fetch here either.
    run_async_(
        [this, c, keyword, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            const bool ok = c->remove_notification_keyword(keyword);
            ui(
                [this, c, ok, keyword]()
                {
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_keyword_remove_result)
                    {
                        on_keyword_remove_result(ok, keyword);
                    }
                });
        });
}

void SettingsController::load_image_packs()
{
    auto* c = client_;
    if (!c)
    {
        post_to_ui_(guarded(
            [this]()
            {
                if (on_image_packs_loaded)
                {
                    on_image_packs_loaded({});
                }
                if (on_user_pack_images_loaded)
                {
                    on_user_pack_images_loaded({});
                }
            }));
        return;
    }

    // Two independent dispatches, not one: even though list_known_room_packs()
    // below is now a fast local cache read (no network sweep), keeping the
    // dispatches split still lets each side reload independently and avoids
    // coupling the personal pack's images to Known Packs' load lifecycle.
    if (!user_pack_images_loading_.exchange(true))
    {
        run_async_(
            [this, c, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
            {
                if (!ui.owner_alive()) // owner gone before the job started
                {
                    return;
                }
                auto user_images = c->list_pack_images("user", tesseract::PackUsageFilter::Any);
                ui(
                    [this, c, user_images = std::move(user_images)]() mutable
                    {
                        user_pack_images_loading_.store(false);
                        if (c != client_)
                        {
                            return;
                        }
                        if (on_user_pack_images_loaded)
                        {
                            on_user_pack_images_loaded(std::move(user_images));
                        }
                    });
            });
    }

    if (known_packs_loading_.exchange(true))
    {
        return;
    }

    run_async_(
        [this, c, owner = client_owner_, ui = ui_poster(post_to_ui_)]()
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            // Known Packs browses every room known to have a pack so far
            // (to subscribe/unsubscribe), not just the ones already kept
            // warm for the pickers — list_known_room_packs() reads the
            // lazily-built, persisted cache: rooms are discovered as the
            // user visits them (or immediately if already subscribed via
            // m.image_pack.rooms), not swept all at once, so this call is
            // a fast local read regardless of account size.
            auto packs = c->list_known_room_packs();
            ui(
                [this, c, packs = std::move(packs)]() mutable
                {
                    known_packs_loading_.store(false);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_image_packs_loaded)
                    {
                        on_image_packs_loaded(std::move(packs));
                    }
                });
        });
}

void SettingsController::save_user_pack_changes(tesseract::views::UserPackEditor::Result diff)
{
    auto* c = client_;
    if (!c)
    {
        post_to_ui_(guarded(
            [this]()
            {
                if (on_user_pack_save_result)
                {
                    on_user_pack_save_result(false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    run_async_(
        [this, c, diff = std::move(diff), owner = client_owner_,
         ui = ui_poster(post_to_ui_)]() mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            bool all_ok = true;
            std::string first_error;
            auto note = [&](const tesseract::Result& r)
            {
                if (!r.ok && all_ok)
                {
                    all_ok = false;
                    first_error = r.message;
                }
            };

            // Upload the new images first, then write the staged list in one
            // update: renames and re-used shortcodes come out as on screen.
            std::vector<tesseract::PackImageInput> images;
            std::vector<std::string> new_favorites;
            for (const auto& img : diff.images)
            {
                std::string url = img.existing_url;
                if (url.empty())
                {
                    if (img.pending_bytes.empty())
                    {
                        continue;
                    }
                    auto upload = c->upload_media(img.pending_bytes, img.pending_mime);
                    if (!upload.ok)
                    {
                        note(upload);
                        continue;
                    }
                    url = upload.message;
                    if (img.favorite)
                    {
                        new_favorites.push_back(url);
                    }
                }
                images.push_back({.shortcode = img.shortcode,
                                  .url = url,
                                  .body = img.body,
                                  .info_json = img.info_json});
            }

            // After a failed upload nothing is written, so no image the user
            // removed vanishes without its replacement.
            if (all_ok)
            {
                const auto saved = c->save_user_pack(images, diff.removed_urls);
                note(saved);
                if (saved.ok)
                {
                    for (const auto& url : new_favorites)
                    {
                        note(c->toggle_favorite_sticker(url));
                    }
                }
            }

            ui(
                [this, all_ok, first_error = std::move(first_error)]() mutable
                {
                    if (on_user_pack_save_result)
                    {
                        on_user_pack_save_result(all_ok, std::move(first_error));
                    }
                });
        });
}

void SettingsController::set_pack_subscribed(std::string room_id, std::string state_key,
                                             bool subscribed)
{
    auto* c = client_;
    if (!c)
    {
        return;
    }

    run_async_(
        [this, c, room_id = std::move(room_id), state_key = std::move(state_key), subscribed,
         owner = client_owner_, ui = ui_poster(post_to_ui_)]() mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto r = c->set_pack_room_subscribed(room_id, state_key, subscribed);
            ui(
                [this, c, ok = r.ok]()
                {
                    if (c != client_)
                    {
                        return;
                    }
                    // Re-sync checkbox truth once the write has actually
                    // settled (rather than racing it) — set_pack_room_subscribed
                    // already forces a synchronous cache rebuild server-side,
                    // so this just refreshes the UI-facing snapshot.
                    if (ok)
                    {
                        load_image_packs();
                    }
                });
        });
}

void SettingsController::rename_device(std::string device_id, std::string name)
{
    if (!acquire_device_op_(device_id))
    {
        return;
    }

    auto* c = client_;
    if (!c)
    {
        release_device_op_(device_id);
        post_to_ui_(guarded(
            [this, device_id]() mutable
            {
                if (on_device_renamed)
                {
                    on_device_renamed(std::move(device_id), false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    run_async_(
        [this, c, device_id = std::move(device_id), name = std::move(name), owner = client_owner_,
         ui = ui_poster(post_to_ui_)]() mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto result = c->set_device_display_name(device_id, name);
            ui(
                [this, c, device_id = std::move(device_id), result = std::move(result)]() mutable
                {
                    release_device_op_(device_id);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_device_renamed)
                    {
                        on_device_renamed(std::move(device_id), result.ok, result.message);
                    }
                });
        });
}

void SettingsController::delete_device(std::string device_id)
{
    if (!acquire_device_op_(device_id))
    {
        return;
    }

    auto* c = client_;
    if (!c)
    {
        release_device_op_(device_id);
        post_to_ui_(guarded(
            [this, device_id]() mutable
            {
                if (on_device_deleted)
                {
                    on_device_deleted(std::move(device_id), false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    run_async_(
        [this, c, device_id = std::move(device_id), owner = client_owner_,
         ui = ui_poster(post_to_ui_)]() mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto begin = c->begin_delete_device(device_id);
            ui(
                [this, c, device_id = std::move(device_id), begin = std::move(begin)]() mutable
                {
                    if (c != client_)
                    {
                        release_device_op_(device_id);
                        return;
                    }
                    if (!begin.ok)
                    {
                        release_device_op_(device_id);
                        if (on_device_deleted)
                        {
                            on_device_deleted(std::move(device_id), false,
                                              device_error_text_(std::move(begin.message)));
                        }
                        return;
                    }
                    if (begin.needs_uia && begin.needs_password)
                    {
                        // Slot held until the password is sent or cancelled.
                        if (on_device_needs_password)
                        {
                            on_device_needs_password(std::move(device_id),
                                                     std::move(begin.session));
                        }
                        return;
                    }
                    if (begin.needs_uia)
                    {
                        // Leave the op slot held — the second call from
                        // confirm_device_deletion will release it. The view is
                        // expected to keep the row in its "awaiting UIA" state.
                        if (on_device_needs_uia)
                        {
                            on_device_needs_uia(std::move(device_id), std::move(begin.fallback_url),
                                                std::move(begin.session));
                        }
                        return;
                    }
                    // Clean delete with no UIA challenge (rare but possible).
                    release_device_op_(device_id);
                    if (on_device_deleted)
                    {
                        on_device_deleted(std::move(device_id), true, "");
                    }
                });
        });
}

void SettingsController::cancel_device_deletion(std::string device_id)
{
    release_device_op_(device_id);
}

void SettingsController::confirm_device_deletion(std::string device_id, std::string session)
{
    auto* c = client_;
    if (!c)
    {
        release_device_op_(device_id);
        post_to_ui_(guarded(
            [this, device_id]() mutable
            {
                if (on_device_deleted)
                {
                    on_device_deleted(std::move(device_id), false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    run_async_(
        [this, c, device_id = std::move(device_id), session = std::move(session),
         owner = client_owner_, ui = ui_poster(post_to_ui_)]() mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto result = c->complete_delete_device(device_id, session);
            ui(
                [this, c, device_id = std::move(device_id), result = std::move(result)]() mutable
                {
                    release_device_op_(device_id);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_device_deleted)
                    {
                        on_device_deleted(std::move(device_id), result.ok,
                                          device_error_text_(std::move(result.message)));
                    }
                });
        });
}

void SettingsController::confirm_device_deletion_with_password(std::string device_id,
                                                               std::string session,
                                                               std::string password)
{
    auto* c = client_;
    if (!c)
    {
        release_device_op_(device_id);
        post_to_ui_(guarded(
            [this, device_id]() mutable
            {
                if (on_device_deleted)
                {
                    on_device_deleted(std::move(device_id), false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    run_async_(
        [this, c, device_id = std::move(device_id), session = std::move(session),
         password = std::move(password), owner = client_owner_,
         ui = ui_poster(post_to_ui_)]() mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto result = c->complete_delete_device_with_password(device_id, session, password);
            ui(
                [this, c, device_id = std::move(device_id), result = std::move(result)]() mutable
                {
                    release_device_op_(device_id);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_device_deleted)
                    {
                        on_device_deleted(std::move(device_id), result.ok,
                                          device_error_text_(std::move(result.message)));
                    }
                });
        });
}

void SettingsController::set_display_name(std::string name)
{
    if (name_in_flight_.exchange(true))
    {
        return;
    }

    auto* c = client_;

    if (!c)
    {
        // No client: immediately report error via post_to_ui_.
        name_in_flight_.store(false);
        post_to_ui_(guarded(
            [this]()
            {
                if (on_name_result)
                {
                    on_name_result(false, tk::tr("not logged in"));
                }
            }));
        return;
    }

    run_async_(
        [this, c, name = std::move(name), owner = client_owner_,
         ui = ui_poster(post_to_ui_)]() mutable
        {
            if (!ui.owner_alive()) // owner gone before the job started
            {
                return;
            }
            auto result = c->set_display_name(name);
            ui(
                [this, c, result = std::move(result), name = std::move(name)]() mutable
                {
                    name_in_flight_.store(false);
                    if (c != client_)
                    {
                        return;
                    }
                    if (on_name_result)
                    {
                        on_name_result(result.ok, result.message);
                    }
                    if (result.ok && on_name_changed)
                    {
                        on_name_changed(std::move(name));
                    }
                });
        });
}

void SettingsController::export_room_keys()
{
    if (!show_passphrase_prompt || !show_save_file_dialog)
    {
        return;
    }

    show_passphrase_prompt(
        tk::tr("Export message keys"),
        guarded(
            [this](std::string passphrase)
            {
                if (passphrase.empty())
                {
                    return;
                }

                show_save_file_dialog(
                    "room-keys.txt",
                    guarded(
                        [this, passphrase = std::move(passphrase)](std::string path) mutable
                        {
                            if (path.empty())
                            {
                                return;
                            }

                            auto* c = client_;
                            run_async_(
                                [this, c, path = std::move(path),
                                 passphrase = std::move(passphrase), owner = client_owner_,
                                 ui = ui_poster(post_to_ui_)]() mutable
                                {
                                    if (!ui.owner_alive()) // owner gone before the job started
                                    {
                                        return;
                                    }
                                    auto result =
                                        c ? c->export_room_keys(path, passphrase)
                                          : tesseract::Result{false, tk::tr("not logged in")};
                                    ui(
                                        [this, result = std::move(result)]()
                                        {
                                            if (on_export_keys_result)
                                            {
                                                on_export_keys_result(result.ok, result.message);
                                            }
                                        });
                                });
                        }));
            }));
}

void SettingsController::import_room_keys()
{
    if (!show_open_file_dialog || !show_passphrase_prompt)
    {
        return;
    }

    show_open_file_dialog(guarded(
        [this](std::string path)
        {
            if (path.empty())
            {
                return;
            }

            show_passphrase_prompt(
                tk::tr("Import message keys"),
                guarded(
                    [this, path = std::move(path)](std::string passphrase) mutable
                    {
                        if (passphrase.empty())
                        {
                            return;
                        }

                        auto* c = client_;
                        run_async_(
                            [this, c, path = std::move(path), passphrase = std::move(passphrase),
                             owner = client_owner_, ui = ui_poster(post_to_ui_)]() mutable
                            {
                                if (!ui.owner_alive()) // owner gone before the job started
                                {
                                    return;
                                }
                                auto result = c ? c->import_room_keys(path, passphrase)
                                                : tesseract::Result{false, tk::tr("not logged in")};
                                ui(
                                    [this, result = std::move(result)]()
                                    {
                                        if (on_import_keys_result)
                                        {
                                            on_import_keys_result(result.ok, result.message);
                                        }
                                    });
                            });
                    }));
        }));
}

} // namespace tesseract
