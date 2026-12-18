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
