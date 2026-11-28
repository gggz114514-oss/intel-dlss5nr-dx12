[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ReleaseRoot,
    [Parameter(Mandatory)][string]$BaselineRoot,
    [Parameter(Mandatory)][string]$Dumpbin,
    [string]$Archive,
    [string[]]$SourceRoots = @()
)

$ErrorActionPreference = 'Stop'
$release = (Resolve-Path -LiteralPath $ReleaseRoot).Path
$baseline = (Resolve-Path -LiteralPath $BaselineRoot).Path
$files = @(Get-ChildItem -LiteralPath $release -Force -Recurse -File)
$allowedPortableFiles = @(
    'OptiHost.exe', 'OptiHostLauncher.exe',
    'intel_nr_overlay.addon64', 'intel_nr_overlay.addon32',
    'nrvk_bridge.dll', 'intel_nr_extract.exe', 'bmg.zebin'
)
$rejectExtensions = @(
    '.asi', '.bin', '.blob', '.dat', '.fx', '.lib', '.onnx', '.pak', '.pdb',
    '.pt', '.pth', '.safetensors', '.spv', '.zip'
)
$unknownFiles = @($files | Where-Object {
    $_.Extension -in $rejectExtensions -or
    ($_.Extension -in @('.dll', '.exe', '.addon64', '.addon32', '.zebin') -and
        $_.Name -notin $allowedPortableFiles)
})
if ($unknownFiles.Count -gt 0) {
    throw ("Unexpected payload: " + ($unknownFiles.FullName -join ', '))
}

function Find-ReleaseFile([string]$Name) {
    $matching = @($files | Where-Object Name -EQ $Name)
    if ($matching.Count -ne 1) { throw "Expected exactly one $Name in release." }
    return $matching[0]
}

function Assert-Copy([string]$Source, [string]$Destination) {
    $original = (Get-FileHash -LiteralPath $Source -Algorithm SHA256).Hash
    $copy = (Get-FileHash -LiteralPath $Destination -Algorithm SHA256).Hash
    if ($original -ne $copy) { throw "Frozen input changed while packaging: $Destination" }
}

foreach ($profile in 'full', 'small') {
    $profileDir = Join-Path $release "nr-intel/$profile"
    $baselineProfile = Join-Path $baseline "payload/nr-intel/$profile"
    $coldDir = Join-Path $profileDir 'assets/cold'
    if (!(Test-Path -LiteralPath $coldDir -PathType Container) -or
        @(Get-ChildItem -LiteralPath $coldDir -Recurse -Force).Count -gt 0) {
        throw "Expected an empty cold weight directory for $profile."
    }
    Assert-Copy (Join-Path $baselineProfile 'bmg.zebin') (Join-Path $profileDir 'bmg.zebin')
    $manifest = Join-Path $baselineProfile 'manifest'
    foreach ($asset in Get-ChildItem -LiteralPath $manifest -File) {
        Assert-Copy $asset.FullName (Join-Path $profileDir "manifest/$($asset.Name)")
    }
}
$smallBridge = Join-Path $release 'nr-intel/small/nrvk_bridge.dll'
Assert-Copy (Join-Path $baseline 'payload/nr-intel/small/nrvk_bridge.dll') $smallBridge
$fullHash = (Get-FileHash -LiteralPath (Join-Path $baseline 'payload/nrvk_bridge.dll')).Hash
$bridgeMatches = @($files | Where-Object {
    $_.Name -ieq 'nrvk_bridge.dll' -and (Get-FileHash -LiteralPath $_.FullName).Hash -eq $fullHash
})
$allBridges = @($files | Where-Object Name -IEQ 'nrvk_bridge.dll')
$allKernelModules = @($files | Where-Object Name -IEQ 'bmg.zebin')
if ($allBridges.Count -ne 2 -or $bridgeMatches.Count -ne 1 -or $allKernelModules.Count -ne 2) {
    throw 'Release must contain exactly two frozen profile modules and the Full/Small bridge pair.'
}
Assert-Copy (Join-Path $baseline 'payload/nr_hdr_proxy.hlsl') (Find-ReleaseFile 'nr_hdr_proxy.hlsl').FullName
Assert-Copy (Join-Path $baseline 'tools/intel_nr_extract.exe') (Find-ReleaseFile 'intel_nr_extract.exe').FullName

$forbiddenSource = '(?i)\bB580\b|\b0xE20B\b|\b[A-Z]:[/\\]+|Lite V4|\bfsr_flow_shader\.h\b|\bRecordFsrTemporal\b'
foreach ($file in $files | Where-Object Extension -In @('.ps1', '.cmd', '.ini', '.hlsl')) {
    $contents = Get-Content -LiteralPath $file.FullName -Raw
    if ($contents -match $forbiddenSource) {
        throw "Fixed adapter, developer path, or legacy flow in $($file.FullName)."
    }
}
$spoofingPattern = '(?ms)^\[Spoofing\][^\S\r\n]*\r?\n.*?(?=^\[|\z)'
$baselineIni = Get-Content -Raw -LiteralPath (Join-Path $baseline 'payload/OptiScaler.ini')
$nativeConfig = Get-Content -Raw -LiteralPath (Join-Path $release 'config/OptiScaler-Native-Spoofing.ini')
$baselineSpoofing = [regex]::Match($baselineIni, $spoofingPattern)
if (!$baselineSpoofing.Success -or $nativeConfig -cne $baselineSpoofing.Value) {
    throw 'Native compatibility settings do not match the frozen [Spoofing] section.'
}
$commonConfig = Get-Content -Raw -LiteralPath (Join-Path $release 'config/OptiScaler.ini')
if ($commonConfig -match '(?im)^\[Spoofing\]|^Spoofed(DeviceId|GPUName)=') {
    throw 'The shared OptiScaler template contains native-only compatibility settings.'
}
$sourceMatchCount = 0
if ($SourceRoots.Count) {
    $hits = & rg --no-heading -n -g '*.cpp' -g '*.h' -g '*.hlsl' -g '*.ini' -- $forbiddenSource @SourceRoots
    if ($LASTEXITCODE -ne 0 -and $LASTEXITCODE -ne 1) { throw 'Runtime source scan failed.' }
    $sourceMatchCount = @($hits | Where-Object { $_ }).Count
    if ($sourceMatchCount) { throw ($hits -join [Environment]::NewLine) }
}

$expectedMachine = [ordered]@{
    'OptiHost.exe' = '8664'
    'OptiHostLauncher.exe' = '8664'
    'intel_nr_overlay.addon64' = '8664'
    'intel_nr_overlay.addon32' = '14C'
}
foreach ($name in $expectedMachine.Keys) {
    $file = Find-ReleaseFile $name
    $headers = & $Dumpbin /nologo /headers $file.FullName
    if ($LASTEXITCODE -ne 0 -or ($headers -join [Environment]::NewLine) -notmatch
        "(?im)^\s+$($expectedMachine[$name]) machine \(") {
        throw "Unexpected PE machine for $name."
    }
}
foreach ($name in 'OptiHost.exe', 'OptiHostLauncher.exe') {
    $file = Find-ReleaseFile $name
    $dependents = & $Dumpbin /nologo /dependents $file.FullName
    if ($LASTEXITCODE -ne 0) { throw "dumpbin /dependents failed for $name." }
    if ($dependents -match '(?i)^\s*dxgi\.dll\s*$') {
        throw "$name implicitly imports DXGI. Check host proxy and system DLL load order."
    }
    $dependents | Write-Output
}

foreach ($file in $files | Where-Object Extension -EQ '.ps1') {
    $tokens = $null
    $errors = $null
    $null = [System.Management.Automation.Language.Parser]::ParseFile($file.FullName, [ref]$tokens, [ref]$errors)
    if ($errors.Count -gt 0) { throw ($errors -join [Environment]::NewLine) }
}
$null = Get-Content -LiteralPath (Join-Path $release 'deps/deps-sources.json') -Raw | ConvertFrom-Json

if ($Archive) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Archive).Path)
    try {
        $entries = @($zip.Entries | ForEach-Object { $_.FullName.Replace('\', '/') })
        foreach ($profile in 'full', 'small') {
            if (!($entries -match "(^|/)nr-intel/$profile/assets/cold/$")) {
                throw "Archive omits the empty $profile weight directory."
            }
        }
        $zipFiles = @($entries | Where-Object { !$_.EndsWith('/') } |
            ForEach-Object { $_ -replace '^Intel-NR-Suite/', '' })
        $diskFiles = @($files | ForEach-Object { $_.FullName.Substring($release.Length + 1).Replace('\', '/') })
        if ($null -ne (Compare-Object $diskFiles $zipFiles)) {
            throw 'Archive and release directory file lists differ.'
        }
    } finally {
        $zip.Dispose()
    }
}

[pscustomobject]@{
    ReleaseFiles = $files.Count
    UnknownPayloadFiles = $unknownFiles.Count
    EmptyWeightProfiles = 'full,small'
    FrozenRuntimeAssets = 'SHA256 match'
    ReleasePowerShellAstErrors = 0
    ForbiddenSourceMatches = $sourceMatchCount
    SourceRootsChecked = $SourceRoots.Count
    BinaryArchitecture = 'x64 host and launcher, x64 and x86 addons'
    ArchiveChecked = [bool]$Archive
}