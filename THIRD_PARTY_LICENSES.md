# NOWA-Engine - Third Party Licenses and Credits

This part lists what every game made with the NOWA-Engine contains: the software libraries, the media of the engine and the fonts.

<!-- Engine part (NOWA root). The deploy merges it after <NOWA root>/<ProjectName>/THIRD_PARTY_LICENSES.md into THIRD_PARTY_LICENSES.txt.
     Only enter here what the engine always ships (fullCopyFolders, engineSeedNames in DeployResourceModule.cpp). Game assets belong into the game file. -->

---

## A. Software libraries

| Library | Author | License | Source |
|---|---|---|---|
| NOWA-Engine | Lukas Kalinowski | LGPL-3.0 + NOWA addendum | http://www.lukas-kalinowski.com/Homepage/?page_id=23 |
| Ogre-Next | Torus Knot Software Ltd / OGRE Team | MIT | https://www.ogre3d.org |
| MyGUI | MyGUI Team | MIT | http://mygui.info |
| Newton Dynamics | Julio Jerez, Alain Suero | zlib | https://github.com/MADEAPPS/newton-dynamics |
| OgreAL (modified by Lukas Kalinowski) | OgreAL contributors | LGPL-2.1 | source included: licenses/source/OgreAL |
| OpenAL Soft | Chris Robinson and contributors | LGPL | https://github.com/kcat/openal-soft |
| freealut | ALUT contributors | LGPL | https://github.com/vancegroup/freealut |
| libogg / libvorbis | Xiph.Org Foundation | BSD-3-Clause | https://xiph.org |
| kiss-fft | Mark Borgerding | BSD-3-Clause | https://github.com/berndporr/kiss-fft |
| Lua | Lua.org, PUC-Rio | MIT | https://www.lua.org |
| luabind | Daniel Wallin, Arvid Norberg | MIT | http://luabind.sourceforge.net |
| RakNet | Oculus VR, Inc. | BSD | https://github.com/facebookarchive/RakNet |
| Function Parser for C++ (fparser) | Juha Nieminen, Joel Yliluoma | LGPL-3.0 | https://github.com/strmtk/fparser |
| ik | TheComet | MIT | https://github.com/TheComet/ik |
| OgreProcedural | OgreProcedural contributors | MIT | https://github.com/OGRECave/ogre-procedural |
| OgreRecast (Recast & Detour) | Jonas Hauquier / Mikko Mononen | MIT / zlib | https://github.com/recastnavigation/recastnavigation |
| ParticleUniverse | Henry van Merode | MIT | https://github.com/OGRECave/particleuniverse |
| TinyXML | Lee Thomason | zlib | http://www.grinninglizard.com/tinyxml/ |
| OIS | Wrecked Games / OIS contributors | zlib | https://github.com/wgois/OIS |
| Boost | Boost contributors | Boost Software License 1.0 | https://www.boost.org |
| RapidJSON | THL A29 Limited, a Tencent company | MIT | https://github.com/Tencent/rapidjson |
| Remotery | Celtoys Ltd | Apache-2.0 | https://github.com/Celtoys/Remotery |
| OpenVR (openvr_api.dll) | Valve Corporation | BSD-3-Clause | https://github.com/ValveSoftware/openvr |
| AMD GPU Services (amd_ags_x64.dll) | Advanced Micro Devices, Inc. | MIT | https://github.com/GPUOpen-LibrariesAndSDKs/AGS_SDK |
| ANGLE (libEGL.dll) | The ANGLE Project Authors | BSD-3-Clause | https://chromium.googlesource.com/angle/angle |
| D3DCompiler (d3dcompiler_47.dll) | Microsoft Corporation | Windows SDK redistributable | https://learn.microsoft.com/windows/win32/directx-sdk--august-2009- |


**LGPL notice:** NOWA-Engine, OgreAL, OpenAL Soft, freealut and fparser are used as separate dynamic libraries (DLLs)
and can be replaced by the user. The source code of the versions used, including the modifications to OgreAL,
is included in this game folder: licenses/source/OgreAL.
The unmodified OpenAL Soft, freealut and fparser sources are available at the links above.

---

## B. Engine media

| Asset | Author | License | Source |
|---|---|---|---|
| NOWA engine media (media/NOWA) | Lukas Kalinowski | own work | - |
| step0.wav, Jump1.wav | Lukas Kalinowski | own recordings (edited with Audacity) | - |
| Sky cubemap (bones_of_earth_cube.dds) | OGRE SDK sample media | MIT (OGRE) | https://www.ogre3d.org |
| Ogre-Next Hlms lookup textures (media/2.0/scripts/materials/Common: brtfLutDfg.dds, ltcMatrix0.dds, ltcMatrix1.dds, LDR_R_0.png) | Torus Knot Software Ltd / OGRE Team | MIT (OGRE) | https://www.ogre3d.org |
| OGRE sample textures (media/materials/textures: 1d_debug, 1D_Noise, 8x8PagesSplotches2, ASCII, distort_deriv, GlassRoughness, GlassRoughness2, MRAMOR-bump, MRAMOR6X6, MtlPlat2, NMBalls, NMBumpsOut, nm_bk, nm_up, NoiseVolume, Random3D, Rocks_Diffuse, Rocks_Normal, Rocks_Spec, Sepia1D, smokecolors, steelhead, WaterNormal1) | OGRE SDK sample media | MIT (OGRE) | https://www.ogre3d.org |
| NOWA editor and user interface media (media/MyGUI_Media, NOWA fonts NOWA_*_Font, console_texture.png) | Lukas Kalinowski | own work | - |
| MyGUI default skins and images (MyGUI_*.png, MessageBoxIcons, MicroFont, BackgroundTile, ButtonExpandSkin, Colours) | MyGUI Team | MIT | http://mygui.info |
| Particle textures (media/ParticleFX2), from the ParticleUniverse sample media, partly own work | Henry van Merode / Lukas Kalinowski | MIT (ParticleUniverse) / own work | https://github.com/OGRECave/particleuniverse |
| Crystal Clear icons (Crystal_Clear_*.png) | Everaldo Coelho | LGPL-2.1 | https://commons.wikimedia.org/wiki/Crystal_Clear |

---

## C. Fonts

| Font | Author | License | Source |
|---|---|---|---|
| Blue Highway (bluehigh, bluebold, bluecond) | Ray Larabie (Typodermic Fonts) | Larabie Fonts freeware license | https://typodermicfonts.com |
| clacon, cuckoo, ctrl_freak | OGRE SDK sample media | MIT (OGRE) | https://www.ogre3d.org |
| Inconsolata (Inconsolata-Regular.ttf, Inconsolata-Bold.ttf) | Raph Levien | SIL Open Font License 1.1 | https://github.com/googlefonts/Inconsolata |
| DejaVu Sans (DejaVuSans*.ttf and the MyGUI fonts generated from it) | DejaVu fonts team, based on Bitstream Vera | Bitstream Vera / DejaVu Fonts License (free) | https://dejavu-fonts.github.io/License.html |

---

## D. License texts
- GNU LGPL 2.1: https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html
- GNU LGPL 3.0: https://www.gnu.org/licenses/lgpl-3.0.html
- MIT: https://opensource.org/license/mit
- zlib: https://opensource.org/license/zlib
- BSD-3-Clause: https://opensource.org/license/bsd-3-clause
- CC0 1.0: https://creativecommons.org/publicdomain/zero/1.0/
- CC BY 3.0: https://creativecommons.org/licenses/by/3.0/
- CC BY 4.0: https://creativecommons.org/licenses/by/4.0/
- CC BY-SA 3.0: https://creativecommons.org/licenses/by-sa/3.0/
- Apache 2.0: https://www.apache.org/licenses/LICENSE-2.0
- Boost Software License 1.0: https://www.boost.org/LICENSE_1_0.txt
- SIL Open Font License 1.1: https://openfontlicense.org
- DejaVu Fonts License: https://dejavu-fonts.github.io/License.html

The full LGPL texts are shipped in the licenses folder: LGPL-2.1.txt (OgreAL), LGPL-3.0.txt (fparser), OpenAL-Soft_COPYING.txt.
