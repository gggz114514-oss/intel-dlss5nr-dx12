[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$Version,
    [Parameter(Mandatory=$true)][string]$PayloadDir,
    [string]$SourceWorkDir = "D:\b390-nr\work",
    [string]$OutDir = "",
    [string]$ReleaseNotesPath = "",
    [switch]$StripInOrderForV082
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$devkitRoot = "D:\b390-nr\B390-DevKit-v0.8.1"
$basePortable = Join-Path $devkitRoot "Intel-NR-DX12-v0.8.1-bmg-full-portable\Intel-NR-DX12-v0.8.1-bmg"
$baseNoWeights = Join-Path $devkitRoot "Intel-NR-DX12-v0.8.1-bmg-github-noweights\Intel-NR-DX12-v0.8.1-bmg"
$baseSourceKit = Join-Path $devkitRoot "Intel-NR-v0.8.1-B390-SourceKit\Intel-NR-v0.8.1-B390-SourceKit"

if (-not $OutDir) { $OutDir = "D:\b390-nr\releases\v$Version" }
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$OutDir = [IO.Path]::GetFullPath($OutDir)

if (-not $ReleaseNotesPath) {
    $cand = Join-Path $OutDir "RELEASE-NOTES-v$Version.md"
    if (Test-Path -LiteralPath $cand) { $ReleaseNotesPath = $cand }
}

$stageRoot = Join-Path $OutDir "_stage"
if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null

function Invoke-Robocopy([string]$src, [string]$dst, [string[]]$extraArgs = @()) {
    New-Item -ItemType Directory -Force -Path $dst | Out-Null
    $args = @($src, $dst, '/E', '/NFL', '/NDL', '/NJH', '/NJS', '/NC', '/NS', '/NP') + $extraArgs
    & robocopy @args | Out-Null
    if ($LASTEXITCODE -ge 8) { throw "robocopy failed ($LASTEXITCODE): $src -> $dst" }
    $global:LASTEXITCODE = 0
}

function Overlay-PayloadBinaries([string]$pkgRoot) {
    $dstPayload = Join-Path $pkgRoot 'payload'
    Copy-Item (Join-Path $PayloadDir 'nrvk_bridge.dll') (Join-Path $dstPayload 'nrvk_bridge.dll') -Force
    foreach ($m in @('full','small')) {
        $srcM = Join-Path $PayloadDir "nr-intel\$m"
        $dstM = Join-Path $dstPayload "nr-intel\$m"
        foreach ($f in @('ptl.zebin','bmg.zebin','kernels.spv','nrvk_bridge.dll')) {
            $sp = Join-Path $srcM $f
            if (-not (Test-Path -LiteralPath $sp)) { throw "Missing payload binary: $sp" }
            Copy-Item $sp (Join-Path $dstM $f) -Force
        }
    }
    if ($ReleaseNotesPath -and (Test-Path -LiteralPath $ReleaseNotesPath)) {
        Copy-Item $ReleaseNotesPath (Join-Path $pkgRoot (Split-Path $ReleaseNotesPath -Leaf)) -Force
    }
    # Write/update MODEL-STATUS.txt
    $status = @"
Intel Neural Rendering DX12 v$Version (Arc B390 / Xe3 + B580 / Xe2)
Target PTL AOT: ptl.zebin + kernels.spv (0 spill / 0 private)
Target BMG AOT: bmg.zebin
Models: 310.8.0 (full) + 310.9.16 (small)
Packaged: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')
"@
    [IO.File]::WriteAllText((Join-Path $pkgRoot 'MODEL-STATUS.txt'), $status, [Text.Encoding]::UTF8)
}

function Make-Zip([string]$folderPath, [string]$zipPath) {
    if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
    [System.IO.Compression.ZipFile]::CreateFromDirectory(
        $folderPath, $zipPath, [System.IO.Compression.CompressionLevel]::Fastest, $true
    )
    Write-Host ("Created {0} ({1:N2} MB)" -f (Split-Path $zipPath -Leaf), ((Get-Item $zipPath).Length / 1MB))
}

try {
    $pkgFolderName = "Intel-NR-DX12-v$Version-b390"

    # 1. Full portable
    Write-Host "[1/3] Staging $pkgFolderName (full-portable)..."
    $pStage = Join-Path $stageRoot "portable\$pkgFolderName"
    Invoke-Robocopy $basePortable $pStage
    Overlay-PayloadBinaries $pStage
    $zipPortable = Join-Path $OutDir "Intel-NR-DX12-v$Version-b390-full-portable.zip"
    Make-Zip $pStage $zipPortable

    # 2. GitHub no-weights
    Write-Host "[2/3] Staging $pkgFolderName (github-noweights)..."
    $nStage = Join-Path $stageRoot "noweights\$pkgFolderName"
    Invoke-Robocopy $baseNoWeights $nStage
    Overlay-PayloadBinaries $nStage
    $zipNoWeights = Join-Path $OutDir "Intel-NR-DX12-v$Version-b390-github-noweights.zip"
    Make-Zip $nStage $zipNoWeights

    # 3. SourceKit
    $skName = "Intel-NR-v$Version-B390-SourceKit"
    Write-Host "[3/3] Staging $skName..."
    $sStage = Join-Path $stageRoot "sourcekit\$skName"
    Invoke-Robocopy $baseSourceKit $sStage

    $xdBuild = @('/XD', 'build', 'aot-build', 'aot-audit', '__pycache__')
    $xfBin   = @('/XF', '*.obj', '*.lib', '*.exp', '*.pdb', '*.exe', '*.dll', '*.log', '*.zebin', '*.spv')
    Invoke-Robocopy (Join-Path $SourceWorkDir 'bridge-v081') (Join-Path $sStage 'bridge-v081') ($xdBuild + $xfBin)
    Invoke-Robocopy (Join-Path $SourceWorkDir 'esimd-kernels') (Join-Path $sStage 'esimd-kernels') ($xdBuild + $xfBin)

    if ($StripInOrderForV082) {
        $engPath = Join-Path $sStage 'bridge-v081\engine.cpp'
        $eng = [IO.File]::ReadAllText($engPath)
        $oldRec = @"
        const char* io_env=std::getenv("NR_V08_IN_ORDER");
        const bool is_ptl=((gpu.device_id()&0xff00u)==0xb000u);
        const bool in_order=(io_env && *io_env) ? (std::strcmp(io_env,"1")==0)
                                                 : (is_ptl && size_t(w)*h<=1280u*720u);
        const ze_command_list_flags_t cl_flags=in_order
            ? (ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY | ZE_COMMAND_LIST_FLAG_IN_ORDER)
            : ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY;
        const ze_command_list_desc_t desc{ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC,nullptr,gpu.engine_ordinal,cl_flags};
"@
        $newRec = "        const ze_command_list_desc_t desc{ZE_STRUCTURE_TYPE_COMMAND_LIST_DESC,nullptr,gpu.engine_ordinal,ZE_COMMAND_LIST_FLAG_EXPLICIT_ONLY};`r`n"
        $eng = $eng.Replace($oldRec, $newRec)
        $oldRest = @"
        struct Restore {
            NativeList& gpu;
            ze_command_list_handle_t list;
            bool skip_barriers;
            ~Restore(){gpu.list=list;gpu.skip_barriers=skip_barriers;current_list=nullptr;}
        } restore{gpu,gpu.list,gpu.skip_barriers};
        gpu.list=f.list;
        gpu.skip_barriers=in_order;
"@
        $newRest = @"
        struct Restore {
            NativeList& gpu;
            ze_command_list_handle_t list;
            ~Restore(){gpu.list=list;current_list=nullptr;}
        } restore{gpu,gpu.list};
        gpu.list=f.list;
"@
        $eng = $eng.Replace($oldRest, $newRest)
        [IO.File]::WriteAllText($engPath, $eng, (New-Object Text.UTF8Encoding($false)))

        foreach ($rel in @(
            'bridge-v081\generated\small\recorded_stage2.hpp',
            'bridge-v081\generated\full\recorded_stage2.hpp',
            'esimd-kernels\small\recorded_stage2.hpp',
            'esimd-kernels\full\recorded_stage2.hpp'
        )) {
            $rp = Join-Path $sStage $rel
            if (Test-Path -LiteralPath $rp) {
                $txt = [IO.File]::ReadAllText($rp)
                $txt = $txt -replace "(?m)^\s*bool skip_barriers=false;\r?\n", ""
                $txt = $txt -replace "if \(!skip_barriers\)\r?\n\s*", ""
                [IO.File]::WriteAllText($rp, $txt, (New-Object Text.UTF8Encoding($false)))
            }
        }
    }

    foreach ($sc in @('Rebuild-AOT-Model.ps1','Run-B390-TestSuite-Fixed.ps1','Package-Release.ps1')) {
        $sp = Join-Path $SourceWorkDir $sc
        if (Test-Path -LiteralPath $sp) { Copy-Item $sp (Join-Path $sStage "scripts\$sc") -Force }
    }
    foreach ($doc in @('B390-Porting-Plan-and-Schedule.md','B390-Benchmark-and-Optimization-Report.md','B390-V2-AMD-Comparison-and-Architecture-Plan.md')) {
        $dp = Join-Path "D:\b390-nr" $doc
        if (Test-Path -LiteralPath $dp) { Copy-Item $dp (Join-Path $sStage "docs\$doc") -Force }
    }
    if ($ReleaseNotesPath -and (Test-Path -LiteralPath $ReleaseNotesPath)) {
        Copy-Item $ReleaseNotesPath (Join-Path $sStage (Split-Path $ReleaseNotesPath -Leaf)) -Force
    }
    $zipSource = Join-Path $OutDir "$skName.zip"
    Make-Zip $sStage $zipSource

    # 4. SHA256SUMS.txt
    $sumLines = @()
    foreach ($f in @($zipPortable, $zipNoWeights, $zipSource)) {
        $h = (Get-FileHash $f -Algorithm SHA256).Hash.ToLowerInvariant()
        $sumLines += "$h  $(Split-Path $f -Leaf)"
    }
    foreach ($rel in @('nrvk_bridge.dll','nr-intel\full\ptl.zebin','nr-intel\full\bmg.zebin','nr-intel\full\kernels.spv','nr-intel\full\nrvk_bridge.dll','nr-intel\small\ptl.zebin','nr-intel\small\bmg.zebin','nr-intel\small\kernels.spv','nr-intel\small\nrvk_bridge.dll')) {
        $fp = Join-Path $PayloadDir $rel
        if (Test-Path -LiteralPath $fp) {
            $h = (Get-FileHash $fp -Algorithm SHA256).Hash.ToLowerInvariant()
            $sumLines += "$h  payload/$($rel.Replace('\','/'))"
        }
    }
    [IO.File]::WriteAllLines((Join-Path $OutDir 'SHA256SUMS.txt'), $sumLines, (New-Object Text.UTF8Encoding($false)))
    Write-Host "Wrote SHA256SUMS.txt to $OutDir"
} finally {
    if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force }
}
