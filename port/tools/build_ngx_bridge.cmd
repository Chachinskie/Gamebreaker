@echo off
setlocal
set "SDK=%USERPROFILE%\NVIDIA-DLSS-SDK"
set "LIBDIR=%SDK%\lib\Windows_x86_64\x64"
set "OUT=%~dp0..\build-mingw"
if not exist "%OUT%\gamebreaker.exe" (
    echo Build Gamebreaker before building the optional NGX bridge.
    exit /b 1
)
if not exist "%LIBDIR%\nvsdk_ngx_d.lib" exit /b 1
if not exist "%SDK%\lib\Windows_x86_64\rel\nvngx_dlss.dll" exit /b 1
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
cl /nologo /LD /EHsc /MD /O2 /I"%SDK%\include" /Fo"%OUT%\gb_ngx_bridge.obj" "%~dp0gb_ngx_bridge.cpp" /link /OUT:"%OUT%\gb_ngx_bridge.dll" /IMPLIB:"%OUT%\gb_ngx_bridge.lib" /LIBPATH:"%LIBDIR%" nvsdk_ngx_d.lib d3d11.lib d3dcompiler.lib dxgi.lib advapi32.lib shlwapi.lib shell32.lib version.lib ole32.lib crypt32.lib wintrust.lib user32.lib
if errorlevel 1 exit /b 1
copy /y "%SDK%\lib\Windows_x86_64\rel\nvngx_dlss.dll" "%OUT%\" >nul
if errorlevel 1 exit /b 1
echo NGX bridge built successfully.
