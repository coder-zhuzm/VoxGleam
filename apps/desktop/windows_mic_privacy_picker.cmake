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
