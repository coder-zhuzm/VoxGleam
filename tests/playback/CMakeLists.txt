add_executable(vg_aligned_audition player_test.cpp)
target_include_directories(vg_aligned_audition PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../..")
target_compile_features(vg_aligned_audition PRIVATE cxx_std_20)
add_test(NAME vg_aligned_audition COMMAND vg_aligned_audition)
