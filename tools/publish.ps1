# evo local publish pipeline (v1: no server, no signing).
#
# version.json is the single source of release truth. This script stamps
# version.h, builds Release|x64, hashes the artifacts, and generates the
# distribution manifest (evo-manifest.json, schema 1) plus SHA256SUMS and
# known_builds.txt. The release is staged in publish/.tmp/ first, verified
# against the actual artifacts, then moved into publish/evo-<version>/ so a
# failure can never leave a half-written release behind.
#
# Signature-validation gate: this script enforces AUTOMATED checks only
# (build + hash/size/manifest consistency). In-game validation (inject,
# %TEMP%\evo_sigs.log core=OK) cannot be automated here -- use
# tools/release.ps1, which runs the dumper gate and records explicit human
# confirmation separately. Human confirmation is a record, not proof.
#
# Usage: powershell -ExecutionPolicy Bypass -File tools/publish.ps1 [-DryRun] [-Force]

param(
    [switch]$DryRun,
    [switch]$Force,
    [string]$MSBuildPath = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)

function Fail($msg) { throw "publish: $msg" }

# --- prerequisites ---
$msbuild = $MSBuildPath
if (-not $msbuild) {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path -LiteralPath $vswhere) {
        $found = & $vswhere -latest -requires Microsoft.Component.MSBuild -find MSBuild\**\Bin\MSBuild.exe 2>$null | Select-Object -First 1
        if ($found) { $msbuild = $found }
    }
}
if (-not $msbuild) {
    $msbuild = "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe"
}
if (!(Test-Path -LiteralPath $msbuild)) { Fail "MSBuild not found at $msbuild (pass -MSBuildPath)" }
$python = (Get-Command python -ErrorAction SilentlyContinue)
if (-not $python) { Fail "python not found on PATH (needed by release validation)" }
Write-Host "[publish] prerequisites OK (msbuild, python)"

# --- version.json: single source of truth, strictly validated ---
$versionPath = "$root/version.json"
if (!(Test-Path -LiteralPath $versionPath)) { Fail "missing version.json" }
try {
    $versionJson = Get-Content -LiteralPath $versionPath -Raw | ConvertFrom-Json
} catch {
    Fail "version.json is not valid JSON: $_"
}
$version = [string]$versionJson.version
if ($version -notmatch '^\d+\.\d+\.\d+$') { Fail "version.json version must be major.minor.patch, got '$version'" }
$maj, $min, $patch = $version.Split('.')
$build = 0
if (-not [int]::TryParse([string]$versionJson.build, [ref]$build) -or $build -lt 0) {
    Fail "version.json build must be an integer >= 0"
}
$channel = [string]$versionJson.channel
if ($channel -notin @("beta", "live")) { Fail "version.json channel must be beta|live, got '$channel'" }
$fps = @($versionJson.cs2_known_builds)
foreach ($fp in $fps) {
    if ([string]$fp -notmatch '^\d+\.\d+$') { Fail "bad cs2_known_builds entry '$fp' (want <size>.<mtime>)" }
}
$evo = "$version+$build"
Write-Host "[publish] evo $evo channel=$channel fingerprints=$($fps.Count)"

$outDir = "$root/publish/evo-$evo"
$tmpDir = "$root/publish/.tmp/evo-$evo"
if ($DryRun) {
    Write-Host "[publish] DRY RUN: no files will be written, version.h will not be stamped"
    Write-Host "[publish] would stamp source/evo/version/version.h (EVO_VERSION_STRING=`"$evo`")"
    Write-Host "[publish] would build Evo.sln Release|x64 via $msbuild"
    foreach ($n in @("evo.dll", "evo_launcher.exe")) {
        $p = "$root/x64/Release/$n"
        if (Test-Path -LiteralPath $p) {
            $h = (Get-FileHash -LiteralPath $p -Algorithm SHA256).Hash.ToLower()
            Write-Host "[publish] would hash $n sha256=$h"
        } else {
            Write-Host "[publish] WARNING: current artifact missing: $p (build first)"
        }
    }
    Write-Host "[publish] would stage $tmpDir, verify, then move to $outDir"
    Write-Host "[publish] DRY RUN complete"
    return
}

# --- stamp version.h from version.json ---
$vh = @"
#pragma once

// Single compiled version truth, generated from version.json values.
// EVO_VERSION_STRING is the canonical release identifier ("$evo") used
// everywhere (dashboard, manifest "evo" field). Windows FILEVERSION stays
// numeric ($maj,$min,$patch,$build); FileVersion string mirrors EVO_VERSION_STRING.

#define EVO_VERSION_MAJOR $maj
#define EVO_VERSION_MINOR $min
#define EVO_VERSION_PATCH $patch
#define EVO_VERSION_BUILD $build
#define EVO_VERSION_STRING "$evo"
#define EVO_CHANNEL "$channel"
"@
Set-Content -LiteralPath "$root/source/evo/version/version.h" -Value $vh -Encoding Ascii
Write-Host "[publish] stamped source/evo/version/version.h"

# --- build ---
Set-Location -LiteralPath $root
& $msbuild "$root/Evo.sln" /p:Configuration=Release /p:Platform=x64 /v:minimal
if ($LASTEXITCODE -ne 0) { Fail "Evo.sln Release|x64 build failed (exit $LASTEXITCODE)" }

$dll = "$root/x64/Release/evo.dll"
$exe = "$root/x64/Release/evo_launcher.exe"
foreach ($f in @($dll, $exe)) {
    if (!(Test-Path -LiteralPath $f)) { Fail "build produced no artifact: $f" }
}

# --- stage into temp dir (atomic: final dir untouched until verified) ---
if (Test-Path -LiteralPath $tmpDir) { Remove-Item -LiteralPath $tmpDir -Recurse -Force }
New-Item -ItemType Directory -Force -Path $tmpDir | Out-Null
if ((Test-Path -LiteralPath $outDir) -and (-not $Force)) {
    Fail "$outDir already exists (pass -Force to replace)"
}

$dto = @(
    @{ name = "evo.dll"; path = $dll },
    @{ name = "evo_launcher.exe"; path = $exe }
)
$files = @()
$sums = @()
foreach ($e in $dto) {
    $h = (Get-FileHash -LiteralPath $e.path -Algorithm SHA256).Hash.ToLower()
    $size = (Get-Item -LiteralPath $e.path).Length
    if ($size -le 0 -or $size -gt 64MB) { Fail "artifact $($e.name) has insane size $size" }
    Copy-Item -LiteralPath $e.path -Destination "$tmpDir/$($e.name)" -Force
    $files += [ordered]@{ name = $e.name; sha256 = $h; size = $size }
    $sums += "$h  $($e.name)"
    Write-Host ("[publish] {0} sha256={1} size={2}" -f $e.name, $h, $size)
}

$manifest = [ordered]@{
    schema = 1
    evo = $evo
    channel = $channel
    signature = $null
    files = $files
    cs2_known_builds = @($fps)
}
($manifest | ConvertTo-Json -Depth 5) | Set-Content -LiteralPath "$tmpDir/evo-manifest.json" -Encoding Ascii
($sums -join "`n") | Set-Content -LiteralPath "$tmpDir/SHA256SUMS" -Encoding Ascii

$kb = @(
    "# evo known CS2 builds (client.dll size.mtime fingerprints).",
    "# Generated from version.json by tools/publish.ps1 - do not hand-edit."
    ""
)
foreach ($fp in $fps) { $kb += $fp }
($kb -join "`n") | Set-Content -LiteralPath "$tmpDir/known_builds.txt" -Encoding Ascii

# --- verify staged metadata against the actual artifacts ---
$errs = @()
$rm = Get-Content -LiteralPath "$tmpDir/evo-manifest.json" -Raw | ConvertFrom-Json
if ($rm.evo -ne $evo) { $errs += "manifest evo '$($rm.evo)' != version.json '$evo'" }
if ($rm.channel -ne $channel) { $errs += "manifest channel mismatch" }
if ([int]$rm.schema -ne 1) { $errs += "manifest schema != 1" }
foreach ($f in $rm.files) {
    $sp = "$tmpDir/$($f.name)"
    if (!(Test-Path -LiteralPath $sp)) { $errs += "listed artifact missing: $($f.name)"; continue }
    $ah = (Get-FileHash -LiteralPath $sp -Algorithm SHA256).Hash.ToLower()
    $as = (Get-Item -LiteralPath $sp).Length
    if ($ah -ne ([string]$f.sha256).ToLower()) { $errs += "sha256 mismatch: $($f.name)" }
    if ($as -ne [long]$f.size) { $errs += "size mismatch: $($f.name)" }
}
$kbLines = Get-Content -LiteralPath "$tmpDir/known_builds.txt" | Where-Object { $_ -and -not $_.StartsWith("#") }
$kbDiff = Compare-Object @($kbLines) @($fps)
if ($kbDiff) { $errs += "known_builds.txt does not match version.json" }
if ($errs.Count) {
    Remove-Item -LiteralPath $tmpDir -Recurse -Force
    Fail ("staged release failed verification:`n  - " + ($errs -join "`n  - "))
}
Write-Host "[publish] staged release verified (manifest/sha/size/known_builds match)"

# --- atomic move into place ---
if (Test-Path -LiteralPath $outDir) { Remove-Item -LiteralPath $outDir -Recurse -Force }
Move-Item -LiteralPath $tmpDir -Destination $outDir -Force
Write-Host "[publish] wrote $outDir (evo-manifest.json, SHA256SUMS, known_builds.txt)"
Write-Host "[publish] install: copy evo.dll as evo.dll.new + evo-manifest.json beside the launcher, restart it."
