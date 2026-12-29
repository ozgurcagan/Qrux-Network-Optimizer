@echo off
rem MinGW-w64 gerekir (g++ ve windres).
windres app.rc -O coff -o app.res || exit /b 1
g++ main.cpp gui.cpp core.cpp app.res -o QruxNetworkOptimizer.exe -std=c++17 -Wall -Wextra -O2 -s -static -municode -mwindows -lgdiplus -liphlpapi || exit /b 1
del app.res
