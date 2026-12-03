# Edit appearance and sync-only retry

After a tattoo is applied, the user edits appearance and Saves. If storage mutation succeeded but visual synchronization failed, Retry must synchronize only and must not rewrite appearance.

## Sub-features

- `appearance-save` writes editable fields then marks the actor updated and synchronizes once.
- `appearance-sync-fail` discloses that appearance already changed when sync fails.
- `appearance-sync-only` retries without querying or writing appearance again.

## How to get to it (user POV)

- Open Tattoo Browser, select an occupied SlaveTats slot, edit appearance, choose Save.
- When sync fails after a successful write, the Menu Framework affordance is a sync-only Retry (for appearance edit sessions the label is **Retry Preview Sync**; slot apply/remove sync failures use **Retry Sync Slot …**). Choose that Retry — it must not rewrite appearance.
- Automated stand-in: run `UpdateTattooAppearanceOrchestrationTests`.

## Driving it with Verify-SlaveTatsUI

Preconditions:

- Doctor passes for `UpdateTattooAppearanceOrchestrationTests`.
- Debug build is current for the change under test.

- **Save appearance.** Drive the orchestration suite. Run `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test UpdateTattooAppearanceOrchestrationTests`. The log contains `PASS valid handle writes, updates, and synchronizes once`.
- **Sync failure disclosure.** Same drive. The log contains `PASS sync failure reports partial success`.
- **Sync-only retry.** Same drive. The log contains `PASS synchronize-only skips writes and synchronizes once`.
- **Proof.** Keep the evidence log. Confirm `drive=pass` and the three PASS lines above. Cleanup retains the log.

## Gotchas

- A green suite that omits the synchronize-only PASS line is incomplete for this feature.
- Live Skyrim Save/Retry (visible glow/bump/color on the Actor, Menu Framework Retry affordance) is operator-only; do not claim Menu Framework proof from this drive.
- Formal ordering properties can also be checked with `verify-appearance-sync-retry` (TLA+); that complements, and does not replace, this C++ drive.
- `runtimeHandle = 0` is valid only for synchronize-only mode; update-and-synchronize still rejects it.
