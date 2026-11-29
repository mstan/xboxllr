# Guarded title-file patches

An installed package may patch bytes when a title file is read after startup.
Enable its feature through the normal Mods selection. Packages contain data;
callbacks and executable host code still come only from compiled plugins.

```toml
[[patch]]
feature = "stage-data"
space = "file"
path = "media/stages/data.bin"
offset = 4
expected = "04050607"
replacement = "a405a607"
```

`path` is relative to the mounted original title content, uses either slash
separator, and is case-insensitive. Absolute paths, drive prefixes, traversal,
empty components, alternate streams and wildcard names are rejected. Offsets
are nonnegative 64-bit file offsets; expected and replacement hex strings must
have equal lengths, from 1 through 65,536 bytes. The usual package target and
feature selection checks still apply. Overlapping claims for the same canonical
file are rejected.

The complete expected-byte guard is checked before any bytes in a read buffer
change, even when the read returns only part of a patch. Matching returned slices
use the shared mod core's guarded transaction. A failed guard leaves the buffer
unchanged and stops the read with a clear error. The original files and the
resident/read-through caches stay unchanged. Synchronous, cached, resident and
asynchronous reads receive the same overlay before their completion is published.

If changed bytes are loaded into guest RAM, only the actual differing byte spans
invalidate compiled function dispatch. The existing patched-code interpreter
handles those functions; unrelated functions remain compiled. A selected mode
that cannot execute modified code must reject the change rather than accept
ineffective bytes.

File overlays currently use the native file service on Windows and Linux.
The original-driver file-service selection reports content patches as
unavailable before applying any operation in that patch plan. Memory/image-only
plans remain supported there. This is a remaining read-service integration gap.
