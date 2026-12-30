#include "NOWAPrecompiled.h"
#include "GlobalIlluminationComponent.h"
#include "camera/CameraManager.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "Compositor/OgreCompositorManager2.h"
#include "OgreAbiUtils.h"
#include "OgreHlmsManager.h"
#include "OgreHlmsPbs.h"
#include "OgreItem.h"
#include "OgreMesh2.h"
#include "OgreRoot.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVertexArrayObject.h"
#include "Vao/OgreVertexBufferPacked.h"
#include "Vct/OgreVctCascadedVoxelizer.h"
#include "Vct/OgreVctLighting.h"

#include <cmath>
#include <functional>

namespace
{
    // The highest cascade count (memory: each cascade holds several 3D textures)
    const int MAX_CASCADES = 4;
    // From this cascade on the resolution is halved (same as the Ogre-Next ImageVoxelizer sample: 128, 128, 64, 64)
    const int FIRST_HALF_RESOLUTION_CASCADE = 2;

    Ogre::HlmsPbs* getHlmsPbs(void)
    {
        return dynamic_cast<Ogre::HlmsPbs*>(Ogre::Root::getSingletonPtr()->getHlmsManager()->getHlms(Ogre::HLMS_PBS));
    }

    int clampResolution(int resolution)
    {
        // The voxelizer works in blocks of 8 voxels
        const int clamped = Ogre::Math::Clamp(resolution, 32, 256);
        return (clamped / 8) * 8;
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    GlobalIlluminationComponent::GlobalIlluminationComponent() :
        GameObjectComponent(),
        name("GlobalIlluminationComponent"),
        cascadedVoxelizer(nullptr),
        relightTimer(0.0f),
        deleteListenerAdded(false),
        activated(new Variant(GlobalIlluminationComponent::AttrActivated(), true, this->attributes)),
        strength(new Variant(GlobalIlluminationComponent::AttrStrength(), 1.0f, this->attributes)),
        numBounces(new Variant(GlobalIlluminationComponent::AttrNumBounces(), 2, this->attributes)),
        anisotropic(new Variant(GlobalIlluminationComponent::AttrAnisotropic(), true, this->attributes)),
        cascadeCount(new Variant(GlobalIlluminationComponent::AttrCascadeCount(), 3, this->attributes)),
        areaHalfSize(new Variant(GlobalIlluminationComponent::AttrAreaHalfSize(), 8.0f, this->attributes)),
        resolution(new Variant(GlobalIlluminationComponent::AttrResolution(), 128, this->attributes)),
        stepSize(new Variant(GlobalIlluminationComponent::AttrStepSize(), 3.0f, this->attributes)),
        thinWallCounter(new Variant(GlobalIlluminationComponent::AttrThinWallCounter(), 1.0f, this->attributes)),
        categories(new Variant(GlobalIlluminationComponent::AttrCategories(), Ogre::String("All"), this->attributes)),
        relightInterval(new Variant(GlobalIlluminationComponent::AttrRelightInterval(), 0.0f, this->attributes)),
        showVoxels(new Variant(GlobalIlluminationComponent::AttrShowVoxels(), false, this->attributes))
    {
        this->activated->setDescription("Activates the global illumination. It is only calculated while the simulation runs.");

        this->strength->setDescription("Brightness of the indirect light: 1 = physically based, 2 = twice as bright, 0.5 = half.");
        this->strength->setConstraints(0.0f, 10.0f);

        this->numBounces->setDescription("How often the light bounces from surface to surface (cascade 0, the further cascades get more automatically). 0 = only one bounce, "
                                         "more = brighter, softer rooms but more time.");
        this->numBounces->setConstraints(0.0f, 6.0f);

        this->anisotropic->setDescription("Anisotropic voxel mips: better quality and less light leaking through thin walls, but more memory and time.");

        this->cascadeCount->setDescription("Number of cascades around the camera (1 - 4). Every further cascade covers twice the area of the one before. Changing it rebuilds everything.");
        this->cascadeCount->setConstraints(1.0f, static_cast<Ogre::Real>(MAX_CASCADES));

        this->areaHalfSize->setDescription("Half size in meters of the area of cascade 0 around the camera (fine detail). E.g. 8 for a room or a ship interior, 20 for a street. "
                                           "Changing it rebuilds everything.");
        this->areaHalfSize->setConstraints(1.0f, 500.0f);

        this->resolution->setDescription("Voxel resolution of the first two cascades (32 - 256, multiple of 8), the further cascades use half of it. Cell size = 2 * Area Half Size / Resolution. "
                                         "Higher = finer but much more memory and time. Changing it rebuilds everything.");
        this->resolution->setConstraints(32.0f, 256.0f);

        this->stepSize->setDescription("How many voxels the camera may move before the cascades follow and the moved part is voxelized again. Small = smooth but often busy, "
                                       "big = rare but visible jumps in brightness.");
        this->stepSize->setConstraints(1.0f, 16.0f);

        this->thinWallCounter->setDescription("Higher values let less light leak through thin walls, but make the light more blotchy. 1 = default.");
        this->thinWallCounter->setConstraints(0.5f, 4.0f);

        this->categories->setDescription("Categories of the game objects, whose items are voxelized and bounce light (e.g. All, or Default-Building). Items of other categories still receive "
                                         "the indirect light. Changing it rebuilds everything.");

        this->relightInterval->setDescription("Seconds after which the lighting is calculated again, even if the camera does not move. 0 = only when a cascade moves. "
                                              "Needed for a moving sun (day and night) or lights that are switched on and off.");
        this->relightInterval->setConstraints(0.0f, 60.0f);

        this->showVoxels->setDescription("Debug: shows the lit voxels of cascade 0 instead of the scene.");
    }

    GlobalIlluminationComponent::~GlobalIlluminationComponent(void)
    {
    }

    const Ogre::String& GlobalIlluminationComponent::getName() const
    {
        return this->name;
    }

    void GlobalIlluminationComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<GlobalIlluminationComponent>(GlobalIlluminationComponent::getStaticClassId(), GlobalIlluminationComponent::getStaticClassName());
    }

    void GlobalIlluminationComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool GlobalIlluminationComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrStrength())
        {
            this->strength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrNumBounces())
        {
            this->numBounces->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 2), 0, 6));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrAnisotropic())
        {
            this->anisotropic->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrCascadeCount())
        {
            this->cascadeCount->setValue(Ogre::Math::Clamp(XMLConverter::getAttribInt(propertyElement, "data", 3), 1, MAX_CASCADES));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrAreaHalfSize())
        {
            this->areaHalfSize->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 8.0f), 1.0f, 500.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrResolution())
        {
            this->resolution->setValue(clampResolution(XMLConverter::getAttribInt(propertyElement, "data", 128)));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrStepSize())
        {
            this->stepSize->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 3.0f), 1.0f, 16.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrThinWallCounter())
        {
            this->thinWallCounter->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.5f, 4.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrCategories())
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data", "All"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrRelightInterval())
        {
            this->relightInterval->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), 0.0f, 60.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == GlobalIlluminationComponent::AttrShowVoxels())
        {
            this->showVoxels->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr GlobalIlluminationComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // Only one global illumination per scene
        return nullptr;
    }

    bool GlobalIlluminationComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GlobalIlluminationComponent] Init component for game object: " + this->gameObjectPtr->getName());

        if (nullptr == getHlmsPbs())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GlobalIlluminationComponent] HlmsPbs is not registered, no global illumination for game object: " + this->gameObjectPtr->getName());
        }

        return true;
    }

    bool GlobalIlluminationComponent::connect(void)
    {
        GameObjectComponent::connect();

        if (false == this->deleteListenerAdded)
        {
            AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &GlobalIlluminationComponent::handleDeleteGameObject), EventDataDeleteGameObject::getStaticEventType());
            this->deleteListenerAdded = true;
        }

        if (true == this->activated->getBool())
        {
            this->createGlobalIllumination();
        }

        return true;
    }

    bool GlobalIlluminationComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->destroyGlobalIllumination();

        if (true == this->deleteListenerAdded)
        {
            AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &GlobalIlluminationComponent::handleDeleteGameObject), EventDataDeleteGameObject::getStaticEventType());
            this->deleteListenerAdded = false;
        }

        return true;
    }

    void GlobalIlluminationComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyGlobalIllumination();

        if (true == this->deleteListenerAdded)
        {
            AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &GlobalIlluminationComponent::handleDeleteGameObject), EventDataDeleteGameObject::getStaticEventType());
            this->deleteListenerAdded = false;
        }
    }

    Ogre::String GlobalIlluminationComponent::getUpdateClosureId(void) const
    {
        return this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
    }

    std::vector<Ogre::Item*> GlobalIlluminationComponent::collectItems(void) const
    {
        std::vector<Ogre::Item*> items;

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        const unsigned int categoryId = gameObjectController->generateCategoryId(this->categories->getString());
        const auto gameObjects = gameObjectController->getGameObjectsFromCategoryId(categoryId);

        items.reserve(gameObjects.size());

        for (const auto& gameObjectPtr : gameObjects)
        {
            if (nullptr == gameObjectPtr)
            {
                continue;
            }

            Ogre::Item* item = gameObjectPtr->getMovableObject<Ogre::Item>();
            if (nullptr != item)
            {
                items.emplace_back(item);
            }
        }

        return items;
    }

    void GlobalIlluminationComponent::addItemsInternal(const std::vector<Ogre::Item*>& items)
    {
        for (Ogre::Item* item : items)
        {
            if (nullptr == item || this->voxelizedItems.end() != this->voxelizedItems.find(item))
            {
                continue;
            }

            // Meshes created in code or imported from v1 have no hash. The voxelized mesh cache then warns for every further item with the same mesh.
            // The hash is built from the name and the vertex count, so a procedural mesh that is rebuilt with another shape is voxelized again.
            const Ogre::MeshPtr& mesh = item->getMesh();
            if (false == mesh.isNull())
            {
                const Ogre::uint64* oldHash = mesh->getHashForCaches();
                if (0u == oldHash[0] && 0u == oldHash[1])
                {
                    size_t vertexCount = 0u;
                    const unsigned numSubMeshes = mesh->getNumSubMeshes();
                    for (unsigned i = 0u; i < numSubMeshes; ++i)
                    {
                        const Ogre::SubMesh* subMesh = mesh->getSubMesh(i);
                        if (false == subMesh->mVao[Ogre::VpNormal].empty() && false == subMesh->mVao[Ogre::VpNormal][0]->getVertexBuffers().empty())
                        {
                            vertexCount += subMesh->mVao[Ogre::VpNormal][0]->getVertexBuffers()[0]->getNumElements();
                        }
                    }

                    Ogre::uint64 newHash[2];
                    newHash[0] = static_cast<Ogre::uint64>(std::hash<std::string>()(mesh->getName()));
                    newHash[1] = static_cast<Ogre::uint64>(vertexCount) + 1u;
                    mesh->_setHashForCaches(newHash);
                }
            }

            this->cascadedVoxelizer->addItem(item);
            this->voxelizedItems.insert(item);
        }
    }

    void GlobalIlluminationComponent::createGlobalIllumination(void)
    {
        this->destroyGlobalIllumination();

        Ogre::HlmsPbs* hlmsPbs = getHlmsPbs();
        if (nullptr == hlmsPbs)
        {
            return;
        }

        if (nullptr != hlmsPbs->getVctLighting())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[GlobalIlluminationComponent] HlmsPbs already uses another global illumination, only one GlobalIlluminationComponent "
                                                                                "per scene is possible. Game object: " +
                                                                                    this->gameObjectPtr->getName());
            return;
        }

        const std::vector<Ogre::Item*> items = this->collectItems();
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

        const int numCascades = Ogre::Math::Clamp(this->cascadeCount->getInt(), 1, MAX_CASCADES);
        const Ogre::Real firstHalfSize = this->areaHalfSize->getReal();
        const int firstResolution = clampResolution(this->resolution->getInt());
        const Ogre::Real stepSizeValue = this->stepSize->getReal();
        const Ogre::Real thinWall = this->thinWallCounter->getReal();
        const Ogre::uint32 bounces = static_cast<Ogre::uint32>(Ogre::Math::Clamp(this->numBounces->getInt(), 0, 6));
        const bool aniso = this->anisotropic->getBool();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, items, camera, sceneManager, numCascades, firstHalfSize, firstResolution, stepSizeValue, thinWall, bounces, aniso, hlmsPbs]()
        {
            Ogre::Root* root = Ogre::Root::getSingletonPtr();

            this->cascadedVoxelizer = new Ogre::VctCascadedVoxelizer();
            this->cascadedVoxelizer->reserveNumCascades(static_cast<size_t>(numCascades));

            // Cascades are stable against each other when areaHalfSize / resolution of a cascade is a multiple (2 or 4) of the one before:
            // the area doubles every cascade, the resolution is halved from the third one on (cell size x4 there).
            Ogre::Real halfSize = firstHalfSize;
            for (int i = 0; i < numCascades; ++i)
            {
                Ogre::VctCascadeSetting cascadeSetting;
                cascadeSetting.areaHalfSize = Ogre::Vector3(halfSize);
                cascadeSetting.setResolution(static_cast<Ogre::uint32>(i < FIRST_HALF_RESOLUTION_CASCADE ? firstResolution : std::max(32, firstResolution / 2)));
                cascadeSetting.thinWallCounter = thinWall;
                // Overwritten by autoCalculateStepSizes
                cascadeSetting.cameraStepSize = Ogre::Vector3(1.0f);
                this->cascadedVoxelizer->addCascade(cascadeSetting);

                halfSize *= 2.0f;
            }
            this->cascadedVoxelizer->autoCalculateStepSizes(Ogre::Vector3(stepSizeValue));

            if (nullptr != camera)
            {
                this->cascadedVoxelizer->setCameraPosition(camera->getDerivedPosition());
            }

            this->cascadedVoxelizer->init(root->getRenderSystem(), root->getHlmsManager(), bounces, aniso);

            this->addItemsInternal(items);

            // The voxelizer reads the derived transforms of the items
            sceneManager->updateSceneGraph();
            this->cascadedVoxelizer->update(sceneManager);
            this->cascadedVoxelizer->setAutoUpdate(root->getCompositorManager2(), sceneManager);

            hlmsPbs->setVctLighting(this->cascadedVoxelizer->getVctLighting(0u));

            this->applyLookInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GlobalIlluminationComponent::createGlobalIllumination");

        this->relightTimer = this->relightInterval->getReal();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[GlobalIlluminationComponent] Global illumination created with " + Ogre::StringConverter::toString(numCascades) + " cascades and " +
                                                                               Ogre::StringConverter::toString(items.size()) + " items for game object: " + this->gameObjectPtr->getName());
    }

    void GlobalIlluminationComponent::destroyGlobalIllumination(void)
    {
        if (nullptr != this->gameObjectPtr)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getUpdateClosureId());
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr == this->cascadedVoxelizer)
            {
                return;
            }

            Ogre::HlmsPbs* hlmsPbs = getHlmsPbs();
            if (nullptr != hlmsPbs && hlmsPbs->getVctLighting() == this->cascadedVoxelizer->getVctLighting(0u))
            {
                hlmsPbs->setVctLighting(nullptr);
            }

            Ogre::VctLighting* vctLighting = this->cascadedVoxelizer->getVctLighting(0u);
            if (nullptr != vctLighting && true == vctLighting->getDebugVisualizationMode())
            {
                vctLighting->setDebugVisualization(false, this->gameObjectPtr->getSceneManager());
            }

            // The destructor also unregisters the auto update from the compositor manager
            delete this->cascadedVoxelizer;
            this->cascadedVoxelizer = nullptr;
            this->voxelizedItems.clear();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GlobalIlluminationComponent::destroyGlobalIllumination");
    }

    void GlobalIlluminationComponent::relightInternal(void)
    {
        if (nullptr == this->cascadedVoxelizer)
        {
            return;
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        const size_t numCascades = this->cascadedVoxelizer->getNumCascades();
        const Ogre::Vector3 voxelCellSizeC0 = this->cascadedVoxelizer->getCascade(0u).getVoxelCellSize();
        const Ogre::uint32 bounces = this->cascadedVoxelizer->getNumBounces();

        // Reverse order, because the bounces of a cascade read the higher cascades. Same bounce count per cascade as VctCascadedVoxelizer::update.
        for (size_t i = numCascades; i--;)
        {
            Ogre::VctLighting* vctLighting = this->cascadedVoxelizer->getVctLighting(i);
            if (nullptr == vctLighting)
            {
                continue;
            }

            const Ogre::VctCascadeSetting& cascade = this->cascadedVoxelizer->getCascade(i);
            const Ogre::Vector3 voxelCellSize = cascade.getVoxelCellSize();

            const Ogre::Real volumeCi = voxelCellSize.x * voxelCellSize.y * voxelCellSize.z;
            const Ogre::Real volumeC0 = voxelCellSizeC0.x * voxelCellSizeC0.y * voxelCellSizeC0.z;
            const Ogre::Real factor = std::pow(volumeCi / volumeC0, Ogre::Real(1.0f / 3.0f));

            const Ogre::uint32 cascadeBounces = 0u == bounces ? 0u : static_cast<Ogre::uint32>(roundf(std::sqrt((Ogre::Real(bounces + 1u) * factor) - 1.0f)));

            vctLighting->update(sceneManager, cascadeBounces, cascade.thinWallCounter, cascade.bAutoMultiplier, cascade.rayMarchStepScale, cascade.lightMask);
        }
    }

    void GlobalIlluminationComponent::applyLookInternal(void)
    {
        if (nullptr == this->cascadedVoxelizer)
        {
            return;
        }

        const Ogre::Real strengthValue = this->strength->getReal();
        const size_t numCascades = this->cascadedVoxelizer->getNumCascades();
        for (size_t i = 0u; i < numCascades; ++i)
        {
            Ogre::VctLighting* vctLighting = this->cascadedVoxelizer->getVctLighting(i);
            if (nullptr != vctLighting)
            {
                vctLighting->mMultiplier = std::max(0.0001f, strengthValue);
            }
        }

        Ogre::VctLighting* vctLighting = this->cascadedVoxelizer->getVctLighting(0u);
        if (nullptr != vctLighting && vctLighting->getDebugVisualizationMode() != this->showVoxels->getBool())
        {
            vctLighting->setDebugVisualization(this->showVoxels->getBool(), this->gameObjectPtr->getSceneManager());
        }
    }

    void GlobalIlluminationComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->activated->getBool() || false == this->bConnected)
        {
            return;
        }

        // Only the pointer is fetched here, the camera is read on the render thread. The cascades follow it; VctCascadedVoxelizer::update runs
        // automatically before the compositor renders (setAutoUpdate).
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();

        auto closureFunction = [this, camera](Ogre::Real renderDt)
        {
            if (nullptr != this->cascadedVoxelizer && nullptr != camera)
            {
                this->cascadedVoxelizer->setCameraPosition(camera->getDerivedPosition());
            }
        };
        // Registered every frame, because a scene change clears all tracked closures
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->getUpdateClosureId(), closureFunction, false);

        const Ogre::Real interval = this->relightInterval->getReal();
        if (interval > 0.0f)
        {
            this->relightTimer -= dt;
            if (this->relightTimer <= 0.0f)
            {
                this->relightTimer = interval;
                this->relight();
            }
        }
    }

    void GlobalIlluminationComponent::handleDeleteGameObject(NOWA::EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataDeleteGameObject> castEventData = boost::static_pointer_cast<EventDataDeleteGameObject>(eventData);

        GameObjectPtr deletedGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(castEventData->getGameObjectId());
        if (nullptr == deletedGameObjectPtr)
        {
            return;
        }

        Ogre::Item* item = deletedGameObjectPtr->getMovableObject<Ogre::Item>();
        if (nullptr == item)
        {
            return;
        }

        // Waiting: the voxelizer keeps raw item pointers, the item must be removed before it is destroyed, else the next voxelization crashes.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, item]()
        {
            if (nullptr == this->cascadedVoxelizer)
            {
                return;
            }

            auto it = this->voxelizedItems.find(item);
            if (this->voxelizedItems.end() != it)
            {
                this->cascadedVoxelizer->removeItem(item);
                this->voxelizedItems.erase(it);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "GlobalIlluminationComponent::handleDeleteGameObject");
    }

    void GlobalIlluminationComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (GlobalIlluminationComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (GlobalIlluminationComponent::AttrStrength() == attribute->getName())
        {
            this->setStrength(attribute->getReal());
        }
        else if (GlobalIlluminationComponent::AttrNumBounces() == attribute->getName())
        {
            this->setNumBounces(attribute->getInt());
        }
        else if (GlobalIlluminationComponent::AttrAnisotropic() == attribute->getName())
        {
            this->setAnisotropic(attribute->getBool());
        }
        else if (GlobalIlluminationComponent::AttrCascadeCount() == attribute->getName())
        {
            this->setCascadeCount(attribute->getInt());
        }
        else if (GlobalIlluminationComponent::AttrAreaHalfSize() == attribute->getName())
        {
            this->setAreaHalfSize(attribute->getReal());
        }
        else if (GlobalIlluminationComponent::AttrResolution() == attribute->getName())
        {
            this->setResolution(attribute->getInt());
        }
        else if (GlobalIlluminationComponent::AttrStepSize() == attribute->getName())
        {
            this->setStepSize(attribute->getReal());
        }
        else if (GlobalIlluminationComponent::AttrThinWallCounter() == attribute->getName())
        {
            this->setThinWallCounter(attribute->getReal());
        }
        else if (GlobalIlluminationComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (GlobalIlluminationComponent::AttrRelightInterval() == attribute->getName())
        {
            this->setRelightInterval(attribute->getReal());
        }
        else if (GlobalIlluminationComponent::AttrShowVoxels() == attribute->getName())
        {
            this->setShowVoxels(attribute->getBool());
        }
    }

    void GlobalIlluminationComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Strength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->strength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Num Bounces"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->numBounces->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Anisotropic"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->anisotropic->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Cascade Count"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cascadeCount->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Area Half Size"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->areaHalfSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Resolution"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->resolution->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Step Size"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stepSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Thin Wall Counter"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->thinWallCounter->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Categories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Relight Interval"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->relightInterval->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Show Voxels"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->showVoxels->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String GlobalIlluminationComponent::getClassName(void) const
    {
        return "GlobalIlluminationComponent";
    }

    Ogre::String GlobalIlluminationComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void GlobalIlluminationComponent::setActivated(bool activated)
    {
        const bool wasActivated = this->activated->getBool();
        this->activated->setValue(activated);

        // Only while connected (simulation running). Before, connect() creates it.
        if (false == this->bConnected || wasActivated == activated)
        {
            return;
        }

        if (true == activated)
        {
            this->createGlobalIllumination();
        }
        else
        {
            this->destroyGlobalIllumination();
        }
    }

    bool GlobalIlluminationComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void GlobalIlluminationComponent::setStrength(Ogre::Real strength)
    {
        this->strength->setValue(Ogre::Math::Clamp(strength, 0.0f, 10.0f));

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->applyLookInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "GlobalIlluminationComponent::setStrength");
    }

    Ogre::Real GlobalIlluminationComponent::getStrength(void) const
    {
        return this->strength->getReal();
    }

    void GlobalIlluminationComponent::setNumBounces(int numBounces)
    {
        this->numBounces->setValue(Ogre::Math::Clamp(numBounces, 0, 6));

        const Ogre::uint32 bounces = static_cast<Ogre::uint32>(this->numBounces->getInt());
        const bool aniso = this->anisotropic->getBool();

        // setNewSettings lets the next automatic update rebuild all cascades
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, bounces, aniso]()
        {
            if (nullptr != this->cascadedVoxelizer)
            {
                this->cascadedVoxelizer->setNewSettings(bounces, aniso);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "GlobalIlluminationComponent::setNumBounces");
    }

    int GlobalIlluminationComponent::getNumBounces(void) const
    {
        return this->numBounces->getInt();
    }

    void GlobalIlluminationComponent::setAnisotropic(bool anisotropic)
    {
        this->anisotropic->setValue(anisotropic);
        this->setNumBounces(this->numBounces->getInt());
    }

    bool GlobalIlluminationComponent::getAnisotropic(void) const
    {
        return this->anisotropic->getBool();
    }

    void GlobalIlluminationComponent::setCascadeCount(int cascadeCount)
    {
        const int oldCascadeCount = this->cascadeCount->getInt();
        this->cascadeCount->setValue(Ogre::Math::Clamp(cascadeCount, 1, MAX_CASCADES));

        if (true == this->bConnected && true == this->activated->getBool() && oldCascadeCount != this->cascadeCount->getInt())
        {
            this->createGlobalIllumination();
        }
    }

    int GlobalIlluminationComponent::getCascadeCount(void) const
    {
        return this->cascadeCount->getInt();
    }

    void GlobalIlluminationComponent::setAreaHalfSize(Ogre::Real areaHalfSize)
    {
        const Ogre::Real oldAreaHalfSize = this->areaHalfSize->getReal();
        this->areaHalfSize->setValue(Ogre::Math::Clamp(areaHalfSize, 1.0f, 500.0f));

        if (true == this->bConnected && true == this->activated->getBool() && oldAreaHalfSize != this->areaHalfSize->getReal())
        {
            this->createGlobalIllumination();
        }
    }

    Ogre::Real GlobalIlluminationComponent::getAreaHalfSize(void) const
    {
        return this->areaHalfSize->getReal();
    }

    void GlobalIlluminationComponent::setResolution(int resolution)
    {
        const int oldResolution = this->resolution->getInt();
        this->resolution->setValue(clampResolution(resolution));

        if (true == this->bConnected && true == this->activated->getBool() && oldResolution != this->resolution->getInt())
        {
            this->createGlobalIllumination();
        }
    }

    int GlobalIlluminationComponent::getResolution(void) const
    {
        return this->resolution->getInt();
    }

    void GlobalIlluminationComponent::setStepSize(Ogre::Real stepSize)
    {
        this->stepSize->setValue(Ogre::Math::Clamp(stepSize, 1.0f, 16.0f));

        const Ogre::Real stepSizeValue = this->stepSize->getReal();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, stepSizeValue]()
        {
            if (nullptr != this->cascadedVoxelizer)
            {
                this->cascadedVoxelizer->autoCalculateStepSizes(Ogre::Vector3(stepSizeValue));
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "GlobalIlluminationComponent::setStepSize");
    }

    Ogre::Real GlobalIlluminationComponent::getStepSize(void) const
    {
        return this->stepSize->getReal();
    }

    void GlobalIlluminationComponent::setThinWallCounter(Ogre::Real thinWallCounter)
    {
        this->thinWallCounter->setValue(Ogre::Math::Clamp(thinWallCounter, 0.5f, 4.0f));

        const Ogre::Real thinWall = this->thinWallCounter->getReal();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, thinWall]()
        {
            if (nullptr == this->cascadedVoxelizer)
            {
                return;
            }

            const size_t numCascades = this->cascadedVoxelizer->getNumCascades();
            for (size_t i = 0u; i < numCascades; ++i)
            {
                this->cascadedVoxelizer->getCascade(i).thinWallCounter = thinWall;
            }
            this->relightInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "GlobalIlluminationComponent::setThinWallCounter");
    }

    Ogre::Real GlobalIlluminationComponent::getThinWallCounter(void) const
    {
        return this->thinWallCounter->getReal();
    }

    void GlobalIlluminationComponent::setCategories(const Ogre::String& categories)
    {
        const Ogre::String oldCategories = this->categories->getString();
        this->categories->setValue(categories);

        if (true == this->bConnected && true == this->activated->getBool() && oldCategories != categories)
        {
            this->createGlobalIllumination();
        }
    }

    Ogre::String GlobalIlluminationComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    void GlobalIlluminationComponent::setRelightInterval(Ogre::Real relightInterval)
    {
        this->relightInterval->setValue(Ogre::Math::Clamp(relightInterval, 0.0f, 60.0f));
        this->relightTimer = this->relightInterval->getReal();
    }

    Ogre::Real GlobalIlluminationComponent::getRelightInterval(void) const
    {
        return this->relightInterval->getReal();
    }

    void GlobalIlluminationComponent::setShowVoxels(bool showVoxels)
    {
        this->showVoxels->setValue(showVoxels);

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->applyLookInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "GlobalIlluminationComponent::setShowVoxels");
    }

    bool GlobalIlluminationComponent::getShowVoxels(void) const
    {
        return this->showVoxels->getBool();
    }

    void GlobalIlluminationComponent::rebuild(void)
    {
        if (true == this->bConnected && true == this->activated->getBool())
        {
            this->createGlobalIllumination();
        }
    }

    void GlobalIlluminationComponent::relight(void)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->relightInternal();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "GlobalIlluminationComponent::relight");
    }

    // Lua registration part

    GlobalIlluminationComponent* getGlobalIlluminationComponent(GameObject* gameObject)
    {
        return makeStrongPtr<GlobalIlluminationComponent>(gameObject->getComponent<GlobalIlluminationComponent>()).get();
    }

    void GlobalIlluminationComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<GlobalIlluminationComponent, GameObjectComponent>("GlobalIlluminationComponent")
                .def("setActivated", &GlobalIlluminationComponent::setActivated)
                .def("isActivated", &GlobalIlluminationComponent::isActivated)
                .def("setStrength", &GlobalIlluminationComponent::setStrength)
                .def("getStrength", &GlobalIlluminationComponent::getStrength)
                .def("setNumBounces", &GlobalIlluminationComponent::setNumBounces)
                .def("getNumBounces", &GlobalIlluminationComponent::getNumBounces)
                .def("setRelightInterval", &GlobalIlluminationComponent::setRelightInterval)
                .def("getRelightInterval", &GlobalIlluminationComponent::getRelightInterval)
                .def("setShowVoxels", &GlobalIlluminationComponent::setShowVoxels)
                .def("getShowVoxels", &GlobalIlluminationComponent::getShowVoxels)
                .def("rebuild", &GlobalIlluminationComponent::rebuild)
                .def("relight", &GlobalIlluminationComponent::relight)];

        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "class inherits GameObjectComponent", GlobalIlluminationComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "void setActivated(bool activated)", "Switches the global illumination on or off.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "bool isActivated()", "Gets whether the global illumination is on.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "void setStrength(float strength)", "Sets the brightness of the indirect light (1 = physically based).");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "float getStrength()", "Gets the brightness of the indirect light.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "void setNumBounces(int numBounces)", "Sets how often the light bounces (0 - 6).");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "int getNumBounces()", "Gets how often the light bounces.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "void setRelightInterval(float seconds)", "Sets after how many seconds the lighting is calculated again (0 = only when the cascades move).");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "float getRelightInterval()", "Gets the relight interval in seconds.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "void setShowVoxels(bool show)", "Debug: shows the lit voxels of cascade 0 instead of the scene.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "bool getShowVoxels()", "Gets whether the voxels are shown.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "void rebuild()", "Collects the items of 'Categories' again and voxelizes everything again, e.g. after spawning big static objects.");
        LuaScriptApi::getInstance()->addClassToCollection("GlobalIlluminationComponent", "void relight()", "Calculates the lighting again without new voxelization, e.g. after the sun moved or a light was switched.");

        gameObjectClass.def("getGlobalIlluminationComponent", (GlobalIlluminationComponent * (*)(GameObject*)) & getGlobalIlluminationComponent);
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "GlobalIlluminationComponent getGlobalIlluminationComponent()", "Gets the component.");

        gameObjectControllerClass.def("castGlobalIlluminationComponent", &GameObjectController::cast<GlobalIlluminationComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "GlobalIlluminationComponent castGlobalIlluminationComponent(GlobalIlluminationComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool GlobalIlluminationComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Only one global illumination per scene: HlmsPbs takes only one VctLighting
        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        return true == gameObjectController->getGameObjectComponents<GlobalIlluminationComponent>().empty();
    }

}; // namespace end
