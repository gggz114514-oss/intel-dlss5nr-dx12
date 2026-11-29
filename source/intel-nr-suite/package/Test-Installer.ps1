param(
    [Parameter(Mandatory)][string]$Baseline,
    [Parameter(Mandatory)][string]$HostExe,
    [Parameter(Mandatory)][string]$Launcher,
    [Parameter(Mandatory)][string]$Addon64,
    [Parameter(Mandatory)][string]$Addon32,
    [Parameter(Mandatory)][string]$Model3108,
    [Parameter(Mandatory)][string]$Model3109,
    [string]$B390Extract = ''
)
$ErrorActionPreference = 'Stop'
$run = Join-Path $PSScriptRoot ('test-work\t' + [guid]::NewGuid().ToString('N').Substring(0, 6))
New-Item -ItemType Directory -Force -Path $run | Out-Null
$savedTemp = $env:TEMP
$savedTmp = $env:TMP
$env:TEMP = Join-Path $PSScriptRoot 't'
$env:TMP = $env:TEMP
New-Item -ItemType Directory -Force -Path $env:TEMP | Out-Null
$checks = @()
function Check([bool]$condition, [string]$name) {
    if (-not $condition) { throw "FAIL: $name" }
    $script:checks += $name
    Write-Host "PASS: $name"
}
function File-Snapshot([string]$root) {
    $items = @(Get-ChildItem -LiteralPath $root -File -Recurse | Sort-Object FullName | ForEach-Object { $_.FullName.Substring($root.Length + 1) + ':' + (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash })
    $dirs = @(Get-ChildItem -LiteralPath $root -Directory -Recurse | Sort-Object FullName | ForEach-Object { 'DIR:' + $_.FullName.Substring($root.Length + 1) })
    return (($items + $dirs) -join "`n")
}
function New-Pe([string]$path, [int]$bits) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    $bytes = New-Object byte[] 256
    $bytes[0] = 0x4d; $bytes[1] = 0x5a; $bytes[0x3c] = 0x80; $bytes[0x80] = 0x50; $bytes[0x81] = 0x45
    $machine = if ($bits -eq 64) { [uint16]0x8664 } else { [uint16]0x14c }
    [BitConverter]::GetBytes($machine).CopyTo($bytes, 0x84)
    [IO.File]::WriteAllBytes($path, $bytes)
}
function Target([string]$name, [int]$bits = 64) {
    $root = Join-Path $run $name
    New-Pe (Join-Path $root 'TestTarget.exe') $bits
    [IO.File]::WriteAllText((Join-Path $root 'dxgi.dll'), 'original proxy')
    [IO.File]::WriteAllText((Join-Path $root 'OptiScaler.log'), 'original log')
    [IO.File]::WriteAllText((Join-Path $root 'other.addon64'), 'original addon')
    return $root
}
function Run-Install([string]$pkg, [string]$targetDir, [string]$route, [string[]]$extra = @(), [bool]$expectSuccess = $true) {
    $log = Join-Path $run ('call-' + [guid]::NewGuid().ToString('N') + '.log')
    if ('-NrBackend' -notin $extra) { $extra += @('-NrBackend', 'default') }
    $prevEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $output = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File (Join-Path $pkg 'Install-IntelNR.ps1') -Target $targetDir -Route $route -NonInteractive @extra 2>&1 | Out-String
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prevEap
    }
    [IO.File]::WriteAllText($log, $output)
    if ($expectSuccess -and $code -ne 0) { throw "Install exited $code; see $log`n$output" }
    if (-not $expectSuccess -and $code -eq 0) { throw "Expected installation failure; see $log" }
    return $output
}
try {
    foreach ($f in Get-ChildItem -LiteralPath $PSScriptRoot -Filter '*.ps1' -File -Recurse | Where-Object { $_.FullName -notlike '*\test-work\*' -and $_.FullName -notlike '*\release\*' }) {
        $tokens = $null; $errors = $null
        $null = [Management.Automation.Language.Parser]::ParseFile($f.FullName, [ref]$tokens, [ref]$errors)
        Check ($errors.Count -eq 0) ('AST ' + $f.Name)
    }
    $name = 'InstallerChecks-' + (Get-Date -Format 'yyyyMMdd-HHmmss')
    $buildArgs = @{ Baseline = $Baseline; HostExe = $HostExe; Launcher = $Launcher; Addon64 = $Addon64; Addon32 = $Addon32; OutputName = $name }
    if ($B390Extract) { $buildArgs.B390Extract = $B390Extract }
    & (Join-Path $PSScriptRoot 'Build-IntelNRSuite.ps1') @buildArgs
    $built = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "release\$name"))
    $pkg = [IO.Path]::GetFullPath((Join-Path $run 'package'))
    Check ($built.StartsWith([IO.Path]::GetFullPath((Join-Path $PSScriptRoot 'release')) + '\') -and $pkg.StartsWith($run + '\')) 'verified test-only move boundaries'
    Move-Item -LiteralPath $built -Destination $pkg
    Move-Item -LiteralPath ($built + '.zip') -Destination (Join-Path $run 'clean-seed.zip')
    Check (@(Get-ChildItem -LiteralPath (Join-Path $pkg 'nr-intel') -Filter '*.bin' -File -Recurse).Count -eq 0) 'clean seed has no cold weights'
    Check (-not (Test-Path -LiteralPath (Join-Path $pkg 'deps\optiscaler-official'))) 'clean seed has no imported external binary'
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip = [IO.Compression.ZipFile]::OpenRead((Join-Path $run 'clean-seed.zip'))
    try { Check (($zip.Entries.FullName -contains 'nr-intel/full/assets/cold/') -and ($zip.Entries.FullName -contains 'nr-intel/small/assets/cold/')) 'ZIP preserves both empty cold directories' } finally { $zip.Dispose() }
    $fixtures = Join-Path $run 'fixtures'
    New-Pe (Join-Path $fixtures 'OptiScaler.dll') 64
    New-Pe (Join-Path $fixtures 'ReShade64.dll') 64
    New-Pe (Join-Path $fixtures 'ReShade32.dll') 32
    New-Pe (Join-Path $fixtures 'd3d9.dll') 32
    New-Pe (Join-Path $fixtures 'dxgi.dll') 32
    New-Pe (Join-Path $fixtures 'vulkan-1.dll') 32
    $imports = Join-Path $run 'imports.json'
    @{ 'optiscaler-official' = (Join-Path $fixtures 'OptiScaler.dll'); 'optiscaler-custom' = (Join-Path $fixtures 'OptiScaler.dll'); 'reshade' = (Join-Path $fixtures 'ReShade64.dll'); 'dxvk' = (Join-Path $fixtures 'd3d9.dll'); 'vulkan-loader' = (Join-Path $fixtures 'vulkan-1.dll') } | ConvertTo-Json | Set-Content -LiteralPath $imports -Encoding UTF8
    $a = Target 'target-a'
    $before = File-Snapshot $a
    $out = Run-Install $pkg $a 'optiscaler' @('-ImportsJson', $imports, '-Skip', 'nr-weights,fsr4-xmx,xefg')
    Check ($out -match 'Imported and cached optiscaler-official') 'direct DLL import caches current route dependency'
    Check ($out -notmatch 'DXVK DX9|portable OBS|ReShade 6') 'native route does not request other route dependencies'
    $nativeIni = Get-Content -Raw -LiteralPath (Join-Path $a 'OptiScaler.ini')
    $frozenIni = Get-Content -Raw -LiteralPath (Join-Path $Baseline 'payload/OptiScaler.ini')
    $spoofingPattern = '(?ms)^\[Spoofing\][^\S\r\n]*\r?\n.*?(?=^\[|\z)'
    $expectedSpoofing = [regex]::Match($frozenIni, $spoofingPattern)
    $installedSpoofing = [regex]::Match($nativeIni, $spoofingPattern)
    Check ($nativeIni -match '(?m)^FGInput=dlssg\r?$' -and $expectedSpoofing.Success -and
        $installedSpoofing.Value -ceq $expectedSpoofing.Value) 'native route keeps dlssg and the exact frozen compatibility section'
    $null = Run-Install $pkg $a 'remove'
    Check ((File-Snapshot $a) -ceq $before) 'native install/remove restores file bytes and directories'
    $b = Target 'target-b'
    $beforeB = File-Snapshot $b
    $out = Run-Install $pkg $b 'optiscaler' @('-Skip', 'nr-weights,fsr4-xmx,xefg')
    Check ($out -match 'Cache hit: optiscaler-official' -and $out -notmatch 'Missing optional component: Official OptiScaler') 'second target reuses cache without selection'
    $null = Run-Install $pkg $b 'remove'
    Check ((File-Snapshot $b) -ceq $beforeB) 'second target restored'

    # Upgrade the old two-file XeSS cache using the tested x64 runtime in a nested 7z.
    $xessNames = @('libxess.dll', 'igxess.dll', 'XeFX.dll', 'XeFX_Loader.dll')
    $xessCache = Join-Path $pkg 'deps/xess/x64'
    $xessFixture = Join-Path $fixtures 'xess/x64'
    New-Item -ItemType Directory -Force -Path $xessCache, $xessFixture | Out-Null
    foreach ($file in $xessNames) {
        Copy-Item -LiteralPath (Join-Path $Baseline "payload/$file") -Destination $xessFixture
    }
    foreach ($file in $xessNames[0..1]) { Copy-Item -LiteralPath (Join-Path $xessFixture $file) -Destination $xessCache }
    $out = Run-Install $pkg $a 'optiscaler' @('-Skip', 'nr-weights,fsr4-xmx,xefg')
    $state = Get-Content -Raw -LiteralPath (Join-Path $a 'intel-nr-install.json') | ConvertFrom-Json
    Check (!$state.xess -and $out -notmatch 'Cache hit: xess') 'old two-file XeSS cache requires reimport'
    $null = Run-Install $pkg $a 'remove'

    $tar = Join-Path $env:SystemRoot 'System32/tar.exe'
    $xessArchive = Join-Path $run 'XeSS runtime.7z'
    & $tar --format=7zip -cf $xessArchive -C (Split-Path -Parent $xessFixture) x64
    if ($LASTEXITCODE) { throw 'Cannot create XeSS 7z test fixture.' }
    $xessImports = Join-Path $run 'xess-imports.json'
    @{ xess = $xessArchive } | ConvertTo-Json | Set-Content -LiteralPath $xessImports -Encoding UTF8
    $out = Run-Install $pkg $a 'optiscaler' @('-ImportsJson', $xessImports, '-Skip', 'nr-weights,fsr4-xmx,xefg')
    $xessReceipt = Get-Content -Raw -LiteralPath (Join-Path $xessCache 'IMPORT.json') | ConvertFrom-Json
    $xessHashes = @(foreach ($file in $xessNames) {
        $hash = (Get-FileHash -LiteralPath (Join-Path $xessFixture $file)).Hash
        (Get-FileHash -LiteralPath (Join-Path $xessCache $file)).Hash -eq $hash -and
            (Get-FileHash -LiteralPath (Join-Path $a $file)).Hash -eq $hash -and
            ($xessReceipt.files | Where-Object name -eq $file).sha256 -eq $hash
    })
    Check ($out -match 'Imported and cached xess' -and $xessHashes -notcontains $false) '7z installs and caches all four XeSS files with SHA256'
    $null = Run-Install $pkg $a 'remove'
    $out = Run-Install $pkg $b 'optiscaler' @('-Skip', 'nr-weights,fsr4-xmx,xefg')
    $reused = @(foreach ($file in $xessNames) { Test-Path -LiteralPath (Join-Path $b $file) -PathType Leaf })
    Check ($out -match 'Cache hit: xess' -and $reused -notcontains $false) 'second target reuses complete XeSS cache'
    $null = Run-Install $pkg $b 'remove'
    Check ((File-Snapshot $a) -ceq $before -and (File-Snapshot $b) -ceq $beforeB) 'XeSS install/remove restores both targets'

    $brokenArchive = Join-Path $run 'corrupt.7z'
    [IO.File]::WriteAllText($brokenArchive, 'fixture: malformed archive')
    @{ xess = $brokenArchive } | ConvertTo-Json | Set-Content -LiteralPath $xessImports -Encoding UTF8
    $out = Run-Install $pkg $a 'optiscaler' @('-ImportsJson', $xessImports, '-Skip', 'nr-weights,fsr4-xmx,xefg')
    $state = Get-Content -Raw -LiteralPath (Join-Path $a 'intel-nr-install.json') | ConvertFrom-Json
    Check (!$state.xess -and $out -match 'Extract the archive locally, then import the matching \.dll') 'failed archive directs user to an extracted DLL without blocking install'
    $null = Run-Install $pkg $a 'remove'

    # Actual CPU extractor; the OptiScaler fixture is inspected only, never run.
    $out = Run-Install $pkg $a 'optiscaler' @('-OptiScalerVariant', 'custom', '-ImportsJson', $imports, '-Dll', $Model3108, '-Skip', 'fsr4-xmx,xefg')
    $state = Get-Content -Raw -LiteralPath (Join-Path $a 'intel-nr-install.json') | ConvertFrom-Json
    Check ($state.nr_full -and -not $state.nr_small -and $out -match '--profile full') 'actual 310.8 extraction enables only Full'
    $fullReceipt = Get-Content -Raw -LiteralPath (Join-Path $pkg 'nr-intel\IMPORT.json') | ConvertFrom-Json
    Check ($fullReceipt.profile -eq 'full' -and $fullReceipt.version -eq '310.8.0.0') '310.8 cache receipt binds Full-only version'
    Check ((Test-Path -LiteralPath (Join-Path $a 'nr-intel\full\manifest\engine_pools.tsv')) -and -not (Test-Path -LiteralPath (Join-Path $a 'nr-intel\full\full'))) 'model tree has correct non-nested layout'
    $null = Run-Install $pkg $a 'remove'
    Check ((File-Snapshot $a) -ceq $before) 'Full model installation restores original bytes'
    $out = Run-Install $pkg $b 'optiscaler' @('-OptiScalerVariant', 'custom', '-Skip', 'fsr4-xmx,xefg')
    Check ($out -match 'Cache hit: nr-weights' -and $out -notmatch 'Offline weight extraction') 'Full-only cache reuses without prompting for Small'
    $null = Run-Install $pkg $b 'remove'

    $modelZip = Join-Path $run 'model3109.zip'
    Compress-Archive -LiteralPath $Model3109 -DestinationPath $modelZip
    $out = Run-Install $pkg $a 'optiscaler' @('-OptiScalerVariant', 'custom', '-Dll', $modelZip, '-Skip', 'fsr4-xmx,xefg')
    $state = Get-Content -Raw -LiteralPath (Join-Path $a 'intel-nr-install.json') | ConvertFrom-Json
    Check ($state.nr_full -and $state.nr_small -and $out -match '--profile both') 'explicit 310.9 ZIP upgrades Full cache to both profiles'
    Check ((Get-FileHash -LiteralPath (Join-Path $a 'nr-intel\small\nrvk_bridge.dll')).Hash -eq (Get-FileHash -LiteralPath (Join-Path $Baseline 'payload\nr-intel\small\nrvk_bridge.dll')).Hash) 'distinct Small bridge retained'
    $provenance = Get-Content -Raw -LiteralPath (Join-Path $pkg 'nr-intel\IMPORT.json') | ConvertFrom-Json
    Check ($provenance.profile -eq 'both' -and $provenance.version -eq '310.9.16.0') '310.9 cache receipt binds both-profile version'
    Check ($provenance.source_archive_sha256 -eq (Get-FileHash -LiteralPath $modelZip).Hash) 'NR ZIP provenance SHA256 recorded'
    $null = Run-Install $pkg $a 'remove'
    Check ((File-Snapshot $a) -ceq $before) 'both-profile installation restores original bytes'

    $c = Target 'target-c-x86' 32
    $beforeC = File-Snapshot $c
    $dxvkDir = Join-Path $fixtures 'dxvk/x32'
    New-Item -ItemType Directory -Path $dxvkDir -Force | Out-Null
    Copy-Item -LiteralPath (Join-Path $fixtures 'd3d9.dll'), (Join-Path $fixtures 'dxgi.dll') -Destination $dxvkDir
    $dxvkArchive = Join-Path $run 'dxvk.tar.gz'
    & $tar -czf $dxvkArchive -C (Split-Path -Parent $dxvkDir) x32
    if ($LASTEXITCODE) { throw 'Cannot create DXVK tar.gz test fixture.' }
    $imports32 = Join-Path $run 'imports32.json'
    @{ 'reshade' = (Join-Path $fixtures 'ReShade32.dll'); 'dxvk' = $dxvkArchive; 'vulkan-loader' = (Join-Path $fixtures 'vulkan-1.dll') } | ConvertTo-Json | Set-Content -LiteralPath $imports32 -Encoding UTF8
    $out = Run-Install $pkg $c 'dx9' @('-ImportsJson', $imports32, '-Skip', 'nr-weights,fsr4-xmx,xefg,rest,shader-toggler,vk-registry')
    Check ($out -match 'Imported and cached dxvk' -and ((Get-FileHash -LiteralPath (Join-Path $c 'd3d9.dll')).Hash -eq
        (Get-FileHash -LiteralPath (Join-Path $dxvkDir 'd3d9.dll')).Hash)) 'tar.gz imports nested x86 DXVK from system tar'
    Check ((Test-Path -LiteralPath (Join-Path $c 'intel_nr_overlay.addon32')) -and (Test-Path -LiteralPath (Join-Path $c 'Intel-NR-Suite\OptiHost.exe')) -and (Test-Path -LiteralPath (Join-Path $c 'Start-With-ReShade.cmd'))) 'x86 DX9 deploys DXVK/layer/addon32 and x64 host'
    $null = Run-Install $pkg $c 'remove'
    Check ((File-Snapshot $c) -ceq $beforeC) 'DX9 conflicting addon/proxy restored byte-exactly'

    # Use the real installer's interactive branch with a scripted Read-Host answer.
    $interactiveHarness = Join-Path $run 'variant-prompt.ps1'
    @'
param($Installer, $Target, $Route, $Imports, $Choice)
function Read-Host($Prompt) {
    if (!$Prompt.EndsWith('[1]')) { throw "Unexpected prompt: $Prompt" }
    if ($Choice -eq 'enter') { return '' }
    return $Choice
}
& $Installer -Target $Target -Route $Route -Capture wgc -ImportsJson $Imports -Skip 'xess,xefg,fsr4-xmx,portable-obs'
exit $LASTEXITCODE
'@ | Set-Content -LiteralPath $interactiveHarness -Encoding UTF8
    $installer = Join-Path $pkg 'Install-IntelNR.ps1'
    $null = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File $interactiveHarness -Installer $installer -Target $a -Route capture -Imports $imports -Choice enter
    if ($LASTEXITCODE) { throw "Default interactive variant install failed ($LASTEXITCODE)." }
    $state = Get-Content -Raw -LiteralPath (Join-Path $a 'intel-nr-install.json') | ConvertFrom-Json
    Check ($state.optiscaler_variant -eq 'custom' -and $state.nr_full) 'interactive Enter selects custom and enables imported NR'
    $hostIni = Get-Content -Raw -LiteralPath (Join-Path $a 'Intel-NR-Suite/OptiScaler.ini')
    Check ($hostIni -match '(?m)^FGInput=upscaler\r?$' -and $hostIni -notmatch '(?m)^\[Spoofing\]') 'capture host uses upscaler FG without native compatibility settings'
    $null = Run-Install $pkg $a 'remove'
    Check ((File-Snapshot $a) -ceq $before) 'interactive capture install restores bytes and directories'

    $null = & powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File $interactiveHarness -Installer $installer -Target $a -Route optiscaler -Imports $imports -Choice 2
    if ($LASTEXITCODE) { throw "Official interactive variant install failed ($LASTEXITCODE)." }
    $state = Get-Content -Raw -LiteralPath (Join-Path $a 'intel-nr-install.json') | ConvertFrom-Json
    Check ($state.optiscaler_variant -eq 'official' -and -not $state.nr_full) 'interactive option 2 selects official without NR'
    $null = Run-Install $pkg $a 'remove'

    $shaderDir = Join-Path $fixtures 'shaders'
    New-Item -ItemType Directory -Force -Path (Join-Path $shaderDir 'Includes') | Out-Null
    foreach ($name in @('ReShade.fxh', 'ReShadeUI.fxh', 'vort_Motion.fx', 'DLSS5_Feed.fx', 'Includes\vort_Defs.fxh', 'Includes\vort_MotionUtils.fxh')) {
        [IO.File]::WriteAllText((Join-Path $shaderDir $name), '// explicit installer file-copy fixture; no GPU/shader execution')
    }
    $shaderImports = Join-Path $run 'shader-imports.json'
    @{ 'reshade' = (Join-Path $fixtures 'ReShade64.dll'); 'reshade-shaders' = (Join-Path $shaderDir 'ReShade.fxh'); 'vort-motion' = (Join-Path $shaderDir 'vort_Motion.fx'); 'feed-shader' = (Join-Path $shaderDir 'DLSS5_Feed.fx') } | ConvertTo-Json | Set-Content -LiteralPath $shaderImports -Encoding UTF8
    $out = Run-Install $pkg $a 'reshade' @('-ImportsJson', $shaderImports, '-Skip', 'nr-weights,fsr4-xmx,xefg,rest,shader-toggler')
    Check ((Test-Path -LiteralPath (Join-Path $a 'reshade-shaders\Shaders\vort_Motion.fx')) -and (Test-Path -LiteralPath (Join-Path $a 'reshade-shaders\Shaders\Includes\vort_Defs.fxh'))) 'direct FX import preserves required Includes resources'
    $hostIni = Get-Content -Raw -LiteralPath (Join-Path $a 'Intel-NR-Suite/OptiScaler.ini')
    Check ($hostIni -match '(?m)^FGInput=upscaler\r?$' -and $hostIni -notmatch '(?m)^\[Spoofing\]') 'ReShade host uses upscaler FG without native compatibility settings'
    $preset = Get-Content -Raw -LiteralPath (Join-Path $a 'ReShadePreset.ini')
    Check ($preset -match '(?m)^Techniques=vort_MotionEffects@vort_Motion\.fx,DLSS5_Feed@DLSS5_Feed\.fx\r?$' -and $preset -match 'DLSS5_MV_PROVIDER=2') 'imported motion and feed techniques are active in the ReShade preset'
    $null = Run-Install $pkg $a 'remove'
    Check ((File-Snapshot $a) -ceq $before) 'ReShade addon and shader installation restores bytes and directories'

    # Force a package-cache write failure on one exact sandbox path; no ACL/global changes.
    $readOnlyPkg = Join-Path $run 'readonly-cache-package'
    Expand-Archive -LiteralPath (Join-Path $run 'clean-seed.zip') -DestinationPath $readOnlyPkg
    $blocked = Join-Path $readOnlyPkg 'deps\optiscaler-official'
    [IO.File]::WriteAllText($blocked, 'fixture: cache parent is a file, so cache directory creation must fail')
    $out = Run-Install $readOnlyPkg $a 'optiscaler' @('-ImportsJson', $imports, '-Skip', 'nr-weights,fsr4-xmx,xefg')
    Check ($out -match 'Using TEMP copy:' -and (Test-Path -LiteralPath (Join-Path $a 'dxgi.dll'))) 'package write failure uses TEMP copy and installs'
    $null = Run-Install $readOnlyPkg $a 'remove'
    Check ((File-Snapshot $a) -ceq $before) 'TEMP fallback install restores original bytes'

    # A genuine write-denied cache directory, scoped to this exact sandbox path.
    Remove-Item -LiteralPath $blocked
    New-Item -ItemType Directory -Path $blocked | Out-Null
    $originalAcl = Get-Acl -LiteralPath $blocked
    $deniedAcl = Get-Acl -LiteralPath $blocked
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent().User
    $rule = [Security.AccessControl.FileSystemAccessRule]::new($identity, [Security.AccessControl.FileSystemRights]::Write, ([Security.AccessControl.InheritanceFlags]::ContainerInherit -bor [Security.AccessControl.InheritanceFlags]::ObjectInherit), [Security.AccessControl.PropagationFlags]::None, [Security.AccessControl.AccessControlType]::Deny)
    $deniedAcl.AddAccessRule($rule)
    try {
        Set-Acl -LiteralPath $blocked -AclObject $deniedAcl
        $out = Run-Install $readOnlyPkg $a 'optiscaler' @('-ImportsJson', $imports, '-Skip', 'nr-weights,fsr4-xmx,xefg')
        Check ($out -match 'Using TEMP copy:' -and $out -match 'denied|拒绝') 'genuine write-denied package cache falls back to TEMP'
        $null = Run-Install $readOnlyPkg $a 'remove'
        Check ((File-Snapshot $a) -ceq $before) 'write-denied fallback restores original target bytes'
    } finally { Set-Acl -LiteralPath $blocked -AclObject $originalAcl }

    # Reproduced mid-install missing owned runtime checks transaction rollback.
    $broken = Join-Path $run 'broken-package'
    Expand-Archive -LiteralPath (Join-Path $run 'clean-seed.zip') -DestinationPath $broken
    Remove-Item -LiteralPath (Join-Path $broken 'runtime\nr_hdr_proxy.hlsl')
    $out = Run-Install $broken $a 'optiscaler' @('-ImportsJson', $imports, '-Skip', 'nr-weights,fsr4-xmx,xefg') $false
    Check ((File-Snapshot $a) -ceq $before) 'mid-install missing-file failure rolls back byte-exactly'
    if ($B390Extract) {
        . (Join-Path $pkg 'Game-Scanner.ps1')
        $supported = [pscustomobject]@{ PNPDeviceID = 'PCI\VEN_8086&DEV_B080&SUBSYS_1234'; ConfigManagerErrorCode = 0 }
        $other = [pscustomobject]@{ PNPDeviceID = 'PCI\VEN_8086&DEV_E20B'; ConfigManagerErrorCode = 0 }
        $disabled = [pscustomobject]@{ PNPDeviceID = $supported.PNPDeviceID; ConfigManagerErrorCode = 22 }
        $different = [pscustomobject]@{ PNPDeviceID = 'PCI\VEN_8086&DEV_B0800'; ConfigManagerErrorCode = 0 }
        Check ((Resolve-NrBackendProfile $pkg auto -Adapters @($supported)) -eq 'b390') 'auto selects an enabled exact PCI device'
        Check ((Resolve-NrBackendProfile $pkg auto -Adapters @($other)) -eq 'default' -and
            (Resolve-NrBackendProfile $pkg auto -Adapters @()) -eq 'default' -and
            (Resolve-NrBackendProfile $pkg auto -Adapters @($disabled, $different)) -eq 'default' -and
            (Resolve-NrBackendProfile $pkg auto -Adapters @($supported, $other)) -eq 'default') 'auto uses default for other, missing, disabled, lookalike or ambiguous devices'
        Check ((Resolve-NrBackendProfile $pkg default -Adapters @($supported)) -eq 'default') 'explicit default overrides a matching device'
        $target = Target 'b390-target' 64
        $argsForBoth = @('-OptiScalerVariant', 'custom', '-Skip', 'fsr4-xmx,xefg')
        $frozenMap = @{
            'nrvk_bridge.dll' = 'runtime/nrvk_bridge.dll'
            'nr-intel/full/bmg.zebin' = 'nr-intel/full/bmg.zebin'
            'nr-intel/small/bmg.zebin' = 'nr-intel/small/bmg.zebin'
            'nr-intel/small/nrvk_bridge.dll' = 'nr-intel/small/nrvk_bridge.dll'
        }
        $ptlMap = @{
            'nrvk_bridge.dll' = 'nr-intel/b390/full/nrvk_bridge.dll'
            'nr-intel/full/ptl.zebin' = 'nr-intel/b390/full/ptl.zebin'
            'nr-intel/small/ptl.zebin' = 'nr-intel/b390/small/ptl.zebin'
            'nr-intel/small/nrvk_bridge.dll' = 'nr-intel/b390/small/nrvk_bridge.dll'
        }
        function Test-DeployedFiles($map) {
            foreach ($rel in $map.Keys) {
                $dst = Join-Path $target $rel
                if (-not (Test-Path -LiteralPath $dst -PathType Leaf) -or
                    (Get-FileHash -LiteralPath $dst).Hash -ne (Get-FileHash -LiteralPath (Join-Path $pkg $map[$rel])).Hash) { return $false }
            }
            return $true
        }
        $emptyTarget = File-Snapshot $target
        $null = Run-Install $pkg $target 'optiscaler' ($argsForBoth + @('-NrBackend', 'default'))
        $state = Get-Content -Raw -LiteralPath (Join-Path $target 'intel-nr-install.json') | ConvertFrom-Json
        Check ($state.nr_backend -eq 'default' -and $state.nr_full -and $state.nr_small -and (Test-DeployedFiles $frozenMap) -and
            -not (Get-ChildItem -LiteralPath $target -Recurse -Filter 'ptl.zebin')) 'explicit default deploys both frozen models and bridges with matching hashes'
        $null = Run-Install $pkg $target 'remove'
        Check ((File-Snapshot $target) -ceq $emptyTarget) 'default remove restores target byte-exactly'

        foreach ($profile in 'full', 'small') {
            $old = Join-Path $target "nr-intel/$profile"
            New-Item -ItemType Directory -Path $old | Out-Null
            [IO.File]::WriteAllText((Join-Path $old 'bmg.zebin'), "original $profile module")
            [IO.File]::WriteAllText((Join-Path $old 'nrvk_bridge.dll'), "original $profile bridge")
        }
        $before = File-Snapshot $target
        $null = Run-Install $pkg $target 'optiscaler' ($argsForBoth + @('-NrBackend', 'b390'))
        $state = Get-Content -Raw -LiteralPath (Join-Path $target 'intel-nr-install.json') | ConvertFrom-Json
        Check ($state.nr_backend -eq 'b390' -and $state.nr_full -and $state.nr_small -and (Test-DeployedFiles $ptlMap) -and
            -not (Get-ChildItem -LiteralPath (Join-Path $target 'nr-intel') -Recurse -Filter 'bmg.zebin') -and
            -not (Test-Path -LiteralPath (Join-Path $target 'nr-intel/full/nrvk_bridge.dll'))) 'B390 deploys both PTL modules and bridges without stale BMG files'
        foreach ($profile in 'full', 'small') {
            $rel = "nr-intel/$profile"
            Check ((File-Snapshot (Join-Path $target "$rel/manifest")) -ceq (File-Snapshot (Join-Path $pkg "$rel/manifest")) -and
                (File-Snapshot (Join-Path $target "$rel/assets/cold")) -ceq (File-Snapshot (Join-Path $pkg "$rel/assets/cold"))) "B390 uses validated shared $profile manifest and cache"
        }
        $null = Run-Install $pkg $target 'remove'
        Check ((File-Snapshot $target) -ceq $before) 'B390 remove restores pre-existing bridges, modules and directories byte-exactly'

        $missing = Join-Path $pkg 'nr-intel/b390/small/ptl.zebin'
        Rename-Item -LiteralPath $missing -NewName 'ptl.test-withheld'
        try {
            Check ((Resolve-NrBackendProfile $pkg auto -Adapters @($supported)) -eq 'default') 'auto falls back when one of four payload files is missing'
            $out = Run-Install $pkg $target 'optiscaler' ($argsForBoth + @('-NrBackend', 'b390'))
            $state = Get-Content -Raw -LiteralPath (Join-Path $target 'intel-nr-install.json') | ConvertFrom-Json
            Check ($out -match 'B390 payload is incomplete' -and $state.nr_backend -eq 'default' -and (Test-DeployedFiles $frozenMap)) 'explicit B390 with incomplete payload warns and installs frozen default'
            $null = Run-Install $pkg $target 'remove'
            Check ((File-Snapshot $target) -ceq $before) 'fallback remove restores target byte-exactly'
        } finally { Rename-Item -LiteralPath (Join-Path (Split-Path -Parent $missing) 'ptl.test-withheld') -NewName 'ptl.zebin' }
    }

    # Proxy DLL 3-tier detection (official Wiki hints, special rules, explicit override, conflict avoidance, rollback).
    . (Join-Path $pkg 'Game-Scanner.ps1')
    $hNikki = Extract-DocProxyHints 'Install as `version.dll`. Make sure to use signed build.'
    $hWuwa = Extract-DocProxyHints 'Works with `dxgi.dll` or `winmm.dll` in latest game update, launch game from Client-Win64-Shipping.exe.'
    $hD3d12 = Extract-DocProxyHints '`OptiScaler.dll` must be renamed to `d3d12.dll` to detect DLSS input'
    Check (($hNikki.Proxies -contains 'version.dll') -and ($hWuwa.Proxies -contains 'winmm.dll') -and ($hWuwa.ExeHint -eq 'Client-Win64-Shipping.exe') -and ($hD3d12.Proxies -contains 'd3d12.dll')) 'official Wiki proxy and EXE hint extraction parses version/winmm/d3d12/exe'

    $mockCompat = Load-CompatRules $pkg
    $mockOfficial = [pscustomobject]@{
        OptiScaler = @{
            'infinitynikki' = [pscustomobject]@{ title = 'Infinity Nikki'; status = 'ok'; note = 'Install as version.dll.'; proxy_dlls = @('version.dll') }
            'wutheringwaves' = [pscustomobject]@{ title = 'Wuthering Waves'; status = 'ok'; note = 'Works with dxgi.dll or winmm.dll.'; proxy_dlls = @('dxgi.dll', 'winmm.dll') }
        }
        ReShade = @{}
    }
    $proxyTarget = Target 'proxy-target' 64
    $proxyExe = Join-Path $proxyTarget 'TestTarget.exe'
    $recNikki = Resolve-OptiProxyRecommendation $proxyExe 'auto' $mockCompat $mockOfficial 'Infinity Nikki'
    Check ($recNikki.Proxy -eq 'version.dll' -and $recNikki.Source -eq 'official-wiki') 'auto proxy uses official Wiki version.dll rule'

    # Target fixture already contains foreign dxgi.dll ('original proxy'), so Wuthering Waves avoids conflict -> winmm.dll
    $recWuwaConflict = Resolve-OptiProxyRecommendation $proxyExe 'auto' $mockCompat $mockOfficial 'Wuthering Waves'
    Check ($recWuwaConflict.Proxy -eq 'winmm.dll' -and $recWuwaConflict.Source -eq 'official-wiki') 'auto proxy avoids foreign dxgi.dll conflict and picks Wiki winmm.dll'

    $recExplicit = Resolve-OptiProxyRecommendation $proxyExe 'd3d12.dll' $mockCompat $mockOfficial 'Any Game'
    Check ($recExplicit.Proxy -eq 'd3d12.dll' -and $recExplicit.Source -eq 'explicit') 'explicit proxy override selects d3d12.dll'

    $beforeProxy = File-Snapshot $proxyTarget
    $null = Run-Install $pkg $proxyTarget 'optiscaler' @('-OptiScalerVariant', 'official', '-ProxyDll', 'winmm.dll', '-Skip', 'nr-weights,fsr4-xmx,xefg')
    $proxyState = Get-Content -Raw -LiteralPath (Join-Path $proxyTarget 'intel-nr-install.json') | ConvertFrom-Json
    Check ($proxyState.proxy -eq 'winmm.dll' -and $proxyState.proxy_source -eq 'explicit' -and
        (Test-Path -LiteralPath (Join-Path $proxyTarget 'winmm.dll') -PathType Leaf) -and
        ([IO.File]::ReadAllText((Join-Path $proxyTarget 'dxgi.dll')) -eq 'original proxy')) 'explicit -ProxyDll winmm.dll deploys winmm.dll without overwriting existing dxgi.dll and records state'
    $null = Run-Install $pkg $proxyTarget 'remove'
    Check ((File-Snapshot $proxyTarget) -ceq $beforeProxy) 'winmm.dll proxy remove restores target byte-exactly'

    $result = @{ checks = $checks; count = $checks.Count; status = 'pass'; root = $run; limitations = @('Interactive variant answers were scripted. File-dialog and UAC interaction were not automated.', 'TEMP fallback exercised an exact cache-write failure and an OS write-denied cache ACL; the ACL was restored afterward.', 'PE/shader fixtures are parser/copy inputs only and were never loaded or run. They do not verify OptiScaler or shader behavior.', 'DX9 used the existing vk-registry skip; no registry changes. No GPU, game, capture or model inference was run.') }
    $result | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath (Join-Path $run 'RESULT.json') -Encoding UTF8
    Write-Host "RESULT: $(Join-Path $run 'RESULT.json')"
} finally { $env:TEMP = $savedTemp; $env:TMP = $savedTmp }
