#requires -Version 5.1
<#
    MultiOpen smoke test (Windows PowerShell 5.1+ / PowerShell 7).

    Prerequisites:
      build\out\MultiOpen.exe
      build\test-out\SingleInstanceDemo64.exe
      build\test-out\SingleInstanceDemo32.exe

    Each scenario launches the demo target, which prints STARTED/ALREADY_RUNNING
    lines to stdout. We redirect its output to a log file via --args so no
    interactive window is needed. Instances are killed afterwards.
#>
param(
    [string]$Dist = (Join-Path $PSScriptRoot '..\build\out'),
    [string]$TestOut = (Join-Path $PSScriptRoot '..\build\test-out')
)

$ErrorActionPreference = 'Stop'
$hostExe = (Resolve-Path (Join-Path $Dist 'MultiOpen.exe')).Path
$demo64 = (Resolve-Path (Join-Path $TestOut 'SingleInstanceDemo64.exe')).Path
$demo32 = (Resolve-Path (Join-Path $TestOut 'SingleInstanceDemo32.exe')).Path
$logDir = Join-Path $env:TEMP ("MultiOpenSmoke_" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $logDir | Out-Null

$script:failures = 0
$script:passes = 0

function Kill-Demo {
    Get-Process -Name 'SingleInstanceDemo64','SingleInstanceDemo32','Inject32' -ErrorAction SilentlyContinue |
        Stop-Process -Force -ErrorAction SilentlyContinue
    Start-Sleep -Milliseconds 300
}

function Invoke-Host {
    param([string[]]$Arguments, [int]$TimeoutMs = 30000)
    $outFile = Join-Path $logDir ("host_" + [guid]::NewGuid().ToString('N') + ".log")
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $hostExe
    $psi.Arguments = ($Arguments | ForEach-Object {
        $e = $_.Replace('"', '\"')
        if ($e -match '\s') { '"' + $e + '"' } else { $e }
    }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.CreateNoWindow = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    $stdout = $p.StandardOutput.ReadToEnd()
    $stderr = $p.StandardError.ReadToEnd()
    if (-not $p.WaitForExit($TimeoutMs)) {
        $p.Kill()
        throw "host timed out: $($Arguments -join ' ')"
    }
    $text = $stdout + $stderr
    Set-Content -Path $outFile -Value $text -Encoding UTF8
    return [pscustomobject]@{ ExitCode = $p.ExitCode; Output = $text; File = $outFile }
}

function Check {
    param([string]$Name, [bool]$Condition, [string]$Detail = '')
    if ($Condition) {
        $script:passes++
        Write-Host ("PASS  " + $Name) -ForegroundColor Green
    } else {
        $script:failures++
        Write-Host ("FAIL  " + $Name + "  " + $Detail) -ForegroundColor Red
    }
}

function Count-In-Output {
    param([string]$Path, [string]$Needle)
    if (-not (Test-Path $Path)) { return 0 }
    $raw = Get-Content -Path $Path -Raw -ErrorAction SilentlyContinue
    if (-not $raw) { return 0 }
    return ([regex]::Matches($raw, [regex]::Escape($Needle))).Count
}

try {
    # ---- 1. Race: no guard, 3 instances should all stay alive ----
    Kill-Demo
    $log1 = Join-Path $logDir 'race.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','race','--count','3',
                       '--stabilize','700','--wait',
                       '--args',"--run 2500 --logfile `"$log1`"")
    Check 'race: exit code 0' ($r.ExitCode -eq 0) $r.Output
    Check 'race: 3 STARTED lines' ((Count-In-Output $log1 'STARTED') -eq 3) ("got " + (Count-In-Output $log1 'STARTED'))
    Kill-Demo

    # ---- 2. Named mutex, x64, inject mode ----
    Kill-Demo
    $log2 = Join-Path $logDir 'mutex64.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','2',
                       '--hooks','namedObjects','--stabilize','800',
                       '--args',"--mutex MultiOpenSmokeMutex --run 2500 --logfile `"$log2`"")
    Check 'mutex x64: exit code 0' ($r.ExitCode -eq 0) $r.Output
    Check 'mutex x64: 2 STARTED lines' ((Count-In-Output $log2 'STARTED') -eq 2) ("got " + (Count-In-Output $log2 'STARTED'))
    Check 'mutex x64: no ALREADY_RUNNING' ((Count-In-Output $log2 'ALREADY_RUNNING') -eq 0)
    Kill-Demo

    # ---- 3. Named mutex with injection disabled as a negative control ----
    Kill-Demo
    $log3 = Join-Path $logDir 'mutex_neg.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','2',
                       '--hooks','none','--stabilize','800',
                       '--args',"--mutex MultiOpenSmokeNeg --run 2500 --logfile `"$log3`"")
    Check 'negative control: fewer than 2 STARTED' ((Count-In-Output $log3 'STARTED') -lt 2) ("got " + (Count-In-Output $log3 'STARTED'))
    Kill-Demo

    # ---- 4. Lock file strong mode ----
    Kill-Demo
    $log4 = Join-Path $logDir 'lockfile.log'
    $lock = Join-Path $logDir 'demo.lock'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','2',
                       '--hooks','fileStrong','--strong-suffixes','.lock','--stabilize','800',
                       '--args',"--lockfile `"$lock`" --run 2500 --logfile `"$log4`"")
    Check 'lockfile: 2 STARTED lines' ((Count-In-Output $log4 'STARTED') -eq 2) ("got " + (Count-In-Output $log4 'STARTED'))
    Kill-Demo

    # ---- 5. Window detection ----
    Kill-Demo
    $log5 = Join-Path $logDir 'window.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','2',
                       '--hooks','windowHook','--stabilize','800',
                       '--args',"--window --run 2500 --logfile `"$log5`"")
    Check 'window: 2 STARTED lines' ((Count-In-Output $log5 'STARTED') -eq 2) ("got " + (Count-In-Output $log5 'STARTED'))
    Kill-Demo

    # ---- 6. 32-bit target through Inject32.exe (named mutex) ----
    Kill-Demo
    $log6 = Join-Path $logDir 'mutex32.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo32,'--mode','inject','--count','2',
                       '--hooks','namedObjects','--stabilize','1000',
                       '--args',"--mutex MultiOpenSmokeMutex32 --run 2500 --logfile `"$log6`"")
    Check 'mutex x86: exit code 0' ($r.ExitCode -eq 0) $r.Output
    Check 'mutex x86: 2 STARTED lines' ((Count-In-Output $log6 'STARTED') -eq 2) ("got " + (Count-In-Output $log6 'STARTED'))
    Kill-Demo

    # ---- 7. Isolated mode: two instances get separate APPDATA ----
    Kill-Demo
    $log7 = Join-Path $logDir 'isolated.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','isolated','--count','2',
                       '--stabilize','600',
                       '--args',"--run 2000 --logfile `"$log7`"")
    Check 'isolated: 2 STARTED lines' ((Count-In-Output $log7 'STARTED') -eq 2) ("got " + (Count-In-Output $log7 'STARTED'))
    Kill-Demo

    # ---- 7b. All hooks: HKLM registry access still works; diagnostics stay clean ----
    Kill-Demo
    $log7b = Join-Path $logDir 'allhooks.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','2',
                       '--hooks','all','--diag','--stabilize','900',
                       '--args',"--regcheck --mutex MultiOpenSmokeAll --run 2000 --logfile `"$log7b`"")
    Check 'all hooks: exit code 0' ($r.ExitCode -eq 0) $r.Output
    Check 'all hooks: 2 STARTED lines' ((Count-In-Output $log7b 'STARTED') -eq 2) ("got " + (Count-In-Output $log7b 'STARTED'))
    Check 'all hooks: HKLM readable' ((Count-In-Output $log7b 'REGCHECK ok') -eq 2) ("got " + (Count-In-Output $log7b 'REGCHECK ok'))
    Check 'all hooks: no NtOpenSection noise in diag' (-not ($r.Output -match 'NtOpenSection')) $r.Output
    Kill-Demo

    # ---- 7c. Legacy config (no version, mode=isolated) must migrate to Inject ----
    Kill-Demo
    $legacyCfg = Join-Path $logDir 'legacy.json'
    $log7c = Join-Path $logDir 'legacy.log'
    $legacyTarget = [ordered]@{
        name = 'LegacyDemo'
        exePath = $demo64
        workDir = $TestOut
        args = "--mutex MultiOpenSmokeLegacy --run 2000 --logfile `"$log7c`""
        mode = 'isolated'
        count = 2
        hooks = [ordered]@{
            namedObjects = $true; fileLock = $true; registry = $true
            denyTerminate = $true; hideFromEnum = $true; windowHook = $true
        }
    }
    @{ targets = @($legacyTarget) } | ConvertTo-Json -Depth 6 | Set-Content -Path $legacyCfg -Encoding UTF8
    $r = Invoke-Host @('--cli','launch','--config',$legacyCfg,'--target','LegacyDemo','--count','2','--stabilize','800')
    Check 'legacy config: migrated to Inject mode' ($r.Output -match '模式=Inject') $r.Output
    Check 'legacy config: hooks reset to namedObjects only' ($r.Output -match 'Hook 掩码=0x1') $r.Output
    Check 'legacy config: 2 STARTED lines' ((Count-In-Output $log7c 'STARTED') -eq 2) ("got " + (Count-In-Output $log7c 'STARTED'))
    Kill-Demo

    # ---- 7d. Child processes inherit payload hooks (process tree namespace) ----
    Kill-Demo
    $log7d = Join-Path $logDir 'propagate.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','2',
                       '--hooks','namedObjects','--stabilize','1000',
                       '--args',"--mutex MultiOpenSmokeProp --spawn-child --run 2500 --logfile `"$log7d`"")
    Check 'propagation: 2 parent STARTED lines' ((Count-In-Output $log7d 'STARTED') -eq 2) ("got " + (Count-In-Output $log7d 'STARTED'))
    Check 'propagation: children share parent namespace' ((Count-In-Output $log7d 'ALREADY_RUNNING') -eq 2) ("got " + (Count-In-Output $log7d 'ALREADY_RUNNING'))
    Check 'propagation: child exit code 3' ((Count-In-Output $log7d 'CHILD_EXIT=3') -eq 2) ("got " + (Count-In-Output $log7d 'CHILD_EXIT=3'))
    Kill-Demo

    # ---- 7e. Named pipe server + client are renamed consistently ----
    Kill-Demo
    $log7e = Join-Path $logDir 'pipe.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','2',
                       '--hooks','namedObjects','--stabilize','800',
                       '--args',"--mutex MultiOpenSmokePipe --pipecheck --run 1500 --logfile `"$log7e`"")
    Check 'pipe: 2 PIPECHECK ok' ((Count-In-Output $log7e 'PIPECHECK ok') -eq 2) ("got " + (Count-In-Output $log7e 'PIPECHECK ok'))
    Kill-Demo

    # ---- 8. Diagnostic dump should print hook records ----
    Kill-Demo
    $log8 = Join-Path $logDir 'diag.log'
    $r = Invoke-Host @('--cli','launch','--exe',$demo64,'--mode','inject','--count','1',
                       '--hooks','namedObjects','--diag','--stabilize','900',
                       '--args',"--mutex MultiOpenSmokeDiag --run 1500 --logfile `"$log8`"")
    Check 'diag: mentions NtCreateMutant' ($r.Output -match 'NtCreateMutant') $r.Output
    Kill-Demo
}
finally {
    Kill-Demo
}

Write-Host ""
Write-Host ("Result: " + $script:passes + " passed, " + $script:failures + " failed. Logs: " + $logDir)
if ($script:failures -gt 0) { exit 1 }
exit 0
