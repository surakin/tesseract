#include <catch2/catch_test_macros.hpp>
#include "tesseract/paths.h"
#include "tesseract/secret_store.h"
#include "tesseract/session_store.h"

#include <nlohmann/json.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#if defined(_WIN32)
#include <process.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Test fixture: redirect SessionStore (config_dir + legacy SDK store) to a
// private temp directory so tests don't touch the real user config and clean
// up after themselves.
// ---------------------------------------------------------------------------
struct SessionFixture
{
    std::string dir;
#if defined(__APPLE__)
    std::string saved_home;
#endif

    // All user IDs written to the OS keychain by any test in this file. Only
    // [keychain] tests (KeychainFixture) wipe them: those hold ctest's
    // "keychain" RESOURCE_LOCK, while the rest run in parallel and would
    // otherwise delete a locked test's entry halfway through it.
    static void wipe_keychain()
    {
        for (const char* uid : {
                 "@alice:example.org",
                 "@bob:matrix.org",
                 "@carol:example.org",
                 "@dave:example.org",
                 "@erin:example.org",
                 "@stale:x",
             })
        {
            tesseract::SecretStore::remove(uid);
        }
    }

    explicit SessionFixture(bool touches_keychain = false) : touches_keychain_(touches_keychain)
    {
        if (touches_keychain_)
        {
            wipe_keychain();
        }

        // Use the OS PID so every ctest process (ctest -jN spawns one
        // process per test) gets a distinct temp directory even though the
        // in-process counter always starts at 0.
#if defined(_WIN32)
        const auto pid = static_cast<unsigned long>(_getpid());
#else
        const auto pid = static_cast<unsigned long>(::getpid());
#endif
        dir =
            (fs::temp_directory_path() / ("tesseract_unit_tests_" + std::to_string(pid))).string();
        fs::create_directories(dir);
#if defined(_WIN32)
        _putenv_s("APPDATA", dir.c_str());
#elif defined(__APPLE__)
        // macOS config_dir() uses $HOME/Library/Application Support — redirect HOME.
        if (const char* h = std::getenv("HOME"))
        {
            saved_home = h;
        }
        setenv("HOME", dir.c_str(), 1);
#else
        // Account data lives under XDG_DATA_HOME (data_dir()), app config under
        // XDG_CONFIG_HOME (config_dir()). Keep them in *distinct* subdirs so the
        // data/config split is actually exercised. legacy_sdk_store_dir() also
        // consults XDG_DATA_HOME.
        const std::string cfg = (fs::path(dir) / "config").string();
        const std::string data = (fs::path(dir) / "data").string();
        setenv("XDG_CONFIG_HOME", cfg.c_str(), 1);
        setenv("XDG_DATA_HOME", data.c_str(), 1);
#endif
    }

    ~SessionFixture()
    {
        if (touches_keychain_)
        {
            wipe_keychain();
        }

#if defined(_WIN32)
        _putenv_s("APPDATA", "");
#elif defined(__APPLE__)
        if (saved_home.empty())
        {
            unsetenv("HOME");
        }
        else
        {
            setenv("HOME", saved_home.c_str(), 1);
        }
#else
        unsetenv("XDG_CONFIG_HOME");
        unsetenv("XDG_DATA_HOME");
#endif
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    // Where the legacy single-account SDK store used to live. Mirrors the
    // platform branching in session_store.cpp's `legacy_sdk_store_dir()` so
    // the tests stay in lock-step with the production code path.
    fs::path legacy_store_dir() const
    {
#if defined(_WIN32)
        return fs::path(dir) / "tesseract" / "matrix-store";
#elif defined(__APPLE__)
        return fs::path(dir) / "Library" / "Application Support" / "tesseract" / "matrix-store";
#else
        // Mirrors legacy_sdk_store_dir(): $XDG_DATA_HOME/tesseract/matrix-store,
        // where XDG_DATA_HOME is the "data" subdir set in the constructor.
        return fs::path(dir) / "data" / "tesseract" / "matrix-store";
#endif
    }

private:
    bool touches_keychain_;
};

// For [keychain]-tagged tests only (see wipe_keychain()).
struct KeychainFixture : SessionFixture
{
    KeychainFixture() : SessionFixture(true)
    {
    }
};

// ---------------------------------------------------------------------------
// Legacy single-account API tests
// ---------------------------------------------------------------------------

TEST_CASE("path() ends with session.json", "[session_store]")
{
    SessionFixture f;
    auto p = tesseract::SessionStore::path();
    CHECK(p.ends_with("session.json"));
}

TEST_CASE("save + load round-trips content", "[session_store]")
{
    SessionFixture f;
    const std::string json = R"({"client_id":"test","token":"abc"})";

    REQUIRE(tesseract::SessionStore::save(json));
    auto loaded = tesseract::SessionStore::load();
    REQUIRE(loaded.has_value());
    CHECK(*loaded == json);
}

TEST_CASE("load returns nullopt when no file exists", "[session_store]")
{
    SessionFixture f;
    CHECK_FALSE(tesseract::SessionStore::load().has_value());
}

TEST_CASE("save creates parent directories on first write", "[session_store]")
{
    SessionFixture f;
    fs::remove_all(f.dir); // wipe everything under the temp base

    REQUIRE(tesseract::SessionStore::save(R"({"ok":true})"));
    auto loaded = tesseract::SessionStore::load();
    REQUIRE(loaded.has_value());
    CHECK(*loaded == R"({"ok":true})");
}

TEST_CASE("clear removes the session file", "[session_store]")
{
    SessionFixture f;
    REQUIRE(tesseract::SessionStore::save(R"({"x":1})"));
    REQUIRE(tesseract::SessionStore::load().has_value());

    tesseract::SessionStore::clear();
    CHECK_FALSE(tesseract::SessionStore::load().has_value());
}

TEST_CASE("load returns nullopt for an empty file", "[session_store]")
{
    SessionFixture f;
    auto p = tesseract::SessionStore::path();
    fs::create_directories(fs::path(p).parent_path());
    std::ofstream{p}.close(); // create an empty file

    CHECK_FALSE(tesseract::SessionStore::load().has_value());
}

TEST_CASE("save overwrites existing content", "[session_store]")
{
    SessionFixture f;
    REQUIRE(tesseract::SessionStore::save(R"({"v":1})"));
    REQUIRE(tesseract::SessionStore::save(R"({"v":2})"));

    auto loaded = tesseract::SessionStore::load();
    REQUIRE(loaded.has_value());
    CHECK(*loaded == R"({"v":2})");
}

// ---------------------------------------------------------------------------
// Multi-account API tests
// ---------------------------------------------------------------------------

TEST_CASE("sanitize_user_id replaces awkward characters", "[session_store][accounts]")
{
    using S = tesseract::SessionStore;
    // '.' is replaced too so a malicious user_id can't smuggle ".." into
    // the account directory path.
    CHECK(S::sanitize_user_id("@alice:example.org") == "alice_example_org");
    CHECK(S::sanitize_user_id("@bob:matrix.org") == "bob_matrix_org");
    CHECK(S::sanitize_user_id("@../../etc:evil").find("..") == std::string::npos);
    // Leading underscores from the @ are stripped so the dir name doesn't
    // start with one — purely cosmetic, but it keeps `ls` readable.
    CHECK_FALSE(S::sanitize_user_id("@x:y").empty());
    CHECK(S::sanitize_user_id("").empty());
}

TEST_CASE("save_account + load_account round-trip", "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";
    const std::string body = R"({"user_id":"@alice:example.org","token":"x"})";

    REQUIRE(tesseract::SessionStore::save_account(uid, body));
    auto loaded = tesseract::SessionStore::load_account(uid);
    REQUIRE(loaded.has_value());
    CHECK(*loaded == body);

    // sdk_store_dir is a sibling of session.json, inside the account dir.
    auto session_path = tesseract::SessionStore::account_dir(uid) / "session.json";
    auto store_path = tesseract::SessionStore::sdk_store_dir(uid);
    CHECK(fs::exists(session_path));
    CHECK(store_path.parent_path() == session_path.parent_path());
    CHECK(store_path.filename() == "matrix-store");
}

TEST_CASE("save_account_with_key + load_account_with_key round-trip with a key",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";
    const std::string body = R"({"user_id":"@alice:example.org","token":"x"})";
    const std::vector<uint8_t> key(32, 0x42);

    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, body, key));
    auto loaded = tesseract::SessionStore::load_account_with_key(uid);
    REQUIRE(loaded.has_value());
    // session_json round-trips through nlohmann re-serialization, so compare
    // parsed content rather than the raw string.
    CHECK(nlohmann::json::parse(loaded->session_json) == nlohmann::json::parse(body));
    CHECK(loaded->store_key == key);
}

TEST_CASE("save_account_with_key with an empty key behaves exactly like "
          "save_account",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";
    const std::string body = R"({"user_id":"@alice:example.org","token":"x"})";

    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, body, {}));

    // The plain load_account API sees the exact bare JSON, unwrapped — the
    // on-disk shape for a keyless account is unchanged from before store
    // encryption existed.
    auto plain = tesseract::SessionStore::load_account(uid);
    REQUIRE(plain.has_value());
    CHECK(*plain == body);

    auto loaded = tesseract::SessionStore::load_account_with_key(uid);
    REQUIRE(loaded.has_value());
    CHECK(loaded->session_json == body);
    CHECK(loaded->store_key.empty());
}

TEST_CASE("load_account_with_key on a legacy save_account record has an "
          "empty store_key",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";
    const std::string body = R"({"user_id":"@alice:example.org","token":"x"})";

    // Simulates an account persisted before store-key support existed.
    REQUIRE(tesseract::SessionStore::save_account(uid, body));

    auto loaded = tesseract::SessionStore::load_account_with_key(uid);
    REQUIRE(loaded.has_value());
    CHECK(loaded->session_json == body);
    CHECK(loaded->store_key.empty());
}

TEST_CASE("clear_account wipes a persisted store key along with everything "
          "else",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";
    const std::vector<uint8_t> key(32, 0x7a);

    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, R"({"v":1})", key));
    REQUIRE(tesseract::SessionStore::load_account_with_key(uid).has_value());

    tesseract::SessionStore::clear_account(uid);
    CHECK_FALSE(tesseract::SessionStore::load_account_with_key(uid).has_value());
}

TEST_CASE("save_session_update preserves an existing store_key across a "
          "refresh-style write",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";
    const std::vector<uint8_t> key(32, 0x11);

    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, R"({"token":"old"})", key));

    // Simulates a token-refresh persistence call, which only ever has the
    // new session JSON on hand — never the account's store_key.
    REQUIRE(tesseract::SessionStore::save_session_update(uid, R"({"token":"refreshed"})"));

    auto loaded = tesseract::SessionStore::load_account_with_key(uid);
    REQUIRE(loaded.has_value());
    CHECK(nlohmann::json::parse(loaded->session_json) ==
          nlohmann::json::parse(R"({"token":"refreshed"})"));
    CHECK(loaded->store_key == key);
}

TEST_CASE("save_session_update on a legacy (no-key) account behaves like a "
          "bare save_account",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";

    REQUIRE(tesseract::SessionStore::save_account(uid, R"({"token":"old"})"));
    REQUIRE(tesseract::SessionStore::save_session_update(uid, R"({"token":"refreshed"})"));

    // Unchanged on-disk shape: the plain load_account API still sees a bare,
    // unwrapped JSON — a legacy account never gains a store_key wrapper it
    // never had.
    auto plain = tesseract::SessionStore::load_account(uid);
    REQUIRE(plain.has_value());
    CHECK(*plain == R"({"token":"refreshed"})");

    auto loaded = tesseract::SessionStore::load_account_with_key(uid);
    REQUIRE(loaded.has_value());
    CHECK(loaded->store_key.empty());
}

TEST_CASE("save_session_update falls back to a plain save when no prior "
          "record exists",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";

    REQUIRE_FALSE(tesseract::SessionStore::load_account_with_key(uid).has_value());
    REQUIRE(tesseract::SessionStore::save_session_update(uid, R"({"v":1})"));

    auto loaded = tesseract::SessionStore::load_account_with_key(uid);
    REQUIRE(loaded.has_value());
    CHECK(loaded->session_json == R"({"v":1})");
    CHECK(loaded->store_key.empty());
}

TEST_CASE("clear_account removes the entire account directory",
          "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    const std::string uid = "@alice:example.org";

    REQUIRE(tesseract::SessionStore::save_account(uid, R"({"v":1})"));
    fs::create_directories(tesseract::SessionStore::sdk_store_dir(uid));
    std::ofstream{tesseract::SessionStore::sdk_store_dir(uid) / "db.sqlite"} << "x";

    tesseract::SessionStore::clear_account(uid);
    CHECK_FALSE(fs::exists(tesseract::SessionStore::account_dir(uid)));
}

namespace
{
// session.json written by hand, bypassing SessionStore and the keyring.
void write_session_file(const std::string& uid, const std::string& body)
{
    fs::create_directories(tesseract::SessionStore::account_dir(uid));
    std::ofstream(tesseract::SessionStore::account_dir(uid) / "session.json", std::ios::binary)
        << body;
}
} // namespace

TEST_CASE("a migrated account with no keyring entry is unreadable, not missing",
          "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    const std::string uid = "@dave:example.org";
    write_session_file(uid, R"({"v":2})");

    CHECK(tesseract::SessionStore::lookup_account_with_key(uid).status ==
          tesseract::SessionStore::AccountLookup::Status::Unreadable);
    CHECK_FALSE(tesseract::SessionStore::load_account(uid).has_value());
}

TEST_CASE("an account with no session file is missing", "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    CHECK(tesseract::SessionStore::lookup_account_with_key("@dave:example.org").status ==
          tesseract::SessionStore::AccountLookup::Status::Missing);
}

TEST_CASE("a plaintext session is found", "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    const std::string uid = "@dave:example.org";
    write_session_file(uid, R"({"access_token":"t"})");

    const auto found = tesseract::SessionStore::lookup_account_with_key(uid);
    REQUIRE(found.status == tesseract::SessionStore::AccountLookup::Status::Found);
    CHECK(found.account.session_json == R"({"access_token":"t"})");
    CHECK(found.account.store_key.empty());
}

// The [no-keyring] tests run with the Secret Service unreachable (see
// tests/CMakeLists.txt), so SecretStore fails for real. Anywhere the keyring
// still answers, they skip.
#define SKIP_IF_KEYRING_REACHABLE(uid)                                                             \
    if (tesseract::SecretStore::save(uid, "{}"))                                                   \
    {                                                                                              \
        tesseract::SecretStore::remove(uid);                                                       \
        SKIP("keyring reachable");                                                                 \
    }

namespace
{
std::string read_session_file(const std::string& uid)
{
    std::ifstream in(tesseract::SessionStore::account_dir(uid) / "session.json", std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}
} // namespace

TEST_CASE("a refresh with an unreadable keyring writes nothing", "[session_store][no-keyring]")
{
    SessionFixture f;
    const std::string uid = "@nokeyring:example.org";
    SKIP_IF_KEYRING_REACHABLE(uid);
    write_session_file(uid, R"({"v":2})");

    CHECK_FALSE(tesseract::SessionStore::save_session_update(uid, R"({"t":2})"));
    CHECK(read_session_file(uid) == R"({"v":2})");
}

TEST_CASE("a save does not write a migrated account in plaintext", "[session_store][no-keyring]")
{
    SessionFixture f;
    const std::string uid = "@nokeyring:example.org";
    SKIP_IF_KEYRING_REACHABLE(uid);
    write_session_file(uid, R"({"v":2})");

    CHECK_FALSE(tesseract::SessionStore::save_account(uid, R"({"t":2})"));
    CHECK(read_session_file(uid) == R"({"v":2})");
}

TEST_CASE("a never-migrated account still saves without a keyring", "[session_store][no-keyring]")
{
    SessionFixture f;
    const std::string uid = "@nokeyring:example.org";
    SKIP_IF_KEYRING_REACHABLE(uid);
    write_session_file(uid, R"({"t":1})");

    CHECK(tesseract::SessionStore::save_session_update(uid, R"({"t":2})"));
    CHECK(read_session_file(uid) == R"({"t":2})");
}

using Lookup = tesseract::SessionStore::AccountLookup::Status;

TEST_CASE("a plaintext session wins over a stale keyring entry",
          "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    const std::string uid = "@dave:example.org";
    // Written while the keyring was locked: newer than the entry it couldn't remove.
    if (!tesseract::SecretStore::save(uid, R"({"t":"stale"})"))
    {
        SKIP("no keyring");
    }
    write_session_file(uid, R"({"t":"newer"})");

    const auto found = tesseract::SessionStore::lookup_account_with_key(uid);
    REQUIRE(found.status == Lookup::Found);
    CHECK(found.account.session_json == R"({"t":"newer"})");
    CHECK(tesseract::SecretStore::load(uid) == R"({"t":"newer"})");
    CHECK(read_session_file(uid) == R"({"v":2})");
}

TEST_CASE("no session file beside an existing matrix store is unreadable",
          "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    const std::string uid = "@dave:example.org";
    fs::create_directories(tesseract::SessionStore::sdk_store_dir(uid));
    std::ofstream{tesseract::SessionStore::sdk_store_dir(uid) / "db.sqlite"} << "x";

    CHECK(tesseract::SessionStore::lookup_account_with_key(uid).status == Lookup::Unreadable);
}

TEST_CASE("a refresh restores a deleted keyring entry with its store key",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@dave:example.org";
    const std::vector<uint8_t> key(32, 0x33);
    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, R"({"t":1})", key));
    tesseract::SecretStore::remove(uid);

    const auto cached = tesseract::SessionStore::current_account_with_key(uid);
    REQUIRE(cached.status == Lookup::Found);
    CHECK(cached.account.store_key == key);

    REQUIRE(tesseract::SessionStore::save_session_update(uid, R"({"t":2})"));
    const auto after = tesseract::SessionStore::lookup_account_with_key(uid);
    REQUIRE(after.status == Lookup::Found);
    CHECK(after.account.store_key == key);
}

TEST_CASE("clear_account forgets the cached session", "[session_store][accounts][keychain]")
{
    KeychainFixture f;
    const std::string uid = "@dave:example.org";
    REQUIRE(tesseract::SessionStore::save_account(uid, R"({"t":1})"));
    tesseract::SessionStore::clear_account(uid);

    CHECK(tesseract::SessionStore::current_account_with_key(uid).status == Lookup::Missing);
}

TEST_CASE("an aborted sign-in leaves the previous account as it was",
          "[session_store][accounts][keychain][store_key]")
{
    KeychainFixture f;
    const std::string uid = "@dave:example.org";
    const std::vector<uint8_t> old_key(32, 0x01);
    const std::vector<uint8_t> new_key(32, 0x02);
    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, R"({"t":"old"})", old_key));
    const auto old_dir = tesseract::SessionStore::account_dir(uid);
    fs::create_directories(tesseract::SessionStore::sdk_store_dir(uid));

    const auto replacement = tesseract::SessionStore::begin_account_replacement(uid);
    CHECK(replacement.dir != old_dir);
    fs::create_directories(replacement.dir);
    REQUIRE(tesseract::SessionStore::save_account_with_key(uid, R"({"t":"new"})", new_key));

    tesseract::SessionStore::abort_account_replacement(uid, replacement);

    CHECK(tesseract::SessionStore::account_dir(uid) == old_dir);
    CHECK_FALSE(fs::exists(replacement.dir));
    const auto found = tesseract::SessionStore::lookup_account_with_key(uid);
    REQUIRE(found.status == Lookup::Found);
    CHECK(found.account.session_json == R"({"t":"old"})");
    CHECK(found.account.store_key == old_key);
}

TEST_CASE("a refused save is still the current session in memory", "[session_store][no-keyring]")
{
    SessionFixture f;
    const std::string uid = "@nokeyring:example.org";
    SKIP_IF_KEYRING_REACHABLE(uid);
    write_session_file(uid, R"({"v":2})");

    CHECK_FALSE(tesseract::SessionStore::save_account(uid, R"({"t":2})"));
    const auto current = tesseract::SessionStore::current_account_with_key(uid);
    REQUIRE(current.status == tesseract::SessionStore::AccountLookup::Status::Found);
    CHECK(current.account.session_json == R"({"t":2})");
}

TEST_CASE("a new sign-in drops an unsaved session from the old one", "[session_store][no-keyring]")
{
    SessionFixture f;
    const std::string uid = "@nokeyring:example.org";
    SKIP_IF_KEYRING_REACHABLE(uid);
    write_session_file(uid, R"({"v":2})");
    tesseract::SessionStore::queue_session_update(uid, R"({"t":"old"})");
    tesseract::SessionStore::flush_session_updates(); // fails; kept for a retry

    // What a fresh login does before its first save.
    tesseract::SessionStore::allow_session_updates(uid);
    write_session_file(uid, R"({"t":"new"})");
    tesseract::SessionStore::flush_session_updates();

    CHECK(read_session_file(uid) == R"({"t":"new"})");
}

TEST_CASE("save_index + load_index round-trip", "[session_store][accounts]")
{
    SessionFixture f;
    tesseract::SessionStore::AccountIndex idx;
    idx.active_user_id = "@bob:matrix.org";
    idx.user_ids = {"@alice:example.org", "@bob:matrix.org"};

    REQUIRE(tesseract::SessionStore::save_index(idx));
    auto loaded = tesseract::SessionStore::load_index();
    CHECK(loaded.active_user_id == idx.active_user_id);
    CHECK(loaded.user_ids == idx.user_ids);
}

TEST_CASE("load_index returns empty index when missing", "[session_store][accounts]")
{
    SessionFixture f;
    auto loaded = tesseract::SessionStore::load_index();
    CHECK(loaded.active_user_id.empty());
    CHECK(loaded.user_ids.empty());
    // A genuinely absent file is NOT corruption — distinguishing the two is
    // the whole point: an empty-because-missing index is fine, an
    // empty-because-truncated index would silently drop every account.
    CHECK_FALSE(loaded.corrupt);
}

TEST_CASE("load_index round-trips a valid index without flagging corruption",
          "[session_store][accounts]")
{
    SessionFixture f;
    tesseract::SessionStore::AccountIndex idx;
    idx.active_user_id = "@bob:matrix.org";
    idx.user_ids = {"@alice:example.org", "@bob:matrix.org"};
    REQUIRE(tesseract::SessionStore::save_index(idx));

    auto loaded = tesseract::SessionStore::load_index();
    CHECK_FALSE(loaded.corrupt);
    CHECK(loaded.active_user_id == "@bob:matrix.org");
    REQUIRE(loaded.user_ids.size() == 2);
    CHECK(loaded.user_ids[0] == "@alice:example.org");
    CHECK(loaded.user_ids[1] == "@bob:matrix.org");
}

TEST_CASE("load_index flags a corrupt accounts.json instead of silently "
          "returning an empty index",
          "[session_store][accounts]")
{
    SessionFixture f;

    // A truncated index: valid prefix, no closing bracket/brace. The old
    // hand-rolled scanner returned a perfectly empty AccountIndex here —
    // indistinguishable from "no accounts" — so every account would silently
    // be dropped and forced to re-login.
    const fs::path p = tesseract::data_dir() / "accounts.json";
    fs::create_directories(p.parent_path());
    {
        std::ofstream(p, std::ios::binary) << R"({"user_ids": ["@a:b.com")";
    }

    auto loaded = tesseract::SessionStore::load_index();
    CHECK(loaded.corrupt);
}

TEST_CASE("save_index does not clobber a corrupt accounts.json on the same run",
          "[session_store][accounts]")
{
    SessionFixture f;

    // Plant a corrupt index on disk.
    const fs::path p = tesseract::data_dir() / "accounts.json";
    fs::create_directories(p.parent_path());
    const std::string corrupt_body = R"({"user_ids": ["@a:b.com")";
    {
        std::ofstream(p, std::ios::binary) << corrupt_body;
    }

    // The startup restore loop observes corruption...
    auto loaded = tesseract::SessionStore::load_index();
    REQUIRE(loaded.corrupt);

    // ...and a subsequent save (e.g. of the now-empty in-memory account set)
    // must NOT silently overwrite the recoverable corrupt file with the empty
    // set. The corrupt bytes must remain recoverable on disk.
    tesseract::SessionStore::AccountIndex empty;
    tesseract::SessionStore::save_index(empty);

    // The original corrupt file is preserved (moved aside, not destroyed):
    // either accounts.json still holds the corrupt bytes, or they were quarantined.
    bool recoverable = false;
    {
        std::ifstream in(p, std::ios::binary);
        if (in)
        {
            std::string body((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
            if (body == corrupt_body)
            {
                recoverable = true;
            }
        }
    }
    const fs::path quarantine = tesseract::data_dir() / "accounts.json.corrupt";
    if (fs::exists(quarantine))
    {
        std::ifstream in(quarantine, std::ios::binary);
        std::string body((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (body == corrupt_body)
        {
            recoverable = true;
        }
    }
    CHECK(recoverable);
}

// ---------------------------------------------------------------------------
// sweep_orphaned_account_dirs: never deletes without a readable index
// ---------------------------------------------------------------------------

namespace
{
// Plants <data>/accounts/<folder>/matrix-store/marker and returns the marker.
fs::path plant_account_folder(const std::string& folder)
{
    const fs::path marker = tesseract::data_dir() / "accounts" / folder / "matrix-store" / "marker";
    fs::create_directories(marker.parent_path());
    std::ofstream(marker, std::ios::binary) << "keys";
    return marker;
}
} // namespace

TEST_CASE("an empty accounts.json is corrupt and the sweep keeps every folder",
          "[session_store][accounts]")
{
    SessionFixture f;
    tesseract::SessionStore::AccountIndex idx;
    idx.user_ids = {"@alice:example.org"};
    REQUIRE(tesseract::SessionStore::save_index(idx));
    const fs::path marker =
        plant_account_folder(tesseract::SessionStore::sanitize_user_id("@alice:example.org"));

    // Truncate the index to zero bytes.
    {
        std::ofstream(tesseract::data_dir() / "accounts.json", std::ios::binary | std::ios::trunc);
    }

    CHECK(tesseract::SessionStore::load_index().corrupt);
    tesseract::SessionStore::sweep_orphaned_account_dirs();
    CHECK(fs::exists(marker));
}

TEST_CASE("a missing accounts.json leaves existing account folders alone",
          "[session_store][accounts]")
{
    SessionFixture f;
    const fs::path marker = plant_account_folder("_alice_example.org");
    REQUIRE_FALSE(fs::exists(tesseract::data_dir() / "accounts.json"));

    tesseract::SessionStore::sweep_orphaned_account_dirs();
    CHECK(fs::exists(marker));
}

TEST_CASE("load_index recovers accounts.json from its .bak and the sweep keeps it",
          "[session_store][accounts]")
{
    SessionFixture f;
    tesseract::SessionStore::AccountIndex idx;
    idx.active_user_id = "@alice:example.org";
    idx.user_ids = {"@alice:example.org"};
    REQUIRE(tesseract::SessionStore::save_index(idx));
    const fs::path marker =
        plant_account_folder(tesseract::SessionStore::sanitize_user_id("@alice:example.org"));

    // Crash inside atomic_write's replace fallback: the old index was moved
    // to .bak and the new one never got renamed into place.
    const fs::path p = tesseract::data_dir() / "accounts.json";
    fs::path bak = p;
    bak += ".bak";
    fs::rename(p, bak);

    auto loaded = tesseract::SessionStore::load_index();
    CHECK_FALSE(loaded.corrupt);
    CHECK(loaded.present);
    REQUIRE(loaded.user_ids.size() == 1);
    CHECK(loaded.user_ids[0] == "@alice:example.org");
    CHECK(fs::exists(p));

    tesseract::SessionStore::sweep_orphaned_account_dirs();
    CHECK(fs::exists(marker));
}

TEST_CASE("the sweep still removes an orphan when the index is valid", "[session_store][accounts]")
{
    SessionFixture f;
    tesseract::SessionStore::AccountIndex idx;
    idx.user_ids = {"@alice:example.org"};
    REQUIRE(tesseract::SessionStore::save_index(idx));
    const fs::path kept =
        plant_account_folder(tesseract::SessionStore::sanitize_user_id("@alice:example.org"));
    const fs::path orphan = plant_account_folder("leftover-2");

    tesseract::SessionStore::sweep_orphaned_account_dirs();
    CHECK(fs::exists(kept));
    CHECK_FALSE(fs::exists(orphan.parent_path().parent_path()));
}

// ---------------------------------------------------------------------------
// migrate_legacy_layout: every branch from the plan's state machine
// ---------------------------------------------------------------------------

TEST_CASE("migrate_legacy_layout is a no-op on a fresh install",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;
    CHECK(tesseract::SessionStore::migrate_legacy_layout());
    auto idx = tesseract::SessionStore::load_index();
    CHECK(idx.active_user_id.empty());
    CHECK(idx.user_ids.empty());
}

TEST_CASE("migrate_legacy_layout moves session.json and matrix-store into the "
          "account directory",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;

    // Plant a legacy session.json containing a user_id.
    const std::string legacy_body =
        R"({"client_id":"abc","user_id":"@alice:example.org","token":"x"})";
    REQUIRE(tesseract::SessionStore::save(legacy_body));

    // Plant a legacy SDK store with one file inside to confirm it survives
    // the move bit-for-bit.
    auto legacy_store = f.legacy_store_dir();
    fs::create_directories(legacy_store);
    {
        std::ofstream out(legacy_store / "matrix.sqlite", std::ios::binary);
        out << "sentinel-bytes";
    }

    REQUIRE(tesseract::SessionStore::migrate_legacy_layout());

    // Legacy paths are gone.
    CHECK_FALSE(fs::exists(tesseract::SessionStore::path()));
    CHECK_FALSE(fs::exists(legacy_store));

    // New paths exist with the expected content.
    const std::string uid = "@alice:example.org";
    auto migrated = tesseract::SessionStore::load_account(uid);
    REQUIRE(migrated.has_value());
    CHECK(*migrated == legacy_body);
    CHECK(fs::exists(tesseract::SessionStore::sdk_store_dir(uid) / "matrix.sqlite"));

    // Index points at the migrated account.
    auto idx = tesseract::SessionStore::load_index();
    CHECK(idx.active_user_id == uid);
    REQUIRE(idx.user_ids.size() == 1);
    CHECK(idx.user_ids[0] == uid);
}

TEST_CASE("migrate_legacy_layout handles session-only legacy installs",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;

    const std::string legacy_body =
        R"({"client_id":"abc","user_id":"@bob:matrix.org","token":"y"})";
    REQUIRE(tesseract::SessionStore::save(legacy_body));
    // Deliberately do not create the legacy matrix-store/ directory.

    REQUIRE(tesseract::SessionStore::migrate_legacy_layout());

    CHECK_FALSE(fs::exists(tesseract::SessionStore::path()));
    CHECK_FALSE(fs::exists(f.legacy_store_dir()));

    const std::string uid = "@bob:matrix.org";
    auto migrated = tesseract::SessionStore::load_account(uid);
    REQUIRE(migrated.has_value());
    CHECK(*migrated == legacy_body);

    auto idx = tesseract::SessionStore::load_index();
    CHECK(idx.active_user_id == uid);
}

TEST_CASE("migrate_legacy_layout deletes corrupt legacy files",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;
    // No "user_id" key → unparseable for our purposes.
    REQUIRE(tesseract::SessionStore::save(R"({"definitely":"not-a-session"})"));
    auto legacy_store = f.legacy_store_dir();
    fs::create_directories(legacy_store);
    std::ofstream{legacy_store / "stale.dat"} << "x";

    REQUIRE(tesseract::SessionStore::migrate_legacy_layout());

    // Corrupt blob + its store are removed; no index is written so the next
    // launch ends up at the initial LoginView.
    CHECK_FALSE(fs::exists(tesseract::SessionStore::path()));
    CHECK_FALSE(fs::exists(legacy_store));
    CHECK(tesseract::SessionStore::load_index().active_user_id.empty());
}

TEST_CASE("migrate_legacy_layout deletes an orphan store when no session is present",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;
    auto legacy_store = f.legacy_store_dir();
    fs::create_directories(legacy_store);
    std::ofstream{legacy_store / "stale.dat"} << "x";

    REQUIRE(tesseract::SessionStore::migrate_legacy_layout());
    CHECK_FALSE(fs::exists(legacy_store));
    CHECK(tesseract::SessionStore::load_index().active_user_id.empty());
}

TEST_CASE("migrate_legacy_layout is a no-op when accounts.json already exists",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;

    tesseract::SessionStore::AccountIndex idx;
    idx.active_user_id = "@carol:example.org";
    idx.user_ids = {"@carol:example.org"};
    REQUIRE(tesseract::SessionStore::save_index(idx));

    // Plant a stale legacy session that should NOT be touched on a second
    // launch (cleanup of those is deferred to a follow-up pass).
    REQUIRE(tesseract::SessionStore::save(R"({"user_id":"@stale:x"})"));

    REQUIRE(tesseract::SessionStore::migrate_legacy_layout());

    auto loaded = tesseract::SessionStore::load_index();
    CHECK(loaded.active_user_id == "@carol:example.org");
    REQUIRE(loaded.user_ids.size() == 1);
    CHECK(loaded.user_ids[0] == "@carol:example.org");

    // The legacy session.json is still on disk (we don't silently delete it
    // on a normal startup).
    CHECK(fs::exists(tesseract::SessionStore::path()));
}

TEST_CASE("migrate_legacy_layout relocates a config-dir accounts tree into the "
          "data dir",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;
    if (tesseract::data_dir() == tesseract::config_dir())
    {
        SUCCEED("config and data dirs coincide on this platform; the "
                "config→data relocation is a no-op");
        return;
    }

    const std::string uid = "@dave:example.org";
    const std::string body = R"({"user_id":"@dave:example.org","token":"z"})";

    // Plant a multi-account layout under config_dir() — where builds that
    // predate the data/config split used to store it.
    const fs::path cfg_accounts = tesseract::config_dir() / "accounts";
    const fs::path cfg_acct = cfg_accounts / tesseract::SessionStore::sanitize_user_id(uid);
    fs::create_directories(cfg_acct / "matrix-store");
    {
        std::ofstream(cfg_acct / "session.json", std::ios::binary) << body;
    }
    {
        std::ofstream(cfg_acct / "matrix-store" / "matrix.sqlite", std::ios::binary)
            << "sentinel-bytes";
    }
    {
        std::ofstream(tesseract::config_dir() / "accounts.json", std::ios::binary)
            << R"({"active_user_id":"@dave:example.org",)"
               R"("user_ids":["@dave:example.org"]})";
    }

    REQUIRE(tesseract::SessionStore::migrate_legacy_layout());

    // The config-dir copies are gone.
    CHECK_FALSE(fs::exists(cfg_accounts));
    CHECK_FALSE(fs::exists(tesseract::config_dir() / "accounts.json"));

    // The data-dir layout is populated bit-for-bit.
    auto migrated = tesseract::SessionStore::load_account(uid);
    REQUIRE(migrated.has_value());
    CHECK(*migrated == body);
    CHECK(fs::exists(tesseract::SessionStore::sdk_store_dir(uid) / "matrix.sqlite"));

    auto idx = tesseract::SessionStore::load_index();
    CHECK(idx.active_user_id == uid);
    REQUIRE(idx.user_ids.size() == 1);
    CHECK(idx.user_ids[0] == uid);
}

TEST_CASE("migrate_legacy_layout is a no-op when the data dir is already "
          "populated, leaving a stale config tree untouched",
          "[session_store][migration][keychain]")
{
    KeychainFixture f;
    if (tesseract::data_dir() == tesseract::config_dir())
    {
        SUCCEED("config and data dirs coincide on this platform");
        return;
    }

    // Canonical data-dir index already present.
    tesseract::SessionStore::AccountIndex idx;
    idx.active_user_id = "@erin:example.org";
    idx.user_ids = {"@erin:example.org"};
    REQUIRE(tesseract::SessionStore::save_index(idx));

    // A stale config-dir accounts.json from a half-finished older migration.
    fs::create_directories(tesseract::config_dir());
    {
        std::ofstream(tesseract::config_dir() / "accounts.json", std::ios::binary)
            << R"({"active_user_id":"@stale:x","user_ids":["@stale:x"]})";
    }

    REQUIRE(tesseract::SessionStore::migrate_legacy_layout());

    // The data-dir index wins and is unchanged; the stale config copy is left
    // alone (step 0 short-circuits before the config→data relocation).
    auto loaded = tesseract::SessionStore::load_index();
    CHECK(loaded.active_user_id == "@erin:example.org");
    REQUIRE(loaded.user_ids.size() == 1);
    CHECK(loaded.user_ids[0] == "@erin:example.org");
    CHECK(fs::exists(tesseract::config_dir() / "accounts.json"));
}

#if !defined(_WIN32)
TEST_CASE("SessionStore::save: stale tmp file's loose permissions don't carry over")
{
    const fs::path p = tesseract::SessionStore::path();
    fs::create_directories(p.parent_path());
    const fs::path tmp = p.string() + ".tmp";
    {
        std::ofstream(tmp) << "stale";
    }
    fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read |
                             fs::perms::others_read);

    REQUIRE(tesseract::SessionStore::save("{\"k\":1}"));

    struct stat st{};
    REQUIRE(::stat(p.c_str(), &st) == 0);
    CHECK((st.st_mode & 0777) == 0600);
}
#endif

TEST_CASE("save_index keeps a second corrupt accounts.json too", "[session_store][accounts]")
{
    SessionFixture f;
    const fs::path p = tesseract::data_dir() / "accounts.json";
    fs::create_directories(p.parent_path());
    const std::string older = "{older";
    const std::string newer = "{newer";
    std::ofstream(p.string() + ".corrupt", std::ios::binary) << older;
    std::ofstream(p, std::ios::binary) << newer;

    tesseract::SessionStore::save_index({});

    int kept = 0;
    for (const auto& e : fs::directory_iterator(p.parent_path()))
    {
        std::ifstream in(e.path(), std::ios::binary);
        std::ostringstream body;
        body << in.rdbuf();
        kept += body.str() == older || body.str() == newer;
    }
    CHECK(kept == 2);
}

TEST_CASE("migrate_legacy_layout deletes nothing when the session cannot be read",
          "[session_store][migration]")
{
    SessionFixture f;
    fs::create_directories(tesseract::config_dir() / "session.json"); // unreadable
    fs::create_directories(f.legacy_store_dir());

    tesseract::SessionStore::migrate_legacy_layout();

    CHECK(fs::exists(f.legacy_store_dir()));
    CHECK(fs::exists(tesseract::config_dir() / "session.json"));
}

TEST_CASE("migrate_legacy_layout leaves the old install alone in a named profile",
          "[session_store][migration]")
{
    SessionFixture f;
    fs::create_directories(f.legacy_store_dir());
    tesseract::set_profile("work");
    tesseract::SessionStore::migrate_legacy_layout();
    tesseract::set_profile("");

    CHECK(fs::exists(f.legacy_store_dir()));
}
