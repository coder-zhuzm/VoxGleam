# Standalone or add_subdirectory(tests/take_graph) inside BUILD_TESTING.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  cmake_minimum_required(VERSION 3.20)
  project(VoxGleamTakeGraphTests LANGUAGES CXX)
  include(CTest)
endif()
find_package(Threads REQUIRED)
add_executable(vg_take_graph take_graph_test.cpp)
target_compile_features(vg_take_graph PRIVATE cxx_std_20)
target_include_directories(vg_take_graph PRIVATE ../../)
target_link_libraries(vg_take_graph PRIVATE Threads::Threads)
add_test(NAME vg_take_graph COMMAND vg_take_graph)

set_tests_properties(vg_take_graph PROPERTIES TIMEOUT 30)
