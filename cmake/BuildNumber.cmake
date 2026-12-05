# The build number (TASKLIST item 54), run on every build (cmake -P):
# "b<commits> <short hash>", e.g. "b111 c1cfde0", with "+" after the number
# when built from uncommitted changes ("b111+ c1cfde0"), or "dev" without
# git. The commit count, not a counter: every build of the same code gets
# the same number, and git finds it. It rises along one line of history
# only; the hash settles the rest.
#
# Writes OUTPUT (a header in the build folder, never in the source tree)
# only when the text changes, so nothing is rebuilt needlessly.
#
#   cmake -DSOURCE_DIR=<repo> -DOUTPUT=<header> -P BuildNumber.cmake

set(number "dev")
find_program(GIT git)
if(GIT)
    # --no-optional-locks: never take git's index lock, which an agent's
    # git command running meanwhile would trip over.
    execute_process(COMMAND "${GIT}" --no-optional-locks rev-list --count HEAD
                    WORKING_DIRECTORY "${SOURCE_DIR}" RESULT_VARIABLE countFailed
                    OUTPUT_VARIABLE count OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    execute_process(COMMAND "${GIT}" --no-optional-locks rev-parse --short HEAD
                    WORKING_DIRECTORY "${SOURCE_DIR}" RESULT_VARIABLE hashFailed
                    OUTPUT_VARIABLE hash OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    # Untracked files count too, as they may be built; scratch output
    # belongs in an ignored folder.
    execute_process(COMMAND "${GIT}" --no-optional-locks status --porcelain
                    WORKING_DIRECTORY "${SOURCE_DIR}" RESULT_VARIABLE statusFailed
                    OUTPUT_VARIABLE status OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
    if(countFailed EQUAL 0 AND hashFailed EQUAL 0 AND statusFailed EQUAL 0)
        set(changed "")
        if(NOT status STREQUAL "")
            set(changed "+")
        endif()
        set(number "b${count}${changed} ${hash}")
    endif()
endif()

set(text "// Made by cmake/BuildNumber.cmake on each build; not to be edited.\n#define PLASMALLM_BUILD \"${number}\"\n")
set(old "")
if(EXISTS "${OUTPUT}")
    file(READ "${OUTPUT}" old)
endif()
if(NOT old STREQUAL text)
    file(WRITE "${OUTPUT}" "${text}")
endif()
