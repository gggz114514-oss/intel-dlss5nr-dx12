param(
    [string[]]$CaptureSources = @(),
    [string[]]$GuidanceSources = @(),
    [string[]]$VsrSources = @(),
    [string[]]$ModuleIncludeDirs = @(),
    [string[]]$ExtraObjects = @()
)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root
foreach ($dir in @('build','bin','logs','tmp')) {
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
$includeDirs = @((Join-Path $vc 'include'),(Join-Path $root 'include'),
    (Join-Path $root 'include\ffx\include'),(Join-Path $root 'include\ngx'),
    (Join-Path $root '..\reshade\src'),
    (Join-Path $root '..\..\v081-candidate\optiscaler-src\external\vulkan\include'),
    (Join-Path $root '..\..\b390-testkit-build\kit\src\include'))
foreach ($part in @('ucrt','um','shared','winrt','cppwinrt')) {
    $includeDirs += Join-Path $kits "Include\$kit\$part"
}
$includeDirs += $ModuleIncludeDirs
$includes = $includeDirs | ForEach-Object { '/I' + [IO.Path]::GetFullPath($_) }
$common = @('/nologo','/c','/std:c++20','/O2','/MT','/EHsc','/utf-8','/W4','/permissive-',
    '/DUNICODE','/D_UNICODE','/DWIN32_LEAN_AND_MEAN','/DNOMINMAX','/DNDEBUG','/D_WINDOWS',
    '/DWINRT_NO_SOURCE_LOCATION') + $includes
$moduleDefs = @()
if ($CaptureSources.Count) { $moduleDefs += '/DOPTIHOST_HAVE_CAPTURE' }
if ($GuidanceSources.Count) { $moduleDefs += '/DOPTIHOST_HAVE_GUIDANCE' }
if ($VsrSources.Count) { $moduleDefs += '/DOPTIHOST_HAVE_VSR' }
$sources = @((Join-Path $root 'src\main.cpp'),(Join-Path $root 'src\standard_dispatch.cpp'),
    (Join-Path $root 'src\overlay_consumer.cpp'),(Join-Path $root 'src\adapter_capabilities.cpp')) + $CaptureSources + $GuidanceSources + $VsrSources
$hostObjects = @()
$buildLog = Join-Path $root 'logs\build.log'
"MSVC $vc`nWindows SDK $kit`nOptional modules: capture=$($CaptureSources.Count), guidance=$($GuidanceSources.Count), VSR=$($VsrSources.Count)" | Set-Content -LiteralPath $buildLog
$index = 0
foreach ($source in $sources) {
    $obj = Join-Path $root ('build\{0:D2}-{1}.obj' -f $index,[IO.Path]::GetFileNameWithoutExtension($source))
    $compileArgs = $common + $moduleDefs + @(('/Fo'+$obj),[IO.Path]::GetFullPath($source))
    & $cl @compileArgs 2>&1 | Tee-Object -FilePath $buildLog -Append
    if ($LASTEXITCODE) { throw "Compile failed: $source ($LASTEXITCODE)" }
    $hostObjects += $obj
    $index++
}
$libDirs = @((Join-Path $vc 'lib\x64'),(Join-Path $kits "Lib\$kit\ucrt\x64"),
             (Join-Path $kits "Lib\$kit\um\x64")) | ForEach-Object { '/LIBPATH:' + $_ }
$hostExe = Join-Path $root 'bin\OptiHost.exe'
$hostLibs = @('d3d11.lib','d3d12.lib','d3dcompiler.lib','dxguid.lib','dwmapi.lib','shcore.lib',
    'shell32.lib','user32.lib','gdi32.lib','windowsapp.lib','ole32.lib','uuid.lib','winmm.lib',
    'avrt.lib','advapi32.lib','delayimp.lib')
$linkArgs = @('/nologo','/SUBSYSTEM:WINDOWS','/MACHINE:X64','/DYNAMICBASE','/NXCOMPAT','/OPT:REF',
    '/OPT:ICF','/DELAYLOAD:d3d11.dll','/DELAYLOAD:d3d12.dll','/DELAYLOAD:d3dcompiler_47.dll',
    ('/OUT:'+$hostExe)) + $libDirs + $hostObjects + $ExtraObjects + $hostLibs
& $link @linkArgs 2>&1 | Tee-Object -FilePath $buildLog -Append
if ($LASTEXITCODE) { throw "OptiHost link failed ($LASTEXITCODE)" }
$launcherObj = Join-Path $root 'build\launcher.obj'
$compileArgs = $common + @(('/Fo'+$launcherObj),(Join-Path $root 'src\launcher.cpp'))
& $cl @compileArgs 2>&1 | Tee-Object -FilePath $buildLog -Append
if ($LASTEXITCODE) { throw "Launcher compile failed ($LASTEXITCODE)" }
$launcherExe = Join-Path $root 'bin\OptiHostLauncher.exe'
$linkArgs = @('/nologo','/SUBSYSTEM:WINDOWS','/MACHINE:X64','/DYNAMICBASE','/NXCOMPAT','/OPT:REF',
    '/OPT:ICF',('/OUT:'+$launcherExe)) + $libDirs + @($launcherObj,'gdiplus.lib','user32.lib',
    'gdi32.lib','shell32.lib','dwmapi.lib','advapi32.lib','ole32.lib','comdlg32.lib')
& $link @linkArgs 2>&1 | Tee-Object -FilePath $buildLog -Append
if ($LASTEXITCODE) { throw "Launcher link failed ($LASTEXITCODE)" }
& $dumpbin /dependents /imports $hostExe | Set-Content -LiteralPath (Join-Path $root 'logs\OptiHost-imports.txt')
& $dumpbin /dependents /imports $launcherExe | Set-Content -LiteralPath (Join-Path $root 'logs\OptiHostLauncher-imports.txt')
Get-FileHash -Algorithm SHA256 -LiteralPath $hostExe,$launcherExe | Format-Table -AutoSize | Out-String | Set-Content -LiteralPath (Join-Path $root 'logs\sha256.txt')
Write-Output "Built host and launcher. No executable was run. Logs: $buildLog"
