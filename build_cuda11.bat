@echo off
rem ===================================================================
rem  GPU Render - CUDA 11 back end build (gpurender_cuda11.dll): Kepler 3.5 .. Ampere.
rem  Needs: CUDA Toolkit 11.4 and Visual Studio 2019 (C++ tools).
rem  Output: build\gpurender_cuda11.dll, log in build_cuda11.log
rem ===================================================================
setlocal
pushd "%~dp0"
rem Own temporary folder, so that the CUDA builds can run at the same time.
set "TMP=%TEMP%\gr_cuda11" & set "TEMP=%TEMP%\gr_cuda11"
if not exist "%TEMP%" mkdir "%TEMP%"
set "LOG=%CD%\build_cuda11.log"
> "%LOG%" echo === GPU Render CUDA 11 build  %DATE% %TIME%  on %COMPUTERNAME% ===

if "%CUDA_PATH_V11_4%"=="" (
    >> "%LOG%" echo ERROR: CUDA 11.4 not found ^(CUDA_PATH_V11_4 is not set^).
    goto fail
)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    >> "%LOG%" echo ERROR: vswhere.exe not found - is Visual Studio 2019 installed?
    goto fail
)
set "VSDIR="
"%VSWHERE%" -version [16.0,17.0) -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath > "%TEMP%\gr_vsdir.txt" 2>nul
set /p VSDIR=<"%TEMP%\gr_vsdir.txt"
if "%VSDIR%"=="" (
    >> "%LOG%" echo ERROR: Visual Studio 2019 with the C++ tools not found.
    goto fail
)
>> "%LOG%" echo CUDA: %CUDA_PATH_V11_4%
>> "%LOG%" echo Visual Studio: %VSDIR%
rem Start from a clean compiler environment (this may be run from VS2005).
set "INCLUDE="
set "LIB="
set "LIBPATH="
set "GR_WINSDK="
if exist "%ProgramFiles(x86)%\Windows Kits\10\Include\10.0.19041.0\ucrt" set "GR_WINSDK=10.0.19041.0"
>> "%LOG%" echo Windows SDK: %GR_WINSDK% (empty = Visual Studio's default)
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
set "PATH=%CUDA_PATH_V11_4%\bin;%PATH%"
nvcc --version >> "%LOG%" 2>&1

if not exist build mkdir build
echo [3/4] Compiling (several minutes; four GPU architectures at a time)...

rem Native code for Kepler 3.5 (sm_35) to Ampere (86); compute_86 PTX for newer. Runs with drivers R470 and newer, also on Windows 7.
call :step nvcc --threads 4 -O3 -m64 --shared -o build\gpurender_cuda11.dll cuda\gpukernel.cu -I. -gencode arch=compute_35,code=sm_35 -gencode arch=compute_50,code=sm_50 -gencode arch=compute_60,code=sm_60 -gencode arch=compute_70,code=sm_70 -gencode arch=compute_75,code=sm_75 -gencode arch=compute_80,code=sm_80 -gencode arch=compute_86,code=sm_86 -gencode arch=compute_86,code=compute_86 -Wno-deprecated-gpu-targets -cudart static -use_fast_math -Xcompiler "/MT /O2 /EHsc" -Xptxas -v || goto fail

>> "%LOG%" echo.
echo [4/4] Done.
>> "%LOG%" echo BUILD SUCCEEDED: %CD%\build\gpurender_cuda11.dll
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
