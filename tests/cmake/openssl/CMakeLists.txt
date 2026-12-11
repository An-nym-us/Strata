# A project that only looks for OpenSSL as the host does, for tests/cmake/OpenSslLookup.cmake.
cmake_minimum_required(VERSION 3.20)
project(strata_openssl_lookup CXX)
include("${CMAKE_CURRENT_LIST_DIR}/../../../cmake/StrataOpenSSL.cmake")
