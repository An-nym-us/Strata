@echo off
rem Configures (the first time) and builds one folder inside a Visual Studio environment.
rem %1 = vcvars64.bat   %2 = source folder   %3 = build folder
rem What the configure step is given besides comes from STRATA_CMAKE_ARGS.
call "%~1" >nul 2>nul
if errorlevel 1 exit /b 1
if not exist "%~3\build.ninja" cmake -S "%~2" -B "%~3" -G Ninja %STRATA_CMAKE_ARGS%
if errorlevel 1 exit /b 1
cmake --build "%~3"
