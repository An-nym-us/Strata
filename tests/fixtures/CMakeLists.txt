# Libraries the loader must refuse, or must find built against other code than what is mounted.
set(out "${CMAKE_BINARY_DIR}/fixtures")
function(strata_fixture name source)
  add_library(fx_${name} SHARED ${source})
  target_include_directories(fx_${name} PRIVATE "${CMAKE_SOURCE_DIR}/include" "${CMAKE_SOURCE_DIR}/apps")
  set_target_properties(fx_${name} PROPERTIES OUTPUT_NAME "${name}" PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${out}" LIBRARY_OUTPUT_DIRECTORY "${out}")
  set_property(GLOBAL APPEND PROPERTY STRATA_FIXTURE_TARGETS fx_${name})
endfunction()
strata_fixture(notanapp NotAnApp.cpp)
strata_fixture(badabi BadAbi.cpp)
strata_fixture(badsig BadSig.cpp)
target_compile_definitions(fx_badsig PRIVATE STRATA_APP_NAME="badsig" STRATA_APP_VERSION="1.0"
  STRATA_APP_DEPENDS="contacts" STRATA_APP_SUMMARY="")
# Built for the interface before this one: a stale library.
strata_fixture(oldabi BadAbi.cpp)
file(STRINGS "${CMAKE_SOURCE_DIR}/include/Strata/Abi.h" abi_line REGEX "#define STRATA_ABI_VERSION")
string(REGEX MATCH "[0-9]+" abi "${abi_line}")
math(EXPR older_abi "${abi} - 1")
target_compile_definitions(fx_oldabi PRIVATE FIXTURE_ABI=${older_abi} FIXTURE_NAME="oldabi")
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
