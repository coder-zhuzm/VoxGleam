option(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION "Build the separate Mac linked pair recorder preview" OFF)
if(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION AND
   (NOT VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP OR NOT VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE OR
    VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT OR VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW OR
    VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT))
  message(FATAL_ERROR "Linked Pair Recorder Preview requires the native Mac printed-pair profile, separate from output, review and the file-only Timeline Preview.")
endif()
option(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT "Build the separate macOS file-only linked-edit workspace preview" OFF)
if(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT AND
   (NOT APPLE OR NOT CMAKE_HOST_APPLE OR NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR
    NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$" OR
    NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR
    CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "27.0" OR
    CMAKE_OSX_DEPLOYMENT_TARGET VERSION_GREATER_EQUAL "28.0" OR
    VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP OR VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP OR
    VOXGLEAM_BUILD_MAC_LIVE_LAB OR VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT OR
    VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE OR VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER OR
    VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE OR VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD OR
    VOXGLEAM_ENABLE_DESKTOP_SMOKE OR VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION))
  message(FATAL_ERROR "Timeline Preview requires native macOS 27 arm64, separate from audio, device, capture, startup-guard and smoke profiles.")
endif()
option(VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP "Build the separate Apple Silicon raw-capture test app" OFF)
option(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP "Build the separate Apple Silicon classic-rack plus capture test app" OFF)
option(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL "Enable transient snapshot diagnosis in the combined Mac trial only" OFF)
option(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE "Build the separate macOS RAW + processed-vocal developer trial" OFF)
option(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW "Build the separate Mac paired vocal record + review preview" OFF)
option(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW "Build the separate Mac post-record Wet range export preview" OFF)
option(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW "Build the separate Mac opt-in Wet and backing WAV export preview" OFF)
option(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW "Build the separate Mac whole-Wet export preview" OFF)
if(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW AND NOT VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW)
  message(FATAL_ERROR "Whole-Wet export requires the separate opt-in Mac paired Review profile.")
endif()
if(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW AND NOT VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW)
  message(FATAL_ERROR "Optional backing export requires the independent Wet range export preview.")
endif()
if(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW AND NOT VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW)
  message(FATAL_ERROR "Wet range export requires the separate opt-in Mac paired Review profile.")
endif()
if(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW AND
   (NOT VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE OR VOXGLEAM_ENABLE_MAC_LIVE_RACK))
  message(FATAL_ERROR "Paired review requires the independent non-live paired recording trial profile.")
endif()
if(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE AND
   (NOT VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP OR VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL))
  message(FATAL_ERROR "The paired vocal trial requires Mac Rack Capture Test with the raw-only snapshot panel OFF.")
endif()
if(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL AND NOT VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP)
  message(FATAL_ERROR "The snapshot panel requires the combined native Mac Rack Capture Test profile.")
endif()
if(VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP AND VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP)
  message(FATAL_ERROR "Choose either Capture Test or Rack Capture Test, not both.")
endif()
if(VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP OR VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP)
  if(NOT APPLE OR NOT CMAKE_HOST_APPLE OR NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR
     NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$" OR
     NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR
     CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "27.0" OR
     CMAKE_OSX_DEPLOYMENT_TARGET VERSION_GREATER_EQUAL "28.0" OR
     VOXGLEAM_BUILD_MAC_LIVE_LAB OR VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE OR
     VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER OR VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE OR
     VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD OR VOXGLEAM_ENABLE_DESKTOP_SMOKE)
    message(FATAL_ERROR "Capture Test needs native macOS 27 arm64 with all old rack/picker, startup-guard and smoke profiles OFF.")
  endif()
  if(NOT CMAKE_OBJCXX_COMPILER_LOADED)
    enable_language(OBJCXX)
  endif()
  if(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION)
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Linked Pair Recorder Preview"
      BUNDLE_ID "app.voxgleam.desktop.linked-pair-recorder-preview"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Records only after you select an input, confirm an existing linked-edit workspace, and press Record. Registers only complete paired takes; no monitoring or streaming.")
  elseif(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW)
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Whole Wet Export Preview"
      BUNDLE_ID "app.voxgleam.desktop.whole-wet-export-preview"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Records only after explicit input and Record. Saves the exact wet track only after an explicit request and selection of a new local WAV. No monitoring or streaming.")
  elseif(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW)
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Wet Backing Export Preview"
      BUNDLE_ID "app.voxgleam.desktop.wet-backing-export-preview"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Records only after explicit input and Record. Optional local backing contributes only to a requested new offline export. No monitoring or streaming.")
  elseif(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW)
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Wet Export Preview"
      BUNDLE_ID "app.voxgleam.desktop.wet-export-preview"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Records paired vocals only after explicit input selection and Record. Reviews on an explicitly chosen output and saves requested Wet excerpts as new WAV files. No monitoring or streaming.")
  elseif(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW)
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Vocal Review Preview"
      BUNDLE_ID "app.voxgleam.desktop.vocal-review-preview"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Records paired vocals only after you select an input and press Record. Recorded vocals can be reviewed on an explicitly chosen output. No monitoring or streaming.")
  elseif(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE)
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Vocal Pair Test"
      BUNDLE_ID "app.voxgleam.desktop.vocal-pair-test"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Records paired raw and processed vocals after you select an input and press Record. No monitoring or streaming.")
  elseif(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP)
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Rack Capture Test"
      BUNDLE_ID "app.voxgleam.desktop.rack-capture-test"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Test recording only, after choosing an input and explicitly clicking Record. The rack does not monitor or stream.")
  else()
    set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Capture Test"
      BUNDLE_ID "app.voxgleam.desktop.capture-test"
      MICROPHONE_PERMISSION_ENABLED TRUE
      MICROPHONE_PERMISSION_TEXT "Test recording only, after choosing an input and explicitly clicking Record.")
  endif()
elseif(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT)
  set(_vg_rack_desktop_identity PRODUCT_NAME "VoxGleam Timeline Preview"
    BUNDLE_ID "app.voxgleam.desktop.timeline-project-preview")
else()
  voxgleam_mac_lab_app_args(_vg_rack_desktop_identity)
endif()
juce_add_gui_app(VoxGleamDesktop COMPANY_NAME "VoxGleam" ${_vg_rack_desktop_identity})
unset(_vg_rack_desktop_identity)
target_sources(VoxGleamDesktop PRIVATE main.cpp)
if(VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION=1)
endif()
if(VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW=1
    VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE=1)
endif()
if(VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT=1)
endif()
if(VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW=1)
endif()
if(VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW=1)
endif()
if(VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW=1)
endif()
if(VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_CAPTURE_SNAPSHOT_PANEL=1)
endif()
if(VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1)
  if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(vg_mac_printed_vocal_fixture "${PROJECT_SOURCE_DIR}/tests/recording/mac_printed_vocal_fixture.cpp")
    target_compile_features(vg_mac_printed_vocal_fixture PRIVATE cxx_std_20)
    target_include_directories(vg_mac_printed_vocal_fixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
    target_link_libraries(vg_mac_printed_vocal_fixture PRIVATE Threads::Threads)
    add_test(NAME vg_mac_printed_vocal_fixture COMMAND vg_mac_printed_vocal_fixture)
  endif()
endif()

target_compile_features(VoxGleamDesktop PRIVATE cxx_std_20)
target_include_directories(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
option(VOXGLEAM_ENABLE_FLAC_BACKING_PREVIEW "Enable the bundled FLAC decoder for local backing waveform preview" OFF)
option(VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW "Enable bundled Ogg Vorbis waveform preview (no playback)" OFF)
target_compile_definitions(VoxGleamDesktop PRIVATE
  VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW=$<BOOL:${VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW}>
  JUCE_USE_OGGVORBIS=$<BOOL:${VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW}>
  JUCE_USE_MP3AUDIOFORMAT=0
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_JACK=0 JUCE_DIRECTSOUND=0
  JUCE_ASIO=0 JUCE_USE_FLAC=$<BOOL:${VOXGLEAM_ENABLE_FLAC_BACKING_PREVIEW}>)
option(VOXGLEAM_ENABLE_DESKTOP_SMOKE "Enable automated GUI proof startup mode" OFF)
set_property(SOURCE main.cpp APPEND PROPERTY COMPILE_DEFINITIONS VOXGLEAM_DESKTOP_SMOKE=$<BOOL:${VOXGLEAM_ENABLE_DESKTOP_SMOKE}>)
target_link_libraries(VoxGleamDesktop PRIVATE juce::juce_gui_basics
  juce::juce_audio_formats ${CMAKE_DL_LIBS})
if(MSVC)
  target_compile_options(VoxGleamDesktop PRIVATE /utf-8)
endif()

if(VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP OR VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP)
  target_sources(VoxGleamDesktop PRIVATE
    "${PROJECT_SOURCE_DIR}/core/recording/mac_raw_input.mm"
    "${PROJECT_SOURCE_DIR}/core/recording/mac_capture_bridge.mm")
  set_target_properties(VoxGleamDesktop PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_BUILD_MAC_RAW_INPUT=1)
  if(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP)
    target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_BUILD_MAC_RACK_CAPTURE_APP=1)
  else()
    target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_BUILD_MAC_RAW_CAPTURE_APP=1)
  endif()
  set_property(SOURCE
    "${PROJECT_SOURCE_DIR}/core/recording/mac_raw_input.mm"
    "${PROJECT_SOURCE_DIR}/core/recording/mac_capture_bridge.mm"
    APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc -fblocks)
  find_library(VOX_CAPTURE_AUDIO_UNIT AudioUnit REQUIRED)
  find_library(VOX_CAPTURE_AUDIO_TOOLBOX AudioToolbox REQUIRED)
  find_library(VOX_CAPTURE_FOUNDATION Foundation REQUIRED)
  find_library(VOX_CAPTURE_AVFOUNDATION AVFoundation REQUIRED)
  target_link_libraries(VoxGleamDesktop PRIVATE ${VOX_CAPTURE_AUDIO_UNIT} ${VOX_CAPTURE_AUDIO_TOOLBOX}
    ${VOX_CAPTURE_FOUNDATION} ${VOX_CAPTURE_AVFOUNDATION})
endif()

if(WIN32)
  target_sources(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}/core/rack/endpoint_inventory_windows.cpp")
  target_link_libraries(VoxGleamDesktop PRIVATE juce::juce_audio_devices ole32 uuid)
  set(VOXGLEAM_DESKTOP_EBUR128_DLL "" CACHE FILEPATH "Optional trusted x64 libebur128 build to bundle")
  if(VOXGLEAM_DESKTOP_EBUR128_DLL)
    if(NOT EXISTS "${VOXGLEAM_DESKTOP_EBUR128_DLL}")
      message(FATAL_ERROR "VOXGLEAM_DESKTOP_EBUR128_DLL does not exist")
    endif()
    add_custom_command(TARGET VoxGleamDesktop POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${VOXGLEAM_DESKTOP_EBUR128_DLL}"
      "$<TARGET_FILE_DIR:VoxGleamDesktop>/ebur128.dll" VERBATIM)
  endif()
endif()

option(VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT "Explicit output-only AUHAL audition for Apple Silicon" OFF)
if(VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT)
  if(NOT APPLE OR NOT CMAKE_HOST_APPLE OR NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR
     NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR
     VOXGLEAM_BUILD_MAC_LIVE_LAB OR VOXGLEAM_ENABLE_DESKTOP_SMOKE)
    message(FATAL_ERROR "Mac audition requires a native arm64 desktop with Live Lab and smoke OFF")
  endif()
  find_library(VOX_AUDITION_AUDIO_UNIT AudioUnit REQUIRED)
  find_library(VOX_AUDITION_AUDIO_TOOLBOX AudioToolbox REQUIRED)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_ANALYSIS_OUTPUT=1)
  target_link_libraries(VoxGleamDesktop PRIVATE ${VOX_AUDITION_AUDIO_UNIT} ${VOX_AUDITION_AUDIO_TOOLBOX})
endif()

if(APPLE)
  if(NOT VOXGLEAM_BUILD_MAC_LIVE_LAB)
    target_sources(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}/core/rack/endpoint_inventory_macos.cpp")
  endif()
  find_library(VOX_DESKTOP_CORE_AUDIO CoreAudio REQUIRED)
  find_library(VOX_DESKTOP_CORE_FOUNDATION CoreFoundation REQUIRED)
  target_link_libraries(VoxGleamDesktop PRIVATE ${VOX_DESKTOP_CORE_AUDIO} ${VOX_DESKTOP_CORE_FOUNDATION})
  if(VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW)
    find_library(VOX_DESKTOP_AUDIO_TOOLBOX AudioToolbox REQUIRED)
    target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_APPLE_AAC_PREVIEW=1)
    target_link_libraries(VoxGleamDesktop PRIVATE ${VOX_DESKTOP_AUDIO_TOOLBOX})
  endif()
  include("${PROJECT_SOURCE_DIR}/cmake/VoxGleamMacDesktopMeter.cmake")
endif()

option(VOXGLEAM_BUILD_SUGGESTION_FIXTURE "Build the synthetic suggestion review test window" OFF)
if(VOXGLEAM_BUILD_SUGGESTION_FIXTURE)
  if(NOT BUILD_TESTING)
    message(FATAL_ERROR "The suggestion fixture is test-only; enable BUILD_TESTING")
  endif()
  juce_add_gui_app(VGSuggestionFixture PRODUCT_NAME "VoxGleam suggestion test")
  target_sources(VGSuggestionFixture PRIVATE "${PROJECT_SOURCE_DIR}/tests/desktop/suggestion_fixture.cpp")
  target_include_directories(VGSuggestionFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGSuggestionFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGSuggestionFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  if(MSVC)
    target_compile_options(VGSuggestionFixture PRIVATE /utf-8)
  endif()
  target_link_libraries(VGSuggestionFixture PRIVATE juce::juce_gui_basics)

  # Build/link coverage only; CTest must not start a GUI on headless runners.
  juce_add_gui_app(VGSuggestionSaveFixture PRODUCT_NAME "VoxGleam suggestion save fixture")
  target_sources(VGSuggestionSaveFixture PRIVATE "${PROJECT_SOURCE_DIR}/tests/desktop/suggestion_save_native.cpp")
  target_include_directories(VGSuggestionSaveFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGSuggestionSaveFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGSuggestionSaveFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  if(MSVC)
    target_compile_options(VGSuggestionSaveFixture PRIVATE /utf-8)
  endif()
  target_link_libraries(VGSuggestionSaveFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_VORBIS_PREVIEW_FIXTURE "Build the file-only Ogg Vorbis verification target" OFF)
if(VOXGLEAM_BUILD_VORBIS_PREVIEW_FIXTURE)
  add_executable(vg_backing_vorbis "${PROJECT_SOURCE_DIR}/tests/desktop/backing_vorbis_fixture.cpp")
  target_include_directories(vg_backing_vorbis PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(vg_backing_vorbis PRIVATE cxx_std_20)
  target_compile_definitions(vg_backing_vorbis PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_USE_MP3AUDIOFORMAT=0
    JUCE_USE_OGGVORBIS=$<BOOL:${VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW}>
    VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW=$<BOOL:${VOXGLEAM_ENABLE_VORBIS_BACKING_PREVIEW}>)
  if(MSVC)
    target_compile_options(vg_backing_vorbis PRIVATE /utf-8)
  endif()
  target_link_libraries(vg_backing_vorbis PRIVATE juce::juce_audio_formats ${CMAKE_DL_LIBS})
endif()

option(VOXGLEAM_BUILD_SCENE_RACK_FIXTURE "Build synthetic scene rack test window" OFF)
if(VOXGLEAM_BUILD_SCENE_RACK_FIXTURE)
  if(NOT BUILD_TESTING)
    message(FATAL_ERROR "The scene rack fixture is test-only; enable BUILD_TESTING")
  endif()
  juce_add_gui_app(VGSceneRackFixture PRODUCT_NAME "VoxGleam scene rack fixture")
  target_sources(VGSceneRackFixture PRIVATE "${PROJECT_SOURCE_DIR}/tests/desktop/scene_rack_fixture.cpp")
  target_include_directories(VGSceneRackFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGSceneRackFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGSceneRackFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  if(MSVC)
    target_compile_options(VGSceneRackFixture PRIVATE /utf-8)
  endif()
  target_link_libraries(VGSceneRackFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_RACK_GATE_FIXTURE "Build the Linux synthetic JUCE noise gate window" OFF)
if(VOXGLEAM_BUILD_RACK_GATE_FIXTURE)
  if(NOT BUILD_TESTING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The rack gate window is a Linux-only graphical test fixture")
  endif()
  # Run manually with a disposable display; ordinary headless CTest does not launch it.
  add_executable(vg_rack_gate_fixture "${PROJECT_SOURCE_DIR}/tests/desktop/rack_gate_fixture.cpp")
  target_include_directories(vg_rack_gate_fixture PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(vg_rack_gate_fixture PRIVATE cxx_std_20)
  target_compile_definitions(vg_rack_gate_fixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_MP3AUDIOFORMAT=0)
  target_link_libraries(vg_rack_gate_fixture PRIVATE juce::juce_gui_basics juce::juce_audio_formats ${CMAKE_DL_LIBS})
endif()

option(VOXGLEAM_BUILD_SCENE_BACKUP_RECOVERY_FIXTURE "Build the Linux synthetic JUCE backup recovery window" OFF)
if(VOXGLEAM_BUILD_SCENE_BACKUP_RECOVERY_FIXTURE)
  if(NOT BUILD_TESTING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The scene backup recovery window is a Linux-only graphical test fixture")
  endif()
  # Requires an explicitly provided disposable display and an empty private
  # fixture directory. Do not start it from ordinary headless CTest.
  juce_add_gui_app(VGSceneBackupRecoveryFixture PRODUCT_NAME "VoxGleam scene backup recovery fixture")
  target_sources(VGSceneBackupRecoveryFixture PRIVATE "${PROJECT_SOURCE_DIR}/tests/desktop/scene_backup_recovery_fixture.cpp")
  target_include_directories(VGSceneBackupRecoveryFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGSceneBackupRecoveryFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGSceneBackupRecoveryFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_MP3AUDIOFORMAT=0)
  target_link_libraries(VGSceneBackupRecoveryFixture PRIVATE juce::juce_gui_basics juce::juce_audio_formats ${CMAKE_DL_LIBS})
endif()

option(VOXGLEAM_BUILD_TAKE_PANEL_FIXTURE "Build synthetic take/output fixture" OFF)
if(VOXGLEAM_BUILD_TAKE_PANEL_FIXTURE)
  if(NOT BUILD_TESTING)
    message(FATAL_ERROR "The take/output fixture is test-only; enable BUILD_TESTING")
  endif()
  add_subdirectory("${PROJECT_SOURCE_DIR}/tests/take_panel" "${CMAKE_CURRENT_BINARY_DIR}/take_panel_fixture")
endif()

if(APPLE AND VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE)
  target_sources(VoxGleamDesktop PRIVATE mac_microphone_status.mm)
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE=1)
  set_target_properties(VoxGleamDesktop PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
  set_property(SOURCE mac_microphone_status.mm APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc)
  find_library(VOX_DESKTOP_AV_FOUNDATION AVFoundation REQUIRED)
  find_library(VOX_DESKTOP_FOUNDATION Foundation REQUIRED)
  target_link_libraries(VoxGleamDesktop PRIVATE ${VOX_DESKTOP_AV_FOUNDATION} ${VOX_DESKTOP_FOUNDATION})
endif()

voxgleam_mac_lab_bind(VoxGleamDesktop)

# Explicit candidate only. Disabled builds preserve the original entrypoint,
# sources, platform dependencies and behavior.
option(VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD "Opt in to activation-only single-instance startup (native validation pending)" OFF)
if(VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD)
  if(WIN32 AND CMAKE_SYSTEM_NAME STREQUAL "Windows")
    target_sources(VoxGleamDesktop PRIVATE startup_guard_windows.cpp)
    target_link_libraries(VoxGleamDesktop PRIVATE advapi32 user32)
    set_property(SOURCE startup_guard_windows.cpp APPEND PROPERTY
      COMPILE_DEFINITIONS NOMINMAX _WIN32_WINNT=0x0A00)
  elseif(APPLE AND CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    get_target_property(_vg_startup_bundle VoxGleamDesktop JUCE_BUNDLE_ID)
    if(VOXGLEAM_BUILD_MAC_LIVE_LAB)
      set(_vg_startup_wanted_bundle "app.voxgleam.desktop.audio-lab")
    else()
      set(_vg_startup_wanted_bundle "app.voxgleam.desktop")
    endif()
    if(NOT _vg_startup_bundle STREQUAL _vg_startup_wanted_bundle)
      message(FATAL_ERROR "Startup guard requires the exact production or Audio Lab bundle identity")
    endif()
    unset(_vg_startup_bundle)
    unset(_vg_startup_wanted_bundle)
    if(NOT CMAKE_OBJCXX_COMPILER_LOADED)
      enable_language(OBJCXX)
    endif()
    target_sources(VoxGleamDesktop PRIVATE startup_guard_macos.mm)
    set_target_properties(VoxGleamDesktop PROPERTIES OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES)
    set_property(SOURCE startup_guard_macos.mm APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc)
    find_library(VOX_STARTUP_APPKIT NAMES AppKit REQUIRED)
    find_library(VOX_STARTUP_FOUNDATION NAMES Foundation REQUIRED)
    find_library(VOX_STARTUP_BSM NAMES bsm REQUIRED)
    target_link_libraries(VoxGleamDesktop PRIVATE ${VOX_STARTUP_APPKIT} ${VOX_STARTUP_FOUNDATION} ${VOX_STARTUP_BSM})
  else()
    message(FATAL_ERROR "The desktop startup-guard experiment is only available for Windows desktop or macOS; keep it OFF elsewhere")
  endif()
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_DESKTOP_STARTUP_GUARD=1)
endif()

option(VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE "Windows read-only audio device workspace" OFF)
option(VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER "Opt-in Windows/macOS inventory-only rack endpoint chooser" OFF)
if(VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER)
  if(NOT WIN32 AND NOT APPLE)
    message(FATAL_ERROR "The inventory-only direction picker is an opt-in Windows/macOS desktop feature.")
  endif()
  if(VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE OR VOXGLEAM_BUILD_MAC_LIVE_LAB OR VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE)
    message(FATAL_ERROR "The direction picker does not compose with an experimental/live device workspace.")
  endif()
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER=1)
  if(WIN32)
    target_compile_definitions(VoxGleamDesktop PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
  endif()
  # The existing desktop target already links CoreAudio/CoreFoundation or
  # Windows COM/UUID. No audio lab, permission provider or extra stack here.
endif()
if(WIN32 AND VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE)
  target_sources(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}/core/rack/wasapi_preflight_windows.cpp")
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE=1 NOMINMAX _WIN32_WINNT=0x0A00)
  # SDK inventory/ole32/uuid are already linked by the default Windows target.
  # No audible, capture, or automatic endpoint selection macro is defined.
endif()

include("${CMAKE_CURRENT_LIST_DIR}/windows_mic_privacy_picker.cmake")

option(VOXGLEAM_BUILD_MAC_RAW_CAPTURE_WORKSPACE_FIXTURE "Build the Linux synthetic Capture Test workspace fixture" OFF)
if(VOXGLEAM_BUILD_MAC_RAW_CAPTURE_WORKSPACE_FIXTURE)
  if(NOT BUILD_TESTING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The raw-capture workspace fixture requires an isolated Linux graphical test build.")
  endif()
  juce_add_gui_app(VGMacRawCaptureWorkspaceFixture PRODUCT_NAME "VoxGleam capture workspace test")
  target_sources(VGMacRawCaptureWorkspaceFixture PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/desktop/mac_raw_capture_workspace_fixture.cpp")
  target_include_directories(VGMacRawCaptureWorkspaceFixture PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGMacRawCaptureWorkspaceFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGMacRawCaptureWorkspaceFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(VGMacRawCaptureWorkspaceFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE "Build actual paired review controls with synthetic device owners only" OFF)
if(VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE)
  if(NOT BUILD_TESTING OR NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "The paired review fixture needs a graphical macOS or Linux test environment.")
  endif()
  juce_add_gui_app(VGMacPairedReviewFixture PRODUCT_NAME "VoxGleam synthetic paired review fixture")
  target_sources(VGMacPairedReviewFixture PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/desktop/mac_vocal_pair_review_mount_fixture.cpp")
  target_include_directories(VGMacPairedReviewFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGMacPairedReviewFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGMacPairedReviewFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1 VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW=1
    VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE=1)
  target_link_libraries(VGMacPairedReviewFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE "Build the Wet export window with synthetic recording and output only" OFF)
if(VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE)
  if(NOT BUILD_TESTING OR NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "The Wet export fixture needs a graphical macOS or Linux test environment.")
  endif()
  juce_add_gui_app(VGMacWetExportFixture PRODUCT_NAME "VoxGleam synthetic Wet export fixture")
  target_sources(VGMacWetExportFixture PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/desktop/mac_vocal_pair_export_mount_fixture.cpp")
  target_include_directories(VGMacWetExportFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGMacWetExportFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGMacWetExportFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1 VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW=1
    VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW=1 VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE=1
    VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE=1)
  target_link_libraries(VGMacWetExportFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_WET_BACKING_EXPORT_GUI_FIXTURE "Build synthetic Mac backing export window assertions" OFF)
if(VOXGLEAM_BUILD_WET_BACKING_EXPORT_GUI_FIXTURE)
  if(NOT BUILD_TESTING OR NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "The optional backing fixture needs a graphical macOS or Linux test environment.")
  endif()
  juce_add_gui_app(VGMacWetBackingExportFixture PRODUCT_NAME "VoxGleam synthetic Wet backing export fixture")
  target_sources(VGMacWetBackingExportFixture PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/desktop/mac_wet_backing_export_mount_fixture.cpp")
  target_include_directories(VGMacWetBackingExportFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGMacWetBackingExportFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGMacWetBackingExportFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1 VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW=1
    VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW=1 VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW=1
    VOXGLEAM_BUILD_PAIRED_REVIEW_GUI_FIXTURE=1 VOXGLEAM_BUILD_PAIRED_EXPORT_GUI_FIXTURE=1
    VOXGLEAM_BUILD_WET_BACKING_EXPORT_GUI_FIXTURE=1)
  target_link_libraries(VGMacWetBackingExportFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE "Build synthetic Whole-Wet export workspace assertions" OFF)
if(VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE)
  if(NOT BUILD_TESTING OR NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "The Whole-Wet fixture needs a graphical macOS or Linux test environment.")
  endif()
  juce_add_gui_app(VGMacWholeWetExportFixture PRODUCT_NAME "VoxGleam synthetic Whole Wet export fixture")
  target_sources(VGMacWholeWetExportFixture PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/desktop/mac_whole_wet_export_mount_fixture.cpp")
  target_include_directories(VGMacWholeWetExportFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGMacWholeWetExportFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGMacWholeWetExportFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1 VOXGLEAM_ENABLE_MAC_PAIRED_REVIEW=1
    VOXGLEAM_ENABLE_MAC_WET_EXPORT_PREVIEW=1 VOXGLEAM_ENABLE_MAC_WET_BACKING_EXPORT_PREVIEW=1
    VOXGLEAM_ENABLE_MAC_WHOLE_WET_EXPORT_PREVIEW=1 VOXGLEAM_ENABLE_MAC_LONG_WET_ARCHIVE_BRIDGE=1
    VOXGLEAM_BUILD_WHOLE_WET_EXPORT_GUI_FIXTURE=1)
  target_link_libraries(VGMacWholeWetExportFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_DIRECTION_PICKER_WORKSPACE_FIXTURE "Build the Linux synthetic endpoint picker workspace" OFF)
if(VOXGLEAM_BUILD_DIRECTION_PICKER_WORKSPACE_FIXTURE)
  if(NOT BUILD_TESTING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The endpoint picker workspace fixture requires a disposable Linux GUI test build.")
  endif()
  juce_add_gui_app(VGDirectionPickerWorkspaceFixture PRODUCT_NAME "VoxGleam direction picker test")
  target_sources(VGDirectionPickerWorkspaceFixture PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/desktop/direction_picker_workspace_fixture.cpp")
  target_include_directories(VGDirectionPickerWorkspaceFixture PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGDirectionPickerWorkspaceFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGDirectionPickerWorkspaceFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_MP3AUDIOFORMAT=0)
  target_link_libraries(VGDirectionPickerWorkspaceFixture PRIVATE juce::juce_gui_basics
    juce::juce_audio_formats ${CMAKE_DL_LIBS})
endif()

option(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_WORKSPACE_FIXTURE "Build Linux synthetic Rack Capture Test workspace fixture" OFF)
if(VOXGLEAM_BUILD_MAC_RACK_CAPTURE_WORKSPACE_FIXTURE)
  if(NOT BUILD_TESTING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The rack-capture workspace fixture needs a disposable Linux graphical environment.")
  endif()
  juce_add_gui_app(VGMacRackCaptureWorkspaceFixture PRODUCT_NAME "VoxGleam rack capture workspace test")
  target_sources(VGMacRackCaptureWorkspaceFixture PRIVATE
    "${PROJECT_SOURCE_DIR}/tests/desktop/mac_rack_capture_workspace_fixture.cpp")
  target_include_directories(VGMacRackCaptureWorkspaceFixture PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGMacRackCaptureWorkspaceFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGMacRackCaptureWorkspaceFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_MP3AUDIOFORMAT=0)
  target_link_libraries(VGMacRackCaptureWorkspaceFixture PRIVATE juce::juce_gui_basics juce::juce_audio_formats ${CMAKE_DL_LIBS})
endif()

if(VOXGLEAM_VALIDATE_DEVICE_CANDIDATES)
  # Parses the callback wiring contract but does not install an adapter.
  target_sources(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}/tests/desktop/rack_wiring_build.cpp")
endif()

if(WIN32 AND VOXGLEAM_VALIDATE_DEVICE_CANDIDATES)
  # Exercise the four experimental macros in an isolated object, not inside
  # the shipping desktop (whose read-only definition and default stay intact).
  add_library(vg_win_backing_pane_compile OBJECT
    "${PROJECT_SOURCE_DIR}/tests/desktop/win_monitor_backing_compile.cpp")
  target_include_directories(vg_win_backing_pane_compile PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include"
    "${VOXGLEAM_JUCE_SOURCE_DIR}/modules")
  target_compile_features(vg_win_backing_pane_compile PRIVATE cxx_std_20)
  target_compile_definitions(vg_win_backing_pane_compile PRIVATE
    JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    NOMINMAX _WIN32_WINNT=0x0A00
    VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE=1 VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW=1
    VOXGLEAM_ENABLE_WASAPI_MONITOR_LAB=1 VOXGLEAM_ENABLE_WINDOWS_LAB_BACKING=1)
  if(MSVC)
    target_compile_options(vg_win_backing_pane_compile PRIVATE /utf-8)
  endif()
endif()

# Linux-only synthetic message-loop regression; not a shipping app target.
option(VOXGLEAM_BUILD_DRAFT_COMPARISON_FIXTURE "Build offline draft guard fixture (Linux only)" OFF)
if(VOXGLEAM_BUILD_DRAFT_COMPARISON_FIXTURE)
  if(NOT BUILD_TESTING OR NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The draft comparison fixture requires Linux and BUILD_TESTING")
  endif()
  add_executable(vg_draft_comparison_guard "${PROJECT_SOURCE_DIR}/tests/desktop/draft_comparison_guard_fixture.cpp")
  target_include_directories(vg_draft_comparison_guard PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(vg_draft_comparison_guard PRIVATE cxx_std_20)
  target_compile_definitions(vg_draft_comparison_guard PRIVATE
    JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_JACK=0
    JUCE_ASIO=0 JUCE_DIRECTSOUND=0 JUCE_USE_MP3AUDIOFORMAT=0 JUCE_USE_OGGVORBIS=0
    JUCE_USE_FLAC=0 VOXGLEAM_DESKTOP_SMOKE=0)
  target_link_libraries(vg_draft_comparison_guard PRIVATE
    juce::juce_gui_basics juce::juce_audio_formats ${CMAKE_DL_LIBS})
endif()

option(VOXGLEAM_BUILD_WORKBENCH_RECOVERY_FIXTURE "Build offline recovery-guide window test (macOS)" OFF)
if(VOXGLEAM_BUILD_WORKBENCH_RECOVERY_FIXTURE)
  if(NOT APPLE OR NOT BUILD_TESTING)
    message(FATAL_ERROR "Workbench recovery fixture requires macOS, BUILD_TESTING and a usable GUI session.")
  endif()
  add_executable(vg_workbench_recovery_guide
    "${PROJECT_SOURCE_DIR}/tests/desktop/workbench_recovery_guide.cpp"
    "${PROJECT_SOURCE_DIR}/core/rack/endpoint_inventory_macos.cpp")
  target_compile_features(vg_workbench_recovery_guide PRIVATE cxx_std_20)
  target_include_directories(vg_workbench_recovery_guide PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_definitions(vg_workbench_recovery_guide PRIVATE
    JUCE_MODAL_LOOPS_PERMITTED=1 VOXGLEAM_DESKTOP_SMOKE=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_JACK=0 JUCE_DIRECTSOUND=0 JUCE_ASIO=0 JUCE_USE_MP3AUDIOFORMAT=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_FLAC=0)
  target_link_libraries(vg_workbench_recovery_guide PRIVATE juce::juce_gui_basics juce::juce_audio_formats
    ${VOX_DESKTOP_CORE_AUDIO} ${VOX_DESKTOP_CORE_FOUNDATION} ${CMAKE_DL_LIBS})
  add_test(NAME vg_workbench_recovery_guide_window COMMAND vg_workbench_recovery_guide)

  add_executable(vg_recovery_handoff_panel "${PROJECT_SOURCE_DIR}/tests/desktop/recovery_handoff_panel_fixture.cpp")
  target_compile_features(vg_recovery_handoff_panel PRIVATE cxx_std_20)
  target_include_directories(vg_recovery_handoff_panel PRIVATE "${PROJECT_SOURCE_DIR}")
  target_compile_definitions(vg_recovery_handoff_panel PRIVATE
    JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(vg_recovery_handoff_panel PRIVATE juce::juce_gui_basics)
  add_test(NAME vg_recovery_handoff_panel_window COMMAND vg_recovery_handoff_panel)
endif()

# Hardware-free desktop event-order regression; no device inventory or WASAPI opens.
option(VOXGLEAM_BUILD_WIN_OUTPUT_SELECTION_FIXTURE "Build Windows Workbench output selection-order fixture" OFF)
if(VOXGLEAM_BUILD_WIN_OUTPUT_SELECTION_FIXTURE)
  if(NOT WIN32)
    message(FATAL_ERROR "The output selection fixture requires Windows")
  endif()
  add_executable(vg_win_selection "${PROJECT_SOURCE_DIR}/tests/desktop/win_output_selection_fixture.cpp")
  target_include_directories(vg_win_selection PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(vg_win_selection PRIVATE cxx_std_20)
  if(MSVC)
    target_compile_options(vg_win_selection PRIVATE /utf-8)
  endif()
  target_compile_definitions(vg_win_selection PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0 JUCE_JACK=0 JUCE_DIRECTSOUND=0 JUCE_ASIO=0 JUCE_USE_MP3AUDIOFORMAT=0
    JUCE_USE_OGGVORBIS=0 JUCE_USE_FLAC=0 VOXGLEAM_DESKTOP_SMOKE=0)
  target_link_libraries(vg_win_selection PRIVATE juce::juce_gui_basics juce::juce_audio_formats juce::juce_audio_devices ole32 uuid)
  if(BUILD_TESTING)
    foreach(scenario late mismatch)
      add_test(NAME vg_win_selection_${scenario} COMMAND vg_win_selection ${scenario})
      set_tests_properties(vg_win_selection_${scenario} PROPERTIES TIMEOUT 20)
    endforeach()
  endif()
endif()

option(VOXGLEAM_BUILD_MAC_SELECTION_FIXTURE "Build Mac audition selection-order regression (no devices)" OFF)
if(VOXGLEAM_BUILD_MAC_SELECTION_FIXTURE)
  if(NOT APPLE OR NOT BUILD_TESTING)
    message(FATAL_ERROR "Mac selection fixture requires macOS, BUILD_TESTING and a usable GUI session.")
  endif()
  add_executable(vg_mac_selection
    "${PROJECT_SOURCE_DIR}/tests/desktop/mac_analysis_host_fixture.cpp"
    "${PROJECT_SOURCE_DIR}/core/rack/endpoint_inventory_macos.cpp")
  target_compile_features(vg_mac_selection PRIVATE cxx_std_20)
  target_include_directories(vg_mac_selection PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_definitions(vg_mac_selection PRIVATE
    JUCE_MODAL_LOOPS_PERMITTED=1 VOXGLEAM_DESKTOP_SMOKE=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    JUCE_JACK=0 JUCE_DIRECTSOUND=0 JUCE_ASIO=0 JUCE_USE_MP3AUDIOFORMAT=0 JUCE_USE_OGGVORBIS=0 JUCE_USE_FLAC=0)
  target_link_libraries(vg_mac_selection PRIVATE juce::juce_gui_basics juce::juce_audio_formats
    ${VOX_DESKTOP_CORE_AUDIO} ${VOX_DESKTOP_CORE_FOUNDATION} ${CMAKE_DL_LIBS})
  add_test(NAME vg_mac_selection_window COMMAND vg_mac_selection)
endif()

option(VOXGLEAM_BUILD_TIMELINE_ENTRY_MOUNT_FIXTURE "Build the synthetic no-device linked-edit entry fixture" OFF)
if(VOXGLEAM_BUILD_TIMELINE_ENTRY_MOUNT_FIXTURE)
  if(NOT BUILD_TESTING OR NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "The timeline entry fixture needs a graphical macOS or Linux test environment.")
  endif()
  juce_add_gui_app(VGTimelineEntryFixture PRODUCT_NAME "VoxGleam synthetic timeline entry fixture")
  target_sources(VGTimelineEntryFixture PRIVATE "${PROJECT_SOURCE_DIR}/tests/desktop/timeline_project_entry_mount_fixture.cpp")
  target_include_directories(VGTimelineEntryFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGTimelineEntryFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGTimelineEntryFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(VGTimelineEntryFixture PRIVATE juce::juce_gui_basics)
endif()

option(VOXGLEAM_BUILD_MAC_CAPTURE_PROJECT_MOUNT_FIXTURE "Build synthetic linked recorder project confirmation fixture" OFF)
if(VOXGLEAM_BUILD_MAC_CAPTURE_PROJECT_MOUNT_FIXTURE)
  if(NOT BUILD_TESTING OR NOT (APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux"))
    message(FATAL_ERROR "Linked recorder project confirmation uses a graphical macOS or Linux test environment.")
  endif()
  juce_add_gui_app(VGMacCaptureProjectFixture PRODUCT_NAME "VoxGleam synthetic recorder workspace confirmation")
  target_sources(VGMacCaptureProjectFixture PRIVATE "${PROJECT_SOURCE_DIR}/tests/desktop/mac_capture_project_mount_fixture.cpp")
  target_include_directories(VGMacCaptureProjectFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGMacCaptureProjectFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGMacCaptureProjectFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
    VOXGLEAM_ENABLE_MAC_PAIR_CATALOG_PUBLICATION=1 VOXGLEAM_ENABLE_MAC_PRINTED_VOCAL_CAPTURE=1
    VOXGLEAM_BUILD_MAC_CAPTURE_PROJECT_FIXTURE=1)
  target_link_libraries(VGMacCaptureProjectFixture PRIVATE juce::juce_gui_basics)
endif()
