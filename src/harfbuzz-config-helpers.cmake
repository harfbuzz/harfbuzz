# Keep the original imported targets from each build system.
function(_harfbuzz_add_alias alias target)
  if (TARGET "${alias}")
    return()
  endif ()
  # Older CMake cannot alias a non-global imported target.
  if (CMAKE_VERSION VERSION_GREATER_EQUAL 3.18)
    add_library("${alias}" ALIAS "${target}")
  else ()
    add_library("${alias}" INTERFACE IMPORTED)
    set_target_properties("${alias}" PROPERTIES INTERFACE_LINK_LIBRARIES "${target}")
  endif ()
endfunction()
