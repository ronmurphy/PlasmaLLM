# QML module with the C++ backend: the ACP client, chat model and file helpers.
# Imported by the app's QML as `import io.github.plasmallm.backend`.
# The code map (src/codemap/, docs/code-map.md): Qt Core only, with its own tests.
add_subdirectory(codemap)
# Git as the app needs it (src/git/, docs/worktrees.md): a repository's
# worktrees, and which one the agents' code tools read. Qt Core only.
add_subdirectory(git)
# Language servers for go_to_definition and find_references (src/lsp/,
# docs/lsp-tools.md): Qt Core and Network only, with its own tests.
add_subdirectory(lsp)
# blast_radius (src/blast/, docs/blast-radius.md): what a turn's changes may
# have broken, from the code map, checked by a language server when one runs.
add_subdirectory(blast)
# run_tests (src/testrun/, docs/run-tests.md): a project's tests run, their
# results read and compared with the last run. Qt Core only, with its own tests.
add_subdirectory(testrun)

ecm_add_qml_module(plasmallmbackend URI io.github.plasmallm.backend GENERATE_PLUGIN_SOURCE)

target_sources(plasmallmbackend PRIVATE
    adminrestart.cpp adminrestart.h
    agentcatalog.cpp agentcatalog.h
    agentsession.cpp agentsession.h
    diagnosticlog.cpp diagnosticlog.h workplaces.cpp workplaces.h
    planusage.cpp planusage.h
    chatsearch.cpp chatsearch.h
    journal.cpp journal.h
    tokenlog.cpp tokenlog.h
    promptcache.cpp promptcache.h
    skilltexts.cpp skilltexts.h
    agenttestwindow.cpp agenttestwindow.h
    chatmodel.cpp chatmodel.h
    filetreemodel.cpp filetreemodel.h
    fileutils.cpp fileutils.h
    jsonrpcpeer.cpp jsonrpcpeer.h
    linediff.cpp linediff.h
    livesessions.cpp livesessions.h
    claudehistory.cpp claudehistory.h
    claudesessions.cpp claudesessions.h
    chatmemory.cpp chatmemory.h
    mcpserver.cpp mcpserver.h
    screenshots.cpp screenshots.h
    todolist.cpp todolist.h
    phonehost.cpp phonehost.h
    phonetablet.cpp
    phoneapps.cpp
    companionapps.cpp companionapps.h
    phonefiles.cpp
    phonehistory.cpp
    phonestorage.cpp
    phonetodo.cpp
    phoneblast.cpp
    phoneswitch.cpp
    noteboard.cpp noteboard.h
    agentnotes.cpp
    agentactivity.cpp
    agentblast.cpp
    agentusage.cpp
    agentjournal.cpp
    agentswitch.cpp
    agentsearchanswer.cpp
    agentlooks.cpp
    agenttests.cpp
    testqueue.cpp testqueue.h
    testsetups.cpp testsetups.h
    searchanswers.cpp searchanswers.h
    agenttoolrules.cpp
    toolnames.cpp toolnames.h
    pixelpeople.cpp pixelpeople.h
    agentkeys.cpp agentkeys.h
    allowrules.cpp allowrules.h
    commandstart.cpp commandstart.h
    pixelsprites.cpp pixelsprites.h
    appstatus.cpp appstatus.h
    qtmessages.cpp qtmessages.h
)

# DroidACP's Pixel People (src/pixelsprites.*), from a copy of its sprite file.
qt_add_resources(plasmallmbackend "people" PREFIX "/plasmallm" FILES people/sprites.txt)
# The ACP Registry's list of agents (AgentCatalog), for a start without a network.
qt_add_resources(plasmallmbackend "agents" PREFIX "/plasmallm" FILES agents/registry.json)

target_compile_definitions(plasmallmbackend PRIVATE
    # Where plasmallm-mcp-bridge is installed (bridge/), for an installed copy.
    PLASMALLM_BIN_DIR="${KDE_INSTALL_FULL_BINDIR}"
)
# Built with the module, so the window's folder always has the bridge.
add_dependencies(plasmallmbackend plasmallm-mcp-bridge)
# The build number's header (AppStatus::buildNumber).
add_dependencies(plasmallmbackend plasmallm-build-number)
target_include_directories(plasmallmbackend PRIVATE ${PLASMALLM_GENERATED_DIR})

target_link_libraries(plasmallmbackend PRIVATE
    plasmallmcodemap
    plasmallmlsp
    plasmallmblastlsp
    plasmallmgit
    plasmallmtestrun
    Qt::Core
    Qt::Gui
    Qt::Network
    Qt::Qml
    Qt::Quick
    Qt::WebSockets
)

# CommandStart's test (tests/commandstart_test.cpp), with the code map's small runner.
add_executable(commandstart_test codemap/tests/main.cpp tests/commandstart_test.cpp commandstart.cpp)
target_include_directories(commandstart_test PRIVATE codemap/tests ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(commandstart_test PRIVATE Qt::Core)

ecm_finalize_qml_module(plasmallmbackend DESTINATION ${KDE_INSTALL_QMLDIR})
