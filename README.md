# NOWA-Engine

![](images/NOWA_1.png)

Games fascinated me even as a child. I was keen on understanding how a game does work behind the scenes. So I started to study media and computing to lay the foundations.

During my study, I started to develop an application in C++ to ease the creation of graphical simulations.
At that time I was inspired by Advanced Ogre Framework. Henceforward, all my projects where developed using the OgreBaseArchitecture, which is an DLL and can be linked to applications.
This had also the effect, that the OgreBaseArchitecture had been extended bit by bit. Now a few years have passed since 2010 and the engine is still growing. I re-branded the name to NOWA-Engine (NativeObjectWorldArchitecture-Engine).
NOWA is a word play for the same polish word, which means ‘new’. Put It in another words: from something old, something new emerges like a star that explodes in a nova creating something new.

The idea of the NOWA-Engine is to ease the development of games as far as possible, so the engine is as generic as possible.
Thus a lot of design patterns are used in the engine like Observer-, Eventing system with delegate functions, generic factory-, Composite-, State-, Strategy-, Singleton-, Null-Object-pattern, Curiously recurring template pattern etc.
The NOWA-Engine is intended for C++ developer and Designer with basic knowledge of the scripting language Lua.
The developer can concentrate on a higher level building a game without the need of taking care of lower level issues.
The NOWA-Engine became a hobby project and will be extended in future.

## NOWA-Engine features (overview)
- **Two-thread architecture**: game logic, physics and Lua run on the logic thread, Ogre-Next, MyGUI and all rendering on a separate render thread (GraphicsModule with render commands, lock free interpolated transforms)
- **Ogre-Next** rendering: PBS/Unlit/Terra datablocks, HDR, atmosphere, workspaces, planar reflections, decals, lens flares, IES/area lights, instant radiosity
- **Component system**: GameObjects are built from more than 150 components (core components plus plugin components), every component is accessible from Lua
- **Lua scripting** (LuaScriptComponent): game logic is written completely in Lua, scripts can be changed and activated on the fly, generated Lua API (NOWA_Api.lua) for intellisense
- **Physics** (Newton Dynamics 4 via OgreNewt): active/kinematic/compound/destructable bodies, joints, ragdolls, buoyancy and water volumes, explosions, triggers, physics player controllers, vehicles (simple and complex), crumbling objects
- **Animation**: skeletal animation blending, ragdoll/animation mixing, IK solver and effectors, morph animations, timelines and animation sequences
- **AI**: steering behaviours, Lua driven AI states and goal-oriented AI (AiLuaComponent, AiLuaGoalComponent), Recast/Detour navigation meshes incl. crowds, 2D chaser AI for platformers
- **Procedural generation**: planets, terrain, mountains, trees, foliage volumes, cities, dungeons, mazes, roads, stairs, pipes, walls, platforms, blocks and more
- **Planets and space**: UniversumComponent (solar systems with orbits, landing on planets, flying between them), PlanetTerra with LOD, planet oceans, planet foliage streaming, per planet atmosphere with day/night cycle and volumetric clouds
- **Water and effects**: ocean, 2D water surfaces, water foam, underwater, volumetric clouds, fog, fog clouds, distortion, keyhole, wind, SSAO, particle effects (ParticleFX)
- **GUI** with MyGUI: HUD components, minimap and exploration map, speech bubbles and dialogue decisions, inventory, virtual keyboard/numpad, gamepad navigation
- **Input**: keyboard, mouse and gamepad with configurable key mapping, split screen
- **Sound** with OpenAL (OgreAL): 3D sounds, music and sound queues
- **Game infrastructure**: app states, save/load and game progress, translations, scene import/export (DotScene), deployment of resources, networking with RakNet
- **Platforms**: Windows, runs on the Steam Deck

For more information see [http://www.lukas-kalinowski.com/Homepage/?page_id=1631](http://www.lukas-kalinowski.com/Homepage/?page_id=1631)

# NOWA-Design

![](images/NOWA_Design_1.png)

The NOWA-Design editor uses the NOWA-Engine intensively. The editor can be used to create complex virtual environments. The speciality is its ability to test everything at runtime. The user may create a world add some GameObjects arm the GameObjects with some components to obtain some abilities like physics behaviors or particle effects, sounds etc. When the user presses the “Play” button. Everything will be rendered in realtime and the user may interact with the GameObjects. By pressing the “Stop” button everything will be placed in an “undo”-step to its stage before the simulation has happened. The biggest feature is that the LuaScriptComponent, that can be used for any game object, adding custom behavior at runtime, which is demonstrated in the video below “NOWA Design LuaScript AreaOfInterest”. The NOWA-Design editor has a lot of functionalities. Some will be listed below:

- Ogre-Next workspace management to create and change workspaces for “Physically Based Shading” (PBS), skies and sky-reflections at realtime, HDR, Atmosphere
- Play and Stop: test everything at runtime, after stopping everything is reset by an undo step
- Full integrated undo/redo functionality (also for camera position/orientation and GameObject selection)
- Gizmo in order to help transform GameObjects
- Several GameObject place modes like stacking and orientated stacking, also on planets
- Creation of GameObject-groups and store them. So that complex scenarios can be created bit by bit
- More than 150 components which can be added to GameObjects and activated
- Procedural components (planets, mountains, trees, cities, dungeons, roads ...) that can be generated and adjusted directly in the editor
- Possibility to write own components with lua integration and plugin deployment
- Possibility to write own Component Plugins in C++, also with Lua integration
- Possibility to create a C++ template project out of NOWA-Design for own game development
- Lua Api documentation within the editor
- Lua error feedback integrated in the editor
- Interface for Lua scripting and on the fly activation of the scripts
- Recast pathfinding integration
- Terra integration and terrain editing and painting with undo/redo
- Mesh editing and mesh modification components
- Minimap and exploration map components
- Cooperation with NOWALuaScript for Lua editing (see below)

# Prehistoric Lax



I am developing my own game **Prehistoric Lax** with the NOWA-Engine and NOWA-Design. It is a 2.5D cartoon Metroidvania platformer with a point-and-click heart: you play Lax in a prehistoric world full of dinosaurs, explore connected levels, solve puzzles, find secrets and use verbs like look, use and talk to interact with the world. The engine part is C++/Ogre-Next, the whole gameplay is written in Lua.

<img width="1920" height="1080" alt="Trailer2_Miniatur_1920x1080" src="https://github.com/user-attachments/assets/0c9bb9c1-fb36-4a5c-9187-43f2d6f23b6a" />

The game is in development and listed on Steam as "Coming Soon". If you like it, a wishlist helps a lot:
[https://store.steampowered.com/app/5440290/](https://store.steampowered.com/app/5440290/)

The game files (Lua scripts, scenes) can be found in **media/Projects/PrehistoricLax**. The game is licensed separately, see below.

# Deep Wiki
- [https://app.devin.ai/org/laxx18/wiki/Laxx18/NOWA-Engine?branch=main#10.2](Deep Wiki Link)
- [https://app.devin.ai/](Deep Wiki Ask)


# Demos
See: [http://www.lukas-kalinowski.com/Homepage/?page_id=1787](http://www.lukas-kalinowski.com/Homepage/?page_id=1787)

Or youtube Playlist: [https://youtube.com/playlist?list=PLCCw5b3se2qc&si=1aVUL2KFTDN9ng5Q](https://youtube.com/playlist?list=PLCCw5b3se2qc&si=1aVUL2KFTDN9ng5Q)

# How to get and build
- You need visual studio
- git clone origin git@github.com:Laxx18/NOWA-Engine.git
- On Windows open start menu and type: **Environment Variables**. Open the dialog.
- Click on the **Environment Variables** button.
- Create a new variable called **NOWA** and set the path to your cloned project directory.
- Navigate to the **NOWA_Engine** folder and open the **NOWA_Engine.sln** solution.
- Build all projects for release or debug mode in x64.
- If somehow a project does not build. Build it separately.
- Navigate further down to the **plugins** folder and open the **plugins.sln** solution.
- Build all projects for release or debug mode in x64.

# How to start
- Navigate to the bin\Release folder and open the **NOWA_Design.exe**.
- The first time a graphics dialog does appear in which you can set some settings.
- For best NOWA-Design work, set **Full Screen** to **No**.
- If you want to change some settings in future. Just delete the **ogre.cfg** file.
- Click on **File**->**Open**->**Project1**->**Scene1.scene**
- This is just an small example scene.

# Setup NOWA-Lua Api and ide (alternative: ZeroBrane Studio)
- Each time you build the NOWA-Engine in the bin/Release folder a **NOWA_Api.lua** file is generated.
- This file can be used e.g. for **ZeroBrane Studio**, which is a lua ide. See [https://studio.zerobrane.com/](https://studio.zerobrane.com/)
- Install the studio.
- Navigate to **C:\Users\(yourUserName)\.zbstudio\user.lua**
- Set the following content
```
api = {'NOWA_Api'}
interpreter = "NOWA_Api"
autoanalyzer = true
acandtip.fillups = ".("
acandtip.ignorecase = true
acandtip.strategy = 1
outline.showcompact = false
outline.showflat = false
staticanalyzer.infervalue = true
staticanalyzer.luacheck = true
acandtip.nodynwords = false
acandtip.startat = 4
editor.tabwidth = 4
styles = loadfile('cfg/tomorrow.lua')('Tomorrow')
styles.indicator.fncall.fg = {240,0,0}
-- to change the type of the indicator used for function calls
styles.indicator.fncall.st = wxstc.wxSTC_INDIC_HIDDEN
```
- Paste the **NOWA_Api.lua** to the folder 'C:/Program Files (x86)/ZeroBraneStudio/api/lua/NOWA_Api.lua'. **Note:**: You may have different install location.

# NOWALuaScript
- I wrote my own Lua editor **NOWALuaScript**, because no editor out there had suitable intellisense for the NOWA Lua API. I use it myself for all Lua scripts, including the whole gameplay of Prehistoric Lax.
- It reads the generated **NOWA_Api.lua** and offers intellisense, autocompletion and function descriptions for the NOWA classes and components. Lua runtime errors from NOWA-Design are shown directly in the editor. It works together with NOWA-Design, but can also be used as a standalone app for other projects.
- It is recommended to use NOWALuaScript. See its readme for detailed infos: [https://github.com/Laxx18/NOWALuaScript](https://github.com/Laxx18/NOWALuaScript)

# Issues when starting the NOWA-Design
- If somehow the NOWA-Design does not start because some plugins are missing, just delete in the bin/Release or Debug folder the corresponding plugins in the **plugins.cfg** file.
- Alternatively you can just put a hash (#) for each to be deactivated plugin line.

# License
MIT, see [LICENSE](LICENSE). Third-party libraries and media keep their own licenses, see [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md). The game Prehistoric Lax is licensed separately, see [PrehistoricLax/LICENSE.md](PrehistoricLax/LICENSE.md).
