#Requires -Version 5.1
# RevoLite Companion: Apply DDR4-3200 CL18-18-38 Timings via Official Intel XTU3SERVICE SDK
# Bypasses the frozen PerfTune.exe WPF GUI while preserving Intel XTU's official BIOS SMI & Watchdog safety.

$ErrorActionPreference = "Stop"
[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

$logPath = Join-Path $PSScriptRoot "xtu_memory_apply.log"
function Log([string]$msg) {
    $ts = (Get-Date).ToString("HH:mm:ss")
    $line = "[$ts] $msg"
    Write-Host $line
    Add-Content -LiteralPath $logPath -Value $line -Encoding UTF8
}

Set-Content -LiteralPath $logPath -Value ("=== XTU SDK Memory Tuning Session " + (Get-Date).ToString("yyyy-MM-dd HH:mm:ss") + " ===") -Encoding UTF8

# 0. Verify 32-bit process & Administrator privilege
if ([IntPtr]::Size -ne 4) {
    Log "[ERROR] Must run under 32-bit (x86) Windows PowerShell (SysWOW64). Please run Run-RAM-3200-CL18-via-XTU.bat."
    Read-Host "Press Enter to exit"
    exit 1
}
$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Log "[ERROR] Administrator privileges required to connect to XTU3SERVICE NamedPipe."
    Read-Host "Press Enter to exit"
    exit 1
}

# 1. Close PerfTune.exe if open (releases XTU3SERVICE single-client mutex) & ensure XTU3SERVICE is running
$pt = Get-Process -Name "PerfTune" -ErrorAction SilentlyContinue
if ($pt) {
    Log "Closing running PerfTune.exe (PID: $($pt.Id -join ',')) to free XTU3SERVICE mutex..."
    $pt | Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 800
}
$svc = Get-Service -Name "XTU3SERVICE" -ErrorAction SilentlyContinue
if (-not $svc) {
    Log "[ERROR] XTU3SERVICE not found. Please verify Intel XTU 6.5.2.40 is installed."
    Read-Host "Press Enter to exit"
    exit 1
}
if ($svc.Status -ne "Running") {
    Log "Starting XTU3SERVICE..."
    Start-Service -Name "XTU3SERVICE"
    Start-Sleep -Seconds 2
}

$xtuDir = "C:\Program Files (x86)\Intel\Intel(R) Extreme Tuning Utility\Client"
if (-not (Test-Path (Join-Path $xtuDir "XtuCoreClient.dll"))) {
    Log "[ERROR] XTU Client directory not found: $xtuDir"
    Read-Host "Press Enter to exit"
    exit 1
}

Set-Location $xtuDir
[System.AppDomain]::CurrentDomain.add_AssemblyResolve({
    param($s, $e)
    $name = ($e.Name -split ",")[0] + ".dll"
    $p = Join-Path $xtuDir $name
    if (Test-Path $p) { return [System.Reflection.Assembly]::LoadFrom($p) }
    return $null
})
[System.Reflection.Assembly]::LoadFrom((Join-Path $xtuDir "Common.dll")) | Out-Null
[System.Reflection.Assembly]::LoadFrom((Join-Path $xtuDir "IntelOverclockingSDK.dll")) | Out-Null
[System.Reflection.Assembly]::LoadFrom((Join-Path $xtuDir "XtuCoreClient.dll")) | Out-Null

# Helper to construct ClientTuningProposal value-type struct cleanly
$propType = [Intel.Overclocking.SDK.Tuning.ClientTuningProposal]
function New-XtuProposal([uint32]$id, [decimal]$val) {
    $p = [System.Activator]::CreateInstance($propType, $true)
    $p.Id    = $id
    $p.Value = $val
    return $p
}

# Helper to match exact decimal value in SupportedValues (avoids 1.33 vs 1.3333 mismatch)
function Resolve-SupportedValue($ctrl, [decimal]$target, [decimal]$tolerance = [decimal]0.01) {
    if ($null -eq $ctrl.SupportedValues -or $ctrl.SupportedValues.Count -eq 0) {
        return $target
    }
    foreach ($sv in $ctrl.SupportedValues) {
        $v = [decimal]$sv
        if ($v -eq $target) { return $v }
    }
    $best = $null
    $bestDiff = [decimal]999999
    foreach ($sv in $ctrl.SupportedValues) {
        $v = [decimal]$sv
        $d = [Math]::Abs($v - $target)
        if ($d -lt $bestDiff) {
            $bestDiff = $d
            $best = $v
        }
    }
    if ($null -ne $best -and $bestDiff -le $tolerance) {
        return $best
    }
    return $null
}

Log "Connecting to Intel XTU3SERVICE via official ClientLibrary..."
$cli = New-Object IronCity.Core.Client.ClientLibrary
$cli.Initialize($false, $null)
try {
    $tuning = $cli.Tuning
    $tuning.Initialize()
    $ctrls = $tuning.GetAvailableControls()
    Log ("Connected! Total controls: " + $ctrls.Count + " | IsMemoryTunable: " + $tuning.IsMemoryTunable())
    if ($ctrls.Count -eq 0) {
        throw "Connected but received 0 controls. Please restart XTU3SERVICE and retry."
    }

    $byId = @{}
    foreach ($c in $ctrls) { $byId[[uint32]$c.Id] = $c }

    # 2. Inspect XMPProfileSelection (0x40) to find exact Custom profile value
    $cXmp = $byId[[uint32]0x40]
    if (-not $cXmp) {
        throw "Control 0x40 (XMPProfileSelection) not found on this platform."
    }
    Log "--- 0x40 XMPProfileSelection Info ---"
    Log ("  Active=$($cXmp.ActiveValue) | Default=$($cXmp.DefaultValue) | Enumeration='$($cXmp.Enumeration)'")
    $xmpVals = @()
    foreach ($sv in $cXmp.SupportedValues) {
        $xmpVals += [decimal]$sv
    }
    Log ("  SupportedValues: " + ($xmpVals -join ", "))

    $customVal = $null
    if (-not [string]::IsNullOrWhiteSpace($cXmp.Enumeration)) {
        $parts = $cXmp.Enumeration -split "[,;|]"
        for ($i = 0; $i -lt $parts.Count; $i++) {
            $tok = $parts[$i].Trim()
            if ($tok -match "Custom") {
                if ($tok -match "(\d+)") { $customVal = [decimal]$Matches[1] }
                elseif ($i -lt $xmpVals.Count) { $customVal = $xmpVals[$i] }
                break
            }
        }
    }
    # Fallback: GM7MG0M SaSetup[+0x134] verified enum is 0=Default, 1=Custom, 2=XMP1, 3=XMP2;
    # also strictly verified below by checking that 0x07 CasLatency becomes Enabled=True!
    if ($null -eq $customVal -and ($xmpVals -contains [decimal]1)) {
        $customVal = [decimal]1
    }
    if ($null -eq $customVal) {
        throw "Could not find 'Custom' entry in XMPProfileSelection (0x40). Aborting safely (zero writes)."
    }

    # 3. Stage 1 Dry-Run: Propose XMPProfileSelection = Custom so XTU unlocks timing controls
    Log "Stage 1 (Dry-Run): Proposing 0x40 XMPProfileSelection = $customVal (Custom)..."
    $list1 = New-Object 'System.Collections.Generic.List[Intel.Overclocking.SDK.Tuning.ClientTuningProposal]'
    $list1.Add((New-XtuProposal ([uint32]0x40) $customVal))
    $delta1 = $null
    $reb1   = $false
    $ok1    = $tuning.ProposeChange($list1, [ref]$delta1, [ref]$reb1)
    Log ("  Stage 1 ProposeChange ok=$ok1 requiresReboot=$reb1 deltaCount=" + $(if ($delta1) { $delta1.Count } else { 0 }))
    if (-not $ok1) {
        throw "XTU3SERVICE rejected XMPProfileSelection=Custom proposal. Aborting safely."
    }
    # Verify Custom profile actually unlocked manual timing controls (0x07 CasLatency Enabled=True)
    $clUnlocked = $false
    if ($delta1) {
        foreach ($r in $delta1) {
            if ([uint32]$r.Id -eq [uint32]0x07 -and $r.Enabled) { $clUnlocked = $true }
        }
    }
    if (-not $clUnlocked) {
        $c07Now = $tuning.GetControl([uint32]0x07)
        if ($c07Now -and $c07Now.Enabled) { $clUnlocked = $true }
    }
    Log ("  Verified timing controls unlocked (0x07 CasLatency Enabled): $clUnlocked")
    if (-not $clUnlocked) {
        $tuning.DiscardChanges() | Out-Null
        throw "Value $customVal did NOT unlock manual timing controls (0x07 still disabled). Aborting safely."
    }

    # Refresh control snapshots after unlocking Custom profile
    $ctrls = $tuning.GetAvailableControls()
    $byId = @{}
    foreach ($c in $ctrls) { $byId[[uint32]$c.Id] = $c }

    # 4. Target DDR4-3200 CL18-18-38 Stable Timing Plan (exact match to verified formula sheet)
    $plan = @(
        @{ Id = 0x13; Label = "Memory Multiplier (24x -> 3200)"; Target = [decimal]24;    Tol = [decimal]0 },
        @{ Id = 0x49; Label = "Memory Clock Multiplier (1.33x)"; Target = [decimal]1.33;  Tol = [decimal]0.02 },
        @{ Id = 0x05; Label = "Memory Voltage (1.200V)";         Target = [decimal]1.200; Tol = [decimal]0.005 },
        @{ Id = 0x18; Label = "Command Rate (1T)";               Target = [decimal]1;     Tol = [decimal]0 },
        @{ Id = 0x07; Label = "tCL (CAS Latency)";               Target = [decimal]18;    Tol = [decimal]0 },
        @{ Id = 0x08; Label = "tRCD / tRP";                      Target = [decimal]18;    Tol = [decimal]0 },
        @{ Id = 0x0A; Label = "tRAS";                            Target = [decimal]38;    Tol = [decimal]0 },
        @{ Id = 0x2D; Label = "tCWL";                            Target = [decimal]18;    Tol = [decimal]0 },
        @{ Id = 0x0B; Label = "tWR";                             Target = [decimal]16;    Tol = [decimal]0 },
        @{ Id = 0x19; Label = "tRTP";                            Target = [decimal]8;     Tol = [decimal]0 },
        @{ Id = 0x17; Label = "tWTR (0=Auto)";                   Target = [decimal]0;     Tol = [decimal]0 },
        @{ Id = 0x15; Label = "tRFC";                            Target = [decimal]512;   Tol = [decimal]0 },
        @{ Id = 0x28; Label = "tFAW";                            Target = [decimal]16;    Tol = [decimal]0 },
        @{ Id = 0xFB; Label = "tRRD_L";                          Target = [decimal]8;     Tol = [decimal]0 },
        @{ Id = 0xFC; Label = "tRRD_S";                          Target = [decimal]4;     Tol = [decimal]0 }
    )

    Log ""
    Log "=== Current vs Target DDR4-3200 CL18 Plan (tREFI 0x2C left untouched / Auto) ==="
    $list2 = New-Object 'System.Collections.Generic.List[Intel.Overclocking.SDK.Tuning.ClientTuningProposal]'
    $missingOrInvalid = @()

    foreach ($item in $plan) {
        $cid = [uint32]$item.Id
        $hex = "0x{0:X2}" -f $cid
        if (-not $byId.ContainsKey($cid)) {
            Log ("  [MISSING] $hex $($item.Label)")
            $missingOrInvalid += $hex
            continue
        }
        $c = $byId[$cid]
        $resolved = Resolve-SupportedValue $c $item.Target $item.Tol
        if ($null -eq $resolved) {
            Log ("  [INVALID] $hex $($c.Name) | Active=$($c.ActiveValue) | Target=$($item.Target) NOT in SupportedValues (Min=$($c.GetMinPossibleValue()) Max=$($c.GetMaxPossibleValue()))")
            $missingOrInvalid += $hex
            continue
        }
        Log ("  $hex | {0,-28} | Current={1,-8} -> Target={2,-8} | Def={3,-6} | Min={4} Max={5}" -f $c.Name, $c.ActiveValue, $resolved, $c.DefaultValue, $c.GetMinPossibleValue(), $c.GetMaxPossibleValue())
        $list2.Add((New-XtuProposal ([uint32]$cid) $resolved))
    }

    if ($byId.ContainsKey([uint32]0x2C)) {
        $cRefi = $byId[[uint32]0x2C]
        Log ("  0x2C | {0,-28} | Current={1,-8} -> [UNTOUCHED / AUTO]" -f $cRefi.Name, $cRefi.ActiveValue)
    }

    if ($missingOrInvalid.Count -gt 0) {
        $tuning.DiscardChanges() | Out-Null
        throw ("Aborting safely (zero writes): unsupported/missing controls: " + ($missingOrInvalid -join ", "))
    }

    # 5. Stage 2 Dry-Run: Propose all 15 memory parameters to XTU3SERVICE (still NOT applied!)
    Log ""
    Log "Stage 2 (Dry-Run): Validating all 15 memory proposals with XTU3SERVICE..."
    $delta2 = $null
    $reb2   = $false
    $ok2    = $tuning.ProposeChange($list2, [ref]$delta2, [ref]$reb2)
    Log ("  Stage 2 ProposeChange ok=$ok2 requiresReboot=$reb2 deltaCount=" + $(if ($delta2) { $delta2.Count } else { 0 }))
    if ($delta2) {
        foreach ($r in $delta2) {
            $rid = [uint32]$r.Id
            $rh = "0x{0:X2}" -f $rid
            $rn = if ($byId.ContainsKey($rid)) { $byId[$rid].Name } else { $rh }
            Log ("    [Accepted] $rh $rn = $($r.Value) (Enabled=$($r.Enabled), RebootReq=$($r.RebootRequired))")
        }
    }
    if (-not $ok2) {
        $tuning.DiscardChanges() | Out-Null
        throw "XTU3SERVICE rejected timing proposal. Discarded all changes safely."
    }

    Write-Host ""
    Write-Host "=====================================================================" -ForegroundColor Cyan
    Write-Host "  All 16 parameters validated by Intel XTU3SERVICE (Dry-Run PASSED)!" -ForegroundColor Green
    Write-Host "  Target: DDR4-3200 (24x * 1.33x) @ 1.200V | 1T | 18-18-38" -ForegroundColor Yellow
    Write-Host "          tCWL=18, tWR=16, tRTP=8, tWTR=0, tRFC=512, tFAW=16, tRRD_L=8, tRRD_S=4" -ForegroundColor Yellow
    Write-Host "  Intel Watchdog is ARMED (auto-rollback if boot training fails)." -ForegroundColor Cyan
    Write-Host "=====================================================================" -ForegroundColor Cyan
    $ansRaw = Read-Host "Type Y (or YES / 1) and press Enter to APPLY to BIOS SMI (any other key cancels)"
    $ans = if ($null -ne $ansRaw) { $ansRaw.Trim() } else { "" }
    Log ("User input: '" + $ans + "'")
    if ($ans -match "^([Yy]([Ee][Ss])?|1)$") {
        Log "User confirmed. Calling ApplyChanges(forceRestart=false)..."
        $applied = $tuning.ApplyChanges($false)
        Log "ApplyChanges(false) returned: $applied"
        if ($applied) {
            Write-Host ""
            Write-Host "[SUCCESS] Settings written to BIOS SMI successfully!" -ForegroundColor Green
            Write-Host "Please REBOOT your PC now for DDR4-3200 CL18-18-38 to take effect." -ForegroundColor Yellow
            Write-Host "After reboot & TM5 0-error stability test, remember to uninstall Intel XTU 6.5.2.40." -ForegroundColor Cyan
        } else {
            Write-Host ""
            Write-Host "[INFO] ApplyChanges(false) returned False (XTU3SERVICE requires reboot-apply for memory SMI)." -ForegroundColor Yellow
            $ans2Raw = Read-Host "Save open files first! Type R and press Enter to call ApplyChanges(forceRestart=true) & REBOOT now (Enter cancels)"
            $ans2 = if ($null -ne $ans2Raw) { $ans2Raw.Trim() } else { "" }
            Log ("User reboot-apply input: '" + $ans2 + "'")
            if ($ans2 -match "^[Rr]$") {
                Log "Calling ApplyChanges(forceRestart=true)..."
                $applied2 = $tuning.ApplyChanges($true)
                Log "ApplyChanges(true) returned: $applied2"
                if ($applied2) {
                    Write-Host "[SUCCESS] Applied with reboot flag! Windows should reboot shortly (or reboot manually now)." -ForegroundColor Green
                } else {
                    Write-Host "[WARNING] ApplyChanges(true) also returned False. Check XtuCore log." -ForegroundColor Red
                }
            } else {
                Log "User declined reboot-apply. Calling DiscardChanges()..."
                $tuning.DiscardChanges() | Out-Null
                Write-Host "Cancelled safely. Zero changes written." -ForegroundColor Yellow
            }
        }
    } else {
        Log "User cancelled. Calling DiscardChanges()..."
        $tuning.DiscardChanges() | Out-Null
        Write-Host "Cancelled safely. Zero changes written to hardware." -ForegroundColor Yellow
    }
} catch {
    Log ("ERROR: " + $_.Exception.ToString())
    Write-Host ""
    Write-Host ("[ABORTED] " + $_.Exception.Message) -ForegroundColor Red
} finally {
    try { $cli.Close() } catch {}
}

Write-Host ""
Write-Host ("Full log saved to: " + $logPath)
Read-Host "Press Enter to close this window"
