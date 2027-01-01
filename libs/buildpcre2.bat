rem Build PCRE2
setlocal

pushd pcre2


rem CMake options
rem   8bit static library only, static runtime (/MT, /MTd)
set PCRE2_OPTIONS=-DBUILD_SHARED_LIBS=OFF -DBUILD_STATIC_LIBS=ON
set PCRE2_OPTIONS=%PCRE2_OPTIONS% -DPCRE2_BUILD_PCRE2_8=ON -DPCRE2_BUILD_PCRE2_16=OFF -DPCRE2_BUILD_PCRE2_32=OFF
set PCRE2_OPTIONS=%PCRE2_OPTIONS% -DPCRE2_SUPPORT_UNICODE=ON -DPCRE2_SUPPORT_JIT=OFF
set PCRE2_OPTIONS=%PCRE2_OPTIONS% -DPCRE2_BUILD_PCRE2GREP=OFF -DPCRE2_BUILD_TESTS=OFF -DPCRE2_SHOW_REPORT=OFF
set PCRE2_OPTIONS=%PCRE2_OPTIONS% "-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded$<$<CONFIG:Debug>:Debug>"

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
cmake -G "Visual Studio 16 2019" -A %TARGET_PLATFORM% %PCRE2_OPTIONS% -S . -B build\%TARGET_PLATFORM%
goto gen_end

:vs2022
cmake -G "Visual Studio 17 2022" -A %TARGET_PLATFORM% %PCRE2_OPTIONS% -S . -B build\%TARGET_PLATFORM%
goto gen_end

:vs2026
cmake -G "Visual Studio 18 2026" -A %TARGET_PLATFORM% %PCRE2_OPTIONS% -S . -B build\%TARGET_PLATFORM%
goto gen_end

:gen_end


rem Build
cmake --build build\%TARGET_PLATFORM% --target pcre2-8-static --config Debug
cmake --build build\%TARGET_PLATFORM% --target pcre2-8-static --config Release


:end
popd
endlocal
exit /b 0


:fail
popd
echo "buildpcre2.bat failed"
@echo on
endlocal
exit /b 1
