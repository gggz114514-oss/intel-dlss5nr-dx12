# Build only from explicit owned inputs. No external dependency cache is a build input.
param(
    [Parameter(Mandatory)][string]$Baseline,
    [Parameter(Mandatory)][string]$HostExe,
    [Parameter(Mandatory)][string]$Launcher,
    [string]$PresenterExe = '',
    [Parameter(Mandatory)][string]$Addon64,
    [Parameter(Mandatory)][string]$Addon32,
    [string[]]$IntegrationConfig = @(),
    [string[]]$HostAsset = @(),
    [string]$License = '',
    [string]$ThirdPartyNotices = '',
    [string]$B390Extract = '',
    [string]$BridgeFullDll = '',
    [string]$BridgeSmallDll = '',
    [string]$OutputName = 'Intel-NR-Suite'
)
$ErrorActionPreference = 'Stop'
$packageRoot = $PSScriptRoot
if ($OutputName -notmatch '^[A-Za-z0-9._-]+$' -or $OutputName -in '.', '..') { throw 'OutputName must be a single directory name.' }
$out = [IO.Path]::GetFullPath((Join-Path $packageRoot "release\$OutputName"))
$releaseRoot = [IO.Path]::GetFullPath((Join-Path $packageRoot 'release')) + [IO.Path]::DirectorySeparatorChar
if (-not $out.StartsWith($releaseRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'Output escaped package/release.' }
if (Test-Path -LiteralPath $out) { throw "Output already exists; use a fresh OutputName: $out" }
$baseline = (Resolve-Path -LiteralPath $Baseline).Path
$source = Join-Path $packageRoot 'source'
$files = [ordered]@{}
function Allow([string]$from, [string]$to) {
    if (-not (Test-Path -LiteralPath $from -PathType Leaf)) { throw "Required owned input missing: $from" }
    if ($files.Contains($to)) { throw "Duplicate release path: $to" }
    $files[$to] = (Resolve-Path -LiteralPath $from).Path
}
foreach ($name in @('Intel-NR-Manager.ps1', 'Intel-NR-Manager.cmd', 'Game-Scanner.ps1', 'Export-AiDiagnostics.ps1', 'TROUBLESHOOTING-AI-GUIDE.md', 'config\game-compat.json', 'Install-IntelNR.ps1', 'Install-IntelNR.cmd', 'Install-Routes.ps1', 'README.txt', 'deps\Import-Dependencies.ps1', 'deps\deps-sources.json', 'deps\README-DEPS.txt', 'config\OptiScaler.ini', 'config\ReShade.ini', 'config\ReShadePreset.ini')) { Allow (Join-Path $source $name) $name }
Allow $HostExe 'host\OptiHost.exe'
Allow $Launcher 'host\OptiHostLauncher.exe'
if ($PresenterExe) { Allow $PresenterExe 'host\intel_nr_presenter.exe' }
Allow $Addon64 'reshade\intel_nr_overlay.addon64'
Allow $Addon32 'reshade\intel_nr_overlay.addon32'
if ($License) { Allow $License 'LICENSE' }
if ($ThirdPartyNotices) { Allow $ThirdPartyNotices 'THIRD-PARTY-NOTICES.txt' }
Allow (Join-Path $baseline 'tools\intel_nr_extract.exe') 'tools\intel_nr_extract.exe'
Allow $(if ($BridgeFullDll) { $BridgeFullDll } else { Join-Path $baseline 'payload\nrvk_bridge.dll' }) 'runtime\nrvk_bridge.dll'
Allow (Join-Path $baseline 'payload\nr_hdr_proxy.hlsl') 'runtime\nr_hdr_proxy.hlsl'
foreach ($p in @('full', 'small')) {
    foreach ($name in @('port_network_manifest.json', 'port_network_runtime.txt', 'engine_matrices.tsv', 'engine_pools.tsv')) {
        Allow (Join-Path $baseline "payload\nr-intel\$p\manifest\$name") "nr-intel\$p\manifest\$name"
    }
    Allow (Join-Path $baseline "payload\nr-intel\$p\bmg.zebin") "nr-intel\$p\bmg.zebin"
}
Allow $(if ($BridgeSmallDll) { $BridgeSmallDll } else { Join-Path $baseline 'payload\nr-intel\small\nrvk_bridge.dll' }) 'nr-intel\small\nrvk_bridge.dll'
if ($B390Extract) {
    $b390 = (Resolve-Path -LiteralPath $B390Extract).Path
    foreach ($p in @('full', 'small')) {
        Allow (Join-Path $b390 "$p\ptl.zebin") "nr-intel\b390\$p\ptl.zebin"
        Allow (Join-Path $b390 "$p\kernels.spv") "nr-intel\b390\$p\kernels.spv"
        Allow (Join-Path $b390 "$p\nrvk_bridge.dll") "nr-intel\b390\$p\nrvk_bridge.dll"
    }
}
foreach ($path in $IntegrationConfig) {
    $leaf = [IO.Path]::GetFileName($path)
    if ($leaf -notin @('ReShade.ini', 'ReShadePreset.ini', 'intel_nr_overlay.ini', 'capture_defaults.ini')) { throw "Integration config is outside the owned allowlist: $leaf" }
    if ($leaf -in @('ReShade.ini', 'ReShadePreset.ini')) { $files["config\$leaf"] = (Resolve-Path -LiteralPath $path).Path }
    else { Allow $path "config\$leaf" }
}
foreach ($path in $HostAsset) {
    if ([IO.Path]::GetFileName($path) -notin @('amd_of_bridge.dll', 'host_present.hlsl')) { throw "Host asset is outside the owned allowlist: $path" }
    Allow $path ("host\" + [IO.Path]::GetFileName($path))
}
# The source of the frozen extractor is the authority for allowed input DLL hashes.
$extractorSource = Get-Content -Raw -LiteralPath (Join-Path $baseline 'SOURCE\extractor-v081\intel_nr_extract.cpp')
$expected = @{ kDll3109 = '2bc19bc09a7b89dd44f73e2ac0108fcc586e2154bdd0830f242f4f040e28789f'; kDll3108A = '8270b350cd82de5ce89806872cdd6b6a9249b80836b91bbeb3573470744cc206'; kDll3108B = 'e16bcf15e16e13f527491cdf7845b2fe6521a738d8f7c9c721866a8496e1fc8e' }
foreach ($key in $expected.Keys) {
    $match = [regex]::Match($extractorSource, ($key + '\s*=\s*"([0-9a-f]{64})"'))
    if (-not $match.Success -or $match.Groups[1].Value -ne $expected[$key]) { throw "Frozen extractor SHA table changed: $key" }
}
$coldSource = Get-Content -Raw -LiteralPath (Join-Path $baseline 'SOURCE\extractor-v081\expected_cold_tables.hpp')
$modelFiles = [ordered]@{}
foreach ($p in @('full', 'small')) {
    $label = (Get-Culture).TextInfo.ToTitleCase($p)
    $table = [regex]::Match($coldSource, ('(?s)kExpected' + $label + '\[(\d+)\]\s*=\s*\{(.*?)\};'))
    $entries = [regex]::Matches($table.Groups[2].Value, '\{"([^"]+)",\s*(\d+)ULL,\s*"([0-9a-f]{64})"\}')
    if (-not $table.Success -or $entries.Count -ne [int]$table.Groups[1].Value) { throw "Cannot read frozen $p cold table." }
    $modelFiles[$p] = @($entries | ForEach-Object { [ordered]@{ name = $_.Groups[1].Value; bytes = [long]$_.Groups[2].Value; sha256 = $_.Groups[3].Value } })
}
# Only the native game route receives the frozen compatibility identity.
# Use Dxgi=auto so OptiScaler GameConfigs.cpp can disable DXGI spoofing on games
# (e.g. Cyberpunk 2077, Where Winds Meet, Capcom titles) where Streamline spoofing
# alone is required and Dxgi=true causes DEP/boot crashes, while generic games
# keep OptiScaler's built-in DxgiSpoofing=true SoftDefault.
$nativeIni = Get-Content -Raw -LiteralPath (Join-Path $baseline 'payload/OptiScaler.ini')
$nativeSpoofing = [regex]::Match($nativeIni, '(?ms)^\[Spoofing\][^\S\r\n]*\r?\n.*?(?=^\[|\z)')
if (!$nativeSpoofing.Success) { throw 'Frozen native OptiScaler [Spoofing] section is missing.' }
$nativeSpoofingText = [regex]::Replace($nativeSpoofing.Value, '(?m)^Dxgi=true(\r?)$', 'Dxgi=auto$1')
foreach ($rel in $files.Keys) {
    if ([IO.Path]::GetExtension($rel) -in '.ps1', '.ini', '.cmd', '.fx') {
        $text = Get-Content -Raw -LiteralPath $files[$rel]
        if ($text -match '(?i)B580|(?:[CDE]:[\\/](?:Users[\\/]|NR-Workspaces|nr-work|nr-vulkan))|SpoofedDeviceId|SpoofedGPUName') { throw "Runtime script/config contains a fixed device or developer path: $rel" }
    }
}
New-Item -ItemType Directory -Force -Path $out | Out-Null
$receipt = @()
foreach ($rel in $files.Keys) {
    $dest = Join-Path $out $rel
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dest) | Out-Null
    Copy-Item -LiteralPath $files[$rel] -Destination $dest
    $receipt += [ordered]@{ path = $rel.Replace('\', '/'); bytes = (Get-Item -LiteralPath $dest).Length; sha256 = (Get-FileHash -LiteralPath $dest -Algorithm SHA256).Hash }
}
foreach ($p in @('full', 'small')) { New-Item -ItemType Directory -Force -Path (Join-Path $out "nr-intel\$p\assets\cold") | Out-Null }
$modelJson = Join-Path $out 'deps\model-files.json'
$modelFiles | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath $modelJson -Encoding UTF8
$receipt += [ordered]@{ path = 'deps/model-files.json'; bytes = (Get-Item -LiteralPath $modelJson).Length; sha256 = (Get-FileHash -LiteralPath $modelJson -Algorithm SHA256).Hash }
$nativeSpoofingPath = Join-Path $out 'config/OptiScaler-Native-Spoofing.ini'
[IO.File]::WriteAllText($nativeSpoofingPath, $nativeSpoofingText)
$receipt += [ordered]@{ path = 'config/OptiScaler-Native-Spoofing.ini'; bytes = (Get-Item -LiteralPath $nativeSpoofingPath).Length; sha256 = (Get-FileHash -LiteralPath $nativeSpoofingPath -Algorithm SHA256).Hash }
$receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $out 'PACKAGE-MANIFEST.json') -Encoding UTF8
# ZipArchive includes directory entries; empty cold directories survive unpacking.
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$zip = "$out.zip"
$archive = [IO.Compression.ZipFile]::Open($zip, [IO.Compression.ZipArchiveMode]::Create)
try {
    foreach ($d in Get-ChildItem -LiteralPath $out -Directory -Recurse) {
        $entry = $d.FullName.Substring($out.Length + 1).Replace('\', '/') + '/'
        $null = $archive.CreateEntry($entry)
    }
    foreach ($f in Get-ChildItem -LiteralPath $out -File -Recurse) {
        $entry = $f.FullName.Substring($out.Length + 1).Replace('\', '/')
        $null = [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $f.FullName, $entry, [IO.Compression.CompressionLevel]::Optimal)
    }
} finally { $archive.Dispose() }
Write-Host "Clean staging: $out"
Write-Host "ZIP: $zip"
