# Explicit local-only lab. Never link this target to the desktop.
if(NOT BUILD_TESTING OR CMAKE_CROSSCOMPILING OR
   NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR
   NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$" OR
   NOT TARGET VoxGleamPlugin_VST3 OR NOT TARGET voxgleam-vst3-scan-worker)
  message(FATAL_ERROR "Own stopped VST3 host currently requires native Linux x64, BUILD_TESTING, VOXGLEAM_BUILD_VST3 and VOXGLEAM_BUILD_VST3_SCAN_WORKER")
endif()

find_package(Threads REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(receipt_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
set(receipt "${receipt_dir}/own-vst3-receipt.hpp")
set(receipt_script "${CMAKE_CURRENT_SOURCE_DIR}/build_receipt.py")
add_custom_command(
  OUTPUT "${receipt}"
  COMMAND "${Python3_EXECUTABLE}" -B "${receipt_script}"
    "$<TARGET_GENEX_EVAL:VoxGleamPlugin_VST3,$<TARGET_PROPERTY:VoxGleamPlugin_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>"
    "$<TARGET_FILE:VoxGleamPlugin_VST3>"
    "$<TARGET_FILE:voxgleam-vst3-scan-worker>"
    "${receipt}"
  DEPENDS VoxGleamPlugin_VST3 voxgleam-vst3-scan-worker "${receipt_script}"
  VERBATIM)

add_executable(vg_own_vst3_host_fixture
  "${PROJECT_SOURCE_DIR}/tests/desktop/own_vst3_host_fixture.cpp"
  "${receipt}")
target_compile_features(vg_own_vst3_host_fixture PRIVATE cxx_std_20)
target_compile_definitions(vg_own_vst3_host_fixture PRIVATE
  JUCE_PLUGINHOST_VST3=1 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0
  VG_OWN_VST3_BUILD_RECEIPT="own-vst3-receipt.hpp")
target_include_directories(vg_own_vst3_host_fixture PRIVATE
  "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include" "${receipt_dir}"
  "${VOXGLEAM_JUCE_SOURCE_DIR}/modules/juce_audio_processors/format_types/VST3_SDK")
target_link_libraries(vg_own_vst3_host_fixture PRIVATE
  juce::juce_audio_processors juce::juce_cryptography Threads::Threads)

# Run only in a caller-provided isolated display/session. This does not start
# an X server, pick an audio device, install a plug-in, or scan directories.
add_test(NAME vg_own_vst3_host_stopped_graph COMMAND vg_own_vst3_host_fixture)
set_tests_properties(vg_own_vst3_host_stopped_graph PROPERTIES TIMEOUT 180)
