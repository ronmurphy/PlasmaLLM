# plasmallm-preview: Plasma LLM's window. Run it from the build tree
# (scripts/run.sh); it is not installed yet.
add_executable(plasmallm-preview main.cpp agentinspector.cpp)

# QtTest's events (QTest::mouseClick, keyClick) are how the agent's test
# window (--agent-tools) is tapped and typed into: the same path as a person's.
find_package(Qt6 ${QT_MIN_VERSION} REQUIRED COMPONENTS Test)

target_compile_definitions(plasmallm-preview PRIVATE
    PLASMALLM_QML_IMPORT_DIR="${CMAKE_BINARY_DIR}/bin"
    PLASMALLM_PACKAGE_UI_DIR="${CMAKE_SOURCE_DIR}/package/contents/ui"
    PLASMALLM_PREVIEW_QML="${CMAKE_CURRENT_SOURCE_DIR}/Preview.qml"
    PLASMALLM_SOURCE_DIR="${CMAKE_SOURCE_DIR}"
    PLASMALLM_VERSION="${PROJECT_VERSION}"
)

target_link_libraries(plasmallm-preview PRIVATE
    Qt::Gui
    Qt::Network
    Qt::Qml
    Qt::Quick
    Qt::Test
    KF6::I18n
)

# Make sure the QML module is built before the preview runs.
add_dependencies(plasmallm-preview plasmallmbackend)
# The build number, for --version and Settings.
add_dependencies(plasmallm-preview plasmallm-build-number)
target_include_directories(plasmallm-preview PRIVATE ${PLASMALLM_GENERATED_DIR})
