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
# It also writes the version: VERSION_BASE (project()'s major.minor) and the
# commit count, "0.2.15", so each commit raises it, as DroidACP's release
# builds raise theirs; VERSION_FALLBACK (project()'s own) without git.
#
#   cmake -DSOURCE_DIR=<repo> -DOUTPUT=<header> [-DVERSION_BASE=0.2 -DVERSION_FALLBACK=0.2.0] -P BuildNumber.cmake

if(NOT DEFINED VERSION_BASE)
    set(VERSION_BASE "0.0")
endif()
if(NOT DEFINED VERSION_FALLBACK)
    set(VERSION_FALLBACK "${VERSION_BASE}.0")
endif()
set(number "dev")
set(version "${VERSION_FALLBACK}")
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
        set(version "${VERSION_BASE}.${count}")
    endif()
endif()

set(text "// Made by cmake/BuildNumber.cmake on each build; not to be edited.\n#define PLASMALLM_BUILD \"${number}\"\n#define PLASMALLM_VERSION \"${version}\"\n")
set(old "")
if(EXISTS "${OUTPUT}")
    file(READ "${OUTPUT}" old)
endif()
if(NOT old STREQUAL text)
    file(WRITE "${OUTPUT}" "${text}")
endif()
