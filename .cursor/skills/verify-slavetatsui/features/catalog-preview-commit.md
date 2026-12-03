# Catalog preview commit

In Browse, a click selects a tattoo for preview paint. Save Tattoo commits the selected draft. Hover must not change the Actor.

## Sub-features

- `preview-click` paints the clicked catalog tattoo.
- `preview-supersede` lets a later click replace an in-flight paint.
- `preview-save` commits the selected draft with sync-only retry rules.

## How to get to it (user POV)

- Open the catalog gallery, click a tattoo, then Save Tattoo.
- Automated stand-in: `CatalogPreviewCommitTests`.

## Driving it with Verify-SlaveTatsUI

Preconditions:

- Doctor passes for `CatalogPreviewCommitTests`.

- **Commit suite.** Run `.\.cursor\skills\verify-slavetatsui\scripts\Verify-SlaveTatsUI.ps1 -Action drive -Config debug -Test CatalogPreviewCommitTests`. Exit code 0; log contains the single suite line `PASS catalog preview Save and synchronization barriers` (the suite's internal checks cover save-while-paint-in-flight, supersede, and sync-only repeated failure).
- **Proof.** Retain the evidence log. Confirm that one PASS line; do not require separate PASS lines per sub-case.

## Gotchas

- Hover preview is intentionally non-mutating in product behavior; do not require an Actor change from hover in headless proof.
- Visible thumbnail quality, gallery scrolling, and click hit-targets in Menu Framework require human in-game play.
