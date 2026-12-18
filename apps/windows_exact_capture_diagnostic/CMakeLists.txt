cmake_minimum_required(VERSION 3.22)
project(VoxGleamWindowsExactInputDiagnostic VERSION 0.1 LANGUAGES C CXX)
option(VOXGLEAM_BUILD_WINDOWS_EXACT_INPUT_DIAGNOSTIC "Build standalone exact Windows input diagnostic source target" OFF)
if(NOT VOXGLEAM_BUILD_WINDOWS_EXACT_INPUT_DIAGNOSTIC)
  return()
endif()
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use native Windows x64 MSVC with a Windows SDK that includes C++/WinRT.")
endif()
include(CTest)
if(NOT EXISTS "${VOXGLEAM_JUCE_SOURCE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Point VOXGLEAM_JUCE_SOURCE_DIR at the pinned JUCE checkout.")
endif()
add_subdirectory("${VOXGLEAM_JUCE_SOURCE_DIR}" juce EXCLUDE_FROM_ALL)

function(vg_capture_diagnostic_flags target)
  target_compile_features(${target} PRIVATE cxx_std_20)
  target_include_directories(${target} PRIVATE ../.. ../../core/dsp/include)
  target_compile_options(${target} PRIVATE /utf-8)
  target_compile_definitions(${target} PRIVATE NOMINMAX _WIN32_WINNT=0x0A00
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1
    VOXGLEAM_COMPILE_WINDOWS_CAPTURE_BOUND_REVIEW_FIXTURE=1
    VOXGLEAM_COMPILE_WINDOWS_LIVE_CAPTURE_WATCH_FIXTURE=1
    VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_CANDIDATE=1
    VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_LOCAL_REVIEW_FIXTURE=1
    VOXGLEAM_COMPILE_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC=1)
  target_link_libraries(${target} PRIVATE juce::juce_gui_basics)
endfunction()

# Built, but never executed by CTest. This is not part of VoxGleam desktop.
juce_add_gui_app(VGWindowsExactInputDiagnostic PRODUCT_NAME "VoxGleam Windows exact input diagnostic")
target_sources(VGWindowsExactInputDiagnostic PRIVATE native_main.cpp
  "../../core/recording/windows_capture_live_inventory_windows.cpp"
  "../../core/recording/windows_mic_consent_candidate.cpp"
  "../../core/recording/windows_capture_exact_diagnostic.cpp"
  "../../apps/desktop/win_mic_consent_host.cpp")
vg_capture_diagnostic_flags(VGWindowsExactInputDiagnostic)
target_compile_definitions(VGWindowsExactInputDiagnostic PRIVATE VOXGLEAM_WIN_MIC_CONSENT_HOST=1)
target_link_libraries(VGWindowsExactInputDiagnostic PRIVATE windowsapp runtimeobject advapi32 ole32 mmdevapi)

if(BUILD_TESTING)
  # No SDK diagnostic port/activation implementation linked into CTest.
  juce_add_console_app(VGWindowsExactInputViewFixture PRODUCT_NAME "VoxGleam exact input diagnostic view fixture")
  target_sources(VGWindowsExactInputViewFixture PRIVATE view_fixture.cpp)
  vg_capture_diagnostic_flags(VGWindowsExactInputViewFixture)
  add_test(NAME vg_windows_exact_input_view COMMAND VGWindowsExactInputViewFixture)
  set_tests_properties(vg_windows_exact_input_view PROPERTIES TIMEOUT 40)
endif()
