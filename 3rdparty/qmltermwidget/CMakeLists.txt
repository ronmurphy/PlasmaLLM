# qmltermwidget (https://github.com/Swordfish90/qmltermwidget): Konsole's
# terminal for Qt Quick, built into Plasma LLM as the QML module
# io.github.plasmallm.terminal, with a few changes (README.plasmallm.md).
# Unix only: it runs the shell in a pty.

find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Widgets)

# Upstream's code predates KDE's strict settings (and warns a lot).
remove_definitions(
    -DQT_NO_CAST_FROM_ASCII -DQT_NO_CAST_TO_ASCII -DQT_NO_CAST_FROM_BYTEARRAY -DQT_NO_URL_CAST_FROM_STRING
    -DQT_NO_KEYWORDS -DQT_NO_FOREACH -DQT_USE_QSTRINGBUILDER -DQT_STRICT_ITERATORS
    -DQT_NO_NARROWING_CONVERSIONS_IN_CONNECT
)

ecm_add_qml_module(plasmallmterminal URI io.github.plasmallm.terminal GENERATE_PLUGIN_SOURCE)

target_sources(plasmallmterminal PRIVATE
    lib/BlockArray.cpp lib/ColorScheme.cpp lib/Emulation.cpp lib/Filter.cpp lib/History.cpp
    lib/HistorySearch.cpp lib/KeyboardTranslator.cpp lib/konsole_wcwidth.cpp lib/kprocess.cpp
    lib/kpty.cpp lib/kptydevice.cpp lib/kptyprocess.cpp lib/ProcessInfo.cpp lib/Pty.cpp
    lib/Screen.cpp lib/ScreenWindow.cpp lib/Session.cpp lib/ShellCommand.cpp
    lib/TerminalCharacterDecoder.cpp lib/TerminalDisplay.cpp lib/tools.cpp lib/Vt102Emulation.cpp
    lib/ksession.cpp
    src/registration.h
)
target_include_directories(plasmallmterminal PRIVATE lib src)
target_compile_definitions(plasmallmterminal PRIVATE HAVE_POSIX_OPENPT HAVE_SYS_TIME_H QTERMWIDGET_LIBRARY)
if(APPLE)
    target_compile_definitions(plasmallmterminal PRIVATE HAVE_UTMPX _UTMPX_COMPAT HAVE_PTSNAME HAVE_UNLOCKPT HAVE_GRANTPT)
endif()
target_compile_options(plasmallmterminal PRIVATE -w)

ecm_target_qml_sources(plasmallmterminal SOURCES src/QMLTermScrollbar.qml)

# Colour schemes and keyboard layouts, built in (tools.cpp looks here first).
file(GLOB_RECURSE terminal_data RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
    lib/color-schemes/* lib/kb-layouts/*)
qt_add_resources(plasmallmterminal terminal_data PREFIX /qmltermwidget BASE lib FILES ${terminal_data})

target_link_libraries(plasmallmterminal PRIVATE Qt::Core Qt::Gui Qt::Qml Qt::Quick Qt::Widgets)

ecm_finalize_qml_module(plasmallmterminal DESTINATION ${KDE_INSTALL_QMLDIR})
