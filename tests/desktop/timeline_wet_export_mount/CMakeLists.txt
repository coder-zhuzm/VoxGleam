# Standalone synthetic-only GUI fixture; never part of product builds.
cmake_minimum_required(VERSION 3.22)
project(VoxGleamWetMountFixture VERSION 1.0.0 LANGUAGES C CXX)
set(VOXGLEAM_JUCE_SOURCE_DIR "" CACHE PATH "Repository-pinned JUCE checkout")
if(NOT EXISTS "${VOXGLEAM_JUCE_SOURCE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Set VOXGLEAM_JUCE_SOURCE_DIR to the pinned JUCE checkout")
endif()
add_subdirectory("${VOXGLEAM_JUCE_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)
juce_add_gui_app(VGTimelineWetMountFixture
  PRODUCT_NAME "VoxGleam Synthetic Wet Export"
  BUNDLE_ID "app.voxgleam.synthetic-timeline-wet-export"
  MICROPHONE_PERMISSION_ENABLED FALSE)
set(repo "${CMAKE_CURRENT_LIST_DIR}/../../..")
target_sources(VGTimelineWetMountFixture PRIVATE ../timeline_wet_export_mount_fixture.cpp)
target_compile_features(VGTimelineWetMountFixture PRIVATE cxx_std_20)
target_include_directories(VGTimelineWetMountFixture PRIVATE "${repo}" "${repo}/core/dsp/include")
target_compile_definitions(VGTimelineWetMountFixture PRIVATE
  VOXGLEAM_BUILD_TIMELINE_WET_MOUNT_FIXTURE=1 VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS=1
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(VGTimelineWetMountFixture PRIVATE juce::juce_gui_basics)
