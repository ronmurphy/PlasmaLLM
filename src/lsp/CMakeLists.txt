# Language servers for the agent's go_to_definition, find_references and
# find_implementations (docs/lsp-tools.md). Qt Core and Network only, so it
# builds anywhere.
#
# It also builds on its own, for its tests, in seconds:
#   cmake -S src/lsp -B /tmp/lsp
#   cmake --build /tmp/lsp --target lsp_test -j"$(nproc --ignore=2)"
#   /tmp/lsp/lsp_test [part of a test's name]
# The tests start tests/fake_lsp.py with python3, in place of a real server.

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    cmake_minimum_required(VERSION 3.22)
    project(plasmallm_lsp LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    find_package(Qt6 6.6 REQUIRED COMPONENTS Core Network)
    # The flags the whole app is built with (KDE's compiler settings), so
    # code that builds here builds there too.
    add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_FROM_BYTEARRAY QT_NO_CAST_TO_ASCII
        QT_NO_FOREACH QT_NO_KEYWORDS QT_NO_URL_CAST_FROM_STRING QT_STRICT_ITERATORS QT_USE_QSTRINGBUILDER)
    add_compile_options(-fno-exceptions -Wall -Wextra -pedantic -Wzero-as-null-pointer-constant
        -Wsuggest-override -Werror=return-type)
endif()

# The worktrees of a folder's repository (src/git/): one heavy server of a
# kind runs in them at a time.
if(NOT TARGET plasmallmgit)
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../git ${CMAKE_CURRENT_BINARY_DIR}/git)
endif()

add_library(plasmallmlsp STATIC
    framer.cpp framer.h
    connection.cpp connection.h
    server.cpp server.h
    servers.cpp servers.h
    answers.cpp answers.h
    manager.cpp manager.h
)
target_include_directories(plasmallmlsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(plasmallmlsp PUBLIC Qt6::Core Qt6::Network plasmallmgit)
# Connection is a QObject with signals, so moc has to see it, whatever the
# enclosing build sets.
set_target_properties(plasmallmlsp PROPERTIES POSITION_INDEPENDENT_CODE ON AUTOMOC ON)

add_executable(lsp_test
    tests/main.cpp
    tests/framer_test.cpp
    tests/connection_test.cpp
    tests/server_test.cpp
    tests/answers_test.cpp
    tests/servers_test.cpp
    tests/manager_test.cpp
)
# check.h is the code map's: the same small TEST and CHECK macros.
target_include_directories(lsp_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../codemap/tests)
target_compile_definitions(lsp_test PRIVATE FAKE_LSP="${CMAKE_CURRENT_SOURCE_DIR}/tests/fake_lsp.py")
target_link_libraries(lsp_test PRIVATE plasmallmlsp)
