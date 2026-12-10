# Included by the BS_NATIVE branch. The host supplies the f3mem shim.
# (BS_NATIVE=OFF builds the interpreter-only fallback without Taitof3Decomp.)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

get_filename_component(_bs_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
# Taitof3Decomp is a separate repository and is not part of this project's source: point BS_DECOMP_DIR at your own
# checkout (default: the optional submodule external/Taitof3Decomp). Nothing ROM-derived is stored here or shipped.
set(BS_DECOMP_DIR "${_bs_root}/external/Taitof3Decomp" CACHE PATH "Taitof3Decomp checkout used by BS_NATIVE")
if(NOT EXISTS "${BS_DECOMP_DIR}/Makefile" AND EXISTS "${_bs_root}/.gitmodules")
  find_package(Git QUIET)
  if(GIT_FOUND)
    message(STATUS "Fetching the Taitof3Decomp submodule")
    execute_process(COMMAND "${GIT_EXECUTABLE}" submodule update --init --depth 1 external/Taitof3Decomp
                    WORKING_DIRECTORY "${_bs_root}")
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
list(REMOVE_ITEM _bs_sources "${_bs_decomp}/bublbob2/src/f3mem.c")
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
