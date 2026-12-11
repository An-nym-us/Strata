# Libraries the loader must refuse.
set(out "${CMAKE_BINARY_DIR}/fixtures")
function(strata_fixture name source)
  add_library(fx_${name} SHARED ${source})
  target_include_directories(fx_${name} PRIVATE "${CMAKE_SOURCE_DIR}/include" "${CMAKE_SOURCE_DIR}/apps")
  set_target_properties(fx_${name} PROPERTIES OUTPUT_NAME "${name}" PREFIX ""
    RUNTIME_OUTPUT_DIRECTORY "${out}" LIBRARY_OUTPUT_DIRECTORY "${out}")
  strata_target_flags(fx_${name})
  set_property(GLOBAL APPEND PROPERTY STRATA_FIXTURE_TARGETS fx_${name})
endfunction()
strata_fixture(notanapp NotAnApp.cpp)
strata_fixture(badabi BadAbi.cpp)
strata_fixture(badsig BadSig.cpp)
target_compile_definitions(fx_badsig PRIVATE STRATA_APP_NAME="badsig" STRATA_APP_VERSION="1.0"
  STRATA_APP_DEPENDS="contacts" STRATA_APP_SUMMARY="")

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
