# Deliberately separate from the shipping/rack plugin target and Windows scan.
if(NOT APPLE OR NOT CMAKE_HOST_APPLE OR NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin" OR
   CMAKE_CROSSCOMPILING OR NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$" OR
   NOT CMAKE_OSX_ARCHITECTURES STREQUAL "arm64" OR NOT CMAKE_OBJCXX_COMPILER_LOADED)
  message(FATAL_ERROR "Mac metadata fixtures require a native Apple Silicon Mac and explicit CMAKE_OSX_ARCHITECTURES=arm64.")
endif()
if(VOXGLEAM_BUILD_MAC_LIVE_LAB)
  message(FATAL_ERROR "Use a separate build directory; Mac metadata fixtures must not be built in the live-audio lab profile.")
endif()
if(NOT TARGET juce::juce_audio_processors)
  message(FATAL_ERROR "Use the repository's pinned JUCE checkout; no dependency is fetched automatically.")
endif()

juce_add_plugin(VoxGleamMacFixture
  PRODUCT_NAME "VoxGleam Mac Fixture" COMPANY_NAME "VoxGleam"
  DESCRIPTION "First-party local metadata fixture, not the VoxGleam release plugin."
  BUNDLE_ID local.voxgleam.macfixture PLUGIN_MANUFACTURER_CODE VgLm PLUGIN_CODE VgMf
  FORMATS VST3 AU
  VST3_CATEGORIES Fx VST3_AUTO_MANIFEST FALSE
  AU_MAIN_TYPE kAudioUnitType_Effect AU_EXPORT_PREFIX VoxGleamMacFixtureAU
  SUPPRESS_AU_PLIST_RESOURCE_USAGE TRUE
  IS_SYNTH FALSE NEEDS_MIDI_INPUT FALSE NEEDS_MIDI_OUTPUT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE COPY_PLUGIN_AFTER_BUILD FALSE)
target_sources(VoxGleamMacFixture PRIVATE processor.cpp)
target_compile_features(VoxGleamMacFixture PRIVATE cxx_std_20)
target_compile_definitions(VoxGleamMacFixture PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(VoxGleamMacFixture PRIVATE
  juce::juce_audio_processors juce::juce_recommended_config_flags)

# Explicit opt-in target: reads exact output bundles as data, never loads or
# registers them. No ALL/POST_BUILD/CTest hooks or installed-plugin enumeration.
find_package(Python3 3.9 QUIET COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
  add_custom_target(vg_mac_fixture_metadata
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/inspect_bundles.py"
      --artefacts "${CMAKE_CURRENT_BINARY_DIR}/VoxGleamMacFixture_artefacts"
      --vst3 "$<TARGET_BUNDLE_DIR:VoxGleamMacFixture_VST3>"
      --au "$<TARGET_BUNDLE_DIR:VoxGleamMacFixture_AU>"
    DEPENDS VoxGleamMacFixture_VST3 VoxGleamMacFixture_AU
    VERBATIM)
else()
  message(STATUS "Python 3.9+ unavailable: fixture builds are still available; metadata target omitted.")
endif()
