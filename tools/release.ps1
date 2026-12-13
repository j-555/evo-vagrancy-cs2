# evo release orchestrator (offline): validate -> build/package -> verify.
#
#   tools/release.ps1 -Dlls <client.dll> [panorama.dll ...] [-NewFingerprint <fp>] [-ConfirmFingerprint] [-DryRun] [-Force]
#
# Flow:
#   evo_dumper.py on the given CS2 DLLs (exit 0 required)
#       ↓
#   fingerprint gate for -NewFingerprint (must match a validated DLL)
#       ↓
#   publish.ps1 (build + stage + verify + atomic move)
#
# Automated vs human validation are separate things. This script ENFORCES
# that automated validation passed (dumper exit 0). In-game validation
# (inject, %TEMP%\evo_sigs.log core=OK, preview check) cannot be performed
# here. -ConfirmFingerprint only records that a human says that work was
# done -- it is a record, never proof of in-game validation.
#
# Fully offline: reads local DLLs, scans bytes, builds local artifacts,
# generates local metadata. No running game, injection, hooking, or server.

param(
    [string[]]$Dlls = @(),
    [string]$NewFingerprint = "",
    [switch]$ConfirmFingerprint,
    [switch]$DryRun,
    [switch]$Force
)

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
Set-Location -LiteralPath $root

function Fail($msg) { throw "release: $msg" }

if (-not $Dlls -or $Dlls.Count -eq 0) {
    Fail "no DLLs given. Example: tools/release.ps1 -Dlls <client.dll>,<panorama.dll>,<rendersystemdx11.dll>"
}
# powershell.exe -File passes -Dlls 'a','b' through as ONE comma-joined
# string (extra positionals are silently dropped), so normalize here.
# (A literal comma inside a DLL path is not supported by this CLI.)
$Dlls = @($Dlls | ForEach-Object { $_ -split ',' } | ForEach-Object { $_.Trim() } | Where-Object { $_ })
if ($Dlls.Count -eq 0) {
    Fail "no DLLs given after parsing -Dlls"
}
foreach ($d in $Dlls) {
    if (!(Test-Path -LiteralPath $d)) { Fail "DLL not found: $d" }
}
Write-Host "[release] validating $($Dlls.Count) DLL(s)"

# --- step 0: map/registry consistency (enforced; fail-closed on drift) ---
Write-Host "[release] step 0/3: check_sigmap.py (sigmap.json vs signatures.cpp)"
& python "$root/tools/check_sigmap.py"
if ($LASTEXITCODE -ne 0) {
    Fail "sigmap consistency FAILED (exit $LASTEXITCODE). Sync tools/sigmap.json with signatures.cpp first."
}

# --- step 1: automated signature gate (enforced, required only) ---
Write-Host "[release] step 1/3: evo_dumper.py --required-only on $($Dlls.Count) DLL(s)"
& python "$root/tools/evo_dumper.py" --required-only @Dlls
if ($LASTEXITCODE -ne 0) {
    Fail "required-signature gate FAILED (dumper exit $LASTEXITCODE). Fix required MISSING/MULTI/SKIP first (provide each home-module DLL)."
}
Write-Host "[release] automated signature gate PASSED"

# --- step 2: fingerprint gate ---
$versionJson = Get-Content -LiteralPath "$root/version.json" -Raw | ConvertFrom-Json
$known = @($versionJson.cs2_known_builds)
if ($NewFingerprint) {
    if ($NewFingerprint -notmatch '^\d+\.\d+$') { Fail "bad -NewFingerprint format (want <size>.<mtime>)" }
    $matched = $false
    foreach ($d in $Dlls) {
        $fi = Get-Item -LiteralPath $d
        $fp = "$($fi.Length).$($fi.LastWriteTimeUtc.ToFileTime())"
        if ($fp -eq $NewFingerprint) { $matched = $true; break }
    }
    if (-not $matched) {
        Fail "-NewFingerprint $NewFingerprint matches none of the validated DLLs (compute from size + UTC mtime)"
    }
    if ($known -notcontains $NewFingerprint) {
        Fail "-NewFingerprint $NewFingerprint is not in version.json cs2_known_builds (add it first)"
    }
    if (-not $ConfirmFingerprint) {
        Fail "new fingerprint requires -ConfirmFingerprint (records YOUR confirmation of in-game validation; not proof)"
    }
    Write-Host "[release] fingerprint $NewFingerprint validated against DLLs + version.json; human confirmation recorded"
} else {
    Write-Host "[release] no new fingerprint. version.json lists $($known.Count) known build(s)."
}

# --- human checklist (always printed; automation stops where playtesting starts) ---
$humanState = "NOT CONFIRMED (needs a human)"
if ($ConfirmFingerprint) { $humanState = "CONFIRMED (recorded)" }
Write-Host "[release] pre-publish checklist:"
Write-Host "[release]   [auto] dumper exit 0 on provided DLLs ............ PASSED"
Write-Host "[release]   [human] injected, evo_sigs.log core=OK ........... $humanState"
Write-Host "[release]   [human] preview/images sane in menu .............. $humanState"
if (-not $ConfirmFingerprint) {
    Write-Host "[release]   continuing WITHOUT human confirmation: automated checks only."
}

# --- step 3: publish (build + package + verify) ---
Write-Host "[release] step 3/3: publish.ps1"
$pubSplat = @{}
if ($DryRun) { $pubSplat["DryRun"] = $true }
if ($Force) { $pubSplat["Force"] = $true }
& "$root/tools/publish.ps1" @pubSplat
if ($LASTEXITCODE -ne 0) { Fail "publish.ps1 failed (exit $LASTEXITCODE)" }
Write-Host "[release] done."
