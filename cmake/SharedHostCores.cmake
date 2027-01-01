include_guard(GLOBAL)
# Select only the pinned C profiles used by the native host. Xbox keeps its
# native state, journal, controller and image formats under their own owners.
set(xboxllr_shared_root "${CMAKE_CURRENT_LIST_DIR}/../external/shared-cores")
include("${xboxllr_shared_root}/recomp-platform-core/windows/Runtime.cmake")
foreach(core recomp-diagnostics-core recomp-persistence-core)
  if(NOT EXISTS "${xboxllr_shared_root}/${core}/CMakeLists.txt")
    message(FATAL_ERROR "Initialize the pinned shared host core: ${core}")
  endif()
endforeach()
add_library(xboxllr_shared_diagnostics STATIC
  "${xboxllr_shared_root}/recomp-diagnostics-core/src/diagnostics_server.c")
target_include_directories(xboxllr_shared_diagnostics PUBLIC
  "${xboxllr_shared_root}/recomp-diagnostics-core/include")
if(WIN32)
  target_link_libraries(xboxllr_shared_diagnostics PUBLIC ws2_32)
endif()
add_library(xboxllr_shared_atomic STATIC
  "${xboxllr_shared_root}/recomp-persistence-core/src/atomic_file.c")
target_compile_features(xboxllr_shared_atomic PRIVATE c_std_11)
target_include_directories(xboxllr_shared_atomic PUBLIC
  "${xboxllr_shared_root}/recomp-persistence-core/include")
# Desktop host services from the pinned RetroPortingToolKit cores: controller
# selection/bindings/policy (input), presentation geometry, pacing and capture
# encoding (presentation), and host audio clock bridging (audio). Xbox pad/USB
# translation, the NV2A/D3D renderer and APU/DSP synthesis stay engine-owned.
# Component checks run in the cores' own repositories.
foreach(core recomp-input-core recomp-presentation-core recomp-audio-core)
  if(NOT EXISTS "${xboxllr_shared_root}/${core}/CMakeLists.txt")
    message(FATAL_ERROR "Initialize the pinned shared host core: ${core}")
  endif()
endforeach()
set(RECOMP_INPUT_BUILD_TESTS OFF CACHE BOOL "Shared input core fixtures" FORCE)
set(RECOMP_AUDIO_BUILD_TESTS OFF CACHE BOOL "Shared audio core fixtures" FORCE)
add_subdirectory("${xboxllr_shared_root}/recomp-input-core"
  "${CMAKE_BINARY_DIR}/shared-cores/recomp-input-core" EXCLUDE_FROM_ALL)
add_subdirectory("${xboxllr_shared_root}/recomp-audio-core"
  "${CMAKE_BINARY_DIR}/shared-cores/recomp-audio-core" EXCLUDE_FROM_ALL)
if(DEFINED BUILD_TESTING)
  set(xboxllr_saved_build_testing "${BUILD_TESTING}")
endif()
set(BUILD_TESTING OFF)
add_subdirectory("${xboxllr_shared_root}/recomp-presentation-core"
  "${CMAKE_BINARY_DIR}/shared-cores/recomp-presentation-core" EXCLUDE_FROM_ALL)
if(DEFINED xboxllr_saved_build_testing)
  set(BUILD_TESTING "${xboxllr_saved_build_testing}")
  unset(xboxllr_saved_build_testing)
else()
  unset(BUILD_TESTING)
endif()
