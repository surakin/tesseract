//! The 3D call world's room functions in a build without the `world` feature:
//! the bridge still declares them (the cxx bridge can't be cfg-gated), so they
//! exist and report that this build has no 3D world. See `world_event.rs` for
//! the real ones.

use super::{err, ClientFfi};
use crate::ffi::{OpResult, RoomWorldFfi, WorldBundleDownloadFfi};

const OFF: &str = "this build has no 3D world support";

impl ClientFfi {
    pub fn set_room_world(&self, _room_id: &str, _name: &str, _bundle_bytes: &[u8]) -> OpResult {
        err(OFF.to_string())
    }

    pub fn room_world(&self, _room_id: &str) -> RoomWorldFfi {
        RoomWorldFfi {
            present: false,
            error: OFF.to_string(),
            name: String::new(),
            hash: String::new(),
            url: String::new(),
            sender: String::new(),
            size: 0,
            format: 0,
        }
    }

    pub fn download_world_bundle(&self, _world: &RoomWorldFfi) -> WorldBundleDownloadFfi {
        WorldBundleDownloadFfi {
            ok: false,
            error: OFF.to_string(),
            bytes: Vec::new(),
        }
    }

    pub fn can_set_room_world(&self, _room_id: &str) -> bool {
        false
    }

    pub fn remove_room_world(&self, _room_id: &str) -> OpResult {
        err(OFF.to_string())
    }
}
