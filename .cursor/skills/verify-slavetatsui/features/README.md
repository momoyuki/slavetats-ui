# SlaveTats UI verification map

Maintained source for verifying Tattoo Browser behavior. Automated proof uses the headless CTest / test-exe harness and optional MO2 DLL hash checks. Live SKSE Menu Framework journeys are operator-only.

## Baseline preconditions

- Skill scripts live in the main checkout that owns `.cursor` (for example `D:\Dev\SkyrimMo\slavetat-ui`).
- The checkout under test (`-RepoRoot`, defaulting to that main tree) has `VCPKG_ROOT` set and a current `.\build.ps1 -Config debug` output.
- Run `Verify-SlaveTatsUI.ps1 -Action doctor -Test <name>` and require `doctor=ok`.
- Never treat a live Skyrim or MO2 session as an agent-owned instance.
- Worktrees without `.cursor` (for example `.worktrees\slavetatsng-v2`) are driven with `-RepoRoot <worktree>` while invoking the skill scripts from the main tree.

## Driving conventions

- Start from a fresh debug build of the checkout under test unless the feature says otherwise.
- Drive through `scripts/Verify-SlaveTatsUI.ps1` (`drive`, `ctest`, or `deploy-check`).
- Treat test names and PASS line strings as literal.
- Keep proof logs under `.cursor/skills/verify-slavetatsui/evidence/` (skill-local; not under the worktree).
- Cleanup must retain evidence logs.

## Proof and skip reporting

- Capture the PASS lines or ctest failure detail for the journey, not only exit code 0.
- Report an unreachable journey with the unmet doctor precondition.
- Do not mark a Skyrim Menu Framework entry point verified by a headless test alone; say which surface was driven (`drive`, `ctest`, `deploy-check`, or operator in-game).
- In-game layout, thumbnails, hotkey, and MO2 load-order issues are Gotchas requiring human play — never skip them by calling a different headless path "equivalent UI proof".

## Features

- [Edit appearance and sync-only retry](./edit-appearance-sync-retry.md) — Save appearance, sync failure disclosure, synchronize-only retry.
- [Slot apply and in-flight guards](./slot-apply-inflight.md) — apply/replace/remove while mutations are in flight.
- [Catalog preview commit](./catalog-preview-commit.md) — click-to-preview selection and Save Tattoo commit.
- [Actor target selection](./actor-target-selection.md) — Player vs Choose NPC / loaded Actor targeting without silent Player fallback.
- [Stale tattoo handle rejection](./stale-handle-rejection.md) — absent and foreign applied handles (membership + no-write companion).
- [Gallery tattoos per row](./gallery-tattoos-per-row.md) — configurable gallery density (active on NG / per-row branches).
