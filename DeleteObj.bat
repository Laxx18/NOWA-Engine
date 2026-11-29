@echo off
echo Deleting all .obj .pch files recursively from: %CD%
echo.

del /s /q *.obj
del /s /q *.pch

echo.
echo Done. All .obj .pch files deleted.
pause