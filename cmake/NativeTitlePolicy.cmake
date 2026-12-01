include_guard(GLOBAL)
if(WIN32)
  # The native host already uses Windows 10 CNG/XAudio APIs. MinGW requires
  # their platform version before system headers expose the declarations.
  add_compile_definitions(_WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000000)
endif()

# Native titles share one service/build policy. Original device execution is
# selected through the root REFERENCE build, never a title-specific switch.
set(XBOXLLR_NATIVE_PROFILE "QUICK" CACHE STRING "Shared native build: QUICK or OPTIMIZED")
set_property(CACHE XBOXLLR_NATIVE_PROFILE PROPERTY STRINGS QUICK OPTIMIZED)
set(PILOT_BUILD_KIND "PLAYER" CACHE STRING "PLAYER, DEVELOPMENT or QA_STOP_ON_MISS")
set_property(CACHE PILOT_BUILD_KIND PROPERTY STRINGS PLAYER DEVELOPMENT QA_STOP_ON_MISS)
if(NOT XBOXLLR_NATIVE_PROFILE MATCHES "^(QUICK|OPTIMIZED)$" OR
   NOT PILOT_BUILD_KIND MATCHES "^(PLAYER|DEVELOPMENT|QA_STOP_ON_MISS)$")
  message(FATAL_ERROR "Select a named native profile and build kind")
endif()

foreach(service SCHEDULING MEMORY FILES INPUT DISPLAY CACHE AUDIO)
  set(PILOT_${service} "NATIVE" CACHE STRING "Shared native ${service} service" FORCE)
endforeach()
set(PILOT_RENDERER "D3D11" CACHE STRING "Shared native Direct3D renderer" FORCE)
set(PILOT_CALENDAR "HLE" CACHE STRING "Shared native calendar service" FORCE)
set(PILOT_IO_DEVICE "OFF" CACHE STRING "Native titles do not boot original IO devices" FORCE)
set(PILOT_USB "OFF" CACHE STRING "Native titles use host controller input" FORCE)
set(PILOT_AUDIO_BACKEND "XAUDIO2_DSP" CACHE STRING "Shared host voice mixer and retained DSP effects" FORCE)
set(PILOT_MEDIA "HOST" CACHE STRING "Content policy: HOST or INSTALLED")
if(NOT PILOT_MEDIA MATCHES "^(HOST|INSTALLED)$")
  message(FATAL_ERROR "Native titles use HOST or INSTALLED content; select REFERENCE for original devices")
endif()

if(XBOXLLR_NATIVE_PROFILE STREQUAL "QUICK")
  set(PILOT_NATIVE_OPTIMIZATION "BRINGUP" CACHE STRING "Engine-owned CPU build policy" FORCE)
  set(PILOT_NATIVE_IPO OFF CACHE BOOL "Engine-owned IPO policy" FORCE)
  if(MSVC)
    set(PILOT_NATIVE_LINK_PROFILE "ITERATIVE" CACHE STRING "Engine-owned link policy" FORCE)
    set(CMAKE_C_FLAGS_RELEASE "/Od /DNDEBUG" CACHE STRING "Quick native C" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE "/Od /DNDEBUG" CACHE STRING "Quick native C++" FORCE)
  else()
    set(PILOT_NATIVE_LINK_PROFILE "FINAL" CACHE STRING "Engine-owned link policy" FORCE)
    set(CMAKE_C_FLAGS_RELEASE "-O0 -DNDEBUG" CACHE STRING "Quick native C" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE "-O0 -DNDEBUG" CACHE STRING "Quick native C++" FORCE)
  endif()
else()
  set(PILOT_NATIVE_OPTIMIZATION "OPTIMIZED" CACHE STRING "Engine-owned CPU build policy" FORCE)
  set(PILOT_NATIVE_IPO ON CACHE BOOL "Engine-owned IPO policy" FORCE)
  set(PILOT_NATIVE_LINK_PROFILE "FINAL" CACHE STRING "Engine-owned link policy" FORCE)
  # Replace QUICK's cached flags when reusing its existing build tree.
  if(MSVC)
    set(CMAKE_C_FLAGS_RELEASE "/O2 /DNDEBUG" CACHE STRING "Optimized native C" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE "/O2 /DNDEBUG" CACHE STRING "Optimized native C++" FORCE)
  else()
    set(CMAKE_C_FLAGS_RELEASE "-O2 -DNDEBUG" CACHE STRING "Optimized native C" FORCE)
    set(CMAKE_CXX_FLAGS_RELEASE "-O2 -DNDEBUG" CACHE STRING "Optimized native C++" FORCE)
  endif()
endif()

set(PILOT_COST_RING OFF CACHE BOOL "Development source-swap diagnostics" FORCE)
set(pilot_qa_stop_on_miss 0)
if(NOT PILOT_BUILD_KIND STREQUAL "PLAYER")
  set(PILOT_COST_RING ON CACHE BOOL "Development source-swap diagnostics" FORCE)
endif()
if(PILOT_BUILD_KIND STREQUAL "QA_STOP_ON_MISS")
  set(pilot_qa_stop_on_miss 1)
endif()
set_property(SOURCE runtime.c APPEND PROPERTY COMPILE_DEFINITIONS
  PILOT_QA_STOP_ON_MISS=${pilot_qa_stop_on_miss}
  "PILOT_BUILD_KIND=\"${PILOT_BUILD_KIND}\""
  "XBOXLLR_NATIVE_PROFILE=\"${XBOXLLR_NATIVE_PROFILE}\"")
