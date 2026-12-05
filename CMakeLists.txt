cmake_minimum_required(VERSION 3.22)

project(plasmallm VERSION 0.2.0 LANGUAGES CXX)

# build/compile_commands.json, which clangd reads to answer the agents'
# go_to_definition and find_references on C++ (docs/lsp-tools.md).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(QT_MIN_VERSION "6.6.0")
set(KF_MIN_VERSION "6.0.0")

find_package(ECM ${KF_MIN_VERSION} REQUIRED NO_MODULE)
set(CMAKE_MODULE_PATH ${ECM_MODULE_PATH})

include(KDEInstallDirs)
include(KDECMakeSettings)
include(KDECompilerSettings NO_POLICY_SCOPE)
include(ECMQmlModule)
include(FeatureSummary)

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Core Gui Network Qml Quick WebSockets)
find_package(KF6I18n ${KF_MIN_VERSION} REQUIRED)

# The build number (TASKLIST item 54): "b<commits> <hash>", "+" when built
# from uncommitted changes; and the version, project()'s major.minor and the
# commit count (0.2.15), so each commit raises it. Made on every build into the build folder, and
# rewritten only when it changes (cmake/BuildNumber.cmake).
set(PLASMALLM_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
add_custom_target(plasmallm-build-number ALL
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_SOURCE_DIR} -DOUTPUT=${PLASMALLM_GENERATED_DIR}/plasmallm-build.h
            -DVERSION_BASE=${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR} -DVERSION_FALLBACK=${PROJECT_VERSION}
            -P ${CMAKE_SOURCE_DIR}/cmake/BuildNumber.cmake
    BYPRODUCTS ${PLASMALLM_GENERATED_DIR}/plasmallm-build.h
    VERBATIM
)

add_subdirectory(src)
# The app's tools for agents that take MCP servers only over stdio.
add_subdirectory(bridge)
# The built-in terminal (qmltermwidget); it needs a pty, so not on Windows.
if(UNIX)
    add_subdirectory(3rdparty/qmltermwidget)
endif()

# The app: its window, plasmallm-preview, with the QML in package/contents/ui.
add_subdirectory(preview)

feature_summary(WHAT ALL INCLUDE_QUIET_PACKAGES FATAL_ON_MISSING_REQUIRED_PACKAGES)
