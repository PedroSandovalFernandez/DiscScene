@echo off
setlocal
cd /d "%~dp0"
set "EXE=build\bin\Release\DiscScene.exe"
if not exist "%EXE%" (
  echo Compilando por primera vez...
  for /f "usebackq delims=" %%V in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%V"
  set "CMAKE=cmake"
  where cmake >nul 2>nul || call set "CMAKE=%%VS%%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
  call "%%CMAKE%%" -S . -B build -A x64 || goto fail
  call "%%CMAKE%%" --build build --config Release || goto fail
)
start "" "%EXE%"
exit /b 0
:fail
echo [ERROR] No se pudo compilar. Revisa que tengas Visual Studio Build Tools con CMake.
pause
exit /b 1
