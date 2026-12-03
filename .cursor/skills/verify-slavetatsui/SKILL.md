---
name: verify-slavetatsui
description: Verify SlaveTats UI (SKSE Menu Framework native DLL) via Debug build, doctor, CTest/test-exe drives, and optional MO2 DLL hash checks. Use when proving Tattoo Browser workflow, appearance sync-only retry, actor targeting, catalog preview, or gallery settings without claiming live Skyrim automation.
---

# Verify SlaveTats UI

SlaveTats UI is a **Skyrim SE/AE SKSE native UI DLL**, not a web app. A player opens **SlaveTatsUI > Tattoo Browser** inside Skyrim launched through SKSE in Mod Organizer 2 (MO2). Agents cannot automate that live menu. This skill drives what *can* be proven without the game: build artifacts, CTest / named test executables that exercise the same workflow and service seams the menu uses, and optional MO2 deploy hash checks.

Live Skyrim confirmation stays human-gated. Do not claim in-game UI proof from this skill alone.

Skill files live in the main checkout that owns `.cursor` (typically `D:\Dev\SkyrimMo\slavetat-ui`). Linked worktrees may omit `.cursor`; pass `-RepoRoot` at the worktree path when verifying that tree's `build\`.

## Launch

From the checkout under test, with `VCPKG_ROOT` set and VS 2022 C++ tools installed. Prefer PowerShell 7 so `build.ps1` UTF-8 text parses cleanly:

```powershell
pwsh -NoProfile -File .\build.ps1 -Config debug
```

Windows PowerShell 5.x may fail to parse `build.ps1` on the Unicode dash in its final `Write-Host`. If that happens, import MSVC the same way the script does, then run `cmake --build build/debug` only.

Ready when:

- `build\debug\SlaveTatsUI.dll` exists
- `build\debug\CTestTestfile.cmake` exists
- the feature's `*.exe` test binary exists under `build\debug\`

Release uses `-Config release` and `build\release\`. There is no long-lived server. Each drive starts one test executable (or one `ctest` invocation) and exits.

**User-facing run path (not agent-launched):** deploy the DLL per `DEPLOY.md` into an MO2 mod (`SKSE\Plugins\SlaveTatsUI.dll`), enable SKSE64 + SKSE Menu Framework 3.x + SlaveTatsNG + JContainers + at least one tattoo pack, then launch Skyrim through SKSE in MO2 and open Tattoo Browser.

Teardown of automated drives is a no-op process kill: test exes and ctest exit on their own. Still run Cleanup so scratch folders do not accumulate. Never kill Skyrim/MO2 by process name from this skill.

## Doctor

```powershell
.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action doctor -Config debug -Test UpdateTattooAppearanceOrchestrationTests
```

Worktree example:

```powershell
.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action doctor -Config debug -Test TattoosPerRowSettingTests -RepoRoot "D:\Dev\SkyrimMo\slavetat-ui\.worktrees\slavetatsng-v2"
```

Require `doctor=ok`, a present DLL, a present test exe, `VCPKG_ROOT` set, and ctest listing the named test. If doctor fails, rebuild with `.\build.ps1 -Config <config>` in that RepoRoot before driving.

## Drive

Map the user journey to a feature file under `features/`, then choose one automated drive:

### A. Named workflow / unit test exe (preferred per feature)

```powershell
.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test <TestExeNameWithoutExtension>
```

Prefer stable CTest names from `CMakeLists.txt` (`add_test(NAME ...)`). Do not invent menu clicks or screen coordinates. Do not call internal setters outside the test binary the feature map names.

| User intent | `-Test` value |
|---|---|
| Appearance save / sync-only retry | `UpdateTattooAppearanceOrchestrationTests` |
| Slot apply / edit / in-flight guards | `NativeSlotWorkflowModelTests` |
| Scheduler ordering after close / nearby scan | `NativeSlotWorkflowRuntimeTests` |
| Catalog click preview + commit | `CatalogPreviewCommitTests` |
| Choose NPC / loaded Actor list | `LoadedActorProviderTests` |
| Crosshair Actor resolve (fail-closed) | `ActorTargetProviderTests` |
| Stale / foreign applied handle membership | `AppliedTattooHandleMembershipTests` |
| Stale-handle no-write (companion) | `UpdateTattooAppearanceOrchestrationTests` |
| Gallery tattoos-per-row setting (NG/per-row branches) | `TattoosPerRowSettingTests` |

### B. CTest filter or full suite

```powershell
.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action ctest -Config debug
.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action ctest -Config debug -CTestFilter "UpdateTattooAppearance|AppliedTattooHandle"
```

Use full Debug (and Release when proposing merge) suites as the broad automated gate. A green ctest run does **not** replace MO2 + in-game smoke for menu/layout changes.

### C. MO2 DLL deploy hash check (no game launch)

```powershell
.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action deploy-check -Config debug -ModRoot "D:\Modding\SKYRIM-MOD\mods\SlaveTatsUI" -RepoRoot "<checkout that built the DLL>"
```

Passes only when `build\<config>\SlaveTatsUI.dll` SHA-256 matches `<ModRoot>\SKSE\Plugins\SlaveTatsUI.dll`. This proves deploy freshness, not UI behavior.

## Evidence

Proof artifacts go under `.cursor/skills/verify-slavetatsui/evidence/` (always beside this skill, even when `-RepoRoot` points at a worktree) and **survive cleanup**.

| Action | Artifact |
|---|---|
| `drive` | `<Test>-<timestamp>.log` with every `PASS` / `FAIL` line |
| `ctest` | `ctest-<config>-<filter>-<timestamp>.log` |
| `deploy-check` | `deploy-check-<config>-<timestamp>.log` with matching SHA-256 |

Proof standards:

- Exercise the user-facing path named in the feature map, not a private helper shortcut.
- Capture PASS / ctest failure detail in the log, not only exit code 0.
- For mutation journeys, require the log to include the sync-only or write-once assertion by name when that feature lists it.
- Mocks are allowed only at the SlaveTatsNG / JContainers / Skyrim boundary already used by these test binaries.
- Deploy-check proves hash equality only; do not treat it as Tattoo Browser proof.

## Cleanup

```powershell
.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action cleanup -Config debug
```

Removes `.cursor/skills/verify-slavetatsui/evidence/.scratch` only. Never delete `evidence/*.log`. Never stop Skyrim, MO2, or unrelated processes.

## Helpers

- `scripts/Verify-SlaveTatsUI.ps1` — `doctor`, `drive`, `ctest`, `deploy-check`, `cleanup`.
  - Imports the MSVC environment the same way `build.ps1` does.
  - `-RepoRoot` selects which checkout's `build\` to inspect (defaults to the tree that owns `.cursor`).
  - `-ModRoot` is required only for `deploy-check`.
- Feature recipes live in `features/`. Read `features/README.md` before choosing a drive.

## Live Skyrim (operator only)

When a change needs visual proof inside Skyrim:

1. Deploy per `DEPLOY.md` (or pass `deploy-check` after copying).
2. Launch through SKSE in MO2 with dependencies enabled.
3. Open Tattoo Browser and follow the feature's **How to get to it (user POV)** steps.
4. Agents record that the operator ran that path; they do not automate Skyrim from this skill.

See each feature's **Gotchas** for journeys that require a human.
