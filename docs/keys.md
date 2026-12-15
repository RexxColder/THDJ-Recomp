# Teclado, mouse y controles (THDJ / ps2-native-recomp)

This is the user-facing key file and input guide for the native runner. The window must be in front for keyboard and mouse
input to reach the game; the game controller can stay connected in the background, but the port releases it when the window
loses the focus (see "Focus" below).

## The key file (`keys.ini`)

The runner reads `keys.ini` at startup and again when the game window gets the focus back. It lives next to the memory card
(`--quick-dir`, or the folder of `--memcard`); `PS2_KEYS=<path>` points it somewhere else. Delete the file to get the defaults
back; it is written again on the next start.

One line per action:

```
name = key, key, key
```

`none` (or an empty value) means no key. Names are the English SDL names: `Space`, `Enter`, `Esc`, `Tab`, `Left Shift`,
`Left Ctrl`, `Backspace`, `Up`, `Down`, `A`, `B`, `1`, `2`, ... They mean the **place** on the keyboard, not the printed
letter: on a Spanish keyboard the key labelled Ñ is not `N`; use the English position name or `key <scancode>`.

Mouse buttons: `Left Mouse`, `Right Mouse`, `Middle Mouse`, `Mouse X1` (back), `Mouse X2` (forward), `Wheel Up`,
`Wheel Down`. A line that cannot be read is ignored, the rest still works, and the problem is written to the log.

### Defaults

| Action | Keys |
|---|---|
| D-pad | Up, Down, Left, Right |
| Left stick (walking) | W, S, A, D |
| Right stick | I, K, J, L |
| Cross | Space, Enter, Keypad Enter |
| Circle | E, Middle Mouse |
| Square | Left Mouse |
| Triangle | Right Mouse |
| L1 / R1 | Left Shift (or Mouse X2) / F |
| L2 / R2 | Q / R |
| L3 / R3 | X / C |
| Start | Esc |
| Select | Tab, Backspace |
| Roll (God of War style) | Left Ctrl, Mouse X1 |
| Rage (L3 + R3 together) | V |
| Help (key card) | none |
| Menu (quick menu) | none; F1 opens it |

Two keys on one action are fine; two opposite directions cancel. The keyboard drives **controller port 1** only; player 2
needs a second controller.

### PCSX2 keyboard template (Configuración → Teclado)

`Configuración → Teclado (mando)` switches between the THDJ default above and **PCSX2's default keyboard mapping**
(`pcsx2/Input/InputManager.cpp`, `GetKeyboardGenericBindingMapping`), the template used by the PCSX2 community when playing
with a keyboard as the controller. The choice writes the 24 standard pad lines into `keys.ini` (mouse, picture and extra
keys stay as they are); `Personalizado` is shown when `keys.ini` has custom keys. `PS2_KEYBOARD_TEMPLATE=thdj|pcsx2` applies
a template for one run without rewriting the file.

| PS2 | PCSX2 keyboard | | PS2 | PCSX2 keyboard |
|---|---|---|---|---|
| D-pad | Up / Down / Left / Right arrows | | Triangle / Circle | I / L |
| Left stick | W / A / S / D | | Square / Cross | J / K |
| Right stick | T (up) / G (down) / F (left) / H (right) | | L1 / R1 | Q / E |
| Start / Select | Enter / Backspace | | L2 / R2 | 1 / 3 |
| | | | L3 / R3 | 2 / 4 |

### Reserved keys

F1, F2, F5, F8, F9 and F11 belong to the program (quick menu, picture look, quick save, quick load, problem report, full
screen). They are refused in `keys.ini`. On some laptops they need `Fn` held.

`PS2_NO_F1` turns the F1 shortcut off; **`PS2_NO_F1=0` turns it back on**. Any other non-empty value (including `1`) turns
it off. If F1 is off and `menu = none`, the quick menu is only reachable with a controller (hold Select, then press Start,
or press Guide); add a `menu = N` line (M and H are ignored for compatibility with old files) or unset `PS2_NO_F1`.

### Mouse as a stick

```
mouse_stick = off|left|right
mouse_speed = 0.1..10
mouse_invert = off|x|y|both
mouse_deadzone = 0..90
```

`mouse_stick` locks the pointer in the window and pushes the chosen stick; `mouse_deadzone` is a percentage of the travel
that the stick jumps out at once (for games that ignore a small push). Mouse buttons only count while the window is in front;
the first click that gives the window the focus is not sent to the game.

## Controller mapping

The host maps the SDL game controller by **physical position** to the PS2 pad:

| PS2 | SDL (Xbox/PlayStation/Switch names in SDL) |
|---|---|
| Cross (bottom) | A / Cross / B (bottom) |
| Circle (right) | B / Circle / A (right) |
| Square (left) | X / Square / Y (left) |
| Triangle (top) | Y / Triangle / X (top) |
| L1 / R1 | LB / RB |
| L2 / R2 | LT / RT (analog; pressure is sent to the game) |
| L3 / R3 | left/right stick pressed |
| Start | Start / Options / Menu |
| Select | Back / View / Share |
| D-pad | D-pad |
| Guide / PS | opens the runner's quick menu (not a PS2 button) |

The game's own Help → Controls screen shows the same physical layout (Cross = Ollie/Accept, Circle = Grab/Back, Square =
Smack left, Triangle = Smack right, L2/R2 = Boost/Powerslide).

### Player 2

THDJ PS2 supports two players. Connect a second controller; it takes the second controller port. In the game choose
Multi-Player → Quick Play and press Cross on both controllers at the "PRESS ✕ TO JOIN!" screen. The keyboard is player 1
only.

There is no multitap/3–4 player support in the runner. THDJ only offers two players, so this does not affect it.

### Focus and Alt+Tab

When the game window loses the focus (Alt+Tab, another window, the desktop), the runner releases every button, trigger and
stick on both controller ports, and keeps them neutral until nothing is held. A key or pad button let go in the background
therefore cannot stay stuck in the game. If you come back while still holding a button, release it once to give the game the
neutral state; the next press works normally. SDL resets the keyboard state on focus loss, and the runner refreshes the
controller state on focus gain.

## Diagnostics

- `PS2_PAD_LOG=1`: print every change of the two controller ports and every rumble request to the log (stderr). In the
  launcher, add it to `env_extra` as `{"PS2_PAD_LOG":"1"}`.
- `PS2_PAD_SCRIPT=<file>`: test-only virtual controllers; only in a window run. It is described in `sound-pad.md`.
- `PS2_PAD_DEADZONE`: see `sound-pad.md`.

If a controller is not recognized, put a `gamecontrollerdb.txt` next to `ps2run` (SDL reads it from the executable's folder)
or set `SDL_GAMECONTROLLERCONFIG` / `SDL_GAMECONTROLLERCONFIG_FILE`. The log says when SDL has no button layout for a device.

## Limits

- No controller-button remapping (the physical A/B/X/Y layout is fixed); keyboard and mouse are remappable in `keys.ini`
  or with the THDJ / PCSX2 keyboard template in `Configuración`.
- No PC text entry: the keyboard mirrors pad buttons; names in the game are typed with the game's on-screen keyboard.
- No advanced haptics (trigger rumble, DualSense adaptive triggers, player LED).
- `menu = M` and `help = H` are ignored for compatibility with old default files; use another key.
- The mouse stick is a runner convenience, not a PS2 feature.
