# Changelog

Newest first. Unreleased work is listed per day, one bullet per change.
Tagged releases summarize all changes since the previous tag.

## Unreleased

- feat(calls): an experimental 3D call world, off by default behind a build option and an Experimental setting. Linux release build, ctest 4303/4303, cargo 1838/1838
- fix(cli): `--logoutall` no longer says an account was removed when it was kept. Linux build, ctest
- feat(accounts): password accounts can sign out other devices and reset their digital identity. ctest, cargo test, CI build
- feat(accounts): Tesseract now says when your sign-in is saved unencrypted for want of a keyring. ctest, cargo test, CI build
- feat(accounts): an account the server signed out can be removed from this computer. ctest, cargo test, CI build
- feat(calls): up to 16 other homeservers can take part in a call, instead of 4. ctest, cargo test, CI build
- fix(accounts): a locked keyring, failed sign-in or ended session no longer destroys accounts or message keys. ctest, cargo test, CI build
- fix(accounts): the account list and settings survive corrupt values, upgrades and simultaneous changes. ctest, cargo test, CI build
- fix(encryption): recovery keys are no longer lost, hidden or deleted by another account's setup. ctest, cargo test, CI build
- fix(messages): replies, edits and reactions that fail or are sent offline are no longer silently lost. ctest, cargo test, CI build
- fix(composer): drafts and replies now stay with their own room, tab or thread. ctest, cargo test, CI build
- fix(settings): typed profile fields, sticker packs and favourites are no longer thrown away. ctest, cargo test, CI build
- fix(calls): unencrypted media is ignored in encrypted calls, and uninvited participants are flagged. ctest, cargo test, CI build
- fix(security): nothing is uploaded unencrypted, or previewed by the server, while encryption is unknown. ctest, cargo test, CI build
- fix(privacy): uploads carry much less location and author metadata. ctest, cargo test, CI build
- fix(privacy): sign-out, cache clearing and search opt-out now remove the cached content they should. ctest, cargo test, CI build
- fix(privacy): media-preview settings are honoured everywhere, per account. ctest, cargo test, CI build
- fix(privacy): passwords, recovery keys and the proxy password are better kept from other programs. ctest, cargo test, CI build
- fix(privacy): account data and search indexes are now readable only by you. ctest, cargo test, CI build
- fix(security): names, file names, forwards, mentions and exports can no longer be used to mislead. ctest, cargo test, CI build
- fix(security): crafted messages, images and files can no longer crash the app or exhaust memory. ctest, cargo test, CI build
- fix(security): downloaded attachments are marked as such, and more risky file types are never opened. ctest, cargo test, CI build
- fix(notifications): other programs can no longer redirect Linux push notifications. ctest, cargo test, CI build
- fix(room): people invited to a new private room or space no longer get your power level. ctest, cargo test, CI build
- fix(app): many crashes on closing windows, signing out and quitting are fixed. ctest, cargo test, CI build
- fix(app): signing out, quitting and startup no longer hang on a slow or unreachable service. ctest, cargo test, CI build
- fix(ui): sending, searching, pasting and QR sign-in no longer freeze the window on slow connections. ctest, cargo test, CI build
- fix(accounts): with several accounts, replies, downloads and settings stay with the right one. ctest, cargo test, CI build
- fix(popouts): pop-out windows use their own account and work like the main window. ctest, cargo test, CI build
- fix(ui): closing one of several account windows now ends its call and leaves the others working. ctest, cargo test, CI build
- fix(calls): encryption key changes, reconnects and mute state are handled reliably. ctest, cargo test, CI build
- fix(calls): camera and screen sharing start, stop and display correctly. ctest, cargo test, CI build
- fix(calls): sharing a window shares only that window, on X11 too where a compositor is running. Linux build, ctest
- fix(calls): participants, rings and the call banner stay accurate. ctest, cargo test, CI build
- fix(timeline): ordering, jumping to messages, threads and undecryptable messages behave correctly. ctest, cargo test, CI build
- fix(timeline): spoilers, links, tables, server notices and unknown events display correctly. ctest, cargo test, CI build
- fix(rooms): room settings, pins, spaces and room ordering save and update reliably. ctest, cargo test, CI build
- fix(rooms): failed actions such as ban, decline, sticker or unpin are now reported. ctest, cargo test, CI build
- fix(notifications): the right rooms and accounts notify, including for polls, locations and replies. ctest, cargo test, CI build
- fix(search): search finds punctuated and Chinese or Japanese words, and covers already open rooms. ctest, cargo test, CI build
- fix(export): history export includes threads and images, and resumes without losing messages. ctest, cargo test, CI build
- fix(media): downloads retry, galleries scroll correctly and playback controls keep their state. ctest, cargo test, CI build
- fix(packs): sticker and emoji pack edits no longer undo or empty each other. ctest, cargo test, CI build
- fix(composer): /gif, slash commands, shortcodes and mentions no longer mangle or misdirect text. ctest, cargo test, CI build
- fix(presence): a status message set in another client is no longer erased. ctest, cargo test, CI build
- fix(verification): emoji verification works when the other device starts it first. ctest, cargo test, CI build
- fix(ui): dialogs, popups, pickers and scrolling handle mouse and keyboard input properly. ctest, cargo test, CI build
- fix(ui): long text, large fonts and small windows no longer break layouts. ctest, cargo test, CI build
- fix(a11y): screen readers can reach and announce more of the app, without the crashes. ctest, cargo test, CI build
- fix(i18n): the remaining English and hand-built strings are now translated. ctest, cargo test, CI build
- fix(linux): single instance, quitting, start at login and push notifications work reliably. ctest, cargo test, CI build
- fix(linux): DEB, RPM and AppImage builds use the system keyring and include translations. Linux build, ctest
- fix(linux): location, portals, copy and paste and keyboard shortcuts have fewer rough edges. Linux build, ctest
- fix(gtk): video, animations, voice messages and images play and draw correctly. Linux build, ctest
- fix(gtk): tray, keyboard, emoji and window handling faults are fixed. Linux build, ctest
- fix(windows): text fields, undo, AltGr and input methods work properly, including when scaled. Windows CI build
- fix(windows): video, call audio, camera and screen sharing no longer freeze or misbehave. Windows CI build
- fix(windows): menus, popups, taskbar and window sizing behave correctly. Windows CI build
- fix(macos): closing windows, shortcuts, popups and links that start the app work properly. macOS CI build
- fix(macos): audio device changes, video rotation, playback speed and screen share failures are handled. macOS CI build
- fix(macos): notifications, Spotlight and saved sessions behave correctly across accounts and profiles. macOS CI build
- fix(proxy): maps, GIFs, avatars and calls work behind local or named proxies. ctest, cargo test, CI build
- perf(timeline): busy rooms scroll and update with much less work. ctest, cargo test, CI build
- perf(media): large images and animations use far less memory. ctest, cargo test, CI build
- perf(app): less needless downloading, decoding and redrawing. ctest, cargo test, CI build
- fix(packaging): Linux packages declare their dependencies, and macOS install no longer deletes folders. CMake configure
- ci(release): signing and the Flatpak repository are safer. YAML parse
- feat(settings): camera settings now have a live preview and resolution and pixel-format selectors. Linux release build, ctest 4159/4159
- feat(calls): the call lobby can change camera settings without leaving it. Linux release build, ctest 4159/4159
- fix(calls): your mic and camera choice now carries over between calls until the app closes. Linux release build, ctest 4159/4159
- fix(calls): camera previews turn off while the window is minimized or in the tray. Linux release build, ctest 4159/4159
- fix(calls): the lobby of a call room no longer has a Cancel button, except in developer mode. Linux release build, ctest 4161/4161
- fix(linux): MJPG-only cameras now start with the pixel format left on Auto. Linux release build, ctest 4161/4161
- feat(composer): typing Markdown shows a preview of the message as it will appear. Linux release build, ctest
- feat(composer): keyboard shortcuts for bold, italic, strikethrough, code, links and quotes. Linux release build, ctest
- feat(composer): optional formatting buttons above the text field, off by default. Linux release build, ctest
- fix(timeline): horizontal rules (`---`) are now drawn. Linux release build, ctest
- fix(composer): mentions and custom emoji added while editing a message are now sent. Linux release build
- fix(rooms): call rooms are never moved to the Inactive section. Qt6 build, ctest
- fix(notifications): starting the app no longer shows notifications for messages sent while it was closed. Linux release build, cargo test
- fix(timeline): late-arriving events no longer add repeated date separators such as a second "Yesterday". Linux release build, ctest
- fix(timeline): older history no longer shows out of order after switching to a room with many messages. Linux release build, ctest
- perf(timeline): scrolling a room re-hashes and re-shapes less text per frame. Linux release build, ctest 4108/4108
- perf(timeline): opening a room no longer builds gallery rows when the media gallery is closed. Linux release build, ctest 4108/4108
- perf(sdk): plain-text messages skip a redundant JSON parse. cargo test 1772/1772

## v0.9.11 — 2026-12-20

### Summary

- fix(ui): the preview of a room you can join now widens with the window and wraps long room names. Linux Qt6 build
- fix(tabs): prevent a crash when redrawing a room tab after its avatar leaves the cache. Linux Qt6 build, 9/9 tab bar tests
- fix(security): update the Matrix SDK to 0.21.0, which fixes critical flaws in device verification, cross-signing and new encrypted rooms. cargo 1770/1770
- fix(sync): the "cannot contact server" banner only shows when the homeserver really doesn't answer, not when a catch-up sync is slow. Linux release build, ctest 4102/4103 (one flaky, passes on rerun), cargo 1770/1770
- fix(timeline): display-name changes now name the member by their old name and show their avatar, also in the profile panel opened from them. Linux release build, ctest 4102/4102, cargo 1770/1770
- fix(windows): Windows users with accented user names no longer get a garbled folder in C:\Users holding their account data. Linux release build, ctest 4101/4101
- fix(packs): the pickers no longer show an old-format copy of an image pack whose images are all in a newer pack shown alongside it. Linux release build, ctest 4290/4290, cargo 1836/1836
- feat(room-info): change a member's power level from their context menu in the room info panel. Linux build + ctest 4093/4093
- feat(room-info): the member list shows Owner, Admin, Moderator or custom power levels in colour when they differ from the room default. Linux build + ctest 4096/4096
- build(macos): publishing a release now updates the Homebrew cask automatically. Workflow unrun
- docs(site): the README and website now show how to install on macOS with Homebrew. Website not viewed in a browser
- build(macos): local builds compile libopus for the deployment target themselves, so Homebrew's opus is no longer needed. macOS arm64 release build, ctest 4049/4051
- feat(3d): a room's 3D world can be imported from a folder or zip and exported to edit, with a prompt before its scripts run. Linux release build, ctest 4240/4241 (cxx_format_check fails only on the old Win32Notifier.cpp), cargo test world
- refactor(3d): robot behaviour and the room's rules and wire format now run as scripts; a client in the grid view no longer sends pose frames. Linux release build, ctest 4145/4146 (the failing one predates this change)
- fix(macos): a restored draft, and text typed after a mention or emoticon, no longer turns black in the composer.
- fix(macos): the text-field context menu and other system menus follow the system language instead of always showing English.
- fix(ui): removing a power-level override no longer leaves a blank in the room history. Linux Qt6 build, ctest 4054/4054
- build(sdk): unused Rust code and imports now fail every build, including test builds, and the dead rtc code is removed. cargo test
- fix(ui): the "Applying encryption settings" dialog now grows to show its full text instead of cutting it off. Linux release build
- fix(spaces): rooms with newer-style IDs can be added to a space and stay there after a restart. cargo test
- fix(ui): sliders now snap to their step when dragged with the mouse. Linux Qt6 build, ctest 4072/4072
- feat(ui): the user profile panel shows the person's presence dot and last-seen text. Linux Qt6 build, ctest 4074/4074
- fix(dm): direct chats restored from a previous session show the other person's presence again. Linux Qt6 build, ctest 4062/4062, cargo 1786/1786
- feat(ui): direct messages show the other person's presence under the room name, refreshed every minute and when the DM is opened. Linux Qt6 build, ctest 4074/4074, cargo 1761/1761
- feat(ui): with Show state events on, room history shows join rules, history visibility, power level and other state changes, grouped by type. Linux Qt6 build
- feat(3d): a robot's head looks up and down with its player's camera. Linux release build, ctest 4171/4172 (the failing one predates this change)
- feat(3d): robots are solid: players stop at each other, and players that overlap push each other apart. Linux release build, ctest 4167/4168 (the failing one predates this change)
- feat(3d): a robot whose camera is off or missing shows its user's avatar on its screen. Linux release build, ctest 4157/4158 (the failing one predates this change)
- feat(3d): the meadow has rolling terrain with gentle slopes, and the player starts on the ground wherever it is. Linux release build, ctest 4154/4155 (the failing one predates this change)
- build(3d): installed Linux and Windows builds now carry the 3D engine library and world files, and find them next to the executable. Linux release build, install tree checked
- feat(3d): robots' screens glow in the dark and mirror the sky like glass. Linux release build, ctest 4153/4154 (the failing one predates this change)
- feat(3d): the meadow has a day and night cycle with a sun and a moon, 24 minutes per UTC day. Linux release build, ctest 4153/4154 (the failing one predates this change)
- feat(3d): other participants now see you jump in the 3D world. Linux release build, ctest 4097/4098 (the failing one predates this change)
- feat(3d): the player walks twice as fast in the 3D world. Linux release build
- feat(3d): the meadow's ground and tree trunks are solid. Linux release build
- feat(3d): Space jumps in the 3D world, and the player stands on the meadow's ground instead of floating. Linux release build, ctest 4075/4076 (the failing one predates this change)
- feat(3d): clicking the 3D view captures the mouse and keyboard; Esc or Left Ctrl releases them. Linux release build, ctest 4073/4074 (the failing one predates this change)
- refactor(3d): walking and camera control now run as a script bundled with the world assets. Linux release build, ctest 4064/4065 (the failing one predates this change)
- feat(3d): A and D strafe in the 3D world; the arrow keys turn. Linux release build
- feat(3d): participant video on a robot screen keeps its aspect ratio, with black bars. Linux release build
- feat(3d): the 3D world loads from a disk cache that is rebuilt when the model files change. Linux release build, ctest 4042/4043
- fix(rooms): the room-list preview shows the sender's display name instead of their user ID when the app has not loaded their profile. Linux release build, cargo test
- fix(ui): the window title no longer shows a room after going back to the room list in a narrow window or popping the room out. Linux release build, ctest 4021/4021
- ci(smoke): a new smoke phase checks how the app shows received events and the room list, and what it sends. Linux release build, ctest 4021/4021

## v0.9.10 — 2026-11-21

### Summary

- chore(sdk): update matrix-rust-sdk to the 2026-11-19 fork head, with a ruma update. Linux release build, ctest 4006/4006, cargo 1747/1747
- fix(packaging): the Debian package now depends on libqt6concurrent6, so the app starts on systems without it. CMake configure
- fix(rooms): the room list keeps its last-message preview when the last message is an edited picture, video, file or audio. Linux release build, cargo test
- fix(rooms): the room list shows each room's last message again without opening the room first. Linux release build, cargo test
- fix(chat): /selfie, /poll, /leave and /dm now act in the pop-out window and account they were typed in. Linux release build, ctest 4006/4006
- fix(chat): chat commands read the typed text with mentions as Matrix IDs, so /dm and /invite work with a picked mention. Linux release build, ctest 4006/4006
- refactor(chat): slash commands are dispatched from one command table instead of several if-chains. Linux release build, ctest 4006/4006
- feat(chat): a /dm @user:server command opens a direct message with that user. Linux build, ctest
- fix(calls): a video call started with the camera off keeps its camera button, so the camera can be turned on later. Linux release build, ctest 4001/4001
- fix(calls): avatars in the call lobby and on call tiles are no longer blurry. Linux release build, ctest 4001/4001
- ci(smoke): the smoke test now also signs in through single sign-on, against a fake identity provider. local Synapse and fake provider check
- feat(login): sign in to servers that use single sign-on, with a button for each identity provider. Linux Qt6 release build, ctest 4000/4000, cargo 1745/1745
- feat(i18n): European and Brazilian Portuguese translations. Linux Qt6 debug build, ctest
- feat(timeline): server ACL changes now group with bans and other membership events into one expandable row. Linux Qt6 debug build, ctest 3980/3980, user-verified Qt6
- chore(build): compiler warnings are now errors in every C++ and Rust build configuration. Linux debug and release builds, ctest 3961/3961, cargo 1733/1733
- fix(calls): call audio no longer crashes when the system drops the audio output stream; the stream is rebuilt. Linux release build
- fix(timeline): call membership and slot state events no longer show as unhandled events. cargo 1733/1733
- fix(calls): sticky call members are no longer ignored when the room's call slot was written before Tesseract started. Linux release build, manual test
- feat(timeline): room topic changes now show in the timeline, like room name changes. Windows debug build, ctest 3926/3927
- fix(windows): text drawn after an avatar no longer goes missing after a GPU reset. Windows debug build, ctest

## v0.9.9 — 2026-11-17

### Summary

- feat(ui): extra account windows reopen on launch with the same accounts, sizes and positions. Linux release build, ctest 3954/3954
- chore(sdk): update matrix-rust-sdk to the 2026-11-16 fork head, with SQLite and ruma updates. Linux release build, ctest 3950/3950, cargo 1731/1731
- feat(ui): the quick switcher shows the spaces a room belongs to under its name. Linux release build, ctest 3950/3950, manual test
- feat(messages): links to rooms and events show as pills with the room's name and avatar, also in plain-text messages. Linux release build, ctest 3950/3950, manual test
- feat(messages): an event link pill reads "room › message", so it no longer looks like a room pill. Linux release build, ctest 3950/3950
- fix(ui): the thread panel now has the same mention pills, voice playback and hidden-media handling as the main timeline. Linux release build, ctest 3950/3950
- fix(ui): the hovered message stays fixed while a popup (reaction picker, message menu, receipts) is open. Linux release build, manual test
- fix(ui): the left half of a link or pill in the middle of a message is clickable on Qt. Linux release build, manual test
- feat(timeline): new Advanced setting "Show state events in the timeline" (off by default) shows server ACL, bridge information, service member and room feature changes. Linux build, ctest, cargo
- feat(ui): the room info panel lists a room's service members (bridge bots and the like) under the regular members. Linux build, ctest, cargo
- feat(bridges): rooms that publish the stable m.bridge state event are detected as bridged, like uk.half-shot.bridge. Linux build, cargo
- fix(ui): the room search now filters the "Available to Join" rooms when browsing a space. Linux release build, manual test
- feat(composer): files dragged or pasted from phones, zip archives or other virtual folders attach on Windows without freezing the window. Windows debug build, ctest 3916/3916, manual test
- feat(messages): a received bot command shows as a "Bot command: /name args" line above the message in every layout. Linux build, ctest 3944/3944, cargo 1724/1724
- feat(composer): bot command arguments can be quoted ("two words"), and room and event arguments are sent with the correct id and via. Linux build, ctest 3944/3944
- feat(composer): slash-command autocomplete picks up a bot's new or changed commands while the room is open. Linux build, ctest 3944/3944, cargo 1724/1724
- fix(bots): bot command descriptions that use the current MSC4391 draft (room_id/event_id types, top-level unions) are accepted. Linux build, cargo 1724/1724
- feat(messages): the message menu has "Copy image" on images and stickers, and copied GIFs keep their animation where the target app supports it. Linux build
- fix(ui): long error messages in the forward dialog now word-wrap instead of running off the card. Linux build
- fix(ui): right-clicking in the media viewer no longer opens the message menu behind it. Linux build, ctest media viewer tests
- fix(ui): the Windows status bar no longer flickers when its text or indicator updates. Windows build
- fix(ui): the emoji picker and `:shortcode:` suggestions no longer offer custom image packs in bridged rooms. Windows build
- fix(ui): pack names in the image pack editor show on Windows, and renaming uses the same font size as the displayed names. Linux build
- fix(ui): copying an image to the clipboard on Windows can be pasted into other apps and back into the composer. Windows build
- fix(sync): server details and features are re-read after reconnecting, so a server upgrade is picked up without restarting. Linux release build
- fix(ui): the avatar in the user info panel is sharp, and animated avatars stay animated there. Linux build
- feat(composer): `/sticker <text>` shows matching stickers above the composer; arrows or Tab pick one and Enter sends it. Linux release build, ctest 3921/3921
- fix(ui): context menus widen to fit longer translated labels. Linux release build, ctest popup-menu tests
- build: clang-tidy now runs over the tree via `scripts/clang-tidy.py`, a ctest and a CI workflow, and the code is clean of findings. Linux release build, ctest 3929/3929
- fix(settings): a device sign-out error or re-authentication prompt could be lost when it was handed to more than one device row. Linux release build
- feat(composer): files dragged or pasted from remote locations in Dolphin (SFTP, SMB, MTP) attach on KDE via kio-fuse. Linux build, ctest 3945/3946

## v0.9.8 — 2026-11-10

### Summary

- feat(ui): a "Show deleted messages" option in Settings → Messages lets you hide deleted messages from the timeline. Linux build
- fix(messages): in the IRC layout a forwarded emote names who forwarded it ("* Bob forwarded: Carol waves"). Linux build, ctest 3913/3913
- fix(security): linking a device by QR now refuses to open a sign-in address that isn't https. Linux build, ctest 3912/3912
- fix(security): mention pills show the member's real name (or Matrix ID) with the ID on hover, not the sender's link text. Linux build, ctest 3911/3911
- fix(security): a forwarded message names its original author only when that message is in your local history and matches. Linux build, ctest 3911/3911, cargo 1703/1703
- feat(settings): a new Appearance option centers system messages (joins, leaves, invites) in the Bubbles layout. Linux build, focused ctest

- fix(verification): finished emoji verifications no longer count against the pending limit, so new requests from the same person aren't ignored. cargo 1700/1700
- privacy(gifs): the GIF search id sent to Klipy can no longer be recomputed from your Matrix ID. cargo 1698/1698
- fix(security): a second verification request can no longer take over a pending one by reusing its ID. cargo 1692/1692
- fix(security): the media disk cache now keeps to its size limit during a session, not only at startup. Linux build, ctest 3903/3903
- ci(security): workflow actions are pinned to commit SHAs, and the AppImage build checks linuxdeploy's SHA-256 and pins its GStreamer script. Workflow YAML parses; not run in CI
- fix(security): history exports and their images are readable only by you, and no longer overwrite each other's pictures. Linux build, ctest 3900/3900, cargo 1687/1687
- fix(security): the plain-text history export can no longer be made to show forged message lines. Linux build, ctest 3900/3900, cargo 1687/1687
- fix(security): avatars and pack or room images that can't be stripped of location data are refused instead of uploaded. Linux build, ctest 3900/3900, cargo 1687/1687
- privacy(location): shared-location maps don't load tiles while media previews are hidden for the room. Linux build, ctest 3900/3900, cargo 1687/1687
- fix(security): another user can no longer stop the single-instance lock by taking its folder in /tmp. Linux build, ctest 3900/3900, cargo 1687/1687
- fix(security): remote call video is size-limited, and very long messages with code or blank spans no longer stall the UI. Linux build, ctest 3900/3900, cargo 1687/1687
- fix(security): a damaged voice message can no longer crash Tesseract. Linux build, ctest 3900/3900, cargo 1687/1687
- fix(security): a message with a huge table can no longer freeze or crash Tesseract; oversized tables are cut short. Linux build, ctest 3888/3892, cargo 1672/1672
- fix(security): project files such as `.csproj` and `.sln` are never opened, and other text files ask before opening. Linux build, ctest 3888/3892, cargo 1672/1672
- fix(security): playlists (`.m3u`, `.pls`, `.asx`, …) are never opened, even when renamed to look like media. Linux build, ctest 3888/3892, cargo 1672/1672
- fix(security): Save-As no longer lets a received file's name pick the folder the dialog opens in. Linux build, ctest 3888/3892, cargo 1672/1672
- fix(calls): another member's call server can no longer add fake participants or show media under a real member's name. Linux build, ctest 3888/3892, cargo 1672/1672
- fix(security): oversized images in formats the size check can't read are refused before decoding on Windows and macOS. Linux build; unverified Windows/macOS
- fix(security): members who share a display name are shown with their Matrix ID, also in the per-message profile "via" label. Linux build, ctest 3888/3892, cargo 1672/1672
- privacy(previews): links in encrypted rooms are no longer sent to the homeserver for previews unless a new setting allows it. Linux build, ctest 3888/3892, cargo 1672/1672
- fix(security): forwarding an encrypted message sends what you see, not an edit the homeserver could have slipped in. Linux build, ctest 3888/3892, cargo 1672/1672
- feat(messages): messages sent with a per-message profile show its name and avatar, with the real sender beside it (MSC4144). Windows release build
- fix(messages): forwarding a message no longer carries over its per-message profile. Windows release build
- refactor(settings): settings regrouped into fewer, clearer tabs (Security & Devices, Messages, General). Windows release build + ctest
- feat(composer): a new Settings → General → Composer option replaces text emoticons like `:-)` and `<3` with emoji as you type; off by default. Windows release build, ctest 3825/3825; user-verified Windows
- ci(screenshots): the screenshot fixture reads like a real chat and uses real photos loaded from disk. Qt6 build, ctest 3848/3848, user-verified Qt6
- build: matrix-rust-sdk fork moved to upstream main of 2026-10-25 (`50801276e`), keeping ruma at 0.17.2. cargo 1601/1601
- feat(macos): sign-in opens in the system sign-in window instead of using a local listener. Linux release build, ctest 3842/3842, user-verified macOS
- fix(macos): a DMG install's sessions carry over to the App Store edition when the DMG is built with a Developer ID provisioning profile. User-verified macOS (DMG → TestFlight)
- feat(ui): the sign-in screen explains when a saved sign-in could not be found on this computer. Linux build + ctest
- build(macos): release builds ship a stripped binary with a separate dSYM, about a third smaller. Unverified, pending CI
- fix(ci): the GitHub release no longer includes the macOS dSYM zips. Workflow YAML change, not run
- ci(smoke): new `smoke.yml` runs each shell against a throwaway Synapse: sign-in, messages (plain and encrypted), session restore, sign-out. CI green on Linux, macOS and Windows
- fix(gtk): closing a screen with text fields, such as the sign-in screen after signing in, no longer touches freed GTK widgets. Linux CI smoke test
- fix(macos): signed-in sessions are stored in the login keychain, not in plaintext on disk, when the build lacks the data-protection keychain entitlement. macOS CI smoke test (ad-hoc signed build)
- privacy(gif): Mac App Store builds send one fixed hashed Klipy customer ID instead of a hash of your Matrix ID. Rust unit tests
- docs(privacy): the privacy policy now says what GIF search sends to Klipy and what map tiles reveal to OpenStreetMap. Docs only
- feat(timeline): a developer setting shows events the timeline doesn't render as one-line rows, with a Copy event source action. macOS release build, ctest 3805/3805; user-verified macOS
- fix(calls): the call window follows the light or dark theme instead of always being black. Linux build, ctest 3825/3825; user-verified Qt6

## v0.9.7 — 2026-11-01

### Summary

- fix(a11y): Tesseract no longer crashes on Linux (Qt6) while the window lays out text fields. Linux build; user-verified

## v0.9.6 — 2026-11-01

### Summary

- feat(messages): media captions support Markdown and mentions, like messages, also when a caption is edited. Linux release build, ctest 3824/3824; user-verified
- fix(messages): image, file and video captions show their formatting, links and mentions instead of plain text. Linux build, ctest 3825/3825; user-verified
- build: a pre-commit hook and a Claude Code edit hook keep C++ and Rust formatted, so the style can't drift again. Linux
- style: all C++ and Objective-C++ code is now formatted to the style guide, with no change in behaviour. Linux build, ctest 3824/3825 (uk.po catalog check fails already)
- build: a ctest and a CI step now check C++ formatting against `.clang-format`; it fails until the C++ reformat lands. Linux, ctest cxx_format_check
- build: a ctest now fails when the Rust code isn't formatted with `cargo fmt`, after a one-time reformat of the crate. Linux, cargo check, ctest rust_fmt_check
- fix(sync): Tesseract no longer floods Synapse with thread-subscription requests; thread follow/unfollow is off until upstream is fixed. Linux build; user-verified
- fix(messages): developer mode offers "Copy event source" on undecryptable and deleted messages too. Not built
- fix(messages): "Add to Saved Stickers" is an item in the message action menu instead of a second right-click menu. Linux build, ctest 3820/3821 (uk.po catalog check fails already)
- fix(messages): the hover pill's "more" menu closes when the pointer moves onto another message. Linux build, ctest 3820/3821 (uk.po catalog check fails already)
- fix(ui): links are underlined in the theme's link colour on every platform. macOS release build, ctest 3801/3801; user-verified macOS, GTK and Windows not built
- fix(messages): links whose text differs from the URL, like Markdown `[text](url)`, no longer get a preview card. macOS release build, ctest 3801/3801, cargo 1572/1572
- feat(messages): long code blocks show their first lines with an Expand button. macOS release build, ctest 3797/3797
- fix(messages): forwards into bridged rooms leave out the "Forwarded from" text, so the other network sees the original message. Linux build, ctest 3813/3813
- feat(messages): forwarded messages show who wrote the original and link back to it (MSC4553). Linux build, ctest 3813/3813; user-verified Windows
- perf(sync): background work after sign-in or a cache clear starts after the first room-list response and runs at higher concurrency. Linux release build, ctest 3773/3773
- fix(ui): every room's last activity comes from its newest message and is retried on failure, so inactive rooms are grouped correctly. Linux release build, ctest 3773/3773
- fix(ui): the status-bar activity dot also covers sends, edits, reactions, thread loading, GIFs and server info. Linux release build, ctest 3773/3773
- fix(ui): the Call Rooms and Knocks sections keep their collapsed state, and collapsing a section in a space no longer changes the root's. Linux release build, ctest 3773/3773
- fix(ui): closing Settings while caches are clearing no longer crashes. Linux release build, ctest 3773/3773
- feat(debug): a build option, `TESSERACT_ENABLE_REQUEST_LOG`, adds an opt-in log of homeserver request timings. Linux release build, ctest 3773/3773
- feat(login): a per-user `provisioning.json` can preset the homeserver and username, and a Matrix ID typed or provisioned prefills the sign-in page. Linux release build, ctest 3762/3762
- feat(windows): the whole app follows Windows High Contrast themes, overriding the in-app theme and accent while it is on. Windows release build + ctest 3732/3732; user-verified live
- fix(windows): the custom title bar follows High Contrast themes and uses the system caption font. Windows release build; user-verified live
- fix(calls): hanging up no longer freezes the window while the call is left. Linux release build, ctest 3803/3803
- fix(calls): a call that ends, fails or is dropped no longer leaves you listed as a participant for other people. Linux release build, ctest 3803/3803
- fix(calls): people who leave or are removed stop receiving the call's media keys, and keys that fail to send are retried. Linux release build, ctest 3803/3803
- fix(calls): several callers can ring at once, and ignored users no longer ring or appear in the call banner. Linux release build, ctest 3803/3803
- fix(calls): a room whose call slot predates encryption is repaired when a call starts, and a closed slot is no longer reopened. Linux release build, ctest 3803/3803
- build(sdk): a test fails if a `std::string`-carrying cxx type returns to the Rust bridge, where it crashed with the newer WebRTC. Linux release build, ctest 3803/3803
- fix(calls): your call's Join no longer disappears for other people a few seconds after you start it. Linux release build
- build(ci): Linux CI and Flatpak builds install clang 21, which the newer WebRTC requires. YAML parsed only, not run on CI
- fix(calls): calls use the latest LiveKit and WebRTC, which stop trusting the disclosed eMudhra certificates and fix several reconnect bugs. Linux release build (Qt6 + GTK4), ctest 3750/3750
- fix(calls): Join in the call lobby releases the lobby's camera before the call opens its own, so the call no longer finds the camera busy and starts with video off. Qt6 build, ctest 3504/3504
- fix(calls): call members written by newer Element clients (no `livekit_alias` in their preferred focus, which ruma's typed model rejects as an empty membership) are read from the raw event instead, so they appear in the call banner, get frame keys and have theirs applied, and ring. cargo 1309/1310 (unrelated `uppercase_http_scheme_is_kept` fails), ctest 3500/3500, user-verified with Element on a phone
- feat(calls): MatrixRTC sticky `m.rtc.member` events are read from the SDK's sticky map (matrix-sdk now pinned to an upstream commit with MSC4354), merged with legacy members, and show in the call banner; a call also publishes its own sticky `m.rtc.member` (leaves on hang-up, slot close, SFU failure or the room turning encrypted) and rings a DM with a sticky `m.rtc.invite`; `m.rtc.slot` is opened by the first joiner and added to new private rooms and DMs. cargo 1309/1310 (unrelated `uppercase_http_scheme_is_kept` fails), ctest 3504/3504
- feat(calls): `m.rtc.invite` is understood (targeting, slot, lifetime, own join/decline) and the call banner offers Decline, sent as `m.rtc.decline`, and drops it when the caller withdraws the invite; key events are accepted in the legacy and `m.rtc.encryption_key` shapes, bound to the sender's member event, and LiveKit participants with MSC4195 hashed identities map to their member. Qt6 build, ctest 3504/3504
- fix(calls): call frame keys are accepted only from live call members (a key that arrives before its membership event waits up to 60 s) and, with "exclude insecure devices" on, only from cross-signed devices; a rotated key is sent first and used 5 s later, leaves within that window share one rotation, keys also rotate every 30 min, and a joiner is sent the key in use without a rotation (as Element Call does; rotating for a joiner left it unable to read us and LiveKit then gave up on our key). cargo 1309/1310 (unrelated `uppercase_http_scheme_is_kept` fails), ctest 3504/3504
- feat(settings): a "Detect automatically" checkbox next to the profile timezone keeps it in sync with this computer's timezone. Linux release build, ctest 3757/3757
- feat(ui): Appearance > Timeline can show each sender's timezone difference (like "+2h") next to their name, off by default. Linux release build, ctest 3757/3757
- fix(windows): the title bar, window border and status-bar links follow the in-app accent, tinting the title bar with Windows' accent option. Windows release build + ctest 3720/3720; user-verified live
- build(ui): the shared UI code builds as separate toolkit, platform, views and app libraries. Linux Qt6 + GTK, Windows and macOS builds, Qt6 ctest
- build(macos): screenshot mode captures a 1440×900 window, a Mac App Store screenshot size. macOS release build
- fix(macos): text no longer draws upside down after other drawing leaves CoreText's text matrix flipped. macOS release build
- fix(ui): screenshot mode no longer crashes when a voice message is on screen. macOS release build
- build(macos): the macOS build no longer prints the duplicate `-lSystem` linker warning or the null-reference test warning. Linux release build, ctest 3772/3772
- ci: a nightly workflow builds only the Rust SDK for every build type to keep the Rust cache warm, and failed builds no longer save a cache. YAML parse only
- feat(ui): messages from other people can be reported to your homeserver's administrators from the message menu, with an optional reason. Linux release build, ctest 3751/3751
- fix(settings): signing out a device on an account-portal (MAS) server now opens the portal page instead of failing with 404. Linux release build, cargo test
- fix(macos): "Restart now" restarts the Mac App Store build reliably instead of showing an error. Untested
- fix(macos): another user on the same Mac can run Tesseract while it's open in your session. Untested
- fix(ui): saving a file from the media viewer works in the sandboxed Mac App Store build. Untested
- build(macos): the Mac App Store preset now builds a universal arm64 + x86_64 app. CI universal build
- build(rust): `-DTESSERACT_RUST_LTO=ON` builds the Rust library with fat LTO, much smaller on disk but slower to build. macOS build
- ci(macos): the Mac App Store jobs read their secrets from the `appstore` environment. CI universal build
- fix(ui): the screen-share picker can no longer choose a source or cancel twice on macOS. macOS release build, ctest 3729/3729 (ASan)
- fix(settings): an avatar file picker that finishes after its settings controller is gone no longer touches freed memory. macOS release build, ctest 3729/3729 (ASan)
- test: shell tests run worker callbacks on the test thread, fixing a race that crashed the invites test. macOS release build, ctest 3729/3729 (ASan)
- test: the animated-image test no longer reads past its pixel buffer. macOS release build, ctest 3729/3729 (ASan)
- fix(ui): the thread list's "mark all as read" icon and the thread search bar now use the current theme's colours. macOS release build, ctest 3729/3729
- chore(ci): the manually-run test workflow adds an AddressSanitizer build and a keyring for the keychain tests. YAML parse only
- feat(ui): right-clicking a message offers the same actions as its hover toolbar. Linux Qt6 build
- chore(ci): the Flatpak job retries its source and runtime downloads, so a transient crates.io or Flathub error no longer cancels the release run. YAML parse only

## v0.9.5 — 2026-10-26

### Summary

- fix(ui): the space picker sidebar scrolls when there are more spaces than fit, with a fade at the edge that has more. Qt6 ctest 3742/3742, tested by the user
- fix(ui): editing a message now puts the cursor at the end of the text instead of the start. Linux release build (Qt6 + GTK4)
- fix(ui): open room tabs are now saved and come back after switching accounts or restarting the app. Linux release build (Qt6 + GTK4), ctest 3739/3739, tested by the user
- fix(ui): the space picker no longer shows every space as empty after an account opens in another window. Linux release build (Qt6), ctest 3736/3736
- fix(ui): the app no longer freezes for seconds when the connection drops while the thread list updates. Built and tested by the user
- fix(ui): the account picker can be used from the keyboard (arrows, Tab, Enter, Esc) on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(ui): closing a window hands over every account it owns, and no window shows an account that another window owns. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(win32): Ctrl+click on an account in the picker now opens its window on Windows. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(qt): the desktop theme and accent are read without blocking the window and correct themselves when the portal answers late. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(ui): an @ mention lookup that is still running no longer outlives the account it belongs to. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(ui): quitting with a pop-out window open no longer aborts the app on Windows and macOS. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(login): closing a window during sign-in no longer aborts the app. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(win32): a debounced action no longer stalls for good if its delayed post is dropped. Linux release build (Qt6 + GTK4), Windows cross-build compiles
- fix(ui): the account picker opens above the user strip on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3624/3624
- fix(ui): popup dropdowns get rounded corners on Linux and macOS. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3624/3624
- fix(login): if the system browser cannot be opened, the login screen shows the sign-in URL on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3621/3621
- fix(ui): the Qt composer now sends typing notices. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3618/3618
- fix(ui): the macOS composer uses the same mention, command and emoji popups as every other window. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3618/3618
- fix(ui): animations keep playing while the pointer moves over the timeline on Windows. Windows release build
- fix(media): an image that fails to decode is no longer requested again and is dropped from the cache. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3607/3607
- fix(media): an animated replacement of a still image now shows on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3607/3607
- fix(ui): the account picker has the same width on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3605/3605
- fix(ui): a tray click on macOS brings the window forward when something is unread. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3605/3605
- fix(accounts): switching to an account with cached rooms reopens its tabs at once on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3603/3603
- fix(settings): clearing caches no longer closes Settings on Windows and macOS. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3603/3603
- fix(login): after a failed sign-in, GTK, Qt and macOS show the error and let you sign in again. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3599/3599
- fix(login): cancelling Add Account no longer blanks the open room on macOS. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3599/3599
- fix(ui): choosing Add Account shows an "Add Account" status message on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3580/3580
- fix(ui): Windows repaints the unread-account dot at once. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- fix(ui): custom emoji and sticker pickers refresh after a pack edit on every platform. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- refactor(ui): the settings server-info, own-profile and profile-field updates are handled once for all shells. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- fix(ui): the macOS account picker shows unread dots. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- fix(ui): the call pop-out follows theme changes on Linux. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- fix(ui): macOS shows key-download progress. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- fix(ui): macOS hides the mention popup on room switch and refreshes the slash popup when bot commands change. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- fix(ui): GTK no longer waits 25 s on a slow desktop portal. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- refactor(ui): remove unused history-pagination code from the Windows, GTK and Qt shells. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3578/3578
- refactor(ui): starting a message edit now focuses the composer on Windows and in pop-out windows, as on the other shells. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3576/3576
- refactor(ui): macOS restores the previous tabs as soon as their rooms are known, like the other shells. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3576/3576
- fix(ui): one notification policy on every shell, so a visible but unfocused window no longer drops notifications. Linux release build (Qt6 + GTK4), Windows cross-build compiles, ctest 3574/3574
- fix(ui): GTK repaints the animated stickers in the settings tab. Linux release build (Qt6 + GTK4), ctest 3569/3569
- perf(ui): on Windows only the animated parts of the chat repaint each frame, not the whole window. Linux release build (Qt6 + GTK4), ctest 3569/3569
- refactor(ui): the status bar shows the same "Not logged in", "Restoring session…" and "Connected" messages on every platform. Linux release build (Qt6 + GTK4), ctest 3567/3567
- fix(ui): on Windows a homeserver error shown in the status bar could become a clickable link; only the update notice carries links now. Linux release build, ctest unchanged
- refactor(ui): the status-line sync progress is shared by all platforms, and macOS now waits 300 ms before showing "Syncing rooms…". Linux release build (Qt6 + GTK4), ctest 3563/3563
- fix(ui): after a session expires, GTK and Qt sign the account out like Windows and macOS instead of re-running the startup restore. Linux release build (Qt6 + GTK4), ctest 3558/3558
- fix(ui): signing out shows "Signed out" (or "Signed out of <account>") on every platform, including macOS. Linux release build (Qt6 + GTK4), ctest 3558/3558
- refactor(ui): avatar, image and map-tile loading is one shared implementation instead of four per-shell copies. Linux release build (Qt6 + GTK4), ctest 3552/3552
- refactor(ui): dropped video/audio probing is one shared dispatcher with per-platform probes instead of four copies. Linux release build (Qt6 + GTK4), ctest 3547/3547
- refactor(ui): invite/knock lists, the typing bar, the timeline scroll position and the /gif popup are shared by all shells. Linux release build (Qt6 + GTK4), ctest 3545/3545
- refactor(ui): the GIF strip's fetch, decode and animate provider is shared by all four shells, and macOS pop-outs now get the strip. Linux release build (Qt6 + GTK4), ctest 3543/3543
- refactor(ui): shared view callbacks (room list, tab bar, space root, room view) are wired once for all shells. Linux release build (Qt6 + GTK4), ctest 3540/3540
- refactor(ui): the quick switcher, message search, forward picker and find-in-room share one implementation across all shells. Linux release build (Qt6 + GTK4), ctest 3537/3537
- refactor(macos): the main window shares the common window code like the other shells. macOS release build
- fix(ui): numbered lists now start at the number the sender chose, and an empty list item still shows its number (MSC4313). macOS x86_64 release build, ctest 3515/3517
- feat(settings): the encryption privacy options now apply when Settings closes, without a restart. Linux debug build, ctest 3534/3534
- fix(ui): a message blocked by an unconfirmed device or changed identity now says why on hover and in a dialog with the options that can help. Linux release build, ctest 3529/3529
- fix(ui): a user's profile opened from a `matrix:` link or the send-blocked dialog now shows their name and avatar. Linux release build, ctest 3529/3529
- feat(ui): new Privacy setting "Don't send to people with unconfirmed devices" (on by default); turn it off to send to every device as before 0.9.4. Linux release build, ctest 3529/3529
- fix(ui): bare URLs in messages sent with HTML formatting are now clickable. Linux release build, 3 new ctest cases
- fix(ui): the space picker no longer covers the user-info strip, and hides when the sidebar is collapsed or single-pane. Built and tested by the user
- fix(ui): Clear Cache no longer erases the room browser's remembered servers from the `im.gnomos.tesseract` account data; the synced preferences that survive a prefs rewrite now come from one `carried_prefs_()`. Linux release build, ctest 3521/3521
- fix(ui): the login view's Sign in button, "Create an account" link and password toggle are disabled while the server's sign-in methods are still being checked (the same wait Enter already honours), so a click can't start the wrong flow. Linux release build, 40 login ctest cases pass, 1 new, user-verified
- feat(ui): the server browser shows cards in two columns when wide, highlights the card under the pointer and picks a server on a click anywhere on it (the "Use this server" button is gone), and shows each server's favicon (fetched from its own site when the browser opens, stored in the media disk cache). Linux release build, 84 related ctest cases, 2 new cargo tests, user-verified
- feat(build): `TESSERACT_ENABLE_SERVER_BROWSER` (default `ON`) compiles the server browser and its community list in or out, with a matching `server_browser` Cargo feature. Linux release build with the flag on and off
- feat(ui): pin a space from its room-list context menu to give it an avatar tab in a new column left of the room list (Home tab, drag to reorder, aggregated unread); pins sync as `pinned_spaces` in the `im.gnomos.tesseract` account data. Linux release build, ctest 3513/3513
- fix(ui): in-app drag ghosts were drawn scale-times too big on HiDPI (the image's device-pixel size was used as a logical size). Linux release build, ctest 3513/3513
- chore(ui): unjoined-space summary fetches are owned per space, so the room list and the space-root panel no longer cancel each other's and retry backoff survives space switches. Linux release build, ctest 3513/3513
- feat(ui): a bridged room shows its network logo (or a cable glyph) before the room title in the header, with a tooltip saying the room is connected to that network and its rules apply; hidden when the room is marked as not bridged. Built and tested by the user; 1 new test case
- feat(ui): the "Find a server" browser names where its list comes from, with a footer link to the provider's site; fetching, caching and parsing now sit behind a `ServerListProvider` trait in `sdk/src/client/server_list.rs` (servers.joinmatrix.org is the only implementation). Linux release build, cargo 1 new test, user-verified
- fix(ui): the login view ignored the dark theme: it is created lazily and never received the current theme, and its `set_theme` skipped the root widget's `apply_theme`. Fixed in all four shells; `tk::TextField`/`TextArea` also take their text colour from the theme now. Linux release build (Qt6 + GTK4)
- fix(ui): joining a room found by `#alias:server` in the Join a Room dialog now routes through the alias's server; the join used the resolved room id, whose own server part may be missing (room v12). Linux release build, 1 new ctest case
- fix(ui): a scroll gesture keeps the wheel with the view that took it, so a combobox or inner list sliding under a stationary pointer no longer grabs the rest of the gesture (or changes its value); it ends after 400 ms without wheel events and no momentum, or when the pointer moves. A click during a coast only stops it. Shared in `tk::Host`, all backends. Linux release build, 3491 test cases pass, user-verified Qt6
- feat(ui): the room timeline lays its rows out in a content column (default 100%, i.e. unchanged; narrower sits beside the room list), so join/leave lines, room events and messages stay together in wide windows; Settings → Appearance sets the width (30–100%) and left/centered position. Not used in thread panels or the IRC layout. Linux release build, ctest 3482/3482
- feat(ui): new `tk::Slider` widget (keyboard, pointer drag, accessibility role on all four a11y bridges); the media viewer's scrub bar is rebuilt on it. Linux release build, ctest 3482/3482
- fix(ui): Room Settings → Moderation no longer shows a disabled Unban button on banned users you lack permission to unban; the button is omitted. Linux release build, ctest moderation + i18n pass, user-verified
- feat(ui): the login view's "Find a server" opens a browser of homeservers from the community list (servers.joinmatrix.org, sliding-sync servers only, cached for a day) instead of steering new users to matrix.org; "Create an account" with an empty field opens it too, while an empty field still signs in to matrix.org. Linux release build, ctest 3443/3443, cargo 5 new tests, user-verified on Qt6
- fix(ui): on Qt6 a native line edit was painted into the window under its canvas copy (`WA_DontShowOnScreen` only applies to top-level windows), so it showed through anything drawn over the field and darkened translucent placeholders; `NavLineEdit` now paints only while being captured. Multi-line text areas are unchanged. Linux release build, user-verified
- docs(license): added a GPLv3 section 7 additional permission (`LICENSE-EXCEPTION.md`) for Apple App Store distribution. Docs only
- feat(ui): clicking the target avatar on a join/leave/invite/kick/ban line (a lone event, an expanded group's member, or a line of a non-expandable group) opens that user's profile panel, also exposed as a "View profile" accessibility action; collapsed expandable summaries still expand on click, and the IRC layout draws no avatars. Linux debug build, ctest 3435/3435, user-verified
- chore(ui): new `tk::ClipScope` / `tk::OpacityScope` RAII guards pop canvas clips and opacity on scope exit; the hand-paired push/pop calls across `ui/shared` and the GTK host now use them, except clips that span `paint_before_children`/`paint_after_children` (RoomInfoPanel, SettingsPage, KnownPacksList). Linux release build, ctest 3433/3433, user-verified
- fix(ui): the user profile panel no longer stretches non-square avatars; `draw_avatar` centre-crops them to a square (the panel draws the full-resolution original, not the pre-cropped thumbnail). Linux release build, ctest 3433/3433, user-verified
- chore(sdk): removed the unused `list_rooms` FFI method (superseded by push-based room updates plus `room_info_by_id`) and the dead `MediaGate::stale_len` diagnostic helper. cargo build clean, cargo tests 1174/1175 (1 failure unrelated to this change, in URL-preview scheme handling)
- fix(ui): a URL shown only inside a Markdown code block or inline code span no longer triggers a link-preview card, on send or on receive. Build and user-verified
- feat(sdk): the profile panel lists the rooms you share with a user via MSC2666 mutual rooms (unstable or spec 1.19 endpoint, detected from the server), loading more as you scroll; room avatars in the list load on demand. cargo tests 1167, Windows build, user-verified Windows
- feat(ui): the user profile panel is a two-column card (avatar, name, buttons left; profile fields and a scrollable rooms-in-common list right) and shows trust as a shield icon with a tooltip instead of a text label. Windows debug build, ctest 3399/3400 (the failure is a Bubbles layout test, not touched here), not run by eye
- feat(ui): in the Bubbles layout, your own messages sit on the left while the thread list, a thread, or the room info panel is open. 4 new ctest cases, not built or run

## v0.9.4 — 2026-10-18

### Summary

- fix(media): opening a file with a very long name on Windows shortens the name to fit the 260-character path limit (including the Zone.Identifier stream) instead of failing to write it. Windows build, ctest 3393/3393
- fix(tests): the 9 Windows-only ctest failures: slash-command tests no longer start with `/` (Catch2 reads it as an option on Windows), the emoji backend probe skips its negative check on Win32, and the focus tests lay the view out before selecting a room. Windows release ctest 3393/3393
- feat(ui): clicking a system notification for a thread reply also opens that thread (main window or pop-out); the click now carries the event id and the thread root is resolved from the event cache, falling back to the homeserver. cargo check, Windows build not yet run, Linux/macOS unverified
- feat(sdk): MSC4306 thread subscriptions: replying or being mentioned follows a thread, unfollowed threads no longer show unread, and the thread panel and list get a follow bell and a followed-only filter (new `tk::ToggleButton`; `IconCache` now re-rasterises when the SVG changes). Windows build, user-verified
- fix(ui): text symbols like ✿ are no longer treated as emoji, so they stop rendering at emoji size and sitting too high; only codepoints with the Unicode `Emoji` property match. Linux Qt6 user-verified; 1 new ctest case, not run
- fix(sdk): clicking your own custom-image reaction now removes it instead of sending a duplicate; `send_reaction_custom` toggles when you already reacted with that image. cargo check, user-verified
- feat(ui): the Settings Server tab shows the server's software and version, Matrix spec range, upload limit and login methods, which Tesseract-used features are Stable/Experimental/Not supported, and what the account may change. Windows build, cargo tests 6 new, ctest 5 new + i18n pass
- feat(ui): the room browser's server field is a searchable picker: type an address and press Enter to search it, and it is remembered (8 most recent, `im.gnomos.tesseract` `directory_servers`) once its directory answers; defaults are your homeserver, activematrixrooms.com and matrixrooms.info; the Browse tab's card is 50% wider. Windows build, new ctest cases pass, user-verified Windows
- fix(ui): `ComboButton` (e.g. create-room) draws its chevron as a vector shape like the other dropdowns instead of the `▾` glyph, which fell back to an emoji font. Windows build, user-verified
- fix(review): follow-up review fixes: pasted images named with a UTC timestamp, sender name colours use a fixed hash, GTK `post_to_ui` bundles freed and exceptions contained, create-room invitees split on whitespace/semicolons too, table-summary a11y cache keyed by a keyed 128-bit SipHash (`tk/siphash.h`) so crafted bodies can't collide, message-search row and accessibility separators translated, device signed out when restoring a finished login fails. Qt6 build, ctest 3406/3406
- fix(ui): expanding the room info member list only requests avatars for rows on screen instead of every member at once; the rest load as they scroll into view. Linux build, user-verified
- fix(sdk): switching to a previously visited room paints its full recent history at once instead of one event first: older chunks are loaded from disk before the first reset, only when the cache holds events before its first gap (never the network). cargo tests 1159, user-verified
- fix(ui): clicking a system notification with several main windows open now raises the window showing that account instead of switching whichever window installed the notifier to it (Qt6/GTK4/Win32 share `ShellBase::on_notification_clicked_`). Qt6 build, ctest 3 new
- fix(ui): app-wide settings (compact room list, theme, fonts, layout, avatar animation, low power, presence, media previews, …) now apply to every open main window, not just the one Settings was opened in; per-window effects moved to `apply_setting_to_window_`. Linux debug build, ctest 3402/3402
- fix(qt): Ctrl+Z works in the compose box again; inline-emoji sizing now uses a `QSyntaxHighlighter` instead of `mergeCharFormat`, whose undo commands were re-pushed on every undo. Qt6 build, user-verified Qt6
- fix(ui): switching to a room no longer leaves the message list blank for ~600 ms: the room-switch gate stops waiting on avatars (fixed-size slot, no reflow), a failed media fetch/decode releases it, and keys already in failure backoff or with a failed preview (never re-requested on a revisit) are skipped instead of running to the timeout. Linux release build, ctest 3401/3401
- feat(emoji): the emoji picker always opens on the Frequents tab instead of the last-used one (when there are frequents), and stays open after an emoji is inserted into the composer (focusing the composer no longer dismisses it). Qt6 + GTK4 build, ctest 3402/3402
- feat(emoji): emoji picks are also written to Element's `io.element.recent_emoji`, so Element's recent emojis follow Tesseract; the SDK's typed content replaces our hand-written parser. cargo tests 1155, Qt6 + GTK4 build
- fix(bridge): a recorded bridge status is no longer re-fetched after a week (that made every room's full state load again); a failed lookup still writes nothing. cargo bridge tests
- fix(review): whole-app code review fixes. Security: frame keys accepted only from a known sending device and wiped on rotation, fetches and GIF URLs go through the guarded client, no sender/body leaked to MPRIS, proxy credential kept in the OS keyring, notification images and caches owner-only, HTML export links `noopener noreferrer`, SDK text can't spoof a UI image carrier, search index purged on clear
- fix(calls): call lifecycle (hang up before sign-out, account switch and quit; screen share stops when the call or capture ends), per-participant frame bounds and stride checks, per-account call sinks, only DMs ring, encryption-unknown rooms refused
- fix(send): blank replies/edits, Send held until dropped AV metadata is stripped, attachments and caption restored on upload failure, `/me` and `/shrug` keep formatting, non-ASCII mentions match
- fix(sync): failed backfill/seed/space/pack fetches retry instead of caching as done, sync-start failures retry with the reason shown, per-room state and decrypt hand-off bounded, prefs saves ordered, failed session saves warn
- fix(media): attachment/sticker/map-tile/cache writes atomic, capped and sniffed, off the UI thread; avatar and outgoing-image decode budgets; download queue indexed
- fix(rooms): list fingerprint covers badge/mute/DM/preview, `/leave` asks first, power-level and topic edits start from or restore server state, thread subscriptions and accessible rows follow the filter
- fix(i18n): SDK-generated previews, decrypt reasons, pin actions and search time units translated; duplicate `pseudo.po` entries removed; invalid `\x01`/non-UTF-8 strings no longer abort the FFI
- fix(platform): lifetime, accessibility and timer/handler cleanup on GTK/Qt/Windows/macOS shells (Jump List escaping, tray re-add, Keychain flush guard, UIA COM threading, SIGHUP graceful quit)
- chore(ci): failed workflow runs now save their Rust build cache too (`cache-on-failure` on every `rust-cache` step), so a retry after a C++ or packaging failure skips the Rust build. YAML parse only
- fix(macos): the minimum macOS is now 13 Ventura, and CI builds the bundled libopus for it instead of shipping Homebrew's, whose macOS 26 minimum most likely kept the DMGs from launching on anything older. A configure warning and a CI check catch a libopus built for a newer macOS. macOS arm64 build, CI DMG voice playback user-verified; not run on macOS 13
- feat(packaging): the macOS DMGs are Developer ID signed (hardened runtime, mic/camera/location entitlements) and notarized in CI when the signing secrets are set, ad-hoc otherwise. CI-signed DMG user-verified on macOS (Gatekeeper, session kept on upgrade, mic/camera/location, voice playback, notifications, Launch at Login)
- feat(macos): `TESSERACT_MAC_APP_STORE` (preset `macos-appkit-arm64-appstore`) builds a sandboxed Mac App Store edition with App Store signing, a signed `.pkg` (`appstore-pkg`) and a CI upload job; it moves a DMG install's data into the container on first launch. macOS arm64 release + App Store builds; ctest not run (Intel host), signed `.pkg` untested
- feat(ui): right-clicking a timeline link with nothing selected offers "Copy link" in the shell's copy menu. Windows build, ctest (copy/i18n subset), user-verified Windows
- feat(ui): clickable regions now show hover feedback and a pointing-hand cursor. `tk::Widget` gains opt-in hover/click (`set_hoverable`, `set_on_click`, `cursor()`) and `tk::Button` is built on it; the room header title, profile/room-info avatars, room-list +/×, composer chip × and the switcher chips use it. Qt6 + GTK4 build, ctest 3321/3321
- refactor(ui): crypto wording follows MSC4161 (message keys, key storage, confirmed devices, digital identity, recovery passphrase, Devices tab, linking a device); English strings only, catalogs follow. Windows build

## v0.9.3 — 2026-10-13

### Summary

- fix(packaging): the Windows uninstaller removes its Add/Remove Programs key again (a 64-bit registry view left set by the `DefaultHomeserver` cleanup hid it from the template's delete). Windows installer user-verified
- fix(send): the metadata strip now runs on every real send path, single images (animated too), files and gallery items, not only the sync/gallery ones; a photo sent as a file loses its EXIF/GPS while TIFF/RAW, SVG, BMP and JPEG 2000 files go byte-identical, TIFF is never truncated, and PNG/WebP keep only rendering chunks (C2PA and private chunks are dropped). Qt6 build, ctest 3277/3277, cargo 1065
- fix(send): the "can be stripped?" check no longer runs when a smaller recompression wins, and a crafted HEIC can't stall it. A gallery with any refused image sends nothing and keeps the composer. Qt6 build, ctest 3277/3277, cargo 1065
- fix(login): a retired login client is freed only when no worker is running (a lookup in flight when the proxy changed could use it after free). Qt6 build, ctest 3277/3277
- fix(accounts): soft-logout recovery restores with the stored store key off the UI thread and never wipes the account when it fails (it used to destroy the crypto store). Qt6 build, ctest 3277/3277
- fix(encryption): Enable recovery asks before replacing an existing server key backup instead of deleting it. Qt6 build, ctest 3277/3277, cargo 1065
- fix(settings): `app_settings.json` is saved atomically with a `.last-good` copy, and an unreadable file is moved to `.corrupt` and recovered instead of being overwritten with defaults. Qt6 build, ctest 3277/3277
- fix(export): history export takes an image's file extension from its bytes, never from the sender's file name, and skips anything that isn't a raster image. cargo 1065
- fix(calls): another member's SFU service must be public https (no redirects, no internal addresses), at most 4 remote SFUs per call, and server error bodies are no longer logged. cargo 1065
- fix(rooms): an upgraded room is hidden from the room list and quick switcher only once its successor is joined. Qt6 build, ctest 3277/3277
- fix(packaging): a silent uninstall (what an upgrade runs) keeps the provisioned `DefaultHomeserver`. NSIS script only; not built here
- feat(login): a settings button on the first-login screen opens Settings with only Network, Language and About, so a proxy can be set before the first sign-in; a proxy change made there applies immediately (no restart) and Settings closes back to the login screen. `SideTabView` re-clamps its scroll offset when tabs are hidden; the replaced login client is retired (not freed) while discovery workers may still use it, and discovery re-runs after a proxy change; an invalid Manual proxy URL now fails closed instead of falling back to the system proxy. Qt6 + GTK4 build, ctest 3267/3267, cargo net_proxy
- fix(windows): avatar initials render through BetterText (cached static-label captures) so emoji use the bundled Noto Color Emoji instead of Segoe UI Emoji; plain DirectWrite remains the fallback. Windows build, user-verified
- feat(login): the login view's default homeserver can be provisioned (Windows registry `DefaultHomeserver`, macOS preference, Linux `/etc/tesseract/provisioning.json`); the NSIS installer writes it from `/DEFAULT_HOMESERVER=<host>`. Windows build + NSIS installer user-verified; macOS/Linux loaders unbuilt
- fix(send): animated images (GIF, WebP, APNG, AVIF, JXL) are no longer recompressed to JPEG and stills only when smaller (new Settings → Media toggle); photo formats are stripped of metadata on upload and an image that can't be stripped is never sent as an image. Qt6 build, ctest 3259/3259, cargo 1055
- feat(images): JPEG XL stills and animations render on every platform via a Rust `jxl-oxide` decoder. Qt6 build, ctest 3259/3259, cargo 1055
- fix(ui): the offline banner says "Can’t reach the server" when the OS still has a network and only the homeserver is unreachable; "No internet connection" is shown only when `is_network_available()` agrees. Qt6 build, i18n catalogs, user-verified Qt6
- refactor(settings): preference controls bind straight to `Settings` fields (`SettingBinder`), and the settings view reports one `on_setting_changed(SettingKey)` instead of ~35 per-preference callbacks; `ShellBase::handle_setting_changed_` saves once and applies side effects per key. Qt6 build, ctest 3222/3222
- fix(calls): the call lobby disables Join and says why ("A moderator needs to start the call.") when the user lacks the permission to start a call nobody has joined, instead of failing with `M_FORBIDDEN` after the click; re-evaluated on room-info updates. Qt6 build, ctest (call/i18n subset), user-verified Qt6
- feat(settings): Bubbles layout option "Show my name and avatar" (Appearance → Layout, default on, shown only for Bubbles): own bubbles get the avatar in a right gutter and the name above, like other people's rows. Qt6 build, ctest 3218/3218, user-verified Qt6
- fix(quick-switcher): upgraded (tombstoned) rooms are no longer listed, in results or recents. Qt6 + GTK4 build, user-verified Qt6
- fix(room-list): upgraded (tombstoned) rooms are hidden from the room list (the open one stays until you leave it). Qt6 build
- fix(calls): joining a dedicated call room no longer rings the other members, and incoming rings in call rooms are ignored. cargo 1014
- fix(encryption): a cancelled verification shows plain wording (e.g. "Another of your devices already took this request") instead of the Matrix protocol text; the SDK now forwards the cancel code to `on_verification_cancelled`. Qt6 + GTK4 build, ctest 67/67 (verification/overlay/i18n subset)
- fix(jump-to-date): Jump to date works on servers whose cached `/versions` is stale (e.g. right after a homeserver upgrade); the SDK's cached version set picked the unstable MSC3030 path and got `M_UNRECOGNIZED`. Server info now reads versions and feature flags from the SDK (no separate `/versions` request) and resets its cache on each fetch. Qt6 build, cargo 1013, user-verified Qt6 (zendrite)
- refactor(sdk): `get_server_info` / `on_server_info_ready` carry a typed `ServerInfoFfi` instead of a JSON string (`SpecVersion`/`ServerInfo` moved to `types.h`, `ServerInfo::from_json` removed). Qt6 build, ctest 3215/3215
- feat(settings): configurable fonts (Appearance → Fonts): a base size that scales every text role together, UI and monospace families, per-category size and family overrides (Messages, Secondary text, Room list, Headings, Buttons, Emoji), a live preview and Reset to defaults; applied live to every window. Qt6 + GTK4 build, ctest 3217/3217
- feat(ui): searchable pickers look like comboboxes (drawn ▾ chevron, shared border) and scroll through every match with a draggable scrollbar, opening on the current value; popup surfaces on Qt no longer steal keyboard focus on click; settings section titles get a full-width rule. Qt6 build, ctest 3217/3217
- fix(calls): joining a call someone else started no longer needs the "Start Element Call calls" permission (the call slot event is sent only when starting), so level-0 users can join; the header call button now checks start vs join permission, the permissions editor's Start calls maps to `org.matrix.msc3401.call`, and a new Join calls combo covers `call.member`. Qt6 build + ctest 3202/3202, cargo 1013, user-verified Qt6
- feat(settings): compact room list (Appearance → Layout → Room list): name-only rows with an avatar sized to the name text, chosen with new `tk::RadioGroup` radio buttons next to a live preview; the Theme selector now uses the same radios (screen-reader visible, sized to its labels). Qt6 build + ctest 3198/3198
- feat(media): open images, videos, audio and files in the OS default viewer (Settings → Media checkbox, plus an "Open in default viewer" button in the viewer). The file is saved under its original name in a private temp folder (wiped at startup and exit); the extension, declared mime and sniffed contents are compared and a mismatch asks first (open anyway / rename / cancel), executables are never launched (offered Save as instead), and anything that isn't an image, audio, video, PDF or plain-text file asks "Open this file?" first. File-card clicks are now one shared handler instead of eight shell copies. Qt6 build + ctest 3198/3198, cargo 15 new tests
- feat(settings): compact room rows show the last message as a hover tooltip, and the collapsed (icon-only) sidebar column is narrower with a smaller user-strip avatar. Qt6 build + ctest
- feat(viewer): media viewer buttons show hover tooltips. Qt6 build
- feat(media): temp files opened in the OS app get the macOS quarantine flag, like a browser download. Linux build only
- fix(stickers): animated stickers in the picker no longer animate erratically while an animated image is in the timeline; partial animation repaints now track the picker's own cache key (`AnimDamageSink::note_image` takes a `CacheKey`). Qt6 + GTK4 build, user-verified Qt6
- fix(images): the image GC now re-measures decoded-image caches (including per-size scaled copies) and enforces their byte ceilings, and drops scaled copies of images nothing has painted recently (`Image::trim_derived`, Qt6 + GTK4). Qt6 + GTK4 build, pixmap-cache tests, user-verified Qt6
- fix(calls): remote audio tracks (mic plus screen-share audio, or several speakers) are mixed into one stream instead of interleaving into distorted audio. Cargo 990, Windows build
- feat(gallery): multi-attachment gallery messages (MSC4274) send and display; the room list shows "sent a gallery". Clicking a gallery item opens the media viewer, which steps through the whole gallery (prev/next buttons, "3 / 7" counter, PageUp/PageDown, Left/Right) across images, videos, audio and files. Qt6 build, user-verified Qt6
- refactor(viewer): the image and video lightboxes are one media viewer with image, video, audio and file pages; audio plays in the viewer, files show a Save card, and starting viewer playback stops inline timeline audio. Save dialogs share one handler in every shell (fixes non-ASCII file names on Windows). Qt6 + GTK4 build, ctest 3174/3174, user-verified Qt6
- fix(sdk): duplicate-content media uploads no longer wedge the send queue (workaround wrapping the SQLite media store's `replace_media_key`; upstream bug remains). Cargo 987, Qt6 build
- fix(viewer): galleries over 20 items can be browsed in the viewer (up to 200; the timeline grid still shows 20 plus "+N"), a loading or failed video no longer swallows the arrow keys, an undecodable audio clip shows "Unable to play audio", re-opening the viewer while full-screen leaves full-screen, a late video fetch can't cancel the current item's download, and suggested save names carry a proper extension. The save-dialog hook is shared by all shells. Qt6 + GTK4 build, ctest 3180/3181 (one known intermittent)
- fix(gallery): clicking a hidden (MSC4278) gallery's placeholder reveals it, and stale gallery click geometry is cleared on room switch. Qt6 build + ctest
- feat(i18n): Norwegian Bokmål translation (`nb.po`, Element Web terminology) and a Language picker entry. `msgfmt -c` clean, Qt6/GTK4 build + `i18n_catalogs_complete`
- feat(i18n): add a complete Ukrainian translation and expose Ukrainian in the language selector. Gettext format checks and catalog completeness checks pass; initial live UI review pass.
- fix(stickers): the sticker picker decodes stickers at its cell size (96 px × display scale) into its own cache entry instead of the timeline's 256 px one, and no longer goes through the pre-paint prefetch; shells share the downloaded bytes. Qt6 build + ctest 2372/2372, user-verified Qt6
- fix(stickers): opening the sticker picker with many animated stickers no longer decodes every frame of every visible one; the picker now loads stickers through the timeline's windowed decode and repaints as they land, and uncached stickers no longer get stuck blank behind the pre-paint prefetch guard. Qt6 build + ctest 2371/2371, user-verified Qt6
- fix(qt): mouse-wheel scrolling is full speed again on Wayland with Qt 6.12, which now reports a pixel delta for wheel notches that was being read as a touchpad. Qt6 build, user-verified Qt6 (mouse)
- fix(timeline): a reply quote of a message with a code block or inline code no longer draws past the quote card on Qt6; the single-line truncation now measures code in the monospace face. Qt6 build, user-verified Qt6
- fix(compose): mentions inserted in a reply are now sent as real mentions (link + `m.mentions`), so bridges such as WhatsApp detect them. Qt6 build, user-verified Qt6
- feat(timeline): polls (MSC3381) show in the timeline with live results; you can vote, end a poll you created (or any poll if you can redact) after a confirmation, and create one with `/poll`. Undisclosed polls hide counts until ended, the room list shows "started a poll", and polls are keyboard and screen-reader operable; sends the unstable event types, and thread-panel polls are read-only. Qt6 build + ctest 2369/2369 + cargo 818
- fix(maps): OpenStreetMap links sent with locations no longer break for senders whose locale uses a decimal comma (`mlat=51,5008`), and clicking such an old location card opens a corrected link. Qt6 build + ctest 2371/2371
- feat(timeline): live location shares (MSC3489, display only) show a card with the latest position on the map that moves as updates arrive, "Waiting for location…" until the first fix, and "Live location ended" on stop or timeout (also while the room stays open). Qt6 build + ctest 2338/2338 + cargo 805

## v0.9.2 — 2026-10-09

### Summary

- refactor(app): `ShellBase.cpp` is split into 15 per-subsystem files, its worker pool, account-lifecycle and media types and pure helpers moved to their own headers, and the shell tests share one `TestShellBase` double. No behavior change. Linux Qt6 + GTK4 build (unity on and off) + ctest 2334/2334, cargo 800, Windows and macOS builds user-verified
- feat(settings): new Settings › Network › Proxy picks the system proxy (default), no proxy, or a manual `http(s)://[user:pass@]host:port` proxy for all HTTP traffic, including matrix-sdk, link previews and call signalling (call audio/video can't use an HTTP proxy); takes effect after restart. macOS x86_64 Release build + ctest 2314/2314 + cargo 799, user-verified macOS against a local squid proxy
- feat(rooms): Jump to Date stops at the day of the room's newest content event (messages, edits, stickers, undecryptable messages) instead of today, and opens on that month. Qt6 build + ctest 2331/2331 + cargo 798, user-verified Qt6
- feat(rooms): upgraded rooms keep their history reachable. The top of a new room says "This room continues an older conversation" with a **View older messages** button (joins the old room if needed); the old room shows a "replaced" strip with a disabled composer and a **Go to / Join the new room** button, an "X upgraded this room" line in its timeline, and stays in the room list as "Replaced by a newer room" until its successor is joined. Old permalinks into an upgraded room open in place. Qt6 build + ctest 2330/2330 + cargo 794, user-verified Qt6
- feat(timeline): the mouse cursor turns into an I-beam over selectable message text (line boxes, so it doesn't flicker between characters) in all four shells. Qt6 build + ctest 2321/2321, user-verified Qt6
- feat(rooms): the room info panel shows the room's MSC4334 language by name (e.g. "English (United States)"), and screen readers get it as the language of the room's messages (Qt6, Windows, macOS; GTK4 has no per-object language to set). The badge row is a new wrapping `tk::BadgeFlow`, so Encrypted / history / language / bridged badges no longer overflow the 280 px panel. Qt6 build + ctest 2320/2320, macOS x86_64 Release build
- feat(settings): Settings › About refreshes the cache sizes every 5 s while the About tab is open. macOS x86_64 Release build, user-verified macOS
- feat(timeline): display-name and avatar changes by a joined member show as "X changed their avatar / display name" lines (your own always, others' with "Show room join/leave events"); the sender's existing messages, the sidebar strip and the room info panel update at once. Qt6 build + ctest 2312/2312 + cargo 791
- feat(slash): `/myroomavatar reset` restores your account avatar in the room, and `/myroomavatar` (URL, mxc:// or file picker) now confirms success or reports the failure. Qt6 build + ctest 2312/2312 + cargo 791
- fix(security): link previews bundled into a message by the sender only open if they are http(s) links, and Tesseract never hands any other kind of link (`file:`, `search-ms:`, …) or one starting with `-` to the system browser launcher. Qt6 build + ctest 2309/2309 + cargo 788
- fix(windows): the `matrix:` link handler (unpackaged and MSIX) passes `--` before the link, so a crafted link can't add command-line options such as `--logoutall`. Qt6 build + ctest 2309/2309 + cargo 788
- fix(export): exported HTML keeps no remote image addresses from messages and carries a Content-Security-Policy, so opening an export never loads remote images; export file names avoid Windows device names (CON, NUL, …). Qt6 build + ctest 2309/2309 + cargo 788
- fix(linux,macos): the single-instance lock and activation socket moved from `/tmp` to the per-user runtime directory; a still-running older build is detected through its old lock, and Flatpak instances share one lock. Qt6 build + ctest 2309/2309 + cargo 788
- fix(media): images and animations over a size budget (100 MP still, 268 MP for JPEG photos, 16 MP animated) are refused before decoding, so an oversized image can't exhaust memory. Qt6 build + ctest 2309/2309 + cargo 788
- fix(session): the session file's temporary copy is always created fresh with owner-only permissions. Qt6 build + ctest 2309/2309 + cargo 788
- fix(qt): hyperlinks in the status bar and rich text use the theme accent instead of the desktop platform theme's link colour, which differed between KDE and GNOME and could be unreadable on the dark theme. Qt6 build + ctest 2284/2284
- feat(avatars): animated avatars (GIF, animated WebP, APNG) now play everywhere an avatar is shown; Appearance › Timeline › "Animate avatars" (on by default) turns it off, and low power mode freezes them. Needs a server that serves animated thumbnails (Synapse does). Qt6 build + ctest 2284/2284 + cargo 779
- feat(strip): the sidebar user strip shows your own avatar in the active room (set with `/myroomavatar`), falling back to your account avatar; it follows room switches and changes made from other clients. Qt6 build + ctest 2284/2284
- feat(slash): `/myroomavatar <http(s) url>` fetches the image, center-crops it to a square of at most 512×512 and uploads it as your avatar in the room; animated GIF/WebP/APNG stay animated (re-encoded as animated WebP). Web URLs go through the same local-network guard as link previews. Qt6 build + ctest 2269/2269 + cargo 779
- build(macos): the vendored libwebp is gone; animated WebP decode uses the libwebp bundled with the Rust SDK (`libwebp-sys`) through a new `WebpAnimDecoder` wrapper. Qt6 build + ctest + cargo tests (decoder tested in Rust); macOS build not run
- refactor(shells): room selection, tab bar, sign-out, video thumbnails, attachment delivery and the pop-out composer popups moved from per-shell copies into shared code, as did the Qt6/GTK4 autostart and UnifiedPush logic. Push gateway URLs are validated the same on both Linux shells, and Qt6/GTK4 pop-outs now send typing notices. Qt6 build + ctest 2266/2266
- fix(macos): one-line elided text with a mention pill no longer measures wider than its max width, and the Keychain secret store keeps its in-memory sessions in step when a save or remove fails to persist. The F1 shortcuts test now expects F1 to be unbound on macOS. macOS x86_64 Release build + ctest 2254/2254
- feat(threads): bridged rooms show the threads button when the bridge advertises thread support in `com.beeper.room_features` (mautrix bridgev2, e.g. Discord guild channels); support is cached per room alongside the bridge status. macOS x86_64 Release build + ctest 2254/2254, cargo 771
- feat(timeline): consecutive membership events of different kinds (join, leave, invite, accept, …) form one group; collapsed, it shows one line per kind instead of a separate group each time the kind changes. Win32 Release build + ctest 2254/2255 (emoji backend probe failing)
- build: matrix-rust-sdk updated to 0.19.1 (fork pin `b18166c6`; ruma now from crates.io 0.17, Rust ≥ 1.96 needed). The SDK now provides our status writes, `m.call` mirroring, URL previews, call transport discovery, DM member filtering and presence updates. Qt6 build + ctest 2256/2256, cargo 769
- feat(timeline): Appearance › Timeline option (off by default) shows each sender's status emoji after their name in Classic and Bubbles; hovering it shows the status text. Statuses come from sync (MSC4262), so servers without the profiles extension show none. Profile-card status now reads through matrix-sdk's typed MSC4426 API, which ignores the stable `m.status` key and drops a status missing its text or emoji. Qt6 build + ctest 2255/2255, cargo 765
- fix(tk): a popup drawn over a native text field (e.g. the reaction emoji picker overlapping the composer) now gets the clicks, hover and scrolling in the overlap instead of the field. Qt masks the field, macOS declines `hitTest:`, GTK4 stacks an input shield above it. Qt6 build + ctest 2248/2248, user-verified Qt6
- fix(encryption): silent recovery setup no longer turns key backup back on for users who turned it off, in Tesseract or another client, including when turning it off failed partway. Qt6 build + ctest 2247/2247, cargo tests for the new check
- feat(encryption): signing out with an unsaved recovery key can also delete it from the computer, and the notice for existing accounts can turn the new backup off. Qt6 build + ctest 2246/2246
- build: `-DTESSERACT_ENABLE_SILENT_RECOVERY_SETUP=OFF` (default `ON`) restores the encryption setup dialog instead of silent recovery setup. Qt6 build + ctest 2240/2240
- feat(encryption): recovery is set up silently for accounts without one; the key is held in secure storage and a "Save your recovery key" strip (and a prompt before sign-out) asks the user to save it. Qt6 build + ctest 2238/2238, user-verified Qt6
- fix(encryption): recovery setup and unlock wait for matrix-sdk's login-time encryption setup, which otherwise created a second cross-signing identity. Qt6 build + ctest 2238/2238, user-verified Qt6
- fix(login): Enter in the homeserver field opens password login on password-only servers instead of always trying OAuth. Qt6 build + ctest 2238/2238, user-verified Qt6
- test: tests run with config, data and cache directories in a temporary folder, so they can't overwrite the developer's settings. ctest 2238/2238
- build(macos): the app icon is rendered with resvg (Homebrew `resvg` or `cargo install resvg`) instead of librsvg's dependency-heavy `rsvg-convert`, which remains a fallback; CI installs resvg. macOS x86_64 Release build, user-verified; CI unrun
- fix(cmake): macOS configure no longer fails with a dependency cycle on `cargo-build_tesseract_sdk_ffi`; the protoc-object strip step reads the archive path via `TARGET_PROPERTY` instead of `TARGET_FILE`. macOS x86_64 Release build, user-verified
- fix(roomlist): section-header collapse/expand indicator is a Lucide chevron (down = collapsed, up = expanded) instead of a ▸/▾ glyph that some fonts drew as emoji. Qt6 build + ctest 2200/2200, user-verified Qt6
- fix(emoji): emoji picker search also finds custom emotes from image packs (by shortcode or description), listed after the Unicode matches. Qt6 build + ctest 2200/2200, user-verified Qt6
- fix(qt): mention pills in reply quotes and message bodies render correctly. The quote line is cut to the card's width using each pill's real width instead of overflowing, pills keep their place after a double space, and a pill wrapped to the next line is no longer also drawn past the previous line's edge. Qt6 build + ctest 2199/2199, user-verified Qt6
- fix(timeline): selecting text in a list, heading or quote message highlights only the selected lines instead of the same span in every line, copies just the selection instead of the whole message, and double/triple-click picks the right word or line past the first item. Qt6 build + ctest 2196/2196, user-verified Qt6

## v0.9.1 — 2026-10-05

### Summary

- feat(timeline): the "New messages" divider stays for 10 s after you read past it instead of vanishing on the next sync; read receipts still go out at once, only `m.fully_read` is deferred. A "Jump to first unread" pill (Shift+PageUp in the timeline) shows while the divider is above the view, opening a focused timeline when it's older than what's loaded. macOS build + ctest 2187/2189, Qt6 build + ctest 2194/2194
- fix(timeline): the jump-to-end pill draws a Lucide arrow instead of a text ↓. macOS build
- feat(switcher): recently visited rooms (Ctrl+Tab switcher, Ctrl+K "Recent" strip) persist across restarts, per account, synced as `recent_rooms` in the `im.gnomos.tesseract` prefs. Clear all caches forgets them with the tab layout. Qt6 build + ctest 2184/2184, user-verified Qt6
- build: smaller build directories. Linux objects and executables compress their debug info (`-gz=zlib`, `--compress-debug-sections=zlib`), and Cargo incremental compilation of the Rust SDK crate is off unless `-DTESSERACT_CARGO_INCREMENTAL=ON`. Linux Debug build + ctest 2180/2180
- build: `windows-xwin-debug`/`-release` presets cross-compile the Win32 build from Linux (clang-cl + lld-link against an xwin-provided MSVC CRT/SDK; one-time `cmake/toolchains/xwin-setup.sh`). MSVC ABI rather than MinGW because LiveKit's prebuilt libwebrtc is MSVC-only. Linux cross build links `Tesseract.exe`
- feat(a11y): Keyboard Shortcuts overlay. Ctrl/⌘+/, F1 or the user menu (macOS: Help menu) lists every shortcut, grouped. Shortcuts now live in one registry (`views/shortcut_registry.h`) that the shells bind accelerators from and shared key handlers match against, so the list can't drift. Qt6 build + ctest 2180/2180
- feat(a11y): keyboard access across the toolkit. Popups that hold fields keep Tab inside them, and an open dialog keeps Tab from reaching what's behind it. Menu / Shift+F10 opens the focused item's context menu, PageUp/PageDown/Home/End scroll, and Tab-focused icon buttons show their name. Qt6 build + ctest 2159/2159
- feat(a11y): the date picker no longer closes on Tab; Tab cycles ‹, month, year, › and Today, and arrow keys move a day or week across months. Shift+PageUp/PageDown change the year and T jumps to today. Qt6 build + ctest 2159/2159
- feat(a11y): the timeline is a Tab stop. Up/Down move between messages, Left/Right step through a message's links, media, reactions and actions, Enter or the Menu key opens More, and Escape returns to the composer. Qt6 build + ctest 2159/2159
- feat(a11y): new keyboard routes: Ctrl/⌘+I opens room info, Ctrl+, opens Settings, the room-header title, user strip, space header and sidebar grip are Tab stops, and topic links cycle with Left/Right. Qt6 build + ctest 2159/2159
- feat(a11y): room-info rows, media-gallery thumbnails, image-pack editors, avatar change/remove, the room ID, call pin and screen-share tiles, quick-switcher recents and account-picker rows work from the keyboard; the video viewer takes Space/←/→ and the image viewer +/−/0/arrows. Qt6 build + ctest 2159/2159
- feat(a11y): accessibility framework: canvas popups and grids are reachable, an open dialog hides what's behind it, and `Host::announce()` speaks status (toasts, status line, send failures, call join/leave). The four bridges push name/state changes while a screen reader is attached. Qt6 build + ctest 2135/2135
- feat(a11y): the encryption, invite and forward dialogs work with a screen reader and the keyboard; their links, option cards and footer buttons are real buttons. Qt6 build + ctest 2135/2135
- feat(a11y): previously silent lists and painted views are exposed, from the room directory and space views to the date picker, pinned banner and room header. Qt6 build + ctest 2135/2135
- feat(a11y): messages read sender and body, then reply, edited, time, thread and reactions, and their links and media controls are actionable. Context menus take arrow keys, Enter and Escape. Qt6 build + ctest 2135/2135
- fix(a11y): password fields no longer expose the typed text, and per-message actions no longer share one identity in the bridges. Qt6 build + ctest 2135/2135
- fix(windows): JPEGs with an EXIF orientation other than 1 (e.g. phone portrait photos) now display rotated instead of as an empty box; the image is decoded before it is rotated, and a failed rotation falls back to the unrotated image. Compressed sends of such photos use the same decode-then-rotate order. Windows build; user-verified live (receive + compressed send)
- ci(screenshots): screenshot mode now also captures thread, room-info, emoji-picker and settings scenes, and the main view shows more (media, code, voice, file, mentions, calls, typing). One shared `ScreenshotDirector` drives all four shells; README gains a Feature tour. Qt6 build + ctest 2098/2098
- fix(timeline): Ctrl+C/⌘C copies a timeline selection reliably. It is now handled once in shared code (`RoomView`) instead of per-shell window handlers, covers the thread panel, and ignores selections that are hidden or under a modal overlay. Ctrl/⌘ shortcuts (copy, Ctrl+K, Ctrl+F) now also work on non-Latin keyboard layouts. Qt6 build + ctest 2086/2086
- feat(tray): Settings → General now controls what closing the window does (quit, hide to tray by default, or minimize) and adds an opt-in "start minimized to tray". A login item no longer silently hides the app, and a user-started launch always raises the running window. All platforms build; `ctest` unrun
- feat(emoji): skin tones in the emoji picker. Long-press, right-click or Shift+Enter opens a tone menu; the picked tone becomes the default for the picker and `:shortcode:` autocomplete, synced across devices. On Qt, Backspace deletes a toned emoji whole instead of just its tone. Qt6 build + ctest 2196/2196
- feat(emoji): Emoji 18.0; renamed flags keep their old `:flag_…:` shortcodes. Qt6 build + ctest 2066/2066
- feat(emoji): the picker and autocomplete hide emoji newer than the system emoji font can draw. Qt6 build + ctest 2066/2066
- fix(rooms): manual "not bridged" overrides are now saved to account data instead of being lost on restart. Qt6 build + ctest 2066/2066
- fix(windows): the vendored Noto Color Emoji is now a dependency of the resource compile, so replacing the font re-embeds it (Ninja kept a stale 2.051 in incremental builds, drawing Emoji 18.0 as tofu). User-verified on Win32
- fix(i18n): `i18n-extract` now writes repo-relative `#:` references instead of the developer's absolute checkout path, and `tesseract.pot` is regenerated (428 → 1189 msgids). The emoji picker's category names in `client/src/emoji.cpp` are now extracted too; 45 dead entries are dropped from `de.po`/`es.po`/`fr.po` and `pseudo.po` is regenerated. Qt6 build + ctest 2038/2038
- fix(tk): avatar initials skip punctuation and brackets and keep whole emoji; `@room` pills, the mention popup and the call banner's "+N" draw their glyph as-is. Qt6 build + ctest 2038/2038

## v0.9.0 — 2026-09-29

### Summary

- fix(i18n): translation review of `de.po`, `es.po` and `fr.po`. German no longer puts the English pronoun "their" into two membership events, and a nameless attachment no longer shows the macOS menu title "Ablage". Spanish "Knock" is no longer "Llamar" (which collided with "Call"). Terms are made consistent (ES "banear", "sticker", "Configuración"; DE "Nutzer", "Chateinstellungen"), with several literal-sounding phrasings reworded. `msgfmt -c` clean, `i18n_catalogs_complete` passes
- fix(security): verification follow-ups. A verification request from another user no longer switches to a background account or raises the window; only your own devices can do that. Pop-out windows' profiles now show the trust row and Verify button. Self-verification no longer names the last user you verified. The identity banner no longer shows a stale warning after a room switch while hidden, and it now also appears in rooms whose encryption state wasn't loaded yet. Retry on a failed message re-enables the room's queue even if that message can't be retried. Qt6 build + ctest 2038/2038, cargo 764/764; user-verified live on Qt6
- test: fixed two flaky C++ tests under `ctest -jN`. Untagged SessionStore tests wiped the shared keyring entries that `[keychain]`-locked tests were using; only `[keychain]` tests wipe now. The `dispatch_room_send_` test shell didn't drain its worker pools, so a still-running send hit the pure-virtual `post_to_ui_` during `~ShellBase`. ctest 2038/2038 on 8 consecutive `-j16` runs
- feat(i18n): German translation (`i18n/de.po`, Element Web terminology and informal "du"), selectable in Settings → Language. `msgfmt -c` clean, Windows build + ctest; pending native-speaker review
- feat(security): verify other users from their profile (a "Verify" button next to their trust state, "Withdraw verification" after a verified identity is reset); requests go in-room via the DM, and in-room requests from other users are now received. The trust row updates when the verification signature arrives. Windows build + ctest 2032/2032, cargo 763/763; user-verified live
- fix(timeline): Retry and ✕ on a failed message now work in the main window; they were only wired for pop-out windows. Windows build; user-verified live
- feat(security): MSC4153 "Exclude insecure devices" option (Settings → Privacy, off by default, applies after restart) shares room keys only with cross-signed devices and hides messages from unsigned ones. Encrypted rooms now show a banner when a member's identity is reset ("OK" / "Withdraw verification"), and messages blocked by an encryption check offer Retry. Windows release build + ctest 2032/2032, cargo 763/763; user-verified live
- fix(linux): the camera dropdown in Settings → Media was empty on PipeWire systems (Fedora): it listed only "System default" because each device's id was read off a temporary element's "device" property, and on PipeWire GStreamer hands back a `pipewiresrc` (same camera, better provider) which has no such property — every camera was silently dropped. The /dev/videoN path is now read from the device's own properties (`api.v4l2.path`, falling back to `device.path`), with the element read kept as a fallback, and a skipped device now logs the element type that defeated it instead of disappearing quietly. The `" (V4L2)"` suffix GstV4l2Device adds to the kernel's truncated card name is stripped from the dropdown labels. The duplicated GstDeviceMonitor enumeration moved to `ui/shared/tk/gst_device_listing.cpp` so the two Linux shells can't drift apart again. Qt6 build; user-verified live (Fedora, PipeWire)
- fix(profile): the timezone picker now writes both `m.tz` and `us.cloke.msc4175.tz`, so a stale `m.tz` left by another client (Element writes both) no longer hides the zone picked in Tesseract. Windows build; user-verified live. Qt6/GTK4/macOS build
- feat(security): SAS verification now shows the spec's `decimal` numbers first (MSC4405 deprecates emoji), with the emoji grid beneath when the other device offers it. A peer that offers only `decimal` no longer leaves the dialog stuck waiting. Windows release build + ctest 2031/2031, cargo 756/756; user-verified live against Element (emoji path; a decimal-only peer is covered by tests only). Qt6/GTK4/macOS build
- feat(previews): MSC4452 `m.preview_url` capability (and the unstable `io.element.msc4452.preview_url`); when the homeserver has link previews off, Settings → Privacy says so and Tesseract stops calling `/preview_url`, though direct fetches for sent messages still run. Windows build; user-verified. Qt6/GTK4/macOS build
- feat(accounts): pop-outs keep working for the account that opened them after switching accounts (sending, replies, reactions, moderation, settings, receipts, subscriptions all use that account), and each account can have its own pop-out of the same room. Logging out closes only that account's pop-outs. Media downloads still go through the active account. All platforms build; pending user test
- feat(tk): an object destroyed from inside one of its own `guarded()` callbacks is now logged (`tk::detail::report_destroyed_in_own_callback`, a breakpoint target), since the rest of that callback runs on freed memory. All platforms build; pending user test
- fix(settings): background settings jobs (devices, avatar, notifications, image packs, key export) now keep their account's client alive while they run, so logging out mid-job can't destroy it underneath them. All platforms build; pending user test
- fix(i18n): five room error messages (setting the topic, sending a reply or edit, retrying or cancelling a send) are now translated; they skipped `tk::tr`. All platforms build; pending user test
- fix(tk): background jobs in settings, room panes, history export and the update checkers no longer read their owner from the worker thread, which could touch a destroyed object; results come back through a new `tk::UiPoster` that checks liveness on the UI thread. All platforms build; pending user test
- fix(calls): in an encrypted call, two devices of the same account no longer overwrite each other's frame keys; keys are stored and applied per device. All platforms build; pending user test
- fix(compose): a message that fails before reaching the send queue (so no retry row appears) now shows "Message not sent" and its text is put back in the composer, or kept as the room's draft; failed arg-less slash commands report their error. All platforms build; pending user test
- fix(accounts): with two accounts in the same room, the inactive account's timeline, thread and typing events no longer reach the active account's view; pop-outs only receive events from the account that opened them, and switching accounts now unsubscribes the outgoing account's warm rooms and threads. All platforms build; pending user test
- fix(accounts): every session-token write now goes through one ordered background queue, so an older queued write can no longer overwrite a newer refresh token; logout discards pending writes before clearing credentials. All platforms build; pending user test
- fix(accounts): when the OS credential store rejects a session update, the older copy it still holds is removed so the newer on-disk fallback is used on the next launch. All platforms build; pending user test
- fix(accounts): startup cleanup no longer deletes account folders (and their encryption keys) when `accounts.json` is missing, empty or unreadable; a missing index is recovered from `accounts.json.bak` when one exists. All platforms build; pending user test
- fix(export): history export follows account switches; an export running on the outgoing account is cancelled, and a logged-out account's client can no longer be used after it is destroyed. All platforms build; pending user test
- fix(voice): an unusable waveform cache (missing or unwritable directory, corrupt file) no longer aborts the app; it falls back to an in-memory cache. All platforms build; pending user test
- fix(profile): the sidebar account strip no longer shows "Click to set status" when the server can't store a status (no MSC4133 profile fields); clicking that line then opens the account picker, and the strip keeps its height. Windows build; user-verified live. Qt6/GTK4/macOS build
- fix(accounts): on Qt6, the account picker's rows no longer stack above its top edge after adding an account; the shell now re-lays out the picker after updating its rows, like the other shells. Qt6 build; user-verified live
- feat(calls): participant tiles now fit the call view's shape: one row when it's wide, one column when it's tall, a balanced grid otherwise (new `call_tile_layout`). A pinned participant's strip moves below it when the view is taller than 16:9. Windows build + ctest (all pass); user-verified live. Qt6/GTK4/macOS build
- fix(tk): checkboxes, dropdown selections and the encryption "all set" disc draw the Lucide check instead of a ✓ glyph, matching the round checkboxes; the recovery-key "I've saved" box is now a real `tk::CheckButton` (keyboard + accessibility). Qt6 build + ctest; user-verified live. GTK4/Windows/macOS build
- feat(privacy): MSC4095 bundled link previews on sent messages (sends, replies, threads, edits), fetched through the homeserver (on by default); a second, opt-in setting fetches pages directly via a new SSRF-guarded client (`net_guard`, `scraper`-based parser) with homeserver fallback. Previews are generated on the read pool (`generate_url_previews` FFI) so they never block room switches. Windows build + ctest 2000/2000, cargo 747/747; user-verified live. Qt6/GTK4/macOS build
- feat(compose): the send button shows a spinner while a send is still being prepared or sent for more than 200 ms (new `tk::BusyButton`); it stays usable and later sends keep their order via the new per-room `SendPipeline`. Windows build + ctest 2000/2000; user-verified live. Qt6/GTK4/macOS build
- build(ci): Windows jobs install gettext, so NSIS/MSIX builds ship the translation catalogs (without `msgfmt` CMake silently packaged none). YAML-parsed only; unverified in CI
- fix(i18n): the whole UI now translates. Qt6/GTK4 shells used `QObject::tr`/unbound `gettext` (always English) and ~150 shared strings were unwrapped; added `tk::N_`, `tk::format_date`, `tk::format_size` and an `i18n_catalogs_complete` ctest. Qt6 build + ctest 2001/2001; unverified live. GTK4/Windows/macOS build
- fix(settings): the chosen language is saved again (the picker's callback was never wired). Qt6 build + ctest; unverified live
- feat(settings): "Restart now" relaunches Tesseract after a language change; the new process waits for the old one's single-instance lock (`--relaunch`). Qt6 build + ctest; unverified live. GTK4/Windows/macOS build
- feat(i18n): French translation (`i18n/fr.po`, Element Web terminology); pronoun language names translated. `msgfmt -c` clean
- fix(calls): a missing, busy or blocked camera is now detected and explained (in calls, the lobby and `/selfie`) instead of sending green video; turning video back on retries the camera. Qt6 build + ctest 1993/1993; user-verified live. Windows/macOS build
- fix(accounts): the account picker now lists every signed-in account (it kept the row count from its first open, so a later login was missing) and shows up to 8 rows, scrolling beyond that. Qt6 build + ctest 1987/1987; user-verified live. GTK4/Windows/macOS build
- feat(security): one dialog now handles all of encryption. Setup creates a recovery key in one click (passphrase is an optional link), the key can be saved to a file and can't be lost to a stray click, and new devices choose between another device, the recovery key, or resetting encryption. Emoji verification and incoming requests ("Was this you?") run inside the dialog; the old verification banner is now a reminder strip that reopens it and can be snoozed for 3 days. Verification handling moved from the four shells into `ShellBase` + `EncryptionFlowController`; "Use another device" is offered via matrix-sdk's `has_devices_to_verify_against` (new FFI), and the reminder follows recovery-state changes live via a new `on_recovery_state_changed` callback. While a fresh login's sync is held behind the dialog, an encryption-only sliding sync (new `start_encryption_sync`) now uploads this device's keys and carries verification traffic, so "Use another device" and requests from other devices work from the dialog without starting the room-list sync. A request arriving on a background account now switches to that account and raises the window (or is declined on it while the dialog is mid-setup). The reset-approval step names the account to approve as (the browser approves for whichever account it is signed in as), offers "Copy link" for a private window, and after 60 s hints that a different account may have been approved. Qt6 build + ctest 1985/1985, cargo 719/719; user-verified live on Qt6 (the code-review fixes that followed — stuck Confirming step, reset-cancel on a gated login, account switch mid-verification, declined outgoing requests, owner-only key file — , the background-account routing and the reset-approval hints are unverified live). GTK4/Windows/macOS shell code removed, builds
- fix(tk): a mention pill past the ellipsis in a reply quote card no longer draws outside the card. DirectWrite still reported rects for trimmed text; the card also now skips any pill that doesn't fit. Windows build; user-verified live. Qt6/GTK4/macOS share the guard, builds
- fix(threads): the thread root's latest-reply preview no longer drops to just "N replies". The room timeline now re-applies the thread list's preview to every root row it emits, since matrix-sdk-ui re-sends the root (e.g. on a thread read-receipt echo) with an unloaded latest reply. Windows build + cargo thread tests 37/37; user-verified live. Qt6/GTK4/macOS build
- fix(threads): opening a thread is now instant instead of waiting out the room-switch gate's timeout; resolved reply quotes now release the gate in every list, and reopening a thread re-requests its reply quotes. Windows build + ctest 179/179 (gate/thread/reply subset); user-verified live. Qt6/GTK4/macOS build
- fix(threads): the thread panel no longer opens empty; its message list never got the room-switch gate's timeout hook, so one unresolved dependency hid it for good. Windows build; user-verified live. Qt6/GTK4/macOS build
- fix(tk): flag-tag emoji (e.g. the Scottish flag) now render on Windows in the timeline, title bar and composer; each tag sequence is shaped as one glyph run and drawn as an inline object, since `IDWriteTextLayout` splits the tag characters into their own run. Windows build; user-verified live
- fix(tk): mention pills in the reply quote-card preview render again — macOS's elided single-line `CTLayout::selection_rects()` returned no rects once the layout swapped its CTFrame for a cached CTLine, so a pill's reserved box was never painted into; the quote card's plain-text fallback (no `formatted_body`) also now pill-ifies a literal @room, matching the main body. macOS build + ctest 79/79 (pill/mention/quote subset); user-verified live. Qt/GTK4/Windows build (Qt's separate rich-text path was checked and needs no equivalent fix)
- feat(rooms): right-clicking a member in the room info panel opens a menu with Show profile / Kick user… / Ban user…. Kick and Ban are greyed out unless you outrank that member (ruma's target-aware `user_can_kick_user`/`user_can_ban_user`, so room-v12 creators are handled), and confirm through `ConfirmDialog`, which gained an optional reason field. New `kick_user_async`/`ban_user_async` FFI report failures on the status line. Qt6 build + ctest 1957/1957, cargo 713/713; user-tested live. GTK4/Windows/macOS build
- feat(timeline): kick and ban lines show the reason when one was given (e.g. "Bob was removed by Alice. Reason: spam"), in the timeline and in history export. New `membership_reason` field on the FFI timeline event; export gains label slot 32. Qt6 build + ctest 1958/1958, cargo 715/715; unverified live
- feat(rooms): Room Settings has a new Moderation tab listing banned users, with the reason, who banned them, and an Unban button (disabled without permission to lift that ban). Shows "No banned users" when empty. New `get_banned_members` (syncs members first, 10 s cap) and `unban_user_async` FFI. The tab sits after Permissions, so Emojis & Stickers and Bridge shifted to indices 5/6. Qt6 build + ctest 1960/1960, cargo 715/715; user-tested live. Unbanning now drops the row right away: re-reading the store still listed the ban until sync caught up, and that fix is unverified live. GTK4/Windows/macOS build
- fix(rooms): invite errors in the invite dialog now wrap instead of running past the card edge. Qt6 build + invite tests 13/13; unverified live
- feat(tk): `tk::Button` supports a leading SVG icon next to its label (`set_leading_icon`); the room info panel's Invite / Export History / Leave Room buttons use Lucide icons. Qt6 build + ctest; user-verified live
- feat(rooms): the room info panel has an "Invite people" button (shown only with invite permission) that opens a new invite dialog: filter known users and check them, or type/paste one or more full mxids, which become pills once known or resolved on the server. Invites now report per-user results (`invite_user_async` takes a request id), so `/invite` failures also surface. Also fixes the multi-select checkbox tick sitting low in its circle (now a Lucide `check` icon, shared with the forward dialog). Qt6 build + ctest 1949/1949, cargo 713/713; user-verified live. GTK4/Windows/macOS build
- fix(tk): flag-tag emoji sequences (e.g. the Scottish flag) rendered as a bare black flag in-app despite showing correctly in the title bar — emoji-run segmentation didn't treat Unicode tag characters (U+E0000–U+E007F) as part of the preceding cluster. macOS build; user-verified live; Qt6/GTK4 share the segmentation fix, builds

## v0.8.25 — 2026-09-24

### Summary

- build(ci): releases are now two-stage. A tag push builds everything (the Windows job now also packs the Store MSIX) into a pre-release, and marking it released runs the new `publish-release.yml`, which publishes the docs site, the Flatpak repo (from the tested bundle) and the Store submission; winget is wired in but disabled until its first submission is live. Replaces `msix-store-publish.yml` and `winget-publish.yml`. YAML-parsed only; unverified in CI
- feat(calls): the Create Room dialog's split button now also offers "Create Call Room", and a newly created call room opens its pre-call lobby once sync delivers it. Windows build + ctest 1935/1935; user-verified live
- polish(mentions): a mention pill with no avatar (none set, or still loading) now shows an initials disc in its avatar slot instead of an empty gap; `@room` pills show "@". Disc uses the theme's avatar-initials colors, passed to composers via a new `tk::MentionColors`. Windows build + pill/mention ctest 63/63; user-verified live
- fix(timeline): in bubble layout, a message with a URL preview no longer stretches its bubble to full width; it now fits the wider of the text and the preview card. Windows build + ctest 1935/1935; unverified live
- feat(profile): your own profile (timezone, status, pronouns, bio, name, avatar) now updates live when edited on another device, instead of only after a restart. Enables the MSC4262 sliding-sync Profiles extension; Synapse needs `include_profile_updates_in_sync` turned on. Qt6 build + ctest 1936/1936, cargo 713/713; user-verified live
- feat(cli): portable command-line parser shared by all shells, adding `--help`, `--version`, `--profile`, `--hidden`, `--log-level`/`--verbose` and `--logoutall`; `--open-*` actions now work on every platform. See [docs/CLI.md](docs/CLI.md). Qt6 build + ctest 1936/1936, cargo 713/713; unverified live
- feat(rooms): room name changes now show as a system row in the timeline (e.g. "Alice changed the room name to Welcome Lounge"), matching how membership changes already render. `m.room.name` state events were previously discarded by the SDK's timeline conversion along with all other non-pinned `OtherState` events. Windows build + full ctest 1909/1909, cargo 712/712; user-verified live
- fix(login): cancelling a first-time login no longer crashes or leaves Sign In dead afterward. Windows build + full ctest 1909/1909, cargo 716/716; user-verified live
- feat(security): a fresh login now waits for the encryption-setup dialog to be resolved before starting sync, instead of racing the two. Windows build + full ctest 1909/1909, cargo 716/716; user-verified live
- feat(security): the sidebar avatar warns when the session is unverified, with a new "Verify this session…" menu item to reopen setup. Windows build; user-verified live
- fix(windows): text fields now support Ctrl+Left/Right word jumps, Ctrl+Backspace/Delete word deletion, line-aware Home/End and Ctrl+Home/End for document start/end, matching the other platforms. BetterText only knew single-character movement and whole-document Home/End; Ctrl+Backspace also no longer inserts a stray U+007F. Windows build; user-verified live
- fix(calls): a Floating call no longer hides the composer — it was counted as a modal, which force-hides the compose bar's native text control. The floating bubble is now kept above the compose bar instead (the hidden native control still takes OS pointer input on macOS/Qt6/GTK4), and a drag starts from its on-screen position so there's no dead zone after hitting an edge. Linux Qt6 build + full ctest 1906/1906; user-verified live
- fix(packaging): MSIX installs (Store and direct edition) no longer check GitHub for new releases, since the Store or App Installer handles their updates. The check and its Settings toggle turn off at runtime when the app runs packaged, so one Windows build serves NSIS and MSIX. Windows build; unverified live
- fix(net): requests now honor the OS-level system proxy (Windows/macOS settings), not just `HTTP_PROXY`/`HTTPS_PROXY` env vars — reqwest's `system-proxy` feature was never enabled. Windows build + cargo 716/716; unverified live (no proxy environment available to test against)
- feat(calls): joining a call now goes through a pre-call lobby (camera preview, mic/camera toggles, Join/Cancel) instead of connecting instantly. Windows build; user-verified live
- feat(spaces): the Create Room dialog's Create button is now a split button (new shared `tk::ComboButton` widget) offering "Create Room" / "Create Space", finally wiring `RoomCreateOptions::is_space` through to the UI — `build_create_room_request` had silently ignored the field even at the Rust layer. Windows build; user-verified live
- fix(windows): changing a `tk::TextField`/`TextArea` placeholder after construction never actually repainted — `BetterTextSetPlaceholder` marks the native control dirty but fires no Changed notification, so nothing re-captured the offscreen render target the canvas paints from. `set_placeholder()` now calls `refresh_image()` itself, matching `set_text()`. Windows build; user-verified live
- fix(spaces): a just-created space could open as a normal chat room with a stuck "Empty room" name, or block leaving it — the room didn't exist in the local room-list cache yet when the app navigated to it right after creation, so the is-a-space check silently missed and nothing ever retried it once sync caught up. `ShellBase::push_rooms_` now re-runs that check and re-pushes the space's own info on every sync update. Windows build; user-verified live
- fix(spaces): the "Leave Space" button inside Space Settings did nothing — `SpaceRootView`'s embedded `RoomSettingsView` instance never had its `on_leave_room` callback wired up. Windows build; user-verified live
- fix(spaces): the room list's "back" button (exiting drilled-into-space browsing) could swap the main pane to the space's own room instead of keeping the space root shown, when that space was still the active room. Extracted the shared, corrected logic into `ShellBase::space_back_command_()`, replacing four near-identical, independently-buggy per-shell copies. Windows build; user-verified live
- polish(rooms): Create Room's "Creating…" state now hides the whole form and shows a centered spinner, instead of an inline label that pushed the buttons down. Windows build; user-verified live
- polish(rooms): Create Room's status/error row now always reserves its height, so the Create/Cancel buttons no longer shift when an error appears. Windows build; user-verified live
- fix(spaces): a space's topic with no links in it didn't show at all in the space root view — `autolink_plain_to_spans` returns an empty span list (not a plain-text one) when there's no URL to link, and `TopicLinkLabel` had no fallback for that case. Windows build; user-verified live.
- fix(spaces): the space name/avatar above the room list now highlights on hover like other clickable rows, via a `SpaceNavWidget::dispatch_pointer_move` override. Windows build; user-verified live.
- fix(rooms): editing a room's topic now updates the room list live instead of needing a restart — `topic`/`topic_html` were missing from `room_list_fingerprint`. Cargo 711 (+2); Windows build; user-verified live.
- feat(spaces): space room management — drag rooms between a candidates list and the space's children grid in `SpaceRootView` to add/remove them (Enter/Delete keyboard equivalents too), gated on `m.space.child` send permission. New Rust/FFI/Client mutation API (`can_edit_space_children`, `add_room_to_space_async`, `remove_room_from_space_async`) reusing the existing `resolve_route_via`/`send_state_event_for_key`/`on_room_action_complete` machinery — no new callback. Top of the view redone as avatar+alias on the left, scrollable linkified topic on the right. First consumer of the in-app drag-and-drop framework. Linux (Qt6 + GTK4) build + full ctest 1906/1906, cargo 711 (+7); user-verified live. No automated coverage yet for the two new widgets themselves (`SpaceAddRoomList`/`SpaceChildRoomGrid`)
- feat(tk): add `tk::ScrollView`, a generic "wrap any widget to make it scrollable" container (`ScrollableBase` + a single owned child, natural-height probe via `measure()`); built for the space topic label, usable anywhere a one-off scrollable wrapper was previously hand-rolled. Linux (Qt6 + GTK4) build + full ctest 1906/1906
- fix(rooms): the room list didn't update when a room was added to or removed from a space — `m.space.child` is a state change on the *space's* room, not the child's, so nothing in `room_list_fingerprint` could ever notice it. The fingerprint now includes a synthesized `space_children_summary` of each room's valid (non-empty `via`) space-child state. Cargo 711 (+2)
- feat(tk): add an in-app (widget-to-widget) drag-and-drop framework — `Host::begin_drag`/`DragPayload`/`DragVisual`, claim-bubble drop-target discovery (`on_drag_enter`/`on_drag_over`/`on_drag_leave_target`/`on_drop`), a shared click-vs-drag threshold helper (`DragGestureTracker`), and a Host-owned floating drag visual painted above everything. Synthetic/in-process only — no OS drag-source APIs touched. Renamed the existing OS-file-drop hover API (`on_drag_hover`→`on_native_drag_hover`, etc.) so the two systems can't be confused. Framework only, no product call site yet; first consumer will be dragging rooms onto Spaces. Linux (Qt6 + GTK4) build + full ctest 1906/1906 (+8)
- feat(rooms): call rooms (MSC3417) get a dedicated "Call Rooms" room-list section (after Rooms, below Favorites/Unread/Inactive priority) plus full lifecycle wiring — auto-join on first switch into one, auto-float (not hang up) on navigating away, auto-restore on return, and leave-then-join when switching directly between two active calls; Docked/DockedExpanded mode controls now hide while away from the call's room. Linux (Qt6 + GTK4) build + full ctest, 1898/1898 (+15); unverified live this session
- feat(rooms): implement MSC3417 (call room type) — `creation_content.type` round-trips as `is_call_room` on `RoomInfo`/`RoomSummary`, and MSC3401 signaling now sends `m.intent: m.call` for such rooms instead of always `m.room`. SDK/client plumbing only, no UI yet; Windows build + full ctest, 1885/1886 (1 pre-existing unrelated failure), cargo 706 (+3).
- feat(packaging): add a winget manifest (`Tesseract.Matrix`, points at the NSIS installer) and a `winget-publish` CI workflow that submits version-bump PRs to `winget-pkgs` on each GitHub Release. Generated manifests land in the build tree rather than in-source, since `winget validate`/`wingetcreate` parse every file in a target directory and refuse one containing a subdirectory. `winget validate` passing against a real configured build tree; first upstream submission to `winget-pkgs` still pending.
- build(windows): `cmake --preset windows-*` now works from a plain terminal instead of requiring a Developer Command Prompt — `cmake/MsvcAutoVcvars.cmake` locates the MSVC install via `vswhere` and applies its `vcvarsall.bat x64` environment before `project()` runs.

## v0.8.24 — 2026-09-19

### Summary

- feat(messages): custom emoticons (MSC2545) now get BigEmoji sizing when they're the whole message, and render larger inline mid-sentence too (`FontRole::InlineCustomEmoji`); native inline emoji unchanged. Linux Qt6 build + full ctest 1883/1883 (+6); user-verified live
- fix(windows): the Windows build failed to configure because the CMake step that fetched Noto Color Emoji from `googlefonts/noto-emoji`'s `main` branch 404'd — upstream moved the file to a new path with no redirect. Vendored the font (and its SIL OFL 1.1 license) under `ui/windows/fonts/` instead of downloading it at configure time.
- fix(calls): screen share and camera video from the same participant could land on one tile, leaving the other showing only an avatar — `TrackSubscribed` classified a video track as screen or camera by checking whether the participant published a screen share *at all*, not which publication the subscribed track itself was. Only showed up when screen sharing was already active before the second participant joined. Cargo 704; unverified live
- fix(calls): the call banner is now a room state instead of a dismissible, 30 s incoming-call prompt: shown while the room has live call members and you aren't in it, with member avatars and a single Join button (`IncomingCallBanner` → `CallBanner`, `RoomInfo.call_members`). Linux Qt6 build + full ctest 1877/1877, cargo 704; unverified live
- fix(calls): cross-homeserver calls showed no media because we only joined our own homeserver's SFU. We now speak Element Call's `multi_sfu` mode (publish on our SFU, subscribe to every member's SFU), with per-member key delivery, MSC4140 delayed leave, and hardened key-event checks. Cargo 704 (+28); user-verified live against Element Web on matrix.org. Sticky-event (`matrix_2_0`) memberships not supported yet
- fix(rooms): the room-info panel's Media row (and avatar lightbox, topic links, member rows, Requests-to-join row) stopped responding to clicks after the scrollable-body split — hit-tests compared a body-relative x against world-x rects. Direct-painted rects are now stored body-relative and converted to world at paint time; regression test added. Linux Qt6 build + full ctest, 1876/1876 (+1); user-verified live
- fix(media): opening a few autoplay videos could push memory past 1 GB — each inline player held its whole clip plus decoder state even off-screen, paused players sat in the retired pool forever, and a stopped Qt/GTK/macOS player kept its copy of the clip. Videos now join the image mark-and-sweep GC (`TimelineVideoPlaylist::touch`/`retire_unseen`, marked by the GC's forced repaint on the main and pop-out windows): players unseen for 2 generations are retired and revive when scrolled back, retired ones are destroyed after 30 s idle, and Qt `stop()`, GTK `stop()` and macOS `play()` release the clip bytes. `VideoPlayer::memory_bytes()` added and video memory now counted in Settings' in-memory cache total. Windows media-engine copy of the clip is still held until the next `play()`. Linux Qt6 build + full ctest, 1875/1875 (+5); unverified live
- fix(media): Settings → About "In-memory cache" under-counted — `PixmapCache` froze each image's size at store time, missing the pre-scaled/GPU copies backends add later (and budgeting eviction against that stale figure), and the total ignored animation decode-session state (retained encoded bytes, compositing canvases), the full-res viewer cache, warmed voice clips, GIF-picker previews and the per-host/per-view pill caches. `PixmapCache` now sums live sizes and exposes `total_bytes_all_instances()`; `AnimDecodeSession::memory_bytes()` added on all four backends; hit/miss stats now include the compressed tier. Linux Qt6 build + full ctest, 1870/1870 (+4); unverified live
- feat(diagnostics): new Activity Monitor window (Settings → Advanced → Open Activity Monitor) listing every background job — Rust tasks/watchers/backfill/media gates, C++ worker pools and housekeeping timers — with state, last run, run count and errors, refreshed live while open. Job registries in Rust (`activity.rs`) and C++ (`ActivityRegistry`), new generic `AuxWindowBase` secondary window per shell. Linux Qt6 build + full ctest, 1866/1866, +4 Rust tests; unverified live.
- feat(media): uploaded images now have EXIF/GPS, XMP, IPTC and text metadata stripped losslessly (JPEG/PNG/WebP), in Original quality too and on animated WebP, file sends and avatar uploads — previously only Compressed mode dropped it, as a re-encode side effect. New `strip_meta.rs` on `img-parts` + `little_exif`; JPEG/WebP keep only the Orientation tag; PNG and GIF orientation/metadata not preserved (GIF unstripped). Linux Qt6 build + ctest 1856/1856, cargo strip_meta tests (+5); unverified live
- fix(compose): photos sent in Compressed mode arrived sideways because the JPEG re-encode dropped EXIF orientation without applying it. Each `encode_for_send` now bakes it in (Qt `setAutoTransform`, GTK `apply_embedded_orientation`, WIC flip-rotator, ImageIO transform); reported width/height now match the displayed orientation. Qt6 build + ctest; unverified live
- fix(emoji): shortcode popup missed common names like `:coffee:` and `:whiskey:` — `emoji_aliases.inc` was a ~60-entry hand-picked subset of gemoji. Now generated by `emoji_aliases.gen.py` from the full gemoji shortcode set (~900 aliases beyond CLDR names, sourced from the Rust `emojis` crate) plus `whiskey`/`whisky`/`bourbon` for 🥃. Linux (Qt6 + GTK4) build + emoji ctests (+1); unverified live
- feat(rooms): the user profile panel's avatar is now shown at 160px (up from 72px) and fetches the actual source image instead of the shared small thumbnail, so it no longer looks blurry. Reuses the image viewer's existing full-resolution fetch/cache (`ShellBase::ensure_viewer_fullres_`/`viewer_image_lookup_`) rather than a new avatar-specific pipeline. Windows build; user-verified live
- refactor(rooms): Room Settings → General now uses `tk::HBox`/`VBox` layout instead of one widget's hand-rolled position math, matching every other settings tab. The bridge-detection override moved out to its own new "Bridge" tab with an explanatory paragraph, shown only for rooms actually flagged as bridged. Windows build; user-verified live
- feat(rooms): the room-info panel's Bridged badge now shows the actual network name/avatar (e.g. "WhatsApp") when MSC2346 provides one, and all three badges use real Lucide icons instead of emoji. Room Settings gained a local override checkbox for rooms where the bridge auto-detection is wrong. Windows build; user-verified live
- fix(media): Settings → About could show an absurd in-memory cache size (tens of billions of GB) — `AnimImageCache` tracked frame bytes as a running total that could underflow if a resident frame's `memory_bytes()` grew after being cached (e.g. Qt memoizing extra pre-scaled copies of the same image). Now computed by summing live frame sizes on demand instead of an incremental total. Windows build + full ctest, 1823/1823; unverified live (no clean repro), user watching for recurrence
- feat(messages): hovering a linkified URL or a markdown-style `[text](url)` link in the timeline now shows a tooltip with the real target URL, reusing the existing generic `tk::Host` tooltip system. Skipped for autolinked plain URLs (display text already is the URL) and for `@mention`/`#room` pills. Linux (Qt6 + GTK4) build + full ctest, 1855/1855; user-verified live

## v0.8.23 — 2026-09-17

### Summary

- fix(ci): macOS release builds (package.yml, build-platform.yml, compile-check.yml) now install the `llvm-tools-preview` rustup component, so `rust-objcopy` can load its `libLLVM.dylib` dependency instead of dyld-aborting. Previously non-fatal but silent, leaving debug info embedded in shipped binaries.
- feat(theme): the "System" accent option now resolves to a real, live-updating OS accent color on Qt6, GTK4, and macOS too, not just Windows. Derivation shared via a new `tk::apply_system_accent()`; each shell only implements the platform-specific read (`ShellBase::os_accent_color_()`). Linux (Qt6 + GTK4) build + full ctest, 1855/1855 (+5); user-verified live on Qt6 (KDE Plasma)
- feat(rooms): the room info panel's member list now has a real, draggable scrollbar instead of mouse-wheel-only scrolling. Linux (Qt6 + GTK4) build + full ctest, 1850/1850; unverified live this session
- fix(compose): `/selfie` froze the app on Windows instead of showing the camera overlay, since the shared modal-hide gate didn't account for the camera/screen-picker overlays, triggering a relayout loop. Windows build + full ctest, 1824/1824; user-verified live
- feat(rooms): the room info panel's member list is now sorted by power level (admins/mods first, alphabetical within each tier) instead of matrix-sdk's arbitrary local-store order. `power_level` threaded through the FFI via `RoomMember::power_level()` (ruma's `RoomPowerLevels::for_user`, so room v12+ privileged creators sort correctly above ordinary admins). Linux (Qt6 + GTK4) build + full ctest, 1850/1850; cargo test 667/667; unverified live this session
- fix(rooms): the room info panel's member-list scroll speed was ~20x faster than every other scrollable view — `RoomInfoPanel::on_wheel` applied a stray `* 20.0f` multiplier on top of a wheel delta the platform host already scales to pixels. Now matches `tk::ScrollableBase`'s plain 1:1 delta. Linux (Qt6 + GTK4) build + full ctest, 1850/1850; unverified live this session
- fix(media): an animated sticker/GIF that scrolled off-screen and back could come back permanently blank — the pre-paint prefetch pass decoded it but always discarded the result (by design, deferring to the row's own lazy fetch), and could keep re-decoding and re-discarding it every pass without ever handing off. `run_media_prefetch_impl_()` now hands off to `ensure_media_image_()` directly instead of just releasing the shared guard. Linux (Qt6 + GTK4) build + full ctest, 1850/1850; user-verified live cross-platform
- fix(media): an animated sticker/GIF in the timeline could go permanently blank after the app window was hidden for more than ~30s and restored — `run_image_gc_()`'s animated-cache TTL sweep ran on a timer regardless of window visibility, unlike the animation tick, so a hidden window's unpainted entries silently expired. Now skipped while no window is visible anywhere in the app. Linux (Qt6 + GTK4) build + full ctest, 1850/1850; reported live cross-platform, not yet re-verified live
- fix(theme): on Windows, picking any accent theme other than Blue had no visible effect, since the OS-accent override applied unconditionally regardless of the chosen theme. Added a `System` accent option (now the default) so that override only applies when explicitly chosen. Linux (Qt6 + GTK4) build + full ctest, 1850/1850 (+3); Windows fix unverified live this session (no toolchain available). macOS unaffected
- feat(theme): three new accent-color themes (Forest, Sunset, Violet) alongside Blue, picked from a new "Accent color" combo in Settings → Appearance; each is WCAG AA contrast-checked. Linux (Qt6 + GTK4) build + full ctest, 1847/1847 (+13); unverified live this session
- polish(mentions): a pill's leading avatar now nearly fills its rounded left cap (1px inset from the pill's own edges) instead of floating inset inside the chip with visible padding around it. Shared `tk::render_pill_bitmap`/`measure_pill` (`ui/shared/tk/pill.cpp`), so every pill everywhere picks it up. Linux (Qt6 + GTK4) build + full ctest, 1834/1834; user-verified live on Qt6
- feat(mentions): typing `@room` in the composer and accepting it from the mention popup now shows the room's own avatar in the inserted pill too, matching received/timeline `@room` pills. Linux (Qt6 + GTK4) build + full ctest, 1834/1834; unverified live this session
- feat(mentions): `@room` mention pills now show the current room's own avatar, the same avatar the room header uses (cache-peeked, fetched on miss). Applies to both spellings of a self-mention (plain text, and the spec-invalid `<a href="https://matrix.to/#/@room">` link some senders emit) — a Room-kind pill that's an actual permalink to a *different* room still gets no avatar. Linux (Qt6 + GTK4) build + full ctest, 1834/1834; unverified live this session
- fix(mentions): a plain `m.text` `@room` message (no `formatted_body`, as some other Matrix clients send it — relying on MSC3952 `m.mentions.room` instead of HTML markup) rendered as literal text instead of a mention pill. The existing bare-text `@room` scanner, `split_room_mentions()`, was only ever invoked from inside the HTML-parsing path; it's now exposed and called from the plain-text fallback branches too, without ever parsing `m.body` as HTML. Linux (Qt6 + GTK4) build + full ctest, 1834/1834 (+3); unverified live this session
- feat(notifications): new global "Mentions & Keywords" controls in the Notifications settings tab — separate on/off for @-mentions, @room, and general messages, plus a master "Notify on keywords" switch and an editable keyword list (wrapping chip layout), all backed by matrix-sdk's push-rule API. Keyword add/remove applies optimistically instead of re-fetching the server list, which raced with a concurrent `/sync` response clobbering the just-added keyword. Linux (Qt6 + GTK4) build + full ctest, 1831/1831; cargo test, 667/667 (+3); user-verified live on Windows
- fix(mentions): a mention pill's mxid kept a literal `%3A` instead of `:` when a sender percent-encoded the whole matrix.to target, breaking avatar lookup and the mxid shown when the pill was clicked open. The URL→mxid helper only decoded a leading `%40`; it now delegates to the same `Client::parse_matrix_link` decode/validate already used for pill classification. macOS build + full ctest, 1831/1831 (+2) (1 pre-existing unrelated failure); user-verified live
- feat(media): active low power mode now freezes animated images/stickers/emoji at their current frame in the timeline and the emoji/sticker pickers, resuming playback only while the pointer hovers that specific item; a new `AnimImageCache::set_paused()` gate backs this. Image/video viewers are exempt and always play. Linux (Qt6 + GTK4) build + full ctest, 1829/1829 (+5); user-verified live
- feat(rooms): new "Browse" tab in Add Room — a searchable, paginated public-room directory (own homeserver or another via federation), with join-rule badges and a Join/Go action. Linux (Qt6) build + full ctest, 1824/1824 C++ + 664 Rust; user-verified live on Qt6. GTK4 blocked by a pre-existing, unrelated build break
- perf(media): animated WebP stickers loaded noticeably slower on macOS than other platforms; they now decode via a vendored libwebp `WebPAnimDecoder` instead of ImageIO. macOS: user-verified live (~30-40x faster on previously-slow stickers); Windows/Qt6/GTK4 unaffected (not on this code path)
- perf(media): long animated stickers/GIFs/WebP (>40 frames) now decode a bounded rolling window instead of the whole animation up front, via a new per-platform `tk::AnimDecodeSession`. Windows build + full ctest, 1824/1824 (+9); user-verified live
- perf(media): new sticker/GIF loads skip the windowed decode session while Low Power Mode is active, falling back to a single whole-animation decode instead of ongoing per-frame top-ups. Windows build + full ctest, 1824/1824; unverified live this session
- perf(pickers): the sticker/emoji picker's pre-paint prefetch now scopes to `GridView`'s viewport instead of warming every item in the active tab/search results. Windows build + full ctest, 1824/1824; user-verified live
- fix(media): closed several races that could redundantly re-decode the same sticker concurrently, or let an unwindowed prefetch decode win the store race for an on-screen animation. Windows build + full ctest, 1824/1824; user-verified live
- fix(mentions): a timeline pill sharing a line with text could inflate that line's height on Windows — the D2D backend's `ascent()` reports full line height rather than true ascent, so the pill's baseline/descent split collapsed to zero. Now uses the existing `real_line_metrics()` helper instead of `role_line_metrics()`. Windows build + full ctest, 1814/1814; Qt6/GTK4/macOS unaffected (D2D-only)
- refactor(media): image caches now key on a typed `tk::CacheKey` instead of hand-prefixed strings, closing a real key-collision risk; existing on-disk cache files stay valid. Windows build + full ctest, 1814/1814
- perf(media): animated GIFs/WebP/stickers now downscale per-frame while decoding and stream frame 0 immediately instead of decoding the whole animation before showing anything; the shared decode/IO pool sizes from `hardware_concurrency()` instead of a fixed 2 threads. Windows build + full ctest, 1814/1814 (+5) (1 pre-existing unrelated failure); user-verified live on Qt6/GTK4/macOS
- feat(pickers): the emoji/sticker picker's category tabs are now keyboard-focusable (Left/Right to move, Enter/Space to commit), with full `TabList`/`Tab` accessibility. macOS build + full ctest, 1805/1805 (+3) (1 pre-existing unrelated failure); user-verified live
- fix(pickers): pressing Tab inside the emoji/sticker picker or the read-receipt popup escaped to the app's wider focus order and closed it, since those popups live outside `RoomView`'s own tree. `RoomView::paint()` now scopes Tab traversal to whichever picker/popup is open. macOS build + full ctest, 1805/1805 (+3) (1 pre-existing unrelated failure); user-verified live
- fix(profile): the user-profile card's extended rows (Pronouns/Timezone/Bio/etc.) misaligned label/value baselines and never wrapped, truncating long values. Now baseline-aligned and wrapped (capped at 4 lines), sized from the real measured height. Linux (Qt6 + GTK4) build + full ctest, 1802/1802; user-verified live
- fix(media): the image viewer opened a profile picture at the wrong size then jumped huge once the full-res avatar decoded, since zoom was never recomputed after the fit target changed; also fixed a `std::clamp` violation where a small thumbnail's zoom ceiling could be exceeded on a large screen. Viewer now re-fits on resolution change and opens at ~75% of viewport. Linux build + full ctest, 1802/1802 (+5); user-verified live on Qt6
- feat(mentions): timeline and composer mention pills now share one renderer instead of two separate drawing paths, so they match in shape, color, and leading avatar. macOS build + full ctest, 1795/1795 (1 pre-existing unrelated failure)
- fix(mentions): composer pills dropped the redundant `@` from their label and no longer vary in height per mention, since they now read the compose box's stable body font instead of the text-insertion point's (which drifted). macOS build + full ctest, 1795/1795 (1 pre-existing unrelated failure)
- fix(mentions): timeline pills on a wrapped message row rendered visibly stretched, since sizing read the whole layout's height instead of one line's ascent. Now uses stable, line-count-independent font metrics. macOS build + full ctest, 1796/1796 (+1) (1 pre-existing unrelated failure); Qt6/GTK4/Windows unaffected
- fix(mentions): a timeline pill was only clickable across roughly its left half on macOS, since `link_at()` used a caret-snapping API unsuited to one wide placeholder character. Now hit-tests via geometric x-offset containment. macOS build + full ctest, 1797/1797 (+1) (1 pre-existing unrelated failure); Qt6/GTK4/Windows not verified for the same issue
- fix(mentions): timeline pills rendered pixelated and taller than surrounding text on macOS — the canvas read an unscaled CTM for its own resolution, and layout fed CoreText a degenerate ascent/descent split. Both now use explicit real values (`backingScaleFactor`, `real_line_metrics()`). macOS build + full ctest, 1796/1797 (1 pre-existing unrelated failure); user-verified live
- fix(mentions): reply-quote previews never rendered mention pills, since the quote card bypassed `prepare_spans()`'s image-placeholder step; also fixed `QtRichTextLayout::line_count()` counting paragraphs instead of wrapped lines. Linux build + full ctest, 1797/1797; user-verified live (Qt6)
- fix(mentions): on Qt6 HiDPI displays a pill's background/text rendered at the wrong scale (avatar was fine), since the backing `QImage`'s devicePixelRatio was set after `QPainter::begin()` had already snapshotted it. Now set first. Linux build + full ctest, 1797/1797; user-verified live (Qt6 HiDPI)
- fix(gtk4): on HiDPI displays every native text field/area (pills included) rendered at a quarter size, anchored top-left, since a device-scale tag on the capture surface leaked into the generic image-blit path and compounded with its own resize. Reset to 1:1 after capture. Linux build + full ctest, 1797/1797; user-verified live (GTK4 HiDPI)
- feat(rooms): Room Settings' Permissions tab warns when a staged change would leave no other member able to edit permissions. Windows build + full ctest, 1791/1791 (+3) C++ / 667 Rust; unverified live
- feat(rooms): Room Settings gains a Leave button in its footer. Windows build + full ctest, 1788/1788 (+4); user-verified live
- fix(pins): the pinned-messages banner kept showing a pinned message's original text after it was edited, since edits weren't a notable-update trigger. Now resolves the latest edit and re-triggers via `EventCache`'s update stream. 664 (+6) Rust / 1781 C++ tests; user-verified live
- fix(previews): URL preview cards stretched their image to a fixed 56x56 square regardless of aspect ratio, since the event's already-parsed `image_w`/`image_h` went unused. Legacy previews now contain-fit within that slot; MSC4095 sender-bundled previews get a new image-on-top layout (320x200, aspect-fitted) with content-dependent card height. Linux (Qt6 + GTK4) build + full ctest, 1781/1781; user-verified live on Qt6

## v0.8.22 — 2026-09-11

### Summary

- fix(emoji): Qt6 emoji-picker glyphs still rendered pinned toward the top of their cell (overflowing above it once enlarged) after `c8df8047`'s `build_glyph()` fix — that path still measured via `QFontMetricsF(requested_font)`, but the requested font (the UI's own face) has no emoji glyphs, so Qt silently substitutes a fallback colour-emoji font whose line metrics have no relation to the requested font's. `build_rich_text`'s single-glyph path now measures the real rendered ink (`QFontMetricsF::tightBoundingRect`) via a new `QtGlyphLayout` and draws baseline-relative to it, so centering follows what's actually drawn regardless of which font supplied the glyph. Linux (Qt6 + GTK4) build + full ctest, 1781/1781; user-verified live on Qt6
- fix(ui): emoji and sticker picker grids left a dead strip of empty space on the right when the row's column count didn't divide the available width evenly, since `GridView` laid out cells at a fixed nominal size instead of using the leftover space — `GridView::col_w()` now stretches cell width evenly across the row's columns so the last one's right edge lands flush. Windows build + full ctest, 1784/1784
- fix(emoji): emoji-picker cells were still off-center on Qt6 after `21ab3b71`, and every platform drew each glyph with several px of unexplained blank margin — both traced to `build_text`'s emoji-run segmentation silently substituting `FontRole::InlineEmoji` for the picker cell's own (much larger) `FontRole::EmojiPickerCell` size, which also desynced Qt6's single-line nominal metrics from what was actually drawn. Added `CanvasFactory::build_glyph()` for whole-cell glyphs (EmojiPicker, StatusEditor's chosen-status-emoji) to render and measure at their real role size instead, and bumped `EmojiPickerCell` from base+5 to base+9 so glyphs fill their cell. Windows build + full ctest, 1784/1784
- refactor(shell): LoginView and SettingsView are now built on first need and torn down once no longer needed, instead of living for the whole session — both are rarely used per session. Also fixes a crash this uncovered: `SettingsController` outlives Settings being closed, but `SettingsView` wired its callbacks with unguarded `this` captures, so a still-in-flight fetch could complete into freed memory; its destructor now unwires them. Windows build + full ctest, 1783/1783; user-verified live
- fix(emoji): emoji-picker grid cells rendered glyphs top-left instead of centered, on Windows and Qt6 — `2d2511c8` routed every emoji glyph through `build_rich_text`'s generic path, which doesn't honor `TextStyle::halign`/`valign` on any backend. Cells now center by hand from the layout's own measure(), matching the pattern already used elsewhere in the same file and in `UserInfo.cpp`. Windows build; user-verified live on Windows and Qt6
- feat(login): friendlier sign-in screen for newcomers — placeholder-only homeserver default with a tooltip explaining the term, plain ✓/✗ validity feedback instead of the raw resolved URL, and specific failure reasons instead of one generic message. Windows build + full ctest, 1784/1784 C++ + 657 Rust; user-verified live
- fix(tray): the Qt6 and macOS tray menus lost their "Show App" entry once account-switch rebuilds started actually running — `rebuild_menu()` replaced the whole context menu without re-adding it. Both now re-add it ahead of the account items. Unverified live
- fix(macos): animated stickers showed swapped R/B channels in the Room List preview and sticker-picker pack tabs (small draw sizes only) — decoding now goes through `CGImageSourceCreateThumbnailAtIndex` instead of `CGImageSourceCreateImageAtIndex`, which avoids a channel swap in `CGContextDrawImage`'s minification. macOS build + full ctest, 1780/1781 (1 pre-existing unrelated failure); user-verified live
- feat(message_list): render MSC4095 bundled URL previews (`com.beeper.linkpreviews` / `m.url_previews`) — sender-bundled link-preview cards, encrypted thumbnails included, shown without a homeserver `/preview_url` call; multiple stack, an empty array opts out, and the homeserver fetch stays the fallback when no bundled field is present. Receiving side only. Linux (Qt6 + GTK4) build + full ctest, 1781/1781 (+1) C++ + 658 (+6) Rust; user-verified on Qt6 (previews from mautrix bridges)
- feat(rooms): the room-list / conversation separator is now a drag handle — resize between an icon-only minimum and a cap of half the window or the widest on-screen room row (measuring every room froze startup on large accounts). Icon-only mode hides the search field, buttons and section headers and collapses the account strip to its avatar, with a hover flyout showing each room's full row; a grip on the separator toggles it, and width + collapsed state persist to `app_settings.json`. Linux (Qt6 + GTK4) build + full ctest, 1780/1780 (+14), user-verified on Qt6
- fix(message_list): switching message layout style (Classic/Bubbles/IRC) shifted the timeline's scroll position, since row heights differ between styles but `on_display_prefs_changed()` only invalidated cached layouts without compensating `scroll_y_`. Now routed through the existing `preserve_top_through` row-anchoring mechanism already used for history prepends and async row-growth. Windows build + user-verified live
- fix(media): scrolling the room list could leave avatars stuck on initials for a long time even though the bytes were already on disk — the pre-paint disk-cache prefetch posted its disk-read+decode tasks onto the same 2-thread, strict-FIFO pool shared with the real network media-fetch pipeline and other background work, so a burst of prefetch tasks could queue behind a slow fetch indefinitely. Prefetch now runs on its own dedicated worker pool; `PixmapCache`/`AnimImageCache` also gained internal locking (mirroring the existing `CompressedImageCache` pattern) instead of relying on a UI-thread-only convention. Windows build
- test(rooms,message_list): fixed 4 pre-existing test failures unrelated to any change this session — the room-list context-menu tests still expected the pre-"Mark as read" 4-item menu (now 6, with the new item and its separator); the table copy-selection test's drag loop broke out of its "walk into the next row" step immediately (its own word-select anchor already made `has_selection()` true) and used a fixed small x that only ever selected 1 of 5 characters into "omega". Windows build + full ctest, 1770/1770
- fix(emoji): emoji-only messages rendered at normal size instead of 2x ("BigEmoji") on Windows — `canvas_d2d.cpp`'s per-run emoji sizing always derived from `FontRole::InlineEmoji`, ignoring the `BigEmoji` role the body was styled with, so it stomped the layout's correctly-sized text format back down for every glyph. Fixed to match the Qt6/GTK4 role-aware pattern; applied the same missing guard to macOS's `canvas_cg.cpp`. Windows build + full ctest, 1770/1770 + user-verified live
- fix(tray): the tray context menu never listed accounts to switch between — `rebuild_tray_()` only ran from each shell's constructor/destructor, before the tray icon exists (it's created lazily after login), and the item list was built per open *window* rather than per account, so a single-window multi-account session only ever saw "Show App"/"Quit". Tray rebuilds now also fire right after the tray icon is created and on every account switch/logout, and the menu lists every logged-in account (raising its popout window, or switching it into the current window, on click). Windows build + user-verified live
- feat(rooms): the room list's right-click menu gains a "Mark as read" item, disabled once the room has no unread/notification count. Reuses the existing `mark_room_as_read` FFI call already used on room open. Windows build + user-verified live
- fix(windows): the main window (and pop-out room windows) could show the native Win32 caption alongside the custom-drawn titlebar — caption hiding relies on `WM_NCCALCSIZE` firing before first paint, but the no-saved-geometry fallback size could exactly match the size already passed to `CreateWindowExW`, and `SetWindowPos` with an unchanged size/position never re-fires it (most visible over RDP's 96 DPI default). Both windows now force one `SWP_FRAMECHANGED` call before showing. Windows build + user-verified live
- fix(gtk4): all pointer input (clicks, scroll, hover) was dead across the entire GTK4 UI except the native text fields, broken since the a11y bridge landed — the `TkAccessNode` AT-SPI marker is a full-bleed `GtkOverlay` child, and with `can-target` at its GtkWidget default of TRUE `gtk_widget_pick()` returned it for every point, so the sibling `GtkDrawingArea` beneath it never saw an event. Marker nodes are now created `can-target=FALSE`. GTK4 build + user-verified live; no shared/Qt6 changes, test count unchanged (1766)
- refactor(tk): `CanvasFactory` now has one text-layout virtual, `build_rich_text` — `build_text` is a non-virtual shim wrapping the string in a single `TextSpan`, and each backend short-circuits a lone unformatted span to its cheap single-line path, so plain labels are unchanged while emoji sizing becomes uniform across all four platforms instead of Linux-only. Emoji segmentation also moved from `views/html_spans` to `tk/emoji_segmentation`, dropping a `tk/`→`views/` include. All four platforms build; Linux full ctest, 1766/1766 (+1) C++ + 652 Rust; user-verified on Qt6 + GTK4
- fix(accounts): the account-switcher popup clipped its last row and drew a square border. The four shells now size it from `AccountPicker::measure()` instead of a row height hardcoded before the MSC4426 sidebar grew, and it paints its own rounded card on a chrome-free host window. Linux build + full ctest, 1765/1765; Windows/macOS parts unverified on-device
- fix(qt6): an ellipsized label containing emoji (room name, dialog title, sender name) wrapped to two lines instead of truncating, since the emoji-sizing change routes such labels through `build_rich_text`, which didn't force a single line on Qt6. It now sets `NoWrap` with emoji-aware truncation; both Linux backends also clamp any `!wrap` layout to one line's height so a larger emoji can't shift a row. Linux build + full ctest, 1765/1765 (+2); Windows/macOS unaffected
- feat(profile): the sidebar account strip now shows your MSC4426 status as a third line, or a greyed "Click to set status" placeholder that opens Settings › Account; the strip grew 48→64 px. Linux (Qt6 + GTK4) build + full ctest, 1763/1763 (+6)
- fix(profile): the Timezone picker's zone list now comes from IANA `zone.tab` (418 zones, was `zone1970.tab`'s 312), so a zone set by another client (e.g. Europe/Oslo) is selectable instead of missing. Linux (Qt6 + GTK4) build + full ctest, 1757/1757
- fix(qt6): single-line text fields now show a blinking caret — `QtNativeTextField` canvas-owns it like the compose-bar text area already did, since Qt's own caret never painted under `WA_DontShowOnScreen`. Qt6 build + full ctest, 1757/1757
- fix(pickers): the emoji/sticker picker's shortcode tooltip no longer lingers after a pick dismisses the picker without the pointer moving. Linux (Qt6 + GTK4) build + full ctest, 1757/1757
- feat(profile): MSC4426 user status — a self-set emoji + short text status (Settings › Account, shown on the profile card) plus an automatic "In a call" indicator (`m.call`) while in a MatrixRTC call; profile-field read/write migrated off hand-rolled reqwest onto matrix-sdk's typed API. Linux (Qt6 + GTK4) build + full ctest, 1757/1757 (+4) C++ + 652 (+11) Rust; SDK migration and `m.call` need live verification
- refactor(rooms): MSC3030 focused-timeline completion-side restore (historical-mode gate, scroll-to-focus-event, return-to-live scroll-to-bottom) moved from `ShellBase` onto `RoomPane::on_timeline_reset`, keyed by the pane's own room id — a pop-out that jumps to a date/permalink now gets the same restore-on-reset behavior the main window always had, instead of only beginning the focused subscription and never re-arming the gate. Linux (Qt6 + GTK4) build + full ctest, 1753/1753 (+3)
- fix(media): pop-out windows now load thumbnails for old (backward-paginated) messages. `fetch_media_pipeline_`'s delivery gate only ever recognized the main window's current room or an open gallery as "live", silently dropping any media fetch for a pop-out showing a different room — already-cached thumbnails still rendered, which is why only scrolling into never-before-fetched history exposed it. Linux (Qt6 + GTK4) build + full ctest, 1750/1750 (+2); user-verified live
- refactor(rooms): MSC3030 focused-timeline/date-jump initiation moved from `ShellBase` onto `RoomPane`; also removed redundant `on_date_jump` rewiring in all four platform shells that silently overrode `RoomPane`'s own wiring for the main window. Linux (Qt6 + GTK4) build + full ctest, 1748/1748; user-verified live
- refactor(rooms): compose-draft save/restore moved from `ShellBase` onto `RoomPane` — the "apply" half previously existed nowhere on `ShellBase` itself, only duplicated across all four platform shells' room-switch handlers. Linux (Qt6 + GTK4) build + full ctest, 1748/1748; user-verified live
- refactor(rooms): pinned-events-banner refresh unified onto `RoomPane`, replacing `ShellBase`'s own copy and `RoomPane`'s separate one for pop-outs with a single implementation that now consistently dispatches the pin/redact permission check off the UI thread. Linux (Qt6 + GTK4) build + full ctest, 1748/1748; user-verified live
- refactor(rooms): reply-quote resolution moved from `ShellBase` onto `RoomPane`; `build_rows_` now resolves a reply-quote against the row's actual room instead of always assuming the current one, fixing a latent bug where a pinned-open gallery or a pop-out on a different room never resolved its reply previews. Linux (Qt6 + GTK4) build + full ctest, 1748/1748; user-verified live
- ci(flatpak): bump the Flatpak `org.kde.Platform`/`org.kde.Sdk` runtime from 6.9 (EOL on Flathub) to 6.11, and drop the `org.freedesktop.Sdk.Extension.golang` install plus the `golang`/`perl` apt packages from the flatpak/build-platform/package/update-screenshots CI workflows — unused since aws-lc-sys's cc builder stopped needing Go or Perl. CI-only change, unverified until it runs
- feat(compose): Ctrl+V now also attaches files copied in a file manager, not just clipboard images — reuses the drop-dispatch pipeline a real drag-and-drop already goes through. Linux (Qt6 + GTK4) build + full ctest, 1748/1748 C++ + 638 Rust; user-verified live on Qt6

## v0.8.21 — 2026-09-07

### Summary

- fix(ui): the recovery-key dialog's key field now grabs keyboard focus as soon as its "Enter your recovery key" step opens, instead of requiring a click first. Windows build-verified
- fix(ui): the account picker's in-place row update (same account count as last time it was shown) refreshed each row's name/avatar but left its click handler bound to whichever account previously occupied that row — logging out of one account and into a different one, with the total count unchanged, left the switcher unresponsive for the new account. Windows build-verified
- fix(ui): the active-account row in the account picker now gets the same selected-row treatment `RoomListView` gives the active room (tinted background + left accent bar) instead of a small accent dot, which read too similarly to the new per-account unread-notification dot on the avatar corner. Windows build-verified
- feat(ui): the sidebar avatar and each row of the account picker now carry a small unread-notification dot — the sidebar one flags that *some other* signed-in account has unread messages, each picker row flags *that* account specifically. Reuses `per_account_rooms_` and `RoomListView`'s presence-dot visual pattern. macOS build + full ctest, 1748/1748 (2 pre-existing unrelated failures reproduced against baseline)
- build(ci): new manually-triggered `Compile Check` workflow builds Tesseract on Windows, macOS (arm64), and Linux (Qt6) with the release presets, compile only — no packaging, no artifact upload. Meant as a fast, cheap sanity check to run before `package.yml`'s real publish pipeline
- feat(spaces): the space summary view gains a "Leave Space" button. It reuses the existing generic leave-room confirm/command chain, now tagged so a successful leave also steps back out to the parent space (or room list root) instead of stranding the UI on the now-gone space's summary — mirrors the room list's own back-button navigation. Linux (Qt6 + GTK4) build + full ctest, 1748/1748
- fix(spaces): a room left while it was a child of a Space no longer vanishes from that space's "available to join" list. `space_children()`'s membership filter checked only that the room was known to the local store, not that it was still joined, so a left room's own state kept it wrongly counted as joined and hidden from both halves of the joined/unjoined split. Rust build clean; no C++ changes needed
- fix(macos): switching the theme setting to "System" right after an explicit Light/Dark choice now restyles the whole app immediately instead of only the titlebar (contents stayed on the old theme until restart). `os_color_scheme_()` read `NSApp.effectiveAppearance` while it was still pinned to the prior explicit choice; it's now cleared first so the read reflects the live OS appearance. macOS build-verified, user-verified live
- fix(media): the pre-paint prefetch shared its in-flight guard with the real network-fetch path, so on a cold disk cache the prefetch's disk-only check could block the very next paint's lazy fetch from ever starting a download — room-list avatars (and other media) stayed stuck until clicked. Prefetch now single-flights against its own guard set and only reads, never inserts into, the real fetch path's. Full ctest, 1748/1748 (+2); user-verified live on Linux
- fix(media): the pre-paint prefetch (see below) never deduped its dispatched keys against the real fetch pipeline's in-flight guard, so a key that couldn't resolve within one frame got redispatched on every subsequent paint, flooding the shared decode pool and starving real fetches — visible on macOS as the pending-fetch count climbing while nothing rendered. Now guarded the same way `ensure_media_image_`/`ensure_room_avatar_` already are. User-verified live on macOS
- feat(media): images, stickers, reactions, and avatars already on disk now decode before each paint instead of on first draw, bounded by a 2ms deadline so a slow decode can't stall a frame. Linux (Qt6 + GTK4) build + full ctest, 1748/1748 (+19); user-verified live on Linux and macOS
- fix(ui): the hover action pill now sits flush above the row for every message layout and row shape, instead of a different bottom/centred/top-band anchor per case, and is now opaque so a read-receipt cluster it overflows onto can't show through it. Full ctest, 1746/1746 (+5, -1); user-verified live
- fix(bubbles): own-message hover pill, read receipts, and pending indicator no longer spill past the panel edge when a long message hugs full width in a narrow panel (e.g. the thread side panel). Full ctest, 1722/1722 (+1)
- fix(threads): opening a thread now backfills automatically until its message panel is filled, instead of waiting for the user to scroll up first. `subscribe_thread`'s initial batch is a fixed size with no notion of viewport height; `ThreadView`'s message list now opts out of the empty-only autofill restriction the main room timeline uses, matching `ThreadListView`. Linux (Qt6 + GTK4) build + full ctest, 1743/1743 C++ + 638 Rust (+5 C++)
- fix(media-preview): a per-room media-preview override no longer reverts to "Use global default" after restarting the app. The write always reached the server, but sliding sync only delivers a room's account data once its timeline subscription round-trips, so the read right after a fresh room switch raced ahead of it; the write is now blocking (surfaces a real error instead of failing silently) and the read is verified directly against the server in the background, correcting a stale value once the round trip lands. Linux (Qt6 + GTK4) build + full ctest, 1721/1721 C++ + 638 Rust; user-verified live across a restart
- fix(threads): opening a thread no longer steals keyboard focus into its find-in-thread bar. `RoomSearchBar::open()` takes a `grab_focus` flag; `ThreadView` passes false. Linux (Qt6 + GTK4) build + full ctest, 1721/1721; user-verified live
- fix(threads): "Reply in thread" now shows on messages that are themselves replies, not just root-level ones — confirmed against element-web that a homeserver accepts this. Linux (Qt6 + GTK4) build + full ctest, 1721/1721
- fix(threads): reply-quote previews inside an open thread panel now resolve instead of permanently showing "unavailable". `fetch_reply_details` gains a `thread_root` parameter. Linux (Qt6 + GTK4) build + full ctest, 1721/1721 (+1); user-verified live
- fix(threads): pasting/dropping an image, video, audio file, or document while a thread is open now sends it into the thread instead of the room. Linux (Qt6 + GTK4) build + full ctest, 1721/1721
- fix(threads): an open thread now paginates its own older messages on scroll-to-top instead of only ever showing its newest batch. Linux (Qt6 + GTK4) build + full ctest, 1721/1721; user-verified live
- fix(ui): bubble layout now reserves room for the read-receipt cluster, so a wide message from another user no longer hugs out under it. Linux (Qt6 + GTK4) build + full ctest, 1721/1721 (+1)
- build(sdk): bump the matrix-rust-sdk fork to `1d1c0cb` (~280 upstream commits) — dehydrated devices (MSC3814), automatic call status (MSC4426), RTC transport discovery, room retention, and MSC2545 image-pack stabilization. Required follow-on fixes: ruma repinned to the fork's own git rev (matrix-sdk moved off crates.io ruma mid-range), rusqlite 0.37 → 0.40, `image_packs.rs` migrated off the now-removed unstable-msc2545 ruma feature (per-image `usage` overrides dropped; pack-level `usage` still applies), `qr_grant.rs`'s new mandatory `continuation_sender` handshake, and `thread.rs`'s updated `load_user_receipt` signature. 1719 C++ / 638 Rust tests pass; user-verified QR login and sticker/emoji packs live
- fix(compose): the compose box's text area could get stuck at roughly double height under HiDPI scaling until the first edit — `set_rect()` applied a new width to the native control but never re-queried its natural height against it. Now re-measures whenever the width actually changes
- fix(threads): bubble layout's thread-reply preview chip capped itself to the bubble's own hugged content width, truncating short messages with long thread previews almost immediately. It now sizes off the full row width like Classic/IRC, hugs its own measured text instead of always stretching, and own (right-anchored) bubbles anchor/grow the chip from the right instead of the left. 1719 C++ ctest pass; user-confirmed live on Linux
- fix(threads): sending a sticker into an open thread no longer lands it in the room. The main window read a stale, separate copy of thread-panel state; `RoomPane` is now the single source of truth for both the main window and pop-outs. Linux debug + release build, full ctest + cargo test; user-verified live
- fix(threads): a sticker sent into a thread now shows up in the thread view — stickers converted through a path that never extracted MSC3440 thread metadata, so incoming stickers always got an empty thread root. User-verified live against Synapse + element-web
- fix(tests): `wipe_local_stores`'s Rust tests built temp-dir names from `SystemTime`'s `Debug` output, which embeds a colon — invalid in a Windows path component, so `create_dir_all` failed there. Derived from nanos-since-epoch instead
- deps: fix RUSTSEC-2026-0258 (h2 unbounded empty DATA frames) and RUSTSEC-2026-0274 (rtrb double-free/UAF in `ReadChunk::commit`), plus an unsound `event-listener` Send/Sync impl and a yanked chacha20 release. `webrtc-sys-build`/`livekit-*` stay pinned to the last combination verified to build, since the advisory-driven `cargo update` also wanted to bump those and broke the build

## v0.8.20 — 2026-09-04

### Summary

- fix(threads): the per-thread unread dot now survives an app restart — read markers persist to a new per-device `thread_read_state.db` instead of relying on Synapse to echo threaded receipts back. Linux (Qt6 + GTK4) build + full ctest. +7 Rust tests
- fix(tk): a disabled widget is now opaque to input — pointer, key, and drop dispatch stop at it instead of falling through to whatever's behind or inside it, and clicking one no longer clears keyboard focus. Linux (Qt6 + GTK4) build + full ctest. +6 C++ tests
- feat(macos): the application menu bar now has an entry for every app-level keyboard-shortcut action, previously only reachable via an invisible `NSEvent` monitor. macOS build-verified, user-confirmed working
- fix(win32): the accessibility bridge no longer crashes on shutdown — a reentrant `WM_GETOBJECT` could reach back into the bridge mid-teardown and invalidate its provider map. Windows build-verified
- feat(tk): scrolling the mouse wheel over a closed `ComboBox` cycles the selected option, matching native combobox behavior. Windows build-verified, user-confirmed on Qt6, GTK4, and macOS too
- fix(ui): bubble layout no longer reserves blank space under a portrait sticker — measure and paint passes disagreed on the sticker's height cap. Linux (Qt6 + GTK4) build + full ctest. +1 C++ test
- fix(ui): a bubble now hugs its content with no minimum width, so a one-word own message sits flush to the right edge instead of padded inside a wider bubble. Linux (Qt6 + GTK4) build + full ctest. +1 C++ test
- fix(tk): widget visibility now cascades, so a widget under a hidden ancestor reports hidden — fixes the thread-list/thread-view search fields staying painted after the panel closed. Linux (Qt6 + GTK4) build + full ctest. +4 C++ tests
- feat(ui): Appearance → Layout shows a live preview beside the message-layout combo box, updating as the selection changes. Windows-verified; user-verified on Qt6, GTK4, and macOS too
- feat(threads): thread-list panel header gains a "mark all threads as read" button. Linux (Qt6 + GTK4) build + full ctest; user-verified on macOS/Windows too. +2 C++ tests
- feat(threads): unread-thread indicator — a dot on the room-header threads button and thread-list rows, driven by new MSC3771 threaded read receipts (which Tesseract now also sends). Linux (Qt6 + GTK4) build + full ctest; user-verified on macOS/Windows too. +6 C++ / +12 Rust tests
- fix(join): the Join / "Request to Join" button is disabled for the duration of the async join, so a double click can't fire a duplicate request. +3 C++ tests
- refactor(settings): ~20 duplicated SettingsView callbacks across all four shells now live once in `ShellBase`; each shell keeps only its genuinely platform-specific parts. Windows build-verified; user-verified on Linux and macOS too
- fix(join): joins now route through via servers, so a Space child room on another homeserver joins instead of failing with "join failed or cancelled". User-verified end-to-end
- fix(freeze): the known-users roster sweep no longer freezes the client on a stalled member fetch — it now reads from the local store instead of an untimed network request. Built + tested on the presence/room-list/roster subset
- feat(power): low power mode — Settings → General → Power: `Auto` (default) / `On` / `Off`, halting background work (backfill, prefetch, GC, search indexing) while keeping message sync live. Linux (Qt6 + GTK4) build + full ctest; user-verified on Windows and macOS too. +9 C++ / +1 Rust tests
- refactor(timeline): the three message layouts' divergent behavior (monospace body, IRC prefix, day separators, reply rendering) is now a hook on `MessageRowRenderer` instead of scattered global-setting branches. Behaviour-preserving. Linux (Qt6 + GTK4) build + full ctest; user-verified live
- feat(ui): IRC layout shows a reply's context as a dim scrollback line above the reply instead of the framed quote card. Linux (Qt6 + GTK4) verified; user-verified on macOS/Windows too. +2 C++ tests
- fix(ui): a short grouped message is no longer padded up to the hover-action-pill height — the pill now overflows upward into the row above instead. Linux-verified. +4 C++ tests
- perf(settings): opening the Settings view no longer blocks the UI thread — the search-index stats read and "launch at login" OS query now run off-thread. macOS-verified
- feat(ui): third message layout — `IRC` in Appearance → Layout, a monospaced mIRC look-alike with per-person coloring and IRC-style system lines. Linux (Qt6 + GTK4) verified; user-verified on macOS/Windows too. +6 C++ tests
- fix(ui): compose bar's Send button now shows an icon instead of a text label, matching the other compose-bar icon buttons. Linux (Qt6 + GTK4) build; user-verified visually
- fix(tk): `Widget::set_enabled()` repaints its own bounds on a real change, so a toggled widget no longer stays visually stale until an unrelated repaint. Linux (Qt6 + GTK4) build + full ctest. +1 C++ test
- feat(ui): message layout is now a choice — Appearance → Layout combobox, `Classic` (default) or `Bubbles`. Linux (Qt6 + GTK4) verified; user-verified on macOS/Windows too. +14 C++ tests
- fix(ui): bubble layout — the sender name is no longer clipped to the hugged bubble width, and a message with rich formatting no longer forces the bubble to full width. +2 C++ tests
- fix(ui): the main window, room pop-outs, and call windows now all enforce a minimum size, so none can be resized down to unusable dimensions. Windows-verified; user-verified on macOS/Qt6/GTK4
- feat(linux): the AUR package's update checker queries the AUR RPC API instead of GitHub Releases. +1 Rust test
- fix(arch): Arch/AUR builds no longer double-inject hardening flags that conflicted with makepkg's own
- fix(qt6): an update-available notification no longer blanks the status bar
- feat(ui): the reply-quote card renders the replied-to message's inline formatting instead of its raw markdown-ish plain body. Linux (Qt6 + GTK4) verified; user-verified on macOS/Windows. +2 C++ tests
- feat(ui): Markdown tables render as a column-aligned grid, with per-cell and cross-cell text selection/copy. Linux (Qt6 + GTK4) verified; user-verified on macOS/Windows. +11 Rust / +29 C++ tests
- fix(tk): native text controls inset 2px inside their border box by default, so the opaque native capture no longer paints over rounded borders on Qt6. Linux-verified. +2 C++ tests
- fix(windows): the native text control recovers its D3D device on `DEVICE_HUNG`, not just `DEVICE_REMOVED`/`DEVICE_RESET` — the common TDR case on hybrid-graphics laptops
- build(flatpak): regenerate `cargo-sources.json`, add missing metainfo releases, and add a PR-triggered CI job that builds the manifest offline. Manifest build tested and works
- perf(build): Linux builds use jemalloc as the process-wide allocator, tuned to return freed pages to the OS — addresses RSS climbing far past the live heap in long media-heavy sessions. Linux-verified
- feat(media): the room media gallery is backed by a persistent per-room index instead of re-scanning the SDK timeline on every open; also fixes gallery thumbnails that never loaded when not already cached by the chat timeline. Linux-verified; user-verified on macOS/Windows. +9 Rust / +3 C++ tests
- perf(media): decoded-image caches are garbage-collected to the on-screen working set instead of growing unbounded, plus a 32 MB compressed-bytes tier for fast scroll-back re-decode. Qt6-verified; user-verified on GTK4/macOS/Windows. +17 C++ tests
- fix(settings): "Clear all caches" now wipes state/event-cache/media stores and re-fetches the room list, keeping the crypto store and session so you stay logged in. User-verified on Linux, macOS, Windows, GTK4
- fix(tk): `ConfirmDialog` no longer clips body text past ~4 lines
- fix(macos): the full-screen media viewer hides the bottom status strip, matching the other shells. macOS-verified; user-confirmed
- fix(media): closing a full-screen image viewer by clicking outside no longer flashes the image at 1:1 zoom. macOS-verified; user-confirmed
- fix(search): the search index's one-time history backfill restarts after "Clear all caches" instead of leaving old history un-searchable
- fix(tk): `Label` text/style changes schedule a coalesced relayout instead of waiting for an unrelated repaint
- fix(settings): the indexed-size figure shown while indexing is re-measured every poll tick instead of frozen at its open-time value
- i18n: wrap previously-bare strings in Settings → Privacy → Search. New `es.po` / `pseudo.po` entries
- docs: three code comments called the FTS search index `app_cache.db`; it lives in `search_index.db`
- feat(media): full-screen mode for the image and video viewers, edge-to-edge with auto-hiding controls. Qt6/GTK4 verified; user-verified on Win32/macOS
- fix(qt6): `QAccessible::Switch` (Qt 6.11+) now falls back to `CheckBox` below 6.11, matching the project's Qt 6.4 floor
- fix(oauth): sign-in against servers that reject a ported loopback redirect URI at dynamic client registration now works; the error path also surfaces the real registration failure instead of a generic message. Linux (Qt6) build + full ctest; user-verified live against continuwuity
- fix(oauth): clicking Cancel while waiting on the browser redirect no longer freezes the app — a self-deadlock over the exclusive FFI lock. Linux (Qt6 + GTK4) build + full ctest; user-verified live

## v0.8.19 — 2026-08-31

### Summary

- fix(windows): the DirectComposition-backed login surface painted over the custom title bar — `LoginView::layout()` repositioned its HWND back to `(0,0)` on every call, undoing the `(0, TITLEBAR_H)` offset `MainWindow::on_size()` had just set

## v0.8.18 — 2026-08-29

### Summary

- fix(macos): the compose-bar text area never wrapped — a long line scrolled sideways instead, and the box didn't grow or accept the mouse wheel. Its `NSTextView` container width was left unbounded because `widthTracksTextView` never fires for an alpha-0, capture-only scroll view. Now set the wrap width explicitly in `set_rect()`, and re-capture the bitmap on native scroll. User-verified on macOS
- fix(macos): centered ellipsis-trimmed text (the room name under each chip in the Ctrl+Tab / Ctrl+K switchers) rendered left-aligned — CoreText applies paragraph alignment only via `CTFrame`, and the trim path draws a bare `CTLine`. Fixed by flushing the elided line within its max width. GTK4/Windows unaffected. User-verified on macOS
- fix(macos): four compounding compose-bar text-area glitches surfaced while finishing the empty-placeholder inset work — a mismatched draft font, a misaligned placeholder, an inflated empty-state height, and a caret that didn't appear until the first keystroke. All four fixed. User-verified on macOS; other shells unaffected
- feat(shell): while app settings is open, the main window title now stays plain "Tesseract" instead of showing the room name, restoring it when settings closes. Centralized in a new shared `compose_window_title_()` used by all four shells. macOS build+ctest verified
- fix(gtk4): video playback was completely broken (not just streaming) — GStreamer's decode pads never linked to the audio/video convert elements because they had no name for the pad-added handler to find. Fixed by naming them explicitly. User-verified on GTK4
- fix(macos): progressive video streaming also shipped broken — the resource loader mishandled AVFoundation's content-length request, so it never started playback. Fixed to report the real length once known and finish info-only requests properly. User-verified on macOS
- fix(shell): macOS's room-list search didn't refresh the list or search past root-level rooms — its wiring dropped a required refresh call the other shells made. Hoisted the shared search/debounce wiring into `ShellBase` for all four shells. User-verified on macOS
- fix(shell): the main window's title didn't follow the active room on Qt6/GTK4/macOS — the update hook was wired but never actually invoked. Fixed with a direct per-shell call at each room-change site. User-verified on Qt6, GTK4, and macOS
- fix(tray): on Wayland/KDE, a tray-icon click on a visible-but-inactive window only lit the taskbar entry instead of raising it — Tesseract was discarding the compositor's granted activation token. Fixed on Qt6 and GTK4 to consume and apply it. Confirmed live on Plasma/Wayland
- fix(tk): `NativeTextArea::natural_height()` reserved a shorter row for an empty compose box than once it had content, so the focused text view overflowed its frame. Fixed the empty-placeholder measurement on macOS and GTK4 to match
- fix(video/qt6): progressive video streaming froze the app on nearly every streamed video — `GrowableQIODevice::bytesAvailable()` deadlocked by re-locking its own mutex via a base-class call. Fixed to avoid the re-entrant lock. Verified live and via full ctest
- fix(tests): four popup relayout tests still asserted synchronously after a prior commit moved relayout onto a deferred path — updated to flush the UI-thread task queue first. No production behavior changed
- fix(rooms): own messages could show up to 3x in the timeline after switching to a warm room — the withheld-tail cap desynced live insert/update/remove indices from the trimmed timeline. Fixed by adjusting indices for the withheld count across all four shells' live-update paths
- feat(tk): `tk::Widget` now requests its own relayout automatically on visibility/child/layout-hint changes instead of relying on ~150 hand-written follow-up calls. Also fixes a real relayout storm found during testing (the room-search field fighting its own visibility) via a per-pass suppression guard. Windows build-verified; other platforms written by analogy, unverified
- feat(export): restyle HTML room-history export to resemble the live timeline — sender avatars/colors, message grouping, reaction chips, reply cards, and a light/dark palette matching the app's theme. Plain-text export unchanged. Windows build+test-verified
- fix(export): the time-range cutoff's truncation logic was inverted, silently emptying a range-limited export whenever the cutoff was actually crossed; it also cleared completed-export checkpoints incorrectly and showed the wrong cutoff date in the dialog. All three fixed, plus two missing relayouts that left dialog buttons stale. Windows build+test-verified
- feat(export): add a time-range selector and a "Stop & save" action to the history-export dialog — Stop finishes and assembles whatever was gathered so far rather than discarding it like Cancel. The chosen cutoff now persists in the resume checkpoint. Windows build+test-verified
- perf(ui): a room switch could trigger up to 4 synchronous full-tree relayouts, a full timeline row remeasure, and a full room-list rebuild on every sync tick — now coalesced, capped to a viewport's worth of rows, and skipped when the room list is unchanged
- fix(ui): a WCAG AA contrast audit of the light/dark palette fixed several under-threshold text/icon/accent colors, added a `border_strong` token for input fields whose fill matches their card, and gave invite/knock/unjoined room rows the same selection accent bar joined rooms already had. Windows build+run-verified
- fix(windows): the status bar's font didn't follow a live DPI change because it read a stale screen DC DPI instead of the window's own — fixed to use `GetDpiForWindow`. Also fixes the tray context menu not scaling to the correct monitor's DPI. Windows build+run-verified
- feat(shell): add a Ctrl+Tab / Ctrl+Shift+Tab MRU room switcher, Alt-Tab-style, via a new shared `MruSwitcher` widget and a `tk::Host::set_on_ctrl_key_up()` hook. Windows build+run-verified; other platforms written by analogy, unverified
- fix(ui): popup pickers and autocomplete dropdowns didn't recompute or close their position on window resize, leaving them stranded — each shell's resize handler now dismisses all open popups. Windows-verified; user-verified on Qt6 and macOS; GTK4 unverified
- feat(shell): show the active room's name in the main window's OS title, reverting when no room is selected — wired on all four platforms via the existing pop-out-window title hook the main window never used
- fix(windows): the custom title bar's text was stuck near-black in dark mode because style/theme were applied after the first text was set, so BetterText's font-fallback color logic never took effect. Fixed by applying style/theme before any text change
- feat(windows): replace the stock title bar with a self-drawn Windows 11-style extended one matching the app's Mica/dark-caption theming, on both the main window and pop-out windows, preserving Snap Layouts and the system menu
- feat(tk): migrate Win32 swap chains to composition-based presentation (`CreateSwapChainForComposition`), fixing a visible stretch artifact during interactive window resize
- feat(bettertext): add a static-text control kind and use it to render the title bar's window title, giving it real color-emoji rendering. Also fixes a stray overlay scrollbar thumb on static controls and a title-bar flicker on activation. Removes the dead pre-BetterText `TextRenderer.cpp`/`.h`
- fix(sdk): the crypto store was never closed on logout, leaving `-wal`/`-shm` handles open and corrupting a subsequent login's store. Fixed by calling the SDK's existing `client.pause()` on logout/Drop instead of carrying a forked patch
- feat(media): progressive ("fast-start") video streaming on all four platforms — video begins playing while still downloading, with a scrub bar and disk caching of completed downloads. Also fixes video/image overlays not cancelling in-flight fetches on close, letting audio keep playing
- fix(shell): a multi-commit arc fixing account logout/relogin reliability — closes SDK stores on logout to prevent corrupted stores on relogin, drains in-flight background tasks before logout returns, nulls out cached raw `Client*` pointers across views, and fixes error messages being wiped or truncated during login/restore failures
- feat(threads): add in-thread find/search and dim the main timeline whenever the thread list panel is open, not just a single thread. Also fixes `ThreadListView`'s header scrolling away with its content, both thread views being constructed without a `host()`, and the thread-dim/nav-loading scrims stacking into a darker-than-intended fill
- fix(windows): the GPU driver mis-rendered the I-beam cursor's invert mask on some internal displays after the move to flip-model presentation, showing white-on-white. Fixed by flattening the cursor into a solid black/white bitmap colored from the app's theme instead of relying on OS-level inversion
- fix(avatars): timeline and sidebar avatars stayed blank after a DPI/monitor change until an unrelated repaint forced recovery — added explicit re-fetch triggers for `MessageListView` and `UserInfo` matching `RoomListView`'s existing self-healing pattern
- fix(windows): `WM_MOVE` persisted window geometry even while minimized, using Win32's tiny iconic placeholder rect — closing the app while minimized corrupted the saved window size. Fixed to skip persisting while minimized
- fix(receipts): declare `ReceiptGridPopup`'s destructor explicitly instead of relying on an implicit one, which broke the build due to an incomplete forward-declared member type
- feat(receipts): read receipts now show a timestamp and a "+N" overflow pill opening a scrollable grid of every reader beyond the inline avatar cluster. Also fixes three spots that overlapped the overflow pill with other UI
- fix(export): widen `format_short_date`'s stack buffer from 16 to 32 bytes to silence a theoretical overflow flagged in release builds
- build(ci): the tag-triggered release job now publishes each GitHub Release as a pre-release, promoted manually once verified
- fix(tk): the main window's opaque D2D surface used single-buffer presentation, which DWM can silently stop compositing after extended idle or a display switch, leaving the window frozen with no error. Moved all surfaces to flip-model presentation, with `Host::on_paint()` now running up to two paint passes per `WM_PAINT` to keep both buffers current
- feat(tk): DPI/HiDPI display-scale awareness across all four platforms — a shared scale-change signal fixes stale/under-rasterized native-control captures and scales avatar/thumbnail fetch size with the current DPI factor. Linux verified via full suite; Win32/macOS written to the same pattern, unverified
- fix(media): media fetches from all rooms/homeservers shared two lane-wide rate gates, so a stalled or dead homeserver could throttle unrelated media from other servers. Fixed with a per-origin gate registry so throttling stays isolated to its own origin
- fix(export): fixed several compounding bugs in room-history export — a stale checkpoint resumed incorrectly, the oldest-event tracker picked the wrong end of the window, progress counts overcounted and used an indeterminate bar instead, the anti-flash guard measured from the wrong point, and progress didn't reliably repaint. Also renders HTML export images at the live timeline's scale-to-fit size
- fix(tests): `catch_discover_tests()` mangled non-ASCII test names into mojibake under CMake's ANSI code-page fallback, causing ~14 tests to be silently skipped by ctest. Patched the vendored CMake script to force UTF-8; all 1481 tests now pass
- fix(tk): `Surface::end_paint()` only recognized device-removed/reset as device loss, not a hung device (the common TDR case), so the window could silently stop repainting forever. Now also recognizes device-hung, and swallows a failed target-reacquisition instead of crashing
- feat(export): add full room-history export (plain text or HTML, optionally with images, optionally zipped) via a new "Export History" button in the room info panel, with a resumable checkpoint and a new progress bar widget. Windows-verified
- fix(bettertext): the compose bar's caret-visibility check compared unrounded DIP scroll bounds against a rounded physical-pixel client rect, causing scroll position to ping-pong on every keystroke. Fixed to compare at physical-pixel granularity, plus related rounding fixes in vertical centering and resize hysteresis
- docs(claude): require confirming the selected fix with the user before implementing a bug fix, and offer to set breakpoints if the first fix attempt fails
- fix(tray): relaunching the app while tray-hidden correctly detected the running instance but never showed its window again on Windows or macOS. Fixed both to un-hide the existing window; macOS gained a cross-process notification to request it. Windows-verified; user-verified on macOS
- fix(tray): tray-icon clicks now correctly show/raise/hide across all four shells instead of a naive toggle. Windows needed two additional fixes for foreground-detection and double-click double-toggling; macOS, Qt6, and GTK4 gained the same three-state active/visible logic
- fix(tests): 22 test cases declared their D2D-backed test surface after the widget tree it painted, so COM tore down before D2D resources were released, segfaulting on exit. Reordered declarations to fix all 22
- fix(tests): ctest reported false "No test cases matched" failures because the CRT's narrow `main()` mangled non-ASCII test names via the ANSI code page. Enabled Catch2's existing wide-`main()` entry point to fix it
- feat(compose): unsent text, a staged attachment, and caret position now persist per room instead of being wiped on every switch. Also fixes an unclear staged-attachment survival across room switches and macOS never clearing compose state on switch
- fix(bettertext): `GetClientRect` returns physical pixels while the control's DirectWrite layout operates in DIPs, so wrap width was computed too wide on any non-100%-scaled display, letting compose-bar text run under the buttons before wrapping. Fixed to convert consistently
- fix(tk): swap-chain creation could fail with a removed device before any frame had ever presented, previously crashing the app on startup. Now retries once with a freshly recreated device
- feat(crash): add an optional local crash handler (off by default) that writes a plain-text native/Rust panic stack trace to disk; nothing is transmitted anywhere. Also adds Release debug-info generation behind the same flag so traces can be symbolicated
- fix(tk): a prior DPI fix for popup anchor rects broke mention/slash-command/shortcode/GIF popups above 100% DPI because `BetterTextArea::cursor_rect()` still returned physical pixels, double-scaling on top of the new conversion. Fixed to return genuine DIPs like the other backends
- fix(macos): the room-list search field's clear (x) button was drawn and hit-tested but inert on macOS because the shell never wired its callback, unlike the other three platforms. User-verified on macOS
- fix(tk): `Win32PopupSurfaceHandle::set_rect()` passed a DIP-space anchor rect with no DPI conversion, undersizing dropdown popups above 100% scaling and clipping trailing rows. Fixed to convert properly
- fix(tk): repaint/damage-rect invalidation built its `RECT` from DIP-space widget rects without DPI conversion, so on scaled displays the invalidated region missed changed pixels — visible as compose-bar text and animated-image partial repaints lagging behind. Fixed to convert consistently
- fix(sdk): `audiopus_sys`'s dynamic-linking override only applied to macOS, so Windows statically linked a second copy of Opus that conflicted with `webrtc-sys`'s bundled copy at link time. Widened the override to include Windows; verified via `cargo test` and a binary dependency check
- fix(sdk): `TransportsResponse` deserialized the wrong JSON key for the MSC4195 `/rtc/transports` response, silently falling back to `.well-known` on every server and hiding call UI on servers that only expose the direct endpoint. Fixed the field name and added support for registry-prefixed unstable type strings
- fix(qt): `QtNativeTextArea::natural_height()`'s placeholder measurement used a not-yet-resized field width on first layout, producing a bogus height until the first keystroke corrected it. Fixed to fall back to an unwrapped measurement when the real width isn't known yet
- fix(rooms): `RoomInfoPanel`'s buttons and the compose bar's attachment-remove badge let scrolled content show through their transparent-at-rest fill. Given an opaque fill instead. Also adds a tooltip to the Create Room visibility combo box
- fix(rooms): the Create Room invite field's placeholder could wrap to two lines but the field never grew, hiding content — all `NativeTextArea` backends now measure the placeholder for natural height when empty. Also adds a `tk::GroupBox` widget and fixes square corners on Windows dropdown popups
- feat(rooms): add room knocking support (MSC2403) — request to join, track/cancel pending requests, and let admins review/accept/deny requests, across all four shells. Also fixes federated knocks failing silently due to a missing server routing hint
- feat(rooms): show a "Start calls" permission in Room Settings Permissions, exposing power-level control over MatrixRTC call-member state events that was previously unexposed
- fix(tk): several follow-up fixes for native text controls rendering into the canvas — a doubled DPI division halving the Win32 caret, stale captured images after Qt6 scroll/programmatic text changes, zero vertical inset in the compose bar's text-area rect, and a non-scrollable Win32 compose box (now with wheel, keyboard, and scrollbar support)
- feat(login): show a clear "No Internet Connection" dialog on cold start when offline, instead of a raw backend error, using a new one-shot connectivity probe per platform. Linux verified via full suite; Win32/macOS unverified
- fix(rooms): cold-start room restore had gotten slow due to synchronous seed-event checks, blocking permission checks, and background-warming dispatches competing with the restore itself — all moved off the critical path. Also adds debounced auto-save of room layout so it survives a crash
- perf(tk): `rebind()` cleared the D2D emoji-bitmap and brush caches on every paint even though they're device-scoped, forcing a fresh PNG decode per emoji on every repaint instead of once per glyph
- fix(sdk): six background-task bookkeeping methods took the exclusive FFI lock just to write an `AbortHandle` field, occasionally holding it during a UI-thread stall on the room-switch path. Moved those fields to their own mutex so the methods no longer block other FFI readers
- fix(rooms): the room search field fell back to the root background instead of the rounded search card's fill, and was sized flush with the card, squaring off its rounded corners
- fix(rooms): the overflow menu's Delete action was gated purely on message ownership, hiding it from moderators/admins with sufficient power to redact others' messages. Added a power-level-aware check
- fix(rooms): favorite rooms subscribed to at startup showed stale/empty content because the prefetch set only considered unread state — favorites are now always included. Also kicks off a background backfill immediately when a newly subscribed room's cached timeline is thin
- perf(tk): startup eagerly constructed `RoomSettingsView`'s native text-field subtree before the panel was ever opened — native construction now happens lazily on first show/arrange instead of at construction
- fix(replies): a reply-preview quote stuck on "Original message unavailable" never retried once the quoted message loaded later via pagination. Added a retry that re-fetches for any still-unresolved reply whose target newly arrives
- fix(rooms): the Create Room dialog's topic and invite fields were fixed-height with no auto-grow, hiding content beyond a couple lines. Now grow with content, capped so buttons stay visible
- fix(tests): the i18n tests hardcoded `/tmp` for writing MO catalogs, which isn't valid on Windows, silently failing all five there. Uses a portable temp dir instead
- fix(build): drop the MinGW cross-compile presets — `webrtc-sys`'s prebuilt Windows library is MSVC-only with no MinGW support, so cross-compiling can't link. Verifying Win32 UI changes now requires an actual Windows machine
- feat(shell): add a 30-minute idle-TTL eviction tier for warm room/thread timelines — the existing warm-LRU permanently exempted active/tab/pinned/favorite rooms from eviction, letting a long session accumulate unbounded live timelines. The new tier reclaims anything not actually on-screen, riding the existing presence tick
- feat(sdk): use MSC4491 atomically when the homeserver advertises support — attaches the invite reason directly inside `createRoom` instead of a two-step create-then-invite fallback
- feat(rooms): add optional invite reasons to room creation, `/invite <user> [reason]` (via a new quote-aware slash-command tokenizer), and quick switcher DM creation — attached via the per-invite `reason` field
- feat(rooms): show an invite's reason (if set) on `InviteCard`, for both DM and group variants
- feat(tk): render native text controls into the canvas instead of overlaying them, so they participate in clip/opacity/transform like any other canvas content. Backends whose real control loses OS input on going invisible get explicit forwarding for pointer/hover/caret behavior
- fix(ci): scope the signing-cert secret to only the steps that use it, reading presence via a dedicated check step's output instead of the `secrets` context directly, which GitHub rejects in that context
- fix(windows): hide `main_app_surface_` until session restore completes, matching `settings_surface_`'s existing behavior — previously the room list was visible alongside the brand splash before restore finished
- refactor(tk): make `SettingsPage`/`KnownPacksList` real `ScrollableBase` widgets instead of hand-rolled scroll copies, picking up shared thumb geometry, kinetic momentum, and real thumb-drag support
- refactor(tk): make child painting automatic instead of requiring every `paint()` override to call `paint_children()` itself; adds `z_order()` for paint-last pinning. Converts ~65 overrides across the shared toolkit and views
- refactor(windows): remove the dead pre-BetterText EDIT/RichEdit control code, no longer instantiated anywhere since the move to BetterText-backed native text controls
- fix(ui): raise the per-image scaled-surface LRU cap from 4 to 8 on the GTK/Cairo and Qt canvas backends — a shared avatar drawn at many sizes was thrashing the cache on every repaint
- feat(windows): add MSIX packaging (Store + direct) alongside NSIS, with matching packaged-app runtime support (identity/AUMID detection, autostart, Jump List, toast notifications) and CI build/sign/validate targets
- feat(windows): integrate taskbar shell features — unread/mention overlay icons, thumbnail-toolbar controls, upload progress, and localized Jump Lists, coordinated across main/room/call windows
- ci: add deterministic cross-platform screenshot generation — a CI-only mode with a shared fixture room/timeline, light/dark capture entry points for all four shells, and a workflow building/capturing Linux under Xvfb plus a best-effort macOS job
- fix(arch): add `git` as an explicit makedepend and disable LTO for AUR builds, since Arch's default LTO breaks `ring` at link time
- feat(linux): show room/DM avatars in KRunner and GNOME Shell search results, resolved from a synchronous disk-cache lookup with the themed icon as fallback
- build: trim third-party debug info to shrink `target/` size, capping non-workspace deps to line-tables-only while keeping full debug info for our own code
- fix(linux): fix several GTK4 rendering bugs (pickers not animating without mouse movement, redundant cubic image resampling, room-list text not truncating, a stuck pagination spinner, a stale placeholder) and add `tk::single_instance` so launching both builds against the same store is detected and forwarded
- feat(macos): add Now Playing and Spotlight search integration, extending the Linux MPRIS/search work to macOS via the same shared classes
- feat(linux): add MPRIS, GNOME Shell search provider, and KRunner integration — a new headless search backend, MPRIS playback exposure for voice/audio messages, and D-Bus adapters surfacing room/DM/contact results

## v0.8.17 — 2026-07-31

### Summary

- ci: merge duplicate DEB/RPM and AppImage build steps into one Linux job, gated on independent toggles. Also fixes AppImage output missing emoji-font bundling
- feat(packaging): add a Flatpak/Flathub manifest (Qt6 variant), vendoring Rust deps and the Rust toolchain offline. Validated via a local `flatpak-builder` build and a CI validation job
- fix(macos): popup panels (`PopupMenu`, `ComboBox`/`SearchablePicker`) never fired hover events because their tracking area required key-window status, which non-activating panels never get. Fixed by using an active-in-app tracking mode
- chore(packaging): track the AUR-ready PKGBUILDs in-repo as the source of truth copied into the separate AUR git repos
- fix(packaging): correct the Arch PKGBUILD's license (MIT to GPLv3), drop an untested `aarch64` entry, remove a redundant `provides`, and fill in placeholder CPack URLs
- fix(linux): route Wayland desktop notifications through the legacy D-Bus interface instead of the XDG portal, which lacked required features on Plasma. Also unifies notification-id correlation into a shared helper and makes GTK4 always show a fresh popup like Qt6
- fix(ui): make Ctrl+C/Cmd+C copy a message-timeline text selection — the composer's native text field never released keyboard focus when a selection started, swallowing the key. Fixed to release focus to the canvas on selection start
- fix(ui): make hover/press on media-viewer chrome/transport buttons actually visible via a new opt-in `tk::Button::FillOverride`
- feat(ui): show a floating date badge pinned to the top of the message timeline while scrolled up through history
- fix(rooms): stop re-fetching 100 events from the server every time a room is revisited, not just the first time
- fix(macos): correct two wrong API calls (`SMAppService.mainAppService`, `UNTextInputNotificationAction`'s initializer) introduced by the launch-at-login and notification quick-reply features
- feat(notifications): add desktop notification quick-reply (Windows toast input, macOS, Linux KDE/portal) across all four shells
- feat(ui): add launch-at-login support (Settings → General), off by default, via a new cross-platform `IAutostart` abstraction
- fix(ui): trim `PopupMenu`'s per-row divider and shrink its separator-item row to a flush 1px
- fix(tests): update the thread more-button test for `PopupMenu`'s new native popup surface
- feat(sdk): report the actual OS distro/version in the device display name instead of a bare "Windows"/"macOS"/"Linux"
- fix(sdk): restore the two-token User-Agent shape so MAS names sessions correctly instead of showing "Unknown device"
- fix(ui): stop `wire_main_app_widget_()` from silently overwriting `RoomPane`'s retry/abort-send handlers with a dead copy; surface a real failure as a toast instead of doing nothing
- fix(ui): convert the media-viewer chrome/transport buttons to real `tk::Button` widgets, giving them hover/press/keyboard feedback for free
- feat(sdk): harden `matrix-sdk` init (bounded retries/timeout, auto key-backup) and encrypt new sessions' local SQLite store
- fix(ui): dismiss open popups on clicks that land in a native text field/area and bypass canvas hit-testing; wire outside-click auto-dismiss for popup surfaces on GTK/Win32/macOS (previously Qt-only)
- refactor(ui): render `PopupMenu` in a genuine OS popup surface instead of a canvas overlay so it z-orders correctly above native controls; fixes 3 bugs found in the migration
- fix(ui): hide the compose bar's native text field under pop-out-window overlays, matching the main window's existing behavior
- fix(ui): deactivate a room's tab in the main window when it's popped out into its own window, instead of leaving it shown as open in both places
- fix(ui): make `PopupMenu` always render on top via `paint_overlay()` instead of ordinary paint order, so the room-list context menu isn't painted over
- feat(ui): add a right-click context menu to room list rows (Open in tab / Open in window / Leave room)
- fix(ui): `RoomSettingsView`/`ImagePackEditorView::arrange()` no longer redundantly call the base `tk::Widget::arrange()`, which corrupted the image-pack list's scroll position on every relayout
- fix(ui): the room/space image-pack editor's shortcode/pack-name field now re-syncs against the list's live scroll offset every paint, instead of only on a full relayout
- fix(ui): give the personal image-pack editor a self-owned shortcode text field — clicking a tile's shortcode previously showed no editable field at all
- fix(ui): stretch the Subscribed Packs list to fill the Settings page's full height instead of a fixed ~200px viewport
- fix(tests): fix a Unity-build anonymous-namespace `Widget` collision between two test files
- refactor(ui): unify ~16 independent ad hoc lifetime-guard patterns onto a single `tk::EnableWeakSelf<T>` mixin; also closes 3 confirmed unguarded raw-`this`-across-async-boundary gaps
- fix(ui): skip the room-list rebuild when a presence poll reports the same state as last time, instead of rebuilding on every 60s tick
- feat(ui): flash-highlight the destination row after a reply-quote click, search-result jump, thread reveal, or pinned-message jump
- fix(ui): construct `BrandView` via `create_root_widget()` instead of plain `make_unique()`, fixing a null `host()` that stalled the startup splash animation; also backgrounds two more blocking calls and caps each restored account's Tokio runtime to 2 worker threads
- feat(ui): port media-gallery backward-pagination logic to `RoomPane` so pop-out room windows share it instead of lacking gallery pagination entirely
- fix(ui): move session restore and login's `start_sync()` off the UI thread — both blocked on a real `tokio::block_on()`, freezing the startup splash animation
- fix(macos): force an independent sample-buffer copy in `AVAssetReaderTrackOutput`, fixing an intermittent R/B channel swap during GIF-strip playback
- refactor(ui): introduce `RoomPane`, a shared class for per-room display logic previously duplicated across `ShellBase` and `RoomWindowBase` on all four platforms; fixes ~9 real bugs surfaced along the way
- refactor(win32): remove the dead `Win32NativeTextField` class, never constructed since the BetterText migration

### Details

#### 2026-07-30

- fix(ui): media-viewer button hover contrast — the close/save/copy
  (`MediaOverlayBase`) and play/speed (`VideoViewerOverlay`) buttons became
  real `tk::Button`s in the prior conversion (see below), but their hover
  state was imperceptible: each button still hand-drew its own hardcoded
  translucent pill *underneath* itself before calling `Button::paint()`, a
  leftover from before the conversion. Layering `Button`'s theme-driven
  ~8-16%-alpha `subtle_hover`/`subtle_pressed` tint on top of an
  already-near-black pill (save/copy: `rgba(0,0,0,160)`) or an
  already-dark pill-on-scrim (close/play/speed) produced almost no visible
  delta — and the app's light/dark theme palette was the wrong colors for
  this context anyway, since the overlay's backdrop is always a near-black
  scrim regardless of theme. Added a new opt-in `tk::Button::FillOverride`
  (rest/hover/pressed `Color` triplet, unset by default so every other
  caller — `RoomHeader`, `ComposeBar`, etc. — is unaffected) and had these
  5 buttons supply their own fixed, backdrop-tuned colors through it,
  deleting the now-redundant hand-drawn pre-pill so `Button::paint()`'s own
  fill (still clipped to the same circular/stadium shape) is the only fill
  drawn — giving these buttons the same `hover_fade_` easing animation as
  every other button in the app. At-rest alpha is unchanged from before;
  hover/press now jump to a clearly brighter/lighter fill.
- feat(ui): floating date badge — `MessageListView` now paints a small
  rounded pill fixed to the top-center of the viewport while the user has
  scrolled away from the live tail, naming the day of whatever row is
  currently at the top (`format_day_label()`, already used by the inline
  `DaySeparator` rows, reused verbatim). Modeled on `RoomListView`'s
  existing `StickyHeader`/`sticky_header_()` sticky-section-header
  pattern rather than a child `Widget`, since the badge needs no
  independent hit-testing: a private `date_badge_()` recomputes
  visibility/label/position every paint from the base `tk::ListView`'s
  `visible_range()`/`row_world_rect()`. The pill pushes upward and
  converges to fully off-screen right as the real inline `DaySeparator`
  row scrolls into the same spot, mirroring `sticky_header_()`'s "next
  header" push math. Visibility reuses the existing `should_show_pill()`
  condition (the same one gating the scroll-to-bottom pill), so the two
  floating elements appear/disappear together; when both are showing at
  once the back-pagination spinner shifts down into a reserved slot below
  the badge instead of overlapping it. Shows unconditionally even when
  only one day of history is loaded (matches Telegram/WhatsApp/Signal —
  driven by scroll position, not day count). 4 new tests
  (`test_message_list_date_badge.cpp`) assert visibility gating, label
  correctness, and rest-position stability via `date_badge_visible()`/
  `date_badge_label()`/`date_badge_bounds()`, following the same
  "recompute in `paint()`, expose via a const getter" convention already
  used for `pill_visible()`/`pill_bounds()`.
- fix(rooms): redundant network fetches on room switch — revisiting an
  already-subscribed room re-ran a fresh 100-event
  `paginate_back_with_status` on every single visit, not just the first.
  The gate was `reached_start`, which stays false for any room with more
  than one page of history (correctly — it just means "more history
  exists"), and matrix-sdk-ui's `paginate_backwards(count)` means "make
  sure at least `count` more than what's currently shown is loaded," so
  each revisit walked the window further back and forced a real
  server round-trip. Replaced with a new one-time `initial_fill_done`
  flag so the fill runs exactly once per warm subscription and every
  later revisit is free. Also stopped two other per-switch no-ops that
  ran on every room switch across all four shells: clearing
  `reply_details_requested_` and re-persisting the room layout (a real
  account-data `PUT` to the homeserver) — both only need to happen once
  (the layout write moved to window close).
- feat(notifications): desktop notification quick-reply, across all four
  shells. Windows uses toast `<input>`/`<action>` XML with foreground
  activation (unpackaged apps can't get true background activation);
  macOS adds a `UNNotificationCategory` + `UNTextInputNotificationAction`
  without the `.foreground` option so replying doesn't raise the app;
  Linux implements both the KDE-only legacy D-Bus "inline-reply"
  extension and the portal's standardized "im.reply-with-text" button
  purpose (notifications interface v2+, gracefully inert until Plasma
  implements it). `event_id` is now threaded through the entire
  notification pipeline so a quick reply sends as a proper threaded
  reply (`m.in_reply_to`) instead of a bare message; a new shared
  `ShellBase::send_notification_reply_` dispatches the send and reports
  a failure via a follow-up notification, reusing the existing
  `INotifier::notify()` plumbing. A real concurrency bug surfaced while
  testing this: the Linux capability probes (`GetCapabilities` / portal
  version) were cached in a function-local `static` initialized via a
  blocking D-Bus call — which pumps the Qt/GLib event loop while
  waiting, so a second account's queued `notify()` call could reenter
  the same not-yet-initialized static mid-construction (undefined
  behavior), observed in practice as notifications permanently wedging
  after the first one. Replaced with plain per-instance members computed
  once in the constructor. A same-day follow-up (`42846a05`) corrected
  `UNTextInputNotificationAction`'s initializer, which takes `options:`
  before `textInputButtonTitle:`/`textInputPlaceholder:`, not the order
  first shipped.
- feat(ui): launch-at-login, across all four shells. Default off; a new
  Settings → General tab toggle registers/unregisters the app with each
  OS's own login-item mechanism through a new `IAutostart` interface —
  registry `Run` key on Windows, `SMAppService` on macOS 13+, XDG
  autostart `.desktop` files on Linux — mirroring the existing
  `INotifier`/`IScreenLock` dependency-injection pattern. `is_enabled()`
  always queries the OS directly rather than trusting a cached flag, so
  the checkbox self-heals if registration is removed outside the app. A
  launch via the OS autostart mechanism starts hidden to the tray only
  when a saved session restores silently; otherwise the window
  force-shows so the user can log in. macOS detects a login-item launch
  via a best-effort `kAEOpenApplication`/`keyAEPropData` Apple Event
  check. Also added a shared, unit-tested `parse_launch_args()`
  (`client/src/launch_args.cpp`) replacing each shell's previous ad hoc
  single-argument `argv` scanning, so `--autostart` and a `matrix:` URI
  can now coexist on the command line. A same-day follow-up (`42846a05`)
  corrected the macOS `SMAppService` class property, which is
  `mainAppService`, not `mainApp`.
- fix(ui): Ctrl+C/Cmd+C copying a message-timeline text selection — the
  right-click copy menu and window-level Ctrl+C/Cmd+C handlers for a
  drag-selected timeline range already existed, but `MessageListView` is
  deliberately non-`focusable()` (so an ordinary timeline click doesn't
  steal focus from the composer), which meant nothing ever moved real OS
  keyboard focus off the composer's native text control when a selection
  actually started — so Ctrl+C was swallowed by that still-focused native
  field before it could ever reach the window-level handlers. Added
  `Host::release_focus_to_canvas()` (blurs the tk-focused widget and
  unconditionally reclaims native focus via the existing
  `claim_native_focus_container_()`, already implemented for Qt/macOS),
  fired from a new `MessageListView::on_selection_started` the instant a
  selection becomes non-empty (word/line multi-click, or a single-click
  drag once the head departs the anchor), forwarded through
  `RoomView::on_selection_started` and wired in all 8 shell call sites
  (Win32/Qt6/GTK4/macOS × main window + pop-out room window). A
  complementary `on_selection_cleared` fires when a later click deselects,
  refocusing the composer via `RoomView`'s existing `compose_bar_->focus()`.

#### 2026-07-29

- fix(ui): trimmed `PopupMenu`'s per-row divider (a rule drawn under every
  row that duplicated the menu's own dedicated separator items and
  cluttered plain ones) and slimmed the separator item's own row from a
  9px rule-plus-margin down to a flush 1px.
- fix(tests): the `PopupMenu` native-popup-surface migration below moved
  row hit-testing into a separate native surface, so `PopupMenu` itself
  is no longer hit-tested in its owner's widget tree;
  `test_tk_room_view_thread_callbacks.cpp`'s thread more-button test
  still simulated a click via `on_pointer_down`/`up`, now no-ops on
  `PopupMenu`, leaving the captured event id empty. Fires the item's
  `on_selected()` directly instead, matching the pattern already used in
  `test_room_list_context_menu.cpp`.
- feat(sdk): `build_device_display_name()` had reduced to a bare
  "Windows"/"macOS"/"Linux" since an earlier UA-privacy commit
  (`c8629104`) dropped the hostname. Now uses `os_info` (already resolved
  transitively via `livekit-api`, so this adds no new dependency) to
  report the actual Linux distro, the macOS OS version, and a normalized
  "Windows 11/10 <edition>" string — matching what MAS's session list and
  the Matrix device list can usefully show without leaking the machine
  name. Sanitized (`;` and non-ASCII stripped) before reuse in the
  User-Agent's "(name; os)" token, the OAuth `device_display_name` query
  param, and `rename_device`.
- fix(sdk): the same earlier privacy commit (`c8629104`) that dropped the
  hostname collapsed the User-Agent's parenthetical from "(host; os)"
  down to a bare "(os)" — but MAS derives its session-list device label
  by splitting the first ";"-separated token out of that parenthetical,
  not from `device_display_name`/`rename_device`, so the missing ";"
  made every session show up as "Unknown device". Reinstated a first
  token — the non-identifying device display name above ("Tesseract on
  Linux") in place of the hostname it replaced — to keep the split
  intact without reintroducing the leak.
- fix(ui): `wire_main_app_widget_()` ran after `RoomPane::attach()` on
  every shell and silently overwrote `RoomPane`'s
  `on_retry_send`/`on_abort_send` with a redundant copy, leaving
  `RoomPane::retry_send_`/`abort_send_` unreachable on the main window.
  `RoomPane`'s own registration is now the single source of truth. Also
  stopped discarding the `Result` from `Client::retry_send`/
  `abort_send` — a failure now shows a status toast instead of the
  button silently doing nothing.
- fix(ui): converted the media-viewer chrome/transport buttons — close/
  save/copy on both lightbox overlays, plus the video overlay's
  play/pause and speed-pill — from hand-rolled rects with manual
  hit-testing and no hover feedback into real `tk::Button` children, so
  they get hover, press, and keyboard activation for free via the
  toolkit's standard widget dispatch; the existing translucent pill
  background now layers under each button's own fill for legibility over
  arbitrary image/video content.
- feat(sdk): hardened `matrix-sdk` initialization — bounded request
  retries/timeout and auto-enabled key backup alongside cross-signing
  bootstrap, matching Element X Android's client config. Also encrypts
  the local SQLite store for brand-new logins with a randomly generated
  per-session key, persisted via the platform secret store; existing
  sessions are left unencrypted permanently (the same tradeoff Element X
  shipped) since matrix-sdk has no in-place migration API.
- fix(ui): `register_popup()`'d popups (`PopupMenu`, `ComboBox`,
  `DatePickerView`) weren't dismissed by a click into a native text
  field/area that already held OS focus — that click produces no focus
  transition and never reaches canvas hit-testing, so neither existing
  dismiss path (`dispatch_pointer_down`, `request_focus`) ever ran.
  `NativeTextField`/`NativeTextArea` gained a `set_on_pointer_down` hook,
  wired to a redundant `request_focus()` call on every native click,
  reusing `request_focus()`'s existing unconditional popup-dismiss
  check. Also wired up outside-click auto-dismiss for the separate
  `PopupSurfaceHandle::on_dismiss_requested` mechanism (Mention/Slash/
  Shortcode/Gif popups) on GTK, Win32, and macOS — previously only
  functional on Qt, via its app-wide `QEvent` filter.
- refactor(ui): canvas-drawn overlays — even via the second whole-tree
  `paint_overlay()` pass added earlier the same day (below) — can never
  render above native controls (`NativeTextField`/`NativeTextArea`),
  since those are real child HWNDs/views that always paint on top
  regardless of paint order. Migrated `PopupMenu` onto
  `tk::PopupSurfaceHandle` (`Host::make_popup_surface()`), the same
  primitive `tk::ComboBox`'s dropdown already used, so it's a genuine OS
  popup window and z-orders correctly against everything, native
  controls included. Row drawing/hit-testing moved into a new nested
  `MenuList` widget (mirrors `ComboBox::DropdownList`) living in the
  popup surface's own separate tree; `PopupMenu` itself keeps its
  existing `open()`/`close()`/`is_open()`/`on_dismissed`/
  `on_layout_changed`/`items_for_test()` API unchanged.
  `RoomView::active_overlay_panel_()` no longer routes input to its 3
  `PopupMenu`s (there's no hit-testable content left in this tree now
  that clicks land on a separate native window); its
  `on_popup_dismiss()` closes them explicitly instead. Fixed three bugs
  surfaced during the migration: `PopupMenu` never overrode
  `on_popup_dismiss()`, so an outside click silently did nothing instead
  of closing it; the entrance-reveal opacity animation tried to
  self-drive repaints via `MenuList::host()`, which is always null for a
  popup surface's root widget, so it froze at near-zero opacity until
  some other event forced a repaint (removed, matching
  `ComboBox::DropdownList`'s own no-animation precedent); and
  alt-tabbing away left an open popup menu floating over the now-
  background window, fixed by a new `Host::dismiss_active_popup()`
  wired into `ShellBase::notify_window_active_` (already called by all
  four shells on activation change) — also benefits
  `ComboBox`/`DatePickerView` popups for free.
- fix(ui): `PopoutRoomWidget` never force-hid the compose bar's native
  `text_area()` while an overlay (image/video viewer, forward picker,
  confirm dialog) was open above it, unlike `MainAppWidget`'s main
  window, which has done this all along — native child controls always
  paint over canvas-drawn content regardless of logical z-order, so the
  text field kept showing through. Added `compose_text_area_rect()` and
  an `arrange()` override mirroring `MainAppWidget`'s identical existing
  mechanism.
- fix(ui): popping a room out into a secondary window left it fully
  active in the main window too, so it appeared open in both places at
  once. `open_room_in_new_window()` now closes that room's tab first via
  `tab_close()`, and `tab_close()` itself was taught to handle the
  only-open-tab case (which it previously refused to close at all) by
  deselecting to the same "no active room" empty state already used on a
  fresh login, when leaving the last tab's room, and during account
  switch/SDK restart — rather than leaving the room shown as if still
  open. Centralizing this in `tab_close()` means every caller (room-list
  "Open in window", the tab bar's own pop-out gesture) benefits.
- fix(ui): `PopupMenu` previously drew itself during its owner's ordinary
  `paint()`, so z-order was just insertion-tree order — fine while a menu
  stayed within its owner's local bounds, but the new room-list context
  menu (below) could get painted over by the main content pane once it
  needed to extend past the sidebar. Moved drawing into `paint_overlay()`
  (the host's second, whole-tree pass that runs after every widget's
  normal `paint()` has finished) and had `paint()` only self-register via
  `Host::register_popup()`. `arrange()` now always positions/clamps
  against the new `Widget::root_bounds()` helper instead of the
  owner-supplied rect, since an overlay's own owner's local bounds are
  irrelevant to where it can render. Also gives `RoomView`'s three
  `PopupMenu`s click-anywhere-dismiss for free, which they never had
  before.
- feat(ui): added Open in tab / Open in window / Leave room (with
  confirmation) to room-row right-clicks, reusing the shared `PopupMenu`
  widget (extended with separator/disabled-item support) rather than
  per-platform native menus. The open-in items disable when the room is
  already open in that context. Also fixed a pre-existing i18n gap: the
  leave-room confirm dialog's strings (here, and in `RoomView`'s
  equivalent prompt) were never wrapped in `tk::tr()`/`tk::trf()`.

- fix(ui): the Subscribed Packs list (`KnownPacksList`, Settings → Emojis &
  Stickers) reported a fixed 200px `measure()` regardless of the height it
  was actually given, and neither it nor its `SettingsGroup` wrapper opted
  into `tk::LayoutHints::fill_main` — so `ImagePacksSection`'s plain `VBox`
  layout always sized both to their small intrinsic heights instead of the
  page's leftover vertical space, leaving blank space below the list.
  Marked both `fill_main`, mirroring `AboutSection`'s `BrandView`/Storage-
  group split (one flexible child, one capped to its natural size).
- fix(ui): three bugs in the sticker/emoji image-pack editors' shortcode/
  pack-name editing, found and fixed in one pass:
  - App settings' `UserPackEditor` (the personal-pack tile grid) never
    showed an editable field at all when clicking a tile's shortcode
    label — it only carried the *old* rect/text plumbing pattern meant for
    an externally-driven `NativeTextField`
    (`shortcode_edit_rect()`/`set_editing_shortcode_text()`/etc.), but
    nothing had ever wired that up; `ImagePacksSection`, its only host,
    only ever consumed `on_layout_changed`/`on_pending_image_added`. Gave
    `UserPackEditor` a self-owned `tk::TextField`, mirroring
    `ImagePackEditorView`'s already-working pattern (constructed
    conditionally on `host()`, shown/focused/positioned from
    `begin_editing_shortcode_()`/`arrange()`).
  - Room/space settings' `ImagePackEditorView`: the shortcode/pack-name
    field didn't track scrolling the pack list — a wheel scroll only goes
    through `ScrollableBase::on_wheel_scroll()`, which repaints but never
    triggers a relayout, so the field's cached on-screen rect (last
    computed the previous time `arrange()` ran) went stale the moment the
    list scrolled. `ImagePackEditorView::paint()` now re-arranges
    `shortcode_field_`/`pack_name_field_` against the list's live
    `scroll_y_` every frame, mirroring `KnownPacksList::paint()`'s
    identical existing fix for the same wheel-scroll-only-repaints gap.
  - Room/space settings: beginning a shortcode edit could visibly scroll
    the pack list up a few rows. Root cause, confirmed via temporary
    runtime instrumentation rather than guessed: `RoomSettingsView::
    arrange()` and `ImagePackEditorView::arrange()` both opened by calling
    the base `tk::Widget::arrange(lc, bounds)` — whose default
    implementation is not a no-op, it recursively arranges *every child*
    with `bounds` unchanged ("containers override"). Both views already
    arrange every one of their own children explicitly and correctly a few
    lines later, so that base call was pure waste — and actively harmful
    here, since it ran first and handed `ImagePackSectionList` a taller,
    un-inset viewport height before the correct, smaller one arrived a
    moment later; `ImagePackSectionList::clamp_scroll()` only ever lowers
    `scroll_y_`, never restores it, so the bogus first pass permanently
    over-clamped the scroll before the real layout could put it back.
    Replaced the base call with a direct `bounds_ = bounds;` in both
    (matching how `ImagePackSectionList`/`SettingsPage`/`KnownPacksList`
    already do it). The same "calls the base `Widget::arrange` redundantly"
    pattern also exists in several other views (`InviteCard`,
    `RoomMediaView`, `ImageViewerOverlay`, `ThreadView`,
    `UserProfilePanel`, `PinnedBanner`, `RoomInfoPanel`, `CameraWidget`,
    `VideoViewerOverlay`, `AlertDialog`, `ConfirmDialog`, `MainAppWidget`)
    but only manifests visibly when a stateful, clamp-based scroll child is
    involved — left alone pending evidence of an actual bug there.
- fix(tests): `test_weak_self.cpp` (new in the `EnableWeakSelf` refactor
  below) declared its own anonymous-namespace `struct Widget` as a minimal
  lifetime-testing stub, unrelated to `tk::Widget` — which collided with
  `tk::Widget` under this project's Unity build, where multiple `.cpp`
  files' anonymous namespaces merge into one scope per translation unit.
  Broke every other Unity-batched test file that does `using namespace tk;`
  and writes `: public Widget`: ambiguous in `test_tk_widgets.cpp`, and
  silently resolved to the wrong, `host()`-less `Widget` in
  `test_tk_widget_factory.cpp`. Renamed the local stub to `WeakSelfProbe`.
- refactor(ui): replaces ~16 independent ad hoc `std::shared_ptr<bool>
  alive_` + manual `weak_ptr<bool>` capture-and-check patterns (`ShellBase`,
  `RoomPane`, `MessageListView`, `GifController`, `MentionController`,
  `CallOverlayWidget`, `TimelineVideoPlaylist`, `tk::Host`,
  `ScreenPickerWidget`, `LoginView`, GTK4's `MainWindow`, the macOS/WinRT
  location and audio-capture backends) with a single shared mixin,
  `tk::EnableWeakSelf<T>`, exposing `weak_self<U=T>()`, `weak_flag()`,
  `guarded(fn)`, and `invalidate_weak_self()`. `tk::Widget` itself now
  inherits `EnableWeakSelf<Widget>`, replacing its own bespoke
  `self_alive_`/`track<T>()`. Also fixes 3 confirmed unguarded gaps where a
  raw `this` crossed a deferred/async boundary with no lifetime check at
  all: `SettingsController`, `GithubUpdateChecker`, and `ComposeBar`.
  Deliberately left alone, each for a documented reason: `QRGrantView`
  (its `alive_` is a per-call generation token, not an object-lifetime
  flag), `RoomPane`'s `extract_drop_media_` cross-shell pass-through
  (needs a token that outlives `RoomPane` itself), the `atomic<bool>`-based
  video/audio engine notify classes (genuine cross-thread synchronization,
  a different problem), and `ShellBase`'s screen-thumbnail worker (already
  using the safe pattern; `guarded()` can't be called fresh from an
  unprotected worker thread).

#### 2026-07-28

- fix(ui): `poll_presence_once` reports every successful presence poll
  unconditionally, not just actual transitions — with multiple DM
  counterparts polled every 60s, most ticks repeat the same state, but
  `handle_presence_changed_ui_` rebuilt the full room list (a
  space-child-count pass over every room) on every tick regardless. Now
  skips the rebuild when presence state is unchanged.
- feat(ui): reply-quote clicks and other jump-to-message scrolls (search
  results, thread reveal, pinned banners) landed on the target row
  silently, making it easy to lose track of which message you jumped to.
  Reuses the existing row-tint paint pattern and the `just_sent` one-shot
  timer idiom to fade an accent tint in, hold, then fade it out on the
  destination row.
- fix(ui): `BrandView` (the splash screen's animated tesseract) was
  constructed via plain `make_unique()` and handed to `Surface::set_root()`,
  which adopts an already-built widget without ever populating its
  `host_` — `tk::Widget` only captures `host_` from an ambient
  thread-local stack at construction time, via
  `create_widget()`/`create_root_widget()`. So `BrandView::host()` was
  always null and its self-scheduling `post_delayed()` animation loop
  never engaged; any motion seen before was riding on incidental repaints
  from elsewhere, which is why the tesseract froze solid whenever nothing
  else invalidated the view — most visibly throughout the whole
  account-restore window. Fixed on all four platforms by constructing
  `BrandView` via `create_root_widget(surface->host())`. Also found in the
  same investigation: `apply_msc2545_legacy_compat_pref_` (and two
  siblings) synchronously rebuilds the image-pack cache over the network
  despite being assumed non-blocking — moved into the already-backgrounded
  restore/finalize path; `push_room_list_state_` could dereference a
  not-yet-set `client_` during a fast-restore race and crash in
  `trigger_update_check_()` — guarded, with a retry from
  `switch_active_account_impl_` once `client_` is set; and each restored
  account's Tokio runtime is now capped at 2 worker threads instead of
  defaulting to `num_cpus` (32 on a many-core box).
- feat(ui): ports the media-gallery backward-pagination logic (request/
  retry/accumulate against `paginate_media_view_back_async`, paced against
  diff-streaming delivery) from `ShellBase` onto `RoomPane`, so pop-out
  room windows share the same implementation as the main window instead of
  lacking gallery pagination entirely.
- fix(ui): `BrandView`'s splash animation is driven entirely by the host
  event loop, so it freezes whenever the UI thread blocks. `Client::
  start_sync()` blocks on a real Rust-side `tokio::block_on()`
  (sliding-sync/room-list bring-up), and it was being called synchronously
  on the UI thread twice: once per account in
  `ShellBase::finish_restore_accounts_ui_()` during startup restore, and
  again in `finalize_login_()` during interactive add-account/login. Moved
  bridge construction + `start_sync` into the existing background restore
  step (`restore_all_accounts_blocking_()`, already run on `mut_pool_`),
  and split `finalize_login_()` into a blocking half (`mut_pool_`) plus an
  async completion that only does the genuinely UI-thread-only work
  (native notifier install, `AccountManager` mutation). All four platform
  shells now call `finalize_login_async_()` with a completion callback
  instead of blocking inline.
- fix(macos): `alwaysCopiesSampleData = NO` let
  `AVAssetReaderTrackOutput` hand back sample buffers that could alias
  reader-owned/pooled storage. Reading per-frame pixel-format metadata
  from such a buffer went stale for isolated frames, showing up as an
  intermittent R/B channel swap during GIF-strip playback. Keeping the
  (default) `YES` forces an independent copy per sample.
- refactor(ui): `RoomWindowBase` (pop-outs) and `ShellBase` (main window)
  each independently implemented near-identical `RoomView` wiring,
  composer popup handling, SDK send/edit/react/pin operations, and event
  delivery, duplicated across Qt6, GTK4, Win32, and macOS. Introduces
  `RoomPane`, a shared class holding all of that per-room display logic;
  `RoomWindowBase` now wraps a `RoomPane` for its one fixed room, and
  `ShellBase` holds a `main_room_pane_` retargeted on every tab switch.
  `RoomWindowBase` shrinks to genuinely pop-out-only concerns (native
  window/geometry, registry, subscription lifecycle). Along the way,
  fixes several real bugs surfaced by the consolidation and its review:
  pop-out composer popups now auto-dismiss on outside click (never did);
  media sends are async everywhere (the main window no longer blocks the
  UI thread on send, pop-outs no longer fail silently); send-reply/edit/
  topic-save failures now surface a status toast on all platforms
  (previously silent on Win32/pop-outs); Win32's leave-room handler
  cleared the current room on *any* successful leave, not just the one
  being viewed, now matching Qt6/GTK4; `main_room_pane_` is now
  retargeted on session restore and on history-navigate to an
  already-open tab, both previously missed, which could leave outgoing
  operations targeting a stale room; pop-out windows no longer show a
  dead microphone button; local image-encode failures show a toast again
  instead of failing silently; and a relayout-coalescing regression for
  bursts of message updates/removals on the main window was reverted.
  Removed now-redundant duplicate wiring (drop-into-composer, popup
  geometry/hooks, image/video click handlers, room-settings, mention-
  avatar caching, image/video-viewer provider wiring) from all four
  platform shells.

#### 2026-07-27

- refactor(win32): `make_text_field()` has returned `BetterTextField`
  since the BetterText migration; `Win32NativeTextField` was never
  constructed anywhere. Removed it along with its now-orphaned
  `field_by_id()` lookup and `fields_by_id_` map.

## v0.8.16 — 2026-07-27

### Summary

- fix(macos): stop pinning `NSApp.appearance` to a concrete value on every theme apply, which broke System-mode OS dark/light detection and live theme-change reaction; fixed on pop-out windows too
- fix(macos): migrate the main window's `/command` popup onto the shared `SlashCommandController`, closing an MSC4391 parity gap with the pop-out window
- fix(ui): capture the `BrandView` pointer before `set_root()` instead of downcasting afterward, which could yield a stale pointer and crash on the first startup-restore status update
- fix(windows): add `/bigobj` for MSVC to fix a unity-build "too many sections" error
- fix(macos): expose `ShellBase::RestoreResult` to `MacShell` via a `using` declaration so the restore-callback lambda actually resolves
- docs: make the landing page's interactive simulator and marketing sections mobile-friendly
- feat(ui): add a subtle animated spinning tesseract wireframe background in `BrandView`, backed by a new `Canvas::draw_line` primitive on all four backends
- chore(gitignore): scope-ignore Corrosion's probe-crate `Cargo.lock`, un-ignored incidentally when the root lockfile started being tracked
- fix(build,macos): tolerate `ar d` failing on a vendored x86_64 WebRTC archive missing objects the arm64 one has; fix a signature mismatch in the AVFoundation video-decode backend
- fix(qt): preserve alpha in native-menu QSS colors instead of flattening to opaque, which rendered highlighted menu items as black-on-black
- fix(startup): stop freezing the window during account restore — `BrandView` now shows a live status message and spinner instead
- fix(video): self-heal generated video thumbnails evicted from the in-memory cache instead of showing a permanent placeholder icon
- fix(video): fix client-side video-thumbnail generation, persist thumbnails to disk, implement first-frame extraction on Windows via Media Foundation, and fetch only a byte-range prefix instead of the whole video
- feat: implement MSC4391 simplified in-room bot commands — command discovery/autocomplete, a positional argument-entry flow, and structured invocation sending, across all four shells
- feat(ui): add adaptive narrow-window layout — collapse room-list/room-view below 600px, derive a real minimum window width, and collapse header actions into an overflow menu when they don't fit
- fix(ui): hide the profile fields section entirely when the server doesn't support it, instead of showing disabled inputs
- fix(linux): stop Ctrl+C from freezing the app on shutdown; harden shutdown so an in-flight send doesn't wait out the full network timeout
- feat(ui): show all language/pronoun pairs in a tooltip on the user info panel
- fix(qt,windows): theme native context menus (user-info panel, message Copy, sticker save) to follow the app's selected theme
- fix(ci): point `rust-cache` at the actual Cargo workspace root instead of the `sdk` member, so the lockfile participates in the cache key
- fix(cmake,ci): strip stray protoc-plugin objects from the linked WebRTC archive; mirror the macOS Opus static-link fix to the platform build workflow
- fix(ci): stop forcing static Opus on the macOS arm64 packaging job, which duplicated the copy already bundled in `libwebrtc.a`
- fix(client,ui): stop re-fetching the whole profile after a field save, which could silently revert a sibling field
- fix(ui): defer pronoun-editor saves to blur/tab-switch/settings-close instead of every micro-edit, and fix a new row's language defaulting to a raw locale string
- fix(ui): gate the room-header calls button on the user's actual power to send call-member state, not just server/bridge status
- feat(ui): add a multi-language pronoun editor and searchable IANA timezone picker to account settings
- refactor(tk): add a shared native popup-surface primitive (`PopupSurfaceHandle`); migrate `ComboBox` and every compose-bar popup onto it
- feat(sdk,ui): support MSC4247 multi-language pronouns with gendered narration
- fix(ui): show a locally-decoded avatar preview immediately on pick instead of waiting on a thumbnail-cache round trip; defer room-avatar upload to Accept
- feat(ui): merge Join Room and a new Create Room feature into one shared `AddRoomView` modal with a real tabbed header
- fix(ui): stop a popup's own trigger button from dismissing then immediately reopening its popup on the same click
- fix(tk): make popup pickers resize to fit on every filter keystroke, not just incidentally via arrow-key navigation
- fix(tk): stop a stale keyboard-modality flag from drawing a focus ring on a widget that was only ever focused programmatically
- feat(tk): add trackpad momentum (kinetic) scrolling on all four platforms
- fix(tk): stop `ListView`'s pending dirty-range from going stale across inserts/erases, misplacing thread-scrim/search-outline overlays
- feat(ui): polish room list, compose bar, and timeline visuals — stronger active-room highlight, square-icon compose-bar buttons, unified chrome
- fix(ui): remove separator lines between room list rows, add row padding
- fix(ui): show "(edited)" marker on edited Image/File/Video captions, matching the Text/Notice/Emote paths
- feat(ui): rebuild emoji/sticker pickers as in-window widgets, replacing duplicated native-popup-window code per shell; adds an eased hover/fade polish pass
- build(sdk): pin and commit `Cargo.lock`, bump the coupled livekit/libwebrtc/webrtc-sys family to fix an intermittent build break
- feat(compose): support editing Image/File/Video captions via matrix-sdk's `EditedContent::MediaCaption`, preserving the original media instead of clobbering it
- fix(packaging): declare an emoji font as a runtime dependency on Linux (.deb/.rpm/Arch)
- feat(tk): compute Tab traversal order from widget rects (top-to-bottom, left-to-right) instead of insertion order
- fix(tk): gate key-handling widgets on `has_focus()`; give the Appearance theme-picker real keyboard access
- fix(macos): stop the composer losing native first-responder status to any click elsewhere in the window, plus two related focus/UI gaps
- fix(views): stop the recovery-key/passphrase fields in `EncryptionSetupOverlay` losing focus on every repaint; add a same-value native-forward guard to text-field/area visibility
- fix(linux): shut down gracefully on SIGINT/SIGTERM instead of skipping C++ destructors, which could strand a stale OAuth refresh token on disk
- fix(sdk): configure a default `MediaRetentionPolicy` on every client build — the media cache never shrank under the SDK's empty default policy
- feat(stickers): send and render replies on sticker messages
- fix(main-app): scope Tab traversal to `MainAppWidget`-level overlays instead of leaking across them
- refactor(tk): construct every `tk::Widget` subclass exclusively through a Host-aware factory, fixing a release-build-only UB crash along the way
- feat(tk): add a real keyboard-focus system, migrate native text-entry surfaces to self-positioning widgets, and default-focus the composer when nothing else needs attention
- feat(reactions): redesign reaction chips (smaller, fixed-radius, tighter padding) and support mixed text/emoji reaction keys (MSC4027)
- feat(compose): `/location` slash command sends your current OS location as an m.location event immediately, with no confirmation step
- feat(calls): remove the `TESSERACT_ENABLE_CALLS` build flag; MatrixRTC voice/video calls are now permanent and always-on across all four platforms
- fix(tests): fix a link failure in the test executable exposed by calls always being enabled — attach calls-only platform libs to the right archive interface
- feat(settings,views,tk): add a "Developer mode" toggle to Advanced settings, gating a "Copy event source" message-menu item; consolidate three duplicated toast implementations into one
- fix(calls): stop the incoming-call banner reappearing for long-ended calls by filtering stale member events; macOS now hangs up on quit instead of leaving stale server-side state

### Details

#### 2026-07-27

- fix(windows): a unity-build translation unit exceeded MSVC's default
  64k-section object-file limit, failing with `C1128`. Added `/bigobj` to
  the Windows target's compile options.
- fix(ui): `_brandingSurface->set_root(std::make_unique<BrandView>());`
  followed by `_brandingView = static_cast<BrandView*>(_brandingSurface
  ->root());` could yield a `_brandingView` pointer that didn't actually
  point at the freshly-constructed `BrandView` — manifesting as a crash
  inside `BrandView::set_status()`'s `status_layout_.reset()` the first
  time a startup-restore status update fired (deleting a garbage/stale
  `tk::TextLayout*`). Captures the owning `unique_ptr`'s raw pointer
  before moving it into `set_root()` instead of downcasting `root()`
  afterward, so `_brandingView` is guaranteed to alias the instance that
  was actually mounted.
- fix(macos): the main window's `/command` autocomplete popup was still
  driven directly off a bare `SlashCommandEngine`, unlike the pop-out
  window's `SlashCommandController` — so it had no arg-collection/
  validation/send path for MSC4391 bot commands, only built-in commands.
  Migrated it onto `SlashCommandController` (eagerly constructed
  alongside the existing `MentionController`/`GifController`, with the
  same hooks — `show`/`hide`/`repaint`/`room_id`/`client`/
  `clear_composer`/`on_selfie`/`on_location`/`bot_commands` — as the
  pop-out), removing the duplicated bot-command-unaware accept/dismiss
  logic that used to live inline in `showSlashPopupWithSuggestions:`.
  Also fixed `onRoomSelected:` to route through `_slashController->hide()`
  instead of just hiding the raw popup surface on room switch, so
  in-progress bot-command argument state doesn't leak into the next
  room — matching a guard Qt6's `MainWindow.cpp` already has for the
  same reason.
- fix(macos): `-[MainWindowController _applyTheme:]` unconditionally set
  `NSApp.appearance` to a concrete `NSAppearanceNameAqua`/
  `NSAppearanceNameDarkAqua` value on every theme apply, including when
  the resolved preference was `System` — and this ran on the very first
  startup apply, before the KVO observer on `NSApp.effectiveAppearance`
  was even registered. Once `NSApp.appearance` is non-nil, AppKit stops
  deriving `effectiveAppearance` from the OS, so from the first frame of
  every launch the app was frozen at whatever the OS reported at that
  instant and never reacted to subsequent OS light/dark toggles — the
  KVO observer wasn't broken, it was just waiting on a value that no
  longer moved. Now `_applyTheme:` sets `NSApp.appearance = nil` for
  `ThemePreference::System` (letting `effectiveAppearance` resume
  tracking the OS) and only pins a concrete appearance for an explicit
  Light/Dark override. A new `_settingOwnAppearance` guard prevents that
  nil/concrete writeback from recursing into its own KVO callback.
  `MacRoomWindow::apply_theme` (pop-out room windows) gets the same
  nil-for-System treatment for `controller_.window.appearance`.
- fix(calls): the blue incoming-call banner could pop up in a room where a
  call had ended a while ago. Opening/selecting a room upgrades it to full
  sliding-sync timeline tracking (`sync_room_subscriptions`), which can
  redeliver a room's historical `m.call.member`/`m.rtc.member` join event
  from a long-over call through the same `add_event_handler` pipeline as a
  live invitation. Neither `register_msc3401_invitation_handler` nor
  `register_invitation_handler` (`sdk/src/client/rtc/session.rs`) checked
  whether the membership was actually still active before firing
  `on_invitation` — they only skipped an explicit leave event — unlike the
  room-list "active call" icon's `has_active_call` computation
  (`sdk/src/client/mod.rs`), which already filtered via ruma's
  `CallMemberEventContent::active_memberships()` TTL check.
  `register_msc3401_invitation_handler` now uses that same
  `active_memberships(Some(origin_server_ts))` check. The MSC4143 handler's
  `RtcMemberEventContent` has no `expires`/`created_ts` field to check
  against, so it instead cross-references the room's *current* state for
  that state key and skips firing if a leave has since superseded the
  delivered join — a best-effort mitigation that catches historical replay
  of a cleanly-ended call but not a call that was never cleanly left (e.g.
  a crash).

  Separately, and more directly: on macOS, quitting via Cmd+Q
  (`applicationWillTerminate:` → `stopSync`) never called
  `ShellBase::end_call()`, so a call still active at quit time never sent
  its graceful MSC3401/MSC4143 leave — leaving exactly the kind of stale
  server-side state the above now has to filter out. `stopSync` now calls
  `_shell->end_call()` first (a safe no-op when no call is active), which
  covers both app quit and normal window close since both funnel through
  it. Windows, Qt6, and GTK4 were checked and don't have this gap: each
  destroys its `MainWindow`/`ShellBase`-derived object deterministically at
  quit (stack-local in Windows/Qt6's `main`, or a `unique_ptr` destructed
  when `main()` returns after `g_application_run()` on GTK4), which already
  cascades into `call_session_`'s destructor and a graceful hangup.

#### 2026-07-26

- fix(video): client-side video-thumbnail generation for an `m.video` event
  with no server-supplied thumbnail (`ShellBase::generate_video_thumbnail_`)
  had two independent bugs that could leave a video showing only the
  play-button placeholder indefinitely.

  First, `views::make_row_data` always fills `MessageRowData::thumbnail`
  with either the real server thumbnail or a `"thumb::" + event_id`
  sentinel key when there isn't one, so the `if (row.thumbnail)` checks in
  `ShellBase::ensure_row_media_(const views::MessageRowData&, bool)` (the
  lazy scroll-into-view fetch) and `reveal_media_fetch_` (the user-reveal
  path) always took the "fetch existing thumbnail" branch — which tried to
  fetch the non-mxc sentinel as if it were real media, failed, and never
  reached the generator. Only the initial-prefetch-window path (which reads
  the real `VideoEvent::thumbnail` directly) worked correctly. A new
  `MessageRowData::video_has_server_thumbnail` flag now distinguishes a real
  thumbnail from the sentinel so both fixed call sites gate correctly.

  Second, generated thumbnails were kept only in the in-memory
  `image_cache_` (a bounded, TTL-evicting `PixmapCache`) — never persisted
  to `media_disk_cache_` like every other media type — so once evicted, a
  thumbnail was gone until the video happened to re-enter one of the
  prefetch/reveal paths above, which itself required a room switch or
  scroll. `generate_video_thumbnail_` is now a concrete `ShellBase` method
  that checks the disk cache before ever touching the network; each shell
  implements a smaller `extract_video_first_frame_jpeg_` that only produces
  encoded bytes, with `ShellBase` owning the disk/memory-cache plumbing via
  a new `decode_and_cache_video_thumbnail_` helper.

  Implemented the previously-stubbed Windows path using the existing Media
  Foundation frame decoder (`ui/windows/tk/video_decode_mf.cpp`, now capped
  via a new `max_frames` parameter shared with the GIF-strip decoder) and
  the existing WIC JPEG-encode recipe from the selfie-capture path — the
  "Win32 has no GStreamer/AVFoundation pipeline" comment it replaced was
  stale.

  Added `Client::fetch_source_prefix_async` (a raw authenticated HTTP Range
  GET on the Rust side, bypassing `matrix_sdk::Media::get_media_content`
  entirely since it has no ranged-GET support, with AES-CTR partial decrypt
  for encrypted sources) so all four platforms try a 2 MiB prefix — usually
  enough to decode frame zero of a "fast start" MP4/WebM — before falling
  back to a full download.

  The blank video-card placeholder (no thumbnail, blurhash, or live frame
  yet) now shows a generously-sized Lucide `video` icon instead of a
  floating play button implying a preview that isn't there.

- fix(video): even with the above fixes, a generated thumbnail evicted from
  `image_cache_` (30 s TTL / 64 MiB budget) while a room stayed open and
  idle — no scroll, no room switch, not even a repaint trigger beyond a
  plain minimize/restore — never came back. `paint_video_card` looks up a
  video's thumbnail through the same generic `image_provider_` callback
  used for every real image/sticker/video source; on a miss, that
  callback's fallback assumed any miss meant real fetchable media and
  called `ensure_media_image_`, which always failed for the non-mxc
  `"thumb::"` sentinel and put it into exponential backoff, while the
  actually-correct action (re-running `generate_video_thumbnail_`, which
  would hit the disk cache from the fix above almost instantly) never ran.
  Both the main-window and pop-out-window `image_provider_` callbacks now
  recognize the `"thumb::"` prefix and skip the bogus re-fetch;
  `paint_video_card` gains a dedicated `MessageListView::
  on_video_thumbnail_needed` callback for this exact miss case, wired
  through a new `ShellBase::request_video_thumbnail_` helper that also
  replaces three duplicated copies of the in-flight-dedup +
  `generate_video_thumbnail_` call.

- fix(startup): `restore_all_accounts_()` ran synchronously on the UI
  thread, blocking on `Client::restore_session()`'s SQLite/crypto-store
  open for every stored account with no message pump running in between
  — the window appeared but stayed unresponsive until it returned. Split
  into a state-free blocking half (movable to a worker thread) and a
  UI-thread finish half (native bridge/notifier construction and
  `AccountManager` mutation that aren't safe off-thread), and route
  startup through a new async orchestrator on all four shells. `BrandView`
  now shows a live "Restoring session…" status and spinner during the
  restore instead of a silent freeze.
- fix(qt): `build_menu_qss()`'s `hex()` helper formatted palette colors as
  opaque `#RRGGBB`, dropping alpha. `subtle_hover` is the one color
  defined with real alpha (a translucent tint everywhere else it's
  alpha-blended via `canvas.fill_rect`); stripped to opaque black in the
  light theme, it made the highlighted item in the user-info panel,
  message Copy, and sticker-save menus render as black text on a black
  background. Qt Style Sheets accept `rgba()` with 0-255 alpha directly,
  so emit that instead.
- fix(build,macos): the x86_64 release build's vendored `libwebrtc.a`
  (livekit's per-arch zip for the same webrtc-51ef663 tag) doesn't bundle
  `cppgen_plugin.o`/`protozero_plugin.o`/`main.o` the way the arm64
  artifact does, and Apple's `ar d` hard-errors on a missing member. Made
  the strip step tolerate that instead of failing the build. Separately,
  `ui/macos/tk/video_decode_av.mm` still implemented the pre-`max_frames`
  `decode_video_frames()` signature from `video_decode.h`, leaving it out
  of sync with the Windows/GStreamer backends and producing an undefined
  symbol at link time — unrelated to the `ar` fix above.
- chore(gitignore): removing the blanket `Cargo.lock` rule (to commit the
  root lockfile) incidentally un-ignored Corrosion's `required_libs`
  lockfile too — it's just regenerated by Cargo on every configure for
  Corrosion's `required_libs` probe crate, not something meant to be
  tracked. Re-scoped the ignore to that path specifically.
- feat(ui): adds a faint, continuously-rotating 4D hypercube wireframe
  behind the icon/name/version stack on `BrandView` (the idle "no room
  open" splash, pre-login startup splash, and Settings About section).
  Adds a real `Canvas::draw_line` primitive (implemented across
  D2D/QPainter/Cairo/CoreGraphics) since `tk::Canvas` had no line-stroke
  primitive at all, plus a pure, independently-testable
  `tesseract_wireframe_edges()` geometry helper (16 vertices, 32 edges,
  double-plane rotation + double perspective projection). Self-throttles
  to ~14fps via `Host::post_delayed` and gates on `visible_in_tree()` so
  the perpetual animation doesn't burn CPU while `BrandView` sits idle
  for long stretches. Rotates in the XZ+YW planes rather than XY+ZW:
  pairing X and Y together would rotate both screen axes as a single
  rigid in-plane spin (reads as a flat clock-hand spin); pairing each
  screen axis with a depth axis makes vertices visibly grow/shrink as
  they tumble through the projection instead.
- docs: adapt the landing page's interactive simulator to the app's
  narrow-window behavior — switch between full-width room-list and
  conversation panes below 600px, add back navigation, and collapse room
  actions into an overflow menu. Constrain the simulator and all
  landing-page sections to Chrome's visual viewport during device
  emulation, including the fixed GitHub/theme controls, so mobile layouts
  never require horizontal scrolling. Also tightens mobile typography,
  spacing, cards, popovers, and footer layout.
- fix(macos): `RestoreResult` is declared `protected` in `ShellBase`;
  `MacShell` needed a `using` declaration to make it accessible from
  `MainWindowController.mm`, same as the other protected members already
  re-exposed there.
- fix(macos): the previous fix exposed `ShellBase::RestoreResult` to
  `MacShell` via a using-declaration, but `beginLogin`'s restore-callback
  lambda parameter still named `tesseract::ShellBase::RestoreResult`
  explicitly, bypassing the using-declaration and referencing the
  protected base member directly. Naming it via `MacShell::RestoreResult`
  resolves through the now-public alias.

#### 2026-07-25

- feat: adds discovery of MSC4391 `m.bot.command_description` state
  events, merged into the existing `/command` autocomplete with
  built-in-command precedence and per-bot disambiguation, plus a
  lightweight positional argument-entry flow (hint row, type coercion,
  validation-with-feedback) that sends structured `m.bot.command`
  invocations via a new `Client::send_bot_command`.
  `sdk/src/bot_commands.rs` handles schema parsing/validation,
  stable/unstable merge, and joined-sender filtering; the FFI/C++
  client layer discovers commands via room state (custom event types
  aren't in sliding sync's `required_state`, so this reuses the
  image-pack `GET /state` pattern) through `Client::list_room_bot_commands`
  / `send_bot_command` / `match_bot_command_arguments` and a new
  `IEventHandler::on_bot_commands_updated`. `SlashCommandEngine`/
  `Controller`/`Popup` are extended for bot-command discovery, argument
  hints, and send, wired into all four shells — Qt6/GTK4 fully verified
  locally; Win32 mirrors the same pattern but is unverified (no Windows
  toolchain here); AppKit's pop-out window has full parity, but its main
  window keeps bot commands out of its popup since it predates this
  feature and drives its popup off a bare `SlashCommandEngine` rather
  than `SlashCommandController`. Adds 23 new Rust unit tests and 26 new
  Catch2 cases (schema parsing, FFI conversion, positional matching,
  coercion/validation), plus extended `SlashCommandEngine`
  precedence/merge coverage.

#### 2026-07-24

- fix(ui): Pronouns/Timezone/Bio previously stayed visible with labels
  shown but inputs disabled whenever MSC4133 support/capability was
  absent. The whole block is now hidden until server info confirms
  support, matching `ServerSection`'s existing hide-until-known pattern.
- feat(ui): collapses the room-list/room-view split into a single pane
  below a 600px breakpoint (back button + Escape to return to the
  list), plus the follow-up refinements that fell out of testing it
  narrow: a real minimum window width (~312px) derived from the compose
  bar's own button footprint, replacing macOS's hardcoded 720px floor
  and adding matching enforcement to Win32/Qt6/GTK4, which had none;
  `RoomHeader`'s action buttons collapse into a "more" overflow menu
  (reusing `PopupMenu`) when they don't fit at the current width,
  instead of colliding with the avatar/name, owned by `RoomView` (not
  `RoomHeader`) so it paints after the message list/compose bar instead
  of getting overdrawn by them; fixes `tk::Label` never rebuilding its
  cached text layout when only `arrange()` (not `measure()`) is called
  with a new width, a pre-existing bug that froze the room name/topic
  ellipsis regardless of resize; and preserves scroll position across a
  width-driven `MessageListView` resize by arming the existing
  row-anchor mechanism for that case too, so re-wrapped rows don't read
  as the timeline pushing down.

#### 2026-07-23

- fix(ci): `audiopus_sys`'s `build.rs` checks the `OPUS_STATIC`/
  `LIBOPUS_STATIC` env vars before its "dynamic" Cargo feature branch,
  not after — so this job's `OPUS_STATIC=1` (added before livekit/
  webrtc-sys existed) silently overrode the "dynamic" feature added for
  macOS, forcing `audiopus_sys` to embed its own static Opus alongside
  the copy already bundled in webrtc-sys's `libwebrtc.a`. Two
  independently-built copies of the same codec in one `force_load`'d
  archive is exactly what Xcode 15+'s ld-prime rejects as duplicate
  symbols. The x86_64 job had `OPUS_STATIC=1` removed for this same
  reason previously, but the arm64 job was never updated to match, and
  macOS packaging only runs on version tags, so it hadn't been
  exercised with calls in the build until now.
- fix(cmake,ci): livekit-webrtc's bundled `libwebrtc.a` carries
  host-side build tools from WebRTC's own build that were never meant
  to ship — Perfetto's protozero code-generator plugins
  (`cppgen_plugin.o`, `protozero_plugin.o`) and protobuf's own `protoc`
  compiler frontend (`main.o`). Each defines its own `main()`, and none
  are ever called at runtime. `WHOLE_ARCHIVE` linking (needed on
  macOS/Linux so the Rust cxx bridge's FFI symbols survive single-pass
  archive resolution) force-loads every member of the archive regardless
  of whether anything references it, so these three unrelated `main()`s
  collide; Apple's linker hard-errors on the duplicate under
  `-force_load`, where GNU ld and MSVC would just pick the first
  definition. `CMake`'s `LINK_GROUP RESCAN` was investigated as a
  structural alternative to `WHOLE_ARCHIVE`, but it maps to
  `--start-group`/`--end-group`, which Apple's linker doesn't implement
  — not viable here; stripping the known-bad objects post-build is the
  narrower, lower-risk fix. Also mirrors the `OPUS_STATIC=1` removal
  (already applied to `package.yml`'s macos-arm64 job above) into
  `build-platform.yml`'s copy of the same job — the two workflows
  duplicate job bodies intentionally, and this one was missed.
- fix(ci): `Swatinem/rust-cache`'s `workspaces:` input was set to
  `sdk -> ../build/...` in every job across both workflow files, but
  `sdk/` is a *member* of the Cargo workspace, not its root. The action
  resolves `Cargo.lock` via a literal `path.join(workspace.root,
  "Cargo.lock")` with no walk-up, so it was looking for a nonexistent
  `sdk/Cargo.lock` and silently skipping the whole lockfile-hashing step
  — the one file that should most affect cache-key invalidation (the
  actual resolved dependency graph, ~700 packages) never contributed to
  the key, falling back to hashing just `sdk/Cargo.toml` instead
  (confirmed via a CI log line: "Lockfiles considered: sdk/Cargo.toml").
  Points every job at the checkout root instead, with target paths
  adjusted to be relative to it.
- fix(qt,windows): the user-info panel menu, message Copy menu, and
  sticker save menu are still built as genuinely native popups (`QMenu`
  on Qt6, `HMENU` on Windows) rather than through the shared
  `PopupSurfaceHandle` mechanism, so `tk::Widget::apply_theme()`'s tree
  walk never reaches them — when the in-app theme differed from the OS
  theme, these menus kept rendering in the OS's colors instead of the
  app's. Qt6 gains `tk::qt6::build_menu_qss()`, applied to all three
  `QMenu`s; Windows wires the standard `uxtheme.dll`
  `SetPreferredAppMode`/`FlushMenuThemes` ordinal calls into
  `win32::theme::set_mode()`, which covers all native `HMENU` popups
  process-wide with no per-callsite changes needed. GTK4 and macOS
  already propagate the selected theme to native menus app-wide (global
  `GtkSettings` dark-theme flag, `NSApp.appearance`), so no changes
  needed there.
- feat(ui): `UserProfilePanel` already picked the pronoun entry matching
  the app's current locale for the Pronouns row; hovering it now shows a
  tooltip listing every configured language/pronoun pair when more than
  one is set.
- fix(linux): the Qt6 shell's SIGINT/SIGTERM self-pipe socketpair was
  blocking. Its drain loop reads until `read()` returns `<= 0`, but on a
  blocking socket the second `read()` (after draining the one byte the
  signal handler wrote) just hangs forever waiting for another byte
  that never comes — so `app.quit()` was never reached and the app
  appeared to freeze. Fixed by creating the socketpair with
  `SOCK_NONBLOCK` so the drain loop actually terminates via `EAGAIN`
  (confirmed against a live backtrace of a hung process). Also fixes
  the GTK4 shell, where `install_graceful_shutdown_signal_handlers()`
  was defined but never called from `main()` — Ctrl+C there never
  routed through graceful shutdown at all. Additionally hardens the
  shutdown path itself: splits a lock-free `Client::request_stop()` out
  of `stop_sync()` so the session flush and stop signal can run
  immediately instead of queuing behind `stop_sync()`'s exclusive FFI
  lock, and makes the SDK's blocking network sends (message, edit,
  reply, react, redact, attachments, receipts) cancellable via the
  shutdown signal so a Ctrl+C that lands mid-send no longer waits out
  the full network timeout.

#### 2026-07-22

- fix(client,ui): `ShellBase::handle_profile_field_result_ui_` used to
  unconditionally re-fetch the whole extended profile after any single
  field save succeeded, then overwrite the entire cached
  `own_extended_profile_` (and the Account settings widgets) with the
  response. The GET (`/v3/profile`, the stable endpoint) and the
  PUT/DELETE (the unstable MSC4133 path) are different,
  independently-propagating endpoints, so that re-fetch wasn't guaranteed
  to observe the write that had just landed — a stale response could
  silently blank out a sibling field in the UI (most visibly the
  timezone), and since `own_extended_profile_` is also what repopulates
  the widgets when Settings is reopened, the same staleness could
  resurface later in the same session even without a fresh save. Adds
  `ExtendedProfile::apply_field(key, value_json)` (`client.h`/`client.cpp`),
  which decodes a single field's own just-written wire value — tz's plain
  string/null, biography's `m.text`-wrapped body, pronouns' raw array —
  directly, reusing the existing `nlohmann::json` helpers already in
  `client.cpp`. `handle_profile_field_change_` now records `{key,
  value_json}` per `request_id` in a new `pending_profile_field_writes_`
  map before firing the write, and `handle_profile_field_result_ui_`
  applies it via `apply_field` on success instead of re-fetching —
  trusting a successful write rather than re-asking the server to confirm
  it.
- fix(ui): `PronounsEditor` used to PUT the whole `io.fsky.nyx.pronouns`
  field the instant any single edit completed — picking a language from
  the dropdown or pressing Enter in the summary field each fired an
  immediate save, and a summary edited but never Enter-submitted was
  silently never saved at all. Edits now only stage into `entries_`
  locally; a new `flush()` re-syncs each row's live widget text/value back
  into `entries_` (so an un-submitted summary edit is never lost), diffs
  the resulting complete-entries subset against the last-saved snapshot,
  and saves only if something actually changed. `flush()` fires when a row
  field loses focus (via a new `tk::SearchablePicker::set_on_focus_changed`
  passthrough alongside its existing dropdown-collapse-on-blur), when the
  Account tab is switched away from, and when Settings closes via the Back
  button (`SettingsView`'s single shared `on_close` handler, so all four
  shells get this for free). Row removal still saves immediately, since
  it's a complete, atomic action rather than an in-progress edit. Also
  fixes a newly-added row defaulting its language to the raw UI/gettext
  locale string (e.g. `"es_MX"`) instead of a BCP-47 primary subtag, which
  failed to resolve to a display name in `LanguagePicker`'s exact-match
  lookup.
- fix(ui): the room-header calls button was shown whenever the server
  advertised MatrixRTC support and the room wasn't bridged, regardless of
  whether the current user's power level actually allowed sending the
  `org.matrix.msc3401.call.member` state event that both starting and
  joining a call require — so a user without permission saw a button that
  would just fail. Adds `Client::can_start_call_in_room` (mirroring the
  existing `can_pin_in_room`), backed by a new
  `ClientFfi::can_start_call_in_room` in `sdk/src/client/rtc_ffi.rs` that
  reads cached `m.room.power_levels` with no network round-trip, and folds
  it into a new `ShellBase::update_call_btn_visibility_()` helper that
  replaces the three duplicated visibility-recomputation call sites in
  `push_rooms_()`, `handle_server_info_async_ready_ui_()`, and
  `after_active_room_changed_()`. The button stays visible for a user
  already in the call even if permission is revoked mid-call, so they can
  still hang up.
- feat(ui): Account settings' pronouns field becomes a repeatable-row
  `PronounsEditor` (language picker + summary text + remove button per
  row, "+ Add language" below, capped at 8 rows) so a user can register
  more than one language's pronouns, matching MSC4247's multi-entry shape.
  Each row is grouped into a rounded card with a thin divider between its
  language and summary fields so the two independently-editable fields
  read as distinct controls rather than blurring together. The language
  field is a new `LanguagePicker`, a searchable BCP-47 dropdown backed by
  a new `bcp47_languages.h` table (code + English display name), showing
  the resolved language name once committed rather than its raw code. The
  free-text Timezone field is replaced by the same searchable-picker UX: a
  new `TimezonePicker` backed by `iana_timezones.h`, generated from this
  system's real tzdata (`/usr/share/zoneinfo/zone1970.tab`, IANA's own
  canonical "primary zones" list) instead of hand-typed, so only a valid
  IANA zone id can ever be saved. `LanguagePicker` and `TimezonePicker`
  share the bulk of their logic — editable field, native popup, ranked
  filter, commit-on-exact-match, keyboard nav — factored into a new
  generic `tk::SearchablePicker` base widget
  (`ui/shared/tk/searchable_picker.{h,cpp}`); each leaf class supplies
  only its own data table via `entry_count_`/`match_rank_`/`entry_key_`/
  `entry_label_`/`entry_display_`.
- refactor(tk): a canvas-drawn popup (`Host::register_popup()` +
  `Widget::paint_overlay()` — the old `ComboBox`/dropdown pattern) can
  never reliably occlude a native `TextField`/`TextArea` overlay it
  happens to be positioned near, since a native control always composites
  above its own canvas parent's painted content regardless of tk-level
  paint order, on every backend. `MentionPopup`, `SlashCommandPopup`,
  `ShortcodePopup`, and the Gif popup already worked around this by
  hand-rolling a genuinely separate native popup surface per platform (a
  topmost child HWND on Win32, an `NSPanel` on macOS, a sibling `QWidget`
  on Qt6, a `GtkPopover` on GTK4), duplicated per popup type, per shell.
  Generalizes that proven pattern into one shared `tk::Host` primitive,
  `PopupSurfaceHandle::make_popup_surface()`, with a `PopupPlacement` enum
  for "prefer above the anchor" vs. "prefer below," implemented once per
  backend, and migrates every popup onto it — `ComboBox` plus the four
  compose-bar popups in every platform shell's `RoomWindow`/`MainWindow`
  — replacing roughly 150–300 lines of duplicated HWND/`NSPanel`/`QWidget`/
  `GtkPopover` construction and anchoring code per popup type with calls
  into the shared primitive. Also drops `ComboBox::set_popup_clip()` (no
  longer needed, since a real native popup window doesn't need clipping
  to a scrollable ancestor's canvas bounds) and its call sites across the
  settings pages.
- feat(sdk,ui): `m.pronouns` (MSC4247) now carries a list of
  language-tagged entries — `{language, summary, grammatical_gender?}` —
  instead of a single flattened string. `sdk/src/client/profile_fields.rs`'s
  `parse_pronouns` returns a `Vec<PronounEntry>` (reading either the
  stable `m.pronouns` or unstable `io.fsky.nyx.pronouns` key, plain-string
  values kept as a single entry with an empty `language` for
  future-compat) and the FFI's extended-profile JSON changed `"pronouns"`
  from a bare string to an array to match. On the C++ side,
  membership-narration text (`MessageListView::membership_expanded_phrase`'s
  `KnockRetracted` case and `membership_summary_phrase`'s singleton-group
  case) now resolves the acting user's declared `grammatical_gender` to
  the correct possessive pronoun via a new `pronoun_utils.h`
  (`select_pronoun_entry_for_locale` picks the entry matching the app's
  current locale — exact tag, then BCP-47 primary-subtag, then
  first-as-fallback; `possessive_pronoun_for_gender` maps
  `"feminine"`/`"inanimate"`/anything-else to `"her"`/`"its"`/`"their"`).
  `ShellBase::request_member_pronoun_ui_` lazily fetches and caches a
  user's pronoun the first time a narration row actually needs it (never
  a room-wide preload), deduping concurrent requests per user_id via
  `member_gender_inflight_` and fanning the resolved word out to every
  currently-open `MessageListView` (main window and pop-outs) via
  `update_member_pronoun`, mirroring the existing not-room-scoped fan-out
  pattern used for media-ready notifications. The cache is cleared on
  account switch/logout alongside the other per-account caches.

#### 2026-07-21

- fix(ui): `AvatarEditControl` only ever resolved its displayed image via
  a pure thumbnail-cache peek keyed by `mxc://`, which always misses for a
  file the user just picked — so the control silently fell back to
  showing initials until the settings dialog was reopened. Adds a
  `local_preview_`, decoded off-thread and shown immediately, independent
  of any server round trip. For room settings this also corrects a
  contract violation: avatar upload was firing at pick time instead of
  being deferred to Accept like every other field, so Cancel could leave
  an orphaned upload sitting on the server. The picked bytes are now
  staged locally (mirroring image-pack tiles' own pending-upload pattern)
  and only actually uploaded inside `apply_room_settings_` at commit time.
- feat(ui): Join Room previously wrapped `JoinRoomView` in a separate
  native dialog/window/sheet per platform shell, each duplicating its own
  worker-thread dispatch and generation-counter bookkeeping. Converts it
  to a shared overlay mounted once in `MainAppWidget` (like
  `ForwardRoomPicker`) and adds the previously-missing Create Room feature
  end to end — a Rust SDK `create_room` call, its `cxx` bridge, a `Client`
  API entry point, and a new `CreateRoomView` — combined with
  `JoinRoomView` into one `AddRoomView` modal via a proper reusable
  `tk::TabView` widget (Tab-focusable, arrow-key switching, a real focus
  ring, actual tab styling) instead of hand-painted toggle buttons. Also
  fixes several issues found along the way: an avatar-not-fetched gap for
  unfamiliar rooms, a wheel-passthrough on the modal, a room description
  overflowing its card, an 8192px text-centring backend quirk, and a
  `Host::dispatch_key_down` bug that showed a stray keyboard-focus ring
  after submitting a native text field via Enter.
- fix(ui): `Host::dispatch_pointer_down()` and `Host::request_focus()`
  each independently treat a click landing outside a registered popup as
  reason to dismiss it — including a click on the very button that opened
  it, since that button's own rect never overlaps the popup's bounds. The
  button's `on_click` then fires on that same gesture and reopens the
  popup, producing a visible close/reopen flicker. Buttons hit both
  checks: `dispatch_pointer_down()`'s own popup-dismiss logic, and (since
  `Button::focusable()`/`focus_on_click()` default to `true`) the
  `request_focus(pressed)` call it makes right after. `register_popup()`
  now takes an optional trigger widget exempted from both checks, so the
  trigger's own click handler decides what happens instead — wired up for
  the emoji/sticker picker buttons in `RoomView`, which now leave their
  picker open on a reclick, and for `RoomHeader`'s calendar button, whose
  existing already-open-closes-it check (previously dead, due to the same
  ordering bug) now actually runs.
- fix(tk): `QuickSwitcher`, `ForwardRoomPicker`, and `MessageSearchView`
  all size their popup card in `arrange()` from the live filtered-result
  count, but their on-changed handlers only ever called
  `host()->request_repaint()` — a redraw that reuses the prior
  `arrange()` pass's geometry — never a fresh `measure()`/`arrange()`. The
  popup stayed the old size until Up/Down arrow navigation incidentally
  triggered a shell-side relayout as a side effect of moving the
  selection. Adds a new `Host::request_relayout()` primitive, implemented
  per platform backend via each one's existing internal `relayout()`, and
  switches all three views' filter/result-changed call sites onto it.
- fix(tk): `Host::request_focus()` now clears `focus_visible_` whenever
  focus lands on a different widget, unless the call came from
  Tab/Shift-Tab traversal (`advance_focus_` reasserts it right after).
  Previously any prior keypress left `focus_visible_` true, so a later
  programmatic `focus()` call elsewhere — e.g. `RoomView` re-focusing the
  compose bar after picking a room from the quick switcher — incorrectly
  inherited a focus ring it never earned via Tab.

#### 2026-07-20

- feat(tk): every scrollable view applied wheel deltas as an instant,
  synchronous offset with no easing, and none of the four platform hosts
  distinguished a continuous trackpad gesture from a discrete mouse-wheel
  notch, so trackpad scrolling never coasted after fingers lifted. Adds a
  headless `tk::KineticScroller` (velocity estimate + idle-gap gesture-end
  detection + exponential decay) wired into `ScrollableBase` (covering
  `ListView`/`GridView`/`ListPopupBase`/`ScreenPickerWidget` and their
  subclasses) and by hand into `SettingsPage`/`KnownPacksList`. Threads a
  new `is_touchpad` flag through the wheel dispatch chain, detected per
  platform: `hasPreciseScrollingDeltas` (macOS), a non-null `pixelDelta`
  (Qt6), `GDK_SCROLL_UNIT_SURFACE` after dropping GTK's DISCRETE-only
  scroll flag (GTK4, also fixing a pre-existing px-scaling bug on
  touchpad deltas), and the `MI_WP_SIGNATURE` message-extra-info tag
  (Win32, which has no native touchpad signal at all). Also fixes two
  bugs found via manual Qt6 testing: Qt's zero-delta gesture-begin/end
  marker events were being classified as mouse-wheel notches and wiping
  in-progress gesture tracking, and the original 90ms
  idle-gap-before-coasting produced a visible dead pause before the
  resolving step moved anything.
- fix(tk): `ListView::insert_row`/`erase_row` splice a 0-height
  placeholder for the mutated row and record it via absolute `[dirty_lo_,
  dirty_hi_)` bounds for the next rebuild to remeasure. A later
  insert/erase before that rebuild ran shifted every row at or after it
  without adjusting those stored bounds, so a spliced placeholder could
  shift outside the now-stale range and never get remeasured, leaving it
  stuck at height 0 forever — since `paint_row` still draws its full
  content regardless, that row rendered on top of the next one, which
  starts at the same Y. Shifts the pending bounds by the same displacement
  on every insert/erase so they keep naming the same rows. Also fixes
  `ListView::row_world_rect()` to include `content_top_pad_()`, which
  `paint()`/`index_at()` already apply — it was misplacing the thread-dim
  scrim cutout and search-match outline onto the row above their target
  whenever a bottom-anchored room is shorter than the viewport.
- feat(ui): a room-list/timeline visual polish pass, done in two steps.
  First, the active room's highlight got a stronger accent tint plus a
  left-edge accent bar, room rows gained more left/right outer padding,
  the compose bar's send button moved inside the capsule alongside
  emoji/sticker/mic (all four padded to read as square icons), the
  timeline background was unified with the room-header chrome (removing
  the hairline between timeline and compose bar), `UserInfo`'s avatar was
  enlarged, and `docs/index.html`'s landing-page simulator was updated to
  match. The left-edge accent bar was then refined to match the
  `docs/index.html` reference (`box-shadow: inset 3px 0 0 0 var(--accent)`)
  in `RoomListView`: flood the highlight with accent, then punch out
  everything past a 3px inset with a same-radius rounded rect, so the
  remaining sliver tapers through the row's rounded corners instead of
  sitting as a flat bar.
- fix(ui): removed the separator lines between room list rows and added
  row padding in `RoomListView`, an earlier pass ahead of the broader
  visual-polish work above.
- fix(ui): Image/File/Video caption rendering in `MessageListView` never
  checked `is_edited`, unlike the Text/Notice/Emote paths, so a caption
  edit took effect but the message list gave no visual indication it had
  happened. Adds the same `kEditedBadgeGap` + muted "(edited)" small-text
  badge to all three media kinds' measure and paint paths.
- feat(ui): rebuilds the emoji/sticker pickers to host via
  `Host::register_popup()` — the same in-window mechanism `DatePickerView`
  already used — instead of each platform shell wrapping them in a native
  popup window (Qt6 `QFrame(Qt::Popup)`, GTK4 `GtkPopover`, Win32
  `Win32PickerPopup`, macOS `NSPanel`). Removes roughly 4x duplicated
  window-management code and fixes a pre-existing bug where Win32's
  picker had no outside-click/Escape dismiss at all. Along the way:
  `Host::dispatch_pointer_down/move/wheel` now route through the
  recursive `Widget` dispatch so a popup with real children
  (`TabbedGridPicker`'s search field/grid) receives input correctly;
  `TabbedGridPicker` gains `on_popup_dismiss()` so an outside click
  reaches `RoomView`'s dismiss handling, and `Host::request_focus()`
  dismisses an open popup when focus lands outside it (catches a click on
  the composer's native text area, which bypasses canvas hit-testing
  entirely); both popup-dismiss sites reset the tracked popup before
  invoking its dismiss callback to avoid reentrant recursion when the
  callback itself moves focus; the search overlay now follows the
  picker's own visibility instead of staying shown after dismiss;
  `MessageListView`'s map-pan hit-test on location rows no longer
  swallows clicks on the row's hover action pill, which was overlaying
  the map thumbnail and turning react-button clicks into browser opens;
  and `Host::show_tooltip()` gained a `from_popup` bypass since its "no
  tooltip while a popup is open" guard was also suppressing
  `TabbedGridPicker`'s own grid-cell shortcode tooltip now that the
  picker itself is the registered popup. Also finishes the hover/fade
  visual-polish pass: a proper eased `FloatTween`/`Animator`
  (`tk/animator.h`) backs hover and popup transitions, `Canvas` gained
  `push_opacity()`/`pop_opacity()` for fade-in, and the earlier
  drop-shadow elevation primitive was removed in favor of these simpler,
  cheaper fades.

#### 2026-07-19

- build(sdk): cargo builds were intermittently failing to compile
  livekit 0.7.49 against its own livekit-datatrack dependency
  (`dt::EncryptionError`/`dt::DecryptionError` referenced as bare enum
  values that no longer exist in that shape) — a real bug in that livekit
  release, not fixed by bumping livekit-datatrack alone. Fixed by bumping
  the whole coupled family together: livekit 0.7.49 → 0.7.53, libwebrtc
  0.3.38 → 0.3.42, webrtc-sys 0.3.35 → 0.3.39 (moving the existing exact
  pin, kept for webrtc-sys's history of incompatible patch releases, to
  match). `Cargo.lock` was previously gitignored, relying on the
  webrtc-sys exact pin alone to keep the resolver off known-bad versions;
  untracking it meant every fresh checkout re-resolved the full graph and
  could drift onto an untested combination. Committing it makes the whole
  verified dependency set reproducible, not just the one pair with a known
  history. Verified with a fully clean rebuild of both linux-debug and
  linux-release (1287/1287 tests passing on each).
- feat(compose): editing was gated to `Kind::Text` in two places (the
  hover pencil button and the "press Up to edit last message" shortcut),
  and even if that gate were lifted, `send_edit` always rebuilt the event
  as a plain `m.text` replacement, which would have destroyed the media
  content. Adds a dedicated `send_caption_edit` path using matrix-sdk's
  already-vendored `EditedContent::MediaCaption`, which preserves the
  original media content and patches only the caption (an empty caption
  removes it). Editable kinds are Image/File/Video, since those are the
  only ones that currently render a caption line at all (Audio/Voice
  cards show only duration/waveform, so wiring up editing there would let
  a user edit text that's never visible before or after — left as a
  separate gap). Threads an `is_caption` bool from
  `MessageListView::on_edit_requested` through `ComposeBar`'s edit state,
  `RoomView`, and into all four platform shells plus `RoomWindowBase`
  (secondary windows), so submit routes to `send_caption_edit` instead of
  `send_edit`.
- fix(packaging): Tesseract doesn't bundle an emoji font, and
  Debian/Arch don't install one by default, so emoji glyphs could
  silently fail to render. Depends on the Arch virtual package
  `emoji-font` (provided by `noto-fonts-emoji`), and on the concrete
  `fonts-noto-color-emoji` / `google-noto-color-emoji-fonts` packages for
  Debian and Fedora/RPM, across both the manual `debian/` packaging and
  the CPack-driven .deb/.rpm built in CI.

#### 2026-07-17

- feat(settings,views,tk): adds a "Developer" group with an "Enable
  developer mode" checkbox to Advanced settings (off by default,
  persisted like every other Advanced toggle, wired through all 4 shells
  via a new `ShellBase::handle_developer_mode_toggle_`). Gated on that
  flag, adds "Copy event source" to the message overflow menu, mirroring
  Element's "View Source": copies the event's raw, pretty-printed JSON to
  the clipboard via a new synchronous, local-cache-only
  `Client::get_event_source(room_id, event_id)` FFI call (mirrors
  `load_prefs`'s "no network roundtrip" shape) that reads the event's
  `original_json()` straight out of the room's already-loaded
  matrix-sdk-ui timeline. Also consolidates toast notifications ("Copied
  to clipboard") into one global mechanism instead of three
  near-duplicate per-view implementations: `tk::Host` gains
  `show_toast()`/`paint_toast_overlay()` following the same precedent as
  its tooltip and focus-ring systems (a generation-guarded auto-hide
  timer, one line added to each of the 4 platform backends' paint
  routines, reachable from any widget via `host()`). The prior
  `views::Toast` widget (hand-rolled separately by `ImageViewerOverlay`
  and `RoomSettingsView`) is replaced by a plain paint-only `tk::Toast`
  owned and painted directly by `Host`. Removing the per-view toast
  wiring exposed `RoomWindowBase::post_delayed_` and
  `SpaceRootView::set_post_delayed()` as fully dead pure-forwarding
  methods; both are removed along with their per-shell overrides.
- feat(calls): MatrixRTC voice/video calls (LiveKit/libwebrtc) are now a
  permanent, always-on part of the build on all four platforms instead of
  an opt-in CMake flag. Removes the `TESSERACT_ENABLE_CALLS` option and
  `TESSERACT_CALLS_ENABLED` macro, the calls Cargo feature
  (livekit/rustls/hkdf/base64ct/rand/webrtc-sys are now plain
  dependencies), and every `#ifdef`/`#[cfg]` gate across `client/`,
  `ui/shared/`, and the four platform shells. Updates `docs/BUILD.md`,
  `README.md`, and `FEATURES.md` to describe calls as always-on and drops
  the stale Windows-unsupported note.
- fix(tests): with calls always enabled (previous commit),
  `libtesseract_sdk_ffi.a` now bundles libwebrtc's platform integration
  code (e.g. the X11 screen-capture object `shared_x_display.o`), which
  needs symbols like `XTestQueryExtension`/`XTestGrabControl` from
  `libXtst`. GNU ld resolves undefined symbols in a single left-to-right
  pass, so a library providing those symbols must be positioned at or
  after the archive that needs them. The Windows/Linux/macOS blocks in
  the calls section had attached their platform libraries
  (msdmo/wmcodecdspuuid/etc., libXtst, Foundation/AppKit/AudioToolbox) to
  `tesseract_sdk_bridge_cxx`'s `PUBLIC` interface instead of the Rust
  archive's own interface — CMake inserts a target's usage requirements
  immediately after that target's own position, so this split the
  `WHOLE_ARCHIVE` group at `tesseract_sdk_bridge_cxx` and left
  `libXtst.so` (etc.) positioned before `libtesseract_sdk_ffi.a` on the
  link line regardless of how the group was declared. Fixed by attaching
  all three blocks to `tesseract_sdk_ffi-static`'s `INTERFACE` instead,
  matching the pre-existing (and correct) pattern already used for the
  Apple frameworks and Opus library earlier in the same file.
- feat(tk): `collect_focus_order()` previously did a pure pre-order DFS in
  `add_child()` insertion order, relying on the coincidence that `VBox`/
  `HBox` build their `children_` list in the same order they lay children
  out visually. Any widget positioned via explicit rects instead
  (`Stack`-based grids, pickers, programmatically reordered children) got
  Tab order that didn't match what's on screen. Each node's immediate
  children are now snapshotted and stable-sorted into reading order
  (top-to-bottom rows, left-to-right within a row) before recursing, using
  a row-overlap comparator rather than a naive `(y, x)` tuple sort — two
  rects count as the same row if their vertical extents overlap at all, so
  a row of differently-sized widgets (e.g. an `HBox` with
  `Cross::Center`/`End` alignment) still sorts by `x` instead of letting a
  small `y` difference take priority. `stable_sort` keeps not-yet-arranged
  or genuinely same-rect (`Stack`) children in insertion order as a
  deterministic tiebreak. Pointer/key dispatch and paint order are
  untouched; only Tab/Shift-Tab traversal is affected.
- fix(tk): `Host::dispatch_key_down` falls back to broadcasting an
  unconsumed key to every visible widget in the tree whenever the
  actually-focused widget doesn't want it. `ComboBox`, `Button`,
  `CheckButton`, `SwitchButton`, `ListView`, `GridView`, and `TabBar` all
  implemented generic-key handling (Enter/Space/arrows) keyed only on
  `enabled()`/adapter presence, not `has_focus()` — so an unfocused
  instance of any of them elsewhere in the tree would silently react to a
  stray key meant for whatever actually had focus (e.g. an unrelated
  collapsed `ComboBox` popping open, or a background `RoomListView` row
  moving its own selection). Gated all of them on `has_focus()`;
  `MainAppWidget`'s root-level shortcut handler is deliberately left alone
  since that's the legitimate use of the same broadcast fallback (global
  shortcuts should fire regardless of focus). Also, `AppearanceSection`'s
  `ThemePicker` (the three-way theme radio row) never opted into the
  keyboard-focus system at all — no `focusable()`/`on_key_down` override,
  so Tab silently skipped over it. Added both, with Left/Right cycling the
  selection the same way `TabBar`/`SideTabView` already do, plus a
  tightened `paint_own_focus_ring()` on both `ThemePicker` and
  `SideTabView` so the ring traces just the buttons/sidebar column instead
  of the whole row/view.
- fix(macos): AppKit reassigns first responder to a clicked view before
  `-mouseDown:` even runs, whenever that view's `-acceptsFirstResponder` is
  `YES` — `TKSurfaceView`'s always was, so any click on the room list, user
  info panel, or timeline silently resigned the compose box's native
  `NSTextView` first, ahead of any of our own dispatch logic. Rejects the
  auto-grab in `-acceptsFirstResponder` itself (checked before AppKit
  touches the old first responder at all) when the tk-focused widget
  already holds real native focus, mirroring why Qt needs `Qt::TabFocus`
  instead of its default `Qt::ClickFocus`. Also reorders `-mouseDown:` to
  dispatch before conditionally grabbing, adds the macOS
  `Host::claim_native_focus_container_` override so Tab-driven focus onto
  a plain widget still has somewhere to land, and fixes
  `NSTextViewNative`'s `set_focused(false)` to hand first-responder back to
  the surface like `NSTextFieldNative` already does. Also: refocuses the
  compose box after declining an incoming call banner (its decline button
  legitimately took focus on click, then the banner vanished with nothing
  to hand focus back to), and guards macOS's account-picker popup with the
  same `accounts().size() < 2` check the other three backends already
  have, so a left-click on the user info panel is a no-op for
  single-account setups instead of opening the picker unconditionally.
- fix(views): `EncryptionSetupOverlay::paint()` unconditionally hid both
  native text fields at the top of every paint pass and reshowed only the
  active one — a genuine hide-then-reshow round trip within one frame. On
  Qt, hiding a widget that currently holds real keyboard focus silently
  clears that focus and never restores it on the reshow, so clicking into
  the recovery-key field during a fresh Recover-mode login made it
  immediately unfocusable (and the cursor flickered between an I-beam and
  a pointer as the native control toggled hidden/shown). `paint()` now
  only hides the field that isn't staying active for the current step.
  Also adds a same-value guard to `tk::TextField`/`TextArea::set_visible()`
  so redundant native show/hide calls never reach the backend at all — a
  general hardening that doesn't by itself fix this bug (the two calls
  here are genuine transitions, not repeats) but protects other "hide
  everything, reshow the active one" call sites from lesser variants of
  the same footgun.
- fix(linux): Ctrl+C (or `kill`) previously killed the process outright,
  skipping every C++ destructor — including the one that flushes the Rust
  SDK's session/token state to disk. If a background OAuth token refresh
  had just completed but not yet persisted, the next launch restored a
  stale, already-superseded refresh token; the homeserver rejected it, and
  Tesseract's own unrecoverable-auth-error handler wiped the local
  account. Routes SIGINT/SIGTERM through the normal graceful-quit path
  instead, so `main()`'s stack unwinds and every `Client` (and its
  `ClientFfi::Drop`) runs to completion: Qt uses the standard self-pipe +
  `QSocketNotifier` trick (signal handlers can't safely call Qt API
  directly), GTK uses `g_unix_signal_add`, which GLib already defers to
  the main loop.
- fix(sdk): `Media::clean()` (called from `clear_caches()`) was a silent
  no-op under the SDK's default empty policy, so the media cache never
  shrank on "Clear all caches" and grew unbounded otherwise. Configures
  the SDK's own sensible default (400 MiB cache / 20 MiB per file / 60-day
  expiry) once per account; it persists in `matrix-sdk-media.sqlite3` so
  later client builds don't reconfigure it.
- feat(compose): `/location` wires the `tk::LocationProvider` OS-geolocation
  abstraction (CoreLocation/WinRT `Geolocator`/GeoClue2, added earlier but
  left unwired) to the existing `Client::send_location` m.location sender.
  Follows the `/selfie` argless-command pattern: accepting it from the
  composer popup clears the composer and fetches a one-shot location fix
  immediately, showing a transient "Fetching your location…" status
  message while it's in flight and a specific error (permission denied,
  unavailable, timeout) if it fails. No confirmation step — matches the
  existing maps-link-paste-to-location behavior. Wired in both main
  windows and pop-out room windows on all four shells; the latter closes a
  pre-existing gap where `/selfie` itself was a silent no-op from every
  popout. Also wraps all 12 slash-command descriptions (the 11 pre-existing
  ones plus `/location`) in `tk::tr()`, since none were previously
  localized.

#### 2026-07-16

- feat(stickers): selecting a sticker while the compose bar has an active
  reply now attaches an `m.in_reply_to` relation (mirroring
  `send_reply`/`send_image`) and clears the reply banner afterward, via
  new `ShellBase::send_sticker_`/`RoomWindowBase::send_sticker_` helpers
  shared by all 8 platform call sites. Also fixes sticker timeline rows
  never rendering the replied-to quote block: the sticker branch in
  `timeline_convert.rs` returned early before reaching the
  `m.in_reply_to` extraction shared by text messages, so
  `in_reply_to_id` and friends stayed empty even for stickers sent as
  genuine replies. Extracted that lookup into `extract_in_reply_to()` and
  called it from both paths.
- fix(main-app): `RoomView` already re-syncs the host's Tab/Shift-Tab
  focus scope every `paint()` to whichever of its own nested panels (room
  settings, room info, user profile, ...) is open, but `MainAppWidget`
  never did the equivalent for the overlays it owns directly — image
  viewer, video viewer, confirm dialog, quick switcher, message search,
  forward-room picker, encryption setup, QR grant. With no scope set,
  `next_focusable()` fell back to a whole-window walk, so Tab kept
  cycling through `RoomHeader` and other widgets underneath any of these
  while they were open. Added `MainAppWidget::active_transient_overlay_()`,
  mirroring the existing `dismiss_top_transient_()` priority ordering, and
  calls it from `paint()` after the child paint pass. Added a regression
  test that opens the image viewer over a shown room and drives Tab,
  confirming focus never reaches `RoomHeader`'s search button — verified
  against a manually reverted version of the fix: fails (3/10 iterations)
  without it, passes with it.
- refactor(tk): every `tk::Widget` subclass across `ui/shared/tk`,
  `ui/shared/views`, and all four platform shells is now built exclusively
  via `tk::create_widget()`/`tk::create_root_widget()`, instead of
  threading a `tk::Host*`/`tk::Host&` constructor parameter (or, for ~25
  view classes, an ad hoc cached member) down through every layer by hand.
  Widget constructors are now protected and friend the factory via
  `TK_WIDGET_FACTORY_FRIEND`, so `host()` is valid from the first line of
  any constructor with no parameter plumbing and no way to construct one
  outside the factory. The first implementation pre-poked `Widget::host_`
  directly into a widget's raw memory before placement-new ran, to make
  `host()` available before the constructor body executed — undefined
  behavior per `[basic.life]` (writing to a subobject of an object whose
  lifetime hasn't started), and GCC's `-O3` proved it in practice:
  interprocedural scalar-replacement found the store unobservable and
  deleted it along with the parameter carrying it, so every widget got a
  garbage `host_` in release builds, crashing on first use (`LoginView`'s
  `TextField`, on startup). Replaced with a thread-local stack of pending
  `Host*` values: `create_widget()`/`create_root_widget()` push the real
  host immediately before invoking the real constructor and pop it after
  (RAII, exception-safe); `Widget`'s own constructor reads the top of the
  stack via ordinary member-initialization — no write ever happens to an
  object before its lifetime begins, so there's no UB left for an
  optimizer to exploit. Verified via disassembly of the fixed release
  binary and a full debug+release test run (1258 tests, both linux-debug
  and linux-release `-O3 -DNDEBUG`). Folded the factory into `widget.h`
  itself and deleted the separate `widget_factory.h`. Windows/macOS call
  sites were updated mechanically and are believed correct but not
  locally compiled.
- feat(tk): adds a real keyboard-focus system to `tk::Widget`/`Host` and
  unifies native text-field/canvas-widget focus handling, then migrates
  every native text-entry surface (`JoinRoomView`/`MainAppWidget`, picker
  search fields, account settings, `QuickSwitcher`/`MessageSearchView`/
  `ForwardRoomPicker`/`RoomSearchBar`, and finally `ComposeBar`/
  `RoomInfoPanel`/`RoomSettingsView`/`ImagePackEditorView`'s
  `NativeTextArea`) from shell-polled overlays to self-positioning
  `tk::TextField`/`tk::TextArea` widgets living directly in the widget
  tree; the now-fully-dead `NativeOverlayRegistry` mechanism is removed.
  The focus ring only renders after keyboard-driven navigation, not after
  a mouse click, mirroring the web `:focus-visible` pattern —
  `Host::focus_visible_` is set true at the two real keyboard entry
  points (`dispatch_key_down` for any key, and `advance_focus_`) and false
  on any mouse click. Adds a default-focus policy on top: the compose box
  is now focused whenever nothing else needs attention —
  `RoomView::set_room()` focuses the composer on a genuine room switch
  (covers app startup too), and a click on empty canvas space redirects
  to the composer instead of clearing focus to nothing. The underlying
  "click anywhere blurs focus" default is inverted: only a click that
  claims nothing anywhere in the tree blurs the previously-focused
  control now, replacing ~40 scattered "refocus the compose box after X"
  call sites across every shell. `QuickSwitcher`/`MessageSearchView`/
  `ForwardRoomPicker`'s own search fields get the same
  deferred-focus-on-open treatment, plus a fix for a bug where none of the
  three ever requested a repaint after the native field's own `on_changed`
  callback updated the filtered results. Two more focus-system gaps got
  fixed along the way: `focusable()` (Tab-reachable) and "does an
  ordinary click grab focus" were conflated in one flag, split into a new
  `Widget::focus_on_click()` (`tk::ListView` grew
  `set_focus_on_click(false)` for `RoomListView`'s row-click case); and
  `Host::request_focus()` didn't ensure anything held real native OS
  keyboard focus once the newly tk-focused widget had no native control of
  its own — added `Host::claim_native_focus_container_()`, with a Qt
  `Surface::event()` override so Qt's own `Key_Tab`/`Key_Backtab`
  interception for `focusNextPrevChild()` doesn't silently bypass
  `Host::dispatch_key_down`. Also gives the compose text field its own
  focus-ring shape (`Widget::paint_own_focus_ring()`), moves the room
  media gallery (`RoomMediaView`) from a `MainAppWidget`/
  `PopoutRoomWidget`-level overlay into a `RoomView`-owned child (fixing
  its Tab-scoping and a stale-room-on-switch bug for free), and unifies
  `RoomView`'s overlay-panel arrange()/paint() handling into one list both
  walk. Includes four follow-up fixes for regressions the migration left
  behind, including a `SideTabView` tab-switch-then-relayout
  visibility race and Tab/Shift-Tab leaking into `RoomHeader`'s buttons
  while a room modal was open (fixed via new
  `Host::set_focus_scope()`/`clear_focus_scope()`).

#### 2026-07-14

- feat(reactions): reaction pills are now a smaller, rectangular-ish shape
  (24px tall, fixed 6px corner radius instead of fully rounded, tighter
  horizontal padding via the new `Settings::reaction_chip_pad_x`) instead
  of sharing geometry with the hover action-icon toolbar and
  receipt-overflow pill, which now use their own fixed constants and keep
  their previous look unchanged. Reaction keys aren't always emoji
  (MSC4027/plain-text reactions), so the glyph is now segmented into emoji
  vs. text runs (reusing the message body's `segment_emoji_runs`) and
  drawn as separate layouts: emoji stay the reference size
  (`FontRole::ReactionEmoji`), text renders proportionally smaller (new
  `FontRole::ReactionText`, = `ReactionEmoji` × 4/5) and is vertically
  centred against the reference emoji's box. Also fixes single-glyph
  reactions rendering left-shifted when the pill's minimum-width floor
  exceeds the content width, by centering the content block in the pill
  instead of left-anchoring it at the padding. The composer's "+react"
  affordance now uses a real Lucide plus icon instead of a plain "+"
  glyph, matching the other hover-toolbar icons.

## v0.8.15 — 2026-07-14

### Summary

- fix(win32): fix a use-after-free in native text field/area destruction — `Host::areas_by_id_` never erased a control's entry on destruction, so `set_theme()` could iterate a dangling pointer
- fix(cache): bound or prune six unbounded caches found in a memory-usage audit (Rust media-fetched/backoff tables, five `ShellBase` maps, per-platform animated-image frame decode, Windows emoji-bitmap cache)
- fix(tk): harden `clear_children()`/`remove_child()` against reentrant/self-destroying widget callbacks via weak tracking and deferred subtree destruction
- fix(windows): update vendored BetterText, fixing the password field's masking dot showing the wrong glyph
- feat(login): add legacy username/password login (`m.login.password`) for self-hosted homeservers without an OIDC/MAS provider, behind a new build flag (default on)
- feat(ui): dispatch file drop and drag-hover through the widget tree instead of a flat per-Surface callback, so each drop target claims and highlights its own drop zone; fixes native text fields swallowing file drags before the Surface saw them
- fix(login): hide the homeserver field's drawn border once the password form is showing
- feat(compose): show the full slash-command list on no match instead of hiding the popup, and add scrolling so commands past the old 8-row cap are reachable
- Update vendored BetterText from upstream (adds per-range text styling used by the emoji-sizing change below, plus document-model fixes)
- feat(emoji): render bigger emoji (matching message-row sizing) in the composer, live as-you-type, and in the room list's last-message preview
- fix(room-header): bound topic-link clicks to the topic's own rect, so a click on the room name or avatar can no longer resolve to the topic's hyperlink
- feat(tk): let multiple `FormLayout`s share one label-column width via a new `FormLayoutGroup`, fixing misaligned combo boxes across the Room Settings → Permissions tab
- fix(macos): stop the composer's inline-emoji resize from corrupting glyph layout — a just-typed emoji could end up with a zero advance width until a later edit forced a relayout
- fix(macos): keep room-list preview text anchored to a fixed baseline when its emoji renders bigger, instead of the whole line drifting down

### Details

#### 2026-07-14

- fix(win32): `Host::areas_by_id_` registered every `BetterTextField`/
  `BetterTextArea` on creation but never removed the entry on destruction —
  a repeatedly opened/closed transient control (search bar, quick
  switcher, ...) left a dangling pointer behind, and `Host::set_theme()`
  iterates the whole map on every theme change, so the first light/dark
  toggle after any such control closed was a use-after-free.
  `Win32TextAreaBase` now takes an `on_destroyed` callback wired by
  `make_text_field()`/`make_text_area()` right after registration, with the
  erased id captured by value at that point rather than re-derived via the
  virtual `ctrl_id()` from inside the destructor (calling a virtual after
  the most-derived part of the object has already unwound is undefined
  behavior). Also reordered `Host`'s private members so the id-registry
  maps outlive `root_`'s own teardown during `~Host()` — with the old
  declaration order, `areas_by_id_` would have been destroyed before
  `root_`'s subtree teardown fired the new erase callbacks, introducing a
  second use-after-destruction bug. `fields_by_id_` and the
  `Win32NativeTextField`/`Win32NativeTextArea`/`Win32RichEditArea` classes
  it was meant for are dead code (never instantiated anywhere) and were
  left untouched. Windows-only; unverified in this environment (no MSVC
  toolchain, and the MinGW cross-compile preset fails earlier, in
  `third_party/bettertext`'s DirectWrite headers, unrelated to this
  change) — pending an on-platform build/test.
- fix(cache): a memory-usage audit surveyed every in-memory/on-disk cache's
  eviction policy and found six independent unbounded-growth cases, each
  fixed with the smallest mechanism proportionate to its actual risk: the
  Rust `sdk_media_fetched` "already fetched" hint (replaced the unbounded
  `HashSet<String>` with `MediaFetchedCache`, a FIFO-capped 4096-entry
  membership set — purely a soft-latency hint, so an evicted key just costs
  one slower gated re-fetch, never wrong behavior); the `media_backoff`/
  `room_summary_backoff` SQLite tables (gained the same 30-day TTL sweep
  `room_summary_cache` already had, via a new
  `prune_stale_backoff_and_cache_rows()` — neither table previously had any
  cap or expiry for a URL/room that's simply never retried again); five
  `ShellBase` maps (`url_previews_`, `url_preview_data_`,
  `url_preview_in_flight_`, `blurhash_attempted_`, `tile_fetch_failed_`)
  wired into all three existing per-account teardown checkpoints
  (`switch_active_account_impl_`, `logout_active_account_impl_`,
  `clear_all_caches_`) that every structurally similar map already uses —
  these five were simply never added; `last_sent_receipt_`, now erased
  alongside `pagination_` when a room ages out of the warm-subscription LRU
  in `prune_warm_subscriptions_()`; `reply_details_requested_`, capped
  (2000 entries, full clear on overflow, mirroring `voice_bytes_cache_`'s
  existing cap) since it's event_id-keyed and can't be room-pruned the same
  way; and animated-image frame decoding on Windows (D2D), macOS
  (CoreGraphics), and Qt6, which had no frame-count ceiling — capped at 200
  frames each, matching GTK's existing `canvas_cairo.cpp` decoder. Also
  capped Windows' `emoji_bitmap_cache_` (256 entries, full clear on
  overflow) — previously only cleared on D3D device-loss `rebind()`. 9 new
  unit tests (5 Rust `MediaFetchedCache`, 4 Rust backoff-sweep). Verified
  via the linux-debug preset (Qt6 + GTK4): full C++ suite (1171 tests) and
  Rust suite (383 tests) pass. The Windows (`canvas_d2d.cpp`) and macOS
  (`canvas_cg.cpp`) changes mirror the compiled/verified Qt6/GTK4 pattern
  exactly but could not be compiled on this machine.
- fix(tk): building on 5bf6137's notify-before-free fix, hardened
  `clear_children()`/`remove_child()` against two more subtle lifetime
  hazards. `Host`'s tracked widget references (`pressed_widget_`,
  `hovered_btn_`, `hovered_widget_`, `drag_hovered_widget_`, `popup_`,
  `pending_popup_`) are now `weak_ptr` instead of raw pointers, via a new
  `Widget::self_alive_` + `tk::track()` helper — a stale reference is safe
  to detect via `.lock()` no matter when the underlying widget is actually
  destroyed, making the old manual `on_subtree_removing()` nulling
  unnecessary (deleted). Actual destruction of a removed subtree is now
  deferred to the next event-loop turn via a new `RootWidget` class (the
  literal top of every surface's tree, inserted by `Host::set_root()`,
  which knows its owning `Host` and calls `Host::queue_for_deletion()`
  directly) — this lets a widget's own callback (e.g. a `CheckButton::
  on_change` that rebuilds its own parent) safely run to completion
  without freeing its own `std::function` mid-invocation. macOS's
  `subtree_removed_during_dispatch_` workaround, which existed for exactly
  this reentrancy hazard, is now dead code and was removed. Verified on
  Qt6/GTK4 (full test suite, plus 2 new regression tests covering deferred
  destruction and self-removal from within a callback); Win32/macOS mirror
  the same pattern but weren't build-verified in this environment.
- fix(login): `LoginView::paint()` only null-checked `hs_field_lbl_` before
  drawing the homeserver field's rounded-rect background/border, unlike the
  username/password blocks right below it, which correctly gate on
  `->visible()` too — so switching from the OAuth form to the password form
  hid the native homeserver field but kept painting its border every frame.
  Added the missing `visible()` check.
- feat(compose): the slash-command popup hid itself entirely once the typed
  prefix matched nothing, and separately hard-capped suggestions at 8 rows,
  silently dropping `/gif` and `/selfie` from the unfiltered list whenever
  more than 8 commands existed. Decoupled the engine's filtering cap from
  the popup's display cap: `ListPopupBase` (shared by the Mention,
  Shortcode, and SlashCommand popups) now scrolls its row list via
  `tk::ScrollableBase` instead of just clamping to a fixed visible-row
  count, and `SlashCommandController` falls back to the full command list
  instead of hiding when nothing matches the typed prefix. New
  `test_tk_slash_command_popup.cpp` covers the >8-row scroll, wheel
  scrolling, and out-of-viewport `set_selected_index`/pointer-accept paths.
- Pulled in upstream BetterText changes: a public per-range
  `BetterTextSetTextStyle` API (used by the composer emoji-sizing change
  below to size just the emoji runs within a text control), plus several
  document-model fixes and expanded document-model tests.
- feat(emoji): extends the existing message-row inline-emoji treatment to
  the two places that still rendered emoji at plain body size: the
  composer bar, live as-you-type on all four platforms, and the room
  list's last-message preview. Composer sizing is backend-specific — GTK
  via a `GtkTextTag`, Qt via `QTextCharFormat` under `QSignalBlocker`,
  macOS via `NSTextStorageDelegate`, Win32 via BetterText's new per-range
  `BetterTextSetTextStyle` — driven by a shared `segment_emoji_runs()`
  helper extracted from `MessageListView` into `html_spans`. Fixed two
  bugs found while wiring this up: Qt's `replace_range()` (used by the
  shortcode popup to insert a picked emoji) ran signal-blocked and so never
  triggered the resize pass, and both Qt and Win32 measured the composer's
  height before resizing its emoji, causing the composer to visibly jump
  one keystroke late. Switching the room-list preview from `build_text` to
  `build_rich_text` (needed for per-run sizing) exposed that
  `build_rich_text` never implemented single-line ellipsis truncation on
  Qt or GTK (unlike `build_text`), nor hard-break folding on any backend —
  long or multi-line previews would have overflowed the row instead of
  truncating. Added the missing truncation to Qt's `build_rich_text`, the
  missing `pango_layout_set_ellipsize` call to GTK's, and hard-break
  folding in `RoomListView`; macOS/Windows already truncated native
  rich text correctly. New `test_html_spans.cpp` and
  `test_room_list_preview_emoji.cpp`.
- fix(room-header): `on_pointer_up` called `topic_layout_->link_at()` for
  any click landing anywhere in the header without first checking it fell
  inside `topic_rect_`. Qt's `FuzzyHit` (and macOS's unbounded
  nearest-line search) resolve to the closest character regardless of
  distance, so clicking the room name or avatar could still open the
  topic's link. Added the same `rect_contains` guard already used by
  `RoomInfoPanel`/`JoinRoomView`.
- feat(tk): the Room Settings → Permissions tab has four independent
  `FormLayout`s, one per `SettingsGroup` box (Default Role, Messages,
  Membership, Advanced), each sizing its label column to only its own
  rows — so the combo boxes in different groups started at different
  horizontal offsets instead of lining up. New `FormLayoutGroup` lets any
  number of `FormLayout`s register with a shared owner and computes the
  label-column width as the max across every registered member instead of
  just its own rows; `FormLayout::set_label_group()` opts a form in (and
  safely unregisters on destruction/reassignment). `RoomPermissionsSection`
  now owns one `FormLayoutGroup` and passes it to all four of its forms.
- fix(macos): the composer emoji-sizing change (above) reapplied the
  `InlineEmoji` font size from an `NSTextStorageDelegate` callback, which
  mutated `NSTextStorage`'s permanent attributes while that same edit's own
  `processEditingForTextStorage` cycle was still unwinding — racing the
  edit's pending layout-manager notification and leaving the just-typed
  emoji glyph with a corrupted (zero) advance width, present in the buffer
  but invisible until a later edit forced a relayout. Moved the reformat
  onto `NSLayoutManager`'s temporary-attributes API (Apple's documented
  mechanism for overlaying a visual attribute onto text as it's edited),
  applied from `-textDidChange:` after the edit's layout has fully settled,
  removing the `NSTextStorageDelegate` and its recursion guard entirely.
- fix(macos): the room-list preview's switch to `build_rich_text` (above)
  exposed that macOS's `CTLayout` measured a single-line-elided layout's
  height from only the first character's font, ignoring any later, taller
  run — but the real CoreText draw call positions the shared baseline from
  the line's true typographic ascent, which *does* grow with an oversized
  emoji, so the reported metrics silently disagreed with what was actually
  drawn and the baseline (dragging the surrounding text with it) drifted
  down whenever a row's preview contained emoji. Fixed `CTLayout` to
  measure and expose the real per-content ascent for the single-line-elided
  path (building the truncated line eagerly instead of guessing from the
  first character's font); the full-box-height `ascent()` behavior used
  elsewhere (e.g. reaction chips) is untouched. `RoomListView.cpp` now
  anchors the preview baseline at the fixed spot a plain, emoji-free line
  would occupy — using a cached reference layout of the same style/trim —
  instead of centering by the emoji-inflated height, so regular text no
  longer moves and an oversized emoji grows from that fixed baseline,
  clipped to the row's bottom half if needed.

#### 2026-07-13

- fix(windows): pulled a BetterText upstream fix where the password
  field's masking character was written as a literal `L'•'` wide-char
  literal in `ComposedDisplayText` (both the plain-text and IME-composition
  masking paths) — depending on the source file's encoding as seen by the
  compiler, that literal doesn't reliably resolve to U+2022 BULLET, so the
  password field could render the wrong glyph instead of dots. Replaced
  with the explicit `L'•'` escape in both places.
- feat(login): adds `m.login.password` as a fallback login path for
  self-hosted homeservers without an OIDC/MAS provider, gated behind a new
  build-time `TESSERACT_ENABLE_LEGACY_LOGIN` flag (default `ON`, modeled on
  `TESSERACT_ENABLE_CALLS`). A new shared `build_configured_client()`
  de-duplicates OAuth/native client setup; session storage becomes a tagged
  `SessionEnvelope{OAuth, Native}` so `restore_session`/`export_session`/
  `logout` all branch on one JSON shape, with a hand-written deserializer so
  pre-existing (untagged) `session.json` files from before this change
  still restore correctly as legacy OAuth sessions. New `password_login`
  module + `legacy_login_ffi` shim, plus a homeserver capability probe
  (`GET /_matrix/client/v3/login`) feeding `LoginView`'s auto-detect.
  `Client::login_password` + `DiscoveryResult::supports_password` on the
  C++ side, gated behind `TESSERACT_LEGACY_LOGIN_ENABLED`. `LoginView`
  gains a two-step flow: a "Sign in with password" button appears under
  the OAuth button once the homeserver is confirmed to support it,
  switching to a dedicated username/password screen with a Back link,
  reusing the existing `arm_pending_login_`/`finalize_login_` completion
  path. ROADMAP.md item closed out. GTK4/Qt6 build-verified (1163 ctest
  passing, both `TESSERACT_ENABLE_LEGACY_LOGIN=ON` and a from-scratch
  `=OFF` configuration); Windows/macOS builds, and a real end-to-end test
  against a self-hosted Synapse with no OIDC/MAS configured — including
  the refresh-token behavior on a server without MSC2918 support — have
  since been verified on all platforms.
- feat(ui): replaced the flat per-Surface `FileDropHandler` callback with
  `tk::Widget` virtuals (`on_file_drop`/`dispatch_file_drop`) mirroring the
  existing pointer-event dispatch shape, so `RoomView`,
  `ImagePackEditorView`, and `UserPackEditor` each claim drops on their own
  instead of shells manually checking hand-rolled rect accessors. Replaced
  the old whole-surface "Drop to attach" overlay with the same claim-based
  shape for hover feedback (`on_drag_hover`/`dispatch_drag_hover`), so each
  drop target paints its own localized highlight (compose bar, the specific
  hovered pack section, the personal pack grid) instead of one overlay
  covering the entire window regardless of what would actually accept the
  drop. Also fixes the native compose text field swallowing file drags
  before the Surface ever saw them (inserting the dropped file's path as
  text instead of attaching it) on Qt6 and macOS, and on GTK4 by moving the
  drop target from the drawing area to the shared `GtkOverlay` ancestor in
  the capture phase. Windows needed no equivalent fix: BetterText's edit
  control is an unregistered child HWND, and Win32's OLE drag-drop already
  walks up to the nearest registered ancestor (the Surface) by contract.
  New `tests/cpp/test_tk_host_file_drop.cpp` plus coverage added to the
  image-pack-editor/room-settings/room-view/settings-view test suites.
  Verified on Linux (GTK4 + Qt6, full test suite) and confirmed working
  on-platform on all four platforms (compose bar, room editor, personal
  pack editor, drag-hover highlight).

## v0.8.14 — 2026-07-12

### Summary

- fix(views): wire drag-drop into the personal image pack editor in Settings, which never had file-drop wired on its own native surface
- fix(views): drop the unimplemented "paste to add" hint from the image pack tile placeholder
- fix(ui): stop the sticker right-click save menu from leaking through room overlays (settings/info/profile panels) via stale hit-test geometry
- feat(views): show `:shortcode:` tooltips for inline custom emoji hovered in the timeline, matching the emoji/sticker picker grids
- fix(windows): stop the emoji/sticker picker's shortcode tooltip from freezing every animation in the app while visible — the tooltip refresh now only repaints when its text/anchor actually changed
- fix(macos): implement inline-image box reservation in the CoreText canvas backend, fixing custom MSC2545 emoji not rendering inline in the timeline at all on macOS
- feat(image-packs): surface MSC2545 packs from any Space (direct or nested-ancestor) the current room belongs to, in the emoji/sticker pickers and shortcode popup, alongside personal/current-room/subscribed scopes
- refactor(tk): replace the hand-maintained per-shell native-field theming list with a generic `tk::Widget::apply_theme()` tree traversal, fixing several fields the old list missed entirely
- feat(tk): add a generic `tk::Host`-owned tooltip system (dwell-delay, custom-drawn) and migrate all hand-rolled hover/tooltip sites onto it, deleting the old per-platform native tooltip code
- fix(theme): sync every Qt6 native text field's color on theme change instead of just 2 of 13, fixing black-on-dark text in the quick switcher and other search/edit fields
- fix(forward-picker): wire `ForwardRoomPicker::on_close` on all four shells so Escape/outside-click actually resets the native search field
- fix(media-viewer): stop a video-lightbox pagination leak (missing wheel-swallow) and fix gallery pagination backpressure/race/shutdown-abort
- fix(build): exclude CG test surface files from the unity build to fix `macos-appkit-x86_64-release`
- feat(windows): vendored BetterText (`third_party/bettertext`), a from-scratch D2D/DirectWrite Win32 text control
- feat(image-viewer): copy the displayed image to the clipboard from the full-window lightbox, beside the save button
- feat(composer): render custom MSC2545 emoji inline, end to end
- feat(room-media-view): add a room media gallery — grouped by month oldest to newest, older months paginate in on scroll-up, opened from a new "Media (N)" row in the room info panel
- feat(popout): close 13 feature-parity gaps between the main window and pop-out room windows (file save, jump-to-original, pin/unpin, edit-last-message, retry/abort send, inline video/GIF autoplay, forward-message picker, room media gallery, and more), plus routing incoming-call banners to whichever window has the room open
- perf(timeline): a just-sent message's local echo could take seconds to appear in the timeline under background load
- perf(timeline): instant room switch — stop auto-filling a short viewport, bottom-anchor short content, keep warm favorites' subscriptions alive
- perf(timeline): fill a full window from cache on room open instead of the smaller scroll-increment batch
- build: enable CMake unity builds (`TESSERACT_UNITY_BUILD`, default ON)
- perf(compose): first (superseded) attempt at the slow local echo
- build: merged the four `linux-{gtk,qt6}-{debug,release}` CMake presets into `linux-debug`/`linux-release`
- build: moved the per-platform `tk::` backend implementations out of the cross-platform `tesseract_tk` library into each platform's own target
- docs(roadmap): rewrote ROADMAP.md as a single priority-ordered backlog (tiers by urgency)
- docs: call out the Matrix Authentication Service + Sliding Sync server requirement in the README and landing page
- test(message-list): fix 18 tests broken by the new bottom-anchored short-content layout
- fix(windows): route BetterText emoji glyphs through Tesseract's bundled Noto Color Emoji font
- fix: multiline messages weren't rendering as multiline
- fix: thread replies dropped `formatted_body`, silently losing MSC2545 custom emoji and @mention `matrix.to` links
- fix: close the reaction/emoji picker on an outside click, and keep a message row's action buttons visible while the picker is open
- fix: don't drop the room-switch anti-reflow gate on a same-room timeline reset (e.g. a pagination refill)
- fix(timeline): decrypt old events on jump-to-date in encrypted rooms
- fix(theme): stop pre-auth status labels (login/join-room/QR-grant) from baking in literal colors instead of reading the theme palette
- fix(macos): drop a redundant `NSCell` image-property redeclaration on `TKEmoticonCell`
- fix(build): wire up Windows test-target linking (UNICODE, D2D/D3D11/DWrite, `screen_capture_win32.cpp`, video capture)
- fix(cpack): declare the `qt6-image-formats-plugins` runtime dependency for the .deb/.rpm packages
- fix(ci): bundle Qt6 image-format plugins (WebP/TIFF/ICO, etc.) in AppImage builds
- fix(room-media-view): widen the month-key buffer to silence a release-build format-truncation warning
- fix(linux): correctly detect OS dark/light mode via the XDG desktop-settings portal on Qt6 and GTK4
- fix(macos): link CoreMedia/Foundation for the tests target's `video_capture_macos.mm`
- fix(windows): render composer mention pills as real inline chips instead of plain `@Name` text
- fix(room-media-view): cancel the in-flight backward-pagination task when the gallery closes
- fix(sync): include pinned events in the room-list change fingerprint so pin/unpin always reaches the UI
- fix(image-packs): load MSC2545 image packs by both their stable and unstable event names and combine the results, instead of stopping at the first one found
- docs(readme): credit BetterText in the acknowledgements
- fix(windows): restore clipboard image paste in the BetterText composer, which swallowed Ctrl+V internally before it could reach the existing image-paste check
- feat(image-packs): redesign the Emojis & Stickers pack editor into a multi-pack list with position-aware drag-drop, replacing the old single-pack-at-a-time combobox
- feat(space-settings): extend room settings (and the Emojis & Stickers tab) to space roots
- fix(image-packs): render animated stickers/emoji correctly in pack editor tiles instead of leaving them blank
- feat(image-packs): editable pack name inline in the Emojis & Stickers tab
- feat(image-packs): commit pack edits through `RoomSettingsView`'s shared Accept/Cancel footer instead of a standalone one
- feat(image-packs): gate pack creation/editing/removal behind the room's actual power levels
- feat(image-packs): add a global "Emojis & Stickers" settings tab for the personal pack and cross-account pack subscriptions
- fix(image-packs): scope emoji/sticker pickers and pack discovery to the personal pack, current room, and explicitly subscribed rooms, and fix per-room pack discovery under sliding sync
- feat(image-packs): persist pack edits back to the server for both the personal pack and room/space packs, closing the last stub in the editor
- fix(edits): stop showing edited plain-text messages as a bare `*` — a `ruma-events` fallback quirk stamped a synthetic HTML body on edit events that a raw-JSON re-read picked up instead of the real `m.new_content`

### Details

#### 2026-07-12

- fix(views): the global Settings window is hosted on its own native
  surface per shell, separate from the main app surface, and only the main
  surface ever had `set_on_file_drop` wired up — dropping an image onto the
  personal pack editor in Settings never reached any handler (on Qt6, drops
  weren't even accepted at the OS level). Added
  `SettingsView::user_pack_list_rect()` / `add_user_pack_dropped_image()`,
  gated on the Emojis & Stickers tab actually being the one selected
  (mirrors `RoomSettingsView`), and wired each shell's Settings surface the
  same way the room/space pack editor already was. New tests in
  `test_tk_settings_view.cpp`.
- fix(windows): hovering a custom emoji/sticker tile long enough for its
  shortcode tooltip to appear in the Emoji/Sticker picker froze every
  visible animation (GIF/APNG emoji, animated stickers, everywhere in the
  app) for as long as the tooltip stayed on screen, resuming the instant it
  was dismissed. `TabbedGridPicker::paint()` (shared base of `EmojiPicker`/
  `StickerPicker`) calls `Host::show_tooltip()` unconditionally on every
  paint frame while a cell is hovered — it has no hover-transition event of
  its own, since `GridView` tracks `hovered_index_` itself. `Host::
  show_tooltip`'s same-owner refresh branch called `request_repaint()`
  unconditionally too, even when the text/anchor hadn't changed, so once
  the tooltip became visible this created a self-sustaining `paint() →
  show_tooltip() → request_repaint() → paint()` loop needing no pointer
  movement. Harmless on Qt6/GTK4/macOS, whose toolkits coalesce redundant
  invalidations, but fatal on Win32: `request_repaint()` is a raw
  `InvalidateRect` on the picker's own popup HWND, and `WM_PAINT` is
  regenerated/serviced ahead of `WM_TIMER` on the same thread's message
  queue — starving the single app-wide `SetTimer` that drives every
  animation's frame advance. Fixed by making `Host::show_tooltip`'s
  same-owner refresh idempotent: only repaint when the text or anchor
  actually changed. New regression test in `test_tk_tooltip.cpp`; 1147 C++
  tests passing. Windows-specific freeze, so the fix is unverified live in
  this environment — needs a build/manual check on Windows.
- fix(macos): custom emoji (MSC2545 image-pack emoticons) never rendered
  inline in the timeline on macOS, though they worked fine in the composer
  and pickers. `MessageListView::substitute_image_placeholders` stuffs a
  U+FFFC object-replacement character into each `is_image` `TextSpan`,
  expecting each backend's `build_rich_text` to reserve a fixed-size box for
  it via its own native inline-object mechanism (`IDWriteInlineObject` on
  Windows, `PangoAttrShape` on GTK4, `QTextObjectInterface` on Qt6) so
  `paint_span_images`'s `selection_rects()` lookup has a real box to paint
  the decoded bitmap into. `ui/macos/tk/canvas_cg.cpp`'s CoreText backend
  never got the same treatment — the U+FFFC code unit fell through as
  ordinary text with no reserved box, no fallback glyph guarantee. Added a
  `CTRunDelegate` (fixed `InlineEmoji`-sized ascent/width, zero descent, no
  draw callback) attached to each `is_image` span's range, mirroring the
  other three backends. The composer and Emoji/Sticker pickers were
  unaffected since neither goes through this shared `TextLayout` path — the
  composer's typed emoji use a native `NSTextAttachment`, and the pickers
  draw `tk::Image` directly into grid cells. Should also fix the shortcode
  hover tooltip on macOS as a side effect, since `emoji_at_world` relies on
  the same `selection_rects()` box. macOS-only change; unverified in this
  environment (no Xcode toolchain here) — pending a build/manual check on
  macOS.
- fix(views): the image pack tile placeholder's empty-state hint mentioned
  pasting an image to add one, but paste-to-add isn't wired up for that
  placeholder yet — dropped the misleading hint text.
- fix(ui): the main-window sticker-save right-click shortcut queries
  `MessageListView::sticker_hit_at()` directly against raw screen
  coordinates on all four platforms, bypassing `RoomView`'s already-correct
  `dispatch_right_click` overlay gating. `sticker_geom_` isn't cleared when
  the timeline stops painting, so a right-click over
  `RoomSettingsView`/`RoomInfoPanel`/`UserProfilePanel` could still hit
  stale sticker geometry from the room content underneath and pop the
  save-sticker menu through the overlay. Guarded each platform's handler
  with `RoomView::is_overlay_open()`.
- feat(views): hovering an MSC2545 `<img data-mx-emoticon>` span in the
  message timeline now shows its `:shortcode:` via the existing `Host`
  tooltip mechanism, matching the emoji/sticker picker grids. The shortcode
  was already carried on `TextSpan::image_alt`; a new section-aware
  `emoji_at_world()` hit-test mirrors `paint_span_images`' box walk to find
  the hovered image under the pointer.
- refactor(tk): the fix below (2026-07-12, "the Ctrl+K quick switcher's
  search field...") patched the symptom — a per-field `set_text_color`
  if-chain in `MainWindow::apply_theme_ui_()` — without changing the
  mechanism, so every future native field would still need someone to
  remember to add it to that same list. `tk::Widget` gained a virtual
  `on_theme_changed(const Theme&)` hook (default no-op) and a non-virtual
  `apply_theme(const Theme&)` that recurses into every child, including
  hidden ones — unlike `paint`/`paint_overlay`, a hidden native field still
  needs correct colors queued for when it next becomes visible. The 13
  shared views that own a shell-supplied native field (`ComposeBar`,
  `RoomInfoPanel`, `RoomSearchBar`, `RoomListView`, `QuickSwitcher`,
  `MessageSearchView`, `ForwardRoomPicker`, `EncryptionSetupOverlay`,
  `QRGrantView`, `RoomSettingsView`, `ImagePackEditorView`, `SettingsView`,
  `JoinRoomView`) push their own field's color from `on_theme_changed()`;
  every shell's `apply_theme_ui_()` and each pop-out `RoomWindow`/
  `CallWindow::apply_theme()` collapses to one
  `surface->root()->apply_theme(t)` call per owned surface. Native fields
  moved from shell-owned `unique_ptr` to `shared_ptr` — `Host::
  make_text_field()`/`make_text_area()` themselves are unchanged, since
  `shared_ptr` has a converting assignment from `unique_ptr&&` — so each
  owning view can hold a `weak_ptr` instead of a pointer that could dangle.
  Auditing every native-field call site for this refactor surfaced further
  gaps the old per-field list missed entirely: Qt6's `SettingsWidget`
  (account settings fields), `JoinRoomDialog` (the join-room alias field),
  and pop-out `RoomWindow` (its own compose text area) never pushed
  `set_text_color` at all; macOS's join-room dialog surface was permanently
  stuck on `tk::Theme::light()` from construction, never re-themed on any
  subsequent theme change. New test:
  `Widget::apply_theme visits every descendant, including hidden ones`.
  1141 C++ tests passing. Verified on Qt6/GTK4 (both build clean); Win32/
  macOS mirror the same pattern but weren't build-verified in this
  environment.
- fix(theme): the Ctrl+K quick switcher's search field (and several other
  Qt6 native fields) showed black text after switching to dark mode. Qt6's
  `QLineEdit`/`QTextEdit` hold an explicit `QPalette` that must be manually
  kept in sync with the app's `Theme` — unlike GTK4 (CSS-driven theming),
  macOS (`NSColor.labelColor`, a dynamic system color), or Win32 (a global
  `WM_CTLCOLOREDIT` message handler), none of which need an explicit sync.
  `MainWindow::apply_theme_ui_()` only re-applied `set_text_color()` to 2 of
  the shell's 13 native text fields on a theme change (`roomTextArea_`,
  `roomSearchField_`); every other field — `quickSwitchField_`,
  `messageSearchField_`, `forwardPickerField_`, `findInRoomField_`,
  `topicTextArea_`, `roomSettingsNameField_`, `roomSettingsTopicArea_`, the
  three image-pack fields, and the encryption/QR-grant fields (three of
  which had no color set at all) — kept whatever color it got at
  construction and never updated again. Fixed by refreshing all 13 fields
  in `apply_theme_ui_()` and giving the three encryption/QR fields an
  initial color. Qt6-only; the other three shells don't set an explicit
  text color anywhere and re-theme automatically.
- fix(forward-picker): auditing every native field for the theme bug above
  turned up a dangling `if (mainApp_ && mainApp_->forward_picker())` in the
  Qt6 shell with no body — clang-tidy's misleading-indentation warning
  caught it. The intended statement, wiring `forward_picker()->on_close`,
  was simply missing; `quick_switcher()` and `message_search()` both wire
  their `on_close` the same way, but `forward_picker()` never did on **any**
  of the four shells. Net effect: closing the forward-message picker via
  Escape or an outside click never reset `forwardPickerField_` (visibility/
  focus state). Fixed on all four shells, mirroring the existing
  `quick_switcher`/`message_search` pattern.
- fix(media-viewer): several related bugs surfaced while investigating why
  opening the room media viewer left background work running, delayed
  local echo, or could hang app shutdown. `VideoViewerOverlay` never
  swallowed wheel input while open (unlike `ImageViewerOverlay`), so
  scrolling over the fullscreen video lightbox fell through to the room
  timeline and silently drove backward pagination, contending with the send
  queue's durability write on matrix-sdk-sqlite's shared write connection.
  The `paginate_tasks` Rust task registry was the one registry never
  force-aborted in `stop_sync()`, unlike `sync_tasks`/`media_tasks`/etc., so
  an in-flight pagination task could block app shutdown. Neither the media
  lightbox nor active voice/audio playback was torn down on room switch,
  leaving them running against a room the user had left. `RoomMediaView`
  never opted into `autofill_only_when_empty`, so `ListView`'s "fill on
  open" autofill re-fired `on_near_top` on every relayout in media-sparse
  rooms, spamming pagination. The gallery's retry/accumulate loop judged
  progress from rendered row count, populated by a separate, much slower
  diff-streaming task than the pagination round itself, causing the loop to
  race ahead on stale state — added a dedicated FFI path
  (`paginate_media_view_back_async` / `on_media_view_paginate_result`) that
  reads an authoritative Image/Video count directly from the SDK timeline,
  decoupled from that race, and replaced a fixed magic-number retry target
  with `RoomMediaView::estimated_capacity()`. Added render-gap backpressure
  in `ShellBase` that defers further pagination rounds when the render
  queue falls more than 24 items behind, resuming once the renderer catches
  up. 5 new tests; 1120 C++ tests passing.
- fix(build): several `test_tk_*.cpp` files have a file-scope
  `using namespace tk;`, which leaks for the rest of a unity-batched
  translation unit. When the batcher placed one of those files ahead of
  `tk_test_surface_cg.cpp`/`canvas_cg.cpp`, the leaked using-directive made
  `tk::Point`/`tk::Rect` ambiguous with the global `Point`/`Rect` QuickDraw
  types pulled in transitively via `CoreGraphics.h`'s `MacTypes.h`, breaking
  `macos-appkit-x86_64-release`. Excludes both files from unity batching
  (mirrors the existing exclusion for `canvas_qpainter.cpp` on the Qt6
  branch).

#### 2026-07-11

- fix(edits): editing a plain `m.text` message (no formatting) rendered as a
  bare `*` instead of the corrected text. `ruma-events`'
  `make_replacement_body()` unconditionally synthesizes an empty
  `FormattedBody::html("")` and prepends `"* "` to it for `Text`/`Emote`/
  `Notice` edits, even when the edit has no HTML at all — so the outgoing
  edit event's top-level fallback fields become `format:
  org.matrix.custom.html`, `formatted_body: "* "`, even though the real
  text is preserved correctly and unprefixed in `m.new_content`.
  `resanitized_formatted_body` (`timeline_convert.rs`) re-reads the raw
  JSON of the *latest* event contributing to a timeline item — for an
  edited message that's the edit event itself — and was pulling
  `content.format`/`content.formatted_body` straight from the top level,
  picking up that bogus `"* "` fallback and overriding the already-correct
  resolved content computed upstream. Now checks whether the raw event is
  a replacement (`content["m.relates_to"]["rel_type"] == "m.replace"`) and,
  if so, reads the HTML fallback from `content["m.new_content"]` instead,
  matching how Element/Cinny handle the same spec fallback. Split the pure
  JSON-pointer logic out into `resanitized_formatted_body_from_json` so it
  can be unit-tested without constructing a real `EventTimelineItem`
  (nothing in this codebase mocks one); added 4 regression tests covering
  the plain-text, HTML-edit, non-edit, and no-formatted-new-content cases.
- feat(image-packs): both pack editors staged edits fully in memory but
  only partially (personal pack) or never (room/space packs) wrote them
  back to the server — the last stub left in the editor. Personal-pack
  saves now upload brand-new pasted/dropped images via the existing
  `upload_media` primitive before saving. Room/space packs get a save
  backend built from scratch: `Client::save_room_pack` wholesale-replaces
  a pack's images (matching the editor's full-snapshot staging model, not
  an incremental diff), assigns a fresh collision-free `state_key` for new
  packs, and writes back to whichever of the stable/unstable event types an
  existing pack already uses so no duplicate copy is introduced under a
  type the room didn't already have. `Client::remove_room_pack` empties a
  pack (Matrix has no true state-event delete); discovery now skips
  zero-image room packs so a removed pack actually disappears everywhere
  instead of resurfacing empty under the room's name. Also fixed, found
  while dogfooding: dropped images with no assigned shortcode collided
  (only the last of a multi-image drop survived — now de-duplicated via
  `suggest_shortcode`); dropping an image now suggests a shortcode from its
  filename, and a second drop while the first tile's shortcode field is
  still open correctly reseeds the field instead of showing stale text
  (reset a generation counter, not just a visibility rising edge); clicking
  outside a shortcode field now cancels the edit instead of committing
  stale text; and the shortcode popup's image lookups never checked
  `anim_cache_`, so animated custom emoji rendered blank and fell back to
  plain text on insert even though the same emoji worked fine in the emoji
  picker.
- fix(image-packs): sliding sync never delivers custom `m.room.image_pack`
  state, and packs can use non-empty `state_key`s that MSC2545 doesn't
  require to be empty — so prior discovery only checked one guessed key
  per room and missed rooms with multiple named packs entirely. Replaced
  with a shared per-room full-state fetch (`RoomStateCache`), triggered
  promptly on room switch instead of waiting for an unrelated sync tick,
  and persisted into a lazily-built `room_image_pack_cache` so the Known
  Packs settings page is a fast local read regardless of account size.
  Also scopes what's actually *shown*: emoji/sticker picker tabs and the
  inline `:shortcode:` popup now filter to the personal pack, the room
  currently open, and explicitly subscribed rooms — hiding packs from any
  other recently-visited room. Each pop-out window computes its own
  filtered shortcode list from its own room rather than sharing the main
  window's. Also fixed the global Emojis & Stickers settings tab never
  loading images on Qt6 (the image-provider wiring only ran through a path
  that no-oped before the settings widget was lazily constructed on first
  open).
- feat(image-packs): new `SettingsView` tab (`ImagePacksSection`) for
  managing the personal sticker pack and subscribing to other rooms' image
  packs account-wide: `UserPackEditor` (single-pack tile-grid editor for
  the personal `im.ponies.user_emotes` pack — add/remove/rename images,
  staged until Save) and `KnownPacksList` (checkbox list of every known
  room pack, toggling `m.image_pack.rooms`/`im.ponies.emote_rooms`
  subscription immediately). New Rust/FFI writes back this: remove/rename
  a user-pack image, and subscribe/unsubscribe a room pack (dual-writes
  stable + unstable event types, forces a synchronous aggregator rebuild
  so `ImagePack::is_subscribed` is correct before the call returns).
  `SettingsController`/`ShellBase` wiring across all four shells. Also
  extracted `ImagePackTileGridBase`, a shared base for the tile-grid
  layout/paint/hit-test logic `UserPackEditor` and the room-pack editor's
  `ImagePackSectionList` had duplicated (dropping `UserPackEditor`'s
  one-off favorite-star affordance so the shared paint routine has no
  per-caller divergence); fixed animated stickers in the new tab only
  advancing while the mouse moved (its view lives on its own top-level
  surface that no shell's per-tick animation repaint hook knew about);
  and fixed a latent test-teardown bug the refactor's changed object
  layout surfaced (several `ImagePackEditorView` tests declared the
  widget-under-test before the `TestSurface` supplying its images, so the
  D2D-backed surface was torn down before the widget holding images
  created from it — reordered so the surface fixture outlives the widget).
- feat(image-packs): gate pack editing behind actual room permissions —
  any user could previously create/edit/remove packs regardless of power
  level. Added `Client::can_set_room_image_packs` (mirrors the existing
  `can_set_room_name` family: checks power level against both the stable
  `m.room.image_pack` and unstable `im.ponies.room_emotes` state event
  types) and threaded it through `ImagePackEditorView::set_field_permissions()`,
  which now gates Create, remove chips, the usage toggle, rename/shortcode
  editing, and paste/drop, while still allowing header-click-to-select-
  active since that doesn't mutate anything. Wired once in
  `ShellBase::seed_image_pack_tab_`, covering all four shells; also fixed
  pop-out room windows never seeding the tab's pack data at all.
- feat(image-packs): fold the Emojis & Stickers tab into
  `RoomSettingsView`'s shared Accept/Cancel footer instead of its own
  independent one (which hid the shared footer whenever the tab was
  selected), now that the editor's permanent home is room/space settings.
  `ImagePackEditorView` loses its own buttons in favor of
  `set_committing()`/`build_result()`, and its staged snapshot is
  delivered via a new `RoomSettingsChanges::image_packs` field (optional,
  populated only when `ImagePackEditorView::has_changes()`), matching the
  "only report what changed" contract every other settings field already
  follows.
- feat(image-packs): clicking a pack's name header now turns it into an
  inline rename field, mirroring the existing per-tile shortcode-editing
  pattern. Also fixed a bug uncovered while wiring it: the image-pack
  native fields (and the General tab's name/topic fields) were hardcoded
  to resolve against `room_view_`'s `RoomSettingsView` instance only, so
  they silently never worked when a space's settings tab was open instead
  — each shell now resolves via a small helper
  (`active_room_settings_view_()` / `activeRoomSettingsView_()` /
  `_activeRoomSettingsView`) that picks whichever instance, room or
  space-root, is actually open.
- fix(image-packs): `make_static_image_provider_with_fetch_` only ever
  checked `image_cache_`, so an animated WebP/GIF pack image's frames sat
  decoded in `anim_cache_` but the provider kept returning `nullptr` for
  it, leaving the tile blank forever. Now checks
  `anim_cache_.current_frame()` first, mirroring
  `make_picker_image_provider_`'s pattern already used by the emoji/
  sticker pickers. Shared helper, so this also fixed the Windows compose
  box's inline custom-emoji preview for animated custom emoji.
- feat(space-settings): image packs (MSC2545) are ordinary room state, so
  a space can host its own the same way any room can — no reason to hide
  the Emojis & Stickers tab there like Media (which has no meaning for a
  space, since it governs timeline image/video preview rendering).
  Generalized `ShellBase::seed_image_pack_tab_`/
  `handle_image_pack_images_needed_`/
  `handle_image_pack_pending_image_added_` to take an explicit
  `RoomSettingsView*` target (mirroring an earlier fix to
  `stage_room_settings_avatar_upload_`), then wired the full image-pack
  flow onto `SpaceRootView::settings_view()` in all four shells.
- feat(space-settings): added a wrench icon to `SpaceRootView` (top-left,
  mirroring `RoomInfoPanel`'s) that opens `RoomSettingsView` for the
  space, hiding everything with no bearing on a space: the Media tab, the
  encryption toggle, and (until its provider was wired for spaces two
  commits later) the Emojis & Stickers tab. `SpaceRootView` owns its own
  `RoomSettingsView` instance rather than routing through `RoomView`'s,
  avoiding any `MainAppWidget`-level view-swap bookkeeping. `tk::SideTabView`
  gained `set_tab_visible()` to hide a tab dynamically, and
  `RoomSecuritySection` gained `set_encryption_field_visible()` to hide
  just the encryption row.
- feat(image-packs): redesigned `ImagePackEditorView` from a single-pack-
  at-a-time combobox into a scrollable list of every room pack at once,
  each with its own header (name, usage toggle, remove chip) and image
  grid (hover remove chip, click-to-edit shortcode). Clicking a header
  selects it as the active pack for paste and as the drop fallback; a
  fixed create-row adds new empty packs. True position-based drop
  targeting required extending `tk::FileDropHandler` with a `tk::Point`,
  threaded through all four platform backends (Qt6, GTK4, Win32, macOS)
  with their own coordinate-space conversions, plus native-overlay wiring
  for Win32/macOS which never had it before. Also fixed a Qt6
  text-rendering bug where an unset `max_width` was treated as an
  internal 8192px sentinel, mispositioning centered labels. Rewrote all
  `ImagePackSectionList`/`ImagePackEditorView` tests for the multi-pack
  model. Qt6 is build-verified end to end; GTK4/Win32/macOS are verified
  by static reading only (no toolchain available in this environment).
- fix(windows): `BetterTextArea` handles Ctrl+V internally as a text-only
  paste and never lets `WM_PASTE` reach the host subclass proc, so the
  existing `WM_PASTE`-based image-paste check was dead code for keyboard
  paste in the new composer. Intercepts at `WM_KEYDOWN` instead, mirroring
  the fix already applied to the old windowless RichEdit backend.

#### 2026-07-10

- feat(popout): close 13 feature-parity gaps between the main window and
  pop-out room windows, found by auditing every `RoomView` callback for
  wiring that existed on one side but not the other. Refactored
  `PopoutRoomWidget` onto `tk::Stack` first (its hand-rolled measure/arrange/
  paint were fully redundant with `Stack`'s defaults), which made adding new
  overlay members trivial, then closed: file-attachment save dialogs;
  jump-to-original-message; pin/unpin plus the pinned-messages banner;
  Up-arrow-to-edit-last-message (Windows/macOS were missing it); retry/abort
  of a failed send (previously only worked *from* a pop-out, not into the
  main window); inline autoplay video/GIF in the timeline; the
  forward-message picker (new `ForwardRoomPicker` overlay, per-platform
  native search field); the room media gallery (new `RoomMediaView`
  overlay); visible-row media/avatar lazy-fetch prioritization;
  open-DM-in-a-new-window; a new self-contained `ConfirmDialog` overlay; and
  macOS pop-out shortcode/slash/GIF composer popups (porting the
  Controller+NSPanel pattern already used for @mention). Most of these are
  single shared-code edits in `RoomWindowBase`/`ShellBase` that fix all four
  platforms at once. Finally, while a `ConfirmDialog` is open in a pop-out,
  the native compose text area and search fields are hidden so they don't
  paint over the modal backdrop, and `PopoutRoomWidget::on_layout_changed`
  (added earlier but never connected on any platform) is now wired to
  trigger a relayout — fixing a latent bug where opening/closing the confirm
  dialog never re-laid-out the pop-out window. Incoming-call banners (and
  their dismissal) now resolve to whichever window — main or pop-out — is
  currently displaying the room, via `ShellBase::room_view_for_room_()`, and
  pop-outs wire `on_start_call` the same way the main window does
  (`call_session_` is a process-wide singleton, so this is safe everywhere).
  Verified via `tesseract_win32`/`tesseract_tests` builds after each batch,
  with the pre-existing 22 ctest failures (2 segfaults + 20 fails —
  QuickSwitcher, i18n, encryption-setup overlays) confirmed unrelated via a
  stash/rebuild/retest against the unmodified baseline. Qt6/GTK4/macOS
  changes mirror the Windows pattern closely but could only be
  compile-verified on Windows in the environment this landed from.
- fix(image-packs): MSC2545 defines a stable event type for the per-room
  pack (`m.room.image_pack`) and the enabled-rooms pointer
  (`m.image_pack.rooms`), each with a legacy `im.ponies.*` unstable
  equivalent. `rebuild_image_packs` previously probed the unstable name
  first and **stopped at the first hit**, so a room or account that had
  only written the stable name — or had partially migrated, with images
  under one name the other lacked — silently lost those images. Added
  `merge_pack_contents()` (unions `images` by shortcode, unstable wins a
  collision; fills pack-level metadata from whichever side has it) and used
  it at all four read sites: the rooms-pointer account data, the local
  state-store fast path, the HTTP fallback, and the implicit
  all-joined-rooms enumeration. No FFI or C++ changes — every consumer only
  ever sees the final merged `Vec<ImagePack>`.
- fix(sync): `pin_event`/`unpin_event` only send the `m.room.pinned_events`
  state event and return; the sync loop picks up the change but only
  forwards a fresh room snapshot to C++ when `room_list_fingerprint()`
  differs from the previous emit, and `pinned_events` wasn't one of the
  tracked fields. A pin/unpin that didn't also touch unread/name/avatar/
  recency etc. left the fingerprint unchanged, so the pinned-messages
  banner and the message action's Pin/Unpin label stayed stale until some
  unrelated change (or an app restart) happened to flush it. Added a
  joined-event-id field to the fingerprint key so pin/unpin always perturbs
  it; also fixed the cargo-test-only pure-Rust `ffi::RoomInfo` stub in
  `lib.rs`, which had drifted out of sync and was missing
  `pinned_events`/`PinnedEvent`, blocking the new regression test from
  compiling.
- fix(room-media-view): closing the gallery only reset client-side
  bookkeeping and never cancelled the in-flight `paginate_back_async` tokio
  task, so it kept running after close; a stale result on a same-room
  reopen could also be misattributed to the new session since correlation
  was by `room_id` alone. Added a real `cancel_paginate_back` primitive
  (mirroring `cancel_media_group`'s `AbortHandle` registry) through the Rust
  SDK, cxx bridge, and `Client` wrapper, and `close_room_media_view_()` now
  actually cancels the gallery's own pending request instead of abandoning
  it.
- fix(windows): `BetterTextArea::insert_mention` only ever inserted plain
  `"@Name "` text and `set_mention_colors()` was a no-op, so Windows never
  drew a mention chip while Qt6/GTK4/macOS all do. Now renders the pill
  offscreen via a WIC-backed D2D render target plus the existing
  `tk::Canvas`/`CanvasFactory` abstraction, inserts it as a real BetterText
  image run (same mechanism as custom-emoji pills), and wires
  `set_mention_colors()` through from the shell on composer creation and
  theme change.
- fix(linux): the deprecated Qt6 `Settings.Read` D-Bus method double-wraps
  its return value in an extra variant layer, which made
  `QVariant::toInt()` silently yield 0 instead of the real color-scheme
  value — the fallback path (used whenever Qt's own `colorScheme()` is
  unavailable, e.g. Qt < 6.5) could never report Dark. Switched to
  `ReadOne`, which returns a single, correctly-typed value. GTK4 now ports
  the same XDG desktop-settings portal query used by the Qt backend:
  `GtkSettings`' `gtk-application-prefer-dark-theme` is app-controlled, not
  desktop-driven (only libadwaita apps get automatic portal sync), and
  previously relied entirely on distro-specific bridges like
  `kde-gtk-config` plus a signal that never fires live on Wayland; the old
  `GtkSettings` read is kept only as a last-resort fallback.
- fix(macos): `video_capture_macos.mm` uses `CMSampleBufferGetImageBuffer`
  (CoreMedia) and `NSString`/`NSNumber` (Foundation), but the macOS branch
  of the `tests` target never linked either framework — only
  `ui/macos/CMakeLists.txt`'s app target did. Since `add_subdirectory(tests)`
  is unconditional, every default macOS build (including CI) failed to link
  `tesseract_tests`.
- fix(room-media-view): widened the month-key buffer (8 → 32 bytes) used by
  `compute_month_key`; the previous size was tight enough that some
  release-build toolchains flagged the `snprintf` call with
  `-Wformat-truncation` even though it never actually truncated.
- docs(readme): credit BetterText in the acknowledgements.
- feat(room-media-view): add a room media gallery listing every image/video
  in the current room, grouped by month (oldest month at the top, newest at
  the bottom, mirroring the chat timeline), with older months paginating in
  as the user scrolls up. Opened from a new "Media (N)" row in the room info
  panel, under the notification-mode selector — `N` is the count of
  image/video rows already synced into the local timeline, not a server-side
  total. Reuses the room's existing `Timeline` subscription rather than
  adding new Rust/FFI surface (matrix-sdk has no media-filtered read API;
  raw `paginate_back_async` batches are filtered to Image/Video client-side),
  and reuses the existing `ImageViewerOverlay`/`VideoViewerOverlay`
  lightboxes for cell clicks. The gallery is scoped to the chat-panel area
  (the sidebar stays visible/usable behind it) and closes automatically when
  its `RoomInfoPanel` entry point closes or the active room changes.
  Pagination is a retry/accumulate loop: since a raw batch is unfiltered, a
  media-sparse stretch of history may need several backend round-trips
  before enough media turns up, reaches the room's start, or a per-gesture
  retry cap is hit.
- perf: the gallery's denser thumbnail grid and more aggressive backward
  pagination surfaced several pre-existing relayout/invalidation costs that
  a normal chat timeline rarely triggers hard enough to notice:
  - Win32 and macOS's `on_media_bytes_ready_` called the surface's
    `relayout()` directly and synchronously on every decoded-image
    completion — a full app-wide `arrange()` per completion. GTK4 and Qt6
    already routed this through the coalescing `schedule_relayout_()`
    helper (which folds a burst of calls into one deferred pass); Win32 and
    macOS now match.
  - `MessageListView::notify_image_ready()` called the blanket
    `invalidate_data()` whenever a newly-decoded image's URL matched a row
    already loaded in the timeline, forcing a full re-measure of every row
    (rebuilding any not-yet-cached row's text layout) on every match. Now
    calls the existing targeted `invalidate_row()` for just the matched
    row(s).
  - `MessageListView` kept doing this relayout work even while fully
    covered by the gallery overlay and thus invisible. Added
    `set_relayout_suppressed()`: while suppressed, `arrange()` short-circuits
    before the expensive base `ListView::arrange()`; data mutations
    (messages_, pagination) still apply normally underneath, and the
    deferred dirty state collapses into a single catch-up re-measure on the
    next real `arrange()` once the gallery closes.
- fix(timeline): decrypt old events on jump-to-date in encrypted rooms.
  Jump-to-date builds a `TimelineFocus::Event` timeline whose `/context`
  events live only in an in-memory `EventFocusedCache` that is never
  persisted; the matrix-sdk redecryptor (R2D2) only finds UTDs to retry in
  the store or the live room cache, so it never re-decrypted this focused
  cache's historic events when a backup key arrived. Now pre-fetches the
  room's backed-up Megolm sessions via `download_room_keys_for_room()`
  before building the focused timeline (a single bounded
  `GET /room_keys/keys/{roomId}`, a no-op when backup isn't set up), so the
  `/context` events decrypt inline during the build. Best-effort — a
  failure is logged and doesn't block the jump.
- fix(theme): `LoginView`/`JoinRoomView`/`QRGrantView` status and discovery
  labels called `set_colour()` with hardcoded hex literals, which
  permanently overrides `Label`'s per-paint fallback to the theme palette —
  so they stayed tuned for light mode and never reacted to dark mode or a
  live theme switch. Now resolved from `ctx.theme.palette` in each view's
  `paint()` instead, matching the surrounding chrome. Also fixes a
  Windows-only ordering bug where `branding_surface_` was constructed after
  the startup `apply_current_theme_()` call, so `BrandView` never received
  the resolved system theme on first launch.
- test(message-list): fix 18 C++ tests broken by the bottom-anchored
  short-content layout (`set_anchor_content_bottom()`, above) — every
  affected test hardcoded pixel coordinates written for the old top-anchored
  layout (hover/click points, pixel-sample offsets, an image-hit-test scan
  range), which now miss the row entirely. Added a `bottom_anchor_pad()`
  test helper computing the same pad the widget applies internally, and used
  it to shift the affected probes. No production code changes — the tests
  were simply out of date.
- fix(macos): `NSCell` already declares an atomic, strong `image` property;
  redeclaring it nonatomic on `TKEmoticonCell` conflicted with the inherited
  attribute and silenced auto-synthesis, producing two warnings in the
  macos-appkit release build.

#### 2026-07-09

- perf(timeline): a just-sent message's local echo could take seconds to
  appear in the timeline under background load, even though the same message
  showed up promptly in the room list. Root cause was tokio async-worker
  starvation in the SDK: the CPU-bound `Timeline::init_focus` build (run on a
  room switch, collecting cached events into an `imbl::Vector`) executed on an
  async worker and starved the matrix-sdk send-queue / diff-generation tasks
  that emit the echo. Both `init_focus` builds (`subscribe_room`,
  `subscribe_room_at`) now run on tokio's blocking pool via `spawn_blocking` +
  a runtime `Handle`, leaving every async worker free; blocking-pool threads
  inherit the widened 8 MB stack the macOS deep-recursion guard needs. This
  supersedes the 2026-07-08 attempt below, which misattributed the delay to the
  C++ UI queue (that queue also carries the prompt room-list update, so it was
  never the bottleneck) — those changes still land as general perf wins.
- perf(timeline): instant room switch — no viewport auto-fill, bottom-anchor,
  warm favorites. Switching to a room fired a back-pagination the instant the
  cached tail didn't fill the viewport (`ListView`'s arrange-time
  `on_near_top` auto-fire), which crosses the event-cache gap the SDK plants
  behind a freshly-synced tail and resolves it with a `/messages` round-trip
  — a spinner on every switch. matrix-sdk-ui pagination is store-first (it
  only networks at a true gap), so the fix is to stop forcing that
  pagination on open and let it happen on scroll, mirroring Element X.
  `ListView` gains `set_autofill_only_when_empty()` (the arrange-time
  auto-fire now only triggers for a genuinely empty list — enabled on the
  message list, thread lists keep fill-on-open) and
  `set_anchor_content_bottom()` + `content_top_pad()` (content shorter than
  the viewport anchors to the bottom, as chat expects, with the pad applied
  consistently to paint and hit-testing so clicks/hover stay aligned).
  `ShellBase::prune_warm_subscriptions_` also keeps favorite rooms in the
  keep-set so a favorite that's been opened is never evicted past
  `kWarmRoomsMax` — returning to it stays instant for the session.
- perf(timeline): fill a full window from cache on room open. The initial
  history load used the same 50-event scroll increment as a scroll-up
  fetch, so a maximized desktop window opened only partly filled even when
  far more recent events were already cached on disk. matrix-sdk pagination
  is store-first — it reads cached chunks from disk and only reaches the
  network at a genuine gap — so raising the initial-fill count pulls more
  already-cached history straight from disk with no server round-trip; a
  room with a genuine gap right behind the tail does at most one
  `/messages` to bridge it. Adds `kInitialFillBatch = 100` for the on-open
  paginate; scroll-up increments keep using `kPaginationBatch = 50`.
- feat(windows): vendored BetterText (`third_party/bettertext`), a from-scratch
  D2D/DirectWrite Win32 text control, as a new backend for
  `NativeTextField`/`NativeTextArea`. Adds change/submit notifications,
  content-height query, single-line mode, placeholder + password rendering,
  inline IME composition with candidate-window positioning, opt-in scrollbar,
  per-axis padding, and real inline bitmap rendering — so custom emoji now
  render inline in Windows compose fields (via the existing mxc media-fetch
  pipeline) instead of the old plain-text fallback. Wired alongside the
  existing EDIT/RichEdit-backed classes (not yet removed, pending manual
  verification).
- fix(windows): route BetterText emoji glyphs through Tesseract's bundled Noto
  Color Emoji font (via a `IBetterTextFontProvider` adapter over the existing
  `build_emoji_fallback()` collection) so emoji in compose/search/settings
  fields match the message list instead of the OS "Segoe UI Emoji" fallback.
- fix: multiline messages weren't rendering as multiline — two independent
  `<br>`/newline bugs. `markdown.rs`'s "has real formatting" detector counted a
  trailing newline as formatting (so plain multiline text was needlessly sent
  with a `formatted_body`, unlike Element); and `html_spans.cpp` only treated a
  self-closed `<br />` as a line break, so the bare `<br>` the HTML5 sanitizer
  re-serializes produced no break at all.
- fix: thread replies dropped `formatted_body`, silently losing MSC2545 custom
  emoji and @mention `matrix.to` links — `RoomView`'s thread-panel send path
  forwarded an empty formatted body. All four shells (and the shared popout
  base) now rebuild `(body, formatted_body)` from the live compose draft the
  same way the non-thread `on_send` path does.
- fix: close the reaction/emoji picker on an outside click, and keep a message
  row's action buttons visible while the picker is open — the picker briefly
  stealing input focus was clearing the row's hover state (Qt6/GTK4/macOS).
  Also clears pending-reaction state on outside-click dismissal so the next
  compose-bar emoji pick doesn't wrongly fire as a reaction. Windows was
  already unaffected.
- fix: don't drop the room-switch anti-reflow gate on a same-room timeline
  reset (e.g. a pagination refill), which was revealing rows with unresolved
  image/preview heights — the overlapping-messages-on-room-switch symptom.
  `RoomSwitchGateKeeper::reset_within_switch()` now re-arms an active gate
  instead of tearing it down.
- build: enable CMake unity builds (`TESSERACT_UNITY_BUILD`, default ON),
  cutting a clean full C++ rebuild from ~60s to ~40s. Required renaming ~150
  colliding file-local constants and ~60 test-fixture symbols now sharing a
  translation unit; also `fix(macos)` renamed colliding
  `kPanelWidth`/`kPanelHeight` in EmojiPicker/StickerPicker and silenced
  `-Wsubobject-linkage` in AboutSection/GtkSniTrayIcon.
- fix(build): wire up Windows test-target linking (UNICODE, D2D/D3D11/DWrite,
  `screen_capture_win32.cpp`, video capture).

#### 2026-07-08

- feat(image-viewer): copy the displayed image to the clipboard from the
  full-window lightbox, beside the save button. New
  `tk::Host::set_clipboard_image` with native backends for Qt6, GTK4, Win32
  (WIC → CF_DIBV5) and macOS; a self-dismissing "Copied to clipboard" toast
  confirms (a status-bar message would sit behind the scrim). The Qt backend
  sets `x-kde-force-image-copy` so copies land in KDE Klipper even with "Ignore
  images" enabled. Opt-in per overlay, so the video overlay is unaffected. 5
  new tests.
- perf(compose): first (superseded) attempt at the slow local echo — see the
  2026-07-09 entry for the actual fix. These changes still landed as general
  perf wins: Qt/Win32/macOS avatar + Qt message-tile image decode moved off the
  UI thread; media/room relayout finalizers coalesced onto the shared
  `schedule_relayout_`; an arriving map tile triggers a plain repaint instead
  of a full O(timeline) `invalidate_data()` re-measure; and plain-text send
  routed through the mutation worker pool like every other composer mutation,
  with failures surfacing via the per-message ◷→⚠/retry indicator.
- build: merged the four `linux-{gtk,qt6}-{debug,release}` CMake presets into
  `linux-debug`/`linux-release`, which configure and build both the GTK4 and
  Qt6 UIs in one pass (new `TESSERACT_UI=linux`); CI still passes
  `-DTESSERACT_UI=qt6` to produce the single-backend .deb/.rpm/AppImage.
- build: moved the per-platform `tk::` backend implementations (canvas/host/
  audio/video/screen-capture) out of the cross-platform `tesseract_tk` library
  into each platform's own target (genuinely shared GStreamer code stays);
  follow-on include-path/ARC fixes for the Qt6, GTK4 and macOS backends.
- docs(roadmap): rewrote ROADMAP.md as a single priority-ordered backlog
  (tiers by urgency), dropping everything already shipped.

#### 2026-07-07

- fix(cpack): declare the `qt6-image-formats-plugins` runtime dependency for
  the .deb/.rpm packages.

#### 2026-07-06

- feat(composer): render custom MSC2545 emoji inline, end to end. Picking a
  custom emoji from the picker or shortcode autocomplete inserts a real inline
  image pill in the composer (mirroring the @mention pill mechanism per
  platform), sends proper `<img data-mx-emoticon>` HTML, and renders that tag
  as an inline image in the read-only timeline. Windows keeps a plain-text
  fallback (RichEdit's GDI object-drawing pass is incompatible with the
  DXGI/D2D swap-chain rendering — later addressed by the BetterText backend).
  Inline images use U+FFFC + each backend's native inline-object mechanism
  (`IDWriteInlineObject`, `PangoAttrShape`, `QTextObjectInterface`). SDK
  re-sanitizes the raw event JSON with `data-mx-emoticon` allow-listed
  (matrix-sdk-ui's sanitizer strips it), and `image_packs.rs` now uses ruma's
  typed MSC2545 `PackInfo`/`MxcUri`. Fixes an XSS: the attacker-controlled
  shortcode was interpolated into `alt`/`title` unescaped.
- fix(ci): bundle Qt6 image-format plugins (WebP/TIFF/ICO, etc.) in AppImage
  builds — they were never installed on the AppImage runners, so those formats
  silently failed to load despite working in .deb/.rpm.
- docs: call out the Matrix Authentication Service + Sliding Sync server
  requirement in the README and landing page.

## v0.8.13 — 2026-07-06

### Summary

- feat(room-settings): the Permissions tab warns and disables Accept when a staged change would lock the user out of editing permissions
- fix(macos): linked `CoreMedia`/`CoreVideo` into `tesseract_tk`
- fix(macos): linked `CoreAudio` explicitly into `tesseract_tk`

### Details

- feat(room-settings): the Permissions tab now warns and disables Accept
  if a staged change would lock the current user out of ever editing room
  permissions again — raising "Change permissions" above their own level,
  or lowering "New members" out from under an account with no personal
  power-level override — mirroring the existing encryption "can't undo"
  warning. The warning only fires when the user can actually edit
  permissions in the first place; otherwise every combo is already
  disabled and there's nothing staged to warn about. Determining the
  user's own effective power level uses ruma's `RoomPowerLevels::for_user`
  rather than reading the `users`/`users_default` fields directly, since
  room versions 12+ give creators an "infinite" power level that never
  appears in the `users` map at all — a naive lookup misreports a creator
  as unprivileged. New `Client::room_own_power_level`.

- fix(macos): linked `CoreMedia`/`CoreVideo` into `tesseract_tk` — those
  frameworks were only linked into the `tesseract_macos` executable, but
  `video_capture_macos.mm` (which uses their pixel-buffer APIs) lives in
  the shared library, causing undefined-symbol errors at link time.

- fix(macos): linked `CoreAudio` explicitly into `tesseract_tk` —
  `host_macos.mm`/`audio_capture_macos.mm`'s device-enumeration APIs were
  only resolving transitively through the calls/WebRTC stack, so linking
  failed without `TESSERACT_ENABLE_CALLS`.

## v0.8.12 — 2026-07-05

### Summary

- feat(room-settings): `RoomSettingsView` is now a tabbed layout (General / Media / Security & Privacy / Permissions) via `tk::SideTabView`
- feat(location): clicking a location message's map now opens it on openstreetmap.org
- feat(screenshare): the screen-share picker shows real per-source thumbnails (captured off the UI thread) instead of placeholder tiles
- feat(room-settings): a wrench icon in the room-info panel opens a new full-panel view for editing the room's avatar
- feat(timeline): an opt-in "Show room join/leave events" setting surfaces membership transitions in the timeline
- feat(voice): a voice message that finishes playing on its own now automatically starts the next voice message from the same sender in the room, if any
- feat(calls): MatrixRTC voice and video calls (MSC4143) via LiveKit, behind `TESSERACT_ENABLE_CALLS`
- feat(compose): `/selfie` slash command opens a full-surface camera overlay with a countdown and mirrored live preview
- feat(settings): audio/video device selection in Settings → Media
- feat(rooms): bridged-room detection (MSC2346) suppresses the call button and threads panel for bridged rooms and shows a Bridged badge
- feat(room-list): a phone icon now appears on rooms with an active call
- feat(calls): the call button and incoming-call banner are hidden when the server doesn't advertise LiveKit/MSC4143 transport support
- feat(spaces): `SpaceRootView`
- feat(message-list): image/file/video captions are now linkified
- build: set the global `CMAKE_CXX_STANDARD` to 20
- perf(idle CPU): fixed the app burning CPU while idle with the window hidden
- perf(animated images): an animated inline sticker/GIF no longer forces a full repaint of the entire visible UI on every frame
- perf(inline video): revisiting a room with an inline/autoplay video resumes the paused player instead of rebuilding the hardware decode session
- ci: added a manual per-platform installer build workflow
- refactor(shell): centralised the user context menu into `ShellBase::build_user_menu_items_()` across all four platforms
- Decoupled the in-flight-request spinner from the GIF animation timer
- Unread-room prefetch now includes notifying (Count/Mention) rooms, not just quiet unreads
- Refactored `MainAppWidget`'s widget tree onto shared traversal/keyboard dispatch primitives
- Unjoined-room space-preview fetches are now cancellable: navigating away from a space aborts still-in-flight summary requests
- fix(rtc): starting an audio-only call was still signaling `m.call.intent="video"` to the room
- fix(compose): `ComposeBar::set_enabled`/`enabled()` now correctly override `tk::Widget`'s virtual instead of silently hiding it
- fix(macos): fixed a bitwise operation between mismatched types in the screen-capture code
- fix(sdk): `backfill_room_silent()` now drains its Timeline's diff-processing stream to quiescence before dropping it
- fix(call): mute, video-mute, and screen-share state now survive switching the call overlay between Docked and Floating
- fix(macos-x86_64): fixed a build error and two warnings specific to the x86_64 release build
- fix(room-list): avatar changes for a room or DM counterpart now update the room list live
- fix(unread): state events (e.g. another member's avatar change) can no longer produce a stray unread
- fix(linux-qt): messages arriving no longer steal window focus on Wayland
- fix(room-info): the room topic now updates immediately in both the info panel and the header on save
- fix(ui): the close and edit-topic icon buttons in the room-info and user-profile panels are now actually visible
- fix(selfie): `/selfie` is now a strict no-op when no camera is present or macOS permission was denied
- fix(scroll): fixed two bugs letting pagination move what the user was looking at instead of only growing the scrollable range
- fix(login): the Add Account cancel button now correctly returns to the main app on Win32/macOS
- fix(room-list): edited messages show the real edited content in the last-message preview instead of the spec-mandated asterisk
- fix(room-list): image/sticker last-message thumbnails now respect the media privacy setting instead of always fetching and rendering
- fix(ui): fixed a pointer-move regression from the widget-routing refactor above
- fix(windows): fixed a shutdown hang where a large in-flight JPEG decode could block shutdown for seconds
- fix(deps): pinned `webrtc-sys` to `=0.3.35` in `Cargo.toml`
- fix(pins): a room switch no longer clobbers a pin-state update that was computed just before the switch landed
- fix(room-view): switching rooms now closes any open overflow menu or call popup instead of leaving it open over the new room
- fix(gui): restored button hover across the whole app
- fix(quick-switcher): recent-room names in the "Recent" strip are now correctly centred under their avatars
- fix(list-view): a room switch keeps loading history until the timeline fills the viewport or the room's history is exhausted

### Details

- fix(rtc): starting an audio-only call was still signaling
  `m.call.intent="video"` to the room, so it showed up in the timeline (and
  on the receiving client) as "started a video call". The `audio_only` flag
  chosen in the UI never made it past `Client::rtc_start_call` — it's now
  threaded through the cxx bridge into `rtc::session::start_call` and on
  into the MSC4075 ring notification, every MSC3401 `m.call.member`
  join/resend/sticky-refresh, and the MSC4195 slot/member helpers.

- build: set the global `CMAKE_CXX_STANDARD` to 20, fixing MSVC C7589
  ("defaulted comparison operators require /std:c++20") on any target that
  didn't explicitly request `cxx_std_20` via `target_compile_features`.

- fix(compose): `ComposeBar::set_enabled`/`enabled()` now correctly
  override `tk::Widget`'s virtual instead of silently hiding it, fixing a
  missing-virtual-override compiler warning.

- fix(macos): fixed a bitwise operation between mismatched types in the
  screen-capture code (`screen_capture_macos.mm`).

- feat(room-settings): `RoomSettingsView` is now a tabbed layout
  (General / Media / Security & Privacy / Permissions) via `tk::SideTabView`,
  matching the app-wide Settings view instead of the old single-page
  layout; every field across all four tabs is staged locally and only sent
  on Accept. General gained a Room ID row that copies to the clipboard with
  toast feedback (new `Toast` widget). Media adds a per-room MSC4278
  media-previews override (Always/Never/Use global default). Security &
  Privacy exposes encryption (locks once enabled — there's no undo),
  join rule, guest access, and history visibility, each gated by its own
  `can_set_room_*` permission check and read via an on-demand `GET /state`
  fetch rather than trusting sliding sync. Permissions (new) mirrors
  Element's "Roles & Permissions" tab — default role, invite/kick/ban,
  message/settings/permissions defaults, and @room notifications — via a
  typed `RoomPowerLevelsFfi` struct. Also fixes a tab-switch relayout bug
  and hoists `enabled`/`set_enabled` out of `Button`/`CheckButton`/
  `SwitchButton`/`ComboBox` and into `tk::Widget` itself.

- fix(sdk): `backfill_room_silent()` now drains its Timeline's
  diff-processing stream to quiescence before dropping it, instead of
  discarding the stream immediately while the Timeline (the last strong
  reference) stayed alive until the function returned — could otherwise
  abort matrix-sdk-ui's internal diff-application task mid-batch, tripping
  a benign but noisy "a DateDividerAdjuster has not been consumed with
  run()" error log.

- perf(idle CPU): fixed the app burning CPU while idle with the window
  hidden, traced via `perf`. matrix-sdk's default cross-process store lock
  spawns a lease-renewal task that writes to the event-cache and crypto
  SQLite stores every 50ms for the entire session, purely to guard against
  a second OS process touching the same store — since Tesseract already
  enforces a single running instance per profile, that guard was disabled
  (`CrossProcessLockConfig::SingleProcess`).

- perf(animated images): fixed a bug where an animated inline sticker/GIF
  forced a full repaint of the *entire* visible UI (room list, header,
  compose bar, every message row) on every ~16ms animation tick, instead of
  just the animated region — confirmed via `perf` to cost roughly 50% of
  CPU while otherwise idle with a sticker animating. Root cause was a
  `Canvas::clip_rect()` bug on Qt6/macOS: an empty clip after intersection
  (meaning "this pane doesn't overlap the current damage rect at all") was
  being treated the same as "no clip set," so every pane sharing the
  surface repainted and re-shaped text on every frame. Win32 needed the
  same fix plus new plumbing (it had scoped `InvalidateRect` calls but
  never wired the resulting dirty rect into the paint pass). GTK4 has no
  partial-invalidation API for a single widget at all, so it needed a
  different mechanism: each currently-animating, currently-visible image
  now gets its own small overlay `GtkDrawingArea`, since GTK4's per-widget
  render-node caching means invalidating one small widget doesn't force
  its siblings to redraw (the same trick `GtkVideo` uses).

- perf(inline video): switching back to a room with an inline/autoplay
  video was paying to tear down and rebuild a hardware decode session
  (e.g. a CUDA context on the Qt6/FFmpeg backend) every time, even when
  it was the exact same video already seen before — the cost is tied to
  `play()`/`setSourceDevice()` itself, not to constructing a fresh player
  object. Revisiting the same video now resumes an already-loaded,
  paused (not stopped) player directly, skipping the fetch/decode entirely.

- fix(call): mute, video-mute, and screen-share state now survive
  switching the call overlay between Docked, Floating, and Popout modes —
  they were previously excluded from the state snapshot and silently
  reset to off on every mode switch.

- feat(location): clicking a location message's map now opens it on
  openstreetmap.org, centred on the pin (a plain click is distinguished
  from a pan drag via a no-movement threshold).

- feat(screenshare): the screen-share picker now shows real per-source
  thumbnails (captured off the UI thread) instead of placeholder tiles,
  with a new `capture_thumbnail()` platform interface (DXGI Desktop
  Duplication / one-shot `PrintWindow` on Windows, `SCScreenshotManager`
  on macOS 14+). Fixed several Linux stability bugs found along the way:
  a black-tile bug with three independent causes in the xdg-desktop-portal
  + PipeWire pipeline (wrong node-lookup ID space, premature D-Bus session
  teardown, a lost frame callback on restart), a UI freeze on stopping a
  capture if the pipeline stalled mid-negotiation, and unclosed portal
  sessions leaking past process lifetime. Also fixed Windows window
  capture rendering solid black for GPU-composited apps (browsers,
  Electron), a macOS thumbnail deadlock (two nested waits on the same
  serial queue), and a participant's screen-share tile incorrectly
  inheriting their camera/mic mute state.

- fix(macos-x86_64): fixed a build error and two warnings specific to the
  x86_64 release build (an invalid ObjC ivar initializer, a
  misplaced-namespace function, and a `__bridge_transfer` leak on a
  non-ARC target).

- fix(room-list): avatar changes for a room or DM counterpart now update
  the room list live — the fingerprint gating whether a fresh snapshot
  reaches the UI didn't include the avatar URL fields, so an avatar-only
  change looked identical to "nothing changed" and was silently dropped
  until some unrelated change happened to perturb it.

- fix(unread): state events (e.g. another member's avatar change) can no
  longer produce a stray, permanently-stuck notification badge. matrix-sdk's
  unread-message count excludes state events but its notification/mention
  counts don't apply the same filter, so a room-wide "All Messages" push
  rule matched the state event and bumped the count — and since state
  events never advance the read-receipt target, that count never cleared.
  Notification/highlight counts are now clamped to the real unread-message
  count.

- fix(linux-qt): messages arriving no longer steal window focus on
  Wayland — `QApplication::alert()` flashes the taskbar on X11 but Qt's
  Wayland backend can turn it into a real activate request, raising the
  window even without user interaction. The D-Bus notification already
  sent alongside it is the correct passive signal, so the `alert()` call
  was dropped.

- feat(room-settings): a wrench icon in the room-info panel opens a new
  full-panel view for editing the room's avatar, display name, and topic,
  with per-field power-level gating; nothing is sent until Accept, and
  Cancel discards all staged edits.

- fix(room-info): the room topic now updates immediately in both the
  info panel and the header on save, instead of waiting for the SDK to
  echo the state event back through sync (sometimes only after a
  restart).

- fix(ui): the close and edit-topic icon buttons in the room-info and
  user-profile panels are now actually visible — `Variant::Icon` buttons
  only paint their own hover/press background and rely on the caller to
  draw the glyph, which neither panel was doing.

- fix(selfie): `/selfie` is now a strict no-op (no overlay flash) when no
  camera is present or macOS permission was previously denied, instead of
  opening an overlay that could never show a frame. The countdown also no
  longer starts until the first frame actually arrives, so an OS camera
  permission dialog doesn't eat into it.

- feat(timeline): an opt-in "Show room join/leave events" setting
  (Settings → Appearance, default off) surfaces join/leave/kick/ban/invite/
  knock state-event transitions in the timeline. Consecutive same-action
  events collapse into one summary line with stacked avatars (e.g. "Alice,
  Bob and 3 others joined the room"); clicking expands each into its own
  line.

- ci: added a manual per-platform installer build workflow, so a single
  broken platform can be rebuilt from the Actions tab without re-running
  the full 5-platform release matrix.

- fix(scroll): fixed two related bugs letting a pagination-triggered
  content change move what the user was actually looking at, instead of
  only growing the scrollable range around it. Backward pagination
  (scrolled to the top) no longer pushes current content out of view in
  favor of newly-loaded history above it; forward pagination while
  browsing history no longer yanks the view down to the bottom on every
  page load (that auto-scroll is now correctly limited to a live message
  arriving while already pinned to the tail).

- feat(voice): a voice message that finishes playing on its own now
  automatically starts the next voice message from the same sender in the
  room, if any. Getting this right end-to-end surfaced three bugs: a
  same-thread audio backend re-entering the progress callback during a
  manual row switch (spuriously triggering auto-advance mid-switch); the
  auto-advance target almost always being off-screen and cold on its first
  play, which an existing on-screen-only retry guard blocked; and
  natural-completion detection relying on a playback position reset that
  Qt/AVAudioPlayer never actually do — each platform's audio backend now
  reports end-of-media via its own native signal instead.

- feat(calls): MatrixRTC voice and video calls (MSC4143) via LiveKit, behind
  `TESSERACT_ENABLE_CALLS`. `RtcSession` handles join/leave and audio/video
  muting; end-to-end encryption uses HKDF key derivation matching Element
  Call's wire format so calls interoperate with Element X and Element Call;
  echo cancellation runs through each platform's native audio device
  manager. The call overlay UI (`ParticipantTile`, `CallOverlayWidget`) has
  four modes — Docked (a strip above the messages), DockedExpanded (fills
  the content area), Floating (draggable, position persisted), and Popout
  (a dedicated OS window via `CallWindowBase`) — plus mute/video/hang-up
  controls, a call duration timer, and a pinned-tile 70/30 grid split.
  `IncomingCallBanner` surfaces MSC4075 ring notifications. Shipped with a
  string of correctness fixes: floating-overlay drag tracking (was running
  at half speed due to a stale local-vs-world coordinate mixup), participant
  tile pin/avatar/mic-badge layout, pin-icon color sync, and the docked
  panel staying visible when returning to docked mode in the wrong room.

- feat(compose): `/selfie` slash command opens a full-surface camera
  overlay with a 3-second countdown and mirrored live preview; the
  captured still is JPEG-encoded via each platform's native API (Qt
  `QImage`, `GdkPixbuf`, `NSBitmapImageRep`, WIC) and inserted as a
  compose-bar attachment. Disabled while a call is active. Windows and
  macOS needed follow-up fixes: hiding native text-field overlays while the
  camera overlay is open, Media Foundation initialization ordering and an
  `ARGB32`-capable video processor (Windows), and BGRA/JPEG color-channel
  swaps plus a click-to-dismiss dangling-pointer crash (macOS).

- feat(settings): audio/video device selection in Settings → Media —
  microphone, speaker, and camera dropdowns, enumerated at settings-open
  time and applied at the next session start. Backed by `QMediaDevices` +
  `GstDeviceMonitor` (Qt6), `GstDeviceMonitor` (GTK4), WASAPI
  `IMMDeviceEnumerator` + Media Foundation (Win32), and
  `AVCaptureDeviceDiscoverySession` + CoreAudio (macOS). A new
  `tk::FormLayout` widget (auto-sizes the label column to the widest label)
  replaced three separate rows that had been misaligned, and each combo
  gained a label plus i18n coverage.

- refactor(shell): centralised the user context menu (Settings → Add
  Account → QR → Log Out → Quit) into `ShellBase::build_user_menu_items_()`
  for all four platforms, replacing hand-rolled per-shell menu code.

- fix(login): the Add Account cancel button now correctly returns to the
  main app on Win32/macOS — switching back to the already-active account is
  a no-op, so the UI refresh that hides the login view was never reached;
  it's now called explicitly on cancel.

- feat(rooms): bridged-room detection (MSC2346 `uk.half-shot.bridge` state
  events) suppresses the call button and threads panel for bridged rooms
  and shows a 🌉 Bridged badge in the room-info panel, alongside a SQLite
  cache of bridge status for rooms outside the local state store's default
  sync scope.

- feat(room-list): a phone icon now appears on rooms with an active call,
  driven by `m.call.member` state (filtered to non-expired memberships via
  `active_memberships()`).

- feat(calls): the call button and incoming-call banner are hidden
  entirely when the server doesn't advertise LiveKit/MSC4143 transport
  support (probed once via `get_server_info`).

- fix(room-list): edited messages now show the real edited content in the
  last-message preview instead of the spec-mandated `"* "` fallback
  asterisk, which was previously truncated to just `"*"` by the HTML
  first-line splitter.

- fix(room-list): image/sticker last-message thumbnails now respect the
  media privacy setting instead of always fetching and rendering.

- feat(spaces): `SpaceRootView` — a centred summary panel (avatar, name,
  topic, joined/unjoined child counts) shown when a joined space itself is
  selected, mirroring `RoomPreviewView`'s layout for unjoined rooms.

- Decoupled the in-flight-request spinner from the GIF animation timer —
  the spinner no longer keeps a 62.5 Hz timer alive for the whole sync
  session; it gets its own independent tick that stops when the in-flight
  count drops or all windows are hidden.

- Unread-room prefetch now includes notifying (Count/Mention) rooms, not
  just quiet unreads, since those are the most likely to be opened next.

- Refactored `MainAppWidget`'s widget tree: shared traversal/keyboard
  dispatch primitives, focused internal containers, and a shared native
  overlay geometry registry. This wrapped the lightbox/dialog overlays and
  the floating-call layer in two always-visible pass-through containers,
  which regressed all-app pointer-move (see next entry).

- fix(ui): fixed the pointer-move regression from the widget-routing
  refactor above — the new overlay/call-layer containers didn't override
  `dispatch_pointer_move`'s "claim self if no child absorbs the hit"
  default, so they swallowed every pointer-move before it reached the room
  view, breaking message-row hover.

- fix(windows): fixed a shutdown hang where a large in-flight JPEG decode
  could block shutdown for seconds — `decode_image()` now runs each call in
  its own COM apartment instead of marshaling through the shared STA
  message queue.

- fix(deps): pinned `webrtc-sys` to `=0.3.35` in `Cargo.toml` — without an
  explicit pin the resolver could select 0.3.36, which is incompatible with
  the `libwebrtc` version this project depends on.

- Unjoined-room space-preview fetches are now cancellable: navigating away
  from a space aborts any still-in-flight `get_space_child_summary_async`
  calls for the old space instead of letting them complete uselessly.

- fix(pins): a room switch no longer clobbers a pin-state update that was
  computed just before the switch landed.

- fix(room-view): switching rooms now closes any open overflow menu or call
  popup instead of leaving it open over the new room.

- fix(gui): restored button hover across the whole app. The overlay/
  call-layer containers introduced by the widget-routing refactor above
  also needed a `hit_test` override matching the `dispatch_pointer_move`
  fix already made for them — `Host`'s button-hover tracking uses
  `hit_test`, not `dispatch_pointer_move`, so buttons app-wide (composer
  sticker/emoji/mic, room header) stopped highlighting on hover until this
  landed.

- fix(quick-switcher): recent-room names in the "Recent" strip are now
  correctly centred under their avatars — the paint code was manually
  pre-centring the draw origin on top of the canvas backend's own
  `halign=Center` centring, double-applying the offset on Qt6.

- fix(list-view): room switch now automatically keeps loading history until
  the timeline fills the viewport (or the room's real history is
  exhausted), instead of only loading a single fixed batch and requiring a
  manual scroll to trigger more.

- feat(message-list): image/file/video captions are now linkified — bare
  URLs render as clickable links, reusing the same rich-text pipeline as
  regular message bodies.

## v0.8.11 — 2026-06-30

### Summary

- fix(macos): fixed a stack-overflow crash on macOS when a thread's timeline reset while the message list was mid-layout
- fix(media): media requests no longer appear to freeze in rooms that trigger many of them at once

### Details

- fix(macos): fixed a stack-overflow crash on macOS when a thread's timeline
  reset while the message list was mid-layout. `set_repaint_requester` was
  wired to `Surface::relayout()` — a full synchronous layout pass — instead of
  a deferred OS repaint like the other three platforms (`update()` /
  `gtk_widget_queue_draw()` / `InvalidateRect`). `MessageListView::arrange()`
  applying a deferred scroll for a just-arrived event called
  `scroll_to_event_id()`, which fired the repaint requester, which re-entered
  `relayout()` from inside the layout pass it was already running, recursing
  until the stack guard page was hit (~18,600 frames in the field crash
  report). Fixed by routing the macOS repaint requester through
  `host().request_repaint()` (`setNeedsDisplay:`), matching the other shells.

- fix(media): media requests no longer appear to freeze in rooms that trigger
  many of them at once, and the in-flight indicator no longer lingers
  indefinitely after switching away from a media-heavy room. Several
  contributing issues, found via a debug-tooltip instrumentation pass that
  labels each in-flight request with its cancellation group:
  - The download gate's hard ceiling on total in-flight requests counted
    long-stale (presumed-stuck) slots the same as healthy ones, so a burst of
    legitimately-needed media against a merely slow homeserver could block
    *all* further downloads until something timed out, in discrete
    freeze-then-burst waves. A second, longer stale threshold now exempts
    those slots from the ceiling too, while a shorter one already protected
    the soft per-lane limit.
  - The initial-room-open media prefetch fetched a fixed trailing window of
    50 timeline events regardless of how many rows actually fit on screen;
    it now scales to the message list's real viewport height.
  - Sender/read-receipt avatars and reaction-emoji images for timeline rows
    were fetched outside any cancellable group, so they kept downloading
    after the user left the room. They're now grouped with the rest of the
    room's media.
  - The dominant cause: every room switch eagerly fetched an avatar for
    *every* member of the room (for mention-pill / mention-click
    resolution), uncancelled — a large room's full membership reproduced the
    "looks frozen" symptom on every switch. Removed the bulk fetch entirely
    in favor of an on-demand fetch when a mention pill actually renders
    (already implemented on Qt6; now wired on GTK4, Win32, and macOS too,
    closing a platform gap where the supporting cache field existed but was
    never connected). The room-info panel's member-avatar list gained the
    same on-demand fetch, which it had been missing and was relying on the
    now-removed bulk prefetch to keep populated.

## v0.8.10 — 2026-06-29

### Summary

- fix(verification): device-verification lookups now retry with exponential back-off instead of failing on the first miss
- fix(message-list): thread chip and action-button hit rectangles are now cleared on every programmatic scroll
- fix(macos): macOS app packages no longer require Homebrew for voice/video

### Details

- fix(verification): device verification now retries `get_verification_request`
  and `get_verification` lookups with exponential back-off (up to 7 attempts,
  starting at 50 ms, doubling each attempt) instead of failing on the first
  miss. Under load the matrix-sdk crypto store can lag behind the sync handler
  that fires the verification-started callback, causing a single-shot lookup to
  find nothing and silently drop the request. Presence polling is also bounded
  to `PRESENCE_POLL_CONCURRENCY = 4` concurrent coroutines to prevent a
  thundering-herd on sync start.

- fix(message-list): thread chip and action-button hit rectangles are now
  cleared on every programmatic scroll — `scroll_to_event_id`, wheel, and
  pointer-drag. A new `clear_scroll_hit_geometry_()` helper resets the hit
  geometry, hovered-row geometry, `hover_target_`, and `hover_chip_idx_` in one
  call; previously stale rects caused phantom thread-chip taps and mis-fired
  action buttons after the timeline scrolled to an event. Covered by a new
  Catch2 test in `test_tk_message_list_threads`.

- fix(macos): macOS app packages no longer require Homebrew for voice/video.
  `libopus.dylib` is now copied into `Contents/Frameworks` at `POST_BUILD`;
  `install_name_tool` rewrites its `LC_ID_DYLIB` and the binary's
  `LC_LOAD_DYLIB` entry to `@rpath`-relative paths, and
  `@executable_path/../Frameworks` is added as `BUILD_RPATH`/`INSTALL_RPATH`.
  The existing `--deep` codesign step covers the bundled dylib automatically.
  The x86_64 CI packaging job now builds a shared `libopus.dylib` (was a static
  archive, which `install_name_tool` rejects) and correctly sets
  `PKG_CONFIG_PATH` and `PKG_CONFIG_ALLOW_CROSS=1` so `audiopus_sys` can locate
  the source-built library in cross-compile jobs.

## v0.8.9 — 2026-06-24

### Summary

- feat(room-list): "Group unread rooms" toggle in Appearance settings (off by default)
- feat(timeline): sender display names are tinted using a hash of the sender's Matrix user ID
- feat(room-list): space rooms now show their **topic** as the one-line preview line in the Spaces section instead of a last-message snippet
- fix(room-list): when "Group unread rooms" is on
- fix(presence): the forbidden-presence set
- fix(macos): fixed a dangling-reference crash on scroll-up in the timeline
- fix(video): on macOS, byte-swap R and B when AVFoundation delivers RGBA instead of the requested BGRA format
- fix(account-picker): the Win32 account-picker popup now scales correctly on HiDPI displays
- fix(audio): fixed a crash on Qt6 during app shutdown

### Details

- feat(room-list): "Group unread rooms" toggle in Appearance settings (off by
  default). When enabled, a new **Unread** section appears above Favorites in
  the room list, collecting every room with a visible unread indicator
  (notification count, highlight count, or an unmuted quiet unread) regardless
  of type — DMs, normal rooms, and rooms inside spaces. Rooms in the Unread
  section are suppressed from their normal section until they have no more
  unreads. The section's collapse state (`room_section_unread_collapsed`)
  persists across restarts alongside all other section states. Off by default.
  892 C++ tests.

- fix(room-list): when "Group unread rooms" is on, space-child rooms with
  unreads now bypass the space-child exclusion and appear in the Unread section
  at the root room list. Previously an unread room nested inside a space was
  invisible in the root view until the user drilled into the space. Muted rooms
  with only quiet unreads remain excluded (`UnreadStyle::None`). The fix lives
  in the new testable `filter_root_rooms()` free function alongside
  `classify_room_section()`; 7 new Catch2 tests cover the boundary cases. Also
  consolidates the four per-shell `refreshRoomList()` bodies (~90 LOC each)
  into a single `ShellBase::refresh_room_list_()`, aligning macOS nested-space
  visibility with Qt6/GTK4/Win32 (child-spaces now hidden from the root list on
  all platforms).

- feat(timeline): sender display names are tinted using a hash of the sender's
  Matrix user ID, mapped into an 8-hue palette tuned for contrast against the
  chat background in both light and dark mode. The color is stable across
  display-name changes because it keys on the mxid.

- feat(room-list): space rooms now show their **topic** as the one-line preview
  line in the Spaces section instead of a last-message snippet. Spaces are
  containers rather than chat rooms, so the topic is more informative. Falls
  back to name-only (centred) when the topic is absent.

- fix(presence): the forbidden-presence set — users that return 403 on presence
  requests — was in-memory only and lost on restart, causing unnecessary
  re-polls every session. It is now persisted to a `presence_forbidden` table
  in `app_cache.db` (the same DB as the media and room-summary backoff state).
  The set is restored before the polling task launches at sync start, so
  subsequent sessions skip those users from the first tick.

- fix(macos): fixed a dangling-reference crash on scroll-up in the timeline.
  `request_more_history` took `room_id` by `const&`; the caller passed a
  by-value local `std::string`, so the reference was already dangling by the
  time the `dispatch_async` block ran on the background thread. The cxx
  bridge's UTF-8 validation in `Str::Str` then threw `std::invalid_argument`
  on the garbage bytes. Taking `room_id` by value lets the ObjC++ block copy
  it at capture time.

- fix(video): on macOS, some videos caused AVFoundation to deliver
  `kCVPixelFormatType_32RGBA` instead of the requested BGRA format, swapping
  red and blue channels in the rendered frame. The video decoder now checks the
  actual format of each `CVPixelBuffer` and byte-swaps R and B when RGBA is
  delivered. Non-8-bit packed formats (e.g. 10-bit planar HDR) are left
  untouched. The common BGRA path remains an unmodified `memcpy`.

- fix(account-picker): the Win32 account-picker popup appeared at a fraction of
  its intended size on HiDPI displays because the hardcoded 260 × 56 DIP
  constants were passed unscaled to `CreateWindowExW` and `SetWindowPos`. Both
  calls now go through `dip_to_phys()`. Redundant inner re-declarations of the
  same constants removed.

- fix(audio): fixed a crash on Qt6 during app shutdown. `QFFmpegMediaPlayer::stop()`
  emits `positionChanged` synchronously, which triggered `fire_progress()` →
  `on_progress()` → `repaint_requester_()` into a widget tree already being
  torn down, crashing inside `QWidgetPrivate::update()`. `QtAudioPlayer`'s
  destructor now nulls `on_progress` before calling `player_.stop()`, so the
  guard in `fire_progress()` short-circuits the callback.

## v0.8.8 — 2026-06-22

### Summary

- feat: Forward message action
- feat(windows): "Show App" entry added at the top of the Win32 system-tray context menu
- feat(timeline): action pill buttons now show tooltip labels on hover
- feat: `forward_event` is now fully async
- perf: convert `fetch_source_bytes`, `fetch_url_bytes`, and `fetch_gif_bytes` to non-blocking async FFI
- perf(media): user avatars are now fetched lazily for visible rows only
- perf(media): backed-off retry requests are now scheduled at the lowest priority (`PRIO_BACKOFF = 0`)
- refactor(gst): GStreamer init consolidated
- i18n: 11 strings introduced since v0.8.7 are now wrapped in `tk::tr()` / `tk::trf()` and registered in `tesseract.pot` and `es.po`
- perf(media): reqwest upgraded to 0.13 (was 0.12 for tile / URL-preview fetches, 0.13 via matrix-sdk for media)
- perf(media): media prefetch is now gated to the last 50 events (`kMediaPrefetchWindow`) on room switch
- fix(roomlist): spaces now propagate `unread_count` from their children in addition to notification and highlight counts
- fix: five code-review findings addressed
- fix(timeline): `m.file` events now display the MSC2530 user caption below the file card
- fix(timeline): geometry maps (`image_geom_`, `video_geom_`, etc.) were unconditionally cleared at the start of every paint
- fix(timeline): sender avatars could be evicted by the 30-minute thumbnail LRU TTL while the app sat idle
- fix(timeline): clear stale hit-test geometry on room switch even mid-animation, so clicks no longer open the wrong room's media
- fix(compose): typing text between two semicolons with no matching emoji shortcode no longer causes infinite recursion in the shortcode-popup logic
- fix(rooms): room title changes now trigger a live room-list update

### Details

- feat: Forward message action. A "Forward message" item now appears in the ⋯
  more menu for any non-redacted, non-pending event (including messages from
  other users). Tapping it opens `ForwardRoomPicker` — a modal overlay with a
  NativeTextField search bar and a two-section list: selected rooms pinned above
  a divider, filtered unselected rooms below. Avatars load lazily using the same
  mechanism as QuickSwitcher. The Rust FFI `forward_event` fetches the original
  event, strips `m.relates_to` (preventing cross-room relation chains), and
  re-sends the raw content to each target room; all msgtypes (text, image, file,
  video, etc.) are preserved. Provider wiring and `on_forward_requested` live
  once in `ShellBase::wire_main_app_widget_()`, shared across all four platform
  shells. 870 C++ tests.

- perf: convert `fetch_source_bytes`, `fetch_url_bytes`, and `fetch_gif_bytes`
  to non-blocking async FFI, eliminating the last three synchronous media-fetch
  calls that pinned a C++ worker thread for a full network round-trip. A new
  `send_gif_from_urls_async` fetches image and preview in parallel via
  `tokio::join!` and sends as `m.video` (MP4) or `m.image` (WebP/GIF); the old
  `fetch_gif_bytes` + `send_gif_video` callers across all four shells and
  `RoomWindowBase` are removed. Also converts the remaining `block_on` FFI
  methods to async.

- perf(media): user avatars are now fetched lazily for visible rows only. On
  room switch, `build_rows_` previously called `ensure_user_avatar_` for every
  sender and read-receipt user in the snapshot (O(all events) before layout had
  run). A new `on_visible_avatars_changed` callback fires from each paint with
  the deduplicated sender + read-receipt URLs of the visible rows; `ShellBase`
  calls `ensure_user_avatar_` for those only. Two new `MediaKind` variants
  (`Sticker`, `Reaction`) replace the Qt6-only `prep_row_media_` override and
  `mediaImageSizes_` map.

- perf(media): backed-off retry requests are now scheduled at the lowest
  priority (`PRIO_BACKOFF = 0`), below `PRIO_NORMAL` and `PRIO_VISIBLE`. URLs
  that previously failed and are re-queued after their backoff window expires no
  longer compete with fresh prefetch for gate slots. `MediaQueue::prioritize()`
  is guarded to prevent a visible-row scroll from promoting a backoff entry.

- refactor(gst): GStreamer init consolidated. The four anonymous-namespace copies
  of `ensure_gst_init` in `audio_gtk.cpp`, `video_gtk.cpp`, and
  `video_decode_gst.cpp` are replaced by a single `tk::gst::ensure_gst_init()`
  in `gst_hw_probe.cpp`. After init, `libavutil` is dlopened (versioned
  fallbacks for FFmpeg 4–8) and `av_log_set_level(AV_LOG_QUIET)` silences
  FFmpeg noise emitted before `gst-libav` is lazily loaded. A crash-sentinel
  file (`XDG_RUNTIME_DIR` preferred, `/tmp` fallback, `O_CREAT|O_EXCL|O_NOFOLLOW`)
  is written before the call and removed on success; if the process crashes
  inside `av_log_set_level` the sentinel survives and the next run skips
  suppression.

- fix(roomlist): spaces now propagate `unread_count` from their children in
  addition to notification and highlight counts. Previously the quiet-unread dot
  never appeared on a space whose children had only un-notifying unread messages.
  The most-recent-activity timestamp is also propagated for the quiet-unread case
  so spaces sort by recency correctly when no notifications are present.

- fix: five code-review findings addressed — `ignore_user_async` and
  `unignore_user_async` in `client.cpp` now have the `if (!impl_) return` guard
  that all other methods carry (crash on logout while a block/unblock is in
  flight); the spoiler-reveal sticker branch passes `MediaKind::Sticker` to
  `ensure_media_image_` instead of the default `MediaKind::MediaImage` (wrong
  decode size + bypassed sticker repaint routing); Win32 GIF preview decoding is
  moved out of the `on_bytes` callback and into a `run_async_` worker (WIC must
  not run on the message pump); `client_` is snapshot on the UI thread before
  dispatching GIF `run_async_` workers (data race); `pending_media_` is drained
  immediately when `client_` is null at dispatch time (inflight-URL leak
  blocking future fetches of the same URL).

- feat(windows): "Show App" entry added at the top of the Win32 system-tray
  context menu, mirroring the existing Linux Qt6 tray menu.

- feat(timeline): action pill buttons now show tooltip labels on hover. All
  five buttons (react, reply, reply-in-thread, edit, more) fire through the
  existing `on_show_tooltip` / `on_hide_tooltip` pipeline; no shell changes
  were needed. The pill background is also raised from `subtle_hover` to
  `subtle_pressed` for better contrast against message content.

- feat: `forward_event` is now fully async. The blocking `rt.block_on()` is
  replaced with `rt.spawn()`, correlating results back via `on_forward_done` /
  `on_forward_failed` callbacks and a `request_id` token. `ForwardRoomPicker`
  stays open during forwarding, shows an inline "Forwarding to N rooms…"
  status line, then either auto-closes on full success or displays per-room
  error lines with a Dismiss button. `ShellBase` tracks in-flight forwards in
  `pending_forwards_`. Adds 8 Catch2 tests for the handler state mutations.

- i18n: 11 strings introduced since v0.8.7 are now wrapped in `tk::tr()` /
  `tk::trf()` and registered in `tesseract.pot` and `es.po`. Covered strings:
  `ForwardRoomPicker` labels ("Forward message", "Forward", "Forward ({0})",
  "No rooms", "Unnamed room", "Cancel") and action-pill tooltip labels ("Add
  reaction", "Reply", "Reply in thread", "Edit", "More").

- perf(media): reqwest upgraded to 0.13 (was 0.12 for tile / URL-preview
  fetches, 0.13 via matrix-sdk for media). Both HTTP clients now share
  identical H2 window sizing (4 MiB/stream, 16 MiB/connection), 60 s timeout,
  and `build_user_agent()` string. `PriorityGate` fixed limits replaced with
  AIMD: additive-increase on a clean slot release (+1, up to max),
  multiplicative-decrease when >50% of active slots are stalled at release
  time (halved, floor = max/8). Starting limits raised 12/10 → 32/24 (fg/bulk)
  to suit HTTP/2 multiplexing.

- perf(media): media prefetch is now gated to the last 50 events
  (`kMediaPrefetchWindow`) on room switch. Previously `build_rows_()` called
  `prep_row_media_()` for every event in the SDK snapshot, producing hundreds
  of avatar/thumbnail/URL-preview HTTP requests for off-screen content.
  Pagination backfill no longer pre-fetches media; newly-visible rows trigger
  on-demand fetches via a new `ensure_row_media_()` overload called from
  `on_visible_rows_changed_()`.

- fix(timeline): `m.file` events now display the MSC2530 user caption below
  the file card, matching the existing behaviour for `m.image` and `m.video`.
  `filename` is set only when the sender supplied the MSC2530 `filename` field;
  `body` then carries the user-visible caption.

- fix(timeline): geometry maps (`image_geom_`, `video_geom_`, etc.) were
  unconditionally cleared at the start of every paint. During animation-tick
  partial repaints only the dirty animated region is redrawn, so rows outside
  it were skipped — leaving their hit-test entries permanently empty until the
  next full repaint. The "Load image" pill on suppressed-media tiles stopped
  responding whenever a spinner or GIF was animating. The clear is now guarded
  behind `!ctx.anim_damage`.

- fix(timeline): sender avatars could be evicted by the 30-minute thumbnail
  LRU TTL while the app sat idle, because `avatar_provider_` used `peek()`
  (raw pointer, `use_count() == 1`). `try_acquire_image_()` now holds an
  `ImageRef` for the sender avatar on every materialized row, and
  `notify_image_ready()` pins avatars on first network arrival without
  triggering a row-height relayout.

- fix(timeline): the animation-tick geometry-clear guard introduced to fix the
  partial-repaint issue above could leave stale `image_geom_` / `video_geom_`
  entries from the old room alive when an animation was in progress during a
  room switch, causing clicks to open media viewers for the wrong room.
  Hit-test geometry is now cleared eagerly in `begin_switch_loading()`
  alongside `messages_.clear()`, regardless of animation state.

- fix(compose): typing text between two semicolons with no matching emoji
  shortcode no longer causes infinite recursion in the shortcode-popup logic.

- fix(rooms): room title changes now trigger a live room-list update. The
  Rust sync fingerprint omitted `RoomInfo::name`, so a pure `m.room.name`
  state event produced an identical fingerprint and the snapshot emit was
  suppressed — the UI showed the stale title until an unrelated event (new
  message, read receipt) happened to perturb the fingerprint.

## v0.8.7 — 2026-06-18

### Summary

- feat(timeline): quoted/reply blocks now show a pointing-hand cursor on hover
- fix(macos): notifications for the active room are no longer suppressed when the app window is hidden
- fix(packaging): Arch PKGBUILD no longer fails with "cannot stat" errors, by dropping the redundant manual `mv`/`sed` rename steps
- fix(privacy): remove machine hostname from MAS device display name and HTTP User-Agent

### Details

- fix(macos): notifications for the active room are no longer suppressed when
  the app window is hidden. The active-room suppression guard now requires the
  window to be visible (`winVisible && winFocused`); a hidden window could
  retain `isKeyWindow` during animations or while a sheet is attached, causing
  the notification and dock bounce to be silently dropped. The dock-bounce
  condition is extended from `winVisible && !winFocused` to `!winFocused` so
  the Dock receives an attention request even when the window is fully hidden.

- feat(timeline): quoted/reply blocks now show a pointing-hand cursor on hover,
  matching the visual feedback given by links and file cards. Clicking a quoted
  block scrolls to the original message.

- fix(packaging): Arch PKGBUILD no longer fails with "cannot stat" errors. The
  manual `mv`/`sed` rename steps were redundant — CMake's `install(CODE)` block
  already renames the binary, desktop file, and icon to `tesseract-matrix`
  during `cmake --install`.

- fix(privacy): remove machine hostname from MAS device display name and HTTP
  User-Agent. Device sessions now appear as "Tesseract on Linux/macOS/Windows"
  in the homeserver session list; the User-Agent is
  `Tesseract/<version> (<os>)`. Drops the `hostname` crate.

## v0.8.6 — 2026-06-17

Changes since v0.8.5:

### Summary

- feat(macos): the macOS dock icon shows the total notification count as a red badge aggregated across all accounts
- feat(win32): Win32 body font raised by 1 pt above the OS system font size
- chore(packaging): Debian changelog, Arch `PKGBUILD`
- fix(linux): drop `libavutil` / `libavutil-dev` dependency

### Details

- feat(macos): macOS dock icon now shows the total notification count as a red
  badge (aggregated across all signed-in accounts), kept in sync via the existing
  `notify_tray_unread_` call sites. Clicking the dock icon raises the window
  (including when it was hidden via the tray toggle) and navigates to the
  highest-priority unread room, matching the tray-icon click behaviour.

- feat(win32): Win32 body font raised by 1 pt above the OS system font size.
  `lfMessageFont` reports Segoe UI 9 pt; the new `kBodyFontPtOffset = 1` makes
  the body read at 10 pt, which is closer to the sizing used by modern chat
  clients. All other font roles derive additively from the body base, so the
  entire UI scales uniformly.

- fix(linux): drop `libavutil` / `libavutil-dev` dependency. `av_log_set_level`
  was a no-op once gst-libav installs its own `av_log` callback on GStreamer
  init; `GST_DEBUG=0` already silences all FFmpeg output routed through gst-libav.
  Removed the dead call, the `pkg_check_modules` wiring in both Linux
  `CMakeLists`, and `libavutil-dev` from the CI apt installs.

- chore(packaging): Debian changelog, Arch `PKGBUILD`, and `PACKAGING.md` are
  now generated by CMake `configure_file()` from `*.in` templates, so the
  package version automatically tracks the `project(VERSION …)` declaration
  in `CMakeLists.txt`. The `tesseract` (Qt6) and `tesseract-gtk` (GTK4) Debian
  packages now carry `Conflicts:` fields; Debian `Build-Depends` replaces
  `cargo`/`rustc` with `rustup`.

## v0.8.5 — 2026-06-17

Changes since v0.8.4:

### Summary

- feat: automatic GitHub release update checker
- feat(emoji): render Unicode emoji in message bodies at ~125% body font size (`FontRole::InlineEmoji`, `(base+1)×5/4` pt, minimum 6 pt)
- feat(fonts): inherit the system body font size on all four backends
- feat(logging): `sdk_log_level` key in `app_settings.json` controls the Rust tracing subscriber level (default `warn`)
- feat(sdk): upgrade matrix-rust-sdk 0.17 → 0.18
- perf(spaces): convert `get_space_child_summary` and `get_server_info` from blocking `block_on` to async FFI
- i18n: QR-code grant flow and upload-limit strings added to the translation table (`tesseract.pot`)
- refactor(macos): 144 of 159 `using`-block bridge entries replaced with explicit `MacShell` C++ API declarations
- fix(spaces): unjoined-room summaries are now fetched proactively on space entry rather than waiting for the room list to scroll a row into view
- fix(spaces): room-list scroll position and selection are restored when returning from a space drill-in
- fix(spaces): eliminated UI-thread `SH_FFI` lock acquisitions that blocked on worker `block_on` calls and caused visible freezes
- fix: crash and hide-instead-of-quit when quitting with a pop-out window open
- fix(win32): fixed slower-than-real-time video playback and a crash-on-paint race in the Win32 video renderer
- fix(compose): pasting rich text from the clipboard into the composer on Qt6 now inserts plain text only
- fix(compose): composer input font now matches message body text (`FontRole::Body`, i.e. system base size) instead of a hardcoded pixel size
- fix: add `FontRole::Caption` for section headers and reply preview text, and correct the `font_role_pt` offsets back to their legacy values
- fix(gtk4): emoji and sticker pickers now initialise at widget construction so they are ready on the first key-press rather than on first explicit open
- fix(qt6): font cache index-mapping assertion eliminated
- fix: hyperlinks inside block-structured messages (headings, lists, blockquotes) are now clickable; the block parser was dropping `href` attributes
- fix: code-block background left-alignment on Qt6; leading whitespace stripped in `html_to_blocks` so backgrounds start at the correct indent
- fix: edit-banner height in `ComposeBar` reduced to a single text row

### Details

#### 2026-06-17

- perf(spaces): convert `get_space_child_summary` and `get_server_info` network
  calls from blocking Rust `block_on` (which pins a C++ worker thread for the
  full HTTP round-trip) to async FFI. Rust spawns tokio tasks that run HTTP on
  Rust's own thread pool and deliver results via `EventHandlerBridge` callback;
  no C++ thread is pinned during the wait. With the previous design, four
  concurrent 30-second-timeout summary fetches could saturate the 4-thread pool
  and make the entire client unresponsive. The worker pool is reduced from 4 → 2
  threads; it now only serves fast synchronous SQLite reads. `RoomSummary::from_json`
  added to deserialise callback payloads. 870 C++ tests.

#### 2026-06-16

- fix(spaces): unjoined-room summaries are now fetched proactively on space
  entry rather than waiting for the room list to scroll a row into view.
  Stub rows whose summary has not yet arrived are hidden rather than shown as
  empty entries; cancelled fetches (on space exit or account switch) are
  tracked by a generation counter so late callbacks are discarded.

- fix(spaces): room-list scroll position and selection are restored when
  returning from a space drill-in. macOS pagination spinner no longer stalls
  after the first page.

- fix(spaces): eliminated UI-thread `SH_FFI` lock acquisitions that blocked
  on concurrent worker-thread `block_on` calls, causing visible freezes while
  space summaries were loading.

- feat: automatic GitHub release update checker. Runs at startup and on a
  timer; displays a banner when a newer release is available. A "Check for
  updates automatically" toggle in Settings → Privacy controls whether the
  check fires at all.

- feat(emoji): render Unicode emoji in message bodies at ~125% body font size
  (`FontRole::InlineEmoji`, `(base+1)×5/4` pt, minimum 6 pt). Emoji-only
  captions under images, stickers, and other media render at 2× body size
  (`FontRole::BigEmoji`) rather than body text size.

- feat(fonts): inherit the system body font size on all four backends — Qt6
  `QApplication::font()`, GTK4 `GtkSettings gtk-font-name`, Win32
  `SystemParametersInfo NONCLIENTMETRICS`, macOS `NSFont.systemFontSize`. All
  per-role sizes are additive offsets from the live base, so the UI scales
  with the user's accessibility font-size setting.

- feat(logging): `sdk_log_level` key in `app_settings.json` controls the Rust
  tracing subscriber level (default `warn`). Noisy log sources suppressed by
  default in release builds: `matrix_sdk::http_client` tracing, Qt multimedia
  FFmpeg/PipeWire SPA warnings, and FFmpeg `av_log` output.

- feat(sdk): upgrade matrix-rust-sdk 0.17 → 0.18.

- fix: crash and hide-instead-of-quit when quitting with a pop-out window open.
  `ShellBase` sets a `tearing_down_` flag on destruction to suppress virtual
  callbacks from the debounce timer; `MainWindow` tracks `explicitly_quitting_`
  to bypass the hide-to-tray behaviour that normally intercepts the close event.

- fix(win32): video playback was running slower than real-time due to a frame
  pacing bug; also fixed a crash-on-paint race condition in the Win32 video
  renderer.

- fix(compose): pasting rich text from the clipboard into the composer on Qt6
  now inserts plain text only, preserving the room's own formatting pipeline.

- fix(compose): composer input font now matches message body text (`FontRole::Body`,
  i.e. system base size) instead of a hardcoded pixel size.

- fix: add `FontRole::Caption` for section headers and reply-to preview text;
  correct all `font_role_pt` offsets back to the legacy hardcoded values (a
  prior commit had shifted every role +1 pt incorrectly).

- fix(gtk4): emoji and sticker pickers now initialise at widget construction so
  they are ready on the first key-press rather than on first explicit open.

- fix(qt6): font cache index-mapping assertion eliminated.

- fix: hyperlinks inside block-structured messages (headings, lists, blockquotes)
  are now clickable; the block parser was dropping `href` attributes.

- fix: code-block background left-alignment on Qt6; leading whitespace stripped
  in `html_to_blocks` so backgrounds start at the correct indent.

- fix: edit-banner height in `ComposeBar` reduced to a single text row.

- i18n: QR-code grant flow and upload-limit strings added to the translation
  table (`tesseract.pot`).

- refactor(macos): 144 of 159 `using`-block bridge entries replaced with
  explicit `MacShell` C++ API declarations, reducing ObjC++ coupling.

## v0.8.4 — 2026-06-15

Changes since v0.8.3:

### Summary

- feat(spaces): persist MSC3266 space-child summaries to `app_cache.db` for instant display
- feat(msc4108): gate the "Sign in with QR code" UI on server capability
- feat(profile): implement MSC4133 extended user profiles
- feat(sdk): enable HTTP/2 multiplexing for media downloads
- feat(spaces): unjoined rooms section + `RoomPreviewView` across all four shells
- feat(sdk): extend `InFlightGuard` RAII coverage to all non-sync HTTP calls
- feat(statusbar): animate the in-flight indicator as a spinning ring instead of a static dot
- feat(debug): label every `InFlightGuard` with a human-readable operation name, shown in the status-bar spinner tooltip
- feat(login): MSC4108 QR-code login
- feat(markdown): block-level rendering in sent and received messages
- feat(timeline): block scroll and show a deferred scrim + spinner during historical event navigation
- feat(media): persist exponential backoff state for failed media fetches across sessions
- feat(tk): make `CheckButton` text `FontRole` configurable
- i18n: wrap all previously untranslated user-facing strings and regenerate the `.pot` template
- fix(pickers): emoji shortcode tooltip no longer vanishes immediately on hover
- fix(rooms): lazy-load unjoined space-child avatars from paint instead of eagerly on space navigation
- fix(rooms): replace the all-at-once MSC3266 batch fetch with lazy per-room summary fetching and per-room exponential backoff
- fix(preview): `RoomPreviewView` now hides the compose-bar native-text overlay while open
- fix(timeline): snap to the live bottom when returning from a historical view
- fix(popout): restore full secondary-window functionality

### Details

#### 2026-06-15

- feat(spaces): persist MSC3266 space-child summaries to `app_cache.db` for
  instant display. Fetched summaries are written to the per-account SQLite
  cache on arrival and reloaded on startup, so the "Not joined" section
  populates from disk before any network round-trips complete; live fetches
  still update both the cache and the view.

- feat(msc4108): gate the "Sign in with QR code" UI on server capability.
  The login-view button is shown only when the homeserver advertises the
  required `m.login.token` / device-authorization grant flows, so the option
  never appears on servers that don't support MSC4108.

- fix(pickers): emoji shortcode tooltip no longer vanishes immediately on
  hover. `TabbedGridPicker` rebuilt its hover-tracking state on every paint,
  clearing the hovered index before the tooltip timer could fire; replaced
  with a stable tracked index so tooltips appear and persist correctly.

#### 2026-06-14

- feat(profile): implement MSC4133 extended user profiles. Three new profile
  fields are exposed in the account settings panel and the user-profile info
  panel: **Pronouns** (`io.fsky.nyx.pronouns`), **Timezone**
  (`us.cloke.msc4175.tz`), and **Biography** (`gay.fomx.biography`). Each uses
  a stable read key (`uk.tcpip.msc4133.<field>`) with an unstable write key;
  the implementation reads stable then falls back to unstable, and always writes
  stable. A `get_extended_profile` / `set_extended_profile` FFI pair wraps
  matrix-sdk's `get_raw_account_data_event` / `set_account_data`; a re-fetch
  after write keeps the UI in sync without stale data. `AccountSection` and
  `UserProfilePanel` each gain three `NativeTextField` rows with a loading /
  saving state. 283 Rust + 861 C++ tests.

- feat(sdk): enable HTTP/2 multiplexing for media downloads. The reqwest media
  client is configured with `.http2_prior_knowledge()` so parallel MXC downloads
  can share a single TCP connection. `MEDIA_BULK_PERMITS` is raised from 6 to 10
  to take advantage of the extra bandwidth, reducing connection overhead on a
  busy room open.

- fix(rooms): lazy-load unjoined space-child avatars from paint instead of
  eagerly on space navigation. The same `on_room_avatar_needed` / `paint_row`
  callback path used for joined rooms now drives unjoined-room-row avatar
  fetches, so navigating into a large space no longer fires 500+ avatar requests
  immediately on fetch.

- feat(spaces): unjoined rooms section + `RoomPreviewView` across all four shells.
  When navigating into a space, a collapsible **"Not joined"** section appears
  below the joined rooms, listing every space-child room the user hasn't joined.
  Clicking an unjoined row opens `RoomPreviewView` — a right-side panel showing
  the room name, avatar, topic, member count, and a **Join** button — without
  changing the active room. The feature is built across the full stack: a new
  `space_children_all()` Rust SDK function (with `space_children()` refactored
  to delegate to it) returns both joined and unjoined direct children; MSC3266
  room summaries are fetched concurrently via `join_all` with `InFlightGuard`
  RAII and a generation counter that cancels in-flight requests when the space
  changes; `RoomListView` renders the new `kSecSpaceUnjoined` section
  (collapsible, setting `room_section_space_unjoined_collapsed`); `MainAppWidget`
  gains `show_room_preview` / `hide_room_preview` virtual slots; `RoomPreviewView`
  is a new `ui/shared/views/` widget wired in all four shells (Qt6, GTK4, Win32,
  macOS).

- feat(sdk): extend `InFlightGuard` RAII coverage to all non-sync HTTP calls.
  Previously only a subset of operations incremented the in-flight count; now 71
  SDK operations across room_list, account, send, verification, recovery,
  image_packs, pins, tags, and timeline modules all carry an `InFlightGuard` so
  the status-bar indicator accurately tracks every in-flight Matrix API call.

- feat(statusbar): animate the in-flight indicator as a spinning ring instead of
  a static dot. An animated ring (set of small dots on a 16 px orbit animating
  at a constant angular velocity) replaces the coloured dot; color thresholds are
  unchanged (green ≤ 1, amber ≤ 10, red > 10). Shared draw logic lives in a new
  `tk::draw_inflight_indicator` helper in `tk/inflight_dot.h`; each platform
  backend wraps it in a canvas widget (`InflightDotWidget` on Qt6; analogous
  implementations on GTK4, Win32, and macOS).

- feat(debug): label every `InFlightGuard` with a short human-readable operation
  name; hovering the status-bar spinner shows a tooltip listing all currently
  in-flight operations by name (e.g. "upload media", "paginate backward",
  "fetch profile"), making it easy to identify slow or stuck requests.

- fix(rooms): replace the all-at-once MSC3266 batch fetch with lazy per-room
  summary fetching and per-room exponential backoff. The unjoined space-child
  section now requests one room's summary at a time as rows scroll into view;
  the previous batch used a single concurrent `join_all` with no escape hatch,
  so one slow child blocked the whole section — replaced with a single-room
  `get_space_child_summary` call that fails fast and retries with backoff.

- fix(preview): `RoomPreviewView` now hides the compose-bar native-text overlay
  while open, and wraps a long room topic in a scrollable container so it
  doesn't overflow the panel.

- feat(login): MSC4108 QR-code login — an existing logged-in device can scan
  a QR code displayed on a new device to grant it a session without re-entering
  credentials. A new `QRGrantView` shared widget shows the QR code and walks
  through the confirm step; `ShellBase` runs the Rust `qr_grant` state machine
  (`check_qr_grant_state` polling, `on_qr_grant_state` callbacks). Wired on all
  four shells (Qt6, GTK4, Win32, macOS).

- i18n: all previously untranslated user-facing strings are now wrapped in the
  appropriate i18n helper and the `.pot` template is regenerated (~310 → ~520
  translatable entries). Affected surfaces include the shared views, all four
  platform shells, and the settings / login / search / compose areas.

#### 2026-06-13

- feat(markdown): block-level rendering in sent and received messages. Headings
  (`#` through `######`), unordered and ordered lists (including nested),
  blockquotes, and tables now render visually in `MessageListView` across all
  four canvas backends. Headings use a heavier weight (`FontRole::UiSemibold`);
  list items indent with correct bullet / ordinal; blockquotes get an accent
  left-border stripe; tables lay out in a fixed-width columnar grid. Complements
  the existing inline styles (bold, italic, code, strikethrough) and syntax
  highlighting.

- feat(timeline): block scroll and show a deferred scrim + spinner during
  historical event navigation. When the user jumps to a historical event
  (jump-to-date, event permalink, pinned message) the timeline freezes scroll
  input and overlays a translucent scrim with a centered spinner until the SDK
  delivers the focused event; the scrim then fades and scroll unlocks. Prevents
  inadvertent position changes during the async load.

- feat(media): persist exponential backoff state for failed media fetches across
  sessions. The `media_fetch_failed_` in-memory backoff cache (30 s → 30 min) is
  now serialised to the per-account `app_cache.db` SQLite so a network error at
  end of session doesn't cause a flood of re-requests on the next startup.
  Cleared on cache-wipe and on a successful fetch as before.

- fix(timeline): snap to the live bottom when returning from a historical view.
  After navigating away from the live end (jump-to-date, event permalink) and
  dismissing the historical context, the timeline now scrolls to the current
  bottom of the live feed instead of staying anchored at the historical position.

- fix(popout): restore full secondary-window functionality — thread list, thread
  open, in-room search (Ctrl+F), and jump-to-date now all work inside pop-out
  room windows. Missing wiring in `RoomWindowBase` prevented the shared
  `RoomView`-level features from reaching the pop-out's room context.

- feat(tk): make `CheckButton` text `FontRole` configurable. A new
  `set_font_role(FontRole)` API lets callers override the default label weight /
  size; used by Settings checkboxes to match the surrounding body text.

## v0.8.3 — 2026-06-13

Changes since v0.8.0:

### Summary

- feat(search): in-room find-in-conversation search bar
- feat(ui): replace per-platform jump-to-date dialogs with a single shared `DatePickerView`
- feat(search): show on-disk search index size in Settings
- feat(search): show live index stats under the Settings toggle
- feat(search): full-text message search across all rooms, including encrypted
- feat(switcher): start a DM by mxid from the quick switcher
- feat(matrix-uri): navigate to the event from a `matrix.to` / `matrix:` permalink
- feat(media): prioritize visible-row downloads and never freeze on stuck fetches
- feat(room-list): highlight rooms with unread messages but no notification
- refactor(search): search index moved to its own `search_index.db`
- perf(timeline): batch FFI events to eliminate per-message redraws during pagination
- perf(room-switch): perceived-latency pass on opening a room
- perf(room-switch): warm timelines + bounded subscriptions
- perf(room-switch): consolidate the four shells' duplicated subscribe/paginate workers into one shared `ShellBase::start_room_subscription_`
- refactor/fix(ffi): eliminate the room-switch UI freeze
- refactor(shell): hoist account restore, login/logout, account-switch, tray aggregation and sync-error handling into shared `ShellBase` methods
- refactor: extract shared widgets/helpers from the toolkit and views
- refactor(sdk): collapse the eight near-identical media-send paths and simplify `TimelineEvent` construction
- refactor(client): fold the 36 event-bridge preambles into a `with_handler` wrapper and parse SDK JSON with `nlohmann`
- refactor(views,app): begin decomposing the `MessageListView` (7219 → 6120 LOC) and `ShellBase` god-objects
- chore: remove dead code across every module and clear the auto-fixable clippy backlog
- fix(html): collapse raw whitespace in `formatted_body` text nodes
- fix(ui): reaction chip key text changed from `FontRole::Title` to `FontRole::Body` so long text reaction keys aren't bold
- fix(search): search card no longer shrinks while the user is typing
- fix(win32): pump the STA message queue while joining worker threads on shutdown
- fix(search): search results now appear immediately
- fix(ui): remove `TextHAlign::Center` from unbounded empty-state layouts on Qt
- fix(search): Settings toggle now correctly relayouts after toggling the search index
- fix(search): address nine code-review findings
- fix(macos): build fixed after search additions
- fix(voice): play voice / audio messages on a single click
- fix(multi-window): Ctrl+click on the account picker re-ran the primary window's full startup in the spawned window
- fix(shell): route the Windows and macOS shells through the shared `ShellBase` timeline/message handlers
- fix(shell): close a multi-window/logout use-after-free
- fix(win): unsubscribe the previous account's open room on account switch (was leaking the subscription, so the old account kept streaming)
- fix(client): serialize all `Client` FFI access under `ffi_mu`
- fix(sdk): switch to `parking_lot` mutexes/rwlocks so a lock panic can't poison the lock and cascade across the cxx FFI boundary
- fix(client): survive a wrong-typed field in `app_settings.json` instead of crashing at startup
- fix(views): clamp invalid numeric HTML entities to U+FFFD and fix a formatting-stack underflow under the tag-depth cap
- fix(win): persist the save-time DPI in `WindowGeometry` and rescale window geometry on restore

### Details

#### 2026-06-13

- feat(search): in-room find-in-conversation search bar. **Ctrl+F** (Win32 /
  Qt6 / GTK4) and **⌘F** (macOS) opens a `RoomSearchBar` anchored below the
  room header. Results highlight matching rows in the timeline with a tinted
  accent overlay and arrow-key navigation (↑ / ↓ wraps) jumps to each hit.
  A **Paginate** checkbox automatically back-paginates when no more matches
  exist in the current window, fetching older history in a loop until a match
  is found or the start of the timeline is reached. The bar closes on Esc;
  the status bar confirms fetch progress. Shared code in `ui/shared/views/`
  (`RoomSearchBar`, `MessageListView::set_search_matches` /
  `clear_search_matches`); wired in all four shells. 832 C++ tests.
- fix(html): collapse raw whitespace in `formatted_body` text nodes. Literal
  newlines and runs of spaces between inline elements in HTML-formatted messages
  now collapse to a single space (CSS `white-space: normal` semantics), matching
  browser and Element rendering. Entity-encoded characters (`&#10;`, `&#9;`) and
  explicit line breaks (`<br>`, `<p>`) are unaffected.
- fix(ui): reaction chip key text changed from `FontRole::Title` (15 pt
  semibold) to `FontRole::Body` (13 pt regular) so long text-based reaction
  keys (e.g. `● update-go-modules-graph`) no longer appear bold. Chip
  dimensions are unchanged (height is driven by a settings constant, not the
  font size).
- refactor(search): search index moved to its own `search_index.db`. The FTS5
  tables (`message_index`, `message_fts`, `search_state`) now live in a
  dedicated per-account `search_index.db` instead of sharing `app_cache.db`
  with the unrelated `backfill_ts` table. Each database has a single
  responsibility and can be cleared independently. `clear_caches` and `logout`
  close and delete both files; existing `app_cache.db` files are untouched (old
  search tables become inert dead weight until manually pruned). Purely internal
  Rust — no FFI or C++ changes.
- fix(search): search card no longer shrinks while the user is typing. All four
  shells call `relayout()` immediately after `set_query()`, which cleared results
  and caused `arrange()` to compute the minimum card height before the next
  search response arrived. The card now tracks its peak height
  (`max_card_h_`) since the overlay was opened and only ever grows.
- perf(timeline): batch FFI events to eliminate per-message redraws during
  pagination. The Rust SDK previously emitted one `VectorDiff` per message; each
  crossed the FFI boundary individually and posted a separate layout pass. An
  `EmitOp` accumulator now collects a full `stream.next()` poll before any FFI
  crossing, coalescing runs of same-kind ops into five new bridge callbacks:
  `on_messages_prepended`, `on_messages_appended`, `on_messages_updated_batch`,
  `on_thread_messages_prepended`, `on_thread_messages_appended`. `MessageListView`
  adds `prepend_messages`/`append_messages` bulk-insert paths and drops the old
  `pending_prepends_` buffer (batching now happens in Rust). One layout pass per
  pagination response instead of one per message.
- fix(win32): pump the STA message queue while joining worker threads on
  shutdown. Worker threads call `decode_image_()` which uses the WIC
  `IWICImagingFactory` stored in the D2D backend — that factory is STA-bound and
  some WIC codec operations dispatch back to the STA via the message queue. A
  plain `join()` in `drain()` blocked the STA pump, causing deadlock.
  `MainWindow::on_destroy()` now uses `CoWaitForMultipleHandles` with
  `COWAIT_DISPATCH_CALLS | COWAIT_DISPATCH_WINDOW_MESSAGES` to keep the pump
  alive until each thread finishes.
- fix(search): search results now appear immediately. `handle_search_results_ui_`
  and `handle_search_failed_ui_` called `set_results()` but never requested a
  relayout, so the results card stayed invisible until the user pressed Up/Down.
  `schedule_relayout_()` now runs after every result update.
- fix(ui): remove `TextHAlign::Center` from unbounded empty-state layouts on Qt.
  Qt's QPainter backend clamps `max_width=-1` to 8192 px; with center alignment
  this shifted the draw origin ~4000 px off-screen. `MessageSearchView` and
  `QuickSwitcher` both computed a centered origin manually, so removing
  `halign=Center` is the complete fix.
- feat(ui): replace per-platform jump-to-date dialogs with a single shared
  `DatePickerView`. Removes four native date pickers (Win32 `MonthCal`, GTK4
  `gtk_calendar`, Qt6 `QCalendarWidget`, macOS `NSDatePicker`) and replaces them
  with a shared widget in `ui/shared/views/`. The picker registers as a
  `tk::Host` popup, handles pointer and wheel input through the shared dispatch
  layer, and supports scroll-wheel year navigation (wheel over the year token
  navigates years; elsewhere navigates months). `ShellBase::handle_date_jump_()`
  consolidates the previously duplicated `timestamp_to_event` +
  `subscribe_room_at` logic.
- fix(search): Settings toggle now correctly relayouts after toggling the search
  index. The `on_change` handler showed/hid stats labels synchronously but the
  surface only repainted (not relayouted) on pointer events, so newly-visible
  labels had unset bounds and painted at the window origin.
- feat(search): show on-disk search index size in Settings. A new
  `search_index_size_bytes` FFI call queries the SQLite `dbstat` virtual table
  to measure the space used by `message_index`, `message_fts*`, and
  `search_state`. Called once when Settings opens and cached in
  `cached_index_bytes_`; the result is rendered as "· ~1.2 MB" alongside the
  message/room count.
- feat(search): show live index stats under the Settings toggle. While the
  Privacy → Search toggle is enabled, a summary line shows the message and room
  count and the oldest indexed timestamp ("12,431 messages across 38 rooms ·
  indexing…" → "· up to date" once the backfill completes). The shell polls
  every 2 s while Settings is open and the backfill is still running, then
  stops. Stats come from a new synchronous `search_index_stats()` FFI backed by
  a single aggregate scan in `search::stats()`.
- fix(search): nine code-review findings addressed: GTK Ctrl+Shift+F keyval
  (`GDK_KEY_F` → `GDK_KEY_f`); backfill now skips the foreground room;
  index-toggle SQLite work moved off the UI thread; backfill-resume marker
  (`backfill_done`) set only after a complete crawl; account-switch clears
  in-flight search state; `Set(true, None)` diff removes the old index entry;
  `relative_time` year-boundary fix; debounce search queries at 120 ms;
  room display names resolved C++-side from the cached room list.
- fix(macos): build fixed after search additions.

#### 2026-06-11

- feat(search): full-text message search across all rooms, including encrypted.
  A global search overlay (**Ctrl+Shift+F** / **⌘⇧F**) backed by a local SQLite
  FTS5 index of decrypted message bodies — the only approach that can search E2EE
  history, since the Matrix server-side `/search` endpoint never sees plaintext.
  Indexing is **opt-in** (Settings → Privacy → Search, off by default).  Enabling
  lazily backfills history per joined room; disabling clears the index.  Population
  is incremental: every message is indexed on the live timeline-diff and pagination
  paths plus a one-time background history backfill on first enable.  The overlay
  (`ui/shared/views/MessageSearchView`) reuses the QuickSwitcher pattern; results
  show room · sender · snippet; clicking jumps to the message via the existing
  event-permalink scroll/focus path.  New FFI: `Client::search_messages` /
  `set_search_indexing_enabled`, `SearchHit`, `on_search_results` /
  `on_search_failed`.  Shared code in `ShellBase` / `EventHandlerBase`; wired in
  all four shells (Qt6, GTK4, Win32, macOS).  11 new Rust unit tests.  Verified
  on Qt6.  *(In-room find bar (Ctrl+F) planned as follow-up.)*

- perf(room-switch): perceived-latency pass on opening a room. `subscribe_room`
  no longer emits an empty `on_timeline_reset` before the populated one; the UI
  instead clears the previous room's rows the instant the user clicks
  (`MessageListView::begin_switch_loading`) and shows a clean loading view — a
  centered spinner only if the load outlasts ~500ms, so warm/fast switches show
  nothing transient and the old room never lingers under the new header. The
  display gate (`RoomSwitchGateKeeper`) reserves media height from intrinsic
  `media_w`/`media_h` instead of blocking on image/video decode, so the list
  reveals on text-ready (timeout 400→150ms); the content-addressed body-layout
  cache is retained across switches (no per-switch `link_cache_` clear) so
  returning to a room reuses shaped text; and the per-switch blocking
  `load_prefs_json()` (`rt.block_on` on the UI thread) is gone — the room layout
  is rebuilt from in-memory state via a new `Prefs::room_layout` and saved on the
  async path. New Catch2 suite `test_room_switch_gate` + added prefs / layout-cache
  / loading-state cases.
- perf(room-switch): warm timelines + bounded subscriptions. `subscribe_room`
  reuses a still-live, non-focused timeline (restart its streaming task to
  re-emit the current items) instead of dropping and rebuilding, so returning to
  a recently-viewed room is instant. A bounded warm-subscription LRU
  (`ShellBase::prune_warm_subscriptions_`) keeps the active room + open tabs +
  pop-out-pinned + the newest few visited rooms and unsubscribes the rest,
  capping the previously-unbounded growth of live timelines / sliding-sync
  subscriptions over a long session. New `test_shell_warm_subscriptions`.
- perf(room-switch): consolidate the four shells' duplicated subscribe/paginate
  workers into one shared `ShellBase::start_room_subscription_`. `subscribe_room`
  runs on the single-thread mut pool and is dispatched on every switch (it emits
  the reset that repopulates the view), while the blocking network back-pagination
  moves to the shared pool so it never holds the one mut thread and blocks the
  next switch's reset — fixing a spurious loading spinner on rapid A↔B switching,
  and removing the `in_flight` guard that could skip the reset-producing subscribe
  entirely. Adds an O(1) `ShellBase::room_by_id_` index replacing the per-switch
  O(n_rooms) scans (space-detection, `set_room`, tab-bar metadata). All shared
  code; wired in all four shells (Qt6, GTK4, Win32, macOS) and verified on each.
  813 C++ + 226 Rust tests.

#### 2026-06-10

- feat(switcher): start a DM by mxid from the quick switcher. Typing a leading
  `@` flips the Ctrl/⌘+K switcher into a user-search mode that live-filters a
  roster of known users (DM partners + members of joined rooms, built lazily on
  a worker thread and cached per account in `ShellBase`). Typing a full
  `@user:server` debounce-resolves the profile via a new
  `Client::resolve_user_profile` FFI (matrix-sdk `fetch_user_profile_of`) to
  confirm the user exists before offering the row; activating it opens/creates
  the DM through the existing `handle_open_dm_` path. `@`-detection and
  rendering live entirely in `views/QuickSwitcher` + `ShellBase`, so no platform
  shell changed. Adds 8 C++ tests (734 → 742).
- feat(matrix-uri): navigate to the event from a `matrix.to` / `matrix:`
  permalink. Event permalinks parsed end-to-end but dispatch was a stub — it
  searched only the loaded timeline window and silently failed when the event
  wasn't already loaded. The `Kind::Event` case now routes through the existing
  `try_scroll_to_room_event_` path (deferred scroll + focused
  `subscribe_room_at` / `/context` fallback, the same machinery reply / pinned /
  thread jumps use) and highlights the target row. An event link to a not-yet-
  joined room stashes the event id and consumes it in the Join completion so the
  timeline jumps to the highlighted event once the join lands. Shared-layer only
  (`ShellBase`); parsing already covered by the `matrix_uri` Rust tests.
- refactor/fix(ffi): eliminate the room-switch UI freeze. ~60 `ClientFfi` bridge
  methods took `&mut self`, forcing the C++ `Client` to serialise every FFI call
  behind one coarse `std::mutex` held across blocking `block_on`s — so a worker
  mid-`subscribe_room` (timeline build) froze the UI thread the instant it did a
  cheap read during a room switch. Converted the read / lightweight-dispatch
  methods to `&self` (moving `thread_lists` / `thread_timelines` behind
  `parking_lot::RwLock` and scoping every map guard so none is held across a
  `block_on`), then replaced `ffi_mu` with a `std::shared_mutex`: readers take a
  shared lock (`SH_FFI`), the ~15 genuine writers (`start_sync`,
  `restore_session`, `logout`, `oauth_*`, …) keep the exclusive lock
  (`MUT_FFI`). The UI thread's room-switch reads now run concurrently with a
  worker's timeline build instead of freezing behind it.
- fix(voice): play voice / audio messages on a single click. A play click on a
  clip whose bytes weren't cached yet returned early (it only kicked off a
  background fetch + repaint), so the user had to click twice. The cold-cache
  click now arms a pending play and retries it from `MessageListView::arrange()`
  — the relayout the fetch's `on_ready` already drives — so playback starts on
  the first click; cleared on room switch. Shared-layer only. Adds 4 C++ tests
  (742 → 746).
- feat(media): prioritize visible-row downloads and never freeze on stuck
  fetches. The room timeline eagerly enqueues *every* row's media at once and
  the SDK drained it through a FIFO-fair `tokio::Semaphore`, so the media for
  the rows the user is actually looking at queued behind the off-screen backlog
  and could not be reordered. Replaced the per-lane semaphore with a
  `PriorityGate` over a pure `MediaQueue` (priority desc, then FIFO seq);
  `fetch_media_async` gained a priority and a new `prioritize_media(group, ids)`
  raises still-parked fetches so a just-scrolled-to row jumps the queue. A
  `MessageListView::on_visible_range_changed` callback (frame-coalesced,
  de-duped), re-exposed via `RoomView` and bound once in the shared
  `wire_main_app_widget_`, drives it across all four shells + the thread panel.
  Stall reclamation: a slot held past an 8 s deadline stops counting against the
  lane limit (matrix-sdk media is an opaque await with no progress hook), so the
  queue keeps flowing past stuck downloads while they drain in the background; a
  hard ceiling (2× the lane) bounds total in-flight. Adds 12 Rust + 5 C++ tests
  (208 → 220 Rust, 746 → 751 C++).
- feat(room-list): highlight rooms with unread messages but no notification.
  Rooms whose activity doesn't notify (set to "mentions only", or any room whose
  push rules don't notify) had no indication at all because every unread
  affordance keyed on `notification_count`. `RoomInfo` now also carries
  `unread_count` (`Room::num_unread_messages()`) and `muted`
  (`cached_user_defined_notification_mode`); a new header-only
  `unread_style_for()` maps the counts + mute state to `{None, Dot, Count,
  Mention}`, and `RoomListView` renders a **bold name + small neutral dot** for
  quiet unread (mirrored on a collapsed section header). Muted rooms are
  excluded. Also fixed `room_list_fingerprint` — the room-list update-dedup gate
  encoded only notification state, so read-clearing a quiet room left the dot
  stuck — to include the quiet-unread state. Adds 2 Rust + 5 C++ tests
  (220 → 222 Rust, 751 → 756 C++).

#### 2026-06-09

Pre-launch hardening, cross-platform deduplication, and the start of a
god-object decomposition — driven by a full-tree code review
(`docs/CODE_REVIEW_2026-06-09.md`). Test suite grew 703 → 734 C++ (Catch2 /
ctest) and 204 → 208 Rust. Remaining decomposition work is tracked in
`docs/TODO-phase5-remaining.md`.

- fix(multi-window): Ctrl+click on the account picker re-ran the primary
  window's full startup in the spawned window, re-restoring every account —
  so the account picker showed each account twice and the new window opened on
  the wrong account. Gate startup behind a shared
  `ShellBase::is_secondary_window_startup_()` predicate (manager already
  populated + account pinned + no client bound yet); a spawned window now binds
  the pinned account without touching disk. Added a duplicate-`user_id` guard
  to `AccountManager::add_account`, and deferred the Win32 `start_login()` to
  the message loop so `set_initial_account()` lands first.
- fix(shell): route the Windows and macOS shells through the shared
  `ShellBase` timeline/message handlers (delete their redundant overrides) —
  fixes in-thread replies leaking into the main timeline and lost scroll/focus
  restore on room-switch, which only those two shells exhibited.
- fix(shell): close a multi-window/logout use-after-free — guard every
  worker→UI continuation with a `ShellBase::alive_` liveness token, capture the
  active `AccountSession` (not the raw `Client*`) in worker bodies, and pass the
  `Client` explicitly to `RoomWindowBase::fetch_source_bytes_`.
- fix(win): unsubscribe the previous account's open room on account switch
  (was leaking the subscription, so the old account kept streaming).
- fix(client): serialize all `Client` FFI access under `ffi_mu` — the
  unlocked read/async wrappers raced the `&mut self` writers on the worker
  pools (aliasing UB); the unlocked `list_room_threads` HashMap read was the
  one provable data race.
- fix(sdk): switch to `parking_lot` mutexes/rwlocks so a panic while holding a
  lock can't poison it and cascade a panic across the cxx FFI boundary (UB);
  cap the notification sender- and room-avatar downloads at `NOTIF_IMAGE_CAP`;
  return errors instead of `expect()`-panicking on URL parse in OAuth.
- fix(client): survive a wrong-typed field in `app_settings.json` (catch
  `json::exception`, fall back to defaults) instead of crashing at startup;
  detect a corrupt `accounts.json` (quarantine it, don't silently drop every
  account); offload session persistence off the SDK sync-callback thread.
- fix(views): clamp invalid numeric HTML entities (surrogates / NUL /
  > U+10FFFF) to U+FFFD and fix a formatting-stack underflow under the tag-depth
  cap; route popup click/hover and outside-click dismiss in the GTK4/Win32/macOS
  `tk::Host` backends (previously Qt-only, so `ComboBox` dropdowns were broken
  on the other three).
- fix(win): persist the save-time DPI in `WindowGeometry` and rescale window
  geometry on restore, so a window saved on a HiDPI display is no longer mis-
  sized when restored at a different scale (e.g. a Remote Desktop session).
- refactor(shell): hoist account restore / login-finalize / account-switch /
  logout / tray aggregation / sync-error handling / slash-command dispatch /
  settings-controller construction / OAuth temp-dir setup into shared
  `ShellBase` methods, removing ~1,250 LOC of duplication across the four native
  shells and a class of drift bugs (e.g. macOS soft-logout showed a stale
  display name; macOS account-switch leaked per-room state).
- refactor: extract shared widgets/helpers from the toolkit and views —
  `ListPopupBase` (Mention/Shortcode/SlashCommand popups), `MediaOverlayBase`
  (image/video viewers), `ScrollableBase` (ListView/GridView), `TabbedGridPicker`
  (emoji/sticker pickers), `Host::dispatch_pointer_*` (the four hosts' pointer
  state machine + popup routing), `media_utils::draw_avatar` (~16 call sites),
  and shared canvas `FontRole`-weight + `initials_of` helpers.
- refactor(sdk): collapse the eight near-identical media-send paths via
  `build_attachment_config`/`do_send_attachment`; replace the 29-element
  positional `TimelineEvent` tuple with partial-struct construction; decompose
  the ~1,000-line `start_sync` into named watcher/handler helpers.
- refactor(client): fold the 36 event-bridge `guard + load + null-check`
  preambles into a `with_handler` wrapper; parse SDK JSON with `nlohmann`
  instead of two hand-rolled scanners (incl. bespoke UTF-16 surrogate decoding).
- refactor(views,app): begin decomposing the `MessageListView` (7219 → 6120
  LOC) and `ShellBase` god-objects — extract `TimelineMediaController`
  (voice+audio playback), `SpoilerRevealer`, `ReadReceiptTracker`,
  `LocationMapPanner` (also clears its geometry each paint, fixing an unbounded
  `map_rect_geom_` leak), `TimelineVideoPlaylist`, `RoomSwitchGateKeeper`,
  `UrlPreviewCardDisplay`, `LinkLayoutCache`, and `ThreadPanelController`.
- chore: remove dead code across every module (blocking-variant `Client` APIs
  + their FFI bindings, unused widgets/setters/fields/virtuals, a
  self-silencing Rust import shim) and clear the auto-fixable clippy backlog.

## v0.8.0 — 2026-06-07

Changes since v0.1.10:

### Summary

- feat(ui): replace Unicode glyphs and hand-drawn shapes with a unified Lucide SVG icon set throughout the shared UI layer
- feat(links): clicking a `matrix.to` or `matrix:` URI in a message body now navigates within the app instead of opening the browser (MSC2312)
- build: `icons.h` is regenerated automatically at build time whenever a source SVG changes
- fix(windows): premultiply alpha in `create_image_rgba` before uploading to Direct2D
- fix(macos): correct the macOS URI-scheme handler broken on the x86_64 build by the matrix.to commit

### Details

#### 2026-06-07

- feat(ui): replace Unicode glyphs and hand-drawn shapes with a unified
  Lucide SVG icon set throughout the shared UI layer. 16 monochrome Lucide
  line icons (ISC) embedded under `ui/icons/lucide/` and rasterized via
  nanosvg at runtime. Replaced sites: composer bar (emoji, sticker, mic,
  stop), message hover-action bar (react, reply, thread, edit, more) and its
  overflow menu (delete, pin), image and video viewers (close, download),
  voice/audio/inline-video play buttons, room-list join (+) button, and
  room-header jump-to-date and thread-list buttons. A new `tk::IconCache`
  (`svg.h`/`svg.cpp`) holds each rasterized icon and re-rasterizes only when
  the DPI scale or tint changes, so icons stay crisp on HiDPI and recolor
  correctly on light/dark theme switches via a new `rasterize_svg(..., Color
  tint)` overload. `PopupMenu::Item` gained an optional `svg_icon` field.
- build: `icons.h` is now regenerated automatically at build time whenever
  any source SVG under `ui/icons/lucide/` changes, without requiring a CMake
  reconfigure. Generation logic moved to `cmake/generate_icons.cmake`
  (invoked via `add_custom_command` with each SVG as a `DEPENDS` input);
  `tesseract_tk` depends on a new `tesseract_icons` target so every
  translation unit that includes `icons.h` gets an up-to-date header.
- fix(windows): premultiply alpha in `create_image_rgba` before uploading to
  Direct2D. The upload format is `GUID_WICPixelFormat32bppPBGRA`
  (premultiplied), but the path had done only a bare RGBA→BGRA channel swap,
  so transparent pixels from the SVG tinting path retained non-zero RGB and
  rendered as a visible coloured rectangle behind every Lucide icon on
  Windows. Fixed by applying `(channel × a + 127) / 255` premultiplication
  to match Cairo and CoreGraphics.
- fix(macos): correct the macOS URI-scheme handler broken on the x86_64
  build by the matrix.to commit: the `application:openURL:options:` signature
  (iOS-only) is replaced with the correct macOS 10.13+ `application:openURLs:`
  delegate method; a forward declaration for `_openJoinRoomSheetWithPrefill:`
  is added to the private class extension so it is visible before
  `@implementation`.
- feat(links): clicking a `matrix.to` or `matrix:` URI in a message body now
  navigates within the app instead of opening the browser (MSC2312). A room
  link for a joined room navigates directly via the new
  `RoomInfo::canonical_alias` field; an unknown room opens the join dialog
  pre-filled with the alias or room ID. User links open the profile panel;
  event links scroll to the target event. OS-level `matrix:` scheme
  registration on all four platforms: Linux — `tesseract.desktop` gains
  `MimeType=x-scheme-handler/matrix` and `%U`; Qt6 forwards URIs via
  `QLocalServer`, GTK4 via `G_APPLICATION_HANDLES_OPEN`; Windows — writes
  `HKCU\Software\Classes\matrix` at launch (no admin rights), `WM_COPYDATA`
  forwards to the running instance; macOS — `CFBundleURLTypes` in
  `Info.plist`, `application:openURL:options:` in `AppDelegate`. New
  `sdk/src/matrix_uri.rs` (19 Rust unit tests) parses both URI formats via
  ruma validators; `ShellBase::open_matrix_link()` owns the shared navigation
  and defers URIs received before login completes via `pending_matrix_link_`;
  `ShellBase::setup_link_clicked_()` replaces the four per-shell hardcoded
  `open_in_browser` lambdas so in-app links are intercepted before the
  browser fallback.

## v0.1.10 — 2026-06-07

Changes since v0.1.9:

### Summary

- fix(ui): when `restore_session()` fails at startup (e.g. no network)
- fix(ui): when sync loses connectivity at runtime (`sync_offline` / `sync_error` callback context)
- fix(build/macos): the macOS DMG no longer ships a broken code signature

### Details

#### 2026-06-07

- fix(ui): when `restore_session()` fails at startup (e.g. no network), the login
  view now shows a modal `AlertDialog` overlay with title "Connection Error" and
  Retry / Sign In buttons instead of silently presenting the bare login form.
  `AlertDialog` is a new shared widget modeled on `ConfirmDialog` but not
  backdrop-dismissible, with up to two configurable action buttons
  (`open(Options, primary_cb, secondary_cb)` / `close()` / `is_open()`). Wired on
  all four shells (Qt6, GTK4, Win32, macOS). The erroneous
  `SessionStore::clear_account()` call on any restore failure in the GTK4, Qt6, and
  Win32 shells is removed — session data must survive on disk so Retry can re-attempt
  the restore; only `handle_auth_error()` (triggered by `sync_auth_error`) should
  clear accounts. The misleading Qt6 "Account expired" status message and
  `save_index({})` wipe on the all-fail path are also removed.
- fix(ui): when sync loses connectivity at runtime (`sync_offline` / `sync_error`
  callback context), a 32 px amber "No internet connection — reconnecting…" banner
  appears at the top of the chat panel and auto-hides when `RoomListState` returns
  to `Running`. `MainAppWidget::set_offline(bool)` drives the banner visibility;
  `ShellBase` tracks the `offline_` flag and exposes `handle_offline_ui_()` /
  `handle_online_ui_()` virtual hooks; `EventHandlerBase` wires `sync_offline` /
  `sync_error` to the former and `RoomListState::Running` (when transitioning from
  offline) to the latter. All four shells benefit with no per-shell changes.
- fix(build/macos): the macOS DMG no longer ships a broken code signature. CMake's
  bundle install step rewrites build-dir rpaths via `install_name_tool`, which
  invalidates the `POST_BUILD` ad-hoc signature. An `install(CODE)` re-sign step
  now runs unconditionally after the rpath rewriting — ad-hoc (`-`) when no
  `TESSERACT_MAC_CODESIGN_IDENTITY` is configured (CI builds), real identity with
  `--options runtime --timestamp` when one is set. `--deep` is also added to the
  real-identity install path (was already present in the build-dir signing step).

## v0.1.9 — 2026-06-06

Changes since v0.1.8:

### Summary

- feat(ui): the room list auto-scrolls the most-recent unread room into view when new messages arrive
- feat(ui): code blocks and inline code in message bodies now render on a tinted background
- feat(ui): message rows show the event timestamp (HH:MM) tucked under the sender avatar
- feat(ui): room list
- feat(ui): room list
- feat(shell): room navigation history
- feat(gif): the GIF preview strip animates via WebP/GIF frames decoded off-thread
- feat(gif): when sending a GIF from search results
- feat(ux): the status bar briefly shows an error when a file drop is refused as unreadable or over the upload limit
- feat(gif): `/gif <query>` slash command opens an inline GIF search strip (Klipy SDK) above the composer
- feat(gif): the GIF picker strip animates previews in two stages — a static JPEG thumbnail, then the animated WebP/GIF
- feat(media): MSC4278 `Private` mode now exempts the local user's own uploads from public-room media suppression (`Off` still blocks everything)
- change(ui): the hover-action pill no longer has an inline delete/redact button. A new `⋯` overflow button opens a `PopupMenu`
- perf(ui): incoming messages no longer re-measure or re-shape the whole room
- perf(ui): `ListView` gained targeted (incremental) height invalidation
- perf(ui): per-message relayout is coalesced
- change(ui): default message-grouping window raised from 60s to 300s (`Settings::message_group_interval_s`)
- perf(media): inline images (MediaImage / MediaThumbnail) are now decoded off the UI thread on Qt6, Win32, and macOS
- refactor(async): text sends, reactions, pagination, room join/leave/invite- accept
- fix(ui): enlarge the section-header expand/contract chevron from `FontRole::Small` to `FontRole::UiSemibold` for legibility
- fix(shell): clicking a space in the room list now drills into it instead of also selecting it as the active room
- fix(gtk): room-list Ctrl+click now opens the room in a new tab
- fix(shell): rooms visited during rapid back/forward navigation could get permanently stuck showing no content
- fix(video/qt6): reset the `QMediaPlayer` source device between clips so Qt's FFmpeg backend rebuilds the demuxer
- fix(video/win32): fix diagonal shearing on hardware-decoded videos
- fix(gif): room-list last-message preview now shows "sent a GIF" for `fi.mau.gif` vendor-hint events from bridges
- fix(macos): accounts that never triggered a token refresh kept the old per-user Keychain item indefinitely
- fix(media): fetch the room avatar when `set_room()` is called directly, not only on room-list paints
- fix(views): drag-and-drop into pop-out room windows now works on all four platforms
- fix(views): pressing Ctrl/⌘+K from a focused pop-out brings the main window forward before opening the quick switcher
- fix(shell): pop-out windows are now torn down before their `ShellBase` registry entries on shutdown
- fix(media): animated GIFs and stickers evicted from `anim_cache_` are re-fetched when they scroll back into view
- fix(win32): the compose bar no longer loses keyboard focus on window re-activation

### Details

#### 2026-06-06

- feat(ui): the room list auto-scrolls the most-recent unread room into view
  when new messages arrive, so an unread room is never hidden below the fold.
  With several unread rooms the newest wins; a space counts when any of its
  child rooms is unread (`ShellBase::apply_space_child_counts_` now also rolls a
  space's `last_activity_ts` up to its newest unread child). Low-priority and
  Inactive rooms are excluded. The scroll is minimal (already-visible rooms
  aren't disturbed) and only genuinely newer activity re-triggers it (a per-view
  `last_unread_scroll_ts_` gate), so unrelated room-list updates never yank the
  scroll position. Implemented on a new deferred
  `tk::ListView::scroll_to_index_deferred` that applies once row heights are
  re-measured. Optional via a new "Scroll to rooms with new messages" Appearance
  checkbox (`Settings::autoscroll_unread_rooms`, default on). All shared code, so
  every shell (Qt6, GTK4, Win32, macOS) benefits. 9 new Catch2 tests.
- change(ui): the hover-action pill no longer has an inline delete/redact button.
  A new `⋯` overflow button opens a `PopupMenu` — a new shared widget added to
  `tesseract_tk` — that contains "Delete message" (destructive, own messages)
  and "Pin / Unpin message" (moderators). The action pill stays visible while
  the popup is open so context is preserved as the user moves the cursor into
  the menu.
- fix(ui): section header expand/contract chevron enlarged from `FontRole::Small`
  (8 pt) to `FontRole::UiSemibold` (11 pt semibold) so it is clearly legible
  inside the 28 pt header row. No HiDPI scaling bug — both the CoreText and
  DirectWrite backends handle DPI correctly at draw time.

#### 2026-06-05

- perf(ui): incoming messages no longer re-measure or re-shape the whole room.
  `MessageListView` body text layouts are cached and shared across measure,
  paint, and repaints — validity-keyed on width / theme / spoiler-revealed /
  content and LRU-bounded — so room switches and repaints stop rebuilding text
  layouts. The cache reuses the existing event-id-keyed `link_layout_cache_`
  (already read by link/selection hit-testing).
- perf(ui): `ListView` gained targeted (incremental) height invalidation —
  `invalidate_row` / `insert_row` / `erase_row` plus a new
  `ListAdapter::height_dependency_span`. A single inserted/updated/removed
  message re-measures only a bounded day-block neighbourhood and rewalks the
  row-offset prefix sum from there, instead of re-measuring every row. The
  message-list override implements the day-block rule (continuation look-back +
  adjacent virtual-row visibility); read-marker moves still force a full
  rebuild. `invalidate_data()` (room list, `set_messages`) is unchanged, and a
  size-mismatch safety net falls back to a full rebuild.
- perf(ui): per-message relayout is coalesced. New shared
  `ShellBase::schedule_relayout_` folds a burst of incoming-message relayout
  requests into one deferred (still synchronous) layout pass, so a sync flood no
  longer triggers a whole-tree measure+arrange per message. Native-overlay
  positioning timing is unchanged. Wired into the incoming-message handlers;
  all four shells benefit (shared code). 10 new Catch2 tests.

- feat(ui): code blocks and inline code in message bodies now render on a
  tinted background. A new `code_bg` palette token (light `0xD9DCE3`, dark
  `0x2E3138`) is filled behind code runs in `MessageListView::paint_body_text`.
  Fenced ```` ``` ```` blocks draw a single rounded panel enclosing the whole
  block (the contiguous `code_block` span run is gathered and its per-line
  rects unioned); inline `` `code` `` gets a tight per-run tint. A new
  `code_block` flag on `tk::TextSpan` distinguishes the two.
- feat(ui): message rows show the event timestamp (HH:MM) tucked under the
  sender avatar. The first message of a group always shows it; continuation
  rows (avatar hidden) show it on hover, vertically centred against the
  message line.
- change(ui): default message-grouping window raised from 60s to 300s
  (`Settings::message_group_interval_s`) — consecutive messages from the same
  sender within 5 minutes collapse into continuation rows.
- feat(ui): room list — section headers are now sticky. While scrolling a long
  section, its header pins to the top of the list and is pushed up by the next
  section's header. The pinned header is interactive (click to collapse/expand,
  hover highlight); `RoomListView` overrides `dispatch_pointer_down/move` so it
  wins over the inner `ListView` rows beneath it. `ListView::row_world_rect`
  was promoted to public for the overlay geometry.
- feat(ui): room list — a room's title renders semibold (`FontRole::SidebarName`)
  when it has unread messages; section-header titles are now black
  (`text_primary`) on a higher-contrast background (new `section_header_bg` /
  `section_header_hover` palette tokens).
- fix(shell): clicking a space in the room list now drills into it instead of
  also selecting it as the active room (the space title could appear in the
  room header). The `is_space` drill guard was missing from the live click
  path; added to all four shells (Qt6, GTK4, Win32, macOS).
- fix(gtk): room-list Ctrl+click now opens the room in a new tab, matching the
  other shells (the GTK handler was missing the modifier check).
- feat(shell): room navigation history — Alt+Left / Alt+Right (Cmd+[ / Cmd+]
  on macOS) traverse a per-session back-forward history of visited rooms, like
  browser navigation. `ShellBase` maintains a `room_nav_history_` vector (capped
  at 100 entries) with a cursor; `after_active_room_changed_` appends on every
  organic room visit; a `room_nav_in_progress_` guard prevents re-entrant
  history appends during a back/forward step. Shortcuts wired on all four
  shells: Qt6 (`QShortcut` / `ApplicationShortcut`), GTK4
  (`GtkShortcutController` / `GTK_SHORTCUT_SCOPE_GLOBAL`), Win32 (accelerator
  table + `WM_COMMAND`), macOS (`NSEvent` local monitor). 10 new Catch2 tests.
- fix(shell): rooms visited during rapid back/forward navigation could get
  permanently stuck showing no content — even after clicking them in the room
  list — until the app restarted. The subscribe worker that loads a room's
  timeline only cleared `pagination_[room].in_flight` when the room was still
  the active one on return; navigating away mid-flight left `in_flight = true`
  forever, causing every subsequent `onRoomSelected` to bail out immediately.
  Fixed on all four shells (Qt6, GTK4, Win32, macOS) by always clearing
  `in_flight` when the worker completes, regardless of current room.
- feat(gif): GIF preview strip now animates via WebP / GIF frames decoded
  off-thread (the previous approach decoded the heavier MP4 send-form through a
  full video pipeline per cell). `GifResult` carries a separate `strip_url` /
  `strip_mime` (WebP → GIF → MP4 fallback) for display; the MP4-only fallback
  extracts a frame off-thread via the native video decoder. Decoded frames are
  scaled to the cell size and persisted to `MediaDiskCache` so re-search loads
  skip re-downloading.
- fix(video/qt6): reset `QMediaPlayer` source device to `nullptr` between clips
  so Qt's FFmpeg backend rebuilds the demuxer; previously reusing the same
  pointer was treated as a no-op and the second video decoded through stale
  H.264 state.
- fix(video/win32): fix diagonal shearing on hardware-decoded videos — stride
  was computed from the unpadded width instead of the GPU-aligned row stride;
  fix `IMF2DBuffer::Lock2D` detection and probe common GPU alignment values
  (64–2048 bytes) when 2D metadata is absent. Also correct aspect ratio from
  actual decoded dimensions and sync playback rate to sample `PTS` vs the audio
  engine clock instead of a hardcoded 60 fps `Sleep(16)`.
- fix(gif): room-list last-message preview now shows "sent a GIF" for
  `fi.mau.gif` vendor-hint events from bridges.
- feat(gif): when sending a GIF from search results, prefer MP4 → WebP → GIF
  send order so bridges that cannot re-upload WebP receive a `video/mp4`
  `m.video` instead.
- feat(ux): status-bar briefly shows an error message (auto-clears after 4 s)
  when a file drop is refused because the file can't be read or exceeds the
  server upload limit. Implemented once in `ShellBase` (`show_status_message_` /
  `on_show_status_message_ui_` hooks) and wired on all four shells and all
  pop-out windows.
- fix(macos): accounts that never triggered a token refresh kept the old
  per-user Keychain item indefinitely, causing two system access-confirmation
  dialogs on every launch; migration now runs in `load()` (not only `save()`)
  so it happens on the first startup that reads the legacy item.
- perf(media): inline images (MediaImage / MediaThumbnail) are now decoded off
  the UI thread on Qt6, Win32, and macOS, matching GTK4's existing behaviour.
  Decoded frames are posted back to the UI thread via `post_to_ui_`; all three
  decoders (`QImageReader`, WIC, `CGImageSource`) are documented thread-safe.
- fix(media): room avatar was not fetched when `set_room()` is called directly
  (main and pop-out windows) because the `ensure_room_avatar_` path was only
  triggered by room-list paints; a cache miss at `set_room` time now fires the
  fetch.

#### 2026-06-04

- fix(views): drag-and-drop into pop-out room windows now works on all four
  platforms; a new shared `dispatch_file_drop()` in `views/media_drop` owns the
  MIME routing and size guards, replacing the lambda duplicated across the main
  windows; `ShellBase::extract_drop_media_()` virtual lets each shell run its
  media probe retargeted to the correct pop-out compose bar.
- fix(views): pressing Ctrl/⌘+K from a focused pop-out now brings the main
  window forward before opening the quick switcher (GTK4 gains a per-pop-out
  global-scope shortcut that routes to `request_quick_switch_from_popout()`).
- fix(shell): pop-out windows are now torn down before their `ShellBase`
  registry entries on shutdown, preventing use-after-free when a closing pop-out
  posts back to the main shell.
- feat(gif): `/gif <query>` slash command opens an inline GIF search strip
  (Klipy SDK) above the composer. Results animate in a horizontal strip (↑/↓/Tab
  to navigate, Enter to send, Esc to dismiss); chosen GIFs are sent as an
  autoplaying `m.video` carrying the `fi.mau.gif` vendor hint; E2EE rooms
  encrypt the MP4 and thumbnail. The Klipy `customer_id` is derived from the
  local MXID via SHA-256 so no raw identity leaves the device. Wired on all four
  shells (Qt6, GTK4, Win32, macOS) with the shared `GifEngine` / `GifPopup` /
  `GifController`; unit-tested.
- feat(gif): GIF picker strip animates previews in two stages: a static JPEG
  thumbnail appears immediately while the animated WebP/GIF loads in a
  background worker, then replaces it. Each platform uses its own image backend
  (`decode_image_`) and updates `anim_cache_`; GTK4 and Win32 gained the
  `set_anim_cache()` / `update_anim_regions()` hooks they previously lacked.
- feat(media): MSC4278 `Private` mode now exempts the local user's own uploads
  from public-room media suppression (`Off` still blocks everything). The single
  `media_allowed()` pure function is consulted at both the fetch gate
  (`ShellBase`) and the paint-time placeholder predicate (`MessageListView`).
  Adds a truth-table Catch2 test.
- refactor(async): text sends, reactions, pagination, room join/leave/invite-
  accept, and file uploads converted from blocking C++ worker threads to
  fire-and-forget `rt.spawn()` tokio tasks with `IEventHandler` callbacks:
  `paginate_back_async` / `paginate_forward_async`, `accept_invite_async` /
  `decline_invite_async` / `block_invite_async` / `join_room_async` /
  `leave_room_async` / `invite_user_async`, `send_image_async` /
  `send_video_async` / `send_audio_async` / `send_file_async`. Blocking Rust /
  C++ wrappers removed.
- fix(media): animated GIFs and stickers evicted from `anim_cache_` (30 s
  visibility TTL) are now re-fetched when they scroll back into view; `image_
  provider_` falls through to `ensure_media_image_` on a full cache miss; static
  thumbnails are pinned in `thumbnail_cache_` so they are never swept while
  their row is live.
- fix(win32): compose bar lost keyboard focus on window re-activation (Alt-Tab /
  click from background) because `DefWindowProc` restored focus to the D2D
  canvas HWND (no input handler) rather than the compose field; now redirected
  explicitly after `WM_ACTIVATE` when focus would otherwise land on a non-input
  surface.

## v0.1.8 — 2026-06-03

Changes since v0.1.7:

### Summary

- feat(views): pop-out room windows are now reachable and work end-to-end on all four platforms
- feat(views): targeting a room already open in a pop-out raises that pop-out instead of re-opening it in the main window
- feat(views): Ctrl/⌘+K quick switcher
- feat(ui): the room-info panel topic sizes to its wrapped line count (up to 5 lines) instead of a fixed slot
- feat(ui): room tags
- feat(ui): show worker-pool queue depth in the in-flight indicator tooltip ("fetch: N queued · send: M queued") across all four shells
- feat(ui): clicking the system-tray icon navigates to the first unread room
- feat(ui): use adjacent zoom-level tiles as placeholders during map zoom
- perf(media): media downloads are now non-blocking
- refactor(sdk): use the high-level `NotificationSettings` API for per-room notification mode instead of hand-rolled push-rule requests
- perf(ui): fetch room-list avatars lazily on first paint
- build: add Arch-style security hardening as C++ defaults, gated behind `TESSERACT_ENABLE_HARDENING`
- refactor: deduplicate the tray badge constants and the Linux portal notification-ID sanitizer across the four shells
- i18n: add an autogenerated Spanish translation placeholder
- fix(views): pop-out room info panels now load their member list (and the topic-edit / leave-room / ignore-user actions work)
- fix(views): animated inline media and pop-out emoji/sticker pickers now advance frames without requiring mouse motion
- fix(mentions): wire @mention avatars and a live client across all shells, including pop-out windows
- fix(timeline): preserve the scroll position by the row under the cursor instead of by total content-height delta
- fix(video): honor the `fi.mau.loop` / `fi.mau.gif` / `fi.mau.no_audio` hints on Windows and macOS
- fix(video): repack row-padded Media Foundation frames on Windows
- fix(views): keep the emoji shortcode popup's Up/Down navigation alive across keystrokes
- fix(sdk): detect stalled media downloads faster via HTTP-layer timeouts
- fix(ui): count pending media downloads in the in-flight status-bar tooltip
- fix(ui): order the thread list newest-at-bottom to match the message timeline
- fix(media): back off re-requesting media that fails to fetch
- fix(build): drop the `u8` prefix on the in-flight-dot label literals
- fix(build): silence release-build `-Wformat-truncation` / `-Wstringop-overflow` warnings exposed by the hardening flags
- fix(ui): left-align the space nav-bar title and elide it with an ellipsis
- fix(media): bound every media fetch with a per-request timeout so a stalled request can't pin the in-flight indicator or a worker thread
- fix(threads): backfill the full thread list on every panel open
- fix(ui): center emojis vertically in emoji-picker cells on Qt6
- fix(win32): make all tooltips visible on Windows 11
- fix(ui): video frames were invisible on Windows during playback
- fix(ui): compose-bar auto-height on Windows

### Details

#### 2026-06-03

- feat(views): pop-out room windows are now reachable and work end-to-end on
  all four platforms. Ctrl/⌘+click a room tab to pop it out into its own native
  window (the tab closes). The feature (`open_room_in_new_window`) had been
  fully built but never wired to an entry point, so it had never run; wiring it
  surfaced and fixed a batch of bugs — `PopoutRoomWidget::arrange` now sets its
  own `bounds_` (the zero-rect root had been silently dropping every pointer
  event), thread replies no longer leak into pop-out timelines, and a
  use-after-free on the TabBar-owned `room_id` during `tab_popout_room` is
  avoided by copying the id before `tab_close()` rebuilds the bar.
  `wire_room_view_` now wires forward-pagination, media send (image/video/audio/
  file via a new `encode_for_send_` virtual) and image-paste-as-attachment;
  `finish_init_` seeds the window title from cached room info. Per-platform glue
  (pickers, tooltips, link-hover cursor, native text-area overlay) mirrors each
  main window; Win32 also gets a reusable `Win32PickerPopup`.
- feat(views): targeting a room that is already open in a pop-out now raises that
  pop-out instead of re-opening the room in the main window (which would show it
  twice). A shared `ShellBase::focus_secondary_window_` guards `tab_select_room`,
  `tab_open_room`, and `tab_navigate_room` (room-list click, ctrl/⌘+click,
  notification navigation), and the tray-activation handlers raise a popped-out
  unread room via a new `focus_tray_unread_popout_`.
- feat(views): Ctrl/⌘+K quick switcher — a centered command-palette overlay
  (Slack/Discord-style) for jumping between rooms: a native search field with a
  horizontal "Recent" strip and a full, name-filtered room list below. Up/Down
  navigate, Enter/click jump, Escape/click-outside close. Implemented once in the
  shared toolkit (`views/QuickSwitcher`) and mounted as the topmost overlay in
  `MainAppWidget`; visit-order recency is tracked by a new MRU list in `ShellBase`
  recorded at the `after_active_room_changed_` chokepoint. `NativeTextField` gains
  a `set_on_popup_nav` hook so the arrow keys drive the list while the field holds
  focus; each shell wires the accelerator so it fires even while a native edit
  control has focus (Win32 accelerator table, Qt `QShortcut`, GTK
  `GtkShortcutController`, macOS `NSEvent` monitor).
- fix(views): pop-out room info panels now load their member list (and the
  topic-edit / leave-room / ignore-user actions work). `RoomWindowBase` never
  wired `on_fetch_room_members` — the panel fetches members lazily through that
  callback, which only the main windows set — so the panel opened empty. All four
  callbacks are now wired in the shared base (fixing Qt6/GTK4/Win32/macOS at
  once): members fetch on the read pool and pre-cache avatars before populating
  the view; topic/leave/ignore go through a new `run_async_mut_` helper so
  mutations stay ordered relative to sends; leaving a room from its own pop-out
  closes that pop-out.
- fix(views): animated inline media and pop-out emoji/sticker pickers now advance
  frames without requiring mouse motion. The 60 Hz animation tick repainted only
  the main shell's surfaces, so pop-outs froze until an unrelated event forced a
  repaint; `tick_anim_` now also calls a new `RoomWindowBase::repaint_anim_frame`
  on every owned secondary window (Win32/Qt6/GTK4 override it to also repaint
  their visible pickers; macOS shares the singleton picker panels).
- fix(mentions): wire @mention avatars and a live client across all shells,
  including pop-out windows. Pop-out `MentionController`s never set the popup's
  avatar image provider and never prefetched candidate avatars (so they always
  showed initials), and the macOS main window built its controller before the
  session was restored, leaving a null `Client*` snapshot so the popup never
  appeared. A shared `RoomWindowBase::wire_mention_shell_hooks_()` installs a live
  client getter, an avatar prefetch into the shared cache, and the popup's image
  provider; the macOS main window gets the same hooks inline. (Extends the same
  fix landed for the Win32 main window: the controller now reads the current
  client on each fetch via a `Hooks` getter instead of a stale ctor snapshot.)
- fix(timeline): preserve the scroll position by the row under the cursor instead
  of by total content-height delta. When an image, URL-preview card, or voice
  waveform decoded in or above the viewport, the affected row grew and shoved
  every row below it out from under the mouse (and the hover highlight latched
  onto the wrong message). A new row-top anchor (`ListView::ScrollAnchor`, keyed
  by `event_id` via `ListAdapter::row_key()`) captures the row under the cursor
  and its offset, and restores `scroll_y_` after `rebuild_heights` so growth above
  the anchor shifts scroll in lock-step and growth below leaves it untouched.
  Keyless lists (room list, thread list) fall back to the legacy behavior. +4 tests.
- fix(video): honor the `fi.mau.loop` / `fi.mau.gif` / `fi.mau.no_audio` hints on
  Windows and macOS — only the Qt backend had overridden the no-op defaults, so
  looping videos played once and stopped and `no_audio` was ignored. Win32 applies
  `SetLoop`/`SetMuted` to the `IMFMediaEngine` and rewinds the source reader on
  end-of-stream; macOS sets `AVPlayer.muted` and rewinds to `kCMTimeZero` on the
  play-to-end notification.
- fix(video): repack row-padded Media Foundation frames on Windows. A frame whose
  width isn't 16-px-aligned arrives with a stride larger than `frame_w*4`; the
  decode path had handed it to `make_image_from_bgra` as if tightly packed,
  shearing every row and rendering videos diagonally distorted. The real stride is
  now derived from the buffer length (`len / height`) and repacked row-by-row,
  with a bounds guard against a malformed stride/length.
- fix(views): keep the emoji shortcode popup's Up/Down navigation alive across
  keystrokes. The nav handler was installed only on first show but wiped on every
  compose keystroke by `hide_mention_popup_()`, so after the second keystroke the
  arrows fell through to caret movement. Now installed unconditionally on each
  tick, matching the slash-command popup. All four shells.
- fix(sdk): detect stalled media downloads faster via HTTP-layer timeouts — a 10 s
  `connect_timeout` on both reqwest clients, a 60 s matrix-sdk `request_timeout`
  (via a shared `build_sdk_http_client` helper), and a 10 s per-chunk idle timeout
  on `download_url`'s streaming loop, so connection/transfer stalls surface well
  before the outer `tokio::select!` backstop.
- fix(ui): count pending media downloads in the in-flight status-bar tooltip.
  After the async-media rewrite, requests spend time in `pending_media_` before
  the Rust `InFlightGuard` is created (the guard starts only after a semaphore
  permit is acquired), so the tooltip read zero while downloads queued behind the
  bulk lane. The tooltip's second line is now
  "media: N loading · fetch: N queued · send: N queued", refreshed on every
  `pending_media_` change across all four shells.

#### 2026-06-02

- perf(media): media downloads are now non-blocking. Previously every fetch
  (avatars, thumbnails, full images, stickers/emoji, map tiles, URL previews,
  voice/audio) ran as `rt.block_on` and pinned one of only four read-pool worker
  threads for the whole network round-trip, so opening a busy room could flood
  and starve those threads — a slow full-size download or a dead-server URL
  preview blocked the visible avatars the user was waiting on. Downloads now run
  as async tokio tasks bounded by per-lane semaphores (a wide interactive lane
  for avatars/thumbnails, a narrow bulk lane for full-size/preview/tile/voice)
  and complete via a new `on_media_ready` / `on_url_preview_ready` callback, so
  no download ever pins a thread. New FFI: `fetch_media_async`,
  `fetch_url_async`, `get_url_preview_async`, `cancel_media_group`. Switching
  rooms now cancels the previous room's still-pending timeline media (grouped by
  room) so the new room's media isn't stuck behind the old room's flood. The
  voice play/scrub path, which previously froze the UI thread on an uncached
  clip across all four shells, now warms bytes asynchronously and never blocks.
  C++ side: a shared `fetch_media_pipeline_` (disk-read → async fetch → store +
  deliver) plus a UI-thread-only pending-request registry on `ShellBase`.

- feat(ui): the room info panel's topic now sizes to its wrapped line count
  (up to 5 lines) instead of a fixed 80px slot; a longer topic is clipped at
  the cap and reveals the full text via a hover tooltip, mirroring the room
  header. `measure_topic_height_` builds/measures the wrapped layout in
  `arrange()`; the panel bubbles `on_show_tooltip` / `on_hide_tooltip` through
  `RoomView` like the header and compose bar.
- feat(ui): room tags — Favourite / Low-priority switches in the room info
  panel, as two stacked rows between the topic and the member list. Two new
  shared widgets land: `tk::SwitchButton` (settings-style label + sliding
  on/off switch, used here) and `tk::ToggleButton` (accent-filled pill toggle,
  available for reuse). The two tags are mutually exclusive in the UI and
  server-side, backed by matrix-sdk's `Room::set_is_favourite` /
  `set_is_low_priority` (new FFI `set_room_favourite` / `set_room_low_priority`);
  tag state rides on `RoomInfo` (`is_favorite` + new `is_low_priority`) so the
  switches re-sync to authoritative server state on every room update. Wired
  through `RoomView` → `ShellBase` and the popout room windows. +4 widget tests.
  The sync watcher's room-list change-detection fingerprint
  (`room_list_fingerprint`) now includes the favourite / low-priority flags, so
  toggling a tag re-sections the room in the list immediately rather than only
  after a restart (account-data updates carry no recency/unread change, which
  the old fingerprint keyed on exclusively). +3 fingerprint tests.
- refactor(sdk): use the high-level `NotificationSettings` API for per-room
  notification mode instead of hand-rolled push-rule requests; keeps the SDK
  ruleset cache consistent and matches Element's mode resolution.
- fix(ui): order the thread list newest-at-bottom to match the message timeline.
  `ThreadListView` now sorts ascending (newest last), opens scrolled to the
  bottom, and paginates older threads on scroll-up with anchored scroll
  (`preserve_top_through` + `on_near_top`), mirroring `MessageListView`. The
  fixed close-button header overlay stays put under any ordering. Thread-list
  ordering / row-click tests updated.
- perf(ui): fetch room-list avatars lazily on first paint. A new
  `RoomListView::on_room_avatar_needed` callback fires from `paint_room` on a
  cache miss (painted — i.e. visible — rows only), wired once in
  `ShellBase::wire_main_app_widget_` to `ensure_room_avatar_`. The eager
  per-shell "fetch every room" loops are removed, so avatars for rooms in
  collapsed or off-screen sections aren't requested until scrolled into view.
- fix(media): back off re-requesting media that fails to fetch. Empty-result
  fetches (network error / 5xx / timeout) are recorded in a per-key
  exponential-backoff cache (`media_fetch_failed_`, 30 s → 30 min), consulted by
  the four `ensure_*` avatar/media paths and cleared on success or cache-wipe.
  Stops a dead-homeserver avatar (e.g. a forgotten DM) from hammering on every
  sync tick. Mirrors the existing `tile_fetch_failed_` pattern, with a TTL so a
  recovered server reloads without a restart.
- fix(build): drop the `u8` prefix on the in-flight-dot label literals. Under
  GCC 16 a `u8"…"` literal is `const char8_t*`, which no longer converts to
  `const char*`, breaking `gtk_label_new(u8"●")`. Plain `"●"` (the source is
  UTF-8) matches the convention documented in `client/src/emoji.cpp`; applied to
  the Qt6 `QLabel` site too.
- feat(ui): show worker-pool queue depth in the in-flight indicator tooltip
  ("fetch: N queued · send: M queued") across all four shells. `WorkerPool` gains
  an atomic `pending_` counter and an `on_change_` callback fired on enqueue/
  dequeue; `ShellBase::init_pool_callbacks_()` re-posts `on_inflight_ui_()` so the
  tooltip stays current, and Qt6/GTK4 force the displayed tooltip to refresh in
  place so hovering users see live values without re-hovering.
- build: add Arch-style security hardening as C++ defaults (new
  `cmake/Hardening.cmake`, gated behind `TESSERACT_ENABLE_HARDENING`, ON):
  `-fstack-protector-strong`, `-fstack-clash-protection`, `-fcf-protection` /
  `-mbranch-protection=standard`, `-Wformat -Werror=format-security`,
  `-D_GLIBCXX_ASSERTIONS`, `-D_FORTIFY_SOURCE=2` (non-Debug), and link-time
  `-Wl,-z,relro -Wl,-z,now`. Each flag is probed so arch-/platform-specific ones
  skip cleanly; the flag set is gated to the Linux toolchain (macOS and MinGW/MSVC
  Windows keep their native hardening).
- fix(build): silence release-build `-Wformat-truncation` / `-Wstringop-overflow`
  warnings exposed by the hardening flags — size the mm:ss duration buffers to the
  worst case, and replace an unbounded span `memcpy` in `svg.cpp` with a vector
  range constructor.
- fix(ui): left-align the space nav-bar title and elide it with an ellipsis,
  constrained to the sidebar width right of the avatar, so a long space name is
  clipped instead of overflowing under the avatar and back button.

#### 2026-06-01

- fix(media): bound every media fetch with a per-request timeout so a stalled
  or endlessly-retrying request can't pin the in-flight indicator (or a worker
  thread). Each `block_on(select!{ … / stop_fut })` gains a `tokio::time::sleep`
  arm — 30 s for thumbnails/avatars, 120 s for full media; on timeout the
  `InFlightGuard` drops and the read-pool thread frees. Also makes the in-flight
  count order-independent: a new `in_flight_count()` FFI getter is re-read on
  every `on_inflight_changed`, so the dot reflects the authoritative Rust atomic
  regardless of cross-thread notification ordering.
- fix(threads): backfill the full thread list on every panel open. Re-arm
  `threads_reached_start_` on open, and continue the pagination chain from
  `paginate_threads_`'s own completion callback so a watcher notification
  arriving mid-pagination can't break the chain. Previously a re-opened panel
  showed only the most recent threads.
- feat(ui): clicking the system-tray icon navigates to the first unread room.
- refactor: deduplicate the tray badge constants and the Linux portal
  notification-ID sanitizer across the four shells (into `tray_icon.h` /
  `linux_portal.h`).
- fix(ui): center emojis vertically in emoji-picker cells on Qt6.
- fix(win32): make all tooltips visible on Windows 11.
- fix(ui): video frames were invisible on Windows during playback.
- fix(ui): compose-bar auto-height on Windows.
- feat(ui): use adjacent zoom-level tiles as placeholders during map zoom.
- i18n: add an autogenerated Spanish translation placeholder.

## v0.1.7 — 2026-06-01

Changes since v0.1.6:

### Summary

- feat(pins): cross-platform Matrix pinned events
- feat(messagelist): hover action pill
- feat(win32): windowless RichEdit compose bar
- feat(win32): route emoji to Noto Color Emoji via `IProvideFontInfo`
- feat(session): restore all open room tabs across restarts
- feat(compose): add `/spoiler [(reason)] <text>` slash command (MSC2010)
- feat(compose): add `/slap <target>` slash command
- feat(compose): `/` in the composer opens a filtered slash-command popup
- feat(threads): cross-platform Matrix threads UI on top of the MSC3440 SDK/FFI infrastructure landed in `9d99d2e`
- feat(encryption): guided encryption-setup overlay
- feat(settings): cache-stats tooltips in About settings
- feat(compose): wheel-event navigation in autocomplete popups
- feat(status): in-flight HTTP request dot indicator
- feat(i18n): extract user-visible strings for translation
- perf(sdk): suspend the DM presence polling loop while the window is hidden
- fix(win32): full HiDPI fix
- fix(win32): honour dark mode in emoji/sticker pickers and Win32RichEditArea
- fix(win32): scale status bar height with screen DPI
- fix(win32): drop `needs_repaint_` flag
- fix(win32): intercept Ctrl+V image paste before `TxSendMessage`
- fix: per-account recovery/verification banner state
- fix: account picker positioned at top of window on macOS + verification state access
- fix: clicking the compose bar card focuses the text input
- fix(account-picker): prefetch all account avatars on open and repaint on arrival
- fix(oauth): drop UI platform suffix from device display name
- fix(timeline): serialize receipt-refresh into the streaming task
- fix(roomview): clear pinned banner state in `clear_room()`
- fix(settings): refresh sidebar strip after self-avatar change
- fix: place caret at end of compose field after accepting a slash command from the popup
- fix(message-cache): invalidate a room's cached row snapshot when a timeline event arrives for it while it's not selected
- fix(ui): composer Home / End and scroll-to-caret on Windows

### Details

- feat(pins): cross-platform Matrix pinned events — a `PinnedBanner` widget sits above
  the message list and cycles through `m.room.pinned_events`; clicking the banner body
  jumps to the pinned message (in-window scroll when loaded, `subscribe_room_at` fallback
  otherwise). A Pin / Unpin action appears in the hover action pill, gated by the user's
  power level (`can_pin_in_room` checks `m.room.power_levels`). Architecture: new
  `sdk/src/client/pins.rs` with `pin_event` / `unpin_event` (state-event read-modify-write)
  and `can_pin_in_room`; `RoomInfo` carries a `pinned_events: Vec<PinnedEvent>` resolved via
  `Room::load_or_fetch_event` (cache → SQLite → `/event/{id}` fallback); pin changes flow
  through the existing `on_rooms_updated` path, so no new FFI callback is needed.
  `MessageListView` gains `set_can_pin` + `set_pinned_event_ids`; all four shells
  (Qt6, GTK4, Win32, macOS) wire two new `RoomView` callbacks. 11 new tests.
- feat(messagelist): hover action pill — collapse the per-button hover strip into a single
  rounded pill of square cells (reply / thread / react / edit / redact / pin) anchored to
  the top-right of each row. Cells share one outer outline separated by 1 px dividers;
  the hovered cell gets a subtle pressed fill. The `+react` chip moves onto the pill for
  rows with no reactions and stays at the end of the reactions strip when reactions exist.
  Redacted and unable-to-decrypt rows suppress the react entry.
- feat(win32): windowless RichEdit compose bar — replaces the windowed RICHEDIT50W child
  HWND with a windowless `ITextServices2`-driven control using Direct2D / DirectWrite
  rendering. Implements `ITextHost2` (~51 pure virtuals); `TxDrawD2D` paints directly into
  the surface's render target so colour emoji (COLR/CPAL via DirectWrite) appear correctly
  in the compose bar. All existing NativeTextArea behaviour preserved (replace_range,
  @-mention pills, clipboard image paste, slash-popup nav, Up-to-edit-last, IME).
- feat(win32): route emoji to Noto Color Emoji via `IProvideFontInfo` — implements the
  `IProvideFontInfo` interface on `Win32RichEditArea` and the main `Win32Canvas` text
  layouts, directing the DirectWrite font fallback chain to use Noto Color Emoji for
  emoji codepoints in all message rows (as already done for Qt6 / GTK4 / macOS).
- feat(session): restore all open room tabs across restarts — the `im.gnomos.tesseract`
  account-data event now carries an `open_rooms` JSON array (all tab room IDs in visual
  order) alongside the existing `last_room` active-tab field. On every room navigation
  the full tab list is serialised and written to the homeserver; on startup each shell
  reads `PrefsData::open_rooms` into `AccountSession` and passes it to a new
  `ShellBase::try_restore_tab_session_()` helper that pre-populates `tabs_` and fires
  `on_tab_state_changed_ui_()` once, reconstructing the full tab bar in a single pass
  with no inter-tab flickering. Account switching clears `tabs_` to prevent the previous
  account's tabs bleeding through. Backward-compatible: old prefs with only `last_room`
  auto-populate `open_rooms = {last_room}` on parse. The prefs serializer was migrated
  from hand-rolled JSON to `nlohmann/json`. 4 new unit tests; wired on all four shells.
- feat(compose): add `/spoiler [(reason)] <text>` slash command (MSC2010) — sends an
  `m.text` event with the spoiler content wrapped in a `data-mx-spoiler` span; the
  plain-text body is prefixed with `(Spoiler)` / `(Spoiler: reason)`. A new
  `markdown_inline_to_html` helper produces the HTML body without block wrapping.
- feat(compose): add `/slap <target>` slash command — classic IRC trout-slap; dispatched
  as an `m.emote` reading "slaps \<target\> around a bit with a large trout".
- fix(win32): full HiDPI fix — `DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2` means all
  Win32 APIs return physical pixels while D2D draws in DIPs; mixed coordinate spaces
  broke layout, input dispatch, native controls, popups, and pickers at any scaling above
  100%. Root cause fixed at the `host_win32` boundary: mouse coords now converted to DIPs
  before dispatch; `set_rect()` scales logical bounds → physical px for `SetWindowPos`;
  `natural_height()` returns logical px; all popup and picker `SetWindowPos` calls use
  DIP-to-physical helpers.
- fix(win32): honour dark mode in emoji/sticker pickers and Win32RichEditArea — the
  picker popup HWNDs and the windowless RichEdit now respond to the app's theme setting
  and switch between light and dark background / text colours correctly.
- fix(win32): scale status bar height with screen DPI — the status bar HWND height is now
  derived from the logical font height multiplied by the DPI scale factor instead of a
  hardcoded pixel value.
- fix(win32): drop `needs_repaint_` flag — the flag caused `WM_PAINT` to fire
  continuously, starving the animation timer and pegging CPU at idle. Replaced by the
  standard `InvalidateRect` / `ValidateRect` cycle.
- fix(win32): intercept Ctrl+V image paste before `TxSendMessage` — the windowed EDIT
  control was consuming `WM_PASTE` before the app's clipboard-image handler ran.
- fix: per-account recovery/verification banner state — `recovery_banner_dismissed`,
  `recovery_key_chosen`, `verification_banner_dismissed`, and `unverified` are now stored
  in `AccountSession` and saved/restored by every shell's `switch_active_account`, so
  dismissing a banner on one account no longer silences it on another. `EventHandlerBase`
  guards `handle_verification_state_ui_` to only fire for the active account while always
  persisting state. `recover()` returns a human-readable error on
  `SecretStorageError::MissingKeyInfo`.
- fix: account picker positioned at top of window on macOS + verification state access —
  the account picker popover was anchored at the wrong point; now correctly opens at the
  top of the sidebar. Also exposes `unverified_` / `verification_banner_dismissed_` via
  `using` declarations in `MacShell`.
- fix: clicking the compose bar card focuses the text input — a click anywhere on the
  compose bar's surrounding card area now forwards focus to the `NativeTextArea`.
- fix(account-picker): prefetch all account avatars on open and repaint on arrival —
  previously only the active account's avatar was loaded; inactive account rows showed
  blank discs until hovered.
- fix(oauth): drop UI platform suffix from device display name — device names registered
  during OAuth no longer include a platform tag, matching the behaviour of Element and
  other clients.
- fix(timeline): serialize receipt-refresh into the streaming task — the read-receipt
  refresh was racing the timeline streaming task; routing it through the same `select!`
  loop prevents the data race.
- fix(roomview): clear pinned banner state in `clear_room()` — the banner's pinned-events
  list was not reset on room deselect, leaving stale pin data visible briefly on the
  next room open.
- fix(settings): refresh sidebar strip after self-avatar change — changing the account
  avatar in profile settings now immediately updates the avatar shown in the sidebar
  identity strip.
- fix: place caret at end of compose field after accepting a slash command from the popup.
- feat(compose): `/` in the composer opens a filtered slash-command popup —
  arrow keys / Tab accept, Escape dismisses. Initial command set:
  `/me <action>` (m.emote) and `/shrug` (text macro). Wired in all four
  shells (Qt6, GTK4, Win32, macOS) following the same per-shell
  `ShortcodePopup` hosting pattern. New shared widget
  (`SlashCommandPopup`) + stateless engine (`SlashCommandEngine`) +
  central registry (`available_commands()` in `SlashCommands.{h,cpp}`).
- perf(sdk): suspend the DM presence polling loop while the window is hidden — the per-minute `GET /_matrix/client/v3/presence/{userId}/status` fan-out across every DM counterpart produces data that is only visible while the room list is on-screen, so polling while minimized/unfocused is pure waste. `ShellBase::notify_window_active_` now flips `presence_polling_enabled` off on focus loss and back on (with an immediate one-shot kick via new `Client::poll_presence_now`) on focus regain, so contacts don't appear stale for up to a minute after un-minimize. Gated by the same `Settings::send_presence` flag that `handle_send_presence_toggle_` owns — users who disabled presence in the Privacy tab are not silently re-enabled by a focus change. The poll body is refactored into a free `async fn poll_presence_once(...)` shared by the 60 s loop and the on-focus kick; the 403-Forbidden cache moves onto `ClientFfi` so both call sites share it. No platform-shell changes — all four shells already emit the active/inactive signal.
- feat(threads): cross-platform Matrix threads UI on top of the MSC3440 SDK/FFI infrastructure landed in `9d99d2e`. A new RoomHeader threads button toggles a right-side panel (60/40 split with the main message list) that hosts either a `ThreadListView` (all threads in the current room, sourced from `Client::list_room_threads`) or a `ThreadView` (one open thread + its own ComposeBar that routes to `Client::send_thread_message`). `ShellBase` owns a `Closed`/`List`/`Open` state machine; a pure `compute_thread_transition_` static function returns a side-effects descriptor that an applier maps onto `subscribe_thread` / `subscribe_room_threads` calls. `EventHandlerBase` marshals the four `on_thread_*` SDK callbacks + `on_threads_updated` to new `ShellBase::handle_thread_*_ui_` virtuals gated on `(current_room_id_, current_thread_root_)`. In-thread events skip the main `MessageListView` (short-circuit in `handle_message_*_ui_` + defence-in-depth filter in `MessageListView`). `MessageListView` gains thread-preview chips under roots that have replies, plus `set_dimmed` / `set_highlighted_event` used by `RoomView` while a thread is active (scrolls the root into view and dims the surrounding list). `ThreadView` composes a reused `MessageListView` + `ComposeBar` and strips `thread_root_id` from rows before forwarding so the inner filter doesn't drop them. All four shells wire four RoomView callbacks (`on_threads_button_clicked`, `on_thread_open_requested`, `on_thread_close_requested`, `on_thread_send`) to the new ShellBase entry points; a `RoomSwitch` transition fires before every `current_room_id_` assignment so the panel auto-closes on room change. 48 new Catch2 tests across 6 new test files; suite at 535/535.
- fix(message-cache): invalidate a room's cached MessageRowData snapshot when a timeline event arrives for that room while it's not selected — `handle_message_inserted_ui_` / `_updated_ui_` / `_removed_ui_` previously skipped the live-view update for non-current rooms but left any cached snapshot stale, so the next navigation briefly painted the old rows before the live `on_timeline_reset` overwrote them. A new private `invalidate_message_cache_(room_id)` helper drops the entry from both `message_cache_` and `message_cache_lru_`; the three handlers were restructured so the `else` (non-current-room) branch hangs off the room-id comparison alone, not the combined `&& room_view_` guard. 6 new Catch2 tests.
- feat(encryption): guided encryption-setup overlay — `EncryptionSetupOverlay`, a shared widget wired on all four shells, walks new-account users through cross-signing setup: `Intro` → `ChooseMethod` (recovery key or passphrase) → `ShowKey` / `Progress` → `Done`; a `Recover` path goes `Intro` → `EnterKey` → `Progress` → `Done`. Callbacks (`on_enable_recovery`, `on_recover`, `on_request_sas`, `on_close`) drive the underlying SDK calls; `advance_progress` / `report_error` update the progress step once async operations resolve. `ShellBase` gates the overlay on `encryption_setup_shown_` / `encryption_setup_dismissed_` to prevent double-raise and post-dismiss reappearance. 18 new tests.
- feat(settings): cache-stats tooltips in About settings — hovering the "Local cache" row in the About/Storage section now fires `on_show_tooltip` with the entry count and byte total; all value-column cells are laid out with a common x offset so numbers align across rows; the SDK store row produces no tooltip since byte-level tracking is not available there. 3 new tests.
- feat(compose): wheel-event navigation in autocomplete popups — the slash-command, shortcode, and @mention popups now respond to mouse-wheel events, scrolling the suggestion list exactly as Up/Down arrow keys do.
- feat(status): in-flight HTTP request dot indicator — a small coloured dot in the status bar reflects the number of currently in-flight Matrix API requests: green (0–1 requests), amber (2–10), red (>10). Hovering the dot shows a tooltip with the exact count. Wired across Qt6, GTK4, Win32, and macOS (the macOS shell receives its status bar in the same pass; previously it had none).
- fix(ui): composer Home / End and scroll-to-caret on Windows — `Home` now moves the insertion point to the start of the logical line and `End` to the end; after either keystroke the control scrolls to keep the caret visible. Matches existing behaviour on Qt6 and GTK4.
- feat(i18n): extract user-visible strings for translation — all user-facing strings in shared views and shells are now wrapped with the platform translation macro (`tr()` on Qt6, `_()` on GTK4) and the `.ts` / `.pot` templates regenerated. macOS `NSLocalizedString` and Win32 `LoadString` wiring remain deferred.

## v0.1.6 — 2026-05-24

Changes since v0.1.5:

### Summary

- feat(invites): room invitations section with accept/decline/block
- feat(settings): Privacy tab with presence toggle and room key export/import
- feat(settings): storage size display and cache-clear in About tab
- feat(room-list): room-list previews populated from background backfill
- feat(compose): SVG icons and tooltips in ComposeBar
- perf(tk/qt6): pre-shaped `QStaticText` for single-line draws
- perf(room-list): `TextLayout` objects cached in the room-list adapter
- perf(message-list): trigger back-pagination 1 viewport before reaching the top
- perf(list-view): skip `paint_row()` for rows outside the repaint clip
- perf(settings): suppress repaints when hover stays on the same tab
- fix(login): homeserver discovery was not triggered for the pre-populated default URL
- fix(sdk): enter tokio runtime context in blocking FFI methods
- fix(settings): preserve state store in `clear_caches` to keep room list
- fix(room-list): `on_scroll` incorrectly fired on every backfill `set_rooms` call
- fix(room-list): rooms with unknown last-activity timestamp were misclassified as inactive
- fix(receipts): read-receipt chips (avatar + name) were missing after member list fetch
- fix(backfill): `on_rooms_updated` called O(n) times instead of O(1)
- fix(image-packs): HTTP fallback results were not cached
- fix(message-list): scrollbar thumb drag blocked by text-selection hit-test
- fix(tk): single-line text spilled across hard line breaks on all backends
- fix(macos): animated room-list previews stopped advancing without mouse movement
- fix(mingw): cross-compile Win32 from Linux via MinGW-w64

### Details

- feat(invites): room invitations section with accept/decline/block — a new "Invitations" section appears at the top of the room list for pending Matrix room invites (DM and group). Clicking an invite opens an `InviteCard` overlay in the chat panel showing the inviter's avatar, room name, and details, with Accept and Decline buttons; DM invites also offer a Block action (decline + ignore the sender). Accepting a DM invite automatically persists `m.direct` so the room lands in the DM section rather than the general room list. The full stack: `InviteInfo` + `accept/decline/block_invite` FFI (Rust), `on_invites_updated` callback marshalled through `EventHandlerBase`, per-account invite storage and avatar prefetch in `ShellBase`, `InviteCard` widget and `kSecInvites` section (index 0) in `RoomListView`, slot in `MainAppWidget`; wired across all four shells. 478 C++ tests, 150 Rust tests.
- feat(settings): Privacy tab with presence toggle and room key export/import — a new "Privacy" settings tab with two groups. "Presence" has a single checkbox "Send and receive presence status" that controls both outgoing publishing (`PresenceTracker`) and the Rust-side 30 s polling loop (via an `Arc<AtomicBool>` flag on `ClientFfi`); the setting survives app restarts via a new `send_presence` field in `app_settings.json`. "Encryption" has two buttons: "Export room keys…" and "Import room keys…" which orchestrate a passphrase-prompt → file-picker → async SDK call chain; the high-level `Encryption::export_room_keys` / `import_room_keys` APIs from `matrix-sdk` handle the Megolm key file format and encryption. All four shells provide native dialogs: `QInputDialog`/`QFileDialog` (Qt6), `GtkFileChooserNative`/`gtk_dialog_new_with_buttons` (GTK4), in-memory `DLGTEMPLATE`/`OPENFILENAMEW` (Win32), `NSAlert+NSSecureTextField`/`NSSavePanel` (macOS). 476 C++ tests, 150 Rust tests.
- feat(settings): storage size display and cache-clear in About tab — the About settings page now shows a "Storage" section at the bottom-left (natural width, not page-spanning) with "Local cache" and "SDK store" size rows computed asynchronously when settings opens, and a destructive "Clear all caches" button (with confirm dialog) that wipes the media disk cache, `waveforms.db`, and the matrix-sdk event store then refreshes the displayed sizes; in-process state is unaffected — credentials and active sessions survive. Wired on all four shells (Qt6, GTK4, Win32, macOS). 476 C++ tests, 150 Rust tests.
- feat(room-list): room-list previews populated from background backfill — `room.latest_event()` is only updated by the live sync loop, so rooms whose most-recent event arrived solely through back-pagination had blank preview rows. `backfill_room_silent` now extracts a preview directly from the paginated timeline items (`preview_from_timeline_content`) and stores it in a persistent `backfill_previews` cache on `ClientFfi`; `apply_backfill_previews` patches these into every `on_rooms_updated` emission (backfill task and both sites in the room-info watcher) so a sync-triggered room update no longer erases the preview immediately after it appears.
- feat(compose): SVG icons and tooltips in ComposeBar — the emoji, sticker, voice, and voice-stop buttons in `ComposeBar` now use crisp SVG icons (nanosvg + nanosvgrast, vendored headers) instead of Unicode glyph text. A new `tk::rasterize_svg` free-function renders any SVG to an RGBA pixel buffer and `create_image_rgba` (implemented on Qt6, GTK4, and macOS/CoreGraphics) converts it to a backend `tk::Image` for cache and draw. `dispatch_pointer_move` is overridden in `ComposeBar` so pointer-move events reach `on_pointer_move` even when the native text area captures the mouse; this also enables `on_show_tooltip` callbacks that display a centred overlay tooltip (matching the emoji/sticker picker style) on hover for each button.
- fix(login): homeserver discovery was not triggered for the pre-populated default URL — `set_text()` does not fire `on_changed`, so the "New here? Create an account" link and other capability-gated elements were never shown for the initial `matrix.org` value. `hs_changed_()` is now called explicitly in `init_with_field()` and `reset()` (invoked when the user taps Add Account) so probing runs without requiring the user to type. 2 new Catch2 tests.
- fix(sdk): enter tokio runtime context in blocking FFI methods — methods invoked from C++ worker threads (`send_read_receipt`, `mark_room_as_read`, `accept_invite`, `decline_invite`, `block_invite`, `leave_room`, `get_room_members`, `ensure_members`, and `set_topic`) now call `rt.enter()` so any internal matrix-sdk code that spawns futures or uses `tokio::time` resolves against the correct runtime handle; omitting the guard caused panics after logout on several of these paths. 150 Rust tests.
- fix(settings): preserve state store in `clear_caches` to keep room list — the original `clear_caches` implementation deleted the matrix-sdk SQLite store including the state store, which caused the room list to be empty after the app restarted; only the event cache portion should be wiped. The 12-line manual deletion block is removed and replaced with the SDK's own `clear_caches()` which correctly targets just the event store.
- fix(room-list): `on_scroll` incorrectly fired on every backfill `set_rooms` call — the debounce was reset unconditionally, triggering a scroll re-classification even when the set of visible rooms had not changed. `on_scroll` is now only fired when the visible room set differs from the previous call, preventing spurious inactive-room reclassification during backfill.
- fix(room-list): rooms with unknown last-activity timestamp were misclassified as inactive — `classify_room_section` compared a zero `last_activity_ts` against the inactivity threshold and placed rooms whose timestamp had not yet been populated into the Inactive section. The classifier now treats `last_activity_ts == 0` as unknown and keeps those rooms in their normal section; `BackfillPreview` and the room-info watcher both persist the timestamp so it is eventually populated for all rooms.
- fix(receipts): read-receipt chips (avatar + name) were missing after member list fetch — `on_read_receipts_changed` fired before `ensure_members` completed and the member map was empty, so chips showed only bare user IDs. After `fetch_members` resolves, the timeline items are re-emitted via `on_message_updated` so receipt chips rebuild with the now-populated member data.
- fix(backfill): `on_rooms_updated` called O(n) times instead of O(1) — the backfill loop emitted a separate `on_rooms_updated` for every room it processed, queuing hundreds of sequential full room-list rebuilds on large accounts. The loop now batches all updates and emits a single `on_rooms_updated` per backfill cycle.
- fix(image-packs): HTTP fallback results were not cached — the image-pack loader fell back to a plain HTTP fetch when a media source was not in the SDK media cache, but it never stored the result, so every render cycle re-requested the same URL and spammed the server. HTTP fallback bytes are now written to the session HTTP cache on success.
- fix(message-list): scrollbar thumb drag blocked by text-selection hit-test — `MessageListView::on_pointer_down` ran the full message-content hit suite (including `char_index_at`) before the base `ListView` checked for a scrollbar-thumb press; a click on the scrollbar over a text row was claimed by text selection and subsequent drag events went to text selection instead of scrolling. The scrollbar thumb hit-test is now promoted to run first, matching the priority comment already in `ListView::on_pointer_down`.
- fix(tk): single-line text spilled across hard line breaks on all backends — `QPainter::drawText`, DirectWrite, CoreText, and Pango all honour embedded line separators (LF, CR, VT, FF, NEL, U+2028, U+2029) as hard breaks even with word-wrap disabled, so a `wrap=false` layout containing newlines rendered across multiple lines while `measure()` reported only one — silently overflowing fixed-height containers (reply-quote cards, compose reply-preview banner). A new `tk::fold_hard_breaks_utf8()` helper in `canvas.h` is applied in every backend's `build_text()` when `!s.wrap`, replacing separators with spaces so single-line is genuinely one line. The compose-bar reply preview banner also now collapses `\n`/`\r` in `set_reply_to` and bounds both text lines with `max_width` + `TextTrim::Ellipsis`.
- fix(macos): animated room-list previews stopped advancing without mouse movement — the frame-advance timer only ticked when a pointer-move event arrived; the timer is now driven independently of input so GIF/animated WebP previews in the room list play continuously.
- fix(mingw): cross-compile Win32 from Linux via MinGW-w64 — three MinGW header divergences from the MSVC SDK are patched in `canvas_d2d.cpp` (`<cmath>` missing; `IDWriteFactory3::CreateFontFaceReference_` trailing-underscore naming; `IDWriteFactory5::CreateFontSetBuilder` takes `IDWriteFontSetBuilder1**`). `CMakeLists.txt` moves D3D11/DXGI into `tesseract_tk` `PUBLIC` so GNU ld sees them after the archive that needs them, and extends the opus `find_library` call to cover MinGW. Two new CMake presets (`mingw-debug` / `mingw-release`, Linux-only) plus a `mingw-x86_64.cmake` toolchain file with `CMAKE_CROSSCOMPILING_EMULATOR=wine` so `catch_discover_tests` can enumerate tests on the build host.
- perf(tk/qt6): pre-shaped `QStaticText` for single-line draws — `QPainter::drawText()` with a plain string re-shapes glyphs on every call; `QFontMetricsF::elidedText` also ran per frame on elided layouts. `QtTextLayout` now pre-builds a `QStaticText(AggressiveCaching)` in its constructor so `draw()` submits pre-shaped data via `drawStaticText()`; multi-line wrap layouts fall back to `QTextLayout::draw()` which also avoids re-layout after the first `ensure_ql_()` call. Combined with the TextLayout object cache below, this removes all per-frame text work from the ~60% hot draw path.
- perf(room-list): `TextLayout` objects cached in the room-list adapter — previously every `paint_row()` call rebuilt a `TextLayout` for the room name and preview text from scratch; a name/preview keyed cache in the adapter reuses existing layouts across frames, eliminating the dominant allocation hot-spot in the room-list repaint loop.
- perf(message-list): trigger back-pagination 1 viewport before reaching the top — the paginate-back call was fired only when the scroll offset reached the very top of the loaded content, causing a visible stall as new items were fetched; it now fires when the user is within one viewport height of the top so content loads before it is needed.
- perf(list-view): skip `paint_row()` for rows outside the repaint clip — `ListView::paint` now tests each row rect against the `PaintCtx` clip before calling the row painter; rows that do not intersect the dirty region are skipped entirely, reducing per-frame work in long lists during small incremental repaints.
- perf(settings): suppress repaints when hover stays on the same tab — `SideTabView::on_pointer_move` now records the previously highlighted tab and only requests a repaint when the hovered tab actually changes, eliminating continuous repaint traffic while the mouse rests over a settings tab.

## v0.1.5 — 2026-05-23

Changes since v0.1.4:

### Summary

- feat(mentions): `@mention` autocomplete, pills, and `m.mentions`
- feat(timeline): syntax highlighting for fenced code blocks
- feat(dm): open an existing DM from the user profile panel instantly
- feat(login): account registration via OIDC `prompt=create`
- feat(roomlist): group inactive rooms into a fifth section
- feat(notifications): per-room notification settings in `RoomInfoPanel`
- feat(threads): expose Matrix threads (MSC3440) to the C++ level
- refactor(shells): hoist shared shell logic into `ShellBase`
- perf(roomlist): cache space children asynchronously
- perf(anim): stop full-window repaints for animated images
- build(ci): GitHub Actions release packaging
- fix(gtk4): make the GTK4 shell usable at all
- fix(gtk4): decode media off the UI thread to stop a multi-second startup freeze
- fix(session): persist rotated OAuth refresh tokens to the secret store
- fix(qt6): hide native search/composer overlays when the image or video viewer is open
- fix(session): store SDK account data under `data_dir()` instead of `config_dir()`
- fix(macos): unblock the x86_64 build broken by the stale CommandLineTools libc++
- fix(room): hide the compose input overlay after the active room closes
- fix(windows): emoji/sticker pickers follow the main window when it moves
- fix(ui): room-list row centering, macOS picker popups, larger emoji cells

### Details

- fix(gtk4): make the GTK4 shell usable at all — three fixes to a shell that aborted on startup so none of its paths had ever run: the tray drops `libayatana-appindicator3` (which pulled libgtk-3 into the process and made `gtk_init()` abort) for a pure `org.kde.StatusNotifierItem` + `com.canonical.dbusmenu` implementation over GDBus; the user-strip right-click menu now hit-tests the lower-left strip instead of only sticker rects, so Settings / Add-Account / Log-Out / Quit fires; and image send flattens onto opaque white before JPEG encoding, since the compress path failed on any pixbuf with an alpha channel.
- fix(gtk4): decode media off the UI thread to stop a multi-second startup freeze — gdk-pixbuf now routes image loading through glycin, which decodes in a sandboxed subprocess and blocks the calling thread; `on_media_bytes_ready_` ran that decode on the UI thread, freezing the window while room avatars loaded at startup. Decode now runs on a worker (`run_async_`) and only the `make_image` + cache store is posted back to the UI thread, with a pre/post cache check to avoid a double-store when concurrent fetches race on the same key.
- refactor(shells): hoist shared shell logic into `ShellBase` — moved the four native shells' duplicated view pointers, Tier-1 event hooks, timeline/message handlers, and provider-lambda factories into `ShellBase` (Qt6 / GTK4 / Win32, with macOS following via the `MacShell` composition). Behaviour-preserving; the shells now differ only in genuinely platform-specific wiring. 475 C++ tests pass.
- perf(roomlist): cache space children asynchronously — `Client::space_children()` calls `rt.block_on()` internally, parking the UI thread on a SQLite read on every `refresh_room_list()` (up to twice per refresh when spaces are present) and producing visible jank on large room lists. A new `ShellBase::update_space_children_cache_()` spawns one worker after each `rooms_` update, fetches all space children off-thread, and posts results back, triggering a re-render only when the cache actually changed.
- perf(anim): stop full-window repaints for animated images — animated GIF/sticker/emoji images drove the 60 Hz frame timer to repaint the whole surface forever, because `anim_cache_` is never evicted and the timer only stopped when it was empty. `AnimImageCache` gains a visibility-gated timer (`any_visible()` lets each shell stop it once nothing animated is on screen) plus partial repaints via a new `PaintCtx::AnimDamageSink` that Qt6/macOS use to invalidate just the animated rects (`update(QRect)` / `setNeedsDisplayInRect:`); GTK4 drops the wasteful per-frame relayout instead, and Win32's D2D present is unchanged.
- fix(session): persist rotated OAuth refresh tokens to the secret store — the synchronous save-session callback still wrote to `accounts/<uid>/session.json`, which after the `SecretStore` migration holds only a sentinel that `load_account()` ignores. On a homeserver that rotates refresh tokens (MAS), an unclean shutdown that aborted the async `TokensRefreshed` watcher left the rotated token only in that dead file, so the next launch restored a stale token and got `invalid_grant` → spurious logout. The synchronous callback now routes through a new `persist_session` FFI to `SessionStore::save_account` (the authoritative store), matching the async and `stop_sync` paths; the unused `atomic_save_session` helper is removed.
- fix(qt6): hide native search/composer overlays when the image or video viewer is open — `any_modal_open_()` gated the native text overlays (room search box, composer textarea) only on `ConfirmDialog` and `RoomView` panels, so the fullscreen image/video viewers left those `QWidget`s and their placeholder text floating above the viewer. The viewers are now included in the check.
- fix(session): store SDK account data under `data_dir()` instead of `config_dir()` — per the XDG spec the matrix-sdk SQLite store and session blobs are state/data, so the per-account `accounts/<uid>/` tree (each with `session.json` + `matrix-store/`) and the `accounts.json` index now live under `~/.local/share/tesseract` on Linux; only `app_settings.json` stays in `~/.config/tesseract`. New `tesseract::data_dir()` ([client/src/paths.cpp](client/src/paths.cpp)) resolves `$XDG_DATA_HOME/tesseract` (or `~/.local/share/tesseract`) on Linux and returns `config_dir()` on Windows/macOS (which have no data/config split). `SessionStore::migrate_legacy_layout()` is reworked into a three-state machine — already-migrated, relocate a multi-account `accounts/` tree left under `config_dir()` by older builds (new `migrate_config_accounts_to_data()`, moves the tree first and `accounts.json` last so the index stays a crash-safe completion sentinel, with rollback), or the existing pre-multi-account single-account migration (now writing into `data_dir()`). No Rust or UI-shell changes — shells call `SessionStore::account_dir`/`sdk_store_dir`/`load_index`, which auto-retarget. 3 new C++ tests (config→data relocation, data-dir no-op, `data_dir()` shape).
- fix(macos): unblock the x86_64 build broken by the stale CommandLineTools libc++ — cxx 1.0.194's `cxx.h` unconditionally includes `<ranges>` under C++20 (absent from CommandLineTools libc++ v8000), fixed by substituting the macOS SDK's modern libc++ via `-nostdinc++` + `-isystem` for CXX and OBJCXX; the newer libc++ also made `path& operator=(string_type&&)` ambiguous at six `pending_login_temp_dir_ = {}` sites (replaced with `.clear()`), needed the missing `-framework UniformTypeIdentifiers` link, and required capturing `send_message`'s `tesseract::Result` as `auto` to match the other shells.
- feat(mentions): `@mention` autocomplete, pills, and `m.mentions` — typing `@` in the composer opens a member-filter popup (with `@room`, keyboard nav, click-to-accept) and inserts an inline mention pill: a native chip on Qt6 (`QTextImageFormat`), GTK4 (`GtkTextChildAnchor`), and macOS (`NSTextAttachment`); Win32 inserts registry-tracked plain `@Name` text (a styled chip needs an EDIT→RichEdit migration, deferred). On send the draft becomes a plain `body` (display names), an HTML `formatted_body` with `matrix.to` mention links, and the intentional-mentions `m.mentions` field — derived in the Rust SDK by scanning the outgoing anchors (`@room` sets `mentions.room` and is rewritten to plain text). Received `matrix.to` user links and a literal `@room` render as themed rounded pills via a new `TextSpan` background field, drawn in `MessageListView` for all four canvas backends; clicking a pill opens the user's profile panel (resolved from room members) instead of a browser. Shared `MentionEngine` / `MentionPopup` / `MentionController` + `client/build_mention_message`; wired into the main window and pop-out on all four shells. Verified on Qt6; GTK4 builds clean; macOS + Win32 written but unverified (no toolchain in the dev env). 144 Rust tests + 465 C++ tests.
- feat(timeline): syntax highlighting for fenced code blocks — messages with a `` ``` ``-fenced block now render with per-token syntax colors that respect light/dark mode. New Rust `highlight_code(code, lang, dark)` free-function FFI uses the `syntect` crate (`default-features = false, features = ["default-fancy"]` — pure-Rust regex, no oniguruma C dep) to tokenize and return per-run RGB from a light (`InspiredGitHub`) or dark (`base16-ocean.dark`) theme; unknown/absent languages return empty so the caller falls back to plain monospace. The C++ wrapper `tesseract::highlight_code` (`client/src/highlight.cpp`) adds a bounded, thread-safe LRU keyed by `(dark, lang, code)` because `html_to_spans` reruns on every measure/paint. `markdown_to_html` now emits `<pre><code class="language-X">` (first info-string token, sanitized to `[a-z0-9+#._-]` so it can't break out of the class attribute) and the shared `html_to_spans` gained a `dark` parameter plus a code-block capture path that reads the `language-X` class, entity-decodes the source, and emits per-token colored `tk::TextSpan`s (new `has_color` / `color` fields). Per-span foreground color is implemented in all four canvas backends: Qt6 (`<span style="color">`), GTK4/Pango (`<span foreground>`), macOS CoreText (`kCTForegroundColorAttributeName`), and Win32 Direct2D (per-range `SetDrawingEffect` brush honored in `CubicEmojiTextRenderer::DrawGlyphRun`). 5 new Rust tests + 11 new C++ tests.
- fix(room): hide the compose input overlay after the active room closes — `clear_room()` dropped `has_room_` so `arrange()` skipped the compose bar, but its cached text-area rect went stale and shells kept overlaying the native input over the brand view. `compose_text_area_rect()` now returns an empty rect when no room is active.
- feat(dm): open an existing DM from the user profile panel instantly — `on_open_dm` now checks the locally cached room list for a direct room whose `dm_counterpart_user_id` matches and navigates synchronously instead of waiting on the async `get_or_create_dm` round-trip; falls back to async creation only when no DM exists. Shared `ShellBase::find_existing_dm` (pure, unit-tested) wired through all four shells. 5 new C++ tests.
- feat(login): account registration via OIDC `prompt=create` — a capability-gated "New here? Create an account" link on the login screen. `oauth::begin` gains a register flag that adds `prompt=create`, and a new `homeserver_supports_registration` probe checks the OAuth server metadata's `prompt_values_supported` for `create`; the shared `LoginView` shows the link only when the resolved homeserver advertises support (generation-guarded probe fired on discovery resolve) and drives the same OAuth browser-loopback routine. No per-shell wiring; legacy `/register` and non-OAuth homeservers are out of scope. (The FFI param is `register_account`, not `register`, since cxx emits it into C++ where `register` is a keyword.)
- feat(roomlist): group inactive rooms into a fifth section — Appearance settings gain a "Room list" group with a "Group inactive rooms" toggle and an inactivity-period selector (1 week–6 months, default 1 month; a local `app_settings.json` preference). When enabled the room list shows a fifth, default-collapsed "Inactive" section holding DMs and Rooms with no activity past the threshold; favorites and spaces are never grouped, the section is hidden when empty, and a room reclassifies out of it automatically when new activity arrives. Classification is a pure, unit-tested `classify_room_section()` helper in the shared `RoomListView`; wired through all four shells.
- feat(notifications): per-room notification settings in `RoomInfoPanel` — a Notifications section with a four-option dropdown (Default / All messages / Mentions / Off) mapped to Matrix per-room push rules (`RuleKind::Override` + `EventMatch` for "off", `RuleKind::Room` for "all"/"mentions", no rule for "default"). New shared `tk::ComboBox` widget — a 32 px dropdown with an overlay popup, lazy `TextLayout` caching, scroll-aware placement via `set_popup_clip()`, and an overridden `contains_world()` so expanded rows outside `bounds_` stay hit-testable. Wired through `RoomView` → `ShellBase::wire_main_app_widget_()` (main window) and `RoomWindowBase::wire_room_view_()` (pop-outs); Rust `client.rs` reads/writes `m.push_rules` via the push-rule API.
- feat(threads): expose Matrix threads (MSC3440) to the C++ level — wires matrix-sdk-ui 0.17 thread support through the cxx bridge and the `client/` layer with no UI changes (the new `IEventHandler` callbacks are default-no-op virtuals). Adds thread metadata on `TimelineEvent`/`Event` (`thread_root_id`, `is_thread_root`, `thread_reply_count`, plus a latest-reply preview on roots); thread-focused timeline subscription (`subscribe_thread` / `paginate_thread_back` / `unsubscribe_thread`, reusing the diff engine via a `TimelineChannel{Room, Thread(root)}` enum + four `on_thread_*` callbacks); a per-room thread list (`ThreadInfo` + `subscribe`/`list`/`paginate`/`unsubscribe`_room_threads wrapping `ThreadListService`, with an `on_threads_updated` ping); and threaded sending (`send_thread_message` / `send_thread_reply` with the `m.thread` relation, plus a `thread_root` param on the five media senders). 130 Rust tests + 416 C++ tests.
- fix(windows): emoji/sticker pickers follow the main window when it moves — the Win32 `WndProc` now handles `WM_MOVING` (drag) and `WM_MOVE` (programmatic/keyboard reposition) and translates visible picker popups by the same delta so they stay anchored to the compose bar.
- fix(ui): room-list row centering, macOS picker popups, larger emoji cells — `RoomListView` now vertically centers the room name in the top half and the preview in the bottom half of each row instead of pinning to fixed padding; the macOS emoji/sticker pickers drop their title/close/utility/HUD window styles to appear as borderless panels matching the other platforms (plus a visibility toggle so the toolbar button dismisses an open picker); and emoji glyph cells move from `FontRole::Title` (14 pt) to a new `FontRole::EmojiPickerCell` (17 pt) across all four canvas backends.
- build(ci): GitHub Actions release packaging — a tag-triggered `package.yml` workflow builds and uploads installers for every platform: Windows NSIS `.exe`, macOS arm64 + x86_64 DMGs, Linux DEB + RPM (CPack) and an AppImage, attached to a GitHub Release on `v*` tags. opus is built from source where no suitable system package exists (Windows MSVC, macOS x86_64 cross-build); the Windows job activates the MSVC environment so the Ninja generator does not fall back to MinGW.

## v0.1.4 — 2026-05-21

Changes since v0.1.3:

### Summary

- feat(notifications): wire the Notifications toggle to the SDK pusher
- feat(settings): "Hide message content in notifications" privacy toggle
- feat(ui): click avatar in `UserProfilePanel` or `RoomInfoPanel` to open full-resolution image in lightbox
- feat(settings): bottom-pinned "About" tab with brand splash
- feat(header): show padlock icon next to room name for encrypted rooms
- feat(ui): hide reaction chip counter when only one person has reacted
- feat(settings): Log Out button at the bottom of the Account settings page
- feat(presence): publish outgoing Matrix presence
- feat(settings): device list in Settings
- feat(ui): DM-counterpart avatar fallback
- feat(client): server capabilities on login
- feat(auth): per-platform secure token storage
- fix(shutdown): drain the `LoginView` homeserver-discovery and `UpConnector` endpoint-scan threads before destruction
- fix(qt6): reset `QMediaPlayer` source between voice/audio clips
- fix(settings): drain `SettingsController` worker threads and the GTK4 `on_logout` callback to prevent a shutdown use-after-free
- fix(timeline): surface undecryptable messages as a single muted line instead of dropping them
- fix(sdk): stop polling presence for users that return 403 Forbidden

### Details

- fix(shutdown): route `LoginView` homeserver-discovery thread and `UpConnector` endpoint-scan through `ShellBase::run_async_` so they are drained before destruction. Two detached `std::thread`s were still live at teardown — `hs_changed_` (300 ms debounce for `discover_homeserver`) and the UP scan thread — causing malloc corruption in `~MessageListView` after `accounts_.clear()` had already freed the client.
- fix(qt6): reset `QMediaPlayer` source between voice/audio clips — `setSourceDevice` short-circuits on an unchanged pointer and replayed the first clip's FFmpeg stream for every subsequent play. Fixed by clearing the source and resetting the `QBuffer`/`QByteArray` before each `play()` call.
- feat(notifications): wire the Notifications toggle to the SDK pusher — `IUpConnector::set_enabled` added so Linux UnifiedPush connectors can remove or re-register their homeserver pusher when the toggle changes; routed through `SettingsController` instead of inline per-shell persistence so all four platforms share the same path. Local OS-notification suppression via `Settings::notifications_enabled` is unchanged.
- feat(settings): "Hide message content in notifications" privacy toggle — when enabled, outgoing notifications title becomes "Tesseract", body becomes "New message", and avatar + image bytes are cleared regardless of the image-preview setting; useful when screensharing. Gate centralised in `ShellBase::apply_notification_redaction_()`. Persisted in `tesseract::Settings`.
- feat(ui): click avatar in `UserProfilePanel` or `RoomInfoPanel` to open full-resolution image in lightbox — fetches original via `fetch_source_bytes`; lightbox image provider falls back to `tk_avatars_` thumbnail for instant display while bytes are in flight; applied to GTK4 / Win32 / macOS shells in the same pass.
- feat(settings): bottom-pinned "About" tab with brand splash — `SideTabView::add_bottom_tab()` anchors a tab group to the sidebar's lower edge, separated from the regular tabs by a thin divider; the About page embeds `BrandView` (app icon, name, version).
- fix(settings): route `SettingsController` worker threads and GTK4 `on_logout` callback through `ShellBase` drain to prevent use-after-free at shutdown; fix `run_async` call-site in GTK4 shell.
- feat(header): show padlock icon next to room name for encrypted rooms — 10×12 px vector padlock drawn to the left of the room name in `RoomHeader` using `text_secondary` colour; name label width reduced so ellipsis truncation still works on long names; condensed mode unaffected.
- feat(ui): hide reaction chip counter when only one person has reacted — chip shows emoji only; count shown from two reactors onward.
- feat(settings): Log Out button at the bottom of the Account settings page — destructive-variant button opens the shared `ConfirmDialog` overlay before firing `on_logout`; `SettingsView` owns its own `ConfirmDialog` instance since it runs on a separate surface.
- fix(timeline): surface undecryptable messages as a single muted line instead of dropping them. The Rust converter in [sdk/src/client.rs](sdk/src/client.rs) now matches `MsgLikeKind::UnableToDecrypt(EncryptedMessage)`, maps the contained `UtdCause` to a single-line padlock message via the new `utd_message_for_cause` helper, and emits a `TimelineEvent { msg_type: "m.utd", body: <reason> }`. The C++ side adds `EventType::Utd` + `UtdEvent` + a `"m.utd"` dispatch arm in `ffi_convert.h`, and `MessageListView` renders the row muted via the existing `paint_wrapped_text` path the redacted tombstone uses. Delete and reaction-add affordances are suppressed on UTD rows; reply still works. Covers all 9 `UtdCause` variants — `SentBeforeWeJoined`, `VerificationViolation`, `UnsignedDevice`, `UnknownDevice`, `HistoricalMessageAndBackupIsDisabled`, `WithheldForUnverifiedOrInsecureDevice`, `WithheldBySender`, `HistoricalMessageAndDeviceIsUnverified`, and the catch-all `Unknown`. New `matrix-sdk-base` direct dep so the converter can name `UtdCause` (matrix-sdk doesn't re-export the crypto types). 1 new Rust test + 1 new C++ test. 118 Rust tests + 412 C++ tests
- fix(sdk): stop polling presence for users that return 403 Forbidden — bridge puppet accounts (e.g. `@_twitterpuppet_*`) often have presence privacy enabled and return `403 Forbidden { kind: Forbidden }` on every `GET /presence/{userId}/status` poll. The polling task now records forbidden user IDs in an `Arc<Mutex<HashSet<OwnedUserId>>>` local to the task and skips them on subsequent ticks. Detected via `HttpError::client_api_error_kind() == Some(ErrorKind::Forbidden)` (matches the existing UIA error-kind pattern used by `delete_devices`); other transient errors (404, 5xx, network) stay retriable. New `is_presence_forbidden` helper + 3 unit tests. 117 Rust tests + 411 C++ tests
- feat(presence): publish outgoing Matrix presence, pairing with the receive-side dots shipped in `d652c95` — a new shared `PresenceTracker` runs a deadline-driven FSM (Online while engaging with the app, Unavailable after 5 min of no input + no window focus, Offline on logout), wired per shell via pointer/wheel activity, a focus tap (`changeEvent`/`notify::is-active`/`WM_ACTIVATE`/`windowDidBecomeKey,Resign`), a 30s tick timer, and a pre-logout hook. Transitions publish via `Client::set_presence(PresenceState)` → `set_presence` FFI → the Matrix presence endpoint on a detached worker thread. 114 Rust tests + 411 C++ tests
- feat(settings): device list in Settings — new "Sessions" tab lists every device on the account with display name, device id, last-seen IP/time, cross-signing verification badge, and a "This device" marker for the current session. Sign out walks the Matrix UIAA fallback-URL flow: a 401 challenge from `delete_devices` is detected via `as_uiaa_response()`, the row offers "Open in browser" pointing at the spec'd `/_matrix/client/v3/auth/<stage>/fallback/web?session=…` URL (built locally via `build_uia_fallback_url` + `urlencoding_encode_segment`, 4 unit tests), and "I've confirmed" retries with `AuthData::FallbackAcknowledgement{session}`. Verification state is cross-referenced from `client.encryption().get_device(...)`. Rename plumbing (`set_device_display_name` FFI + `Client::set_device_display_name` + `SettingsController::rename_device`) is in place but the per-row inline-edit UI is deferred to a follow-up. New: `DeviceFfi`/`DeleteDeviceBegin` FFI structs, `Client::Device`/`DeviceVerification`/`DeleteDeviceBegin` types, `SettingsController::{load_devices,delete_device,confirm_device_deletion,rename_device}` + per-device in-flight mutex, `DevicesSection` view with DeviceRow chips/action buttons/UIA state machine, `tk::Widget::clear_children` helper. 112 Rust tests + 401 C++ tests
- feat(ui): DM-counterpart avatar fallback — rooms with no avatar of their own now show the other participant's avatar in the room list, room header, room-info panel, and tab strip. Computed in `build_room_infos` (Rust) and piped through a new `dm_avatar_url` field on `RoomInfo` + a `effective_avatar_url()` accessor on the C++ struct; `ensure_room_avatar_` routes the DM fallback through `fetch_media_bytes` (user mxc) instead of the room-avatar endpoint. Functional members (`io.element.functional_members` / MSC4171) are excluded so bridged 1:1s show the puppet's avatar, not the bot's — the same filter also fixes `get_or_create_dm` recognising existing bridged DMs. Counterpart selection prefers `Room::direct_targets()` (m.direct, cheap and in-memory) and falls back to filtering joined members only when `active_members_count - service_members_count == 2`, so large group rooms incur zero extra cost; 380→382 C++ tests, 107/108 Rust tests (the lone failure is a pre-existing image-packs ordering test unrelated to this change)
- feat(client): server capabilities on login — `tesseract::ServerInfo` struct (homeserver URL, spec versions, MSC3030/Jump-to-Date support, `can_change_password`/`can_set_displayname`/`can_set_avatar`, default room version); fetched concurrently via `/_matrix/client/versions` + `/_matrix/client/v3/capabilities` after `RoomListState::Running`; stored in `ShellBase::server_info_` for feature-gating; Settings "Server" tab shows the homeserver URL; 363/363 C++ tests, 108/108 Rust tests
- feat(auth): per-platform secure token storage — `SecretStore` backend using Windows Credential Manager, macOS Keychain, and Linux `libsecret` (plaintext stub fallback when absent); `SessionStore` migrates transparently from legacy plaintext `session.json` on first load (sentinel `{"v":2}` written on success); 357/357 C++ tests

## v0.1.3 — 2026-05-19

Changes since v0.1.2:

### Summary

- feat(download): save file attachments, images, and videos to disk
- feat(voice): MSC3245 voice message send
- feat(pickers): unified async image cache
- feat(ui): the room-list last-message preview shows the first plain line for text and a media summary for image/video/file/voice
- style: standardise formatting across the whole codebase
- refactor(shell): de-duplicated the four native shells into ui/shared/
- fix(tests): update two `ComposeBar` attachment tests to match current floating-preview design
- fix(ui/win32): image/video viewer now closes on Esc immediately

### Details

- feat(download): save file attachments, images, and videos to disk — clicking a file card in the timeline opens a native save dialog and fetches the file from the Matrix media server; a ⬇ button added to `ImageViewerOverlay` and `VideoViewerOverlay` does the same for displayed images and videos; all four platforms (Qt6 `QFileDialog`, GTK4 `GtkFileChooserNative`, Win32 `GetSaveFileNameW`, macOS `NSSavePanel`); bytes fetched off the UI thread via `fetch_media_bytes` / `fetch_source_bytes` and written with `std::ofstream`; 328/328 ctest, 96/96 cargo
- feat(voice): MSC3245 voice message send — mic button in `ComposeBar` starts/stops recording; OGG/Opus encoding in Rust (`audiopus` + `ogg` crates) at 48 kHz mono 32 kbps with MSC1767 waveform sampling (up to 256 samples, normalised [0, 1000]); live waveform strip animates during recording; cancel button; per-platform `tk::AudioCapture` backend (Qt6 `QAudioSource`, GTK4 GStreamer `pulsesrc`, Win32 WASAPI, macOS `AVAudioEngine`); `send_voice` FFI + `Client::send_voice` C++ API; mic button hidden automatically when no capture device is available; voice send wired in all four main shells via new `ShellBase::wire_voice_capture_()` helper; pop-out secondary windows hide the mic button (recording is a singleton interaction owned by the main window); 3 new Rust unit tests + 5 new C++ tests (328/328 ctest, 95/95 cargo)
- fix(tests): update two `ComposeBar` attachment tests to match current floating-preview design — image previews now float above the bar without changing `natural_height()`; only file chips grow it
- fix(ui/win32): image/video viewer now closes on Esc immediately — `SetFocus` to the top-level window on viewer open so its `WM_KEYDOWN` handler receives Esc (previously Esc did nothing until an app deactivate/reactivate restored top-level focus)
- style: standardise formatting across the whole codebase — reconciled STYLE.md's Rust section to idiomatic same-line braces and narrowed Universal Rule §2 (trivial Rust `match` arms stay unbraced); added a repo-root `.clang-format` (Cpp + ObjC sections) encoding the C++/Objective-C rules; reformatted `sdk/` via `cargo fmt` and all C++/ObjC (`client/`, `ui/shared/`, the four shells, `tests/`) via `clang-format` — behaviour-preserving (323/323 ctest, 92/92 cargo)
- feat(pickers): unified async image cache — EmojiPicker/StickerPicker now share the message-list `tk_images_`/`anim_cache_` on all four shells (Qt6 dropped its private per-picker caches), images route through `media_disk_cache_` so custom emoticons/stickers survive an app restart, and decode runs off the UI thread (Qt6 QImageReader / GTK4 GdkPixbuf+cairo / macOS CGImageSource / Win32 WIC) so first paint of a large pack no longer stalls
- feat(ui): room-list last-message preview now uses `formatted_body`'s first plain line for text/notice/emote; renders "`<user>` sent an image/video/file/voice message" for those media kinds; and draws a small inline ~28 px thumbnail for sticker last-messages (SDK exposes `last_message_kind` + `last_message_sticker_url`; `RoomListView` gains a `sticker_provider_` backed by the shells' shared image cache, wired in all four shells)
- refactor(shell): de-duplicated the four native shells into ui/shared/ — ShellBase gains `build_rows_` (+ `prep_row_media_` hook), concrete account-prefs (active-account gate) and image-packs handlers, the `cached_emoticons_` member, and secondary-window dispatch helpers; new shared `tesseract::text::trim` and `ScreenLockState`; `RoomWindowBase::wire_room_view_` absorbs the per-shell secondary-window RoomView wiring behind `surface_repaint_`/`compose_text_area_`/`preview_lookup_` hooks. Behaviour-preserving (323/323 ctest, 92/92 cargo); the UnifiedPush `UpConnectorCore` hoist was deliberately deferred — Qt6/GTK4 endpoint-normalisation are not behaviour-equivalent.

## v0.1.2 — 2026-05-18

Changes since v0.1.1:

### Summary

- feat(messaging): `m.location` / MSC3488 receive
- feat(messaging): optimistic send via SDK local echo
- feat(compose): emoji shortcode expansion
- feat(app): secondary room windows
- feat: light/dark/system theme preference
- feat(notify): image & sticker notification previews with a lock-screen privacy gate
- feat(pickers): emoji + sticker picker shortcode tooltips
- feat(ui): room list redesign
- feat(matrix): `m.notice` renders with muted colour; `m.emote` renders as "* SenderName body" with italic spans
- feat: MSC3030 jump-to-date
- feat: MSC3266 room summary lookup + join-room dialog
- feat: MSC3765 rich room topics in the room header
- feat: MSC4230 animated image flag with GIF badge
- feat: MSC2010 spoiler rendering and reveal interaction; message deletion via hover trash button
- feat: homeserver discovery with `.well-known` + inline status on the login screen
- feat: attention requests when notifications arrive with window visible
- feat(image-viewer): oversized images open zoomed to fit rather than 1:1
- feat(ui): BrandView shows the application icon (embedded PNG from `tesseract.svg`)
- feat(app): single-instance enforcement on all four shells
- feat(sdk): `latest_event_body` helper with 9 unit tests; `last_message_body` populated via `LatestEventValue`
- feat: overlay scrollbar on GridView (EmojiPicker + StickerPicker)
- feat: MSC4027 custom images in reactions; MSC2448 BlurHash placeholders for media
- feat: clickable inline hyperlinks across all backends
- feat: markdown-to-HTML formatting for sent messages
- Relicense under GPL v3
- fix(linux): Wayland foreground activation via XDG portal
- fix(qt6): dark theme detection on GNOME
- fix(compose): markdown→HTML on send centralised in `Client::send_message/send_reply/send_edit` for all shells + secondary windows
- fix(msc2545): prefer merged stable image-pack event types with unstable fallback
- fix(auth): reject duplicate account sign-in on all four shells
- fix(notify/qt6): use a fresh popup per notification and correctly populate the `image-path` hint
- fix(win32): swallow stale `WM_CHAR('\r')` after Enter submits the compose bar to prevent phantom newline in next reply/edit session
- fix(win32): `NativeTextArea::natural_height()` measures soft-wrapped lines via `DrawTextW(DT_CALCRECT | DT_WORDBREAK …)`
- fix(viewer): image/video overlay backdrop black-on-first-move fixed on all four platforms via transparent Surface/Host propagation
- fix(gtk4): `NativeTextArea` placeholder text via `dim-label` `GtkLabel` overlay
- fix(gtk4): async image fetch for `EmojiPicker` custom emoticon tabs
- fix(map): wire `on_tile_needed` in all four main-window shells and cap the zoom rate at one step per wheel notch
- fix(settings): settings surface receives the current theme immediately on creation
- fix(ui): emoji glyphs centred within their picker grid cells
- fix(message-list): bare URLs in plain-text bodies are now clickable
- fix(reply): pass `event_id` (not `in_reply_to_id`) to reply detail resolver
- fix(sdk): build room timeline on a worker thread to avoid stack-overflow crash on macOS
- fix(win32): compile cleanly under `/std:c++20` on SDK 19041

### Details

- feat(messaging): `m.location` / MSC3488 receive — location messages render as interactive 240 px inline maps; OSM tiles fetched from `tile.openstreetmap.org` with disk cache; pan by drag, zoom by scroll wheel; attribution overlay; red-circle pin at event coordinates; all four platforms (Qt6, GTK4, Win32, macOS)
- feat(messaging): optimistic send via SDK local echo — `send_message` switches to `timeline.send()` so sent messages appear immediately with a ◷ (sending) indicator; transitions to ✓ for 2 s once the server confirms delivery; recoverable failure shows ⚠ + "Retry" (re-enables the SDK send queue); unrecoverable failure shows ⚠ + ✕ (aborts via `timeline.redact`); `retry_send` / `abort_send` FFI + C++ client API added
- feat(compose): emoji shortcode expansion — typing `:abc` shows a suggestion popup above the cursor with matching Unicode emoji and MSC2545 custom emoticons; Up/Down navigate rows, Enter/click accepts, Escape dismisses; completing a full `:shortcode:` token auto-expands inline; all four platforms
- feat(app): secondary room windows — `open_room_in_new_window(room_id)` opens any room in its own native window; raise-existing policy prevents duplicates; `RoomWindowBase` shared C++ base handles lifecycle, SDK subscription ref-counting, and event dispatch; all four shells dispatch events to open secondary windows
- feat: light/dark/system theme preference — all four shells detect OS appearance and honour a persisted `ThemePreference`; Win32 picks up `WM_SETTINGCHANGE`, macOS `effectiveAppearance`, Qt6 `QPalette::ColorScheme`, GTK4 `GtkSettings::gtk-application-prefer-dark-theme`
- feat(notify): image & sticker notification previews with a lock-screen privacy gate — notifications now embed the message's image or sticker picture (2 MiB cap, decrypts E2EE, fail-safe to avatar); cross-platform `tesseract::IScreenLock` suppresses previews when the screen is locked; stickers now notify at all (`m.sticker` push handler added); second settings checkbox added and persisted on all four shells
- feat(pickers): emoji + sticker picker shortcode tooltips — `GridView` hover tracking fixed (cells now highlight on mouse-over); `EmojiPicker` and `StickerPicker` draw an inline `:shortcode:` tooltip centred above the hovered cell, clipped to picker bounds
- feat(ui): room list redesign — last-message preview per row, regular-weight room name, 1 px inter-room separators, halved row padding
- feat(matrix): `m.notice` renders with muted colour; `m.emote` renders as "* SenderName body" with italic spans — both support `formatted_body`, spoilers, URL cards, links, and reactions
- feat: MSC3030 jump-to-date — all four shells wire MonthCal/QCalendarWidget/GtkCalendar/NSDatePicker with focused timeline; RoomHeader calendar button
- feat: MSC3266 room summary lookup + join-room dialog
- feat: MSC3765 rich room topics in the room header
- feat: MSC4230 animated image flag with GIF badge
- feat: MSC2010 spoiler rendering and reveal interaction; message deletion via hover trash button
- feat: homeserver discovery with `.well-known` + inline status on the login screen
- feat: attention requests when notifications arrive with window visible
- feat(image-viewer): oversized images open zoomed to fit rather than 1:1
- feat(ui): BrandView shows the application icon (embedded PNG from `tesseract.svg`)
- feat(app): single-instance enforcement on all four shells
- feat(sdk): `latest_event_body` helper with 9 unit tests; `last_message_body` populated via `LatestEventValue`
- fix(linux): Wayland foreground activation via XDG portal — Qt6 and GTK4 notifiers switch to `org.freedesktop.portal.Notification` on Wayland; the portal's `ActionInvoked` signal (xdg-desktop-portal 1.16+) carries a compositor-validated `xdg_activation_v1` token; Qt6 sets `_q_waylandActivationToken` on `QWindow`; GTK4 calls `gtk_window_set_startup_id()` — window is now reliably raised when a notification action is invoked
- fix(qt6): dark theme detection on GNOME — Qt6 shell queries `org.freedesktop.portal.Settings` at startup and subscribes to `SettingChanged`; falls back to portal value when `QStyleHints::colorScheme()` returns `Unknown` (common on GNOME without QGnomePlatform / Qt < 6.6)
- fix(compose): markdown→HTML on send centralised in `Client::send_message/send_reply/send_edit` for all shells + secondary windows — Win32, macOS, and pop-out windows now convert markdown; duplicated per-shell calls removed; added `test_markdown.cpp` test coverage
- fix(msc2545): prefer merged stable image-pack event types (`m.room.image_pack`, `m.image_pack.rooms`) with unstable fallback; personal pack is `im.ponies.user_emotes` only (no fabricated stable type); `set_account_data_both` dual-write helper added for future pack management
- fix(auth): reject duplicate account sign-in on all four shells
- fix(notify/qt6): fresh popup per notification (stale replaces-id was collapsing all toasts); `image-path` hint correctly populated; stale `id_to_room_` entries cleaned up on `NotificationClosed`
- fix(win32): swallow stale `WM_CHAR('\r')` after Enter submits the compose bar to prevent phantom newline in next reply/edit session
- fix(win32): `NativeTextArea::natural_height()` measures soft-wrapped lines via `DrawTextW(DT_CALCRECT | DT_WORDBREAK …)` — compose box now auto-grows without a keystroke lag
- fix(viewer): image/video overlay backdrop black-on-first-move fixed on all four platforms via transparent Surface/Host propagation
- fix(gtk4): `NativeTextArea` placeholder text via `dim-label` `GtkLabel` overlay
- fix(gtk4): async image fetch for `EmojiPicker` custom emoticon tabs
- fix(map): `on_tile_needed` wired in all four primary shell main-window files (was only wired for secondary pop-out windows); zoom rate capped at one step per wheel notch; wheel events intercepted only inside the painted map rect; location description shown as tooltip on hover
- fix(settings): settings surface receives the current theme immediately on creation
- fix(ui): emoji glyphs centred within their picker grid cells
- fix(message-list): bare URLs in plain-text bodies are now clickable
- fix(reply): pass `event_id` (not `in_reply_to_id`) to reply detail resolver
- fix(sdk): build room timeline on a worker thread to avoid stack-overflow crash on macOS
- fix(win32): compile cleanly under `/std:c++20` on SDK 19041
- feat: overlay scrollbar on GridView (EmojiPicker + StickerPicker)
- feat: MSC4027 custom images in reactions; MSC2448 BlurHash placeholders for media
- feat: clickable inline hyperlinks across all backends
- feat: markdown-to-HTML formatting for sent messages
- Relicense under GPL v3

## v0.1.1 — 2026-05-14

Changes since v0.1:

### Summary

- URL previews + inline hyperlink rendering (OpenGraph card; row-height invalidation on arrival)
- UnifiedPush server pusher for Linux (Qt6 + GTK4): D-Bus connector and endpoint rewrite to `/_matrix/push/v1/notify`
- Typing indicators: send `m.typing` and display incoming
- Read receipts: public `m.read` send; mark rooms read on open (`m.read` + `m.read.private`)
- Inline markdown rendered from `formatted_body`; day separators + virtual timeline items
- Emoticon image loading, picker tab scrolling, compose-bar height fix
- Sticker fixes: saved-pack visibility, aspect ratio, right-click viewer, dedupe-by-URL on save
- Qt6: transparent native text overlays
- Fix use-after-free crash when selecting a room; fix two pre-existing test failures
- Three UI fixes: compose icons inside input, search clear button, play triangle

### Details

- URL previews + inline hyperlink rendering (OpenGraph card; row-height invalidation on arrival)
- UnifiedPush server pusher for Linux / Step 12 (Qt6 + GTK4): D-Bus connector, endpoint rewrite to `/_matrix/push/v1/notify`, Register/Unregister signature + deadlock fixes, stop/logout split
- Typing indicators: send `m.typing` and display incoming
- Read receipts: public `m.read` send; mark rooms read on open (`m.read` + `m.read.private`)
- Inline markdown rendered from `formatted_body`; day separators + virtual timeline items
- Emoticon image loading, picker tab scrolling, compose-bar height fix
- Sticker fixes: saved-pack visibility, aspect ratio, right-click viewer, dedupe-by-URL on save
- Qt6: transparent native text overlays
- Fix use-after-free crash when selecting a room; fix two pre-existing test failures
- Three UI fixes: compose icons inside input, search clear button, play triangle

## v0.1 — 2026-05-14

First tagged release. All work up to v0.1, by area:

### Summary

- Initial C++/Rust scaffold; renamed to Tesseract; OAuth/MAS loopback login; CLAUDE.md + Catch2 test framework
- matrix-sdk 0.16.1 → 0.17.0; refresh-token handling; tokio Drop context for client swap
- Step 2 — sliding sync (SyncService + RoomListService) replacing `sync_once`; per-room Timeline map; subscribe/unsubscribe/paginate FFI
- SQLite-backed timeline persistence via EventCache
- Session: restore-or-login, full PersistedSession on token refresh, and UnknownToken / soft_logout handling
- Multi-account support (infrastructure + all four shells); per-account notifier; restore last room on switch
- Prefs stored as Matrix account-data (`im.gnomos.tesseract`)
- `ShellBase` + `EventHandlerBase` refactor extracted from all four shells
- Background backfill (all rooms, limited to visible), cancellable media fetches, and shutdown-stability hardening
- i18n for Qt6 + GTK4; device rename to hostname after OAuth (`device_display_name`)
- Shared `tk::Canvas` / `tk::Widget` / `tk::Host` toolkit across all four platforms (Direct2D / QPainter / Cairo / CoreGraphics)
- Native text overlays; ListView scrollbar drag; `tesseract::Settings`; CoreGraphics + D2D test surfaces
- macOS port: AppKit → Mac Catalyst → native AppKit
- DirectWrite colour-emoji text on Windows; Twemoji fallback
- Message rows: sender identity + avatars, grouping, day separators, redactions, editing, reply-to, reactions, and read receipts
- Media: inline images/stickers, MSC2545 image packs, MSC3245 voice messages, and `m.video` receive + playback
- Text: Markdown→HTML on send; inline markdown render from `formatted_body`; URL previews + inline hyperlinks
- Navigation: spaces drill-in; room search + 500 ms debounce + activity sort; collapsible room-list sections; favorites
- Encryption: device verification (SAS) + key-backup recovery (Step 6); recovery + verification banners
- Notifications: Linux (D-Bus), macOS (UNUserNotificationCenter), Win32 (WinRT toast), system tray, and UnifiedPush
- App icons (Win32 `.ico` / macOS `.icns` / GTK4 / Qt6) generated from a shared SVG
- CPack installers
- MinGW cross-compile support; `WHOLE_ARCHIVE` link for the 3-way FFI cycle; bundled SQLite (rustls, no system OpenSSL)

### Details

#### Core / SDK

- Initial C++/Rust scaffold; renamed to Tesseract; OAuth/MAS loopback login; CLAUDE.md + Catch2 test framework
- matrix-sdk 0.16.1 → 0.17.0; refresh-token handling; tokio Drop context for client swap
- Step 2 — sliding sync (SyncService + RoomListService) replacing `sync_once`; per-room Timeline map; subscribe/unsubscribe/paginate FFI
- SQLite-backed timeline persistence via EventCache
- Session: SessionStore restore-or-login; full PersistedSession on token refresh; OAuth flush on `stop_sync`; UnknownToken / soft_logout handling; auto-recover from sync `State::Error`; infinite-reconnect-loop fixes
- Multi-account support (infrastructure + all four shells); per-account notifier; restore last room on switch
- Prefs stored as Matrix account-data (`im.gnomos.tesseract`)
- `ShellBase` + `EventHandlerBase` refactor extracted from all four shells
- Background backfill (all rooms, limited to visible); cancellable media fetches; shutdown-stability hardening (worker drain, double-callback fix, `panic_in_cleanup` fixes)
- i18n for Qt6 + GTK4; device rename to hostname after OAuth (`device_display_name`)

#### UI toolkit (`tesseract_tk`)

- Shared `tk::Canvas` / `tk::Widget` / `tk::Host` toolkit across all four platforms (Direct2D / QPainter / Cairo / CoreGraphics)
- Native text overlays; ListView scrollbar drag; `tesseract::Settings`; CoreGraphics + D2D test surfaces
- macOS port: AppKit → Mac Catalyst → native AppKit
- DirectWrite colour-emoji text on Windows; Twemoji fallback

#### Features

- Message rows: sender identity + avatars, grouping, day separators, redactions, editing, reply-to + scroll-to-original, reactions + MSC4027 custom-image reactions, read receipts + hover timestamps, typing indicators
- Media: inline images/stickers, MSC2545 image packs (sticker/emoji pickers, encrypted, animated GIF/WebP/APNG), MSC3245 voice messages, `m.video` receive + playback, `m.file` drag-and-drop, clipboard image paste + MSC2530 captions
- Text: Markdown→HTML on send; inline markdown render from `formatted_body`; URL previews + inline hyperlinks
- Navigation: spaces drill-in; room search + 500 ms debounce + activity sort; collapsible room-list sections; favorites
- Encryption: device verification (SAS) + key-backup recovery (Step 6); recovery + verification banners
- Notifications: Linux (Qt6/GTK4 D-Bus), macOS (UNUserNotificationCenter), Win32 (WinRT toast); system tray + minimize-to-tray on all four; UnifiedPush server pusher (Linux)

#### Build & packaging

- App icons (Win32 `.ico` / macOS `.icns` / GTK4 / Qt6) generated from a shared SVG
- CPack installers — NSIS (Windows) + DMG (macOS); Debian + Arch packaging helpers
- MinGW cross-compile support; `WHOLE_ARCHIVE` link for the 3-way FFI cycle; bundled SQLite (rustls, no system OpenSSL)
