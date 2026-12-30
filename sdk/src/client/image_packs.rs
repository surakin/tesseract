//! MSC2545 image-pack listings, favourites, and personal-pack mutations.
//!
//! `send_sticker` / `send_thread_sticker` remain in `mod.rs` for now —
//! they belong to a future `send.rs` extraction.
//!
//! Split out of `client/mod.rs` in the modularization refactor; behavior unchanged.

use crate::ffi::OpResult;

#[cfg(not(test))]
use super::{err, ok, ClientFfi};
#[cfg(test)]
use super::{err, ClientFfi};

#[cfg(not(test))]
use std::sync::Arc;

impl ClientFfi {
    // -----------------------------------------------------------------------
    // MSC2545 image packs (Step 8)
    // -----------------------------------------------------------------------

    /// Snapshot of every MSC2545 image pack the client currently knows about.
    /// Reads the in-memory `image_packs` cache populated by the sync watcher
    /// and the explicit `refresh_image_packs_async` rebuilds; no network
    /// roundtrip.
    #[cfg(not(test))]
    pub fn list_image_packs(&self) -> Vec<crate::ffi::ImagePackFfi> {
        let cache = self.image_packs.lock();
        cache
            .iter()
            .map(|p| crate::ffi::ImagePackFfi {
                id: p.id.clone(),
                display_name: p.display_name.clone(),
                avatar_url: p.avatar_url.clone(),
                attribution: p.attribution.clone(),
                usage_mask: p.usage,
                source_kind: p.source_kind().to_owned(),
                source_room: p.source_room().to_owned(),
                source_state_key: p.source_state_key().to_owned(),
                is_subscribed: p.is_subscribed,
                covered_by: p.covered_by.clone(),
            })
            .collect()
    }

    #[cfg(test)]
    pub fn list_image_packs(&self) -> Vec<crate::ffi::ImagePackFfi> {
        Vec::new()
    }

    /// Every room-sourced MSC2545 pack known so far, for the "Known Packs"
    /// settings page (browse rooms with a pack, subscribe/unsubscribe). A
    /// fast local read — no network I/O: rooms are discovered lazily as the
    /// user visits them (or as soon as they're in `m.image_pack.rooms` /
    /// `im.ponies.emote_rooms`, prefilled at session start), and each
    /// discovery persists to the `room_image_pack_cache` table in
    /// `app_cache.db` via `rebuild_image_packs`. `is_subscribed` is
    /// recomputed fresh from live account data on every call since it can
    /// change independently of whether a room still has a pack.
    #[cfg(not(test))]
    pub fn list_known_room_packs(&self) -> Vec<crate::ffi::ImagePackFfi> {
        let cached = {
            let db = self.app_cache_db.lock();
            db.as_ref()
                .map(super::backfill::read_known_room_packs)
                .unwrap_or_default()
        };
        let Some(client) = self.client.clone() else {
            return Vec::new();
        };
        let legacy_compat = self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed);
        let subscribed_set = self
            .rt
            .block_on(super::collect_subscribed_room_refs(&client, legacy_compat));
        cached
            .into_iter()
            .map(|(room_id, state_key, display_name)| {
                let is_subscribed = subscribed_set.contains(&(room_id.clone(), state_key.clone()));
                let id = crate::image_packs::pack_id_for(&crate::image_packs::PackSource::Room {
                    room_id: room_id.clone(),
                    state_key: state_key.clone(),
                });
                crate::ffi::ImagePackFfi {
                    id,
                    display_name,
                    avatar_url: String::new(),
                    attribution: String::new(),
                    usage_mask: crate::image_packs::USAGE_ANY,
                    source_kind: "room".to_owned(),
                    source_room: room_id,
                    source_state_key: state_key,
                    is_subscribed,
                    covered_by: Vec::new(),
                }
            })
            .collect()
    }

    #[cfg(test)]
    pub fn list_known_room_packs(&self) -> Vec<crate::ffi::ImagePackFfi> {
        Vec::new()
    }

    /// Return every entry in `pack_id` whose usage mask intersects
    /// `usage_filter` ("sticker" | "emoticon" | "any" — anything else is
    /// treated as "any"). When `pack_id` doesn't exist, returns empty.
    #[cfg(not(test))]
    pub fn list_pack_images(
        &self,
        pack_id: &str,
        usage_filter: &str,
    ) -> Vec<crate::ffi::ImageEntryFfi> {
        let needed = match usage_filter {
            "sticker" => crate::image_packs::USAGE_STICKER,
            "emoticon" => crate::image_packs::USAGE_EMOTICON,
            _ => crate::image_packs::USAGE_ANY,
        };
        let cache = self.image_packs.lock();
        let Some(pack) = cache.iter().find(|p| p.id == pack_id) else {
            return Vec::new();
        };
        pack.images
            .iter()
            .filter(|e| e.usage & needed != 0)
            .map(|e| image_entry_to_ffi(&pack.id, e))
            .collect()
    }

    #[cfg(test)]
    pub fn list_pack_images(
        &self,
        _pack_id: &str,
        _usage_filter: &str,
    ) -> Vec<crate::ffi::ImageEntryFfi> {
        Vec::new()
    }

    /// Flatten every favourite-marked entry across all packs. Sticker-usage
    /// only (Favorites tab is sticker-specific).
    #[cfg(not(test))]
    pub fn list_favorite_stickers(&self) -> Vec<crate::ffi::ImageEntryFfi> {
        let cache = self.image_packs.lock();
        let mut out = Vec::new();
        for pack in cache.iter() {
            for e in &pack.images {
                if e.favorite && (e.usage & crate::image_packs::USAGE_STICKER != 0) {
                    out.push(image_entry_to_ffi(&pack.id, e));
                }
            }
        }
        out
    }

    #[cfg(test)]
    pub fn list_favorite_stickers(&self) -> Vec<crate::ffi::ImageEntryFfi> {
        Vec::new()
    }

    /// Add a sticker to the user's MSC2545 personal pack
    /// (`im.ponies.user_emotes`). Reads the current content (creating an
    /// empty object on first use), inserts the new entry under a
    /// collision-free shortcode derived from `shortcode` or `body`, writes
    /// the result back via `set_account_data_raw`, then triggers a local
    /// cache rebuild.
    #[cfg(not(test))]
    pub fn save_sticker_to_user_pack(
        &self,
        shortcode: &str,
        body: &str,
        image_url: &str,
        info_json: &str,
    ) -> OpResult {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use matrix_sdk::ruma::serde::Raw;
        use serde_json::Value;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        if !self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed)
        {
            return err(&crate::client::text_code::text_code(
                "personal_pack_disabled",
            ));
        }

        if image_url.is_empty() {
            return err("image_url is empty");
        }
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/save".to_string(),
        );
        // Encrypted sticker events serialise the full MediaSource as JSON.
        // Decrypt and re-upload as unencrypted media so the saved pack entry
        // is viewable by any client without the original encryption key.
        let image_url_owned;
        // First 8 chars of the original encrypted media ID, used as a
        // collision-resistant shortcode base when body is empty.
        let mut encrypted_media_id: Option<String> = None;
        let mut republished_info: Option<String> = None;
        let image_url = if image_url.starts_with('{') {
            use matrix_sdk::media::{MediaFormat, MediaRequestParameters};
            use matrix_sdk::ruma::events::room::MediaSource;
            let ms: MediaSource = match serde_json::from_str(image_url) {
                Ok(v) => v,
                Err(_) => return err("image_url is not a valid mxc:// uri"),
            };
            match ms {
                MediaSource::Plain(uri) => {
                    image_url_owned = uri.to_string();
                }
                MediaSource::Encrypted(file) => {
                    // Refuse an oversized one before fetching it, going by what
                    // the sender declared.
                    let declared = serde_json::from_str::<Value>(info_json)
                        .ok()
                        .and_then(|v| v.get("size")?.as_u64());
                    if declared.is_some_and(|n| n > super::media::MAX_MEDIA_BYTES as u64) {
                        return err(crate::client::text_code("sticker_too_large"));
                    }
                    encrypted_media_id = Some(
                        file.url
                            .as_str()
                            .rsplit('/')
                            .next()
                            .unwrap_or("")
                            .chars()
                            .take(8)
                            .collect(),
                    );

                    let client_dl = client.clone();
                    let download = self.block_on_cancellable(async move {
                        let request = MediaRequestParameters {
                            source: serde_json::from_str(image_url).unwrap(),
                            format: MediaFormat::File,
                        };
                        tokio::time::timeout(
                            std::time::Duration::from_secs(60),
                            super::media::get_media_capped(
                                &client_dl,
                                &request,
                                true,
                                super::media::MAX_MEDIA_BYTES,
                            ),
                        )
                        .await
                    });
                    let bytes = match download {
                        Some(Ok(Some(Ok(b)))) => b,
                        Some(Ok(Some(Err(e)))) => {
                            return err(crate::client::text_code_arg("sticker_download_failed", e))
                        }
                        Some(Ok(None)) => {
                            return err(crate::client::text_code("sticker_too_large"))
                        }
                        Some(Err(_)) => {
                            return err(crate::client::text_code("sticker_download_timeout"))
                        }
                        None => return err("shutting down"),
                    };
                    // The bytes are re-uploaded in plaintext, so cap them and check
                    // what they are, rather than trusting the sender's mimetype.
                    // A cached copy skips the download's own cap.
                    if bytes.len() > super::media::MAX_MEDIA_BYTES {
                        return err(crate::client::text_code("sticker_too_large"));
                    }
                    let sniffed = match infer::get(&bytes) {
                        Some(kind) if kind.mime_type().starts_with("image/") => {
                            kind.mime_type().to_owned()
                        }
                        _ => return err(crate::client::text_code("sticker_not_image")),
                    };
                    let mime: mime::Mime = match sniffed.parse() {
                        Ok(m) => m,
                        Err(_) => return err(crate::client::text_code("sticker_not_image")),
                    };

                    republished_info = Some(crate::image_packs::republished_sticker_info(
                        info_json,
                        mime.essence_str(),
                        bytes.len(),
                    ));

                    let client_ul = client.clone();
                    let upload = self.block_on_cancellable(async move {
                        client_ul.media().upload(&mime, bytes, None).await
                    });
                    let response = match upload {
                        Some(Ok(r)) => r,
                        Some(Err(e)) => {
                            return err(crate::client::text_code_arg("sticker_upload_failed", e))
                        }
                        None => return err("shutting down"),
                    };
                    image_url_owned = response.content_uri.to_string();
                }
            }
            image_url_owned.as_str()
        } else {
            image_url
        };
        let uri = matrix_sdk::ruma::OwnedMxcUri::from(image_url);
        if !uri.is_valid() {
            return err("image_url is not a valid mxc:// uri");
        }

        // Hold the account-data lock across the whole read→modify→write so a
        // concurrent toggle_favorite / save cannot clobber this change.
        let _ad_guard = {
            let l = Arc::clone(&self.account_data_lock);
            self.rt.block_on(async move { l.lock_owned().await })
        };

        let current_content: Value = match self.rt.block_on(account_data_for_edit(
            &client,
            crate::image_packs::TYPE_USER_PACK,
        )) {
            Ok(Some(v)) => v,
            Ok(None) => Value::Object(serde_json::Map::new()),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };

        // Compute final shortcode (collision-free) against the existing
        // images map so re-saving the same sticker doesn't shadow a
        // pre-existing entry.
        let existing_images = current_content
            .get("images")
            .and_then(Value::as_object)
            .cloned()
            .unwrap_or_default();

        // For encrypted stickers, derive a deterministic shortcode base from
        // the network name (fi.mau.bridged_sticker.network in info_json) and
        // the first 8 chars of the original encrypted media ID, e.g.
        // "whatsapp_fa96dd5e".  The same sticker always produces the same
        // base, so we can use it as a duplicate key alongside the mxc URL.
        let derived_base: Option<String> = encrypted_media_id.as_deref().map(|media_id| {
            let network = serde_json::from_str::<Value>(info_json).ok().and_then(|v| {
                v.get("fi.mau.bridged_sticker")?
                    .get("network")?
                    .as_str()
                    .map(str::to_owned)
            });
            match network {
                Some(n) => format!("{n}_{media_id}"),
                None => media_id.to_owned(),
            }
        });

        // Already saved? Check by shortcode base (encrypted re-upload gives a
        // new mxc URI each time) and by mxc URL as fallback.
        let already_saved = derived_base
            .as_deref()
            .map(|b| existing_images.contains_key(b))
            .unwrap_or(false)
            || crate::image_packs::pack_contains_url(&current_content, image_url);
        if already_saved {
            self.update_user_pack_in_cache(&current_content);
            return ok("");
        }

        let base = derived_base.as_deref().unwrap_or(if shortcode.is_empty() {
            body
        } else {
            shortcode
        });
        let final_shortcode = crate::image_packs::suggest_shortcode(base, &existing_images);

        let new_content = crate::image_packs::upsert_image_into_user_pack(
            current_content,
            &final_shortcode,
            image_url,
            body,
            republished_info.as_deref().unwrap_or(info_json),
            None,
            "Saved Stickers",
        );

        let raw = match Raw::new(&new_content) {
            Ok(r) => r.cast_unchecked(),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };

        let client_for_write = client.clone();
        let ev_type_for_write =
            GlobalAccountDataEventType::from(crate::image_packs::TYPE_USER_PACK);
        let write_result = self.rt.block_on(async move {
            client_for_write
                .account()
                .set_account_data_raw(ev_type_for_write, raw)
                .await
        });

        match write_result {
            Ok(_) => {
                // Set the pending flag BEFORE updating the cache so the sync
                // watcher cannot observe updated-cache + pending=false in between.
                self.user_pack_write_pending
                    .store(true, std::sync::atomic::Ordering::Release);
                // Directly update the in-memory cache from the new_content we
                // already have — the state store won't reflect the write until
                // the next sync cycle, so rebuild_image_packs would read stale
                // data if we called refresh_image_packs_blocking here.
                self.update_user_pack_in_cache(&new_content);
                ok("")
            }
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn save_sticker_to_user_pack(
        &self,
        _shortcode: &str,
        _body: &str,
        _image_url: &str,
        _info_json: &str,
    ) -> OpResult {
        err("not logged in")
    }

    #[cfg(not(test))]
    pub fn user_pack_has_sticker(&self, image_url: &str, info_json: &str) -> bool {
        if image_url.is_empty() {
            return false;
        }
        let cache = self.image_packs.lock();
        // For encrypted stickers, image_url is a JSON-encoded MediaSource.
        // Derive the same deterministic shortcode base that save_sticker_to_user_pack
        // uses so the lookup matches even though the re-uploaded mxc URI differs.
        if image_url.starts_with('{') {
            use matrix_sdk::ruma::events::room::MediaSource;
            if let Ok(MediaSource::Encrypted(file)) = serde_json::from_str::<MediaSource>(image_url)
            {
                let encrypted_media_id: String = file
                    .url
                    .as_str()
                    .rsplit('/')
                    .next()
                    .unwrap_or("")
                    .chars()
                    .take(8)
                    .collect();
                let network = serde_json::from_str::<serde_json::Value>(info_json)
                    .ok()
                    .and_then(|v| {
                        v.get("fi.mau.bridged_sticker")?
                            .get("network")?
                            .as_str()
                            .map(str::to_owned)
                    });
                let derived_base = match network {
                    Some(n) => format!("{n}_{encrypted_media_id}"),
                    None => encrypted_media_id,
                };
                return cache
                    .iter()
                    .filter(|p| matches!(p.source, crate::image_packs::PackSource::User))
                    .flat_map(|p| p.images.iter())
                    .any(|e| e.shortcode == derived_base);
            }
        }
        cache
            .iter()
            .filter(|p| matches!(p.source, crate::image_packs::PackSource::User))
            .flat_map(|p| p.images.iter())
            .any(|e| e.url == image_url)
    }

    #[cfg(test)]
    pub fn user_pack_has_sticker(&self, _image_url: &str, _info_json: &str) -> bool {
        false
    }

    #[cfg(not(test))]
    pub fn toggle_favorite_sticker(&self, image_url: &str) -> OpResult {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use matrix_sdk::ruma::serde::Raw;
        use serde_json::Value;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        if !self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed)
        {
            return err(&crate::client::text_code::text_code(
                "personal_pack_disabled",
            ));
        }
        if image_url.is_empty() {
            return err("image_url is empty");
        }
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/fetch".to_string(),
        );

        // Hold the account-data lock across the whole read→modify→write so a
        // concurrent save / favorite toggle cannot clobber this change.
        let _ad_guard = {
            let l = Arc::clone(&self.account_data_lock);
            self.rt.block_on(async move { l.lock_owned().await })
        };

        let current: Value = match self.rt.block_on(account_data_for_edit(
            &client,
            crate::image_packs::TYPE_USER_PACK,
        )) {
            Ok(Some(v)) => v,
            Ok(None) => return err(crate::client::text_code("sticker_not_saved")),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };

        let (new_content, _new_state) =
            crate::image_packs::toggle_favorite_in_user_pack(current, image_url);

        let raw = match Raw::new(&new_content) {
            Ok(r) => r.cast_unchecked(),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };
        let client_for_write = client.clone();
        let ev_type_for_write =
            GlobalAccountDataEventType::from(crate::image_packs::TYPE_USER_PACK);
        let write_result = self.rt.block_on(async move {
            client_for_write
                .account()
                .set_account_data_raw(ev_type_for_write, raw)
                .await
        });

        match write_result {
            Ok(_) => {
                self.user_pack_write_pending
                    .store(true, std::sync::atomic::Ordering::Release);
                self.update_user_pack_in_cache(&new_content);
                ok("")
            }
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn toggle_favorite_sticker(&self, _image_url: &str) -> OpResult {
        err("not logged in")
    }

    /// Write the personal pack as the editor staged it, in one update. Every
    /// image must already be an `mxc://` URI.
    #[cfg(not(test))]
    pub fn save_user_pack(
        &self,
        images: Vec<crate::ffi::PackImageInputFfi>,
        removed_urls: Vec<String>,
    ) -> OpResult {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use matrix_sdk::ruma::serde::Raw;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        if !self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed)
        {
            return err(&crate::client::text_code::text_code(
                "personal_pack_disabled",
            ));
        }
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/save_user_pack".to_string(),
        );
        let _ad_guard = {
            let l = Arc::clone(&self.account_data_lock);
            self.rt.block_on(async move { l.lock_owned().await })
        };
        let current = match self.rt.block_on(account_data_for_edit(
            &client,
            crate::image_packs::TYPE_USER_PACK,
        )) {
            Ok(v) => v,
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };
        let images: Vec<crate::image_packs::PackImageEdit> = images
            .into_iter()
            .map(|img| crate::image_packs::PackImageEdit {
                shortcode: img.shortcode,
                url: img.url,
                body: img.body,
                info_json: img.info_json,
            })
            .collect();
        let new_content =
            crate::image_packs::build_user_pack_content(current, &images, &removed_urls);
        let raw = match Raw::new(&new_content) {
            Ok(r) => r.cast_unchecked(),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };
        let client_for_write = client.clone();
        let ev_type = GlobalAccountDataEventType::from(crate::image_packs::TYPE_USER_PACK);
        match self.rt.block_on(async move {
            client_for_write
                .account()
                .set_account_data_raw(ev_type, raw)
                .await
        }) {
            Ok(_) => {
                self.user_pack_write_pending
                    .store(true, std::sync::atomic::Ordering::Release);
                self.update_user_pack_in_cache(&new_content);
                ok("")
            }
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn save_user_pack(
        &self,
        _images: Vec<crate::ffi::PackImageInputFfi>,
        _removed_urls: Vec<String>,
    ) -> OpResult {
        err("not logged in")
    }

    /// Remove `shortcode` from the user's personal pack
    /// (`im.ponies.user_emotes`). No-op (ok:true) if the shortcode doesn't
    /// exist. Same read→modify→write skeleton as `save_sticker_to_user_pack`.
    #[cfg(not(test))]
    pub fn remove_user_pack_image(&self, shortcode: &str) -> OpResult {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use matrix_sdk::ruma::serde::Raw;
        use serde_json::Value;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        if !self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed)
        {
            return err(&crate::client::text_code::text_code(
                "personal_pack_disabled",
            ));
        }
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/remove".to_string(),
        );

        let _ad_guard = {
            let l = Arc::clone(&self.account_data_lock);
            self.rt.block_on(async move { l.lock_owned().await })
        };

        let current: Value = match self.rt.block_on(account_data_for_edit(
            &client,
            crate::image_packs::TYPE_USER_PACK,
        )) {
            Ok(Some(v)) => v,
            Ok(None) => return ok(""),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };

        let new_content = crate::image_packs::remove_image_from_user_pack(current, shortcode);

        let raw = match Raw::new(&new_content) {
            Ok(r) => r.cast_unchecked(),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };
        let client_for_write = client.clone();
        let ev_type_for_write =
            GlobalAccountDataEventType::from(crate::image_packs::TYPE_USER_PACK);
        let write_result = self.rt.block_on(async move {
            client_for_write
                .account()
                .set_account_data_raw(ev_type_for_write, raw)
                .await
        });

        match write_result {
            Ok(_) => {
                self.user_pack_write_pending
                    .store(true, std::sync::atomic::Ordering::Release);
                self.update_user_pack_in_cache(&new_content);
                ok("")
            }
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn remove_user_pack_image(&self, _shortcode: &str) -> OpResult {
        err("not logged in")
    }

    /// Rename `old_shortcode` to `new_shortcode` in the user's personal pack.
    /// If `new_shortcode` collides with an existing entry, a numeric suffix
    /// is appended (mirrors `save_sticker_to_user_pack`'s collision
    /// handling); the resolved shortcode is reported in the result message
    /// on success so the caller can tell whether a suffix was applied.
    #[cfg(not(test))]
    pub fn rename_user_pack_image(&self, old_shortcode: &str, new_shortcode: &str) -> OpResult {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use matrix_sdk::ruma::serde::Raw;
        use serde_json::Value;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        if !self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed)
        {
            return err(&crate::client::text_code::text_code(
                "personal_pack_disabled",
            ));
        }
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/rename".to_string(),
        );

        let _ad_guard = {
            let l = Arc::clone(&self.account_data_lock);
            self.rt.block_on(async move { l.lock_owned().await })
        };

        let current: Value = match self.rt.block_on(account_data_for_edit(
            &client,
            crate::image_packs::TYPE_USER_PACK,
        )) {
            Ok(Some(v)) => v,
            Ok(None) => return err(crate::client::text_code("shortcode_missing")),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };

        let (new_content, applied_shortcode) =
            crate::image_packs::rename_image_in_user_pack(current, old_shortcode, new_shortcode);
        if applied_shortcode == old_shortcode && old_shortcode != new_shortcode {
            return err(crate::client::text_code("shortcode_missing"));
        }

        let raw = match Raw::new(&new_content) {
            Ok(r) => r.cast_unchecked(),
            Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
        };
        let client_for_write = client.clone();
        let ev_type_for_write =
            GlobalAccountDataEventType::from(crate::image_packs::TYPE_USER_PACK);
        let write_result = self.rt.block_on(async move {
            client_for_write
                .account()
                .set_account_data_raw(ev_type_for_write, raw)
                .await
        });

        match write_result {
            Ok(_) => {
                self.user_pack_write_pending
                    .store(true, std::sync::atomic::Ordering::Release);
                self.update_user_pack_in_cache(&new_content);
                ok(applied_shortcode)
            }
            Err(e) => err(e.to_string()),
        }
    }

    #[cfg(test)]
    pub fn rename_user_pack_image(&self, _old_shortcode: &str, _new_shortcode: &str) -> OpResult {
        err("not logged in")
    }

    /// Explicitly subscribe/unsubscribe `(room_id, state_key)`'s image pack
    /// via the user's `m.image_pack.rooms` / `im.ponies.emote_rooms` account
    /// data (dual-written — both event types are read, modified, and written
    /// independently so a partially-migrated account never loses the other
    /// copy's entries). Forces a synchronous aggregator rebuild before
    /// returning so `ImagePack::is_subscribed` reflects the change
    /// immediately, matching `save_sticker_to_user_pack`'s no-round-trip-lag
    /// guarantee for the personal pack.
    #[cfg(not(test))]
    pub fn set_pack_room_subscribed(
        &self,
        room_id: &str,
        state_key: &str,
        subscribed: bool,
    ) -> OpResult {
        use matrix_sdk::ruma::events::GlobalAccountDataEventType;
        use matrix_sdk::ruma::serde::Raw;
        use serde_json::Value;

        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/subscribe".to_string(),
        );

        let _ad_guard = {
            let l = Arc::clone(&self.account_data_lock);
            self.rt.block_on(async move { l.lock_owned().await })
        };

        let legacy_compat = self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed);
        for &ev_type_str in crate::image_packs::emote_rooms_types(legacy_compat) {
            let ev_type = GlobalAccountDataEventType::from(ev_type_str);
            let current_content: Value = match self
                .rt
                .block_on(account_data_for_edit(&client, ev_type_str))
            {
                Ok(Some(v)) => v,
                Ok(None) => Value::Object(serde_json::Map::new()),
                Err(e) => return err(format!("{ev_type_str}: {e}")),
            };

            let new_content = if subscribed {
                crate::image_packs::add_room_pack_subscription(current_content, room_id, state_key)
            } else {
                crate::image_packs::remove_room_pack_subscription(
                    current_content,
                    room_id,
                    state_key,
                )
            };

            let raw = match Raw::new(&new_content) {
                Ok(r) => r.cast_unchecked(),
                Err(e) => return err(crate::client::text_code_arg("pack_save_failed", e)),
            };
            let client_for_write = client.clone();
            let ev_type_for_write = ev_type.clone();
            let write_result = self.rt.block_on(async move {
                client_for_write
                    .account()
                    .set_account_data_raw(ev_type_for_write, raw)
                    .await
            });
            if let Err(e) = write_result {
                return err(crate::client::text_code_arg("pack_save_failed", e));
            }
        }

        self.refresh_image_packs_blocking();
        ok("")
    }

    #[cfg(test)]
    pub fn set_pack_room_subscribed(
        &self,
        _room_id: &str,
        _state_key: &str,
        _subscribed: bool,
    ) -> OpResult {
        err("not logged in")
    }

    /// Create or replace one of a room's MSC2545 packs — see the FFI decl's
    /// doc comment in bridge.rs for the full contract (wholesale replace,
    /// new-pack state_key assignment, existing-type preservation).
    #[cfg(not(test))]
    pub fn save_room_pack(
        &self,
        room_id: &str,
        state_key: &str,
        is_new: bool,
        display_name: &str,
        usage_mask: u8,
        images: Vec<crate::ffi::PackImageInputFfi>,
    ) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let rid = match room_id.parse::<matrix_sdk::ruma::OwnedRoomId>() {
            Ok(r) => r,
            Err(e) => return err(format!("invalid room id: {e}")),
        };
        if client.get_room(&rid).is_none() {
            return err(crate::client::text_code("room_not_found"));
        }
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/save_room_pack".to_string(),
        );

        let legacy_compat = self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed);
        let (final_state_key, types_to_write): (String, Vec<&'static str>) = if is_new {
            let Some(existing_keys) = self.rt.block_on(super::room_pack_state_keys(
                &client,
                &self.room_state_cache,
                &rid,
                legacy_compat,
            )) else {
                return err(crate::client::text_code("packs_unreadable"));
            };
            let key = crate::image_packs::loop_suffixed_state_key(&existing_keys, display_name);
            // legacy_compat ON (default) dual-writes both event types for a
            // brand-new pack, matching pre-flag read behavior; OFF writes
            // only the stable type.
            (
                key,
                crate::image_packs::room_pack_types(legacy_compat).to_vec(),
            )
        } else if legacy_compat {
            let Some(types) = self.rt.block_on(super::room_pack_event_types_for_key(
                &client,
                &self.room_state_cache,
                &rid,
                state_key,
                legacy_compat,
            )) else {
                return err(crate::client::text_code("packs_unreadable"));
            };
            let types = if types.is_empty() {
                vec![crate::image_packs::TYPE_ROOM_PACK_STABLE]
            } else {
                types
            };
            (state_key.to_owned(), types)
        } else {
            // legacy_compat OFF: force stable-only, skipping existing-type
            // preservation — any stale unstable-only copy is left untouched
            // rather than written to, consistent with OFF not reading it.
            (
                state_key.to_owned(),
                vec![crate::image_packs::TYPE_ROOM_PACK_STABLE],
            )
        };

        let existing = if is_new {
            None
        } else {
            let Some(packs) = self.rt.block_on(super::fetch_all_room_pack_contents(
                &client,
                &self.room_state_cache,
                &rid,
                legacy_compat,
            )) else {
                return err(crate::client::text_code("packs_unreadable"));
            };
            packs
                .into_iter()
                .find(|(key, _, _)| key == state_key)
                .map(|(_, content, _)| content)
        };
        let images: Vec<crate::image_packs::PackImageEdit> = images
            .into_iter()
            .map(|img| crate::image_packs::PackImageEdit {
                shortcode: img.shortcode,
                url: img.url,
                body: img.body,
                info_json: img.info_json,
            })
            .collect();
        let content = crate::image_packs::build_room_pack_content(
            existing,
            display_name,
            usage_mask,
            &images,
        );

        for ev_type in &types_to_write {
            let client_for_write = client.clone();
            let room_for_write = match client_for_write.get_room(&rid) {
                Some(r) => r,
                None => return err(crate::client::text_code("room_not_found")),
            };
            let key_for_write = final_state_key.clone();
            let content_for_write = content.clone();
            let ev_type_owned = (*ev_type).to_owned();
            let result = self.rt.block_on(async move {
                room_for_write
                    .send_state_event_raw(&ev_type_owned, &key_for_write, content_for_write)
                    .await
            });
            if let Err(e) = result {
                return err(format!("{ev_type}: {e}"));
            }
        }

        super::invalidate_room_state_cache(&self.room_state_cache, &rid);
        self.refresh_image_packs_blocking();
        ok(final_state_key)
    }

    #[cfg(test)]
    pub fn save_room_pack(
        &self,
        _room_id: &str,
        _state_key: &str,
        _is_new: bool,
        _display_name: &str,
        _usage_mask: u8,
        _images: Vec<crate::ffi::PackImageInputFfi>,
    ) -> OpResult {
        err("not logged in")
    }

    /// Empty an existing room pack's `images` map — see the FFI decl's doc
    /// comment in bridge.rs for the full contract (can't truly delete a
    /// state event, only empty it).
    #[cfg(not(test))]
    pub fn remove_room_pack(&self, room_id: &str, state_key: &str) -> OpResult {
        let Some(client) = self.client.clone() else {
            return err("not logged in");
        };
        let rid = match room_id.parse::<matrix_sdk::ruma::OwnedRoomId>() {
            Ok(r) => r,
            Err(e) => return err(format!("invalid room id: {e}")),
        };
        let _guard = super::InFlightGuard::new(
            &self.in_flight,
            &self.handler,
            #[cfg(debug_assertions)]
            &self.in_flight_urls,
            #[cfg(debug_assertions)]
            "image_packs/remove_room_pack".to_string(),
        );

        let legacy_compat = self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed);
        let Some(types) = self.rt.block_on(super::room_pack_event_types_for_key(
            &client,
            &self.room_state_cache,
            &rid,
            state_key,
            legacy_compat,
        )) else {
            return err(crate::client::text_code("packs_unreadable"));
        };
        if types.is_empty() {
            // Nothing to remove — no-op success, mirrors remove_user_pack_image's
            // "shortcode doesn't exist" no-op-ok behavior.
            return ok("");
        }

        let content =
            serde_json::json!({ "images": serde_json::Value::Object(serde_json::Map::new()) });
        for ev_type in &types {
            let room_for_write = match client.get_room(&rid) {
                Some(r) => r,
                None => return err(crate::client::text_code("room_not_found")),
            };
            let key_for_write = state_key.to_owned();
            let content_for_write = content.clone();
            let ev_type_owned = (*ev_type).to_owned();
            let result = self.rt.block_on(async move {
                room_for_write
                    .send_state_event_raw(&ev_type_owned, &key_for_write, content_for_write)
                    .await
            });
            if let Err(e) = result {
                return err(format!("{ev_type}: {e}"));
            }
        }

        super::invalidate_room_state_cache(&self.room_state_cache, &rid);
        self.refresh_image_packs_blocking();
        ok("")
    }

    #[cfg(test)]
    pub fn remove_room_pack(&self, _room_id: &str, _state_key: &str) -> OpResult {
        err("not logged in")
    }

    /// Synchronously rebuild the aggregated image-pack cache and replace it
    /// in place, firing `on_image_packs_updated` — used after a subscription
    /// change so `ImagePack::is_subscribed` is correct before the call
    /// returns, rather than waiting for the next sync-driven rebuild.
    #[cfg(not(test))]
    fn refresh_image_packs_blocking(&self) {
        let Some(client) = self.client.clone() else {
            return;
        };
        let mut http_cache: super::PackFetchCache = std::collections::HashMap::new();
        let active_rooms_snapshot = self.active_rooms.lock().clone();
        let app_cache_db = Arc::clone(&self.app_cache_db);
        let room_state_cache = Arc::clone(&self.room_state_cache);
        let legacy_compat = self
            .msc2545_legacy_compat
            .load(std::sync::atomic::Ordering::Relaxed);
        let previous = self.image_packs.lock().clone();
        let packs = self.rt.block_on(async move {
            super::rebuild_image_packs(
                &client,
                &mut http_cache,
                &active_rooms_snapshot,
                &app_cache_db,
                &room_state_cache,
                legacy_compat,
                &previous,
            )
            .await
        });
        {
            let mut cache = self.image_packs.lock();
            *cache = packs;
        }
        if let Some(h) = &self.handler {
            let g = h.lock();
            g.on_image_packs_updated();
        }
    }

    /// Enable/disable MSC2545 "historical compatibility" — see the FFI
    /// decl's doc comment in bridge.rs for the full contract. Thread-safe;
    /// synchronously rebuilds the image-pack cache before returning so
    /// `list_image_packs()` and the personal-pack editor reflect the change
    /// immediately, mirroring `set_pack_room_subscribed`'s no-round-trip-lag
    /// guarantee.
    #[cfg(not(test))]
    pub fn set_msc2545_legacy_compat(&self, enabled: bool) {
        self.msc2545_legacy_compat
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
        self.refresh_image_packs_blocking();
    }

    #[cfg(test)]
    pub fn set_msc2545_legacy_compat(&self, enabled: bool) {
        self.msc2545_legacy_compat
            .store(enabled, std::sync::atomic::Ordering::Relaxed);
    }

    /// Update only the user pack slot in the in-memory cache from `content`
    /// (already in memory — no state-store round-trip). Fires
    /// `on_image_packs_updated` so the UI refreshes immediately.
    #[cfg(not(test))]
    fn update_user_pack_in_cache(&self, content: &serde_json::Value) {
        let Some(mut pack) = crate::image_packs::parse_pack_content(
            "user".to_owned(),
            crate::image_packs::PackSource::User,
            content,
        ) else {
            return;
        };
        if pack.display_name.is_empty() {
            pack.display_name = "Saved Stickers".to_owned();
        }
        {
            let mut cache = self.image_packs.lock();
            if let Some(slot) = cache
                .iter_mut()
                .find(|p| p.source == crate::image_packs::PackSource::User)
            {
                *slot = pack;
            } else {
                cache.insert(0, pack);
            }
        }
        if let Some(h) = &self.handler {
            {
                let g = h.lock();
                g.on_image_packs_updated();
            }
        }
    }
}

/// The account data an edit starts from, read from the server: the local store
/// only catches up with our own writes on the next sync, so editing its copy
/// would undo the previous edit.
async fn account_data_for_edit(
    client: &matrix_sdk::Client,
    ev_type: &str,
) -> Result<Option<serde_json::Value>, String> {
    let ev_type = matrix_sdk::ruma::events::GlobalAccountDataEventType::from(ev_type);
    match client.account().fetch_account_data(ev_type).await {
        Ok(Some(raw)) => serde_json::from_str(raw.json().get())
            .map(Some)
            .map_err(|e| format!("failed to parse; refusing to overwrite it: {e}")),
        Ok(None) => Ok(None),
        Err(e) => Err(format!("read failed: {e}")),
    }
}

/// Convert an `ImageEntry` from the cache to the FFI shape, attaching the
/// pack id so the UI can group rows back to packs without re-traversing the
/// cache.
#[cfg(not(test))]
pub(super) fn image_entry_to_ffi(
    pack_id: &str,
    e: &crate::image_packs::ImageEntry,
) -> crate::ffi::ImageEntryFfi {
    crate::ffi::ImageEntryFfi {
        pack_id: pack_id.to_owned(),
        shortcode: e.shortcode.clone(),
        url: e.url.clone(),
        body: e.body.clone(),
        info_json: e.info_json.clone(),
        usage_mask: e.usage,
        favorite: e.favorite,
    }
}

#[cfg(test)]
mod account_data_tests {
    use super::account_data_for_edit;
    use crate::client::test_server::{logged_in, serve};

    #[tokio::test]
    async fn an_edit_starts_from_the_servers_copy_not_the_unsynced_store() {
        // Nothing has synced, as right after our own write.
        let (base, _seen) = serve((200, r#"{"images":{"kept":{"url":"mxc://x/a"}}}"#)).await;
        let client = logged_in(&base).await;
        let content = account_data_for_edit(&client, "im.ponies.user_emotes")
            .await
            .unwrap()
            .unwrap();
        assert!(content["images"]["kept"].is_object());
    }
}
