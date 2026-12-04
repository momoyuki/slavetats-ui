# Plan: CommonLibSSE-NG 17, and the camera mods around it

**Status (2026-12-04):** Plan only (not started yet; `ports/commonlibsse-ng/vcpkg.json` still pins `11.0.0`). Implementation waits until the owner says to start on the local Windows machine.

Read this from the top. One future change is real: move the vendored vcpkg port from CommonLibSSE-NG **11.0.0** to **17.0.0**. The other libraries were checked the same day. They do not get code in that change.

This plan is separate from the SlaveTatsNG interface v2 work (already merged into `main` via PR #30). Do not mix unrelated work into the port-upgrade branch.

## Handoff for the local development machine

Original plan PR https://github.com/momoyuki/slavetats-ui/pull/29 (`cursor/commonlibsse-ng-v17-plan-6892`) merged this plan document into `main` on 2026-12-03.

Do not implement yet, and do not reuse the merged PR #29 branch. When the owner says start:
- **Wait for open PR #34** (`feat(camera): FOV-aware Player framing and free-cam reassert`, which touches `src/native/SkyrimBrowserCameraPort.cpp`) to merge to `main` first, or rebase on top of it, so camera accessor changes for v17 do not conflict with PR #34.
- Create a **new branch from `main`** (for example `feat/commonlibsse-ng-v17`) and do not open a second plan.

### What to do when the owner says start

1. Re-read this file, `ports/commonlibsse-ng/`, and the two camera files named below before editing.
2. Do the CommonLib phases in order. Stop after the Windows Debug and Release builds and the existing CTest suite are green.
3. Leave FLICK, dMenu, the icon injector, SmoothCam's header, MinHook, and True Directional Movement untouched in that change.
4. The in-game checklist is the owner's. Do not merge until that checklist has been done with SmoothCam installed and with it absent.

The owner is learning this codebase. Each step says what to change and why.

## What was checked

Dates are the upstream dates, converted only when this file names a clock time. Checked on 2026-12-03.

| Source | What is current | What this plugin does with it |
| --- | --- | --- |
| [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) v17.0.0, published 2026-11-30 | Breaking release after v16.13.0. REX moved into [commonlib-shared](https://github.com/libxse/commonlib-shared). | `ports/commonlibsse-ng` pins **v11.0.0**. `CMakePresets.json` points vcpkg at that overlay. `DEVELOPMENT.md` says so. |
| [FLICK](https://www.nexusmods.com/skyrimspecialedition/mods/181603) 1.10.0, API v10, 2026-12-01 | Adds `IsFavourite` / `SetFavourite` / `ForEachFavourite`, and one more camera call, at the **end** of the function table. Commit `2d5235d440`. | We vendor API **v6** at `include/FLICK/FUCK_API.h` (`22b5362`). The tool in `OfficialFlickPort.cpp` only draws a button, closes FLICK, and opens the Menu Framework browser. |
| [dMenu NG](https://www.nexusmods.com/skyrimspecialedition/mods/166751) 1.4 | Shows **dMenu's own** INI pages inside FLICK and SKSE Menu Framework. | We have no dMenu page. Settings live in `SlaveTatsUI.json` and the Menu Framework launcher. |
| [SVG and PNG Icon Injector](https://www.nexusmods.com/skyrimspecialedition/mods/196710) 1.0.7, API v4 | Returns the SkyUI/inventory PNG for a **FormID**. | Tattoo cards use pack DDS files. A tattoo is not an inventory form. |
| [SmoothCam](https://github.com/mwilsnd/SkyrimSE-SmoothCam) Beta 1.8.1, 2026-10-01 | Skyrim 1.7.99, Address Library format 5, arrow-prediction fixes. The public modder API is still V1–V3. | `include/SmoothCamAPI.h` matches upstream except comment whitespace. `main.cpp` requests **V3**. `SkyrimBrowserCameraPort` leases the camera and gives it back. |
| [True Directional Movement](https://github.com/ersh1/TrueDirectionalMovement) 2.3.1, 2026-09-01 | API v5. It can pause directional movement, head tracking, and player yaw, and v5 can turn target lock off. | We do not call it. Our free camera can fight a mod that keeps turning the player. |
| [MinHook `src/hde`](https://github.com/TsudaKageyu/minhook/tree/master/src/hde) | Disassembler used **inside** MinHook. Updated 2026-09-06 and 2026-09-07. | This repository does not compile MinHook or those files. |

## Decision

Do the CommonLibSSE-NG 17 port move as its own change, on Windows, after the owner says start.

Leave the other six alone in that change.

Why the split: v17 changes how the port is built and how a few engine members are reached. FLICK 1.10, dMenu NG, and the icon injector answer different questions from the ones this plugin asks. SmoothCam 1.8.1 does not change the lease we already use. MinHook's disassembler is an implementation detail of other mods' hooks. Copying it here would mean installing a hook, which the camera notes already refuse.

True Directional Movement is the one nearby feature that could help the camera later. It is a second change, after v17 builds, and only if the owner wants it. It is described at the bottom so it is not forgotten and not folded into the port move.

## CommonLibSSE-NG 17

### Why this is not a version number edit

v11.0.0's port lists `fmt`, `nlohmann-json`, `simpleini`, `spdlog`, and `toml11` as direct dependencies. v17.0.0's own `vcpkg.json` does not. It depends on `commonlib-shared`, `directxmath`, `directxtk`, `rapidcsv`, `spdlog` (wchar feature only), and `xbyak`. `fmt` and `nlohmann-json` are no longer CommonLib's problem. This plugin still uses `nlohmann-json` itself. That dependency stays in the root `vcpkg.json`. Do not route plugin JSON through REX. REX's JSON feature uses glaze, which is a different library and a different settings file.

v17 also moves or retypes many engine members. Two call sites in this plugin reach those members directly:

- `src/main.cpp`, the thumbnail device: `renderer->GetRuntimeData().forwarder`, then cast to `ID3D11Device*`.
- `src/native/SkyrimBrowserCameraPort.cpp`: `camera->GetRuntimeData().cameraStates[...]`, then `FreeCameraState` fields (`translation`, `rotation`, `zUpDown`, `verticalDirection`, `useRunSpeed`, `lockToZPlane`) and a `ThirdPersonState` snapshot.

The v17 release notes say renderer data and camera-state members moved behind accessors. Read the new headers for `BSGraphics::Renderer`, `PlayerCamera`, `FreeCameraState`, and `ThirdPersonState` before editing those two files. Change a call only when the new header no longer has the old member. Do not re-hook the camera while fixing a compile error.

`SKSE::Init(a_skse)` in `src/main.cpp` has no log-level argument today. v17's notes say `SKSE::InitInfo::logLevel` is now `REX::ELogLevel`. Leave the one-argument call as it is if it still compiles.

`src/pch.h` still does `namespace logger = SKSE::log` and includes `spdlog`. v17 still links spdlog. Keep our file logger. Do not switch the plugin to REX logging in this change.

### What the port has to gain

Copy, do not retype, from tag `v17.0.0`:

- `cmake/ports/commonlib-shared/` into `ports/commonlib-shared/`. The pin is already in that port's `pin.cmake`: ref `def5f6c93db28d20307d8e55a62118fc1c4f0b6c`.
- Do not copy `cmake/ports/xoshiro-cpp` unless a later change turns on the `random` feature. This plugin does not use `REX::TRandom`.

Then edit `ports/commonlibsse-ng/`:

1. Set `version-semver` to `17.0.0`.
2. Replace the dependency list with v17's list, **without** `"default-features": ["tests"]`. That feature pulls Catch2 and builds CommonLib's tests. Our portfile already passes `-DBUILD_TESTS=OFF`. Keep it that way.
3. Do not enable the `ini`, `json`, `toml`, or `random` features.
4. Keep spdlog as v17 declares it: default features off, `wchar` on. Our sink is `basic_file_sink_mt`. If that type disappears under the wchar-only feature, turn the default spdlog feature back on and write down why. Do not guess before the build says so.
5. Rebuild the `SHA512` in `portfile.cmake`. The v11 hash will not match the v17 archive. Let vcpkg print the expected hash and paste that. Do not invent one.
6. The portfile replaces the text `find_dependency(spdlog CONFIG)` inside the installed config so it also finds DirectXTK. v17's generated `CommonLibSSEConfig.cmake` also finds `commonlib-shared`. Open the generated file after the first configure. Keep a replace only if DirectXTK is still missing from it. A replace that looks for a line v17 no longer writes will fail the install.
7. The OpenVR copy in the same portfile fills `extern/openvr`, which the v11 tag does not ship. Check whether tag `v17.0.0` still needs that copy. Keep it when the tag still looks for those files. Delete it when the tag stopped.

`vcpkg-configuration.json` also names the colorglass registry for `commonlibsse-ng`. The overlay wins because `CMakePresets.json` sets `VCPKG_OVERLAY_PORTS` to `ports/`. Do not bump the colorglass baseline in this change. Two sources of the same port in one edit makes a failed build harder to read.

### Build and test

On the Windows machine:

```powershell
.\build.ps1 -Config debug
.\build.ps1 -Config release
```

Run the existing CTest suite for both configs. `DEVELOPMENT.md` is the command list. Update the sentence there that still says the overlay pins v11.0.0. Update nothing else in that file.

In game, after a DLL exists:

1. Open the browser, orbit the player, close it. The old camera comes back.
2. Repeat with SmoothCam Beta 1.8.1 installed, and once without it. A denied lease must leave the vanilla camera alone. That rule is already in `SkyrimBrowserCameraPort`.
3. Thumbnails still appear. If they are placeholders, the log line is `native thumbnail runtime unavailable`. That means the renderer device pointer did not survive the v17 accessor change.
4. Apply one tattoo and remove it. This confirms the DLL loads next to the current SlaveTatsNG. It does not start the interface v2 work.
5. Select an NPC. The camera must not take over for that NPC. Today `begin` returns before any camera write when the form is not the player (`0x14`).

## What stays as it is

### FLICK 1.10

API v10 appends favourite helpers for lists a plugin draws **inside** FLICK, plus `SetCameraStartView`. Our browser is drawn by Menu Framework after FLICK closes. The sidebar name `"Tattoo Browser"` is already the key FLICK uses for the player's favourite and hidden flags. Replacing `include/FLICK/FUCK_API.h` with the v10 header would make `Connect` require host version 10, so FLICK 1.6 through 1.9 would stop loading the tool. Keep the v6 header.

Players can install FLICK 1.10.0. The README already says v1.6.0 or newer. No README edit is required for that sentence.

### dMenu NG 1.4

It is a second window onto dMenu pages. Writing our launcher a second time as a dMenu page would make a second settings file. `SlaveTatsUI.json` stays the only settings file.

### SVG and PNG Icon Injector

`resolveIcon` takes a FormID and returns a SkyUI icon path. Catalog thumbnails come from tattoo DDS files through the existing decoder. There is no FormID to ask about.

### SmoothCam Beta 1.8.1

The messaging API is unchanged. Requesting V3 stays correct. The 1.8.1 fixes are inside SmoothCam (1.7.99, Address Library 5, arrow prediction). Our lease does not draw that arc. Re-test the lease in game. Do not replace `include/SmoothCamAPI.h` for a whitespace-only upstream diff.

### MinHook `src/hde`

Those files decode instructions so MinHook can place a jump. SmoothCam and True Directional Movement may use that inside their own DLLs. This plugin does not. The camera research note already says not to add another hook. A compile error in `FreeCameraState` is fixed by calling the new accessor, not by detouring the camera.

## Later, only if the owner asks: True Directional Movement

While the browser owns the player camera, TDM can still turn the actor's yaw or hold a target lock. The published API can pause that for the lease and put it back on release:

- `RequestDisableDirectionalMovement` / `ReleaseDisableDirectionalMovement`
- `RequestDisableHeadtracking` / `ReleaseDisableHeadtracking`
- `RequestYawControl` / `ReleaseYawControl` (v2)
- v5 target-lock disable, from commit `bfb0cde` (2026-02-22)

Do this in `SkyrimBrowserCameraPort` next to the SmoothCam lease, on the game thread, and only while the lease is held. If TDM returns `MustKeep` or `AlreadyTaken`, log that and leave TDM in control. Missing TDM must not change the current camera path.

Vendor `src/TrueDirectionalMovementAPI.h` the way `include/SmoothCamAPI.h` was vendored, with the upstream commit in a comment. Do not link TDM. Do not start this in the CommonLib change.

## Risks

- v17's member moves can compile and still point the thumbnail device or the free camera at the wrong field. The in-game thumbnail and orbit checks are the proof. A green CTest run does not draw the camera.
- A bad `SHA512`, or a string replace that misses, fails in vcpkg before any C++ file is compiled. Fix the port until `build.ps1` gets past configure. Do not patch around it in `CMakeLists.txt`.
- Enabling REX JSON or swapping spdlog out would touch every settings file and every log line. That is a different project.
- Doing the TDM lease in the same pull request as the port move makes a camera bug look like a CommonLib bug.

## Questions for the owner

1. Say start when the Windows machine should take the port from 11.0.0 to 17.0.0.
2. After that build is green, say if the TDM pause should be a follow-up. It is not required to finish the port move.
