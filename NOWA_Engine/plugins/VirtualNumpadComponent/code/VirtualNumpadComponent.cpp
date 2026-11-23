#include "NOWAPrecompiled.h"
#include "VirtualNumpadComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/MyGUIPadFocusComponent.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/InputDeviceCore.h"
#include "modules/InputDeviceModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

namespace
{
    // Only the digits of the given text
    Ogre::String filterDigits(const Ogre::String& text)
    {
        Ogre::String digits;
        for (size_t i = 0; i < text.size(); i++)
        {
            if (text[i] >= '0' && text[i] <= '9')
            {
                digits += text[i];
            }
        }
        return digits;
    }

    NOWA::VirtualNumpadComponent::KeyEntry makeKey(NOWA::VirtualNumpadComponent::KeyType type, const Ogre::String& caption)
    {
        NOWA::VirtualNumpadComponent::KeyEntry keyEntry;
        keyEntry.type = type;
        keyEntry.caption = caption;
        keyEntry.row = 0;
        keyEntry.left = 0.0f;
        keyEntry.top = 0.0f;
        keyEntry.width = 0.0f;
        keyEntry.height = 0.0f;
        keyEntry.centerX = 0.0f;
        keyEntry.button = nullptr;
        return keyEntry;
    }
} // namespace

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    VirtualNumpadComponent::VirtualNumpadComponent() :
        GameObjectComponent(),
        name("VirtualNumpadComponent"),
        isSimulating(false),
        widgetsCreated(false),
        window(nullptr),
        display(nullptr),
        displayTop(0.0f),
        displayHeight(0.0f),
        cursorIndex(0),
        navigationTimer(0.0f),
        wrongCodeTimer(0.0f),
        confirmWasDown(false),
        backspaceWasDown(false),
        acceptWasDown(false),
        cancelWasDown(false),
        lastKeyboardKey(-1),
        activated(new Variant(VirtualNumpadComponent::AttrActivated(), false, this->attributes)),
        code(new Variant(VirtualNumpadComponent::AttrCode(), Ogre::String(""), this->attributes)),
        codeLength(new Variant(VirtualNumpadComponent::AttrCodeLength(), static_cast<unsigned long>(3), this->attributes)),
        caption(new Variant(VirtualNumpadComponent::AttrCaption(), Ogre::String("Code"), this->attributes)),
        relativePosition(new Variant(VirtualNumpadComponent::AttrRelativePosition(), Ogre::Vector2(0.38f, 0.22f), this->attributes)),
        relativeSize(new Variant(VirtualNumpadComponent::AttrRelativeSize(), Ogre::Vector2(0.24f, 0.56f), this->attributes)),
        navigationDelay(new Variant(VirtualNumpadComponent::AttrNavigationDelay(), 0.2f, this->attributes)),
        wrongCodeTime(new Variant(VirtualNumpadComponent::AttrWrongCodeTime(), 0.8f, this->attributes)),
        windowSkin(new Variant(VirtualNumpadComponent::AttrWindowSkin(), Ogre::String("WoodWindow"), this->attributes)),
        buttonSkin(new Variant(VirtualNumpadComponent::AttrButtonSkin(), Ogre::String("WoodButton"), this->attributes)),
        editBoxSkin(new Variant(VirtualNumpadComponent::AttrEditBoxSkin(), Ogre::String("WoodEditBox"), this->attributes)),
        suspendPadFocusVariant(new Variant(VirtualNumpadComponent::AttrSuspendPadFocus(), true, this->attributes))
    {
        this->activated->setDescription("Opens the number pad. It is a mode and therefore switched off by default. Open it from lua, e.g. with setActivated(true), "
                                        "and lock the player movement while it is open.");
        this->code->setDescription("The code which must be entered (digits only), e.g. 921. If set, OK only closes the pad when the digits match, a wrong code flashes "
                                   "in the display and is cleared. Empty: every input is accepted and reported via lua (reactOnClosed).");
        this->codeLength->setDescription("The maximum count of digits. If a 'Code' is set, its length is used.");
        this->caption->setDescription("The caption of the number pad window.");
        this->relativePosition->setDescription("The position of the window (0 = top/left, 1 = bottom/right).");
        this->relativeSize->setDescription("The maximum size of the window as fraction of the screen. The pad fits into this box with a fixed key proportion, so it is never distorted.");
        this->navigationDelay->setDescription("Seconds between two cursor steps while a direction is held down.");
        this->wrongCodeTime->setDescription("Seconds a wrong code is shown in the display, before it is cleared.");
        this->windowSkin->setDescription("MyGUI skin of the window, e.g. WoodWindow like the other menus. 'Window' = MyGUI default.");
        this->buttonSkin->setDescription("MyGUI skin of the keys, e.g. WoodButton like the other menus. 'Button' = MyGUI default.");
        this->editBoxSkin->setDescription("MyGUI skin of the display, e.g. WoodEditBox. 'EditBox' = MyGUI default.");
        this->suspendPadFocusVariant->setDescription("Switches active MyGUIPadFocusComponents off while the pad is open, because both would react on the same directions "
                                                     "and the same confirm button. They are switched on again when the pad has been closed.");
    }

    VirtualNumpadComponent::~VirtualNumpadComponent()
    {
        if (nullptr != this->window)
        {
            MyGUI::Gui::getInstancePtr()->destroyWidget(this->window);
            this->window = nullptr;
            this->display = nullptr;
        }
    }

    bool VirtualNumpadComponent::isLuaFunction(const luabind::object& closureFunction)
    {
        // Attention: A luabind::object which was never assigned has no interpreter (m_interpreter == nullptr). luabind::type() would push it onto a null lua state and crash.
        if (false == closureFunction.is_valid())
        {
            return false;
        }
        return LUA_TFUNCTION == luabind::type(closureFunction);
    }

    void VirtualNumpadComponent::initialise()
    {
    }

    const Ogre::String& VirtualNumpadComponent::getName() const
    {
        return this->name;
    }

    void VirtualNumpadComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<VirtualNumpadComponent>(VirtualNumpadComponent::getStaticClassId(), VirtualNumpadComponent::getStaticClassName());
    }

    void VirtualNumpadComponent::shutdown()
    {
    }

    void VirtualNumpadComponent::uninstall()
    {
    }

    void VirtualNumpadComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool VirtualNumpadComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Code")
        {
            this->code->setValue(filterDigits(XMLConverter::getAttrib(propertyElement, "data")));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CodeLength")
        {
            this->codeLength->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Caption")
        {
            this->caption->setValue(XMLConverter::getAttrib(propertyElement, "data"));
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
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "NavigationDelay")
        {
            this->navigationDelay->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WrongCodeTime")
        {
            this->wrongCodeTime->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SuspendPadFocus")
        {
            this->suspendPadFocusVariant->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WindowSkin")
        {
            this->windowSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ButtonSkin")
        {
            this->buttonSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "EditBoxSkin")
        {
            this->editBoxSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr VirtualNumpadComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        VirtualNumpadComponentPtr clonedCompPtr(boost::make_shared<VirtualNumpadComponent>());

        clonedCompPtr->setCode(this->code->getString());
        clonedCompPtr->setCodeLength(this->codeLength->getULong());
        clonedCompPtr->setCaption(this->caption->getString());
        clonedCompPtr->setRelativePosition(this->relativePosition->getVector2());
        clonedCompPtr->setRelativeSize(this->relativeSize->getVector2());
        clonedCompPtr->setNavigationDelay(this->navigationDelay->getReal());
        clonedCompPtr->setWrongCodeTime(this->wrongCodeTime->getReal());
        clonedCompPtr->setSuspendPadFocus(this->suspendPadFocusVariant->getBool());
        clonedCompPtr->windowSkin->setValue(this->windowSkin->getString());
        clonedCompPtr->buttonSkin->setValue(this->buttonSkin->getString());
        clonedCompPtr->editBoxSkin->setValue(this->editBoxSkin->getString());
        // Never cloned as open: the pad is a mode, which a script switches on
        clonedCompPtr->activated->setValue(false);

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool VirtualNumpadComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[VirtualNumpadComponent] Init component for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    bool VirtualNumpadComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->isSimulating = true;

        if (true == this->activated->getBool())
        {
            this->open();
        }

        return true;
    }

    bool VirtualNumpadComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        // The value set in the editor must survive the simulation, closeNumpad() resets it
        const bool wasActivated = this->activated->getBool();
        this->closeNumpad(false, false);
        this->activated->setValue(wasActivated);
        this->isSimulating = false;

        // The lua closures belong to the lua state of this simulation run. Keeping them would leave dangling references, when the state is destroyed.
        this->textChangedClosureFunction = luabind::object();
        this->wrongCodeClosureFunction = luabind::object();
        this->closedClosureFunction = luabind::object();

        return true;
    }

    bool VirtualNumpadComponent::onCloned(void)
    {
        return true;
    }

    void VirtualNumpadComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        this->closeNumpad(false, false);

        this->textChangedClosureFunction = luabind::object();
        this->wrongCodeClosureFunction = luabind::object();
        this->closedClosureFunction = luabind::object();
    }

    Ogre::String VirtualNumpadComponent::getClassName(void) const
    {
        return "VirtualNumpadComponent";
    }

    Ogre::String VirtualNumpadComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void VirtualNumpadComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (VirtualNumpadComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (VirtualNumpadComponent::AttrCode() == attribute->getName())
        {
            this->setCode(attribute->getString());
        }
        else if (VirtualNumpadComponent::AttrCodeLength() == attribute->getName())
        {
            this->setCodeLength(attribute->getULong());
        }
        else if (VirtualNumpadComponent::AttrCaption() == attribute->getName())
        {
            this->setCaption(attribute->getString());
        }
        else if (VirtualNumpadComponent::AttrRelativePosition() == attribute->getName())
        {
            this->setRelativePosition(attribute->getVector2());
        }
        else if (VirtualNumpadComponent::AttrRelativeSize() == attribute->getName())
        {
            this->setRelativeSize(attribute->getVector2());
        }
        else if (VirtualNumpadComponent::AttrNavigationDelay() == attribute->getName())
        {
            this->setNavigationDelay(attribute->getReal());
        }
        else if (VirtualNumpadComponent::AttrWrongCodeTime() == attribute->getName())
        {
            this->setWrongCodeTime(attribute->getReal());
        }
        else if (VirtualNumpadComponent::AttrSuspendPadFocus() == attribute->getName())
        {
            this->setSuspendPadFocus(attribute->getBool());
        }
        else if (VirtualNumpadComponent::AttrWindowSkin() == attribute->getName())
        {
            this->windowSkin->setValue(attribute->getString());
        }
        else if (VirtualNumpadComponent::AttrButtonSkin() == attribute->getName())
        {
            this->buttonSkin->setValue(attribute->getString());
        }
        else if (VirtualNumpadComponent::AttrEditBoxSkin() == attribute->getName())
        {
            this->editBoxSkin->setValue(attribute->getString());
        }
    }

    void VirtualNumpadComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Code"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->code->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CodeLength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->codeLength->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Caption"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->caption->getString())));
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "NavigationDelay"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->navigationDelay->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WrongCodeTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wrongCodeTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SuspendPadFocus"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->suspendPadFocusVariant->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WindowSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->windowSkin->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ButtonSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->buttonSkin->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "EditBoxSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->editBoxSkin->getString())));
        propertiesXML->append_node(propertyXML);
    }

    // =============================================================================
    // Open / close
    // =============================================================================

    void VirtualNumpadComponent::setActivated(bool activated)
    {
        if (true == activated)
        {
            this->open();
        }
        else
        {
            this->cancel();
        }
    }

    bool VirtualNumpadComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void VirtualNumpadComponent::open(void)
    {
        this->activated->setValue(true);

        // In the editor (not simulating) the value is only stored, connect() opens the pad when the simulation starts.
        if (false == this->isSimulating || true == this->widgetsCreated)
        {
            return;
        }

        this->buildLayout();

        this->text.clear();
        this->wrongCodeTimer = 0.0f;
        // The cursor starts on the 5 in the middle
        this->cursorIndex = 4;

        const Ogre::Vector2 position = this->relativePosition->getVector2();
        const Ogre::Vector2 size = this->relativeSize->getVector2();
        const Ogre::String windowCaption = this->caption->getString();

        // Attention: This runs on the logic thread, so waiting for the render thread is fine. The MyGUI click callback (render thread) must never wait,
        // therefore it only enqueues a logic command, see notifyKeyClicked.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, position, size, windowCaption]()
        {
            this->createWidgets(position, size, windowCaption);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "VirtualNumpadComponent::open");

        this->widgetsCreated = true;

        // The press which opened the pad (e.g. the same button) must not be taken as the first key press
        this->confirmWasDown = this->isActionDownAnywhere(InputDeviceModule::JUMP);
        this->backspaceWasDown = this->isActionDownAnywhere(InputDeviceModule::ACTION);
        this->acceptWasDown = this->isActionDownAnywhere(InputDeviceModule::START);
        this->cancelWasDown = this->isActionDownAnywhere(InputDeviceModule::INVENTORY);
        this->lastKeyboardKey = this->readKeyboardKey();
        this->navigationTimer = this->navigationDelay->getReal();

        if (true == this->suspendPadFocusVariant->getBool())
        {
            this->suspendPadFocus();
        }

        this->refreshVisuals();
    }

    void VirtualNumpadComponent::accept(void)
    {
        if (false == this->widgetsCreated)
        {
            this->activated->setValue(false);
            return;
        }

        // A wrong code is still flashing: the next OK only counts after it
        if (this->wrongCodeTimer > 0.0f)
        {
            return;
        }

        const Ogre::String requiredCode = this->code->getString();
        if (false == requiredCode.empty() && this->text != requiredCode)
        {
            const Ogre::String wrongText = this->text;
            this->text.clear();
            this->wrongCodeTimer = this->wrongCodeTime->getReal();
            this->refreshVisuals();
            this->notifyWrongCode(wrongText);
            return;
        }

        this->closeNumpad(true, true);
    }

    void VirtualNumpadComponent::cancel(void)
    {
        this->closeNumpad(false, true);
    }

    void VirtualNumpadComponent::closeNumpad(bool accepted, bool notifyLua)
    {
        this->activated->setValue(false);

        if (false == this->widgetsCreated)
        {
            return;
        }

        const Ogre::String finalText = this->text;

        this->widgetsCreated = false;
        this->wrongCodeTimer = 0.0f;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->destroyWidgets();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "VirtualNumpadComponent::close");

        this->keyEntries.clear();
        this->keyRows.clear();

        this->resumePadFocus();

        if (false == notifyLua || false == VirtualNumpadComponent::isLuaFunction(this->closedClosureFunction))
        {
            return;
        }

        try
        {
            luabind::call_function<void>(this->closedClosureFunction, accepted, finalText);
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[VirtualNumpadComponent] Caught error in 'reactOnClosed' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    // =============================================================================
    // Pad focus
    // =============================================================================

    void VirtualNumpadComponent::suspendPadFocus(void)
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

    void VirtualNumpadComponent::resumePadFocus(void)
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
    // Layout
    // =============================================================================

    void VirtualNumpadComponent::buildLayout(void)
    {
        this->keyEntries.clear();
        this->keyRows.clear();

        // Like a phone: 7 8 9 on top. The last row has the delete key, the 0 and OK, Cancel gets a row of its own.
        std::vector<std::vector<KeyEntry>> rows;
        rows.push_back({makeKey(KEY_DIGIT, "7"), makeKey(KEY_DIGIT, "8"), makeKey(KEY_DIGIT, "9")});
        rows.push_back({makeKey(KEY_DIGIT, "4"), makeKey(KEY_DIGIT, "5"), makeKey(KEY_DIGIT, "6")});
        rows.push_back({makeKey(KEY_DIGIT, "1"), makeKey(KEY_DIGIT, "2"), makeKey(KEY_DIGIT, "3")});
        rows.push_back({makeKey(KEY_BACKSPACE, "<"), makeKey(KEY_DIGIT, "0"), makeKey(KEY_ACCEPT, "OK")});
        rows.push_back({makeKey(KEY_CANCEL, "Cancel")});

        // Geometry, relative to the client area of the window. The display sits on top and is as high as a key.
        const Ogre::Real areaLeft = 0.05f;
        const Ogre::Real areaWidth = 0.90f;
        const Ogre::Real areaTop = 0.04f;
        const Ogre::Real areaBottom = 0.96f;
        const Ogre::Real gapX = 0.04f;
        const Ogre::Real gapY = 0.025f;

        // Display plus the key rows
        const Ogre::Real slotCount = static_cast<Ogre::Real>(rows.size() + 1);
        const Ogre::Real keyHeight = ((areaBottom - areaTop) - gapY * (slotCount - 1.0f)) / slotCount;
        const Ogre::Real keyWidth = (areaWidth - gapX * 2.0f) / 3.0f;

        this->displayTop = areaTop;
        this->displayHeight = keyHeight;

        for (size_t rowIndex = 0; rowIndex < rows.size(); rowIndex++)
        {
            const std::vector<KeyEntry>& row = rows[rowIndex];
            const Ogre::Real top = areaTop + static_cast<Ogre::Real>(rowIndex + 1) * (keyHeight + gapY);

            // A row with a single key (Cancel) takes the whole width
            const Ogre::Real width = (1 == row.size()) ? areaWidth : keyWidth;
            Ogre::Real left = areaLeft;

            std::vector<int> rowIndices;

            for (size_t i = 0; i < row.size(); i++)
            {
                KeyEntry keyEntry = row[i];
                keyEntry.row = static_cast<int>(rowIndex);
                keyEntry.left = left;
                keyEntry.top = top;
                keyEntry.width = width;
                keyEntry.height = keyHeight;
                keyEntry.centerX = left + width * 0.5f;
                keyEntry.button = nullptr;

                rowIndices.push_back(static_cast<int>(this->keyEntries.size()));
                this->keyEntries.push_back(keyEntry);

                left += width + gapX;
            }

            this->keyRows.push_back(rowIndices);
        }
    }

    // =============================================================================
    // Render thread: widgets
    // =============================================================================

    void VirtualNumpadComponent::createWidgets(const Ogre::Vector2& position, const Ogre::Vector2& size, const Ogre::String& windowCaption)
    {
        const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();

        // 'position' and 'size' describe a box in screen fractions. The pad is NOT stretched to it (relative sizes distort on ultra wide screens),
        // the keys keep a fixed proportion and the window is fitted into the box, see VirtualKeyboardComponent.
        const int boxLeft = static_cast<int>(position.x * static_cast<Ogre::Real>(viewSize.width));
        const int boxTop = static_cast<int>(position.y * static_cast<Ogre::Real>(viewSize.height));
        const int boxWidth = static_cast<int>(size.x * static_cast<Ogre::Real>(viewSize.width));
        const int boxHeight = static_cast<int>(size.y * static_cast<Ogre::Real>(viewSize.height));

        // Provisional window, only to learn how much the caption and the border take away from the client area
        this->window = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::Window>((true == this->windowSkin->getString().empty() ? Ogre::String("Window") : this->windowSkin->getString()), MyGUI::IntCoord(boxLeft, boxTop, boxWidth, boxHeight),
            MyGUI::Align::Default, "Popup");
        this->window->setCaption(windowCaption);
        this->window->setMovable(false);

        const int overheadWidth = this->window->getWidth() - this->window->getClientCoord().width;
        const int overheadHeight = this->window->getHeight() - this->window->getClientCoord().height;

        // Client height per client width, so that a key is about 1.4 times as wide as high
        Ogre::Real heightPerWidth = 1.3f;
        if (false == this->keyEntries.empty() && this->keyEntries[0].height > 0.0f)
        {
            const Ogre::Real keyProportion = 1.4f;
            heightPerWidth = this->keyEntries[0].width / (keyProportion * this->keyEntries[0].height);
        }

        int clientWidth = boxWidth - overheadWidth;
        int clientHeight = static_cast<int>(static_cast<Ogre::Real>(clientWidth) * heightPerWidth);

        if (clientHeight > boxHeight - overheadHeight)
        {
            clientHeight = boxHeight - overheadHeight;
            clientWidth = static_cast<int>(static_cast<Ogre::Real>(clientHeight) / heightPerWidth);
        }

        const int windowWidth = clientWidth + overheadWidth;
        const int windowHeight = clientHeight + overheadHeight;

        // Centered in the box and never outside of the screen
        int windowLeft = boxLeft + (boxWidth - windowWidth) / 2;
        int windowTop = boxTop + (boxHeight - windowHeight) / 2;

        if (windowLeft + windowWidth > viewSize.width)
        {
            windowLeft = viewSize.width - windowWidth;
        }
        if (windowTop + windowHeight > viewSize.height)
        {
            windowTop = viewSize.height - windowHeight;
        }
        if (windowLeft < 0)
        {
            windowLeft = 0;
        }
        if (windowTop < 0)
        {
            windowTop = 0;
        }

        this->window->setCoord(windowLeft, windowTop, windowWidth, windowHeight);

        // Attention: pixel coordinates from the real client size, see VirtualKeyboardComponent::createWidgets (createWidgetReal scales with the whole window).
        const MyGUI::IntCoord clientCoord = this->window->getClientCoord();
        const Ogre::Real clientWidthReal = static_cast<Ogre::Real>(clientCoord.width);
        const Ogre::Real clientHeightReal = static_cast<Ogre::Real>(clientCoord.height);

        if (false == this->keyEntries.empty())
        {
            const KeyEntry& firstKey = this->keyEntries[0];
            const int displayLeft = static_cast<int>(firstKey.left * clientWidthReal + 0.5f);
            const int displayTopPixel = static_cast<int>(this->displayTop * clientHeightReal + 0.5f);
            const int displayRight = static_cast<int>((1.0f - firstKey.left) * clientWidthReal + 0.5f);
            const int displayBottom = static_cast<int>((this->displayTop + this->displayHeight) * clientHeightReal + 0.5f);

            this->display = this->window->createWidget<MyGUI::EditBox>((true == this->editBoxSkin->getString().empty() ? Ogre::String("EditBox") : this->editBoxSkin->getString()),
                MyGUI::IntCoord(displayLeft, displayTopPixel, displayRight - displayLeft, displayBottom - displayTopPixel), MyGUI::Align::Default);
            this->display->setEditReadOnly(true);
            this->display->setEditStatic(true);
            this->display->setNeedKeyFocus(false);
            this->display->setTextAlign(MyGUI::Align::Center);
            this->display->setFontHeight((std::max)(14, static_cast<int>(static_cast<Ogre::Real>(displayBottom - displayTopPixel) * 0.6f)));
            this->display->setTextColour(MyGUI::Colour(1.0f, 0.85f, 0.3f, 1.0f));
        }

        for (size_t i = 0; i < this->keyEntries.size(); i++)
        {
            KeyEntry& keyEntry = this->keyEntries[i];

            // Left and right (top and bottom) edge are rounded separately, so rounding errors do not add up from key to key
            const int keyLeft = static_cast<int>(keyEntry.left * clientWidthReal + 0.5f);
            const int keyTop = static_cast<int>(keyEntry.top * clientHeightReal + 0.5f);
            const int keyRight = static_cast<int>((keyEntry.left + keyEntry.width) * clientWidthReal + 0.5f);
            const int keyBottom = static_cast<int>((keyEntry.top + keyEntry.height) * clientHeightReal + 0.5f);

            keyEntry.button = this->window->createWidget<MyGUI::Button>((true == this->buttonSkin->getString().empty() ? Ogre::String("Button") : this->buttonSkin->getString()),
                MyGUI::IntCoord(keyLeft, keyTop, keyRight - keyLeft, keyBottom - keyTop), MyGUI::Align::Default);
            keyEntry.button->setCaption(keyEntry.caption);
            keyEntry.button->setTextColour(MyGUI::Colour(0.85f, 0.85f, 0.85f, 1.0f));
            keyEntry.button->eventMouseButtonClick += MyGUI::newDelegate(this, &VirtualNumpadComponent::notifyKeyClicked);
        }
    }

    void VirtualNumpadComponent::destroyWidgets(void)
    {
        for (size_t i = 0; i < this->keyEntries.size(); i++)
        {
            if (nullptr != this->keyEntries[i].button)
            {
                this->keyEntries[i].button->eventMouseButtonClick -= MyGUI::newDelegate(this, &VirtualNumpadComponent::notifyKeyClicked);
                this->keyEntries[i].button = nullptr;
            }
        }

        // The children (keys and display) are destroyed together with the window
        this->display = nullptr;
        if (nullptr != this->window)
        {
            MyGUI::Gui::getInstancePtr()->destroyWidget(this->window);
            this->window = nullptr;
        }
    }

    void VirtualNumpadComponent::applyVisuals(int cursor, const Ogre::String& displayText, bool wrong)
    {
        if (nullptr == this->window)
        {
            return;
        }

        for (size_t i = 0; i < this->keyEntries.size(); i++)
        {
            MyGUI::Button* button = this->keyEntries[i].button;
            if (nullptr != button)
            {
                // The key under the gamepad cursor shows the pressed look
                button->setStateSelected(static_cast<int>(i) == cursor);
            }
        }

        if (nullptr != this->display)
        {
            this->display->setTextColour(true == wrong ? MyGUI::Colour(1.0f, 0.25f, 0.2f, 1.0f) : MyGUI::Colour(1.0f, 0.85f, 0.3f, 1.0f));
            this->display->setCaption(displayText);
        }
    }

    Ogre::String VirtualNumpadComponent::buildDisplayText(void) const
    {
        if (this->wrongCodeTimer > 0.0f)
        {
            return "Wrong";
        }

        // "9 2 _": the entered digits and a placeholder for every missing one, with spaces, so the single digits are easy to read
        const size_t length = static_cast<size_t>(this->getCodeLength());
        Ogre::String displayText;
        for (size_t i = 0; i < length; i++)
        {
            if (i > 0)
            {
                displayText += " ";
            }
            displayText += (i < this->text.size()) ? Ogre::String(1, this->text[i]) : Ogre::String("_");
        }
        return displayText;
    }

    void VirtualNumpadComponent::refreshVisuals(void)
    {
        if (false == this->widgetsCreated)
        {
            return;
        }

        const int cursor = this->cursorIndex;
        const Ogre::String displayText = this->buildDisplayText();
        const bool wrong = this->wrongCodeTimer > 0.0f;

        // Fire and forget, only copies are captured. The weak pointer protects against a component which is destroyed before the command runs.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, weakThis, cursor, displayText, wrong]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            this->applyVisuals(cursor, displayText, wrong);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "VirtualNumpadComponent::refreshVisuals");
    }

    void VirtualNumpadComponent::notifyKeyClicked(MyGUI::Widget* sender)
    {
        int index = -1;
        for (size_t i = 0; i < this->keyEntries.size(); i++)
        {
            if (this->keyEntries[i].button == sender)
            {
                index = static_cast<int>(i);
                break;
            }
        }

        if (-1 == index)
        {
            return;
        }

        // This callback comes from MyGUI on the render thread. All pad state lives on the logic thread, so the press is handed over.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, index]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            this->pressKey(index);
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    // =============================================================================
    // Logic thread: typing
    // =============================================================================

    void VirtualNumpadComponent::appendDigit(const Ogre::String& digit)
    {
        if (this->text.size() >= static_cast<size_t>(this->getCodeLength()))
        {
            return;
        }

        this->text += digit;
    }

    void VirtualNumpadComponent::removeLastDigit(void)
    {
        if (false == this->text.empty())
        {
            this->text.erase(this->text.size() - 1);
        }
    }

    void VirtualNumpadComponent::notifyTextChanged(void)
    {
        if (false == VirtualNumpadComponent::isLuaFunction(this->textChangedClosureFunction))
        {
            return;
        }

        try
        {
            luabind::call_function<void>(this->textChangedClosureFunction, this->text);
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[VirtualNumpadComponent] Caught error in 'reactOnTextChanged' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    void VirtualNumpadComponent::notifyWrongCode(const Ogre::String& wrongText)
    {
        if (false == VirtualNumpadComponent::isLuaFunction(this->wrongCodeClosureFunction))
        {
            return;
        }

        try
        {
            luabind::call_function<void>(this->wrongCodeClosureFunction, wrongText);
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[VirtualNumpadComponent] Caught error in 'reactOnWrongCode' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    void VirtualNumpadComponent::pressKey(int index)
    {
        if (false == this->widgetsCreated || 0 > index || index >= static_cast<int>(this->keyEntries.size()))
        {
            return;
        }

        // A mouse click also moves the cursor, so that mouse and gamepad stay in sync
        this->cursorIndex = index;

        const KeyEntry keyEntry = this->keyEntries[index];

        // While a wrong code flashes, only the keys that close the pad work
        if (this->wrongCodeTimer > 0.0f && KEY_CANCEL != keyEntry.type)
        {
            this->refreshVisuals();
            return;
        }

        const Ogre::String oldText = this->text;

        switch (keyEntry.type)
        {
        case KEY_DIGIT:
        {
            this->appendDigit(keyEntry.caption);
            break;
        }
        case KEY_BACKSPACE:
        {
            this->removeLastDigit();
            break;
        }
        case KEY_CANCEL:
        {
            this->cancel();
            return;
        }
        case KEY_ACCEPT:
        {
            this->accept();
            return;
        }
        }

        this->refreshVisuals();

        if (oldText != this->text)
        {
            this->notifyTextChanged();
        }
    }

    void VirtualNumpadComponent::moveCursor(int directionX, int directionY)
    {
        if (true == this->keyEntries.empty() || 0 > this->cursorIndex || this->cursorIndex >= static_cast<int>(this->keyEntries.size()))
        {
            return;
        }

        const KeyEntry& currentEntry = this->keyEntries[this->cursorIndex];

        if (0 != directionX)
        {
            // Along the row, wrapping around at the ends
            const std::vector<int>& rowIndices = this->keyRows[currentEntry.row];

            int position = 0;
            for (size_t i = 0; i < rowIndices.size(); i++)
            {
                if (rowIndices[i] == this->cursorIndex)
                {
                    position = static_cast<int>(i);
                    break;
                }
            }

            const int count = static_cast<int>(rowIndices.size());
            position = (position + directionX + count) % count;
            this->cursorIndex = rowIndices[position];
        }
        else if (0 != directionY)
        {
            // To the neighbour row, wrapping around at the ends. The key whose center is nearest to the current one is taken (the Cancel row has one key only).
            const int rowCount = static_cast<int>(this->keyRows.size());
            const int newRow = (currentEntry.row + directionY + rowCount) % rowCount;

            const std::vector<int>& rowIndices = this->keyRows[newRow];

            int bestIndex = rowIndices[0];
            Ogre::Real bestDistance = std::numeric_limits<Ogre::Real>::max();

            for (size_t i = 0; i < rowIndices.size(); i++)
            {
                const Ogre::Real distance = std::abs(this->keyEntries[rowIndices[i]].centerX - currentEntry.centerX);
                if (distance < bestDistance)
                {
                    bestDistance = distance;
                    bestIndex = rowIndices[i];
                }
            }

            this->cursorIndex = bestIndex;
        }

        this->refreshVisuals();
    }

    // =============================================================================
    // Logic thread: input
    // =============================================================================

    bool VirtualNumpadComponent::readDirection(int& directionX, int& directionY) const
    {
        directionX = 0;
        directionY = 0;

        // Attention: Only the state getters are used, never isActionPressed(), see VirtualKeyboardComponent::readDirection. The repeat rate is handled here.
        InputDeviceModule* keyboardModule = InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule();
        if (nullptr != keyboardModule)
        {
            if (true == keyboardModule->isActionDown(InputDeviceModule::LEFT))
            {
                directionX = -1;
            }
            else if (true == keyboardModule->isActionDown(InputDeviceModule::RIGHT))
            {
                directionX = 1;
            }

            // Screen coordinates: up is the smaller y
            if (true == keyboardModule->isActionDown(InputDeviceModule::UP))
            {
                directionY = -1;
            }
            else if (true == keyboardModule->isActionDown(InputDeviceModule::DOWN))
            {
                directionY = 1;
            }
        }

        std::vector<InputDeviceModule*> joystickModules = InputDeviceCore::getSingletonPtr()->getJoystickInputDeviceModules();

        for (size_t i = 0; i < joystickModules.size(); i++)
        {
            InputDeviceModule* joystickModule = joystickModules[i];
            if (nullptr == joystickModule)
            {
                continue;
            }

            if (0 == directionX)
            {
                if (true == joystickModule->isActionDown(InputDeviceModule::LEFT))
                {
                    directionX = -1;
                }
                else if (true == joystickModule->isActionDown(InputDeviceModule::RIGHT))
                {
                    directionX = 1;
                }
            }

            if (0 == directionY)
            {
                if (true == joystickModule->isActionDown(InputDeviceModule::UP))
                {
                    directionY = -1;
                }
                else if (true == joystickModule->isActionDown(InputDeviceModule::DOWN))
                {
                    directionY = 1;
                }
            }
        }

        return (0 != directionX || 0 != directionY);
    }

    bool VirtualNumpadComponent::isActionDownAnywhere(InputDeviceModule::Action action) const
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

    int VirtualNumpadComponent::readKeyboardKey(void) const
    {
        OIS::Keyboard* keyboard = InputDeviceCore::getSingletonPtr()->getKeyboard();
        if (nullptr == keyboard)
        {
            return -1;
        }

        // Digit row and numeric block
        const OIS::KeyCode digitKeys[10] = {OIS::KC_0, OIS::KC_1, OIS::KC_2, OIS::KC_3, OIS::KC_4, OIS::KC_5, OIS::KC_6, OIS::KC_7, OIS::KC_8, OIS::KC_9};
        const OIS::KeyCode numpadKeys[10] = {OIS::KC_NUMPAD0, OIS::KC_NUMPAD1, OIS::KC_NUMPAD2, OIS::KC_NUMPAD3, OIS::KC_NUMPAD4, OIS::KC_NUMPAD5, OIS::KC_NUMPAD6, OIS::KC_NUMPAD7, OIS::KC_NUMPAD8, OIS::KC_NUMPAD9};

        for (int i = 0; i < 10; i++)
        {
            if (true == keyboard->isKeyDown(digitKeys[i]) || true == keyboard->isKeyDown(numpadKeys[i]))
            {
                return i;
            }
        }

        if (true == keyboard->isKeyDown(OIS::KC_BACK))
        {
            return 10;
        }
        if (true == keyboard->isKeyDown(OIS::KC_RETURN) || true == keyboard->isKeyDown(OIS::KC_NUMPADENTER))
        {
            return 11;
        }
        return -1;
    }

    void VirtualNumpadComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->isSimulating || false == this->activated->getBool() || false == this->widgetsCreated)
        {
            return;
        }

        // A wrong code flashes for a moment, then the display is empty again
        if (this->wrongCodeTimer > 0.0f)
        {
            this->wrongCodeTimer -= dt;
            if (this->wrongCodeTimer <= 0.0f)
            {
                this->wrongCodeTimer = 0.0f;
                this->refreshVisuals();
            }
        }

        int directionX = 0;
        int directionY = 0;

        if (true == this->readDirection(directionX, directionY))
        {
            this->navigationTimer -= dt;

            if (this->navigationTimer <= 0.0f)
            {
                this->moveCursor(directionX, directionY);
                this->navigationTimer = this->navigationDelay->getReal();
            }
        }
        else
        {
            // Released: the next press steps immediately instead of waiting for the delay
            this->navigationTimer = 0.0f;
        }

        // Only the flank counts, otherwise a held button would press a key every frame.
        // All states are read first, so that none of them is stuck, if an earlier one closes the pad.
        const bool confirmIsDown = this->isActionDownAnywhere(InputDeviceModule::JUMP);
        const bool backspaceIsDown = this->isActionDownAnywhere(InputDeviceModule::ACTION);
        const bool acceptIsDown = this->isActionDownAnywhere(InputDeviceModule::START);
        const bool cancelIsDown = this->isActionDownAnywhere(InputDeviceModule::INVENTORY);
        const int keyboardKey = this->readKeyboardKey();

        const bool confirmPressed = (true == confirmIsDown && false == this->confirmWasDown);
        const bool backspacePressed = (true == backspaceIsDown && false == this->backspaceWasDown);
        const bool acceptPressed = (true == acceptIsDown && false == this->acceptWasDown);
        const bool cancelPressed = (true == cancelIsDown && false == this->cancelWasDown);
        const int keyboardPressed = (keyboardKey != this->lastKeyboardKey) ? keyboardKey : -1;

        this->confirmWasDown = confirmIsDown;
        this->backspaceWasDown = backspaceIsDown;
        this->acceptWasDown = acceptIsDown;
        this->cancelWasDown = cancelIsDown;
        this->lastKeyboardKey = keyboardKey;

        // Closing first, so that a simultaneous press of a key does not change a text which is going away
        if (true == cancelPressed)
        {
            this->cancel();
            return;
        }
        if (true == acceptPressed || 11 == keyboardPressed)
        {
            this->accept();
            return;
        }

        if (true == confirmPressed)
        {
            this->pressKey(this->cursorIndex);
            // The key may have closed the pad (Cancel / OK)
            if (false == this->widgetsCreated)
            {
                return;
            }
        }

        if (true == backspacePressed || 10 == keyboardPressed)
        {
            // B on an empty display is the way back out, like in every menu
            if (true == this->text.empty() && 10 != keyboardPressed && this->wrongCodeTimer <= 0.0f)
            {
                this->cancel();
                return;
            }

            if (this->wrongCodeTimer <= 0.0f)
            {
                const Ogre::String oldText = this->text;
                this->removeLastDigit();
                this->refreshVisuals();
                if (oldText != this->text)
                {
                    this->notifyTextChanged();
                }
            }
        }

        if (keyboardPressed >= 0 && keyboardPressed <= 9 && this->wrongCodeTimer <= 0.0f)
        {
            this->appendDigit(Ogre::StringConverter::toString(keyboardPressed));
            this->refreshVisuals();
            this->notifyTextChanged();
        }
    }

    // =============================================================================
    // Properties
    // =============================================================================

    void VirtualNumpadComponent::setCode(const Ogre::String& code)
    {
        this->code->setValue(filterDigits(code));
    }

    Ogre::String VirtualNumpadComponent::getCode(void) const
    {
        return this->code->getString();
    }

    void VirtualNumpadComponent::setCodeLength(unsigned long codeLength)
    {
        if (0 == codeLength)
        {
            codeLength = 1;
        }
        this->codeLength->setValue(codeLength);
    }

    unsigned long VirtualNumpadComponent::getCodeLength(void) const
    {
        // A set code decides how many digits can be entered
        const Ogre::String requiredCode = this->code->getString();
        if (false == requiredCode.empty())
        {
            return static_cast<unsigned long>(requiredCode.size());
        }
        return this->codeLength->getULong();
    }

    void VirtualNumpadComponent::setCaption(const Ogre::String& caption)
    {
        this->caption->setValue(caption);

        if (true == this->widgetsCreated)
        {
            boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, weakThis, caption]()
            {
                boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
                if (nullptr == strongThis)
                {
                    return;
                }

                if (nullptr != this->window)
                {
                    this->window->setCaption(caption);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "VirtualNumpadComponent::setCaption");
        }
    }

    Ogre::String VirtualNumpadComponent::getCaption(void) const
    {
        return this->caption->getString();
    }

    void VirtualNumpadComponent::setRelativePosition(const Ogre::Vector2& relativePosition)
    {
        // Applied at the next open(), because the window is fitted into the box there
        this->relativePosition->setValue(relativePosition);
    }

    Ogre::Vector2 VirtualNumpadComponent::getRelativePosition(void) const
    {
        return this->relativePosition->getVector2();
    }

    void VirtualNumpadComponent::setRelativeSize(const Ogre::Vector2& relativeSize)
    {
        // Applied at the next open(), because the children are sized from the window
        this->relativeSize->setValue(relativeSize);
    }

    Ogre::Vector2 VirtualNumpadComponent::getRelativeSize(void) const
    {
        return this->relativeSize->getVector2();
    }

    void VirtualNumpadComponent::setNavigationDelay(Ogre::Real navigationDelay)
    {
        this->navigationDelay->setValue(navigationDelay);
    }

    Ogre::Real VirtualNumpadComponent::getNavigationDelay(void) const
    {
        return this->navigationDelay->getReal();
    }

    void VirtualNumpadComponent::setWrongCodeTime(Ogre::Real wrongCodeTime)
    {
        if (wrongCodeTime < 0.0f)
        {
            wrongCodeTime = 0.0f;
        }
        this->wrongCodeTime->setValue(wrongCodeTime);
    }

    Ogre::Real VirtualNumpadComponent::getWrongCodeTime(void) const
    {
        return this->wrongCodeTime->getReal();
    }

    void VirtualNumpadComponent::setSuspendPadFocus(bool suspendPadFocus)
    {
        this->suspendPadFocusVariant->setValue(suspendPadFocus);
    }

    bool VirtualNumpadComponent::getSuspendPadFocus(void) const
    {
        return this->suspendPadFocusVariant->getBool();
    }

    Ogre::String VirtualNumpadComponent::getText(void) const
    {
        return this->text;
    }

    void VirtualNumpadComponent::setText(const Ogre::String& text)
    {
        this->text = filterDigits(text);
        const size_t length = static_cast<size_t>(this->getCodeLength());
        if (this->text.size() > length)
        {
            this->text = this->text.substr(0, length);
        }

        if (true == this->widgetsCreated)
        {
            this->refreshVisuals();
            this->notifyTextChanged();
        }
    }

    void VirtualNumpadComponent::reactOnTextChanged(luabind::object closureFunction)
    {
        if (false == VirtualNumpadComponent::isLuaFunction(closureFunction))
        {
            return;
        }

        this->textChangedClosureFunction = closureFunction;
    }

    void VirtualNumpadComponent::reactOnWrongCode(luabind::object closureFunction)
    {
        if (false == VirtualNumpadComponent::isLuaFunction(closureFunction))
        {
            return;
        }

        this->wrongCodeClosureFunction = closureFunction;
    }

    void VirtualNumpadComponent::reactOnClosed(luabind::object closureFunction)
    {
        if (false == VirtualNumpadComponent::isLuaFunction(closureFunction))
        {
            return;
        }

        this->closedClosureFunction = closureFunction;
    }

    bool VirtualNumpadComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // One pad per game object is enough
        return 0 == gameObject->getComponentCount<VirtualNumpadComponent>();
    }

    // =============================================================================
    // Lua registration part
    // =============================================================================

    VirtualNumpadComponent* getVirtualNumpadComponent(GameObject* gameObject)
    {
        return makeStrongPtr<VirtualNumpadComponent>(gameObject->getComponent<VirtualNumpadComponent>()).get();
    }

    VirtualNumpadComponent* getVirtualNumpadComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<VirtualNumpadComponent>(gameObject->getComponentFromName<VirtualNumpadComponent>(name)).get();
    }

    void VirtualNumpadComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<VirtualNumpadComponent, GameObjectComponent>("VirtualNumpadComponent")
                .def("setActivated", &VirtualNumpadComponent::setActivated)
                .def("isActivated", &VirtualNumpadComponent::isActivated)
                .def("open", &VirtualNumpadComponent::open)
                .def("accept", &VirtualNumpadComponent::accept)
                .def("cancel", &VirtualNumpadComponent::cancel)
                .def("setCode", &VirtualNumpadComponent::setCode)
                .def("getCode", &VirtualNumpadComponent::getCode)
                .def("setCodeLength", &VirtualNumpadComponent::setCodeLength)
                .def("getCodeLength", &VirtualNumpadComponent::getCodeLength)
                .def("setCaption", &VirtualNumpadComponent::setCaption)
                .def("getCaption", &VirtualNumpadComponent::getCaption)
                .def("setText", &VirtualNumpadComponent::setText)
                .def("getText", &VirtualNumpadComponent::getText)
                .def("reactOnTextChanged", &VirtualNumpadComponent::reactOnTextChanged)
                .def("reactOnWrongCode", &VirtualNumpadComponent::reactOnWrongCode)
                .def("reactOnClosed", &VirtualNumpadComponent::reactOnClosed)];

        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "class inherits GameObjectComponent", VirtualNumpadComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void setActivated(bool activated)",
            "Opens (true) or closes (false, like cancel) the number pad. Lock the player movement while it is open, because it uses the same UP / DOWN / LEFT / RIGHT actions.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "bool isActivated()", "Gets whether the number pad is open.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void open()", "Opens the number pad with an empty display.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void accept()", "Like OK: closes the pad, if the code matches (or no code is set). A wrong code flashes and the pad stays open.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void cancel()", "Closes the pad without accepting.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void setCode(string code)", "Sets the code which must be entered (digits only). Empty accepts every input.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "string getCode()", "Gets the code which must be entered.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void setCodeLength(unsigned long codeLength)", "Sets the maximum count of digits (a set code uses its own length).");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "unsigned long getCodeLength()", "Gets the count of digits which can be entered.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void setCaption(string caption)", "Sets the caption of the window.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "string getCaption()", "Gets the caption of the window.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void setText(string text)", "Sets the digits, cut to the code length.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "string getText()", "Gets the digits entered so far.");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void reactOnTextChanged(func closureFunction, string text)",
            "Sets whether to react if the digits changed. E.g. getVirtualNumpadComponent():reactOnTextChanged(function(text) ... end)");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void reactOnWrongCode(func closureFunction, string text)",
            "Sets whether to react if OK was pressed with a wrong code. The pad stays open. E.g. getVirtualNumpadComponent():reactOnWrongCode(function(text) ... end)");
        LuaScriptApi::getInstance()->addClassToCollection("VirtualNumpadComponent", "void reactOnClosed(func closureFunction, bool accepted, string text)",
            "Sets whether to react if the pad has been closed. accepted is only true for the right code. E.g. getVirtualNumpadComponent():reactOnClosed(function(accepted, text) ... end)");

        gameObjectClass.def("getVirtualNumpadComponentFromName", &getVirtualNumpadComponentFromName);
        gameObjectClass.def("getVirtualNumpadComponent", (VirtualNumpadComponent * (*)(GameObject*)) & getVirtualNumpadComponent);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "VirtualNumpadComponent getVirtualNumpadComponent()", "Gets the virtual number pad component.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "VirtualNumpadComponent getVirtualNumpadComponentFromName(string name)", "Gets the virtual number pad component by name.");

        gameObjectControllerClass.def("castVirtualNumpadComponent", &GameObjectController::cast<VirtualNumpadComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "VirtualNumpadComponent castVirtualNumpadComponent(VirtualNumpadComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

}; // namespace end
