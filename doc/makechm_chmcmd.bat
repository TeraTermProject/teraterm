setlocal
pushd %~dp0
set NOPAUSE=1
call ..\buildtools\install_chmcmd.bat
set CHMCMD=..\buildtools\chmcmd\chmcmd
call ..\buildtools\find_perl.bat
call convtext.bat

:JA
for /f "delims=" %%i in ('%PERL% htmlhelp_update_check.pl ja teratermj.chm') do @set updated=%%i
if "%updated%"=="updated" (
   %PERL% htmlhelp_index_make.pl ja html -o ja\Index.hhk
   %CHMCMD% ja/teraterm.hhp 2>&1
   move teratermj.chm ja
)

:English
for /f "delims=" %%i in ('%PERL% htmlhelp_update_check.pl en teraterm.chm') do @set updated=%%i
if "%updated%"=="updated" (
   %PERL% htmlhelp_index_make.pl en html -o en\Index.hhk
   %CHMCMD% en/teraterm.hhp 2>&1
   move teraterm.chm en
)

popd
endlocal
