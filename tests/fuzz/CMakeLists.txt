# The fuzz programs: fuzz_<Key> for each tests/fuzz/Fuzz<Key>.cpp, built with libFuzzer and the flags every
# Strata build shares (strata_target_flags: AddressSanitizer in this build, the warnings and protections),
# with the harness and the sample apps beside them. Only with -DSTRATA_FUZZ=ON.
foreach(source ${STRATA_FUZZ_SOURCES})
  get_filename_component(stem "${source}" NAME_WE)
  string(SUBSTRING "${stem}" 4 -1 key)
  set(target "fuzz_${key}")
  add_executable(${target} Harness.cpp "${source}")
  target_link_libraries(${target} PRIVATE strata_core)
  target_include_directories(${target} PRIVATE "${CMAKE_SOURCE_DIR}/apps" "${CMAKE_SOURCE_DIR}/src" "${CMAKE_SOURCE_DIR}/third_party/nlohmann" "${CMAKE_SOURCE_DIR}/third_party/pugixml")
  target_compile_options(${target} PRIVATE ${STRATA_FUZZ_FLAGS})
  target_compile_definitions(${target} PRIVATE STRATA_FUZZING STRATA_APPS_DIR="${STRATA_APPS_OUT}")
  set_target_properties(${target} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
  if(app_targets)
    add_dependencies(${target} ${app_targets})
  endif()
  strata_target_flags(${target})
  strata_copy_beside(${target} ${STRATA_OPENSSL_DLLS})
endforeach()
