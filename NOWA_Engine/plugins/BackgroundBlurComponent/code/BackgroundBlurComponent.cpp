#include "NOWAPrecompiled.h"
#include "BackgroundBlurComponent.h"
#include "gameobject/CameraComponent.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/WorkspaceComponents.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "main/Events.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"
#include "OgreMaterialManager.h"
#include "OgrePass.h"
#include "OgreTechnique.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        const Ogre::String NODE_NAME = "BackgroundBlur";
        const Ogre::String NODE_NAME_MSAA = "BackgroundBlurMsaa";

        Ogre::Pass* getFirstPass(const Ogre::String& materialName)
        {
            Ogre::MaterialPtr material = Ogre::MaterialManager::getSingletonPtr()->getByName(materialName);
            if (true == material.isNull())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[BackgroundBlurComponent] Material not found: '" + materialName + "'");
                return nullptr;
            }
            return material->getTechnique(0)->getPass(0);
        }
    }

    BackgroundBlurComponent::BackgroundBlurComponent() :
        CompositorEffectBaseComponent(),
        name("BackgroundBlurComponent"),
        blurPassH(nullptr),
        blurPassV(nullptr),
        compositePass(nullptr),
        compositePassMsaa(nullptr),
        simulating(false),
        strength(new Variant(BackgroundBlurComponent::AttrStrength(), 0.85f, this->attributes)),
        blurRadius(new Variant(BackgroundBlurComponent::AttrBlurRadius(), 0.004f, this->attributes))
    {
        this->effectName = NODE_NAME;

        this->strength->setConstraints(0.0f, 1.0f);
        this->strength->setDescription("How strong the background (parallax layers and sky) is blurred: 0 = sharp, 1 = fully blurred. The level itself always stays sharp.");

        this->blurRadius->setConstraints(0.0f, 0.02f);
        this->blurRadius->setDescription("Distance between two blur taps in screen height units (0.004 = 0.4 % of the screen height). The visible blur is about 3 times this value.");
    }

    BackgroundBlurComponent::~BackgroundBlurComponent()
    {
        this->blurPassH = nullptr;
        this->blurPassV = nullptr;
        this->compositePass = nullptr;
        this->compositePassMsaa = nullptr;
    }

    const Ogre::String& BackgroundBlurComponent::getName() const
    {
        return this->name;
    }

    void BackgroundBlurComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<BackgroundBlurComponent>(BackgroundBlurComponent::getStaticClassId(), BackgroundBlurComponent::getStaticClassName());
    }

    void BackgroundBlurComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool BackgroundBlurComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = CompositorEffectBaseComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == BackgroundBlurComponent::AttrStrength())
        {
            this->strength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.85f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == BackgroundBlurComponent::AttrBlurRadius())
        {
            this->blurRadius->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.004f));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr BackgroundBlurComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool BackgroundBlurComponent::postInit(void)
    {
        bool success = CompositorEffectBaseComponent::postInit();

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[BackgroundBlurComponent] Init component for game object: " + this->gameObjectPtr->getName());

        AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &BackgroundBlurComponent::handleWorkspaceRecreated), EventDataHdrActivated::getStaticEventType());

        // Both nodes (BackgroundBlur, BackgroundBlurMsaa) share the blur materials, only mask and composite have an Msaa variant.
        this->blurPassH = getFirstPass("Postprocess/BackgroundBlurH");
        this->blurPassV = getFirstPass("Postprocess/BackgroundBlurV");
        this->compositePass = getFirstPass("Postprocess/BackgroundBlurComposite");
        this->compositePassMsaa = getFirstPass("Postprocess/BackgroundBlurCompositeMsaa");

        if (nullptr == this->blurPassH || nullptr == this->blurPassV || nullptr == this->compositePass || nullptr == this->compositePassMsaa)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[BackgroundBlurComponent] Could not set: " + this->effectName + " because the materials of BackgroundBlur.material do not exist!");
            return false;
        }

        Ogre::Pass* passes[4] = {this->blurPassH, this->blurPassV, this->compositePass, this->compositePassMsaa};
        NOWA::GraphicsModule::RenderCommand renderCommand = [passes]()
        {
            // Values of a uniform the shader compiler removed must not throw
            for (Ogre::Pass* pass : passes)
            {
                pass->getFragmentProgramParameters()->setIgnoreMissingParams(true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "BackgroundBlurComponent::postInit");

        this->pushParameters();

        return success;
    }

    bool BackgroundBlurComponent::isWorkspaceMsaa(void) const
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

    void BackgroundBlurComponent::enableEffect(const Ogre::String& effectName, bool enabled)
    {
        const bool msaa = this->isWorkspaceMsaa();
        const Ogre::String usedNode = (true == msaa) ? NODE_NAME_MSAA : NODE_NAME;
        const Ogre::String unusedNode = (true == msaa) ? NODE_NAME : NODE_NAME_MSAA;

        this->effectName = usedNode;

        CompositorEffectBaseComponent::enableEffect(unusedNode, false);
        CompositorEffectBaseComponent::enableEffect(usedNode, enabled);
    }

    bool BackgroundBlurComponent::connect(void)
    {
        bool success = CompositorEffectBaseComponent::connect();
        this->simulating = true;
        return success;
    }

    bool BackgroundBlurComponent::disconnect(void)
    {
        this->simulating = false;
        return CompositorEffectBaseComponent::disconnect();
    }

    void BackgroundBlurComponent::onRemoveComponent(void)
    {
        CompositorEffectBaseComponent::onRemoveComponent();

        AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &BackgroundBlurComponent::handleWorkspaceRecreated), EventDataHdrActivated::getStaticEventType());
    }

    void BackgroundBlurComponent::handleWorkspaceRecreated(NOWA::EventDataPtr eventData)
    {
        if (false == NOWA::AppStateManager::getSingletonPtr()->isSafeToDispatchEvents())
        {
            return;
        }

        boost::shared_ptr<EventDataHdrActivated> castEventData = boost::static_pointer_cast<EventDataHdrActivated>(eventData);

        // Only the workspace this effect belongs to. Outside of the simulation the effect stays off (like after WorkspaceBaseComponent::disconnect).
        if (castEventData->getGameObjectId() != this->workspaceGameObjectId->getULong() || false == this->simulating || false == this->isActivated())
        {
            return;
        }

        // The new workspace has added the node switched off: enable it again. Goes through the base class, only it is a friend of WorkspaceBaseComponent (also enables the other active effects and chains all nodes)
        CompositorEffectBaseComponent::setActivated(true);

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[BackgroundBlurComponent] Workspace recreated, effect: " + this->effectName + " switched on again for game object: " + this->gameObjectPtr->getName());
    }

    void BackgroundBlurComponent::actualizeValue(Variant* attribute)
    {
        CompositorEffectBaseComponent::actualizeValue(attribute);

        if (BackgroundBlurComponent::AttrStrength() == attribute->getName())
        {
            this->setStrength(attribute->getReal());
        }
        else if (BackgroundBlurComponent::AttrBlurRadius() == attribute->getName())
        {
            this->setBlurRadius(attribute->getReal());
        }
    }

    void BackgroundBlurComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "Strength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->strength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Blur Radius"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->blurRadius->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String BackgroundBlurComponent::getClassName(void) const
    {
        return "BackgroundBlurComponent";
    }

    Ogre::String BackgroundBlurComponent::getParentClassName(void) const
    {
        return "CompositorEffectBaseComponent";
    }

    bool BackgroundBlurComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Once, on the game object with the camera (the effect belongs to its workspace)
        return nullptr != NOWA::makeStrongPtr(gameObject->getComponent<CameraComponent>()) && nullptr == NOWA::makeStrongPtr(gameObject->getComponent<BackgroundBlurComponent>());
    }

    void BackgroundBlurComponent::pushParameters(void)
    {
        if (nullptr == this->blurPassH || nullptr == this->blurPassV || nullptr == this->compositePass || nullptr == this->compositePassMsaa)
        {
            return;
        }

        const Ogre::Real strengthValue = this->strength->getReal();
        const Ogre::Real blurStep = this->blurRadius->getReal();
        Ogre::Pass* passH = this->blurPassH;
        Ogre::Pass* passV = this->blurPassV;
        Ogre::Pass* passComposite = this->compositePass;
        Ogre::Pass* passCompositeMsaa = this->compositePassMsaa;

        // Not waiting: Lua may change values every frame (e.g. a fade), the materials live as long as the program
        NOWA::GraphicsModule::RenderCommand renderCommand = [passH, passV, passComposite, passCompositeMsaa, strengthValue, blurStep]()
        {
            passH->getFragmentProgramParameters()->setNamedConstant("blurStep", blurStep);
            passV->getFragmentProgramParameters()->setNamedConstant("blurStep", blurStep);
            passComposite->getFragmentProgramParameters()->setNamedConstant("strength", strengthValue);
            passCompositeMsaa->getFragmentProgramParameters()->setNamedConstant("strength", strengthValue);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "BackgroundBlurComponent::pushParameters");
    }

    void BackgroundBlurComponent::setStrength(Ogre::Real strength)
    {
        this->strength->setValue(Ogre::Math::Clamp(strength, 0.0f, 1.0f));
        this->pushParameters();
    }

    Ogre::Real BackgroundBlurComponent::getStrength(void) const
    {
        return this->strength->getReal();
    }

    void BackgroundBlurComponent::setBlurRadius(Ogre::Real blurRadius)
    {
        this->blurRadius->setValue(Ogre::Math::Clamp(blurRadius, 0.0f, 0.02f));
        this->pushParameters();
    }

    Ogre::Real BackgroundBlurComponent::getBlurRadius(void) const
    {
        return this->blurRadius->getReal();
    }

    // Lua registration part

    BackgroundBlurComponent* getBackgroundBlurComponent(GameObject* gameObject)
    {
        return makeStrongPtr<BackgroundBlurComponent>(gameObject->getComponent<BackgroundBlurComponent>()).get();
    }

    BackgroundBlurComponent* getBackgroundBlurComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<BackgroundBlurComponent>(gameObject->getComponentFromName<BackgroundBlurComponent>(name)).get();
    }

    void BackgroundBlurComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<BackgroundBlurComponent, GameObjectComponent>("BackgroundBlurComponent")
                .def("setActivated", &BackgroundBlurComponent::setActivated)
                .def("isActivated", &BackgroundBlurComponent::isActivated)
                .def("setStrength", &BackgroundBlurComponent::setStrength)
                .def("getStrength", &BackgroundBlurComponent::getStrength)
                .def("setBlurRadius", &BackgroundBlurComponent::setBlurRadius)
                .def("getBlurRadius", &BackgroundBlurComponent::getBlurRadius)];

        LuaScriptApi::getInstance()->addClassToCollection("BackgroundBlurComponent", "class inherits GameObjectComponent", BackgroundBlurComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("BackgroundBlurComponent", "void setActivated(bool activated)", "Switches the background blur on or off.");
        LuaScriptApi::getInstance()->addClassToCollection("BackgroundBlurComponent", "bool isActivated()", "Gets whether the background blur is on.");
        LuaScriptApi::getInstance()->addClassToCollection("BackgroundBlurComponent", "void setStrength(float strength)", "Sets how strong the background is blurred (0 = sharp, 1 = fully blurred). Can be faded every frame.");
        LuaScriptApi::getInstance()->addClassToCollection("BackgroundBlurComponent", "float getStrength()", "Gets the blur strength.");
        LuaScriptApi::getInstance()->addClassToCollection("BackgroundBlurComponent", "void setBlurRadius(float blurRadius)", "Sets the distance between two blur taps in screen height units (0 - 0.02, default 0.004).");
        LuaScriptApi::getInstance()->addClassToCollection("BackgroundBlurComponent", "float getBlurRadius()", "Gets the blur radius.");

        gameObjectClass.def("getBackgroundBlurComponent", (BackgroundBlurComponent * (*)(GameObject*)) & getBackgroundBlurComponent);
        gameObjectClass.def("getBackgroundBlurComponentFromName", &getBackgroundBlurComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "BackgroundBlurComponent getBackgroundBlurComponent()", "Gets the BackgroundBlurComponent.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "BackgroundBlurComponent getBackgroundBlurComponentFromName(String name)", "Gets the BackgroundBlurComponent by its component name.");

        gameObjectControllerClass.def("castBackgroundBlurComponent", &GameObjectController::cast<BackgroundBlurComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "BackgroundBlurComponent castBackgroundBlurComponent(BackgroundBlurComponent other)", "Casts an incoming type from a function for Lua auto completion.");
    }

}; // namespace end
