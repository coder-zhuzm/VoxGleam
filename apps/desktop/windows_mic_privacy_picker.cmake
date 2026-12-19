# Optional, private, same-process Windows system-status check. Include once
# after the direction-picker option/target configuration. Default builds
# neither mount the reader nor link the WinRT diagnostic translation unit.
option(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER "Show the Windows system microphone status in the device picker" OFF)
option(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC "Link the read-only Windows AppCapability diagnostic" OFF)
if(VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER OR VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC)
  if(NOT VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER OR NOT VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC)
    message(FATAL_ERROR "The private Windows microphone status check requires both explicit opt-ins.")
  endif()
  if(NOT WIN32 OR NOT CMAKE_HOST_WIN32 OR NOT MSVC OR NOT TARGET VoxGleamDesktop OR
     NOT VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER OR VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE)
    message(FATAL_ERROR "The private system-status check requires the native MSVC Windows VoxGleam desktop with the inventory-only direction picker.")
  endif()
  target_compile_definitions(VoxGleamDesktop PRIVATE
    VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER=1
    VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_DIAGNOSTIC=1
    VOXGLEAM_REQUIRE_MIC_PRIVACY_DIAGNOSTIC_SDK=1)
  target_sources(VoxGleamDesktop PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../core/recording/windows_mic_privacy_diagnostic.cpp")
  target_link_libraries(VoxGleamDesktop PRIVATE runtimeobject)
endif()

# Optional Windows-only UI, only exposes exact capture DeviceInterface
# rows. No recording transport, activation or Windows permission provider.
option(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW
    "Show a read-only Windows capture-interface preview beside the direction picker" OFF)
if(VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW)
  if(NOT WIN32 OR NOT CMAKE_HOST_WIN32 OR NOT MSVC OR NOT TARGET VoxGleamDesktop OR
     NOT VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER OR VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE)
    message(FATAL_ERROR "The Windows capture preview requires the native MSVC desktop and inventory-only direction picker.")
  endif()
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW=1)
  target_sources(VoxGleamDesktop PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../../core/recording/windows_capture_selector.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../core/recording/windows_input_refresh_executor.cpp")
  target_link_libraries(VoxGleamDesktop PRIVATE runtimeobject)
endif()

option(VOXGLEAM_BUILD_WINDOWS_CAPTURE_PREVIEW_FIXTURE "Build synthetic Windows capture preview UI test" OFF)
if(VOXGLEAM_BUILD_WINDOWS_CAPTURE_PREVIEW_FIXTURE)
  if(NOT BUILD_TESTING)
    message(FATAL_ERROR "Enable BUILD_TESTING for the synthetic capture preview UI fixture.")
  endif()
  add_executable(VGWindowsCapturePreviewFixture)
  target_sources(VGWindowsCapturePreviewFixture PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/../../tests/desktop/windows_capture_preview_fixture.cpp")
  target_include_directories(VGWindowsCapturePreviewFixture PRIVATE
    "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGWindowsCapturePreviewFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGWindowsCapturePreviewFixture PRIVATE
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
  if(WIN32)
    target_sources(VGWindowsCapturePreviewFixture PRIVATE
      "${CMAKE_CURRENT_LIST_DIR}/../../core/recording/windows_input_refresh_executor.cpp")
    target_compile_definitions(VGWindowsCapturePreviewFixture PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
  endif()
  if(MSVC)
    target_compile_options(VGWindowsCapturePreviewFixture PRIVATE /utf-8)
  endif()
  target_link_libraries(VGWindowsCapturePreviewFixture PRIVATE juce::juce_gui_basics)
endif()

# A private *target-identity* trial in the same VoxGleamDesktop executable.
# Combining preview and app permission requires a separate explicit opt-in.
option(VOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW "Scope app permission check to a selected WinRT capture row (private)" OFF)
option(VOXGLEAM_ENABLE_WINDOWS_MIC_CONSENT_HOST "Present an explicit foreground app permission check (never opens audio)" OFF)
if(VOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW AND (NOT VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW OR NOT VOXGLEAM_ENABLE_WINDOWS_MIC_CONSENT_HOST))
  message(FATAL_ERROR "Exact capture-row consent requires both the native preview and explicit permission host.")
endif()
if(VOXGLEAM_ENABLE_WINDOWS_MIC_CONSENT_HOST)
  if(NOT WIN32 OR NOT CMAKE_HOST_WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8
      OR NOT TARGET VoxGleamDesktop OR NOT VOXGLEAM_ENABLE_DIRECTION_DEVICE_PICKER
      OR VOXGLEAM_ENABLE_WINDOWS_DEVICE_WORKSPACE OR (VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW AND NOT VOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW)
      OR VOXGLEAM_ENABLE_WINDOWS_MIC_PRIVACY_PRESENTER OR VOXGLEAM_ENABLE_DESKTOP_SMOKE)
    message(FATAL_ERROR "Use a separate native Windows x64 MSVC direction-picker developer build; disable other device presenters and smoke.")
  endif()
  if(VOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW)
    target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_WIN_EXACT_CONSENT_ROW=1)
  endif()
  target_sources(VoxGleamDesktop PRIVATE "${CMAKE_CURRENT_LIST_DIR}/win_mic_consent_host.cpp"
    "${CMAKE_CURRENT_LIST_DIR}/../../core/recording/windows_mic_consent_candidate.cpp")
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_WIN_MIC_CONSENT_HOST=1 VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_CANDIDATE=1)
  target_link_libraries(VoxGleamDesktop PRIVATE windowsapp runtimeobject advapi32 ole32)
endif()
option(VOXGLEAM_ENABLE_WINDOWS_DESTINATION_READ_REVIEW
    "Display-only local NTFS destination review in the exact-row private build" OFF)
if(VOXGLEAM_ENABLE_WINDOWS_DESTINATION_READ_REVIEW)
  if(NOT VOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW OR NOT VOXGLEAM_ENABLE_WINDOWS_MIC_CONSENT_HOST
     OR NOT VOXGLEAM_ENABLE_WINDOWS_CAPTURE_INTERFACE_PREVIEW OR NOT TARGET VoxGleamDesktop)
    message(FATAL_ERROR "The Windows destination review requires the existing exact-row private target and never adds capture.")
  endif()
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_WIN_DESTINATION_READ_REVIEW=1)
endif()
# Dedicated read-only paired preview in the exact-row private Workbench.
# It does not compile the Windows capture or paired writer into the desktop.
option(VOXGLEAM_ENABLE_WINDOWS_PAIRED_RECEIPT_PREVIEW
    "Mount the read-only paired recording review/receipt pane in the exact-row private Workbench" OFF)
if(VOXGLEAM_ENABLE_WINDOWS_PAIRED_RECEIPT_PREVIEW)
  if(NOT VOXGLEAM_ENABLE_WINDOWS_DESTINATION_READ_REVIEW OR NOT TARGET VoxGleamDesktop)
    message(FATAL_ERROR "The paired receipt preview requires the private exact-row destination review profile.")
  endif()
  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW=1)
endif()
option(VOXGLEAM_BUILD_WINDOWS_CONSENT_HOST_FIXTURE "Run device-page permission UI using fake inputs only" OFF)
if(VOXGLEAM_BUILD_WINDOWS_CONSENT_HOST_FIXTURE)
  if(NOT BUILD_TESTING)
    message(FATAL_ERROR "Consent harness fixture requires BUILD_TESTING.")
  endif()
  add_executable(VGConsentHostFixture "${PROJECT_SOURCE_DIR}/tests/desktop/windows_consent_host_fixture.cpp")
  target_include_directories(VGConsentHostFixture PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
  target_compile_features(VGConsentHostFixture PRIVATE cxx_std_20)
  target_compile_definitions(VGConsentHostFixture PRIVATE VOXGLEAM_WIN_MIC_CONSENT_FIXTURE=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
  if(VOXGLEAM_ENABLE_WINDOWS_EXACT_CONSENT_ROW)
    target_compile_definitions(VGConsentHostFixture PRIVATE VOXGLEAM_WIN_EXACT_CONSENT_ROW=1 NOMINMAX _WIN32_WINNT=0x0A00)
    target_sources(VGConsentHostFixture PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../../core/recording/windows_input_refresh_executor.cpp")
  endif()
  if(MSVC)
    target_compile_options(VGConsentHostFixture PRIVATE /utf-8)
  endif()
  target_link_libraries(VGConsentHostFixture PRIVATE juce::juce_gui_basics)
  if(VOXGLEAM_ENABLE_WINDOWS_DESTINATION_READ_REVIEW)
    target_compile_definitions(VGConsentHostFixture PRIVATE VOXGLEAM_WIN_DESTINATION_READ_REVIEW=1)
    target_link_libraries(VGConsentHostFixture PRIVATE advapi32)
    if(VOXGLEAM_ENABLE_WINDOWS_PAIRED_RECEIPT_PREVIEW)
      target_compile_definitions(VGConsentHostFixture PRIVATE VOXGLEAM_WIN_PAIRED_RECEIPT_PREVIEW=1)
    endif()
    add_test(NAME vg_windows_destination_read_review COMMAND VGConsentHostFixture)
    set_tests_properties(vg_windows_destination_read_review PROPERTIES TIMEOUT 45)
  endif()
endif()
