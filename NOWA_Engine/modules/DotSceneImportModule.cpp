#include "NOWAPrecompiled.h"
#include "DotSceneImportModule.h"
#include "OgreConfigFile.h"
#include "OgreHlmsDatablock.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreHlmsUnlitDatablock.h"
#include "OgreLodConfig.h"
#include "OgreLodStrategyManager.h"
#include "OgreMesh2Serializer.h"
#include "OgreMeshLodGenerator.h"
#include "OgreMeshManager2.h"
#include "OgrePixelCountLodStrategy.h"
#include "OgreSubMesh2.h"
#include "OgreTextureGpu.h"
#include "OgreTextureGpuManager.h"
#include "gameObject/ExitComponent.h"
#include "gameObject/LuaScriptComponent.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/LightDirectionalComponent.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/PhysicsComponent.h"
#include "gameobject/PlanarReflectionComponent.h"
#include "gameobject/PlayerStartComponent.h"
#include "gameobject/TerraComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/WorkspaceModule.h"
#include "utilities/MathHelper.h"
#include "utilities/MyGUIUtilities.h"
#include "utilities/XMLConverter.h"

#include "res/resource.h"

#include "DeployResourceModule.h"
#include "GameProgressModule.h"
#include "OgreNewtModule.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <thread>

namespace
{
    // Attention: Sets AppStateManager::bStall for the duration of the import. While the flag is
    // set, the render thread skips renderOneFrame() and only services the command queue. That
    // turns an enqueueAndWait round trip from a full VSync frame (~16 ms) into microseconds.
    // Without it EVERY round trip waits for the running frame to finish - at roughly a dozen
    // round trips per game object and 100 objects that alone was well over 15 seconds of pure
    // waiting, which is what the [TIMING] measurements showed as 'enqueueWait=15.9'.
    //
    // Attention: bStall is also set and cleared by AppStateManager::internalChangeAppState,
    // internalPushAppState and the shutdown path. The guard therefore writes back the PREVIOUS
    // value instead of a blind false - otherwise an import that happens during a state change
    // would release that state's stall too early.
    //
    // Note on what bStall additionally disables while it is set:
    //   - isSafeToDispatchEvents() returns false, so events queued during the import are only
    //     dispatched afterwards. That is the intended behaviour here.
    //   - The main loop skips renderUpdate() and update(). Irrelevant, because the logic thread
    //     is blocked inside the import anyway and does not turn the loop.
    //   - advanceFrameAndDestroyOld() and updateAllTransforms() do not run, so deferred destroy
    //     commands pile up until the import finishes. Harmless for a load, but worth knowing
    //     when reloading a scene over an existing one.
    //   - No input capture and no MyGUI redraw: the window visibly freezes during the import.
    class SceneLoadingStallGuard
    {
    public:
        // Attention: the two callbacks are the loading indicator's begin/end. They run inside the
        // constructor resp. the destructor, so the indicator is torn down even if parsing throws.
        // Passing nullptr for either is allowed.
        SceneLoadingStallGuard(const std::function<void()>& onBegin, const std::function<void()>& onEnd) : onEnd(onEnd)
        {
            // Attention: This uses GraphicsModule's own suspend flag, NOT
            // AppStateManager::bStall and NOT GameProgressModule::bSceneLoading. Both of those
            // were tried first and neither reliably reached the render loop, so every
            // enqueueAndWait kept waiting for the running renderOneFrame(). The [TIMING-GO]
            // measurements showed this as a flat ~16 ms per round trip - four round trips per
            // game object, 63 ms each, 13 seconds for 100 objects.
            NOWA::GraphicsModule::getInstance()->suspendRendering(true);

            // Attention: AFTER suspendRendering, because beginLoadingIndicator dispatches a render
            // command and the render thread has to be servicing the queue for that to complete.
            if (nullptr != onBegin)
            {
                onBegin();
            }
        }

        ~SceneLoadingStallGuard()
        {
            // Attention: BEFORE suspendRendering(false), so the indicator's widgets and its
            // temporary camera are gone before the normal render loop resumes and starts
            // interpolating and rendering again.
            if (nullptr != this->onEnd)
            {
                this->onEnd();
            }

            NOWA::GraphicsModule::getInstance()->suspendRendering(false);
        }

        SceneLoadingStallGuard(const SceneLoadingStallGuard&) = delete;
        SceneLoadingStallGuard& operator=(const SceneLoadingStallGuard&) = delete;

    private:
        std::function<void()> onEnd;
    };

    // Attention: The 'Static' property is NOT the first property of the userData block. It comes after Object, Id, Category,
    // RenderCategory, TagName and ControlledByClient. So all properties are searched, and the first match wins, which is the
    // game object's own one (component properties are written after it).
    // Returns true if the property exists, the value is written to isStatic.
    bool readStaticFlagFromUserData(rapidxml::xml_node<>* userDataElement, bool& isStatic)
    {
        if (nullptr == userDataElement)
        {
            return false;
        }

        for (rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property"); nullptr != propertyElement; propertyElement = propertyElement->next_sibling("property"))
        {
            if ("Static" == NOWA::XMLConverter::getAttrib(propertyElement, "name"))
            {
                isStatic = NOWA::XMLConverter::getAttribBool(propertyElement, "data", false);
                return true;
            }
        }

        return false;
    }

    // Attention: Why unused textures (e.g. RaptorS.png from the Creatures2 folder) were resident:
    // Ogre loads the textures of a datablock the moment a renderable gets it (HlmsPbs::calculateHashFor -> loadAllTextures).
    // createItem() first gives every SubItem the material name that is stored INSIDE the .mesh file. So the textures of that
    // mesh default material were streamed in, and right after that the scene replaced the datablock with the one from the
    // <subitem datablockName="..."/> entry. The default textures stayed resident for the whole session, and the import also
    // waited for them in waitForStreamingCompletion.
    // This guard switches mAllowTextureResidencyChange off for exactly those mesh default datablocks, which the scene replaces
    // on every SubItem that uses them, for the time of createItem + setDatablock. On destruction the old value is restored.
    // If a suppressed datablock is still linked to any renderable afterwards, its textures are loaded via preload(), so nothing
    // can render with textures that are not resident.
    class MeshDefaultDatablockSuppressor
    {
    public:
        MeshDefaultDatablockSuppressor() = default;

        MeshDefaultDatablockSuppressor(const MeshDefaultDatablockSuppressor&) = delete;
        MeshDefaultDatablockSuppressor& operator=(const MeshDefaultDatablockSuppressor&) = delete;

        ~MeshDefaultDatablockSuppressor()
        {
            for (const auto& entry : this->suppressed)
            {
                entry.first->mAllowTextureResidencyChange = entry.second;
                if (false == entry.first->getLinkedRenderables().empty())
                {
                    entry.first->preload();
                }
            }
        }

        // Mirrors the subitem loop in processItem exactly: empty names are skipped without counting, the loop stops at the first
        // datablock that does not exist or when the scene lists more subitems than the mesh has.
        void suppress(const Ogre::MeshPtr& mesh, rapidxml::xml_node<>* xmlNode, const Ogre::String& meshName)
        {
            if (nullptr == mesh || nullptr == xmlNode)
            {
                return;
            }

            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
            const size_t numSubMeshes = mesh->getNumSubMeshes();

            std::vector<Ogre::HlmsDatablock*> sceneDatablocks;
            for (rapidxml::xml_node<>* pElement = xmlNode->first_node("subitem"); nullptr != pElement; pElement = pElement->next_sibling("subitem"))
            {
                const Ogre::String datablockName = NOWA::XMLConverter::getAttrib(pElement, "datablockName");
                if (true == datablockName.empty())
                {
                    continue;
                }
                if (sceneDatablocks.size() >= numSubMeshes)
                {
                    break;
                }

                Ogre::HlmsDatablock* datablock = hlmsManager->getDatablockNoDefault(datablockName);
                if (nullptr == datablock)
                {
                    break;
                }
                sceneDatablocks.push_back(datablock);
            }

            if (true == sceneDatablocks.empty())
            {
                return;
            }

            // Datablocks that keep their mesh default, because the scene does not replace them on some SubItem, must load normally
            std::set<Ogre::HlmsDatablock*> keptDefaults;
            for (size_t i = sceneDatablocks.size(); i < numSubMeshes; ++i)
            {
                Ogre::HlmsDatablock* defaultDatablock = hlmsManager->getDatablockNoDefault(mesh->getSubMesh(static_cast<unsigned int>(i))->getMaterialName());
                if (nullptr != defaultDatablock)
                {
                    keptDefaults.insert(defaultDatablock);
                }
            }
            for (size_t i = 0; i < sceneDatablocks.size(); ++i)
            {
                keptDefaults.insert(sceneDatablocks[i]);
            }

            for (size_t i = 0; i < sceneDatablocks.size(); ++i)
            {
                const Ogre::String& defaultName = mesh->getSubMesh(static_cast<unsigned int>(i))->getMaterialName();
                Ogre::HlmsDatablock* defaultDatablock = hlmsManager->getDatablockNoDefault(defaultName);
                if (nullptr == defaultDatablock || keptDefaults.end() != keptDefaults.find(defaultDatablock))
                {
                    continue;
                }

                bool alreadySuppressed = false;
                for (const auto& entry : this->suppressed)
                {
                    if (entry.first == defaultDatablock)
                    {
                        alreadySuppressed = true;
                        break;
                    }
                }
                if (true == alreadySuppressed)
                {
                    continue;
                }

                this->suppressed.emplace_back(defaultDatablock, defaultDatablock->mAllowTextureResidencyChange);
                defaultDatablock->mAllowTextureResidencyChange = false;

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Mesh '" + meshName + "' default datablock '" + defaultName + "' is replaced by the scene, its textures are not loaded.");
            }
        }

    private:
        std::vector<std::pair<Ogre::HlmsDatablock*, bool>> suppressed;
    };

    template <typename T, size_t MaxNumTextures> void collectDatablockTextures(Ogre::HlmsDatablock* datablock, std::set<Ogre::TextureGpu*>& usedTextures, std::map<Ogre::TextureGpu*, Ogre::String>& unusedTextures)
    {
        T* derivedDatablock = static_cast<T*>(datablock);
        const bool isUsed = false == datablock->getLinkedRenderables().empty();

        for (size_t texUnit = 0; texUnit < MaxNumTextures; ++texUnit)
        {
            Ogre::TextureGpu* texture = derivedDatablock->getTexture(static_cast<Ogre::uint8>(texUnit));
            if (nullptr == texture)
            {
                continue;
            }

            if (true == isUsed)
            {
                usedTextures.insert(texture);
            }
            else if (unusedTextures.end() == unusedTextures.find(texture))
            {
                unusedTextures[texture] = datablock->getName().getFriendlyText();
            }
        }
    }

    // Attention: Must run on the render thread. Puts every texture back to OnStorage that is only referenced by PBS/Unlit datablocks
    // without any linked renderable: mesh default materials, unused materials of all resource groups and the textures of a scene
    // that was unloaded before. This is safe: as soon as a renderable gets such a datablock again, Ogre loads its textures again
    // (HlmsPbs::calculateHashFor -> loadAllTextures). A texture is kept when any listener is not a datablock (MyGUI, decals,
    // components that use the texture directly) or when it is internal (cubemap, render target, UAV, no automatic batching).
    void unloadTexturesOfUnusedDatablocks(void)
    {
        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();

        std::set<Ogre::TextureGpu*> usedTextures;
        std::map<Ogre::TextureGpu*, Ogre::String> unusedTextures;

        // Attention: HLMS_TOON lies between HLMS_PBS and HLMS_UNLIT, so both types are listed explicitly.
        const Ogre::HlmsTypes hlmsTypes[] = {Ogre::HLMS_PBS, Ogre::HLMS_UNLIT};
        for (const Ogre::HlmsTypes i : hlmsTypes)
        {
            Ogre::Hlms* hlms = hlmsManager->getHlms(i);
            if (nullptr == hlms)
            {
                continue;
            }

            const Ogre::Hlms::HlmsDatablockMap& datablocks = hlms->getDatablockMap();
            for (auto itor = datablocks.begin(); itor != datablocks.end(); ++itor)
            {
                if (Ogre::HLMS_PBS == i)
                {
                    collectDatablockTextures<Ogre::HlmsPbsDatablock, Ogre::NUM_PBSM_TEXTURE_TYPES>(itor->second.datablock, usedTextures, unusedTextures);
                }
                else
                {
                    collectDatablockTextures<Ogre::HlmsUnlitDatablock, Ogre::NUM_UNLIT_TEXTURE_TYPES>(itor->second.datablock, usedTextures, unusedTextures);
                }
            }
        }

        size_t unloadedCount = 0;
        size_t unloadedBytes = 0;

        for (const auto& entry : unusedTextures)
        {
            Ogre::TextureGpu* texture = entry.first;

            if (usedTextures.end() != usedTextures.find(texture))
            {
                continue;
            }

            if (Ogre::GpuResidency::Resident != texture->getResidencyStatus() && Ogre::GpuResidency::Resident != texture->getNextResidencyStatus())
            {
                continue;
            }

            if (texture->getTextureType() != Ogre::TextureTypes::Type2D || false == texture->hasAutomaticBatching() || false == texture->isTexture() || true == texture->isRenderToTexture() || true == texture->isUav())
            {
                continue;
            }

            bool onlyUnusedDatablocks = true;
            for (Ogre::TextureGpuListener* listener : texture->getListeners())
            {
                Ogre::HlmsDatablock* datablock = dynamic_cast<Ogre::HlmsDatablock*>(listener);
                if (nullptr == datablock || false == datablock->getLinkedRenderables().empty())
                {
                    onlyUnusedDatablocks = false;
                    break;
                }
            }

            if (false == onlyUnusedDatablocks)
            {
                continue;
            }

            if (Ogre::GpuResidency::Resident == texture->getResidencyStatus())
            {
                unloadedBytes += texture->getSizeBytes();
            }

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Unloading unused texture '" + texture->getNameStr() + "' (datablock '" + entry.second + "')");

            texture->scheduleTransitionTo(Ogre::GpuResidency::OnStorage);
            ++unloadedCount;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DotSceneImportModule] Unloaded " + Ogre::StringConverter::toString(unloadedCount) + " textures of unused datablocks, about " +
                                                                              Ogre::StringConverter::toString(static_cast<unsigned int>(unloadedBytes / (1024u * 1024u))) + " MB GPU memory freed.");
    }
}

namespace NOWA
{
    DotSceneImportModule::DotSceneImportModule(Ogre::SceneManager* sceneManager) :
        sceneManager(sceneManager),
        ogreNewt(nullptr),
        mainCamera(nullptr),
        pagesCount(0),
        needCollisionRebuild(false),
        forceCreation(false),
        bSceneParsed(false),
        bIsSnapshot(false),
        bNewScene(false),
        mostLeftNearPosition(Ogre::Vector3(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY)),
        mostRightFarPosition(Ogre::Vector3(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY)),
        sunLight(nullptr),
        showLoadingIndicator(false),
        loadingIndicator(nullptr),
        ownedLoadingIndicator(nullptr),
        temporaryLoadingCamera(nullptr)
    {
    }

    DotSceneImportModule::DotSceneImportModule(Ogre::SceneManager* sceneManager, Ogre::Camera* mainCamera, OgreNewt::World* ogreNewt) :
        sceneManager(sceneManager),
        mainCamera(mainCamera),
        ogreNewt(ogreNewt),
        sunLight(nullptr),
        pagesCount(0),
        needCollisionRebuild(false),
        forceCreation(false),
        bSceneParsed(false),
        bIsSnapshot(false),
        bNewScene(false),
        mostLeftNearPosition(Ogre::Vector3(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY)),
        mostRightFarPosition(Ogre::Vector3(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY)),
        showLoadingIndicator(false),
        loadingIndicator(nullptr),
        ownedLoadingIndicator(nullptr),
        temporaryLoadingCamera(nullptr)
    {
        // Add delegates to be called when the corresponding event had fired
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &DotSceneImportModule::parseGameObjectDelegate), EventDataParseGameObject::getStaticEventType());
    }

    DotSceneImportModule::~DotSceneImportModule()
    {
        // Remove delegates
        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &DotSceneImportModule::parseGameObjectDelegate), EventDataParseGameObject::getStaticEventType());
        // Do not destroy here, because scene loader is also used in undo command!!
        // AppStateManager::getSingletonPtr()->getGameObjectController()->destroyContent();
    }

    DotSceneImportModule::DotSceneImportModule(Ogre::SceneManager* sceneManager, const Ogre::String& projectName, const Ogre::String& sceneName, const Ogre::String& resourceGroupName) :
        sceneManager(sceneManager),
        mainCamera(nullptr),
        ogreNewt(nullptr),
        sunLight(nullptr),
        pagesCount(0),
        needCollisionRebuild(false),
        forceCreation(false),
        bSceneParsed(false),
        bIsSnapshot(false),
        bNewScene(false),
        mostLeftNearPosition(Ogre::Vector3(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY)),
        mostRightFarPosition(Ogre::Vector3(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY)),
        showLoadingIndicator(false),
        loadingIndicator(nullptr),
        ownedLoadingIndicator(nullptr),
        temporaryLoadingCamera(nullptr)
    {
        // Remove .scene
        Ogre::String tempSceneName = sceneName;
        size_t found = tempSceneName.find(".scene");
        if (found != std::wstring::npos)
        {
            tempSceneName = tempSceneName.substr(0, tempSceneName.size() - 6);
        }
        this->projectParameter.projectName = projectName;
        this->projectParameter.sceneName = tempSceneName;
        this->resourceGroupName = resourceGroupName;

        if (true == this->resourceGroupName.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Can not load scene, because the groupname is empty.");
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Can not load scene, because the groupname is empty.\n", "NOWA");
        }

        Ogre::String projectPath = Core::getSingletonPtr()->getSectionPath(this->resourceGroupName)[0];

        // Project is always: "Projects/ProjectName/SceneName.scene"
        // E.g.: "Projects/Plattformer/Level1/Level1.scene", "Projects/Plattformer/Level2/Level2.scene", "Projects/Plattformer/Level3/Level3.scene"
        this->scenePath = projectPath + "/" + this->projectParameter.projectName + "/" + this->projectParameter.sceneName + "/" + this->projectParameter.sceneName + ".scene";
    }

    void DotSceneImportModule::parseGameObjectDelegate(EventDataPtr eventData)
    {
        boost::shared_ptr<NOWA::EventDataParseGameObject> castEventData = boost::static_pointer_cast<EventDataParseGameObject>(eventData);

        this->parsedGameObjectIds.clear();
        Ogre::String gameObjectName = castEventData->getGameObjectName();
        unsigned int controlledByClientID = castEventData->getControlledByClientID();

        if (!gameObjectName.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule]: Parse game object from virtual environment for name: " + gameObjectName);
            this->forceCreation = true;
            this->parseGameObject(gameObjectName);
            this->forceCreation = false;
        }
        else if (0 != controlledByClientID)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule]: Parse game objects from virtual environment for controlled client id: " + Ogre::StringConverter::toString(controlledByClientID));
            this->forceCreation = true;
            this->parseGameObjects(controlledByClientID);
            this->forceCreation = false;
        }
    }

    bool DotSceneImportModule::parseGlobalScene(bool crypted)
    {
        rapidxml::xml_document<> XMLDoc;
        rapidxml::xml_node<>* xmlRoot;

        auto sections = Core::getSingletonPtr()->getSectionPath(this->resourceGroupName);
        if (true == sections.empty())
        {
            return false;
        }

        Ogre::String projectPath = sections[0];

        // Attention: bSceneParsed is a member that is ALSO read while the outer scene is still being parsed.
        // internalParseScene() calls this function in the middle of its own run and hands the flag on to
        // GameObjectFactory::createOrSetGameObjectFromXML(). The old code set it to true on entry and hard coded
        // it to false on the normal exit, which switched the flag off underneath the still running outer parse,
        // and left it stuck at true on every early return. It is saved here and restored on every exit path.
        const bool previousSceneParsed = this->bSceneParsed;
        this->bSceneParsed = true;

        // Import global scene, if it does exist

        Ogre::String globalSceneFilePathName;

        if (true == this->savedGameFilePathName.empty())
        {
            globalSceneFilePathName = projectPath + "/" + this->projectParameter.projectName + "/global.scene";
        }
        else
        {
            Ogre::String projectFilePathName = Core::getSingletonPtr()->getProjectFilePathNameFromPath(this->savedGameFilePathName);
            globalSceneFilePathName = projectFilePathName + "/global.scene";
        }

        // Project is always: "Projects/ProjectName/global.scene"
        std::ifstream ifs(globalSceneFilePathName);
        // If it does not exist, then there are no global objects and it does not matter
        if (false == ifs.good())
        {
            this->bSceneParsed = previousSceneParsed;
            return false;
        }
        std::string content((std::istreambuf_iterator<char>(ifs)), (std::istreambuf_iterator<char>()));
        ifs.close();

        // Encrypted content (deployed game, crypted save game) is detected by the content itself
        content = Core::getSingletonPtr()->decryptContent(content);
        content += '\0';

        boost::shared_ptr<EventDataProjectEncoded> eventDataProjectEncoded(new EventDataProjectEncoded(Core::getSingletonPtr()->projectEncoded));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataProjectEncoded);

        try
        {
            XMLDoc.parse<0>(&content[0]);
        }
        catch (rapidxml::parse_error& error)
        {
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Could not parse global scene. Error: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()) + "\n", "NOWA");
        }

        xmlRoot = XMLDoc.first_node("scene");
        if (nullptr == xmlRoot)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Invalid global.scene File. Missing <scene>");
            this->bSceneParsed = previousSceneParsed;
            return false;
        }
        if (XMLConverter::getAttrib(xmlRoot, "formatVersion", "") == "")
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Invalid global.scene File. Missing formatVersion");
            this->bSceneParsed = previousSceneParsed;
            return false;
        }

        // Process the global.scene
        this->processScene(xmlRoot);

        this->bSceneParsed = previousSceneParsed;

        return true;
    }

    bool DotSceneImportModule::parseScene(const Ogre::String& projectName, const Ogre::String& sceneName, const Ogre::String& resourceGroupName, Ogre::Light* sunLight)
    {
        GraphicsModule::getInstance()->clearAllClosures();

        // Note: No crypted flag used, because if its a usual scene and shall be crypted, the whole project and all scene files will be crypted from the outside at once and also decoded at once.
        bool success = true;

        // Remove .scene
        Ogre::String tempSceneName = sceneName;
        size_t found = tempSceneName.find(".scene");
        if (found != std::wstring::npos)
        {
            tempSceneName = tempSceneName.substr(0, tempSceneName.size() - 6);
        }

        this->projectParameter.projectName = projectName;
        this->projectParameter.sceneName = tempSceneName;
        this->resourceGroupName = resourceGroupName;
        this->sunLight = sunLight;
        this->parsedGameObjectIds.clear();

        if (true == this->resourceGroupName.empty())
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Can not load scene, because the groupname is empty.");
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Can not load scene, because the groupname is empty.\n", "NOWA");
        }

        Ogre::String projectPath = Core::getSingletonPtr()->getSectionPath(this->resourceGroupName)[0];

        // Project is always: "Projects/ProjectName/SceneName.scene"
        // E.g.: "Projects/Plattformer/Level1/Level1.scene", "Projects/Plattformer/Level2.scene", "Projects/Plattformer/Level3.scene"
        this->scenePath = projectPath + "/" + this->projectParameter.projectName + "/" + this->projectParameter.sceneName + "/" + this->projectParameter.sceneName + ".scene";

        if (false == std::filesystem::exists(this->scenePath))
        {
            return false;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule]: Begin Parsing scene: '" + this->scenePath + "' for resource group: '" + resourceGroupName + "'");

        return this->internalParseScene(this->scenePath);
    }

    bool DotSceneImportModule::internalParseScene(const Ogre::String& filePathName, bool crypted)
    {
        // Attention: MUST come before anything that uses enqueueAndWait, and the guard has to
        // outlive the whole function - including postInitData(), which dispatches further render
        // commands per game object. See the class comment for what it does and what it disables.
        SceneLoadingStallGuard sceneLoadingStallGuard(
            [this]()
            {
                this->beginLoadingIndicator();
            },
            [this]()
            {
                this->endLoadingIndicator();
            });

        float currentTime = static_cast<Ogre::Real>(Core::getSingletonPtr()->getOgreTimer()->getMilliseconds()) * 0.001f;

        Core::getSingletonPtr()->preLoadSceneTextures(filePathName);
        // Attention: This used to log getMilliseconds() directly, which is the timer's ABSOLUTE
        // value since engine start, not a duration. It now logs the actual elapsed time.
        Ogre::LogManager::getSingleton().logMessage("[DotSceneImportModule] Texture preload: " + Ogre::StringConverter::toString((static_cast<Ogre::Real>(Core::getSingletonPtr()->getOgreTimer()->getMilliseconds()) * 0.001f) - currentTime) +
                                                    " seconds");

        Core::getSingletonPtr()->createFolders(this->scenePath);
        Core::getSingletonPtr()->setCurrentScenePath(this->scenePath);
        this->bSceneParsed = true;

        std::ifstream ifs(filePathName);
        if (false == ifs.good())
        {
            this->bNewScene = true;
            bool success = this->parseGlobalScene(crypted);
            if (true == success)
            {
                this->postInitData();
            }
            this->bNewScene = false;
            return success;
        }

        std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
        ifs.close();

        // Encrypted content (deployed game, crypted save game) is detected by the content itself
        Core::getSingletonPtr()->projectEncoded = Core::getSingletonPtr()->isEncryptedContent(content);
        content = Core::getSingletonPtr()->decryptContent(content);
        content += '\0';

        boost::shared_ptr<EventDataProjectEncoded> eventDataProjectEncoded(new EventDataProjectEncoded(Core::getSingletonPtr()->projectEncoded));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataProjectEncoded);

        rapidxml::xml_document<> XMLDoc;
        rapidxml::xml_node<>* xmlRoot = nullptr;
        try
        {
            XMLDoc.parse<0>(&content[0]);
        }
        catch (rapidxml::parse_error& error)
        {
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Could not parse scene: " + this->projectParameter.sceneName + " error: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()) + "\n",
                "NOWA");
        }

        xmlRoot = XMLDoc.first_node("scene");
        if (nullptr == xmlRoot)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Invalid .scene File. Missing <scene>");
            // Attention: These two early returns used to leave bSceneParsed at true forever, so the module
            // stayed in "currently parsing" state and every later load passed the wrong flag into
            // GameObjectFactory::createOrSetGameObjectFromXML().
            this->bSceneParsed = false;
            return false;
        }
        if (XMLConverter::getAttrib(xmlRoot, "formatVersion", "") == "")
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Invalid .scene File. Missing formatVersion");
            this->bSceneParsed = false;
            return false;
        }

        // Pre-count nodes so the progress bar has a denominator
        size_t totalObjects = 0;
        {
            rapidxml::xml_node<>* nodesElem = xmlRoot->first_node("nodes");
            if (nullptr != nodesElem)
            {
                for (auto* n = nodesElem->first_node("node"); nullptr != n; n = n->next_sibling("node"))
                {
                    ++totalObjects;
                }
            }
        }
        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Scene node count: " + Ogre::StringConverter::toString(totalObjects));

        // Creates MyGUI widgets on the render thread (enqueueAndWait from main thread — safe during game loop)

        this->processScene(xmlRoot);

        if (false == this->projectParameter.ignoreGlobalScene)
        {
            this->parseGlobalScene(crypted);
        }
        else
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                "[DotSceneImportModule] Attention: Scene: '" + this->scenePath + "' uses ignore global scene. If this is desired, then its fine. Else some gameobjects will not be loaded. Keep that in mind!");
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

            // Attention: TextureGpuManager::waitForStreamingCompletion() blocks the render thread until the last texture is resident. OgreAL updates
            // and refills its music stream buffers only in frameStarted on the render thread (8 buffers x 250 ms = 2 s). Returning from Level28 to
            // Level27 this wait took 5.5 s, so the music ran dry and stuttered. Now the streaming is driven by hand and a loading frame is drawn in
            // between (throttled, no-op without loading indicator), which also updates the sounds. waitForStreamingCompletion() afterwards only
            // finishes what is left (download queue, scheduled tasks) and normally returns at once.
            const auto streamingStart = std::chrono::steady_clock::now();
            while (true)
            {
                const bool workerThreadDone = textureManager->_update(true);
                if (true == workerThreadDone && true == textureManager->isDoneStreaming())
                {
                    break;
                }
                NOWA::GraphicsModule::getInstance()->renderLoadingFrameThrottled();
                std::this_thread::yield();
            }
            textureManager->waitForStreamingCompletion();
            const double streamingMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - streamingStart).count();

            const auto postInitStart = std::chrono::steady_clock::now();
            this->postInitData();
            const double postInitMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - postInitStart).count();

            // One line per scene load: splits the former 'waitForStreamingCompletion' wait into texture streaming and postInit of all game objects.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[DotSceneImportModule] Load finish: texture streaming=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(streamingMs)) + "ms postInitData=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(postInitMs)) + "ms");

            // Attention: After postInitData, so datablocks that components assign in postInit count as used.
            // Frees mesh default materials, unused materials and the textures of the previously loaded scene.
            unloadTexturesOfUnusedDatablocks();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::waitForStreamingCompletion");

        this->bSceneParsed = false;
        this->savedGameFilePathName.clear();

        boost::shared_ptr<EventDataSceneParsed> eventDataSceneParsed(new EventDataSceneParsed());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneParsed);

        float dt = (static_cast<Ogre::Real>(Core::getSingletonPtr()->getOgreTimer()->getMilliseconds()) * 0.001f) - currentTime;
        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Parse end scene: " + this->projectParameter.sceneName + " duration: " + Ogre::StringConverter::toString(dt) + " seconds");

        return true;
    }

    bool NOWA::DotSceneImportModule::parseSceneSnapshot(const Ogre::String& projectName, const Ogre::String& sceneName, const Ogre::String& resourceGroupName, const Ogre::String& savedGameFilePathName, bool crypted)
    {
        // If a saved game shall be parsed, the user can say, whether everything is crypted and needs to be decoded.
        bool success = true;
        this->bIsSnapshot = true;
        this->bSceneParsed = true;

        float currentTime = static_cast<Ogre::Real>(Core::getSingletonPtr()->getOgreTimer()->getMilliseconds()) * 0.001f;

        rapidxml::xml_document<> XMLDoc;

        std::ifstream ifs(savedGameFilePathName);
        if (false == ifs.good())
        {
            // Attention: This early return left bSceneParsed and bIsSnapshot at true, so a missing saved game
            // file put the module into a permanently wrong state for every following normal scene load.
            this->bSceneParsed = false;
            this->bIsSnapshot = false;
            success = false;
            return success;
        }

        this->projectParameter.projectName = projectName;
        this->projectParameter.sceneName = sceneName;
        this->resourceGroupName = resourceGroupName;
        this->savedGameFilePathName = savedGameFilePathName;
        this->parsedGameObjectIds.clear();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
            "[DotSceneImportModule]: Begin Parsing scene: '" + this->projectParameter.projectName + "/" + this->projectParameter.sceneName + ".scene' for resource group: '" + resourceGroupName + "'");

        return this->internalParseScene(savedGameFilePathName, crypted);
    }

    void DotSceneImportModule::postInitData()
    {
        auto mainCameraGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(NOWA::GameObjectController::MAIN_CAMERA_ID);
        if (nullptr == mainCameraGameObject && false == this->bNewScene)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Can not load scene, because the MainCamera could not be created! See log for further information.");
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Error: Can not load scene, because the MainCamera could not be created! See log for further information.\n", "NOWA");
        }
        else if (nullptr != mainCameraGameObject)
        {
            mainCameraGameObject->postInit();
            if (nullptr == this->mainCamera && false == this->bNewScene)
            {
                this->mainCamera = NOWA::makeStrongPtr(mainCameraGameObject->getComponent<CameraComponent>())->getCamera();
            }
        }

        auto mainLightGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(NOWA::GameObjectController::MAIN_LIGHT_ID);
        if (nullptr == mainLightGameObject && false == this->bNewScene)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Can not load scene, because the MainLight could not be created! See log for further information.");
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Error: Can not load scene, because the MainLight could not be created! See log for further information.\n", "NOWA");
        }
        else if (nullptr != mainLightGameObject)
        {
            mainLightGameObject->postInit();
            if (nullptr == this->sunLight)
            {
                this->sunLight = NOWA::makeStrongPtr(mainLightGameObject->getComponent<LightDirectionalComponent>())->getOgreLight();
            }
        }

        auto mainGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(NOWA::GameObjectController::MAIN_GAMEOBJECT_ID);
        if (nullptr == mainGameObject && false == this->bNewScene)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[DotSceneImportModule] Error: Can not load scene, because the MainGameObject could not be created. Maybe this is an old scene, which does not have a MainGameObject! See log for further information.");
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Error: Can not load scene, because the MainGameObject could not be created! See log for further information.\n", "NOWA");
        }
        else if (nullptr != mainGameObject)
        {
            mainGameObject->postInit();
        }

        // Stage timing of the post init phase: one log line at the end (Level27 return: 4 s without loading frames after the exit arrival, music starved).
        using StageClock = std::chrono::steady_clock;
        auto stageStart = StageClock::now();
        auto takeStageMs = [&stageStart]() -> double
        {
            const auto now = StageClock::now();
            const double ms = std::chrono::duration<double, std::milli>(now - stageStart).count();
            stageStart = now;
            return ms;
        };

        std::vector<GameObject*> clampGameObjects;

        auto gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();

        // Now that all gameobject's have been fully created, run the post init phase (now all other components are also available for each game object)
        for (auto it = gameObjects->cbegin(); it != gameObjects->cend(); ++it)
        {
            // Attention: postInitData() runs entirely inside ONE render command, so the render
            // thread never returns to the command pump loop while it is running - and that loop is
            // what normally drives the loading indicator. On a scene with many planets this phase
            // alone takes several seconds, during which the indicator visibly froze.
            // We are already ON the render thread here, so we can draw a frame directly. The call
            // throttles itself and is a no-op when no indicator is active.
            NOWA::GraphicsModule::getInstance()->renderLoadingFrameThrottled();

            const auto gameObjectPtr = it->second;
            if (gameObjectPtr->getId() != NOWA::GameObjectController::MAIN_CAMERA_ID && gameObjectPtr->getId() != NOWA::GameObjectController::MAIN_LIGHT_ID && gameObjectPtr->getId() != NOWA::GameObjectController::MAIN_GAMEOBJECT_ID)
            {
                if (false == gameObjectPtr->postInit())
                {
                    AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObjectImmediately(gameObjectPtr->getId());
                }
                else if (true == gameObjectPtr->getClampY())
                {
                    clampGameObjects.emplace_back(gameObjectPtr.get());
                }
            }
        }

        const double gameObjectsPostInitMs = takeStageMs();

        // Placing the player only AFTER every game object has run its post init: previously this happened inside the loop above, so it depended on the
        // (random) unordered_map order, whether the global player had already been post initialized. When the player came after the exit, its own post init
        // (e.g. creating the physics body from the transform of global.scene) undid the placement and the player ended up outside the level (Level3 -> Level2).
        // First all PlayerStartComponents, then the exits, so that the arrival at a requested exit always wins.
        for (auto it = gameObjects->cbegin(); it != gameObjects->cend(); ++it)
        {
            // If there is an player start component, at last call post init, so that that internally a global player uses the transform of the PlayerStartComponent
            auto playerStartCompPtr = NOWA::makeStrongPtr(it->second->getComponent<PlayerStartComponent>());
            if (nullptr != playerStartCompPtr)
            {
                playerStartCompPtr->postInit();
            }
        }

        for (auto it = gameObjects->cbegin(); it != gameObjects->cend(); ++it)
        {
            auto exitCompPtr = NOWA::makeStrongPtr(it->second->getComponent<ExitComponent>());
            if (nullptr != exitCompPtr)
            {
                exitCompPtr->applyArrival();
            }
        }

        const double playerPlacementMs = takeStageMs();
        NOWA::GraphicsModule::getInstance()->renderLoadingFrameThrottled();

        for (const auto& clampGameObject : clampGameObjects)
        {
            if (clampGameObject->getId() != NOWA::GameObjectController::MAIN_CAMERA_ID && clampGameObject->getId() != NOWA::GameObjectController::MAIN_LIGHT_ID && clampGameObject->getId() != NOWA::GameObjectController::MAIN_GAMEOBJECT_ID)
            {
                // If everything is loaded, perform raycast for y clamping for each game object, which has the corresponding attribute activated
                clampGameObject->performRaycastForYClamping();
            }
        }

        const double clampMs = takeStageMs();
        NOWA::GraphicsModule::getInstance()->renderLoadingFrameThrottled();
        const bool recastBuildWasRunning = AppStateManager::getSingletonPtr()->getOgreRecastModule()->isBuildInProgress();
        takeStageMs();

        if (AppStateManager::getSingletonPtr()->getOgreRecastModule()->hasNavigationMeshElements() && true == this->projectParameter.hasRecast)
        {
            // wrong transform values at this early stage
        }
        else
        {
            AppStateManager::getSingletonPtr()->getOgreRecastModule()->destroyContent();
        }

        const double recastDestroyMs = takeStageMs();
        NOWA::GraphicsModule::getInstance()->renderLoadingFrameThrottled();

        // Set the bounds, to have it in core for public access
        Core::getSingletonPtr()->setCurrentSceneBounds(this->mostLeftNearPosition, this->mostRightFarPosition);
        takeStageMs();

        if (false == NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->loadNavigationMesh())
        {
            // No .nav file yet — build from scratch and auto-save.
            // Attention: Not here, but when the scene has been parsed (EventDataSceneParsed, queued after this). Procedural components loaded from the
            // scene (ProceduralPlatformComponent etc.) build their mesh only then. Built here, they were missing in the navigation mesh (Level16: the
            // slide Platform_0 had no navmesh, goal not on navmesh). Registered now, after the postInit of all game objects, so it runs after them.
            NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->buildNavigationMeshWhenSceneParsed();
        }

        const double loadNavMs = takeStageMs();

        // After scene loading, when all initial GameObjects are registered.
        size_t gameObjectCount = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->size();
        if (gameObjectCount > 0)
        {
            AppStateManager::getSingletonPtr()->getGameObjectController()->reserveGameObjectCapacity(gameObjectCount);
        }
        NOWA::GraphicsModule::getInstance()->renderLoadingFrameThrottled();
        takeStageMs();
        Core::getSingletonPtr()->setSettings(this->sceneManager, this->sunLight, NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera(), this->projectParameter, false);
        const double setSettingsMs = takeStageMs();
        NOWA::GraphicsModule::getInstance()->renderLoadingFrameThrottled();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[DotSceneImportModule] postInit stages: gameObjects=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(gameObjectsPostInitMs)) + "ms placement=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(playerPlacementMs)) +
                "ms clamp(" + Ogre::StringConverter::toString(static_cast<unsigned int>(clampGameObjects.size())) + ")=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(clampMs)) +
                "ms recastDestroy(buildRunning=" + Ogre::StringConverter::toString(recastBuildWasRunning) + ")=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(recastDestroyMs)) +
                "ms loadNav=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(loadNavMs)) + "ms setSettings=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(setSettingsMs)) + "ms");
    }

    std::vector<unsigned long> DotSceneImportModule::parseGroup(const Ogre::String& fileName, const Ogre::String& resourceGroupName)
    {
        Ogre::String groupFileName = "Groups/" + fileName;

        this->parsedGameObjectIds.clear();
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule]: Parsing group: " + groupFileName);

        rapidxml::xml_document<> XMLDoc;

        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(groupFileName, resourceGroupName);
        Ogre::String strScene = stream->getAsString();
        std::vector<char> sceneCopy(strScene.begin(), strScene.end());
        sceneCopy.emplace_back('\0');
        try
        {
            XMLDoc.parse<0>(&sceneCopy[0]);
        }
        catch (rapidxml::parse_error& error)
        {
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[DotSceneImportModule] Could not parse group: " + groupFileName + " error: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()) + "\n", "NOWA");
        }

        rapidxml::xml_node<>* pElement;

        pElement = XMLDoc.first_node("resourceLocations");
        if (pElement)
        {
            this->processResourceLocations(pElement);
        }

        pElement = XMLDoc.first_node("nodes");
        if (pElement)
        {
            this->processNodes(pElement);
        }

        // Post init all parsed game objects
        for (size_t i = 0; i < this->parsedGameObjectIds.size(); i++)
        {
            const auto gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->parsedGameObjectIds[i]);
            if (nullptr == gameObjectPtr)
            {
                continue;
            }

            GameObjectComponents* components = gameObjectPtr->getComponents();
            for (auto it = components->begin(); it != components->end(); ++it)
            {
                auto luaScriptCompPtr = boost::dynamic_pointer_cast<LuaScriptComponent>(std::get<COMPONENT>(*it));
                if (nullptr == luaScriptCompPtr)
                {
                    continue;
                }

                // Copy script from Groups folder to current scene folder.
                // The script in Groups now has the correct new IDs (fixed in exportGroup).
                // Only copy if the script does not already exist in the scene folder
                // (prevents overwriting a different game object's script with the same name).
                Ogre::ResourceGroupManager::LocationList resLocationsList = Ogre::ResourceGroupManager::getSingleton().getResourceLocationList(resourceGroupName);

                for (auto rit = resLocationsList.cbegin(); rit != resLocationsList.cend(); ++rit)
                {
                    Ogre::String groupsFilePath = (*rit)->archive->getName() + "/Groups";
                    Ogre::String scriptSourceFilePathName = groupsFilePath + "/" + luaScriptCompPtr->getScriptFile();
                    Ogre::String scriptDestFilePathName;

                    if (!gameObjectPtr->getGlobal())
                    {
                        scriptDestFilePathName = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + Core::getSingletonPtr()->getSceneName() + "/" + luaScriptCompPtr->getScriptFile();
                    }
                    else
                    {
                        scriptDestFilePathName = Core::getSingletonPtr()->getCurrentProjectPath() + "/" + luaScriptCompPtr->getScriptFile();
                    }

                    // Copy only if destination doesn't exist yet
                    std::ifstream destCheck(scriptDestFilePathName, std::ios::in);
                    if (!destCheck.good())
                    {
                        AppStateManager::getSingletonPtr()->getLuaScriptModule()->copyScriptAbsolutePath(scriptSourceFilePathName, scriptDestFilePathName, false, gameObjectPtr->getGlobal());
                    }
                    break;
                }

                luaScriptCompPtr->setComponentCloned(true);

                boost::shared_ptr<EventDataGroupLoaded> eventDataGroupLoaded(new EventDataGroupLoaded(gameObjectPtr->getId()));
                AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGroupLoaded);
            }

            gameObjectPtr->postInit();
        }

        std::vector<unsigned long> tempParsedGameObjectIds = this->parsedGameObjectIds;
        this->parsedGameObjectIds.clear();
        return tempParsedGameObjectIds;
    }

    bool DotSceneImportModule::parseGameObject(const Ogre::String& name)
    {
        // do not show progress in gui because it will crash
        bool success = false;
        // get the xml file from the resourcegroup
        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(this->projectParameter.projectName + "/" + this->projectParameter.sceneName + "/" + this->projectParameter.sceneName + ".scene", this->resourceGroupName);

        char* scene = _strdup(stream->getAsString().c_str());

        rapidxml::xml_document<> XMLDoc;
        // parse the xml document
        XMLDoc.parse<0>(scene);

        // go to the node, at which the scene nodes occur
        rapidxml::xml_node<>* XMLRoot = XMLDoc.first_node("scene");
        rapidxml::xml_node<>* nodesElement = XMLRoot->first_node("nodes");
        rapidxml::xml_node<>* nodeElement = nodesElement->first_node("node");
        // go through all nodes

        while (nodeElement)
        {
            if (nodeElement && name == nodeElement->first_attribute("name")->value())
            {
                // loads the game object internally into the game object controller
                this->processNode(nodeElement);
                success = true;
                break;
            }
            else
            {
                nodeElement = nodeElement->next_sibling("node");
            }
        }

        auto gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromName(name);
        if (nullptr != gameObjectPtr)
        {
            if (!gameObjectPtr->postInit())
            {
                AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObjectImmediately(gameObjectPtr->getId());
            }
        }

        free(scene);
        return success;
    }

    bool DotSceneImportModule::parseGameObjects(unsigned int controlledByClientID)
    {
        // Do not show progress in gui because it will crash
        bool success = false;
        this->parsedGameObjectIds.clear();
        // Get the xml file from the resourcegroup
        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(this->projectParameter.projectName + "/" + this->projectParameter.sceneName + "/" + this->projectParameter.sceneName + ".scene", this->resourceGroupName);

        char* scene = _strdup(stream->getAsString().c_str());

        rapidxml::xml_document<> XMLDoc;
        // Parse the xml document
        XMLDoc.parse<0>(scene);

        // Go to the node, at which the scene nodes occur
        rapidxml::xml_node<>* XMLRoot = XMLDoc.first_node("scene");
        rapidxml::xml_node<>* nodesElement = XMLRoot->first_node("nodes");
        rapidxml::xml_node<>* nodeElement = nodesElement->first_node("node");
        // Go through all nodes

        while (nodeElement)
        {
            // Search for the entity or item
            rapidxml::xml_node<>* entityElement = nodeElement->first_node("entity");
            if (nullptr == entityElement)
            {
                entityElement = nodeElement->first_node("item");
            }
            if (nullptr != entityElement)
            {
                rapidxml::xml_node<>* userDataElement = entityElement->first_node("userData");
                if (userDataElement)
                {
                    rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property");

                    while (propertyElement && propertyElement->first_attribute("name")->value() != Ogre::String("ControlledByClient"))
                    {
                        propertyElement = propertyElement->next_sibling("property");
                    }

                    // If there is no ControlledByClient property, then all property elements had been visited and the element is still null,
                    // so go to the next node
                    if (!propertyElement)
                    {
                        nodeElement = nodeElement->next_sibling("node");
                        continue;
                    }

                    // Check if this game object matches the controlled client id
                    if (static_cast<unsigned int>(XMLConverter::getAttribReal(propertyElement, "data", 0)) == controlledByClientID)
                    {
                        // Loads the game object internally into the game object controller
                        this->processNode(nodeElement);
                        success = true;
                    }
                }
            }
            // Go to the next node
            nodeElement = nodeElement->next_sibling("node");
        }
        free(scene);

        // Now that all gameobject's have been fully created, run the post init phase (now all other components are also available for each game object)
        for (size_t i = 0; i < this->parsedGameObjectIds.size(); i++)
        {
            const auto gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->parsedGameObjectIds[i]);
            if (nullptr != gameObjectPtr)
            {
                if (!gameObjectPtr->postInit())
                {
                    AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObjectImmediately(gameObjectPtr->getId());
                }
            }
        }

        return success;
    }

    std::pair<Ogre::Vector3, Ogre::Vector3> DotSceneImportModule::parseBounds(void)
    {
        // Do not show progress in gui because it will crash
        bool success = false;
        // Get the xml file from the resourcegroup
        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(this->projectParameter.projectName + "/" + this->projectParameter.sceneName + "/" + this->projectParameter.sceneName + ".scene", this->resourceGroupName);

        char* scene = _strdup(stream->getAsString().c_str());

        rapidxml::xml_document<> XMLDoc;
        // Parse the xml document
        XMLDoc.parse<0>(scene);

        // Go to the node, at which the scene nodes occur
        rapidxml::xml_node<>* XMLRoot = XMLDoc.first_node("scene");
        rapidxml::xml_node<>* XMLEnvironment = XMLRoot->first_node("environment");
        rapidxml::xml_node<>* boundsElement = XMLEnvironment->first_node("bounds");

        if (nullptr != boundsElement)
        {
            this->mostLeftNearPosition = XMLConverter::getAttribVector3(boundsElement, "mostLeftNearPosition", Ogre::Vector3(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY));
            this->mostRightFarPosition = XMLConverter::getAttribVector3(boundsElement, "mostRightFarPosition", Ogre::Vector3(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY));
        }
        free(scene);
        return std::make_pair(this->mostLeftNearPosition, this->mostRightFarPosition);
    }

    std::vector<std::pair<Ogre::Vector2, Ogre::String>> DotSceneImportModule::parseExitDirectionsNextScenes(void)
    {
        std::vector<std::pair<Ogre::Vector2, Ogre::String>> exitDirectionsNextScenes;

        bool success = false;
        // Get the xml file from the resourcegroup
        Ogre::DataStreamPtr stream = Ogre::ResourceGroupManager::getSingleton().openResource(this->projectParameter.projectName + "/" + this->projectParameter.sceneName + "/" + this->projectParameter.sceneName + ".scene", this->resourceGroupName);

        char* scene = _strdup(stream->getAsString().c_str());

        rapidxml::xml_document<> XMLDoc;
        // Parse the xml document
        XMLDoc.parse<0>(scene);

        // Go to the node, at which the scene nodes occur
        rapidxml::xml_node<>* XMLRoot = XMLDoc.first_node("scene");
        rapidxml::xml_node<>* nodesElement = XMLRoot->first_node("nodes");
        rapidxml::xml_node<>* nodeElement = nodesElement->first_node("node");
        // Go through all nodes

        while (nodeElement)
        {
            // Search for the entity or item
            rapidxml::xml_node<>* entityElement = nodeElement->first_node("entity");
            if (nullptr == entityElement)
            {
                entityElement = nodeElement->first_node("item");
            }
            if (nullptr != entityElement)
            {
                rapidxml::xml_node<>* userDataElement = entityElement->first_node("userData");
                if (userDataElement)
                {
                    rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property");

                    while (propertyElement && propertyElement->first_attribute("data")->value() != ExitComponent::getStaticClassName())
                    {
                        propertyElement = propertyElement->next_sibling("property");
                    }

                    if (!propertyElement)
                    {
                        nodeElement = nodeElement->next_sibling("node");
                        continue;
                    }

                    std::pair<Ogre::Vector2, Ogre::String> data;
                    bool foundExitDirection = false;
                    bool foundTargetSceneName = false;

                    while (nullptr != propertyElement && (false == foundExitDirection || false == foundTargetSceneName))
                    {
                        if (XMLConverter::getAttrib(propertyElement, "name") == "TargetSceneName")
                        {
                            data.second = XMLConverter::getAttrib(propertyElement, "data");
                            foundTargetSceneName = true;
                        }
                        else if (XMLConverter::getAttrib(propertyElement, "name") == "ExitDirection")
                        {
                            data.first = XMLConverter::getAttribVector2(propertyElement, "data");
                            foundExitDirection = true;
                        }
                        propertyElement = propertyElement->next_sibling("property");
                    }

                    if (true == foundExitDirection && true == foundTargetSceneName)
                    {
                        exitDirectionsNextScenes.emplace_back(data);
                    }
                }
            }
            // Go to the next node
            nodeElement = nodeElement->next_sibling("node");
        }
        free(scene);

        return exitDirectionsNextScenes;
    }

    std::pair<bool, Ogre::Vector3> DotSceneImportModule::parseGameObjectPosition(unsigned long id)
    {
        Ogre::Vector3 gameObjectPosition = Ogre::Vector3::ZERO;
        bool success = false;

        // Attention: read via readSceneFileContent (decodes encrypted scene files) instead of Ogre's resource stream. The former code also
        // compared the property name via 'char* != "Id"' (a pointer comparison, never equal) and read the position from the Id property,
        // so it never found anything.
        std::string content;
        if (false == this->readSceneFileContent(content))
        {
            return std::make_pair(success, gameObjectPosition);
        }

        rapidxml::xml_document<> XMLDoc;
        try
        {
            XMLDoc.parse<0>(&content[0]);
        }
        catch (rapidxml::parse_error& error)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Could not parse scene: '" + this->scenePath + "' for a game object position. Error: " + Ogre::String(error.what()));
            return std::make_pair(success, gameObjectPosition);
        }

        rapidxml::xml_node<>* xmlRoot = XMLDoc.first_node("scene");
        if (nullptr == xmlRoot)
        {
            return std::make_pair(success, gameObjectPosition);
        }
        rapidxml::xml_node<>* nodesElement = xmlRoot->first_node("nodes");
        if (nullptr == nodesElement)
        {
            return std::make_pair(success, gameObjectPosition);
        }

        for (rapidxml::xml_node<>* nodeElement = nodesElement->first_node("node"); nullptr != nodeElement && false == success; nodeElement = nodeElement->next_sibling("node"))
        {
            // Search for the entity or item
            rapidxml::xml_node<>* entityElement = nodeElement->first_node("entity");
            if (nullptr == entityElement)
            {
                entityElement = nodeElement->first_node("item");
            }
            if (nullptr == entityElement)
            {
                continue;
            }

            rapidxml::xml_node<>* userDataElement = entityElement->first_node("userData");
            if (nullptr == userDataElement)
            {
                continue;
            }

            for (rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property"); nullptr != propertyElement; propertyElement = propertyElement->next_sibling("property"))
            {
                if ("Id" != XMLConverter::getAttrib(propertyElement, "name"))
                {
                    continue;
                }

                if (id == XMLConverter::getAttribUnsignedLong(propertyElement, "data"))
                {
                    rapidxml::xml_node<>* positionElement = nodeElement->first_node("position");
                    if (nullptr != positionElement)
                    {
                        gameObjectPosition = XMLConverter::parseVector3(positionElement);
                        success = true;
                    }
                }
                // The first Id property is the game object id - the following ones belong to components.
                break;
            }
        }

        return std::make_pair(success, gameObjectPosition);
    }

    bool DotSceneImportModule::readSceneFileContent(std::string& content) const
    {
        // Same decryption as internalParseScene: a deployed game has encrypted scene files.
        if (false == Core::getSingletonPtr()->readTextFileDecrypted(this->scenePath, content))
        {
            return false;
        }
        content += '\0';
        return true;
    }

    SceneMapInfo DotSceneImportModule::parseSceneMapInfo(void)
    {
        SceneMapInfo sceneMapInfo;
        sceneMapInfo.sceneName = this->projectParameter.sceneName;

        std::string content;
        if (false == this->readSceneFileContent(content))
        {
            return sceneMapInfo;
        }

        rapidxml::xml_document<> XMLDoc;
        try
        {
            XMLDoc.parse<0>(&content[0]);
        }
        catch (rapidxml::parse_error& error)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Could not parse scene: '" + this->scenePath + "' for the mini map. Error: " + Ogre::String(error.what()));
            return sceneMapInfo;
        }

        rapidxml::xml_node<>* xmlRoot = XMLDoc.first_node("scene");
        if (nullptr == xmlRoot)
        {
            return sceneMapInfo;
        }
        sceneMapInfo.valid = true;

        rapidxml::xml_node<>* environmentElement = xmlRoot->first_node("environment");
        if (nullptr != environmentElement)
        {
            rapidxml::xml_node<>* boundsElement = environmentElement->first_node("bounds");
            if (nullptr != boundsElement)
            {
                sceneMapInfo.mostLeftNearPosition = XMLConverter::getAttribVector3(boundsElement, "mostLeftNearPosition", Ogre::Vector3(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY));
                sceneMapInfo.mostRightFarPosition = XMLConverter::getAttribVector3(boundsElement, "mostRightFarPosition", Ogre::Vector3(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY));
                sceneMapInfo.hasBounds = Ogre::Math::POS_INFINITY != sceneMapInfo.mostLeftNearPosition.x && Ogre::Math::NEG_INFINITY != sceneMapInfo.mostRightFarPosition.x;
            }
        }

        rapidxml::xml_node<>* nodesElement = xmlRoot->first_node("nodes");
        if (nullptr == nodesElement)
        {
            return sceneMapInfo;
        }

        // Component properties start with a marker property, e.g. name="ComponentExitComponent" data="ExitComponent".
        const Ogre::String componentMarkerPrefix = "Component";
        const Ogre::String exitComponentMarker = componentMarkerPrefix + ExitComponent::getStaticClassName();
        const Ogre::String playerStartComponentMarker = componentMarkerPrefix + PlayerStartComponent::getStaticClassName();

        for (rapidxml::xml_node<>* nodeElement = nodesElement->first_node("node"); nullptr != nodeElement; nodeElement = nodeElement->next_sibling("node"))
        {
            rapidxml::xml_node<>* entityElement = nodeElement->first_node("entity");
            if (nullptr == entityElement)
            {
                entityElement = nodeElement->first_node("item");
            }
            if (nullptr == entityElement)
            {
                continue;
            }

            rapidxml::xml_node<>* userDataElement = entityElement->first_node("userData");
            if (nullptr == userDataElement)
            {
                continue;
            }

            bool isExit = false;
            bool isPlayerStart = false;
            bool insideExitComponent = false;
            SceneExitInfo exitInfo;

            for (rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property"); nullptr != propertyElement; propertyElement = propertyElement->next_sibling("property"))
            {
                const Ogre::String propertyName = XMLConverter::getAttrib(propertyElement, "name");

                // A new component begins: only the properties up to the next marker belong to the ExitComponent.
                if (0 == propertyName.compare(0, componentMarkerPrefix.size(), componentMarkerPrefix))
                {
                    insideExitComponent = exitComponentMarker == propertyName;
                    if (true == insideExitComponent)
                    {
                        isExit = true;
                    }
                    else if (playerStartComponentMarker == propertyName)
                    {
                        isPlayerStart = true;
                    }
                    continue;
                }

                if (false == insideExitComponent)
                {
                    continue;
                }

                if ("TargetSceneName" == propertyName)
                {
                    exitInfo.targetSceneName = XMLConverter::getAttrib(propertyElement, "data");
                }
                else if ("TargetLocationName" == propertyName)
                {
                    exitInfo.targetLocationName = XMLConverter::getAttrib(propertyElement, "data");
                }
                else if ("ExitDirection" == propertyName)
                {
                    exitInfo.exitDirection = XMLConverter::getAttribVector2(propertyElement, "data");
                }
                else if ("IsSecret" == propertyName)
                {
                    exitInfo.isSecret = XMLConverter::getAttribBool(propertyElement, "data", false);
                }
            }

            Ogre::Vector3 position = Ogre::Vector3::ZERO;
            rapidxml::xml_node<>* positionElement = nodeElement->first_node("position");
            if (nullptr != positionElement)
            {
                position = XMLConverter::parseVector3(positionElement);
            }

            const Ogre::String nodeName = XMLConverter::getAttrib(nodeElement, "name");

            // Bug: only exits and player starts were arrival locations. But the ExitComponent finds its TargetLocationName by the game object name,
            // so any game object can be the arrival point, e.g. Level35_North is a plain node at the top of the drop shaft (one way, no exit back).
            // Not found, the mini map placed the scene only by the exit direction, centred under the exit: Level35 lay half its width (50 m) too far
            // to the right of Level34. Exits and player starts are still the only ones that count as exits below.
            sceneMapInfo.locationPositions[nodeName] = position;

            if (false == isExit && false == isPlayerStart)
            {
                continue;
            }

            if (true == isExit)
            {
                exitInfo.name = nodeName;
                exitInfo.position = position;
                sceneMapInfo.exits.emplace_back(exitInfo);
            }
        }

        return sceneMapInfo;
    }

    void DotSceneImportModule::processScene(rapidxml::xml_node<>* xmlRoot, bool justSetValues)
    {
        bool skip = false;
        // Process the scene parameters
        Ogre::String version = XMLConverter::getAttrib(xmlRoot, "formatVersion", "unknown");
        size_t found = version.find(NOWA_DOT_SCENE_FILEVERSION_STR);
        if (found == Ogre::String::npos)
        {
            Ogre::String message = "This scene has been created with an older version, it may be that some components will not work correctly! Please check the log and especially when using id's of other components!";
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);
            boost::shared_ptr<EventDataFeedback> eventDataFeedback(new EventDataFeedback(false, message));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataFeedback);
        }

        Ogre::String message = "[DotSceneImportModule] Parsing Scene file with version " + version;
        if (xmlRoot->first_attribute("ID"))
        {
            message += ", id " + Ogre::String(xmlRoot->first_attribute("ID")->value());
        }
        if (xmlRoot->first_attribute("sceneManager"))
        {
            message += ", scene manager " + Ogre::String(xmlRoot->first_attribute("sceneManager")->value());
        }
        if (xmlRoot->first_attribute("minOgreVersion"))
        {
            message += ", min. Ogre version " + Ogre::String(xmlRoot->first_attribute("minOgreVersion")->value());
        }
        if (xmlRoot->first_attribute("author"))
        {
            message += ", author " + Ogre::String(xmlRoot->first_attribute("author")->value());
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, message);

        rapidxml::xml_node<>* pElement;

        // Process resource locations (?)
        pElement = xmlRoot->first_node("resourceLocations");
        if (pElement)
        {
            this->processResourceLocations(pElement);
        }

        // Process environment (?)
        pElement = xmlRoot->first_node("environment");
        if (pElement)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, &pElement]()
            {
                this->processEnvironment(pElement);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::processEnvironment");
        }

        // Process OgreNewt
        pElement = xmlRoot->first_node("OgreNewt");
        if (nullptr != pElement)
        {
            this->processOgreNewt(pElement);
        }

        // Process OgreRecast
        pElement = xmlRoot->first_node("OgreRecast");
        if (nullptr != pElement)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, &pElement]()
            {
                this->processOgreRecast(pElement);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::processOgreRecast");
        }

        // Process nodes (?)
        pElement = xmlRoot->first_node("nodes");
        if (nullptr != pElement)
        {
            this->processNodes(pElement, nullptr, justSetValues);
        }
    }

    void DotSceneImportModule::processResourceLocations(rapidxml::xml_node<>* xmlNode)
    {
        rapidxml::xml_node<>* pElement;

        // resourceGroupName, type, path
        std::vector<std::tuple<Ogre::String, Ogre::String, Ogre::String>> missingResourceGroupNamesForScene;

        pElement = xmlNode->first_node("resourceLocation");
        while (pElement)
        {
            Ogre::String usedName = pElement->first_attribute("name")->value();
            Ogre::String usedType = pElement->first_attribute("type")->value();
            Ogre::String usedPath = pElement->first_attribute("path")->value();

            // Get all currently defined resource group names
            auto resourceLocations = Ogre::ResourceGroupManager::getSingleton().getResourceGroups();
            bool foundResourceGroupName = false;
            bool foundResourceGroupPath = false;
            for (const auto& resourceGroupName : resourceLocations)
            {
                if (usedName == resourceGroupName)
                {
                    foundResourceGroupName = true;
                    // here no break, because a resource group may match, but it may have several locations and it could be that a location is missing
                }
                for (const auto& path : Ogre::ResourceGroupManager::getSingleton().getResourceLocationList(resourceGroupName))
                {
                    if (usedPath == path->archive->getName())
                    {
                        foundResourceGroupPath = true;
                        break;
                    }
                }

                if (true == foundResourceGroupPath)
                {
                    break;
                }
            }

            // Check if a resource is not defined in the corresponding cfg file and add it to the missing list, to late-initialize the resource, so that the scene can be loaded properly
            if (false == foundResourceGroupName || false == foundResourceGroupPath)
            {
                missingResourceGroupNamesForScene.emplace_back(usedName, usedType, usedPath);
            }

            pElement = pElement->next_sibling("resourceLocation");
        }

        for (size_t i = 0; i < missingResourceGroupNamesForScene.size(); i++)
        {
            Ogre::ResourceGroupManager::getSingleton().addResourceLocation(std::get<2>(missingResourceGroupNamesForScene[i]), std::get<1>(missingResourceGroupNamesForScene[i]), std::get<0>(missingResourceGroupNamesForScene[i]));

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Warning: The resource group: '" + std::get<0>(missingResourceGroupNamesForScene[i]) + "' or its location: '" +
                                                                                    std::get<2>(missingResourceGroupNamesForScene[i]) +
                                                                                    "' has not been defined. It will now be initialized during level loading progress. "
                                                                                    "This may take some time! Please define the data in the corresponding cfg file, so that all necessary resources are loaded at the starup of the application!");
            Ogre::ResourceGroupManager::getSingleton().initialiseResourceGroup(std::get<0>(missingResourceGroupNamesForScene[i]), false);
        }
    }

    void DotSceneImportModule::processEnvironment(rapidxml::xml_node<>* xmlNode)
    {
        rapidxml::xml_node<>* pElement;
        bool skip = false;

        // Process modules (user data of scene manager) (?)
        pElement = xmlNode->first_node("scenemanager");
        if (pElement)
        {
            Ogre::String name = pElement->first_attribute("name")->value();
            // Scenemanager has no name anymore
        }

        // Colour ambient
        {
            pElement = xmlNode->first_node("ambient");
            if (pElement)
            {
                rapidxml::xml_node<>* subElement = pElement->first_node("ambientLightUpperHemisphere");
                if (subElement)
                {
                    this->projectParameter.ambientLightUpperHemisphere = XMLConverter::parseColour(subElement);
                }
                subElement = pElement->first_node("ambientLightLowerHemisphere");
                if (subElement)
                {
                    this->projectParameter.ambientLightLowerHemisphere = XMLConverter::parseColour(subElement);
                }
                subElement = pElement->first_node("hemisphereDir");
                if (subElement)
                {
                    this->projectParameter.hemisphereDir = XMLConverter::parseVector3(subElement);
                }
                subElement = pElement->first_node("envmapScale");
                if (subElement)
                {
                    this->projectParameter.envmapScale = XMLConverter::getAttribReal(subElement, "envmapScale", 1.0f);
                }
            }
        }

        // Shadows
        {
            pElement = xmlNode->first_node("shadows");
            if (pElement)
            {
                rapidxml::xml_node<>* subElement = pElement->first_node("shadowFarDistance");
                if (subElement)
                {
                    this->projectParameter.shadowFarDistance = XMLConverter::getAttribReal(subElement, "distance", 50.0f);
                }
                subElement = pElement->first_node("shadowDirectionalLightExtrusionDistance");
                if (subElement)
                {
                    this->projectParameter.shadowDirectionalLightExtrusionDistance = XMLConverter::getAttribReal(subElement, "distance", 50.0f);
                }
                subElement = pElement->first_node("shadowDirLightTextureOffset");
                if (subElement)
                {
                    this->projectParameter.shadowDirLightTextureOffset = XMLConverter::getAttribReal(subElement, "offset", 0.0f);
                }
                subElement = pElement->first_node("shadowColor");
                if (subElement)
                {
                    this->projectParameter.shadowColor.r = XMLConverter::getAttribReal(subElement, "r", 0.25f);
                    this->projectParameter.shadowColor.g = XMLConverter::getAttribReal(subElement, "g", 0.25f);
                    this->projectParameter.shadowColor.b = XMLConverter::getAttribReal(subElement, "b", 0.25f);
                }
                subElement = pElement->first_node("shadowQuality");
                if (subElement)
                {
                    this->projectParameter.shadowQualityIndex = XMLConverter::getAttribInt(subElement, "index", 2);
                }
                subElement = pElement->first_node("ambientLightMode");
                if (subElement)
                {
                    this->projectParameter.ambientLightModeIndex = XMLConverter::getAttribInt(subElement, "index", 0);
                }
            }
        }

        // Forward mode
        {
            pElement = xmlNode->first_node("lightFoward");
            if (pElement)
            {
                rapidxml::xml_node<>* subElement = pElement->first_node("forwardMode");
                if (subElement)
                {
                    this->projectParameter.forwardMode = XMLConverter::getAttribInt(subElement, "value", 0);
                }
                subElement = pElement->first_node("lightWidth");
                if (subElement)
                {
                    this->projectParameter.lightWidth = XMLConverter::getAttribInt(subElement, "value", 0);
                }
                subElement = pElement->first_node("lightHeight");
                if (subElement)
                {
                    this->projectParameter.lightHeight = XMLConverter::getAttribInt(subElement, "value", 0);
                }
                subElement = pElement->first_node("numLightSlices");
                if (subElement)
                {
                    this->projectParameter.numLightSlices = XMLConverter::getAttribInt(subElement, "value", 0);
                }
                subElement = pElement->first_node("lightsPerCell");
                if (subElement)
                {
                    this->projectParameter.lightsPerCell = XMLConverter::getAttribInt(subElement, "value", 0);
                }
                subElement = pElement->first_node("decalsPerCell");
                if (subElement)
                {
                    this->projectParameter.decalsPerCell = XMLConverter::getAttribInt(subElement, "value", 0);
                }
                subElement = pElement->first_node("cubemapProbesPerCell");
                if (subElement)
                {
                    this->projectParameter.cubemapProbesPerCell = XMLConverter::getAttribInt(subElement, "value", 0);
                }
                subElement = pElement->first_node("minLightDistance");
                if (subElement)
                {
                    this->projectParameter.minLightDistance = XMLConverter::getAttribReal(subElement, "value", 0.0f);
                }
                subElement = pElement->first_node("maxLightDistance");
                if (subElement)
                {
                    this->projectParameter.maxLightDistance = XMLConverter::getAttribReal(subElement, "value", 500.0f);
                }

                // Setting to scenemanager is done in postInitData setSettings...
            }
            else
            {
                // No forward parameter, set default
                this->projectParameter.forwardMode = 0;
            }
        }

        // Main Parameter
        {
            // Attention: this->projectParameter is a member and survives from one loaded scene to the next.
            // Both values below used to be assigned ONLY when their XML node was present, so a scene without
            // a <mainParameter> block silently inherited the value of the PREVIOUSLY loaded scene. In practice:
            // load Menu.scene (ignoreGlobalScene = true), then load Level1.scene (no mainParameter block) and
            // Level1 still ignored global.scene and lost every global game object - and, because the editor
            // then also believes the current scene ignores the global scene, a following save can wipe
            // global.scene. The defaults are therefore restored first, exactly like the forwardMode block
            // above already does.
            this->projectParameter.ignoreGlobalScene = false;
            this->projectParameter.renderDistance = Core::getSingletonPtr()->getGlobalRenderDistance();

            pElement = xmlNode->first_node("mainParameter");
            if (pElement)
            {
                rapidxml::xml_node<>* subElement = pElement->first_node("ignoreGlobalScene");
                if (subElement)
                {
                    this->projectParameter.ignoreGlobalScene = XMLConverter::getAttribBool(subElement, "value");
                }

                subElement = pElement->first_node("renderDistance");
                if (subElement)
                {
                    // Attention: This read an attribute called "renderDistance" from a node that is itself named
                    // <renderDistance>, while every other node in this file carries its payload in a "value"
                    // attribute. The lookup therefore never matched and the per scene render distance silently
                    // fell back to the global default. "value" is read first now, and the old attribute name is
                    // still accepted as a fallback so existing scene files keep working.
                    this->projectParameter.renderDistance = XMLConverter::getAttribReal(subElement, "value", XMLConverter::getAttribReal(subElement, "renderDistance", Core::getSingletonPtr()->getGlobalRenderDistance()));
                }
            }
        }

        pElement = xmlNode->first_node("bounds");
        if (nullptr != pElement)
        {
            this->mostLeftNearPosition = XMLConverter::getAttribVector3(pElement, "mostLeftNearPosition", Ogre::Vector3(Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY, Ogre::Math::POS_INFINITY));
            this->mostRightFarPosition = XMLConverter::getAttribVector3(pElement, "mostRightFarPosition", Ogre::Vector3(Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY, Ogre::Math::NEG_INFINITY));
        }
    }

    void DotSceneImportModule::processOgreNewt(rapidxml::xml_node<>* xmlNode)
    {
        this->projectParameter.hasPhysics = true;
        // Process attributes
        this->projectParameter.solverModel = XMLConverter::getAttribInt(xmlNode, "solverModel", 1);
        // Friction model is no more used in ogre
        this->projectParameter.solverForSingleIsland = XMLConverter::getAttribInt(xmlNode, "multithreadSolverOnSingleIsland", 1);
        this->projectParameter.broadPhaseAlgorithm = XMLConverter::getAttribInt(xmlNode, "broadPhaseAlgorithm", 0);
        this->projectParameter.physicsThreadCount = XMLConverter::getAttribInt(xmlNode, "threadCount", 1);
        this->projectParameter.linearDamping = XMLConverter::getAttribReal(xmlNode, "defaultLinearDamping", 0.1f);
        this->projectParameter.gravity = Ogre::Vector3(0.0f, -19.8f, 0.0f);
        this->projectParameter.angularDamping = Ogre::Vector3(0.01f, 0.01f, 0.01f);
        rapidxml::xml_node<>* pElement;
        pElement = xmlNode->first_node("defaultAngularDamping");
        if (nullptr != pElement)
        {
            this->projectParameter.angularDamping = XMLConverter::parseVector3(pElement);
        }

        pElement = xmlNode->first_node("globalGravity");
        if (nullptr != pElement)
        {
            this->projectParameter.gravity = XMLConverter::parseVector3(pElement);
        }

        AppStateManager::getSingletonPtr()->getOgreNewtModule()->setGlobalGravity(this->projectParameter.gravity);
        this->ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->createPhysics(AppStateManager::getSingletonPtr()->getCurrentAppStateName() + "_world", this->projectParameter.solverModel, this->projectParameter.broadPhaseAlgorithm,
            this->projectParameter.solverForSingleIsland, this->projectParameter.physicsThreadCount, this->projectParameter.linearDamping, this->projectParameter.angularDamping);
    }

    void DotSceneImportModule::processOgreRecast(rapidxml::xml_node<>* xmlNode)
    {
        if (nullptr != xmlNode)
        {
            this->projectParameter.hasRecast = true;

            this->projectParameter.cellSize = XMLConverter::getAttribReal(xmlNode, "CellSize", 0.6f);
            this->projectParameter.cellHeight = XMLConverter::getAttribReal(xmlNode, "CellHeight", 0.2f);
            this->projectParameter.agentMaxSlope = XMLConverter::getAttribReal(xmlNode, "AgentMaxSlope", 45);
            this->projectParameter.agentMaxClimb = XMLConverter::getAttribReal(xmlNode, "AgentMaxClimb", 2.5);
            this->projectParameter.agentHeight = XMLConverter::getAttribReal(xmlNode, "AgentHeight", 1);
            this->projectParameter.agentRadius = XMLConverter::getAttribReal(xmlNode, "AgentRadius", 0.8f);
            this->projectParameter.edgeMaxLen = XMLConverter::getAttribReal(xmlNode, "EdgeMaxLen", 12);
            this->projectParameter.edgeMaxError = XMLConverter::getAttribReal(xmlNode, "EdgeMaxError", 1.3f);
            this->projectParameter.regionMinSize = XMLConverter::getAttribReal(xmlNode, "RegionMinSize", 50);
            this->projectParameter.regionMergeSize = XMLConverter::getAttribReal(xmlNode, "RegionMergeSize", 20);
            this->projectParameter.vertsPerPoly = XMLConverter::getAttribInt(xmlNode, "VertsPerPoly", 5);
            this->projectParameter.detailSampleDist = XMLConverter::getAttribReal(xmlNode, "DetailSampleDist", 6);
            this->projectParameter.detailSampleMaxError = XMLConverter::getAttribReal(xmlNode, "DetailSampleMaxError", 1);
            this->projectParameter.keepInterResults = XMLConverter::getAttribBool(xmlNode, "KeepInterResults", false);

            OgreRecastConfigParams params;
            params.setCellSize(this->projectParameter.cellSize);
            params.setCellHeight(this->projectParameter.cellHeight);
            params.setAgentMaxSlope(this->projectParameter.agentMaxSlope);
            params.setAgentMaxClimb(this->projectParameter.agentMaxClimb);
            params.setAgentHeight(this->projectParameter.agentHeight);
            params.setAgentRadius(this->projectParameter.agentRadius);
            params.setEdgeMaxLen(this->projectParameter.edgeMaxLen);
            params.setEdgeMaxError(this->projectParameter.edgeMaxError);
            params.setRegionMinSize(this->projectParameter.regionMinSize);
            params.setRegionMergeSize(this->projectParameter.regionMergeSize);
            params.setVertsPerPoly(this->projectParameter.vertsPerPoly);
            params.setDetailSampleDist(this->projectParameter.detailSampleDist);
            params.setDetailSampleMaxError(this->projectParameter.detailSampleMaxError);
            params.setKeepInterResults(this->projectParameter.keepInterResults);

            rapidxml::xml_node<>* pElement;
            pElement = xmlNode->first_node("PointExtends");
            this->projectParameter.pointExtends = XMLConverter::parseVector3(pElement);

            // Jump and drop links for side scrollers. Must be set before createOgreRecast, because the tile size depends on the jump distance.
            this->projectParameter.jumpLinks = XMLConverter::getAttribBool(xmlNode, "JumpLinks", false);
            this->projectParameter.jumpUp = XMLConverter::getAttribReal(xmlNode, "JumpUp", 4.5f);
            this->projectParameter.jumpDrop = XMLConverter::getAttribReal(xmlNode, "JumpDrop", 12.0f);
            this->projectParameter.jumpDistance = XMLConverter::getAttribReal(xmlNode, "JumpDistance", 6.0f);
            this->projectParameter.lane = XMLConverter::getAttribBool(xmlNode, "Lane", false);
            this->projectParameter.laneZ = XMLConverter::getAttribReal(xmlNode, "LaneZ", 0.0f);
            AppStateManager::getSingletonPtr()->getOgreRecastModule()->setJumpLinkParameters(this->projectParameter.jumpLinks, this->projectParameter.jumpUp, this->projectParameter.jumpDrop, this->projectParameter.jumpDistance);
            AppStateManager::getSingletonPtr()->getOgreRecastModule()->setLaneParameters(this->projectParameter.lane, this->projectParameter.laneZ);

            AppStateManager::getSingletonPtr()->getOgreRecastModule()->createOgreRecast(this->sceneManager, params, this->projectParameter.pointExtends);
        }
    }

    void DotSceneImportModule::processNodes(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Parse nodes");
        float currentTime = static_cast<Ogre::Real>(Core::getSingletonPtr()->getOgreTimer()->getMilliseconds()) * 0.001f;

        rapidxml::xml_node<>* pElement;

        // Process node (*)
        pElement = xmlNode->first_node("node");
        while (pElement)
        {
            this->processNode(pElement, parent, justSetValues);
            pElement = pElement->next_sibling("node");
        }

        if (false == this->missingGameObjectIds.empty())
        {
            for (size_t i = 0; i < this->missingGameObjectIds.size(); i++)
            {
                // If its just for snapshot values but the game object was destroyed during simulation, post init must be called at last!

                // Now that the gameobject has been fully created, run the post init phase
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->missingGameObjectIds[i]);
                if (nullptr == gameObjectPtr)
                {
                    Ogre::String message =
                        "[DotSceneImportModule] Cannot undo deletion of game object id: " + Ogre::StringConverter::toString(this->missingGameObjectIds[i]) + " because somehow the game object has not been snapshotted as the simulation mode started.";
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);
                    throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, message + "\n", "NOWA");
                }
                if (false == gameObjectPtr->postInit())
                {
                    AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObjectImmediately(gameObjectPtr->getId());
                }
            }
        }

        this->missingGameObjectIds.clear();

        float dt = (static_cast<Ogre::Real>(Core::getSingletonPtr()->getOgreTimer()->getMilliseconds()) * 0.001f) - currentTime;
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Parse end nodes duration: " + Ogre::StringConverter::toString(dt) + " seconds.");
    }

    void DotSceneImportModule::processNode(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues)
    {
        Ogre::String nodeName = XMLConverter::getAttrib(xmlNode, "name", "unknown");
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Processing node: " + nodeName);

        Ogre::String name = XMLConverter::getAttrib(xmlNode, "name");

        Ogre::SceneNode* pNode = nullptr;
        bool foundNode = false;

        // Snapshot is loaded, scene nodes should exist already, find the node
        if (false == name.empty() && true == this->bIsSnapshot)
        {
            // Damn it, scene node names are not unique!
            const auto nodesList = this->sceneManager->findSceneNodes(name);
            if (false == nodesList.empty())
            {
                if (1 == nodesList.size())
                {
                    pNode = nodesList[0];
                    foundNode = true;
                }
                else
                {
                    for (size_t i = 0; i < nodesList.size(); i++)
                    {
                        Ogre::Node* node = nodesList[i];
                        if (nullptr == node)
                        {
                            continue;
                        }

                        const Ogre::Any& userAny = node->getUserObjectBindings().getUserAny();
                        if (userAny.isEmpty())
                        {
                            continue;
                        }

                        GameObject* gameObject = nullptr;
                        try
                        {
                            gameObject = Ogre::any_cast<GameObject*>(userAny);
                        }
                        catch (Ogre::Exception&)
                        {
                            continue;
                        }

                        if (gameObject->getName() == name)
                        {
                            pNode = nodesList[i];
                            foundNode = true;
                            break;
                        }
                    }
                }
            }
        }

        if (false == foundNode && false == name.empty())
        {
            // Must not set values, because node does not exist and game object does also not exist and must be created!
            justSetValues = false;
        }

        // Attention: The transform is parsed HERE, on the calling thread, and only the Ogre calls
        // go into the command. The former version issued four separate enqueueAndWait calls per node
        // (create, position, rotation, scale), i.e. four full blocking round trips to the render
        // thread for work that takes microseconds. With 100 nodes that alone was 400 round trips.
        const bool hasPosition = (nullptr != xmlNode->first_node("position"));
        const bool hasRotation = (nullptr != xmlNode->first_node("rotation"));
        const bool hasScale = (nullptr != xmlNode->first_node("scale"));

        const Ogre::Vector3 position = hasPosition ? XMLConverter::parseVector3(xmlNode->first_node("position")) : Ogre::Vector3::ZERO;
        const Ogre::Quaternion orientation = hasRotation ? XMLConverter::parseQuaternion(xmlNode->first_node("rotation")) : Ogre::Quaternion::IDENTITY;
        const Ogre::Vector3 scale = hasScale ? XMLConverter::parseVector3(xmlNode->first_node("scale")) : Ogre::Vector3::UNIT_SCALE;

        // Attention: pNode is captured by reference on purpose - the command writes the created node
        // back into this stack frame. That is ONLY safe as long as enqueueAndWait really blocks until
        // the command ran. See the note on the timeout path in GraphicsModule::enqueueAndWait: a
        // version that gives up on a live render thread turns this into a use-after-free.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, parent, name, foundNode, hasPosition, hasRotation, hasScale, position, orientation, scale, &pNode]()
        {
            if (false == foundNode)
            {
                pNode = (nullptr != parent) ? parent->createChildSceneNode(Ogre::SCENE_STATIC) : this->sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_STATIC);

                if (false == name.empty())
                {
                    pNode->setName(name);
                }
            }

            if (nullptr == pNode)
            {
                return;
            }

            if (true == hasPosition)
            {
                pNode->setPosition(position);
            }
            if (true == hasRotation)
            {
                pNode->setOrientation(orientation);
            }
            if (true == hasScale)
            {
                pNode->setScale(scale);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::processNode");

        if (nullptr == pNode)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Error: Could not create scene node for: " + nodeName);
            return;
        }

        // Attention: the snapshot restore (stopping the simulation, see SnapshotGameObjectsCommand::resetGameObjects) only set the SCENE NODE above.
        // The physics body and the transform buffer of GraphicsModule kept the last position. Before, EditorManager::stopSimulation had already put
        // body and buffer to the transform of its own LAST startSimulation. After a scene change while simulating that is the moment the new scene
        // was loaded, so the global game objects (player, weapon) stood at the arrival point of the new level there. The body won (the next body
        // update writes the node from it), saving any scene wrote that runtime position into global.scene (player at 1.35 / 36.33 and the like in
        // almost every commit). Local game objects were not affected, because both transforms were the same for them.
        // So for a found node of a dynamic body the snapshot transform is now also set to the body and to all buffers (like the editor undo does).
        // Only while not simulating: a saved game is parsed in snapshot mode too, there the bodies are left alone as before.
        if (true == this->bIsSnapshot && true == foundNode && true == justSetValues && (true == hasPosition || true == hasRotation) && false == AppStateManager::getSingletonPtr()->getGameObjectController()->getIsSimulating())
        {
            GameObject* snapshotGameObject = nullptr;
            const Ogre::Any& snapshotUserAny = pNode->getUserObjectBindings().getUserAny();
            if (false == snapshotUserAny.isEmpty())
            {
                try
                {
                    snapshotGameObject = Ogre::any_cast<GameObject*>(snapshotUserAny);
                }
                catch (Ogre::Exception&)
                {
                    snapshotGameObject = nullptr;
                }
            }

            if (nullptr != snapshotGameObject)
            {
                auto physicsActiveCompPtr = NOWA::makeStrongPtr(snapshotGameObject->getComponent<PhysicsActiveComponent>());
                if (nullptr != physicsActiveCompPtr && nullptr != physicsActiveCompPtr->getBody())
                {
                    const Ogre::Vector3 bodyPosition = (true == hasPosition) ? position : physicsActiveCompPtr->getPosition();
                    const Ogre::Quaternion bodyOrientation = (true == hasRotation) ? orientation : physicsActiveCompPtr->getOrientation();

                    physicsActiveCompPtr->getBody()->setVelocity(Ogre::Vector3::ZERO);
                    physicsActiveCompPtr->getBody()->setOmega(Ogre::Vector3::ZERO);
                    physicsActiveCompPtr->setPositionOrientation(bodyPosition, bodyOrientation);

                    Ogre::SceneNode* snapshotNode = pNode;
                    NOWA::GraphicsModule::RenderCommand teleportCommand = [snapshotNode, bodyPosition, bodyOrientation]()
                    {
                        snapshotNode->setPosition(bodyPosition);
                        snapshotNode->setOrientation(bodyOrientation);
                        NOWA::GraphicsModule::getInstance()->teleportNodePosition(snapshotNode, bodyPosition, false);
                        NOWA::GraphicsModule::getInstance()->teleportNodeOrientation(snapshotNode, bodyOrientation);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(teleportCommand), "DotSceneImportModule::processNode snapshot body");

                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImportModule] Snapshot restore: body of '" + nodeName + "' set to: " + Ogre::StringConverter::toString(bodyPosition));
                }
            }
        }

        rapidxml::xml_node<>* pElement;

        // Process node (*)
        pElement = xmlNode->first_node("node");
        while (pElement)
        {
            this->processNode(pElement, pNode, justSetValues);
            pElement = pElement->next_sibling("node");
        }

        // Process item (*)
        pElement = xmlNode->first_node("item");
        while (pElement)
        {
            this->processItem(pElement, pNode, justSetValues);
            pElement = pElement->next_sibling("item");
        }

        // Process terra (*)
        pElement = xmlNode->first_node("terra");
        while (pElement)
        {
            this->processTerra(pElement, pNode, justSetValues);
            pElement = pElement->next_sibling("terra");
        }

        // Process ocean (*)
        pElement = xmlNode->first_node("ocean");
        while (pElement)
        {
            this->processOcean(pElement, pNode, justSetValues);
            pElement = pElement->next_sibling("ocean");
        }

        // Process plane (*)
        pElement = xmlNode->first_node("plane");
        while (pElement)
        {
            this->processPlane(pElement, pNode, justSetValues);
            pElement = pElement->next_sibling("plane");
        }
    }

    void NOWA::DotSceneImportModule::setMissingGameObjectIds(const std::vector<unsigned long>& missingGameObjectIds)
    {
        this->missingGameObjectIds = missingGameObjectIds;
    }

    void DotSceneImportModule::findGameObjectId(rapidxml::xml_node<>*& propertyElement, unsigned long& missingGameObjectId)
    {
        if (nullptr != propertyElement)
        {
            bool found = false;
            do
            {
                Ogre::String attrib = XMLConverter::getAttrib(propertyElement, "name");
                if (propertyElement && attrib == "Id")
                {
                    unsigned long tempMissingGameObjectId = XMLConverter::getAttribUnsignedLong(propertyElement, "data");

                    for (size_t i = 0; i < this->missingGameObjectIds.size(); i++)
                    {
                        if (tempMissingGameObjectId == this->missingGameObjectIds[i])
                        {
                            missingGameObjectId = tempMissingGameObjectId;
                            found = true;
                        }
                        if (true == found)
                        {
                            break;
                        }
                    }
                    if (true == found)
                    {
                        break;
                    }
                }
                propertyElement = propertyElement->next_sibling("property");

            } while (nullptr != propertyElement && false == found);
        }
    }

    void DotSceneImportModule::processItem(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues)
    {
        // Process attributes
        Ogre::String name = XMLConverter::getAttrib(xmlNode, "name");
        Ogre::String id = XMLConverter::getAttrib(xmlNode, "id");
        Ogre::String meshFile = XMLConverter::getAttrib(xmlNode, "meshFile");
        bool castShadows = XMLConverter::getAttribBool(xmlNode, "castShadows", true);
        bool visible = XMLConverter::getAttribBool(xmlNode, "visible", true);
        Ogre::Real lodDistance = XMLConverter::getAttribReal(xmlNode, "lodDistance", 0.0f);

        bool isProceduralMesh = (meshFile == "Procedural.mesh");
        Ogre::String tempMeshFile = meshFile;

        if (Ogre::String::npos != tempMeshFile.find("Plane"))
        {
            tempMeshFile = "Missing.mesh";
        }

        Ogre::Item* item = nullptr;

        unsigned long missingGameObjectId = 0;
        if (true == justSetValues && false == this->missingGameObjectIds.empty())
        {
            rapidxml::xml_node<>* propertyElement = xmlNode->first_node("property");
            findGameObjectId(propertyElement, missingGameObjectId);
        }

        // Only load mesh if it's NOT procedural
        if (false == isProceduralMesh)
        {
            // Attention: parsed here on the calling thread and captured by value. The static flag decides in which of Ogre's
            // memory managers the item is created, so it must be known BEFORE createItem.
            bool isStatic = false;
            const bool hasStaticProperty = readStaticFlagFromUserData(xmlNode->first_node("userData"), isStatic);

            GraphicsModule::RenderCommand renderCommand = [this, &item, justSetValues, xmlNode, parent, missingGameObjectId, meshFile, tempMeshFile, name, castShadows, visible, isStatic, hasStaticProperty]()
            {
                // Attention: Lives until the end of this render command, so the mesh default datablocks stay suppressed
                // during createItem AND the setDatablock loop below. See MeshDefaultDatablockSuppressor.
                MeshDefaultDatablockSuppressor meshDefaultDatablockSuppressor;

                if (false == justSetValues || missingGameObjectId != 0)
                {
                    Ogre::MeshPtr v2Mesh = this->loadMeshV2Optimized(tempMeshFile, name, meshFile);

                    if (!v2Mesh)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Failed to load mesh: " + tempMeshFile);
                        return;
                    }

                    meshDefaultDatablockSuppressor.suppress(v2Mesh, xmlNode, tempMeshFile);

                    item = this->sceneManager->createItem(v2Mesh, true == isStatic ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);
                    item->setName(name);
                    item->setCastShadows(castShadows);

                    if (true == hasStaticProperty)
                    {
                        parent->setStatic(isStatic);
                    }

                    parent->attachObject(item);
                    item->setVisible(visible);
                }
                else
                {
                    // Reuse the already attached item when updating an existing GameObject.
                    Ogre::MovableObject* movableObject = parent->getAttachedObject(0);
                    item = dynamic_cast<Ogre::Item*>(movableObject);
                    if (nullptr != item)
                    {
                        item->setCastShadows(castShadows);
                        item->setVisible(visible);
                    }
                }

                // Set datablocks
                if (false == justSetValues || missingGameObjectId != 0)
                {
                    if (nullptr == item)
                    {
                        return;
                    }

                    rapidxml::xml_node<>* pElement = xmlNode->first_node("subitem");
                    size_t subItemIndexCount = 0;

                    while (nullptr != pElement)
                    {
                        Ogre::String materialFile = XMLConverter::getAttrib(pElement, "datablockName");
                        if (false == materialFile.empty())
                        {
                            if (subItemIndexCount >= item->getNumSubItems())
                            {
                                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Warning: Scene lists more subitems than mesh '" + tempMeshFile + "' has, for game object: " + name);
                                break;
                            }

                            Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
                            Ogre::HlmsDatablock* block = hlmsManager->getDatablockNoDefault(materialFile);

                            if (nullptr != block)
                            {
                                item->getSubItem(subItemIndexCount)->setDatablock(block);
                            }
                            else
                            {
                                break;
                            }

                            subItemIndexCount++;
                        }
                        pElement = pElement->next_sibling("subitem");
                    }
                }
            };

            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::processItem");
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImport] Skipping procedural mesh for: " + name);
        }

        // Create GameObject
        rapidxml::xml_node<>* pElement = xmlNode->first_node("userData");
        if (nullptr != pElement)
        {
            GameObjectPtr gameObjectPtr = nullptr;
            if (false == justSetValues || missingGameObjectId != 0)
            {
                gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(pElement, this->sceneManager, parent, item, NOWA::ITEM, this->scenePath, this->forceCreation, this->bSceneParsed);
            }
            else
            {
                bool foundId = false;
                rapidxml::xml_node<>* propertyElement = pElement->first_node("property");

                if (nullptr != propertyElement)
                {
                    do
                    {
                        Ogre::String attrib = XMLConverter::getAttrib(propertyElement, "name");
                        if (nullptr != propertyElement && attrib == "Id")
                        {
                            unsigned long existingGameObjectId = XMLConverter::getAttribUnsignedLong(propertyElement, "data");
                            GameObjectPtr existingGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(existingGameObjectId);

                            if (nullptr == existingGameObjectPtr)
                            {
                                break;
                            }

                            gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(pElement, this->sceneManager, parent, item, NOWA::ITEM, this->scenePath, this->forceCreation, this->bSceneParsed, existingGameObjectPtr);
                            foundId = true;
                        }
                        else
                        {
                            propertyElement = propertyElement->next_sibling("property");
                        }
                    } while (nullptr != propertyElement && false == foundId);
                }
            }

            if (nullptr != gameObjectPtr)
            {
                gameObjectPtr->setOriginalMeshNameOnLoadFailure(meshFile);
                this->parsedGameObjectIds.emplace_back(gameObjectPtr->getId());

                // Attention: THE FIX. For a procedural mesh no item exists at this point, so the GameObject constructor could not
                // read castShadows from a movable object and left its variant at the default 'true'. The scene file value would be
                // lost. It is applied here; the procedural component reads it back in postInit when it builds its item.
                // For normal items the item already has this value, so setCastShadows returns early.
                gameObjectPtr->setCastShadows(castShadows);

                if ("SunLight" == gameObjectPtr->getSceneNode()->getName())
                {
                    this->sunLight = NOWA::makeStrongPtr(gameObjectPtr->getComponent<LightDirectionalComponent>())->getOgreLight();
                }
            }
        }
    }

    void DotSceneImportModule::processTerra(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues)
    {
        // Process attributes
        Ogre::String name = XMLConverter::getAttrib(xmlNode, "name");
        Ogre::String id = XMLConverter::getAttrib(xmlNode, "id");

        bool castShadows = false; // Shadows must not be casted for terra, else ugly crash shader cache is created
        bool visible = XMLConverter::getAttribBool(xmlNode, "visible", true);

        parent->setStatic(true);

        unsigned long missingGameObjectId = 0;
        if (true == justSetValues && false == this->missingGameObjectIds.empty())
        {
            rapidxml::xml_node<>* userDataElement = xmlNode->first_node("userData");
            if (userDataElement)
            {
                rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property");
                this->findGameObjectId(propertyElement, missingGameObjectId);
            }
        }

        GameObjectPtr gameObjectPtr = nullptr;

        // Check if the entity element has user data, for game object creation
        rapidxml::xml_node<>* pElement = xmlNode->first_node("userData");

        // Maybe create, if its an already missing game object id
        if (false == justSetValues || missingGameObjectId != 0)
        {
            if (pElement)
            {
                gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(pElement, this->sceneManager, parent, nullptr, NOWA::TERRA, this->scenePath, this->forceCreation, false);

                if (nullptr != gameObjectPtr)
                {
                    this->parsedGameObjectIds.emplace_back(gameObjectPtr->getId());
                }
            }
        }
        else
        {
            bool foundId = false;
            if (pElement)
            {
                rapidxml::xml_node<>* propertyElement = pElement->first_node("property");
                if (nullptr != propertyElement)
                {
                    do
                    {
                        Ogre::String attrib = XMLConverter::getAttrib(propertyElement, "name");
                        if (propertyElement && attrib == "Id")
                        {
                            unsigned long existingGameObjectId = XMLConverter::getAttribUnsignedLong(propertyElement, "data");
                            GameObjectPtr existingGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(existingGameObjectId);

                            gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(pElement, this->sceneManager, parent, nullptr, NOWA::TERRA, this->scenePath, this->forceCreation, false, existingGameObjectPtr);

                            foundId = true;
                        }
                        else
                        {
                            propertyElement = propertyElement->next_sibling("property");
                        }
                    } while (nullptr != propertyElement && false == foundId);
                }
            }
        }
    }

    void DotSceneImportModule::processOcean(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues)
    {
        // Process attributes
        Ogre::String name = XMLConverter::getAttrib(xmlNode, "name");
        Ogre::String id = XMLConverter::getAttrib(xmlNode, "id");

        bool castShadows = false; // Shadows must not be casted for ocean, else ugly crash shader cache is created
        bool visible = XMLConverter::getAttribBool(xmlNode, "visible", true);

        parent->setStatic(false);

        unsigned long missingGameObjectId = 0;
        if (true == justSetValues && false == this->missingGameObjectIds.empty())
        {
            rapidxml::xml_node<>* userDataElement = xmlNode->first_node("userData");
            if (userDataElement)
            {
                rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property");
                this->findGameObjectId(propertyElement, missingGameObjectId);
            }
        }

        GameObjectPtr gameObjectPtr = nullptr;

        // Check if the entity element has user data, for game object creation
        rapidxml::xml_node<>* pElement = xmlNode->first_node("userData");

        // Maybe create, if its an already missing game object id
        if (false == justSetValues || missingGameObjectId != 0)
        {
            if (pElement)
            {
                gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(pElement, this->sceneManager, parent, nullptr, NOWA::OCEAN, this->scenePath, this->forceCreation, false);

                if (nullptr != gameObjectPtr)
                {
                    this->parsedGameObjectIds.emplace_back(gameObjectPtr->getId());
                }
            }
        }
        else
        {
            bool foundId = false;
            if (pElement)
            {
                rapidxml::xml_node<>* propertyElement = pElement->first_node("property");
                if (nullptr != propertyElement)
                {
                    do
                    {
                        Ogre::String attrib = XMLConverter::getAttrib(propertyElement, "name");
                        if (propertyElement && attrib == "Id")
                        {
                            unsigned long existingGameObjectId = XMLConverter::getAttribUnsignedLong(propertyElement, "data");
                            GameObjectPtr existingGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(existingGameObjectId);

                            gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(pElement, this->sceneManager, parent, nullptr, NOWA::OCEAN, this->scenePath, this->forceCreation, false, existingGameObjectPtr);

                            foundId = true;
                        }
                        else
                        {
                            propertyElement = propertyElement->next_sibling("property");
                        }
                    } while (nullptr != propertyElement && false == foundId);
                }
            }
        }
    }

    void DotSceneImportModule::processPlane(rapidxml::xml_node<>* xmlNode, Ogre::SceneNode* parent, bool justSetValues)
    {
        Ogre::String name = XMLConverter::getAttrib(xmlNode, "name");
        Ogre::Real distance = XMLConverter::getAttribReal(xmlNode, "distance");
        Ogre::Real width = XMLConverter::getAttribReal(xmlNode, "width");
        Ogre::Real height = XMLConverter::getAttribReal(xmlNode, "height");
        int xSegments = Ogre::StringConverter::parseInt(XMLConverter::getAttrib(xmlNode, "xSegments"));
        int ySegments = Ogre::StringConverter::parseInt(XMLConverter::getAttrib(xmlNode, "ySegments"));
        int numTexCoordSets = Ogre::StringConverter::parseInt(XMLConverter::getAttrib(xmlNode, "numTexCoordSets"));
        Ogre::Real uTile = XMLConverter::getAttribReal(xmlNode, "uTile");
        Ogre::Real vTile = XMLConverter::getAttribReal(xmlNode, "vTile");
        Ogre::String materialFile = XMLConverter::getAttrib(xmlNode, "material");
        bool hasNormals = XMLConverter::getAttribBool(xmlNode, "hasNormals");

        Ogre::Vector3 normal = XMLConverter::parseVector3(xmlNode->first_node("normal"));
        Ogre::Vector3 up = XMLConverter::parseVector3(xmlNode->first_node("upVector"));

        Ogre::Item* item = nullptr;

        unsigned long missingGameObjectId = 0;
        if (true == justSetValues && false == this->missingGameObjectIds.empty())
        {
            rapidxml::xml_node<>* userDataElement = xmlNode->first_node("userData");
            if (userDataElement)
            {
                rapidxml::xml_node<>* propertyElement = userDataElement->first_node("property");
                findGameObjectId(propertyElement, missingGameObjectId);
            }
        }

        GraphicsModule::RenderCommand renderCommand = [this, &item, justSetValues, xmlNode, &parent, missingGameObjectId, normal, distance, numTexCoordSets, uTile, vTile, up, width, height, xSegments, ySegments, hasNormals, name, materialFile]()
        {
            // Maybe create, if its an already missing game object id
            if (false == justSetValues || missingGameObjectId != 0)
            {
                Ogre::Plane plane(normal, distance);
                Ogre::v1::MeshPtr planeMeshV1;

                planeMeshV1 = Ogre::v1::MeshManager::getSingletonPtr()->createPlane(name + "mesh", "General", plane, width, height, xSegments, ySegments, hasNormals, numTexCoordSets, uTile, vTile, up, Ogre::v1::HardwareBuffer::HBU_STATIC,
                    Ogre::v1::HardwareBuffer::HBU_STATIC);

                Ogre::MeshPtr v2Mesh = Ogre::MeshManager::getSingletonPtr()->createByImportingV1(name, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, planeMeshV1.get(), true, true, true);
                planeMeshV1->unload();
                planeMeshV1.setNull();

                item = this->sceneManager->createItem(v2Mesh, Ogre::SCENE_STATIC);
                item->setName(name + "mesh");

                Ogre::MaterialPtr objectMaterial = Ogre::MaterialManager::getSingleton().getByName(materialFile);
                if (false == materialFile.empty())
                {
                    item->setDatablock(materialFile);
                }

                // Change the addressing mode of the roughness map to wrap via code.
                Ogre::HlmsPbsDatablock* datablock = static_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(0)->getDatablock());
                Ogre::HlmsSamplerblock samplerblock(*datablock->getSamplerblock(Ogre::PBSM_ROUGHNESS));
                samplerblock.mU = Ogre::TAM_WRAP;
                samplerblock.mV = Ogre::TAM_WRAP;
                samplerblock.mW = Ogre::TAM_WRAP;
                datablock->setSamplerblock(Ogre::PBSM_ROUGHNESS, samplerblock);

                for (size_t i = 0; i < item->getNumSubItems(); i++)
                {
                    auto sourceDataBlock = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(i)->getDatablock());
                    if (nullptr != sourceDataBlock)
                    {
                        // Deactivate fresnel by default, because it looks ugly
                        if (sourceDataBlock->getWorkflow() != Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow && sourceDataBlock->getWorkflow() != Ogre::HlmsPbsDatablock::MetallicWorkflow)
                        {
                            sourceDataBlock->setFresnel(Ogre::Vector3(0.01f, 0.01f, 0.01f), false);
                        }
                    }
                }
            }
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::processPlane");

        rapidxml::xml_node<>* element = xmlNode->next_sibling("userData");

        GameObjectPtr gameObjectPtr = nullptr;

        if (false == justSetValues || missingGameObjectId != 0)
        {
            gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(element, this->sceneManager, parent, item, NOWA::PLANE, this->scenePath, this->forceCreation, false);

            if (nullptr != gameObjectPtr)
            {
                this->parsedGameObjectIds.emplace_back(gameObjectPtr->getId());

                bool dynamic = true;
                rapidxml::xml_node<>* propertyElement = element->first_node("property");

                if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Static")
                {
                    dynamic = !XMLConverter::getAttribBool(propertyElement, "data", false);
                    propertyElement = propertyElement->next_sibling("property");
                }

                parent->setStatic(!dynamic);
                item->setStatic(!dynamic);
                parent->attachObject(item);
            }
        }
        else
        {
            bool foundId = false;
            rapidxml::xml_node<>* propertyElement = element->first_node("property");
            if (nullptr != propertyElement)
            {
                do
                {
                    Ogre::String attrib = XMLConverter::getAttrib(propertyElement, "name");
                    if (propertyElement && attrib == "Id")
                    {
                        unsigned long existingGameObjectId = XMLConverter::getAttribUnsignedLong(propertyElement, "data");
                        gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(existingGameObjectId);

                        gameObjectPtr = GameObjectFactory::getInstance()->createOrSetGameObjectFromXML(element, this->sceneManager, parent, item, NOWA::PLANE, this->scenePath, this->forceCreation, this->bSceneParsed, gameObjectPtr);
                        foundId = true;
                    }
                    else
                    {
                        propertyElement = propertyElement->next_sibling("property");
                    }
                } while (false == foundId && nullptr != propertyElement);
            }
        }
    }

    Ogre::MeshPtr DotSceneImportModule::loadMeshV2Optimized(const Ogre::String& meshName, const Ogre::String& itemName, const Ogre::String& originalMeshFile)
    {
        Ogre::MeshPtr v2Mesh;

        // ============================================================================
        // FAST PATH: mesh already known to the V2 MeshManager
        // ============================================================================
        v2Mesh = Ogre::MeshManager::getSingletonPtr()->getByName(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);

        if (v2Mesh)
        {
            // Attention: getByName() returns a handle for a resource that has been CREATED,
            // which is not the same as LOADED. Returning an unloaded mesh here pushes the
            // (synchronous, expensive) load into whoever creates the Item from it, at a point
            // where it is much harder to see in a profile.
            if (false == v2Mesh->isLoaded())
            {
                v2Mesh->load();
            }
            return v2Mesh;
        }

        // ============================================================================
        // TRY V2 LOAD (for pre-converted meshes)
        // ============================================================================
        try
        {
            v2Mesh = Ogre::MeshManager::getSingletonPtr()->load(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImport] Loaded V2 mesh (fast path): " + meshName);

            return v2Mesh;
        }
        catch (Ogre::Exception&)
        {
            // Attention: this catch is CONTROL FLOW, and it is not free. Ogre first scans the
            // resource groups, then builds and throws an exception with a full description
            // string. If a scene has many legacy meshes this shows up in a profile. Converting
            // the meshes offline with OgreMeshTool removes the whole path.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[DotSceneImport] V2 load failed for '" + meshName + "', trying V1 import...");
        }

        // ============================================================================
        // SLOW PATH: V1 -> V2 CONVERSION (only for legacy meshes)
        // ============================================================================
        try
        {
            Ogre::v1::MeshPtr v1Mesh = Ogre::v1::MeshManager::getSingletonPtr()->getByName(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);

            if (!v1Mesh)
            {
                v1Mesh =
                    Ogre::v1::MeshManager::getSingletonPtr()->load(meshName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY, Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY, true, true);
            }

            if (!v1Mesh)
            {
                throw Ogre::Exception(0, "V1 mesh load failed", "loadMeshV2Optimized");
            }

            // Attention: the V2 mesh MUST be named after the mesh, never after the item.
            // Naming it per item creates one full V2 mesh (and one skeleton reference) per
            // spawned object instead of sharing a single one across all 100 monsters.
            v2Mesh = Ogre::MeshManager::getSingletonPtr()->createByImportingV1(meshName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, v1Mesh.get(), true, true, true);

            v1Mesh->unload();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImport] WARNING: Converted V1->V2 at runtime (SLOW): " + meshName + " - Use OgreMeshTool to convert offline!");

            return v2Mesh;
        }
        catch (Ogre::Exception&)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImport] Failed to load: " + meshName + ", loading Missing.mesh");
        }

        // ============================================================================
        // FALLBACK: Missing.mesh, shared by ALL failed items
        // ============================================================================
        try
        {
            // Attention: the former code built the fallback under 'itemName', i.e. a unique
            // name per object. Every broken item therefore got its own V2 copy of Missing.mesh
            // AND ran the destroyResourcePool/remove dance each time. One shared name is enough.
            const Ogre::String fallbackName = "NOWA_MissingMesh_V2";

            v2Mesh = Ogre::MeshManager::getSingletonPtr()->getByName(fallbackName, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            if (v2Mesh)
            {
                if (false == v2Mesh->isLoaded())
                {
                    v2Mesh->load();
                }
                return v2Mesh;
            }

            // Attention: Missing.mesh ships in the V2 format, which the V1 serializer cannot read. So V2 first.
            v2Mesh = Ogre::MeshManager::getSingletonPtr()->getByName("Missing.mesh", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
            if (v2Mesh)
            {
                if (false == v2Mesh->isLoaded())
                {
                    v2Mesh->load();
                }
                return v2Mesh;
            }

            try
            {
                v2Mesh = Ogre::MeshManager::getSingletonPtr()->load("Missing.mesh", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);
                return v2Mesh;
            }
            catch (Ogre::Exception&)
            {
                // Legacy V1 Missing.mesh, converted below
            }

            Ogre::v1::MeshPtr missingV1 = Ogre::v1::MeshManager::getSingleton().load("Missing.mesh", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::v1::HardwareBuffer::HBU_STATIC, Ogre::v1::HardwareBuffer::HBU_STATIC);

            v2Mesh = Ogre::MeshManager::getSingletonPtr()->createByImportingV1(fallbackName, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, missingV1.get(), true, true, true);

            missingV1->unload();

            return v2Mesh;
        }
        catch (Ogre::Exception& e2)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImport] Critical error loading mesh: " + e2.getDescription());
            return nullptr;
        }
    }

    // ── Accessors ────────────────────────────────────────────────────────���────

    void DotSceneImportModule::setShowLoadingIndicator(bool show)
    {
        this->showLoadingIndicator = show;
    }

    void DotSceneImportModule::setLoadingIndicator(ILoadingIndicator* indicator)
    {
        this->loadingIndicator = indicator;
    }

    void DotSceneImportModule::beginLoadingIndicator(void)
    {
        if (false == this->showLoadingIndicator)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // Attention: A workspace is mandatory. In the editor ProjectManager::loadProject
            // destroys the scene BEFORE parsing, and in the game GameProgressModule tears the old
            // scene down the same way - so in the normal case there is nothing to render into and
            // renderOneFrame() would draw nothing at all. That is why every earlier attempt at a
            // loading screen failed.
            //
            // A camera is created only to give the dummy workspace something to render from. It is
            // deliberately NOT registered with the CameraManager: that would also pull in a camera
            // behavior, and this camera exists for a few hundred milliseconds.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[LOADING-BEGIN] command entered, hasAnyWorkspace=" + Ogre::StringConverter::toString(AppStateManager::getSingletonPtr()->getWorkspaceModule()->hasAnyWorkspace()));

            if (false == AppStateManager::getSingletonPtr()->getWorkspaceModule()->hasAnyWorkspace())
            {
                if (nullptr == this->sceneManager)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DotSceneImportModule] Cannot show the loading indicator, there is no scene manager.");
                    return;
                }

                this->temporaryLoadingCamera = this->sceneManager->createCamera("NOWA_LoadingIndicatorCamera");
                this->temporaryLoadingCamera->setFOVy(Ogre::Degree(90.0f));
                this->temporaryLoadingCamera->setNearClipDistance(0.1f);
                this->temporaryLoadingCamera->setFarClipDistance(100.0f);
                this->temporaryLoadingCamera->setQueryFlags(0 << 0);

                // nullptr as the component means: dummy workspace.
                AppStateManager::getSingletonPtr()->getWorkspaceModule()->setPrimaryWorkspace(this->sceneManager, this->temporaryLoadingCamera, nullptr);

                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[LOADING-BEGIN] dummy workspace created, hasAnyWorkspace=" + Ogre::StringConverter::toString(AppStateManager::getSingletonPtr()->getWorkspaceModule()->hasAnyWorkspace()));
            }

            // Fall back to the cheapest indicator if the caller did not provide one.
            if (nullptr == this->loadingIndicator)
            {
                this->ownedLoadingIndicator = new DotsTextLoadingIndicator();
                // this->ownedLoadingIndicator = new RotatingImageLoadingIndicator();
                this->loadingIndicator = this->ownedLoadingIndicator;
            }

            this->loadingIndicator->onShow();

            NOWA::GraphicsModule::getInstance()->setLoadingIndicator(this->loadingIndicator);

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[LOADING-BEGIN] indicator active");
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::beginLoadingIndicator");
    }

    void DotSceneImportModule::endLoadingIndicator(void)
    {
        if (false == this->showLoadingIndicator)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[LOADING-END] command entered");

            // Stop driving it BEFORE the widgets are destroyed, otherwise the next loading frame
            // could still call onUpdate() on a dead widget.
            NOWA::GraphicsModule::getInstance()->setLoadingIndicator(nullptr);

            if (nullptr != this->loadingIndicator)
            {
                this->loadingIndicator->onHide();
            }

            if (nullptr != this->ownedLoadingIndicator)
            {
                delete this->ownedLoadingIndicator;
                this->ownedLoadingIndicator = nullptr;
                this->loadingIndicator = nullptr;
            }

            if (nullptr != this->temporaryLoadingCamera)
            {
                // Attention: removeCamera() also removes the dummy workspace and erases the map
                // entry. By now the parsed WorkspaceBaseComponent has usually replaced the dummy
                // already, in which case there is nothing left to find - that is fine, but the
                // camera itself still has to go.
                AppStateManager::getSingletonPtr()->getWorkspaceModule()->removeCamera(this->temporaryLoadingCamera);

                if (nullptr != this->sceneManager)
                {
                    this->sceneManager->destroyCamera(this->temporaryLoadingCamera);
                }

                this->temporaryLoadingCamera = nullptr;
            }
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DotSceneImportModule::endLoadingIndicator");
    }

    Ogre::SceneManager* DotSceneImportModule::getSceneManager(void) const
    {
        return this->sceneManager;
    }

    Ogre::Camera* DotSceneImportModule::getMainCamera(void) const
    {
        return this->mainCamera;
    }

    Ogre::Light* DotSceneImportModule::getSunLight(void) const
    {
        return this->sunLight;
    }

    const ProjectParameter& DotSceneImportModule::getProjectParameter(void) const
    {
        return this->projectParameter;
    }

    void DotSceneImportModule::setIsSnapshot(bool bIsSnapshot)
    {
        this->bIsSnapshot = bIsSnapshot;
    }

    std::pair<Ogre::String, Ogre::String> DotSceneImportModule::getProjectAndSceneName(const Ogre::String& filePathName, bool decrypt)
    {
        Ogre::String sceneName;
        Ogre::String projectName;
        std::ifstream ifs(filePathName);
        if (false == ifs.good())
        {
            return std::make_pair(projectName, sceneName);
        }

        std::string content((std::istreambuf_iterator<char>(ifs)), (std::istreambuf_iterator<char>()));
        ifs.close();

        // Encrypted content is detected by the content itself
        content = Core::getSingletonPtr()->decryptContent(content);
        content += '\0';

        {
            Ogre::String toFind = "projectName=\"";
            size_t projectNameTagPos = content.find(toFind);
            if (Ogre::String::npos != projectNameTagPos)
            {
                size_t projectNameTagEndPos = content.find("\"", projectNameTagPos + toFind.length());
                if (Ogre::String::npos != projectNameTagEndPos)
                {
                    projectName = content.substr(projectNameTagPos + toFind.length(), projectNameTagEndPos - (projectNameTagPos + toFind.length()));
                }
            }
        }

        {
            Ogre::String toFind = "sceneName=\"";
            size_t sceneNameTagPos = content.find(toFind);
            if (Ogre::String::npos != sceneNameTagPos)
            {
                size_t sceneNameTagEndPos = content.find("\"", sceneNameTagPos + toFind.length());
                if (Ogre::String::npos != sceneNameTagEndPos)
                {
                    sceneName = content.substr(sceneNameTagPos + toFind.length(), sceneNameTagEndPos - (sceneNameTagPos + toFind.length()));
                }
            }
        }
        ifs.close();
        return std::make_pair(projectName, sceneName);
    }

}; // Namespace end
