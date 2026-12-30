@echo off
rem Builds both programs into the folder "out". Needs Zig, built with 0.17.1: https://ziglang.org/download (zig.exe in PATH)
cd /d "%~dp0"
where zig >nul 2>nul || (echo Zig was not found. Get it from https://ziglang.org/download and add its folder to PATH. & pause & exit /b 1)
if not exist out mkdir out
echo PCVR_Viewer.exe ...
zig c++ -target x86_64-windows-gnu -O2 -std=c++17 -Iinclude -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -o out\PCVR_Viewer.exe src\pcvr_viewer.cpp -lole32 -ld3d11 -ldxgi -lws2_32 -ladvapi32 -luser32 -lshell32 -luuid || goto failed
echo PCVR_Control.exe ...
cd src
zig rc /:target x64 /fo ..\out\pcvr_control.res pcvr_control.rc || goto failed
cd ..
zig c++ -target x86_64-windows-gnu -O2 -std=c++17 -Iinclude -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -Wno-cast-function-type-mismatch -municode -Wl,--subsystem,windows -o out\PCVR_Control.exe src\pcvr_control.cpp out\pcvr_control.res -lcomctl32 -lcomdlg32 -liphlpapi -lws2_32 -ladvapi32 -luser32 -lgdi32 -lshell32 -lole32 -ldxgi -luuid || goto failed
copy /y package\*.* out >nul
echo Done. Both programs are in the folder "out".
pause
exit /b 0

:failed
echo The build failed, see above.
pause
exit /b 1
