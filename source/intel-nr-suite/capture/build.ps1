param([switch]$HostPatchCheck)
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
Set-Location -LiteralPath $root
foreach ($dir in @('build','tmp','logs','generated')) { New-Item -ItemType Directory -Force -Path (Join-Path $root $dir) | Out-Null }
$env:TEMP = Join-Path $root 'tmp'
$env:TMP = $env:TEMP
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC C++ build tools are missing.' }
$vc = (Get-ChildItem -LiteralPath (Join-Path $vs 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending | Select-Object -First 1).FullName
$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$kit = (Get-ChildItem -LiteralPath (Join-Path $kits 'Include') -Directory | Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'um\d3d12.h') } | Sort-Object Name -Descending | Select-Object -First 1).Name
$cl = Join-Path $vc 'bin\Hostx64\x64\cl.exe'
$link = Join-Path $vc 'bin\Hostx64\x64\link.exe'
$lib = Join-Path $vc 'bin\Hostx64\x64\lib.exe'
$dumpbin = Join-Path $vc 'bin\Hostx64\x64\dumpbin.exe'
$fxc = Join-Path $kits "bin\$kit\x64\fxc.exe"
$log = Join-Path $root 'logs\build.log'
"MSVC $vc`nWindows SDK $kit`nCPU compile/offline HLSL only; no host/OBS/WGC/GPU execution." | Set-Content -LiteralPath $log
& $fxc /nologo /T cs_5_0 /E main /O3 /Vn g_duplicate_frame_cs /Fh (Join-Path $root 'generated\duplicate_frame_cs.h') (Join-Path $root 'shaders\DuplicateFrameCS.hlsl') 2>&1 | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE) { throw 'Duplicate comparison shader compile failed.' }
$hostRoot = [IO.Path]::GetFullPath((Join-Path $root '..\host'))
$includes = @((Join-Path $vc 'include'), (Join-Path $hostRoot 'include'), (Join-Path $root 'include'), (Join-Path $root 'generated'))
foreach ($part in @('ucrt','um','shared','winrt','cppwinrt')) { $includes += Join-Path $kits "Include\$kit\$part" }
$common = @('/nologo','/c','/std:c++20','/O2','/MT','/EHsc','/utf-8','/W4','/permissive-',
    '/DUNICODE','/D_UNICODE','/DWIN32_LEAN_AND_MEAN','/DNOMINMAX','/DNDEBUG','/D_WINDOWS') + @($includes | ForEach-Object { '/I'+$_ })
$sources = @('obs_capture','obs_configuration','capture_timing','duplicate_filter')
$objects = @()
foreach ($name in $sources) {
    $object = Join-Path $root "build\$name.obj"
    & $cl @common ('/Fo'+$object) (Join-Path $root "src\$name.cpp") 2>&1 | Tee-Object -FilePath $log -Append
    if ($LASTEXITCODE) { throw "Compile failed: $name" }
    $objects += $object
}
$archiveObjects = @($sources | ForEach-Object { "build\$_.obj" })
& $lib /nologo /OUT:build\capture.lib @archiveObjects 2>&1 | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE) { throw 'Capture library archive failed.' }
$testObject = Join-Path $root 'build\capture_contract_test.obj'
& $cl @common ('/Fo'+$testObject) (Join-Path $root 'tests\capture_contract_test.cpp') 2>&1 | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE) { throw 'CPU contract test compile failed.' }
$testExe = Join-Path $root 'build\capture_contract_test.exe'
$libdirs = @((Join-Path $vc 'lib\x64'), (Join-Path $kits "Lib\$kit\ucrt\x64"), (Join-Path $kits "Lib\$kit\um\x64")) | ForEach-Object { '/LIBPATH:'+$_ }
& $link /nologo /SUBSYSTEM:CONSOLE /MACHINE:X64 /DYNAMICBASE /NXCOMPAT /OPT:REF /OPT:ICF ('/OUT:'+$testExe) @libdirs $testObject (Join-Path $root 'build\obs_configuration.obj') user32.lib kernel32.lib 2>&1 | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE) { throw 'CPU contract test link failed.' }
& $testExe 2>&1 | Tee-Object -FilePath $log -Append
if ($LASTEXITCODE) { throw 'CPU contract test failed.' }
& $dumpbin /symbols @objects | Set-Content -LiteralPath (Join-Path $root 'logs\module-symbols.txt')
if (Select-String -LiteralPath (Join-Path $root 'logs\module-symbols.txt') -Pattern '__imp_CreateDXGIFactory') { throw 'Unexpected static DXGI import.' }
if ($HostPatchCheck) {
    & (Join-Path $root 'Prepare-HostPatch.ps1')
    $hostIncludes = @((Join-Path $hostRoot 'src'), (Join-Path $hostRoot 'include\ffx\include'),
        (Join-Path $hostRoot 'include\ngx'), [IO.Path]::GetFullPath((Join-Path $hostRoot '..\reshade\src')))
    $hostCompile = $common + @('/DOPTIHOST_HAVE_CAPTURE','/DWINRT_NO_SOURCE_LOCATION') + @($hostIncludes | ForEach-Object { '/I'+$_ })
    & $cl @hostCompile ('/Fo'+(Join-Path $root 'build\host-capture-check.obj')) (Join-Path $root 'tmp\main.capture.cpp') 2>&1 | Tee-Object -FilePath (Join-Path $root 'logs\host-compile.log')
    if ($LASTEXITCODE) { throw 'Capture host integration clone did not compile.' }
}
Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $root 'build\capture.lib'), (Join-Path $root 'generated\duplicate_frame_cs.h') | Format-Table -AutoSize | Out-String | Set-Content -LiteralPath (Join-Path $root 'logs\sha256.txt')
Write-Output 'Built capture module and passed CPU-only contract checks. No OBS/WGC/host/GPU workload was started.'
