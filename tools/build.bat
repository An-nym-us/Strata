@echo off
rem Configures and builds one folder inside a Visual Studio environment.
rem %1 = vcvars64.bat   %2 = source folder   %3 = build folder
rem What the configure step is given besides comes from STRATA_CMAKE_ARGS. It runs every time,
rem so a changed setting (another OpenSSL named, say) counts in a folder built before.
call "%~1" >nul 2>nul
if errorlevel 1 exit /b 1
cmake -S "%~2" -B "%~3" -G Ninja %STRATA_CMAKE_ARGS%
if errorlevel 1 exit /b 1
cmake --build "%~3"
