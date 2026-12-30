# Features

A reference of what Tesseract currently supports. Spec references (MSC / Matrix
version) are noted where relevant.

## Platforms & architecture

- Native frontends on **four platforms**: Qt6, GTK4, Win32, and macOS
- Shared Rust core built on [matrix-rust-sdk](https://github.com/matrix-org/matrix-rust-sdk); thin per-platform UI shells
- Multi-account support (multiple accounts active simultaneously)
- OS-native secure credential storage on every platform
- Single-instance behavior (launching again restores the running window)
- Command-line options on every platform: `--help`, `--version`, `--profile` (separate, isolated app profiles), `--hidden`, `--log-level`/`--verbose`, `--logoutall`, and `--open-*` actions (settings, quick switcher, message search, a specific room) — see [docs/CLI.md](docs/CLI.md)
- System tray with unread dot and mention-state color; clicking the tray icon jumps to the first unread room
- Configurable window-close behaviour — quit, hide to the tray (default) or minimize to the taskbar — plus an opt-in "start minimized to tray" that applies to every launch, including the OS login item
- macOS dock badge showing the total notification count; clicking the dock icon raises the window and navigates to the first unread room
- Session restore (all open room tabs and active account restored on launch)
- Light / dark / system themes
- HiDPI / fractional display-scale awareness on all four backends — reacts to a live DPI or monitor change (`WM_DPICHANGED`, backing-scale notifications, `devicePixelRatio`/`screenChanged`, `notify::scale-factor`), and fetches avatars and thumbnails at the current scale so they stay sharp instead of being upscaled
- System font size inherited from the OS on all four backends (`QApplication::font`, `GtkSettings gtk-font-name`, `NONCLIENTMETRICS`, `NSFont.systemFontSize`); all per-role sizes scale with the user's accessibility font-size setting; Win32 body font raised 1 pt above the raw system size for better readability
- Automatic GitHub release update checker (runs at startup; opt-in via Settings → Privacy; left out of the Microsoft Store build, which the Store updates)
- Launch at login (off by default) — Settings → General toggle; registers with each OS's own login-item mechanism (registry `Run` key on Windows, `SMAppService` on macOS 13+, XDG autostart on Linux)
- In-flight request indicator in the status bar — an animated spinning ring (green / amber / red by threshold) with a tooltip showing the exact in-flight count
- Low power mode — Settings → General → Power: `Auto` (default) / `On` / `Off`; halts background work (history backfill, media prefetch, cache GC, search indexing) while keeping message sync live

## Desktop integration

- Windows: installable as an MSIX package (Microsoft Store or direct sideload), via `winget`, or the existing NSIS installer
- Windows: taskbar unread/mention overlay icons, thumbnail-toolbar controls (next-unread navigation, active-call controls), upload-progress reporting, and Jump Lists for quick switching, message search, settings, and recently visited rooms
- Linux: rooms and contacts are searchable system-wide via the GNOME Shell search provider and KRunner (KDE), including their avatar
- Linux: voice/audio message playback exposes MPRIS media controls (play/pause/seek) to the system media widget/shortcuts
- macOS: voice/audio message playback integrates with Now Playing / Control Center media controls
- macOS: rooms and contacts are indexed for system Spotlight search
- Linux: installable via Tesseract's own self-hosted Flatpak repo (not Flathub — Flathub's AI-assisted-code policy excludes it), alongside DEB/RPM/AppImage and Arch AUR packages

## Messaging

- Send, receive, edit, reply, react, and redact
- Markdown formatting — inline (bold, italic, strikethrough, code, links) and block-level (headings, lists, blockquotes, tables)
- Syntax-highlighted code blocks (bidirectional, theme-aware), rendered on a tinted background (single enclosing panel for fenced blocks, inline tint for `code`)
- Message rows show the event timestamp (HH:MM) under the avatar — always on the first message of a group, on hover for continuation rows; same-sender messages within 5 minutes group into continuation rows
- Reactions: Unicode and custom emoji, both send and display
- Custom emoji and stickers via image packs (MSC2545)
- Threads (matrix-rust-sdk thread support), with a client-side thread-list filter and in-thread find/search
- Unread-thread indicator: a dot on the room header's threads button and on individual thread-list rows, driven by MSC3771 threaded read receipts (which Tesseract also sends); a "mark all threads as read" button in the thread-list header; read state persists across restarts in a per-device `thread_read_state.db`
- Message layout is a choice (Appearance → Layout): `Classic` (default), `Bubbles` (chat-bubble style with hugged widths), or `IRC` (monospaced mIRC look-alike with per-person coloring and IRC-style system lines) — a live preview shows next to the setting
- Mentions: user mentions with `@` autocomplete, rendered as pills, click-to-profile; `m.mentions` populated (reliable notifications, including in encrypted rooms)
- Read receipts: public (`m.read`) and private (`m.read.private`); per-reader timestamp on hover, with a "+N" overflow pill opening a scrollable grid of everyone who has read the message
- Fully-read markers (`m.fully_read`)
- Typing indicators
- Timeline day separators and new-message separator; a floating date badge pins to the top of the timeline while scrolling through history, naming the day you're viewing
- Click-drag (or double/triple-click for word/line) text selection across message bodies; right-click or Ctrl+C/⌘C copies the selection (main timeline and thread panel)
- `m.notice` and `m.emote` (`/me`) handled distinctly from regular messages
- Decryption retry as keys arrive (no permanent "unable to decrypt" placeholders)
- Pinned messages — full support (pin/unpin) with power-level checks
- Slash commands (`/me`, `/shrug`, `/slap`, `/spoiler`, `/myroomnick`, `/myroomavatar`, `/join`, `/leave`, `/invite`, `/dm`, `/gif`, `/selfie`, `/location`, `/poll`; extensible)
- Media captions (MSC2530); emoji-only captions render at 2× body size; bare URLs in a caption are linkified the same as in a regular message body
- Inline Unicode emoji rendered at ~125% of body font size in message bodies, the composer (live as-you-type), and the room list's last-message preview
- Location messages render an embedded pannable/zoomable map; clicking (not panning) opens the location on openstreetmap.org. Send via a recognized Google Maps/OpenStreetMap link (opt-in setting) or the `/location` command (shares your current OS location)
- An opt-in setting (default off) surfaces room join/leave/kick/ban/invite/knock events in the timeline, with consecutive same-action events collapsed into one expandable summary line; kicks and bans show their reason
- Room name changes show as a system line in the timeline (e.g. "Alice changed the room name to Welcome Lounge")

## Media

- Images, video, voice messages, audio, and files — send and receive
- GIF search and send via `/gif` (Klipy-powered; E2EE-transparent; animated preview strip in picker)
- Encrypted media supported
- Animated GIF / WebP / APNG in the message timeline
- Animated stickers, including stickers sent via bridges
- Zoomable / pannable image viewer
- Inline audio player; voice messages render waveforms (MSC3245); a voice message auto-advances to the next one from the same sender in the room when it finishes playing on its own
- Thumbnail-first loading in the timeline, with an optional automatic full-media fetch setting
- Media preview gating (MSC4278): Off / Private / On modes with BlurHash placeholders for suppressed media; click-to-reveal; user's own uploads are always shown
- Full-screen mode for the image and video viewers, edge-to-edge with auto-hiding controls
- Video thumbnails generated via native platform APIs (AVFoundation / Media Foundation / GStreamer) from a small byte-range prefix of the file where possible, falling back to the full download; persisted to disk so they survive restarts and cache eviction
- Progressive ("fast-start") video playback: MP4/MOV videos begin playing while still downloading, with a buffered-range scrub bar and disk caching of completed downloads
- Sending via clipboard paste and drag-and-drop, including files copied in a file manager (not just images)
- File / image / video downloads
- Visible-first media loading: the media for rows currently on screen downloads ahead of the off-screen backlog and re-prioritizes as you scroll; a few stuck downloads can't freeze the queue
- URL previews: sender-bundled previews (MSC4095) render directly — including in encrypted rooms, with encrypted thumbnails and aspect-fitted images — falling back to a homeserver-fetched preview when no bundled field is present

## Rooms & navigation

- Room list with sections: Favorites, DMs, Rooms, Spaces (tag-aware: `m.favourite`); spaces show a collapsible "Not joined" sub-section for unjoined child rooms
- The room-list/conversation divider is a drag handle: resize between an icon-only minimum (avatars only, with a hover flyout showing each room's full row) and a cap of half the window or the widest on-screen room row; width and collapsed state persist
- A phone icon appears on rooms with an active call
- A Bridged badge (with the bridged network's name, when known) appears in the room-info panel for rooms bridged to a third-party network (MSC2346), overridable per-room in room settings
- Sticky section headers — the current section's header pins to the top while scrolling (interactive: click to collapse/expand)
- Space navigation with drill-down and recursive subspace support; unjoined child rooms shown with a preview panel (name, avatar, topic, member count, Join button); selecting a joined space itself shows a summary panel (avatar, topic, joined/unjoined child counts)
- Space picker sidebar: right-click a space → "Pin to sidebar" adds an avatar tab in a narrow column left of the room list (hidden until something is pinned, and while the sidebar is collapsed or the window is single-pane; a Home tab returns to the plain list). Pinned spaces leave the room list (unless the picker is hidden), tabs show the space's aggregated unread, and the pin list syncs across devices with the other account preferences
- Space room management: drag rooms between a candidates list and the space's rooms grid to add or remove them (Enter/Delete from the keyboard), shown only to members allowed to edit the space
- Multiple rooms open in tabs
- Pop-out room windows (ctrl/⌘+click a tab to open the room in its own native window)
- Quick switcher (ctrl/⌘+K command palette to jump between rooms, with a recently-visited strip)
- MRU room switcher (Alt-Tab-style: hold Ctrl and tap Tab/Shift+Tab to cycle through recently-visited rooms, release Ctrl to jump; Escape cancels mid-cycle)
- Back / forward room history navigation (Alt+Left / Alt+Right; ⌘[ / ⌘] on macOS)
- Automatic grouping of inactive rooms (configurable inactivity threshold)
- Jump-to-date via a calendar button in the room header (MSC3030; server capability checked); shared `DatePickerView` across all four platforms
- Full-text message search across all rooms, including encrypted (**Ctrl+Shift+F** / **⌘⇧F**) — see Security & privacy for details
- Unread indicators in the room list: a semibold room title plus a count badge for notifying rooms (accent-colored for mentions), or a small dot for rooms with unread messages that don't notify (e.g. "mentions only"); muted rooms are excluded
- Auto-scroll the room list to the most-recent unread room when new messages arrive — spaces count when any child room is unread; excludes low-priority/inactive rooms; optional (Appearance setting, default on)
- Last-message previews, including image and sticker previews
- Room search (filters by room display name)
- Right-click a room in the list for a context menu: Open in tab, Open in window, Leave room
- Direct messages (create / open; reuses existing DM if present)
- Room, space and call room creation (name, topic, alias, public/private visibility, optional invites) — the Create button is a split button offering "Create Room" / "Create Space" / "Create Call Room"
- Public room directory browsing (Add Room → Browse), with search and a choice of server
- Room knocking (MSC2403): request to join a knock/knock-restricted room (with an optional reason) from the Join dialog; track and cancel a pending request from a "Requests to Join" room-list section; admins/moderators can accept, deny, or deny-and-ban a request from Room Info
- Invite people from the room info panel (shown only with invite permission): filter known users or paste full Matrix IDs, with per-user results
- Member moderation: right-click a member in the room info panel for Show profile / Kick / Ban. Kick and Ban ask for confirmation with an optional reason, and are only enabled for members you outrank
- Room settings, tabbed (General / Media / Security & Privacy / Permissions / Moderation / Emojis & Stickers): avatar, display name, and topic; join rule (Public/Invite/Knock), guest access, history visibility, and one-directional encryption enable; aggregate power-level thresholds (default role, invite/kick/ban, message/settings/permissions defaults, @room notifications, starting calls) — all per-field power-level gated, staged edits aren't sent until confirmed; the Permissions tab warns (non-blocking) when a staged change would leave no other member able to edit permissions; the Moderation tab lists banned users (with reason and who banned them) and unbans with one click; a Leave button sits in the footer
- Full room-history export (room info panel → Export History) to plain text or HTML, optionally with images and packaged as a `.zip`; resumable if interrupted

## Notifications

- Native desktop notifications on all platforms
- Unified Push on Linux
- Notification content includes text, images, and stickers
- Clicking a notification opens the relevant room
- Quick-reply directly from a notification without opening the app (Windows, macOS, and Linux — KDE's inline-reply extension, plus the standardized xdg-desktop-portal button where the compositor supports it)
- Per-room notification settings (mute / mentions / all) via server-side push rules
- Global notification settings: separate on/off for @-mentions, @room, and general messages; a master "Notify on keywords" switch plus an editable keyword list, all backed by server-side push rules
- Respects the user's server-side push rules

## Calls

- Native LiveKit-based MatrixRTC voice/video calls (MSC4143); interoperates with Element X and Element Call
- Pre-call lobby before joining: camera preview, mic/camera toggles, Join/Cancel
- Call rooms (MSC3417): created from the Create Room dialog; a dedicated "Call Rooms" room-list section; opening one joins its call, navigating away floats the call instead of hanging up, and returning restores it
- End-to-end encryption (HKDF key derivation matching Element Call's wire format); echo cancellation via each platform's native audio device manager
- Docked, expanded, floating (draggable, position persisted, kept clear of the composer), and popout (dedicated OS window) call overlay modes
- Mute/video/hang-up controls, call duration timer, pinned-participant grid layout
- Screen sharing, with real per-source thumbnails in the picker (native platform capture: DXGI Desktop Duplication / PrintWindow on Windows, ScreenCaptureKit on macOS, xdg-desktop-portal + PipeWire on Linux)
- Mute, video-mute, and screen-share state persist across Docked/Floating/Popout overlay mode switches
- MSC4075 ring notifications for incoming calls
- Call button and incoming-call banner hidden when the server doesn't advertise LiveKit transport support, or for bridged rooms

## Security & privacy

- End-to-end encryption
- Guided encryption setup for new accounts (cross-signing wizard); a fresh login finishes setup before syncing starts
- The sidebar avatar warns when the current device is unconfirmed, with a "Confirm this device…" menu item to reopen confirmation
- Device confirmation via emoji (SAS)
- Key storage recovery
- Message key export / import (standard interoperable format)
- **Full-text message search** across all rooms, including E2EE (**Ctrl+Shift+F** / **⌘⇧F**): a local SQLite FTS5 index of decrypted message bodies in `search_index.db`. Opt-in (Settings → Messages → Search, off by default); enabling lazily backfills history and indexes every subsequent message; disabling clears the index. Results show room · sender · snippet; clicking jumps to the message. Settings panel shows live stats (message count, room count, oldest indexed date, on-disk size).
- Privacy controls, including presence send/poll toggles
- Device management (list devices with confirmed status, sign out remote devices)
- Undecryptable-message states surfaced in the UI
- Digital identity reset
- An account the server signed out can be removed from the computer, or signed in again
- A warning when your sign-in is saved unencrypted because no keyring is available
- Clear-cache action (excludes the crypto/session store)
- Optional local crash handler (Settings → Privacy → Data sharing, off by default, experimental): native and Rust crash handling write a plain-text stack trace to disk; nothing is transmitted anywhere

## Account & profile

- Login and logout (SDK-based logout removes the device server-side)
- A clear "No Internet Connection" dialog on cold-start when offline, instead of a raw connection-error message
- Link a device by QR code (MSC4108; gated on server capability advertisement)
- Profile editing: display name, avatar, and extended fields — pronouns, timezone, and biography (MSC4133)
- Your own profile updates live when edited on another device (MSC4262; on Synapse this needs `include_profile_updates_in_sync`)
- User status (MSC4426): a self-set emoji + short text status shown on the profile card and as a third line in the sidebar account strip, plus an automatic "In a call" indicator while in a MatrixRTC call
- Multi-account

## Settings

- Account
- Devices
- Notifications (per-room; global mentions/@room/general-messages/keywords)
- Appearance (light / dark / system theme; message layout: Classic/Bubbles/IRC; room-list inactive grouping; auto-scroll to unread rooms)
- General (launch at login; low power mode: Auto/On/Off)
- Privacy (presence controls; search index toggle with live stats and on-disk size; update-checker opt-in)
- Media (automatic full-media fetch; microphone/speaker/camera device selection)
- Language (Auto / English / Spanish / French / German; restart to apply)
- About (version, with branded view)

## Composer

- Per-room draft persistence — unsent text, a staged attachment, and the caret position round-trip when you switch rooms and back
- Markdown input
- Emoji shortcode autocomplete popup
- User mention (`@`) autocomplete
- Slash commands (`/me`, `/shrug`, `/slap`, `/spoiler`, `/myroomnick`, `/myroomavatar`, `/join`, `/leave`, `/invite`, `/dm`, `/gif`, `/selfie`, `/location`, `/poll`; popup autocomplete)
- Send on Enter, newline on Shift+Enter

---

## Not yet implemented

- **Accessibility**: screen-reader support is in place but incomplete — Windows UIA, macOS NSAccessibility, and Qt6/GTK4 bridges exist, but not every widget and view is mapped yet
- **Localization**: English, Spanish, French and German so far (Settings → General → Language: Auto/English/Spanish/French/German, takes effect after restart) — more languages are opportunistic/contributor-driven
- **Background push on macOS / Windows** (Linux uses Unified Push; in-app notifications elsewhere)
- **Space child ordering** and "suggested room" flags (creating spaces and adding/removing their rooms are implemented)
- **3PID management**, **account deactivation**, **identity server settings**

## Possible / planned polish

- Window maximized-state restore (position/size are already restored on all four platforms)
- Room mentions (`#room`) as pills; self-mention emphasis
- New-device warnings for users in your rooms
- Device rename
- Edit history viewer
- Additional slash commands
