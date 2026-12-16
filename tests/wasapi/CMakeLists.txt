# Only tests: add_subdirectory(tests/wasapi) inside BUILD_TESTING or
# configure this directory standalone in a VoxGleam source checkout.
cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(VoxGleamWasapiTests LANGUAGES CXX)
  include(CTest)
endif()
find_package(Threads REQUIRED)
set(vg_wasapi_root "${CMAKE_CURRENT_LIST_DIR}/../..")
add_executable(vg_wasapi_preflight preflight_test.cpp)
target_compile_features(vg_wasapi_preflight PRIVATE cxx_std_20)
target_include_directories(vg_wasapi_preflight PRIVATE
  "${vg_wasapi_root}" "${vg_wasapi_root}/core/dsp/include")
target_link_libraries(vg_wasapi_preflight PRIVATE Threads::Threads)
if(WIN32)
  target_sources(vg_wasapi_preflight PRIVATE
    "${vg_wasapi_root}/core/rack/wasapi_preflight_windows.cpp"
    "${vg_wasapi_root}/core/rack/endpoint_inventory_windows.cpp")
  target_compile_definitions(vg_wasapi_preflight PRIVATE NOMINMAX _WIN32_WINNT=0x0A00)
  target_link_libraries(vg_wasapi_preflight PRIVATE ole32 uuid)
endif()
add_test(NAME vg_wasapi_preflight COMMAND vg_wasapi_preflight)
