# Gallery tattoos per row

The launcher/settings surface lets the user choose how many tattoo thumbnails appear per gallery row. The value persists in plugin config and feeds thumbnail tier / visible-row budgeting.

## Sub-features

- `per-row-persist` stores a valid `tattoosPerRow` in the plugin config JSON.
- `per-row-reject-invalid` ignores or rejects out-of-range values on load/select.
- `per-row-grid` (adapter) lays the Browse grid out using the configured count.
- `per-row-tier` (policy) picks thumbnail tiers from viewport width and per-row density.

## How to get to it (user POV)

- Open the SlaveTatsUI launcher/settings, change tattoos-per-row, open Tattoo Browser, and confirm gallery density.
- Automated stand-ins (present on `feat/slavetatsng-interface-v2` / per-row worktrees; may be absent on older `main`): `TattoosPerRowSettingTests`, `ThumbnailTierPolicyTests`, and grid coverage inside `OfficialMenuFrameworkAdapterTests`.

## Driving it with Verify-SlaveTatsUI

Preconditions:

- Checkout under test actually contains `TattoosPerRowSettingTests` in `CMakeLists.txt`.
- Doctor passes with `-RepoRoot` pointing at that checkout when it is a worktree.

- **Setting persistence.** Run `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test TattoosPerRowSettingTests -RepoRoot "<ng-or-perrow-checkout>"`. Exit code 0; log contains `PASS tattoos per row setting`.
- **Tier policy (optional companion).** Drive `ThumbnailTierPolicyTests` the same way when tier selection changed.
- **Filtered ctest.** `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action ctest -Config debug -CTestFilter "TattoosPerRow|ThumbnailTier" -RepoRoot "<checkout>"`.
- **Proof.** Retain the evidence logs. Record that Menu Framework pixel layout was not automated.

## Gotchas

- Older `main` checkouts may lack these targets; doctor failing with "ctest does not list test" means the feature is out of scope for that tree, not that the skill is broken.
- Visible gallery reflow, thumbnail sharpness, and scrolling comfort at 1080p/1440p/4K require human in-game play after deploy-check.
- Do not claim UI density proof from config persistence alone.
