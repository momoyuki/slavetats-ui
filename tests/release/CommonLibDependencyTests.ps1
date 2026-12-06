$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

$repositoryRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
$presetsPath = Join-Path $repositoryRoot 'CMakePresets.json'
$cmakePath = Join-Path $repositoryRoot 'CMakeLists.txt'
$portDirectory = Join-Path $repositoryRoot 'ports/commonlibsse-ng'
$portManifestPath = Join-Path $portDirectory 'vcpkg.json'
$portfilePath = Join-Path $portDirectory 'portfile.cmake'
$sharedPortDirectory = Join-Path $repositoryRoot 'ports/commonlib-shared'
$sharedPortManifestPath = Join-Path $sharedPortDirectory 'vcpkg.json'
$sharedPortfilePath = Join-Path $sharedPortDirectory 'portfile.cmake'
$sharedPinPath = Join-Path $sharedPortDirectory 'pin.cmake'
$vcpkgConfigurationPath = Join-Path $repositoryRoot 'vcpkg-configuration.json'
$ciPath = Join-Path $repositoryRoot '.github/workflows/ci.yml'
$releasePath = Join-Path $repositoryRoot '.github/workflows/release.yml'

$script:failures = [System.Collections.Generic.List[string]]::new()
$notices = Get-Content -LiteralPath (Join-Path $repositoryRoot 'THIRD_PARTY_NOTICES.md') -Raw
if ($notices -notmatch '(?s)alandtse/CommonLibSSE-NG.*?17\.0\.0.*?GPL-3\.0-or-later') {
    $script:failures.Add('CommonLib notice must identify the selected fork, version 17.0.0, and license.')
}
if ($notices -notmatch '(?s)libxse/commonlib-shared.*?def5f6c93db28d20307d8e55a62118fc1c4f0b6c.*?GPL-3\.0-or-later') {
    $script:failures.Add('Third-party notices must identify commonlib-shared, its pinned commit, and license.')
}

function Get-RequiredContent {
    param([Parameter(Mandatory)][string] $Path)

    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        $script:failures.Add("Required file is missing: $Path")
        return ''
    }

    return Get-Content -LiteralPath $Path -Raw
}

$presets = Get-RequiredContent -Path $presetsPath
$cmake = Get-RequiredContent -Path $cmakePath
$portManifest = Get-RequiredContent -Path $portManifestPath
$portfile = Get-RequiredContent -Path $portfilePath
$sharedPortManifest = Get-RequiredContent -Path $sharedPortManifestPath
$sharedPortfile = Get-RequiredContent -Path $sharedPortfilePath
$sharedPin = Get-RequiredContent -Path $sharedPinPath
$vcpkgConfiguration = Get-RequiredContent -Path $vcpkgConfigurationPath
$ci = Get-RequiredContent -Path $ciPath
$release = Get-RequiredContent -Path $releasePath

if ($presets -notmatch '"VCPKG_OVERLAY_PORTS"\s*:\s*"\$\{sourceDir\}/ports"') {
    $script:failures.Add('CMake presets must use the repository-owned vcpkg overlay ports directory.')
}

if ($cmake -notmatch 'add_commonlibsse_plugin\s*\([^)]*\bUSE_ADDRESS_LIBRARY\b') {
    $script:failures.Add('The plugin must explicitly declare Address Library runtime compatibility.')
}

if ($portManifest) {
    try {
        $manifest = $portManifest | ConvertFrom-Json
        if ($manifest.name -ne 'commonlibsse-ng') {
            $script:failures.Add("Overlay port name must be 'commonlibsse-ng'.")
        }
        if ($manifest.'version-semver' -ne '17.0.0') {
            $script:failures.Add("Overlay port must pin CommonLibSSE-NG 17.0.0.")
        }
        $hasCommonlibShared = @($manifest.dependencies | Where-Object {
            ($_ -is [string] -and $_ -eq 'commonlib-shared') -or
            ($_ -isnot [string] -and $_.name -eq 'commonlib-shared')
        }).Count -eq 1
        if (-not $hasCommonlibShared) {
            $script:failures.Add("Overlay port must depend on 'commonlib-shared'.")
        }
        $requiredVersions = @{
            directxmath = '2025-04-03'
            directxtk = '2025-10-27'
            rapidcsv = '8.90'
            spdlog = '1.16.0'
            xbyak = '7.28'
        }
        foreach ($dependency in $requiredVersions.GetEnumerator()) {
            $entry = @($manifest.dependencies | Where-Object {
                $_ -isnot [string] -and $_.name -eq $dependency.Key
            })
            if ($entry.Count -ne 1 -or $entry[0].'version>=' -ne $dependency.Value) {
                $script:failures.Add("Overlay port must require $($dependency.Key) >= $($dependency.Value).")
            }
        }
        $spdlogEntry = @($manifest.dependencies | Where-Object {
            $_ -isnot [string] -and $_.name -eq 'spdlog'
        })
        if ($spdlogEntry.Count -ne 1 -or $spdlogEntry[0].'default-features' -ne $false -or
            -not ($spdlogEntry[0].features -contains 'wchar')) {
            $script:failures.Add("Overlay port must configure spdlog with default-features=false and the 'wchar' feature.")
        }
    }
    catch {
        $script:failures.Add("Overlay port manifest is not valid JSON: $($_.Exception.Message)")
    }
}

if ($sharedPortManifest) {
    try {
        $sharedManifest = $sharedPortManifest | ConvertFrom-Json
        if ($sharedManifest.name -ne 'commonlib-shared') {
            $script:failures.Add("Shared overlay port name must be 'commonlib-shared'.")
        }
        if ($sharedManifest.license -ne 'GPL-3.0-or-later') {
            $script:failures.Add("Shared overlay port must record GPL-3.0-or-later.")
        }
    }
    catch {
        $script:failures.Add("Shared overlay port manifest is not valid JSON: $($_.Exception.Message)")
    }
}

if ($sharedPin) {
    if ($sharedPin -notmatch '(?m)^\s*set\(COMMONLIB_SHARED_REF\s+def5f6c93db28d20307d8e55a62118fc1c4f0b6c\)\s*$') {
        $script:failures.Add('Shared overlay port pin.cmake must pin the expected commonlib-shared commit.')
    }
    if ($sharedPin -notmatch '(?m)^\s*set\(COMMONLIB_SHARED_SHA512\s+[0-9a-fA-F]{128}\)\s*$') {
        $script:failures.Add('Shared overlay port pin.cmake must verify commonlib-shared with a full SHA-512 hash.')
    }
}

if ($sharedPortfile) {
    if ($sharedPortfile -notmatch '(?m)^\s*REPO\s+libxse/commonlib-shared\s*$') {
        $script:failures.Add('Shared overlay port must fetch commonlib-shared from libxse/commonlib-shared.')
    }
    if ($sharedPortfile -notmatch '(?m)^\s*REF\s+"?\$\{COMMONLIB_SHARED_REF\}"?\s*$') {
        $script:failures.Add('Shared overlay port must use COMMONLIB_SHARED_REF from pin.cmake.')
    }
    if ($sharedPortfile -notmatch '(?m)^\s*SHA512\s+"?\$\{COMMONLIB_SHARED_SHA512\}"?\s*$') {
        $script:failures.Add('Shared overlay port must verify commonlib-shared with COMMONLIB_SHARED_SHA512.')
    }
    if ($sharedPortfile -notmatch '(?s)vcpkg_install_copyright\(.*?\$\{SOURCE_PATH\}/LICENSE.*?\$\{SOURCE_PATH\}/EXCEPTIONS') {
        $script:failures.Add('Shared overlay port must install both LICENSE and EXCEPTIONS notices.')
    }
}

if ($vcpkgConfiguration) {
    try {
        $configuration = $vcpkgConfiguration | ConvertFrom-Json
        if ($configuration.'default-registry'.baseline -ne 'ee12231b20c95013c6638d845d04c91559a1d1ff') {
            $script:failures.Add('The Microsoft vcpkg baseline must match the pinned repository baseline.')
        }
    }
    catch {
        $script:failures.Add("vcpkg-configuration.json is not valid JSON: $($_.Exception.Message)")
    }
}

if ($portfile) {
    if ($portfile -notmatch '(?m)^\s*REPO\s+alandtse/CommonLibSSE-NG\s*$') {
        $script:failures.Add('Overlay port must fetch CommonLibSSE-NG from alandtse/CommonLibSSE-NG.')
    }
    if ($portfile -notmatch '(?m)^\s*REF\s+"?v\$\{VERSION\}"?\s*$') {
        $script:failures.Add('Overlay port must derive the release tag from its pinned manifest version.')
    }
    if ($portfile -notmatch '(?m)^\s*SHA512\s+[0-9a-fA-F]{128}\s*$') {
        $script:failures.Add('Overlay port must verify the source archive with a full SHA-512 hash.')
    }
    if ($portfile -notmatch '(?m)^\s*REPO\s+ValveSoftware/openvr\s*$') {
        $script:failures.Add('Overlay port must restore the OpenVR submodule omitted by GitHub source archives.')
    }
    if ($portfile -notmatch '(?m)^\s*REF\s+60eb187801956ad277f1cae6680e3a410ee0873b\s*$') {
        $script:failures.Add('Overlay port must pin the OpenVR commit recorded by CommonLibSSE-NG v17.0.0.')
    }
    if ($portfile -notmatch 'file\(COPY\s+"\$\{OPENVR_SOURCE_PATH\}/"\s+DESTINATION\s+"\$\{SOURCE_PATH\}/extern/openvr"\)') {
        $script:failures.Add('Overlay port must copy OpenVR into extern/openvr before configuring CommonLibSSE-NG.')
    }
    if ($portfile -notmatch '-DBUILD_TESTS=OFF') {
        $script:failures.Add('Overlay port must disable upstream CommonLibSSE-NG tests.')
    }
    if ($portfile -notmatch 'vcpkg_cmake_config_fixup\(PACKAGE_NAME\s+CommonLibSSE\s+CONFIG_PATH\s+lib/cmake/CommonLibSSE\)') {
        $script:failures.Add('Overlay port must export the CommonLibSSE CMake package configuration.')
    }
    if ($portfile -notmatch 'vcpkg_install_copyright\(FILE_LIST\s+"\$\{SOURCE_PATH\}/COPYING\.txt"\)') {
        $script:failures.Add('Overlay port must install the GPL notice shipped as COPYING.txt in v17.0.0.')
    }
}

foreach ($workflow in @(
    @{ Name = 'CI'; Content = $ci },
    @{ Name = 'release'; Content = $release }
)) {
    if ($workflow.Content -notmatch '(?m)^\s+\.\/tests/release/CommonLibDependencyTests\.ps1\s*$') {
        $script:failures.Add("The $($workflow.Name) workflow must run CommonLib dependency provenance checks.")
    }
}

if ($script:failures.Count -gt 0) {
    $script:failures | ForEach-Object { Write-Error $_ }
    exit 1
}

Write-Host 'CommonLibDependencyTests: all dependency provenance checks passed.'
