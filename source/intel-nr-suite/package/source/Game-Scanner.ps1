function Load-CompatRules([string]$PackageRoot) {
    $path = Join-Path $PackageRoot 'config\game-compat.json'
    if (Test-Path -LiteralPath $path -PathType Leaf) {
        return (Get-Content -Raw -LiteralPath $path -Encoding UTF8 | ConvertFrom-Json)
    }
    return [pscustomobject]@{
        docs = [pscustomobject]@{
            optiscaler_wiki = 'https://github.com/optiscaler/OptiScaler/wiki'
            optiscaler_compat = 'https://github.com/optiscaler/OptiScaler/wiki/Compatibility-List'
            optiscaler_compat_raw = 'https://raw.githubusercontent.com/wiki/optiscaler/OptiScaler/Compatibility-List.md'
            reshade_home = 'https://reshade.me/'
            reshade_official_compat = 'https://reshade.me/compatibility'
            reshade_compat = 'https://www.pcgamingwiki.com/wiki/ReShade'
            reshade_compat_api = 'https://www.pcgamingwiki.com/w/api.php?action=parse&page=ReShade&prop=wikitext&format=json'
        }
        anti_cheat_patterns = @('EasyAntiCheat', 'BattlEye', 'EAAntiCheat', 'SGuard', 'ACE-Base')
        upscaler_dlls = @()
        mod_residue_files = @('OptiScaler.ini', 'OptiScaler.dll', 'fakenvapi.dll', 'dlssg_to_fsr3_amd_is_better.dll', 'nrvk_bridge.dll', 'intel-nr-install.json', 'intel-nr-universal-install.txt', 'OptiReshadeFeeder.ini')
        mod_bundled_upscaler_dlls = @('nvngx_dlss.dll', 'libxess.dll', 'libxess_dx11.dll', 'libxess_fg.dll', 'igxess.dll', 'amd_fidelityfx_dx12.dll', 'amd_fidelityfx_vk.dll', 'amd_fidelityfx_upscaler_dx12.dll', 'amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_denoiser_dx12.dll', 'amd_fidelityfx_framegeneration_dx12.dll')
        skip_exe_patterns = @('unins', 'crash', 'prereq', 'redist', 'setup', 'updater', 'optihost')
        video_players = @('mpc-hc64.exe', 'mpc-hc.exe', 'mpc-hc-x64.exe', 'PotPlayerMini64.exe', 'PotPlayerMini.exe', 'mpv.exe')
        special_rules = @()
    }
}

function Normalize-GameKey([string]$Name) {
    if (-not $Name) { return '' }
    $s = $Name.ToLowerInvariant()
    $s = $s -replace '[\u2122\u00AE\u00A9]', ''
    $s = $s -replace '&amp;', 'and' -replace '&', 'and'
    $s = $s -replace '[^a-z0-9\u4e00-\u9fff]+', ''
    return $s
}

function Get-GameLookupKeys([string]$Name) {
    $keys = New-Object System.Collections.Generic.List[string]
    if (-not $Name) { return @() }
    if ($Name -match '(?i)\b(bonus content|soundtrack|artbook|sdk|modkit|dedicated server)\b') {
        return @()
    }
    $seen = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    $addKey = {
        param([string]$raw)
        $k = Normalize-GameKey $raw
        if ($k -and $k.Length -ge 2 -and $seen.Add($k)) { $keys.Add($k) }
    }
    & $addKey $Name
    $stripped = $Name -replace '(?i)\s*[-—:]\s*(REDmod|Remastered|Definitive Edition|Complete Edition|Game of the Year Edition|GOTY Edition|GOTY|Enhanced Edition|Director''s Cut)$', ''
    $stripped = $stripped -replace '(?i)\s+(BIOHAZARD VILLAGE|Definitive Edition|Complete Edition|GOTY|Enhanced Edition|Demo)$', ''
    & $addKey $stripped
    $strippedNoColon = $stripped -replace '(?i):\s*Wild Hunt.*$', ''
    & $addKey $strippedNoColon
    return ,([string[]]$keys.ToArray())
}

function Clean-DocSnippet([string]$Text, [int]$MaxLen = 120) {
    if (-not $Text) { return '' }
    $s = $Text -replace '(?s)<ref[^>]*>.*?</ref>', '' -replace '<ref[^>]*/>', ''
    $s = $s -replace '\[([^\]]+)\]\([^)]+\)', '$1'
    $s = $s -replace '\[\[[^|\]]+\|([^\]]+)\]\]', '$1' -replace '\[\[([^\]]+)\]\]', '$1'
    $s = $s -replace '\{\{Code\|([^}]+)\}\}', '$1' -replace '\{\{File\|([^}]+)\}\}', '$1' -replace '\{\{[^}]+\}\}', ''
    $s = $s -replace '<[^>]+>', ' '
    $s = $s -replace '[`*_]', ''
    $s = ($s -replace '\s+', ' ').Trim()
    if ($s.Length -gt $MaxLen) { $s = $s.Substring(0, $MaxLen - 3) + '...' }
    return $s
}

function Sync-OfficialCompatDocs([string]$PackageRoot) {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $compat = Load-CompatRules $PackageRoot
    $docs = $compat.docs
    $optiUrl = if ($docs.optiscaler_compat_raw) { [string]$docs.optiscaler_compat_raw } else { 'https://raw.githubusercontent.com/wiki/optiscaler/OptiScaler/Compatibility-List.md' }
    $rsUrl = if ($docs.reshade_compat_api) { [string]$docs.reshade_compat_api } else { 'https://www.pcgamingwiki.com/w/api.php?action=parse&page=ReShade&prop=wikitext&format=json' }

    $optiMap = New-Object 'System.Collections.Generic.Dictionary[string, object]' ([StringComparer]::OrdinalIgnoreCase)
    $optiUnique = 0
    $warnings = New-Object System.Collections.Generic.List[string]

    try {
        $optiMd = (Invoke-WebRequest -Uri $optiUrl -UseBasicParsing -TimeoutSec 20).Content
        $lines = $optiMd -split "`r?`n"
        foreach ($line in $lines) {
            if ($line -match '^##\s+(Upscaler mods support|Luma Unreal Engine)') { break }
            if ($line -notmatch '^\|') { continue }
            if ($line -match '^\|\s*(---|:---|\s*Game\b)') { continue }
            $cols = $line.Split('|')
            if ($cols.Count -lt 4) { continue }
            $rawGame = Clean-DocSnippet $cols[1] 140
            if (-not $rawGame -or $rawGame -ieq 'Game') { continue }
            $rawStatus = $cols[2].Trim()
            $status = if ($rawStatus -match ([char]0x274C)) { 'no' } elseif ($rawStatus -match '(\u2705|\uD83D\uDCA5|\u2714)') { 'ok' } else { '' }
            if (-not $status) {
                if ($rawStatus -match '(?i)not working') { $status = 'no' }
                elseif ($rawStatus -match '(?i)working') { $status = 'ok' }
                else { continue }
            }
            $inputs = Clean-DocSnippet $cols[3] 80
            $noteRaw = if ($cols.Count -ge 6) { $cols[5] } elseif ($cols.Count -ge 5) { $cols[4] } else { '' }
            $note = Clean-DocSnippet $noteRaw 120
            $hasAcDoc = ($status -eq 'no' -and $note -match '(?i)anti-?cheat|\bEAC\b|BattlEye|Vanguard|Ricochet|kernel') -or ($note -match '(?i)anti-?cheat blocks|EAC\.\s|BattlEye')
            $entry = [ordered]@{
                title = $rawGame
                status = $status
                inputs = $inputs
                note = $note
                has_ac = [bool]$hasAcDoc
            }
            $keys = @(Get-GameLookupKeys $rawGame)
            if ($keys.Count -gt 0) {
                $optiUnique++
                $primary = [string]$keys[0]
                $optiMap[$primary] = $entry
                for ($ki = 1; $ki -lt $keys.Count; $ki++) {
                    $altKey = [string]$keys[$ki]
                    if (-not $optiMap.ContainsKey($altKey)) { $optiMap[$altKey] = $entry }
                }
            }
        }
    } catch {
        $warnings.Add("OptiScaler 官网同步失败: $($_.Exception.Message)")
    }

    $rsMap = New-Object 'System.Collections.Generic.Dictionary[string, object]' ([StringComparer]::OrdinalIgnoreCase)
    $rsUnique = 0
    try {
        $rsJson = (Invoke-WebRequest -Uri $rsUrl -UseBasicParsing -TimeoutSec 20).Content | ConvertFrom-Json
        $wt = [string]$rsJson.parse.wikitext.'*'
        $wtLines = $wt -split "`r?`n"
        $sec = ''
        $rowBuf = ''
        $flushRsRow = {
            param([string]$rb, [string]$section)
            if (-not $rb -or $section -notin 'avoid', 'compat') { return }
            $parts = $rb -split '\|\|'
            if ($parts.Count -lt 3) { return }
            $colGame = $parts[0]
            $colApi = Clean-DocSnippet $parts[1] 60
            $colStatus = Clean-DocSnippet $parts[2] 40
            $colNote = if ($parts.Count -ge 4) { Clean-DocSnippet $parts[3] 120 } else { '' }
            $avoid = ($section -eq 'avoid') -or ($colStatus -in 'Banned', 'Blocked', 'Caution')
            $wikiLinks = [regex]::Matches($colGame, '\[\[([^|\]]+)(?:\|([^\]]+))?\]\]')
            if ($wikiLinks.Count -eq 0) { return }
            foreach ($wl in $wikiLinks) {
                $targetTitle = $wl.Groups[1].Value.Trim()
                $dispTitle = if ($wl.Groups[2].Success -and $wl.Groups[2].Value.Trim()) { $wl.Groups[2].Value.Trim() } else { $targetTitle }
                $rsEntry = [ordered]@{
                    title = $dispTitle
                    api = $colApi
                    status = $colStatus
                    avoid = [bool]$avoid
                    note = $colNote
                }
                $added = $false
                foreach ($candTitle in @($dispTitle, $targetTitle)) {
                    foreach ($k in @(Get-GameLookupKeys $candTitle)) {
                        $rk = [string]$k
                        if (-not $rsMap.ContainsKey($rk)) {
                            $rsMap[$rk] = $rsEntry
                            $added = $true
                        }
                    }
                }
                if ($added) { $script:rsUniqueCount++ }
            }
        }
        $script:rsUniqueCount = 0
        foreach ($line in $wtLines) {
            if ($line -match '^===\s*Online games to avoid\s*===') { & $flushRsRow $rowBuf $sec; $rowBuf = ''; $sec = 'avoid'; continue }
            if ($line -match '^===\s*Compatibility list\s*===') { & $flushRsRow $rowBuf $sec; $rowBuf = ''; $sec = 'compat'; continue }
            if ($line -match '^==[^=]') { & $flushRsRow $rowBuf $sec; $rowBuf = ''; $sec = ''; continue }
            if ($sec -notin 'avoid', 'compat') { continue }
            if ($line -match '^\|-' -or $line -match '^\|\}') {
                & $flushRsRow $rowBuf $sec
                $rowBuf = ''
                continue
            }
            if ($line -match '^\{\|' -or $line -match '^!') { continue }
            if ($line.StartsWith('|')) {
                $frag = $line.Substring(1).Trim()
                if (-not $rowBuf) { $rowBuf = $frag } else { $rowBuf += ' || ' + $frag }
            } elseif ($rowBuf) {
                $rowBuf += ' ' + $line.Trim()
            }
        }
        & $flushRsRow $rowBuf $sec
        $rsUnique = $script:rsUniqueCount
    } catch {
        $warnings.Add("ReShade 官网(PCGamingWiki)同步失败: $($_.Exception.Message)")
    }

    if ($optiMap.Count -eq 0 -and $rsMap.Count -eq 0) {
        throw ($warnings -join '; ')
    }

    $cacheDir = Join-Path $PackageRoot 'config'
    New-Item -ItemType Directory -Force -Path $cacheDir | Out-Null
    $cachePath = Join-Path $cacheDir 'official-compat-cache.json'
    $cacheObj = [ordered]@{
        schema = 1
        updated_utc = [DateTime]::UtcNow.ToString('yyyy-MM-ddTHH:mm:ssZ')
        optiscaler_count = $optiUnique
        reshade_count = $rsUnique
        optiscaler = $optiMap
        reshade = $rsMap
    }
    $jsonText = $cacheObj | ConvertTo-Json -Depth 6
    [IO.File]::WriteAllText($cachePath, $jsonText, [Text.UTF8Encoding]::new($false))
    return [pscustomobject]@{
        Ok = $true
        OptiCount = $optiUnique
        ReShadeCount = $rsUnique
        UpdatedUtc = $cacheObj.updated_utc
        CachePath = $cachePath
        Warnings = @($warnings)
    }
}

function Load-OfficialCompatCache([string]$PackageRoot) {
    $cachePath = Join-Path $PackageRoot 'config\official-compat-cache.json'
    if (-not (Test-Path -LiteralPath $cachePath -PathType Leaf)) { return $null }
    try {
        $raw = Get-Content -Raw -LiteralPath $cachePath -Encoding UTF8 | ConvertFrom-Json
        $opti = @{}
        if ($raw.optiscaler) {
            foreach ($p in $raw.optiscaler.PSObject.Properties) { $opti[$p.Name] = $p.Value }
        }
        $rs = @{}
        if ($raw.reshade) {
            foreach ($p in $raw.reshade.PSObject.Properties) { $rs[$p.Name] = $p.Value }
        }
        return [pscustomobject]@{
            UpdatedUtc = [string]$raw.updated_utc
            OptiCount = [int]$raw.optiscaler_count
            ReShadeCount = [int]$raw.reshade_count
            OptiScaler = $opti
            ReShade = $rs
        }
    } catch {
        return $null
    }
}

function Get-PeInfo([string]$ExePath) {
    $res = [pscustomobject]@{ Bits = 0; Imports = @() }
    if (-not (Test-Path -LiteralPath $ExePath -PathType Leaf)) { return $res }
    try {
        $fs = [IO.File]::Open($ExePath, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite)
        try {
            $len = $fs.Length
            if ($len -lt 256) { return $res }
            $br = New-Object IO.BinaryReader($fs)
            if ($br.ReadUInt16() -ne 0x5A4D) { return $res }
            $fs.Position = 0x3C
            $peOff = $br.ReadInt32()
            if ($peOff -lt 64 -or ($peOff + 260) -gt $len) { return $res }
            $fs.Position = $peOff
            if ($br.ReadUInt32() -ne 0x00004550) { return $res }
            $machine = $br.ReadUInt16()
            $numSec = $br.ReadUInt16()
            $fs.Position += 12
            $optSize = $br.ReadUInt16()
            $fs.Position += 2
            $optOff = $fs.Position
            if ($optSize -lt 96 -or ($optOff + $optSize) -gt $len) { return $res }
            $magic = $br.ReadUInt16()
            $bits = if ($machine -eq 0x8664 -or $magic -eq 0x020B) { 64 } elseif ($machine -eq 0x014C -or $magic -eq 0x010B) { 32 } else { 0 }
            $ddRel = if ($magic -eq 0x020B) { 112 } else { 96 }
            $impRva = [uint32]0
            if ($optSize -ge ($ddRel + 16)) {
                $fs.Position = $optOff + $ddRel + 8
                $impRva = $br.ReadUInt32()
            }
            $imports = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
            if ($impRva -gt 0 -and $numSec -gt 0 -and $numSec -le 96) {
                $secOff = $optOff + $optSize
                if (($secOff + $numSec * 40) -le $len) {
                    $secs = @()
                    $fs.Position = $secOff
                    for ($i = 0; $i -lt $numSec; $i++) {
                        $fs.Position += 8
                        $vs = $br.ReadUInt32()
                        $va = $br.ReadUInt32()
                        $rs = $br.ReadUInt32()
                        $raw = $br.ReadUInt32()
                        $fs.Position += 16
                        $span = [Math]::Max($vs, $rs)
                        $secs += [pscustomobject]@{ va = [uint64]$va; end = [uint64]$va + [uint64]$span; raw = [uint64]$raw }
                    }
                    $rvaToOff = {
                        param([uint64]$rva)
                        foreach ($s in $secs) {
                            if ($rva -ge $s.va -and $rva -lt $s.end) {
                                return [int64]($rva - $s.va + $s.raw)
                            }
                        }
                        return -1
                    }
                    $impOff = & $rvaToOff $impRva
                    if ($impOff -gt 0 -and ($impOff + 20) -le $len) {
                        for ($k = 0; $k -lt 256; $k++) {
                            $descOff = $impOff + $k * 20
                            if (($descOff + 20) -gt $len) { break }
                            $fs.Position = $descOff
                            $origFirstThunk = $br.ReadUInt32()
                            $fs.Position += 8
                            $nameRva = $br.ReadUInt32()
                            $firstThunk = $br.ReadUInt32()
                            if ($origFirstThunk -eq 0 -and $nameRva -eq 0 -and $firstThunk -eq 0) { break }
                            if ($nameRva -gt 0) {
                                $nOff = & $rvaToOff $nameRva
                                if ($nOff -gt 0 -and $nOff -lt $len) {
                                    $fs.Position = $nOff
                                    $bytes = New-Object System.Collections.Generic.List[byte]
                                    for ($c = 0; $c -lt 128 -and $fs.Position -lt $len; $c++) {
                                        $b = $br.ReadByte()
                                        if ($b -eq 0) { break }
                                        $bytes.Add($b)
                                    }
                                    if ($bytes.Count -gt 0) {
                                        $dll = [Text.Encoding]::ASCII.GetString($bytes.ToArray())
                                        $null = $imports.Add($dll)
                                    }
                                }
                            }
                        }
                    }
                }
            }
            return [pscustomobject]@{ Bits = $bits; Imports = @($imports) }
        } finally {
            $fs.Dispose()
        }
    } catch {
        return $res
    }
}

function Test-SkipExe([string]$Name, $Compat) {
    $lower = $Name.ToLowerInvariant()
    foreach ($pat in $Compat.skip_exe_patterns) {
        if ($lower.Contains($pat.ToLowerInvariant())) { return $true }
    }
    return $false
}

function Find-GameMainExe([string]$RootDir, [string]$PreferredRel, $Compat) {
    if (-not (Test-Path -LiteralPath $RootDir -PathType Container)) { return $null }
    if ($PreferredRel) {
        $cand = Join-Path $RootDir $PreferredRel
        if ((Test-Path -LiteralPath $cand -PathType Leaf) -and -not (Test-SkipExe ([IO.Path]::GetFileName($cand)) $Compat)) {
            return (Resolve-Path -LiteralPath $cand).Path
        }
    }
    $exes = @(Get-ChildItem -LiteralPath $RootDir -Filter '*.exe' -File -Depth 3 -ErrorAction SilentlyContinue |
        Where-Object {
            $_.FullName -notmatch '\\(_CommonRedist|__Installer|DirectX|Redist|EasyAntiCheat|BattlEye|CrashReport|Intel-NR-Suite|intel-nr-universal-backup)\\' -and
            -not (Test-SkipExe $_.Name $Compat)
        })
    if (-not $exes.Count) { return $null }
    $shipping = @($exes | Where-Object { $_.Name -match '-(Win64|WinGDK)-Shipping\.exe$' } | Sort-Object Length -Descending)
    if ($shipping.Count) { return $shipping[0].FullName }
    $top = @($exes | Sort-Object @{ Expression = { $_.DirectoryName.Length }; Ascending = $true }, @{ Expression = { $_.Length }; Descending = $true })
    return $top[0].FullName
}

function Analyze-TargetProgram([string]$ExePath, [string]$DisplayName, [string]$Source, $Compat, [string]$RootOverride = '', $OfficialCache = $null) {
    $fullExe = (Resolve-Path -LiteralPath $ExePath).Path
    $exeDir = Split-Path -Parent $fullExe
    $scanRoot = if ($RootOverride -and (Test-Path -LiteralPath $RootOverride -PathType Container)) { $RootOverride } else { $exeDir }
    $exeLeaf = [IO.Path]::GetFileName($fullExe)
    $pe = Get-PeInfo $fullExe
    $bits = if ($pe.Bits) { $pe.Bits } else { 64 }

    $nearFiles = @(Get-ChildItem -LiteralPath $exeDir -Depth 2 -File -ErrorAction SilentlyContinue |
        Where-Object {
            $_.Extension -in '.dll', '.exe', '.json', '.cfg' -and
            $_.FullName -notmatch '\\(intel-nr-backups|intel-nr-universal-backup|intel-nr-legacy-cleanup-backup[^\\]*|D3D12_Optiscaler|nr-intel|reshade-shaders|Licenses|_backup_[^\\]*)\\'
        })
    $rootQuick = if ($scanRoot -ne $exeDir) {
        @(Get-ChildItem -LiteralPath $scanRoot -Depth 1 -ErrorAction SilentlyContinue)
    } else { @() }

    $modResidueFiles = if ($Compat.mod_residue_files) { @($Compat.mod_residue_files) } else { @('OptiScaler.ini', 'OptiScaler.dll', 'fakenvapi.dll', 'dlssg_to_fsr3_amd_is_better.dll', 'nrvk_bridge.dll', 'intel-nr-install.json', 'intel-nr-universal-install.txt', 'OptiReshadeFeeder.ini') }
    $hasModResidue = $false
    foreach ($mf in $modResidueFiles) {
        if ($mf -and (Test-Path -LiteralPath (Join-Path $exeDir $mf) -PathType Leaf)) {
            $hasModResidue = $true
            break
        }
    }

    $modBundledSet = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    $modBundledList = if ($Compat.mod_bundled_upscaler_dlls) { @($Compat.mod_bundled_upscaler_dlls) } else { @('nvngx_dlss.dll', 'libxess.dll', 'libxess_dx11.dll', 'libxess_fg.dll', 'igxess.dll', 'amd_fidelityfx_dx12.dll', 'amd_fidelityfx_vk.dll', 'amd_fidelityfx_upscaler_dx12.dll', 'amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_denoiser_dx12.dll', 'amd_fidelityfx_framegeneration_dx12.dll') }
    foreach ($mb in $modBundledList) {
        if ($mb) { $null = $modBundledSet.Add($mb) }
    }

    $allDllNames = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    $nativeUpscalerDlls = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    foreach ($imp in $pe.Imports) {
        $null = $allDllNames.Add($imp)
        $null = $nativeUpscalerDlls.Add($imp)
    }
    foreach ($f in $nearFiles) {
        if ($f.Extension -eq '.dll' -and $f.Name -notmatch '^(dxgi|d3d9|ReShade(32|64)|vulkan-1)\.dll$') {
            $null = $allDllNames.Add($f.Name)
            $inSubdir = -not $f.DirectoryName.Equals($exeDir, [StringComparison]::OrdinalIgnoreCase)
            if (-not $hasModResidue -or $inSubdir -or -not $modBundledSet.Contains($f.Name)) {
                $null = $nativeUpscalerDlls.Add($f.Name)
            }
        }
    }

    # Detect graphics APIs via PE imports + bundled API DLLs
    $apis = New-Object System.Collections.Generic.List[string]
    $impSet = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    foreach ($imp in $pe.Imports) { $null = $impSet.Add($imp) }

    if ($impSet.Contains('d3d12.dll') -or $impSet.Contains('d3d12core.dll')) { $apis.Add('DX12') }
    if ($impSet.Contains('vulkan-1.dll')) { $apis.Add('Vulkan') }
    if ($impSet.Contains('d3d11.dll')) { $apis.Add('DX11') }
    if ($impSet.Contains('d3d10.dll') -or $impSet.Contains('d3d10_1.dll')) { $apis.Add('DX10') }
    if ($impSet.Contains('d3d9.dll')) { $apis.Add('DX9') }
    if ($impSet.Contains('opengl32.dll')) { $apis.Add('OpenGL') }
    if (-not $apis.Count) {
        if ($allDllNames.Contains('D3D12Core.dll') -or $nativeUpscalerDlls.Contains('amd_fidelityfx_dx12.dll')) { $apis.Add('DX12') }
        if ($nativeUpscalerDlls.Contains('amd_fidelityfx_vk.dll')) { $apis.Add('Vulkan') }
    }
    if (-not $apis.Count -and $impSet.Contains('dxgi.dll')) { $apis.Add('DX11/DX12') }
    $apiText = if ($apis.Count) { ($apis -join '/') + " (${bits}位)" } else { "未知 (${bits}位)" }

    # Detect native upscalers (for OptiScaler Route 1 compatibility)
    $upscalers = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    foreach ($u in $Compat.upscaler_dlls) {
        if ($nativeUpscalerDlls.Contains($u.pattern)) { $null = $upscalers.Add($u.label) }
    }
    $upscalerText = if ($upscalers.Count) { ($upscalers -join '+') } else { '无' }

    # Detect anti-cheat
    $acHits = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    foreach ($item in ($nearFiles + $rootQuick)) {
        foreach ($pat in $Compat.anti_cheat_patterns) {
            if ($item.Name -like "*$pat*") { $null = $acHits.Add($pat) }
        }
    }
    $hasAc = ($acHits.Count -gt 0)
    $acText = if ($hasAc) { ($acHits -join ', ') } else { '未检出' }

    $isVideo = $false
    foreach ($vp in $Compat.video_players) {
        if ($exeLeaf -ieq $vp) { $isVideo = $true; break }
    }

    # Check current install status
    $installState = '未安装'
    $installedRoute = ''
    $manifest = Join-Path $exeDir 'intel-nr-universal-install.txt'
    $stateFile = Join-Path $exeDir 'intel-nr-install.json'
    if (Test-Path -LiteralPath $manifest -PathType Leaf) {
        $installState = '已安装'
        if (Test-Path -LiteralPath $stateFile -PathType Leaf) {
            try {
                $st = Get-Content -Raw -LiteralPath $stateFile | ConvertFrom-Json
                if ($st.route) {
                    $installedRoute = [string]$st.route
                    $installState = "已安装 ($installedRoute)"
                }
            } catch { }
        }
    } elseif ($hasModResidue) {
        $installState = '含外部/旧Mod'
    }

    $name = if ($DisplayName) { $DisplayName } else { [IO.Path]::GetFileNameWithoutExtension($fullExe) }
    $exeStem = [IO.Path]::GetFileNameWithoutExtension($fullExe)
    $lookupKeys = New-Object System.Collections.Generic.List[string]
    foreach ($k in @(Get-GameLookupKeys $name)) { $lookupKeys.Add([string]$k) }
    if ($name -notmatch '(?i)\b(bonus content|soundtrack|artbook|sdk|modkit|dedicated server)\b') {
        foreach ($k in @(Get-GameLookupKeys $exeStem)) {
            $sk = [string]$k
            if ($lookupKeys -notcontains $sk) { $lookupKeys.Add($sk) }
        }
    }

    $optiEntry = $null
    $rsEntry = $null
    if ($OfficialCache) {
        foreach ($k in $lookupKeys) {
            if (-not $optiEntry -and $OfficialCache.OptiScaler.ContainsKey($k)) { $optiEntry = $OfficialCache.OptiScaler[$k] }
            if (-not $rsEntry -and $OfficialCache.ReShade.ContainsKey($k)) { $rsEntry = $OfficialCache.ReShade[$k] }
        }
    }

    if ($rsEntry -and $rsEntry.avoid) {
        $null = $acHits.Add("ReShade官网:$($rsEntry.status)")
    }
    if ($optiEntry -and $optiEntry.has_ac) {
        $null = $acHits.Add('OptiScaler官网:反作弊拦截')
    }
    $hasAc = ($acHits.Count -gt 0)
    $acText = if ($hasAc) { ($acHits -join ', ') } else { '未检出' }

    # Apply OptiScaler & ReShade official docs + anti-residue local detection
    $recRoute = 'reshade'
    $reason = '默认 ReShade 注入转发至 OptiHost'
    $apiSuggestedRoute = 'capture'
    if ($apis.Contains('Vulkan') -and -not $apis.Contains('DX12')) { $apiSuggestedRoute = 'vulkan' }
    elseif ($apis.Contains('DX9') -and -not $apis.Contains('DX12') -and -not $apis.Contains('DX11') -and -not $apis.Contains('DX10')) { $apiSuggestedRoute = 'dx9' }
    elseif ($apis.Contains('DX12') -or $apis.Contains('DX11') -or $apis.Contains('DX10') -or $apis.Contains('DX11/DX12')) { $apiSuggestedRoute = 'reshade' }
    elseif ($rsEntry -and $rsEntry.api) {
        if ($rsEntry.api -match 'Direct3D 9') { $apiSuggestedRoute = 'dx9' }
        elseif ($rsEntry.api -match 'Vulkan') { $apiSuggestedRoute = 'vulkan' }
        elseif ($rsEntry.api -match 'Direct3D 10|Direct3D 11|Direct3D 12') { $apiSuggestedRoute = 'reshade' }
    }

    if ($hasAc) {
        $recRoute = 'capture'
        $reason = "高风险 ($acText)！推荐外部捕获（零注入防封；可手动改路线强装）"
    } elseif ($isVideo) {
        $recRoute = 'reshade'
        $reason = '视频播放器首选 ReShade（1:1 节奏 + HDR10 PQ）'
    } elseif ($optiEntry -and $optiEntry.status -eq 'ok' -and $bits -eq 64) {
        $recRoute = 'optiscaler'
        if ($optiEntry.inputs) {
            if ($upscalerText -eq '无') { $upscalerText = "$($optiEntry.inputs) (官网)" }
            $reason = "[OptiScaler官网 ✅] 原生支持 $($optiEntry.inputs)"
        } else {
            $reason = '[OptiScaler官网 ✅] 已收录兼容'
        }
        if ($optiEntry.note) { $reason += " | $($optiEntry.note)" }
    } elseif ($optiEntry -and $optiEntry.status -eq 'no') {
        if ($rsEntry -and -not $rsEntry.avoid -and $rsEntry.status -in 'Perfect', 'Good') {
            $recRoute = $apiSuggestedRoute
            $reason = "[OptiScaler官网 ❌ -> ReShade官网 $($rsEntry.status)] $($optiEntry.note)"
        } else {
            $recRoute = 'capture'
            $reason = "[OptiScaler官网 ❌] $($optiEntry.note)"
        }
    } elseif ($bits -eq 64 -and ($apis.Contains('DX12') -or $apis.Contains('DX11/DX12')) -and $upscalers.Count -gt 0) {
        $recRoute = 'optiscaler'
        $reason = "[官网未收录·本地原生检测] 64位 DX12 自带 $upscalerText，兼容原生 OptiScaler"
    } elseif ($rsEntry) {
        if ($rsEntry.status -in 'Bad', 'Unplayable') {
            $recRoute = 'capture'
            $reason = "[ReShade官网: $($rsEntry.status)] 推荐外部捕获（OBS/WGC）"
        } else {
            $recRoute = $apiSuggestedRoute
            $reason = "[ReShade官网: $($rsEntry.status) / $($rsEntry.api)] 推荐 $recRoute"
        }
        if ($rsEntry.note) { $reason += " | $($rsEntry.note)" }
    } elseif ($apis.Contains('Vulkan') -and -not $apis.Contains('DX12')) {
        $recRoute = 'vulkan'
        $reason = '[OptiScaler未收录·ReShade官方API规则] 原生 Vulkan，推荐 ReShade Vulkan Layer'
    } elseif ($apis.Contains('DX9') -and -not $apis.Contains('DX12') -and -not $apis.Contains('DX11') -and -not $apis.Contains('DX10')) {
        $recRoute = 'dx9'
        $reason = "[OptiScaler未收录·ReShade官方API规则] DX9 (${bits}位)，推荐 DXVK + Vulkan Layer"
    } elseif ($apis.Contains('DX12') -or $apis.Contains('DX11') -or $apis.Contains('DX10') -or $apis.Contains('DX11/DX12')) {
        $recRoute = 'reshade'
        $prefix = if ($OfficialCache) { '[OptiScaler未收录·ReShade官方API规则]' } else { '[本地防残留检测·未同步官网库]' }
        $reason = "$prefix 无原生超分，推荐 ReShade (${bits}位) -> OptiHost"
    } elseif ($apis.Contains('OpenGL')) {
        $recRoute = 'capture'
        $reason = '[ReShade官方API规则] OpenGL 推荐外部捕获（OBS/WGC + OptiHost）'
    } else {
        $recRoute = 'capture'
        $reason = '未明确图形接口，推荐外部捕获免注入试跑'
    }

    if (-not $hasAc) {
        foreach ($sr in $Compat.special_rules) {
            if ($exeLeaf -ieq $sr.exe) {
                $recRoute = $sr.route
                $reason = $sr.note
                break
            }
        }
    }

    return [pscustomobject]@{
        Name = $name
        Source = $Source
        Bits = $bits
        ApiText = $apiText
        UpscalerText = $upscalerText
        AntiCheatText = $acText
        HasAntiCheat = $hasAc
        IsVideo = $isVideo
        RecommendedRoute = $recRoute
        RecommendReason = $reason
        InstallState = $installState
        InstalledRoute = $installedRoute
        ExePath = $fullExe
        GameDir = $exeDir
    }
}

function Get-SteamLibraryFolders([string]$SteamRoot) {
    $libs = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    $sa = Join-Path $SteamRoot 'steamapps'
    if (Test-Path -LiteralPath $sa -PathType Container) { $null = $libs.Add($sa) }
    $vdf = Join-Path $sa 'libraryfolders.vdf'
    if (Test-Path -LiteralPath $vdf -PathType Leaf) {
        foreach ($line in Get-Content -LiteralPath $vdf -Encoding UTF8 -ErrorAction SilentlyContinue) {
            if ($line -match '^\s*"(?:path|\d+)"\s+"([^"]+)"\s*$') {
                $p = $Matches[1].Replace('\\', '\')
                $libSa = Join-Path $p 'steamapps'
                if (Test-Path -LiteralPath $libSa -PathType Container) { $null = $libs.Add($libSa) }
            }
        }
    }
    return @($libs)
}

function Scan-InstalledTargets([string]$PackageRoot, [string[]]$CustomPaths = @()) {
    $compat = Load-CompatRules $PackageRoot
    $officialCache = Load-OfficialCompatCache $PackageRoot
    $results = New-Object System.Collections.Generic.List[object]
    $seenExe = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)

    $addCandidate = {
        param([string]$exe, [string]$title, [string]$src, [string]$rootDir)
        if (-not $exe -or -not (Test-Path -LiteralPath $exe -PathType Leaf)) { return }
        $norm = (Resolve-Path -LiteralPath $exe).Path
        if (-not $seenExe.Add($norm)) { return }
        $results.Add((Analyze-TargetProgram -ExePath $norm -DisplayName $title -Source $src -Compat $compat -RootOverride $rootDir -OfficialCache $officialCache))
    }

    # 1. Steam libraries
    $steamRoots = New-Object System.Collections.Generic.HashSet[string]([StringComparer]::OrdinalIgnoreCase)
    foreach ($regPath in @(
        'Registry::HKEY_CURRENT_USER\Software\Valve\Steam',
        'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\Valve\Steam',
        'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\Valve\Steam'
    )) {
        try {
            $props = Get-ItemProperty -LiteralPath $regPath -ErrorAction Stop
            foreach ($propName in @('SteamPath', 'InstallPath')) {
                $val = $props.$propName
                if ($val -and (Test-Path -LiteralPath $val -PathType Container)) { $null = $steamRoots.Add($val.Replace('/', '\')) }
            }
        } catch { }
    }
    foreach ($sr in $steamRoots) {
        foreach ($lib in Get-SteamLibraryFolders $sr) {
            foreach ($acf in Get-ChildItem -LiteralPath $lib -Filter 'appmanifest_*.acf' -File -ErrorAction SilentlyContinue) {
                $raw = Get-Content -Raw -LiteralPath $acf.FullName -Encoding UTF8 -ErrorAction SilentlyContinue
                if (-not $raw) { continue }
                $appid = if ($raw -match '"appid"\s+"(\d+)"') { $Matches[1] } else { '' }
                if ($appid -in @('228980', '1070560', '1391110', '1493710', '1628350', '1826330')) { continue } # Steamworks Common Redist / Proton
                $name = if ($raw -match '"name"\s+"([^"]+)"') { $Matches[1] } else { '' }
                $dir = if ($raw -match '"installdir"\s+"([^"]+)"') { $Matches[1] } else { '' }
                if (-not $dir) { continue }
                $gameRoot = Join-Path $lib (Join-Path 'common' $dir)
                $exe = Find-GameMainExe -RootDir $gameRoot -PreferredRel '' -Compat $compat
                if ($exe) { & $addCandidate $exe $name 'Steam' $gameRoot }
            }
        }
    }

    # 2. Epic Games manifests
    if ($env:ProgramData) {
        $epicDir = Join-Path $env:ProgramData 'Epic\EpicGamesLauncher\Data\Manifests'
        if (Test-Path -LiteralPath $epicDir -PathType Container) {
            foreach ($item in Get-ChildItem -LiteralPath $epicDir -Filter '*.item' -File -ErrorAction SilentlyContinue) {
                try {
                    $m = Get-Content -Raw -LiteralPath $item.FullName -Encoding UTF8 | ConvertFrom-Json
                    if ($m.InstallLocation -and (Test-Path -LiteralPath $m.InstallLocation -PathType Container)) {
                        $exe = Find-GameMainExe -RootDir $m.InstallLocation -PreferredRel $m.LaunchExecutable -Compat $compat
                        if ($exe) { & $addCandidate $exe $m.DisplayName 'Epic' $m.InstallLocation }
                    }
                } catch { }
            }
        }
    }

    # 3. GOG Galaxy registry entries
    try {
        $gogRoot = 'Registry::HKEY_LOCAL_MACHINE\SOFTWARE\WOW6432Node\GOG.com\Games'
        if (Test-Path -LiteralPath $gogRoot) {
            foreach ($k in Get-ChildItem -LiteralPath $gogRoot -ErrorAction SilentlyContinue) {
                $p = Get-ItemProperty -LiteralPath $k.PSPath -ErrorAction SilentlyContinue
                if ($p.path -and (Test-Path -LiteralPath $p.path -PathType Container)) {
                    $exe = if ($p.exe -and (Test-Path -LiteralPath $p.exe -PathType Leaf)) { $p.exe } else { Find-GameMainExe -RootDir $p.path -PreferredRel '' -Compat $compat }
                    if ($exe) { & $addCandidate $exe $p.gameName 'GOG' $p.path }
                }
            }
        }
    } catch { }

    # 4. Known local video players (ReShade Route 2 preferred)
    $playerCandidates = New-Object System.Collections.Generic.List[string]
    foreach ($base in @($env:ProgramFiles, ${env:ProgramFiles(x86)}, $env:LOCALAPPDATA)) {
        if (-not $base) { continue }
        foreach ($rel in @(
            'MPC-HC\mpc-hc64.exe', 'MPC-HC\mpc-hc.exe',
            'DAUM\PotPlayer\PotPlayerMini64.exe', 'DAUM\PotPlayer\PotPlayerMini.exe',
            'PotPlayer\PotPlayerMini64.exe', 'mpv\mpv.exe'
        )) {
            $playerCandidates.Add((Join-Path $base $rel))
        }
    }
    foreach ($pname in $compat.video_players) {
        foreach ($hive in @('HKEY_LOCAL_MACHINE', 'HKEY_CURRENT_USER')) {
            $appKey = "Registry::$hive\SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\$pname"
            try {
                if (Test-Path -LiteralPath $appKey) {
                    $val = (Get-ItemProperty -LiteralPath $appKey -ErrorAction Stop).'(default)'
                    if ($val) {
                        $rawPath = [string]$val
                        if ($rawPath -match '^\s*"([^"]+)"') { $rawPath = $Matches[1] }
                        else { $rawPath = $rawPath.Trim().Trim('"').Trim() }
                        if (-not [string]::IsNullOrWhiteSpace($rawPath)) { $playerCandidates.Add($rawPath) }
                    }
                }
            } catch { }
        }
    }
    foreach ($pc in $playerCandidates) {
        try {
            if (Test-Path -LiteralPath $pc -PathType Leaf) {
                $label = [IO.Path]::GetFileNameWithoutExtension($pc)
                & $addCandidate $pc "$label (播放器)" '本地播放器' (Split-Path -Parent $pc)
            }
        } catch { }
    }

    # 5. User-added custom paths
    foreach ($cp in $CustomPaths) {
        if (-not $cp) { continue }
        if (Test-Path -LiteralPath $cp -PathType Leaf) {
            & $addCandidate $cp '' '手动添加' (Split-Path -Parent $cp)
        } elseif (Test-Path -LiteralPath $cp -PathType Container) {
            $exe = Find-GameMainExe -RootDir $cp -PreferredRel '' -Compat $compat
            if ($exe) { & $addCandidate $exe (Split-Path -Leaf $cp) '手动添加' $cp }
        }
    }

    return @($results | Sort-Object @{ Expression = { $_.InstallState -like '已安装*' }; Descending = $true }, Source, Name)
}


function Resolve-NrBackendProfile(
    [string]$PackageRoot,
    [ValidateSet('auto', 'default', 'b390')][string]$Preference = 'auto',
    [object[]]$Adapters
) {
    if ($Preference -eq 'default') { return 'default' }
    foreach ($profile in 'full', 'small') {
        foreach ($name in 'ptl.zebin', 'nrvk_bridge.dll') {
            if (-not (Test-Path -LiteralPath (Join-Path $PackageRoot "nr-intel\b390\$profile\$name") -PathType Leaf)) {
                if ($Preference -eq 'b390') { Write-Warning 'B390 payload is incomplete. Using the standard NR backend.' }
                return 'default'
            }
        }
    }
    if ($Preference -eq 'b390') { return 'b390' }
    if (-not $PSBoundParameters.ContainsKey('Adapters')) {
        try { $Adapters = @(Get-CimInstance Win32_VideoController -ErrorAction Stop) }
        catch { return 'default' }
    }
    $intel = @($Adapters | Where-Object { $_.ConfigManagerErrorCode -eq 0 -and $_.PNPDeviceID -match '^PCI\\VEN_8086&DEV_' })
    $b390Id = '^PCI\\VEN_8086&DEV_B080(?:&|$)'
    # With multiple Intel device types, the installer cannot know which adapter the application selects.
    if (($intel.PNPDeviceID -match $b390Id) -and -not ($intel.PNPDeviceID -notmatch $b390Id)) { return 'b390' }
    return 'default'
}
