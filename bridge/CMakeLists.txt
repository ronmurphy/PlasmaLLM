# plasmallm-mcp-bridge: the app's tools for agents that take MCP servers only
# over stdio (see main.cpp). The window finds it in its own folder; an
# installed copy, next to the other programs.
add_executable(plasmallm-mcp-bridge main.cpp)

target_link_libraries(plasmallm-mcp-bridge PRIVATE
    Qt::Core
    Qt::Network
)

install(TARGETS plasmallm-mcp-bridge ${KDE_INSTALL_TARGETS_DEFAULT_ARGS})
