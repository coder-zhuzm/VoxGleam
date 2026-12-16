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
