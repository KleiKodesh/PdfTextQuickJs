cmake_minimum_required(VERSION 3.20)
project(PdfTextQuickJs C)

# PdfTextQuickJs: pdftext.dll = QuickJS (quickjs-ng, third_party/quickjs) + src/pdftext.c + the JS that is
# compiled in (js/gen/polyfills.js, js/extract.mjs). pdf.js itself is not included: the host passes its files.
option(PDFTEXT_MIMALLOC "Allocate QuickJS memory with mimalloc (static)" OFF)
option(PDFTEXT_BUILD_CLI "Build pdftext_cli (test harness)" ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(QJS_BUILD_LIBC OFF CACHE BOOL "" FORCE)
set(QJS_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
add_subdirectory(third_party/quickjs EXCLUDE_FROM_ALL)
set_target_properties(qjs PROPERTIES POSITION_INDEPENDENT_CODE ON)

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

add_library(pdftext SHARED src/pdftext.c ${GEN}/pdftext_polyfills_js.c ${GEN}/pdftext_extract_mjs.c)
target_include_directories(pdftext PUBLIC include)
target_link_libraries(pdftext PRIVATE qjs)
set_target_properties(pdftext PROPERTIES PREFIX "" C_VISIBILITY_PRESET hidden)
if(MINGW)
  # No MSYS2 runtime DLLs (libgcc, winpthread): everything static.
  target_link_options(pdftext PRIVATE -static -static-libgcc -Wl,--no-insert-timestamp)
endif()
if(MSVC)
  set_property(TARGET pdftext qjs PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")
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
endif()
