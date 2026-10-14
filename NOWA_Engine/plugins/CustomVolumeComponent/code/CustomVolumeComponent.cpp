#include "NOWAPrecompiled.h"
#include "CustomVolumeComponent.h"
#include "gameobject/GameObjectFactory.h"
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

    CustomVolumeComponent::CustomVolumeComponent() :
        GameObjectComponent(),
        name("CustomVolumeComponent"),
        oldRenderQueueIndex(0),
        oldCastShadows(true),
        hasOldRenderQueueIndex(false),
        customVolumeDatablock(nullptr),
        activated(new Variant(CustomVolumeComponent::AttrActivated(), true, this->attributes)),
        intensity(new Variant(CustomVolumeComponent::AttrIntensity(), 1.0f, this->attributes)),
        pulse(new Variant(CustomVolumeComponent::AttrPulse(), 0.0f, this->attributes)),
        pulseRelease(new Variant(CustomVolumeComponent::AttrPulseRelease(), 4.0f, this->attributes)),
        ripple(new Variant(CustomVolumeComponent::AttrRipple(), 0.0f, this->attributes)),
        colour(new Variant(CustomVolumeComponent::AttrColour(), Ogre::Vector3(0.3f, 0.75f, 1.0f), this->attributes)),
        tintStrength(new Variant(CustomVolumeComponent::AttrTintStrength(), 0.35f, this->attributes)),
        distortion(new Variant(CustomVolumeComponent::AttrDistortion(), 0.004f, this->attributes)),
        waveFrequency(new Variant(CustomVolumeComponent::AttrWaveFrequency(), 40.0f, this->attributes)),
        waveSpeed(new Variant(CustomVolumeComponent::AttrWaveSpeed(), 2.0f, this->attributes)),
        rimGlow(new Variant(CustomVolumeComponent::AttrRimGlow(), 1.0f, this->attributes)),
        rimWidth(new Variant(CustomVolumeComponent::AttrRimWidth(), 0.006f, this->attributes)),
        rimWobble(new Variant(CustomVolumeComponent::AttrRimWobble(), 0.008f, this->attributes)),
        pulseScale(new Variant(CustomVolumeComponent::AttrPulseScale(), 2.0f, this->attributes))
    {
        this->activated->setDescription("Activates the custom volume. While active, the mesh itself is invisible and only acts as the effect region.");

        this->intensity->setDescription("Per volume: scales tint, distortion, rim and glow of THIS volume (0 = no effect).");
        this->intensity->setConstraints(0.0f, 1.0f);

        this->pulse->setDescription("Per volume: amplifies distortion, rim and glow by 'Pulse Scale'. Meant to be driven at runtime, e.g. kick(bassIntensity) from lua.");
        this->pulse->setConstraints(0.0f, 1.0f);

        this->pulseRelease->setDescription("Per volume: how fast the pulse falls back to 0, in pulse units per second (0 = never, lua controls the pulse completely).");
        this->pulseRelease->setConstraints(0.0f, 100.0f);

        this->ripple->setDescription("Per volume: lets the border of the volume swing with the waves, amplified by 'Rim Wobble', and brightens the rim. "
                                     "Meant to be driven at runtime by a second part of the spectrum, e.g. kickRipple(midrangeIntensity) from lua. Falls back with 'Pulse Release' too.");
        this->ripple->setConstraints(0.0f, 1.0f);

        this->colour->setDescription("Shared by all custom volumes: colour of the tint, the rim and the glow.");
        this->colour->addUserData(GameObject::AttrActionColorDialog());

        this->tintStrength->setDescription("Shared by all custom volumes: how strong everything inside the volume is tinted by 'Colour' (0 - 1).");
        this->tintStrength->setConstraints(0.0f, 1.0f);

        this->distortion->setDescription("Shared by all custom volumes: wave distortion strength in screen UV units.");
        this->distortion->setConstraints(0.0f, 0.05f);

        this->waveFrequency->setDescription("Shared by all custom volumes: number of waves across the screen.");
        this->waveFrequency->setConstraints(0.0f, 200.0f);

        this->waveSpeed->setDescription("Shared by all custom volumes: speed of the waves.");
        this->waveSpeed->setConstraints(0.0f, 20.0f);

        this->rimGlow->setDescription("Shared by all custom volumes: brightness of the glowing rim along the border of the volume.");
        this->rimGlow->setConstraints(0.0f, 10.0f);

        this->rimWidth->setDescription("Shared by all custom volumes: width of the glowing rim in screen UV units.");
        this->rimWidth->setConstraints(0.0f, 0.05f);

        this->rimWobble->setDescription("Shared by all custom volumes: how far the border of the volume swings at a full 'Ripple', in screen UV units.");
        this->rimWobble->setConstraints(0.0f, 0.05f);

        this->pulseScale->setDescription("Shared by all custom volumes: how much a full pulse amplifies distortion, rim and glow (e.g. 2 = three times as strong).");
        this->pulseScale->setConstraints(0.0f, 10.0f);
    }

    CustomVolumeComponent::~CustomVolumeComponent(void)
    {
    }

    void CustomVolumeComponent::initialise()
    {
    }

    const Ogre::String& CustomVolumeComponent::getName() const
    {
        return this->name;
    }

    void CustomVolumeComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<CustomVolumeComponent>(CustomVolumeComponent::getStaticClassId(), CustomVolumeComponent::getStaticClassName());
    }

    void CustomVolumeComponent::shutdown()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void CustomVolumeComponent::uninstall()
    {
        // Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
    }

    void CustomVolumeComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool CustomVolumeComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrActivated())
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrIntensity())
        {
            this->intensity->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrPulse())
        {
            this->pulse->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrPulseRelease())
        {
            this->pulseRelease->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 4.0f), 0.0f, 100.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrRipple())
        {
            this->ripple->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.0f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrColour())
        {
            this->colour->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrTintStrength())
        {
            this->tintStrength->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.35f), 0.0f, 1.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrDistortion())
        {
            this->distortion->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.004f), 0.0f, 0.05f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrWaveFrequency())
        {
            this->waveFrequency->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 40.0f), 0.0f, 200.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrWaveSpeed())
        {
            this->waveSpeed->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 2.0f), 0.0f, 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrRimGlow())
        {
            this->rimGlow->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 1.0f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrRimWidth())
        {
            this->rimWidth->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.006f), 0.0f, 0.05f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrRimWobble())
        {
            this->rimWobble->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 0.008f), 0.0f, 0.05f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == CustomVolumeComponent::AttrPulseScale())
        {
            this->pulseScale->setValue(Ogre::Math::Clamp(XMLConverter::getAttribReal(propertyElement, "data", 2.0f), 0.0f, 10.0f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr CustomVolumeComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CustomVolumeComponentPtr clonedCompPtr(boost::make_shared<CustomVolumeComponent>());

        // Plain value copies without side effects - the volume itself is created on connect()/setActivated(), like WaterVolumeComponent
        clonedCompPtr->activated->setValue(this->activated->getBool());
        clonedCompPtr->intensity->setValue(this->intensity->getReal());
        clonedCompPtr->pulse->setValue(this->pulse->getReal());
        clonedCompPtr->pulseRelease->setValue(this->pulseRelease->getReal());
        clonedCompPtr->ripple->setValue(this->ripple->getReal());
        clonedCompPtr->colour->setValue(this->colour->getVector3());
        clonedCompPtr->tintStrength->setValue(this->tintStrength->getReal());
        clonedCompPtr->distortion->setValue(this->distortion->getReal());
        clonedCompPtr->waveFrequency->setValue(this->waveFrequency->getReal());
        clonedCompPtr->waveSpeed->setValue(this->waveSpeed->getReal());
        clonedCompPtr->rimGlow->setValue(this->rimGlow->getReal());
        clonedCompPtr->rimWidth->setValue(this->rimWidth->getReal());
        clonedCompPtr->rimWobble->setValue(this->rimWobble->getReal());
        clonedCompPtr->pulseScale->setValue(this->pulseScale->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool CustomVolumeComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CustomVolumeComponent] Init component for game object: " + this->gameObjectPtr->getName());

        // For now it will only work for main camera (same as WaterVolumeComponent)
        auto mainCameraGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(GameObjectController::MAIN_CAMERA_ID);
        if (nullptr != mainCameraGameObject)
        {
            auto workspaceBaseCompPtr = NOWA::makeStrongPtr(mainCameraGameObject->getComponent<WorkspaceBaseComponent>());
            if (nullptr != workspaceBaseCompPtr)
            {
                // Rebuilds the workspace once if not yet active; saved with the scene afterwards, so later loads build it directly
                if (false == workspaceBaseCompPtr->getUseCustomVolume())
                {
                    workspaceBaseCompPtr->setUseCustomVolume(true);
                }
            }
        }

        return true;
    }

    bool CustomVolumeComponent::connect(void)
    {
        this->setActivated(this->activated->getBool());

        return true;
    }

    bool CustomVolumeComponent::disconnect(void)
    {
        this->destroyCustomVolume();
        return true;
    }

    bool CustomVolumeComponent::onCloned(void)
    {

        return true;
    }

    void CustomVolumeComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->destroyCustomVolume();
    }

    Ogre::String CustomVolumeComponent::getUpdateClosureId(void) const
    {
        return this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
    }

    void CustomVolumeComponent::createCustomVolume(void)
    {
        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        const LookParameters lookParameters = this->getLookParameters();

        GraphicsModule::getInstance()->enqueueAndWait(
            [this, lookParameters]()
            {
                if (NOWA::ITEM != this->gameObjectPtr->getType())
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CustomVolumeComponent] Game object is not an item (mesh), custom volume cannot be created: " + this->gameObjectPtr->getName());
                    return;
                }

                Ogre::Item* item = this->gameObjectPtr->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr == item)
                {
                    return;
                }

                // Store the item's original state once (guarded by its own flag, so a second activation or a reused datablock
                // never overwrites it with the custom volume state) - restored in destroyCustomVolume()
                if (false == this->hasOldRenderQueueIndex)
                {
                    auto datablockNames = this->gameObjectPtr->getDatablockNames();
                    if (false == datablockNames.empty())
                    {
                        this->oldDatablockName = datablockNames[0];
                    }
                    this->oldRenderQueueIndex = this->gameObjectPtr->getRenderQueueIndex();
                    this->oldCastShadows = item->getCastShadows();
                    this->hasOldRenderQueueIndex = true;
                }

                if (nullptr == this->customVolumeDatablock)
                {
                    Ogre::HlmsManager* hlmsManager = Ogre::Root::getSingletonPtr()->getHlmsManager();
                    assert(dynamic_cast<Ogre::HlmsUnlit*>(hlmsManager->getHlms(Ogre::HLMS_UNLIT)));
                    Ogre::HlmsUnlit* hlmsUnlit = static_cast<Ogre::HlmsUnlit*>(hlmsManager->getHlms(Ogre::HLMS_UNLIT));

                    const Ogre::String datablockName = "CustomVolumeMaterial_" + Ogre::StringConverter::toString(this->gameObjectPtr->getId());

                    // May still exist if an earlier destroy could not delete it (still linked at that time) - reuse it then
                    Ogre::HlmsDatablock* existingDatablock = hlmsUnlit->getDatablock(datablockName);
                    if (nullptr != existingDatablock)
                    {
                        this->customVolumeDatablock = static_cast<Ogre::HlmsUnlitDatablock*>(existingDatablock);
                    }
                    else
                    {
                        // Data is written into rt_customVolume, so it must arrive EXACTLY as computed:
                        // - no blending (default blendblock = replace)
                        // - depth check on (occluded by scene geometry in front of the volume), no depth write
                        // - no culling, so the mask also exists when the camera is inside the volume
                        Ogre::HlmsMacroblock macroblock;
                        macroblock.mDepthCheck = true;
                        macroblock.mDepthWrite = false;
                        macroblock.mCullMode = Ogre::CULL_NONE;

                        Ogre::HlmsBlendblock blendblock;

                        this->customVolumeDatablock = static_cast<Ogre::HlmsUnlitDatablock*>(hlmsUnlit->createDatablock(datablockName, datablockName, macroblock, blendblock, Ogre::HlmsParamVec()));
                    }

                    this->customVolumeDatablock->setUseColour(true);
                    // R = 0 until the update closure ran once
                    this->customVolumeDatablock->setColour(Ogre::ColourValue(0.0f, 0.0f, 0.0f, 0.0f));
                }

                item->setDatablock(this->customVolumeDatablock);
                // Rendered only into rt_customVolume, excluded from the main scene passes (see WorkspaceBaseComponent::splitScenePassAroundEffectQueues)
                this->gameObjectPtr->setRenderQueueIndex(WorkspaceBaseComponent::CUSTOM_VOLUME_RENDER_QUEUE);
                // Shadow caster passes are not limited by the main pass render queue ranges - without this the invisible mesh would still cast a shadow
                item->setCastShadows(false);

                // Already on the render thread - call the internal variant directly, no nested dispatch
                CustomVolumeComponent::applyLookParametersInternal(lookParameters);
            },
            "CustomVolumeComponent::createCustomVolume");
    }

    void CustomVolumeComponent::destroyCustomVolume(void)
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
                    // Set back the original datablock FIRST - this unlinks the item from the custom volume datablock,
                    // which must not be destroyed while still linked (crashes inside ~HlmsDatablock())
                    item->setDatablock(this->oldDatablockName);
                }

                if (nullptr != this->customVolumeDatablock)
                {
                    // Only destroy if the datablock is not used else where
                    if (true == this->customVolumeDatablock->getLinkedRenderables().empty())
                    {
                        this->customVolumeDatablock->getCreator()->destroyDatablock(this->customVolumeDatablock->getName());
                        this->customVolumeDatablock = nullptr;
                    }
                }
            },
            "CustomVolumeComponent::destroyCustomVolume");
    }

    CustomVolumeComponent::LookParameters CustomVolumeComponent::getLookParameters(void) const
    {
        LookParameters lookParameters;
        lookParameters.colour = this->colour->getVector3();
        lookParameters.tintStrength = this->tintStrength->getReal();
        lookParameters.distortion = this->distortion->getReal();
        lookParameters.waveFrequency = this->waveFrequency->getReal();
        lookParameters.waveSpeed = this->waveSpeed->getReal();
        lookParameters.rimGlow = this->rimGlow->getReal();
        lookParameters.rimWidth = this->rimWidth->getReal();
        lookParameters.rimWobble = this->rimWobble->getReal();
        lookParameters.pulseScale = this->pulseScale->getReal();
        return lookParameters;
    }

    void CustomVolumeComponent::applyLookParametersInternal(const LookParameters& lookParameters)
    {
        // RUNS ON RENDER THREAD
        Ogre::MaterialPtr materialCustomVolume = std::static_pointer_cast<Ogre::Material>(Ogre::MaterialManager::getSingleton().load("CustomVolume/Quad", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME));
        if (true == materialCustomVolume.isNull())
        {
            return;
        }

        Ogre::Pass* pass = materialCustomVolume->getTechnique(0)->getPass(0);
        Ogre::GpuProgramParametersSharedPtr psParams = pass->getFragmentProgramParameters();

        psParams->setNamedConstant("volumeColour", lookParameters.colour);
        psParams->setNamedConstant("tintStrength", lookParameters.tintStrength);
        psParams->setNamedConstant("distortion", lookParameters.distortion);
        psParams->setNamedConstant("waveFrequency", lookParameters.waveFrequency);
        psParams->setNamedConstant("waveSpeed", lookParameters.waveSpeed);
        psParams->setNamedConstant("rimGlow", lookParameters.rimGlow);
        psParams->setNamedConstant("rimWidth", lookParameters.rimWidth);
        psParams->setNamedConstant("rimWobble", lookParameters.rimWobble);
        psParams->setNamedConstant("pulseScale", lookParameters.pulseScale);
    }

    void CustomVolumeComponent::applyLookParameters(void)
    {
        // Snapshot of the values on the logic thread, so the render command never reads a Variant
        const LookParameters lookParameters = this->getLookParameters();

        GraphicsModule::getInstance()->enqueue(
            [lookParameters]()
            {
                CustomVolumeComponent::applyLookParametersInternal(lookParameters);
            },
            "CustomVolumeComponent::applyLookParameters");
    }

    void CustomVolumeComponent::update(Ogre::Real dt, bool notSimulating)
    {
        // Also runs in the editor (notSimulating), so an activated volume shows correctly there too
        if (false == this->activated->getBool())
        {
            return;
        }

        // The pulse falls back on its own, so lua only needs to feed the peaks. Not in the editor, there the attribute value is shown as it is.
        if (false == notSimulating)
        {
            const Ogre::Real currentPulse = this->pulse->getReal();
            const Ogre::Real release = this->pulseRelease->getReal();
            if (currentPulse > 0.0f && release > 0.0f)
            {
                this->pulse->setValue(std::max(0.0f, currentPulse - release * dt));
            }
            const Ogre::Real currentRipple = this->ripple->getReal();
            if (currentRipple > 0.0f && release > 0.0f)
            {
                this->ripple->setValue(std::max(0.0f, currentRipple - release * dt));
            }
        }

        // R = mask + pulse, G = intensity, B = ripple, see class comment
        const Ogre::ColourValue packed(0.2f + 0.8f * Ogre::Math::Clamp(this->pulse->getReal(), 0.0f, 1.0f), Ogre::Math::Clamp(this->intensity->getReal(), 0.0f, 1.0f), Ogre::Math::Clamp(this->ripple->getReal(), 0.0f, 1.0f), 0.0f);

        auto closureFunction = [this, packed](Ogre::Real renderDt)
        {
            if (nullptr != this->customVolumeDatablock)
            {
                this->customVolumeDatablock->setColour(packed);
            }
        };
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(this->getUpdateClosureId(), closureFunction, false);
    }

    void CustomVolumeComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (CustomVolumeComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (CustomVolumeComponent::AttrIntensity() == attribute->getName())
        {
            this->setIntensity(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrPulse() == attribute->getName())
        {
            this->setPulse(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrPulseRelease() == attribute->getName())
        {
            this->setPulseRelease(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrRipple() == attribute->getName())
        {
            this->setRipple(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrColour() == attribute->getName())
        {
            this->setColour(attribute->getVector3());
        }
        else if (CustomVolumeComponent::AttrTintStrength() == attribute->getName())
        {
            this->setTintStrength(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrDistortion() == attribute->getName())
        {
            this->setDistortion(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrWaveFrequency() == attribute->getName())
        {
            this->setWaveFrequency(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrWaveSpeed() == attribute->getName())
        {
            this->setWaveSpeed(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrRimGlow() == attribute->getName())
        {
            this->setRimGlow(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrRimWidth() == attribute->getName())
        {
            this->setRimWidth(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrRimWobble() == attribute->getName())
        {
            this->setRimWobble(attribute->getReal());
        }
        else if (CustomVolumeComponent::AttrPulseScale() == attribute->getName())
        {
            this->setPulseScale(attribute->getReal());
        }
    }

    void CustomVolumeComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrActivated().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrIntensity().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->intensity->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrPulse().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pulse->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrPulseRelease().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pulseRelease->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrRipple().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->ripple->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrColour().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->colour->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrTintStrength().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->tintStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrDistortion().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distortion->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrWaveFrequency().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveFrequency->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrWaveSpeed().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waveSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrRimGlow().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rimGlow->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrRimWidth().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rimWidth->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrRimWobble().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rimWobble->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(CustomVolumeComponent::AttrPulseScale().c_str())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pulseScale->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CustomVolumeComponent::getClassName(void) const
    {
        return "CustomVolumeComponent";
    }

    Ogre::String CustomVolumeComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void CustomVolumeComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (true == activated)
        {
            this->createCustomVolume();
        }
        else
        {
            this->destroyCustomVolume();
        }
    }

    bool CustomVolumeComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void CustomVolumeComponent::setIntensity(Ogre::Real intensity)
    {
        // Per volume - picked up by the next update() closure, no shader parameter involved
        this->intensity->setValue(Ogre::Math::Clamp(intensity, 0.0f, 1.0f));
    }

    Ogre::Real CustomVolumeComponent::getIntensity(void) const
    {
        return this->intensity->getReal();
    }

    void CustomVolumeComponent::setPulse(Ogre::Real pulse)
    {
        // Per volume - picked up by the next update() closure
        this->pulse->setValue(Ogre::Math::Clamp(pulse, 0.0f, 1.0f));
    }

    Ogre::Real CustomVolumeComponent::getPulse(void) const
    {
        return this->pulse->getReal();
    }

    void CustomVolumeComponent::kick(Ogre::Real pulse)
    {
        const Ogre::Real clampedPulse = Ogre::Math::Clamp(pulse, 0.0f, 1.0f);
        if (clampedPulse > this->pulse->getReal())
        {
            this->pulse->setValue(clampedPulse);
        }
    }

    void CustomVolumeComponent::setPulseRelease(Ogre::Real pulseRelease)
    {
        this->pulseRelease->setValue(Ogre::Math::Clamp(pulseRelease, 0.0f, 100.0f));
    }

    Ogre::Real CustomVolumeComponent::getPulseRelease(void) const
    {
        return this->pulseRelease->getReal();
    }

    void CustomVolumeComponent::setRipple(Ogre::Real ripple)
    {
        // Per volume - picked up by the next update() closure
        this->ripple->setValue(Ogre::Math::Clamp(ripple, 0.0f, 1.0f));
    }

    Ogre::Real CustomVolumeComponent::getRipple(void) const
    {
        return this->ripple->getReal();
    }

    void CustomVolumeComponent::kickRipple(Ogre::Real ripple)
    {
        const Ogre::Real clampedRipple = Ogre::Math::Clamp(ripple, 0.0f, 1.0f);
        if (clampedRipple > this->ripple->getReal())
        {
            this->ripple->setValue(clampedRipple);
        }
    }

    void CustomVolumeComponent::setColour(const Ogre::Vector3& colour)
    {
        this->colour->setValue(colour);
        this->applyLookParameters();
    }

    Ogre::Vector3 CustomVolumeComponent::getColour(void) const
    {
        return this->colour->getVector3();
    }

    void CustomVolumeComponent::setTintStrength(Ogre::Real tintStrength)
    {
        this->tintStrength->setValue(Ogre::Math::Clamp(tintStrength, 0.0f, 1.0f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getTintStrength(void) const
    {
        return this->tintStrength->getReal();
    }

    void CustomVolumeComponent::setDistortion(Ogre::Real distortion)
    {
        this->distortion->setValue(Ogre::Math::Clamp(distortion, 0.0f, 0.05f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getDistortion(void) const
    {
        return this->distortion->getReal();
    }

    void CustomVolumeComponent::setWaveFrequency(Ogre::Real waveFrequency)
    {
        this->waveFrequency->setValue(Ogre::Math::Clamp(waveFrequency, 0.0f, 200.0f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getWaveFrequency(void) const
    {
        return this->waveFrequency->getReal();
    }

    void CustomVolumeComponent::setWaveSpeed(Ogre::Real waveSpeed)
    {
        this->waveSpeed->setValue(Ogre::Math::Clamp(waveSpeed, 0.0f, 20.0f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getWaveSpeed(void) const
    {
        return this->waveSpeed->getReal();
    }

    void CustomVolumeComponent::setRimGlow(Ogre::Real rimGlow)
    {
        this->rimGlow->setValue(Ogre::Math::Clamp(rimGlow, 0.0f, 10.0f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getRimGlow(void) const
    {
        return this->rimGlow->getReal();
    }

    void CustomVolumeComponent::setRimWidth(Ogre::Real rimWidth)
    {
        this->rimWidth->setValue(Ogre::Math::Clamp(rimWidth, 0.0f, 0.05f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getRimWidth(void) const
    {
        return this->rimWidth->getReal();
    }

    void CustomVolumeComponent::setRimWobble(Ogre::Real rimWobble)
    {
        this->rimWobble->setValue(Ogre::Math::Clamp(rimWobble, 0.0f, 0.05f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getRimWobble(void) const
    {
        return this->rimWobble->getReal();
    }

    void CustomVolumeComponent::setPulseScale(Ogre::Real pulseScale)
    {
        this->pulseScale->setValue(Ogre::Math::Clamp(pulseScale, 0.0f, 10.0f));
        this->applyLookParameters();
    }

    Ogre::Real CustomVolumeComponent::getPulseScale(void) const
    {
        return this->pulseScale->getReal();
    }

    // Lua registration part

    CustomVolumeComponent* getCustomVolumeComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CustomVolumeComponent>(gameObject->getComponent<CustomVolumeComponent>()).get();
    }

    CustomVolumeComponent* getCustomVolumeComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CustomVolumeComponent>(gameObject->getComponentFromName<CustomVolumeComponent>(name)).get();
    }

    void CustomVolumeComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<CustomVolumeComponent, GameObjectComponent>("CustomVolumeComponent")
                .def("setActivated", &CustomVolumeComponent::setActivated)
                .def("isActivated", &CustomVolumeComponent::isActivated)
                .def("setIntensity", &CustomVolumeComponent::setIntensity)
                .def("getIntensity", &CustomVolumeComponent::getIntensity)
                .def("setPulse", &CustomVolumeComponent::setPulse)
                .def("getPulse", &CustomVolumeComponent::getPulse)
                .def("kick", &CustomVolumeComponent::kick)
                .def("setPulseRelease", &CustomVolumeComponent::setPulseRelease)
                .def("getPulseRelease", &CustomVolumeComponent::getPulseRelease)
                .def("setRipple", &CustomVolumeComponent::setRipple)
                .def("getRipple", &CustomVolumeComponent::getRipple)
                .def("kickRipple", &CustomVolumeComponent::kickRipple)
                .def("setColour", &CustomVolumeComponent::setColour)
                .def("getColour", &CustomVolumeComponent::getColour)
                .def("setTintStrength", &CustomVolumeComponent::setTintStrength)
                .def("getTintStrength", &CustomVolumeComponent::getTintStrength)
                .def("setDistortion", &CustomVolumeComponent::setDistortion)
                .def("getDistortion", &CustomVolumeComponent::getDistortion)
                .def("setWaveFrequency", &CustomVolumeComponent::setWaveFrequency)
                .def("getWaveFrequency", &CustomVolumeComponent::getWaveFrequency)
                .def("setWaveSpeed", &CustomVolumeComponent::setWaveSpeed)
                .def("getWaveSpeed", &CustomVolumeComponent::getWaveSpeed)
                .def("setRimGlow", &CustomVolumeComponent::setRimGlow)
                .def("getRimGlow", &CustomVolumeComponent::getRimGlow)
                .def("setRimWidth", &CustomVolumeComponent::setRimWidth)
                .def("getRimWidth", &CustomVolumeComponent::getRimWidth)
                .def("setRimWobble", &CustomVolumeComponent::setRimWobble)
                .def("getRimWobble", &CustomVolumeComponent::getRimWobble)
                .def("setPulseScale", &CustomVolumeComponent::setPulseScale)
                .def("getPulseScale", &CustomVolumeComponent::getPulseScale)];

        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "class inherits GameObjectComponent", CustomVolumeComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setActivated(bool activated)", "Sets whether the custom volume is active. While active, the mesh itself is invisible and only acts as the effect region.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "bool isActivated()", "Gets whether the custom volume is active.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setIntensity(float intensity)", "Per volume: sets the effect intensity (0 - 1) of this volume, e.g. to fade it in or out.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getIntensity()", "Gets the effect intensity of this volume.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setPulse(float pulse)", "Per volume: sets the pulse (0 - 1), which amplifies distortion, rim and glow by 'Pulse Scale'.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getPulse()", "Gets the current pulse of this volume.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void kick(float pulse)",
            "Per volume: raises the pulse to the given value (0 - 1), but never lowers it. Meant for beats, e.g. kick(sound:getSpectrumAreaIntensity(SpectrumArea.KICK_DRUM)). 'Pulse Release' lets it fall back in between.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setPulseRelease(float release)", "Per volume: how fast the pulse falls back to 0, in pulse units per second (0 = never).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getPulseRelease()", "Gets how fast the pulse falls back to 0.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setRipple(float ripple)", "Per volume: sets the ripple (0 - 1), which lets the border of the volume swing by 'Rim Wobble' and brightens the rim.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getRipple()", "Gets the current ripple of this volume.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void kickRipple(float ripple)",
            "Per volume: raises the ripple to the given value (0 - 1), but never lowers it. Meant for a second part of the spectrum, e.g. kickRipple(sound:getSpectrumAreaIntensity(SpectrumArea.SNARE_DRUM)). 'Pulse Release' lets it fall back in "
            "between.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setColour(Vector3 colour)", "Shared by all custom volumes: sets the colour of the tint, the rim and the glow.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "Vector3 getColour()", "Gets the colour of the tint, the rim and the glow.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setTintStrength(float strength)", "Shared by all custom volumes: sets how strong everything inside is tinted (0 - 1).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getTintStrength()", "Gets how strong everything inside is tinted.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setDistortion(float distortion)", "Shared by all custom volumes: sets the wave distortion strength in screen UV units (0 - 0.05).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getDistortion()", "Gets the wave distortion strength.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setWaveFrequency(float frequency)", "Shared by all custom volumes: sets the number of waves across the screen (0 - 200).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getWaveFrequency()", "Gets the number of waves across the screen.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setWaveSpeed(float speed)", "Shared by all custom volumes: sets the speed of the waves (0 - 20).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getWaveSpeed()", "Gets the speed of the waves.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setRimGlow(float glow)", "Shared by all custom volumes: sets the brightness of the glowing rim (0 - 10).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getRimGlow()", "Gets the brightness of the glowing rim.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setRimWidth(float width)", "Shared by all custom volumes: sets the width of the glowing rim in screen UV units (0 - 0.05).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getRimWidth()", "Gets the width of the glowing rim.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setRimWobble(float wobble)", "Shared by all custom volumes: sets how far the border swings at a full ripple, in screen UV units (0 - 0.05).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getRimWobble()", "Gets how far the border swings at a full ripple.");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "void setPulseScale(float scale)", "Shared by all custom volumes: sets how much a full pulse amplifies distortion, rim and glow (0 - 10).");
        LuaScriptApi::getInstance()->addClassToCollection("CustomVolumeComponent", "float getPulseScale()", "Gets how much a full pulse amplifies distortion, rim and glow.");

        gameObjectClass.def("getCustomVolumeComponentFromName", &getCustomVolumeComponentFromName);
        gameObjectClass.def("getCustomVolumeComponent", (CustomVolumeComponent * (*)(GameObject*)) & getCustomVolumeComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CustomVolumeComponent getCustomVolumeComponent()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CustomVolumeComponent getCustomVolumeComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castCustomVolumeComponent", &GameObjectController::cast<CustomVolumeComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CustomVolumeComponent castCustomVolumeComponent(CustomVolumeComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool CustomVolumeComponent::canStaticAddComponent(GameObject* gameObject)
    {
        auto customVolumeCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<CustomVolumeComponent>());
        if (nullptr == customVolumeCompPtr)
        {
            return true;
        }

        return false;
    }

}; // namespace end
