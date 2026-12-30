#include "views/ShortcodeController.h"
#include "views/EmoticonReplacer.h"
#include "tk/emoji_support.h"
#include "tk/host.h"

#include <algorithm>
#include <utility>

namespace tesseract::views
{

namespace
{
std::vector<tesseract::ImagePackImage> empty_emoticons()
{
    return {};
}
} // namespace

ShortcodeController::ShortcodeController(tk::TextArea* text_area, ShortcodePopup* popup,
                                         Hooks hooks)
    : text_area_(text_area), popup_(popup), hooks_(std::move(hooks))
{
    if (popup_)
    {
        popup_->on_accepted = [this](ShortcodeSuggestion s)
        {
            accept(s);
        };
        popup_->on_dismissed = [this]
        {
            hide();
        };
    }
}

ShortcodeController::~ShortcodeController() = default;

bool ShortcodeController::on_text_changed(const std::string& text, int cursor)
{
    if (!text_area_ || !popup_ || applying_)
    {
        return false;
    }

    // Copying every pack image is left until the text holds a shortcode.
    std::optional<std::vector<tesseract::ImagePackImage>> loaded;
    auto packs = [this, &loaded]() -> const std::vector<tesseract::ImagePackImage>&
    {
        if (!loaded)
        {
            loaded = hooks_.emoticons ? hooks_.emoticons() : empty_emoticons();
        }
        return *loaded;
    };
    const auto tone = hooks_.skin_tone ? hooks_.skin_tone() : tesseract::emoji::SkinTone::None;
    const std::uint16_t max_version = text_area_ && text_area_->host()
                                          ? text_area_->host()->supported_emoji_version()
                                          : tk::kAllEmojiVersions;

    // Auto-expand: ":smile:" followed by a space / EOT → replace with the
    // glyph (Unicode) or an inline pill (custom emoticon).
    if (auto complete = engine_.find_complete(text, cursor))
    {
        if (auto exact = engine_.find_exact(complete->prefix, packs(), tone, max_version))
        {
            const auto& hit = *exact;
            applying_ = true;
            if (!hit.glyph.empty())
            {
                text_area_->replace_range(complete->start, complete->end, hit.glyph);
            }
            else
            {
                const tk::Image* image =
                    hooks_.resolve_image ? hooks_.resolve_image(hit.emoticon.url) : nullptr;
                text_area_->insert_emoticon(complete->start, complete->end, hit.shortcode,
                                            hit.emoticon.url, image);
            }
            applying_ = false;
        }
        hide();
        return true;
    }

    // Plain-text emoticon (opt-in): ":-) " → glyph.
    if (hooks_.emoticons_enabled && hooks_.emoticons_enabled())
    {
        if (auto emo = find_emoticon(text, cursor, max_version))
        {
            applying_ = true;
            text_area_->replace_range(emo->start, emo->end, std::string(emo->glyph));
            applying_ = false;
            hide();
            return true;
        }
    }

    // Popup: ":gri" → show suggestions once at least two chars are typed.
    auto m = engine_.find_prefix(text, cursor);
    if (!m || m->prefix.size() < static_cast<std::size_t>(kMinPrefix))
    {
        if (visible_)
        {
            hide();
        }
        return false;
    }
    suggestions_ = engine_.lookup(m->prefix, packs(), 8, tone, max_version);
    if (suggestions_.empty())
    {
        if (visible_)
        {
            hide();
        }
        return false;
    }
    active_match_ = *m;
    if (hooks_.fetch_image)
    {
        for (const auto& sugg : suggestions_)
        {
            if (!sugg.emoticon.url.empty())
            {
                hooks_.fetch_image(sugg.emoticon.url);
            }
        }
    }
    popup_->set_suggestions(suggestions_); // preselects row 0
    if (hooks_.show)
    {
        hooks_.show(text_area_->cursor_rect(), popup_->visible_rows());
    }
    visible_ = true;
    return true;
}

bool ShortcodeController::on_nav(tk::NavKey nk)
{
    if (!visible_ || !popup_)
    {
        return false;
    }
    int cur = popup_->selected_index();
    int n = popup_->visible_rows();
    if (n <= 0)
    {
        return true;
    }
    int next = cur;
    switch (nk)
    {
    case tk::NavKey::Up:
        next = std::max(0, cur - 1);
        break;
    case tk::NavKey::Down:
        next = std::min(n - 1, cur + 1);
        break;
    case tk::NavKey::Tab:
    {
        if (cur >= 0 && std::cmp_less(cur, suggestions_.size()))
        {
            accept(suggestions_[cur]);
        }
        else
        {
            hide();
        }
        return true;
    }
    case tk::NavKey::ShiftTab:
        return false;
    case tk::NavKey::Escape:
        hide();
        return true;
    default:
        // Left/Right: let the caret move.
        return false;
    }
    popup_->set_selected_index(next);
    repaint_selection_();
    return true;
}

bool ShortcodeController::on_submit()
{
    if (!visible_ || !popup_)
    {
        return false;
    }
    int sel = popup_->selected_index();
    if (sel >= 0 && std::cmp_less(sel, suggestions_.size()))
    {
        accept(suggestions_[sel]);
        return true;
    }
    hide();
    return false;
}

void ShortcodeController::accept(const ShortcodeSuggestion& s)
{
    applying_ = true;
    if (!s.glyph.empty())
    {
        replace_with(s.glyph);
        applying_ = false;
        return;
    }
    if (text_area_)
    {
        const tk::Image* image =
            hooks_.resolve_image ? hooks_.resolve_image(s.emoticon.url) : nullptr;
        text_area_->insert_emoticon(active_match_.start, active_match_.end, s.shortcode,
                                    s.emoticon.url, image);
    }
    applying_ = false;
    hide();
}

void ShortcodeController::replace_with(const std::string& r)
{
    if (text_area_)
    {
        text_area_->replace_range(active_match_.start, active_match_.end, r);
    }
    hide();
}

void ShortcodeController::repaint_selection_() const
{
    if (hooks_.repaint_selection)
    {
        hooks_.repaint_selection();
    }
    else if (hooks_.repaint)
    {
        hooks_.repaint();
    }
}

void ShortcodeController::hide()
{
    if (!visible_)
    {
        return;
    }
    visible_ = false;
    if (hooks_.hide)
    {
        hooks_.hide();
    }
}

} // namespace tesseract::views
