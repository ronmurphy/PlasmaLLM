# The code map: what the project's code defines where, and who uses it
# (docs/code-map.md). Qt Core only, so it builds anywhere.
#
# It also builds on its own, for its tests, in seconds:
#   cmake -S src/codemap -B /tmp/codemap-x
#   cmake --build /tmp/codemap-x --target codemap_outline_test -j2
#   /tmp/codemap-x/codemap_outline_test [part of a test's name]
# Each piece has a test program of its own (codemap_outline_test,
# codemap_imports_test, codemap_calledforyou_test, codemap_builtins_test),
# which compiles only that piece, so one can be worked on while another is
# half written.
# codemap_test runs them all.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.22)
    project(plasmallm_codemap LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(Qt6 6.6 REQUIRED COMPONENTS Core)
    # The flags the whole app is built with (KDE's compiler settings), so
    # code that builds here builds there too.
    add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_FROM_BYTEARRAY QT_NO_CAST_TO_ASCII
        QT_NO_FOREACH QT_NO_KEYWORDS QT_NO_URL_CAST_FROM_STRING QT_STRICT_ITERATORS QT_USE_QSTRINGBUILDER)
    add_compile_options(-fno-exceptions -Wall -Wextra -pedantic -Wzero-as-null-pointer-constant
        -Wsuggest-override -Werror=return-type)
    set(CODEMAP_PIECE_TESTS ON)
endif()

add_library(plasmallmcodemap STATIC
    outline.cpp outline.h
    codemap_p.h
    imports.cpp imports.h
    calledforyou.cpp calledforyou.h
    builtins.cpp builtins.h
    codemap.cpp codemap.h
)
target_include_directories(plasmallmcodemap PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plasmallmcodemap PUBLIC Qt6::Core)
set_target_properties(plasmallmcodemap PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_executable(codemap_test
    tests/main.cpp
    tests/outline_test.cpp
    tests/imports_test.cpp
    tests/calledforyou_test.cpp
    tests/builtins_test.cpp
    tests/codemap_test.cpp
)
target_link_libraries(codemap_test PRIVATE plasmallmcodemap)

if(CODEMAP_PIECE_TESTS)
    foreach(piece outline imports calledforyou builtins)
        add_executable(codemap_${piece}_test tests/main.cpp tests/${piece}_test.cpp ${piece}.cpp)
        target_include_directories(codemap_${piece}_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
        target_link_libraries(codemap_${piece}_test PRIVATE Qt6::Core)
    endforeach()
endif()
