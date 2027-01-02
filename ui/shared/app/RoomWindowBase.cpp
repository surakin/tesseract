#include "app/RoomWindowBase.h"
#include "app/ComposerPopups.h"
#include "views/PopoutRoomWidget.h"
#include "app/ShellBase.h"
#include "views/MediaViewerOverlay.h"

#include <algorithm>
#include <cmath>

namespace tesseract
{

RoomWindowBase::RoomWindowBase(ShellBase* shell, std::string room_id)
    : shell_(shell), room_id_(std::move(room_id))
{
    if (shell_)
    {
        // The account this pop-out acts for, for its whole lifetime.
        auto owner =
            shell_->pending_popout_owner_ ? shell_->pending_popout_owner_ : shell_->active_account_;
        if (owner)
        {
            owner_user_id_ = owner->user_id;
            owner_ = owner;
        }
    }
}

bool RoomWindowBase::close_media_viewer_if_open_()
{
    if (!media_viewer_ || !media_viewer_->is_open())
    {
        return false;
    }
    media_viewer_->close();
    media_viewer_->set_visible(false);
    request_relayout();
    return true;
}

RoomWindowBase::~RoomWindowBase()
{
    if (shell_)
    {
        // The shell's search state points at this window and its view.
        if (shell_->in_room_search_active_win_ == this)
        {
            shell_->in_room_search_clear_();
        }
        remove_popout_from_settings_();
        shell_->unregister_room_window_(this);
        shell_->release_room_subscription_(owner_.lock(), room_id_);
    }
}

void RoomWindowBase::set_window_minimized(bool minimized)
{
    if (auto* popout = pane_ ? pane_->popout_widget() : nullptr)
    {
        popout->set_window_minimized(minimized);
    }
}

void RoomWindowBase::init_pane_(tk::Host* host)
{
    RoomPane::Deps deps;
    deps.shell = shell_;
    deps.host = host;
    deps.owner = owner_;
    // Typing in a pop-out keeps you "Online" like typing in the main window.
    if (host)
    {
        host->set_on_user_activity(
            [shell = shell_]
            {
                shell->notify_user_activity_();
            });
    }
    deps.repaint = [this]
    {
        surface_repaint_();
    };
    deps.relayout = [this]
    {
        request_relayout();
    };
    deps.update_window_title = [this](const std::string& name)
    {
        update_window_title_(name);
    };
    // Leaving from a room's own pop-out closes that pop-out, regardless of
    // which room_id is reported (a pop-out only ever shows one room).
    deps.on_left_room = [this](const std::string&)
    {
        schedule_self_close_();
    };
    // Mirror the main window's search wiring (RoomPane::wire_room_view_'s
    // on_room_search_query), routing through the same ShellBase methods but
    // marking this pop-out's own window as the active search target so
    // ShellBase::in_room_search_navigate_ relayouts the right surface.
    deps.on_search_activated = [this]
    {
        shell_->in_room_search_active_win_ = this;
    };
    pane_ = std::make_unique<RoomPane>(std::move(deps), room_id_);
}

void RoomWindowBase::finish_init_()
{
    shell_->register_room_window_(this);
    shell_->acquire_room_subscription_(owner_.lock(), room_id_);
    pane_->finish_init();
}

void RoomWindowBase::on_gif_results(std::uint64_t request_id, std::vector<GifResult> results)
{
    if (auto* p = popups())
    {
        p->on_gif_results(request_id, std::move(results));
    }
}

void RoomWindowBase::on_gif_search_failed(std::uint64_t request_id, const std::string& message)
{
    if (auto* p = popups())
    {
        p->on_gif_search_failed(request_id, message);
    }
}

void RoomWindowBase::apply_theme_and_popups(const tk::Theme& t)
{
    apply_theme(t);
    if (auto* p = popups())
    {
        p->apply_theme(t);
    }
}

void RoomWindowBase::dismiss_room_popups_()
{
    if (room_view_)
    {
        room_view_->dismiss_popups();
    }
    if (auto* p = popups())
    {
        p->hide_all();
    }
}

void RoomWindowBase::repaint_anim_frame()
{
    // Repaint the room surface so inline animated media advances, and
    // invalidate the visible emoji/sticker pickers' image caches so animated
    // cells advance (the pickers paint inside this window's own surface).
    surface_repaint_();
    if (auto* p = popups())
    {
        p->repaint_anim_frame();
    }
    if (room_view_)
    {
        if (room_view_->emoji_picker_visible() && room_view_->emoji_picker())
        {
            room_view_->emoji_picker()->invalidate_image_cache();
        }
        if (room_view_->sticker_picker_visible() && room_view_->sticker_picker())
        {
            room_view_->sticker_picker()->invalidate_image_cache();
        }
    }
}

void RoomWindowBase::schedule_self_close_()
{
    // ~ShellBase destroys the pop-outs after the derived shell is gone, when
    // post_to_ui_ is pure virtual; the shell's own teardown closes them.
    if (!shell_ || shell_->tearing_down_)
    {
        return;
    }
    shell_->post_to_ui_(
        [shell = shell_, w = this]
        {
            shell->release_owned_window_(w);
        });
}

Settings::WindowGeometry RoomWindowBase::get_saved_popout_geometry_(int default_w,
                                                                    int default_h) const
{
    const auto& pops = Settings::instance().popout_windows;
    auto it = std::find_if(pops.begin(), pops.end(),
                           [this](const Settings::PopoutEntry& e)
                           {
                               return e.room_id == room_id_ &&
                                      (e.user_id.empty() || e.user_id == owner_user_id_);
                           });
    if (it == pops.end())
    {
        return {};
    }
    return ShellBase::clamp_to_screens_(it->geometry, default_w, default_h,
                                        shell_->get_screen_work_areas_());
}

Settings::WindowGeometry RoomWindowBase::get_saved_popout_geometry_(int default_w, int default_h,
                                                                    int target_dpi) const
{
    const auto& pops = Settings::instance().popout_windows;
    auto it = std::find_if(pops.begin(), pops.end(),
                           [this](const Settings::PopoutEntry& e)
                           {
                               return e.room_id == room_id_ &&
                                      (e.user_id.empty() || e.user_id == owner_user_id_);
                           });
    if (it == pops.end())
    {
        return {};
    }
    Settings::WindowGeometry g = it->geometry;
    if (g.valid && g.dpi > 0 && target_dpi > 0 && target_dpi != g.dpi)
    {
        const double s = static_cast<double>(target_dpi) / static_cast<double>(g.dpi);
        g.w = static_cast<int>(std::lround(g.w * s));
        g.h = static_cast<int>(std::lround(g.h * s));
    }
    return ShellBase::clamp_to_screens_(g, default_w, default_h, shell_->get_screen_work_areas_());
}

void RoomWindowBase::save_popout_geometry_(int x, int y, int w, int h, int dpi)
{
    auto& pops = Settings::instance().popout_windows;
    auto it = std::find_if(pops.begin(), pops.end(),
                           [this](const Settings::PopoutEntry& e)
                           {
                               return e.room_id == room_id_ &&
                                      (e.user_id.empty() || e.user_id == owner_user_id_);
                           });
    Settings::WindowGeometry geom;
    geom.x = x;
    geom.y = y;
    geom.w = w;
    geom.h = h;
    geom.dpi = dpi;
    geom.valid = (w > 0 && h > 0);
    if (it != pops.end())
    {
        it->geometry = geom;
    }
    else
    {
        Settings::PopoutEntry e;
        e.room_id = room_id_;
        e.geometry = geom;
        pops.push_back(std::move(e));
    }
    if (shell_)
    {
        shell_->save_settings_debounced_();
    }
}

void RoomWindowBase::save_popout_maximized_()
{
    for (auto& e : Settings::instance().popout_windows)
    {
        if (e.room_id == room_id_ && (e.user_id.empty() || e.user_id == owner_user_id_) &&
            !e.geometry.maximized)
        {
            e.geometry.maximized = true;
            if (shell_)
            {
                shell_->save_settings_debounced_();
            }
        }
    }
}

void RoomWindowBase::remove_popout_from_settings_()
{
    auto& pops = Settings::instance().popout_windows;
    auto it = std::find_if(pops.begin(), pops.end(),
                           [this](const Settings::PopoutEntry& e)
                           {
                               return e.room_id == room_id_ &&
                                      (e.user_id.empty() || e.user_id == owner_user_id_);
                           });
    if (it != pops.end())
    {
        pops.erase(it);
        if (shell_)
        {
            shell_->save_settings_debounced_();
        }
    }
}

} // namespace tesseract
