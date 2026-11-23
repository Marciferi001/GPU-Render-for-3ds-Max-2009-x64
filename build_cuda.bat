@echo off
rem ===================================================================
rem  GPU Render - CUDA back end build (gpurender_cuda.dll)
rem  Needs: CUDA Toolkit 8.0 and Visual Studio 2015 (C++ tools).
rem  Output: build\gpurender_cuda.dll, log in build_cuda.log
rem ===================================================================
setlocal
pushd "%~dp0"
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
call "%VS140COMNTOOLS%..\..\VC\vcvarsall.bat" amd64 >> "%LOG%" 2>&1
set "PATH=%CUDA_PATH_V8_0%\bin;%PATH%"
nvcc --version >> "%LOG%" 2>&1

if not exist build mkdir build

rem sm_20 = Fermi (Quadro 6000). The compute_20 PTX lets newer GPUs
rem JIT-compile it too, useful for testing elsewhere.
call :step nvcc -O3 -m64 --shared -o build\gpurender_cuda.dll cuda\gpukernel.cu -I. -gencode arch=compute_20,code=sm_20 -gencode arch=compute_20,code=compute_20 -Wno-deprecated-gpu-targets -cudart static -use_fast_math -Xcompiler "/MT /O2 /EHsc" -Xptxas -v || goto fail

>> "%LOG%" echo.
>> "%LOG%" echo BUILD SUCCEEDED: %CD%\build\gpurender_cuda.dll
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
