[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$ReleaseRoot,
    [Parameter(Mandatory)][string]$BaselineRoot,
    [Parameter(Mandatory)][string]$Dumpbin,
    [string]$Archive,
    [string[]]$SourceRoots = @(),
    [string]$B390Extract = ''
)

$ErrorActionPreference = 'Stop'
$release = (Resolve-Path -LiteralPath $ReleaseRoot).Path
$baseline = (Resolve-Path -LiteralPath $BaselineRoot).Path
$files = @(Get-ChildItem -LiteralPath $release -Force -Recurse -File)
$allowedPortableFiles = @(
    'OptiHost.exe', 'OptiHostLauncher.exe', 'intel_nr_presenter.exe',
    'intel_nr_overlay.addon64', 'intel_nr_overlay.addon32',
    'nrvk_bridge.dll', 'intel_nr_extract.exe', 'bmg.zebin', 'ptl.zebin'
)
$rejectExtensions = @(
    '.asi', '.bin', '.blob', '.dat', '.fx', '.lib', '.onnx', '.pak', '.pdb',
    '.pt', '.pth', '.safetensors', '.spv', '.zip'
)
$unknownFiles = @($files | Where-Object {
    $relCheck = $_.FullName.Substring($release.Length + 1).Replace('\', '/')
    $isAllowedB390Spv = ($relCheck -in @('nr-intel/b390/full/kernels.spv', 'nr-intel/b390/small/kernels.spv'))
    ((-not $isAllowedB390Spv) -and ($_.Extension -in $rejectExtensions)) -or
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
Assert-Copy (Join-Path $baseline 'payload/nrvk_bridge.dll') (Join-Path $release 'runtime/nrvk_bridge.dll')
Assert-Copy (Join-Path $baseline 'payload/nr-intel/small/nrvk_bridge.dll') (Join-Path $release 'nr-intel/small/nrvk_bridge.dll')
$frozen = @{
    'runtime/nrvk_bridge.dll' = '0C44E3919D96DE658B010F54CFC5DDF6E0397BC5389FFAF652BEB3861EE8701F'
    'nr-intel/full/bmg.zebin' = 'DD42D4EFDF95D18148EC9CD2B312EFDE50C17D155A56AEC9E8CFD8885DB15B0A'
    'nr-intel/small/bmg.zebin' = 'A419135D37848F8E12A0172704483FBF90C782E4D7B9C4010FDB4ECE3B4AEAF8'
    'nr-intel/small/nrvk_bridge.dll' = '478625BFF72D658AE55F159A46541756E7DC183FA2C59BD5DE2D76077FCB028B'
}
$b390 = @{
    'nr-intel/b390/full/ptl.zebin' = '36AD58BCDE711BD7E5DD0B8DCC77CD3568DD1067EABBE6D1A7D52DD47CCE6B51'
    'nr-intel/b390/full/kernels.spv' = '66F7D7E7326BEC0B4AA291BFF75A6B2862A6747A9CAEDF6F9B844E4EDF24114C'
    'nr-intel/b390/full/nrvk_bridge.dll' = 'B602D5709B55A20507040E3E77D33501A486FC04A812103647D52C2E04C08C3F'
    'nr-intel/b390/small/ptl.zebin' = '263895E111183377994F7E283E3EB0AE0B849C95CB96BE79C0C3C0E0064FE2EB'
    'nr-intel/b390/small/kernels.spv' = 'FB75006151DCC5324E6D649A897238EDFB007D4ADAA404A5D45A418A6B8F0DE9'
    'nr-intel/b390/small/nrvk_bridge.dll' = '1C09FFBE26517F99EA6754332020C3E1DB6D06FCABBEC430D181D89393BEF8B8'
}
$diskFiles = @($files | ForEach-Object { $_.FullName.Substring($release.Length + 1).Replace('\', '/') })
$actual = @($diskFiles | Where-Object { $_ -match '(?:^nr-intel/b390/|(?:^|/)(?:nrvk_bridge\.dll|(?:bmg|ptl)\.zebin|kernels\.spv)$)' })
$hasB390 = [bool]($B390Extract -or ($diskFiles -match '^nr-intel/b390/|(?:^|/)ptl\.zebin$'))
$expectedAssets = $frozen.Clone()
if ($hasB390) {
    foreach ($rel in $b390.Keys) {
        $expectedAssets[$rel] = $b390[$rel]
        if ($B390Extract) {
            Assert-Copy (Join-Path $B390Extract ($rel -replace '^nr-intel/b390/', '')) (Join-Path $release $rel)
        }
    }
}
if (Compare-Object @($expectedAssets.Keys) $actual) { throw 'Unexpected bridge or kernel release layout.' }
foreach ($rel in $expectedAssets.Keys) {
    if ((Get-FileHash -LiteralPath (Join-Path $release $rel) -Algorithm SHA256).Hash -ne $expectedAssets[$rel]) {
        throw "Unexpected backend SHA256: $rel"
    }
}

$packageManifest = 'PACKAGE-MANIFEST.json'
$receipt = @()
foreach ($row in (Get-Content -LiteralPath (Join-Path $release $packageManifest) -Raw | ConvertFrom-Json)) { $receipt += $row }
$listed = @($receipt | ForEach-Object { $_.path })
if (($hasB390 -and $listed.Count -ne 46) -or
    (Compare-Object @($diskFiles | Where-Object { $_ -ne $packageManifest }) $listed)) {
    throw 'Package manifest does not account for all expected release files.'
}
$hashes = @{}
foreach ($record in $receipt) {
    $item = Get-Item -LiteralPath (Join-Path $release $record.path)
    $hash = (Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash
    if ($item.Length -ne $record.bytes -or $hash -ne $record.sha256) { throw "Package manifest mismatch: $($record.path)" }
    $hashes[$record.path] = $hash
}
$hashes[$packageManifest] = (Get-FileHash -LiteralPath (Join-Path $release $packageManifest) -Algorithm SHA256).Hash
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
$expectedNativeSpoofing = if ($baselineSpoofing.Success) { [regex]::Replace($baselineSpoofing.Value, '(?m)^Dxgi=true(\r?)$', 'Dxgi=auto$1') } else { '' }
if (!$baselineSpoofing.Success -or $nativeConfig -cne $expectedNativeSpoofing) {
    throw 'Native compatibility settings do not match the expected [Spoofing] section (Dxgi=auto + frozen identity).'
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
    'intel_nr_presenter.exe' = '8664'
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
foreach ($name in 'OptiHost.exe', 'OptiHostLauncher.exe', 'intel_nr_presenter.exe') {
    $file = Find-ReleaseFile $name
    $dependents = & $Dumpbin /nologo /dependents $file.FullName
    if ($LASTEXITCODE -ne 0) { throw "dumpbin /dependents failed for $name." }
    if ($dependents -match '(?i)^\s*dxgi\.dll\s*$') {
        throw "$name implicitly imports DXGI. Check host proxy and system DLL load order."
    }
    $dependents | Write-Output
}

foreach ($file in $files | Where-Object Extension -EQ '.ps1') {
    $bytes = [IO.File]::ReadAllBytes($file.FullName)
    if ($bytes.Length -lt 3 -or $bytes[0] -ne 239 -or $bytes[1] -ne 187 -or $bytes[2] -ne 191) {
        throw "PowerShell UTF-8 BOM missing: $($file.Name)"
    }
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
        $zipFiles = @($zip.Entries | Where-Object { $_.Name })
        $zipPaths = @($zipFiles | ForEach-Object { $_.FullName.Replace('\', '/') -replace '^Intel-NR-Suite/', '' })
        if (Compare-Object $diskFiles $zipPaths) { throw 'Archive and release directory file lists differ.' }
        foreach ($entry in $zipFiles) {
            $rel = $entry.FullName.Replace('\', '/') -replace '^Intel-NR-Suite/', ''
            $stream = $entry.Open()
            try {
                if ((Get-FileHash -InputStream $stream -Algorithm SHA256).Hash -ne $hashes[$rel]) {
                    throw "Archive SHA256 mismatch: $rel"
                }
            } finally { $stream.Dispose() }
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
    PackageManifestEntries = $receipt.Count
    B390IsolatedAssets = if ($hasB390) { 'SHA256 match (6 files)' } else { 'absent' }
    ReleasePowerShellAstErrors = 0
    ForbiddenSourceMatches = $sourceMatchCount
    SourceRootsChecked = $SourceRoots.Count
    BinaryArchitecture = 'x64 host and launcher, x64 and x86 addons'
    ArchiveChecked = [bool]$Archive
}