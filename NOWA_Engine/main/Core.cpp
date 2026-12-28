#include "NOWAPrecompiled.h"
#include "Core.h"
#include "NOWAPlatform.h"

#include "Compositor/OgreCompositorManager2.h"
#include "OgreAbiUtils.h"
#include "OgreArchiveManager.h"
#include "OgreDataStream.h"
#include "OgreFrameStats.h"
#include "OgreHlmsDiskCache.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbs.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreHlmsUnlit.h"
#include "OgreMesh2Serializer.h"
#include "OgreRectangle2D.h"
#include "ParticleSystem/OgreParticleSystemManager2.h"

#include "ocean/Ocean.h"
#include "ocean/OgreHlmsOcean.h"
#include "utilities/MovableText.h"

#include "Events.h"
#include "ProcessManager.h"
#include "main/AppStateManager.h"
#include "main/InputDeviceCore.h"
#include "modules/InputDeviceModule.h"
#include "utilities/MathHelper.h"

#include "OgreHlmsTerra.h"
#include "shader/HlmsRim.h"
#include "shader/HlmsRiverOcean.h"
#include "shader/HlmsWind.h"

// Lua console
#include "console/LuaConsole.h"
#include "modules/LuaScriptApi.h"
#include "modules/OgreALModule.h"

#include <Shlwapi.h>
#include <direct.h>
#include <shlobj.h>
#pragma comment(lib, "shlwapi.lib")

#include <signal.h>

#include <boost/algorithm/string.hpp>
#include <boost/archive/iterators/base64_from_binary.hpp>
#include <boost/archive/iterators/binary_from_base64.hpp>
#include <boost/archive/iterators/transform_width.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>

#ifdef WIN32
#include <WindowsIncludes.h>
#include <tlhelp32.h>

#include <psapi.h>
#include <shellapi.h>
#include <tchar.h>
#include <windows.h>

#include <DbgHelp.h>
#pragma comment(lib, "dbghelp.lib")

#pragma comment(lib, "shell32")
#else
#include <X11/Xlib.h>
#include <dlfcn.h>
#endif

#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
#include "../res/resource.h"
#endif

#if OGRE_PROFILING
#include "OgreProfiler.h"
#endif

namespace
{
#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
    // Attention: Fullscreen is a borderless window, which covers the whole monitor, instead of exclusive fullscreen.
    // Exclusive fullscreen (D3D11 swap chain fullscreen state + WS_EX_TOPMOST) makes alt+tab unreliable and covers even the task manager,
    // so a hanging application could only be stopped by switching off the PC. A borderless window is never topmost, so alt+tab and the task manager always work.
    RECT getBorderlessMonitorRect(HWND hwnd)
    {
        RECT rect = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};

        HMONITOR monitor = nullptr;
        if (nullptr != hwnd)
        {
            monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
        }
        else
        {
            POINT origin = {0, 0};
            monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
        }

        MONITORINFO monitorInfo;
        monitorInfo.cbSize = sizeof(MONITORINFO);
        if (nullptr != monitor && FALSE != GetMonitorInfo(monitor, &monitorInfo))
        {
            rect = monitorInfo.rcMonitor;
        }
        return rect;
    }

    // Attention: Must be called on the thread, which created the window (the logic/main thread, which also runs the message pump).
    // Called from the render thread, SetWindowLongPtr/SetWindowPos would send messages to the main thread and could deadlock, while it waits in enqueueAndWait.
    void applyBorderlessFullscreenWindow(HWND hwnd, bool fullscreen, const Ogre::String& borderType, unsigned int windowedWidth, unsigned int windowedHeight)
    {
        if (nullptr == hwnd)
        {
            return;
        }

        const RECT monitorRect = getBorderlessMonitorRect(hwnd);
        const int monitorWidth = monitorRect.right - monitorRect.left;
        const int monitorHeight = monitorRect.bottom - monitorRect.top;

        LONG_PTR style = GetWindowLongPtr(hwnd, GWL_STYLE);
        LONG_PTR exStyle = GetWindowLongPtr(hwnd, GWL_EXSTYLE);

        // Never topmost, so that alt+tab and the task manager always work
        exStyle &= ~static_cast<LONG_PTR>(WS_EX_TOPMOST);
        style &= ~static_cast<LONG_PTR>(WS_OVERLAPPEDWINDOW | WS_POPUP);

        int left = monitorRect.left;
        int top = monitorRect.top;
        int outerWidth = monitorWidth;
        int outerHeight = monitorHeight;

        if (true == fullscreen)
        {
            style |= WS_POPUP;
        }
        else
        {
            // Same styles as the window has been created with, see the "border" param in Core::initialise
            if ("fixed" == borderType)
            {
                style |= WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
            }
            else
            {
                style |= WS_POPUP;
            }

            RECT windowRect = {0, 0, static_cast<LONG>(windowedWidth), static_cast<LONG>(windowedHeight)};
            AdjustWindowRectEx(&windowRect, static_cast<DWORD>(style), FALSE, static_cast<DWORD>(exStyle));
            outerWidth = windowRect.right - windowRect.left;
            outerHeight = windowRect.bottom - windowRect.top;

            // Centered on the monitor
            left = monitorRect.left + (std::max)(0, (monitorWidth - outerWidth) / 2);
            top = monitorRect.top + (std::max)(0, (monitorHeight - outerHeight) / 2);
        }

        SetWindowLongPtr(hwnd, GWL_STYLE, style | WS_VISIBLE);
        SetWindowLongPtr(hwnd, GWL_EXSTYLE, exStyle);
        SetWindowPos(hwnd, HWND_NOTOPMOST, left, top, outerWidth, outerHeight, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
#endif

    void Win32_SetCursorVisible(bool visible)
    {
        if (visible)
        {
            while (ShowCursor(TRUE) < 0)
            {
            }
        }
        else
        {
            while (ShowCursor(FALSE) >= 0)
            {
            }
        }
    }

    void Win32_ResetCursorToArrow()
    {
        ::SetCursor(::LoadCursor(nullptr, IDC_ARROW));
    }

    // Set in Core::initialize to the user data folder. Kept as plain static, because it is used in the crash handler.
    std::string crashLogFilePathName = "crash.log";

    // Copies a file from its legacy location (next to the executable) into the user data folder, if it does not exist there yet.
    // Returns a message for the log (the Ogre log does not exist yet, when this is called).
    Ogre::String migrateLegacyFile(const Ogre::String& legacyFilePathName, const Ogre::String& newFilePathName)
    {
        std::error_code errorCode;
        if (true == std::filesystem::exists(newFilePathName, errorCode) || false == std::filesystem::exists(legacyFilePathName, errorCode))
        {
            return Ogre::String();
        }

        std::filesystem::copy_file(legacyFilePathName, newFilePathName, errorCode);
        if (errorCode)
        {
            return "[Core] Could not migrate legacy file: '" + legacyFilePathName + "' to: '" + newFilePathName + "': " + errorCode.message();
        }
        return "[Core] Migrated legacy file: '" + legacyFilePathName + "' to: '" + newFilePathName + "'. The legacy file is not used anymore and can be deleted.";
    }

    Ogre::String fsPathToOgreString(const std::filesystem::path& p)
    {
#if defined(__cpp_char8_t) && __cpp_char8_t >= 201811L
        // C++20: u8string() returns std::u8string (char8_t)
        const std::u8string u8 = p.u8string();
        return Ogre::String(reinterpret_cast<const char*>(u8.data()), u8.size());
#else
        // C++17: u8string() returns std::string
        return p.u8string();
#endif
    }

    // --- wildcard matching: supports '*' and '?' like "*.png" ---
    static bool wildcardMatch(const char* pattern, const char* str)
    {
        // classic glob match
        while (*pattern)
        {
            if (*pattern == '*')
            {
                // collapse multiple '*'
                while (*pattern == '*')
                {
                    ++pattern;
                }
                if (!*pattern)
                {
                    return true;
                }
                while (*str)
                {
                    if (wildcardMatch(pattern, str))
                    {
                        return true;
                    }
                    ++str;
                }
                return false;
            }
            else if (*pattern == '?')
            {
                if (!*str)
                {
                    return false;
                }
                ++pattern;
                ++str;
            }
            else
            {
                if (*pattern != *str)
                {
                    return false;
                }
                ++pattern;
                ++str;
            }
        }
        return *str == '\0';
    }

    void findFilesRecursive(const Ogre::String& folderPath, const Ogre::String& pattern, std::vector<Ogre::String>& out)
    {
        namespace fs = std::filesystem;
        std::error_code ec;

        fs::path root(folderPath);
        if (!fs::exists(root, ec) || !fs::is_directory(root, ec))
        {
            return;
        }

        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        fs::recursive_directory_iterator end;

        for (; it != end && !ec; it.increment(ec))
        {
            if (!it->is_regular_file(ec))
            {
                continue;
            }

            const fs::path& p = it->path();

            // match against filename, not full path
            const Ogre::String fileName = fsPathToOgreString(p.filename());

            if (pattern.empty() || wildcardMatch(pattern.c_str(), fileName.c_str()))
            {
                // What should you return? Your function name says *FilePathNames*,
                // but your scene function returned filename-only.
                // Choose ONE of these:
                //
                // 1) filename only:
                // out.push_back(fileName);
                //
                // 2) full path:
                out.push_back(fsPathToOgreString(p));
            }
        }
    }

    void findSceneFilesRecursive(const Ogre::String& folderPath, std::vector<Ogre::String>& out)
    {
        namespace fs = std::filesystem;
        std::error_code ec;

        // NOTE: fs::u8path(folderPath) can also be annoying depending on standard lib.
        // This is the most build-stable option across Win/Linux.
        fs::path root(folderPath);

        if (!fs::exists(root, ec) || !fs::is_directory(root, ec))
        {
            return;
        }

        fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
        fs::recursive_directory_iterator end;

        for (; it != end && !ec; it.increment(ec))
        {
            if (!it->is_regular_file(ec))
            {
                continue;
            }

            const fs::path& p = it->path();
            if (p.extension() == ".scene")
            {
                // Keep your old behavior: filename only
                out.push_back(fsPathToOgreString(p.filename()));
            }
        }
    }
}

namespace
{
    // "4x MSAA" -> 4, "None" -> 1. For the Steam Deck limit of the anti aliasing (Core config setup, getAvailableFSAAModes).
    unsigned int getFSAASampleCount(const Ogre::String& fsaaValue)
    {
        const unsigned int samples = static_cast<unsigned int>(std::strtoul(fsaaValue.c_str(), nullptr, 10));
        return samples > 0 ? samples : 1;
    }
}

namespace NOWA
{
    ResourceLoadingListenerImpl::ResourceLoadingListenerImpl()
    {
    }

    ResourceLoadingListenerImpl::~ResourceLoadingListenerImpl()
    {
    }

    Ogre::SharedPtr<Ogre::DataStream> ResourceLoadingListenerImpl::resourceLoading(const Ogre::String& name, const Ogre::String& group, Ogre::Resource* resource)
    {
        // Ogre::DataStreamResourcePtr dataStreamResource = Ogre::Datastream::getSingleton().load(name, group);
        // DataStreamPtr encoded = dataStreamResource->getDataStream();
        // return encoded;
        // Ogre::SharedPtr<Ogre::DataStream> dataStream = Ogre::ResourceGroupManager::getSingletonPtr()->createResource(name, group);
        // return dataStream;
        return Ogre::SharedPtr<Ogre::DataStream>();
    }

    bool ResourceLoadingListenerImpl::grouplessResourceExists(const Ogre::String& name)
    {
        if (name == "_rt.")
        {
            return true;
        }
        return false;
    }

    Ogre::SharedPtr<Ogre::DataStream> ResourceLoadingListenerImpl::grouplessResourceLoading(const Ogre::String& name)
    {
        // Ogre::SharedPtr<Ogre::DataStream> dataStream = Ogre::ResourceGroupManager::getSingletonPtr()->createResource(name);
        // return dataStream;
        return Ogre::SharedPtr<Ogre::DataStream>();
    }

    Ogre::SharedPtr<Ogre::DataStream> ResourceLoadingListenerImpl::grouplessResourceOpened(const Ogre::String& name, Ogre::Archive* archive, Ogre::SharedPtr<Ogre::DataStream>& dataStream)
    {
        return dataStream;
    }

    void ResourceLoadingListenerImpl::resourceStreamOpened(const Ogre::String& name, const Ogre::String& group, Ogre::Resource* resource, Ogre::SharedPtr<Ogre::DataStream>& dataStream)
    {
    }

    bool ResourceLoadingListenerImpl::resourceCollision(Ogre::Resource* resource, Ogre::ResourceManager* resourceManager)
    {
        return false;
    }

    //////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    Core::Core() :
        root(nullptr),
        renderWindow(nullptr),
        myGuiWorkspace(nullptr),
        writeAccessFolder("../../cache/."),
        isGame(true),
        myGui(nullptr),
        myGuiOgrePlatform(nullptr),
        engineResourceListener(nullptr),
        defaultEngineResourceListener(nullptr),
        pluginFactory(nullptr),
        hlmsRegistered(false),
        optionLODBias(2.0f),
        optionTextureFiltering(2),
        optionAnisotropyLevel(4),
        optionQualityLevel(1),
        optionShadowQuality(-1),
        optionShadowFarDistance(0.0f),
        optionSoundVolume(100),
        optionMusicVolume(10),
        optionVoiceEnabled(true),
        optionLogLevel(2),
        optionLuaGroupName("Lua"),
        bShutdown(false),
        startAsServer(false),
        optionAreaOfInterest(0),
        optionPacketSendRate(5),
        optionInterpolationRate(33),
        optionPacketsPerSecond(16),
        optionPlayerColor(0),
        optionUseLuaConsole(true),
        optionUseLuaScript(true),
        requiredDiscSpaceMB(1024),   // 1 Gigabyte
        requiredCPUSpeedMhz(1300),   // 1.3 Ghz,
        requiredRAMPhysicalMB(1024), // 1 Gigabyte
        requiredRAMVirtualMB(512),   // 0.5 Gigabyte
        globalRenderDistance(100.0f),
        optionLanguage(0), // English default
        borderType("none"),
        info(nullptr),
        timeSinceLastStatisticUpdate(0.0f),
        mostLeftNearPosition(Ogre::Vector3::ZERO),
        mostRightFarPosition(Ogre::Vector3::ZERO),
        resourceLoadingListener(nullptr),
        projectEncoded(false),
        useEntityType(false),
        mouseInUse(true),
        steamDeck(false),
        baseListenerContainer(nullptr)
    {
        // Frame rate limit with VSync off. 0 = automatic (default): the refresh rate of the monitor the game runs on (e.g. 144 on a PC monitor,
        // 60 on Steam Deck LCD, 90 on Steam Deck OLED). The GraphicsModule resolves it, so the config file never carries a fixed, machine specific value.
        // A value > 0 is an optional cap, which the GraphicsModule snaps to the refresh rate or an integer fraction of it (else frames judder).
        this->optionDesiredFramesUpdates = 0;

        // Removed: because all camera movements become jerky
#if 0
        // Frame rate limit off by default (open end frame rate on PC, e.g. to find frame drops while profiling; with VSync on, VSync paces anyway).
        // On a Steam Deck (Steam sets the environment variable "SteamDeck=1", also under Proton) the limit is on by default, to save power.
        // The value from the config file ("LimitFrameRate") overrides this default.
        this->optionFrameRateLimitEnabled = false;
        const char* steamDeckEnvironment = std::getenv("SteamDeck");
        if (nullptr != steamDeckEnvironment && Ogre::String("1") == steamDeckEnvironment)
        {
            this->optionFrameRateLimitEnabled = true;
        }
#endif
        // Engine/game constant, NOT a player setting: physics, gameplay and Lua timing depend on the fixed step. Rendering is decoupled
        // via interpolation, so 60 steps are enough for all displays. Not read from/written to the config file anymore.
        // Note: 60 steps are not enough for OgreNewt and physics behaves in a strange manner, hence, set to 120.
        this->optionDesiredSimulationUpdates = 120;

        // On a Steam Deck there is no mouse: the MyGUI pointer stays hidden from the start, see setMouseInUse.
        const char* steamDeckEnvironment = std::getenv("SteamDeck");
        if (nullptr != steamDeckEnvironment && Ogre::String("1") == steamDeckEnvironment)
        {
            this->steamDeck = true;
            this->mouseInUse = false;
        }
    }

    Core::~Core()
    {
        // GraphicsModule::RenderCommand renderCommand = [this]()
        // {

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Starting shutdown");

        if (nullptr != this->baseListenerContainer)
        {
            Ogre::Hlms* hlms = Core::getSingletonPtr()->getOgreRoot()->getHlmsManager()->getHlms(Ogre::HLMS_PBS);
            Ogre::HlmsPbs* pbs = static_cast<Ogre::HlmsPbs*>(hlms);
            pbs->setListener(nullptr);
            delete this->baseListenerContainer;
            this->baseListenerContainer = nullptr;
        }

        if (nullptr != InputDeviceCore::getSingletonPtr() && false == InputDeviceCore::getSingletonPtr()->getKeyboardInputDeviceModules().empty())
        {
            this->saveCustomConfiguration();
        }

        ProcessManager::getInstance()->clearAllProcesses();

        if (nullptr != this->root)
        {
            if (nullptr != Ogre::FontManager::getSingletonPtr())
            {
                OGRE_DELETE Ogre::FontManager::getSingletonPtr();
            }

            auto factoryMovableText = this->root->getMovableObjectFactory("MovableText");
            if (nullptr != factoryMovableText)
            {
                delete factoryMovableText;
            }

            Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();
            Ogre::TextureGpuManager* textureGpuManager = renderSystem->getTextureGpuManager();
            if (nullptr != textureGpuManager)
            {
                textureGpuManager->setTextureGpuManagerListener(nullptr);
            }
        }

        if (nullptr != resourceLoadingListener)
        {
            delete this->resourceLoadingListener;
            this->resourceLoadingListener = nullptr;
        }
        if (nullptr != this->defaultEngineResourceListener)
        {
            delete this->defaultEngineResourceListener;
            this->defaultEngineResourceListener = nullptr;
        }

        if (nullptr == Ogre::Root::getSingletonPtr())
        {
            return;
        }

        if (nullptr != InputDeviceCore::getSingletonPtr())
        {
            InputDeviceCore::getSingletonPtr()->destroyContent();
            delete InputDeviceCore::getSingletonPtr();
        }

        Ogre::CompositorManager2* compositorManager = Ogre::Root::getSingletonPtr()->getCompositorManager2();

        if (nullptr != this->myGuiWorkspace && nullptr != this->root && nullptr != compositorManager)
        {
            this->myGuiOgrePlatform->getRenderManagerPtr()->setSceneManager(nullptr);
            compositorManager->removeWorkspace(this->myGuiWorkspace);
            this->myGuiWorkspace = nullptr;
        }
        try
        {
            this->myGui->shutdown();
        }
        catch (...)
        {
        }
        delete this->myGui;
        this->myGui = nullptr;

        try
        {
            this->myGuiOgrePlatform->shutdown();
        }
        catch (...)
        {
        }
        delete this->myGuiOgrePlatform;
        this->myGuiOgrePlatform = nullptr;

        if (nullptr != this->pluginFactory)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Deleting plugin factory");
            delete this->pluginFactory;
            this->pluginFactory = nullptr;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Deleting pre load params of shader module");

        if (nullptr != this->renderWindow)
        {
            Ogre::WindowEventUtilities::removeWindowEventListener(this->renderWindow, this);
            // input manager is destroyed in windowClosed
            this->windowClosed(this->renderWindow);
        }

        /*if (this->inputManager)	 {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Deleting input manager");
            OIS::InputManager::destroyInputSystem(this->inputManager);
            this->inputManager = nullptr;
            }*/
        if (true == this->optionUseLuaConsole)
        {
            if (LuaConsole::getSingletonPtr())
            {
                NOWA::LuaConsole::getSingletonPtr()->setVisible(false);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Deleting lua console");
                LuaConsole::getSingletonPtr()->shutdown();

                delete LuaConsole::getSingletonPtr();
            }
        }
        if (true == this->optionUseLuaScript)
        {
            LuaScriptApi::getInstance()->destroyContent();
        }

        if (nullptr != this->root)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Manually destroying all SceneManagers");

            Ogre::SceneManagerEnumerator::SceneManagerIterator it = this->root->getSceneManagerIterator();

            std::vector<Ogre::SceneManager*> managers;
            while (it.hasMoreElements())
            {
                managers.push_back(it.getNext());
            }

            for (Ogre::SceneManager* sm : managers)
            {
                if (sm)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[Core] Destroying SceneManager: " + sm->getName());

                    // This destroys ParticleSystemManager2 and all its defs
                    this->root->destroySceneManager(sm);
                }
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] All SceneManagers destroyed");

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Deleting OgreRoot");
            // but in Ogre, when deleting root, it will call shutdown internally and tries to shutdown a ScriptSerializer, which has not been
            // created and not initialized with NULL, therefore crash, in the early state, when the config dialog appears, but is cancled!

            OGRE_DELETE this->root;
            this->root = nullptr;
        }
    }

    void Core::destroyScene(Ogre::SceneManager*& sceneManager)
    {
        this->saveHlmsDiskCache();

        if (nullptr != sceneManager)
        {
            auto myGuiOgrePlatform = this->myGuiOgrePlatform;
            auto root = this->root;

            // Capture sceneManager by value, so we can reset the reference after destruction
            auto sceneMgrToDestroy = sceneManager;

            myGuiOgrePlatform->getRenderManagerPtr()->setSceneManager(nullptr);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Destroying all cameras");
            sceneMgrToDestroy->destroyAllCameras();

            // Attention: The particle "pre-cleaning" that used to be here is GONE, deliberately.
            //
            // Both particleManager->destroyAllParticleSystems() and the seemingly safer
            // sceneManager->destroyAllParticleSystems2() end up in
            // ParticleSystemDef::_destroyAllParticleSystems(), which after deleting the instances does:
            //
            //     ArrayReal *timeToLive = mParticleCpuData.mTimeToLive + getActiveParticlesPackOffset();
            //     for( i = 0; i < getNumSimdActiveParticles(); i += ARRAY_PACKED_REALS )
            //         *timeToLive++ = ARRAY_REAL_ZERO;
            //
            // getActiveParticlesPackOffset() is mFirstParticleIdx / ARRAY_PACKED_REALS WITHOUT a modulo
            // against the quota, while mFirstParticleIdx is a monotonically growing counter into a ring
            // buffer. For an effect that has been running long enough this writes past the end of
            // mTimeToLive and corrupts the heap right at that block - which then blows up much later in
            // ParticleSystemDef::_destroy at OGRE_FREE_SIMD( mParticleCpuData.mTimeToLive ) during
            // ~SceneManager, at a place that looks completely innocent.
            //
            // None of this is necessary: clearScene(true) below destroys the ParticleSystem2 instances
            // through ParticleSystem2Factory::destroyInstance() -> _destroyParticleSystem(), which is
            // the correct path, and ~ParticleSystemManager2 then calls _destroy() on every def to free
            // the buffers. _destroy() does NOT contain that write. Ogre cleans up correctly on its own.

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Clearing scene");
            sceneMgrToDestroy->clearScene(true);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Destroying SceneManager");
            root->destroySceneManager(sceneMgrToDestroy);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] SceneManager destruction finished");

            // Reset the pointer on the logic thread after the render thread finished the destruction
            sceneManager = nullptr;
        }
    }

    bool Core::initialize(const CoreConfiguration& coreConfiguration)
    {
        this->graphicsConfigName = coreConfiguration.graphicsConfigName;

        if (true == this->graphicsConfigName.empty())
        {
            this->graphicsConfigName = "ogre.cfg";
        }

        this->customConfigName = coreConfiguration.customConfigName;
        this->title = coreConfiguration.wndTitle;
        this->resourcesName = "../resources/" + coreConfiguration.resourcesName;
        this->isGame = coreConfiguration.isGame;
        // Every file the engine writes goes into the user data folder (e.g. %APPDATA%/NOWA/<ExeName>/), because the folder of the executable
        // may be read-only (Steam, Program Files) and is overwritten by updates. Read-only files like plugins.cfg stay next to the executable.
        const Ogre::String userDataFolder = this->getUserDataFolder();
        const Ogre::String graphicsConfigFileName = this->getFileNameFromPath(this->graphicsConfigName);
        const Ogre::String graphicsConfigFilePathName = userDataFolder + graphicsConfigFileName;

        this->logName = userDataFolder + this->title + Ogre::String("_") + graphicsConfigFileName + Ogre::String(".log");

        // Shader/texture caches and profiler dumps (previously "../../cache/.")
        NOWA::Platform::ensureDirExists(userDataFolder + "cache");
        this->writeAccessFolder = userDataFolder + "cache/.";

        crashLogFilePathName = userDataFolder + "crash.log";

        // One-time migration of the graphics configuration, so that existing settings are kept and the config dialog is not shown again
        const Ogre::String migrationMessage = migrateLegacyFile(this->graphicsConfigName, graphicsConfigFilePathName);

        this->resourceGroupNames.clear();
        this->useDefaultGraphicsOptions = coreConfiguration.useDefaultGraphicsOptions;

        if (false == coreConfiguration.startProjectName.empty())
        {
            size_t found = coreConfiguration.startProjectName.find_last_of("/\\");
            if (Ogre::String::npos == found)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Could not set project name because the project name or scene name is wrong! See: '" + coreConfiguration.startProjectName + "'");
                throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[Core] Could not set project name because the project name or scene name is wrong! See: '" + coreConfiguration.startProjectName + "'.\n", "NOWA");
                return false;
            }
            this->projectName = coreConfiguration.startProjectName.substr(0, found);
            this->sceneName = coreConfiguration.startProjectName.substr(found + 1, coreConfiguration.startProjectName.size() - 1);
        }

        // Maintaining plugins.cfg is a development feature (NOWA-Design). A game must never write into its install folder,
        // and a shipped game has no "../Debug/plugins" folder at all.
        if (false == this->isGame)
        {
            this->cleanPluginsCfg(true);
            this->cleanPluginsCfg(false);
        }

        // Look if the application has been started with a custom .cfg file in the command line, if so, init root with that configfile
        try
        {
            const Ogre::AbiCookie abiCookie = Ogre::generateAbiCookie();
            this->root = OGRE_NEW Ogre::Root(&abiCookie, "plugins.cfg", graphicsConfigFilePathName, this->logName);
        }
        catch (Ogre::InternalErrorException& e)
        {
            Ogre::String description = "[Core]: Internal error: " + e.getFullDescription();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, description);

            size_t found = description.find("Could not load dynamic library");
            if (Ogre::String::npos != found)
            {
                description += "\n\nPlease check in the Debug/Release folder in the plugins.cfg, that the corresponding plugin does exist! And if not, remove it from the list!";
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: " + description);

            throw Ogre::InternalErrorException(1, description, "Init root", __FILE__, __LINE__);
        }

        // Enable sRGB Gamma Conversion mode by default for all renderers, but still allow to override it via config dialog
        for (auto it = this->root->getAvailableRenderers().begin(); it != this->root->getAvailableRenderers().end(); ++it)
        {
            Ogre::RenderSystem* rs = *it;
            rs->setConfigOption("sRGB Gamma Conversion", "Yes");
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: User data folder (config, log, cache): " + userDataFolder);
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: Configuration filename: " + graphicsConfigFilePathName);
        if (false == migrationMessage.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, migrationMessage);
        }

        // Check whether the ogre configuration file does exist
        bool configFileExists = false;
        {
            FILE* fp = fopen(graphicsConfigFilePathName.c_str(), "r");
            if (nullptr != fp)
            {
                configFileExists = true;
                fclose(fp);
            }
        }

        if (true == this->useDefaultGraphicsOptions)
        {
            // Never show the windows configuration dialog. This mode is used for
            // console like targets (Steam, Steam Deck), where the graphics settings
            // are changed in game via the GraphicsConfigurationComponent instead.
            if (true == configFileExists)
            {
                this->root->restoreConfig();
            }

            // Forces Direct3D11 and validates all options. If the configuration file
            // did already exist, the user values for resolution, fullscreen, vsync and
            // FSAA are kept and only the fixed options are enforced.
            this->applyDefaultGraphicsOptions(configFileExists);
        }
        else
        {
            if (false == configFileExists)
            {
                // Wenn diese nicht existiert, dann wird config dialog gezeigt, damit der Benutzer Einstellungen fuer die Grafik vornehmen kann
                if (!this->root->showConfigDialog())
                {
                    // Wenn Abbrechen im Konfigurationsdialog gedrueckt wird
                    return false;
                }
            }
            else
            {
                // Ansonsten werden die Daten aus der "*.cfg" im Hintergrund geladen
                this->root->restoreConfig();
            }
        }

#if OGRE_PLATFORM == OGRE_PLATFORM_APPLE_IOS
        if (false == this->root->getRenderSystem())
        {
            Ogre::RenderSystem* renderSystem = this->root->getRenderSystemByName("Metal Rendering Subsystem");
            this->root->setRenderSystem(renderSystem);
        }
#endif
#if OGRE_PLATFORM == OGRE_PLATFORM_ANDROID
        if (!this->root->getRenderSystem())
        {
            Ogre::RenderSystem* renderSystem = this->root->getRenderSystemByName("Vulkan Rendering Subsystem");
            this->root->setRenderSystem(renderSystem);
        }
#endif
        this->root->initialise(false);

        Ogre::ConfigOptionMap& cfgOpts = this->root->getRenderSystem()->getConfigOptions();

        int width = 1280;
        int height = 720;

#if OGRE_PLATFORM == OGRE_PLATFORM_APPLE_IOS
        {
            Ogre::Vector2 screenRes = iOSUtils::getScreenResolutionInPoints();
            width = static_cast<int>(screenRes.x);
            height = static_cast<int>(screenRes.y);
        }
#endif

        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);

        Ogre::ConfigOptionMap::iterator opt = cfgOpts.find("Video Mode");
        if (opt != cfgOpts.end() && !opt->second.currentValue.empty())
        {
            // Ignore leading space
            const Ogre::String::size_type start = opt->second.currentValue.find_first_of("012356789");
            // Get the width and height
            Ogre::String::size_type widthEnd = opt->second.currentValue.find(' ', start);
            // we know that the height starts 3 characters after the width and goes until the next space
            Ogre::String::size_type heightEnd = opt->second.currentValue.find(' ', widthEnd + 3);
            // Now we can parse out the values
            width = Ogre::StringConverter::parseInt(opt->second.currentValue.substr(0, widthEnd));
            height = Ogre::StringConverter::parseInt(opt->second.currentValue.substr(widthEnd + 3, heightEnd));
            if (1040 == height)
            {
                height = 1080;
            }
        }

        Ogre::NameValuePairList params;
        bool fullscreen = Ogre::StringConverter::parseBool(cfgOpts["Full Screen"].currentValue);

#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
        // Fullscreen: Create a normal window without border, which covers the whole monitor. The "Full Screen" config option stays "Yes", so getIsFullscreen still works.
        const bool borderlessFullscreen = fullscreen;
        const int windowedWidth = width;
        const int windowedHeight = height;
        if (true == borderlessFullscreen)
        {
            const RECT monitorRect = getBorderlessMonitorRect(nullptr);
            width = monitorRect.right - monitorRect.left;
            height = monitorRect.bottom - monitorRect.top;
            params.insert(std::make_pair("left", Ogre::StringConverter::toString(static_cast<int>(monitorRect.left))));
            params.insert(std::make_pair("top", Ogre::StringConverter::toString(static_cast<int>(monitorRect.top))));
            fullscreen = false;
        }
#endif

        params.insert(std::make_pair("title", coreConfiguration.wndTitle));
        params.insert(std::make_pair("gamma", cfgOpts["sRGB Gamma Conversion"].currentValue));
        params.insert(std::make_pair("hidden", "false")); // if true, no window is shown, what is the purpose of this param?
        params.insert(std::make_pair("Fast Shader Build Hack", "Yes"));

        params.insert(std::make_pair("FSAA", cfgOpts["FSAA"].currentValue));
        params.insert(std::make_pair("VSync", cfgOpts["VSync"].currentValue));
        if (cfgOpts.find("VSync Method") != cfgOpts.end())
        {
            params.insert(std::make_pair("vsync_method", cfgOpts["VSync Method"].currentValue));
        }
        params.insert(std::make_pair("reverse_depth", "Yes"));
        Ogre::String useVsync = cfgOpts["VSync"].currentValue;

        // So GraphicsSystem in ogre
        // if (mRequirePersistentDepthBuf)
        {
            params.insert(std::make_pair("memoryless_depth_buffer", "No"));
        }
        // else
        // {
        //     params.insert(std::make_pair("memoryless_depth_buffer", "Yes"));
        // }

        // Params for window inside graphics
        params.insert(std::make_pair("vsyncInterval", cfgOpts["VSync Interval"].currentValue));
        params.insert(std::make_pair("useFlipMode", "Yes"));
        params.insert(std::make_pair("monitorIndex", "0"));

        // Note: Fixes MyGUI Font rendering issues if set to "none"
#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
        params.insert(std::make_pair("border", true == borderlessFullscreen ? Ogre::String("none") : this->borderType));
#else
        params.insert(std::make_pair("border", this->borderType));
#endif

        // Add also custom params
        for (const auto& customParam : coreConfiguration.customParams)
        {
            params.insert(std::make_pair(customParam.first, customParam.second));
        }

        this->renderWindow = Ogre::Root::getSingleton().createRenderWindow(coreConfiguration.wndTitle, width, height, fullscreen, &params);

#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
        if (true == borderlessFullscreen)
        {
            // Ogre may have placed the window inside the work area (without the taskbar), so enforce the whole monitor
            HWND hwnd = nullptr;
            this->renderWindow->getCustomAttribute("WINDOW", &hwnd);
            applyBorderlessFullscreenWindow(hwnd, true, this->borderType, static_cast<unsigned int>(windowedWidth), static_cast<unsigned int>(windowedHeight));
            this->renderWindow->windowMovedOrResized();
        }
#endif

        // Attention: The real window size can differ from the "Video Mode" in the config: in fullscreen (borderless) the window always covers the whole monitor.
        // Logged once, so that every log (PC or Steam Deck) tells which resolution the game really ran with.
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Render window: " + Ogre::StringConverter::toString(this->renderWindow->getWidth()) + "x" + Ogre::StringConverter::toString(this->renderWindow->getHeight()) +
                                                                                " (requested: " + Ogre::StringConverter::toString(width) + "x" + Ogre::StringConverter::toString(height) + ") fullscreen: " + cfgOpts["Full Screen"].currentValue +
                                                                                " VSync: " + useVsync + " VSync Interval: " + cfgOpts["VSync Interval"].currentValue + " FSAA: " + cfgOpts["FSAA"].currentValue +
                                                                                " monitor refresh rate: " + Ogre::StringConverter::toString(this->getScreenRefreshRate()) + " Hz");

        // Check for adequate machine resources.
        bool resourceCheck = false;
        while (false == resourceCheck)
        {
            DWORDLONG thisRAMPhysical;
            DWORDLONG thisRAMVirtual;
            DWORDLONG thisDiscSpace;

            if (false == this->checkMemory(this->requiredRAMPhysicalMB, this->requiredRAMVirtualMB, thisRAMPhysical, thisRAMVirtual))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] RAM is to low to execute this application. A physical RAM with more than " + Ogre::StringConverter::toString(this->requiredRAMPhysicalMB) +
                                                                                        " MB is required and a virtual RAM with more than " + Ogre::StringConverter::toString(this->requiredRAMVirtualMB) + " MB is required.");
                throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE,
                    "[Core] RAM is to low to execute this application. A physical RAM with more than " + Ogre::StringConverter::toString(this->requiredRAMPhysicalMB) + " MB is required and a virtual RAM with more than " +
                        Ogre::StringConverter::toString(this->requiredRAMVirtualMB) + " MB is required.\n",
                    "NOWA");
                return false;
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[Core]: Available Physical RAM size: " + Ogre::StringConverter::toString(static_cast<DWORD>(thisRAMPhysical)) + " MB, which is enough for this application (> " + Ogre::StringConverter::toString(this->requiredRAMPhysicalMB) +
                    ") and available virtual RAM size: " + Ogre::StringConverter::toString(static_cast<DWORD>(thisRAMVirtual)) + " MB, which is enough for this application (> " + Ogre::StringConverter::toString(this->requiredRAMVirtualMB) + ")");

            if (!this->checkStorage(this->requiredDiscSpaceMB, thisDiscSpace))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[Core] Disc space is to low to execute this application. A disc space with more than " + Ogre::StringConverter::toString(this->requiredDiscSpaceMB) + " MB is required");
                throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[Core] Disc space is to low to execute this application. A disc space with more than " + Ogre::StringConverter::toString(this->requiredDiscSpaceMB) + " MB is required\n",
                    "NOWA");
                return false;
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[Core]: Disc space: " + Ogre::StringConverter::toString(static_cast<DWORD>(thisDiscSpace)) + " MB (" + Ogre::StringConverter::toString(static_cast<DWORD>(thisDiscSpace / 1024)) + " GB, " +
                    Ogre::StringConverter::toString(static_cast<float>((thisDiscSpace / (1024.0f * 1024.0f)))) + " TB), which is enough for this application (> " + Ogre::StringConverter::toString(this->requiredDiscSpaceMB) + ")");

            // The registry value is the base clock, not the real (turbo) clock. Low power laptop CPUs have a base clock of about 1 Ghz and are still fast enough.
            // Under Proton/Wine the value may not exist at all (0). So a too low value is only a warning, never a reason to stop the game.
            DWORD thisCPU = this->readCPUSpeed();
            if (0 == thisCPU)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: Cpu speed could not be determined.");
            }
            else if (static_cast<int>(thisCPU) < this->requiredCPUSpeedMhz)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[Core]: Warning: Cpu base clock: " + Ogre::StringConverter::toString(thisCPU / 1000.0f) + " Ghz is lower than the recommended " + Ogre::StringConverter::toString(this->requiredCPUSpeedMhz / 1000.0f) + " Ghz.");
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[Core]: Cpu speed: " + Ogre::StringConverter::toString(thisCPU / 1000.0f) + " Ghz, which is enough for this application (> " + Ogre::StringConverter::toString(this->requiredCPUSpeedMhz / 1000.0f) + ")");
            }
            resourceCheck = true;
        }

        // Creates a dummy scene manager and camera, to show the state when loading resources
        Ogre::SceneManager* dummySceneManager = this->root->createSceneManager(Ogre::ST_GENERIC, 1, "DummyScene");
        Ogre::Camera* dummyCamera = dummySceneManager->createCamera("DummyCamera");

        // Register ALL HLMS types before any resource group initialisation.
        // Material scripts need HLMS types present when they are parsed.
        this->setupHlms();
        ;

        new InputDeviceCore();

        InputDeviceCore::getSingletonPtr()->initialise(this->renderWindow);
        InputDeviceCore::getSingletonPtr()->addKeyListener(this, "Core");
        InputDeviceCore::getSingletonPtr()->addMouseListener(this, "Core");
        InputDeviceCore::getSingletonPtr()->addJoystickListener(this, "Core");

        Ogre::String strXMLConfigName = "defaultConfig.xml"; // Always use defaultConfig! Or add new parameter for custom config to
        if (false == this->customConfigName.empty())
        {
            strXMLConfigName = this->customConfigName;
        }
        this->loadCustomConfiguration(strXMLConfigName.c_str());

        // Sets initial mouse clipping size
        this->windowResized(this->renderWindow);

        // Registers as a Window listener
        Ogre::WindowEventUtilities::addWindowEventListener(this->renderWindow, this);

        if (nullptr == Ogre::FontManager::getSingletonPtr())
        {
            OGRE_NEW Ogre::FontManager();
        }
        // Adds factories
        this->root->addMovableObjectFactory(OGRE_NEW MovableTextFactory());
        this->root->addMovableObjectFactory(OGRE_NEW Ogre::OceanFactory());

        Ogre::String resourceGroupName;
        Ogre::String type;
        Ogre::String path;
        Ogre::ConfigFile cf;

        cf.load(this->resourcesName);

        unsigned int loadableObjectsCount = 0;
        unsigned int jsonMaterialsCount = 0;
        // Go through all sections & settings in the file
        Ogre::ConfigFile::SectionIterator seci = cf.getSectionIterator();
        while (seci.hasMoreElements())
        {
            resourceGroupName = seci.peekNextKey();
            Ogre::ConfigFile::SettingsMultiMap* settings = seci.getNext();
            if (resourceGroupName != "Hlms")
            {
                Ogre::ConfigFile::SettingsMultiMap::const_iterator it;
                for (it = settings->cbegin(); it != settings->cend(); ++it)
                {
                    type = it->first;
                    path = it->second;
                    Ogre::ResourceGroupManager::getSingletonPtr()->addResourceLocation(path, type, resourceGroupName);
                }

                if (false == resourceGroupName.empty())
                {
                    Ogre::StringVectorPtr jsonFiles = Ogre::ResourceGroupManager::getSingletonPtr()->findResourceNames(resourceGroupName, "*.json");
                    if (jsonFiles->size() > 0)
                    {
                        jsonMaterialsCount += static_cast<unsigned int>(jsonFiles->size());
                    }
                }
            }

            if (resourceGroupName != "Essential" && resourceGroupName != "General" && resourceGroupName != "PostProcessing" && resourceGroupName != "Hlms" && resourceGroupName != "Internal" && resourceGroupName != "AutoDetect" &&
                resourceGroupName != "Lua" && resourceGroupName != "Audio" && resourceGroupName != "TerrainTextures" && resourceGroupName != "Projects" && resourceGroupName != "NOWA_Design" && false == resourceGroupName.empty())
            {
                this->resourceGroupNames.emplace(resourceGroupName);
            }
        }

        // Count the resource objects for progress visualisation
        loadableObjectsCount = static_cast<unsigned int>(this->resourceGroupNames.size());
        if (loadableObjectsCount < 0)
        {
            loadableObjectsCount = 0;
        }

        // Initialize the essential resource group, in which the gui resources are located, so that a loading screen can be visualized
        try
        {
            Ogre::ResourceGroupManager::getSingletonPtr()->initialiseResourceGroup("Essential", true);
        }
        catch (Ogre::Exception& e)
        {
            Ogre::String description = e.getDescription();
            description += "\n\nPlease check your resources file, propably there are some resources missing: '" + this->resourcesName + "' If you do not know what to todo, copy the 'NOWA_Design.cfg' and rename it.\n\n";
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: " + description);
            throw Ogre::ItemIdentityException(1, description, "initialiseResourceGroup(Essential, true)", __FILE__, __LINE__);
        }

        // After that my gui must be initialized
        // Attention: MyGUI opens its log file with std::ios_base::out, which truncates it. With the same file name as the Ogre log it wiped
        // everything Ogre had logged up to here (RAM, CPU, render window...) and both wrote into the same file afterwards. So MyGUI gets its own file.
        Ogre::String myGuiLogName = logName;
        const size_t logExtensionPos = myGuiLogName.rfind(".log");
        if (Ogre::String::npos != logExtensionPos)
        {
            myGuiLogName.replace(logExtensionPos, 4, "_MyGUI.log");
        }
        else
        {
            myGuiLogName += "_MyGUI.log";
        }
        this->initMyGui(dummySceneManager, dummyCamera, myGuiLogName);

        Ogre::CompositorManager2* compositorManager = this->root->getCompositorManager2();

        // After that all 2.0 compositors/pbs etc. parsed, because a MYGUI pass is also used in PbsMaterials.compositor
        try
        {
            Ogre::ResourceGroupManager::getSingletonPtr()->initialiseResourceGroup("General", true);
        }
        catch (Ogre::Exception& e)
        {
            Ogre::String description = e.getDescription();
            description += "\n\nPlease check your resources file, propably there are some resources missing: '" + this->resourcesName + "' If you do not know what to todo, copy the 'NOWA_Design.cfg' and rename it.\n\n";
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: " + description);
            throw Ogre::ItemIdentityException(1, description, "initialiseResourceGroup(General, true)", __FILE__, __LINE__);
        }

        // After that the NOWAPbsWorkspace can be added
        const Ogre::String workspaceName = "NOWAPbsWorkspace";
        const Ogre::IdString workspaceNameHash = workspaceName;

        this->myGuiWorkspace = compositorManager->addWorkspace(dummySceneManager, this->renderWindow->getTexture(), dummyCamera, workspaceNameHash, true);

        // Fps statistics container
        this->info = new diagnostic::StatisticInfo();
        this->info->setVisible(false);

        this->defaultEngineResourceListener = new EngineResourceRotateListener(this->renderWindow);
        this->defaultEngineResourceListener->showLoadingBar(1, 1, 1.0f / static_cast<Ogre::Real>(loadableObjectsCount));

        try
        {
            Ogre::ResourceGroupManager::getSingleton().initialiseAllResourceGroups(true);
        }
        catch (Ogre::Exception& e)
        {
            Ogre::String description = e.getDescription();
            description += "\n\nPlease check your resources file, propably there are some resources missing: '" + this->resourcesName + "' If you do not know what to todo, copy the 'NOWA_Design.cfg' and rename it.\n\n";
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: " + description);
            throw Ogre::ItemIdentityException(1, description, "initialiseAllResourceGroups(true)", __FILE__, __LINE__);
        }

        // Initialize resources for LTC area lights and accurate specular reflections (IBL)
        Ogre::Hlms* hlms = this->root->getHlmsManager()->getHlms(Ogre::HLMS_PBS);
        Ogre::HlmsPbs* hlmsPbs = static_cast<Ogre::HlmsPbs*>(hlms);
        try
        {
            hlmsPbs->loadLtcMatrix();
        }
        catch (Ogre::FileNotFoundException& e)
        {
            Ogre::LogManager::getSingleton().logMessage(e.getFullDescription(), Ogre::LML_CRITICAL);
            Ogre::LogManager::getSingleton().logMessage("WARNING: LTC matrix textures could not be loaded. Accurate specular IBL reflections "
                                                        "and LTC area lights won't be available or may not function properly!",
                Ogre::LML_CRITICAL);
        }

        // Create once custom temp textures for dither and half tone effect
        this->createCustomTextures();

        this->defaultEngineResourceListener->hideLoadingBar();

        // Remove workspace after resources had been parsed
        this->myGuiOgrePlatform->getRenderManagerPtr()->setSceneManager(nullptr);
        compositorManager->removeWorkspace(this->myGuiWorkspace);
        this->myGuiWorkspace = nullptr;

        NOWA::GraphicsModule::getInstance()->removeTrackedCamera(dummyCamera);
        dummySceneManager->destroyCamera(dummyCamera);
        dummyCamera = nullptr;
        this->root->destroySceneManager(dummySceneManager);
        dummySceneManager = nullptr;

        // Create the plugin factory
        Ogre::LogManager::getSingletonPtr()->logMessage("*** Initializing PluginFactory ***");
        this->pluginFactory = new PluginFactory();
        Ogre::LogManager::getSingletonPtr()->logMessage("*** Finished: Initializing PluginFactory ***");

        // Force init the first time
        GameObjectFactory::getInstance();

        if (this->optionUseLuaScript)
        {
            // Create lua script and bind NOWA
            LuaScriptApi::getInstance()->init(this->optionLuaGroupName);

            LuaScriptApi::getInstance()->generateLuaApi();
        }
        // Set default mask for all ogre objects
        Ogre::MovableObject::setDefaultQueryFlags(0 << 0);

        Ogre::TextureGpuManager* textureGpuManager = this->root->getRenderSystem()->getTextureGpuManager();
        textureGpuManager->setTextureGpuManagerListener(this);

#ifdef _DEBUG
        // Debugging multithreaded code is a PITA, disable it.
        const size_t numThreads = 1;
#else
        // getNumLogicalCores() may return 0 if couldn't detect
        const size_t numThreads = std::max<size_t>(1, Ogre::PlatformInformation::getNumLogicalCores());
#endif
        // Loads textures in background in multiple threads
        Ogre::TextureGpuManager* hlmsTextureManager = this->root->getRenderSystem()->getTextureGpuManager();
        hlmsTextureManager->setMultiLoadPool(numThreads);

        setRelaxedMemoryBudget();
        this->defaultBudget = textureGpuManager->getBudget();

#if OGRE_PROFILING
        Ogre::Profiler::getSingleton().setEnabled(true);
#if OGRE_PROFILING == OGRE_PROFILING_INTERNAL
        Ogre::Profiler::getSingleton().endProfile("");
#endif
#if OGRE_PROFILING == OGRE_PROFILING_INTERNAL_OFFLINE
        Ogre::Profiler::getSingleton().getOfflineProfiler().setDumpPathsOnShutdown(this->writeAccessFolder + "/ProfilePerFrame", this->writeAccessFolder + "/ProfileAccum");
#endif
#endif

        MathHelper::getInstance()->tweakUnlitDatablock("RedNoLighting");
        MathHelper::getInstance()->tweakUnlitDatablock("BlueNoLighting");
        MathHelper::getInstance()->tweakUnlitDatablock("GreenNoLighting");

        return true;
    }

    void Core::loadHlmsDiskCache(void)
    {
        // A deployed game ships the shader cache of NOWA_Design in "bin/cache" (next to "bin/Release"). It is copied into the user's cache folder
        // at the first start, and again when the shipped file is newer (game update), so that shaders are not compiled while playing.
        // The game itself only writes to the user's cache folder, the game folder may be read-only.
        if (true == this->isGame)
        {
            std::error_code errorCode;
            const std::filesystem::path shippedCacheFolder = std::filesystem::weakly_canonical(std::filesystem::path("../cache"), errorCode);
            if (true == std::filesystem::is_directory(shippedCacheFolder, errorCode))
            {
                const std::filesystem::path userCacheFolder = std::filesystem::path(this->getUserDataFolder() + "cache");
                for (std::filesystem::directory_iterator it(shippedCacheFolder, errorCode), end; it != end; it.increment(errorCode))
                {
                    if (errorCode)
                    {
                        break;
                    }
                    if (false == it->is_regular_file())
                    {
                        continue;
                    }

                    const std::filesystem::path userCacheFile = userCacheFolder / it->path().filename();
                    std::error_code timeErrorCode;
                    const bool userFileExists = std::filesystem::exists(userCacheFile, timeErrorCode);
                    if (true == userFileExists && std::filesystem::last_write_time(it->path(), timeErrorCode) <= std::filesystem::last_write_time(userCacheFile, timeErrorCode))
                    {
                        continue;
                    }

                    std::error_code copyErrorCode;
                    std::filesystem::copy_file(it->path(), userCacheFile, std::filesystem::copy_options::overwrite_existing, copyErrorCode);
                    if (copyErrorCode)
                    {
                        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[Core] Shader cache: could not copy: '" + it->path().string() + "': " + copyErrorCode.message());
                    }
                    else
                    {
                        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[Core] Shader cache: copied shipped file: '" + it->path().filename().string() + "' to: '" + userCacheFolder.string() + "'");
                    }
                }
            }
        }

        Ogre::HlmsManager* hlmsManager = this->root->getHlmsManager();
        Ogre::HlmsDiskCache diskCache(hlmsManager);

        Ogre::ArchiveManager& archiveManager = Ogre::ArchiveManager::getSingleton();

        Ogre::Archive* rwAccessFolderArchive = archiveManager.load(this->writeAccessFolder, "FileSystem", true);

        // Load texture cache
        try
        {
            const Ogre::String filename = "NOWA_Engine.json";
            if (rwAccessFolderArchive->exists(filename))
            {
                Ogre::DataStreamPtr stream = rwAccessFolderArchive->open(filename);
                std::vector<char> fileData;
                fileData.resize(stream->size() + 1);
                if (!fileData.empty())
                {
                    stream->read(&fileData[0], stream->size());
                    // Add null terminator just in case (to prevent bad input)
                    fileData.back() = '\0';
                    Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
                    textureManager->importTextureMetadataCache(stream->getName(), &fileData[0], false);
                }
            }
            else
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[INFO] Texture cache not found at " + this->writeAccessFolder + "/" + filename);
            }
        }
        catch (Ogre::Exception& e)
        {
            Ogre::LogManager::getSingleton().logMessage(e.getFullDescription());
        }

        // Make sure the microcode cache is enabled.
        Ogre::GpuProgramManager::getSingleton().setSaveMicrocodesToCache(true);
        const Ogre::String filename = "NOWA_Engine.cache";
        if (rwAccessFolderArchive->exists(filename))
        {
            Ogre::DataStreamPtr shaderCacheFile = rwAccessFolderArchive->open(filename);
            Ogre::GpuProgramManager::getSingleton().loadMicrocodeCache(shaderCacheFile);

            const size_t numThreads = std::max<size_t>(1u, Ogre::PlatformInformation::getNumLogicalCores());
            for (size_t i = Ogre::HLMS_LOW_LEVEL + 1u; i < Ogre::HLMS_MAX; ++i)
            {
                Ogre::Hlms* hlms = hlmsManager->getHlms(static_cast<Ogre::HlmsTypes>(i));
                if (hlms)
                {
                    Ogre::String filename = "NOWA_Engine" + Ogre::StringConverter::toString(i) + ".bin";

                    try
                    {
                        if (rwAccessFolderArchive->exists(filename))
                        {
                            Ogre::DataStreamPtr diskCacheFile = rwAccessFolderArchive->open(filename);
                            diskCache.loadFrom(diskCacheFile);
                            diskCache.applyTo(hlms, numThreads);
                        }
                    }
                    catch (Ogre::Exception&)
                    {
                        Ogre::LogManager::getSingleton().logMessage("Error loading cache from '" + this->writeAccessFolder + filename + "' ! If you have issues, try deleting the file and restarting the app");
                    }
                }
            }
        }

        archiveManager.unload(rwAccessFolderArchive);
    }

    void Core::saveHlmsDiskCache(void)
    {
        if (nullptr == this->root)
        {
            return;
        }

        if (this->root->getRenderSystem() && Ogre::GpuProgramManager::getSingletonPtr())
        {
            Ogre::HlmsManager* hlmsManager = this->root->getHlmsManager();
            Ogre::HlmsDiskCache diskCache(hlmsManager);

            Ogre::ArchiveManager& archiveManager = Ogre::ArchiveManager::getSingleton();

            Ogre::Archive* rwAccessFolderArchive = archiveManager.load(this->writeAccessFolder, "FileSystem", false);

            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
            if (textureManager)
            {
                Ogre::String jsonString;
                textureManager->exportTextureMetadataCache(jsonString);
                const Ogre::String path = this->writeAccessFolder + "/NOWA_Engine.json";
                std::ofstream file(path.c_str(), std::ios::binary | std::ios::out);
                if (file.is_open())
                {
                    file.write(jsonString.c_str(), static_cast<std::streamsize>(jsonString.size()));
                }
                file.close();
            }

            for (size_t i = Ogre::HLMS_LOW_LEVEL + 1u; i < Ogre::HLMS_MAX; ++i)
            {
                Ogre::Hlms* hlms = hlmsManager->getHlms(static_cast<Ogre::HlmsTypes>(i));
                if (hlms && hlms->isShaderCodeCacheDirty())
                {
                    diskCache.copyFrom(hlms);

                    Ogre::String filename = "NOWA_Engine" + Ogre::StringConverter::toString(i) + ".bin";
                    Ogre::DataStreamPtr diskCacheFile = rwAccessFolderArchive->create(filename);
                    diskCache.saveTo(diskCacheFile);
                }
            }

            if (true == Ogre::GpuProgramManager::getSingleton().isCacheDirty())
            {
                try
                {
                    // Save shader cache
                    const Ogre::String filename = "NOWA_Engine.cache";
                    Ogre::DataStreamPtr shaderCacheFile = rwAccessFolderArchive->create(filename);
                    Ogre::GpuProgramManager::getSingleton().saveMicrocodeCache(shaderCacheFile);
                }
                catch (std::exception&)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: Something went wrong during GPU shader cache saving.");
                }
            }

            archiveManager.unload(this->writeAccessFolder);
        }
    }

    // Header: Add configuration
    struct TexturePreloadConfig
    {
        std::vector<Ogre::String> resourceGroups;
        std::vector<Ogre::String> explicitTextures; // Specific textures to force-load
        std::vector<Ogre::String> excludePatterns;  // e.g., "*_normal.png" for normals you don't need yet
        bool preloadNormalMaps = true;
        bool preloadMetalnessRoughness = true;
        size_t maxConcurrentLoads = 8; // Parallel loading limit
    };

    // Improved version
    void Core::preLoadTextures(const TexturePreloadConfig& config)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, config]()
        {
            if (MyGUI::PointerManager::getInstancePtr())
            {
                this->preLoadTexturesImpl(config);
            }
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::preLoadTextures");
    }

    void Core::preLoadTexturesImpl(const TexturePreloadConfig& config)
    {
        Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingleton().getRenderSystem()->getTextureGpuManager();

        std::vector<Ogre::String> filters = {"png", "jpg", "bmp", "tga", "gif", "tif", "dds"};
        std::set<Ogre::TextureGpu*> texturesToLoad;

        Ogre::LogManager::getSingleton().logMessage("[Core] Starting texture preload for " + Ogre::StringConverter::toString(config.resourceGroups.size()) + " resource groups");

        NOWA::Timer timer;
        size_t textureCount = 0;
        size_t skippedCount = 0;

        // 1. Collect textures to load
        for (const auto& resourceGroupName : config.resourceGroups)
        {
            // Check if resource group exists
            if (!Ogre::ResourceGroupManager::getSingleton().resourceGroupExists(resourceGroupName))
            {
                Ogre::LogManager::getSingleton().logMessage("[Core] Warning: Resource group '" + resourceGroupName + "' does not exist. Skipping.");
                continue;
            }

            for (const auto& filter : filters)
            {
                Ogre::StringVectorPtr names = Ogre::ResourceGroupManager::getSingleton().findResourceNames(resourceGroupName, "*." + filter);

                for (const auto& textureName : *names)
                {
                    // Skip if matches exclude pattern
                    bool shouldExclude = false;
                    for (const auto& pattern : config.excludePatterns)
                    {
                        if (Ogre::StringUtil::match(textureName, pattern))
                        {
                            shouldExclude = true;
                            skippedCount++;
                            break;
                        }
                    }
                    if (shouldExclude)
                    {
                        continue;
                    }

                    // Skip normal/metalness maps if configured
                    if (!config.preloadNormalMaps && (Ogre::StringUtil::endsWith(textureName, "_normal.png") || Ogre::StringUtil::endsWith(textureName, "_n.png")))
                    {
                        skippedCount++;
                        continue;
                    }

                    if (!config.preloadMetalnessRoughness && (Ogre::StringUtil::endsWith(textureName, "_metalness.png") || Ogre::StringUtil::endsWith(textureName, "_roughness.png")))
                    {
                        skippedCount++;
                        continue;
                    }

                    // Create or retrieve texture
                    try
                    {
                        Ogre::TextureGpu* texture = textureManager->createOrRetrieveTexture(textureName, Ogre::GpuPageOutStrategy::SaveToSystemRam, Ogre::TextureFlags::AutomaticBatching, Ogre::TextureTypes::Type2D, resourceGroupName,
                            Ogre::TextureFilter::TypeGenerateDefaultMipmaps);

                        if (texture && texture->getResidencyStatus() != Ogre::GpuResidency::Resident)
                        {
                            texturesToLoad.insert(texture);
                            textureCount++;
                        }
                    }
                    catch (const Ogre::Exception& e)
                    {
                        Ogre::LogManager::getSingleton().logMessage("[Core] Failed to create texture '" + textureName + "': " + e.getFullDescription(), Ogre::LML_CRITICAL);
                    }
                }
            }
        }

        // 2. Add explicit textures
        for (const auto& textureName : config.explicitTextures)
        {
            try
            {
                Ogre::TextureGpu* texture = textureManager->findTextureNoThrow(textureName);
                if (!texture)
                {
                    texture = textureManager->createOrRetrieveTexture(textureName, Ogre::GpuPageOutStrategy::SaveToSystemRam, Ogre::TextureFlags::AutomaticBatching, Ogre::TextureTypes::Type2D,
                        Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::TextureFilter::TypeGenerateDefaultMipmaps);
                }

                if (texture && texture->getResidencyStatus() != Ogre::GpuResidency::Resident)
                {
                    texturesToLoad.insert(texture);
                    textureCount++;
                }
            }
            catch (const Ogre::Exception& e)
            {
                Ogre::LogManager::getSingleton().logMessage("[Core] Failed to load explicit texture '" + textureName + "': " + e.getFullDescription(), Ogre::LML_CRITICAL);
            }
        }

        Ogre::LogManager::getSingleton().logMessage("[Core] Found " + Ogre::StringConverter::toString(textureCount) + " textures to preload (skipped " + Ogre::StringConverter::toString(skippedCount) + ")");

        // 3. Schedule all textures for loading
        for (Ogre::TextureGpu* texture : texturesToLoad)
        {
            texture->scheduleTransitionTo(Ogre::GpuResidency::Resident);
        }

        // 4. Wait for completion
        textureManager->waitForStreamingCompletion();

        Ogre::LogManager::getSingleton().logMessage("[Core] Texture preload completed in " + Ogre::StringConverter::toString(timer.getMilliseconds()) + "ms");
    }

    // Returns the value of attributeName="..." inside [tagBegin, tagEnd) of content, or an empty string.
    static Ogre::String getSceneTagAttribute(const Ogre::String& content, size_t tagBegin, size_t tagEnd, const char* attributeName)
    {
        const Ogre::String key = Ogre::String(" ") + attributeName + "=\"";
        const size_t keyPos = content.find(key, tagBegin);
        if (Ogre::String::npos == keyPos || keyPos >= tagEnd)
        {
            return Ogre::String();
        }

        const size_t valueBegin = keyPos + key.size();
        const size_t valueEnd = content.find('"', valueBegin);
        if (Ogre::String::npos == valueEnd || valueEnd > tagEnd)
        {
            return Ogre::String();
        }

        return content.substr(valueBegin, valueEnd - valueBegin);
    }

    // Collects every datablock name a scene file refers to:
    // <subitem datablockName="X"/> and the game object properties DataBlock0..n / Datablock (procedural components).
    // Plain string search instead of a full XML parse, so it costs only a few milliseconds even for large scenes.
    static void collectSceneDatablockNames(const Ogre::String& content, std::set<Ogre::String>& outDatablockNames)
    {
        const Ogre::String subItemKey = "datablockName=\"";
        size_t pos = content.find(subItemKey);
        while (Ogre::String::npos != pos)
        {
            const size_t valueBegin = pos + subItemKey.size();
            const size_t valueEnd = content.find('"', valueBegin);
            if (Ogre::String::npos == valueEnd)
            {
                break;
            }
            if (valueEnd > valueBegin)
            {
                outDatablockNames.insert(content.substr(valueBegin, valueEnd - valueBegin));
            }
            pos = content.find(subItemKey, valueEnd);
        }

        const Ogre::String propertyKey = "<property ";
        pos = content.find(propertyKey);
        while (Ogre::String::npos != pos)
        {
            const size_t tagEnd = content.find('>', pos);
            if (Ogre::String::npos == tagEnd)
            {
                break;
            }

            const Ogre::String propertyName = getSceneTagAttribute(content, pos, tagEnd, "name");
            // "DataBlock" or "Datablock", optionally followed by digits only
            if (propertyName.size() >= 9 && (0 == propertyName.compare(0, 9, "DataBlock") || 0 == propertyName.compare(0, 9, "Datablock")))
            {
                bool digitsOnly = true;
                for (size_t i = 9; i < propertyName.size(); ++i)
                {
                    if (propertyName[i] < '0' || propertyName[i] > '9')
                    {
                        digitsOnly = false;
                        break;
                    }
                }

                if (true == digitsOnly)
                {
                    const Ogre::String datablockName = getSceneTagAttribute(content, pos, tagEnd, "data");
                    if (false == datablockName.empty() && "Missing" != datablockName)
                    {
                        outDatablockNames.insert(datablockName);
                    }
                }
            }

            pos = content.find(propertyKey, tagEnd);
        }
    }

    // Attention: Former version searched the resource group "Projects" for image files and found 0 textures (the project folders are
    // not part of that group in NOWA-Design), then waited for nothing. Now it reads the datablock names that the scene and its
    // global.scene use and tells those datablocks to start streaming their textures (HlmsDatablock::preload). It does NOT wait:
    // the render command is only enqueued, the streaming threads load the textures while the logic thread parses the nodes.
    // DotSceneImportModule::internalParseScene waits for the rest at the end via waitForStreamingCompletion.
    // Works the same for NOWA-Design and the game (also deployed/encrypted scenes, because the content is decrypted first).
    void Core::preLoadSceneTextures(const Ogre::String& sceneName)
    {
        NOWA::Timer timer;

        std::vector<Ogre::String> sceneFiles;
        sceneFiles.push_back(sceneName);

        const Ogre::String projectFilePathName = this->getProjectFilePathNameFromPath(sceneName);
        if (false == projectFilePathName.empty())
        {
            sceneFiles.push_back(projectFilePathName + "/global.scene");
        }

        std::set<Ogre::String> datablockNameSet;
        for (const Ogre::String& sceneFile : sceneFiles)
        {
            std::ifstream ifs(sceneFile);
            if (false == ifs.good())
            {
                continue;
            }

            Ogre::String content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            ifs.close();

            content = this->decryptContent(content);
            collectSceneDatablockNames(content, datablockNameSet);
        }

        if (true == datablockNameSet.empty())
        {
            Ogre::LogManager::getSingleton().logMessage("[Core] Scene texture preload: No datablocks found in '" + sceneName + "'.");
            return;
        }

        std::vector<Ogre::String> datablockNames(datablockNameSet.begin(), datablockNameSet.end());
        const Ogre::uint64 collectMs = timer.getMilliseconds();

        NOWA::GraphicsModule::RenderCommand renderCommand = [datablockNames, collectMs]()
        {
            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();

            unsigned int foundCount = 0;
            for (const Ogre::String& datablockName : datablockNames)
            {
                Ogre::HlmsDatablock* datablock = hlmsManager->getDatablockNoDefault(datablockName);
                if (nullptr != datablock)
                {
                    // Schedules all textures of the datablock to Resident, without waiting
                    datablock->preload();
                    ++foundCount;
                }
            }

            Ogre::LogManager::getSingleton().logMessage("[Core] Scene texture preload: " + Ogre::StringConverter::toString(foundCount) + " of " + Ogre::StringConverter::toString(datablockNames.size()) +
                                                        " datablocks scheduled for streaming (scene read in " + Ogre::StringConverter::toString(static_cast<unsigned long>(collectMs)) + " ms), not waiting.");
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "Core::preLoadSceneTextures");
    }

    void Core::setupHlms(void)
    {
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();

        // Check if HLMS is already registered (first-time setup vs. refresh)
        bool alreadyRegistered = (hlmsManager->getHlms(Ogre::HLMS_PBS) != nullptr);

        if (!alreadyRegistered)
        {
            // First time - do full HLMS registration
            this->baseListenerContainer = new HlmsBaseListenerContainer();

            Ogre::String dataFolder = "../../media/";
            Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();

            Ogre::String rsName = renderSystem->getName();

            Ogre::String shaderSyntax = "GLSL";
            if (rsName == "OpenGL ES 2.x Rendering Subsystem")
            {
                shaderSyntax = "GLSLES";
            }
            else if (rsName == "Direct3D11 Rendering Subsystem")
            {
                shaderSyntax = "HLSL";
            }
            else if (rsName == "Metal Rendering Subsystem")
            {
                shaderSyntax = "Metal";
            }

            // At this point rootHlmsFolder should be a valid path to the Hlms data folder

            Ogre::HlmsUnlit* hlmsUnlit = nullptr;
            Ogre::HlmsPbs* hlmsPbs = nullptr;
            Ogre::HlmsTerra* hlmsTerra = nullptr;
            HlmsWind* hlmsWind = nullptr;
            HlmsRiverOcean* hlmsRiverOcean = nullptr;
            HlmsRim* hlmsRim = nullptr;
            Ogre::HlmsOcean* hlmsOcean = nullptr;

            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();

            // For retrieval of the paths to the different folders needed
            Ogre::String mainFolderPath;
            Ogre::StringVector libraryFoldersPaths;
            Ogre::StringVector::const_iterator libraryFolderPathIt;
            Ogre::StringVector::const_iterator libraryFolderPathEn;

            Ogre::ArchiveManager& archiveManager = Ogre::ArchiveManager::getSingleton();

            // HlmsUnlit
            {
                // Get the path to all the subdirectories used by HlmsUnlit
                Ogre::HlmsUnlit::getDefaultPaths(mainFolderPath, libraryFoldersPaths);
                Ogre::Archive* archiveUnlit = archiveManager.load(dataFolder + mainFolderPath, "FileSystem", true);
                Ogre::ArchiveVec archiveUnlitLibraryFolders;
                libraryFolderPathIt = libraryFoldersPaths.begin();
                libraryFolderPathEn = libraryFoldersPaths.end();
                while (libraryFolderPathIt != libraryFolderPathEn)
                {
                    Ogre::Archive* archiveLibrary = archiveManager.load(dataFolder + *libraryFolderPathIt, "FileSystem", true);
                    archiveUnlitLibraryFolders.push_back(archiveLibrary);
                    ++libraryFolderPathIt;
                }

                // Create and register the unlit Hlms
                hlmsUnlit = OGRE_NEW Ogre::HlmsUnlit(archiveUnlit, &archiveUnlitLibraryFolders);
                hlmsManager->registerHlms(hlmsUnlit);
            }

            // HlmsPbs
            {
                Ogre::HlmsPbs::getDefaultPaths(mainFolderPath, libraryFoldersPaths);
                Ogre::Archive* archivePbs = archiveManager.load(dataFolder + mainFolderPath, "FileSystem", true);

                // Get the library archive(s)
                Ogre::ArchiveVec archivePbsLibraryFolders;
                libraryFolderPathIt = libraryFoldersPaths.begin();
                libraryFolderPathEn = libraryFoldersPaths.end();
                while (libraryFolderPathIt != libraryFolderPathEn)
                {
                    Ogre::Archive* archiveLibrary = archiveManager.load(dataFolder + *libraryFolderPathIt, "FileSystem", true);
                    archivePbsLibraryFolders.push_back(archiveLibrary);
                    ++libraryFolderPathIt;
                }

                // Create and register
                hlmsPbs = OGRE_NEW Ogre::HlmsPbs(archivePbs, &archivePbsLibraryFolders);
                hlmsManager->registerHlms(hlmsPbs);

                // hlmsPbs->setIndustryCompatible(true);
            }

            // HlmsTerra
            {
                Ogre::HlmsTerra::getDefaultPaths(mainFolderPath, libraryFoldersPaths);

                Ogre::Archive* archiveTerra = archiveManager.load(dataFolder + mainFolderPath, "FileSystem", true);

                Ogre::ArchiveVec archiveTerraLibraryFolders;
                libraryFolderPathIt = libraryFoldersPaths.begin();
                libraryFolderPathEn = libraryFoldersPaths.end();
                while (libraryFolderPathIt != libraryFolderPathEn)
                {
                    Ogre::Archive* archiveLibrary = archiveManager.load(dataFolder + *libraryFolderPathIt, "FileSystem", true);
                    archiveTerraLibraryFolders.push_back(archiveLibrary);
                    ++libraryFolderPathIt;
                }

                hlmsTerra = OGRE_NEW Ogre::HlmsTerra(archiveTerra, &archiveTerraLibraryFolders);
                hlmsManager->registerHlms(hlmsTerra, Ogre::HLMS_USER3);
                // Note: Terra piece files are added to PBS in setupHlms()
            }

            // Ocean
            {
                Ogre::String mainFolderPath;
                Ogre::StringVector libraryFolders;

                Ogre::HlmsOcean::getDefaultPaths(mainFolderPath, libraryFolders);

                Ogre::Archive* archiveOcean = archiveManager.load(dataFolder + mainFolderPath, "FileSystem", true);

                Ogre::ArchiveVec libraries;
                for (const auto& path : libraryFolders)
                {
                    libraries.push_back(archiveManager.load(dataFolder + path, "FileSystem", true));
                }

                hlmsOcean = OGRE_NEW Ogre::HlmsOcean(archiveOcean, &libraries);
                hlmsManager->registerHlms(hlmsOcean, Ogre::HLMS_USER1);
                // Note: Ocean piece files are added to PBS in setupHlms()
            }

            // HlmsWind
            {
                // Note: HlmsWind uses HLMS_USER0
                HlmsWind::getDefaultPaths(mainFolderPath, libraryFoldersPaths);

                Ogre::ArchiveVec archive;

                for (Ogre::String str : libraryFoldersPaths)
                {
                    Ogre::Archive* archiveLibrary = Ogre::ArchiveManager::getSingleton().load(dataFolder + str, "FileSystem", true);
                    archive.push_back(archiveLibrary);
                }

                Ogre::Archive* archivePbs = Ogre::ArchiveManager::getSingleton().load(dataFolder + mainFolderPath, "FileSystem", true);
                // Create and register the wind Hlms
                hlmsWind = OGRE_NEW HlmsWind(archivePbs, &archive);
                hlmsManager->registerHlms(hlmsWind, Ogre::HLMS_USER0);
            }

            // HlmsRiverOcean: river water of the RiverComponent ('Water Shader' Ocean), PBS plus its own pieces in Hlms/RiverOcean/Any
            {
                HlmsRiverOcean::getDefaultPaths(mainFolderPath, libraryFoldersPaths);

                Ogre::ArchiveVec archiveRiverOceanLibraryFolders;
                for (const Ogre::String& path : libraryFoldersPaths)
                {
                    archiveRiverOceanLibraryFolders.push_back(archiveManager.load(dataFolder + path, "FileSystem", true));
                }

                Ogre::Archive* archiveRiverOcean = archiveManager.load(dataFolder + mainFolderPath, "FileSystem", true);
                hlmsRiverOcean = OGRE_NEW HlmsRiverOcean(archiveRiverOcean, &archiveRiverOceanLibraryFolders);
                hlmsManager->registerHlms(hlmsRiverOcean, Ogre::HLMS_USER2);
            }

            // HlmsRim: rim light of the RimLightComponent, PBS plus its own pieces in Hlms/Rim/Any. Uses the HLMS_TOON slot, Ogre-Next has no Toon Hlms and all user slots are taken
            {
                HlmsRim::getDefaultPaths(mainFolderPath, libraryFoldersPaths);

                Ogre::ArchiveVec archiveRimLibraryFolders;
                for (const Ogre::String& path : libraryFoldersPaths)
                {
                    archiveRimLibraryFolders.push_back(archiveManager.load(dataFolder + path, "FileSystem", true));
                }

                Ogre::Archive* archiveRim = archiveManager.load(dataFolder + mainFolderPath, "FileSystem", true);
                hlmsRim = OGRE_NEW HlmsRim(archiveRim, &archiveRimLibraryFolders);
                hlmsManager->registerHlms(hlmsRim, Ogre::HLMS_TOON);
            }

            if (renderSystem->getName() == "Direct3D11 Rendering Subsystem")
            {
                // Set lower limits 512kb instead of the default 4MB per Hlms in D3D 11.0
                // and below to avoid saturating AMD's discard limit (8MB) or
                // saturate the PCIE bus in some low end machines.
                bool supportsNoOverwriteOnTextureBuffers;
                renderSystem->getCustomAttribute("MapNoOverwriteOnDynamicBufferSRV", &supportsNoOverwriteOnTextureBuffers);

                if (!supportsNoOverwriteOnTextureBuffers)
                {
                    hlmsPbs->setTextureBufferDefaultSize(512 * 1024);
                    hlmsUnlit->setTextureBufferDefaultSize(512 * 1024);
                    hlmsTerra->setTextureBufferDefaultSize(512 * 1024);
                    hlmsWind->setTextureBufferDefaultSize(512 * 1024);
                    hlmsOcean->setTextureBufferDefaultSize(512 * 1024);
                    hlmsRiverOcean->setTextureBufferDefaultSize(512 * 1024);
                    hlmsRim->setTextureBufferDefaultSize(512 * 1024);
                }
            }

            // Disable the nasty shader cache files creation on exe dir
            hlmsPbs->setDebugOutputPath(false, false);
            hlmsUnlit->setDebugOutputPath(false, false);
            hlmsTerra->setDebugOutputPath(false, false);
            hlmsOcean->setDebugOutputPath(false, false);
            hlmsRiverOcean->setDebugOutputPath(false, false);
            hlmsRim->setDebugOutputPath(false, false);

            // Set shader cache for faster loading
            this->loadHlmsDiskCache();
        }

        // Now reload PBS library with all needed piece files
        Ogre::String dataFolder = "../../media/";
        Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();

        Ogre::String shaderSyntax = "GLSL";
        if (renderSystem->getName() == "OpenGL ES 2.x Rendering Subsystem")
        {
            shaderSyntax = "GLSLES";
        }
        else if (renderSystem->getName() == "Direct3D11 Rendering Subsystem")
        {
            shaderSyntax = "HLSL";
        }
        else if (renderSystem->getName() == "Metal Rendering Subsystem")
        {
            shaderSyntax = "Metal";
        }

        Ogre::ArchiveManager& archiveManager = Ogre::ArchiveManager::getSingleton();

        // Get PBS and its data folder
        Ogre::Hlms* hlmsPbs = hlmsManager->getHlms(Ogre::HLMS_PBS);
        Ogre::Archive* archivePbs = hlmsPbs->getDataFolder();

        // Build library with default PBS paths
        Ogre::String mainFolderPath;
        Ogre::StringVector libraryFoldersPaths;
        Ogre::HlmsPbs::getDefaultPaths(mainFolderPath, libraryFoldersPaths);

        Ogre::ArchiveVec library;
        for (const auto& path : libraryFoldersPaths)
        {
            library.push_back(archiveManager.load(dataFolder + path, "FileSystem", true));
        }

        // Always add Terra shadows piece files (Terra is always registered)
        library.push_back(archiveManager.load(dataFolder + "Hlms/Terra/" + shaderSyntax + "/PbsTerraShadows", "FileSystem", true));

        // Always add Ocean piece files (Ocean is always registered)
        library.push_back(archiveManager.load(dataFolder + "Hlms/Ocean/" + shaderSyntax, "FileSystem", true));

        // Conditionally add Fog piece files

        // Reload PBS with the complete library
        // Causes afterwards crashes if detail normal maps are used!
        // hlmsPbs->reloadFrom(archivePbs, &library);
    }

    Core* Core::getSingletonPtr(void)
    {
        return msSingleton;
    }

    Core& Core::getSingleton(void)
    {
        assert(msSingleton);
        return (*msSingleton);
    }

    void Core::cleanPluginsCfg(bool isDebug)
    {
        Ogre::String pluginsCfgPath = isDebug ? "../Debug/plugins.cfg" : "../Release/plugins.cfg";
        std::unordered_set<std::string> availableDlls;
        Ogre::String scanFolder = isDebug ? "../Debug/plugins" : "../Release/plugins";
        Ogre::String debugSuffix = isDebug ? "_d" : "";

        // The folder may not exist (e.g. only a Release build is present). directory_iterator would throw then.
        std::error_code errorCode;
        if (false == std::filesystem::exists(scanFolder.c_str(), errorCode))
        {
            return;
        }

        // Scan the appropriate folder for DLL files
        for (const auto& entry : std::filesystem::directory_iterator(scanFolder.c_str(), errorCode))
        {
            if (entry.path().extension() == ".dll")
            {
                availableDlls.insert(entry.path().filename().string());
            }
        }

        // Read plugins.cfg
        std::ifstream inputFile(pluginsCfgPath.c_str());
        if (!inputFile.is_open())
        {
            return;
        }

        std::vector<Ogre::String> lines;
        Ogre::String line;

        // Read the configuration file and keep lines with existing plugins
        while (std::getline(inputFile, line))
        {
            if (line.rfind("Plugin=plugins/", 0) == 0) // Check if line starts with "Plugin=plugins/"
            {
                Ogre::String pluginName = line.substr(15); // Extract plugin name
                Ogre::String dllName = pluginName + ".dll";

                if (availableDlls.find(dllName.c_str()) == availableDlls.end())
                {
                    continue; // Skip adding this line to output (plugin is not in the plugins folder)
                }
            }
            lines.push_back(line);
        }
        inputFile.close();

        // Add missing DLLs from the plugins folder
        for (const auto& dll : availableDlls)
        {
            Ogre::String pluginName = dll.substr(0, dll.size() - 4); // Remove the ".dll" extension
            Ogre::String pluginEntry = "Plugin=plugins/" + pluginName;

            bool found = false;
            for (const auto& l : lines)
            {
                if (l.rfind(pluginEntry, 0) == 0) // Check if the plugin is already in the config
                {
                    found = true;
                    break;
                }
            }

            if (!found)
            {
                lines.push_back(pluginEntry); // Add the missing plugin entry to the list
            }
        }

        // Write back the filtered content with added plugins
        std::ofstream outputFile(pluginsCfgPath.c_str(), std::ios::trunc);
        if (!outputFile.is_open())
        {
            return;
        }

        for (const auto& l : lines)
        {
            outputFile << l.c_str() << '\n';
        }
        outputFile.close();
    }

    std::vector<Ogre::String> Core::getAllPluginNames(void)
    {
        Ogre::String allPluginsCfgPath = "../resources/AllPlugins.cfg";
        std::vector<Ogre::String> pluginNames;

        std::ifstream inputFile(allPluginsCfgPath);
        if (!inputFile.is_open())
        {
            return pluginNames;
        }

        Ogre::String line;
        while (std::getline(inputFile, line))
        {
            if (line.rfind("Plugin=plugins/", 0) == 0) // Check if line starts with "Plugin=plugins/"
            {
                pluginNames.push_back(line.substr(15)); // Extract plugin name
            }
        }

        inputFile.close();
        return pluginNames;
    }

    std::vector<Ogre::String> Core::getAvailablePluginNames(void)
    {
        Ogre::String allPluginsCfgPath = "../Release/plugins.cfg";
        std::vector<Ogre::String> pluginNames;

        std::ifstream inputFile(allPluginsCfgPath);
        if (!inputFile.is_open())
        {
            return pluginNames;
        }

        Ogre::String line;
        while (std::getline(inputFile, line))
        {
            if (line.rfind("Plugin=plugins/", 0) == 0) // Check if line starts with "Plugin=plugins/"
            {
                pluginNames.push_back(line.substr(15)); // Extract plugin name
            }
        }

        inputFile.close();
        return pluginNames;
    }

    void Core::setRenderThreadId(std::thread::id id)
    {
        this->renderThreadId = id;
    }

    bool Core::isInRenderThread(void) const
    {
        return std::this_thread::get_id() == this->renderThreadId;
    }

    void Core::initMyGui(Ogre::SceneManager* sceneManager, Ogre::Camera* camera, const Ogre::String& logName)
    {
        this->myGuiOgrePlatform = new MyGUI::Ogre2Platform();
        // Attention: Must be initilialized for all groups and not only for essential, else only images from essential are known!
        this->myGuiOgrePlatform->initialise(this->renderWindow, sceneManager, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, logName);

        this->myGui = new MyGUI::Gui();
        this->myGui->initialise("MyGUI_Core.xml");

        // MyGUI::ResourceManager::getInstancePtr()->load("FrameworkMicroFont.xml");
        // MyGUI::FontManager::getInstancePtr()->setDefaultFont("MicroFont_11");

        MyGUI::ResourceManager::getInstancePtr()->load("FrameworkFonts.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("NOWA_Font.xml");
        MyGUI::FontManager::getInstancePtr()->setDefaultFont("NOWA_10_Font");
        MyGUI::ResourceManager::getInstancePtr()->load("EditorLanguage.xml");
        MyGUI::LanguageManager::getInstancePtr()->loadUserTags("EditorLanguageEnglishTag.xml");
        MyGUI::LanguageManager::getInstancePtr()->loadUserTags("EditorLanguageGermanTag.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_PointerImages.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_Pointers.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("DemoPointersW32.xml");

        // E.g. on a Steam Deck the pointer is hidden from the start.
        MyGUI::PointerManager::getInstance().setSuppressed(false == this->mouseInUse);

        // MyGUI::ResourceManager::getInstancePtr()->load("FrameworkMicroFont.xml");

        // MyGUI::ResourceManager::getInstancePtr()->setDefaultFont("DejaVuSansFont_13");

        if (0 == this->optionLanguage)
        {
            MyGUI::LanguageManager::getInstance().setCurrentLanguage("English");
        }
        else if (1 == this->optionLanguage)
        {
            MyGUI::LanguageManager::getInstance().setCurrentLanguage("German");
        }
        // Later add method to choose skin
        // MyGUI_BlueWhiteSkins.xml
        // MyGUI_BlackBlueSkins.xml
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_BlackBlueSkins.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_Skin_BlackTheme.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_Template_BlackTheme.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_DarkTemplate.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_DarkSkin.xml");

        // Load images for buttons
        // Attention: Optional resources (e.g. Brushes.xml only exists for the editor). Only load them if they can be found,
        // otherwise every load() writes two error lines into the log of the game.
        auto loadMyGUIResourceIfExists = [](const char* fileName)
        {
            if (true == MyGUI::DataManager::getInstance().isDataExist(fileName))
            {
                MyGUI::ResourceManager::getInstance().load(fileName);
            }
        };

        loadMyGUIResourceIfExists("ButtonsImages.xml");
        // Load skin for +- expand button for each panel cell
        MyGUI::ResourceManager::getInstance().load("ButtonExpandSkin.xml");
        loadMyGUIResourceIfExists("Brushes.xml");
        MyGUI::ResourceManager::getInstance().load("Minimap.xml");
        MyGUI::ResourceManager::getInstance().load("MyGUI_NOWA_Images.xml");

        MyGUI::ResourceManager::getInstancePtr()->load("InventoryPanel.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("WoodWindowSkin.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("MyGUI_WoodButton.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("WoodSliderSkin.xml");
        loadMyGUIResourceIfExists("WoodButtonSkin.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("ProgressValueBar.xml");
        MyGUI::ResourceManager::getInstancePtr()->load("WoodControlsSkin.xml");
    }

    void Core::setSceneManagerForMyGuiPlatform(Ogre::SceneManager* sceneManager)
    {
        this->myGuiOgrePlatform->getRenderManagerPtr()->setSceneManager(sceneManager);
    }

    void Core::setCurrentScenePath(const Ogre::String& currentScenePath)
    {
        this->currentScenePath = currentScenePath;
        size_t found = currentScenePath.find_last_of("/\\");
        if (Ogre::String::npos != found)
        {
            this->currentProjectPath = this->getProjectFilePathNameFromPath(currentScenePath);
            this->sceneName = this->currentScenePath.substr(found + 1, this->currentScenePath.size() - found - 7);
        }
    }

    Ogre::String Core::getCurrentScenePath(void) const
    {
        return this->currentScenePath;
    }

    Ogre::String Core::getCurrentProjectPath(void) const
    {
        return this->currentProjectPath;
    }

    void Core::setProjectName(const Ogre::String& projectName)
    {
        this->projectName = projectName;
    }

    Ogre::String Core::getProjectName(void) const
    {
        return this->projectName;
    }

    Ogre::String Core::getSceneName(void) const
    {
        return this->sceneName;
    }

    void Core::setCurrentSceneBounds(const Ogre::Vector3& mostLeftNearPosition, const Ogre::Vector3& mostRightFarPosition)
    {
        this->mostLeftNearPosition = mostLeftNearPosition;
        this->mostRightFarPosition = mostRightFarPosition;

        // Send event and set bounds for current scene
        boost::shared_ptr<EventDataBoundsUpdated> eventDataBoundsUpdated(boost::make_shared<EventDataBoundsUpdated>(this->mostLeftNearPosition, this->mostRightFarPosition));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataBoundsUpdated);
    }

    // =========================================================================
    // Core::applyDefaultGraphicsOptions
    //
    // Forces the Direct3D11 render system and applies all fixed options.
    // If keepExistingUserValues is true, the user configurable options
    // (Video Mode, Full Screen, VSync, VSync Interval, FSAA) are left untouched
    // but still validated against the possible values of the current hardware.
    // =========================================================================
    void Core::applyDefaultGraphicsOptions(bool keepExistingUserValues)
    {
        Ogre::RenderSystem* renderSystem = this->root->getRenderSystemByName("Direct3D11 Rendering Subsystem");
        if (nullptr == renderSystem)
        {
            Ogre::String description = "[Core] Could not find the 'Direct3D11 Rendering Subsystem'. This application requires Direct3D11. "
                                       "Please check the plugins.cfg and make sure RenderSystem_Direct3D11 is listed and the DLL does exist!";
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, description);
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, description + "\n", "NOWA");
        }

        this->root->setRenderSystem(renderSystem);

        Ogre::ConfigOptionMap& configOptions = renderSystem->getConfigOptions();

        // ── Fixed options, never exposed in the GraphicsConfigurationComponent ──
        renderSystem->setConfigOption("sRGB Gamma Conversion", "Yes");
        renderSystem->setConfigOption("Floating-point mode", "Fastest");
        renderSystem->setConfigOption("Fast Shader Build Hack", "Yes");
        renderSystem->setConfigOption("Vendor Extensions", "Auto");
        renderSystem->setConfigOption("Driver type", "Hardware");
        renderSystem->setConfigOption("Allow NVPerfHUD", "No");
        renderSystem->setConfigOption("Backbuffer Count", "Auto");
        renderSystem->setConfigOption("Information Queue Exceptions Bottom Level", "No information queue exceptions");

        if (true == this->isConfigOptionValueValid(configOptions, "Rendering Device", "(default)"))
        {
            renderSystem->setConfigOption("Rendering Device", "(default)");
        }

        if (true == keepExistingUserValues)
        {
            // Only validate what the user already has. If a stored value is no longer
            // supported (monitor changed, driver update), fall back to the default.
            if (false == this->isConfigOptionValueValid(configOptions, "Video Mode", configOptions["Video Mode"].currentValue))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] The stored video mode '" + configOptions["Video Mode"].currentValue + "' is not supported anymore. Falling back to the desktop resolution.");
                keepExistingUserValues = false;
            }
            else if (false == this->isConfigOptionValueValid(configOptions, "FSAA", configOptions["FSAA"].currentValue))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] The stored FSAA value '" + configOptions["FSAA"].currentValue + "' is not supported anymore. Falling back to 'None'.");
                renderSystem->setConfigOption("FSAA", "None");
            }
        }

        // On a Steam Deck at most 2x MSAA: higher levels made the game hitch on its small iGPU, and on the 7" screen at 1280x800 the
        // difference cannot be seen. Also a value the user stored earlier (e.g. 4x from a test) is lowered, see getAvailableFSAAModes.
        if (true == keepExistingUserValues && true == this->steamDeck && getFSAASampleCount(configOptions["FSAA"].currentValue) > 2)
        {
            const Ogre::String lowered = true == this->isConfigOptionValueValid(configOptions, "FSAA", "2x MSAA") ? "2x MSAA" : "None";
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Steam Deck: FSAA '" + configOptions["FSAA"].currentValue + "' lowered to '" + lowered + "'.");
            renderSystem->setConfigOption("FSAA", lowered);
        }

        if (false == keepExistingUserValues)
        {
            // ── Determine the current desktop resolution ──────────────────────
            unsigned int desktopWidth = 1280;
            unsigned int desktopHeight = 720;

            DEVMODE devMode;
            memset(&devMode, 0, sizeof(devMode));
            devMode.dmSize = sizeof(devMode);

            if (0 != EnumDisplaySettings(nullptr, ENUM_CURRENT_SETTINGS, &devMode))
            {
                desktopWidth = static_cast<unsigned int>(devMode.dmPelsWidth);
                desktopHeight = static_cast<unsigned int>(devMode.dmPelsHeight);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Detected desktop resolution: " + Ogre::StringConverter::toString(desktopWidth) + " x " + Ogre::StringConverter::toString(desktopHeight));
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Could not detect the desktop resolution. Using 1280 x 720 as fallback.");
            }

            Ogre::String videoMode = this->findMatchingVideoMode(configOptions["Video Mode"].possibleValues, desktopWidth, desktopHeight);
            if (false == videoMode.empty())
            {
                renderSystem->setConfigOption("Video Mode", videoMode);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Using default video mode: " + videoMode);
            }

            renderSystem->setConfigOption("Full Screen", "Yes");
            // VSync off by default: With VSync the blocking Present() samples the interpolated frames at uneven times and camera rides judder.
            // Without VSync the GraphicsModule paces the frames itself at an even cadence (DesiredFramesUpdates, default: monitor refresh rate).
            // On a Steam Deck gamescope composites every frame, so there is no tearing. VSync can only be switched on by hand in the graphics cfg.
            renderSystem->setConfigOption("VSync", "No");
            renderSystem->setConfigOption("VSync Interval", "1");

            // On a Steam Deck (Steam sets "SteamDeck=1", also under Proton) 4x MSAA costs too much GPU time for its small iGPU, so start with 2x
            bool isSteamDeck = false;
            const char* steamDeckEnvironment = std::getenv("SteamDeck");
            if (nullptr != steamDeckEnvironment && Ogre::String("1") == steamDeckEnvironment)
            {
                isSteamDeck = true;
            }

            // Prefer 4x MSAA, but only if the hardware reports it
            if (false == isSteamDeck && true == this->isConfigOptionValueValid(configOptions, "FSAA", "4x MSAA"))
            {
                renderSystem->setConfigOption("FSAA", "4x MSAA");
            }
            else if (true == this->isConfigOptionValueValid(configOptions, "FSAA", "2x MSAA"))
            {
                renderSystem->setConfigOption("FSAA", "2x MSAA");
            }
            else
            {
                renderSystem->setConfigOption("FSAA", "None");
            }
        }

        Ogre::String validationError = renderSystem->validateConfigOptions();
        if (false == validationError.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Graphics configuration validation failed: " + validationError);
        }

        this->root->saveConfig();
    }

    // =========================================================================
    // Core::findMatchingVideoMode
    //
    // Searches for a video mode string matching the given resolution.
    // Falls back to the largest supported mode that is not bigger than the
    // desktop resolution and finally to the largest mode at all.
    // =========================================================================
    Ogre::String Core::findMatchingVideoMode(const Ogre::StringVector& possibleValues, unsigned int width, unsigned int height) const
    {
        if (true == possibleValues.empty())
        {
            return "";
        }

        Ogre::String bestFittingMode;
        unsigned int bestFittingPixels = 0;
        Ogre::String largestMode;
        unsigned int largestPixels = 0;

        for (size_t i = 0; i < possibleValues.size(); i++)
        {
            const Ogre::String& currentMode = possibleValues[i];

            // Format is: "1920 x 1080 @ 32-bit colour"
            Ogre::String::size_type separatorPosition = currentMode.find('x');
            if (Ogre::String::npos == separatorPosition)
            {
                continue;
            }

            unsigned int currentWidth = static_cast<unsigned int>(Ogre::StringConverter::parseInt(currentMode.substr(0, separatorPosition)));

            Ogre::String remainder = currentMode.substr(separatorPosition + 1);
            unsigned int currentHeight = static_cast<unsigned int>(Ogre::StringConverter::parseInt(remainder));

            if (0 == currentWidth || 0 == currentHeight)
            {
                continue;
            }

            const unsigned int currentPixels = currentWidth * currentHeight;

            if (currentWidth == width && currentHeight == height)
            {
                // Exact match, nothing better can be found
                return currentMode;
            }

            if (currentWidth <= width && currentHeight <= height && currentPixels > bestFittingPixels)
            {
                bestFittingPixels = currentPixels;
                bestFittingMode = currentMode;
            }

            if (currentPixels > largestPixels)
            {
                largestPixels = currentPixels;
                largestMode = currentMode;
            }
        }

        if (false == bestFittingMode.empty())
        {
            return bestFittingMode;
        }

        return largestMode;
    }

    // =========================================================================
    // Core::isConfigOptionValueValid
    // =========================================================================
    bool Core::isConfigOptionValueValid(const Ogre::ConfigOptionMap& configOptions, const Ogre::String& optionName, const Ogre::String& value) const
    {
        Ogre::ConfigOptionMap::const_iterator it = configOptions.find(optionName);
        if (it == configOptions.cend())
        {
            return false;
        }

        if (true == it->second.possibleValues.empty())
        {
            // Option without a fixed value list, e.g. a free text option
            return true;
        }

        for (size_t i = 0; i < it->second.possibleValues.size(); i++)
        {
            if (it->second.possibleValues[i] == value)
            {
                return true;
            }
        }

        return false;
    }

    // =========================================================================
    // Core::setVideoMode
    // =========================================================================
    bool Core::setVideoMode(unsigned int width, unsigned int height)
    {
        if (nullptr == this->renderWindow || nullptr == this->root->getRenderSystem())
        {
            return false;
        }

        if (0 == width || 0 == height)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Cannot set video mode, because the given resolution is invalid.");
            return false;
        }

        Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();
        Ogre::ConfigOptionMap& configOptions = renderSystem->getConfigOptions();

        Ogre::String videoMode = this->findMatchingVideoMode(configOptions["Video Mode"].possibleValues, width, height);
        if (true == videoMode.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Cannot set video mode " + Ogre::StringConverter::toString(width) + " x " + Ogre::StringConverter::toString(height) + ", because it is not supported.");
            return false;
        }

        renderSystem->setConfigOption("Video Mode", videoMode);

#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
        if (true == this->getIsFullscreen())
        {
            // Borderless fullscreen always covers the whole monitor. The video mode is stored and used, when switching to windowed mode.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Video mode " + videoMode + " stored. In borderless fullscreen the monitor resolution is used, the video mode applies in windowed mode.");
            return true;
        }
#endif

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, width, height]()
        {
            this->renderWindow->requestResolution(width, height);
            this->renderWindow->windowMovedOrResized();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::setVideoMode");

        // Actualizes the mouse clipping size and propagates the new size to MyGUI and all cameras
        this->windowResized(this->renderWindow);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Video mode changed to: " + videoMode);

        return true;
    }

    // =========================================================================
    // Core::setFullscreen
    // =========================================================================
    bool Core::setFullscreen(bool fullscreen, unsigned int monitorIndex)
    {
        if (nullptr == this->renderWindow || nullptr == this->root->getRenderSystem())
        {
            return false;
        }

        Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();

        if (true == fullscreen)
        {
            renderSystem->setConfigOption("Full Screen", "Yes");
        }
        else
        {
            renderSystem->setConfigOption("Full Screen", "No");
        }

        std::pair<unsigned int, unsigned int> resolution = this->getCurrentVideoModeResolution();

#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
        {
            // Borderless: Just restyle and resize the window, then let the swap chain follow on the render thread
            HWND hwnd = nullptr;
            this->renderWindow->getCustomAttribute("WINDOW", &hwnd);

            if (nullptr != hwnd && GetWindowThreadProcessId(hwnd, nullptr) == GetCurrentThreadId())
            {
                // Called on the thread, which owns the window (logic/main thread)
                applyBorderlessFullscreenWindow(hwnd, fullscreen, this->borderType, resolution.first, resolution.second);

                NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    this->renderWindow->windowMovedOrResized();
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::setFullscreen");
            }
            else
            {
                // Attention: E.g. called from a MyGUI button (render thread). Changing the window from here would send messages to the logic thread and could deadlock,
                // so the window change is done on the logic thread without waiting. The window messages (WM_SIZE) actualize the sizes afterwards (Core::windowResized).
                const Ogre::String borderType = this->borderType;
                AppStateManager::getSingletonPtr()->enqueue(
                    [this, hwnd, fullscreen, borderType, resolution]()
                    {
                        applyBorderlessFullscreenWindow(hwnd, fullscreen, borderType, resolution.first, resolution.second);

                        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                        {
                            this->renderWindow->windowMovedOrResized();
                        };
                        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "Core::setFullscreen");
                    });
            }
        }
#else
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, fullscreen, monitorIndex, resolution]()
        {
            this->renderWindow->requestFullscreenSwitch(fullscreen, false, monitorIndex, resolution.first, resolution.second, 0, 0);
            this->renderWindow->windowMovedOrResized();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::setFullscreen");
#endif

        this->windowResized(this->renderWindow);

        if (true == fullscreen)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Switched to fullscreen mode.");
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Switched to windowed mode.");
        }

        return true;
    }

    // =========================================================================
    // Core::setFSAA
    //
    // Anti aliasing is baked into the render window texture at creation time.
    // There is no supported way in Ogre-Next to change it without recreating
    // the window, which would invalidate every workspace, compositor texture
    // and the MyGUI render manager. Therefore the value is only stored and
    // takes effect after an application restart.
    // =========================================================================
    bool Core::setFSAA(const Ogre::String& fsaaValue)
    {
        if (nullptr == this->root->getRenderSystem())
        {
            return false;
        }

        Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();
        Ogre::ConfigOptionMap& configOptions = renderSystem->getConfigOptions();

        if (false == this->isConfigOptionValueValid(configOptions, "FSAA", fsaaValue))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Cannot set FSAA to '" + fsaaValue + "', because it is not supported.");
            return false;
        }

        renderSystem->setConfigOption("FSAA", fsaaValue);
        this->root->saveConfig();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] FSAA stored as '" + fsaaValue + "'. A restart is required for this to take effect.");

        return true;
    }

    // =========================================================================
    // Core::getAvailableVideoModes
    // =========================================================================
    std::vector<Ogre::String> Core::getAvailableVideoModes(void) const
    {
        std::vector<Ogre::String> videoModes;

        if (nullptr == this->root->getRenderSystem())
        {
            return videoModes;
        }

        const Ogre::ConfigOptionMap& configOptions = this->root->getRenderSystem()->getConfigOptions();
        Ogre::ConfigOptionMap::const_iterator it = configOptions.find("Video Mode");
        if (it == configOptions.cend())
        {
            return videoModes;
        }

        for (size_t i = 0; i < it->second.possibleValues.size(); i++)
        {
            videoModes.emplace_back(it->second.possibleValues[i]);
        }

        return videoModes;
    }

    // =========================================================================
    // Core::getAvailableFSAAModes
    // =========================================================================
    std::vector<Ogre::String> Core::getAvailableFSAAModes(void) const
    {
        std::vector<Ogre::String> fsaaModes;

        if (nullptr == this->root->getRenderSystem())
        {
            return fsaaModes;
        }

        const Ogre::ConfigOptionMap& configOptions = this->root->getRenderSystem()->getConfigOptions();
        Ogre::ConfigOptionMap::const_iterator it = configOptions.find("FSAA");
        if (it == configOptions.cend())
        {
            return fsaaModes;
        }

        for (size_t i = 0; i < it->second.possibleValues.size(); i++)
        {
            // Steam Deck: nothing above 2x MSAA is offered (hitches, not visible on its screen), see the config setup.
            if (true == this->steamDeck && getFSAASampleCount(it->second.possibleValues[i]) > 2)
            {
                continue;
            }
            fsaaModes.emplace_back(it->second.possibleValues[i]);
        }

        return fsaaModes;
    }

    // =========================================================================
    // Core::getAvailableRenderingDevices
    // =========================================================================
    std::vector<Ogre::String> Core::getAvailableRenderingDevices(void) const
    {
        std::vector<Ogre::String> renderingDevices;

        if (nullptr == this->root->getRenderSystem())
        {
            return renderingDevices;
        }

        const Ogre::ConfigOptionMap& configOptions = this->root->getRenderSystem()->getConfigOptions();
        Ogre::ConfigOptionMap::const_iterator it = configOptions.find("Rendering Device");
        if (it == configOptions.cend())
        {
            return renderingDevices;
        }

        for (size_t i = 0; i < it->second.possibleValues.size(); i++)
        {
            renderingDevices.emplace_back(it->second.possibleValues[i]);
        }

        return renderingDevices;
    }

    // =========================================================================
    // Core::getCurrentVideoMode
    // =========================================================================
    Ogre::String Core::getCurrentVideoMode(void) const
    {
        if (nullptr == this->root->getRenderSystem())
        {
            return "";
        }

        const Ogre::ConfigOptionMap& configOptions = this->root->getRenderSystem()->getConfigOptions();
        Ogre::ConfigOptionMap::const_iterator it = configOptions.find("Video Mode");
        if (it == configOptions.cend())
        {
            return "";
        }

        return it->second.currentValue;
    }

    // =========================================================================
    // Core::getCurrentVideoModeResolution
    // =========================================================================
    std::pair<unsigned int, unsigned int> Core::getCurrentVideoModeResolution(void) const
    {
        unsigned int width = 1280;
        unsigned int height = 720;

        Ogre::String videoMode = this->getCurrentVideoMode();
        if (true == videoMode.empty())
        {
            return std::make_pair(width, height);
        }

        Ogre::String::size_type separatorPosition = videoMode.find('x');
        if (Ogre::String::npos == separatorPosition)
        {
            return std::make_pair(width, height);
        }

        width = static_cast<unsigned int>(Ogre::StringConverter::parseInt(videoMode.substr(0, separatorPosition)));
        height = static_cast<unsigned int>(Ogre::StringConverter::parseInt(videoMode.substr(separatorPosition + 1)));

        if (0 == width || 0 == height)
        {
            width = 1280;
            height = 720;
        }

        return std::make_pair(width, height);
    }

    // =========================================================================
    // Core::getIsFullscreen
    // =========================================================================
    bool Core::getIsFullscreen(void) const
    {
        if (nullptr == this->root->getRenderSystem())
        {
            return false;
        }

        const Ogre::ConfigOptionMap& configOptions = this->root->getRenderSystem()->getConfigOptions();
        Ogre::ConfigOptionMap::const_iterator it = configOptions.find("Full Screen");
        if (it == configOptions.cend())
        {
            return false;
        }

        return Ogre::StringConverter::parseBool(it->second.currentValue);
    }

    // =========================================================================
    // Core::getCurrentFSAA
    // =========================================================================
    Ogre::String Core::getCurrentFSAA(void) const
    {
        if (nullptr == this->root->getRenderSystem())
        {
            return "None";
        }

        const Ogre::ConfigOptionMap& configOptions = this->root->getRenderSystem()->getConfigOptions();
        Ogre::ConfigOptionMap::const_iterator it = configOptions.find("FSAA");
        if (it == configOptions.cend())
        {
            return "None";
        }

        return it->second.currentValue;
    }

    // =========================================================================
    // Core::saveGraphicsConfig
    // =========================================================================
    void Core::saveGraphicsConfig(void)
    {
        if (nullptr == this->root)
        {
            return;
        }

        this->root->saveConfig();
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Graphics configuration saved to: " + this->getUserConfigurationFilePathName(this->graphicsConfigName));
    }

    // =========================================================================
    // Core::getUseDefaultGraphicsOptions
    // =========================================================================
    bool Core::getUseDefaultGraphicsOptions(void) const
    {
        return this->useDefaultGraphicsOptions;
    }

    // =========================================================================
    // Core::applyGlobalGraphicsQuality
    //
    // Applies the player facing quality overrides to the given scene.
    // A setting left at its sentinel (-1 for shadow quality, 0.0f for shadow far
    // distance) means: do not override, keep the value the level designer authored.
    // Core does not own a scene manager, each app state does, therefore it must be
    // fed from the outside, exactly like in Core::setSettings.
    // =========================================================================
    void Core::applyGlobalGraphicsQuality(Ogre::SceneManager* sceneManager)
    {
        // Shadow quality is handled completely by the WorkspaceModule, no scene manager needed
        if (this->optionShadowQuality >= 0)
        {
            if (true == NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->hasAnyWorkspace())
            {
                NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->setShadowQuality(static_cast<Ogre::HlmsPbs::ShadowFilter>(this->optionShadowQuality), true);

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[Core] Applied global shadow quality override: " + Ogre::StringConverter::toString(this->optionShadowQuality));
            }
        }

        // Shadow far distance is a scene manager property
        if (this->optionShadowFarDistance > 0.0f && nullptr != sceneManager)
        {
            const Ogre::Real shadowFarDistance = this->optionShadowFarDistance;

            NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, shadowFarDistance]()
            {
                sceneManager->setShadowFarDistance(shadowFarDistance);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::applyGlobalGraphicsQuality shadowFarDistance");

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[Core] Applied global shadow far distance override: " + Ogre::StringConverter::toString(shadowFarDistance));
        }
    }

    // =========================================================================
    // Core::setShadowQuality
    //
    // 0 = PCF 2x2, 1 = PCF 3x3, 2 = PCF 4x4, 3 = Exponential Shadow Maps,
    // -1 = do not override, use the value of the currently loaded scene.
    // Applied at once, because the WorkspaceModule recreates the workspace itself.
    // =========================================================================
    void Core::setShadowQuality(short shadowQuality)
    {
        if (shadowQuality > 3)
        {
            shadowQuality = 3;
        }
        if (shadowQuality < -1)
        {
            shadowQuality = -1;
        }

        this->optionShadowQuality = shadowQuality;

        if (this->optionShadowQuality >= 0)
        {
            if (true == NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->hasAnyWorkspace())
            {
                NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->setShadowQuality(static_cast<Ogre::HlmsPbs::ShadowFilter>(this->optionShadowQuality), true);
            }
        }
    }

    // =========================================================================
    // Core::getShadowQuality
    // =========================================================================
    short Core::getShadowQuality(void) const
    {
        return this->optionShadowQuality;
    }

    // =========================================================================
    // Core::setShadowFarDistance
    //
    // The scene manager must be fed from the outside, because Core does not own one.
    // A value <= 0 means: do not override, use the value of the currently loaded scene.
    // =========================================================================
    void Core::setShadowFarDistance(Ogre::SceneManager* sceneManager, Ogre::Real shadowFarDistance)
    {
        if (shadowFarDistance < 0.0f)
        {
            shadowFarDistance = 0.0f;
        }

        this->optionShadowFarDistance = shadowFarDistance;

        if (this->optionShadowFarDistance > 0.0f && nullptr != sceneManager)
        {
            const Ogre::Real distance = this->optionShadowFarDistance;

            NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, distance]()
            {
                sceneManager->setShadowFarDistance(distance);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::setShadowFarDistance");
        }
    }

    // =========================================================================
    // Core::getShadowFarDistance
    // =========================================================================
    Ogre::Real Core::getShadowFarDistance(void) const
    {
        return this->optionShadowFarDistance;
    }

    Ogre::Vector3 Core::getCurrentSceneBoundLeftNear(void)
    {
        return this->mostLeftNearPosition;
    }

    Ogre::Vector3 Core::getCurrentSceneBoundRightFar(void)
    {
        return this->mostRightFarPosition;
    }

    bool Core::getIsSceneBeingDestroyed(void) const
    {
        return true == AppStateManager::getSingletonPtr()->bShutdown || true == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsDestroying();
    }

    bool Core::getIsGame(void) const
    {
        return this->isGame;
    }

    PluginFactory* Core::getPluginFactory(void) const
    {
        return this->pluginFactory;
    }

    void Core::setSettings(Ogre::SceneManager* sceneManager, Ogre::Light* light, Ogre::Camera* camera, const ProjectParameter& projectParameter, bool recreateWorkspace)
    {
        if (nullptr != light)
        {
            /*
            Tip: Set the upperHemisphere to a cold colour (e.g. blueish sky) and lowerHemisphere
                to a warm colour (e.g. sun-yellowish, orange) and the hemisphereDir in the opposite
                direction of your main directional light for a convincing look.
            */
            sceneManager->setAmbientLight(Ogre::ColourValue(projectParameter.ambientLightUpperHemisphere.r, projectParameter.ambientLightUpperHemisphere.g, projectParameter.ambientLightUpperHemisphere.b),
                Ogre::ColourValue(projectParameter.ambientLightLowerHemisphere.r, projectParameter.ambientLightLowerHemisphere.g, projectParameter.ambientLightLowerHemisphere.b) /* * 0.065f * 0.75f*/,
                -light->getDirection() /* + Ogre::Vector3::UNIT_Y * 0.2f*/, projectParameter.envmapScale);
        }
        else
        {
            sceneManager->setAmbientLight(Ogre::ColourValue(projectParameter.ambientLightUpperHemisphere.r, projectParameter.ambientLightUpperHemisphere.g, projectParameter.ambientLightUpperHemisphere.b),
                Ogre::ColourValue(projectParameter.ambientLightLowerHemisphere.r, projectParameter.ambientLightLowerHemisphere.g, projectParameter.ambientLightLowerHemisphere.b) /* * 0.065f * 0.75f*/, projectParameter.hemisphereDir.normalisedCopy(),
                projectParameter.envmapScale);
        }

        // Set sane defaults for proper shadow mapping
        sceneManager->setShadowFarDistance(projectParameter.shadowFarDistance);
        sceneManager->setShadowDirectionalLightExtrusionDistance(projectParameter.shadowDirectionalLightExtrusionDistance);
        sceneManager->setShadowDirLightTextureOffset(projectParameter.shadowDirLightTextureOffset);

        // sceneManager->setShadowTextureFadeStart(0.8f);
        // sceneManager->setShadowTextureFadeEnd(0.9f);

        // Just a test: https://forums.ogre3d.org/viewtopic.php?t=96470
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
        Ogre::HlmsPbs* hlmsPbs = static_cast<Ogre::HlmsPbs*>(hlmsManager->getHlms(Ogre::HLMS_PBS));

        if (0 == projectParameter.forwardMode)
        {
            hlmsPbs->setUseLightBuffers(false);
            sceneManager->setForward3D(false, projectParameter.lightWidth, projectParameter.lightHeight, projectParameter.numLightSlices, projectParameter.lightsPerCell, projectParameter.minLightDistance, projectParameter.maxLightDistance);
            sceneManager->setForwardClustered(false, projectParameter.lightWidth, projectParameter.lightHeight, projectParameter.numLightSlices, projectParameter.lightsPerCell, 10, 10, projectParameter.minLightDistance,
                projectParameter.maxLightDistance);
        }
        else if (1 == projectParameter.forwardMode)
        {
            hlmsPbs->setUseLightBuffers(true);
            sceneManager->setForward3D(true, projectParameter.lightWidth, projectParameter.lightHeight, projectParameter.numLightSlices, projectParameter.lightsPerCell, projectParameter.minLightDistance, projectParameter.maxLightDistance);
        }
        else if (2 == projectParameter.forwardMode)
        {
            hlmsPbs->setUseLightBuffers(true);
            sceneManager->setForwardClustered(true, projectParameter.lightWidth, projectParameter.lightHeight, projectParameter.numLightSlices, projectParameter.lightsPerCell, 10, 10, projectParameter.minLightDistance,
                projectParameter.maxLightDistance);
        }

        NOWA::Core::getSingletonPtr()->setGlobalRenderDistance(projectParameter.renderDistance);

        OgreNewt::World* ogreNewt = NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        if (nullptr != ogreNewt)
        {
            ogreNewt->setSolverModel(projectParameter.solverModel);
            ogreNewt->setThreadCount(projectParameter.physicsThreadCount);
            ogreNewt->setDefaultLinearDamping(projectParameter.linearDamping);
            ogreNewt->setDefaultAngularDamping(projectParameter.angularDamping);
            NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->setGlobalGravity(projectParameter.gravity);
        }

        sceneManager->setShadowColour(Ogre::ColourValue(projectParameter.shadowColor.r, projectParameter.shadowColor.g, projectParameter.shadowColor.b, 1.0f));
        NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->setShadowQuality(static_cast<Ogre::HlmsPbs::ShadowFilter>(projectParameter.shadowQualityIndex), recreateWorkspace);
        NOWA::AppStateManager::getSingletonPtr()->getWorkspaceModule()->setAmbientLightMode(static_cast<Ogre::HlmsPbs::AmbientLightMode>(projectParameter.ambientLightModeIndex));

        // The player configured quality overrides win over the values the level designer authored in the ProjectParameter.
        // Must be applied last, otherwise loading a scene would silently reset what the player has chosen in the options menu.
        this->applyGlobalGraphicsQuality(sceneManager);
    }

    void Core::setPolygonMode(unsigned short mode)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, mode]()
        {
            Ogre::HlmsPbs* hlmsPbs = dynamic_cast<Ogre::HlmsPbs*>(NOWA::Core::getSingletonPtr()->getOgreRoot()->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
            if (nullptr != hlmsPbs)
            {
                Ogre::Hlms::HlmsDatablockMap::const_iterator itor = hlmsPbs->getDatablockMap().begin();
                Ogre::Hlms::HlmsDatablockMap::const_iterator end = hlmsPbs->getDatablockMap().end();
                while (itor != end)
                {
                    Ogre::HlmsPbsDatablock* datablock = static_cast<Ogre::HlmsPbsDatablock*>(itor->second.datablock);
                    Ogre::HlmsMacroblock macroblock = *datablock->getMacroblock();
                    macroblock.mPolygonMode = static_cast<Ogre::PolygonMode>(mode);

                    const Ogre::HlmsMacroblock* finalMacroblock = this->root->getHlmsManager()->getMacroblock(macroblock);
                    datablock->setMacroblock(finalMacroblock);

                    ++itor;
                }
            }
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::setPolygonMode");
    }

    void Core::changeWindowTitle(const Ogre::String& title)
    {
        const char* charTitle = title.c_str();

#ifdef WIN32
        HWND hWnd;
        this->renderWindow->getCustomAttribute("WINDOW", &hWnd);
        // LPCWSTR titleFoo = TEXT(title);
        SetWindowText(hWnd, title.c_str());
#else
        // FIXME
        //    XStoreName(display, frame_window, charTitle);
#endif
    }

    Ogre::String Core::getApplicationName(void) const
    {
        return this->title;
    }

    void Core::setWindowPosition(int x, int y)
    {
        /*boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);*/

        RECT desktop;
        // Get a handle to the desktop window
        const HWND hDesktop = GetDesktopWindow();
        // Get the size of screen to the variable desktop
        GetWindowRect(hDesktop, &desktop);
        // The top left corner will have coordinates (0,0) and the bottom right corner will have coordinates (horizontal, vertical)
        // int horizontal = desktop.right;
        // int vertical = desktop.bottom;

        HWND handle;
        NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getCustomAttribute("WINDOW", &handle);
        MoveWindow(handle, x, y, NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getWidth(), NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getHeight(), true);
    }

    void Core::getDesktopSize(int& width, int& height)
    {
        RECT desktop;
        // Get a handle to the desktop window
        const HWND hDesktop = GetDesktopWindow();
        // Get the size of screen to the variable desktop
        GetWindowRect(hDesktop, &desktop);
        // The top left corner will have coordinates (0,0) and the bottom right corner will have coordinates (horizontal, vertical)
        width = desktop.right;
        height = desktop.bottom;
    }

    void Core::moveWindowToTaskbar(void)
    {
        // Check if AppStateManager is valid before accessing during potential shutdown
        /*if (nullptr != AppStateManager::getSingletonPtr() && AppStateManager::getSingletonPtr()->getAppStatesCount() > 0)
        {
            boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);
        }*/

        HWND handle;
        NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getCustomAttribute("WINDOW", &handle);

        // BEFORE minimize: show OS cursor, hide MyGUI cursor
        Win32_SetCursorVisible(true);
        setMyGuiPointerVisible(false);
        ClipCursor(nullptr);

        ShowWindow(handle, SW_FORCEMINIMIZE);
    }

    size_t Core::getWindowHandle(void) const
    {
        size_t hWnd;
        NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getCustomAttribute("WINDOW", &hWnd);
        return hWnd;
    }

    void Core::moveWindowToFront(void)
    {
        // Check if AppStateManager is valid before accessing during potential shutdown
        /*if (nullptr != AppStateManager::getSingletonPtr() && AppStateManager::getSingletonPtr()->getAppStatesCount() > 0)
        {
            boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);
        }*/

        HWND handle;
        NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getCustomAttribute("WINDOW", &handle);
        SetWindowPos(handle, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOMOVE);

        // Enforce "active" cursor state (if you expect focus now)
        Win32_ResetCursorToArrow();
        Win32_SetCursorVisible(false);
        setMyGuiPointerVisible(true);
    }

    void Core::windowResized(Ogre::Window* renderWindow)
    {
        if (renderWindow != this->renderWindow)
        {
            return;
        }

        unsigned int width, height;
        int left, top;
        renderWindow->getMetrics(width, height, left, top);

        // Attention: alt tab and minimizing report a degenerate size - 0 x 0 while minimized, and a
        // transient intermediate size while restoring. Everything below this point reacts to that
        // size: the OIS mouse clamping region, and above all EventDataWindowChanged, which makes
        // every MyGUI component re-apply its relative coordinates. Against a size of zero those
        // coordinates collapse into the middle of the screen, and because the recomputed values
        // overwrite the old ones the layout stays broken even after the real size comes back - and
        // gets written into the scene on the next save.
        if (0 == width || 0 == height)
        {
            return;
        }

        const OIS::MouseState& ms = InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();
        ms.width = width;
        ms.height = height;

        Win32_ResetCursorToArrow();
        Win32_SetCursorVisible(false);
        setMyGuiPointerVisible(true);

        // Notify all listeners (MyGUI components, workspace components) that the window geometry has changed,
        // so that they can re-apply their relative coordinates and aspect ratios.
        // Without this event, a runtime resolution change via Core::setVideoMode would leave the whole UI at the old layout.
        // Attention: Only queueEvent may be used here. windowResized can be called from the OS message pump while the
        // render thread is busy, so an enqueueAndWait would deadlock (this is what the former disabled code ran into).
        if (nullptr != AppStateManager::getSingletonPtr() && AppStateManager::getSingletonPtr()->getAppStatesCount() > 0)
        {
            if (nullptr != AppStateManager::getSingletonPtr()->getEventManager())
            {
                boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);
            }
        }
    }

    void Core::windowMoved(Ogre::Window* renderWindow)
    {
        if (renderWindow == this->renderWindow)
        {
#if OGRE_PLATFORM == OGRE_PLATFORM_LINUX
            this->renderWindow->requestResolution(renderWindow->getWidth(), renderWindow->getHeight());
#endif
            this->renderWindow->windowMovedOrResized();

            // Check if AppStateManager is valid before accessing during potential shutdown
            /*if (nullptr != AppStateManager::getSingletonPtr() && AppStateManager::getSingletonPtr()->getAppStatesCount() > 0)
            {
                boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);
            }*/

            Win32_ResetCursorToArrow();
            Win32_SetCursorVisible(false);
            setMyGuiPointerVisible(true);
            // this->root->getRenderSystem()->validateDevice(true);
        }
    }

    bool Core::windowClosing(Ogre::Window* renderWindow)
    {
        if (renderWindow == this->renderWindow)
        {
            // Check if AppStateManager is valid before accessing during potential shutdown
            /*if (nullptr != AppStateManager::getSingletonPtr() && AppStateManager::getSingletonPtr()->getAppStatesCount() > 0)
            {
                boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
                NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);
            }*/
        }
        // this->root->getRenderSystem()->validateDevice(true);
        return false;
    }

    void Core::windowClosed(Ogre::Window* renderWindow)
    {
        if (renderWindow == this->renderWindow)
        {
            // Attention: Is this necessary?
#if 0
		// this->root->getRenderSystem()->validateDevice(true);

			// Only close for window that created OIS (the main window in these demos)
			if (this->inputManager)
			{
				this->inputManager->destroyInputObject(this->mouse);
				this->inputManager->destroyInputObject(this->keyboard);

				OIS::InputManager::destroyInputSystem(this->inputManager);
				this->inputManager = nullptr;
			}
#endif
        }
    }

    void Core::setMyGuiPointerVisible(bool visible)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [visible]()
        {
            if (MyGUI::PointerManager::getInstancePtr())
            {
                MyGUI::PointerManager::getInstance().setVisible(visible);
            }
        };
        GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "Core::setMyGuiPointerVisible");
    }

    void Core::setMouseInUse(bool mouseInUse)
    {
        // On a Steam Deck the pointer is never shown. The touch screen emulates the mouse, it clicks without a pointer.
        if (true == this->steamDeck)
        {
            mouseInUse = false;
        }

        // Called with each mouse move and each gamepad input, so only a change does something.
        if (mouseInUse == this->mouseInUse.exchange(mouseInUse))
        {
            return;
        }

        this->applyMyGuiPointerSuppressed();
    }

    bool Core::isMouseInUse(void) const
    {
        return this->mouseInUse;
    }

    bool Core::isSteamDeck(void) const
    {
        return this->steamDeck;
    }

    void Core::applyMyGuiPointerSuppressed(void)
    {
        // Executed directly, if this is the render thread already (input), else enqueued.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (MyGUI::PointerManager::getInstancePtr())
            {
                MyGUI::PointerManager::getInstance().setSuppressed(false == this->mouseInUse);
            }
        };
        GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "Core::applyMyGuiPointerSuppressed");
    }

    void Core::windowFocusChange(Ogre::Window* renderWindow)
    {
        if (renderWindow != this->renderWindow)
        {
            return;
        }

        const bool focused = renderWindow->isFocused();
        this->renderWindow->setFocused(focused);

        if (!focused)
        {
            // App not active -> show OS cursor, hide MyGUI cursor
            Win32_SetCursorVisible(true);
            setMyGuiPointerVisible(false);

            // Optional but recommended if you do mouse confinement:
            ClipCursor(nullptr);
        }
        else
        {
            // App active -> hide OS cursor, show MyGUI cursor
            Win32_ResetCursorToArrow();
            Win32_SetCursorVisible(false);
            setMyGuiPointerVisible(true);

            // Safety net: while the window was away, windowResized may have been called with a
            // degenerate size and skipped above. Rebuild the layout once against the size that is
            // valid now. queueEvent only, see the note in windowResized - this runs on the OS
            // message pump.
            if (nullptr != AppStateManager::getSingletonPtr() && AppStateManager::getSingletonPtr()->getAppStatesCount() > 0)
            {
                if (nullptr != AppStateManager::getSingletonPtr()->getEventManager())
                {
                    boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
                    AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);
                }
            }

            // If you use confinement, restore it here.
            // ClipCursor(&rect);
        }

        // Your existing event
        /*if (AppStateManager::getSingletonPtr() && AppStateManager::getSingletonPtr()->getAppStatesCount() > 0 && NOWA::AppStateManager::getSingletonPtr()->getEventManager())
        {
            boost::shared_ptr<EventDataWindowChanged> eventDataWindowChanged(new EventDataWindowChanged());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataWindowChanged);
        }*/
    }

    bool Core::checkStorage(const DWORDLONG diskSpaceNeeded, DWORDLONG& thisDiscSpace)
    {
        ULARGE_INTEGER uliFreeBytesAvailableToCaller;
        ULARGE_INTEGER uliTotalNumberOfBytes;
        ULARGE_INTEGER uliTotalNumberOfFreeBytes;

        ::GetDiskFreeSpaceEx(nullptr, &uliFreeBytesAvailableToCaller, &uliTotalNumberOfBytes, &uliTotalNumberOfFreeBytes);

        thisDiscSpace = static_cast<__int64>(uliFreeBytesAvailableToCaller.QuadPart / (1024 * 1024));
        if (thisDiscSpace < diskSpaceNeeded)
        {
            // if you get here you do ott have enough disk space!
            // throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[Core] Not enough physical space.\n", "NOWA");
            return false;
        }
        return true;
    }

    //
    // CheckMemory							- Chapter 5, page 139
    //
    bool Core::checkMemory(const DWORDLONG physicalRAMNeeded, const DWORDLONG virtualRAMNeeded, DWORDLONG& thisRAMPhysical, DWORDLONG& thisRAMVirtual)
    {
        bool success = true;

        MEMORYSTATUSEX status;
        GlobalMemoryStatusEx(&status);

        MEMORYSTATUSEX statex;
        // call the function with the correct size
        statex.dwLength = sizeof(statex);

        GlobalMemoryStatusEx(&statex);

        //_tprintf(TEXT("There is  %*ld percent of memory in use.\n"),
        //	WIDTH, statex.dwMemoryLoad);
        //_tprintf(TEXT("There are %*I64d total KB of physical memory.\n"),
        //	WIDTH, statex.ullTotalPhys / DIV);
        //_tprintf(TEXT("There are %*I64d free  KB of physical memory.\n"),
        //	WIDTH, statex.ullAvailPhys / DIV);
        //_tprintf(TEXT("There are %*I64d total KB of paging file.\n"),
        //	WIDTH, statex.ullTotalPageFile / DIV);
        //_tprintf(TEXT("There are %*I64d free  KB of paging file.\n"),
        //	WIDTH, statex.ullAvailPageFile / DIV);
        //_tprintf(TEXT("There are %*I64d total KB of virtual memory.\n"),
        //	WIDTH, statex.ullTotalVirtual / DIV);
        //_tprintf(TEXT("There are %*I64d free  KB of virtual memory.\n"),
        //	WIDTH, statex.ullAvailVirtual / DIV);

        //// Show the amount of extended memory available.

        //_tprintf(TEXT("There are %*I64d free  KB of extended memory.\n"),
        //	WIDTH, statex.ullAvailExtendedVirtual / DIV);

        thisRAMPhysical = statex.ullAvailPhys / (1024 * 1024);
        if (thisRAMPhysical < physicalRAMNeeded)
        {
            // you do not have enough physical memory. Tell the player to go get a real
            // computer and give this one to his mother.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: CheckMemory Failure: Not enough physical memory.");
            success = false;
        }

        thisRAMVirtual = statex.ullAvailVirtual / (1024 * 1024);
        // Check for enough free memory.
        if (thisRAMVirtual < virtualRAMNeeded)
        {
            // you don’t have enough virtual memory available.
            // Tell the player to shut down the copy of Visual Studio running in the
            // background, or whatever seems to be sucking the memory dry.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: CheckMemory Failure: Not enough virtual memory.");
            success = false;
        }

        char* buff = new char[(unsigned int)virtualRAMNeeded];
        if (buff)
        {
            delete[] buff;
        }
        else
        {
            // even though there is enough memory, it isn’t available in one
            // block, which can be critical for games that manage their own memory
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core]: CheckMemory Failure: Not enough contiguous available memory.");
            success = false;
        }
        return success;
    }

    DWORD Core::readCPUSpeed()
    {
        DWORD BufSize = sizeof(DWORD);
        DWORD dwMHz = 0;
        DWORD type = REG_DWORD;
        HKEY hKey;

        // open the key where the proc speed is hidden:
        long lError = RegOpenKeyEx(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &hKey);

        if (lError == ERROR_SUCCESS)
        {
            // query the key:
            RegQueryValueEx(hKey, "~MHz", NULL, &type, (LPBYTE)&dwMHz, &BufSize);
        }
        return dwMHz;
    }
#ifdef WIN32
    int Core::getCurrentThreadCount()
    {
        // First determine the id of the current process
        DWORD const id = GetCurrentProcessId();

        // Then get a process list snapshot.
        HANDLE const snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPALL, 0);

        // Initialize the process entry structure.
        PROCESSENTRY32 entry = {0};
        entry.dwSize = sizeof(entry);

        // Get the first process info.
        BOOL ret = true;
        ret = Process32First(snapshot, &entry);
        while (ret && entry.th32ProcessID != id)
        {
            ret = Process32Next(snapshot, &entry);
        }
        CloseHandle(snapshot);
        return ret ? entry.cntThreads : -1;
    }
#endif

    bool Core::isOnlyInstance(LPCTSTR title)
    {
        // Find the window.  If active, set and return false
        // Only one game instance may have this mutex at a time...

        HANDLE handle = CreateMutex(NULL, TRUE, title);

        // Does anyone else think 'ERROR_SUCCESS' is a bit of an oxymoron?
        if (GetLastError() != ERROR_SUCCESS)
        {
            HWND hWnd = FindWindow(title, NULL);
            if (hWnd)
            {
                // An instance of your game is already running.
                ShowWindow(hWnd, SW_SHOWNORMAL);
                SetFocus(hWnd);
                SetForegroundWindow(hWnd);
                SetActiveWindow(hWnd);
                return false;
            }
        }
        return true;
    }

    // To ensure correct resolution of symbols, add Psapi.lib to TARGETLIBS
    // and compile with -DPSAPI_VERSION=1

    void PrintProcessNameAndID(DWORD processID)
    {
        TCHAR szProcessName[MAX_PATH] = TEXT("<unknown>");

        // Get a handle to the process.

        HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, processID);

        // Get the process name.

        if (NULL != hProcess)
        {
            HMODULE hMod;
            DWORD cbNeeded;

            if (EnumProcessModules(hProcess, &hMod, sizeof(hMod), &cbNeeded))
            {
                GetModuleBaseName(hProcess, hMod, szProcessName, sizeof(szProcessName) / sizeof(TCHAR));
            }
        }

        // Print the process name and identifier.

        // _tprintf( TEXT("%s  (PID: %u)\n"), szProcessName, processID );

        // Release the handle to the process.

        CloseHandle(hProcess);
    }

    bool Core::isProcessRunning(const TCHAR* const executableName)
    {
#if 0
		PROCESSENTRY32 entry;
		entry.dwSize = sizeof(PROCESSENTRY32);

		const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);

		if (!Process32First(snapshot, &entry))
		{
			CloseHandle(snapshot);
			return false;
		}

		do
		{
			if (!_tcsicmp(entry.szExeFile, executableName))
			{
				CloseHandle(snapshot);
				return true;
			}
		} while (Process32Next(snapshot, &entry));

		CloseHandle(snapshot);
		return false;
#endif
        DWORD aProcesses[1024], cbNeeded, cProcesses;
        unsigned int i;

        if (!EnumProcesses(aProcesses, sizeof(aProcesses), &cbNeeded))
        {
            return 1;
        }

        // Calculate how many process identifiers were returned.

        cProcesses = cbNeeded / sizeof(DWORD);

        // Print the name and process identifier for each process.

        for (i = 0; i < cProcesses; i++)
        {
            if (aProcesses[i] != 0)
            {
                PrintProcessNameAndID(aProcesses[i]);
            }
        }

        return false;
    }

    Ogre::String Core::getSaveGameDirectory(const Ogre::String& projectName)
    {
        // Example: <UserData>/NOWA/<ProjectName>/
        std::string base = NOWA::Platform::getUserDataDir();
        std::string dir = base + "/NOWA/" + projectName;

        NOWA::Platform::ensureDirExists(dir);

        // Ensure trailing slash your code expects:
        if (!dir.empty() && dir.back() != '/' && dir.back() != '\\')
        {
            dir += "/";
        }

        return Ogre::String(dir);
    }

    Ogre::String Core::getSaveFilePathName(const Ogre::String& saveName, const Ogre::String& fileEnding)
    {
        Ogre::String saveFilePathName;

        // Ogre::String applicationFilePathName = this->getApplicationFilePathName();
        // Ogre::String applicationName = this->getFileNameFromPath(applicationFilePathName);

        // Attention: One folder per PROJECT, not per scene. With the scene name in the path every scene had its own folder: a save game made in
        // Level5 went to <UserData>/NOWA/PrehistoricLax/Level5/, but the menu and the start scene of the game looked into their own scene folder
        // and never found it (players list, save index, save games, screenshots).
        Ogre::String applicationName = this->projectName;

        size_t dotPos = applicationName.find(".");
        if (Ogre::String::npos != dotPos)
        {
            applicationName = applicationName.substr(0, dotPos);
        }

        Ogre::String saveUserFolder = this->getSaveGameDirectory(applicationName);
        if (false == saveUserFolder.empty())
        {
            this->createFolders(saveUserFolder);

            bool hasEnding = saveName.size() >= fileEnding.size() && 0 == saveName.compare(saveName.size() - fileEnding.size(), fileEnding.size(), fileEnding);
            saveFilePathName = saveUserFolder + saveName;
            if (false == hasEnding)
            {
                saveFilePathName += fileEnding;
            }
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Could not get user data folder: " + Ogre::String(saveUserFolder));
            throw Ogre::Exception(Ogre::Exception::ERR_FILE_NOT_FOUND, "[Core] Could not get user data folder: " + Ogre::String(saveUserFolder), "NOWA");
        }
        return saveFilePathName;
    }

    std::pair<bool, Ogre::String> Core::removePartsFromString(const Ogre::String& source, const Ogre::String& parts)
    {
        bool success = false;
        size_t n = parts.length();
        Ogre::String target = source;
        for (size_t i = target.find(parts); i != Ogre::String::npos; i = target.find(parts))
        {
            target.erase(i, n);
        }
        success = target.length() < source.length();

        return std::make_pair(success, target);
    }

    void Core::copyTextToClipboard(const Ogre::String& text)
    {
        HWND hWnd;
        this->renderWindow->getCustomAttribute("WINDOW", &hWnd);
        OpenClipboard(hWnd);
        EmptyClipboard();
        HGLOBAL globalAlloc = GlobalAlloc(GMEM_MOVEABLE, text.size() + 1);
        if (!globalAlloc)
        {
            CloseClipboard();
            return;
        }
        memcpy(GlobalLock(globalAlloc), text.c_str(), text.size() + 1);
        GlobalUnlock(globalAlloc);
        SetClipboardData(CF_TEXT, globalAlloc);
        CloseClipboard();
        GlobalFree(globalAlloc);
    }

    Ogre::String Core::getApplicationFilePathName(void)
    {
        Ogre::String result;

#ifdef _WIN32
        HINSTANCE handleInstance = GetModuleHandle(0);

        char temp[255 + 1] = "";
        memset(temp, 0, sizeof(temp));
        ::GetModuleFileNameA(handleInstance, &temp[0], sizeof(temp) - 1);
        result = &temp[0];
        std::replace(result.begin(), result.end(), '\\', '/');
        return result;
#else
        // Linux: /proc/self/exe
        char buf[4096] = {0};
        ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (len > 0)
        {
            buf[len] = '\0';
            result = buf;
            std::replace(result.begin(), result.end(), '\\', '/');
        }
        return result;
#endif
    }

    bool Core::isAbsolutePath(const Ogre::String& path)
    {
        if (path.empty())
        {
            return false;
        }

        // Windows: "C:\..." or "C:/..."
        if (path.size() > 2)
        {
            const char c0 = path[0];
            if (((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z')) && path[1] == ':' && (path[2] == '\\' || path[2] == '/'))
            {
                return true;
            }
        }

        // UNC: "\\server\share" or "//server/share"
        if (path.size() > 1)
        {
            if ((path[0] == '\\' && path[1] == '\\') || (path[0] == '/' && path[1] == '/'))
            {
                return true;
            }
        }

        // Linux/mac: "/home/..."
        if (path[0] == '/')
        {
            return true;
        }

        return false;
    }

    Ogre::String Core::normalizeSlashesForward(const Ogre::String& p)
    {
        Ogre::String out = p;
        std::replace(out.begin(), out.end(), '\\', '/');
        return out;
    }

    Ogre::String Core::joinPath(const Ogre::String& a, const Ogre::String& b)
    {
        if (a.empty())
        {
            return b;
        }
        if (b.empty())
        {
            return a;
        }

        Ogre::String aa = a;
        Ogre::String bb = b;

        aa = Core::normalizeSlashesForward(aa);
        bb = Core::normalizeSlashesForward(bb);

        // Remove trailing slash from a
        if (!aa.empty() && aa.back() == '/')
        {
            aa.pop_back();
        }

        // Remove leading slash from b
        while (!bb.empty() && bb.front() == '/')
        {
            bb.erase(bb.begin());
        }

        return aa + "/" + bb;
    }

    Ogre::String Core::getModuleDirectoryFromAddress(const void* address)
    {
        Ogre::String result;

#ifdef _WIN32
        HMODULE hModule = nullptr;

        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCSTR>(address), &hModule))
        {
            return Ogre::String();
        }

        char path[MAX_PATH] = {0};
        if (0 == GetModuleFileNameA(hModule, path, MAX_PATH))
        {
            return Ogre::String();
        }

        result = path;
        result = this->normalizeSlashesForward(result);

        // strip filename -> folder
        size_t pos = result.find_last_of('/');
        if (pos != Ogre::String::npos)
        {
            result = result.substr(0, pos);
        }

        return result;

#else
        Dl_info info;
        if (0 == dladdr(address, &info))
        {
            // Fallback: assume plugins live next to exe in "plugins"
            Ogre::String exe = this->getApplicationFilePathName();
            if (exe.empty())
            {
                return Ogre::String();
            }

            exe = Core::normalizeSlashesForward(exe);
            Ogre::String binDir = this->getDirectoryNameFromFilePathName(exe);
            return Core::joinPath(binDir, "plugins");
        }

        if (nullptr == info.dli_fname)
        {
            return Ogre::String();
        }

        result = info.dli_fname;
        result = Core::normalizeSlashesForward(result);

        size_t pos = result.find_last_of('/');
        if (pos != Ogre::String::npos)
        {
            result = result.substr(0, pos);
        }

        return result;
#endif
    }

    Ogre::String Core::resolveToolPathFromModule(const void* address, const Ogre::String& relativeToolPath)
    {
        if (relativeToolPath.empty())
        {
            return Ogre::String();
        }

        // absolute stays absolute
        if (true == this->isAbsolutePath(relativeToolPath))
        {
            Ogre::String abs = Core::normalizeSlashesForward(relativeToolPath);
            return abs;
        }

        Ogre::String base = this->getModuleDirectoryFromAddress(address);
        if (base.empty())
        {
            // last resort: treat as working-dir relative
            return this->getAbsolutePath(relativeToolPath); // you already have this function
        }

        Ogre::String abs = Core::joinPath(base, relativeToolPath);
        abs = Core::normalizeSlashesForward(abs);
        return abs;
    }

    static bool containsRedirect2to1(const Ogre::String& s)
    {
        // very simple check
        return (s.find("2>&1") != Ogre::String::npos);
    }

    bool Core::execAndCaptureStdout(const Ogre::String& commandLine, Ogre::String& outStdout, int& exitCode, bool captureStderr)
    {
        outStdout.clear();
        exitCode = -1;

        if (commandLine.empty())
        {
            return false;
        }

        // Capture stderr too (most python errors go there)
        Ogre::String cmd = commandLine;
        if (true == captureStderr && false == containsRedirect2to1(cmd))
        {
            cmd += " 2>&1";
        }

#ifdef _WIN32
        FILE* pipe = _popen(cmd.c_str(), "r");
#else
        FILE* pipe = popen(cmd.c_str(), "r");
#endif

        if (!pipe)
        {
            return false;
        }

        char buffer[4096];
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr)
        {
            outStdout += buffer;
        }

#ifdef _WIN32
        int rc = _pclose(pipe);
#else
        int rc = pclose(pipe);
#endif

        exitCode = rc;
        return true;
    }

    Ogre::String Core::getResourcesFilePathName(void)
    {
        Ogre::String applicationFilePathName = this->getApplicationFilePathName();
        if (true == applicationFilePathName.empty())
        {
            return "";
        }

        // Replaces backslashes with forward slashes
        std::replace(applicationFilePathName.begin(), applicationFilePathName.end(), '\\', '/');

        // Removes the last two folder levels
        for (int i = 0; i < 2; i++)
        {
            size_t lastSlash = applicationFilePathName.find_last_of('/');
            if (lastSlash != Ogre::String::npos)
            {
                applicationFilePathName = applicationFilePathName.substr(0, lastSlash);
            }
        }

        Ogre::String resourcesFolder = applicationFilePathName + "/resources";

        return resourcesFolder;
    }

    Ogre::String Core::getDirectoryNameFromFilePathName(const Ogre::String& filePathName)
    {
        size_t pos = filePathName.find_last_of("\\/");
        return (std::string::npos == pos) ? "" : filePathName.substr(0, pos);
    }

    Ogre::String Core::getRootFolderName(void)
    {
        Ogre::String applicationFilePathName = this->replaceSlashes(this->getApplicationFilePathName(), false);
        Ogre::String applicationFolder = this->getDirectoryNameFromFilePathName(applicationFilePathName);
        Ogre::String rootFolder;

        size_t found = applicationFolder.find("/bin/");
        if (found != Ogre::String::npos)
        {
            rootFolder = applicationFolder.substr(0, found);
        }
        else
        {
            return Ogre::String();
        }

        return rootFolder;
    }

    Ogre::String Core::replaceSlashes(const Ogre::String& filePath, bool useBackwardSlashes)
    {
        char separator = useBackwardSlashes ? L'\\' : L'/';
        Ogre::String resultPath = filePath;
        unsigned int i = 0;
        while (i < resultPath.size())
        {
            if (resultPath[i] == L'\\' || resultPath[i] == L'/')
            {
                resultPath[i] = separator;
            }
            i++;
        }
        return resultPath;
    }

    std::vector<Ogre::String> Core::getSceneFileNames(const Ogre::String& resourceGroupName, const Ogre::String& projectName)
    {
        std::vector<Ogre::String> sceneNames;

        Ogre::String projectPath = Core::getSingletonPtr()->getSectionPath(resourceGroupName)[0];
        Ogre::String searchPath = projectPath + "/" + projectName;

        findSceneFilesRecursive(searchPath, sceneNames);

        return sceneNames;
    }

    std::vector<Ogre::String> Core::getFilePathNamesInProject(const Ogre::String& projectName, const Ogre::String& pattern)
    {
        std::vector<Ogre::String> fileNames;

        Ogre::String projectPath = Core::getSingletonPtr()->getSectionPath("Project")[0];
        Ogre::String searchPath = projectPath + "/" + projectName;

        findFilesRecursive(searchPath, pattern, fileNames);

        return fileNames;
    }

    static std::vector<Ogre::String> listFilesByExt(const Ogre::String& absDir, const char* extWithDot)
    {
        namespace fs = std::filesystem;
        std::error_code ec;
        std::vector<Ogre::String> out;

        fs::path dir = fs::u8path(absDir);
        if (!fs::exists(dir, ec))
        {
            return out;
        }

        for (fs::directory_iterator it(dir, ec), end; it != end && !ec; it.increment(ec))
        {
            if (!it->is_regular_file(ec))
            {
                continue;
            }
            if (it->path().extension() == extWithDot)
            {
                out.push_back(fsPathToOgreString(it->path().filename()));
            }
        }
        return out;
    }

    std::vector<Ogre::String> Core::getSceneSnapshotsInProject(const Ogre::String& projectName)
    {
        std::vector<Ogre::String> fileNames;

        Ogre::String saveGameProjectPath = this->getSaveGameDirectory(projectName);
        Ogre::String searchPath = saveGameProjectPath + "*.scene";

        WIN32_FIND_DATA fd;
        HANDLE hFind = ::FindFirstFile(searchPath.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                // read all (real) files in current folder
                // , delete '!' read other 2 default folder . and ..
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    fileNames.push_back(fd.cFileName);
                }
            } while (::FindNextFile(hFind, &fd));
            ::FindClose(hFind);
        }

        return fileNames;
    }

    std::vector<Ogre::String> Core::getSaveNamesInProject(const Ogre::String& projectName)
    {
        std::vector<Ogre::String> fileNames;

        Ogre::String saveGameProjectPath = this->getSaveGameDirectory(projectName);
        Ogre::String searchPath = saveGameProjectPath + "*.sav";

        WIN32_FIND_DATA fd;
        HANDLE hFind = ::FindFirstFile(searchPath.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                // read all (real) files in current folder
                // , delete '!' read other 2 default folder . and ..
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    fileNames.push_back(fd.cFileName);
                }
            } while (::FindNextFile(hFind, &fd));
            ::FindClose(hFind);
        }

        return fileNames;
    }

    std::vector<Ogre::String> Core::getFilePathNames(const Ogre::String& resourceGroupName, const Ogre::String& folder, const Ogre::String& pattern, bool recursive)
    {
        std::vector<Ogre::String> fileNames;

        Ogre::String rootPath;
        if (false == Core::getSingletonPtr()->getSectionPath(resourceGroupName).empty())
        {
            rootPath = Core::getSingletonPtr()->getSectionPath(resourceGroupName)[0];
        }
        Ogre::String searchPath;

        if (true == folder.empty())
        {
            searchPath = rootPath + "/" + pattern;
        }
        else if (false == rootPath.empty())
        {
            searchPath = rootPath + "/" + folder + "/" + pattern;
        }
        else
        {
            searchPath = folder + "/" + pattern;
        }

        WIN32_FIND_DATA fd;
        HANDLE hFind = ::FindFirstFile(searchPath.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                // read all (real) files in current folder
                // , delete '!' read other 2 default folder . and ..
                if (false == folder.empty() && false == recursive)
                {
                    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    {
                        if (false == rootPath.empty())
                        {
                            fileNames.push_back(rootPath + "/" + folder + "/" + fd.cFileName);
                        }
                        else
                        {
                            fileNames.push_back(folder + "/" + fd.cFileName);
                        }
                    }
                }
                else
                {
                    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    {
                        if (Ogre::String(fd.cFileName) == "." || Ogre::String(fd.cFileName) == "..")
                        {
                            continue;
                        }
                        if (false == rootPath.empty())
                        {
                            fileNames.push_back(rootPath + "/" + fd.cFileName);
                        }
                        else
                        {
                            fileNames.push_back(folder + "/" + fd.cFileName);
                        }
                    }
                }
            } while (::FindNextFile(hFind, &fd));
            ::FindClose(hFind);
        }

        return fileNames;
    }

    Ogre::String Core::extractResourceGroupFromPath(const Ogre::String& path)
    {
        // Path: "../../media/models/Plants"
        // Extract: "Plants"

        size_t lastSlash = path.find_last_of("/\\");
        if (lastSlash != Ogre::String::npos)
        {
            Ogre::String groupName = path.substr(lastSlash + 1);

            // Verify group exists
            if (Ogre::ResourceGroupManager::getSingleton().resourceGroupExists(groupName))
            {
                return groupName;
            }
        }

        // Fallback to AUTODETECT if extraction fails
        return Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME;
    }

    void Core::openFolder(const Ogre::String& filePathName)
    {
        Ogre::String abs = NOWA::Core::getSingletonPtr()->getAbsolutePath(filePathName);
        NOWA::Platform::openFolderInFileManager(abs.c_str());
    }

    void Core::displayError(LPCTSTR errorDesc, DWORD errorCode)
    {
        TCHAR errorMessage[1024] = TEXT("");

        DWORD flags = FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS | FORMAT_MESSAGE_MAX_WIDTH_MASK;

        FormatMessage(flags, NULL, errorCode, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), errorMessage, sizeof(errorMessage) / sizeof(TCHAR), NULL);

        Ogre::String strError;
        strError += "Error : " + Ogre::String(errorDesc) + "\n";
        strError += "Code    = " + Ogre::StringConverter::toString(errorCode) + "\n";
        strError += "Message = " + Ogre::String(errorMessage) + "\n";

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, strError);
    }

    bool Core::createFolder(const Ogre::String& path)
    {
        if (CreateDirectory(path.c_str(), nullptr) || ERROR_ALREADY_EXISTS == GetLastError())
        {
            return true;
        }
        else
        {
            return false;
        }
    }

    void Core::createFolders(const Ogre::String& path)
    {
        Ogre::String internalPath = path;
        std::replace(internalPath.begin(), internalPath.end(), '\\', '/');

        // create all the directories, that are missing for the given path
        size_t pos = 0;
        while (pos < internalPath.size())
        {
            pos = internalPath.find(R"(/)", pos);
            if (Ogre::String::npos == pos)
            {
                break;
            }
            Ogre::String subPath = internalPath.substr(0, pos);
            this->createFolder(subPath);
            pos++;
        }
    }

    Ogre::String Core::getFileNameFromPath(const Ogre::String& filePath)
    {
        size_t i = filePath.find_last_of("/\\");
        if (i != Ogre::String::npos)
        {
            return filePath.substr(i + 1, filePath.length() - i);
        }
        else
        {
            i = filePath.rfind('/', filePath.length());
            if (i != Ogre::String::npos)
            {
                return filePath.substr(i + 1, filePath.length() - i);
            }
        }

        return filePath;
    }

    Ogre::String Core::getProjectNameFromPath(const Ogre::String& filePath)
    {
        // Project is always: "projects/projectName/sceneName.scene"
        Ogre::String tempProjectName = filePath;

        // Find the last slash (before Scene1.scene)
        size_t lastSlash = tempProjectName.find_last_of("/\\");
        if (lastSlash == Ogre::String::npos)
        {
            return ""; // Invalid path, return empty
        }

        // Remove the last segment (scene file name)
        tempProjectName = tempProjectName.substr(0, lastSlash);

        // Find the second-to-last slash (before Scene1 folder)
        size_t secondLastSlash = tempProjectName.find_last_of("/\\");
        if (secondLastSlash == Ogre::String::npos)
        {
            return ""; // Not enough path depth, return empty
        }

        // Find the third-to-last slash (before ProjectName folder)
        size_t thirdLastSlash = tempProjectName.find_last_of("/\\", secondLastSlash - 1);
        if (thirdLastSlash == Ogre::String::npos)
        {
            return tempProjectName.substr(0, secondLastSlash); // If no third slash, return root folder
        }

        // Extract the project name (between second and third slash)
        return tempProjectName.substr(thirdLastSlash + 1, secondLastSlash - thirdLastSlash - 1);
    }

    Ogre::String Core::getSceneNameFromPath(const Ogre::String& filePath)
    {
        // Start with the provided file path
        Ogre::String tempPath = filePath;

        // Step 1: Remove the file name (e.g., "scene1.scene")
        size_t lastSlash = tempPath.find_last_of("/\\");
        if (lastSlash == Ogre::String::npos)
        {
            return ""; // Invalid path, return empty
        }
        tempPath = tempPath.substr(0, lastSlash); // Remove the file name

        // Step 2: Extract the last folder name (e.g., "scene1")
        size_t secondLastSlash = tempPath.find_last_of("/\\");
        if (secondLastSlash == Ogre::String::npos)
        {
            return ""; // Not enough path depth, return empty
        }

        return tempPath.substr(secondLastSlash + 1);
    }

    Ogre::String Core::getProjectFilePathNameFromPath(const Ogre::String& filePath)
    {
        // Start with the provided file path
        Ogre::String tempPath = filePath;

        // Step 1: Remove the file name (e.g., "scene1.scene")
        size_t lastSlash = tempPath.find_last_of("/\\");
        if (lastSlash == Ogre::String::npos)
        {
            return ""; // Invalid path, return empty
        }
        tempPath = tempPath.substr(0, lastSlash); // Remove last segment

        // Step 2: Remove the scene folder (e.g., "scene1")
        size_t secondLastSlash = tempPath.find_last_of("/\\");
        if (secondLastSlash == Ogre::String::npos)
        {
            return ""; // Not enough path depth, return empty
        }
        tempPath = tempPath.substr(0, secondLastSlash); // Remove second-to-last segment

        return tempPath; // Remaining path is the project folder path
    }

    Ogre::String Core::getSceneFilePathNameFromPath(const Ogre::String& filePath)
    {
        // Start with the provided file path
        Ogre::String tempPath = filePath;

        // Step 1: Remove the file name (e.g., "scene1.scene")
        size_t lastSlash = tempPath.find_last_of("/\\");
        if (lastSlash == Ogre::String::npos)
        {
            return ""; // Invalid path, return empty
        }
        tempPath = tempPath.substr(0, lastSlash); // Remove the file name

        return tempPath; // Remaining path is the scene folder path
    }

    std::vector<Ogre::String> Core::getSceneFoldersInProject(const Ogre::String& projectFilePathName)
    {
        std::vector<Ogre::String> sceneFolders;

        Ogre::String projectName;
        size_t lastSlash = projectFilePathName.find_last_of("/\\");
        if (lastSlash == Ogre::String::npos)
        {
            return sceneFolders; // Invalid path, return empty
        }
        projectName = projectFilePathName.substr(lastSlash + 1);

        // Get the base project path
        Ogre::String projectPath = Core::getSingletonPtr()->getSectionPath("Projects")[0];
        Ogre::String searchPath = projectPath + "/" + projectName + "/*.*";

        WIN32_FIND_DATA fd;
        HANDLE hFind = ::FindFirstFile(searchPath.c_str(), &fd);

        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                // Check if it's a directory and not "." or ".."
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && Ogre::String(fd.cFileName) != "." && Ogre::String(fd.cFileName) != "..")
                {
                    // Check if the directory contains a scene file
                    Ogre::String sceneFilePath = projectPath + "/" + projectName + "/" + fd.cFileName;
                    WIN32_FIND_DATA sceneFd;
                    HANDLE hScene = ::FindFirstFile(sceneFilePath.c_str(), &sceneFd);

                    if (hScene != INVALID_HANDLE_VALUE)
                    {
                        // Valid scene folder
                        sceneFolders.push_back(fd.cFileName);
                        ::FindClose(hScene);
                    }
                }
            } while (::FindNextFile(hFind, &fd));

            ::FindClose(hFind);
        }

        return sceneFolders;
    }

    std::vector<Ogre::String> Core::getSceneFileNamesInProject(const Ogre::String& projectFilePathName)
    {
        std::vector<Ogre::String> sceneFileNames;

        Ogre::String projectName;
        size_t lastSlash = projectFilePathName.find_last_of("/\\");
        if (lastSlash == Ogre::String::npos)
        {
            return sceneFileNames; // Invalid path, return empty
        }
        projectName = projectFilePathName.substr(lastSlash + 1);

        // Get the base project path
        auto fileNames = Core::getSingletonPtr()->getSectionPath("Project");

        if (true == fileNames.empty())
        {
            fileNames = Core::getSingletonPtr()->getSectionPath("Projects");
        }

        if (true == fileNames.empty())
        {
            return sceneFileNames;
        }

        Ogre::String projectPath = fileNames[0];
        Ogre::String searchPath = projectPath + "/" + projectName + "/*";

        WIN32_FIND_DATA fd;
        HANDLE hFind = ::FindFirstFile(searchPath.c_str(), &fd);

        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                // Check if it's a directory and not "." or ".."
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && Ogre::String(fd.cFileName) != "." && Ogre::String(fd.cFileName) != "..")
                {
                    // Build the full scene file path
                    Ogre::String sceneFilePath = projectPath + "/" + projectName + "/" + fd.cFileName + "/" + fd.cFileName + ".scene";

                    WIN32_FIND_DATA sceneFd;
                    HANDLE hScene = ::FindFirstFile(sceneFilePath.c_str(), &sceneFd);

                    if (hScene != INVALID_HANDLE_VALUE)
                    {
                        // Add the scene file name (e.g., SceneA.scene)
                        sceneFileNames.push_back(fd.cFileName + Ogre::String(".scene"));
                        ::FindClose(hScene);
                    }
                }
            } while (::FindNextFile(hFind, &fd));

            ::FindClose(hFind);
        }

        return sceneFileNames;
    }

    Ogre::String Core::getAbsolutePath(const Ogre::String& relativePath)
    {
        Ogre::String result;

#ifdef _WIN32
        long retval = 0;
        char buffer[1024] = {};
        char** lppPart = {nullptr};

        retval = GetFullPathNameA(relativePath.c_str(), 1024, buffer, lppPart);
        if (0 == retval)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "Could not get absolute path from relative path: " + relativePath);
            return result;
        }
        result = buffer;
        std::replace(result.begin(), result.end(), '\\', '/');
        return result;
#else
        namespace fs = std::filesystem;
        std::error_code ec;

        fs::path p = fs::u8path(relativePath);
        fs::path abs = fs::absolute(p, ec);
        if (ec)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "Could not get absolute path from relative path: " + relativePath);
            return Ogre::String();
        }
        result = abs.u8string();
        std::replace(result.begin(), result.end(), '\\', '/');
        return result;
#endif
    }

    namespace
    {
        // ---------------------------------------------------------------------------------------------------------------------
        // Content encryption for deployed games (Lua scripts, scene files, save games).
        // Format (pure ASCII, so it survives text mode streams and xml/lua readers):
        //   "NOWAENC1" + base64( nonce[12] | ChaCha20( checksum[8] | plain content ) )
        // The checksum is FNV-1a 64 of the plain content and detects a wrong key or a modified file.
        // The key is built into the engine. This is not meant to stop a determined attacker (the key is inside the executable
        // anyway), it just prevents that scripts and scenes can be read or modified with a text editor.
        // ---------------------------------------------------------------------------------------------------------------------

        const char* const encryptedContentMagic = "NOWAENC1";
        const size_t encryptedContentMagicLength = 8;
        const size_t encryptedNonceLength = 12;
        const size_t encryptedChecksumLength = 8;

        inline uint32_t rotateLeft32(uint32_t value, int count)
        {
            return (value << count) | (value >> (32 - count));
        }

        inline void chachaQuarterRound(uint32_t* state, int a, int b, int c, int d)
        {
            state[a] += state[b];
            state[d] = rotateLeft32(state[d] ^ state[a], 16);
            state[c] += state[d];
            state[b] = rotateLeft32(state[b] ^ state[c], 12);
            state[a] += state[b];
            state[d] = rotateLeft32(state[d] ^ state[a], 8);
            state[c] += state[d];
            state[b] = rotateLeft32(state[b] ^ state[c], 7);
        }

        inline uint32_t readLittleEndian32(const unsigned char* data)
        {
            return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) | (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
        }

        // RFC 7539 ChaCha20 block function
        void chachaBlock(const unsigned char* key, uint32_t counter, const unsigned char* nonce, unsigned char* output)
        {
            uint32_t input[16];
            input[0] = 0x61707865u;
            input[1] = 0x3320646eu;
            input[2] = 0x79622d32u;
            input[3] = 0x6b206574u;
            for (int i = 0; i < 8; i++)
            {
                input[4 + i] = readLittleEndian32(key + i * 4);
            }
            input[12] = counter;
            input[13] = readLittleEndian32(nonce);
            input[14] = readLittleEndian32(nonce + 4);
            input[15] = readLittleEndian32(nonce + 8);

            uint32_t working[16];
            for (int i = 0; i < 16; i++)
            {
                working[i] = input[i];
            }

            for (int round = 0; round < 10; round++)
            {
                chachaQuarterRound(working, 0, 4, 8, 12);
                chachaQuarterRound(working, 1, 5, 9, 13);
                chachaQuarterRound(working, 2, 6, 10, 14);
                chachaQuarterRound(working, 3, 7, 11, 15);
                chachaQuarterRound(working, 0, 5, 10, 15);
                chachaQuarterRound(working, 1, 6, 11, 12);
                chachaQuarterRound(working, 2, 7, 8, 13);
                chachaQuarterRound(working, 3, 4, 9, 14);
            }

            for (int i = 0; i < 16; i++)
            {
                const uint32_t value = working[i] + input[i];
                output[i * 4 + 0] = static_cast<unsigned char>(value & 0xFFu);
                output[i * 4 + 1] = static_cast<unsigned char>((value >> 8) & 0xFFu);
                output[i * 4 + 2] = static_cast<unsigned char>((value >> 16) & 0xFFu);
                output[i * 4 + 3] = static_cast<unsigned char>((value >> 24) & 0xFFu);
            }
        }

        // Encrypts or decrypts (same operation) the data in place
        void chachaXor(const unsigned char* key, const unsigned char* nonce, uint32_t initialCounter, unsigned char* data, size_t size)
        {
            unsigned char keyStream[64];
            uint32_t counter = initialCounter;
            size_t offset = 0;
            while (offset < size)
            {
                chachaBlock(key, counter, nonce, keyStream);
                counter++;
                const size_t blockSize = (std::min)(static_cast<size_t>(64), size - offset);
                for (size_t i = 0; i < blockSize; i++)
                {
                    data[offset + i] ^= keyStream[i];
                }
                offset += blockSize;
            }
        }

        // The built-in engine key. It is derived at runtime, so that it does not appear as one readable block in the binary.
        void buildEngineKey(unsigned char* key)
        {
            uint64_t state = 0x6A09E667F3BCC909ull ^ 0x2F1B5C7D9E3A4B61ull;
            for (int i = 0; i < 4; i++)
            {
                // splitmix64
                state += 0x9E3779B97F4A7C15ull;
                uint64_t value = state;
                value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
                value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
                value = value ^ (value >> 31);
                for (int b = 0; b < 8; b++)
                {
                    key[i * 8 + b] = static_cast<unsigned char>((value >> (b * 8)) & 0xFFu);
                }
            }
        }

        uint64_t fnv1a64(const unsigned char* data, size_t size)
        {
            uint64_t hash = 0xCBF29CE484222325ull;
            for (size_t i = 0; i < size; i++)
            {
                hash ^= static_cast<uint64_t>(data[i]);
                hash *= 0x100000001B3ull;
            }
            return hash;
        }

        void createNonce(unsigned char* nonce)
        {
            std::random_device randomDevice;
            std::mt19937_64 generator((static_cast<uint64_t>(randomDevice()) << 32) ^ static_cast<uint64_t>(randomDevice()) ^ static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count()));
            for (size_t i = 0; i < encryptedNonceLength; i++)
            {
                nonce[i] = static_cast<unsigned char>(generator() & 0xFFu);
            }
        }

        const char* const base64Alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

        std::string base64Encode(const unsigned char* data, size_t size)
        {
            std::string result;
            result.reserve(((size + 2) / 3) * 4);
            size_t i = 0;
            while (i + 2 < size)
            {
                const uint32_t triple = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8) | static_cast<uint32_t>(data[i + 2]);
                result.push_back(base64Alphabet[(triple >> 18) & 0x3Fu]);
                result.push_back(base64Alphabet[(triple >> 12) & 0x3Fu]);
                result.push_back(base64Alphabet[(triple >> 6) & 0x3Fu]);
                result.push_back(base64Alphabet[triple & 0x3Fu]);
                i += 3;
            }
            const size_t rest = size - i;
            if (1 == rest)
            {
                const uint32_t triple = static_cast<uint32_t>(data[i]) << 16;
                result.push_back(base64Alphabet[(triple >> 18) & 0x3Fu]);
                result.push_back(base64Alphabet[(triple >> 12) & 0x3Fu]);
                result.append("==");
            }
            else if (2 == rest)
            {
                const uint32_t triple = (static_cast<uint32_t>(data[i]) << 16) | (static_cast<uint32_t>(data[i + 1]) << 8);
                result.push_back(base64Alphabet[(triple >> 18) & 0x3Fu]);
                result.push_back(base64Alphabet[(triple >> 12) & 0x3Fu]);
                result.push_back(base64Alphabet[(triple >> 6) & 0x3Fu]);
                result.push_back('=');
            }
            return result;
        }

        int base64Value(char c)
        {
            if (c >= 'A' && c <= 'Z')
            {
                return c - 'A';
            }
            if (c >= 'a' && c <= 'z')
            {
                return c - 'a' + 26;
            }
            if (c >= '0' && c <= '9')
            {
                return c - '0' + 52;
            }
            if ('+' == c)
            {
                return 62;
            }
            if ('/' == c)
            {
                return 63;
            }
            return -1;
        }

        // Whitespace is skipped (e.g. if a tool has wrapped the lines), decoding stops at the first '='
        bool base64Decode(const std::string& text, size_t startPosition, std::vector<unsigned char>& output)
        {
            output.clear();
            output.reserve(((text.size() - startPosition) / 4) * 3);
            uint32_t buffer = 0;
            int bits = 0;
            for (size_t i = startPosition; i < text.size(); i++)
            {
                const char c = text[i];
                if (' ' == c || '\t' == c || '\r' == c || '\n' == c)
                {
                    continue;
                }
                if ('=' == c)
                {
                    break;
                }
                const int value = base64Value(c);
                if (value < 0)
                {
                    return false;
                }
                buffer = (buffer << 6) | static_cast<uint32_t>(value);
                bits += 6;
                if (bits >= 8)
                {
                    bits -= 8;
                    output.push_back(static_cast<unsigned char>((buffer >> bits) & 0xFFu));
                }
            }
            return true;
        }

        size_t findFirstNonWhitespace(const std::string& content)
        {
            size_t position = 0;
            // Skip an UTF-8 BOM, if an editor has added one
            if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF && static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
            {
                position = 3;
            }
            while (position < content.size() && (' ' == content[position] || '\t' == content[position] || '\r' == content[position] || '\n' == content[position]))
            {
                position++;
            }
            return position;
        }
    }

    Ogre::String Core::encode64(const Ogre::String& text, bool cipher)
    {
        // With cipher: the engine's encrypted format (see encryptContent). Without cipher: plain base64.
        if (true == cipher)
        {
            return this->encryptContent(text);
        }

        using namespace boost::archive::iterators;
        using It = base64_from_binary<transform_width<std::string::const_iterator, 6, 8>>;
        auto tmp = std::string(It(std::begin(text)), It(std::end(text)));
        return tmp.append((3 - text.size() % 3) % 3, '=');
    }

    Ogre::String Core::decode64(const Ogre::String& text, bool cipher)
    {
        // With cipher: decrypts the engine's encrypted format (plain text is returned unchanged)
        if (true == cipher)
        {
            return this->decryptContent(text);
        }

        using namespace boost::archive::iterators;
        using It = transform_width<binary_from_base64<std::string::const_iterator>, 8, 6>;
        return boost::algorithm::trim_right_copy_if(std::string(It(std::begin(text)), It(std::end(text))),
            [](char c)
            {
                return c == '\0';
            });
    }

    bool Core::isEncryptedContent(const Ogre::String& content) const
    {
        const size_t position = findFirstNonWhitespace(content);
        if (content.size() < position + encryptedContentMagicLength)
        {
            return false;
        }
        return 0 == content.compare(position, encryptedContentMagicLength, encryptedContentMagic);
    }

    Ogre::String Core::encryptContent(const Ogre::String& plainContent) const
    {
        unsigned char key[32];
        buildEngineKey(key);

        unsigned char nonce[encryptedNonceLength];
        createNonce(nonce);

        // Payload: nonce (plain) | checksum + content (encrypted)
        std::vector<unsigned char> payload(encryptedNonceLength + encryptedChecksumLength + plainContent.size());
        for (size_t i = 0; i < encryptedNonceLength; i++)
        {
            payload[i] = nonce[i];
        }

        const uint64_t checksum = fnv1a64(reinterpret_cast<const unsigned char*>(plainContent.data()), plainContent.size());
        for (size_t i = 0; i < encryptedChecksumLength; i++)
        {
            payload[encryptedNonceLength + i] = static_cast<unsigned char>((checksum >> (i * 8)) & 0xFFu);
        }
        if (false == plainContent.empty())
        {
            std::memcpy(&payload[encryptedNonceLength + encryptedChecksumLength], plainContent.data(), plainContent.size());
        }

        // Counter starts at 1 (RFC 7539 convention, block 0 is reserved for e.g. a MAC key)
        chachaXor(key, nonce, 1u, &payload[encryptedNonceLength], payload.size() - encryptedNonceLength);

        Ogre::String result = encryptedContentMagic;
        result += base64Encode(payload.data(), payload.size());
        return result;
    }

    Ogre::String Core::decryptContent(const Ogre::String& content) const
    {
        if (true == this->isEncryptedContent(content))
        {
            const size_t position = findFirstNonWhitespace(content) + encryptedContentMagicLength;

            std::vector<unsigned char> payload;
            if (false == base64Decode(content, position, payload) || payload.size() < encryptedNonceLength + encryptedChecksumLength)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Error: Could not decrypt content, because the data is damaged.");
                return Ogre::String();
            }

            unsigned char key[32];
            buildEngineKey(key);

            chachaXor(key, &payload[0], 1u, &payload[encryptedNonceLength], payload.size() - encryptedNonceLength);

            uint64_t storedChecksum = 0;
            for (size_t i = 0; i < encryptedChecksumLength; i++)
            {
                storedChecksum |= static_cast<uint64_t>(payload[encryptedNonceLength + i]) << (i * 8);
            }

            const size_t contentOffset = encryptedNonceLength + encryptedChecksumLength;
            Ogre::String plainContent;
            if (payload.size() > contentOffset)
            {
                plainContent.assign(reinterpret_cast<const char*>(&payload[contentOffset]), payload.size() - contentOffset);
            }

            if (storedChecksum != fnv1a64(reinterpret_cast<const unsigned char*>(plainContent.data()), plainContent.size()))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Error: Could not decrypt content, because the checksum does not match (file has been modified).");
                return Ogre::String();
            }
            return plainContent;
        }

        return content;
    }

    bool Core::readTextFileDecrypted(const Ogre::String& filePathName, Ogre::String& content, bool* wasEncrypted) const
    {
        content.clear();
        if (nullptr != wasEncrypted)
        {
            *wasEncrypted = false;
        }

        std::ifstream inFile(filePathName, std::ios::in);
        if (false == inFile.good())
        {
            return false;
        }

        Ogre::String rawContent = std::string{std::istreambuf_iterator<char>{inFile}, std::istreambuf_iterator<char>{}};
        inFile.close();

        if (nullptr != wasEncrypted)
        {
            *wasEncrypted = this->isEncryptedContent(rawContent);
        }

        content = this->decryptContent(rawContent);
        return true;
    }

    bool Core::isFileEncrypted(const Ogre::String& filePathName) const
    {
        std::ifstream inFile(filePathName, std::ios::in | std::ios::binary);
        if (false == inFile.good())
        {
            return false;
        }

        // The magic header is at the beginning, a few bytes are enough (BOM and whitespace included)
        char buffer[64];
        inFile.read(buffer, sizeof(buffer));
        const Ogre::String head(buffer, static_cast<size_t>(inFile.gcount()));
        return this->isEncryptedContent(head);
    }

    void Core::createApplicationIcon(unsigned short iconResourceId)
    {
        // Add a window icon
#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
        HWND hwnd;
        this->renderWindow->getCustomAttribute("WINDOW", (void*)&hwnd);
        LONG iconID = (LONG)LoadIcon(GetModuleHandle(0), MAKEINTRESOURCE(iconResourceId));
#if OGRE_ARCH_TYPE == OGRE_ARCHITECTURE_64
        SetClassLong(hwnd, GCLP_HICON, iconID);
#else
        SetClassLong(hwnd, GCL_HICON, iconID);
#endif
#endif
    }

    // The window texture keeps the alpha the passes wrote. Sky/background passes (space cubemap, background quad) and the clear colour
    // may write alpha 0, which is invisible in the window but makes those pixels transparent in the png: the background "was gone" in
    // screenshots. Screenshots are always opaque, so alpha is forced to 255 for the 8 bit formats with an alpha channel.
    static void makeScreenshotOpaque(Ogre::Image2& img)
    {
        const Ogre::PixelFormatGpu format = img.getPixelFormat();
        if (Ogre::PFG_RGBA8_UNORM != format && Ogre::PFG_RGBA8_UNORM_SRGB != format && Ogre::PFG_BGRA8_UNORM != format && Ogre::PFG_BGRA8_UNORM_SRGB != format)
        {
            return;
        }

        Ogre::TextureBox box = img.getData(0u);
        for (Ogre::uint32 y = 0u; y < box.height; ++y)
        {
            Ogre::uint8* row = reinterpret_cast<Ogre::uint8*>(box.at(0u, y, 0u));
            for (Ogre::uint32 x = 0u; x < box.width; ++x)
            {
                row[x * 4u + 3u] = 255u;
            }
        }
    }

    void Core::createScreenshot(const Ogre::String& filePathName)
    {
        // Attention: downloads the texture of the window from the GPU, so it belongs on the render thread. Lua calls this from the logic thread
        // (saveGame in init.lua). Waits, so the file is there when the call returns.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, filePathName]()
        {
            Ogre::Image2 img;
            Ogre::TextureGpu* texture = renderWindow->getTexture();
            img.convertFromTexture(texture, 0u, texture->getNumMipmaps() - 1u);
            makeScreenshotOpaque(img);

            img.save(filePathName, 0u, texture->getNumMipmaps());

            renderWindow->setWantsToDownload(true);
            renderWindow->setManualSwapRelease(true);
            renderWindow->performManualRelease();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::createScreenshot");
    }

    void Core::createThumbnailScreenshot(const Ogre::String& filePathName, unsigned int maxWidth)
    {
        // Same as createScreenshot, but the picture is scaled down before it is written: encoding a full size png on the
        // render thread, while the logic thread waits for it, was the hang at the save point.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, filePathName, maxWidth]()
        {
            Ogre::Image2 img;
            Ogre::TextureGpu* texture = renderWindow->getTexture();
            img.convertFromTexture(texture, 0u, 0u);
            makeScreenshotOpaque(img);

            if (maxWidth > 0u && img.getWidth() > maxWidth)
            {
                const Ogre::uint32 height = std::max(1u, static_cast<Ogre::uint32>(static_cast<Ogre::uint64>(img.getHeight()) * maxWidth / img.getWidth()));
                img.resize(maxWidth, height);
            }

            img.save(filePathName, 0u, 1u);

            renderWindow->setWantsToDownload(true);
            renderWindow->setManualSwapRelease(true);
            renderWindow->performManualRelease();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "Core::createThumbnailScreenshot");
    }

    void Core::dumpNodes(Ogre::Node* pNode, Ogre::String padding)
    {
        // create the scene tree
        Ogre::LogManager::getSingletonPtr()->logMessage(padding + "SceneNode: " + pNode->getName() + " derived position: " + Ogre::StringConverter::toString(pNode->_getDerivedPosition()) +
                                                        " local position: " + Ogre::StringConverter::toString(pNode->getPosition()) + " derived orientation: " + Ogre::StringConverter::toString(pNode->_getDerivedOrientation()) +
                                                        " local orientation: " + Ogre::StringConverter::toString(pNode->getOrientation()) + " derived scale: " + Ogre::StringConverter::toString(pNode->_getDerivedScale()) +
                                                        " local scale: " + Ogre::StringConverter::toString(pNode->getScale()));

        Ogre::SceneNode::ObjectIterator objectIt = ((Ogre::SceneNode*)pNode)->getAttachedObjectIterator();
        auto nodeIt = pNode->getChildIterator();
        while (objectIt.hasMoreElements())
        {
            // go through all scenenodes in the scene
            Ogre::MovableObject* movableObject = objectIt.getNext();
            // add them to the tree as parents
            Ogre::LogManager::getSingletonPtr()->logMessage(padding + "Type: " + movableObject->getMovableType() + ": " + movableObject->getName() + ": query flags: " + Ogre::StringConverter::toString(movableObject->getQueryFlags()) +
                                                            " size: " + Ogre::StringConverter::toString(movableObject->getWorldAabb().getSize() * movableObject->getParentNode()->getScale()));
        }
        while (nodeIt.hasMoreElements())
        {
            // go through all objects recursive that are attached to the scenenodes
            this->dumpNodes(nodeIt.getNext(), "  " + padding);
        }
    }

    Ogre::String Core::getUserDataFolder(void)
    {
        // All files the engine WRITES live here, never next to the executable: A Steam install folder may be read-only, is overwritten by updates / "verify files",
        // and cannot be synced by Steam Cloud. The user data directory works on Windows (%APPDATA%), native Linux (XDG) and under Proton/Wine
        // (there %APPDATA% maps into the prefix: steamapps/compatdata/<AppId>/pfx/drive_c/users/steamuser/AppData/Roaming).
        // Example: <UserData>/NOWA/PrehistoricLax/ (same folder as the save games of a project with the same name).
        // Read-only files (plugins.cfg, resources cfg, media) stay next to the executable.
        Ogre::String applicationName = this->getFileNameFromPath(this->getApplicationFilePathName());

        size_t dotPos = applicationName.find_last_of(".");
        if (Ogre::String::npos != dotPos)
        {
            applicationName = applicationName.substr(0, dotPos);
        }
        // Debug and Release builds (PrehistoricLax_d.exe / PrehistoricLax.exe) share the same folder, so config, key mapping and graphics settings are the same
        if (applicationName.size() > 2 && "_d" == applicationName.substr(applicationName.size() - 2))
        {
            applicationName = applicationName.substr(0, applicationName.size() - 2);
        }
        if (true == applicationName.empty())
        {
            applicationName = "NOWA";
        }

        std::string directory = NOWA::Platform::getUserDataDir() + "/NOWA/" + applicationName;
        NOWA::Platform::ensureDirExists(directory);

        std::replace(directory.begin(), directory.end(), '\\', '/');
        return Ogre::String(directory) + "/";
    }

    Ogre::String Core::getUserConfigurationFilePathName(const Ogre::String& fileName)
    {
        return this->getUserDataFolder() + this->getFileNameFromPath(fileName);
    }

    void Core::loadCustomConfiguration(const char* strFilename)
    {
        // Only ONE configuration file exists, in the user data directory. Missing values use the defaults of the Core constructor.
        const Ogre::String userFilePathName = this->getUserConfigurationFilePathName(strFilename);

        if (true == this->readCustomConfigurationFile(userFilePathName, false))
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Loaded config file: '" + userFilePathName + "'");
        }
        else
        {
            // One-time migration: An old config next to the executable (from earlier engine versions) is imported once, then the file there is not used anymore and can be deleted.
            const Ogre::String legacyFilePathName = strFilename;
            if (true == this->readCustomConfigurationFile(legacyFilePathName, true))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Imported legacy config file: '" + legacyFilePathName + "' into: '" + userFilePathName + "'. The legacy file is not used anymore and can be deleted.");
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[Core] Config file: '" + userFilePathName + "' not found or corrupt, creating it with default values.");
            }
            this->saveCustomConfiguration();
        }

        // Distribute the loaded mappings to all devices: the main keyboard module holds the keyboard mapping and the gamepad profile
        if (nullptr != InputDeviceCore::getSingletonPtr())
        {
            InputDeviceCore::getSingletonPtr()->applyKeyboardMappingToAllKeyboards();
            InputDeviceCore::getSingletonPtr()->applyGamepadButtonProfile();
        }
    }

    bool Core::readCustomConfigurationFile(const Ogre::String& filePathName, bool isLegacyFile)
    {
        rapidxml::xml_document<> XMLDoc;
        rapidxml::xml_node<>* XMLRoot;
        std::ifstream fp;
        fp.open(filePathName.c_str(), std::ios::in | std::ios::binary);
        if (fp.fail())
        {
            return false;
        }
        Ogre::DataStreamPtr stream(OGRE_NEW Ogre::FileStreamDataStream(filePathName, &fp, false));
        char* customConfig = XMLDoc.allocate_string(stream->getAsString().data());
        // parse the document
        try
        {
            XMLDoc.parse<0>(customConfig);
        }
        catch (rapidxml::parse_error& error)
        {
            Ogre::String errorMessage = "[Core] Could not load config file: '" + filePathName + "' because of parse errors: " + Ogre::String(error.what()) + " location: " + Ogre::String(error.where<char>());
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, errorMessage);
            fp.close();

            // A corrupt file must not prevent the game from starting, it will be written new with default values
            return false;
        }
        XMLRoot = XMLDoc.first_node("Main-Configuration");
        // config file corrupt?
        if (nullptr == XMLRoot)
        {
            fp.close();
            return false;
        }

        // retrieve core configuration
        rapidxml::xml_node<>* pSubElement = XMLRoot->first_node("Core");
        if (nullptr != pSubElement)
        {
            if (pSubElement->first_attribute("RAM"))
            {
                this->requiredRAMPhysicalMB = Ogre::StringConverter::parseInt(pSubElement->first_attribute("RAM")->value());
            }
            if (pSubElement->first_attribute("VRAM"))
            {
                this->requiredRAMVirtualMB = Ogre::StringConverter::parseInt(pSubElement->first_attribute("VRAM")->value());
            }
            if (pSubElement->first_attribute("DiscSpace"))
            {
                this->requiredDiscSpaceMB = Ogre::StringConverter::parseInt(pSubElement->first_attribute("DiscSpace")->value());
            }
            if (pSubElement->first_attribute("CPUSpeed"))
            {
                this->requiredCPUSpeedMhz = Ogre::StringConverter::parseInt(pSubElement->first_attribute("CPUSpeed")->value());
            }
            if (pSubElement->first_attribute("UseEntityType"))
            {
                // BUGFIX: Previously the "UserData" attribute was parsed here
                this->useEntityType = Ogre::StringConverter::parseBool(pSubElement->first_attribute("UseEntityType")->value());
            }
            if (pSubElement->first_attribute("Language"))
            {
                this->optionLanguage = Ogre::StringConverter::parseInt(pSubElement->first_attribute("Language")->value());
            }
            if (pSubElement->first_attribute("Border"))
            {
                this->borderType = pSubElement->first_attribute("Border")->value();
                if ("none" != this->borderType && "fixed" != this->borderType)
                {
                    this->borderType = "none";
                }
            }
        }
        // retrieve graphics configuration
        pSubElement = XMLRoot->first_node("Graphics");
        if (nullptr != pSubElement)
        {
            // Quality level controls via MyGui all other attributes here!
            if (pSubElement->first_attribute("QualityLevel"))
            {
                this->optionQualityLevel = Ogre::StringConverter::parseInt(pSubElement->first_attribute("QualityLevel")->value());
            }
            if (pSubElement->first_attribute("LODBias"))
            {
                this->optionLODBias = Ogre::StringConverter::parseReal(pSubElement->first_attribute("LODBias")->value());
            }
            if (pSubElement->first_attribute("TextureFiltering"))
            {
                this->optionTextureFiltering = Ogre::StringConverter::parseInt(pSubElement->first_attribute("TextureFiltering")->value());
            }
            if (pSubElement->first_attribute("AnisotropyLevel"))
            {
                this->optionAnisotropyLevel = Ogre::StringConverter::parseInt(pSubElement->first_attribute("AnisotropyLevel")->value());
            }
            if (pSubElement->first_attribute("DesiredFramesUpdates"))
            {
                const int desiredFramesUpdates = Ogre::StringConverter::parseInt(pSubElement->first_attribute("DesiredFramesUpdates")->value());
                // 0 = automatic (refresh rate of the monitor). Nonsense values are automatic as well.
                if (desiredFramesUpdates < 30 || desiredFramesUpdates > 1000)
                {
                    this->optionDesiredFramesUpdates = 0;
                }
                else
                {
                    this->optionDesiredFramesUpdates = static_cast<unsigned int>(desiredFramesUpdates);
                }
            }
            // Note: "DesiredSimulationUpdates" is intentionally ignored (old files may still contain it), see Core constructor.
            if (pSubElement->first_attribute("RenderDistance"))
            {
                this->globalRenderDistance = Ogre::StringConverter::parseInt(pSubElement->first_attribute("RenderDistance")->value());
            }
            // Player facing overrides, configured via the GraphicsConfigurationComponent.
            // -1 / 0 means: do not override, use the value the level designer authored in the scene.
            if (pSubElement->first_attribute("ShadowQuality"))
            {
                this->optionShadowQuality = static_cast<short>(Ogre::StringConverter::parseInt(pSubElement->first_attribute("ShadowQuality")->value()));
                if (this->optionShadowQuality > 3)
                {
                    this->optionShadowQuality = 3;
                }
                if (this->optionShadowQuality < -1)
                {
                    this->optionShadowQuality = -1;
                }
            }
            if (pSubElement->first_attribute("ShadowFarDistance"))
            {
                this->optionShadowFarDistance = Ogre::StringConverter::parseReal(pSubElement->first_attribute("ShadowFarDistance")->value());
                if (this->optionShadowFarDistance < 0.0f)
                {
                    this->optionShadowFarDistance = 0.0f;
                }
            }
        }
        // retrieve audio configuration
        pSubElement = XMLRoot->first_node("Audio");
        if (nullptr != pSubElement)
        {
            if (pSubElement->first_attribute("SoundVolume"))
            {
                this->optionSoundVolume = Ogre::StringConverter::parseInt(pSubElement->first_attribute("SoundVolume")->value());
            }
            if (pSubElement->first_attribute("MusicVolume"))
            {
                this->optionMusicVolume = Ogre::StringConverter::parseInt(pSubElement->first_attribute("MusicVolume")->value());
            }
            // Missing in older configurations: then the voice stays on
            if (pSubElement->first_attribute("VoiceEnabled"))
            {
                this->optionVoiceEnabled = Ogre::StringConverter::parseBool(pSubElement->first_attribute("VoiceEnabled")->value());
            }

            OgreALModule::getInstance()->setSoundVolume(this->optionSoundVolume);
            OgreALModule::getInstance()->setMusicVolume(this->optionMusicVolume);
        }

        // retrieve log configuration
        pSubElement = XMLRoot->first_node("Log");
        if (pSubElement)
        {
            if (pSubElement->first_attribute("Level"))
            {
                this->optionLogLevel = Ogre::StringConverter::parseInt(pSubElement->first_attribute("Level")->value());
                if (this->optionLogLevel < 1)
                {
                    this->optionLogLevel = 1;
                }
                if (this->optionLogLevel > 3)
                {
                    this->optionLogLevel = 3;
                }
                Ogre::LogManager::getSingletonPtr()->setLogDetail((Ogre::LoggingLevel)this->optionLogLevel);
            }
        }
        // retrieve server configuration
        pSubElement = XMLRoot->first_node("Server");
        if (pSubElement)
        {
            if (pSubElement->first_attribute("StartAsServer"))
            {
                this->startAsServer = Ogre::StringConverter::parseBool(pSubElement->first_attribute("StartAsServer")->value());
            }
            if (pSubElement->first_attribute("AreaOfInterest"))
            {
                this->optionAreaOfInterest = Ogre::StringConverter::parseInt(pSubElement->first_attribute("AreaOfInterest")->value());
            }
            if (pSubElement->first_attribute("PacketSendRate"))
            {
                this->optionPacketSendRate = Ogre::StringConverter::parseInt(pSubElement->first_attribute("PacketSendRate")->value());
            }
        }

        // retrieve client configuration
        pSubElement = XMLRoot->first_node("Client");
        if (pSubElement)
        {
            if (pSubElement->first_attribute("PlayerColor"))
            {
                this->optionPlayerColor = Ogre::StringConverter::parseInt(pSubElement->first_attribute("PlayerColor")->value());
            }
            if (pSubElement->first_attribute("InterpolationRate"))
            {
                this->optionInterpolationRate = Ogre::StringConverter::parseInt(pSubElement->first_attribute("InterpolationRate")->value());
            }
            if (pSubElement->first_attribute("PacketsPerSecond"))
            {
                this->optionPacketsPerSecond = Ogre::StringConverter::parseInt(pSubElement->first_attribute("PacketsPerSecond")->value());
            }
        }
        // retrieve lua script configuration
        pSubElement = XMLRoot->first_node("LuaScript");
        if (pSubElement)
        {
            if (pSubElement->first_attribute("Usage"))
            {
                this->optionUseLuaScript = Ogre::StringConverter::parseBool(pSubElement->first_attribute("Usage")->value());
            }
            if (pSubElement->first_attribute("Console"))
            {
                this->optionUseLuaConsole = Ogre::StringConverter::parseBool(pSubElement->first_attribute("Console")->value());
            }
            if (pSubElement->first_attribute("GroupName"))
            {
                this->optionLuaGroupName = pSubElement->first_attribute("GroupName")->value();
                if (this->optionLuaGroupName.empty())
                {
                    this->optionLuaGroupName = "Lua";
                }
            }
        }

        InputDeviceCore* inputDeviceCore = InputDeviceCore::getSingletonPtr();
        InputDeviceModule* mainModule = nullptr;
        if (nullptr != inputDeviceCore)
        {
            mainModule = inputDeviceCore->getMainKeyboardInputDeviceModule();
        }

        // Retrieve input configuration
        pSubElement = XMLRoot->first_node("Input");
        if (nullptr != pSubElement && nullptr != inputDeviceCore)
        {
            if (pSubElement->first_attribute("GamepadLayout"))
            {
                // "Auto" (detect per gamepad), "Generic", "XInput" or "LinuxEvdev"
                inputDeviceCore->setJoyStickLayoutOverride(pSubElement->first_attribute("GamepadLayout")->value());
            }
        }

        // Retrieve key mapping configuration 0
        pSubElement = XMLRoot->first_node("KeyMapping0");
        if (nullptr != pSubElement && nullptr != mainModule)
        {
            unsigned short i = 0;
            rapidxml::xml_node<>* propertyElement = pSubElement->first_node("Key");
            while (nullptr != propertyElement)
            {
                // New format: <Key action="JUMP" value="57" />, robust against changes of the action enum. Old format: position = action index.
                InputDeviceModule::Action action = static_cast<InputDeviceModule::Action>(i);
                if (propertyElement->first_attribute("action"))
                {
                    action = InputDeviceModule::getActionFromName(propertyElement->first_attribute("action")->value());
                }

                if (propertyElement->first_attribute("value") && InputDeviceModule::NONE != action && static_cast<unsigned short>(action) < InputDeviceModule::ACTION_MAPPING_COUNT)
                {
                    OIS::KeyCode keyCode = static_cast<OIS::KeyCode>(Ogre::StringConverter::parseInt(propertyElement->first_attribute("value")->value()));
                    if (OIS::KC_UNASSIGNED != keyCode)
                    {
                        mainModule->remapKey(action, keyCode);
                    }
                }
                i++;
                propertyElement = propertyElement->next_sibling("Key");
            }
        }

        // Retrieve button mapping configuration 0 (gamepad profile, applies to all gamepads)
        pSubElement = XMLRoot->first_node("ButtonMapping0");
        // Note: The button mapping of legacy files is stored by index with the OLD raw button numbering, which is wrong for XInput pads / the Steam Deck,
        // so it is not imported. The new default gamepad mapping is used instead.
        if (nullptr != pSubElement && nullptr != inputDeviceCore && false == isLegacyFile)
        {
            // Version 2: from here on BUTTON_NONE in the file is an action unbound on purpose. Older files were written before some actions got a
            // default button (e.g. CONSOLE on LT), so BUTTON_NONE there just means 'had no default yet' and the current default is kept.
            int buttonMappingVersion = 1;
            if (nullptr != pSubElement->first_attribute("Version"))
            {
                buttonMappingVersion = Ogre::StringConverter::parseInt(pSubElement->first_attribute("Version")->value(), 1);
            }

            unsigned short i = 0;
            rapidxml::xml_node<>* propertyElement = pSubElement->first_node("Button");
            while (nullptr != propertyElement)
            {
                InputDeviceModule::Action action = static_cast<InputDeviceModule::Action>(i);
                if (propertyElement->first_attribute("action"))
                {
                    action = InputDeviceModule::getActionFromName(propertyElement->first_attribute("action")->value());
                }

                if (propertyElement->first_attribute("value") && InputDeviceModule::NONE != action && static_cast<unsigned short>(action) < InputDeviceModule::ACTION_MAPPING_COUNT)
                {
                    const int button = Ogre::StringConverter::parseInt(propertyElement->first_attribute("value")->value());
                    // Note: With the new format BUTTON_NONE is also applied, so that an action can be unbound on purpose
                    if (InputDeviceModule::BUTTON_NONE != button || (nullptr != propertyElement->first_attribute("action") && buttonMappingVersion >= 2))
                    {
                        inputDeviceCore->remapGamepadButton(static_cast<unsigned short>(action), static_cast<unsigned short>(button));
                    }
                }
                i++;
                propertyElement = propertyElement->next_sibling("Button");
            }
        }

        fp.close();
        return true;
    }

    void Core::saveCustomConfiguration(void)
    {
        Ogre::String strXMLConfigName;

        if (true == this->customConfigName.empty())
        {
            strXMLConfigName = "defaultConfig.xml";
        }
        else
        {
            strXMLConfigName = this->customConfigName;
        }

        // Always written to the user data directory, never next to the executable
        this->writeCustomConfigurationFile(this->getUserConfigurationFilePathName(strXMLConfigName));
    }

    void Core::writeCustomConfigurationFile(const Ogre::String& filePathName)
    {
        std::ofstream outfile(filePathName.c_str());
        if (false == outfile.is_open())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Could not write config file: '" + filePathName + "'");
            return;
        }

        // Document-Object
        outfile << "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        // Main-Configuration
        outfile << "<Main-Configuration>\n";
        // Core-Configuration
        outfile << "<Core";
        outfile << " RAM=\"" << Ogre::StringConverter::toString(this->requiredRAMPhysicalMB).c_str() << "\""
                << " VRAM=\"" << Ogre::StringConverter::toString(this->requiredRAMVirtualMB).c_str() << "\""
                << " DiscSpace=\"" << Ogre::StringConverter::toString(this->requiredDiscSpaceMB).c_str() << "\""
                << " CPUSpeed=\"" << Ogre::StringConverter::toString(this->requiredCPUSpeedMhz).c_str() << "\"";
        outfile << " Language=\"" << Ogre::StringConverter::toString(this->optionLanguage) << "\""
                << " Border=\"" << this->borderType << "\"";
        outfile << " UseEntityType=\"" << Ogre::StringConverter::toString(this->useEntityType) << "\"";
        outfile << "/>\n";
        // Graphics-Configuration
        outfile << "<Graphics QualityLevel=\"" << Ogre::StringConverter::toString(this->optionQualityLevel) << "\""
                << " LODBias=\"" << Ogre::StringConverter::toString(this->optionLODBias).c_str() << "\""
                << " TextureFiltering=\"" << Ogre::StringConverter::toString(this->optionTextureFiltering).c_str() << "\""
                << " AnisotropyLevel=\"" << Ogre::StringConverter::toString(this->optionAnisotropyLevel).c_str() << "\""
                << " DesiredFramesUpdates=\"" << Ogre::StringConverter::toString(this->optionDesiredFramesUpdates).c_str() << "\""
                << " RenderDistance=\"" << Ogre::StringConverter::toString(this->globalRenderDistance).c_str() << "\""
                << " ShadowQuality=\"" << Ogre::StringConverter::toString(static_cast<int>(this->optionShadowQuality)).c_str() << "\""
                << " ShadowFarDistance=\"" << Ogre::StringConverter::toString(this->optionShadowFarDistance).c_str() << "\""
                << "/>\n";
        // Audio-Configuration
        outfile << "<Audio SoundVolume=\"" << Ogre::StringConverter::toString(this->optionSoundVolume).c_str() << "\""
                << " MusicVolume=\"" << Ogre::StringConverter::toString(this->optionMusicVolume).c_str() << "\""
                << " VoiceEnabled=\"" << Ogre::StringConverter::toString(this->optionVoiceEnabled.load()).c_str() << "\""
                << "/>\n";

        // Log-Configuration
        outfile << "<Log Level=\"" << Ogre::StringConverter::toString(this->optionLogLevel).c_str() << "\""
                << "/>\n";
        // Server-Configuration
        outfile << "<Server StartAsServer=\"" << Ogre::StringConverter::toString(this->startAsServer).c_str() << "\""
                << " AreaOfInterest=\"" << Ogre::StringConverter::toString(this->optionAreaOfInterest).c_str() << "\""
                << " PacketSendRate=\"" << Ogre::StringConverter::toString(this->optionPacketSendRate).c_str() << "\""
                << "/>\n";
        // Client-Configuration
        outfile << "<Client PlayerColor=\"" << Ogre::StringConverter::toString(this->optionPlayerColor).c_str() << "\""
                << " InterpolationRate=\"" << Ogre::StringConverter::toString(this->optionInterpolationRate).c_str() << "\""
                << " PacketsPerSecond=\"" << Ogre::StringConverter::toString(this->optionPacketsPerSecond).c_str() << "\""
                << "/>\n";
        // LuaScript-Configuration
        outfile << "<LuaScript Usage=\"" << Ogre::StringConverter::toString(this->optionUseLuaScript).c_str() << "\""
                << " Console=\"" << Ogre::StringConverter::toString(this->optionUseLuaConsole).c_str() << "\""
                << " GroupName=\"" << this->optionLuaGroupName.c_str() << "\""
                << "/>\n";

        InputDeviceCore* inputDeviceCore = InputDeviceCore::getSingletonPtr();
        if (nullptr != inputDeviceCore && nullptr != inputDeviceCore->getMainKeyboardInputDeviceModule())
        {
            InputDeviceModule* mainModule = inputDeviceCore->getMainKeyboardInputDeviceModule();

            // Input-Configuration
            outfile << "<Input GamepadLayout=\"" << inputDeviceCore->getJoyStickLayoutOverride() << "\""
                    << "/>\n";

            // KeyMapping-Configuration 0. All actions are written with their name, so the file stays valid if actions are added.
            outfile << "<KeyMapping0>\n";
            for (unsigned short i = 0; i < InputDeviceModule::ACTION_MAPPING_COUNT; i++)
            {
                const InputDeviceModule::Action action = static_cast<InputDeviceModule::Action>(i);
                outfile << "<Key action=\"" << InputDeviceModule::getActionName(action) << "\" value=\"" << Ogre::StringConverter::toString(static_cast<int>(mainModule->getMappedKey(action))) << "\" />\n";
            }
            outfile << "</KeyMapping0>\n";

            // ButtonMapping-Configuration 0 (gamepad profile). Note: Previously only the first "button mapping count" actions were written (by index),
            // so e.g. START, PAUSE and FLASH_LIGHT were never saved.
            outfile << "<ButtonMapping0 Version=\"2\">\n";
            for (unsigned short i = 0; i < InputDeviceModule::ACTION_MAPPING_COUNT; i++)
            {
                const InputDeviceModule::Action action = static_cast<InputDeviceModule::Action>(i);
                outfile << "<Button action=\"" << InputDeviceModule::getActionName(action) << "\" value=\"" << Ogre::StringConverter::toString(static_cast<int>(mainModule->getMappedButton(action))) << "\" />\n";
            }
            outfile << "</ButtonMapping0>\n";
        }

        outfile << "</Main-Configuration>\n";

        outfile.close();
    }

    void Core::initLuaConsole(void)
    {
        if (true == this->optionUseLuaConsole && true == this->optionUseLuaScript)
        {
            // Create lua console
            new LuaConsole();
            LuaConsole::getSingletonPtr()->init(LuaScriptApi::getInstance()->getLua());
        }
    }

    Ogre::StringVector Core::getSectionPath(const Ogre::String& strSection)
    {
        Ogre::String secName;
        Ogre::StringVector archName;
        Ogre::ConfigFile cf;
        // load the resources
        cf.load(this->resourcesName);
        // go through all sections and subsections
        Ogre::ConfigFile::SectionIterator seci = cf.getSectionIterator();
        while (seci.hasMoreElements())
        {
            secName = seci.peekNextKey();
            Ogre::ConfigFile::SettingsMultiMap* settings = seci.getNext();
            if (secName == strSection)
            {
                Ogre::ConfigFile::SettingsMultiMap::const_iterator i;
                for (i = settings->cbegin(); i != settings->cend(); ++i)
                {
                    archName.emplace_back(i->second);
                }
            }
        }
        return archName;
    }

    bool Core::keyPressed(const OIS::KeyEvent& keyEventRef)
    {
        if (keyEventRef.key == OIS::KC_SYSRQ)
        {
            std::time_t t = std::time(0); // get time now
            std::tm* now = std::localtime(&t);

            Ogre::String filePath = Ogre::StringConverter::toString(now->tm_year + 1900) + "-" + Ogre::StringConverter::toString(now->tm_mon + 1) + "-" + Ogre::StringConverter::toString(now->tm_mday) + "_" +
                                    Ogre::StringConverter::toString(now->tm_min) + "_" + Ogre::StringConverter::toString(now->tm_sec);

            filePath += ".png";

            this->createScreenshot(filePath);

            return true;
        }

        if (this->optionUseLuaConsole && NOWA::LuaConsole::getSingletonPtr() && !NOWA::LuaConsole::getSingletonPtr()->isVisible())
        {
            // Show fps statistics
            if (keyEventRef.key == OIS::KC_F12)
            {
                this->info->setVisible(!this->info->getVisible());
                this->root->getRenderSystem()->setMetricsRecordingEnabled(this->info->getVisible());
            }
        }
        if (this->optionUseLuaConsole && keyEventRef.key == OIS::KC_GRAVE)
        {
            if (NOWA::LuaConsole::getSingletonPtr())
            {
                NOWA::LuaConsole::getSingletonPtr()->setVisible(!NOWA::LuaConsole::getSingletonPtr()->isVisible());
            }
            return true;
        }
        if (this->optionUseLuaConsole && NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
        {
            if (NOWA::LuaConsole::getSingletonPtr())
            {
                NOWA::LuaConsole::getSingletonPtr()->injectKeyPress(keyEventRef);
            }
        }
        else
        {
            // Normal non-console key handling.
            switch (keyEventRef.key)
            {
            case OIS::KC_ESCAPE:
            case OIS::KC_Q:
                return true;
            default:
                break;
            }
        }
        return true;
    }

    bool Core::keyReleased(const OIS::KeyEvent& keyEventRef)
    {
        return true;
    }

    bool Core::mouseMoved(const OIS::MouseEvent& evt)
    {
        return true;
    }

    bool Core::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        return true;
    }

    bool Core::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
    {
        return true;
    }

    bool Core::axisMoved(const OIS::JoyStickEvent& evt, int axis)
    {
        return true;
    }

    bool Core::buttonPressed(const OIS::JoyStickEvent& evt, int button)
    {
        return true;
    }

    bool Core::buttonReleased(const OIS::JoyStickEvent& evt, int button)
    {
        return true;
    }

    /*bool Core::povMoved(const OIS::JoyStickEvent& evt, int pov)
    {

    }*/

    LONG WINAPI Core::vectoredExceptionHandler(EXCEPTION_POINTERS* exceptionInfo)
    {
        DWORD code = exceptionInfo->ExceptionRecord->ExceptionCode;
        // Normal C++ exception — let standard catch handlers deal with it
        if (code == 0xe06d7363)
        {
            return EXCEPTION_CONTINUE_SEARCH;
        }

        const int max_frames = 128;
        void* stack[max_frames];
        HANDLE process = GetCurrentProcess();
        SymInitialize(process, NULL, TRUE);
        USHORT frames = CaptureStackBackTrace(0, max_frames, stack, NULL);
        SYMBOL_INFO* symbol = (SYMBOL_INFO*)calloc(sizeof(SYMBOL_INFO) + 256 * sizeof(char), 1);
        symbol->MaxNameLen = 255;
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        IMAGEHLP_LINE64 line;
        line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD displacement;

        std::ostringstream oss;
        oss << "Exception code: 0x" << std::hex << code << "\nStacktrace:\n";
        for (USHORT i = 0; i < frames; ++i)
        {
            DWORD64 addr = (DWORD64)(stack[i]);
            if (SymFromAddr(process, addr, 0, symbol))
            {
                oss << symbol->Name;
            }
            else
            {
                oss << "[unknown]";
            }

            if (SymGetLineFromAddr64(process, addr, &displacement, &line))
            {
                oss << " - " << line.FileName << ":" << line.LineNumber << "\n";
            }
            else
            {
                oss << " - 0x" << std::hex << addr << "\n";
            }
        }
        free(symbol);
        SymCleanup(process);

        std::ofstream crashLog(crashLogFilePathName.c_str(), std::ios::app);
        crashLog << oss.str() << "\n";
        crashLog.close();

        Ogre::LogManager* logMgr = Ogre::LogManager::getSingletonPtr();
        if (nullptr != logMgr)
        {
            logMgr->logMessage(oss.str(), Ogre::LML_CRITICAL);
        }

        MessageBoxA(0, oss.str().c_str(), "Real Crash!", MB_OK | MB_ICONERROR | MB_TASKMODAL);
        return EXCEPTION_CONTINUE_SEARCH;
    }

    void Core::printStackTrace(const Ogre::String& errorMessage, const Ogre::String& title)
    {
        const int max_frames = 128;
        void* stack[max_frames];
        HANDLE process = GetCurrentProcess();
        SymInitialize(process, NULL, TRUE);
        USHORT frames = CaptureStackBackTrace(0, max_frames, stack, NULL);
        SYMBOL_INFO* symbol = (SYMBOL_INFO*)calloc(sizeof(SYMBOL_INFO) + 256 * sizeof(char), 1);
        symbol->MaxNameLen = 255;
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        IMAGEHLP_LINE64 line;
        line.SizeOfStruct = sizeof(IMAGEHLP_LINE64);
        DWORD displacement;

        std::ostringstream oss;
        oss << "Error: " << errorMessage << "\nStacktrace:\n";
        for (USHORT i = 0; i < frames; ++i)
        {
            DWORD64 addr = (DWORD64)(stack[i]);
            if (SymFromAddr(process, addr, 0, symbol))
            {
                oss << symbol->Name;
            }
            else
            {
                oss << "[unknown symbol]";
            }

            if (SymGetLineFromAddr64(process, addr, &displacement, &line))
            {
                oss << " - 0x" << std::hex << addr << " in " << line.FileName << ":" << std::dec << line.LineNumber << "\n";
            }
            else
            {
                oss << " - 0x" << std::hex << addr << " (no line info)\n";
            }
        }
        free(symbol);
        SymCleanup(process);

        MessageBoxA(0, oss.str().c_str(), title.c_str(), MB_OK | MB_ICONERROR | MB_TASKMODAL);
    }

    void Core::installCrashHandlers(void)
    {
        AddVectoredExceptionHandler(1, Core::vectoredExceptionHandler);
        signal(SIGABRT,
            [](int)
            {
                RaiseException(0xDEAD, 0, 0, nullptr);
            });
        _set_abort_behavior(0, _WRITE_ABORT_MSG);
    }

    void Core::update(Ogre::Real dt)
    {
        // ATTENTION: Not necessary?
        // MyGUI::Gui::getInstancePtr()->_injectFrameEntered(dt);

        if (true == this->optionUseLuaConsole)
        {
            LuaConsole::getSingletonPtr()->update(dt);
        }

        ProcessManager::getInstance()->updateProcesses(dt);
        // allow event queue to process for up to 20 ms
        AppStateManager* appStateManager = AppStateManager::getSingletonPtr();
        if (appStateManager->getAppStatesCount() > 0)
        {
            appStateManager->getEventManager()->update(20);
        }
    }

    void Core::updateFrameStats(Ogre::Real dt)
    {
        // Get frames statistics
        if (this->info && true == this->info->getVisible())
        {
            // Update each passed second
            this->timeSinceLastStatisticUpdate += dt;
            if (this->timeSinceLastStatisticUpdate > 1.0f)
            {
                this->timeSinceLastStatisticUpdate -= 1.0f;
                try
                {
                    const Ogre::FrameStats* frameStats = this->root->getFrameStats();

                    Ogre::Real avgTime = frameStats->getRollingAverage();
                    Ogre::Real avgFps = frameStats->getRollingAverageFps();
                    char m[32];
                    sprintf(m, "%.2fms - %.2ffps", avgTime, avgFps);
                    this->info->change("FPS", Ogre::String(m));
                    this->info->change("Best FPS", Ogre::StringConverter::toString(frameStats->getBestTime()) + " ms");
                    this->info->change("Worst FPS", Ogre::StringConverter::toString(frameStats->getWorstTime()) + " ms");
                    this->info->change("Face Count", Ogre::StringConverter::toString(this->root->getRenderSystem()->getMetrics().mFaceCount));
                    this->info->change("Batch Count", Ogre::StringConverter::toString(this->root->getRenderSystem()->getMetrics().mBatchCount));
                    this->info->change("Draw Count", Ogre::StringConverter::toString(this->root->getRenderSystem()->getMetrics().mDrawCount));
                    this->info->change("Instance Count", Ogre::StringConverter::toString(this->root->getRenderSystem()->getMetrics().mInstanceCount));
                    this->info->change("Vertex Count", Ogre::StringConverter::toString(this->root->getRenderSystem()->getMetrics().mVertexCount));
                    this->info->update();
                }
                catch (...)
                {
                }

#if 0
				// Test joystick count if maybe connection is gone etc.
				unsigned short joystickCount = this->inputManager->getNumberOfDevices(OIS::OISJoyStick);
				if (joystickCount < this->joyStick.size())
				{
					// What todo here??
					// this->joyStick[0]->queryInterface
					// this->joyStick.erase(this->joyStick)
				}
#endif
            }
        }
    }

    std::set<Ogre::String> Core::getAllAvailableTextureNames(std::vector<Ogre::String>& filters)
    {
        if (true == filters.empty())
        {
            filters = {"png", "jpg", "bmp", "tga", "gif", "tif", "dds"};
        }

        std::set<Ogre::String> textureNames;

        for (auto& resourceGroupName : this->resourceGroupNames)
        {
            if ("Skies" == resourceGroupName)
            {
                continue;
            }
            // Ogre::StringVector extensions = Ogre::Codec::getExtensions();
            // for (Ogre::StringVector::iterator itExt = extensions.begin(); itExt != extensions.end(); ++itExt)
            for (const auto& filter : filters)
            {
                Ogre::StringVectorPtr names = Ogre::ResourceGroupManager::getSingletonPtr()->findResourceNames(resourceGroupName, "*." + filter /**itExt*/);
                for (Ogre::StringVector::iterator itName = names->begin(); itName != names->end(); ++itName)
                {
                    textureNames.emplace(*itName);
                }
            }
        }

        return textureNames;
    }

    std::pair<bool, Ogre::String> Core::getMeshVersion(const Ogre::String& meshName)
    {
        std::pair<bool, Ogre::String> data;
        try
        {
            // Checks the mesh serializer version, in order to consider whether to create an item (version >= 2.0 or entity < 2.0)
            Ogre::String resourceFilePathName = this->getResourceFilePathName(meshName);
            resourceFilePathName += "/" + meshName;
            Ogre::String content = this->readContent(resourceFilePathName, 2, 40);
            size_t serializerStartPos = content.find("[");
            Ogre::String serializerVersion = "1.4";

            if (serializerStartPos != Ogre::String::npos)
            {
                // Get the length of the modulename inside the file
                size_t serializerEndPos = content.find("]", serializerStartPos);
                if (serializerEndPos != Ogre::String::npos)
                {
                    size_t length = serializerEndPos - serializerStartPos - 1;
                    if (length > 0)
                    {
                        Ogre::String serializerName = content.substr(serializerStartPos + 1, length);
                        size_t serializerVersionStartPos = serializerName.find("_v");
                        if (serializerVersionStartPos != Ogre::String::npos)
                        {
                            serializerVersion = serializerName.substr(serializerVersionStartPos + 2, serializerName.length() - serializerVersionStartPos - 2);
                        }
                    }
                }
            }

            bool canBeV2Mesh = false;
            if (serializerVersion == "1.100")
            {
                canBeV2Mesh = true;
            }
            else if (serializerVersion == "1.8")
            {
                canBeV2Mesh = false;
            }
            else if (serializerVersion == "1.7")
            {
                canBeV2Mesh = false;
            }
            else if (serializerVersion == "1.4")
            {
                canBeV2Mesh = false;
            }
            else if (serializerVersion == "1.41")
            {
                canBeV2Mesh = false;
            }
            else if (serializerVersion == "1.3")
            {
                canBeV2Mesh = false;
            }
            else if (serializerVersion == "1.2")
            {
                canBeV2Mesh = false;
            }
            else if (serializerVersion == "1.1")
            {
                canBeV2Mesh = false;
            }
            else if (serializerVersion == "2.1 R0 LEGACYV1")
            {
                canBeV2Mesh = true;
            }
            else if (serializerVersion == "2.1 R2")
            {
                canBeV2Mesh = true;
            }
            else
            {
                // Unknown version, assume v1 for safety
                canBeV2Mesh = false;
            }

            data.first = canBeV2Mesh;
            data.second = serializerVersion;

            // See OgreMesh.h
            /*
            friend class MeshSerializerImpl_v1_10;
            friend class MeshSerializerImpl_v1_8;
            friend class MeshSerializerImpl_v1_4;
            friend class MeshSerializerImpl_v1_3;
            friend class MeshSerializerImpl_v1_2;
            friend class MeshSerializerImpl_v1_1;
            */
            // More to follow

            return data;
        }
        catch (...)
        {
        }

        return std::make_pair(false, "");
    }

    Ogre::String Core::getResourceFilePathName(const Ogre::String& resourceName)
    {
        if (true == resourceName.empty())
        {
            return "";
        }

        // Attention: a mesh made in code (e.g. the Geoid of a ProceduralGeometryComponent, "<Name>_Geom_<id>") is in no resource group.
        // findGroupContainingResource then throws, and OGRE writes every thrown exception to the log, even when it is caught below. That was
        // the "OGRE EXCEPTION(5:ItemIdentityException) ... MandrillStone_Geom_..." line on every stone clone. So asked first, without exception.
        if (false == Ogre::ResourceGroupManager::getSingletonPtr()->resourceExistsInAnyGroup(resourceName))
        {
            return "";
        }

        Ogre::Archive* archive = nullptr;
        try
        {
            Ogre::String resourceGroupName = Ogre::ResourceGroupManager::getSingletonPtr()->findGroupContainingResource(resourceName);
            archive = Ogre::ResourceGroupManager::getSingletonPtr()->_getArchiveToResource(resourceName, resourceGroupName);
        }
        catch (...)
        {
            return "";
        }

        if (nullptr != archive)
        {
            return archive->getName();
        }
        return "";
    }

    Ogre::String Core::readContent(const Ogre::String& filePathName, unsigned int startOffset, unsigned int size)
    {
        std::ifstream fin(filePathName);
        if (true == fin.good())
        {
            fin.seekg(startOffset);
            // char buffer[41];
            std::vector<char> buffer(size + 1);
            fin.read(&buffer[0], size);
            buffer[size] = 0;
            std::istringstream iss(&buffer[0]);
            return iss.str();
        }
        return "";
    }

    Ogre::MeshPtr Core::loadMeshFromAbsolutePath(const Ogre::String& absolutePath, const Ogre::String& meshName, Ogre::VaoManager* vaoManager)
    {
        Ogre::ResourcePtr existing = Ogre::MeshManager::getSingletonPtr()->getResourceByName(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);
        if (existing)
        {
            Ogre::MeshManager::getSingletonPtr()->destroyResourcePool(meshName);
            Ogre::MeshManager::getSingletonPtr()->remove(existing->getHandle());
        }

        Ogre::MeshPtr mesh = Ogre::MeshManager::getSingletonPtr()->createManual(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);

        Ogre::String completePath = absolutePath + "/" + meshName;

        std::ifstream* ifs = OGRE_NEW_T(std::ifstream, Ogre::MEMCATEGORY_GENERAL)(completePath.c_str(), std::ios::binary);

        if (!ifs || !ifs->is_open())
        {
            Ogre::MeshManager::getSingletonPtr()->remove(mesh);
            // OGRE_EXCEPT(Ogre::Exception::ERR_FILE_NOT_FOUND, "Cannot open mesh file: " + absolutePath, "loadMeshFromAbsolutePath");
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[Core] Cannot open mesh file: " + absolutePath);
            return nullptr;
        }

        Ogre::DataStreamPtr stream(OGRE_NEW Ogre::FileStreamDataStream(meshName, ifs, true /*freeOnClose*/));

        // 4. Serializer direkt befüttern
        Ogre::MeshSerializer serializer(vaoManager);
        serializer.importMesh(stream, mesh.get());

        return mesh;
    }

    bool Core::isProjectEncoded(void) const
    {
        return this->projectEncoded;
    }

    Ogre::String Core::getCurrentDateAndTime(const Ogre::String& format) const
    {
        time_t now = time(0);
        struct tm tStruct;
        char buf[80];
        tStruct = *localtime(&now);
        // Visit http://en.cppreference.com/w/cpp/chrono/c/strftime
        // for more information about date/time format
        strftime(buf, sizeof(buf), format.data(), &tStruct);

        Ogre::String dateAndTime = Ogre::StringUtil::replaceAll(buf, ":", "_");

        return dateAndTime;
    }

    void Core::setCurrentSaveGameName(const Ogre::String& saveGameName)
    {
        this->saveGameName = saveGameName;
    }

    Ogre::String Core::getCurrentSaveGameName(void) const
    {
        return this->saveGameName;
    }

    void Core::setTightMemoryBudget()
    {
        if (nullptr != this->root)
        {
            Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();
            Ogre::TextureGpuManager* textureGpuManager = renderSystem->getTextureGpuManager();

            textureGpuManager->setStagingTextureMaxBudgetBytes(8u * 1024u * 1024u);
            textureGpuManager->setWorkerThreadMaxPreloadBytes(8u * 1024u * 1024u);
            textureGpuManager->setWorkerThreadMaxPerStagingTextureRequestBytes(4u * 1024u * 1024u);

            Ogre::TextureGpuManager::BudgetEntryVec budget;
            textureGpuManager->setWorkerThreadMinimumBudget(budget);
        }
    }
    //-----------------------------------------------------------------------------------
    void Core::setRelaxedMemoryBudget(void)
    {
        if (nullptr != this->root)
        {
            Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();

            Ogre::TextureGpuManager* textureGpuManager = renderSystem->getTextureGpuManager();

#if OGRE_PLATFORM != OGRE_PLATFORM_APPLE_IOS && OGRE_PLATFORM != OGRE_PLATFORM_ANDROID && OGRE_ARCH_TYPE != OGRE_ARCHITECTURE_32
            textureGpuManager->setStagingTextureMaxBudgetBytes(256u * 1024u * 1024u);
#else
            textureGpuManager->setStagingTextureMaxBudgetBytes(128u * 1024u * 1024u);
#endif
            textureGpuManager->setWorkerThreadMaxPreloadBytes(256u * 1024u * 1024u);
            textureGpuManager->setWorkerThreadMaxPerStagingTextureRequestBytes(64u * 1024u * 1024u);

            textureGpuManager->setWorkerThreadMinimumBudget(this->defaultBudget);
        }
    }

    void Core::switchFullscreen(bool bFullscreen, unsigned int monitorId, unsigned int width, unsigned int height)
    {
#if OGRE_PLATFORM == OGRE_PLATFORM_WIN32
        // There is no exclusive fullscreen anymore, which would have to be left (e.g. when NOWA-Design exits). Use setFullscreen for switching.
        (void)bFullscreen;
        (void)monitorId;
        (void)width;
        (void)height;
#else
        if (0 == width || 0 == height)
        {
            width = NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getWidth();
            height = NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getHeight();
        }

        if (true == bFullscreen)
        {
            NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->requestFullscreenSwitch(bFullscreen, false, monitorId, width, height, 0, 0);
        }
        else
        {
            NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->requestFullscreenSwitch(bFullscreen, true, monitorId, width, height, 0, 0);
        }
#endif
    }

    Ogre::String Core::dumpGraphicsMemory(void)
    {
        // NOTE: Some of these routines to retrieve memory may be relatively "expensive".
        // So don't call them every frame in the final build for the user.

        Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();
        Ogre::VaoManager* vaoManager = renderSystem->getVaoManager();

        Ogre::String outText;

        // Note that VaoManager::getMemoryStats gives us a lot of info that we don't show on screen!
        // Dumping to a Log is highly recommended!
        Ogre::VaoManager::MemoryStatsEntryVec memoryStats;
        size_t freeBytes;
        size_t capacityBytes;
        bool outIncludingTextures = true;
        vaoManager->getMemoryStats(memoryStats, capacityBytes, freeBytes, 0, outIncludingTextures);

        const size_t bytesToMb = 1024u * 1024u;
        char tmpBuffer[256];
        Ogre::LwString text(Ogre::LwString::FromEmptyPointer(tmpBuffer, sizeof(tmpBuffer)));

        text.clear();
        text.a("\n\nGPU buffer pools (meshes, const, texture, indirect & uav buffers): ", (Ogre::uint32)((capacityBytes - freeBytes) / bytesToMb), "/", (Ogre::uint32)(capacityBytes / bytesToMb), " MB");
        outText += text.c_str();

        Ogre::TextureGpuManager* textureGpuManager = renderSystem->getTextureGpuManager();
        size_t textureBytesCpu, textureBytesGpu, usedStagingTextureBytes, availableStagingTextureBytes;
        textureGpuManager->getMemoryStats(textureBytesCpu, textureBytesGpu, usedStagingTextureBytes, availableStagingTextureBytes);

        // Don't count texture memory twice if it's already included in VaoManager
        if (outIncludingTextures)
        {
            capacityBytes -= textureBytesGpu + usedStagingTextureBytes + availableStagingTextureBytes;
        }

        text.clear();
        text.a("\nGPU StagingTextures. In use: ", (Ogre::uint32)(usedStagingTextureBytes / bytesToMb), " MB. Available: ", (Ogre::uint32)(availableStagingTextureBytes / bytesToMb),
            " MB. Total:", (Ogre::uint32)((usedStagingTextureBytes + availableStagingTextureBytes) / bytesToMb));
        outText += text.c_str();

        text.clear();
        text.a("\nGPU Textures:\t", (Ogre::uint32)(textureBytesGpu / bytesToMb), " MB");
        text.a("\nCPU Textures:\t", (Ogre::uint32)(textureBytesCpu / bytesToMb), " MB");
        text.a("\nTotal GPU:\t", (Ogre::uint32)((capacityBytes + textureBytesGpu + usedStagingTextureBytes + availableStagingTextureBytes) / bytesToMb), " MB");
        outText += text.c_str();

        return outText;
    }

    unsigned int Core::getScreenRefreshRate(void)
    {
#if defined(_WIN32)
        DEVMODE screen;
        ZeroMemory(&screen, sizeof(DEVMODE));
        screen.dmSize = sizeof(DEVMODE);

        // BUGFIX: Previously EnumDisplaySettings(NULL, 0, ...) was used, which delivers the FIRST mode of the mode list (often 60 Hz or less),
        // not the mode that is currently active. ENUM_CURRENT_SETTINGS delivers the current mode of the main monitor.
        if (FALSE != EnumDisplaySettings(NULL, ENUM_CURRENT_SETTINGS, &screen))
        {
            // 0 and 1 mean "hardware default" and are no real frequencies
            if (screen.dmDisplayFrequency > 1)
            {
                return static_cast<unsigned int>(screen.dmDisplayFrequency);
            }
        }
#endif
        return 60;
    }

    template <typename T, size_t MaxNumTextures> void Core::unloadTexturesFromUnusedMaterials(Ogre::HlmsDatablock* datablock, std::set<Ogre::TextureGpu*>& usedTex, std::set<Ogre::TextureGpu*>& unusedTex)
    {
        OGRE_ASSERT_HIGH(dynamic_cast<T*>(datablock));
        T* derivedDatablock = static_cast<T*>(datablock);

        for (size_t texUnit = 0; texUnit < MaxNumTextures; ++texUnit)
        {
            // Check each texture from the material
            Ogre::TextureGpu* tex = derivedDatablock->getTexture(texUnit);
            if (nullptr != tex)
            {
                // If getLinkedRenderables is empty, then the material is not in use,
                // and thus so is potentially the texture
                if (!datablock->getLinkedRenderables().empty())
                {
                    usedTex.insert(tex);
                }
                else
                {
                    unusedTex.insert(tex);
                }
            }
        }
    }

    void Core::unloadTexturesFromUnusedMaterials(void)
    {
        Ogre::HlmsManager* hlmsManager = this->root->getHlmsManager();

        std::set<Ogre::TextureGpu*> usedTex;
        std::set<Ogre::TextureGpu*> unusedTex;

        // Check each material from each Hlms (except low level) to see if their material is
        // currently in use. If it's not, then its textures may be not either
        for (size_t i = Ogre::HLMS_PBS; i < Ogre::HLMS_MAX; ++i)
        {
            Ogre::Hlms* hlms = hlmsManager->getHlms(static_cast<Ogre::HlmsTypes>(i));

            if (hlms)
            {
                const Ogre::Hlms::HlmsDatablockMap& datablocks = hlms->getDatablockMap();

                Ogre::Hlms::HlmsDatablockMap::const_iterator itor = datablocks.begin();
                Ogre::Hlms::HlmsDatablockMap::const_iterator end = datablocks.end();

                while (itor != end)
                {
                    if (i == Ogre::HLMS_PBS)
                    {
                        unloadTexturesFromUnusedMaterials<Ogre::HlmsPbsDatablock, Ogre::NUM_PBSM_TEXTURE_TYPES>(itor->second.datablock, usedTex, unusedTex);
                    }
                    else if (i == Ogre::HLMS_UNLIT)
                    {
                        unloadTexturesFromUnusedMaterials<Ogre::HlmsUnlitDatablock, Ogre::NUM_UNLIT_TEXTURE_TYPES>(itor->second.datablock, usedTex, unusedTex);
                    }

                    ++itor;
                }
            }
        }

        // Unload all unused textures, unless they're also in the "usedTex" (a texture may be
        // set to a material that is currently unused, and also in another material in use)
        std::set<Ogre::TextureGpu*>::const_iterator itor = unusedTex.begin();
        std::set<Ogre::TextureGpu*>::const_iterator end = unusedTex.end();

        while (itor != end)
        {
            if (usedTex.find(*itor) == usedTex.end())
            {
                (*itor)->scheduleTransitionTo(Ogre::GpuResidency::OnStorage);
            }

            ++itor;
        }
    }

    void Core::unloadUnusedTextures(void)
    {
        Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();

        Ogre::TextureGpuManager* textureGpuManager = renderSystem->getTextureGpuManager();

        const Ogre::TextureGpuManager::ResourceEntryMap& entries = textureGpuManager->getEntries();

        Ogre::TextureGpuManager::ResourceEntryMap::const_iterator itor = entries.begin();
        Ogre::TextureGpuManager::ResourceEntryMap::const_iterator end = entries.end();

        while (itor != end)
        {
            const Ogre::TextureGpuManager::ResourceEntry& entry = itor->second;

            const Ogre::vector<Ogre::TextureGpuListener*>::type& listeners = entry.texture->getListeners();

            bool canBeUnloaded = true;

            Ogre::vector<Ogre::TextureGpuListener*>::type::const_iterator itListener = listeners.begin();
            Ogre::vector<Ogre::TextureGpuListener*>::type::const_iterator enListener = listeners.end();

            while (itListener != enListener)
            {
                // We must use dynamic_cast because we don't know if it's safe to cast
                Ogre::HlmsDatablock* datablock = dynamic_cast<Ogre::HlmsDatablock*>(*itListener);
                if (datablock)
                {
                    canBeUnloaded = false;
                }

                canBeUnloaded &= (*itListener)->shouldStayLoaded(entry.texture);

                ++itListener;
            }

            if (entry.texture->getTextureType() != Ogre::TextureTypes::Type2D || !entry.texture->hasAutomaticBatching() || !entry.texture->isTexture() || entry.texture->isRenderToTexture() || entry.texture->isUav())
            {
                // This is likely a texture internal to us (i.e. a PCC probe)
                // Note that cubemaps loaded from file will also fall here, at
                // least the way I wrote the if logic.
                //
                // You may have to customize this further
                canBeUnloaded = false;
            }

            if (canBeUnloaded)
            {
                entry.texture->scheduleTransitionTo(Ogre::GpuResidency::OnStorage);
            }

            ++itor;
        }
    }

    void Core::initMiscParamsListener(Ogre::NameValuePairList& params)
    {
        // The default parameters may be fine, but they may be not for you.
        // Monitor what's your average and worst case consumption,
        // and then set these parameters accordingly.
        //
        // In particular monitor the output of VaoManager::getMemoryStats
        // to select the proper defaults best suited for your application.
        // A value of 0 bytes is a valid input.

        // Used by GL3+ & Metal
        params["VaoManager::CPU_INACCESSIBLE"] = Ogre::StringConverter::toString(8u * 1024u * 1024u);
        params["VaoManager::CPU_ACCESSIBLE_DEFAULT"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::CPU_ACCESSIBLE_PERSISTENT"] = Ogre::StringConverter::toString(8u * 1024u * 1024u);
        params["VaoManager::CPU_ACCESSIBLE_PERSISTENT_COHERENT"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);

        // Used by D3D11
        params["VaoManager::VERTEX_IMMUTABLE"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::VERTEX_DEFAULT"] = Ogre::StringConverter::toString(8u * 1024u * 1024u);
        params["VaoManager::VERTEX_DYNAMIC"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::INDEX_IMMUTABLE"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::INDEX_DEFAULT"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::INDEX_DYNAMIC"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::SHADER_IMMUTABLE"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::SHADER_DEFAULT"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
        params["VaoManager::SHADER_DYNAMIC"] = Ogre::StringConverter::toString(4u * 1024u * 1024u);
    }

    void Core::minimizeMemory(Ogre::SceneManager* sceneManager)
    {
        setTightMemoryBudget();
        unloadTexturesFromUnusedMaterials();
        unloadUnusedTextures();

        sceneManager->shrinkToFitMemoryPools();

        Ogre::RenderSystem* renderSystem = this->root->getRenderSystem();
        Ogre::VaoManager* vaoManager = renderSystem->getVaoManager();
        vaoManager->cleanupEmptyPools();
    }

    void Core::createCustomTextures(void)
    {
        Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
        Ogre::TextureGpu* tex = textureManager->createTexture("HalftoneVolume", Ogre::GpuPageOutStrategy::SaveToSystemRam, Ogre::TextureFlags::ManualTexture, Ogre::TextureTypes::Type3D);
        tex->setResolution(64u, 64u, 64u);
        tex->setPixelFormat(Ogre::PFG_R8_UNORM);

        {
            tex->_transitionTo(Ogre::GpuResidency::Resident, (Ogre::uint8*)0);
            tex->_setNextResidencyStatus(Ogre::GpuResidency::Resident);
            Ogre::StagingTexture* stagingTexture = textureManager->getStagingTexture(64u, 64u, 64u, 1u, tex->getPixelFormat());
            stagingTexture->startMapRegion();
            Ogre::TextureBox texBox = stagingTexture->mapRegion(64u, 64u, 64u, 1u, tex->getPixelFormat());
            size_t height = tex->getHeight();
            size_t width = tex->getWidth();
            size_t depth = tex->getDepth();

            for (size_t z = 0; z < depth; ++z)
            {
                for (size_t y = 0; y < height; ++y)
                {
                    Ogre::uint8* data = reinterpret_cast<Ogre::uint8*>(texBox.at(0, y, z));
                    for (size_t x = 0; x < width; ++x)
                    {
                        float fx = 32 - (float)x + 0.5f;
                        float fy = 32 - (float)y + 0.5f;
                        float fz = 32 - ((float)z) / 3 + 0.5f;
                        float distanceSquare = fx * fx + fy * fy + fz * fz;
                        data[x] = 0x00;
                        if (distanceSquare < 1024.0f)
                        {
                            data[x] += 0xFF;
                        }
                    }
                }
            }

            stagingTexture->stopMapRegion();
            stagingTexture->upload(texBox, tex, 0, 0, 0, true);
            tex->notifyDataIsReady();

            textureManager->removeStagingTexture(stagingTexture);
            stagingTexture = 0;
        }

        Ogre::Window* renderWindow = Core::getSingletonPtr()->getOgreRenderWindow();

        tex = textureManager->createTexture("DitherTex", Ogre::GpuPageOutStrategy::SaveToSystemRam, Ogre::TextureFlags::ManualTexture, Ogre::TextureTypes::Type2D);
        tex->setResolution(renderWindow->getWidth(), renderWindow->getHeight());
        tex->setPixelFormat(Ogre::PFG_R8_UNORM);

        {
            tex->_transitionTo(Ogre::GpuResidency::Resident, (Ogre::uint8*)0);
            tex->_setNextResidencyStatus(Ogre::GpuResidency::Resident);
            Ogre::StagingTexture* stagingTexture = textureManager->getStagingTexture(tex->getWidth(), tex->getHeight(), tex->getDepth(), tex->getNumSlices(), tex->getPixelFormat());
            stagingTexture->startMapRegion();
            Ogre::TextureBox texBox = stagingTexture->mapRegion(tex->getWidth(), tex->getHeight(), tex->getDepth(), tex->getNumSlices(), tex->getPixelFormat());
            size_t height = tex->getHeight();
            size_t width = tex->getWidth();

            for (size_t y = 0; y < height; ++y)
            {
                Ogre::uint8* data = reinterpret_cast<Ogre::uint8*>(texBox.at(0, y, 0));
                for (size_t x = 0; x < width; ++x)
                {
                    data[x] = Ogre::Math::RangeRandom(64.0, 192);
                }
            }

            stagingTexture->stopMapRegion();
            stagingTexture->upload(texBox, tex, 0, 0, 0, true);
            tex->notifyDataIsReady();

            textureManager->removeStagingTexture(stagingTexture);
            stagingTexture = 0;
        }
    }

    HlmsBaseListenerContainer* Core::getBaseListenerContainer(void) const
    {
        return this->baseListenerContainer;
    }

}; // namespace end
