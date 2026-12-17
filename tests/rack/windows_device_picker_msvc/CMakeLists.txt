cmake_minimum_required(VERSION 3.22)
# Independent fixture; not part of the application or the Live Lab.
project(VoxGleamWindowsDevicePickerProof LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC)
  message(FATAL_ERROR "Use the native MSVC x64 developer tools on a Windows runner")
endif()
enable_testing()
get_filename_component(VG_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
# Compile and link the native COM translation unit, but the executable only
# passes synthetic endpoint rows to the core snapshot API. No device I/O.
add_executable(vg_wasapi_picker_proof "${VG_ROOT}/tests/rack/wasapi_device_picker_test.cpp"
  "${VG_ROOT}/core/rack/endpoint_inventory_windows.cpp")
target_compile_features(vg_wasapi_picker_proof PRIVATE cxx_std_20)
target_include_directories(vg_wasapi_picker_proof PRIVATE "${VG_ROOT}")
target_compile_definitions(vg_wasapi_picker_proof PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
target_compile_options(vg_wasapi_picker_proof PRIVATE /utf-8 /permissive- /W4)
target_link_libraries(vg_wasapi_picker_proof PRIVATE ole32 uuid)
add_test(NAME vg_wasapi_picker_proof COMMAND vg_wasapi_picker_proof)
