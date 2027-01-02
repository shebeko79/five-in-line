@echo off
rem usage: build.bat cl|nvcc args...
set "PATH=%PATH%;C:\Program Files (x86)\Microsoft Visual Studio\Installer"
if not defined VCToolsVersion call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=14.29 >nul
%*
