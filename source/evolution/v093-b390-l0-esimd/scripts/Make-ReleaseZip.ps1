[CmdletBinding()]
param(
    [string]$PackageDir = 'E:\NR-Workspaces-20261015\vulkan\work\EXP-L0-NRVK-BRIDGE-V08-20261127\dist\Intel-NR-DX12-v0.8-bmg',
    [string]$OutDir = 'E:\NR-Workspaces-20261015\vulkan\work\EXP-L0-NRVK-BRIDGE-V08-20261127\dist\release-zips'
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$pkg = [IO.Path]::GetFullPath($PackageDir)
$out = [IO.Path]::GetFullPath($OutDir)
New-Item -ItemType Directory -Force -Path $out | Out-Null

$stageRoot = Join-Path $out '_stage'
if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force }
New-Item -ItemType Directory -Force -Path $stageRoot | Out-Null

try {
    # Verify source package first
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $pkg 'Setup-Intel.ps1') -VerifyPackage
    if ($LASTEXITCODE -ne 0) { throw 'Source package failed -VerifyPackage' }

    # 1. Weightless GitHub Release archive
    $wlDir = Join-Path $stageRoot 'Intel-NR-DX12-v0.8.1-bmg'
    Write-Host 'Staging weightless GitHub release...'
    Copy-Item -LiteralPath $pkg -Destination $wlDir -Recurse -Force
    foreach ($m in @('full','small')) {
        $cdir = Join-Path $wlDir "payload\nr-intel\$m\assets\cold"
        if (Test-Path -LiteralPath $cdir) {
            Get-ChildItem -LiteralPath $cdir -Filter '*.bin' -File | Remove-Item -Force
        }
    }
    $wlManifestPath = Join-Path $wlDir 'PACKAGE-MANIFEST.json'
    $mObj = Get-Content -LiteralPath $wlManifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $filteredFiles = @($mObj.files | Where-Object { $_.path -notmatch '^nr-intel/(full|small)/assets/cold/' })
    $wlOut = [ordered]@{
        version = $mObj.version
        weights_bundled = $false
        models = $mObj.models
        files = $filteredFiles
        package_files = $mObj.package_files
    }
    [IO.File]::WriteAllText($wlManifestPath, ($wlOut | ConvertTo-Json -Depth 8) + "`n", (New-Object Text.UTF8Encoding($false)))

    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $wlDir 'Setup-Intel.ps1') -VerifyPackage
    if ($LASTEXITCODE -ne 0) { throw 'Weightless staged package failed -VerifyPackage' }
    $remainingBins = @(Get-ChildItem -LiteralPath (Join-Path $wlDir 'payload\nr-intel') -Recurse -Filter '*.bin' -File | Where-Object { $_.FullName -match '\\assets\\cold\\' })
    if ($remainingBins.Count -ne 0) { throw "Weightless stage still contains $($remainingBins.Count) cold .bin files" }

    $wlZip = Join-Path $out 'Intel-NR-DX12-v0.8.1-bmg-github-noweights.zip'
    if (Test-Path -LiteralPath $wlZip) { Remove-Item -LiteralPath $wlZip -Force }
    [IO.Compression.ZipFile]::CreateFromDirectory($wlDir, $wlZip, [IO.Compression.CompressionLevel]::Optimal, $true)

    # 2. Full portable archive
    $fullDir = Join-Path $stageRoot 'full\Intel-NR-DX12-v0.8.1-bmg'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $fullDir) | Out-Null
    Write-Host 'Staging full portable release...'
    Copy-Item -LiteralPath $pkg -Destination $fullDir -Recurse -Force
    $fullManifestPath = Join-Path $fullDir 'PACKAGE-MANIFEST.json'
    $fObj = Get-Content -LiteralPath $fullManifestPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $fullOut = [ordered]@{
        version = $fObj.version
        weights_bundled = $true
        models = $fObj.models
        files = $fObj.files
        package_files = $fObj.package_files
    }
    [IO.File]::WriteAllText($fullManifestPath, ($fullOut | ConvertTo-Json -Depth 8) + "`n", (New-Object Text.UTF8Encoding($false)))
    & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $fullDir 'Setup-Intel.ps1') -VerifyPackage
    if ($LASTEXITCODE -ne 0) { throw 'Full staged package failed -VerifyPackage' }

    $fullZip = Join-Path $out 'Intel-NR-DX12-v0.8.1-bmg-full-portable.zip'
    if (Test-Path -LiteralPath $fullZip) { Remove-Item -LiteralPath $fullZip -Force }
    [IO.Compression.ZipFile]::CreateFromDirectory($fullDir, $fullZip, [IO.Compression.CompressionLevel]::Optimal, $true)

    # Audit weightless zip entries
    $za = [IO.Compression.ZipFile]::OpenRead($wlZip)
    try {
        $leaked = @($za.Entries | Where-Object { $_.FullName -match 'assets/cold/.*\.bin$' })
        if ($leaked.Count -ne 0) { throw "Weightless zip leaked $($leaked.Count) cold .bin entries!" }
        $wlCount = $za.Entries.Count
    } finally { $za.Dispose() }

    foreach ($z in @($wlZip, $fullZip)) {
        $fi = Get-Item -LiteralPath $z
        $h = (Get-FileHash -LiteralPath $z -Algorithm SHA256).Hash.ToLowerInvariant()
        Write-Host ("{0} | {1:N2} MB ({2} B) | sha256={3}" -f $fi.Name, ($fi.Length / 1MB), $fi.Length, $h)
    }
    Write-Host ("Weightless zip entries={0}, cold_bins=0" -f $wlCount)
    if ((Get-Item -LiteralPath $wlZip).Length -ge 300MB) {
        throw "Weightless zip exceeded 300 MB!"
    }
} finally {
    if (Test-Path -LiteralPath $stageRoot) { Remove-Item -LiteralPath $stageRoot -Recurse -Force -ErrorAction SilentlyContinue }
}
