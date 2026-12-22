#include "NOWAPrecompiled.h"
#include "CompositorEffectComponents.h"
#include "CameraComponent.h"
#include "LightDirectionalComponent.h"
#include "LightPointComponent.h"
#include "WorkspaceComponents.h"
#include "main/AppStateManager.h"
#include "main/Events.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    CompositorEffectBaseComponent::CompositorEffectBaseComponent() :
        GameObjectComponent(),
        effectName("None"),
        workspaceBaseComponent(nullptr),
        camera(nullptr),
        activated(new Variant(CompositorEffectBaseComponent::AttrActivated(), true, this->attributes)),
        workspaceGameObjectId(new Variant(CompositorEffectBaseComponent::AttrWorkspaceGameObjectId(), static_cast<unsigned long>(GameObjectController::MAIN_CAMERA_ID), this->attributes, true))
    {
        this->activated->setDescription("Activates the effect.");
        // "Bloom, Glass, Old TV, B&W, Embossed, Sharpen Edges, Invert, Posterize, Laplace, Tiling, Old Movie, Radial Blur, ASCII, Halftone, Night Vision, Dither "
    }

    CompositorEffectBaseComponent::~CompositorEffectBaseComponent()
    {
    }

    bool CompositorEffectBaseComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &CompositorEffectBaseComponent::handleWorkspaceComponentDeleted), EventDataDeleteWorkspaceComponent::getStaticEventType());

        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->setActivated(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WorkspaceGameObjectId")
        {
            this->workspaceGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool CompositorEffectBaseComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectBaseComponent] Init compositor effect base component for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    void CompositorEffectBaseComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &CompositorEffectBaseComponent::handleWorkspaceComponentDeleted), EventDataDeleteWorkspaceComponent::getStaticEventType());
    }

    bool CompositorEffectBaseComponent::connect(void)
    {
        GameObjectComponent::connect();

        return true;
    }

    bool CompositorEffectBaseComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->camera = nullptr;

        return true;
    }

    void CompositorEffectBaseComponent::update(Ogre::Real dt, bool notSimulating)
    {
    }

    void CompositorEffectBaseComponent::actualizeValue(Variant* attribute)
    {
        if (CompositorEffectBaseComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (CompositorEffectBaseComponent::AttrWorkspaceGameObjectId() == attribute->getName())
        {
            this->setWorkspaceGameObjectId(attribute->getULong());
        }
    }

    void CompositorEffectBaseComponent::handleWorkspaceComponentDeleted(NOWA::EventDataPtr eventData)
    {
        boost::shared_ptr<EventDataDeleteWorkspaceComponent> castEventData = boost::static_pointer_cast<EventDataDeleteWorkspaceComponent>(eventData);

        if (false == NOWA::AppStateManager::getSingletonPtr()->isSafeToDispatchEvents())
        {
            return;
        }

        // Found the game object
        if (this->workspaceGameObjectId->getULong() == castEventData->getGameObjectId())
        {
            this->workspaceBaseComponent = nullptr;
        }
    }

    void CompositorEffectBaseComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "Component" + this->getClassName())));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->getClassName())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WorkspaceGameObjectId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->workspaceGameObjectId->getULong())));
        propertiesXML->append_node(propertyXML);
    }

    void CompositorEffectBaseComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);

        GameObjectPtr workspaceGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->workspaceGameObjectId->getULong());
        if (nullptr != workspaceGameObjectPtr)
        {
            auto workspaceCompPtr = NOWA::makeStrongPtr(workspaceGameObjectPtr->getComponent<WorkspaceBaseComponent>());
            if (nullptr != workspaceCompPtr)
            {
                workspaceCompPtr->enableEffect(this->effectName, activated);
            }
        }
    }

    Ogre::String CompositorEffectBaseComponent::getClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    Ogre::String CompositorEffectBaseComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    bool CompositorEffectBaseComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void CompositorEffectBaseComponent::setWorkspaceGameObjectId(unsigned long workspaceGameObjectId)
    {
        this->workspaceGameObjectId->setValue(workspaceGameObjectId);
    }

    unsigned long CompositorEffectBaseComponent::getWorkspaceGameObjectId(void) const
    {
        return this->workspaceGameObjectId->getULong();
    }

    void CompositorEffectBaseComponent::enableEffect(const Ogre::String& effectName, bool enabled)
    {
        GameObjectPtr workspaceGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->workspaceGameObjectId->getULong());
        if (nullptr == workspaceGameObjectPtr)
        {
            Ogre::String message = "[CompositorEffectBaseComponent] Could not get game object with workspace component Affected game object: " + this->gameObjectPtr->getName();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);

            boost::shared_ptr<EventDataFeedback> eventDataFeedback(new EventDataFeedback(false, message));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataFeedback);
            return;
        }

        auto cameraCompPtr = NOWA::makeStrongPtr(workspaceGameObjectPtr->getComponent<CameraComponent>());
        if (nullptr != cameraCompPtr)
        {
            // If camera is not activated, this compositor effect should not be played
            if (false == cameraCompPtr->isActivated() && false == AppStateManager::getSingletonPtr()->getWorkspaceModule()->getSplitScreenScenarioActive())
            {
                return;
            }
            this->camera = cameraCompPtr->getCamera();
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectBaseComponent] Could not get prior CameraComponent! Affected game object: " + this->gameObjectPtr->getName());
            return;
        }

        auto workspaceBaseCompPtr = NOWA::makeStrongPtr(workspaceGameObjectPtr->getComponent<WorkspaceBaseComponent>());
        if (nullptr != workspaceBaseCompPtr)
        {
            this->workspaceBaseComponent = workspaceBaseCompPtr.get();
        }
        else
        {
            Ogre::String message = "[CompositorEffectBaseComponent] Could not get a workspace base component! Affected game object: " + this->gameObjectPtr->getName();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, message);

            boost::shared_ptr<EventDataFeedback> eventDataFeedback(new EventDataFeedback(false, message));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataFeedback);
            return;
        }

        if ("none" == effectName || nullptr == this->workspaceBaseComponent || nullptr == this->workspaceBaseComponent->getWorkspace())
        {
            return;
        }

        // Disable/Enable the node (it was already instantiated in setupCompositor())
        Ogre::CompositorNode* node = this->workspaceBaseComponent->getWorkspace()->findNode(effectName);
        if (nullptr != node)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, node, enabled]()
            {
                node->setEnabled(enabled);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectBaseComponent::enableEffect");
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[WorkspaceModule] Could not find effect: " + effectName);
            throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "[WorkspaceModule] Could not find effect: " + effectName, "NOWA");
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectBloomComponent::CompositorEffectBloomComponent() :
        CompositorEffectBaseComponent(),
        imageWeight(new Variant(CompositorEffectBloomComponent::AttrImageWeight(), 1.0f, this->attributes)),
        blurWeight(new Variant(CompositorEffectBloomComponent::AttrBlurWeight(), 0.8f, this->attributes))
    {
        this->effectName = "Bloom";
        this->passes = {{nullptr, nullptr, nullptr, nullptr}};
    }

    CompositorEffectBloomComponent::~CompositorEffectBloomComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectBloomComponent] Destructor compositor bloom effect component for game object: " + this->gameObjectPtr->getName());
        this->passes = {{nullptr, nullptr, nullptr, nullptr}};
    }

    bool CompositorEffectBloomComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ImageWeight")
        {
            this->setImageWeight(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BlurWeight")
        {
            this->setBlurWeight(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr CompositorEffectBloomComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectBloomComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectBloomComponent] Init compositor effect bloom component for game object: " + this->gameObjectPtr->getName());

        // TODO: Wait queue?

        Ogre::String materialName0 = "Postprocess/BrightPass2";
        Ogre::String materialName1 = "Postprocess/BlurV";
        Ogre::String materialName2 = "Postprocess/BlurH";
        Ogre::String materialName3 = "Postprocess/BloomBlend2";

        this->materials[0] = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName0);
        if (true == this->materials[0].isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectBloomComponent] Could not set: " + this->effectName + " because the material: '" + materialName0 + "' does not exist!");
            return false;
        }

        this->materials[1] = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName1);
        if (true == this->materials[1].isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectBloomComponent] Could not set: " + this->effectName + " because the material: '" + materialName1 + "' does not exist!");
            return false;
        }

        this->materials[2] = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName2);
        if (true == this->materials[2].isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectBloomComponent] Could not set: " + this->effectName + " because the material: '" + materialName2 + "' does not exist!");
            return false;
        }

        this->materials[3] = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName3);
        if (true == this->materials[3].isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectBloomComponent] Could not set: " + this->effectName + " because the material: '" + materialName3 + "' does not exist!");
            return false;
        }

        Ogre::Material* material0 = this->materials[0].getPointer();
        this->passes[0] = material0->getTechnique(0)->getPass(0);

        Ogre::Material* material1 = this->materials[1].getPointer();
        this->passes[1] = material1->getTechnique(0)->getPass(0);

        Ogre::Material* material2 = this->materials[2].getPointer();
        this->passes[2] = material2->getTechnique(0)->getPass(0);

        Ogre::Material* material3 = this->materials[3].getPointer();
        this->passes[3] = material3->getTechnique(0)->getPass(0);

        // Set intial value, so that the compositor starts with the loaded values
        this->setImageWeight(this->imageWeight->getReal());
        this->setBlurWeight(this->blurWeight->getReal());

        return success;
    }

    void CompositorEffectBloomComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectBloomComponent::AttrImageWeight() == attribute->getName())
        {
            this->setImageWeight(attribute->getReal());
        }
        else if (CompositorEffectBloomComponent::AttrBlurWeight() == attribute->getName())
        {
            this->setBlurWeight(attribute->getReal());
        }
    }

    void CompositorEffectBloomComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ImageWeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->imageWeight->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BlurWeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->blurWeight->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectBloomComponent::getClassName(void) const
    {
        return "CompositorEffectBloomComponent";
    }

    Ogre::String CompositorEffectBloomComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectBloomComponent::setImageWeight(Ogre::Real imageWeight)
    {
        this->imageWeight->setValue(imageWeight);

        if (nullptr != this->passes[3])
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, imageWeight]()
            {
                this->passes[3]->getFragmentProgramParameters()->setNamedConstant("OriginalImageWeight", imageWeight);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectBloomComponent::setImageWeight");
        }
    }

    Ogre::Real CompositorEffectBloomComponent::getImageWeight(void) const
    {
        return this->imageWeight->getReal();
    }

    void CompositorEffectBloomComponent::setBlurWeight(Ogre::Real blurWeight)
    {
        this->blurWeight->setValue(blurWeight);

        if (nullptr != this->passes[3])
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, blurWeight]()
            {
                this->passes[3]->getFragmentProgramParameters()->setNamedConstant("BlurWeight", blurWeight);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectBloomComponent::setBlurWeight");
        }
    }

    Ogre::Real CompositorEffectBloomComponent::getBlurWeight(void) const
    {
        return this->blurWeight->getReal();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectGlassComponent::CompositorEffectGlassComponent() : CompositorEffectBaseComponent(), pass(nullptr), glassWeight(new Variant(CompositorEffectGlassComponent::AttrGlassWeight(), 2.5f, this->attributes))
    {
        this->effectName = "Glass";
    }

    CompositorEffectGlassComponent::~CompositorEffectGlassComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectGlassComponent] Destructor compositor glass effect component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectGlassComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "GlassWeight")
        {
            this->setGlassWeight(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr CompositorEffectGlassComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectGlassComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectGlassComponent] Init compositor effect glass component for game object: " + this->gameObjectPtr->getName());

        Ogre::String materialName0 = "Postprocess/Glass";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName0);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectGlassComponent] Could not set: " + this->effectName + " because the material: '" + materialName0 + "' does not exist!");
            return false;
        }

        Ogre::Material* material0 = this->material.getPointer();
        this->pass = material0->getTechnique(0)->getPass(0);

        // Set intial value, so that the compositor starts with the loaded values
        this->setGlassWeight(this->glassWeight->getReal());

        return success;
    }

    void CompositorEffectGlassComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectGlassComponent::AttrGlassWeight() == attribute->getName())
        {
            this->setGlassWeight(attribute->getReal());
        }
    }

    void CompositorEffectGlassComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "GlassWeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->glassWeight->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectGlassComponent::getClassName(void) const
    {
        return "CompositorEffectGlassComponent";
    }

    Ogre::String CompositorEffectGlassComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectGlassComponent::setGlassWeight(Ogre::Real glassWeight)
    {
        this->glassWeight->setValue(glassWeight);

        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, glassWeight]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("GlassWeight", glassWeight);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectGlassComponent::setGlassWeight");
        }
    }

    Ogre::Real CompositorEffectGlassComponent::getGlassWeight(void) const
    {
        return this->glassWeight->getReal();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectOldTvComponent::CompositorEffectOldTvComponent() :
        CompositorEffectBaseComponent(),
        pass(nullptr),
        distortionFrequency(new Variant(CompositorEffectOldTvComponent::AttrDistortionFrequency(), 2.7f, this->attributes)),
        distortionScale(new Variant(CompositorEffectOldTvComponent::AttrDistortionScale(), 2.5f, this->attributes)),
        distortionRoll(new Variant(CompositorEffectOldTvComponent::AttrDistortionRoll(), 0.93f, this->attributes)),
        interference(new Variant(CompositorEffectOldTvComponent::AttrInterference(), 0.5f, this->attributes)),
        frameLimit(new Variant(CompositorEffectOldTvComponent::AttrFrameLimit(), 0.4f, this->attributes)),
        frameShape(new Variant(CompositorEffectOldTvComponent::AttrFrameShape(), 0.26f, this->attributes)),
        frameSharpness(new Variant(CompositorEffectOldTvComponent::AttrFrameSharpness(), 6.0f, this->attributes)),
        time(new Variant(CompositorEffectOldTvComponent::AttrTime(), static_cast<unsigned int>(2), this->attributes)),
        sinusTime(new Variant(CompositorEffectOldTvComponent::AttrSinusTime(), static_cast<unsigned int>(2), this->attributes))
    {
        this->effectName = "Old TV";
    }

    CompositorEffectOldTvComponent::~CompositorEffectOldTvComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectOldTvComponent] Destructor compositor old tv effect component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectOldTvComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DistortionFrequency")
        {
            this->setDistortionFrequency(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DistortionScale")
        {
            this->setDistortionScale(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DistortionRoll")
        {
            this->setDistortionRoll(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Interference")
        {
            this->setInterference(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FrameLimit")
        {
            this->setFrameLimit(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FrameShape")
        {
            this->setFrameShape(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FrameSharpness")
        {
            this->setFrameSharpness(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Time")
        {
            this->setTime(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SinusTime")
        {
            this->setSinusTime(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr CompositorEffectOldTvComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectOldTvComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectOldTvComponent] Init compositor effect old tv component for game object: " + this->gameObjectPtr->getName());

        Ogre::String materialName0 = "Postprocess/OldTV";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName0);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectOldTvComponent] Could not set: " + this->effectName + " because the material: '" + materialName0 + "' does not exist!");
            return false;
        }

        Ogre::Material* material0 = this->material.getPointer();
        this->pass = material0->getTechnique(0)->getPass(0);

        // Set intial value, so that the compositor starts with the loaded values
        this->setDistortionFrequency(this->distortionFrequency->getReal());
        this->setDistortionScale(this->distortionScale->getReal());
        this->setDistortionRoll(this->distortionRoll->getReal());
        this->setInterference(this->interference->getReal());
        this->setFrameLimit(this->frameLimit->getReal());
        this->setFrameShape(this->frameShape->getReal());
        this->setFrameSharpness(this->frameSharpness->getReal());
        this->setTime(this->time->getUInt());
        this->setSinusTime(this->sinusTime->getUInt());

        return success;
    }

    void CompositorEffectOldTvComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectOldTvComponent::AttrDistortionFrequency() == attribute->getName())
        {
            this->setDistortionFrequency(attribute->getReal());
        }
        else if (CompositorEffectOldTvComponent::AttrDistortionScale() == attribute->getName())
        {
            this->setDistortionScale(attribute->getReal());
        }
        else if (CompositorEffectOldTvComponent::AttrDistortionRoll() == attribute->getName())
        {
            this->setDistortionRoll(attribute->getReal());
        }
        else if (CompositorEffectOldTvComponent::AttrInterference() == attribute->getName())
        {
            this->setInterference(attribute->getReal());
        }
        else if (CompositorEffectOldTvComponent::AttrFrameLimit() == attribute->getName())
        {
            this->setFrameLimit(attribute->getReal());
        }
        else if (CompositorEffectOldTvComponent::AttrFrameShape() == attribute->getName())
        {
            this->setFrameShape(attribute->getReal());
        }
        else if (CompositorEffectOldTvComponent::AttrFrameSharpness() == attribute->getName())
        {
            this->setFrameSharpness(attribute->getReal());
        }
        else if (CompositorEffectOldTvComponent::AttrTime() == attribute->getName())
        {
            this->setTime(attribute->getUInt());
        }
        else if (CompositorEffectOldTvComponent::AttrSinusTime() == attribute->getName())
        {
            this->setSinusTime(attribute->getUInt());
        }
    }

    void CompositorEffectOldTvComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DistortionFrequency"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distortionFrequency->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DistortionScale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distortionScale->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DistortionRoll"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->distortionRoll->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Interference"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->interference->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FrameLimit"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frameLimit->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FrameShape"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frameShape->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FrameSharpness"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frameSharpness->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Time"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->time->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SinusTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sinusTime->getUInt())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectOldTvComponent::getClassName(void) const
    {
        return "CompositorEffectOldTvComponent";
    }

    Ogre::String CompositorEffectOldTvComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectOldTvComponent::setDistortionFrequency(Ogre::Real distortionFrequency)
    {
        this->distortionFrequency->setValue(distortionFrequency);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, distortionFrequency]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("distortionFreq", distortionFrequency);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectGlassComponent::setDistortionFrequency");
        }
    }

    Ogre::Real CompositorEffectOldTvComponent::getDistortionFrequency(void) const
    {
        return this->distortionFrequency->getReal();
    }

    void CompositorEffectOldTvComponent::setDistortionScale(Ogre::Real distortionScale)
    {
        this->distortionScale->setValue(distortionScale);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, distortionScale]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("distortionScale", distortionScale);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectGlassComponent::setDistortionScale");
        }
    }

    Ogre::Real CompositorEffectOldTvComponent::getDistortionScale(void) const
    {
        return this->distortionScale->getReal();
    }

    void CompositorEffectOldTvComponent::setDistortionRoll(Ogre::Real distortionRoll)
    {
        this->distortionRoll->setValue(distortionRoll);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, distortionRoll]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("distortionRoll", distortionRoll);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectGlassComponent::setDistortionRoll");
        }
    }

    Ogre::Real CompositorEffectOldTvComponent::getDistortionRoll(void) const
    {
        return this->distortionRoll->getReal();
    }

    void CompositorEffectOldTvComponent::setInterference(Ogre::Real interference)
    {
        this->interference->setValue(interference);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, interference]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("interference", interference);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectGlassComponent::setInterference");
        }
    }

    Ogre::Real CompositorEffectOldTvComponent::getInterference(void) const
    {
        return this->interference->getReal();
    }

    void CompositorEffectOldTvComponent::setFrameLimit(Ogre::Real frameLimit)
    {
        this->frameLimit->setValue(frameLimit);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, frameLimit]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("frameLimit", frameLimit);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOldTvComponent::setFrameLimit");
        }
    }

    Ogre::Real CompositorEffectOldTvComponent::getFrameLimit(void) const
    {
        return this->frameLimit->getReal();
    }

    void CompositorEffectOldTvComponent::setFrameShape(Ogre::Real frameShape)
    {
        this->frameShape->setValue(frameShape);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, frameShape]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("frameShape", frameShape);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOldTvComponent::setFrameShape");
        }
    }

    Ogre::Real CompositorEffectOldTvComponent::getFrameShape(void) const
    {
        return this->frameShape->getReal();
    }

    void CompositorEffectOldTvComponent::setFrameSharpness(Ogre::Real frameSharpness)
    {
        this->frameSharpness->setValue(frameSharpness);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, frameSharpness]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("frameSharpness", frameSharpness);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOldTvComponent::setFrameSharpness");
        }
    }

    Ogre::Real CompositorEffectOldTvComponent::getFrameSharpness(void) const
    {
        return this->frameSharpness->getReal();
    }

    void CompositorEffectOldTvComponent::setTime(unsigned int time)
    {
        this->time->setValue(time);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, time]()
            {
                // this->pass->getFragmentProgramParameters()->setNamedConstant("time_0_X", time);
                this->pass->getFragmentProgramParameters()->setNamedConstantFromTime("time_0_X", static_cast<Ogre::Real>(time));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOldTvComponent::setTime");
        }
    }

    unsigned int CompositorEffectOldTvComponent::getTime(void) const
    {
        return this->time->getUInt();
    }

    void CompositorEffectOldTvComponent::setSinusTime(unsigned int sinusTime)
    {
        this->sinusTime->setValue(sinusTime);
        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, sinusTime]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstantFromTime("sin_time_0_X", static_cast<Ogre::Real>(sinusTime));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOldTvComponent::setSinusTime");
        }
    }

    unsigned int CompositorEffectOldTvComponent::getSinusTime(void) const
    {
        return this->sinusTime->getUInt();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectBlackAndWhiteComponent::CompositorEffectBlackAndWhiteComponent() :
        CompositorEffectBaseComponent(),
        pass(nullptr),
        color(new Variant(CompositorEffectBlackAndWhiteComponent::AttrColor(), Ogre::Vector3(0.3f, 0.59f, 0.11f), this->attributes))
    {
        this->effectName = "B&W";
        this->color->addUserData(GameObject::AttrActionColorDialog());
    }

    CompositorEffectBlackAndWhiteComponent::~CompositorEffectBlackAndWhiteComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectBlackAndWhiteComponent] Destructor compositor black and white effect component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectBlackAndWhiteComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Color")
        {
            this->setColor(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr CompositorEffectBlackAndWhiteComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectBlackAndWhiteComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectBlackAndWhiteComponent] Init compositor effect black and white component for game object: " + this->gameObjectPtr->getName());

        Ogre::String materialName0 = "Postprocess/BlackAndWhite";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName0);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectBlackAndWhiteComponent] Could not set: " + this->effectName + " because the material: '" + materialName0 + "' does not exist!");
            return false;
        }

        Ogre::Material* material0 = this->material.getPointer();
        this->pass = material0->getTechnique(0)->getPass(0);

        // Set intial value, so that the compositor starts with the loaded values
        this->setColor(this->color->getVector3());

        return success;
    }

    void CompositorEffectBlackAndWhiteComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectBlackAndWhiteComponent::AttrColor() == attribute->getName())
        {
            this->setColor(attribute->getVector3());
        }
    }

    void CompositorEffectBlackAndWhiteComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Color"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->color->getVector3())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectBlackAndWhiteComponent::getClassName(void) const
    {
        return "CompositorEffectBlackAndWhiteComponent";
    }

    Ogre::String CompositorEffectBlackAndWhiteComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectBlackAndWhiteComponent::setColor(const Ogre::Vector3& color)
    {
        this->color->setValue(color);

        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, color]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("color", color);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectBlackAndWhiteComponent::setColor");
        }
    }

    Ogre::Vector3 CompositorEffectBlackAndWhiteComponent::getColor(void) const
    {
        return this->color->getVector3();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectColorComponent::CompositorEffectColorComponent() : CompositorEffectBaseComponent(), pass(nullptr), color(new Variant(CompositorEffectColorComponent::AttrColor(), Ogre::Vector3(0.3f, 0.59f, 0.11f), this->attributes))
    {
        this->effectName = "Color";
        this->color->addUserData(GameObject::AttrActionColorDialog());
    }

    CompositorEffectColorComponent::~CompositorEffectColorComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectColorComponent] Destructor compositor color effect component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectColorComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Color")
        {
            this->setColor(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr CompositorEffectColorComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectColorComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectColorComponent] Init compositor effect color component for game object: " + this->gameObjectPtr->getName());

        Ogre::String materialName0 = "Postprocess/Color";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName0);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectColorComponent] Could not set: " + this->effectName + " because the material: '" + materialName0 + "' does not exist!");
            return false;
        }

        Ogre::Material* material0 = this->material.getPointer();
        this->pass = material0->getTechnique(0)->getPass(0);

        // Set intial value, so that the compositor starts with the loaded values
        this->setColor(this->color->getVector3());

        return success;
    }

    void CompositorEffectColorComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectColorComponent::AttrColor() == attribute->getName())
        {
            this->setColor(attribute->getVector3());
        }
    }

    void CompositorEffectColorComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Color"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->color->getVector3())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectColorComponent::getClassName(void) const
    {
        return "CompositorEffectColorComponent";
    }

    Ogre::String CompositorEffectColorComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectColorComponent::setColor(const Ogre::Vector3& color)
    {
        this->color->setValue(color);

        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, color]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("color", color);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectColorComponent::setColor");
        }
    }

    Ogre::Vector3 CompositorEffectColorComponent::getColor(void) const
    {
        return this->color->getVector3();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectEmbossedComponent::CompositorEffectEmbossedComponent() : CompositorEffectBaseComponent(), pass(nullptr), weight(new Variant(CompositorEffectEmbossedComponent::AttrWeight(), 0.3f, this->attributes))
    {
        this->effectName = "Embossed";
    }

    CompositorEffectEmbossedComponent::~CompositorEffectEmbossedComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectEmbossedComponent] Destructor compositor effect embossed component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectEmbossedComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Weight")
        {
            this->setWeight(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr CompositorEffectEmbossedComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectEmbossedComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectEmbossedComponent] Init compositor effect embossed component for game object: " + this->gameObjectPtr->getName());

        Ogre::String materialName0 = "Postprocess/Embossed";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName0);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectEmbossedComponent] Could not set: " + this->effectName + " because the material: '" + materialName0 + "' does not exist!");
            return false;
        }

        Ogre::Material* material0 = this->material.getPointer();
        this->pass = material0->getTechnique(0)->getPass(0);

        // Set intial value, so that the compositor starts with the loaded values
        this->setWeight(this->weight->getReal());

        return success;
    }

    void CompositorEffectEmbossedComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectEmbossedComponent::AttrWeight() == attribute->getName())
        {
            this->setWeight(attribute->getReal());
        }
    }

    void CompositorEffectEmbossedComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Weight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->weight->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectEmbossedComponent::getClassName(void) const
    {
        return "CompositorEffectEmbossedComponent";
    }

    Ogre::String CompositorEffectEmbossedComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectEmbossedComponent::setWeight(const Ogre::Real& weight)
    {
        this->weight->setValue(weight);

        if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, weight]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("weight", weight);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectEmbossedComponent::setWeight");
        }
    }

    Ogre::Real CompositorEffectEmbossedComponent::getWeight(void) const
    {
        return this->weight->getReal();
    }

    // https://forums.ogre3d.org/viewtopic.php?t=34851

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectSharpenEdgesComponent::CompositorEffectSharpenEdgesComponent() : CompositorEffectBaseComponent(), pass(nullptr), weight(new Variant(CompositorEffectSharpenEdgesComponent::AttrWeight(), 9.0f, this->attributes))
    {
        this->effectName = "Sharpen Edges";
    }

    CompositorEffectSharpenEdgesComponent::~CompositorEffectSharpenEdgesComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectSharpenEdgesComponent] Destructor compositor effect sharpen edges component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectSharpenEdgesComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Weight")
        {
            this->setWeight(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    GameObjectCompPtr CompositorEffectSharpenEdgesComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectSharpenEdgesComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectSharpenEdgesComponent] Init compositor effect sharpen edges component for game object: " + this->gameObjectPtr->getName());

        Ogre::String materialName0 = "Postprocess/SharpenEdges";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName0);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectSharpenEdgesComponent] Could not set: " + this->effectName + " because the material: '" + materialName0 + "' does not exist!");
            return false;
        }

        Ogre::Material* material0 = this->material.getPointer();
        this->pass = material0->getTechnique(0)->getPass(0);

        // Set intial value, so that the compositor starts with the loaded values
        this->setWeight(this->weight->getReal());

        return success;
    }

    void CompositorEffectSharpenEdgesComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectSharpenEdgesComponent::AttrWeight() == attribute->getName())
        {
            this->setWeight(attribute->getReal());
        }
    }

    void CompositorEffectSharpenEdgesComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Weight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->weight->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectSharpenEdgesComponent::getClassName(void) const
    {
        return "CompositorEffectSharpenEdgesComponent";
    }

    Ogre::String CompositorEffectSharpenEdgesComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectSharpenEdgesComponent::setWeight(const Ogre::Real& weight)
    {
        // Sharpen edge has no weight^^
        this->weight->setValue(weight);

        /*if (nullptr != this->pass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, weight]()
            {
                this->pass->getFragmentProgramParameters()->setNamedConstant("weight", weight);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectSharpenEdgesComponent::setWeight");
        }*/
    }

    Ogre::Real CompositorEffectSharpenEdgesComponent::getWeight(void) const
    {
        return this->weight->getReal();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectCartoonComponent::CompositorEffectCartoonComponent() :
        CompositorEffectBaseComponent(),
        edgePass(nullptr),
        colorPass(nullptr),
        edgeThreshold(new Variant(CompositorEffectCartoonComponent::AttrEdgeThreshold(), 0.8f, this->attributes)),
        edgeStrength(new Variant(CompositorEffectCartoonComponent::AttrEdgeStrength(), 2.0f, this->attributes)),
        numBands(new Variant(CompositorEffectCartoonComponent::AttrNumBands(), 10.0f, this->attributes)),
        saturation(new Variant(CompositorEffectCartoonComponent::AttrSaturation(), 1.2f, this->attributes)),
        edgeDarkness(new Variant(CompositorEffectCartoonComponent::AttrEdgeDarkness(), 0.2f, this->attributes))
    {
        this->effectName = "Cartoon";

        // Describe reasonable value ranges for the editor
        this->edgeThreshold->setDescription("Controls the edge detection sensitivity. Lower values detect more edges.");
        this->edgeStrength->setDescription("Controls the intensity and visibility of the cartoon outlines.");
        this->numBands->setDescription("Controls the number of color shading bands used for the cartoon effect.");
        this->saturation->setDescription("Controls the color saturation of the final cartoon image.");
        this->edgeDarkness->setDescription("Controls how dark the detected outline edges appear.");
    }

    CompositorEffectCartoonComponent::~CompositorEffectCartoonComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectCartoonComponent] Destructor compositor effect cartoon component for game object: " + this->gameObjectPtr->getName());

        this->edgePass = nullptr;
        this->colorPass = nullptr;
    }

    bool CompositorEffectCartoonComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrEdgeThreshold())
        {
            this->setEdgeThreshold(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrEdgeStrength())
        {
            this->setEdgeStrength(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrNumBands())
        {
            this->setNumBands(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSaturation())
        {
            this->setSaturation(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrEdgeDarkness())
        {
            this->setEdgeDarkness(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectCartoonComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectCartoonComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectCartoonComponent] Init compositor effect cartoon component for game object: " + this->gameObjectPtr->getName());

        // --- Pass 1: CartoonEdge ---
        const Ogre::String edgeMaterialName = "Postprocess/CartoonEdge";
        this->edgeMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(edgeMaterialName);

        if (true == this->edgeMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectCartoonComponent] Could not set: " + this->effectName + " because the material: '" + edgeMaterialName + "' does not exist!");
            return false;
        }

        this->edgePass = this->edgeMaterial->getTechnique(0)->getPass(0);

        // --- Pass 2: CartoonColor ---
        const Ogre::String colorMaterialName = "Postprocess/CartoonColor";
        this->colorMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(colorMaterialName);

        if (true == this->colorMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectCartoonComponent] Could not set: " + this->effectName + " because the material: '" + colorMaterialName + "' does not exist!");
            return false;
        }

        this->colorPass = this->colorMaterial->getTechnique(0)->getPass(0);

        // Push all loaded values to the GPU so the compositor starts with the
        // correct state even before the user changes anything.
        this->setEdgeThreshold(this->edgeThreshold->getReal());
        this->setEdgeStrength(this->edgeStrength->getReal());
        this->setNumBands(this->numBands->getReal());
        this->setSaturation(this->saturation->getReal());
        this->setEdgeDarkness(this->edgeDarkness->getReal());

        return success;
    }

    void CompositorEffectCartoonComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectCartoonComponent::AttrEdgeThreshold() == attribute->getName())
        {
            this->setEdgeThreshold(attribute->getReal());
        }
        else if (CompositorEffectCartoonComponent::AttrEdgeStrength() == attribute->getName())
        {
            this->setEdgeStrength(attribute->getReal());
        }
        else if (CompositorEffectCartoonComponent::AttrNumBands() == attribute->getName())
        {
            this->setNumBands(attribute->getReal());
        }
        else if (CompositorEffectCartoonComponent::AttrSaturation() == attribute->getName())
        {
            this->setSaturation(attribute->getReal());
        }
        else if (CompositorEffectCartoonComponent::AttrEdgeDarkness() == attribute->getName())
        {
            this->setEdgeDarkness(attribute->getReal());
        }
    }

    void CompositorEffectCartoonComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // Type codes: 2=int, 6=real, 7=string, 8=vector2, 9=vector3,
        //             10=vector4/quaternion, 12=bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Edge Threshold"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeThreshold->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Edge Strength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Num Bands"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->numBands->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Saturation"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->saturation->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Edge Darkness"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->edgeDarkness->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectCartoonComponent::getClassName(void) const
    {
        return "CompositorEffectCartoonComponent";
    }

    Ogre::String CompositorEffectCartoonComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    // -----------------------------------------------------------------------
    // Setters / getters — CartoonEdge pass
    // -----------------------------------------------------------------------

    void CompositorEffectCartoonComponent::setEdgeThreshold(Ogre::Real edgeThreshold)
    {
        this->edgeThreshold->setValue(edgeThreshold);

        if (nullptr != this->edgePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, edgeThreshold]()
            {
                this->edgePass->getFragmentProgramParameters()->setNamedConstant("edgeThreshold", edgeThreshold);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectCartoonComponent::setEdgeThreshold");
        }
    }

    Ogre::Real CompositorEffectCartoonComponent::getEdgeThreshold(void) const
    {
        return this->edgeThreshold->getReal();
    }

    void CompositorEffectCartoonComponent::setEdgeStrength(Ogre::Real edgeStrength)
    {
        this->edgeStrength->setValue(edgeStrength);

        if (nullptr != this->edgePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, edgeStrength]()
            {
                this->edgePass->getFragmentProgramParameters()->setNamedConstant("edgeStrength", edgeStrength);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectCartoonComponent::setEdgeStrength");
        }
    }

    Ogre::Real CompositorEffectCartoonComponent::getEdgeStrength(void) const
    {
        return this->edgeStrength->getReal();
    }

    // -----------------------------------------------------------------------
    // Setters / getters — CartoonColor pass
    // -----------------------------------------------------------------------

    void CompositorEffectCartoonComponent::setNumBands(Ogre::Real numBands)
    {
        this->numBands->setValue(numBands);

        if (nullptr != this->colorPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, numBands]()
            {
                this->colorPass->getFragmentProgramParameters()->setNamedConstant("numBands", numBands);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectCartoonComponent::setNumBands");
        }
    }

    Ogre::Real CompositorEffectCartoonComponent::getNumBands(void) const
    {
        return this->numBands->getReal();
    }

    void CompositorEffectCartoonComponent::setSaturation(Ogre::Real saturation)
    {
        this->saturation->setValue(saturation);

        if (nullptr != this->colorPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, saturation]()
            {
                this->colorPass->getFragmentProgramParameters()->setNamedConstant("saturation", saturation);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectCartoonComponent::setSaturation");
        }
    }

    Ogre::Real CompositorEffectCartoonComponent::getSaturation(void) const
    {
        return this->saturation->getReal();
    }

    void CompositorEffectCartoonComponent::setEdgeDarkness(Ogre::Real edgeDarkness)
    {
        this->edgeDarkness->setValue(edgeDarkness);

        if (nullptr != this->colorPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, edgeDarkness]()
            {
                this->colorPass->getFragmentProgramParameters()->setNamedConstant("edgeDarkness", edgeDarkness);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectCartoonComponent::setEdgeDarkness");
        }
    }

    Ogre::Real CompositorEffectCartoonComponent::getEdgeDarkness(void) const
    {
        return this->edgeDarkness->getReal();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectVolumetricLightComponent::CompositorEffectVolumetricLightComponent() :
        CompositorEffectBaseComponent(),
        sunMaskPass(nullptr),
        radialBlurPass(nullptr),
        blendPass(nullptr),
        sunLight(nullptr),
        lightId(new Variant(CompositorEffectVolumetricLightComponent::AttrLightId(), static_cast<unsigned long>(0), this->attributes)),
        godRayStrength(new Variant(CompositorEffectVolumetricLightComponent::AttrGodRayStrength(), 1.0f, this->attributes)),
        sunThreshold(new Variant(CompositorEffectVolumetricLightComponent::AttrSunThreshold(), 0.8f, this->attributes)),
        sunRadius(new Variant(CompositorEffectVolumetricLightComponent::AttrSunRadius(), 0.4f, this->attributes)),
        decay(new Variant(CompositorEffectVolumetricLightComponent::AttrDecay(), 0.97f, this->attributes)),
        density(new Variant(CompositorEffectVolumetricLightComponent::AttrDensity(), 0.8f, this->attributes)),
        exposure(new Variant(CompositorEffectVolumetricLightComponent::AttrExposure(), 0.25f, this->attributes)),
        tint(new Variant(CompositorEffectVolumetricLightComponent::AttrTint(), Ogre::Vector3(1.0f, 0.9f, 0.7f), this->attributes))
    {
        this->effectName = "Volumetric Light";

        // Editor slider ranges
        this->godRayStrength->setConstraints(0.0f, 3.0f);
        this->sunThreshold->setConstraints(0.0f, 1.0f);
        this->sunRadius->setConstraints(0.05f, 1.5f);
        this->decay->setConstraints(0.90f, 1.0f);
        this->density->setConstraints(0.1f, 1.0f);
        this->exposure->setConstraints(0.01f, 2.0f);

        this->godRayStrength->setDescription("Controls the overall intensity of the volumetric light and god ray effect.");
        this->sunThreshold->setDescription("Defines the brightness threshold required for light scattering contribution.");
        this->sunRadius->setDescription("Controls the apparent size of the light source used for the god ray effect.");
        this->decay->setDescription("Controls how quickly volumetric light fades over distance.");
        this->density->setDescription("Controls the sampling density of the volumetric light scattering effect.");
        this->exposure->setDescription("Controls the exposure multiplier applied to the volumetric lighting.");
    }

    CompositorEffectVolumetricLightComponent::~CompositorEffectVolumetricLightComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectVolumetricLightComponent] Destructor for game object: " + this->gameObjectPtr->getName());

        this->sunMaskPass = nullptr;
        this->radialBlurPass = nullptr;
        this->blendPass = nullptr;
        this->sunLight = nullptr;
    }

    bool CompositorEffectVolumetricLightComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLightId())
        {
            this->lightId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrGodRayStrength())
        {
            this->setGodRayStrength(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSunThreshold())
        {
            this->setSunThreshold(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSunRadius())
        {
            this->setSunRadius(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDecay())
        {
            this->setDecay(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDensity())
        {
            this->setDensity(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrExposure())
        {
            this->setExposure(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrTint())
        {
            this->setTint(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectVolumetricLightComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectVolumetricLightComponent::connect(void)
    {
        CompositorEffectBaseComponent::connect();

        return true;
    }

    bool CompositorEffectVolumetricLightComponent::disconnect(void)
    {
        CompositorEffectBaseComponent::disconnect();

        return true;
    }

    bool CompositorEffectVolumetricLightComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectVolumetricLightComponent] Init for game object: " + this->gameObjectPtr->getName());

        // ----------------------------------------------------------------
        // Resolve the three materials / passes
        // ----------------------------------------------------------------
        auto loadPass = [this](const Ogre::String& matName, Ogre::MaterialPtr& matPtr, Ogre::Pass*& passPtr) -> bool
        {
            matPtr = Ogre::MaterialManager::getSingletonPtr()->getByName(matName);
            if (matPtr.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectVolumetricLightComponent] Material not found: '" + matName + "'");
                return false;
            }
            passPtr = matPtr->getTechnique(0)->getPass(0);
            return true;
        };

        if (!loadPass("Postprocess/VolumetricLightSunMask", this->sunMaskMaterial, this->sunMaskPass))
        {
            return false;
        }
        if (!loadPass("Postprocess/VolumetricLightRadialBlur", this->radialBlurMaterial, this->radialBlurPass))
        {
            return false;
        }
        if (!loadPass("Postprocess/VolumetricLightBlend", this->blendMaterial, this->blendPass))
        {
            return false;
        }

        // ----------------------------------------------------------------
        // Resolve directional light
        // ----------------------------------------------------------------
        this->resolveLight();

        // ----------------------------------------------------------------
        // Push initial values to GPU
        // ----------------------------------------------------------------
        this->setGodRayStrength(this->godRayStrength->getReal());
        this->setSunThreshold(this->sunThreshold->getReal());
        this->setSunRadius(this->sunRadius->getReal());
        this->setDecay(this->decay->getReal());
        this->setDensity(this->density->getReal());
        this->setExposure(this->exposure->getReal());
        this->setTint(this->tint->getVector3());

        return success;
    }

    void CompositorEffectVolumetricLightComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        // Remove the per-frame render-thread closure so it does not hold a dangling 'this'
        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
    }

    void CompositorEffectVolumetricLightComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        const Ogre::String& name = attribute->getName();

        if (name == AttrLightId())
        {
            this->setLightId(attribute->getULong());
        }
        else if (name == AttrGodRayStrength())
        {
            this->setGodRayStrength(attribute->getReal());
        }
        else if (name == AttrSunThreshold())
        {
            this->setSunThreshold(attribute->getReal());
        }
        else if (name == AttrSunRadius())
        {
            this->setSunRadius(attribute->getReal());
        }
        else if (name == AttrDecay())
        {
            this->setDecay(attribute->getReal());
        }
        else if (name == AttrDensity())
        {
            this->setDensity(attribute->getReal());
        }
        else if (name == AttrExposure())
        {
            this->setExposure(attribute->getReal());
        }
        else if (name == AttrTint())
        {
            this->setTint(attribute->getVector3());
        }
    }

    void CompositorEffectVolumetricLightComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // Type codes: 2=int, 6=real, 7=string, 8=vector2, 9=vector3, 10=vector4, 12=bool
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        auto writeReal = [&](const char* name, Ogre::Real value)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "6"));
            p->append_attribute(doc.allocate_attribute("name", name));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, value)));
            propertiesXML->append_node(p);
        };

        // Light ID (unsigned long, type 2)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "2"));
            p->append_attribute(doc.allocate_attribute("name", "Light Id"));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->lightId->getULong())));
            propertiesXML->append_node(p);
        }

        writeReal("God Ray Strength", this->godRayStrength->getReal());
        writeReal("Sun Threshold", this->sunThreshold->getReal());
        writeReal("Sun Radius", this->sunRadius->getReal());
        writeReal("Decay", this->decay->getReal());
        writeReal("Density", this->density->getReal());
        writeReal("Exposure", this->exposure->getReal());

        // Tint (vector3, type 9)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "9"));
            p->append_attribute(doc.allocate_attribute("name", "Tint"));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->tint->getVector3())));
            propertiesXML->append_node(p);
        }
    }

    Ogre::String CompositorEffectVolumetricLightComponent::getClassName(void) const
    {
        return "CompositorEffectVolumetricLightComponent";
    }

    Ogre::String CompositorEffectVolumetricLightComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    // -----------------------------------------------------------------------
    // Per-frame update — project sun to screen space
    // -----------------------------------------------------------------------

    void CompositorEffectVolumetricLightComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }

        if (nullptr == this->sunLight)
        {
            return;
        }
        if (nullptr == this->sunMaskPass)
        {
            return;
        }
        if (nullptr == this->radialBlurPass)
        {
            return;
        }
        if (nullptr == this->workspaceBaseComponent)
        {
            return;
        }

        if (nullptr == this->camera)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectVolumetricLightComponent] Could not find camera, hence effect cannot be enabled for game object: " + this->gameObjectPtr->getName());
            return;
        }

        // Capture pointers by value for the render-thread closure
        Ogre::Pass* maskPass = this->sunMaskPass;
        Ogre::Pass* blurPass = this->radialBlurPass;
        Ogre::Light* light = this->sunLight;
        Ogre::Camera* camera = this->camera;

        auto closureFunction = [maskPass, blurPass, light, camera](Ogre::Real /*renderDt*/)
        {
            // The sun direction points FROM the sun TOWARD the scene.
            // To find the sun's position, we go in the OPPOSITE direction.
            Ogre::Vector3 sunDir = light->getDerivedDirectionUpdated().normalisedCopy();

            // Place a virtual sun point very far away in the anti-light direction
            Ogre::Vector3 sunWorldPos = camera->getDerivedPosition() + (-sunDir) * 100000.0f;

            // Build view-projection matrix.
            // getProjectionMatrixWithRSDepth accounts for D3D/GL depth-range differences.
            Ogre::Matrix4 viewProj = camera->getProjectionMatrixWithRSDepth() * camera->getViewMatrix();

            Ogre::Vector4 clipPos = viewProj * Ogre::Vector4(sunWorldPos.x, sunWorldPos.y, sunWorldPos.z, 1.0f);

            Ogre::Vector2 sunScreenPos;

            if (clipPos.w > 0.0001f)
            {
                // Standard NDC → UV conversion.
                // Y is flipped: NDC +1 = top of screen = UV 0 in Ogre's convention.
                sunScreenPos.x = (clipPos.x / clipPos.w) * 0.5f + 0.5f;
                sunScreenPos.y = 1.0f - ((clipPos.y / clipPos.w) * 0.5f + 0.5f);
            }
            else
            {
                // Sun is behind the camera (clipPos.w <= 0).
                // clipPos.xy still encodes a 2D screen-space direction — use it
                // to park sunScreenPos just past the nearest screen edge (0.55).
                // The sun mask will produce no emitters anyway since bright sky
                // is not visible when looking away from the sun.
                Ogre::Vector2 screenDir(clipPos.x, -clipPos.y);
                const float len = screenDir.length();
                if (len > 0.0001f)
                {
                    screenDir /= len;
                    sunScreenPos = Ogre::Vector2(0.5f + screenDir.x * 0.55f, 0.5f + screenDir.y * 0.55f);
                }
                else
                {
                    sunScreenPos = Ogre::Vector2(-1.0f, -1.0f);
                }
            }

            // Push the updated position to both passes that need it
            maskPass->getFragmentProgramParameters()->setNamedConstant("sunScreenPos", sunScreenPos);
            blurPass->getFragmentProgramParameters()->setNamedConstant("sunScreenPos", sunScreenPos);
        };
        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
    }

    // -----------------------------------------------------------------------
    // Light resolution
    // -----------------------------------------------------------------------

    void CompositorEffectVolumetricLightComponent::resolveLight(void)
    {
        this->sunLight = nullptr;

        unsigned long id = this->lightId->getULong();

        // Fallback to the main scene light when no ID is specified
        if (id == 0)
        {
            id = GameObjectController::MAIN_LIGHT_ID;
        }

        GameObjectPtr lightGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(id);

        if (nullptr == lightGameObjectPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectVolumetricLightComponent] Could not find game object "
                                                                                "for light id: " +
                                                                                    Ogre::StringConverter::toString(id) + "  game object: " + this->gameObjectPtr->getName());
            return;
        }

        auto lightCompPtr = NOWA::makeStrongPtr(lightGameObjectPtr->getComponent<LightDirectionalComponent>());

        if (nullptr != lightCompPtr)
        {
            this->sunLight = lightCompPtr->getOgreLight();
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[CompositorEffectVolumetricLightComponent] Game object with id: " + Ogre::StringConverter::toString(id) + " has no LightDirectionalComponent. Game object: " + this->gameObjectPtr->getName());
        }
    }

    // -----------------------------------------------------------------------
    // Setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectVolumetricLightComponent::setLightId(unsigned long lightId)
    {
        this->lightId->setValue(lightId);
        // Re-resolve light at runtime (e.g. user changes the ID in NOWA-Design)
        this->resolveLight();
    }

    unsigned long CompositorEffectVolumetricLightComponent::getLightId(void) const
    {
        return this->lightId->getULong();
    }

    // --- Sun Mask pass ---

    void CompositorEffectVolumetricLightComponent::setSunThreshold(Ogre::Real sunThreshold)
    {
        this->sunThreshold->setValue(sunThreshold);
        if (nullptr != this->sunMaskPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, sunThreshold]()
            {
                this->sunMaskPass->getFragmentProgramParameters()->setNamedConstant("sunThreshold", sunThreshold);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectVolumetricLightComponent::setSunThreshold");
        }
    }

    Ogre::Real CompositorEffectVolumetricLightComponent::getSunThreshold(void) const
    {
        return this->sunThreshold->getReal();
    }

    void CompositorEffectVolumetricLightComponent::setSunRadius(Ogre::Real sunRadius)
    {
        this->sunRadius->setValue(sunRadius);
        if (nullptr != this->sunMaskPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, sunRadius]()
            {
                this->sunMaskPass->getFragmentProgramParameters()->setNamedConstant("sunRadius", sunRadius);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectVolumetricLightComponent::setSunRadius");
        }
    }

    Ogre::Real CompositorEffectVolumetricLightComponent::getSunRadius(void) const
    {
        return this->sunRadius->getReal();
    }

    // --- Radial Blur pass ---

    void CompositorEffectVolumetricLightComponent::setDecay(Ogre::Real decay)
    {
        this->decay->setValue(decay);
        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, decay]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("decay", decay);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectVolumetricLightComponent::setDecay");
        }
    }

    Ogre::Real CompositorEffectVolumetricLightComponent::getDecay(void) const
    {
        return this->decay->getReal();
    }

    void CompositorEffectVolumetricLightComponent::setDensity(Ogre::Real density)
    {
        this->density->setValue(density);
        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, density]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("density", density);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectVolumetricLightComponent::setDensity");
        }
    }

    Ogre::Real CompositorEffectVolumetricLightComponent::getDensity(void) const
    {
        return this->density->getReal();
    }

    void CompositorEffectVolumetricLightComponent::setExposure(Ogre::Real exposure)
    {
        this->exposure->setValue(exposure);
        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, exposure]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("exposure", exposure);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectVolumetricLightComponent::setExposure");
        }
    }

    Ogre::Real CompositorEffectVolumetricLightComponent::getExposure(void) const
    {
        return this->exposure->getReal();
    }

    // --- Blend pass ---

    void CompositorEffectVolumetricLightComponent::setGodRayStrength(Ogre::Real godRayStrength)
    {
        this->godRayStrength->setValue(godRayStrength);
        if (nullptr != this->blendPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, godRayStrength]()
            {
                this->blendPass->getFragmentProgramParameters()->setNamedConstant("godRayStrength", godRayStrength);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectVolumetricLightComponent::setGodRayStrength");
        }
    }

    Ogre::Real CompositorEffectVolumetricLightComponent::getGodRayStrength(void) const
    {
        return this->godRayStrength->getReal();
    }

    void CompositorEffectVolumetricLightComponent::setTint(const Ogre::Vector3& tint)
    {
        this->tint->setValue(tint);
        if (nullptr != this->blendPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, tint]()
            {
                this->blendPass->getFragmentProgramParameters()->setNamedConstant("tint", tint);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectVolumetricLightComponent::setTint");
        }
    }

    Ogre::Vector3 CompositorEffectVolumetricLightComponent::getTint(void) const
    {
        return this->tint->getVector3();
    }

    CompositorEffectVolumetricLightComponent* getCompositorEffectVolumetricLightComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectVolumetricLightComponent>(gameObject->getComponent<CompositorEffectVolumetricLightComponent>()).get();
    }

    CompositorEffectVolumetricLightComponent* getCompositorEffectVolumetricLightComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectVolumetricLightComponent>(gameObject->getComponentFromName<CompositorEffectVolumetricLightComponent>(name)).get();
    }

    void CompositorEffectVolumetricLightComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectVolumetricLightComponent, GameObjectComponent>("CompositorEffectVolumetricLightComponent")
                .def("setLightId", &CompositorEffectVolumetricLightComponent::setLightId)
                .def("getLightId", &CompositorEffectVolumetricLightComponent::getLightId)
                .def("setGodRayStrength", &CompositorEffectVolumetricLightComponent::setGodRayStrength)
                .def("getGodRayStrength", &CompositorEffectVolumetricLightComponent::getGodRayStrength)
                .def("setSunThreshold", &CompositorEffectVolumetricLightComponent::setSunThreshold)
                .def("getSunThreshold", &CompositorEffectVolumetricLightComponent::getSunThreshold)
                .def("setSunRadius", &CompositorEffectVolumetricLightComponent::setSunRadius)
                .def("getSunRadius", &CompositorEffectVolumetricLightComponent::getSunRadius)
                .def("setDecay", &CompositorEffectVolumetricLightComponent::setDecay)
                .def("getDecay", &CompositorEffectVolumetricLightComponent::getDecay)
                .def("setDensity", &CompositorEffectVolumetricLightComponent::setDensity)
                .def("getDensity", &CompositorEffectVolumetricLightComponent::getDensity)
                .def("setExposure", &CompositorEffectVolumetricLightComponent::setExposure)
                .def("getExposure", &CompositorEffectVolumetricLightComponent::getExposure)
                .def("setTint", &CompositorEffectVolumetricLightComponent::setTint)
                .def("getTint", &CompositorEffectVolumetricLightComponent::getTint)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setLightId(string lightId)", "Sets the light game object id used as the volumetric light source.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "string getLightId()", "Gets the current volumetric light source game object id.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setGodRayStrength(float strength)", "Sets the overall intensity of the god ray effect.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "float getGodRayStrength()", "Gets the overall god ray intensity.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setSunThreshold(float threshold)", "Sets the brightness threshold for light scattering contribution.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "float getSunThreshold()", "Gets the sun brightness threshold.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setSunRadius(float radius)", "Sets the apparent screen space radius of the light source.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "float getSunRadius()", "Gets the apparent light source radius.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setDecay(float decay)", "Sets how quickly light scattering fades over distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "float getDecay()", "Gets the light scattering decay factor.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setDensity(float density)", "Sets the sample density used for volumetric light scattering.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "float getDensity()", "Gets the volumetric light sample density.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setExposure(float exposure)", "Sets the exposure multiplier of the volumetric light effect.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "float getExposure()", "Gets the volumetric light exposure multiplier.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "void setTint(Vector3 tint)", "Sets the RGB tint color of the volumetric light effect.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectVolumetricLightComponent", "Vector3 getTint()", "Gets the RGB tint color.");

        gameObjectClass.def("getCompositorEffectVolumetricLightComponent", &getCompositorEffectVolumetricLightComponent);
        gameObjectClass.def("getCompositorEffectVolumetricLightComponentFromName", &getCompositorEffectVolumetricLightComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectVolumetricLightComponent getCompositorEffectVolumetricLightComponent()", "Gets the CompositorEffectVolumetricLightComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectVolumetricLightComponent getCompositorEffectVolumetricLightComponentFromName(string name)", "Gets the CompositorEffectVolumetricLightComponent by name.");

        gameObjectControllerClass.def("castCompositorEffectVolumetricLightComponent", &GameObjectController::cast<CompositorEffectVolumetricLightComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectVolumetricLightComponent castCompositorEffectVolumetricLightComponent(CompositorEffectVolumetricLightComponent other)",
            "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectFogComponent::CompositorEffectFogComponent() :
        CompositorEffectBaseComponent(),
        fogPass(nullptr),
        scatterBlurPassH(nullptr),
        scatterBlurPassV(nullptr),
        fogTime(0.0f),
        cameraWarningLogged(false),
        glowLightsRefreshTimer(0.0f),
        depthFogDensity(new Variant(CompositorEffectFogComponent::AttrDepthFogDensity(), 0.03f, this->attributes)),
        depthFogStart(new Variant(CompositorEffectFogComponent::AttrDepthFogStart(), 2.0f, this->attributes)),
        maxDistance(new Variant(CompositorEffectFogComponent::AttrMaxDistance(), 60.0f, this->attributes)),
        heightFogDensity(new Variant(CompositorEffectFogComponent::AttrHeightFogDensity(), 0.0f, this->attributes)),
        heightFogStart(new Variant(CompositorEffectFogComponent::AttrHeightFogStart(), 0.0f, this->attributes)),
        heightFogEnd(new Variant(CompositorEffectFogComponent::AttrHeightFogEnd(), 10.0f, this->attributes)),
        fogColor(new Variant(CompositorEffectFogComponent::AttrFogColor(), Ogre::Vector3(0.7f, 0.75f, 0.8f), this->attributes)),
        fogSkyBlend(new Variant(CompositorEffectFogComponent::AttrFogSkyBlend(), 0.7f, this->attributes)),
        noiseAmount(new Variant(CompositorEffectFogComponent::AttrNoiseAmount(), 0.5f, this->attributes)),
        noiseScale(new Variant(CompositorEffectFogComponent::AttrNoiseScale(), 0.25f, this->attributes)),
        windVelocity(new Variant(CompositorEffectFogComponent::AttrWindVelocity(), Ogre::Vector3(0.5f, 0.05f, 0.2f), this->attributes)),
        steps(new Variant(CompositorEffectFogComponent::AttrSteps(), 12, this->attributes)),
        cloudDensity(new Variant(CompositorEffectFogComponent::AttrCloudDensity(), 0.0f, this->attributes)),
        cloudZStart(new Variant(CompositorEffectFogComponent::AttrCloudZStart(), -3.0f, this->attributes)),
        cloudZEnd(new Variant(CompositorEffectFogComponent::AttrCloudZEnd(), -8.0f, this->attributes)),
        cloudMinY(new Variant(CompositorEffectFogComponent::AttrCloudMinY(), 0.0f, this->attributes)),
        cloudMaxY(new Variant(CompositorEffectFogComponent::AttrCloudMaxY(), 0.0f, this->attributes)),
        cloudCoverage(new Variant(CompositorEffectFogComponent::AttrCloudCoverage(), 0.55f, this->attributes)),
        cloudSoftness(new Variant(CompositorEffectFogComponent::AttrCloudSoftness(), 0.15f, this->attributes)),
        cloudScale(new Variant(CompositorEffectFogComponent::AttrCloudScale(), 0.12f, this->attributes)),
        cloudWindVelocity(new Variant(CompositorEffectFogComponent::AttrCloudWindVelocity(), Ogre::Vector3(1.0f, 0.0f, 0.3f), this->attributes)),
        cloudColor(new Variant(CompositorEffectFogComponent::AttrCloudColor(), Ogre::Vector3(0.85f, 0.88f, 0.92f), this->attributes)),
        cloudSteps(new Variant(CompositorEffectFogComponent::AttrCloudSteps(), 8, this->attributes)),
        scatterIntensity(new Variant(CompositorEffectFogComponent::AttrScatterIntensity(), 0.0f, this->attributes)),
        scatterRadius(new Variant(CompositorEffectFogComponent::AttrScatterRadius(), 6.0f, this->attributes)),
        scatterBlurWeight(new Variant(CompositorEffectFogComponent::AttrScatterBlurWeight(), 0.5f, this->attributes)),
        scatterThreshold(new Variant(CompositorEffectFogComponent::AttrScatterThreshold(), 0.0f, this->attributes)),
        scatterTint(new Variant(CompositorEffectFogComponent::AttrScatterTint(), Ogre::Vector3(1.0f, 1.0f, 1.0f), this->attributes)),
        scatterFade(new Variant(CompositorEffectFogComponent::AttrScatterFade(), 1.0f, this->attributes)),
        scatterBase(new Variant(CompositorEffectFogComponent::AttrScatterBase(), 0.0f, this->attributes)),
        lightGlowIntensity(new Variant(CompositorEffectFogComponent::AttrLightGlowIntensity(), 0.0f, this->attributes)),
        lightGlowSize(new Variant(CompositorEffectFogComponent::AttrLightGlowSize(), 0.4f, this->attributes)),
        lightGlowRange(new Variant(CompositorEffectFogComponent::AttrLightGlowRange(), 4.0f, this->attributes))
    {
        this->effectName = "Fog";

        this->depthFogDensity->setConstraints(0.0f, 2.0f);
        this->depthFogStart->setConstraints(0.0f, 5000.0f);
        this->maxDistance->setConstraints(1.0f, 10000.0f);
        this->heightFogDensity->setConstraints(0.0f, 2.0f);
        this->heightFogStart->setConstraints(-10000.0f, 10000.0f);
        this->heightFogEnd->setConstraints(-10000.0f, 10000.0f);
        this->fogSkyBlend->setConstraints(0.0f, 1.0f);
        this->noiseAmount->setConstraints(0.0f, 1.0f);
        this->noiseScale->setConstraints(0.001f, 10.0f);
        this->steps->setConstraints(4, 64);

        this->depthFogDensity->setDescription("Fog density everywhere (per world unit). The higher, the less can be seen. E.g. 0.03 light haze, 0.1 thick fog. 0 = only height fog.");
        this->depthFogStart->setDescription("Camera distance where the fog begins.");
        this->maxDistance->setDescription("Camera distance where the fog march ends. The sky / background counts as this far away.");
        this->heightFogDensity->setDescription("Extra density of the ground fog. 0 disables it.");
        this->heightFogStart->setDescription("World space height below which the ground fog has its full density.");
        this->heightFogEnd->setDescription("World space height above which the ground fog is gone.");
        this->fogColor->setDescription("Colour of the fog.");
        this->fogSkyBlend->setDescription("How much fog the sky / background (pixels without depth) gets. 0 = none, 1 = full fog.");
        this->noiseAmount->setDescription("How patchy the fog is. 0 = smooth, 1 = strong wisps.");
        this->noiseScale->setDescription("Frequency of the wisps. Smaller values give bigger clouds.");
        this->windVelocity->setDescription("World units per second the wisps drift.");
        this->steps->setDescription("Ray march steps per pixel. More steps are smoother, but cost performance (e.g. 8 on the Steam Deck, 16 on a desktop).");

        this->cloudDensity->setConstraints(0.0f, 5.0f);
        this->cloudZStart->setConstraints(-10000.0f, 10000.0f);
        this->cloudZEnd->setConstraints(-10000.0f, 10000.0f);
        this->cloudMinY->setConstraints(-10000.0f, 10000.0f);
        this->cloudMaxY->setConstraints(-10000.0f, 10000.0f);
        this->cloudCoverage->setConstraints(0.0f, 1.0f);
        this->cloudSoftness->setConstraints(0.01f, 1.0f);
        this->cloudScale->setConstraints(0.001f, 10.0f);
        this->cloudSteps->setConstraints(2, 32);

        this->cloudDensity->setDescription("Density of the drifting fog banks (cloud layer) per world unit. 0 = no cloud layer. E.g. 0.6 thin banks, 2 hides blocks and enemies completely.");
        this->cloudZStart->setDescription("World space Z where the cloud layer begins. Together with 'Cloud Z End' it is a slab, e.g. between the camera and the play plane (order does not matter).");
        this->cloudZEnd->setDescription("World space Z where the cloud layer ends. Include the play plane, if blocks and enemies shall vanish inside the banks.");
        this->cloudMinY->setDescription("World space height where the cloud layer starts (soft edge). If 'Cloud Max Y' is not above 'Cloud Min Y', the layer has no height limit.");
        this->cloudMaxY->setDescription("World space height where the cloud layer ends (soft edge). Equal to 'Cloud Min Y' = no height limit.");
        this->cloudCoverage->setDescription("Noise threshold of the banks. Higher values give fewer, smaller banks with larger gaps, 0 = everything covered.");
        this->cloudSoftness->setDescription("How soft the edges of the banks are. Small values give sharp edged banks.");
        this->cloudScale->setDescription("Frequency of the banks. Smaller values give bigger banks (0.12 = banks of about 8 world units).");
        this->cloudWindVelocity->setDescription("World units per second the banks drift. X moves them along the level, Z lets them slowly change their shape.");
        this->cloudColor->setDescription("Colour of the fog banks.");
        this->cloudSteps->setDescription("Ray march steps through the cloud layer per pixel. Only pixels whose ray crosses the slab pay for it (e.g. 6 on the Steam Deck, 10 on a desktop).");

        this->scatterIntensity->setConstraints(0.0f, 20.0f);
        this->scatterRadius->setConstraints(0.5f, 25.0f);
        this->scatterBlurWeight->setConstraints(0.0f, 1.0f);
        this->scatterThreshold->setConstraints(0.0f, 1000.0f);
        this->scatterFade->setConstraints(0.05f, 8.0f);
        this->scatterBase->setConstraints(0.0f, 1.0f);
        this->lightGlowIntensity->setConstraints(0.0f, 50.0f);
        this->lightGlowSize->setConstraints(0.02f, 20.0f);
        this->lightGlowRange->setConstraints(0.1f, 200.0f);

        this->scatterTint->addUserData(GameObject::AttrActionColorDialog());

        this->scatterIntensity->setDescription("Multi scatter: strength of the halo that bright things get inside the fog (light is spread by the fog). 0 = multi scatter off (also no blur). E.g. 0.5 soft, 2 strong.");
        this->scatterRadius->setDescription("Multi scatter: size of the blur in percent of the screen height. Bigger values give wider halos.");
        this->scatterBlurWeight->setDescription("Multi scatter: how much of what lies behind the fog is replaced by the blurred image. 0 = stays sharp, 1 = fully blurred in thick fog.");
        this->scatterThreshold->setDescription("Multi scatter: brightness (luminance, HDR units) below which nothing glows. 0 = all light scatters, higher values = only bright lights (torches, lava) glow.");
        this->scatterTint->setDescription("Multi scatter: colour the halo is multiplied with.");
        this->scatterFade->setDescription("Multi scatter: how fast the scatter grows with the fog amount (exponent). 1 = linear, smaller values = halos already in thin fog.");
        this->scatterBase->setDescription("Multi scatter: amount that is always there, even without fog (0..1). Works like a soft bloom.");
        this->lightGlowIntensity->setDescription("Light glow: halo around every point light (LightPointComponent), e.g. torches. Peak brightness = light colour * power scale * intensity. "
                                                 "Works without fog too (set both fog densities to 0). The 16 lights nearest to the camera glow. 0 = off.");
        this->lightGlowSize->setDescription("Light glow: size of the bright core of the halo in world units. Smaller values give a small, intense core.");
        this->lightGlowRange->setDescription("Light glow: world distance from the light at which the halo has faded out completely.");
    }

    CompositorEffectFogComponent::~CompositorEffectFogComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectFogComponent] Destructor for game object: " + this->gameObjectPtr->getName());

        this->fogPass = nullptr;
    }

    bool CompositorEffectFogComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        // Read by name in any order: older scenes only have the first seven attributes.
        while (nullptr != propertyElement)
        {
            const Ogre::String name = XMLConverter::getAttrib(propertyElement, "name");

            if (name == AttrDepthFogDensity())
            {
                this->depthFogDensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrDepthFogStart())
            {
                this->depthFogStart->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrMaxDistance())
            {
                this->maxDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrHeightFogDensity())
            {
                this->heightFogDensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrHeightFogStart())
            {
                this->heightFogStart->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrHeightFogEnd())
            {
                this->heightFogEnd->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrFogColor())
            {
                this->fogColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            }
            else if (name == AttrFogSkyBlend())
            {
                this->fogSkyBlend->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrNoiseAmount())
            {
                this->noiseAmount->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrNoiseScale())
            {
                this->noiseScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrWindVelocity())
            {
                this->windVelocity->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            }
            else if (name == AttrSteps())
            {
                this->steps->setValue(XMLConverter::getAttribInt(propertyElement, "data"));
            }
            else if (name == AttrCloudDensity())
            {
                this->cloudDensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudZStart())
            {
                this->cloudZStart->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudZEnd())
            {
                this->cloudZEnd->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudMinY())
            {
                this->cloudMinY->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudMaxY())
            {
                this->cloudMaxY->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudCoverage())
            {
                this->cloudCoverage->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudSoftness())
            {
                this->cloudSoftness->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudScale())
            {
                this->cloudScale->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrCloudWindVelocity())
            {
                this->cloudWindVelocity->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            }
            else if (name == AttrCloudColor())
            {
                this->cloudColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            }
            else if (name == AttrCloudSteps())
            {
                this->cloudSteps->setValue(XMLConverter::getAttribInt(propertyElement, "data"));
            }
            else if (name == AttrScatterIntensity())
            {
                this->scatterIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrScatterRadius())
            {
                this->scatterRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrScatterBlurWeight())
            {
                this->scatterBlurWeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrScatterThreshold())
            {
                this->scatterThreshold->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrScatterTint())
            {
                this->scatterTint->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            }
            else if (name == AttrScatterFade())
            {
                this->scatterFade->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrScatterBase())
            {
                this->scatterBase->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrLightGlowIntensity())
            {
                this->lightGlowIntensity->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrLightGlowSize())
            {
                this->lightGlowSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else if (name == AttrLightGlowRange())
            {
                this->lightGlowRange->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            }
            else
            {
                break;
            }
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectFogComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectFogComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectFogComponent] Init for game object: " + this->gameObjectPtr->getName());

        // The MSAA variant is picked in enableEffect, as soon as the workspace is known.
        this->resolvePass(this->isWorkspaceMsaa());
        if (nullptr == this->fogPass)
        {
            return false;
        }

        return success;
    }

    void CompositorEffectFogComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
    }

    bool CompositorEffectFogComponent::connect(void)
    {
        CompositorEffectBaseComponent::connect();

        this->cameraWarningLogged = false;
        this->collectGlowLights();
        return true;
    }

    bool CompositorEffectFogComponent::disconnect(void)
    {
        CompositorEffectBaseComponent::disconnect();
        // The editor gets the lights of the scene again at the next update, lights may have been deleted meanwhile.
        this->glowLights.clear();
        this->glowLightsRefreshTimer = 0.0f;
        return true;
    }

    void CompositorEffectFogComponent::collectGlowLights(void)
    {
        this->glowLights.clear();

        if (this->lightGlowIntensity->getReal() <= 0.0f)
        {
            return;
        }

        std::vector<GameObjectPtr> lightGameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromComponent(LightPointComponent::getStaticClassName());
        for (const auto& lightGameObjectPtr : lightGameObjects)
        {
            if (nullptr == lightGameObjectPtr)
            {
                continue;
            }
            boost::weak_ptr<LightPointComponent> lightCompWeakPtr = lightGameObjectPtr->getComponent<LightPointComponent>();
            if (false == lightCompWeakPtr.expired())
            {
                this->glowLights.emplace_back(lightCompWeakPtr);
            }
        }
    }

    bool CompositorEffectFogComponent::isWorkspaceMsaa(void) const
    {
        GameObjectPtr workspaceGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->workspaceGameObjectId->getULong());
        if (nullptr == workspaceGameObjectPtr)
        {
            return false;
        }
        auto workspaceCompPtr = NOWA::makeStrongPtr(workspaceGameObjectPtr->getComponent<WorkspaceBaseComponent>());
        if (nullptr == workspaceCompPtr)
        {
            return false;
        }
        // Same as msaaLevel of the workspace: with MSAA its depthTexture is multisampled.
        return true == workspaceCompPtr->getUseMSAA() && workspaceCompPtr->getMSAA() > 1;
    }

    void CompositorEffectFogComponent::resolvePass(bool msaa)
    {
        const Ogre::String materialName = (true == msaa) ? "Postprocess/FogMsaa" : "Postprocess/Fog";
        this->fogMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);

        if (true == this->fogMaterial.isNull())
        {
            this->fogPass = nullptr;
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectFogComponent] Material not found: '" + materialName + "'");
            return;
        }

        this->fogPass = this->fogMaterial->getTechnique(0)->getPass(0);

        // The two blur passes of the multi scatter chain, both nodes (Fog, FogMsaa) use the same materials.
        this->scatterBlurPassH = nullptr;
        this->scatterBlurPassV = nullptr;
        Ogre::MaterialPtr blurMaterialH = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/FogScatterBlurH");
        Ogre::MaterialPtr blurMaterialV = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/FogScatterBlurV");
        if (false == blurMaterialH.isNull() && false == blurMaterialV.isNull())
        {
            this->scatterBlurPassH = blurMaterialH->getTechnique(0)->getPass(0);
            this->scatterBlurPassV = blurMaterialV->getTechnique(0)->getPass(0);
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectFogComponent] Materials 'Postprocess/FogScatterBlurH' / 'Postprocess/FogScatterBlurV' not found, the multi scatter has no blur.");
        }
    }

    Ogre::Camera* CompositorEffectFogComponent::resolveCamera(void) const
    {
        // Every frame from the workspace game object, not the cached camera: that is cleared in disconnect and only set again when
        // the workspace enables the effect, so the fog lost its camera after the first simulation stop.
        GameObjectPtr workspaceGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->workspaceGameObjectId->getULong());
        if (nullptr == workspaceGameObjectPtr)
        {
            return nullptr;
        }
        auto cameraCompPtr = NOWA::makeStrongPtr(workspaceGameObjectPtr->getComponent<CameraComponent>());
        if (nullptr == cameraCompPtr)
        {
            return nullptr;
        }
        return cameraCompPtr->getCamera();
    }

    void CompositorEffectFogComponent::enableEffect(const Ogre::String& effectName, bool enabled)
    {
        // An MSAA workspace has a multisampled depthTexture, which needs its own shader (node FogMsaa).
        const bool msaa = this->isWorkspaceMsaa();
        const Ogre::String usedNode = (true == msaa) ? "FogMsaa" : "Fog";
        const Ogre::String unusedNode = (true == msaa) ? "Fog" : "FogMsaa";

        this->effectName = usedNode;
        this->resolvePass(msaa);

        CompositorEffectBaseComponent::enableEffect(unusedNode, false);
        CompositorEffectBaseComponent::enableEffect(usedNode, enabled);
    }

    void CompositorEffectFogComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        const Ogre::String& name = attribute->getName();

        if (name == AttrDepthFogDensity())
        {
            this->setDepthFogDensity(attribute->getReal());
        }
        else if (name == AttrDepthFogStart())
        {
            this->setDepthFogStart(attribute->getReal());
        }
        else if (name == AttrMaxDistance())
        {
            this->setMaxDistance(attribute->getReal());
        }
        else if (name == AttrHeightFogDensity())
        {
            this->setHeightFogDensity(attribute->getReal());
        }
        else if (name == AttrHeightFogStart())
        {
            this->setHeightFogStart(attribute->getReal());
        }
        else if (name == AttrHeightFogEnd())
        {
            this->setHeightFogEnd(attribute->getReal());
        }
        else if (name == AttrFogColor())
        {
            this->setFogColor(attribute->getVector3());
        }
        else if (name == AttrFogSkyBlend())
        {
            this->setFogSkyBlend(attribute->getReal());
        }
        else if (name == AttrNoiseAmount())
        {
            this->setNoiseAmount(attribute->getReal());
        }
        else if (name == AttrNoiseScale())
        {
            this->setNoiseScale(attribute->getReal());
        }
        else if (name == AttrWindVelocity())
        {
            this->setWindVelocity(attribute->getVector3());
        }
        else if (name == AttrSteps())
        {
            this->setSteps(attribute->getInt());
        }
        else if (name == AttrCloudDensity())
        {
            this->setCloudDensity(attribute->getReal());
        }
        else if (name == AttrCloudZStart())
        {
            this->setCloudZStart(attribute->getReal());
        }
        else if (name == AttrCloudZEnd())
        {
            this->setCloudZEnd(attribute->getReal());
        }
        else if (name == AttrCloudMinY())
        {
            this->setCloudMinY(attribute->getReal());
        }
        else if (name == AttrCloudMaxY())
        {
            this->setCloudMaxY(attribute->getReal());
        }
        else if (name == AttrCloudCoverage())
        {
            this->setCloudCoverage(attribute->getReal());
        }
        else if (name == AttrCloudSoftness())
        {
            this->setCloudSoftness(attribute->getReal());
        }
        else if (name == AttrCloudScale())
        {
            this->setCloudScale(attribute->getReal());
        }
        else if (name == AttrCloudWindVelocity())
        {
            this->setCloudWindVelocity(attribute->getVector3());
        }
        else if (name == AttrCloudColor())
        {
            this->setCloudColor(attribute->getVector3());
        }
        else if (name == AttrCloudSteps())
        {
            this->setCloudSteps(attribute->getInt());
        }
        else if (name == AttrScatterIntensity())
        {
            this->setScatterIntensity(attribute->getReal());
        }
        else if (name == AttrScatterRadius())
        {
            this->setScatterRadius(attribute->getReal());
        }
        else if (name == AttrScatterBlurWeight())
        {
            this->setScatterBlurWeight(attribute->getReal());
        }
        else if (name == AttrScatterThreshold())
        {
            this->setScatterThreshold(attribute->getReal());
        }
        else if (name == AttrScatterTint())
        {
            this->setScatterTint(attribute->getVector3());
        }
        else if (name == AttrScatterFade())
        {
            this->setScatterFade(attribute->getReal());
        }
        else if (name == AttrScatterBase())
        {
            this->setScatterBase(attribute->getReal());
        }
        else if (name == AttrLightGlowIntensity())
        {
            this->setLightGlowIntensity(attribute->getReal());
        }
        else if (name == AttrLightGlowSize())
        {
            this->setLightGlowSize(attribute->getReal());
        }
        else if (name == AttrLightGlowRange())
        {
            this->setLightGlowRange(attribute->getReal());
        }
    }

    void CompositorEffectFogComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        auto writeProperty = [&](const char* type, const Ogre::String& name, const Ogre::String& value)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", type));
            p->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, name)));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, value)));
            propertiesXML->append_node(p);
        };

        writeProperty("6", AttrDepthFogDensity(), Ogre::StringConverter::toString(this->depthFogDensity->getReal()));
        writeProperty("6", AttrDepthFogStart(), Ogre::StringConverter::toString(this->depthFogStart->getReal()));
        writeProperty("6", AttrHeightFogDensity(), Ogre::StringConverter::toString(this->heightFogDensity->getReal()));
        writeProperty("6", AttrHeightFogStart(), Ogre::StringConverter::toString(this->heightFogStart->getReal()));
        writeProperty("6", AttrHeightFogEnd(), Ogre::StringConverter::toString(this->heightFogEnd->getReal()));
        writeProperty("9", AttrFogColor(), Ogre::StringConverter::toString(this->fogColor->getVector3()));
        writeProperty("6", AttrFogSkyBlend(), Ogre::StringConverter::toString(this->fogSkyBlend->getReal()));
        writeProperty("6", AttrMaxDistance(), Ogre::StringConverter::toString(this->maxDistance->getReal()));
        writeProperty("6", AttrNoiseAmount(), Ogre::StringConverter::toString(this->noiseAmount->getReal()));
        writeProperty("6", AttrNoiseScale(), Ogre::StringConverter::toString(this->noiseScale->getReal()));
        writeProperty("9", AttrWindVelocity(), Ogre::StringConverter::toString(this->windVelocity->getVector3()));
        writeProperty("2", AttrSteps(), Ogre::StringConverter::toString(this->steps->getInt()));
        writeProperty("6", AttrCloudDensity(), Ogre::StringConverter::toString(this->cloudDensity->getReal()));
        writeProperty("6", AttrCloudZStart(), Ogre::StringConverter::toString(this->cloudZStart->getReal()));
        writeProperty("6", AttrCloudZEnd(), Ogre::StringConverter::toString(this->cloudZEnd->getReal()));
        writeProperty("6", AttrCloudMinY(), Ogre::StringConverter::toString(this->cloudMinY->getReal()));
        writeProperty("6", AttrCloudMaxY(), Ogre::StringConverter::toString(this->cloudMaxY->getReal()));
        writeProperty("6", AttrCloudCoverage(), Ogre::StringConverter::toString(this->cloudCoverage->getReal()));
        writeProperty("6", AttrCloudSoftness(), Ogre::StringConverter::toString(this->cloudSoftness->getReal()));
        writeProperty("6", AttrCloudScale(), Ogre::StringConverter::toString(this->cloudScale->getReal()));
        writeProperty("9", AttrCloudWindVelocity(), Ogre::StringConverter::toString(this->cloudWindVelocity->getVector3()));
        writeProperty("9", AttrCloudColor(), Ogre::StringConverter::toString(this->cloudColor->getVector3()));
        writeProperty("2", AttrCloudSteps(), Ogre::StringConverter::toString(this->cloudSteps->getInt()));
        writeProperty("6", AttrScatterIntensity(), Ogre::StringConverter::toString(this->scatterIntensity->getReal()));
        writeProperty("6", AttrScatterRadius(), Ogre::StringConverter::toString(this->scatterRadius->getReal()));
        writeProperty("6", AttrScatterBlurWeight(), Ogre::StringConverter::toString(this->scatterBlurWeight->getReal()));
        writeProperty("6", AttrScatterThreshold(), Ogre::StringConverter::toString(this->scatterThreshold->getReal()));
        writeProperty("9", AttrScatterTint(), Ogre::StringConverter::toString(this->scatterTint->getVector3()));
        writeProperty("6", AttrScatterFade(), Ogre::StringConverter::toString(this->scatterFade->getReal()));
        writeProperty("6", AttrScatterBase(), Ogre::StringConverter::toString(this->scatterBase->getReal()));
        writeProperty("6", AttrLightGlowIntensity(), Ogre::StringConverter::toString(this->lightGlowIntensity->getReal()));
        writeProperty("6", AttrLightGlowSize(), Ogre::StringConverter::toString(this->lightGlowSize->getReal()));
        writeProperty("6", AttrLightGlowRange(), Ogre::StringConverter::toString(this->lightGlowRange->getReal()));
    }

    Ogre::String CompositorEffectFogComponent::getClassName(void) const
    {
        return "CompositorEffectFogComponent";
    }

    Ogre::String CompositorEffectFogComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    // -----------------------------------------------------------------------
    // Per-frame update - pushes everything to the shader
    // -----------------------------------------------------------------------

    void CompositorEffectFogComponent::update(Ogre::Real dt, bool notSimulating)
    {
        this->fogTime += dt;
        // Keeps the float precise enough for the noise, the wrap is not visible (the wind offset just jumps once in hours).
        if (this->fogTime > 3600.0f)
        {
            this->fogTime -= 3600.0f;
        }

        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";

        Ogre::Camera* camera = this->resolveCamera();
        if (nullptr == this->fogPass || nullptr == camera)
        {
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
            if (nullptr == camera && false == this->cameraWarningLogged)
            {
                this->cameraWarningLogged = true;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[CompositorEffectFogComponent] No camera on the workspace game object (WorkspaceGameObjectId), the fog is not drawn. Game object: " + this->gameObjectPtr->getName());
            }
            return;
        }

        Ogre::Pass* pass = this->fogPass;
        const Ogre::Real time = this->fogTime;
        const Ogre::Real depthDensity = this->depthFogDensity->getReal();
        const Ogre::Real depthStart = this->depthFogStart->getReal();
        const Ogre::Real distance = this->maxDistance->getReal();
        const Ogre::Real heightDensity = this->heightFogDensity->getReal();
        const Ogre::Real heightStart = this->heightFogStart->getReal();
        const Ogre::Real heightEnd = this->heightFogEnd->getReal();
        const Ogre::Vector3 color = this->fogColor->getVector3();
        const Ogre::Real skyBlend = this->fogSkyBlend->getReal();
        const Ogre::Real noise = this->noiseAmount->getReal();
        const Ogre::Real scale = this->noiseScale->getReal();
        const Ogre::Vector3 wind = this->windVelocity->getVector3();
        const Ogre::Real stepCount = static_cast<Ogre::Real>(this->steps->getInt());

        // Cloud layer values in one block, keeps the capture list short.
        struct CloudValues
        {
            Ogre::Real density;
            Ogre::Real zStart;
            Ogre::Real zEnd;
            Ogre::Real minY;
            Ogre::Real maxY;
            Ogre::Real coverage;
            Ogre::Real softness;
            Ogre::Real scale;
            Ogre::Vector3 wind;
            Ogre::Vector3 color;
            Ogre::Real stepCount;
        };
        CloudValues clouds;
        clouds.density = this->cloudDensity->getReal();
        clouds.zStart = this->cloudZStart->getReal();
        clouds.zEnd = this->cloudZEnd->getReal();
        clouds.minY = this->cloudMinY->getReal();
        clouds.maxY = this->cloudMaxY->getReal();
        clouds.coverage = this->cloudCoverage->getReal();
        clouds.softness = this->cloudSoftness->getReal();
        clouds.scale = this->cloudScale->getReal();
        clouds.wind = this->cloudWindVelocity->getVector3();
        clouds.color = this->cloudColor->getVector3();
        clouds.stepCount = static_cast<Ogre::Real>(this->cloudSteps->getInt());

        // Multi scatter values in one block as well.
        struct ScatterValues
        {
            Ogre::Real intensity;
            Ogre::Real blurWeight;
            Ogre::Real threshold;
            Ogre::Vector3 tint;
            Ogre::Real fade;
            Ogre::Real base;
            Ogre::Real blurStep;
            Ogre::Pass* blurPassH;
            Ogre::Pass* blurPassV;
        };
        ScatterValues scatter;
        scatter.intensity = this->scatterIntensity->getReal();
        scatter.blurWeight = this->scatterBlurWeight->getReal();
        scatter.threshold = this->scatterThreshold->getReal();
        scatter.tint = this->scatterTint->getVector3();
        scatter.fade = this->scatterFade->getReal();
        scatter.base = this->scatterBase->getReal();
        // Radius is the halo size in percent of the screen height (about two sigma). The chain blurs twice (horizontal + vertical) with a
        // 9 tap gaussian of sigma 2 taps, so one tap is radius / 100 / 2 / (2 * sqrt(2)) of the screen height.
        scatter.blurStep = this->scatterRadius->getReal() * 0.01f / 5.657f;
        scatter.blurPassH = this->scatterBlurPassH;
        scatter.blurPassV = this->scatterBlurPassV;

        // Light glow: the nearest point lights to the camera, position + fade range and colour * power + core size.
        struct GlowValues
        {
            Ogre::Real intensity;
            Ogre::Real count;
            std::array<float, MAX_GLOW_LIGHTS * 4> positions;
            std::array<float, MAX_GLOW_LIGHTS * 4> colors;
        };
        GlowValues glow;
        glow.intensity = this->lightGlowIntensity->getReal();
        glow.count = 0.0f;
        glow.positions.fill(0.0f);
        glow.colors.fill(0.0f);

        if (glow.intensity > 0.0f)
        {
            // Once per second (and at the first frame) the lights of the scene are collected again, so new or deleted lights are noticed.
            this->glowLightsRefreshTimer -= dt;
            if (this->glowLightsRefreshTimer <= 0.0f)
            {
                this->glowLightsRefreshTimer = 1.0f;
                this->collectGlowLights();
            }

            Ogre::Vector3 cameraPosition = Ogre::Vector3::ZERO;
            GameObjectPtr cameraGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->workspaceGameObjectId->getULong());
            if (nullptr != cameraGameObjectPtr)
            {
                cameraPosition = cameraGameObjectPtr->getPosition();
            }

            const Ogre::Real maxLightDistanceSquared = distance * distance;
            const Ogre::Real glowRange = this->lightGlowRange->getReal();
            const Ogre::Real glowSize = this->lightGlowSize->getReal();

            struct GlowCandidate
            {
                Ogre::Real distanceSquared;
                Ogre::Vector3 position;
                Ogre::Vector3 color;
            };
            std::vector<GlowCandidate> candidates;
            candidates.reserve(this->glowLights.size());

            for (const auto& lightWeakPtr : this->glowLights)
            {
                auto lightCompPtr = NOWA::makeStrongPtr(lightWeakPtr);
                if (nullptr == lightCompPtr || nullptr == lightCompPtr->getOwner() || false == lightCompPtr->isActivated())
                {
                    continue;
                }

                const Ogre::Vector3 lightPosition = lightCompPtr->getOwner()->getPosition();
                const Ogre::Real distanceSquared = lightPosition.squaredDistance(cameraPosition);
                if (distanceSquared > maxLightDistanceSquared)
                {
                    continue;
                }

                GlowCandidate candidate;
                candidate.distanceSquared = distanceSquared;
                candidate.position = lightPosition;
                // getCurrentPowerScale includes the flicker, so the halo flickers with the light.
                candidate.color = lightCompPtr->getDiffuseColor() * lightCompPtr->getCurrentPowerScale();
                candidates.emplace_back(candidate);
            }

            const size_t usedCount = std::min(candidates.size(), static_cast<size_t>(MAX_GLOW_LIGHTS));
            std::partial_sort(candidates.begin(), candidates.begin() + usedCount, candidates.end(),
                [](const GlowCandidate& a, const GlowCandidate& b)
                {
                    return a.distanceSquared < b.distanceSquared;
                });

            for (size_t i = 0; i < usedCount; ++i)
            {
                glow.positions[i * 4 + 0] = candidates[i].position.x;
                glow.positions[i * 4 + 1] = candidates[i].position.y;
                glow.positions[i * 4 + 2] = candidates[i].position.z;
                glow.positions[i * 4 + 3] = glowRange;
                glow.colors[i * 4 + 0] = candidates[i].color.x;
                glow.colors[i * 4 + 1] = candidates[i].color.y;
                glow.colors[i * 4 + 2] = candidates[i].color.z;
                glow.colors[i * 4 + 3] = glowSize;
            }
            glow.count = static_cast<Ogre::Real>(usedCount);
        }

        auto closureFunction = [pass, camera, time, depthDensity, depthStart, distance, heightDensity, heightStart, heightEnd, color, skyBlend, noise, scale, wind, stepCount, clouds, scatter, glow](Ogre::Real /*renderDt*/)
        {
            Ogre::GpuProgramParametersSharedPtr params = pass->getFragmentProgramParameters();
            // A uniform the compiler optimised away must not throw.
            params->setIgnoreMissingParams(true);

            // Inverse view-projection: world pos = invVP * ndcPos
            const Ogre::Matrix4 invViewProj = (camera->getProjectionMatrixWithRSDepth() * camera->getViewMatrix()).inverse();
            params->setNamedConstant("invViewProjMatrix", invViewProj);
            params->setNamedConstant("cameraPosition", camera->getDerivedPosition());
            params->setNamedConstant("fogTime", time);

            params->setNamedConstant("depthFogDensity", depthDensity);
            params->setNamedConstant("depthFogStart", depthStart);
            params->setNamedConstant("maxDistance", distance);

            params->setNamedConstant("heightFogDensity", heightDensity);
            params->setNamedConstant("heightFogStart", heightStart);
            params->setNamedConstant("heightFogEnd", heightEnd);

            params->setNamedConstant("fogColor", color);
            params->setNamedConstant("fogSkyBlend", skyBlend);

            params->setNamedConstant("noiseAmount", noise);
            params->setNamedConstant("noiseScale", scale);
            params->setNamedConstant("windVelocity", wind);
            params->setNamedConstant("stepCount", stepCount);

            params->setNamedConstant("cloudDensity", clouds.density);
            params->setNamedConstant("cloudZStart", clouds.zStart);
            params->setNamedConstant("cloudZEnd", clouds.zEnd);
            params->setNamedConstant("cloudMinY", clouds.minY);
            params->setNamedConstant("cloudMaxY", clouds.maxY);
            params->setNamedConstant("cloudCoverage", clouds.coverage);
            params->setNamedConstant("cloudSoftness", clouds.softness);
            params->setNamedConstant("cloudScale", clouds.scale);
            params->setNamedConstant("cloudWindVelocity", clouds.wind);
            params->setNamedConstant("cloudColor", clouds.color);
            params->setNamedConstant("cloudStepCount", clouds.stepCount);

            params->setNamedConstant("scatterIntensity", scatter.intensity);
            params->setNamedConstant("scatterBlurWeight", scatter.blurWeight);
            params->setNamedConstant("scatterThreshold", scatter.threshold);
            params->setNamedConstant("scatterTint", scatter.tint);
            params->setNamedConstant("scatterFade", scatter.fade);
            params->setNamedConstant("scatterBase", scatter.base);

            params->setNamedConstant("glowIntensity", glow.intensity);
            params->setNamedConstant("glowLightCount", glow.count);
            params->setNamedConstant("glowLightPos", glow.positions.data(), MAX_GLOW_LIGHTS, 4);
            params->setNamedConstant("glowLightColor", glow.colors.data(), MAX_GLOW_LIGHTS, 4);

            // Blur width of the scatter chain, in screen height units per tap.
            if (nullptr != scatter.blurPassH && nullptr != scatter.blurPassV)
            {
                Ogre::GpuProgramParametersSharedPtr blurParamsH = scatter.blurPassH->getFragmentProgramParameters();
                blurParamsH->setIgnoreMissingParams(true);
                blurParamsH->setNamedConstant("blurStep", scatter.blurStep);

                Ogre::GpuProgramParametersSharedPtr blurParamsV = scatter.blurPassV->getFragmentProgramParameters();
                blurParamsV->setIgnoreMissingParams(true);
                blurParamsV->setNamedConstant("blurStep", scatter.blurStep);
            }
        };

        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
    }

    // -----------------------------------------------------------------------
    // Setters / getters: the values reach the shader in the next update()
    // -----------------------------------------------------------------------

    void CompositorEffectFogComponent::setDepthFogDensity(Ogre::Real density)
    {
        this->depthFogDensity->setValue(density);
    }

    Ogre::Real CompositorEffectFogComponent::getDepthFogDensity(void) const
    {
        return this->depthFogDensity->getReal();
    }

    void CompositorEffectFogComponent::setDepthFogStart(Ogre::Real start)
    {
        this->depthFogStart->setValue(start);
    }

    Ogre::Real CompositorEffectFogComponent::getDepthFogStart(void) const
    {
        return this->depthFogStart->getReal();
    }

    void CompositorEffectFogComponent::setMaxDistance(Ogre::Real maxDistance)
    {
        this->maxDistance->setValue(maxDistance);
    }

    Ogre::Real CompositorEffectFogComponent::getMaxDistance(void) const
    {
        return this->maxDistance->getReal();
    }

    void CompositorEffectFogComponent::setHeightFogDensity(Ogre::Real density)
    {
        this->heightFogDensity->setValue(density);
    }

    Ogre::Real CompositorEffectFogComponent::getHeightFogDensity(void) const
    {
        return this->heightFogDensity->getReal();
    }

    void CompositorEffectFogComponent::setHeightFogStart(Ogre::Real worldY)
    {
        this->heightFogStart->setValue(worldY);
    }

    Ogre::Real CompositorEffectFogComponent::getHeightFogStart(void) const
    {
        return this->heightFogStart->getReal();
    }

    void CompositorEffectFogComponent::setHeightFogEnd(Ogre::Real worldY)
    {
        this->heightFogEnd->setValue(worldY);
    }

    Ogre::Real CompositorEffectFogComponent::getHeightFogEnd(void) const
    {
        return this->heightFogEnd->getReal();
    }

    void CompositorEffectFogComponent::setFogColor(const Ogre::Vector3& color)
    {
        this->fogColor->setValue(color);
    }

    Ogre::Vector3 CompositorEffectFogComponent::getFogColor(void) const
    {
        return this->fogColor->getVector3();
    }

    void CompositorEffectFogComponent::setFogSkyBlend(Ogre::Real blend)
    {
        this->fogSkyBlend->setValue(blend);
    }

    Ogre::Real CompositorEffectFogComponent::getFogSkyBlend(void) const
    {
        return this->fogSkyBlend->getReal();
    }

    void CompositorEffectFogComponent::setNoiseAmount(Ogre::Real amount)
    {
        this->noiseAmount->setValue(amount);
    }

    Ogre::Real CompositorEffectFogComponent::getNoiseAmount(void) const
    {
        return this->noiseAmount->getReal();
    }

    void CompositorEffectFogComponent::setNoiseScale(Ogre::Real scale)
    {
        this->noiseScale->setValue(scale);
    }

    Ogre::Real CompositorEffectFogComponent::getNoiseScale(void) const
    {
        return this->noiseScale->getReal();
    }

    void CompositorEffectFogComponent::setWindVelocity(const Ogre::Vector3& velocity)
    {
        this->windVelocity->setValue(velocity);
    }

    Ogre::Vector3 CompositorEffectFogComponent::getWindVelocity(void) const
    {
        return this->windVelocity->getVector3();
    }

    void CompositorEffectFogComponent::setSteps(int steps)
    {
        this->steps->setValue(std::max(4, std::min(64, steps)));
    }

    int CompositorEffectFogComponent::getSteps(void) const
    {
        return this->steps->getInt();
    }

    void CompositorEffectFogComponent::setCloudDensity(Ogre::Real value)
    {
        this->cloudDensity->setValue(std::max(0.0f, std::min(5.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getCloudDensity(void) const
    {
        return this->cloudDensity->getReal();
    }

    void CompositorEffectFogComponent::setCloudZStart(Ogre::Real value)
    {
        this->cloudZStart->setValue(value);
    }

    Ogre::Real CompositorEffectFogComponent::getCloudZStart(void) const
    {
        return this->cloudZStart->getReal();
    }

    void CompositorEffectFogComponent::setCloudZEnd(Ogre::Real value)
    {
        this->cloudZEnd->setValue(value);
    }

    Ogre::Real CompositorEffectFogComponent::getCloudZEnd(void) const
    {
        return this->cloudZEnd->getReal();
    }

    void CompositorEffectFogComponent::setCloudMinY(Ogre::Real value)
    {
        this->cloudMinY->setValue(value);
    }

    Ogre::Real CompositorEffectFogComponent::getCloudMinY(void) const
    {
        return this->cloudMinY->getReal();
    }

    void CompositorEffectFogComponent::setCloudMaxY(Ogre::Real value)
    {
        this->cloudMaxY->setValue(value);
    }

    Ogre::Real CompositorEffectFogComponent::getCloudMaxY(void) const
    {
        return this->cloudMaxY->getReal();
    }

    void CompositorEffectFogComponent::setCloudCoverage(Ogre::Real value)
    {
        this->cloudCoverage->setValue(std::max(0.0f, std::min(1.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getCloudCoverage(void) const
    {
        return this->cloudCoverage->getReal();
    }

    void CompositorEffectFogComponent::setCloudSoftness(Ogre::Real value)
    {
        this->cloudSoftness->setValue(std::max(0.01f, std::min(1.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getCloudSoftness(void) const
    {
        return this->cloudSoftness->getReal();
    }

    void CompositorEffectFogComponent::setCloudScale(Ogre::Real value)
    {
        this->cloudScale->setValue(std::max(0.001f, std::min(10.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getCloudScale(void) const
    {
        return this->cloudScale->getReal();
    }

    void CompositorEffectFogComponent::setCloudWindVelocity(const Ogre::Vector3& value)
    {
        this->cloudWindVelocity->setValue(value);
    }

    Ogre::Vector3 CompositorEffectFogComponent::getCloudWindVelocity(void) const
    {
        return this->cloudWindVelocity->getVector3();
    }

    void CompositorEffectFogComponent::setCloudColor(const Ogre::Vector3& value)
    {
        this->cloudColor->setValue(value);
    }

    Ogre::Vector3 CompositorEffectFogComponent::getCloudColor(void) const
    {
        return this->cloudColor->getVector3();
    }

    void CompositorEffectFogComponent::setCloudSteps(int value)
    {
        this->cloudSteps->setValue(std::max(2, std::min(32, value)));
    }

    int CompositorEffectFogComponent::getCloudSteps(void) const
    {
        return this->cloudSteps->getInt();
    }

    void CompositorEffectFogComponent::setScatterIntensity(Ogre::Real value)
    {
        this->scatterIntensity->setValue(std::max(0.0f, value));
    }

    Ogre::Real CompositorEffectFogComponent::getScatterIntensity(void) const
    {
        return this->scatterIntensity->getReal();
    }

    void CompositorEffectFogComponent::setScatterRadius(Ogre::Real value)
    {
        this->scatterRadius->setValue(std::max(0.5f, std::min(25.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getScatterRadius(void) const
    {
        return this->scatterRadius->getReal();
    }

    void CompositorEffectFogComponent::setScatterBlurWeight(Ogre::Real value)
    {
        this->scatterBlurWeight->setValue(std::max(0.0f, std::min(1.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getScatterBlurWeight(void) const
    {
        return this->scatterBlurWeight->getReal();
    }

    void CompositorEffectFogComponent::setScatterThreshold(Ogre::Real value)
    {
        this->scatterThreshold->setValue(std::max(0.0f, value));
    }

    Ogre::Real CompositorEffectFogComponent::getScatterThreshold(void) const
    {
        return this->scatterThreshold->getReal();
    }

    void CompositorEffectFogComponent::setScatterTint(const Ogre::Vector3& value)
    {
        this->scatterTint->setValue(value);
    }

    Ogre::Vector3 CompositorEffectFogComponent::getScatterTint(void) const
    {
        return this->scatterTint->getVector3();
    }

    void CompositorEffectFogComponent::setScatterFade(Ogre::Real value)
    {
        this->scatterFade->setValue(std::max(0.05f, std::min(8.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getScatterFade(void) const
    {
        return this->scatterFade->getReal();
    }

    void CompositorEffectFogComponent::setScatterBase(Ogre::Real value)
    {
        this->scatterBase->setValue(std::max(0.0f, std::min(1.0f, value)));
    }

    Ogre::Real CompositorEffectFogComponent::getScatterBase(void) const
    {
        return this->scatterBase->getReal();
    }

    void CompositorEffectFogComponent::setLightGlowIntensity(Ogre::Real value)
    {
        const bool wasOff = this->lightGlowIntensity->getReal() <= 0.0f;
        this->lightGlowIntensity->setValue(std::max(0.0f, value));
        if (true == wasOff && value > 0.0f)
        {
            // Collect the lights at the next update.
            this->glowLightsRefreshTimer = 0.0f;
        }
    }

    Ogre::Real CompositorEffectFogComponent::getLightGlowIntensity(void) const
    {
        return this->lightGlowIntensity->getReal();
    }

    void CompositorEffectFogComponent::setLightGlowSize(Ogre::Real value)
    {
        this->lightGlowSize->setValue(std::max(0.02f, value));
    }

    Ogre::Real CompositorEffectFogComponent::getLightGlowSize(void) const
    {
        return this->lightGlowSize->getReal();
    }

    void CompositorEffectFogComponent::setLightGlowRange(Ogre::Real value)
    {
        this->lightGlowRange->setValue(std::max(0.1f, value));
    }

    Ogre::Real CompositorEffectFogComponent::getLightGlowRange(void) const
    {
        return this->lightGlowRange->getReal();
    }

    CompositorEffectFogComponent* getCompositorEffectFogComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectFogComponent>(gameObject->getComponent<CompositorEffectFogComponent>()).get();
    }

    CompositorEffectFogComponent* getCompositorEffectFogComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectFogComponent>(gameObject->getComponentFromName<CompositorEffectFogComponent>(name)).get();
    }

    void CompositorEffectFogComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectFogComponent, GameObjectComponent>("CompositorEffectFogComponent")
                .def("setDepthFogDensity", &CompositorEffectFogComponent::setDepthFogDensity)
                .def("getDepthFogDensity", &CompositorEffectFogComponent::getDepthFogDensity)
                .def("setDepthFogStart", &CompositorEffectFogComponent::setDepthFogStart)
                .def("getDepthFogStart", &CompositorEffectFogComponent::getDepthFogStart)
                .def("setMaxDistance", &CompositorEffectFogComponent::setMaxDistance)
                .def("getMaxDistance", &CompositorEffectFogComponent::getMaxDistance)
                .def("setHeightFogDensity", &CompositorEffectFogComponent::setHeightFogDensity)
                .def("getHeightFogDensity", &CompositorEffectFogComponent::getHeightFogDensity)
                .def("setHeightFogStart", &CompositorEffectFogComponent::setHeightFogStart)
                .def("getHeightFogStart", &CompositorEffectFogComponent::getHeightFogStart)
                .def("setHeightFogEnd", &CompositorEffectFogComponent::setHeightFogEnd)
                .def("getHeightFogEnd", &CompositorEffectFogComponent::getHeightFogEnd)
                .def("setFogColor", &CompositorEffectFogComponent::setFogColor)
                .def("getFogColor", &CompositorEffectFogComponent::getFogColor)
                .def("setFogSkyBlend", &CompositorEffectFogComponent::setFogSkyBlend)
                .def("getFogSkyBlend", &CompositorEffectFogComponent::getFogSkyBlend)
                .def("setNoiseAmount", &CompositorEffectFogComponent::setNoiseAmount)
                .def("getNoiseAmount", &CompositorEffectFogComponent::getNoiseAmount)
                .def("setNoiseScale", &CompositorEffectFogComponent::setNoiseScale)
                .def("getNoiseScale", &CompositorEffectFogComponent::getNoiseScale)
                .def("setWindVelocity", &CompositorEffectFogComponent::setWindVelocity)
                .def("getWindVelocity", &CompositorEffectFogComponent::getWindVelocity)
                .def("setSteps", &CompositorEffectFogComponent::setSteps)
                .def("getSteps", &CompositorEffectFogComponent::getSteps)
                .def("setCloudDensity", &CompositorEffectFogComponent::setCloudDensity)
                .def("getCloudDensity", &CompositorEffectFogComponent::getCloudDensity)
                .def("setCloudZStart", &CompositorEffectFogComponent::setCloudZStart)
                .def("getCloudZStart", &CompositorEffectFogComponent::getCloudZStart)
                .def("setCloudZEnd", &CompositorEffectFogComponent::setCloudZEnd)
                .def("getCloudZEnd", &CompositorEffectFogComponent::getCloudZEnd)
                .def("setCloudMinY", &CompositorEffectFogComponent::setCloudMinY)
                .def("getCloudMinY", &CompositorEffectFogComponent::getCloudMinY)
                .def("setCloudMaxY", &CompositorEffectFogComponent::setCloudMaxY)
                .def("getCloudMaxY", &CompositorEffectFogComponent::getCloudMaxY)
                .def("setCloudCoverage", &CompositorEffectFogComponent::setCloudCoverage)
                .def("getCloudCoverage", &CompositorEffectFogComponent::getCloudCoverage)
                .def("setCloudSoftness", &CompositorEffectFogComponent::setCloudSoftness)
                .def("getCloudSoftness", &CompositorEffectFogComponent::getCloudSoftness)
                .def("setCloudScale", &CompositorEffectFogComponent::setCloudScale)
                .def("getCloudScale", &CompositorEffectFogComponent::getCloudScale)
                .def("setCloudWindVelocity", &CompositorEffectFogComponent::setCloudWindVelocity)
                .def("getCloudWindVelocity", &CompositorEffectFogComponent::getCloudWindVelocity)
                .def("setCloudColor", &CompositorEffectFogComponent::setCloudColor)
                .def("getCloudColor", &CompositorEffectFogComponent::getCloudColor)
                .def("setCloudSteps", &CompositorEffectFogComponent::setCloudSteps)
                .def("getCloudSteps", &CompositorEffectFogComponent::getCloudSteps)
                .def("setScatterIntensity", &CompositorEffectFogComponent::setScatterIntensity)
                .def("getScatterIntensity", &CompositorEffectFogComponent::getScatterIntensity)
                .def("setScatterRadius", &CompositorEffectFogComponent::setScatterRadius)
                .def("getScatterRadius", &CompositorEffectFogComponent::getScatterRadius)
                .def("setScatterBlurWeight", &CompositorEffectFogComponent::setScatterBlurWeight)
                .def("getScatterBlurWeight", &CompositorEffectFogComponent::getScatterBlurWeight)
                .def("setScatterThreshold", &CompositorEffectFogComponent::setScatterThreshold)
                .def("getScatterThreshold", &CompositorEffectFogComponent::getScatterThreshold)
                .def("setScatterTint", &CompositorEffectFogComponent::setScatterTint)
                .def("getScatterTint", &CompositorEffectFogComponent::getScatterTint)
                .def("setScatterFade", &CompositorEffectFogComponent::setScatterFade)
                .def("getScatterFade", &CompositorEffectFogComponent::getScatterFade)
                .def("setScatterBase", &CompositorEffectFogComponent::setScatterBase)
                .def("getScatterBase", &CompositorEffectFogComponent::getScatterBase)
                .def("setLightGlowIntensity", &CompositorEffectFogComponent::setLightGlowIntensity)
                .def("getLightGlowIntensity", &CompositorEffectFogComponent::getLightGlowIntensity)
                .def("setLightGlowSize", &CompositorEffectFogComponent::setLightGlowSize)
                .def("getLightGlowSize", &CompositorEffectFogComponent::getLightGlowSize)
                .def("setLightGlowRange", &CompositorEffectFogComponent::setLightGlowRange)
                .def("getLightGlowRange", &CompositorEffectFogComponent::getLightGlowRange)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "class inherits GameObjectComponent", getStaticInfoText());

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setDepthFogDensity(float density)", "Sets the fog density everywhere. The higher, the less can be seen.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getDepthFogDensity()", "Gets the fog density.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setDepthFogStart(float start)", "Sets the camera distance at which the fog begins.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getDepthFogStart()", "Gets the fog start distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setMaxDistance(float distance)", "Sets the camera distance where the fog march ends (also the distance of the sky / background).");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getMaxDistance()", "Gets the maximum fog distance.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setHeightFogDensity(float density)", "Sets the extra density of the ground fog. 0 disables it.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getHeightFogDensity()", "Gets the ground fog density.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setHeightFogStart(float startHeight)", "Sets the world height below which the ground fog has its full density.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getHeightFogStart()", "Gets the ground fog start height.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setHeightFogEnd(float endHeight)", "Sets the world height above which the ground fog is gone.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getHeightFogEnd()", "Gets the ground fog end height.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setFogColor(Vector3 color)", "Sets the fog RGB color.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "Vector3 getFogColor()", "Gets the current fog RGB color.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setFogSkyBlend(float blend)", "Sets how much fog the sky / background gets. 0 = none, 1 = full fog.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getFogSkyBlend()", "Gets the sky / background fog amount.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setNoiseAmount(float amount)", "Sets how patchy the fog is. 0 = smooth, 1 = strong wisps.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getNoiseAmount()", "Gets the noise amount.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setNoiseScale(float scale)", "Sets the frequency of the wisps. Smaller values give bigger clouds.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getNoiseScale()", "Gets the noise scale.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setWindVelocity(Vector3 velocity)", "Sets the world units per second the wisps drift.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "Vector3 getWindVelocity()", "Gets the wind velocity of the wisps.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setSteps(int steps)", "Sets the ray march steps per pixel (4..64). More steps are smoother, but slower.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "int getSteps()", "Gets the ray march steps.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudDensity(float density)",
            "Density of the drifting fog banks (cloud layer) per world unit. 0 = no cloud layer. E.g. 0.6 thin banks, 2 hides blocks and enemies completely.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudDensity()", "Gets the value of 'Cloud Density'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudZStart(float worldZ)",
            "World space Z where the cloud layer begins. Together with 'Cloud Z End' it is a slab, e.g. between the camera and the play plane (order does not matter).");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudZStart()", "Gets the value of 'Cloud Z Start'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudZEnd(float worldZ)", "World space Z where the cloud layer ends. Include the play plane, if blocks and enemies shall vanish inside the banks.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudZEnd()", "Gets the value of 'Cloud Z End'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudMinY(float worldY)",
            "World space height where the cloud layer starts (soft edge). If 'Cloud Max Y' is not above 'Cloud Min Y', the layer has no height limit.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudMinY()", "Gets the value of 'Cloud Min Y'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudMaxY(float worldY)", "World space height where the cloud layer ends (soft edge). Equal to 'Cloud Min Y' = no height limit.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudMaxY()", "Gets the value of 'Cloud Max Y'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudCoverage(float coverage)", "Noise threshold of the banks. Higher values give fewer, smaller banks with larger gaps, 0 = everything covered.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudCoverage()", "Gets the value of 'Cloud Coverage'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudSoftness(float softness)", "How soft the edges of the banks are. Small values give sharp edged banks.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudSoftness()", "Gets the value of 'Cloud Softness'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudScale(float scale)", "Frequency of the banks. Smaller values give bigger banks (0.12 = banks of about 8 world units).");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getCloudScale()", "Gets the value of 'Cloud Scale'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudWindVelocity(Vector3 velocity)", "World units per second the banks drift. X moves them along the level, Z lets them slowly change their shape.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "Vector3 getCloudWindVelocity()", "Gets the value of 'Cloud Wind Velocity'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudColor(Vector3 color)", "Colour of the fog banks.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "Vector3 getCloudColor()", "Gets the value of 'Cloud Color'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setCloudSteps(int steps)",
            "Ray march steps through the cloud layer per pixel. Only pixels whose ray crosses the slab pay for it (e.g. 6 on the Steam Deck, 10 on a desktop).");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "int getCloudSteps()", "Gets the value of 'Cloud Steps'.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setScatterIntensity(float intensity)",
            "Multi scatter: strength of the halo that bright things get inside the fog. 0 = multi scatter off (also no blur). E.g. 0.5 soft, 2 strong.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getScatterIntensity()", "Gets the value of 'Scatter Intensity'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setScatterRadius(float radius)", "Multi scatter: size of the blur in percent of the screen height.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getScatterRadius()", "Gets the value of 'Scatter Radius'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setScatterBlurWeight(float weight)", "Multi scatter: how much of what lies behind the fog is replaced by the blurred image (0..1).");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getScatterBlurWeight()", "Gets the value of 'Scatter Blur Weight'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setScatterThreshold(float threshold)", "Multi scatter: brightness (luminance, HDR units) below which nothing glows. 0 = all light scatters.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getScatterThreshold()", "Gets the value of 'Scatter Threshold'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setScatterTint(Vector3 tint)", "Multi scatter: colour the halo is multiplied with.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "Vector3 getScatterTint()", "Gets the value of 'Scatter Tint'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setScatterFade(float fade)",
            "Multi scatter: how fast the scatter grows with the fog amount (exponent). 1 = linear, smaller = halos already in thin fog.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getScatterFade()", "Gets the value of 'Scatter Fade'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setScatterBase(float base)", "Multi scatter: amount that is always there, even without fog (0..1), like a soft bloom.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getScatterBase()", "Gets the value of 'Scatter Base'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setLightGlowIntensity(float intensity)",
            "Light glow: halo around every point light (LightPointComponent), e.g. torches. Peak = light colour * power scale * intensity. 0 = off.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getLightGlowIntensity()", "Gets the value of 'Light Glow Intensity'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setLightGlowSize(float size)", "Light glow: size of the bright core of the halo in world units.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getLightGlowSize()", "Gets the value of 'Light Glow Size'.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "void setLightGlowRange(float range)", "Light glow: world distance from the light at which the halo has faded out.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectFogComponent", "float getLightGlowRange()", "Gets the value of 'Light Glow Range'.");

        // GameObject bindings
        gameObjectClass.def("getCompositorEffectFogComponent", &getCompositorEffectFogComponent);
        gameObjectClass.def("getCompositorEffectFogComponentFromName", &getCompositorEffectFogComponentFromName);
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectFogComponent getCompositorEffectFogComponent()", "Gets the CompositorEffectFogComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectFogComponent getCompositorEffectFogComponentFromName(string name)", "Gets the CompositorEffectFogComponent by name.");

        // Cast helper
        gameObjectControllerClass.def("castCompositorEffectFogComponent", &GameObjectController::cast<CompositorEffectFogComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectFogComponent castCompositorEffectFogComponent(CompositorEffectFogComponent other)", "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectLightShaftsComponent::CompositorEffectLightShaftsComponent() :
        CompositorEffectBaseComponent(),
        occlusionMaskPass(nullptr),
        radialBlurPass(nullptr),
        blendPass(nullptr),
        sunLight(nullptr),
        lightId(new Variant(CompositorEffectLightShaftsComponent::AttrLightId(), static_cast<unsigned long>(0), this->attributes)),
        occlusionDepthThreshold(new Variant(CompositorEffectLightShaftsComponent::AttrOcclusionDepthThreshold(), 0.9999f, this->attributes)),
        sunRadius(new Variant(CompositorEffectLightShaftsComponent::AttrSunRadius(), 0.5f, this->attributes)),
        brightnessThreshold(new Variant(CompositorEffectLightShaftsComponent::AttrBrightnessThreshold(), 0.6f, this->attributes)),
        decay(new Variant(CompositorEffectLightShaftsComponent::AttrDecay(), 0.96f, this->attributes)),
        density(new Variant(CompositorEffectLightShaftsComponent::AttrDensity(), 0.9f, this->attributes)),
        exposure(new Variant(CompositorEffectLightShaftsComponent::AttrExposure(), 0.3f, this->attributes)),
        shaftSharpness(new Variant(CompositorEffectLightShaftsComponent::AttrShaftSharpness(), 1.5f, this->attributes)),
        shaftStrength(new Variant(CompositorEffectLightShaftsComponent::AttrShaftStrength(), 1.0f, this->attributes)),
        tint(new Variant(CompositorEffectLightShaftsComponent::AttrTint(), Ogre::Vector3(1.0f, 0.92f, 0.75f), this->attributes))
    {
        this->effectName = "Light Shafts";

        this->occlusionDepthThreshold->setConstraints(0.99f, 1.0f);
        this->sunRadius->setConstraints(0.05f, 1.5f);
        this->brightnessThreshold->setConstraints(0.0f, 1.0f);
        this->decay->setConstraints(0.90f, 1.0f);
        this->density->setConstraints(0.1f, 1.0f);
        this->exposure->setConstraints(0.01f, 2.0f);
        this->shaftSharpness->setConstraints(0.5f, 4.0f);
        this->shaftStrength->setConstraints(0.0f, 3.0f);

        this->occlusionDepthThreshold->setDescription("Controls the depth threshold used to determine light occlusion. Higher values reduce shaft visibility behind geometry.");
        this->sunRadius->setDescription("Controls the apparent size of the light source used for the shaft effect.");
        this->brightnessThreshold->setDescription("Defines the minimum brightness required for light shaft generation.");
        this->decay->setDescription("Controls how quickly the light shafts fade over distance.");
        this->density->setDescription("Controls the sampling density of the light shaft effect.");
        this->exposure->setDescription("Controls the exposure multiplier applied to the light shafts.");
        this->shaftSharpness->setDescription("Controls how sharp or blurred the light shafts appear.");
        this->shaftStrength->setDescription("Controls the final intensity of the blended light shaft effect.");
    }

    CompositorEffectLightShaftsComponent::~CompositorEffectLightShaftsComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectLightShaftsComponent] Destructor for game object: " + this->gameObjectPtr->getName());

        this->occlusionMaskPass = nullptr;
        this->radialBlurPass = nullptr;
        this->blendPass = nullptr;
        this->sunLight = nullptr;
    }

    bool CompositorEffectLightShaftsComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrLightId())
        {
            this->lightId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOcclusionDepthThreshold())
        {
            this->setOcclusionDepthThreshold(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrSunRadius())
        {
            this->setSunRadius(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBrightnessThreshold())
        {
            this->setBrightnessThreshold(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDecay())
        {
            this->setDecay(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDensity())
        {
            this->setDensity(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrExposure())
        {
            this->setExposure(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShaftSharpness())
        {
            this->setShaftSharpness(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrShaftStrength())
        {
            this->setShaftStrength(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrTint())
        {
            this->setTint(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectLightShaftsComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectLightShaftsComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectLightShaftsComponent] Init for game object: " + this->gameObjectPtr->getName());

        auto loadPass = [this](const Ogre::String& matName, Ogre::MaterialPtr& matPtr, Ogre::Pass*& passPtr) -> bool
        {
            matPtr = Ogre::MaterialManager::getSingletonPtr()->getByName(matName);
            if (matPtr.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectLightShaftsComponent] Material not found: '" + matName + "'");
                return false;
            }
            passPtr = matPtr->getTechnique(0)->getPass(0);
            return true;
        };

        if (!loadPass("Postprocess/LightShaftsOcclusionMask", this->occlusionMaskMaterial, this->occlusionMaskPass))
        {
            return false;
        }
        if (!loadPass("Postprocess/LightShaftsRadialBlur", this->radialBlurMaterial, this->radialBlurPass))
        {
            return false;
        }
        if (!loadPass("Postprocess/LightShaftsBlend", this->blendMaterial, this->blendPass))
        {
            return false;
        }

        // Push initial GPU state
        this->setOcclusionDepthThreshold(this->occlusionDepthThreshold->getReal());
        this->setSunRadius(this->sunRadius->getReal());
        this->setBrightnessThreshold(this->brightnessThreshold->getReal());
        this->setDecay(this->decay->getReal());
        this->setDensity(this->density->getReal());
        this->setExposure(this->exposure->getReal());
        this->setShaftSharpness(this->shaftSharpness->getReal());
        this->setShaftStrength(this->shaftStrength->getReal());
        this->setTint(this->tint->getVector3());

        return success;
    }

    bool CompositorEffectLightShaftsComponent::connect(void)
    {
        CompositorEffectBaseComponent::connect();

        this->resolveLight();

        return true;
    }

    bool CompositorEffectLightShaftsComponent::disconnect(void)
    {
        CompositorEffectBaseComponent::disconnect();

        return true;
    }

    void CompositorEffectLightShaftsComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(closureId);
    }

    void CompositorEffectLightShaftsComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        const Ogre::String& name = attribute->getName();

        if (name == AttrLightId())
        {
            this->setLightId(attribute->getULong());
        }
        else if (name == AttrOcclusionDepthThreshold())
        {
            this->setOcclusionDepthThreshold(attribute->getReal());
        }
        else if (name == AttrSunRadius())
        {
            this->setSunRadius(attribute->getReal());
        }
        else if (name == AttrBrightnessThreshold())
        {
            this->setBrightnessThreshold(attribute->getReal());
        }
        else if (name == AttrDecay())
        {
            this->setDecay(attribute->getReal());
        }
        else if (name == AttrDensity())
        {
            this->setDensity(attribute->getReal());
        }
        else if (name == AttrExposure())
        {
            this->setExposure(attribute->getReal());
        }
        else if (name == AttrShaftSharpness())
        {
            this->setShaftSharpness(attribute->getReal());
        }
        else if (name == AttrShaftStrength())
        {
            this->setShaftStrength(attribute->getReal());
        }
        else if (name == AttrTint())
        {
            this->setTint(attribute->getVector3());
        }
    }

    void CompositorEffectLightShaftsComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        auto writeULong = [&](const char* name, unsigned long value)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "2"));
            p->append_attribute(doc.allocate_attribute("name", name));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, value)));
            propertiesXML->append_node(p);
        };
        auto writeReal = [&](const char* name, Ogre::Real value)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "6"));
            p->append_attribute(doc.allocate_attribute("name", name));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, value)));
            propertiesXML->append_node(p);
        };
        auto writeVec3 = [&](const char* name, const Ogre::Vector3& value)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "9"));
            p->append_attribute(doc.allocate_attribute("name", name));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, value)));
            propertiesXML->append_node(p);
        };

        writeULong("Light Id", this->lightId->getULong());
        writeReal("Occlusion Depth Threshold", this->occlusionDepthThreshold->getReal());
        writeReal("Sun Radius", this->sunRadius->getReal());
        writeReal("Brightness Threshold", this->brightnessThreshold->getReal());
        writeReal("Decay", this->decay->getReal());
        writeReal("Density", this->density->getReal());
        writeReal("Exposure", this->exposure->getReal());
        writeReal("Shaft Sharpness", this->shaftSharpness->getReal());
        writeReal("Shaft Strength", this->shaftStrength->getReal());
        writeVec3("Tint", this->tint->getVector3());
    }

    Ogre::String CompositorEffectLightShaftsComponent::getClassName(void) const
    {
        return "CompositorEffectLightShaftsComponent";
    }

    Ogre::String CompositorEffectLightShaftsComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    // -----------------------------------------------------------------------
    // Per-frame update — identical sun projection logic as VolumetricLight
    // -----------------------------------------------------------------------

    void CompositorEffectLightShaftsComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }
        if (nullptr == this->occlusionMaskPass)
        {
            return;
        }
        if (nullptr == this->workspaceBaseComponent)
        {
            return;
        }
        if (nullptr == this->camera)
        {
            return;
        }

        Ogre::Pass* maskPass = this->occlusionMaskPass;
        Ogre::Pass* blurPass = this->radialBlurPass;
        Ogre::Light* light = this->sunLight;
        Ogre::Camera* camera = this->camera;

        auto closureFunction = [maskPass, blurPass, light, camera](Ogre::Real /*renderDt*/)
        {
            Ogre::Vector3 sunDir = light->getDerivedDirectionUpdated().normalisedCopy();
            Ogre::Vector3 sunWorldPos = camera->getDerivedPosition() + (-sunDir) * 100000.0f;

            Ogre::Matrix4 viewProj = camera->getProjectionMatrixWithRSDepth() * camera->getViewMatrix();

            Ogre::Vector4 clipPos = viewProj * Ogre::Vector4(sunWorldPos.x, sunWorldPos.y, sunWorldPos.z, 1.0f);

            Ogre::Vector2 sunScreenPos;

            if (clipPos.w > 0.0001f)
            {
                // Sun is in front of the camera — standard perspective divide
                sunScreenPos.x = (clipPos.x / clipPos.w) * 0.5f + 0.5f;
                sunScreenPos.y = 1.0f - ((clipPos.y / clipPos.w) * 0.5f + 0.5f);
            }
            else
            {
                // Sun is behind the camera (clipPos.w <= 0).
                // We cannot do a perspective divide, but clipPos.xy still encodes
                // a 2D screen-space direction toward where the sun "would be".
                // Push sunScreenPos just past the nearest screen edge (0.55 = 10%
                // outside [0,1]) so the radial blur still marches in the correct
                // direction but terminates quickly.  No shafts appear because
                // the occlusion mask is all-black when looking away from the sun.
                Ogre::Vector2 screenDir(clipPos.x, -clipPos.y);
                const float len = screenDir.length();
                if (len > 0.0001f)
                {
                    screenDir /= len;
                    // 0.55 places the virtual sun just outside the nearest edge
                    sunScreenPos = Ogre::Vector2(0.5f + screenDir.x * 0.55f, 0.5f + screenDir.y * 0.55f);
                }
                else
                {
                    // Directly overhead or directly behind — park it off-screen
                    sunScreenPos = Ogre::Vector2(-1.0f, -1.0f);
                }
            }

            maskPass->getFragmentProgramParameters()->setNamedConstant("sunScreenPos", sunScreenPos);
            blurPass->getFragmentProgramParameters()->setNamedConstant("sunScreenPos", sunScreenPos);
        };

        Ogre::String closureId = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(closureId, closureFunction, false);
    }

    // -----------------------------------------------------------------------
    // Light resolution — identical to VolumetricLight
    // -----------------------------------------------------------------------

    void CompositorEffectLightShaftsComponent::resolveLight(void)
    {
        this->sunLight = nullptr;

        unsigned long id = this->lightId->getULong();
        if (id == 0)
        {
            id = GameObjectController::MAIN_LIGHT_ID;
        }

        GameObjectPtr lightGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(id);

        if (nullptr == lightGameObjectPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[CompositorEffectLightShaftsComponent] Could not find game object for light id: " + Ogre::StringConverter::toString(id) + "  game object: " + this->gameObjectPtr->getName());
            return;
        }

        auto lightCompPtr = NOWA::makeStrongPtr(lightGameObjectPtr->getComponent<LightDirectionalComponent>());

        if (nullptr != lightCompPtr)
        {
            this->sunLight = lightCompPtr->getOgreLight();
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectLightShaftsComponent] No LightDirectionalComponent on id: " + Ogre::StringConverter::toString(id));
        }
    }

    // -----------------------------------------------------------------------
    // Setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectLightShaftsComponent::setLightId(unsigned long lightId)
    {
        this->lightId->setValue(lightId);
        this->resolveLight();
    }
    unsigned long CompositorEffectLightShaftsComponent::getLightId(void) const
    {
        return this->lightId->getULong();
    }

    // -----------------------------------------------------------------------
    // Pass 1 — Occlusion Mask setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectLightShaftsComponent::setOcclusionDepthThreshold(Ogre::Real threshold)
    {
        this->occlusionDepthThreshold->setValue(threshold);
        if (nullptr != this->occlusionMaskPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, threshold]()
            {
                this->occlusionMaskPass->getFragmentProgramParameters()->setNamedConstant("occlusionDepthThreshold", threshold);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setOcclusionDepthThreshold");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getOcclusionDepthThreshold(void) const
    {
        return this->occlusionDepthThreshold->getReal();
    }

    void CompositorEffectLightShaftsComponent::setSunRadius(Ogre::Real radius)
    {
        this->sunRadius->setValue(radius);
        if (nullptr != this->occlusionMaskPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, radius]()
            {
                this->occlusionMaskPass->getFragmentProgramParameters()->setNamedConstant("sunRadius", radius);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setSunRadius");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getSunRadius(void) const
    {
        return this->sunRadius->getReal();
    }

    void CompositorEffectLightShaftsComponent::setBrightnessThreshold(Ogre::Real threshold)
    {
        this->brightnessThreshold->setValue(threshold);
        if (nullptr != this->occlusionMaskPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, threshold]()
            {
                this->occlusionMaskPass->getFragmentProgramParameters()->setNamedConstant("brightnessThreshold", threshold);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setBrightnessThreshold");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getBrightnessThreshold(void) const
    {
        return this->brightnessThreshold->getReal();
    }

    // -----------------------------------------------------------------------
    // Pass 2 — Radial Blur setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectLightShaftsComponent::setDecay(Ogre::Real decay)
    {
        this->decay->setValue(decay);
        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, decay]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("decay", decay);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setDecay");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getDecay(void) const
    {
        return this->decay->getReal();
    }

    void CompositorEffectLightShaftsComponent::setDensity(Ogre::Real density)
    {
        this->density->setValue(density);
        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, density]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("density", density);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setDensity");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getDensity(void) const
    {
        return this->density->getReal();
    }

    void CompositorEffectLightShaftsComponent::setExposure(Ogre::Real exposure)
    {
        this->exposure->setValue(exposure);
        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, exposure]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("exposure", exposure);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setExposure");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getExposure(void) const
    {
        return this->exposure->getReal();
    }

    void CompositorEffectLightShaftsComponent::setShaftSharpness(Ogre::Real sharpness)
    {
        this->shaftSharpness->setValue(sharpness);
        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, sharpness]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("shaftSharpness", sharpness);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setShaftSharpness");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getShaftSharpness(void) const
    {
        return this->shaftSharpness->getReal();
    }

    // -----------------------------------------------------------------------
    // Pass 3 — Blend setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectLightShaftsComponent::setShaftStrength(Ogre::Real strength)
    {
        this->shaftStrength->setValue(strength);
        if (nullptr != this->blendPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, strength]()
            {
                this->blendPass->getFragmentProgramParameters()->setNamedConstant("shaftStrength", strength);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setShaftStrength");
        }
    }

    Ogre::Real CompositorEffectLightShaftsComponent::getShaftStrength(void) const
    {
        return this->shaftStrength->getReal();
    }

    void CompositorEffectLightShaftsComponent::setTint(const Ogre::Vector3& tint)
    {
        this->tint->setValue(tint);
        if (nullptr != this->blendPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, tint]()
            {
                this->blendPass->getFragmentProgramParameters()->setNamedConstant("tint", tint);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLightShaftsComponent::setTint");
        }
    }

    Ogre::Vector3 CompositorEffectLightShaftsComponent::getTint(void) const
    {
        return this->tint->getVector3();
    }

    CompositorEffectLightShaftsComponent* getCompositorEffectLightShaftsComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectLightShaftsComponent>(gameObject->getComponent<CompositorEffectLightShaftsComponent>()).get();
    }

    CompositorEffectLightShaftsComponent* getCompositorEffectLightShaftsComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectLightShaftsComponent>(gameObject->getComponentFromName<CompositorEffectLightShaftsComponent>(name)).get();
    }

    void CompositorEffectLightShaftsComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectLightShaftsComponent, GameObjectComponent>("CompositorEffectLightShaftsComponent")

                .def("setLightId", &CompositorEffectLightShaftsComponent::setLightId)
                .def("getLightId", &CompositorEffectLightShaftsComponent::getLightId)

                // Pass 1
                .def("setOcclusionDepthThreshold", &CompositorEffectLightShaftsComponent::setOcclusionDepthThreshold)
                .def("getOcclusionDepthThreshold", &CompositorEffectLightShaftsComponent::getOcclusionDepthThreshold)
                .def("setSunRadius", &CompositorEffectLightShaftsComponent::setSunRadius)
                .def("getSunRadius", &CompositorEffectLightShaftsComponent::getSunRadius)
                .def("setBrightnessThreshold", &CompositorEffectLightShaftsComponent::setBrightnessThreshold)
                .def("getBrightnessThreshold", &CompositorEffectLightShaftsComponent::getBrightnessThreshold)

                // Pass 2
                .def("setDecay", &CompositorEffectLightShaftsComponent::setDecay)
                .def("getDecay", &CompositorEffectLightShaftsComponent::getDecay)
                .def("setDensity", &CompositorEffectLightShaftsComponent::setDensity)
                .def("getDensity", &CompositorEffectLightShaftsComponent::getDensity)
                .def("setExposure", &CompositorEffectLightShaftsComponent::setExposure)
                .def("getExposure", &CompositorEffectLightShaftsComponent::getExposure)
                .def("setShaftSharpness", &CompositorEffectLightShaftsComponent::setShaftSharpness)
                .def("getShaftSharpness", &CompositorEffectLightShaftsComponent::getShaftSharpness)

                // Pass 3
                .def("setShaftStrength", &CompositorEffectLightShaftsComponent::setShaftStrength)
                .def("getShaftStrength", &CompositorEffectLightShaftsComponent::getShaftStrength)

                .def("setTint", &CompositorEffectLightShaftsComponent::setTint)
                .def("getTint", &CompositorEffectLightShaftsComponent::getTint)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setLightId(string lightId)", "Sets the light game object id used as the light shaft source.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "string getLightId()", "Gets the current light shaft source game object id.");

        // Pass 1
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setOcclusionDepthThreshold(float threshold)", "Sets the depth threshold used for occlusion masking.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getOcclusionDepthThreshold()", "Gets the occlusion depth threshold.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setSunRadius(float radius)", "Sets the apparent size of the light source.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getSunRadius()", "Gets the apparent light source size.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setBrightnessThreshold(float threshold)", "Sets the minimum brightness required for shaft generation.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getBrightnessThreshold()", "Gets the brightness threshold.");

        // Pass 2
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setDecay(float decay)", "Controls how quickly the light shafts fade over distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getDecay()", "Gets the shaft decay factor.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setDensity(float density)", "Controls the sampling density of the light shaft effect.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getDensity()", "Gets the shaft sampling density.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setExposure(float exposure)", "Controls the exposure multiplier of the light shafts.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getExposure()", "Gets the shaft exposure multiplier.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setShaftSharpness(float sharpness)", "Controls how sharp or blurred the light shafts appear.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getShaftSharpness()", "Gets the shaft sharpness factor.");

        // Pass 3
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setShaftStrength(float strength)", "Controls the final intensity of the blended light shafts.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "float getShaftStrength()", "Gets the final shaft intensity.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "void setTint(Vector3 tint)", "Sets the RGB tint color of the light shafts.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLightShaftsComponent", "Vector3 getTint()", "Gets the RGB tint color.");

        gameObjectClass.def("getCompositorEffectLightShaftsComponent", &getCompositorEffectLightShaftsComponent);
        gameObjectClass.def("getCompositorEffectLightShaftsComponentFromName", &getCompositorEffectLightShaftsComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectLightShaftsComponent getCompositorEffectLightShaftsComponent()", "Gets the CompositorEffectLightShaftsComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectLightShaftsComponent getCompositorEffectLightShaftsComponentFromName(string name)", "Gets the CompositorEffectLightShaftsComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectLightShaftsComponent", &GameObjectController::cast<CompositorEffectLightShaftsComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectLightShaftsComponent castCompositorEffectLightShaftsComponent(CompositorEffectLightShaftsComponent other)", "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectDepthOfFieldComponent::CompositorEffectDepthOfFieldComponent() :
        CompositorEffectBaseComponent(),
        cocPass(nullptr),
        blurPass0(nullptr),
        blurPass1(nullptr),
        blurPass2(nullptr),
        blendPass(nullptr),
        dofType(new Variant(CompositorEffectDepthOfFieldComponent::AttrDofType(), std::vector<Ogre::String>({"Depth Of Field Gaussian", "Depth Of Field Hex Bokeh"}), this->attributes)),
        focusGameObjectId(new Variant(CompositorEffectDepthOfFieldComponent::AttrFocusGameObjectId(), static_cast<unsigned long>(0), this->attributes)),
        focusDistance(new Variant(CompositorEffectDepthOfFieldComponent::AttrFocusDistance(), 20.0f, this->attributes)),
        nearBlurRange(new Variant(CompositorEffectDepthOfFieldComponent::AttrNearBlurRange(), 5.0f, this->attributes)),
        farBlurRange(new Variant(CompositorEffectDepthOfFieldComponent::AttrFarBlurRange(), 30.0f, this->attributes)),
        blurRadius(new Variant(CompositorEffectDepthOfFieldComponent::AttrBlurRadius(), 0.012f, this->attributes)),
        blendStrength(new Variant(CompositorEffectDepthOfFieldComponent::AttrBlendStrength(), 1.0f, this->attributes))
    {
        this->effectName = "Depth Of Field Gaussian";

        this->focusDistance->setConstraints(0.1f, 10000.0f);
        this->nearBlurRange->setConstraints(0.1f, 500.0f);
        this->farBlurRange->setConstraints(0.1f, 5000.0f);
        this->blurRadius->setConstraints(0.001f, 0.1f);
        this->blendStrength->setConstraints(0.0f, 1.0f);

        this->focusDistance->setDescription("Defines the camera distance where the image remains perfectly sharp.");
        this->nearBlurRange->setDescription("Controls how quickly objects in front of the focus distance become blurred.");
        this->farBlurRange->setDescription("Controls how quickly objects behind the focus distance become blurred.");
        this->blurRadius->setDescription("Controls the blur kernel radius used for out of focus image regions.");
        this->blendStrength->setDescription("Controls the final blending intensity between sharp and blurred image areas.");
    }

    CompositorEffectDepthOfFieldComponent::~CompositorEffectDepthOfFieldComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectDepthOfFieldComponent] Destructor for game object: " + this->gameObjectPtr->getName());

        this->cocPass = nullptr;
        this->blurPass0 = nullptr;
        this->blurPass1 = nullptr;
        this->blurPass2 = nullptr;
        this->blendPass = nullptr;
    }

    bool CompositorEffectDepthOfFieldComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDofType())
        {
            this->setDofType(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFocusGameObjectId())
        {
            this->focusGameObjectId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFocusDistance())
        {
            this->setFocusDistance(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrNearBlurRange())
        {
            this->setNearBlurRange(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrFarBlurRange())
        {
            this->setFarBlurRange(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBlurRadius())
        {
            this->setBlurRadius(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBlendStrength())
        {
            this->setBlendStrength(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectDepthOfFieldComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool CompositorEffectDepthOfFieldComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectDepthOfFieldComponent] Init for game object: " + this->gameObjectPtr->getName());

        if (!this->resolvePasses())
        {
            return false;
        }

        // Push all tunable values
        this->setFocusDistance(this->focusDistance->getReal());
        this->setNearBlurRange(this->nearBlurRange->getReal());
        this->setFarBlurRange(this->farBlurRange->getReal());
        this->setBlurRadius(this->blurRadius->getReal());
        this->setBlendStrength(this->blendStrength->getReal());

        return success;
    }

    bool CompositorEffectDepthOfFieldComponent::connect(void)
    {
        CompositorEffectBaseComponent::connect();

        // Push camera-derived projection params once — only change if clip planes change
        if (nullptr != this->workspaceBaseComponent)
        {
            if (nullptr == this->camera)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Could not find camera, hence effect cannot be enabled for game object: " + this->gameObjectPtr->getName());
                return true;
            }

            Ogre::Vector2 projAB = this->camera->getProjectionParamsAB();
            projAB.y /= this->camera->getFarClipDistance();
            const float farClip = this->camera->getFarClipDistance();

            Ogre::Pass* coc = this->cocPass;
            NOWA::GraphicsModule::RenderCommand renderCommand = [coc, projAB, farClip]()
            {
                auto* p = coc->getFragmentProgramParameters().get();
                p->setNamedConstant("projectionParams", projAB);
                p->setNamedConstant("farClipDistance", farClip);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectDepthOfFieldComponent::postInit_proj");
        }

        return true;
    }

    bool CompositorEffectDepthOfFieldComponent::disconnect(void)
    {
        CompositorEffectBaseComponent::disconnect();

        return true;
    }

    void CompositorEffectDepthOfFieldComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);
    }

    void CompositorEffectDepthOfFieldComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        const Ogre::String& name = attribute->getName();

        if (name == AttrDofType())
        {
            this->setDofType(attribute->getListSelectedValue());
        }
        else if (name == AttrFocusGameObjectId())
        {
            this->setFocusGameObjectId(attribute->getULong());
        }
        else if (name == AttrFocusDistance())
        {
            this->setFocusDistance(attribute->getReal());
        }
        else if (name == AttrNearBlurRange())
        {
            this->setNearBlurRange(attribute->getReal());
        }
        else if (name == AttrFarBlurRange())
        {
            this->setFarBlurRange(attribute->getReal());
        }
        else if (name == AttrBlurRadius())
        {
            this->setBlurRadius(attribute->getReal());
        }
        else if (name == AttrBlendStrength())
        {
            this->setBlendStrength(attribute->getReal());
        }
    }

    void CompositorEffectDepthOfFieldComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        auto writeString = [&](const char* n, const Ogre::String& v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "7"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };
        auto writeInt = [&](const char* n, int v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "2"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };
        auto writeULong = [&](const char* n, unsigned long v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "2"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };
        auto writeReal = [&](const char* n, Ogre::Real v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "6"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };

        writeString("Dof Type", this->dofType->getListSelectedValue());
        writeULong("Focus Game Object Id", this->focusGameObjectId->getULong());
        writeReal("Focus Distance", this->focusDistance->getReal());
        writeReal("Near Blur Range", this->nearBlurRange->getReal());
        writeReal("Far Blur Range", this->farBlurRange->getReal());
        writeReal("Blur Radius", this->blurRadius->getReal());
        writeReal("Blend Strength", this->blendStrength->getReal());
    }

    Ogre::String CompositorEffectDepthOfFieldComponent::getClassName(void) const
    {
        return "CompositorEffectDepthOfFieldComponent";
    }

    Ogre::String CompositorEffectDepthOfFieldComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    // -----------------------------------------------------------------------
    // Per-frame update — focus tracking + depth params
    // -----------------------------------------------------------------------

    void CompositorEffectDepthOfFieldComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }
        if (nullptr == this->cocPass)
        {
            return;
        }
        if (nullptr == this->workspaceBaseComponent)
        {
            return;
        }
        if (nullptr == this->camera)
        {
            return;
        }

        // Resolve auto-focus distance if a game object is tracked
        Ogre::Real currentFocusDist = this->focusDistance->getReal();

        unsigned long trackId = this->focusGameObjectId->getULong();
        if (trackId != 0)
        {
            GameObjectPtr focusObj = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(trackId);

            if (nullptr != focusObj && nullptr != this->workspaceBaseComponent)
            {
                Ogre::Vector3 diff = focusObj->getSceneNode()->_getDerivedPosition() - this->camera->getDerivedPosition();
                currentFocusDist = diff.length();
            }
        }

        Ogre::Pass* coc = this->cocPass;
        const Ogre::Real dist = currentFocusDist;
        Ogre::Camera* camera = this->camera;

        auto closureFunction = [coc, camera, dist](Ogre::Real)
        {
            Ogre::Vector2 projAB = camera->getProjectionParamsAB();
            projAB.y /= camera->getFarClipDistance();

            auto* params = coc->getFragmentProgramParameters().get();
            params->setNamedConstant("projectionParams", projAB);
            params->setNamedConstant("farClipDistance", camera->getFarClipDistance());
            params->setNamedConstant("focusDistance", dist);
        };

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
    }

    // -----------------------------------------------------------------------
    // Pass resolution
    // -----------------------------------------------------------------------

    bool CompositorEffectDepthOfFieldComponent::resolvePasses(void)
    {
        this->cocPass = nullptr;
        this->blurPass0 = nullptr;
        this->blurPass1 = nullptr;
        this->blurPass2 = nullptr;
        this->blendPass = nullptr;

        Ogre::String type = this->dofType->getListSelectedValue();

        if (type == "Depth Of Field Gaussian")
        {
            this->cocMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFGaussianCoC");
            if (this->cocMaterial.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFGaussianCoC'");
                return false;
            }
            this->cocPass = this->cocMaterial->getTechnique(0)->getPass(0);

            this->blurMaterial0 = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFGaussianBlurH");
            if (this->blurMaterial0.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFGaussianBlurH'");
                return false;
            }
            this->blurPass0 = this->blurMaterial0->getTechnique(0)->getPass(0);

            this->blurMaterial1 = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFGaussianBlurV");
            if (this->blurMaterial1.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFGaussianBlurV'");
                return false;
            }
            this->blurPass1 = this->blurMaterial1->getTechnique(0)->getPass(0);

            this->blendMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFGaussianBlend");
            if (this->blendMaterial.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFGaussianBlend'");
                return false;
            }
            this->blendPass = this->blendMaterial->getTechnique(0)->getPass(0);

            this->blurPass2 = nullptr;
        }
        else
        {
            this->cocMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFHexBokehCoC");
            if (this->cocMaterial.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFHexBokehCoC'");
                return false;
            }
            this->cocPass = this->cocMaterial->getTechnique(0)->getPass(0);

            this->blurMaterial0 = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFHexBokehDir0");
            if (this->blurMaterial0.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFHexBokehDir0'");
                return false;
            }
            this->blurPass0 = this->blurMaterial0->getTechnique(0)->getPass(0);

            this->blurMaterial1 = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFHexBokehDir1");
            if (this->blurMaterial1.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFHexBokehDir1'");
                return false;
            }
            this->blurPass1 = this->blurMaterial1->getTechnique(0)->getPass(0);

            this->blurMaterial2 = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFHexBokehDir2");
            if (this->blurMaterial2.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFHexBokehDir2'");
                return false;
            }
            this->blurPass2 = this->blurMaterial2->getTechnique(0)->getPass(0);

            this->blendMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName("Postprocess/DOFHexBokehBlend");
            if (this->blendMaterial.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDepthOfFieldComponent] Material not found: 'Postprocess/DOFHexBokehBlend'");
                return false;
            }
            this->blendPass = this->blendMaterial->getTechnique(0)->getPass(0);
        }

        return true;
    }

    // -----------------------------------------------------------------------
    // Setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectDepthOfFieldComponent::setDofType(const Ogre::String& dofType)
    {
        this->dofType->setListSelectedValue(dofType);

        // Update the node name so enableEffect() targets the correct node
        this->effectName = dofType;

        // Re-resolve material pointers for the new type
        if (nullptr != this->cocPass) // i.e., postInit has already run
        {
            this->resolvePasses();
            this->setFocusDistance(this->focusDistance->getReal());
            this->setNearBlurRange(this->nearBlurRange->getReal());
            this->setFarBlurRange(this->farBlurRange->getReal());
            this->setBlurRadius(this->blurRadius->getReal());
            this->setBlendStrength(this->blendStrength->getReal());
        }
    }

    Ogre::String CompositorEffectDepthOfFieldComponent::getDofType(void) const
    {
        return this->dofType->getListSelectedValue();
    }

    void CompositorEffectDepthOfFieldComponent::setFocusGameObjectId(unsigned long id)
    {
        this->focusGameObjectId->setValue(id);
    }
    unsigned long CompositorEffectDepthOfFieldComponent::getFocusGameObjectId(void) const
    {
        return this->focusGameObjectId->getULong();
    }

    // CoC pass setters — push to both Gaussian CoC and Hex CoC materials

    void CompositorEffectDepthOfFieldComponent::setFocusDistance(Ogre::Real dist)
    {
        this->focusDistance->setValue(dist);
        if (nullptr != this->cocPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, dist]()
            {
                this->cocPass->getFragmentProgramParameters()->setNamedConstant("focusDistance", dist);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectDepthOfFieldComponent::setFocusDistance");
        }
    }
    Ogre::Real CompositorEffectDepthOfFieldComponent::getFocusDistance(void) const
    {
        return this->focusDistance->getReal();
    }

    void CompositorEffectDepthOfFieldComponent::setNearBlurRange(Ogre::Real range)
    {
        this->nearBlurRange->setValue(range);
        if (nullptr != this->cocPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, range]()
            {
                this->cocPass->getFragmentProgramParameters()->setNamedConstant("nearBlurRange", range);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectDepthOfFieldComponent::setNearBlurRange");
        }
    }
    Ogre::Real CompositorEffectDepthOfFieldComponent::getNearBlurRange(void) const
    {
        return this->nearBlurRange->getReal();
    }

    void CompositorEffectDepthOfFieldComponent::setFarBlurRange(Ogre::Real range)
    {
        this->farBlurRange->setValue(range);
        if (nullptr != this->cocPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, range]()
            {
                this->cocPass->getFragmentProgramParameters()->setNamedConstant("farBlurRange", range);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectDepthOfFieldComponent::setFarBlurRange");
        }
    }
    Ogre::Real CompositorEffectDepthOfFieldComponent::getFarBlurRange(void) const
    {
        return this->farBlurRange->getReal();
    }

    // Blur pass setters — fan out to all active blur passes

    void CompositorEffectDepthOfFieldComponent::setBlurRadius(Ogre::Real radius)
    {
        this->blurRadius->setValue(radius);

        if (nullptr != this->blurPass0)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, radius]()
            {
                if (this->blurPass0)
                {
                    this->blurPass0->getFragmentProgramParameters()->setNamedConstant("blurRadius", radius);
                }

                if (this->blurPass1)
                {
                    this->blurPass1->getFragmentProgramParameters()->setNamedConstant("blurRadius", radius);
                }

                if (this->blurPass2)
                {
                    this->blurPass2->getFragmentProgramParameters()->setNamedConstant("blurRadius", radius);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectDepthOfFieldComponent::setBlurRadius");
        }
    }

    Ogre::Real CompositorEffectDepthOfFieldComponent::getBlurRadius(void) const
    {
        return this->blurRadius->getReal();
    }

    void CompositorEffectDepthOfFieldComponent::setBlendStrength(Ogre::Real strength)
    {
        this->blendStrength->setValue(strength);
        if (nullptr != this->blendPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, strength]()
            {
                this->blendPass->getFragmentProgramParameters()->setNamedConstant("blendStrength", strength);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectDepthOfFieldComponent::setBlendStrength");
        }
    }
    Ogre::Real CompositorEffectDepthOfFieldComponent::getBlendStrength(void) const
    {
        return this->blendStrength->getReal();
    }

    CompositorEffectDepthOfFieldComponent* getCompositorEffectDepthOfFieldComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectDepthOfFieldComponent>(gameObject->getComponent<CompositorEffectDepthOfFieldComponent>()).get();
    }

    CompositorEffectDepthOfFieldComponent* getCompositorEffectDepthOfFieldComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectDepthOfFieldComponent>(gameObject->getComponentFromName<CompositorEffectDepthOfFieldComponent>(name)).get();
    }

    void CompositorEffectDepthOfFieldComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectDepthOfFieldComponent, GameObjectComponent>("CompositorEffectDepthOfFieldComponent")
                .def("setDofType", &CompositorEffectDepthOfFieldComponent::setDofType)
                .def("getDofType", &CompositorEffectDepthOfFieldComponent::getDofType)
                .def("setFocusGameObjectId", &CompositorEffectDepthOfFieldComponent::setFocusGameObjectId)
                .def("getFocusGameObjectId", &CompositorEffectDepthOfFieldComponent::getFocusGameObjectId)
                .def("setFocusDistance", &CompositorEffectDepthOfFieldComponent::setFocusDistance)
                .def("getFocusDistance", &CompositorEffectDepthOfFieldComponent::getFocusDistance)
                .def("setNearBlurRange", &CompositorEffectDepthOfFieldComponent::setNearBlurRange)
                .def("getNearBlurRange", &CompositorEffectDepthOfFieldComponent::getNearBlurRange)
                .def("setFarBlurRange", &CompositorEffectDepthOfFieldComponent::setFarBlurRange)
                .def("getFarBlurRange", &CompositorEffectDepthOfFieldComponent::getFarBlurRange)
                .def("setBlurRadius", &CompositorEffectDepthOfFieldComponent::setBlurRadius)
                .def("getBlurRadius", &CompositorEffectDepthOfFieldComponent::getBlurRadius)
                .def("setBlendStrength", &CompositorEffectDepthOfFieldComponent::setBlendStrength)
                .def("getBlendStrength", &CompositorEffectDepthOfFieldComponent::getBlendStrength)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "void setDofType(string dofType)", "Sets the depth of field mode or algorithm type.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "string getDofType()", "Gets the current depth of field mode.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "void setFocusGameObjectId(string id)", "Sets the game object id used as the dynamic focus target.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "string getFocusGameObjectId()", "Gets the current focus target game object id.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "void setFocusDistance(float distance)", "Sets the camera distance where the image remains sharp.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "float getFocusDistance()", "Gets the focus distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "void setNearBlurRange(float range)", "Sets the blur transition range in front of the focus distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "float getNearBlurRange()", "Gets the near blur transition range.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "void setFarBlurRange(float range)", "Sets the blur transition range behind the focus distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "float getFarBlurRange()", "Gets the far blur transition range.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "void setBlurRadius(float radius)", "Sets the blur kernel radius used for out of focus areas.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "float getBlurRadius()", "Gets the blur kernel radius.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "void setBlendStrength(float strength)", "Controls the blending intensity between sharp and blurred image regions.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectDepthOfFieldComponent", "float getBlendStrength()", "Gets the final blur blend strength.");

        gameObjectClass.def("getCompositorEffectDepthOfFieldComponent", &getCompositorEffectDepthOfFieldComponent);
        gameObjectClass.def("getCompositorEffectDepthOfFieldComponentFromName", &getCompositorEffectDepthOfFieldComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectDepthOfFieldComponent getCompositorEffectDepthOfFieldComponent()", "Gets the CompositorEffectDepthOfFieldComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectDepthOfFieldComponent getCompositorEffectDepthOfFieldComponentFromName(string name)", "Gets the CompositorEffectDepthOfFieldComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectDepthOfFieldComponent", &GameObjectController::cast<CompositorEffectDepthOfFieldComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectDepthOfFieldComponent castCompositorEffectDepthOfFieldComponent(CompositorEffectDepthOfFieldComponent other)", "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectOutlineComponent::CompositorEffectOutlineComponent() :
        CompositorEffectBaseComponent(),
        outlinePass(nullptr),
        outlineColor(new Variant(CompositorEffectOutlineComponent::AttrOutlineColor(), Ogre::Vector3(0.0f, 0.0f, 0.0f), this->attributes)),
        outlineThickness(new Variant(CompositorEffectOutlineComponent::AttrOutlineThickness(), 1.0f, this->attributes)),
        depthThreshold(new Variant(CompositorEffectOutlineComponent::AttrDepthThreshold(), 0.001f, this->attributes)),
        outlineStrength(new Variant(CompositorEffectOutlineComponent::AttrOutlineStrength(), 1.0f, this->attributes))
    {
        this->effectName = "Outline";

        this->outlineThickness->setConstraints(0.5f, 5.0f);
        this->depthThreshold->setConstraints(0.0001f, 0.05f);
        this->outlineStrength->setConstraints(0.0f, 1.0f);

        this->outlineThickness->setDescription("Controls the thickness of the geometry outlines in pixels.");
        this->depthThreshold->setDescription("Defines the minimum depth difference required to detect an outline edge. Lower values detect more small geometry details.");
        this->outlineStrength->setDescription("Controls the final opacity and intensity of the outline effect.");
    }

    CompositorEffectOutlineComponent::~CompositorEffectOutlineComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectOutlineComponent] Destructor for game object: " + this->gameObjectPtr->getName());

        this->outlinePass = nullptr;
    }

    bool CompositorEffectOutlineComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOutlineColor())
        {
            this->setOutlineColor(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOutlineThickness())
        {
            this->setOutlineThickness(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDepthThreshold())
        {
            this->setDepthThreshold(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrOutlineStrength())
        {
            this->setOutlineStrength(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectOutlineComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectOutlineCompPtr clonedCompPtr(boost::make_shared<CompositorEffectOutlineComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setOutlineColor(this->outlineColor->getVector3());
        clonedCompPtr->setOutlineThickness(this->outlineThickness->getReal());
        clonedCompPtr->setDepthThreshold(this->depthThreshold->getReal());
        clonedCompPtr->setOutlineStrength(this->outlineStrength->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectOutlineComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectOutlineComponent] Init for game object: " + this->gameObjectPtr->getName());

        const Ogre::String matName = "Postprocess/Outline";
        this->outlineMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(matName);

        if (this->outlineMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectOutlineComponent] Material not found: '" + matName + "'");
            return false;
        }

        this->outlinePass = this->outlineMaterial->getTechnique(0)->getPass(0);

        // Push tunable values
        this->setOutlineColor(this->outlineColor->getVector3());
        this->setOutlineThickness(this->outlineThickness->getReal());
        this->setDepthThreshold(this->depthThreshold->getReal());
        this->setOutlineStrength(this->outlineStrength->getReal());

        return success;
    }

    void CompositorEffectOutlineComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);
    }

    bool CompositorEffectOutlineComponent::connect(void)
    {
        CompositorEffectBaseComponent::connect();

        // Push camera projection params once
        if (nullptr != this->workspaceBaseComponent)
        {
            if (nullptr == this->camera)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectOutlineComponent] Could not find camera, hence effect cannot be enabled for game object: " + this->gameObjectPtr->getName());
                return true;
            }

            Ogre::Vector2 projAB = this->camera->getProjectionParamsAB();
            projAB.y /= this->camera->getFarClipDistance();
            const float farClip = this->camera->getFarClipDistance();

            Ogre::Pass* pass = this->outlinePass;
            NOWA::GraphicsModule::RenderCommand renderCommand = [pass, projAB, farClip]()
            {
                auto* p = pass->getFragmentProgramParameters().get();
                p->setNamedConstant("projectionParams", projAB);
                p->setNamedConstant("farClipDistance", farClip);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOutlineComponent::postInit_proj");
        }

        return true;
    }

    bool CompositorEffectOutlineComponent::disconnect(void)
    {
        CompositorEffectBaseComponent::disconnect();

        return true;
    }

    void CompositorEffectOutlineComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        const Ogre::String& name = attribute->getName();

        if (name == AttrOutlineColor())
        {
            this->setOutlineColor(attribute->getVector3());
        }
        else if (name == AttrOutlineThickness())
        {
            this->setOutlineThickness(attribute->getReal());
        }
        else if (name == AttrDepthThreshold())
        {
            this->setDepthThreshold(attribute->getReal());
        }
        else if (name == AttrOutlineStrength())
        {
            this->setOutlineStrength(attribute->getReal());
        }
    }

    void CompositorEffectOutlineComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        auto writeReal = [&](const char* n, Ogre::Real v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "6"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };
        auto writeVec3 = [&](const char* n, const Ogre::Vector3& v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "9"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };

        writeVec3("Outline Color", this->outlineColor->getVector3());
        writeReal("Outline Thickness", this->outlineThickness->getReal());
        writeReal("Depth Threshold", this->depthThreshold->getReal());
        writeReal("Outline Strength", this->outlineStrength->getReal());
    }

    Ogre::String CompositorEffectOutlineComponent::getClassName(void) const
    {
        return "CompositorEffectOutlineComponent";
    }

    Ogre::String CompositorEffectOutlineComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectOutlineComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }
        if (nullptr == this->outlinePass)
        {
            return;
        }
        if (nullptr == this->workspaceBaseComponent)
        {
            return;
        }
        if (nullptr == this->camera)
        {
            return;
        }

        Ogre::Pass* pass = this->outlinePass;
        Ogre::Camera* camera = this->camera;

        auto closureFunction = [pass, camera](Ogre::Real)
        {
            Ogre::Vector2 projAB = camera->getProjectionParamsAB();
            projAB.y /= camera->getFarClipDistance();

            auto* p = pass->getFragmentProgramParameters().get();
            p->setNamedConstant("projectionParams", projAB);
            p->setNamedConstant("farClipDistance", camera->getFarClipDistance());
        };

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update";
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
    }

    // -----------------------------------------------------------------------
    // Setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectOutlineComponent::setOutlineColor(const Ogre::Vector3& color)
    {
        this->outlineColor->setValue(color);
        if (nullptr != this->outlinePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, color]()
            {
                this->outlinePass->getFragmentProgramParameters()->setNamedConstant("outlineColor", color);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOutlineComponent::setOutlineColor");
        }
    }

    Ogre::Vector3 CompositorEffectOutlineComponent::getOutlineColor(void) const
    {
        return this->outlineColor->getVector3();
    }

    void CompositorEffectOutlineComponent::setOutlineThickness(Ogre::Real thickness)
    {
        this->outlineThickness->setValue(thickness);
        if (nullptr != this->outlinePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, thickness]()
            {
                this->outlinePass->getFragmentProgramParameters()->setNamedConstant("outlineThickness", thickness);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOutlineComponent::setOutlineThickness");
        }
    }

    Ogre::Real CompositorEffectOutlineComponent::getOutlineThickness(void) const
    {
        return this->outlineThickness->getReal();
    }

    void CompositorEffectOutlineComponent::setDepthThreshold(Ogre::Real threshold)
    {
        this->depthThreshold->setValue(threshold);
        if (nullptr != this->outlinePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, threshold]()
            {
                this->outlinePass->getFragmentProgramParameters()->setNamedConstant("depthThreshold", threshold);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOutlineComponent::setDepthThreshold");
        }
    }

    Ogre::Real CompositorEffectOutlineComponent::getDepthThreshold(void) const
    {
        return this->depthThreshold->getReal();
    }

    void CompositorEffectOutlineComponent::setOutlineStrength(Ogre::Real strength)
    {
        this->outlineStrength->setValue(strength);
        if (nullptr != this->outlinePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, strength]()
            {
                this->outlinePass->getFragmentProgramParameters()->setNamedConstant("outlineStrength", strength);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectOutlineComponent::setOutlineStrength");
        }
    }

    Ogre::Real CompositorEffectOutlineComponent::getOutlineStrength(void) const
    {
        return this->outlineStrength->getReal();
    }

    CompositorEffectOutlineComponent* getCompositorEffectOutlineComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectOutlineComponent>(gameObject->getComponent<CompositorEffectOutlineComponent>()).get();
    }

    CompositorEffectOutlineComponent* getCompositorEffectOutlineComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectOutlineComponent>(gameObject->getComponentFromName<CompositorEffectOutlineComponent>(name)).get();
    }

    void CompositorEffectOutlineComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectOutlineComponent, GameObjectComponent>("CompositorEffectOutlineComponent")
                .def("setOutlineColor", &CompositorEffectOutlineComponent::setOutlineColor)
                .def("getOutlineColor", &CompositorEffectOutlineComponent::getOutlineColor)
                .def("setOutlineThickness", &CompositorEffectOutlineComponent::setOutlineThickness)
                .def("getOutlineThickness", &CompositorEffectOutlineComponent::getOutlineThickness)
                .def("setDepthThreshold", &CompositorEffectOutlineComponent::setDepthThreshold)
                .def("getDepthThreshold", &CompositorEffectOutlineComponent::getDepthThreshold)
                .def("setOutlineStrength", &CompositorEffectOutlineComponent::setOutlineStrength)
                .def("getOutlineStrength", &CompositorEffectOutlineComponent::getOutlineStrength)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "void setOutlineColor(Vector3 color)", "Sets the RGB color of the outline strokes.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "Vector3 getOutlineColor()", "Gets the RGB outline color.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "void setOutlineThickness(float thickness)",
            "Sets the Sobel kernel step size in pixels. "
            "Lower values create thin outlines, higher values thicker outlines.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "float getOutlineThickness()", "Gets the outline thickness.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "void setDepthThreshold(float threshold)",
            "Sets the minimum depth gradient required to detect an edge. "
            "Lower values detect more geometry details.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "float getDepthThreshold()", "Gets the depth edge detection threshold.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "void setOutlineStrength(float strength)", "Controls the final opacity and intensity of the outline effect.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectOutlineComponent", "float getOutlineStrength()", "Gets the final outline intensity.");

        gameObjectClass.def("getCompositorEffectOutlineComponent", &getCompositorEffectOutlineComponent);
        gameObjectClass.def("getCompositorEffectOutlineComponentFromName", &getCompositorEffectOutlineComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectOutlineComponent getCompositorEffectOutlineComponent()", "Gets the CompositorEffectOutlineComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectOutlineComponent getCompositorEffectOutlineComponentFromName(string name)", "Gets the CompositorEffectOutlineComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectOutlineComponent", &GameObjectController::cast<CompositorEffectOutlineComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectOutlineComponent castCompositorEffectOutlineComponent(CompositorEffectOutlineComponent other)", "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    // ============================================================================================
    // CompositorEffectComponents.cpp  --  ADDITIONS
    // Insert this whole block (together with part 2 and part 3) BEFORE the final
    // "}; // namespace end" in CompositorEffectComponents.cpp
    // ============================================================================================

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectMotionBlurComponent::CompositorEffectMotionBlurComponent() : CompositorEffectBaseComponent(), combinePass(nullptr), blurStrength(new Variant(CompositorEffectMotionBlurComponent::AttrBlurStrength(), 0.8f, this->attributes))
    {
        this->effectName = "Motion Blur";

        this->blurStrength->setDescription("How much of the previous frame sum is kept. Range 0 to 0.99. Higher values create longer motion trails.");
    }

    CompositorEffectMotionBlurComponent::~CompositorEffectMotionBlurComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectMotionBlurComponent] Destructor compositor effect motion blur component for game object: " + this->gameObjectPtr->getName());
        this->combinePass = nullptr;
    }

    bool CompositorEffectMotionBlurComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBlurStrength())
        {
            this->setBlurStrength(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectMotionBlurComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectMotionBlurCompPtr clonedCompPtr(boost::make_shared<CompositorEffectMotionBlurComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setBlurStrength(this->blurStrength->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectMotionBlurComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectMotionBlurComponent] Init compositor effect motion blur component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/Combine";

        this->combineMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->combineMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectMotionBlurComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->combinePass = this->combineMaterial->getTechnique(0)->getPass(0);

        // Set initial value, so that the compositor starts with the loaded values
        this->setBlurStrength(this->blurStrength->getReal());

        return success;
    }

    void CompositorEffectMotionBlurComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectMotionBlurComponent::AttrBlurStrength() == attribute->getName())
        {
            this->setBlurStrength(attribute->getReal());
        }
    }

    void CompositorEffectMotionBlurComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Blur Strength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->blurStrength->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectMotionBlurComponent::getClassName(void) const
    {
        return "CompositorEffectMotionBlurComponent";
    }

    Ogre::String CompositorEffectMotionBlurComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectMotionBlurComponent::setBlurStrength(Ogre::Real blurStrength)
    {
        // Values >= 1 would accumulate forever and burn the image in, hence clamp
        if (blurStrength < 0.0f)
        {
            blurStrength = 0.0f;
        }
        if (blurStrength > 0.99f)
        {
            blurStrength = 0.99f;
        }

        this->blurStrength->setValue(blurStrength);

        if (nullptr != this->combinePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, blurStrength]()
            {
                this->combinePass->getFragmentProgramParameters()->setNamedConstant("blur", blurStrength);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectMotionBlurComponent::setBlurStrength");
        }
    }

    Ogre::Real CompositorEffectMotionBlurComponent::getBlurStrength(void) const
    {
        return this->blurStrength->getReal();
    }

    CompositorEffectMotionBlurComponent* getCompositorEffectMotionBlurComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectMotionBlurComponent>(gameObject->getComponent<CompositorEffectMotionBlurComponent>()).get();
    }

    CompositorEffectMotionBlurComponent* getCompositorEffectMotionBlurComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectMotionBlurComponent>(gameObject->getComponentFromName<CompositorEffectMotionBlurComponent>(name)).get();
    }

    void CompositorEffectMotionBlurComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectMotionBlurComponent, GameObjectComponent>("CompositorEffectMotionBlurComponent")
                .def("setBlurStrength", &CompositorEffectMotionBlurComponent::setBlurStrength)
                .def("getBlurStrength", &CompositorEffectMotionBlurComponent::getBlurStrength)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectMotionBlurComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectMotionBlurComponent", "void setBlurStrength(float blurStrength)",
            "Sets how much of the previous frame sum is kept. Range 0 to 0.99. "
            "Higher values create longer motion trails.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectMotionBlurComponent", "float getBlurStrength()", "Gets the motion blur accumulation strength.");

        gameObjectClass.def("getCompositorEffectMotionBlurComponent", &getCompositorEffectMotionBlurComponent);
        gameObjectClass.def("getCompositorEffectMotionBlurComponentFromName", &getCompositorEffectMotionBlurComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectMotionBlurComponent getCompositorEffectMotionBlurComponent()", "Gets the CompositorEffectMotionBlurComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectMotionBlurComponent getCompositorEffectMotionBlurComponentFromName(string name)", "Gets the CompositorEffectMotionBlurComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectMotionBlurComponent", &GameObjectController::cast<CompositorEffectMotionBlurComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectMotionBlurComponent castCompositorEffectMotionBlurComponent(CompositorEffectMotionBlurComponent other)", "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectRadialBlurComponent::CompositorEffectRadialBlurComponent() :
        CompositorEffectBaseComponent(),
        radialBlurPass(nullptr),
        center(new Variant(CompositorEffectRadialBlurComponent::AttrCenter(), Ogre::Vector2(0.5f, 0.5f), this->attributes)),
        minDistance(new Variant(CompositorEffectRadialBlurComponent::AttrMinDistance(), 0.2f, this->attributes)),
        maxDistance(new Variant(CompositorEffectRadialBlurComponent::AttrMaxDistance(), 0.95f, this->attributes)),
        exponent(new Variant(CompositorEffectRadialBlurComponent::AttrExponent(), 4.5f, this->attributes))
    {
        this->effectName = "Radial Blur";

        this->center->setDescription("Blur center in UV space. 0.5 0.5 is the screen center.");
        this->minDistance->setDescription("UV distance from the center where the blur starts. Inside this radius the image stays sharp.");
        this->maxDistance->setDescription("UV distance where the blur reaches full strength. Must be greater than the min distance.");
        this->exponent->setDescription("Attenuation curve between min and max distance. Higher values create a smaller, sharper blur spot.");
    }

    CompositorEffectRadialBlurComponent::~CompositorEffectRadialBlurComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectRadialBlurComponent] Destructor compositor effect radial blur component for game object: " + this->gameObjectPtr->getName());
        this->radialBlurPass = nullptr;
    }

    bool CompositorEffectRadialBlurComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCenter())
        {
            this->setCenter(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMinDistance())
        {
            this->setMinDistance(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrMaxDistance())
        {
            this->setMaxDistance(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrExponent())
        {
            this->setExponent(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectRadialBlurComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectRadialBlurCompPtr clonedCompPtr(boost::make_shared<CompositorEffectRadialBlurComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setCenter(this->center->getVector2());
        clonedCompPtr->setMinDistance(this->minDistance->getReal());
        clonedCompPtr->setMaxDistance(this->maxDistance->getReal());
        clonedCompPtr->setExponent(this->exponent->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectRadialBlurComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectRadialBlurComponent] Init compositor effect radial blur component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/RadialBlur";

        this->radialBlurMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->radialBlurMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectRadialBlurComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->radialBlurPass = this->radialBlurMaterial->getTechnique(0)->getPass(0);

        // Set initial values, so that the compositor starts with the loaded values
        this->applyCenterParams();
        this->setExponent(this->exponent->getReal());

        return success;
    }

    void CompositorEffectRadialBlurComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectRadialBlurComponent::AttrCenter() == attribute->getName())
        {
            this->setCenter(attribute->getVector2());
        }
        else if (CompositorEffectRadialBlurComponent::AttrMinDistance() == attribute->getName())
        {
            this->setMinDistance(attribute->getReal());
        }
        else if (CompositorEffectRadialBlurComponent::AttrMaxDistance() == attribute->getName())
        {
            this->setMaxDistance(attribute->getReal());
        }
        else if (CompositorEffectRadialBlurComponent::AttrExponent() == attribute->getName())
        {
            this->setExponent(attribute->getReal());
        }
    }

    void CompositorEffectRadialBlurComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Center"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->center->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Min Distance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Max Distance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Exponent"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->exponent->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectRadialBlurComponent::getClassName(void) const
    {
        return "CompositorEffectRadialBlurComponent";
    }

    Ogre::String CompositorEffectRadialBlurComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectRadialBlurComponent::applyCenterParams(void)
    {
        if (nullptr == this->radialBlurPass)
        {
            return;
        }

        Ogre::Real tempMinDistance = this->minDistance->getReal();
        Ogre::Real tempMaxDistance = this->maxDistance->getReal();

        // Guard against invalid ranges, which would create a division by zero
        if (tempMaxDistance <= tempMinDistance)
        {
            tempMaxDistance = tempMinDistance + 0.01f;
        }

        const Ogre::Vector2 tempCenter = this->center->getVector2();

        // x, y = center in UV space
        // z    = min distance
        // w    = 1 / (max - min)
        const Ogre::Vector4 centerUVPos(tempCenter.x, tempCenter.y, tempMinDistance, 1.0f / (tempMaxDistance - tempMinDistance));

        Ogre::Pass* radialBlurPass = this->radialBlurPass;
        NOWA::GraphicsModule::RenderCommand renderCommand = [radialBlurPass, centerUVPos]()
        {
            radialBlurPass->getFragmentProgramParameters()->setNamedConstant("centerUVPos", centerUVPos);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectRadialBlurComponent::applyCenterParams");
    }

    void CompositorEffectRadialBlurComponent::setCenter(const Ogre::Vector2& center)
    {
        this->center->setValue(center);
        this->applyCenterParams();
    }

    Ogre::Vector2 CompositorEffectRadialBlurComponent::getCenter(void) const
    {
        return this->center->getVector2();
    }

    void CompositorEffectRadialBlurComponent::setMinDistance(Ogre::Real minDistance)
    {
        this->minDistance->setValue(minDistance);
        this->applyCenterParams();
    }

    Ogre::Real CompositorEffectRadialBlurComponent::getMinDistance(void) const
    {
        return this->minDistance->getReal();
    }

    void CompositorEffectRadialBlurComponent::setMaxDistance(Ogre::Real maxDistance)
    {
        this->maxDistance->setValue(maxDistance);
        this->applyCenterParams();
    }

    Ogre::Real CompositorEffectRadialBlurComponent::getMaxDistance(void) const
    {
        return this->maxDistance->getReal();
    }

    void CompositorEffectRadialBlurComponent::setExponent(Ogre::Real exponent)
    {
        this->exponent->setValue(exponent);

        if (nullptr != this->radialBlurPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, exponent]()
            {
                this->radialBlurPass->getFragmentProgramParameters()->setNamedConstant("exponent", exponent);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectRadialBlurComponent::setExponent");
        }
    }

    Ogre::Real CompositorEffectRadialBlurComponent::getExponent(void) const
    {
        return this->exponent->getReal();
    }

    CompositorEffectRadialBlurComponent* getCompositorEffectRadialBlurComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectRadialBlurComponent>(gameObject->getComponent<CompositorEffectRadialBlurComponent>()).get();
    }

    CompositorEffectRadialBlurComponent* getCompositorEffectRadialBlurComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectRadialBlurComponent>(gameObject->getComponentFromName<CompositorEffectRadialBlurComponent>(name)).get();
    }

    void CompositorEffectRadialBlurComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectRadialBlurComponent, GameObjectComponent>("CompositorEffectRadialBlurComponent")
                .def("setCenter", &CompositorEffectRadialBlurComponent::setCenter)
                .def("getCenter", &CompositorEffectRadialBlurComponent::getCenter)
                .def("setMinDistance", &CompositorEffectRadialBlurComponent::setMinDistance)
                .def("getMinDistance", &CompositorEffectRadialBlurComponent::getMinDistance)
                .def("setMaxDistance", &CompositorEffectRadialBlurComponent::setMaxDistance)
                .def("getMaxDistance", &CompositorEffectRadialBlurComponent::getMaxDistance)
                .def("setExponent", &CompositorEffectRadialBlurComponent::setExponent)
                .def("getExponent", &CompositorEffectRadialBlurComponent::getExponent)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "void setCenter(Vector2 center)", "Sets the blur center in UV space. 0.5 0.5 is the screen center.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "Vector2 getCenter()", "Gets the blur center in UV space.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "void setMinDistance(float minDistance)",
            "Sets the UV distance from the center where the blur starts. "
            "Inside this radius the image stays sharp.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "float getMinDistance()", "Gets the minimum UV distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "void setMaxDistance(float maxDistance)", "Sets the UV distance where the blur reaches full strength. Must be greater than the min distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "float getMaxDistance()", "Gets the maximum UV distance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "void setExponent(float exponent)",
            "Sets the attenuation curve between min and max distance. "
            "Higher values create a smaller, sharper blur spot.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectRadialBlurComponent", "float getExponent()", "Gets the attenuation exponent.");

        gameObjectClass.def("getCompositorEffectRadialBlurComponent", &getCompositorEffectRadialBlurComponent);
        gameObjectClass.def("getCompositorEffectRadialBlurComponentFromName", &getCompositorEffectRadialBlurComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectRadialBlurComponent getCompositorEffectRadialBlurComponent()", "Gets the CompositorEffectRadialBlurComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectRadialBlurComponent getCompositorEffectRadialBlurComponentFromName(string name)", "Gets the CompositorEffectRadialBlurComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectRadialBlurComponent", &GameObjectController::cast<CompositorEffectRadialBlurComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectRadialBlurComponent castCompositorEffectRadialBlurComponent(CompositorEffectRadialBlurComponent other)", "Casts for Lua auto completion.");
    }

    // ============================================================================================
    // CompositorEffectComponents.cpp  --  ADDITIONS, PART 2 (ASCII, Laplace, Tiling)
    // ============================================================================================

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectAsciiComponent::CompositorEffectAsciiComponent() :
        CompositorEffectBaseComponent(),
        asciiPass(nullptr),
        numTiles(new Variant(CompositorEffectAsciiComponent::AttrNumTiles(), Ogre::Vector2(100.0f, 50.0f), this->attributes)),
        charBias(new Variant(CompositorEffectAsciiComponent::AttrCharBias(), 0.734375f, this->attributes))
    {
        this->effectName = "ASCII";

        this->numTiles->setDescription("Number of character tiles in x and y direction. Higher values create smaller characters and more detail.");
        this->charBias->setDescription("Bias for the character selection by luminance.");
    }

    CompositorEffectAsciiComponent::~CompositorEffectAsciiComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectAsciiComponent] Destructor compositor effect ascii component for game object: " + this->gameObjectPtr->getName());
        this->asciiPass = nullptr;
    }

    bool CompositorEffectAsciiComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrNumTiles())
        {
            this->setNumTiles(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrCharBias())
        {
            this->setCharBias(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectAsciiComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectAsciiCompPtr clonedCompPtr(boost::make_shared<CompositorEffectAsciiComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setNumTiles(this->numTiles->getVector2());
        clonedCompPtr->setCharBias(this->charBias->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectAsciiComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectAsciiComponent] Init compositor effect ascii component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/ASCII";

        this->asciiMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->asciiMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectAsciiComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->asciiPass = this->asciiMaterial->getTechnique(0)->getPass(0);

        // Set initial values, so that the compositor starts with the loaded values
        this->setNumTiles(this->numTiles->getVector2());
        this->setCharBias(this->charBias->getReal());

        return success;
    }

    void CompositorEffectAsciiComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectAsciiComponent::AttrNumTiles() == attribute->getName())
        {
            this->setNumTiles(attribute->getVector2());
        }
        else if (CompositorEffectAsciiComponent::AttrCharBias() == attribute->getName())
        {
            this->setCharBias(attribute->getReal());
        }
    }

    void CompositorEffectAsciiComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Num Tiles"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->numTiles->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Char Bias"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->charBias->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectAsciiComponent::getClassName(void) const
    {
        return "CompositorEffectAsciiComponent";
    }

    Ogre::String CompositorEffectAsciiComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectAsciiComponent::setNumTiles(const Ogre::Vector2& numTiles)
    {
        Ogre::Vector2 tempNumTiles = numTiles;

        // Guard against division by zero
        if (tempNumTiles.x < 1.0f)
        {
            tempNumTiles.x = 1.0f;
        }
        if (tempNumTiles.y < 1.0f)
        {
            tempNumTiles.y = 1.0f;
        }

        this->numTiles->setValue(tempNumTiles);

        if (nullptr != this->asciiPass)
        {
            // The shader expects the tile count plus two derived reciprocal values
            const Ogre::Vector2 iNumTiles(1.0f / tempNumTiles.x, 1.0f / tempNumTiles.y);
            const Ogre::Vector2 iNumTiles2(0.5f / tempNumTiles.x, 0.5f / tempNumTiles.y);

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, tempNumTiles, iNumTiles, iNumTiles2]()
            {
                Ogre::GpuProgramParametersSharedPtr params = this->asciiPass->getFragmentProgramParameters();
                params->setNamedConstant("numTiles", tempNumTiles);
                params->setNamedConstant("iNumTiles", iNumTiles);
                params->setNamedConstant("iNumTiles2", iNumTiles2);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectAsciiComponent::setNumTiles");
        }
    }

    Ogre::Vector2 CompositorEffectAsciiComponent::getNumTiles(void) const
    {
        return this->numTiles->getVector2();
    }

    void CompositorEffectAsciiComponent::setCharBias(Ogre::Real charBias)
    {
        this->charBias->setValue(charBias);

        if (nullptr != this->asciiPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, charBias]()
            {
                this->asciiPass->getFragmentProgramParameters()->setNamedConstant("charBias", charBias);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectAsciiComponent::setCharBias");
        }
    }

    Ogre::Real CompositorEffectAsciiComponent::getCharBias(void) const
    {
        return this->charBias->getReal();
    }

    CompositorEffectAsciiComponent* getCompositorEffectAsciiComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectAsciiComponent>(gameObject->getComponent<CompositorEffectAsciiComponent>()).get();
    }

    CompositorEffectAsciiComponent* getCompositorEffectAsciiComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectAsciiComponent>(gameObject->getComponentFromName<CompositorEffectAsciiComponent>(name)).get();
    }

    void CompositorEffectAsciiComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectAsciiComponent, GameObjectComponent>("CompositorEffectAsciiComponent")
                .def("setNumTiles", &CompositorEffectAsciiComponent::setNumTiles)
                .def("getNumTiles", &CompositorEffectAsciiComponent::getNumTiles)
                .def("setCharBias", &CompositorEffectAsciiComponent::setCharBias)
                .def("getCharBias", &CompositorEffectAsciiComponent::getCharBias)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectAsciiComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectAsciiComponent", "void setNumTiles(Vector2 numTiles)",
            "Sets the number of character tiles in x and y direction. "
            "Higher values create smaller characters and more detail.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectAsciiComponent", "Vector2 getNumTiles()", "Gets the number of character tiles.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectAsciiComponent", "void setCharBias(float charBias)", "Sets the bias for the character selection by luminance.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectAsciiComponent", "float getCharBias()", "Gets the character selection bias.");

        gameObjectClass.def("getCompositorEffectAsciiComponent", &getCompositorEffectAsciiComponent);
        gameObjectClass.def("getCompositorEffectAsciiComponentFromName", &getCompositorEffectAsciiComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectAsciiComponent getCompositorEffectAsciiComponent()", "Gets the CompositorEffectAsciiComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectAsciiComponent getCompositorEffectAsciiComponentFromName(string name)", "Gets the CompositorEffectAsciiComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectAsciiComponent", &GameObjectController::cast<CompositorEffectAsciiComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectAsciiComponent castCompositorEffectAsciiComponent(CompositorEffectAsciiComponent other)", "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectLaplaceComponent::CompositorEffectLaplaceComponent() :
        CompositorEffectBaseComponent(),
        laplacePass(nullptr),
        pixelSize(new Variant(CompositorEffectLaplaceComponent::AttrPixelSize(), 0.0031f, this->attributes)),
        scale(new Variant(CompositorEffectLaplaceComponent::AttrScale(), 1.0f, this->attributes))
    {
        this->effectName = "Laplace";

        this->pixelSize->setDescription("Sampling offset in UV space. Larger values create thicker edges.");
        this->scale->setDescription("Intensity scale of the detected edges.");
    }

    CompositorEffectLaplaceComponent::~CompositorEffectLaplaceComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectLaplaceComponent] Destructor compositor effect laplace component for game object: " + this->gameObjectPtr->getName());
        this->laplacePass = nullptr;
    }

    bool CompositorEffectLaplaceComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrPixelSize())
        {
            this->setPixelSize(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrScale())
        {
            this->setScale(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectLaplaceComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectLaplaceCompPtr clonedCompPtr(boost::make_shared<CompositorEffectLaplaceComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setPixelSize(this->pixelSize->getReal());
        clonedCompPtr->setScale(this->scale->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectLaplaceComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectLaplaceComponent] Init compositor effect laplace component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/Laplace";

        this->laplaceMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->laplaceMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectLaplaceComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->laplacePass = this->laplaceMaterial->getTechnique(0)->getPass(0);

        // Set initial values, so that the compositor starts with the loaded values
        this->setPixelSize(this->pixelSize->getReal());
        this->setScale(this->scale->getReal());

        return success;
    }

    void CompositorEffectLaplaceComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectLaplaceComponent::AttrPixelSize() == attribute->getName())
        {
            this->setPixelSize(attribute->getReal());
        }
        else if (CompositorEffectLaplaceComponent::AttrScale() == attribute->getName())
        {
            this->setScale(attribute->getReal());
        }
    }

    void CompositorEffectLaplaceComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Pixel Size"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pixelSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Scale"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->scale->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectLaplaceComponent::getClassName(void) const
    {
        return "CompositorEffectLaplaceComponent";
    }

    Ogre::String CompositorEffectLaplaceComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectLaplaceComponent::setPixelSize(Ogre::Real pixelSize)
    {
        this->pixelSize->setValue(pixelSize);

        if (nullptr != this->laplacePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, pixelSize]()
            {
                this->laplacePass->getFragmentProgramParameters()->setNamedConstant("pixelSize", pixelSize);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLaplaceComponent::setPixelSize");
        }
    }

    Ogre::Real CompositorEffectLaplaceComponent::getPixelSize(void) const
    {
        return this->pixelSize->getReal();
    }

    void CompositorEffectLaplaceComponent::setScale(Ogre::Real scale)
    {
        this->scale->setValue(scale);

        if (nullptr != this->laplacePass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, scale]()
            {
                this->laplacePass->getFragmentProgramParameters()->setNamedConstant("scale", scale);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectLaplaceComponent::setScale");
        }
    }

    Ogre::Real CompositorEffectLaplaceComponent::getScale(void) const
    {
        return this->scale->getReal();
    }

    CompositorEffectLaplaceComponent* getCompositorEffectLaplaceComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectLaplaceComponent>(gameObject->getComponent<CompositorEffectLaplaceComponent>()).get();
    }

    CompositorEffectLaplaceComponent* getCompositorEffectLaplaceComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectLaplaceComponent>(gameObject->getComponentFromName<CompositorEffectLaplaceComponent>(name)).get();
    }

    void CompositorEffectLaplaceComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectLaplaceComponent, GameObjectComponent>("CompositorEffectLaplaceComponent")
                .def("setPixelSize", &CompositorEffectLaplaceComponent::setPixelSize)
                .def("getPixelSize", &CompositorEffectLaplaceComponent::getPixelSize)
                .def("setScale", &CompositorEffectLaplaceComponent::setScale)
                .def("getScale", &CompositorEffectLaplaceComponent::getScale)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLaplaceComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLaplaceComponent", "void setPixelSize(float pixelSize)", "Sets the sampling offset in UV space. Larger values create thicker edges.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLaplaceComponent", "float getPixelSize()", "Gets the sampling offset.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLaplaceComponent", "void setScale(float scale)", "Sets the intensity scale of the detected edges.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectLaplaceComponent", "float getScale()", "Gets the edge intensity scale.");

        gameObjectClass.def("getCompositorEffectLaplaceComponent", &getCompositorEffectLaplaceComponent);
        gameObjectClass.def("getCompositorEffectLaplaceComponentFromName", &getCompositorEffectLaplaceComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectLaplaceComponent getCompositorEffectLaplaceComponent()", "Gets the CompositorEffectLaplaceComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectLaplaceComponent getCompositorEffectLaplaceComponentFromName(string name)", "Gets the CompositorEffectLaplaceComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectLaplaceComponent", &GameObjectController::cast<CompositorEffectLaplaceComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectLaplaceComponent castCompositorEffectLaplaceComponent(CompositorEffectLaplaceComponent other)", "Casts for Lua auto completion.");
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectTilingComponent::CompositorEffectTilingComponent() :
        CompositorEffectBaseComponent(),
        tilingPass(nullptr),
        numTiles(new Variant(CompositorEffectTilingComponent::AttrNumTiles(), 75.0f, this->attributes)),
        threshold(new Variant(CompositorEffectTilingComponent::AttrThreshold(), 0.15f, this->attributes))
    {
        this->effectName = "Tiling";

        this->numTiles->setDescription("Number of tiles across the screen.");
        this->threshold->setDescription("Edge threshold inside each tile.");
    }

    CompositorEffectTilingComponent::~CompositorEffectTilingComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectTilingComponent] Destructor compositor effect tiling component for game object: " + this->gameObjectPtr->getName());
        this->tilingPass = nullptr;
    }

    bool CompositorEffectTilingComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrNumTiles())
        {
            this->setNumTiles(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrThreshold())
        {
            this->setThreshold(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectTilingComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectTilingCompPtr clonedCompPtr(boost::make_shared<CompositorEffectTilingComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setNumTiles(this->numTiles->getReal());
        clonedCompPtr->setThreshold(this->threshold->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectTilingComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectTilingComponent] Init compositor effect tiling component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/Tiling";

        this->tilingMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->tilingMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectTilingComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->tilingPass = this->tilingMaterial->getTechnique(0)->getPass(0);

        // Set initial values, so that the compositor starts with the loaded values
        this->setNumTiles(this->numTiles->getReal());
        this->setThreshold(this->threshold->getReal());

        return success;
    }

    void CompositorEffectTilingComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (CompositorEffectTilingComponent::AttrNumTiles() == attribute->getName())
        {
            this->setNumTiles(attribute->getReal());
        }
        else if (CompositorEffectTilingComponent::AttrThreshold() == attribute->getName())
        {
            this->setThreshold(attribute->getReal());
        }
    }

    void CompositorEffectTilingComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Num Tiles"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->numTiles->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Threshold"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->threshold->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String CompositorEffectTilingComponent::getClassName(void) const
    {
        return "CompositorEffectTilingComponent";
    }

    Ogre::String CompositorEffectTilingComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    void CompositorEffectTilingComponent::setNumTiles(Ogre::Real numTiles)
    {
        // Guard against division by zero in the shader
        if (numTiles < 1.0f)
        {
            numTiles = 1.0f;
        }

        this->numTiles->setValue(numTiles);

        if (nullptr != this->tilingPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, numTiles]()
            {
                this->tilingPass->getFragmentProgramParameters()->setNamedConstant("NumTiles", numTiles);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectTilingComponent::setNumTiles");
        }
    }

    Ogre::Real CompositorEffectTilingComponent::getNumTiles(void) const
    {
        return this->numTiles->getReal();
    }

    void CompositorEffectTilingComponent::setThreshold(Ogre::Real threshold)
    {
        this->threshold->setValue(threshold);

        if (nullptr != this->tilingPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, threshold]()
            {
                this->tilingPass->getFragmentProgramParameters()->setNamedConstant("Threshold", threshold);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectTilingComponent::setThreshold");
        }
    }

    Ogre::Real CompositorEffectTilingComponent::getThreshold(void) const
    {
        return this->threshold->getReal();
    }

    CompositorEffectTilingComponent* getCompositorEffectTilingComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectTilingComponent>(gameObject->getComponent<CompositorEffectTilingComponent>()).get();
    }

    CompositorEffectTilingComponent* getCompositorEffectTilingComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectTilingComponent>(gameObject->getComponentFromName<CompositorEffectTilingComponent>(name)).get();
    }

    void CompositorEffectTilingComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectTilingComponent, GameObjectComponent>("CompositorEffectTilingComponent")
                .def("setNumTiles", &CompositorEffectTilingComponent::setNumTiles)
                .def("getNumTiles", &CompositorEffectTilingComponent::getNumTiles)
                .def("setThreshold", &CompositorEffectTilingComponent::setThreshold)
                .def("getThreshold", &CompositorEffectTilingComponent::getThreshold)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectTilingComponent", "class inherits GameObjectComponent", getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectTilingComponent", "void setNumTiles(float numTiles)", "Sets the number of tiles across the screen.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectTilingComponent", "float getNumTiles()", "Gets the number of tiles.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectTilingComponent", "void setThreshold(float threshold)", "Sets the edge threshold inside each tile.");
        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectTilingComponent", "float getThreshold()", "Gets the edge threshold.");

        gameObjectClass.def("getCompositorEffectTilingComponent", &getCompositorEffectTilingComponent);
        gameObjectClass.def("getCompositorEffectTilingComponentFromName", &getCompositorEffectTilingComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectTilingComponent getCompositorEffectTilingComponent()", "Gets the CompositorEffectTilingComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectTilingComponent getCompositorEffectTilingComponentFromName(string name)", "Gets the CompositorEffectTilingComponent by name.");
        gameObjectControllerClass.def("castCompositorEffectTilingComponent", &GameObjectController::cast<CompositorEffectTilingComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectTilingComponent castCompositorEffectTilingComponent(CompositorEffectTilingComponent other)", "Casts for Lua auto completion.");
    }

    // ============================================================================================
    // CompositorEffectComponents.cpp  --  ADDITIONS, PART 3 (Night Vision, Dither, Posterize)
    // ============================================================================================

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectNightVisionComponent::CompositorEffectNightVisionComponent() : CompositorEffectBaseComponent(), pass(nullptr)
    {
        this->effectName = "Night Vision";
    }

    CompositorEffectNightVisionComponent::~CompositorEffectNightVisionComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectNightVisionComponent] Destructor compositor effect night vision component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectNightVisionComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        return success;
    }

    GameObjectCompPtr CompositorEffectNightVisionComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectNightVisionCompPtr clonedCompPtr(boost::make_shared<CompositorEffectNightVisionComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectNightVisionComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectNightVisionComponent] Init compositor effect night vision component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/NightVision";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectNightVisionComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->pass = this->material->getTechnique(0)->getPass(0);

        return success;
    }

    void CompositorEffectNightVisionComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);
    }

    void CompositorEffectNightVisionComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);
    }

    Ogre::String CompositorEffectNightVisionComponent::getClassName(void) const
    {
        return "CompositorEffectNightVisionComponent";
    }

    Ogre::String CompositorEffectNightVisionComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectDitherComponent::CompositorEffectDitherComponent() : CompositorEffectBaseComponent(), pass(nullptr)
    {
        this->effectName = "Dither";
    }

    CompositorEffectDitherComponent::~CompositorEffectDitherComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectDitherComponent] Destructor compositor effect dither component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectDitherComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        return success;
    }

    GameObjectCompPtr CompositorEffectDitherComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectDitherCompPtr clonedCompPtr(boost::make_shared<CompositorEffectDitherComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectDitherComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectDitherComponent] Init compositor effect dither component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/Dither";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectDitherComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->pass = this->material->getTechnique(0)->getPass(0);

        return success;
    }

    void CompositorEffectDitherComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);
    }

    void CompositorEffectDitherComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);
    }

    Ogre::String CompositorEffectDitherComponent::getClassName(void) const
    {
        return "CompositorEffectDitherComponent";
    }

    Ogre::String CompositorEffectDitherComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectPosterizeComponent::CompositorEffectPosterizeComponent() : CompositorEffectBaseComponent(), pass(nullptr)
    {
        this->effectName = "Posterize";
    }

    CompositorEffectPosterizeComponent::~CompositorEffectPosterizeComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectPosterizeComponent] Destructor compositor effect posterize component for game object: " + this->gameObjectPtr->getName());
        this->pass = nullptr;
    }

    bool CompositorEffectPosterizeComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        return success;
    }

    GameObjectCompPtr CompositorEffectPosterizeComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectPosterizeCompPtr clonedCompPtr(boost::make_shared<CompositorEffectPosterizeComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectPosterizeComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectPosterizeComponent] Init compositor effect posterize component for game object: " + this->gameObjectPtr->getName());

        const Ogre::String materialName = "Postprocess/Posterize";

        this->material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
        if (true == this->material.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectPosterizeComponent] Could not set: " + this->effectName + " because the material: '" + materialName + "' does not exist!");
            return false;
        }

        this->pass = this->material->getTechnique(0)->getPass(0);

        return success;
    }

    void CompositorEffectPosterizeComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);
    }

    void CompositorEffectPosterizeComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);
    }

    Ogre::String CompositorEffectPosterizeComponent::getClassName(void) const
    {
        return "CompositorEffectPosterizeComponent";
    }

    Ogre::String CompositorEffectPosterizeComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////

    CompositorEffectStargateTravelComponent::CompositorEffectStargateTravelComponent() :
        CompositorEffectBaseComponent(),
        travelPass(nullptr),
        currentTime(0.0f),
        bComplete(false),
        duration(new Variant(CompositorEffectStargateTravelComponent::AttrDuration(), 3.5f, this->attributes)),
        tunnelColor(new Variant(CompositorEffectStargateTravelComponent::AttrTunnelColor(), Ogre::Vector3(0.1f, 0.4f, 0.9f), this->attributes)),
        ringFrequency(new Variant(CompositorEffectStargateTravelComponent::AttrRingFrequency(), 8.0f, this->attributes)),
        ringSpeed(new Variant(CompositorEffectStargateTravelComponent::AttrRingSpeed(), 6.0f, this->attributes)),
        distortionStrength(new Variant(CompositorEffectStargateTravelComponent::AttrDistortionStrength(), 1.0f, this->attributes)),
        brightness(new Variant(CompositorEffectStargateTravelComponent::AttrBrightness(), 1.2f, this->attributes))
    {
        this->effectName = "Stargate Travel";

        this->duration->setConstraints(0.5f, 30.0f);
        this->ringFrequency->setConstraints(2.0f, 20.0f);
        this->ringSpeed->setConstraints(1.0f, 20.0f);
        this->distortionStrength->setConstraints(0.0f, 5.0f);
        this->brightness->setConstraints(0.1f, 3.0f);
    }

    CompositorEffectStargateTravelComponent::~CompositorEffectStargateTravelComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectStargateTravelComponent] Destructor for game object: " + this->gameObjectPtr->getName());

        this->travelPass = nullptr;
    }

    bool CompositorEffectStargateTravelComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDuration())
        {
            this->setDuration(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrTunnelColor())
        {
            this->setTunnelColor(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRingFrequency())
        {
            this->setRingFrequency(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrRingSpeed())
        {
            this->setRingSpeed(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrDistortionStrength())
        {
            this->setDistortionStrength(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == AttrBrightness())
        {
            this->setBrightness(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr CompositorEffectStargateTravelComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        CompositorEffectStargateTravelCompPtr clonedCompPtr(boost::make_shared<CompositorEffectStargateTravelComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setDuration(this->duration->getReal());
        clonedCompPtr->setTunnelColor(this->tunnelColor->getVector3());
        clonedCompPtr->setRingFrequency(this->ringFrequency->getReal());
        clonedCompPtr->setRingSpeed(this->ringSpeed->getReal());
        clonedCompPtr->setDistortionStrength(this->distortionStrength->getReal());
        clonedCompPtr->setBrightness(this->brightness->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));

        return clonedCompPtr;
    }

    bool CompositorEffectStargateTravelComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[CompositorEffectStargateTravelComponent] Init for game object: " + this->gameObjectPtr->getName());

        const Ogre::String matName = "Postprocess/StargateTravel";
        this->travelMaterial = Ogre::MaterialManager::getSingletonPtr()->getByName(matName);

        if (this->travelMaterial.isNull())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectStargateTravelComponent] Material not found: '" + matName + "'");
            return false;
        }

        this->travelPass = this->travelMaterial->getTechnique(0)->getPass(0);

        if (nullptr != this->workspaceBaseComponent)
        {
            const float aspect = this->camera->getAspectRatio();
            const float dur = this->duration->getReal();

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, aspect, dur]()
            {
                auto* params = this->travelPass->getFragmentProgramParameters().get();
                params->setNamedConstant("aspectRatio", aspect);
                params->setNamedConstant("durationSeconds", dur);
                // Sentinel: t = (elapsedTime - 1e10) / dur < 0 → effect invisible
                params->setNamedConstant("startTimeSeconds", 1.0e10f);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::postInit");
        }

        // Push colour / visual params once
        this->setTunnelColor(this->tunnelColor->getVector3());
        this->setRingFrequency(this->ringFrequency->getReal());
        this->setRingSpeed(this->ringSpeed->getReal());
        this->setDistortionStrength(this->distortionStrength->getReal());
        this->setBrightness(this->brightness->getReal());

        return success;
    }

    void CompositorEffectStargateTravelComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();
    }

    void CompositorEffectStargateTravelComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        const Ogre::String& name = attribute->getName();

        if (name == AttrDuration())
        {
            this->setDuration(attribute->getReal());
        }
        else if (name == AttrTunnelColor())
        {
            this->setTunnelColor(attribute->getVector3());
        }
        else if (name == AttrRingFrequency())
        {
            this->setRingFrequency(attribute->getReal());
        }
        else if (name == AttrRingSpeed())
        {
            this->setRingSpeed(attribute->getReal());
        }
        else if (name == AttrDistortionStrength())
        {
            this->setDistortionStrength(attribute->getReal());
        }
        else if (name == AttrBrightness())
        {
            this->setBrightness(attribute->getReal());
        }
    }

    void CompositorEffectStargateTravelComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        CompositorEffectBaseComponent::writeXML(propertiesXML, doc);

        auto writeReal = [&](const char* n, Ogre::Real v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "6"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };
        auto writeVec3 = [&](const char* n, const Ogre::Vector3& v)
        {
            xml_node<>* p = doc.allocate_node(node_element, "property");
            p->append_attribute(doc.allocate_attribute("type", "9"));
            p->append_attribute(doc.allocate_attribute("name", n));
            p->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, v)));
            propertiesXML->append_node(p);
        };

        writeReal("Duration", this->duration->getReal());
        writeVec3("Tunnel Color", this->tunnelColor->getVector3());
        writeReal("Ring Frequency", this->ringFrequency->getReal());
        writeReal("Ring Speed", this->ringSpeed->getReal());
        writeReal("Distortion Strength", this->distortionStrength->getReal());
        writeReal("Brightness", this->brightness->getReal());
    }

    Ogre::String CompositorEffectStargateTravelComponent::getClassName(void) const
    {
        return "CompositorEffectStargateTravelComponent";
    }

    Ogre::String CompositorEffectStargateTravelComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    // -----------------------------------------------------------------------
    // update() — ONLY game-thread bookkeeping. Zero GPU work.
    // -----------------------------------------------------------------------

    void CompositorEffectStargateTravelComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating)
        {
            return;
        }

        if (false == this->activated->getBool())
        {
            return;
        }

        if (true == this->bComplete)
        {
            return;
        }

        this->currentTime += dt;

        if (this->currentTime < this->duration->getReal())
        {
            return;
        }

        // Travel complete
        this->bComplete = true;
        this->enableEffect(this->effectName, false);

        if (true == this->closureFunctionReactOnComplete.empty())
        {
            return;
        }

        auto closureListCopy = this->closureFunctionReactOnComplete;

        NOWA::AppStateManager::LogicCommand logicCommand = [closureListCopy]()
        {
            for (const auto& closure : closureListCopy)
            {
                if (false == closure.is_valid())
                {
                    continue;
                }
                try
                {
                    luabind::call_function<void>(closure);
                }
                catch (luabind::error& error)
                {
                    luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                    std::stringstream msg;
                    msg << errorMsg;
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[CompositorEffectStargateTravelComponent] "
                                                                                    "Caught error in 'reactOnComplete' "
                                                                                    "Error: " +
                                                                                        Ogre::String(error.what()) + " details: " + msg.str());
                }
            }
        };

        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    // -----------------------------------------------------------------------
    // Playback
    // -----------------------------------------------------------------------

    void CompositorEffectStargateTravelComponent::startTravel(void)
    {
        if (nullptr == this->travelPass)
        {
            return;
        }

        this->currentTime = 0.0f;
        this->bComplete = false;

        const float startT = static_cast<float>(Ogre::Root::getSingleton().getTimer()->getMilliseconds()) * 0.001f;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, startT]()
        {
            this->travelPass->getFragmentProgramParameters()->setNamedConstant("startTimeSeconds", startT);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::startTravel");

        this->enableEffect(this->effectName, true);
    }

    void CompositorEffectStargateTravelComponent::stopTravel(void)
    {
        if (nullptr == this->travelPass)
        {
            return;
        }

        this->currentTime = 0.0f;
        this->bComplete = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->travelPass->getFragmentProgramParameters()->setNamedConstant("startTimeSeconds", 1.0e10f);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::stopTravel");

        this->enableEffect(this->effectName, false);
    }

    bool CompositorEffectStargateTravelComponent::isComplete(void) const
    {
        return this->bComplete;
    }

    // -----------------------------------------------------------------------
    // Lua callback
    // -----------------------------------------------------------------------

    void CompositorEffectStargateTravelComponent::reactOnComplete(luabind::object closureFunction)
    {
        if (closureFunction.is_valid() && luabind::type(closureFunction) == LUA_TFUNCTION)
        {
            this->closureFunctionReactOnComplete.emplace_back(closureFunction);
        }
        else
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[CompositorEffectStargateTravelComponent] reactOnComplete: "
                                                                                "invalid Lua function passed.");
        }
    }

    // -----------------------------------------------------------------------
    // Setters / getters
    // -----------------------------------------------------------------------

    void CompositorEffectStargateTravelComponent::setDuration(Ogre::Real seconds)
    {
        seconds = Ogre::Math::Clamp(seconds, 0.5f, 30.0f);
        this->duration->setValue(seconds);

        if (nullptr != this->travelPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, seconds]()
            {
                this->travelPass->getFragmentProgramParameters()->setNamedConstant("durationSeconds", seconds);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::setDuration");
        }
    }

    Ogre::Real CompositorEffectStargateTravelComponent::getDuration(void) const
    {
        return this->duration->getReal();
    }

    void CompositorEffectStargateTravelComponent::setTunnelColor(const Ogre::Vector3& color)
    {
        this->tunnelColor->setValue(color);

        if (nullptr != this->travelPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, color]()
            {
                this->travelPass->getFragmentProgramParameters()->setNamedConstant("tunnelColor", color);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::setTunnelColor");
        }
    }

    Ogre::Vector3 CompositorEffectStargateTravelComponent::getTunnelColor(void) const
    {
        return this->tunnelColor->getVector3();
    }

    void CompositorEffectStargateTravelComponent::setRingFrequency(Ogre::Real freq)
    {
        this->ringFrequency->setValue(freq);

        if (nullptr != this->travelPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, freq]()
            {
                this->travelPass->getFragmentProgramParameters()->setNamedConstant("ringFrequency", freq);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::setRingFrequency");
        }
    }

    Ogre::Real CompositorEffectStargateTravelComponent::getRingFrequency(void) const
    {
        return this->ringFrequency->getReal();
    }

    void CompositorEffectStargateTravelComponent::setRingSpeed(Ogre::Real speed)
    {
        this->ringSpeed->setValue(speed);

        if (nullptr != this->travelPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, speed]()
            {
                this->travelPass->getFragmentProgramParameters()->setNamedConstant("ringSpeed", speed);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::setRingSpeed");
        }
    }

    Ogre::Real CompositorEffectStargateTravelComponent::getRingSpeed(void) const
    {
        return this->ringSpeed->getReal();
    }

    void CompositorEffectStargateTravelComponent::setDistortionStrength(Ogre::Real strength)
    {
        this->distortionStrength->setValue(strength);

        if (nullptr != this->travelPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, strength]()
            {
                this->travelPass->getFragmentProgramParameters()->setNamedConstant("distortionStrength", strength);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::setDistortionStrength");
        }
    }

    Ogre::Real CompositorEffectStargateTravelComponent::getDistortionStrength(void) const
    {
        return this->distortionStrength->getReal();
    }

    void CompositorEffectStargateTravelComponent::setBrightness(Ogre::Real brightness)
    {
        this->brightness->setValue(brightness);

        if (nullptr != this->travelPass)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, brightness]()
            {
                this->travelPass->getFragmentProgramParameters()->setNamedConstant("brightness", brightness);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "CompositorEffectStargateTravelComponent::setBrightness");
        }
    }

    Ogre::Real CompositorEffectStargateTravelComponent::getBrightness(void) const
    {
        return this->brightness->getReal();
    }

    // -----------------------------------------------------------------------
    // Lua API registration + documentation
    // -----------------------------------------------------------------------

    CompositorEffectStargateTravelComponent* getCompositorEffectStargateTravelComponent(GameObject* gameObject)
    {
        return makeStrongPtr<CompositorEffectStargateTravelComponent>(gameObject->getComponent<CompositorEffectStargateTravelComponent>()).get();
    }

    CompositorEffectStargateTravelComponent* getCompositorEffectStargateTravelComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<CompositorEffectStargateTravelComponent>(gameObject->getComponentFromName<CompositorEffectStargateTravelComponent>(name)).get();
    }

    void CompositorEffectStargateTravelComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        luabind::module(lua)[luabind::class_<CompositorEffectStargateTravelComponent, GameObjectComponent>("CompositorEffectStargateTravelComponent")
                .def("startTravel", &CompositorEffectStargateTravelComponent::startTravel)
                .def("stopTravel", &CompositorEffectStargateTravelComponent::stopTravel)
                .def("isComplete", &CompositorEffectStargateTravelComponent::isComplete)
                .def("setDuration", &CompositorEffectStargateTravelComponent::setDuration)
                .def("getDuration", &CompositorEffectStargateTravelComponent::getDuration)
                .def("setTunnelColor", &CompositorEffectStargateTravelComponent::setTunnelColor)
                .def("getTunnelColor", &CompositorEffectStargateTravelComponent::getTunnelColor)
                .def("setRingFrequency", &CompositorEffectStargateTravelComponent::setRingFrequency)
                .def("getRingFrequency", &CompositorEffectStargateTravelComponent::getRingFrequency)
                .def("setRingSpeed", &CompositorEffectStargateTravelComponent::setRingSpeed)
                .def("getRingSpeed", &CompositorEffectStargateTravelComponent::getRingSpeed)
                .def("setDistortionStrength", &CompositorEffectStargateTravelComponent::setDistortionStrength)
                .def("getDistortionStrength", &CompositorEffectStargateTravelComponent::getDistortionStrength)
                .def("setBrightness", &CompositorEffectStargateTravelComponent::setBrightness)
                .def("getBrightness", &CompositorEffectStargateTravelComponent::getBrightness)
                .def("reactOnComplete", &CompositorEffectStargateTravelComponent::reactOnComplete)];

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "class inherits GameObjectComponent", getStaticInfoText());

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void startTravel()",
            "Starts the wormhole travel sequence from the beginning. "
            "Resets the animation timer and enables the effect. "
            "Call this from Lua when an agent enters the stargate.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void stopTravel()",
            "Immediately stops and hides the travel effect. "
            "Does NOT fire the reactOnComplete callback.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "bool isComplete()",
            "Returns true once the full travel sequence has played. "
            "Resets to false when startTravel() is called again.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void setDuration(float seconds)",
            "Sets the total duration of the wormhole travel sequence in seconds. "
            "Range [0.5..30]. Default 3.5.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "float getDuration()", "Gets the total travel duration in seconds.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void setTunnelColor(Vector3 color)",
            "Sets the base RGB colour of the wormhole tunnel. "
            "Default blue-teal (0.1, 0.4, 0.9). "
            "Try (0.9, 0.3, 0.1) for a fire-coloured portal.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "Vector3 getTunnelColor()", "Gets the base RGB colour of the wormhole tunnel.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void setRingFrequency(float freq)",
            "Sets the number of visible ring bands in the tunnel. "
            "Range [2..20]. Default 8.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "float getRingFrequency()", "Gets the ring band frequency.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void setRingSpeed(float speed)",
            "Sets how fast the rings converge toward the tunnel centre. "
            "Higher values feel faster. Range [1..20]. Default 6.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "float getRingSpeed()", "Gets the ring convergence speed.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void setDistortionStrength(float strength)",
            "Sets the chromatic aberration amount (colour fringing on ring edges). "
            "Range [0..5]. Default 1. Set to 0 to disable.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "float getDistortionStrength()", "Gets the chromatic aberration strength.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void setBrightness(float brightness)",
            "Sets the overall brightness scale of the tunnel. "
            "Range [0.1..3]. Default 1.2.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "float getBrightness()", "Gets the tunnel brightness scale.");

        LuaScriptApi::getInstance()->addClassToCollection("CompositorEffectStargateTravelComponent", "void reactOnComplete(func closure)",
            "Registers a Lua function called when the travel sequence finishes. "
            "Signature: function onComplete(). Multiple callbacks can be registered. "
            "Example: gateComp:reactOnComplete(function() player:teleport(dest) end)");

        gameObjectClass.def("getCompositorEffectStargateTravelComponent", &getCompositorEffectStargateTravelComponent);
        gameObjectClass.def("getCompositorEffectStargateTravelComponentFromName", &getCompositorEffectStargateTravelComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectStargateTravelComponent getCompositorEffectStargateTravelComponent()", "Gets the CompositorEffectStargateTravelComponent.");

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "CompositorEffectStargateTravelComponent getCompositorEffectStargateTravelComponentFromName(string name)", "Gets the CompositorEffectStargateTravelComponent by name.");

        gameObjectControllerClass.def("castCompositorEffectStargateTravelComponent", &GameObjectController::cast<CompositorEffectStargateTravelComponent>);

        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "CompositorEffectStargateTravelComponent castCompositorEffectStargateTravelComponent(CompositorEffectStargateTravelComponent other)", "Casts for Lua auto completion.");
    }

}; // namespace end
