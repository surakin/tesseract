#include "canvas_qpainter.h"
#include "pill.h"
#include "app/jxl_decode.h"
#include "tk/image_sniff.h"

#include <QImageReader>
#include <QBuffer>
#include <QtWidgets/QApplication>

#include <QtGui/QBrush>
#include <QtGui/QColor>
#include <QtGui/QFont>
#include <QtGui/QFontDatabase>
#include <QtGui/QFontMetricsF>
#include <QtGui/QGlyphRun>
#include <QtGui/QRawFont>
#include <QtGui/QImage>
#include <QtGui/QPainter>
#include <QtGui/QPainterPath>
#include <QtGui/QPen>
#include <QtGui/QTextBlock>
#include <QtGui/QTextDocument>
#include <QtGui/QStaticText>
#include <QtGui/QTextLayout>
#include <QtGui/QTextOption>
#include <QtGui/QAbstractTextDocumentLayout>
#include <QtGui/QPalette>
#include <QtCore/QRectF>
#include <QtCore/QSizeF>
#include <QtCore/QString>

#include <QtCore/QBuffer>
#include <QtGui/QImageReader>

#include "emoji_segmentation.h"
#include "font_config.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace tk::qt6
{

namespace
{

QColor to_qcolor(Color c)
{
    return QColor(c.r, c.g, c.b, c.a);
}

QRectF to_qrect(Rect r)
{
    return QRectF(r.x, r.y, r.w, r.h);
}

// Map FontRole → QFont. Base size is the application font (whatever
// QApplication::font() resolved from the platform theme — e.g. 11pt
// Noto Sans on KDE). Per-role sizes are offsets via tk::font_role_pt().
QFont font_for(FontRole role)
{
    const int base = std::max(QApplication::font().pointSize(), 8);
    QFont f; // inherits app family from platform theme
    const std::string_view family = font_role_family(role);
    if (!family.empty())
    {
        f.setFamily(QString::fromUtf8(family.data(), static_cast<qsizetype>(family.size())));
    }
    f.setPointSize(font_role_pt(role, base));
    f.setWeight(font_role_is_semibold(role) ? QFont::DemiBold : QFont::Normal);
    return f;
}

// Swap a role font onto the platform fixed-pitch family, keeping its point
// size + weight. Used for TextStyle::monospace (the IRC message layout);
// mirrors the per-span face swap the `code` path already does.
void apply_monospace(QFont& f)
{
    const std::string_view user = font_mono_family();
    const QString fam = user.empty()
                            ? QFontDatabase::systemFont(QFontDatabase::FixedFont).family()
                            : QString::fromUtf8(user.data(), static_cast<qsizetype>(user.size()));
    if (!fam.isEmpty())
    {
        f.setFamily(fam);
    }
    f.setStyleHint(QFont::Monospace);
    f.setFixedPitch(true);
}

// The word-split policy is shared (tk::initials_of); apply Qt's locale-aware
// uppercasing to the result before drawing.
QString initials_upper(std::string_view name, AvatarText text)
{
    std::string base = text == AvatarText::Literal ? std::string(name) : initials_of(name);
    return QString::fromUtf8(base.data(), static_cast<int>(base.size())).toUpper();
}

// Theme link colour (see set_link_color); invalid until the shell applies a
// theme, in which case Qt's own anchor colour is left alone.
QColor g_link_color;

} // namespace

void set_link_color(Color c)
{
    g_link_color = to_qcolor(c);
}

// ─────────────────────────────────────────────────────────────────────────
//  BlankTextObjectInterface — reserves a box for an is_image span's carrier
//  U+FFFC code unit (see MessageListView::substitute_image_placeholders)
//  without QTextDocument ever considering a fallback glyph for it — Qt's
//  analog to IDWriteInlineObject / PangoAttrShape. drawObject() is
//  intentionally a no-op: the resolved bitmap is painted separately, once
//  decoded, by MessageListView::paint_span_images.
//
//  Must be a real QObject (not in an anonymous namespace — moc requires a
//  named enclosing scope) so QAbstractTextDocumentLayout::registerHandler
//  can find the QTextObjectInterface via its meta-object; this .cpp is
//  built with AUTOMOC (see ui/linux-qt/CMakeLists.txt), which generates
//  and compiles the moc file for it automatically.
// ─────────────────────────────────────────────────────────────────────────

constexpr int kBlankObjectType = QTextFormat::UserObject + 1;
// Separate width/height (rather than one shared "size", i.e. always square)
// so a mention pill — whose width varies with its label — can reserve
// exactly what tk::measure_pill() computed, instead of every is_image span
// getting the same fixed emoji-square box.
constexpr int kBlankObjectWidthProperty = QTextFormat::UserProperty + 1;
constexpr int kBlankObjectHeightProperty = QTextFormat::UserProperty + 2;

class BlankTextObjectInterface final : public QObject, public QTextObjectInterface
{
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)

public:
    QSizeF intrinsicSize(QTextDocument*, int, const QTextFormat& format) override
    {
        return {format.property(kBlankObjectWidthProperty).toReal(),
                format.property(kBlankObjectHeightProperty).toReal()};
    }
    void drawObject(QPainter*, const QRectF&, QTextDocument*, int, const QTextFormat&) override
    {
        // Intentional no-op.
    }
};

// A single handler instance is safe to share across every QTextDocument
// this factory builds — it holds no per-document state (the box size comes
// from the QTextCharFormat property, not the handler itself) — and must
// outlive all of them, which a function-local static does on this
// single-threaded UI object's lifetime.
QObject* blank_object_handler()
{
    static BlankTextObjectInterface handler;
    return &handler;
}

// ─────────────────────────────────────────────────────────────────────────
//  QtImage — tk::Image
// ─────────────────────────────────────────────────────────────────────────

class QtImage : public Image
{
public:
    explicit QtImage(QImage image) : image_(std::move(image))
    {
    }
    int width() const override
    {
        return image_.width();
    }
    int height() const override
    {
        return image_.height();
    }
    std::size_t memory_bytes() const override
    {
        std::size_t bytes = static_cast<std::size_t>(image_.sizeInBytes());
        for (const auto& e : cache_)
        {
            bytes += static_cast<std::size_t>(e.img.sizeInBytes());
        }
        return bytes;
    }
    void trim_derived() const override
    {
        cache_.clear();
    }
    const QImage& image() const
    {
        return image_;
    }

    // Return a copy of `image_` pre-scaled to (target_w × target_h) DEVICE
    // pixels via Qt::SmoothTransformation, with devicePixelRatio set to
    // `dpr`. Drawn at (target_w/dpr × target_h/dpr) logical pixels, QPainter
    // sees a deviceIndependentSize match and skips its own (bilinear-only)
    // resampling — the result is the multi-step area filter Qt applies in
    // QImage::scaled, which approaches cubic quality on >2× downscales.
    //
    // The result is memoised on the QtImage with a tiny LRU. A single avatar
    // mxc URL is shared (via AccountManager::image_cache_) across views drawn
    // at different fixed sizes — read receipts, message-list sender, room
    // list row, header/UserInfo panel, quick switcher, join-room card, etc.
    // — so the cap needs enough headroom to cover that fixed set of layout
    // sizes without evicting on every repaint tick.
    const QImage& scaled_for(int target_w, int target_h, qreal dpr) const
    {
        for (auto it = cache_.begin(); it != cache_.end(); ++it)
        {
            if (it->w == target_w && it->h == target_h)
            {
                if (it != cache_.begin())
                {
                    cache_.splice(cache_.begin(), cache_, it);
                }
                return cache_.front().img;
            }
        }
        QImage scaled =
            image_.scaled(target_w, target_h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        scaled.setDevicePixelRatio(dpr);
        cache_.push_front(Entry{target_w, target_h, std::move(scaled)});
        if (cache_.size() > kCacheLimit)
        {
            cache_.pop_back();
        }
        return cache_.front().img;
    }

private:
    static constexpr std::size_t kCacheLimit = 8;
    struct Entry
    {
        int w;
        int h;
        QImage img;
    };

    QImage image_;
    mutable std::list<Entry> cache_;
};

// ─────────────────────────────────────────────────────────────────────────
//  QtTextLayoutBase — shared dispatch base for plain and rich layouts
// ─────────────────────────────────────────────────────────────────────────

class QtTextLayoutBase : public TextLayout
{
public:
    virtual void draw(QPainter&, Point origin, Color) const = 0;
};

// ─────────────────────────────────────────────────────────────────────────
//  QtTextLayout — plain-text tk::TextLayout
// ─────────────────────────────────────────────────────────────────────────
//
// Holds the immutable inputs needed to draw the text inside a rect:
// the string, the QFont (sized + weighted by FontRole), and a
// QTextOption (alignment + wrap). measure() returns the size the text
// occupies inside max_width; draw goes through QPainter::drawText with
// the same rect + option so what we measured is what we render.

class QtTextLayout : public QtTextLayoutBase
{
public:
    QtTextLayout(QString text, QFont font, QTextOption option, QSizeF measured, int line_count,
                 qreal max_width, bool elide_single_line, qreal ascent, qreal explicit_max_height)
        : text_(std::move(text)), font_(std::move(font)), option_(option), measured_(measured),
          line_count_(line_count), max_width_(max_width), elide_single_line_(elide_single_line),
          ascent_(ascent), explicit_max_height_(explicit_max_height)
    {
        // Pre-build QStaticText for single-line (non-wrap) layouts so draw()
        // submits pre-shaped glyph data instead of re-shaping on every frame.
        if (option_.wrapMode() != QTextOption::WordWrap)
        {
            QString drawn;
            if (elide_single_line_)
            {
                QFontMetricsF fm(font_);
                const qreal draw_w = max_width_ > 0 ? max_width_ : measured_.width();
                drawn = fm.elidedText(text_, Qt::ElideRight, draw_w);
            }
            else
            {
                drawn = text_;
            }
            static_text_ = QStaticText(drawn);
            static_text_.setTextFormat(Qt::PlainText);
            static_text_.setPerformanceHint(QStaticText::AggressiveCaching);
        }
    }

    Size measure() const override
    {
        return Size{static_cast<float>(measured_.width()), static_cast<float>(measured_.height())};
    }
    int line_count() const override
    {
        return line_count_;
    }
    float ascent() const override
    {
        return static_cast<float>(ascent_);
    }

    void draw(QPainter& p, Point origin, Color c) const override
    {
        p.save();
        p.setFont(font_);
        p.setPen(to_qcolor(c));

        if (!static_text_.text().isNull())
        {
            // When an explicit bounding rect is available and vertical centering
            // is requested, let Qt handle both axes natively via drawText(rect).
            // drawStaticText ignores QTextOption alignment for the vertical axis,
            // so this is the only reliable path for VCenter.
            const Qt::Alignment valign = option_.alignment() & Qt::AlignVertical_Mask;
            if (valign == Qt::AlignVCenter && explicit_max_height_ > 0)
            {
                p.drawText(QRectF(origin.x, origin.y, max_width_, explicit_max_height_),
                           static_cast<int>(option_.alignment()), text_);
            }
            else
            {
                // Non-wrap path: submit pre-shaped glyph data via QStaticText.
                // Adjust x for non-leading horizontal alignment.
                qreal draw_x = origin.x;
                const Qt::Alignment halign = option_.alignment() & Qt::AlignHorizontal_Mask;
                if (halign == Qt::AlignHCenter || halign == Qt::AlignRight)
                {
                    const qreal avail = max_width_ > 0 ? max_width_ : measured_.width();
                    const qreal tw = measured_.width();
                    draw_x += (halign == Qt::AlignHCenter) ? (avail - tw) * 0.5 : (avail - tw);
                }
                p.drawStaticText(QPointF(draw_x, origin.y), static_text_);
            }
        }
        else
        {
            // Wrap (multi-line) path: use the pre-built QTextLayout so line
            // positions are not recomputed on every paint.
            ensure_ql_();
            ql_->draw(&p, QPointF(origin.x, origin.y));
        }
        p.restore();
    }

    int char_index_at(tk::Point local) const override
    {
        if (elide_single_line_)
        {
            return -1;
        }
        ensure_ql_();
        if (!ql_ || ql_->lineCount() == 0)
        {
            return -1;
        }
        int target = ql_->lineCount() - 1;
        for (int i = 0; i < ql_->lineCount(); ++i)
        {
            QTextLine ln = ql_->lineAt(i);
            if (local.y < ln.position().y() + ln.height())
            {
                target = i;
                break;
            }
        }
        QTextLine ln = ql_->lineAt(target);
        int qt16 = ln.xToCursor(static_cast<qreal>(local.x), QTextLine::CursorBetweenCharacters);
        return qt16_to_utf8_(qt16);
    }

    std::vector<tk::Rect> selection_rects(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte || elide_single_line_)
        {
            return {};
        }
        ensure_ql_();
        if (!ql_)
        {
            return {};
        }
        int qs = utf8_to_qt16_(start_byte);
        int qe = utf8_to_qt16_(end_byte);
        if (qs >= qe)
        {
            return {};
        }
        std::vector<tk::Rect> out;
        for (int i = 0; i < ql_->lineCount(); ++i)
        {
            QTextLine ln = ql_->lineAt(i);
            int ls = ln.textStart();
            int le = ls + ln.textLength();
            int cs = std::max(qs, ls);
            int ce = std::min(qe, le);
            if (cs >= ce)
            {
                continue;
            }
            qreal x1 = ln.cursorToX(cs, QTextLine::Leading);
            qreal x2 = ln.cursorToX(ce, QTextLine::Leading);
            if (x1 > x2)
            {
                std::swap(x1, x2);
            }
            out.push_back({static_cast<float>(x1), static_cast<float>(ln.position().y()),
                           static_cast<float>(x2 - x1), static_cast<float>(ln.height())});
        }
        return out;
    }

    std::string text_range(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte)
        {
            return {};
        }
        QByteArray utf8 = text_.toUtf8();
        int lo = std::max(0, start_byte);
        int hi = std::min(end_byte, static_cast<int>(utf8.size()));
        if (lo >= hi)
        {
            return {};
        }
        return std::string(utf8.constData() + lo, static_cast<std::size_t>(hi - lo));
    }

private:
    void ensure_ql_() const
    {
        if (ql_)
        {
            return;
        }
        // QTextLayout does not break on '\n'; it only honors
        // QChar::LineSeparator (U+2028). Substitute so hard breaks render.
        // text_ keeps real '\n' so byte/QChar index mapping and clipboard copy
        // remain correct (both are a single QChar at identical indices).
        QString laid = text_;
        laid.replace(QLatin1Char('\n'), QChar(QChar::LineSeparator));
        ql_ = std::make_unique<QTextLayout>(laid, font_);
        ql_->setTextOption(option_);
        ql_->beginLayout();
        qreal y = 0;
        qreal w = max_width_ > 0 ? max_width_ : measured_.width();
        while (true)
        {
            QTextLine ln = ql_->createLine();
            if (!ln.isValid())
            {
                break;
            }
            ln.setLineWidth(w);
            ln.setPosition(QPointF(0, y));
            y += ln.height();
        }
        ql_->endLayout();
    }

    int qt16_to_utf8_(int qt16) const
    {
        if (qt16 <= 0)
        {
            return 0;
        }
        int clamped = std::min(qt16, static_cast<int>(text_.size()));
        return static_cast<int>(text_.left(clamped).toUtf8().size());
    }

    int utf8_to_qt16_(int utf8_byte) const
    {
        if (utf8_byte <= 0)
        {
            return 0;
        }
        QByteArray ba = text_.toUtf8();
        int clamped = std::min(utf8_byte, static_cast<int>(ba.size()));
        return static_cast<int>(QString::fromUtf8(ba.constData(), clamped).size());
    }

    QString text_;
    QFont font_;
    QTextOption option_;
    QSizeF measured_;
    int line_count_ = 0;
    qreal max_width_ = -1;
    bool elide_single_line_ = false;
    qreal ascent_ = 0;
    qreal explicit_max_height_ = -1;
    mutable std::unique_ptr<QTextLayout> ql_;
    QStaticText static_text_;
};

// ─────────────────────────────────────────────────────────────────────────
//  QtGlyphLayout — single whole-cell emoji glyph, centered on its own ink
// ─────────────────────────────────────────────────────────────────────────
//
// build_glyph (canvas.h) reaches here for emoji-only content: the requested
// font (e.g. the UI's Noto Sans, sized for FontRole::EmojiPickerCell) has no
// glyph for the emoji codepoint, so Qt silently substitutes a fallback
// colour-emoji font (Noto Color Emoji, a CBDT bitmap face) to actually draw
// it. That fallback's ascent/descent/line-height have no relation to the
// requested font's — QFontMetricsF(requested_font).height()/.ascent(), which
// QtTextLayout's nominal-metrics path relies on, describes a box the real
// glyph ink doesn't live in, so hand-centering against it can place the
// glyph anywhere from a few px off to mostly outside the cell. Measuring the
// actual rendered ink via tightBoundingRect() and drawing baseline-relative
// to it keeps measure() truthful regardless of which font really supplied
// the glyph.
class QtGlyphLayout : public QtTextLayoutBase
{
public:
    QtGlyphLayout(QString text, QFont font, QRectF ink)
        : text_(std::move(text)), font_(std::move(font)), ink_(ink)
    {
    }

    Size measure() const override
    {
        return Size{static_cast<float>(ink_.width()), static_cast<float>(ink_.height())};
    }
    int line_count() const override
    {
        return 1;
    }
    float ascent() const override
    {
        return static_cast<float>(-ink_.top());
    }

    void draw(QPainter& p, Point origin, Color c) const override
    {
        p.save();
        p.setFont(font_);
        p.setPen(to_qcolor(c));
        // drawText(QPointF, text) positions `text` with the point as the
        // *baseline* origin, not the top-left of a line box — exactly what's
        // needed to place the measured ink rect (top-left = `origin`) since
        // ink_.top()/.left() are already baseline-relative.
        p.drawText(QPointF(static_cast<qreal>(origin.x) - ink_.left(),
                           static_cast<qreal>(origin.y) - ink_.top()),
                   text_);
        p.restore();
    }

private:
    QString text_;
    QFont font_;
    QRectF ink_;
};

// ─────────────────────────────────────────────────────────────────────────
//  QtCanvas — tk::Canvas
// ─────────────────────────────────────────────────────────────────────────

class QtCanvas : public Canvas
{
public:
    explicit QtCanvas(QPainter& p) : p_(p)
    {
        p_.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing |
                          QPainter::SmoothPixmapTransform);
    }

    void clear(Color c) override
    {
        QRectF r(0, 0, p_.device()->width() / p_.device()->devicePixelRatioF(),
                 p_.device()->height() / p_.device()->devicePixelRatioF());
        const auto prev = p_.compositionMode();
        p_.setCompositionMode(QPainter::CompositionMode_Source);
        p_.fillRect(r, to_qcolor(c));
        p_.setCompositionMode(prev);
    }

    void fill_rect(Rect r, Color c) override
    {
        p_.fillRect(to_qrect(r), to_qcolor(c));
    }

    void fill_rounded_rect(Rect r, float radius, Color c) override
    {
        p_.save();
        p_.setBrush(to_qcolor(c));
        p_.setPen(Qt::NoPen);
        p_.drawRoundedRect(to_qrect(r), radius, radius);
        p_.restore();
    }

    void stroke_rect(Rect r, Color c, float width) override
    {
        p_.save();
        p_.setBrush(Qt::NoBrush);
        p_.setPen(QPen(to_qcolor(c), width));
        // Inset by half to mirror D2D's "centred on path" stroke semantics
        // so 1 px lines land at integer pixel boundaries when origin is integer.
        qreal half = width * 0.5;
        p_.drawRect(QRectF(r.x + half, r.y + half, r.w - width, r.h - width));
        p_.restore();
    }

    void draw_line(Point from, Point to, Color c, float width) override
    {
        p_.save();
        p_.setPen(QPen(to_qcolor(c), width));
        p_.drawLine(QPointF(from.x, from.y), QPointF(to.x, to.y));
        p_.restore();
    }

    void stroke_rounded_rect(Rect r, float radius, Color c, float width) override
    {
        p_.save();
        p_.setBrush(Qt::NoBrush);
        p_.setPen(QPen(to_qcolor(c), width));
        qreal half = width * 0.5;
        p_.drawRoundedRect(QRectF(r.x + half, r.y + half, r.w - width, r.h - width), radius,
                           radius);
        p_.restore();
    }

    void draw_image(const Image& image, Rect dst) override
    {
        const auto& qi = static_cast<const QtImage&>(image);
        p_.drawImage(to_qrect(dst), pick_image_(qi, dst.w, dst.h));
    }

    void draw_image_subregion(const Image& image, Rect src, Rect dst) override
    {
        // Subregion blits go through the unscaled source — the LRU keys
        // on whole-image dimensions, so caching pre-clipped variants would
        // explode the working set. Relies on SmoothPixmapTransform (bilinear).
        const auto& qi = static_cast<const QtImage&>(image);
        p_.drawImage(to_qrect(dst), qi.image(), to_qrect(src));
    }

    bool draw_rgba_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                          Rect dst) override
    {
        if (!pixels || w == 0 || h == 0)
        {
            return false;
        }
        // Wrap the caller's buffer without copying. The buffer must remain
        // valid for the duration of this synchronous paint() call. QPainter::drawImage()
        // scales bilinearly (SmoothPixmapTransform is already set on the
        // painter) without the multi-pass QImage::scaled(SmoothTransformation)
        // filter that pick_image_()/scaled_for() would apply — sufficient for
        // live video and eliminates the per-frame cache miss that occurred
        // because create_image_rgba() allocated a new QtImage every frame.
        QImage img(pixels, static_cast<int>(w), static_cast<int>(h), static_cast<qsizetype>(w) * 4,
                   QImage::Format_RGBA8888);
        p_.drawImage(to_qrect(dst), img);
        return true;
    }

    bool draw_bgra_premult_pixels(const std::uint8_t* pixels, std::uint32_t w, std::uint32_t h,
                                  Rect dst, bool flip_h = false,
                                  bool /*high_quality*/ = false) override
    {
        // QPainter::SmoothPixmapTransform (set globally, see constructor) is
        // the only image-scaling quality lever Qt exposes here — already the
        // backend's best, so high_quality has nothing further to select.
        if (!pixels || w == 0 || h == 0)
        {
            return false;
        }
        // Wrap the pre-converted buffer without copying.
        // Format_ARGB32_Premultiplied matches CAIRO_FORMAT_ARGB32 memory layout:
        // [B, G, R, A] per pixel (0xAARRGGBB in little-endian 32-bit).
        // Qt blits this without any per-pixel conversion.
        QImage img(pixels, static_cast<int>(w), static_cast<int>(h), static_cast<qsizetype>(w) * 4,
                   QImage::Format_ARGB32_Premultiplied);
        if (flip_h)
        {
            // Apply a horizontal-flip world transform so Qt handles the mirror
            // via its rasteriser — no per-pixel copy.
            p_.save();
            p_.translate(dst.x + dst.w, dst.y);
            p_.scale(-1.0, 1.0);
            p_.drawImage(QRectF(0.0, 0.0, dst.w, dst.h), img);
            p_.restore();
        }
        else
        {
            p_.drawImage(to_qrect(dst), img);
        }
        return true;
    }

    void draw_circle_image(const Image& image, Point centre, float diameter) override
    {
        const auto& qi = static_cast<const QtImage&>(image);
        static std::unordered_map<int, QPainterPath> s_paths;
        // Key on half-pixel units so distinct rendered sizes get distinct paths.
        const int key = static_cast<int>(std::round(static_cast<qreal>(diameter) * 2.0));
        auto& path = s_paths[key];
        if (path.isEmpty())
        {
            const qreal r = key * 0.25;
            path.addEllipse(QPointF(0.0, 0.0), r, r);
        }
        p_.save();
        p_.translate(static_cast<qreal>(centre.x), static_cast<qreal>(centre.y));
        p_.setClipPath(path, Qt::IntersectClip);
        p_.drawImage(QRectF(-diameter * 0.5, -diameter * 0.5, diameter, diameter),
                     pick_image_(qi, diameter, diameter));
        p_.restore();
    }

    void draw_initials_circle_(std::string_view name, Point centre, float diameter, Color bg,
                               Color fg, AvatarText text) override
    {
        p_.save();
        p_.setBrush(to_qcolor(bg));
        p_.setPen(Qt::NoPen);
        p_.drawEllipse(QPointF(centre.x, centre.y), diameter * 0.5, diameter * 0.5);

        QFont f;
        f.setPointSizeF(diameter * kAvatarInitialsFontRatio);
        f.setWeight(QFont::DemiBold);
        p_.setFont(f);
        p_.setPen(to_qcolor(fg));
        QString s = initials_upper(name, text);
        QRectF box(centre.x - diameter * 0.5, centre.y - diameter * 0.5, diameter, diameter);
        p_.drawText(box, Qt::AlignCenter, s);
        p_.restore();
    }

    void draw_text(const TextLayout& layout, Point origin, Color c) override
    {
        static_cast<const QtTextLayoutBase&>(layout).draw(p_, origin, c);
    }

    void push_clip_rect(Rect r) override
    {
        p_.save();
        p_.setClipRect(to_qrect(r), Qt::IntersectClip);
    }

    void push_clip_rounded_rect(Rect r, float radius) override
    {
        p_.save();
        QPainterPath path;
        path.addRoundedRect(to_qrect(r), radius, radius);
        p_.setClipPath(path, Qt::IntersectClip);
    }

    void pop_clip() override
    {
        p_.restore();
    }

    void push_opacity(float alpha) override
    {
        p_.save();
        const qreal clamped = std::clamp(static_cast<qreal>(alpha), 0.0, 1.0);
        p_.setOpacity(p_.opacity() * clamped);
    }

    void pop_opacity() override
    {
        p_.restore();
    }

    Rect clip_rect() const override
    {
        if (!p_.hasClipping())
        {
            return {0.f, 0.f, 1e9f, 1e9f};
        }
        // An empty bounding rect here is NOT "no clip" — it means an active
        // clip (e.g. a widget's own bounds intersected with a small
        // animated-image damage rect elsewhere on screen) was reduced to
        // nothing. Returning the full-coverage sentinel in that case used to
        // make ListView::paint's row culling think every row was dirty,
        // defeating partial repaints for every pane that doesn't contain the
        // animated content.
        const QRectF r = p_.clipBoundingRect();
        return {static_cast<float>(r.x()), static_cast<float>(r.y()), static_cast<float>(r.width()),
                static_cast<float>(r.height())};
    }

    float scale_factor() const override
    {
        return static_cast<float>(p_.device()->devicePixelRatioF());
    }

private:
    // Pick the source QImage for `qi` at logical destination size
    // (dst_w × dst_h): the cached pre-scaled variant when its device-pixel
    // size differs meaningfully from the source, otherwise the original.
    //
    // The cache is bypassed for identity / single-pixel-mismatch blits so we
    // don't churn entries on subpixel-rounded paint rects.
    const QImage& pick_image_(const QtImage& qi, float dst_w, float dst_h) const
    {
        if (dst_w <= 0.0f || dst_h <= 0.0f)
        {
            return qi.image();
        }
        const qreal dpr = p_.device()->devicePixelRatioF();
        const int tw = static_cast<int>(std::lround(dst_w * dpr));
        const int th = static_cast<int>(std::lround(dst_h * dpr));
        if (tw <= 0 || th <= 0)
        {
            return qi.image();
        }
        const int sw = qi.image().width();
        const int sh = qi.image().height();
        if (std::abs(tw - sw) <= 1 && std::abs(th - sh) <= 1)
        {
            return qi.image();
        }
        // Only a downscale is resampled into a copy. A copy at or above the
        // source size is drawn from the source (SmoothPixmapTransform): at high
        // zoom the copy would grow to gigabytes.
        if (static_cast<std::int64_t>(tw) * th >= static_cast<std::int64_t>(sw) * sh)
        {
            return qi.image();
        }
        return qi.scaled_for(tw, th, dpr);
    }

    QPainter& p_;
};

std::unique_ptr<Canvas> make_canvas(QPainter& painter)
{
    return std::make_unique<QtCanvas>(painter);
}

// ─────────────────────────────────────────────────────────────────────────
//  QtRichTextLayout — rich-text tk::TextLayout backed by QTextDocument
// ─────────────────────────────────────────────────────────────────────────

class QtRichTextLayout : public QtTextLayoutBase
{
public:
    // `single_line` is set for a `!s.wrap` style (the QTextDocument is built
    // NoWrap + hand-truncated): measure()/ascent()/line_count() then report
    // one line of the base role's metrics — `nominal_h`/`nominal_ascent` —
    // regardless of a taller inline-emoji run, matching what build_text
    // already reports for a single elided line. A bigger emoji glyph still
    // *draws* past that box; callers that need it bounded clip.
    QtRichTextLayout(std::unique_ptr<QTextDocument> doc, bool single_line, qreal nominal_h,
                     qreal nominal_ascent)
        : doc_(std::move(doc)), single_line_(single_line), nominal_h_(nominal_h),
          nominal_ascent_(nominal_ascent)
    {
        sz_ = doc_->size();
        ideal_w_ = doc_->idealWidth();
        // blockCount() counts paragraphs (hard breaks), not visually wrapped
        // lines — a single wrapped paragraph reports 1 regardless of how
        // many lines it actually wraps to. Sum each block's own QTextLayout
        // line count instead, the same source selection_rects() below reads
        // per line.
        lines_ = 0;
        for (QTextBlock blk = doc_->begin(); blk != doc_->end(); blk = blk.next())
        {
            const QTextLayout* tl = blk.layout();
            lines_ += tl ? std::max(1, tl->lineCount()) : 1;
        }
    }

    Size measure() const override
    {
        // Width is idealWidth() — the actually-used content width (widest
        // wrapped line) — NOT size().width(), which after setTextWidth() is
        // exactly the constraint. Matches the Pango / DirectWrite / CoreText
        // backends, and message-bubble hugging relies on it.
        const qreal h = single_line_ ? nominal_h_ : sz_.height();
        return {static_cast<float>(ideal_w_), static_cast<float>(h)};
    }
    int line_count() const override
    {
        return single_line_ ? 1 : lines_;
    }
    float ascent() const override
    {
        return single_line_ ? static_cast<float>(nominal_ascent_)
                            : static_cast<float>(QFontMetricsF(doc_->defaultFont()).ascent());
    }

    void draw(QPainter& p, Point origin, Color c) const override
    {
        p.save();
        p.translate(static_cast<qreal>(origin.x), static_cast<qreal>(origin.y));
        QAbstractTextDocumentLayout::PaintContext ctx;
        ctx.palette.setColor(QPalette::Text, QColor(c.r, c.g, c.b, c.a));
        doc_->documentLayout()->draw(&p, ctx);
        p.restore();
    }

    std::string link_at(tk::Point local) const override
    {
        // anchorAt() hit-tests exactly and reads the anchor of the character
        // *under* the point. A FuzzyHit cursor position is the nearest
        // boundary between characters instead, whose charFormat() is the
        // character before it: the left half of a link's first character
        // (a whole pill, when it follows other text) would resolve to no link.
        return doc_->documentLayout()
            ->anchorAt(QPointF(static_cast<qreal>(local.x), static_cast<qreal>(local.y)))
            .toStdString();
    }

    int char_index_at(tk::Point local) const override
    {
        int qt_pos = doc_->documentLayout()->hitTest(
            QPointF(static_cast<qreal>(local.x), static_cast<qreal>(local.y)), Qt::FuzzyHit);
        if (qt_pos < 0)
        {
            return -1;
        }
        return qt_pos_to_utf8_byte(qt_pos);
    }

    std::vector<tk::Rect> selection_rects(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte)
        {
            return {};
        }
        int qt_start = utf8_byte_to_qt_pos(start_byte);
        int qt_end = utf8_byte_to_qt_pos(end_byte);
        if (qt_start >= qt_end)
        {
            return {};
        }

        std::vector<tk::Rect> out;
        // Walk each block's QTextLayout and collect line-level selection rects.
        for (QTextBlock blk = doc_->begin(); blk != doc_->end(); blk = blk.next())
        {
            int blk_start = blk.position();
            int blk_end = blk_start + blk.length();
            if (blk_end <= qt_start || blk_start >= qt_end)
            {
                continue;
            }
            int sel_start = std::max(qt_start, blk_start) - blk_start;
            int sel_end = std::min(qt_end, blk_end) - blk_start;
            const QTextLayout* tl = blk.layout();
            if (!tl)
            {
                continue;
            }
            for (int li = 0; li < tl->lineCount(); ++li)
            {
                QTextLine line = tl->lineAt(li);
                int line_start = line.textStart();
                int line_end = line_start + line.textLength();
                if (line_end < sel_start || line_start > sel_end)
                {
                    continue;
                }
                int clamped_start = std::max(sel_start, line_start);
                int clamped_end = std::min(sel_end, line_end);
                // A range starting exactly at this line's end belongs to the
                // next line; an empty rect here would make callers that
                // paint per rect (paint_span_images) draw a second copy.
                if (clamped_start >= clamped_end)
                {
                    continue;
                }
                qreal x1 = line.cursorToX(clamped_start, QTextLine::Leading);
                qreal x2 = line.cursorToX(clamped_end, QTextLine::Leading);
                if (x1 > x2)
                {
                    std::swap(x1, x2);
                }
                QRectF lr = line.naturalTextRect();
                // naturalTextRect y is block-local; add block's visual y
                qreal block_y = doc_->documentLayout()->blockBoundingRect(blk).top();
                out.push_back({static_cast<float>(x1), static_cast<float>(block_y + lr.top()),
                               static_cast<float>(x2 - x1), static_cast<float>(lr.height())});
            }
        }
        return out;
    }

    std::string text_range(int start_byte, int end_byte) const override
    {
        if (start_byte >= end_byte)
        {
            return {};
        }
        int qt_start = utf8_byte_to_qt_pos(start_byte);
        int qt_end = utf8_byte_to_qt_pos(end_byte);
        if (qt_start >= qt_end)
        {
            return {};
        }
        QTextCursor cur(doc_.get());
        cur.setPosition(qt_start);
        cur.setPosition(qt_end, QTextCursor::KeepAnchor);
        return cur.selectedText()
            .replace(QChar(0x2029), '\n')
            .replace(QChar(0x2028), '\n')
            .toStdString();
    }

private:
    // As toPlainText(), but keeping non-breaking spaces: it turns them into
    // one-byte spaces, which shifts every byte offset after them.
    QString offset_text() const
    {
        QString text = doc_->toRawText();
        text.replace(QChar(0x2029), '\n');
        text.replace(QChar(0x2028), '\n');
        return text;
    }

    // QTextDocument uses UTF-16 positions internally (one code unit per
    // BMP character, two for supplementary). Convert to/from UTF-8 byte offset.
    int qt_pos_to_utf8_byte(int qt_pos) const
    {
        const QString plain = offset_text();
        if (qt_pos <= 0)
        {
            return 0;
        }
        int clamped = std::min(qt_pos, static_cast<int>(plain.size()));
        return plain.left(clamped).toUtf8().size();
    }

    int utf8_byte_to_qt_pos(int byte_offset) const
    {
        if (byte_offset <= 0)
        {
            return 0;
        }
        const QByteArray utf8 = offset_text().toUtf8();
        int clamped = std::min(byte_offset, static_cast<int>(utf8.size()));
        return QString::fromUtf8(utf8.constData(), clamped).size();
    }

    std::unique_ptr<QTextDocument> doc_;
    QSizeF sz_;
    qreal ideal_w_ = 0.0;
    int lines_ = 0;
    bool single_line_ = false;
    qreal nominal_h_ = 0.0;
    qreal nominal_ascent_ = 0.0;
};

// ─────────────────────────────────────────────────────────────────────────
//  QtFactory — tk::CanvasFactory
// ─────────────────────────────────────────────────────────────────────────

// Offscreen render target backing QtFactory::create_offscreen() — used by
// tk::pill.h's render_pill_bitmap() so the composer can rasterize a mention
// pill via the same Canvas API used on-screen (mirrors what host_qt.cpp's
// own render_pill() used to do by hand with a raw QPainter-on-QImage).
class QtOffscreenSurface : public CanvasFactory::OffscreenSurface
{
public:
    // `img`'s devicePixelRatio must already be set by the caller before it
    // reaches here: painter_(&image_) attaches a QPainter to image_ in this
    // very init list, and QPainter::begin() snapshots the image's device
    // metrics once at attach time to build its implicit logical→device
    // transform. Setting the DPR afterward (as this used to do, in the
    // constructor body) has no effect on an already-attached painter, so
    // every draw call silently fell back to a 1:1 transform — filling only
    // the bitmap's top-left logical-sized region on a HiDPI target instead
    // of the whole device-pixel buffer.
    explicit QtOffscreenSurface(QImage img) : image_(std::move(img)), painter_(&image_)
    {
        painter_.setRenderHint(QPainter::Antialiasing, true);
        canvas_ = make_canvas(painter_);
    }

    Canvas& canvas() override
    {
        return *canvas_;
    }

    std::unique_ptr<Image> finish() override
    {
        painter_.end();
        return std::make_unique<QtImage>(std::move(image_));
    }

    bool finish_bgra(std::vector<std::uint8_t>& out, std::uint32_t& w, std::uint32_t& h) override
    {
        painter_.end();
        // Format_ARGB32_Premultiplied is B, G, R, A in memory on a little-endian host.
        const int iw = image_.width();
        const int ih = image_.height();
        const std::size_t row = static_cast<std::size_t>(iw) * 4;
        out.resize(row * static_cast<std::size_t>(ih));
        for (int y = 0; y < ih; ++y)
        {
            std::memcpy(out.data() + static_cast<std::size_t>(y) * row, image_.constScanLine(y),
                        row);
        }
        w = static_cast<std::uint32_t>(iw);
        h = static_cast<std::uint32_t>(ih);
        return true;
    }

private:
    QImage image_;
    QPainter painter_;
    std::unique_ptr<Canvas> canvas_;
};

class QtFactory : public CanvasFactory
{
    static constexpr std::size_t kNumRoles = static_cast<std::size_t>(FontRole::ReactionText) + 1;
    std::array<QFont, kNumRoles> font_cache_;
    std::uint64_t font_cache_generation_ = 0;

    void rebuild_font_cache()
    {
        static_assert(static_cast<int>(FontRole::ReactionText) == 15,
                      "FontRole layout changed — verify font_cache_ index mapping");
        for (std::size_t i = 0; i < kNumRoles; ++i)
        {
            font_cache_[i] = font_for(static_cast<FontRole>(i));
        }
        font_cache_generation_ = font_config_generation();
    }

    // Rebuilt lazily when the user's font config has changed.
    const QFont& cached_font(FontRole role)
    {
        if (font_cache_generation_ != font_config_generation())
        {
            rebuild_font_cache();
        }
        return font_cache_[static_cast<std::size_t>(role)];
    }

public:
    QtFactory()
    {
        rebuild_font_cache();
    }

    std::unique_ptr<Image> decode_image(std::span<const std::uint8_t> bytes) override
    {
        if (bytes.empty())
        {
            return nullptr;
        }
        if (tesseract::is_jxl_data(bytes))
        {
            return tesseract::jxl::decode_still(*this, bytes);
        }
        if (!tk::decode_size_allowed(bytes, /*animated=*/false))
        {
            return nullptr;
        }
        // Through a reader: loadFromData ignores the EXIF orientation.
        QByteArray data = QByteArray::fromRawData(reinterpret_cast<const char*>(bytes.data()),
                                                  static_cast<qsizetype>(bytes.size()));
        QBuffer buffer(&data);
        buffer.open(QIODevice::ReadOnly);
        QImageReader reader(&buffer);
        reader.setAutoTransform(true);
        QImage img = reader.read();
        if (img.isNull())
        {
            return nullptr;
        }
        return std::make_unique<QtImage>(std::move(img));
    }

    std::unique_ptr<Image> create_image_rgba(const std::uint8_t* pixels, int w, int h) override
    {
        if (!pixels || w <= 0 || h <= 0)
        {
            return nullptr;
        }
        // QImage::Format_RGBA8888 matches nanosvg's RGBA output byte order.
        // .copy() detaches from the caller's buffer before it's freed.
        QImage img(pixels, w, h, w * 4, QImage::Format_RGBA8888);
        return std::make_unique<QtImage>(img.copy());
    }

    std::unique_ptr<Image> scale_image(const Image& src, int max_w, int max_h) override
    {
        const auto& qi = static_cast<const QtImage&>(src);
        const QImage& orig = qi.image();
        if (orig.width() <= max_w && orig.height() <= max_h)
        {
            return nullptr; // already fits — caller keeps original
        }
        QImage scaled = orig.scaled(max_w, max_h, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return std::make_unique<QtImage>(std::move(scaled));
    }

    std::unique_ptr<AnimatedImage> decode_animated_image(std::span<const std::uint8_t> bytes,
                                                         int max_px) override
    {
        if (tesseract::is_jxl_data(bytes))
        {
            return tesseract::jxl::decode_animated(*this, bytes, max_px);
        }
        if (!tk::decode_size_allowed(bytes, /*animated=*/true))
        {
            return nullptr;
        }
        std::vector<std::unique_ptr<Image>> frames;
        std::vector<int> delays;
        decode_animated_frames_(bytes, max_px,
                                [&](int /*index*/, std::unique_ptr<Image> img, int delay)
                                {
                                    frames.push_back(std::move(img));
                                    delays.push_back(delay);
                                });
        if (frames.size() < 2)
        {
            return nullptr;
        }
        return std::make_unique<AnimatedImage>(std::move(frames), std::move(delays));
    }

private:
    // Decodes each frame of `bytes` (an animated GIF/APNG/WebP), downscaled
    // (aspect-ratio-preserving, via QImageReader::setScaledSize — the codec
    // decodes directly at the target size, no native-resolution intermediate)
    // to fit within max_px x max_px, and invokes
    // `deliver_frame(index, image, delay_ms)` for each one as it's produced.
    // No-op (deliver_frame never called) for a single-frame image or on
    // decode failure. (Named deliver_frame, not the more obvious "emit" —
    // Qt's <QtCore/qglobal.h> #defines `emit` as a keyword macro.)
    template <typename DeliverFrame>
    void decode_animated_frames_(std::span<const std::uint8_t> bytes, int max_px,
                                 DeliverFrame&& deliver_frame)
    {
        if (bytes.empty())
        {
            return;
        }

        QByteArray qba(reinterpret_cast<const char*>(bytes.data()),
                       static_cast<qsizetype>(bytes.size()));
        QBuffer buf(&qba);
        buf.open(QIODevice::ReadOnly);

        QImageReader reader(&buf);
        const int count = reader.imageCount();
        if (count <= 1)
        {
            return;
        }

        // Hard cap on decoded frame count — matches canvas_cairo.cpp's GTK
        // decoder. A pathological/malicious animated image (huge frame count)
        // would otherwise allocate one full-size QImage per frame with no
        // ceiling; the cap trades perfect fidelity for a bounded worst case.
        constexpr int kMaxFrames = 200;
        const int frame_limit = std::min(count, kMaxFrames);

        const QSize native = reader.size();
        // The box shrinks further when all the frames would not fit in memory.
        QSize box(max_px, max_px);
        if (native.isValid())
        {
            const auto budget =
                tk::anim_budget_box(native.width(), native.height(),
                                    static_cast<std::size_t>(frame_limit), max_px, max_px);
            box = QSize(budget.max_w, budget.max_h);
        }
        if (box.width() > 0 && native.isValid() &&
            (native.width() > box.width() || native.height() > box.height()))
        {
            reader.setScaledSize(native.scaled(box, Qt::KeepAspectRatio));
        }

        int produced = 0;
        for (int i = 0; i < frame_limit; ++i)
        {
            // jumpToImage() returns false for sequential-only formats (e.g. GIF)
            // even when the read succeeds — ignore its return value and rely on
            // read() returning a null image to detect real failures.
            if (i > 0)
            {
                reader.jumpToNextImage();
            }
            QImage img = reader.read();
            if (img.isNull())
            {
                break;
            }

            const int delay = qMax(reader.nextImageDelay(), 20);

            // Safety clamp — a no-op when setScaledSize already handled it
            // (some format plugins ignore setScaledSize on later frames).
            if (box.width() > 0 && (img.width() > box.width() || img.height() > box.height()))
            {
                img = img.scaled(box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }

            deliver_frame(produced++, std::make_unique<QtImage>(std::move(img)), delay);
        }
    }

public:
    // Cheap plain-string path (QStaticText, no QTextDocument) for a single
    // is_plain() run. Only reached for !s.wrap (see build_rich_text), so it
    // stays one line; hard breaks are folded first (QPainter::drawText
    // honours them even under NoWrap).
    static std::unique_ptr<TextLayout> build_plain_(std::string_view text_u8, QFont f,
                                                    const TextStyle& s)
    {
        const std::string folded = fold_hard_breaks_utf8(text_u8);
        QString text = QString::fromUtf8(folded.data(), static_cast<int>(folded.size()));

        QTextOption opt;
        Qt::Alignment a = Qt::AlignTop;
        switch (s.halign)
        {
        case TextHAlign::Leading:
            a |= Qt::AlignLeft;
            break;
        case TextHAlign::Center:
            a |= Qt::AlignHCenter;
            break;
        case TextHAlign::Trailing:
            a |= Qt::AlignRight;
            break;
        }
        switch (s.valign)
        {
        case TextVAlign::Top:
            a = (a & ~Qt::AlignVertical_Mask) | Qt::AlignTop;
            break;
        case TextVAlign::Center:
            a = (a & ~Qt::AlignVertical_Mask) | Qt::AlignVCenter;
            break;
        case TextVAlign::Bottom:
            a = (a & ~Qt::AlignVertical_Mask) | Qt::AlignBottom;
            break;
        }
        opt.setAlignment(a);
        opt.setWrapMode(QTextOption::NoWrap);

        const qreal max_w = s.max_width > 0 ? s.max_width : 8192.0;
        const bool elide_single_line = (s.trim == TextTrim::Ellipsis);

        QFontMetricsF fm(f);
        QSizeF measured;
        if (elide_single_line)
        {
            QString shown = fm.elidedText(text, Qt::ElideRight, max_w);
            QRectF br = fm.boundingRect(shown);
            measured = QSizeF(qMin(br.width(), max_w), fm.height());
        }
        else
        {
            // Cursor-advance width, not the ink-bounding-rect: drawText() lays
            // glyphs out using advance widths, so an advance-based measure is
            // what a chip / button background needs to fully contain the text
            // (e.g. reaction "👍 5" — the space contributes zero ink but real
            // advance).
            measured = QSizeF(fm.horizontalAdvance(text), fm.height());
        }

        return std::make_unique<QtTextLayout>(std::move(text), std::move(f), opt, measured,
                                              /*line_count=*/1, max_w, elide_single_line,
                                              fm.ascent(), s.max_height);
    }

    std::unique_ptr<TextLayout> build_rich_text(std::span<const TextSpan> spans,
                                                const TextStyle& s) override
    {
        QFont base = cached_font(s.role);
        if (s.monospace)
        {
            apply_monospace(base);
        }

        // A single unformatted, single-line run == a plain label: take the
        // cheap QStaticText path (this is what build_text's !wrap branch did
        // before the merge). Wrapped text — selectable message bodies, dialog
        // paragraphs — keeps the QTextDocument path (full hit-test /
        // selection API).
        if (spans.size() == 1 && is_plain(spans[0]) && !s.wrap)
        {
            // build_glyph (canvas.h) reaches this path with an emoji-only
            // string and no is_emoji_run flag, deliberately, so the glyph
            // renders at the caller's own `s.role` size instead of being
            // downgraded to InlineEmoji/BigEmoji below. `base`'s nominal
            // metrics don't describe where that glyph's ink actually lands
            // (see QtGlyphLayout's doc comment), so measure it directly
            // instead of taking the nominal-metrics build_plain_ path.
            if (tk::is_emoji_only(spans[0].text))
            {
                const std::string folded = fold_hard_breaks_utf8(spans[0].text);
                QString qtext = QString::fromUtf8(folded.data(), static_cast<int>(folded.size()));
                QFontMetricsF fm(base);
                QRectF ink = fm.tightBoundingRect(qtext);
                return std::make_unique<QtGlyphLayout>(std::move(qtext), std::move(base), ink);
            }
            return build_plain_(spans[0].text, std::move(base), s);
        }

        // Emoji-run point size: BigEmoji for an emoji-only body (the
        // build_text shim routes those here), else InlineEmoji; then the
        // shared tweak knob, then Qt's CBDT stock-rendering compensation so
        // it matches GTK4 visually (see canvas_qpainter.h / canvas.h).
        const FontRole emoji_role =
            (s.role == FontRole::BigEmoji) ? FontRole::BigEmoji : FontRole::InlineEmoji;
        const int emoji_pt = std::max(
            static_cast<int>(
                cached_font(emoji_role).pointSize() * kEmojiSizeAdjust * kQtEmojiStockComp + 0.5),
            6);

        // Custom-emoticon (MSC2545, TextSpan::is_image) box size: BigEmoji
        // for an emoji-only body, else InlineCustomEmoji — independent of
        // emoji_pt above, which is reserved for native is_emoji_run glyph
        // sizing (still InlineEmoji, a deliberate same-as-body no-op). No
        // stock-rendering compensation here: kQtEmojiStockComp corrects for
        // Qt's Noto Color Emoji CBDT glyphs rendering smaller than Cairo's,
        // which doesn't apply to an arbitrary bitmap drawn via draw_image().
        const FontRole custom_emoji_role =
            (s.role == FontRole::BigEmoji) ? FontRole::BigEmoji : FontRole::InlineCustomEmoji;
        const int custom_emoji_pt = std::max(cached_font(custom_emoji_role).pointSize(), 6);

        // QTextDocument has no native "truncate rich content to one line +
        // …" support — unlike build_text's QFontMetrics::elidedText, which
        // only works on a flat string — so for a single-line, ellipsis-
        // trimmed style (room names/previews, tab titles, dialog titles…)
        // truncate the spans by hand before building markup. A rich span
        // list mixes fonts: every `is_emoji_run` renders at `emoji_pt`
        // (~1.17-1.25x base), so walk the runs measuring each with its own
        // metrics and cut the first run that overruns the budget. The
        // QTextDocument is also set NoWrap below, so a few px of residual
        // error clips at max_width rather than wrapping to a second line.
        // Ascent/descent of this layout's own role — needed to size a pill
        // span's reserved box to exactly what tk::measure_pill() computes
        // (so the placeholder here and the bitmap paint_span_images later
        // draws into it agree on width), computed once since every span in
        // one build_rich_text call shares the same paragraph role.
        const tk::LineMetrics role_lm = tk::role_line_metrics(*this, s.role);
        const float role_ascent = role_lm.ascent;
        const float role_descent = role_lm.descent;
        // Width of a pill span's reserved box — shared by the truncation
        // pass below and the inline-object reservation after it, so the cut
        // point accounts for the pill's real width, not an emoji square.
        const auto pill_width = [&](const TextSpan& sp) -> qreal
        {
            tk::PillSpec pspec;
            pspec.text = sp.image_alt;
            pspec.kind = sp.pill_kind;
            pspec.reserve_leading_visual = pill_reserves_leading_visual(sp.pill_kind);
            pspec.text_role = s.role;
            return static_cast<qreal>(
                tk::measure_pill(*this, pspec, role_ascent, role_descent).width);
        };

        std::vector<TextSpan> truncated_storage;
        std::span<const TextSpan> use_spans = spans;
        if (!s.wrap && s.trim == TextTrim::Ellipsis && s.max_width > 0)
        {
            QFont emoji_font = base;
            emoji_font.setPointSize(emoji_pt);
            const QFontMetricsF base_fm(base);
            const QFontMetricsF emoji_fm(emoji_font);
            // `code` spans render in the platform fixed-pitch face (<code>
            // below), which is wider than the body face: measure them with it
            // or the cut lands too late and the text overruns max_width.
            QFont code_font = base;
            apply_monospace(code_font);
            const QFontMetricsF code_fm(code_font);
            const auto metrics_for = [&](const TextSpan& sp) -> const QFontMetricsF&
            {
                return sp.code ? code_fm : (sp.is_emoji_run ? emoji_fm : base_fm);
            };
            const qreal ell_w = base_fm.horizontalAdvance(QChar(0x2026)); // "…"
            const qreal img_w = static_cast<qreal>(custom_emoji_pt) * 96.0 / 72.0;

            std::vector<QString> span_q;
            span_q.reserve(spans.size());
            qreal total = 0.0;
            const auto run_width = [&](const TextSpan& sp, const QString& q) -> qreal
            {
                if (sp.is_image)
                {
                    return sp.pill_kind != PillKind::Generic ? pill_width(sp) : img_w;
                }
                return metrics_for(sp).horizontalAdvance(q);
            };
            for (const auto& sp : spans)
            {
                span_q.emplace_back(
                    QString::fromUtf8(sp.text.data(), static_cast<int>(sp.text.size())));
                total += run_width(sp, span_q.back());
            }

            if (total > static_cast<qreal>(s.max_width))
            {
                const qreal budget = std::max<qreal>(0.0, static_cast<qreal>(s.max_width) - ell_w);
                qreal acc = 0.0;
                truncated_storage.reserve(spans.size() + 1);
                for (std::size_t i = 0; i < spans.size(); ++i)
                {
                    const TextSpan& sp = spans[i];
                    const QString& q = span_q[i];
                    const qreal w = run_width(sp, q);
                    if (acc + w <= budget)
                    {
                        truncated_storage.push_back(sp);
                        acc += w;
                        continue;
                    }
                    if (!sp.is_image)
                    {
                        const QFontMetricsF& m = metrics_for(sp);
                        QString kept;
                        for (int c = 0; c < q.size();)
                        {
                            const int step =
                                (q.at(c).isHighSurrogate() && c + 1 < q.size()) ? 2 : 1;
                            const QString cand = q.left(c + step);
                            if (acc + m.horizontalAdvance(cand) > budget)
                            {
                                break;
                            }
                            kept = cand;
                            c += step;
                        }
                        if (!kept.isEmpty())
                        {
                            TextSpan cut = sp;
                            const QByteArray u8 = kept.toUtf8();
                            cut.text.assign(u8.constData(), static_cast<std::size_t>(u8.size()));
                            truncated_storage.push_back(std::move(cut));
                        }
                    }
                    break;
                }
                TextSpan ellipsis_span;
                ellipsis_span.text = "\xE2\x80\xA6"; // "…"
                truncated_storage.push_back(std::move(ellipsis_span));
                use_spans = truncated_storage;
            }
        }

        QString html;
        html.reserve(256);
        // Width (device-independent px) to reserve for each is_image
        // occurrence, in document order — matched 1:1 against doc->find()'s
        // occurrences of U+FFFC after setHtml() below, since HTML parsing
        // preserves the relative order of literal characters. A pill span's
        // width comes from tk::measure_pill(); a plain custom-emoticon span
        // uses -1 as a sentinel for "the shared square emoji_pt box" (set
        // below, after the loop). See MessageListView::
        // substitute_image_placeholders for why the carrier is U+FFFC.
        std::vector<qreal> image_span_widths;
        for (const auto& sp : use_spans)
        {
            if (sp.is_image)
            {
                if (sp.pill_kind != PillKind::Generic)
                {
                    QString t = QString(QChar(0xFFFC));
                    if (!sp.url.empty())
                    {
                        // Keep the anchor for hit-testing — drawObject() is a
                        // no-op (the bitmap is painted separately), so this
                        // just needs to carry the href, not look like a link;
                        // text-decoration:none matters here even though the
                        // glyph itself never draws, since Qt's underline
                        // painting pass is independent of drawObject().
                        QString href =
                            QString::fromUtf8(sp.url.data(), static_cast<int>(sp.url.size()))
                                .toHtmlEscaped();
                        t = QLatin1String("<a href=\"") + href +
                            QLatin1String("\" style=\"text-decoration:none;\">") + t +
                            QLatin1String("</a>");
                    }
                    html += t;
                    image_span_widths.push_back(pill_width(sp));
                }
                else
                {
                    html += QChar(0xFFFC);
                    image_span_widths.push_back(-1.0);
                }
                continue;
            }
            QString t =
                QString::fromUtf8(sp.text.data(), static_cast<int>(sp.text.size())).toHtmlEscaped();
            t.replace(QLatin1Char('\n'), QLatin1String("<br>"));
            if (sp.has_color)
            {
                t = QLatin1String("<span style=\"color:") + to_qcolor(sp.color).name() +
                    QLatin1String(";\">") + t + QLatin1String("</span>");
            }
            if (sp.code)
            {
                // white-space:pre-wrap keeps significant whitespace — leading
                // tabs/spaces and internal runs — that QTextDocument's HTML
                // parser would otherwise collapse, while still wrapping long
                // lines inside the bubble. (pre-wrap, not pre, to avoid
                // horizontal overflow.)
                t = QLatin1String("<code style=\"white-space:pre-wrap;\">") + t +
                    QLatin1String("</code>");
            }
            if (sp.strikethrough)
            {
                t = QLatin1String("<s>") + t + QLatin1String("</s>");
            }
            if (sp.italic)
            {
                t = QLatin1String("<i>") + t + QLatin1String("</i>");
            }
            if (sp.bold)
            {
                t = QLatin1String("<b>") + t + QLatin1String("</b>");
            }
            if (sp.semibold)
            {
                t = QLatin1String("<span style=\"font-weight:600\">") + t +
                    QLatin1String("</span>");
            }
            if (!sp.url.empty())
            {
                QString href = QString::fromUtf8(sp.url.data(), static_cast<int>(sp.url.size()))
                                   .toHtmlEscaped();
                if (sp.is_mention)
                {
                    // Keep the anchor for hit-testing but drop the link
                    // underline; the accent colour comes from has_color and the
                    // pill background is drawn by the view.
                    QString col =
                        sp.has_color ? to_qcolor(sp.color).name() : QStringLiteral("#1B4AC2");
                    t = QLatin1String("<a href=\"") + href +
                        QLatin1String("\" style=\"text-decoration:none;color:") + col +
                        QLatin1String(";\">") + t + QLatin1String("</a>");
                }
                else
                {
                    t = QLatin1String("<a href=\"") + href +
                        (g_link_color.isValid() ? QLatin1String("\" style=\"color:") +
                                                      g_link_color.name() + QLatin1String(";\">")
                                                : QLatin1String("\">")) +
                        t + QLatin1String("</a>");
                }
            }
            if (sp.is_emoji_run)
            {
                t = QLatin1String("<span style=\"font-size:") + QString::number(emoji_pt) +
                    QLatin1String("pt;\">") + t + QLatin1String("</span>");
            }
            html += t;
        }

        auto doc = std::make_unique<QTextDocument>();
        doc->setDefaultFont(base);
        doc->setDocumentMargin(0.0);
        if (!s.wrap)
        {
            // Single-line style: never wrap. Over-wide content (after the
            // hand-truncation above) clips at max_width — the QTextDocument
            // analogue of Pango's single_paragraph_mode, matching the
            // build_text fast path (QTextOption::NoWrap) and the GTK4
            // build_rich_text.
            QTextOption to = doc->defaultTextOption();
            to.setWrapMode(QTextOption::NoWrap);
            doc->setDefaultTextOption(to);
        }
        // pre-wrap: the spans are already whitespace-normalized text, not
        // HTML source — collapsing a run of spaces here would shift every
        // later QTextDocument position against the caller's span byte
        // offsets, so selection_rects() for a pill (paint_span_images) lands
        // on the wrong character. Wrapping is still governed by the
        // QTextOption wrap mode above.
        doc->setHtml(QLatin1String("<body style=\"white-space:pre-wrap;\">") + html +
                     QLatin1String("</body>"));
        if (!image_span_widths.empty())
        {
            doc->documentLayout()->registerHandler(kBlankObjectType, blank_object_handler());
            // Shared square box for plain custom emoticons (image_span_widths
            // == -1), sized from custom_emoji_pt (InlineCustomEmoji /
            // BigEmoji) — independent of emoji_pt, which only sizes native
            // is_emoji_run text runs.
            const qreal emoji_box = static_cast<qreal>(custom_emoji_pt) * 96.0 / 72.0;
            // Pill height: full ascent+descent of the paragraph's own role,
            // matching tk::measure_pill()'s width computation above. Note
            // this backend has no ascent/descent *split* the way CTRunDelegate
            // (macOS) does — QTextObjectInterface::intrinsicSize() only
            // returns one size, positioned via AlignBaseline like the
            // existing emoji box already is, so a pill (being taller than
            // plain text's own ascent) can grow this line's reported height
            // slightly more than macOS does. Not verified live (no Qt
            // toolchain in this environment) — flagging for whoever builds
            // this first.
            const qreal pill_box_h = static_cast<qreal>(role_ascent + role_descent);
            int pos = 0;
            for (qreal width : image_span_widths)
            {
                QTextCursor found = doc->find(QString(QChar(0xFFFC)), pos);
                if (found.isNull())
                {
                    break;
                }
                QTextCharFormat fmt;
                fmt.setObjectType(kBlankObjectType);
                if (width >= 0.0)
                {
                    fmt.setProperty(kBlankObjectWidthProperty, width);
                    fmt.setProperty(kBlankObjectHeightProperty, pill_box_h);
                }
                else
                {
                    fmt.setProperty(kBlankObjectWidthProperty, emoji_box);
                    fmt.setProperty(kBlankObjectHeightProperty, emoji_box);
                }
                // merge, not set: the anchor href/text-decoration this
                // character may already carry (see the pill-with-url case
                // above) must survive alongside the object-type properties —
                // setCharFormat() would silently replace it.
                found.mergeCharFormat(fmt);
                pos = found.position();
            }
        }
        if (s.max_width > 0)
        {
            doc->setTextWidth(static_cast<qreal>(s.max_width));
        }

        // A !s.wrap layout reports one line of the base role's metrics (see
        // QtRichTextLayout) so a taller inline-emoji run can't inflate the
        // caller's height math — matching build_text's single elided line.
        const QFontMetricsF base_fm(base);
        return std::make_unique<QtRichTextLayout>(std::move(doc), !s.wrap, base_fm.height(),
                                                  base_fm.ascent());
    }

    std::unique_ptr<CanvasFactory::OffscreenSurface> create_offscreen(Size logical_size,
                                                                      float scale_factor) override
    {
        if (logical_size.w <= 0 || logical_size.h <= 0 || scale_factor <= 0)
        {
            return nullptr;
        }
        const int pw = static_cast<int>(std::ceil(logical_size.w * scale_factor));
        const int ph = static_cast<int>(std::ceil(logical_size.h * scale_factor));
        if (pw <= 0 || ph <= 0)
        {
            return nullptr;
        }
        QImage img(pw, ph, QImage::Format_ARGB32_Premultiplied);
        // Must happen before QtOffscreenSurface attaches a QPainter to this
        // image (see its constructor's comment) — QImage's move constructor
        // preserves devicePixelRatio, so setting it here still holds once
        // img is moved in below.
        img.setDevicePixelRatio(scale_factor);
        img.fill(Qt::transparent);
        return std::make_unique<QtOffscreenSurface>(std::move(img));
    }

    bool can_render_emoji(std::string_view glyph) override
    {
        // Same font the picker cell asks for; Qt's fallback supplies the
        // emoji face, or a .notdef (glyph 0) from the primary font when no
        // installed font has the codepoint.
        QTextLayout layout(QString::fromUtf8(glyph.data(), static_cast<qsizetype>(glyph.size())),
                           cached_font(FontRole::EmojiPickerCell));
        layout.beginLayout();
        QTextLine line = layout.createLine();
        if (line.isValid())
        {
            line.setLineWidth(1.0e6);
        }
        layout.endLayout();

        // Zero-advance glyphs (a shaped-away VS16/ZWJ) don't count; a
        // sequence the font doesn't know falls apart into several visible
        // glyphs.
        int visible = 0;
        for (const QGlyphRun& run : layout.glyphRuns())
        {
            const QList<quint32> ids = run.glyphIndexes();
            const QList<QPointF> adv = run.rawFont().advancesForGlyphIndexes(ids);
            for (qsizetype i = 0; i < ids.size() && i < adv.size(); ++i)
            {
                if (adv[i].x() <= 0.0)
                {
                    continue;
                }
                if (ids[i] == 0)
                {
                    return false;
                }
                ++visible;
            }
        }
        return visible == 1;
    }
};

std::unique_ptr<CanvasFactory> make_factory()
{
    return std::make_unique<QtFactory>();
}

std::unique_ptr<Image> make_image(QImage img)
{
    return std::make_unique<QtImage>(std::move(img));
}

std::unique_ptr<Image> make_image_rgba(const std::uint8_t* rgba, int w, int h)
{
    if (!rgba || w <= 0 || h <= 0)
    {
        return nullptr;
    }
    return std::make_unique<QtImage>(QImage(rgba, w, h, w * 4, QImage::Format_RGBA8888).copy());
}

NativeImageHandle to_native_image(const Image& img)
{
    return static_cast<const QtImage&>(img).image();
}

} // namespace tk::qt6

// AUTOMOC (ui/linux-qt/CMakeLists.txt) needs this for BlankTextObjectInterface,
// a Q_OBJECT class defined directly in this .cpp rather than a header.
#include "canvas_qpainter.moc"
