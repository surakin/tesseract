#include "RoomWindow.h"
#include "MainWindow.h"
#include "app/ComposerPopups.h"
#include "tk/i18n.h"
#include "views/EmojiPicker.h"
#include "views/media_viewer_items.h"
#include "views/PopoutRoomWidget.h"
#include "views/StickerPicker.h"

#include <tesseract/client.h>
#include <tesseract/image_pack.h>
#include <tesseract/settings.h>

#include <string_view>

namespace gtk4
{

RoomWindow::RoomWindow(MainWindow* parent_shell, const std::string& room_id)
    : tesseract::RoomWindowBase(parent_shell, room_id), parent_shell_(parent_shell)
{
    window_ = GTK_WINDOW(gtk_window_new());
    gtk_widget_set_size_request(GTK_WIDGET(window_),
                                static_cast<int>(tesseract::visual::kMinWindowWidth),
                                static_cast<int>(tesseract::visual::kMinWindowHeight));
    // Associate with the GtkApplication so this is a proper application window.
    // Without it, a bare gtk_window_new() pop-out mis-routes popover keyboard
    // grabs — the composer stops receiving keys while any popup is open even
    // though it keeps focus (cursor still blinks). The main window works
    // because it is a gtk_application_window_new().
    if (parent_shell_ && parent_shell_->application())
    {
        gtk_window_set_application(window_, parent_shell_->application());
    }
    gtk_window_set_title(window_, room_id.c_str());

    // Apply saved size (GTK4/Wayland: position is compositor-managed).
    {
        const auto saved = get_saved_popout_geometry_(800, 600);
        gtk_window_set_default_size(window_, saved.valid ? saved.w : 800,
                                    saved.valid ? saved.h : 600);
    }

    // Save popout window size to Settings whenever the user resizes it.
    // Also the only per-window resize hook GTK4 offers with app context, so
    // it doubles as the popup-dismiss hook: a popup's screen position is
    // captured once when it opens and never recomputed, so leaving one open
    // across a resize would strand it away from whatever control anchored it.
    g_signal_connect(window_, "notify::default-width",
                     G_CALLBACK(+[](GObject* /*obj*/, GParamSpec* /*ps*/, gpointer data)
                                {
                                    auto* self = static_cast<RoomWindow*>(data);
                                    int w = 0;
                                    int h = 0;
                                    gtk_window_get_default_size(self->window_, &w, &h);
                                    self->save_popout_geometry_(0, 0, w, h);
                                    self->dismiss_popups_on_resize_();
                                }),
                     this);
    g_signal_connect(window_, "notify::default-height",
                     G_CALLBACK(+[](GObject* /*obj*/, GParamSpec* /*ps*/, gpointer data)
                                {
                                    auto* self = static_cast<RoomWindow*>(data);
                                    int w = 0;
                                    int h = 0;
                                    gtk_window_get_default_size(self->window_, &w, &h);
                                    self->save_popout_geometry_(0, 0, w, h);
                                    self->dismiss_popups_on_resize_();
                                }),
                     this);

    surface_ = std::make_unique<tk::gtk4::Surface>(tk::Theme::light());
    gtk_window_set_child(window_, surface_->widget());

    auto room_widget =
        tk::create_root_widget<tesseract::views::PopoutRoomWidget>(&surface_->host());
    room_view_ = room_widget->room_view();
    media_viewer_ = room_widget->media_viewer();
    forward_picker_widget_ = room_widget->forward_picker();
    room_media_view_widget_ = room_widget->room_media_view();
    room_widget->on_layout_changed = [this]
    {
        if (surface_)
        {
            surface_->relayout();
        }
    };
    surface_->set_root(std::move(room_widget));

    // ── Shared per-room wiring, via RoomPane ──────────────────────────────
    init_pane_(&surface_->host());
    pane_->attach({
        .room_view = room_view_,
        .media_viewer = media_viewer_,
        .forward_picker = forward_picker_widget_,
        .room_media_view = room_media_view_widget_,
        .focus_forward_picker_field =
            [this]
        {
            if (!forward_picker_widget_)
            {
                return;
            }
            if (auto* f = forward_picker_widget_->search_field())
            {
                f->set_text("");
                f->set_focused(true);
            }
        },
        .hide_forward_picker_field =
            [this]
        {
            if (forward_picker_widget_)
            {
                if (auto* f = forward_picker_widget_->search_field())
                {
                    f->set_visible(false);
                }
            }
        },
    });

    // ── Video player for this window's media viewer ─────────────────
    if (auto player = surface_->host().make_video_player())
    {
        media_viewer_->set_video_player(std::move(player));
    }

    // Inline autoplay video/GIF in the timeline (separate from the lightbox
    // player above — MessageListView falls back to a static thumbnail unless
    // both of these are set).
    room_view_->set_video_player_factory(
        [this]()
        {
            return surface_->host().make_video_player();
        });
    room_view_->set_video_fetch_provider(
        [this](const std::string& src, std::function<void(std::vector<std::uint8_t>)> on_ready)
        {
            pane_->fetch_source_bytes_(src, std::move(on_ready));
        });

    // ── Media save dialog ─────────────────────────────────────────────────
    pane_->install_media_viewer_save_(
        [this](const tesseract::views::MediaSaveSpec& spec, std::function<void(std::string)> done)
        {
            GtkFileDialog* dlg = gtk_file_dialog_new();
            gtk_file_dialog_set_title(dlg, spec.title.c_str());
            gtk_file_dialog_set_initial_name(dlg, spec.suggested_name.c_str());
            auto* ctx = new std::function<void(std::string)>(std::move(done));
            gtk_file_dialog_save(
                dlg, GTK_WINDOW(window_), nullptr,
                +[](GObject* dialog_obj, GAsyncResult* res, gpointer p)
                {
                    auto* done_fn = static_cast<std::function<void(std::string)>*>(p);
                    GError* err = nullptr;
                    GFile* gf = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(dialog_obj), res, &err);
                    if (gf)
                    {
                        char* cpath = g_file_get_path(gf);
                        std::string dest(cpath ? cpath : "");
                        g_free(cpath);
                        g_object_unref(gf);
                        (*done_fn)(std::move(dest));
                    }
                    if (err)
                    {
                        g_error_free(err);
                    }
                    delete done_fn;
                },
                ctx);
            g_object_unref(dlg);
        });

    // Full-screen toggle acts on this pop-out window.
    const auto set_fs = [this](bool on)
    {
        if (!window_)
        {
            return;
        }
        if (on)
        {
            gtk_window_fullscreen(window_);
        }
        else
        {
            gtk_window_unfullscreen(window_);
        }
    };
    media_viewer_->on_request_fullscreen = set_fs;

    // ── Surface-bound providers (need this shell's own surface_) ─────────
    room_view_->set_audio_player_factory(
        [this]()
        {
            return surface_->host().make_audio_player();
        });

    // Drag-and-drop file ingest is now tree-dispatched automatically (see
    // Host::ingest_native_file_drop -> Host::dispatch_file_drop);
    // RoomView::on_file_drop routes into this window's compose bar via the
    // provider fields wired in wire_room_view_. Pop-outs never open their
    // RoomSettingsView, so it's always invisible and never claims a drop
    // ahead of the compose bar.
    surface_->set_on_file_drop_error(
        [this](std::string reason)
        {
            pane_->shell_show_status_message_(std::move(reason));
        });

    room_view_->set_post_delayed(
        [this](int ms, std::function<void()> fn)
        {
            if (surface_)
            {
                surface_->host().post_delayed(ms, std::move(fn));
            }
        });
    room_view_->on_layout_changed = [this]
    {
        if (surface_)
        {
            surface_->relayout();
        }
    };
    room_view_->on_set_clipboard = [this](std::string_view t)
    {
        if (surface_)
        {
            surface_->host().set_clipboard_text(t);
        }
    };
    room_view_->on_selection_started = [this]()
    {
        if (surface_)
        {
            surface_->host().release_focus_to_canvas();
        }
    };
    room_view_->on_show_copy_menu = [this]()
    {
        // Rebuilt per show: the label is "Copy" or "Copy link" depending on
        // what was right-clicked, and a GMenu label is fixed at build.
        if (copy_ctx_menu_)
        {
            gtk_widget_unparent(copy_ctx_menu_);
            copy_ctx_menu_ = nullptr;
        }
        {
            GMenu* menu = g_menu_new();
            g_menu_append(menu, room_view_->copy_menu_label().c_str(), "copy-sel.copy");
            copy_ctx_menu_ = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
            gtk_popover_set_has_arrow(GTK_POPOVER(copy_ctx_menu_), FALSE);
            gtk_widget_set_parent(copy_ctx_menu_, surface_->widget());
            g_object_unref(menu);
            copy_ctx_actions_ = g_simple_action_group_new();
            GSimpleAction* act = g_simple_action_new("copy", nullptr);
            g_signal_connect(act, "activate", G_CALLBACK(on_copy_action_), this);
            g_action_map_add_action(G_ACTION_MAP(copy_ctx_actions_), G_ACTION(act));
            g_object_unref(act);
            gtk_widget_insert_action_group(surface_->widget(), "copy-sel",
                                           G_ACTION_GROUP(copy_ctx_actions_));
            g_object_unref(copy_ctx_actions_); // the widget holds it
        }
        GtkWidget* w = surface_->widget();
        GdkDisplay* dpy = gtk_widget_get_display(w);
        GdkSeat* seat = gdk_display_get_default_seat(dpy);
        GdkDevice* ptr = gdk_seat_get_pointer(seat);
        GdkSurface* surf = gtk_native_get_surface(GTK_NATIVE(gtk_widget_get_native(w)));
        double sx = 0, sy = 0;
        if (surf)
        {
            gdk_surface_get_device_position(surf, ptr, &sx, &sy, nullptr);
        }
        graphene_point_t pt_in{static_cast<float>(sx), static_cast<float>(sy)};
        graphene_point_t pt_out{};
        if (!gtk_widget_compute_point(GTK_WIDGET(gtk_widget_get_native(w)), w, &pt_in, &pt_out))
        {
            pt_out = {};
        }
        GdkRectangle r{static_cast<int>(pt_out.x), static_cast<int>(pt_out.y), 1, 1};
        gtk_popover_set_pointing_to(GTK_POPOVER(copy_ctx_menu_), &r);
        gtk_popover_popup(GTK_POPOVER(copy_ctx_menu_));
    };

    // ── Compose text area (self-owned) + composer popups ─────────────────
    room_text_area_ = room_view_->compose_bar()->text_area();
    popups_ = std::make_unique<tesseract::ComposerPopups>(surface_->host(), room_text_area_,
                                                          pane_.get(), room_view_);

    // Per-room "find in conversation" — search field is self-owned; only the
    // shell-level Up/Down/Escape nav needs wiring here (on_close is already
    // wired internally by RoomView's own constructor).
    if (room_view_)
    {
        if (auto* bar = room_view_->room_search_bar())
        {
            if (auto* rif = bar->search_field())
            {
                rif->push_popup_nav(
                    [this](tk::NavKey nk) -> bool
                    {
                        if (!room_view_ || !room_view_->room_search_open())
                        {
                            return false;
                        }
                        switch (nk)
                        {
                        case tk::NavKey::Up:
                            if (room_view_->on_room_search_navigate)
                            {
                                room_view_->on_room_search_navigate(-1);
                            }
                            return true;
                        case tk::NavKey::Down:
                            if (room_view_->on_room_search_navigate)
                            {
                                room_view_->on_room_search_navigate(+1);
                            }
                            return true;
                        case tk::NavKey::Escape:
                            room_view_->close_room_search();
                            return true;
                        default:
                            return false;
                        }
                    });
            }
        }
    }

    // Forward-message picker — search field is self-owned; only the
    // shell-level Up/Down/Escape nav needs wiring here.
    if (forward_picker_widget_)
    {
        if (auto* fpf = forward_picker_widget_->search_field())
        {
            fpf->push_popup_nav(
                [this](tk::NavKey nk) -> bool
                {
                    if (!forward_picker_widget_ || !forward_picker_widget_->is_open())
                    {
                        return false;
                    }
                    switch (nk)
                    {
                    case tk::NavKey::Up:
                        forward_picker_widget_->move_selection(-1);
                        if (surface_)
                        {
                            surface_->relayout();
                        }
                        return true;
                    case tk::NavKey::Down:
                        forward_picker_widget_->move_selection(+1);
                        if (surface_)
                        {
                            surface_->relayout();
                        }
                        return true;
                    case tk::NavKey::Escape:
                        forward_picker_widget_->close();
                        return true;
                    default:
                        return false;
                    }
                });
        }
    }

    room_view_->on_link_hovered = [this](const std::string& url)
    {
        using HC = tesseract::views::MessageListView::HoverCursor;
        const HC hc = tesseract::views::MessageListView::hover_cursor_for(url);
        gtk_widget_set_cursor_from_name(surface_->widget(), hc == HC::Text      ? "text"
                                                            : hc == HC::Pointer ? "pointer"
                                                                                : "default");
    };

    // "destroy" fires when the GtkWindow is destroyed (user clicks X or
    // gtk_window_destroy is called). At that point the GtkWidget tree is
    // already gone; schedule the C++ object deletion for next idle.
    g_signal_connect(window_, "destroy", G_CALLBACK(on_destroy_), this);

    // The GdkToplevel, whose state has the minimised bit, exists once the
    // window is realized.
    g_signal_connect(window_, "realize",
                     G_CALLBACK(+[](GtkWidget* w, gpointer self)
                                {
                                    auto* surf = gtk_native_get_surface(GTK_NATIVE(w));
                                    if (surf)
                                    {
                                        g_signal_connect(surf, "notify::state",
                                                         G_CALLBACK(on_toplevel_state_), self);
                                    }
                                }),
                     this);

    // Escape key: close open viewer overlays regardless of focused widget.
    {
        GtkEventController* key_ctl = gtk_event_controller_key_new();
        g_signal_connect(key_ctl, "key-pressed", G_CALLBACK(on_key_pressed_), this);
        gtk_widget_add_controller(GTK_WIDGET(window_), key_ctl);
    }

    // Ctrl+K opens the quick switcher on the main window. A global-scope
    // shortcut controller fires even while the compose entry holds focus; the
    // switcher widget lives in the main window, so we route there and raise it.
    {
        GtkEventController* sc = gtk_shortcut_controller_new();
        gtk_shortcut_controller_set_scope(GTK_SHORTCUT_CONTROLLER(sc), GTK_SHORTCUT_SCOPE_GLOBAL);
        GtkShortcut* shortcut =
            gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_k, GDK_CONTROL_MASK),
                             gtk_callback_action_new(on_quick_switch_shortcut_, this, nullptr));
        gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(sc), shortcut);
        gtk_widget_add_controller(GTK_WIDGET(window_), sc);
    }

    gtk_window_present(window_);
    finish_init_();
}

RoomWindow::~RoomWindow()
{
    if (window_)
    {
        // A popover parented to the surface must leave before the surface.
        if (copy_ctx_menu_)
        {
            gtk_widget_unparent(copy_ctx_menu_);
            copy_ctx_menu_ = nullptr;
        }
        g_signal_handlers_disconnect_by_data(window_, this);
        if (auto* surf = gtk_native_get_surface(GTK_NATIVE(window_)))
        {
            g_signal_handlers_disconnect_by_data(surf, this);
        }
        gtk_window_destroy(window_);
        window_ = nullptr;
    }
}

// static
void RoomWindow::on_copy_action_(GSimpleAction* /*action*/, GVariant* /*parameter*/, gpointer self)
{
    auto* w = static_cast<RoomWindow*>(self);
    if (w->room_view_)
    {
        w->room_view_->copy_context_menu_target();
    }
}

// static
void RoomWindow::on_toplevel_state_(GdkToplevel* toplevel, GParamSpec*, gpointer self)
{
    const bool minimized = gdk_toplevel_get_state(toplevel) & GDK_TOPLEVEL_STATE_MINIMIZED;
    static_cast<RoomWindow*>(self)->set_window_minimized(minimized);
}

// static
void RoomWindow::on_destroy_(GtkWidget* /*widget*/, gpointer self)
{
    auto* w = static_cast<RoomWindow*>(self);
    w->window_ = nullptr; // already destroyed; prevent double-destroy in dtor
    w->schedule_self_close_();
}

// static
gboolean RoomWindow::on_key_pressed_(GtkEventControllerKey*, guint keyval, guint,
                                     GdkModifierType /*state*/, gpointer self)
{
    auto* w = static_cast<RoomWindow*>(self);
    if (keyval == GDK_KEY_Escape)
    {
        if (w->room_view_ && w->room_view_->room_search_open())
        {
            w->room_view_->close_room_search();
            return TRUE;
        }
        if (w->close_media_viewer_if_open_())
        {
            return TRUE;
        }
    }
    return FALSE;
}

// static
gboolean RoomWindow::on_quick_switch_shortcut_(GtkWidget*, GVariant*, gpointer self)
{
    auto* w = static_cast<RoomWindow*>(self);
    if (w->parent_shell_)
    {
        w->parent_shell_->request_quick_switch_from_popout();
    }
    return TRUE;
}

void RoomWindow::bring_to_front()
{
    if (window_)
    {
        gtk_window_present(window_);
    }
}

void RoomWindow::close_window()
{
    if (window_)
    {
        gtk_window_destroy(window_);
    }
}

void RoomWindow::request_relayout()
{
    if (surface_)
    {
        surface_->relayout();
    }
}

void RoomWindow::update_window_title_(const std::string& name)
{
    if (window_)
    {
        gtk_window_set_title(window_, name.c_str());
    }
}

void RoomWindow::apply_theme(const tk::Theme& t)
{
    if (surface_)
    {
        surface_->set_theme(t);
        surface_->root()->apply_theme(t);
    }
    if (popups_)
    {
        popups_->apply_theme(t);
    }
}

void RoomWindow::apply_scale_change(float scale)
{
    if (surface_)
    {
        surface_->apply_scale_change(scale);
    }
}

void RoomWindow::dismiss_popups_on_resize_()
{
    if (surface_)
    {
        surface_->host().dismiss_active_popup();
    }
    if (room_view_)
    {
        room_view_->dismiss_popups();
    }
    if (popups_)
    {
        popups_->hide_all();
    }
}

void RoomWindow::on_gif_results(std::uint64_t request_id, std::vector<tesseract::GifResult> results)
{
    if (popups_)
    {
        popups_->on_gif_results(request_id, std::move(results));
    }
}

void RoomWindow::on_gif_search_failed(std::uint64_t request_id, const std::string& message)
{
    if (popups_)
    {
        popups_->on_gif_search_failed(request_id, message);
    }
}

void RoomWindow::surface_repaint_()
{
    if (surface_)
    {
        // widget() is the overlay, and queuing it redraws no child.
        surface_->host().request_repaint();
    }
}

void RoomWindow::repaint_anim_frame()
{
    RoomWindowBase::repaint_anim_frame();
    if (popups_)
    {
        popups_->repaint_anim_frame();
    }
}

// ---------------------------------------------------------------------------

tesseract::RoomWindowBase* MainWindow::create_secondary_room_window_(const std::string& room_id)
{
    return new RoomWindow(this, room_id);
}

} // namespace gtk4
