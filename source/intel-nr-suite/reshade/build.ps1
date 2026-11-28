param(
    [string]$ReShadeInclude = '',
    [string]$VulkanInclude = '',
    [string]$MinHookRoot = '',
    [switch]$SkipChecks
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$env:TEMP = Join-Path $root 'tmp'
$env:TMP = $env:TEMP
New-Item -ItemType Directory -Force -Path $env:TEMP | Out-Null
$experiment = Split-Path (Split-Path $root -Parent) -Parent
$workRoot = Split-Path $experiment -Parent
if (!$ReShadeInclude) { $ReShadeInclude = Join-Path $experiment 'reshade-feeder\third_party\reshade\include' }
if (!$VulkanInclude) { $VulkanInclude = Join-Path $experiment 'v081-candidate\optiscaler-src\external\vulkan\include' }
if (!$MinHookRoot) { $MinHookRoot = Join-Path $workRoot 'RESHADE-OPT-INTEL-PROTOTYPE-20261118\third_party\DLSS5-Feeder\external\minhook' }
$imgui = Join-Path $experiment 'reshade-feeder\third_party\imgui'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC x86/x64 tools are required.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvarsall.bat'
$sdkRoot = (Get-ItemProperty 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots').KitsRoot10
$sdk = Get-ChildItem -LiteralPath (Join-Path $sdkRoot 'Include') -Directory |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'um\Windows.h') } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$sdk) { throw 'Windows SDK headers are required.' }
$sdkVersion = $sdk.Name
foreach ($arch in @('x64','x86')) {
    $out = Join-Path $root "out\$arch"
    New-Item -ItemType Directory -Force -Path $out | Out-Null
    $suffix = if ($arch -eq 'x64') { '64' } else { '32' }
    $hde = if ($arch -eq 'x64') { 'hde64.c' } else { 'hde32.c' }
    $includes = @("$root\src", $ReShadeInclude, $imgui, $VulkanInclude, "$MinHookRoot\include",
        "$($sdk.FullName)\ucrt", "$($sdk.FullName)\um", "$($sdk.FullName)\shared", "$($sdk.FullName)\winrt") | ForEach-Object { '/I"' + $_ + '"' }
    $sources = @('intel_nr_overlay.cpp','cross_api_feeder.cpp','vk_queue_watch.cpp') |
        ForEach-Object { '"' + (Join-Path $root "src\$_") + '"' }
    $minhookSources = @('hook.c','buffer.c','trampoline.c',"hde\$hde") |
        ForEach-Object { '"' + (Join-Path $MinHookRoot "src\$_") + '"' }
    $libs = @("$sdkRoot\Lib\$sdkVersion\ucrt\$arch", "$sdkRoot\Lib\$sdkVersion\um\$arch") |
        ForEach-Object { '/LIBPATH:"' + $_ + '"' }
    $commands = @(
        '@echo off',
        "call `"$vcvars`" $arch >nul",
        'if errorlevel 1 exit /b 1',
        ('cl /nologo /O2 /MT /TC /c /DWIN32_LEAN_AND_MEAN /DNOMINMAX ' + ($includes -join ' ') + ' ' + ($minhookSources -join ' ') + " /Fo`"$out\\`""),
        'if errorlevel 1 exit /b 1',
        ('cl /nologo /std:c++17 /O2 /EHsc /MT /LD /utf-8 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DIMGUI_DISABLE_INCLUDE_IMCONFIG_H ' +
            ($includes -join ' ') + ' ' + ($sources -join ' ') + " `"$out\hook.obj`" `"$out\buffer.obj`" `"$out\trampoline.obj`" `"$out\" + ($hde -replace '\.c$','.obj') + "`" /Fo`"$out\\`" /Fe:`"$out\intel_nr_overlay.addon$suffix`" /link /DLL user32.lib dxguid.lib " + ($libs -join ' ')),
        'if errorlevel 1 exit /b 1',
        ('cl /nologo /std:c++17 /O2 /EHsc /MT ' + ($includes -join ' ') + " `"$root\checks\ipc_cpu_check.cpp`" /Fo`"$out\ipc_cpu_check.obj`" /Fe:`"$out\ipc_cpu_check.exe`" /link " + ($libs -join ' ')),
        'if errorlevel 1 exit /b 1',
        "dumpbin /headers `"$out\intel_nr_overlay.addon$suffix`" > `"$out\headers.txt`"",
        "dumpbin /dependents `"$out\intel_nr_overlay.addon$suffix`" > `"$out\dependents.txt`"",
        "dumpbin /exports `"$out\intel_nr_overlay.addon$suffix`" > `"$out\exports.txt`""
    )
    if ($arch -eq 'x64') {
        $hostInclude = Join-Path (Split-Path $root -Parent) 'host\include'
        $commands += 'cl /nologo /std:c++17 /O2 /EHsc /MT /utf-8 /c ' + ($includes -join ' ') + " /I`"$hostInclude`" `"$root\src\intel_vsr.cpp`" /Fo`"$out\intel_vsr.obj`""
        $commands += 'if errorlevel 1 exit /b 1'
    }
    $cmd = Join-Path $out 'build.cmd'
    Set-Content -LiteralPath $cmd -Value ($commands -join "`r`n") -Encoding ascii
    & cmd.exe /d /c $cmd 2>&1 | Tee-Object -FilePath (Join-Path $out 'build.log')
    if ($LASTEXITCODE -ne 0) { throw "$arch build failed ($LASTEXITCODE)." }
}
if (!$SkipChecks) {
    $lines = @()
    foreach ($arch in @('x64','x86')) {
        $lines += & (Join-Path $root "out\$arch\ipc_cpu_check.exe")
        if ($LASTEXITCODE -ne 0) { throw "$arch ABI check failed." }
    }
    $lines += & (Join-Path $root 'out\x86\ipc_cpu_check.exe') --produce (Join-Path $root 'out\x64\ipc_cpu_check.exe')
    if ($LASTEXITCODE -ne 0) { throw 'Cross-bitness CPU IPC failed.' }
    $lines | Tee-Object -FilePath (Join-Path $root 'reports\cpu-ipc-check.txt')
}


