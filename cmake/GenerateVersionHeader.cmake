# Script mode (cmake -P): regenerates Version.h from git on every build so new
# commits/tags show up without a reconfigure. The header is rewritten only when
# the version string changes, so an unchanged tree triggers no recompilation.
#
# Required: -DSOURCE_DIR=... -DTEMPLATE=... -DOUTPUT=... -DFALLBACK_VERSION=...

include("${CMAKE_CURRENT_LIST_DIR}/GetVersionFromGit.cmake")
cubatarium_resolve_version(CUBATARIUM_VERSION_STRING "${SOURCE_DIR}" "${FALLBACK_VERSION}")
# PE version fields always contain four numbers, even for a three-part tag.
if(NOT CUBATARIUM_VERSION_STRING MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(\\.([0-9]+))?")
    message(FATAL_ERROR "Invalid Cubatarium version: ${CUBATARIUM_VERSION_STRING}")
endif()
set(_revision "${CMAKE_MATCH_5}")
if(_revision STREQUAL "")
    set(_revision 0)
endif()
set(CUBATARIUM_FILE_VERSION "${CMAKE_MATCH_1},${CMAKE_MATCH_2},${CMAKE_MATCH_3},${_revision}")
configure_file("${TEMPLATE}" "${OUTPUT}.tmp" @ONLY)
execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${OUTPUT}.tmp" "${OUTPUT}")
file(REMOVE "${OUTPUT}.tmp")
