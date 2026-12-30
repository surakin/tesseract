//! OAuth 2.0 / Matrix Authentication Service login flow.
//!
//! Two redirect modes (`RedirectMode`), both from RFC 8252:
//!
//!  * `Loopback`: `begin()` stands up an HTTP listener on 127.0.0.1:<random_port>
//!    via matrix-sdk's `LocalServerBuilder`; the browser's GET to it is the
//!    callback.
//!  * `External`: no listener. The redirect is the private-use URI
//!    `EXTERNAL_REDIRECT_URI` and the app hands the callback URL back through
//!    `deliver_callback()` (e.g. from a system web-auth session).
//!
//! The flow:
//!
//!  1. `begin()` discovers the homeserver, builds the client metadata and asks
//!     the SDK for an authorisation URL with the mode's redirect URI.
//!  2. The C++ side opens the URL in a browser or web-auth session.
//!  3. `await_slice()` awaits the callback, in short slices (see
//!     `ClientFfi::oauth_await_slice`), and hands it to `OAuth::finish_login`,
//!     which performs the token exchange and persists the session inside the
//!     SDK's sqlite store.
//!  4. `cancel()` ends the wait so a stalled flow can be aborted.

use anyhow::{anyhow, Context as _};
use matrix_sdk::{
    authentication::oauth::{
        registration::{ApplicationType, ClientMetadata, Localized, OAuthGrantType},
        ClientRegistrationData,
    },
    config::RequestConfig,
    cross_process_lock::CrossProcessLockConfig,
    encryption::{BackupDownloadStrategy, EncryptionSettings},
    media::MediaRetentionPolicy,
    utils::{
        local_server::{
            LocalServerBuilder, LocalServerIpAddress, LocalServerRedirectHandle,
            LocalServerResponse, LocalServerShutdownHandle,
        },
        UrlOrQuery,
    },
    Client, SqliteStoreConfig, ThreadingSupport,
};
use rand::RngCore;
use url::Url;

const HTML_SUCCESS: &str = "<!doctype html><html><head><meta charset='utf-8'>\
<title>Tesseract – signed in</title></head><body style='font-family:sans-serif;\
text-align:center;padding:4em'><h1>You're signed in.</h1>\
<p>You can close this window and return to Tesseract.</p></body></html>";

/// Informational `client_uri` advertised in the OAuth dynamic-registration
/// metadata. The MAS consent page may surface this to the user, so it
/// points at the project page. Must share a host with `LOGO_URI` below —
/// MAS rejects registration when `logo_uri`/`tos_uri`/`policy_uri` have a
/// different host than `client_uri`.
const CLIENT_URI: &str = "https://surakin.github.io/tesseract/";

/// Informational `logo_uri` advertised in the OAuth dynamic-registration
/// metadata. The MAS consent page may display it next to the client name.
const LOGO_URI: &str = "https://surakin.github.io/tesseract/favicon-160.png";

/// A fresh random 32-byte key for encrypting a brand-new session's SQLite
/// store. Only ever called for new logins (`begin`, `password_login::login`)
/// — restored/legacy sessions reuse whatever key (or lack of one) was
/// persisted for them, never generating a new one. See `build_configured_client`.
pub(crate) fn generate_store_key() -> [u8; 32] {
    let mut key = [0u8; 32];
    rand::thread_rng().fill_bytes(&mut key);
    key
}

/// Query parameter carrying the per-flow nonce on the SSO redirect URL.
#[cfg(feature = "legacy_login")]
pub(crate) const SSO_NONCE_PARAM: &str = "tsr_nonce";

/// A fresh random per-flow nonce for the SSO callback: 32 lowercase hex chars.
#[cfg(feature = "legacy_login")]
pub(crate) fn generate_sso_nonce() -> String {
    let mut bytes = [0u8; 16];
    rand::thread_rng().fill_bytes(&mut bytes);
    bytes.iter().map(|b| format!("{b:02x}")).collect()
}

/// Accept the SSO callback only if its query carries exactly one
/// [`SSO_NONCE_PARAM`] equal to `expected`. Never echoes token or nonce values.
#[cfg(feature = "legacy_login")]
fn check_sso_nonce(callback: &UrlOrQuery, expected: &str) -> anyhow::Result<()> {
    let values: Vec<_> = url::form_urlencoded::parse(callback.query().unwrap_or("").as_bytes())
        .filter(|(k, _)| k == SSO_NONCE_PARAM)
        .map(|(_, v)| v)
        .collect();
    match values.as_slice() {
        [only] if only == expected => Ok(()),
        _ => anyhow::bail!("sso callback did not come from this sign-in"),
    }
}

pub(crate) fn build_device_display_name() -> String {
    format!("Tesseract on {}", sanitize_ua_token(&describe_os()))
}

/// Builds a human-readable OS description: distro name (+ version, when
/// available) on Linux, "macOS <version>" on macOS, "Windows 11/10 <edition>"
/// on Windows. Falls back to a bare platform name if `os_info` can't
/// identify the OS — never worse than the old behavior.
fn describe_os() -> String {
    let info = os_info::get();
    match info.os_type() {
        os_info::Type::Unknown => fallback_platform_name().to_owned(),
        os_info::Type::Windows => describe_windows(&info),
        os_info::Type::Macos => describe_macos(&info),
        distro => describe_linux(distro, &info),
    }
}

fn fallback_platform_name() -> &'static str {
    match std::env::consts::OS {
        "windows" => "Windows",
        "macos" => "macOS",
        "linux" => "Linux",
        other => other,
    }
}

fn describe_linux(distro: os_info::Type, info: &os_info::Info) -> String {
    let version = info.version();
    if matches!(version, os_info::Version::Unknown) {
        distro.to_string() // e.g. "Arch Linux", "Ubuntu", "Debian"
    } else {
        format!("{distro} {version}") // e.g. "Ubuntu 24.4.0"
    }
}

fn describe_macos(info: &os_info::Info) -> String {
    // os_info's own Display renders "Mac OS"; "macOS" matches Apple's
    // current branding and the rest of this codebase.
    match info.version() {
        os_info::Version::Unknown => "macOS".to_owned(),
        version => format!("macOS {version}"), // e.g. "macOS 14.1.0"
    }
}

fn describe_windows(info: &os_info::Info) -> String {
    // os_info reports Windows 11 as major=10/minor=0 with build in the
    // Semantic version's third field — same heuristic the crate itself
    // uses internally (build >= 22000) to pick which registry value to
    // read, but that leaves edition() inconsistently shaped: Win10's
    // edition already reads "Windows 10 Pro" (from ProductName), Win11's
    // reads a bare tier like "Pro" (from EditionID). Normalize both into
    // one consistent "Windows 11/10 <tier>" shape.
    let build = match info.version() {
        os_info::Version::Semantic(_, _, build) => *build,
        _ => 0,
    };
    let is_win11 = build >= 22000;
    match info.edition() {
        Some(edition) if edition.starts_with("Windows") => edition.to_owned(),
        Some(edition) if is_win11 => format!("Windows 11 {edition}"),
        Some(edition) => format!("Windows 10 {edition}"),
        None if is_win11 => "Windows 11".to_owned(),
        None => "Windows 10".to_owned(),
    }
}

/// Keeps a string safe to embed as a User-Agent token: strips control/
/// non-ASCII bytes (reqwest's `HeaderValue` rejects them, and
/// `build_sdk_http_client` silently drops the whole User-Agent on that
/// error) and replaces `;` (would break MAS's `(name; os)` split — see
/// `build_user_agent`) with `,`. Applied once here, at the source, since
/// this string also goes out via the OAuth `device_display_name` query
/// param and `rename_device`, where the same characters are harmless but
/// sanitizing costs nothing and keeps one source of truth.
fn sanitize_ua_token(s: &str) -> String {
    s.chars()
        .map(|c| match c {
            ';' => ',',
            c if c.is_ascii_graphic() || c == ' ' => c,
            _ => '_',
        })
        .collect()
}

/// User-Agent string for every HTTP request matrix-sdk makes — both the
/// OAuth-flow client (token exchange, refresh, `PUT /devices/{id}`) and the
/// long-lived post-login client (sync, send, etc.). Identifies the install
/// in homeserver / MAS access logs even before the device-display-name
/// rename request fires.
///
/// MAS's session list derives its device label from the first ";"-separated
/// token in the UA's parenthetical rather than from `device_display_name` or
/// `rename_device`. Since c8629104 dropped that token down to a bare `(os)`
/// with no ";", MAS couldn't split it and fell back to "Unknown device" —
/// so the first token is reinstated here (non-identifying, unlike the
/// hostname it replaces) purely to keep that split intact.
pub(crate) fn build_user_agent() -> String {
    // Describing the OS runs external tools (lsb_release, sw_vers).
    static USER_AGENT: std::sync::OnceLock<String> = std::sync::OnceLock::new();
    USER_AGENT
        .get_or_init(|| {
            format!(
                "Tesseract/{} ({}; {})",
                env!("CARGO_PKG_VERSION"),
                build_device_display_name(),
                std::env::consts::OS
            )
        })
        .clone()
}

/// Shared HTTP client for matrix-sdk instances. Uses a 10s connect timeout
/// (fast TCP failure) and a 60s total request timeout (longer than the 30s
/// sync long-poll but short enough to surface stalled media downloads faster
/// than the outer tokio::select! backstop).
///
/// Must use `matrix_sdk::reqwest` — `ClientBuilder::http_client` only accepts
/// the re-export from within matrix-sdk, not an independently constructed
/// `reqwest::Client`, even though both resolve to the same crate version.
pub(crate) fn build_sdk_http_client() -> matrix_sdk::reqwest::Client {
    crate::net_proxy::apply(matrix_sdk::reqwest::Client::builder())
        .user_agent(build_user_agent())
        .connect_timeout(std::time::Duration::from_secs(10))
        .timeout(std::time::Duration::from_secs(60))
        .http2_adaptive_window(true)
        // Default H2 stream window is 64 KB — too small for large media; 4 MB eliminates
        // WINDOW_UPDATE stalls on multi-megabyte images and videos.
        .http2_initial_stream_window_size(4 * 1024 * 1024)
        // 16 MB connection window allows all 18 concurrent streams to saturate the pipe
        // without the connection-level flow-control becoming the bottleneck.
        .http2_initial_connection_window_size(16 * 1024 * 1024)
        .build()
        .unwrap_or_else(|_| matrix_sdk::reqwest::Client::new())
}

/// Where the authorisation server sends the browser back to.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum RedirectMode {
    /// A loopback HTTP listener on a random port (RFC 8252 section 7.3).
    Loopback,
    /// A private-use URI scheme; the app delivers the callback URL itself.
    External,
}

/// Redirect URI for `RedirectMode::External`: the reverse-DNS of `CLIENT_URI`'s
/// host as the scheme (RFC 8252 section 7.1), with a single-slash path.
pub const EXTERNAL_REDIRECT_URI: &str = "io.github.surakin:/callback";

/// The receiving half of the redirect, consumed once by the wait.
enum RedirectSource {
    Loopback(LocalServerRedirectHandle),
    External(tokio::sync::oneshot::Receiver<Url>),
}

/// The cancelling/delivering half of the redirect, kept on the `PendingFlow`.
#[derive(Clone)]
enum RedirectCancel {
    Loopback(LocalServerShutdownHandle),
    External(std::sync::Arc<std::sync::Mutex<Option<tokio::sync::oneshot::Sender<Url>>>>),
}

impl RedirectSource {
    fn external() -> (RedirectSource, RedirectCancel) {
        let (tx, rx) = tokio::sync::oneshot::channel();
        (
            RedirectSource::External(rx),
            RedirectCancel::External(std::sync::Arc::new(std::sync::Mutex::new(Some(tx)))),
        )
    }
}

/// Hand an externally-received callback URL to the waiting flow. A URL that is
/// not this app's redirect is rejected without consuming the flow.
fn deliver_to(cancel: &RedirectCancel, url: &str) -> anyhow::Result<()> {
    let RedirectCancel::External(sender) = cancel else {
        anyhow::bail!("this sign-in does not accept a delivered callback");
    };
    let parsed = Url::parse(url).context("callback url")?;
    let expected = Url::parse(EXTERNAL_REDIRECT_URI).expect("EXTERNAL_REDIRECT_URI is valid");
    if parsed.scheme() != expected.scheme()
        || parsed.host().is_some()
        || parsed.path() != expected.path()
    {
        anyhow::bail!("not the sign-in callback url");
    }
    let tx = sender
        .lock()
        .unwrap()
        .take()
        .ok_or_else(|| anyhow!("sign-in callback already delivered or flow cancelled"))?;
    tx.send(parsed)
        .map_err(|_| anyhow!("sign-in is no longer waiting for a callback"))
}

/// End the wait: shut the listener down, or drop the callback sender.
fn cancel_source(cancel: &RedirectCancel) {
    match cancel {
        RedirectCancel::Loopback(handle) => handle.clone().shutdown(),
        RedirectCancel::External(sender) => {
            sender.lock().unwrap().take();
        }
    }
}

/// Waits for the redirect, bounded so a login the user walked away from must not
/// hold the flow forever.
async fn await_redirect(source: RedirectSource) -> anyhow::Result<UrlOrQuery> {
    const CANCELLED: &str = "\u{1}signin_interrupted\u{1}oauth flow cancelled";
    match source {
        RedirectSource::Loopback(handle) => {
            let shutdown = handle.shutdown_handle();
            match tokio::time::timeout(OAUTH_CALLBACK_TIMEOUT, handle).await {
                Ok(q) => q
                    .map(|q| UrlOrQuery::Query(q.0))
                    .ok_or_else(|| anyhow!(CANCELLED)),
                Err(_) => {
                    // Free the loopback port now rather than when the flow is dropped.
                    shutdown.shutdown();
                    Err(anyhow!(TIMED_OUT))
                }
            }
        }
        RedirectSource::External(rx) => {
            match tokio::time::timeout(OAUTH_CALLBACK_TIMEOUT, rx).await {
                Ok(Ok(url)) => Ok(UrlOrQuery::Url(url)),
                Ok(Err(_closed)) => Err(anyhow!(CANCELLED)),
                Err(_) => Err(anyhow!(TIMED_OUT)),
            }
        }
    }
}

const TIMED_OUT: &str = "\u{1}signin_timeout\u{1}the sign-in was not completed in time";

/// The half-built client and the redirect source, consumed once by the first
/// `await_slice`.
struct PendingFlowState {
    client: Client,
    source: RedirectSource,
    kind: FlowKind,
}

/// State carried between `begin` and the end of the browser wait.
///
/// The wait runs as a background task on the flow's runtime, started by the
/// first `await_slice` call. Each later slice only polls its result, so
/// `await_slice` and `cancel` only ever need `&PendingFlow`, never `&mut`. The
/// C++ side calls them under a shared (SH_FFI) lock, one slice at a time, and
/// releases the lock in between. Without that, a Cancel click or a writer
/// queued behind the sign-in would wait for the whole (possibly minutes-long)
/// browser step. See `ClientFfi::oauth_await_slice`.
pub struct PendingFlow {
    pending: std::sync::Mutex<Option<PendingFlowState>>,
    /// Receives the background wait's outcome. Set by the first slice and taken
    /// once a slice reports the outcome.
    waiter: std::sync::Mutex<Option<tokio::sync::oneshot::Receiver<anyhow::Result<Client>>>>,
    /// The fully-authenticated client once the wait finishes successfully; taken
    /// by the separate, non-blocking `oauth_commit` step (see
    /// `ClientFfi::oauth_commit`) that stores it on `ClientFfi`.
    finished: std::sync::Mutex<Option<Client>>,
    /// Cancels the wait (`cancel()`) and, in external mode, receives the
    /// delivered callback (`deliver_callback()`). Cheaply `Clone` and never
    /// replaced after construction, so it needs no lock of its own.
    cancel: RedirectCancel,
}

/// Output of `begin`.
pub struct BeginResult {
    pub auth_url: String,
    pub redirect_uri: String,
    pub flow: PendingFlow,
}

/// Build a fully-configured, not-yet-authenticated matrix-sdk `Client` for
/// `homeserver`, backed by a SQLite store at `sqlite_path`. Shared by every
/// login path (OAuth's [`begin`], session restore, and native password login)
/// so they can never drift apart on store config, encryption settings, or
/// threading support.
///
/// `store_key` encrypts the store when `Some` (a freshly-generated key for a
/// brand-new login, or a previously-persisted one for a restored session that
/// already has one). `None` opens the store unencrypted — the permanent state
/// for any session that predates this option, matching Element X's own
/// choice to leave pre-existing sessions unencrypted rather than migrate them.
pub(crate) async fn build_configured_client(
    homeserver: &str,
    sqlite_path: &std::path::Path,
    store_key: Option<&[u8; 32]>,
) -> anyhow::Result<Client> {
    // `server_name_or_homeserver_url` accepts either `matrix.org` or
    // `https://matrix.org` and performs well-known discovery.
    let builder = Client::builder().server_name_or_homeserver_url(homeserver);
    finish_client(builder, sqlite_path, store_key).await
}

/// `build_configured_client` for a homeserver URL already resolved at sign-in:
/// no discovery, so nothing else gets to say where the tokens are sent.
pub(crate) async fn build_client_for_homeserver(
    url: &str,
    sqlite_path: &std::path::Path,
    store_key: Option<&[u8; 32]>,
) -> anyhow::Result<Client> {
    finish_client(
        Client::builder().homeserver_url(url),
        sqlite_path,
        store_key,
    )
    .await
}

async fn finish_client(
    builder: matrix_sdk::ClientBuilder,
    sqlite_path: &std::path::Path,
    store_key: Option<&[u8; 32]>,
) -> anyhow::Result<Client> {
    let client = builder
        // with_low_memory_config() caps each of the 4 independent per-store
        // pools (event cache, state, crypto, media) to 1 connection/physical
        // core (vs. new()'s default 4×) and shrinks SQLite's per-connection
        // cache_size (500KB vs. 2MiB) and WAL journal_size_limit (2MiB vs.
        // 10MiB) — a tested upstream preset that was previously left unused,
        // taking every default instead.
        // Hand-assembled (rather than `sqlite_store_with_config…`) only to
        // wrap the media store; see `upsert_media_store`.
        .store_config(
            crate::upsert_media_store::build_store_config(
                SqliteStoreConfig::with_low_memory_config(sqlite_path)
                    .key(store_key.map(|k| k.as_slice())),
                CrossProcessLockConfig::SingleProcess,
            )
            .await?,
        )
        .handle_refresh_tokens()
        .user_agent(build_user_agent())
        .http_client(build_sdk_http_client())
        // Without this, matrix-sdk's default RequestConfig retries every
        // request indefinitely with no concurrency cap — a flaky connection
        // or a homeserver stuck returning 5xx can retry forever. Bound it,
        // matching Element X's `RequestConfig(timeout=30s, retryLimit=3)`.
        // The 30s timeout here is what already takes effect per-request
        // today (matrix-sdk applies RequestConfig::timeout per-request,
        // overriding the 60s set on the transport-level http_client above),
        // so this makes existing behavior explicit rather than changing it.
        .request_config(
            RequestConfig::new()
                .timeout(std::time::Duration::from_secs(30))
                .retry_limit(3),
        )
        // Tesseract enforces a single running instance per profile (see
        // single-instance guard in the shell startup path), so there is no
        // second OS process that could ever contend for this SQLite store.
        // MultiProcess (the default) spawns a lease-renewal task that writes
        // to the event-cache and crypto SQLite stores every 50ms for the
        // entire session — pure idle CPU/battery cost with no payoff here.
        .cross_process_store_config(CrossProcessLockConfig::SingleProcess)
        .with_encryption_settings(EncryptionSettings {
            backup_download_strategy: BackupDownloadStrategy::AfterDecryptionFailure,
            // Bootstrap cross-signing and key backup together on first login,
            // so a fresh account's device is both cross-signed (verified) and
            // has recoverable encrypted message history, without a manual
            // setup step. matrix-sdk's recovery().enable() — run by the
            // encryption setup wizard — only stores EXISTING cross-signing
            // keys/backup into secret storage; it never creates them. Without
            // auto_enable_cross_signing the device stays unverified and
            // RecoveryState is stuck at Incomplete; without auto_enable_backups
            // a reinstall/relogin has no backup to recover from. OAuth/OIDC
            // servers permit the initial cross-signing key upload without UIA.
            auto_enable_cross_signing: true,
            auto_enable_backups: true,
            ..Default::default()
        })
        // MSC4153 "exclude insecure devices" (opt-in, Settings → Security & Devices):
        // share room keys only with cross-signed devices and hide messages
        // from devices that aren't. Read here, so a toggle applies on the next
        // client rebuild (account start or in-place reload).
        .with_room_key_recipient_strategy(crate::client::identity::room_key_recipient_strategy(
            crate::client::identity::exclude_insecure_devices(),
            crate::client::identity::block_sends_on_unverified_devices(),
        ))
        .with_decryption_settings(crate::client::identity::decryption_settings(
            crate::client::identity::exclude_insecure_devices(),
        ))
        // matrix-sdk's room event cache only routes sync'd thread events to
        // per-thread linked chunks (which our focused thread Timeline
        // subscribes to) when threading support is enabled. Without this,
        // the open thread panel never sees new replies arriving via sync.
        // `with_subscriptions` stays off: Synapse omits empty maps from the
        // MSC4308 catch-up response, ruma requires them (no `serde(default)`),
        // and matrix-sdk's catch-up task retries the failed page in a tight
        // loop. Re-enable once ruma accepts omitted maps.
        .with_threading_support(ThreadingSupport::Enabled {
            with_subscriptions: false,
        })
        .build()
        .await
        .context("build matrix-sdk Client")?;

    // Tesseract never configured a MediaRetentionPolicy, so the SDK's default
    // in-memory policy (`MediaRetentionPolicy::empty()`) applied, under which
    // `Media::clean()` is a documented no-op ("all media will be cached and
    // cleanups have no effect") — this is why the media cache never shrank on
    // "Clear all caches" and grew unbounded otherwise. Configure the SDK's own
    // sensible default (400 MiB cache / 20 MiB per file / 60-day expiry, daily
    // automatic cleanup) once; it persists in matrix-sdk-media.sqlite3 and is
    // restored on every later client build, so only set it the first time.
    if !client
        .media()
        .media_retention_policy()
        .await?
        .has_limitations()
    {
        client
            .media()
            .set_media_retention_policy(MediaRetentionPolicy::default())
            .await
            .context("set default media retention policy")?;
    }

    Ok(client)
}

/// Which login the redirect completes.
#[derive(Clone, Debug, PartialEq, Eq)]
pub(crate) enum FlowKind {
    OAuth,
    /// Legacy SSO. `nonce` ties the callback to this sign-in attempt, so a
    /// page or app that merely delivers a `loginToken` cannot log us in as
    /// someone else (login CSRF).
    #[cfg(feature = "legacy_login")]
    Sso {
        nonce: String,
    },
}

/// A prepared redirect: the URL to hand the identity provider, the source
/// that yields the browser's answer, and the handle that cancels the wait.
pub(crate) struct RedirectSetup {
    pub url: Url,
    source: RedirectSource,
    cancel: RedirectCancel,
}

/// Bind a loopback redirect server on a random port (we need the port before
/// the redirect URI is built), or, in external mode, prepare the fixed
/// private-use URI with nothing to bind.
pub(crate) async fn setup_redirect(mode: RedirectMode) -> anyhow::Result<RedirectSetup> {
    Ok(match mode {
        RedirectMode::Loopback => {
            let (base_url, redirect_handle) = LocalServerBuilder::new()
                .ip_address(LocalServerIpAddress::Localhostv4)
                .response(LocalServerResponse::Html(HTML_SUCCESS.to_owned()))
                .spawn()
                .await
                .context("bind loopback redirect server")?;
            let cancel = RedirectCancel::Loopback(redirect_handle.shutdown_handle());
            let mut url = base_url;
            url.set_path("callback");
            RedirectSetup {
                url,
                source: RedirectSource::Loopback(redirect_handle),
                cancel,
            }
        }
        RedirectMode::External => {
            let (source, cancel) = RedirectSource::external();
            RedirectSetup {
                url: Url::parse(EXTERNAL_REDIRECT_URI).context("external redirect uri")?,
                source,
                cancel,
            }
        }
    })
}

/// Wrap a half-built `client` and its redirect into a [`PendingFlow`].
pub(crate) fn pending_flow(client: Client, setup: RedirectSetup, kind: FlowKind) -> PendingFlow {
    PendingFlow {
        pending: std::sync::Mutex::new(Some(PendingFlowState {
            client,
            source: setup.source,
            kind,
        })),
        waiter: std::sync::Mutex::new(None),
        finished: std::sync::Mutex::new(None),
        cancel: setup.cancel,
    }
}

/// Phase 1 — set up the redirect (loopback socket or external URI), register
/// the client, build the auth URL.
pub async fn begin(
    homeserver: &str,
    sqlite_path: &std::path::Path,
    register: bool,
    user_id_hint: &str,
    store_key: &[u8; 32],
    mode: RedirectMode,
) -> anyhow::Result<BeginResult> {
    // 1. Set up the redirect (loopback socket or external URI).
    let RedirectSetup {
        url: redirect_url,
        source,
        cancel,
    } = setup_redirect(mode).await?;
    let redirect_uri = redirect_url.to_string();

    // 2. Build the SDK client.
    let client = build_configured_client(homeserver, sqlite_path, Some(store_key)).await?;

    // 3. Native-app client metadata for dynamic registration. Per RFC 8252
    //    §7.3, a loopback redirect URI is registered *without* a port — the
    //    port is chosen fresh per login attempt, and the authorization
    //    server is expected to accept any port back at the actual
    //    authorization step. Some servers (e.g. continuwuity) enforce this
    //    and reject registration outright if a port is present. The actual
    //    local listener (and the login request below) still needs the real
    //    port to receive the browser's callback, so only this registered
    //    copy has it stripped.
    let mut registered_redirect_uri = redirect_url.clone();
    if mode == RedirectMode::Loopback {
        let _ = registered_redirect_uri.set_port(None);
    }

    let metadata = ClientMetadata {
        client_name: Some(Localized::new("Tesseract".to_owned(), [])),
        logo_uri: Some(Localized::new(
            Url::parse(LOGO_URI).context("logo_uri")?,
            [],
        )),
        ..ClientMetadata::new(
            ApplicationType::Native,
            vec![OAuthGrantType::AuthorizationCode {
                redirect_uris: vec![registered_redirect_uri],
            }],
            // client_uri – purely informational; required to be a valid URL.
            Localized::new(Url::parse(CLIENT_URI).context("client_uri")?, []),
        )
    };
    let raw_metadata = matrix_sdk::ruma::serde::Raw::new(&metadata)
        .map_err(|e| anyhow!("serialise client metadata: {e}"))?;
    let registration_data = ClientRegistrationData::new(raw_metadata);

    // 4. Fail fast if the homeserver does not support Simplified Sliding Sync.
    //    Tesseract has a single sync code path (no v2 fallback).
    probe_sss_support(&client).await?;

    // 5. Ask the SDK for the authorisation URL. PKCE verifier, state, and
    //    nonce are generated inside `OAuth::login()`; they're held in the
    //    `Client` until `finish_login` is called on the same instance.
    let mut login_builder = client.oauth().login(
        redirect_url.clone(),
        None, /* device_id */
        Some(registration_data),
        None, /* additional_scopes */
    );
    if register {
        use matrix_sdk::ruma::api::client::discovery::get_authorization_server_metadata::v1::Prompt;
        login_builder = login_builder.prompt(vec![Prompt::Create]);
    } else if let Ok(user_id) = matrix_sdk::ruma::UserId::parse(user_id_hint) {
        // MSC4198: lets the authorization server prefill the username. An empty
        // or malformed hint is simply not sent.
        login_builder = login_builder.user_id_hint(&user_id);
    }
    let mut auth_data = login_builder
        .build()
        .await
        .context("oauth login() — does the homeserver support OAuth?")?;

    auth_data
        .url
        .query_pairs_mut()
        .append_pair("device_display_name", &build_device_display_name());

    Ok(BeginResult {
        auth_url: auth_data.url.to_string(),
        redirect_uri,
        flow: pending_flow(
            client,
            RedirectSetup {
                url: redirect_url,
                source,
                cancel,
            },
            FlowKind::OAuth,
        ),
    })
}

/// How long the redirect (loopback hit or app-delivered callback) is awaited before the sign-in gives up.
const OAUTH_CALLBACK_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(10 * 60);

/// How long one slice of the browser wait may take before control returns to the
/// caller. Kept short so a writer queued on the FFI lock is never held for long.
pub const OAUTH_WAIT_SLICE: std::time::Duration = std::time::Duration::from_millis(50);

/// Phase 2 — await the browser's redirect (loopback hit or app-delivered callback), then ask the SDK to
/// finalise the login, and return the authenticated client. This is the
/// background task that `await_slice` polls.
async fn finish_redirect(state: PendingFlowState) -> anyhow::Result<Client> {
    let PendingFlowState {
        client,
        source,
        kind,
    } = state;

    tracing::debug!(?kind, "waiting for the login redirect");
    let callback = await_redirect(source).await?;

    #[cfg(feature = "legacy_login")]
    if let FlowKind::Sso { nonce } = &kind {
        check_sso_nonce(&callback, nonce)?;
        // The display name is set at login; no rename_device afterwards.
        client
            .matrix_auth()
            .login_with_sso_callback(callback)
            .context("sso callback")?
            .initial_device_display_name(&build_device_display_name())
            .request_refresh_token()
            .send()
            .await
            .context("sso login")?;
        return Ok(client);
    }

    client
        .oauth()
        .finish_login(callback)
        .await
        .context("oauth finish_login")?;

    // Best-effort: set the device display name so the user can tell sessions
    // apart. ClientMetadata.client_name only feeds the OAuth consent page;
    // the device display name comes from PUT /devices.
    if let Some(device_id) = client.device_id() {
        let display_name = build_device_display_name();
        if let Err(e) = client.rename_device(device_id, &display_name).await {
            tracing::warn!("rename_device({display_name:?}) failed: {e}");
        }
    }

    Ok(client)
}

/// One slice of the browser wait. The first call starts the wait as a background
/// task on the current runtime. `None` means the browser has not answered within
/// the slice, so the caller should call again. `Some` carries the outcome. On
/// success the client is parked for `take_finished`.
///
/// No lock is held across the await: the receiver is taken out of its slot for
/// the slice and put back if the slice times out.
pub async fn await_slice(flow: &PendingFlow) -> Option<anyhow::Result<()>> {
    let slot = flow.waiter.lock().unwrap().take();
    let mut rx = match slot {
        Some(rx) => rx,
        None => {
            let state = match flow.pending.lock().unwrap().take() {
                Some(state) => state,
                None => return Some(Err(anyhow!("oauth flow already awaited"))),
            };
            let (tx, rx) = tokio::sync::oneshot::channel();
            tokio::spawn(async move {
                // Nobody is left to hear the outcome once the flow is dropped.
                let _ = tx.send(finish_redirect(state).await);
            });
            rx
        }
    };

    let outcome = match tokio::time::timeout(OAUTH_WAIT_SLICE, &mut rx).await {
        Err(_elapsed) => {
            *flow.waiter.lock().unwrap() = Some(rx);
            return None;
        }
        // The task ended without sending: it panicked, or the runtime went away.
        Ok(Err(_closed)) => Err(anyhow!(
            "\u{1}signin_interrupted\u{1}oauth flow cancelled or redirect server error"
        )),
        Ok(Ok(result)) => result,
    };
    Some(match outcome {
        Ok(client) => {
            *flow.finished.lock().unwrap() = Some(client);
            Ok(())
        }
        Err(e) => Err(e),
    })
}

/// Retrieve the client the browser wait produced, if it has completed
/// successfully. `&mut self`-adjacent callers (see `ClientFfi::oauth_commit`)
/// use this to move it onto `ClientFfi` without needing `&mut` for the
/// (potentially long) wait itself.
pub fn take_finished(flow: &PendingFlow) -> Option<Client> {
    flow.finished.lock().unwrap().take()
}

/// Check that the homeserver supports Simplified Sliding Sync.
/// Tesseract has no v2-sync fallback; login/restore must fail clearly here
/// rather than surfacing a cryptic error later inside SyncService::start().
pub(crate) async fn probe_sss_support(client: &Client) -> anyhow::Result<()> {
    let versions = client.available_sliding_sync_versions().await;
    use matrix_sdk::sliding_sync::Version;
    let has_sss = versions
        .iter()
        .any(|v| matches!(v, Version::Unstable | Version::Stable));
    if !has_sss {
        anyhow::bail!(
            "This homeserver does not support Simplified Sliding Sync (SSS). \
             Tesseract requires SSS support (Synapse ≥ 1.110 or Conduit ≥ 0.7). \
             Please use a compatible homeserver."
        );
    }
    Ok(())
}

/// End the wait: the loopback server shuts down, or the external callback
/// channel closes.
pub fn cancel(flow: &PendingFlow) {
    cancel_source(&flow.cancel);
}

/// Hand the callback URL received by the app (external mode) to the waiting
/// flow. Fails for a loopback flow, a foreign URL, or a repeat delivery.
pub fn deliver_callback(flow: &PendingFlow, url: &str) -> anyhow::Result<()> {
    deliver_to(&flow.cancel, url)
}

/// The most a sign-in button waits for a homeserver's OAuth metadata.
const METADATA_PROBE_TIMEOUT: std::time::Duration = std::time::Duration::from_secs(10);

/// Fetch `homeserver`'s authorization-server metadata, `None` on any error.
/// Bounded: by default the SDK retries 429 and 5xx answers for 15 minutes,
/// with the sign-in buttons disabled all that time.
async fn probe_oauth_metadata(
    homeserver: &str,
) -> Option<matrix_sdk::ruma::api::client::discovery::get_authorization_server_metadata::v1::AuthorizationServerMetadata>
{
    tokio::time::timeout(METADATA_PROBE_TIMEOUT, async {
        let client = Client::builder()
            .server_name_or_homeserver_url(homeserver)
            .user_agent(build_user_agent())
            .http_client(build_sdk_http_client())
            .request_config(RequestConfig::short_retry())
            .build()
            .await
            .ok()?;
        client.oauth().server_metadata().await.ok()
    })
    .await
    .ok()
    .flatten()
}

/// Best-effort check whether `homeserver` allows account registration via the
/// OIDC `prompt=create` flow. Builds a throwaway client and inspects the OAuth
/// authorization-server metadata. Returns `false` on any error (non-OAuth
/// server, network failure, missing metadata).
pub async fn supports_registration(homeserver: &str) -> bool {
    use matrix_sdk::ruma::api::client::discovery::get_authorization_server_metadata::v1::Prompt;
    probe_oauth_metadata(homeserver)
        .await
        .is_some_and(|meta| meta.prompt_values_supported.contains(&Prompt::Create))
}

/// Best-effort check whether `homeserver` advertises OAuth2/OIDC support at
/// all (its authorization-server metadata is fetchable). Returns `false` on
/// any error (non-OAuth server, network failure).
pub async fn supports_oauth(homeserver: &str) -> bool {
    probe_oauth_metadata(homeserver).await.is_some()
}

#[cfg(test)]
mod device_display_name_tests {
    use super::*;

    #[test]
    fn device_display_name_is_ua_safe() {
        let name = build_device_display_name();
        assert!(name.starts_with("Tesseract on "));
        assert!(!name.contains(';'));
        assert!(name.is_ascii());
    }
}

#[cfg(test)]
mod sanitize_tests {
    use super::*;

    #[test]
    fn semicolons_become_commas() {
        assert_eq!(sanitize_ua_token("Ubuntu 24.04; LTS"), "Ubuntu 24.04, LTS");
    }

    #[test]
    fn control_and_non_ascii_bytes_are_replaced() {
        assert_eq!(sanitize_ua_token("Ubuntu\n24\u{2603}"), "Ubuntu_24_");
    }

    #[test]
    fn plain_ascii_is_untouched() {
        assert_eq!(sanitize_ua_token("Arch Linux"), "Arch Linux");
    }
}

#[cfg(test)]
mod supports_oauth_tests {
    use super::*;

    #[tokio::test]
    async fn supports_oauth_false_for_invalid_homeserver() {
        assert!(!supports_oauth("not a valid homeserver \0").await);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn html_success_mentions_signed_in() {
        assert!(HTML_SUCCESS.contains("signed in"));
    }
}

#[cfg(all(test, feature = "legacy_login"))]
mod sso_completion_tests {
    use super::*;
    use tokio::io::{AsyncReadExt, AsyncWriteExt};

    /// Stub homeserver routing by path: `/versions` and `/login`.
    async fn stub(
        logins: std::sync::Arc<std::sync::atomic::AtomicUsize>,
    ) -> (Url, tokio::task::JoinHandle<()>) {
        let listener = tokio::net::TcpListener::bind("127.0.0.1:0").await.unwrap();
        let url = Url::parse(&format!("http://{}", listener.local_addr().unwrap())).unwrap();
        let handle = tokio::spawn(async move {
            loop {
                let Ok((mut sock, _)) = listener.accept().await else {
                    return;
                };
                let logins = logins.clone();
                tokio::spawn(async move {
                    let mut buf = Vec::new();
                    let mut chunk = [0u8; 4096];
                    // Read the headers, then the body so the close is clean.
                    let head_end = loop {
                        let n = sock.read(&mut chunk).await.unwrap_or(0);
                        if n == 0 {
                            return;
                        }
                        buf.extend_from_slice(&chunk[..n]);
                        if let Some(i) = buf.windows(4).position(|w| w == b"\r\n\r\n") {
                            break i + 4;
                        }
                    };
                    let head = String::from_utf8_lossy(&buf[..head_end]).to_lowercase();
                    let len = head
                        .lines()
                        .find_map(|l| l.strip_prefix("content-length:"))
                        .and_then(|v| v.trim().parse::<usize>().ok())
                        .unwrap_or(0);
                    while buf.len() < head_end + len {
                        let n = sock.read(&mut chunk).await.unwrap_or(0);
                        if n == 0 {
                            break;
                        }
                        buf.extend_from_slice(&chunk[..n]);
                    }
                    let first = head.lines().next().unwrap_or("").to_owned();
                    let body = if first.contains("/login") {
                        logins.fetch_add(1, std::sync::atomic::Ordering::SeqCst);
                        r#"{"user_id":"@alice:example.org","access_token":"tok","device_id":"DEV"}"#
                    } else {
                        r#"{"versions":["v1.11"]}"#
                    };
                    let resp = format!(
                        "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n{body}",
                        body.len()
                    );
                    let _ = sock.write_all(resp.as_bytes()).await;
                    let _ = sock.shutdown().await;
                });
            }
        });
        (url, handle)
    }

    /// Runs an SSO flow whose nonce is `n1`; returns the outcome and how many
    /// `/login` requests the homeserver stub received.
    async fn run_flow_counted(callback: &str) -> (anyhow::Result<Client>, usize) {
        let logins = std::sync::Arc::new(std::sync::atomic::AtomicUsize::new(0));
        let (stub_url, handle) = stub(logins.clone()).await;
        let client = Client::builder()
            .homeserver_url(stub_url.as_str())
            .build()
            .await
            .unwrap();
        let setup = setup_redirect(RedirectMode::External).await.unwrap();
        let flow = pending_flow(client, setup, FlowKind::Sso { nonce: "n1".into() });
        deliver_callback(&flow, callback).unwrap();
        let state = flow.pending.lock().unwrap().take().unwrap();
        let out = finish_redirect(state).await;
        handle.abort();
        (out, logins.load(std::sync::atomic::Ordering::SeqCst))
    }

    async fn run_flow(callback: &str) -> anyhow::Result<Client> {
        run_flow_counted(callback).await.0
    }

    #[tokio::test]
    async fn sso_callback_with_login_token_logs_in() {
        let client = run_flow("io.github.surakin:/callback?tsr_nonce=n1&loginToken=abc")
            .await
            .unwrap();
        assert_eq!(client.user_id().unwrap().as_str(), "@alice:example.org");
        assert!(client.matrix_auth().session().is_some());
    }

    #[tokio::test]
    async fn sso_callback_without_login_token_errors() {
        let err = run_flow("io.github.surakin:/callback?tsr_nonce=n1&foo=bar")
            .await
            .err()
            .expect("must fail without loginToken");
        assert!(format!("{err:#}").contains("sso callback"), "{err:#}");
    }

    async fn assert_rejected(callback: &str) {
        let (out, logins) = run_flow_counted(callback).await;
        let err = out.err().expect("must be rejected");
        assert!(
            format!("{err:#}").contains("did not come from this sign-in"),
            "{err:#}"
        );
        assert_eq!(logins, 0, "no /login request may be sent");
    }

    #[tokio::test]
    async fn sso_callback_with_wrong_nonce_is_rejected() {
        assert_rejected("io.github.surakin:/callback?tsr_nonce=evil&loginToken=abc").await;
    }

    #[tokio::test]
    async fn sso_callback_without_nonce_is_rejected() {
        assert_rejected("io.github.surakin:/callback?loginToken=abc").await;
    }

    #[tokio::test]
    async fn sso_callback_with_duplicated_nonce_is_rejected() {
        assert_rejected("io.github.surakin:/callback?tsr_nonce=n1&tsr_nonce=n1&loginToken=abc")
            .await;
    }

    #[test]
    fn check_sso_nonce_variants() {
        let q = |s: &str| UrlOrQuery::Query(s.to_owned());
        let u = |s: &str| UrlOrQuery::Url(Url::parse(s).unwrap());
        assert!(check_sso_nonce(&q("tsr_nonce=n1&loginToken=a"), "n1").is_ok());
        assert!(check_sso_nonce(&q("loginToken=a&tsr_nonce=n1"), "n1").is_ok());
        assert!(check_sso_nonce(&q("tsr_nonce=x"), "n1").is_err());
        assert!(check_sso_nonce(&q("loginToken=a"), "n1").is_err());
        assert!(check_sso_nonce(&q(""), "n1").is_err());
        assert!(check_sso_nonce(&q("tsr_nonce=n1&tsr_nonce=n1"), "n1").is_err());
        assert!(check_sso_nonce(&q("tsr_nonce=n1&tsr_nonce=x"), "n1").is_err());
        assert!(check_sso_nonce(&u("io.github.surakin:/callback?tsr_nonce=n1&a=b"), "n1").is_ok());
        assert!(check_sso_nonce(&u("io.github.surakin:/callback?tsr_nonce=x"), "n1").is_err());
        assert!(check_sso_nonce(&u("io.github.surakin:/callback"), "n1").is_err());
    }

    #[test]
    fn generate_sso_nonce_is_32_lowercase_hex_and_distinct() {
        let a = generate_sso_nonce();
        assert_eq!(a.len(), 32);
        assert!(a
            .bytes()
            .all(|b| b.is_ascii_digit() || (b'a'..=b'f').contains(&b)));
        assert_ne!(a, generate_sso_nonce());
    }
}

#[cfg(test)]
mod store_key_tests {
    use super::*;

    /// Deliberately unparseable (embedded NUL), so `build_configured_client`
    /// fails fast at the well-known-discovery stage with no network I/O —
    /// same trick `supports_oauth_false_for_invalid_homeserver` uses. That
    /// stage runs *after* the SQLite store is opened
    /// (`matrix-sdk-0.18.0/src/client/builder/mod.rs:582` vs `:599`), so any
    /// store/cipher error is distinguishable from this discovery-stage one.
    const BAD_HOMESERVER: &str = "not a valid homeserver \0";

    fn temp_store_dir(label: &str) -> std::path::PathBuf {
        let dir = std::env::temp_dir().join(format!(
            "tesseract-store-key-test-{label}-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let _ = std::fs::create_dir_all(&dir);
        dir
    }

    #[tokio::test]
    async fn reopening_with_the_same_key_succeeds() {
        let dir = temp_store_dir("same-key");
        let key = generate_store_key();

        let first = build_configured_client(BAD_HOMESERVER, &dir, Some(&key))
            .await
            .unwrap_err();
        let second = build_configured_client(BAD_HOMESERVER, &dir, Some(&key))
            .await
            .unwrap_err();

        // Both fail identically at the discovery stage — the store itself
        // opened fine both times with the same key.
        assert_eq!(format!("{first:#}"), format!("{second:#}"));

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn reopening_with_a_different_key_fails_differently() {
        let dir = temp_store_dir("mismatched-key");
        let key_a = generate_store_key();
        let key_b = generate_store_key();

        let baseline = build_configured_client(BAD_HOMESERVER, &dir, Some(&key_a))
            .await
            .unwrap_err();
        let mismatched = build_configured_client(BAD_HOMESERVER, &dir, Some(&key_b))
            .await
            .unwrap_err();

        // A wrong key must fail cleanly at the store/cipher stage, which
        // produces a different error than the discovery-stage baseline —
        // never silently succeed or silently drop data (see matrix-sdk's
        // `get_or_create_store_cipher`: a genuine key mismatch is always a
        // typed `OpenStoreError`, unlike Some-vs-None which is a silent
        // no-op branch).
        assert_ne!(format!("{baseline:#}"), format!("{mismatched:#}"));

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[tokio::test]
    async fn no_key_behaves_the_same_across_opens() {
        let dir = temp_store_dir("no-key");

        let first = build_configured_client(BAD_HOMESERVER, &dir, None)
            .await
            .unwrap_err();
        let second = build_configured_client(BAD_HOMESERVER, &dir, None)
            .await
            .unwrap_err();

        // Regression guard: a legacy/never-encrypted account (store_key
        // always None) keeps behaving exactly as it did before this option
        // existed — no migration, no change in behavior.
        assert_eq!(format!("{first:#}"), format!("{second:#}"));

        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn generate_store_key_produces_distinct_values() {
        assert_ne!(generate_store_key(), generate_store_key());
    }
}

#[cfg(test)]
mod describe_and_ua_tests {
    use super::*;

    #[test]
    fn linux_without_version_is_the_bare_distro_name() {
        let info = os_info::Info::with_type(os_info::Type::Arch);
        assert_eq!(describe_linux(os_info::Type::Arch, &info), "Arch Linux");
    }

    #[test]
    fn macos_without_version_is_branded_macos() {
        let info = os_info::Info::with_type(os_info::Type::Macos);
        assert_eq!(describe_macos(&info), "macOS");
    }

    #[test]
    fn windows_without_version_or_edition_defaults_to_windows_10() {
        let info = os_info::Info::with_type(os_info::Type::Windows);
        assert_eq!(describe_windows(&info), "Windows 10");
    }

    #[test]
    fn fallback_platform_name_matches_the_host_os() {
        let name = fallback_platform_name();
        assert!(!name.is_empty());
        match std::env::consts::OS {
            "linux" => assert_eq!(name, "Linux"),
            "macos" => assert_eq!(name, "macOS"),
            "windows" => assert_eq!(name, "Windows"),
            other => assert_eq!(name, other),
        }
    }

    #[test]
    fn describe_os_is_never_empty() {
        assert!(!describe_os().is_empty());
    }

    #[test]
    fn sanitize_handles_empty_and_mixed_input() {
        assert_eq!(sanitize_ua_token(""), "");
        assert_eq!(sanitize_ua_token("a;b;c"), "a,b,c");
        assert_eq!(sanitize_ua_token("tab\there"), "tab_here");
        // One underscore per char, not per byte.
        assert_eq!(sanitize_ua_token("é"), "_");
        assert_eq!(sanitize_ua_token("\u{1F600}"), "_");
        assert_eq!(sanitize_ua_token("~!@ (ok)"), "~!@ (ok)");
    }

    #[test]
    fn user_agent_has_product_version_and_os_parenthetical() {
        let ua = build_user_agent();
        let prefix = format!("Tesseract/{} (", env!("CARGO_PKG_VERSION"));
        assert!(ua.starts_with(&prefix), "{ua}");
        assert!(
            ua.ends_with(&format!("; {})", std::env::consts::OS)),
            "{ua}"
        );
        // MAS splits the parenthetical on ';': exactly two tokens must remain.
        let inner = &ua[prefix.len()..ua.len() - 1];
        assert_eq!(inner.matches(';').count(), 1, "{ua}");
        assert!(inner.starts_with("Tesseract on "), "{ua}");
    }

    #[test]
    fn user_agent_is_a_valid_header_value() {
        let ua = build_user_agent();
        assert!(
            matrix_sdk::reqwest::header::HeaderValue::from_str(&ua).is_ok(),
            "{ua}"
        );
    }

    #[test]
    fn sdk_http_client_builds() {
        let _ = build_sdk_http_client();
    }

    #[test]
    fn registration_uris_share_a_host() {
        // MAS rejects registration when logo_uri's host differs from client_uri's.
        let client = Url::parse(CLIENT_URI).unwrap();
        let logo = Url::parse(LOGO_URI).unwrap();
        assert_eq!(client.scheme(), "https");
        assert_eq!(client.host_str(), logo.host_str());
        assert!(logo.path().ends_with(".png"));
    }

    #[test]
    fn success_page_is_utf8_html_that_tells_the_user_what_to_do() {
        assert!(HTML_SUCCESS.starts_with("<!doctype html>"));
        assert!(HTML_SUCCESS.contains("charset='utf-8'"));
        assert!(HTML_SUCCESS.contains("close this window"));
        assert!(HTML_SUCCESS.ends_with("</html>"));
    }

    #[test]
    fn generated_store_key_is_not_all_zero() {
        assert_ne!(generate_store_key(), [0u8; 32]);
    }
}

#[cfg(test)]
mod pending_flow_tests {
    use super::*;
    use matrix_sdk::utils::local_server::{LocalServerBuilder, LocalServerIpAddress};

    /// A flow backed by a real loopback listener and an offline Client (built
    /// from a homeserver URL, so no discovery request is made).
    async fn offline_flow() -> (PendingFlow, Url) {
        let (base_url, redirect_handle) = LocalServerBuilder::new()
            .ip_address(LocalServerIpAddress::Localhostv4)
            .response(LocalServerResponse::Html(HTML_SUCCESS.to_owned()))
            .spawn()
            .await
            .unwrap();
        let client = Client::builder()
            .homeserver_url("http://127.0.0.1:9")
            .build()
            .await
            .unwrap();
        let cancel = RedirectCancel::Loopback(redirect_handle.shutdown_handle());
        let flow = PendingFlow {
            pending: std::sync::Mutex::new(Some(PendingFlowState {
                client,
                source: RedirectSource::Loopback(redirect_handle),
                kind: FlowKind::OAuth,
            })),
            waiter: std::sync::Mutex::new(None),
            finished: std::sync::Mutex::new(None),
            cancel,
        };
        (flow, base_url)
    }

    #[tokio::test]
    async fn take_finished_is_none_before_completion() {
        let (flow, _) = offline_flow().await;
        assert!(take_finished(&flow).is_none());
    }

    /// Drives slices until the wait reports an outcome, as the C++ side does.
    async fn await_to_end(flow: &PendingFlow) -> anyhow::Result<()> {
        loop {
            if let Some(outcome) = await_slice(flow).await {
                return outcome;
            }
        }
    }

    #[tokio::test]
    async fn slices_report_pending_until_the_wait_ends() {
        let (flow, _) = offline_flow().await;
        // Nothing has answered, so each slice times out and reports pending.
        assert!(await_slice(&flow).await.is_none());
        assert!(await_slice(&flow).await.is_none());
        cancel(&flow);
        let e = await_to_end(&flow).await.unwrap_err().to_string();
        assert!(e.contains("cancelled"), "{e}");
    }

    #[tokio::test]
    async fn cancel_makes_the_wait_fail_and_consumes_the_flow() {
        let (flow, _) = offline_flow().await;
        cancel(&flow);
        let e = await_to_end(&flow).await.unwrap_err().to_string();
        assert!(e.contains("cancelled"), "{e}");
        // The pending state was consumed by the first slice.
        let again = await_slice(&flow).await.unwrap().unwrap_err().to_string();
        assert!(again.contains("already awaited"), "{again}");
        assert!(take_finished(&flow).is_none());
    }

    #[tokio::test]
    async fn cancel_twice_is_harmless() {
        let (flow, _) = offline_flow().await;
        cancel(&flow);
        cancel(&flow);
    }

    #[tokio::test]
    async fn redirect_without_a_matching_login_fails_finish_login() {
        use tokio::io::{AsyncReadExt, AsyncWriteExt};
        let (flow, base) = offline_flow().await;
        let addr = format!("{}:{}", base.host_str().unwrap(), base.port().unwrap());

        let hit = tokio::spawn(async move {
            let mut sock = tokio::net::TcpStream::connect(addr).await.unwrap();
            sock.write_all(
                b"GET /callback?code=abc&state=nope HTTP/1.1\r\nHost: localhost\r\n\
                  Connection: close\r\n\r\n",
            )
            .await
            .unwrap();
            let mut body = String::new();
            let _ = sock.read_to_string(&mut body).await;
            body
        });

        let e = format!("{:#}", await_to_end(&flow).await.unwrap_err());
        assert!(e.contains("oauth finish_login"), "{e}");
        // The browser still gets the "you're signed in" page.
        let page = hit.await.unwrap();
        assert!(page.contains("signed in"), "{page}");
        assert!(take_finished(&flow).is_none());
    }

    #[tokio::test]
    async fn begin_fails_cleanly_for_an_unparseable_homeserver() {
        let dir = std::env::temp_dir().join(format!(
            "tess-oauth-begin-{}-{}",
            std::process::id(),
            std::time::SystemTime::now()
                .duration_since(std::time::UNIX_EPOCH)
                .unwrap()
                .as_nanos()
        ));
        let _ = std::fs::create_dir_all(&dir);
        let res = begin(
            "not a valid homeserver \0",
            &dir,
            false,
            "",
            &[3u8; 32],
            RedirectMode::Loopback,
        )
        .await;
        assert!(res.is_err());
        let _ = std::fs::remove_dir_all(&dir);
    }
}

#[cfg(test)]
mod external_redirect_tests {
    use super::*;
    use matrix_sdk::utils::local_server::{LocalServerBuilder, LocalServerIpAddress};

    async fn dummy_shutdown_handle() -> LocalServerShutdownHandle {
        let (_base, handle) = LocalServerBuilder::new()
            .ip_address(LocalServerIpAddress::Localhostv4)
            .spawn()
            .await
            .unwrap();
        handle.shutdown_handle()
    }

    #[test]
    fn external_redirect_uri_is_reverse_dns_of_client_uri() {
        let host = Url::parse(CLIENT_URI)
            .unwrap()
            .host_str()
            .unwrap()
            .to_owned();
        let reversed: Vec<&str> = host.split('.').rev().collect();
        let uri = Url::parse(EXTERNAL_REDIRECT_URI).unwrap();
        assert_eq!(uri.scheme(), reversed.join("."));
        assert_eq!(uri.path(), "/callback");
        assert!(uri.host().is_none());
    }

    #[tokio::test]
    async fn external_deliver_completes_wait() {
        let (source, cancel) = RedirectSource::external();
        let flow_cancel = cancel.clone();
        deliver_to(&cancel, "io.github.surakin:/callback?code=abc&state=xyz").unwrap();
        let got = await_redirect(source).await.unwrap();
        assert!(matches!(got, UrlOrQuery::Url(u) if u.query() == Some("code=abc&state=xyz")));
        drop(flow_cancel);
    }

    #[tokio::test]
    async fn external_cancel_ends_wait() {
        let (source, cancel) = RedirectSource::external();
        cancel_source(&cancel);
        let err = await_redirect(source).await.unwrap_err();
        assert!(format!("{err:#}").contains("cancelled"));
    }

    #[test]
    fn deliver_rejects_foreign_url_and_keeps_flow() {
        let (_source, cancel) = RedirectSource::external();
        assert!(deliver_to(&cancel, "matrix:r/room:example.org").is_err());
        assert!(deliver_to(&cancel, "io.github.surakin:/other?code=a").is_err());
        assert!(deliver_to(&cancel, "io.github.surakin://evil/callback?code=a").is_err());
        assert!(deliver_to(&cancel, "io.github.surakin:/callback?code=a&state=b").is_ok());
    }

    #[test]
    fn deliver_accepts_error_redirect() {
        let (_source, cancel) = RedirectSource::external();
        assert!(deliver_to(
            &cancel,
            "io.github.surakin:/callback?error=access_denied&state=s"
        )
        .is_ok());
    }

    #[test]
    fn deliver_twice_fails() {
        let (_source, cancel) = RedirectSource::external();
        deliver_to(&cancel, "io.github.surakin:/callback?code=a&state=b").unwrap();
        assert!(deliver_to(&cancel, "io.github.surakin:/callback?code=a&state=b").is_err());
    }

    #[tokio::test]
    async fn deliver_to_loopback_flow_fails() {
        // A loopback flow has nothing to deliver to; the browser hits the listener.
        let cancel = RedirectCancel::Loopback(dummy_shutdown_handle().await);
        assert!(deliver_to(&cancel, "io.github.surakin:/callback?code=a").is_err());
    }
}

#[cfg(test)]
mod probe_tests {
    #[tokio::test]
    async fn a_failing_metadata_endpoint_does_not_hold_the_sign_in() {
        let (base, _) = crate::client::test_server::serve((502, "{}")).await;
        let started = std::time::Instant::now();
        assert!(!super::supports_oauth(&base).await);
        assert!(started.elapsed() < std::time::Duration::from_secs(30));
    }
}
