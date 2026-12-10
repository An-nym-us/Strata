# strata_add_app(): builds the app in the current folder as a mountable library.
#
# It reads app.json (name, version, summary, depends) and compiles every .cpp
# in the folder. The same folder also builds on its own, with any compiler:
#   cmake -S apps/<name> -B <build dir> -DSTRATA_ROOT=<path to strata>
set(STRATA_SDK_INCLUDE "${CMAKE_CURRENT_LIST_DIR}/../include" CACHE INTERNAL "")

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

  file(GLOB sources CONFIGURE_DEPENDS "${dir}/*.cpp")
  set(target "app_${name}")
  add_library(${target} SHARED ${sources})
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
  if(MSVC)
    target_compile_options(${target} PRIVATE /utf-8 /permissive-)
  endif()
  set_property(GLOBAL APPEND PROPERTY STRATA_APP_TARGETS ${target})
endfunction()
