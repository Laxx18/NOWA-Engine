#include "NOWAPrecompiled.h"

// Attention: TEMPORARY. Logs how long deleting a game object takes, per component. Remove when the hitch on enemy death is found.
// #define NOWA_DELETE_TIMING

#ifdef NOWA_DELETE_TIMING
#include <chrono>
#endif
#include "AiLuaComponent.h"
#include "AiLuaGoalComponent.h"
#include "BackgroundScrollComponent.h"
#include "CameraComponent.h"
#include "DatablockPbsComponent.h"
#include "GameObject.h"
#include "GameObjectComponent.h"
#include "GameObjectController.h"
#include "LuaScriptComponent.h"
#include "MyGUIItemBoxComponent.h"
#include "OceanComponent.h"
#include "PhysicsComponent.h"
#include "WorkspaceComponents.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/Events.h"
#include "modules/DeployResourceModule.h"
#include "modules/WorkspaceModule.h"
#include "ocean/Ocean.h"
#include "ocean/OgreHlmsOcean.h"
#include "ocean/OgreHlmsOceanDatablock.h"
#include "utilities/MathHelper.h"
#include "utilities/XMLConverter.h"

#include "RenderQueueEnums.h"

#include "OgreConfigFile.h"
#include "OgreLodConfig.h"
#include "OgreLodStrategyManager.h"
#include "OgreMesh2Serializer.h"
#include "OgreMeshLodGenerator.h"
#include "OgreMeshManager2.h"
#include "OgrePixelCountLodStrategy.h"
#include "OgreSubMesh2.h"

#include <array>
#include <unordered_set>

// Diagnostic (Lax 2026-12-07, Level39 slow in NOWA-Design): when GameObjectController sets this map (NOWA_LOGIC_UPDATE_DIAG, only while
// simulating, only on the logic thread), every component update is timed and summed per component class. nullptr = no cost but one compare.
#define NOWA_COMPONENT_UPDATE_DIAG

#ifdef NOWA_COMPONENT_UPDATE_DIAG
#include <chrono>
#include <typeinfo>
#include <unordered_map>
#endif

namespace NOWA
{
#ifdef NOWA_COMPONENT_UPDATE_DIAG
    // Component class (typeid name) -> accumulated milliseconds and number of update calls. Owned by GameObjectController.cpp.
    std::unordered_map<const char*, std::pair<double, unsigned int>>* g_componentUpdateDiag = nullptr;
#endif

    using namespace rapidxml;
    using namespace luabind;

    GameObject::GameObject(Ogre::SceneManager* sceneManager, Ogre::SceneNode* sceneNode, Ogre::MovableObject* movableObject, const Ogre::String& category, const Ogre::String& renderCategory, bool dynamic, NOWA::eType type, unsigned long id) :
        sceneManager(sceneManager),
        sceneNode(sceneNode),
        movableObject(movableObject),
        type(type),
        clampObjectQuery(nullptr),
        centerOffset(Ogre::Vector3::ZERO),
        boundingBoxDraw(nullptr),
        bBatchRenderCommands(false),
        priorId(0),
        oldScale(Ogre::Vector3::UNIT_SCALE),
        selected(false),
        doNotDestroyMovableObject(false),
        bShowDebugData(false),
        luaScript(nullptr),
        bConnectPriority(false),
        timeSinceLastUpdate(2.0f),
        cachedLuaScriptComponent(nullptr),
        cachedAiLuaComponent(nullptr),
        cachedAiLuaGoalComponent(nullptr),
        bIsLoadingFromFile(false)
    {
        this->name = new Variant(GameObject::AttrName(), "Default", this->attributes);
        if (0 == id)
        {
            this->id = new Variant(GameObject::AttrId(), NOWA::makeUniqueID(), this->attributes, true);
        }
        else
        {
            this->id = new Variant(GameObject::AttrId(), id, this->attributes, true);
        }
        // No idea, if this should be used, but if its used: Check please, because luascriptcomponent is activated twice, hence connect is called twice! This causes much of trouble!
        // Because in GameObjectController at last:
        /*
            if (nullptr != mainGameObjectPtr)
            {
                mainGameObjectPtr->connect();
            }

            Is also called
        */
#if 0
		if (GameObjectController::MAIN_GAMEOBJECT_ID == this->id->getULong())
		{
			this->bConnectPriority = true;
		}
#endif

        this->typeName = new Variant(GameObject::AttrType(), Ogre::String(), this->attributes);

        // set once; keep read-only for the editor
        this->typeName->setReadOnly(false);
        this->typeName->setValue(Ogre::String(GameObject::typeToString(this->type)));
        this->typeName->setReadOnly(true);

        this->categoryId = new Variant(GameObject::AttrCategoryId(), static_cast<unsigned int>(0), this->attributes);
        this->renderCategoryId = new Variant(GameObject::AttrRenderCategoryId(), static_cast<unsigned int>(GameObjectController::ALL_CATEGORIES_ID), this->attributes);
        this->meshName = new Variant(GameObject::AttrMeshName(), Ogre::String(), this->attributes);

        this->actualizeDatablocks();

        // Special treatement for category
        {
            // List all available categories
            std::vector<Ogre::String> allCategories = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getAllCategoriesSoFar();
            this->category = new Variant(GameObject::AttrCategory(), allCategories, this->attributes);
            this->category->setListSelectedValue(category);
            this->category->addUserData(GameObject::AttrActionNeedRefresh());
        }

        // Special treatement for render category
        {
            // List all available categories
            std::vector<Ogre::String> allRenderCategories = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getAllRenderCategoriesSoFar();
            this->renderCategory = new Variant(GameObject::AttrRenderCategory(), allRenderCategories, this->attributes);
            this->renderCategory->setListSelectedValue(renderCategory);
            this->renderCategory->addUserData(GameObject::AttrActionNeedRefresh());
        }

        this->tagName = new Variant(GameObject::AttrTagName(), Ogre::String(), this->attributes);
        this->size = new Variant(GameObject::AttrSize(), Ogre::Vector3::ZERO, this->attributes);
        this->position = new Variant(GameObject::AttrPosition(), Ogre::Vector3::ZERO, this->attributes);
        this->scale = new Variant(GameObject::AttrScale(), Ogre::Vector3::ZERO, this->attributes);

        this->scale->addUserData(GameObject::AttrActionNeedRefresh());
        this->orientation = new Variant(GameObject::AttrOrientation(), Ogre::Vector3::ZERO, this->attributes);
        this->defaultDirection = new Variant(GameObject::AttrDefaultDirection(), Ogre::Vector3::UNIT_Z, this->attributes);
        this->dynamic = new Variant(GameObject::AttrDynamic(), dynamic, this->attributes);
        this->controlledByClientID = new Variant(GameObject::AttrControlledByClientID(), static_cast<unsigned int>(0), this->attributes);

        // Set some constraints
        this->id->setReadOnly(true);
        bool castShadows = true;
        bool visible = true;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &castShadows, &visible]()
        {
            // game object uses the unique name of the scene node
            if (nullptr != this->sceneNode)
            {
                this->sceneNode->setStatic(!this->dynamic->getBool());
            }
            if (nullptr != this->movableObject)
            {
                this->movableObject->setStatic(!this->dynamic->getBool());
                castShadows = this->movableObject->getCastShadows();
                visible = this->movableObject->getVisible();
            }
        };
        // Attention: This one deliberately stays a direct enqueueAndWait and is NOT batched.
        // The command writes castShadows and visible back into this stack frame and the two
        // Variants below are constructed from them immediately, so the command must have run
        // before this line returns.
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::GameObject setStatic");

        this->castShadows = new Variant(GameObject::AttrCastShadows(), castShadows, this->attributes);
        this->useReflection = new Variant(GameObject::AttrUseReflection(), false, this->attributes);
        this->useReflection->setDescription("Whether this object should reflect the scene. This only can be used if 'setUseReflection' is activated.");

        this->visible = new Variant(GameObject::AttrVisible(), visible, this->attributes);
        this->hideOnConnect = new Variant(GameObject::AttrHideOnConnect(), false, this->attributes);
        this->hideOnConnect->setDescription("If activated, this game object becomes invisible while the simulation runs "
                                            "and visible again on stop. The 'Visible' attribute is NOT modified, so the "
                                            "configured state is restored exactly. Useful for editor only helpers like path waypoints.");
        this->global = new Variant(GameObject::AttrGlobal(), false, this->attributes);
        this->clampY = new Variant(GameObject::AttrClampY(), false, this->attributes);

        // Note: referenceId will not be cloned, because its to special. The designer must adapt each time the ids!
        this->referenceId = new Variant(GameObject::AttrReferenceId(), static_cast<unsigned long>(0), this->attributes, false);

        this->renderQueueIndex = new Variant(GameObject::AttrRenderQueueIndex(), static_cast<unsigned int>(NOWA::RENDER_QUEUE_V2_MESH), this->attributes, false);
        this->renderDistance = new Variant(GameObject::AttrRenderDistance(), static_cast<unsigned int>(Core::getSingletonPtr()->getGlobalRenderDistance()), this->attributes, false);
        this->lodDistance = new Variant(GameObject::AttrLodDistance(), static_cast<unsigned int>(Core::getSingletonPtr()->getGlobalRenderDistance()), this->attributes, false);
        this->lodLevels = new Variant(GameObject::AttrLodLevels(), 4, this->attributes, false);
        this->lodLevels->setReadOnly(true);
        this->shadowRenderingDistance = new Variant(GameObject::AttrShadowDistance(), static_cast<unsigned int>(300), this->attributes, false);

        if (nullptr != this->sceneNode)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] Creating Gameobject " + this->id->getString() + " for scene node name: " + this->sceneNode->getName());
        }

        this->meshName->setDescription("Mesh location: '" + Core::getSingletonPtr()->getResourceFilePathName(this->meshName->getString()) + "'");
        this->category->setDescription("Only 30 distinct types are possible. Use also tag names in combination with categories. E.g. category: 'Enemy', tag names: 'Stone', 'EnemyMonster', 'Boss1', 'Boss2' etc.");
        this->renderCategory->setDescription("Only 30 distinct types are possible. Render categories are used for cameras. That is, which camera shall render which game objects. "
                                             "E.g. the LeftCamera shall render all game objects but the ones, which do belong to the RightCamera render category.");
        this->tagName
            ->setDescription("Tags are like sub-categories. E.g. several game objects may belong to the category 'Enemy', but one group may have a tag name 'Stone', the other 'Ship1', 'Ship2' etc. "
                             "This is useful when doing ray - casts on graphics base or physics base or creating physics materials between categories, to further distinquish, which tag has been hit in order to remove different energy amount.");
        this->dynamic->setDescription("Set to true, if you are sure, the game object will be moved always, else set to false due to performance reasons.");
        this->global->setDescription("This is useful if a project does consist of several scenes, which do share this game object, so when a change is made, it will be available for all scenes. "
                                     "Also a potential lua script will be made globally available for this game object in all scenes.");
        this->clampY->setDescription("This is useful when game object is loaded, so that it will be automatically placed upon the next lower game object."
                                     "Especially when the game object is a global one and will be loaded for different scenes, that start at a different height."
                                     "If there is no game object below, the next game object above is searched.If this also does not exist, the current y coordinate is just used.");
        this->renderQueueIndex->setDescription("Sets the render queue group index, which controls the rendering order of the game object. Possible values are from 0 to 255. Constraints: "
                                               "RenderQueue ID range [0; 100) & [200; 225) default to FAST (i.e. for v2 objects, like Items); RenderQueue ID range[100; 200)& [225; 256) default to V1_FAST(i.e. for v1 objects, like Overlays)");
        this->renderDistance->setDescription("Sets the render distance in meters til which the game object will be rendered. Default value is 1000.");
        this->shadowRenderingDistance
            ->setDescription("Sets the shadow rendering distance in meters til which the game object's shadow will be rendered. Default set to 300 meters, which means the game object's shadow will be rendered up to 300 meters.");
        this->lodDistance
            ->setDescription("Sets the lod distance in meters til which the game object vertex count will be reduced. Default set to 0, which means that for this game object no lod levels will be generated and the mesh never reduced. "
                             "There are always 4 levels of reduction, beginning at the given lod distance and increasing based on the bounding radius of the mesh of the game object. The mesh with the lod levels is also stored on the file disc."
                             "Note: Its also a performance thing, setting LOD will do it if game object is loaded.");
        this->lodLevels->setDescription("The current generated lod (level of detail) levels for this mesh.");
        this->defaultDirection->setDescription("The default local direction of the loaded mesh. Note: Its important: If the created mesh e.g. points to x-axis, its default direction should be set to (1 0 0)."
                                               " If it points to z-direction, its default direction should be set to (0 0 1) etc..");
    }

    GameObject::~GameObject()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] Destroying Gameobject " + this->id->getString());

        unsigned long id = this->id->getULong();

        this->delayedAddCommponentList.clear();
        this->luaScript = nullptr;

        auto it = this->attributes.begin();
        while (it != this->attributes.end())
        {
            Variant* variant = it->second;
            delete variant;
            variant = nullptr;
            ++it;
        }
        this->attributes.clear();

        NOWA::GraphicsModule::getInstance()->removeTrackedNode(this->sceneNode);

        if (nullptr != this->sceneNode || nullptr != this->movableObject || nullptr != this->boundingBoxDraw || nullptr != this->clampObjectQuery)
        {
            auto sceneNode = this->sceneNode;
            auto movableObject = this->movableObject;
            auto boundingBoxDraw = this->boundingBoxDraw;
            auto clampObjectQuery = this->clampObjectQuery;
            auto sceneManager = this->sceneManager;

            this->sceneNode = nullptr;
            this->movableObject = nullptr;
            this->boundingBoxDraw = nullptr;
            this->clampObjectQuery = nullptr;
            this->sceneManager = nullptr;

            // No 'this' capture � this is a destructor, 'this' is freed before
            // the render thread executes this lambda.
            NOWA::GraphicsModule::DestroyCommand destroyCommand = [sceneNode, movableObject, boundingBoxDraw, clampObjectQuery, sceneManager]()
            {
                if (nullptr != sceneNode)
                {
                    sceneNode->getUserObjectBindings().clear();
                }
                GameObject::destroyGameObjectResources(sceneNode, movableObject, boundingBoxDraw, clampObjectQuery, sceneManager);
            };
            GraphicsModule::getInstance()->enqueueDestroy(destroyCommand, "GameObject::~GameObject");
        }
    }

    void GameObject::destroyGameObjectResources(Ogre::SceneNode* sceneNode, Ogre::MovableObject* movableObject, Ogre::WireAabb* boundingBoxDraw, Ogre::RaySceneQuery* clampObjectQuery, Ogre::SceneManager* sceneManager)
    {
        Ogre::String name = (sceneNode != nullptr) ? sceneNode->getName() : "Unknown";
        std::unordered_set<Ogre::String> referencedDatablockNames;

        if (nullptr != movableObject)
        {
            // Datablocks are owned by HLMS and won't be destroyed automatically when a GameObject dies.
            NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->collectDatablockNamesFromMovable(movableObject, referencedDatablockNames);
        }

        if (nullptr != boundingBoxDraw)
        {
            sceneManager->destroyWireAabb(boundingBoxDraw);
        }

        if (nullptr != clampObjectQuery)
        {
            sceneManager->destroyQuery(clampObjectQuery);
        }

        // Only destroy movable if it exists
        if (nullptr != movableObject)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] Destroying movable object: " + movableObject->getName() + " (type=" + movableObject->getMovableType() + ")");

            if (true == movableObject->isAttached())
            {
                Ogre::SceneNode* parentNode = movableObject->getParentSceneNode();
                if (nullptr != parentNode)
                {
                    parentNode->detachObject(movableObject);
                }
            }
            sceneManager->destroyMovableObject(movableObject);

            // Now that renderables are gone, safely destroy unused datablocks
            for (const Ogre::String& datablockName : referencedDatablockNames)
            {
                NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->tryDestroyDatablockIfUnused(datablockName);
            }
        }

        // ALWAYS destroy scene node, even if movableObject was null
        if (nullptr != sceneNode)
        {
            // Detach (not destroy) any child nodes - they belong to other GameObjects
            // that will destroy their own nodes independently. We only own this node.
            Ogre::SceneNode* rootNode = sceneManager->getRootSceneNode();
            auto nodeIt = sceneNode->getChildIterator();
            std::vector<Ogre::Node*> childrenToReparent;
            while (nodeIt.hasMoreElements())
            {
                childrenToReparent.push_back(nodeIt.getNext());
            }
            for (Ogre::Node* child : childrenToReparent)
            {
                sceneNode->removeChild(child); // detach, don't destroy
                rootNode->addChild(child);     // re-parent to root so it stays valid
            }

            sceneNode->detachAllObjects();
            sceneManager->destroySceneNode(sceneNode);
        }
    }

    void GameObject::beginRenderCommandBatch(void)
    {
        // Attention: Opens a batch. Every enqueueRenderCommand() call after this point is only
        // collected instead of being dispatched, until endRenderCommandBatch() runs them all in
        // ONE enqueueAndWait. Without this, loading a game object costs about nine separate
        // blocking round trips to the render thread, and every round trip waits for the current
        // renderOneFrame() to finish (~16 ms with VSync). That alone was ~14 s for 100 objects.
        //
        // Attention: A batch must never stay open across a call that itself dispatches a render
        // command which then calls back into a batched setter (GameObject::init does exactly
        // that with setRenderQueueIndex). Close the batch before such a call - see
        // GameObjectFactory::createOrSetGameObjectFromXML.
        this->bBatchRenderCommands = true;
        this->batchedRenderCommands.clear();
    }

    void GameObject::endRenderCommandBatch(void)
    {
        this->bBatchRenderCommands = false;

        if (true == this->batchedRenderCommands.empty())
        {
            return;
        }

        // Attention: The vector is moved out first. The commands run on the render thread and may
        // (indirectly) call enqueueRenderCommand again; with bBatchRenderCommands already false
        // those go through the normal path, but the local copy also guarantees we are never
        // iterating a vector that someone else could still touch.
        std::vector<NOWA::GraphicsModule::RenderCommand> commandsToRun;
        commandsToRun.swap(this->batchedRenderCommands);

        NOWA::GraphicsModule::RenderCommand batchedCommand = [commandsToRun]()
        {
            for (const auto& singleCommand : commandsToRun)
            {
                if (nullptr != singleCommand)
                {
                    singleCommand();
                }
            }
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(batchedCommand), "GameObject::endRenderCommandBatch");
    }

    void GameObject::enqueueRenderCommand(NOWA::GraphicsModule::RenderCommand&& renderCommand, const char* commandName)
    {
        // Attention: Order is preserved, because the batch executes the commands in insertion
        // order inside a single render command. Anything that must read a result back on the
        // calling thread must NOT use this function, because a batched command has not run yet
        // when this returns (see the constructor, which reads castShadows/visible back and
        // therefore still uses enqueueAndWait directly).
        if (true == this->bBatchRenderCommands)
        {
            this->batchedRenderCommands.emplace_back(std::move(renderCommand));
            return;
        }

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), commandName);
    }

    bool GameObject::init(Ogre::MovableObject* newMovableObject)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, newMovableObject]()
        {
            Ogre::String name = this->name->getString();

            if (nullptr != newMovableObject)
            {
                if (nullptr != this->movableObject && newMovableObject != this->movableObject)
                {
                    auto sceneManager = this->sceneManager;
                    auto oldMovable = this->movableObject;

                    // Attention: formerly the old movable was only destroyed without doNotDestroyMovableObject. But a component that owns
                    // its item (all procedural components) sets that flag BEFORE its first init(item). The old movable at that moment is
                    // not the component's: it is the item a clone got from the original's mesh (GameObjectController::internalClone) or
                    // the placeholder of the scene load. It stayed attached and was never destroyed: rendered twice, leaked per clone,
                    // and still pointing at the ORIGINAL's mesh, which the original removes from the MeshManager on its next rebuild.
                    // Components destroy their own item and call nullMovableObject() before they build a new one, so an old movable
                    // that is still set here, is never owned by a component and is destroyed in both cases.
                    if (sceneManager->hasMovableObject(oldMovable))
                    {
                        if (nullptr != this->boundingBoxDraw)
                        {
                            this->boundingBoxDraw->track(nullptr);
                        }

                        Ogre::SceneNode* oldParentNode = oldMovable->getParentSceneNode();
                        if (nullptr != oldParentNode)
                        {
                            oldParentNode->detachObject(oldMovable);
                        }
                        sceneManager->destroyMovableObject(oldMovable);
                    }

                    this->movableObject = nullptr;
                }

                this->movableObject = newMovableObject;

                bool nodeVisible = this->visible->getBool();

                this->movableObject->setVisible(nodeVisible);

                if (nullptr != this->movableObject && "DummyItem" == this->movableObject->getName())
                {
                    for (const auto& component : this->gameObjectComponents)
                    {
                        auto compPtr = std::get<COMPONENT>(component);
                        auto* showDummyItemAttr = compPtr->getAttribute("Show Dummy Item");
                        if (true == std::get<COMPONENT>(component)->bConnected)
                        {
                            auto* showDummyItemAttr = compPtr->getAttribute("Show Dummy Item");
                            if (nullptr != showDummyItemAttr)
                            {
                                NOWA::GraphicsModule::RenderCommand cmd = [this, nodeVisible, showDummyItemAttr]()
                                {
                                    this->movableObject->setVisible(nodeVisible && showDummyItemAttr->getBool());
                                };
                                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "GameObject::setVisible");
                            }
                        }
                    }
                }
            }

            // Terrain e.g. has no entity
            if (nullptr != this->movableObject)
            {
                this->movableObject->getUserObjectBindings().setUserAny(Ogre::Any(this));
                this->movableObject->setQueryFlags(this->categoryId->getUInt());
                this->movableObject->setVisibilityFlags(this->renderCategoryId->getUInt());
                this->movableObject->setCastShadows(this->castShadows->getBool());

                bool nodeVisible = this->visible->getBool();

                const auto cameraCompPtr = NOWA::makeStrongPtr(this->getComponent<CameraComponent>());
                if (nullptr != cameraCompPtr)
                {
                    this->visible->setValue(visible);

                    if (nullptr != this->movableObject)
                    {
                        if (nullptr != this->movableObject && "DummyItem" == this->movableObject->getName())
                        {
                            auto* showDummyItemAttr = cameraCompPtr->getAttribute("Show Dummy Item");
                            if (nullptr != showDummyItemAttr)
                            {
                                // Main/Active camera: Do not show dummy item at any situation!
                                if (cameraCompPtr->getCamera() == AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera() || cameraCompPtr->getOwner()->getId() == GameObjectController::MAIN_CAMERA_ID)
                                {
                                    this->movableObject->setVisible(false);
                                }
                                else
                                {
                                    this->movableObject->setVisible(visible && showDummyItemAttr->getBool());
                                }
                            }
                        }
                    }
                }
                else
                {
                    this->movableObject->setVisible(nodeVisible);

                    if (nullptr != this->movableObject && "DummyItem" == this->movableObject->getName())
                    {
                        for (const auto& component : this->gameObjectComponents)
                        {
                            auto compPtr = std::get<COMPONENT>(component);
                            auto* showDummyItemAttr = compPtr->getAttribute("Show Dummy Item");
                            if (true == std::get<COMPONENT>(component)->bConnected)
                            {
                                auto* showDummyItemAttr = compPtr->getAttribute("Show Dummy Item");
                                if (nullptr != showDummyItemAttr)
                                {
                                    NOWA::GraphicsModule::RenderCommand cmd = [this, nodeVisible, showDummyItemAttr]()
                                    {
                                        this->movableObject->setVisible(nodeVisible && showDummyItemAttr->getBool());
                                    };
                                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "GameObject::setVisible");
                                }
                            }
                        }
                    }
                }

                // calculate size and offset from center
                // Ogre::AxisAlignedBox boundingBox = newEntity->getMesh()->getBounds();
                this->refreshSize(this->sceneNode->getScale());

                if (NOWA::ITEM == this->type || NOWA::PLANE == this->type)
                {
                    Ogre::Item* item = this->getMovableObjectUnsafe<Ogre::Item>();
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

                this->setRenderQueueIndex(this->movableObject->getRenderQueueGroup());
                // Note: Ogre runs in kilometers where as NOWA in meters as newton does
                unsigned int renderDistance = static_cast<unsigned int>(this->movableObject->getRenderingDistance());

                // Movable Object has infinite render distance (0) � determine the correct value.
                if (0 == renderDistance)
                {
                    // Prefer the already-stored value if it is valid (non-zero).
                    unsigned int storedDistance = static_cast<unsigned int>(this->renderDistance->getReal());
                    if (storedDistance > 0)
                    {
                        renderDistance = storedDistance;
                    }
                    else
                    {
                        // Fall back to global, then hard minimum.
                        renderDistance = Core::getSingletonPtr()->getGlobalRenderDistance();
                        if (0 == renderDistance)
                        {
                            renderDistance = 1000;
                        }
                    }
                    this->renderDistance->setValue(renderDistance);
                }

                this->movableObject->setRenderingDistance(static_cast<Ogre::Real>(renderDistance));
            }
            this->sceneNode->getUserObjectBindings().setUserAny(Ogre::Any(this));

            // Attention: The debug wire AABB is NOT created here anymore. It is only ever used by
            // showBoundingBox(), i.e. when the user selects the object in the editor. Creating one
            // per game object at load time showed up in the profiler with 3.6% self time for a
            // feature that most objects never use. It is now created lazily in showBoundingBox().
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::init");

        return true;
    }

    bool GameObject::assignMesh(Ogre::MovableObject* newMovableObject)
    {
        if (nullptr == newMovableObject)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObject] AssignMesh failed: newMovableObject is null");
            return false;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, newMovableObject]()
        {
            // Assign new movable object
            this->movableObject = newMovableObject;

            // Attach to scene node
            this->sceneNode->attachObject(this->movableObject);

            // Set up movable object properties
            this->movableObject->getUserObjectBindings().setUserAny(Ogre::Any(this));
            this->movableObject->setQueryFlags(this->categoryId->getUInt());
            this->movableObject->setVisibilityFlags(this->renderCategoryId->getUInt());
            this->movableObject->setCastShadows(this->castShadows->getBool());

            // Update GameObject type based on movable object type
            if (dynamic_cast<Ogre::Item*>(this->movableObject))
            {
                this->type = NOWA::ITEM;
                this->typeName->setReadOnly(false);
                this->typeName->setValue(Ogre::String(GameObject::typeToString(this->type)));
                this->typeName->setReadOnly(true);
            }

            // Refresh size and bounds
            this->refreshSize(this->sceneNode->getScale());

            // Set up render properties
            this->setRenderQueueIndex(this->renderQueueIndex->getUInt());
            this->movableObject->setRenderingDistance(this->renderDistance->getReal());

            // Attention: no dataBlocks.clear() here anymore. The Variants stay in the attributes list, so clear() left orphaned
            // DataBlock0..n attributes behind and actualizeDatablocks created a second set with the same names.
            // actualizeDatablocks reuses the existing entries and hides the ones the new mesh has no sub item for.
            this->actualizeDatablocks();

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] Successfully assigned new mesh to: " + this->name->getString());
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::assignMesh");

        return true;
    }

    void GameObject::swapMovableObject(Ogre::MovableObject* newMovableObject, Ogre::MovableObject*& outOldMovableObject)
    {
        if (nullptr == newMovableObject)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObject] SwapMovableObject: newMovableObject is null");
            outOldMovableObject = nullptr;
            return;
        }

        // Capture for lambda � outOldMovableObject is written inside enqueueAndWait
        // so it is safe to read after the call returns (blocking).
        Ogre::MovableObject*& outRef = outOldMovableObject;

        GraphicsModule::RenderCommand renderCommand = [this, newMovableObject, &outRef]()
        {
            // Hand the old pointer back to caller � detach but do NOT destroy
            outRef = this->movableObject;
            if (outRef && outRef->getParentSceneNode())
            {
                this->sceneNode->detachObject(outRef);
            }

            // Install the new movable object
            this->movableObject = newMovableObject;
            this->sceneNode->attachObject(this->movableObject);

            // Mirror everything that init() does after setting movableObject:
            this->movableObject->getUserObjectBindings().setUserAny(Ogre::Any(this));
            this->movableObject->setQueryFlags(this->categoryId->getUInt());
            this->movableObject->setVisibilityFlags(this->renderCategoryId->getUInt());
            this->movableObject->setCastShadows(this->castShadows->getBool());

            this->refreshSize(this->sceneNode->getScale());

            // Apply fresnel fix to new subitems, same as init()
            if (NOWA::ITEM == this->type || NOWA::PLANE == this->type)
            {
                Ogre::Item* item = this->getMovableObjectUnsafe<Ogre::Item>();
                for (size_t i = 0; i < item->getNumSubItems(); ++i)
                {
                    auto* db = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(i)->getDatablock());
                    if (db)
                    {
                        if (db->getWorkflow() != Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow && db->getWorkflow() != Ogre::HlmsPbsDatablock::MetallicWorkflow)
                        {
                            db->setFresnel(Ogre::Vector3(0.01f, 0.01f, 0.01f), false);
                        }
                    }
                }
            }

            this->setRenderQueueIndex(this->movableObject->getRenderQueueGroup());

            unsigned int renderDist = static_cast<unsigned int>(this->movableObject->getRenderingDistance());
            if (0 == renderDist)
            {
                renderDist = Core::getSingletonPtr()->getGlobalRenderDistance();
                if (0 == renderDist)
                {
                    renderDist = 1000;
                }
            }
            this->renderDistance->setValue(renderDist);
            this->movableObject->setRenderingDistance(static_cast<Ogre::Real>(renderDist));

            // Scene node binding stays valid (still same node, just new movable)
            this->sceneNode->getUserObjectBindings().setUserAny(Ogre::Any(this));

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] swapMovableObject: swapped to '" + newMovableObject->getName() + "' on '" + this->name->getString() + "'");
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::swapMovableObject");
    }

    void GameObject::restoreMovableObject(Ogre::MovableObject* restoredMovableObject, bool destroyCurrent)
    {
        if (nullptr == restoredMovableObject)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GameObject] RestoreMovableObject: restoredMovableObject is null");
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this, restoredMovableObject, destroyCurrent]()
        {
            // Detach current (the editable item)
            if (this->movableObject)
            {
                if (this->movableObject->getParentSceneNode())
                {
                    this->sceneNode->detachObject(this->movableObject);
                }

                if (destroyCurrent)
                {
                    // Caller said it's safe to destroy (e.g. editable mesh already removed by MeshManager)
                    if (this->sceneManager->hasMovableObject(this->movableObject))
                    {
                        this->sceneManager->destroyMovableObject(this->movableObject);
                    }
                }
                // If destroyCurrent==false, MeshModifyComponent destroys it itself
                // via destroyItem() before calling restoreMovableObject
                this->movableObject = nullptr;
            }

            // Restore the original
            this->movableObject = restoredMovableObject;
            this->sceneNode->attachObject(this->movableObject);

            // Restore all flags � mirror init() exactly
            this->movableObject->getUserObjectBindings().setUserAny(Ogre::Any(this));
            this->movableObject->setQueryFlags(this->categoryId->getUInt());
            this->movableObject->setVisibilityFlags(this->renderCategoryId->getUInt());
            this->movableObject->setCastShadows(this->castShadows->getBool());

            this->refreshSize(this->sceneNode->getScale());

            if (NOWA::ITEM == this->type || NOWA::PLANE == this->type)
            {
                Ogre::Item* item = this->getMovableObjectUnsafe<Ogre::Item>();
                for (size_t i = 0; i < item->getNumSubItems(); ++i)
                {
                    auto* db = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(i)->getDatablock());
                    if (db)
                    {
                        if (db->getWorkflow() != Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow && db->getWorkflow() != Ogre::HlmsPbsDatablock::MetallicWorkflow)
                        {
                            db->setFresnel(Ogre::Vector3(0.01f, 0.01f, 0.01f), false);
                        }
                    }
                }
            }

            this->setRenderQueueIndex(this->movableObject->getRenderQueueGroup());

            unsigned int renderDist = static_cast<unsigned int>(this->movableObject->getRenderingDistance());
            if (0 == renderDist)
            {
                renderDist = Core::getSingletonPtr()->getGlobalRenderDistance();
                if (0 == renderDist)
                {
                    renderDist = 1000;
                }
            }
            this->renderDistance->setValue(renderDist);
            this->movableObject->setRenderingDistance(static_cast<Ogre::Real>(renderDist));

            this->sceneNode->getUserObjectBindings().setUserAny(Ogre::Any(this));

            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] restoreMovableObject: restored '" + restoredMovableObject->getName() + "' on '" + this->name->getString() + "'");
        };

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::restoreMovableObject");
    }

    void GameObject::refreshSize(const Ogre::Vector3& scale)
    {
        if (nullptr != this->movableObject)
        {
            Ogre::Aabb boundingBox = this->movableObject->getLocalAabb();
            this->size->setReadOnly(false);
            this->size->setValue(((boundingBox.getMaximum() - boundingBox.getMinimum())) * scale);
            this->size->setReadOnly(true);
            this->centerOffset = (boundingBox.getMinimum() + (size->getVector3() / 2.0f)) * scale;
        }
    }

    void GameObject::setDataBlocks(const std::vector<Ogre::String>& loadedDatablocks)
    {
        // Backward compatibility, only refresh if there are more data blocks loaded
        if (loadedDatablocks.size() >= this->dataBlocks.size())
        {
            // Attention: resize alone left nullptr entries for every slot that did not exist yet. That happens for all game objects
            // whose item is created later by a component (procedural block, platform ...): at load time there are no sub items yet,
            // so dataBlocks is empty and became a list of nullptrs. actualizeDatablocks only updated existing non-null entries, so
            // these slots stayed nullptr until the mesh was rebuilt (assignMesh) and cloning such an object crashed in internalClone.
            // So create the Variant for each new slot.
            this->dataBlocks.resize(loadedDatablocks.size(), nullptr);
            for (size_t i = 0; i < loadedDatablocks.size(); i++)
            {
                if (nullptr == this->dataBlocks[i])
                {
                    this->dataBlocks[i] = new Variant(GameObject::AttrDataBlock() + Ogre::StringConverter::toString(i), loadedDatablocks[i], this->attributes);
                }
                else if ("" != loadedDatablocks[i])
                {
                    this->dataBlocks[i]->setValue(loadedDatablocks[i]);
                }
            }
        }
    }

    void GameObject::nullMovableObject(void)
    {
        // Attention: formerly only nulled with doNotDestroyMovableObject. The procedural components also call this in postInit after
        // they destroyed the items a clone inherited from the original, when the flag is not set yet. The pointer then stayed set to
        // the destroyed item until the first init(item), and everything that read the movable in between (dynamic_cast in
        // getMovableObject<>(), setVisible, render distance) touched freed memory. Every caller destroys the movable itself.
        {
            this->movableObject = nullptr;

            // Attention: a component that owns its item (procedural block, platform, thorn ...) destroys it itself and calls this
            // afterwards. The selection wire box still tracked that destroyed item, so every frame Ogre's WireAabb::_updateTracking
            // read the freed item, until the game object itself was destroyed. That happened when a SELECTED procedural object was
            // deleted (heap corruption, crash later in SelectionManager) or rebuilt by an attribute change. So stop tracking here.
            if (nullptr != this->boundingBoxDraw)
            {
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(
                    [this]()
                    {
                        if (nullptr != this->boundingBoxDraw)
                        {
                            this->boundingBoxDraw->track(nullptr);
                        }
                    },
                    "GameObject::nullMovableObject::untrackBoundingBox");
            }
        }
    }

    void GameObject::actualizeDatablockName(const Ogre::String& datablockName, unsigned short index)
    {
        if (index < this->dataBlocks.size())
        {
            if (false == datablockName.empty())
            {
                if (nullptr != this->dataBlocks[index])
                {
                    this->dataBlocks[index]->setValue(datablockName);
                }
            }
        }
    }

    void GameObject::actualizeDatablocks(void)
    {
        if (NOWA::ITEM == this->type || NOWA::PLANE == this->type)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                Ogre::Item* item = this->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr != item)
                {
                    this->meshName->setReadOnly(false);
                    this->meshName->setValue(item->getMesh()->getName());
                    this->meshName->setReadOnly(true);

                    for (size_t i = 0; i < item->getNumSubItems(); i++)
                    {
                        auto datablock = item->getSubItem(i)->getDatablock();
                        Ogre::String datablockName = "Missing";
                        if (nullptr != datablock)
                        {
                            // Attention: getNameStr returns nullptr, if the creator Hlms has no entry with a name string for this datablock
                            // (e.g. a default datablock Ogre fell back to, because the mesh has no tangents for the wanted normal maps).
                            const Ogre::String* datablockNameStr = datablock->getNameStr();
                            if (nullptr != datablockNameStr)
                            {
                                datablockName = *datablockNameStr;
                            }
                            else
                            {
                                datablockName = datablock->getName().getFriendlyText();
                            }
                        }
                        else
                        {
                            item->getSubItem(i)->setDatablock(datablockName);
                        }

                        // If the Variant for this index already exists, only update
                        // its value. emplace_back on repeated calls corrupts the array
                        // because the attributes map key collides with the old entry.
                        if (i < this->dataBlocks.size())
                        {
                            if (nullptr == this->dataBlocks[i])
                            {
                                this->dataBlocks[i] = new Variant(GameObject::AttrDataBlock() + Ogre::StringConverter::toString(i), datablockName, this->attributes);
                            }
                            else
                            {
                                this->dataBlocks[i]->setValue(datablockName);
                                this->dataBlocks[i]->setVisible(true);
                            }
                        }
                        else
                        {
                            this->dataBlocks.emplace_back(new Variant(GameObject::AttrDataBlock() + Ogre::StringConverter::toString(i), datablockName, this->attributes));
                        }

                        if (nullptr != datablock)
                        {
                            // Attention: getFilenameAndResourceGroup sets both pointers to nullptr, if the creator Hlms has no entry for this datablock,
                            // and getNameStr returns nullptr in the same case. Both were dereferenced without check.
                            const Ogre::String* fileName = nullptr;
                            const Ogre::String* resourceGroup = nullptr;
                            datablock->getFilenameAndResourceGroup(&fileName, &resourceGroup);
                            if (nullptr != fileName && nullptr != resourceGroup && false == fileName->empty())
                            {
                                Ogre::String data = "File: '" + *fileName + "'\n Resource group name: '" + *resourceGroup + "'";
                                this->dataBlocks[i]->setDescription(data);
                            }
                        }
                    }

                    // Entries the current mesh has no sub item for (mesh changed, procedural rebuild with fewer sub meshes):
                    // empty and hidden, so they are neither shown, written to XML, cloned nor applied to a not existing sub item.
                    for (size_t i = item->getNumSubItems(); i < this->dataBlocks.size(); i++)
                    {
                        if (nullptr != this->dataBlocks[i])
                        {
                            this->dataBlocks[i]->setValue(Ogre::String(""));
                            this->dataBlocks[i]->setDescription("");
                            this->dataBlocks[i]->setVisible(false);
                        }
                    }
                }
                else
                {
                    this->meshName->setVisible(false);
                }
            };
            this->enqueueRenderCommand(std::move(renderCommand), "GameObject::actualizeDatablocks");
        }

        this->meshName->setReadOnly(true);
    }

    LuaScriptComponent* GameObject::getCachedLuaScriptComponent(void) const
    {
        return this->cachedLuaScriptComponent;
    }

    AiLuaComponent* GameObject::getCachedAiLuaComponent(void) const
    {
        return this->cachedAiLuaComponent;
    }

    AiLuaGoalComponent* GameObject::getCachedAiLuaGoalComponent(void) const
    {
        return this->cachedAiLuaGoalComponent;
    }

    const char* GameObject::typeToString(NOWA::eType t)
    {
        switch (t)
        {
        case NOWA::NONE:
            return "NONE";
        case NOWA::ITEM:
            return "ITEM";
        case NOWA::SCENE_NODE:
            return "SCENE_NODE";
        case NOWA::PLANE:
            return "PLANE";
        case NOWA::MIRROR:
            return "MIRROR";
        case NOWA::CAMERA:
            return "CAMERA";
        case NOWA::REFLECTION_CAMERA:
            return "REFLECTION_CAMERA";
        case NOWA::TERRA:
            return "TERRA";
        case NOWA::OCEAN:
            return "OCEAN";
        case NOWA::CUSTOM:
            return "CUSTOM";
        default:
            return "UNKNOWN";
        }
    }

    bool GameObject::postInit(void)
    {
        bool isInGame = Core::getSingletonPtr()->getIsGame();
        for (unsigned int i = 0; i < static_cast<unsigned int>(this->gameObjectComponents.size());)
        {
            if (false == std::get<COMPONENT>(this->gameObjectComponents[i])->postInit())
            {
                this->deleteComponentByIndex(i);
            }
            else
            {
                if (false == isInGame)
                {
                    // Resets all attribute setter back
                    std::get<COMPONENT>(this->gameObjectComponents[i])->resetChanges();
                }
                i++;
            }
        }

        return true;
    }

    void GameObject::resetVariants(void)
    {
        Ogre::String oldCustomString = this->getCustomDataString();
        this->setCustomDataString(GameObject::AttrCustomDataSkipCreation());

        LuaScriptComponent* luaScriptRaw = this->cachedLuaScriptComponent;

        for (unsigned int i = 0; i < static_cast<unsigned int>(this->gameObjectComponents.size()); i++)
        {
            auto gameObjectCompPtr = std::get<COMPONENT>(this->gameObjectComponents[i]);

            if (gameObjectCompPtr.get() != luaScriptRaw)
            {
                gameObjectCompPtr->resetVariants();
            }
        }

        // Resets all variants so that all setter of all this game object and all its components are called
        for (size_t i = 0; i < this->attributes.size(); i++)
        {
            if (true == this->attributes[i].second->hasChanged())
            {
                // Special case: setGlobal is a huge operation, copies lua scripts, col files etc. Its not handleable at runtime and hence not undo able
                if (GameObject::AttrGlobal() == this->attributes[i].first)
                {
                    continue;
                }

                Ogre::String attributeName = this->attributes[i].second->getName();

                if (attributeName != GameObject::AttrLodDistance() && attributeName != GameObject::AttrLodLevels() && attributeName != GameObject::AttrVisible())
                {
                    this->actualizeValue(this->attributes[i].second);
                }

                if (attributeName == GameObject::AttrVisible())
                {
                    this->setLoadedVisible(this->attributes[i].second->getBool());
                }
            }
            this->attributes[i].second->resetChange();
        }

        this->setCustomDataString(oldCustomString);
    }

    void GameObject::resetChanges()
    {
        for (unsigned int i = 0; i < static_cast<unsigned int>(this->gameObjectComponents.size()); i++)
        {
            std::get<COMPONENT>(this->gameObjectComponents[i])->resetChanges();
        }
        for (size_t i = 0; i < this->attributes.size(); i++)
        {
            this->attributes[i].second->resetChange();
        }
    }

    bool GameObject::connectPriority(void)
    {
        LuaScriptComponent* luaScriptRaw = this->cachedLuaScriptComponent;
        AiLuaComponent* aiLuaRaw = this->cachedAiLuaComponent;
        AiLuaGoalComponent* aiLuaGoalRaw = this->cachedAiLuaGoalComponent;

        if (true == this->bConnectPriority)
        {
            for (const auto& component : this->gameObjectComponents)
            {
                const GameObjectCompPtr gameObjectCompPtr = std::get<COMPONENT>(component);
                gameObjectCompPtr->bConnectPriority = true;

                bool luaScriptNoCompileErrors = true;

                if (gameObjectCompPtr.get() == luaScriptRaw)
                {
                    luaScriptNoCompileErrors = luaScriptRaw->compileScript();
                }
                else if (gameObjectCompPtr.get() != aiLuaRaw)
                {
                    gameObjectCompPtr->bConnectedSuccess = gameObjectCompPtr->connect();
                }
                else if (gameObjectCompPtr.get() != aiLuaGoalRaw)
                {
                    gameObjectCompPtr->bConnectedSuccess = gameObjectCompPtr->connect();
                }
            }
        }
        else
        {
            for (const auto& component : this->gameObjectComponents)
            {
                const GameObjectCompPtr gameObjectCompPtr = std::get<COMPONENT>(component);

                // BEFORE: two dynamic_pointer_casts per element
                // AFTER: two raw pointer comparisons
                if (gameObjectCompPtr.get() != luaScriptRaw && gameObjectCompPtr.get() != aiLuaRaw && gameObjectCompPtr.get() != aiLuaGoalRaw)
                {
                    if (true == gameObjectCompPtr->getConnectPriority())
                    {
                        gameObjectCompPtr->bConnectedSuccess = gameObjectCompPtr->connect();
                    }
                }
            }
        }
        return true;
    }

    bool GameObject::connect(void)
    {
        // Use cached raw pointers � no component scan, no atomic refcount lock.
        // These are set once in postInit() and cleared in destroy().
        LuaScriptComponent* luaScriptRaw = this->cachedLuaScriptComponent;
        AiLuaComponent* aiLuaRaw = this->cachedAiLuaComponent;
        AiLuaGoalComponent* aiLuaGoalRaw = this->cachedAiLuaGoalComponent;

        // Problem: When lua script is connected first and initialisations done inside,
        // e.g. ragdoll etc. no ragdoll is yet available, so only compile here.
        bool luaScriptNoCompileErrors = true;

        if (nullptr != luaScriptRaw)
        {
            // Compile before all other components so that other components can react on compile errors
            if (false == luaScriptRaw->getLuaScript()->isCompiled())
            {
                luaScriptNoCompileErrors = luaScriptRaw->compileScript();
            }
        }

        if (true == luaScriptNoCompileErrors)
        {
            for (const auto& component : this->gameObjectComponents)
            {
                const GameObjectCompPtr gameObjectCompPtr = std::get<COMPONENT>(component);

                if (true == gameObjectCompPtr->getConnectPriority())
                {
                    continue;
                }

                // Connect all components except LuaScriptComponent, AiLuaComponent and
                // AiLuaGoalComponent � those are connected exclusively by GameObjectController
                // via its managedLuaScripts loop, which controls their execution order.
                //
                // Attention: this MUST be a real type test, not a comparison against the cached
                // raw pointers. If a cache is still nullptr at this point (it is only filled in
                // postInit(), and a component added at runtime or an early connect can leave it
                // unset), then "gameObjectCompPtr.get() != nullptr" evaluates to true and the
                // component slips through the filter. It then gets connected here AND a second
                // time in the managedLuaScripts loop � which made every Lua "connect" function
                // run twice, duplicating everything registered inside it (reactOnFadeCompleted
                // closures, event listeners, ...).
                if (nullptr != boost::dynamic_pointer_cast<LuaScriptComponent>(gameObjectCompPtr))
                {
                    continue;
                }
                if (nullptr != boost::dynamic_pointer_cast<AiLuaComponent>(gameObjectCompPtr))
                {
                    continue;
                }
                if (nullptr != boost::dynamic_pointer_cast<AiLuaGoalComponent>(gameObjectCompPtr))
                {
                    continue;
                }

                gameObjectCompPtr->bConnectedSuccess = gameObjectCompPtr->connect();
            }
        }

        if (true == this->hideOnConnect->getBool())
        {
            // Applied last on purpose, so nothing a component does during its own
            // connect() can override it again.
            this->applyRuntimeVisibility(false);
        }

        return true;
    }

    bool GameObject::disconnect(void)
    {
        if (true == AppStateManager::getSingletonPtr()->isSafeToDispatchEvents())
        {
            // Reset stuff from life AdaptiveQualityLevel from WorkspaceModule
            this->setPerformanceRenderDistance(this->renderDistance->getUInt());
            this->setPerformanceShadowRenderingDistance(this->shadowRenderingDistance->getUInt());
        }
        for (const auto& component : this->gameObjectComponents)
        {
            std::get<COMPONENT>(component)->disconnect();
        }

        if (true == this->hideOnConnect->getBool())
        {
            // Restore whatever the 'Visible' attribute actually says. It was never
            // modified while hidden, so this is exactly the configured state.
            this->applyRuntimeVisibility(this->visible->getBool());
        }

        return true;
    }

    bool GameObject::onCloned(void)
    {
        for (const auto& component : this->gameObjectComponents)
        {
            std::get<COMPONENT>(component)->onCloned();
        }
        return true;
    }

    void GameObject::destroy(void)
    {
        // Clear caches before components are torn down
        this->cachedLuaScriptComponent = nullptr;
        this->cachedAiLuaComponent = nullptr;
        this->cachedAiLuaGoalComponent = nullptr;

#ifdef NOWA_DELETE_TIMING
        // Attention: TEMPORARY. Which component makes deleting a game object slow (onRemoveComponent and destructor).
        const auto deleteTimingStart = std::chrono::steady_clock::now();
        Ogre::String deleteTimingText;
#endif

        for (auto it = this->gameObjectComponents.cbegin(); it != this->gameObjectComponents.cend(); ++it)
        {
#ifdef NOWA_DELETE_TIMING
            const auto componentStart = std::chrono::steady_clock::now();
#endif
            std::get<COMPONENT>(*it)->bTaggedForRemovement = true;
            std::get<COMPONENT>(*it)->onRemoveComponent();
#ifdef NOWA_DELETE_TIMING
            deleteTimingText += " " + std::get<COMPONENT>(*it)->getClassName() + "=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - componentStart).count()));
#endif
        }

#ifdef NOWA_DELETE_TIMING
        const auto clearStart = std::chrono::steady_clock::now();
#endif
        this->gameObjectComponents.clear();
#ifdef NOWA_DELETE_TIMING
        const auto deleteTimingEnd = std::chrono::steady_clock::now();
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
            "[DELETE-TIMING] destroy '" + this->getName() + "' total=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(deleteTimingEnd - deleteTimingStart).count())) +
                "ms onRemoveComponent:" + deleteTimingText + " destructors(clear)=" + Ogre::StringConverter::toString(static_cast<Ogre::Real>(std::chrono::duration<double, std::milli>(deleteTimingEnd - clearStart).count())));
#endif
    }

    void GameObject::pause(void)
    {
        for (const auto& component : this->gameObjectComponents)
        {
            std::get<COMPONENT>(component)->pause();
        }
    }

    void GameObject::resume(void)
    {
        for (const auto& component : this->gameObjectComponents)
        {
            std::get<COMPONENT>(component)->resume();
        }
    }

    void GameObject::update(Ogre::Real dt, bool notSimulating)
    {
        for (auto it = this->gameObjectComponents.cbegin(); it != this->gameObjectComponents.cend(); ++it)
        {
            if (true == std::get<COMPONENT>(*it)->bConnectedSuccess)
            {
#ifdef NOWA_COMPONENT_UPDATE_DIAG
                if (nullptr != g_componentUpdateDiag)
                {
                    GameObjectComponent* diagComponent = std::get<COMPONENT>(*it).get();
                    const auto diagStart = std::chrono::steady_clock::now();
                    diagComponent->update(dt, notSimulating);
                    auto& entry = (*g_componentUpdateDiag)[typeid(*diagComponent).name()];
                    entry.first += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - diagStart).count();
                    entry.second++;
                    continue;
                }
#endif
                std::get<COMPONENT>(*it)->update(dt, notSimulating);
            }
        }

        if (false == this->delayedAddCommponentList.empty())
        {
            for (auto it = this->delayedAddCommponentList.cbegin(); it != this->delayedAddCommponentList.cend();)
            {
                GameObjectCompPtr gameObjectCompPtr = (*it).first;
                bool bConnect = (*it).second;

                if (nullptr != gameObjectCompPtr)
                {
                    this->addComponent(gameObjectCompPtr);
                    if (true == bConnect)
                    {
                        gameObjectCompPtr->bConnectedSuccess = gameObjectCompPtr->connect();
                    }
                    it = this->delayedAddCommponentList.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }

        if (this->timeSinceLastUpdate <= 0.0f)
        {
            this->position->setValue(this->sceneNode->getPosition());
            this->scale->setValue(this->sceneNode->getScale());
            if (this->sceneNode->getScale() != this->oldScale)
            {
                this->refreshSize(this->scale->getVector3());
            }

            this->oldScale = this->sceneNode->getScale();
            // Set in the form degreeX, degreeY, degreeZ
            this->orientation->setValue(MathHelper::getInstance()->quatToDegreesRounded(this->sceneNode->getOrientation()));

            this->timeSinceLastUpdate = 2.0f;
        }
        else
        {
            this->timeSinceLastUpdate -= dt;
        }
    }

    void GameObject::actualizeValue(Variant* attribute)
    {
        if (GameObject::AttrName() == attribute->getName())
        {
            this->setName(attribute->getString());
        }
        else if (GameObject::AttrCategory() == attribute->getName())
        {
            if (attribute->getListSelectedValue() != this->category->getListSelectedOldValue() && false == this->bIsLoadingFromFile)
            {
                // Call with the default value and the new one from selected list item
                this->category->setListSelectedValue(attribute->getListSelectedValue());
                this->changeCategory(attribute->getListSelectedOldValue(), attribute->getListSelectedValue());
                this->categoryId->setValue(AppStateManager::getSingletonPtr()->getGameObjectController()->getCategoryId(attribute->getListSelectedValue()));

                this->movableObject->setQueryFlags(this->categoryId->getUInt());
            }
        }
        else if (GameObject::AttrRenderCategory() == attribute->getName())
        {
            if (attribute->getListSelectedValue() != this->renderCategory->getListSelectedOldValue() && false == this->bIsLoadingFromFile)
            {
                // Call with the default value and the new one from selected list item
                this->renderCategory->setListSelectedValue(attribute->getListSelectedValue());
                this->changeRenderCategory(attribute->getListSelectedOldValue(), attribute->getListSelectedValue());
                this->renderCategoryId->setValue(AppStateManager::getSingletonPtr()->getGameObjectController()->getRenderCategoryId(attribute->getListSelectedValue()));

                NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    this->movableObject->setVisibilityFlags(this->renderCategoryId->getUInt());
                };
                GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::actualizeValue setVisibilityFlags");
            }
        }
        else if (GameObject::AttrTagName() == attribute->getName())
        {
            this->setTagName(attribute->getString());
        }
        else if (GameObject::AttrPosition() == attribute->getName())
        {
            this->setAttributePosition(attribute->getVector3());
        }
        else if (GameObject::AttrScale() == attribute->getName())
        {
            this->setAttributeScale(attribute->getVector3());
        }
        else if (GameObject::AttrOrientation() == attribute->getName())
        {
            Ogre::Quaternion orientation = MathHelper::getInstance()->degreesToQuat(attribute->getVector3());
            this->setAttributeOrientation(orientation);
        }
        else if (GameObject::AttrDynamic() == attribute->getName())
        {
            this->setDynamic(attribute->getBool());
        }
        else if (GameObject::AttrControlledByClientID() == attribute->getName())
        {
            this->controlledByClientID->setValue(attribute->getULong());
            // later
        }
        else if (GameObject::AttrCastShadows() == attribute->getName())
        {
            this->setCastShadows(attribute->getBool());
        }
        else if (GameObject::AttrUseReflection() == attribute->getName())
        {
            this->setUseReflection(attribute->getBool());
        }
        else if (GameObject::AttrDefaultDirection() == attribute->getName())
        {
            this->setDefaultDirection(attribute->getVector3());
        }
        else if (GameObject::AttrGlobal() == attribute->getName())
        {
            this->setInternalAttributeGlobal(attribute->getBool());
        }
        else if (GameObject::AttrHideOnConnect() == attribute->getName())
        {
            this->setHideOnConnect(attribute->getBool());
        }
        else if (GameObject::AttrVisible() == attribute->getName())
        {
            this->setVisible(attribute->getBool());
        }
        else if (GameObject::AttrClampY() == attribute->getName())
        {
            this->clampY->setValue(attribute->getBool());
            if (true == attribute->getBool())
            {
                this->performRaycastForYClamping();

                // Since a position is adapted, components maybe will also react (like physics component) to set the physical position
                for (const auto& component : this->gameObjectComponents)
                {
                    std::get<COMPONENT>(component)->actualizeValue(attribute);
                }
            }
        }
        else if (GameObject::AttrReferenceId() == attribute->getName())
        {
            this->referenceId->setValue(attribute->getULong());
        }
        else if (GameObject::AttrRenderQueueIndex() == attribute->getName())
        {
            this->setRenderQueueIndex(attribute->getUInt());
        }
        else if (GameObject::AttrRenderDistance() == attribute->getName())
        {
            this->setRenderDistance(attribute->getUInt());
        }
        else if (GameObject::AttrLodDistance() == attribute->getName())
        {
            this->setLodDistance(attribute->getReal());
        }
        else if (GameObject::AttrShadowDistance() == attribute->getName())
        {
            this->setShadowRenderingDistance(attribute->getUInt());
        }
        else
        {
            // Note: If snapshot of game object is done, data block must not be set when resetting variant values, else each other game objects will share this datablock!
            if (GameObject::AttrCustomDataSkipCreation() != this->getCustomDataString())
            {
                this->setDatablock(attribute);
            }
        }
    }

    void GameObject::setDatablock(NOWA::Variant* attribute)
    {
        if (NOWA::ITEM == this->type)
        {
            GraphicsModule::RenderCommand renderCommand = [this, attribute]()
            {
                Ogre::Item* item = this->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr != item)
                {
                    for (size_t i = 0; i < this->dataBlocks.size(); i++)
                    {
                        if (i >= item->getNumSubItems() || nullptr == this->dataBlocks[i])
                        {
                            continue;
                        }
                        if (GameObject::AttrDataBlock() + Ogre::StringConverter::toString(i) == attribute->getName())
                        {
                            Ogre::Hlms* hlms = nullptr;
                            // Go through all types of registered hlms and check if the data block exists and set the data block
                            for (auto searchHlmsIt = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->searchHlms.begin(); searchHlmsIt != NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->searchHlms.end();
                                ++searchHlmsIt)
                            {
                                hlms = Ogre::Root::getSingletonPtr()->getHlmsManager()->getHlms(*searchHlmsIt);
                                if (nullptr != hlms)
                                {
                                    if (nullptr != hlms->getDatablock(attribute->getString()))
                                    {
                                        item->getSubItem(i)->setDatablock(attribute->getString());
                                        auto sourceDataBlock = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(i)->getDatablock());
                                        if (nullptr != sourceDataBlock)
                                        {
                                            // Deactivate fresnel by default, because it looks ugly
                                            if (sourceDataBlock->getWorkflow() != Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow && sourceDataBlock->getWorkflow() != Ogre::HlmsPbsDatablock::MetallicWorkflow)
                                            {
                                                sourceDataBlock->setFresnel(Ogre::Vector3(0.01f, 0.01f, 0.01f), false);
                                            }
                                        }
                                        this->dataBlocks[i]->setValue(attribute->getString());
                                        break;
                                    }
                                    else
                                    {
                                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] Could not set data block name: '" + attribute->getString() + "', because it does not exist");
                                        attribute->setValue(*item->getSubItem(i)->getDatablock()->getNameStr());
                                    }
                                }
                            }
                        }
                    }
                }
            };

            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::setDatablock item");
        }
    }

    void GameObject::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Object"));
        propertyXML->append_attribute(doc.allocate_attribute("data", "GameObject"));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Id"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->id->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Category"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->category->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RenderCategory"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->renderCategory->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TagName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->tagName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ControlledByClient"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->controlledByClientID->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Static"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, !this->dynamic->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UseReflection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->useReflection->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Visible"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->visible->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "HideOnConnect"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->hideOnConnect->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DefaultDirection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->defaultDirection->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Global"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->global->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ClampY"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->clampY->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReferenceId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->referenceId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RenderQueueIndex"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->renderQueueIndex->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RenderDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->renderDistance->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LodDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lodDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LodLevels"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lodLevels->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowRenderingDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowRenderingDistance->getUInt())));
        propertiesXML->append_node(propertyXML);

        for (size_t i = 0; i < this->dataBlocks.size(); i++)
        {
            if (nullptr != this->dataBlocks[i] && false == this->dataBlocks[i]->getString().empty())
            {
                propertyXML = doc.allocate_node(node_element, "property");
                propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
                propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "DataBlock" + Ogre::StringConverter::toString(i))));
                propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->dataBlocks[i]->getString())));
                propertiesXML->append_node(propertyXML);
            }
        }

        for (const auto& component : this->gameObjectComponents)
        {
            std::get<COMPONENT>(component)->writeXML(propertiesXML, doc);
        }
    }

    void GameObject::showDebugData(void)
    {
        this->bShowDebugData = !this->bShowDebugData;
        for (const auto& component : this->gameObjectComponents)
        {
            std::get<COMPONENT>(component)->showDebugData();
        }
    }

    bool GameObject::getShowDebugData(void) const
    {
        return this->bShowDebugData;
    }

    unsigned long GameObject::getId(void) const
    {
        return this->id->getULong();
    }

    void GameObject::setName(const Ogre::String& name)
    {
        Ogre::String tempName;
        if (true == name.empty())
        {
            tempName = "Default";
        }
        else
        {
            tempName = name;
        }

        if (this->name->getString() == name && false == this->bIsLoadingFromFile)
        {
            return;
        }

        AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(tempName, this->id->getULong());
        this->name->setValue(tempName);

        this->sceneNode->setName(tempName);
        if (nullptr != this->movableObject)
        {
            this->movableObject->setName(tempName);
        }
    }

    const Ogre::String GameObject::getName(void) const
    {
        return this->name->getString();
    }

    const Ogre::String GameObject::getUniqueName(void) const
    {
        return this->name->getString() + "_" + this->id->getString();
    }

    Ogre::SceneManager* GameObject::getSceneManager(void) const
    {
        return this->sceneManager;
    }

    Ogre::SceneNode* GameObject::getSceneNode(void) const
    {
        return this->sceneNode;
    }

    void GameObject::changeCategory(const Ogre::String& oldCategory, const Ogre::String& newCategory)
    {
        this->category->setListSelectedValue(newCategory);
        AppStateManager::getSingletonPtr()->getGameObjectController()->changeCategory(this, oldCategory, newCategory);
    }

    void GameObject::changeCategory(const Ogre::String& newCategory)
    {
        AppStateManager::getSingletonPtr()->getGameObjectController()->changeCategory(this, this->category->getListSelectedValue(), newCategory);
        this->category->setListSelectedValue(newCategory);
    }

    void GameObject::changeRenderCategory(const Ogre::String& oldRenderCategory, const Ogre::String& newRenderCategory)
    {
        this->renderCategory->setListSelectedValue(newRenderCategory);
        AppStateManager::getSingletonPtr()->getGameObjectController()->changeRenderCategory(this, oldRenderCategory, newRenderCategory);
    }

    void GameObject::changeRenderCategory(const Ogre::String& newRenderCategory)
    {
        AppStateManager::getSingletonPtr()->getGameObjectController()->changeRenderCategory(this, this->renderCategory->getListSelectedValue(), newRenderCategory);
        this->renderCategory->setListSelectedValue(newRenderCategory);
    }

    Ogre::String GameObject::getCategory(void) const
    {
        return this->category->getListSelectedValue();
    }

    Ogre::String GameObject::getRenderCategory(void) const
    {
        return this->renderCategory->getListSelectedValue();
    }

    unsigned int GameObject::getCategoryId(void) const
    {
        return this->categoryId->getUInt();
    }

    unsigned int GameObject::getRenderCategoryId(void) const
    {
        return this->renderCategoryId->getUInt();
    }

    void GameObject::setTagName(const Ogre::String& tagName)
    {
        if (true == this->bIsLoadingFromFile)
        {
            // During scene load: always store the value, never fire event.
            // The event system is not ready yet and other GameObjects may not exist.
            this->tagName->setValue(tagName);
            return;
        }

        // Outside load: only act if value actually changed.
        if (this->tagName->getString() != tagName)
        {
            Ogre::String oldTagName = this->tagName->getString();
            this->tagName->setValue(tagName);

            boost::shared_ptr<EventDataTagNameChanged> evt(new EventDataTagNameChanged(this->id->getULong(), oldTagName, tagName));
            AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(evt);
        }
    }

    Ogre::String GameObject::getTagName(void) const
    {
        return this->tagName->getString();
    }

    GameObjectComponents* GameObject::getComponents(void)
    {
        return &this->gameObjectComponents;
    }

    bool GameObject::hasComponent(const Ogre::String& componentClassName)
    {
        bool bHasComponent = false;

        for (auto& component : this->gameObjectComponents)
        {
            Ogre::String thisClassName = std::get<COMPONENT>(component)->getClassName();

            if (thisClassName == componentClassName)
            {
                return true;
            }
        }

        return false;
    }

    void GameObject::addComponent(GameObjectCompPtr gameObjectCompPtr)
    {
        // add besides the derived type id the parent id, so that its later possible to get the component for the parent, instead directly these derived component
        this->gameObjectComponents.emplace_back(gameObjectCompPtr->getClassId(), gameObjectCompPtr->getParentClassId(), gameObjectCompPtr->getParentParentClassId(), gameObjectCompPtr);
        gameObjectCompPtr->index = static_cast<unsigned short>(this->gameObjectComponents.size()) - 1;

        unsigned int i = 0;
        // If there is already such component increment the occurrence
        for (auto& component : this->gameObjectComponents)
        {
            if (std::get<COMPONENT>(component) != gameObjectCompPtr)
            {
                std::get<COMPONENT>(component)->onOtherComponentAdded(gameObjectCompPtr->index);
            }
            // Check for class name and parent class name for occurrence, e.g. JointPassiveSliderComponent -> JointComponent, JointKinematicComponent -> JointComponent
            Ogre::String thisClassName = std::get<COMPONENT>(component)->getClassName();
            Ogre::String newClassName = gameObjectCompPtr->getClassName();
            Ogre::String thisParentClassName = std::get<COMPONENT>(component)->getParentClassName();
            Ogre::String newClassParentName = gameObjectCompPtr->getParentClassName();
            if (thisClassName == newClassName || thisParentClassName == thisClassName)
            {
                std::get<COMPONENT>(component)->occurrenceIndex = i;
                i++;
            }
        }
    }

    void GameObject::addDelayedComponent(GameObjectCompPtr gameObjectCompPtr, bool bConnect)
    {
        this->delayedAddCommponentList.emplace_back(gameObjectCompPtr, bConnect);
    }

    bool GameObject::insertComponent(GameObjectCompPtr gameObjectCompPtr, unsigned int index)
    {
        if (index < 0)
        {
            return false;
        }

        // Set the index for the component
        gameObjectCompPtr->index = index;

        if (index >= this->gameObjectComponents.size())
        {
            this->gameObjectComponents.emplace_back(gameObjectCompPtr->getClassId(), gameObjectCompPtr->getParentClassId(), gameObjectCompPtr->getParentParentClassId(), gameObjectCompPtr);
            gameObjectCompPtr->index = static_cast<unsigned short>(this->gameObjectComponents.size()) - 1;
        }
        else
        {
            // inserts besides the derived type id the parent id, so that its later possible to get the component for the parent, instead directly these derived component
            this->gameObjectComponents.insert(this->gameObjectComponents.begin() + index, std::make_tuple(gameObjectCompPtr->getClassId(), gameObjectCompPtr->getParentClassId(), gameObjectCompPtr->getParentParentClassId(), gameObjectCompPtr));
            gameObjectCompPtr->index = index;
        }

        unsigned int i = 0;
        // If there is already such component increment the occurrence index
        for (auto it = this->gameObjectComponents.begin(); it != this->gameObjectComponents.end(); ++it)
        {
            if (std::get<COMPONENT>(*it) != gameObjectCompPtr)
            {
                std::get<COMPONENT>(*it)->onOtherComponentAdded(gameObjectCompPtr->index);
            }

            // Check for class name and parent class name for occurrence, e.g. JointPassiveSliderComponent -> JointComponent, JointKinematicComponent -> JointComponent
            if (std::get<COMPONENT>(*it)->getClassName() == gameObjectCompPtr->getClassName() /* || std::get<COMPONENT>(*it)->getParentClassName() == gameObjectCompPtr->getParentClassName()*/)
            {
                std::get<COMPONENT>(*it)->occurrenceIndex = i;
                i++;
            }
        }
        return true;
    }

    bool GameObject::moveComponentUp(unsigned int index)
    {
        if (index >= this->gameObjectComponents.size())
        {
            return false;
        }
        else if (index < 1)
        {
            return false;
        }

        // Make a copy of the element
        auto currentComponentData = this->gameObjectComponents[index];
        // Remove the element
        this->gameObjectComponents.erase(this->gameObjectComponents.begin() + index);
        // Insert at an different place
        this->gameObjectComponents.insert(this->gameObjectComponents.begin() + index - 1, std::make_tuple(std::get<COMPONENT>(currentComponentData)->getClassId(), std::get<COMPONENT>(currentComponentData)->getParentClassId(),
                                                                                              std::get<COMPONENT>(currentComponentData)->getParentParentClassId(), std::get<COMPONENT>(currentComponentData)));

        // Decrement also the index
        std::get<COMPONENT>(currentComponentData)->index--;

        unsigned int i = 0;
        // If there is already such component increment the occurrence
        for (auto it = this->gameObjectComponents.begin(); it != this->gameObjectComponents.end(); ++it)
        {
            // Check for class name and parent class name for occurrence, e.g. JointPassiveSliderComponent -> JointComponent, JointKinematicComponent -> JointComponent
            if (std::get<COMPONENT>(*it)->getClassName() == std::get<COMPONENT>(currentComponentData)->getClassName()
                /*|| std::get<COMPONENT>(*it)->getParentClassName() == std::get<COMPONENT>(*currentIt)->getParentClassName()*/)
            {
                std::get<COMPONENT>(*it)->occurrenceIndex = i;
                i++;
            }
        }

        this->actualizeComponentsIndices();

        return true;
    }

    bool GameObject::moveComponentDown(unsigned int index)
    {
        if (index >= this->gameObjectComponents.size() - 1)
        {
            return false;
        }
        else if (index < 0)
        {
            return false;
        }

        // Make a copy of the element
        auto currentComponentData = this->gameObjectComponents[index];
        // Remove the element
        this->gameObjectComponents.erase(this->gameObjectComponents.begin() + index);
        // Insert at an different place
        this->gameObjectComponents.insert(this->gameObjectComponents.begin() + index + 1, std::make_tuple(std::get<COMPONENT>(currentComponentData)->getClassId(), std::get<COMPONENT>(currentComponentData)->getParentClassId(),
                                                                                              std::get<COMPONENT>(currentComponentData)->getParentParentClassId(), std::get<COMPONENT>(currentComponentData)));

        // Increment also the index
        std::get<COMPONENT>(currentComponentData)->index++;

        unsigned int i = 0;
        // If there is already such component increment the occurrence
        for (auto it = this->gameObjectComponents.begin(); it != this->gameObjectComponents.end(); ++it)
        {
            // Check for class name and parent class name for occurrence, e.g. JointPassiveSliderComponent -> JointComponent, JointKinematicComponent -> JointComponent
            if (std::get<COMPONENT>(*it)->getClassName() == std::get<COMPONENT>(currentComponentData)->getClassName() /*||
				std::get<COMPONENT>(*it)->getParentClassName() == std::get<COMPONENT>(*currentIt)->getParentClassName()*/)
            {
                std::get<COMPONENT>(*it)->occurrenceIndex = i;
                i++;
            }
        }

        this->actualizeComponentsIndices();

        return true;
    }

    bool GameObject::moveComponent(unsigned int index)
    {
        if (index >= this->gameObjectComponents.size())
        {
            return false;
        }
        else if (index < 1)
        {
            return false;
        }

        // Make a copy of the element
        auto currentComponentData = this->gameObjectComponents[this->gameObjectComponents.size() - 1];
        // Remove the element
        this->gameObjectComponents.erase(this->gameObjectComponents.begin() + this->gameObjectComponents.size() - 1);
        // Insert at an different place
        this->gameObjectComponents.insert(this->gameObjectComponents.begin() + index, std::make_tuple(std::get<COMPONENT>(currentComponentData)->getClassId(), std::get<COMPONENT>(currentComponentData)->getParentClassId(),
                                                                                          std::get<COMPONENT>(currentComponentData)->getParentParentClassId(), std::get<COMPONENT>(currentComponentData)));

        this->actualizeComponentsIndices();

        return true;
    }

    boost::weak_ptr<GameObjectComponent> GameObject::getComponentByIndex(unsigned int index)
    {
        if (index >= this->gameObjectComponents.size())
        {
            return boost::weak_ptr<GameObjectComponent>();
        }
        else if (index < 0)
        {
            return boost::weak_ptr<GameObjectComponent>();
        }
        return std::get<COMPONENT>(this->gameObjectComponents[index]);
    }

    int GameObject::getIndexFromComponent(GameObjectComponent* gameObjectComponent)
    {
        for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
        {
            if (std::get<COMPONENT>(this->gameObjectComponents[i]).get() == gameObjectComponent)
            {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    int GameObject::getOccurrenceIndexFromComponent(GameObjectComponent* gameObjectComponent)
    {
        for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
        {
            if (std::get<COMPONENT>(this->gameObjectComponents[i]).get() == gameObjectComponent)
            {
                return std::get<COMPONENT>(this->gameObjectComponents[i])->getOccurrenceIndex();
            }
        }
        return -1;
    }

    bool GameObject::deleteComponent(const Ogre::String& componentClassName, unsigned int componentOccurrenceIndex)
    {
        unsigned int componentClassId = NOWA::getIdFromName(componentClassName);

        bool success = this->internalDeleteComponent(componentClassName, componentClassId, componentOccurrenceIndex);

        this->actualizeComponentsIndices();

        return success;
    }

    void GameObject::actualizeComponentsIndices(void)
    {
        std::vector<unsigned int> seen(this->gameObjectComponents.size(), 0);
        for (unsigned int i = 0; i < static_cast<unsigned int>(this->gameObjectComponents.size()); i++)
        {
            if (seen[i] == 0)
            {
                unsigned int count = 0;
                for (unsigned int j = i; j < static_cast<unsigned int>(this->gameObjectComponents.size()); j++)
                {
                    Ogre::String thisClassName = std::get<COMPONENT>(this->gameObjectComponents[i])->getClassName();
                    Ogre::String newClassName = std::get<COMPONENT>(this->gameObjectComponents[j])->getClassName();
                    Ogre::String thisParentClassName = std::get<COMPONENT>(this->gameObjectComponents[i])->getParentClassName();
                    if (thisClassName == newClassName || thisParentClassName == thisClassName)
                    {
                        std::get<COMPONENT>(this->gameObjectComponents[j])->occurrenceIndex = count++;
                        seen[j] = 1;
                    }
                }
            }

            std::get<COMPONENT>(this->gameObjectComponents[i])->onReordered(i);
        }
    }

    bool GameObject::deleteComponent(GameObjectComponent* gameObjectComponent)
    {
        for (size_t i = 0; i < this->gameObjectComponents.size(); i++)
        {
            if (std::get<COMPONENT>(this->gameObjectComponents[i]).get() == gameObjectComponent)
            {
                return this->deleteComponentByIndex(gameObjectComponent->index);
            }
        }
        return false;
    }

    bool GameObject::deleteComponentByIndex(unsigned int index)
    {
        if (index >= this->gameObjectComponents.size())
        {
            return false;
        }
        else if (index < 0)
        {
            return false;
        }

        auto component = NOWA::makeStrongPtr(this->getComponentByIndex(index));
        if (nullptr != component)
        {
            // If a lua script component has been removed, reset the lua script pointer
            auto luaScriptComponent = boost::dynamic_pointer_cast<LuaScriptComponent>(component);
            if (nullptr != luaScriptComponent)
            {
                this->luaScript = nullptr;
            }

            size_t originSize = this->gameObjectComponents.size();
            for (auto it = this->gameObjectComponents.begin(); it != this->gameObjectComponents.end(); ++it)
            {
                // Call for all other components the event
                // if (std::get<COMPONENT>(*it)->getClassName() != component->getClassName() || std::get<COMPONENT>(*it)->occurrenceIndex != component->occurrenceIndex)
                if (std::get<COMPONENT>(*it)->getClassName() != component->getClassName())
                {
                    std::get<COMPONENT>(*it)->onOtherComponentRemoved(index);
                    // If component has been removed in onOtherComponentRemoved function, break here, else crash occurs
                    if (this->gameObjectComponents.size() < originSize)
                    {
                        break;
                    }
                }
            }

            // Call to give a chance to react before the component is removed
            component->bTaggedForRemovement = true;
            component->onRemoveComponent();
            this->gameObjectComponents.erase(this->gameObjectComponents.begin() + index);

            this->actualizeComponentsIndices();
        }
        return false;
    }

    bool GameObject::internalDeleteComponent(const Ogre::String& componentClassName, unsigned int componentClassId, unsigned int componentOccurrenceIndex)
    {
        // If a lua script component has been removed, reset the lua script pointer
        if ("LuaScriptComponent" == componentClassName)
        {
            this->luaScript = nullptr;
        }

        bool found = false;
        unsigned int i = 0;
        for (auto it = this->gameObjectComponents.cbegin(); it != this->gameObjectComponents.cend();)
        {
            if (std::get<CLASS_ID>(*it) == componentClassId || std::get<PARENT_CLASS_ID>(*it) == componentClassId || std::get<PARENT_PARENT_CLASS_ID>(*it) == componentClassId)
            {
                if (std::get<COMPONENT>(*it)->getOccurrenceIndex() == componentOccurrenceIndex)
                {
                    // Send event, that component has been deleted
                    boost::shared_ptr<EventDataDeleteComponent> eventDataDeleteComponent(new EventDataDeleteComponent(this->id->getULong(), componentClassName, i));
                    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataDeleteComponent);
                    // Call to give a chance to react before the component is removed
                    std::get<COMPONENT>(*it)->bTaggedForRemovement = true;
                    std::get<COMPONENT>(*it)->onRemoveComponent();
                    // Frees the category, internally a check will be made if there is still a game object with the category, if not it will be un-occupied, for a next new category
                    // Do not free category when comopnent is delete, this is none sense, because the game object may still exist, even without components!
                    // AppStateManager::getSingletonPtr()->getGameObjectController()->freeCategoryFromGameObject(it->second.second->getOwner()->getCategory());
                    it = this->gameObjectComponents.erase(it);
                    found = true;
                }
                else
                {
                    ++it;
                    i++;
                }
            }
            else
            {
                ++it;
                i++;
            }

            if (true == found)
            {
                break;
            }
        }

        if (true == found)
        {
            // Build new indices for all remaining components
            i = 0;
            for (auto it = this->gameObjectComponents.cbegin(); it != this->gameObjectComponents.cend(); ++it)
            {
                std::get<COMPONENT>(*it)->index = i++;
            }
        }

        // Refresh cached pointers after any component removal
        this->cachedLuaScriptComponent = NOWA::makeStrongPtr(this->getComponent<LuaScriptComponent>()).get();
        this->cachedAiLuaComponent = NOWA::makeStrongPtr(this->getComponent<AiLuaComponent>()).get();
        this->cachedAiLuaGoalComponent = NOWA::makeStrongPtr(this->getComponent<AiLuaGoalComponent>()).get();

        return found;
    }

    unsigned short GameObject::getComponentCount(const Ogre::String& componentName, bool allowDerivatives)
    {
        unsigned short count = 0;
        if (true == componentName.empty())
        {
            return count;
        }

        for (const auto& component : this->gameObjectComponents)
        {
            if (false == allowDerivatives)
            {
                // Note: Name is a custom component name, which can be set by the designer, class name is the real component name
                if (std::get<COMPONENT>(component)->getName() == componentName || std::get<COMPONENT>(component)->getClassName() == componentName)
                {
                    GameObjectCompPtr baseCompPtr(std::get<COMPONENT>(component));

                    if (nullptr != baseCompPtr)
                    {
                        count++;
                    }
                }
            }
            else
            {
                // Note: Name is a custom component name, which can be set by the designer, class name is the real component name
                if (std::get<COMPONENT>(component)->getName() == componentName || std::get<COMPONENT>(component)->getClassName() == componentName || std::get<COMPONENT>(component)->getParentClassName() == componentName ||
                    std::get<COMPONENT>(component)->getParentParentClassName() == componentName)
                {
                    GameObjectCompPtr baseCompPtr(std::get<COMPONENT>(component));
                    if (nullptr != baseCompPtr)
                    {
                        count++;
                    }
                }
            }
        }
        // Component not found, return empty component
        return count;
    }

    void GameObject::setAttributePosition(const Ogre::Vector3& position)
    {
        /*if (this->sceneNode->getPosition() == position && false == this->bIsLoadingFromFile)
        {
            return;
        }*/
        Ogre::String name = this->name->getString();

        this->position->setValue(position);

        auto physicsComponent = NOWA::makeStrongPtr(this->getComponent<NOWA::PhysicsComponent>());
        if (nullptr == physicsComponent || nullptr == physicsComponent->getBody())
        {
            NOWA::GraphicsModule::getInstance()->setNodePosition(this->sceneNode, position, true);
        }
    }

    void GameObject::setAttributeScale(const Ogre::Vector3& scale)
    {
        /*if (this->sceneNode->getScale() == scale && false == this->bIsLoadingFromFile)
        {
            return;
        }*/
        this->scale->setValue(scale);
        NOWA::GraphicsModule::getInstance()->setNodeScale(this->sceneNode, scale, false);
        this->oldScale = scale;
    }

    void GameObject::setAttributeOrientation(const Ogre::Quaternion& orientation)
    {
        /*if (this->sceneNode->getOrientation() == orientation && false == this->bIsLoadingFromFile)
        {
            return;
        }*/
        // Set in the form degree, x-axis, y-axis, z-axis
        this->orientation->setValue(MathHelper::getInstance()->quatToDegreesRounded(orientation));
        auto physicsComponent = NOWA::makeStrongPtr(this->getComponent<NOWA::PhysicsComponent>());
        if (nullptr == physicsComponent || nullptr == physicsComponent->getBody())
        {
            NOWA::GraphicsModule::getInstance()->setNodeOrientation(this->sceneNode, orientation, true);
        }
    }

    void GameObject::setDefaultDirection(const Ogre::Vector3& defaultDirection)
    {
        if (this->defaultDirection->getVector3() == defaultDirection && false == this->bIsLoadingFromFile)
        {
            return;
        }

        this->defaultDirection->setValue(defaultDirection);
        boost::shared_ptr<NOWA::EventDataDefaultDirectionChanged> eventDataDefaultDirectionChanged(new NOWA::EventDataDefaultDirectionChanged(this->id->getULong(), defaultDirection));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataDefaultDirectionChanged);
    }

    Ogre::Vector3 GameObject::getDefaultDirection(void) const
    {
        return this->defaultDirection->getVector3();
    }

    Ogre::Vector3 GameObject::getPosition(void) const
    {
        return this->sceneNode->getPosition();
    }

    Ogre::Quaternion GameObject::getOrientation(void) const
    {
        return this->sceneNode->getOrientation();
    }

    Ogre::Vector3 GameObject::getScale(void) const
    {
        return this->sceneNode->getScale();
    }

    void GameObject::setControlledByClientID(unsigned int controlledByClientID)
    {
        this->controlledByClientID->setValue(controlledByClientID);
    }

    unsigned int GameObject::getControlledByClientID(void) const
    {
        return this->controlledByClientID->getUInt();
    }

    void GameObject::setDynamic(bool dynamic)
    {
        if (false == dynamic && true == this->selected)
        {
            return; // stays movable while selected, the deselect restores the static state from the variant
        }

        if (this->dynamic->getBool() == dynamic && false == this->bIsLoadingFromFile)
        {
            return;
        }

        this->dynamic->setValue(dynamic);

        NOWA::GraphicsModule::RenderCommand cmd = [this, dynamic]()
        {
            if (nullptr != this->sceneNode)
            {
                if (false == dynamic && false == this->sceneNode->isStatic())
                {
                    this->sceneNode->setStatic(true);
                    if (nullptr != this->movableObject)
                    {
                        this->movableObject->setStatic(true);
                    }
                }
                else if (true == dynamic && true == this->sceneNode->isStatic())
                {
                    this->sceneNode->setStatic(false);
                    if (nullptr != this->movableObject)
                    {
                        this->movableObject->setStatic(false);
                    }
                }
            }
        };
        this->enqueueRenderCommand(std::move(cmd), "GameObject::setDynamic");
    }

    bool GameObject::isDynamic(void) const
    {
        return this->dynamic->getBool();
    }

    void GameObject::setMovableForSelection(bool movable)
    {
        // The Dynamic variant stays untouched: it is the value the user sees and the scene saves.
        // Only the Ogre static flag is switched, so that a selected static game object can be moved.
        const bool ogreStatic = (false == movable) && (false == this->dynamic->getBool());

        NOWA::GraphicsModule::RenderCommand cmd = [this, ogreStatic]()
        {
            if (nullptr != this->sceneNode && this->sceneNode->isStatic() != ogreStatic)
            {
                this->sceneNode->setStatic(ogreStatic);
                if (nullptr != this->movableObject)
                {
                    this->movableObject->setStatic(ogreStatic);
                }
            }
        };
        this->enqueueRenderCommand(std::move(cmd), "GameObject::setMovableForSelection");
    }

    const Ogre::Vector3 GameObject::getSize(void) const
    {
        return this->size->getVector3();
    }

    const Ogre::Vector3 GameObject::getCenterOffset(void) const
    {
        return this->centerOffset;
    }

    const Ogre::Vector3 GameObject::getBottomOffset(void) const
    {
        Ogre::Vector3 bottomCenterOfMesh = Ogre::Vector3::ZERO;
        if (NOWA::ITEM == this->type)
        {
            bottomCenterOfMesh = MathHelper::getInstance()->getBottomCenterOfMesh(this->sceneNode, this->getMovableObjectUnsafe<Ogre::Item>());
        }

        return bottomCenterOfMesh;
    }

    Ogre::Vector3 GameObject::getMiddle(void) const
    {
        Ogre::Vector3 centerBottom = Ogre::Vector3::ZERO;

        if (NOWA::ITEM == this->type)
        {
            centerBottom = MathHelper::getInstance()->getBottomCenterOfMesh(this->sceneNode, this->getMovableObjectUnsafe<Ogre::Item>());
        }

        return centerBottom + this->size->getVector3() * 0.5f /** Ogre::Vector3(1.0f, 0.0f, 1.0f)*/;
    }

    void GameObject::setVisible(bool visible)
    {
        this->visible->setValue(visible);

        // Attention: Do not capture 'this' in the render command. The command runs later on the render thread, and the game object
        // may already be destroyed by then (e.g. setVisible(false) directly before deleteGameObjectImmediately).
        // The scene node and the movable object are destroyed via the render queue as well, which is processed in order (FIFO),
        // so the raw pointers copied here are still valid when this command runs.
        Ogre::SceneNode* sceneNode = this->sceneNode;

        // Everything that needs the game object or its components is evaluated here on the logic thread
        Ogre::MovableObject* dummyItem = nullptr;
        bool dummyItemVisible = visible;
        if (nullptr != this->movableObject && "DummyItem" == this->movableObject->getName())
        {
            for (const auto& component : this->gameObjectComponents)
            {
                auto compPtr = std::get<COMPONENT>(component);
                if (true == compPtr->bConnected)
                {
                    auto* showDummyItemAttr = compPtr->getAttribute("Show Dummy Item");
                    if (nullptr != showDummyItemAttr)
                    {
                        dummyItem = this->movableObject;
                        dummyItemVisible = visible && showDummyItemAttr->getBool();
                    }
                }
            }
        }

        // A movable object that a TagPointComponent of another game object moved to a bone (e.g. the diving goggles on the player's head) is no longer
        // attached to this scene node, so sceneNode->setVisible does not reach it any more. It is switched directly then.
        Ogre::MovableObject* detachedMovableObject = (dummyItem != this->movableObject) ? this->movableObject : nullptr;

        NOWA::GraphicsModule::RenderCommand cmd = [sceneNode, dummyItem, dummyItemVisible, visible, detachedMovableObject]()
        {
            if (nullptr != sceneNode)
            {
                sceneNode->setVisible(visible, false);
            }

            if (nullptr != detachedMovableObject && nullptr != detachedMovableObject->getParentSceneNode() && sceneNode != detachedMovableObject->getParentSceneNode())
            {
                detachedMovableObject->setVisible(visible);
            }

            if (nullptr != dummyItem)
            {
                dummyItem->setVisible(dummyItemVisible);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(cmd), "GameObject::setVisible");
    }

    void GameObject::applyRuntimeVisibility(bool visible)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, visible]()
        {
            if (nullptr != this->sceneNode)
            {
                // Deliberately NOT routed through setVisible(): that one writes the
                // 'Visible' attribute, which would overwrite the user's configured
                // value and make restoring it on disconnect impossible.
                this->sceneNode->setVisible(visible, false);

                // Attached to the bone of another game object by a TagPointComponent, see setVisible.
                if (nullptr != this->movableObject && nullptr != this->movableObject->getParentSceneNode() && this->sceneNode != this->movableObject->getParentSceneNode())
                {
                    this->movableObject->setVisible(visible);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "GameObject::applyRuntimeVisibility");
    }

    void GameObject::setHideOnConnect(bool hideOnConnect)
    {
        this->hideOnConnect->setValue(hideOnConnect);
    }

    bool GameObject::getHideOnConnect(void) const
    {
        return this->hideOnConnect->getBool();
    }

    void GameObject::setLoadedVisible(bool visible)
    {
        Ogre::String name = this->name->getString();

        NOWA::GraphicsModule::RenderCommand cmd = [this, visible]()
        {
            const auto cameraCompPtr = NOWA::makeStrongPtr(this->getComponent<CameraComponent>());
            if (nullptr != cameraCompPtr)
            {
                this->visible->setValue(visible);

                NOWA::GraphicsModule::RenderCommand cmd = [this, cameraCompPtr, visible]()
                {
                    if (nullptr != this->movableObject)
                    {
                        // Cascade = false: Else ugly behavior: If TagChildNodeComponent is involved and for example a LightSpotComponent, which has a DummyItem. Then because of cascade, also that dummy item will become visible in simulation, even
                        // the useDummyEntity flag is false
                        this->sceneNode->setVisible(visible, false);

                        if (nullptr != this->movableObject && "DummyItem" == this->movableObject->getName())
                        {
                            auto* showDummyItemAttr = cameraCompPtr->getAttribute("Show Dummy Item");
                            if (nullptr != showDummyItemAttr)
                            {
                                // Main/Active camera: Do not show dummy item at any situation!
                                if (cameraCompPtr->getCamera() == AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera() || cameraCompPtr->getOwner()->getId() == GameObjectController::MAIN_CAMERA_ID)
                                {
                                    this->movableObject->setVisible(false);
                                }
                                else
                                {

                                    this->movableObject->setVisible(visible && showDummyItemAttr->getBool());
                                }
                            }
                        }
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "GameObject::setLoadedVisible2");
            }
            else
            {

                this->visible->setValue(visible);

                if (nullptr != this->sceneNode)
                {
                    // Cascade = false: Else ugly behavior: If TagChildNodeComponent is involved and for example a LightSpotComponent, which has a DummyItem. Then because of cascade, also that dummy item will become visible in simulation,
                    // even the useDummyEntity flag is false
                    this->sceneNode->setVisible(visible, false);
                }

                if (nullptr != this->movableObject && "DummyItem" == this->movableObject->getName())
                {
                    for (const auto& component : this->gameObjectComponents)
                    {
                        auto compPtr = std::get<COMPONENT>(component);
                        if (true == std::get<COMPONENT>(component)->bConnected)
                        {
                            auto* showDummyItemAttr = compPtr->getAttribute("Show Dummy Item");
                            if (nullptr != showDummyItemAttr)
                            {
                                NOWA::GraphicsModule::RenderCommand cmd = [this, visible, showDummyItemAttr]()
                                {
                                    this->movableObject->setVisible(visible && showDummyItemAttr->getBool());
                                };
                                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "GameObject::setVisible");
                            }
                        }
                    }
                }
            }
        };
        this->enqueueRenderCommand(std::move(cmd), "GameObject::setLoadedVisible1");
    }

    bool GameObject::isVisible(void) const
    {
        return this->visible->getBool();
    }

    void GameObject::setActivated(bool activated)
    {
        for (const auto& component : this->gameObjectComponents)
        {
            // ATTENTION: if component has been cloned at runtime, it has never been connected so far, so it must be done!
            if (false == std::get<COMPONENT>(component)->bConnected)
            {
                std::get<COMPONENT>(component)->bConnected = true;
                std::get<COMPONENT>(component)->setActivated(activated);
                if (true == activated)
                {
                    std::get<COMPONENT>(component)->connect();
                }
            }
        }
    }

    void GameObject::setActivatedSpecific(bool activated, const std::vector<unsigned int>& ids)
    {
        if (true == ids.empty())
        {
            return;
        }

        for (const auto& component : this->gameObjectComponents)
        {
            const unsigned int classId = std::get<CLASS_ID>(component);
            const unsigned int parentClassId = std::get<PARENT_CLASS_ID>(component);
            const unsigned int parentParentClassId = std::get<PARENT_PARENT_CLASS_ID>(component);

            bool matches = false;
            for (unsigned int id : ids)
            {
                if (id == classId || id == parentClassId || id == parentParentClassId)
                {
                    matches = true;
                    break;
                }
            }

            if (false == matches)
            {
                continue;
            }

            // ATTENTION: if component has been cloned at runtime, it has never been connected so far, so it must be done!
            if (false == std::get<COMPONENT>(component)->bConnected)
            {
                std::get<COMPONENT>(component)->bConnected = true;
                std::get<COMPONENT>(component)->setActivated(activated);
                if (true == activated)
                {
                    std::get<COMPONENT>(component)->connect();
                }
            }
        }
    }

    void GameObject::setActivatedSpecific2(bool activated, const std::vector<Ogre::String>& componentNames)
    {
        if (true == componentNames.empty())
        {
            return;
        }

        for (const auto& component : this->gameObjectComponents)
        {
            const Ogre::String& name = std::get<COMPONENT>(component)->getName();
            const Ogre::String& className = std::get<COMPONENT>(component)->getClassName();

            bool matches = false;
            for (const Ogre::String& componentName : componentNames)
            {
                if (componentName == name || componentName == className)
                {
                    matches = true;
                    break;
                }
            }

            if (false == matches)
            {
                continue;
            }

            // ATTENTION: if component has been cloned at runtime, it has never been connected so far, so it must be done!
            if (false == std::get<COMPONENT>(component)->bConnected)
            {
                std::get<COMPONENT>(component)->bConnected = true;
                std::get<COMPONENT>(component)->setActivated(activated);
                if (true == activated)
                {
                    std::get<COMPONENT>(component)->connect();
                }
            }
        }
    }

    void GameObject::setUseReflection(bool useReflection)
    {
        if (useReflection == this->useReflection->getBool() && false == this->bIsLoadingFromFile)
        {
            return;
        }

        this->useReflection->setValue(useReflection);

        if (NOWA::ITEM == this->type || NOWA::PLANE == this->type)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                Ogre::Item* item = this->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr != item)
                {
                    for (size_t i = 0; i < item->getNumSubItems(); i++)
                    {
                        Ogre::HlmsPbsDatablock* pbsDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(item->getSubItem(i)->getDatablock());
                        if (nullptr != pbsDatablock)
                        {
                            if (true == this->useReflection->getBool())
                            {
                                WorkspaceBaseComponent* workspaceBaseComponent = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();
                                if (nullptr != workspaceBaseComponent)
                                {
                                    Ogre::TextureGpu* cubemapTex = workspaceBaseComponent->getDynamicCubemapTexture();
                                    if (nullptr != cubemapTex)
                                    {
                                        pbsDatablock->setTexture(Ogre::PBSM_REFLECTION, cubemapTex);
                                        pbsDatablock->setWorkflow(Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow);
                                        pbsDatablock->setFresnel(Ogre::Vector3(1.0f, 1.0f, 1.0f), true);
                                        this->setDataBlockPbsReflectionTextureName("cubemap");
                                    }
                                    else
                                    {
                                        pbsDatablock->setWorkflow(Ogre::HlmsPbsDatablock::SpecularAsFresnelWorkflow);
                                        pbsDatablock->setFresnel(Ogre::Vector3(1.0f, 1.0f, 1.0f), true);
                                    }
                                }
                            }
                            else
                            {
                                auto reflectionTexture = pbsDatablock->getTexture(Ogre::PbsTextureTypes::PBSM_REFLECTION);
                                if (nullptr != reflectionTexture)
                                {
                                    pbsDatablock->setTexture(Ogre::PBSM_REFLECTION, static_cast<Ogre::TextureGpu*>(nullptr));
                                    this->setDataBlockPbsReflectionTextureName("");
                                }
                            }
                        }
                    }
                }
            };
            this->enqueueRenderCommand(std::move(cmd), "GameObject::setUseReflection1");
        }
        else if (NOWA::OCEAN == this->type)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                // Ocean uses HlmsOcean, not PBS datablocks
                if (true == this->useReflection->getBool())
                {
                    WorkspaceBaseComponent* workspaceBaseComponent = AppStateManager::getSingletonPtr()->getWorkspaceModule()->getPrimaryWorkspaceComponent();

                    if (nullptr != workspaceBaseComponent)
                    {
                        Ogre::TextureGpu* cubemapTex = workspaceBaseComponent->getDynamicCubemapTexture();
                        if (nullptr != cubemapTex)
                        {
                            // Get OceanComponent (you already know it exists if type is Ocean)
                            auto oceanCompPtr = NOWA::makeStrongPtr(this->getComponent<OceanComponent>());

                            if (nullptr != oceanCompPtr)
                            {
                                Ogre::HlmsOceanDatablock* oceanDatablock = oceanCompPtr->getDatablock();

                                if (nullptr != oceanDatablock)
                                {
                                    auto* hlmsOcean = static_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1));

                                    if (nullptr != hlmsOcean)
                                    {
                                        hlmsOcean->setDatablockEnvReflection(oceanDatablock, cubemapTex);
                                    }
                                }
                            }
                        }
                    }
                    else
                    {
                        auto* hlmsOcean = static_cast<Ogre::HlmsOcean*>(Ogre::Root::getSingleton().getHlmsManager()->getHlms(Ogre::HLMS_USER1));
                        if (hlmsOcean)
                        {
                            hlmsOcean->setDatablockEnvReflection(nullptr, "");
                            this->setDataBlockPbsReflectionTextureName("");
                        }
                    }
                }
            };
            this->enqueueRenderCommand(std::move(renderCommand), "GameObject::setUseReflection3");
        }
    }

    bool GameObject::getUseReflection(void) const
    {
        return this->useReflection->getBool();
    }

    void GameObject::setCastShadows(bool castShadows) const
    {
        if (this->castShadows->getBool() == castShadows && false == this->bIsLoadingFromFile)
        {
            return;
        }

        // Attention: the value is ALWAYS stored in the variant, even without a movable object. Procedural components
        // (blocks, platforms, thorns, mountains ...) build their item later in postInit and read this value back via
        // getCastShadows() and GameObject::init(). Without a movable object there is simply nothing to apply it to yet.
        this->castShadows->setValue(castShadows);

        if (nullptr != this->movableObject)
        {
            this->movableObject->setCastShadows(castShadows);
        }
    }

    bool GameObject::getCastShadows(void) const
    {
        return this->castShadows->getBool();
    }

    void GameObject::setGlobal(bool global)
    {
        this->global->setValue(global);
    }

    void GameObject::setInternalAttributeGlobal(bool isGlobal)
    {
        if (this->global->getBool() == isGlobal && false == this->bIsLoadingFromFile)
        {
            return;
        }

        this->global->setValue(isGlobal);

        if (true == isGlobal && nullptr != this->luaScript)
        {
            this->luaScript->setIsGlobal(isGlobal);
        }

        boost::shared_ptr<EventDataGameObjectMadeGlobal> eventDataGameObjectMadeGlobal(new EventDataGameObjectMadeGlobal(this->id->getULong(), isGlobal));
        AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGameObjectMadeGlobal);
    }

    void GameObject::setLodLevels(unsigned int lodLevels)
    {
        // No lod usage, then now lod levels
        if (this->lodDistance->getUInt() <= 0.0f)
        {
            this->lodLevels->setReadOnly(false);
            this->lodLevels->setValue(0);
            this->lodLevels->setReadOnly(true);

            return;
        }

        this->lodLevels->setReadOnly(false);
        this->lodLevels->setValue(lodLevels);
        this->lodLevels->setReadOnly(true);
    }

    unsigned int GameObject::getLodLevels(void) const
    {
        return this->lodLevels->getUInt();
    }

    bool GameObject::getGlobal(void) const
    {
        return this->global->getBool();
    }

    void GameObject::setClampY(bool clampY)
    {
        this->clampY->setValue(clampY);
    }

    bool GameObject::getClampY(void) const
    {
        return this->clampY->getBool();
    }

    void GameObject::setReferenceId(unsigned long referenceId)
    {
        this->referenceId->setValue(referenceId);
    }

    unsigned long GameObject::getReferenceId(void) const
    {
        return this->referenceId->getULong();
    }

    void GameObject::setRenderQueueIndex(unsigned int renderQueueIndex)
    {
        if (this->renderQueueIndex->getInt() == renderQueueIndex && false == this->bIsLoadingFromFile)
        {
            return;
        }

        if (renderQueueIndex > 254)
        {
            renderQueueIndex = 254;
        }

        Ogre::Item* item = this->getMovableObject<Ogre::Item>();
        if (nullptr != item)
        {
            // Items should be in V2 ranges: [0-99] or [200-224]
            if (renderQueueIndex >= 100 && renderQueueIndex < 200)
            {
                // User tried to put V2 item in V1 range, clamp to end of V2 opaque
                renderQueueIndex = 99;
            }
            else if (renderQueueIndex >= 225)
            {
                // User tried to put V2 item in V1 transparent range, clamp to end of V2 transparent
                renderQueueIndex = 224;
            }
            else if (renderQueueIndex <= 1)
            {
                // Pre-sky range, use default V2
                renderQueueIndex = NOWA::RENDER_QUEUE_V2_MESH;
            }
        }

        this->renderQueueIndex->setValue(renderQueueIndex);
        if (nullptr != this->movableObject)
        {
            const Ogre::uint8 queueIndex = static_cast<Ogre::uint8>(renderQueueIndex);
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, queueIndex]()
            {
                this->movableObject->setRenderQueueGroup(queueIndex);
            };
            this->enqueueRenderCommand(std::move(renderCommand), "GameObject::setRenderQueueIndex");
        }
    }

    unsigned int GameObject::getRenderQueueIndex(void) const
    {
        return this->renderQueueIndex->getUInt();
    }

    void GameObject::setPerformanceRenderDistance(unsigned int renderDistance)
    {
        if (nullptr != this->movableObject && renderDistance > 0)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, renderDistance]()
            {
                this->movableObject->setRenderingDistance(static_cast<Ogre::Real>(renderDistance));
            };
            this->enqueueRenderCommand(std::move(renderCommand), "GameObject::setRenderDistance");
        }
    }

    void GameObject::setPerformanceShadowRenderingDistance(unsigned int shadowRenderingDistance)
    {
        if (nullptr != this->movableObject && shadowRenderingDistance > 0)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, shadowRenderingDistance]()
            {
                this->movableObject->setShadowRenderingDistance(static_cast<Ogre::Real>(shadowRenderingDistance));
            };
            this->enqueueRenderCommand(std::move(renderCommand), "GameObject::setShadowRenderingDistance");
        }
    }

    std::vector<std::pair<Ogre::String, bool>> GameObject::captureComponentActivationStates(void) const
    {
        std::vector<std::pair<Ogre::String, bool>> result;
        result.reserve(this->gameObjectComponents.size());

        for (const auto& component : this->gameObjectComponents)
        {
            auto compPtr = std::get<COMPONENT>(component);
            if (nullptr != compPtr)
            {
                result.push_back(std::make_pair(compPtr->getClassName(), compPtr->isActivated()));
            }
        }

        return result;
    }

    void GameObject::restoreComponentActivationStates(const std::vector<std::pair<Ogre::String, bool>>& states)
    {
        // Group recorded states by class name, preserving the order they were
        // recorded in, so repeats of the same class get matched to each other in
        // that same relative order rather than arbitrarily.
        std::unordered_map<Ogre::String, std::deque<bool>> recordedByClass;
        for (const auto& state : states)
        {
            recordedByClass[state.first].push_back(state.second);
        }

        for (const auto& component : this->gameObjectComponents)
        {
            auto compPtr = std::get<COMPONENT>(component);
            if (nullptr == compPtr)
            {
                continue;
            }

            auto it = recordedByClass.find(compPtr->getClassName());
            if (it != recordedByClass.end() && false == it->second.empty())
            {
                const bool wasActivated = it->second.front();
                it->second.pop_front();
                compPtr->setActivated(wasActivated);
            }
            // else: no recorded state for this component (added since the
            // snapshot was taken, or more instances of this class exist now
            // than were recorded) - leave its current activation untouched.
        }
    }

    void GameObject::setRenderDistance(unsigned int renderDistance)
    {
        // TODO debug, because else it was never set
        if (this->renderDistance->getUInt() == renderDistance && false == this->bIsLoadingFromFile)
        {
            return;
        }

        // unsigned int negative not possible!
        if (renderDistance < 0)
        {
            renderDistance = 5;
        }
        this->renderDistance->setValue(renderDistance);

        if (0 != renderDistance)
        {
            const unsigned int currentLod = static_cast<unsigned int>(this->lodDistance->getReal());

            if (0u == currentLod)
            {
                // LOD never configured yet -- initialize it to the render distance.
                // For file-based meshes this auto-generates LOD levels.
                // For procedural meshes (PlanetTerra) this fails silently -- fine,
                // render distance culling still works via setRenderingDistance below.
                this->setLodDistance(static_cast<Ogre::Real>(renderDistance));
            }
            else if (currentLod > this->renderDistance->getUInt())
            {
                // Clamp: LOD distance must not exceed render distance.
                this->setLodDistance(static_cast<Ogre::Real>(this->renderDistance->getUInt()));
            }

            if (this->shadowRenderingDistance->getUInt() > this->renderDistance->getUInt())
            {
                this->setShadowRenderingDistance(this->renderDistance->getUInt());
            }
        }

        if (nullptr != this->movableObject && renderDistance > 0)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, renderDistance]()
            {
                this->movableObject->setRenderingDistance(static_cast<Ogre::Real>(renderDistance));
            };
            this->enqueueRenderCommand(std::move(renderCommand), "GameObject::setRenderDistance");
        }
    }

    unsigned int GameObject::getRenderDistance(void) const
    {
        return this->renderDistance->getUInt();
    }

    void GameObject::setLodDistance(Ogre::Real lodDistance)
    {
        if (this->lodDistance->getUInt() == static_cast<unsigned int>(lodDistance) && false == this->bIsLoadingFromFile)
        {
            return;
        }

        this->lodDistance->setValue(lodDistance);

        // No lod usage -- clear lod levels.
        if (lodDistance <= 0.0f)
        {
            this->lodLevels->setReadOnly(false);
            this->lodLevels->setValue(0);
            this->lodLevels->setReadOnly(true);
            return;
        }

        // During scene load, lodDistance and lodLevels are restored directly from
        // the saved values -- no need to regenerate, the mesh already has correct LOD.
        if (true == this->bIsLoadingFromFile)
        {
            return;
        }

        // Commented out, waiting for v2 lod system
        /*if (Ogre::Item* item = this->getMovableObject<Ogre::Item>())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, item, lodDistance]()
            {
                this->applyLodDistanceToItem(item, lodDistance);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::setLodDistance");
        }*/
    }

    void GameObject::applyLodDistanceToItem(Ogre::Item* item, Ogre::Real lodDistance)
    {
        Ogre::String tempMeshFile = item->getMesh()->getName();
        Ogre::MeshPtr v2Mesh = item->getMesh();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] applyLodDistanceToItem: '" + tempMeshFile + "' numLodLevels=" + Ogre::StringConverter::toString(v2Mesh->getNumLodLevels()));

        // Case 1: mesh already has LOD levels (baked v2 or previously generated).
        // Rescale mLodValues directly -- no v1 round-trip needed.
        if (v2Mesh->getNumLodLevels() > 1)
        {
            Ogre::Mesh::LodValueArray* lodValues = const_cast<Ogre::Mesh::LodValueArray*>(v2Mesh->_getLodValueArray());
            const size_t numLevels = lodValues->size();
            const size_t numReductions = numLevels - 1;
            Ogre::LodStrategy* strategy = Ogre::LodStrategyManager::getSingleton().getDefaultStrategy();

            Ogre::String lodLog = "[GameObject] applyLodDistanceToItem: '" + tempMeshFile + "' LOD values before: ";
            for (size_t i = 0; i < numLevels; ++i)
            {
                lodLog += Ogre::StringConverter::toString((*lodValues)[i]) + " ";
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, lodLog);

            for (size_t i = 1; i < numLevels; ++i)
            {
                Ogre::Real dist = lodDistance * (static_cast<float>(i) / static_cast<float>(numReductions));
                Ogre::Real transformed = strategy->transformUserValue(dist);
                (*lodValues)[i] = transformed;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[GameObject] LOD level " + Ogre::StringConverter::toString(i) + " dist=" + Ogre::StringConverter::toString(dist) + " transformed=" + Ogre::StringConverter::toString(transformed));
            }

            lodLog = "[GameObject] applyLodDistanceToItem: '" + tempMeshFile + "' LOD values after: ";
            for (size_t i = 0; i < numLevels; ++i)
            {
                lodLog += Ogre::StringConverter::toString((*lodValues)[i]) + " ";
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, lodLog);

            item->setRenderingDistance(lodDistance);

            Ogre::String vaoLog = "[GameObject] applyLodDistanceToItem: '" + tempMeshFile + "' SubMesh VAO counts: ";
            for (unsigned int si = 0; si < v2Mesh->getNumSubMeshes(); ++si)
            {
                Ogre::SubMesh* sm = v2Mesh->getSubMesh(si);
                vaoLog += "subMesh[" + Ogre::StringConverter::toString(si) + "]=" + Ogre::StringConverter::toString(static_cast<unsigned int>(sm->mVao[Ogre::VpNormal].size())) + " VAOs  ";
            }
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, vaoLog);
            return;
        }

        // Case 2: no LOD levels yet -- generate via v1 round-trip.
        // Only works if the file on disk is v1 format.
        Ogre::v1::MeshPtr v1Mesh = Ogre::v1::MeshManager::getSingletonPtr()->getByName(tempMeshFile, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME);

        if (!v1Mesh)
        {
            try
            {
                v1Mesh = Ogre::v1::MeshManager::getSingletonPtr()->load(tempMeshFile, Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY, Ogre::v1::HardwareBuffer::HBU_STATIC_WRITE_ONLY, true,
                    true);
            }
            catch (const Ogre::Exception& e)
            {
                // v2-native mesh with no LOD -- just apply render distance.
                item->setRenderingDistance(lodDistance);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GameObject] applyLodDistanceToItem: '" + tempMeshFile + "' is v2-native with no LOD levels -- only renderingDistance applied. " + e.getDescription());
                return;
            }
        }

        if (!generateLodForMesh(tempMeshFile, v1Mesh, lodDistance))
        {
            item->setRenderingDistance(lodDistance);
            v1Mesh->unload();
            Ogre::v1::MeshManager::getSingletonPtr()->remove(v1Mesh);
            return;
        }

        // Remove existing v2 mesh so we can re-create it with LOD.
        Ogre::MeshManager::getSingletonPtr()->remove(v2Mesh);
        v2Mesh.reset();

        Ogre::MeshPtr newV2Mesh = Ogre::MeshManager::getSingletonPtr()->createByImportingV1(tempMeshFile, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME, v1Mesh.get(), true, true, true);
        newV2Mesh->load();

        item->setRenderingDistance(lodDistance);

        v1Mesh->unload();
        Ogre::v1::MeshManager::getSingletonPtr()->remove(v1Mesh);

        // Do NOT save to disk -- keep original v1 file intact for future LOD regeneration.
    }

    bool GameObject::generateLodForMesh(const Ogre::String& meshName, Ogre::v1::MeshPtr v1Mesh, Ogre::Real lodDistance)
    {
        Ogre::LodConfig lodConfig;
        Ogre::MeshLodGenerator lodGenerator;
        lodGenerator.getAutoconfig(v1Mesh, lodConfig);

        if (lodConfig.levels.size() == this->lodLevels->getUInt())
        {
            return false; // LOD already set
        }

        this->lodLevels->setReadOnly(false);
        this->lodLevels->setValue(static_cast<unsigned int>(lodConfig.levels.size()));
        this->lodLevels->setReadOnly(true);

        lodConfig.strategy = Ogre::LodStrategyManager::getSingleton().getDefaultStrategy();

        const size_t numLevels = lodConfig.levels.size();

        // Distribute LOD levels evenly from lodDistance/numLevels up to lodDistance.
        // e.g. lodDistance=100, numLevels=4: 25, 50, 75, 100
        for (size_t i = 0; i < numLevels; ++i)
        {
            Ogre::Real dist = lodDistance * (static_cast<float>(i + 1) / static_cast<float>(numLevels));
            lodConfig.levels[i].distance = lodConfig.strategy->transformUserValue(dist);
        }

        lodGenerator.generateLodLevels(lodConfig);
        return true;
    }

    void GameObject::saveV1MeshToFile(const Ogre::String& meshName, Ogre::v1::Mesh* mesh)
    {
        Ogre::String filePathName;
        auto locationList = Ogre::ResourceGroupManager::getSingletonPtr()->getResourceLocationList(mesh->getGroup());

        for (const auto& loc : locationList)
        {
            Ogre::String path = loc->archive->getName() + "//" + meshName;
            if (std::ifstream(path.c_str()).good())
            {
                filePathName = path;
                break;
            }
        }

        if (!filePathName.empty())
        {
            Ogre::v1::MeshSerializer serializer;
            const auto versionData = Core::getSingletonPtr()->getMeshVersion(meshName);
            Ogre::v1::MeshVersion meshVersion = Ogre::v1::MESH_VERSION_LATEST;

            if (versionData.second == "1.100")
            {
                meshVersion = Ogre::v1::MESH_VERSION_1_10;
            }
            else if (versionData.second == "1.7")
            {
                meshVersion = Ogre::v1::MESH_VERSION_1_7;
            }
            else if (versionData.second == "1.8")
            {
                meshVersion = Ogre::v1::MESH_VERSION_1_8;
            }
            else if (versionData.second == "1.4" || versionData.second == "1.41" || versionData.second == "1.3")
            {
                meshVersion = Ogre::v1::MESH_VERSION_1_4;
            }

            serializer.exportMesh(mesh, filePathName, meshVersion);
        }
    }

    void GameObject::saveV2MeshToFile(const Ogre::String& meshName, Ogre::Mesh* mesh)
    {
        Ogre::String filePathName;
        auto locationList = Ogre::ResourceGroupManager::getSingletonPtr()->getResourceLocationList(mesh->getGroup());

        for (const auto& loc : locationList)
        {
            Ogre::String path = loc->archive->getName() + "//" + meshName;
            if (std::ifstream(path.c_str()).good())
            {
                filePathName = path;
                break;
            }
        }

        if (!filePathName.empty())
        {
            Ogre::MeshSerializer serializer(Ogre::Root::getSingletonPtr()->getRenderSystem()->getVaoManager());
            serializer.exportMesh(mesh, filePathName);
        }
    }

    Ogre::Real GameObject::getLodDistance(void) const
    {
        return this->lodDistance->getReal();
    }

    void GameObject::setShadowRenderingDistance(unsigned int shadowRenderingDistance)
    {
        if (shadowRenderingDistance < 0)
        {
            shadowRenderingDistance = 5;
        }

        if (this->shadowRenderingDistance->getUInt() == shadowRenderingDistance && false == this->bIsLoadingFromFile)
        {
            return;
        }

        if (0 != this->renderDistance->getUInt())
        {
            if (shadowRenderingDistance > this->renderDistance->getUInt())
            {
                shadowRenderingDistance = this->renderDistance->getUInt();
            }
        }

        this->shadowRenderingDistance->setValue(shadowRenderingDistance);
        if (nullptr != this->movableObject && shadowRenderingDistance > 0)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, shadowRenderingDistance]()
            {
                this->movableObject->setShadowRenderingDistance(static_cast<Ogre::Real>(shadowRenderingDistance));
            };
            this->enqueueRenderCommand(std::move(renderCommand), "GameObject::setShadowRenderingDistance");
        }
    }

    unsigned int GameObject::getShadowRenderingDistance(void) const
    {
        return this->shadowRenderingDistance->getUInt();
    }

    std::pair<bool, Ogre::Real> GameObject::performRaycastForYClamping(void)
    {
        std::pair<bool, Ogre::Real> result = {false, 0.0f};

        if (nullptr == this->movableObject)
        {
            return result;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &result]()
        {
            bool success = false;
            Ogre::Vector3 resultPoint = Ogre::Vector3::ZERO;

            if (true == this->clampY->getBool())
            {
                // Render must be called, else when the game object is loaded somehow Ogre is not ready, and just shadow camera is found for raycast and no objects!
                Ogre::Root::getSingletonPtr()->renderOneFrame();

                // Generate query for clamp object query for all kinds of categories
                if (nullptr == this->clampObjectQuery)
                {
                    this->clampObjectQuery = this->sceneManager->createRayQuery(Ogre::Ray(), GameObjectController::ALL_CATEGORIES_ID);
                    this->clampObjectQuery->setSortByDistance(true);
                }

                Ogre::MovableObject* hitMovableObject = nullptr;

                // Exclude this movable object
                std::vector<Ogre::MovableObject*> excludeMovableObjects(1);
                excludeMovableObjects[0] = this->getMovableObject();

                // Goes up 10 times size and throws down the ray 5000 meters, excludes itself
                Ogre::Vector3 position(this->sceneNode->getPosition().x, (this->sceneNode->getPosition().y + this->getSize().y * 10.0f), this->sceneNode->getPosition().z);
                if (MathHelper::getInstance()->getRaycastResult(position, Ogre::Vector3::NEGATIVE_UNIT_Y * 5000.0f, this->clampObjectQuery, resultPoint, (size_t&)hitMovableObject, &excludeMovableObjects))
                {
                    // Move the game object to the bottom center of the entity mesh
                    resultPoint.y += this->getBottomOffset().y;

                    bool nonDynamicGameObject = false;
                    if (false == this->isDynamic())
                    {
                        nonDynamicGameObject = true;
                        this->setDynamic(true);
                    }
                    this->sceneNode->setPosition(this->sceneNode->getPosition().x, resultPoint.y, this->sceneNode->getPosition().z);
                    if (true == nonDynamicGameObject)
                    {
                        this->setDynamic(false);
                    }
                    success = true;
                }
            }

            result = std::make_pair(success, resultPoint.y); // Set the result
        };
        GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GameObject::performRaycastForYClamping");

        return result; // This will return immediately, and result will be set after the render thread completes
    }

    void GameObject::showBoundingBox(bool show)
    {
        // Attention: Nothing to hide if the wire AABB was never created. This is the normal case
        // for every object that has not been selected yet - see the note in init().
        if (false == show && nullptr == this->boundingBoxDraw)
        {
            return;
        }

        NOWA::GraphicsModule::getInstance()->enqueueAndWait(
            [this, show]()
            {
                // Created lazily on first use instead of once per game object at load time.
                if (nullptr == this->boundingBoxDraw)
                {
                    this->boundingBoxDraw = this->sceneManager->createWireAabb();
                    this->boundingBoxDraw->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                }

                if (show)
                {
                    this->boundingBoxDraw->track(this->movableObject);
                }
                else
                {
                    this->boundingBoxDraw->track(nullptr);
                }
            },
            "GameObject::showBoundingBox");
    }

    Variant* GameObject::getAttribute(const Ogre::String& attributeName)
    {
        for (unsigned int i = 0; i < static_cast<unsigned int>(this->attributes.size()); i++)
        {
            if (this->attributes[i].first == attributeName)
            {
                return this->attributes[i].second;
            }
        }
        // Not found in game object � search all components.
        for (const auto& component : this->gameObjectComponents)
        {
            Variant* v = std::get<COMPONENT>(component)->getAttribute(attributeName);
            if (nullptr != v)
            {
                return v;
            }
        }
        return nullptr;
    }

    std::vector<std::pair<Ogre::String, Variant*>>& GameObject::getAttributes(void)
    {
        return this->attributes;
    }

    NOWA::eType GameObject::getType(void) const
    {
        return this->type;
    }

    void GameObject::setOriginalMeshNameOnLoadFailure(const Ogre::String& originalMeshName)
    {
        this->originalMeshName = originalMeshName;
    }

    Ogre::String GameObject::getOriginalMeshNameOnLoadFailure(void) const
    {
        return this->originalMeshName;
    }

    void GameObject::setCustomDataString(const Ogre::String& customDataString)
    {
        this->customDataString = customDataString;
    }

    Ogre::String GameObject::getCustomDataString(void) const
    {
        return this->customDataString;
    }

    bool GameObject::isSelected(void) const
    {
        return this->selected;
    }

    void GameObject::setDoNotDestroyMovableObject(bool doNotDestroy)
    {
        this->doNotDestroyMovableObject = doNotDestroy;
    }

    LuaScript* GameObject::getLuaScript(void) const
    {
        return this->luaScript;
    }

    void GameObject::setConnectedGameObject(boost::weak_ptr<GameObject> weakConnectedGameObjectPtr)
    {
        this->connectedGameObjectPtr = NOWA::makeStrongPtr(weakConnectedGameObjectPtr);
    }

    void GameObject::setDataBlockPbsReflectionTextureName(const Ogre::String& textureName)
    {
        // Threadsafe from the outside
        unsigned int i = 0;
        boost::shared_ptr<DatablockPbsComponent> datablockPbsCompPtr = nullptr;
        do
        {
            datablockPbsCompPtr = NOWA::makeStrongPtr(this->getComponentWithOccurrence<DatablockPbsComponent>(i));
            if (nullptr != datablockPbsCompPtr)
            {
                datablockPbsCompPtr->setReflectionTextureName(textureName);
                i++;
            }
        } while (nullptr != datablockPbsCompPtr);
    }

    boost::weak_ptr<GameObject> GameObject::getConnectedGameObjectPtr(void) const
    {
        return this->connectedGameObjectPtr;
    }

    std::vector<Ogre::String> GameObject::getDatablockNames(void)
    {
        std::vector<Ogre::String> datablockNames(this->dataBlocks.size());

        for (size_t i = 0; i < this->dataBlocks.size(); i++)
        {
            if (nullptr != this->dataBlocks[i])
            {
                datablockNames[i] = dataBlocks[i]->getString();
            }
        }

        return datablockNames;
    }

    void GameObject::setConnectPriority(bool bConnectPriority)
    {
        this->bConnectPriority = bConnectPriority;
    }

}; // namespace end