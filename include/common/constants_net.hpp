#pragma once

// Multiplayer connection and server capacity constants.

// Almost the number of clients, but some fd's are not clients so it's slightly less.
#define MAX_CLIENT_FDS 100

// Bounded timeout for the background TCP connect attempt to a multiplayer
// server. Prevents the OS default (~75s+) from stalling if SYNs are silently
// dropped by a down/unreachable host.
#define MULTIPLAYER_CONNECT_TIMEOUT_MS 5000
