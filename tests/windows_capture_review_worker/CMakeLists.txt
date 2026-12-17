cmake_minimum_required(VERSION 3.22)
project(VoxGleamWinCaptureReviewWorkerProof LANGUAGES CXX)
if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Use native MSVC x64 on Windows. Portable fixture can be compiled directly.")
endif()
get_filename_component(VG_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
add_executable(vg_windows_capture_review_worker worker.cpp
    "${VG_ROOT}/core/recording/windows_capture_review_worker_windows.cpp"
    "${VG_ROOT}/core/recording/windows_input_handoff_windows.cpp"
    "${VG_ROOT}/core/recording/windows_input_transport_windows.cpp"
    "${VG_ROOT}/core/recording/windows_capture_format_probe_windows.cpp")
target_include_directories(vg_windows_capture_review_worker PRIVATE "${VG_ROOT}")
target_compile_features(vg_windows_capture_review_worker PRIVATE cxx_std_20)
target_compile_definitions(vg_windows_capture_review_worker PRIVATE NOMINMAX _WIN32_WINNT=0x0A00
    VOXGLEAM_ENABLE_WINDOWS_INPUT_TRANSPORT=1 VOXGLEAM_ENABLE_WINDOWS_CAPTURE_HANDOFF=1
    VOXGLEAM_ENABLE_WINDOWS_CAPTURE_FORMAT_PROBE=1 VOXGLEAM_ENABLE_WINDOWS_CAPTURE_REVIEW_LOAN=1
    VOXGLEAM_ENABLE_WINDOWS_REVIEWED_CAPTURE_WORKER=1)
target_compile_options(vg_windows_capture_review_worker PRIVATE /utf-8 /W4 /permissive-)
target_link_libraries(vg_windows_capture_review_worker PRIVATE ole32 uuid mmdevapi user32)
enable_testing()
add_test(NAME vg_windows_capture_review_worker COMMAND vg_windows_capture_review_worker)
