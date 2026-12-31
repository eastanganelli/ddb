#pragma once
#include <string>

// Servidor MCP por stdio, limitado a una carpeta. Vuelve cuando el cliente cierra stdin.
// Con folder vacio usa $CLAUDE_PROJECT_DIR, que define Claude Code, o la carpeta actual.
int serve_mcp(const std::string& folder);
