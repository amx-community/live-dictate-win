@echo off
rem Fetches audio.cpp (amx-community fork, branch win-amx-2) into third_party\audio.cpp at the pinned commit.
rem AUDIOCPP_MIRROR=<path or URL> fetches from another clone instead of GitHub.
setlocal
set "ROOT=%~dp0.."
set "PIN=06ac80f8"
set "SRC=%AUDIOCPP_MIRROR%"
if "%SRC%"=="" set "SRC=https://github.com/amx-community/audio.cpp"
if not exist "%ROOT%\third_party\audio.cpp\.git" (
    git clone --filter=blob:none --no-checkout "%SRC%" "%ROOT%\third_party\audio.cpp" || exit /b 1
)
cd /d "%ROOT%\third_party\audio.cpp" || exit /b 1
git fetch "%SRC%" win-amx-2 || exit /b 1
git -c advice.detachedHead=false checkout %PIN% || exit /b 1
echo audio.cpp at %PIN%
