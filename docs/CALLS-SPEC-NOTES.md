# Calls and the MatrixRTC spec: where we stopped

Written 2027-01-01, for whoever picks this up again.

## In short

- There are two ways to say "I'm in this call": an **old** one and a **new** one (the spec).
- Tesseract used to send both. Element X then showed one person twice, and muting
  only changed one of the two.
- Tesseract now sends only the **old** one. It still reads both.
- This is a deliberate, temporary choice. Following the spec is the goal, but Element X's
  native calls can't yet decrypt media from someone who does.

| | Old | New (spec) |
|---|---|---|
| Announcement | state event `org.matrix.msc3401.call.member` | sticky event `m.rtc.member` (MSC4143, MSC4354) |
| Call server token | `/sfu/get` on the token service | the homeserver (MSC4195) |
| Identity on the call server | `user:device` | a hash of the user and a random member ID |

## When to switch

Switch when Element X's native calls use the new format by default, or at least when the
bug below is fixed. Check again first: clients were changing month by month.

To see the old problem again, set `ANNOUNCE_STICKY_MEMBER` in
`sdk/src/client/rtc/session.rs` to `true`. That alone is **not** the switch: it sends both.

## The Element X bug that blocks us

Native calls (a Labs feature at the time) default to a compatibility mode, called `RoomState`
in the code. In that mode:

1. Element X sees members who announce themselves the new way.
2. When such a member sends a media key, Element X ignores the member ID in it and files the
   key under `user:device`.
3. The spec requires a random member ID, so the key never matches and the media can't be
   decrypted.

Unencrypted rooms are not affected. The code is `parse_legacy_key` in
`crates/matrix-rtc-core/src/compat/ingest.rs` of `element-hq/matrix-rust-rtc` (read at commit
`2ae5e32`, 2026-12-30). The cause comes from reading that code; it fits what we saw in calls,
but Element has not confirmed it. It has not been reported to them yet.

## Also broken: Element X doesn't ring

When Tesseract started a call in the new format, Element X showed no incoming call. From reading
the source (1 January 2027), not from a phone log, the cause is on Element X's side:

- It rings only for the older event, `m.rtc.notification` with `notification_type: "ring"`.
  Tesseract does send that one in direct chats.
- Before ringing, it waits a few seconds (Android 3, iOS 5) for the room to have an active call.
  matrix-rust-sdk's `has_active_room_call` counts only old-format announcements, so a call
  announced only in the new format looks like no call. It shows a normal notification instead.

So ringing should work with the old format, and can't work with the new one until that check
counts `m.rtc.member`.

What the spec proposal says now (MSC4075, still open):

- The caller sends a sticky `m.rtc.invite`: `slot_id`, `sender_ts`, `lifetime` (90 s suggested,
  2 min at most), `m.mentions`, `sticky_key` equal to `slot_id`. There is no "ring" or "notify"
  field: the receiver decides, for example ringing in direct chats and a banner in groups.
- It is active only while the slot is open, the lifetime has not passed, and the receiver is
  mentioned and has not joined or declined.
- Declining is a sticky `m.rtc.decline` that refers to the invite. MSC4310 is obsolete.
- To withdraw, send the invite again with only its sticky key, for example when the caller
  leaves an empty call.

The older ring event is no longer in the proposal, but it is the one Element X understands. The
invite travels under the same unstable name (`org.matrix.msc4075.rtc.notification`) without
`notification_type`, so the SDK can't read it as a ring.

## What each client understood

Checked in late December 2026, from source and published builds.

| Client | Old format | New format |
|---|---|---|
| Element Call (web) 0.28.2, 0.29.0 | yes | only as `org.matrix.msc4143.rtc.member` |
| Element Call (web) 0.30.0, 0.30.2 | yes | only as `m.rtc.member` |
| Element X native, default mode | yes | both names, but see the bug above |
| Element X native, MSC mode | no | both names; sends the `org.matrix.msc4143` one |

## What we tried

1. **New format when the server supports it, otherwise old.** Fixed the duplicate. Encrypted
   calls with Element X native failed because of the bug above.
2. **The same, but old when someone in the call already uses it.** Worked if the phone was in
   the call first. Failed if Tesseract started the call.
3. **Switching format in the middle of a call.** Not built: too complicated.
4. **A setting to force the spec, off by default.** Built, never properly tested. With it on,
   the call button vanished in rooms where the user may not write the slot event; that was
   fixed but not tried.

All of it was dropped as too much code for no gain users would notice.

## Where that work is

In a git stash named "Calls: spec/legacy modes, strict_call_spec setting, token log
redaction", commit `665805f2465e1a846ce02679e6d1b4920d6cc603`, based on `3a19eec5b`. A stash
exists only in the clone where it was made. To keep it safe, turn it into a branch:

```bash
git branch calls-spec-wip 665805f2465e1a846ce02679e6d1b4920d6cc603
```

The new file `call_mode.rs` is in the stash's untracked part, so a branch made that way lacks
it. `git stash branch <name>` restores everything.

Useful parts: `rtc/call_mode.rs` (choosing the format, asking the homeserver for a token), the
display name for our own hashed identity (`IdentityMap::set_own`), and reading both event names.

## Things that cost time

- **Send one format per call.** Clients that read both can't tell that two announcements are
  the same device.
- **Send `m.rtc.member`, but read both names.** The stable name is the only one current web
  Element Call reads.
- **The member ID must be the same everywhere:** the token request, the event's sticky key and
  the key message.
- **Both formats end up in the same room on the call server**, so they can meet in one call.
- **Web Element Call can have a hashed identity even in the old format**, when the homeserver
  gives it the token. The hash is then made from `user:device`.
- **Your own tile** shows the hash instead of your name unless it is mapped explicitly.
- **The store often has no slot event** (the room setting that allows calls), and asking the
  server for it blocks. Don't check it while drawing the UI.
- **Server setup:** the SFU URL in the homeserver's transport must exactly match the token
  service's `LIVEKIT_URL`. Otherwise the token request fails with 400 `M_INVALID_PARAM`.

## Testing the switch

Use an encrypted room, since unencrypted calls hide the key problems. Try each case with
Tesseract starting the call and with the phone starting it:

- Element X native calls, default settings
- Element Call (web)
- mute and unmute, leaving and rejoining, and the number of participants shown
- whether the phone rings, in a direct chat and in a group room
