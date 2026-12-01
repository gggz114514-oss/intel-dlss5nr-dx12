param(
    [Parameter(Mandatory=$true)][ValidateSet('small','full')][string]$Model,
    [switch]$BridgeOnly
)
$ErrorActionPreference = 'Stop'
$work = "D:\b390-nr\work"
$kDir = "$work\esimd-kernels\$Model"
$gDir = "$work\bridge-v081\generated\$Model"
$pDir = "$work\payload-b390\nr-intel\$Model"

if (-not $BridgeOnly) {
    Write-Host "[$Model] Syncing kernel headers esimd-kernels -> bridge-v081/generated..."
    Get-ChildItem "$kDir\*.hpp" | Where-Object { $_.Name -notin @('graph.hpp','recorded_stage2.hpp') } | ForEach-Object {
        Copy-Item $_.FullName "$gDir\$($_.Name)" -Force
    }

    $aotBuild = "$work\aot-$Model-build"
    $auditDir = "$work\aot-$Model-audit"
    if (Test-Path $aotBuild) { Remove-Item $aotBuild -Recurse -Force }
    if (Test-Path $auditDir) { Remove-Item $auditDir -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $aotBuild, $auditDir | Out-Null

    Write-Host "[$Model] AOT compiling stage2.cpp (-device ptl, -fno-fast-math -ffp-contract=off)..."
    $exeOut = if ($Model -eq 'small') { "$aotBuild\stage2_small.exe" } else { "$aotBuild\stage2.exe" }
    $cmdScript = @"
@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
call "C:\Program Files (x86)\Intel\oneAPI\setvars.bat" >nul || exit /b 1
set "TMP=$aotBuild"
set "TEMP=$aotBuild"
cd /d "$aotBuild"
icx-cl /I"$work\esimd-kernels\common\stage1" /I"$work\esimd-kernels\common\official" ^
    /nologo /std:c++17 /O2 /clang:-fno-fast-math /EHsc ^
    -Wno-deprecated-declarations -Wno-ignored-attributes /clang:-ffp-contract=off ^
    -fsycl /Qsave-temps /clang:-fno-sycl-dead-args-optimization ^
    -fsycl-targets=spir64_gen -Xs "-device ptl" ^
    /Fe:"$exeOut" "$kDir\stage2.cpp"
"@
    $cmdPath = "$aotBuild\compile.cmd"
    [IO.File]::WriteAllText($cmdPath, $cmdScript, [Text.Encoding]::ASCII)
    cmd /c "`"$cmdPath`""
    if ($LASTEXITCODE -ne 0) { throw "icx-cl AOT compilation failed for $Model (rc=$LASTEXITCODE)" }

    $zebin = Get-ChildItem "$aotBuild\*.out" | Sort-Object Length -Descending | Select-Object -First 1
    $hdr   = Get-ChildItem "$aotBuild\*header*.h" | Sort-Object Length -Descending | Select-Object -First 1
    if (-not $zebin -or -not $hdr) { throw "Missing .out zebin or ABI header in $aotBuild" }

    Write-Host "[$Model] Auditing zebin ($($zebin.Name), $($zebin.Length) B) via ocloc disasm..."
    $ocloc = "C:\Program Files (x86)\Intel\oneAPI\2026.2\bin\ocloc.exe"
    $prevPath = $env:PATH
    $env:PATH = (Split-Path $ocloc) + ";" + $prevPath
    try {
        & $ocloc disasm -file $zebin.FullName -device ptl -dump $auditDir 2>&1 | Out-Null
    } finally { $env:PATH = $prevPath }

    $spv = Get-Item "$auditDir\.spv"
    $zeInfo = Get-Content "$auditDir\.ze_info" -Raw
    $kernels = ([regex]::Matches($zeInfo, '(?m)^\s*-\s+name:\s+(\S+)') | ForEach-Object { $_.Groups[1].Value })
    $spills = [regex]::Matches($zeInfo, '(?m)^\s*spill_mem_size:\s+(\d+)') | Where-Object { [int]$_.Groups[1].Value -gt 0 }
    $privs  = [regex]::Matches($zeInfo, '(?m)^\s*private_mem_size:\s+(\d+)') | Where-Object { [int]$_.Groups[1].Value -gt 0 }
    $grfs   = ([regex]::Matches($zeInfo, '(?m)^\s*grf_count:\s+(\d+)') | ForEach-Object { [int]$_.Groups[1].Value })
    $maxGrf = if ($grfs.Count) { ($grfs | Measure-Object -Maximum).Maximum } else { 0 }
    Write-Host "[$Model] Audit: kernels=$($kernels.Count) max_grf=$maxGrf spills=$($spills.Count) private=$($privs.Count)"
    if ($spills.Count -gt 0 -or $privs.Count -gt 0) {
        throw "[$Model] FAILED audit: non-zero spill ($($spills.Count)) or private ($($privs.Count))!"
    }

    Copy-Item $hdr.FullName   "$gDir\kernel_abi.hpp" -Force
    Copy-Item $zebin.FullName "$kDir\native\ptl.zebin" -Force
    Copy-Item $spv.FullName   "$kDir\native\.spv" -Force
    Copy-Item $zebin.FullName "$pDir\ptl.zebin" -Force
    Copy-Item $spv.FullName   "$pDir\kernels.spv" -Force
}

Write-Host "[$Model] Rebuilding nrvk_bridge.dll..."
cmd /c "cd /d $work\bridge-v081 && call build-engine.cmd $Model && call build-bridge.cmd $Model"
if ($LASTEXITCODE -ne 0) { throw "bridge build failed for $Model" }

Copy-Item "$work\bridge-v081\build\$Model\nrvk_bridge.dll" "$pDir\nrvk_bridge.dll" -Force
if ($Model -eq 'full') {
    Copy-Item "$work\bridge-v081\build\full\nrvk_bridge.dll" "$work\payload-b390\nrvk_bridge.dll" -Force
}
Write-Host "[$Model] Deployed successfully to $pDir" -ForegroundColor Green
