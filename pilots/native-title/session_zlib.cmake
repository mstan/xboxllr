# Pinned, unmodified portable compressor. An offline checkout can supply
# FETCHCONTENT_SOURCE_DIR_XBOXLLR_ZLIB; no host-installed DLL is required.
include(FetchContent)
set(ZLIB_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZLIB_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(ZLIB_INSTALL OFF CACHE BOOL "" FORCE)
# Unicorn's retained original-kernel library exports a different crc32 ABI.
# Use zlib's supported prefix for that selection; never resolve duplicate
# symbols by link order or by permitting multiple definitions.
if(PILOT_CALENDAR STREQUAL "LLE")
  set(ZLIB_PREFIX ON CACHE BOOL "" FORCE)
else()
  set(ZLIB_PREFIX OFF CACHE BOOL "" FORCE)
endif()
# zlib sets this configure-file variable only on its first configuration.
# Publish it every time so switching a retained build between modes works.
set(Z_PREFIX ${ZLIB_PREFIX})
FetchContent_Declare(xboxllr_zlib
  URL https://github.com/madler/zlib/releases/download/v1.3.2/zlib-1.3.2.tar.gz
      https://zlib.net/fossils/zlib-1.3.2.tar.gz
  URL_HASH SHA256=bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(xboxllr_zlib)
if(PILOT_CALENDAR STREQUAL "LLE")
  # Source zlib.h uses a quoted zconf.h; propagate the same supported prefix
  # to every caller as well as to the library's configured headers.
  target_compile_definitions(zlibstatic PUBLIC Z_PREFIX)
endif()
if(UNIX)
  target_compile_definitions(zlibstatic PUBLIC _FILE_OFFSET_BITS=64)
endif()
