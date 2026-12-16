# Opt-in from the CMake project root. No runtime test or host access.
if(NOT APPLE OR NOT VOXGLEAM_VALIDATE_NATIVE_COREAUDIO)
    return()
endif()
if(NOT CMAKE_OBJCXX_COMPILER_LOADED)
    message(FATAL_ERROR "Core Audio SDK validation requires the top-level OBJCXX project language")
endif()
set(_vg_ca_root "${CMAKE_CURRENT_LIST_DIR}/..")
find_library(_vg_ca_coreaudio CoreAudio REQUIRED)
find_library(_vg_ca_corefoundation CoreFoundation REQUIRED)
find_library(_vg_ca_foundation Foundation REQUIRED)
find_library(_vg_ca_avfoundation AVFoundation REQUIRED)
add_library(voxgleam_macos_coreaudio STATIC
    "${_vg_ca_root}/core/rack/coreaudio_native.mm"
    "${_vg_ca_root}/core/rack/endpoint_inventory_macos.cpp")
target_include_directories(voxgleam_macos_coreaudio PUBLIC "${_vg_ca_root}" "${_vg_ca_root}/core/dsp/include")
target_compile_features(voxgleam_macos_coreaudio PUBLIC cxx_std_20)
set_target_properties(voxgleam_macos_coreaudio PROPERTIES
    CXX_EXTENSIONS OFF OBJCXX_STANDARD 20 OBJCXX_STANDARD_REQUIRED YES OBJCXX_EXTENSIONS OFF)
target_compile_options(voxgleam_macos_coreaudio PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc> $<$<COMPILE_LANGUAGE:OBJCXX>:-fblocks>)
target_link_libraries(voxgleam_macos_coreaudio PUBLIC
    "${_vg_ca_coreaudio}" "${_vg_ca_corefoundation}" "${_vg_ca_foundation}" "${_vg_ca_avfoundation}")
add_executable(vg_coreaudio_native_link_smoke EXCLUDE_FROM_ALL
    "${_vg_ca_root}/tests/rack/coreaudio_native_link_smoke.cpp")
target_link_libraries(vg_coreaudio_native_link_smoke PRIVATE voxgleam_macos_coreaudio)
unset(_vg_ca_root)
