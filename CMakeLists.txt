cmake_minimum_required(VERSION 3.20)
project(strata CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Where built app libraries land. The host mounts every library in a folder.
set(STRATA_APPS_OUT "${CMAKE_BINARY_DIR}/apps" CACHE PATH "Output folder for app libraries")
# Warnings, sanitizers and protections come from the same function the apps use (strata_target_flags).
include(cmake/StrataApp.cmake)

# -DSTRATA_FUZZ=ON builds the fuzz programs only (tests/fuzz): everything under AddressSanitizer through
# strata_target_flags, with its warnings and protections, and the host's own code instrumented for
# libFuzzer as well. With cl, configure it as RelWithDebInfo.
option(STRATA_FUZZ "Build the fuzz programs, with AddressSanitizer and libFuzzer" OFF)
if(STRATA_FUZZ)
  if(NOT MSVC)
    message(FATAL_ERROR "STRATA_FUZZ is set up for cl so far")
  endif()
  # A plain variable over the cache setting, for the host, its apps and the fuzz programs alike.
  set(STRATA_SANITIZE address)
  set(STRATA_FUZZ_FLAGS /fsanitize=fuzzer)
endif()
# The fuzz targets, one per reader of outside text. strata_tests replays their saved inputs.
file(GLOB STRATA_FUZZ_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/fuzz/Fuzz*.cpp")

# Data files are Odoo's XML, read with pugixml (third_party/pugixml, MIT licence).
add_library(strata_core STATIC src/Registry.cpp src/RegistryFields.cpp src/RegistryComputed.cpp src/Names.cpp src/Val.cpp src/Env.cpp src/EnvRead.cpp src/EnvCompute.cpp src/EnvCreate.cpp src/EnvWrite.cpp src/EnvSearch.cpp src/EnvApi.cpp
  src/Runtime.cpp src/Tables.cpp src/Uninstall.cpp src/Apps.cpp src/StoreMemory.cpp src/StorePostgres.cpp src/PostgresSearch.cpp src/Json.cpp src/BaseModels.cpp
  src/Data.cpp src/Texts.cpp src/PythonText.cpp src/Views.cpp src/Crypto.cpp src/Access.cpp src/AccessPlan.cpp src/AccessCompanies.cpp src/Settings.cpp src/Auth.cpp src/TwoFactor.cpp src/Passkeys.cpp src/Agents.cpp src/Sheets.cpp third_party/pugixml/pugixml.cpp
  third_party/miniz/miniz.c)
# The base app's words in other languages travel inside the host, as an app's do inside its library.
file(GLOB STRATA_BASE_TEXTS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/i18n/*.po")
strata_pack_files("${CMAKE_BINARY_DIR}/base_files.cpp" "${CMAKE_SOURCE_DIR}/src" "" "${STRATA_BASE_TEXTS}" StrataBaseFiles)
target_sources(strata_core PRIVATE "${CMAKE_BINARY_DIR}/base_files.cpp")
target_include_directories(strata_core SYSTEM PRIVATE third_party/nlohmann third_party/pugixml third_party/miniz)
# Excel workbooks are zip files, opened with miniz (third_party/miniz, MIT licence), built as C++ like the rest (two words changed for it).
set_source_files_properties(third_party/miniz/miniz.c PROPERTIES LANGUAGE CXX)
# Others' code is built as they ship it: its warnings are theirs, and -Wno-... after -Weverything quiets them.
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
  set_source_files_properties(third_party/pugixml/pugixml.cpp PROPERTIES COMPILE_OPTIONS "/W3;/wd6054;/wd6326;/wd28182")
  set_source_files_properties(third_party/miniz/miniz.c PROPERTIES COMPILE_OPTIONS "/W3;/wd4548;/wd6386;/wd28182") # 4548: its assert macro; 6386: its PNG writer, which nothing here calls; 28182: an output that is empty when there is nowhere to put it
else()
  set_source_files_properties(third_party/pugixml/pugixml.cpp PROPERTIES COMPILE_OPTIONS "-w")
  set_source_files_properties(third_party/miniz/miniz.c PROPERTIES COMPILE_OPTIONS "-w")
endif()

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

# Passwords and tokens use OpenSSL 3.2 or newer; cmake/StrataOpenSSL.cmake says where it is looked for.
include(cmake/StrataOpenSSL.cmake)
target_link_libraries(strata_core PUBLIC OpenSSL::Crypto)
if(UNIX)
  target_link_libraries(strata_core PUBLIC ${CMAKE_DL_LIBS})
endif()

# The remote interface (JSON over HTTP). It uses two header-only libraries kept
# in third_party/: cpp-httplib and nlohmann/json.
find_package(Threads REQUIRED)
add_library(strata_server STATIC src/Server.cpp src/ServerRequest.cpp src/ServerInput.cpp src/ServerOutput.cpp src/ServerDescribe.cpp src/ServerActions.cpp src/ServerMenus.cpp
  src/ServerRpc.cpp src/ServerMcp.cpp src/Session.cpp src/Exchange.cpp src/Certificate.cpp)
target_include_directories(strata_server SYSTEM PRIVATE third_party/httplib third_party/nlohmann)
target_link_libraries(strata_server PUBLIC strata_core strata_openssl_ssl Threads::Threads)
target_compile_definitions(strata_server PRIVATE CPPHTTPLIB_OPENSSL_SUPPORT)
if(WIN32)
  target_link_libraries(strata_server PUBLIC ws2_32 crypt32)
endif()
if(MSVC)
  target_compile_options(strata_server PRIVATE /bigobj)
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
  foreach(target strata_core strata_server)
    strata_target_flags(${target})
    target_compile_options(${target} PRIVATE ${STRATA_FUZZ_FLAGS})
  endforeach()
  add_subdirectory(tests/fuzz)
  return()
endif()

add_executable(strata src/Cli.cpp)
target_link_libraries(strata PRIVATE strata_server)
strata_copy_beside(strata ${STRATA_OPENSSL_DLLS})

add_subdirectory(tests/fixtures)
get_property(fixture_targets GLOBAL PROPERTY STRATA_FIXTURE_TARGETS)

enable_testing()
# One file per area; tools/tests.mjs runs each test alone, many at a time.
file(GLOB STRATA_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/*.cpp")
add_executable(strata_tests ${STRATA_TEST_SOURCES} tests/fuzz/Harness.cpp ${STRATA_FUZZ_SOURCES})
target_precompile_headers(strata_tests PRIVATE tests/Harness.h)
target_link_libraries(strata_tests PRIVATE strata_server Threads::Threads)
target_include_directories(strata_tests PRIVATE "${CMAKE_SOURCE_DIR}/apps" "${CMAKE_SOURCE_DIR}/src")
target_include_directories(strata_tests SYSTEM PRIVATE third_party/nlohmann third_party/pugixml third_party/miniz)
if(MSVC)
  target_compile_options(strata_tests PRIVATE /bigobj)
endif()
target_compile_definitions(strata_tests PRIVATE STRATA_SOURCE_DIR="${CMAKE_SOURCE_DIR}" STRATA_APPS_DIR="${STRATA_APPS_OUT}" STRATA_FIXTURES_DIR="${CMAKE_BINARY_DIR}/fixtures" STRATA_LIB_EXT="${CMAKE_SHARED_LIBRARY_SUFFIX}"
  STRATA_FUZZ_DIR="${CMAKE_SOURCE_DIR}/tests/fuzz")
add_dependencies(strata_tests ${fixture_targets})
if(app_targets)
  add_dependencies(strata_tests ${app_targets})
endif()
add_test(NAME strata_tests COMMAND strata_tests)
strata_copy_beside(strata_tests ${STRATA_OPENSSL_DLLS})

add_executable(strata_bench bench/Bench.cpp)
target_link_libraries(strata_bench PRIVATE strata_core)
target_include_directories(strata_bench PRIVATE "${CMAKE_SOURCE_DIR}/src")
strata_copy_beside(strata_bench ${STRATA_OPENSSL_DLLS})

# How long things take on a table with millions of rows, in PostgreSQL.
add_executable(strata_bigtable bench/BigTable.cpp)
target_link_libraries(strata_bigtable PRIVATE strata_core)
target_include_directories(strata_bigtable PRIVATE "${CMAKE_SOURCE_DIR}/src")
strata_copy_beside(strata_bigtable ${STRATA_OPENSSL_DLLS})
if(WIN32)
  target_link_libraries(strata_bigtable PRIVATE psapi)
endif()

# What an app's own code costs on records already loaded; bench/odoo/bench_ops.py is the same in Odoo.
add_executable(strata_ops bench/Ops.cpp)
target_link_libraries(strata_ops PRIVATE strata_core)
target_include_directories(strata_ops PRIVATE "${CMAKE_SOURCE_DIR}/src")
strata_copy_beside(strata_ops ${STRATA_OPENSSL_DLLS})

foreach(target strata_core strata_server strata strata_tests strata_bench strata_bigtable strata_ops)
  strata_target_flags(${target})
endforeach()
