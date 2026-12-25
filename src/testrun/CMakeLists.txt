# run_tests (docs/run-tests.md): a project's tests run with an approved
# command, their results read and compared with the last run. Qt Core only.
#
# It also builds on its own, for its tests:
#   cmake -S src/testrun -B /tmp/testrun
#   cmake --build /tmp/testrun -j"$(nproc --ignore=2)"
#   /tmp/testrun/testrun_test [part of a test's name]

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.22)
    project(plasmallm_testrun LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_AUTOMOC ON)
    find_package(Qt6 6.6 REQUIRED COMPONENTS Core)
    # The flags the whole app is built with, as src/codemap/ has them.
    add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_FROM_BYTEARRAY QT_NO_CAST_TO_ASCII
        QT_NO_FOREACH QT_NO_KEYWORDS QT_NO_URL_CAST_FROM_STRING QT_STRICT_ITERATORS QT_USE_QSTRINGBUILDER)
    add_compile_options(-fno-exceptions -Wall -Wextra -pedantic -Wzero-as-null-pointer-constant
        -Wsuggest-override -Werror=return-type)
endif()

add_library(plasmallmtestrun STATIC
    testrun.h testrun.cpp readers.cpp run.cpp judge.cpp
)
target_include_directories(plasmallmtestrun PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plasmallmtestrun PUBLIC Qt6::Core)
set_target_properties(plasmallmtestrun PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC ON)

# The code map's small test runner (check.h); main.cpp here runs an event
# loop, for the runs.
add_executable(testrun_test
    tests/main.cpp
    tests/readers_test.cpp
    tests/testrun_test.cpp
    tests/run_test.cpp
    tests/judge_test.cpp
)
target_include_directories(testrun_test PRIVATE ../codemap/tests)
target_link_libraries(testrun_test PRIVATE plasmallmtestrun)
