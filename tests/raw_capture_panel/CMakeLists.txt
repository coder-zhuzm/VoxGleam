cmake_minimum_required(VERSION 3.20)
project(VoxGleamRawCapturePanelFixture VERSION 0.1.0 LANGUAGES C CXX)

if(NOT EXISTS "${VOXGLEAM_JUCE_SOURCE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Point VOXGLEAM_JUCE_SOURCE_DIR at the pinned JUCE source")
endif()
add_subdirectory("${VOXGLEAM_JUCE_SOURCE_DIR}" juce EXCLUDE_FROM_ALL)
juce_add_gui_app(VGRawCapturePanelFixture PRODUCT_NAME "VoxGleam raw capture panel fixture")
target_sources(VGRawCapturePanelFixture PRIVATE raw_capture_panel_fixture.cpp)
target_compile_features(VGRawCapturePanelFixture PRIVATE cxx_std_20)
target_include_directories(VGRawCapturePanelFixture PRIVATE ../..)
target_compile_definitions(VGRawCapturePanelFixture PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
if(MSVC)
  target_compile_options(VGRawCapturePanelFixture PRIVATE /utf-8)
endif()

# No CoreAudio, WASAPI, devices, native permissions, or recorder in this fixture.
target_link_libraries(VGRawCapturePanelFixture PRIVATE juce::juce_gui_basics)
