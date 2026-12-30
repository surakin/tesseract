#pragma once
#include "tk/text_area.h" // tk::TextArea, tk::NavKey
#include "views/SlashCommandEngine.h"
#include "views/SlashCommandPopup.h"

#include <tesseract/bot_command.h>
#include <tesseract/client.h> // tesseract::Result

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace tesseract
{
class Client;
}

namespace tesseract::views
{

// Drives the `/command` autocomplete popup for a single composer. Owns the
// engine and selection state; the shell supplies a borrowed NativeTextArea, a
// borrowed SlashCommandPopup (mounted in the shell's own surface), and
// surface/SDK plumbing hooks. Platform-agnostic so every composer (main window
// + each pop-out, on every shell) shares one implementation — mirrors
// MentionController / GifController.
//
// Usage from a shell:
//   - create a SlashCommandPopup, mount it in a surface, pass its pointer here
//   - text area on_changed:  call on_text_changed() (see ComposePopups.h for the
//                            priority dispatch across all composer popups)
//   - text area popup-nav:   route to on_nav()
//   - text area on_submit:   if on_submit() returns true, do NOT send the text
class SlashCommandController
{
public:
    struct Hooks
    {
        // Position + show the popup surface anchored at `cursor` (surface-local),
        // sized for `rows` rows. The popup widget is already mounted by the shell.
        std::function<void(tk::Rect cursor, int rows)> show;
        std::function<void()> hide;
        std::function<void()> repaint;
        // True while commands don't apply (a thread is open): what is typed is
        // then sent as it stands.
        std::function<bool()> suppressed;
        // Called instead of `repaint` when only the highlighted row changed (no
        // layout change). Optional - when unset, `repaint` is used, so existing
        // shells keep their behaviour.
        std::function<void()> repaint_selection;
        std::function<std::string()> room_id; // active room for the send
        std::function<tesseract::Client*()> client;
        // Clear the shell's shared composer mirror (RoomView::clear_compose_text)
        // after an arg-less command is dispatched. The controller already empties
        // the native text area; this keeps the view's cached text in sync.
        std::function<void()> clear_composer;
        // Report an arg-less command whose server call failed (e.g. a
        // permission error), with the error message. No-op if unset.
        std::function<void(std::string error)> on_command_failed;
        // Send an arg-less command ("/poll", "/leave", "/shrug", ...) through the
        // shell's normal composer send path (ShellBase::dispatch_room_send_), so
        // a command behaves identically with or without the popup open.
        std::function<tesseract::Result(const std::string& body)> send_command;
        // Run a bot command's send off the UI thread and hand its result to
        // `done` on it. Unset: the send happens inline.
        std::function<void(std::function<tesseract::Result(tesseract::Client&)> work,
                           std::function<void(tesseract::Result)> done)>
            run_send;
        // MSC4391 bot commands currently known for the active room (already
        // filtered to joined senders — see Client::list_room_bot_commands).
        // Called on every keystroke while the popup could be shown; no-op
        // (empty list) if unset, so shells that haven't wired this yet just
        // see built-in commands, same as before this feature existed.
        std::function<std::vector<tesseract::CommandDescription>()> bot_commands;
    };

    SlashCommandController(tk::TextArea* text_area, SlashCommandPopup* popup, Hooks hooks);
    ~SlashCommandController();

    // Returns true if a `/`-prefix was handled (popup shown) — the caller should
    // stop further on_changed processing.
    bool on_text_changed(const std::string& text, int cursor_byte_pos);
    // Keyboard navigation while the popup is open; returns true if consumed.
    bool on_nav(tk::NavKey nk);
    // Enter pressed: accept the selected command when visible. Returns true if a
    // command was accepted (the caller must NOT send the message).
    bool on_submit();

    bool visible() const
    {
        return visible_;
    }
    void hide();

    // True while collecting positional arguments for a previously-accepted
    // bot command (i.e. showing the hint row, not a suggestion list). The
    // shell's send handler checks this before falling through to the normal
    // dispatch_compose_send path — see ShellBase::dispatch_room_send_.
    bool collecting_bot_command_args() const
    {
        return active_bot_command_.has_value();
    }

private:
    // Selection-only repaint: hooks_.repaint_selection if set, else hooks_.repaint.
    void repaint_selection_() const;
    void accept(const SlashCommandSuggestion& s);
    // Recompute and show the argument hint (or error, if `error` is set)
    // for the in-progress bot command, given the composer text after the
    // "/command_name " prefix.
    void update_arg_hint(const std::string& args_text, const std::string& error = {});
    // Validate + send the in-progress bot command. Returns true (and clears
    // composer/state) on success; on failure, shows the error in the hint
    // row and leaves the composer text untouched so the user can fix it.
    bool submit_bot_command();

    // Expires with the controller, for send results that arrive late.
    std::shared_ptr<char> alive_ = std::make_shared<char>();
    tk::TextArea* text_area_;
    SlashCommandPopup* popup_;
    Hooks hooks_;
    SlashCommandEngine engine_;
    bool visible_ = false;
    // Set while collecting_bot_command_args() — the suggestion the user
    // accepted, carrying the full parameter list needed for hinting/
    // validation/send.
    std::optional<SlashCommandSuggestion> active_bot_command_;
};

} // namespace tesseract::views
