cmake_minimum_required(VERSION 3.22)
# Independent SDK compile/link. Runtime fixture always chooses the fake port.
project(VoxGleamWindowsInputTransportProof LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use native MSVC x64")
endif()
enable_testing()
get_filename_component(VG_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_executable(vg_windows_input_transport "${VG_ROOT}/tests/recording/windows_input_transport_fixture.cpp"
    "${VG_ROOT}/core/recording/windows_input_transport_windows.cpp")
target_include_directories(vg_windows_input_transport PRIVATE "${VG_ROOT}")
target_compile_features(vg_windows_input_transport PRIVATE cxx_std_20)
target_compile_definitions(vg_windows_input_transport PRIVATE NOMINMAX _WIN32_WINNT=0x0A00
    VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT=1)
target_compile_options(vg_windows_input_transport PRIVATE /utf-8 /W4 /permissive-)
target_link_libraries(vg_windows_input_transport PRIVATE ole32 uuid)
add_test(NAME vg_windows_input_transport COMMAND vg_windows_input_transport)
