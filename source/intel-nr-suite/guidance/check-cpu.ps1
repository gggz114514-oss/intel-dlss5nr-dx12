$ErrorActionPreference = 'Stop'
$guidanceRoot = $PSScriptRoot
Set-Location -LiteralPath $guidanceRoot
$suiteRoot = Split-Path -Parent $guidanceRoot
$out = Join-Path $guidanceRoot 'out'
$temp = Join-Path $guidanceRoot 'tmp'
New-Item -ItemType Directory -Force -Path $out,$temp | Out-Null
$env:TEMP = $temp
$env:TMP = $temp
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC x64 tools are missing.' }
$vc = (Get-ChildItem -LiteralPath (Join-Path $vs 'VC/Tools/MSVC') -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits/10'
$kit = (Get-ChildItem -LiteralPath (Join-Path $kits 'Include') -Directory | Where-Object {
    Test-Path -LiteralPath (Join-Path $_.FullName 'um/d3d12.h')
} | Sort-Object Name -Descending | Select-Object -First 1).Name
$cl = Join-Path $vc 'bin/Hostx64/x64/cl.exe'
$link = Join-Path $vc 'bin/Hostx64/x64/link.exe'
$dumpbin = Join-Path $vc 'bin/Hostx64/x64/dumpbin.exe'
$sdk = Join-Path $suiteRoot 'build-deps/ffx-sdk-v2.3.0/Kits/FidelityFX'
$includeDirs = @((Join-Path $vc 'include'), (Join-Path $suiteRoot 'host/include'),
    (Join-Path $guidanceRoot 'src'), (Join-Path $sdk 'api/include'),
    (Join-Path $sdk 'api/internal'), (Join-Path $sdk 'backend/dx12'),
    (Join-Path $sdk 'framegeneration/fsr3/include'))
foreach ($part in @('ucrt','um','shared','winrt','cppwinrt')) {
    $includeDirs += Join-Path $kits "Include/$kit/$part"
}
$includes = $includeDirs | ForEach-Object { '/I' + [IO.Path]::GetFullPath($_) }
$argsCommon = @('/nologo','/c','/std:c++20','/O2','/MT','/EHsc','/utf-8','/W4','/permissive-',
    '/DUNICODE','/D_UNICODE','/DWIN32_LEAN_AND_MEAN','/DNOMINMAX','/DNDEBUG','/D_WINDOWS') + $includes
$log = Join-Path $out 'cpu-check.log'
"MSVC $vc`nWindows SDK $kit`nCPU compile/link/shader checks only" | Set-Content -LiteralPath $log
$objects = @()
foreach ($file in @('src/amd_guidance.cpp','tests/cpu_check.cpp')) {
    $object = Join-Path $out ([IO.Path]::GetFileNameWithoutExtension($file) + '.obj')
    $compileArgs = $argsCommon + @(('/Fo'+$object),(Join-Path $guidanceRoot $file))
    & $cl @compileArgs 2>&1 | Tee-Object -FilePath $log -Append
    if ($LASTEXITCODE) { throw "CPU compile failed: $file" }
    $objects += $object
}
$sdkNames = @('ffx_assert','ffx_message','ffx_object_management','ffx_backends_dx12',
    'ffx_dx12','ffx_opticalflow','ffx_opticalflow_shaderblobs')
foreach ($name in $sdkNames) {
    $object = Join-Path $suiteRoot "build-deps/optical-flow-objects/$name.obj"
    if (!(Test-Path -LiteralPath $object)) { throw "Prepared SDK object missing: $name" }
    $objects += $object
}
$libDirs = @((Join-Path $vc 'lib/x64'),(Join-Path $kits "Lib/$kit/ucrt/x64"),
    (Join-Path $kits "Lib/$kit/um/x64")) | ForEach-Object { '/LIBPATH:' + $_ }
$exe = Join-Path $out 'guidance_cpu_check.exe'
$linkArgs = @('/nologo','/SUBSYSTEM:CONSOLE','/MACHINE:X64','/DYNAMICBASE','/NXCOMPAT','/OPT:REF',
    '/OPT:ICF',('/OUT:'+$exe)) + $libDirs + $objects + @('d3d12.lib','d3dcompiler.lib',
    'dxguid.lib','ole32.lib','user32.lib','advapi32.lib')
& $link @linkArgs 2>&1 | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE) { throw 'CPU check link failed.' }
$imports = & $dumpbin /dependents /imports $exe
$imports | Set-Content -LiteralPath (Join-Path $out 'imports.txt')
if ($imports -match '^\s+dxgi\.dll\s*$') { throw 'Unexpected static/delay DXGI dependency.' }
& $exe 2>&1 | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE) { throw 'CPU contract/shader check failed.' }
Write-Output "CPU compile/link/contract/HLSL checks passed. Log: $log"
