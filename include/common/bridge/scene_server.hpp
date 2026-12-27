#pragma once

namespace bridge2009 {

// Offline 2009scape scene-server launcher. When REPGAME_2009SCAPE_SERVER names
// an rt4-export-scene binary, binds the scene unix socket in-process (so
// terrain-worker connects never race server startup — they queue in the
// listen backlog), spawns the binary as a child with the listener as fd 3
// and a parent-death pipe as fd 4, sets REPGAME_2009SCAPE when it picked the
// path itself, and starts a monitor thread that respawns a dead child.
// REPGAME_2009SCAPE_CACHE names a cache dir (--cache-dir) or manifest file
// (--cache-manifest). No-op without REPGAME_2009SCAPE_SERVER — a plain
// REPGAME_2009SCAPE keeps meaning "connect to an existing server".
// Call first thing in RepGame::init, before scene_source_enabled() readers.
void start_scene_server_from_env();

// Idempotent; safe if never started. Closes the child's pipe (it exits on
// EOF), lets the monitor escalate to SIGKILL after ~2 s, joins it, closes
// the listener and unlinks the socket.
void stop_scene_server();

} // namespace bridge2009
