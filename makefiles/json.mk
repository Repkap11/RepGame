# nlohmann/json single header (vendored-not-committed, like entt_build/):
# the MCP server + shim (docs/mcp.md) are the only consumers. The file rule
# doubles as the order-only prerequisite on the linux binary targets so an
# existing checkout refetches on the next `make linux` — a bare directory
# rule would never run its recipe twice, and a phony one would re-download
# every build.

install: json_build

json_build: json_build/nlohmann/json.hpp

json_build/nlohmann/json.hpp:
	mkdir -p json_build/nlohmann
	wget -q https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp -O $@
