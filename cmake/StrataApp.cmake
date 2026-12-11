# strata_add_app(): builds the app in the current folder as a mountable library.
#
# It reads app.json (name, version, summary, depends, data) and compiles every
# .cpp in the folder. The data files app.json lists and every i18n/<language>.po
# are packed into the library, so an app stays one file to hand around. The same folder also builds on its own, with any compiler:
#   cmake -S apps/<name> -B <build dir> -DSTRATA_ROOT=<path to strata>
set(STRATA_SDK_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/../include" CACHE INTERNAL "")
include(CheckCXXSourceCompiles)

# The switches every Strata build shares, the host's and each app's alike, so the two cannot drift
# apart. Each is set with -D when a build folder is made:
#   STRATA_SANITIZE            the sanitizers to build with, empty for none: address (cl, clang-cl, gcc,
#                              clang), undefined (gcc, clang; clang-cl only as address;undefined), thread
#                              (gcc, clang). A sanitizer build stops at the first report. With cl or
#                              clang-cl use RelWithDebInfo.
#   STRATA_PROTECT             the compiler and linker protections: all (the default), none, or a list
#                              of guard ehcont cet stack sdl aslr stl (what each is: strata_target_flags)
#   STRATA_WARNINGS_AS_ERRORS  ON: a compiler warning stops the build. ON in the host's own build (its
#                              programs and the sample apps built with it). For an app built on its own
#                              it is OFF until the owner answers whether a warning should stop an app
#                              author's build (ROADMAP.md, "Night 1: blocked"): the warnings show, the
#                              build goes on. An app may set it either way above strata_add_app().
set(STRATA_SANITIZE "" CACHE STRING "Sanitizers: address, undefined, thread (a list), or empty")
set(STRATA_PROTECT "all" CACHE STRING "Protections: all, none, or a list of guard ehcont cet stack sdl aslr stl")
if(PROJECT_NAME STREQUAL "strata")
  option(STRATA_WARNINGS_AS_ERRORS "A compiler warning stops the build" ON)
else()
  option(STRATA_WARNINGS_AS_ERRORS "A compiler warning stops the build" OFF)
endif()

# Copies files next to a target's output after it is built: what a program loads at start
# (OpenSSL's library, a sanitizer's runtime) is found there on Windows.
function(strata_copy_beside target)
  foreach(file ${ARGN})
    add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${file}" "$<TARGET_FILE_DIR:${target}>")
  endforeach()
endfunction()

# Gives a target the warning level, sanitizers and protections the switches above ask for;
# `PROTECT <list>` replaces STRATA_PROTECT for this target alone (the checks' unprotected probe).
# Windows (cl and clang-cl), each protection by its name in STRATA_PROTECT:
#   guard   control-flow guard: a call through a pointer must land on a function start (/guard:cf; needs aslr)
#   ehcont  only listed places may be returned to from an exception (/guard:ehcont; needs guard)
#   cet     the processor's shadow stack checks every return (/CETCOMPAT)
#   stack   a stack buffer overrun is caught before the function returns (/GS)
#   sdl     unsafe C functions and uninitialised reads refused; with cl also a deleted pointer
#           spoiled, and stack turned on with it (/sdl). clang-cl ignores /sdl without a word, so
#           it gets the refusals as errors and has nothing for the pointer.
#   aslr    loaded at a random address, data never run as code (/DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT)
#   stl     the standard library checks indexes and sizes (_MSVC_STL_HARDENING, or
#           _CONTAINER_DEBUG_LEVEL on toolsets before 14.44)
# On Windows a name left out is switched off, also where the compiler would have it on by itself
# (/GS-, /DYNAMICBASE:NO ...), so `none` is really none and each protection can be measured alone.
# Linux (gcc and clang), the same names: guard and cet -fcf-protection; stack -fstack-protector-strong
# -fstack-clash-protection; sdl -D_FORTIFY_SOURCE=3; aslr PIE, full RELRO, no executable stack;
# stl _GLIBCXX_ASSERTIONS and libc++'s fast hardening mode; ehcont has none.
function(strata_target_flags target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "" "" "PROTECT")
  get_target_property(type ${target} TYPE)
  set(linked FALSE)
  if(type STREQUAL "EXECUTABLE" OR type STREQUAL "SHARED_LIBRARY" OR type STREQUAL "MODULE_LIBRARY")
    set(linked TRUE)
  endif()
  set(protect ${STRATA_PROTECT})
  if(DEFINED arg_PROTECT)
    set(protect ${arg_PROTECT})
  endif()
  if(protect STREQUAL "all")
    set(protect guard ehcont cet stack sdl aslr stl)
  elseif(protect STREQUAL "none")
    set(protect "")
  endif()
  set(compile "")
  set(link "")
  set(defines "")

  if(MSVC)
    list(APPEND compile /W3 /utf-8 /permissive-)
    if(STRATA_WARNINGS_AS_ERRORS)
      list(APPEND compile /WX)
    endif()
    if("guard" IN_LIST protect)
      # Windows checks the calls only in a file it may load at a random address: built without
      # aslr, strata_probe's call into the middle of a function went through (2026-12-10).
      if(NOT "aslr" IN_LIST protect)
        message(FATAL_ERROR "Strata: the protection guard needs aslr beside it")
      endif()
      list(APPEND compile /guard:cf)
      list(APPEND link /guard:cf)
    endif()
    if("ehcont" IN_LIST protect)
      # Alone it marks the file as guarded without guarding the calls, and strata_tests and
      # strata_bench were stopped (0xC0000409) before main when built that way (2026-12-10).
      if(NOT "guard" IN_LIST protect)
        message(FATAL_ERROR "Strata: the protection ehcont needs guard beside it")
      endif()
      list(APPEND compile /guard:ehcont)
      list(APPEND link /guard:ehcont)
    endif()
    if("cet" IN_LIST protect)
      list(APPEND link /CETCOMPAT)
    endif()
    if("stack" IN_LIST protect)
      list(APPEND compile /GS)
    elseif(NOT "sdl" IN_LIST protect OR CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      # cl's /sdl brings /GS with it and overrides /GS- (warning D9025).
      list(APPEND compile /GS-)
    endif()
    if("sdl" IN_LIST protect)
      if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        set(sdl -Werror=deprecated-declarations -Werror=uninitialized)
      else()
        set(sdl /sdl)
      endif()
      # Proven when the build folder is made: an unsafe C function must be refused, or the
      # switch does nothing with this compiler (clang-cl takes /sdl and drops it).
      list(JOIN sdl " " CMAKE_REQUIRED_FLAGS)
      check_cxx_source_compiles("#include <cstring>\nint main() { char Buffer[4]; std::strcpy(Buffer, \"a\"); return Buffer[0]; }" STRATA_SDL_LETS_STRCPY_THROUGH)
      unset(CMAKE_REQUIRED_FLAGS)
      if(STRATA_SDL_LETS_STRCPY_THROUGH)
        message(FATAL_ERROR "Strata: the protection sdl (${sdl}) does not refuse strcpy with ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
      endif()
      list(APPEND compile ${sdl})
    endif()
    if("aslr" IN_LIST protect)
      list(APPEND link /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT)
    else()
      list(APPEND link /DYNAMICBASE:NO /HIGHENTROPYVA:NO /NXCOMPAT:NO)
    endif()
    if("stl" IN_LIST protect)
      # Toolset 14.44 renamed the switch and refuses the old name; 14.38 knows only the old one.
      check_cxx_source_compiles("#include <yvals.h>\n#ifndef _MSVC_STL_HARDENING\n#error before 14.44\n#endif\nint main() { return 0; }" STRATA_STL_HAS_HARDENING)
      if(STRATA_STL_HAS_HARDENING)
        list(APPEND defines _MSVC_STL_HARDENING=1)
      else()
        list(APPEND defines _CONTAINER_DEBUG_LEVEL=1)
      endif()
    endif()
  else()
    list(APPEND compile -Wall -Wextra)
    if(STRATA_WARNINGS_AS_ERRORS)
      list(APPEND compile -Werror)
    endif()
    set(branches "")
    if("guard" IN_LIST protect)
      list(APPEND branches branch)
    endif()
    if("cet" IN_LIST protect)
      list(APPEND branches return)
    endif()
    if(branches AND CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64|amd64")
      list(LENGTH branches count)
      if(count EQUAL 2)
        set(branches full)
      endif()
      list(APPEND compile -fcf-protection=${branches})
    endif()
    if("stack" IN_LIST protect)
      list(APPEND compile -fstack-protector-strong -fstack-clash-protection)
    endif()
    if("sdl" IN_LIST protect)
      # The C library's checked functions need the optimizer; without it the compiler warns.
      list(APPEND compile $<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE> $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=3>)
    endif()
    if("aslr" IN_LIST protect)
      set_target_properties(${target} PROPERTIES POSITION_INDEPENDENT_CODE ON)
      if(type STREQUAL "EXECUTABLE")
        list(APPEND link -pie)
      endif()
      list(APPEND link -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack)
    endif()
    if("stl" IN_LIST protect)
      list(APPEND defines _GLIBCXX_ASSERTIONS _LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST)
    endif()
  endif()

  if(STRATA_SANITIZE)
    set(clang_cl FALSE)
    if(MSVC AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
      set(clang_cl TRUE)
    endif()
    if(MSVC AND CMAKE_BUILD_TYPE STREQUAL "Debug")
      message(FATAL_ERROR "Strata: a sanitizer build with ${CMAKE_CXX_COMPILER_ID} needs RelWithDebInfo (AddressSanitizer does not mix with /RTC1)")
    endif()
    if(MSVC AND NOT clang_cl)
      if(NOT STRATA_SANITIZE STREQUAL "address")
        message(FATAL_ERROR "Strata: cl has only the address sanitizer; '${STRATA_SANITIZE}' needs clang-cl")
      endif()
      # cl names the runtime in every object file; the linker finds it by itself.
      list(APPEND compile /fsanitize=address)
    else()
      list(JOIN STRATA_SANITIZE "," kinds)
      list(APPEND compile -fsanitize=${kinds} -fno-sanitize-recover=all)
      if(NOT MSVC)
        list(APPEND compile -fno-omit-frame-pointer)
        list(APPEND link -fsanitize=${kinds})
      endif()
    endif()
    if(WIN32)
      if(NOT "address" IN_LIST STRATA_SANITIZE)
        # clang-cl's undefined-behaviour runtime on its own is built for the static C runtime only.
        message(FATAL_ERROR "Strata: on Windows a sanitizer build needs address (with clang-cl: address;undefined)")
      endif()
      # The runtime: cl keeps it beside itself, clang-cl in its resource folder.
      get_filename_component(bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
      file(GLOB libs LIST_DIRECTORIES true "${bin}/../lib/clang/*/lib/windows")
      file(GLOB runtime "${bin}/clang_rt.asan_dynamic-x86_64.dll" "${libs}/clang_rt.asan_dynamic-x86_64.dll")
      if(NOT runtime)
        message(FATAL_ERROR "Strata: the address sanitizer's runtime was not found beside ${CMAKE_CXX_COMPILER}")
      endif()
      list(GET runtime 0 runtime)
      list(APPEND link /INCREMENTAL:NO)
      if(clang_cl)
        # CMake calls the linker itself for clang-cl, so the runtime is named here the way the clang-cl
        # driver names it, for programs and libraries alike (the undefined-behaviour checks are inside it).
        list(APPEND link "${libs}/clang_rt.asan_dynamic-x86_64.lib" /include:__asan_seh_interceptor "/wholearchive:${libs}/clang_rt.asan_dynamic_runtime_thunk-x86_64.lib")
        # clang-cl 22 at /O2 breaks C++'s `throw;` inside `catch (...)` when it prepares the
        # use-after-return check (a plain program that rethrows crashes in VCRUNTIME140). That check
        # is off at run time on Windows unless asked for, so nothing is lost by leaving it out.
        list(APPEND compile -fsanitize-address-use-after-return=never)
      endif()
      if(type STREQUAL "EXECUTABLE")
        strata_copy_beside(${target} "${runtime}")
      endif()
    endif()
  endif()

  target_compile_options(${target} PRIVATE ${compile})
  target_compile_definitions(${target} PRIVATE ${defines})
  if(linked)
    target_link_options(${target} PRIVATE ${link})
  endif()
endfunction()

# Writes the source file that holds an app's data and language files.
function(strata_pack_files out dir data texts)
  set(arrays "")
  set(calls "")
  set(index 0)
  foreach(kind data texts)
    foreach(item ${${kind}})
      if(kind STREQUAL "data")
        set(path "${dir}/${item}")
        set(label "${item}")
        set(call "Data")
      else()
        set(path "${item}")
        get_filename_component(label "${item}" NAME_WE)
        set(call "Texts")
      endif()
      if(NOT EXISTS "${path}")
        message(FATAL_ERROR "app.json lists the data file '${item}', which is not in ${dir}")
      endif()
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
      file(READ "${path}" hex HEX)
      string(REGEX REPLACE "(................................................................)" "\\1\n" hex "${hex}")
      string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
      string(APPEND arrays "const unsigned char File${index}[] = {\n${bytes}0};\n")
      string(APPEND calls "\tApp.${call}(\"${label}\", std::string_view(reinterpret_cast<const char*>(File${index}), sizeof(File${index}) - 1));\n")
      math(EXPR index "${index} + 1")
    endforeach()
  endforeach()
  set(text "// Written by the build (cmake/StrataApp.cmake): the files that travel inside this app.\n#include <Strata/Sdk.h>\n\nnamespace\n{\n${arrays}} // namespace\n\nvoid StrataAppFiles([[maybe_unused]] ::Strata::FApp& App)\n{\n${calls}}\n")
  if(EXISTS "${out}")
    file(READ "${out}" had)
  else()
    set(had "")
  endif()
  if(NOT had STREQUAL text)
    file(WRITE "${out}" "${text}")
  endif()
endfunction()

function(strata_add_app)
  set(dir "${CMAKE_CURRENT_SOURCE_DIR}")
  file(READ "${dir}/app.json" json)
  string(JSON name GET "${json}" name)
  string(JSON version ERROR_VARIABLE err GET "${json}" version)
  if(err)
    set(version "1.0")
  endif()
  string(JSON summary ERROR_VARIABLE err GET "${json}" summary)
  if(err)
    set(summary "")
  endif()
  set(deps "")
  string(JSON ndeps ERROR_VARIABLE err LENGTH "${json}" depends)
  if(NOT err AND ndeps GREATER 0)
    math(EXPR last "${ndeps} - 1")
    foreach(i RANGE ${last})
      string(JSON dep GET "${json}" depends ${i})
      list(APPEND deps "${dep}")
    endforeach()
  endif()
  list(JOIN deps "," deps_csv)

  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${dir}/app.json")
  set(data "")
  string(JSON ndata ERROR_VARIABLE err LENGTH "${json}" data)
  if(NOT err AND ndata GREATER 0)
    math(EXPR last "${ndata} - 1")
    foreach(i RANGE ${last})
      string(JSON item GET "${json}" data ${i})
      list(APPEND data "${item}")
    endforeach()
  endif()
  file(GLOB texts CONFIGURE_DEPENDS "${dir}/i18n/*.po")
  set(packed "${CMAKE_CURRENT_BINARY_DIR}/${name}_files.cpp")
  strata_pack_files("${packed}" "${dir}" "${data}" "${texts}")

  file(GLOB sources CONFIGURE_DEPENDS "${dir}/*.cpp")
  set(target "app_${name}")
  add_library(${target} SHARED ${sources} "${packed}")
  if(NOT STRATA_APPS_OUT)
    set(STRATA_APPS_OUT "${CMAKE_BINARY_DIR}/apps")
  endif()
  set_target_properties(${target} PROPERTIES
    OUTPUT_NAME "${name}" PREFIX ""
    CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_VISIBILITY_PRESET hidden
    RUNTIME_OUTPUT_DIRECTORY "${STRATA_APPS_OUT}"
    LIBRARY_OUTPUT_DIRECTORY "${STRATA_APPS_OUT}")
  foreach(cfg DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set_target_properties(${target} PROPERTIES
      RUNTIME_OUTPUT_DIRECTORY_${cfg} "${STRATA_APPS_OUT}"
      LIBRARY_OUTPUT_DIRECTORY_${cfg} "${STRATA_APPS_OUT}")
  endforeach()
  # An app needs only the SDK headers: it does not link against the host.
  target_include_directories(${target} PRIVATE "${STRATA_SDK_INCLUDE}" "${dir}/..")
  target_compile_definitions(${target} PRIVATE
    STRATA_APP_NAME="${name}" STRATA_APP_VERSION="${version}"
    STRATA_APP_DEPENDS="${deps_csv}" STRATA_APP_SUMMARY="${summary}")
  strata_target_flags(${target})
  set_property(GLOBAL APPEND PROPERTY STRATA_APP_TARGETS ${target})
endfunction()
