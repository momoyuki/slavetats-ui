# Plan: SlaveTatsNG interface v2

**Status (2026-12-04):** Phases 1–4 are **implemented and merged on `main`** via PR #30 (`feat: support SlaveTatsNG interface v1 and v2`, 2026-12-03), and unit/runtime/CTest coverage passes in Debug and Release (66/66). **Remaining:** owner in-game acceptance checklist (items 1–7 below) on SlaveTatsNG `v0.9.3` (interface 1) and `v0.9.4` / `0.9.5` (interface 2), plus upstream `nopse0` design questions.

Read this from the top. The decision is to keep talking to both interface v1 and interface v2. The hard part is not the new function signatures. On v2, adding a tattoo only *queues* the add, and calling synchronize in that same moment can silently skip the overlay update.

## Handoff and implementation status

Original plan handoff came from draft PR https://github.com/momoyuki/slavetats-ui/pull/28 (`cursor/slavetatsng-interface-v2-6892`, merged 2026-12-03).

Implementation landed on `feat/slavetatsng-interface-v2` and merged into `main` in PR #30 (2026-12-03):
- `include/SlaveTatsNG_InterfaceV2.h` (vendored interface v2 struct)
- `src/runtime/SlaveTatsNgApiAdapter.h/.cpp` (v1/v2 adapter)
- `src/runtime/SlaveTatsRuntime.h/.cpp` (`bindSlaveTatsV2`, `latentAddMaxAttempts = 30`, latent apply/loadout-restore polling, Bugbot rollback/lifetime fixes)
- `src/native/NativeSlotWorkflowRuntime.h/.cpp` (holds in-flight guard across latent v2 polling)
- `README.md` (Requirements and Troubleshooting for v1/v2)

SlaveTatsNG **master CMake VERSION is 0.9.5** with the same **interface version 2** as tag `v0.9.4`.
Residual follow-ups should branch from `main` after in-game testing.

### Decision

Support **both** interface v1 and interface v2, behind one small adapter in the runtime. Do not ship a v2-only plugin first.

Why: players on the current SlaveTatsNG build speak interface v1. A v2-only DLL would refuse to bind, and the browser would report SlaveTatsNG as unavailable. The v2 add is also latent, and the sync skip below is real in the upstream source but has not been watched in game. Keeping v1 working means a bad v2 path does not take the plugin down for everyone.

v2-only is the smaller patch, and it is the right *later* step, after the in-game checklist passes on 0.9.4. Then delete the v1 branch of the adapter and say "SlaveTatsNG 0.9.4 or newer" in the README. Do not start there.

### What to do when the owner says start

1. Re-read this file and both interface headers before editing.
2. Do the phases in order. Phase 1 must compile and pass its tests before Phase 3 changes apply.
3. Leave every v1 call argument identical to today, including `silent = false` and `try_upgrade = true`.
4. Run the unit tests named below. The in-game checklist is the owner's, on Windows, after a DLL exists. This cloud session does not build the plugin.
5. Do not merge until the owner has done that checklist on tag `v0.9.3` and tag `v0.9.4`.

The owner is learning this codebase. Each step says what to change and why. Do the steps in order.

## Goal

Let SlaveTats UI apply, edit, remove, and restore tattoos on SlaveTatsNG 0.9.4 without dropping the interface that 0.9.3 still publishes.

SlaveTatsNG stays the tattoo runtime. This plugin only changes how it calls that runtime. The workflow model and the ImGui adapter must still not call SlaveTatsNG or JContainers directly.

## What upstream actually changed

Checked against the public repo [nopse0/SlaveTatsNG](https://github.com/nopse0/SlaveTatsNG) on 2026-11-30. Tags, not guesses:

| Tag | Commit | CMake `VERSION` | `Addresses::version` | What the plugin can call |
| --- | --- | --- | --- | --- |
| `v0.9.3` | `58d4cb95` | **0.9.2** | **1** | Same signatures this plugin uses today |
| `v0.9.4` | `9895d66` | **0.9.4** | **2** | Signatures below |

The CMake version and the interface version are different numbers. `v0.9.3` is the GitHub tag, and the DLL built from that tag still says 0.9.2 in CMake and **1** in the SKSE message. Compare the interface number, not the CMake number.

Interface work on the way to 0.9.4, all on 2026-11-29:

| Commit | Message | What it means for us |
| --- | --- | --- |
| `7b914cc` | Temporary commit, because the interface has changed | Bumps `version` from 1 to 2. Changes the function types below. `add_and_get_tattoo` becomes "queue a latent add". |
| `f2eadd2` | Interface update | `synchronize_tattoos` on the public table changes from `bool silent` to `optional<VMStackID>`. The call goes straight to `schedule_sync` and no longer wraps itself in `AddTask`. |
| `cd24da6` | Fixed some bugs | Slot and upgrade fixes. It does not change the public signatures again. |

The header comment still says "this header is for interface version one" while `version = 2`. Trust the number.

### Signatures that changed

`fail_t` is still `bool`. **`true` means error, `false` means success.** Upstream comments on the v2 wrappers say "returns true on error (unlike SlaveTats)". This plugin already treats `true` as failure (`if (synchronize_tattoos(...))` is the error path, and `return !synchronize_tattoos(...)` is success). Do not invert that.

| Function | v1 (what we call today) | v2 (`9895d66`) |
| --- | --- | --- |
| `simple_add_tattoo` | `..., bool last, bool silent, float alpha` | `..., bool last, float alpha, optional<VMStackID>` |
| `simple_remove_tattoo` | `..., bool last, bool silent` | `..., bool last` |
| `synchronize_tattoos` | `(Actor*, bool silent)` | `(Actor*, optional<VMStackID>)` |
| `remove_tattoos` | `..., bool ignore_lock, bool silent` | `..., bool ignore_lock` |
| `remove_tattoo_from_slot` | `..., bool ignore_lock, bool silent` | `..., bool ignore_lock` |
| `add_tattoo` | `..., bool ignore_lock, bool silent` | `..., bool ignore_lock, optional<VMStackID>` |
| `add_and_get_tattoo` | returns `int` handle; args include `bool silent, bool try_upgrade` | returns `fail_t`; args are `..., bool ignore_lock, optional<VMStackID>` |

We do not call `simple_add_tattoo`, `simple_remove_tattoo`, `remove_tattoos`, or `add_tattoo`. They still matter, because a wrong struct type would make every later function pointer line up with the wrong declaration.

These did **not** change, and we already use them:

- `query_available_tattoos`
- `query_applied_tattoos`
- `get_applied_tattoo_in_slot`
- `external_slots`

The function pointers are in the same order, and a function pointer is the same size either way, so the bytes in memory line up. The *types* do not. `optional<VMStackID>` is not a `bool`, and the remove functions lost an argument. Calling a v2 function through the v1 declaration is an ABI break. Do not cast one struct to the other and call through it. Two structs, one adapter.

### What v2 `add_and_get_tattoo` actually does

In `src/tattoo.cpp` at `9895d66` the function does not add the tattoo. It builds an `add_task_t` with `_return_tattoo = true` and calls `schedule_add`. The return value is only "did the queue accept it".

The tattoo object is created later, on a game frame, inside `synchronizer::process_frame`, by `slots::add_and_get_tattoo_internal`. That function returns the new JContainers handle. `process_frame` hands that handle to Papyrus with `ReturnLatentResult`, and only if `_papyrus_stack` has a value.

The C++ wrapper in the v2 header always passes `std::nullopt`. Its comment says the function "isn't very useful" for that reason. The wrapper still has a `try_upgrade` parameter and then ignores it. The old "upgrade, then add, then return the handle" path is gone. `upgrade_tattoos` now runs from the overlay path (`cd24da6` calls it before applying overlays). We always passed `try_upgrade = true`. On v2, upgrade happens when sync actually runs, not when the add is queued.

Do not invent a `VMStackID`. A made-up stack id would make SlaveTatsNG call `ReturnLatentResult` on a Papyrus stack that is not ours.

### Sync can be skipped after an add

Confirmed by reading `src/synchronizer.cpp` at `9895d66`. Not yet confirmed by watching the game.

`schedule_add` creates the actor's task with `_sync = false`.

`schedule_sync`, if that actor already has a task, appends a Papyrus stack id when one was passed, then **returns without setting `_sync = true`**. Our call passes `nullopt`, so it does not even record a waiter.

`process_frame` runs the queued adds, then:

```cpp
if (!task._sync)
    continue;
```

That `continue` skips `synchronize_tattoos_internal`. The overlay is not updated.

`synchronize_tattoos` itself returns `false` (the success value) whenever the actor pointer is non-null, because it only *schedules*. So today's check, `if (m_api->synchronize_tattoos(...))`, reports success while the overlay update was dropped. The Sync button will not light up as a failure. The tattoo is stored and the body does not change.

On tag `v0.9.3` this skip does not exist yet. Sync is already queued there (`synchronize_tattoos_compat` ignores `silent`, posts `schedule`, and returns `false`), but the public function is still the v1 signature and `add_and_get_tattoo` still returns the handle immediately. Do not "fix" v1 to wait for the overlay. Only v2 has the dropped `_sync` flag.

### Two upstream settings that are not our API

`slaveTatsCompatibility` in `SlaveTatsNG.ini` defaults to `false`. In `apply_overlay_ex_deferred` (`src/overlays.cpp` at `9895d66`), the glow-map write is inside `if (!compat)`. When the flag is `true`, glow maps are not applied and are not cleared. An empty bump map is also left alone. Glow *color* and the emissive multiplier are still written. The README should tell the player to leave the flag `false`. We do not read that INI ourselves.

`in_bsa` does not appear in the 0.9.4 tree. Our JSON parser may keep accepting it so older packs still load. Do not send it to the API, and do not delete the parser field as part of this work.

## What this plugin does today

The handshake is `onSlaveTatsMessage` in `src/main.cpp` (about lines 458–474). It peeks the first `uint32_t`, then `Addresses::from_void` accepts only `version == 1`. Anything else logs `need v1` and calls `noteSlaveTatsVersionMismatch`. The API pointer stays null. `SlaveTatsService` then returns "SlaveTatsNG not available" (`src/core/SlaveTatsService.cpp`). The log is the player-facing clue. There is no separate mismatch dialog.

Calls in `src/runtime/SlaveTatsRuntime.cpp`:

| Place | Call | What the return value is used for |
| --- | --- | --- |
| Apply, about 597 and 604 | `add_and_get_tattoo(..., false, false, true)` | `0` means apply failed. The handle is **not** kept. Color and alpha were already copied onto the template. |
| Apply, about 628 | `synchronize_tattoos(actor, false)` | `true` means "applied but synchronization failed". |
| Remove, about 681 | `remove_tattoo_from_slot(..., false, false)` | `true` means remove failed. |
| Remove, about 695 | `synchronize_tattoos(actor, false)` | Same sync check. |
| Appearance binding, about 274, and loadout sync, about 1063 | `synchronize_tattoos(..., false)` | Same. The binding in `SlaveTatsRuntime.h` is `std::function<bool(void*, bool)>`. |
| Loadout restore, about 964 | `remove_tattoo_from_slot` | Same as remove. |
| Loadout restore, about 1004–1029 | `add_and_get_tattoo` | The returned `int` **is** the runtime handle. The code checks that handle is still in the applied set, then writes glow, gloss, specular, and emissive. |

So ordinary Apply can live with "queued" instead of a handle. Loadout restore cannot. It has to write appearance onto the object the add created.

The test double is `tests/runtime/SlaveTatsRuntimeAppearanceTests.cpp` (`addAndGetTattoo` returns `int`; remove and sync still take the extra `bool`). Loadout restore tests are in that same file. `tests/core/SlaveTatsServiceTests.cpp` talks to `ITattooRuntime`, not to the raw function table. It should not grow SlaveTatsNG types. `tests/runtime/ApplicationRuntimeTests.cpp` already checks that a mismatched version is remembered and the API stays unavailable.

`NativeSlotWorkflowRuntime::scheduleApply` (`src/native/NativeSlotWorkflowRuntime.cpp`, about line 624) runs apply inside one SKSE task and then completes. `pump()` is the per-frame function. The in-flight flag drops when that task returns. A v2 wait has to keep that flag held, or `pump()` will start another mutation while the add is still queued.

## How to get the handle, and how not to skip sync

Recommended path: **re-query the slot after the add has landed, then synchronize once.** Do not poll from ImGui. Do not build a Papyrus stack. Ask upstream for a C++ completion callback, and do not block this plugin on the answer.

Why this shape:

- `get_applied_tattoo_in_slot` is unchanged and still returns the JContainers handle immediately. `querySlots` already uses it. One slot, no extra array.
- The handle from that call *is* the value loadout restore writes. Match `section` and `name` so a different tattoo in that slot is not treated as ours.
- `query_applied_tattoos` also works, but it allocates a JContainers array and scans. Use it only if the slot handle cannot be read.
- Calling synchronize in the same turn as the add hits the `_sync` bug above. Waiting until the slot shows the new tattoo means the add task is gone, so `schedule_sync` creates a **new** task with `_sync = true`.

Steps for v2 apply and for v2 loadout add:

1. Call `add_and_get_tattoo(actor, tattoo, slot, ignore_lock, nullopt)`. `true` means the queue refused it (null actor, or this same tattoo id is already queued). Report apply failed. Do not synchronize.
2. Do not call `synchronize_tattoos` yet.
3. On a later game-thread turn, call `get_applied_tattoo_in_slot`. Handle `0`, or a tattoo whose section/name does not match, means "not yet".
4. Stop after a small bound. Start with **30** tries. That number is a guess; confirm it in game. On timeout, return apply failed with `MutationSideEffect::mayHaveOccurred`, because the queued add might still land. Do not synchronize on that path.
5. When the slot matches, that `int` is the runtime handle. Loadout restore writes appearance on it and re-reads it, same as today. Ordinary Apply does not need the handle after the match.
6. Then call `synchronize_tattoos(actor, nullopt)` **once**.
7. A synchronization-only retry must not call `add_and_get_tattoo` again. That rule already exists. On v2 it also must not start a second wait-for-add.

Where the wait runs: inside the existing game-thread task chain, not in the render frame. `scheduleApply` today finishes when `m_apply` returns, and `InFlightGuard` clears `m_inFlight` on the way out. If the first task returns while SlaveTatsNG has only *queued* the add, `pump()` is free to start something else. So the v2 path has to re-queue itself and keep `m_inFlight` true until step 6 finishes or the bound runs out. Do not `sleep` inside the task. Sleeping hitches the game, and SlaveTatsNG will not run the add until a later frame anyway.

`scheduleRemove` can still synchronize immediately. `remove_tattoo_from_slot` does not go through `schedule_add` (the `silent` argument was already unused upstream). The exception is a remove that races an add still queued for that same actor: `schedule_sync` will again return without setting `_sync`. We cannot see that queue from outside. Log that v2 sync was only scheduled, and the in-game checklist includes "press Sync once if the body did not update". A later Sync, after the queue is empty, creates a task with `_sync = true`.

Do not treat the v2 synchronize return value as "the mesh changed". `false` means the schedule call returned. `true` still means a real error (null actor). Keep that check.

Upstream fix to ask for, which does not replace the wait: in `schedule_sync`, when a task already exists, set `existing->_sync = true` before returning. One assignment makes "add, then synchronize(nullopt)" work for every C++ caller. Until that ships, the wait is our mitigation.

## Phases

### Phase 1 — see version 2, change nothing else

Why first: if the handshake is wrong, every later call is wrong, and the v1 path must stay boring.

- Keep `include/SlaveTatsNG_Interface.h` as the v1 struct. Add a comment naming tag `v0.9.3` (`58d4cb95`). Do not edit the function types.
- Add `include/SlaveTatsNG_InterfaceV2.h` with only the v2 struct, copied from tag `v0.9.4` (`9895d66`). Put the commit in a comment. Do **not** copy the inline wrappers, the `address_holder` singleton, or the `logger::info` inside upstream `from_void`. That log line runs on every bind and needs upstream's logger.
- `src/main.cpp`: peek `current_version` as today. `1` binds the v1 struct. `2` binds the v2 struct. Anything else, including `0` and a missing message, keeps today's mismatch path. Change the log from `need v1` to `need v1 or v2`.
- `SlaveTatsRuntime` already stores `m_apiVersion`. Version 2 must set that to 2 and still count as available. A mismatch must still leave the API pointer null. `tests/runtime/ApplicationRuntimeTests.cpp` covers the mismatch half; extend it, or extract a tiny pure helper from `onSlaveTatsMessage` if the message callback cannot be called without SKSE. Keep that helper a few lines. Do not pull SKSE into the test.

### Phase 2 — one adapter, v1 behavior unchanged

Why: the rest of `SlaveTatsRuntime.cpp` should not contain `if (version == 2)` at every call. One place knows the signatures.

- Fill a small private struct at bind time, with `std::function` members the runtime actually calls: add, remove-from-slot, synchronize, get-in-slot, query-available, query-applied, external-slots. v1 fills them with today's arguments. v2 fills add and synchronize with `std::nullopt`, and remove without `silent`.
- Give add's result a name so an `int` and a `bool` cannot be mixed:

```text
queued   — v2 returned false; there is no handle yet
ready    — v1 returned a non-zero handle; it is already the applied object
failed   — v1 returned 0, or v2 returned true
```

- `SlaveTatsAppearanceBindings::synchronizeTattoos` is the test seam. Do not pretend `bool silent` is `optional<VMStackID>`. Keep the binding as "synchronize was requested". The adapter tests are what check the real argument.
- Tests in `SlaveTatsRuntimeAppearanceTests.cpp` must stay green with no wait and no extra synchronize. That file is the lock that v1 did not move.

### Phase 3 — v2 waits, then writes, then syncs

Why last: the wait is the only new behavior, and it is only for version 2.

- `applyToSlot` and loadout `applyAction` in `src/runtime/SlaveTatsRuntime.cpp`.
- `scheduleApply`, and the loadout task in `NativeSlotWorkflowRuntime.cpp`, only so the in-flight flag stays held across the re-queued checks. Catalog preview commit calls `applyToSlot`; it follows the same wait.
- Do not add a timer in `OfficialMenuFrameworkAdapter.cpp`.
- The runtime must not call SKSE itself. It already receives hooks for actor lookup. Pass "run this on the game thread again" in the same way, so unit tests can tick the wait without a game.
- Stale actor generation still drops the result. A wait that finishes for the previously selected actor must not update the current one.
- Synchronization-only retry still does not add, and still does not rewrite appearance.

### Phase 4 — tell the player which DLL works

- `README.md` Requirements row for SlaveTatsNG. Say interface v1 or v2. Name tag `v0.9.3` (CMake version 0.9.2, interface 1) through tag `v0.9.4` (interface 2). Say that the number in `SlaveTatsUI.log` is the interface version.
- Troubleshooting: leave `slaveTatsCompatibility=false`. Point at the log line for a mismatch. Mention that after an apply on 0.9.4, if the body does not change, press Sync once and look for a wait-timeout line.
- The mismatch log text from Phase 1. No new dialog.

## Tests

### Unit

Run the existing runtime and service suites, plus:

| Test | What it locks |
| --- | --- |
| Handshake | v1 accepted, v2 accepted, `0` and `3` and a null message rejected. Rejected versions stay unavailable and remember the number they saw. |
| Adapter, v1 | Add is called with `silent = false` and `try_upgrade = true`, and a non-zero return is `ready` with that handle. Remove and sync keep the extra `bool`. |
| Adapter, v2 | Add is called with `nullopt` and no `try_upgrade`. `false` is `queued`, `true` is `failed`. Remove is called without `silent`. Sync is called with `nullopt`. |
| Apply, v1 | One add, one synchronize, no wait. Existing tests in `SlaveTatsRuntimeAppearanceTests.cpp`. |
| Apply, v2 | Synchronize is not called in the same step as add. It is called once after `get_applied_tattoo_in_slot` returns the matching tattoo. If the slot never matches within the bound, the result is apply failed, `mayHaveOccurred`, and synchronize was not called. |
| Loadout, v2 | Appearance is written on the handle from the slot query, not on the `fail_t`. No write if the slot never matches. |
| Sync-only retry, v2 | Does not call add, and does not start another wait. |
| Stale or foreign handle | Still no write. Existing appearance tests. |
| Service | `SlaveTatsServiceTests.cpp` stays on `ITattooRuntime`. Touch it only if a service signature actually changes. It should not. |

### Remaining: In-game acceptance checklist (owner-gated)

Code and unit tests are merged on `main` (PR #30). The owner runs these checks on Windows when ready:

1. Tag `v0.9.3`: open the browser, apply, replace, edit glow, remove, press Sync, restore a loadout. Same behavior as today's build.
2. Tag `v0.9.4`, `slaveTatsCompatibility=false`: the same list. After apply, the tattoo is visible without an extra Sync. If it is not, the log should say whether the wait timed out. Press Sync once and write down whether that fixes the body.
3. Apply a glowing tattoo, then a non-glowing tattoo in the same slot. The glow map clears.
4. Remove a glowing tattoo. The slot goes blank.
5. Restore a loadout that adds a tattoo and then sets the emissive multiplier, including `0` and a value above `1`.
6. Do steps 2–5 on a selected NPC as well as the player. A failed NPC lookup must not change the player.
7. A missing SlaveTatsNG, or an interface other than 1 or 2, logs the mismatch and does not call into the table.

## Risks

- The 30-try bound is a guess. Too short, and a slow 3D load looks like failure while the tattoo appears a moment later. A second Apply could then queue another add. `mayHaveOccurred` plus the existing "is this slot already ours" check are what stop a blind second add. Too long, and the button stays busy. Tune the bound only after watching the game.
- JContainers can reuse or free handles. Re-read the slot at the moment of the appearance write. Keep the current stale-handle check.
- The `_sync` skip is upstream. Our wait avoids it for the apply path. It does not fix other mods, and it does not fix a remove that lands while an add for that actor is still queued.
- Copying the upstream header whole would compile in `logger::info` and the wrappers that call `address_holder`. Vendor the struct only.
- The two headers can drift. The comment with the upstream commit is the reminder. Refuse interface 3 rather than guessing a layout.
- This is a compatibility fix, not a new milestone. Do not edit `ROADMAP.md` unless the owner asks for a milestone. Do not change favorites, loadout files, the catalog, or external-slot rules. External slots stay read-only.

## Questions to ask nopse0

These are questions, not a patch we are sending.

1. In `schedule_sync`, when an add task is already queued, should `existing->_sync` be set to `true`? At `9895d66` the function returns without that assignment, so `synchronize_tattoos(nullopt)` just after `add_and_get_tattoo` does not run overlay sync. Read from source. Not yet seen in game.
2. Can a C++ caller get the applied tattoo handle without a Papyrus stack? A completion callback, or an add that still returns the `int` on the game thread, would let us drop the frame wait. The v2 header already says the C++ wrapper is not very useful.
3. Is `try_upgrade` ignored on purpose? We always passed `true`. Is running `upgrade_tattoos` inside the later sync enough?
4. Is interface 2 frozen for 0.9.4, or will the table grow again before the next release? We will refuse version 3.
5. Is `slaveTatsCompatibility=false` still the right default when a UI edits glow textures? `true` skips the glow-map write.

## What this plan does not change

- The workflow model, the ImGui layout, the catalog, favorites, and the loadout file format.
- JContainers field names.
- External overlays. They stay visible and read-only.
- `feature/configurable-tattoos-per-row`.
- No new dependency.
