@echo off
setlocal enabledelayedexpansion
set "MODEL_ARG=%~1"
if "%MODEL_ARG%"=="" set "MODEL_ARG=full"
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"
set "GEN=%ROOT%\esimd-kernels\%MODEL_ARG%"
set "OUT=%ROOT%\build-mt\%MODEL_ARG%"
if not exist "%OUT%" mkdir "%OUT%"

set "VCVARS="
for %%P in (
    "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
) do (
    if "!VCVARS!"=="" if exist %%~P set "VCVARS=%%~P"
)
if "%VCVARS%"=="" (echo [ERROR] VS 2022 vcvars64.bat not found.& exit /b 1)
call "%VCVARS%" 10.0.26100.0 >nul 2>&1 || call "%VCVARS%" >nul || exit /b 1

set "ONEAPI_COMP="
if defined ONEAPI_ROOT if exist "%ONEAPI_ROOT%\compiler\latest\bin\compiler\clang-cl.exe" set "ONEAPI_COMP=%ONEAPI_ROOT%\compiler\latest"
if "%ONEAPI_COMP%"=="" (
    for %%D in (
        "C:\Program Files (x86)\Intel\oneAPI\compiler\latest"
        "C:\Program Files (x86)\Intel\oneAPI\compiler\2026.1"
        "C:\Program Files (x86)\Intel\oneAPI\compiler\2026.0"
        "C:\Program Files (x86)\Intel\oneAPI\compiler\2025.3"
    ) do (if "!ONEAPI_COMP!"=="" if exist "%%~D\bin\compiler\clang-cl.exe" set "ONEAPI_COMP=%%~D")
)
if "%ONEAPI_COMP%"=="" (echo [ERROR] Intel oneAPI clang-cl.exe not found.& exit /b 1)

set "VK_INC="
if defined VULKAN_SDK if exist "%VULKAN_SDK%\Include\vulkan\vulkan.h" set "VK_INC=%VULKAN_SDK%\Include"
if "%VK_INC%"=="" for /d %%V in ("C:\VulkanSDK\*") do if exist "%%~fV\Include\vulkan\vulkan.h" set "VK_INC=%%~fV\Include"
if "%VK_INC%"=="" (echo [ERROR] Vulkan headers not found.& exit /b 1)

set "ZE=%ROOT%\..\v093-b390-l0-esimd\esimd-kernels\common\official"
set "BRIDGE_INC=%ROOT%\..\..\bridge\include"
set "MODEL_DEF="
if /i "%MODEL_ARG%"=="small" set "MODEL_DEF=/DNR_SMALL"

"%ONEAPI_COMP%\bin\compiler\clang-cl.exe" /nologo /std:c++17 /O2 /EHsc /MT ^
    /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DWIN32 /D_WIN32 ^
    /Wno-ignored-attributes /Wno-deprecated-declarations /Wno-c++20-extensions /Wno-macro-redefined /Wno-#pragma-messages ^
    /I"%ONEAPI_COMP%\include" /I"%GEN%" /I"%ZE%" /I"%VK_INC%" ^
    /FI"%GEN%\kernel_abi.hpp" %MODEL_DEF% ^
    /clang:-fno-fast-math /clang:-ffp-contract=off ^
    /c /Fo:"%OUT%\engine.obj" "%ROOT%\bridge\engine.cpp" || exit /b 1

cl /nologo /std:c++17 /O2 /EHsc /MT /utf-8 /DNR_PACING_DEFAULT_MODE=1 /DNR_PACING_DEFAULT_ORDINAL=0 %MODEL_DEF% ^
    /I"%ROOT%\shaders" /I"%ROOT%\bridge" /I"%GEN%" /I"%BRIDGE_INC%" ^
    /c /Fo:"%OUT%\processor.obj" "%ROOT%\bridge\processor.cpp" || exit /b 1

link /NOLOGO /DLL /OPT:REF /NODEFAULTLIB:libmmd.lib /NODEFAULTLIB:libmmt.lib /NODEFAULTLIB:svml_dispmd.lib /NODEFAULTLIB:svml_dispmt.lib /NODEFAULTLIB:libircmt.lib ^
    /OUT:"%OUT%\nrvk_bridge.dll" "%OUT%\processor.obj" "%OUT%\engine.obj" d3d12.lib dxgi.lib bcrypt.lib || exit /b 1

dumpbin /NOLOGO /DEPENDENTS /EXPORTS "%OUT%\nrvk_bridge.dll"
