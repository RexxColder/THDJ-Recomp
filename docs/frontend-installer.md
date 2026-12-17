# Front-end, doble click e instalador (binario único)

`ps2run` (Linux/Windows) lleva el **código AOT del juego** (EE, VU, IOP IRX) y el **front-end** en el
mismo ejecutable. No hay proceso aparte: el front-end, el instalador y el juego corren en una sola
ventana.

## Arranque

- **Sin argumentos (doble click)**: abre el front-end. Si el binario es un *self-bundle*
  (`tools/ps2_disc_toolkit bundle`, disco embebido), como siempre juega directo.
- `ps2run --frontend [--settings archivo.json]`: igual, explícito. `--settings` tiene prioridad; si no
  se pasa, se busca `savedata/settings.json` junto al ejecutable, después `settings.json`, después
  `launcher/settings.json`, después en el directorio actual (`PS2_FRONTEND_SETTINGS` también sirve).
- Con argumentos de juego (`ps2run SLUS_214.56 --disc ...`) no pasa por el front-end: arranca directo.

## Settings que lee

El front-end entiende los dos formatos:

1. **Plano** (`runtime_dir`, `binary`, `elf`, `disc`, `game_dir`, `memcard`, `load_state`, `window`,
   `fullscreen`, `widescreen`, `env`, `env_extra`; rutas relativas a `runtime_dir`). Es el del deploy
   real (`launcher/settings.json`). No hay perfiles: `profiles`/`profile` viejos se ignoran; una sola
   ejecución con todo lo recompilado activo.
2. **Schema v2 del deploy portable** (`savedata/settings.json` vivo, `launcher/settings.json` como
   plantilla): `paths`, `video`, `audio`, `controllers`, `logging`, `advanced`. Las rutas son relativas
   a la raíz del deploy (la carpeta padre de `savedata/` o `launcher/`), y el entorno se deriva con el
   mismo mapeo que `launcher/settings_schema.py` (`to_env`).

Prioridad al buscar settings junto al ejecutable: `savedata/settings.json` (deploy portable) →
`settings.json` → `launcher/settings.json` → `settings.json` en el cwd.

## Detección: ¿hay juego instalado?

`frontend::game_present()` comprueba el boot ELF (`elf`) y el disco (`disc`): un archivo de imagen, o
una carpeta con `disc_manifest.tsv` (la carpeta de disco virtual). Si alguno falta o no existe, el
front-end abre directo en la pantalla **INSTALAR JUEGO** en vez de Jugar / Configuración / Salir.

## Pantalla INSTALAR JUEGO

- Navegador propio (no depende de diálogos nativos, anda en X11, Wayland y Windows): lista `..`,
  carpetas y archivos de imagen (`.iso`, `.img`, `.bin`, `.cso`, `.chd`, `.mdf`, `.nrg`).
- Controles: flechas/W-S o D-pad/stick, Enter/Cross o click para abrir una carpeta o elegir una
  imagen, Esc/Circle para subir de carpeta. Recuerda la última carpeta en `savedata/iso_dir.txt`.
- Al elegir una imagen corre, en un hilo (la ventana sigue respondiendo; no se puede cerrar mientras
  instala):

  ```sh
  python3 <root>/first_run.py --iso <imagen> --root <root> >> <root>/savedata/logs/install.log 2>&1
  ```

  `first_run.py` (modo `folder`, default) valida `SYSTEM.CNF`/`BOOT2` y el SHA-256 de la ISO, extrae el
  disco con `scripts/extract_disc.py` + `tools/ps2_disc_toolkit` a `data/disc/` (carpeta de disco
  virtual con `disc_manifest.tsv`) y corre `verify` contra la ISO; copia `data/SLUS_214.56` y
  `data/SYSTEM.CNF`, escribe `data/install.json` y actualiza `savedata/settings.json` (v2) con
  `paths.disc = data/disc/disc_manifest.tsv`.
- Exit 0: el front-end recarga los settings (pasando a `savedata/settings.json` si estaba usando la
  plantilla), muestra "Juego instalado. Ya podés jugar." y habilita **Jugar**. Exit distinto de 0:
  vuelve al navegador con el aviso y el detalle en `savedata/logs/install.log`.

`first_run.py` también acepta otros modos por línea de comando: `link` (sólo ELF/SYSTEM.CNF y la ISO
como `paths.disc`), `extract` (+ `IOP/`) y `full` (todo el disco con 7z, sin índice virtual).

## Lectura directa de la carpeta

El runtime acepta `--disc <carpeta>` o `--disc <carpeta>/disc_manifest.tsv` además de `--disc archivo.iso`:

```
[disc-folder] mounted extracted disc directory .../data/disc (30 extracted files, 1220880 virtual sectors)
[disc] .../data/disc/disc_manifest.tsv: 35 files, 1220880 sectors, layer 1 at 0
```

`data/` y `savedata/` del deploy no viajan en el paquete (`python3 setup.py --check/--package` los
excluye; sólo sus `LEEME.txt`); el paquete sí lleva `first_run.py`, `scripts/extract_disc.py`,
`scripts/chd.py` y `tools/ps2_disc_toolkit`.

## Ayudas de prueba (no son parte del producto)

| Variable | Efecto |
|---|---|
| `PS2_FE_ISO=<imagen>` | En la pantalla de instalación elige esa ISO y arranca la instalación al instante |
| `PS2_FE_AUTOPLAY=<ms>` | Elige Jugar a los N ms (sólo cuando el juego está listo: en la pantalla principal) |
| `PS2_FE_AUTOQUIT=<ms>` | Sale a los N ms (no mientras instala) |
| `PS2_FE_SCREEN=settings` | Abre Configuración al arrancar (si hay juego) |

## Limitaciones

- El instalador del front-end invoca **Python 3** y `first_run.py`/herramientas del deploy portable.
  En Linux está dentro del deploy; en un `THDJ.exe` de Windows sin Python todavía no instala: hay que
  cargar `data/` a mano (ELF + disco o carpeta con `disc_manifest.tsv`) o agregar Python. El front-end
  y la lectura de carpeta/ISO sí son portables.
- El deploy "real" de desarrollo (settings plano) no trae `first_run.py`; si le faltara el disco el
  front-end avisa "Falta first_run.py junto a ps2run". Para instalarlo usar el deploy portable.
