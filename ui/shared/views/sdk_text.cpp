#include "views/sdk_text.h"

#include "tk/i18n.h"

#include <cstdlib>

namespace tesseract::views::sdk_text
{

namespace
{
constexpr char kMark = '\x01';

std::string counted(const char* one, const char* many, const std::string& arg)
{
    const long n = std::strtol(arg.c_str(), nullptr, 10);
    return tk::trf(tk::trn(one, many, n), {arg});
}
} // namespace

std::string localize(std::string_view text)
{
    if (text.empty() || text.front() != kMark)
    {
        return std::string(text);
    }

    text.remove_prefix(1);
    std::string name(text.substr(0, text.find(kMark)));
    std::string arg;
    if (const auto at = text.find(kMark); at != std::string_view::npos)
    {
        arg = std::string(text.substr(at + 1));
    }

    // Previews of non-text messages.
    if (name == "image")
    {
        return tk::tr("(image)");
    }
    if (name == "file")
    {
        return tk::tr("(file)");
    }
    if (name == "voice")
    {
        return tk::tr("(voice)");
    }
    if (name == "audio")
    {
        return tk::tr("(audio)");
    }
    if (name == "video")
    {
        return tk::tr("(video)");
    }
    if (name == "gallery")
    {
        return tk::tr("(gallery)");
    }
    if (name == "message")
    {
        return tk::tr("(message)");
    }
    if (name == "sticker")
    {
        return tk::tr("(sticker)");
    }
    if (name == "deleted")
    {
        return tk::tr("(deleted)");
    }
    if (name == "unavailable")
    {
        return tk::tr("(unavailable)");
    }
    if (name == "poll")
    {
        return arg.empty() ? tk::tr("(poll)") : tk::trf(tk::tr("(poll) {0}"), {arg});
    }

    // Why a message couldn't be decrypted.
    if (name == "utd_sent_before_join")
    {
        return tk::tr("🔒 Sent before you joined this room");
    }
    if (name == "utd_identity_changed")
    {
        return tk::tr("🔒 Sender's identity changed since you verified them");
    }
    if (name == "utd_unsigned_device")
    {
        return tk::tr("🔒 Sender's device is not signed");
    }
    if (name == "utd_unknown_device")
    {
        return tk::tr("🔒 Sender's device is unknown");
    }
    if (name == "utd_backup_off")
    {
        return tk::tr("🔒 History unavailable (key backup is off)");
    }
    if (name == "utd_withheld_insecure")
    {
        return tk::tr("🔒 Sender blocked this device");
    }
    if (name == "utd_withheld_sender")
    {
        return tk::tr("🔒 Key was not shared with this device");
    }
    if (name == "utd_verify_device")
    {
        return tk::tr("🔒 Verify this device to access history");
    }
    if (name == "utd_unknown")
    {
        return tk::tr("🔒 Unable to decrypt");
    }

    // What a change to the pinned messages did (shown after the sender's name).
    if (name == "pin_cleared")
    {
        return tk::tr("cleared all pinned messages");
    }
    if (name == "pin_added")
    {
        return tk::tr("pinned a message");
    }
    if (name == "pin_removed")
    {
        return tk::tr("unpinned a message");
    }
    if (name == "pin_added_n")
    {
        return counted("pinned {0} message", "pinned {0} messages", arg);
    }
    if (name == "pin_removed_n")
    {
        return counted("unpinned {0} message", "unpinned {0} messages", arg);
    }
    if (name == "pin_changed")
    {
        return tk::tr("changed the pinned messages");
    }

    // Errors, as {code, message}; "{0}" takes the code's argument.
    struct Error
    {
        const char* code;
        const char* message;
    };
    static constexpr Error kErrors[] = {
        {"save_layout_failed", tk::N_("Couldn't save your room layout: {0}")},
        {"reset_cancelled", tk::N_("The reset was cancelled.")},
        {"gif_load_failed", tk::N_("Couldn't load GIF")},
        {"recovery_key_empty", tk::N_("Enter your recovery key or passphrase.")},
        {"no_recovery_key", tk::N_("No recovery key is set up for this account.")},
        {"passphrase_empty", tk::N_("The passphrase must not be empty.")},
        {"dir_timeout", tk::N_("Your homeserver took too long to respond")},
        {"dir_timeout_server", tk::N_("{0} took too long to respond")},
        {"dir_bad_server", tk::N_("Invalid server name: {0}")},
        {"room_not_found", tk::N_("Room not found")},
        {"space_not_found", tk::N_("Space not found")},
        {"invalid_user", tk::N_("Invalid user ID")},
        {"invalid_room", tk::N_("Invalid room ID or alias")},
        {"no_route_server", tk::N_("Couldn't find a server to route this room through")},
        {"network_error", tk::N_("Network error: {0}")},
        {"server_error", tk::N_("Server error: {0}")},
        {"image_download_failed", tk::N_("Couldn't download the image")},
        {"bad_url", tk::N_("Not a valid web address")},
        {"membership_missing", tk::N_("Couldn't find your membership in this room")},
        {"sticker_too_large", tk::N_("The encrypted sticker is too large to save")},
        {"sticker_download_failed", tk::N_("Couldn't download the encrypted sticker: {0}")},
        {"sticker_download_timeout", tk::N_("Downloading the encrypted sticker timed out")},
        {"sticker_not_image", tk::N_("The encrypted sticker is not an image")},
        {"sticker_upload_failed", tk::N_("Couldn't upload the sticker: {0}")},
        {"sticker_not_saved", tk::N_("Save the sticker before adding it to favourites")},
        {"shortcode_missing", tk::N_("That shortcode does not exist")},
        {"packs_unreadable", tk::N_("Couldn't read the room's packs; nothing was changed")},
        {"pack_save_failed", tk::N_("Couldn't save the image pack: {0}")},
        {"personal_pack_disabled",
         tk::N_("Your personal sticker pack is turned off. Turn on “Support older image "
                "packs” in Settings → Emojis & Stickers.")},
        {"qr_failed", tk::N_("Signing in the other device failed")},
        {"forward_undecryptable",
         tk::N_("This message could not be decrypted, so it can't be forwarded")},
        {"forward_unsupported", tk::N_("{0} events can't be forwarded")},
        {"forward_empty", tk::N_("This message has nothing that can be forwarded")},
        {"forward_too_large", tk::N_("This message is too large to forward")},
        {"signin_interrupted", tk::N_("Sign-in was interrupted; start again")},
        {"signin_timeout",
         tk::N_("The sign-in in the browser was not completed in time; start again")},
        {"login_failed", tk::N_("Sign-in failed: {0}")},
        {"export_busy", tk::N_("Another export is already running")},
        {"export_stalled", tk::N_("The export stopped making progress")},
        {"export_failed", tk::N_("Export failed: {0}")},
    };
    for (const auto& error : kErrors)
    {
        if (name == error.code)
        {
            return tk::trf(tk::tr(error.message), {arg});
        }
    }

    return name; // a code from a newer SDK: better its name than a control character
}

} // namespace tesseract::views::sdk_text
