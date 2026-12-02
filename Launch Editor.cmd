@echo off
setlocal
cd /d "%~dp0build\development\editor"
if not exist "SageEditor.exe" (
    echo Development Build editor was not found in build\development\editor.
    pause
    exit /b 1
)
start "SAGE Editor - Development Build" "SageEditor.exe" %*
