@echo off
rem ===================================================================
rem  GPU Render - CUDA 8 back end build (gpurender_cuda8.dll): Fermi .. Pascal.
rem  build_cuda11.bat and build_cuda12.bat build the newer back ends.
rem  Needs: CUDA Toolkit 8.0 and Visual Studio 2015 (C++ tools).
rem  Output: build\gpurender_cuda8.dll, log in build_cuda.log
rem ===================================================================
setlocal
pushd "%~dp0"
rem Own temporary folder, so that the CUDA builds can run at the same time.
set "TMP=%TEMP%\gr_cuda8" & set "TEMP=%TEMP%\gr_cuda8"
if not exist "%TEMP%" mkdir "%TEMP%"
set "LOG=%CD%\build_cuda.log"
> "%LOG%" echo === GPU Render CUDA build  %DATE% %TIME%  on %COMPUTERNAME% ===

if "%CUDA_PATH_V8_0%"=="" (
    >> "%LOG%" echo ERROR: CUDA 8.0 not found ^(CUDA_PATH_V8_0 is not set^).
    goto fail
)
if "%VS140COMNTOOLS%"=="" (
    >> "%LOG%" echo ERROR: Visual Studio 2015 not found ^(VS140COMNTOOLS is not set^).
    goto fail
)
>> "%LOG%" echo CUDA: %CUDA_PATH_V8_0%
rem Start from a clean compiler environment (this may be run from VS2005).
set "INCLUDE="
set "LIB="
set "LIBPATH="
rem CUDA 8's compiler cannot read the headers of newer Windows 10 SDKs
rem (10.0.26100 uses _mm_loadu_si64): use the 10.0.19041 SDK when it is there.
set "GR_WINSDK="
if exist "%ProgramFiles(x86)%\Windows Kits\10\Include\10.0.19041.0\ucrt" set "GR_WINSDK=10.0.19041.0"
>> "%LOG%" echo Windows SDK: %GR_WINSDK% (empty = Visual Studio's default)
call "%VS140COMNTOOLS%..\..\VC\vcvarsall.bat" amd64 %GR_WINSDK% >> "%LOG%" 2>&1
set "PATH=%CUDA_PATH_V8_0%\bin;%PATH%"
nvcc --version >> "%LOG%" 2>&1

if not exist build mkdir build

rem Native code for Fermi (sm_20), Kepler (30, 35) and Maxwell (50, 52): in a PC
rem with a Fermi card the driver (R390) is too old for the newer back ends, so
rem every card there runs this one. Pascal gets compute_52 PTX, compiled by the
rem driver: CUDA 8's ptxas crashes (access violation) on sm_60 / sm_61 with this kernel.
call :step nvcc -O3 -m64 --shared -o build\gpurender_cuda8.dll cuda\gpukernel.cu -I. -gencode arch=compute_20,code=sm_20 -gencode arch=compute_30,code=sm_30 -gencode arch=compute_35,code=sm_35 -gencode arch=compute_50,code=sm_50 -gencode arch=compute_52,code=sm_52 -gencode arch=compute_52,code=compute_52 -Wno-deprecated-gpu-targets -cudart static -use_fast_math -Xcompiler "/MT /O2 /EHsc" -Xptxas -v && goto built
rem ptxas can crash on Maxwell too when the kernel grows: then Maxwell also
rem gets PTX, compiled by the driver the first time it is used.
>> "%LOG%" echo.
>> "%LOG%" echo Native Maxwell code failed - building again with Maxwell compiled by the driver.
call :step nvcc -O3 -m64 --shared -o build\gpurender_cuda8.dll cuda\gpukernel.cu -I. -gencode arch=compute_20,code=sm_20 -gencode arch=compute_30,code=sm_30 -gencode arch=compute_35,code=sm_35 -gencode arch=compute_50,code=compute_50 -gencode arch=compute_52,code=compute_52 -Wno-deprecated-gpu-targets -cudart static -use_fast_math -Xcompiler "/MT /O2 /EHsc" -Xptxas -v || goto fail

:built

>> "%LOG%" echo.
rem grtest.exe: renders a scene file (.grs) with any back end, without Max.
call :step cl /nologo /O2 /MT /EHsc /W3 /I. tools\grtest.cpp /Fobuild\grtest.obj /Febuild\grtest.exe || goto fail
>> "%LOG%" echo BUILD SUCCEEDED: %CD%\build\gpurender_cuda8.dll
>> "%LOG%" echo BUILD SUCCEEDED: %CD%\build\grtest.exe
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
