# Native title driver receipts

`tools/native_title.py` accepts definitions and private path JSON outside the
framework checkout. Relative profile/seed paths resolve against the definition;
private paths resolve against their JSON file. The binding profile must select
the exact XBE SHA256. The dashboard definition selects owned retail 5960, not an
upstream dashboard substitute.

The optional private `console_settings` path selects an authenticated,
EEPROM-bound boot-settings artifact prepared by `native_console_settings.py`.
It contains no signing keys, does not change the existing signing-input format,
and is shared console input rather than title-specific behavior. A title that
never requests the encrypted game-region setting does not require this file.

`PILOT_NETWORK = "OFFLINE"` selects a shared native network-service owner through
an explicit `network` binding family. It requires native scheduling and IO/USB
OFF, exact original entry proofs and a complete guarded boundary around
unadmitted private-object consumers. `ORIGINAL` remains the default for existing
titles. Offline initialization and cleanup are separate from cable state,
signed-in users and online tasks; selecting this owner does not qualify live
services or admit raw disk/NIC accesses.

Content mounts and guest DOS drive links have separate owners. The content
device always resolves to the verified read-only image directory. With
`content.drive_owner = "HOST"` (the default), startup also creates the declared
`content.drive` link. `"TITLE"` leaves guest links for original title code to
create. The dashboard selects TITLE because it maps C: to writable partition 1
and Y: to its read-only content on partition 2; pre-seeding C: for content would
make its original C: creation collide. Older generated headers retain HOST.

A title can declare `[content.source] kind = "fatx"`, its partition number,
root `include` names and `required_directories`. The normal launcher then accepts
an original raw or QCOW2 HDD image, reads the selected executable for identity
validation and imports only those declared original files. The shared storage
driver holds the source read-only. Imported content is separate from writable
native save storage. No extracted-file or build-tool setup is required.

Use `prepare`, `configure`, `build`, then `run`. Preparation records the selected
profile hash, selected binding families, canonical generation-proof fingerprint
and complete generated-file hashes. Selected families must match nonempty actual
admissions in the generation manifest. Configure refuses an older
preparation under a changed profile. Configuration and build receipts bind the
definition, profile, generation manifest, generated directory, and final binary.
A manually generated/built tree has no implicit receipt adoption: run it through
the driver workflow before using driver launch. These are local consistency
checks, not signed attestations or a security boundary against an actor editing
both artifacts and receipts.

`generation.unit_max_functions` and `unit_max_bytes` bound generated compilation
units without changing function bodies. `partition` applies these budgets to a
verified existing preparation and records the transform, retaining the previous
generation/preparation receipts. It does not retranslate code or change service
proofs. Configure and build again after changing the partition. Fresh `prepare`
uses the same policy automatically; oversized single functions remain intact.

`bind` adds or refreshes reviewed whole-service bindings in a verified existing
preparation. It reruns every previously admitted family against the original
XBE and selected profile, then refreshes the preparation receipt. Removing an
existing admission requires a fresh preparation. Previous generation/preparation
receipts are retained in `binding-history`. Configure/build follow the refresh;
CPU translation is reused. A failed refresh cannot be launched as a valid new
preparation. An incomplete-bind marker blocks configuration, build and launch
even if a failed binder changed no artifacts. A successful full bind clears the
marker; a fresh preparation clears it only after all selected admissions pass.

`recover --recovery plan.json` adds reviewed original function bodies to an
existing preparation without translating the whole title again. The plan uses
`xboxllr.native-function-recovery.v1`, binds the original image SHA256 and gives
each extent's original/new boundary, body hash and reason. New indirect roots
also set `new_entry`. The dashboard's `native-recovery.json` is an example.
The pinned CPU donor lowers the selected bodies; all previously selected
bindings are revalidated in a temporary candidate. Existing service admissions
must remain unchanged. Unchanged CPU units and common headers retain their
bytes, including line endings, so the compiler can reuse their objects.

Only a validated candidate is published. `recovery-history` retains the plan,
previous artifacts and compiler diagnostics. A failed staged recovery leaves
the live preparation unchanged; an interrupted publication leaves an explicit
marker that blocks configure/build/run until its retained history is restored
or a fresh preparation succeeds. Repeating an already applied identical plan
is a no-op. Configure and build after a successful recovery; the old executable
is deliberately stale. Retain source-derived discovery seeds for fresh
preparations as well. Recovery does not establish runtime coverage of a root.

Each launch copies the verified executable and adjacent DLLs into a unique run
stage and verifies the staged executable hash before creating the process.
Driver mutations into a marked stage or its descendants are rejected. Future
ordinary builds therefore do not replace a running owner's executable.

`run --input-replay path.txt` copies a native controller replay into the same
immutable stage and records its SHA256 in the stage and launch/result receipts.
This selects the existing replay input backend for that run, without changing
the title definition or requiring a rebuild. Lines use milliseconds since first
poll and 36 hex digits of Xbox pad state, or `disconnected`; the backend retains
its existing parser and connection handling. Source-file edits cannot alter an
already staged replay. Other launches keep their selected normal input source.

`run --capture` uses the existing direct GPU present readback once per second,
saving images in the run's `captures` directory. Captures are diagnostic I/O and
must be disabled for frame-rate measurements. Both options configure only this
launch; the build and selected native contracts remain unchanged.

Owner launches are visible, have normal audio, and have no deadline. `--detach`
leaves the process open. Automated launches require `--automated --launcher`
and the existing `LNG_SCRIPT` / `LNG_TEST_HIDDEN` interface to press Play in the
hidden shared launcher. The game remains owned by the driver, hidden and muted;
it cannot detach. Use the native loopback interface or finite input to stop it.
Elapsed-time cutoffs are unsupported.
Select the same `--profile OPTIMIZED --kind PLAYER` when running a title built
with those settings. `run --stage-profile FIRST_SWAP END_SWAP` optionally writes
one aggregate DSP elapsed attribution at exit for that source-swap interval.
The DSP runs on a separate worker; its elapsed share is not an exclusive frame
partition, and unmeasured components remain unattributed. This does not enable
the development cost ring or a listener.
The authored tests mock process creation: they do not validate dashboard boot,
rendering, input, audio output, or native performance.

Trusted title registries can expose gameplay mods through `[mods].switches`.
Each declaration names a bundled manifest, package/feature pair and an
uppercase `key`; the launcher passes `XLLE_PILOT_TITLE_MOD_<key>=0|1`. A switch
feature may author one `choice` option (2-8 lowercase values, never `0`/`1`)
for mutually exclusive alternatives; the title then receives `0` when the
feature is off and the selected value otherwise. The compiled title registry
implements the behavior through the existing mod interface and must reject
unknown values. Packages do not load executable code. Manifests must target the
exact title ID and XBE hash and use
`mods/preloaded/packages/<package>/1.0.0/manifest.toml`. Blinx's legacy
`[game]` profile selects the same target as native-title `[title]` metadata.

Use `[launcher.defaults."<package>/<feature>"] enabled = true` for a title
default; a saved explicit OFF always wins. Keep the manifest's generic default
false. Both development and packaged launchers apply the same defaults and
selection mapping, and release staging includes the declared manifest. A title
without switches gets no extra controls or environment entries.

The engine owns compilation and linking policy. The shared quick command uses
MinGW/Ninja on Windows, no optimization or IPO, and a shared compiler cache.
Legacy per-title CPU/link overrides are ignored. MSVC quick builds use
incremental linking; MinGW uses ordinary linking. See [named native builds](NATIVE-BUILD.md).

For the normal edit/build/run loop, configure once with the chosen link profile,
then repeat only `build` and `run` while editing shared runtime sources. Those
edits do not require prepare, bind, partition or a fresh build directory. The
build system recompiles affected objects and reuses the rest. Configure again
when changing the title definition, generated admissions, private build inputs
or link policy. CMake handles ordinary build-script dependency regeneration;
explicit configuration is useful after adding notice source files (below).

`build --with-checks` builds the shared `pilot_native_iteration` target and
writes the normal executable-bound receipt in one invocation. This target
includes the title, runtime contract fixture and, for XAudio2 builds, the
independent audio reference/DirectSound fixtures. It builds check executables;
run the selected CTests separately. A failed build does not refresh the launch
receipt. This keeps a single dependency traversal for compatible targets and
avoids a second receipt-only application build. Ordinary `build` continues to
build just the title. Retain the engine's quick policy through the development loop.

Notice trees remain part of each native build. Their individual output files
and source dependencies now drive copying, including builds with no relink.
Unchanged inputs need no copy command or content comparison. Changed files and
missing staged notices rebuild their affected group; content is copied
byte-for-byte. Configure again when introducing new nested notice files so
Visual Studio loads the refreshed dependency inventory before building.
Removed source notices may leave surplus old
notice files in an existing build, so release packaging should use a clean stage.

The command propagates the child's exit status after the normal close path.

## Source-bound title calls and resident media

Title mod ABI3 supports statically bound guest function entry/exit callbacks.
The title profile selects IDs with exact XBE body extents and SHA-256 proofs;
`static-title-functions-v1` retains each original body and generates a trusted
lookup table. Calls preserve the complete native CPU context and borrowed
stack frame. A supplied result must satisfy the source-proved stack cleanup.
Only registered originals can be invoked; packages contain data rather than
executable replacement code. `pilot_title_functions` and the binding tests
exercise cleanup, nested context preservation and invalid profile rejection.

The optional resident media service preloads bounded immutable disc files while
keeping actual read handles and file identity. Guest share restrictions, file
cursors, asynchronous completion and nonbuffered fallback remain enforced.
Memory/budget/preparation failures keep original media I/O. This removes disc
access cost only: it does not establish decoded-resource readiness or an instant
area transition. Title-specific resource HLE needs separate source proofs and
actual wall-time, GPU/audio and gameplay-state validation. Loading presentation
must remain while real resource work is pending.

## Compiled movie component costs

Development/QA `cost_ring` retains 65,536 accepted source swaps from guest
entry, queried in pages of up to 4,096 rows. `first`, `latest` and `dropped`
make lost history explicit. The first interval is retained. Host interpolation
presents do not create source rows. Player builds compile the markers out.

Original `PSGSFD00`, `PSGSFD_I`, `PSGSFD_B` and `PSGSFD_P` section data selects
the MPEG component. These are not the whole Sofdec SDK or its `.text` wrappers.
Original compiled bodies retain one active interval through nested component
calls; outgoing calls and known scheduler waits suspend it. Registration uses
actual OS threads, including callbacks. Per-swap `section_ns` sums exclusive
component host elapsed time across them; simultaneous threads can overlap,
and OS preemption remains included. This is not a thread CPU-time counter.

`section_transitions`, the separate clock-probe floor estimate and measured
transition bookkeeping expose observer cost. They do not silently subtract
an estimate from the raw value. Cheap marker overhead is not fully measured.
The clock estimate uses the minimum of batched mean read costs because
consecutive reads may share a clock tick; it is not a guaranteed error bound.
Open scopes crossing a swap remain charged to each interval. Unsupported
interpreter/mod/nonlocal paths, scope errors, late endpoint corrections and
thread-table overflow are explicit; incomplete attribution cannot establish
a below-gate result. A positive decision also needs probe uncertainty and
thread overlap considered, rather than counting instrumentation as a win.

`movie_drawn` marks a successful packed-YUV draw in the interval, including
intermediate targets. `movie_picture` marks a changed source texture
identity/revision, not final RGB pixel equality or all Sofdec playback states.
A zero revision is unknown. `period_ns` is the configured guest display period,
with the original `present_interval` reported separately. No texture readback
or continuous capture is required.

For a comparison baseline, shared `build_title.py` and `native_title.py`
accept `--section-clocks OFF` in DEVELOPMENT/QA builds. Pass the same choice
to `native_title.py run` so the build receipt matches. Only section clocks and
their state updates are bypassed; original decoder execution and whole-frame,
YUV and wait records remain. Queries report `section_clock_enabled=false`.
Zero section costs in this profile mean measurement is disabled. They are no
evidence that decoder work was removed. Cheap marker calls remain and are a
limitation of the comparison; player builds compile the markers out entirely.

New preparations derive the private section data from the original image.
To reuse a verified preparation in a separate build output, the existing
`native_cpu_helpers.py --source-generation ... --output ... --title ...`
copy operation accepts `--image` for the original image, installs markers and
publishes coherent generation/preparation receipts. It verifies the source
receipt and original image identity and never mutates the source preparation.
