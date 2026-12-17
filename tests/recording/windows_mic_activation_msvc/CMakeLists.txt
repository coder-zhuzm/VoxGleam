cmake_minimum_required(VERSION 3.22)
# SDK compile/link evidence only. The test never calls the native entry point.
project(VoxGleamWinMicActivationProof LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use native MSVC x64 on Windows")
endif()
enable_testing()
get_filename_component(VG_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_executable(vg_windows_mic_activation "${VG_ROOT}/tests/recording/windows_mic_activation_fixture.cpp"
    "${VG_ROOT}/core/recording/wasapi_mic_activation_windows.cpp")
target_include_directories(vg_windows_mic_activation PRIVATE "${VG_ROOT}")
target_compile_features(vg_windows_mic_activation PRIVATE cxx_std_20)
target_compile_definitions(vg_windows_mic_activation PRIVATE NOMINMAX _WIN32_WINNT=0x0A00
    VOXGLEAM_ENABLE_WINDOWS_EXPLICIT_MIC_ACTIVATION=1)
target_compile_options(vg_windows_mic_activation PRIVATE /utf-8 /W4 /permissive-)
target_link_libraries(vg_windows_mic_activation PRIVATE ole32 uuid mmdevapi user32)
add_test(NAME vg_windows_mic_activation COMMAND vg_windows_mic_activation)
