//! Cross-signing identity reset — Element's "Reset cryptographic identity".
//!
//! Resets the user's cross-signing keys via matrix-sdk's
//! `Encryption::reset_cross_signing`. On the app's OAuth/OIDC homeservers the
//! reset must be approved by the user in a browser: `reset_cross_signing`
//! returns a handle whose `auth_type()` is `OAuth { approval_url }`. The UI
//! opens that URL and the SDK polls the server (up to ~2 minutes) until the
//! user approves. Password accounts get `needs_password` instead, and finish
//! with `reset_crypto_identity_with_password`; SSO accounts approve on the
//! homeserver's fallback page. That poll runs as a spawned task — NOT a blocking FFI call —
//! so a concurrent `cancel_reset_crypto_identity` isn't stuck behind the C++
//! wrapper mutex (`MUT_FFI`) that each FFI call holds for its duration.

#[cfg(not(test))]
use std::sync::Arc;

#[cfg(not(test))]
use super::{err, ok, ClientFfi, SendHandler};
#[cfg(not(test))]
use crate::ffi::{CryptoResetBegin, OpResult};
#[cfg(not(test))]
use matrix_sdk::ruma::api::client::uiaa;

#[cfg(not(test))]
impl ClientFfi {
    pub fn begin_reset_crypto_identity(&mut self) -> CryptoResetBegin {
        use matrix_sdk::encryption::CrossSigningResetAuthType;

        let fail = |message: String| CryptoResetBegin {
            ok: false,
            message,
            needs_approval: false,
            approval_url: String::new(),
            needs_password: false,
        };

        let Some(client) = self.client.clone() else {
            return fail("not logged in".into());
        };
        let Some(handler) = self.handler.as_ref().map(Arc::clone) else {
            return fail("sync not started".into());
        };

        // Drop any handle left over from a previous (abandoned) attempt.
        self.crypto_reset_handle = None;

        let _in_flight = self.in_flight_guard("crypto-reset");
        let client_for_reset = client.clone();
        let handle = match self
            .rt
            .block_on(async move { client_for_reset.encryption().reset_cross_signing().await })
        {
            // Reset completed immediately with no further auth required.
            Ok(None) => {
                return CryptoResetBegin {
                    ok: true,
                    message: String::new(),
                    needs_approval: false,
                    approval_url: String::new(),
                    needs_password: false,
                }
            }
            Ok(Some(h)) => h,
            Err(e) => return fail(e.to_string()),
        };

        let (approval_url, auth_data) = match handle.auth_type() {
            CrossSigningResetAuthType::OAuth(info) => {
                (info.approval_url.to_string(), info.as_auth_data())
            }
            CrossSigningResetAuthType::Uiaa(info) => {
                match super::uia::method_for(info.auth_info()) {
                    super::uia::UiaMethod::Password => {
                        self.crypto_reset_handle = Some(Arc::new(handle));
                        return CryptoResetBegin {
                            ok: true,
                            message: String::new(),
                            needs_approval: false,
                            approval_url: String::new(),
                            needs_password: true,
                        };
                    }
                    super::uia::UiaMethod::Fallback(stage) => {
                        let session = info.session().to_owned();
                        let url = super::build_uia_fallback_url(
                            client.homeserver().as_str(),
                            &stage,
                            &session,
                        );
                        let ack = uiaa::FallbackAcknowledgement::new(session);
                        (url, uiaa::AuthData::FallbackAcknowledgement(ack))
                    }
                }
            }
        };

        let handle = Arc::new(handle);
        self.crypto_reset_handle = Some(Arc::clone(&handle));

        // Poll for the user's browser approval off the FFI mutex.
        self.spawn_reset_auth(handle, auth_data, handler);

        CryptoResetBegin {
            ok: true,
            message: String::new(),
            needs_approval: true,
            approval_url,
            needs_password: false,
        }
    }

    pub fn reset_crypto_identity_with_password(&mut self, password: &str) -> OpResult {
        use matrix_sdk::encryption::CrossSigningResetAuthType;

        let Some(client) = self.client.as_ref() else {
            return err("not logged in");
        };
        let Some(user) = client.user_id().map(|u| u.to_string()) else {
            return err("not logged in");
        };
        let Some(handler) = self.handler.as_ref().map(Arc::clone) else {
            return err("sync not started");
        };
        let Some(handle) = self.crypto_reset_handle.as_ref().map(Arc::clone) else {
            return err("no identity reset is pending");
        };
        let CrossSigningResetAuthType::Uiaa(info) = handle.auth_type() else {
            return err("the pending reset doesn't take a password");
        };
        let auth = info.as_password_auth_data(
            uiaa::UserIdentifier::Matrix(uiaa::MatrixUserIdentifier::new(user)),
            password.to_owned(),
        );
        self.spawn_reset_auth(handle, auth, handler);
        ok("")
    }

    fn spawn_reset_auth(
        &self,
        handle: Arc<matrix_sdk::encryption::CrossSigningResetHandle>,
        auth: uiaa::AuthData,
        handler: Arc<parking_lot::Mutex<SendHandler>>,
    ) {
        self.rt.spawn(async move {
            let res = handle.auth(auth).await;
            let g = handler.lock();
            match res {
                Ok(true) => g.on_crypto_reset_result(true, ""),
                Ok(false) => {
                    g.on_crypto_reset_result(false, &crate::client::text_code("reset_cancelled"))
                }
                Err(e) => g.on_crypto_reset_result(false, &e.to_string()),
            }
        });
    }

    pub fn cancel_reset_crypto_identity(&mut self) {
        if let Some(handle) = self.crypto_reset_handle.take() {
            self.rt.block_on(async move { handle.cancel().await });
        }
    }
}
