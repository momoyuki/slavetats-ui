# Verification helper for SlaveTats UI (SKSE Menu Framework native DLL).
# Automated surface: Debug/Release build + CTest / named test executables + optional MO2 DLL hash check.
# Live Skyrim + MO2 Menu Framework driving is human-gated and is never started here.

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("doctor", "drive", "ctest", "deploy-check", "cleanup")]
    [string]$Action,

    [ValidateSet("debug", "release")]
    [string]$Config = "debug",

    [string]$Test = "UpdateTattooAppearanceOrchestrationTests",

    # Defaults to the checkout that owns this skill (.cursor/skills/...). Override for a
    # linked worktree that has no .cursor copy, e.g. .worktrees\slavetatsng-v2.
    [string]$RepoRoot = "",

    [string]$EvidenceDir = "",

    # Optional MO2 mod folder for deploy-check. Example:
    # D:\Modding\SKYRIM-MOD\mods\SlaveTatsUI
    [string]$ModRoot = "",

    # When set with -Action ctest, passed to ctest -R.
    [string]$CTestFilter = ""
)

$ErrorActionPreference = "Stop"
$SkillRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..\..\..")).Path
} else {
    $RepoRoot = (Resolve-Path $RepoRoot).Path
}
$BuildDir = Join-Path $RepoRoot "build\$Config"
$DefaultEvidence = Join-Path $SkillRoot "evidence"
if (-not $EvidenceDir) {
    $EvidenceDir = $DefaultEvidence
}

function Import-MsvcEnvironment {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "vswhere.exe not found. Install VS 2022 with the C++ workload."
    }
    $vsInstallPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsInstallPath) {
        throw "No VS install with the C++ toolset found."
    }
    $vcvarsall = Join-Path $vsInstallPath "VC\Auxiliary\Build\vcvarsall.bat"
    $configuredVcpkgRoot = $env:VCPKG_ROOT
    cmd /c "`"$vcvarsall`" x64 && set" | ForEach-Object {
        if ($_ -match "^([^=]+)=(.*)$") {
            [System.Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], "Process")
        }
    }
    if ($configuredVcpkgRoot) {
        $env:VCPKG_ROOT = $configuredVcpkgRoot
    }
}

function Resolve-CTest {
    $fromPath = Get-Command ctest -ErrorAction SilentlyContinue
    if ($fromPath) { return $fromPath.Source }
    $candidates = @(
        "${env:ProgramFiles}\CMake\bin\ctest.exe",
        "${env:ProgramFiles(x86)}\CMake\bin\ctest.exe"
    )
    foreach ($path in $candidates) {
        if (Test-Path $path) { return $path }
    }
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $bundled = Join-Path $vs "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe"
    if (Test-Path $bundled) { return $bundled }
    throw "ctest.exe not found."
}

function Get-Sha256Hex([string]$Path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $stream = [System.IO.File]::OpenRead($Path)
        try {
            $hash = $sha.ComputeHash($stream)
        } finally {
            $stream.Dispose()
        }
    } finally {
        $sha.Dispose()
    }
    return ([System.BitConverter]::ToString($hash) -replace "-", "").ToLowerInvariant()
}

function Ensure-EvidenceDir {
    New-Item -ItemType Directory -Force -Path $EvidenceDir | Out-Null
}

function Assert-BuildArtifacts {
    param([string]$RequiredTest)
    $dll = Join-Path $BuildDir "SlaveTatsUI.dll"
    if (-not (Test-Path $dll)) {
        throw "Missing $dll. From RepoRoot run .\build.ps1 -Config $Config"
    }
    if ($RequiredTest) {
        $exe = Join-Path $BuildDir "$RequiredTest.exe"
        if (-not (Test-Path $exe)) {
            throw "Missing $exe. Rebuild $Config so CTest targets exist."
        }
    }
}

switch ($Action) {
    "doctor" {
        Import-MsvcEnvironment
        if (-not $env:VCPKG_ROOT) {
            throw "Doctor failed: VCPKG_ROOT is not set."
        }
        Assert-BuildArtifacts -RequiredTest $Test
        $dll = Join-Path $BuildDir "SlaveTatsUI.dll"
        $exe = Join-Path $BuildDir "$Test.exe"
        $ctest = Resolve-CTest
        if (-not (Test-Path (Join-Path $BuildDir "CTestTestfile.cmake"))) {
            throw "Doctor failed: no CTestTestfile.cmake under $BuildDir. Configure/build first."
        }
        $listing = & $ctest --test-dir $BuildDir -N -R "^${Test}$" 2>&1 | Out-String
        if ($listing -notmatch [regex]::Escape($Test)) {
            throw "Doctor failed: ctest does not list test '$Test' under $BuildDir.`n$listing"
        }
        Write-Host "doctor=ok"
        Write-Host "repo=$RepoRoot"
        Write-Host "config=$Config"
        Write-Host "dll=$dll"
        Write-Host "dll_sha256=$(Get-Sha256Hex $dll)"
        Write-Host "test_exe=$exe"
        Write-Host "ctest=$ctest"
        Write-Host "vcpkg_root=$env:VCPKG_ROOT"
        Write-Host $listing.TrimEnd()
    }
    "drive" {
        Import-MsvcEnvironment
        Ensure-EvidenceDir
        Assert-BuildArtifacts -RequiredTest $Test
        $stamp = Get-Date -Format "yyyyMMdd-HHmmss"
        $log = Join-Path $EvidenceDir "$Test-$stamp.log"
        $exe = Join-Path $BuildDir "$Test.exe"
        Write-Host "driving=$exe"
        Write-Host "evidence=$log"
        Write-Host "repo=$RepoRoot"
        & $exe *>&1 | Tee-Object -FilePath $log
        if ($LASTEXITCODE -ne 0) {
            throw "Drive failed with exit $LASTEXITCODE. See $log"
        }
        Write-Host "drive=pass"
        Write-Host "evidence_path=$log"
    }
    "ctest" {
        Import-MsvcEnvironment
        Ensure-EvidenceDir
        Assert-BuildArtifacts -RequiredTest ""
        $ctest = Resolve-CTest
        $stamp = Get-Date -Format "yyyyMMdd-HHmmss"
        $filterTag = if ($CTestFilter) { ($CTestFilter -replace "[^A-Za-z0-9_-]", "_") } else { "all" }
        $log = Join-Path $EvidenceDir "ctest-$Config-$filterTag-$stamp.log"
        $args = @("--test-dir", $BuildDir, "--output-on-failure")
        if ($CTestFilter) { $args += @("-R", $CTestFilter) }
        Write-Host "ctest=$ctest"
        Write-Host "repo=$RepoRoot"
        Write-Host "evidence=$log"
        & $ctest @args *>&1 | Tee-Object -FilePath $log
        if ($LASTEXITCODE -ne 0) {
            throw "ctest failed with exit $LASTEXITCODE. See $log"
        }
        Write-Host "ctest=pass"
        Write-Host "evidence_path=$log"
    }
    "deploy-check" {
        Assert-BuildArtifacts -RequiredTest ""
        if (-not $ModRoot) {
            throw "deploy-check requires -ModRoot <MO2 mod folder>, e.g. D:\Modding\SKYRIM-MOD\mods\SlaveTatsUI"
        }
        $dll = Join-Path $BuildDir "SlaveTatsUI.dll"
        $deployed = Join-Path $ModRoot "SKSE\Plugins\SlaveTatsUI.dll"
        if (-not (Test-Path $deployed)) {
            throw "deploy-check failed: missing $deployed"
        }
        $builtHash = Get-Sha256Hex $dll
        $deployedHash = Get-Sha256Hex $deployed
        Write-Host "deploy_check_built=$dll"
        Write-Host "deploy_check_deployed=$deployed"
        Write-Host "built_sha256=$builtHash"
        Write-Host "deployed_sha256=$deployedHash"
        if ($builtHash -ne $deployedHash) {
            throw "deploy-check failed: built DLL hash does not match MO2 mod copy. Redeploy per DEPLOY.md."
        }
        Ensure-EvidenceDir
        $stamp = Get-Date -Format "yyyyMMdd-HHmmss"
        $log = Join-Path $EvidenceDir "deploy-check-$Config-$stamp.log"
        @(
            "deploy-check=pass"
            "repo=$RepoRoot"
            "config=$Config"
            "built=$dll"
            "deployed=$deployed"
            "sha256=$builtHash"
        ) | Set-Content -Path $log -Encoding utf8
        Write-Host "deploy-check=pass"
        Write-Host "evidence_path=$log"
    }
    "cleanup" {
        # Headless drives leave no processes. Keep evidence; remove only scratch temp if present.
        $scratch = Join-Path $EvidenceDir ".scratch"
        if (Test-Path $scratch) {
            Remove-Item -Recurse -Force $scratch
        }
        Write-Host "cleanup=ok"
        Write-Host "evidence_retained=$EvidenceDir"
    }
}
