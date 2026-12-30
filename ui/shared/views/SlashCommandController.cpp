#include "views/SlashCommandController.h"

#include "views/SlashCommands.h"

#include <tesseract/client.h>

#include <algorithm>
#include <utility>

namespace tesseract::views
{

SlashCommandController::SlashCommandController(tk::TextArea* text_area, SlashCommandPopup* popup,
                                               Hooks hooks)
    : text_area_(text_area), popup_(popup), hooks_(std::move(hooks))
{
    if (popup_)
    {
        popup_->on_accepted = [this](SlashCommandSuggestion s)
        {
            accept(s);
        };
        popup_->on_dismissed = [this]
        {
            hide();
        };
    }
}

SlashCommandController::~SlashCommandController() = default;

namespace
{

// Count tokens in `s` already "closed" by a trailing space outside any quote.
// A token still being typed doesn't count, nor does one inside an open
// (unterminated) quote, so the hint stays on the parameter being entered.
std::size_t completed_token_count(const std::string& s)
{
    std::size_t count = 0;
    bool in_token = false;
    char quote = '\0';
    for (char c : s)
    {
        if (quote != '\0')
        {
            if (c == quote)
            {
                quote = '\0';
            }
            continue;
        }
        if (c == '"' || c == '\'')
        {
            quote = c;
            in_token = true;
        }
        else if (c == ' ' || c == '\t')
        {
            if (in_token)
            {
                in_token = false;
                ++count;
            }
        }
        else
        {
            in_token = true;
        }
    }
    return count;
}

} // namespace

bool SlashCommandController::on_text_changed(const std::string& text, int cursor)
{
    if (!text_area_ || !popup_)
    {
        return false;
    }
    if (hooks_.suppressed && hooks_.suppressed())
    {
        hide();
        return false;
    }

    if (active_bot_command_)
    {
        std::string prefix = "/" + active_bot_command_->name + " ";
        if (text.starts_with(prefix))
        {
            update_arg_hint(text.substr(prefix.size()));
            return true;
        }
        // User backspaced past the command name (or retyped over it) — exit
        // arg-collection mode and fall through to normal handling below.
        hide();
    }

    auto m = engine_.find_prefix(text, cursor);
    if (!m)
    {
        if (visible_)
        {
            hide();
        }
        return false;
    }
    auto bot_cmds =
        hooks_.bot_commands ? hooks_.bot_commands() : std::vector<tesseract::CommandDescription>{};
    auto items = engine_.lookup(m->prefix, bot_cmds);
    const bool unmatched = items.empty();
    if (unmatched)
    {
        // No prefix match — show the full command list instead of hiding, so
        // the user can still browse/pick one.
        items = engine_.lookup("", bot_cmds);
    }
    if (items.empty())
    {
        if (visible_)
        {
            hide();
        }
        return false;
    }
    popup_->set_suggestions(std::move(items)); // preselects row 0
    if (unmatched)
    {
        popup_->set_selected_index(-1); // Enter sends what was typed
    }
    if (hooks_.show)
    {
        hooks_.show(text_area_->cursor_rect(), popup_->visible_rows());
    }
    visible_ = true;
    return true;
}

bool SlashCommandController::on_nav(tk::NavKey nk)
{
    if (!visible_ || !popup_)
    {
        return false;
    }
    if (active_bot_command_)
    {
        // No suggestion list while collecting args — only Escape does
        // anything (cancels back to a plain composer).
        if (nk == tk::NavKey::Escape)
        {
            hide();
            return true;
        }
        return false;
    }
    int cur = popup_->selected_index();
    int n = static_cast<int>(popup_->total_rows());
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
        int sel = popup_->selected_index();
        if (sel >= 0 && std::cmp_less(sel, popup_->total_rows()))
        {
            accept(popup_->suggestion_at(sel));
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

bool SlashCommandController::on_submit()
{
    if (!visible_ || !popup_)
    {
        return false;
    }
    if (active_bot_command_)
    {
        return submit_bot_command();
    }
    int sel = popup_->selected_index();
    if (sel >= 0 && std::cmp_less(sel, popup_->total_rows()))
    {
        const auto chosen = popup_->suggestion_at(sel);
        // A command without arguments runs on accept, so part of its name is
        // completed first rather than run.
        const std::string full = "/" + chosen.name;
        if (chosen.is_builtin && chosen.args_hint.empty() && text_area_ &&
            text_area_->text() != full)
        {
            text_area_->replace_range(0, static_cast<int>(text_area_->text().size()), full);
            return true;
        }
        accept(chosen);
        return true;
    }
    hide();
    return false;
}

void SlashCommandController::accept(const SlashCommandSuggestion& s)
{
    if (!text_area_)
    {
        return;
    }

    if (!s.is_builtin)
    {
        // Bot command — always autocomplete to "/name " and enter
        // arg-collection mode; never dispatched arg-less even when it
        // declares zero parameters (one code path for every bot command).
        std::string body = "/" + s.name + " ";
        text_area_->replace_range(0, static_cast<int>(text_area_->text().size()), body);
        active_bot_command_ = s;
        update_arg_hint(std::string{});
        return;
    }

    hide();
    if (s.args_hint.empty())
    {
        // No args: run it through the shell's normal send path, exactly like a
        // typed-and-sent command (the registry decides what it does).
        const std::string body = "/" + s.name;
        if (hooks_.send_command)
        {
            const tesseract::Result r = hooks_.send_command(body);
            if (!r && hooks_.on_command_failed)
            {
                hooks_.on_command_failed(r.message);
            }
        }
        text_area_->set_text("");
        if (hooks_.clear_composer)
        {
            hooks_.clear_composer();
        }
    }
    else
    {
        // Needs args — autocomplete to `/name ` and leave the composer open for
        // the user to type arguments. replace_range (not set_text) keeps the
        // caret after the trailing space and the shared composer state in sync.
        std::string body = "/" + s.name + " ";
        text_area_->replace_range(0, static_cast<int>(text_area_->text().size()), body);
    }
}

void SlashCommandController::update_arg_hint(const std::string& args_text, const std::string& error)
{
    if (!active_bot_command_ || !popup_)
    {
        return;
    }
    tesseract::CommandDescription desc;
    desc.command = active_bot_command_->name;
    desc.parameters = active_bot_command_->bot_parameters;

    bool is_error = !error.empty();
    std::string text =
        is_error ? error
                 : tesseract::next_bot_command_arg_hint(desc, completed_token_count(args_text));
    popup_->show_hint(text, is_error);
    if (hooks_.show)
    {
        hooks_.show(text_area_->cursor_rect(), 1);
    }
    visible_ = true;
    if (hooks_.repaint)
    {
        hooks_.repaint();
    }
}

bool SlashCommandController::submit_bot_command()
{
    if (!active_bot_command_ || !text_area_)
    {
        return false;
    }
    tesseract::Client* c = hooks_.client ? hooks_.client() : nullptr;
    std::string rid = hooks_.room_id ? hooks_.room_id() : std::string{};
    if (!c || rid.empty())
    {
        // Account torn down while the popup was open — nothing to send.
        hide();
        return true;
    }

    std::string prefix = "/" + active_bot_command_->name + " ";
    std::string text = text_area_->text();
    std::string args_text = text.starts_with(prefix) ? text.substr(prefix.size()) : std::string{};

    tesseract::CommandDescription desc;
    desc.command = active_bot_command_->name;
    desc.sender = active_bot_command_->bot_sender_id;
    desc.parameters = active_bot_command_->bot_parameters;

    const auto inv = tesseract::prepare_bot_command_send(rid, desc, args_text);
    if (!inv.ok)
    {
        // Keep the composer text intact and show the error in place of the
        // hint — the MSC's whole point is not regressing "no feedback on
        // bad input", so a failed send must never silently no-op.
        update_arg_hint(args_text, inv.error);
        return true;
    }
    auto send = [rid, inv](tesseract::Client& client)
    {
        return client.send_bot_command(rid, inv.body, "", inv.mentions, inv.command,
                                       inv.arguments_json);
    };
    if (!hooks_.run_send)
    {
        const tesseract::Result r = send(*c);
        if (!r.ok)
        {
            update_arg_hint(args_text, r.message);
            return true;
        }
    }

    text_area_->set_text("");
    if (hooks_.clear_composer)
    {
        hooks_.clear_composer();
    }
    hide();
    if (hooks_.run_send)
    {
        // The composer is already clear; a refusal brings the line back if
        // nothing else has been typed in that room.
        hooks_.run_send(std::move(send),
                        [this, rid, text, alive = std::weak_ptr<char>(alive_)](tesseract::Result r)
                        {
                            if (r.ok || alive.expired())
                            {
                                return;
                            }
                            if (hooks_.on_command_failed)
                            {
                                hooks_.on_command_failed(r.message);
                            }
                            if (hooks_.room_id && hooks_.room_id() == rid &&
                                text_area_->text().empty())
                            {
                                text_area_->set_text(text);
                            }
                        });
    }
    return true;
}

void SlashCommandController::repaint_selection_() const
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

void SlashCommandController::hide()
{
    active_bot_command_.reset();
    if (popup_)
    {
        popup_->clear_hint();
    }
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
