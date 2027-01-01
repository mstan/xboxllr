# Shared native source build

Native titles are the root CMake default. Use one engine command for each
admitted title, from a recursive engine checkout and the player's original
game image. Keep that image read-only. Generated original code stays in the
build tree and is never committed.

On Windows install Python 3.11+, MinGW-w64 GCC/G++, Ninja, ccache, CMake 3.21+,
Rust with the `x86_64-pc-windows-gnu` target. SDL2 is built from pinned public source;
an external SDK can be selected with `--sdl2-dir` and must pass the same release path scan. The command accepts explicit tool paths; its defaults use MSYS2 MinGW-w64 and
the standard CMake installation. Use matching host SDKs on Linux, including
the DXVK Native and FAudio paths described in [the Linux guide](NATIVE-LINUX.md).

For optimized Windows builds, put the x86-64 LLVM-MinGW `clang.exe` and
`clang++.exe` pair on PATH. The title compiler uses Windows thread-local
storage directly for the generated registers. The shared dependency build
still uses GCC. Without a compatible LLVM-MinGW pair the title uses GCC too.
Explicit `--cc` and `--cxx` selections take precedence.

```powershell
git clone --recursive https://github.com/mstan/xboxllr.git G:\Dev\xboxllr
python G:\Dev\xboxllr\tools\build_title.py --title G:\Dev\JSRFRecomp\native-title.toml --image G:\Games\JSRF\default.xbe --paths G:\Profiles\jsrf-inputs.json --work-root G:\Build\Xbox --cache G:\Build\XboxCache --jobs 2
```

The title checkout supplies its revision metadata, seeds and hook bodies. For
the existing Blinx `game.toml`, add `--definition-adapter tools/game.py:title_data`
and `--function-extents config/revisions/ntsc-u/function-extents.json`;
this reads its existing definition function and records the source hash. It
does not invoke the title's private build pipeline. Moving title definitions
to one schema is separate migration work.

`--image` accepts a supported ISO/XISO or original XBE. A raw XBE needs its
complete asset directory declared as `media_root` in `--paths`. Optional console
identity, signing inputs and save keys are documented in [Setup](SETUP.md);
declare their original-derived paths in that file when the selected title
needs them. SDKs and these original inputs are the external prerequisites.
Machine-local prepared libraries, symbols and generated code are not inputs.
With an original `eeprom` and supported original `signing_kernel` dump in the
paths file, the command derives private save-signing material and console
settings using the committed recipes. It retains writable console/settings
copies under the title state directory and preserves the supplied originals.

The tracked [source pins](../tools/native_sources.json) supply the translator,
renderer, vertex decoder, audio DSP, symbol database and shared launcher.
The command prepares them with engine recipes, builds the DSP and symbol CLI,
extracts symbols from the original image, generates title code, then builds
the game and shared launcher. A private cache venv installs the pinned
[generation dependency](../tools/native_requirements.txt). Downloads, Cargo,
compiler cache, generated code and state are all under the selected work/cache
roots. Every title reuses those same dependency builds and ccache directory.

The engine defaults to QUICK for every title: no optimization or IPO, MinGW/Ninja
on Windows. Existing per-title optimization/link settings are ignored. The
configuration is called Release internally for compatibility with existing
targets, but its compiler flags are `-O0 -DNDEBUG` (MSVC: `/Od /DNDEBUG`). The
launcher follows the same selected policy. Add `--profile OPTIMIZED` for an
optimized game, launcher and audio DSP. This reuses the existing build tree,
generated code and shared dependency cache; it replaces cached quick flags.
Release staging requires the optimized profile, optimized compiler
flags and a matching optimized build receipt and executable hash, including
every additional title revision. QUICK builds are for development and owner
previews only; they must never be released.

| Named build | Selection | Interpreter and diagnostics |
| --- | --- | --- |
| Native player | Default; `--kind PLAYER`, preset `native-quick` | Missing code runs in the counted interpreter; no review endpoint, TCP transport or cost ring is compiled |
| Native development | `--kind DEVELOPMENT`, preset `native-development` | Counted interpreter; opt-in review endpoint; development cost ring on |
| Stop-on-miss QA | `--kind QA_STOP_ON_MISS`, preset `qa-stop-on-miss` | Missing original code stops; modified code can still execute in the interpreter |
| LLE reference | CMake preset `reference-lle` | Explicit original-machine CPU/device build, separate from native player builds |

Presets select policy; native presets also need the generated directory and
source dependencies supplied by the command. Player environments cannot turn
off the interpreter. Its portable implementation is linked into the game;
misses, interpreted instructions and patched-code entries are counted.

Startup and exit print an always-available `[PATH]` record with native entries,
interpreted entries/instructions, fallbacks, misses and the selected build.
Native kernel services and the Direct3D translation are host implementations;
the audio DSP still runs its emulated program and CPU misses run interpreted
original x86. The report does not claim those retained paths are native.

The command prints the built game/launcher paths and writes `paths.json` beside
the build/state tree. Add `--play` to start through the shared launcher, with
the verified original image prefilled. `--play --automated --debug-port <port>`
keeps the run hidden and muted and requires the launcher's existing `LNG_SCRIPT`
and `LNG_TEST_HIDDEN` interface to press Play; it never bypasses the launcher.
Keep mod selection in an isolated `mod_selection` path for unattended checks.
Use the native loopback interface to inspect and stop that owned run. There is
no elapsed-time cutoff. A build alone does not establish gameplay or owner acceptance.

Source labels use compiler prefix remapping: Rust maps the user home, toolchain sysroot, Cargo registry, generated target cache and work roots; GNU/Clang C/C++ builds map the corresponding engine, cache, generated and UI roots. Player links omit vendor debug sections while retaining symbols for diagnostics; MSVC PDB references use a basename. Both Windows and Linux release stagers scan every staged PE/ELF binary, including UTF-16 strings, and reject host build paths. Use `tools/native_release_paths.py <binary-or-stage> --report <json>` for the same offline check.

Signing and authenticated console-setting locations are runtime inputs only: the shared launcher supplies `XLLE_PILOT_SAVE_KEYS_FILE` and `XLLE_PILOT_CONSOLE_SETTINGS_FILE`. They have no compiled-in path or generator-directory fallback. Missing runtime input fails explicitly. No change to native fast-path defaults is included.

MinGW player products link compiler runtimes statically to avoid redistributing vendor source paths from runtime DLLs. Native Windows builds use the Windows 10 inbox XInput 1.4 API rather than bundling a redistributable controller DLL. The pinned SDL2 source build is shared by every title and retains its license notice.


## Shared native defaults

Every native title selects the native CPU capability query, guarded DSP DMA,
bounded DSP graph cache, callback poll wait, GPU movie upload and buffered input
replay reader. Title manifests and environment variables do not select these
paths. Original device execution remains the named root `REFERENCE` build.

Generation produces image-bound CPU applicability and poll-unit inventories.
A revision without a discovered capability query records that fact and the raw
opcode candidates; unknown code still reaches the counted interpreter with the
configured Xbox CPUID. Reviewed callback polls may park the host. Unknown poll
shapes keep their original comparisons and branches, with counted fallbacks.
An isolated or Session DSP context retains its existing guarded path, and movie
layout/resource/backend guards retain the CPU upload. None of these guards is a
title off-switch.

The startup and exit `[NATIVE PATH]` JSON records all six selections, actual
native entries, fallback counts by reason, and poll qualification/inventory.
`ready` means selected at startup; `not-observed` means no use was observed in
that run. Input replay is not applicable when no replay was selected. Those
states do not claim a feature was exercised. Player launches leave recording
and diagnostic rings off. Public Blinx/JSRF release admission still requires an
optimized build and a clean staged-binary path scan.
