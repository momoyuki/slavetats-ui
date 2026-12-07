# Releasing SlaveTats UI

This guide covers GitHub publication. Local Mod Organizer 2 deployment remains
documented separately in [DEPLOY.md](DEPLOY.md).

## Versioning

SlaveTats UI follows Semantic Versioning. Source files contain
`MAJOR.MINOR.PATCH`; Git tags add the leading `v` and any pre-release suffix.

The current base version in source is `1.9.0`. The `v1.8.0-beta.1`,
`v1.8.0-beta.2`, and `v1.8.0` tags are already published. Before tagging a new
minor or patch line past `1.9.0`, bump the version in both `CMakeLists.txt` and
`vcpkg.json` — increment PATCH for compatible fixes or MINOR for compatible
features, and append a pre-release suffix (for example `-beta.1`) when
publishing a pre-release build.

The base version must agree in both files:

```text
CMakeLists.txt
vcpkg.json
```

## Before Merge

Run the repository-supported builds and complete test suites sequentially:

```powershell
.\build.ps1 -Config debug
ctest --test-dir build/debug --output-on-failure
.\build.ps1 -Config release
ctest --test-dir build/release --output-on-failure
git diff --check
```

Run every release-script test under `tests/release/`. Review the scoped diff
and obtain explicit approval before committing, pushing, or merging.

The GitHub Actions workflow named `CI` repeats Debug and Release verification on
the `windows-2022` runner for pull requests into `main`, pushes to `main`, and
manual dispatches. It also runs the release-tool test scripts and has read-only
repository permissions. A green local run does not replace hosted CI
acceptance.

## Publish a Release or Pre-release

1. Confirm the version bump and release commit are on `main` and hosted CI is
   green.
2. Validate the proposed tag (for example `v1.8.1` or `v1.9.0-beta.1`):

   ```powershell
   .\scripts\release\Validate-ReleaseTag.ps1 -Tag <tag>
   ```

3. Present the exact annotated-tag command and obtain explicit approval.
4. Create annotated tag `<tag>` from the accepted `main` commit:

   ```powershell
   git tag -a <tag> -m "SlaveTats UI <version>"
   ```

5. Obtain separate publication approval before pushing the tag.

   ```powershell
   git push origin <tag>
   ```

6. Verify the GitHub Release ZIP, checksum, archive layout, and MO2 smoke test.

The tag-triggered workflow builds the Release DLL again; it never publishes a
locally deployed binary. A release archive contains:

```text
SlaveTatsUI/
|-- SKSE/
|   `-- Plugins/
|       |-- SlaveTatsUI.dll
|       `-- SlaveTatsUI/
|           `-- translations/
|               |-- en.tsv
|               |-- zh-CN.tsv
|               |-- ko.tsv
|               `-- ja.tsv
|-- LICENSE
|-- THIRD_PARTY_NOTICES.md
`-- README.md
```

The four built-in catalogs are required. Packaging also includes additional
`resources/translations/*.tsv` files with a safe locale filename: an ASCII
letter followed by at most 31 ASCII letters, digits, hyphens or underscores.
These files use the same `SKSE/Plugins/SlaveTatsUI/translations/` destination.

## Recovery

Do not move or rewrite a published tag. Fix the source on `main` and bump to a
new version or pre-release number. Inspect and resolve any partial or draft
GitHub Release before rerunning publication; automation must not overwrite an
existing release or asset silently. Use the GitHub `Release` Actions run to
distinguish build, test, packaging, artifact transfer, and publication failures.
Download both the ZIP and `.sha256` asset and compare the sidecar value with:

```powershell
Get-FileHash .\SlaveTatsUI-<version>.zip -Algorithm SHA256
```
