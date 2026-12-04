#pragma once

/// --mcp: the MCP server process (DESIGN.md section 12), started by an MCP
/// client - Claude Desktop, VS Code - with its stdin and stdout as the
/// protocol's pipe. Reads the mail store itself, read-only; asks the host
/// for every change, starting it if it is not running.
namespace Kabelpost::McpProcess
{
    int Run();
}
