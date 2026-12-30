#include "CallWindow.h"
#include "MainWindow.h"

#include "tk/i18n.h"
#include "views/CallOverlayWidget.h"

namespace gtk4
{

CallWindow::CallWindow(MainWindow* parent_shell) : tesseract::CallWindowBase(parent_shell)
{
    window_ = GTK_WINDOW(gtk_window_new());
    gtk_widget_set_size_request(GTK_WIDGET(window_),
                                static_cast<int>(tesseract::visual::kMinCallWindowWidth),
                                static_cast<int>(tesseract::visual::kMinCallWindowHeight));

    // Associate with the GtkApplication so this is a proper application window,
    // matching the approach used by RoomWindow to avoid keyboard-grab issues.
    if (parent_shell && parent_shell->application())
    {
        gtk_window_set_application(window_, parent_shell->application());
    }

    gtk_window_set_title(window_, tk::tr("Call").c_str());
    gtk_window_set_default_size(window_, 640, 480);

    surface_ = std::make_unique<tk::gtk4::Surface>(tk::Theme::light());
    gtk_window_set_child(window_, surface_->widget());

    // Created with the host: without one, join/leave are never announced.
    auto overlay = tk::create_root_widget<tesseract::views::CallOverlayWidget>(&surface_->host());
    call_overlay_widget_ = overlay.get();
    surface_->set_root(std::move(overlay));

    g_signal_connect(window_, "destroy", G_CALLBACK(on_destroy_), this);

    gtk_window_present(window_);
}

CallWindow::~CallWindow()
{
    if (window_)
    {
        gtk_window_destroy(window_);
    }
}

// static
void CallWindow::on_destroy_(GtkWidget* /*widget*/, gpointer self)
{
    auto* w = static_cast<CallWindow*>(self);
    w->window_ = nullptr; // already destroyed; prevent double-destroy in dtor
    if (w->on_window_closed)
    {
        w->on_window_closed();
    }
}

// ---------------------------------------------------------------------------

void CallWindow::bring_to_front()
{
    if (window_)
    {
        gtk_window_present(window_);
    }
}

void CallWindow::close_window()
{
    if (window_)
    {
        gtk_window_destroy(window_);
    }
}

void CallWindow::apply_theme(const tk::Theme& t)
{
    if (surface_)
    {
        surface_->set_theme(t);
        surface_->root()->apply_theme(t);
    }
}

void CallWindow::apply_scale_change(float scale)
{
    if (surface_)
    {
        surface_->apply_scale_change(scale);
    }
}

void CallWindow::request_relayout()
{
    if (surface_)
    {
        surface_->relayout();
    }
}

void CallWindow::request_repaint()
{
    if (surface_)
    {
        surface_->host().request_repaint();
    }
}

} // namespace gtk4
