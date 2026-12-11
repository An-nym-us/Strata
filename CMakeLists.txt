cmake_minimum_required(VERSION 3.20)
project(strata CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(MSVC)
  add_compile_options(/W3 /utf-8 /permissive-)
else()
  add_compile_options(-Wall -Wextra)
endif()

# -DSTRATA_FUZZ=ON builds the fuzz programs only (tests/fuzz), everything under AddressSanitizer,
# and the host's own code instrumented for libFuzzer. With cl, configure it as RelWithDebInfo.
option(STRATA_FUZZ "Build the fuzz programs, with AddressSanitizer and libFuzzer" OFF)
if(STRATA_FUZZ)
  if(NOT MSVC)
    message(FATAL_ERROR "STRATA_FUZZ is set up for cl so far")
  endif()
  add_compile_options(/fsanitize=address)
  add_link_options(/INCREMENTAL:NO)
  set(STRATA_FUZZ_FLAGS /fsanitize=fuzzer)
endif()
# The fuzz targets, one per reader of outside text. strata_tests replays their saved inputs.
file(GLOB STRATA_FUZZ_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/fuzz/Fuzz*.cpp")

# Where built app libraries land. The host mounts every library in a folder.
set(STRATA_APPS_OUT "${CMAKE_BINARY_DIR}/apps" CACHE PATH "Output folder for app libraries")
include(cmake/StrataApp.cmake)

# Data files are Odoo's XML, read with pugixml (third_party/pugixml, MIT licence).
add_library(strata_core STATIC src/Registry.cpp src/Env.cpp src/Runtime.cpp src/StoreMemory.cpp src/StorePostgres.cpp src/Json.cpp src/BaseModels.cpp
  src/Data.cpp src/Views.cpp src/Crypto.cpp third_party/pugixml/pugixml.cpp)
target_include_directories(strata_core PRIVATE third_party/nlohmann third_party/pugixml)
target_compile_options(strata_core PRIVATE ${STRATA_FUZZ_FLAGS})

# PostgreSQL storage uses libpq, PostgreSQL's own client library. Point CMake
# at an installation with -DPostgreSQL_ROOT=<folder> if it is not found.
find_package(PostgreSQL QUIET)
if(PostgreSQL_FOUND)
  target_link_libraries(strata_core PUBLIC PostgreSQL::PostgreSQL)
  target_compile_definitions(strata_core PUBLIC STRATA_HAVE_POSTGRES)
  message(STATUS "Strata: PostgreSQL storage through libpq ${PostgreSQL_VERSION_STRING}")
else()
  message(STATUS "Strata: libpq not found, building with in-memory storage only")
endif()
target_include_directories(strata_core PUBLIC include)

# Passwords and tokens use OpenSSL 3.2 or newer (Argon2id). On Windows the PostgreSQL
# package carries one: it is looked for there when PostgreSQL_ROOT is given, or name
# the folder with -DOPENSSL_ROOT_DIR=<folder>. On Linux the system's OpenSSL is used.
if(NOT OPENSSL_ROOT_DIR AND NOT DEFINED ENV{OPENSSL_ROOT_DIR} AND PostgreSQL_ROOT)
  set(OPENSSL_ROOT_DIR "${PostgreSQL_ROOT}")
endif()
find_package(OpenSSL 3.2 REQUIRED COMPONENTS Crypto)
target_link_libraries(strata_core PUBLIC OpenSSL::Crypto)
message(STATUS "Strata: OpenSSL ${OPENSSL_VERSION} for passwords and tokens")
# Programs find OpenSSL's library next to them on Windows: it is copied there.
set(STRATA_OPENSSL_DLLS "")
if(WIN32)
  get_filename_component(openssl_root "${OPENSSL_INCLUDE_DIR}" DIRECTORY)
  file(GLOB STRATA_OPENSSL_DLLS "${openssl_root}/bin/libcrypto-3*.dll")
endif()
function(strata_copy_openssl target)
  foreach(dll ${STRATA_OPENSSL_DLLS})
    add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dll}" "$<TARGET_FILE_DIR:${target}>")
  endforeach()
endfunction()
if(UNIX)
  target_link_libraries(strata_core PUBLIC ${CMAKE_DL_LIBS})
endif()

# The remote interface (JSON over HTTP). It uses two header-only libraries kept
# in third_party/: cpp-httplib and nlohmann/json.
find_package(Threads REQUIRED)
add_library(strata_server STATIC src/Server.cpp)
target_include_directories(strata_server PRIVATE third_party/httplib third_party/nlohmann)
target_link_libraries(strata_server PUBLIC strata_core Threads::Threads)
if(WIN32)
  target_link_libraries(strata_server PUBLIC ws2_32)
endif()
if(MSVC)
  target_compile_options(strata_server PRIVATE /bigobj ${STRATA_FUZZ_FLAGS})
endif()

# Every folder under apps/ with a CMakeLists.txt is an app.
file(GLOB app_dirs LIST_DIRECTORIES true "${CMAKE_SOURCE_DIR}/apps/*")
foreach(dir ${app_dirs})
  if(EXISTS "${dir}/CMakeLists.txt")
    get_filename_component(app_name "${dir}" NAME)
    add_subdirectory("${dir}" "apps_build/${app_name}")
  endif()
endforeach()
get_property(app_targets GLOBAL PROPERTY STRATA_APP_TARGETS)
if(STRATA_FUZZ)
  add_subdirectory(tests/fuzz)
  return()
endif()

add_executable(strata src/Cli.cpp)
target_link_libraries(strata PRIVATE strata_server)
strata_copy_openssl(strata)
if(MSVC)
  target_compile_definitions(strata PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

add_subdirectory(tests/fixtures)
get_property(fixture_targets GLOBAL PROPERTY STRATA_FIXTURE_TARGETS)

enable_testing()
add_executable(strata_tests tests/Tests.cpp tests/fuzz/Harness.cpp ${STRATA_FUZZ_SOURCES})
target_link_libraries(strata_tests PRIVATE strata_server Threads::Threads)
target_include_directories(strata_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps" "${CMAKE_SOURCE_DIR}/src" third_party/nlohmann third_party/pugixml)
if(MSVC)
  target_compile_options(strata_tests PRIVATE /bigobj)
endif()
target_compile_definitions(strata_tests PRIVATE STRATA_APPS_DIR="${STRATA_APPS_OUT}" STRATA_FIXTURES_DIR="${CMAKE_BINARY_DIR}/fixtures" STRATA_LIB_EXT="${CMAKE_SHARED_LIBRARY_SUFFIX}"
  STRATA_FUZZ_DIR="${CMAKE_SOURCE_DIR}/tests/fuzz")
add_dependencies(strata_tests ${fixture_targets})
if(app_targets)
  add_dependencies(strata_tests ${app_targets})
endif()
if(MSVC)
  target_compile_definitions(strata_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()
add_test(NAME strata_tests COMMAND strata_tests)
strata_copy_openssl(strata_tests)

add_executable(strata_bench bench/Bench.cpp)
target_link_libraries(strata_bench PRIVATE strata_core)
target_include_directories(strata_bench PRIVATE "${CMAKE_SOURCE_DIR}/src")
strata_copy_openssl(strata_bench)

# How long things take on a table with millions of rows, in PostgreSQL.
add_executable(strata_bigtable bench/BigTable.cpp)
target_link_libraries(strata_bigtable PRIVATE strata_core)
strata_copy_openssl(strata_bigtable)
if(WIN32)
  target_link_libraries(strata_bigtable PRIVATE psapi)
endif()
