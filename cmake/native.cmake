# Included by the BS_NATIVE branch. The host supplies the f3mem shim.
# (BS_NATIVE=OFF builds the interpreter-only fallback without Taitof3Decomp.)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

get_filename_component(_bs_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
# Taitof3Decomp is a separate repository and is not part of this project's source: point BS_DECOMP_DIR at your own
# checkout (default: the submodule at external/Taitof3Decomp). Nothing ROM-derived is stored here or shipped.
set(BS_DECOMP_DIR "${_bs_root}/external/Taitof3Decomp" CACHE PATH "Taitof3Decomp checkout used by BS_NATIVE")
set(_bs_decomp_url "https://github.com/DanimanX/Taitof3Decomp.git")

# Fetch the decompilation when the checkout is empty. Three cases: a normal clone with the submodule registered,
# a clone where it was skipped (git clone --no-recurse-submodules or an archive download), and a checkout that has
# no submodule link at all. Each falls through to the next rather than failing configuration.
if(NOT EXISTS "${BS_DECOMP_DIR}/bublbob2/src/bb_auto.h" AND "${BS_DECOMP_DIR}" STREQUAL "${_bs_root}/external/Taitof3Decomp")
  find_package(Git QUIET)
  if(GIT_FOUND)
    message(STATUS "Fetching the Taitof3Decomp submodule")
    execute_process(COMMAND "${GIT_EXECUTABLE}" submodule update --init external/Taitof3Decomp
                    WORKING_DIRECTORY "${_bs_root}" OUTPUT_QUIET ERROR_QUIET)
    if(NOT EXISTS "${BS_DECOMP_DIR}/bublbob2/src/bb_auto.h")
      message(STATUS "Submodule unavailable; cloning Taitof3Decomp into external/Taitof3Decomp")
      execute_process(COMMAND "${GIT_EXECUTABLE}" clone --depth 1 "${_bs_decomp_url}" "${BS_DECOMP_DIR}"
                      WORKING_DIRECTORY "${_bs_root}" OUTPUT_QUIET ERROR_QUIET)
    endif()
  endif()
endif()
if(NOT EXISTS "${BS_DECOMP_DIR}/bublbob2/src/bb_auto.h")
  message(FATAL_ERROR "BS_NATIVE=ON needs a Taitof3Decomp checkout with the bublbob2 decompilation: "
                      "set -DBS_DECOMP_DIR=<path> (or run tools/build_native.sh). Not found: ${BS_DECOMP_DIR}")
endif()
set(_bs_decomp "${BS_DECOMP_DIR}")
set(_bs_generator "${_bs_root}/tools/gen_native_table.py")
set(_bs_table "${CMAKE_CURRENT_BINARY_DIR}/generated/bs_native_table.c")

# The game's translated routines. bublbob2/tests/fn_auto.inc and
# bublbob2/work/functions.tsv are verification metadata, not sources.
file(GLOB _bs_sources CONFIGURE_DEPENDS "${_bs_decomp}/bublbob2/src/*.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${_bs_generator}"
  "${_bs_decomp}/bublbob2/src/bb_auto.h"
  "${_bs_decomp}/bublbob2/work/functions.tsv"
  ${_bs_sources})

execute_process(
  COMMAND "${Python3_EXECUTABLE}" "${_bs_generator}" "${_bs_decomp}" "${_bs_table}"
  COMMAND_ERROR_IS_FATAL ANY)

add_library(bsnative STATIC "${_bs_table}" ${_bs_sources})
target_compile_features(bsnative PRIVATE c_std_11)
target_compile_options(bsnative PRIVATE -w)
target_include_directories(bsnative
  PUBLIC "${_bs_root}/src/native" "${_bs_decomp}/src/common"
  PRIVATE "${_bs_decomp}")
