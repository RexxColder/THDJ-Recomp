# Menú Options del juego reemplazado (estética original + opciones del port)

El runner reemplaza la pantalla **Options** del juego (la que tiene el banner rojo, la lista centrada y la barra de
controles) por una pantalla propia dibujada en el mismo estilo y con las **cuatro opciones originales** más las
**opciones nuevas del port**. Se activa por defecto en ventana; `PS2_GAME_OPTIONS=0` la desactiva (se ve el menú
original de siempre).

## Cómo se detecta y se dibuja

- En modo ventana, cada ~100 ms el host mira el cuadro nativo (640×447) con `ps2::display_frame` y busca la firma fija
  de la pantalla Options: banner rojo arriba + tres bandas de texto (filas 191-209, 221-238, 250-268) + banda inferior
  vacía (280-335). No usa capturas ni datos del juego embebidos.
- Al detectarla se muestra un overlay opaco a tamaño de ventana, con la estética original: banner rojo con escudo,
  alas, borde blanco/negro, calavera, título **OPTIONS**, lista centrada en blanco (seleccionado) y amarillo
  (resto), y barra inferior con iconos y leyendas *Select / Back / Accept*. El texto usa FreeType (Noto Sans) o la
  fuente pixel si el build no tiene FreeType.
- Mientras el overlay está activo el puerto 1 recibe pad neutro; el juego sigue corriendo por debajo (pantalla
  Options nativa quieta) y se cubre con el overlay. El juego no se pausa.

## Controles

| Acción | Teclado | Mando | Mouse |
|---|---|---|---|
| Mover selección | ↑↓ o W/S | D-pad ↑↓ | mover el puntero sobre una fila |
| Cambiar valor | ←→ o A/D | D-pad ←→ | clic en la mitad izquierda/derecha de la fila |
| Aceptar / abrir | Enter, Espacio | Cross (A) | clic en una fila de acción / Back |
| Volver | Esc, Backspace | Triángulo (Y) o Círculo (B) / Back | clic derecho |

## Entradas originales (reenviadas al menú nativo)

Las cuatro primeras filas son las del juego original y se ejecutan en el **menú nativo** mediante taps de pad
sintéticos (la cola de inyección del host, sin tocar la lógica del juego):

| Fila | Qué hace |
|---|---|
| **Audio / Video** | Cierra el overlay y envía D-pad + Cross al Options nativo para abrir la pantalla Audio/Video original (Sound, Music, Voice, Video, Play Movie). Al volver con Triángulo el overlay reaparece. |
| **Cheat Codes** | Igual, abre la pantalla nativa de Cheat Codes. |
| **Locators: Off / Leader Only / Always On** | ←→ mueven la selección nativa a Locators y envían Izq/Der; el texto mostrado se lee del cuadro nativo (cada ~160 ms). |
| **Vibration: On / Off** | Igual sobre la fila Vibration (toggle nativo). |

Detalle de la implementación: la fila seleccionada del Options nativo está en la RAM EE en `0x0054F810`
(0 Audio/Video, 1 Cheat Codes, 2 Locators, 3 Vibration; verificado con diffs de states y watchpoint). El host lee
ese índice y calcula los taps D-pad necesarios (con wrap) antes de enviar Cross/Izquierda/Derecha.

## Opciones nuevas del port

| Fila | Valores | Aplicación | Persistencia |
|---|---|---|---|
| **Resolution** | 1x, 2x, 3x, 4x | En vivo con GS por software; con el card path (`PS2_GPU_HW=1`) el cambio de escala viva se rechaza y queda para el próximo inicio | `keys.ini`: `scale` (también lo lee el arranque; `PS2_SCALE` tiene prioridad) |
| **Text & Menus** | Soft, Sharp, Sharpest | Próximo inicio (los pipelines se compilan al iniciar) | `keys.ini`: `sharp_2d` (`PS2_SHARP_2D` tiene prioridad) |
| **Screen** | Windowed, Borderless, Fullscreen | En vivo (`apply_window_mode`), 1280×720 borderless en el monitor elegido | `keys.ini`: `window_mode` (`PS2_WINDOW_MODE` tiene prioridad) |
| **Widescreen** | No, Yes | En vivo para esta sesión | No se guarda (el default sigue en `settings.json`/launcher) |
| **Texture Filter** | Normal, Force Bilinear, Point | Próximo inicio (`PS2_BILINEAR` / `PS2_FORCE_BILINEAR`) | `keys.ini`: `texture_filter` |
| **Keyboard** | THDJ, PCSX2 | En vivo: escribe las 24 líneas estándar en `keys.ini` (plantilla PCSX2 = mapeo por defecto de PCSX2) | `keys.ini` (teclas) |
| **Back** | — | Cierra el overlay y envía Triángulo al Options nativo para volver al menú principal | — |

## Límites / no verificado

- El detector es específico de la pantalla Options de THDJ (SLUS-21456) a 640×447 y con el layout en inglés; otros
  menús (Help, Pausa, Audio/Video, etc.) no se tocan. Si el juego mostrara Options con otra relación de aspecto o
  layout, el reemplazo no se activa (se ve el original).
- El reenvío de las entradas originales depende de `0x0054F810` y de la secuencia de taps (hold 4 frames / resto 10);
  probado con estados copia de Options/Audio-Video/Vibration/Locators. No se probó Cheat Codes de punta a punta ni
  2P en esta pantalla.
- `Widescreen` se aplica en vivo pero no se persiste; `Text & Menus` y `Texture Filter` rigen desde el próximo
  inicio; `Resolution` con `PS2_GPU_HW=1` también rige desde el próximo inicio (el card path mantiene sus targets 1x).
- Probado en ventana Xvfb con present SDL (`PS2_SDL_RENDERER=1`, `PS2_GPU_HW=1`): teclado y mouse. No probado en
  Windows real, WebGPU present, mando físico ni con audio real.
- El overlay es del host: no modifica el ELF, los datos del juego, saves ni la card.
