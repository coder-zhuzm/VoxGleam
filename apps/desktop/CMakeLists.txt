juce_add_gui_app(VoxGleamDesktop PRODUCT_NAME "VoxGleam" COMPANY_NAME "VoxGleam"
  BUNDLE_ID "app.voxgleam.desktop")
target_sources(VoxGleamDesktop PRIVATE main.cpp)
target_compile_features(VoxGleamDesktop PRIVATE cxx_std_20)
target_include_directories(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
target_compile_definitions(VoxGleamDesktop PRIVATE
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_JACK=0 JUCE_DIRECTSOUND=0
  JUCE_ASIO=0 JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0)
option(VOXGLEAM_ENABLE_DESKTOP_SMOKE "Enable automated GUI proof startup mode" OFF)
set_property(SOURCE main.cpp APPEND PROPERTY COMPILE_DEFINITIONS VOXGLEAM_DESKTOP_SMOKE=$<BOOL:${VOXGLEAM_ENABLE_DESKTOP_SMOKE}>)
target_link_libraries(VoxGleamDesktop PRIVATE juce::juce_gui_basics
  juce::juce_audio_formats ${CMAKE_DL_LIBS})
if(MSVC)
  target_compile_options(VoxGleamDesktop PRIVATE /utf-8)
endif()

if(WIN32)
  target_sources(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}/core/rack/endpoint_inventory_windows.cpp")
  target_link_libraries(VoxGleamDesktop PRIVATE juce::juce_audio_devices ole32 uuid)
  set(VOXGLEAM_DESKTOP_EBUR128_DLL "" CACHE FILEPATH "Optional trusted x64 libebur128 build to bundle")
  if(VOXGLEAM_DESKTOP_EBUR128_DLL)
    if(NOT EXISTS "${VOXGLEAM_DESKTOP_EBUR128_DLL}")
      message(FATAL_ERROR "VOXGLEAM_DESKTOP_EBUR128_DLL does not exist")
    endif()
    add_custom_command(TARGET VoxGleamDesktop POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${VOXGLEAM_DESKTOP_EBUR128_DLL}"
      "$<TARGET_FILE_DIR:VoxGleamDesktop>/ebur128.dll" VERBATIM)
  endif()
endif()

if(APPLE)
  target_sources(VoxGleamDesktop PRIVATE "${PROJECT_SOURCE_DIR}/core/rack/endpoint_inventory_macos.cpp")
  find_library(VOX_DESKTOP_CORE_AUDIO CoreAudio REQUIRED)
  find_library(VOX_DESKTOP_CORE_FOUNDATION CoreFoundation REQUIRED)
  target_link_libraries(VoxGleamDesktop PRIVATE ${VOX_DESKTOP_CORE_AUDIO} ${VOX_DESKTOP_CORE_FOUNDATION})
endif()
