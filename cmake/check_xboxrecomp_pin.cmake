# Warn when ../xboxrecomp-fork is not the revision in xboxrecomp.pin.
# Run on every build by the xboxrecomp_pin_check target:
#   cmake -DPIN=<xboxrecomp.pin> -DTOOLKIT=<xboxrecomp dir> -P check_xboxrecomp_pin.cmake
# Warn-only. Silent when git or the toolkit's git metadata is absent (the
# player's machine builds from a plain copy).
find_program(GIT git)
if(NOT GIT OR NOT EXISTS "${TOOLKIT}/.git" OR NOT EXISTS "${PIN}")
    return()
endif()
file(STRINGS "${PIN}" lines REGEX "^[0-9a-f]+$")
list(GET lines 0 want)
execute_process(COMMAND "${GIT}" -C "${TOOLKIT}" rev-parse HEAD
                OUTPUT_VARIABLE got OUTPUT_STRIP_TRAILING_WHITESPACE
                RESULT_VARIABLE rc ERROR_QUIET)
if(NOT rc EQUAL 0)
    return()
endif()
execute_process(COMMAND "${GIT}" -C "${TOOLKIT}" status --porcelain --untracked-files=no
                OUTPUT_VARIABLE dirty OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT got STREQUAL want)
    message(WARNING "xboxrecomp-fork moved since Breakdown was last gated:\n"
                    "  pinned  ${want}\n  current ${got}\n"
                    "Run the Breakdown gate before trusting this build, then update xboxrecomp.pin.")
endif()
if(dirty)
    message(WARNING "xboxrecomp-fork has uncommitted changes, and this build compiles them:\n${dirty}")
endif()
