# Thumbnail Disk Cache Limit

Approved scope for the v1.8.0 Beta 2 follow-up: the SKSE launcher offers a
Thumbnail disk cache limit of 128, 256, 512, or 1024 MiB, defaulting to 256 MiB,
and Reset to default. Display used disk bytes against the applied limit.

## Automatic limit supersession (2026-12, tattoos-per-row Phase 2)

Owner decision on 2026-11-26: prefer an automatic disk limit derived from the
active thumbnail tier and installed texture count. Automatic selection never
exceeds 1024 MiB and may step the tier down for smoothness before extending
limits. The launcher still exposes Clear / Build, and a manual limit path may
go up to 4096 MiB when the player opts in. Changing tattoos-per-row or the
automatic tier must not wipe or rebuild the cache folder. See
`docs/plans/configurable-tattoos-per-row.md` and
`docs/superpowers/specs/2026-10-15-scrollable-tattoo-grid-design.md`
(Current gallery contract).

A dedicated ThumbnailCacheSetting validates integer `thumbnailDiskCacheLimitMiB`
and persists through PluginConfigFile, preserving unrelated keys. Missing values
use 256; invalid values report failure and fall back to 256. Automatic mode is
the preferred default path after Phase 2; GPU cache budgets stay 64 entries /
16 MiB unless a later measured change says otherwise.

Launcher actions schedule work through NativeThumbnailRuntime. The source mutex
serializes the cache budget change and oldest-file pruning with disk loads,
stores, builds and clears. No deletion or config write occurs during rendering.
Startup applies the stored budget through the same scheduler before browsing.
Limit changes, build and clear are mutually exclusive. Pending and failed states
are visible; selecting a value again retries a failed operation. On prune failure
the previous limit remains active and the config is untouched. On config save
failure the source attempts to restore the previous budget; files already evicted
remain disposable. If restoration also fails, failure remains visible and runtime
status reports the actual new budget. Selecting a limit again retries persistence.

Validation covers config types/ranges and preservation, immediate shrink/oldest
entry eviction, scheduler deferral, conflict guards, startup application and
failure/retry. Debug and Release full CTest suites run sequentially. In-game
launcher interaction and filesystem permission behavior need a manual smoke test.
