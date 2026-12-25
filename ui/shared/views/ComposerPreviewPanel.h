#pragma once

#include "tk/canvas.h"
#include "tk/widget.h"
#include "views/MessageListView.h"

#include <memory>
#include <optional>
#include <string>

namespace tesseract::views
{

// The composer's "this is how it will look" box: one unsent message drawn by a
// real (but disabled, so inert apart from scrolling) MessageListView, under a
// label and inside an accent outline so it can't be taken for a sent message.
class ComposerPreviewPanel : public tk::Widget
{
protected:
    ComposerPreviewPanel();
    TK_WIDGET_FACTORY_FRIEND(ComposerPreviewPanel)

public:
    static constexpr float kHeaderH = 20.0f;
    static constexpr float kInset = 1.0f;

    MessageListView* list() const
    {
        return list_;
    }
    const MessageRowData* message() const;
    void set_message(MessageRowData message);

    // Height wanted at width `w`, at most `max_h`.
    float preferred_height(tk::LayoutCtx& ctx, float w, float max_h);

    tk::Size measure(tk::LayoutCtx& ctx, tk::Size constraints) override;
    void arrange(tk::LayoutCtx& ctx, tk::Rect bounds) override;
    void paint(tk::PaintCtx& ctx) override;
    tk::Role access_role() const override
    {
        return tk::Role::Group;
    }
    std::string access_name() const override;

private:
    MessageListView* list_ = nullptr;
    std::unique_ptr<tk::TextLayout> label_;
};

} // namespace tesseract::views
