#pragma once

// The single MCP tool table (docs/mcp.md): names, descriptions and JSON
// input schemas for every v1 tool, plus the initialize `instructions`
// text. Compiled into both halves of the one binary — the `--mcp` stdio
// shim answers tools/list from this table and the game's listener
// dispatches tools/call against it — so the two sides can never drift.
// Pure data + lookups: no nlohmann here, callers keep it in .cpp files.

namespace mcp_tools {

// Newest MCP protocol version this build speaks.
extern const char *const PROTOCOL_VERSION;

// Echo `requested` when it's one of the versions we support
// (2025-06-18 / 2025-03-26 / 2024-11-05), else PROTOCOL_VERSION.
const char *negotiate_version( const char *requested );

// initialize.instructions — the loop contract and coordinate conventions
// smaller local models rely on.
extern const char *const INSTRUCTIONS;

struct McpTool {
    const char *name;
    const char *description;
    const char *input_schema; // JSON Schema object, as text
};

extern const McpTool TOOLS[];
extern const int TOOL_COUNT;

// nullptr on an unknown name.
const McpTool *find( const char *name );

} // namespace mcp_tools
