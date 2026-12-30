#pragma once
#include <mutex>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace tesseract
{

/// Persistent on-disk store for OAuth session blobs.
///
/// Account data lives under `data_dir()` (see paths.h), NOT `config_dir()` —
/// only `app_settings.json` belongs in the config directory.
///   Windows : %APPDATA%/Tesseract/        (data_dir() == config_dir())
///   macOS   : $HOME/Library/Application Support/Tesseract/ (data == config)
///   Linux   : $XDG_DATA_HOME/tesseract/    (defaults to ~/.local/share/tesseract)
///
///   <data>/accounts.json                                 ← index
///   <data>/accounts/<sanitized-uid>/session.json         ← PersistedSession
///   <data>/accounts/<sanitized-uid>/matrix-store/        ← SDK SQLite cache
///
/// Two migrations run on first launch via `migrate_legacy_layout()`:
///   (a) the pre-multi-account single-account layout (a `session.json` directly
///       under `config_dir()` plus the SDK's old `matrix-store/`), and
///   (b) a multi-account `accounts/` tree left under `config_dir()` by builds
///       that predate the data/config split (Linux only).
/// After migration the legacy `path()` / `load()` / `save()` / `clear()` static
/// helpers are effectively dead code — callers should use the per-account
/// methods.
///
/// The session blob carries OAuth tokens + cross-signing metadata. v1 stores
/// them in plaintext on every platform; the migration path is to move
/// access/refresh tokens into the platform secret store (DPAPI / libsecret /
/// Keychain) and keep only homeserver + user_id in this file. Don't add
/// fields without thinking about that migration.
class SessionStore
{
public:
    // ---------- Legacy single-account API (kept until shells migrate) ----------

    /// Absolute path to the legacy single-account session file.
    static std::string path();
    static std::optional<std::string> load();
    static bool save(const std::string& json);
    static void clear();

    // ---------- Multi-account API ----------

    /// Index of every account whose session is persisted on disk, plus which
    /// one is the foreground account. `active_user_id` is empty when no
    /// accounts are present.
    struct AccountIndex
    {
        std::string active_user_id;
        std::vector<std::string> user_ids;

        /// user_id -> account folder name (relative to `<data>/accounts/`),
        /// for accounts whose folder isn't the plain `sanitize_user_id(uid)`
        /// default. A uid absent from this map uses that default — this
        /// keeps every already-logged-in install's accounts.json (written
        /// before this map existed) valid with no migration.
        ///
        /// Only `allocate_account_dir()` populates non-default entries, when
        /// the default name is already taken by a not-yet-cleaned-up folder
        /// from a previous session (see its doc comment for why that
        /// happens, and why colliding with it — merging or overwriting into
        /// it — is not safe to attempt).
        std::unordered_map<std::string, std::string> folders;

        /// True when `accounts.json` existed on disk but could not be parsed
        /// (truncated / malformed JSON). This is distinct from a legitimately
        /// absent file, which yields an empty index with `corrupt == false`.
        ///
        /// A corrupt index must NOT be mistaken for "no accounts": that would
        /// silently drop every known account and force a re-login of each. When
        /// this flag is set, `save_index` refuses to clobber the (recoverable)
        /// file with a fresh empty set on the same run — it quarantines the
        /// original to `accounts.json.corrupt` first.
        bool corrupt = false;

        /// True when this index was actually read from a valid
        /// `accounts.json` (or recovered from `accounts.json.bak`). False for
        /// an absent file and for a corrupt one. Destructive callers (the
        /// orphan sweep) require it: an absent index says nothing about
        /// which account folders are still in use.
        bool present = false;
    };

    /// Replace `:` / `/` / `\` / `@` (anything that would be awkward in a
    /// path segment) with `_`. Returns an empty string when the input is
    /// empty or sanitises to nothing.
    static std::string sanitize_user_id(const std::string& user_id);

    /// `<data>/accounts/<folder>/`, where `<folder>` is whatever
    /// `accounts.json` currently has on file for this uid in its `folders`
    /// map (see `AccountIndex::folders`), or `sanitize_user_id(user_id)` if
    /// there's no entry — which is the case for every uid that has never
    /// collided with a leftover folder, and for a not-yet-persisted uid
    /// (e.g. the very first read before login finishes). Does not create
    /// the directory; callers do that explicitly when they're about to
    /// write. Re-reads `accounts.json` on every call — cheap, and keeps this
    /// a plain function of what's on disk right now rather than requiring
    /// every caller to thread a loaded `AccountIndex` through.
    static std::filesystem::path account_dir(const std::string& user_id);

    /// `<data>/accounts/<sanitize(user_id)>/matrix-store`. Pass this to
    /// `Client::set_data_dir` before `begin_oauth` / `restore_session`.
    static std::filesystem::path sdk_store_dir(const std::string& user_id);

    /// Read `<data>/accounts.json`.
    ///   * Absent file         ⇒ recovered from `accounts.json.bak` if that
    ///     parses (the backup is renamed back into place); otherwise an
    ///     empty `AccountIndex`, `corrupt == false`, `present == false`
    ///     (legitimately no accounts).
    ///   * Valid JSON object   ⇒ parsed `AccountIndex`, `present == true`.
    ///   * Empty, truncated, malformed or wrong-shape file, or a file that
    ///     exists but can't be opened or read ⇒ empty `AccountIndex` with
    ///     `corrupt == true`.
    /// Callers MUST check `corrupt`: an empty index with `corrupt == true` means
    /// "the file exists but is unreadable" — NOT "no accounts" — and must not be
    /// treated as a reason to drop every account or to persist an empty set.
    static AccountIndex load_index();

    /// Hold this across a load_index() / change / save_index() sequence: a
    /// sign-in allocates its folder from a worker thread.
    static std::unique_lock<std::recursive_mutex> lock_index();

    /// Atomically write `accounts.json`. Returns false on filesystem error.
    /// If the file currently on disk is corrupt/unparseable, it is first
    /// quarantined to `accounts.json.corrupt` so the recoverable original is
    /// never silently clobbered by the new (possibly empty) index.
    static bool save_index(const AccountIndex& idx);

    /// Read `<data>/accounts/<sanitize(user_id)>/session.json`. Returns
    /// nullopt when the file is missing or empty.
    static std::optional<std::string> load_account(const std::string& user_id);

    /// Atomically write a PersistedSession JSON into the account directory.
    /// Creates the directory tree on demand. Returns false on filesystem
    /// error.
    static bool save_account(const std::string& user_id, const std::string& json);

    /// True while the account's session, and the key to its local store, sit
    /// in a plain file because no secure storage would take them.
    static bool secrets_unprotected(const std::string& user_id);

    /// A session JSON blob plus the key (if any) encrypting its matrix-sdk
    /// SQLite store. `store_key` is empty for a session that predates store
    /// encryption, or was otherwise never given one — Tesseract does not
    /// migrate existing sessions, so an empty key here is a permanent, valid
    /// state, not a TODO.
    struct LoadedAccount
    {
        std::string session_json;
        std::vector<uint8_t> store_key;
    };

    /// Like `load_account`, but also returns the store-encryption key
    /// persisted alongside the session by `save_account_with_key`. A record
    /// written by the plain `save_account` (or one written before this
    /// existed) is recognised as such and returned with an empty
    /// `store_key`, unencrypted, unchanged from today.
    static std::optional<LoadedAccount> load_account_with_key(const std::string& user_id);

    /// load_account_with_key() that says why there is nothing to return.
    /// `Unreadable`: the account has a session, but it can't be read right now
    /// (locked or absent keyring, unreadable file). Callers must not treat that
    /// as `Missing`: wiping or overwriting would destroy the store key.
    struct AccountLookup
    {
        enum class Status
        {
            Found,
            Missing,
            Unreadable,
        };
        Status status = Status::Missing;
        LoadedAccount account; // set only when Found
    };
    static AccountLookup lookup_account_with_key(const std::string& user_id);

    /// What this process last loaded or saved for the account, falling back to
    /// lookup_account_with_key(). Use this for a running account: it needs no
    /// keyring access (which can block behind an unlock prompt) and it is never
    /// older than the store, even when the latest write hasn't landed.
    static AccountLookup current_account_with_key(const std::string& user_id);

    /// A sign-in about to replace an indexed account, so that a failure can put
    /// that account back.
    struct AccountReplacement
    {
        std::filesystem::path dir;   // the new sign-in's folder
        std::string previous_folder; // index override before; empty = default
        AccountLookup previous;
    };
    /// Snapshot the account's current record and allocate_account_dir().
    static AccountReplacement begin_account_replacement(const std::string& user_id);
    /// Remove the new folder and restore the previous folder and session.
    static void abort_account_replacement(const std::string& user_id,
                                          const AccountReplacement& replacement);

    /// Like `save_account`, but also persists `store_key` alongside the
    /// session (pass an empty vector for a session that has none). Wraps
    /// both into one JSON blob stored through the same `save_account` path,
    /// so it's subject to the exact same atomicity/SecretStore-vs-plaintext
    /// fallback behavior.
    static bool save_account_with_key(const std::string& user_id, const std::string& session_json,
                                      const std::vector<uint8_t>& store_key);

    /// Persist an updated session JSON (e.g. after a token refresh) while
    /// preserving whatever store-encryption key is already on file for this
    /// account. Looks up the account's current record and keeps its
    /// store_key unchanged; falls back to a bare `save_account` when the
    /// account has no key (legacy/unencrypted) or no prior record exists
    /// yet. Use this — never a bare `save_account` — for any persistence
    /// path that doesn't itself know the account's store_key, so a refresh
    /// can never silently strip the key from an already-encrypted account.
    static bool save_session_update(const std::string& user_id, const std::string& session_json);

    /// Queue a `save_session_update` on the single background writer that
    /// matrix-sdk's own save callback also uses. Every token-refresh write
    /// goes through this one queue, so they land in arrival order (newest
    /// wins per account) instead of racing a direct write.
    static void queue_session_update(const std::string& user_id, const std::string& session_json);

    /// Register a callback for a queued session write that still failed after
    /// its retries (the next launch may need a sign-in). It runs on the writer
    /// thread, so it must only hand off to the UI thread. An empty function
    /// clears it, and returns only once a call in progress has finished.
    static void set_save_failure_handler(std::function<void(const std::string& user_id)> handler);

    /// Lift the refusal that clear_account() put on queued writes for
    /// `user_id`, after dropping any write still pending or waiting for a retry.
    /// Call on a fresh login, before the account's first save, so
    /// a logged-out-then-logged-in account can persist token refreshes again.
    static void allow_session_updates(const std::string& user_id);

    /// Block until every queued session write has landed. Used where the
    /// caller needs the write on disk before continuing (clean shutdown).
    static void flush_session_updates();

    /// Remove `<data>/accounts/<sanitize(user_id)>/` (session, SDK store,
    /// everything). Idempotent. Drops any queued session write for the
    /// account first (waiting for one already in flight), so it can't
    /// recreate the credentials afterwards. False if a keyring entry may be
    /// left behind because the secure storage couldn't be reached.
    static bool clear_account(const std::string& user_id);

    /// Picks a folder for a brand-new login of `user_id`, persists the
    /// choice into `accounts.json`'s `folders` map, and returns the
    /// resulting path — `<data>/accounts/<sanitize(user_id)>/` when that
    /// name isn't already an existing directory, otherwise
    /// `<sanitize(user_id)>-2`, `-3`, ... until an available (non-existent)
    /// name is found.
    ///
    /// Call this — never plain `account_dir()` — at the point a fresh login
    /// is about to create a new account directory. The default name can
    /// already exist as a leftover from a previous session of the *same*
    /// account: matrix-sdk's crypto store has no reachable close() in the
    /// current SDK version (github.com/matrix-org/matrix-rust-sdk/issues/3270),
    /// so its SQLite files can still hold an open, memory-mapped section
    /// well after logout — which blocks not just deleting that leftover
    /// folder but *renaming* it too (confirmed: a memory-mapped section
    /// blocks renaming any ancestor directory, not just the mapped file
    /// itself), so there is no way to safely clear a spot for the new
    /// folder in place. Picking an unused name instead sidesteps the lock
    /// entirely rather than racing it. The abandoned folder is deleted by
    /// `sweep_orphaned_account_dirs()` on a later, fresh launch — by which
    /// point nothing in the (new) process holds anything on it open.
    static std::filesystem::path allocate_account_dir(const std::string& user_id);

    /// Permanently deletes every directory under `<data>/accounts/` that
    /// isn't the current folder for some uid in `accounts.json` (per
    /// `user_ids` + `folders`, falling back to `sanitize_user_id` for a uid
    /// with no `folders` entry) — the ones `allocate_account_dir()` leaves
    /// behind after picking a fresh name instead of colliding with them.
    /// Call once per launch, before any `Client` is constructed (same
    /// timing constraint as `migrate_legacy_layout()`, and for the same
    /// reason: a fresh process has no live handle on anything from a
    /// previous run, so an orphaned folder is now safe to remove outright,
    /// including whatever previously blocked touching it at all). Never
    /// touches a currently-referenced folder, even if this pass can't
    /// remove some other orphan — best-effort per entry, not all-or-nothing.
    ///
    /// A no-op — deletes nothing — unless `accounts.json` was actually read
    /// (`AccountIndex::present`): a corrupt, unreadable or absent index reads
    /// back as empty, and treating "index empty" as "nothing is in use"
    /// would delete every account folder, including every already-logged-in
    /// one, over a merely-unreadable or lost index file.
    static void sweep_orphaned_account_dirs();

    /// One-shot, idempotent migration to the current `data_dir()` layout.
    /// Handles both the pre-multi-account single-account layout and a
    /// multi-account `accounts/` tree left under `config_dir()` by older builds.
    /// Safe to call on every startup before any `Client` is constructed.
    /// Returns:
    ///   true  — migration was unnecessary, or completed cleanly.
    ///   false — migration was attempted and a filesystem error rolled it
    ///           back to the previous layout (try again next launch).
    /// See the test cases in `test_session_store.cpp` for the full state
    /// machine (clean install / legacy session+store / legacy session only /
    /// already-migrated / corrupt session / store-move failure /
    /// config→data relocation).
    static bool migrate_legacy_layout();
};

} // namespace tesseract
