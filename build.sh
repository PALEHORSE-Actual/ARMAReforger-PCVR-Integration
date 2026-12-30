#!/bin/sh
# Builds both Windows programs into ./out. Needs Zig (or: pip install ziglang, then ZIG="python3 -m ziglang")
set -e
cd "$(dirname "$0")"
ZIG="${ZIG:-zig}"
mkdir -p out
$ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -Iinclude -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -o out/PCVR_Viewer.exe src/pcvr_viewer.cpp -lole32 -ld3d11 -ldxgi -lws2_32 -ladvapi32 -luser32 -lshell32 -luuid
(cd src && $ZIG rc /:target x64 /fo ../out/pcvr_control.res pcvr_control.rc)
$ZIG c++ -target x86_64-windows-gnu -O2 -std=c++17 -Iinclude -Wall -Wextra -Wno-missing-field-initializers -Wno-unused-parameter -Wno-cast-function-type-mismatch -municode -Wl,--subsystem,windows -o out/PCVR_Control.exe src/pcvr_control.cpp out/pcvr_control.res -lcomctl32 -lcomdlg32 -liphlpapi -lws2_32 -ladvapi32 -luser32 -lgdi32 -lshell32 -lole32 -ldxgi -luuid
cp package/* out/
echo "Done: out/PCVR_Viewer.exe and out/PCVR_Control.exe"
