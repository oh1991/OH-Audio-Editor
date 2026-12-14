@echo off
call "C:\codex\OH Audio Editor Build Tools\Common7\Tools\VsDevCmd.bat" -no_logo -arch=x64 -host_arch=x64
if errorlevel 1 exit /b %errorlevel%
cl.exe /nologo /std:c++20 /O2 /EHsc /MT /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /I "C:\dev\codex\OH Audio Editor\src" /Fe:"C:\dev\codex\OH Audio Editor\build\codex-verified-nmake\audio_probe.exe" "C:\dev\codex\OH Audio Editor\build\codex-verified-nmake\audio_probe.cpp" "C:\dev\codex\OH Audio Editor\src\audio_document.cpp"
exit /b %errorlevel%
