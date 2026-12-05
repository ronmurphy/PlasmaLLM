# blast_radius (docs/blast-radius.md): what a turn's changes may have broken,
# from the code map at the turn's start and at its end. Qt Core only.
#
# It also builds on its own, for its tests:
#   cmake -S src/blast -B /tmp/blast
#   cmake --build /tmp/blast --target blast_test -j"$(nproc --ignore=2)"
#   /tmp/blast/blast_test [part of a test's name]
#   (blast_lsp_test likewise, for the language servers' check; it needs
#   python3 for src/lsp's fake server)
# blast_time <folder> times the two maps and the check on a real project.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.22)
    project(plasmallm_blast LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(Qt6 6.6 REQUIRED COMPONENTS Core Network)
    # The flags the whole app is built with, as src/codemap/ has them.
    add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_FROM_BYTEARRAY QT_NO_CAST_TO_ASCII
        QT_NO_FOREACH QT_NO_KEYWORDS QT_NO_URL_CAST_FROM_STRING QT_STRICT_ITERATORS QT_USE_QSTRINGBUILDER)
    add_compile_options(-fno-exceptions -Wall -Wextra -pedantic -Wzero-as-null-pointer-constant
        -Wsuggest-override -Werror=return-type)
    add_subdirectory(../codemap codemap)
    add_subdirectory(../lsp lsp)
endif()

add_library(plasmallmblast STATIC
    blast.cpp blast.h commit.cpp runtime.cpp runtime.h
)
target_include_directories(plasmallmblast PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plasmallmblast PUBLIC plasmallmcodemap Qt6::Core)
set_target_properties(plasmallmblast PROPERTIES POSITION_INDEPENDENT_CODE ON)

# The code map's small test runner (check.h, main.cpp), shared.
add_executable(blast_test
    ../codemap/tests/main.cpp
    tests/blast_test.cpp
    tests/commit_test.cpp
)
target_include_directories(blast_test PRIVATE ../codemap/tests)
target_link_libraries(blast_test PRIVATE plasmallmblast)

# Slice 2, the language servers' check: apart, since it needs src/lsp and
# Qt Network, so the check itself stays Qt Core only.
add_library(plasmallmblastlsp STATIC
    confirm.cpp confirm.h
)
target_link_libraries(plasmallmblastlsp PUBLIC plasmallmblast plasmallmlsp)
set_target_properties(plasmallmblastlsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Its tests need the event loop and src/lsp's fake server.
add_executable(blast_lsp_test
    ../lsp/tests/main.cpp
    tests/confirm_test.cpp
)
target_include_directories(blast_lsp_test PRIVATE ../codemap/tests ../lsp/tests)
target_compile_definitions(blast_lsp_test PRIVATE FAKE_LSP="${CMAKE_CURRENT_SOURCE_DIR}/../lsp/tests/fake_lsp.py")
target_link_libraries(blast_lsp_test PRIVATE plasmallmblastlsp)

add_executable(blast_time tests/blast_time.cpp)
target_link_libraries(blast_time PRIVATE plasmallmblast)
