#pragma once

#include <functional>

namespace frontend { struct Settings; struct MenuState; }

bool open_window(bool fullscreen);
// The runner's first screen (--frontend): JUGAR / CONFIGURACION / SALIR over the already open window, with the SDL renderer that
// is torn down again here. True: PLAY, the game boots in this same window and process. False: SALIR, the window is closed.
// The first screen of a windowed run (--frontend, or no arguments): Jugar / Configuracion / Salir, or the install screen when
// the game has no boot ELF / disc yet (it takes the ISO, runs first_run.py to verify and extract it, and reloads the settings
// into `settings`). Returns true on PLAY (the caller boots the game with the reloaded settings).
bool run_frontend(frontend::Settings &settings, frontend::MenuState &state);
int run_window(const std::function<int()> &emulate);
// Runs `work` on a helper thread while this thread (the window's) takes the window's messages, for work between open_window and
// run_window that can take long (loading what earlier runs compiled). See window.cpp.
void while_window_answers(const std::function<void()> &work);
// reads SDL's events, the keyboard and the game controllers into the console's two controller ports (once a frame in a window
// run); host/pad_test.cpp calls it without a window
void poll_input();
