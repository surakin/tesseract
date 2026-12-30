#include "tesseract/maintenance.h"

#include "tesseract/client.h"
#include "tesseract/paths.h"
#include "tesseract/secret_store.h"
#include "tesseract/session_store.h"
#include "tesseract/settings.h"

namespace tesseract
{

LogoutAllReport logout_all_accounts()
{
    LogoutAllReport report;

    // Same startup housekeeping restore_all_accounts_blocking_ does, so a
    // pre-multi-account install is found at its current location.
    SessionStore::migrate_legacy_layout();

    SessionStore::AccountIndex index = SessionStore::load_index();
    if (index.corrupt)
    {
        report.index_corrupt = true;
        return report;
    }

    // Recovery keys Tesseract made and the user hasn't saved yet are the only
    // copy: like a sign-out from the app, keep those (and their reminders).
    auto& settings = Settings::instance();
    settings.load_from_disk(config_dir());
    bool settings_changed = false;

    SessionStore::AccountIndex kept;
    kept.folders = index.folders;
    for (const auto& uid : index.user_ids)
    {
        LogoutOutcome outcome;
        outcome.user_id = uid;

        // Mirrors the per-account restore in
        // ShellBase::restore_all_accounts_blocking_, minus sync: the session
        // only needs to be live long enough to revoke it.
        auto found = SessionStore::lookup_account_with_key(uid);
        if (found.status == SessionStore::AccountLookup::Status::Unreadable)
        {
            // Wiping now would delete the store but leave a working token in
            // the keyring. Leave the account for a run that can read it.
            outcome.error = "saved session can't be read (is the keyring locked?); account kept";
            outcome.kept = true;
            report.accounts.push_back(std::move(outcome));
            kept.user_ids.push_back(uid);
            continue;
        }
        if (found.status == SessionStore::AccountLookup::Status::Found)
        {
            const auto* loaded = &found.account;
            Client client;
            client.set_data_dir(SessionStore::sdk_store_dir(uid).string());
            if (!loaded->store_key.empty())
            {
                client.set_store_key(loaded->store_key);
            }
            if (Result res = client.restore_session(loaded->session_json); !res)
            {
                outcome.error = res.message;
            }
            else if (Result out = client.logout(); !out)
            {
                outcome.error = out.message;
            }
            else
            {
                outcome.server_ok = true;
            }
        }
        else
        {
            outcome.error = "no stored session";
        }

        // Wipe locally regardless: the user asked for these accounts to be
        // gone from this machine even if the homeserver is unreachable.
        outcome.secrets_removed = SessionStore::clear_account(uid);
        if (!settings.recovery_key_unsaved.contains(uid))
        {
            outcome.secrets_removed =
                SecretStore::remove_recovery_key(uid) && outcome.secrets_removed;
            settings_changed |= settings.save_key_reminder_dismissals.erase(uid) > 0;
            settings_changed |= settings.save_key_reminder_snoozed_until.erase(uid) > 0;
        }
        report.accounts.push_back(std::move(outcome));
    }
    if (settings_changed)
    {
        settings.save_to_disk(config_dir());
    }

    if (kept.user_ids.empty())
    {
        kept = {};
    }
    else
    {
        kept.active_user_id = kept.user_ids.front();
    }
    SessionStore::save_index(kept);
    return report;
}

} // namespace tesseract
