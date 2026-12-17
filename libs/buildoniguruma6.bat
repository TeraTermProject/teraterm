rem Build oniguruma
setlocal

pushd oniguruma


rem architecture for VsDevCmd.bat
if "%TARGET_PLATFORM%" == "" (set TARGET_PLATFORM=Win32)
if "%TARGET_PLATFORM%" == "Win32" (set ARCHITECTURE=x86)
if "%TARGET_PLATFORM%" == "x64"   (set ARCHITECTURE=x64)
if "%TARGET_PLATFORM%" == "ARM64" (set ARCHITECTURE=arm64)
if "%TARGET_PLATFORM%" == "ARM64" if "%HOST_ARCHITECTURE%" == "" (set HOST_ARCHITECTURE=amd64)


rem Find Visual Studio
if not "%VSINSTALLDIR%" == "" goto vsinstdir

:check_2019
if "%VS160COMNTOOLS%" == "" goto check_2022
if not exist "%VS160COMNTOOLS%\VsDevCmd.bat" goto check_2022
call "%VS160COMNTOOLS%\VsDevCmd.bat" -arch=%ARCHITECTURE% -host_arch=%HOST_ARCHITECTURE%
goto vs2019

:check_2022
if "%VS170COMNTOOLS%" == "" goto novs
if not exist "%VS170COMNTOOLS%\VsDevCmd.bat" goto novs
call "%VS170COMNTOOLS%\VsDevCmd.bat" -arch=%ARCHITECTURE% -host_arch=%HOST_ARCHITECTURE%
goto vs2022

:novs
echo "Can't find Visual Studio"
goto fail

:vsinstdir
rem Check Visual Studio version
set VSCMNDIR="%VSINSTALLDIR%\Common7\Tools\"
set VSCMNDIR=%VSCMNDIR:\\=\%

if /I %VSCMNDIR% EQU "%VS160COMNTOOLS%" goto vs2019
if /I %VSCMNDIR% EQU "%VS170COMNTOOLS%" goto vs2022
if /I %VSCMNDIR% EQU "%VS180COMNTOOLS%" goto vs2026

echo Unknown Visual Studio version
goto fail


rem Generate Makefile
:vs2019
cmake -G "Visual Studio 16 2019" -A %TARGET_PLATFORM% -DBUILD_SHARED_LIBS=OFF -DMSVC_STATIC_RUNTIME=ON -S . -B build\%TARGET_PLATFORM%
goto gen_end

:vs2022
cmake -G "Visual Studio 17 2022" -A %TARGET_PLATFORM% -DBUILD_SHARED_LIBS=OFF -DMSVC_STATIC_RUNTIME=ON -S . -B build\%TARGET_PLATFORM%
goto gen_end

:vs2026
cmake -G "Visual Studio 18 2026" -A %TARGET_PLATFORM% -DBUILD_SHARED_LIBS=OFF -DMSVC_STATIC_RUNTIME=ON -S . -B build\%TARGET_PLATFORM% -DCMAKE_POLICY_VERSION_MINIMUM=3.5
goto gen_end

:gen_end


rem Build
cmake --build build\%TARGET_PLATFORM% --target onig --config Debug
cmake --build build\%TARGET_PLATFORM% --target onig --config Release


:end
popd
endlocal
exit /b 0


:fail
popd
echo "buildoniguruma6.bat failed"
@echo on
endlocal
exit /b 1
