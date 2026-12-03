# Actor target selection

The browser operates on an explicit Actor Target: the Player or a deliberately chosen nearby loaded NPC. A failed NPC resolution must never silently fall back to the Player.

## Sub-features

- `target-player` scopes slots and mutations to the Player (FormID `0x14`).
- `target-npc` scopes work to a chosen nearby loaded Actor.
- `target-no-silent-fallback` fails closed when the requested Actor is unavailable.

## How to get to it (user POV)

- Open Tattoo Browser on the Player, or choose **Choose NPC** and pick a loaded Actor.
- Automated stand-ins: `ActorTargetProviderTests`, `NearbyActorProviderTests`, `LoadedActorProviderTests`, plus workflow tests that assert target identity.

## Driving it with Verify-SlaveTatsUI

Preconditions:

- Doctor passes for the chosen `-Test` binary.

- **Provider identity.** Run `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test ActorTargetProviderTests`. Exit code 0 with PASS lines covering explicit target identity.
- **Nearby / loaded scan.** Drive `NearbyActorProviderTests` and/or `LoadedActorProviderTests` the same way when scan ordering or load-state filtering changed.
- **Proof.** Retain evidence logs; note that providers prove targeting rules, not the Menu Framework chooser UI.

## Gotchas

- Choosing an NPC in the live **Choose NPC** UI, confirming the identity label, and seeing that Actor's slots is operator-only.
- Never infer Actor identity from stale UI state in product code; if a headless fixture does that, the proof is invalid.
