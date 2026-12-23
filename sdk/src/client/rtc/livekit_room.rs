//! LiveKit room connection and media track management.
//!
//! This module wraps the `livekit` crate. The API calls here target livekit
//! ~0.7; minor adjustments may be needed once the crate is first compiled.
//! Every intentionally-unverified API surface is marked `// TODO: verify API`.

use std::{
    collections::{HashMap, HashSet},
    sync::{
        atomic::{AtomicBool, Ordering},
        Arc, Mutex as StdMutex,
    },
};

use futures_util::StreamExt as _;
use tokio::task::AbortHandle;
use tracing::{info, warn};

use super::publish_slot::PublishSlot;
use super::RtcParticipantInfo;
#[cfg(any(feature = "world", test))]
use super::{
    world_stream::{self, WorldSender, WorldTransport, MAX_WORLD_PAYLOAD},
    WORLD_CAPABILITY,
};
use crate::client::rtc::{
    audio_mix::RemoteAudioMixer, e2ee::SecretBytes, identity::IdentityMap, RtcEventSink,
};

#[cfg(any(feature = "world", test))]
use livekit::data_track::{DataTrackSid, RemoteDataTrack};
use livekit::{
    e2ee::{
        key_provider::{KeyDerivationAlgorithm, KeyProvider, KeyProviderOptions},
        E2eeOptions, EncryptionType,
    },
    options::TrackPublishOptions,
    prelude::*,
    webrtc::{
        audio_stream::native::NativeAudioStream,
        peer_connection_factory::native::PeerConnectionFactoryExt,
        video_frame::{BoxVideoFrame, I420Buffer, VideoFrame, VideoRotation},
        video_source::{native::NativeVideoSource, RtcVideoSource},
        video_stream::native::NativeVideoStream,
    },
    RoomEvent, RoomOptions,
};

/// E2EE state shared by every LiveKit connection of one call: LiveKit's
/// frame-key store and the peer keys received so far ((Matrix user id,
/// device id) -> key index -> raw key), which are applied to a participant
/// when it appears on any SFU we are connected to. Keys are per device: one
/// account in the call from two devices sends two different keys for the
/// same index, and each must only reach that device's participant.
#[derive(Clone)]
pub struct SharedKeys {
    pub key_provider: KeyProvider,
    pending: Arc<parking_lot::Mutex<PendingKeys>>,
    identities: IdentityMap,
    /// The index of our own key that outgoing media is encrypted with.
    own_key_index: Arc<parking_lot::Mutex<i32>>,
}

/// A device whose keys we hold is dropped once it has been absent from the
/// live call members for this long. The wait covers a key that arrives a
/// moment before the membership shows in a reconcile pass, and a member one
/// reconcile read leaves out by mistake (a timed-out or partial read): their
/// keys must still be there when the next pass lists them again.
const PENDING_KEY_GRACE: std::time::Duration = std::time::Duration::from_secs(60);

/// Peer keys by sending `(user, device)` and key index, with when each device
/// was last seen (listed as live, or sent a key). Plain state: callers pass the
/// clock in.
#[derive(Default)]
pub struct PendingKeys {
    devices: HashMap<(String, String), PendingDevice>,
}

struct PendingDevice {
    by_index: HashMap<i32, SecretBytes>,
    /// The last time the device was a live member or stored a key. Absence is
    /// measured from here, not from the last key: a long-lived member's last
    /// key can be hours old.
    last_live_at: std::time::Instant,
}

impl PendingKeys {
    pub fn insert(
        &mut self,
        user: &str,
        device: &str,
        index: i32,
        key: SecretBytes,
        now: std::time::Instant,
    ) {
        let d = self
            .devices
            .entry((user.to_owned(), device.to_owned()))
            .or_insert_with(|| PendingDevice {
                by_index: HashMap::new(),
                last_live_at: now,
            });
        d.by_index.insert(index, key);
        d.last_live_at = now;
    }

    #[cfg(test)]
    pub fn len(&self) -> usize {
        self.devices.len()
    }

    /// `((user, device), index -> key)` for every device held.
    pub fn iter(&self) -> impl Iterator<Item = (&(String, String), &HashMap<i32, SecretBytes>)> {
        self.devices.iter().map(|(k, d)| (k, &d.by_index))
    }

    /// Note the devices that are live members (`is_live(user, device)`) and
    /// forget the ones that have been neither live nor given a key for
    /// [`PENDING_KEY_GRACE`]; the dropped keys are wiped. A key stored without
    /// a device id belongs to every device of the user, so it stays while any
    /// of them is live.
    pub fn retain_live(&mut self, is_live: impl Fn(&str, &str) -> bool, now: std::time::Instant) {
        self.devices.retain(|(user, device), d| {
            if is_live(user, device) {
                d.last_live_at = now;
                return true;
            }
            now.saturating_duration_since(d.last_live_at) < PENDING_KEY_GRACE
        });
    }
}

impl SharedKeys {
    pub fn with_identities(identities: IdentityMap) -> Self {
        // Match Element Call's key provider: HKDF, ratchet window 10, keyring
        // 256 (MSC4195 / Element's MatrixKeyProvider). PBKDF2 would derive a
        // different key and frames could not be decrypted.
        let key_provider = KeyProvider::new(KeyProviderOptions {
            key_derivation_algorithm: KeyDerivationAlgorithm::HKDF,
            ratchet_window_size: 10,
            failure_tolerance: 10,
            key_ring_size: 256,
            ..KeyProviderOptions::default()
        });
        Self {
            key_provider,
            pending: Arc::new(parking_lot::Mutex::new(PendingKeys::default())),
            identities,
            own_key_index: Arc::new(parking_lot::Mutex::new(0)),
        }
    }

    pub fn identities(&self) -> IdentityMap {
        self.identities.clone()
    }

    /// Whether the LiveKit participant `identity` belongs to `(user_id,
    /// device_id)`: a parsed `@user:server:DEVICE` identity, or a hashed one
    /// the member reconciler resolved.
    pub fn owner_matches(&self, identity: &str, user_id: &str, device_id: &str) -> bool {
        identity_owner_matches(&self.identities, identity, user_id, device_id)
    }

    /// Remember a peer key (all indices are kept so frames encrypted before a
    /// rotation can still be decrypted when the participant first appears).
    /// `sender_device_id` may be empty when the event didn't name one; the
    /// key then applies to every device of the sender (see `key_owner_matches`).
    pub fn store(
        &self,
        sender_user_id: &str,
        sender_device_id: &str,
        index: i32,
        raw_key: SecretBytes,
    ) {
        self.pending.lock().insert(
            sender_user_id,
            sender_device_id,
            index,
            raw_key,
            std::time::Instant::now(),
        );
    }

    /// Drop the keys of devices that are no longer in the call (see
    /// [`PendingKeys::retain_live`]); without this they would pile up for the
    /// life of the call.
    pub fn retain_members(&self, live: &std::collections::HashSet<(String, String)>) {
        let is_live = |user: &str, device: &str| {
            if device.is_empty() {
                live.iter().any(|(u, _)| u == user)
            } else {
                live.contains(&(user.to_owned(), device.to_owned()))
            }
        };
        self.pending
            .lock()
            .retain_live(is_live, std::time::Instant::now());
    }

    /// Apply every stored key to the participants currently in `room`.
    fn apply_all_to(&self, room: &Room) {
        let pending = self.pending.lock();
        for (identity, _) in room.remote_participants() {
            apply_pending_for(&self.key_provider, &pending, &self.identities, &identity);
        }
    }

    /// Apply one key to the matching participants currently in `room`.
    fn apply_one_to(
        &self,
        room: &Room,
        sender_user_id: &str,
        sender_device_id: &str,
        index: i32,
        raw_key: &[u8],
    ) -> usize {
        let mut applied = 0usize;
        for (identity, _) in room.remote_participants() {
            let id_str = identity.as_str();
            if self.owner_matches(id_str, sender_user_id, sender_device_id) {
                info!(
                    "e2ee: set_key for participant {id_str} \
                     (from {sender_user_id}/{sender_device_id} index={index})"
                );
                self.key_provider
                    .set_key(&identity, index, raw_key.to_vec());
                applied += 1;
            }
        }
        applied
    }
}

/// Whether a key sent by `(user_id, device_id)` belongs to the LiveKit
/// participant `identity` (`{user_id}:{device}`, or a bare `{user_id}` from
/// older clients). Without a device the key can't be told apart, so it goes
/// to every device of the user; the user part is parsed with the port-aware
/// `parse_lk_identity`, so `@b:x.org` never matches `@b:x.org:8448:PHONE`.
fn key_owner_matches(identity: &str, user_id: &str, device_id: &str) -> bool {
    if identity == user_id {
        return true;
    }
    if device_id.is_empty() {
        return matches!(parse_lk_identity(identity), Some((user, Some(_))) if user == user_id);
    }
    match identity
        .strip_prefix(user_id)
        .and_then(|rest| rest.strip_prefix(':'))
    {
        Some(id_device) => id_device == device_id,
        None => false,
    }
}

fn identity_owner_matches(
    identities: &IdentityMap,
    identity: &str,
    user_id: &str,
    device_id: &str,
) -> bool {
    key_owner_matches(identity, user_id, device_id)
        || identities
            .resolve(identity)
            .is_some_and(|(u, d)| u == user_id && (device_id.is_empty() || d == device_id))
}

/// Set every stored key that belongs to `identity` (`{user_id}:{device}`).
fn apply_pending_for(
    key_provider: &KeyProvider,
    pending: &PendingKeys,
    identities: &IdentityMap,
    identity: &ParticipantIdentity,
) {
    let id_str = identity.as_str();
    for ((user_id, device_id), keys_by_index) in pending.iter() {
        if identity_owner_matches(identities, id_str, user_id, device_id) {
            for (idx, raw_key) in keys_by_index {
                // LiveKit takes the key by value, so this copy is its own to wipe.
                key_provider.set_key(identity, *idx, raw_key.to_vec());
            }
        }
    }
}

/// Whose SFU a connection is on.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum SfuRole {
    /// Our own homeserver's SFU, reached through our JWT service, which
    /// verifies the user part of the identity.
    Primary,
    /// Another member's SFU: the JWT and every identity on it are chosen by
    /// whoever runs it.
    Remote,
}

/// Which SFU each live call member publishes on (`(user_id, device_id)` ->
/// JWT service URL), kept current by the session's member reconciler. It also
/// carries the call's "over" flag, which every connection's sink checks.
#[derive(Clone, Default)]
pub struct MemberTransports(
    Arc<parking_lot::Mutex<HashMap<(String, String), String>>>,
    IdentityMap,
    Arc<AtomicBool>,
    /// Every live member, whether or not its SFU could be told.
    Arc<parking_lot::Mutex<HashSet<(String, String)>>>,
    /// The live members that advertise the 3D call world capability.
    #[cfg(any(feature = "world", test))]
    Arc<parking_lot::Mutex<HashSet<(String, String)>>>,
    /// This call's snapshot of whether we advertise the world capability.
    #[cfg(any(feature = "world", test))]
    Arc<AtomicBool>,
);

impl MemberTransports {
    /// The call is over: its connections may still be closing, but nothing
    /// they receive reaches the UI any more (a newer call is on screen by then).
    pub fn end(&self) {
        self.2.store(true, Ordering::SeqCst);
    }

    fn is_ended(&self) -> bool {
        self.2.load(Ordering::SeqCst)
    }

    pub fn set_known(&self, keys: impl IntoIterator<Item = (String, String)>) {
        *self.3.lock() = keys.into_iter().collect();
    }

    pub fn replace(&self, map: HashMap<(String, String), String>) {
        *self.0.lock() = map;
    }

    /// Whether this call offers the 3D call world (a per-call snapshot).
    #[cfg(any(feature = "world", test))]
    pub fn set_local_world(&self, world: bool) {
        self.5.store(world, Ordering::SeqCst);
    }

    #[cfg(any(feature = "world", test))]
    pub fn local_world(&self) -> bool {
        self.5.load(Ordering::SeqCst)
    }

    /// The `(user, device)`s that advertise the 3D call world capability.
    /// Returns whether the set changed.
    #[cfg(any(feature = "world", test))]
    pub fn replace_world(&self, world: HashSet<(String, String)>) -> bool {
        let mut g = self.4.lock();
        let changed = *g != world;
        *g = world;
        changed
    }

    #[cfg(any(feature = "world", test))]
    fn key_of(&self, identity: &str) -> (String, String) {
        self.1
            .resolve(identity)
            .unwrap_or_else(|| split_identity(identity))
    }

    /// Whether the participant `identity` (raw or hashed) advertises the 3D
    /// call world capability.
    #[cfg(any(feature = "world", test))]
    pub fn world_capable(&self, identity: &str) -> bool {
        self.4.lock().contains(&self.key_of(identity))
    }

    /// Whether any member other than `local_identity` advertises it.
    #[cfg(any(feature = "world", test))]
    pub fn any_other_world_capable(&self, local_identity: &str) -> bool {
        let me = self.key_of(local_identity);
        self.4.lock().iter().any(|k| *k != me)
    }

    /// The hashed-identity table shared with the call's [`SharedKeys`].
    pub fn identities(&self) -> IdentityMap {
        self.1.clone()
    }

    /// Whether a LiveKit participant seen on the SFU `sfu_url` is a real call
    /// participant. Element also joins our SFU with a subscribe-only connection
    /// (hashed identity, or the publisher's own identity) that publishes
    /// nothing; showing it would add a phantom tile or clobber the real one.
    /// So an identity must look like `@user:server:DEVICE`, and a known member
    /// must actually publish on this SFU. On a remote SFU the identity must
    /// also be a live member that publishes there, because otherwise its
    /// operator could invent or spoof participants. On the primary an unknown
    /// member is let through, since its membership may not have synced yet.
    fn allows(&self, sfu_url: &str, identity: &str, role: SfuRole) -> bool {
        let (user, device) = self
            .1
            .resolve(identity)
            .unwrap_or_else(|| split_identity(identity));
        if device.is_empty() {
            return false;
        }
        match self.0.lock().get(&(user, device)) {
            Some(published_on) => published_on == sfu_url,
            None => role == SfuRole::Primary,
        }
    }
}

/// How long someone on our SFU may go without a matching membership (which may
/// not have synced yet) before being treated as not in the call.
const UNVERIFIED_GRACE: std::time::Duration = std::time::Duration::from_secs(30);

struct Stranger {
    first_seen: std::time::Instant,
    flagged: bool,
}

/// Forwards call events to the UI, dropping those of participants that are not
/// real publishers on this SFU (see [`MemberTransports::allows`]).
struct FilteredSink {
    inner: Arc<dyn RtcEventSink>,
    sfu_url: String,
    members: MemberTransports,
    role: SfuRole,
    /// Our own identity on this connection is always let through. Only set on
    /// the primary: on a remote SFU our "local" identity is assigned by its
    /// operator.
    local_identity: Option<String>,
    /// Identities forwarded as joined/updated and not yet left. The lock is
    /// held across the inner calls (they only post to the UI) so a LiveKit
    /// disconnect and a re-check cannot interleave and leave a ghost tile.
    shown: parking_lot::Mutex<HashSet<String>>,
    /// Identities on our SFU with no membership. Kept when they leave, so that
    /// reconnecting doesn't start the grace period again.
    strangers: parking_lot::Mutex<HashMap<String, Stranger>>,
    grace: std::time::Duration,
    /// The call is end-to-end encrypted, so a stranger can't read our media.
    encrypted: bool,
}

impl FilteredSink {
    fn wrap(
        inner: Option<Arc<dyn RtcEventSink>>,
        sfu_url: &str,
        members: &MemberTransports,
        role: SfuRole,
        local_identity: Option<String>,
    ) -> Option<Arc<FilteredSink>> {
        debug_assert!(role == SfuRole::Primary || local_identity.is_none());
        inner.map(|inner| {
            Arc::new(Self {
                inner,
                sfu_url: sfu_url.to_owned(),
                members: members.clone(),
                role,
                local_identity,
                shown: parking_lot::Mutex::new(HashSet::new()),
                strangers: Default::default(),
                grace: UNVERIFIED_GRACE,
                encrypted: false,
            })
        })
    }

    fn ok(&self, participant_id: &str) -> bool {
        !self.members.is_ended()
            && (self.local_identity.as_deref() == Some(participant_id)
                || self
                    .members
                    .allows(&self.sfu_url, participant_id, self.role))
    }

    /// Only our own SFU lets unknown identities through (see
    /// [`MemberTransports::allows`]).
    fn is_stranger(&self, participant_id: &str) -> bool {
        if self.role != SfuRole::Primary || self.local_identity.as_deref() == Some(participant_id) {
            return false;
        }
        let key = self
            .members
            .1
            .resolve(participant_id)
            .unwrap_or_else(|| split_identity(participant_id));
        !self.members.0.lock().contains_key(&key) && !self.members.3.lock().contains(&key)
    }

    /// Start the grace period of a stranger seen for the first time.
    fn note(&self, participant_id: &str) {
        if self.is_stranger(participant_id) {
            self.strangers
                .lock()
                .entry(participant_id.to_owned())
                .or_insert_with(|| Stranger {
                    first_seen: std::time::Instant::now(),
                    flagged: false,
                });
        }
    }

    fn is_flagged(&self, participant_id: &str) -> bool {
        self.strangers
            .lock()
            .get(participant_id)
            .is_some_and(|s| s.flagged)
    }

    /// `info` as the UI should show it: a flagged stranger is marked, and where
    /// it can read us its own media is shown as off, because it is dropped.
    fn marked(&self, mut info: RtcParticipantInfo) -> RtcParticipantInfo {
        if self.is_flagged(&info.participant_id) {
            info.is_unverified = true;
            info.hears_us = !self.encrypted;
            if info.hears_us {
                info.is_audio_muted = true;
                info.is_video_muted = true;
                info.is_screen_sharing = false;
            }
        }
        info
    }

    /// Whether this participant's audio and video are passed on.
    fn media_ok(&self, participant_id: &str) -> bool {
        self.ok(participant_id) && (self.encrypted || !self.is_flagged(participant_id))
    }

    /// Re-judge one participant LiveKit already reported: announce it if it is
    /// allowed now and not shown yet, retract it if it is shown but no longer
    /// allowed (its membership ended or moved to another SFU).
    fn recheck(
        &self,
        session_id: u64,
        participant_id: &str,
        info: impl FnOnce() -> RtcParticipantInfo,
    ) {
        if self.members.is_ended() {
            return;
        }
        let mut shown = self.shown.lock();
        let allowed = self.ok(participant_id);
        let is_shown = shown.contains(participant_id);
        if !allowed {
            if is_shown {
                shown.remove(participant_id);
                self.inner.on_participant_left(session_id, participant_id);
            }
            return;
        }
        // Whether the mark has to change: `None` leaves it as it is.
        let flag = if self.is_stranger(participant_id) {
            self.note(participant_id);
            let mut strangers = self.strangers.lock();
            strangers
                .get_mut(participant_id)
                .filter(|s| !s.flagged && s.first_seen.elapsed() >= self.grace)
                .map(|s| s.flagged = true)
        } else {
            self.strangers
                .lock()
                .remove(participant_id)
                .filter(|s| s.flagged)
                .map(drop)
        };
        if !is_shown || flag.is_some() {
            shown.insert(participant_id.to_owned());
            self.inner
                .on_participant_updated(session_id, self.marked(info()));
        }
    }

    /// Re-emit one shown participant as updated, so the UI sees a changed
    /// capability. Participants not shown are left alone.
    #[cfg(any(feature = "world", test))]
    fn refresh(
        &self,
        session_id: u64,
        participant_id: &str,
        info: impl FnOnce() -> RtcParticipantInfo,
    ) {
        if self.members.is_ended() {
            return;
        }
        let shown = self.shown.lock();
        if shown.contains(participant_id) {
            self.inner
                .on_participant_updated(session_id, self.marked(info()));
        }
    }

    /// Tell the UI every shown participant is gone (we are leaving this SFU).
    fn retract_all(&self, session_id: u64) {
        let mut shown = self.shown.lock();
        let ids: Vec<String> = shown.drain().collect();
        if self.members.is_ended() {
            return;
        }
        for id in ids {
            self.inner.on_participant_left(session_id, &id);
        }
    }
}

impl RtcEventSink for FilteredSink {
    fn on_invitation(
        &self,
        room_id: &str,
        slot_id: &str,
        caller_user_id: &str,
        call_intent: &str,
        lifetime_ms: u64,
        notification_event_id: &str,
    ) {
        self.inner.on_invitation(
            room_id,
            slot_id,
            caller_user_id,
            call_intent,
            lifetime_ms,
            notification_event_id,
        );
    }
    fn on_participant_joined(&self, session_id: u64, info: RtcParticipantInfo) {
        let mut shown = self.shown.lock();
        if self.ok(&info.participant_id) {
            shown.insert(info.participant_id.clone());
            self.note(&info.participant_id);
            self.inner
                .on_participant_joined(session_id, self.marked(info));
        }
    }
    fn on_participant_left(&self, session_id: u64, participant_id: &str) {
        let mut shown = self.shown.lock();
        if shown.remove(participant_id) && !self.members.is_ended() {
            self.inner.on_participant_left(session_id, participant_id);
        }
    }
    fn on_participant_updated(&self, session_id: u64, info: RtcParticipantInfo) {
        let mut shown = self.shown.lock();
        if self.ok(&info.participant_id) {
            shown.insert(info.participant_id.clone());
            self.note(&info.participant_id);
            self.inner
                .on_participant_updated(session_id, self.marked(info));
        }
    }
    fn on_session_ended(&self, session_id: u64, reason: &str) {
        self.inner.on_session_ended(session_id, reason);
    }
    fn on_video_frame(
        &self,
        session_id: u64,
        participant_id: &str,
        width: u32,
        height: u32,
        rgba: Vec<u8>,
    ) {
        if self.media_ok(participant_id) {
            self.inner
                .on_video_frame(session_id, participant_id, width, height, rgba);
        }
    }
    fn on_screen_frame(
        &self,
        session_id: u64,
        participant_id: &str,
        width: u32,
        height: u32,
        rgba: Vec<u8>,
    ) {
        if self.media_ok(participant_id) {
            self.inner
                .on_screen_frame(session_id, participant_id, width, height, rgba);
        }
    }
    fn on_audio_frame(
        &self,
        session_id: u64,
        participant_id: &str,
        samples: &[i16],
        sample_rate: u32,
        num_channels: u32,
    ) {
        if self.media_ok(participant_id) {
            self.inner.on_audio_frame(
                session_id,
                participant_id,
                samples,
                sample_rate,
                num_channels,
            );
        }
    }
    fn on_mixed_audio_frame(
        &self,
        session_id: u64,
        out_identity: &str,
        samples: &[i16],
        sample_rate: u32,
        num_channels: u32,
    ) {
        // Each track was already checked on its way into the mixer.
        if !self.members.is_ended() {
            self.inner.on_mixed_audio_frame(
                session_id,
                out_identity,
                samples,
                sample_rate,
                num_channels,
            );
        }
    }
    fn accepts_participant(&self, participant_id: &str) -> bool {
        self.media_ok(participant_id)
    }
    #[cfg(any(feature = "world", test))]
    fn on_world_frame(&self, session_id: u64, participant_id: &str, payload: &[u8]) {
        if self.media_ok(participant_id) {
            self.inner
                .on_world_frame(session_id, participant_id, payload);
        }
    }
}

pub struct LiveKitRoom {
    room: Arc<Room>,
    platform_audio: PlatformAudio,
    video_source: NativeVideoSource,
    /// Our tracks, not their publications: a full reconnect publishes the same
    /// tracks again under new publications, leaving the old ones inert.
    audio_track: LocalAudioTrack,
    video_track: LocalVideoTrack,
    /// The user asked for video but no real camera frame has arrived since.
    /// The camera track is published muted and only unmuted by the next
    /// `push_video_frame_i420`: until a real frame lands, `NativeVideoSource`
    /// feeds its own keepalive frames (an all-zero I420 buffer — green, not
    /// black) and remote clients would render those instead of an avatar.
    /// A mutex rather than an atomic so a concurrent mute can't be undone by
    /// a frame thread that already decided to unmute.
    video_unmute_pending: StdMutex<bool>,
    /// Separate gate for the local self-view loopback.
    local_video_in_flight: Arc<AtomicBool>,
    /// Screen share source and track; None until start_screen_share().
    screen: PublishSlot<(NativeVideoSource, LocalVideoTrack)>,
    /// Separate in-flight gate for screen frames â€” must not share with camera.
    screen_frame_in_flight: Arc<AtomicBool>,
    /// Separate gate for the local screen-share self-view loopback.
    local_screen_in_flight: Arc<AtomicBool>,
    local_identity: String,
    sink: Option<Arc<dyn RtcEventSink>>,
    session_id: u64,
    event_task: AbortHandle,
    /// The filter the event task forwards through; kept to re-judge
    /// participants and to re-emit those whose capabilities changed.
    filter: Option<Arc<FilteredSink>>,
    members: MemberTransports,
    /// Sends our world poses; the latest unsent one wins.
    #[cfg(any(feature = "world", test))]
    world_sender: WorldSender,
    /// Data track or data packets, whichever the SFU allows.
    #[cfg(any(feature = "world", test))]
    world_transport: Arc<WorldTransport>,
    shared: SharedKeys,
    /// Monotonic start time used to generate RTP timestamps for video frames.
    call_start: std::time::Instant,
}

/// Run when the primary connection drops, before the UI is told the session
/// ended. Returns whether the call ended on its own: `false` for the end a
/// hang-up caused, which the UI already knows and must not hear about again.
pub type PrimaryEnded = Arc<dyn Fn() -> bool + Send + Sync>;

impl LiveKitRoom {
    /// Re-judge our SFU's participants against the current member map; this
    /// is also what times out someone who never joined in the room.
    pub fn recheck_participants(&self) {
        if let Some(ref f) = self.filter {
            for (identity, rp) in self.room.remote_participants() {
                f.recheck(self.session_id, identity.as_str(), || {
                    participant_info(&rp, &f.members, self.room.e2ee_manager().enabled())
                });
            }
        }
    }

    /// Connect, publish local audio + video tracks, start the event loop.
    /// This is the primary connection: it publishes on our own homeserver's
    /// SFU, and its `Disconnected` event ends the call session (after calling
    /// `on_ended`, which takes back what the call announced).
    pub async fn connect(
        server_url: &str,
        jwt: &str,
        session_id: u64,
        sink: Option<Arc<dyn RtcEventSink>>,
        use_e2ee: bool,
        shared: SharedKeys,
        sfu_url: &str,
        members: MemberTransports,
        on_ended: PrimaryEnded,
    ) -> anyhow::Result<Self> {
        // RoomOptions is #[non_exhaustive] in the external crate — must use
        // Default::default() then field-assign rather than struct literal.
        let mut room_options = RoomOptions::default();
        if use_e2ee {
            room_options.encryption = Some(E2eeOptions {
                encryption_type: EncryptionType::Gcm,
                key_provider: shared.key_provider.clone(),
            });
        }
        let (room, events) = Room::connect(server_url, jwt, room_options).await?;
        let room = Arc::new(room);

        // Whatever fails from here on closes the connection again: a half-set-up
        // call must not stay in the SFU's room.
        let published: anyhow::Result<_> = async {
            // Local audio track via platform hardware ADM.
            // PlatformAudio gives libwebrtc's AEC3 access to the speaker-output
            // reference, enabling echo cancellation. AudioProcessingOptions::default()
            // enables AEC, NS, and AGC. Capture is handled entirely by the platform
            // ADM â€” no manual PCM injection needed.
            let platform_audio = PlatformAudio::new()
                .map_err(|e| anyhow::anyhow!("PlatformAudio init failed: {e}"))?;
            platform_audio
                .configure_audio_processing(AudioProcessingOptions::default())
                .map_err(|e| anyhow::anyhow!("PlatformAudio configure failed: {e}"))?;
            // Disable the platform ADM's PLAYOUT side (recording stays enabled above,
            // for the mic track). PlatformAudio::new() turns playout on by default,
            // which on Linux auto-selects a native-PipeWire-backed device (the
            // shipped libwebrtc was built with rtc_use_pipewire=true) purely to give
            // AEC3 a speaker-output reference. That native PipeWire client collides
            // with the separate pipewiresrc-based screen-share pipeline in
            // screen_capture_portal.cpp, silently stalling screen-share negotiation
            // whenever a call is active. Disabling it here routes playout through
            // webrtc-sys's SyntheticAudioDevice instead, which keeps pumping AEC3 a
            // correct render reference (via periodic NeedMorePlayData calls) without
            // opening any real playback device. Remote audio is unaffected: it's
            // already rendered separately by our own NativeAudioStream sink (see
            // RtcEventSink::on_audio_frame below, -> tk::AudioPlayback), so the
            // platform ADM's own playout was never used for anything but this AEC3
            // reference in the first place.
            livekit::rtc_engine::lk_runtime::LkRuntime::instance()
                .pc_factory()
                .set_adm_playout_enabled(false);
            let local_audio =
                LocalAudioTrack::create_audio_track("mic", platform_audio.rtc_source());
            // dtx=false: always send audio packets even during silence.
            // red=false: send plain Opus instead of RED; some SFUs fail to forward
            //   RED audio to subscribers when the subscriber's codec is Opus-only.
            // source=Microphone: required by SFUs that use source to classify tracks
            //   before deciding whether to forward to subscribers.
            let audio_opts_pub = TrackPublishOptions {
                dtx: false,
                red: false,
                simulcast: false,
                source: TrackSource::Microphone,
                ..Default::default()
            };
            room.local_participant()
                .publish_track(LocalTrack::Audio(local_audio.clone()), audio_opts_pub)
                .await?;

            // Local video track (camera frames injected by Layer 3)
            let video_source = NativeVideoSource::new(
                livekit::webrtc::video_source::VideoResolution {
                    width: 640,
                    height: 480,
                },
                false,
            );
            let local_video = LocalVideoTrack::create_video_track(
                "camera",
                RtcVideoSource::Native(video_source.clone()),
            );
            // Published muted (the AddTrack request carries track.is_muted()):
            // see `video_unmute_pending`.
            local_video.mute();
            // simulcast=false: single VP8 layer.
            // source=Camera: signals to the SFU what kind of track this is.
            let video_opts_pub = TrackPublishOptions {
                simulcast: false,
                source: TrackSource::Camera,
                ..Default::default()
            };
            room.local_participant()
                .publish_track(LocalTrack::Video(local_video.clone()), video_opts_pub)
                .await?;
            // Publishing enabled it; it was published muted.
            silence_if_muted(&LocalTrack::Video(local_video.clone()));
            Ok((platform_audio, video_source, local_audio, local_video))
        }
        .await;
        let (platform_audio, video_source, audio_track, video_track) = match published {
            Ok(parts) => parts,
            Err(e) => {
                let _ = room.close().await;
                return Err(e);
            }
        };

        // Emit local participant immediately so the call overlay populates even
        // when no remote participants have joined yet.
        if let Some(ref s) = sink {
            s.on_participant_joined(
                session_id,
                local_participant_info(&room.local_participant(), &members),
            );
        }

        let local_identity = room.local_participant().identity().as_str().to_owned();
        let local_video_in_flight = Arc::new(AtomicBool::new(false));
        let screen_frame_in_flight = Arc::new(AtomicBool::new(false));
        let local_screen_in_flight = Arc::new(AtomicBool::new(false));
        let mut filter = FilteredSink::wrap(
            sink.clone(),
            sfu_url,
            &members,
            SfuRole::Primary,
            Some(local_identity.clone()),
        );
        if let Some(f) = filter.as_mut().and_then(Arc::get_mut) {
            f.encrypted = use_e2ee;
        }
        #[cfg(any(feature = "world", test))]
        let world_transport = WorldTransport::new(Arc::clone(&room));
        let event_task = spawn_event_task(
            Arc::clone(&room),
            events,
            session_id,
            filter.clone().map(|f| f as Arc<dyn RtcEventSink>),
            shared.clone(),
            members.clone(),
            use_e2ee,
            Some(on_ended),
            #[cfg(any(feature = "world", test))]
            Some(Arc::clone(&world_transport)),
        );
        #[cfg(any(feature = "world", test))]
        let world_sender = {
            let transport = Arc::clone(&world_transport);
            WorldSender::spawn(Box::new(move |payload| {
                let transport = Arc::clone(&transport);
                Box::pin(async move { transport.send(payload).await })
            }))
        };
        // Only a call that advertises the world capability publishes a data track.
        #[cfg(any(feature = "world", test))]
        if members.local_world() {
            world_transport.start();
        }

        info!("rtc: livekit connected (session {session_id}), local identity={local_identity}");
        Ok(Self {
            room,
            platform_audio,
            video_source,
            audio_track,
            video_track,
            video_unmute_pending: StdMutex::new(false),
            local_video_in_flight,
            screen: Default::default(),
            screen_frame_in_flight,
            local_screen_in_flight,
            local_identity,
            sink,
            session_id,
            event_task,
            filter,
            members,
            #[cfg(any(feature = "world", test))]
            world_sender,
            #[cfg(any(feature = "world", test))]
            world_transport,
            shared,
            call_start: std::time::Instant::now(),
        })
    }

    pub fn set_audio_muted(&self, muted: bool) {
        if muted {
            self.audio_track.mute();
        } else {
            self.audio_track.unmute();
        }
    }

    /// Muting is immediate; unmuting is deferred to the next real camera
    /// frame (see `video_unmute_pending`), so a camera that is missing or
    /// held by another app never goes live as a placeholder stream.
    pub fn set_video_muted(&self, muted: bool) {
        let mut pending = self
            .video_unmute_pending
            .lock()
            .unwrap_or_else(|e| e.into_inner());
        if muted {
            *pending = false;
            self.video_track.mute();
        } else if self.video_track.is_muted() {
            *pending = true;
        }
    }

    /// Inject a raw I420 frame from VideoCaptureCallSession (Layer 3).
    pub fn push_video_frame_i420(
        &self,
        y: &[u8],
        u: &[u8],
        v: &[u8],
        width: u32,
        height: u32,
        stride_y: u32,
        stride_u: u32,
        stride_v: u32,
    ) {
        // A frame whose planes do not fit their strides is dropped.
        let Some(buf) = i420_from_planes(y, u, v, width, height, stride_y, stride_u, stride_v)
        else {
            return;
        };
        let timestamp_us = self.call_start.elapsed().as_micros() as i64;
        let frame = VideoFrame {
            rotation: VideoRotation::VideoRotation0,
            timestamp_us,
            frame_metadata: None,
            buffer: buf,
        };
        self.video_source.capture_frame(&frame);
        {
            let mut pending = self
                .video_unmute_pending
                .lock()
                .unwrap_or_else(|e| e.into_inner());
            if *pending {
                *pending = false;
                self.video_track.unmute();
            }
        }

        // Self-view loopback: deliver a decoded RGBA copy to the call overlay so
        // the local participant cell shows the camera feed without a round-trip
        // through the SFU.
        if let Some(ref s) = self.sink {
            if self
                .local_video_in_flight
                .compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
                .is_ok()
            {
                let rgba = i420_planes_to_rgba(y, u, v, width, height, stride_y, stride_u);
                s.on_video_frame(self.session_id, &self.local_identity, width, height, rgba);
                self.local_video_in_flight.store(false, Ordering::Release);
            }
        }
    }

    /// Publish a new screen share track. Creates the NativeVideoSource and
    /// LocalTrackPublication with TrackSource::Screenshare and stores them.
    pub async fn start_screen_share(&self) -> anyhow::Result<()> {
        let screen_source = NativeVideoSource::new(
            livekit::webrtc::video_source::VideoResolution {
                width: 1920,
                height: 1080,
            },
            false,
        );
        let screen_track = LocalVideoTrack::create_video_track(
            "screenshare",
            RtcVideoSource::Native(screen_source.clone()),
        );
        let opts = TrackPublishOptions {
            simulcast: false,
            source: TrackSource::Screenshare,
            ..Default::default()
        };
        let ticket = self.screen.ticket();
        self.room
            .local_participant()
            .publish_track(LocalTrack::Video(screen_track.clone()), opts)
            .await?;
        match self.screen.fill(ticket, (screen_source, screen_track)) {
            Ok(Some((_, displaced))) => self.unpublish(displaced),
            Ok(None) => {}
            Err((_, track)) => {
                // Stopped (or hung up) while we were publishing.
                self.unpublish(track);
                return Ok(());
            }
        }
        // LocalTrackPublished only logs (see spawn_event_task below) — emit the
        // participant update ourselves so the UI creates the local ":screen"
        // tile. Without this, is_screen_sharing never flips true for the local
        // participant and the sharer can never see their own capture.
        if let Some(ref s) = self.sink {
            s.on_participant_updated(
                self.session_id,
                local_participant_info(&self.room.local_participant(), &self.members),
            );
        }
        Ok(())
    }

    /// Mute immediately (stops local encoding/sending) and unpublish the
    /// screen share track. Muting alone leaves the publication registered on
    /// the server forever with only a "muted" flag flipped, which some
    /// clients don't treat as equivalent to the share having ended — remote
    /// viewers could keep showing a stale ":screen" tile. Unpublishing is the
    /// unambiguous signal (RoomEvent::TrackUnpublished on their side) that the
    /// track is gone.
    pub fn stop_screen_share(&self) {
        self.unpublish_screen_share();
        // Explicit symmetric update — don't rely solely on a TrackMuted/
        // TrackUnpublished event round-trip to clear is_screen_sharing for
        // the local participant's own tile.
        if let Some(ref s) = self.sink {
            s.on_participant_updated(
                self.session_id,
                local_participant_info(&self.room.local_participant(), &self.members),
            );
        }
    }

    fn unpublish_screen_share(&self) {
        if let Some((_, track)) = self.screen.clear() {
            self.unpublish(track);
        }
    }

    /// Needs a tokio runtime context.
    fn unpublish(&self, track: LocalVideoTrack) {
        track.mute();
        // The track's sid follows it through a reconnect's republish.
        let sid = track.sid();
        let room = Arc::clone(&self.room);
        tokio::spawn(async move {
            if let Err(e) = room.local_participant().unpublish_track(&sid).await {
                warn!("rtc: failed to unpublish screen share track: {e}");
            }
        });
    }

    /// Stop sending anything of ours: the mic, the camera and the screen share.
    /// Cheap and idempotent; the hang-up runs it before anything that can wait
    /// on the network, so media stops at once however slow the leave is. Needs
    /// a tokio runtime context (the mutes and the unpublish spawn).
    pub fn stop_local_media(&self) {
        self.set_audio_muted(true);
        self.set_video_muted(true);
        self.unpublish_screen_share();
        // Releases the microphone itself (and its privacy indicator); the
        // published audio track is already muted.
        if let Err(e) = self.platform_audio.stop_recording() {
            warn!("rtc: could not stop the microphone: {e}");
        }
    }

    /// Inject a raw I420 screen frame. No-op when no screen share is active.
    pub fn push_screen_frame_i420(
        &self,
        y: &[u8],
        u: &[u8],
        v: &[u8],
        width: u32,
        height: u32,
        stride_y: u32,
        stride_u: u32,
        stride_v: u32,
    ) {
        let Some(src) = self.screen.with(|s| s.map(|(source, _)| source.clone())) else {
            return;
        };
        if self
            .screen_frame_in_flight
            .compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
            .is_err()
        {
            return;
        }
        let Some(buf) = i420_from_planes(y, u, v, width, height, stride_y, stride_u, stride_v)
        else {
            self.screen_frame_in_flight.store(false, Ordering::Release);
            return;
        };
        let timestamp_us = self.call_start.elapsed().as_micros() as i64;
        let frame = VideoFrame {
            rotation: VideoRotation::VideoRotation0,
            timestamp_us,
            frame_metadata: None,
            buffer: buf,
        };
        src.capture_frame(&frame);
        self.screen_frame_in_flight.store(false, Ordering::Release);

        // Self-view loopback: LiveKit never echoes a published track back to
        // its publisher, so the sharer needs a direct local copy to confirm
        // capture is working (mirrors the camera loopback above).
        if let Some(ref s) = self.sink {
            if self
                .local_screen_in_flight
                .compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
                .is_ok()
            {
                let rgba = i420_planes_to_rgba(y, u, v, width, height, stride_y, stride_u);
                s.on_screen_frame(self.session_id, &self.local_identity, width, height, rgba);
                self.local_screen_in_flight.store(false, Ordering::Release);
            }
        }
    }

    /// Offer our world pose to the other participants. Refused when too large or
    /// when nobody else advertises the capability.
    #[cfg(any(feature = "world", test))]
    pub fn send_world_frame(&self, payload: &[u8]) {
        if payload.len() > MAX_WORLD_PAYLOAD
            || !self.members.any_other_world_capable(&self.local_identity)
        {
            return;
        }
        self.world_sender.offer(payload.to_vec());
    }

    /// The LiveKit participant identity assigned by the JWT service.
    /// Must be used as `member_id` in m.rtc.member and m.rtc.encryption_key
    /// events so other clients can correlate our key with our tracks.
    pub fn local_identity(&self) -> &str {
        &self.local_identity
    }

    /// Set our own 32-byte raw key material in the KeyProvider so LiveKit
    /// encrypts our outgoing tracks with AES-GCM.
    pub fn set_own_frame_key(&self, raw_key: &[u8], index: i32) {
        info!(
            "e2ee: set own frame key index={index} identity={}",
            self.local_identity
        );
        let identity: ParticipantIdentity = self.local_identity.clone().into();
        self.shared
            .key_provider
            .set_key(&identity, index, raw_key.to_vec());
        // Storing a key does not switch to it: the senders keep encrypting
        // with the index they have until told otherwise.
        *self.shared.own_key_index.lock() = index;
        use_own_key_index(&self.room, &self.shared);
    }

    /// Apply a peer's key to the matching participants of this connection.
    pub fn apply_peer_key(
        &self,
        sender_user_id: &str,
        sender_device_id: &str,
        index: i32,
        raw_key: &[u8],
    ) -> usize {
        self.shared
            .apply_one_to(&self.room, sender_user_id, sender_device_id, index, raw_key)
    }

    /// Apply every stored peer key to this connection's current participants.
    pub fn apply_all_peer_keys(&self) {
        self.shared.apply_all_to(&self.room);
    }

    /// Re-emit the shown remote participants with their current capabilities.
    #[cfg(any(feature = "world", test))]
    pub fn refresh_participants(&self) {
        if let Some(ref f) = self.filter {
            for (identity, rp) in self.room.remote_participants() {
                f.refresh(self.session_id, identity.as_str(), || {
                    participant_info(&rp, &f.members, self.room.e2ee_manager().enabled())
                });
            }
        }
    }

    pub async fn disconnect(&self) {
        let _ = self.room.close().await;
        self.event_task.abort();
        #[cfg(any(feature = "world", test))]
        {
            self.world_sender.stop();
            self.world_transport.stop();
        }
    }
}

/// A subscribe-only connection to another homeserver's SFU. Members on other
/// SFUs publish there (multi-SFU); we never publish on it.
pub struct RemoteSfuRoom {
    room: Arc<Room>,
    session_id: u64,
    filter: Option<Arc<FilteredSink>>,
    shared: SharedKeys,
    event_task: AbortHandle,
}

impl RemoteSfuRoom {
    pub async fn connect(
        server_url: &str,
        jwt: &str,
        session_id: u64,
        sink: Option<Arc<dyn RtcEventSink>>,
        use_e2ee: bool,
        shared: SharedKeys,
        sfu_url: &str,
        members: MemberTransports,
    ) -> anyhow::Result<Self> {
        let mut room_options = RoomOptions::default();
        if use_e2ee {
            room_options.encryption = Some(E2eeOptions {
                encryption_type: EncryptionType::Gcm,
                key_provider: shared.key_provider.clone(),
            });
        }
        let (room, events) = Room::connect(server_url, jwt, room_options).await?;
        let room = Arc::new(room);
        // One filter for the event task, `recheck_participants` and
        // `disconnect`, so they share the set of shown identities.
        let filter = FilteredSink::wrap(sink, sfu_url, &members, SfuRole::Remote, None);
        let event_task = spawn_event_task(
            Arc::clone(&room),
            events,
            session_id,
            filter.clone().map(|f| f as Arc<dyn RtcEventSink>),
            shared.clone(),
            members.clone(),
            use_e2ee,
            None,
            #[cfg(any(feature = "world", test))]
            None,
        );
        info!("rtc: connected to remote SFU {server_url} (session {session_id})");
        Ok(Self {
            room,
            session_id,
            filter,
            shared,
            event_task,
        })
    }

    pub fn apply_peer_key(
        &self,
        sender_user_id: &str,
        sender_device_id: &str,
        index: i32,
        raw_key: &[u8],
    ) -> usize {
        self.shared
            .apply_one_to(&self.room, sender_user_id, sender_device_id, index, raw_key)
    }

    pub fn apply_all_peer_keys(&self) {
        self.shared.apply_all_to(&self.room);
    }

    /// Re-emit the shown remote participants with their current capabilities.
    #[cfg(any(feature = "world", test))]
    pub fn refresh_participants(&self) {
        if let Some(ref f) = self.filter {
            for (identity, rp) in self.room.remote_participants() {
                f.refresh(self.session_id, identity.as_str(), || {
                    participant_info(&rp, &f.members, self.room.e2ee_manager().enabled())
                });
            }
        }
    }

    /// Re-judge this SFU's participants against the current member map: show
    /// ones whose membership has synced since they joined, and retract ones
    /// that are no longer members publishing here.
    pub fn recheck_participants(&self) {
        if let Some(ref f) = self.filter {
            for (identity, rp) in self.room.remote_participants() {
                f.recheck(self.session_id, identity.as_str(), || {
                    participant_info(&rp, &f.members, self.room.e2ee_manager().enabled())
                });
            }
        }
    }

    /// The connection dropped for good (LiveKit's own reconnects included):
    /// its event task has ended.
    pub fn is_dead(&self) -> bool {
        self.event_task.is_finished()
    }

    /// Leave this SFU. Its participants vanish from the call, and LiveKit will
    /// not report that once we are disconnected, so tell the UI ourselves.
    pub async fn disconnect(&self) {
        if let Some(ref f) = self.filter {
            f.retract_all(self.session_id);
        }
        let _ = self.room.close().await;
        self.event_task.abort();
    }
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

/// True when a plane of `rows` rows of `width` bytes, `stride` bytes apart, fits in
/// `src`. A stride narrower than the row would overlap rows, so it is refused too.
fn plane_fits(src: &[u8], width: usize, rows: usize, stride: usize) -> bool {
    if stride < width {
        return false;
    }
    if rows == 0 {
        return true;
    }
    (rows - 1)
        .checked_mul(stride)
        .and_then(|n| n.checked_add(width))
        .is_some_and(|needed| src.len() >= needed)
}

/// The three planes of a frame, when every plane fits its stride; `None` otherwise.
/// Nothing is allocated or copied for a frame that does not fit.
fn planes_fit(
    y: &[u8],
    u: &[u8],
    v: &[u8],
    width: usize,
    height: usize,
    stride_y: usize,
    stride_u: usize,
    stride_v: usize,
) -> bool {
    let h_uv = (height + 1) / 2;
    let w_uv = (width + 1) / 2;
    plane_fits(y, width, height, stride_y)
        && plane_fits(u, w_uv, h_uv, stride_u)
        && plane_fits(v, w_uv, h_uv, stride_v)
}

/// Packs the three planes of a camera or screen frame into an I420 buffer, copying
/// each row so that source padding is dropped. `None` if a plane does not fit.
fn i420_from_planes(
    y: &[u8],
    u: &[u8],
    v: &[u8],
    width: u32,
    height: u32,
    stride_y: u32,
    stride_u: u32,
    stride_v: u32,
) -> Option<I420Buffer> {
    let (w, h) = (width as usize, height as usize);
    let (sy, su, sv) = (stride_y as usize, stride_u as usize, stride_v as usize);
    if !planes_fit(y, u, v, w, h, sy, su, sv) {
        return None;
    }
    let h_uv = (h + 1) / 2;
    let w_uv = (w + 1) / 2;
    let mut buf = I420Buffer::new(width, height);
    {
        let (dy, du, dv) = buf.data_mut();
        copy_plane(y, dy, w, h, sy);
        copy_plane(u, du, w_uv, h_uv, su);
        copy_plane(v, dv, w_uv, h_uv, sv);
    }
    Some(buf)
}

/// Copy one I420 plane from a (possibly padded) source into a tightly-packed
/// destination. `src` has `stride` bytes per row; `dst` has exactly
/// `width * rows` bytes (no padding). Panics only if `dst` is smaller than
/// `width * rows` â€” that invariant is guaranteed by `I420Buffer::new`.
fn copy_plane(src: &[u8], dst: &mut [u8], width: usize, rows: usize, stride: usize) {
    if stride == width {
        // Fast path: already tightly packed.
        let len = width * rows;
        dst[..len].copy_from_slice(&src[..len]);
    } else {
        for row in 0..rows {
            let src_off = row * stride;
            let dst_off = row * width;
            dst[dst_off..dst_off + width].copy_from_slice(&src[src_off..src_off + width]);
        }
    }
}

// ---------------------------------------------------------------------------
// Background event task
// ---------------------------------------------------------------------------

/// Point every sender cryptor of ours at the key in use. A new cryptor starts
/// at index 0, so this also runs for each track published later.
fn use_own_key_index(room: &Room, shared: &SharedKeys) {
    let me = room.local_participant().identity();
    // Held across the loop: a rotation and a publish arrive on different
    // threads, and the older index must not be applied last.
    let index = shared.own_key_index.lock();
    for ((identity, _), cryptor) in room.e2ee_manager().frame_cryptors() {
        if identity == me {
            cryptor.set_key_index(*index);
        }
    }
}

/// LiveKit enables a track at the end of every publish, including the
/// republish after a full reconnect, and muting an already-muted track does
/// nothing. So put a muted track back to silence after each publish.
fn silence_if_muted(track: &LocalTrack) {
    if !track.is_muted() {
        return;
    }
    match track {
        LocalTrack::Audio(t) => t.disable(),
        LocalTrack::Video(t) => t.disable(),
    }
}

/// Aborts a task when dropped.
struct AbortOnDrop(AbortHandle);

impl Drop for AbortOnDrop {
    fn drop(&mut self) {
        self.0.abort();
    }
}

fn spawn_event_task(
    room: Arc<Room>,
    mut events: tokio::sync::mpsc::UnboundedReceiver<RoomEvent>,
    session_id: u64,
    sink: Option<Arc<dyn RtcEventSink>>,
    shared: SharedKeys,
    members: MemberTransports,
    use_e2ee: bool,
    on_primary_ended: Option<PrimaryEnded>,
    #[cfg(any(feature = "world", test))] world_transport: Option<Arc<WorldTransport>>,
) -> AbortHandle {
    // Only the world data tracks need to know whether the call is encrypted.
    #[cfg(not(any(feature = "world", test)))]
    let _ = use_e2ee;
    tokio::spawn(async move {
        // World data tracks we read; dropping this (the loop ends or the task is aborted)
        // stops every reader.
        #[cfg(any(feature = "world", test))]
        let mut world_readers = WorldReaders::default();
        // Created on the first remote audio track; stops with this task.
        let mut audio_mixer: Option<RemoteAudioMixer> = None;
        // A track's stream does not end when the track does: each reader is
        // aborted on unsubscribe, or with this task.
        let mut readers: std::collections::HashMap<TrackSid, AbortOnDrop> = Default::default();
        while let Some(event) = events.recv().await {
            match event {
                RoomEvent::Connected {
                    participants_with_tracks,
                } => {
                    // Fires once at join time and contains ALL participants who were
                    // already in the room before us. livekit-rs does NOT emit
                    // ParticipantConnected for these pre-existing participants.
                    for (participant, _pubs) in &participants_with_tracks {
                        if let Some(ref s) = sink {
                            s.on_participant_joined(
                                session_id,
                                participant_info(
                                    participant,
                                    &members,
                                    room.e2ee_manager().enabled(),
                                ),
                            );
                        }
                        // Apply any stored E2EE keys for this participant.
                        apply_pending_for(
                            &shared.key_provider,
                            &shared.pending.lock(),
                            &shared.identities,
                            &participant.identity(),
                        );
                    }
                    // TrackSubscribed events for these participants' tracks will
                    // follow asynchronously once WebRTC subscription negotiation
                    // completes â€” handled by the TrackSubscribed arm below.
                }
                RoomEvent::ConnectionStateChanged(state) => {
                    info!("rtc: connection state â†’ {state:?}");
                }
                RoomEvent::LocalTrackPublished { track, .. } => {
                    info!("rtc: local track published: {:?}", track.kind());
                    use_own_key_index(&room, &shared);
                }
                // A full reconnect publishes our tracks again.
                RoomEvent::LocalTrackRepublished { track, .. } => {
                    silence_if_muted(&track);
                    use_own_key_index(&room, &shared);
                }
                RoomEvent::LocalTrackSubscribed { .. } => {}
                RoomEvent::TrackSubscriptionFailed {
                    participant, error, ..
                } => {
                    warn!(
                        "rtc: track subscription failed for {}: {error}",
                        participant.identity()
                    );
                }
                RoomEvent::ParticipantEncryptionStatusChanged { .. } => {}
                RoomEvent::ParticipantConnected(p) => {
                    info!("rtc: participant connected: {}", p.identity());
                    if let Some(ref s) = sink {
                        s.on_participant_joined(
                            session_id,
                            participant_info(&p, &members, room.e2ee_manager().enabled()),
                        );
                    }
                    apply_pending_for(
                        &shared.key_provider,
                        &shared.pending.lock(),
                        &shared.identities,
                        &p.identity(),
                    );
                }
                RoomEvent::ParticipantDisconnected(p) => {
                    info!("rtc: participant disconnected: {}", p.identity());
                    if let Some(ref s) = sink {
                        s.on_participant_left(session_id, p.identity().as_str());
                    }
                    #[cfg(any(feature = "world", test))]
                    world_readers.remove_participant(p.identity().as_str());
                }
                RoomEvent::TrackSubscribed {
                    track,
                    publication,
                    participant,
                } => {
                    // The publication's encryption label can change after
                    // LiveKit chose whether to attach a decryptor, which it
                    // does before raising this event: ask for the decryptor.
                    let e2ee = room.e2ee_manager();
                    if e2ee.enabled()
                        && !e2ee
                            .frame_cryptors()
                            .contains_key(&(participant.identity(), publication.sid()))
                    {
                        warn!(
                            "rtc: ignoring unencrypted {:?} track from {} in an encrypted call",
                            track.kind(),
                            participant.identity()
                        );
                        publication.set_subscribed(false);
                        continue;
                    }
                    info!(
                        "rtc: TrackSubscribed from {} kind={:?}",
                        participant.identity(),
                        track.kind()
                    );
                    // Re-emit participant state now that publications are populated.
                    // At ParticipantConnected time the publication list is empty
                    // (0 pubs), so is_video_muted=true and the tile shows an avatar
                    // even though frames are arriving. Refreshing here fixes that.
                    if let Some(ref s) = sink {
                        s.on_participant_updated(
                            session_id,
                            participant_info(
                                &participant,
                                &members,
                                room.e2ee_manager().enabled(),
                            ),
                        );
                    }
                    let pid = participant.identity().as_str().to_owned();
                    match track {
                        RemoteTrack::Video(video_track) => {
                            // Which stream this is: ask the track itself, not
                            // "does this participant have a screenshare
                            // publication anywhere" — a participant who is
                            // publishing both camera and screen at once (e.g.
                            // screen share was already running when we joined,
                            // so both TrackSubscribed events land close
                            // together) would otherwise classify both tracks
                            // the same way, sending both streams to one tile
                            // while the other shows only an avatar.
                            let is_screen = video_track.source() == TrackSource::Screenshare;
                            let sink2 = sink.clone();
                            let vif = Arc::new(AtomicBool::new(false));
                            let sid = session_id;
                            let pid2 = pid.clone();
                            let rtc = video_track.rtc_track();
                            let is_scr = is_screen;
                            let reader = tokio::spawn(async move {
                                let mut stream = NativeVideoStream::new(rtc);
                                while let Some(frame) = stream.next().await {
                                    if vif
                                        .compare_exchange(
                                            false,
                                            true,
                                            Ordering::Acquire,
                                            Ordering::Relaxed,
                                        )
                                        .is_err()
                                    {
                                        continue;
                                    }
                                    if let Some(ref s) = sink2 {
                                        // The per-pixel conversion is CPU work, so it runs
                                        // on the blocking pool; the two runtime workers stay
                                        // free for sync and sends. The in-flight flag above
                                        // still allows one conversion per track at a time.
                                        let converted = tokio::task::spawn_blocking(move || {
                                            let rgba = i420_to_rgba(&frame)?;
                                            let buf = frame.buffer.as_ref();
                                            Some((buf.width(), buf.height(), rgba))
                                        })
                                        .await;
                                        if let Ok(Some((w, h, rgba))) = converted {
                                            if is_scr {
                                                s.on_screen_frame(sid, &pid2, w, h, rgba);
                                            } else {
                                                s.on_video_frame(sid, &pid2, w, h, rgba);
                                            }
                                        }
                                    }
                                    vif.store(false, Ordering::Release);
                                }
                            });
                            readers.insert(publication.sid(), AbortOnDrop(reader.abort_handle()));
                        }
                        RemoteTrack::Audio(audio_track) => {
                            // Every audio track (mic, screen-share audio, other
                            // participants) goes through one mixer: the UI plays a
                            // single stream, and pushing tracks to it directly
                            // interleaves them into distorted audio.
                            if let Some(ref s) = sink {
                                let mixer = audio_mixer.get_or_insert_with(|| {
                                    RemoteAudioMixer::spawn(
                                        Arc::clone(s),
                                        session_id,
                                        room.local_participant().identity().as_str().to_owned(),
                                    )
                                });
                                let handle = mixer.add_track(pid);
                                let rtc = audio_track.rtc_track();
                                let reader = tokio::spawn(async move {
                                    // Request 48kHz mono to match our capture format.
                                    let mut stream = NativeAudioStream::new(rtc, 48_000, 1);
                                    while let Some(frame) = stream.next().await {
                                        handle.push(&frame.data);
                                    }
                                });
                                readers
                                    .insert(publication.sid(), AbortOnDrop(reader.abort_handle()));
                            }
                        }
                    }
                }
                RoomEvent::TrackUnsubscribed { publication, .. } => {
                    readers.remove(&publication.sid());
                }
                RoomEvent::TrackMuted { participant, .. } => {
                    if let Some(ref s) = sink {
                        let identity = participant.identity();
                        if let Some(rp) = room.remote_participants().get(&identity) {
                            s.on_participant_updated(
                                session_id,
                                participant_info(
                                    &rp,
                                    &members,
                                    room.e2ee_manager().enabled(),
                                ),
                            );
                        } else if on_primary_ended.is_some()
                            && identity == room.local_participant().identity()
                        {
                            s.on_participant_updated(
                                session_id,
                                local_participant_info(&room.local_participant(), &members),
                            );
                        }
                    }
                }
                RoomEvent::TrackUnmuted { participant, .. } => {
                    if let Some(ref s) = sink {
                        let identity = participant.identity();
                        if let Some(rp) = room.remote_participants().get(&identity) {
                            s.on_participant_updated(
                                session_id,
                                participant_info(
                                    &rp,
                                    &members,
                                    room.e2ee_manager().enabled(),
                                ),
                            );
                        } else if on_primary_ended.is_some()
                            && identity == room.local_participant().identity()
                        {
                            s.on_participant_updated(
                                session_id,
                                local_participant_info(&room.local_participant(), &members),
                            );
                        }
                    }
                }
                RoomEvent::TrackUnpublished { participant, .. } => {
                    // Authoritative signal that a remote participant's track
                    // (e.g. their screen share) is gone — refresh their info
                    // so is_screen_sharing recomputes to false and the ":screen"
                    // tile is removed, even if a TrackMuted event was missed.
                    if let Some(ref s) = sink {
                        s.on_participant_updated(
                            session_id,
                            participant_info(
                                &participant,
                                &members,
                                room.e2ee_manager().enabled(),
                            ),
                        );
                    }
                }
                RoomEvent::Reconnecting => {
                    warn!("rtc: livekit reconnectingâ€¦");
                }
                RoomEvent::Reconnected => {
                    info!("rtc: livekit reconnected");
                    #[cfg(any(feature = "world", test))]
                    if let (Some(t), true) = (&world_transport, members.local_world()) {
                        t.on_reconnected();
                    }
                }
                RoomEvent::Disconnected { reason } => {
                    info!("rtc: room disconnected: {reason:?}");
                    // Only the primary (publishing) connection ends the call.
                    // A dropped remote SFU is retried by the SFU reconciler.
                    if let Some(on_ended) = &on_primary_ended {
                        if on_ended() {
                            if let Some(ref s) = sink {
                                s.on_session_ended(session_id, &format!("{reason:?}"));
                            }
                        }
                    }
                    break;
                }
                #[cfg(any(feature = "world", test))]
                RoomEvent::DataReceived {
                    payload,
                    topic,
                    participant: Some(p),
                    ..
                } => {
                    let identity = p.identity();
                    let capable = members.world_capable(identity.as_str());
                    if world_stream::accept_packet(
                        topic.as_deref(),
                        payload.len(),
                        use_e2ee,
                        p.is_encrypted(),
                        capable,
                    ) {
                        if let Some(ref s) = sink {
                            s.on_world_frame(session_id, identity.as_str(), &payload);
                        }
                    } else if use_e2ee
                        && capable
                        && !p.is_encrypted()
                        && topic.as_deref() == Some(WORLD_CAPABILITY)
                        && world_readers.warn_once(identity.as_str(), "plaintext packets")
                    {
                        warn!(
                            "rtc: dropping unencrypted world packets from {identity} in an encrypted call"
                        );
                    }
                }
                #[cfg(any(feature = "world", test))]
                RoomEvent::DataTrackPublished(track) => {
                    let publisher = track.publisher_identity().to_owned();
                    let info = track.info();
                    if info.name() != WORLD_CAPABILITY {
                        continue;
                    }
                    // Membership may not have synced yet, so capability and the
                    // participant filter are judged per frame in the reader.
                    if !world_stream::accept_track(info.name(), info.uses_e2ee(), use_e2ee) {
                        if world_readers.warn_once(&publisher, "unencrypted track") {
                            warn!(
                                "rtc: refusing unencrypted world data track from {publisher} in an encrypted call"
                            );
                        }
                        continue;
                    }
                    let sid = info.sid();
                    let reader = spawn_world_reader(
                        track,
                        publisher.clone(),
                        session_id,
                        sink.clone(),
                        members.clone(),
                    );
                    world_readers.insert(sid, publisher, reader);
                }
                #[cfg(any(feature = "world", test))]
                RoomEvent::DataTrackUnpublished(sid) => {
                    world_readers.remove_track(&sid);
                }
                other => {
                    tracing::debug!("rtc: unhandled event: {other:?}");
                }
            }
        }
    })
    .abort_handle()
}

/// Whether a remote track may be played. LiveKit attaches no decryptor to a
/// publication that says it is unencrypted and hands its frames through, so in
/// an encrypted call anyone able to join the SFU room could inject media.
fn media_accepted(require_e2ee: bool, encryption: EncryptionType) -> bool {
    !require_e2ee || encryption != EncryptionType::None
}

/// The world data tracks one connection reads, and the once-per-participant warnings.
#[cfg(any(feature = "world", test))]
#[derive(Default)]
struct WorldReaders {
    readers: HashMap<DataTrackSid, (String, AbortHandle)>,
    warned: HashSet<(String, &'static str)>,
}

#[cfg(any(feature = "world", test))]
impl WorldReaders {
    fn insert(&mut self, sid: DataTrackSid, publisher: String, reader: AbortHandle) {
        if let Some((_, old)) = self.readers.insert(sid, (publisher, reader)) {
            old.abort();
        }
    }

    fn remove_track(&mut self, sid: &DataTrackSid) {
        if let Some((_, reader)) = self.readers.remove(sid) {
            reader.abort();
        }
    }

    fn remove_participant(&mut self, identity: &str) {
        self.readers.retain(|_, (publisher, reader)| {
            let keep = publisher != identity;
            if !keep {
                reader.abort();
            }
            keep
        });
    }

    /// True the first time `kind` is reported for `identity` on this connection.
    fn warn_once(&mut self, identity: &str, kind: &'static str) -> bool {
        self.warned.insert((identity.to_owned(), kind))
    }
}

#[cfg(any(feature = "world", test))]
impl Drop for WorldReaders {
    fn drop(&mut self) {
        for (_, reader) in self.readers.values() {
            reader.abort();
        }
    }
}

/// Subscribes to a remote world data track and forwards each frame to the sink.
#[cfg(any(feature = "world", test))]
fn spawn_world_reader(
    track: RemoteDataTrack,
    identity: String,
    session_id: u64,
    sink: Option<Arc<dyn RtcEventSink>>,
    members: MemberTransports,
) -> AbortHandle {
    tokio::spawn(async move {
        let mut stream = match track.subscribe().await {
            Ok(stream) => stream,
            Err(e) => {
                tracing::debug!("rtc: world track subscribe from {identity} failed: {e}");
                return;
            }
        };
        while let Some(frame) = stream.next().await {
            let payload = frame.payload();
            // The sink applies the participant filter itself.
            if world_stream::accept_track_frame(payload.len(), members.world_capable(&identity)) {
                if let Some(ref s) = sink {
                    s.on_world_frame(session_id, &identity, &payload);
                }
            }
        }
    })
    .abort_handle()
}

fn participant_info(
    p: &RemoteParticipant,
    members: &MemberTransports,
    require_e2ee: bool,
) -> RtcParticipantInfo {
    let identities = &members.1;
    let mut pubs = p.track_publications();
    pubs.retain(|_, pub_| media_accepted(require_e2ee, pub_.encryption_type()));
    let is_audio_muted = !pubs
        .values()
        .any(|pub_| is_microphone(pub_.kind(), pub_.source()) && !pub_.is_muted());
    let is_video_muted = !pubs
        .values()
        .any(|pub_| is_camera(pub_.kind(), pub_.source()) && !pub_.is_muted());
    let is_screen_sharing = pubs
        .values()
        .any(|pub_| pub_.source() == TrackSource::Screenshare && !pub_.is_muted());
    let identity = p.identity().as_str().to_owned();
    // Identity format from the JWT service: "{user_id}:{device_id}" where
    // user_id is a Matrix ID (@localpart:server_name, where server_name may
    // carry a port).  `split_identity` finds the device boundary, which is not
    // simply the second ':'.
    let (user_id, device_id) = identities
        .resolve(&identity)
        .unwrap_or_else(|| split_identity(&identity));
    #[cfg(any(feature = "world", test))]
    let identity_for_caps = identity.clone();
    RtcParticipantInfo {
        participant_id: identity,
        user_id,
        device_id,
        is_audio_muted,
        is_video_muted,
        is_screen_sharing,
        #[cfg(any(feature = "world", test))]
        world_capable: members.world_capable(&identity_for_caps),
        #[cfg(not(any(feature = "world", test)))]
        world_capable: false,
        is_local: false,
        ..Default::default()
    }
}

/// A screen share's audio and picture say nothing about the microphone or
/// camera. A publication without a source still counts.
fn is_microphone(kind: TrackKind, source: TrackSource) -> bool {
    kind == TrackKind::Audio && source != TrackSource::ScreenshareAudio
}

fn is_camera(kind: TrackKind, source: TrackSource) -> bool {
    kind == TrackKind::Video && source != TrackSource::Screenshare
}

fn local_participant_info(p: &LocalParticipant, members: &MemberTransports) -> RtcParticipantInfo {
    #[cfg(not(any(feature = "world", test)))]
    let _ = members;
    let pubs = p.track_publications();
    let is_audio_muted = !pubs
        .values()
        .any(|pub_| is_microphone(pub_.kind(), pub_.source()) && !pub_.is_muted());
    let is_video_muted = !pubs
        .values()
        .any(|pub_| is_camera(pub_.kind(), pub_.source()) && !pub_.is_muted());
    let is_screen_sharing = pubs
        .values()
        .any(|pub_| pub_.source() == TrackSource::Screenshare && !pub_.is_muted());
    let identity = p.identity().as_str().to_owned();
    let (user_id, device_id) = split_identity(&identity);
    RtcParticipantInfo {
        participant_id: identity,
        user_id,
        device_id,
        is_audio_muted,
        is_video_muted,
        is_screen_sharing,
        #[cfg(any(feature = "world", test))]
        world_capable: members.local_world(),
        #[cfg(not(any(feature = "world", test)))]
        world_capable: false,
        is_local: true,
        ..Default::default()
    }
}

/// Parse a LiveKit identity `{user_id}:{device_id}` (user_id =
/// `@localpart:server_name`) into `(user_id, Some(device_id))`.
///
/// The server name may be `host`, `host:port`, `[ipv6]` or `[ipv6]:port`, so
/// the user id can't be cut at a fixed colon. A `:<digits>:` directly after
/// the server name is a port; a bare `:<digits>` at the end is a device.
/// Returns `None` when the identity isn't `@...` (e.g. a hashed identity);
/// the device is `None` when the identity carries no device part.
fn parse_lk_identity(identity: &str) -> Option<(&str, Option<&str>)> {
    if !identity.starts_with('@') {
        return None;
    }
    let Some(first_colon) = identity.find(':') else {
        return Some((identity, None));
    };
    let server_start = first_colon + 1;
    let server = &identity[server_start..];
    let server_len = if server.starts_with('[') {
        match server.find(']') {
            Some(close) => close + 1,
            None => return Some((identity, None)),
        }
    } else {
        server.find(':').unwrap_or(server.len())
    };
    let server_end = server_start + server_len;
    let Some(after) = identity[server_end..].strip_prefix(':') else {
        return Some((identity, None));
    };
    let digits = after.bytes().take_while(u8::is_ascii_digit).count();
    if digits > 0 && after.as_bytes().get(digits) == Some(&b':') {
        let user_end = server_end + 1 + digits;
        return Some((&identity[..user_end], Some(&identity[user_end + 1..])));
    }
    Some((&identity[..server_end], Some(after)))
}

/// Extract the Matrix user ID prefix from a LiveKit participant identity.
///
/// LiveKit identities have the form `@localpart:server_name:device_id`.
/// Returns `Some("@localpart:server_name")` on success, `None` if the format
/// is unexpected (not a Matrix user ID, or no device part).
#[cfg(test)]
fn matrix_user_id_from_lk_identity(identity: &str) -> Option<&str> {
    match parse_lk_identity(identity)? {
        (user, Some(_)) => Some(user),
        _ => None,
    }
}

/// Split a LiveKit identity string of the form `@localpart:server_name:device_id`
/// into `(user_id, device_id)`.  Returns the full string and an empty device_id
/// if the expected structure is not present.
fn split_identity(identity: &str) -> (String, String) {
    match parse_lk_identity(identity) {
        Some((user, Some(device))) => (user.to_owned(), device.to_owned()),
        _ => (identity.to_owned(), String::new()),
    }
}

/// Software I420 â†’ RGBA conversion from raw planes (BT.601 full-range).
/// Used for the local self-view loopback where we have the planes directly.
/// BT.601 full-range YUV â†’ RGBA using integer fixed-point (1/1024 units).
/// Avoids per-pixel f32 casts and floating-point multiplies.
#[inline(always)]
fn yuv_to_rgba_pixel(y: u8, u: u8, v: u8) -> [u8; 4] {
    let y = y as i32;
    let u = u as i32 - 128;
    let v = v as i32 - 128;
    let r = (y + ((1436 * v) >> 10)).clamp(0, 255) as u8;
    let g = (y - ((352 * u + 731 * v) >> 10)).clamp(0, 255) as u8;
    let b = (y + ((1815 * u) >> 10)).clamp(0, 255) as u8;
    [r, g, b, 255]
}

/// BT.601 limited-range YUV → RGBA: what WebRTC video decoders hand out.
#[inline(always)]
fn limited_yuv_to_rgba_pixel(y: u8, u: u8, v: u8) -> [u8; 4] {
    let c = 298 * (i32::from(y) - 16) + 128;
    let d = i32::from(u) - 128;
    let e = i32::from(v) - 128;
    let r = ((c + 409 * e) >> 8).clamp(0, 255) as u8;
    let g = ((c - 100 * d - 208 * e) >> 8).clamp(0, 255) as u8;
    let b = ((c + 516 * d) >> 8).clamp(0, 255) as u8;
    [r, g, b, 255]
}

fn i420_planes_to_rgba(
    y_plane: &[u8],
    u_plane: &[u8],
    v_plane: &[u8],
    width: u32,
    height: u32,
    stride_y: u32,
    stride_uv: u32,
) -> Vec<u8> {
    let w = width as usize;
    let h = height as usize;
    let sy = stride_y as usize;
    let suv = stride_uv as usize;
    let mut rgba = vec![0u8; w * h * 4];
    for row in 0..h {
        for col in 0..w {
            let px = yuv_to_rgba_pixel(
                y_plane[row * sy + col],
                u_plane[(row / 2) * suv + (col / 2)],
                v_plane[(row / 2) * suv + (col / 2)],
            );
            let idx = (row * w + col) * 4;
            rgba[idx..idx + 4].copy_from_slice(&px);
        }
    }
    rgba
}

/// Largest remote video frame shown, in pixels (4K UHD). The size comes from a
/// remote peer (or from whoever runs its SFU), and the RGBA copy is four bytes
/// a pixel, so a frame claiming more is dropped instead of allocated.
const MAX_REMOTE_FRAME_PIXELS: usize = 3840 * 2160;

/// Software I420 -> RGBA conversion (BT.601 limited range) of a received frame.
/// Returns None if the frame buffer isn't I420, or is too large or too short
/// for its claimed size.
fn i420_to_rgba(frame: &BoxVideoFrame) -> Option<Vec<u8>> {
    let buf = frame.buffer.as_ref();
    let w = buf.width() as usize;
    let h = buf.height() as usize;
    let i420 = buf.as_i420()?;
    let (y_data, u_data, v_data) = i420.data();
    remote_i420_to_rgba(w, h, y_data, u_data, v_data)
}

/// The checked part of [`i420_to_rgba`], on bare planes (tightly packed).
fn remote_i420_to_rgba(
    w: usize,
    h: usize,
    y_data: &[u8],
    u_data: &[u8],
    v_data: &[u8],
) -> Option<Vec<u8>> {
    if w == 0 || h == 0 || w > MAX_REMOTE_FRAME_PIXELS || h > MAX_REMOTE_FRAME_PIXELS {
        return None;
    }
    let px = w.checked_mul(h).filter(|&p| p <= MAX_REMOTE_FRAME_PIXELS)?;
    // Chroma is subsampled 2x2; an odd side rounds up.
    let cw = w.div_ceil(2);
    let chroma = cw * h.div_ceil(2);
    if y_data.len() < px || u_data.len() < chroma || v_data.len() < chroma {
        return None;
    }

    let mut rgba = vec![0u8; px * 4];
    for row in 0..h {
        for col in 0..w {
            let c = (row / 2) * cw + (col / 2);
            let rgb = limited_yuv_to_rgba_pixel(y_data[row * w + col], u_data[c], v_data[c]);
            let idx = (row * w + col) * 4;
            rgba[idx..idx + 4].copy_from_slice(&rgb);
        }
    }
    Some(rgba)
}

#[cfg(test)]
mod participant_filter_tests {
    use super::*;

    fn members(entries: &[(&str, &str, &str)]) -> MemberTransports {
        let m = MemberTransports::default();
        m.replace(
            entries
                .iter()
                .map(|(u, d, url)| ((u.to_string(), d.to_string()), url.to_string()))
                .collect(),
        );
        m
    }

    fn world_members(entries: &[(&str, &str, bool)]) -> MemberTransports {
        let m = members(
            &entries
                .iter()
                .map(|(u, d, _)| (*u, *d, "https://sfu.a"))
                .collect::<Vec<_>>(),
        );
        m.replace_world(
            entries
                .iter()
                .filter(|(_, _, w)| *w)
                .map(|(u, d, _)| (u.to_string(), d.to_string()))
                .collect(),
        );
        m
    }

    #[test]
    fn world_capable_is_per_device_raw_and_hashed() {
        let m = world_members(&[("@a:x", "A", true), ("@b:x", "B", false)]);
        assert!(m.world_capable("@a:x:A"));
        assert!(!m.world_capable("@b:x:B"));
        assert!(!m.world_capable("@c:x:C"));
        let id = crate::client::rtc::identity::livekit_participant_identity("@a:x", "mid1");
        m.identities().replace(HashMap::from([(
            id.clone(),
            ("@a:x".to_owned(), "A".to_owned()),
        )]));
        assert!(m.world_capable(&id));
    }

    #[test]
    fn another_device_of_the_same_user_counts() {
        let m = world_members(&[("@a:x", "A", true), ("@a:x", "B", true)]);
        assert!(m.any_other_world_capable("@a:x:A"));
        let alone = world_members(&[("@a:x", "A", true), ("@a:x", "B", false)]);
        assert!(!alone.any_other_world_capable("@a:x:A"));
    }

    #[test]
    fn any_other_world_capable_ignores_the_local_device() {
        let only_me = world_members(&[("@a:x", "A", true), ("@b:x", "B", false)]);
        assert!(!only_me.any_other_world_capable("@a:x:A"));
        let two = world_members(&[("@a:x", "A", true), ("@b:x", "B", true)]);
        assert!(two.any_other_world_capable("@a:x:A"));
        assert!(!world_members(&[]).any_other_world_capable("@a:x:A"));
    }

    #[test]
    fn hashed_identity_is_not_a_participant() {
        let m = members(&[]);
        assert!(!m.allows(
            "https://sfu.a",
            "W9SGZNapjtEwbxf1GgfA6thQiWT4zZvHrJHxWIj/lJs",
            SfuRole::Primary
        ));
    }

    #[test]
    fn hashed_publisher_is_allowed_on_its_sfu() {
        let id =
            crate::client::rtc::identity::livekit_participant_identity("@b:matrix.org", "mid1");
        let m = members(&[("@b:matrix.org", "DEV", "https://sfu.matrix.org")]);
        m.identities().replace(HashMap::from([(
            id.clone(),
            ("@b:matrix.org".to_owned(), "DEV".to_owned()),
        )]));
        assert!(m.allows("https://sfu.matrix.org", &id, SfuRole::Primary));
        assert!(
            !m.allows("https://sfu.gnomos.org", &id, SfuRole::Primary),
            "subscribe-only copy elsewhere"
        );
    }

    #[test]
    fn unknown_hashed_identity_is_still_a_phantom() {
        let m = members(&[]);
        m.identities().replace(HashMap::from([(
            "known".to_owned(),
            ("@b:x".to_owned(), "D".to_owned()),
        )]));
        assert!(!m.allows(
            "https://sfu.a",
            "W9SGZNapjtEwbxf1GgfA6thQiWT4zZvHrJHxWIj/lJs",
            SfuRole::Primary
        ));
    }

    #[test]
    fn keys_reach_a_hashed_participant() {
        let shared = SharedKeys::with_identities(IdentityMap::default());
        shared.identities().replace(HashMap::from([(
            "hashedid".to_owned(),
            ("@b:x".to_owned(), "PHONE".to_owned()),
        )]));
        assert!(shared.owner_matches("hashedid", "@b:x", "PHONE"));
        assert!(!shared.owner_matches("hashedid", "@b:x", "LAPTOP"));
        assert!(!shared.owner_matches("otherid", "@b:x", "PHONE"));
        // Legacy identities keep working.
        assert!(shared.owner_matches("@b:x:PHONE", "@b:x", "PHONE"));
    }

    #[test]
    fn member_only_counts_on_the_sfu_it_publishes_on() {
        let m = members(&[("@b:matrix.org", "DEV", "https://sfu.matrix.org")]);
        assert!(m.allows(
            "https://sfu.matrix.org",
            "@b:matrix.org:DEV",
            SfuRole::Primary
        ));
        // Element's subscribe-only connection to our SFU carries the same identity.
        assert!(!m.allows(
            "https://sfu.gnomos.org",
            "@b:matrix.org:DEV",
            SfuRole::Primary
        ));
    }

    #[test]
    fn unknown_member_is_allowed_on_primary_only() {
        let m = members(&[]);
        assert!(m.allows("https://sfu.a", "@c:x.org:DEV", SfuRole::Primary));
        assert!(!m.allows("https://sfu.a", "@c:x.org:DEV", SfuRole::Remote));
    }

    #[test]
    fn remote_sfu_shows_only_members_published_there() {
        let m = members(&[
            ("@b:matrix.org", "DEV", "https://lk.mallory"),
            ("@c:x", "D", "https://sfu.c"),
            ("@d:x", "D", ""),
        ]);
        let sfu = "https://lk.mallory";
        assert!(m.allows(sfu, "@b:matrix.org:DEV", SfuRole::Remote));
        // Another device of a member, a non-member, a member publishing
        // elsewhere and one with an unusable transport are all refused.
        assert!(!m.allows(sfu, "@b:matrix.org:OTHERDEV", SfuRole::Remote));
        assert!(!m.allows(sfu, "@carol:x:D", SfuRole::Remote));
        assert!(!m.allows(sfu, "@c:x:D", SfuRole::Remote));
        assert!(!m.allows(sfu, "@d:x:D", SfuRole::Remote));
    }

    #[test]
    fn hashed_identity_on_remote_needs_a_member_there() {
        let id =
            crate::client::rtc::identity::livekit_participant_identity("@b:matrix.org", "mid1");
        let m = members(&[("@b:matrix.org", "DEV", "https://sfu.b")]);
        m.identities().replace(HashMap::from([(
            id.clone(),
            ("@b:matrix.org".to_owned(), "DEV".to_owned()),
        )]));
        assert!(m.allows("https://sfu.b", &id, SfuRole::Remote));
        assert!(!m.allows("https://sfu.other", &id, SfuRole::Remote));
        assert!(!m.allows(
            "https://sfu.b",
            "W9SGZNapjtEwbxf1GgfA6thQiWT4zZvHrJHxWIj/lJs",
            SfuRole::Remote
        ));
    }

    #[test]
    fn a_device_key_only_matches_that_device() {
        assert!(key_owner_matches("@b:x.org:PHONE", "@b:x.org", "PHONE"));
        assert!(!key_owner_matches("@b:x.org:LAPTOP", "@b:x.org", "PHONE"));
        assert!(!key_owner_matches("@c:x.org:PHONE", "@b:x.org", "PHONE"));
    }

    #[test]
    fn a_key_without_a_device_matches_every_device_of_the_user() {
        assert!(key_owner_matches("@b:x.org:PHONE", "@b:x.org", ""));
        assert!(key_owner_matches("@b:x.org:LAPTOP", "@b:x.org", ""));
        assert!(key_owner_matches("@b:x.org", "@b:x.org", "PHONE"));
        assert!(!key_owner_matches("@bob:x.org:PHONE", "@b:x.org", ""));
    }

    #[test]
    fn a_server_name_with_a_port_still_matches_its_device() {
        assert!(key_owner_matches(
            "@b:x.org:8448:PHONE",
            "@b:x.org:8448",
            "PHONE"
        ));
        assert!(!key_owner_matches(
            "@b:x.org:8448:LAPTOP",
            "@b:x.org:8448",
            "PHONE"
        ));
        assert!(key_owner_matches(
            "@b:x.org:8448:PHONE",
            "@b:x.org:8448",
            ""
        ));
        // A different user, whose id is this one's without the port.
        assert!(!key_owner_matches(
            "@b:x.org:8448:PHONE",
            "@b:x.org",
            "PHONE"
        ));
    }

    #[test]
    fn an_empty_device_key_does_not_leak_to_a_ported_server_user() {
        assert!(!key_owner_matches("@b:x.org:8448:PHONE", "@b:x.org", ""));
        assert!(key_owner_matches(
            "@b:x.org:8448:PHONE",
            "@b:x.org:8448",
            ""
        ));
        assert!(key_owner_matches("@b:x.org:8448", "@b:x.org:8448", ""));
        assert!(key_owner_matches(
            "@b:[::1]:8448:PHONE",
            "@b:[::1]:8448",
            ""
        ));
        assert!(!key_owner_matches("@b:[::1]:8448:PHONE", "@b:[::1]", ""));
    }
}

#[cfg(test)]
mod helper_tests {
    use super::*;

    #[test]
    fn a_screen_share_is_neither_camera_nor_microphone() {
        assert!(!is_camera(TrackKind::Video, TrackSource::Screenshare));
        assert!(!is_microphone(
            TrackKind::Audio,
            TrackSource::ScreenshareAudio
        ));
        assert!(is_camera(TrackKind::Video, TrackSource::Camera));
        assert!(is_microphone(TrackKind::Audio, TrackSource::Unknown));
    }
    use std::sync::Mutex;

    #[tokio::test]
    async fn a_muted_track_stays_silent_after_being_published_again() {
        let source = NativeVideoSource::new(
            livekit::webrtc::video_source::VideoResolution {
                width: 16,
                height: 16,
            },
            false,
        );
        let track = LocalVideoTrack::create_video_track("t", RtcVideoSource::Native(source));
        track.mute();
        track.enable(); // what publish_track does last
        silence_if_muted(&LocalTrack::Video(track.clone()));
        assert!(!track.rtc_track().enabled());

        track.unmute();
        silence_if_muted(&LocalTrack::Video(track.clone()));
        assert!(track.rtc_track().enabled());
    }

    #[test]
    fn an_encrypted_call_accepts_only_encrypted_media() {
        assert!(!media_accepted(true, EncryptionType::None));
        assert!(media_accepted(true, EncryptionType::Gcm));
        assert!(media_accepted(false, EncryptionType::None));
    }

    #[test]
    fn split_identity_separates_user_and_device() {
        assert_eq!(
            split_identity("@a:x.org:DEV"),
            ("@a:x.org".to_owned(), "DEV".to_owned())
        );
        // Anything after the second colon belongs to the device part.
        assert_eq!(
            split_identity("@a:x.org:DE:V"),
            ("@a:x.org".to_owned(), "DE:V".to_owned())
        );
    }

    #[test]
    fn split_identity_handles_ports_and_ipv6_server_names() {
        let cases = [
            ("@b:x.org:8448:PHONE", "@b:x.org:8448", "PHONE"),
            ("@b:x.org:8448:DE:V", "@b:x.org:8448", "DE:V"),
            ("@b:[::1]:PHONE", "@b:[::1]", "PHONE"),
            ("@b:[::1]:8448:PHONE", "@b:[::1]:8448", "PHONE"),
            // No further ':' after the digits: the digits are the device.
            ("@b:x.org:8448", "@b:x.org", "8448"),
        ];
        for (id, user, device) in cases {
            assert_eq!(
                split_identity(id),
                (user.to_owned(), device.to_owned()),
                "{id}"
            );
        }
        assert_eq!(
            matrix_user_id_from_lk_identity("@b:x.org:8448:PHONE"),
            Some("@b:x.org:8448")
        );
        assert_eq!(
            matrix_user_id_from_lk_identity("@b:[::1]:8448:P"),
            Some("@b:[::1]:8448")
        );
        assert_eq!(
            matrix_user_id_from_lk_identity("@b:[::1]:P"),
            Some("@b:[::1]")
        );
        assert_eq!(
            matrix_user_id_from_lk_identity("@b:x.org:8448"),
            Some("@b:x.org")
        );
    }

    #[test]
    fn split_identity_without_device_returns_whole_string() {
        for id in ["@a:x.org", "@a", "", "hashedidentity", "no:at:prefix"] {
            assert_eq!(split_identity(id), (id.to_owned(), String::new()), "{id}");
        }
    }

    #[test]
    fn matrix_user_id_from_identity_cuts_at_the_second_colon() {
        assert_eq!(
            matrix_user_id_from_lk_identity("@a:x.org:DEV"),
            Some("@a:x.org")
        );
        assert_eq!(
            matrix_user_id_from_lk_identity("@a:x.org:DE:V"),
            Some("@a:x.org")
        );
    }

    #[test]
    fn matrix_user_id_from_identity_rejects_non_matrix_identities() {
        assert_eq!(matrix_user_id_from_lk_identity("a:x.org:DEV"), None);
        assert_eq!(matrix_user_id_from_lk_identity("@a:x.org"), None);
        assert_eq!(matrix_user_id_from_lk_identity("@a"), None);
        assert_eq!(matrix_user_id_from_lk_identity(""), None);
    }

    #[test]
    fn key_owner_bare_user_identity_matches_regardless_of_device() {
        assert!(key_owner_matches("@a:x.org", "@a:x.org", ""));
        assert!(key_owner_matches("@a:x.org", "@a:x.org", "ANY"));
        assert!(!key_owner_matches("", "@a:x.org", "ANY"));
        // Prefix without the ':' separator is a different user.
        assert!(!key_owner_matches("@a:x.orgDEV", "@a:x.org", ""));
    }

    #[test]
    fn copy_plane_tightly_packed_copies_everything() {
        let src = [1u8, 2, 3, 4, 5, 6];
        let mut dst = [0u8; 6];
        copy_plane(&src, &mut dst, 3, 2, 3);
        assert_eq!(dst, src);
    }

    #[test]
    fn copy_plane_strips_row_padding() {
        // width 2, stride 4: each row has two padding bytes (9) to drop.
        let src = [1u8, 2, 9, 9, 3, 4, 9, 9];
        let mut dst = [0u8; 4];
        copy_plane(&src, &mut dst, 2, 2, 4);
        assert_eq!(dst, [1, 2, 3, 4]);
    }

    #[test]
    fn plane_fits_refuses_short_or_overlapping_planes() {
        // 2 rows of 3 bytes, stride 4: needs 4 + 3 = 7 bytes.
        assert!(plane_fits(&[0; 7], 3, 2, 4));
        assert!(!plane_fits(&[0; 6], 3, 2, 4));
        // A stride narrower than the row would overlap rows.
        assert!(!plane_fits(&[0; 64], 3, 2, 2));
        // No rows need no bytes at all.
        assert!(plane_fits(&[], 3, 0, 4));
    }

    #[test]
    fn planes_fit_checks_every_plane_at_its_own_size() {
        // 4x2 frame: Y is 4x2 (stride 4), chroma planes are 2x1 (stride 2).
        let y = [0u8; 8];
        let uv = [0u8; 2];
        assert!(planes_fit(&y, &uv, &uv, 4, 2, 4, 2, 2));
        // A short chroma plane is refused even when Y is fine.
        assert!(!planes_fit(&y, &[0u8; 1], &uv, 4, 2, 4, 2, 2));
        assert!(!planes_fit(&[0u8; 7], &uv, &uv, 4, 2, 4, 2, 2));
    }

    #[test]
    fn copy_plane_zero_rows_is_a_noop() {
        let mut dst = [7u8; 2];
        copy_plane(&[], &mut dst, 2, 0, 4);
        assert_eq!(dst, [7, 7]);
    }

    #[test]
    fn yuv_extremes_map_to_white_black_and_grey() {
        assert_eq!(yuv_to_rgba_pixel(255, 128, 128), [255, 255, 255, 255]);
        assert_eq!(yuv_to_rgba_pixel(0, 128, 128), [0, 0, 0, 255]);
        assert_eq!(yuv_to_rgba_pixel(128, 128, 128), [128, 128, 128, 255]);
    }

    #[test]
    fn received_frames_are_read_as_limited_range() {
        let grey =
            |y: u8| remote_i420_to_rgba(2, 2, &[y; 4], &[128], &[128]).unwrap()[..3].to_vec();
        assert_eq!(grey(16), [0, 0, 0]);
        assert_eq!(grey(235), [255, 255, 255]);
    }

    #[test]
    fn yuv_chroma_pushes_channels_the_right_way() {
        // High V (Cr) raises red and lowers green; high U (Cb) raises blue.
        let red = yuv_to_rgba_pixel(76, 85, 255);
        assert!(red[0] > 240 && red[1] < 10 && red[2] < 10, "{red:?}");
        let blue = yuv_to_rgba_pixel(29, 255, 107);
        assert!(blue[2] > 240 && blue[0] < 10, "{blue:?}");
        // Out-of-gamut input is clamped rather than wrapping.
        let hot = yuv_to_rgba_pixel(255, 255, 255);
        assert_eq!(hot[0], 255);
        assert_eq!(hot[3], 255);
    }

    #[test]
    fn i420_planes_to_rgba_has_expected_size_and_opaque_alpha() {
        let y = vec![255u8; 4 * 2];
        let u = vec![128u8; 2];
        let v = vec![128u8; 2];
        let out = i420_planes_to_rgba(&y, &u, &v, 4, 2, 4, 2);
        assert_eq!(out.len(), 4 * 2 * 4);
        assert!(out.chunks(4).all(|p| p == [255, 255, 255, 255]));
    }

    #[test]
    fn i420_planes_to_rgba_honours_strides_and_chroma_subsampling() {
        // 2x2 image, y stride 4 (2 padding bytes of 0xEE), uv stride 3.
        let y = [10u8, 200, 0xEE, 0xEE, 30, 100, 0xEE, 0xEE];
        let u = [128u8, 0xEE, 0xEE];
        let v = [128u8, 0xEE, 0xEE];
        let out = i420_planes_to_rgba(&y, &u, &v, 2, 2, 4, 3);
        let grey = |p: usize| out[p * 4];
        assert_eq!([grey(0), grey(1), grey(2), grey(3)], [10, 200, 30, 100]);
        for p in 0..4 {
            assert_eq!(&out[p * 4..p * 4 + 4], [grey(p), grey(p), grey(p), 255]);
        }
    }

    fn key(b: u8) -> SecretBytes {
        crate::client::rtc::e2ee::Secret::new(vec![b])
    }

    #[test]
    fn shared_keys_store_keeps_one_entry_per_device_and_index() {
        let keys = SharedKeys::with_identities(IdentityMap::default());
        keys.store("@a:x", "PHONE", 0, key(1));
        keys.store("@a:x", "PHONE", 1, key(2));
        keys.store("@a:x", "LAPTOP", 0, key(3));
        keys.store("@a:x", "PHONE", 0, key(4)); // overwrite
        let p = keys.pending.lock();
        assert_eq!(p.len(), 2);
        let by_device: HashMap<_, _> = p.iter().collect();
        let phone = by_device[&("@a:x".to_owned(), "PHONE".to_owned())];
        assert_eq!(phone.len(), 2);
        assert_eq!(**phone[&0], vec![4]);
        assert_eq!(**phone[&1], vec![2]);
        assert_eq!(
            **by_device[&("@a:x".to_owned(), "LAPTOP".to_owned())][&0],
            vec![3]
        );
    }

    #[test]
    fn keys_of_devices_that_left_are_dropped_after_a_grace_period() {
        let t0 = std::time::Instant::now();
        let mut p = PendingKeys::default();
        p.insert("@a:x", "PHONE", 0, key(1), t0);
        p.insert("@b:x", "TAB", 0, key(2), t0);
        p.insert("@c:x", "", 0, key(3), t0); // no device id: any device of @c
        let live = |u: &str, d: &str| u == "@a:x" && d == "PHONE";
        // Just stored: kept even though @b and @c are not live yet.
        p.retain_live(live, t0 + std::time::Duration::from_secs(5));
        assert_eq!(p.len(), 3);
        // Long enough: only the live device's keys remain.
        p.retain_live(live, t0 + PENDING_KEY_GRACE);
        assert_eq!(p.len(), 1);
        assert!(p.iter().all(|((u, d), _)| u == "@a:x" && d == "PHONE"));
    }

    #[test]
    fn a_long_lived_member_one_pass_omits_keeps_their_keys() {
        let t0 = std::time::Instant::now();
        let hour = std::time::Duration::from_secs(3600);
        let mut p = PendingKeys::default();
        p.insert("@a:x", "PHONE", 0, key(1), t0);
        let live = |u: &str, d: &str| u == "@a:x" && d == "PHONE";
        let nobody = |_: &str, _: &str| false;
        // Listed live over a long call; the key itself is hours old.
        p.retain_live(live, t0 + hour);
        // One pass whose member read left them out.
        p.retain_live(nobody, t0 + hour + std::time::Duration::from_secs(30));
        assert_eq!(p.len(), 1, "a single omission must not delete the key");
        // Listed again: the absence clock starts over.
        p.retain_live(live, t0 + hour + std::time::Duration::from_secs(31));
        p.retain_live(
            nobody,
            t0 + hour + std::time::Duration::from_secs(31) + PENDING_KEY_GRACE
                - std::time::Duration::from_secs(1),
        );
        assert_eq!(p.len(), 1);
        // Gone for the whole grace period.
        p.retain_live(
            nobody,
            t0 + hour + std::time::Duration::from_secs(31) + PENDING_KEY_GRACE,
        );
        assert_eq!(p.len(), 0);
    }

    #[test]
    fn retain_members_treats_a_deviceless_key_as_every_device_of_the_user() {
        let keys = SharedKeys::with_identities(IdentityMap::default());
        keys.store("@c:x", "", 0, key(3));
        keys.pending
            .lock()
            .retain_live(|_, _| false, std::time::Instant::now() + PENDING_KEY_GRACE);
        assert_eq!(keys.pending.lock().len(), 0);
        keys.store("@c:x", "", 0, key(3));
        keys.retain_members(&[("@c:x".to_owned(), "D".to_owned())].into_iter().collect());
        assert_eq!(keys.pending.lock().len(), 1);
    }

    #[test]
    fn a_secret_never_prints_its_value() {
        let k = crate::client::rtc::e2ee::Secret::new("hunter2-key-material".to_owned());
        assert!(!format!("{k:?}").contains("hunter2"));
        assert_eq!(k.clone(), k);
    }

    #[test]
    fn member_transports_replace_swaps_the_whole_map() {
        let m = MemberTransports::default();
        m.replace(HashMap::from([(
            ("@a:x".to_owned(), "D".to_owned()),
            "sfu1".to_owned(),
        )]));
        assert!(m.allows("sfu1", "@a:x:D", SfuRole::Primary));
        assert!(!m.allows("sfu2", "@a:x:D", SfuRole::Primary));
        m.replace(HashMap::new());
        // Unknown now, so allowed on the primary only.
        assert!(m.allows("sfu2", "@a:x:D", SfuRole::Primary));
        assert!(!m.allows("sfu2", "@a:x:D", SfuRole::Remote));
    }

    /// Records which participant ids reached the inner sink, per event kind.
    #[derive(Default)]
    struct Recorder(Mutex<Vec<String>>);

    impl RtcEventSink for Recorder {
        fn on_invitation(&self, room_id: &str, _: &str, _: &str, _: &str, _: u64, _: &str) {
            self.0.lock().unwrap().push(format!("invite:{room_id}"));
        }
        fn on_participant_joined(&self, _: u64, info: RtcParticipantInfo) {
            self.0
                .lock()
                .unwrap()
                .push(format!("joined:{}", info.participant_id));
        }
        fn on_participant_left(&self, _: u64, id: &str) {
            self.0.lock().unwrap().push(format!("left:{id}"));
        }
        fn on_participant_updated(&self, _: u64, info: RtcParticipantInfo) {
            self.0
                .lock()
                .unwrap()
                .push(format!("updated:{}", info.participant_id));
        }
        fn on_session_ended(&self, _: u64, reason: &str) {
            self.0.lock().unwrap().push(format!("ended:{reason}"));
        }
        fn on_video_frame(&self, _: u64, id: &str, _: u32, _: u32, _: Vec<u8>) {
            self.0.lock().unwrap().push(format!("video:{id}"));
        }
        fn on_screen_frame(&self, _: u64, id: &str, _: u32, _: u32, _: Vec<u8>) {
            self.0.lock().unwrap().push(format!("screen:{id}"));
        }
        fn on_audio_frame(&self, _: u64, id: &str, _: &[i16], _: u32, _: u32) {
            self.0.lock().unwrap().push(format!("audio:{id}"));
        }
        fn on_mixed_audio_frame(&self, _: u64, id: &str, _: &[i16], _: u32, _: u32) {
            self.0.lock().unwrap().push(format!("mixed:{id}"));
        }
    }

    fn info(id: &str) -> RtcParticipantInfo {
        RtcParticipantInfo {
            participant_id: id.to_owned(),
            ..Default::default()
        }
    }

    #[test]
    fn filtered_sink_wrap_of_none_is_none() {
        let m = MemberTransports::default();
        assert!(
            FilteredSink::wrap(None, "sfu", &m, SfuRole::Primary, Some("@me:x:D".into())).is_none()
        );
    }

    /// Keeps the participant infos and mixed/track audio a sink lets through.
    #[derive(Default)]
    struct Infos {
        updated: std::sync::Mutex<Vec<RtcParticipantInfo>>,
        video: std::sync::Mutex<usize>,
    }

    impl RtcEventSink for Infos {
        fn on_invitation(&self, _: &str, _: &str, _: &str, _: &str, _: u64, _: &str) {}
        fn on_participant_joined(&self, _: u64, info: RtcParticipantInfo) {
            self.updated.lock().unwrap().push(info);
        }
        fn on_participant_left(&self, _: u64, _: &str) {}
        fn on_participant_updated(&self, _: u64, info: RtcParticipantInfo) {
            self.updated.lock().unwrap().push(info);
        }
        fn on_session_ended(&self, _: u64, _: &str) {}
        fn on_video_frame(&self, _: u64, _: &str, _: u32, _: u32, _: Vec<u8>) {
            *self.video.lock().unwrap() += 1;
        }
        fn on_screen_frame(&self, _: u64, _: &str, _: u32, _: u32, _: Vec<u8>) {}
        fn on_audio_frame(&self, _: u64, _: &str, _: &[i16], _: u32, _: u32) {}
    }

    fn primary_for_strangers(encrypted: bool) -> (Arc<Infos>, MemberTransports, Arc<FilteredSink>) {
        let rec = Arc::new(Infos::default());
        let members = MemberTransports::default();
        let mut sink = FilteredSink::wrap(
            Some(rec.clone() as Arc<dyn RtcEventSink>),
            "sfu-here",
            &members,
            SfuRole::Primary,
            Some("@me:x:D".into()),
        )
        .unwrap();
        let s = Arc::get_mut(&mut sink).unwrap();
        s.grace = std::time::Duration::ZERO;
        s.encrypted = encrypted;
        (rec, members, sink)
    }

    #[test]
    fn someone_who_never_joins_in_the_room_is_flagged_and_silenced() {
        let (rec, members, sink) = primary_for_strangers(false);
        sink.on_participant_joined(1, info("@eve:x:D"));
        assert!(!rec.updated.lock().unwrap()[0].is_unverified, "grace first");
        assert!(sink.accepts_participant("@eve:x:D"));

        sink.recheck(1, "@eve:x:D", || info("@eve:x:D"));
        let got = rec.updated.lock().unwrap().last().unwrap().clone();
        assert!(got.is_unverified && got.hears_us);
        assert!(got.is_audio_muted && got.is_video_muted && !got.is_screen_sharing);
        assert!(!sink.accepts_participant("@eve:x:D"));
        sink.on_video_frame(1, "@eve:x:D", 1, 1, vec![0; 4]);
        assert_eq!(*rec.video.lock().unwrap(), 0);

        // Their membership arrives after all.
        members.set_known([("@eve:x".to_owned(), "D".to_owned())]);
        sink.recheck(1, "@eve:x:D", || info("@eve:x:D"));
        assert!(!rec.updated.lock().unwrap().last().unwrap().is_unverified);
        assert!(sink.accepts_participant("@eve:x:D"));
    }

    #[test]
    fn in_an_encrypted_call_a_stranger_is_only_flagged() {
        let (rec, _members, sink) = primary_for_strangers(true);
        sink.on_participant_joined(1, info("@eve:x:D"));
        sink.recheck(1, "@eve:x:D", || info("@eve:x:D"));
        let got = rec.updated.lock().unwrap().last().unwrap().clone();
        assert!(got.is_unverified && !got.hears_us);
        assert!(sink.accepts_participant("@eve:x:D"));
    }

    #[test]
    fn a_member_of_unknown_transport_is_not_a_stranger() {
        let (rec, members, sink) = primary_for_strangers(false);
        members.set_known([("@b:x".to_owned(), "D".to_owned())]);
        sink.on_participant_joined(1, info("@b:x:D"));
        sink.recheck(1, "@b:x:D", || info("@b:x:D"));
        assert!(rec.updated.lock().unwrap().iter().all(|i| !i.is_unverified));
    }

    #[test]
    fn filtered_sink_forwards_real_publishers_and_drops_phantoms() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        members.replace(HashMap::from([
            (("@b:x".to_owned(), "D".to_owned()), "sfu-here".to_owned()),
            (
                ("@c:x".to_owned(), "D".to_owned()),
                "sfu-elsewhere".to_owned(),
            ),
        ]));
        let sink = FilteredSink::wrap(
            Some(rec.clone() as Arc<dyn RtcEventSink>),
            "sfu-here",
            &members,
            SfuRole::Primary,
            Some("@me:x:D".into()),
        )
        .unwrap();

        sink.on_participant_joined(1, info("@b:x:D")); // publishes here
        sink.on_participant_joined(1, info("@c:x:D")); // publishes elsewhere
        sink.on_participant_joined(1, info("hashedidentity")); // not a matrix identity
        sink.on_participant_updated(1, info("@c:x:D"));
        sink.on_participant_left(1, "@c:x:D");
        sink.on_video_frame(1, "@c:x:D", 1, 1, vec![]);
        sink.on_screen_frame(1, "@b:x:D", 1, 1, vec![]);
        sink.on_audio_frame(1, "hashedidentity", &[0], 48000, 1);
        sink.on_audio_frame(1, "@b:x:D", &[0], 48000, 1);

        assert_eq!(
            *rec.0.lock().unwrap(),
            vec!["joined:@b:x:D", "screen:@b:x:D", "audio:@b:x:D"]
        );
    }

    #[test]
    fn filtered_sink_always_passes_local_identity_and_session_level_events() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        // Our own identity is "known" to publish on a different SFU, yet passes.
        members.replace(HashMap::from([(
            ("@me:x".to_owned(), "D".to_owned()),
            "other-sfu".to_owned(),
        )]));
        let sink = FilteredSink::wrap(
            Some(rec.clone() as Arc<dyn RtcEventSink>),
            "this-sfu",
            &members,
            SfuRole::Primary,
            Some("@me:x:D".into()),
        )
        .unwrap();
        sink.on_participant_joined(2, info("@me:x:D"));
        sink.on_session_ended(2, "bye");
        sink.on_invitation("!r:x", "slot", "@b:x", "audio", 0, "");
        assert_eq!(
            *rec.0.lock().unwrap(),
            vec!["joined:@me:x:D", "ended:bye", "invite:!r:x"]
        );
    }

    #[test]
    fn nothing_reaches_the_ui_once_the_call_is_over_but_its_end_still_does() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        let sink = FilteredSink::wrap(
            Some(rec.clone() as Arc<dyn RtcEventSink>),
            "sfu",
            &members,
            SfuRole::Primary,
            Some("@me:x:D".into()),
        )
        .unwrap();
        sink.on_audio_frame(1, "@me:x:D", &[0], 48000, 1);
        members.end();
        sink.on_audio_frame(1, "@me:x:D", &[0], 48000, 1);
        sink.on_video_frame(1, "@b:x:D", 1, 1, vec![]);
        sink.on_screen_frame(1, "@me:x:D", 1, 1, vec![]);
        sink.on_participant_left(1, "@b:x:D");
        assert!(!sink.accepts_participant("@me:x:D"));
        sink.on_session_ended(1, "bye");
        assert_eq!(*rec.0.lock().unwrap(), vec!["audio:@me:x:D", "ended:bye"]);
    }

    fn remote_sink(
        rec: &Arc<Recorder>,
        members: &MemberTransports,
        sfu: &str,
    ) -> Arc<FilteredSink> {
        FilteredSink::wrap(
            Some(rec.clone() as Arc<dyn RtcEventSink>),
            sfu,
            members,
            SfuRole::Remote,
            None,
        )
        .unwrap()
    }

    #[test]
    fn remote_sink_has_no_local_identity_exemption() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        let sink = remote_sink(&rec, &members, "sfu");
        for id in ["@me:x:D", ""] {
            sink.on_participant_joined(1, info(id));
            sink.on_video_frame(1, id, 1, 1, vec![]);
            sink.on_audio_frame(1, id, &[0], 48000, 1);
        }
        assert!(rec.0.lock().unwrap().is_empty());
        // The mixer's output is labelled and bypasses the per-participant check.
        sink.on_mixed_audio_frame(1, "@me:x:D", &[0], 48000, 1);
        assert_eq!(*rec.0.lock().unwrap(), vec!["mixed:@me:x:D"]);
    }

    #[test]
    fn mixed_audio_stops_once_the_call_is_over() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        let remote = remote_sink(&rec, &members, "sfu");
        let primary = FilteredSink::wrap(
            Some(rec.clone() as Arc<dyn RtcEventSink>),
            "sfu",
            &members,
            SfuRole::Primary,
            Some("@me:x:D".into()),
        )
        .unwrap();
        members.end();
        remote.on_mixed_audio_frame(1, "@me:x:D", &[0], 48000, 1);
        primary.on_mixed_audio_frame(1, "@me:x:D", &[0], 48000, 1);
        assert!(rec.0.lock().unwrap().is_empty());
    }

    #[test]
    fn remote_participant_appears_once_its_membership_syncs() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        let sink = remote_sink(&rec, &members, "sfu-here");
        sink.on_participant_joined(1, info("@b:x:D"));
        assert!(rec.0.lock().unwrap().is_empty());

        members.replace(HashMap::from([(
            ("@b:x".to_owned(), "D".to_owned()),
            "sfu-here".to_owned(),
        )]));
        sink.recheck(1, "@b:x:D", || info("@b:x:D"));
        assert_eq!(*rec.0.lock().unwrap(), vec!["updated:@b:x:D"]);
        sink.recheck(1, "@b:x:D", || info("@b:x:D"));
        assert_eq!(*rec.0.lock().unwrap(), vec!["updated:@b:x:D"]);
    }

    #[test]
    fn remote_participant_is_retracted_when_its_membership_goes() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        members.replace(HashMap::from([(
            ("@b:x".to_owned(), "D".to_owned()),
            "sfu-here".to_owned(),
        )]));
        let sink = remote_sink(&rec, &members, "sfu-here");
        sink.on_participant_joined(1, info("@b:x:D"));

        members.replace(HashMap::new());
        sink.recheck(1, "@b:x:D", || info("@b:x:D"));
        assert_eq!(*rec.0.lock().unwrap(), vec!["joined:@b:x:D", "left:@b:x:D"]);
        // LiveKit's own disconnect report must not produce a second left.
        sink.on_participant_left(1, "@b:x:D");
        assert_eq!(rec.0.lock().unwrap().len(), 2);
    }

    #[test]
    fn left_is_forwarded_only_for_shown_participants() {
        let rec = Arc::new(Recorder::default());
        let members = MemberTransports::default();
        members.replace(HashMap::from([
            (("@b:x".to_owned(), "D".to_owned()), "sfu-here".to_owned()),
            (("@c:x".to_owned(), "D".to_owned()), "sfu-here".to_owned()),
        ]));
        let sink = remote_sink(&rec, &members, "sfu-here");
        sink.on_participant_left(1, "@phantom:x:D");
        assert!(rec.0.lock().unwrap().is_empty());

        sink.on_participant_joined(1, info("@b:x:D"));
        sink.on_participant_joined(1, info("@c:x:D"));
        sink.retract_all(1);
        let mut got = rec.0.lock().unwrap().clone();
        got.sort();
        assert_eq!(
            got,
            vec![
                "joined:@b:x:D",
                "joined:@c:x:D",
                "left:@b:x:D",
                "left:@c:x:D"
            ]
        );
        assert!(sink.shown.lock().is_empty());
        sink.retract_all(1);
        assert_eq!(rec.0.lock().unwrap().len(), 4);
    }
}

#[cfg(test)]
mod remote_i420_tests {
    use super::*;

    #[test]
    fn a_small_frame_converts() {
        let out = remote_i420_to_rgba(4, 2, &[128; 8], &[128; 2], &[128; 2]).unwrap();
        assert_eq!(out.len(), 4 * 2 * 4);
    }

    #[test]
    fn an_odd_size_does_not_index_past_the_chroma_planes() {
        // 3x3: chroma is 2x2.
        let out = remote_i420_to_rgba(3, 3, &[0; 9], &[128; 4], &[128; 4]).unwrap();
        assert_eq!(out.len(), 3 * 3 * 4);
        // One chroma sample short is refused, not a panic.
        assert!(remote_i420_to_rgba(3, 3, &[0; 9], &[128; 3], &[128; 4]).is_none());
    }

    #[test]
    fn an_oversized_or_degenerate_frame_is_dropped_before_allocating() {
        assert!(remote_i420_to_rgba(0, 10, &[], &[], &[]).is_none());
        assert!(remote_i420_to_rgba(10, 0, &[], &[], &[]).is_none());
        assert!(remote_i420_to_rgba(16384, 16384, &[], &[], &[]).is_none());
        assert!(remote_i420_to_rgba(usize::MAX, 2, &[], &[], &[]).is_none());
        assert!(remote_i420_to_rgba(3840, 2161, &[], &[], &[]).is_none());
    }

    #[test]
    fn a_short_luma_plane_is_refused() {
        assert!(remote_i420_to_rgba(4, 4, &[0; 15], &[0; 4], &[0; 4]).is_none());
    }
}

#[cfg(test)]
mod key_provider_pin_tests {
    use livekit::e2ee::key_provider::KeyProviderOptions;

    /// MSC4195 requires the LiveKit default ratchet salt; pin it so a livekit
    /// upgrade that changes the default fails here instead of on the wire.
    #[test]
    fn default_ratchet_salt_matches_msc4195() {
        assert_eq!(
            KeyProviderOptions::default().ratchet_salt,
            b"LKFrameEncryptionKey".to_vec()
        );
    }
}
