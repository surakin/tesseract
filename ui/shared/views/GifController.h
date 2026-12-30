#pragma once
#include "tk/text_area.h" // tk::TextArea, tk::NavKey
#include "tk/weak_self.h"
#include "views/GifEngine.h"
#include "views/GifPopup.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tesseract
{
class Client;
}

namespace tesseract::views
{

// Drives the `/gif <query>` inline result strip for a single composer. Owns the
// engine, debounce + request correlation, and the send dispatch; the shell
// supplies a borrowed NativeTextArea, a borrowed GifPopup (mounted in the
// shell's own surface), and surface/SDK plumbing hooks. Platform-agnostic so
// every composer (main window + each pop-out, on every shell) shares it.
//
// Usage from a shell:
//   - create a GifPopup, mount it in a surface, pass its pointer here
//   - text area on_changed:  call on_text_changed() first; if it returns true,
//                            skip the shortcode/mention/slash popups
//   - text area popup-nav:   route to on_nav()
//   - text area on_submit:   if on_submit() returns true, do NOT send the text
//   - on_gif_results / on_gif_search_failed callbacks: route to on_results() /
//                            on_search_failed()
//
// `text_area` is ComposeBar's self-owned tk::TextArea (see
// ComposeBar::text_area()) — borrowed, not owned by this controller.
class GifController : public tk::EnableWeakSelf<GifController>
{
public:
    struct Hooks
    {
        // Position + show the (already-populated) popup above the composer.
        std::function<void()> show;
        std::function<void()> hide;
        std::function<void()> repaint;
        // Called instead of `repaint` when only the highlighted row changed (no
        // layout change). Optional - when unset, `repaint` is used, so existing
        // shells keep their behaviour.
        std::function<void()> repaint_selection;
        std::function<std::string()> room_id; // active room for the send
        std::function<tesseract::Client*()> client;
        // Where the composer is sending: the open thread ("" = main timeline)
        // and the message being replied to, cleared once sent.
        std::function<std::string()> thread_root;
        std::function<std::string()> reply_event_id;
        std::function<void()> clear_reply;
        // Worker / UI-thread plumbing (search + send run off the UI thread).
        std::function<void(std::function<void()>)> run_async;
        std::function<void(std::function<void()>)> post_to_ui;
        // Debounce timer: invoke the callback after `ms` on the UI thread.
        std::function<void(int ms, std::function<void()>)> post_delayed;
        // Provider credentials from app settings.
        std::function<std::string()> api_key;
        std::function<std::string()> client_key;
        // The composer's current text: a programmatic change raises no
        // on_text_changed, so Enter checks it.
        std::function<std::string()> text;
        // Clear the "/gif …" text from the composer after a successful send.
        std::function<void()> clear_composer;
        // Called on the UI thread before the async send. Returns cached bytes
        // if the strip already downloaded image_url (avoids a re-fetch at send
        // time). Returns an empty vector when no cache entry exists.
        std::function<std::vector<std::uint8_t>(const std::string& url)> get_cached_gif_bytes;
    };

    GifController(GifPopup* popup, Hooks hooks);
    ~GifController();

    // Returns true if the composer text is a `/gif <query>` command (a search
    // was scheduled / the strip is in play) — the caller should stop further
    // on_changed processing. Returns false (and hides the strip) otherwise.
    bool on_text_changed(const std::string& text);
    // Keyboard navigation while the strip is open; returns true if consumed.
    bool on_nav(tk::NavKey nk);
    // Enter pressed: send the selected GIF when the strip is open. Returns true
    // if a GIF was accepted (the caller must NOT send the composer text).
    bool on_submit();

    // SDK callback fan-in (routed by the shell). Stale request_ids are dropped.
    void on_results(std::uint64_t request_id, std::vector<tesseract::GifResult> results);
    void on_search_failed(std::uint64_t request_id, const std::string& message);

    bool visible() const
    {
        return visible_;
    }
    void hide();

private:
    // Selection-only repaint: hooks_.repaint_selection if set, else hooks_.repaint.
    void repaint_selection_() const;
    void run_search(std::string query);
    void accept(const tesseract::GifResult& gif);
    // Show a one-line message in the popup (empty key, no results, failed
    // search/send) so the strip never fails silently.
    void show_status(std::string message);

    GifPopup* popup_;
    Hooks hooks_;
    GifEngine engine_;

    std::string pending_query_;
    std::uint64_t request_seq_ = 0;  // last-issued search id
    std::uint64_t debounce_seq_ = 0; // last-scheduled debounce generation
    bool matched_ = false;           // composer text is currently a /gif command
    bool visible_ = false;

    static constexpr int kDebounceMs = 300;
    static constexpr std::uint32_t kLimit = GifPopup::kMaxCells; // what the strip shows
};

} // namespace tesseract::views
