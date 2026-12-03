# Stale tattoo handle rejection

Mutations that target an applied tattoo must revalidate the session-local handle against the requested Actor. Absent or foreign handles must fail without writing.

## Sub-features

- `handle-absent` rejects a handle that is not on the Actor.
- `handle-foreign` rejects a handle belonging to another Actor context.
- `handle-no-write` ensures rejected paths perform no appearance/storage write.

## How to get to it (user POV)

- Attempt Save / Replace / Remove after the underlying applied tattoo disappeared or the Actor Target changed.
- Automated stand-in: `AppliedTattooHandleMembershipTests`.

## Driving it with Verify-SlaveTatsUI

Preconditions:

- Doctor passes for `AppliedTattooHandleMembershipTests`.

- **Membership suite.** Run `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test AppliedTattooHandleMembershipTests`. Exit code 0; log PASS lines show absent/foreign rejection without writes.
- **Proof.** Retain the evidence log.

## Gotchas

- Reproducing a truly stale handle after an in-game unequip or Actor switch is operator-assisted; headless fixtures synthesize membership mismatches.
- A synchronize-only retry with a still-valid handle is a different feature (`edit-appearance-sync-retry.md`).
