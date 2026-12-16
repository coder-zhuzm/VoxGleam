set(vg_generate_manifest TRUE)
if(CMAKE_CROSSCOMPILING)
  set(vg_generate_manifest FALSE)
endif()
juce_add_plugin(VoxGleamPlugin PRODUCT_NAME "VoxGleam" COMPANY_NAME "VoxGleam"
    BUNDLE_ID local.voxgleam.smoke PLUGIN_MANUFACTURER_CODE VgLm PLUGIN_CODE Vg01
    FORMATS VST3 VST3_CATEGORIES Fx
    VST3_AUTO_MANIFEST ${vg_generate_manifest}
    IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE COPY_PLUGIN_AFTER_BUILD FALSE)
  target_sources(VoxGleamPlugin PRIVATE processor.cpp)
  target_include_directories(VoxGleamPlugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../core/dsp/include")
  target_compile_features(VoxGleamPlugin PRIVATE cxx_std_20)
  target_compile_definitions(VoxGleamPlugin PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
  target_link_libraries(VoxGleamPlugin PRIVATE juce::juce_audio_processors juce::juce_recommended_config_flags)

if(BUILD_TESTING)
  set(vg_tests "${CMAKE_CURRENT_SOURCE_DIR}/../../tests/plugin")
  add_executable(vg_plugin_controls "${vg_tests}/controls.cpp")
  target_compile_features(vg_plugin_controls PRIVATE cxx_std_20)
  target_include_directories(vg_plugin_controls PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/../../core/dsp/include"
    "${VOXGLEAM_JUCE_SOURCE_DIR}/modules")
  target_compile_definitions(vg_plugin_controls PRIVATE "$<TARGET_PROPERTY:VoxGleamPlugin,COMPILE_DEFINITIONS>")
  target_link_libraries(vg_plugin_controls PRIVATE VoxGleamPlugin)
  add_test(NAME vg_plugin_controls COMMAND vg_plugin_controls "${vg_tests}/preset-clear.json")
endif()
