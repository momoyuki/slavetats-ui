# SlaveTats UI Roadmap

This file is the durable source of truth for **project direction and milestone order**.

Implementation details belong in `docs/superpowers/specs/` and `docs/superpowers/plans/`. Current terminology and shared mental models belong in `CONTEXT.md`. GitHub issues and pull requests track execution status, but should not replace this roadmap.

## Project goal

Make day-to-day SlaveTats management fast and practical from a native in-game UI while keeping **SlaveTatsNG as the authoritative tattoo runtime**.

The target experience is a slot-first workflow where users can inspect current overlays, browse installed packs, apply or replace tattoos, edit appearance, remove tattoos safely, and eventually manage more than the Player without returning to MCM for routine work.

## Product principles

1. **SlaveTatsNG remains authoritative.** Do not reimplement tattoo ownership, slot allocation, synchronization, or pack semantics in the UI layer when SlaveTatsNG already owns them.
2. **Respect external overlays.** External slots are visible but read-only unless an explicit future design says otherwise.
3. **Keep runtime access behind typed boundaries.** Native UI and workflow models must not call JContainers or SlaveTatsNG directly.
4. **Preserve stale-handle safety.** Session-local tattoo handles must be revalidated against the requested actor before mutation.
5. **Prefer deterministic workflow state.** UI callbacks express intent; model/runtime layers own state transitions and mutation.
6. **Keep milestones reviewable.** Do not silently fold unrelated features into the active milestone.
7. **Preserve compatibility first.** Existing pack metadata and SlaveTatsNG defaults should survive apply/edit flows unless the user explicitly changes them.
8. **Treat synchronization failure as a partial-success case when storage mutation already happened.** Retry synchronization without silently repeating writes.

## Current baseline

The native workflow currently supports:

- Player Current Slots for Body, Face, Hands, and Feet;
- empty, SlaveTats-managed, and external slot states;
- catalog browse, search, source/section/area filters, and pagination;
- DDS thumbnails from loose files and BSA archives;
- configurable Tattoo Browser tattoos-per-row (3–8, default 4) with square cards;
- automatic / manual thumbnail tier (64–512) and automatic disk-cache sizing
  with Cancel Build, Clear confirmation, and stage-timing logs (PR #30, #32, #33, #35;
  in-game 1080p / 1440p / 4K acceptance still owner-gated);
- apply and replace with explicit confirmation;
- remove with synchronization retry behavior;
- Edit Appearance for diffuse color and visible alpha;
- stale-handle validation before appearance mutation;
- native SKSE Menu Framework integration.

This baseline is the foundation. Future milestones should extend it instead of creating parallel workflows.

---

# Milestones

## Active UI integration — FLICK presentation host

**Status:** Complete

**Design:** `docs/superpowers/specs/2026-10-14-flick-ui-design.md`

Add an optional FLICK entry point that opens the existing Menu Framework
browser, and improve the left-side presentation of all workflow screens.
Reuse the current model, scheduler, service, and SlaveTatsNG runtime. Camera control and
hover-to-apply preview are separate future decisions because they affect game
state outside the current UI boundary.

The FLICK launcher and unified presentation were merged into `main` in PR #15.
The in-game acceptance checklist was completed on the merged candidate.

---

## vNext.1 — Full SlaveTatsNG 0.8 Appearance

**Status:** Complete

**Design:** `docs/superpowers/specs/2026-09-13-native-advanced-appearance-design.md`

Bring the applied-tattoo appearance model and native editor up to the SlaveTatsNG 0.8.x material feature set.

### Required fields

- [x] `glow` — emissive RGB color
- [x] `glowTexture` — glow/detail texture metadata
- [x] `emissiveMult` — emissive intensity
- [x] `glossiness`
- [x] `specularStrength`
- [x] `bump` — bump/normal texture metadata

### Required implementation slices

- [x] Extend Core tattoo snapshot/model fields.
- [x] Extend runtime snapshot/readback from JContainers.
- [x] Extend typed appearance update request and validation.
- [x] Add verified runtime writes for editable advanced fields.
- [x] Preserve synchronization-only retry semantics.
- [x] Extend Edit Appearance with Material / Emission controls.
- [x] Preserve read-only texture metadata initially for `glowTexture` and `bump`.
- [x] Extend local tattoo JSON parsing so 0.8.x metadata is not discarded.
- [x] Add Core, Runtime, Workflow, Adapter, parser, and in-game regression coverage.

### Acceptance target

A SlaveTatsNG 0.8.x tattoo with emissive/material metadata can be applied without losing pack-defined values, inspected after application, edited through the native appearance editor where supported, saved safely, and re-synchronized without corrupting unrelated slot state.

### Explicitly deferred

The following are not required to complete vNext.1:

- Lock / Unlock
- Domain selector
- NPC targeting
- live actor preview while dragging controls
- arbitrary glow/bump texture path editing
- favorites / recently used
- appearance presets

---

## vNext.2 — Lock and Domain

**Status:** Complete

Close two important SlaveTats workflow gaps without expanding actor targeting yet.

### Lock / Unlock

- [x] Expose current `locked` state for SlaveTats-managed slots.
- [x] Add a safe Lock / Unlock mutation path.
- [x] Revalidate tattoo ownership before mutation.
- [x] Preserve external-slot read-only behavior.

### Domain support

- [x] Stop treating `default` as the only user-facing domain.
- [x] Discover available domains through the MO2-resolved catalog boundary.
- [x] Add a domain selector/filter where it improves browse/apply behavior.
- [x] Preserve the selected/applied tattoo's real domain in slot snapshots.

### Acceptance target

Users can manage locked state and browse/apply tattoos outside the default domain without weakening current slot safety guarantees.

---

## vNext.3 — Actor Targeting

**Status:** Complete

**Design:** `docs/superpowers/specs/2026-09-17-native-actor-targeting-design.md`

Move the native workflow beyond the hard-coded Player target while preserving the same slot-first model.

### Candidate targets

- [x] Player
- [x] Nearby Actor snapshot (nearest-first, capped at 10)
- [x] Selected/explicit NPC — merged in PR #17; all seven in-game checks passed (checks 1–4 and 7 before merge; checks 5–6 confirmed on 2026-10-15: unavailable NPC did not fall back to Player, and a stale Refresh result did not overwrite the newer selection; see `docs/superpowers/plans/archive/2026-10-15-explicit-npc-targeting.md`).
- [x] Follower-oriented target convenience using the player-teammate flag — merged in PR #18; in-game discovery, Search, Refresh, Close, exact selection, and switching targets passed.

### Required safety work

- [x] Actor identity must be explicit in every typed request.
- [x] Slot snapshots must remain actor-scoped.
- [x] Stale completions from a previous actor selection must not update the current view.
- [x] Actor 3D/load state and synchronization constraints must be handled deliberately.
- [x] Never fall back silently to the Player if a requested NPC cannot be resolved.

### Acceptance target

The same browse/apply/edit/remove workflow works for a deliberately selected loaded actor without cross-actor handle or state leakage.

---

## vNext.4 — Workflow Quality of Life

**Status:** Complete

**Active design:** `docs/superpowers/specs/2026-10-10-controlled-material-texture-selection-design.md`

**Release baseline:** The accepted capabilities checked below are being prepared
for public testing as `v1.8.0-beta.1`. This release does not mark the remaining
unchecked candidates complete.

Add convenience features only after the full appearance model and actor-scoped runtime behavior are stable.

Candidates:

- [x] Live actor preview with throttling/debounce and explicit synchronization policy
- [x] Favorites
- [x] Recently used tattoos
- [x] Appearance presets
- [x] Saved tattoo sets / loadouts
- [x] Applied-only browser filter
- [x] Glow / Bump / Gloss catalog badges and filters
- [x] Controlled alternate glow/bump texture selection

These are convenience features, not compatibility prerequisites. The complete
vNext.4 acceptance record is maintained in the controlled material texture
selection spec.

---

## vNext.5 — Visual Tattoo Browser

**Status:** Complete for the approved vNext.5 interaction on
`codex/ui-improvements-stability`. The user reported no issues in the final
in-game pass on 2026-10-18, including all three requested Preview, NPC, and
camera test groups. On 2026-10-28 the user reported that RAM/VRAM testing
passed; no numerical measurements were supplied. Revisit performance if
needed during actual use.

The 2026-10-16 UI refinement consolidates nearby NPCs and Followers into one
Choose NPC picker beside Player, with an explicit 2048-unit discovery radius.

The catalog preview now uses click-to-preview and selection, with
Ink/Glow/Glossy draft controls and explicit Save/Undo semantics. The approved
transaction and nonpersistent visual-backend contract is recorded in
`docs/superpowers/specs/2026-10-16-catalog-hover-preview-design.md`; implementation
was deployed and accepted in game. Hover shows only the card tooltip and outline;
it does not change the Actor. The user confirmed a Preview save/load cycle and
later reported that quicksave/autosave/co-save, NPC Preview with Undo/Cancel/In Use,
and camera checks had no problems on 2026-10-18. Acceptance record:
`docs/superpowers/plans/archive/2026-10-16-catalog-hover-preview.md`.

**Design:** `docs/superpowers/specs/2026-10-15-scrollable-tattoo-grid-design.md`,
`docs/superpowers/specs/2026-10-15-browser-position-and-camera-design.md`

Improve the Browse screen for visual selection: a scrolling gallery on a
desktop-width panel, readable names, and bounded thumbnail work for visible
rows. This remains in the existing SKSE Menu Framework browser with the Actor
visible beside it. The original vNext.5 acceptance used about six columns and
192-pixel cached thumbnails (in-game pass 2026-10-18; RAM/VRAM report
2026-10-28 without numerical measurements). The 2026-12 tattoos-per-row follow-up
supersedes that fixed density: player-chosen 3–8 columns (default 4), square
cards, and an automatic/manual thumbnail tier with automatic disk-cache sizing.
See `docs/superpowers/plans/archive/configurable-tattoos-per-row.md` and the Current gallery
contract in `docs/superpowers/specs/2026-10-15-scrollable-tattoo-grid-design.md`.
Code is on `main` via PR #30, #32, #33, and #35 (plan status synced in PR #36);
in-game acceptance at 1080p / 1440p / 4K remains owner-gated. The catalog gallery
still fits each DDS's visible alpha region into its card, with padding and a zoom
limit; source textures and applied tattoos are unchanged.

Clicking a tattoo shows an uncommitted preview on the exact Actor Target;
Undo or Close restores the prior visual state. The actor-scoped transaction
and save/co-save safety design are implemented and passed the user's final
in-game checks. The browser position can be selected as Left or Right in the
Menu Framework launcher. Camera compatibility is a separate slice: SmoothCam
ownership and a game-thread turntable were implemented and validated together.
The first camera QA pass is limited to Player; selecting an NPC restores normal
camera control while the NPC tattoo workflow remains available.
The Player camera initially used one side-aware framing request retaining the
captured angle and distance; PR #34 (`5ce8d72`) upgraded automatic first-open
Player framing to FOV-aware body-fill composition with perspective frustum
validation and bounded lateral framing, and reasserts the owned free-camera pose
via `PlayerCamera::Update()` on each write. The user confirmed the Left and Right
menu positions in-game.
The user confirmed camera close/restore and SmoothCam behavior in game on
2026-10-18. The final pass also covered the first gesture on both menu sides
with SmoothCam without a reported issue.

**Camera follow-up (implemented and accepted in game):**
On the first Player browser opening in a game session, use the configured
initial Center composition (the current side-aware Whole body framing until a future setting
exists). On later openings, restore the last browser orbit, pan/focus, and zoom
for that menu side so repeated tattoo comparisons do not require re-framing.
Keep separate Left and Right views. The user-approved 2026-10-31 follow-up now
persists bounded translation-relative view preferences across game restarts and
save loads, superseding the original session-only requirement. Lifecycle reset
still discards live ownership and queued gestures without deleting preferences.
Closing the browser still restores the captured game camera. No raw pointer,
world-space position, or NPC camera state is persisted.
The camera spec defines the capture point and invalidation; SmoothCam handoff
was included in the user's final in-game pass. This session recall needs no new setting;
user-adjustable initial framing is now in scope after the user's 2026-10-17
screenshot feedback. The launcher stores bounded horizontal offsets separately
for Left and Right. They affect the first automatic composition for a side when
no session view is remembered; later openings recall that side's last view.

---

## Delivery record — v1.8.0 Beta 2 & v1.8.0

**Status:** Complete — `v1.8.0-beta.2` and `v1.8.0` are tagged and shipped.
PR #21 and PR #22 merged and hosted CI passed. The focused
[integration plan](docs/superpowers/plans/archive/2026-10-18-vnext5-integration-beta2.md)
tracked branch review, pull request, hosted CI, release tagging, and artifact
smoke testing. The 2026-10-31 follow-up initially shipped a bounded Thumbnail
disk cache limit (`128/256/512/1024 MiB`, default `256`) with pruning (later
superseded by Phase 2 automatic sizing up to `1024 MiB` and manual overrides up
to `4096 MiB` in PR #30/#32/#33); GPU budgets stay unchanged. See the
[design](docs/superpowers/specs/2026-10-31-thumbnail-disk-cache-limit-design.md)
and [archived plan](docs/superpowers/plans/archive/2026-10-31-thumbnail-disk-cache-limit.md).
The same approved follow-up persists Thumbnail BG and separate Left/Right Player
Browser views, with Reset saved Player views to restore initial-framing behavior.
See the [design](docs/superpowers/specs/2026-10-31-browser-preference-persistence-design.md)
and [archived plan](docs/superpowers/plans/archive/2026-10-31-browser-preference-persistence.md).

---

## UI localization — language switching

**Status:** Complete — merged via PR #23 and PR #26, shipped in `v1.8.0`.

Add a launcher language selector for English, Simplified Chinese, Korean and
Japanese, with persisted selection, external UTF-8 catalogs and English
fallback. Keep runtime identifiers and pack/user content unchanged. Font glyphs
remain owned by SKSE Menu Framework.

**Plan:** [Language switching](docs/superpowers/plans/archive/2026-11-02-language-switching.md)

---

## Future UI settings to evaluate

These are candidates, not committed milestones. Evaluate them against the
accepted vNext.5 interaction; the [SlavetatsUIPzx settings comparison](docs/superpowers/research/2026-10-17-slavetatsuipzx-settings.md)
records the reference behavior and source links.

- **Click preview toggle (implemented):** The launcher **Live Preview** toggle
  (`LivePreviewSetting`) is already implemented on `main` (PR #30), allowing
  users to disable or enable click-to-preview while keeping Save, Undo, and
  save/co-save isolation intact.
- **Additional camera controls:** Consider saved offset, zoom, FOV, or rotation
  defaults only if framing plus Center/Reset View proves insufficient. Avoid a
  large settings panel without a demonstrated need.
- **Pause-world toggle:** Evaluate separately because it changes menu and input
  ownership, not just presentation.

---

# Known upstream/runtime concerns

These are not necessarily SlaveTats UI features, but they can affect acceptance testing and debugging:

- SlaveTatsNG overlay cleanup behavior must be regression-tested when replacing/removing tattoos with glow, bump, alpha, specular, or emissive state.
- SlaveTatsNG synchronization has historical threading and actor-3D-load constraints; UI code must continue routing work through the appropriate scheduled runtime boundary.
- Custom RaceMenu/`skee64.dll` builds can have address-table compatibility concerns inside SlaveTatsNG.
- Environment-specific failures should be diagnosed at the SlaveTatsNG/runtime boundary rather than worked around by duplicating overlay logic in SlaveTats UI.

# Milestone maintenance rules

When project direction changes:

1. Update this `ROADMAP.md` first.
2. Add or update a focused design in `docs/superpowers/specs/` when behavior or architecture needs definition.
3. Add/update an implementation plan in `docs/superpowers/plans/` when the design is approved and implementation is ready to start.
4. Use GitHub issues/PRs to track concrete execution.
5. Mark roadmap checkboxes only when the capability is present on the target branch and its intended validation has passed.

A merged PR is not automatically a completed milestone if acceptance criteria remain unverified.

# Out of scope unless deliberately promoted

Do not let these distract from the active milestone without an explicit roadmap change:

- replacing SlaveTatsNG as the tattoo runtime;
- editing external overlays owned by other systems;
- arbitrary tattoo-pack authoring inside the runtime UI;
- unrelated RaceMenu overlay management;
- broad refactors that do not unlock the active milestone.

## Approved follow-up — Thumbnail clarity (2026-11-02)

**Status:** Complete (merged and later superseded by Phase 2 `thumbnail-v9:` /
`STUITH9` 64–512 tiers in PR #30/#32/#33). Cropped visible source content before
reduction while preserving thumbnail cache budgets. See
`docs/superpowers/plans/archive/2026-11-02-thumbnail-clarity.md`.

## Approved follow-up — Browser performance (2026-11-07)

**Status:** Complete (merged via PR #25 and further evolved by PR #30, #32, #33,
and #35). See [design](docs/superpowers/specs/2026-11-07-browser-performance-design.md)
and [archived plan](docs/superpowers/plans/archive/2026-11-07-browser-performance.md).

## Approved follow-up — Configurable tattoos per row + thumbnail tier (2026-11-26)

Owner decisions and plan: [configurable-tattoos-per-row](docs/superpowers/plans/archive/configurable-tattoos-per-row.md).
Phase 1 (3–8 cards per row, square cards) and Phase 2 (automatic/manual tier,
automatic disk limit, no cache wipe on per-row change) are implemented on `main`
via PR #30, followed by PR #32 (queue-rejection retry fix and spec sync), PR #33
(Cancel Thumbnail Cache Build, Clear confirmation modal, busy-state control
locking, skip of redundant post-store decode), PR #35 (stage timers and sampled
SKSE logs for cache-build profiling), PR #36 (plan status sync), PR #41 (~22x
DDS resize speedup), PR #42 (Clear Cache modal layout), PR #43 (CommonLibSSE-NG
v17 provenance tests), PR #44 (4-language localization sync), PR #45 (RAM/VRAM
telemetry, GPU cache release on close/load, zero-copy DDS), and PR #46 (in-game
Verify Tattoo Packs JSON/DDS auditor and Live Preview glossiness floor fix).
Pre-releases `v1.9.0-beta.1` and `v1.9.0-beta.2` are published; final `v1.9.0`
stable tagging awaits owner 1080p / 1440p / 4K acceptance.

---

## Active Milestone — Optional SLO Aroused NG Reactive Tattoos (2026-12-12)

**Status:** In progress (MVP: Player per-slot reactive Glow + Alpha + Diffuse Color)

**Plan:** [SLO Aroused NG Reactive Tattoos](docs/plans/SLO_AROUSED_INTEGRATION.md)

Add an optional arousal-reactive tattoo subsystem backed by `SexlabArousedNG.dll`'s
native C++ API (`SLA_GetInterfaceVersion`, `SLA_GetVersion`, `SLA_GetArousal`)
resolved dynamically at runtime (no link dependency, no ESP/master).

Approved MVP scope (owner decisions 2026-12-12):

- **Actor scope:** Player first (NPC support deferred to a follow-up phase).
- **Profile scope:** Per applied Player slot `(area, slot)`, bound to the applied
  tattoo identity `(domain, section, name, texturePath)` so removing or replacing
  the slot automatically detaches stale reactive rules.
- **Persistence:** SKSE co-save serialization (`Save`/`Load`/`Revert`) per savegame,
  never mutating third-party tattoo-pack JSONs or JContainers tattoo baselines.
- **Visual effects:** Continuous interpolation across `minArousal`–`maxArousal` for
  **Glow** (`glow` color + `emissiveMult`), **Alpha**, and **Diffuse Color**.
- **Performance-first runtime:** Apply non-persistent scalar shader overrides via
  SKEE `SetNodeProperty` (reusing `SkeeNodePropertyAccess`) on a low-frequency
  background cadence (~1s, 0% CPU when no reactive slots are enabled, epsilon-gated,
  automatic re-apply when 3D/material rebuilds, paused during Edit Appearance and
  Catalog Preview) — avoiding periodic `synchronize_tattoos()` rebuilds and co-save
  mutation.
- **UI:** `Reactive / Arousal` controls inside `Edit Appearance` (with 4-language
  localization), degrading cleanly when SLO Aroused NG is not installed.
