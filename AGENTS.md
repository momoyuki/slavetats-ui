# Agent Guide

This file defines how coding agents should recover project context and work safely in this repository.

## Read this before planning or changing code

For every non-trivial task:

1. Read `ROADMAP.md` to understand project direction and scope.
2. Read `CONTEXT.md` for project terminology and workflow concepts.
3. Read `DEVELOPMENT.md` for architecture, build, and testing conventions.
4. Inspect the current implementation and tests before proposing changes.
5. Check open issues and pull requests when they may overlap the requested work.

Do not infer project direction from a single recent PR alone.

## Source-of-truth hierarchy

Use these documents for different questions:

- `ROADMAP.md` — **what the project is trying to achieve and milestone scope**
- `CONTEXT.md` — **shared language and mental model**
- `DEVELOPMENT.md` — **architecture layout, build, and testing workflow**
- `RELEASING.md` — **versioning, CI, and GitHub release procedure**
- tests and current source — **what is actually implemented now**
- GitHub issues / PRs — **execution status and discussion**

When two sources conflict, do not silently choose one. Identify the conflict and resolve it against the user's current instruction and the authoritative document for that kind of decision.

## Architecture boundaries

Preserve the existing layering:

```text
Native UI / adapter
        |
        v
Workflow model
        |
        v
Workflow runtime / scheduler
        |
        v
SlaveTatsService
        |
        v
ITattooRuntime
        |
        v
SlaveTatsRuntime
        |
        +--> SlaveTatsNG API
        +--> JContainers
```

Rules:

- Native UI/render code expresses intent and presentation only.
- Workflow models own deterministic, copyable UI state.
- Runtime coordinators own scheduled execution and in-flight protection.
- `SlaveTatsService` owns transport-independent validation and typed contracts.
- `SlaveTatsRuntime` owns actor lookup, SlaveTatsNG calls, JContainers access, and synchronization behavior.
- Do not add direct JContainers or SlaveTatsNG calls to the UI adapter or workflow model.

## Runtime safety invariants

These are not optional conveniences:

- SlaveTatsNG remains the authoritative tattoo runtime.
- External overlay slots remain read-only unless a future approved design explicitly changes that rule.
- Session-local tattoo handles must be revalidated against the requested actor before mutation.
- Actor identity must not be inferred from stale UI state.
- Never silently fall back to the Player when an explicit actor target fails.
- Preserve synchronization-only retry when appearance/storage mutation has already succeeded but visual synchronization failed.
- Do not repeat a completed mutation during a synchronization-only retry.
- Do not bypass the scheduler/runtime boundary for convenience.

## Scope discipline

Before implementation, identify the active roadmap milestone or active plan.

Do not silently expand a task into adjacent roadmap items or unrelated subsystems unless the user explicitly promotes them into scope. In particular, keep separate workstreams isolated — for example:

- arbitrary texture-path editing or pack schema extensions beyond declared options;
- dependency or runtime-API upgrades (such as CommonLibSSE-NG or SlaveTatsNG interface migrations);
- optional third-party mod integrations (such as FLICK, SmoothCam, or companion/aroused bridges);
- unrelated workflow, camera, thumbnail-cache, localization, or loadout changes outside the requested milestone.

If a small prerequisite is discovered, document why it is necessary and keep the change minimal.

Avoid broad refactors unless they are required to implement or verify the active milestone.

## Current priority

Read `ROADMAP.md` for current scope and candidate future work. Do not duplicate large specifications into this guide.

## Testing expectations

For implementation work, add tests at the narrowest stable seam first and cover the layers touched by the change.

Expected areas include:

- Core service validation
- runtime snapshot/readback
- JContainers write/readback behavior
- stale-handle rejection
- workflow state transitions
- scheduler/in-flight behavior
- adapter presentation helpers
- repository/parser compatibility when metadata changes

For appearance work, explicitly test:

- default/missing advanced fields from older tattoo packs;
- glow color channel order;
- emissive multiplier values including zero and values greater than one;
- transitions from glowing to non-glowing state;
- replacement/removal after glow or bump state was present;
- synchronization failure followed by synchronization-only retry;
- no writes for stale/foreign handles.

Before proposing merge for implementation work, run the repository's relevant Debug and Release builds/test suites where available, `git diff --check`, and review the scoped diff for accidental unrelated changes.

## Documentation behavior

When a design decision changes project direction or scope, update `ROADMAP.md`.

When user-visible behavior or requirements change, update `README.md`.

When shared domain terminology changes, update `CONTEXT.md`.

When architecture, source layout, build, or test processes change, update `DEVELOPMENT.md` or `RELEASING.md`.

Keep documentation concise, accurate to the current implementation, and free of stale or retired feature references.

## Pull request expectations

Prefer focused PRs with a clear relationship to one roadmap milestone.

A useful PR description should state:

- roadmap milestone;
- problem being solved;
- scope and non-goals;
- architecture boundaries affected;
- user-visible behavior;
- tests performed;
- known risks or follow-ups.

Do not merge, deploy, release, or broaden scope without explicit user approval when approval has not already been given.
