#pragma once

// Qt6 host. The Surface is a regular QWidget that owns:
//   - the root tk::Widget tree (mounted via host().set_root())
//   - a QPainter-backed tk::Canvas for each paintEvent
//   - the QtFactory used to decode images + build text layouts
//   - native QLineEdit overlays produced by tk::NativeTextField
//
// Embed Surface in your normal Qt UI; everything inside it paints
// through the shared toolkit.

#include "canvas.h"
#include "host.h"
#include "surface.h"
#include "theme.h"
#include "widget.h"

#include <QtCore/QString>
#include <QtWidgets/QWidget>

#include <memory>

namespace tk
{
class AnimImageCache;
}

namespace tesseract::platform
{
class WaylandPointerLock;
}

namespace tk::qt6
{

// Deletes the Wayland pointer lock. Defined in host_qt.cpp, where the lock's type is complete when
// the build has it, so this header (and every file that includes it) needs no complete type.
struct WaylandLockDeleter
{
    void operator()(tesseract::platform::WaylandPointerLock* lock) const;
};

class Host;

// Stylesheet for a plain native QMenu (right-click context menus that are
// not routed through the shared PopupSurfaceHandle mechanism, e.g. the
// message "Copy" menu and the user-info panel context menu) so they follow the app's selected theme
// instead of falling back to the OS/native Qt style default.
QString build_menu_qss(const Theme& t);

class Surface : public QWidget, public tk::SurfaceBase
{
public:
    explicit Surface(const Theme& theme = Theme::light(), QWidget* parent = nullptr,
                     bool transparent = false);
    ~Surface() override;

    // Hides the cursor and keeps it here, then reports relative motion to the host (see
    // tk::Host::lock_pointer). On Wayland through the pointer-constraints protocol; elsewhere by
    // recentring the cursor after each move. False when neither works.
    bool set_pointer_locked(bool locked);

    tk::Host& host() override;
    CanvasFactory& factory() override;
    const tk::Theme& theme() const override;

    // Mount the root widget. Triggers an immediate measure + arrange
    // against the current widget bounds, plus a repaint.
    void set_root(std::unique_ptr<Widget> root) override;
    Widget* root() const override;

    // Re-run measure + arrange on the existing root + repaint. Call
    // after mutating widget state in a way that affects layout (showing
    // / hiding children, replacing labels with very different lengths,
    // …). resizeEvent already does this automatically.
    void relayout() override;
    void set_theme(const Theme& t) override;

    // Pushes `scale` through the whole widget tree via
    // Widget::apply_scale_change() (see widget.h) — called from event()
    // below when Qt reports a devicePixelRatio/screen change, so
    // native-control image captures (tk::NativeTextField/NativeTextArea)
    // don't stay stale/blurry.
    void apply_scale_change(float scale) override;

    // A popup surface never takes Qt keyboard focus on click: the widget that
    // opened it (a picker's text field, the composer) keeps focus, so pressing
    // inside the popup — a scrollbar drag, a row — doesn't blur and dismiss it.
    void set_takes_focus_on_click(bool takes)
    {
        takes_focus_on_click_ = takes;
    }

    // Fired at the tail of apply_scale_change() above, with the new scale.
    // Lets integration code (the owning shell) track the display's current
    // scale — see ShellBase::set_current_scale_()'s doc comment — without
    // needing its own separate DPI-change plumbing.
    void set_on_scale_changed(std::function<void(float)> cb) override;

    // Animated-image partial repaints. Point the surface at the shell's
    // animation cache once at setup; then call update_anim_regions() from the
    // animation timer instead of update() to invalidate only the rects where
    // animated images were drawn on the last paint.
    void set_anim_cache(const AnimImageCache* cache) override;
    void update_anim_regions() override;

    // Called at the tail of every relayout, additive — for a subsystem such as
    // the accessibility bridge that must follow layout changes.
    void add_layout_listener(std::function<void()> cb) override;

    // Called when a drop fails because the file could not be read.
    void set_on_file_drop_error(FileDropErrorHandler cb) override;
    // Passes a dropped or pasted file's problem to that handler.
    void report_file_error(const std::string& message);

protected:
    // Qt's own QWidget::event() intercepts Key_Tab/Key_Backtab for its
    // built-in focus-chain traversal *before* keyPressEvent ever runs
    // whenever this widget itself holds real Qt focus (which it does
    // whenever tk-level focus is on a plain canvas widget with no native
    // control of its own — see Host::claim_native_focus_container_). Mirrors
    // NavLineEdit::event()'s identical override in host_qt.cpp: intercept
    // Tab/Backtab here and forward to our own dispatch so it keeps landing
    // in Host::dispatch_key_down instead of Qt silently moving real focus
    // to whatever's next in Qt's *own* native tab-chain (the handful of
    // real QLineEdit/QTextEdit widgets embedded in this surface).
    bool event(QEvent*) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    // Connects QWindow::screenChanged the first time this widget has a
    // window handle — defensive redundancy alongside event()'s
    // QEvent::DevicePixelRatioChange handling (Qt >= 6.6 only), since a
    // window moving between screens is the scenario a scale change most
    // often comes from, and the only one caught pre-6.6.
    void showEvent(QShowEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void keyPressEvent(QKeyEvent*) override;
    void keyReleaseEvent(QKeyEvent*) override;
    void focusOutEvent(QFocusEvent*) override;
    void wheelEvent(QWheelEvent*) override;
    void leaveEvent(QEvent*) override;
    void dragEnterEvent(QDragEnterEvent*) override;
    void dragMoveEvent(QDragMoveEvent*) override;
    void dragLeaveEvent(QDragLeaveEvent*) override;
    void dropEvent(QDropEvent*) override;

private:
    std::unique_ptr<Host> host_;
    FileDropErrorHandler on_file_drop_error_;
    bool screen_changed_connected_ = false;
    bool takes_focus_on_click_ = true;
    bool pointer_locked_ = false;
    QPoint lock_center_; // widget coordinates, the recentring spot
    std::unique_ptr<tesseract::platform::WaylandPointerLock, WaylandLockDeleter>
        wayland_lock_; // set when the Wayland protocol holds the lock
    std::function<void(float)> on_scale_changed_;
};

} // namespace tk::qt6
