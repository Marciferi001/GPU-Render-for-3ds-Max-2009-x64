@echo off
rem ===================================================================
rem  GPU Render - build script (3ds Max 2009 x64, Visual Studio 2005 SP1)
rem
rem  Usage:  build.bat            build only
rem          build.bat install    build, then copy into Max's plugins folder
rem
rem  Override paths by setting these before running:
rem     MAXSDK  - 3ds Max 2009 SDK folder   (default C:\SDK\maxsdk)
rem     MAXDIR  - 3ds Max 2009 install dir  (default C:\Program Files\Autodesk\3ds Max 2009)
rem
rem  All output goes to build.log next to this script.
rem ===================================================================
setlocal
pushd "%~dp0"
set "LOG=%CD%\build.log"

if "%MAXSDK%"=="" set "MAXSDK=C:\SDK\maxsdk"
if "%MAXDIR%"=="" set "MAXDIR=C:\Program Files\Autodesk\3ds Max 2009"

echo === GPU Render build  %DATE% %TIME%  on %COMPUTERNAME% === > "%LOG%"
>> "%LOG%" echo MAXSDK=%MAXSDK%

if not exist "%MAXSDK%\include\max.h" (
    >> "%LOG%" echo ERROR: 3ds Max 2009 SDK not found at "%MAXSDK%". Set MAXSDK.
    goto fail
)
if "%VS80COMNTOOLS%"=="" (
    >> "%LOG%" echo ERROR: Visual Studio 2005 not found ^(VS80COMNTOOLS is not set^).
    goto fail
)

set "VCDIR=%VS80COMNTOOLS%..\..\VC"
set "ARCH=x86_amd64"
if exist "%VCDIR%\bin\amd64\cl.exe" set "ARCH=amd64"
>> "%LOG%" echo Toolset: VC8 %ARCH%
call "%VCDIR%\vcvarsall.bat" %ARCH% >> "%LOG%" 2>&1
cl >> "%LOG%" 2>&1
cl 2>&1 | find "50727.762" >nul
if errorlevel 1 (
    >> "%LOG%" echo WARNING: this is not the VS 2005 SP1 compiler ^(14.00.50727.762^). 3ds Max 2009 plugins need SP1.
)

if not exist build mkdir build
rem (only this build's own files: the CUDA back ends stay)
del /q build\*.obj build\gpurender.* >nul 2>&1

set CFLAGS=/nologo /c /O2 /Oy- /MD /EHa /GR /GS- /Gy /fp:fast /W3 /Zi /Fdbuild\gpurender.cpdb.pdb /Fobuild\ /I"%MAXSDK%\include" /D_SECURE_SCL=0 /DNDEBUG /DWIN32 /D_WINDOWS /DWIN64 /D_CRT_SECURE_NO_DEPRECATE /D_CRT_NONSTDC_NO_DEPRECATE /D_SCL_SECURE_NO_DEPRECATE /DISOLATION_AWARE_ENABLED=1 @"%MAXSDK%\ProjectSettings\AdditionalCompilerOptions64.txt"

set LIBS=core.lib geom.lib maxutil.lib mesh.lib bmm.lib paramblk2.lib maxscrpt.lib comctl32.lib user32.lib gdi32.lib kernel32.lib

call :step rc /d _M_AMD64 /i "%MAXSDK%\include" /fo build\gpurender.res gpurender.rc || goto fail
call :step cl %CFLAGS% gpurender.cpp backends.cpp panel.cpp settings.cpp activeshade.cpp export.cpp exportenv.cpp rtbuild.cpp cpurender.cpp mapeval.cpp pbrmtl.cpp denoise.cpp volumes.cpp || goto fail
call :step link /nologo /DLL /MACHINE:X64 /SUBSYSTEM:WINDOWS /DEF:gpurender.def /OUT:build\gpurender.dlr /IMPLIB:build\gpurender.lib /LIBPATH:"%MAXSDK%\x64\lib" /DEBUG /PDB:build\gpurender.pdb /OPT:REF /OPT:ICF /MANIFEST /MANIFESTFILE:build\gpurender.dlr.manifest /NODEFAULTLIB:libcmt.lib /NODEFAULTLIB:libcmtd.lib /NODEFAULTLIB:msvcrtd.lib build\gpurender.obj build\backends.obj build\panel.obj build\settings.obj build\activeshade.obj build\export.obj build\exportenv.obj build\rtbuild.obj build\cpurender.obj build\mapeval.obj build\pbrmtl.obj build\denoise.obj build\volumes.obj build\gpurender.res %LIBS% || goto fail
call :step mt /nologo -manifest build\gpurender.dlr.manifest -outputresource:"build\gpurender.dlr;#2" || goto fail

>> "%LOG%" echo.
>> "%LOG%" echo BUILD SUCCEEDED: %CD%\build\gpurender.dlr

if /i "%~1"=="install" (
    if not exist "%MAXDIR%\plugins" (
        >> "%LOG%" echo INSTALL FAILED: "%MAXDIR%\plugins" not found. Set MAXDIR.
        goto done
    )
    copy /y build\gpurender.dlr "%MAXDIR%\plugins\" >> "%LOG%" 2>&1 && copy /y build\gpurender.pdb "%MAXDIR%\plugins\" >> "%LOG%" 2>&1
    if errorlevel 1 (
        >> "%LOG%" echo INSTALL FAILED: could not copy into "%MAXDIR%\plugins". Is 3ds Max still running?
    ) else (
        >> "%LOG%" echo INSTALLED to "%MAXDIR%\plugins"
    )
)
goto done

:step
>> "%LOG%" echo.
>> "%LOG%" echo ^> %*
%* >> "%LOG%" 2>&1
exit /b %ERRORLEVEL%

:fail
>> "%LOG%" echo.
>> "%LOG%" echo BUILD FAILED
type "%LOG%"
popd
endlocal
exit /b 1

:done
type "%LOG%"
popd
endlocal
exit /b 0
