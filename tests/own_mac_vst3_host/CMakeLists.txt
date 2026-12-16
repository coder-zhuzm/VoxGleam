# Developer-only stopped VST3 host. No installed format manager.
if(NOT BUILD_TESTING OR NOT APPLE OR NOT CMAKE_HOST_APPLE OR
   NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR CMAKE_CROSSCOMPILING OR
   NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$" OR
   NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR NOT CMAKE_OBJCXX_COMPILER_LOADED OR
   VOXGLEAM_BUILD_MAC_LIVE_LAB OR NOT TARGET juce::juce_audio_processors)
  message(FATAL_ERROR "Stopped own VST3 lab requires native Apple Silicon, CMAKE_OSX_ARCHITECTURES=arm64, BUILD_TESTING, pinned JUCE and the live lab OFF")
endif()

find_package(Threads REQUIRED)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
find_library(vg_mac_lab_cocoa Cocoa REQUIRED)
find_library(vg_mac_lab_cf CoreFoundation REQUIRED)

# Recompile the exact current first-party effect source. A distinct private
# bundle ID avoids pretending to install/update the shipping plug-in. Use
# the current effect class ID for the already existing stopped regression.
# No helper-generated manifest: do not execute the effect at build time.
juce_add_plugin(VoxGleamMacStoppedFixture
  PRODUCT_NAME "VoxGleam" COMPANY_NAME "VoxGleam"
  DESCRIPTION "Private Apple Silicon stopped synthetic VST3 fixture"
  BUNDLE_ID local.voxgleam.stoppedfixture
  PLUGIN_MANUFACTURER_CODE VgLm PLUGIN_CODE Vg01
  FORMATS VST3 VST3_CATEGORIES Fx VST3_AUTO_MANIFEST FALSE
  IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(VoxGleamMacStoppedFixture PRIVATE "${PROJECT_SOURCE_DIR}/plugins/vst3/processor.cpp")
target_include_directories(VoxGleamMacStoppedFixture PRIVATE "${PROJECT_SOURCE_DIR}/core/dsp/include")
target_compile_features(VoxGleamMacStoppedFixture PRIVATE cxx_std_20)
target_compile_definitions(VoxGleamMacStoppedFixture PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(VoxGleamMacStoppedFixture PRIVATE
  juce::juce_audio_processors juce::juce_recommended_config_flags)

set(vg_mac_sdk "${VOXGLEAM_JUCE_SOURCE_DIR}/modules/juce_audio_processors/format_types/VST3_SDK")
set(vg_mac_artifacts "${CMAKE_CURRENT_BINARY_DIR}/VoxGleamMacStoppedFixture_artefacts")
set(vg_mac_factory_bin "${CMAKE_CURRENT_BINARY_DIR}/factory-bin")
set(vg_mac_receipt_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
set(vg_mac_bundle_receipt "${vg_mac_receipt_dir}/own-mac-vst3-bundle.hpp")
set(vg_mac_worker_receipt "${vg_mac_receipt_dir}/own-mac-vst3-worker.hpp")
set(vg_mac_receipt_script "${CMAKE_CURRENT_SOURCE_DIR}/receipt.py")
if(NOT EXISTS "${vg_mac_sdk}/public.sdk/source/vst/hosting/module_mac.mm")
  message(FATAL_ERROR "The pinned VST3 SDK macOS hosting sources are required")
endif()

# Two acyclic receipts: bundle -> fixed helper build -> helper hash -> host.
# Both receipts derive from target paths only; no override/cache pathname.
add_custom_command(
  OUTPUT "${vg_mac_bundle_receipt}"
  COMMAND "${Python3_EXECUTABLE}" -B "${vg_mac_receipt_script}" bundle
    "${vg_mac_artifacts}" "$<TARGET_BUNDLE_DIR:VoxGleamMacStoppedFixture_VST3>"
    "$<TARGET_FILE:VoxGleamMacStoppedFixture_VST3>" "${vg_mac_bundle_receipt}"
  DEPENDS VoxGleamMacStoppedFixture_VST3 "${vg_mac_receipt_script}"
  VERBATIM)

add_executable(vg_mac_own_vst3_factory
  factory_only.mm "${vg_mac_bundle_receipt}"
  "${vg_mac_sdk}/public.sdk/source/vst/hosting/module.cpp"
  "${vg_mac_sdk}/public.sdk/source/vst/hosting/module_mac.mm"
  "${vg_mac_sdk}/public.sdk/source/vst/utility/stringconvert.cpp"
  "${vg_mac_sdk}/public.sdk/source/common/commonstringconvert.cpp"
  "${vg_mac_sdk}/pluginterfaces/base/funknown.cpp"
  "${vg_mac_sdk}/pluginterfaces/base/coreiids.cpp")
set_target_properties(vg_mac_own_vst3_factory PROPERTIES
  OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED TRUE
  RUNTIME_OUTPUT_DIRECTORY "${vg_mac_factory_bin}")
target_compile_features(vg_mac_own_vst3_factory PRIVATE cxx_std_20)
# SDK helper requires ARC; JUCE's own .mm uses manual retain/release.
set_source_files_properties(factory_only.mm
  "${vg_mac_sdk}/public.sdk/source/vst/hosting/module_mac.mm"
  PROPERTIES COMPILE_OPTIONS "-fobjc-arc")
target_compile_definitions(vg_mac_own_vst3_factory PRIVATE RELEASE)
target_include_directories(vg_mac_own_vst3_factory PRIVATE
  "${PROJECT_SOURCE_DIR}" "${vg_mac_sdk}" "${vg_mac_receipt_dir}")
target_link_libraries(vg_mac_own_vst3_factory PRIVATE
  juce::juce_cryptography "${vg_mac_lab_cocoa}" "${vg_mac_lab_cf}")

add_custom_command(
  OUTPUT "${vg_mac_worker_receipt}"
  COMMAND "${Python3_EXECUTABLE}" -B "${vg_mac_receipt_script}" worker
    "${vg_mac_factory_bin}" "$<TARGET_FILE:vg_mac_own_vst3_factory>" "${vg_mac_worker_receipt}"
  DEPENDS vg_mac_own_vst3_factory "${vg_mac_receipt_script}"
  VERBATIM)

add_executable(vg_own_mac_vst3_host_fixture
  "${PROJECT_SOURCE_DIR}/tests/desktop/own_vst3_host_fixture.cpp"
  "${vg_mac_bundle_receipt}" "${vg_mac_worker_receipt}")
target_compile_features(vg_own_mac_vst3_host_fixture PRIVATE cxx_std_20)
target_compile_definitions(vg_own_mac_vst3_host_fixture PRIVATE
  JUCE_PLUGINHOST_VST3=1 JUCE_PLUGINHOST_AU=0
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
  VG_OWN_VST3_MAC_FIXTURE=1 VG_OWN_VST3_BUILD_RECEIPT="own-mac-vst3-bundle.hpp")
target_include_directories(vg_own_mac_vst3_host_fixture PRIVATE
  "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include"
  "${vg_mac_receipt_dir}" "${vg_mac_sdk}")
target_link_libraries(vg_own_mac_vst3_host_fixture PRIVATE
  juce::juce_audio_processors juce::juce_cryptography Threads::Threads)

# Explicit flag only; the executable starts no stream, editor or device.
add_test(NAME vg_own_mac_vst3_host_stopped_graph COMMAND vg_own_mac_vst3_host_fixture)
set_tests_properties(vg_own_mac_vst3_host_stopped_graph PROPERTIES TIMEOUT 180)
