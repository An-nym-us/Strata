# Libraries the loader must refuse, or must find built against other code than what is mounted.
set(out "${CMAKE_BINARY_DIR}/fixtures")
function(strata_fixture name source)
  add_library(fx_${name} SHARED ${source})
  target_include_directories(fx_${name} PRIVATE "${CMAKE_SOURCE_DIR}/include" "${CMAKE_SOURCE_DIR}/apps")
  set_target_properties(fx_${name} PROPERTIES OUTPUT_NAME "${name}" PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${out}" LIBRARY_OUTPUT_DIRECTORY "${out}")
  strata_target_flags(fx_${name} ${ARGN})
  set_property(GLOBAL APPEND PROPERTY STRATA_FIXTURE_TARGETS fx_${name})
endfunction()
strata_fixture(notanapp NotAnApp.cpp)
strata_fixture(badabi BadAbi.cpp)
strata_fixture(badsig BadSig.cpp)
target_compile_definitions(fx_badsig PRIVATE STRATA_APP_NAME="badsig" STRATA_APP_VERSION="1.0"
  STRATA_APP_DEPENDS="contacts" STRATA_APP_SUMMARY="")
# Built for the interface before the oldest one still taken: a stale library.
strata_fixture(oldabi BadAbi.cpp)
file(STRINGS "${CMAKE_SOURCE_DIR}/include/Strata/Abi.h" abi_line REGEX "#define STRATA_ABI_OLDEST")
string(REGEX MATCH "[0-9]+" abi "${abi_line}")
math(EXPR older_abi "${abi} - 1")
target_compile_definitions(fx_oldabi PRIVATE FIXTURE_ABI=${older_abi} FIXTURE_NAME="oldabi")
# An app for each interface that is still taken, built with the headers of that day and no others
# (tests/released/<number>, made by node tools/interface.mjs --release).
file(GLOB released CONFIGURE_DEPENDS RELATIVE "${CMAKE_SOURCE_DIR}/tests/released" "${CMAKE_SOURCE_DIR}/tests/released/*")
foreach(number ${released})
  set(headers "${CMAKE_CURRENT_BINARY_DIR}/released-${number}")
  file(ARCHIVE_EXTRACT INPUT "${CMAKE_SOURCE_DIR}/tests/released/${number}/headers.tar.gz" DESTINATION "${headers}")
  add_library(fx_released-${number} SHARED "${CMAKE_SOURCE_DIR}/tests/released/${number}/App.cpp")
  target_include_directories(fx_released-${number} SYSTEM PRIVATE "${headers}")
  set_target_properties(fx_released-${number} PROPERTIES OUTPUT_NAME "released-${number}" PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${out}" LIBRARY_OUTPUT_DIRECTORY "${out}")
  strata_target_flags(fx_released-${number})
  target_compile_definitions(fx_released-${number} PRIVATE STRATA_APP_NAME="kept" STRATA_APP_VERSION="1.0"
    STRATA_APP_DEPENDS="" STRATA_APP_SUMMARY="An app of an earlier interface")
  set_property(GLOBAL APPEND PROPERTY STRATA_FIXTURE_TARGETS fx_released-${number})
endforeach()
# Built against contacts 0.9 (another major version), against contacts 1.0 with other
# headers, and needing a contacts newer than the one there is.
foreach(fixture "stalemajor|contacts @0.9:00000000000000aa" "staleheaders|contacts @1.0:00000000000000bb" "needsnewer|contacts 1.5")
  string(REPLACE "|" ";" parts "${fixture}")
  list(GET parts 0 name)
  list(GET parts 1 depends)
  strata_fixture(${name} Dependent.cpp)
  target_compile_definitions(fx_${name} PRIVATE STRATA_APP_NAME="${name}" STRATA_APP_VERSION="1.0"
    STRATA_APP_DEPENDS="${depends}" STRATA_APP_SUMMARY="")
endforeach()
# One app at five versions, each a file of its own as a new version is put beside an old one: Grown.cpp
# says what each has. One that needs it, at two versions. And one built without protections.
foreach(step 1 2 3 4 5)
  math(EXPR minor "${step} - 1")
  strata_fixture(grown-1.${minor} Grown.cpp)
  target_compile_definitions(fx_grown-1.${minor} PRIVATE FIXTURE_STEP=${step} STRATA_APP_NAME="grown" STRATA_APP_VERSION="1.${minor}"
    STRATA_APP_DEPENDS="" STRATA_APP_SUMMARY="An app that grows")
endforeach()
foreach(minor 0 1)
  strata_fixture(leaf-1.${minor} Dependent.cpp)
  target_compile_definitions(fx_leaf-1.${minor} PRIVATE STRATA_APP_NAME="leaf" STRATA_APP_VERSION="1.${minor}"
    STRATA_APP_DEPENDS="grown" STRATA_APP_SUMMARY="")
endforeach()
strata_fixture(weak Dependent.cpp PROTECT none)
target_compile_definitions(fx_weak PRIVATE STRATA_APP_NAME="weak" STRATA_APP_VERSION="1.0" STRATA_APP_DEPENDS="contacts" STRATA_APP_SUMMARY="")

# A program that breaks one safety rule on purpose, so the checks can see the protections and the
# sanitizers stop it (tools/check.mjs: protect, sanitize). Its twin is built with no protection at
# all: every mark the check looks for must be missing there and every rule must go through, or the
# mark or the probe does not tell a protected build from an unprotected one.
foreach(probe strata_probe strata_probe_bare)
  add_executable(${probe} Probe.cpp)
  set_target_properties(${probe} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${out}")
  set_property(GLOBAL APPEND PROPERTY STRATA_FIXTURE_TARGETS ${probe})
endforeach()
strata_target_flags(strata_probe)
strata_target_flags(strata_probe_bare PROTECT none)
