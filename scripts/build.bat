@echo off
rem Builds live-dictate-win with clang-cl + Ninja and packages build\package\live-dictate-win-<version>-x64.zip.
rem Needs: Visual Studio 2022 (Build Tools are enough) with the C++ workload, LLVM (clang-cl), CMake, Ninja, and
rem audio.cpp in third_party\audio.cpp (scripts\fetch-audiocpp.bat). Usage: scripts\build.bat [build dir]
rem LDW_LLVM=<LLVM install dir> picks that LLVM instead of %ProgramFiles%\LLVM (CI pins its own).
setlocal
set "ROOT=%~dp0.."
set "BUILD=%~1"
if "%BUILD%"=="" set "BUILD=%ROOT%\build"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo Visual Studio with the C++ tools not found & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if defined LDW_LLVM (
    set "PATH=%LDW_LLVM%\bin;%PATH%"
) else if exist "%ProgramFiles%\LLVM\bin\clang-cl.exe" set "PATH=%ProgramFiles%\LLVM\bin;%PATH%"
where clang-cl >nul 2>nul || (echo clang-cl not found: install LLVM, e.g. winget install LLVM.LLVM & exit /b 1)
cmake -S "%ROOT%" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl || exit /b 1
cmake --build "%BUILD%" --target package_zip || exit /b 1
echo.
echo Built %BUILD%\bin\live-dictate-win.exe
