@echo off
"C:\dev\codex\OH Audio Editor\dist\OH Audio Editor\tools\ffmpeg.exe" -hide_banner -loglevel error -i "C:\dev\codex\OH Audio Editor\build\codex-verified-nmake\long-3h.mp4" -vn -ac 2 -ar 48000 -f f32le pipe:1 > NUL
exit /b %errorlevel%
