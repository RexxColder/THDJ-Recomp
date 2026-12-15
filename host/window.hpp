#pragma once

#include <functional>

namespace frontend { struct Settings; struct MenuState; }

bool open_window(bool fullscreen);
// The runner's first screen (--frontend): JUGAR / CONFIGURACION / SALIR over the already open window, with the SDL renderer that
// is torn down again here. True: PLAY, the game boots in this same window and process. False: SALIR, the window is closed.
bool run_frontend(const frontend::Settings &settings, frontend::MenuState &state);
int run_window(const std::function<int()> &emulate);
// Runs `work` on a helper thread while this thread (the window's) takes the window's messages, for work between open_window and
// run_window that can take long (loading what earlier runs compiled). See window.cpp.
void while_window_answers(const std::function<void()> &work);
// reads SDL's events, the keyboard and the game controllers into the console's two controller ports (once a frame in a window
// run); host/pad_test.cpp calls it without a window
void poll_input();
