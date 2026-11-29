# Route additions to the Universal installer; F/D/B/L helpers live in its entry point.
if ($Route -eq 'logs') {
    $work = Join-Path $env:TEMP ('intel-nr-logs-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $work | Out-Null
    try {
        foreach ($root in @($game, (Join-Path $game 'Intel-NR-Suite'))) {
            if (-not (Test-Path -LiteralPath $root -PathType Container)) { continue }
            foreach ($name in @($ManifestName, 'intel-nr-install.json', 'OptiScaler.log', 'OptiScaler.1.log', 'OptiScaler.ini', 'ReShade.log', 'ReShade.ini', 'ReShadePreset.ini', 'intel_nr_overlay.log', 'OptiHost.log')) {
                $path = Join-Path $root $name
                if (Test-Path -LiteralPath $path -PathType Leaf) { Copy-Item -LiteralPath $path -Destination (Join-Path $work ((Split-Path -Leaf $root) + '-' + $name)) }
            }
        }
        @("target: $game", "route: $Route", "bits: $bits") + @(Get-CimInstance Win32_VideoController -ErrorAction SilentlyContinue | ForEach-Object { "GPU: $($_.Name), driver: $($_.DriverVersion)" }) |
            Set-Content -LiteralPath (Join-Path $work 'system.txt') -Encoding UTF8
        if (-not $LogOutput) { $LogOutput = Join-Path $game ('intel-nr-logs-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.zip') }
        Compress-Archive -Path (Join-Path $work '*') -DestinationPath $LogOutput -Force
        Say "Diagnostic ZIP: $LogOutput"
    } finally { Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue }
    Finish 0
}
if (($exeBase -and (Get-Process -Name $exeBase -ErrorAction SilentlyContinue)) -or (Get-Process -Name 'OptiHost', 'OptiHostLauncher' -ErrorAction SilentlyContinue)) {
    Fail 'Exit the target application and OptiHost normally before installing/removing.'
}
if ($Route -eq 'remove') { Remove-Installed; Finish 0 }
if ($Route -eq 'clean-legacy') { Remove-LegacyMods; Finish 0 }

. (Join-Path $here 'deps\Import-Dependencies.ps1')
. (Join-Path $here 'Game-Scanner.ps1')
$resolvedNrBackend = Resolve-NrBackendProfile $here $NrBackend
Say "NR backend profile: $resolvedNrBackend (requested: $NrBackend)"
$proxyRec = $null
$resolvedProxyName = 'dxgi.dll'
if ($Route -eq 'optiscaler') {
    $compatRules = Load-CompatRules $here
    $officialCompat = Load-OfficialCompatCache $here
    $reqProxy = if ($ProxyDll) { $ProxyDll } else { 'auto' }
    $proxyRec = Resolve-OptiProxyRecommendation $exe $reqProxy $compatRules $officialCompat $exeBase
    $resolvedProxyName = $proxyRec.Proxy
    Say "OptiScaler proxy DLL: $resolvedProxyName (source: $($proxyRec.Source), requested: $reqProxy) - $($proxyRec.Reason)"
    if ($proxyRec.Conflicts -and ($proxyRec.Conflicts -contains $resolvedProxyName)) {
        Say "Notice: existing non-OptiScaler $resolvedProxyName will be backed up before deployment."
    }
}
$optiId = 'optiscaler-' + $OptiScalerVariant
$opti = Resolve-Dependency $optiId
$xess = Resolve-Dependency 'xess'
$xefg = Resolve-Dependency 'xefg'
$fsr = Resolve-Dependency 'fsr4-xmx'
$models = Resolve-Models
$rs = $commonShaders = $feedShader = $motion = $rest = $toggler = $vk = $dxvk = $obs = $null
if ($Route -in 'reshade', 'vulkan', 'dx9') {
    $rs = Resolve-Dependency 'reshade' $bits
    $commonShaders = Resolve-Dependency 'reshade-shaders' $bits
    $feedShader = Resolve-Dependency 'feed-shader' $bits
    $motion = Resolve-Dependency 'vort-motion' $bits
    $isPlayer = ($exeBase -in 'mpc-hc', 'mpc-hc64', 'mpc-hc-x64', 'PotPlayerMini', 'PotPlayerMini64', 'mpv')
    if ($EnableUiMask -and $Route -eq 'reshade' -and $bits -eq 64 -and -not $isPlayer) {
        $rest = Resolve-Dependency 'rest' $bits
        if (-not $rest) { $toggler = Resolve-Dependency 'shader-toggler' $bits }
    }
    if ($Route -in 'vulkan', 'dx9') { $vk = Resolve-Dependency 'vulkan-loader' $bits }
    if ($Route -eq 'dx9') { $dxvk = Resolve-Dependency 'dxvk' $bits }
} elseif ($Route -eq 'capture' -and $Capture -eq 'obs') {
    $obs = Resolve-Dependency 'portable-obs'
    if (-not $obs) { Say 'Dedicated OBS import unavailable; WGC capture remains available.'; $Capture = 'wgc' }
}

function Put-Generated([string]$text, [string]$relative) {
    Save-Existing $relative
    $dst = Target-Path $relative
    Ensure-TargetParent $dst
    Record "F $relative"
    [IO.File]::WriteAllText($dst, $text, [Text.UTF8Encoding]::new($false))
}

function Put-CachedFiles([string]$root, [string]$relative) {
    if (-not $root) { return }
    foreach ($f in Get-ChildItem -LiteralPath $root -Recurse -File) {
        if ($f.Name -eq 'IMPORT.json') { continue }
        $rel = $f.FullName.Substring($root.Length + 1)
        Put-File $f.FullName (Join-Path $relative $rel)
    }
}

function Put-ProcessingRuntime([string]$relative, [string]$proxyName = 'dxgi.dll') {
    if ($opti) { Put-File (Join-Path $opti 'OptiScaler.dll') (Join-Path $relative $proxyName) }
    if ($resolvedNrBackend -eq 'b390') {
        Put-File (Join-Path $here 'nr-intel\b390\full\nrvk_bridge.dll') (Join-Path $relative 'nrvk_bridge.dll')
        Put-File (Join-Path $here 'runtime\nr_hdr_proxy.hlsl') (Join-Path $relative 'nr_hdr_proxy.hlsl')
        foreach ($profile in 'full', 'small') {
            $dest = Join-Path $relative "nr-intel\$profile"
            if ($models -and $models[$profile]) {
                Put-Tree (Join-Path $models.root $profile) $dest -Include 'manifest', 'assets'
            } else {
                Save-Existing $dest
            }
            Put-File (Join-Path $here "nr-intel\b390\$profile\ptl.zebin") (Join-Path $dest 'ptl.zebin')
            if ($profile -eq 'small') {
                Put-File (Join-Path $here 'nr-intel\b390\small\nrvk_bridge.dll') (Join-Path $dest 'nrvk_bridge.dll')
            }
        }
    } else {
        foreach ($name in @('nrvk_bridge.dll', 'nr_hdr_proxy.hlsl')) {
            Put-File (Join-Path $here "runtime\$name") (Join-Path $relative $name)
        }
        if ($models) {
            Put-Tree (Join-Path $models.root 'full') (Join-Path $relative 'nr-intel\full')
            if ($models.small) { Put-Tree (Join-Path $models.root 'small') (Join-Path $relative 'nr-intel\small') }
        }
    }
    Put-CachedFiles $xess $relative
    Put-CachedFiles $xefg $relative
    Put-CachedFiles $fsr $relative
    $ini = Get-Content -Raw -LiteralPath (Join-Path $here 'config\OptiScaler.ini')
    $ini = $ini.Replace('NR_ENABLED', ([bool]($opti -and $models)).ToString().ToLowerInvariant())
    $ini = $ini.Replace('FG_ENABLED', ([bool]($opti -and $xefg)).ToString().ToLowerInvariant())
    if ($Route -eq 'optiscaler') {
        $ini = $ini.Replace('FG_INPUT', 'dlssg')
        $nativeSpoofing = Get-Content -Raw -LiteralPath (Join-Path $here 'config/OptiScaler-Native-Spoofing.ini')
        $ini = $ini.TrimEnd() + [Environment]::NewLine + $nativeSpoofing
    } else {
        $ini = $ini.Replace('FG_INPUT', 'upscaler')
    }
    Put-Generated $ini (Join-Path $relative 'OptiScaler.ini')
    Record-Logs @((Join-Path $relative 'OptiScaler.log'), (Join-Path $relative 'OptiScaler.1.log'))
}

function Put-ReShade([bool]$asLayer) {
    foreach ($item in Get-ChildItem -LiteralPath $game -File | Where-Object { $_.Extension -in '.addon', '.addon64', '.addon32' }) {
        if ($item.Name -notin 'intel_nr_overlay.addon64', 'intel_nr_overlay.addon32') {
            Save-Existing $item.Name
            Say "Moved conflicting ReShade addon aside: $($item.Name)"
        }
    }
    $dll = "ReShade$bits.dll"
    if ($asLayer) {
        Put-File (Join-Path $rs $dll) $dll
        $layer = @{
            file_format_version = '1.0.0'
            layer = @{
                name = 'VK_LAYER_reshade'
                type = 'GLOBAL'
                library_path = "..\$dll"
                api_version = '1.4.304'
                implementation_version = '1'
                description = 'User-imported ReShade Full Add-on'
                functions = @{
                    vkGetInstanceProcAddr = 'vkGetInstanceProcAddr'
                    vkGetDeviceProcAddr = 'vkGetDeviceProcAddr'
                }
                disable_environment = @{ DISABLE_RESHADE = '1' }
            }
        }
        Put-Generated ($layer | ConvertTo-Json -Depth 5) 'reshade-layer\ReShade.json'
        if ($exe) { Put-Generated ("Apps=$exe`r`n") 'ReShadeApps.ini' }
        if ($Skip -notcontains 'vk-registry') {
            $layerJsonPath = Target-Path 'reshade-layer\ReShade.json'
            $hklmKey = if ($bits -eq 32 -and [Environment]::Is64BitOperatingSystem) {
                'HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\Khronos\Vulkan\ImplicitLayers'
            } else {
                'HKEY_LOCAL_MACHINE\SOFTWARE\Khronos\Vulkan\ImplicitLayers'
            }
            try {
                Put-RegValue $hklmKey $layerJsonPath 0
                Say "Registered Vulkan ImplicitLayer (${bits}-bit HKLM) for $exeBase via ReShadeApps.ini."
            } catch {
                Put-RegValue 'HKEY_CURRENT_USER\Software\Khronos\Vulkan\ImplicitLayers' $layerJsonPath 0
                Say "Registered Vulkan ImplicitLayer (${bits}-bit HKCU) for $exeBase via ReShadeApps.ini."
            }
        }
    } else { Put-File (Join-Path $rs $dll) 'dxgi.dll' }
    Put-File (Join-Path $here "reshade\intel_nr_overlay.addon$bits") "intel_nr_overlay.addon$bits"
    $hasFeed = [bool]($commonShaders -and $feedShader)
    $provider = if ($motion) { 2 } else { 0 }
    $flatDepth = [int]($exeBase -in 'mpc-hc', 'mpc-hc64', 'mpc-hc-x64', 'PotPlayerMini', 'PotPlayerMini64', 'mpv')
    $preUi = [int]([bool]($rest -or $toggler))
    $reshadeIni = Get-Content -Raw -LiteralPath (Join-Path $here 'config\ReShade.ini')
    $reshadeIni = $reshadeIni.Replace('DLSS5_MV_PROVIDER=0', "DLSS5_MV_PROVIDER=$provider")
    $feedSettings = @('', '[IntelNR_Overlay]', 'FallbackFeed=1', 'SyncBackpressure=1', "FlatDepth=$flatDepth", "FeedPreUi=$preUi", 'FeedMask=1')
    if ($flatDepth) { $feedSettings += 'DepthInverted=0' }
    $reshadeIni += ($feedSettings -join [Environment]::NewLine) + [Environment]::NewLine
    Put-Generated $reshadeIni 'ReShade.ini'

    $techniques = @()
    if ($motion) { $techniques += 'vort_MotionEffects@vort_Motion.fx' }
    if ($hasFeed) { $techniques += 'DLSS5_Feed@DLSS5_Feed.fx' }
    $active = $techniques -join ','
    $preset = Get-Content -Raw -LiteralPath (Join-Path $here 'config\ReShadePreset.ini')
    $preset = $preset.Replace('DLSS5_MV_PROVIDER=0', "DLSS5_MV_PROVIDER=$provider").Replace('Techniques=', "Techniques=$active").Replace('TechniqueSorting=', "TechniqueSorting=$active")
    Put-Generated $preset 'ReShadePreset.ini'
    if ($commonShaders) { Put-CachedFiles $commonShaders 'reshade-shaders\Shaders' }
    if ($motion) { Put-CachedFiles $motion 'reshade-shaders\Shaders' }
    if ($hasFeed) { Put-CachedFiles $feedShader 'reshade-shaders\Shaders' }
    Put-CachedFiles $rest '.'
    Put-CachedFiles $toggler '.'
    $overlayConfig = Join-Path $here 'config\intel_nr_overlay.ini'
    if (Test-Path -LiteralPath $overlayConfig -PathType Leaf) { Put-File $overlayConfig 'intel_nr_overlay.ini' }
    Record-Logs @('ReShade.log', 'intel_nr_overlay.log')
}

$ready = [bool]$opti
if ($Route -eq 'reshade') { $ready = $ready -and [bool]$rs }
if ($Route -eq 'vulkan') { $ready = $ready -and [bool]$rs -and [bool]$vk }
if ($Route -eq 'dx9') { $ready = $ready -and [bool]$rs -and [bool]$vk -and [bool]$dxvk }
$state = [ordered]@{
    route = $Route; route_dependencies_present = $ready; runtime_tested = $false
    nr_backend = $resolvedNrBackend
    proxy = $resolvedProxyName
    proxy_source = if ($proxyRec) { $proxyRec.Source } else { 'host-default' }
    optiscaler_variant = $OptiScalerVariant; nr_full = [bool]($opti -and $models)
    nr_small = [bool]($opti -and $models -and $models.small)
    xess = [bool]$xess; fsr4_xmx_imported = [bool]$fsr; xefg = [bool]$xefg
    motion_shader = [bool]$motion; feed_shader = [bool]($feedShader -and $commonShaders); rest = [bool]$rest; shader_toggler = [bool]$toggler
    capture = $Capture; portable_obs = [bool]$obs
}
try {
    if (Test-Path -LiteralPath $manifest -PathType Leaf) { Say 'Restoring prior installation before reinstalling.'; Remove-Installed }
    Set-Content -LiteralPath $manifest -Value "F $ManifestName" -Encoding UTF8
    if ($Route -eq 'optiscaler') {
        Put-ProcessingRuntime '.' $resolvedProxyName
    } else {
        Put-Tree (Join-Path $here 'host') 'Intel-NR-Suite'
        Put-ProcessingRuntime 'Intel-NR-Suite'
        $preferObs = [int]($Capture -eq 'obs' -and $Route -eq 'capture')
        Put-Generated "[Capture]`r`nPreferOBS=$preferObs`r`nIntelVSR=0`r`n" 'Intel-NR-Suite\OptiHost.ini'
        $captureConfig = Join-Path $here 'config\capture_defaults.ini'
        if (Test-Path -LiteralPath $captureConfig -PathType Leaf) { Put-File $captureConfig 'Intel-NR-Suite\capture_defaults.ini' }
        if ($obs) { Put-Tree $obs 'Intel-NR-Suite\obs\runtime' }
        if ($Route -eq 'reshade' -and $rs) { Put-ReShade $false }
        elseif ($Route -in 'vulkan', 'dx9' -and $rs -and $vk -and ($Route -ne 'dx9' -or $dxvk)) {
            Put-File (Join-Path $vk 'vulkan-1.dll') 'vulkan-1.dll'
            if ($Route -eq 'dx9') {
                foreach ($name in @('d3d9.dll', 'dxgi.dll')) { Put-File (Join-Path $dxvk $name) $name }
                Record-Logs @("${exeBase}_d3d9.log", "${exeBase}_dxgi.log")
            }
            Put-ReShade $true
            $targetLeaf = [IO.Path]::GetFileName($exe)
            $steamAppId = ''
            try {
                $cur = $game
                for ($up = 0; $up -lt 4 -and $cur; $up++) {
                    $par = Split-Path -Parent $cur
                    if ($par -and (Split-Path -Leaf $par) -ieq 'common') {
                        $saDir = Split-Path -Parent $par
                        $gameDirName = Split-Path -Leaf $cur
                        foreach ($acf in Get-ChildItem -LiteralPath $saDir -Filter 'appmanifest_*.acf' -File -ErrorAction SilentlyContinue) {
                            $acfRaw = Get-Content -Raw -LiteralPath $acf.FullName -Encoding UTF8 -ErrorAction SilentlyContinue
                            if ($acfRaw -match '"installdir"\s+"([^"]+)"' -and $Matches[1] -ieq $gameDirName) {
                                if ($acfRaw -match '"appid"\s+"(\d+)"') { $steamAppId = $Matches[1]; break }
                            }
                        }
                        break
                    }
                    $cur = $par
                }
            } catch { }
            $cmdLines = @(
                '@echo off'
                'setlocal'
                'set "VK_ADD_LAYER_PATH=%~dp0reshade-layer"'
                'set "VK_LAYER_PATH=%~dp0reshade-layer"'
                'set "VK_INSTANCE_LAYERS=VK_LAYER_reshade"'
            )
            if ($steamAppId) {
                $cmdLines += "set `"SteamAppId=$steamAppId`""
                $cmdLines += "set `"SteamGameId=$steamAppId`""
            }
            $cmdLines += "start `"`" /d `"%~dp0`" `"%~dp0$targetLeaf`" %*"
            Put-Generated (($cmdLines -join "`r`n") + "`r`n") 'Start-With-ReShade.cmd'
        }
        if ($Route -eq 'capture') {
            $launch = "@echo off`r`nstart `"`" /d `"%~dp0Intel-NR-Suite`" `"%~dp0Intel-NR-Suite\OptiHostLauncher.exe`" %*`r`n"
            Put-Generated $launch 'Start-OptiHost.cmd'
        }
        Record-Logs @('Intel-NR-Suite\OptiHost.log')
    }
    Put-Generated ($state | ConvertTo-Json -Depth 5) 'intel-nr-install.json'
} catch {
    Say "Installation failed; restoring recorded files: $($_.Exception.Message)"
    Remove-Installed
    throw
} finally {
    if ($temporaryCache -and (Test-Path -LiteralPath $temporaryCache -PathType Container)) { Remove-Item -LiteralPath $temporaryCache -Recurse -Force }
}
Say "Installed $Route into $game. See intel-nr-install.json for imported capabilities."
if ($Route -in 'vulkan', 'dx9') { Say 'Registered per-app ReShade Vulkan ImplicitLayer (works from Steam and with UAC disabled); Start-With-ReShade.cmd / [启动目标] also sets layer env vars.' }
if (-not $ready) { Say 'A selected route dependency was skipped/missing; that route is not enabled. Other imported modules remain available.' }
Say 'Insert opens the imported OptiScaler menu. Home opens ReShade when installed.'
Say 'Runtime/GPU and game acceptance remain separate from installation.'
Finish 0
