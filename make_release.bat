@echo off
rem ===================================================================
rem  GPU Render - release package
rem
rem  Usage:  make_release.bat [version]       (default version: 3.0)
rem
rem  Run after build.bat and build_cuda.bat. Makes
rem     Release\GPURender-<version>\        the files below
rem     Release\GPURender-<version>.zip     the same, zipped (for GitHub Releases)
rem  with:
rem     plugins\gpurender.dlr, plugins\gpurender_cuda8.dll (+ _cuda11, _cuda12 if built; the experimental _optix DLL is never packed),
rem     plugins\grtest.exe and gpurender_bench.grs (scene-file test program and its benchmark)
rem                                                          (one build: they go together)
rem     scripts\*.ms, *.py                                   (MAXScript tools, Blender smoke exporter)
rem     docs\GPU_Render_Documentation.pdf  (or the .md and its images if there is no PDF)
rem     LICENSE, NOTICE.md, README.txt, SHA256SUMS.txt
rem  Release\ is not in git (see .gitignore).
rem ===================================================================
setlocal
pushd "%~dp0"
set "VER=%~1"
if "%VER%"=="" set "VER=3.0"
set "NAME=GPURender-%VER%"
set "DST=Release\%NAME%"

if not exist "build\gpurender.dlr" ( echo ERROR: build\gpurender.dlr not found - run build.bat first. & goto fail )
if not exist "build\gpurender_cuda8.dll" ( echo ERROR: build\gpurender_cuda8.dll not found - run build_cuda.bat first. & goto fail )

if exist "%DST%" rmdir /s /q "%DST%"
if exist "Release\%NAME%.zip" del /q "Release\%NAME%.zip"
mkdir "%DST%\plugins" "%DST%\scripts" "%DST%\docs" || goto fail

copy /y "build\gpurender.dlr" "%DST%\plugins\" >nul || goto fail
copy /y "build\gpurender_cuda8.dll" "%DST%\plugins\" >nul || goto fail
if exist "build\gpurender_cuda11.dll" copy /y "build\gpurender_cuda11.dll" "%DST%\plugins\" >nul
if exist "build\gpurender_cuda12.dll" copy /y "build\gpurender_cuda12.dll" "%DST%\plugins\" >nul
if exist "build\grtest.exe" copy /y "build\grtest.exe" "%DST%\plugins\" >nul
if exist "tests\data\gpurender_bench.grs" copy /y "tests\data\gpurender_bench.grs" "%DST%\plugins\" >nul
copy /y "scripts\*.ms" "%DST%\scripts\" >nul
copy /y "scripts\*.py" "%DST%\scripts\" >nul
copy /y "scripts\*.grv" "%DST%\scripts\" >nul
if exist "docs\GPU_Render_Documentation.pdf" (
    copy /y "docs\GPU_Render_Documentation.pdf" "%DST%\docs\" >nul
) else (
    copy /y "docs\GPU_Render_Documentation.md" "%DST%\docs\" >nul
    if exist "docs\img" xcopy /e /i /q /y "docs\img" "%DST%\docs\img" >nul
)
copy /y LICENSE "%DST%\" >nul
copy /y NOTICE.md "%DST%\" >nul

> "%DST%\README.txt" (
    echo GPU Render %VER% for 3ds Max 2009 x64
    echo.
    echo Install
    echo   1. Close 3ds Max.
    echo   2. Copy all files from plugins\ into the 3ds Max 2009 plugins folder
    echo      ^(for example C:\Program Files\Autodesk\3ds Max 2009\plugins^).
    echo      They are one build: always replace them together. An old
    echo      gpurender_cuda.dll from 2.0 there is no longer used ^(now gpurender_cuda8.dll^).
    echo   3. Start Max, open Render Setup, Common tab, Assign Renderer, and pick
    echo      GPU Render for Production ^(and ActiveShade if you like^).
    echo.
    echo Requirements
    echo   An NVIDIA graphics card with CUDA ^(Fermi / compute 2.0 or newer^) and a
    echo   driver that supports CUDA 8. Without one, GPU Render renders on the CPU
    echo   ^(Render on CPU in its panel^).
    echo.
    echo Bug reports
    echo   In Max's MAXScript Listener run  GPURender.deviceReport^(^)  - it lists your GPUs and
    echo   driver and times a short benchmark ^(gpurender_bench.grs^) on each GPU; the text is also
    echo   in %%TEMP%%\gpurender_report.txt. Without Max: run  plugins\grtest.exe --report  in a
    echo   command window. Paste the report into the GitHub issue.
    echo.
    echo Scripts
    echo   scripts\*.ms are MAXScript tools ^(demos, material library, converter, scatter, ocean, smoke^): run them from
    echo   MAXScript ^> Run Script, or copy them into Max's scripts folder.
    echo   GPURender_Blender_Smoke.py runs in Blender: it exports smoke and fire for GPURender_Smoke.ms.
    echo.
    echo Documentation: docs\. Licence: LICENSE; third-party notices: NOTICE.md.
    echo SHA256SUMS.txt lists the files' SHA-256 checksums.
)

powershell -NoProfile -Command "$d='%DST%'; Get-ChildItem -Recurse -File $d | Where-Object { $_.Name -ne 'SHA256SUMS.txt' } | ForEach-Object { (Get-FileHash -Algorithm SHA256 $_.FullName).Hash.ToLower() + '  ' + $_.FullName.Substring((Resolve-Path $d).Path.Length + 1) } | Set-Content -Encoding ascii (Join-Path $d 'SHA256SUMS.txt')" || goto fail
rem Zip with forward slashes in the entry names (Windows PowerShell 5's
rem Compress-Archive writes backslashes, which other unzippers keep in the names).
powershell -NoProfile -Command "Add-Type -AssemblyName System.IO.Compression.FileSystem; $src = (Resolve-Path 'Release\%NAME%').Path; $zip = Join-Path (Get-Location).Path 'Release\%NAME%.zip'; $z = [IO.Compression.ZipFile]::Open($zip, 'Create'); Get-ChildItem -Recurse -File $src | ForEach-Object { $rel = '%NAME%/' + $_.FullName.Substring($src.Length + 1).Replace('\', '/'); [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z, $_.FullName, $rel) }; $z.Dispose()" || goto fail

echo Release package: %CD%\Release\%NAME%.zip
popd
exit /b 0

:fail
echo RELEASE FAILED
popd
exit /b 1
