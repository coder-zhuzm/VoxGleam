# Separate developer preview. Neither ordinary desktop nor file-only profile
# links this target or gains a microphone declaration.
find_library(VG_TIMELINE_CORE_AUDIO CoreAudio REQUIRED)
find_library(VG_TIMELINE_CORE_FOUNDATION CoreFoundation REQUIRED)
find_library(VG_TIMELINE_AUDIO_UNIT AudioUnit REQUIRED)
find_library(VG_TIMELINE_AUDIO_TOOLBOX AudioToolbox REQUIRED)
juce_add_gui_app(VoxGleamTimelineAuditionPreview
  COMPANY_NAME "VoxGleam"
  PRODUCT_NAME "VoxGleam Timeline Audition Preview"
  BUNDLE_ID "app.voxgleam.timeline-audition-preview"
  MICROPHONE_PERMISSION_ENABLED FALSE)
target_sources(VoxGleamTimelineAuditionPreview PRIVATE main.cpp)
target_compile_features(VoxGleamTimelineAuditionPreview PRIVATE cxx_std_20)
target_include_directories(VoxGleamTimelineAuditionPreview PRIVATE
  "${PROJECT_SOURCE_DIR}" "${PROJECT_SOURCE_DIR}/core/dsp/include")
target_compile_definitions(VoxGleamTimelineAuditionPreview PRIVATE
  VOXGLEAM_ENABLE_MAC_TIMELINE_PROJECT_PILOT=1
  VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_PREVIEW=1
  VOXGLEAM_ENABLE_MAC_TIMELINE_AUDITION_CONTROLS=1
  VOXGLEAM_ENABLE_MAC_TIMELINE_NATIVE_OUTPUT_SEAM=1
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
target_link_libraries(VoxGleamTimelineAuditionPreview PRIVATE juce::juce_gui_basics
  "${VG_TIMELINE_CORE_AUDIO}" "${VG_TIMELINE_CORE_FOUNDATION}"
  "${VG_TIMELINE_AUDIO_UNIT}" "${VG_TIMELINE_AUDIO_TOOLBOX}")
