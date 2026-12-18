# SlaveTats UI Roadmap

This file is the durable source of truth for **project direction and milestone scope**.

Shared terminology and workflow concepts belong in [CONTEXT.md](CONTEXT.md). Architecture, build, and testing details belong in [DEVELOPMENT.md](DEVELOPMENT.md). GitHub issues and pull requests track concrete execution status.

## Project goal

Make day-to-day SlaveTats management fast and practical from a native in-game UI while keeping **SlaveTatsNG as the authoritative tattoo runtime**.

## Product principles

1. **SlaveTatsNG remains authoritative.** Do not reimplement tattoo ownership, slot allocation, synchronization, or pack semantics in the UI layer when SlaveTatsNG already owns them.
2. **Respect external overlays.** External slots remain visible but read-only unless an explicit future design changes that rule.
3. **Keep runtime access behind typed boundaries.** Native UI and workflow models must not call JContainers, SlaveTatsNG, or optional third-party DLLs directly.
4. **Preserve stale-handle safety.** Session-local tattoo handles must be revalidated against the requested actor before mutation.
5. **Prefer deterministic workflow state.** UI callbacks express intent; model and runtime layers own state transitions and scheduled execution.
6. **Keep milestones reviewable.** Do not silently fold unrelated features into the active change.
7. **Preserve compatibility first.** Existing pack metadata and SlaveTatsNG defaults survive apply and edit flows unless explicitly changed.
8. **Treat synchronization failure as partial success.** When storage mutation already succeeded, retry synchronization without silently repeating writes.
9. **Keep optional integrations strictly optional.** Integrations such as FLICK, SmoothCam, and SLO Aroused NG must degrade cleanly with zero hard dependencies or ESP masters.

## Implemented capabilities (v1.9.0)

- **Native slot-first workflow:** Player and deliberately selected loaded NPCs (via **Choose NPC** within 2048 units, no silent fallback to Player) across Body, Face, Hands, and Feet.
- **Full SlaveTatsNG appearance & safety:** Diffuse color, alpha, glow color, emission strength, glossiness, specular strength, pack-declared `glowTextureOptions` / `bumpOptions`, Lock / Unlock, non-default domains, stale-handle validation, and synchronization-only retry.
- **Visual catalog browser:** Scrolling gallery with configurable `3–8` tattoos per row (default `4`), click-to-preview with safe Save / Undo / Cancel isolation, Favorites, area-scoped Recently Used, Appearance Presets, Saved Tattoo Loadouts, and Glow / Bump / Gloss / Applied filters.
- **Camera & presentation:** Left/Right browser placement, FOV-aware Player framing with SmoothCam handoff, persistent per-side camera views, and optional FLICK launcher entry.
- **Bounded memory & fast thumbnails:** Zero-copy DDS decoding, bounded GPU cache released automatically on browser close and game load, automatic/manual `64–512` px thumbnail tiers, bounded disk cache with Build / Cancel / Clear controls, and `[MemoryStats]` telemetry.
- **Asset verification:** In-game **Verify Tattoo Packs (JSON & DDS)** modal auditing loose and BSA-backed textures against pack JSONs and exporting `SlaveTatsUI-AssetAudit.txt`.
- **Optional SLO Aroused NG Reactive Tattoos:** Dynamic binding to `SexlabArousedNG.dll` with per-slot Player reactive Color, Alpha, Glow, and optional hourly arousal gain persisted in SKSE Co-Save (`'STUI'` / `'REAC'`), using non-persistent SKEE scalar updates with 0% idle CPU when unused.
- **Hotkey Conflict Detection Bridge:** Embedded zero-hook Tier 1 passive conflict scanner (`keybind-core` + `RE::ControlMap`) with automatic Tier 2 upgrade when `KeybindInspector.dll` (`'KBI1'` v1) is present, running off the render thread with `SlaveTatsUI.json` self-exclusion.
- **Localization:** Runtime language switching (`en`, `zh-CN`, `ko`, `ja`) plus drop-in external `.tsv` catalogs without rebuilding.

## Candidate future work

These are candidates, not committed milestones:

- **NPC Reactive Tattoos:** Extend optional SLO Aroused NG reactive rules beyond the Player to nearby tracked NPCs with strict actor/distance budgets.
- **Additional camera controls:** Evaluate extra camera presets or defaults only if framing plus Center / Reset View proves insufficient.
- **Pause-world toggle:** Evaluate separately because it affects menu and input ownership.

## Out of scope unless deliberately promoted

- Replacing SlaveTatsNG as the tattoo runtime;
- Editing external overlays owned by other systems;
- Arbitrary tattoo-pack authoring inside the runtime UI;
- Unrelated RaceMenu overlay management;
- Broad refactors that do not support an active goal.
