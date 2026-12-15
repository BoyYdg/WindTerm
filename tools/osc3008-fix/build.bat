@echo off
setlocal
set "ROOT=%~dp0..\.."
set "OUT=%ROOT%\dist"
if not exist "%OUT%" mkdir "%OUT%"
call "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
cl.exe /nologo /std:c++17 /EHsc /O2 /W4 /WX /MT /utf-8 "%~dp0WindTermOsc3008Fix.cpp" /Fe:"%OUT%\WindTermOsc3008Fix.exe" /Fo:"%OUT%\WindTermOsc3008Fix.obj"
if errorlevel 1 exit /b 1
"%OUT%\WindTermOsc3008Fix.exe" --self-test
