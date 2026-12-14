@echo off
call "C:\codex\OH Audio Editor Build Tools\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 exit /b %errorlevel%
"C:\Users\Administrator\AppData\Local\Microsoft\WinGet\Packages\Kitware.CMake_Microsoft.Winget.Source_8wekyb3d8bbwe\cmake-4.4.4-windows-x86_64\bin\cmake.exe" -S "C:\dev\codex\OH Audio Editor" -B "C:\dev\codex\OH Audio Editor\build\codex-verified-nmake" -G "NMake Makefiles" -DBUILD_TESTING=ON -DCMAKE_BUILD_TYPE=Release
exit /b %errorlevel%
