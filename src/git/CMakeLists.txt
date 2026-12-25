# Git, as the app needs it (docs/worktrees.md): a repository's worktrees,
# and which one the agents' code tools read; and a copy of one commit, to test
# it in (docs/run-tests.md). Qt Core only. The start of the app's git support,
# which the Versions view will build on.
#
# It also builds on its own, for its tests (which need git):
#   cmake -S src/git -B /tmp/git
#   cmake --build /tmp/git --target git_test -j"$(nproc --ignore=2)"
#   /tmp/git/git_test [part of a test's name]

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.22)
    project(plasmallm_git LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(Qt6 6.6 REQUIRED COMPONENTS Core)
    # The flags the whole app is built with, as src/codemap/ has them.
    add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_FROM_BYTEARRAY QT_NO_CAST_TO_ASCII
        QT_NO_FOREACH QT_NO_KEYWORDS QT_NO_URL_CAST_FROM_STRING QT_STRICT_ITERATORS QT_USE_QSTRINGBUILDER)
    add_compile_options(-fno-exceptions -Wall -Wextra -pedantic -Wzero-as-null-pointer-constant
        -Wsuggest-override -Werror=return-type)
endif()

add_library(plasmallmgit STATIC
    commitcopy.cpp commitcopy.h
    worktrees.cpp worktrees.h
)
target_include_directories(plasmallmgit PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plasmallmgit PUBLIC Qt6::Core)
set_target_properties(plasmallmgit PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The code map's small test runner (check.h, main.cpp), shared.
add_executable(git_test
    ../codemap/tests/main.cpp
    tests/commitcopy_test.cpp
    tests/worktrees_test.cpp
)
target_include_directories(git_test PRIVATE ../codemap/tests)
target_link_libraries(git_test PRIVATE plasmallmgit)
