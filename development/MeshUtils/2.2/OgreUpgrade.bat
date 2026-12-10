@echo off
setlocal
title Ogre Mesh Safe Converter

set "ROOT=%~dp0"
set "TOOL=%ROOT%development\MeshUtils\2.2\OgreMeshTool.exe"
set "MODELS=%ROOT%media\models"

echo.
echo ==========================================
echo   OGRE SAFE MESH CONVERSION (RECURSIVE)
echo ==========================================
echo.
echo Tool  : %TOOL%
echo Models: %MODELS%
echo.

if not exist "%TOOL%" (
    echo ERROR: OgreMeshTool.exe not found!
    pause
    exit /b 1
)

if not exist "%MODELS%" (
    echo ERROR: Models folder not found!
    pause
    exit /b 1
)

echo STEP 1: Normalizing meshes...
echo.
for /r "%MODELS%" %%f in (*.mesh) do (
    echo [Normalize] %%f
    "%TOOL%" -U "%%f"
)
echo.

echo STEP 2: Generating tangents...
echo.
for /r "%MODELS%" %%f in (*.mesh) do (
    echo [Tangents] %%f
    "%TOOL%" -t -ts 4 "%%f"
)
echo.

echo STEP 3: Converting to v2 format...
echo.
for /r "%MODELS%" %%f in (*.mesh) do (
    echo [Convert v2] %%f
    "%TOOL%" -v2 -e "%%f"
)
echo.

echo STEP 4: Converting skeletons...
echo.
for /r "%MODELS%" %%f in (*.skeleton) do (
    echo [Skeleton] %%f
    "%TOOL%" "%%f"
)

echo.
echo ==========================================
echo SAFE conversion complete.
echo ==========================================
echo.
pause
endlocal