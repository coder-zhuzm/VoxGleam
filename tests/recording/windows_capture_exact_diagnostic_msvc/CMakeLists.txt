cmake_minimum_required(VERSION 3.22)
project(VoxGleamWindowsCaptureExactDiagnostic LANGUAGES CXX)
option(VOXGLEAM_BUILD_EXACT_CAPTURE_DIAGNOSTIC "Compile the separate Windows diagnostic ABI fixture without touching a device" OFF)
if(NOT VOXGLEAM_BUILD_EXACT_CAPTURE_DIAGNOSTIC)
  return()
endif()
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use native Windows x64 MSVC with WinRT SDK headers")
endif()
include(CTest)
add_executable(vg_windows_capture_exact_diagnostic fixture.cpp
  "../../../core/recording/windows_capture_live_inventory_windows.cpp"
  "../../../core/recording/windows_mic_consent_candidate.cpp"
  "../../../core/recording/windows_capture_exact_diagnostic.cpp")
target_compile_features(vg_windows_capture_exact_diagnostic PRIVATE cxx_std_20)
target_include_directories(vg_windows_capture_exact_diagnostic PRIVATE "../../..")
target_compile_definitions(vg_windows_capture_exact_diagnostic PRIVATE _WIN32_WINNT=0x0A00 NOMINMAX
  VOXGLEAM_COMPILE_WINDOWS_CAPTURE_BOUND_REVIEW_FIXTURE=1
  VOXGLEAM_COMPILE_WINDOWS_LIVE_CAPTURE_WATCH_FIXTURE=1
  VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_CANDIDATE=1
  VOXGLEAM_COMPILE_WINDOWS_MIC_CONSENT_LOCAL_REVIEW_FIXTURE=1
  VOXGLEAM_COMPILE_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC=1
  VOXGLEAM_TEST_WINDOWS_CAPTURE_EXACT_DIAGNOSTIC=1)
target_compile_options(vg_windows_capture_exact_diagnostic PRIVATE /W4 /utf-8 /permissive-)
target_link_libraries(vg_windows_capture_exact_diagnostic PRIVATE windowsapp runtimeobject advapi32 ole32 mmdevapi)
add_test(NAME vg_windows_capture_exact_diagnostic COMMAND vg_windows_capture_exact_diagnostic)
set_tests_properties(vg_windows_capture_exact_diagnostic PROPERTIES TIMEOUT 15)
