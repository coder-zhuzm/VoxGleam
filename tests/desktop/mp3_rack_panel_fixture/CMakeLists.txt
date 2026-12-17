cmake_minimum_required(VERSION 3.22)
# A separate developer project. The application never adds this directory.
project(VoxGleamRackPreviewProof LANGUAGES C CXX)
if(APPLE)
  enable_language(OBJCXX)
elseif(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
  message(FATAL_ERROR "Build on a Linux or Mac developer desktop, never in the shipping app")
endif()

set(DOT_TEST_JUCE_SOURCE "" CACHE PATH "Checkout of the repo's pinned JUCE version")
if(NOT EXISTS "${DOT_TEST_JUCE_SOURCE}/CMakeLists.txt")
  message(FATAL_ERROR "Set DOT_TEST_JUCE_SOURCE to a local JUCE 8.0.8 checkout")
endif()
get_filename_component(VG_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_subdirectory("${DOT_TEST_JUCE_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}/juce" EXCLUDE_FROM_ALL)
add_executable(vg_mp3_rack_panel_fixture fixture.cpp)
target_compile_features(vg_mp3_rack_panel_fixture PRIVATE cxx_std_20)
target_compile_definitions(vg_mp3_rack_panel_fixture PRIVATE VOXGLEAM_DESKTOP_SMOKE=0
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_JACK=0 JUCE_USE_FLAC=0
  JUCE_USE_OGGVORBIS=0 JUCE_USE_MP3AUDIOFORMAT=0)
target_include_directories(vg_mp3_rack_panel_fixture PRIVATE "${VG_ROOT}" "${VG_ROOT}/core/dsp/include")
target_link_libraries(vg_mp3_rack_panel_fixture PRIVATE juce::juce_gui_basics juce::juce_audio_formats)
