@echo off
rem packbuild.cmd: builds the Release programs and puts them in out\WoWEngine-v<version>\ to play from.
rem
rem   1. sets up Visual Studio's 64-bit compiler (vcvars64.bat, found through vswhere, else VS 18 BuildTools' own path)
rem   2. builds out\build\x64-Release (configuring it first with the x64-Release preset if it isn't there)
rem   3. runs tools\make_release.py --here: out\WoWEngine-v<version>\ updated in place (the programs, DAT, MAPS and
rem      the rest copied over; nothing deleted, so what's been added there stays; no zip)
rem
rem   packbuild --zip     the full release instead: the folder made afresh, the .zip and out\store-notes\
rem   packbuild --clean   only the files needed to play, in out\WoWEngine-v<version>-clean\. The compiling is done in
rem                      a temporary folder that's deleted afterwards, so nothing is left in out\build (it compiles
rem                      everything each time, so it's slower)
rem   (anything else after it goes to make_release.py: packbuild --zip --seven-zip, say)
rem
rem Double-click it, or run it from a prompt. Double-clicked, the window stays open at the end so the result can be read.
setlocal
cd /d "%~dp0"

set "PAUSE_AT_END="
echo %cmdcmdline% | find /i "%~0" >nul && set "PAUSE_AT_END=1"

rem --- the compiler ---------------------------------------------------------------------------------------------
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find VC\Auxiliary\Build\vcvars64.bat`) do set "VCVARS=%%i"
)
if not defined VCVARS if exist "%ProgramFiles(x86)%\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%ProgramFiles(x86)%\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
if not defined VCVARS (
    echo Visual Studio's C++ compiler wasn't found ^(vcvars64.bat^). Install Visual Studio or its Build Tools with
    echo "Desktop development with C++".
    goto failed
)
echo Compiler: %VCVARS%
call "%VCVARS%" >nul
if errorlevel 1 goto failed

rem --- the python -----------------------------------------------------------------------------------------------
set "PY="
py -3 --version >nul 2>&1 && set "PY=py -3"
if not defined PY python -c "import sys" >nul 2>&1 && set "PY=python"
if not defined PY (
    echo Python 3 wasn't found. Install it from python.org ^(it adds the py launcher^).
    goto failed
)

if /i "%~1"=="--clean" goto clean

rem --- the build ------------------------------------------------------------------------------------------------
if not exist "out\build\x64-Release\build.ninja" (
    echo.
    echo Configuring out\build\x64-Release ...
    cmake --preset x64-Release
    if errorlevel 1 goto failed
)
echo.
echo Building out\build\x64-Release ...
cmake --build out\build\x64-Release
if errorlevel 1 goto failed

rem --- the release ----------------------------------------------------------------------------------------------
set "MODE=--here"
set "REST="
:args
if "%~1"=="" goto run
if /i "%~1"=="--zip" (set "MODE=") else set "REST=%REST% %1"
shift
goto args
:run
echo.
if defined MODE (echo Updating the release folder ...) else echo Making the full release ...
%PY% tools\make_release.py %MODE% %REST%
if errorlevel 1 goto failed

echo.
echo Done: %~dp0out
set "RESULT=0"
goto end

rem --- the clean build ----------------------------------------------------------------------------------------
:clean
set "TMPBUILD=%TEMP%\wowengine-clean-%RANDOM%%RANDOM%"
rem SDL's source, when an earlier build has fetched it, so it isn't downloaded again
set "SDLSRC="
if exist "%CD%\out\build\x64-Release\_deps\sdl3-src\CMakeLists.txt" set SDLSRC="-DFETCHCONTENT_SOURCE_DIR_SDL3=%CD%\out\build\x64-Release\_deps\sdl3-src"
echo.
echo Building in %TMPBUILD% ...
cmake --preset x64-Release -B "%TMPBUILD%" -DWOW_BUILD_TESTS=OFF %SDLSRC%
if errorlevel 1 goto cleanfailed
cmake --build "%TMPBUILD%"
if errorlevel 1 goto cleanfailed
%PY% tools\make_release.py --clean --build-dir "%TMPBUILD%"
if errorlevel 1 goto cleanfailed
rmdir /s /q "%TMPBUILD%"
echo.
echo Done: %~dp0out
set "RESULT=0"
goto end

:cleanfailed
rmdir /s /q "%TMPBUILD%" 2>nul
goto failed

:failed
echo.
echo packbuild stopped: see the lines above.
set "RESULT=1"

:end
if defined PAUSE_AT_END pause
endlocal & exit /b %RESULT%
