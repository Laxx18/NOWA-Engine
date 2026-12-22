#include "NOWAPrecompiled.h"

// Attention: TEMPORARY. Logs how long deleteGameObjectImmediately takes, per stage. Remove when the hitch on enemy death is found.
// #define NOWA_DELETE_TIMING

#ifdef NOWA_DELETE_TIMING
#include <chrono>
#include <unordered_map>
#endif
#include "AiLuaComponent.h"
#include "AiLuaGoalComponent.h"
#include "CameraBehaviorComponents.h"
#include "CameraComponent.h"
#include "DatablockPbsComponent.h"
#include "GameObjectController.h"
#include "InputDeviceComponent.h"
#include "JointComponents.h"
#include "LuaScriptComponent.h"
#include "NavMeshComponent.h"
#include "PhysicsActiveComponent.h"
#include "PhysicsActiveCompoundComponent.h"
#include "PhysicsActiveDestructableComponent.h"
#include "PhysicsArtifactComponent.h"
#include "PhysicsCompoundConnectionComponent.h"
#include "PhysicsTerrainComponent.h"
#include "PlayerControllerComponents.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/Events.h"
#include "main/ProcessManager.h"
#include "main/ScriptEventManager.h"
#include "modules/LuaScriptApi.h"
#include "utilities/MathHelper.h"

#include <algorithm> // std::set_difference, std::sort
#include <thread>

// For NOWA_LOGIC_UPDATE_DIAG (further below): CPU time of the logic thread and of the whole process.
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

// Diagnostic: logs the global game objects (position of node and body, Visible, every component with Activated true) when the simulation
// snapshot is taken, right after it has been restored when stopping, and one second later. Shows whether a runtime value survives a stop.
// Only at start and stop, no per frame cost. Comment out, when not needed anymore.
#define NOWA_SNAPSHOT_DIAG

namespace
{
#ifdef NOWA_SNAPSHOT_DIAG
    void snapshotDiagLogGlobals(const Ogre::String& appStateName, const Ogre::String& when)
    {
        NOWA::GameObjectController* gameObjectController = (true == appStateName.empty()) ? NOWA::AppStateManager::getSingletonPtr()->getGameObjectController() : NOWA::AppStateManager::getSingletonPtr()->getGameObjectController(appStateName);
        if (nullptr == gameObjectController)
        {
            return;
        }

        for (const unsigned long id : gameObjectController->getAllGameObjectIds())
        {
            NOWA::GameObjectPtr gameObjectPtr = gameObjectController->getGameObjectFromId(id);
            if (nullptr == gameObjectPtr || false == gameObjectPtr->getGlobal() || nullptr == gameObjectPtr->getSceneNode())
            {
                continue;
            }

            Ogre::String line =
                "[SnapshotDiag] " + when + " '" + gameObjectPtr->getName() + "' node=" + Ogre::StringConverter::toString(gameObjectPtr->getSceneNode()->getPosition()) + " visible=" + Ogre::StringConverter::toString(gameObjectPtr->isVisible());

            const auto physicsCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<NOWA::PhysicsComponent>());
            if (nullptr != physicsCompPtr && nullptr != physicsCompPtr->getBody())
            {
                line += " body=" + Ogre::StringConverter::toString(physicsCompPtr->getPosition());
            }

            Ogre::String activatedComponents;
            unsigned int index = 0;
            for (const auto& entry : *gameObjectPtr->getComponents())
            {
                const NOWA::GameObjectCompPtr componentPtr = std::get<NOWA::COMPONENT>(entry);
                if (nullptr != componentPtr)
                {
                    NOWA::Variant* activatedAttribute = componentPtr->getAttribute("Activated");
                    if (nullptr != activatedAttribute && true == activatedAttribute->getBool())
                    {
                        activatedComponents += " " + componentPtr->getClassName() + "#" + Ogre::StringConverter::toString(index);
                    }
                }
                index++;
            }

            line += " activated:" + (true == activatedComponents.empty() ? Ogre::String(" none") : activatedComponents);
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, line);
        }
    }
#endif

    // Natural order of game object names: Node_0, Node_1, Node_2, ..., Node_10 (a plain string compare gives Node_1, Node_10, Node_2).
    // Runs of digits are compared by their value, everything else character by character.
    // Attention: Formerly the first number of the name was read with std::stoi. A name without a digit (e.g. "Pool_Maze" in Level31)
    // gave stoi an empty string -> std::invalid_argument ("invalid stoi argument") and getGameObjectsFromComponent failed in Lua, a long
    // number threw out_of_range. Mixing "by number" and "by name" was also no strict weak ordering, which std::sort requires.
    bool naturalNameLess(const Ogre::String& a, const Ogre::String& b)
    {
        size_t i = 0;
        size_t j = 0;
        while (i < a.size() && j < b.size())
        {
            const unsigned char ca = static_cast<unsigned char>(a[i]);
            const unsigned char cb = static_cast<unsigned char>(b[j]);
            if (0 != std::isdigit(ca) && 0 != std::isdigit(cb))
            {
                const size_t startA = i;
                const size_t startB = j;
                // Leading zeros do not change the value
                while (i < a.size() && '0' == a[i])
                {
                    ++i;
                }
                while (j < b.size() && '0' == b[j])
                {
                    ++j;
                }
                size_t endA = i;
                size_t endB = j;
                while (endA < a.size() && 0 != std::isdigit(static_cast<unsigned char>(a[endA])))
                {
                    ++endA;
                }
                while (endB < b.size() && 0 != std::isdigit(static_cast<unsigned char>(b[endB])))
                {
                    ++endB;
                }
                // More digits = bigger number
                if (endA - i != endB - j)
                {
                    return (endA - i) < (endB - j);
                }
                const int compared = a.compare(i, endA - i, b, j, endB - j);
                if (0 != compared)
                {
                    return compared < 0;
                }
                // Same value: fewer leading zeros first
                if (i - startA != j - startB)
                {
                    return (i - startA) < (j - startB);
                }
                i = endA;
                j = endB;
            }
            else
            {
                if (ca != cb)
                {
                    return ca < cb;
                }
                ++i;
                ++j;
            }
        }
        return (a.size() - i) < (b.size() - j);
    }

    bool compareGameObjectsByName(const NOWA::GameObjectPtr& a, const NOWA::GameObjectPtr& b)
    {
        return naturalNameLess(a->getName(), b->getName());
    }

    Ogre::String sanitizeDatablockName(const Ogre::String& name)
    {
        Ogre::String result = name;

        for (size_t i = 0u; i < result.size(); ++i)
        {
            const char c = result[i];

            const bool isAlphaNum = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');

            if (false == isAlphaNum && c != '_')
            {
                result[i] = '_';
            }
        }

        return result;
    }

}

namespace NOWA
{

    DeleteGameObjectsUndoCommand::DeleteGameObjectsUndoCommand(const Ogre::String& appStateName, std::vector<unsigned long> gameObjectIds) : appStateName(appStateName), gameObjectIds(gameObjectIds), dotSceneExportModule(new DotSceneExportModule())
    {
        GameObjectPtr gameObjectPtr = nullptr;
        if (false == this->appStateName.empty())
        {
            gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->getGameObjectFromId(this->gameObjectIds[0]);
        }
        else
        {
            gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectIds[0]);
        }

        if (nullptr != gameObjectPtr)
        {
            this->dotSceneImportModule = new DotSceneImportModule(gameObjectPtr->getSceneManager());
            this->deleteGameObjects();
        }
    }

    DeleteGameObjectsUndoCommand::~DeleteGameObjectsUndoCommand()
    {
        if (nullptr != this->dotSceneExportModule)
        {
            delete this->dotSceneExportModule;
            this->dotSceneExportModule = nullptr;
        }
        if (nullptr != this->dotSceneImportModule)
        {
            delete this->dotSceneImportModule;
            this->dotSceneImportModule = nullptr;
        }
    }

    void DeleteGameObjectsUndoCommand::undo(void)
    {
        this->createGameObjects();
    }

    void DeleteGameObjectsUndoCommand::redo(void)
    {
        this->deleteGameObjects();
    }

    std::vector<unsigned long> DeleteGameObjectsUndoCommand::getIds(void) const
    {
        return this->gameObjectIds;
    }

    void DeleteGameObjectsUndoCommand::deleteGameObjects(void)
    {
        // Joints must be all disconnected, because another one may point to this joint as predecessor joint and else the component and the game object could not be deleted
        // AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->disconnectGameObjects();

        rapidxml::xml_document<> doc;
        rapidxml::xml_node<>* nodesXML = doc.allocate_node(rapidxml::node_element, "nodes");
        for (size_t i = 0; i < this->gameObjectIds.size(); i++)
        {
            GameObjectPtr gameObjectPtr = nullptr;
            if (false == this->appStateName.empty())
            {
                gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->getGameObjectFromId(this->gameObjectIds[i]);
            }
            else
            {
                gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectIds[i]);
            }

            if (nullptr != gameObjectPtr)
            {
                GameObjectComponents* gameobjectComponents = gameObjectPtr->getComponents();
                // Give change to react if a game object and its components have been manually deleted in a editor
                for (auto it = gameobjectComponents->cbegin(); it != gameobjectComponents->cend(); ++it)
                {
                    GameObjectCompPtr gameObjectComponent = std::get<COMPONENT>(*it);

                    boost::shared_ptr<EventDataDeleteComponent> eventDataDeleteComponent(new EventDataDeleteComponent(gameObjectPtr->getId(), gameObjectComponent->getClassName(), gameObjectComponent->getIndex()));
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataDeleteComponent);
                }

                // Write all the game object data to stream
                this->dotSceneExportModule->exportNode(gameObjectPtr->getSceneNode(), nodesXML, doc, true, false);
                if (false == this->appStateName.empty())
                {
                    AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->deleteGameObject(gameObjectPtr->getId());
                }
                else
                {
                    AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(gameObjectPtr->getId());
                }
            }
        }
        doc.append_node(nodesXML);

        std::ostrstream out;
        out << doc;
        out << '\0';
        // Set the stream
        this->gameObjectsToAddStream = out.str();
    }

    void DeleteGameObjectsUndoCommand::createGameObjects(void)
    {
        rapidxml::xml_document<> XMLDoc;
        rapidxml::xml_node<>* xmlNodes;

        std::vector<char> sceneCopy(this->gameObjectsToAddStream.begin(), this->gameObjectsToAddStream.end());
        sceneCopy.emplace_back('\0');
        try
        {
            XMLDoc.parse<0>(&sceneCopy[0]);
        }
        catch (rapidxml::parse_error& error)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[EditorManager] Could not parse node: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()));
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[EditorManager] Could not parse node: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()) + "\n", "NOWA");
        }

        xmlNodes = XMLDoc.first_node("nodes");
        NOWA::AppStateManager::LogicCommand logicCommand = [this, xmlNodes]()
        {
            this->dotSceneImportModule->setIsSnapshot(true);
            this->dotSceneImportModule->processNodes(xmlNodes);
            this->dotSceneImportModule->setIsSnapshot(false);
            // Post init new game objects when created
            for (size_t i = 0; i < this->gameObjectIds.size(); i++)
            {
                GameObjectPtr gameObjectPtr = nullptr;
                if (false == this->appStateName.empty())
                {
                    gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->getGameObjectFromId(this->gameObjectIds[i]);
                }
                else
                {
                    gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectIds[i]);
                }

                if (nullptr != gameObjectPtr)
                {
                    gameObjectPtr->postInit();
                }
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueueAndWait(std::move(logicCommand));
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    SnapshotGameObjectsCommand::SnapshotGameObjectsCommand(const Ogre::String& appStateName, const Ogre::String& globalGameObjectNodes) :
        appStateName(appStateName),
        globalGameObjectNodes(globalGameObjectNodes),
        dotSceneExportModule(new DotSceneExportModule()),
        dotSceneImportModule(nullptr)
    {
        GameObjectPtr gameObjectPtr = nullptr;

        if (false == this->appStateName.empty())
        {
            gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->getGameObjectFromId(GameObjectController::MAIN_GAMEOBJECT_ID);
        }
        else
        {
            gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(GameObjectController::MAIN_GAMEOBJECT_ID);
        }

        if (nullptr != gameObjectPtr)
        {
            this->dotSceneImportModule = new DotSceneImportModule(gameObjectPtr->getSceneManager());
            this->snapshotGameObjects();
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SnapshotGameObjectsCommand] Could not snapshot because there is no main game object!");
        }
    }

    SnapshotGameObjectsCommand::~SnapshotGameObjectsCommand()
    {
        if (nullptr != this->dotSceneExportModule)
        {
            delete this->dotSceneExportModule;
            this->dotSceneExportModule = nullptr;
        }
        if (nullptr != this->dotSceneImportModule)
        {
            delete this->dotSceneImportModule;
            this->dotSceneImportModule = nullptr;
        }
    }

    void SnapshotGameObjectsCommand::undo(void)
    {
        this->resetGameObjects();
    }

    void SnapshotGameObjectsCommand::redo(void)
    {
        this->snapshotGameObjects();
    }

    void SnapshotGameObjectsCommand::snapshotGameObjects(void)
    {
        // Creates a snapshot of the game objects and its components
        rapidxml::xml_document<> doc;
        rapidxml::xml_node<>* nodesXML = doc.allocate_node(rapidxml::node_element, "nodes");

        if (false == this->appStateName.empty())
        {
            this->gameObjectsIdsBeforeSnapShot = AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->getAllGameObjectIds();
        }
        else
        {
            this->gameObjectsIdsBeforeSnapShot = AppStateManager::getSingletonPtr()->getGameObjectController()->getAllGameObjectIds();
        }

        for (size_t i = 0; i < this->gameObjectsIdsBeforeSnapShot.size(); i++)
        {
            GameObjectPtr gameObjectPtr = nullptr;
            if (false == this->appStateName.empty())
            {
                gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->getGameObjectFromId(this->gameObjectsIdsBeforeSnapShot[i]);
            }
            else
            {
                gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->gameObjectsIdsBeforeSnapShot[i]);
            }

            if (nullptr != gameObjectPtr)
            {
                // The global game objects come from the start of the simulation, see GameObjectController::snapshotGameObjects
                if (false == this->globalGameObjectNodes.empty() && true == gameObjectPtr->getGlobal())
                {
                    continue;
                }

                // Write all the game object data to stream														false -> recursive -> Do not store recursive, as the game objects are a the same level. Its not a usual scene save!
                Ogre::String filePath = Core::getSingletonPtr()->getCurrentProjectPath();
                this->dotSceneExportModule->exportNode(gameObjectPtr->getSceneNode(), nodesXML, doc, true, false);
            }
        }
        doc.append_node(nodesXML);

        std::ostrstream out;
        out << doc;
        out << '\0';
        // Set the stream
        this->gameObjectsToAddStream = out.str();

        if (false == this->globalGameObjectNodes.empty())
        {
            // Without any local game object rapidxml prints an empty element
            const size_t emptyPosition = this->gameObjectsToAddStream.find("<nodes/>");
            if (Ogre::String::npos != emptyPosition)
            {
                this->gameObjectsToAddStream.replace(emptyPosition, 8, "<nodes>" + this->globalGameObjectNodes + "</nodes>");
            }
            else
            {
                const size_t endPosition = this->gameObjectsToAddStream.rfind("</nodes>");
                if (Ogre::String::npos != endPosition)
                {
                    this->gameObjectsToAddStream.insert(endPosition, this->globalGameObjectNodes);
                }
            }
        }
    }

    namespace
    {
        // Suspends the rendering for the snapshot restore (see resetGameObjects), like GameProgressModule's RenderSuspendBarrier for a scene
        // change. The empty enqueueAndWait is the barrier: commands are processed at the top of the render loop before the suspend flag is
        // read, so once it ran, a frame that was possibly in flight is finished and every further iteration skips renderOneFrame().
        // Nesting safe: only resumes, if the rendering was running before. Resumed in the destructor, also if the restore throws.
        class SnapshotRestoreRenderSuspend
        {
        public:
            SnapshotRestoreRenderSuspend() : wasSuspended(NOWA::GraphicsModule::getInstance()->isRenderingSuspended())
            {
                NOWA::GraphicsModule::getInstance()->suspendRendering(true);

                NOWA::GraphicsModule::RenderCommand barrierCommand = []()
                {
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(barrierCommand), "SnapshotGameObjectsCommand::resetGameObjects barrier");
            }

            ~SnapshotRestoreRenderSuspend()
            {
                if (false == this->wasSuspended)
                {
                    NOWA::GraphicsModule::getInstance()->suspendRendering(false);
                }
            }

            SnapshotRestoreRenderSuspend(const SnapshotRestoreRenderSuspend&) = delete;
            SnapshotRestoreRenderSuspend& operator=(const SnapshotRestoreRenderSuspend&) = delete;

        private:
            bool wasSuspended;
        };
    }

    void SnapshotGameObjectsCommand::resetGameObjects(void)
    {
        rapidxml::xml_document<> XMLDoc;
        rapidxml::xml_node<>* xmlNodes;

        std::vector<unsigned long> currentGameObjectsIds;
        if (false == this->appStateName.empty())
        {
            currentGameObjectsIds = AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->getAllGameObjectIds();
        }
        else
        {
            currentGameObjectsIds = AppStateManager::getSingletonPtr()->getGameObjectController()->getAllGameObjectIds();
        }

        std::sort(currentGameObjectsIds.begin(), currentGameObjectsIds.end());
        std::sort(this->gameObjectsIdsBeforeSnapShot.begin(), this->gameObjectsIdsBeforeSnapShot.end());

        // Objects in snapshot but not current -> were deleted during simulation -> recreate
        std::vector<unsigned long> differenceList;
        std::set_difference(this->gameObjectsIdsBeforeSnapShot.begin(), this->gameObjectsIdsBeforeSnapShot.end(), currentGameObjectsIds.begin(), currentGameObjectsIds.end(), std::inserter(differenceList, differenceList.begin()));

        // Objects in current but not in snapshot -> were CREATED during simulation -> delete
        // This is the fix: placed buildings, spawned units, any runtime-cloned object.
        // undoAll() from Lua does NOT affect this — these objects were never in the undo
        // stack to begin with because they were created after the snapshot was taken.
        std::vector<unsigned long> excessList;
        std::set_difference(currentGameObjectsIds.begin(), currentGameObjectsIds.end(), this->gameObjectsIdsBeforeSnapShot.begin(), this->gameObjectsIdsBeforeSnapShot.end(), std::inserter(excessList, excessList.begin()));

        // Delete excess objects immediately before restoring snapshot.
        // Must happen on logic thread — deleteGameObjectImmediately touches game object map.
        // No undo needed: snapshot restore is the undo.
        for (auto& id : excessList)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[SnapshotGameObjectsCommand] resetGameObjects: deleting runtime-created game object id: " + Ogre::StringConverter::toString(id));

            if (false == this->appStateName.empty())
            {
                AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->deleteGameObjectImmediately(id);
            }
            else
            {
                AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObjectImmediately(id);
            }
        }

        // Parse the snapshot stream
        std::vector<char> sceneCopy(this->gameObjectsToAddStream.begin(), this->gameObjectsToAddStream.end());
        sceneCopy.emplace_back('\0');
        try
        {
            XMLDoc.parse<0>(&sceneCopy[0]);
        }
        catch (rapidxml::parse_error& error)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SnapshotGameObjectsCommand] Could not parse snapshot: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()));
            throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[SnapshotGameObjectsCommand] Could not parse snapshot: " + Ogre::String(error.what()) + " at: " + Ogre::String(error.where<char>()) + "\n", "NOWA");
        }

        xmlNodes = XMLDoc.first_node("nodes");

        // Recreate objects that were deleted during simulation (differenceList)
        // and restore transforms of surviving objects via justSetValues = true
        this->dotSceneImportModule->setMissingGameObjectIds(differenceList);
        NOWA::AppStateManager::LogicCommand logicCommand = [this, xmlNodes, &differenceList]()
        {
            // Attention: the restore runs while the render thread renders normally. Every render command of processNodes (processNode,
            // GameObject::init, setDynamic, endRenderCommandBatch, teleportNode, setNodeScale, ...) then waited for the running
            // renderOneFrame(): one rendered frame per round trip (~7 ms at 144 Hz), several per game object. A level with a few thousand
            // game objects took up to 3 minutes to stop the simulation ([HITCH-WAIT] 'DotSceneImportModule::processNode', logicSteps=0).
            // A scene load suspends the rendering for exactly this reason (SceneLoadingStallGuard in DotSceneImportModule.cpp): the
            // render thread then only services the command queue and a round trip costs microseconds. Same here, see
            // SnapshotRestoreRenderSuspend. The editor window does not redraw during the restore.
            SnapshotRestoreRenderSuspend snapshotRestoreRenderSuspend;

            this->dotSceneImportModule->setIsSnapshot(true);
            this->dotSceneImportModule->processNodes(xmlNodes, nullptr, true);
            this->dotSceneImportModule->setIsSnapshot(false);
            differenceList.clear();
            this->dotSceneImportModule->setMissingGameObjectIds(differenceList);
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueueAndWait(std::move(logicCommand));

#ifdef NOWA_SNAPSHOT_DIAG
        snapshotDiagLogGlobals(this->appStateName, "restored");

        const Ogre::String diagAppStateName = this->appStateName;
        NOWA::ProcessPtr diagDelayProcess(new NOWA::DelayProcess(1.0f));
        auto diagFunction = [diagAppStateName]()
        {
            snapshotDiagLogGlobals(diagAppStateName, "restored+1s");
        };
        diagDelayProcess->attachChild(NOWA::ProcessPtr(new NOWA::ClosureProcess(diagFunction)));
        NOWA::ProcessManager::getInstance()->attachProcess(diagDelayProcess);
#endif
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    namespace
    {
        // Counts every stop of a running simulation (GameObjectController::stop). Only touched on the logic thread.
        unsigned long simulationStopCount = 0;
    }

    class DeleteDelayedProcess : public NOWA::Process
    {
    public:
        explicit DeleteDelayedProcess(const Ogre::String& appStateName, const unsigned long id) : appStateName(appStateName), id(id), scenePath(Core::getSingletonPtr()->getCurrentScenePath()), stopCount(simulationStopCount)
        {
            // Attention: A scene change inside the same app state (e.g. Level1 -> Level2) does not abort running processes. Game objects
            // copied from scene to scene keep their id, so a delete that was requested in the old scene removed the game object with
            // the same id in the new scene. Hence the scene is remembered and the delete is skipped, if it changed meanwhile.
            // The same for stopping the simulation in the editor: an enemy killed shortly before stop (corpse deleted after deathDeleteDelay) was
            // recreated by the snapshot restore with the same id and then deleted by this process for good. Hence the stop count is remembered too.
        }

    protected:
        virtual void onInit(void) override
        {
            this->succeed();

            const Ogre::String currentScenePath = Core::getSingletonPtr()->getCurrentScenePath();
            if (currentScenePath != this->scenePath)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[GameObjectController] Delayed delete of game object id: " + Ogre::StringConverter::toString(this->id) + " skipped, because the scene changed from: '" + this->scenePath + "' to: '" + currentScenePath + "'.");
                return;
            }

            if (simulationStopCount != this->stopCount)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[GameObjectController] Delayed delete of game object id: " + Ogre::StringConverter::toString(this->id) + " skipped, because the simulation has been stopped meanwhile.");
                return;
            }

            AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->deleteGameObjectImmediately(this->id);
        }

        virtual void onUpdate(float dt) override
        {
            this->succeed();
        }

    private:
        Ogre::String appStateName;
        unsigned long id;
        Ogre::String scenePath;
        unsigned long stopCount;
    };

    ////////////////////////////////////////////////////////////////////////////////////////////

    GameObjectController::GameObjectController(const Ogre::String& appStateName) :
        appStateName(appStateName),
        gameObjects(new GameObjects),
        shiftIndex(0), // 0 - 4 are reserved for gizmo, see defines.h
        renderShiftIndex(0),
        triggerUpdateTimer(0.0f),
        sphereSceneQuery(nullptr),
        currentSceneManager(nullptr),
        sphereQueryUpdateFrequency(0.5f),
        alreadyDestroyed(false),
        isSimulating(false),
        deleteGameObjectsUndoCommand(nullptr),
        nextGameObjectIndex(0),
        bIsDestroying(false),
        bAddListenerFirstTime(true),
        isUpdating(false)
    {
        // Sets the "All" visibility flags, for all future movable objects
        Ogre::MovableObject::setDefaultVisibilityFlags(static_cast<Ogre::uint32>(0xFFFFFFFF));
    }

    GameObjectController::~GameObjectController()
    {
        assert((this->gameObjects != nullptr) && "[GameObjectController::~GameObjectController: Gameobjects map is already null");
        this->triggeredGameObjects.clear();
        delete this->gameObjects;
    }

    GameObjectPtr GameObjectController::clone(const Ogre::String& originalGameObjectName, Ogre::SceneNode* parentNode, unsigned long targetId, const Ogre::Vector3& targetPosition, const Ogre::Quaternion& targetOrientation,
        const Ogre::Vector3& targetScale, bool cloneDatablock)
    {
        GameObjectPtr original = this->getGameObjectFromName(originalGameObjectName);
        if (!original)
        {
            return GameObjectPtr();
        }

        GameObjectPtr result;

        // Ensure EVERYTHING runs on the render thread
        NOWA::GraphicsModule::RenderCommand cmd = [this, &result, original, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock]()
        {
            result = this->internalClone(original, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock);

            if (result)
            {
                result->setVisible(true); // default visible (no delayed show here)
            }
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "Clone_NoCallback");
        return result;
    }

    GameObjectPtr GameObjectController::clone(unsigned long originalGameObjectId, Ogre::SceneNode* parentNode, unsigned long targetId, const Ogre::Vector3& targetPosition, const Ogre::Quaternion& targetOrientation, const Ogre::Vector3& targetScale,
        bool cloneDatablock)
    {
        GameObjectPtr originalGameObjectPtr = this->getGameObjectFromId(originalGameObjectId);
        if (nullptr == originalGameObjectPtr)
        {
            return GameObjectPtr();
        }

        GameObjectPtr result;

        // Ensure EVERYTHING runs on the render thread
        NOWA::GraphicsModule::RenderCommand cmd = [this, &result, originalGameObjectPtr, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock]()
        {
            result = this->internalClone(originalGameObjectPtr, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock);

            if (result)
            {
                result->setVisible(true); // default visible (no delayed show here)
            }
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "Clone_NoCallback");
        return result;
    }

    void GameObjectController::cloneWithCallback(GameObjectCreationCallback callback, const Ogre::String& originalGameObjectName, Ogre::SceneNode* parentNode, unsigned long targetId, const Ogre::Vector3& targetPosition,
        const Ogre::Quaternion& targetOrientation, const Ogre::Vector3& targetScale, bool cloneDatablock)
    {
        GameObjectPtr originalGameObjectPtr = this->getGameObjectFromName(originalGameObjectName);
        if (nullptr == originalGameObjectPtr)
        {
            return;
        }

        // Attention: Previously the whole clone AND the callback ran as a fire and forget closure on the render thread, while the logic thread
        // went on. But cloning also clones the components (LuaScriptComponent, SimpleSoundComponent ...) and the callback connects the clone and
        // fills logic thread containers (e.g. the life time queue of the SpawnComponent). That raced with the logic thread, e.g. a lua script
        // was compiled on the render thread while the lua 'update' of another game object ran -> crash inside Lua.dll.
        // Now, like clone(): the scene part is cloned on the render thread, while the calling (logic) thread waits, and the callback runs on the calling thread.
        GameObjectPtr clonedGameObject;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &clonedGameObject, originalGameObjectPtr, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock]()
        {
            clonedGameObject = this->internalClone(originalGameObjectPtr, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObjectController::cloneWithCallback");

        // Run the user's logic (e.g. adding game components, connecting) on the calling thread
        callback(clonedGameObject);

        // Delays the visibility to prevent any transform jumps, if set in lua afterwards
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
        auto ptrFunction = [clonedGameObject, targetId]()
        {
            // Defer visibility toggle to the NEXT frame
            if (clonedGameObject)
            {
                NOWA::GraphicsModule::RenderCommand showCommand = [clonedGameObject]()
                {
                    clonedGameObject->setVisible(true);
                };

                // Use standard enqueue to run this command in the next frame's Render Thread cycle.
                Ogre::String message = "Deferred_Show_Cloned_Object_" + Ogre::StringConverter::toString(targetId);
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(showCommand), message.data());
            }
        };
        NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
        delayProcess->attachChild(closureProcess);
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
    }

    void GameObjectController::cloneWithCallback(GameObjectCreationCallback callback, unsigned long originalGameObjectId, Ogre::SceneNode* parentNode, unsigned long targetId, const Ogre::Vector3& targetPosition,
        const Ogre::Quaternion& targetOrientation, const Ogre::Vector3& targetScale, bool cloneDatablock)
    {
        GameObjectPtr originalGameObjectPtr = this->getGameObjectFromId(originalGameObjectId);
        if (nullptr == originalGameObjectPtr)
        {
            return;
        }

        // Attention: Previously the whole clone AND the callback ran as a fire and forget closure on the render thread, while the logic thread
        // went on. But cloning also clones the components (LuaScriptComponent, SimpleSoundComponent ...) and the callback connects the clone and
        // fills logic thread containers (e.g. the life time queue of the SpawnComponent). That raced with the logic thread, e.g. a lua script
        // was compiled on the render thread while the lua 'update' of another game object ran -> crash inside Lua.dll.
        // Now, like clone(): the scene part is cloned on the render thread, while the calling (logic) thread waits, and the callback runs on the calling thread.
        GameObjectPtr clonedGameObject;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &clonedGameObject, originalGameObjectPtr, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock]()
        {
            clonedGameObject = this->internalClone(originalGameObjectPtr, parentNode, targetId, targetPosition, targetOrientation, targetScale, cloneDatablock);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObjectController::cloneWithCallback");

        // Run the user's logic (e.g. adding game components, connecting) on the calling thread
        callback(clonedGameObject);

        // Delays the visibility to prevent any transform jumps, if set in lua afterwards
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
        auto ptrFunction = [clonedGameObject, targetId]()
        {
            // Defer visibility toggle to the NEXT frame
            if (clonedGameObject)
            {
                NOWA::GraphicsModule::RenderCommand showCommand = [clonedGameObject]()
                {
                    clonedGameObject->setVisible(true);
                };

                // Use standard enqueue to run this command in the next frame's Render Thread cycle.
                Ogre::String message = "Deferred_Show_Cloned_Object_" + Ogre::StringConverter::toString(targetId);
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(showCommand), message.data());
            }
        };
        NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
        delayProcess->attachChild(closureProcess);
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
    }

    GameObjectPtr GameObjectController::internalClone(GameObjectPtr originalGameObjectPtr, Ogre::SceneNode* parentNode, unsigned long targetId, const Ogre::Vector3& targetPosition, const Ogre::Quaternion& targetOrientation,
        const Ogre::Vector3& targetScale, bool cloneDatablock)
    {
        Ogre::SceneManager* sceneManager = originalGameObjectPtr->getSceneManager();
        Ogre::SceneNode* originalSceneNode = originalGameObjectPtr->getSceneNode();

        // Get name without .mesh
        Ogre::MovableObject* originalMovableObject = originalGameObjectPtr->getMovableObject();
        // Do not use # anymore, because its reserved in mygui as code-word the # and everything after that will be removed!
        Ogre::String validatedName = originalGameObjectPtr->getMovableObject()->getName() /* + "_cloned_0"*/; // problem here: cloned_0 will be appended each time!
        this->getValidatedGameObjectName(validatedName);

        Ogre::SceneNode* clonedSceneNode = nullptr;

        // Note: Attributes have correct transform, scene node maybe not
        Ogre::Vector3 position = originalGameObjectPtr->position->getVector3();
        Ogre::Quaternion orientation = MathHelper::getInstance()->degreesToQuat(originalGameObjectPtr->orientation->getVector3());
        Ogre::Vector3 scale = originalGameObjectPtr->scale->getVector3();

        if (Ogre::Vector3::ZERO != targetPosition)
        {
            position = targetPosition;
        }

        if (Ogre::Quaternion::IDENTITY != targetOrientation)
        {
            orientation = targetOrientation;
        }

        if (Ogre::Vector3::UNIT_SCALE != targetScale)
        {
            scale = targetScale;
        }

        Ogre::MovableObject* clonedMovableObject = nullptr;

        if (nullptr != parentNode)
        {
            clonedSceneNode = parentNode->createChildSceneNode(originalGameObjectPtr->isDynamic() ? Ogre::SCENE_DYNAMIC : Ogre::SCENE_STATIC);
            // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] " + validatedName + ": clone Pos: " + Ogre::StringConverter::toString(position));
            clonedSceneNode->setName(validatedName);
            clonedSceneNode->setScale(scale);
        }
        else
        {
            clonedSceneNode = sceneManager->getRootSceneNode()->createChildSceneNode(originalGameObjectPtr->isDynamic() ? Ogre::SCENE_DYNAMIC : Ogre::SCENE_STATIC);
            // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] " + validatedName + ": clone Pos : " + Ogre::StringConverter::toString(position));
            clonedSceneNode->setName(validatedName);
            clonedSceneNode->setScale(scale);
        }

        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController]: Cloning game object name " + validatedName + " from the original name : " + originalGameObjectPtr->getName());

        if (NOWA::ITEM == originalGameObjectPtr->getType() || NOWA::SCENE_NODE == originalGameObjectPtr->getType())
        {
            clonedMovableObject = sceneManager->createItem(static_cast<Ogre::Item*>(originalMovableObject)->getMesh(), originalSceneNode->isStatic() ? Ogre::SCENE_STATIC : Ogre::SCENE_DYNAMIC);
        }

        // CUSTOM type is not cloneable, like universumcomponent etc.
        if (nullptr == clonedMovableObject)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[GameObjectController]: Cloning game object name " + validatedName + " from the original name : " + originalGameObjectPtr->getName() + " for a CUSTOM type is not possible!");
            return nullptr;
        }

        clonedMovableObject->setName(validatedName);
        clonedSceneNode->attachObject(clonedMovableObject);
        if (nullptr != clonedMovableObject)
        {
            if (NOWA::ITEM == originalGameObjectPtr->getType() || NOWA::SCENE_NODE == originalGameObjectPtr->getType())
            {
                // also clone each sub material, so that each cloned entity has its own material which can be manipulated, whithout affecting the other entities
                for (unsigned int i = 0; i < static_cast<Ogre::Item*>(originalMovableObject)->getNumSubItems(); i++)
                {
                    const auto datablock = static_cast<Ogre::Item*>(originalMovableObject)->getSubItem(i)->getDatablock();
                    const Ogre::String* datablockName = datablock->getNameStr();
                    static_cast<Ogre::Item*>(clonedMovableObject)->getSubItem(i)->setDatablock(datablock);
                }
            }
        }

        clonedSceneNode->setVisible(false);
        clonedMovableObject->setVisible(false);

        clonedMovableObject->setCastShadows(originalMovableObject->getCastShadows());
        clonedMovableObject->setQueryFlags(originalMovableObject->getQueryFlags());
        clonedMovableObject->setVisibilityFlags(originalMovableObject->getVisibilityFlags());

        // attention with: no ref by category, since each attribute, that is no reference must use boost::ref
        GameObjectPtr clonedGameObjectPtr(boost::make_shared<GameObject>(sceneManager, clonedSceneNode, clonedMovableObject, originalGameObjectPtr->getCategory(), originalGameObjectPtr->getRenderCategory(), originalGameObjectPtr->isDynamic(),
            originalGameObjectPtr->getType(), targetId));

        clonedGameObjectPtr->setName(originalGameObjectPtr->getName());

        // Store during cloning the prior id, which this game object had, in order to be able to retrieve connection of game objects when cloned
        clonedGameObjectPtr->priorId = originalGameObjectPtr->getId();

        clonedGameObjectPtr->setTagName(originalGameObjectPtr->getTagName());
        clonedGameObjectPtr->setControlledByClientID(originalGameObjectPtr->getControlledByClientID());
        clonedGameObjectPtr->setUseReflection(originalGameObjectPtr->getUseReflection());
        clonedGameObjectPtr->setGlobal(originalGameObjectPtr->getGlobal());
        clonedGameObjectPtr->setDefaultDirection(originalGameObjectPtr->getDefaultDirection());
        clonedGameObjectPtr->setGlobal(originalGameObjectPtr->getGlobal());
        clonedGameObjectPtr->setClampY(originalGameObjectPtr->getClampY());
        clonedGameObjectPtr->setReferenceId(originalGameObjectPtr->getReferenceId());
        clonedGameObjectPtr->setRenderQueueIndex(originalGameObjectPtr->getRenderQueueIndex());
        clonedGameObjectPtr->setRenderDistance(originalGameObjectPtr->getRenderDistance());
        clonedGameObjectPtr->setLodDistance(originalGameObjectPtr->getLodDistance());
        clonedGameObjectPtr->setShadowRenderingDistance(originalGameObjectPtr->getShadowRenderingDistance());
        clonedGameObjectPtr->setHideOnConnect(originalGameObjectPtr->getHideOnConnect());

        clonedGameObjectPtr->setDynamic(originalGameObjectPtr->isDynamic());

        clonedGameObjectPtr->lodLevels->setValue(originalGameObjectPtr->lodLevels->getUInt());
        clonedGameObjectPtr->lodDistance->setValue(originalGameObjectPtr->lodDistance->getReal());

        for (size_t i = 0; i < originalGameObjectPtr->dataBlocks.size(); i++)
        {
            const auto datablock = originalGameObjectPtr->dataBlocks[i];
            if (nullptr == datablock)
            {
                continue;
            }
            clonedGameObjectPtr->actualizeDatablockName(datablock->getString(), static_cast<unsigned short>(i));
        }

        if (!clonedGameObjectPtr->init())
        {
            return GameObjectPtr();
        }

        if (Ogre::Vector3::ZERO != targetPosition)
        {
            clonedGameObjectPtr->setAttributePosition(targetPosition);
        }
        else
        {
            clonedGameObjectPtr->setAttributePosition(originalGameObjectPtr->getPosition());
        }
        if (Ogre::Quaternion::IDENTITY != targetOrientation)
        {
            clonedGameObjectPtr->setAttributeOrientation(targetOrientation);
        }
        else
        {
            clonedGameObjectPtr->setAttributeOrientation(originalGameObjectPtr->getOrientation());
        }
        if (Ogre::Vector3::UNIT_SCALE != targetScale)
        {
            clonedGameObjectPtr->setAttributeScale(targetScale);
        }
        else
        {
            clonedGameObjectPtr->setAttributeScale(originalGameObjectPtr->getScale());
        }

        assert(GraphicsModule::getInstance()->isRenderThread() && "internalClone() must be called from the render thread thread!");

        // 1. Get the final transform values
        Ogre::Vector3 finalPosition = (Ogre::Vector3::ZERO != targetPosition) ? targetPosition : originalGameObjectPtr->getPosition();
        Ogre::Quaternion finalOrientation = (Ogre::Quaternion::IDENTITY != targetOrientation) ? targetOrientation : originalGameObjectPtr->getOrientation();
        Ogre::Vector3 finalScale = (Ogre::Vector3::UNIT_SCALE != targetScale) ? targetScale : originalGameObjectPtr->getScale();

        // 2. Set the transform directly on the SceneNode (Local space, or World space if parented to root)
        clonedSceneNode->setPosition(finalPosition); // Assuming this is world position, or local if parented to root
        clonedSceneNode->setOrientation(finalOrientation);
        clonedSceneNode->setScale(finalScale);

        // 3. **FORCE IMMEDIATE DERIVED TRANSFORM UPDATE** (Crucial synchronization step)
        // By accessing the derived transform, you force Ogre to calculate the world matrix immediately on the render thread.
        clonedSceneNode->_getDerivedPositionUpdated();
        clonedSceneNode->_getDerivedOrientationUpdated();
        clonedSceneNode->_getDerivedScaleUpdated();

        // Order is important since category id is generated and maybe required in postInit!
        this->registerGameObject(clonedGameObjectPtr);

        // for (auto GameObjectComponentPt)
        GameObjectComponents* gameobjectComponents = originalGameObjectPtr->getComponents();

        for (auto it = gameobjectComponents->cbegin(); it != gameobjectComponents->cend(); ++it)
        {
            const auto compPtr = std::get<COMPONENT>(*it);
            if (nullptr != compPtr)
            {
                if (compPtr->getClassName() == DatablockPbsComponent::getStaticClassName() && false == cloneDatablock)
                {
                }
                else
                {
                    compPtr->clone(clonedGameObjectPtr);
                }
            }
        }

        // Now that the gameobject has been fully created, run the post init phase
        if (false == clonedGameObjectPtr->postInit())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController]: Could not post init cloned game object: " + clonedGameObjectPtr->getSceneNode()->getName());
            return GameObjectPtr();
        }

        // here no connect disconnect, because else the original game object may be found for predecessor id etc. which would be a mess

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController]: Returning cloned game object: " + clonedGameObjectPtr->getSceneNode()->getName());
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController]: with components:");

        for (auto it = clonedGameObjectPtr->getComponents()->cbegin(); it != clonedGameObjectPtr->getComponents()->cend(); ++it)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController]: Name: " + std::get<COMPONENT>(*it)->getClassName());

            if (true == this->isSimulating)
            {
                const auto compPtr = std::get<COMPONENT>(*it);
                if (nullptr != compPtr)
                {
                    if (compPtr->getClassName() == LuaScriptComponent::getStaticClassName() || compPtr->getClassName() == NavMeshComponent::getStaticClassName())
                    {
                        compPtr->connect();
                    }
                }
            }
        }

        boost::shared_ptr<EventDataNewGameObject> newGameObjectEvent(boost::make_shared<EventDataNewGameObject>(clonedGameObjectPtr->getId()));
        AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->queueEvent(newGameObjectEvent);

        clonedGameObjectPtr->setVisible(false);

        return clonedGameObjectPtr;
    }

    // Diagnostic (Lax 2026-12-07: Level39 in NOWA-Design only ~55 logic steps a second, Level38 ~120, the exe is fast): once a second the time of
    // all game object updates and the 10 most expensive game objects with their components. Comment out to switch it off.
#define NOWA_LOGIC_UPDATE_DIAG

#ifdef NOWA_LOGIC_UPDATE_DIAG
    namespace
    {
        struct LogicUpdateDiag
        {
            std::chrono::steady_clock::time_point windowStart = std::chrono::steady_clock::now();
            unsigned int steps = 0;
            double totalMs = 0.0;
            double maxStepMs = 0.0;
            // Game object id -> accumulated milliseconds in this window
            std::unordered_map<unsigned long, double> gameObjectMs;
        };
        LogicUpdateDiag g_logicUpdateDiag;

        // Per component class, filled by GameObject::update (GameObject.cpp, NOWA_COMPONENT_UPDATE_DIAG) while the pointer below is set.
        std::unordered_map<const char*, std::pair<double, unsigned int>> g_componentUpdateDiagMap;

        // CPU time in ms that the calling thread resp. the whole process has used so far (kernel + user). Windows only, else 0.
        // Compared with the wall time of the window: logic thread CPU much lower than the wall time = the thread was waiting or
        // was pushed off its core (other busy threads), CPU close to the wall time = the code itself is that slow.
        double diagThreadCpuMs(void)
        {
#ifdef _WIN32
            FILETIME creationTime, exitTime, kernelTime, userTime;
            if (0 != GetThreadTimes(GetCurrentThread(), &creationTime, &exitTime, &kernelTime, &userTime))
            {
                const unsigned long long kernel = (static_cast<unsigned long long>(kernelTime.dwHighDateTime) << 32) | kernelTime.dwLowDateTime;
                const unsigned long long user = (static_cast<unsigned long long>(userTime.dwHighDateTime) << 32) | userTime.dwLowDateTime;
                // 100 ns units
                return static_cast<double>(kernel + user) / 10000.0;
            }
#endif
            return 0.0;
        }

        double diagProcessCpuMs(void)
        {
#ifdef _WIN32
            FILETIME creationTime, exitTime, kernelTime, userTime;
            if (0 != GetProcessTimes(GetCurrentProcess(), &creationTime, &exitTime, &kernelTime, &userTime))
            {
                const unsigned long long kernel = (static_cast<unsigned long long>(kernelTime.dwHighDateTime) << 32) | kernelTime.dwLowDateTime;
                const unsigned long long user = (static_cast<unsigned long long>(userTime.dwHighDateTime) << 32) | userTime.dwLowDateTime;
                return static_cast<double>(kernel + user) / 10000.0;
            }
#endif
            return 0.0;
        }

        double g_diagThreadCpuStartMs = -1.0;
        double g_diagProcessCpuStartMs = -1.0;
    }

    // Defined in GameObject.cpp (NOWA_COMPONENT_UPDATE_DIAG).
    extern std::unordered_map<const char*, std::pair<double, unsigned int>>* g_componentUpdateDiag;
#endif

    void GameObjectController::update(Ogre::Real dt)
    {
        this->isUpdating = true;

#ifdef NOWA_LOGIC_UPDATE_DIAG
        const auto diagStepStart = std::chrono::steady_clock::now();
        // Component timing only while simulating (logic thread only, so no lock).
        g_componentUpdateDiag = (true == this->isSimulating) ? &g_componentUpdateDiagMap : nullptr;
        if (g_diagThreadCpuStartMs < 0.0)
        {
            g_diagThreadCpuStartMs = diagThreadCpuMs();
            g_diagProcessCpuStartMs = diagProcessCpuMs();
        }
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            const auto diagObjectStart = std::chrono::steady_clock::now();
            gameObjectPtr->update(dt, false == this->isSimulating);
            g_logicUpdateDiag.gameObjectMs[gameObjectPtr->getId()] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - diagObjectStart).count();
        }
#else
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            gameObjectPtr->update(dt, false == this->isSimulating);
        }
#endif

        if (true == this->isSimulating)
        {
            for (auto it = this->movingBehaviors.cbegin(); it != this->movingBehaviors.cend(); ++it)
            {
                it->second->update(dt);
            }
        }

#ifdef NOWA_LOGIC_UPDATE_DIAG
        {
            const double stepMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - diagStepStart).count();
            g_logicUpdateDiag.steps++;
            g_logicUpdateDiag.totalMs += stepMs;
            g_logicUpdateDiag.maxStepMs = std::max(g_logicUpdateDiag.maxStepMs, stepMs);

            const auto now = std::chrono::steady_clock::now();
            if (false == this->isSimulating)
            {
                // Only the simulation is measured.
                g_logicUpdateDiag.windowStart = now;
                g_logicUpdateDiag.steps = 0;
                g_logicUpdateDiag.totalMs = 0.0;
                g_logicUpdateDiag.maxStepMs = 0.0;
                g_logicUpdateDiag.gameObjectMs.clear();
                g_componentUpdateDiagMap.clear();
                g_diagThreadCpuStartMs = diagThreadCpuMs();
                g_diagProcessCpuStartMs = diagProcessCpuMs();
            }
            else if (now - g_logicUpdateDiag.windowStart >= std::chrono::seconds(1))
            {
                std::vector<std::pair<double, unsigned long>> sorted;
                sorted.reserve(g_logicUpdateDiag.gameObjectMs.size());
                for (const auto& entry : g_logicUpdateDiag.gameObjectMs)
                {
                    sorted.emplace_back(entry.second, entry.first);
                }
                const size_t topCount = std::min(static_cast<size_t>(10), sorted.size());
                std::partial_sort(sorted.begin(), sorted.begin() + topCount, sorted.end(),
                    [](const auto& a, const auto& b)
                    {
                        return a.first > b.first;
                    });

                Ogre::String line = "[LOGIC-UPDATE] last second: steps=" + Ogre::StringConverter::toString(g_logicUpdateDiag.steps) + " game objects=" + Ogre::StringConverter::toString(this->gameObjectsList.size()) +
                                    " update sum=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_logicUpdateDiag.totalMs)) + "ms max step=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(g_logicUpdateDiag.maxStepMs)) +
                                    "ms top:";
                for (size_t i = 0; i < topCount; i++)
                {
                    GameObjectPtr diagGameObjectPtr = this->getGameObjectFromId(sorted[i].second);
                    line += " '" + (nullptr != diagGameObjectPtr ? diagGameObjectPtr->getName() : Ogre::StringConverter::toString(sorted[i].second)) + "' " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(sorted[i].first)) + "ms";
                    if (nullptr != diagGameObjectPtr)
                    {
                        line += " (";
                        const auto* components = diagGameObjectPtr->getComponents();
                        std::vector<Ogre::String> classNames;
                        for (size_t j = 0; j < components->size(); j++)
                        {
                            const Ogre::String className = std::get<COMPONENT>((*components)[j])->getClassName();
                            if (std::find(classNames.cbegin(), classNames.cend(), className) == classNames.cend())
                            {
                                line += (classNames.empty() ? "" : ",") + className;
                                classNames.emplace_back(className);
                            }
                        }
                        line += ")";
                    }
                    line += ";";
                }
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, line);

                // The same time summed up per group: game objects with the same name without the trailing _N (CoinCrown_0 .. CoinCrown_503
                // = 'CoinCrown'). Shows whether many cheap game objects together cost the time.
                std::unordered_map<Ogre::String, std::pair<double, unsigned int>> groups;
                for (const auto& entry : g_logicUpdateDiag.gameObjectMs)
                {
                    GameObjectPtr diagGameObjectPtr = this->getGameObjectFromId(entry.first);
                    Ogre::String groupName = (nullptr != diagGameObjectPtr) ? diagGameObjectPtr->getName() : Ogre::String("?");
                    const size_t underscore = groupName.find_last_of('_');
                    if (Ogre::String::npos != underscore && underscore + 1 < groupName.size() && Ogre::String::npos == groupName.find_first_not_of("0123456789", underscore + 1))
                    {
                        groupName = groupName.substr(0, underscore);
                    }
                    auto& group = groups[groupName];
                    group.first += entry.second;
                    group.second++;
                }
                std::vector<std::pair<double, Ogre::String>> sortedGroups;
                for (const auto& group : groups)
                {
                    sortedGroups.emplace_back(group.second.first, group.first);
                }
                const size_t topGroupCount = std::min(static_cast<size_t>(12), sortedGroups.size());
                std::partial_sort(sortedGroups.begin(), sortedGroups.begin() + topGroupCount, sortedGroups.end(),
                    [](const auto& a, const auto& b)
                    {
                        return a.first > b.first;
                    });
                Ogre::String groupLine = "[LOGIC-UPDATE] groups:";
                for (size_t i = 0; i < topGroupCount; i++)
                {
                    const auto& group = groups[sortedGroups[i].second];
                    groupLine += " '" + sortedGroups[i].second + "' x" + Ogre::StringConverter::toString(group.second) + " " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(sortedGroups[i].first)) + "ms;";
                }
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, groupLine);

                // Time per component class over all game objects (calls = update calls in this window).
                std::vector<std::pair<double, const char*>> sortedComponents;
                for (const auto& entry : g_componentUpdateDiagMap)
                {
                    sortedComponents.emplace_back(entry.second.first, entry.first);
                }
                const size_t topComponentCount = std::min(static_cast<size_t>(15), sortedComponents.size());
                std::partial_sort(sortedComponents.begin(), sortedComponents.begin() + topComponentCount, sortedComponents.end(),
                    [](const auto& a, const auto& b)
                    {
                        return a.first > b.first;
                    });
                Ogre::String componentLine = "[LOGIC-UPDATE] components:";
                for (size_t i = 0; i < topComponentCount; i++)
                {
                    Ogre::String className = sortedComponents[i].second;
                    // MSVC: "class NOWA::LuaScriptComponent" -> "LuaScriptComponent"
                    const size_t colon = className.find_last_of(':');
                    if (Ogre::String::npos != colon)
                    {
                        className = className.substr(colon + 1);
                    }
                    const auto& entry = g_componentUpdateDiagMap[sortedComponents[i].second];
                    componentLine += " " + className + " " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(sortedComponents[i].first)) + "ms/" + Ogre::StringConverter::toString(entry.second) + " calls;";
                }
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, componentLine);

                // CPU time against wall time of this window.
                const double windowWallMs = std::chrono::duration<double, std::milli>(now - g_logicUpdateDiag.windowStart).count();
                const double threadCpuMs = diagThreadCpuMs() - g_diagThreadCpuStartMs;
                const double processCpuMs = diagProcessCpuMs() - g_diagProcessCpuStartMs;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[LOGIC-UPDATE] cpu: window=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(windowWallMs)) + "ms logic thread cpu=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(threadCpuMs)) +
                        "ms process cpu=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(processCpuMs)) + "ms (= " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(windowWallMs > 0.0 ? processCpuMs / windowWallMs : 0.0)) +
                        " cores busy of " + Ogre::StringConverter::toString(std::thread::hardware_concurrency()) + ") lua heap=" + Ogre::StringConverter::toString(lua_gc(LuaScriptApi::getInstance()->getLua(), LUA_GCCOUNT, 0)) + "KB");

                // Heap speed test: 10000 x new/delete of a small string, like Lua, luabind, closures and Ogre::String concatenations do all the
                // time. In the game (PrehistoricLax.exe) per call Lua was 2-3x, AiLua 7x and AnimationComponentV2 6x faster than in NOWA-Design,
                // while pure arithmetic components (TransformComponent, ProceduralBlockComponent) took the same time. A slow heap explains that
                // (e.g. a debugger attached = Windows debug heap, or page heap / Application Verifier for NOWA_Design.exe).
                {
                    static volatile size_t diagAllocSink = 0;
                    const auto allocStart = std::chrono::steady_clock::now();
                    for (int i = 0; i < 10000; i++)
                    {
                        Ogre::String* diagString = new Ogre::String(48, 'x');
                        diagAllocSink = diagAllocSink + diagString->size();
                        delete diagString;
                    }
                    const double allocNs = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - allocStart).count() / 10000.0;
                    bool debuggerPresent = false;
#ifdef _WIN32
                    debuggerPresent = (0 != IsDebuggerPresent());
#endif
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                        "[LOGIC-UPDATE] heap: " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(allocNs)) + "ns per new+delete, debugger attached=" + Ogre::StringConverter::toString(debuggerPresent));
                }

                // Fixed Lua benchmark, independent of the game state (where the player is, which enemy attacks): pure Lua tables and math plus
                // 500 luabind Vector3 constructions. The same chunk in NOWA-Design and in the game: same time = the Lua VM and luabind are equally
                // fast and the scripts do more work in the editor, different time = the environment (Lua state, allocator) is slower.
                {
                    static const char* luaBenchChunk = "local t = {} "
                                                       "for i = 1, 2000 do t[i] = { x = i, y = i * 2 } end "
                                                       "local s = 0 "
                                                       "for i = 1, 2000 do s = s + t[i].x * 0.5 + math.sqrt(t[i].y) end "
                                                       "local v = nil "
                                                       "for i = 1, 500 do v = Vector3(i, i, i) end "
                                                       "return s";
                    lua_State* lua = LuaScriptApi::getInstance()->getLua();
                    const int top = lua_gettop(lua);
                    const auto luaStart = std::chrono::steady_clock::now();
                    const int result = luaL_dostring(lua, luaBenchChunk);
                    const double luaMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - luaStart).count();
                    Ogre::String luaError;
                    if (0 != result && lua_isstring(lua, -1))
                    {
                        luaError = Ogre::String(" error: ") + lua_tostring(lua, -1);
                    }
                    lua_settop(lua, top);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[LOGIC-UPDATE] lua bench: " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(luaMs)) + "ms" + luaError);
                }

                g_logicUpdateDiag.windowStart = now;
                g_logicUpdateDiag.steps = 0;
                g_logicUpdateDiag.totalMs = 0.0;
                g_logicUpdateDiag.maxStepMs = 0.0;
                g_logicUpdateDiag.gameObjectMs.clear();
                g_componentUpdateDiagMap.clear();
                g_diagThreadCpuStartMs = diagThreadCpuMs();
                g_diagProcessCpuStartMs = diagProcessCpuMs();
            }
        }
#endif

        this->isUpdating = false;

        // Flush any GameObjects registered from the render thread during iteration.
        // In the vast majority of frames this queue is empty — try_dequeue returns
        // immediately with false and costs nothing.
        GameObjectPtr pending;
        while (this->pendingRegisterQueue.try_dequeue(pending))
        {
            this->gameObjectsList.push_back(pending);
        }

        // Looks if there are some GameObjects to delete post mortem and deletes them
        // this has been solved this way because a distributed component cannot delete its whole game object within its class
        // therefore it must not be deleted immediately but after the update process is done (post mortem)
        if (false == this->delayedDeleterList.empty())
        {
            for (auto it = this->delayedDeleterList.cbegin(); it != this->delayedDeleterList.cend();)
            {
                GameObjectPtr gameObjectPtr = this->getGameObjectFromId(*it);

                if (nullptr != gameObjectPtr)
                {
                    // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] Deleting delayed gameobject: " + gameObjectPtr->getName());
                    this->deleteGameObjectImmediately(gameObjectPtr);
                    it = this->delayedDeleterList.erase(it);
                }
                else
                {
                    ++it;
                }
            }
            this->delayedDeleterList.clear();
        }
    }

    GameObjectPtr GameObjectController::getGameObjectFromId(const unsigned long id) const
    {
        // find the GameObject
        GameObjects::const_iterator it = this->gameObjects->find(id);
        // if the object cannot be found beyond the active object, search for it in the passive objects
        if (it != this->gameObjects->end())
        {
            return it->second;
        }

        return GameObjectPtr();
    }

    std::vector<unsigned long> GameObjectController::getAllGameObjectIds(void)
    {
        std::vector<unsigned long> gameObjectIds(this->gameObjects->size());
        int i = 0;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            gameObjectIds[i++] = gameObjectPtr->getId();
        }

        return gameObjectIds;
    }

    GameObjectPtr GameObjectController::getClonedGameObjectFromPriorId(const unsigned long priorId) const
    {
        // 0 is "no game object" (e.g. an unset waypoint). Every game object loaded from a scene has the prior id 0, so without this check a
        // random one of them was returned.
        if (0 == priorId)
        {
            return GameObjectPtr();
        }

        // Search by prior id, maybe this game object was another one in a previous life before he has been cloned so get it!
        for (auto it2 = this->gameObjects->cbegin(); it2 != this->gameObjects->cend(); ++it2)
        {
            // Note: This function may take longer to find the object, but it is rarely called, since in most cases the GO will be found, only when cloned, this will be necessary
            if (it2->second->priorId == priorId)
            {
                // blur the trace -> no because, else its not possible to e.g. when having waypoints copied, in which a waypoint is used twice to close a circle, to get the prior object
                // it2->second->priorId = 0;
                // Proceed a search for the game object, that had this prior id, but has now a new one and get it!
                return getGameObjectFromId(it2->second->getId());
            }
        }
        return GameObjectPtr();
    }

    void GameObjectController::registerGameObject(GameObjectPtr gameObjectPtr)
    {
        this->alreadyDestroyed = false;

        const auto result = this->gameObjects->emplace(gameObjectPtr->getId(), gameObjectPtr);

        if (true == result.second)
        {
            // Guard: if render thread triggers registerGameObject while main thread
            // is iterating gameObjectsList, a push_back reallocation corrupts the
            // range-for iterators. Defer via the lock-free queue in that case.
            if (true == this->isUpdating)
            {
                // Lock-free enqueue — safe from render thread.
                this->pendingRegisterQueue.enqueue(gameObjectPtr);
            }
            else
            {
                this->gameObjectsList.push_back(gameObjectPtr);
            }
        }

        this->registerType(gameObjectPtr, gameObjectPtr->category->getListSelectedValue(), gameObjectPtr->renderCategory->getListSelectedValue());

        if (true == this->bAddListenerFirstTime)
        {
            AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &GameObjectController::deleteJointDelegate), EventDataDeleteJoint::getStaticEventType());
            this->bAddListenerFirstTime = false;
        }
    }

    const OgreNewt::MaterialID* GameObjectController::getMaterialID(GameObject* gameObject, OgreNewt::World* ogreNewt)
    {
        Ogre::String name = gameObject->getName();
        Ogre::String category = gameObject->getCategory();
        OgreNewt::MaterialID* pMaterialID;
        // if its the default category get the world default category, which can be used for everything
        if ("Default" == gameObject->getCategory())
        {
            std::map<Ogre::String, OgreNewt::MaterialID*>::const_iterator it = this->materialIDMap.find(category);
            if (it == this->materialIDMap.end())
            {
                pMaterialID = const_cast<OgreNewt::MaterialID*>(ogreNewt->getDefaultMaterialID());
                this->materialIDMap.insert(std::make_pair(gameObject->getCategory(), pMaterialID));
            }
            else
            {
                pMaterialID = this->materialIDMap.find(gameObject->getCategory())->second;
            }
            return pMaterialID;
        }

        std::map<Ogre::String, OgreNewt::MaterialID*>::const_iterator it = this->materialIDMap.find(category);

        // if the type is not in the map, then its a new type, add a new material ID for collision
        if (it == this->materialIDMap.end())
        {
            pMaterialID = new OgreNewt::MaterialID(ogreNewt);
            this->materialIDMap.insert(std::make_pair(gameObject->getCategory(), pMaterialID));

            AppStateManager::getSingletonPtr()->getOgreNewtModule()->setMaterialIdForDebugger(pMaterialID);
        }
        else
        {
            pMaterialID = this->materialIDMap.find(gameObject->getCategory())->second;
        }
        return pMaterialID;
    }

    const OgreNewt::MaterialID* GameObjectController::getMaterialIDFromCategory(const Ogre::String& category, OgreNewt::World* ogreNewt)
    {
        // if its the default category get the world default category, which can be used for everything
        /*	if ("Default" == category)
            {
                return ogreNewt->getDefaultMaterialID();
            }*/
        OgreNewt::MaterialID* pMaterialID = nullptr;
        std::map<Ogre::String, OgreNewt::MaterialID*>::const_iterator it = this->materialIDMap.find(category);
        // if there is the corresponding category, deliver it, else deliver nullptr
        if (it != this->materialIDMap.end())
        {
            pMaterialID = it->second;
        }
        else
        {
            pMaterialID = new OgreNewt::MaterialID(ogreNewt);
            this->materialIDMap.insert(std::make_pair(category, pMaterialID));
        }
        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] A material for the category id: " + category + " does not exist!");
        return pMaterialID;
    }

    void GameObjectController::destroyContent(const std::vector<Ogre::String>& excludeGameObjectNames)
    {
        if (false == this->alreadyDestroyed)
        {
            AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &GameObjectController::deleteJointDelegate), EventDataDeleteJoint::getStaticEventType());

            this->bIsDestroying = true;
            auto it = this->materialIDMap.begin();
            while (it != this->materialIDMap.end())
            {
                delete it->second;
                it->second = nullptr;
                ++it;
            }
            this->materialIDMap.erase(this->materialIDMap.begin(), this->materialIDMap.end());
            this->materialIDMap.clear();

            this->managedLuaScripts.clear();

            AppStateManager::getSingletonPtr()->getScriptEventManager()->destroyContent();

            // Attention: First disconnect ALL game objects, then destroy them. Previously each game object was disconnected and destroyed
            // in the same loop iteration. Components reference other game objects (e.g. CameraBehaviorComponent -> camera behavior owned by
            // the CameraManager, which is deleted when the camera game object is destroyed), so a game object destroyed early left dangling
            // pointers in game objects disconnected later.
            if (true == this->isSimulating)
            {
                for (const auto& gameObjectPtr : this->gameObjectsList)
                {
                    gameObjectPtr->disconnect();
                }
            }

            // do not delete with iterator since the iterator changes then during the loop
            for (const auto& gameObjectPtr : this->gameObjectsList)
            {
                bool canDestroy = true;
                // Do not destroy game object, that are excluded from destruction (which is seldom the case and optional)
                for (auto it2 = excludeGameObjectNames.begin(); it2 != excludeGameObjectNames.end();)
                {
                    if (gameObjectPtr->getName() == *it2)
                    {
                        canDestroy = false;
                        it2 = const_cast<std::vector<Ogre::String>&>(excludeGameObjectNames).erase(it2);
                        break;
                    }
                    else
                    {
                        ++it2;
                    }
                }

                if (true == canDestroy)
                {
                    boost::shared_ptr<EventDataDeleteGameObject> deleteGameObjectEvent(boost::make_shared<EventDataDeleteGameObject>(gameObjectPtr->getId()));
                    AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->queueEvent(deleteGameObjectEvent);
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] Deleting gameobject: " + gameObjectPtr->getName());

                    gameObjectPtr->destroy();
                }
            }

            // Joints must be destroyed here, because a joint depends on its 2 bodies, which must live at this point, so this must be called, before the destructors of all components are called!
            // this->disconnectJoints();
            this->jointComponentMap.clear();
            this->playerControllerComponentMap.clear();
            this->physicsCompoundConnectionComponentMap.clear();
            this->commandModule.clear(); // Must be cleared, because shared ptr's are used and GOC lives to long, because its a singleton

            this->vehicleCollisionMap.clear();
            this->tempVehicleObjectMap.clear();
            this->vehicleChildTempMap.clear();
            this->delayedDeleterList.clear();
            this->triggeredGameObjects.clear();
            this->movingBehaviors.clear();
            this->gameObjectsList.clear();
            this->gameObjectsList.shrink_to_fit();
            this->shiftIndex = 0;
            this->triggerUpdateTimer = 0.0f;
            this->sphereQueryUpdateFrequency = 0.5f;
            this->isSimulating = false;
            this->isUpdating = false;

            // delete the sphere scene query
            if (nullptr != this->currentSceneManager)
            {
                if (this->sphereSceneQuery)
                {
                    auto queryToDestroy = this->sphereSceneQuery;
                    auto sceneManager = this->currentSceneManager;

                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager, queryToDestroy]()
                    {
                        sceneManager->destroyQuery(queryToDestroy);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObjectController::internalClone::Destroy sphere query");

                    this->sphereSceneQuery = nullptr;
                }
                this->currentSceneManager = nullptr;

                this->detachAndDestroyAllTriggerObserver();
            }

            // this->pActiveGameObjects->erase(this->pActiveGameObjects->begin(), this->pActiveGameObjects->end());
            this->gameObjects->clear();
            this->typeDBMap.clear();
            this->renderTypeDBMap.clear();
            this->shiftIndex = 0;
            this->renderShiftIndex = 0;
            this->triggeredGameObjects.clear();

            this->destroyAllSharedWidgets();

            // All GameObject destructors have run by now, so every DestroyCommand they enqueued
            // sits in the destroy ring buffer. Those are deferred by NUM_DESTROY_SLOTS rendered
            // frames by design - but the app state is about to destroy its scene manager, and no
            // further frames will be rendered with it. Drain them here so they still run while
            // their captured scene nodes, movable objects and scene manager are alive.
            NOWA::GraphicsModule::getInstance()->drainAllDestroyCommands();

            this->alreadyDestroyed = true;
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Cannot destroy content, as it is already destroyed!");
        }

        this->bIsDestroying = false;
        this->bAddListenerFirstTime = true;
    }

    void GameObjectController::undo(void)
    {
        if (false == AppStateManager::getSingletonPtr()->getGameProgressModule(this->appStateName)->bSceneLoading && false == this->bIsDestroying)
        {
            NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
            auto ptrFunction = [this]()
            {
                this->commandModule.undo();
            };
            NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
            delayProcess->attachChild(closureProcess);
            NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
        }
    }

    void GameObjectController::undoAll(void)
    {
        const bool sceneLoading = AppStateManager::getSingletonPtr()->getGameProgressModule(this->appStateName)->bSceneLoading;
        if (false == sceneLoading && false == this->bIsDestroying && false == Core::getSingletonPtr()->getIsGame())
        {
            NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
            auto ptrFunction = [this]()
            {
                this->commandModule.undoAll();
            };
            NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
            delayProcess->attachChild(closureProcess);
            NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
        }
        else if (false == Core::getSingletonPtr()->getIsGame())
        {
            // Attention: a skipped restore leaves every runtime value in the editor, the next save writes them into the scene files and the next
            // simulation start takes them as its snapshot. That must never be silent.
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] undoAll SKIPPED, the snapshot of the simulation start is NOT restored! sceneLoading: " + Ogre::StringConverter::toString(sceneLoading) +
                                                                                    " destroying: " + Ogre::StringConverter::toString(this->bIsDestroying) + ". Do not save the scene now.");
        }
    }

    void GameObjectController::redo(void)
    {
        if (false == AppStateManager::getSingletonPtr()->getGameProgressModule(this->appStateName)->bSceneLoading && false == this->bIsDestroying)
        {
            NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
            auto ptrFunction = [this]()
            {
                this->commandModule.redo();
            };
            NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
            delayProcess->attachChild(closureProcess);
            NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
        }
    }

    void GameObjectController::redoAll(void)
    {
        if (false == AppStateManager::getSingletonPtr()->getGameProgressModule(this->appStateName)->bSceneLoading && false == this->bIsDestroying)
        {
            NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
            auto ptrFunction = [this]()
            {
                this->commandModule.redoAll();
            };
            NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
            delayProcess->attachChild(closureProcess);
            NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
        }
    }

    bool GameObjectController::getIsSimulating(void) const
    {
        return this->isSimulating;
    }

    void GameObjectController::deleteGameObjectImmediately(GameObjectPtr gameObjectPtr)
    {
#ifdef NOWA_DELETE_TIMING
        auto deleteTimingLast = std::chrono::steady_clock::now();
        const auto deleteTimingStart = deleteTimingLast;
        Ogre::String deleteTimingText;
        auto deleteTimingStage = [&deleteTimingLast, &deleteTimingText](const char* stage)
        {
            const auto now = std::chrono::steady_clock::now();
            deleteTimingText += Ogre::String(" ") + stage + "=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(now - deleteTimingLast).count()));
            deleteTimingLast = now;
        };
        const Ogre::String deleteTimingName = gameObjectPtr->getName();
#endif
        // Stop the physics thread from touching this game object before ANYTHING is torn down.
        // The Newton world runs on its own thread and calls each physics component's force and torque
        // callback; destroying the component while such a call is in flight crashes with an access
        // violation. setActivated(false) syncs with the physics thread and unbinds that callback, so
        // afterwards the object is inert and safe to destroy.
        unsigned int physicsComponentIndex = 0;
        boost::shared_ptr<PhysicsComponent> physicsCompPtr = nullptr;
        do
        {
            physicsCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponentWithOccurrence<PhysicsComponent>(physicsComponentIndex));
            if (nullptr != physicsCompPtr)
            {
                physicsCompPtr->setActivated(false);
                physicsComponentIndex++;
            }
        } while (nullptr != physicsCompPtr);

#ifdef NOWA_DELETE_TIMING
        deleteTimingStage("physicsDeactivate");
#endif

        // Attention: was gameObjectPtr->setVisible(false), which is a blocking round trip to the render thread: the logic thread waits until
        // the running frame is finished, measured 3-4 ms per game object. Several coins picked up in the same frame stalled the logic thread
        // for 10+ ms, the interpolation ran dry and the picture stuttered.
        // Non blocking now. Safe, because commands run at the top of the render loop (processAllCommands), while destroy() below is deferred
        // by several rendered frames (enqueueDestroy ring buffer) - the node still exists when this command runs.
        // The query flags are cleared as well, so that scene queries (e.g. the AreaOfInterestComponent's sphere query, which runs on the render
        // thread) no longer report the dying game object until it is destroyed.
        //
        // The command also keeps the game object itself alive until it ran. The render thread may be inside a frame right now, e.g. in the
        // AreaOfInterestComponent's sphere query, and the movable object still carries the GameObject* as user any. Without the copy, the
        // game object would be freed at the end of this function, in the middle of that frame. From the next frame on, the query flags are 0
        // and the user any is cleared, so no query returns it anymore. The copy is then handed back to the logic thread, so the destructor
        // still runs on the logic thread as before, only one frame later.
        GameObjectPtr keepAlivePtr = gameObjectPtr;
        Ogre::SceneNode* sceneNode = gameObjectPtr->getSceneNode();
        NOWA::GraphicsModule::RenderCommand hideCommand = [sceneNode, keepAlivePtr]() mutable
        {
            if (nullptr != sceneNode)
            {
                for (size_t i = 0; i < sceneNode->numAttachedObjects(); i++)
                {
                    Ogre::MovableObject* movableObject = sceneNode->getAttachedObject(i);
                    movableObject->setQueryFlags(0);
                    movableObject->setVisible(false);
                    movableObject->getUserObjectBindings().clear();
                }
                sceneNode->setVisible(false);
            }

            // Moved, not copied: the logic command must hold the last reference, else the destructor could run here on the render thread.
            NOWA::AppStateManager::LogicCommand releaseCommand = [releasePtr = std::move(keepAlivePtr)]() mutable
            {
                releasePtr.reset();
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(releaseCommand));
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(hideCommand), "GameObjectController::deleteGameObjectImmediately hide");

        this->freeCategoryFromGameObject(gameObjectPtr->getCategory());
        this->freeRenderCategoryFromGameObject(gameObjectPtr->getRenderCategory());
        unsigned long id = gameObjectPtr->getId();

        // Remove from flat list: swap with last element, then pop - O(1), no shifting
        for (size_t i = 0; i < this->gameObjectsList.size(); ++i)
        {
            if (this->gameObjectsList[i].get() == gameObjectPtr.get())
            {
                this->gameObjectsList[i] = std::move(this->gameObjectsList.back());
                this->gameObjectsList.pop_back();
                break;
            }
        }

#ifdef NOWA_DELETE_TIMING
        deleteTimingStage("hideAndLists");
#endif

        boost::shared_ptr<EventDataDeleteGameObject> deleteGameObjectEvent(boost::make_shared<EventDataDeleteGameObject>(id));
        AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->triggerEvent(deleteGameObjectEvent);
#ifdef NOWA_DELETE_TIMING
        deleteTimingStage("deleteEventListeners");
#endif
        this->gameObjects->erase(id);
        this->triggeredGameObjects.erase(id);
        this->movingBehaviors.erase(id);
        gameObjectPtr->destroy();
#ifdef NOWA_DELETE_TIMING
        deleteTimingStage("destroy");
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[DELETE-TIMING] deleteGameObjectImmediately '" + deleteTimingName +
                "' total=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - deleteTimingStart).count())) + "ms" + deleteTimingText);
#endif
    }

    void GameObjectController::deleteGameObjectImmediately(unsigned long id)
    {
        GameObjects::const_iterator it = this->gameObjects->find(id);
        if (it != this->gameObjects->end())
        {
            this->deleteGameObjectImmediately(it->second);
        }
    }

    void GameObjectController::deleteGameObject(const unsigned long id)
    {
        boost::shared_ptr<EventDataDeleteGameObject> deleteGameObjectEvent(boost::make_shared<EventDataDeleteGameObject>(id));
        AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->queueEvent(deleteGameObjectEvent);
        // Do net delete immediately but push it to another list to delete later after the update process is done
        /*NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.25f));
        delayProcess->attachChild(NOWA::ProcessPtr(new DeleteDelayedProcess(this->appStateName, id)));
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);*/

        this->delayedDeleterList.emplace(id);
    }

    void GameObjectController::deleteGameObjectWithUndo(const unsigned long id)
    {
        std::vector<unsigned long> gameObjectIds = {id};

        // Do net delete immediately but push it to another list to delete later after the update process is done
        // boost::shared_ptr<EventDataDeleteGameObject> deleteGameObjectEvent(boost::make_shared<EventDataDeleteGameObject>(id));
        // AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->queueEvent(deleteGameObjectEvent);

        if (nullptr == this->deleteGameObjectsUndoCommand)
        {
            this->deleteGameObjectsUndoCommand = std::make_shared<DeleteGameObjectsUndoCommand>(this->appStateName, gameObjectIds);
            this->commandModule.pushCommand(this->deleteGameObjectsUndoCommand);
        }
        else
        {
            // Only push, if its not the same id, this could happen if, e.g. using a contact solver a game object is hit x-times, but deletion is done with delay,
            // so it could be, that the same game object will be pushed x-times and also deleted x-times, so undo would not be possible anymore
            if (id != this->deleteGameObjectsUndoCommand->getIds().front())
            {
                this->deleteGameObjectsUndoCommand.reset();
                this->deleteGameObjectsUndoCommand = std::make_shared<DeleteGameObjectsUndoCommand>(this->appStateName, gameObjectIds);
                this->commandModule.pushCommand(this->deleteGameObjectsUndoCommand);
            }
        }
    }

    void GameObjectController::snapshotGameObjects(bool newRun)
    {
        // Attention: a scene change while simulating destroys the content of the old scene, and with it the undo stack (commandModule.clear in
        // destroyContent). The snapshot of the start was gone, only the one of the new scene was restored when stopping. The global game objects
        // (global.scene, e.g. the player with his ParticleFxComponents and SpeechBubbleComponent) survive a scene change though, with all values
        // Lua had set at runtime. The snapshot of the new scene took these over, stopping restored them and saving any scene wrote them into
        // global.scene: dust, glitter, vomit, speech bubble activated in every game afterwards. So the global game objects are remembered at the
        // start by the user and every later snapshot of this run uses them.
        if (true == newRun)
        {
            this->globalGameObjectNodesAtSimulationStart.clear();

            rapidxml::xml_document<> doc;
            rapidxml::xml_node<>* nodesXML = doc.allocate_node(rapidxml::node_element, "nodes");
            DotSceneExportModule dotSceneExportModule;
            for (const unsigned long id : this->getAllGameObjectIds())
            {
                GameObjectPtr gameObjectPtr = this->getGameObjectFromId(id);
                if (nullptr != gameObjectPtr && true == gameObjectPtr->getGlobal())
                {
                    dotSceneExportModule.exportNode(gameObjectPtr->getSceneNode(), nodesXML, doc, true, false);
                }
            }
            doc.append_node(nodesXML);

            std::ostrstream out;
            out << doc;
            out << '\0';
            const Ogre::String globalNodes = out.str();

            // Only the inner nodes, the snapshot puts them into its own <nodes> element
            const size_t startPosition = globalNodes.find("<nodes>");
            const size_t endPosition = globalNodes.rfind("</nodes>");
            if (Ogre::String::npos != startPosition && Ogre::String::npos != endPosition && endPosition > startPosition)
            {
                this->globalGameObjectNodesAtSimulationStart = globalNodes.substr(startPosition + 7, endPosition - startPosition - 7);
            }

            this->commandModule.pushCommand(std::make_shared<SnapshotGameObjectsCommand>(this->appStateName));
        }
        else
        {
            this->commandModule.pushCommand(std::make_shared<SnapshotGameObjectsCommand>(this->appStateName, this->globalGameObjectNodesAtSimulationStart));
        }

#ifdef NOWA_SNAPSHOT_DIAG
        snapshotDiagLogGlobals(this->appStateName, true == newRun ? "snapshot (user start)" : "snapshot (scene change, globals of the start used)");
#endif

        // Procedure as follows:
        // Before all game objects gets connected (simulation start)
        // Snapshot is created of all game objects: saving current attribute values for all game objects
        // If all game objects gets disconnected (simulation ended)
        // Undo is called, so that all game objects are processed and their attributes just loaded (init function) not set!
        // Internally each attributes stores in its changed flag. Tthat is, if during the simulation any attribute has changed since last snapshot.
        // For all game object's and components attributes which have the changed flag set, actualizeValue is called with the value from the snapshot (resetting everything)
        // If some game objects have gone missing (deleted during simulation, e.g. enemy killed), they will be restored fully again.
        // The changed flags will be reset (set to false)
    }

    void GameObjectController::deleteGameObject(GameObjectPtr gameObjectPtr)
    {
        // Do net delete immediately but push it to another list to delete later after the update process is done
        /*NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(0.2f));
        delayProcess->attachChild(NOWA::ProcessPtr(new DeleteDelayedProcess(this->appStateName, gameObjectPtr->getId())));
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);*/
        this->freeCategoryFromGameObject(gameObjectPtr->getCategory());
        this->freeRenderCategoryFromGameObject(gameObjectPtr->getRenderCategory());
        this->deleteGameObject(gameObjectPtr->getId());
    }

    void GameObjectController::deleteDelayedGameObject(const unsigned long id, Ogre::Real timeOffsetSec)
    {
        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(timeOffsetSec));
        delayProcess->attachChild(NOWA::ProcessPtr(new DeleteDelayedProcess(this->appStateName, id)));
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
    }

    void GameObjectController::addJointComponent(boost::weak_ptr<JointComponent> jointCompWeakPtr)
    {
        JointCompPtr jointCompPtr = NOWA::makeStrongPtr(jointCompWeakPtr);
        if (nullptr != jointCompPtr)
        {
            if (0 == jointCompPtr->getId())
            {
                return;
            }
            auto existingJointCompPtr = this->jointComponentMap.find(jointCompPtr->getId());
            if (existingJointCompPtr == this->jointComponentMap.cend())
            {
                this->jointComponentMap.insert(std::make_pair(jointCompPtr->getId(), jointCompPtr));
            }
        }
    }

    void GameObjectController::removeJointComponent(const unsigned long id)
    {
        if (0 == id)
        {
            return;
        }
        auto it = this->jointComponentMap.find(id);
        if (it != this->jointComponentMap.end())
        {
            this->jointComponentMap.erase(it);
        }
    }

    void GameObjectController::internalRemoveJointComponentBreakJointChain(const unsigned long jointId, std::unordered_set<unsigned long>& visitedJoints)
    {
        if (0 == jointId || visitedJoints.find(jointId) != visitedJoints.end())
        {
            return;
        }

        visitedJoints.insert(jointId); // Mark this joint as visited

        auto it = this->jointComponentMap.find(jointId);
        if (it != this->jointComponentMap.end())
        {
            auto predecessorJointCompPtr = NOWA::makeStrongPtr(this->getJointComponent(it->second->getPredecessorId()));
            if (nullptr != predecessorJointCompPtr)
            {
                predecessorJointCompPtr->releaseJoint();
                this->internalRemoveJointComponentBreakJointChain(predecessorJointCompPtr->getPredecessorId(), visitedJoints);
                this->internalRemoveJointComponentBreakJointChain(predecessorJointCompPtr->getTargetId(), visitedJoints);
            }
            else
            {
                // Search for the joint component that points to the removed one
                for (auto it2 = this->jointComponentMap.cbegin(); it2 != this->jointComponentMap.cend(); ++it2)
                {
                    if (it->second->getPredecessorId() == jointId)
                    {
                        auto predecessorJointCompPtr = NOWA::makeStrongPtr(this->getJointComponent(it->second->getPredecessorId()));
                        predecessorJointCompPtr->releaseJoint();
                        this->internalRemoveJointComponentBreakJointChain(predecessorJointCompPtr->getPredecessorId(), visitedJoints);
                        this->internalRemoveJointComponentBreakJointChain(predecessorJointCompPtr->getTargetId(), visitedJoints);
                    }
                }
            }
        }
    }

    void GameObjectController::removeJointComponentBreakJointChain(const unsigned long jointId)
    {
        std::unordered_set<unsigned long> visitedJoints;
        internalRemoveJointComponentBreakJointChain(jointId, visitedJoints);
    }

    void GameObjectController::deleteJointDelegate(EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataDeleteJoint> castEventData = boost::static_pointer_cast<NOWA::EventDataDeleteJoint>(eventData);

        auto jointCompPtr = NOWA::makeStrongPtr(this->getJointComponent(castEventData->getJointId()));
        if (nullptr != jointCompPtr)
        {
            jointCompPtr->releaseJoint();
            std::unordered_set<unsigned long> visitedJoints;
            this->internalRemoveJointComponentBreakJointChain(jointCompPtr->getPredecessorId(), visitedJoints);
            this->internalRemoveJointComponentBreakJointChain(jointCompPtr->getTargetId(), visitedJoints);
        }
    }

    boost::weak_ptr<JointComponent> GameObjectController::getJointComponent(const unsigned long id) const
    {
        if (0 == id)
        {
            return boost::weak_ptr<JointComponent>();
        }
        // First try: search by id
        auto it = this->jointComponentMap.find(id);
        if (it != this->jointComponentMap.end())
        {
            // assert(id != it->second->getId() && "Id and predecessorJointCompPtr are the same!");
            return it->second;
        }
        // Nothing found, next try: search by prior id, maybe this joint was another one in a previous life before he has been cloned so get him!
        for (auto it = this->jointComponentMap.cbegin(); it != this->jointComponentMap.cend(); ++it)
        {
            if (it->second->getPriorId() == id)
            {
                // blur the trace --> No do not blur the trace, else other game objects with joints, that are referring to this id, would not able to set this joint as predecessor!
                // For example a catapult with 4 wheels, where each wheel does reference the catapult!
                // it->second->internalSetPriorId(0);

                // assert(id != it->second->getId() && "Id and predecessorJointCompPtr are the same!");
                return it->second;
            }
        }

        return boost::weak_ptr<JointComponent>();
    }

    void GameObjectController::addPlayerController(boost::weak_ptr<PlayerControllerComponent> playerControllerCompWeakPtr)
    {
        PlayerControllerCompPtr playerControllerCompPtr = NOWA::makeStrongPtr(playerControllerCompWeakPtr);
        if (nullptr != playerControllerCompPtr)
        {
            if (0 == playerControllerCompPtr->getOwner()->getId())
            {
                return;
            }
            auto existingPlayerControllerCompPtr = this->playerControllerComponentMap.find(playerControllerCompPtr->getOwner()->getId());
            if (existingPlayerControllerCompPtr == this->playerControllerComponentMap.cend())
            {
                this->playerControllerComponentMap.insert(std::make_pair(playerControllerCompPtr->getOwner()->getId(), playerControllerCompPtr));
            }
        }
    }

    void GameObjectController::removePlayerController(const unsigned long id)
    {
        if (0 == id)
        {
            return;
        }

        if (true == this->bIsDestroying)
        {
            return;
        }

        auto it = this->playerControllerComponentMap.find(id);
        if (it != this->playerControllerComponentMap.end())
        {
            it->second->setActivated(false);
            this->playerControllerComponentMap.erase(it);
        }
    }

    void GameObjectController::activatePlayerController(bool active, const unsigned long gameObjectId, const unsigned long cameraGameObjectId, bool onlyOneActive, std::source_location location)
    {
        const Ogre::String callerInfo = Ogre::String(location.file_name()) + ":" + Ogre::StringConverter::toString(static_cast<int>(location.line())) + " [" + location.function_name() + "]";

        this->activatePlayerControllerImpl(active, gameObjectId, cameraGameObjectId, onlyOneActive, callerInfo);
    }

    // --- Lua entry point: receives caller string from lua_getinfo ---
    void GameObjectController::activatePlayerController(bool active, const unsigned long gameObjectId, const unsigned long cameraGameObjectId, bool onlyOneActive, const Ogre::String& luaCallerInfo)
    {
        this->activatePlayerControllerImpl(active, gameObjectId, cameraGameObjectId, onlyOneActive, luaCallerInfo);
    }

    // --- Shared implementation ---
    void GameObjectController::activatePlayerControllerImpl(bool active, const unsigned long gameObjectId, const unsigned long cameraGameObjectId, bool onlyOneActive, const Ogre::String& callerInfo)
    {
        if (true == onlyOneActive)
        {
            for (auto it = this->playerControllerComponentMap.begin(); it != this->playerControllerComponentMap.end(); it++)
            {
                it->second->getOwner()->selected = false;

                if (nullptr != it->second->getCameraBehaviorComponent() && 0 == cameraGameObjectId)
                {
                    const auto inputDeviceCompPtr = NOWA::makeStrongPtr(it->second->getOwner()->getComponent<InputDeviceComponent>());
                    if (nullptr != inputDeviceCompPtr)
                    {
                        inputDeviceCompPtr.get()->setActivated(false);
                    }
                    it->second->getCameraBehaviorComponent()->setActivated(false);
                }
            }
        }

        auto existingIt = this->playerControllerComponentMap.find(gameObjectId);

        if (existingIt == this->playerControllerComponentMap.cend())
        {
            /*Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL , "[IMPORTANT] activatePlayerController: gameObject id=" + Ogre::StringConverter::toString(gameObjectId) +
                                                            " NOT in playerControllerComponentMap (missing PlayerControllerComponent?). Called from: " + callerInfo);*/
            return;
        }

        const auto inputDeviceCompPtr = NOWA::makeStrongPtr(existingIt->second->getOwner()->getComponent<InputDeviceComponent>());
        if (nullptr != inputDeviceCompPtr)
        {
            inputDeviceCompPtr.get()->setActivated(active);
        }

        existingIt->second->getOwner()->selected = active;

        if (true == active && false == existingIt->second->isActivated())
        {
            existingIt->second->setActivated(true);
        }
        else if (false == active && true == existingIt->second->isActivated())
        {
            existingIt->second->setActivated(false);
        }

        if (nullptr != existingIt->second->getCameraBehaviorComponent())
        {
            if (0 != cameraGameObjectId)
            {
                existingIt->second->getCameraBehaviorComponent()->setCameraGameObjectId(cameraGameObjectId);
            }
            existingIt->second->getCameraBehaviorComponent()->setActivated(active);
        }

        /*Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL , "[IMPORTANT] activatePlayerController: id=" + Ogre::StringConverter::toString(gameObjectId) + (active ? " ACTIVATED" : " DEACTIVATED") +
                                                        (onlyOneActive ? " (exclusive)" : " (multi)") + ". Called from: " + callerInfo);*/
    }

    unsigned int GameObjectController::activatePlayerControllers(const std::vector<unsigned long>& gameObjectIds, bool onlyOneActive)
    {
        if (true == onlyOneActive)
        {
            // Deactivate all existing controllers first
            for (auto& it : this->playerControllerComponentMap)
            {
                it.second->getOwner()->selected = false;
                if (nullptr != it.second->getCameraBehaviorComponent())
                {
                    it.second->getCameraBehaviorComponent()->setActivated(false);
                }

                auto inputDeviceCompPtr = NOWA::makeStrongPtr(it.second->getOwner()->getComponent<InputDeviceComponent>());
                if (nullptr != inputDeviceCompPtr)
                {
                    inputDeviceCompPtr->setActivated(false);
                }
            }
        }

        unsigned int activated = 0;
        int slotIndex = 0;

        for (unsigned long id : gameObjectIds)
        {
            auto it = this->playerControllerComponentMap.find(id);
            if (it == this->playerControllerComponentMap.cend())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] activatePlayerControllers: id " + Ogre::StringConverter::toString(id) + " not found in player controller map.");
                continue;
            }

            // Assign a unique path slot to the click-to-point component so that
            // concurrent FindPath calls from different workers never overwrite each other.
            // Slots are assigned sequentially starting from 0 for this activation batch.
            auto clickToPointCompPtr = NOWA::makeStrongPtr(it->second->getOwner()->getComponent<PlayerControllerClickToPointComponent>());
            if (nullptr != clickToPointCompPtr)
            {
                clickToPointCompPtr->setPathSlot(slotIndex);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[GameObjectController] activatePlayerControllers: assigned path slot " + Ogre::StringConverter::toString(slotIndex) + " to id=" + Ogre::StringConverter::toString(id));
                ++slotIndex;
            }

            // Activate input device
            auto inputDeviceCompPtr = NOWA::makeStrongPtr(it->second->getOwner()->getComponent<InputDeviceComponent>());
            if (nullptr != inputDeviceCompPtr)
            {
                inputDeviceCompPtr->setActivated(true);
            }

            it->second->getOwner()->selected = true;

            if (false == it->second->isActivated())
            {
                it->second->setActivated(true);
            }

            // Only activate camera for the first controller in the batch —
            // having 8 cameras fight for control makes no sense
            if (nullptr != it->second->getCameraBehaviorComponent())
            {
                it->second->getCameraBehaviorComponent()->setActivated(activated == 0);
            }

            ++activated;
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] activatePlayerControllers: activated " + Ogre::StringConverter::toString(activated) + " controllers.");

        return activated;
    }

    void GameObjectController::deactivateAllPlayerController(void)
    {
        for (auto it = this->playerControllerComponentMap.begin(); it != this->playerControllerComponentMap.end(); it++)
        {
            it->second->setActivated(false);
            if (nullptr != it->second->getCameraBehaviorComponent())
            {
                it->second->getCameraBehaviorComponent()->setActivated(false);
            }
        }
    }

    void GameObjectController::addPhysicsCompoundConnectionComponent(boost::weak_ptr<PhysicsCompoundConnectionComponent> physicsCompoundConnectionCompWeakPtr)
    {
        PhysicsCompoundConnectionCompPtr physicsCompoundConnectionCompPtr = NOWA::makeStrongPtr(physicsCompoundConnectionCompWeakPtr);
        if (nullptr != physicsCompoundConnectionCompPtr)
        {
            if (0 == physicsCompoundConnectionCompPtr->getId())
            {
                return;
            }
            auto existingPhysicsCompoundConnectionCompPtr = this->physicsCompoundConnectionComponentMap.find(physicsCompoundConnectionCompPtr->getId());
            if (existingPhysicsCompoundConnectionCompPtr == this->physicsCompoundConnectionComponentMap.cend())
            {
                this->physicsCompoundConnectionComponentMap.insert(std::make_pair(physicsCompoundConnectionCompPtr->getId(), physicsCompoundConnectionCompPtr));
            }
        }
    }

    void GameObjectController::removePhysicsCompoundConnectionComponent(const unsigned long id)
    {
        if (0 == id)
        {
            return;
        }
        auto it = this->physicsCompoundConnectionComponentMap.find(id);
        if (it != this->physicsCompoundConnectionComponentMap.end())
        {
            this->physicsCompoundConnectionComponentMap.erase(it);
        }
    }

    boost::weak_ptr<PhysicsCompoundConnectionComponent> GameObjectController::getPhysicsRootCompoundConnectionComponent(const unsigned long rootId) const
    {
        if (0 == rootId)
        {
            return boost::weak_ptr<PhysicsCompoundConnectionComponent>();
        }
        // First try: search by id
        auto it = this->physicsCompoundConnectionComponentMap.find(rootId);
        // Check also if its the root (predecessor id = 0)
        if (it != this->physicsCompoundConnectionComponentMap.end() && it->second->getRootId() == 0)
        {
            return it->second;
        }
        // Nothing found, next try: search by prior id, maybe this compound connection was another one in a previous life before he has been cloned so get him!
        for (auto it = this->physicsCompoundConnectionComponentMap.cbegin(); it != this->physicsCompoundConnectionComponentMap.cend(); ++it)
        {
            // Check also if its the root (predecessor id = 0)
            if (it->second->getPriorId() == rootId && it->second->getRootId() == 0)
            {
                // blur the trace
                it->second->internalSetPriorId(0);
                return it->second;
            }
        }

        return boost::weak_ptr<PhysicsCompoundConnectionComponent>();
    }

    /*class MovingBehaviorDeleter
    {
    public:
        void operator()(KI::MovingBehavior* movingBehavior)
        {
            AppStateManager::getSingletonPtr()->getGameObjectController()->removeMovingBehavior(movingBehavior->getAgentId());
            delete movingBehavior;
        }
    };*/

    boost::shared_ptr<KI::MovingBehavior> GameObjectController::addMovingBehavior(const unsigned long gameObjectId)
    {
        auto it = this->movingBehaviors.find(gameObjectId);
        if (it == this->movingBehaviors.end())
        {
            // boost::shared_ptr<KI::MovingBehavior> movingBehaviorPtr(new KI::MovingBehavior(gameObjectId), MovingBehaviorDeleter());
            boost::shared_ptr<KI::MovingBehavior> movingBehaviorPtr(boost::make_shared<KI::MovingBehavior>(gameObjectId));
            this->movingBehaviors.emplace(gameObjectId, movingBehaviorPtr);
            return movingBehaviorPtr;
        }
        else
        {
            return it->second;
        }
    }

    void GameObjectController::removeMovingBehavior(const unsigned long gameObjectId)
    {
        auto it = this->movingBehaviors.find(gameObjectId);
        if (it != this->movingBehaviors.end())
        {
            it->second->setAgentId(0);
            it->second->setTargetAgentId(0);
            it->second->setTargetAgentId2(0);
            this->movingBehaviors.erase(gameObjectId);
        }
    }

    boost::shared_ptr<KI::MovingBehavior> GameObjectController::getMovingBehavior(const unsigned long gameObjectId)
    {
        auto it = this->movingBehaviors.find(gameObjectId);
        if (it != this->movingBehaviors.end())
        {
            return it->second;
        }
        return nullptr;
    }

    void GameObjectController::connectJoints(void)
    {
        for (const auto& currentJointComponent : this->jointComponentMap)
        {
            if (0 == currentJointComponent.second->getPredecessorId())
            {
                // If the current joint component has no predecessor it is the root, so create the joint
                bool success = currentJointComponent.second->createJoint();
                if (!success)
                {
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Could not create joint: " + currentJointComponent.second->getOwner()->getName());
                }
            }
            else
            {
                // Find the predecessor joint component of the current joint component
                auto predecessorJointCompPtr = NOWA::makeStrongPtr(this->getJointComponent(currentJointComponent.second->getPredecessorId()));
                if (nullptr == predecessorJointCompPtr)
                {
                    Ogre::String jointName = currentJointComponent.second->getName();
                    if (true == jointName.empty())
                    {
                        jointName = currentJointComponent.second->getOwner()->getName();
                    }

                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                        "[GameObjectController] Could not create joint '" + jointName + "' because there is no such predecessor joint id: " + Ogre::StringConverter::toString(currentJointComponent.second->getPredecessorId()));
                }
                else
                {
                    // When found connect the predecessor body to the current joint component
                    currentJointComponent.second->connectPredecessorId(predecessorJointCompPtr->getId());

                    // Only create the joint here, if there is no target id, because if there is one, the joint is never the less created in the below section
                    if (0 == currentJointComponent.second->getTargetId())
                    {
                        // and create the joint
                        bool success = currentJointComponent.second->createJoint();
                        if (!success)
                        {
                            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Could not create joint: " + currentJointComponent.second->getOwner()->getName());
                        }
                    }
                }

                if (0 == currentJointComponent.second->getTargetId())
                {
                    continue;
                }

                // Find the target joint handler of the current joint handler
                auto targetJointCompPtr = NOWA::makeStrongPtr(this->getJointComponent(currentJointComponent.second->getTargetId()));
                if (nullptr == targetJointCompPtr)
                {
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                        "[GameObjectController] Could not create joint because there is no such target joint id: " + Ogre::StringConverter::toString(currentJointComponent.second->getTargetId()));
                }
                else
                {
                    // When found connect the predecessor body to the current joint handler
                    currentJointComponent.second->connectTargetId(targetJointCompPtr->getId());
                    // and create the joint
                    bool success = currentJointComponent.second->createJoint();
                    if (!success)
                    {
                        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Could not create joint: " + currentJointComponent.second->getOwner()->getName());
                    }
                }
            }
        }
    }

    void GameObjectController::connectCompoundCollisions(void)
    {
        std::vector<PhysicsCompoundConnectionCompPtr> physicsCompoundConnectionRootComponentList;

        for (const auto& currentPhysicsCompoundConnectionComponent : this->physicsCompoundConnectionComponentMap)
        {
            if (0 == currentPhysicsCompoundConnectionComponent.second->getRootId())
            {
                // If the current compound component has no predecessor it is the root, add it to the root list and continue gathering
                physicsCompoundConnectionRootComponentList.emplace_back(currentPhysicsCompoundConnectionComponent.second);
            }
            else
            {
                // Find the root compound connection of the current compound connection
                auto rootPhysicsCompoundConnectionCompPtr = NOWA::makeStrongPtr(this->getPhysicsRootCompoundConnectionComponent(currentPhysicsCompoundConnectionComponent.second->getRootId()));
                if (nullptr == rootPhysicsCompoundConnectionCompPtr)
                {
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL,
                        "[GameObjectController] Could not create compound collision because there is no such root game object id: " + Ogre::StringConverter::toString(currentPhysicsCompoundConnectionComponent.second->getRootId()));
                }
                else
                {
                    // When found physics active component of compound connection add it to the list of the roots
                    auto physicsActiveCompPtr = NOWA::makeStrongPtr(currentPhysicsCompoundConnectionComponent.second->getOwner()->getComponent<PhysicsActiveComponent>());
                    if (nullptr != physicsActiveCompPtr)
                    {
                        rootPhysicsCompoundConnectionCompPtr->addPhysicsActiveComponent(physicsActiveCompPtr.get());
                    }
                    else
                    {
                        Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Could not add compound collision because the compound connection has no physics active component for game object id: " +
                                                                                            Ogre::StringConverter::toString(currentPhysicsCompoundConnectionComponent.second->getRootId()));
                    }
                }
            }
        }

        for (size_t i = 0; i < physicsCompoundConnectionRootComponentList.size(); i++)
        {
            auto currentPhysicsCompoundConnectionComponent = physicsCompoundConnectionRootComponentList[i];
            // If the current compound component has no predecessor it is the root, so create the compound collision, for all connectec compounds in the
            // PhysicsCompoundConnectionComponent list
            bool success = currentPhysicsCompoundConnectionComponent->createCompoundCollision();
            if (!success)
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Could not compound collision for game object: " + currentPhysicsCompoundConnectionComponent->getOwner()->getName());
            }
        }

        // this->tempCompoundObjectMap.clear();
        //
        // for (auto it = this->compoundCollisionMap.cbegin(); it != this->compoundCollisionMap.cend(); ++it)
        //{
        //	std::vector<PhysicsActiveComponent*> compoundCollisionPropertiesList = it->second;
        //	PhysicsActiveComponent* rootPhysicsComponent = it->first.second;
        //	rootPhysicsComponent->createCompoundBody(compoundCollisionPropertiesList);
        // }
        //// after creation clear the map!
        // this->compoundCollisionMap.clear();
    }

    void GameObjectController::start(void)
    {
        if (true == AppStateManager::getSingletonPtr()->getOgreRecastModule(this->appStateName)->hasNavigationMeshElements())
        {
            // Try loading from disk — agents navigate from frame 1.
            // If no .nav file exists yet, hasValidNavMesh stays false and agents
            // wait until the background build triggered from postInitData finishes.
            if (false == AppStateManager::getSingletonPtr()->getOgreRecastModule(this->appStateName)->getHasValidNavMesh())
            {
                AppStateManager::getSingletonPtr()->getOgreRecastModule(this->appStateName)->loadNavigationMesh();
            }
        }

        NOWA::AppStateManager::LogicCommand logicCommand = [this]()
        {
            // Rendering suspended during the whole connect (like the snapshot restore and the scene load, SceneLoadingStallGuard): every
            // enqueueAndWait of a connect (NodeComponent, applyRuntimeVisibility, ragdoll internalApplyState, particle creation ...) otherwise
            // waits for a whole rendered frame. Level39 in NOWA-Design: ~900 ms per second waiting, connect took ~8 s. In the game the connect
            // runs during the scene load, where rendering is already suspended, so it was fast there. Resumed at the end of this block.
            SnapshotRestoreRenderSuspend connectRenderSuspend;

            // Clears lua errors etc.
            LuaScriptApi::getInstance()->clear();

            AppStateManager::getSingletonPtr()->getGameProgressModule(this->appStateName)->start();

            LuaScriptApi::getInstance()->runInitScript("init.lua");

            for (const auto& gameObjectPtr : this->gameObjectsList)
            {
                if (nullptr != gameObjectPtr)
                {
                    gameObjectPtr->connectPriority();
                }
            }

            GameObjectPtr mainGameObjectPtr = nullptr;
            // If all game objects had been loaded finally initialize all components of all objects
            // This is done here, because at this time, all game objects are loaded and in the final init, its possible for a component to get data from other game objects or components
            for (const auto& gameObjectPtr : this->gameObjectsList)
            {
                if (MAIN_GAMEOBJECT_ID != gameObjectPtr->getId())
                {
                    gameObjectPtr->connect();
                }
                else
                {
                    // 1111111111L = MainGameObject, do connect when everything has been handled because in the MainGameObject may have components, that are relied on other game objects
                    // which must be already connected!
                    mainGameObjectPtr = gameObjectPtr;
                }
            }

            //// LuaScript order execution
            // Ensures order is correct before execution
            this->updateLuaScriptExecutionOrder();

            for (const auto& pair : this->managedLuaScripts)
            {
                const auto luaScriptCompPtr = NOWA::makeStrongPtr(pair.second);
                if (nullptr != luaScriptCompPtr)
                {
                    if (false == luaScriptCompPtr->getLuaScript()->isCompiled())
                    {
                        luaScriptCompPtr->compileScript();
                    }
                    luaScriptCompPtr->connect();

                    boost::shared_ptr<AiLuaComponent> aiLuaCompPtr = NOWA::makeStrongPtr(luaScriptCompPtr->getOwner()->getComponent<AiLuaComponent>());
                    if (nullptr != aiLuaCompPtr)
                    {
                        aiLuaCompPtr->connect();
                    }

                    boost::shared_ptr<AiLuaGoalComponent> aiLuaGoalCompPtr = NOWA::makeStrongPtr(luaScriptCompPtr->getOwner()->getComponent<AiLuaGoalComponent>());
                    if (nullptr != aiLuaGoalCompPtr)
                    {
                        aiLuaGoalCompPtr->connect();
                    }
                }
            }

            // First connect compound collision objects, because joints need a valid phyics object
            this->connectCompoundCollisions();

            // Connect physics joints
            this->connectJoints();

            if (nullptr != mainGameObjectPtr)
            {
                mainGameObjectPtr->connect();
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Warning Could not get main game object!");
            }

            // done->set_value();

            this->isSimulating = true;
        };

        // Attention: On the logic thread the command is executed directly instead of via enqueue(). enqueue() silently drops every command
        // once bShutdown is set, and stop() is called exactly then when the application is closed (AppState::exit during the shutdown loop).
        // The game objects were then never disconnected here, isSimulating stayed true, and destroyContent() disconnected and destroyed them
        // one after another. A game object destroyed early (e.g. the game camera, whose CameraComponent removes the camera and thereby deletes
        // all its camera behaviors in the CameraManager) then left dangling pointers in game objects disconnected later (CameraBehaviorComponent::baseCamera).
        if (true == NOWA::AppStateManager::getSingletonPtr()->isLogicThread())
        {
            logicCommand();
        }
        else
        {
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
        }
    }

    void GameObjectController::stop(void)
    {
        // Only when a simulation runs: the editor calls stop() also before every clone (see below), and wiping the closures and the logic queue in
        // the editor mode removed e.g. tracked render closures of workspace components.
        if (true == this->isSimulating)
        {
            NOWA::GraphicsModule::getInstance()->clearAllClosures();
            NOWA::AppStateManager::getSingletonPtr()->clearLogicQueue();
        }

        // Must be called on logic thread, because lua operations must be on logic thread!
        NOWA::AppStateManager::LogicCommand logicCommand = [this]()
        {
            const bool wasSimulating = this->isSimulating;
            this->isSimulating = false;

            // Pending delayed deletes (deleteDelayedGameObject) of this run must not hit the game objects, which the snapshot restore recreates
            if (true == wasSimulating)
            {
                ++simulationStopCount;
            }

            // Resets the command, so that deletion of game object can be processed again.
            // See @deleteGameObjectWithUndo for more information
            if (nullptr != this->deleteGameObjectsUndoCommand)
            {
                this->deleteGameObjectsUndoCommand.reset();
            }
            this->nextGameObjectIndex = 0;

            // Attention: The editor calls stop() before every clone and group placement (CloneGameObjectsUndoCommand, CloneGameObjectGroupUndoCommand),
            // also when no simulation runs. Then the loop below disconnected EVERY game object (Level39: ~1100, each with several enqueueAndWait for
            // render distance, see through, sounds, nodes ...), which took ~8 s, and WorkspaceBaseComponent::disconnect cleared and rebuilt the workspace
            // of the editor camera. Without simulation only the joints and compound collisions, which connectClonedGameObjects connected for the last
            // clone batch, are connected. So only those are disconnected, so that the next clone batch finds only its own predecessors.
            if (false == wasSimulating)
            {
                std::vector<JointCompPtr> connectedJoints;
                connectedJoints.reserve(this->jointComponentMap.size());
                for (const auto& entry : this->jointComponentMap)
                {
                    if (nullptr != entry.second)
                    {
                        connectedJoints.emplace_back(entry.second);
                    }
                }

                std::vector<PhysicsCompoundConnectionCompPtr> connectedCompounds;
                connectedCompounds.reserve(this->physicsCompoundConnectionComponentMap.size());
                for (const auto& entry : this->physicsCompoundConnectionComponentMap)
                {
                    if (nullptr != entry.second)
                    {
                        connectedCompounds.emplace_back(entry.second);
                    }
                }

                // Copies, because disconnect removes the component from the map
                for (const auto& jointCompPtr : connectedJoints)
                {
                    jointCompPtr->disconnect();
                }
                for (const auto& compoundCompPtr : connectedCompounds)
                {
                    compoundCompPtr->disconnect();
                }

                this->jointComponentMap.clear();
                this->physicsCompoundConnectionComponentMap.clear();
                return;
            }

            this->deactivateAllPlayerController();

            for (auto it = this->gameObjects->cbegin(); it != this->gameObjects->cend(); ++it)
            {
                const auto gameObjectPtr = it->second;

                // AFTER: use gameObjectsList (from point #1) + cached pointers
                // (already zero-cost after the postInit caching is in place)
                LuaScriptComponent* luaScriptRaw = gameObjectPtr->getCachedLuaScriptComponent();
                AiLuaComponent* aiLuaRaw = gameObjectPtr->getCachedAiLuaComponent();
                AiLuaGoalComponent* aiLuaGoalRaw = gameObjectPtr->getCachedAiLuaGoalComponent();

                if (nullptr != luaScriptRaw)
                {
                    luaScriptRaw->disconnect();
                }
                else if (nullptr != aiLuaRaw)
                {
                    aiLuaRaw->disconnect();
                }
                else if (nullptr != aiLuaGoalRaw)
                {
                    aiLuaGoalRaw->disconnect();
                }

                if (false == gameObjectPtr->disconnect())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Could not disconnect game object: '" + gameObjectPtr->getName() + "'");
                    // throw Ogre::Exception(Ogre::Exception::ERR_FILE_NOT_FOUND, "[GameObjectController] Could not disconnect game object: '" + gameObjectPtr->getName() + "'");
                }

                // Main camera check — only fires for one specific GO, keep as-is
                if (gameObjectPtr->getId() == MAIN_CAMERA_ID)
                {
                    auto cameraCompPtr = makeStrongPtr(gameObjectPtr->getComponent<CameraComponent>());
                    if (nullptr != cameraCompPtr && false == cameraCompPtr->isActivated())
                    {
                        cameraCompPtr->setActivated(true);
                    }
                }
            }

            this->jointComponentMap.clear();
            this->physicsCompoundConnectionComponentMap.clear();
        };

        // Attention: On the logic thread the command is executed directly instead of via enqueue(). enqueue() silently drops every command
        // once bShutdown is set, and stop() is called exactly then when the application is closed (AppState::exit during the shutdown loop).
        // The game objects were then never disconnected here, isSimulating stayed true, and destroyContent() disconnected and destroyed them
        // one after another. A game object destroyed early (e.g. the game camera, whose CameraComponent removes the camera and thereby deletes
        // all its camera behaviors in the CameraManager) then left dangling pointers in game objects disconnected later (CameraBehaviorComponent::baseCamera).
        if (true == NOWA::AppStateManager::getSingletonPtr()->isLogicThread())
        {
            logicCommand();
        }
        else
        {
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
        }
    }

    void GameObjectController::pause(void)
    {
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            gameObjectPtr->pause();
        }
    }

    void GameObjectController::resume(void)
    {
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            gameObjectPtr->resume();
        }
    }

    void GameObjectController::connectClonedGameObjects(const std::vector<unsigned long> gameObjectIds)
    {
        // If all game objects had been loaded finally initialize all components of all objects
        // This is done here, because at this time, all game objects are loaded and in the final init, its possible for a component to get data from other game objects or components
        for (size_t i = 0; i < gameObjectIds.size(); i++)
        {
            GameObjectPtr gameObjectPtr = this->getGameObjectFromId(gameObjectIds[i]);
            if (nullptr != gameObjectPtr)
            {
                if (false == gameObjectPtr->onCloned())
                {
                    // throw Ogre::Exception(Ogre::Exception::ERR_FILE_NOT_FOUND, "[GameObjectController] Could not connect game object: '" + gameObjectPtr->getName() + "'", "NOWA");
                }
            }
            else
            {
                /*throw Ogre::Exception(Ogre::Exception::ERR_FILE_NOT_FOUND, "[GameObjectController] Could not connect game object id: '" +
                    Ogre::StringConverter::toString(gameObjectIds[i]) + "' because it does not exist", "NOWA");*/
            }
        }

        // First connect compound collision objects, because joints need a valid phyics object
        this->connectCompoundCollisions();

        // Connect physics joints
        this->connectJoints();

        // This batch has found its partners. Forget the prior ids, else the next clone of the same originals (e.g. a group placed a second time)
        // would find the game objects of THIS batch in getClonedGameObjectFromPriorId (first match wins) and e.g. an enemy of the second
        // placement would walk along the waypoints of the first one.
        for (size_t i = 0; i < gameObjectIds.size(); i++)
        {
            GameObjectPtr gameObjectPtr = this->getGameObjectFromId(gameObjectIds[i]);
            if (nullptr != gameObjectPtr)
            {
                gameObjectPtr->priorId = 0;
            }
        }
    }

    std::vector<unsigned long> GameObjectController::getIdsFromCategory(const Ogre::String& category) const
    {
        std::vector<unsigned long> vec;
        // do not delete with iterator since the iterator changes then during the loop
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (gameObjectPtr->getCategory() == category)
            {
                vec.emplace_back(gameObjectPtr->getId());
            }
        }
        return vec;
    }

    std::vector<unsigned long> GameObjectController::getIdsFromRenderCategory(const Ogre::String& renderCategory) const
    {
        std::vector<unsigned long> vec;
        // do not delete with iterator since the iterator changes then during the loop
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (gameObjectPtr->getRenderCategory() == renderCategory)
            {
                vec.emplace_back(gameObjectPtr->getId());
            }
        }
        return vec;
    }

    std::vector<unsigned long> GameObjectController::getOtherIdsFromCategory(GameObjectPtr excludedGameObjectPtr, const Ogre::String& category) const
    {
        std::vector<unsigned long> vec;
        // do not delete with iterator since the iterator changes then during the loop
        // Attention here with find, because its o(log2n) and not o(n)
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (gameObjectPtr->getCategory() == category && gameObjectPtr != excludedGameObjectPtr)
            {
                vec.emplace_back(gameObjectPtr->getId());
            }
        }
        return vec;
    }

    std::vector<unsigned long> GameObjectController::getOtherIdsFromRenderCategory(GameObjectPtr excludedGameObjectPtr, const Ogre::String& renderCategory) const
    {
        std::vector<unsigned long> vec;
        // do not delete with iterator since the iterator changes then during the loop
        // Attention here with find, because its o(log2n) and not o(n)
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (gameObjectPtr->getRenderCategory() == renderCategory && gameObjectPtr != excludedGameObjectPtr)
            {
                vec.emplace_back(gameObjectPtr->getId());
            }
        }
        return vec;
    }

    GameObjectPtr GameObjectController::getGameObjectFromName(const Ogre::String& name) const
    {
        // Attention here with find, because its o(log2n) and not o(n)
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (gameObjectPtr->getSceneNode()->getName() == name)
            {
                return gameObjectPtr;
            }
        }

        return GameObjectPtr();
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromNamePrefix(const Ogre::String& pattern) const
    {
        std::vector<GameObjectPtr> vec;
        // Attention here with find, because its o(log2n) and not o(n) but how? because it should work with the pattern, how could i use find(pattern)?
        // http://stackoverflow.com/questions/288775/stlmap-walk-through-list-or-use-find
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (Ogre::StringUtil::match(gameObjectPtr->getSceneNode()->getName(), pattern, false))
            {
                vec.emplace_back(gameObjectPtr);
            }
        }

        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromType(NOWA::eType type) const
    {
        std::vector<GameObjectPtr> vec;

        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (type == gameObjectPtr->getType())
            {
                vec.emplace_back(gameObjectPtr);
            }
        }

        return vec;
    }

    GameObjectPtr GameObjectController::getGameObjectFromNamePrefix(const Ogre::String& pattern) const
    {
        // Attention here with find, because its o(log2n) and not o(n)
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (Ogre::StringUtil::match(gameObjectPtr->getSceneNode()->getName(), pattern, false))
            {
                return gameObjectPtr;
            }
        }

        return GameObjectPtr();
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromComponent(const Ogre::String& componentClassName)
    {
        std::vector<GameObjectPtr> vec;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            auto gameObjectCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponentFromName<GameObjectComponent>(componentClassName, true));
            if (nullptr != gameObjectCompPtr)
            {
                vec.emplace_back(gameObjectPtr);
            }
        }

        // Sort them
        std::sort(vec.begin(), vec.end(), compareGameObjectsByName);

        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromMeshName(const Ogre::String& meshName)
    {
        std::vector<GameObjectPtr> vec;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            Ogre::Item* item = gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            if (nullptr != item)
            {
                if (item->getMesh()->getName() == meshName)
                {
                    vec.emplace_back(gameObjectPtr);
                }
            }
        }

        // Sort them
        std::sort(vec.begin(), vec.end(), compareGameObjectsByName);

        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromDatablockName(const Ogre::String& datablockName)
    {
        std::vector<GameObjectPtr> vec;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            Ogre::Item* item = gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            if (nullptr != item)
            {
                if (nullptr != item->getSubItem(0))
                {
                    auto datablock = item->getSubItem(0)->getDatablock();
                    Ogre::String tempDatablockName;
                    if (nullptr != datablock)
                    {
                        tempDatablockName = *datablock->getNameStr();
                    }

                    if (tempDatablockName == datablockName)
                    {
                        vec.emplace_back(gameObjectPtr);
                        break;
                    }
                }
            }
        }

        // Sort them
        std::sort(vec.begin(), vec.end(), compareGameObjectsByName);

        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromCategory(const Ogre::String& category)
    {
        std::vector<GameObjectPtr> vec;

        unsigned int finalCategories = this->generateCategoryId(category);
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if ((gameObjectPtr->getCategoryId() | finalCategories) == finalCategories)
            {
                vec.emplace_back(gameObjectPtr);
            }
        }
        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromRenderCategory(const Ogre::String& renderCategory)
    {
        std::vector<GameObjectPtr> vec;

        unsigned int finalCategories = this->generateRenderCategoryId(renderCategory);
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if ((gameObjectPtr->getRenderCategoryId() | finalCategories) == finalCategories)
            {
                vec.emplace_back(gameObjectPtr);
            }
        }
        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromCategoryId(unsigned int categoryId)
    {
        std::vector<GameObjectPtr> vec;

        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if ((gameObjectPtr->getCategoryId() | categoryId) == categoryId)
            {
                vec.emplace_back(gameObjectPtr);
            }
        }
        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromRenderCategoryId(unsigned int renderCategoryId)
    {
        std::vector<GameObjectPtr> vec;

        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if ((gameObjectPtr->getRenderCategoryId() | renderCategoryId) == renderCategoryId)
            {
                vec.emplace_back(gameObjectPtr);
            }
        }
        return vec;
    }

    std::pair<std::vector<GameObjectPtr>, std::vector<GameObjectPtr>> GameObjectController::getGameObjectsFromCategorySeparate(const Ogre::String& category, const std::vector<Ogre::String> separateGameObjects)
    {
        std::vector<GameObjectPtr> vec1;
        std::vector<GameObjectPtr> vec2;

        unsigned int finalCategories = this->generateCategoryId(category);
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (nullptr == gameObjectPtr)
            {
                continue;
            }
            if ((gameObjectPtr->getCategoryId() | finalCategories) == finalCategories)
            {
                bool addedToSeparateList = false;
                for (size_t i = 0; i < separateGameObjects.size(); i++)
                {
                    if (gameObjectPtr->getName() == separateGameObjects[i])
                    {
                        vec2.emplace_back(gameObjectPtr);
                        addedToSeparateList = true;
                        break;
                    }
                }

                if (false == addedToSeparateList)
                {
                    vec1.emplace_back(gameObjectPtr);
                }
            }
        }
        return std::make_pair(vec1, vec2);
    }

    std::pair<std::vector<GameObjectPtr>, std::vector<GameObjectPtr>> GameObjectController::getGameObjectsFromRenderCategorySeparate(const Ogre::String& renderCategory, const std::vector<Ogre::String> separateGameObjects)
    {
        std::vector<GameObjectPtr> vec1;
        std::vector<GameObjectPtr> vec2;

        unsigned int finalRenderCategories = this->generateRenderCategoryId(renderCategory);
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if ((gameObjectPtr->getCategoryId() | finalRenderCategories) == finalRenderCategories)
            {
                bool addedToSeparateList = false;
                for (size_t i = 0; i < separateGameObjects.size(); i++)
                {
                    if (gameObjectPtr->getName() == separateGameObjects[i])
                    {
                        vec2.emplace_back(gameObjectPtr);
                        addedToSeparateList = true;
                        break;
                    }
                }

                if (false == addedToSeparateList)
                {
                    vec1.emplace_back(gameObjectPtr);
                }
            }
        }
        return std::make_pair(vec1, vec2);
    }

    GameObject* GameObjectController::getNextGameObject(unsigned int categoryIds)
    {
        const auto gameObjects = this->getGameObjectsFromCategoryId(categoryIds);

        if (true == gameObjects.empty())
        {
            return nullptr;
        }

        // Ring indexing
        if (this->nextGameObjectIndex > gameObjects.size() - 1)
        {
            this->nextGameObjectIndex = 0;
        }

        const auto nextGameObjectPtr = gameObjects[this->nextGameObjectIndex++];
        if (nullptr != nextGameObjectPtr)
        {
            // Is it part of the category ids?
            if ((nextGameObjectPtr->getCategoryId() | categoryIds) == categoryIds)
            {
                return nextGameObjectPtr.get();
            }
        }

        return nullptr;
    }

    GameObject* GameObjectController::getNextGameObject(const Ogre::String& strCategoryIds)
    {
        unsigned int categoryIds = this->getCategoryId(strCategoryIds);

        return getNextGameObject(categoryIds);
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsControlledByClientId(unsigned int clientID) const
    {
        std::vector<GameObjectPtr> vec;
        // only search for game objects that are controlled by a client. Client id 0 means, it is not controlled
        if (0 == clientID)
        {
            return vec;
        }

        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (gameObjectPtr->getControlledByClientID() == clientID)
            {
                vec.emplace_back(gameObjectPtr);
            }
        }
        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromTagName(const Ogre::String& tagName) const
    {
        std::vector<GameObjectPtr> vec;

        if (true == tagName.empty())
        {
            return vec;
        }

        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (gameObjectPtr->getTagName() == tagName)
            {
                vec.emplace_back(gameObjectPtr);
            }
        }
        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getGameObjectsFromMeshName(const Ogre::String& meshName) const
    {
        std::vector<GameObjectPtr> vec;

        if (true == meshName.empty())
        {
            return vec;
        }

        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            Ogre::Item* item = gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
            if (nullptr != item)
            {
                if (item->getMesh()->getName() == meshName)
                {
                    vec.emplace_back(gameObjectPtr);
                }
            }
        }
        return vec;
    }

    std::vector<GameObjectPtr> GameObjectController::getOverlappingGameObjects() const
    {
        std::vector<GameObjectPtr> vec;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            const auto firstGameObjectPtr = gameObjectPtr;

            for (const auto gameObjectPtr2 : this->gameObjectsList)
            {
                const auto secondGameObjectPtr = gameObjectPtr2;
                if (firstGameObjectPtr != secondGameObjectPtr)
                {
                    Ogre::Vector4 firstOrientation(firstGameObjectPtr->getOrientation().x, firstGameObjectPtr->getOrientation().y, firstGameObjectPtr->getOrientation().z, firstGameObjectPtr->getOrientation().w);
                    Ogre::Vector4 secondOrientation(secondGameObjectPtr->getOrientation().x, secondGameObjectPtr->getOrientation().y, secondGameObjectPtr->getOrientation().z, secondGameObjectPtr->getOrientation().w);

                    if (MathHelper::getInstance()->vector3Equals(firstGameObjectPtr->getPosition(), secondGameObjectPtr->getPosition(), 0.01f) && MathHelper::getInstance()->vector4Equals(firstOrientation, secondOrientation, 0.1f))
                    {
                        const auto firstItem = firstGameObjectPtr->getMovableObject<Ogre::Item>();
                        const auto secondItem = secondGameObjectPtr->getMovableObject<Ogre::Item>();

                        if (nullptr != firstItem && nullptr != secondItem)
                        {
                            if (firstItem->getMesh()->getName() == secondItem->getMesh()->getName())
                            {
                                vec.emplace_back(secondGameObjectPtr);
                            }
                        }
                    }
                }
            }
        }
        return vec;
    }

    GameObjectPtr GameObjectController::getGameObjectFromReferenceId(const unsigned long referenceId) const
    {
        return this->getGameObjectFromId(referenceId);
    }

    std::vector<GameObjectCompPtr> GameObjectController::getGameObjectComponentsFromReferenceId(const unsigned long referenceId) const
    {
        std::vector<GameObjectCompPtr> vec;

        auto gameObjectPtr = this->getGameObjectFromId(referenceId);
        if (nullptr == gameObjectPtr)
        {
            return vec;
        }

        // Search for a component with the same id
        GameObjectComponents* gameobjectComponents = gameObjectPtr->getComponents();

        for (auto it = gameobjectComponents->cbegin(); it != gameobjectComponents->cend(); ++it)
        {
            GameObjectCompPtr gameObjectComponent = std::get<COMPONENT>(*it);

            if (gameObjectComponent->getReferenceId() == referenceId)
            {
                vec.emplace_back(gameObjectComponent);
            }
        }
        return vec;
    }

    void GameObjectController::activateGameObjectComponentsFromReferenceId(const unsigned long referenceId, bool activate)
    {
        auto gameObjectPtr = this->getGameObjectFromId(referenceId);
        if (nullptr == gameObjectPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[GameObjectController] Could not activate game object components, because there is no game object for the given reference id: " + Ogre::StringConverter::toString(referenceId));
            return;
        }

        // Attention: formerly only the components of the REFERENCED game object itself were searched. A component of another game object
        // that references it (the usual case: the wheel's TransformComponent with ReferenceId = id of the DarkMachine, Level39) was never
        // activated, Lax 2026-12-04: the wheel did not turn. Now every component of every game object with this reference id, the referenced
        // game object included (as before).
        for (auto gameObjectIt = this->gameObjects->cbegin(); gameObjectIt != this->gameObjects->cend(); ++gameObjectIt)
        {
            GameObjectComponents* gameobjectComponents = gameObjectIt->second->getComponents();

            for (auto it = gameobjectComponents->cbegin(); it != gameobjectComponents->cend(); ++it)
            {
                GameObjectCompPtr gameObjectComponent = std::get<COMPONENT>(*it);

                if (gameObjectComponent->getReferenceId() == referenceId)
                {
                    gameObjectComponent->setActivated(activate);
                }
            }
        }
    }
    std::vector<Ogre::String> GameObjectController::getAllCategoriesSoFar(void) const
    {
        std::vector<Ogre::String> vec;
        for (auto it = this->typeDBMap.cbegin(); it != this->typeDBMap.cend(); ++it)
        {
            vec.emplace_back(it->first);
        }
        return vec;
    }

    std::vector<Ogre::String> GameObjectController::getAllRenderCategoriesSoFar(void) const
    {
        std::vector<Ogre::String> vec;
        for (auto it = this->renderTypeDBMap.cbegin(); it != this->renderTypeDBMap.cend(); ++it)
        {
            vec.emplace_back(it->first);
        }
        return vec;
    }

    bool GameObjectController::hasCategory(const Ogre::String& category) const
    {
        auto found = this->typeDBMap.find(category);
        return found != this->typeDBMap.cend();
    }

    bool GameObjectController::hasRenderCategory(const Ogre::String& renderCategory) const
    {
        auto found = this->renderTypeDBMap.find(renderCategory);
        return found != this->renderTypeDBMap.cend();
    }

    GameObjectController::GameObjects const* GameObjectController::getGameObjects(void) const
    {
        return this->gameObjects;
    }

    void GameObjectController::reserveGameObjectCapacity(size_t expected)
    {
        this->gameObjectsList.reserve(expected + 128); // 128 slots headroom for runtime clones
    }

    const std::vector<GameObjectPtr>& GameObjectController::getGameObjectsList(void) const
    {
        return this->gameObjectsList;
    }

    void GameObjectController::registerType(boost::shared_ptr<GameObject> gameObjectPtr, const Ogre::String& category, const Ogre::String& renderCategory)
    {
        this->registerType(gameObjectPtr.get(), category, renderCategory);
    }

    void GameObjectController::registerType(GameObject* gameObject, const Ogre::String& category, const Ogre::String& renderCategory)
    {
        unsigned int categoryId = 1;
        unsigned int renderCategoryId = 1;

        if (false == category.empty())
        {
            // http://www.ogre3d.org/tikiwiki/tiki-index.php?page=Intermediate+Tutorial+3
            // only 31 distinct types are possible!
            auto it = this->typeDBMap.find(category);
            // if the type is not in the map, then its a new type, so increment the physics type id
            if (it == this->typeDBMap.end())
            {
                bool foundFreeId = false;
                // First check if there is an old remaining category id, that is not occupied
                for (auto it = this->typeDBMap.begin(); it != this->typeDBMap.end(); ++it)
                {
                    if (false == it->second.second)
                    {
                        foundFreeId = true;
                        // Change the key
                        std::swap(this->typeDBMap[category], it->second);
                        this->typeDBMap.erase(it);
                        break;
                    }
                }

                if (false == foundFreeId)
                {
                    // deliver the categoryId to the gameobject
                    categoryId <<= this->shiftIndex++;
                    // unsigned int = 4 Byte = FF FF FF FF
                    if (32 == this->shiftIndex)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Querymask overflow, because to many different categories are defined. Allowed are up to 31.");
                        throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[GameObjectController] Querymask overflow, because to many different categories are defined. Allowed are up to 31.", "NOWA");
                    }
                    // name, id, occupied
                    this->typeDBMap.emplace(category, std::pair<unsigned int, bool>(categoryId, true));
                }
            }
            else
            {
                // set the knowing id but do not insert to map
                categoryId = it->second.first;
            }

            // set the knowing id but do not insert to map
            gameObject->categoryId->setValue(categoryId);
            Ogre::MovableObject* movableObject = gameObject->getMovableObject();
            if (nullptr != movableObject)
            {
                movableObject->setQueryFlags(categoryId);
            }
        }

        if (false == renderCategory.empty())
        {
            // only 31 distinct types are possible!
            auto renderIt = this->renderTypeDBMap.find(renderCategory);
            // if the type is not in the map, then its a new type, so increment the physics type id
            if (renderIt == this->renderTypeDBMap.end())
            {
                bool foundFreeId = false;
                // First check if there is an old remaining render category id, that is not occupied
                for (auto renderIt = this->renderTypeDBMap.begin(); renderIt != this->renderTypeDBMap.end(); ++renderIt)
                {
                    if (false == renderIt->second.second)
                    {
                        foundFreeId = true;
                        // Change the key
                        std::swap(this->renderTypeDBMap[renderCategory], renderIt->second);
                        this->renderTypeDBMap.erase(renderIt);
                        break;
                    }
                }

                if (false == foundFreeId)
                {
                    // deliver the categoryId to the gameobject
                    renderCategoryId <<= this->renderShiftIndex++;
                    // unsigned int = 4 Byte = FF FF FF FF
                    if (32 == this->renderShiftIndex)
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Querymask overflow, because to many different render categories are defined. Allowed are up to 31.");
                        throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[GameObjectController] Querymask overflow, because to many different render categories are defined. Allowed are up to 31.", "NOWA");
                    }
                    // name, id, occupied
                    this->renderTypeDBMap.emplace(renderCategory, std::pair<unsigned int, bool>(renderCategoryId, true));
                }
            }
            else
            {
                // set the knowing id but do not insert to map
                renderCategoryId = renderIt->second.first;
            }

            // set the knowing id but do not insert to map
            gameObject->renderCategoryId->setValue(renderCategoryId);
            Ogre::MovableObject* movableObject = gameObject->getMovableObject();
            if (nullptr != movableObject)
            {
                movableObject->setVisibilityFlags(renderCategoryId);
            }
        }
    }

    unsigned int GameObjectController::registerCategory(const Ogre::String& category)
    {
        unsigned int categoryId = 1;

        // http://www.ogre3d.org/tikiwiki/tiki-index.php?page=Intermediate+Tutorial+3
        // only 31 distinct types are possible!
        auto foundIt = this->typeDBMap.find(category);
        // if the type is not in the map, then its a new type, so increment the physics type id
        if (foundIt == this->typeDBMap.end())
        {
            bool foundFreeId = false;
            // First check if there is an old remaining category id, that is not occupied
            for (auto it = this->typeDBMap.begin(); it != this->typeDBMap.end(); ++it)
            {
                // Not occupied
                if (false == it->second.second)
                {
                    // Occupie the category!
                    it->second.second = true;
                    foundFreeId = true;
                    // Change the key
                    std::swap(this->typeDBMap[category], it->second);
                    this->typeDBMap.erase(it);
                    break;
                }
            }

            if (false == foundFreeId)
            {
                // shift the category id
                categoryId <<= this->shiftIndex++;
                // unsigned int = 4 Byte = FF FF FF FF
                if (32 == this->shiftIndex)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Querymask overflow, because to many different categories are defined. Allowed are up to 31.");
                    throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[GameObjectController] Querymask overflow, because to many different categories are defined. Allowed are up to 31.", "NOWA");
                }
                // name, id, occupied
                this->typeDBMap.emplace(category, std::pair<unsigned int, bool>(categoryId, true));
            }
        }
        return categoryId;
    }

    unsigned int GameObjectController::registerRenderCategory(const Ogre::String& renderCategory)
    {
        unsigned int renderCategoryId = 1;
        // http://www.ogre3d.org/tikiwiki/tiki-index.php?page=Intermediate+Tutorial+3
        // only 31 distinct types are possible!
        auto foundIt = this->renderTypeDBMap.find(renderCategory);

        if (foundIt == this->renderTypeDBMap.end())
        {
            bool foundFreeId = false;
            // First check if there is an old remaining render category id, that is not occupied
            for (auto it = this->renderTypeDBMap.begin(); it != this->renderTypeDBMap.end(); ++it)
            {
                // Not occupied
                if (false == it->second.second)
                {
                    // Occupie the render category!
                    it->second.second = true;
                    foundFreeId = true;
                    // Change the key
                    std::swap(this->renderTypeDBMap[renderCategory], it->second);
                    this->renderTypeDBMap.erase(it);
                    break;
                }
            }

            if (false == foundFreeId)
            {
                // shift the render category id
                renderCategoryId <<= this->renderShiftIndex++;
                // unsigned int = 4 Byte = FF FF FF FF
                if (32 == this->renderShiftIndex)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Querymask overflow, because to many different render categories are defined. Allowed are up to 31.");
                    throw Ogre::Exception(Ogre::Exception::ERR_INVALID_STATE, "[GameObjectController] Querymask overflow, because to many different render categories are defined. Allowed are up to 31.", "NOWA");
                }
                // name, id, occupied
                this->renderTypeDBMap.emplace(renderCategory, std::pair<unsigned int, bool>(renderCategoryId, true));
            }
        }
        return renderCategoryId;
    }

    void GameObjectController::changeCategory(GameObject* gameObject, const Ogre::String& oldCategory, const Ogre::String& newCategory)
    {
        // Check if there is a remaining game object with the old category, if not set the category occupied = false, so that a new category may use that one
        bool found = false;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (oldCategory == gameObjectPtr->getCategory())
            {
                found = true;
                break;
            }
        }

        if (false == found)
        {
            auto it = this->typeDBMap.find(oldCategory);
            if (it != this->typeDBMap.end())
            {
                // set occupied = false
                it->second.second = false;
            }
        }
        this->registerType(gameObject, newCategory, "");

        // Since a category may change at any time, adjust the material group id
        auto physicsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsComponent>());
        if (nullptr != physicsCompPtr)
        {
            if (nullptr != physicsCompPtr->getBody())
            {
                const auto materialId = this->getMaterialID(gameObject, physicsCompPtr->getOgreNewt());
                physicsCompPtr->getBody()->setMaterialGroupID(materialId);
                physicsCompPtr->getBody()->setType(gameObject->getCategoryId());
            }
        }
    }

    void GameObjectController::changeRenderCategory(GameObject* gameObject, const Ogre::String& oldRenderCategory, const Ogre::String& newRenderCategory)
    {
        // Check if there is a remaining game object with the old category, if not set the category occupied = false, so that a new category may use that one
        bool found = false;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (oldRenderCategory == gameObjectPtr->getRenderCategory())
            {
                found = true;
                break;
            }
        }

        if (false == found)
        {
            auto it = this->renderTypeDBMap.find(oldRenderCategory);
            if (it != this->renderTypeDBMap.end())
            {
                // set occupied = false
                it->second.second = false;
            }
        }
        this->registerType(gameObject, "", newRenderCategory);
    }

    void GameObjectController::freeCategoryFromGameObject(const Ogre::String& category)
    {
        bool found = false;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (category == gameObjectPtr->getCategory())
            {
                found = true;
                break;
            }
        }

        if (false == found)
        {
            auto it = this->typeDBMap.find(category);
            if (it != this->typeDBMap.end())
            {
                // set occupied = false
                it->second.second = false;
            }
        }
    }

    void GameObjectController::freeRenderCategoryFromGameObject(const Ogre::String& renderCategory)
    {
        bool found = false;
        for (const auto& gameObjectPtr : this->gameObjectsList)
        {
            if (renderCategory == gameObjectPtr->getRenderCategory())
            {
                found = true;
                break;
            }
        }

        if (false == found)
        {
            auto it = this->renderTypeDBMap.find(renderCategory);
            if (it != this->renderTypeDBMap.end())
            {
                // set occupied = false
                it->second.second = false;
            }
        }
    }

    unsigned int GameObjectController::getCategoryId(const Ogre::String& category)
    {
        auto it = this->typeDBMap.find(category);
        if (it != this->typeDBMap.end())
        {
            return it->second.first;
        }
        return 0;
    }

    unsigned int GameObjectController::getRenderCategoryId(const Ogre::String& renderCategory)
    {
        auto it = this->renderTypeDBMap.find(renderCategory);
        if (it != this->renderTypeDBMap.end())
        {
            return it->second.first;
        }
        return 0;
    }

    unsigned int GameObjectController::generateCategoryId(const Ogre::String& categoryNames)
    {
        Ogre::String tempCategoryNames = categoryNames;
        // Ogre::StringUtil::toLowerCase(tempCategoryNames);
        if (tempCategoryNames == "All")
        {
            return GameObjectController::ALL_CATEGORIES_ID;
        }

        if (tempCategoryNames.substr(0, 1) != "-" && tempCategoryNames.substr(0, 1) != "+")
        {
            tempCategoryNames = "+" + tempCategoryNames;
        }

        unsigned int generatedCategoryId = 0;
        Ogre::StringVector::iterator it;
        Ogre::StringVector categoryNamesToAdd;
        Ogre::StringVector categoryNamesToSubstract;

        short addIndex = -1;
        short substractIndex = -1;
        unsigned int i = 0;
        for (; i < tempCategoryNames.size(); i++)
        {
            if (tempCategoryNames[i] == '+')
            {
                if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(tempCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                else if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(tempCategoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                addIndex = i;
            }
            else if (tempCategoryNames[i] == '-')
            {
                if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(tempCategoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                else if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(tempCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                substractIndex = i;
            }
        }
        // finally if there comes no sign anymore, add the category so far
        if (substractIndex != -1)
        {
            categoryNamesToSubstract.push_back(tempCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
        }
        else if (addIndex != -1)
        {
            categoryNamesToAdd.push_back(tempCategoryNames.substr(addIndex + 1, i - addIndex - 1));
        }

        if (categoryNamesToAdd.size() > 0)
        {
            for (it = categoryNamesToAdd.begin(); it != categoryNamesToAdd.end(); ++it)
            {
                Ogre::String categoryName = *it;
                // match to lower case
                // Ogre::StringUtil::toLowerCase(categoryName);
                if (categoryName == "All")
                {
                    generatedCategoryId |= GameObjectController::ALL_CATEGORIES_ID;
                }
                else
                {
                    unsigned int currentCategoryId = this->getCategoryId(*it);
                    // if there is no such category throw an exception to warn the developer
                    if (currentCategoryId == 0)
                    {
                        // Not necessary, because if its a global scene, it may be that the given category is in another scene
                        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Warning could not find category id for " + *it);
                        currentCategoryId = 0;
                    }
                    // add the bits
                    generatedCategoryId |= currentCategoryId;
                }
            }
        }
        if (categoryNamesToSubstract.size() > 0)
        {
            for (it = categoryNamesToSubstract.begin(); it != categoryNamesToSubstract.end(); ++it)
            {
                Ogre::String categoryName = *it;
                // match to lower case
                // Ogre::StringUtil::toLowerCase(categoryName);
                unsigned int currentCategoryId = this->getCategoryId(*it);
                // if there is no such category throw an exception to warn the developer
                if (currentCategoryId == 0)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Warning could not find category id for " + *it);
                    currentCategoryId = 0;
                }
                generatedCategoryId &= ~currentCategoryId;
            }
        }
        return generatedCategoryId;
    }

    unsigned int GameObjectController::generateRenderCategoryId(const Ogre::String& renderCategoryNames)
    {
        Ogre::String tempRenderCategoryNames = renderCategoryNames;
        // Ogre::StringUtil::toLowerCase(tempCategoryNames);
        if (tempRenderCategoryNames == "All")
        {
            return GameObjectController::ALL_CATEGORIES_ID;
        }

        if (tempRenderCategoryNames.substr(0, 1) != "-" && tempRenderCategoryNames.substr(0, 1) != "+")
        {
            tempRenderCategoryNames = "+" + tempRenderCategoryNames;
        }

        unsigned int generatedRenderCategoryId = 0;
        Ogre::StringVector::iterator it;
        Ogre::StringVector categoryNamesToAdd;
        Ogre::StringVector categoryNamesToSubstract;

        short addIndex = -1;
        short substractIndex = -1;
        unsigned int i = 0;
        for (; i < tempRenderCategoryNames.size(); i++)
        {
            if (tempRenderCategoryNames[i] == '+')
            {
                if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(tempRenderCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                else if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(tempRenderCategoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                addIndex = i;
            }
            else if (tempRenderCategoryNames[i] == '-')
            {
                if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(tempRenderCategoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                else if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(tempRenderCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                substractIndex = i;
            }
        }
        // finally if there comes no sign anymore, add the category so far
        if (substractIndex != -1)
        {
            categoryNamesToSubstract.push_back(tempRenderCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
        }
        else if (addIndex != -1)
        {
            categoryNamesToAdd.push_back(tempRenderCategoryNames.substr(addIndex + 1, i - addIndex - 1));
        }

        if (categoryNamesToAdd.size() > 0)
        {
            for (it = categoryNamesToAdd.begin(); it != categoryNamesToAdd.end(); ++it)
            {
                Ogre::String renderCategoryName = *it;
                // match to lower case
                // Ogre::StringUtil::toLowerCase(categoryName);
                if (renderCategoryName == "All")
                {
                    generatedRenderCategoryId |= GameObjectController::ALL_CATEGORIES_ID;
                }
                else
                {
                    unsigned int currentRenderCategoryId = this->getRenderCategoryId(*it);
                    // if there is no such category throw an exception to warn the developer
                    if (currentRenderCategoryId == 0)
                    {
                        // Not necessary, because if its a global scene, it may be that the given category is in another scene
                        // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Warning could not find render category id for " + *it);
                        currentRenderCategoryId = 0;
                    }
                    // add the bits
                    generatedRenderCategoryId |= currentRenderCategoryId;
                }
            }
        }
        if (categoryNamesToSubstract.size() > 0)
        {
            for (it = categoryNamesToSubstract.begin(); it != categoryNamesToSubstract.end(); ++it)
            {
                // match to lower case
                // Ogre::StringUtil::toLowerCase(categoryName);
                unsigned int currentRenderCategoryId = this->getRenderCategoryId(*it);
                // if there is no such category throw an exception to warn the developer
                if (currentRenderCategoryId == -1)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController] Warning could not find render category id for " + *it);
                    currentRenderCategoryId = 0;
                }
                generatedRenderCategoryId &= ~currentRenderCategoryId;
            }
        }
        return generatedRenderCategoryId;
    }

    std::vector<Ogre::String> GameObjectController::getAffectedCategories(const Ogre::String& categoryNames)
    {
        std::vector<Ogre::String> vec;

        if (categoryNames == "All")
        {
            for (auto it = this->typeDBMap.cbegin(); it != this->typeDBMap.cend(); ++it)
            {
                vec.emplace_back(it->first);
            }
            return vec;
        }

        Ogre::StringVector::iterator it;
        Ogre::StringVector categoryNamesToAdd;
        Ogre::StringVector categoryNamesToSubstract;

        short addIndex = -1;
        short substractIndex = -1;
        int i = 0;
        for (; i < static_cast<int>(categoryNames.size()); i++)
        {
            if (categoryNames[i] == '+')
            {
                if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(categoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                else if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(categoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                addIndex = i;
            }
            else if (categoryNames[i] == '-')
            {
                if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(categoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                else if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(categoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                substractIndex = i;
            }
        }
        // finally if there comes no sign anymore, add the category so far
        if (substractIndex != -1)
        {
            categoryNamesToSubstract.push_back(categoryNames.substr(substractIndex + 1, i - substractIndex - 1));
        }
        else if (addIndex != -1)
        {
            categoryNamesToAdd.push_back(categoryNames.substr(addIndex + 1, i - addIndex - 1));
        }
        // First add all category ids
        if (categoryNamesToAdd.size() > 0)
        {
            for (it = categoryNamesToAdd.begin(); it != categoryNamesToAdd.end(); ++it)
            {
                Ogre::String categoryName = *it;
                // match to lower case
                // Ogre::StringUtil::toLowerCase(categoryName);
                if (categoryName == "All")
                {
                    for (auto it = this->typeDBMap.cbegin(); it != this->typeDBMap.cend(); ++it)
                    {
                        vec.emplace_back(it->first);
                    }
                }
                else
                {
                    vec.emplace_back(categoryName);
                }
            }
        }
        // Substract from the category ids that had been added
        if (categoryNamesToSubstract.size() > 0)
        {
            for (it = categoryNamesToSubstract.begin(); it != categoryNamesToSubstract.end(); ++it)
            {
                Ogre::String categoryNameToSubstract = *it;
                // match to lower case
                // Ogre::StringUtil::toLowerCase(categoryNameToSubstract);
                for (int i = 0; i < static_cast<int>(vec.size()); i++)
                {
                    Ogre::String currentCategoryName = vec[i];
                    // Ogre::StringUtil::toLowerCase(currentCategoryName);
                    if (categoryNameToSubstract == currentCategoryName)
                    {
                        vec.erase(vec.begin() + i);
                        break;
                    }
                }
            }
        }

        return vec;
    }

    std::vector<Ogre::String> GameObjectController::getAffectedRenderCategories(const Ogre::String& renderCategoryNames)
    {
        std::vector<Ogre::String> vec;

        if (renderCategoryNames == "All")
        {
            for (auto it = this->renderTypeDBMap.cbegin(); it != this->renderTypeDBMap.cend(); ++it)
            {
                vec.emplace_back(it->first);
            }
            return vec;
        }

        Ogre::StringVector::iterator it;
        Ogre::StringVector categoryNamesToAdd;
        Ogre::StringVector categoryNamesToSubstract;

        short addIndex = -1;
        short substractIndex = -1;
        int i = 0;
        for (; i < static_cast<int>(renderCategoryNames.size()); i++)
        {
            if (renderCategoryNames[i] == '+')
            {
                if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(renderCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                else if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(renderCategoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                addIndex = i;
            }
            else if (renderCategoryNames[i] == '-')
            {
                if (addIndex != -1)
                {
                    categoryNamesToAdd.push_back(renderCategoryNames.substr(addIndex + 1, i - addIndex - 1));
                    addIndex = -1;
                }
                else if (substractIndex != -1)
                {
                    categoryNamesToSubstract.push_back(renderCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
                    substractIndex = -1;
                }
                substractIndex = i;
            }
        }
        // finally if there comes no sign anymore, add the category so far
        if (substractIndex != -1)
        {
            categoryNamesToSubstract.push_back(renderCategoryNames.substr(substractIndex + 1, i - substractIndex - 1));
        }
        else if (addIndex != -1)
        {
            categoryNamesToAdd.push_back(renderCategoryNames.substr(addIndex + 1, i - addIndex - 1));
        }
        // First add all category ids
        if (categoryNamesToAdd.size() > 0)
        {
            for (it = categoryNamesToAdd.begin(); it != categoryNamesToAdd.end(); ++it)
            {
                Ogre::String categoryName = *it;

                if (categoryName == "All")
                {
                    for (auto it = this->renderTypeDBMap.cbegin(); it != this->renderTypeDBMap.cend(); ++it)
                    {
                        vec.emplace_back(it->first);
                    }
                }
                else
                {
                    vec.emplace_back(categoryName);
                }
            }
        }
        // Substract from the category ids that had been added
        if (categoryNamesToSubstract.size() > 0)
        {
            for (it = categoryNamesToSubstract.begin(); it != categoryNamesToSubstract.end(); ++it)
            {
                Ogre::String categoryNameToSubstract = *it;
                // match to lower case
                // Ogre::StringUtil::toLowerCase(categoryNameToSubstract);
                for (int i = 0; i < static_cast<int>(vec.size()); i++)
                {
                    Ogre::String currentCategoryName = vec[i];

                    if (categoryNameToSubstract == currentCategoryName)
                    {
                        vec.erase(vec.begin() + i);
                        break;
                    }
                }
            }
        }

        return vec;
    }

    void GameObjectController::getValidatedGameObjectName(Ogre::String& gameObjectName, unsigned long excludeId)
    {
        auto gameObjectPtr = this->getGameObjectFromName(gameObjectName);
        if (nullptr == gameObjectPtr)
        {
            return;
        }
        else
        {
            // found itsself so skip
            if (gameObjectPtr->getId() == excludeId)
            {
                return;
            }

            unsigned int id = 0;
            Ogre::String validatedGameObjectName = gameObjectName;
            do
            {
                size_t found = validatedGameObjectName.rfind("_");
                if (Ogre::String::npos != found)
                {
                    validatedGameObjectName = validatedGameObjectName.substr(0, found + 1);
                }
                else
                {
                    validatedGameObjectName += "_";
                }
                // Do not use # anymore, because its reserved in mygui as code-word the # and everything after that will be removed!
                validatedGameObjectName += Ogre::StringConverter::toString(id++);
            } while (nullptr != this->getGameObjectFromName(validatedGameObjectName));
            gameObjectName = validatedGameObjectName;
        }
    }

    void GameObjectController::createAllGameObjectsForShaderCacheGeneration(Ogre::SceneManager* sceneManager)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, sceneManager]()
        {
            // Get all meshes from all available resource groups
            Ogre::StringVector groups = Ogre::ResourceGroupManager::getSingletonPtr()->getResourceGroups();
            std::vector<Ogre::String>::iterator groupIt = groups.begin();
            while (groupIt != groups.end())
            {
                Ogre::String resourceGroupName = (*groupIt);
                if (resourceGroupName != "Essential" && resourceGroupName != "General" && resourceGroupName != "PostProcessing" && resourceGroupName != "Hlms" && resourceGroupName != "NOWA" && resourceGroupName != "Internal" &&
                    resourceGroupName != "AutoDetect" && resourceGroupName != "Lua")
                {

                    Ogre::StringVectorPtr dirs = Ogre::ResourceGroupManager::getSingletonPtr()->findResourceNames((*groupIt), "*.mesh");
                    std::vector<Ogre::String>::iterator meshIt = dirs->begin();

                    int x = 0;
                    // int z = 0;

                    while (meshIt != dirs->end())
                    {
                        Ogre::SceneNode* node = sceneManager->getRootSceneNode()->createChildSceneNode();
                        Ogre::Item* item = sceneManager->createItem(*meshIt);

                        node->attachObject(item);

                        /*if (x % 100 == 0)
                        {
                            z++;
                        }*/

                        node->setPosition(Ogre::Vector3(static_cast<Ogre::Real>(x) * item->getWorldRadius() * 2.0f, 0.0f, 0.0f /*static_cast<Ogre::Real>(z) * item->getWorldRadius() * 2.0f*/));

                        Ogre::String meshName = item->getMesh()->getName();

                        // Get name without .mesh
                        size_t found = meshName.find(".");
                        if (Ogre::String::npos != found)
                        {
                            meshName = meshName.substr(0, found);
                        }

                        // Do not use # anymore, because its reserved in mygui as code-word the # and everything after that will be removed!
                        Ogre::String gameObjectName = meshName + "_0";
                        this->getValidatedGameObjectName(gameObjectName);

                        item->setName(gameObjectName);
                        node->setName(gameObjectName);
                        GameObjectPtr newGameObjectPtr = GameObjectFactory::getInstance()->createGameObject(sceneManager, node, item, NOWA::ITEM);
                        if (nullptr == newGameObjectPtr)
                        {
                            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObjectController]: Could not create game object for mesh name: '" + meshName + "'");
                        }

                        ++meshIt;
                        x++;
                    }
                }
                ++groupIt;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObjectController::createAllGameObjectsForShaderCacheGeneration");
    }

    bool GameObjectController::getIsDestroying(void) const
    {
        return this->bIsDestroying;
    }

    void GameObjectController::addLuaScript(LuaScriptCompPtr luaScript)
    {
        if (nullptr == luaScript)
        {
            return;
        }

        int orderIndex = luaScript->getOrderIndex();

        // If the orderIndex is -1 (not set), we assign a new orderIndex at the end
        if (orderIndex == -1)
        {
            orderIndex = static_cast<int>(this->managedLuaScripts.size()) + 1;
        }

        // Add the script to the list
        this->managedLuaScripts.emplace_back(orderIndex, luaScript);

        // Sort by orderIndex, placing orderIndex == -1 at the end
        std::sort(this->managedLuaScripts.begin(), this->managedLuaScripts.end(),
            [](const auto a, const auto b)
            {
                if (a.first == -1)
                {
                    return false; // Keep -1 order scripts at the end
                }
                if (b.first == -1)
                {
                    return true;
                }
                return a.first < b.first;
            });

        // Reassign sequential order indices, while keeping -1 at the end
        for (size_t i = 0; i < this->managedLuaScripts.size(); ++i)
        {
            auto scriptPair = this->managedLuaScripts[i];
            scriptPair.first = static_cast<int>(i + 1); // Reassign order index

            auto luaScriptCompPtr = NOWA::makeStrongPtr(scriptPair.second);
            if (nullptr != luaScriptCompPtr)
            {
                // Only update if the orderIndex was -1 previously
                if (luaScriptCompPtr->getOrderIndex() == -1)
                {
                    luaScriptCompPtr->setOrderIndex(static_cast<int>(i + 1));
                }
            }
        }
    }

    void GameObjectController::moveScriptUp(LuaScriptCompPtr luaScript)
    {
        if (nullptr == luaScript)
        {
            return;
        }

        int index = -1;

        // Find the script's index in the list
        for (size_t i = 0; i < this->managedLuaScripts.size(); ++i)
        {
            if (NOWA::makeStrongPtr(this->managedLuaScripts[i].second) == luaScript)
            {
                index = static_cast<int>(i);
                break;
            }
        }

        // If script is found and not already at the first position
        if (index != -1 && index > 0)
        {
            // Swap with the previous script
            std::swap(this->managedLuaScripts[index], this->managedLuaScripts[index - 1]);

            // Update order indices
            this->managedLuaScripts[index].first = index;
            this->managedLuaScripts[index - 1].first = index - 1;

            // Update LuaScriptComponent order indices
            {
                auto luaScriptCompPtr = NOWA::makeStrongPtr(this->managedLuaScripts[index].second);
                if (nullptr != luaScriptCompPtr)
                {
                    luaScriptCompPtr->setOrderIndex(index);
                }
            }
            {
                auto luaScriptCompPtr = NOWA::makeStrongPtr(this->managedLuaScripts[index - 1].second);
                if (nullptr != luaScriptCompPtr)
                {
                    luaScriptCompPtr->setOrderIndex(index - 1);
                }
            }
        }
    }

    void GameObjectController::moveScriptDown(LuaScriptCompPtr luaScript)
    {
        if (nullptr == luaScript)
        {
            return;
        }

        int index = -1;
        // Find the script's index in the list
        for (size_t i = 0; i < this->managedLuaScripts.size(); ++i)
        {
            if (NOWA::makeStrongPtr(this->managedLuaScripts[i].second) == luaScript)
            {
                index = static_cast<int>(i);
                break;
            }
        }

        // If script is found and not already at the last position
        if (index != -1 && index < static_cast<int>(this->managedLuaScripts.size()) - 1)
        {
            // Swap with the next script
            std::swap(this->managedLuaScripts[index], this->managedLuaScripts[index + 1]);

            // Update order indices
            this->managedLuaScripts[index].first = index;
            this->managedLuaScripts[index + 1].first = index + 1;

            // Update LuaScriptComponent order indices
            if (auto luaScriptCompPtr = NOWA::makeStrongPtr(this->managedLuaScripts[index].second))
            {
                luaScriptCompPtr->setOrderIndex(index);
            }
            if (auto luaScriptCompPtr = NOWA::makeStrongPtr(this->managedLuaScripts[index + 1].second))
            {
                luaScriptCompPtr->setOrderIndex(index + 1);
            }
        }
    }

    std::vector<boost::weak_ptr<LuaScriptComponent>> GameObjectController::getManagedLuaScripts() const
    {
        std::vector<boost::weak_ptr<LuaScriptComponent>> scripts;

        // Reserve space for efficiency
        scripts.reserve(this->managedLuaScripts.size());

        // Extract only the weak_ptr<LuaScriptComponent> while maintaining order
        for (const auto& pair : this->managedLuaScripts)
        {
            scripts.push_back(pair.second);
        }

        return scripts;
    }

    bool GameObjectController::isRuntimeDatablockCloneName(const Ogre::String& datablockName)
    {
        if (true == datablockName.empty())
        {
            return false;
        }

        return Ogre::StringUtil::startsWith(datablockName, "NOWA_RuntimeClone__", false);
    }

    bool GameObjectController::isScriptedDatablock(const Ogre::HlmsDatablock* datablock)
    {
        if (nullptr == datablock)
        {
            return false;
        }

        const Ogre::String* filename = nullptr;
        const Ogre::String* resourceGroup = nullptr;
        datablock->getFilenameAndResourceGroup(&filename, &resourceGroup);

        if (nullptr == filename || nullptr == resourceGroup)
        {
            return false;
        }

        // If both are valid & non-empty, it typically came from an HLMS script/material file.
        return (false == filename->empty()) && (false == resourceGroup->empty());
    }

    // Collect Hlms datablock names referenced by a MovableObject (Entity/Item) so we can
    // optionally destroy them after the renderables are gone.
    // NOTE: We only destroy datablocks when they have *no* linked renderables anymore.
    void GameObjectController::collectDatablockNamesFromMovable(Ogre::MovableObject* movableObject, std::unordered_set<Ogre::String>& outNames)
    {
        if (nullptr == movableObject)
        {
            return;
        }

        // v2 Item
        if (Ogre::Item* item = dynamic_cast<Ogre::Item*>(movableObject))
        {
            const size_t num = item->getNumSubItems();
            for (size_t i = 0u; i < num; ++i)
            {
                Ogre::HlmsDatablock* db = item->getSubItem(i)->getDatablock();
                if (db && db->getNameStr() && !db->getNameStr()->empty())
                {
                    outNames.insert(*db->getNameStr());
                }
            }
            return;
        }

        // Other MovableObject types (Lights, etc.) currently not handled.
    }

    Ogre::HlmsDatablock* GameObjectController::cloneDatablockUnique(Ogre::HlmsDatablock* originalDatablock, const Ogre::String& originalDatablockName, unsigned long gameObjectId, size_t subIndex)
    {
        if (nullptr == originalDatablock)
        {
            return nullptr;
        }

        const Ogre::String sanitizedOriginalName = sanitizeDatablockName(originalDatablockName);

        Ogre::Hlms* hlmsCreator = originalDatablock->getCreator();
        if (nullptr == hlmsCreator)
        {
            return nullptr;
        }

        unsigned int attemptIndex = 0u;

        while (true)
        {
            Ogre::String cloneName =
                "NOWA_RuntimeClone__" + sanitizedOriginalName + "__go_" + Ogre::StringConverter::toString(static_cast<unsigned long long>(gameObjectId)) + "__sub_" + Ogre::StringConverter::toString(static_cast<unsigned long>(subIndex));

            if (attemptIndex > 0u)
            {
                cloneName += "__" + Ogre::StringConverter::toString(static_cast<unsigned long>(attemptIndex));
            }

            // Avoid throwing exceptions: test first
            if (nullptr == hlmsCreator->getDatablock(cloneName))
            {
                return originalDatablock->clone(cloneName);
            }

            ++attemptIndex;
        }
    }

    void GameObjectController::registerSharedWidget(const Ogre::String& className, const Ogre::String& style, MyGUI::Widget* widget)
    {
        if (className.empty() || style.empty() || nullptr == widget)
        {
            return;
        }

        const Ogre::String key = className + "_" + style;

        auto it = this->sharedWidgetMap.find(key);
        if (it == this->sharedWidgetMap.end())
        {
            SharedWidgetEntry entry;
            entry.widget = widget;
            entry.className = className;
            entry.style = style;
            entry.refCount = 1;
            entry.currentOwner = nullptr;
            this->sharedWidgetMap.insert(std::make_pair(key, entry));

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] Registered shared widget: " + key);
        }
        else
        {
            // Already exists — just bump the ref count
            ++it->second.refCount;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] Shared widget ref++ : " + key + " refs=" + Ogre::StringConverter::toString(it->second.refCount));
        }
    }

    void GameObjectController::unregisterSharedWidget(const Ogre::String& className, const Ogre::String& style)
    {
        if (className.empty() || style.empty())
        {
            return;
        }

        const Ogre::String key = className + "_" + style;

        auto it = this->sharedWidgetMap.find(key);
        if (it == this->sharedWidgetMap.end())
        {
            return;
        }

        --it->second.refCount;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] Shared widget ref-- : " + key + " refs=" + Ogre::StringConverter::toString(it->second.refCount));

        if (it->second.refCount <= 0)
        {
            // Last user gone — destroy the widget on the render thread
            MyGUI::Widget* widgetToDestroy = it->second.widget;
            NOWA::GraphicsModule::RenderCommand cmd = [widgetToDestroy]()
            {
                if (nullptr != widgetToDestroy)
                {
                    MyGUI::Gui::getInstancePtr()->destroyWidget(widgetToDestroy);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "GameObjectController::unregisterSharedWidget");

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] Destroyed shared widget: " + key);

            this->sharedWidgetMap.erase(it);
        }
    }

    MyGUI::Widget* GameObjectController::getSharedWidget(const Ogre::String& className, const Ogre::String& style) const
    {
        const Ogre::String key = className + "_" + style;
        auto it = this->sharedWidgetMap.find(key);
        if (it != this->sharedWidgetMap.end())
        {
            return it->second.widget;
        }
        return nullptr;
    }

    bool GameObjectController::hasSharedWidget(const Ogre::String& className, const Ogre::String& style) const
    {
        const Ogre::String key = className + "_" + style;
        return this->sharedWidgetMap.find(key) != this->sharedWidgetMap.end();
    }

    void GameObjectController::setSharedWidgetOwner(const Ogre::String& className, const Ogre::String& style, void* owner)
    {
        const Ogre::String key = className + "_" + style;
        auto it = this->sharedWidgetMap.find(key);
        if (it != this->sharedWidgetMap.end())
        {
            it->second.currentOwner = owner;
        }
    }

    void* GameObjectController::getSharedWidgetOwner(const Ogre::String& className, const Ogre::String& style) const
    {
        const Ogre::String key = className + "_" + style;
        auto it = this->sharedWidgetMap.find(key);
        if (it != this->sharedWidgetMap.end())
        {
            return it->second.currentOwner;
        }
        return nullptr;
    }

    void GameObjectController::setSharedWidgetUserData(const Ogre::String& className, const Ogre::String& style, void* data)
    {
        const Ogre::String key = className + "_" + style;
        auto it = this->sharedWidgetMap.find(key);
        if (it != this->sharedWidgetMap.end())
        {
            it->second.userData = data;
        }
    }

    void* GameObjectController::getSharedWidgetUserData(const Ogre::String& className, const Ogre::String& style) const
    {
        const Ogre::String key = className + "_" + style;
        auto it = this->sharedWidgetMap.find(key);
        if (it != this->sharedWidgetMap.end())
        {
            return it->second.userData;
        }
        return nullptr;
    }

    void GameObjectController::destroyAllSharedWidgets()
    {
        for (auto& pair : this->sharedWidgetMap)
        {
            MyGUI::Widget* widgetToDestroy = pair.second.widget;
            if (nullptr != widgetToDestroy)
            {
                NOWA::GraphicsModule::RenderCommand cmd = [widgetToDestroy]()
                {
                    MyGUI::Gui::getInstancePtr()->destroyWidget(widgetToDestroy);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "GameObjectController::destroyAllSharedWidgets");
            }
        }
        this->sharedWidgetMap.clear();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObjectController] All shared widgets destroyed.");
    }

    void GameObjectController::tryDestroyDatablockIfUnused(const Ogre::String& datablockName)
    {
        if (true == datablockName.empty())
        {
            return;
        }

        // Hard rule: GameObject destruction only auto-destroys runtime clones created by NOWA.
        // Scripted datablocks must survive, even if currently unused.
        if (false == this->isRuntimeDatablockCloneName(datablockName))
        {
            return;
        }

        Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingleton().getHlmsManager();
        if (nullptr == hlmsManager)
        {
            return;
        }

        for (Ogre::HlmsTypes hlmsType : searchHlms)
        {
            Ogre::Hlms* hlms = hlmsManager->getHlms(hlmsType);
            if (nullptr == hlms)
            {
                continue;
            }

            Ogre::HlmsDatablock* datablock = hlms->getDatablock(datablockName);
            if (nullptr == datablock)
            {
                continue;
            }

            // Extra safety: never destroy datablocks that are backed by scripts (even if name matches by accident).
            if (true == this->isScriptedDatablock(datablock))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] NOT destroying datablock (scripted): " + datablockName);
                break;
            }

            const auto linkedRenderables = datablock->getLinkedRenderables();
            if (true == linkedRenderables.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] Destroying unused runtime clone datablock: " + datablockName);

                datablock->getCreator()->destroyDatablock(datablock->getName());
            }

            // A name can only exist in one HLMS type; stop after first hit.
            break;
        }
    }

    void GameObjectController::updateLuaScriptExecutionOrder(void)
    {
        // Sort by order index
        std::sort(this->managedLuaScripts.begin(), this->managedLuaScripts.end(),
            [](const auto a, const auto b)
            {
                return a.first < b.first;
            });

        // Reassign sequential indices to avoid gaps
        for (size_t i = 0; i < this->managedLuaScripts.size(); ++i)
        {
            this->managedLuaScripts[i].first = static_cast<unsigned int>(i);
            auto script = NOWA::makeStrongPtr(this->managedLuaScripts[i].second);
            if (nullptr != script)
            {
                script->setOrderIndex(static_cast<int>(i));
            }
        }
    }

    GameObject* GameObjectController::selectGameObject(int x, int y, Ogre::Camera* camera, Ogre::RaySceneQuery* raySceneQuery, bool raycastFromPoint)
    {
        GameObject* gameObject = nullptr;

        if (true == raycastFromPoint)
        {
            Ogre::MovableObject* targetMovableObject = nullptr;
            Ogre::Vector3 result = Ogre::Vector3::ZERO;
            Ogre::Real closestDistance = -1.0f;
            Ogre::Vector3 normal = Ogre::Vector3::ZERO;

            // check if there is an hit with an polygon of an entity
            if (MathHelper::getInstance()->getRaycastFromPoint(x, y, camera, Core::getSingletonPtr()->getOgreRenderWindow(), raySceneQuery, result, (size_t&)targetMovableObject, closestDistance, normal))
            {
                const Ogre::Any& userAny = targetMovableObject->getUserObjectBindings().getUserAny();
                if (!userAny.isEmpty())
                {
                    try
                    {
                        gameObject = Ogre::any_cast<GameObject*>(userAny);
                    }
                    catch (Ogre::Exception&)
                    {
                    }
                }
            }
        }
        else
        {
            Ogre::Real resultX;
            Ogre::Real resultY;
            MathHelper::getInstance()->mouseToViewPort(x, y, resultX, resultY, Core::getSingletonPtr()->getOgreRenderWindow());
            Ogre::Ray selectRay = camera->getCameraToViewportRay(resultX, resultY);
            raySceneQuery->setRay(selectRay);
            Ogre::RaySceneQueryResult& result = raySceneQuery->execute();

            for (const auto& it : result)
            {
                const Ogre::Any& userAny = it.movable->getUserObjectBindings().getUserAny();
                if (!userAny.isEmpty())
                {
                    try
                    {
                        // here no shared_ptr because in this scope the game object should not extend the lifecycle! Only shared where really necessary
                        gameObject = Ogre::any_cast<GameObject*>(userAny);
                    }
                    catch (Ogre::Exception&)
                    {
                    }
                }
            }
        }

        return gameObject;
    }

    GameObject* GameObjectController::selectGameObject(int x, int y, Ogre::Camera* camera, OgreNewt::World* ogreNewt, unsigned int categoryIds, Ogre::Real maxDistance, bool sorted)
    {
        GameObject* gameObject = nullptr;

        Ogre::Real resultX;
        Ogre::Real resultY;
        MathHelper::getInstance()->mouseToViewPort(x, y, resultX, resultY, Core::getSingletonPtr()->getOgreRenderWindow());
        // Get a world space ray as cast from the camera through a viewport position
        Ogre::Ray selectRay = camera->getCameraToViewportRay(resultX, resultY);
        Ogre::Vector3 startPoint = selectRay.getOrigin();
        Ogre::Vector3 endPoint = selectRay.getPoint(maxDistance);

        Ogre::Vector3 pos = Ogre::Vector3::ZERO;
        // OgreNewt::BasicRaycast ray(ogreNewt, startPoint, endPoint, sorted);
        // OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        OgreNewt::BasicRaycast ray(ogreNewt, startPoint, endPoint, sorted);

        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                Ogre::SceneNode* tempNode = static_cast<Ogre::SceneNode*>(info.mBody->getOgreNode());
                if (nullptr != tempNode)
                {
                    const Ogre::Any& userAny = tempNode->getUserObjectBindings().getUserAny();
                    if (!userAny.isEmpty())
                    {
                        try
                        {
                            // here no shared_ptr because in this scope the game object should not extend the lifecycle! Only shared where really necessary
                            gameObject = Ogre::any_cast<GameObject*>(userAny);
                        }
                        catch (Ogre::Exception&)
                        {
                        }
                    }
                }
            }
        }
        return gameObject;
    }

    std::pair<bool, Ogre::Vector3> GameObjectController::getTargetBodyPosition(int x, int y, Ogre::Camera* camera, OgreNewt::World* ogreNewt, unsigned int categoryIds, Ogre::Real maxDistance, bool sorted)
    {
        bool success = false;
        Ogre::Vector3 globalPos = Ogre::Vector3::ZERO;
        Ogre::Real resultX;
        Ogre::Real resultY;
        MathHelper::getInstance()->mouseToViewPort(x, y, resultX, resultY, Core::getSingletonPtr()->getOgreRenderWindow());
        // Get a world space ray as cast from the camera through a viewport position
        Ogre::Ray selectRay = camera->getCameraToViewportRay(resultX, resultY);

        // Get ray origing and end coordinates
        Ogre::Vector3 start = selectRay.getOrigin();
        Ogre::Vector3 end = selectRay.getPoint(maxDistance);

        // OgreNewt::BasicRaycast ray(ogreNewt, start, end, sorted);
        // OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();

        OgreNewt::BasicRaycast ray(ogreNewt, start, end, sorted);

        OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
        if (info.mBody)
        {
            unsigned int type = info.mBody->getType();
            unsigned int finalType = type & categoryIds;
            if (type == finalType)
            {
                globalPos = selectRay.getPoint(maxDistance * info.mDistance);
                success = true;
            }
        }
        return std::pair<bool, Ogre::Vector3>(success, globalPos);
    }

    void GameObjectController::initAreaForActiveObjects(Ogre::SceneManager* sceneManager, const Ogre::Vector3& position, Ogre::Real distance, unsigned int categoryIds, Ogre::Real updateFrequency)
    {
        this->currentSceneManager = sceneManager;
        this->sphereSceneQuery = this->currentSceneManager->createSphereQuery(Ogre::Sphere(position, distance));
        this->sphereSceneQuery->setQueryMask(categoryIds);
        this->sphereQueryUpdateFrequency = updateFrequency;
    }

    void GameObjectController::attachTriggerObserver(ITriggerSphereQueryObserver* triggerSphereQueryObserver)
    {
        this->triggerSphereQueryObservers.emplace_back(triggerSphereQueryObserver);
    }

    void GameObjectController::detachAndDestroyTriggerObserver(ITriggerSphereQueryObserver* triggerSphereQueryObserver)
    {
        auto it = std::find(this->triggerSphereQueryObservers.cbegin(), this->triggerSphereQueryObservers.cend(), triggerSphereQueryObserver);
        if (it != this->triggerSphereQueryObservers.end())
        {
            ITriggerSphereQueryObserver* observer = *it;
            this->triggerSphereQueryObservers.erase(it);
            delete observer;
            observer = nullptr;
        }
    }

    void GameObjectController::detachAndDestroyAllTriggerObserver(void)
    {
        for (auto it = this->triggerSphereQueryObservers.cbegin(); it != this->triggerSphereQueryObservers.cend();)
        {
            ITriggerSphereQueryObserver* observer = *it;
            it = this->triggerSphereQueryObservers.erase(it);
            delete observer;
            observer = nullptr;
        }
        this->triggerSphereQueryObservers.clear();
    }

    void GameObjectController::checkAreaForActiveObjects(const Ogre::Vector3& position, Ogre::Real dt, Ogre::Real distance, unsigned int categoryIds)
    {
        // TODO: Threadsafe queue command?
        if (0.0f < this->sphereQueryUpdateFrequency)
        {
            this->triggerUpdateTimer += dt;
        }
        // check area only 2x a second
        if (this->triggerUpdateTimer >= this->sphereQueryUpdateFrequency)
        {
            // this->triggerUpdateTimer = this->sphereQueryUpdateFrequency;
            // Attention:
            this->triggerUpdateTimer = 0.0f;

            Ogre::Sphere updateSphere(position, distance);
            this->sphereSceneQuery->setSphere(updateSphere);
            if (0 < categoryIds)
            {
                this->sphereSceneQuery->setQueryMask(categoryIds);
            }

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, position, distance]()
            {
                // check objects in range
                Ogre::SceneQueryResultMovableList& result = this->sphereSceneQuery->execute().movables;
                for (auto it = result.cbegin(); it != result.cend(); ++it)
                {
                    Ogre::MovableObject* movableObject = *it;

                    // if the query flags are part of the final category
                    // unsigned int finalCategory = this->sphereSceneQuery->getQueryMask() & movableObject->getQueryFlags();
                    // if (this->sphereSceneQuery->getQueryMask() == finalCategory)
                    {
                        NOWA::GameObject* gameObject = Ogre::any_cast<NOWA::GameObject*>(movableObject->getUserObjectBindings().getUserAny());
                        if (gameObject)
                        {
                            // when this is active, the onEnter callback will only be called once for the object!
                            auto it = this->triggeredGameObjects.find(gameObject->getId());
                            if (it == this->triggeredGameObjects.end())
                            {
                                // here also set the script to be called, so that in ActiveObjectsResultCallback can be run in script and call spawn callback for another script?
                                for (auto subIt = this->triggerSphereQueryObservers.cbegin(); subIt != this->triggerSphereQueryObservers.cend(); ++subIt)
                                {
                                    // notify the observer
                                    (*subIt)->onEnter(gameObject);
                                }
                                // add the game object to a map
                                this->triggeredGameObjects.emplace(gameObject->getId(), gameObject);
                            }
                        }
                    }
                }

                // go through the map with the triggered game objects that are in range
                for (auto it = this->triggeredGameObjects.cbegin(); it != this->triggeredGameObjects.cend(); ++it)
                {
                    GameObject* gameObject = it->second;
                    Ogre::Vector3 direction = position - gameObject->getPosition();
                    // if a game objects comes out of the range, remove it and notify the observer
                    Ogre::Real distanceToGameObject = direction.squaredLength();
                    if (distanceToGameObject > distance * distance)
                    {
                        for (auto subIt = this->triggerSphereQueryObservers.cbegin(); subIt != this->triggerSphereQueryObservers.cend(); ++subIt)
                        {
                            (*subIt)->onLeave(gameObject);
                        }
                        this->triggeredGameObjects.erase(it->first);
                        break;
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "GameObjectController::checkAreaForActiveObjects");
        }
    }

}; // namespace end NOWA