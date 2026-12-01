# AMD install.ps1 lines 204-254: local selection -> extract -> validate -> package cache,
# with a temporary copy only when the package cannot be written. No DLL is loaded.
$sources = Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'deps-sources.json') -Encoding UTF8 | ConvertFrom-Json
$modelFiles = Get-Content -Raw -LiteralPath (Join-Path $here 'deps\model-files.json') | ConvertFrom-Json
$imports = @{}
if ($ImportsJson) {
    $inputMap = Get-Content -Raw -LiteralPath $ImportsJson | ConvertFrom-Json
    foreach ($p in $inputMap.PSObject.Properties) { $imports[$p.Name] = [string]$p.Value }
}
if ($Dll) { $imports['nr-weights'] = $Dll }
$temporaryCache = $null

function New-ImportWork {
    $dir = Join-Path $env:TEMP ('nri-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Path $dir | Out-Null
    return $dir
}

function Get-TemporaryCache {
    if (-not $script:temporaryCache) {
        $script:temporaryCache = Join-Path $env:TEMP ('nrc-' + [guid]::NewGuid().ToString('N').Substring(0, 8))
        New-Item -ItemType Directory -Path $script:temporaryCache | Out-Null
    }
    return $script:temporaryCache
}

function Get-Dependency([string]$id) {
    $entry = @($sources.dependencies | Where-Object { $_.id -eq $id })
    if ($entry.Count -ne 1) { throw "Dependency entry missing or duplicated: $id" }
    return $entry[0]
}

function Select-Import($entry) {
    if ($Skip -contains $entry.id) { Say "Skipped $($entry.label)."; return $null }
    if ($imports.ContainsKey($entry.id)) { return $imports[$entry.id].Trim('"') }
    Say ''
    Say "Missing optional component: $($entry.label). $($entry.purpose)"
    if ($entry.url) { Say "Download/release page: $($entry.url)" }
    elseif ($entry.source_note) { Say $entry.source_note }
    if ($entry.supplementary_url) { Say "Additional reference: $($entry.supplementary_url)" }
    if ($NonInteractive) { Say "No import path supplied; only this capability is disabled."; return $null }
    $pick = Read-Host 'I = import local file, O = open download page, Enter = skip'
    if ($pick -ieq 'O' -and $entry.url) {
        Start-Process -FilePath $entry.url -WindowStyle Hidden
        $pick = Read-Host 'I = import local file, Enter = skip'
    }
    if ($pick -ine 'I') { Say "Skipped $($entry.label)."; return $null }
    Add-Type -AssemblyName System.Windows.Forms
    $dialog = New-Object System.Windows.Forms.OpenFileDialog
    $dialog.Title = "Import $($entry.label) (Cancel skips this component)"
    $patterns = '*.dll;*.asi;*.exe;*.zip;*.7z;*.tar.gz;*.fx;*.fxh;*.addon;*.addon64;*.addon32'
    $dialog.Filter = "Local component ($patterns)|$patterns"
    if ($dialog.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) { return $null }
    return $dialog.FileName
}

function Get-ImportPeVersion([string]$path) {
    if (-not $path -or -not (Test-Path -LiteralPath $path -PathType Leaf)) { return $null }
    try {
        $vi = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($path)
        $ver = [version]::new($vi.FileMajorPart, $vi.FileMinorPart, $vi.FileBuildPart, $vi.FilePrivatePart)
        if ($ver -gt ([version]::new(0, 0, 0, 0))) { return $ver }
    } catch {}
    return $null
}

function Test-StandaloneXeSSDll([string]$libxessPath) {
    if (-not $libxessPath -or -not (Test-Path -LiteralPath $libxessPath -PathType Leaf)) { return $false }
    if ((Get-ExeBits $libxessPath) -ne 64) { return $false }
    $ver = Get-ImportPeVersion $libxessPath
    return ($null -ne $ver -and $ver -ge ([version]'1.2.0.0'))
}

function Test-ImportArchive([string]$path) {
    return ($path -like '*.zip' -or $path -like '*.7z' -or $path -like '*.tar.gz')
}

function Expand-Import([string]$path, [string]$work) {
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Import file not found: $path" }
    $path = (Resolve-Path -LiteralPath $path).Path
    if (-not (Test-ImportArchive $path)) { return (Split-Path -Parent $path) }
    $unpacked = Join-Path $work 'unpacked'
    if ($path -like '*.zip') {
        Expand-Archive -LiteralPath $path -DestinationPath $unpacked -Force
        return $unpacked
    }
    $tar = Join-Path $env:SystemRoot 'System32\tar.exe'
    $manual = 'Extract the archive locally, then import the matching .dll or component file.'
    if (-not (Test-Path -LiteralPath $tar -PathType Leaf)) { throw "System tar.exe is unavailable. $manual" }
    New-Item -ItemType Directory -Path $unpacked | Out-Null
    try {
        & $tar -xf $path -C $unpacked 2>$null | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "tar.exe exited $LASTEXITCODE" }
    } catch {
        throw "System tar.exe could not extract $([IO.Path]::GetFileName($path)). $manual"
    }
    return $unpacked
}

function Test-DependencyCache($entry, [string]$root, [int]$arch) {
    if ($entry.kind -eq 'xess') {
        $mainDll = Join-Path $root 'libxess.dll'
        if (-not (Test-Path -LiteralPath $mainDll -PathType Leaf)) { return $false }
        if ((Get-ExeBits $mainDll) -ne 64) { return $false }
        $isStandalone = Test-StandaloneXeSSDll $mainDll
        $hasSplitSibling = Test-Path -LiteralPath (Join-Path $root 'igxess.dll') -PathType Leaf
        if (-not $isStandalone -or $hasSplitSibling) {
            foreach ($file in $entry.files) {
                $path = Join-Path $root $file.name
                if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
                if ((Get-ExeBits $path) -ne 64) { return $false }
            }
        }
    } else {
        foreach ($file in $entry.files) {
            $name = $file.name.Replace('{bits}', [string]$arch)
            $path = Join-Path $root $name
            if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
            $needBits = if ($file.bits -eq 'target') { $arch } else { [int]$file.bits }
            if ($needBits -and (Get-ExeBits $path) -ne $needBits) { return $false }
            if ($file.sha256 -and (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ine $file.sha256) { return $false }
        }
    }
    $receipt = Join-Path $root 'IMPORT.json'
    if (Test-Path -LiteralPath $receipt -PathType Leaf) {
        $record = Get-Content -Raw -LiteralPath $receipt | ConvertFrom-Json
        foreach ($file in $record.files) {
            $path = Join-Path $root $file.name
            if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { return $false }
            if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ine $file.sha256) { return $false }
        }
    }
    return $true
}

function Copy-ImportFile([string]$src, [string]$root, [string]$name) {
    $out = Join-Path $root $name
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $out) | Out-Null
    Copy-Item -LiteralPath $src -Destination $out -Force
}

function Commit-Import([string]$prepared, [string]$relative, [switch]$ReplaceFiles) {
    $dest = Join-Path $here $relative
    try {
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        if ($ReplaceFiles) {
            foreach ($old in Get-ChildItem -LiteralPath $dest -Force -ErrorAction SilentlyContinue) {
                Remove-Item -LiteralPath $old.FullName -Recurse -Force -ErrorAction SilentlyContinue
            }
        }
        foreach ($item in Get-ChildItem -LiteralPath $prepared) {
            Copy-Item -LiteralPath $item.FullName -Destination $dest -Recurse -Force
        }
        return $dest
    } catch {
        $dest = Join-Path (Get-TemporaryCache) $relative
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        foreach ($item in Get-ChildItem -LiteralPath $prepared) {
            Copy-Item -LiteralPath $item.FullName -Destination $dest -Recurse -Force
        }
        Say "Package cache cannot be written ($($_.Exception.Message)). Using TEMP copy: $dest"
        Say 'This temporary import is removed after installation; a later install may ask again.'
        return $dest
    }
}

function Resolve-Dependency([string]$id, [int]$arch = 64) {
    $entry = Get-Dependency $id
    if ($entry.routes -notcontains $Route) { throw "$id is outside the selected route $Route." }
    if ($Skip -contains $id) { Say "Skipped $($entry.label)."; return $null }
    $relative = $entry.cache.Replace('{bits}', [string]$arch)
    $cached = Join-Path $here $relative
    if (-not $imports.ContainsKey($id) -and (Test-DependencyCache $entry $cached $arch)) {
        Say "Cache hit: $id -> $cached"
        return $cached
    }
    $path = Select-Import $entry
    if (-not $path) { return $null }
    $work = New-ImportWork
    try {
        $root = Expand-Import $path $work
        $isArchive = Test-ImportArchive $path
        if ($entry.kind -eq 'obs') {
            # The toolkit also has an obs-components runtime; anchor the dedicated
            # portable instance on its one obs64.exe before selecting its plugin.
            $obsExe = @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter 'obs64.exe')
            if ($obsExe.Count -ne 1) { throw 'Expected one dedicated portable OBS runtime.' }
            $root = Split-Path -Parent (Split-Path -Parent $obsExe[0].DirectoryName)
        }
        $prepared = Join-Path $work 'prepared'
        New-Item -ItemType Directory -Path $prepared | Out-Null
        if ($entry.kind -eq 'xess') {
            $exact = Join-Path $root 'libxess.dll'
            $xessMain = if (Test-Path -LiteralPath $exact -PathType Leaf) {
                @(Get-Item -LiteralPath $exact | Where-Object { (Get-ExeBits $_.FullName) -eq 64 })
            } else {
                @(Get-ChildItem -LiteralPath $root -Recurse:$isArchive -File -Filter 'libxess.dll' | Where-Object { (Get-ExeBits $_.FullName) -eq 64 })
            }
            if ($xessMain.Count -ne 1) { throw "Expected one libxess.dll (64-bit), found $($xessMain.Count)." }
            $mainSrc = $xessMain[0].FullName
            Copy-ImportFile $mainSrc $prepared 'libxess.dll'
            $isStandalone = Test-StandaloneXeSSDll $mainSrc
            $xessDir = $xessMain[0].DirectoryName
            $hasSplit = Test-Path -LiteralPath (Join-Path $xessDir 'igxess.dll') -PathType Leaf
            if (-not $isStandalone -or $hasSplit) {
                foreach ($compName in @('igxess.dll', 'XeFX.dll', 'XeFX_Loader.dll')) {
                    $cExact = Join-Path $xessDir $compName
                    $cFound = if (Test-Path -LiteralPath $cExact -PathType Leaf) {
                        @(Get-Item -LiteralPath $cExact | Where-Object { (Get-ExeBits $_.FullName) -eq 64 })
                    } else {
                        @(Get-ChildItem -LiteralPath $root -Recurse:$isArchive -File -Filter $compName | Where-Object { (Get-ExeBits $_.FullName) -eq 64 })
                    }
                    if ($cFound.Count -ne 1) { throw "Legacy split XeSS requires $compName (64-bit), found $($cFound.Count). Use a standalone XeSS 2.0+ libxess.dll or complete 4-file XeSS package." }
                    Copy-ImportFile $cFound[0].FullName $prepared $compName
                }
            } else {
                $verStr = (Get-ImportPeVersion $mainSrc).ToString()
                Say "Detected standalone XeSS runtime (libxess.dll v$verStr)."
            }
        } else {
            foreach ($file in $entry.files) {
                $name = $file.name.Replace('{bits}', [string]$arch)
                $leaf = Split-Path -Leaf $name
                $needBits = if ($file.bits -eq 'target') { $arch } else { [int]$file.bits }
                $exact = Join-Path $root $name
                $found = if (Test-Path -LiteralPath $exact -PathType Leaf) {
                    @(Get-Item -LiteralPath $exact | Where-Object { (-not $needBits) -or (Get-ExeBits $_.FullName) -eq $needBits })
                } else {
                    @(Get-ChildItem -LiteralPath $root -Recurse:$isArchive -File -Filter $leaf | Where-Object { (-not $needBits) -or (Get-ExeBits $_.FullName) -eq $needBits })
                }
                if ($found.Count -ne 1) { throw "Expected one $name ($needBits-bit if PE), found $($found.Count). Select the matching archive or an extracted component file." }
                Copy-ImportFile $found[0].FullName $prepared $name
                if ($id -eq 're-upscaler-base' -and $leaf -ieq 'PDPerfPlugin.dll') {
                    $ver = Get-ImportPeVersion $found[0].FullName
                    if ($ver -and $ver -ge [version]'1.2.0.0') {
                        Say "WARNING: PDPerfPlugin.dll v$ver >= 1.2.0 detected; REFramework pd-upscaler commonly requires v1.1.2 to avoid 'Backend is not loaded'."
                    }
                    $dlss = Join-Path $found[0].DirectoryName 'nvngx_dlss.dll'
                    if ((Get-ExeBits $dlss) -ne 64 -and $isArchive) {
                        $siblings = @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter 'nvngx_dlss.dll' |
                            Where-Object { (Get-ExeBits $_.FullName) -eq 64 })
                        if ($siblings.Count -eq 1) { $dlss = $siblings[0].FullName }
                    }
                    if ((Get-ExeBits $dlss) -eq 64) { Copy-ImportFile $dlss $prepared 'nvngx_dlss.dll' }
                }
                if ($id -eq 'fsr4-xmx' -and $leaf -ieq 'amd_fidelityfx_upscaler_dx12.dll') {
                    $fsrDir = $found[0].DirectoryName
                    foreach ($sibName in @('fsr-original.dll', 'nvngx_dlss.dll')) {
                        $sibCand = Join-Path $fsrDir $sibName
                        if (-not (Test-Path -LiteralPath $sibCand -PathType Leaf) -and $isArchive) {
                            $sibHit = @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter $sibName | Where-Object { (Get-ExeBits $_.FullName) -eq 64 })
                            if ($sibHit.Count -eq 1) { $sibCand = $sibHit[0].FullName }
                        }
                        if ((Test-Path -LiteralPath $sibCand -PathType Leaf) -and (Get-ExeBits $sibCand) -eq 64) {
                            Copy-ImportFile $sibCand $prepared $sibName
                        }
                    }
                }
                if ($id -eq 'fakenvapi' -and $leaf -ieq 'fakenvapi.dll') {
                    $nvDir = $found[0].DirectoryName
                    $iniCand = Join-Path $nvDir 'fakenvapi.ini'
                    if (-not (Test-Path -LiteralPath $iniCand -PathType Leaf) -and $isArchive) {
                        $iniHit = @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter 'fakenvapi.ini')
                        if ($iniHit.Count -eq 1) { $iniCand = $iniHit[0].FullName }
                    }
                    if (Test-Path -LiteralPath $iniCand -PathType Leaf) {
                        Copy-ImportFile $iniCand $prepared 'fakenvapi.ini'
                    }
                }
            }
        }
        if ($entry.kind -eq 'shaders') {
            $anchor = @(Get-ChildItem -LiteralPath $root -Recurse:$isArchive -File -Filter $entry.anchor)
            if ($anchor.Count -ne 1) { throw "Expected one shader root ($($entry.anchor))." }
            $shaderRoot = $anchor[0].DirectoryName
            foreach ($f in Get-ChildItem -LiteralPath $shaderRoot -Recurse -File | Where-Object { $_.Name -eq $entry.anchor -or $_.Extension -in '.fxh', '.png', '.dds' }) {
                $rel = $f.FullName.Substring($shaderRoot.Length + 1)
                Copy-ImportFile $f.FullName $prepared $rel
            }
        } elseif ($entry.kind -eq 'obs') {
            # Preserve the dedicated portable OBS runtime, plugins, and resources as one unit.
            $obs = @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter 'obs64.exe')
            if ($obs.Count -ne 1) { throw 'Expected one dedicated portable OBS runtime.' }
            $runtime = Split-Path -Parent (Split-Path -Parent $obs[0].DirectoryName)
            if (-not (Test-Path -LiteralPath (Join-Path $runtime 'data') -PathType Container)) { throw 'OBS runtime data directory is missing.' }
            foreach ($n in @('bin', 'data', 'obs-plugins')) {
                Copy-Item -LiteralPath (Join-Path $runtime $n) -Destination $prepared -Recurse -Force
            }
        } elseif ($entry.kind -eq 'player') {
            $playerExe = @(Get-ChildItem -LiteralPath $root -Recurse:$isArchive -File -Filter 'mpc-hc64.exe' | Where-Object { (Get-ExeBits $_.FullName) -eq 64 })
            if ($playerExe.Count -ne 1) { throw 'Expected one x64 mpc-hc64.exe.' }
            $playerDir = $playerExe[0].DirectoryName
            foreach ($item in Get-ChildItem -LiteralPath $playerDir -Force) {
                Copy-Item -LiteralPath $item.FullName -Destination $prepared -Recurse -Force
            }
        }
        if (-not (Test-DependencyCache $entry $prepared $arch)) { throw 'Imported component validation failed.' }
        $receipt = [ordered]@{ dependency = $id; source_file = [IO.Path]::GetFileName($path); source_sha256 = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash; files = @() }
        foreach ($f in Get-ChildItem -LiteralPath $prepared -Recurse -File) {
            $receipt.files += @{ name = $f.FullName.Substring($prepared.Length + 1); sha256 = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash }
        }
        $receipt | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $prepared 'IMPORT.json') -Encoding UTF8
        $replaceFlag = ($entry.kind -eq 'xess' -or $id -eq 're-upscaler-base')
        $cached = Commit-Import $prepared $relative -ReplaceFiles:$replaceFlag
        Say "Imported and cached $id -> $cached"
        return $cached
    } catch {
        Say "$($entry.label) disabled: $($_.Exception.Message)"
        return $null
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}

function Test-Model([string]$root, [string]$profile) {
    $dir = Join-Path $root $profile
    foreach ($name in @('manifest\port_network_manifest.json', 'manifest\port_network_runtime.txt', 'manifest\engine_matrices.tsv', 'manifest\engine_pools.tsv', 'bmg.zebin')) {
        if (-not (Test-Path -LiteralPath (Join-Path $dir $name) -PathType Leaf)) { return $false }
    }
    if ($profile -eq 'small' -and -not (Test-Path -LiteralPath (Join-Path $dir 'nrvk_bridge.dll') -PathType Leaf)) { return $false }
    # Frozen Full JSON retains 22 historical references not emitted by the
    # extractor. Its own 150/70 expected tables are the cache authority.
    $cold = @($modelFiles.$profile)
    if (-not $cold.Count) { return $false }
    foreach ($item in $cold) {
        $file = Join-Path (Join-Path $dir 'assets\cold') $item.name
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { return $false }
        if ((Get-Item -LiteralPath $file).Length -ne $item.bytes) { return $false }
        if ((Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash -ine $item.sha256) { return $false }
    }
    return $true
}

function Resolve-Models {
    if ($Skip -contains 'nr-weights' -or $OptiScalerVariant -ne 'custom') {
        Say 'Intel NR is disabled (weights skipped or official OptiScaler selected).'
        return $null
    }
    $models = Join-Path $here 'nr-intel'
    if (-not $imports.ContainsKey('nr-weights') -and (Test-Model $models 'full')) {
        Say 'Cache hit: nr-weights (Full; Small enabled only when validated).'
        $smallValid = Test-Model $models 'small'
        $receiptPath = Join-Path $models 'IMPORT.json'
        if (Test-Path -LiteralPath $receiptPath -PathType Leaf) {
            $receipt = Get-Content -Raw -LiteralPath $receiptPath | ConvertFrom-Json
            $smallValid = $smallValid -and $receipt.profile -eq 'both'
        }
        return @{ root = $models; full = $true; small = $smallValid }
    }
    $entry = Get-Dependency 'nr-weights'
    $path = Select-Import $entry
    if (-not $path) { Say 'Intel NR disabled; SR/FG/capture remain independently available.'; return $null }
    $work = New-ImportWork
    try {
        $root = Expand-Import $path $work
        if (Test-ImportArchive $path) {
            $found = @(Get-ChildItem -LiteralPath $root -Recurse -File -Filter 'nvngx_dlssnr.dll')
            if ($found.Count -ne 1) { throw "The archive must contain exactly one nvngx_dlssnr.dll; found $($found.Count)." }
            $src = $found[0].FullName
        } else {
            if ([IO.Path]::GetFileName($path) -ine 'nvngx_dlssnr.dll') { throw 'Select nvngx_dlssnr.dll or an archive containing it.' }
            $src = (Resolve-Path -LiteralPath $path).Path
        }
        $sha = (Get-FileHash -LiteralPath $src -Algorithm SHA256).Hash
        $accepted = @($entry.models | Where-Object { $_.sha256 -ieq $sha })
        if ($accepted.Count -ne 1) { throw "Unsupported nvngx_dlssnr.dll SHA256: $sha" }
        $profile = $accepted[0].profile
        $prepared = Join-Path $work 'prepared'
        $profiles = if ($profile -eq 'both') { @('full', 'small') } else { @('full') }
        foreach ($p in $profiles) {
            $template = Join-Path $models $p
            $out = Join-Path $prepared $p
            New-Item -ItemType Directory -Force -Path (Join-Path $out 'assets\cold') | Out-Null
            Copy-Item -LiteralPath (Join-Path $template 'manifest') -Destination $out -Recurse -Force
            Copy-Item -LiteralPath (Join-Path $template 'bmg.zebin') -Destination $out -Force
            if ($p -eq 'small') { Copy-Item -LiteralPath (Join-Path $template 'nrvk_bridge.dll') -Destination $out -Force }
        }
        Say "Offline weight extraction: $($accepted[0].version), --profile $profile. The source DLL is only read, never loaded."
        & (Join-Path $here 'tools\intel_nr_extract.exe') --dll $src --out $prepared --profile $profile | ForEach-Object { Say $_ }
        if ($LASTEXITCODE -ne 0) { throw "Offline extractor exited $LASTEXITCODE." }
        foreach ($p in $profiles) {
            if (-not (Test-Model $prepared $p)) { throw "Extracted $p weights failed frozen extractor SHA256/size validation." }
        }
        @{ source_sha256 = $sha; source_file = [IO.Path]::GetFileName($path); source_archive_sha256 = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash; version = $accepted[0].version; profile = $profile } |
            ConvertTo-Json | Set-Content -LiteralPath (Join-Path $prepared 'IMPORT.json') -Encoding UTF8
        $models = Commit-Import $prepared 'nr-intel'
        Say "Weights cached in $models; later installs reuse them without asking."
        return @{ root = $models; full = $true; small = ($profile -eq 'both') }
    } catch {
        Say "Intel NR disabled: $($_.Exception.Message). SR/FG/capture remain independently available."
        return $null
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force -ErrorAction SilentlyContinue
    }
}
