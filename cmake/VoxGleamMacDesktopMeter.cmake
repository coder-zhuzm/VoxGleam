# Optional local release build only. No downloads, installing or copying here.
option(VOXGLEAM_MAC_BUNDLED_METER "Link the macOS desktop to an explicitly provided libebur128 build" OFF)
if(VOXGLEAM_MAC_BUNDLED_METER)
  if(NOT APPLE OR NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin"
     OR NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    message(FATAL_ERROR "Mac bundled meter requires CMAKE_OSX_ARCHITECTURES=arm64")
  endif()
  if(NOT CMAKE_GENERATOR STREQUAL "Ninja")
    message(FATAL_ERROR "Mac bundled meter requires a local Ninja build without Xcode signing phases")
  endif()
  if(VOXGLEAM_ENABLE_DESKTOP_SMOKE)
    message(FATAL_ERROR "Mac bundled meter target cannot include the test-only desktop smoke entry")
  endif()

  set(VOXGLEAM_MAC_METER_DYLIB "" CACHE FILEPATH "Explicit precompiled libebur128 dylib (regular file)")
  set(VOXGLEAM_MAC_METER_SHA256 "" CACHE STRING "Trusted SHA-256 of the explicit dylib artifact")
  set(VOXGLEAM_MAC_METER_COMMIT "" CACHE STRING "Pinned libebur128 source revision used for the dylib")
  set(VOXGLEAM_MAC_METER_SOURCE "" CACHE PATH "Matching clean, local libebur128 checkout for ebur128.h")
  if(NOT IS_ABSOLUTE "${VOXGLEAM_MAC_METER_DYLIB}" OR NOT IS_ABSOLUTE "${VOXGLEAM_MAC_METER_SOURCE}"
     OR NOT EXISTS "${VOXGLEAM_MAC_METER_SOURCE}/ebur128/ebur128.h")
    message(FATAL_ERROR "Set explicit absolute dylib and libebur128 checkout paths")
  endif()

  find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
  find_package(Git REQUIRED)
  execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${VOXGLEAM_MAC_METER_SOURCE}" rev-parse HEAD
    RESULT_VARIABLE meter_head_result OUTPUT_VARIABLE meter_head OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  execute_process(COMMAND "${GIT_EXECUTABLE}" --no-optional-locks -C "${VOXGLEAM_MAC_METER_SOURCE}"
      status --porcelain --untracked-files=all
    RESULT_VARIABLE meter_status_result OUTPUT_VARIABLE meter_changes OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(NOT meter_head_result STREQUAL "0" OR NOT meter_status_result STREQUAL "0"
     OR NOT meter_head STREQUAL VOXGLEAM_MAC_METER_COMMIT OR NOT meter_changes STREQUAL "")
    message(FATAL_ERROR "libebur128 header checkout must be clean and match the requested commit")
  endif()

  set(meter_check "${Python3_EXECUTABLE}"
    "${PROJECT_SOURCE_DIR}/scripts/release/stage_macos.py" check-meter
    --meter "${VOXGLEAM_MAC_METER_DYLIB}" --meter-sha256 "${VOXGLEAM_MAC_METER_SHA256}"
    --meter-commit "${VOXGLEAM_MAC_METER_COMMIT}")
  execute_process(COMMAND ${meter_check} RESULT_VARIABLE meter_result OUTPUT_QUIET ERROR_VARIABLE meter_error)
  if(NOT meter_result STREQUAL "0")
    message(FATAL_ERROR "Mac bundled meter rejected. ${meter_error}")
  endif()
  add_custom_target(voxgleam-macos-meter-check COMMAND ${meter_check} VERBATIM)
  add_dependencies(VoxGleamDesktop voxgleam-macos-meter-check)

  target_compile_definitions(VoxGleamDesktop PRIVATE VOXGLEAM_LINK_BUNDLED_EBUR128=1)
  target_include_directories(VoxGleamDesktop PRIVATE "${VOXGLEAM_MAC_METER_SOURCE}/ebur128")
  target_link_libraries(VoxGleamDesktop PRIVATE "${VOXGLEAM_MAC_METER_DYLIB}")
  set_target_properties(VoxGleamDesktop PROPERTIES SKIP_BUILD_RPATH TRUE INSTALL_RPATH "")
endif()
