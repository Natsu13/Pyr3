@echo off
rem Builds pyr3.vsix from the current code and installs it to VS Code
cd /d "%~dp0"
node build.js || exit /b 1
call code --install-extension pyr3.vsix --force
