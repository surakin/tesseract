#include "tesseract/session_store.h"
#include "tesseract/secret_store.h"
#include "tesseract/paths.h"
#include "fs_util.h"
#include "json_util.h"
#include "session_persist_queue.h"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

#if defined(_WIN32)
#include <io.h>
#include <share.h>
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#endif

namespace tesseract
{

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Read a top-level string field out of a JSON object, returning "" on any
// parse error, a non-object root, or a missing/non-string field. Used to pull
// `user_id` out of a legacy session.json during migration.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// Hex encode/decode for the store-encryption key. The key never needs to be
// human-readable or compact — just JSON-safe — so plain hex avoids pulling in
// a base64 dependency for 32 bytes.
// ---------------------------------------------------------------------------

static std::string bytes_to_hex(const std::vector<uint8_t>& bytes)
{
    static const char* digits = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (uint8_t b : bytes)
    {
        out.push_back(digits[b >> 4]);
        out.push_back(digits[b & 0x0f]);
    }
    return out;
}

static std::vector<uint8_t> hex_to_bytes(const std::string& hex)
{
    auto nibble = [](char c) -> int
    {
        if (c >= '0' && c <= '9')
        {
            return c - '0';
        }
        if (c >= 'a' && c <= 'f')
        {
            return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F')
        {
            return c - 'A' + 10;
        }
        return -1;
    };
    std::vector<uint8_t> out;
    if (hex.size() % 2 != 0)
    {
        return out;
    }
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2)
    {
        int hi = nibble(hex[i]);
        int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0)
        {
            return {};
        }
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return out;
}

static std::string extract_string(std::string_view json, std::string_view key)
{
    try
    {
        auto j = nlohmann::json::parse(json);
        if (j.is_object())
        {
            auto it = j.find(std::string(key));
            if (it != j.end() && it->is_string())
            {
                return it->get<std::string>();
            }
        }
    }
    catch (const nlohmann::json::exception&)
    {
        // Not valid JSON: no value to report.
    }
    return {};
}

// Serialises every write to an account's credentials (SecretStore entry +
// session.json). The persist queue's worker, the login-time save and logout's
// clear_account() otherwise run on different threads and share the fixed
// session.json.tmp name used by atomic_write_file().
static std::mutex& credential_write_mutex()
{
    static std::mutex m;
    return m;
}

// Written to session.json after a successful migration to SecretStore.
// load_account() treats this as "data is in SecretStore; return nullopt on miss."
static constexpr std::string_view kMigratedSentinel = "{\"v\":2}";

// ---------------------------------------------------------------------------
// Legacy single-account API
// ---------------------------------------------------------------------------

std::string SessionStore::path()
{
    return (config_dir() / "session.json").string();
}

std::optional<std::string> SessionStore::load()
{
    std::ifstream in(fs::path(path()), std::ios::binary);
    if (!in)
    {
        return std::nullopt;
    }

    std::ostringstream buf;
    buf << in.rdbuf();
    // A read error (truncated read, I/O error) must not be mistaken for a
    // valid-but-short session blob: returning a partial token JSON would
    // surface as a confusing login failure instead of a clean re-login.
    if (in.bad())
    {
        return std::nullopt;
    }
    std::string s = buf.str();
    if (s.empty())
    {
        return std::nullopt;
    }
    return s;
}

bool SessionStore::save(const std::string& json)
{
    return atomic_write_file(fs::path(path()), json);
}

void SessionStore::clear()
{
    std::error_code ec;
    fs::remove(path(), ec);
}

// ---------------------------------------------------------------------------
// Multi-account API
// ---------------------------------------------------------------------------

std::string SessionStore::sanitize_user_id(const std::string& user_id)
{
    std::string out;
    out.reserve(user_id.size());
    for (char c : user_id)
    {
        switch (c)
        {
        // '.' is replaced too: a user_id containing ".." must not be able
        // to produce an account path that escapes the accounts/ directory.
        case '@':
        case ':':
        case '/':
        case '\\':
        case '.':
        case '?':
        case '*':
        case '"':
        case '<':
        case '>':
        case '|':
            out.push_back('_');
            break;
        default:
            out.push_back(c);
            break;
        }
    }
    while (!out.empty() && out.front() == '_')
    {
        out.erase(out.begin());
    }
    return out;
}

fs::path SessionStore::account_dir(const std::string& user_id)
{
    const AccountIndex idx = load_index();
    if (auto it = idx.folders.find(user_id); it != idx.folders.end() && !it->second.empty())
    {
        return data_dir() / "accounts" / it->second;
    }
    return data_dir() / "accounts" / sanitize_user_id(user_id);
}

fs::path SessionStore::sdk_store_dir(const std::string& user_id)
{
    return account_dir(user_id) / "matrix-store";
}

// Parse the on-disk index body with nlohmann. Unlike the previous hand-rolled
// scanner (which returned a silently-empty index on ANY malformation —
// indistinguishable from "no accounts"), this distinguishes three outcomes:
//   * empty body            ⇒ empty index, corrupt = true (serialize_index
//                                                          never writes an
//                                                          empty body, so a
//                                                          zero-byte file is
//                                                          a truncated write)
//   * valid JSON object     ⇒ parsed index, not corrupt
//   * parse error / wrong   ⇒ empty index, corrupt = true
//     shape
// The on-disk format is unchanged: a flat object with `active_user_id`
// (string) + `user_ids` (array of strings).
static SessionStore::AccountIndex parse_index_body(const std::string& body)
{
    SessionStore::AccountIndex idx;
    if (body.empty())
    {
        idx.corrupt = true;
        return idx;
    }

    try
    {
        const auto j = nlohmann::json::parse(body);
        if (!j.is_object())
        {
            idx.corrupt = true;
            return idx;
        }
        if (auto it = j.find("active_user_id"); it != j.end() && it->is_string())
        {
            idx.active_user_id = it->get<std::string>();
        }
        if (auto it = j.find("user_ids"); it != j.end() && it->is_array())
        {
            for (const auto& e : *it)
            {
                if (e.is_string())
                {
                    idx.user_ids.push_back(e.get<std::string>());
                }
            }
        }
        // Absent on any accounts.json written before allocate_account_dir()
        // existed — a uid with no entry here falls back to
        // sanitize_user_id(uid) (see account_dir()), so an old file is still
        // valid with no migration.
        if (auto it = j.find("folders"); it != j.end() && it->is_object())
        {
            for (const auto& [uid, folder] : it->items())
            {
                if (folder.is_string())
                {
                    idx.folders[uid] = folder.get<std::string>();
                }
            }
        }
    }
    catch (const nlohmann::json::exception&)
    {
        // Truncated / malformed JSON. Signal corruption so the caller does NOT
        // mistake a recoverable file for "no accounts" and drop every account.
        idx = SessionStore::AccountIndex{};
        idx.corrupt = true;
    }
    return idx;
}

SessionStore::AccountIndex SessionStore::load_index()
{
    AccountIndex idx;
    fs::path p = data_dir() / "accounts.json";
    std::ifstream in(p, std::ios::binary);
    if (!in)
    {
        std::error_code ec;
        if (fs::exists(p, ec) || ec)
        {
            // Present but unopenable (locked, permissions): not the same as
            // "no accounts".
            idx.corrupt = true;
            return idx;
        }
        // Absent. atomic_write_file()'s replace fallback moves the old file to
        // .bak before installing the new one, so a crash between those two
        // renames leaves only the backup — recover it.
        fs::path bak = p;
        bak += ".bak";
        std::ifstream bin(bak, std::ios::binary);
        if (bin)
        {
            std::ostringstream bbuf;
            bbuf << bin.rdbuf();
            const bool read_ok = !bin.bad();
            bin.close();
            if (read_ok)
            {
                AccountIndex recovered = parse_index_body(bbuf.str());
                if (!recovered.corrupt)
                {
                    std::error_code re;
                    fs::rename(bak, p, re);
                    std::fprintf(stderr, "[tesseract] accounts.json was missing; "
                                         "recovered it from accounts.json.bak.\n");
                    recovered.present = true;
                    return recovered;
                }
            }
        }
        return idx; // file absent ⇒ legitimately no accounts (corrupt == false)
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    if (in.bad())
    {
        // I/O error reading an existing file: treat like corruption so we don't
        // silently drop accounts and clobber the file on the next save.
        idx.corrupt = true;
        return idx;
    }

    idx = parse_index_body(buf.str());
    idx.present = !idx.corrupt;
    if (idx.corrupt)
    {
        std::fprintf(stderr,
                     "[tesseract] accounts.json at %s is corrupt or unparseable; "
                     "refusing to treat as 'no accounts'. It will be quarantined "
                     "to accounts.json.corrupt on the next save rather than "
                     "overwritten.\n",
                     p.string().c_str());
    }
    return idx;
}

static std::string serialize_index(const SessionStore::AccountIndex& idx)
{
    std::string out;
    out.reserve(96 + idx.user_ids.size() * 48 + idx.folders.size() * 64);
    out.append("{\"active_user_id\":\"");
    out.append(json_escape(idx.active_user_id));
    out.append("\",\"user_ids\":[");
    bool first = true;
    for (const auto& uid : idx.user_ids)
    {
        if (!first)
        {
            out.push_back(',');
        }
        first = false;
        out.push_back('"');
        out.append(json_escape(uid));
        out.push_back('"');
    }
    out.append("],\"folders\":{");
    first = true;
    for (const auto& [uid, folder] : idx.folders)
    {
        if (!first)
        {
            out.push_back(',');
        }
        first = false;
        out.push_back('"');
        out.append(json_escape(uid));
        out.append("\":\"");
        out.append(json_escape(folder));
        out.push_back('"');
    }
    out.append("}}");
    return out;
}

bool SessionStore::save_index(const AccountIndex& idx)
{
    const fs::path p = data_dir() / "accounts.json";

    // Invariant: a corrupt (but recoverable) accounts.json must never be
    // silently overwritten — that would make the data loss permanent. If the
    // file currently on disk fails to parse, quarantine it to
    // accounts.json.corrupt before writing the new index, so the original bytes
    // remain recoverable. This is self-contained: it re-reads what's actually
    // on disk rather than trusting a stale in-memory flag, so it protects the
    // invariant regardless of which caller is saving.
    std::error_code ec;
    if (fs::exists(p, ec))
    {
        std::string existing;
        {
            std::ifstream in(p, std::ios::binary);
            if (in)
            {
                std::ostringstream buf;
                buf << in.rdbuf();
                if (!in.bad())
                {
                    existing = buf.str();
                }
            }
        }
        if (parse_index_body(existing).corrupt)
        {
            const fs::path quarantine = data_dir() / "accounts.json.corrupt";
            std::error_code qe;
            // Each corrupt file gets a name of its own. If it can't be moved,
            // abort rather than clobber the recoverable original.
            fs::path target = quarantine;
            for (int n = 2; fs::exists(target, qe); ++n)
            {
                target = quarantine;
                target += "-" + std::to_string(n);
            }
            {
                fs::rename(p, target, qe);
                if (qe)
                {
                    std::fprintf(stderr,
                                 "[tesseract] failed to quarantine corrupt accounts.json "
                                 "(%s); refusing to overwrite recoverable file.\n",
                                 qe.message().c_str());
                    return false;
                }
            }
        }
    }

    return atomic_write_file(p, serialize_index(idx));
}

namespace
{
using LookupStatus = SessionStore::AccountLookup::Status;

struct RawAccount
{
    LookupStatus status = LookupStatus::Missing;
    std::string blob; // set only when Found
};

// What this process last loaded or saved per account. Leaked so the persist
// queue's worker can still use it during exit.
std::mutex& cache_mutex()
{
    static std::mutex m;
    return m;
}

std::map<std::string, SessionStore::LoadedAccount>& account_cache()
{
    static auto* cache = new std::map<std::string, SessionStore::LoadedAccount>();
    return *cache;
}

std::optional<SessionStore::LoadedAccount> cached_account(const std::string& user_id)
{
    std::lock_guard<std::mutex> lk(cache_mutex());
    if (auto it = account_cache().find(user_id); it != account_cache().end())
    {
        return it->second;
    }
    return std::nullopt;
}

void cache_account(const std::string& user_id, SessionStore::LoadedAccount account)
{
    std::lock_guard<std::mutex> lk(cache_mutex());
    account_cache()[user_id] = std::move(account);
}

void forget_cached_account(const std::string& user_id)
{
    std::lock_guard<std::mutex> lk(cache_mutex());
    account_cache().erase(user_id);
}

bool has_matrix_store(const std::string& user_id)
{
    std::error_code ec;
    const fs::path store = SessionStore::sdk_store_dir(user_id);
    return fs::is_directory(store, ec) && !fs::is_empty(store, ec);
}

// `migrate` moves a plaintext session into SecretStore on the way past.
RawAccount read_account(const std::string& user_id, bool migrate)
{
    // Held across the read and the migration, so a concurrent refresh can't be
    // overwritten by the older copy read here.
    std::lock_guard<std::mutex> lk(credential_write_mutex());

    const fs::path p = SessionStore::account_dir(user_id) / "session.json";
    std::string s;
    bool unreadable_file = false;
    {
        // Scoped so the read handle is released before atomic_write below.
        // On Windows the replace-rename in atomic_write fails while another
        // handle in this process still has the target file open, which would
        // silently keep the plaintext in place and break the migration path.
        std::ifstream in(p, std::ios::binary);
        if (in)
        {
            std::ostringstream buf;
            buf << in.rdbuf();
            unreadable_file = in.bad();
            s = buf.str();
        }
        else
        {
            std::error_code ec;
            unreadable_file = fs::exists(p, ec) || ec;
        }
    }

    // 1. A session in the file wins over the keyring: it is only there when the
    //    newest save couldn't reach the keyring, which may still hold an older
    //    entry that couldn't be removed.
    if (!unreadable_file && !s.empty() && s != kMigratedSentinel)
    {
        // Opportunistic migration. Best-effort: if SecretStore is unavailable
        // the plaintext continues to be used as-is.
        if (migrate && SecretStore::save(user_id, s))
        {
            atomic_write_file(p, kMigratedSentinel);
        }
        return {LookupStatus::Found, std::move(s)};
    }

    // 2. SecretStore (Keychain / CredManager / libsecret).
    if (auto sec = SecretStore::load(user_id))
    {
        return {LookupStatus::Found, std::move(*sec)};
    }

    // Nothing to return. The marker, an unreadable file or a store left behind
    // all say the account exists: whatever the backend reported (a dismissed
    // unlock prompt reports no error), it is unreadable rather than missing.
    if (unreadable_file || s == kMigratedSentinel || has_matrix_store(user_id))
    {
        return {LookupStatus::Unreadable, {}};
    }
    return {};
}

// Split a stored blob into the session JSON and the store key, if it has one.
SessionStore::LoadedAccount unwrap_account(const std::string& blob);
} // namespace

std::optional<std::string> SessionStore::load_account(const std::string& user_id)
{
    RawAccount raw = read_account(user_id, true);
    if (raw.status != LookupStatus::Found)
    {
        return std::nullopt;
    }
    return std::move(raw.blob);
}

bool SessionStore::secrets_unprotected(const std::string& user_id)
{
    std::ifstream in(account_dir(user_id) / "session.json", std::ios::binary);
    if (!in)
    {
        return false;
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    const std::string content = buf.str();
    return !content.empty() && content != kMigratedSentinel;
}

bool SessionStore::save_account(const std::string& user_id, const std::string& json)
{
    if (sanitize_user_id(user_id).empty())
    {
        return false;
    }

    // The newest session from here on, whether or not it can be written.
    cache_account(user_id, unwrap_account(json));

    std::lock_guard<std::mutex> lk(credential_write_mutex());
    const fs::path p = account_dir(user_id) / "session.json";
    if (SecretStore::save(user_id, json))
    {
        // A session left in the file would win over the entry just saved, so a
        // marker that can't be written has to take the file with it.
        if (!atomic_write_file(p, kMigratedSentinel))
        {
            std::error_code ec;
            fs::remove(p, ec);
            return !ec;
        }
        return true;
    }

    {
        std::ifstream in(p, std::ios::binary);
        const std::string on_disk((std::istreambuf_iterator<char>(in)),
                                  std::istreambuf_iterator<char>());
        // This account lives in the keyring. If the entry can't even be read,
        // the keyring is out of reach: don't downgrade to plaintext, the caller
        // retries. If it can, the keyring rejected this write (a size limit,
        // say) and the file is the only place left.
        if (on_disk == kMigratedSentinel && !SecretStore::load(user_id))
        {
            std::fprintf(stderr, "[tesseract] OS credential store is unavailable; "
                                 "the session was not saved.\n");
            return false;
        }
    }

    std::fprintf(stderr, "[tesseract] OS credential store rejected the session; "
                         "saving it to disk in plaintext.\n");
    if (!atomic_write_file(p, json))
    {
        return false;
    }
    // Tidy up only: the file now wins over whatever the keyring still holds.
    SecretStore::remove(user_id);
    return true;
}

namespace
{
// Marker field distinguishing a `save_account_with_key` wrapper blob from a
// bare session JSON (written by the plain `save_account`, or by any account
// persisted before store-key support existed). Absence of this field is a
// normal, permanent state — not a migration TODO.
constexpr const char* kStoreKeyWrapperMarker = "tesseract_store_key_wrapper";
} // namespace

namespace
{
SessionStore::LoadedAccount unwrap_account(const std::string& blob)
{
    try
    {
        auto j = nlohmann::json::parse(blob);
        if (j.is_object() && j.value(kStoreKeyWrapperMarker, false))
        {
            // Wrapped: unwrap the nested session JSON value back into a
            // string, and decode the hex-encoded key (empty if absent).
            return {j.at("session").dump(), hex_to_bytes(j.value("store_key_hex", std::string()))};
        }
    }
    catch (const nlohmann::json::exception&)
    {
        // Not (valid) wrapper JSON — fall through and treat the whole blob
        // as a bare, unencrypted session, same as before this existed.
    }
    return {blob, {}};
}

SessionStore::AccountLookup lookup(const std::string& user_id, bool migrate)
{
    const RawAccount raw = read_account(user_id, migrate);
    SessionStore::AccountLookup out;
    out.status = raw.status;
    if (raw.status == LookupStatus::Found)
    {
        out.account = unwrap_account(raw.blob);
        cache_account(user_id, out.account);
    }
    return out;
}
} // namespace

SessionStore::AccountLookup SessionStore::lookup_account_with_key(const std::string& user_id)
{
    return lookup(user_id, true);
}

SessionStore::AccountLookup SessionStore::current_account_with_key(const std::string& user_id)
{
    if (auto cached = cached_account(user_id))
    {
        return {AccountLookup::Status::Found, std::move(*cached)};
    }
    return lookup_account_with_key(user_id);
}

SessionStore::AccountReplacement SessionStore::begin_account_replacement(const std::string& user_id)
{
    AccountReplacement out;
    // Read before allocating: afterwards account_dir() names the new folder.
    out.previous = lookup_account_with_key(user_id);
    const auto index_lock = lock_index();
    const AccountIndex idx = load_index();
    if (auto it = idx.folders.find(user_id); it != idx.folders.end())
    {
        out.previous_folder = it->second;
    }
    out.dir = allocate_account_dir(user_id);
    return out;
}

void SessionStore::abort_account_replacement(const std::string& user_id,
                                             const AccountReplacement& replacement)
{
    std::error_code ec;
    fs::remove_all(replacement.dir, ec);
    const auto index_lock = lock_index();
    AccountIndex idx = load_index();
    if (replacement.previous_folder.empty())
    {
        idx.folders.erase(user_id);
    }
    else
    {
        idx.folders[user_id] = replacement.previous_folder;
    }
    save_index(idx);
    forget_cached_account(user_id);
    // An unreadable previous session is left alone: the keyring may still hold
    // it.
    if (replacement.previous.status == AccountLookup::Status::Found)
    {
        const LoadedAccount& previous = replacement.previous.account;
        save_account_with_key(user_id, previous.session_json, previous.store_key);
    }
    else if (replacement.previous.status == AccountLookup::Status::Missing)
    {
        SecretStore::remove(user_id);
    }
}

std::optional<SessionStore::LoadedAccount>
SessionStore::load_account_with_key(const std::string& user_id)
{
    AccountLookup found = lookup_account_with_key(user_id);
    if (found.status != AccountLookup::Status::Found)
    {
        return std::nullopt;
    }
    return std::move(found.account);
}

bool SessionStore::save_account_with_key(const std::string& user_id,
                                         const std::string& session_json,
                                         const std::vector<uint8_t>& store_key)
{
    if (store_key.empty())
    {
        // No key to persist — keep writing the bare session JSON exactly as
        // save_account always has, so a legacy/never-encrypted account's
        // on-disk shape doesn't change.
        return save_account(user_id, session_json);
    }

    nlohmann::json wrapper;
    wrapper[kStoreKeyWrapperMarker] = true;
    try
    {
        wrapper["session"] = nlohmann::json::parse(session_json);
    }
    catch (const nlohmann::json::exception&)
    {
        return false;
    }
    wrapper["store_key_hex"] = bytes_to_hex(store_key);

    return save_account(user_id, wrapper.dump());
}

bool SessionStore::save_session_update(const std::string& user_id, const std::string& session_json)
{
    // Token-refresh persistence (both the synchronous persist_session FFI
    // path and the async on_session_saved path) doesn't have the account's
    // store_key on hand — only the login-time flow does. Look up whatever
    // is already on file and keep it, so a refresh can never silently strip
    // the wrapper written at login and orphan an already-encrypted store.
    std::vector<uint8_t> key;
    if (auto cached = cached_account(user_id))
    {
        key = std::move(cached->store_key);
    }
    else
    {
        // No migration here: this is the token-refresh path, and every keyring
        // access can raise an unlock prompt.
        const AccountLookup existing = lookup(user_id, false);
        if (existing.status == AccountLookup::Status::Unreadable)
        {
            // Whatever key is on file can't be seen, so writing now could
            // replace the only copy of it. The persist queue retries.
            return false;
        }
        key = existing.account.store_key;
    }
    if (!key.empty())
    {
        return save_account_with_key(user_id, session_json, key);
    }
    return save_account(user_id, session_json);
}

void SessionStore::queue_session_update(const std::string& user_id, const std::string& session_json)
{
    {
        std::lock_guard<std::mutex> lk(cache_mutex());
        if (auto it = account_cache().find(user_id); it != account_cache().end())
        {
            it->second.session_json = session_json;
        }
    }
    session_persist_queue().enqueue(user_id, session_json);
}

void SessionStore::set_save_failure_handler(std::function<void(const std::string&)> handler)
{
    set_session_save_failed_handler(std::move(handler));
}

void SessionStore::flush_session_updates()
{
    session_persist_queue().drain();
}

void SessionStore::allow_session_updates(const std::string& user_id)
{
    // A fresh login supersedes anything still waiting from the last one: an
    // unsaved session kept for a retry would overwrite the new one.
    session_persist_queue().discard(user_id);
    session_persist_queue().revive(user_id);
}

bool SessionStore::clear_account(const std::string& user_id)
{
    // Outside the lock: a write already in flight on the queue's worker
    // takes credential_write_mutex() itself, and discard() waits for it.
    session_persist_queue().discard(user_id);
    std::lock_guard<std::mutex> lk(credential_write_mutex());
    const bool removed = SecretStore::remove(user_id);
    forget_cached_account(user_id);
    // Best-effort: if this fails (matrix-sdk's crypto store can still hold
    // an open, memory-mapped section post-logout — see
    // allocate_account_dir()'s doc comment), the leftover just sits here as
    // an orphan. It's no longer referenced by accounts.json (the caller
    // removes this uid from the index around this call), so
    // sweep_orphaned_account_dirs() picks it up on the next launch.
    std::error_code ec;
    fs::remove_all(account_dir(user_id), ec);
    return removed;
}

std::unique_lock<std::recursive_mutex> SessionStore::lock_index()
{
    static std::recursive_mutex mutex;
    return std::unique_lock<std::recursive_mutex>(mutex);
}

fs::path SessionStore::allocate_account_dir(const std::string& user_id)
{
    const auto lock = lock_index();
    AccountIndex idx = load_index();
    const std::string base = sanitize_user_id(user_id);

    std::string chosen = base;
    for (int suffix = 2; fs::exists(data_dir() / "accounts" / chosen); ++suffix)
    {
        chosen = base + "-" + std::to_string(suffix);
    }

    if (chosen == base)
    {
        // No collision — drop any stale entry so a uid that's back to using
        // its default name doesn't carry a dangling override forward.
        idx.folders.erase(user_id);
    }
    else
    {
        idx.folders[user_id] = chosen;
    }
    save_index(idx);

    return data_dir() / "accounts" / chosen;
}

void SessionStore::sweep_orphaned_account_dirs()
{
    const AccountIndex idx = load_index();
    // A corrupt/unparseable accounts.json comes back as an EMPTY index
    // (see load_index()'s doc comment) — real accounts can still be sitting
    // on disk with no entry here to protect them. Treating that as "nothing
    // is in use" would delete every account folder, logged-in or not. Do
    // nothing until the index is readable again; the corrupt file itself is
    // preserved (quarantined to accounts.json.corrupt) by save_index() the
    // next time anything legitimately saves it.
    if (idx.corrupt)
    {
        return;
    }
    // Same for an absent index: with no file there is no record of which
    // folders are in use, and anything under accounts/ may be a live
    // account whose index was lost. Deleting it would take its local
    // encryption keys with it.
    if (!idx.present)
    {
        return;
    }
    std::unordered_set<std::string> in_use;
    for (const std::string& uid : idx.user_ids)
    {
        if (auto it = idx.folders.find(uid); it != idx.folders.end() && !it->second.empty())
        {
            in_use.insert(it->second);
        }
        else
        {
            in_use.insert(sanitize_user_id(uid));
        }
    }

    const fs::path accounts_root = data_dir() / "accounts";
    std::error_code exists_ec;
    if (!fs::exists(accounts_root, exists_ec))
    {
        return;
    }
    std::error_code iter_ec;
    for (fs::directory_iterator it(accounts_root, iter_ec), end; !iter_ec && it != end;
         it.increment(iter_ec))
    {
        std::error_code is_dir_ec;
        if (!it->is_directory(is_dir_ec) || is_dir_ec)
        {
            continue;
        }
        const std::string name = it->path().filename().string();
        if (in_use.contains(name))
        {
            continue;
        }
        std::error_code rm_ec;
        fs::remove_all(it->path(), rm_ec);
    }
}

// ---------------------------------------------------------------------------
// Legacy → multi-account migration
// ---------------------------------------------------------------------------

/// Where the Rust SDK used to put the matrix-sdk SQLite store before
/// `set_data_dir` existed. Mirrors what `default_data_dir()` in
/// `sdk/src/client.rs` computes today. Used only by `migrate_legacy_layout`.
static fs::path legacy_sdk_store_dir()
{
#if defined(_WIN32)
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata)
    {
        return fs::path(appdata) / "tesseract" / "matrix-store";
    }
    return fs::temp_directory_path() / "tesseract" / "matrix-store";
#elif defined(__APPLE__)
    if (const char* home = std::getenv("HOME"); home && *home)
    {
        return fs::path(home) / "Library" / "Application Support" / "tesseract" / "matrix-store";
    }
    return fs::temp_directory_path() / "tesseract" / "matrix-store";
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg)
    {
        return fs::path(xdg) / "tesseract" / "matrix-store";
    }
    if (const char* home = std::getenv("HOME"); home && *home)
    {
        return fs::path(home) / ".local" / "share" / "tesseract" / "matrix-store";
    }
    return fs::temp_directory_path() / "tesseract" / "matrix-store";
#endif
}

/// `std::filesystem::rename` with a copy+remove fallback for cross-device
/// moves (EXDEV) or filesystems that can't rename a non-empty directory in
/// place. Used by the migration step; falls back to recursive copy when the
/// rename fails for any reason.
static bool move_path(const fs::path& src, const fs::path& dst)
{
    std::error_code ec;
    fs::rename(src, dst, ec);
    if (!ec)
    {
        return true;
    }

    fs::copy(src, dst, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    if (ec)
    {
        std::error_code ec2;
        fs::remove_all(dst, ec2);
        return false;
    }
    fs::remove_all(src, ec);
    // If the source can't be removed, the migration still succeeded — the
    // copy reached the destination. Stale source data is harmless next
    // launch because we look at accounts.json first.
    return true;
}

/// Relocate an already-multi-account layout (`accounts/` tree + `accounts.json`)
/// from `config_dir()` to `data_dir()`. Older builds stored account data under
/// the config directory; this lifts it into the XDG data directory. A no-op when
/// `data_dir() == config_dir()` (Windows/macOS) — callers guard on that.
static bool migrate_config_accounts_to_data()
{
    std::error_code ec;
    const fs::path src_dir = config_dir() / "accounts";
    const fs::path src_index = config_dir() / "accounts.json";
    const fs::path dst_dir = data_dir() / "accounts";
    const fs::path dst_index = data_dir() / "accounts.json";

    fs::create_directories(data_dir(), ec);
    if (ec)
    {
        return false;
    }

    // Move the per-account tree first; accounts.json is the completion sentinel
    // (the data-dir existence check above), so it must land LAST — a crash
    // mid-move leaves the config-side index in place and the move retries
    // cleanly next launch.
    if (fs::exists(src_dir, ec) && !move_path(src_dir, dst_dir))
    {
        return false;
    }

    if (!move_path(src_index, dst_index))
    {
        // Roll the accounts tree back so the next launch retries cleanly.
        if (fs::exists(dst_dir, ec))
        {
            move_path(dst_dir, src_dir);
        }
        return false;
    }
    return true;
}

bool SessionStore::migrate_legacy_layout()
{
    std::error_code ec;

#if !defined(_WIN32)
    // Message stores and the search index live here: no other local user's
    // business. Once per launch also tightens a directory made by older builds.
    fs::create_directories(data_dir(), ec);
    fs::permissions(data_dir(), fs::perms::owner_all, ec);
#endif

    // (0) Already migrated to the data dir? Bail.
    if (fs::exists(data_dir() / "accounts.json", ec))
    {
        return true;
    }

    // (1) Multi-account layout still under config_dir (older build)? Relocate
    //     the whole accounts/ tree + index into data_dir.
    if (data_dir() != config_dir() && fs::exists(config_dir() / "accounts.json", ec))
    {
        return migrate_config_accounts_to_data();
    }

    // The single-account layout predates profiles: its store belongs to the
    // default one, and a new profile must not take it for an orphan.
    if (!profile().empty())
    {
        return true;
    }

    // (2) Fresh install? Nothing to do.
    fs::path legacy_session = config_dir() / "session.json";
    fs::path legacy_store = legacy_sdk_store_dir();
    const bool have_session = fs::exists(legacy_session, ec);
    const bool have_store = fs::exists(legacy_store, ec);
    if (!have_session)
    {
        // An orphan store without a session blob is unusable — the SDK can't
        // restore without the OAuth tokens, so delete it to free disk.
        if (have_store)
        {
            fs::remove_all(legacy_store, ec);
        }
        return true;
    }

    // (3) Read user_id out of session.json. The ifstream is closed before
    // the move/remove below — on Windows an open handle blocks rename().
    std::string blob;
    {
        std::ifstream in(legacy_session, std::ios::binary);
        if (!fs::is_regular_file(legacy_session, ec) || !in)
        {
            return false; // can't be read now: delete nothing, try next launch
        }
        std::ostringstream buf;
        buf << in.rdbuf();
        blob = buf.str();
    }
    const std::string uid = extract_string(blob, "user_id");
    if (uid.empty() || sanitize_user_id(uid).empty())
    {
        // (3a) Corrupt blob: throw away both legacy files and let the user
        // log in fresh on the next launch.
        fs::remove(legacy_session, ec);
        if (have_store)
        {
            fs::remove_all(legacy_store, ec);
        }
        return true;
    }

    // (4) Ensure the destination dir exists.
    fs::path dst = account_dir(uid);
    fs::create_directories(dst, ec);
    if (ec)
    {
        return false;
    }

    // (5) Move session.json into the account dir.
    fs::path dst_session = dst / "session.json";
    if (!move_path(legacy_session, dst_session))
    {
        return false;
    }

    // (6) Move matrix-store/ into the account dir. If this fails, restore
    // the session file so the next launch retries cleanly — never leave the
    // SDK pointed at an empty new store while the legacy data is still on
    // disk.
    if (have_store)
    {
        fs::path dst_store = dst / "matrix-store";
        if (!move_path(legacy_store, dst_store))
        {
            std::error_code rb;
            fs::rename(dst_session, legacy_session, rb);
            if (rb)
            {
                std::fprintf(stderr,
                             "[tesseract] migration rollback failed: session stranded "
                             "at %s (%s)\n",
                             dst_session.string().c_str(), rb.message().c_str());
            }
            // Best-effort cleanup of the now-empty account dir.
            std::error_code rmc;
            fs::remove(dst, rmc);
            return false;
        }
    }

    // (6a) Refresh SecretStore so that load_account() (which checks the
    // credential store first) sees the migrated content and not a stale
    // pre-migration snapshot. Best-effort: if SecretStore is unavailable,
    // load_account() falls back to the plaintext file moved in step (5).
    SecretStore::save(uid, blob);

    // (7) Write accounts.json. If this fails after both moves succeeded the
    // app would loop forever on a half-migrated layout — undo the moves.
    AccountIndex idx;
    idx.active_user_id = uid;
    idx.user_ids = {uid};
    if (!save_index(idx))
    {
        std::error_code rb;
        fs::rename(dst_session, legacy_session, rb);
        if (rb)
        {
            std::fprintf(stderr,
                         "[tesseract] migration rollback failed: session stranded "
                         "at %s (%s)\n",
                         dst_session.string().c_str(), rb.message().c_str());
        }
        std::error_code rb2;
        if (have_store)
        {
            fs::rename(dst / "matrix-store", legacy_store, rb2);
        }
        std::error_code rmc;
        fs::remove(dst, rmc);
        return false;
    }

    return true;
}

} // namespace tesseract
