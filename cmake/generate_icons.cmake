# Embed Lucide SVGs as C byte arrays into icons.h.
# Called at build time via add_custom_command so the header is rebuilt
# whenever a source SVG changes.
# Required -D arguments: LUCIDE_DIR, BRANDS_DIR, ICONS_H_OUT

set(_ci "#pragma once\n#include <cstdint>\n\n")
foreach(_entry
        "laugh|kEmojiSvg" "sticker|kStickerSvg" "mic|kMicSvg" "stop|kVoiceStopSvg"
        "send-horizontal|kSendSvg"
        "reply|kReplySvg" "thread|kThreadSvg" "edit|kEditSvg" "more|kMoreSvg"
        "redact|kRedactSvg" "pin|kPinSvg" "download|kDownloadSvg" "close|kCloseSvg"
        "copy|kCopySvg"
        "play|kPlaySvg" "join|kJoinSvg" "jump-to-date|kJumpToDateSvg"
        "threadlist|kThreadListSvg" "search|kSearchSvg" "chevron-up|kChevronUpSvg"
        "chevron-down|kChevronDownSvg" "chevron-right|kChevronRightSvg" "chevron-left|kChevronLeftSvg" "forward|kForwardSvg"
        "arrow-left|kArrowLeftSvg" "arrow-down|kArrowDownSvg" "arrow-up|kArrowUpSvg"
        "phone|kPhoneSvg" "phone-off|kPhoneOffSvg" "mic-off|kMicOffSvg"
        "video|kVideoSvg" "video-off|kVideoOffSvg"
        "expand|kExpandSvg" "minimize|kMinimizeSvg" "pip|kPipSvg"
        "monitor|kMonitorSvg" "box|kCubeSvg" "wrench|kWrenchSvg" "plus|kPlusSvg"
        "external-link|kOpenInTabSvg" "app-window|kOpenInWindowSvg"
        "log-out|kLeaveRoomSvg" "battery-low|kBatteryLowSvg"
        "list-checks|kListChecksSvg" "check-check|kMarkReadSvg" "check|kCheckSvg"
        "x|kTitlebarCloseSvg" "minus|kTitlebarMinimizeSvg"
        "square|kTitlebarMaximizeSvg" "copy|kTitlebarRestoreSvg"
        "lock-keyhole|kLockKeyholeSvg" "lock-keyhole-open|kLockKeyholeOpenSvg"
        "eye|kEyeSvg" "cable|kCableSvg" "user-round-plus|kUserRoundPlusSvg"
        "user-round|kUserRoundSvg" "user-round-minus|kUserRoundMinusSvg" "ban|kBanSvg"
        "languages|kLanguagesSvg" "music|kMusicSvg" "file|kFileSvg"
        "bell|kBellSvg" "bell-off|kBellOffSvg"
        "house|kHomeSvg" "pin-off|kUnpinSvg"
        "shield-check|kShieldCheckSvg" "shield-alert|kShieldAlertSvg" "terminal|kTerminalSvg"
        "bold|kBoldSvg" "italic|kItalicSvg" "strikethrough|kStrikethroughSvg" "code|kCodeSvg"
        "square-code|kCodeBlockSvg" "link|kLinkSvg" "text-quote|kQuoteSvg")
    string(REPLACE "|" ";" _pair "${_entry}")
    list(GET _pair 0 _name)
    list(GET _pair 1 _var)
    file(READ "${LUCIDE_DIR}/lucide-${_name}.svg" _hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " _bytes "${_hex}")
    string(APPEND _ci "static constexpr std::uint8_t ${_var}[] = { ${_bytes}};\n")
endforeach()
# Brand logos (Simple Icons, CC0) for identity-provider buttons.
foreach(_entry
        "apple|kBrandAppleSvg" "facebook|kBrandFacebookSvg" "github|kBrandGithubSvg"
        "gitlab|kBrandGitlabSvg" "google|kBrandGoogleSvg" "x|kBrandXSvg")
    string(REPLACE "|" ";" _pair "${_entry}")
    list(GET _pair 0 _name)
    list(GET _pair 1 _var)
    file(READ "${BRANDS_DIR}/${_name}.svg" _hex HEX)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1, " _bytes "${_hex}")
    string(APPEND _ci "static constexpr std::uint8_t ${_var}[] = { ${_bytes}};\n")
endforeach()
file(WRITE "${ICONS_H_OUT}" "${_ci}")
