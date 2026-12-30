//! Recovery / key backup / Megolm room-key file export+import.
//!
//! Split out of `client.rs` in the modularization refactor; behavior unchanged.

#[cfg(not(test))]
use std::sync::Arc;

#[cfg(not(test))]
use super::ok;
use super::{err, ClientFfi};

#[cfg(test)]
use super::backup_progress_default;

use crate::ffi::{BackupProgress, OpResult};

#[cfg(not(test))]
use std::sync::atomic::Ordering;

/// `OpResult.message` of an `enable_recovery` that stopped at an existing server backup.
pub(crate) const BACKUP_EXISTS: &str = "backup_exists";

impl ClientFfi {
    // -----------------------------------------------------------------------
    // Recovery / key backup (Step 6)
    // -----------------------------------------------------------------------

    /// Returns true when this device is missing the cross-signing / backup
    /// secrets that are already present in server-side secret storage. The
    /// UI surfaces a "Verify this device" banner when this is true.
    #[cfg(not(test))]
    pub fn needs_recovery(&self) -> bool {
        let Some(client) = self.client.as_ref() else {
            return false;
        };
        // `Recovery::state()` is a synchronous observable read; no runtime
        // block_on needed (the previous block_on of an already-ready future
        // added no value and ran on the UI thread).
        use matrix_sdk::encryption::recovery::RecoveryState;
        matches!(
            client.encryption().recovery().state(),
            RecoveryState::Incomplete
        )
    }

    #[cfg(test)]
    pub fn needs_recovery(&self) -> bool {
        false
    }

    /// Returns the current recovery state as a u8:
    /// 0 = Unknown, 1 = Disabled, 2 = Enabled, 3 = Incomplete.
    /// Cheap synchronous read; no block_on needed.
    #[cfg(not(test))]
    pub fn recovery_state(&self) -> u8 {
        let Some(client) = self.client.as_ref() else {
            return 0;
        };
        recovery_state_code(client.encryption().recovery().state())
    }

    #[cfg(test)]
    pub fn recovery_state(&self) -> u8 {
        0
    }

    /// Whether a cross-signing identity already exists for our own user.
    /// Read from the local crypto store only (no network request — see
    /// `Encryption::get_user_identity`). Lets the UI distinguish a truly fresh
    /// account (no identity → safe to bootstrap a new one) from one where
    /// cross-signing was set up on another device and this one can't bootstrap
    /// over the top — it must be verified against the existing identity.
    #[cfg(not(test))]
    pub fn own_identity_exists(&self) -> bool {
        let Some(client) = self.client.clone() else {
            return false;
        };
        self.rt.block_on(async move {
            let Some(uid) = client.user_id().map(|u| u.to_owned()) else {
                return false;
            };
            matches!(
                client.encryption().get_user_identity(&uid).await,
                Ok(Some(_))
            )
        })
    }

    #[cfg(test)]
    pub fn own_identity_exists(&self) -> bool {
        false
    }

    /// Whether this device is currently cross-signed / verified. Synchronous
    /// local read of the matrix-sdk verification state.
    #[cfg(not(test))]
    pub fn device_verified(&self) -> bool {
        let Some(client) = self.client.as_ref() else {
            return false;
        };
        use matrix_sdk::encryption::VerificationState;
        matches!(
            client.encryption().verification_state().next_now(),
            VerificationState::Verified
        )
    }

    #[cfg(test)]
    pub fn device_verified(&self) -> bool {
        false
    }

    /// Whether the cross-signing PRIVATE keys are present in the local store
    /// (i.e. this device created the identity at login, or has since recovered
    /// it). Distinct from `own_identity_exists()`, which only checks the PUBLIC
    /// identity synced from the server. This lets the UI tell a freshly
    /// bootstrapped first device (keys present → Fresh setup) from a foreign
    /// identity created on another device (keys absent → Recover), without
    /// depending on the timing of `verification_state()` flipping to Verified.
    #[cfg(not(test))]
    pub fn have_cross_signing_keys(&self) -> bool {
        let Some(client) = self.client.clone() else {
            return false;
        };
        self.rt.block_on(async move {
            client
                .encryption()
                .cross_signing_status()
                .await
                .is_some_and(|s| s.is_complete())
        })
    }

    #[cfg(test)]
    pub fn have_cross_signing_keys(&self) -> bool {
        false
    }

    /// Whether another of our devices can confirm this one via emoji
    /// verification: signed by our own identity, E2EE-capable, not dehydrated.
    /// Wraps matrix-sdk's `has_devices_to_verify_against`, which runs the
    /// initial `/keys/query` itself — so it answers correctly even while this
    /// device is unverified (`Device::is_verified()` would report every other
    /// device as unverified then) and before the first sync has fetched keys.
    /// Blocks on the network; call from a worker thread.
    #[cfg(not(test))]
    pub fn has_devices_to_verify_against(&self) -> bool {
        let Some(client) = self.client.clone() else {
            return false;
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "encryption/has_devices_to_verify_against".to_string(),
        );
        self.rt.block_on(async move {
            client
                .encryption()
                .has_devices_to_verify_against()
                .await
                .unwrap_or_else(|e| {
                    tracing::warn!("has_devices_to_verify_against: {e}");
                    false
                })
        })
    }

    #[cfg(test)]
    pub fn has_devices_to_verify_against(&self) -> bool {
        false
    }

    /// Unlock the server-side secret storage with the supplied recovery key
    /// (or passphrase), importing the cross-signing private keys and the
    /// backup decryption key into this device. The actual backup download
    /// runs asynchronously; observe `on_backup_progress` for progress.
    #[cfg(not(test))]
    pub fn recover(&self, key_or_passphrase: &str) -> OpResult {
        use matrix_sdk::encryption::{recovery::RecoveryError, secret_storage::SecretStorageError};
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        if key_or_passphrase.trim().is_empty() {
            return err("recovery key or passphrase is empty");
        }
        let key = key_or_passphrase.to_owned();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "recovery/recover".to_string(),
        );
        match self.rt.block_on(async move {
            // Same as enable_recovery: don't race matrix-sdk's login-time
            // cross-signing / backup setup.
            client
                .encryption()
                .wait_for_e2ee_initialization_tasks()
                .await;
            client.encryption().recovery().recover(&key).await
        }) {
            Ok(()) => {
                // Unlike enable_recovery(), recover() has no progress stream, so
                // drive the encryption-setup overlay to its terminal Done step
                // explicitly. Without this the overlay sits on the Progress
                // spinner forever after a successful key import (the shells only
                // wire the error branch). step=4 maps to EnableProgress::Done.
                if let Some(h) = self.handler.as_ref() {
                    {
                        let g = h.lock();
                        g.on_enable_recovery_progress(4, "", 0, 0);
                    }
                }
                ok("")
            }
            Err(RecoveryError::SecretStorage(SecretStorageError::MissingKeyInfo { .. })) => {
                err("No recovery key is configured for this account. \
                 Please verify this device using another signed-in device instead.")
            }
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn recover(&self, _key_or_passphrase: &str) -> OpResult {
        err("not logged in")
    }

    /// Bootstrap cross-signing + key backup for a fresh account.
    /// `passphrase`: empty = generate a random recovery key; non-empty = derive
    /// the key from this passphrase (the raw key is NOT reported via the callback
    /// in that case — `recovery_key` in the Done callback will be empty).
    /// Progress is reported via `on_enable_recovery_progress` before this returns.
    ///
    /// When the server already holds a key backup this device can't use, nothing
    /// is touched: progress step 7 is reported and `backup_exists` returned, so
    /// the UI can ask. Only `replace_existing_backup == true` (the user
    /// confirmed) deletes that backup and retries.
    #[cfg(not(test))]
    pub fn enable_recovery(&self, passphrase: &str, replace_existing_backup: bool) -> OpResult {
        use futures_util::StreamExt as _;
        use matrix_sdk::encryption::recovery::{EnableProgress, RecoveryError};

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let Some(handler) = self.handler.as_ref().map(Arc::clone) else {
            return err("sync not started");
        };
        let passphrase = passphrase.to_owned();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "recovery/enable".to_string(),
        );

        self.rt.block_on(async move {
            // matrix-sdk's own login-time setup (bootstrap cross-signing, then
            // backups and recovery) runs as a background task. Bootstrapping
            // alongside it makes both create an identity: the server keeps one,
            // this device the other, and recovery then stores the wrong one in
            // secret storage. Let it finish first.
            client
                .encryption()
                .wait_for_e2ee_initialization_tasks()
                .await;

            // Make the Fresh path self-contained. The login-time auto-bootstrap
            // of cross-signing can be cancelled (e.g. the session is invalidated
            // server-side while the SQLite write is in flight, surfacing as
            // SQLITE_ABORT), leaving this device without a cross-signing
            // identity — so recovery().enable() would store nothing and the
            // device would never verify. Re-run the bootstrap here, at a stable
            // user-driven moment. It is a no-op when an identity already exists
            // (incl. one set up on another device — that case is routed to the
            // Recover flow, not here). OAuth/OIDC servers permit the initial
            // upload without extra UIA.
            if let Err(e) = client
                .encryption()
                .bootstrap_cross_signing_if_needed(None)
                .await
            {
                // This only does work (and can fail) when no cross-signing
                // identity exists yet — it is a no-op when one is already
                // present. So a failure here means this device has no identity
                // and recovery().enable() would store nothing and report a
                // false success with an unverified device. Abort with the error
                // instead of silently continuing.
                tracing::warn!("enable_recovery: bootstrap_cross_signing failed: {e:?}");
                {
                    let g = handler.lock();
                    g.on_enable_recovery_progress(5, &e.to_string(), 0, 0);
                }
                return err(e.to_string());
            }

            let recovery = client.encryption().recovery();

            // `recovery().enable()` refuses to run when a key backup already
            // exists on the server but is not enabled on this device, returning
            // BackupExistsOnServer. That can be an orphan left by a prior reset
            // or a live backup made by another client; either way it is
            // unreachable from this device, so deleting it needs the user's
            // explicit go-ahead (`replace_existing_backup`).
            let mut deleted_stale_backup = false;

            loop {
                let enable = if passphrase.is_empty() {
                    recovery.enable().wait_for_backups_to_upload()
                } else {
                    recovery
                        .enable()
                        .wait_for_backups_to_upload()
                        .with_passphrase(&passphrase)
                };

                let mut progress_stream = enable.subscribe_to_progress();
                let handler2 = Arc::clone(&handler);
                // Resolves to whether the new key reached the UI.
                let progress_task = tokio::spawn(async move {
                    let mut key_shown = false;
                    while let Some(update) = progress_stream.next().await {
                        // A lagged stream skips items; later ones still matter.
                        let Ok(progress) = update else { continue };
                        let (step, key, bu, tot): (u8, String, u32, u32) = match progress {
                            EnableProgress::Starting => (0, String::new(), 0, 0),
                            EnableProgress::CreatingBackup => (1, String::new(), 0, 0),
                            EnableProgress::CreatingRecoveryKey => (2, String::new(), 0, 0),
                            EnableProgress::BackingUp(ref counts) => (
                                3,
                                String::new(),
                                counts.backed_up as u32,
                                counts.total as u32,
                            ),
                            EnableProgress::RoomKeyUploadError => (6, String::new(), 0, 0),
                            EnableProgress::Done { ref recovery_key } => {
                                key_shown = true;
                                (4, recovery_key.clone(), 0, 0)
                            }
                        };
                        {
                            let g = handler2.lock();
                            g.on_enable_recovery_progress(step, &key, bu, tot);
                        }
                    }
                    key_shown
                });

                match enable.await {
                    Ok(recovery_key) => {
                        if !progress_task.await.unwrap_or(false) {
                            let g = handler.lock();
                            g.on_enable_recovery_progress(4, &recovery_key, 0, 0);
                        }
                        return ok(""); // key delivered via progress step=4
                    }
                    Err(RecoveryError::BackupExistsOnServer) if !replace_existing_backup => {
                        progress_task.abort();
                        let _ = progress_task.await;
                        // Not ours to delete: it may be the only server copy of
                        // the user's room keys (made by another client). Ask.
                        {
                            let g = handler.lock();
                            g.on_enable_recovery_progress(7, "", 0, 0);
                        }
                        return err(BACKUP_EXISTS);
                    }
                    Err(RecoveryError::BackupExistsOnServer) if !deleted_stale_backup => {
                        progress_task.abort();
                        let _ = progress_task.await;
                        // The user confirmed replacing it: delete the server
                        // backup, then retry enable().
                        if let Err(e) = client.encryption().backups().disable_and_delete().await {
                            {
                                let g = handler.lock();
                                g.on_enable_recovery_progress(5, &e.to_string(), 0, 0);
                            }
                            return err(e.to_string());
                        }
                        deleted_stale_backup = true;
                        // loop and retry once
                    }
                    Err(e) => {
                        // The stream ends with the call. A failure after the
                        // key was shown (a late state refresh) must not replace
                        // the screen holding it.
                        if progress_task.await.unwrap_or(false) {
                            tracing::warn!("recovery enabled, but then: {e}");
                            return ok("");
                        }
                        {
                            let g = handler.lock();
                            g.on_enable_recovery_progress(5, &e.to_string(), 0, 0);
                        }
                        return err(e.to_string());
                    }
                }
            }
        })
    }

    /// Turn recovery off (matrix-sdk `Recovery::disable`): stop and delete the
    /// key backup, clear secret storage, and mark backup as not to be
    /// re-enabled automatically.
    #[cfg(not(test))]
    pub fn disable_recovery(&self) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "recovery/disable".to_string(),
        );
        match self.rt.block_on(async move {
            // Same as enable_recovery: don't race matrix-sdk's login-time setup.
            client
                .encryption()
                .wait_for_e2ee_initialization_tasks()
                .await;
            client.encryption().recovery().disable().await
        }) {
            Ok(()) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn disable_recovery(&self) -> OpResult {
        err("not logged in")
    }

    /// Whether the user turned key backup off for the account, from any
    /// client: 0 = no, 1 = yes, 2 = couldn't tell (network error, not logged
    /// in). Reads the account data from the server, not the sync cache.
    #[cfg(not(test))]
    pub fn backup_disabled_by_user(&self) -> u8 {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use serde_json::Value;

        let Some(client) = self.client.clone() else {
            return 2;
        };
        self.rt.block_on(async move {
            let fetch = |ty: &'static str| {
                let client = client.clone();
                async move {
                    let raw = client
                        .account()
                        .fetch_account_data(GlobalAccountDataEventType::from(ty))
                        .await?;
                    Ok::<_, matrix_sdk::Error>(
                        raw.and_then(|r| serde_json::from_str::<Value>(r.json().get()).ok()),
                    )
                }
            };
            let Ok(key_backup) = fetch("m.key_backup").await else {
                return 2;
            };
            let legacy = if key_backup.is_none() {
                match fetch("m.org.matrix.custom.backup_disabled").await {
                    Ok(v) => v,
                    Err(_) => return 2,
                }
            } else {
                None
            };
            u8::from(backup_marked_disabled(key_backup.as_ref(), legacy.as_ref()))
        })
    }

    #[cfg(test)]
    pub fn backup_disabled_by_user(&self) -> u8 {
        2
    }

    #[cfg(test)]
    pub fn enable_recovery(&self, _passphrase: &str, _replace_existing_backup: bool) -> OpResult {
        err("not logged in")
    }

    /// Snapshot of the current backup state plus the running imported-key
    /// counter. Cheap; reads atomic state populated by the watcher task.
    #[cfg(not(test))]
    pub fn backup_state(&self) -> BackupProgress {
        BackupProgress {
            state: self.backup_state_code.load(Ordering::Relaxed),
            imported_keys: self.imported_keys.load(Ordering::Relaxed),
            total_keys: 0,
        }
    }

    #[cfg(test)]
    pub fn backup_state(&self) -> BackupProgress {
        backup_progress_default()
    }

    // -----------------------------------------------------------------------
    // Room key file export / import (Megolm export format)
    // -----------------------------------------------------------------------

    /// Export all Megolm room keys to the passphrase-encrypted file at
    /// `path`. The output uses the standard Matrix key-export format so the
    /// file can be imported by any compatible Matrix client.
    #[cfg(not(test))]
    pub fn export_room_keys(&self, path: &str, passphrase: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        if passphrase.is_empty() {
            return err("passphrase must not be empty");
        }
        let path_buf = std::path::PathBuf::from(path);
        let pass = passphrase.to_owned();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "recovery/export_room_keys".to_string(),
        );
        match self.rt.block_on(async move {
            client
                .encryption()
                .export_room_keys(path_buf, &pass, |_| true)
                .await
        }) {
            Ok(()) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn export_room_keys(&self, _path: &str, _passphrase: &str) -> OpResult {
        err("not logged in")
    }

    /// Import Megolm room keys from the passphrase-encrypted file at `path`.
    /// Returns an error string on failure (wrong passphrase, bad file, etc.).
    #[cfg(not(test))]
    pub fn import_room_keys(&self, path: &str, passphrase: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let path_buf = std::path::PathBuf::from(path);
        let pass = passphrase.to_owned();
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "recovery/import_room_keys".to_string(),
        );
        match self
            .rt
            .block_on(async move { client.encryption().import_room_keys(path_buf, &pass).await })
        {
            Ok(_) => ok(""),
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn import_room_keys(&self, _path: &str, _passphrase: &str) -> OpResult {
        err("not logged in")
    }
}

/// The FFI encoding of a [`RecoveryState`] shared by `recovery_state()` and the
/// `on_recovery_state_changed` watcher: 0 = Unknown, 1 = Disabled,
/// 2 = Enabled, 3 = Incomplete.
pub(super) fn recovery_state_code(state: matrix_sdk::encryption::recovery::RecoveryState) -> u8 {
    use matrix_sdk::encryption::recovery::RecoveryState;
    match state {
        RecoveryState::Unknown => 0,
        RecoveryState::Disabled => 1,
        RecoveryState::Enabled => 2,
        RecoveryState::Incomplete => 3,
    }
}

/// matrix-sdk's rule for "backup turned off at the account level"
/// (`Recovery::are_backups_marked_as_disabled`): `m.key_backup`'s `enabled`
/// when that event exists, else the unstable
/// `m.org.matrix.custom.backup_disabled`'s `disabled`. Unreadable content
/// counts as not disabled, as there.
pub(crate) fn backup_marked_disabled(
    key_backup: Option<&serde_json::Value>,
    legacy: Option<&serde_json::Value>,
) -> bool {
    if let Some(v) = key_backup {
        return v
            .get("enabled")
            .and_then(serde_json::Value::as_bool)
            .map(|e| !e)
            .unwrap_or(false);
    }
    legacy
        .and_then(|v| v.get("disabled"))
        .and_then(serde_json::Value::as_bool)
        .unwrap_or(false)
}

#[cfg(test)]
mod backup_marked_disabled_tests {
    use super::backup_marked_disabled;
    use serde_json::json;

    #[test]
    fn stable_event_decides_when_present() {
        assert!(backup_marked_disabled(
            Some(&json!({"enabled": false})),
            None
        ));
        assert!(!backup_marked_disabled(
            Some(&json!({"enabled": true})),
            None
        ));
        // The stable event wins over the unstable one.
        assert!(!backup_marked_disabled(
            Some(&json!({"enabled": true})),
            Some(&json!({"disabled": true}))
        ));
    }

    #[test]
    fn unstable_event_is_the_fallback() {
        assert!(backup_marked_disabled(
            None,
            Some(&json!({"disabled": true}))
        ));
        assert!(!backup_marked_disabled(
            None,
            Some(&json!({"disabled": false}))
        ));
        assert!(!backup_marked_disabled(None, None));
    }

    #[test]
    fn unreadable_content_is_not_disabled() {
        assert!(!backup_marked_disabled(Some(&json!({})), None));
        assert!(!backup_marked_disabled(
            Some(&json!({"enabled": "no"})),
            None
        ));
    }
}

#[cfg(test)]
mod recovery_state_code_tests {
    use super::recovery_state_code;
    use matrix_sdk::encryption::recovery::RecoveryState;

    #[test]
    fn codes_match_the_ui_contract() {
        assert_eq!(recovery_state_code(RecoveryState::Unknown), 0);
        assert_eq!(recovery_state_code(RecoveryState::Disabled), 1);
        assert_eq!(recovery_state_code(RecoveryState::Enabled), 2);
        assert_eq!(recovery_state_code(RecoveryState::Incomplete), 3);
    }
}
