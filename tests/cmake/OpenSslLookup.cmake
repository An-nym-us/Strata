# Holds cmake/StrataOpenSSL.cmake to its order, through tools/build.bat as tools/test.ps1 builds the host.
#
#   cmake -DROOT=<an OpenSSL 3.2+ folder> -DVCVARS=<vcvars64.bat> -DOUT=<a scratch folder> -P OpenSslLookup.cmake
#
# Each case configures and builds tests/cmake/openssl with an environment of its own, some in a
# folder an earlier case built, and says whether that went as it must. Windows only: there an
# OpenSSL must be named. Prints "<n> checks, <n> failed" and fails when one did.
file(TO_CMAKE_PATH "${ROOT}" Root)
file(TO_NATIVE_PATH "${Root}" RootNative)
file(TO_NATIVE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../tools/build.bat" BuildBat)
file(TO_NATIVE_PATH "${CMAKE_CURRENT_LIST_DIR}/openssl" Project)
file(REMOVE_RECURSE "${OUT}")
set(Checks 0)
set(Failed 0)

# Configures and builds OUT/<Folder> with the environment given after Says (NAME=value, or
# --unset=NAME). bPasses: whether that must go through. Says: a text the output must hold (the
# "Strata: OpenSSL" line, or the message that stops it); line breaks and indents do not count.
function(lookup Case Folder bPasses Says)
  file(TO_NATIVE_PATH "${OUT}/${Folder}" Into)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E env ${ARGN} "STRATA_CMAKE_ARGS=-DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl"
                          "${BuildBat}" "${VCVARS}" "${Project}" "${Into}"
                  RESULT_VARIABLE Code OUTPUT_VARIABLE Out ERROR_VARIABLE Out)
  string(REGEX REPLACE "[ \t\r\n]+" " " Flat "${Out}")
  string(FIND "${Flat}" "${Says}" At)
  set(Wrong "")
  if(bPasses AND NOT Code EQUAL 0)
    set(Wrong "it stopped")
  elseif(NOT bPasses AND Code EQUAL 0)
    set(Wrong "it went through")
  elseif(At EQUAL -1)
    set(Wrong "the output does not say \"${Says}\"")
  elseif(bPasses AND Out MATCHES "Strata: OpenSSL [^\n]*\\\\")
    set(Wrong "the OpenSSL it recorded is written with backslashes")
  endif()
  math(EXPR Count "${Checks} + 1")
  set(Checks ${Count} PARENT_SCOPE)
  if(Wrong)
    math(EXPR Count "${Failed} + 1")
    set(Failed ${Count} PARENT_SCOPE)
    string(REGEX MATCHALL "[^\n]*(Strata|Error)[^\n]*" Seen "${Out}")
    list(JOIN Seen "\n    " Seen)
    message(NOTICE "FAIL ${Case}: ${Wrong}\n    ${Seen}")
  endif()
endfunction()

lookup("OPENSSL_ROOT_DIR written with backslashes is used, and recorded with slashes" named TRUE
       "in ${Root}, found through the environment variable OPENSSL_ROOT_DIR (${Root})" --unset=STRATA_PG_ROOT "OPENSSL_ROOT_DIR=${RootNative}")
lookup("then a folder without OpenSSL, named in the same build folder, stops it: nothing found before is kept" named FALSE
       "no OpenSSL 3.2 or newer with libcrypto was found through the environment variable OPENSSL_ROOT_DIR (${Root}/no-such-folder)"
       --unset=STRATA_PG_ROOT "OPENSSL_ROOT_DIR=${RootNative}\\no-such-folder")
lookup("and the right one named again is used again" named TRUE
       "in ${Root}, found through the environment variable OPENSSL_ROOT_DIR (${Root})" --unset=STRATA_PG_ROOT "OPENSSL_ROOT_DIR=${Root}")
lookup("variables that are set but empty name nothing, so it stops though CMAKE_PREFIX_PATH holds one" empty FALSE
       "Strata: no OpenSSL was named" "OPENSSL_ROOT_DIR=" "STRATA_PG_ROOT=" "CMAKE_PREFIX_PATH=${RootNative}")
lookup("an empty OPENSSL_ROOT_DIR is passed over for STRATA_PG_ROOT" empty TRUE
       "in ${Root}, found through the environment variable STRATA_PG_ROOT (${Root})" "OPENSSL_ROOT_DIR=" "STRATA_PG_ROOT=${RootNative}")

message(NOTICE "${Checks} checks, ${Failed} failed")
if(Failed)
  message(FATAL_ERROR "the OpenSSL lookup does not keep its order")
endif()
