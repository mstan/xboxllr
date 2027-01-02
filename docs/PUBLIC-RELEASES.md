# Beta releases

XboxLLR is beta. Blinx's playable public beta is tested through World 2;
end-to-end completion is not guaranteed. JSRF's public beta runs on the same
engine and has not been exhaustively playtested or tested end to end. Game
packages have separate public GitHub title releases. Use SemVer tags such as
`v0.5.0` and matching asset version labels for BlinxRecomp and JSRFRecomp;
keep the beta and playtesting notices. XboxLLR releases may contain the Dashboard ZIP, the build-tool ZIP or
both; retain the existing Dashboard download when only the toolkit changes.

Commit clean source first. Use separate output directories outside checkouts,
build and validate the native applications, then run the scripts below. They
refuse existing outputs and never package player state. No script changes GitHub
visibility or publishes automatically. Publish only the verified `assets/`
contents, never staging/build/QA directories.

Blinx and JSRF also have native Linux AppImages on their current title releases.
Use their matching Linux source kits and the pinned
[Linux packaging guide](https://github.com/mstan/xboxllr/blob/375d6d1be6938ebcfce24a2d8509d0d88b29353f/docs/NATIVE-LINUX.md).
The commands below describe the Windows release components.

For a multi-revision title, use the shared `tools/release_title.py` entry.
Pair each `--revision ID RUNTIME CACHE` with
`--revision-source-revision ID TITLE_COMMIT`, using the exact title commit
from that build. The package records each executable, cache, framework commit
and generation/input fingerprints separately in `BUILD-PROVENANCE.json`.
Retain these optimized binaries when their source commits land on default
history; packaging and merge metadata do not require another game build.

## Portable player linking

The optimized Windows build prefers LLVM-MinGW for native thread storage.
The reviewed x64 UCRT 20260616 archives embed their producer's absolute
source directory in libc++abi diagnostics. Prepare private link inputs once
before configuring the player, launcher and startup module. In PowerShell,
with the SDK root and a new absolute output directory supplied by the builder,
run

```powershell
python tools/prepare_llvm_mingw.py "$sdk/x86_64-w64-mingw32/lib" $privateLib
if ($LASTEXITCODE) { throw "Check LLVM-MinGW release inputs" }
$env:LDFLAGS = "$env:LDFLAGS -L`"$privateLib`""
```

Use the same library search path in the CMake executable and shared linker
flags if reconfiguring an existing tree. Keep the installed archives intact.
The package checks the compiler and runtime family, includes the LLVM notice,
and applies the usual binary path checks.

For Linux AppImages, configure with `-DCMAKE_SKIP_RPATH=ON` so the ELF
loader uses the packaged libraries without retaining local SDK paths.

## One XboxLLR release

Use **tools/release_xboxllr.py** to stage both components and combine their
verified assets and checksums in one output directory. It accepts the common
Dashboard arguments below plus `--tool-launcher <xboxllr.exe>` and
`--capstone-wheel <pinned-wheel>`. Use `--help` for the complete interface.
It packages the already validated Dashboard executable and build-tool EXE;
it does not compile or run games. Publish the combined `assets/` directory to
one `beta-<version>` prerelease. The two component packagers below remain useful
for development and are called by the combined command.

## Dashboard component

```powershell
python tools/release_dashboard.py `
  --version 2026.10.29.2 `
  --runtime-framework-revision <full-framework-commit> `
  --runtime-source-revision <full-framework-commit> `
  --runtime D:\Build\dashboard\native-title\Release\XboxDashboard.exe `
  --cache D:\Build\dashboard\CMakeCache.txt `
  --launcher D:\Build\launcher\Release\xlle_launcher.exe `
  --boot-intro D:\Build\boot\Release\xboxllr_boot_intro.exe `
  --storage D:\Build\storage\libxboxllr_storage.dll `
  --embed D:\Inputs\python-3.13.17-embed-amd64.zip `
  --runtime-dir D:\Inputs\reviewed-msvc-redist-x64 `
  --renderer D:\Build\prepared-d3d --ui D:\Build\prepared-ui `
  --dsp D:\Build\prepared-dsp `
  --notes docs/RELEASE-NOTES-BETA-2026.10.29.2.md `
  --output D:\Release\xboxllr-beta-2026.10.29.2
```

Supply additional `--runtime-dir` arguments for declared runtime DLL directories
when they are not adjacent to the executables. The checked DLL closure includes
SDL2 and the storage library. The script exports exact source and prepared
renderer/UI/DSP source, stages a pristine launcher/runtime package, attaches
corresponding source inside it, verifies the archive and writes SHA256SUMS.txt.
Users still supply Dashboard 5960 and its complete asset tree.

## Build tool component

Build `tools/windows-build-launcher` as described in [BUILD-TOOL](BUILD-TOOL.md).
Use an official Python embeddable archive and the pinned PyPI Capstone wheel:

```powershell
python -m pip download --only-binary=:all: --no-deps --platform win_amd64 --dest D:\Inputs capstone==5.0.9
python tools/release_toolkit.py `
  --version 2026.10.29.2 --launcher D:\Build\xboxllr-tool\Release\xboxllr.exe `
  --embed D:\Inputs\python-3.13.17-embed-amd64.zip `
  --capstone-wheel D:\Inputs\capstone-5.0.9-py3-none-win_amd64.whl `
  --output D:\Release\toolkit-beta-2026.10.29.2
```

The archive contains xboxllr.exe, embedded Python/Capstone, their notices, the
exact framework source snapshot and a hashed toolkit manifest. MSVC/CMake/Git
remain developer prerequisites. The toolkit is separate from the playable
Dashboard and does not contain original Xbox files.

## Blinx

Use `tools/release_title.py` with the same common arguments, plus
`--repo D:\Dev\BlinxRecomp --definition game.toml --name BlinxRecomp` and its
validated runtime/cache and alpha release notes. Initialize the title's pinned
framework submodule before exporting recursive source. Its gameplay profile
enables the RAM utility cache; cheats remain selectable and off by default.
Record the compiled runtime's exact framework and title source hashes with the
two `--runtime-*-revision` options. Packaging/docs-only follow-ups can differ;
the provenance must preserve that distinction.

## Validate and publish

The path validator scans every native payload, including redistributables, for
producer workspace, temporary, home and source paths. Unmodified official
redistributables can retain their upstream CI diagnostics and documentation
examples. `tools/official_redistributable_paths.json` binds each classified
reference to an exact payload hash and the official archive identity; changed
or unregistered files receive no classification. Actual producer roots take
precedence. The package report records these upstream references separately,
and redistribution preserves the vendor binaries and signatures unchanged.
The registered CPython archive checksum is published in its
[official SBOM](https://www.python.org/ftp/python/3.13.17/python-3.13.17-embed-amd64.zip.spdx.json).

Keep archive inventories, source/binary identities and smoke-test evidence.
Extract a disposable copy; verify the bundled interpreter, EXE commands and
normal first-run/profile/game flow without changing native saves. Unattended
games must be hidden and muted. Never run the pristine staging tree.

Create a GitHub draft release at the exact committed source, upload only the
asset files, compare the returned GitHub asset SHA-256 digests with SHA256SUMS.txt,
then publish after the required human regression check. Use one XboxLLR tag
`beta-<version>` for both components, and each game's separate `v<version>` tag.
Keep beta limitations
and user-supplied-input instructions in the release body. Verify unauthenticated
public access after publication. Existing private-preview history is historical.
