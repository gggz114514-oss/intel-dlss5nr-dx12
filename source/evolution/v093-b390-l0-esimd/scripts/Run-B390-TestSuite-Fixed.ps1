[CmdletBinding()]
param(
    [string]$PayloadDir,
    [ValidateSet('all','probe','offline','smoke','matrix','lifecycle','pacing')][string]$Suite = 'smoke',
    [ValidateSet('both','full','small')][string]$Model = 'both',
    [string]$OutDir,
    [switch]$KeepFrames
)
$ErrorActionPreference = 'Stop'
$kitRoot = "D:\b390-nr\B390-DevKit-v0.8.1\Intel-NR-v0.8.1-B390-TestKit\Intel-NR-v0.8.1-B390-TestKit"
$binDir = Join-Path $kitRoot 'bin'

function Find-PayloadDir([string]$explicit) {
    $cands = @()
    if ($explicit) { $cands += $explicit }
    $parent = Split-Path -Parent $kitRoot
    $cands += @(
        (Join-Path $kitRoot 'payload'),
        (Join-Path $parent 'payload'),
        (Join-Path $parent 'Intel-NR-DX12-v0.8.1-bmg\payload'),
        (Join-Path $parent 'Intel-NR-DX12-v0.8-bmg\payload')
    )
    foreach ($c in $cands) {
        if (-not $c) { continue }
        try { $full = [IO.Path]::GetFullPath($c) } catch { continue }
        if (Test-Path -LiteralPath (Join-Path $full 'nr-intel\full\manifest\port_network_runtime.txt') -PathType Leaf) {
            return $full
        }
    }
    return $null
}

$resolvedPayload = Find-PayloadDir $PayloadDir
if ($Suite -ne 'probe' -and -not $resolvedPayload) {
    throw "Payload directory not found. Pass -PayloadDir <path-to-payload>."
}

if (-not $OutDir) {
    $OutDir = Join-Path $kitRoot ('results\' + (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
$OutDir = [IO.Path]::GetFullPath($OutDir)
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$goldenPath = Join-Path $kitRoot 'golden\b580_golden_frames_sha256.json'
$golden = if (Test-Path -LiteralPath $goldenPath -PathType Leaf) {
    Get-Content -LiteralPath $goldenPath -Raw -Encoding UTF8 | ConvertFrom-Json
} else { $null }

$selectedModels = switch ($Model) {
    'full' { @('full') }
    'small' { @('small') }
    default { @('full', 'small') }
}

function Get-Sha256Lower([string]$p) {
    $sha = [Security.Cryptography.SHA256]::Create()
    $fs = [IO.File]::OpenRead($p)
    try {
        return ([BitConverter]::ToString($sha.ComputeHash($fs))).Replace('-', '').ToLowerInvariant()
    } finally { $fs.Dispose(); $sha.Dispose() }
}

function Get-Median([double[]]$vals) {
    if (-not $vals -or $vals.Count -eq 0) { return $null }
    $s = @($vals | Sort-Object)
    $mid = [int][Math]::Floor($s.Count / 2)
    if ($s.Count % 2 -eq 1) { return [Math]::Round($s[$mid], 3) }
    return [Math]::Round(($s[$mid - 1] + $s[$mid]) / 2.0, 3)
}

function Collect-RuntimeDiag([string]$evDir) {
    $diag = @{}
    foreach ($rel in @('status.json','nr_stall.log','nr_frame.log')) {
        foreach ($sub in @('', 'full', 'small')) {
            $p = if ($sub) { Join-Path $resolvedPayload "nr-intel\$sub\$rel" } else { Join-Path $resolvedPayload "nr-intel\$rel" }
            if (Test-Path -LiteralPath $p -PathType Leaf) {
                $dstName = if ($sub) { "$sub-$rel" } else { $rel }
                Copy-Item -LiteralPath $p -Destination (Join-Path $evDir $dstName) -Force
                if ($rel -eq 'status.json') {
                    try { $diag[$dstName] = Get-Content -LiteralPath $p -Raw -Encoding UTF8 | ConvertFrom-Json } catch { }
                }
                Remove-Item -LiteralPath $p -Force
            }
        }
    }
    return $diag
}

function Invoke-Native([string]$exe, [string[]]$argList) {
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $lines = & $exe @argList 2>&1
        $rc = $LASTEXITCODE
        $text = ($lines | ForEach-Object { $_.ToString() }) -join [Environment]::NewLine
        return @{ exitCode = $rc; output = $text }
    } finally {
        $ErrorActionPreference = $prev
    }
}

function Run-Probe {
    $evDir = Join-Path $OutDir 'probe'
    New-Item -ItemType Directory -Force -Path $evDir | Out-Null
    $exe = Join-Path $binDir 'b390_d3d12_l0_probe.exe'
    $r = Invoke-Native $exe @('--probe')
    $rc = $r.exitCode; $txt = $r.output
    [IO.File]::WriteAllText((Join-Path $evDir 'probe.log'), $txt, (New-Object Text.UTF8Encoding($false)))
    $ok = ($rc -eq 0) -and ($txt -match 'PROBE_COMPLETE comparisons_failed=0')
    Write-Host ("[PROBE] rc={0} pass={1}" -f $rc, $ok) -ForegroundColor $(if ($ok) { 'Green' } else { 'Red' })
    return @{ passed = $ok; exitCode = $rc; log = (Join-Path $evDir 'probe.log') }
}

function Run-Offline {
    $evDir = Join-Path $OutDir 'offline'
    New-Item -ItemType Directory -Force -Path $evDir | Out-Null
    $allOk = $true
    $results = [ordered]@{}
    $sizes = @(@(1280,720), @(1920,1080), @(2560,1440))
    foreach ($m in $selectedModels) {
        $planExe = Join-Path $binDir ("plan_$m.exe")
        $manifestDir = Join-Path $resolvedPayload "nr-intel\$m\manifest"
        $expectLaunches = if ($m -eq 'full') { 217 } else { 107 }
        $mRes = [ordered]@{ routes = @(); componentSelfTest = $false }
        foreach ($sz in $sizes) {
            $w = $sz[0]; $h = $sz[1]
            $r = Invoke-Native $planExe @($manifestDir, "$w", "$h")
            $rc = $r.exitCode; $outTxt = $r.output
            $tag = "OFFLINE passes=$expectLaunches resolution=${w}x${h}"
            $ok = ($rc -eq 0) -and ($outTxt.Contains($tag))
            if (-not $ok) { $allOk = $false }
            $mRes.routes += @{ size = "${w}x${h}"; passed = $ok; exitCode = $rc }
            [IO.File]::WriteAllText((Join-Path $evDir "plan-$m-${w}x${h}.log"), $outTxt, (New-Object Text.UTF8Encoding($false)))
            Write-Host ("[OFFLINE] {0} {1}x{2} passes={3} -> {4}" -f $m, $w, $h, $expectLaunches, $ok)
        }
        $hostExe = Join-Path $binDir 'intel_host_gpu.exe'
        $cliArgs = @($resolvedPayload)
        if ($m -eq 'small') { $cliArgs += '--small' }
        $cliArgs += '--probe-only'
        $hr = Invoke-Native $hostExe $cliArgs
        $hRc = $hr.exitCode; $hTxt = $hr.output
        $hOk = ($hRc -eq 0) -and ($hTxt -match 'runtime self test: rc=0')
        if (-not $hOk) { $allOk = $false }
        $mRes.componentSelfTest = $hOk
        [IO.File]::WriteAllText((Join-Path $evDir "host-probe-$m.log"), $hTxt, (New-Object Text.UTF8Encoding($false)))
        Write-Host ("[OFFLINE] {0} component-self-test rc={1} -> {2}" -f $m, $hRc, $hOk) -ForegroundColor $(if ($hOk) { 'Green' } else { 'Red' })
        $results[$m] = $mRes
    }
    return @{ passed = $allOk; models = $results }
}

function Invoke-HostCase([string]$label, [string[]]$hostArgs, [bool]$dumpFrames, [string]$goldenKey) {
    $evDir = Join-Path $OutDir $label
    New-Item -ItemType Directory -Force -Path $evDir | Out-Null
    $hostExe = Join-Path $binDir 'intel_host_gpu.exe'

    # Clean stale runtime files before launch
    Collect-RuntimeDiag $evDir | Out-Null

    $prevTimes = $env:NR_V08_GPU_TIMES
    $prevDump = $env:NR_V08_FRAME_DUMP
    $env:NR_V08_GPU_TIMES = '1'
    if ($dumpFrames) { $env:NR_V08_FRAME_DUMP = $evDir } else { Remove-Item Env:NR_V08_FRAME_DUMP -ErrorAction SilentlyContinue }
    try {
        $allArgs = @($resolvedPayload) + $hostArgs
        $r = Invoke-Native $hostExe $allArgs
        $txt = $r.output
        $rc = $r.exitCode
    } finally {
        if ($null -ne $prevTimes) { $env:NR_V08_GPU_TIMES = $prevTimes } else { Remove-Item Env:NR_V08_GPU_TIMES -ErrorAction SilentlyContinue }
        if ($null -ne $prevDump) { $env:NR_V08_FRAME_DUMP = $prevDump } else { Remove-Item Env:NR_V08_FRAME_DUMP -ErrorAction SilentlyContinue }
    }
    [IO.File]::WriteAllText((Join-Path $evDir 'host.log'), $txt, (New-Object Text.UTF8Encoding($false)))
    $diag = Collect-RuntimeDiag $evDir
    $passToken = ($rc -eq 0) -and ($txt -match '(?m)^PASS\s*$')

    $prep = @(); $net = @(); $rec = @(); $chain = @(); $hist = @()
    foreach ($m in [regex]::Matches($txt, 'frame=(\d+) history=(\d+) prepare_ms=([\d.]+) network_ms=([\d.]+) recover_ms=([\d.]+) chain_ms=([\d.]+)')) {
        $hist += [int]$m.Groups[2].Value
        $prep += [double]$m.Groups[3].Value
        $net += [double]$m.Groups[4].Value
        $rec += [double]$m.Groups[5].Value
        $chain += [double]$m.Groups[6].Value
    }
    $med = [ordered]@{
        prepare_ms = Get-Median $prep
        network_ms = Get-Median $net
        recover_ms = Get-Median $rec
        chain_ms   = Get-Median $chain
    }

    $exactMatches = 0; $goldenChecked = 0
    if ($dumpFrames) {
        $gCase = if ($golden -and $goldenKey -and $golden.cases.PSObject.Properties[$goldenKey]) { $golden.cases.$goldenKey } else { $null }
        for ($i = 0; $i -lt 7; $i++) {
            $fp = Join-Path $evDir "frame-$i.rgba32"
            if (Test-Path -LiteralPath $fp -PathType Leaf) {
                $fh = Get-Sha256Lower $fp
                if ($gCase -and $gCase.frames.Count -gt $i) {
                    $goldenChecked++
                    if ($fh -eq $gCase.frames[$i].sha256) { $exactMatches++ }
                }
                if (-not $KeepFrames) { Remove-Item -LiteralPath $fp -Force }
            }
        }
    }

    $stallOk = $true
    foreach ($kv in $diag.GetEnumerator()) {
        if ($kv.Value -and ($kv.Value.bypass -ne 0 -or $kv.Value.gpu_timeout -ne 0 -or $kv.Value.ring_full -ne 0)) { $stallOk = $false }
    }
    $passed = $passToken -and $stallOk
    Write-Host ("[{0}] pass={1} chain={2}ms (prep={3} net={4} rec={5}) golden_sha_match={6}/{7}" -f $label, $passed, $med.chain_ms, $med.prepare_ms, $med.network_ms, $med.recover_ms, $exactMatches, $goldenChecked) -ForegroundColor $(if ($passed) { 'Green' } else { 'Red' })
    return [ordered]@{
        passed = $passed
        exitCode = $rc
        history = $hist
        median_ms = $med
        golden_exact_matches = $exactMatches
        golden_frames_checked = $goldenChecked
    }
}

function Run-Matrix([bool]$smokeOnly) {
    $cases = if ($smokeOnly) {
        , @(1280,720,0)
    } else {
        @(@(1280,720,0), @(1920,1080,0), @(2560,1440,720), @(2560,1440,600), @(2560,1440,900), @(1920,1080,600))
    }
    $allOk = $true
    $out = [ordered]@{}
    foreach ($c in $cases) {
        $w = $c[0]; $h = $c[1]; $nh = $c[2]
        foreach ($m in $selectedModels) {
            $lbl = "${m}-${w}x${h}" + $(if ($nh -gt 0) { "-to-$nh" } else { '' })
            $cliArgs = @('--size', "${w}x${h}", '--frames', '7', '--same-frame', '--gpu-ms')
            if ($m -eq 'small') { $cliArgs += '--small' }
            if ($nh -gt 0) { $cliArgs += @('--height', "$nh") }
            $res = Invoke-HostCase $lbl $cliArgs $true $lbl
            if (-not $res.passed) { $allOk = $false }
            $out[$lbl] = $res
        }
    }
    return @{ passed = $allOk; cases = $out }
}

function Run-Lifecycle {
    $tests = @(
        @('life-full-to-small', @('--switch')),
        @('life-small-to-full', @('--small','--switch')),
        @('life-resize-full', @('--resize')),
        @('life-resize-small', @('--small','--resize')),
        @('life-replay', @('--replay')),
        @('life-structure-sweep', @('--small','--structure-sweep'))
    )
    $allOk = $true; $out = [ordered]@{}
    foreach ($t in $tests) {
        $cliArgs = @('--size', '1280x720', '--frames', '7', '--same-frame') + $t[1]
        $res = Invoke-HostCase $t[0] $cliArgs $false ''
        if (-not $res.passed) { $allOk = $false }
        $out[$t[0]] = $res
    }
    return @{ passed = $allOk; cases = $out }
}

function Run-Pacing {
    $evDir = Join-Path $OutDir 'pacing'
    New-Item -ItemType Directory -Force -Path $evDir | Out-Null
    $exe = Join-Path $binDir 'concurrent_pacing_bench.exe'
    $dll = Join-Path $resolvedPayload 'nr-intel\small\nrvk_bridge.dll'
    $man = Join-Path $resolvedPayload 'nr-intel\small\manifest'
    $allOk = $true; $out = [ordered]@{}
    foreach ($extra in @(0, 2)) {
        $r = Invoke-Native $exe @($dll, $man, "$extra")
        $txt = $r.output
        $rc = $r.exitCode
        $ok = ($rc -eq 0) -and (($txt -match 'PACING_RESULT\b.*bypass=0\b') -or ($txt -match 'PACING_BENCH'))
        if (-not $ok) { $allOk = $false }
        [IO.File]::WriteAllText((Join-Path $evDir "pacing-extra-$extra.log"), $txt, (New-Object Text.UTF8Encoding($false)))
        Write-Host ("[PACING extra={0}] rc={1} pass={2}" -f $extra, $rc, $ok) -ForegroundColor $(if ($ok) { 'Green' } else { 'Red' })
        foreach ($ln in ($txt -split "\r?\n")) {
            if ($ln -match 'PACING_RESULT|PACING_BENCH|PACING_ADAPTER|PACING_ZE_REPLAY') { Write-Host "  $ln" }
        }
        $out["extra_$extra"] = @{ passed = $ok; exitCode = $rc }
    }
    return @{ passed = $allOk; runs = $out }
}

$report = [ordered]@{
    timestamp = (Get-Date).ToString('o')
    suite = $Suite
    model = $Model
    payloadDir = $resolvedPayload
    sections = [ordered]@{}
    passed = $true
}

switch ($Suite) {
    'probe'     { $report.sections.probe = Run-Probe }
    'offline'   { $report.sections.offline = Run-Offline }
    'smoke'     { $report.sections.smoke = Run-Matrix $true }
    'matrix'    { $report.sections.matrix = Run-Matrix $false }
    'lifecycle' { $report.sections.lifecycle = Run-Lifecycle }
    'pacing'    { $report.sections.pacing = Run-Pacing }
    'all' {
        $report.sections.probe = Run-Probe
        $report.sections.offline = Run-Offline
        $report.sections.matrix = Run-Matrix $false
        $report.sections.lifecycle = Run-Lifecycle
        $report.sections.pacing = Run-Pacing
    }
}

foreach ($sec in $report.sections.Values) {
    if (-not $sec.passed) { $report.passed = $false }
}
$reportPath = Join-Path $OutDir 'report.json'
[IO.File]::WriteAllText($reportPath, ($report | ConvertTo-Json -Depth 8) + "`n", (New-Object Text.UTF8Encoding($false)))
Write-Host ("Report saved: {0} | OVERALL PASSED = {1}" -f $reportPath, $report.passed) -ForegroundColor $(if ($report.passed) { 'Green' } else { 'Red' })
if ($report.passed) { exit 0 } else { exit 1 }

