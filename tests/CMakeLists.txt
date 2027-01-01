include(FetchContent)
include(GoogleTest)

# GoogleTest, pinned by version and hash.
FetchContent_Declare(googletest
  URL https://github.com/google/googletest/releases/download/v1.15.2/googletest-1.15.2.tar.gz
  URL_HASH SHA256=7b42b4d6ed48810c5362c265a17faebe90dc2373c885e5216439d37927f02926
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
# Same (dynamic) MSVC runtime as the rest of the project; no gmock, no install.
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

# --- Test media: generated with the FFmpeg CLI that ships with FFMPEG_ROOT ---
find_program(MVP_FFMPEG_EXE ffmpeg HINTS "${FFMPEG_ROOT}/bin" NO_DEFAULT_PATH)
if(NOT MVP_FFMPEG_EXE)
  message(FATAL_ERROR
    "The tests generate their media with ffmpeg, but '${FFMPEG_ROOT}/bin' has no ffmpeg "
    "executable. Use a full FFmpeg build or configure with -DMVP_BUILD_TESTS=OFF.")
endif()

set(MVP_TEST_MEDIA_DIR "${CMAKE_CURRENT_BINARY_DIR}/media")
set(MVP_TEST_MEDIA_STAMP "${MVP_TEST_MEDIA_DIR}/media.stamp")
add_custom_command(
  OUTPUT "${MVP_TEST_MEDIA_STAMP}"
  COMMAND "${CMAKE_COMMAND}" "-DFFMPEG=${MVP_FFMPEG_EXE}" "-DOUT_DIR=${MVP_TEST_MEDIA_DIR}"
          -P "${CMAKE_CURRENT_SOURCE_DIR}/generate_test_media.cmake"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/generate_test_media.cmake"
  COMMENT "Generating test media with ffmpeg"
  VERBATIM
)
add_custom_target(mvp_test_media DEPENDS "${MVP_TEST_MEDIA_STAMP}")

# --- Test executable: links the core objects directly to reach internal classes ---
file(GLOB MVP_TEST_SOURCES CONFIGURE_DEPENDS *.cc *.h)
add_executable(mvp_tests
  ${MVP_TEST_SOURCES}
  "${CMAKE_SOURCE_DIR}/src/app/region_geometry.cc"
)
add_dependencies(mvp_tests mvp_test_media)
target_include_directories(mvp_tests PRIVATE
  "${CMAKE_SOURCE_DIR}/src/app"
  $<TARGET_PROPERTY:mvp_core_objects,BINARY_DIR>  # Compiled shaders
)
target_link_libraries(mvp_tests PRIVATE mvp_core_objects GTest::gtest)
target_compile_definitions(mvp_tests PRIVATE
  MVP_CORE_STATIC_DEFINE
  MVP_TEST_MEDIA_DIR="${MVP_TEST_MEDIA_DIR}"
  MVP_TEST_LOG_FILE="${CMAKE_CURRENT_BINARY_DIR}/mvp_tests.log"
)

if(WIN32)
  add_custom_command(TARGET mvp_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
      $<TARGET_RUNTIME_DLLS:mvp_tests>
      $<TARGET_FILE_DIR:mvp_tests>
    COMMAND_EXPAND_LISTS
  )
  file(GLOB MVP_FFMPEG_DLLS "${FFMPEG_ROOT}/bin/*.dll")
  add_custom_command(TARGET mvp_tests POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${MVP_FFMPEG_DLLS} $<TARGET_FILE_DIR:mvp_tests>
  )
endif()

# Listed at test time, once the runtime DLLs sit next to the executable.
gtest_discover_tests(mvp_tests DISCOVERY_MODE PRE_TEST PROPERTIES TIMEOUT 180)

# Keep QApplication, the widget sources and Qt plugins out of mvp_tests.
find_package(Qt6 REQUIRED COMPONENTS Widgets Svg Test)
find_package(spdlog REQUIRED)
set(MVP_APP_DIR "${CMAKE_SOURCE_DIR}/src/app")

# mvp_add_ui_test(<target> <CTest name> <sources...>), with the plugins of the
# offscreen platform and, for pages that play video, the native one.
function(mvp_add_ui_test target name)
  add_executable(${target} ${ARGN} "${MVP_APP_DIR}/shared_ui.cc" "${MVP_APP_DIR}/resources/icons.qrc")
  set_target_properties(${target} PROPERTIES AUTOMOC ON AUTORCC ON)
  add_dependencies(${target} mvp_test_media)
  target_include_directories(${target} PRIVATE "${MVP_APP_DIR}")
  target_compile_definitions(${target} PRIVATE MVP_TEST_MEDIA_DIR="${MVP_TEST_MEDIA_DIR}")
  target_link_libraries(${target} PRIVATE mvp_core Qt6::Widgets Qt6::Svg Qt6::Test spdlog::spdlog)
  if(WIN32)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_RUNTIME_DLLS:${target}> ${MVP_FFMPEG_DLLS}
        $<TARGET_FILE_DIR:${target}>
      COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:${target}>/platforms"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:Qt6::QOffscreenIntegrationPlugin>
        $<TARGET_FILE:Qt6::QWindowsIntegrationPlugin>
        "$<TARGET_FILE_DIR:${target}>/platforms/"
      COMMAND_EXPAND_LISTS
    )
  endif()
  add_test(NAME ${name} COMMAND ${target})
  set_tests_properties(${name} PROPERTIES TIMEOUT 90)
endfunction()

mvp_add_ui_test(mvp_effect_panel_ui_tests EffectPanelTest
  ui/effect_panel_test.cc
  "${MVP_APP_DIR}/card.cc"
  "${MVP_APP_DIR}/effect_panel.cc"
  "${MVP_APP_DIR}/param_slider.cc"
  "${MVP_APP_DIR}/setting_row.cc"
  "${MVP_APP_DIR}/toggle_switch.cc"
)
mvp_add_ui_test(mvp_icon_ui_tests IconTest
  ui/icon_test.cc
  "${MVP_APP_DIR}/icon_button.cc"
)
mvp_add_ui_test(mvp_page_layout_ui_tests PageLayoutTest
  ui/page_layout_test.cc
  "${MVP_APP_DIR}/card.cc"
  "${MVP_APP_DIR}/flow_layout.cc"
  "${MVP_APP_DIR}/form_layout.cc"
)
mvp_add_ui_test(mvp_player_page_ui_tests PlayerPageTest
  ui/player_page_test.cc
  "${MVP_APP_DIR}/card.cc"
  "${MVP_APP_DIR}/effect_panel.cc"
  "${MVP_APP_DIR}/hover_preview_loader.cc"
  "${MVP_APP_DIR}/icon_button.cc"
  "${MVP_APP_DIR}/param_slider.cc"
  "${MVP_APP_DIR}/player_page.cc"
  "${MVP_APP_DIR}/seek_preview_popup.cc"
  "${MVP_APP_DIR}/seek_slider.cc"
  "${MVP_APP_DIR}/setting_row.cc"
  "${MVP_APP_DIR}/toggle_switch.cc"
  "${MVP_APP_DIR}/video_widget.cc"
)
mvp_add_ui_test(mvp_recent_recordings_ui_tests RecentRecordingsTest
  ui/recent_recordings_test.cc
  "${MVP_APP_DIR}/card.cc"
  "${MVP_APP_DIR}/elided_label.cc"
  "${MVP_APP_DIR}/form_layout.cc"
  "${MVP_APP_DIR}/icon_button.cc"
  "${MVP_APP_DIR}/media_preview_loader.cc"
  "${MVP_APP_DIR}/recent_recordings.cc"
  "${MVP_APP_DIR}/recording_row.cc"
  "${MVP_APP_DIR}/thumbnail_button.cc"
)
mvp_add_ui_test(mvp_transcoder_ui_tests TranscoderPageTest
  ui/transcoder_page_test.cc
  "${MVP_APP_DIR}/card.cc"
  "${MVP_APP_DIR}/elided_label.cc"
  "${MVP_APP_DIR}/form_layout.cc"
  "${MVP_APP_DIR}/icon_button.cc"
  "${MVP_APP_DIR}/media_preview_loader.cc"
  "${MVP_APP_DIR}/setting_row.cc"
  "${MVP_APP_DIR}/source_drop_zone.cc"
  "${MVP_APP_DIR}/status_card.cc"
  "${MVP_APP_DIR}/thumbnail_button.cc"
  "${MVP_APP_DIR}/transcoder_page.cc"
)
mvp_add_ui_test(mvp_recorder_ui_tests RecordingControllerTest
  ui/recording_controller_test.cc
  "${MVP_APP_DIR}/countdown_overlay.cc"
  "${MVP_APP_DIR}/desktop_mapping.cc"
  "${MVP_APP_DIR}/icon_button.cc"
  "${MVP_APP_DIR}/recording_controller.cc"
  "${MVP_APP_DIR}/recording_toolbar.cc"
  "${MVP_APP_DIR}/region_control_bar.cc"
  "${MVP_APP_DIR}/region_frame.cc"
  "${MVP_APP_DIR}/region_geometry.cc"
)
