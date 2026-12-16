add_executable(vg_rack_mixer mixer_test.cpp)
target_compile_features(vg_rack_mixer PRIVATE cxx_std_20)
target_include_directories(vg_rack_mixer PRIVATE "${PROJECT_SOURCE_DIR}")
add_test(NAME vg_rack_mixer COMMAND vg_rack_mixer)
