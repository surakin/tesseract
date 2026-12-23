cmake_minimum_required(VERSION 3.30)

# ---------------------------------------------------------------------------
# Catch2 – fetched automatically, no global install required
# ---------------------------------------------------------------------------
include(FetchContent)
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.7.1
    # Fixes mojibake in non-ASCII test names during ctest discovery — see
    # the patch script's own comment for the underlying CMake behavior.
    PATCH_COMMAND  ${CMAKE_COMMAND} -P ${CMAKE_SOURCE_DIR}/cmake/patch_catch2_test_discovery_encoding.cmake
)
FetchContent_MakeAvailable(Catch2)

# ---------------------------------------------------------------------------
# C++ test executable
# ---------------------------------------------------------------------------
add_executable(tesseract_tests
    cpp/test_account_manager.cpp
    cpp/test_session_store.cpp
    cpp/test_types.cpp
    cpp/test_paths.cpp
    cpp/test_hash.cpp
    cpp/test_provisioning.cpp
    cpp/test_emoji.cpp
    cpp/test_client_recent.cpp
    cpp/test_url_preview.cpp
    cpp/test_weak_self.cpp
    cpp/test_tk_canvas.cpp
    cpp/test_tk_pixel_orientation.cpp
    cpp/test_tk_color_contrast.cpp
    cpp/test_tk_theme_contrast.cpp
    cpp/test_tk_theme_high_contrast.cpp
    cpp/test_pill.cpp
    cpp/test_tesseract_wireframe.cpp
    cpp/test_tk_kinetic_scroller.cpp
    cpp/test_tk_widgets.cpp
    cpp/test_tk_widget_factory.cpp
    cpp/test_tk_access_tree.cpp
    cpp/test_tk_widget_accessibility.cpp
    cpp/test_tk_text_area.cpp
    cpp/test_tk_text_field.cpp
    cpp/test_tk_widget_visibility.cpp
    cpp/test_tk_lists.cpp
    cpp/test_room_list_sections.cpp
    cpp/test_room_list_accessibility.cpp
    cpp/test_message_list_accessibility.cpp
    cpp/test_thread_list_accessibility.cpp
    cpp/test_thread_view_user_info_accessibility.cpp
    cpp/test_grid_picker_accessibility.cpp
    cpp/test_shortcode_popup_accessibility.cpp
    cpp/test_mention_slashcommand_popup_accessibility.cpp
    cpp/test_account_picker_join_room_accessibility.cpp
    cpp/test_media_overlay_accessibility.cpp
    cpp/test_settings_group_accessibility.cpp
    cpp/test_popup_menu_accessibility.cpp
    cpp/test_switchers_accessibility.cpp
    cpp/test_banners_accessibility.cpp
    cpp/test_room_list_autoscroll.cpp
    cpp/test_room_list_preview_emoji.cpp
    cpp/test_room_list_density.cpp
    cpp/test_room_list_tombstone.cpp
    cpp/test_open_media.cpp
    cpp/test_room_list_context_menu.cpp
    cpp/test_message_actions.cpp
    cpp/test_space_picker_view.cpp
    cpp/test_resizable_sidebar.cpp
    cpp/test_unread_prefetch.cpp
    cpp/test_tk_emoji_picker.cpp
    cpp/test_tk_encryption_reminder_banner.cpp
    cpp/test_tk_compose_bar.cpp
    cpp/test_composer_preview.cpp
    cpp/test_composer_format.cpp
    cpp/test_tk_surface_base.cpp
    cpp/test_tk_user_info.cpp
    cpp/test_tk_user_profile_panel.cpp
    cpp/test_tk_account_picker.cpp
    cpp/test_tk_login_view.cpp
    cpp/test_web_auth.cpp
    cpp/test_server_browser.cpp
    cpp/test_tk_sticker_picker.cpp
    cpp/test_image_pack_order.cpp
    cpp/test_image_pack_shortcode_suggest.cpp
    cpp/test_shortcode_engine.cpp
    cpp/test_emoticon_replacer.cpp
    cpp/test_tk_shortcode_popup.cpp
    cpp/test_tk_slash_command_popup.cpp
    cpp/test_mention_engine.cpp
    cpp/test_tk_media_viewer_image.cpp
    cpp/test_tk_media_viewer_video.cpp
    cpp/test_media_viewer_overlay.cpp
    cpp/test_media_viewer_sequence.cpp
    cpp/test_media_viewer_audio_file.cpp
    cpp/test_timeline_video_playlist.cpp
    cpp/test_tk_room_media_view.cpp
    cpp/test_tk_reply.cpp
    cpp/test_tk_side_tab_view.cpp
    cpp/test_tk_tab_view.cpp
    cpp/test_tk_quick_switcher.cpp
    cpp/test_html_spans.cpp
    cpp/test_sdk_text.cpp
    cpp/test_send_block.cpp
    cpp/test_utf8.cpp
    cpp/test_table_layout.cpp
    cpp/test_call_tile_layout.cpp
    cpp/test_prefs.cpp
    cpp/test_settings.cpp
    cpp/test_cli.cpp
    cpp/test_launch_args.cpp
    cpp/test_launch_proxy.cpp
    cpp/test_launchable_url.cpp
    cpp/test_single_instance.cpp
    cpp/test_xml_text.cpp
    cpp/test_timezone.cpp
    cpp/test_pending_send.cpp
    cpp/test_compose_bar_media.cpp
    cpp/test_media_drop.cpp
    cpp/test_media_preview_policy.cpp
    cpp/test_tk_form_layout.cpp
    cpp/test_tk_media_section.cpp
    cpp/test_setting_binder.cpp
    cpp/test_gif_engine.cpp
    cpp/test_tk_gif_popup.cpp
    cpp/test_sticker_strip.cpp
    cpp/test_map_tiles.cpp
    cpp/test_location_events.cpp
    cpp/test_poll.cpp
    cpp/test_pointer_composite.cpp
    cpp/test_markdown.cpp
    cpp/test_mentions.cpp
    cpp/test_picker_image_cache.cpp
    cpp/test_media_prefetch.cpp
    cpp/test_anim_image_cache.cpp
    cpp/test_animated_avatars.cpp
    cpp/test_image_sniff.cpp
    cpp/test_jxl_decode.cpp
    cpp/test_image_animation.cpp
    cpp/test_image_send.cpp
    cpp/test_pixmap_cache.cpp
    cpp/test_compressed_image_cache.cpp
    cpp/test_interval_timer.cpp
    cpp/test_worker_pool.cpp
    cpp/test_session_store_migration.cpp
    cpp/test_session_persist_queue.cpp
    cpp/test_server_info.cpp
    cpp/test_extended_profile.cpp
    cpp/test_tk_account_section.cpp
    cpp/test_room_settings_diff.cpp
    cpp/test_tk_room_settings_view.cpp
    cpp/test_tk_image_pack_editor_view.cpp
    cpp/test_tk_room_media_section.cpp
    cpp/test_tk_room_security_section.cpp
    cpp/test_tk_room_permissions_section.cpp
    cpp/test_settings_controller.cpp
    cpp/test_history_export_controller.cpp
    cpp/test_export_history_dialog.cpp
    cpp/test_invite_dialog.cpp
    cpp/test_power_level_dialog.cpp
    cpp/test_room_info_panel.cpp
    cpp/test_tk_devices_section.cpp
    cpp/test_tk_settings_page.cpp
    cpp/test_presence_tracker.cpp
    cpp/test_presence_text.cpp
    cpp/test_power_policy.cpp
    cpp/test_activity_registry.cpp
    cpp/test_tk_activity_monitor_view.cpp
    cpp/test_tray_unread.cpp
    cpp/test_find_existing_dm.cpp
    cpp/test_shell_thread_transition.cpp
    cpp/test_shell_thread_panel.cpp
    cpp/test_thread_panel_controller_paginate.cpp
    cpp/test_shell_clear_cache.cpp
    cpp/test_shell_nav_history.cpp
    cpp/test_shell_window_title.cpp
    cpp/test_shell_notification_click.cpp
    cpp/test_shell_relayout_coalesce.cpp
    cpp/test_shell_alive_guard.cpp
    cpp/test_shell_restore_async.cpp
    cpp/test_shell_message_inserted.cpp
    cpp/test_shell_reply_retry.cpp
    cpp/test_shell_dispatch_room_send.cpp
    cpp/test_shell_knock_requests.cpp
    cpp/test_shell_notification_reply.cpp
    cpp/test_linux_notification_reply.cpp
    cpp/test_shell_send_sticker.cpp
    cpp/test_shell_send_gallery.cpp
    cpp/test_shell_send_photo.cpp
    cpp/test_shell_media_priority.cpp
    cpp/test_shell_media_view_pagination.cpp
    cpp/test_shell_popout_media_delivery.cpp
    cpp/test_shell_popout_timeline_reset_restore.cpp
    cpp/test_shell_roster_invalidation.cpp
    cpp/test_search_backend.cpp
    cpp/test_shell_forward_async.cpp
    cpp/test_roomlist_unread.cpp
    cpp/test_thread_unread.cpp
    cpp/test_message_list_pinning.cpp
    cpp/test_message_list_redact.cpp
    cpp/test_message_list_membership.cpp
    cpp/test_message_list_code_collapse.cpp
    cpp/test_message_list_date_badge.cpp
    cpp/test_room_upgrade.cpp
    cpp/test_state_event_phrases.cpp
    cpp/test_message_list_gallery.cpp
    cpp/test_message_list_gallery_click.cpp
    cpp/test_tk_message_list_search_highlight.cpp
    cpp/test_tk_pinned_banner.cpp
    cpp/test_tk_message_list_threads.cpp
    cpp/test_tk_message_list_layout_cache.cpp
    cpp/test_message_row_renderer.cpp
    cpp/test_message_row_irc.cpp
    cpp/test_room_switch_gate.cpp
    cpp/test_shell_warm_subscriptions.cpp
    cpp/test_shell_idle_timelines.cpp
    cpp/test_tk_thread_list_view.cpp
    cpp/test_tk_thread_view.cpp
    cpp/test_event_handler_bridge.cpp
    cpp/test_event_handler_bridge_dispatch.cpp
    cpp/test_event_handler_bridge_forwarding.cpp
    cpp/test_event_handler_base.cpp
    cpp/test_shell_wiring.cpp
    cpp/test_composer_controllers.cpp
    cpp/test_composer_popups.cpp
    cpp/test_maintenance.cpp
    cpp/test_shell_helpers.cpp
    cpp/test_crash_prune.cpp
    cpp/test_waveform_cache.cpp
    cpp/test_view_paint_regressions.cpp
    cpp/test_message_list_stale_hits.cpp
    cpp/test_startup_odds.cpp
    cpp/test_call_session.cpp
    cpp/test_client_sessionless.cpp
    cpp/test_client_discovery.cpp
    cpp/test_shell_settings_handlers.cpp
    cpp/test_shell_calls.cpp
    cpp/test_shell_profile.cpp
    cpp/test_shell_spaces.cpp
    cpp/test_shell_accounts.cpp
    cpp/test_settings_controller_ops.cpp
    cpp/test_update_checkers.cpp
    cpp/test_shell_search.cpp
    cpp/test_shell_timeline.cpp
    cpp/test_shell_media_images.cpp
    cpp/test_shell_tabs.cpp
    cpp/test_shell_room_actions.cpp
    cpp/test_shell_account_switch.cpp
    cpp/test_shell_roster_links.cpp
    cpp/test_shell_cache_maintenance.cpp
    cpp/test_shell_popouts.cpp
    cpp/test_room_pane_actions.cpp
    cpp/test_room_pane_widgets.cpp
    cpp/test_shell_call_overlay.cpp
    cpp/test_shell_verification_flow.cpp
    cpp/test_shell_settings_misc.cpp
    cpp/test_shell_thread_timeline.cpp
    cpp/test_shell_export_avatar.cpp
    cpp/test_client_sessionless_more.cpp
    cpp/test_client_world_event.cpp
    cpp/test_world_trust.cpp
    cpp/test_tk_room_header.cpp
    cpp/test_tk_room_search_bar.cpp
    cpp/test_code_highlight.cpp
    cpp/test_tk_room_view.cpp
    cpp/test_tk_room_view_thread_callbacks.cpp
    cpp/test_tk_room_view_copy_shortcut.cpp
    cpp/test_tk_room_view_side_panel_bubbles.cpp
    cpp/test_send_pipeline.cpp
    cpp/test_slash_commands.cpp
    cpp/test_slash_command_controller.cpp
    cpp/test_slash_command_engine.cpp
    cpp/test_bot_commands.cpp
    cpp/test_maps_link.cpp
    cpp/test_i18n.cpp
    cpp/test_media_disk_cache.cpp
    cpp/test_detached_launch.cpp
    cpp/test_child_env.cpp
    cpp/test_plaintext_secrets.cpp
    cpp/test_tk_storage_group.cpp
    cpp/test_tk_settings_view.cpp
    cpp/test_encryption_setup_overlay.cpp
    cpp/test_shell_encryption_setup.cpp
    cpp/test_tk_host_pointer.cpp
    cpp/test_tk_pointer_lock.cpp
    cpp/test_tk_button_hover.cpp
    cpp/test_tk_button_leading_image.cpp
    cpp/test_login_brand_icons.cpp
    cpp/test_tk_toggle_button.cpp
    cpp/test_tk_hoverable.cpp
    cpp/test_tk_host_file_drop.cpp
    cpp/test_tk_drag_drop.cpp
    cpp/test_tk_host_focus.cpp
    cpp/test_tk_keyboard_nav.cpp
    cpp/test_tk_keyboard_shortcuts_overlay.cpp
    cpp/test_tk_key_chord.cpp
    cpp/test_tk_key_release.cpp
    cpp/test_shortcut_registry.cpp
    cpp/test_audio_sink_policy.cpp
    cpp/test_world_asset_cache_store.cpp
    cpp/test_tk_tooltip.cpp
    cpp/test_tk_combo_controls.cpp
    cpp/test_tk_radio.cpp
    cpp/test_tk_slider.cpp
    cpp/test_tk_wheel_latch.cpp
    cpp/test_tk_message_list_column.cpp
    cpp/test_timeline_column.cpp
    cpp/test_media_transport_bar.cpp
    cpp/test_tk_font_config.cpp
    cpp/test_fonts_editor.cpp
    cpp/test_tk_tab_bar.cpp
    cpp/test_tk_row_cursor.cpp
    cpp/test_tk_blurhash.cpp
    cpp/test_tk_siphash.cpp
    cpp/test_tk_tooltip_paint.cpp
    cpp/test_tk_searchable_picker.cpp
    cpp/test_tk_create_room_view.cpp
    cpp/test_tk_knock_requests_panel.cpp
    cpp/test_tk_space_add_room_list.cpp
    cpp/test_tk_space_child_grid.cpp
    cpp/test_tk_space_root_view.cpp
    cpp/test_tk_invite_card.cpp
    cpp/test_tk_qr_grant_view.cpp
    cpp/test_tk_sticker_picker_sessionless.cpp
    cpp/test_tk_join_room_view_hosted.cpp
    cpp/test_tk_export_history_dialog_flow.cpp
    cpp/test_tk_room_chip_strip.cpp
    cpp/test_tk_screen_picker_popout.cpp
    cpp/test_tk_appearance_section.cpp
    cpp/test_tk_user_pack_pronouns_editors.cpp
    cpp/test_tk_message_search_view.cpp
    cpp/test_tk_call_overlay_widget.cpp
    cpp/test_timeline_media_controller_cards.cpp
    cpp/test_tk_room_media_view_grid.cpp
    cpp/test_tk_participant_tile.cpp
    cpp/test_tk_toast.cpp
    cpp/test_tk_caret_blink.cpp
    cpp/test_timeline_media_controller.cpp
    cpp/test_media_playback_hub.cpp
    cpp/test_status_links.cpp
    cpp/test_tk_room_preview.cpp
    cpp/test_tk_join_room_view.cpp
    cpp/test_tk_room_directory_view.cpp
    cpp/test_call_overlay_controls.cpp
    cpp/test_video_capture_errors.cpp
    cpp/test_video_capture_async.cpp
    cpp/test_call_room_navigation.cpp
    cpp/test_emoji_skin_tone.cpp
    cpp/test_screenshot_director.cpp
    cpp/test_screenshot_fixture.cpp
    cpp/test_screenshot_view_hooks.cpp
    cpp/test_smoke_director.cpp
    cpp/test_smoke_features.cpp
    cpp/test_tk_access_tree_extensions.cpp
    cpp/test_encryption_overlay_accessibility.cpp
    cpp/test_lists_accessibility.cpp
    cpp/test_views_accessibility.cpp
    cpp/test_bcp47_display_name.cpp
    cpp/test_tk_badge_flow.cpp
)
# Standalone TUs: keeps the existing unity batches' composition unchanged
# (adding a file reshuffles them and exposed an unrelated anonymous-namespace
# make_session() clash between two older shell tests).
set_source_files_properties(cpp/test_animated_avatars.cpp cpp/test_image_sniff.cpp
                            cpp/test_launchable_url.cpp
                            PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

# Points config_dir()/data_dir() at a temporary directory for every test case,
# so no test can overwrite the developer's real settings or accounts. Kept out
# of unity batching so adding it doesn't reshuffle the other batches.
target_sources(tesseract_tests PRIVATE cpp/test_isolation_listener.cpp)
set_source_files_properties(cpp/test_isolation_listener.cpp
    PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)

# Screenshot-mode sources are only in tesseract_app when the mode is ON (they
# stay out of release builds); compile them into the test binary otherwise so
# the director/fixture stay covered by the normal ctest run.
if(NOT TESSERACT_ENABLE_SCREENSHOT_MODE)
    target_sources(tesseract_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/ui/shared/app/ScreenshotDirector.cpp
        ${CMAKE_SOURCE_DIR}/ui/shared/app/ScreenshotFixture.cpp)
    set_source_files_properties(${CMAKE_SOURCE_DIR}/ui/shared/app/ScreenshotFixture.cpp PROPERTIES
        COMPILE_DEFINITIONS "TESSERACT_SCREENSHOT_ASSETS_DIR=\"${CMAKE_SOURCE_DIR}/scripts/ci/screenshots/assets\""
        SKIP_UNITY_BUILD_INCLUSION ON)
endif()

# Smoke-mode sources are only in tesseract_app when the mode is ON.
if(NOT TESSERACT_ENABLE_SMOKE_MODE)
    target_sources(tesseract_tests PRIVATE
        ${CMAKE_SOURCE_DIR}/ui/shared/app/SmokeDirector.cpp
        ${CMAKE_SOURCE_DIR}/ui/shared/app/SmokeFeatures.cpp)
endif()

# tk::clean_device_display_name() lives in platform/linux/gst_device_listing.cpp, which is
# a Linux-only source in tesseract_platform (see ui/shared/platform/CMakeLists.txt).
# Same for linux_up_connector_core.cpp; linux_autostart.h is POSIX/procfs-only.
# Keep the test with it: listed unconditionally above, the Win32 and macOS test
# binaries would reference a symbol that isn't defined there.
if(TESSERACT_UI STREQUAL "qt6" OR TESSERACT_UI STREQUAL "gtk" OR TESSERACT_UI STREQUAL "linux")
    target_sources(tesseract_tests PRIVATE
        cpp/test_tk_gst_device_listing.cpp
        cpp/test_kio_fuse.cpp
        cpp/test_linux_autostart.cpp
        cpp/test_linux_glib_wait.cpp
        cpp/test_linux_up_connector_core.cpp
        cpp/test_screen_capture_gst.cpp)
endif()

# tk_test_surface implementation is per-backend; only the one matching
# the active TESSERACT_UI is compiled in so the test binary has exactly
# one TestSurface::create symbol. TESSERACT_UI=linux (dual gtk+qt6 dev
# build) exercises the qt6 test backend, matching CI's qt6-only testing.
set(_TESSERACT_TEST_UI "${TESSERACT_UI}")
if(_TESSERACT_TEST_UI STREQUAL "linux")
    set(_TESSERACT_TEST_UI "qt6")
endif()

if(_TESSERACT_TEST_UI STREQUAL "qt6")
    # The Qt6 backend (canvas_qpainter.cpp) now lives in ui/linux-qt rather
    # than tesseract_tk, so the test surface must compile and link it itself.
    # It #includes "canvas.h" from ui/shared/tk, uses QtWidgets, and defines a
    # Q_OBJECT (BlankTextObjectInterface) that needs AUTOMOC — mirror the
    # tesseract_qt executable's Qt setup here.
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets)
    set_target_properties(tesseract_tests PROPERTIES AUTOMOC ON)
    target_sources(tesseract_tests PRIVATE
        cpp/test_qt_text_insert.cpp
        cpp/tk_test_surface_qt.cpp
        "${CMAKE_SOURCE_DIR}/ui/linux-qt/tk/canvas_qpainter.cpp")
    # Self-includes its own AUTOMOC .moc file; excluded from unity batching
    # defensively here too (see the same exclusion in ui/linux-qt/CMakeLists.txt).
    set_source_files_properties(
        "${CMAKE_SOURCE_DIR}/ui/linux-qt/tk/canvas_qpainter.cpp"
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    target_include_directories(tesseract_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/ui/linux-qt"
        "${CMAKE_SOURCE_DIR}/ui/shared/tk")
    target_link_libraries(tesseract_tests PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
elseif(_TESSERACT_TEST_UI STREQUAL "gtk")
    target_sources(tesseract_tests PRIVATE cpp/tk_test_surface_gtk.cpp)
    # canvas_cairo.h lives in ui/linux-gtk/tk and bare-#includes "canvas.h"
    # from ui/shared/tk; add shared/tk so it resolves (mirrors tesseract_gtk).
    target_include_directories(tesseract_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/ui/linux-gtk"
        "${CMAKE_SOURCE_DIR}/ui/shared/tk")
elseif(_TESSERACT_TEST_UI STREQUAL "win32")
    if(MSVC)
        target_compile_options(tesseract_tests PRIVATE /utf-8)
    endif()
    # Catch2 test names containing non-ASCII characters (e.g. "→", "—") can
    # never be selected by name through ctest's default narrow main(): the CRT
    # builds argv from the wide command line via the process's ANSI code
    # page, which silently replaces any character outside it with '?' before
    # Catch2 ever sees the string, so "No test cases matched" fires and ctest
    # reports a false failure. Catch2 ships a wmain entry point for exactly
    # this (catch_main.cpp, gated on _UNICODE) that hands argv to
    # Session::applyCommandLine(wchar_t const* const*), which converts with
    # WideCharToMultiByte(CP_UTF8, ...) — losslessly, independent of the
    # system code page. That overload lives in catch_session.cpp (the Catch2
    # library, gated on UNICODE) — both macros must be defined on the two
    # Catch2 targets, since FetchContent builds them without either by
    # default.
    target_compile_definitions(Catch2 PRIVATE UNICODE _UNICODE)
    target_compile_definitions(Catch2WithMain PRIVATE UNICODE _UNICODE)
    if(MSVC)
        # audiopus_sys embeds a prebuilt opus.lib (containing opus_compare's
        # own main()) into the Rust staticlib linked into this target (see
        # the WHOLE_ARCHIVE comment below). With wmain now the only exported
        # entry point candidate from Catch2WithMain, that stray main() would
        # leave the linker's default entry-point deduction ambiguous;
        # Catch2's own CMakeLists takes the same fix for its CATCH_TEST_USE_WMAIN
        # option: force the CRT startup stub explicitly.
        target_link_options(tesseract_tests PRIVATE "/ENTRY:wmainCRTStartup")
    endif()
    target_sources(tesseract_tests PRIVATE
        cpp/test_win32_taskbar_progress.cpp
        cpp/test_win32_dropped_files.cpp
        cpp/tk_test_surface_win32.cpp
        "${CMAKE_SOURCE_DIR}/ui/windows/tk/canvas_d2d.cpp")
    target_include_directories(tesseract_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/ui/windows"
        # test_win32_taskbar_progress.cpp includes "Win32Taskbar.h".
        "${CMAKE_SOURCE_DIR}/ui/windows/src"
        "${CMAKE_SOURCE_DIR}/ui/shared/tk")
    target_compile_definitions(tesseract_tests PRIVATE
        UNICODE _UNICODE
        WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(tesseract_tests PRIVATE
        # canvas_d2d.cpp renders avatar initials through BetterText.
        bettertext
        d2d1
        d3d11
        dxgi
        dcomp
        dwrite)
elseif(_TESSERACT_TEST_UI STREQUAL "macos")
    # canvas_cg.cpp (tk::cg::make_factory/make_canvas) now lives in ui/macos
    # rather than tesseract_tk, so the test surface must compile it itself.
    # canvas_cg.h bare-#includes "canvas.h" from ui/shared/tk; add that so it
    # resolves (mirrors tesseract_macos's own include wiring).
    # canvas_cg_webp.cpp (tk::cg::is_webp_data/decode_webp_bytes_libwebp/
    # decode_webp_bytes_windowed_libwebp) is what canvas_cg.cpp's animated
    # decode now delegates to for WebP content — link its object in the same
    # way, or the test binary fails at link time with undefined symbols.
    target_sources(tesseract_tests PRIVATE
        cpp/tk_test_surface_cg.cpp
        "${CMAKE_SOURCE_DIR}/ui/macos/tk/canvas_cg.cpp"
        "${CMAKE_SOURCE_DIR}/ui/macos/tk/canvas_cg_webp.cpp")
    # tk_test_surface_cg.cpp and canvas_cg.cpp bare-#include CoreGraphics.h,
    # whose transitive MacTypes.h declares global-namespace `Point`/`Rect`
    # (legacy QuickDraw types). Many test_tk_*.cpp files have a file-scope
    # `using namespace tk;`, which under unity batching stays in effect for
    # the rest of that translation unit — if the batch places one of those
    # files before either CG file, `Point`/`Rect` become ambiguous between
    # the global and tk:: versions. Exclude both defensively so they always
    # compile standalone (mirrors the same-shaped exclusion in the qt6
    # branch above for canvas_qpainter.cpp).
    set_source_files_properties(
        cpp/tk_test_surface_cg.cpp
        "${CMAKE_SOURCE_DIR}/ui/macos/tk/canvas_cg.cpp"
        "${CMAKE_SOURCE_DIR}/ui/macos/tk/canvas_cg_webp.cpp"
        PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
    target_link_libraries(tesseract_tests PRIVATE
        "-framework CoreGraphics"
        "-framework CoreText"
        "-framework ImageIO"
        "-framework UniformTypeIdentifiers")
    target_include_directories(tesseract_tests PRIVATE
        "${CMAKE_SOURCE_DIR}/ui/macos"
        "${CMAKE_SOURCE_DIR}/ui/shared/tk")

    if(TESSERACT_LD_NO_WARN_DUPLICATE_LIBRARIES)
        target_link_options(tesseract_tests PRIVATE "LINKER:-no_warn_duplicate_libraries")
    endif()
endif()

target_compile_features(tesseract_tests PRIVATE cxx_std_20)

# Catch2's test macros are the dominant per-file cost across ~63 of the test
# TUs; bundle them with the common std headers used by the test harness.
tesseract_target_pch(tesseract_tests
    <catch2/catch_test_macros.hpp>
    <catch2/catch_approx.hpp>
    <string>
    <memory>
    <vector>
    <cstdint>
    <filesystem>
    <optional>
    <functional>
)

target_include_directories(tesseract_tests
    PRIVATE
        cpp
        # Allow tests to exercise the FFI conversion helpers that are
        # otherwise PRIVATE to tesseract_client. The functions are header-only
        # (inline) so no extra link is needed; just the include path.
        ${CMAKE_CURRENT_SOURCE_DIR}/../client/src)

# ffi_convert.h's bot-command schema decoding pulls in nlohmann/json.hpp
# (same header tesseract_client itself PCHes, but that's PRIVATE to that
# target and not propagated here) — link the header-only target so its
# INTERFACE include dir reaches tests too.
target_link_libraries(tesseract_tests PRIVATE nlohmann_json::nlohmann_json)
target_compile_definitions(tesseract_tests PRIVATE TESSERACT_TEST_DATA_DIR="${CMAKE_SOURCE_DIR}/sdk/tests/fixtures")

# All three archives are mutually dependent (same WHOLE_ARCHIVE pattern used
# by the UI executables) so every symbol is present regardless of link order.
# Catch2::Catch2WithMain must come before tesseract_sdk_ffi-static on Windows:
# audiopus_sys embeds a prebuilt opus.lib (containing opus_compare's main())
# into the Rust staticlib.  MSVC resolves 'main' from the first lib that
# provides it, so Catch2 must win the race before opus_compare.obj is loaded.
#
# tesseract_sdk_ffi-static joins the WHOLE_ARCHIVE group on Linux/macOS,
# mirroring ui/linux-qt, ui/linux-gtk, and ui/macos's own CMakeLists: GNU ld
# resolves undefined symbols in a single left-to-right pass, so a library
# providing a symbol (e.g. libwebrtc's XTest calls, only linked in via
# PkgConfig::XTST attached to tesseract_sdk_bridge_cxx's PUBLIC interface)
# must appear at or after the point where it's needed, not before. On
# Windows it stays outside the group — see ui/windows/CMakeLists.txt —
# to avoid duplicating import-descriptor stubs across static libs.
if(WIN32)
    target_link_libraries(tesseract_tests PRIVATE
        Catch2::Catch2WithMain
        $<LINK_LIBRARY:WHOLE_ARCHIVE,tesseract_sdk_bridge_cxx,tesseract_client>
        tesseract_sdk_ffi-static
        tesseract_app
    )
else()
    target_link_libraries(tesseract_tests PRIVATE
        Catch2::Catch2WithMain
        $<LINK_LIBRARY:WHOLE_ARCHIVE,tesseract_sdk_bridge_cxx,tesseract_client,tesseract_sdk_ffi-static>
        tesseract_app
    )
endif()
# Run the tests under the app's manifest, so process-wide settings such as the
# UTF-8 active code page match the shipped binary. The app embeds it through its
# .rc file; here CMake merges it in via the linker's /MANIFESTINPUT.
if(WIN32)
    target_sources(tesseract_tests PRIVATE ${PROJECT_SOURCE_DIR}/ui/windows/Tesseract.manifest)
endif()
# Register each Catch2 TEST_CASE as an individual ctest test.
include(Catch)
# Keychain-touching tests share the OS credential store (libsecret /
# Keychain / CredManager) and must not run concurrently; give them a
# shared RESOURCE_LOCK so ctest serialises them even under -jN.
catch_discover_tests(tesseract_tests
    TEST_SPEC "[keychain]"
    PROPERTIES RESOURCE_LOCK keychain
)
# Tests of what happens when the keyring can't be reached. Pointing libsecret
# at a bus that doesn't exist makes it fail for real; on platforms whose store
# doesn't use D-Bus these tests skip themselves.
catch_discover_tests(tesseract_tests
    TEST_SPEC "[no-keyring]"
    PROPERTIES ENVIRONMENT "DBUS_SESSION_BUS_ADDRESS=unix:path=/nonexistent"
)
# All other tests have no shared global state and can run in parallel.
catch_discover_tests(tesseract_tests
    TEST_SPEC "~[keychain]~[no-keyring]"
)

# The 3D engine built by cmake/Engine.cmake loads and serves its ABI.
if(TESSERACT_WITH_ENGINE)
    target_sources(tesseract_tests PRIVATE cpp/test_world_engine_scene.cpp cpp/test_world_view.cpp
        cpp/test_world_asset_loader.cpp cpp/test_world_room.cpp cpp/test_world_loader.cpp
        cpp/test_world_consent_dialog.cpp cpp/test_world_button_bar.cpp
        cpp/test_world_transfer.cpp)
    add_executable(engine_load_test engine/engine_load_test.cpp)
    target_link_libraries(engine_load_test PRIVATE tesseract_engine)
    add_test(NAME engine_load COMMAND engine_load_test)
endif()

# Every translatable UI string has an entry in every i18n/*.po, and the native
# shells only translate through tk::tr (see i18n/check_i18n.py).
find_package(Python3 COMPONENTS Interpreter)
find_program(XGETTEXT_FOR_TESTS xgettext)
if(Python3_Interpreter_FOUND AND XGETTEXT_FOR_TESTS)
    add_test(NAME i18n_catalogs_complete
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/i18n/check_i18n.py
                ${CMAKE_SOURCE_DIR})
endif()

# ui/shared layers only include downward (see tests/check_layering.py).
if(Python3_Interpreter_FOUND)
    add_test(NAME layering_check
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/check_layering.py
                ${CMAKE_SOURCE_DIR}/ui/shared)

    # Every shown state event type has a phrase (see the script).
    add_test(NAME state_event_phrases_check
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/check_state_event_phrases.py
                ${CMAKE_SOURCE_DIR}/sdk/src/client/state_events.rs
                ${CMAKE_SOURCE_DIR}/ui/shared/views/StateEventPhrases.cpp)

    # Offline unit tests of the CI smoke scripts (FakeServer only).
    add_test(NAME smoke_scripts_unittest
        COMMAND ${Python3_EXECUTABLE} -m unittest discover
                -s ${CMAKE_SOURCE_DIR}/scripts/ci/smoke -p "test_*.py")

    # No CxxString / CxxVector across the Rust bridge (see the script).
    add_test(NAME bridge_no_cxx_strings
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/check_bridge_strings.py
                ${CMAKE_SOURCE_DIR}/sdk/src/bridge.rs)
endif()

# The Rust crate stays rustfmt-formatted (STYLE.md); run `cargo fmt` to fix.
find_program(CARGO_FOR_TESTS cargo)
if(CARGO_FOR_TESTS)
    execute_process(COMMAND ${CARGO_FOR_TESTS} fmt --version
        RESULT_VARIABLE _rustfmt_rc OUTPUT_QUIET ERROR_QUIET)
    if(_rustfmt_rc EQUAL 0)
        add_test(NAME rust_fmt_check
            COMMAND ${CARGO_FOR_TESTS} fmt --check -p tesseract-sdk-ffi
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    endif()
endif()

# C++ sources match .clang-format (see tests/check_cxx_format.py). The script
# requires the clang-format major version pinned in tests/clang-format-version;
# run `git clang-format` (changed lines) or `clang-format -i <files>` to fix.
find_program(CLANG_FORMAT_FOR_TESTS clang-format)
if(Python3_Interpreter_FOUND AND CLANG_FORMAT_FOR_TESTS)
    # Another clang-format major formats differently: skip rather than fail.
    add_test(NAME cxx_format_check
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/check_cxx_format.py
                ${CMAKE_SOURCE_DIR} --clang-format ${CLANG_FORMAT_FOR_TESTS}
                --skip-wrong-version)
    set_tests_properties(cxx_format_check PROPERTIES SKIP_RETURN_CODE 77)
endif()

# clang-tidy is clean (see scripts/clang-tidy.py and .clang-tidy). It needs a
# non-unity, non-PCH tree, so it only runs in the linux-tidy preset's build
# (`ctest --test-dir build/linux-tidy -R clang_tidy_check`) and is skipped
# (exit 77) everywhere else, or when clang-tidy is not installed.
find_program(CLANG_TIDY_FOR_TESTS clang-tidy)
if(Python3_Interpreter_FOUND AND CLANG_TIDY_FOR_TESTS AND NOT TESSERACT_UNITY_BUILD
   AND NOT TESSERACT_ENABLE_PCH AND UNIX AND NOT APPLE)
    add_test(NAME clang_tidy_check
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/scripts/clang-tidy.py
                --build-dir ${CMAKE_BINARY_DIR} --no-build --skip-unsuitable)
    set_tests_properties(clang_tidy_check PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1800)
endif()
