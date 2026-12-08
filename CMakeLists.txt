cmake_minimum_required(VERSION 3.20)
project(PdfTextQuickJs C CXX)

# PdfTextQuickJs: pdftext.dll = QuickJS (quickjs-ng, third_party/quickjs) + src/pdftext.c + the JS that is
# compiled in (js/gen/polyfills.js, js/extract.mjs). pdf.js itself is not included: the host passes its files.
option(PDFTEXT_MIMALLOC "Allocate QuickJS memory with mimalloc (static)" OFF)
option(PDFTEXT_BUILD_CLI "Build pdftext_cli (test harness)" ON)
# QUICKJS: src/pdftext.c + third_party/quickjs (MinGW or MSVC). V8: src/pdftext_v8.cc + the V8 monolith of v8-build.yml
# (MSVC only: V8's static library uses MSVC's C++ library); PDFTEXT_V8_DIR = the unzipped release (lib/, include/).
set(PDFTEXT_ENGINE "QUICKJS" CACHE STRING "QUICKJS or V8")
set(PDFTEXT_V8_DIR "" CACHE PATH "Unzipped v8-monolith-win-x64.zip (V8 engine)")

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(PDFTEXT_ENGINE STREQUAL "QUICKJS")
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
  set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
  add_subdirectory(third_party/quickjs EXCLUDE_FROM_ALL)
  set_target_properties(qjs PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

set(GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
function(embed in name)
  add_custom_command(OUTPUT ${GEN}/${name}.c
    COMMAND ${CMAKE_COMMAND} -DIN=${CMAKE_CURRENT_SOURCE_DIR}/${in} -DOUT=${GEN}/${name}.c -DNAME=${name}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${in} ${CMAKE_CURRENT_SOURCE_DIR}/cmake/embed.cmake VERBATIM)
endfunction()
file(MAKE_DIRECTORY ${GEN})
embed(js/gen/polyfills.js pdftext_polyfills_js)
embed(js/extract.mjs pdftext_extract_mjs)

if(PDFTEXT_ENGINE STREQUAL "V8")
  if(NOT MSVC)
    message(FATAL_ERROR "The V8 engine builds with MSVC only")
  endif()
  add_library(pdftext SHARED src/pdftext_v8.cc ${GEN}/pdftext_polyfills_js.c ${GEN}/pdftext_extract_mjs.c)
  target_compile_features(pdftext PRIVATE cxx_std_20)
  # the build's feature defines (pointer compression, sandbox, ...) from v8-gn.h, as v8-build.yml built the library
  target_compile_definitions(pdftext PRIVATE V8_GN_HEADER)
  target_compile_options(pdftext PRIVATE /Zc:__cplusplus /permissive-)
  target_include_directories(pdftext PRIVATE ${PDFTEXT_V8_DIR}/include)
  target_link_libraries(pdftext PRIVATE ${PDFTEXT_V8_DIR}/lib/v8_monolith.lib winmm dbghelp advapi32 user32 ws2_32 bcrypt ntdll)
else()
  add_library(pdftext SHARED src/pdftext.c ${GEN}/pdftext_polyfills_js.c ${GEN}/pdftext_extract_mjs.c)
  target_link_libraries(pdftext PRIVATE qjs)
endif()
target_include_directories(pdftext PUBLIC include)
set_target_properties(pdftext PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
if(MINGW)
  # No MSYS2 runtime DLLs (libgcc, winpthread): everything static.
  target_link_options(pdftext PRIVATE -static -static-libgcc -Wl,--no-insert-timestamp)
endif()
if(MSVC)
  set_property(TARGET pdftext PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
  if(TARGET qjs)
    set_property(TARGET qjs PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
  endif()
endif()
if(PDFTEXT_MIMALLOC)
  find_package(mimalloc REQUIRED)
  target_compile_definitions(pdftext PRIVATE PDFTEXT_USE_MIMALLOC)
  target_link_libraries(pdftext PRIVATE mimalloc-static)
endif()

if(PDFTEXT_BUILD_CLI)
  add_executable(pdftext_cli tools/pdftext_cli.c)
  target_link_libraries(pdftext_cli PRIVATE pdftext)
  if(MINGW)
    target_link_options(pdftext_cli PRIVATE -static -static-libgcc -Wl,--stack,67108864)
  endif()
  if(MSVC)
    set_property(TARGET pdftext_cli PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
    target_link_options(pdftext_cli PRIVATE /STACK:67108864)
  endif()
endif()
