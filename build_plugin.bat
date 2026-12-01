@echo off
cd /d "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" > "%TEMP%\vcvars64.log" 2>&1
cl /nologo /O2 /std:c++20 /EHsc /MT /LD /utf-8 /DNDEBUG ^
   /I. /I..\bench ^
   automatic_CRDW.cpp ^
   /Fe:automatic_CRDW.dll ^
   /link /INCREMENTAL:NO kernel32.lib advapi32.lib
