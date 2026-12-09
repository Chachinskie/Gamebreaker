@echo off
setlocal
set "SDK=%USERPROFILE%\NVIDIA-DLSS-SDK"
set "LIBDIR=%SDK%\lib\Windows_x86_64\x64"
if not exist "%LIBDIR%\nvsdk_ngx_d.lib" (
    echo NVIDIA NGX library not found: "%LIBDIR%"
    exit /b 1
)
if not exist "%SDK%\lib\Windows_x86_64\rel\nvngx_dlss.dll" (
    echo NVIDIA DLSS runtime not found.
    exit /b 1
)
call "%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
set "OUT=%TEMP%\Gamebreaker-NGX-Probe"
if not exist "%OUT%" mkdir "%OUT%"
copy /y "%SDK%\lib\Windows_x86_64\rel\nvngx_dlss.dll" "%OUT%\" >nul
if errorlevel 1 exit /b 1
cl /nologo /EHsc /MD /O2 /I"%SDK%\include" /Fo"%OUT%\ngx_probe.obj" /Fe"%OUT%\ngx_probe.exe" "%~dp0ngx_probe.cpp" /link /LIBPATH:"%LIBDIR%" nvsdk_ngx_d.lib d3d11.lib dxgi.lib advapi32.lib shlwapi.lib shell32.lib version.lib ole32.lib crypt32.lib wintrust.lib user32.lib
if errorlevel 1 exit /b 1
pushd "%OUT%"
ngx_probe.exe
set "RC=%ERRORLEVEL%"
popd
exit /b %RC%
