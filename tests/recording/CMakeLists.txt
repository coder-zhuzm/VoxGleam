# Standalone harness or add_subdirectory(tests/recording) inside BUILD_TESTING.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.20)
  project(VoxGleamRecordingTests LANGUAGES CXX)
  include(CTest)
endif()
find_package(Threads REQUIRED)
add_executable(vg_stem_take stem_take_test.cpp)
target_compile_features(vg_stem_take PRIVATE cxx_std_20)
target_include_directories(vg_stem_take PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../..")
target_link_libraries(vg_stem_take PRIVATE Threads::Threads)
add_test(NAME vg_stem_take COMMAND vg_stem_take)
if(UNIX)
  add_test(NAME vg_stem_short_write COMMAND vg_stem_take --short-write)
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(vg_recover_take_fixture recover_take_fixture.cpp)
target_compile_features(vg_recover_take_fixture PRIVATE cxx_std_20)
target_include_directories(vg_recover_take_fixture PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../..")
add_test(NAME vg_recover_take
  COMMAND "${CMAKE_COMMAND}" -E env "VOX_RECOVERY_FIXTURE=$<TARGET_FILE:vg_recover_take_fixture>"
          "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_LIST_DIR}/test_recover_take.py")

add_executable(vg_raw_input_take raw_input_take_test.cpp)
target_compile_features(vg_raw_input_take PRIVATE cxx_std_20)
target_include_directories(vg_raw_input_take PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../..")
target_link_libraries(vg_raw_input_take PRIVATE Threads::Threads)
add_test(NAME vg_raw_input_take COMMAND vg_raw_input_take)
set_tests_properties(vg_raw_input_take PROPERTIES TIMEOUT 15)

# Synthetic Windows input selection and unplug, also builds without the SDK.
add_executable(vg_windows_input_row_lifetime windows_input_row_lifetime_test.cpp)
target_compile_features(vg_windows_input_row_lifetime PRIVATE cxx_std_20)
target_include_directories(vg_windows_input_row_lifetime PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../.."
    "${CMAKE_CURRENT_LIST_DIR}/../../core/dsp/include")
target_link_libraries(vg_windows_input_row_lifetime PRIVATE Threads::Threads)
if(MSVC)
  target_compile_options(vg_windows_input_row_lifetime PRIVATE /utf-8)
endif()
add_test(NAME vg_windows_input_row_lifetime COMMAND vg_windows_input_row_lifetime)
set_tests_properties(vg_windows_input_row_lifetime PROPERTIES TIMEOUT 10)

add_executable(vg_windows_input_refresh_async windows_input_refresh_async_test.cpp)
target_compile_features(vg_windows_input_refresh_async PRIVATE cxx_std_20)
target_include_directories(vg_windows_input_refresh_async PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../.."
    "${CMAKE_CURRENT_LIST_DIR}/../../core/dsp/include")
target_link_libraries(vg_windows_input_refresh_async PRIVATE Threads::Threads)
if(MSVC)
  target_compile_options(vg_windows_input_refresh_async PRIVATE /utf-8)
endif()
if(WIN32)
  target_sources(vg_windows_input_refresh_async PRIVATE
      "${CMAKE_CURRENT_LIST_DIR}/../../core/recording/windows_input_refresh_executor.cpp")
endif()
add_test(NAME vg_windows_input_refresh_async COMMAND vg_windows_input_refresh_async)
set_tests_properties(vg_windows_input_refresh_async PROPERTIES TIMEOUT 15)
