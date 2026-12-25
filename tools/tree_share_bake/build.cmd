@echo off
rem tree_share_bake build (tool only). EMBREE = the Embree 4.3.3 windows zip unpacked (Apache-2.0), GAME = the game tree (zlib).
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul
if "%EMBREE%"=="" set EMBREE=D:\mc2-tmp\embree\x
if "%GAME%"=="" set GAME=D:\mc2-tmp\wt-pool-22
if "%OUT%"=="" set OUT=D:\mc2-tmp\embree\out
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++17 /O2 /EHsc /MD /I"%EMBREE%\include" /I"%GAME%\3rdparty\zlib" /I"%GAME%\build64-ninja\out\3rdparty\zlib" "%~dp0tree_share_bake.cpp" /Fo"%OUT%\\" /Fe"%OUT%\tree_share_bake.exe" /link "%EMBREE%\lib\embree4.lib" "%GAME%\build64-ninja\out\3rdparty\zlib\zlibstatic.lib"
copy /y "%EMBREE%\bin\embree4.dll" "%OUT%" >nul
copy /y "%EMBREE%\bin\tbb12.dll" "%OUT%" >nul
