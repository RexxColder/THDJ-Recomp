# Sound, pad and 2-player notes (THDJ / ps2-native-recomp)

This page is about the controller path: mapping, sticks, deadzone, rumble, player 2, the test hooks, and the limits. The
keyboard and the key file are in `keys.md`.

## Controller ports

The runner has two controller ports, like the console:

- **Port 1**: the keyboard (and mouse) plus the first SDL game controller. With no controller connected, the keyboard still
  drives port 1.
- **Port 2**: the second SDL game controller. It starts unplugged; plugging a controller in connects it, unplugging it
  disconnects it, and the game sees that.

The host opens at most two controllers. A third/fourth controller is ignored with a log line. There is no multitap: a
multitap with several pads on one port is not emulated. THDJ only uses two players, one per port, so 2P works; 3–4 player
games would need more work.

## Mapping

The host maps the SDL controller by physical position to the PS2 pad. The full table is in `keys.md`; the short version:

- A / Cross / B (the bottom button) → Cross; B / Circle / A (right) → Circle; X / Square / Y (left) → Square; Y / Triangle /
  X (top) → Triangle.
- LB/RB → L1/R1; LT/RT → L2/R2 with pressure; stick presses → L3/R3; Start → Start; Back/View/Share → Select; D-pad → D-pad.
- Guide / PS → the runner's quick menu (hold Select, then press Start also opens it).

Select is held back for 300 ms so Select+Start can open the quick menu without the game seeing the combo; if you release
Select before Start it is sent as a short tap. Start is suppressed while both are held.

## Sticks and deadzone

`PS2_PAD_DEADZONE=<percent>` (0 to 50, default 0):

- **0** (or unset): the old behaviour. The stick is stretched from its round gate to the console's square gate, so a full
  diagonal push reaches the corner and is 1.41 times a straight push as a vector. This is what the port shipped with.
- **Above 0**: a **radial** deadzone is applied to the raw stick vector before the shape, and the response becomes **radial**
  (the vector keeps its length). A full push in any direction reaches the edge, and a diagonal is **not** 1.41 times a
  straight push. The deadzone edge becomes the centre and the rest of the travel is stretched back to full.

Suggested values: **8** (8 %) for a pad with a little drift, 12–20 for a worn one. If you want the radial response with almost
no deadzone, use **0.5**. If you prefer the old square response, leave it at 0 (or unset). The value is a percentage, not a
fraction: `8`, not `0.08`.

The keyboard stick already uses the radial convention (W+D gives about 0.71 on each axis), so `PS2_PAD_DEADZONE` above 0
makes the physical pad behave like the keyboard on a diagonal. The game's own menus ignore small stick values (measured:
about 37 % is ignored, about 50 % moves the selection), so a small drift usually does not move menus.

## Rumble

Rumble is controlled by the game (Options → Vibration On/Off). The runner translates the PS2 large/small motor request to
SDL's low/high frequency motors:

- Large motor → low frequency, with a square-root curve; small motor → high frequency, on/off.
- A rumble request is sent with a 200 ms duration and refreshed every 100 ms while it is held. When the game stops it, the
  runner sends a stop; if the controller/driver ignores the stop, the 200 ms duration is the fallback, so a stop can take up
  to ~0.2 s.
- Rumble is skipped while the runner's quick menu is open. The game's own pause menu is not the runner menu, so the game can
  decide.

`PS2_PAD_LOG=1` prints every rumble change and the values sent to SDL. There is no global "rumble off" env; use the game's
Vibration option. If a controller never stops vibrating, send the log with the controller model and the steps.

Note: on some SDL builds the **virtual** controller used by the test (`ps2padtest`/`PS2_PAD_SCRIPT`) reports the stop as a
failure even though the code sends it; that is a test/SDL convention issue, not the real controller. Real hardware should be
checked with the user's pad.

## Test hooks

`PS2_PAD_SCRIPT=<file>` plugs virtual controllers and plays a script, one step per emulated frame. It needs a window run
(`--window`), and it is for tests, not for players. It also asks SDL for background controller events and bypasses the
focus release, so it keeps playing while the window is not in front. Lines:

```
<frame> plug <n>
<frame> unplug <n>
<frame> button <n> <name> <frames>
<frame> axis <n> <name> <value> <frames>
```

`n` is 0..3 in the parser, but this runner only uses 0 and 1 (the two ports). Button names are the SDL names: `a b x y
back guide start leftstick rightstick leftshoulder rightshoulder dpup dpdown dpleft dpright`. Axis names: `leftx lefty
rightx righty lefttrigger righttrigger`, values -32768..32767 (triggers 0..32767). Lines starting with `#` are comments.
The script's clock uses the game's frame counter, so it follows `--load-state` frames.

`PS2_PAD_LOG=1` is the usual companion: it prints `[pad] frame ... port ... buttons ...` changes.

## SDL mapping files

If SDL does not know a controller, put a `gamecontrollerdb.txt` next to `ps2run`; the runner loads it at startup. You can also
set `SDL_GAMECONTROLLERCONFIG` (a mapping string) or `SDL_GAMECONTROLLERCONFIG_FILE` (a file path). The log says when a
device has no button layout and is ignored. The runner does not ship a mapping database; SDL's built-in one covers the common
pads.

## Limits

- No controller remapping; the physical positions are fixed. The keyboard/mouse are remappable in `keys.ini`.
- No multitap/3–4 player; THDJ is 2P.
- No advanced haptics: trigger rumble, DualSense adaptive triggers and player LED are not implemented.
- No PC text entry; the keyboard is a pad, not a PS2 USB keyboard.
- The focus release sends neutral to both ports; if you return while holding a button, release it once (see `keys.md`).
- The one-frame input queue (runtime) can make a tap that happens entirely between two frames last one frame. This is intended
  so a short tap is not lost on a 120–250 ms frame; a held button is not repeated.
