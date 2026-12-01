@echo off
cd /d "%~dp0"
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" > "%TEMP%\vcvars64.log" 2>&1
cl /nologo /O2 /std:c++20 /EHsc /MT /utf-8 ^
   /I. /I..\bench ^
   harness.cpp ^
   /Fe:cwj_test.exe ^
   /link /INCREMENTAL:NO kernel32.lib advapi32.lib
