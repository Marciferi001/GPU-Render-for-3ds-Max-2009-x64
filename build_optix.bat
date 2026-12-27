@echo off
rem ===================================================================
rem  EXPERIMENTAL - not part of the release (make_release.bat leaves it out).
rem  On an RTX 5080 (15 Dec 2026) it only sped up wavefront mode (~25-30%),
rem  which is itself ~3x slower than the one-kernel mode; see the plan doc.
rem  GPU Render - OptiX back end build (gpurender_optix.dll): Turing .. Blackwell,
rem  hit search on the RT cores (wavefront mode).
rem  Needs: CUDA Toolkit 12.9, Visual Studio 2022 (C++ tools) and the OptiX
rem  SDK 9.0 in C:\SDK\optix-sdk-9.0.0 (or set OPTIX_SDK). Runs with driver R570+.
rem  Output: build\gpurender_optix.dll, log in build_optix.log
rem ===================================================================
setlocal
pushd "%~dp0"
set "LOG=%CD%\build_optix.log"
> "%LOG%" echo === GPU Render OptiX build  %DATE% %TIME%  on %COMPUTERNAME% ===

if "%OPTIX_SDK%"=="" set "OPTIX_SDK=C:\SDK\optix-sdk-9.0.0"
if not exist "%OPTIX_SDK%\include\optix.h" (
    >> "%LOG%" echo ERROR: OptiX SDK not found in %OPTIX_SDK% ^(set OPTIX_SDK^).
    goto fail
)
if "%CUDA_PATH_V12_9%"=="" (
    >> "%LOG%" echo ERROR: CUDA 12.9 not found ^(CUDA_PATH_V12_9 is not set^).
    goto fail
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    >> "%LOG%" echo ERROR: vswhere.exe not found - is Visual Studio 2022 installed?
    goto fail
)
set "VSDIR="
"%VSWHERE%" -version [17.0,18.0) -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%TEMP%\gr_vsdir.txt" 2>nul
set /p VSDIR=<"%TEMP%\gr_vsdir.txt"
if "%VSDIR%"=="" (
    >> "%LOG%" echo ERROR: Visual Studio 2022 with the C++ tools not found.
    goto fail
)
>> "%LOG%" echo CUDA: %CUDA_PATH_V12_9%
>> "%LOG%" echo Visual Studio: %VSDIR%
>> "%LOG%" echo OptiX SDK: %OPTIX_SDK%
rem Start from a clean compiler environment (this may be run from VS2005).
set "INCLUDE="
set "LIB="
set "LIBPATH="
set "GR_WINSDK="
rem Keep this folder: VS 2019/2022 setup may otherwise cd to %%USERPROFILE%%\source.
set "VSCMD_START_DIR=%CD%"
echo [1/4] Visual Studio setup...
rem VS setup starts a background telemetry process that would keep the log locked.
set "VSCMD_SKIP_SENDTELEMETRY=1"
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x64 %GR_WINSDK% > "%TEMP%\gr_vcvars.txt" 2>&1
type "%TEMP%\gr_vcvars.txt" >> "%LOG%"
cd /d "%~dp0"
>> "%LOG%" echo [after Visual Studio setup, errorlevel %ERRORLEVEL%, in %CD%]
echo [2/4] CUDA compiler version...
set "PATH=%CUDA_PATH_V12_9%\bin;%PATH%"
nvcc --version >> "%LOG%" 2>&1

if not exist build mkdir build
echo [3/4] Compiling (several minutes; one GPU architecture after another)...

rem OptiX programs: PTX, embedded in the DLL as a string (bin2c).
call :step nvcc -ptx -m64 cuda\optix_programs.cu -o build\optix_programs.ptx -I"%OPTIX_SDK%\include" -arch=compute_75 -use_fast_math || goto fail
rem (not through :step, whose redirection would take the output)
bin2c -c --padd 0 --type char --name grOptixPtx build\optix_programs.ptx > build\optix_programs_ptx.h 2>> "%LOG%" || goto fail

call :step nvcc -ptx -m64 cuda\optix_path.cu -o build\optix_path.ptx -I. -Icuda -I"%OPTIX_SDK%\include" -arch=compute_75 -use_fast_math || goto fail
bin2c -c --padd 0 --type char --name grOptixPathPtx build\optix_path.ptx > build\optix_path_ptx.h 2>> "%LOG%" || goto fail

rem The kernels: native code for Turing (sm_75) to Blackwell; compute_120 PTX for newer.
call :step nvcc -O3 -m64 --shared -DGR_OPTIX -o build\gpurender_optix.dll cuda\gpukernel.cu -I. -Icuda -I"%OPTIX_SDK%\include" -gencode arch=compute_75,code=sm_75 -gencode arch=compute_80,code=sm_80 -gencode arch=compute_86,code=sm_86 -gencode arch=compute_89,code=sm_89 -gencode arch=compute_90,code=sm_90 -gencode arch=compute_100,code=sm_100 -gencode arch=compute_120,code=sm_120 -gencode arch=compute_120,code=compute_120 -cudart static -use_fast_math -Xcompiler "/MT /O2 /EHsc" -ladvapi32 -lcfgmgr32 || goto fail

>> "%LOG%" echo.
echo [4/4] Done.
>> "%LOG%" echo BUILD SUCCEEDED: %CD%\build\gpurender_optix.dll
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
