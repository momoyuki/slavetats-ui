# Slot apply and in-flight guards

The user applies, replaces, or removes a tattoo on the current Actor Target. While a mutation is in flight, conflicting select/apply/replace/remove/target actions are rejected (`isMutationInFlight`); the runtime runs one scheduled mutation at a time rather than queueing competing slot mutations.

## Sub-features

- `slot-apply` applies a catalog tattoo to an empty SlaveTats slot.
- `slot-replace` replaces an occupied SlaveTats slot.
- `slot-remove` removes an occupied SlaveTats slot.
- `slot-inflight` rejects conflicting select/apply/replace/remove/target edits while a mutation is running.

## How to get to it (user POV)

- Open Tattoo Browser, choose an empty or occupied slot, pick a tattoo, Apply / Replace / Remove.
- Automated stand-in: `NativeSlotWorkflowModelTests` (model) and `NativeSlotWorkflowRuntimeTests` (scheduler).

## Driving it with Verify-SlaveTatsUI

Preconditions:

- Doctor passes for `NativeSlotWorkflowModelTests` (and `NativeSlotWorkflowRuntimeTests` when proving scheduler ordering).

- **Model guards.** Run `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test NativeSlotWorkflowModelTests`. Exit code 0; log shows PASS coverage for apply/replace/remove and in-flight rejection paths named in the suite.
- **Runtime ordering.** Run the same helper with `-Test NativeSlotWorkflowRuntimeTests` when the change touches scheduling, close-while-busy, or nearby scan ordering.
- **Proof.** Retain both evidence logs when both were driven.

## Gotchas

- External overlay slots are read-only in product behavior; a headless pass that mutates them is a false proof.
- Live Actor appearance after Apply/Remove is operator-only in Skyrim.
- Do not bypass the scheduler by calling service methods from ad-hoc scripts outside these test binaries.
