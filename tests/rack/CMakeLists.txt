add_executable(vg_rack_mixer mixer_test.cpp)
target_compile_features(vg_rack_mixer PRIVATE cxx_std_20)
target_include_directories(vg_rack_mixer PRIVATE "${PROJECT_SOURCE_DIR}")
add_test(NAME vg_rack_mixer COMMAND vg_rack_mixer)

add_executable(vg_rack_route route_test.cpp)
target_compile_features(vg_rack_route PRIVATE cxx_std_20)
target_include_directories(vg_rack_route PRIVATE "${PROJECT_SOURCE_DIR}")
add_test(NAME vg_rack_route COMMAND vg_rack_route)

add_executable(vg_rack_gate gate_test.cpp)
target_compile_features(vg_rack_gate PRIVATE cxx_std_20)
target_include_directories(vg_rack_gate PRIVATE "${PROJECT_SOURCE_DIR}")
add_test(NAME vg_rack_gate COMMAND vg_rack_gate)

add_executable(vg_rack_engine engine_test.cpp)
target_compile_features(vg_rack_engine PRIVATE cxx_std_20)
target_include_directories(vg_rack_engine PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
add_test(NAME vg_rack_engine COMMAND vg_rack_engine)

add_executable(vg_rack_panel_guard inventory_panel_test.cpp)
target_compile_features(vg_rack_panel_guard PRIVATE cxx_std_20)
target_include_directories(vg_rack_panel_guard PRIVATE "${PROJECT_SOURCE_DIR}")
add_test(NAME vg_rack_panel_guard COMMAND vg_rack_panel_guard)

add_executable(vg_rack_backing backing_test.cpp)
target_compile_features(vg_rack_backing PRIVATE cxx_std_20)
target_include_directories(vg_rack_backing PRIVATE "${PROJECT_SOURCE_DIR}")
add_test(NAME vg_rack_backing COMMAND vg_rack_backing)

add_executable(vg_rack_sends sends_test.cpp)
target_compile_features(vg_rack_sends PRIVATE cxx_std_20)
target_include_directories(vg_rack_sends PRIVATE "${PROJECT_SOURCE_DIR}")
add_test(NAME vg_rack_sends COMMAND vg_rack_sends)
