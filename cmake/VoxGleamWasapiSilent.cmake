# Compile/link inspection only. Never add this executable to CTest or the desktop.
option(VOXGLEAM_VALIDATE_WASAPI_SILENT "Build isolated Windows SDK link target, do not run a probe" OFF)
if(NOT WIN32)
  return()
endif()
if(VOXGLEAM_VALIDATE_WASAPI_SILENT)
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
endif()

# An additional SDK link target only when the manual validation build opts
# in. This executable has no call path to obtain media or start monitoring.
option(VOXGLEAM_VALIDATE_WASAPI_MONITOR_LAB "Compile and link Windows monitor lab without starting it" OFF)
if(VOXGLEAM_VALIDATE_WASAPI_MONITOR_LAB)
  set(_vg_lab_root "${CMAKE_CURRENT_LIST_DIR}/..")
  add_executable(vg_wasapi_monitor_link_smoke EXCLUDE_FROM_ALL
    "${_vg_lab_root}/tests/wasapi/monitor_link_smoke.cpp"
    "${_vg_lab_root}/core/rack/endpoint_inventory_windows.cpp"
    "${_vg_lab_root}/core/rack/wasapi_preflight_windows.cpp"
    "${_vg_lab_root}/core/rack/wasapi_silent_probe_windows.cpp"
    "${_vg_lab_root}/core/rack/wasapi_render_owner_windows.cpp")
  target_compile_features(vg_wasapi_monitor_link_smoke PRIVATE cxx_std_20)
  target_include_directories(vg_wasapi_monitor_link_smoke PRIVATE "${_vg_lab_root}" "${_vg_lab_root}/core/dsp/include")
  target_compile_definitions(vg_wasapi_monitor_link_smoke PRIVATE NOMINMAX _WIN32_WINNT=0x0A00
    VOXGLEAM_ENABLE_WASAPI_SILENT_PROBE=1 VOXGLEAM_ENABLE_WASAPI_RENDER_SHADOW=1
    VOXGLEAM_ENABLE_WASAPI_MONITOR_LAB=1)
  target_link_libraries(vg_wasapi_monitor_link_smoke PRIVATE ole32 uuid)
  unset(_vg_lab_root)
endif()
