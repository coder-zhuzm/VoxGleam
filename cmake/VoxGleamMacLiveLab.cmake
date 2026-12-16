# Local, explicit Apple Silicon audio lab. No devices or TCC queries at
# configure/build time; this module only authorizes a distinct build profile.
# Verified backend receipt: 1032b799ad1a46d71477b03d928a26f7ce10eeb1
# https://github.com/coder-zhuzm/VoxGleam/actions/runs/49784468059/job/153375828186
# Apple SDK compile and link only. No device, clock/latency or TCC validation.
include_guard(GLOBAL)
option(VOXGLEAM_BUILD_MAC_LIVE_LAB "Build the local-only Apple Silicon audio lab" OFF)

function(_vg_mac_lab_expect path expected)
  set(_path "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../${path}")
  if(NOT EXISTS "${_path}")
    message(FATAL_ERROR "Mac Audio Lab is missing an SDK-reviewed source: ${path}")
  endif()
  file(SHA256 "${_path}" _actual)
  if(NOT "${_actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "Mac Audio Lab: ${path} no longer matches the SDK-linked 1032b799 baseline. Keep live OFF until revalidated.")
  endif()
endfunction()

function(voxgleam_mac_lab_check)
  if(NOT VOXGLEAM_BUILD_MAC_LIVE_LAB)
    return()
  endif()
  if(NOT APPLE OR NOT CMAKE_HOST_APPLE OR NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR
     NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$" OR
     NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    message(FATAL_ERROR "Mac Audio Lab requires a native Apple Silicon Mac and explicit CMAKE_OSX_ARCHITECTURES=arm64; no Intel, cross-build or universal lab.")
  endif()
  if(NOT CMAKE_OSX_DEPLOYMENT_TARGET VERSION_GREATER_EQUAL "27.0" OR
     CMAKE_OSX_DEPLOYMENT_TARGET VERSION_GREATER_EQUAL "28.0")
    message(FATAL_ERROR "Mac Audio Lab requires -DCMAKE_OSX_DEPLOYMENT_TARGET=27.0 and -DCMAKE_OSX_SYSROOT=macosx.")
  endif()
  if(NOT VOXGLEAM_ENABLE_MAC_DEVICE_WORKSPACE OR NOT VOXGLEAM_VALIDATE_NATIVE_COREAUDIO OR
     NOT VOXGLEAM_BUILD_DESKTOP OR NOT CMAKE_OBJCXX_COMPILER_LOADED OR
     NOT TARGET voxgleam_macos_coreaudio)
    message(FATAL_ERROR "Mac Audio Lab requires the desktop, its device workspace and the verified native CoreAudio SDK library.")
  endif()
  if((DEFINED ENV{CI} AND NOT "$ENV{CI}" STREQUAL "") OR BUILD_TESTING OR
     VOXGLEAM_ENABLE_DESKTOP_SMOKE OR VOXGLEAM_BUILD_RACK_PROBE OR VOXGLEAM_BUILD_VST3 OR
     VOXGLEAM_BUILD_SUGGESTION_FIXTURE OR VOXGLEAM_BUILD_SCENE_RACK_FIXTURE OR
     VOXGLEAM_BUILD_TAKE_PANEL_FIXTURE OR VOXGLEAM_BUILD_VST3_SCAN_WORKER)
    message(FATAL_ERROR "Mac Audio Lab is local-only; use a fresh build directory, with tests, smoke, probes, fixtures and plugins OFF. Do not build in CI.")
  endif()
  execute_process(COMMAND /usr/bin/xcrun --sdk macosx --show-sdk-version
    RESULT_VARIABLE _sdk_check OUTPUT_VARIABLE _sdk_ver OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET)
  if(NOT _sdk_check STREQUAL "0" OR NOT _sdk_ver MATCHES "^27([.]|$)")
    message(FATAL_ERROR "Mac Audio Lab requires an active macOS 27 SDK; no device or permission checks were run.")
  endif()
  if(NOT CMAKE_OSX_SYSROOT STREQUAL "macosx")
    execute_process(COMMAND /usr/bin/xcrun --sdk macosx --show-sdk-path
      RESULT_VARIABLE _path_result OUTPUT_VARIABLE _sdk_path OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(NOT _path_result STREQUAL "0" OR NOT IS_DIRECTORY "${_sdk_path}" OR NOT IS_DIRECTORY "${CMAKE_OSX_SYSROOT}")
      message(FATAL_ERROR "Mac Audio Lab requires the active macosx SDK. Set CMAKE_OSX_SYSROOT=macosx.")
    endif()
    file(REAL_PATH "${_sdk_path}" _active_sdk)
    file(REAL_PATH "${CMAKE_OSX_SYSROOT}" _effective_sdk)
    if(NOT "${_active_sdk}" STREQUAL "${_effective_sdk}")
      message(FATAL_ERROR "Mac Audio Lab must use the active macOS 27 SDK, not a different sysroot.")
    endif()
  endif()
    _vg_mac_lab_expect("core/rack/coreaudio_native.mm" "b5a49aea63f81f00d65cb2f0bbbe0e057c7b374046cbce214a256557a1ad244c")
    _vg_mac_lab_expect("core/rack/coreaudio_native.hpp" "21e6e88124b8bf3e45740d89cfc9d8d415721840377cbe626662bf63d4e91458")
    _vg_mac_lab_expect("core/rack/coreaudio_duplex.hpp" "e1dabceb8efc8c989eeab3ec0e7489c4fd1d0833b2e8b3da09ef0b090a4cacd3")
    _vg_mac_lab_expect("core/rack/coreaudio_hal_block.hpp" "3a084db62c9eebd2d5c79808e533d5a9a740ad196bb8758843bac781bcd41440")
    _vg_mac_lab_expect("core/rack/stream_session.hpp" "693d5427ef8b91447a430f4b7ba28498b97cba2e1eef02272f681e993b39dd40")
    _vg_mac_lab_expect("core/rack/endpoint_inventory_macos.cpp" "f691093750ffc7987e017704cd0727e78775c3e19bc71f155aab7ec9acc3ed5a")
    _vg_mac_lab_expect("core/rack/coreaudio_catalog.hpp" "8dc40a5a9df1737893fe790a2b1a5fb560d579c445d4d1bb450d3c37d0281dbc")
    _vg_mac_lab_expect("core/rack/route.hpp" "6776ed8f4877688869de7ba23aa08987c41fe2fd23f5f59f497b360d02e4143d")
    _vg_mac_lab_expect("core/rack/callback.hpp" "266ef4e0302b6573572b05df2cd49425247f2351b61e158bb8bdae3aeb874230")
    _vg_mac_lab_expect("core/rack/device_block.hpp" "8f1b4dfc15b0b714805e27012eda3a955b9d07048109da0d75632003d88d3c90")
    _vg_mac_lab_expect("core/rack/stream_plan.hpp" "3c128eaea241e719634f56805c2686c601b90f6d421161cfcac3ea1f076660e7")
    _vg_mac_lab_expect("core/rack/engine.hpp" "18af0722c884147896d8397b3fefd4c4cf6f7498f8c0f45bc4e5755f5a0636ad")
endfunction()

function(voxgleam_mac_lab_app_args out)
  if(NOT VOXGLEAM_BUILD_MAC_LIVE_LAB)
    set(${out} PRODUCT_NAME "VoxGleam" BUNDLE_ID "app.voxgleam.desktop" PARENT_SCOPE)
    return()
  endif()
  # JUCE only writes usage metadata, not a runtime permission request.
  set(${out} PRODUCT_NAME "VoxGleam Audio Lab" BUNDLE_ID "app.voxgleam.desktop.audio-lab"
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "Only for manually connecting a selected microphone to live headphone monitoring in the local audio lab."
    PARENT_SCOPE)
endfunction()

function(voxgleam_mac_lab_bind target)
  if(NOT VOXGLEAM_BUILD_MAC_LIVE_LAB)
    return()
  endif()
  get_target_property(_library_sources voxgleam_macos_coreaudio SOURCES)
  list(FILTER _library_sources INCLUDE REGEX "(^|/)endpoint_inventory_macos[.]cpp$")
  list(LENGTH _library_sources _inventory_definitions)
  get_target_property(_app_sources ${target} SOURCES)
  list(FILTER _app_sources INCLUDE REGEX "(^|/)endpoint_inventory_macos[.]cpp$")
  if(NOT _inventory_definitions EQUAL 1 OR NOT "${_app_sources}" STREQUAL "")
    message(FATAL_ERROR "Mac Audio Lab requires exactly one owner for endpoint inventory: voxgleam_macos_coreaudio. Remove the app's direct source.")
  endif()
  get_target_property(_bundle ${target} JUCE_BUNDLE_ID)
  get_target_property(_mic_usage ${target} JUCE_MICROPHONE_PERMISSION_ENABLED)
  if(NOT _bundle STREQUAL "app.voxgleam.desktop.audio-lab" OR NOT _mic_usage)
    message(FATAL_ERROR "Mac Audio Lab cannot use the production bundle or omit its microphone purpose declaration.")
  endif()
  target_link_libraries(${target} PRIVATE voxgleam_macos_coreaudio)
  target_compile_definitions(${target} PRIVATE VOXGLEAM_ENABLE_MAC_LIVE_RACK=1 VOXGLEAM_MAC_COREAUDIO_SDK_GATE=1)
endfunction()
