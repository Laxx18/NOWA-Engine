#include "NOWAPrecompiled.h"
#include "WaterVolumeComponent.h"
#include "RenderQueueEnums.h"
#include "camera/CameraManager.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/DatablockPbsComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/WorkspaceComponents.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreHlmsUnlit.h"
#include "OgreHlmsUnlitDatablock.h"

#include "OgreAbiUtils.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        // Fastest flow, which can be encoded into the mask channel (R = 1 - 0.4 * flowSpeed / MAX_FLOW_SPEED). Must match the shaders.
        const Ogre::Real MAX_FLOW_SPEED = 20.0f;
        // The candidate list (bodies of the categories with a PhysicsActiveComponent) is refreshed this often, so spawned bodies are found too
        const Ogre::Real CANDIDATE_REFRESH_TIME = 0.5f;
        // A body is inside, if this point above its position (usually the feet) is inside the volume
        const Ogre::Real BODY_CENTER_HEIGHT = 0.5f;
        // Maximum number of drips in the air at the same time. Part of the constant vertex count of the drip ManualObject (6 vertices each).
        const unsigned int MAX_DROPLETS = 160;
        // Drips fall from wet bodies, while their wetness is above this
        const Ogre::Real DRIP_MIN_WETNESS = 0.2f;
        // Drips are drawn this far in front of the body, so they are not hidden inside it
        const Ogre::Real DRIP_FRONT_OFFSET = 0.3f;
        const Ogre::Real GRAVITY = 9.81f;
    }

    WaterVolumeComponent::WaterVolumeComponent() :
        GameObjectComponent(),
        name("WaterVolumeComponent"),
        oldRenderQueueIndex(0),
        oldCastShadows(true),
        hasOldRenderQueueIndex(false),
        waterVolumeDatablock(nullptr),
        lastFrontDepth(0.0f),
        lastBackDepth(0.0f),
        lookLogTimer(0.0f),
        activated(new Variant(WaterVolumeComponent::AttrActivated(), true, this->attributes)),
        intensity(new Variant(WaterVolumeComponent::AttrIntensity(), 1.0f, this->attributes)),
        waterTint(new Variant(WaterVolumeComponent::AttrWaterTint(), Ogre::Vector3(0.1f, 0.35f, 0.45f), this->attributes)),
        deepWaterTint(new Variant(WaterVolumeComponent::AttrDeepWaterTint(), Ogre::Vector3(0.02f, 0.12f, 0.22f), this->attributes)),
        fogDensity(new Variant(WaterVolumeComponent::AttrFogDensity(), 0.15f, this->attributes)),
        deepThickness(new Variant(WaterVolumeComponent::AttrDeepThickness(), 12.0f, this->attributes)),
        absorption(new Variant(WaterVolumeComponent::AttrAbsorption(), 0.08f, this->attributes)),
        distortion(new Variant(WaterVolumeComponent::AttrDistortion(), 0.006f, this->attributes)),
        causticStrength(new Variant(WaterVolumeComponent::AttrCausticStrength(), 0.25f, this->attributes)),
        surfaceLineStrength(new Variant(WaterVolumeComponent::AttrSurfaceLineStrength(), 0.6f, this->attributes)),
        flowSpeed(new Variant(WaterVolumeComponent::AttrFlowSpeed(), 0.0f, this->attributes)),
        wetnessEnabled(new Variant(WaterVolumeComponent::AttrWetness(), false, this->attributes)),
        categories(new Variant(WaterVolumeComponent::AttrCategories(), Ogre::String("All"), this->attributes)),
        wetRoughness(new Variant(WaterVolumeComponent::AttrWetRoughness(), 0.12f, this->attributes)),
        wetClearCoat(new Variant(WaterVolumeComponent::AttrWetClearCoat(), 0.8f, this->attributes)),
        wetDarkening(new Variant(WaterVolumeComponent::AttrWetDarkening(), 0.25f, this->attributes)),
        dryTime(new Variant(WaterVolumeComponent::AttrDryTime(), 5.0f, this->attributes)),
        categoryId(0),
        boundsValid(false),
        boundsMinimum(Ogre::Vector3::ZERO),
        boundsMaximum(Ogre::Vector3::ZERO),
        candidateRefreshTimer(0.0f),
        dripNode(nullptr),
        dripManualObject(nullptr),
        dripManualObjectBegun(false)
    {
        this->activated->setDescription("Activates the water volume. While active, the mesh itself is invisible and only acts as the water region.");

        this->intensity->setDescription("Per volume: scales distortion, fog, absorption, caustics and waterline of THIS volume (0 = no effect).");
        this->intensity->setConstraints(0.0f, 1.0f);

        this->waterTint->setDescription("Shared by all water volumes: fog colour for thin water.");
        this->waterTint->addUserData(GameObject::AttrActionColorDialog());

        this->deepWaterTint->setDescription("Shared by all water volumes: fog colour once the water is 'Deep Thickness' meters thick.");
        this->deepWaterTint->addUserData(GameObject::AttrActionColorDialog());

        this->fogDensity->setDescription("Shared by all water volumes: fog per meter of water between viewer and pixel. Fog = 1 - exp(-density * thickness).");
        this->fogDensity->setConstraints(0.0f, 5.0f);

        this->deepThickness->setDescription("Shared by all water volumes: water thickness in meters at which the fog colour reaches 'Deep Water Tint'.");
        this->deepThickness->setConstraints(0.1f, 1000.0f);

        this->absorption->setDescription("Shared by all water volumes: light absorption per meter (red is absorbed first, blue last).");
        this->absorption->setConstraints(0.0f, 2.0f);

        this->distortion->setDescription("Shared by all water volumes: wave distortion strength in screen UV units, also drives the waterline wave height.");
        this->distortion->setConstraints(0.0f, 0.05f);

        this->causticStrength->setDescription("Shared by all water volumes: brightness of the animated caustics on geometry inside the water.");
        this->causticStrength->setConstraints(0.0f, 2.0f);

        this->surfaceLineStrength->setDescription("Shared by all water volumes: brightness of the thin highlight along the waterline.");
        this->surfaceLineStrength->setConstraints(0.0f, 2.0f);

        this->flowSpeed->setDescription("Per volume: speed in m/s, with which the water falls down. 0 = still water (pool), > 0 = waterfall: bright streaks scroll down "
                                        "and the left and right rim gets foamy. Read it in Lua (getFlowSpeed) to push bodies down, see Water.lua.");
        this->flowSpeed->setConstraints(0.0f, MAX_FLOW_SPEED);

        this->wetnessEnabled->setDescription("Bodies of the categories with a PhysicsActiveComponent inside the volume get wet: their DatablockPbsComponents are mixed towards a "
                                             "glossy wet look and dry again outside. Requires DatablockPbsComponents on the wet game object. Skipped if this game object also has a "
                                             "WaterSurface2DComponent with its own 'Wetness' on, which does the wetness then.");

        this->categories->setDescription("Categories of the bodies, which get wet, e.g. 'All' or 'Player+Enemy'.");

        this->wetRoughness->setDescription("Roughness of a soaking wet surface. Surfaces, which are already smoother, stay so.");
        this->wetRoughness->setConstraints(0.0f, 1.0f);

        this->wetClearCoat->setDescription("Clear coat (glossy water film) of a soaking wet surface.");
        this->wetClearCoat->setConstraints(0.0f, 1.0f);

        this->wetDarkening->setDescription("How much darker a soaking wet surface gets, because the water soaks in (0 = not at all).");
        this->wetDarkening->setConstraints(0.0f, 1.0f);

        this->dryTime->setDescription("Seconds until a body is dry again after it left the water.");
        this->dryTime->setConstraints(0.1f, 120.0f);
    }

    WaterVolumeComponent::~WaterVolumeComponent(void)
    {
    }

    void WaterVolumeComponent::initialise()
    {
    }

    const Ogre::String& WaterVolumeComponent::getName() const
    {
        return this->name;
    }

    void WaterVolumeComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<WaterVolumeComponent>(WaterVolumeComponent::getStaticClassId(), WaterVolumeComponent::getStaticClassName());
    }

    void WaterVolumeComponent::shutdown()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void WaterVolumeComponent::uninstall()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void WaterVolumeComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool WaterVolumeComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrIntensity())
        {
            this->intensity->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrWaterTint())
        {
            this->waterTint->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrDeepWaterTint())
        {
            this->deepWaterTint->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrFogDensity())
        {
            this->fogDensity->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.15f), 0.0f, 5.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrDeepThickness())
        {
            this->deepThickness->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 12.0f), 0.1f, 1000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrAbsorption())
        {
            this->absorption->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.08f), 0.0f, 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrDistortion())
        {
            this->distortion->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.006f), 0.0f, 0.05f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrCausticStrength())
        {
            this->causticStrength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.25f), 0.0f, 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrSurfaceLineStrength())
        {
            this->surfaceLineStrength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.6f), 0.0f, 2.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrFlowSpeed())
        {
            this->flowSpeed->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), 0.0f, MAX_FLOW_SPEED));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrWetness())
        {
            this->wetnessEnabled->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrCategories())
        {
            this->categories->setValue(XMLConverter::getAttrib(propertyElement, "data", "All"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrWetRoughness())
        {
            this->wetRoughness->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.12f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrWetClearCoat())
        {
            this->wetClearCoat->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.8f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrWetDarkening())
        {
            this->wetDarkening->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.25f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == WaterVolumeComponent::AttrDryTime())
        {
            this->dryTime->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 5.0f), 0.1f, 120.0f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr WaterVolumeComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        WaterVolumeComponentPtr clonedCompPtr(boost::make_shared<WaterVolumeComponent>());

        // Plain value copies without side effects - the volume itself is created on connect()/setActivated(), like DistortionComponent
        clonedCompPtr->activated->setValue(this->activated->getBool());
        clonedCompPtr->intensity->setValue(this->intensity->getReal());
        clonedCompPtr->waterTint->setValue(this->waterTint->getVector3());
        clonedCompPtr->deepWaterTint->setValue(this->deepWaterTint->getVector3());
        clonedCompPtr->fogDensity->setValue(this->fogDensity->getReal());
        clonedCompPtr->deepThickness->setValue(this->deepThickness->getReal());
        clonedCompPtr->absorption->setValue(this->absorption->getReal());
        clonedCompPtr->distortion->setValue(this->distortion->getReal());
        clonedCompPtr->causticStrength->setValue(this->causticStrength->getReal());
        clonedCompPtr->surfaceLineStrength->setValue(this->surfaceLineStrength->getReal());
        clonedCompPtr->flowSpeed->setValue(this->flowSpeed->getReal());
        clonedCompPtr->wetnessEnabled->setValue(this->wetnessEnabled->getBool());
        clonedCompPtr->categories->setValue(this->categories->getString());
        clonedCompPtr->wetRoughness->setValue(this->wetRoughness->getReal());
        clonedCompPtr->wetClearCoat->setValue(this->wetClearCoat->getReal());
        clonedCompPtr->wetDarkening->setValue(this->wetDarkening->getReal());
        clonedCompPtr->dryTime->setValue(this->dryTime->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool WaterVolumeComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WaterVolumeComponent] Init component for game object: " + this->gameObjectPtr->getName());

        // For now it will only work for main camera (same as DistortionComponent)
        auto mainCameraGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(GameObjectController::MAIN_CAMERA_ID);
        if (nullptr != mainCameraGameObject)
        {
            auto workspaceBaseCompPtr = NOWA::makeStrongPtr(mainCameraGameObject->getComponent<WorkspaceBaseComponent>());
            if (nullptr != workspaceBaseCompPtr)
            {
                // Rebuilds the workspace once if not yet active; saved with the scene afterwards, so later loads build it directly
                if (false == workspaceBaseCompPtr->getUseWaterVolume())
                {
                    workspaceBaseCompPtr->setUseWaterVolume(true);
                }
            }
        }

        return true;
    }

    bool WaterVolumeComponent::connect(void)
    {
        this->setActivated(this->activated->getBool());

        this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->categories->getString());
        this->readBounds();
        this->candidateRefreshTimer = 0.0f;

        const bool wetnessHere = true == this->wetnessEnabled->getBool() && false == this->isWetnessDoneByWaterSurface2D();
        if (true == wetnessHere && true == this->boundsValid)
        {
            this->createDrips();
        }

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[WaterVolumeComponent] Connected water volume: " + this->gameObjectPtr->getName() + " bounds min: " + Ogre::StringConverter::toString(this->boundsMinimum) +
                                                                              " max: " + Ogre::StringConverter::toString(this->boundsMaximum) + " flow speed: " + Ogre::StringConverter::toString(this->flowSpeed->getReal()) +
                                                                              " wetness: " + (true == wetnessHere ? "on" : "off") + (true == this->wetnessEnabled->getBool() && false == wetnessHere ? " (done by the WaterSurface2DComponent)" : "") +
                                                                              " categories: " + this->categories->getString());

        return true;
    }

    bool WaterVolumeComponent::disconnect(void)
    {
        this->restoreAllWetness();
        this->destroyDrips();
        this->candidateIds.clear();
        this->destroyWaterVolume();
        return true;
    }

    bool WaterVolumeComponent::onCloned(void)
    {

        return true;
    }

    void WaterVolumeComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->restoreAllWetness();
        this->destroyDrips();
        this->destroyWaterVolume();
    }

    Ogre::String WaterVolumeComponent::getUpdateClosureId(void) const
    {
        return this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
    }

    void WaterVolumeComponent::createWaterVolume(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                if (NOWA::ITEM != this->gameObjectPtr->getType())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WaterVolumeComponent] Game object is not an item (mesh), water volume cannot be created: " + this->gameObjectPtr->getName());
                    return;
                }

                Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr == item)
                {
                    return;
                }

                // Store the item's original state once (guarded by its own flag, so a second activation or a reused datablock
                // never overwrites it with the water volume state) - restored in destroyWaterVolume()
                if (false == this->hasOldRenderQueueIndex)
                {
                    auto datablockNames = this->gameObjectPtr->getDatablockNames();
                    if (false == datablockNames.empty())
                    {
                        this->oldDatablockName = datablockNames[0];
                    }
                    // Own flag instead of DistortionComponent's "0 != oldRenderQueueIndex" check, so render queue 0 is restored as well
                    this->oldRenderQueueIndex = this->gameObjectPtr->getRenderQueueIndex();
                    this->oldCastShadows = item->getCastShadows();
                    this->hasOldRenderQueueIndex = true;
                }

                if (nullptr == this->waterVolumeDatablock)
                {
                    Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
                    assert(dynamic_cast<Ogre::HlmsUnlit*>(hlmsManager->getHlms(Ogre::HLMS_UNLIT)));
                    Ogre::HlmsUnlit* hlmsUnlit = static_cast<Ogre::HlmsUnlit*>(hlmsManager->getHlms(Ogre::HLMS_UNLIT));

                    const Ogre::String datablockName = "WaterVolumeMaterial_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

                    // May still exist if an earlier destroy could not delete it (still linked at that time) - reuse it then
                    Ogre::HlmsDatablock* existingDatablock = hlmsUnlit->getDatablock(datablockName);
                    if (nullptr != existingDatablock)
                    {
                        this->waterVolumeDatablock = static_cast<Ogre::HlmsUnlitDatablock*>(existingDatablock);
                    }
                    else
                    {
                        // Data is written into rt_waterVolume, so it must arrive EXACTLY as computed:
                        // - no blending (default blendblock = replace), otherwise mask/depth values would get mixed
                        // - depth check on (occluded by scene geometry in front of the water), no depth write
                        // - no culling, so the mask also exists when the camera is inside the volume
                        Ogre::HlmsMacroblock macroblock;
                        macroblock.mDepthCheck = true;
                        macroblock.mDepthWrite = false;
                        macroblock.mCullMode = Ogre::CULL_NONE;

                        Ogre::HlmsBlendblock blendblock;

                        this->waterVolumeDatablock = static_cast<Ogre::HlmsUnlitDatablock*>(hlmsUnlit->createDatablock(datablockName, datablockName, macroblock, blendblock, Ogre::HlmsParamVec()));
                    }

                    this->waterVolumeDatablock->setUseColour(true);
                    // R = 0 until updateVolumeDepthsInternal() ran once - avoids one frame with front/back depth 0 (fully fogged)
                    this->waterVolumeDatablock->setColour(Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f));
                }

                item->setDatablock(this->waterVolumeDatablock);
                // Rendered only into rt_waterVolume, excluded from the main scene passes (see WorkspaceBaseComponent::splitScenePassAroundEffectQueues)
                this->gameObjectPtr->setRenderQueueIndex(WorkspaceBaseComponent::WATER_VOLUME_RENDER_QUEUE);
                // Shadow caster passes are not limited by the main pass render queue ranges - without this the invisible box
                // would still cast a box shaped shadow onto the pool floor
                item->setCastShadows(false);

                // Already on the render thread - call the internal variant directly, no nested dispatch
                this->applyLookParametersInternal();
            },
            "WaterVolumeComponent::createWaterVolume");
    }

    void WaterVolumeComponent::destroyWaterVolume(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getUpdateClosureId());

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();

                if (true == this->hasOldRenderQueueIndex)
                {
                    this->gameObjectPtr->setRenderQueueIndex(this->oldRenderQueueIndex);
                    if (nullptr != item)
                    {
                        item->setCastShadows(this->oldCastShadows);
                    }
                    this->hasOldRenderQueueIndex = false;
                }
                if (nullptr != item && false == this->oldDatablockName.empty())
                {
                    // Set back the original datablock FIRST - this unlinks the item from the water volume datablock,
                    // which must not be destroyed while still linked (crashes inside ~HlmsDatablock())
                    item->setDatablock(this->oldDatablockName);
                }

                if (nullptr != this->waterVolumeDatablock)
                {
                    // Only destroy if the datablock is not used else where
                    if (true == this->waterVolumeDatablock->getLinkedRenderables().empty())
                    {
                        this->waterVolumeDatablock->getCreator()->destroyDatablock(this->waterVolumeDatablock->getName());
                        this->waterVolumeDatablock = nullptr;
                    }
                }
            },
            "WaterVolumeComponent::destroyWaterVolume");
    }

    void WaterVolumeComponent::updateVolumeDepthsInternal(Ogre::Camera* camera, Ogre::Real intensity, Ogre::Real flowSpeed)
    {
        // RUNS ON RENDER THREAD (tracked closure from update())
        if (nullptr == this->waterVolumeDatablock || nullptr == camera)
        {
            return;
        }

        Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
        if (nullptr == item)
        {
            return;
        }

        // Depths are stored normalized by the far clip distance (keeps them in [0, 1], independent of Unlit output clamping).
        // An infinite far clip (0) cannot be normalized - effect stays off then.
        const Ogre::Real farClipDistance = camera->getFarClipDistance();
        if (farClipDistance <= 0.0f)
        {
            return;
        }

        const Ogre::Aabb worldAabb = item->getWorldAabbUpdated();
        const Ogre::Vector3 minimum = worldAabb.getMinimum();
        const Ogre::Vector3 maximum = worldAabb.getMaximum();

        const Ogre::Vector3 cameraPosition = camera->getDerivedPosition();
        const Ogre::Vector3 cameraDirection = camera->getDerivedDirection();

        // View depth (distance along the view axis, same as the linearized depth buffer in the shader) of the nearest and the
        // farthest AABB corner. For a box facing the camera (2.5D side view) this is exactly the depth of its front and back face,
        // constant over the whole face. Rotated meshes are approximated by their world AABB.
        Ogre::Real frontDepth = std::numeric_limits<Ogre::Real>::max();
        Ogre::Real backDepth = -std::numeric_limits<Ogre::Real>::max();

        for (unsigned int i = 0; i < 8u; ++i)
        {
            const Ogre::Vector3 corner((i & 1u) ? maximum.x : minimum.x, (i & 2u) ? maximum.y : minimum.y, (i & 4u) ? maximum.z : minimum.z);
            const Ogre::Real depth = (corner - cameraPosition).dotProduct(cameraDirection);

            frontDepth = std::min(frontDepth, depth);
            backDepth = std::max(backDepth, depth);
        }

        // Camera inside the volume: the water starts right at the camera
        frontDepth = std::max(frontDepth, 0.0f);
        backDepth = std::max(backDepth, frontDepth);
        this->lastFrontDepth = frontDepth;
        this->lastBackDepth = backDepth;

        // Still water writes exactly 1, a waterfall a bit less (see class comment), so the mask test in the shader (R > 0.5) is the same for both
        const Ogre::Real mask = 1.0f - 0.4f * Ogre::Math::Clamp(flowSpeed / MAX_FLOW_SPEED, 0.0f, 1.0f);

        const Ogre::ColourValue packed(mask, Ogre::Math::Clamp(frontDepth / farClipDistance, 0.0f, 1.0f), Ogre::Math::Clamp(backDepth / farClipDistance, 0.0f, 1.0f), Ogre::Math::Clamp(intensity, 0.0f, 1.0f));

        this->waterVolumeDatablock->setColour(packed);
    }

    void WaterVolumeComponent::applyLookParametersInternal(void)
    {
        // RUNS ON RENDER THREAD
        this->applyLookValuesInternal(this->getLookValues());
    }

    WaterVolumeComponent::LookValues WaterVolumeComponent::getLookValues(void) const
    {
        LookValues lookValues;
        lookValues.waterTint = this->waterTint->getVector3();
        lookValues.deepWaterTint = this->deepWaterTint->getVector3();
        lookValues.fogDensity = this->fogDensity->getReal();
        lookValues.deepThickness = this->deepThickness->getReal();
        lookValues.absorption = this->absorption->getReal();
        lookValues.distortion = this->distortion->getReal();
        lookValues.causticStrength = this->causticStrength->getReal();
        lookValues.surfaceLineStrength = this->surfaceLineStrength->getReal();
        return lookValues;
    }

    void WaterVolumeComponent::applyLookValuesInternal(const LookValues& lookValues)
    {
        // RUNS ON RENDER THREAD
        if (true == this->waterVolumeQuadMaterial.isNull())
        {
            this->waterVolumeQuadMaterial = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("WaterVolume/Quad", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));
            if (true == this->waterVolumeQuadMaterial.isNull())
            {
                return;
            }
        }

        Ogre::Technique* technique = this->waterVolumeQuadMaterial->getTechnique(0);
        if (nullptr == technique || 0 == technique->getNumPasses())
        {
            return;
        }

        Ogre::Pass* pass = technique->getPass(0);
        if (false == pass->hasFragmentProgram())
        {
            return;
        }

        Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();

        psParams->setNamedConstant("waterTint", lookValues.waterTint);
        psParams->setNamedConstant("deepWaterTint", lookValues.deepWaterTint);
        psParams->setNamedConstant("fogDensity", lookValues.fogDensity);
        psParams->setNamedConstant("deepThickness", lookValues.deepThickness);
        psParams->setNamedConstant("absorption", lookValues.absorption);
        psParams->setNamedConstant("distortion", lookValues.distortion);
        psParams->setNamedConstant("causticStrength", lookValues.causticStrength);
        psParams->setNamedConstant("surfaceLineStrength", lookValues.surfaceLineStrength);
    }

    void WaterVolumeComponent::applyLookParameters(void)
    {
        // Synchronous on purpose (rare, user driven edits): the logic thread waits, so the internal variant can read the
        // Variants without racing against the next setter.
        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                this->applyLookParametersInternal();
            },
            "WaterVolumeComponent::applyLookParameters");
    }

    void WaterVolumeComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Also runs in the editor (notSimulating), so an activated volume shows correctly while moving the camera there too
        if (false == this->activated->getBool())
        {
            return;
        }

        // Camera fetched on the logic thread, only its pointer is handed to the render thread.
        // Lax 2026-12-22: the depths were always measured from the MainCamera, also when another camera renders (PrehistoricLax: the
        // GameCamera, the MainCamera then stands still somewhere in the level). In Level8 the MainCamera is pitched by -20 degrees: the
        // front/back depths of the tall waterfall box from there were far off, the water looked metres thick and the volume was plain blue.
        // Now the ACTIVE camera, the MainCamera only as fallback.
        Ogre::Camera* camera = AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        if (nullptr == camera)
        {
            auto mainCameraGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(GameObjectController::MAIN_CAMERA_ID);
            if (nullptr == mainCameraGameObject)
            {
                return;
            }

            auto cameraCompPtr = NOWA::makeStrongPtr(mainCameraGameObject->getComponent<CameraComponent>());
            if (nullptr == cameraCompPtr)
            {
                return;
            }
            camera = cameraCompPtr->getCamera();
        }
        const Ogre::Real intensity = this->intensity->getReal();
        const Ogre::Real flowSpeed = this->flowSpeed->getReal();

        // The look values go along every frame, see applyLookValuesInternal.
        const LookValues lookValues = this->getLookValues();

        auto closureFunction = [this, camera, intensity, flowSpeed, lookValues](Ogre::Real renderDt)
        {
            this->applyLookValuesInternal(lookValues);
            this->updateVolumeDepthsInternal(camera, intensity, flowSpeed);

            // Diagnostics every 2 seconds: what the post effect gets. Thickness = water between front and back of the box (the geometry behind
            // the water can only make it thinner), fog = share of the water colour in the picture for that thickness, as in WaterVolume_ps.
            this->lookLogTimer += renderDt;
            if (this->lookLogTimer >= 2.0f && nullptr != camera)
            {
                this->lookLogTimer = 0.0f;
                const Ogre::Matrix4& projection = camera->getProjectionMatrixWithRSDepth();
                const Ogre::Real thickness = this->lastBackDepth - this->lastFrontDepth;
                const Ogre::Real fogShare = (1.0f - std::exp(-lookValues.fogDensity * thickness)) * intensity;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[WaterVolumeComponent] Look '" + this->gameObjectPtr->getName() + "' fog density: " + Ogre::StringConverter::toString(lookValues.fogDensity) + " absorption: " + Ogre::StringConverter::toString(lookValues.absorption) +
                        " intensity: " + Ogre::StringConverter::toString(intensity) + " tint: " + Ogre::StringConverter::toString(lookValues.waterTint) + " front: " + Ogre::StringConverter::toString(this->lastFrontDepth) +
                        " back: " + Ogre::StringConverter::toString(this->lastBackDepth) + " thickness: " + Ogre::StringConverter::toString(thickness) + " fog share: " + Ogre::StringConverter::toString(fogShare) +
                        " camera: " + Ogre::StringConverter::toString(camera->getDerivedPosition()) + " direction: " + Ogre::StringConverter::toString(camera->getDerivedDirection()) +
                        " projection: " + Ogre::String(camera->getProjectionType() == Ogre::PT_ORTHOGRAPHIC ? "ortho" : "perspective") + " custom: " + Ogre::StringConverter::toString(camera->isCustomProjectionMatrixEnabled()) +
                        " depth rows: " + Ogre::StringConverter::toString(Ogre::Vector4(projection[2][2], projection[2][3], projection[3][2], projection[3][3])));
            }
        };
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->getUpdateClosureId(), closureFunction, false);

        if (true == notSimulating || false == this->boundsValid)
        {
            return;
        }

        if (true == this->wetnessEnabled->getBool() && false == this->isWetnessDoneByWaterSurface2D())
        {
            this->candidateRefreshTimer -= dt;
            if (this->candidateRefreshTimer <= 0.0f)
            {
                this->refreshCandidates();
                this->candidateRefreshTimer = CANDIDATE_REFRESH_TIME;
            }

            this->trackBodies();
        }

        // Also while the wetness has just been switched off, so the bodies dry and get their original look back
        this->updateWetness(dt);

        if (nullptr != this->dripManualObject)
        {
            this->updateDroplets(dt);

            auto vertices = std::make_shared<std::vector<DropletVertex>>();
            this->buildDropletVertices(*vertices);

            auto dripClosureFunction = [this, vertices](Ogre::Real renderDt)
            {
                this->uploadDropletVerticesInternal(*vertices);
            };
            NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->getDripClosureId(), dripClosureFunction, false);
        }
    }

    void WaterVolumeComponent::readBounds(void)
    {
        this->boundsValid = false;

        Ogre::Aabb worldAabb;
        bool hasItem = false;

        GraphicsModule::getInstance()->enqueueAndWait(
            [this, &worldAabb, &hasItem]()
            {
                Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr != item)
                {
                    worldAabb = item->getWorldAabbUpdated();
                    hasItem = true;
                }
            },
            "WaterVolumeComponent::readBounds");

        if (false == hasItem)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WaterVolumeComponent] No item, so no water region for the wetness for game object: " + this->gameObjectPtr->getName());
            return;
        }

        this->boundsMinimum = worldAabb.getMinimum();
        this->boundsMaximum = worldAabb.getMaximum();
        this->boundsValid = true;
    }

    bool WaterVolumeComponent::isWetnessDoneByWaterSurface2D(void) const
    {
        // By class name and attribute name, so this plugin does not depend on the WaterSurface2DComponent plugin.
        // Attention: formerly any WaterSurface2DComponent counted. The waterfalls (Level2, Level8, Level17) have one with 'Wetness' off
        // (the volume shall do it), so nobody did the wetness: the player came out of the waterfall dry and without drips.
        auto components = this->gameObjectPtr->getComponents();
        for (const auto& componentEntry : *components)
        {
            const GameObjectCompPtr& component = std::get<3>(componentEntry);
            if (nullptr != component && "WaterSurface2DComponent" == component->getClassName())
            {
                Variant* surfaceWetness = component->getAttribute("Wetness");
                return nullptr == surfaceWetness || true == surfaceWetness->getBool();
            }
        }
        return false;
    }

    bool WaterVolumeComponent::isGameObjectInside(GameObject* gameObject) const
    {
        if (nullptr == gameObject || false == this->boundsValid)
        {
            return false;
        }

        const Ogre::Vector3 position = gameObject->getPosition() + Ogre::Vector3(0.0f, BODY_CENTER_HEIGHT, 0.0f);
        return position.x >= this->boundsMinimum.x && position.x <= this->boundsMaximum.x && position.y >= this->boundsMinimum.y && position.y <= this->boundsMaximum.y && position.z >= this->boundsMinimum.z && position.z <= this->boundsMaximum.z;
    }

    void WaterVolumeComponent::refreshCandidates(void)
    {
        this->candidateIds.clear();

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        const auto gameObjects = gameObjectController->getGameObjectsFromCategoryId(this->categoryId);

        for (const auto& gameObjectPtr : gameObjects)
        {
            if (nullptr == gameObjectPtr || gameObjectPtr.get() == this->gameObjectPtr.get())
            {
                continue;
            }

            auto physicsActiveCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponent<PhysicsActiveComponent>());
            if (nullptr != physicsActiveCompPtr)
            {
                // Only ids are kept, never the shared pointers, so the life cycle of the game objects is not extended
                this->candidateIds.emplace_back(gameObjectPtr->getId());
            }
        }
    }

    void WaterVolumeComponent::trackBodies(void)
    {
        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();

        for (const unsigned long id : this->candidateIds)
        {
            GameObjectPtr bodyGameObjectPtr = gameObjectController->getGameObjectFromId(id);
            if (nullptr == bodyGameObjectPtr)
            {
                continue;
            }

            if (true == this->isGameObjectInside(bodyGameObjectPtr.get()))
            {
                this->makeWet(bodyGameObjectPtr.get());
            }
        }
    }

    void WaterVolumeComponent::makeWet(GameObject* gameObject)
    {
        auto found = this->wetEntries.find(gameObject->getId());
        if (found == this->wetEntries.end())
        {
            WetEntry wetEntry;
            wetEntry.wetness = 0.0f;
            wetEntry.appliedWetness = 0.0f;
            wetEntry.inWater = false;
            wetEntry.dripTimer = 0.0f;

            // The values before the body got wet, read from the datablocks themselves. They are restored exactly when it is dry again.
            // Attention: Not via the DatablockPbsComponent attributes: its setters do nothing for a component, which has just been added and never
            // been changed (newlyCreated), so a freshly added DatablockPbsComponent would never look wet.
            for (unsigned int i = 0;; ++i)
            {
                auto datablockPbsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<DatablockPbsComponent>(i));
                if (nullptr == datablockPbsCompPtr)
                {
                    break;
                }

                Ogre::HlmsPbsDatablock* datablock = datablockPbsCompPtr->getDataBlock();
                if (nullptr == datablock)
                {
                    continue;
                }

                WetMaterial wetMaterial;
                wetMaterial.datablock = datablock;
                wetMaterial.roughness = 1.0f;
                wetMaterial.diffuseColor = Ogre::Vector3::UNIT_SCALE;
                wetMaterial.clearCoat = 0.0f;
                wetMaterial.clearCoatRoughness = 0.0f;
                wetMaterial.hasClearCoat = false;
                wetEntry.originals.push_back(wetMaterial);
            }

            if (false == wetEntry.originals.empty())
            {
                std::vector<WetMaterial>* originals = &wetEntry.originals;
                GraphicsModule::getInstance()->enqueueAndWait(
                    [originals]()
                    {
                        for (auto& wetMaterial : *originals)
                        {
                            wetMaterial.roughness = wetMaterial.datablock->getRoughness();
                            wetMaterial.diffuseColor = wetMaterial.datablock->getDiffuse();
                            wetMaterial.clearCoat = wetMaterial.datablock->getClearCoat();
                            wetMaterial.clearCoatRoughness = wetMaterial.datablock->getClearCoatRoughness();
                            wetMaterial.hasClearCoat = (wetMaterial.datablock->getBrdf() & Ogre::PbsBrdf::BRDF_MASK) == Ogre::PbsBrdf::Default;
                        }
                    },
                    "WaterVolumeComponent::makeWet");
            }

            if (true == wetEntry.originals.empty())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                    "[WaterVolumeComponent] Game object: " + gameObject->getName() + " is in the water volume: " + this->gameObjectPtr->getName() + ", but has no DatablockPbsComponent, so it cannot look wet.");
            }
            else
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[WaterVolumeComponent] Game object: " + gameObject->getName() + " got wet in the water volume: " + this->gameObjectPtr->getName() + " (" +
                                                                                      Ogre::StringConverter::toString(static_cast<unsigned int>(wetEntry.originals.size())) + " DatablockPbsComponents).");
            }

            found = this->wetEntries.emplace(gameObject->getId(), wetEntry).first;
        }

        found->second.wetness = 1.0f;
        found->second.inWater = true;
    }

    void WaterVolumeComponent::applyWetness(GameObject* gameObject, WetEntry& wetEntry, Ogre::Real wetness)
    {
        wetness = Ogre::Math::Clamp(wetness, 0.0f, 1.0f);

        const Ogre::Real targetRoughness = this->wetRoughness->getReal();
        const Ogre::Real targetClearCoat = this->wetClearCoat->getReal();
        const Ogre::Real darkening = this->wetDarkening->getReal();

        struct WetValues
        {
            Ogre::HlmsPbsDatablock* datablock;
            Ogre::Real roughness;
            Ogre::Vector3 diffuseColor;
            Ogre::Real clearCoat;
            Ogre::Real clearCoatRoughness;
            bool hasClearCoat;
        };

        auto wetValues = std::make_shared<std::vector<WetValues>>();
        wetValues->reserve(wetEntry.originals.size());

        for (unsigned int i = 0; i < static_cast<unsigned int>(wetEntry.originals.size()); ++i)
        {
            const WetMaterial& original = wetEntry.originals[i];

            // Only while the component still uses the datablock read in makeWet (e.g. not, if its sub item index has been changed meanwhile)
            auto datablockPbsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<DatablockPbsComponent>(i));
            if (nullptr == datablockPbsCompPtr || datablockPbsCompPtr->getDataBlock() != original.datablock)
            {
                continue;
            }

            // Wet = smoother, a glossy water film on top and darker, because the water soaks in. Surfaces, which are already smoother or glossier, stay so.
            // Wetness 0 gives exactly the originals.
            const Ogre::Real wetRoughnessValue = std::min(original.roughness, targetRoughness);
            const Ogre::Real wetClearCoatValue = std::max(original.clearCoat, targetClearCoat);
            const Ogre::Real wetClearCoatRoughnessValue = std::min(original.clearCoatRoughness, 0.08f);

            // Attention: The original clear coat roughness can be 0 (e.g. character datablocks). Such a surface got a glossy film (clear coat > 0) with roughness 0 when wet,
            // which can produce NaNs (black or white sparkling pixels) in the pixel shader and Ogre warned "Very low clear coat roughness values" each time.
            // Hence never below minClearCoatRoughness (invisible difference, the wet film still uses 0.08 or smoother originals).
            const Ogre::Real minClearCoatRoughness = 0.02f;

            WetValues values;
            values.datablock = original.datablock;
            values.roughness = original.roughness + (wetRoughnessValue - original.roughness) * wetness;
            values.diffuseColor = original.diffuseColor * (1.0f - darkening * wetness);
            values.clearCoat = original.clearCoat + (wetClearCoatValue - original.clearCoat) * wetness;
            values.clearCoatRoughness = std::max(original.clearCoatRoughness + (wetClearCoatRoughnessValue - original.clearCoatRoughness) * wetness, minClearCoatRoughness);
            values.hasClearCoat = original.hasClearCoat;
            wetValues->push_back(values);
        }

        if (false == wetValues->empty())
        {
            // One render command for all datablocks, only the raw datablocks and plain values are captured, never 'this'
            NOWA::GraphicsModule::RenderCommand renderCommand = [wetValues]()
            {
                for (const auto& values : *wetValues)
                {
                    values.datablock->setRoughness(values.roughness);
                    values.datablock->setDiffuse(values.diffuseColor);
                    if (true == values.hasClearCoat)
                    {
                        values.datablock->setClearCoat(values.clearCoat);
                        values.datablock->setClearCoatRoughness(values.clearCoatRoughness);
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "WaterVolumeComponent::applyWetness");
        }

        wetEntry.appliedWetness = wetness;
    }

    void WaterVolumeComponent::updateWetness(Ogre::Real dt)
    {
        if (true == this->wetEntries.empty())
        {
            return;
        }

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        const Ogre::Real dryingPerSecond = 1.0f / std::max(this->dryTime->getReal(), 0.1f);

        for (auto it = this->wetEntries.begin(); it != this->wetEntries.end();)
        {
            GameObjectPtr wetGameObjectPtr = gameObjectController->getGameObjectFromId(it->first);
            if (nullptr == wetGameObjectPtr)
            {
                it = this->wetEntries.erase(it);
                continue;
            }

            WetEntry& wetEntry = it->second;

            if (true == wetEntry.inWater)
            {
                wetEntry.wetness = 1.0f;
            }
            else
            {
                wetEntry.wetness = std::max(wetEntry.wetness - dryingPerSecond * dt, 0.0f);

                // A wet body drips on land, less and less while it dries
                if (nullptr != this->dripManualObject && wetEntry.wetness > DRIP_MIN_WETNESS)
                {
                    wetEntry.dripTimer -= dt;
                    if (wetEntry.dripTimer <= 0.0f)
                    {
                        const Ogre::Vector3 position = wetGameObjectPtr->getPosition();
                        this->spawnDrip(Ogre::Vector3(position.x + Ogre::Math::RangeRandom(-0.25f, 0.25f), position.y + Ogre::Math::RangeRandom(0.1f, 0.9f), position.z + DRIP_FRONT_OFFSET));
                        wetEntry.dripTimer = Ogre::Math::RangeRandom(0.06f, 0.25f) / wetEntry.wetness;
                    }
                }
            }

            // Datablocks are only written when the look changed noticeably, every write is a render command
            if (std::abs(wetEntry.wetness - wetEntry.appliedWetness) >= 0.02f || (wetEntry.wetness <= 0.0f && wetEntry.appliedWetness > 0.0f))
            {
                this->applyWetness(wetGameObjectPtr.get(), wetEntry, wetEntry.wetness);
            }

            // Set again by trackBodies() in the next frame, while the body is still in the water
            wetEntry.inWater = false;

            if (wetEntry.wetness <= 0.0f && wetEntry.appliedWetness <= 0.0f)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[WaterVolumeComponent] Game object: " + wetGameObjectPtr->getName() + " is dry again.");
                it = this->wetEntries.erase(it);
                continue;
            }

            ++it;
        }
    }

    void WaterVolumeComponent::restoreAllWetness(void)
    {
        if (true == this->wetEntries.empty())
        {
            return;
        }

        auto gameObjectController = AppStateManager::getSingletonPtr()->getGameObjectController();
        if (nullptr != gameObjectController)
        {
            for (auto& wetEntry : this->wetEntries)
            {
                GameObjectPtr wetGameObjectPtr = gameObjectController->getGameObjectFromId(wetEntry.first);
                if (nullptr != wetGameObjectPtr)
                {
                    this->applyWetness(wetGameObjectPtr.get(), wetEntry.second, 0.0f);
                }
            }
        }

        this->wetEntries.clear();
    }

    Ogre::String WaterVolumeComponent::getDripClosureId(void) const
    {
        return this->gameObjectPtr->getName() + this->getClassName() + "::drips" + Ogre::StringConverter::toString(this->index);
    }

    void WaterVolumeComponent::createDrips(void)
    {
        this->destroyDrips();

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

                Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
                Ogre::HlmsUnlit* hlmsUnlit = static_cast<Ogre::HlmsUnlit*>(hlmsManager->getHlms(Ogre::HLMS_UNLIT));

                this->dripDatablockName = "WaterVolumeDrips_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId()) + "_" + Ogre::StringConverter::toString(this->index);

                if (nullptr == hlmsUnlit->getDatablock(this->dripDatablockName))
                {
                    // Transparent drops: alpha blending, depth check on (hidden behind scene geometry), no depth write, no culling
                    Ogre::HlmsMacroblock macroblock;
                    macroblock.mDepthCheck = true;
                    macroblock.mDepthWrite = false;
                    macroblock.mCullMode = Ogre::CULL_NONE;

                    Ogre::HlmsBlendblock blendblock;
                    blendblock.setBlendType(Ogre::SBT_TRANSPARENT_ALPHA);

                    hlmsUnlit->createDatablock(this->dripDatablockName, this->dripDatablockName, macroblock, blendblock, Ogre::HlmsParamVec());
                }

                // World space geometry: an own node under the root, so the (scaled) water box node does not distort it
                this->dripNode = sceneManager->getRootSceneNode()->createChildSceneNode();
                this->dripNode->setName("WaterVolumeDripNodeOf: " + this->gameObjectPtr->getName());

                this->dripManualObject = sceneManager->createManualObject();
                this->dripManualObject->setName(this->dripDatablockName);
                this->dripManualObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MANUAL);
                this->dripManualObject->setQueryFlags(0 << 0);
                this->dripManualObject->setCastShadows(false);
                this->dripNode->attachObject(this->dripManualObject);
                this->dripManualObject->setCastShadows(this->gameObjectPtr->getCastShadows());

                this->dripManualObjectBegun = false;
            },
            "WaterVolumeComponent::createDrips");
    }

    void WaterVolumeComponent::destroyDrips(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(this->getDripClosureId());

        this->droplets.clear();

        if (nullptr == this->dripManualObject && nullptr == this->dripNode && true == this->dripDatablockName.empty())
        {
            return;
        }

        GraphicsModule::getInstance()->enqueueAndWait(
            [this]()
            {
                Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();

                if (nullptr != this->dripManualObject)
                {
                    if (nullptr != this->dripNode)
                    {
                        this->dripNode->detachAllObjects();
                    }
                    sceneManager->destroyManualObject(this->dripManualObject);
                    this->dripManualObject = nullptr;
                    this->dripManualObjectBegun = false;
                }
                if (nullptr != this->dripNode)
                {
                    this->dripNode->getParentSceneNode()->removeAndDestroyChild(this->dripNode);
                    this->dripNode = nullptr;
                }
                if (false == this->dripDatablockName.empty())
                {
                    Ogre::HlmsDatablock* datablock = Ogre::Root::getSingletonPtr()->getHlmsManager()->getDatablockNoDefault(this->dripDatablockName);
                    // The ManualObject is destroyed above, so nothing is linked anymore
                    if (nullptr != datablock && true == datablock->getLinkedRenderables().empty())
                    {
                        datablock->getCreator()->destroyDatablock(this->dripDatablockName);
                    }
                    this->dripDatablockName.clear();
                }
            },
            "WaterVolumeComponent::destroyDrips");
    }

    void WaterVolumeComponent::spawnDrip(const Ogre::Vector3& position)
    {
        if (this->droplets.size() >= MAX_DROPLETS)
        {
            return;
        }

        Droplet droplet;
        droplet.position = position;
        droplet.velocity = Ogre::Vector3(0.0f, -0.4f, 0.0f);
        droplet.maxLife = Ogre::Math::RangeRandom(0.35f, 0.6f);
        droplet.life = droplet.maxLife;
        droplet.size = Ogre::Math::RangeRandom(0.025f, 0.045f);
        this->droplets.push_back(droplet);
    }

    void WaterVolumeComponent::updateDroplets(Ogre::Real dt)
    {
        for (auto& droplet : this->droplets)
        {
            droplet.velocity.y -= GRAVITY * dt;
            droplet.position += droplet.velocity * dt;
            droplet.life -= dt;
        }

        this->droplets.erase(std::remove_if(this->droplets.begin(), this->droplets.end(),
                                 [](const Droplet& droplet)
                                 {
                                     return droplet.life <= 0.0f;
                                 }),
            this->droplets.end());
    }

    void WaterVolumeComponent::buildDropletVertices(std::vector<DropletVertex>& vertices) const
    {
        vertices.clear();
        vertices.reserve(static_cast<size_t>(MAX_DROPLETS) * 6u);

        auto addQuad = [&vertices](const Ogre::Vector3& top, const Ogre::Vector3& right, const Ogre::Vector3& bottom, const Ogre::Vector3& left, const Ogre::ColourValue& colour)
        {
            vertices.push_back({top, colour});
            vertices.push_back({left, colour});
            vertices.push_back({right, colour});

            vertices.push_back({right, colour});
            vertices.push_back({left, colour});
            vertices.push_back({bottom, colour});
        };

        // Small diamonds facing the camera. Unused slots are written as invisible, collapsed quads, the vertex count must stay constant.
        for (unsigned int i = 0; i < MAX_DROPLETS; ++i)
        {
            if (i < this->droplets.size())
            {
                const Droplet& droplet = this->droplets[i];
                const Ogre::Real fade = Ogre::Math::Clamp(droplet.life / std::max(droplet.maxLife, 0.001f) * 2.0f, 0.0f, 1.0f);
                const Ogre::ColourValue colour(0.85f, 0.93f, 1.0f, 0.85f * fade);
                const Ogre::Vector3& p = droplet.position;
                const Ogre::Real s = droplet.size;
                // Stretched along the flight direction a little, reads as a falling drop
                const Ogre::Real stretch = 1.0f + std::min(std::abs(droplet.velocity.y) * 0.15f, 1.0f);

                addQuad(Ogre::Vector3(p.x, p.y + s * stretch, p.z), Ogre::Vector3(p.x + s, p.y, p.z), Ogre::Vector3(p.x, p.y - s * stretch, p.z), Ogre::Vector3(p.x - s, p.y, p.z), colour);
            }
            else
            {
                const Ogre::Vector3 hidden(this->boundsMinimum);
                addQuad(hidden, hidden, hidden, hidden, Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f));
            }
        }
    }

    void WaterVolumeComponent::uploadDropletVerticesInternal(const std::vector<DropletVertex>& vertices)
    {
        // RUNS ON RENDER THREAD (tracked closure from update())
        if (nullptr == this->dripManualObject || true == vertices.empty() || true == this->dripDatablockName.empty())
        {
            return;
        }

        // begin() exactly once, then beginUpdate(0) with the SAME vertex count every frame: ManualObject::position() does no bounds check on the beginUpdate() path
        if (false == this->dripManualObjectBegun)
        {
            this->dripManualObject->begin(this->dripDatablockName, Ogre::OT_TRIANGLE_LIST);
        }
        else
        {
            this->dripManualObject->beginUpdate(0);
        }

        Ogre::uint32 index = 0;
        for (const auto& vertex : vertices)
        {
            this->dripManualObject->position(vertex.position);
            this->dripManualObject->colour(vertex.colour);
            this->dripManualObject->index(index++);
        }

        // Same as in the other NOWA ManualObject users (e.g. SpeechBubbleComponent): one extra index, else the geometry is a mess
        this->dripManualObject->index(0);

        this->dripManualObject->end();

        this->dripManualObjectBegun = true;
    }

    void WaterVolumeComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (WaterVolumeComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (WaterVolumeComponent::AttrIntensity() == attribute->getName())
        {
            this->setIntensity(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrWaterTint() == attribute->getName())
        {
            this->setWaterTint(attribute->getVector3());
        }
        else if (WaterVolumeComponent::AttrDeepWaterTint() == attribute->getName())
        {
            this->setDeepWaterTint(attribute->getVector3());
        }
        else if (WaterVolumeComponent::AttrFogDensity() == attribute->getName())
        {
            this->setFogDensity(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrDeepThickness() == attribute->getName())
        {
            this->setDeepThickness(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrAbsorption() == attribute->getName())
        {
            this->setAbsorption(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrDistortion() == attribute->getName())
        {
            this->setDistortion(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrCausticStrength() == attribute->getName())
        {
            this->setCausticStrength(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrSurfaceLineStrength() == attribute->getName())
        {
            this->setSurfaceLineStrength(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrFlowSpeed() == attribute->getName())
        {
            this->setFlowSpeed(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrWetness() == attribute->getName())
        {
            this->setWetness(attribute->getBool());
        }
        else if (WaterVolumeComponent::AttrCategories() == attribute->getName())
        {
            this->setCategories(attribute->getString());
        }
        else if (WaterVolumeComponent::AttrWetRoughness() == attribute->getName())
        {
            this->setWetRoughness(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrWetClearCoat() == attribute->getName())
        {
            this->setWetClearCoat(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrWetDarkening() == attribute->getName())
        {
            this->setWetDarkening(attribute->getReal());
        }
        else if (WaterVolumeComponent::AttrDryTime() == attribute->getName())
        {
            this->setDryTime(attribute->getReal());
        }
    }

    void WaterVolumeComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrIntensity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->intensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrWaterTint().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waterTint->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrDeepWaterTint().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->deepWaterTint->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrFogDensity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fogDensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrDeepThickness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->deepThickness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrAbsorption().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->absorption->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrDistortion().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distortion->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrCausticStrength().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->causticStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrSurfaceLineStrength().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->surfaceLineStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrFlowSpeed().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flowSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrWetness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetnessEnabled->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrCategories().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->categories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrWetRoughness().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetRoughness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrWetClearCoat().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetClearCoat->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrWetDarkening().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wetDarkening->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(WaterVolumeComponent::AttrDryTime().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->dryTime->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String WaterVolumeComponent::getClassName(void) const
    {
        return "WaterVolumeComponent";
    }

    Ogre::String WaterVolumeComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void WaterVolumeComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (true == activated)
        {
            this->createWaterVolume();
        }
        else
        {
            this->destroyWaterVolume();
        }
    }

    bool WaterVolumeComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void WaterVolumeComponent::setIntensity(Ogre::Real intensity)
    {
        // Per volume - picked up by the next update() closure, no shader parameter involved
        this->intensity->setValue(Ogre::Math::Clamp(intensity, 0.0f, 1.0f));
    }

    Ogre::Real WaterVolumeComponent::getIntensity(void) const
    {
        return this->intensity->getReal();
    }

    void WaterVolumeComponent::setWaterTint(const Ogre::Vector3& waterTint)
    {
        this->waterTint->setValue(waterTint);
        this->applyLookParameters();
    }

    Ogre::Vector3 WaterVolumeComponent::getWaterTint(void) const
    {
        return this->waterTint->getVector3();
    }

    void WaterVolumeComponent::setDeepWaterTint(const Ogre::Vector3& deepWaterTint)
    {
        this->deepWaterTint->setValue(deepWaterTint);
        this->applyLookParameters();
    }

    Ogre::Vector3 WaterVolumeComponent::getDeepWaterTint(void) const
    {
        return this->deepWaterTint->getVector3();
    }

    void WaterVolumeComponent::setFogDensity(Ogre::Real fogDensity)
    {
        this->fogDensity->setValue(Ogre::Math::Clamp(fogDensity, 0.0f, 5.0f));
        this->applyLookParameters();
    }

    Ogre::Real WaterVolumeComponent::getFogDensity(void) const
    {
        return this->fogDensity->getReal();
    }

    void WaterVolumeComponent::setDeepThickness(Ogre::Real deepThickness)
    {
        this->deepThickness->setValue(Ogre::Math::Clamp(deepThickness, 0.1f, 1000.0f));
        this->applyLookParameters();
    }

    Ogre::Real WaterVolumeComponent::getDeepThickness(void) const
    {
        return this->deepThickness->getReal();
    }

    void WaterVolumeComponent::setAbsorption(Ogre::Real absorption)
    {
        this->absorption->setValue(Ogre::Math::Clamp(absorption, 0.0f, 2.0f));
        this->applyLookParameters();
    }

    Ogre::Real WaterVolumeComponent::getAbsorption(void) const
    {
        return this->absorption->getReal();
    }

    void WaterVolumeComponent::setDistortion(Ogre::Real distortion)
    {
        this->distortion->setValue(Ogre::Math::Clamp(distortion, 0.0f, 0.05f));
        this->applyLookParameters();
    }

    Ogre::Real WaterVolumeComponent::getDistortion(void) const
    {
        return this->distortion->getReal();
    }

    void WaterVolumeComponent::setCausticStrength(Ogre::Real causticStrength)
    {
        this->causticStrength->setValue(Ogre::Math::Clamp(causticStrength, 0.0f, 2.0f));
        this->applyLookParameters();
    }

    Ogre::Real WaterVolumeComponent::getCausticStrength(void) const
    {
        return this->causticStrength->getReal();
    }

    void WaterVolumeComponent::setSurfaceLineStrength(Ogre::Real surfaceLineStrength)
    {
        this->surfaceLineStrength->setValue(Ogre::Math::Clamp(surfaceLineStrength, 0.0f, 2.0f));
        this->applyLookParameters();
    }

    Ogre::Real WaterVolumeComponent::getSurfaceLineStrength(void) const
    {
        return this->surfaceLineStrength->getReal();
    }

    void WaterVolumeComponent::setFlowSpeed(Ogre::Real flowSpeed)
    {
        // Per volume - picked up by the next update() closure, no shader parameter involved
        this->flowSpeed->setValue(Ogre::Math::Clamp(flowSpeed, 0.0f, MAX_FLOW_SPEED));
    }

    Ogre::Real WaterVolumeComponent::getFlowSpeed(void) const
    {
        return this->flowSpeed->getReal();
    }

    void WaterVolumeComponent::setWetness(bool wetness)
    {
        this->wetnessEnabled->setValue(wetness);
        if (false == wetness)
        {
            // The wet bodies dry as usual in update(), nothing new gets wet
            this->candidateIds.clear();
        }
    }

    bool WaterVolumeComponent::getWetness(void) const
    {
        return this->wetnessEnabled->getBool();
    }

    void WaterVolumeComponent::setCategories(const Ogre::String& categories)
    {
        this->categories->setValue(categories);
        if (nullptr != this->gameObjectPtr && nullptr != AppStateManager::getSingletonPtr()->getGameObjectController())
        {
            this->categoryId = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(categories);
            this->candidateRefreshTimer = 0.0f;
        }
    }

    Ogre::String WaterVolumeComponent::getCategories(void) const
    {
        return this->categories->getString();
    }

    void WaterVolumeComponent::setWetRoughness(Ogre::Real wetRoughness)
    {
        this->wetRoughness->setValue(Ogre::Math::Clamp(wetRoughness, 0.0f, 1.0f));
    }

    Ogre::Real WaterVolumeComponent::getWetRoughness(void) const
    {
        return this->wetRoughness->getReal();
    }

    void WaterVolumeComponent::setWetClearCoat(Ogre::Real wetClearCoat)
    {
        this->wetClearCoat->setValue(Ogre::Math::Clamp(wetClearCoat, 0.0f, 1.0f));
    }

    Ogre::Real WaterVolumeComponent::getWetClearCoat(void) const
    {
        return this->wetClearCoat->getReal();
    }

    void WaterVolumeComponent::setWetDarkening(Ogre::Real wetDarkening)
    {
        this->wetDarkening->setValue(Ogre::Math::Clamp(wetDarkening, 0.0f, 1.0f));
    }

    Ogre::Real WaterVolumeComponent::getWetDarkening(void) const
    {
        return this->wetDarkening->getReal();
    }

    void WaterVolumeComponent::setDryTime(Ogre::Real dryTime)
    {
        this->dryTime->setValue(Ogre::Math::Clamp(dryTime, 0.1f, 120.0f));
    }

    Ogre::Real WaterVolumeComponent::getDryTime(void) const
    {
        return this->dryTime->getReal();
    }

    // Lua registration part

    WaterVolumeComponent* getWaterVolumeComponent(GameObject* gameObject)
    {
        return makeStrongPtr<WaterVolumeComponent>(gameObject->getComponent<WaterVolumeComponent>()).get();
    }

    WaterVolumeComponent* getWaterVolumeComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<WaterVolumeComponent>(gameObject->getComponentFromName<WaterVolumeComponent>(name)).get();
    }

    void WaterVolumeComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<WaterVolumeComponent, GameObjectComponent>("WaterVolumeComponent")
                .def("setActivated", &WaterVolumeComponent::setActivated)
                .def("isActivated", &WaterVolumeComponent::isActivated)
                .def("setIntensity", &WaterVolumeComponent::setIntensity)
                .def("getIntensity", &WaterVolumeComponent::getIntensity)
                .def("setWaterTint", &WaterVolumeComponent::setWaterTint)
                .def("getWaterTint", &WaterVolumeComponent::getWaterTint)
                .def("setDeepWaterTint", &WaterVolumeComponent::setDeepWaterTint)
                .def("getDeepWaterTint", &WaterVolumeComponent::getDeepWaterTint)
                .def("setFogDensity", &WaterVolumeComponent::setFogDensity)
                .def("getFogDensity", &WaterVolumeComponent::getFogDensity)
                .def("setDeepThickness", &WaterVolumeComponent::setDeepThickness)
                .def("getDeepThickness", &WaterVolumeComponent::getDeepThickness)
                .def("setAbsorption", &WaterVolumeComponent::setAbsorption)
                .def("getAbsorption", &WaterVolumeComponent::getAbsorption)
                .def("setDistortion", &WaterVolumeComponent::setDistortion)
                .def("getDistortion", &WaterVolumeComponent::getDistortion)
                .def("setCausticStrength", &WaterVolumeComponent::setCausticStrength)
                .def("getCausticStrength", &WaterVolumeComponent::getCausticStrength)
                .def("setSurfaceLineStrength", &WaterVolumeComponent::setSurfaceLineStrength)
                .def("getSurfaceLineStrength", &WaterVolumeComponent::getSurfaceLineStrength)
                .def("setFlowSpeed", &WaterVolumeComponent::setFlowSpeed)
                .def("getFlowSpeed", &WaterVolumeComponent::getFlowSpeed)
                .def("setWetness", &WaterVolumeComponent::setWetness)
                .def("getWetness", &WaterVolumeComponent::getWetness)
                .def("setCategories", &WaterVolumeComponent::setCategories)
                .def("getCategories", &WaterVolumeComponent::getCategories)
                .def("setWetRoughness", &WaterVolumeComponent::setWetRoughness)
                .def("getWetRoughness", &WaterVolumeComponent::getWetRoughness)
                .def("setWetClearCoat", &WaterVolumeComponent::setWetClearCoat)
                .def("getWetClearCoat", &WaterVolumeComponent::getWetClearCoat)
                .def("setWetDarkening", &WaterVolumeComponent::setWetDarkening)
                .def("getWetDarkening", &WaterVolumeComponent::getWetDarkening)
                .def("setDryTime", &WaterVolumeComponent::setDryTime)
                .def("getDryTime", &WaterVolumeComponent::getDryTime)
                .def("isGameObjectInside", &WaterVolumeComponent::isGameObjectInside)];

        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "class inherits GameObjectComponent", WaterVolumeComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setActivated(bool activated)", "Sets whether the water volume is active. While active, the mesh itself is invisible and only acts as the water region.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "bool isActivated()", "Gets whether the water volume is active.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setIntensity(float intensity)", "Per volume: sets the effect intensity (0 - 1) of this volume, e.g. to fade a draining pool out.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getIntensity()", "Gets the effect intensity of this volume.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setWaterTint(Vector3 colour)", "Shared by all water volumes: sets the fog colour for thin water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "Vector3 getWaterTint()", "Gets the fog colour for thin water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setDeepWaterTint(Vector3 colour)", "Shared by all water volumes: sets the fog colour for deep water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "Vector3 getDeepWaterTint()", "Gets the fog colour for deep water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setFogDensity(float density)", "Shared by all water volumes: sets the fog per meter of water (0 - 5).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getFogDensity()", "Gets the fog per meter of water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setDeepThickness(float meters)", "Shared by all water volumes: sets the water thickness at which the deep water tint is reached.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getDeepThickness()", "Gets the water thickness at which the deep water tint is reached.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setAbsorption(float absorption)", "Shared by all water volumes: sets the light absorption per meter (0 - 2).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getAbsorption()", "Gets the light absorption per meter.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setDistortion(float distortion)", "Shared by all water volumes: sets the wave distortion strength in screen UV units (0 - 0.05).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getDistortion()", "Gets the wave distortion strength.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setCausticStrength(float strength)", "Shared by all water volumes: sets the caustics brightness (0 - 2).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getCausticStrength()", "Gets the caustics brightness.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setSurfaceLineStrength(float strength)", "Shared by all water volumes: sets the waterline highlight brightness (0 - 2).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getSurfaceLineStrength()", "Gets the waterline highlight brightness.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setFlowSpeed(float speed)", "Per volume: sets the speed in m/s, with which the water falls down (0 = still water, up to 20 = waterfall).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getFlowSpeed()", "Gets the speed in m/s, with which the water falls down. 0 = still water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setWetness(bool wetness)", "Sets whether bodies in the volume get wet (requires DatablockPbsComponents on them).");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "bool getWetness()", "Gets whether bodies in the volume get wet.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setCategories(String categories)", "Sets the categories of the bodies, which get wet, e.g. 'All' or 'Player+Enemy'.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "String getCategories()", "Gets the categories of the bodies, which get wet.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setWetRoughness(float roughness)", "Sets the roughness of a soaking wet surface.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getWetRoughness()", "Gets the roughness of a soaking wet surface.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setWetClearCoat(float clearCoat)", "Sets the clear coat of a soaking wet surface.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getWetClearCoat()", "Gets the clear coat of a soaking wet surface.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setWetDarkening(float darkening)", "Sets how much darker a soaking wet surface gets.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getWetDarkening()", "Gets how much darker a soaking wet surface gets.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "void setDryTime(float seconds)", "Sets the seconds until a body is dry again after it left the water.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "float getDryTime()", "Gets the seconds until a body is dry again.");
        LuaScriptApi::getInstance()->addClassToCollection("WaterVolumeComponent", "bool isGameObjectInside(GameObject gameObject)", "Gets whether the given game object is inside this water volume right now.");

        gameObjectClass.def("getWaterVolumeComponentFromName", &getWaterVolumeComponentFromName);
        gameObjectClass.def("getWaterVolumeComponent", (WaterVolumeComponent * (*)(GameObject*)) & getWaterVolumeComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WaterVolumeComponent getWaterVolumeComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "WaterVolumeComponent getWaterVolumeComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castWaterVolumeComponent", &GameObjectController::cast<WaterVolumeComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "WaterVolumeComponent castWaterVolumeComponent(WaterVolumeComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool WaterVolumeComponent::canStaticAddComponent(GameObject* gameObject)
    {
        auto waterVolumeCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<WaterVolumeComponent>());
        if (nullptr == waterVolumeCompPtr)
        {
            return true;
        }

        return false;
    }

}; // namespace end
