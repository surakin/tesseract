#include "host_qt.h"
#include "qt_text_insert.h"
#if defined(HAVE_POINTER_LOCK) && defined(TESSERACT_WAYLAND_POINTER_LOCK)
#define TESSERACT_QT_WAYLAND_LOCK 1
#include "platform/linux/wayland_pointer_lock.h"
#include <qpa/qplatformnativeinterface.h>
#endif
#include "anim_image_cache.h"
#include "canvas_qpainter.h"
#include "emoji_support.h"
#include "controls.h"
#include "pill.h"
#include "pixmap_cache.h"
#include "qt_accessible.h"
#include "emoji_segmentation.h"
#include "tk/image_sniff.h"
#include "platform/linux/kio_fuse.h"
#include "tk/i18n.h"

#include <tesseract/settings.h>

#include <cmath>
#include <optional>
#include <span>

#include <QPainter>
#include <QtCore/QDebug>
#include <QtCore/QHash>
#include <QtGui/QFontDatabase>
#include <QtCore/QObject>
#include <QtCore/QPointer>
#include <QtCore/QSet>
#include <QtCore/QString>
#include <QtCore/QTextBoundaryFinder>
#include <QtCore/QTimer>
#include <QtGui/QContextMenuEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPaintEvent>
#include <QtGui/QResizeEvent>
#include <QtGui/QWheelEvent>
#include <QtGui/QScreen>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMenu>
#include <QtWidgets/QProxyStyle>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QTextEdit>
#include <QVBoxLayout>
#include <QtGui/QTextDocument>
#include <QtGui/QTextBlock>
#include <QtGui/QTextCursor>
#include <QtGui/QTextFormat>
#include <QtGui/QFont>
#include <QtGui/QFontMetrics>
#include <QtGui/QFontMetricsF>
#include <QtGui/QKeyEvent>
#include <QtGui/QFocusEvent>
#include <QtGui/QImage>
#include <QtGui/QImageReader>
#include <QtGui/QKeySequence>
#include <QtGui/QSyntaxHighlighter>
#include <QtGui/QImageWriter>
#include <QtCore/QBuffer>
#include <QtCore/QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QList>
#include <QtCore/QMimeData>
#include <QtCore/QMimeDatabase>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QGuiApplication>
#include <QtGui/QDragEnterEvent>
#include <QtGui/QDragMoveEvent>
#include <QtGui/QDropEvent>
#include <QMediaDevices>
#include <QAudioDevice>
#include <QtNetwork/QNetworkInformation>
#include <utility>

#include "platform/linux/gst_device_listing.h"

namespace tk::qt6
{

void WaylandLockDeleter::operator()(tesseract::platform::WaylandPointerLock* lock) const
{
#ifdef TESSERACT_QT_WAYLAND_LOCK
    delete lock;
#else
    (void)lock; // never set without the Wayland protocol
#endif
}

// ─────────────────────────────────────────────────────────────────────────
//  QtNativeTextField — QLineEdit-backed NativeTextField
// ─────────────────────────────────────────────────────────────────────────
//
// One per make_text_field() call. The QLineEdit is parented to the
// Surface so it paints on top of the canvas. We use QPointer to handle
// the case where the Surface tears down before the NativeTextField does.

// QLineEdit subclass that forwards Up / Down / Escape to a popup the field
// drives (the Ctrl+K quick switcher) before falling back to default handling.
// QLineEdit has no setCursorWidth() (unlike QTextEdit), so the only way to
// keep its native caret out of the offscreen capture — the caret is
// canvas-owned, see QtNativeTextField::caret_rect()/caret_blink_visible() — is
// to zero PM_TextCursorWidth for that one widget via a private proxy style.
class ZeroCaretProxyStyle : public QProxyStyle
{
public:
    int pixelMetric(PixelMetric metric, const QStyleOption* option = nullptr,
                    const QWidget* widget = nullptr) const override
    {
        if (metric == PM_TextCursorWidth)
        {
            return 0;
        }
        return QProxyStyle::pixelMetric(metric, option, widget);
    }
};

// Qt's Backspace deletes one codepoint (QTextCursor::deletePreviousChar,
// QWidgetLineControl::backspace), so on 👍🏽 it removes the skin tone and
// leaves 👍, and on ❤️ it removes only the invisible VS16. GTK4/AppKit delete
// the whole emoji. Returns the start of the grapheme cluster ending at `pos`
// in `text` when that cluster is an emoji, else -1 (leave it to Qt).
int emoji_cluster_start_before(const QString& text, int pos)
{
    if (pos <= 0 || pos > text.size())
    {
        return -1;
    }
    QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
    finder.setPosition(pos);
    const qsizetype start = finder.toPreviousBoundary();
    if (start < 0 || start >= pos)
    {
        return -1;
    }
    const QByteArray cluster = text.mid(start, pos - start).toUtf8();
    if (!is_emoji_cluster(std::string_view(cluster.constData(), cluster.size())))
    {
        return -1;
    }
    return static_cast<int>(start);
}

// Plain Backspace (Shift is ignored, as Qt does); Ctrl/Alt+Backspace delete
// words and stay with Qt.
bool is_plain_backspace(const QKeyEvent* e)
{
    return e->key() == Qt::Key_Backspace &&
           !(e->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier));
}

class NavLineEdit : public QLineEdit
{
public:
    using QLineEdit::QLineEdit;

    // QLineEdit::cursorRect() is protected — re-expose it for the
    // canvas-owned caret (see QtNativeTextField::caret_rect()).
    QRect caret_rect_local() const
    {
        return cursorRect();
    }

    std::function<bool(NavKey)> popup_nav_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
    // Canvas-drawn-text spike (see QtNativeTextField::rendered_image()):
    // fired on every focus change IN ADDITION to on_focus_changed_ above —
    // kept separate since that slot is owned by the tk::TextField caller
    // and must not be clobbered. Used internally to drive the caret-blink
    // re-render timer.
    std::function<void(bool)> on_focus_changed_internal_;
    // Set by QtNativeTextField::refresh_image() around render(); outside a
    // capture the edit paints nothing (see QtNativeTextField's constructor).
    bool capturing_ = false;

protected:
    // Qt's own QWidget::event() intercepts Key_Tab/Key_Backtab for its
    // built-in focus-chain traversal *before* keyPressEvent ever runs, so
    // forwarding Tab/Shift-Tab to popup_nav_ has to happen here rather than
    // in keyPressEvent below (which never sees those two keys at all).
    bool event(QEvent* e) override
    {
        if (popup_nav_ && e->type() == QEvent::KeyPress)
        {
            auto* ke = static_cast<QKeyEvent*>(e);
            if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab)
            {
                NavKey nk = (ke->key() == Qt::Key_Tab) ? NavKey::Tab : NavKey::ShiftTab;
                auto nav = popup_nav_;
                if (nav && nav(nk))
                {
                    e->accept();
                    return true;
                }
            }
        }
        return QLineEdit::event(e);
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        if (popup_nav_)
        {
            NavKey nk{};
            bool is_nav = true;
            if (e->key() == Qt::Key_Up)
            {
                nk = NavKey::Up;
            }
            else if (e->key() == Qt::Key_Down)
            {
                nk = NavKey::Down;
            }
            else if (e->key() == Qt::Key_Escape)
            {
                nk = NavKey::Escape;
            }
            else
            {
                is_nav = false;
            }
            auto nav = popup_nav_;
            if (is_nav && nav && nav(nk))
            {
                e->accept();
                return;
            }
        }
        if (is_plain_backspace(e) && !isReadOnly() && !hasSelectedText())
        {
            const int pos = cursorPosition();
            const int start = emoji_cluster_start_before(text(), pos);
            if (start >= 0)
            {
                setSelection(start, pos - start);
                del();
                e->accept();
                return;
            }
        }
        QLineEdit::keyPressEvent(e);
    }

    void paintEvent(QPaintEvent* e) override
    {
        if (capturing_)
        {
            QLineEdit::paintEvent(e);
        }
    }

    void focusInEvent(QFocusEvent* e) override
    {
        QLineEdit::focusInEvent(e);
        if (on_focus_changed_)
        {
            on_focus_changed_(true);
        }
        if (on_focus_changed_internal_)
        {
            on_focus_changed_internal_(true);
        }
    }
    void focusOutEvent(QFocusEvent* e) override
    {
        QLineEdit::focusOutEvent(e);
        if (on_focus_changed_)
        {
            on_focus_changed_(false);
        }
        if (on_focus_changed_internal_)
        {
            on_focus_changed_internal_(false);
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        QLineEdit::mousePressEvent(e);
        if (on_pointer_down_)
        {
            on_pointer_down_();
        }
    }

    // Qt's default handling would show createStandardContextMenu()'s QMenu
    // unstyled: this field carries WA_StyledBackground + an explicit
    // stylesheet (see QtNativeTextField's ctor) so it paints transparently
    // over the canvas behind it, and the auto-generated menu — parented to
    // this very widget — inherits that styled-widget cascade with no
    // background rule of its own, rendering with no fill and no hover
    // highlight. Build it manually and apply the same themed QSS already
    // used for Tesseract's own QMenus (see build_menu_qss).
    void contextMenuEvent(QContextMenuEvent* e) override
    {
        // popup(), not exec(): the window can be destroyed while the menu is
        // up, which deletes the menu with its parent.
        QMenu* menu = createStandardContextMenu();
        if (!menu)
        {
            return;
        }
        if (auto* surf = dynamic_cast<Surface*>(parentWidget()))
        {
            menu->setStyleSheet(build_menu_qss(surf->theme()));
        }
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(e->globalPos());
    }
};

// ─────────────────────────────────────────────────────────────────────────
//  Popup occlusion for native text controls
// ─────────────────────────────────────────────────────────────────────────
//
// WA_DontShowOnScreen hides a native edit from the screen but not from Qt's
// own hit-testing, so a canvas popup painted over it (an emoji picker
// overlapping the composer) would otherwise lose every click, hover and
// wheel event in the overlap to the edit, which never reach Surface — and so
// never reach Host's popup routing. Each control masks the popup's rect out
// of its hit-testing (QWidget::setMask; Qt's childAt() honors the mask, and
// with WA_DontShowOnScreen the mask has no visual effect). The Host refreshes
// every control's mask when the open popup changes or moves; a control
// refreshes its own when it moves. See NativeTextField::set_occlusion_query.

class QtOcclusionClient;

struct QtOcclusionRegistry
{
    std::vector<QtOcclusionClient*> clients;
    void refresh_all() const;
};

class QtOcclusionClient
{
public:
    explicit QtOcclusionClient(std::weak_ptr<QtOcclusionRegistry> registry)
        : registry_(std::move(registry))
    {
        if (auto r = registry_.lock())
        {
            r->clients.push_back(this);
        }
    }
    virtual ~QtOcclusionClient()
    {
        if (auto r = registry_.lock())
        {
            std::erase(r->clients, this);
        }
    }
    QtOcclusionClient(const QtOcclusionClient&) = delete;
    QtOcclusionClient& operator=(const QtOcclusionClient&) = delete;

    virtual void refresh_occlusion_mask() = 0;

protected:
    // Re-applies `w`'s mask from occlusion_query_. Returns true when the
    // mask changed, so the caller recaptures the control: a capture taken
    // while masked may leave the masked-out part blank.
    bool apply_occlusion_mask_(QWidget* w)
    {
        const std::optional<Rect> over = occlusion_query_ ? occlusion_query_() : std::nullopt;
        QRect hole;
        if (over)
        {
            hole = QRectF(over->x - w->x(), over->y - w->y(), over->w, over->h).toAlignedRect() &
                   w->rect();
        }
        if (hole.isEmpty())
        {
            if (!masked_)
            {
                return false;
            }
            w->clearMask();
            masked_ = false;
            mask_ = QRegion();
            return true;
        }
        QRegion region = QRegion(w->rect()).subtracted(hole);
        // An empty region means "no mask" to setMask(), which would make a
        // fully covered control hit-testable everywhere again — mask it to a
        // pixel outside its own rect instead, which nothing can hit.
        if (region.isEmpty())
        {
            region = QRegion(-2, -2, 1, 1);
        }
        if (masked_ && region == mask_)
        {
            return false;
        }
        w->setMask(region);
        masked_ = true;
        mask_ = region;
        return true;
    }

    std::function<std::optional<Rect>()> occlusion_query_;

private:
    std::weak_ptr<QtOcclusionRegistry> registry_;
    bool masked_ = false;
    QRegion mask_;
};

void QtOcclusionRegistry::refresh_all() const
{
    // Copy: a refresh must not be able to invalidate the iteration.
    const std::vector<QtOcclusionClient*> snapshot = clients;
    for (QtOcclusionClient* c : snapshot)
    {
        c->refresh_occlusion_mask();
    }
}

class QtNativeTextField : public NativeTextField, public QtOcclusionClient
{
public:
    QtNativeTextField(QWidget* parent, std::weak_ptr<QtOcclusionRegistry> occlusion)
        : QtOcclusionClient(std::move(occlusion)), edit_(new NavLineEdit(parent))
    {
        edit_->setAttribute(Qt::WA_StyledBackground, true);
        edit_->setFrame(false);
        edit_->setStyleSheet("QLineEdit { background: transparent; }");
        edit_->setFocusPolicy(Qt::ClickFocus);
        // Canvas-drawn-text spike (see NativeTextField::rendered_image()'s
        // doc comment in host.h): never let edit_ composite on screen
        // directly — tk::TextField::paint() draws rendered_image() instead.
        // WA_DontShowOnScreen alone does not do that for a child widget: Qt
        // only honors it for top-level windows (QWidgetRepaintManager::flush,
        // show_sys), while a visible child is painted into its parent's
        // backing store regardless (QWidgetPrivate::paintSiblingsRecursive
        // only checks isHidden()). So NavLineEdit::paintEvent draws nothing
        // unless refresh_image() is capturing it via render(). edit_ stays a
        // real, visible, focusable, geometry-bearing widget (IME placement
        // reads its geometry via inputMethodQuery), and nothing of it ever
        // reaches the window — otherwise a translucent placeholder drawn both
        // natively and by the canvas reads darker, and the native copy shows
        // through anything drawn over the field.
        edit_->setAttribute(Qt::WA_DontShowOnScreen, true);
        // Caret is canvas-owned from here on (see caret_rect()/
        // caret_blink_visible() below) — zero the native caret width so Qt
        // never bakes one into the capture, mirroring QtNativeTextArea's
        // setCursorWidth(0). The style is parented to edit_ for lifetime.
        {
            auto* zcs = new ZeroCaretProxyStyle;
            zcs->setParent(edit_);
            edit_->setStyle(zcs);
        }
        edit_->show();

        QObject::connect(edit_, &QLineEdit::textChanged, edit_,
                         [this](const QString& s)
                         {
                             request_capture();
                             if (on_changed_)
                             {
                                 on_changed_(s.toStdString());
                             }
                         });
        QObject::connect(edit_, &QLineEdit::returnPressed, edit_,
                         [this]()
                         {
                             if (on_submit_)
                             {
                                 on_submit_();
                             }
                         });
        QObject::connect(edit_, &QLineEdit::cursorPositionChanged, edit_,
                         [this](int, int)
                         {
                             // Force the caret solid and restart the blink
                             // phase so a move never lands mid-"off" —
                             // mirrors QtNativeTextArea.
                             caret_blink_visible_ = true;
                             if (blink_timer_)
                             {
                                 blink_timer_->start();
                             }
                             request_capture();
                         });
        QObject::connect(edit_, &QLineEdit::selectionChanged, edit_,
                         [this]
                         {
                             request_capture();
                         });

        // Canvas-owned caret blink: each tick just toggles
        // caret_blink_visible_ and asks for a scoped repaint of the caret's
        // own rect — no full recapture. Runs only while focused.
        edit_->on_focus_changed_internal_ = [this](bool focused)
        {
            has_focus_ = focused;
            caret_blink_visible_ = true;
            refresh_image();
            if (focused)
            {
                if (!blink_timer_)
                {
                    blink_timer_ = new QTimer(edit_);
                    int ms = QApplication::cursorFlashTime();
                    blink_timer_->setInterval(ms > 0 ? ms / 2 : 530);
                    QObject::connect(blink_timer_, &QTimer::timeout, edit_,
                                     [this]
                                     {
                                         caret_blink_visible_ = !caret_blink_visible_;
                                         if (on_repaint_needed_)
                                         {
                                             on_repaint_needed_(caret_rect());
                                         }
                                     });
                }
                blink_timer_->start();
            }
            else if (blink_timer_)
            {
                blink_timer_->stop();
            }
        };

        refresh_image();
    }

    ~QtNativeTextField() override
    {
        if (edit_)
        {
            edit_->deleteLater();
        }
    }

    void set_rect(Rect r) override
    {
        if (!edit_)
        {
            return;
        }
        // Use the widget's preferred height and centre it vertically within
        // the allocated rect rather than stretching to fill it.
        int h = edit_->sizeHint().height();
        int y = static_cast<int>(r.y) + (static_cast<int>(r.h) - h) / 2;
        edit_->setGeometry(static_cast<int>(r.x), y, static_cast<int>(r.w), h);
        refresh_image();
        refresh_occlusion();
    }

    void set_occlusion_query(std::function<std::optional<Rect>()> fn) override
    {
        occlusion_query_ = std::move(fn);
        refresh_occlusion();
    }
    void refresh_occlusion() override
    {
        if (edit_ && apply_occlusion_mask_(edit_))
        {
            request_capture();
        }
    }
    void refresh_occlusion_mask() override
    {
        refresh_occlusion();
    }

    const tk::Image* rendered_image() const override
    {
        return cached_image_.get();
    }
    Rect rendered_image_rect() const override
    {
        if (!edit_)
        {
            return {};
        }
        // edit_->geometry() is already in the same widget-tree (DIP) space
        // as set_rect()'s `r` above, which passes r's coordinates straight
        // through with no scale conversion — but set_rect() then narrows
        // the applied height to sizeHint(), so this can be smaller than
        // bounds_. See NativeTextField::rendered_image_rect()'s doc comment.
        return {static_cast<float>(edit_->x()), static_cast<float>(edit_->y()),
                static_cast<float>(edit_->width()), static_cast<float>(edit_->height())};
    }
    void set_on_repaint_needed(std::function<void(Rect)> cb) override
    {
        on_repaint_needed_ = std::move(cb);
    }
    void forward_pointer_down(Point world) override
    {
        forward_mouse(QEvent::MouseButtonPress, world, Qt::LeftButton, Qt::LeftButton);
    }
    void forward_pointer_drag(Point world) override
    {
        forward_mouse(QEvent::MouseMove, world, Qt::NoButton, Qt::LeftButton);
    }
    void forward_pointer_up(Point world) override
    {
        forward_mouse(QEvent::MouseButtonRelease, world, Qt::LeftButton, Qt::NoButton);
    }
    void set_text(std::string text) override
    {
        if (!edit_)
        {
            return;
        }
        const QSignalBlocker block(edit_); // don't re-emit on_changed
        edit_->setText(QString::fromStdString(text));
        // QSignalBlocker also swallows textChanged, the signal request_capture()
        // is normally wired to — without this, the offscreen capture (and thus
        // the canvas-composited image) stays frozen on the pre-change content
        // until some unrelated signal happens to fire a recapture, producing a
        // ghosting artifact where old and new content are briefly composited
        // together.
        request_capture();
    }
    std::string text() const override
    {
        return edit_ ? edit_->text().toStdString() : std::string{};
    }
    void set_placeholder(std::string text) override
    {
        if (edit_)
        {
            edit_->setPlaceholderText(QString::fromStdString(text));
        }
    }
    void set_focused(bool focused) override
    {
        if (!edit_)
        {
            return;
        }
        if (focused)
        {
            edit_->setFocus();
        }
        else
        {
            edit_->clearFocus();
        }
    }
    void set_visible(bool visible) override
    {
        if (edit_)
        {
            edit_->setVisible(visible);
        }
    }
    void set_enabled(bool enabled) override
    {
        if (edit_)
        {
            edit_->setEnabled(enabled);
        }
    }
    void set_password(bool password) override
    {
        if (edit_)
        {
            edit_->setEchoMode(password ? QLineEdit::Password : QLineEdit::Normal);
        }
    }
    void set_text_color(Color c) override
    {
        if (!edit_)
        {
            return;
        }
        QPalette pal = edit_->palette();
        QColor qc(c.r, c.g, c.b, c.a);
        pal.setColor(QPalette::Text, qc);
        pal.setColor(QPalette::WindowText, qc);
        QColor ph = qc;
        ph.setAlpha(128);
        pal.setColor(QPalette::PlaceholderText, ph);
        edit_->setPalette(pal);
    }
    void set_font_role(tk::FontRole role) override
    {
        if (!edit_)
        {
            return;
        }
        const int base = std::max(QApplication::font().pointSize(), 8);
        QFont f;
        const std::string_view family = tk::font_role_family(role);
        if (!family.empty())
        {
            f.setFamily(QString::fromUtf8(family.data(), static_cast<qsizetype>(family.size())));
        }
        f.setPointSize(tk::font_role_pt(role, base));
        f.setWeight(tk::font_role_is_semibold(role) ? QFont::DemiBold : QFont::Normal);
        edit_->setFont(f);
        request_capture();
    }
    void set_background_color(Color c) override
    {
        bg_color_ = QColor(c.r, c.g, c.b);
        has_bg_ = true;
        request_capture();
    }
    void set_on_changed(std::function<void(const std::string&)> cb) override
    {
        on_changed_ = std::move(cb);
    }
    void set_on_submit(std::function<void()> cb) override
    {
        on_submit_ = std::move(cb);
    }
    void set_on_popup_nav(std::function<bool(NavKey)> cb) override
    {
        if (edit_)
        {
            edit_->popup_nav_ = std::move(cb);
        }
    }
    void set_on_focus_changed(std::function<void(bool)> cb) override
    {
        if (edit_)
        {
            edit_->on_focus_changed_ = std::move(cb);
        }
    }
    void set_on_pointer_down(std::function<void()> cb) override
    {
        if (edit_)
        {
            edit_->on_pointer_down_ = std::move(cb);
        }
    }

    // Caret is canvas-owned (ZeroCaretProxyStyle above keeps Qt from baking
    // one into the capture) — tk::TextField::paint() draws it, driven by
    // these three. Mirrors QtNativeTextArea.
    bool caret_owned_by_canvas() const override
    {
        return true;
    }
    bool caret_blink_visible() const override
    {
        return has_focus_ && caret_blink_visible_;
    }
    Rect caret_rect() const override
    {
        if (!edit_)
        {
            return {};
        }
        // QLineEdit::cursorRect() is a padded repaint-invalidation rect — ~9px
        // wide even with PM_TextCursorWidth forced to 0 (see
        // ZeroCaretProxyStyle) — not the caret's visual rect. Empirically the
        // real 1px caret sits ~4px in from its left edge (an empty field
        // reports x=-3, i.e. caret at x≈1). Local coords; edit_->x()/y() maps
        // to the widget-tree (DIP) space rendered_image_rect() uses.
        const QRect cr = edit_->caret_rect_local();
        const int fh = QFontMetrics(edit_->font()).height();
        return {static_cast<float>(edit_->x() + cr.x() + 4),
                static_cast<float>(edit_->y() + cr.y() + (cr.height() - fh) / 2), 1.0f,
                static_cast<float>(fh)};
    }

private:
    // Coalesces textChanged/cursorPositionChanged/selectionChanged into a
    // single refresh_image() per event-loop turn instead of one independent
    // full capture per signal — a single keystroke commonly fires 2+ of
    // these (e.g. textChanged + cursorPositionChanged), each of which was a
    // full QWidget::render() before this existed. QTimer::singleShot(0, ...)
    // runs after every signal for the current turn has already fired (Qt
    // processes a slot's signal synchronously before returning to the event
    // loop), so this reliably collapses them to one refresh_image() call.
    // Doesn't replace refresh_image()'s own rendering_ reentrancy guard
    // (still needed for the documented case of a signal refiring *from
    // inside* render() itself — see its doc comment) — this just means that
    // guard rarely has anything to drop in the common case, since captures
    // no longer happen mid-signal-storm.
    void request_capture()
    {
        if (capture_scheduled_ || !edit_)
        {
            return;
        }
        capture_scheduled_ = true;
        QTimer::singleShot(0, edit_,
                           [this]
                           {
                               capture_scheduled_ = false;
                               refresh_image();
                           });
    }

    // Force an unconditional recapture at the widget's current
    // devicePixelRatioF() — see tk::NativeTextField::
    // invalidate_for_scale_change()'s doc comment in host.h. Just routes
    // through request_capture(): refresh_image() already reads
    // devicePixelRatioF() live each time it runs.
    void invalidate_for_scale_change() override
    {
        request_capture();
    }

    // Renders edit_ into a fresh cached_image_ and notifies on_repaint_needed_.
    // Called (via request_capture() above) from every signal that can change
    // what edit_ would have painted (text/cursor/selection), plus directly
    // from set_rect()/focus-change/the blink timer, none of which need
    // coalescing (each already fires at most once per relevant event).
    //
    // Reentrancy-guarded: QWidget::render() is not safe to call recursively
    // on the same widget (Qt's own docs flag calling render() from inside a
    // paintEvent()/render() already in progress on that widget as
    // undefined), and cursorPositionChanged/selectionChanged/textChanged
    // can plausibly refire as a side effect of edit_'s own internal layout
    // recalculation *during* render() — each of which is wired straight
    // back to this function (via request_capture()). Observed in practice
    // as "QPainter::restore: Unbalanced save/restore" warnings once this
    // rendered-into-a-buffer path was added; rendering_ makes a reentrant
    // call from any of those signals a safe no-op instead of corrupting the
    // outer render() call's paint-engine state.
    void refresh_image()
    {
        if (rendering_ || !edit_ || edit_->width() <= 0 || edit_->height() <= 0)
        {
            return;
        }
        rendering_ = true;
        // Opaque (has_bg_) lets Qt's raster engine use subpixel/LCD text
        // antialiasing, matching how the canvas paints text directly onto
        // its own opaque backing store — see set_background_color()'s doc
        // comment in host.h. Transparent is the pre-existing fallback for
        // fields no ancestor has declared a background for yet.
        //
        // Captured at edit_->devicePixelRatioF(), not 1x — without this a
        // HiDPI/scaled display renders this buffer at half (or less) the
        // physical resolution the on-screen canvas text gets, then upscales
        // it back up during Canvas::draw_image() compositing, reading as
        // soft/heavier text independent of the antialiasing mode above.
        // Mirrors insert_mention()'s pill-rasterization dpr handling.
        const qreal dpr = edit_->devicePixelRatioF();
        QImage img(
            QSize(static_cast<int>(edit_->width() * dpr), static_cast<int>(edit_->height() * dpr)),
            has_bg_ ? QImage::Format_RGB32 : QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(dpr);
        img.fill(has_bg_ ? bg_color_ : Qt::transparent);
        QPainter p(&img);
        edit_->capturing_ = true;
        edit_->render(&p);
        edit_->capturing_ = false;
        p.end();
        rendering_ = false;
        cached_image_ = make_image(std::move(img));
        if (on_repaint_needed_)
        {
            on_repaint_needed_(rendered_image_rect());
        }
    }

    // `world` is in the same widget-tree coordinates as set_rect()'s `r`;
    // edit_->pos() is set from that same `r` there, so subtracting it maps
    // world back to edit_'s own local coordinates.
    void forward_mouse(QEvent::Type type, Point world, Qt::MouseButton button,
                       Qt::MouseButtons buttons)
    {
        if (!edit_)
        {
            return;
        }
        QPoint local = QPoint(static_cast<int>(world.x), static_cast<int>(world.y)) - edit_->pos();
        QMouseEvent ev(type, local, edit_->mapToGlobal(local), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(edit_, &ev);
    }

    QPointer<NavLineEdit> edit_;
    QPointer<QTimer> blink_timer_;
    bool rendering_ = false;
    bool has_focus_ = false;
    // Toggled by blink_timer_; reset to solid on every focus / cursor move.
    bool caret_blink_visible_ = true;
    QColor bg_color_;
    bool has_bg_ = false;
    // Guards request_capture()'s pending QTimer::singleShot(0, ...) — see
    // its doc comment.
    bool capture_scheduled_ = false;
    std::unique_ptr<tk::Image> cached_image_;
    std::function<void(Rect)> on_repaint_needed_;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
};

// ─────────────────────────────────────────────────────────────────────────
//  QtNativeTextArea — QTextEdit-backed NativeTextArea (multi-line)
// ─────────────────────────────────────────────────────────────────────────
//
// Multi-line variant for the compose bar. Enter submits; Shift+Enter
// inserts a newline. Auto-grow is reported via on_height_changed using
// the document's `documentLayout()->documentSize()` height.

using tk::qt6::PropEmoticonShortcode;
using tk::qt6::PropEmoticonUrl;
using tk::qt6::PropMentionDisplay;
using tk::qt6::PropMentionIsRoom;
using tk::qt6::PropMentionUserId;

struct FileLoad
{
    std::vector<tk::FileDropPayload> files;
    bool kio_fuse_missing = false;
    bool too_large = false;
    bool unreadable = false;
};

// Reads one dropped or pasted file into `out`, checking its size before any of
// it is read. Runs on a pool thread.
void read_local_file(const QString& path, std::uint64_t limit, FileLoad& out)
{
    const QFileInfo fi(path);
    if (!fi.isFile() || fi.size() <= 0)
    {
        out.unreadable = true; // folders, devices and empty files
        return;
    }
    if (std::cmp_greater(fi.size(), limit))
    {
        out.too_large = true;
        return;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
    {
        out.unreadable = true;
        return;
    }
    const QByteArray ba = f.readAll();
    if (ba.isEmpty())
    {
        out.unreadable = true;
        return;
    }
    // Sniff mime by content + name. Fall back to application/octet-stream so
    // the handler still fires.
    QString mime = QMimeDatabase().mimeTypeForFileNameAndData(path, ba).name();
    if (mime.isEmpty())
    {
        mime = QStringLiteral("application/octet-stream");
    }
    std::vector<std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(ba.constData()),
                                    reinterpret_cast<const std::uint8_t*>(ba.constData()) +
                                        ba.size());
    out.files.push_back({std::move(bytes), mime.toStdString(), fi.fileName().toStdString()});
}

// A URL naming a remote file (sftp://, smb://, ... from Dolphin's network
// places) that kio-fuse can expose as a local path.
bool is_remote_url(const QUrl& u)
{
    return !u.isLocalFile() && tesseract::kio_fuse::is_remote_uri(u.toEncoded().toStdString());
}

// Local files, and remote ones (mounted through kio-fuse), of `urls`.
bool has_file_urls(const QList<QUrl>& urls)
{
    return std::ranges::any_of(urls,
                               [](const QUrl& u)
                               {
                                   return u.isLocalFile() || is_remote_url(u);
                               });
}

// Reads `urls` off the UI thread, then hands the files to `deliver` if what was
// on screen when this began still is. `owner` going away cancels it.
void load_file_urls(QObject* owner, const QList<QUrl>& urls, tk::Host* host,
                    std::function<void(std::vector<tk::FileDropPayload>&)> deliver,
                    std::function<void(const std::string&)> report)
{
    const tk::FileTarget target = host->file_target();
    std::uint64_t limit = tk::kMaxDroppedFileBytes;
    if (target.upload_limit > 0)
    {
        limit = std::min(limit, target.upload_limit);
    }

    auto* watcher = new QFutureWatcher<std::shared_ptr<FileLoad>>(owner);
    QObject::connect(
        watcher, &QFutureWatcher<std::shared_ptr<FileLoad>>::finished, owner,
        [watcher, host, key = target.key, deliver = std::move(deliver), report = std::move(report)]
        {
            const std::shared_ptr<FileLoad> load = watcher->result();
            watcher->deleteLater();
            if (!load->files.empty())
            {
                if (host->file_target().key != key)
                {
                    report(tk::tr("The file wasn't attached because you switched rooms"));
                    return;
                }
                deliver(load->files);
            }
            if (load->too_large)
            {
                report(tk::tr("File exceeds the upload limit"));
            }
            else if (load->kio_fuse_missing)
            {
                report(tk::tr("Could not read the remote file (is kio-fuse installed?)"));
            }
            else if (load->unreadable)
            {
                report(tk::tr("Could not read file"));
            }
        });
    watcher->setFuture(QtConcurrent::run(
        [urls, limit]
        {
            auto out = std::make_shared<FileLoad>();
            for (const QUrl& url : urls)
            {
                if (url.isLocalFile())
                {
                    read_local_file(url.toLocalFile(), limit, *out);
                }
                else if (is_remote_url(url))
                {
                    const auto r = tesseract::kio_fuse::mount_url(url.toEncoded().toStdString());
                    if (r.status == tesseract::kio_fuse::Status::Ok)
                    {
                        read_local_file(QString::fromStdString(r.path), limit, *out);
                    }
                    else if (r.status == tesseract::kio_fuse::Status::Unavailable)
                    {
                        out->kio_fuse_missing = true;
                    }
                    else
                    {
                        out->unreadable = true;
                    }
                }
            }
            return out;
        }));
}

namespace
{
KeyEvent translate_key_event(QKeyEvent* e); // defined with the Surface's key handling
} // namespace

class ComposeTextEdit : public QTextEdit
{
public:
    explicit ComposeTextEdit(QWidget* parent) : QTextEdit(parent)
    {
    }
    std::function<void()> on_return_;
    NativeTextArea::ImagePasteHandler on_image_paste_;
    NativeTextArea::FilePasteHandler on_file_paste_;
    // Set by the Host that made this control.
    tk::Host* file_host_ = nullptr;
    std::function<void(const std::string&)> report_file_error_;
    std::function<bool(NativeTextArea::NavKey)> popup_nav_;
    std::function<bool()> on_edit_last_;
    NativeTextArea::ShortcutHandler on_shortcut_;
    std::function<void(bool)> on_focus_changed_;
    std::function<void()> on_pointer_down_;
    // Canvas-drawn-text spike — see NavLineEdit::on_focus_changed_internal_.
    std::function<void(bool)> on_focus_changed_internal_;

    bool canInsertFromMimeData(const QMimeData* source) const override
    {
        if (on_image_paste_ && source && source->hasImage())
        {
            return true;
        }
        // A drag (or paste) carrying local file URLs but no in-app image
        // data is a real file attachment, not text — reject it here so
        // QTextEdit ignores the drag and Qt propagates it to the parent
        // Surface, which attaches it via the shared drop-dispatch machinery
        // (RoomView::on_file_drop) instead of this control falling through
        // to its default "insert the path as plain text" behavior.
        if (source && source->hasUrls())
        {
            return false;
        }
        return QTextEdit::canInsertFromMimeData(source);
    }

protected:
    // Claims the composer's shortcuts before the window's own accelerators
    // see them (Ctrl+I is italic here, room info elsewhere).
    bool event(QEvent* e) override
    {
        if (e->type() == QEvent::ShortcutOverride &&
            handle_shortcut(static_cast<QKeyEvent*>(e), false))
        {
            e->accept();
            return true;
        }
        return QTextEdit::event(e);
    }

    bool handle_shortcut(QKeyEvent* e, bool run)
    {
        if (!on_shortcut_ || isReadOnly() ||
            !(e->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)))
        {
            return false;
        }
        return on_shortcut_(translate_key_event(e), run);
    }

    void keyPressEvent(QKeyEvent* e) override
    {
        if (handle_shortcut(e, true))
        {
            e->accept();
            return;
        }
        // Ctrl+V of files copied in a file manager: canInsertFromMimeData()
        // rejects hasUrls() unconditionally so a real OS drag still reaches
        // the Surface's drop machinery (see that override's comment), which
        // means QTextEdit's own paste() would silently swallow this case —
        // no text, no attachment. Intercept the paste shortcut itself,
        // ahead of QTextEdit::keyPressEvent, and check the clipboard
        // directly; this never touches drag-and-drop, which never reaches
        // keyPressEvent.
        if (on_file_paste_ && e->matches(QKeySequence::Paste))
        {
            const QMimeData* source = QApplication::clipboard()->mimeData();
            if (source && source->hasUrls() && !source->hasImage() && file_host_ &&
                has_file_urls(source->urls()))
            {
                load_file_urls(
                    this, source->urls(), file_host_,
                    [this](std::vector<tk::FileDropPayload>& files)
                    {
                        if (on_file_paste_)
                        {
                            on_file_paste_(std::move(files));
                        }
                    },
                    report_file_error_);
                e->accept();
                return;
            }
        }
        if (popup_nav_)
        {
            NativeTextArea::NavKey nk{};
            bool is_nav = true;
            if (e->key() == Qt::Key_Up)
            {
                nk = NativeTextArea::NavKey::Up;
            }
            else if (e->key() == Qt::Key_Down)
            {
                nk = NativeTextArea::NavKey::Down;
            }
            else if (e->key() == Qt::Key_Left)
            {
                nk = NativeTextArea::NavKey::Left;
            }
            else if (e->key() == Qt::Key_Right)
            {
                nk = NativeTextArea::NavKey::Right;
            }
            else if (e->key() == Qt::Key_Escape)
            {
                nk = NativeTextArea::NavKey::Escape;
            }
            else if (e->key() == Qt::Key_Tab)
            {
                nk = NativeTextArea::NavKey::Tab;
            }
            else if (e->key() == Qt::Key_Backtab)
            {
                nk = NativeTextArea::NavKey::ShiftTab;
            }
            else
            {
                is_nav = false;
            }
            // Copy before calling: Tab calls replace_range() → on_changed_()
            // → hide_shortcode_popup_() → set_on_popup_nav(nullptr), which
            // overwrites popup_nav_._M_functor (the live closure) with zeros.
            // The Tab lambda then calls hide again, reads a null `this` from
            // the zeroed closure storage, and segfaults.  A local copy keeps
            // the closure alive independently of popup_nav_.
            auto nav = popup_nav_;
            if (is_nav && nav && nav(nk))
            {
                e->accept();
                return;
            }
        }
        if (e->key() == Qt::Key_Up && on_edit_last_ && toPlainText().isEmpty())
        {
            if (on_edit_last_())
            {
                e->accept();
                return;
            }
        }
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) &&
            !(e->modifiers() & Qt::ShiftModifier))
        {
            if (on_return_)
            {
                on_return_();
            }
            e->accept();
            return;
        }
        if (is_plain_backspace(e) && !isReadOnly())
        {
            QTextCursor cursor = textCursor();
            const QTextBlock block = cursor.block();
            const int pos = cursor.positionInBlock();
            const int start =
                cursor.hasSelection() ? -1 : emoji_cluster_start_before(block.text(), pos);
            if (start >= 0)
            {
                cursor.setPosition(block.position() + start, QTextCursor::KeepAnchor);
                cursor.removeSelectedText();
                setTextCursor(cursor);
                ensureCursorVisible();
                e->accept();
                return;
            }
        }
        QTextEdit::keyPressEvent(e);
    }

    void focusInEvent(QFocusEvent* e) override
    {
        QTextEdit::focusInEvent(e);
        if (on_focus_changed_)
        {
            on_focus_changed_(true);
        }
        if (on_focus_changed_internal_)
        {
            on_focus_changed_internal_(true);
        }
    }
    void focusOutEvent(QFocusEvent* e) override
    {
        QTextEdit::focusOutEvent(e);
        if (on_focus_changed_)
        {
            on_focus_changed_(false);
        }
        if (on_focus_changed_internal_)
        {
            on_focus_changed_internal_(false);
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        QTextEdit::mousePressEvent(e);
        if (on_pointer_down_)
        {
            on_pointer_down_();
        }
    }

    void insertFromMimeData(const QMimeData* source) override
    {
        // Clipboard image route — bypasses default text/HTML paste so the
        // image lands as an attachment instead of an inline character or
        // garbled HTML.
        if (on_image_paste_ && source && source->hasImage())
        {
            // Prefer a pre-encoded PNG/JPEG payload from the clipboard
            // if one is present (avoids a decode/re-encode round-trip on
            // raw screenshots from apps that share both).
            const char* image_mimes[] = {
                "image/png",
                "image/jpeg",
                "image/webp",
                "image/bmp",
            };
            for (const char* m : image_mimes)
            {
                if (source->hasFormat(QLatin1String(m)))
                {
                    QByteArray ba = source->data(QLatin1String(m));
                    if (!ba.isEmpty())
                    {
                        std::vector<std::uint8_t> bytes(
                            reinterpret_cast<const std::uint8_t*>(ba.constData()),
                            reinterpret_cast<const std::uint8_t*>(ba.constData()) + ba.size());
                        on_image_paste_(std::move(bytes), std::string(m));
                        return;
                    }
                }
            }
            // Fallback — re-encode the QImage variant as PNG.
            QImage img = qvariant_cast<QImage>(source->imageData());
            if (!img.isNull())
            {
                QByteArray ba;
                QBuffer buf(&ba);
                buf.open(QIODevice::WriteOnly);
                if (img.save(&buf, "PNG"))
                {
                    std::vector<std::uint8_t> bytes(
                        reinterpret_cast<const std::uint8_t*>(ba.constData()),
                        reinterpret_cast<const std::uint8_t*>(ba.constData()) + ba.size());
                    on_image_paste_(std::move(bytes), "image/png");
                    return;
                }
            }
            // Fall through to default behaviour if image extraction failed.
        }
        // QTextEdit::insertFromMimeData honours text/html and would render
        // formatting in a plain-text composer. Extract plain text only.
        // Defense-in-depth: canInsertFromMimeData already rejects
        // hasUrls() payloads before either paste() or dropEvent() would
        // reach here, but guard again in case something calls this
        // directly — a file drag/paste must never be reduced to its path.
        if (source && source->hasText() && !source->hasUrls())
        {
            QTextCursor cursor = textCursor();
            tk::qt6::insert_plain_text(cursor, source->text());
            setTextCursor(cursor);
        }
    }

    // See NavLineEdit::contextMenuEvent — same styled-widget-cascade issue
    // (this field also carries WA_StyledBackground + an explicit transparent
    // stylesheet; see QtNativeTextArea's ctor), same fix.
    void contextMenuEvent(QContextMenuEvent* e) override
    {
        // popup(), not exec(): the window can be destroyed while the menu is
        // up, which deletes the menu with its parent.
        QMenu* menu = createStandardContextMenu();
        if (!menu)
        {
            return;
        }
        if (auto* surf = dynamic_cast<Surface*>(parentWidget()))
        {
            menu->setStyleSheet(build_menu_qss(surf->theme()));
        }
        menu->setAttribute(Qt::WA_DeleteOnClose);
        menu->popup(e->globalPos());
    }
};

// Sizes inline emoji runs through QSyntaxHighlighter layout formats rather
// than QTextCursor::mergeCharFormat: those are real document edits that land
// on the undo stack, and re-applying them from the textChanged handler made
// every Ctrl+Z pop (and immediately re-push) a font-size command, so undo
// never reached the typed text. Highlighter formats never touch the undo
// stack, and run on contentsChange — before textChanged — so natural_height()
// still sees the corrected sizes.
class EmojiSizeHighlighter : public QSyntaxHighlighter
{
public:
    using QSyntaxHighlighter::QSyntaxHighlighter;

protected:
    void highlightBlock(const QString& text) override
    {
        if (text.isEmpty())
        {
            return;
        }
        const std::string utf8 = text.toStdString();
        const auto runs = tk::find_emoji_byte_ranges(utf8);
        if (runs.empty())
        {
            return;
        }
        const int base_pt = std::max(QApplication::font().pointSize(), 8);
        // Match the canvas's emoji-run size (canvas_qpainter build_rich_text)
        // so a composed emoji is the same size in the input as in a message
        // row — shared tweak knob + Qt CBDT stock compensation.
        const qreal emoji_pt = tk::font_role_pt(tk::FontRole::InlineEmoji, base_pt) *
                               tk::kEmojiSizeAdjust * tk::qt6::kQtEmojiStockComp;
        // Map every run edge in one walk of the text (per-edge mapping copies
        // the whole block each call, quadratic in the number of emoji).
        std::vector<std::size_t> edges;
        edges.reserve(runs.size() * 2);
        for (const auto& r : runs)
        {
            edges.push_back(r.start_byte);
            edges.push_back(r.end_byte);
        }
        const auto qt_pos = tk::utf16_indices_for_byte_offsets(utf8, edges);
        QTextCharFormat fmt;
        fmt.setFontPointSize(emoji_pt);
        for (std::size_t i = 0; i < runs.size(); ++i)
        {
            const int from = static_cast<int>(qt_pos[2 * i]);
            setFormat(from, static_cast<int>(qt_pos[2 * i + 1]) - from, fmt);
        }
    }
};

class QtNativeTextArea : public NativeTextArea, public QtOcclusionClient
{
public:
    QtNativeTextArea(QWidget* parent, std::weak_ptr<QtOcclusionRegistry> occlusion)
        : QtOcclusionClient(std::move(occlusion)), edit_(new ComposeTextEdit(parent))
    {
        edit_->setAttribute(Qt::WA_StyledBackground, true);
        edit_->setFrameShape(QFrame::NoFrame);
        edit_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        edit_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit_->setLineWrapMode(QTextEdit::WidgetWidth);
        edit_->setStyleSheet("QTextEdit { background: transparent; }");
        edit_->viewport()->setStyleSheet("background: transparent;");
        // Canvas-drawn-text spike — see QtNativeTextField's constructor for
        // the full rationale (WA_DontShowOnScreen keeps edit_ a real,
        // focusable, IME-capable widget without ever compositing it on
        // screen; tk::TextArea::paint() draws rendered_image() instead).
        edit_->setAttribute(Qt::WA_DontShowOnScreen, true);
        edit_->show();
        // Caret rendering is owned by the canvas from here on (see
        // caret_rect()/caret_blink_visible() below) — QTextEdit::
        // setCursorWidth(0) (public API) suppresses Qt's own caret paint so
        // it never gets baked into the capture, and the blink timer below
        // can toggle canvas-side visibility without ever needing to
        // recapture the whole control.
        edit_->setCursorWidth(0);
        new EmojiSizeHighlighter(edit_->document());

        edit_->on_return_ = [this]
        {
            if (on_submit_)
            {
                on_submit_();
            }
        };

        QObject::connect(edit_, &QTextEdit::textChanged, edit_,
                         [this]()
                         {
                             if (!edit_)
                             {
                                 return;
                             }
                             prune_stale_pill_pins();
                             request_capture();
                             if (on_changed_)
                             {
                                 on_changed_(edit_->toPlainText().toStdString());
                             }
                             float h = natural_height();
                             if (h != last_height_ && on_height_changed_)
                             {
                                 last_height_ = h;
                                 on_height_changed_(h);
                             }
                         });
        QObject::connect(edit_, &QTextEdit::cursorPositionChanged, edit_,
                         [this]
                         {
                             // Force the caret solid and restart the blink
                             // phase — without this, a move landing mid-
                             // "off" blink phase leaves the caret invisible
                             // until the next tick, and rapid arrowing would
                             // otherwise look like it's blinking while
                             // moving.
                             caret_blink_visible_ = true;
                             if (blink_timer_)
                             {
                                 blink_timer_->start();
                             }
                             request_capture();
                         });
        QObject::connect(edit_, &QTextEdit::selectionChanged, edit_,
                         [this]
                         {
                             request_capture();
                         });
        // Real wheel-driven scrolling reaches edit_'s viewport via normal Qt
        // hit-testing (WA_DontShowOnScreen doesn't affect input routing or
        // cascade to children) and drives QTextEdit::scrollContentsBy(), which
        // blits Surface's real on-screen backing store directly — bypassing
        // this capture pipeline entirely. Without this, cached_image_ stays
        // frozen at the pre-scroll content while Qt's own blit-scroll smears
        // that stale snapshot around in the real backing store, producing a
        // ghosting artifact (old text not cleared behind the newly-scrolled
        // content). Recapturing on every scrollbar move keeps the canvas
        // snapshot synced with the control's actual current scroll position.
        QObject::connect(edit_->verticalScrollBar(), &QScrollBar::valueChanged, edit_,
                         [this](int)
                         {
                             request_capture();
                         });

        edit_->on_focus_changed_internal_ = [this](bool focused)
        {
            has_focus_ = focused;
            caret_blink_visible_ = true;
            refresh_image();
            if (focused)
            {
                if (!blink_timer_)
                {
                    blink_timer_ = new QTimer(edit_);
                    int ms = QApplication::cursorFlashTime();
                    blink_timer_->setInterval(ms > 0 ? ms / 2 : 530);
                    // Caret is canvas-owned (see caret_rect()/
                    // caret_blink_visible() above) — each tick only
                    // toggles caret_blink_visible_ and requests a
                    // scoped repaint of the caret's own small rect, not
                    // a full refresh_image() capture.
                    QObject::connect(blink_timer_, &QTimer::timeout, edit_,
                                     [this]
                                     {
                                         caret_blink_visible_ = !caret_blink_visible_;
                                         if (on_repaint_needed_)
                                         {
                                             on_repaint_needed_(caret_rect());
                                         }
                                     });
                }
                blink_timer_->start();
            }
            else if (blink_timer_)
            {
                blink_timer_->stop();
            }
        };
    }

    ~QtNativeTextArea() override
    {
        if (edit_)
        {
            edit_->deleteLater();
        }
    }

    void set_rect(Rect r) override
    {
        if (!edit_)
        {
            return;
        }
        const int rx = static_cast<int>(r.x);
        const int ry = static_cast<int>(r.y);
        const int rw = static_cast<int>(r.w);
        const int rh = static_cast<int>(r.h);
        // QTextEdit draws text top-aligned. Apply the target width first
        // so document()->size() (read by natural_height()) reflects
        // wrapping at that width, then size the widget to its content and
        // centre it within the rect — matching the emoji/sticker/send
        // buttons. When content overflows the rect, fill it so the
        // QTextEdit scrolls instead. Mirrors QtNativeTextField::set_rect.
        if (edit_->width() != rw)
        {
            edit_->setGeometry(rx, ry, rw, rh);
        }
        const int nh = static_cast<int>(natural_height());
        const int h = (nh > 0 && nh < rh) ? nh : rh;
        const int y = ry + (rh - h) / 2;
        edit_->setGeometry(rx, y, rw, h);
        refresh_image();
        refresh_occlusion();
    }

    void set_occlusion_query(std::function<std::optional<Rect>()> fn) override
    {
        occlusion_query_ = std::move(fn);
        refresh_occlusion();
    }
    void refresh_occlusion() override
    {
        if (edit_ && apply_occlusion_mask_(edit_))
        {
            request_capture();
        }
    }
    void refresh_occlusion_mask() override
    {
        refresh_occlusion();
    }
    void set_text(std::string text) override
    {
        if (!edit_)
        {
            return;
        }
        const QSignalBlocker block(edit_);
        edit_->setPlainText(QString::fromStdString(text));
        float h = natural_height();
        if (h != last_height_ && on_height_changed_)
        {
            last_height_ = h;
            on_height_changed_(h);
        }
        // See replace_range()'s comment: the QSignalBlocker above suppresses
        // textChanged, so request_capture() must be called explicitly — without
        // it the old content (e.g. the "Message…" placeholder, or the previous
        // edit's text) stays visible in cached_image_ and gets composited
        // alongside whatever next triggers a capture.
        request_capture();
    }
    std::string text() const override
    {
        return edit_ ? edit_->toPlainText().toStdString() : std::string{};
    }
    void set_placeholder(std::string text) override
    {
        if (edit_)
        {
            placeholder_ = std::move(text);
            edit_->setPlaceholderText(QString::fromStdString(placeholder_));
            // A placeholder can now wrap to multiple lines while the
            // document is empty (see natural_height()'s placeholder
            // branch), so re-report the height the same way set_text() does.
            float h = natural_height();
            if (h != last_height_ && on_height_changed_)
            {
                last_height_ = h;
                on_height_changed_(h);
            }
        }
    }
    void set_focused(bool focused) override
    {
        if (!edit_)
        {
            return;
        }
        if (focused)
        {
            edit_->setFocus();
        }
        else
        {
            edit_->clearFocus();
        }
    }
    void set_visible(bool visible) override
    {
        visible_ = visible;
        if (edit_)
        {
            edit_->setVisible(visible);
        }
    }
    bool visible() const override
    {
        return visible_;
    }
    void set_enabled(bool enabled) override
    {
        if (edit_)
        {
            edit_->setEnabled(enabled);
        }
    }
    void set_font_role(tk::FontRole role) override
    {
        if (!edit_)
        {
            return;
        }
        const int base = std::max(QApplication::font().pointSize(), 8);
        QFont f; // inherits app family
        const std::string_view family = tk::font_role_family(role);
        if (!family.empty())
        {
            f.setFamily(QString::fromUtf8(family.data(), static_cast<qsizetype>(family.size())));
        }
        f.setPointSize(tk::font_role_pt(role, base));
        f.setWeight(tk::font_role_is_semibold(role) ? QFont::DemiBold : QFont::Normal);
        edit_->setFont(f);
    }
    void set_text_color(Color c) override
    {
        if (!edit_)
        {
            return;
        }
        QPalette pal = edit_->palette();
        QColor qc(c.r, c.g, c.b, c.a);
        pal.setColor(QPalette::Text, qc);
        pal.setColor(QPalette::WindowText, qc);
        QColor ph = qc;
        ph.setAlpha(128);
        pal.setColor(QPalette::PlaceholderText, ph);
        edit_->setPalette(pal);
        if (auto* vp = edit_->viewport())
        {
            vp->setPalette(pal);
        }
    }
    void set_background_color(Color c) override
    {
        bg_color_ = QColor(c.r, c.g, c.b);
        has_bg_ = true;
        request_capture();
    }

    float natural_height() const override
    {
        if (!edit_)
        {
            return 0.f;
        }
        QSizeF docSize;
        if (edit_->document()->isEmpty() && !placeholder_.empty())
        {
            // An empty QTextDocument reports just one blank line's height,
            // which clips a placeholder long enough to wrap — measure the
            // placeholder text itself, wrapped at the same width, instead.
            // A scratch QTextDocument (not edit_'s own) avoids disturbing
            // the real document/undo stack.
            //
            // document()->textWidth() only reflects the field's real column
            // width once edit_ has processed an actual resize — i.e. after
            // TextArea::arrange() has called set_rect() at least once.
            // TextArea::ensure_native_() seeds the initial height by calling
            // this *before* that first set_rect(), so textWidth() at that
            // point is whatever a freshly-constructed QTextEdit defaults to,
            // not the compose bar's real width — wrapping at it can produce
            // a huge bogus height. Fall back to measuring unwrapped in that
            // case, matching what an empty document (single blank line)
            // reports.
            const qreal tw = edit_->document()->textWidth();
            QTextDocument scratch;
            scratch.setDefaultFont(edit_->font());
            scratch.setTextWidth(tw > 0 ? tw : -1);
            scratch.setPlainText(QString::fromStdString(placeholder_));
            docSize = scratch.size();
        }
        else
        {
            docSize = edit_->document()->size();
        }
        const auto m = edit_->contentsMargins();
        return static_cast<float>(docSize.height() + m.top() + m.bottom() + 4.0);
    }
    void set_on_changed(std::function<void(const std::string&)> cb) override
    {
        on_changed_ = std::move(cb);
    }
    void set_on_submit(std::function<void()> cb) override
    {
        on_submit_ = std::move(cb);
    }
    void set_on_height_changed(std::function<void(float)> cb) override
    {
        on_height_changed_ = std::move(cb);
    }
    void set_on_image_paste(ImagePasteHandler cb) override
    {
        if (edit_)
        {
            edit_->on_image_paste_ = std::move(cb);
        }
    }
    void set_file_context(tk::Host* host, std::function<void(const std::string&)> report)
    {
        edit_->file_host_ = host;
        edit_->report_file_error_ = std::move(report);
    }

    void set_on_file_paste(FilePasteHandler cb) override
    {
        if (edit_)
        {
            edit_->on_file_paste_ = std::move(cb);
        }
    }
    void insert_at_cursor(std::string text) override
    {
        if (!edit_)
        {
            return;
        }
        QTextCursor cursor = edit_->textCursor();
        tk::qt6::insert_plain_text(cursor, QString::fromStdString(text));
        edit_->setTextCursor(cursor);
    }

    tk::Rect cursor_rect() const override
    {
        if (!edit_)
        {
            return {};
        }
        QRect cr = edit_->cursorRect();
        QPoint pt = edit_->viewport()->mapTo(edit_->parentWidget(), cr.topLeft());
        return {static_cast<float>(pt.x()), static_cast<float>(pt.y()),
                static_cast<float>(cr.width()), static_cast<float>(cr.height())};
    }
    // setCursorWidth(0) in the ctor means Qt never draws a caret into the
    // capture — the canvas draws its own, driven by caret_rect()/
    // caret_blink_visible() below.
    bool caret_owned_by_canvas() const override
    {
        return true;
    }
    bool caret_blink_visible() const override
    {
        return has_focus_ && caret_blink_visible_;
    }
    Rect caret_rect() const override
    {
        // cursor_rect() above is already in the same world/DIP space as
        // rendered_image_rect() (edit_->parentWidget()-relative, confirmed
        // to match edit_->x()/y() with no scale conversion — see
        // rendered_image_rect()'s doc comment).
        return cursor_rect();
    }

    // An edit block belongs to the document, so it covers replace_range()'s
    // own cursor too.
    void begin_edit_group() override
    {
        if (edit_)
        {
            QTextCursor(edit_->document()).beginEditBlock();
        }
    }
    void end_edit_group() override
    {
        if (edit_)
        {
            QTextCursor(edit_->document()).endEditBlock();
        }
    }

    void replace_range(int start, int end, std::string text) override
    {
        if (!edit_)
        {
            return;
        }
        const QSignalBlocker block(edit_);
        QString full = edit_->toPlainText();
        int qt_start = utf8_byte_to_qt_cursor(full, start);
        int qt_end = utf8_byte_to_qt_cursor(full, end);
        QTextCursor cursor(edit_->document());
        cursor.setPosition(qt_start);
        cursor.setPosition(qt_end, QTextCursor::KeepAnchor);
        tk::qt6::insert_plain_text(cursor, QString::fromStdString(text));
        if (on_changed_)
        {
            on_changed_(edit_->toPlainText().toStdString());
        }
        // textChanged is also what request_capture() is wired to (see the
        // connect() calls near the constructor), so the QSignalBlocker above
        // suppresses the recapture too — without this, the old text (e.g.
        // the shortcode being replaced) stays visible in cached_image_ until
        // some later, unrelated keystroke happens to trigger a capture.
        request_capture();
        // Also wired to textChanged: inserting lines grows the area.
        const float h = natural_height();
        if (h != last_height_ && on_height_changed_)
        {
            last_height_ = h;
            on_height_changed_(h);
        }
    }

    void set_on_popup_nav(std::function<bool(NavKey)> fn) override
    {
        if (edit_)
        {
            edit_->popup_nav_ = std::move(fn);
        }
    }

    void set_on_focus_changed(std::function<void(bool)> cb) override
    {
        if (edit_)
        {
            edit_->on_focus_changed_ = std::move(cb);
        }
    }
    void set_on_pointer_down(std::function<void()> cb) override
    {
        if (edit_)
        {
            edit_->on_pointer_down_ = std::move(cb);
        }
    }

    void set_on_edit_last(std::function<bool()> fn) override
    {
        if (edit_)
        {
            edit_->on_edit_last_ = std::move(fn);
        }
    }

    int cursor_byte_pos() const override
    {
        if (!edit_)
        {
            return 0;
        }
        int pos = edit_->textCursor().position();
        QString full = edit_->toPlainText();
        return full.left(pos).toUtf8().size();
    }

    void set_cursor_byte_pos(int byte_pos) override
    {
        if (!edit_)
        {
            return;
        }
        QString full = edit_->toPlainText();
        int qt_pos = utf8_byte_to_qt_cursor(full, byte_pos);
        QTextCursor cursor = edit_->textCursor();
        cursor.setPosition(qt_pos);
        edit_->setTextCursor(cursor);
    }

    std::pair<int, int> selection_byte_range() const override
    {
        if (!edit_)
        {
            return {0, 0};
        }
        const QString full = edit_->toPlainText();
        const QTextCursor cursor = edit_->textCursor();
        return {static_cast<int>(full.left(cursor.selectionStart()).toUtf8().size()),
                static_cast<int>(full.left(cursor.selectionEnd()).toUtf8().size())};
    }

    void set_selection_byte_range(int start, int end) override
    {
        if (!edit_)
        {
            return;
        }
        const QString full = edit_->toPlainText();
        QTextCursor cursor = edit_->textCursor();
        cursor.setPosition(utf8_byte_to_qt_cursor(full, start));
        cursor.setPosition(utf8_byte_to_qt_cursor(full, end), QTextCursor::KeepAnchor);
        edit_->setTextCursor(cursor);
    }

    void set_on_shortcut(ShortcutHandler fn) override
    {
        if (edit_)
        {
            edit_->on_shortcut_ = std::move(fn);
        }
    }

    // Drops mention_pill_refs_ entries for pills no longer present in the
    // document (mention deleted/edited away) — the pin/unpin signal Qt has
    // no ARC-style automatic-lifetime object to hang off of, unlike macOS's
    // NSTextAttachment. Cheap when nothing has been inserted since the last
    // prune (mention_pill_refs_ empty). Called from the textChanged handler,
    // so every edit — not just new insertions — eventually reclaims a
    // deleted mention's cache pin.
    void prune_stale_pill_pins()
    {
        if (mention_pill_refs_.empty() || !edit_)
        {
            return;
        }
        QSet<QString> live;
        for (QTextBlock block = edit_->document()->begin(); block.isValid(); block = block.next())
        {
            for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
            {
                QTextFragment frag = it.fragment();
                if (!frag.isValid())
                {
                    continue;
                }
                QTextCharFormat cf = frag.charFormat();
                if (cf.hasProperty(PropMentionDisplay) && cf.isImageFormat())
                {
                    live.insert(cf.toImageFormat().name());
                }
            }
        }
        QMutableHashIterator<QString, tk::ImageRef> it(mention_pill_refs_);
        while (it.hasNext())
        {
            it.next();
            if (!live.contains(it.key()))
            {
                it.remove();
            }
        }
    }

    void insert_mention(int start, int end, const std::string& user_id,
                        const std::string& display_name, bool is_room,
                        const tk::Image* avatar) override
    {
        if (!edit_)
        {
            return;
        }
        const QSignalBlocker block(edit_);
        QString full = edit_->toPlainText();
        int qs = utf8_byte_to_qt_cursor(full, start);
        int qe = utf8_byte_to_qt_cursor(full, end);
        QTextCursor cur(edit_->document());
        cur.setPosition(qs);
        cur.setPosition(qe, QTextCursor::KeepAnchor);

        QString disp = QString::fromStdString(display_name);

        // Rasterize the pill via the shared renderer every platform uses,
        // sized from tk::role_line_metrics(FontRole::Body) — the same
        // cross-platform metrics query the timeline and every other platform
        // use — rather than this widget's own live QFont, so it never grows
        // the line height it sits in and never drifts from the other
        // platforms' pill heights. pill_cache_ + mention_pill_refs_ mirror
        // the macOS backend's pinning scheme (see its comments): reuse an
        // identical already-rasterized pill when cached, otherwise render
        // once and pin the result for as long as this resource name stays
        // referenced in the document (see prune_stale_pill_pins()).
        if (!pill_factory_)
        {
            pill_factory_ = tk::qt6::make_factory();
        }
        const qreal scale = edit_->devicePixelRatioF();
        tk::PillSpec spec;
        spec.text = is_room ? "room" : display_name;
        spec.kind = is_room ? tk::PillKind::Room : tk::PillKind::User;
        spec.image = avatar;
        // Reserve the leading-avatar slot's width even when `avatar` is
        // still null (not yet cached) — otherwise a mention inserted before
        // its avatar resolves gets a narrower pill, and
        // refresh_mention_avatar() (called once it does resolve) can only
        // swap the resource's image *content*, not the width already fixed
        // in the QTextImageFormat, so the avatar-including re-render would
        // get squeezed into the original no-avatar width. Unlike a received
        // timeline pill, a composer @room insertion is always a genuine
        // self-mention (the popup only ever offers @room for this room), so
        // both kinds always reserve the slot — no url-ambiguity to check.
        spec.reserve_leading_visual = true;
        spec.bg = mention_colors_.bg;
        spec.fg = mention_colors_.fg;
        spec.initials_bg = mention_colors_.initials_bg;
        spec.initials_fg = mention_colors_.initials_fg;
        const tk::LineMetrics lm = tk::role_line_metrics(*pill_factory_, tk::FontRole::Body);
        tk::ImageRef pinned = tk::render_pill_bitmap_cached(
            *pill_factory_, pill_cache_, spec, lm.ascent, lm.descent, static_cast<float>(scale));
        if (!pinned)
        {
            // No pill chrome in this fallback, so the '@' is the only visual
            // cue left that this is a mention — unlike spec.text (the
            // pill's own label), which drops it since the pill shape
            // already conveys that.
            replace_range(start, end, is_room ? "@room" : "@" + display_name);
            return;
        }

        QString res = QStringLiteral("tesseract-mention://%1").arg(mention_counter_++);
        edit_->document()->addResource(QTextDocument::ImageResource, QUrl(res),
                                       QVariant(tk::qt6::to_native_image(*pinned)));
        mention_pill_refs_[res] = pinned;
        QTextImageFormat fmt;
        fmt.setName(res);
        // AlignBottom (bottom of the image flush with the line's own
        // descent-inclusive bottom) rather than AlignBaseline (bottom flush
        // with the baseline itself, reserving no descent) — the pill bitmap
        // is rasterized assuming a full ascent+descent box, so AlignBaseline
        // planted it `descent` px too high relative to surrounding text.
        fmt.setVerticalAlignment(QTextCharFormat::AlignBottom);
        fmt.setProperty(PropMentionUserId, QString::fromStdString(user_id));
        fmt.setProperty(PropMentionDisplay, disp);
        fmt.setProperty(PropMentionIsRoom, is_room);
        cur.insertImage(fmt);
        // Reset to a plain char format so the trailing space and any text the
        // user types next do NOT inherit the image format (which carries the
        // mention properties — otherwise composer_draft() would report the
        // mention repeatedly and the message would render it multiple times).
        QTextCharFormat plain;
        cur.insertText(QStringLiteral(" "), plain);
        edit_->setTextCursor(cur);
        edit_->setCurrentCharFormat(plain);
        if (on_changed_)
        {
            on_changed_(edit_->toPlainText().toStdString());
        }
        // See replace_range()'s comment: the QSignalBlocker above suppresses
        // textChanged, so request_capture() must be called explicitly.
        request_capture();
    }

    void insert_emoticon(int start, int end, const std::string& shortcode,
                         const std::string& mxc_url, const tk::Image* image) override
    {
        if (!edit_)
        {
            return;
        }
        if (!image)
        {
            replace_range(start, end, ":" + shortcode + ":");
            return;
        }
        const QSignalBlocker block(edit_);
        QString full = edit_->toPlainText();
        int qs = utf8_byte_to_qt_cursor(full, start);
        int qe = utf8_byte_to_qt_cursor(full, end);
        QTextCursor cur(edit_->document());
        cur.setPosition(qs);
        cur.setPosition(qe, QTextCursor::KeepAnchor);

        QFontMetrics fm(edit_->font());
        const int side = fm.height();
        QImage scaled = tk::qt6::to_native_image(*image).scaled(side, side, Qt::KeepAspectRatio,
                                                                Qt::SmoothTransformation);

        QString res = QStringLiteral("tesseract-emoticon://%1").arg(emoticon_counter_++);
        edit_->document()->addResource(QTextDocument::ImageResource, QUrl(res), QVariant(scaled));
        QTextImageFormat fmt;
        fmt.setName(res);
        fmt.setVerticalAlignment(QTextCharFormat::AlignBaseline);
        fmt.setProperty(PropEmoticonShortcode, QString::fromStdString(shortcode));
        fmt.setProperty(PropEmoticonUrl, QString::fromStdString(mxc_url));
        cur.insertImage(fmt);
        // Same rationale as insert_mention: reset to a plain format so
        // trailing input doesn't inherit the emoticon properties.
        QTextCharFormat plain;
        cur.insertText(QStringLiteral(" "), plain);
        edit_->setTextCursor(cur);
        edit_->setCurrentCharFormat(plain);
        if (on_changed_)
        {
            on_changed_(edit_->toPlainText().toStdString());
        }
        // See replace_range()'s comment: the QSignalBlocker above suppresses
        // textChanged, so request_capture() must be called explicitly.
        request_capture();
    }

    std::vector<tesseract::MentionSeg> composer_draft() const override
    {
        return edit_ ? tk::qt6::composer_segments(*edit_->document())
                     : std::vector<tesseract::MentionSeg>{};
    }

    void set_mention_colors(const tk::MentionColors& colors) override
    {
        mention_colors_ = colors;
    }

    // Same fragment-scan technique as composer_draft() above, but mutating
    // each matching mention's resource image in place rather than reading
    // it — no document text touched, so this is safe regardless of what's
    // been typed since insert_mention.
    void refresh_mention_avatar(const std::string& user_id, const tk::Image* avatar) override
    {
        if (!edit_ || !avatar)
        {
            return;
        }
        if (!pill_factory_)
        {
            pill_factory_ = tk::qt6::make_factory();
        }
        bool changed = false;
        for (QTextBlock block = edit_->document()->begin(); block.isValid(); block = block.next())
        {
            for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
            {
                QTextFragment frag = it.fragment();
                if (!frag.isValid())
                {
                    continue;
                }
                QTextCharFormat cf = frag.charFormat();
                if (!cf.hasProperty(PropMentionDisplay) || cf.property(PropMentionIsRoom).toBool())
                {
                    continue;
                }
                if (cf.property(PropMentionUserId).toString().toStdString() != user_id)
                {
                    continue;
                }
                QTextImageFormat imgfmt = cf.toImageFormat();
                if (!imgfmt.isValid())
                {
                    continue;
                }
                tk::PillSpec spec;
                spec.text = cf.property(PropMentionDisplay).toString().toStdString();
                spec.kind = tk::PillKind::User;
                spec.image = avatar;
                spec.bg = mention_colors_.bg;
                spec.fg = mention_colors_.fg;
                spec.initials_bg = mention_colors_.initials_bg;
                spec.initials_fg = mention_colors_.initials_fg;
                const qreal scale = edit_->devicePixelRatioF();
                const tk::LineMetrics lm =
                    tk::role_line_metrics(*pill_factory_, tk::FontRole::Body);
                tk::ImageRef pinned =
                    tk::render_pill_bitmap_cached(*pill_factory_, pill_cache_, spec, lm.ascent,
                                                  lm.descent, static_cast<float>(scale));
                if (!pinned)
                {
                    continue;
                }
                const QString res = imgfmt.name();
                edit_->document()->addResource(QTextDocument::ImageResource, QUrl(res),
                                               QVariant(tk::qt6::to_native_image(*pinned)));
                mention_pill_refs_[res] = pinned;
                changed = true;
            }
        }
        if (changed)
        {
            // Forces the layout to re-fetch each touched resource rather
            // than keep painting whatever image it already resolved.
            edit_->document()->markContentsDirty(0, edit_->document()->characterCount());
        }
    }

    // Mirrors refresh_mention_avatar above, but for every @room pill
    // instead of matching a specific user id.
    void refresh_room_mention_avatar(const tk::Image* avatar) override
    {
        if (!edit_ || !avatar)
        {
            return;
        }
        if (!pill_factory_)
        {
            pill_factory_ = tk::qt6::make_factory();
        }
        bool changed = false;
        for (QTextBlock block = edit_->document()->begin(); block.isValid(); block = block.next())
        {
            for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it)
            {
                QTextFragment frag = it.fragment();
                if (!frag.isValid())
                {
                    continue;
                }
                QTextCharFormat cf = frag.charFormat();
                if (!cf.hasProperty(PropMentionDisplay) || !cf.property(PropMentionIsRoom).toBool())
                {
                    continue;
                }
                QTextImageFormat imgfmt = cf.toImageFormat();
                if (!imgfmt.isValid())
                {
                    continue;
                }
                tk::PillSpec spec;
                spec.text = "room";
                spec.kind = tk::PillKind::Room;
                spec.image = avatar;
                spec.reserve_leading_visual = true;
                spec.bg = mention_colors_.bg;
                spec.fg = mention_colors_.fg;
                spec.initials_bg = mention_colors_.initials_bg;
                spec.initials_fg = mention_colors_.initials_fg;
                const qreal scale = edit_->devicePixelRatioF();
                const tk::LineMetrics lm =
                    tk::role_line_metrics(*pill_factory_, tk::FontRole::Body);
                tk::ImageRef pinned =
                    tk::render_pill_bitmap_cached(*pill_factory_, pill_cache_, spec, lm.ascent,
                                                  lm.descent, static_cast<float>(scale));
                if (!pinned)
                {
                    continue;
                }
                const QString res = imgfmt.name();
                edit_->document()->addResource(QTextDocument::ImageResource, QUrl(res),
                                               QVariant(tk::qt6::to_native_image(*pinned)));
                mention_pill_refs_[res] = pinned;
                changed = true;
            }
        }
        if (changed)
        {
            edit_->document()->markContentsDirty(0, edit_->document()->characterCount());
        }
    }

    const tk::Image* rendered_image() const override
    {
        return cached_image_.get();
    }
    Rect rendered_image_rect() const override
    {
        if (!edit_)
        {
            return {};
        }
        // See QtNativeTextField::rendered_image_rect — same rationale
        // (set_rect() above narrows the applied height when content is
        // shorter than the rect).
        return {static_cast<float>(edit_->x()), static_cast<float>(edit_->y()),
                static_cast<float>(edit_->width()), static_cast<float>(edit_->height())};
    }
    void set_on_repaint_needed(std::function<void(Rect)> cb) override
    {
        on_repaint_needed_ = std::move(cb);
    }
    void forward_pointer_down(Point world) override
    {
        forward_mouse(QEvent::MouseButtonPress, world, Qt::LeftButton, Qt::LeftButton);
    }
    void forward_pointer_drag(Point world) override
    {
        forward_mouse(QEvent::MouseMove, world, Qt::NoButton, Qt::LeftButton);
    }
    void forward_pointer_up(Point world) override
    {
        forward_mouse(QEvent::MouseButtonRelease, world, Qt::LeftButton, Qt::NoButton);
    }

private:
    // See QtNativeTextField::request_capture — same textChanged/
    // cursorPositionChanged/selectionChanged coalescing rationale, mirrored
    // here for the multi-line control.
    void request_capture()
    {
        if (capture_scheduled_ || !edit_)
        {
            return;
        }
        capture_scheduled_ = true;
        QTimer::singleShot(0, edit_,
                           [this]
                           {
                               capture_scheduled_ = false;
                               refresh_image();
                           });
    }

    // See QtNativeTextField::invalidate_for_scale_change — same rationale,
    // mirrored here for the multi-line control.
    void invalidate_for_scale_change() override
    {
        request_capture();
    }

    // Renders edit_'s viewport (the scrollable text area, not its frame) into
    // a fresh cached_image_ and notifies on_repaint_needed_. See
    // QtNativeTextField::refresh_image for the same idea on the single-line
    // control, including the reentrancy guard's rationale.
    void refresh_image()
    {
        if (rendering_ || !edit_ || edit_->width() <= 0 || edit_->height() <= 0)
        {
            return;
        }
        rendering_ = true;
        // See QtNativeTextField::refresh_image for why has_bg_ switches to
        // an opaque buffer, and why dpr matters — same rationale, mirrored
        // here.
        const qreal dpr = edit_->devicePixelRatioF();
        QImage img(
            QSize(static_cast<int>(edit_->width() * dpr), static_cast<int>(edit_->height() * dpr)),
            has_bg_ ? QImage::Format_RGB32 : QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(dpr);
        img.fill(has_bg_ ? bg_color_ : Qt::transparent);
        QPainter p(&img);
        edit_->render(&p);
        p.end();
        rendering_ = false;
        cached_image_ = make_image(std::move(img));
        if (on_repaint_needed_)
        {
            on_repaint_needed_(rendered_image_rect());
        }
    }

    // See QtNativeTextField::forward_mouse for the base technique — this
    // override additionally must target edit_->viewport(), not edit_ itself.
    // QAbstractScrollArea::event() (QTextEdit's base) unconditionally
    // returns false for mouse events delivered straight to the outer
    // widget — real clicks only ever reach it via the event filter installed
    // on viewport(), which routes into viewportEvent(). Sending to edit_
    // directly left the event unaccepted, and Qt's QApplication::notify()
    // walks any unaccepted mouse event up to parentWidget() (see its
    // MouseButtonPress/Release/Move case) — bouncing it to the Surface,
    // which re-dispatched through the whole tk widget tree back into this
    // same TextArea, forward_mouse again, forever: infinite recursion on
    // every click into a multi-line compose box.
    void forward_mouse(QEvent::Type type, Point world, Qt::MouseButton button,
                       Qt::MouseButtons buttons)
    {
        if (!edit_)
        {
            return;
        }
        QWidget* viewport = edit_->viewport();
        QWidget* target = viewport ? viewport : static_cast<QWidget*>(edit_);
        QPoint local = QPoint(static_cast<int>(world.x), static_cast<int>(world.y)) - edit_->pos();
        if (viewport)
        {
            local -= viewport->pos();
        }
        QMouseEvent ev(type, local, target->mapToGlobal(local), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(target, &ev);
    }

    static int utf8_byte_to_qt_cursor(const QString& qs, int byte_offset)
    {
        QByteArray full = qs.toUtf8();
        byte_offset = std::clamp(byte_offset, 0, static_cast<int>(full.size()));
        return QString::fromUtf8(full.left(byte_offset)).size();
    }

    QPointer<ComposeTextEdit> edit_;
    QPointer<QTimer> blink_timer_;
    bool rendering_ = false;
    QColor bg_color_;
    bool has_bg_ = false;
    // Tracks on_focus_changed_internal_ — see caret_blink_visible() above.
    bool has_focus_ = false;
    // Current canvas-caret blink phase, flipped on each blink_timer_ tick
    // and reset to visible on every focus change — see caret_blink_visible()
    // above and blink_timer_'s connect() callback.
    bool caret_blink_visible_ = true;
    // Guards request_capture()'s pending QTimer::singleShot(0, ...) — see
    // its doc comment.
    bool capture_scheduled_ = false;
    std::unique_ptr<tk::Image> cached_image_;
    std::function<void(Rect)> on_repaint_needed_;
    std::function<void(const std::string&)> on_changed_;
    std::function<void()> on_submit_;
    std::function<void(float)> on_height_changed_;
    tk::MentionColors mention_colors_{tk::Color::rgb(0x2E3B5E), tk::Color::rgb(0xA8C5FF),
                                      tk::Color::rgb(0x1F3A66), tk::Color::rgb(0xBFD8FF)};
    int mention_counter_ = 0;
    int emoticon_counter_ = 0;
    // Lazily created — CanvasFactory is a stateless-ish per-backend wrapper,
    // cheap to own here rather than threading a Surface reference through
    // just for this one rasterization call.
    std::unique_ptr<CanvasFactory> pill_factory_;
    // Small, dedicated mark-and-sweep cache for rasterized mention-pill
    // bitmaps — see the macOS backend's identical pill_cache_ comment for
    // why this is a separate small budget rather than reusing the app's
    // network-media caches.
    tk::PixmapCache pill_cache_{4u * 1024u * 1024u, std::chrono::seconds{30}};
    // Pins pill_cache_ entries un-evictable for as long as their resource
    // name (e.g. "tesseract-mention://5") is still referenced by a
    // PropMentionDisplay-tagged image format in the document — see
    // prune_stale_pill_pins(), which drops an entry once its mention is
    // deleted/edited away.
    QHash<QString, tk::ImageRef> mention_pill_refs_;
    float last_height_ = 0.f;
    // Mirrors whatever was last passed to set_placeholder() — natural_height()
    // needs the string itself (not just what edit_ is showing) to measure a
    // wrapped placeholder while the document is empty.
    std::string placeholder_;
    // Tracks the last value passed to set_visible(). Construction-time
    // default mirrors a freshly-created QPlainTextEdit, which is visible
    // until something hides it.
    bool visible_ = true;
};

// ─────────────────────────────────────────────────────────────────────────
//  QtPopupSurfaceHandle — sibling-QWidget-backed tk::PopupSurfaceHandle
// ─────────────────────────────────────────────────────────────────────────
//
// One per Host::make_popup_surface(). Mirrors the hand-rolled pattern
// previously duplicated per popup type in each shell's RoomWindow.cpp
// (mention/slash/shortcode/gif popups): a QWidget parented to the anchor
// surface's own top-level window (a *sibling* of the canvas Surface, not a
// descendant of it — the only way Qt lets one widget's paint content occlude
// another's), embedding its own tk::qt6::Surface via a zero-margin layout.
//
// Inherits QObject (no Q_OBJECT/moc needed — only eventFilter() is
// overridden, no signals/slots) purely so it can install itself as an
// app-wide event filter while visible, to detect an outside click and fire
// on_dismiss_requested() — mirrors the identical qApp->installEventFilter/
// removeEventFilter pattern each shell's MainWindow::eventFilter previously
// hand-rolled per popup type (checking the click's global position against
// the popup frame's rect). Only installed when a caller actually sets
// on_dismiss_requested (ComboBox/LanguagePicker don't: they dismiss via
// native-field blur / tk-level click-outside handling instead).
class QtPopupSurfaceHandle : public QObject, public tk::PopupSurfaceHandle
{
public:
    QtPopupSurfaceHandle(Surface* anchor_surface, const Theme& theme)
        : anchor_surface_(anchor_surface)
    {
        QWidget* parent_window = anchor_surface_ ? anchor_surface_->window() : nullptr;
        frame_ = new QWidget(parent_window);
        frame_->setFocusPolicy(Qt::NoFocus);
        surface_ = std::make_unique<Surface>(theme, frame_, /*transparent=*/false);
        surface_->setFocusPolicy(Qt::NoFocus);
        surface_->set_takes_focus_on_click(false);
        auto* lay = new QVBoxLayout(frame_);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(0);
        lay->addWidget(surface_.get());
        frame_->hide();
    }

    ~QtPopupSurfaceHandle() override
    {
        if (filter_installed_)
        {
            qApp->removeEventFilter(this);
        }
        surface_.reset(); // remove the Surface QWidget from frame_'s children first
        delete frame_;    // then delete the now-childless frame_
    }

    void set_root(std::unique_ptr<Widget> root) override
    {
        surface_->set_root(std::move(root));
    }

    void set_rect(Rect anchor_world_rect, Size size, tk::PopupPlacement placement) override
    {
        if (!anchor_surface_ || !frame_)
        {
            return;
        }
        QWidget* window = anchor_surface_->window();
        QPoint pc = anchor_surface_->mapTo(window, QPoint(static_cast<int>(anchor_world_rect.x),
                                                          static_cast<int>(anchor_world_rect.y)));
        QRect work = window->rect();
        // Never larger than the window it has to fit in.
        const int w = std::max(1, std::min(static_cast<int>(size.w), work.width()));
        const int h = std::max(1, std::min(static_cast<int>(size.h), work.height()));
        int x = pc.x();
        const int y_above = pc.y() - h - 4;
        const int y_below = pc.y() + static_cast<int>(anchor_world_rect.h) + 4;
        int y;
        if (placement == tk::PopupPlacement::PreferAbove)
        {
            y = (y_above >= work.top()) ? y_above : y_below;
        }
        else
        {
            y = (y_below + h <= work.bottom()) ? y_below : y_above;
        }
        // Not std::clamp: a popup as wide as the window makes hi < lo.
        x = std::max(work.left(), std::min(x, work.right() - w));
        y = std::max(work.top(), std::min(y, work.bottom() - h));
        frame_->setGeometry(x, y, w, h);
        surface_->resize(w, h);
        surface_->relayout();
        apply_mask_(w, h);
    }

    void set_corner_radius(float radius_dip) override
    {
        radius_ = radius_dip;
        if (frame_)
        {
            apply_mask_(frame_->width(), frame_->height());
        }
    }

    void set_visible(bool visible) override
    {
        if (visible == visible_)
        {
            return;
        }
        visible_ = visible;
        if (visible)
        {
            frame_->show();
            frame_->raise();
            if (on_dismiss_requested && !filter_installed_)
            {
                qApp->installEventFilter(this);
                filter_installed_ = true;
            }
        }
        else
        {
            frame_->hide();
            if (filter_installed_)
            {
                qApp->removeEventFilter(this);
                filter_installed_ = false;
            }
        }
    }

    bool visible() const override
    {
        return visible_;
    }

    tk::Host* popup_host() override
    {
        return &surface_->host();
    }

    void set_theme(const Theme& theme) override
    {
        surface_->set_theme(theme);
        if (surface_->root())
        {
            surface_->root()->apply_theme(theme);
        }
    }

    void request_repaint() override
    {
        surface_->update();
    }

    void request_relayout() override
    {
        surface_->relayout();
    }

    void set_anim_cache(const tk::AnimImageCache* cache) override
    {
        surface_->set_anim_cache(cache);
    }

    void update_anim_regions() override
    {
        surface_->update_anim_regions();
    }

    // Hard-clip the frame to a rounded rect so a content card that paints its
    // own rounded background doesn't show square corners of the surface behind.
    void apply_mask_(int w, int h)
    {
        if (!frame_)
        {
            return;
        }
        if (radius_ <= 0.f)
        {
            frame_->clearMask();
            return;
        }
        QPainterPath path;
        path.addRoundedRect(QRectF(0, 0, w, h), radius_, radius_);
        frame_->setMask(QRegion(path.toFillPolygon().toPolygon()));
    }
    float radius_ = 0.f;

protected:
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        if (visible_ && event->type() == QEvent::MouseButtonPress)
        {
            auto* me = static_cast<QMouseEvent*>(event);
            const QPoint global = me->globalPosition().toPoint();
            // mapFromGlobal() yields a point in the frame's own coordinate
            // space (origin at its top-left) — test against rect() (0,0,w,h),
            // not geometry() (parent-relative), or every press including
            // ones inside the popup would look "outside".
            if (!frame_->rect().contains(frame_->mapFromGlobal(global)))
            {
                if (on_dismiss_requested)
                {
                    on_dismiss_requested();
                }
            }
        }
        return QObject::eventFilter(obj, event);
    }

private:
    Surface* anchor_surface_ = nullptr;
    QWidget* frame_ = nullptr;
    std::unique_ptr<Surface> surface_;
    bool visible_ = false;
    bool filter_installed_ = false;
};

// ─────────────────────────────────────────────────────────────────────────
//  Host — tk::Host impl + glue between Surface QWidget and the tree
// ─────────────────────────────────────────────────────────────────────────

// Inherits QObject (no Q_OBJECT/moc needed — only eventFilter() is
// overridden, no signals/slots) purely to install itself as an app-wide
// event filter for Ctrl-release detection — see eventFilter()'s own doc
// comment below, and tk::Host::set_on_ctrl_key_up() in host.h. Mirrors
// QtPopupSurfaceHandle's identical technique for outside-click dismissal
// above.
class Host : public tk::Host, public tk::AnimDamageSink, public QObject
{
public:
    Host(Surface* surface, const Theme& theme, bool transparent = false)
        : surface_(surface), theme_(&theme), factory_(make_factory()), transparent_(transparent)
    {
        qApp->installEventFilter(this);
    }

    ~Host() override
    {
        qApp->removeEventFilter(this);
    }

    std::vector<FontFamilyInfo> list_font_families() override
    {
        static const std::vector<FontFamilyInfo> cached = []
        {
            std::vector<FontFamilyInfo> out;
            for (const QString& f : QFontDatabase::families())
            {
                out.push_back({f.toStdString(), QFontDatabase::isFixedPitch(f)});
            }
            return out; // QFontDatabase::families() is already sorted + unique
        }();
        return cached;
    }

    // Cursor requested by the hovered tk widget (Widget::cursor()); the
    // shells' link/sidebar hooks write to the same Surface cursor slot.
    void apply_cursor_(tk::CursorShape shape) override
    {
        if (!surface_)
        {
            return;
        }
        Qt::CursorShape c = Qt::ArrowCursor;
        switch (shape)
        {
        case tk::CursorShape::Default:
            c = Qt::ArrowCursor;
            break;
        case tk::CursorShape::Pointer:
            c = Qt::PointingHandCursor;
            break;
        case tk::CursorShape::Text:
            c = Qt::IBeamCursor;
            break;
        case tk::CursorShape::Grab:
            c = Qt::OpenHandCursor;
            break;
        case tk::CursorShape::Grabbing:
            c = Qt::ClosedHandCursor;
            break;
        case tk::CursorShape::ResizeH:
            c = Qt::SplitHCursor;
            break;
        }
        surface_->setCursor(c);
    }

    bool apply_pointer_lock_(bool locked) override
    {
        return surface_ != nullptr && surface_->set_pointer_locked(locked);
    }

    // The Surface's lock delivers here.
    void on_pointer_motion(float dx, float dy)
    {
        dispatch_pointer_motion(dx, dy);
    }

    void on_pointer_lock_lost()
    {
        defer_pointer_lock_lost(); // arrives inside the lock object's own callback
    }

    void request_repaint() override
    {
        if (surface_)
        {
            surface_->update();
        }
    }

    // Scoped repaint for canvas-drawn native text controls (see
    // NativeTextField::set_on_repaint_needed's doc comment in host.h) —
    // same rect-scoped QWidget::update(QRect) primitive invalidate_anim_
    // damage() already uses for animated-image damage, just driven by a
    // caller-supplied rect instead of the anim-damage list.
    void request_repaint_rect(Rect world) override
    {
        if (!surface_)
        {
            return;
        }
        const int x = static_cast<int>(std::floor(world.x));
        const int y = static_cast<int>(std::floor(world.y));
        const int w = static_cast<int>(std::ceil(world.x + world.w)) - x;
        const int h = static_cast<int>(std::ceil(world.y + world.h)) - y;
        // Pad by 1px so anti-aliased edges are not clipped.
        surface_->update(QRect(x - 1, y - 1, w + 2, h + 2));
    }

    void request_relayout() override
    {
        // relayout() (below) only re-runs measure()/arrange() — it doesn't
        // repaint itself on this backend, unlike GTK4/Win32/macOS.
        relayout();
        request_repaint();
    }

    // Point the damage sink at the shell's animation cache so it can tell
    // animated keys (worth partial-repainting) from static ones.
    void set_anim_cache(const AnimImageCache* cache)
    {
        anim_cache_ = cache;
    }

    // AnimDamageSink: record the on-screen rect of an animated image drawn
    // during the current paint pass. Static images (not in the anim cache)
    // are ignored — only animated content needs per-frame invalidation.
    void note_image(const tk::CacheKey& key, Rect world) override
    {
        if (anim_cache_ && anim_cache_->has(key))
        {
            anim_damage_.push_back(world);
        }
    }

    // Invalidate just the regions occupied by animated images on the last
    // paint, instead of the whole surface. Falls back to a full repaint when
    // no animated rects were recorded (e.g. the first frame after a GIF is
    // decoded, before it has been painted once).
    void invalidate_anim_damage()
    {
        if (!surface_)
        {
            return;
        }
        if (anim_damage_.empty())
        {
            surface_->update();
            return;
        }
        for (const auto& r : anim_damage_)
        {
            const int x = static_cast<int>(std::floor(r.x));
            const int y = static_cast<int>(std::floor(r.y));
            const int w = static_cast<int>(std::ceil(r.x + r.w)) - x;
            const int h = static_cast<int>(std::ceil(r.y + r.h)) - y;
            // Pad by 1px so anti-aliased edges are not clipped.
            surface_->update(QRect(x - 1, y - 1, w + 2, h + 2));
        }
    }

    void post_to_ui(std::function<void()> task) override
    {
        // QMetaObject::invokeMethod with a queued connection lands `task`
        // on the QObject's thread (the GUI thread, for surface_).
        if (!surface_)
        {
            // The surface is gone, so the task never runs. Log the first one,
            // which is the only one a caller that must run exactly once would
            // otherwise miss.
            static bool warned = false;
            if (!warned)
            {
                warned = true;
                qWarning("post_to_ui: surface destroyed; dropping UI task");
            }
            return;
        }
        QMetaObject::invokeMethod(surface_, std::move(task), Qt::QueuedConnection);
    }

    void post_delayed(int ms, std::function<void()> fn) override
    {
        // surface_ is the context object: if it's destroyed before the
        // timer fires, Qt cancels the callback automatically.
        if (!surface_)
        {
            return;
        }
        QTimer::singleShot(ms, surface_, std::move(fn));
    }

    bool is_network_available() const override
    {
        auto* info = QNetworkInformation::instance();
        if (!info)
        {
            QNetworkInformation::loadDefaultBackend();
            info = QNetworkInformation::instance();
        }
        if (!info)
        {
            return true; // no reachability backend loaded — don't block
        }
        // Only "no network at all" blocks. Local, Site and Unknown mean a link
        // exists (a LAN, VPN or intranet homeserver may still be reachable),
        // and a disabled or failed connectivity check reports Unknown.
        return info->reachability() != QNetworkInformation::Reachability::Disconnected;
    }

    std::unique_ptr<NativeTextField> make_text_field() override
    {
        if (!surface_)
        {
            return nullptr;
        }
        return std::make_unique<QtNativeTextField>(surface_, occlusion_);
    }

    std::unique_ptr<NativeTextArea> make_text_area() override
    {
        if (!surface_)
        {
            return nullptr;
        }
        auto area = std::make_unique<QtNativeTextArea>(surface_, occlusion_);
        area->set_file_context(this,
                               [this](const std::string& message)
                               {
                                   surface_->report_file_error(message);
                               });
        return area;
    }

    std::unique_ptr<tk::PopupSurfaceHandle> make_popup_surface() override
    {
        if (!surface_)
        {
            return nullptr;
        }
        return std::make_unique<QtPopupSurfaceHandle>(surface_, *theme_);
    }

    std::unique_ptr<AudioPlayer> make_audio_player() override;
    std::unique_ptr<AudioCapture> make_audio_capture() override;
    std::unique_ptr<VideoPlayer> make_video_player() override;
    std::unique_ptr<AudioPlayback> make_audio_playback() override;

    std::vector<tk::DeviceListing> enumerate_audio_inputs() const override;
    std::vector<tk::DeviceListing> enumerate_audio_outputs() const override;
    std::vector<tk::DeviceListing> enumerate_cameras() const override;

    EncodedImage encode_for_send(const std::uint8_t* data, std::size_t len, bool compress) override
    {
        return encode_image_(data, len, compress);
    }

    ImageEncoder image_encoder() override
    {
        return &encode_image_;
    }

    static EncodedImage encode_image_(const std::uint8_t* data, std::size_t len, bool compress)
    {
        EncodedImage out{};
        if (!data || len == 0)
        {
            return out;
        }

        // Refuse over-budget images before any codec allocates, as the receive
        // path does (tk/image_sniff.h); an empty result is refused upstream.
        const std::span<const std::uint8_t> view(data, len);
        if (!tk::decode_size_allowed(view, tk::bytes_may_be_animated(view)))
        {
            return out;
        }

        // Decode once so we can read the size + mime even on the
        // pass-through path. QImageReader sniffs format from the bytes.
        QByteArray src(reinterpret_cast<const char*>(data), static_cast<int>(len));
        QBuffer src_buf(&src);
        src_buf.open(QIODevice::ReadOnly);
        QImageReader reader(&src_buf);
        // Bake in EXIF orientation: the JPEG re-encode below drops the tag.
        reader.setAutoTransform(true);
        QImage img = reader.read();
        if (img.isNull())
        {
            return out;
        }

        const int src_w = img.width();
        const int src_h = img.height();
        QByteArray fmt = reader.format();

        if (!compress)
        {
            out.bytes.assign(reinterpret_cast<const std::uint8_t*>(src.constData()),
                             reinterpret_cast<const std::uint8_t*>(src.constData()) + src.size());
            if (fmt == "png")
            {
                out.mime = "image/png";
            }
            else if (fmt == "jpeg" || fmt == "jpg")
            {
                out.mime = "image/jpeg";
            }
            else if (fmt == "webp")
            {
                out.mime = "image/webp";
            }
            else if (fmt == "bmp")
            {
                out.mime = "image/bmp";
            }
            else if (fmt == "gif")
            {
                out.mime = "image/gif";
            }
            else
            {
                out.mime =
                    "image/" + std::string(fmt.constData(), static_cast<std::size_t>(fmt.size()));
            }
            out.width = static_cast<std::uint32_t>(src_w);
            out.height = static_cast<std::uint32_t>(src_h);
            return out;
        }

        // Cap to 1600×1200, preserving aspect ratio.
        constexpr int kMaxW = 1600;
        constexpr int kMaxH = 1200;
        if (src_w > kMaxW || src_h > kMaxH)
        {
            img = img.scaled(kMaxW, kMaxH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }

        // JPEG has no alpha, and transparent pixels would come out black.
        if (img.hasAlphaChannel())
        {
            QImage flat(img.size(), QImage::Format_RGB32);
            flat.fill(Qt::white);
            QPainter(&flat).drawImage(0, 0, img);
            img = flat;
        }

        QByteArray dst;
        QBuffer dst_buf(&dst);
        dst_buf.open(QIODevice::WriteOnly);
        QImageWriter writer(&dst_buf, "JPEG");
        writer.setQuality(75);
        if (!writer.write(img))
        {
            return EncodedImage{};
        }

        out.bytes.assign(reinterpret_cast<const std::uint8_t*>(dst.constData()),
                         reinterpret_cast<const std::uint8_t*>(dst.constData()) + dst.size());
        out.mime = "image/jpeg";
        out.width = static_cast<std::uint32_t>(img.width());
        out.height = static_cast<std::uint32_t>(img.height());
        return out;
    }

    void set_clipboard_text(std::string_view text) override
    {
        QGuiApplication::clipboard()->setText(
            QString::fromUtf8(text.data(), static_cast<int>(text.size())));
    }

    void set_clipboard_secret(std::string_view text) override
    {
        auto* mime = new QMimeData;
        mime->setText(QString::fromUtf8(text.data(), static_cast<int>(text.size())));
        // Klipper's (and others') "don't keep this in the history" hint.
        mime->setData(QStringLiteral("x-kde-passwordManagerHint"), QByteArrayLiteral("secret"));
        QGuiApplication::clipboard()->setMimeData(mime);
    }

    bool set_clipboard_image(std::span<const std::uint8_t> encoded_bytes) override
    {
        if (encoded_bytes.empty() || !tk::decode_size_allowed(encoded_bytes, /*animated=*/false))
        {
            return false;
        }
        const QByteArray raw(reinterpret_cast<const char*>(encoded_bytes.data()),
                             static_cast<int>(encoded_bytes.size()));
        QImage img;
        if (!img.loadFromData(raw))
        {
            return false;
        }

        // Sniff the container so the suggested filename gets a sensible
        // extension (png / jpeg / gif / webp).
        QByteArray fmt;
        {
            QBuffer buf;
            buf.setData(raw);
            if (buf.open(QIODevice::ReadOnly))
            {
                fmt = QImageReader(&buf).format();
            }
        }
        if (fmt.isEmpty())
        {
            fmt = "png";
        }

        auto* mime = new QMimeData;
        mime->setImageData(img);
        // KDE Klipper drops image-only clipboard entries when the user has
        // "Ignore images" enabled (a common default), UNLESS the data carries
        // the x-kde-force-image-copy flag — this is exactly how Spectacle gets
        // screenshots into the history (see Spectacle ExportManager.cpp and
        // Klipper historymodel.cpp checkClipData). The flag is an inert extra
        // format on non-KDE platforms.
        mime->setData(QStringLiteral("x-kde-force-image-copy"), QByteArray());
        // An animated GIF/WebP also goes out as its original bytes so apps
        // that understand it keep the animation; the still above stays the
        // fallback for the rest.
        if (tk::bytes_may_be_animated(encoded_bytes))
        {
            const std::string_view anim_mime = tk::sniff_image_mime(encoded_bytes);
            if (anim_mime == "image/gif" || anim_mime == "image/webp")
            {
                mime->setData(
                    QString::fromLatin1(anim_mime.data(), static_cast<qsizetype>(anim_mime.size())),
                    raw);
            }
        }
        // Also advertise a suggested filename so pasting into a save dialog /
        // Dolphin proposes a sensible name rather than "Untitled".
        mime->setData(QStringLiteral("application/x-kde-suggestedfilename"), "image." + fmt);
        QGuiApplication::clipboard()->setMimeData(mime);
        return true;
    }

    // ── Internal accessors used by Surface ────────────────────────────
    void set_root(std::unique_ptr<Widget> root)
    {
        auto wrapper = create_root_widget<RootWidget>(this);
        wrapper->add_child(std::move(root));
        root_ = std::move(wrapper);
        relayout();
    }
    Widget* root() const
    {
        return root_.get();
    }
    const Theme& theme() const override
    {
        return *theme_;
    }
    void set_theme(const Theme& t)
    {
        theme_ = &t;
    }
    CanvasFactory& factory()
    {
        return *factory_;
    }

    void relayout()
    {
        if (!root_ || !surface_)
        {
            return;
        }
        LayoutCtx ctx{*factory_, *theme_};
        Rect bounds{0, 0, static_cast<float>(surface_->width()),
                    static_cast<float>(surface_->height())};
        begin_relayout_pass_();
        root_->measure(ctx, {bounds.w, bounds.h});
        root_->arrange(ctx, bounds);
        end_relayout_pass_();
        for (auto& cb : layout_listeners_)
        {
            cb();
        }
    }

    void add_layout_listener(std::function<void()> cb)
    {
        layout_listeners_.push_back(std::move(cb));
    }

    void paint(QPainter& painter)
    {
        if (!root_)
        {
            return;
        }
        auto canvas = make_canvas(painter);
        canvas->clear(transparent_ ? Color{0, 0, 0, 0} : theme_->palette.bg);
        anim_damage_.clear();
        pending_popup_.reset();
        pending_popup_trigger_.reset();
        run_pre_paint_hook_();
        PaintCtx ctx{*canvas, *factory_, *theme_, this, this};
        root_->paint(ctx);
        popup_ = pending_popup_;
        popup_trigger_ = pending_popup_trigger_;
        refresh_popup_occlusion_();
        root_->paint_overlay(ctx);
        const Rect surface_bounds{0, 0, static_cast<float>(surface_->width()),
                                  static_cast<float>(surface_->height())};
        paint_tooltip_overlay(ctx, surface_bounds);
        paint_focus_overlay(ctx);
        paint_toast_overlay(ctx, surface_bounds);
        paint_drag_overlay(ctx, surface_bounds);
    }

    // Pointer-event entry points. Each translates the native event to a
    // world-space Point (already done by the Surface) and forwards to the
    // shared Host::dispatch_pointer_* state machine.
    void on_pointer_down(Point local)
    {
        dispatch_pointer_down(local);
    }

    void on_right_click(Point local)
    {
        dispatch_right_click(local);
    }

    void on_pointer_up(Point local)
    {
        dispatch_pointer_up(local);
    }

    void on_pointer_move(Point local)
    {
        dispatch_pointer_move(local);
    }

    void on_pointer_leave()
    {
        dispatch_pointer_leave();
    }

    void on_wheel(Point local, float dx, float dy, bool is_touchpad = false)
    {
        fire_user_activity_();
        if (!root_)
        {
            return;
        }
        if (dispatch_wheel(local, dx, dy, is_touchpad))
        {
            request_repaint();
            on_pointer_move(local);
        }
    }

    bool on_key_down(const KeyEvent& event)
    {
        return dispatch_key_down(event);
    }

    bool on_key_up(const KeyEvent& event)
    {
        return dispatch_key_up(event);
    }

    void on_keys_released()
    {
        dispatch_keys_released();
    }

    // Dropped-file entry point, mirroring on_pointer_down/on_wheel above:
    // forwards to the shared Host::dispatch_file_drop tree walk.
    Widget* on_file_drop(Point world, FileDropPayload& payload)
    {
        return dispatch_file_drop(world, payload);
    }

    // Drag-hover entry points, mirroring on_file_drop above.
    Widget* on_native_drag_hover(Point world)
    {
        return dispatch_native_drag_hover(world);
    }
    void on_native_drag_leave()
    {
        dispatch_native_drag_leave();
    }

    void detach_surface()
    {
        surface_ = nullptr;
    }

protected:
    Widget* input_root_() const override
    {
        return root_.get();
    }

public:
    std::uint16_t supported_emoji_version() override
    {
        return tk::cached_emoji_version(
            []
            {
                return tk::qt6::make_factory();
            });
    }

protected:
    // See tk::Host::claim_native_focus_container_'s doc comment: the newly
    // tk-focused widget has no native Qt control of its own (e.g. a plain
    // Button reached via Tab from the compose box), so nothing would
    // otherwise hold real Qt keyboard focus — leaving subsequent key
    // presses (the very next Tab) with no widget to deliver them to. Park
    // real Qt focus back on the Surface itself, mirroring the same
    // `holds_native_focus()`-conditioned grab Surface::mousePressEvent
    // already does for the mouse-click path.
    void claim_native_focus_container_() override
    {
        if (surface_)
        {
            surface_->setFocus(Qt::OtherFocusReason);
        }
    }

    // Announces ordinary tk-level Tab-focus moves to AT-SPI/Orca — without
    // this, only ListView/GridView row navigation was ever reported (see
    // hook_selection_changed() in qt_accessible.cpp), and nothing (a plain
    // Button, a TextField/TextArea) landing tk-level keyboard focus was
    // announced at all. See tk::Host::on_focus_changed_'s doc comment.
    void on_focus_changed_(Widget* old, Widget* now) override
    {
        notify_focus_changed(surface_, old, now);
    }

    void on_announce_(const std::string& text, Politeness p) override
    {
        tk::qt6::announce(surface_, text, p == Politeness::Assertive);
    }

    // Commits the Ctrl+Tab MRU room switcher (tk::Host::fire_ctrl_key_up_,
    // see its doc comment in host.h) on Ctrl release. An app-wide event
    // filter is used rather than a Surface::keyReleaseEvent override for the
    // same reason the Ctrl+K accelerator is application-scoped: a focused
    // native QLineEdit/QTextEdit (compose box, room search) consumes the key
    // release itself and never lets it reach Surface's own event handlers.
    // isAutoRepeat() is irrelevant here (a modifier key alone doesn't
    // auto-repeat its own release), included only for parity with how a
    // plain key's release would be filtered.
    bool eventFilter(QObject* obj, QEvent* event) override
    {
        if (event->type() == QEvent::WindowDeactivate)
        {
            // Releases that happen while another window is active never
            // arrive here, so drop any held keys now.
            dispatch_keys_released();
        }
        if (event->type() == QEvent::KeyRelease)
        {
            auto* ke = static_cast<QKeyEvent*>(event);
            if (ke->key() == Qt::Key_Control && !ke->isAutoRepeat())
            {
                fire_ctrl_key_up_();
            }
        }
        return QObject::eventFilter(obj, event);
    }

private:
    // Re-mask every native text control when the open popup changed or
    // moved since the last frame — see QtOcclusionRegistry.
    void refresh_popup_occlusion_()
    {
        const Widget* p = popup();
        const Rect r = p ? p->bounds() : Rect{};
        if (p == occlusion_popup_ && r.x == occlusion_popup_rect_.x &&
            r.y == occlusion_popup_rect_.y && r.w == occlusion_popup_rect_.w &&
            r.h == occlusion_popup_rect_.h)
        {
            return;
        }
        occlusion_popup_ = p;
        occlusion_popup_rect_ = r;
        occlusion_->refresh_all();
    }

    Surface* surface_;
    const Theme* theme_;
    std::unique_ptr<CanvasFactory> factory_;
    bool transparent_ = false;
    // Declared before root_ so it outlives every native control root_'s
    // widgets own (they unregister from it on destruction).
    std::shared_ptr<QtOcclusionRegistry> occlusion_ = std::make_shared<QtOcclusionRegistry>();
    const Widget* occlusion_popup_ = nullptr; // identity only, never deref'd
    Rect occlusion_popup_rect_{};
    std::unique_ptr<Widget> root_;
    std::vector<std::function<void()>> layout_listeners_;
    const AnimImageCache* anim_cache_ = nullptr;
    std::vector<Rect> anim_damage_;
};

// ─────────────────────────────────────────────────────────────────────────
//  Surface — QWidget that owns the host + dispatches events
// ─────────────────────────────────────────────────────────────────────────

Surface::Surface(const Theme& theme, QWidget* parent, bool transparent)
    : QWidget(parent), host_(std::make_unique<Host>(this, theme, transparent))
{
    if (transparent)
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_NoSystemBackground);
    }
    else
    {
        setAttribute(Qt::WA_OpaquePaintEvent, true);
    }
    setMouseTracking(true);
    // Deliberately Qt::TabFocus, not Qt::StrongFocus: the ClickFocus bit
    // makes Qt's OWN internal event delivery grab real focus onto this
    // widget on every mouse press, entirely independent of (and before)
    // anything mousePressEvent() below does — no override of
    // mousePressEvent can suppress it, since it's applied by Qt itself
    // ahead of virtual dispatch. That silently stole native focus back
    // from a tk::TextField/TextArea (e.g. the compose box) on every single
    // click anywhere in the canvas, including clicks on parts of the UI
    // that never claim tk-level focus at all. TabFocus keeps Tab-key
    // traversal and programmatic setFocus() (both this constructor's own
    // calls and QWidget::setFocus() in general are unaffected by
    // focusPolicy) while leaving mousePressEvent's own explicit,
    // conditional setFocus() call the sole decider for mouse-driven focus.
    setFocusPolicy(Qt::TabFocus);
    // Drop routing is now automatic (tree-dispatched via
    // Host::dispatch_file_drop), so every Surface accepts drops
    // unconditionally rather than only once a handler was registered.
    setAcceptDrops(true);
    register_accessible_surface(this);
}

Surface::~Surface()
{
    unregister_accessible_surface(this);
    if (host_)
    {
        host_->detach_surface();
    }
}

tk::Host& Surface::host()
{
    return *host_;
}
CanvasFactory& Surface::factory()
{
    return host_->factory();
}
const Theme& Surface::theme() const
{
    return host_->theme();
}

void Surface::set_root(std::unique_ptr<Widget> root)
{
    host_->set_root(std::move(root));
    update();
}

Widget* Surface::root() const
{
    return host_->root();
}

void Surface::relayout()
{
    host_->relayout();
    update();
}

void Surface::set_theme(const Theme& t)
{
    host_->set_theme(t);
    relayout();
}

void Surface::apply_scale_change(float scale)
{
    if (Widget* r = root())
    {
        r->apply_scale_change(scale);
    }
    if (on_scale_changed_)
    {
        on_scale_changed_(scale);
    }
}

void Surface::set_on_scale_changed(std::function<void(float)> cb)
{
    on_scale_changed_ = std::move(cb);
}

void Surface::set_anim_cache(const AnimImageCache* cache)
{
    host_->set_anim_cache(cache);
}

void Surface::update_anim_regions()
{
    host_->invalidate_anim_damage();
}

void Surface::add_layout_listener(std::function<void()> cb)
{
    host_->add_layout_listener(std::move(cb));
}

void Surface::report_file_error(const std::string& message)
{
    if (on_file_drop_error_)
    {
        on_file_drop_error_(message);
    }
}

void Surface::set_on_file_drop_error(FileDropErrorHandler cb)
{
    on_file_drop_error_ = std::move(cb);
}

namespace
{

bool drop_is_acceptable(const QMimeData* md)
{
    if (!md)
    {
        return false;
    }
    if (md->hasUrls())
    {
        for (const QUrl& u : md->urls())
        {
            if (u.isLocalFile() || is_remote_url(u))
            {
                return true;
            }
        }
    }
    return md->hasImage();
}

Key key_from_qt(int key)
{
    switch (key)
    {
    case Qt::Key_Escape:
        return Key::Escape;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        return Key::Enter;
    case Qt::Key_Space:
        return Key::Space;
    case Qt::Key_Tab:
        return Key::Tab;
    case Qt::Key_Backtab:
        return Key::Backtab;
    case Qt::Key_Up:
        return Key::Up;
    case Qt::Key_Down:
        return Key::Down;
    case Qt::Key_Left:
        return Key::Left;
    case Qt::Key_Right:
        return Key::Right;
    case Qt::Key_Home:
        return Key::Home;
    case Qt::Key_End:
        return Key::End;
    case Qt::Key_PageUp:
        return Key::PageUp;
    case Qt::Key_PageDown:
        return Key::PageDown;
    case Qt::Key_Backspace:
        return Key::Backspace;
    case Qt::Key_Delete:
        return Key::Delete;
    case Qt::Key_Menu:
        return Key::Menu;
    case Qt::Key_F10:
        return Key::F10;
    case Qt::Key_F1:
        return Key::F1;
    default:
        return Key::Unknown;
    }
}

std::string character_text_from_qt(QKeyEvent* e)
{
    const int key = e->key();
    // A Ctrl/Meta shortcut on a non-Latin layout (Cyrillic, Greek, ...)
    // carries the layout's own letter in text() — Ctrl+C arrives as "с" —
    // so shared shortcut matching on 'c' would never fire. Qt's xkb
    // backend already maps key() to the Latin key on the same physical key
    // for modified presses (that's how QShortcut matches them), so prefer it.
    if ((e->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) && key >= Qt::Key_A &&
        key <= Qt::Key_Z)
    {
        const char base = (e->modifiers() & Qt::ShiftModifier) ? 'A' : 'a';
        return std::string(1, static_cast<char>(base + key - Qt::Key_A));
    }

    const QString text = e->text();
    if (!text.isEmpty() && text.front().isPrint())
    {
        return text.toStdString();
    }

    if (key >= Qt::Key_A && key <= Qt::Key_Z)
    {
        const char base = (e->modifiers() & Qt::ShiftModifier) ? 'A' : 'a';
        return std::string(1, static_cast<char>(base + key - Qt::Key_A));
    }
    if (key >= Qt::Key_0 && key <= Qt::Key_9)
    {
        return std::string(1, static_cast<char>('0' + key - Qt::Key_0));
    }
    // Punctuation shortcuts (Ctrl+Shift+.) may arrive with no text; key()
    // is then the character itself.
    if (key > Qt::Key_Space && key <= Qt::Key_AsciiTilde)
    {
        return std::string(1, static_cast<char>(key));
    }
    return {};
}

KeyEvent translate_key_event(QKeyEvent* e)
{
    KeyEvent out{};
    out.key = key_from_qt(e->key());
    out.ctrl = e->modifiers() & Qt::ControlModifier;
    out.shift = e->modifiers() & Qt::ShiftModifier;
    out.alt = e->modifiers() & Qt::AltModifier;
    out.meta = e->modifiers() & Qt::MetaModifier;
    out.repeat = e->isAutoRepeat();
    // XKB keycodes (X11 and Wayland): layout-independent key positions.
    switch (e->nativeScanCode())
    {
    case 25:
        out.physical = PhysicalKey::W;
        break;
    case 65:
        out.physical = PhysicalKey::Space;
        break;
    case 38:
        out.physical = PhysicalKey::A;
        break;
    case 39:
        out.physical = PhysicalKey::S;
        break;
    case 40:
        out.physical = PhysicalKey::D;
        break;
    case 50:
        out.physical = PhysicalKey::ShiftLeft;
        break;
    case 62:
        out.physical = PhysicalKey::ShiftRight;
        break;
    case 37:
        out.physical = PhysicalKey::ControlLeft;
        break;
    case 111:
        out.physical = PhysicalKey::Up;
        break;
    case 116:
        out.physical = PhysicalKey::Down;
        break;
    case 113:
        out.physical = PhysicalKey::Left;
        break;
    case 114:
        out.physical = PhysicalKey::Right;
        break;
    default:
        break;
    }
    if (out.key == Key::Unknown)
    {
        out.text = character_text_from_qt(e);
        if (!out.text.empty())
        {
            out.key = Key::Character;
        }
    }
    return out;
}

} // namespace

void Surface::paintEvent(QPaintEvent* ev)
{
    QPainter painter(this);
    const QRect dirty = ev->rect();
    if (!dirty.isEmpty())
    {
        painter.setClipRect(dirty, Qt::IntersectClip);
    }
    host_->paint(painter);
}

void Surface::resizeEvent(QResizeEvent*)
{
    host_->relayout();
}

void Surface::mousePressEvent(QMouseEvent* e)
{
    tk::Point pt{static_cast<float>(e->position().x()), static_cast<float>(e->position().y())};
    if (e->button() == Qt::LeftButton)
    {
        host_->on_pointer_down(pt);
        // Accept so Qt sets the implicit mouse grab on this surface: without
        // accepting, Qt propagates the press to the parent and the implicit
        // grab is not assigned here, meaning the corresponding release event
        // goes to a different widget and on_pointer_up is never called.
        e->accept();
    }
    else if (e->button() == Qt::RightButton)
    {
        host_->on_right_click(pt);
        e->accept();
    }
    else
    {
        QWidget::mousePressEvent(e);
    }
    // Grab real Qt keyboard focus onto the surface itself only if the click
    // didn't just place tk-level focus on a widget that already manages its
    // own real native focus (tk::TextField/TextArea) — grabbing it here
    // unconditionally would immediately undo the native focus that widget's
    // own on_focus_gained() (reached via Host::dispatch_pointer_down ->
    // request_focus, above) just correctly asserted. A plain canvas widget
    // (or nothing) still needs the surface itself to hold Qt focus, since
    // Surface::keyPressEvent is what feeds Host::dispatch_key_down.
    tk::Widget* focused = host_->focused_widget();
    if (takes_focus_on_click_ && (!focused || !focused->holds_native_focus()))
    {
        setFocus(Qt::MouseFocusReason);
    }
}

void Surface::mouseReleaseEvent(QMouseEvent* e)
{
    if (e->button() == Qt::LeftButton)
    {
        host_->on_pointer_up(
            {static_cast<float>(e->position().x()), static_cast<float>(e->position().y())});
    }
    QWidget::mouseReleaseEvent(e);
}

void Surface::mouseMoveEvent(QMouseEvent* e)
{
    if (pointer_locked_)
    {
        // Wayland reports the motion through the protocol, never here. Elsewhere: how far the
        // cursor got from the centre it was put back on.
        if (!wayland_lock_)
        {
            const QPoint now = e->position().toPoint();
            const QPoint delta = now - lock_center_;
            if (delta != QPoint(0, 0))
            {
                QCursor::setPos(mapToGlobal(lock_center_));
                host_->on_pointer_motion(static_cast<float>(delta.x()),
                                         static_cast<float>(delta.y()));
            }
        }
        return;
    }
    host_->on_pointer_move(
        {static_cast<float>(e->position().x()), static_cast<float>(e->position().y())});
    QWidget::mouseMoveEvent(e);
}

bool Surface::set_pointer_locked(bool locked)
{
    if (locked == pointer_locked_)
    {
        return locked;
    }
    if (!locked)
    {
        pointer_locked_ = false;
        wayland_lock_.reset();
        releaseMouse();
        unsetCursor();
        return false;
    }
#ifdef TESSERACT_QT_WAYLAND_LOCK
    if (auto* app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>())
    {
        auto* native = QGuiApplication::platformNativeInterface();
        // This widget is not a native window of its own: the top-level window's surface is it.
        QWindow* top = window() ? window()->windowHandle() : nullptr;
        auto* surface =
            (native && top)
                ? static_cast<wl_surface*>(native->nativeResourceForWindow("surface", top))
                : nullptr;
        if (surface && tesseract::platform::WaylandPointerLock::available(app->display()))
        {
            auto lock = std::make_unique<tesseract::platform::WaylandPointerLock>();
            const bool ok = lock->lock(
                app->display(), surface, app->pointer(),
                [this](float dx, float dy)
                {
                    host_->on_pointer_motion(dx, dy);
                },
                [this]()
                {
                    // The compositor ended it (focus moved): the shared host tells the owner.
                    host_->on_pointer_lock_lost();
                });
            if (!ok)
            {
                return false;
            }
            wayland_lock_.reset(lock.release());
            pointer_locked_ = true;
            setCursor(Qt::BlankCursor);
            return true;
        }
    }
#endif
    if (QGuiApplication::platformName() == QLatin1String("wayland"))
    {
        return false; // a Wayland client cannot move the cursor itself
    }
    lock_center_ = rect().center();
    pointer_locked_ = true;
    setCursor(Qt::BlankCursor);
    grabMouse();
    QCursor::setPos(mapToGlobal(lock_center_));
    return true;
}

bool Surface::event(QEvent* e)
{
    // See the doc comment on this override in host_qt.h: Key_Tab/Key_Backtab
    // never reach keyPressEvent() below at all once this widget holds real
    // Qt focus — QWidget::event() claims them first for focusNextPrevChild().
    // Handle them here instead, exactly like keyPressEvent() otherwise
    // would, so Tab/Shift-Tab keep driving our own canvas focus traversal.
    // A locked pointer owns the whole keyboard: Qt asks whether this widget wants the key before it
    // triggers an application shortcut (a QShortcut or QAction); say yes so none fires.
    if (e->type() == QEvent::ShortcutOverride && host_->pointer_locked())
    {
        e->accept();
        return true;
    }
    if (e->type() == QEvent::KeyPress)
    {
        auto* ke = static_cast<QKeyEvent*>(e);
        if (ke->key() == Qt::Key_Tab || ke->key() == Qt::Key_Backtab)
        {
            KeyEvent event = translate_key_event(ke);
            if (event.key != Key::Unknown && host_->on_key_down(event))
            {
                e->accept();
                return true;
            }
        }
    }
    // Qt reports a devicePixelRatio change (window dragged to a
    // differently-scaled monitor, or an OS-level scaling setting changed)
    // via this event type, delivered on the widget itself — push it through
    // the whole widget tree so native-control image captures
    // (tk::NativeTextField/NativeTextArea) don't stay stale/blurry. See
    // showEvent() below for the QWindow::screenChanged fallback, which is
    // all Qt < 6.6 gets: QEvent::DevicePixelRatioChange itself was only
    // added in 6.6, and the project's floor is Qt 6.4 (Ubuntu 24.04's apt
    // package, the release CI's actual Linux target) — an in-place OS
    // scaling-setting change with no monitor swap goes uncaught there until
    // something else (a resize, a repaint) reads the new ratio.
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    if (e->type() == QEvent::DevicePixelRatioChange)
    {
        apply_scale_change(static_cast<float>(devicePixelRatioF()));
    }
#endif
    return QWidget::event(e);
}

void Surface::showEvent(QShowEvent* e)
{
    QWidget::showEvent(e);
    if (!screen_changed_connected_)
    {
        if (QWindow* win = window()->windowHandle())
        {
            screen_changed_connected_ = true;
            connect(win, &QWindow::screenChanged, this,
                    [this](QScreen*)
                    {
                        apply_scale_change(static_cast<float>(devicePixelRatioF()));
                    });
        }
    }
}

void Surface::keyPressEvent(QKeyEvent* e)
{
    KeyEvent event = translate_key_event(e);
    // A modifier such as Left Ctrl has a physical key but no logical one; while the pointer is
    // locked the owner still needs it (Left Ctrl releases the capture).
    const bool physical_only = event.physical != PhysicalKey::Unknown && host_->pointer_locked();
    if ((event.key != Key::Unknown || physical_only) && host_->on_key_down(event))
    {
        e->accept();
        return;
    }
    QWidget::keyPressEvent(e);
}

void Surface::keyReleaseEvent(QKeyEvent* e)
{
    if (e->isAutoRepeat())
    {
        QWidget::keyReleaseEvent(e);
        return;
    }
    KeyEvent event = translate_key_event(e);
    if ((event.key != Key::Unknown || event.physical != PhysicalKey::Unknown) &&
        host_->on_key_up(event))
    {
        e->accept();
        return;
    }
    QWidget::keyReleaseEvent(e);
}

void Surface::focusOutEvent(QFocusEvent* e)
{
    host_->on_keys_released();
    QWidget::focusOutEvent(e);
}

void Surface::wheelEvent(QWheelEvent* e)
{
    // A trackpad gesture's first/last event carries a zero pixelDelta as a
    // begin/end marker (no angleDelta either) — not a real physical wheel
    // notch (those are never 0) and not a real scroll sample either.
    // Dispatching it as a "wheel notch" would tell tk::KineticScroller a
    // non-touchpad sample just arrived, cancelling the very momentum this
    // event is supposedly ending. Nothing to scroll and nothing useful to
    // feed the physics with, so just drop it.
    if (e->pixelDelta().isNull() && e->angleDelta().isNull())
    {
        e->accept();
        return;
    }

    // Toolkit convention: positive dy = scroll content *down*.
    // Qt's positive angleDelta.y = scroll *up*, so we invert.
    QPointF pos = e->position();
    float dx, dy;
    QPoint pd = e->pixelDelta();
    // A non-null pixelDelta marks a smooth-scroll device (trackpad), except
    // that Qt >= 6.12 on Wayland also fills it in for physical wheels (15 px
    // per notch). A wheel reports no scroll phase; trackpads on compositors
    // that send phases do, so only phase-less events are treated as wheels.
    const bool is_touchpad =
        !pd.isNull() && (e->phase() != Qt::NoScrollPhase || e->angleDelta().isNull());
    if (is_touchpad)
    {
        // Smooth-scroll device (trackpad): pixel delta is already in px.
        dx = static_cast<float>(pd.x());
        dy = -static_cast<float>(pd.y());
    }
    else
    {
        // Physical mouse wheel: angleDelta in 1/8-degree units, 120 per notch.
        // Scale 0.75 px/unit → 90 px per standard notch, matching Win32.
        QPoint ad = e->angleDelta();
        dx = static_cast<float>(ad.x()) * 0.75f;
        dy = -static_cast<float>(ad.y()) * 0.75f;
    }
    host_->on_wheel({static_cast<float>(pos.x()), static_cast<float>(pos.y())}, dx, dy,
                    is_touchpad);
    e->accept();
}

void Surface::leaveEvent(QEvent* e)
{
    host_->on_pointer_leave();
    QWidget::leaveEvent(e);
}

void Surface::dragEnterEvent(QDragEnterEvent* e)
{
    if (drop_is_acceptable(e->mimeData()))
    {
        e->setDropAction(Qt::CopyAction);
        e->acceptProposedAction();
        host_->on_native_drag_hover(
            {static_cast<float>(e->position().x()), static_cast<float>(e->position().y())});
    }
    else
    {
        e->ignore();
    }
}

void Surface::dragMoveEvent(QDragMoveEvent* e)
{
    if (drop_is_acceptable(e->mimeData()))
    {
        e->setDropAction(Qt::CopyAction);
        e->acceptProposedAction();
        host_->on_native_drag_hover(
            {static_cast<float>(e->position().x()), static_cast<float>(e->position().y())});
    }
    else
    {
        e->ignore();
    }
}

void Surface::dragLeaveEvent(QDragLeaveEvent*)
{
    host_->on_native_drag_leave();
}

void Surface::dropEvent(QDropEvent* e)
{
    host_->on_native_drag_leave();

    const QMimeData* md = e->mimeData();
    if (!md)
    {
        e->ignore();
        return;
    }

    // Same widget-local, DPI-independent logical-pixel space
    // dispatch_pointer_down/mousePressEvent already build tk::Point from
    // (Qt6's position(), not the deprecated Qt5 pos()) — no conversion
    // needed.
    const tk::Point drop_pos{static_cast<float>(e->position().x()),
                             static_cast<float>(e->position().y())};

    bool handled = false;

    // 1) File drops. Accepted now; the files are read off the UI thread, then
    // each is dispatched to the drop point.
    if (md->hasUrls() && has_file_urls(md->urls()))
    {
        load_file_urls(
            this, md->urls(), host_.get(),
            [this, drop_pos](std::vector<tk::FileDropPayload>& files)
            {
                for (tk::FileDropPayload& payload : files)
                {
                    host_->on_file_drop(drop_pos, payload);
                }
            },
            [this](const std::string& message)
            {
                report_file_error(message);
            });
        handled = true;
    }

    // 2) In-app image data (e.g. drag from Firefox / a Qt app). Encode
    // as PNG — mirrors the clipboard-paste fallback. Only fires when no
    // url-bearing files were forwarded.
    if (!handled && md->hasImage())
    {
        const QImage img = qvariant_cast<QImage>(md->imageData());
        if (!img.isNull())
        {
            QByteArray out;
            QBuffer buf(&out);
            buf.open(QIODevice::WriteOnly);
            if (img.save(&buf, "PNG"))
            {
                std::vector<std::uint8_t> bytes(
                    reinterpret_cast<const std::uint8_t*>(out.constData()),
                    reinterpret_cast<const std::uint8_t*>(out.constData()) + out.size());
                tk::FileDropPayload payload{std::move(bytes), "image/png", {}};
                if (host_->on_file_drop(drop_pos, payload))
                {
                    handled = true;
                }
            }
        }
    }

    if (handled)
    {
        e->setDropAction(Qt::CopyAction);
        e->acceptProposedAction();
    }
    else
    {
        e->ignore();
    }
}

// Defined in audio_qt.cpp; wired here so Host::make_audio_player() lives
// next to the rest of the host implementation.
std::unique_ptr<tk::AudioPlayer> make_audio_player_qt();

std::unique_ptr<tk::AudioPlayer> Host::make_audio_player()
{
    return make_audio_player_qt();
}

// Defined in audio_capture_qt.cpp.
std::unique_ptr<tk::AudioCapture> make_audio_capture_qt(tk::AudioCapturePostFn post);

std::unique_ptr<tk::AudioCapture> Host::make_audio_capture()
{
    return make_audio_capture_qt(
        [this](std::function<void()> fn)
        {
            post_to_ui(std::move(fn));
        });
}

// Defined in audio_playback_qt.cpp (in namespace tk::qt6).
std::unique_ptr<::tk::AudioPlayback> make_audio_playback_qt();

std::unique_ptr<::tk::AudioPlayback> Host::make_audio_playback()
{
    return make_audio_playback_qt();
}

// Defined in video_qt.cpp.
std::unique_ptr<tk::VideoPlayer> make_video_player_qt();

std::unique_ptr<tk::VideoPlayer> Host::make_video_player()
{
    return make_video_player_qt();
}

std::vector<tk::DeviceListing> Host::enumerate_audio_inputs() const
{
    std::vector<tk::DeviceListing> result;
    for (const QAudioDevice& dev : QMediaDevices::audioInputs())
    {
        tk::DeviceListing entry;
        entry.id = dev.id().toStdString();
        entry.display_name = dev.description().toStdString();
        result.push_back(std::move(entry));
    }
    return result;
}

std::vector<tk::DeviceListing> Host::enumerate_audio_outputs() const
{
    std::vector<tk::DeviceListing> result;
    for (const QAudioDevice& dev : QMediaDevices::audioOutputs())
    {
        tk::DeviceListing entry;
        entry.id = dev.id().toStdString();
        entry.display_name = dev.description().toStdString();
        result.push_back(std::move(entry));
    }
    return result;
}

std::vector<tk::DeviceListing> Host::enumerate_cameras() const
{
    // Enumeration is shared with the GTK4 shell — see
    // ui/shared/platform/linux/gst_device_listing.cpp.
    // Some webcams offer MJPEG only.
    return tk::enumerate_gst_devices("Video/Source", "video/x-raw;image/jpeg");
}

QString build_menu_qss(const Theme& t)
{
    const auto& p = t.palette;
    // rgba(), not a bare #RRGGBB hex literal: subtle_hover is defined with a
    // real alpha (a translucent tint everywhere else it's used, via
    // canvas.fill_rect alpha-blending) — dropping it here turned the
    // highlighted menu item's background fully opaque, which combined with
    // text_primary being near-black/near-white rendered as unreadable
    // same-on-same text. Qt Style Sheets accept 0-255 alpha directly, so no
    // rescaling is needed. Every other color here is opaque (a == 255), so
    // this is a no-op for them.
    auto col = [](const Color& c)
    {
        return QStringLiteral("rgba(%1,%2,%3,%4)").arg(c.r).arg(c.g).arg(c.b).arg(c.a);
    };
    return QStringLiteral("QMenu { background-color: %1; border: 1px solid %2; }"
                          "QMenu::item { color: %3; padding: 4px 24px; }"
                          "QMenu::item:disabled { color: %4; }"
                          "QMenu::item:selected { background-color: %5; color: %6; }"
                          "QMenu::separator { background-color: %7; height: 1px; margin: 4px 0; }")
        .arg(col(p.sidebar_bg), col(p.popup_border), col(p.text_primary), col(p.text_muted),
             col(p.subtle_hover), col(p.text_primary), col(p.separator));
}

} // namespace tk::qt6
