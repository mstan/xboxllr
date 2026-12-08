# Source labels in native products must not identify the build machine.
include_guard(DIRECTORY)
get_filename_component(_native_engine_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

function(_native_remap_path original label)
  if(NOT original)
    return()
  endif()
  file(TO_CMAKE_PATH "${original}" _forward)
  string(REPLACE "/" "\\" _backward "${_forward}")
  foreach(_prefix IN ITEMS "${_forward}" "${_backward}")
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
      if(ARGC GREATER 2)
        set_property(SOURCE "${ARGV2}" APPEND PROPERTY COMPILE_OPTIONS
          "$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${_prefix}=${label}>")
      else()
        add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:-ffile-prefix-map=${_prefix}=${label}>")
      endif()
    endif()
  endforeach()
endfunction()

# Broad roots first, then the more useful source/dependency labels.
_native_remap_path("$ENV{USERPROFILE}" "/host-user")
_native_remap_path("$ENV{HOME}" "/host-user")
if(DEFINED ENV{TEMP} AND NOT "$ENV{TEMP}" STREQUAL "")
  get_filename_component(_native_cache_root "$ENV{TEMP}" DIRECTORY)
  _native_remap_path("${_native_cache_root}" "/dependencies")
endif()
get_filename_component(_native_compiler_bin "${CMAKE_C_COMPILER}" DIRECTORY)
get_filename_component(_native_compiler_root "${_native_compiler_bin}" DIRECTORY)
_native_remap_path("${_native_compiler_root}" "/toolchain")
# The same hook also builds external dependencies whose source is outside
# the engine and per-job temporary roots.
cmake_path(IS_PREFIX _native_engine_root "${CMAKE_SOURCE_DIR}" NORMALIZE _native_source_in_engine)
if(NOT _native_source_in_engine)
  _native_remap_path("${CMAKE_SOURCE_DIR}" "/source")
endif()
_native_remap_path("${_native_engine_root}" "/xboxllr")
_native_remap_path("${CMAKE_BINARY_DIR}" "/build")
_native_remap_path("${PILOT_GENERATED}" "/generated")
_native_remap_path("${XLLE_UI_SOURCE}" "/recomp-ui")
if(MSVC)
  # Keep the embedded PDB reference independent of the local output directory.
  add_link_options("/PDBALTPATH:%_PDB%")
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" AND NOT APPLE)
  if(MINGW)
    # Do not redistribute a vendor DLL containing that vendor's source paths.
    add_link_options(-static-libgcc -static-libstdc++)
  endif()
  # Prebuilt CRT objects can carry their vendor's DWARF paths. Player
  # products retain symbols for diagnostics, but do not ship debug sections.
  if(NOT DEFINED PILOT_BUILD_KIND OR PILOT_BUILD_KIND STREQUAL "PLAYER")
    add_link_options("$<$<CONFIG:Release>:-Wl,--strip-debug>")
  endif()
endif()
