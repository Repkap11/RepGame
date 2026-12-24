# Chat & slash commands

The chat box is a one-line editor over the message scrollback, opened by
`t` or `Tab` (or `/`, which pre-fills a command slash). Enter submits, Escape
closes, Left/Right/Home/End move the caret (`ChatUi::cursor`, a byte offset
into `line`) and Delete erases the char at it, Up/Down recalls previously
sent lines
(`ChatUi::sent`, capped at `CHAT_HISTORY_MAX`, deduped, with the
in-progress line stashed in `draft`), and Tab completes command names
(`chat_tab_complete`: a `/` line's first token against
`chat_command_names` — names + aliases — or the first argument of a
command listed in `chat_arg_candidates`: `/help <cmd>` (command names)
and `/weather` (weather kind names + `query`); matching is
case-insensitive. A unique match completes with a trailing space, an
ambiguous one extends to the longest common prefix, then further Tabs
cycle the candidates; any other edit ends the cycle). While open it owns text capture
exactly like the sign editor — `input.text_input_active` releases the
pointer and key events arrive through the shared `input.text_*`
counters, drained each tick by `repgame_tick_chat` into the pure
`chat_edit_apply_input` (test-driven). Opening is refused while the
sign editor, pause menu or inventory is up. Code lives in
`src/common/game/chat_ui.cpp` (input) and `chat_commands.cpp`
(dispatch); state is `state.ui.chat` (`ChatUi`,
`include/common/game/ui_state.hpp`). On touch platforms the on-screen
Chat button toggles the box (a tap while it's open closes it, like
Escape) and the platform's soft-keyboard bridge feeds the same
`input.text_*` counters — on Android that's the
`wantsText`/`text`/`textKey` JNI trio (docs/platforms.md), on WASM the
hidden-`<input>` `repgame_wasm_*` exports. VR has no text-input path, so
opening is compiled out there.

## The log

`state.chat` is a `ChatLog` (`include/common/chat.hpp`) — a deque of
`ChatMessage` capped at `CHAT_LOG_MAX`, pr_debugging each line as it
lands. `ChatKind`: wire kinds `PLAYER`, `SYSTEM`, `WHISPER`, `EMOTE`
plus client-only `INFO` (green, local feedback) and `ERROR` (red).
`chat_format` renders one line per kind (`<name> text`,
`* name action`, `name whispers: text`…); `chat_sanitize_text` strips
non-printables, trims, and truncates to `CHAT_TEXT_MAX`.

The draw pass (`repgame_draw_chat`, called in `draw_ui_pass` before the
first text flush) paints a Clay-declared left-anchored panel above the
hotbar — on touch layouts the column instead hangs from the top-left,
right of the Sneak/Chat buttons, so the IME doesn't cover it:
scrollback rows (`chat_wrap`'d to the panel width, newest at
the bottom) plus the input bar with a `_` cursor when open. It's
skipped under `capture`; while menu/inventory/sign screens are up it
stays visible underneath them — see `docs/ui.md`.

## Multiplayer chat

Plain lines go through `chat_submit` → `Multiplayer::send_chat` → wire
`CHAT`; while the attached MCP agent is the 2009scape bridge
(`state.mcp.chat_bridge`, docs/mcp.md) `chat_submit` also mirrors each
line onto the MCP socket as an `{"event":"chat"}` line for the bridge to
relay; the server stamps the sender's name (client-sent `from` is
ignored), echoes to every client including the sender, and logs it.
Whispers (`/msg`, `/w`, `/tell`) send a `CHAT` with `kind=WHISPER` and
the target name in `target`; the server routes it to the target and
echoes to the sender (a self-whisper lands once), replying with a
private error for unknown names. Emotes (`/me`) send `kind=EMOTE`.
Player names travel in `PLAYER_NAME` — the client sends its configured
name on WELCOME, the server sanitizes and case-insensitively dedupes it
(`alice` vs `Alice` → `alice_2` within `CHAT_NAME_MAX`), replays
existing names to a new joiner, and broadcasts joins/renames/leaves as
SYSTEM lines. The server keeps no history. Full wire detail:
`docs/multiplayer.md` "Chat".

The local display name resolves at init: `player.dat`'s `name` >
`Player` — sanitized; `/name` sets it live and it persists on exit (the
requested name, never the server-deduped one). See
`docs/persistence.md`. Received names also float above remote avatars
as billboarded nametags (`docs/rendering.md` "World-space text"), so a
`/name` rename retags the avatar on the next broadcast.

## Commands

`/`-prefixed lines never hit the wire — `chat_commands.cpp` dispatches
them locally and reports through INFO/ERROR log lines. Coordinate args
use the player-facing **display frame** for y — every dimension band
reads overworld-like y (blocks -1984..1983), and a value outside the
band folds back into the player's current one, so a `/tp`/`/setblock` y
can never cross dimensions (`dim_display_block_y`/`dim_encode_block_y`,
`docs/dimensions.md`):

| Command | Does |
|---|---|
| `/help [command]` | List commands, or one command's usage |
| `/clear` | Empty the log |
| `/pos` | Feet position, dimension name, block, chunk, facing — y fields in the display frame |
| `/tp <x> <y> <z>` | Teleport feet to coords (`~` keeps current); `/tp <player>` goes to a remote avatar — works across dimension bands since the streamed position is kept even when the avatar is hidden. Zeroes velocity/fall state |
| `/nether` / `/overworld` | Portal-style travel (8:1-scaled anchor, holds for chunks, adopts an existing exit portal) but never builds a destination frame — lands on generated ground. `/overworld` from the End instead returns to the respawn point (bed, else world spawn), like the End's exit fountain |
| `/end` | Travel to the End's fixed arrival pad beside the exit fountain (same as entering any end portal); leaving returns to the respawn point |
| `/repheim` | Travel to repheim (the new-terrain overworld band) — portal-less landing path (`docs/dimensions.md`) |
| `/spawn` | Teleport to the world-spawn column (0,0): waits for the column then stands on the topmost colliding block, same as a fresh spawn — bed respawn point kept |
| `/kill` (alias `/respawn`) | Die and return to the respawn point (bed, else world spawn) — same path as the death-screen Respawn button; inventory kept. Disabled in the 2009scape bridge, where hitpoints are externally authoritative |
| `/give <item> [count]` | Add items to the hotbar like a pickup |
| `/gamemode <survival\|creative>` (alias `/gm`, `s`/`c`/`0`/`1`) | Switch game mode; creative is refused in the 2009scape bridge |
| `/time set <ticks\|day\|noon\|night\|midnight>`, `/time add <ticks\|day>` | World clock; `set` names keep the current day (`day` = the bed wake time, `SLEEP_WAKE_OFFSET` past dawn); `add day` advances a full day; bare `/time`/`query` reports it |
| `/weather <clear\|overcast\|cloudy> [seconds]` | Weather (docs/weather.md); no seconds = the profile default duration; bare `/weather`/`query` reports kind + time left |
| `/fly [on\|off]` | Toggle flight |
| `/peaceful <on\|off>` | Hostile-mob immunity + regen |
| `/setblock <x> <y> <z> <block>` | Place one block (`~` = current pos) |
| `/fill <x1> <y1> <z1> <x2> <y2> <z2> <block>` | Fill an inclusive box (≤ 65536 cells) |
| `/summon <mob> [x y z]` | Spawn a mob (default: 3 blocks ahead) |
| `/name <name>` | Set display name (sanitized, persisted) |
| `/list` | Who is online |
| `/msg <player> <message...>` (aliases `/w`, `/tell`) | Whisper |
| `/me <action...>` | Emote (`* name action`) |
| `/mcp [on\|off\|config]` | The agent socket: status, toggle (persisted as `mcp_enabled`), or an MCP client config snippet copied to the clipboard (docs/mcp.md) |
| `/ai [<prompt>\|stop\|undo]` | Ask the attached MCP agent: `<prompt>` queues a request (FIFO of 8, local echo `You -> AI:`), `stop` cancels agent edits, `undo` reverts the newest batch, bare `/ai` reports status (docs/mcp.md) |

These run client-side on the local world — in multiplayer the world
mutations are optimistic local edits (server-authoritative state can
overrule), and `/time` broadcasts like the PgUp/PgDn keys do. `/weather`
in multiplayer sends the WEATHER set request and waits for the server's
broadcast snap rather than applying locally — the snap's arrive message
("Weather is now clear." / "Weather is now overcast." / "Weather is now
cloudy.") is the feedback. Setting the
current kind answers "Weather is already <name>."; the change fades over 5 s
(natural weather rolls take the profile's 60 s).

## Testing

- `make tests TESTS=chat` — sanitizer/wrap/format/log units plus
  `chat_edit_apply_input` (incl. Tab completion) and command dispatch
- `python3 tools/mp_test.py -k chat` — real-server scenario: names +
  dedupe (`alice` → `alice_2` while `Alice` is online), broadcast,
  whisper routing, unknown-target error (mp-test skill)
- `make scenarios SCENARIOS=chat` — scripted run exercising the UI open
  path, commands, and a chat screenshot
  (`tests/scenarios/chat.rds`)

`CHAT_KIND_AI` (kind 6) is the agent's say-channel: a local `[AI] text`
line in single-player — client-only, never on the wire (multiplayer
`say` sends ordinary `CHAT_KIND_PLAYER` lines prefixed `[AI]`, and the
server broadcast echoes them back). It gets a distinct tint in
`chat_kind_color`.
