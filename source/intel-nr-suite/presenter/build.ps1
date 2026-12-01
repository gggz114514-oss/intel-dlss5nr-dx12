$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root
foreach ($dir in @('build', 'bin', 'logs', 'tmp')) {
    New-Item -ItemType Directory -Force -Path (Join-Path $root $dir) | Out-Null
}
$env:TEMP = Join-Path $root 'tmp'
$env:TMP = $env:TEMP

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'VS Build Tools C++ component is missing.' }
$vc = (Get-ChildItem -LiteralPath (Join-Path $vs 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$kit = (Get-ChildItem -LiteralPath (Join-Path $kits 'Include') -Directory | Where-Object {
    Test-Path -LiteralPath (Join-Path $_.FullName 'um\d3d12.h')
} | Sort-Object Name -Descending | Select-Object -First 1).Name
if (!$kit) { throw 'Windows SDK headers are missing.' }

$cl = Join-Path $vc 'bin\Hostx64\x64\cl.exe'
$link = Join-Path $vc 'bin\Hostx64\x64\link.exe'
$dumpbin = Join-Path $vc 'bin\Hostx64\x64\dumpbin.exe'

$optiRoot = Join-Path $root '..\..\v081-candidate\optiscaler-src'
$ffxSdk = Join-Path $root '..\build-deps\ffx-sdk-v2.3.0\Kits\FidelityFX'
$includeDirs = @(
    (Join-Path $vc 'include'),
    (Join-Path $root 'src'),
    (Join-Path $root '..\reshade\src'),
    (Join-Path $root '..\host\include'),
    (Join-Path $root '..\host\include\ffx\include'),
    (Join-Path $root '..\capture\include'),
    (Join-Path $ffxSdk 'api\include'),
    (Join-Path $ffxSdk 'api\internal'),
    (Join-Path $ffxSdk 'backend\dx12'),
    (Join-Path $ffxSdk 'framegeneration\fsr3\include'),
    (Join-Path $root 'third_party\imgui'),
    (Join-Path $optiRoot 'OptiScaler\dlssnr\backend\intel'),
    (Join-Path $optiRoot 'external\xess\inc')
)
foreach ($part in @('ucrt', 'um', 'shared', 'winrt')) {
    $includeDirs += Join-Path $kits "Include\$kit\$part"
}
$includes = $includeDirs | ForEach-Object { '/I' + [IO.Path]::GetFullPath($_) }
$common = @('/nologo', '/c', '/std:c++20', '/O2', '/MT', '/EHsc', '/utf-8',
    '/DNDEBUG', '/D_WINDOWS') + $includes

$buildLog = Join-Path $root 'logs\build.log'
"MSVC $vc`nWindows SDK $kit" | Set-Content -LiteralPath $buildLog

$imguiDir = Join-Path $root 'third_party\imgui'
$imguiSources = @(
    'imgui.cpp', 'imgui_draw.cpp', 'imgui_tables.cpp', 'imgui_widgets.cpp',
    'imgui_impl_win32.cpp', 'imgui_impl_dx12.cpp'
)
$objs = @()
foreach ($srcName in $imguiSources) {
    $srcPath = Join-Path $imguiDir $srcName
    $objPath = Join-Path $root ('build\' + [IO.Path]::GetFileNameWithoutExtension($srcName) + '.obj')
    if (-not (Test-Path -LiteralPath $objPath) -or (Get-Item $objPath).LastWriteTimeUtc -lt (Get-Item $srcPath).LastWriteTimeUtc) {
        $argsList = $common + @(('/Fo' + $objPath), [IO.Path]::GetFullPath($srcPath))
        & $cl @argsList 2>&1 | Tee-Object -FilePath $buildLog -Append
        if ($LASTEXITCODE) { throw "ImGui compile failed: $srcName ($LASTEXITCODE)" }
    }
    $objs += $objPath
}

$presenterSources = @(
    'src\intel_nr_presenter.cpp',
    'src\hotkey_manager.cpp',
    'src\window_capture.cpp',
    'src\presenter_cursor.cpp',
    'src\screenshot.cpp',
    '..\guidance\src\amd_guidance.cpp',
    'src\upscaler_vsr.cpp',
    'src\upscaler_xess.cpp',
    'src\upscaler_fsr.cpp'
)
foreach ($relSrc in $presenterSources) {
    $srcPath = Join-Path $root $relSrc
    $objPath = Join-Path $root ('build\' + [IO.Path]::GetFileNameWithoutExtension($relSrc) + '.obj')
    $argsList = $common + @(('/Fo' + $objPath), [IO.Path]::GetFullPath($srcPath))
    & $cl @argsList 2>&1 | Tee-Object -FilePath $buildLog -Append
    if ($LASTEXITCODE) { throw "Presenter compile failed: $relSrc ($LASTEXITCODE)" }
    $objs += $objPath
}

foreach ($sdkObject in @('ffx_assert', 'ffx_message', 'ffx_object_management', 'ffx_backends_dx12',
        'ffx_dx12', 'ffx_opticalflow', 'ffx_opticalflow_shaderblobs')) {
    $objs += Join-Path $root "..\build-deps\optical-flow-objects\$sdkObject.obj"
}

$libDirs = @(
    (Join-Path $vc 'lib\x64'),
    (Join-Path $kits "Lib\$kit\ucrt\x64"),
    (Join-Path $kits "Lib\$kit\um\x64")
) | ForEach-Object { '/LIBPATH:' + $_ }

$outExe = Join-Path $root 'bin\intel_nr_presenter.exe'
$libs = @('user32.lib', 'gdi32.lib', 'dwmapi.lib', 'shell32.lib', 'advapi32.lib',
    'd3d12.lib', 'dxguid.lib', 'delayimp.lib',
    (Join-Path $root '..\capture\build\capture.lib'))
$linkArgs = @('/nologo', '/SUBSYSTEM:WINDOWS', '/MACHINE:X64', '/DYNAMICBASE', '/NXCOMPAT',
    '/OPT:REF', '/OPT:ICF', '/DELAYLOAD:d3d12.dll', ('/OUT:' + $outExe)) + $libDirs + $objs + $libs
& $link @linkArgs 2>&1 | Tee-Object -FilePath $buildLog -Append
if ($LASTEXITCODE) { throw "Presenter link failed ($LASTEXITCODE)" }

& $dumpbin /dependents /imports $outExe | Set-Content -LiteralPath (Join-Path $root 'logs\intel_nr_presenter-imports.txt')
Get-FileHash -Algorithm SHA256 -LiteralPath $outExe | Format-Table -AutoSize | Out-String | Set-Content -LiteralPath (Join-Path $root 'logs\sha256.txt')
Write-Output "Built intel_nr_presenter.exe cleanly. Log: $buildLog"
