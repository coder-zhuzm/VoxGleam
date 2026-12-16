# Private developer-only lab, never a desktop/installer dependency.
if(NOT BUILD_TESTING OR NOT WIN32 OR NOT CMAKE_HOST_WIN32 OR
   NOT CMAKE_SYSTEM_NAME STREQUAL "Windows" OR CMAKE_CROSSCOMPILING OR
   NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^([Aa][Mm][Dd]64|x86_64)$" OR
   NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT (CMAKE_CXX_COMPILER_ID STREQUAL "MSVC") OR
   NOT TARGET juce::juce_audio_processors)
  message(FATAL_ERROR "Private stopped VST3 lab requires native Windows x64 MSVC, BUILD_TESTING and pinned local JUCE")
endif()

find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)

# Use the actual first-party effect and effect UID. No manifest generation
# (runs a JUCE loader), install, plugin copy, editor or external plugin path.
juce_add_plugin(VoxGleamWinStoppedFixture
  PRODUCT_NAME "VoxGleam" COMPANY_NAME "VoxGleam"
  DESCRIPTION "Private Windows x64 stopped synthetic VST3 fixture"
  BUNDLE_ID local.voxgleam.winstoppedfixture
  PLUGIN_MANUFACTURER_CODE VgLm PLUGIN_CODE Vg01
  FORMATS VST3 VST3_CATEGORIES Fx VST3_AUTO_MANIFEST FALSE
  IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(VoxGleamWinStoppedFixture PRIVATE "${PROJECT_SOURCE_DIR}/plugins/vst3/processor.cpp")
target_include_directories(VoxGleamWinStoppedFixture PRIVATE "${PROJECT_SOURCE_DIR}/core/dsp/include")
target_compile_features(VoxGleamWinStoppedFixture PRIVATE cxx_std_20)
target_compile_definitions(VoxGleamWinStoppedFixture PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(VoxGleamWinStoppedFixture PRIVATE
  juce::juce_audio_processors juce::juce_recommended_config_flags)

set(win_sdk "${VOXGLEAM_JUCE_SOURCE_DIR}/modules/juce_audio_processors/format_types/VST3_SDK")
set(win_artifacts "${CMAKE_CURRENT_BINARY_DIR}/VoxGleamWinStoppedFixture_artefacts")
set(win_factory_bin "${CMAKE_CURRENT_BINARY_DIR}/factory-bin")
set(win_receipt_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
set(win_bundle_receipt "${win_receipt_dir}/own-win-vst3-bundle.hpp")
set(win_worker_receipt "${win_receipt_dir}/own-win-vst3-worker.hpp")
set(win_receipt_script "${CMAKE_CURRENT_SOURCE_DIR}/receipt.py")
if(NOT EXISTS "${win_sdk}/pluginterfaces/base/ipluginbase.h")
  message(FATAL_ERROR "The pinned JUCE VST3 SDK factory headers are required")
endif()

# The receipt program reads only the exact target paths. Never executes the
# plug-in/helper while building; bundle -> worker -> worker receipt -> host.
add_custom_command(
  OUTPUT "${win_bundle_receipt}"
  COMMAND "${Python3_EXECUTABLE}" -B "${win_receipt_script}" bundle "${win_artifacts}"
    "$<TARGET_GENEX_EVAL:VoxGleamWinStoppedFixture_VST3,$<TARGET_PROPERTY:VoxGleamWinStoppedFixture_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>"
    "$<TARGET_FILE:VoxGleamWinStoppedFixture_VST3>" "${win_bundle_receipt}"
  DEPENDS VoxGleamWinStoppedFixture_VST3 "${win_receipt_script}"
  VERBATIM)

add_executable(vg_win_own_vst3_factory factory_only.cpp "${win_bundle_receipt}")
set_target_properties(vg_win_own_vst3_factory PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${win_factory_bin}")
target_compile_features(vg_win_own_vst3_factory PRIVATE cxx_std_20)
target_compile_definitions(vg_win_own_vst3_factory PRIVATE NOMINMAX _WIN32_WINNT=0x0A00 RELEASE)
target_include_directories(vg_win_own_vst3_factory PRIVATE
  "${PROJECT_SOURCE_DIR}" "${win_sdk}" "${win_receipt_dir}")
target_link_libraries(vg_win_own_vst3_factory PRIVATE bcrypt)
add_custom_command(
  OUTPUT "${win_worker_receipt}"
  COMMAND "${Python3_EXECUTABLE}" -B "${win_receipt_script}" worker "${win_factory_bin}"
    "$<TARGET_FILE:vg_win_own_vst3_factory>" "${win_worker_receipt}"
  DEPENDS vg_win_own_vst3_factory "${win_receipt_script}"
  VERBATIM)

add_executable(vg_own_win_vst3_host_fixture
  "${PROJECT_SOURCE_DIR}/tests/desktop/own_vst3_host_fixture.cpp"
  "${win_bundle_receipt}" "${win_worker_receipt}")
target_compile_features(vg_own_win_vst3_host_fixture PRIVATE cxx_std_20)
target_compile_definitions(vg_own_win_vst3_host_fixture PRIVATE
  NOMINMAX _WIN32_WINNT=0x0A00 JUCE_PLUGINHOST_VST3=1
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
  VG_OWN_VST3_WIN_FIXTURE=1 VG_OWN_VST3_BUILD_RECEIPT="own-win-vst3-bundle.hpp")
target_include_directories(vg_own_win_vst3_host_fixture PRIVATE
  "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include" "${win_receipt_dir}" "${win_sdk}")
target_link_libraries(vg_own_win_vst3_host_fixture PRIVATE
  juce::juce_audio_processors juce::juce_cryptography Threads::Threads bcrypt)

# Native only; no build-time/automatic registration or invocation, only CTest
# in a separately opted-in tree. This does not pick or open any audio device.
add_test(NAME vg_own_win_vst3_host_stopped_graph COMMAND vg_own_win_vst3_host_fixture)
set_tests_properties(vg_own_win_vst3_host_stopped_graph PROPERTIES TIMEOUT 180)
