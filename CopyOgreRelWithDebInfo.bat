@echo off

REM Copies the RelWithDebInfo build of Ogre (optimized like Release, plus .pdb symbols) into the Release folder of NOWA-Engine.
REM With the .pdb next to the .dll, the debugger shows Ogre function names in the call stack of a Release crash.

set SRC_LIB=E:\Ogre2.2SDK\VCBuild\lib\relwithdebinfo
set SRC_BIN=E:\Ogre2.2SDK\VCBuild\bin\relwithdebinfo

set DST_LIB_RELEASE=.\bin\Release\libs
set DST_BIN_RELEASE=.\bin\Release

REM =========================
REM RELEASE LIBS (from RelWithDebInfo)
REM =========================

copy /Y "%SRC_LIB%\OgreHlmsPbs.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreHlmsPbs.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreHlmsUnlit.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreHlmsUnlit.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreMain.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreMain.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreMeshLodGenerator.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreMeshLodGenerator.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreOverlay.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreOverlay.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgrePlanarReflections.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgrePlanarReflections.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\Plugin_ParticleFX2.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\Plugin_ParticleFX2.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\RenderSystem_Direct3D11.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\RenderSystem_Direct3D11.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\RenderSystem_GL3Plus.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\RenderSystem_GL3Plus.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\RenderSystem_NULL.exp" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\RenderSystem_NULL.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreAtmosphere.lib" "%DST_LIB_RELEASE%\"
copy /Y "%SRC_LIB%\OgreSceneFormat.lib" "%DST_LIB_RELEASE%\"

REM =========================
REM RELEASE DLLS + PDBS (all Ogre*, Plugin_*, RenderSystem_* of the RelWithDebInfo build)
REM The .cfg files of the Ogre build folder are NOT copied, NOWA has its own.
REM =========================

copy /Y "%SRC_BIN%\Ogre*.dll" "%DST_BIN_RELEASE%\"
copy /Y "%SRC_BIN%\Ogre*.pdb" "%DST_BIN_RELEASE%\"
copy /Y "%SRC_BIN%\Plugin_*.dll" "%DST_BIN_RELEASE%\"
copy /Y "%SRC_BIN%\Plugin_*.pdb" "%DST_BIN_RELEASE%\"
copy /Y "%SRC_BIN%\RenderSystem_*.dll" "%DST_BIN_RELEASE%\"
copy /Y "%SRC_BIN%\RenderSystem_*.pdb" "%DST_BIN_RELEASE%\"

REM =========================
REM SDK MIRROR (directory copy still needs xcopy)
REM =========================

xcopy "E:\Ogre2.2SDK\OgreMain" ".\external\Ogre2.2SDK\OgreMain" /E /Y /I /Q
xcopy "E:\Ogre2.2SDK\Components" ".\external\Ogre2.2SDK\Components" /E /Y /I /Q
xcopy "E:\Ogre2.2SDK\PlugIns" ".\external\Ogre2.2SDK\PlugIns" /E /Y /I /Q
xcopy "E:\Ogre2.2SDK\RenderSystems" ".\external\Ogre2.2SDK\RenderSystems" /E /Y /I /Q
xcopy "E:\Ogre2.2SDK\Samples" ".\external\Ogre2.2SDK\Samples" /E /Y /I /Q
xcopy "E:\Ogre2.2SDK\VCBuild\include" ".\external\Ogre2.2SDK\VCBuild\include" /E /Y /I /Q

exit /b 0
