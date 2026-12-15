# ioprecomp: the IOP's IRX modules translated to C++

`ioprecomp` turns a MIPS I (R3000A) IRX module into a C++ unit that the IOP interpreter
runs as a fast path (`runtime/src/iop/iop_native.hpp`).  It is the IOP counterpart of
`eerecomp` and `vurecomp`, and it never links game data into the source tree: the output is
generated from the user's disc into the build folder.

## What it writes

For one module:

- a dense entry table, one `uint16_t` per word of `[code_start, code_end)`: an entry id for
  every instruction the scheduler may resume at, `0xFFFF` for a delay slot (executed inline
  with its branch) and `0` for a word left to the interpreter (`break`, `syscall`, COP0, an
  unknown opcode, a branch whose delay slot cannot be translated);
- a `unit(Cpu &, base, entry, budget)` that runs from the entry until a call, a jump, a
  return, a slice boundary or a thread switch, and leaves `c.pc`/`c.npc` for `execute()`;
- a `ModuleInfo` (name, file hash, code-word hash, fixed base, range, unit, entries) and a
  static initialiser that calls `native::register_modules`.

The unit is continuation-passing: it never calls another guest function from C++.  At a
`jal`/`jr`/`jalr` it sets the guest registers and `c.pc` and returns; `execute()` then runs
the target (translated, HLE or interpreter) and the scheduler, interrupts, save states and
HLE blocking calls keep working exactly as with the interpreter.

## Usage

```sh
ioprecomp SIO2MAN.IRX --name SIO2MAN --base 0x20000 \
    --out build/iop_aot/iop_sio2man.cpp --header build/iop_aot/iop_sio2man.hpp
```

- `--name`: display name and the `ps2::iop::gen_<name>` namespace.
- `--base`: the module's fixed load address.  THDJ's addresses are in the README table below.
- `--code-start`/`--code-end`: override the auto-detected code range.
- `--raw`: the input is a flat word image (the differential test), not an ELF.
- `--allow-partial`: emit even when some words stay with the interpreter (the tool prints
  them and exits 1 without this flag).
- `--dump-functions`: print the function map (entry, exports, `jal`/`j` targets, `lui`+
  `ori`/`addiu` pointers).  The map is report-only; codegen uses the dense entry table.

CMake integration: configure with `-DPS2_IOP_AOT_IRX=<folder with *.IRX>`; the default
`PS2_IOP_AOT_MODULES` translates THDJ's 11 modules at the bases in the table below (override it
with e.g. `-DPS2_IOP_AOT_MODULES="SIO2MAN:0x20000;SIO2D:0x21100"` for other games).  The `ps2run`
target gets the generated files; without `PS2_IOP_AOT_IRX` nothing is generated and every module
stays in the interpreter.

Runtime flags: `PS2_IOP_AOT` (default: every translated module, the same as `1`/`all`/`on`; empty
or unset also means all; `0`/`off`/`none` disables the fast path; or a comma-separated list of
module names), `PS2_IOP_AOT_TRACE=1`, `PS2_IOP_AOT_FAIL=1` (a hash/base/code mismatch or a fallback
aborts).

## THDJ's IRX modules

The addresses come from the game's own loader log (`[iop] module ... at 0x...`); the tool
reports the coverage.  All modules are MIPS I; the only words left to the interpreter are
the `break` instructions (27 in total, none in SIO2MAN).

| module | base | code range | translated | interpreter |
|---|---:|---|---:|---:|
| SIO2MAN | 0x20000 | 0x0000..0x0C60 | 792/792 | 0 |
| SIO2D | 0x21100 | 0x0000..0x1940 | 1616/1616 | 0 |
| DBCMAN | 0x23F00 | 0x0000..0x20C0 | 2096/2096 | 0 |
| MC2_D | 0x29100 | 0x0000..0x31E0 | 3182/3192 | 10 break |
| DS2U_D | 0x2DF00 | 0x0000..0x2010 | 2044/2052 | 8 break |
| CDVDSTM | 0x30600 | 0x0000..0x4010 | 4092/4100 | 8 break |
| LIBSD | 0x35300 | 0x00B0..0x4760 | 4523/4524 | 1 break |
| SDRDRV | 0x3AD00 | 0x0000..0x1080 | 1056/1056 | 0 |
| FILEIO | 0x3CB00 | 0x0000..0x6B48 | 6866/6866 | 0 |
| RAD_IOP_SIDE | 0x50300 | 0x0000..0x0CBC | 815/815 | 0 |
| EZPCM | 0x51500 | 0x0000..0x5F28 | 6090/6090 | 0 |

All 11 modules are translated by default and enabled in the runtime by default (the `break`s are
assertion traps and are not executed in boot, race, 2P or state loads; they remain in the
interpreter as the exact fallback if a trap fires).

## What is exact

Every operation follows `runtime/src/iop/cpu.cpp`: wrapping `add`/`sub`, the division rules
(including division by zero and `INT32_MIN / -1`), `LWL/LWR/SWL/SWR`, signed and unsigned
comparisons, `HI/LO`, branch conditions read before the delay slot (including a delay slot
that writes the register the branch just read), `jalr rd, rs` with the target saved before
`rd` is written, `bltzal`/`bgezal` linking even when not taken, and the interpreter's
decoded-as-nop cases (`sll`/`addiu`/... with `rd`/`rt` 0, `CACHE`, `SYNC`).  The load delay
is not modelled, exactly as in the interpreter.

## Limits

- **Fixed base.**  The translation bakes the relocated `lui`/`addiu` literals and the
  `j`/`jal` fields for `--base`; the runtime only attaches the module when the loader put it
  at that base and the hash of the code words in RAM matches.  Base-relative translation and
  a base table for other games are future work.
- **No self-modifying code.**  A native store that reaches the translated range disables the
  translation (and logs it); the current segment finishes with its compiled copy.  SIO2MAN
  does not modify its code.
- **`break`/`syscall`/COP0** stay in the interpreter (zero in SIO2MAN; the 27 `break`s of
  the other modules are the reason the table above is not 100%).
- **Branch-likely** (MIPS II, opcodes 0x14-0x17) is left to the interpreter together with its
  delay slot: the interpreter's decode table does not implement it, and its delay slot must
  never become an entry.  THDJ's modules have none.
- **The generated C++ is derived from Sony/ps2sdk code and the game's disc.**  It goes to
  the build folder, never to git, and is not distributed.
- The tool's design was informed by BT3-Recomp's IOP work (`tools/iop/README.md`,
  `irx_functions.py`, GPL-3.0): the function-map seeds (exports, `jal`, pointer pairs) and
  the code range ending at the import/export tables.  No code was copied; the runtime there
  uses a C++ call stack and an exception-based cooperative scheduler, which does not fit
  this tree's scheduler, so this implementation uses continuation-passing instead.
