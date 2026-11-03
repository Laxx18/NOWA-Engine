#include "NOWAPrecompiled.h"
#include "SpeechDecisionComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/MyGUIPadFocusComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/InputDeviceCore.h"
#include "modules/InputDeviceModule.h"
#include "modules/LuaScriptApi.h"
#include "modules/TranslationModule.h"
#include "utilities/MyGUIUtilities.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    SpeechDecisionComponent::SpeechDecisionComponent() :
        GameObjectComponent(),
        name("SpeechDecisionComponent"),
        isSimulating(false),
        widgetsCreated(false),
        window(nullptr),
        cursorIndex(0),
        navigationTimer(0.0f),
        confirmWasDown(false),
        cancelWasDown(false),
        returnWasDown(false),
        activated(new Variant(SpeechDecisionComponent::AttrActivated(), false, this->attributes)),
        optionsVariant(new Variant(SpeechDecisionComponent::AttrOptions(), Ogre::String("Yes;No"), this->attributes)),
        defaultOption(new Variant(SpeechDecisionComponent::AttrDefaultOption(), static_cast<unsigned int>(0), this->attributes)),
        cancelOption(new Variant(SpeechDecisionComponent::AttrCancelOption(), static_cast<int>(-1), this->attributes)),
        relativePosition(new Variant(SpeechDecisionComponent::AttrRelativePosition(), Ogre::Vector2(0.15f, 0.88f), this->attributes)),
        relativeSize(new Variant(SpeechDecisionComponent::AttrRelativeSize(), Ogre::Vector2(0.7f, 0.05f), this->attributes)),
        windowSkin(new Variant(SpeechDecisionComponent::AttrWindowSkin(), Ogre::String("WoodWindow"), this->attributes)),
        optionSkin(new Variant(SpeechDecisionComponent::AttrOptionSkin(), Ogre::String("TextBox"), this->attributes)),
        textColour(new Variant(SpeechDecisionComponent::AttrTextColour(), Ogre::Vector3(0.82f, 0.8f, 0.75f), this->attributes)),
        selectedColour(new Variant(SpeechDecisionComponent::AttrSelectedColour(), Ogre::Vector3(1.0f, 0.78f, 0.25f), this->attributes)),
        fontHeight(new Variant(SpeechDecisionComponent::AttrFontHeight(), static_cast<unsigned int>(0), this->attributes)),
        navigationDelay(new Variant(SpeechDecisionComponent::AttrNavigationDelay(), 0.2f, this->attributes)),
        suspendPadFocusVariant(new Variant(SpeechDecisionComponent::AttrSuspendPadFocus(), true, this->attributes))
    {
        this->activated->setDescription("Shows the answers. It is a mode and therefore switched off by default. Open it from lua with open(), when the NPC has asked "
                                        "its question, and lock the player movement while it is open.");
        this->optionsVariant->setDescription("The answers, separated by ';', one line each, any count, e.g. 'Oh, cool!;No, thanks.'. English, they are shown in the language of the player.");
        this->defaultOption->setDescription("The index of the answer the cursor starts on (0 = the first one).");
        this->cancelOption->setDescription("The index of the answer the cancel button (gamepad B) picks, e.g. the polite 'no'. -1: the cancel button does nothing.");
        this->relativePosition->setDescription("x = left edge, y = BOTTOM edge of the list (0 = top/left, 1 = bottom/right). The list grows upwards with the count of answers. "
                                               "Default: centered just above the status bar.");
        this->relativeSize->setDescription("x = width of the list, y = height of ONE answer line, as fraction of the screen.");
        this->windowSkin->setDescription("The MyGUI skin of the background, e.g. WoodWindow like the status bar.");
        this->optionSkin->setDescription("The MyGUI skin of one answer line. TextBox: plain text like in Gothic.");
        this->textColour->setDescription("The colour of the answers which are not under the cursor.");
        this->textColour->addUserData(GameObject::AttrActionColorDialog());
        this->selectedColour->setDescription("The colour of the answer under the cursor.");
        this->selectedColour->addUserData(GameObject::AttrActionColorDialog());
        this->fontHeight->setDescription("The font height of the answers in pixels. 0: taken from the height of one answer line.");
        this->navigationDelay->setDescription("Seconds between two cursor steps while a direction is held down.");
        this->suspendPadFocusVariant->setDescription("Switches active MyGUIPadFocusComponents off while the answers are shown, because both would react on the same directions "
                                                     "and the same confirm button. They are switched on again when the answers are gone.");
    }

    SpeechDecisionComponent::~SpeechDecisionComponent()
    {
        if (nullptr != this->window)
        {
            MyGUI::Gui::getInstancePtr()->destroyWidget(this->window);
            this->window = nullptr;
            this->optionLines.clear();
        }
    }

    bool SpeechDecisionComponent::isLuaFunction(const luabind::object& closureFunction)
    {
        // Attention: A luabind::object which was never assigned has no interpreter (m_interpreter == nullptr). luabind::type() would push it onto a null lua state and crash.
        if (false == closureFunction.is_valid())
        {
            return false;
        }
        return LUA_TFUNCTION == luabind::type(closureFunction);
    }

    void SpeechDecisionComponent::initialise()
    {
    }

    const Ogre::String& SpeechDecisionComponent::getName() const
    {
        return this->name;
    }

    void SpeechDecisionComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<SpeechDecisionComponent>(SpeechDecisionComponent::getStaticClassId(), SpeechDecisionComponent::getStaticClassName());
    }

    void SpeechDecisionComponent::shutdown()
    {
    }

    void SpeechDecisionComponent::uninstall()
    {
    }

    void SpeechDecisionComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool SpeechDecisionComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Options")
        {
            this->optionsVariant->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DefaultOption")
        {
            this->defaultOption->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CancelOption")
        {
            this->cancelOption->setValue(XMLConverter::getAttribInt(propertyElement, "data", -1));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RelativePosition")
        {
            this->relativePosition->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RelativeSize")
        {
            this->relativeSize->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WindowSkin")
        {
            this->windowSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OptionSkin")
        {
            this->optionSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextColour")
        {
            this->textColour->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SelectedColour")
        {
            this->selectedColour->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FontHeight")
        {
            this->fontHeight->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "NavigationDelay")
        {
            this->navigationDelay->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SuspendPadFocus")
        {
            this->suspendPadFocusVariant->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr SpeechDecisionComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        SpeechDecisionComponentPtr clonedCompPtr(boost::make_shared<SpeechDecisionComponent>());

        clonedCompPtr->setOptions(this->optionsVariant->getString());
        clonedCompPtr->setDefaultOption(this->defaultOption->getUInt());
        clonedCompPtr->setCancelOption(this->cancelOption->getInt());
        clonedCompPtr->setRelativePosition(this->relativePosition->getVector2());
        clonedCompPtr->setRelativeSize(this->relativeSize->getVector2());
        clonedCompPtr->setWindowSkin(this->windowSkin->getString());
        clonedCompPtr->setOptionSkin(this->optionSkin->getString());
        clonedCompPtr->setTextColour(this->textColour->getVector3());
        clonedCompPtr->setSelectedColour(this->selectedColour->getVector3());
        clonedCompPtr->setFontHeight(this->fontHeight->getUInt());
        clonedCompPtr->setNavigationDelay(this->navigationDelay->getReal());
        clonedCompPtr->setSuspendPadFocus(this->suspendPadFocusVariant->getBool());
        // Never cloned as open: the answers are a mode, which a script switches on
        clonedCompPtr->activated->setValue(false);

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool SpeechDecisionComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[SpeechDecisionComponent] Init component for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    bool SpeechDecisionComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->isSimulating = true;

        if (true == this->activated->getBool())
        {
            this->open();
        }

        return true;
    }

    bool SpeechDecisionComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        // The value set in the editor must survive the simulation, closeDecision() resets it
        const bool wasActivated = this->activated->getBool();
        this->closeDecision(-1, false);
        this->activated->setValue(wasActivated);
        this->isSimulating = false;

        // The lua closure belongs to the lua state of this simulation run. Keeping it would leave a dangling reference, when the state is destroyed.
        this->decisionClosureFunction = luabind::object();

        return true;
    }

    bool SpeechDecisionComponent::onCloned(void)
    {
        return true;
    }

    void SpeechDecisionComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->closeDecision(-1, false);

        this->decisionClosureFunction = luabind::object();
    }

    Ogre::String SpeechDecisionComponent::getClassName(void) const
    {
        return "SpeechDecisionComponent";
    }

    Ogre::String SpeechDecisionComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void SpeechDecisionComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (SpeechDecisionComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (SpeechDecisionComponent::AttrOptions() == attribute->getName())
        {
            this->setOptions(attribute->getString());
        }
        else if (SpeechDecisionComponent::AttrDefaultOption() == attribute->getName())
        {
            this->setDefaultOption(attribute->getUInt());
        }
        else if (SpeechDecisionComponent::AttrCancelOption() == attribute->getName())
        {
            this->setCancelOption(attribute->getInt());
        }
        else if (SpeechDecisionComponent::AttrRelativePosition() == attribute->getName())
        {
            this->setRelativePosition(attribute->getVector2());
        }
        else if (SpeechDecisionComponent::AttrRelativeSize() == attribute->getName())
        {
            this->setRelativeSize(attribute->getVector2());
        }
        else if (SpeechDecisionComponent::AttrWindowSkin() == attribute->getName())
        {
            this->setWindowSkin(attribute->getString());
        }
        else if (SpeechDecisionComponent::AttrOptionSkin() == attribute->getName())
        {
            this->setOptionSkin(attribute->getString());
        }
        else if (SpeechDecisionComponent::AttrTextColour() == attribute->getName())
        {
            this->setTextColour(attribute->getVector3());
        }
        else if (SpeechDecisionComponent::AttrSelectedColour() == attribute->getName())
        {
            this->setSelectedColour(attribute->getVector3());
        }
        else if (SpeechDecisionComponent::AttrFontHeight() == attribute->getName())
        {
            this->setFontHeight(attribute->getUInt());
        }
        else if (SpeechDecisionComponent::AttrNavigationDelay() == attribute->getName())
        {
            this->setNavigationDelay(attribute->getReal());
        }
        else if (SpeechDecisionComponent::AttrSuspendPadFocus() == attribute->getName())
        {
            this->setSuspendPadFocus(attribute->getBool());
        }
    }

    void SpeechDecisionComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Options"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->optionsVariant->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DefaultOption"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->defaultOption->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CancelOption"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cancelOption->getInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RelativePosition"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->relativePosition->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RelativeSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->relativeSize->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WindowSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->windowSkin->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OptionSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->optionSkin->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextColour"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textColour->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SelectedColour"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->selectedColour->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FontHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fontHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "NavigationDelay"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->navigationDelay->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SuspendPadFocus"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->suspendPadFocusVariant->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    // =============================================================================
    // Open / close
    // =============================================================================

    void SpeechDecisionComponent::setActivated(bool activated)
    {
        if (true == activated)
        {
            this->open();
        }
        else
        {
            this->close();
        }
    }

    bool SpeechDecisionComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    std::vector<Ogre::String> SpeechDecisionComponent::splitOptions(void) const
    {
        std::vector<Ogre::String> result;
        const Ogre::StringVector parts = Ogre::StringUtil::split(this->optionsVariant->getString(), ";");
        for (size_t i = 0; i < parts.size(); i++)
        {
            Ogre::String option = parts[i];
            Ogre::StringUtil::trim(option);
            if (false == option.empty())
            {
                result.push_back(option);
            }
        }
        return result;
    }

    void SpeechDecisionComponent::open(void)
    {
        this->activated->setValue(true);

        // In the editor (not simulating) the value is only stored, connect() opens the answers when the simulation starts.
        if (false == this->isSimulating || true == this->widgetsCreated)
        {
            return;
        }

        this->options = this->splitOptions();
        if (true == this->options.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SpeechDecisionComponent] Can not open the answers of game object: '" + this->gameObjectPtr->getName() + "', because 'Options' is empty.");
            this->activated->setValue(false);
            return;
        }

        this->cursorIndex = static_cast<int>(this->defaultOption->getUInt());
        if (this->cursorIndex >= static_cast<int>(this->options.size()))
        {
            this->cursorIndex = 0;
        }

        // The answers are shown in the language of the player, the attribute and the lua callback stay English
        std::vector<Ogre::String> shownOptions;
        for (size_t i = 0; i < this->options.size(); i++)
        {
            shownOptions.push_back(TranslationModule::getInstance()->translate(this->options[i]));
        }

        const Ogre::Vector2 position = this->relativePosition->getVector2();
        const Ogre::Vector2 size = this->relativeSize->getVector2();
        const Ogre::String windowSkinName = this->windowSkin->getString();
        const Ogre::String optionSkinName = this->optionSkin->getString();
        const unsigned int fontHeightValue = this->fontHeight->getUInt();

        // Attention: This runs on the logic thread, so waiting for the render thread is fine. The MyGUI click callback (render thread) must never wait,
        // therefore it only enqueues a logic command, see notifyButtonClicked.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, position, size, shownOptions, windowSkinName, optionSkinName, fontHeightValue]()
        {
            this->createWidgets(position, size, shownOptions, windowSkinName, optionSkinName, fontHeightValue);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "SpeechDecisionComponent::open");

        this->widgetsCreated = true;

        // A button which is still held (e.g. the one that skipped the last caption) must not be taken as the answer
        this->confirmWasDown = this->isActionDownAnywhere(InputDeviceModule::JUMP);
        this->cancelWasDown = this->isActionDownAnywhere(InputDeviceModule::ACTION);
        this->returnWasDown = this->isReturnDown();
        this->navigationTimer = this->navigationDelay->getReal();

        if (true == this->suspendPadFocusVariant->getBool())
        {
            this->suspendPadFocus();
        }

        this->refreshVisuals();
    }

    void SpeechDecisionComponent::close(void)
    {
        this->closeDecision(-1, false);
    }

    void SpeechDecisionComponent::decide(int index)
    {
        if (false == this->widgetsCreated || 0 > index || index >= static_cast<int>(this->options.size()))
        {
            return;
        }

        this->closeDecision(index, true);
    }

    void SpeechDecisionComponent::closeDecision(int decidedIndex, bool notifyLua)
    {
        this->activated->setValue(false);

        if (false == this->widgetsCreated)
        {
            return;
        }

        Ogre::String decidedOption;
        if (decidedIndex >= 0 && decidedIndex < static_cast<int>(this->options.size()))
        {
            decidedOption = this->options[decidedIndex];
        }

        this->widgetsCreated = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->destroyWidgets();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "SpeechDecisionComponent::close");

        this->resumePadFocus();

        if (false == notifyLua || decidedIndex < 0 || false == SpeechDecisionComponent::isLuaFunction(this->decisionClosureFunction))
        {
            return;
        }

        try
        {
            luabind::call_function<void>(this->decisionClosureFunction, decidedIndex, decidedOption);
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[SpeechDecisionComponent] Caught error in 'reactOnDecision' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    // =============================================================================
    // Pad focus
    // =============================================================================

    void SpeechDecisionComponent::suspendPadFocus(void)
    {
        this->suspendedPadFocusGameObjectIds.clear();

        const std::vector<GameObjectPtr>& gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsList();

        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            GameObjectPtr gameObjectPtr = gameObjects[i];
            if (nullptr == gameObjectPtr)
            {
                continue;
            }

            MyGUIPadFocusComponent* padFocusComponent = makeStrongPtr<MyGUIPadFocusComponent>(gameObjectPtr->getComponent<MyGUIPadFocusComponent>()).get();
            if (nullptr != padFocusComponent && true == padFocusComponent->isActivated())
            {
                padFocusComponent->setActivated(false);
                this->suspendedPadFocusGameObjectIds.push_back(gameObjectPtr->getId());
            }
        }
    }

    void SpeechDecisionComponent::resumePadFocus(void)
    {
        if (true == this->suspendedPadFocusGameObjectIds.empty())
        {
            return;
        }

        const std::vector<GameObjectPtr>& gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsList();

        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            GameObjectPtr gameObjectPtr = gameObjects[i];
            if (nullptr == gameObjectPtr)
            {
                continue;
            }

            if (this->suspendedPadFocusGameObjectIds.end() == std::find(this->suspendedPadFocusGameObjectIds.begin(), this->suspendedPadFocusGameObjectIds.end(), gameObjectPtr->getId()))
            {
                continue;
            }

            MyGUIPadFocusComponent* padFocusComponent = makeStrongPtr<MyGUIPadFocusComponent>(gameObjectPtr->getComponent<MyGUIPadFocusComponent>()).get();
            if (nullptr != padFocusComponent)
            {
                padFocusComponent->setActivated(true);
            }
        }

        this->suspendedPadFocusGameObjectIds.clear();
    }

    // =============================================================================
    // Render thread: widgets
    // =============================================================================

    void SpeechDecisionComponent::createWidgets(const Ogre::Vector2& position, const Ogre::Vector2& size, const std::vector<Ogre::String>& shownOptions, const Ogre::String& windowSkinName, const Ogre::String& optionSkinName,
        unsigned int fontHeightValue)
    {
        const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();

        const int windowLeft = static_cast<int>(position.x * static_cast<Ogre::Real>(viewSize.width));
        const int windowBottom = static_cast<int>(position.y * static_cast<Ogre::Real>(viewSize.height));
        const int windowWidth = (std::max)(1, static_cast<int>(size.x * static_cast<Ogre::Real>(viewSize.width)));
        const int lineHeight = (std::max)(1, static_cast<int>(size.y * static_cast<Ogre::Real>(viewSize.height)));

        // A plain widget with the skin of the status bar. In the 'Popup' layer, so it is above the status bar and the game.
        // First created big enough, so that the border of the skin can be read from the client area, then sized to the answers.
        const int probeHeight = (std::max)(lineHeight * 4, viewSize.height / 2);
        this->window = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::Widget>(windowSkinName, MyGUI::IntCoord(windowLeft, windowBottom - probeHeight, windowWidth, probeHeight), MyGUI::Align::Default, "Popup");

        // Attention: pixel coordinates from the real client size, see VirtualNumpadComponent::createWidgets.
        const MyGUI::IntCoord probeClient = this->window->getClientCoord();
        const int borderHeight = (std::max)(0, probeHeight - probeClient.height);

        // One line below the other, with some air above, below and to the left like the dialogue choice in Gothic
        const int padding = (std::max)(2, static_cast<int>(static_cast<Ogre::Real>(lineHeight) * 0.35f));
        const int contentHeight = static_cast<int>(shownOptions.size()) * lineHeight + 2 * padding;
        const int windowHeight = contentHeight + borderHeight;

        // Grows upwards: the bottom edge stays at the configured position, above the status bar
        this->window->setCoord(MyGUI::IntCoord(windowLeft, windowBottom - windowHeight, windowWidth, windowHeight));

        const MyGUI::IntCoord clientCoord = this->window->getClientCoord();
        const int lineWidth = (std::max)(1, clientCoord.width - 2 * padding);

        // Attention: setFontHeight on a font of another size scales its glyph texture, that was the jagged text of the answers (Level4).
        // A NOWA font of exactly the wanted pixel height is chosen instead ("NOWA_<n>_Font", even sizes 10 to 60), like the MyGUI components do.
        // Font Height 0: from the height of one answer line, already in real pixels. Otherwise the designer size, scaled to the screen by setFontSize.
        Ogre::String lineFontName;
        if (0 == fontHeightValue)
        {
            int pixelFontHeight = (std::max)(14, static_cast<int>(static_cast<Ogre::Real>(lineHeight) * 0.62f));
            if (0 != pixelFontHeight % 2)
            {
                pixelFontHeight += 1;
            }
            pixelFontHeight = (std::min)(60, (std::max)(10, pixelFontHeight));
            lineFontName = "NOWA_" + Ogre::StringConverter::toString(pixelFontHeight) + "_Font";
        }

        this->optionLines.clear();

        for (size_t i = 0; i < shownOptions.size(); i++)
        {
            const int top = padding + static_cast<int>(i) * lineHeight;

            MyGUI::TextBox* optionLine = this->window->createWidget<MyGUI::TextBox>(optionSkinName, MyGUI::IntCoord(padding, top, lineWidth, lineHeight), MyGUI::Align::Default);
            optionLine->setCaption(shownOptions[i]);
            if (false == lineFontName.empty())
            {
                optionLine->setFontName(lineFontName);
            }
            else
            {
                MyGUIUtilities::getInstance()->setFontSize(optionLine, fontHeightValue);
            }
            optionLine->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
            optionLine->setTextShadow(true);
            optionLine->setTextShadowColour(MyGUI::Colour(0.05f, 0.03f, 0.01f, 1.0f));
            // A TextBox gets no mouse focus by default, the answers are pointed at and clicked
            optionLine->setNeedMouseFocus(true);
            optionLine->setNeedKeyFocus(false);
            optionLine->eventMouseButtonClick += MyGUI::newDelegate(this, &SpeechDecisionComponent::notifyOptionClicked);
            optionLine->eventMouseSetFocus += MyGUI::newDelegate(this, &SpeechDecisionComponent::notifyOptionFocused);

            this->optionLines.push_back(optionLine);
        }
    }

    void SpeechDecisionComponent::destroyWidgets(void)
    {
        for (size_t i = 0; i < this->optionLines.size(); i++)
        {
            if (nullptr != this->optionLines[i])
            {
                this->optionLines[i]->eventMouseButtonClick -= MyGUI::newDelegate(this, &SpeechDecisionComponent::notifyOptionClicked);
                this->optionLines[i]->eventMouseSetFocus -= MyGUI::newDelegate(this, &SpeechDecisionComponent::notifyOptionFocused);
            }
        }
        this->optionLines.clear();

        // The lines are destroyed together with the window
        if (nullptr != this->window)
        {
            MyGUI::Gui::getInstancePtr()->destroyWidget(this->window);
            this->window = nullptr;
        }
    }

    void SpeechDecisionComponent::applyVisuals(int cursor, const Ogre::Vector3& normalColour, const Ogre::Vector3& cursorColour)
    {
        for (size_t i = 0; i < this->optionLines.size(); i++)
        {
            if (nullptr != this->optionLines[i])
            {
                // The answer under the cursor is highlighted, the others are dimmed, like in Gothic
                const Ogre::Vector3& colour = static_cast<int>(i) == cursor ? cursorColour : normalColour;
                this->optionLines[i]->setTextColour(MyGUI::Colour(colour.x, colour.y, colour.z, 1.0f));
            }
        }
    }

    void SpeechDecisionComponent::refreshVisuals(void)
    {
        if (false == this->widgetsCreated)
        {
            return;
        }

        const int cursor = this->cursorIndex;
        const Ogre::Vector3 normalColour = this->textColour->getVector3();
        const Ogre::Vector3 cursorColour = this->selectedColour->getVector3();

        // Fire and forget, only copies are captured. The weak pointer protects against a component which is destroyed before the command runs.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, weakThis, cursor, normalColour, cursorColour]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            this->applyVisuals(cursor, normalColour, cursorColour);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "SpeechDecisionComponent::refreshVisuals");
    }

    int SpeechDecisionComponent::findOptionIndex(MyGUI::Widget* widget) const
    {
        for (size_t i = 0; i < this->optionLines.size(); i++)
        {
            if (this->optionLines[i] == widget)
            {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void SpeechDecisionComponent::notifyOptionClicked(MyGUI::Widget* sender)
    {
        const int index = this->findOptionIndex(sender);
        if (-1 == index)
        {
            return;
        }

        // This callback comes from MyGUI on the render thread. The decision and the lua call belong to the logic thread, so the click is handed over.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, index]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            this->decide(index);
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void SpeechDecisionComponent::notifyOptionFocused(MyGUI::Widget* sender, MyGUI::Widget* oldWidget)
    {
        const int index = this->findOptionIndex(sender);
        if (-1 == index)
        {
            return;
        }

        // The mouse points at an answer: the cursor follows it, so that the highlight is where the mouse is. Render thread -> logic thread.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, index]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis || false == this->widgetsCreated || index >= static_cast<int>(this->options.size()))
            {
                return;
            }

            if (this->cursorIndex != index)
            {
                this->cursorIndex = index;
                this->refreshVisuals();
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    // =============================================================================
    // Logic thread: input
    // =============================================================================

    void SpeechDecisionComponent::moveCursor(int direction)
    {
        const int count = static_cast<int>(this->options.size());
        if (0 == count)
        {
            return;
        }

        // Down the list, wrapping around at the ends
        this->cursorIndex = (this->cursorIndex + direction + count) % count;
        this->refreshVisuals();
    }

    int SpeechDecisionComponent::readDirection(void) const
    {
        // Attention: Only the state getters are used, never isActionPressed(), see VirtualNumpadComponent::readDirection. The repeat rate is handled here.
        // The answers are one below the other: up and down move the cursor.
        if (true == this->isActionDownAnywhere(InputDeviceModule::UP))
        {
            return -1;
        }
        if (true == this->isActionDownAnywhere(InputDeviceModule::DOWN))
        {
            return 1;
        }
        return 0;
    }

    bool SpeechDecisionComponent::isActionDownAnywhere(InputDeviceModule::Action action) const
    {
        InputDeviceModule* keyboardModule = InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule();
        if (nullptr != keyboardModule && true == keyboardModule->isActionDown(action))
        {
            return true;
        }

        std::vector<InputDeviceModule*> joystickModules = InputDeviceCore::getSingletonPtr()->getJoystickInputDeviceModules();

        for (size_t i = 0; i < joystickModules.size(); i++)
        {
            if (nullptr == joystickModules[i])
            {
                continue;
            }

            if (true == joystickModules[i]->isActionDown(action))
            {
                return true;
            }
        }

        return false;
    }

    bool SpeechDecisionComponent::isReturnDown(void) const
    {
        OIS::Keyboard* keyboard = InputDeviceCore::getSingletonPtr()->getKeyboard();
        if (nullptr == keyboard)
        {
            return false;
        }
        return true == keyboard->isKeyDown(OIS::KC_RETURN) || true == keyboard->isKeyDown(OIS::KC_NUMPADENTER);
    }

    void SpeechDecisionComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->isSimulating || false == this->activated->getBool() || false == this->widgetsCreated)
        {
            return;
        }

        const int direction = this->readDirection();
        if (0 != direction)
        {
            this->navigationTimer -= dt;

            if (this->navigationTimer <= 0.0f)
            {
                this->moveCursor(direction);
                this->navigationTimer = this->navigationDelay->getReal();
            }
        }
        else
        {
            // Released: the next press steps immediately instead of waiting for the delay
            this->navigationTimer = 0.0f;
        }

        // Only the flank counts, otherwise a held button would answer at once.
        // All states are read first, so that none of them is stuck, if an earlier one closes the answers.
        const bool confirmIsDown = this->isActionDownAnywhere(InputDeviceModule::JUMP);
        const bool cancelIsDown = this->isActionDownAnywhere(InputDeviceModule::ACTION);
        const bool returnIsDown = this->isReturnDown();

        const bool confirmPressed = (true == confirmIsDown && false == this->confirmWasDown);
        const bool cancelPressed = (true == cancelIsDown && false == this->cancelWasDown);
        const bool returnPressed = (true == returnIsDown && false == this->returnWasDown);

        this->confirmWasDown = confirmIsDown;
        this->cancelWasDown = cancelIsDown;
        this->returnWasDown = returnIsDown;

        if (true == confirmPressed || true == returnPressed)
        {
            this->decide(this->cursorIndex);
            return;
        }

        const int cancelIndex = this->cancelOption->getInt();
        if (true == cancelPressed && cancelIndex >= 0 && cancelIndex < static_cast<int>(this->options.size()))
        {
            this->decide(cancelIndex);
        }
    }

    // =============================================================================
    // Properties
    // =============================================================================

    void SpeechDecisionComponent::setOptions(const Ogre::String& options)
    {
        // Applied at the next open()
        this->optionsVariant->setValue(options);
    }

    Ogre::String SpeechDecisionComponent::getOptions(void) const
    {
        return this->optionsVariant->getString();
    }

    unsigned int SpeechDecisionComponent::getOptionCount(void) const
    {
        return static_cast<unsigned int>(this->splitOptions().size());
    }

    Ogre::String SpeechDecisionComponent::getOptionAt(unsigned int index) const
    {
        const std::vector<Ogre::String> optionList = this->splitOptions();
        if (index < optionList.size())
        {
            return optionList[index];
        }
        return Ogre::String();
    }

    void SpeechDecisionComponent::setDefaultOption(unsigned int defaultOption)
    {
        this->defaultOption->setValue(defaultOption);
    }

    unsigned int SpeechDecisionComponent::getDefaultOption(void) const
    {
        return this->defaultOption->getUInt();
    }

    void SpeechDecisionComponent::setCancelOption(int cancelOption)
    {
        if (cancelOption < -1)
        {
            cancelOption = -1;
        }
        this->cancelOption->setValue(cancelOption);
    }

    int SpeechDecisionComponent::getCancelOption(void) const
    {
        return this->cancelOption->getInt();
    }

    int SpeechDecisionComponent::getSelectedIndex(void) const
    {
        return this->cursorIndex;
    }

    void SpeechDecisionComponent::setRelativePosition(const Ogre::Vector2& relativePosition)
    {
        // Applied at the next open()
        this->relativePosition->setValue(relativePosition);
    }

    Ogre::Vector2 SpeechDecisionComponent::getRelativePosition(void) const
    {
        return this->relativePosition->getVector2();
    }

    void SpeechDecisionComponent::setRelativeSize(const Ogre::Vector2& relativeSize)
    {
        // Applied at the next open()
        this->relativeSize->setValue(relativeSize);
    }

    Ogre::Vector2 SpeechDecisionComponent::getRelativeSize(void) const
    {
        return this->relativeSize->getVector2();
    }

    void SpeechDecisionComponent::setWindowSkin(const Ogre::String& windowSkin)
    {
        this->windowSkin->setValue(windowSkin);
    }

    Ogre::String SpeechDecisionComponent::getWindowSkin(void) const
    {
        return this->windowSkin->getString();
    }

    void SpeechDecisionComponent::setOptionSkin(const Ogre::String& optionSkin)
    {
        // Applied at the next open()
        this->optionSkin->setValue(optionSkin);
    }

    Ogre::String SpeechDecisionComponent::getOptionSkin(void) const
    {
        return this->optionSkin->getString();
    }

    void SpeechDecisionComponent::setTextColour(const Ogre::Vector3& textColour)
    {
        this->textColour->setValue(textColour);
        this->refreshVisuals();
    }

    Ogre::Vector3 SpeechDecisionComponent::getTextColour(void) const
    {
        return this->textColour->getVector3();
    }

    void SpeechDecisionComponent::setSelectedColour(const Ogre::Vector3& selectedColour)
    {
        this->selectedColour->setValue(selectedColour);
        this->refreshVisuals();
    }

    Ogre::Vector3 SpeechDecisionComponent::getSelectedColour(void) const
    {
        return this->selectedColour->getVector3();
    }

    void SpeechDecisionComponent::setFontHeight(unsigned int fontHeight)
    {
        this->fontHeight->setValue(fontHeight);
    }

    unsigned int SpeechDecisionComponent::getFontHeight(void) const
    {
        return this->fontHeight->getUInt();
    }

    void SpeechDecisionComponent::setNavigationDelay(Ogre::Real navigationDelay)
    {
        this->navigationDelay->setValue(navigationDelay);
    }

    Ogre::Real SpeechDecisionComponent::getNavigationDelay(void) const
    {
        return this->navigationDelay->getReal();
    }

    void SpeechDecisionComponent::setSuspendPadFocus(bool suspendPadFocus)
    {
        this->suspendPadFocusVariant->setValue(suspendPadFocus);
    }

    bool SpeechDecisionComponent::getSuspendPadFocus(void) const
    {
        return this->suspendPadFocusVariant->getBool();
    }

    void SpeechDecisionComponent::reactOnDecision(luabind::object closureFunction)
    {
        if (false == SpeechDecisionComponent::isLuaFunction(closureFunction))
        {
            return;
        }

        this->decisionClosureFunction = closureFunction;
    }

    bool SpeechDecisionComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // One dialogue choice per game object is enough
        return 0 == gameObject->getComponentCount<SpeechDecisionComponent>();
    }

    // =============================================================================
    // Lua registration part
    // =============================================================================

    SpeechDecisionComponent* getSpeechDecisionComponent(GameObject* gameObject)
    {
        return makeStrongPtr<SpeechDecisionComponent>(gameObject->getComponent<SpeechDecisionComponent>()).get();
    }

    SpeechDecisionComponent* getSpeechDecisionComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<SpeechDecisionComponent>(gameObject->getComponentFromName<SpeechDecisionComponent>(name)).get();
    }

    void SpeechDecisionComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<SpeechDecisionComponent, GameObjectComponent>("SpeechDecisionComponent")
                .def("setActivated", &SpeechDecisionComponent::setActivated)
                .def("isActivated", &SpeechDecisionComponent::isActivated)
                .def("open", &SpeechDecisionComponent::open)
                .def("close", &SpeechDecisionComponent::close)
                .def("decide", &SpeechDecisionComponent::decide)
                .def("setOptions", &SpeechDecisionComponent::setOptions)
                .def("getOptions", &SpeechDecisionComponent::getOptions)
                .def("getOptionCount", &SpeechDecisionComponent::getOptionCount)
                .def("getOptionAt", &SpeechDecisionComponent::getOptionAt)
                .def("setDefaultOption", &SpeechDecisionComponent::setDefaultOption)
                .def("getDefaultOption", &SpeechDecisionComponent::getDefaultOption)
                .def("setCancelOption", &SpeechDecisionComponent::setCancelOption)
                .def("getCancelOption", &SpeechDecisionComponent::getCancelOption)
                .def("getSelectedIndex", &SpeechDecisionComponent::getSelectedIndex)
                .def("reactOnDecision", &SpeechDecisionComponent::reactOnDecision)];

        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "class inherits GameObjectComponent", SpeechDecisionComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void setActivated(bool activated)",
            "Shows (true) or hides (false, like close) the answers. Lock the player movement while they are shown, because they use the same actions.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "bool isActivated()", "Gets whether the answers are shown.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void open()", "Shows the answers, the cursor starts on the 'Default Option'.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void close()", "Hides the answers without a decision, reactOnDecision is not called.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void decide(int index)", "Picks the answer with the given index (0 = the first one) as if the player had chosen it.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void setOptions(string options)", "Sets the answers, separated by ';', one line each, any count. English, they are shown translated. Applied at the next open().");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "string getOptions()", "Gets the answers, separated by ';'.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "unsigned int getOptionCount()", "Gets the count of answers.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "string getOptionAt(unsigned int index)", "Gets the answer with the given index (English).");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void setDefaultOption(unsigned int index)", "Sets the index of the answer the cursor starts on.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "unsigned int getDefaultOption()", "Gets the index of the answer the cursor starts on.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void setCancelOption(int index)", "Sets the index of the answer the cancel button (gamepad B) picks. -1: the cancel button does nothing.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "int getCancelOption()", "Gets the index of the answer the cancel button picks.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "int getSelectedIndex()", "Gets the index of the answer under the cursor.");
        LuaScriptApi::getInstance()->addClassToCollection("SpeechDecisionComponent", "void reactOnDecision(func closureFunction, int index, string option)",
            "Sets whether to react if the player has picked an answer. index starts at 0, option is the English text. E.g. getSpeechDecisionComponent():reactOnDecision(function(index, option) ... end)");

        gameObjectClass.def("getSpeechDecisionComponentFromName", &getSpeechDecisionComponentFromName);
        gameObjectClass.def("getSpeechDecisionComponent", (SpeechDecisionComponent * (*)(GameObject*)) & getSpeechDecisionComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SpeechDecisionComponent getSpeechDecisionComponent()", "Gets the speech decision component.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SpeechDecisionComponent getSpeechDecisionComponentFromName(string name)", "Gets the speech decision component by name.");

        gameObjectControllerClass.def("castSpeechDecisionComponent", &GameObjectController::cast<SpeechDecisionComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "SpeechDecisionComponent castSpeechDecisionComponent(SpeechDecisionComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end
