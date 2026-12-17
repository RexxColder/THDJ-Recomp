<div align="center">
  <img src="assets/thdj-banner.svg" alt="THDJ-Recomp — Tony Hawk's Downhill Jam (PS2) para PC" width="100%">
</div>

<div align="center">

[![Plataformas](https://img.shields.io/badge/Plataformas-Linux%20%7C%20Windows-4cc9f0?style=for-the-badge&labelColor=0b0d14)](#-empezar-a-jugar)
[![Estado](https://img.shields.io/badge/Estado-1P%20%2F%202P%20%C2%B7%2060%20fps-2a9d8f?style=for-the-badge&labelColor=0b0d14)](#-estado-actual)
[![EE + VU](https://img.shields.io/badge/EE%20%2B%20VU-100%25%20AOT-ff3b30?style=for-the-badge&labelColor=0b0d14)](#-recompilado-vs-emulado)
[![IOP](https://img.shields.io/badge/IOP-11%2F11%20AOT-2a9d8f?style=for-the-badge&labelColor=0b0d14)](#-recompilado-vs-emulado)
[![GPU](https://img.shields.io/badge/GPU-WebGPU%20%2B%20SDL2-7209b7?style=for-the-badge&labelColor=0b0d14)](#-arquitectura)
[![Licencia](https://img.shields.io/badge/Licencia-MIT-2a9d8f?style=for-the-badge&labelColor=0b0d14)](LICENSE)

**Tony Hawk's Downhill Jam (PS2 · SLUS-21456) recompilado estáticamente a un programa nativo de PC.**  
El código MIPS del juego se traduce a C++ en build time y el resto de la consola se emula:  
60 fps, ventana propia, front-end integrado y tu propio disco como única fuente del juego.

[**Características**](#-características) · [**Recompilado vs emulado**](#-recompilado-vs-emulado) · [**Arquitectura**](#-arquitectura) · [**Empezar a jugar**](#-empezar-a-jugar) · [**Compilar**](#-compilar-desde-el-código) · [**Limitaciones**](#-limitaciones-conocidas)

</div>

---

## ✨ Qué es THDJ-Recomp

**THDJ-Recomp** es un port nativo de *Tony Hawk's Downhill Jam* para PS2 basado en la arquitectura de
[`ps2-native-recomp`](https://github.com/exoteric33/ps2-native-recomp) (MIT): el **EE R5900** y los
**VU1/VU0** se recompilan estáticamente a C++ (AOT), el **IOP** se traduce con `ioprecomp`, y el hardware
de la consola (GS, SPU2, IPU, DMA, VIF, GIF) se emula en un runtime propio con presentación **WebGPU/SDL2**.

> [!IMPORTANT]
> El repositorio **no contiene datos del juego**: ni ISO, ni ELF, ni texturas, ni saves, ni capturas.
> Necesitás tu propio disco de *Tony Hawk's Downhill Jam* (PS2 USA, `SLUS-21456`) para compilar y jugar.

---

## 🎮 Estado actual

| Área | Estado |
|---|---|
| **Jugabilidad** | ✅ 1P y 2P split-screen · 8 ciudades · carrera, eventos, tutorial y career |
| **Rendimiento** | ✅ **60 fps** en carrera 1P/2P (medido headless/offscreen; ~13 ms de throughput) |
| **Contenido** | ✅ Menús, HUD, character select, pausa, Options, Load Game, videos Bink y Play Movie |
| **Video** | ✅ 4:3 nativo por defecto · widescreen opt-in · escala 1x–4x (1x fija con el card path `PS2_GPU_HW=1`) · filtro de texto · texture packs PCSX2 |
| **Saves** | ✅ Memory card PS2 (`BASLUS-21456Save0`) · quick save/load (F5/F8) · save states |
| **Audio** | ✅ SPU2 48 kHz estéreo · ADX/Bink · time-stretch sin cambio de tono si baja el ritmo |
| **Controles** | ✅ Teclado/mouse · gamepad SDL2 · mapeo editable en `keys.ini` |
| **Front-end** | ✅ Menú propio en la ventana del runner (Jugar / Configuración / Salir) · **instalador integrado en el binario único** (doble click → front-end; sin disco → elegir ISO → verifica y extrae a carpeta directa) · launcher GTK4 opcional · deploy portable |
| **Recompilado** | ✅ EE 100 % AOT (175/175) · VU 100 % AOT (116+5) · **IOP 11/11 IRX AOT** (default ON; 27 `break` no ejecutados) |
| **Portabilidad** | ✅ Linux nativo · Windows (llvm-mingw + SDL2 + wgpu-native; probado bajo Wine) |

---

## ⚡ Recompilado vs emulado

> **Recompilado AOT** = código MIPS del juego traducido a C++ en build time.  
> **Emulado/HLE** = hardware de la consola y servicios del sistema. Es una distinción de diseño: el GS no
> se “recompila”; lo que se lleva a nativo es su rasterizado (seam, opt-in).

| Componente PS2 | Cobertura | Estado |
|---|---|---|
| **EE R5900** | `████████████████████` **100 %** · 175/175 units AOT (2,87 MB) | ✅ Recompilado · `entries.txt` vacío · sin `[ee-live]` |
| **VU1 / VU0** | `████████████████████` **100 %** · 116 + 5 programas AOT | ✅ Recompilado · `PS2_VU_LIVE=0` · 2FF8 híbrido ON por defecto (`PS2_VU2FF8_AOT=0` lo apaga) |
| **IOP R3000** (11 IRX · 33.199 instr.) | `████████████████████` **99,9 %** · 33.172/33.199 palabras AOT | ✅ **11/11 IRX AOT por defecto** (`ioprecomp`) · 27 `break` de aserción nunca ejecutados · 0,17 % intérprete en delay-slots/cortes de slice |
| **GS / GPU** | — | 🎨 Emulado: GS software + card path WebGPU (`PS2_GPU_HW=1`) + present SDL2 · **seam 2F40 nativo** y **import de mallas VIF1 (Fase 1)** opt-in |
| **SPU2** | — | 🔊 Emulado nativo del chip · 48 kHz estéreo · ADMA · voces/ADPCM/ADSR/reverb |
| **IPU** | — | 🎞️ Emulado completo (THDJ no lo usa: 0 comandos; los videos van por otra vía) |
| **DMA / VIF / GIF** | — | 🔁 Emulados · VIF1 unpack, PATH1/2/3, MFIFO, fences, FBRST |
| **Kernel EE / timers / IRQ** | — | 🧠 HLE + runtime propio · save states v12 |
| **CDVD / disco / memory card** | — | 💾 HLE/emulado · lecturas del ISO del usuario o de **carpeta de disco virtual** (`disc_manifest.tsv`, lectura directa) · card PS2 con FAT real |

---

## 🧩 Características

| | |
|---|---|
| 🛹 **Juego completo jugable** | Carrera 1P y 2P split-screen a 60 fps; las 8 ciudades cargan y corren; tutorial y career con guardado. |
| 🖥️ **Front-end en la misma ventana** | Menú con logo THDJ, texto antialias FreeType (Noto Sans) y botones animados; *Jugar* arranca el juego en el mismo proceso y ventana. **Doble click en `ps2run`** lo abre; si falta el disco, pantalla **INSTALAR JUEGO** con navegador de ISO: verifica (`SYSTEM.CNF`/SHA-256), extrae a `data/disc/` (lectura directa) y habilita Jugar. |
| 🎛️ **Configuración visual** | Pantalla (ventana / sin bordes / completa) · Widescreen · Resolución 1x–4x (fija en 1x con el card path) · Texto y menús (suave/nítido/nítido máx) · Filtro de texturas (normal/forzar bilinear/point) · **Teclado (mando): plantilla THDJ o PCSX2**. Una sola ejecución, sin perfiles: todo lo recompilado (card path, IOP AOT, VU2FF8 AOT) va siempre activo. |
| 🪟 **Modos de ventana** | Ventana resizable, borderless en el monitor elegido y fullscreen desktop (`PS2_WINDOW_MODE`, `PS2_MONITOR`, `PS2_WINDOW_W/H`). |
| 🧵 **Texture packs PCSX2** | Reemplazo de texturas por identidad `<TEX0Hash>-<CLUTHash>-<bits>`, PNG/DDS, cache en disco, HD 2x/4x/8x y toggle en caliente. |
| 💾 **Guardado** | Memory card PS2 real (con copia segura), quick save/load F5/F8, F9 con reporte y snapshot opcional (RAM, VRAM, draws). |
| 🎮 **Controles** | Teclado/mouse o gamepad SDL2; 2P con segundo mando en el puerto 2; `keys.ini` recargable; deadzone configurable. |
| 🎵 **Audio** | Modelo SPU2 completo a 48 kHz estéreo; WSOLA time-stretch cuando el juego no llega a tiempo real. |
| 📦 **Binario único + deploy portable** | `ps2run` = código AOT del juego + front-end + instalador en un solo ejecutable. Deploy autocontenido (`data/`, `savedata/`, `first_run.py`, `tools/ps2_disc_toolkit`, `.desktop`, `install game.sh`); launcher GTK4 (Linux) opcional para settings avanzados. |
| ⚡ **AOT agresivo** | **EE 100 % AOT · VU 100 % AOT · IOP 11/11 IRX AOT** (por defecto); HLE de kernel con `Copy`, `OSD2`, handlers INTC/DMAC y state v12. |
| 🌐 **Multiplataforma** | Runner portable Linux/Windows (`ps2run`); en Windows: llvm-mingw + SDL2 + wgpu-native (D3D12 o Vulkan), sin MSVC. |
| 🧪 **Diagnóstico** | `PS2_SNAPSHOT=1` + F9 (RAM EE/IOP/VU, VRAM, draws), `PS2_TRACE_*`, `[pace]`, `PS2_GIFCENSUS`, tests sintéticos de VIF/DMA/GIF/SPU2/kernel. |

---

## 🏗️ Arquitectura

```mermaid
flowchart TB
  subgraph DISC["💿 Tu disco (SLUS-21456)"]
    ISO["ISO / ELF extraído localmente"]
  end

  subgraph AOT["⚡ Recompilado AOT (build time)"]
    EE["EE R5900<br/>175/175 units AOT"]
    VU["VU1 116 + VU0 5<br/>microprogramas AOT"]
    IOP["IOP R3000<br/>11/11 IRX AOT (ioprecomp)"]
  end

  subgraph RT["🧠 Runtime C++20 · ps2run"]
    SCHED["Scheduler · HLE kernel EE<br/>save states · memory card"]
    HW["GS · SPU2 · IPU<br/>DMA · VIF · GIF"]
    SEAM["Seam WebGPU (opt-in)<br/>2F40 + import mallas VIF1"]
  end

  subgraph HOST["🖥️ Host"]
    GPU["WebGPU compute painter<br/>card path + present SDL2"]
    AUD["Audio SDL2 48 kHz"]
    IN["Teclado · mouse · gamepad"]
    FE["Front-end mismo proceso<br/>Jugar · Config · Instalar ISO<br/>(extrae a data/disc)"]
  end

  ISO --> EE
  ISO --> VU
  ISO --> IOP
  EE --> SCHED
  VU --> SCHED
  IOP --> SCHED
  SCHED --> HW
  HW --> GPU
  HW --> AUD
  SEAM --> GPU
  FE --> SCHED
  IN --> SCHED

  classDef aot fill:#3b1518,stroke:#ff5a3c,color:#ffe3da,stroke-width:1.5px;
  classDef emu fill:#172638,stroke:#4cc9f0,color:#d9f4ff,stroke-width:1.5px;
  classDef host fill:#14251f,stroke:#2a9d8f,color:#d6f6ef,stroke-width:1.5px;
  class EE,VU,IOP aot;
  class SCHED,HW,SEAM emu;
  class GPU,AUD,IN,FE host;
```

**Flujo:** tu ISO se verifica y se extrae a una carpeta de disco virtual (lo hace el instalador del
front-end, o `first_run.py`/`scripts/port.sh`) → el código MIPS se traduce a C++ (AOT) → el runtime
ejecuta el juego, emula el hardware y presenta el cuadro por **WebGPU/SDL2**. El **seam nativo** reemplaza draws
puntuales del GS (hoy 2F40) con raster WebGPU de píxel exacto; el importador de mallas VIF1 es la Fase 1
para generalizarlo (opt-in, sin cambiar el camino por defecto).

---

## 🚀 Empezar a jugar

> [!NOTE]
> THDJ-Recomp **no distribuye el juego**. Usá tu propio disco original o tu propia copia de PS2.

1. Conseguí tu imagen de **Tony Hawk's Downhill Jam (USA, SLUS-21456)** (`ISO`/`BIN`/`CUE`/`CHD`).
2. **Opción A — desde el código:** compilá con `scripts/port.sh` (abajo) y arrancá el runner.
   **Opción B — deploy portable:** usá el launcher GTK4 (Linux) → *Deploy* → crea `ps2run`, `data/`,
   `savedata/`, `THDJ-Launcher.desktop` e `install game.sh`. El binario `ps2run` lleva el código AOT del juego y el
   front-end adentro: **doble click (sin argumentos) abre el front-end**. Si el disco no está instalado, el front-end
   abre en **INSTALAR JUEGO**: elegí tu ISO y el instalador la verifica y la extrae a `data/disc/` (carpeta con
   `disc_manifest.tsv`, lectura directa sin ISO); después **Jugar** queda habilitado. También sirve
   `ps2run --frontend --settings launcher/settings.json`.
3. En el menú del runner: **Jugar** (boot power-on en la misma ventana) → **Configuración** para pantalla,
   resolución, texto y filtro de texturas.
4. En el juego podés usar teclado/mouse o mando; la card se guarda en `savedata/` si usás deploy, o en
   `--memcard` si arrancás a mano.

### Teclas y botones

| Tecla | Acción |
|---|---|
| **F1** | Menú rápido del port (activado por defecto en el runner; el `env` del deploy lo apaga con `PS2_NO_F1=1`) |
| **F2** | Estilos de imagen (crisp / smooth / soft / sharp) |
| **F5 / F8** | Quick save / quick load (requiere la misma card) |
| **F9** | Reporte (con `PS2_SNAPSHOT=1` guarda snapshot de RAM/VRAM/draws) |
| **F11** | Pantalla completa |
| **Flechas / Enter / Esc** | Navegación del front-end y menús |
| **Triángulo** | Volver en los menús del juego (respetando la UI de PS2) |

Mando: A=✕, B=○, X=□, Y=△, LB/RB=L1/R1, gatillos=L2/R2, Back=Select, Start=Start, D-pad y sticks
(2P: segundo mando en el puerto 2 → Multi-Player → Join). Más detalle en [`docs/keys.md`](docs/keys.md).

---

## 🛠️ Compilar desde el código

**Requisitos (Linux):** `clang++` (C++20), CMake ≥ 3.21, Ninja, SDL2, FreeType (opcional: sin él el
front-end usa la fuente pixel), Python 3; GTK4/PyGObject sólo para el launcher. El juego se traduce desde
tu disco; **nada del juego se commitea** (`generated/`, `games/`, `build/` están ignorados).

```bash
# Traduce el ELF/VU del disco y compila el runner nativo (Linux)
scripts/port.sh thdj /ruta/a/tu/THDJ.iso

# El binario queda en build/native-thdj/ps2run
# Front-end integrado (también abre con doble click, sin argumentos, si hay settings.json o launcher/settings.json):
./build/native-thdj/ps2run --frontend --settings /ruta/a/settings.json

# O directo a un state/carrera, GV por software:
./build/native-thdj/ps2run games/thdj/disc/SLUS_214.56 \
  --disc games/thdj/disc.iso --game-dir games/thdj --memcard mi_card.ps2 --window
```

**Windows:** llvm-mingw (Clang) + SDL2 + wgpu-native; **MSVC no está soportado** (el runtime usa
builtins vectoriales de Clang). Guía completa: [`docs/windows-build.md`](docs/windows-build.md).

> [!TIP]
> El binario compilado **no contiene el juego**: el C++ generado (EE, VU, IOP AOT) se produce a partir de
> tu disco y queda en `build/`, fuera de git.

---

## ⚙️ Variables útiles

| Variable | Qué hace |
|---|---|
| `PS2_GPU_HW=1` | Card path WebGPU experimental (deploy; `0` = GS por software) |
| `PS2_SCALE=1..4` | Escala de resolución interna (1x 480p · 2x 720p · 3x 1080p · 4x 4K). Con `PS2_GPU_HW=1` (card path) se ignora y queda en 1x |
| `PS2_SHARP_2D=0..2` | Filtro de texto y menús: `0` suave · `1` nítido · `2` nítido máx |
| `PS2_KEYBOARD_TEMPLATE=thdj\|pcsx2` | Plantilla de teclado para el mando (PCSX2: flechas, WASD, IJKL, QE, 1/2/3/4, Enter/Backspace) |
| `PS2_BILINEAR=0` | Point sampling global (equivalente a *Bilinear OFF* de BT3-Recomp) |
| `PS2_FORCE_BILINEAR=1` | Fuerza bilinear aunque el GS pida point |
| `PS2_WINDOW_MODE=0/1/2` | Ventana resizable / sin bordes / pantalla completa (+ `PS2_MONITOR`, `PS2_WINDOW_W/H`) |
| `PS2_VU_LIVE=0` | Sin intérprete/JIT vivo de VU: VU1/VU0 100 % AOT |
| `PS2_VU2FF8_AOT=0` | Apaga el slice AOT del VU1 2FF8 (por defecto ya está **ON**) |
| `PS2_IOP_AOT=0` | Apaga el AOT del IOP y vuelve al intérprete (por defecto corren los **11 IRX AOT**; `=1`/lista por nombres también sirve) |
| `PS2_TEXPACK=<dir>` | Pack de texturas PCSX2 (misma identidad que PCSX2) |
| `PS2_SEAMGPU=40,310` | Seam nativo WebGPU del batch 2F40 (modo exacto, opt-in) |
| `PS2_SEAMMESH=1` | Import de mallas VIF1 para el seam (Fase 1, opt-in) |

---

## 🗺️ Hoja de ruta

- [x] **EE R5900 100 % AOT** — 175/175 units, 2,87 MB, sin `[ee-live]` en marcha normal
- [x] **VU1/VU0 100 % AOT** — 116 + 5 programas; 2FF8 híbrido opt-in
- [x] **Carrera 1P y 2P a 60 fps** — 8 ciudades, tutorial/career, videos Bink
- [x] **Front-end = launcher e instalador en el binario único** — doble click abre el front-end; sin disco pide la ISO, la verifica y la extrae a `data/disc/` (lectura directa); launcher GTK4 y deploy portable incluidos
- [x] **Sin perfiles, una sola ejecución** — card path (`PS2_GPU_HW=1`), IOP 11/11 AOT y VU2FF8 AOT siempre activos; resolución fija en 1x con el card path
- [x] **Portabilidad Windows** — cross-compile llvm-mingw + prueba bajo Wine
- [x] **Mods de video** — escala 1x–4x, filtro 2D, modos de ventana, filtros de textura
- [x] **IOP AOT completo** — 11/11 IRX AOT por defecto (33.172/33.199 palabras; 27 `break` no ejecutados; A/B idéntico)
- [ ] **Seam nativo general** — hoy 2F40 exacto + import de mallas VIF1 Fase 1 (opt-in)
- [ ] **Pack PCSX2 real** probado de punta a punta (PNG/DDS sí; falta pack público real/mips/ZIP)
- [ ] **Bug #1** — franja izquierda/terreno faltante en carrera (en investigación; el relleno actual es cosmético)

---

## ⚠️ Limitaciones conocidas

- **Bug abierto #1:** en la carrera (p. ej. 0:34, frame ~24500) la franja izquierda/inferior queda negra o
  rellena de forma plana: el terreno/fondo (tarjeta 2F40 finita) no cubre esa zona. El `fill_edge_void` actual
  **es cosmético**; el default es **4:3** (`widescreen: false`) porque el present 16:9 recortaba la zona inferior.
  Evidencia y descartes en los docs de desarrollo del port. **Sigue abierto.**
- **IOP:** 11/11 IRX corren AOT por defecto; quedan 27 palabras `break` de aserción que caen al intérprete sólo si algún camino las ejecuta (no se ejecutaron en las pruebas).
- **Seam nativo:** cobertura exacta del batch 2F40 (1P/2P) + importador de mallas VIF1 Fase 1; **no es** un
  renderer general ni reemplaza al GS emulado.
- **Windows:** compilado y probado bajo Wine; falta prueba en PC Windows real con D3D12/DXC, audio/mando físico.
  No hay soporte MSVC.
- **Launcher GTK4:** sólo Linux; el runner (`ps2run`) es portable.
- **Instalador en Windows:** el front-end y la lectura de ISO/carpeta son portables, pero la
  instalación desde el front-end invoca `first_run.py` + `tools/ps2_disc_toolkit` (Python 3); en un
  `ps2run.exe` sin Python hay que cargar `data/` a mano. Detalle en
  [`docs/frontend-installer.md`](docs/frontend-installer.md).
- **3P/4P:** la versión retail PS2 es 2P; no hay multitap ni modos de 3/4 jugadores.
- **Contenido de pruebas:** las 8 ciudades y el tutorial/career se probaron; los 157 eventos no se completaron
  todos en las pruebas automatizadas.

---

## 📚 Documentación

- [`docs/frontend-installer.md`](docs/frontend-installer.md) — binario único: doble click, front-end, pantalla INSTALAR JUEGO y lectura directa de carpeta
- [`docs/keys.md`](docs/keys.md) — teclado, mouse, gamepad y `keys.ini`
- [`docs/sound-pad.md`](docs/sound-pad.md) — audio SPU2, time-stretch, pad
- [`docs/windows-build.md`](docs/windows-build.md) — compilación cruzada Windows (llvm-mingw, SDL2, wgpu-native)
- [`README` original de ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp) — toolchain y
  flujo general de recompilación
- [`LICENSE`](LICENSE) — MIT

---

## 🙏 Créditos y licencia

- **Base:** [`ps2-native-recomp`](https://github.com/exoteric33/ps2-native-recomp) de **exoteric33**, sobre
  [`ps2-web-recomp`](https://github.com/snuri00/ps2-web-recomp) de **Samir Nuri** — MIT.
- **Referencia de ingeniería:** **BT3-Recomp** (GPL-3.0) para auditorías, ideas de seam/render y comparación
  de HLE/IOP; el código de este port es propio salvo las atribuciones correspondientes.
- **Terceros:** SDL2 (zlib), wgpu-native (MIT/Apache-2.0), FreeType (FTL/GPLv2), Noto Sans (SIL OFL 1.1),
  xxHash (BSD-2-Clause) y el resto de dependencias del README upstream.
- **THDJ-Recomp** no está afiliado a Activision ni a los autores del juego. *Tony Hawk's Downhill Jam* y sus
  marcas pertenecen a sus dueños. Este repositorio **no incluye** ISO, ELF, texturas, saves ni capturas del
  juego: necesitás tu propio disco para compilarlo y jugarlo.
- Licencia del código de este repositorio: **MIT** (ver [`LICENSE`](LICENSE)).

---

<details>
<summary>🇬🇧 <b>English summary</b></summary>

<br>

**THDJ-Recomp** is a native PC port of *Tony Hawk's Downhill Jam* (PS2, SLUS-21456), forked from
[`ps2-native-recomp`](https://github.com/exoteric33/ps2-native-recomp) (MIT). The PS2's **EE R5900**
(175/175 translation units) and **VU1/VU0** (116 + 5 programs) are statically recompiled AOT to C++; the
**IOP** modules are translated with `ioprecomp` (**11/11 IRX AOT enabled by default**, 33,172/33,199 words,
27 never-executed assert `break`s), and the remaining hardware (GS, SPU2, IPU, DMA, VIF, GIF) is emulated
in a C++20 runtime with **WebGPU/SDL2** presentation.

- **Bring your own disc:** no ISO, ELF, textures, saves or game captures are included.
- **Playable:** 1P and 2P split-screen at 60 fps, all 8 cities, tutorial/career, Bink videos, memory card
  saves, quick saves, texture packs, gamepad/keyboard/mouse (THDJ or PCSX2 keyboard template), same-window
  front-end with built-in ISO installer (double-click), GTK4 launcher and portable deploy.
- **One binary, one run:** `ps2run` carries the game's AOT code plus the front-end and installer; double-click (no arguments) opens the front-end and, when no disc is installed, an **INSTALL GAME** screen picks your ISO, verifies it and extracts it to a disc folder (`data/disc/disc_manifest.tsv`, read directly without the ISO). No profiles: card path, IOP AOT and VU2FF8 AOT are always on.
- **Video options:** internal scale 1x–4x (fixed at 1x with the `PS2_GPU_HW=1` card path), 2D sharpening, window modes (windowed/borderless/fullscreen),
  bilinear/point overrides, optional PCSX2 texture packs.
- **Status:** one open visual bug (left/bottom void in races, the game's finite 2F40 backdrop; fill is
  cosmetic), native WebGPU seam limited to batch 2F40 plus VIF1 mesh import Phase 1 (opt-in), Windows tested
  under Wine with llvm-mingw (no MSVC). EE, VU and IOP game code are all AOT by default.
- **License:** MIT. Not affiliated with Activision.

</details>
