#include "views/ComposerPreviewPanel.h"

#include "tk/i18n.h"
#include "tk/theme.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace tesseract::views
{

namespace
{
constexpr float kRadius = 6.0f;
constexpr float kLabelPadX = 8.0f;
constexpr std::uint8_t kTintAlpha = 14;
} // namespace

ComposerPreviewPanel::ComposerPreviewPanel()
{
    list_ = add_child(std::make_unique<MessageListView>());
    list_->set_enabled(false);
}

const MessageRowData* ComposerPreviewPanel::message() const
{
    return list_->messages().empty() ? nullptr : &list_->messages().front();
}

void ComposerPreviewPanel::set_message(MessageRowData message)
{
    std::vector<MessageRowData> rows;
    rows.push_back(std::move(message));
    list_->set_messages(std::move(rows));
    list_->scroll_to_bottom(); // what was just typed stays in view
}

float ComposerPreviewPanel::preferred_height(tk::LayoutCtx& ctx, float w, float max_h)
{
    const float list_max = std::max(0.0f, max_h - kHeaderH - kInset);
    list_->arrange(ctx, {bounds_.x + kInset, bounds_.y + kHeaderH,
                         std::max(0.0f, w - 2.0f * kInset), list_max});
    const float content = std::ceil(list_->content_height());
    return kHeaderH + std::min(content, list_max) + kInset;
}

std::string ComposerPreviewPanel::access_name() const
{
    return tk::tr("Preview, not sent");
}

tk::Size ComposerPreviewPanel::measure(tk::LayoutCtx& ctx, tk::Size constraints)
{
    return {constraints.w, preferred_height(ctx, constraints.w, constraints.h)};
}

void ComposerPreviewPanel::arrange(tk::LayoutCtx& ctx, tk::Rect bounds)
{
    bounds_ = bounds;
    tk::TextStyle st{};
    st.role = tk::FontRole::Small;
    st.wrap = false;
    st.max_width = std::max(0.0f, bounds.w - 2.0f * kLabelPadX);
    label_ = ctx.factory.build_text(tk::tr("Preview \xc2\xb7 not sent"), st);
    list_->arrange(ctx, {bounds.x + kInset, bounds.y + kHeaderH,
                         std::max(0.0f, bounds.w - 2.0f * kInset),
                         std::max(0.0f, bounds.h - kHeaderH - kInset)});
}

void ComposerPreviewPanel::paint(tk::PaintCtx& ctx)
{
    const tk::Color accent = ctx.theme.palette.accent;
    const tk::Color tint = tk::Color::rgba(accent.r, accent.g, accent.b, kTintAlpha);
    {
        tk::ClipScope clip(ctx.canvas, bounds_);
        list_->paint(ctx);
    }
    // Over the list, whose own background would hide a fill underneath.
    ctx.canvas.fill_rounded_rect(bounds_, kRadius, tint);
    ctx.canvas.stroke_rounded_rect(bounds_, kRadius, accent, 1.0f);
    if (label_)
    {
        const float lh = label_->measure().h;
        ctx.canvas.draw_text(*label_, {bounds_.x + kLabelPadX, bounds_.y + (kHeaderH - lh) * 0.5f},
                             ctx.theme.palette.text_secondary);
    }
}

} // namespace tesseract::views
