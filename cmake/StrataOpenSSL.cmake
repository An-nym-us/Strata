# Finds the OpenSSL the host links (3.2 or newer for Argon2id; only its libcrypto) and records which one it used.
#
# Included by CMakeLists.txt. It is looked for in the first place of these that is given (an
# environment variable that is set but empty is not given):
#   1. -DOPENSSL_ROOT_DIR=<folder>, or the environment variable OPENSSL_ROOT_DIR
#   2. -DPostgreSQL_ROOT=<folder>: the PostgreSQL package for Windows carries one
#   3. the environment variable STRATA_PG_ROOT (the same folder, as tools/test.ps1 names it)
#   4. the system's own OpenSSL (Linux)
# None found stops the configure step: there is no build without it, so no password test is
# ever skipped. The search runs again at every configure, so a build folder never keeps an
# OpenSSL found earlier once another is named (a security update, ROADMAP problem 9).
# Afterwards: OpenSSL::Crypto, STRATA_OPENSSL (the one used, which tools/test.ps1 prints) and
# strata_copy_openssl(<target>). tests/cmake/OpenSslLookup.cmake holds it to this order.
set(strata_openssl_ways "Name one in one of these ways (the first given is used):\n  1. -DOPENSSL_ROOT_DIR=<folder>, or the environment variable OPENSSL_ROOT_DIR\n  2. -DPostgreSQL_ROOT=<folder> (the PostgreSQL package for Windows carries one)\n  3. the environment variable STRATA_PG_ROOT\n  4. the system's OpenSSL (Linux only)")
if(OPENSSL_ROOT_DIR)
  set(strata_openssl_way "-DOPENSSL_ROOT_DIR")
elseif(NOT "$ENV{OPENSSL_ROOT_DIR}" STREQUAL "")
  set(OPENSSL_ROOT_DIR "$ENV{OPENSSL_ROOT_DIR}")
  set(strata_openssl_way "the environment variable OPENSSL_ROOT_DIR")
elseif(PostgreSQL_ROOT)
  set(OPENSSL_ROOT_DIR "${PostgreSQL_ROOT}")
  set(strata_openssl_way "-DPostgreSQL_ROOT")
elseif(NOT "$ENV{STRATA_PG_ROOT}" STREQUAL "")
  set(OPENSSL_ROOT_DIR "$ENV{STRATA_PG_ROOT}")
  set(strata_openssl_way "the environment variable STRATA_PG_ROOT")
elseif(NOT WIN32)
  set(strata_openssl_way "the system's OpenSSL")
else()
  message(FATAL_ERROR "Strata: no OpenSSL was named, and Strata needs OpenSSL 3.2 or newer for passwords.\n${strata_openssl_ways}")
endif()
if(OPENSSL_ROOT_DIR)
  file(TO_CMAKE_PATH "${OPENSSL_ROOT_DIR}" OPENSSL_ROOT_DIR)
  string(APPEND strata_openssl_way " (${OPENSSL_ROOT_DIR})")
endif()
# What FindOpenSSL keeps in the cache (the names differ between compilers): forgotten, so it looks again.
foreach(kept OPENSSL_INCLUDE_DIR OPENSSL_CRYPTO_LIBRARY OPENSSL_SSL_LIBRARY LIB_EAY LIB_EAY_DEBUG LIB_EAY_RELEASE SSL_EAY SSL_EAY_DEBUG SSL_EAY_RELEASE)
  unset(${kept} CACHE)
endforeach()
find_package(OpenSSL 3.2 COMPONENTS Crypto)
if(NOT OPENSSL_FOUND OR NOT OPENSSL_CRYPTO_LIBRARY)
  set(strata_openssl_seen "")
  if(OPENSSL_VERSION)
    set(strata_openssl_seen ": the one there is ${OPENSSL_VERSION}")
  endif()
  message(FATAL_ERROR "Strata: no OpenSSL 3.2 or newer with libcrypto was found through ${strata_openssl_way}${strata_openssl_seen}.\n${strata_openssl_ways}")
endif()
get_filename_component(openssl_root "${OPENSSL_INCLUDE_DIR}" DIRECTORY)
set(STRATA_OPENSSL "OpenSSL ${OPENSSL_VERSION} in ${openssl_root}, found through ${strata_openssl_way}" CACHE INTERNAL "The OpenSSL this build uses")
message(STATUS "Strata: ${STRATA_OPENSSL}")

# Programs find OpenSSL's library next to them on Windows: it is copied there.
set(STRATA_OPENSSL_DLLS "")
if(WIN32)
  file(GLOB STRATA_OPENSSL_DLLS "${openssl_root}/bin/libcrypto-3*.dll")
endif()
function(strata_copy_openssl target)
  foreach(dll ${STRATA_OPENSSL_DLLS})
    add_custom_command(TARGET ${target} POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dll}" "$<TARGET_FILE_DIR:${target}>")
  endforeach()
endfunction()
