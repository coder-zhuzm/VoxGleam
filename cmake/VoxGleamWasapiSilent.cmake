# Compile/link inspection only. Never add this executable to CTest or the desktop.
option(VOXGLEAM_VALIDATE_WASAPI_SILENT "Build isolated Windows SDK link target, do not run a probe" OFF)
if(NOT WIN32 OR NOT VOXGLEAM_VALIDATE_WASAPI_SILENT)
  return()
endif()
set(_vg_win_root "${CMAKE_CURRENT_LIST_DIR}/..")
add_executable(vg_wasapi_silent_link_smoke EXCLUDE_FROM_ALL
  "${_vg_win_root}/tests/wasapi/silent_link_smoke.cpp"
  "${_vg_win_root}/core/rack/endpoint_inventory_windows.cpp"
  "${_vg_win_root}/core/rack/wasapi_preflight_windows.cpp"
  "${_vg_win_root}/core/rack/wasapi_silent_probe_windows.cpp")
target_compile_features(vg_wasapi_silent_link_smoke PRIVATE cxx_std_20)
target_include_directories(vg_wasapi_silent_link_smoke PRIVATE "${_vg_win_root}" "${_vg_win_root}/core/dsp/include")
target_compile_definitions(vg_wasapi_silent_link_smoke PRIVATE NOMINMAX _WIN32_WINNT=0x0A00 VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE=1)
target_link_libraries(vg_wasapi_silent_link_smoke PRIVATE ole32 uuid)
unset(_vg_win_root)
