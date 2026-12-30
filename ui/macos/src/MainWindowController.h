#pragma once
#import <AppKit/AppKit.h>
#import <UserNotifications/UserNotifications.h>

#include <tesseract/launch_args.h>
#include <tesseract/types.h>

#include <memory>
#include <string>
#include <vector>

/// Top-level AppKit window controller. A thin forwarder: it owns the
/// `macos::MainWindow` (a `ShellBase`), which holds the client, the event
/// handler and the shared widget tree, and passes AppKit delegate and menu
/// callbacks to it.
@interface MainWindowController : NSWindowController

/// Set by AppDelegate right after -init when launched via the OS
/// login-item mechanism (--launched-as-login-item Apple Event) and the
/// window was therefore not shown. -beginLogin's async restore completion
/// reads this: stays hidden on a successful silent restore, force-shows
/// the window (and clears this back to NO) if there's no saved session.
@property(nonatomic) BOOL startedHidden;

/// Kick off the sign-in flow. Called from AppDelegate after the window
/// is on screen (or, when startedHidden, without showing it).
- (void)beginLogin;

#ifdef TESSERACT_SCREENSHOT_MODE_ENABLED
/// Seed the network-free fixture, save light/dark PNGs, then terminate.
- (void)captureScreenshotsToDirectory:(NSString*)directory;
#endif

#ifdef TESSERACT_SMOKE_MODE_ENABLED
/// Start the CI smoke run: write the result JSON to `path`, then terminate
/// (exit 1 on failure).
- (void)startSmokeWithResultPath:(NSString*)path;
#endif

/// Stop the background sync loop. Called from
/// `applicationWillTerminate:` so the SDK exits cleanly.
- (void)leaveOtherWindows;
- (void)stopSync;

/// Show the emoji picker anchored to the compose bar. Wired from the
/// AppDelegate's "Insert Emoji" menu item.
- (void)showEmojiPicker:(id)sender;

/// Application-menu-bar actions. Each mirrors a keyboard shortcut already
/// handled by macos::MainWindow's local NSEvent monitor; the menu items
/// exist for discoverability and mouse access. AppDelegate forwards the
/// responder-chain selectors here (it is always reachable via NSApp.delegate,
/// even while a pop-out room window is key).
- (void)openSettingsMenuAction:(id)sender;
- (void)addRoomMenuAction:(id)sender;
- (void)findInConversationMenuAction:(id)sender;
- (void)searchAllMessagesMenuAction:(id)sender;
- (void)goBackMenuAction:(id)sender;
- (void)goForwardMenuAction:(id)sender;
- (void)openQuickSwitcherMenuAction:(id)sender;
- (void)showRoomInfoMenuAction:(id)sender;
- (void)cycleRecentRoomsMenuAction:(id)sender;
- (void)cycleRecentRoomsBackwardMenuAction:(id)sender;
- (void)showKeyboardShortcutsMenuAction:(id)sender;

/// Whether a given menu action selector should be enabled right now.
/// Consulted from AppDelegate's -validateUserInterfaceItem:.
- (BOOL)validateMenuAction:(SEL)action;

/// Navigate to the target described by a matrix.to or matrix: URI.
- (void)openMatrixLink:(NSString*)uri;

/// Command-line launch action (`--open-settings`, `--open-room=ID`, ...).
/// Held until the main content is showing — see
/// ShellBase::dispatch_launch_action_. `roomId` is used only for
/// LaunchAction::Room.
- (void)dispatchLaunchAction:(tesseract::LaunchAction)action roomId:(NSString*)roomId;

/// Navigate to the highest-priority unread room across all signed-in accounts.
/// No-op when there is nothing unread.
- (void)navigateToUnread;

/// Resolve a Spotlight CSSearchableItem identifier (a room id or mxid, see
/// MacSpotlightSearch) back to a room/contact and activate it. Called from
/// AppDelegate's -application:continueUserActivity:restorationHandler:.
- (void)activateSpotlightResult:(NSString*)identifier;

@end

/// Notification delegate until an account is restored: a click or a typed
/// reply that launched the app arrives before there is anything to handle it.
@interface TesseractLaunchNotifications : NSObject <UNUserNotificationCenterDelegate>
/// Call from applicationWillFinishLaunching:, as Apple requires for launch
/// responses.
+ (void)install;
/// Makes `delegate` the centre's delegate and gives it what was held back.
+ (void)handOverTo:(id<UNUserNotificationCenterDelegate>)delegate;
@end
