# Stale tattoo handle rejection

Mutations that target an applied tattoo must revalidate the session-local handle against the requested Actor. Absent or foreign handles must fail without writing.

## Sub-features

- `handle-absent` rejects a handle that is not on the Actor.
- `handle-foreign` rejects a handle belonging to another Actor context.
- `handle-no-write` ensures rejected paths perform no appearance/storage write.

## How to get to it (user POV)

- Attempt Save appearance (or other handle-gated mutations such as lock) after the underlying applied tattoo disappeared or the Actor Target changed.
- Slot Remove is area/slot-based and does **not** revalidate an applied `runtimeHandle`; do not treat Remove as a handle-membership journey.
- Automated stand-ins: `AppliedTattooHandleMembershipTests` (membership predicate) and `UpdateTattooAppearanceOrchestrationTests` (stale/foreign stop before write).

## Driving it with Verify-SlaveTatsUI

Preconditions:

- Doctor passes for `AppliedTattooHandleMembershipTests` (and `UpdateTattooAppearanceOrchestrationTests` when proving no-write).

- **Membership suite.** Run `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test AppliedTattooHandleMembershipTests`. Exit code 0; log PASS lines: `exact applied handle is accepted`, `zero handle is rejected`, `absent handle is rejected`, `foreign actor handle is rejected`. This proves membership only.
- **No-write companion.** Drive `UpdateTattooAppearanceOrchestrationTests` the same way. Require PASS lines `zero handle stops before mutation`, `absent handle stops before mutation`, and `foreign handle stops before mutation`.
- **Proof.** Retain both evidence logs when both were driven.

## Gotchas

- Reproducing a truly stale handle after an in-game unequip or Actor switch is operator-assisted; headless fixtures synthesize membership mismatches.
- A synchronize-only retry with a still-valid handle is a different feature (`edit-appearance-sync-retry.md`).
