#include "NOWAPrecompiled.h"
#include "MyGUIPadFocusComponent.h"
#include "MyGUIComponents.h"
#include "MyGUIItemBoxComponent.h"
#include "MyGUI_Button.h"
#include "MyGUI_EditBox.h"
#include "MyGUI_InputManager.h"
#include "gameobject/GameObjectController.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/InputDeviceCore.h"
#include "modules/InputDeviceModule.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    MyGUIPadFocusComponent::MyGUIPadFocusComponent() :
        GameObjectComponent(),
        activated(new Variant(MyGUIPadFocusComponent::AttrActivated(), false, this->attributes)),
        navigationDelay(new Variant(MyGUIPadFocusComponent::AttrNavigationDelay(), 0.25f, this->attributes)),
        confirmAction(new Variant(MyGUIPadFocusComponent::AttrConfirmAction(), std::vector<Ogre::String>{"ACTION", "ATTACK_1", "JUMP", "SELECT", "START"}, this->attributes)),
        showPointer(new Variant(MyGUIPadFocusComponent::AttrShowPointer(), true, this->attributes)),
        backAction(new Variant(MyGUIPadFocusComponent::AttrBackAction(), std::vector<Ogre::String>{"ACTION", "ATTACK_2", "INVENTORY", "SELECT", "START", "NONE"}, this->attributes)),
        focusedIndex(-1),
        focusedWidget(nullptr),
        focusedSlotIndex(-1),
        focusBeforeModalWidget(nullptr),
        focusBeforeModalSlotIndex(-1),
        navigationTimer(0.0f),
        refreshTimer(0.0f),
        focusSettleTimer(0.0f),
        confirmWasDown(false),
        backWasDown(false),
        needsRefresh(true),
        isSimulating(false)
    {
        this->activated->setDescription("The pad navigation is a mode and therefore switched off by default. Activate it from lua, e.g. when the player "
                                        "stands at a point of interest, and lock the player movement while it is active.");
        this->navigationDelay->setDescription("Seconds between two focus steps while a direction is held down.");
        this->confirmAction->setDescription("The mapped action which triggers a click on the focused widget. Default is JUMP (gamepad A).");
        this->showPointer->setDescription("Shows the MyGUI mouse pointer while the pad navigation is active, so that the player sees where the focus is.");
        this->backAction->setDescription("The mapped action which goes back. Default is ACTION (gamepad B). If a message box is shown, its last button (e.g. 'No') "
                                         "is pressed, otherwise the reactOnBack closure is called. NONE switches the back action off.");

        this->confirmAction->setListSelectedValue("JUMP");
        this->backAction->setListSelectedValue("ACTION");
    }

    MyGUIPadFocusComponent::~MyGUIPadFocusComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIPadFocusComponent] Destructor pad focus component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIPadFocusComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "NavigationDelay")
        {
            this->navigationDelay->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ConfirmAction")
        {
            this->confirmAction->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShowPointer")
        {
            this->showPointer->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional, so that older scenes without this property still load.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BackAction")
        {
            this->backAction->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    bool MyGUIPadFocusComponent::postInit(void)
    {
        return true;
    }

    bool MyGUIPadFocusComponent::connect(void)
    {
        this->isSimulating = true;

        // The targets are not collected here on purpose. The widgets of the other MyGUI components may not exist yet,
        // depending on the order in which the components are connected, so the collection happens lazily in update().
        this->needsRefresh = true;
        this->focusedIndex = -1;
        this->focusedWidget = nullptr;
        this->focusedSlotIndex = -1;
        this->focusBeforeModalWidget = nullptr;
        this->focusBeforeModalSlotIndex = -1;
        this->navigationTimer = 0.0f;
        this->refreshTimer = 0.0f;
        this->focusSettleTimer = 0.0f;
        // Treated as held down, so that a button which is still pressed from the previous screen does not fire immediately.
        this->confirmWasDown = true;
        this->backWasDown = true;

        if (true == this->activated->getBool() && true == this->showPointer->getBool())
        {
            Core::getSingletonPtr()->setMyGuiPointerVisible(true);
        }

        return true;
    }

    bool MyGUIPadFocusComponent::disconnect(void)
    {
        this->isSimulating = false;

        this->focusTargets.clear();
        this->focusedIndex = -1;
        this->focusedWidget = nullptr;
        this->focusedSlotIndex = -1;
        this->focusBeforeModalWidget = nullptr;
        this->focusBeforeModalSlotIndex = -1;
        this->needsRefresh = true;
        this->confirmWasDown = false;
        this->backWasDown = false;

        this->focusChangedClosureFunction = luabind::object();
        this->backClosureFunction = luabind::object();

        return true;
    }

    bool MyGUIPadFocusComponent::onCloned(void)
    {
        return true;
    }

    void MyGUIPadFocusComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->isSimulating)
        {
            return;
        }

        if (false == this->activated->getBool())
        {
            return;
        }

        // While the player types into an edit box (e.g. the player name), the keyboard belongs to the edit box. The render thread
        // is only asked while a relevant key is down.
        const bool includeKeyboard = false == this->isKeyboardActionDown() || false == this->isTextInputFocused();

        // Only the flanks count, otherwise a held button would fire every frame.
        const bool backIsDown = this->readBack(includeKeyboard);
        const bool backPressed = true == backIsDown && false == this->backWasDown;
        this->backWasDown = backIsDown;

        const bool confirmIsDown = this->readConfirm(includeKeyboard);
        const bool confirmPressed = true == confirmIsDown && false == this->confirmWasDown;
        this->confirmWasDown = confirmIsDown;

        int directionX = 0;
        int directionY = 0;
        bool stepRequested = false;

        if (true == this->readDirection(directionX, directionY, includeKeyboard))
        {
            this->navigationTimer -= dt;

            if (this->navigationTimer <= 0.0f)
            {
                stepRequested = true;
                this->navigationTimer = this->navigationDelay->getReal();
            }
        }
        else
        {
            // Released: the next press steps immediately instead of waiting for the delay.
            this->navigationTimer = 0.0f;
        }

        // Each request collects the targets anew, so only one request per frame.
        if (true == backPressed)
        {
            this->processRequest(REQUEST_BACK);
        }
        else if (true == confirmPressed)
        {
            this->processRequest(REQUEST_CONFIRM);
        }
        else if (true == stepRequested)
        {
            this->processRequest(REQUEST_STEP, directionX, directionY);
        }
        else
        {
            this->refreshTimer += dt;
            if (this->focusSettleTimer > 0.0f)
            {
                this->focusSettleTimer -= dt;
            }

            // Attention: Every REFRESH is an enqueueAndWait and blocks this logic step for up to one render frame (visible stutter, e.g. during a
            // camera ride, worse on the Steam Deck). So the periodic refresh only runs while it can change something:
            // - nothing is focused yet: widgets may still appear or slide in (e.g. the menu buttons),
            // - shortly after the focus changed: the mouse follows a widget which is still sliding in.
            // A static, focused menu or HUD needs no refresh, each pad request collects the targets anew anyway. If a script shows a new
            // window or message box, it calls refreshFocusTargets() (needsRefresh), which always refreshes once.
            const bool periodicRefreshUseful = -1 == this->focusedIndex || this->focusSettleTimer > 0.0f;

            if (true == this->needsRefresh || (true == periodicRefreshUseful && this->refreshTimer >= 0.5f))
            {
                MyGUI::Widget* const focusedWidgetBefore = this->focusedWidget;
                const int focusedSlotIndexBefore = this->focusedSlotIndex;

                this->processRequest(REQUEST_REFRESH);

                if (focusedWidgetBefore != this->focusedWidget || focusedSlotIndexBefore != this->focusedSlotIndex)
                {
                    this->focusSettleTimer = 2.0f;
                }

                // Attention: The timer and the flag MUST be reset here, else REQUEST_REFRESH runs in every logic step (slow motion).
                this->refreshTimer = 0.0f;
                this->needsRefresh = false;
            }
            return;
        }

        // After a pad request the focus may have moved to a widget which is still in motion.
        this->focusSettleTimer = 2.0f;
        this->refreshTimer = 0.0f;
        this->needsRefresh = false;
    }

    Ogre::String MyGUIPadFocusComponent::getClassName(void) const
    {
        return "MyGUIPadFocusComponent";
    }

    Ogre::String MyGUIPadFocusComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void MyGUIPadFocusComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (MyGUIPadFocusComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (MyGUIPadFocusComponent::AttrNavigationDelay() == attribute->getName())
        {
            this->setNavigationDelay(attribute->getReal());
        }
        else if (MyGUIPadFocusComponent::AttrConfirmAction() == attribute->getName())
        {
            this->setConfirmAction(attribute->getListSelectedValue());
        }
        else if (MyGUIPadFocusComponent::AttrShowPointer() == attribute->getName())
        {
            this->setShowPointer(attribute->getBool());
        }
        else if (MyGUIPadFocusComponent::AttrBackAction() == attribute->getName())
        {
            this->setBackAction(attribute->getListSelectedValue());
        }
    }

    void MyGUIPadFocusComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "NavigationDelay"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->navigationDelay->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ConfirmAction"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->confirmAction->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShowPointer"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->showPointer->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BackAction"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->backAction->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);
    }

    GameObjectCompPtr MyGUIPadFocusComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUIPadFocusCompPtr clonedCompPtr(boost::make_shared<MyGUIPadFocusComponent>());

        clonedCompPtr->setNavigationDelay(this->navigationDelay->getReal());
        clonedCompPtr->setConfirmAction(this->confirmAction->getListSelectedValue());
        clonedCompPtr->setShowPointer(this->showPointer->getBool());
        clonedCompPtr->setBackAction(this->backAction->getListSelectedValue());
        clonedCompPtr->setActivated(this->activated->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    void MyGUIPadFocusComponent::setActivated(bool activated)
    {
        const bool wasActivated = this->activated->getBool();
        this->activated->setValue(activated);

        if (false == this->isSimulating)
        {
            return;
        }

        if (wasActivated == activated)
        {
            return;
        }

        if (true == activated)
        {
            // Collected in the next update(), because a widget which was just shown by the script may not have its
            // final coordinates yet in this very moment.
            this->needsRefresh = true;
            this->navigationTimer = 0.0f;
            this->refreshTimer = 0.0f;
            // The current state is taken over, so that the button which activated this mode (e.g. closing the virtual keyboard) does not fire again.
            this->confirmWasDown = this->readConfirm(true);
            this->backWasDown = this->readBack(true);

            if (true == this->showPointer->getBool())
            {
                Core::getSingletonPtr()->setMyGuiPointerVisible(true);
            }
            return;
        }

        this->focusedIndex = -1;
        this->focusedWidget = nullptr;
        this->focusedSlotIndex = -1;
        this->focusTargets.clear();

        if (true == this->showPointer->getBool())
        {
            Core::getSingletonPtr()->setMyGuiPointerVisible(false);
        }
    }

    bool MyGUIPadFocusComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void MyGUIPadFocusComponent::setNavigationDelay(Ogre::Real navigationDelay)
    {
        this->navigationDelay->setValue(navigationDelay);
    }

    Ogre::Real MyGUIPadFocusComponent::getNavigationDelay(void) const
    {
        return this->navigationDelay->getReal();
    }

    void MyGUIPadFocusComponent::setConfirmAction(const Ogre::String& confirmAction)
    {
        this->confirmAction->setListSelectedValue(confirmAction);
    }

    Ogre::String MyGUIPadFocusComponent::getConfirmAction(void) const
    {
        return this->confirmAction->getListSelectedValue();
    }

    void MyGUIPadFocusComponent::setShowPointer(bool showPointer)
    {
        this->showPointer->setValue(showPointer);
    }

    bool MyGUIPadFocusComponent::getShowPointer(void) const
    {
        return this->showPointer->getBool();
    }

    void MyGUIPadFocusComponent::setBackAction(const Ogre::String& backAction)
    {
        this->backAction->setListSelectedValue(backAction);
    }

    Ogre::String MyGUIPadFocusComponent::getBackAction(void) const
    {
        return this->backAction->getListSelectedValue();
    }

    void MyGUIPadFocusComponent::refreshFocusTargets(void)
    {
        // The targets are collected anew on each request anyway, this just forces it for the next update().
        this->needsRefresh = true;
    }

    void MyGUIPadFocusComponent::processRequest(PadRequest request, int directionX, int directionY)
    {
        const std::vector<GameObjectPtr>& gameObjects = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsList();

        // Resolved on the logic thread. The raw pointers are valid for the duration of the enqueueAndWait, because the
        // game objects are alive in this scope.
        std::vector<std::pair<unsigned long, MyGUIComponent*>> widgetComponents;
        std::vector<std::pair<unsigned long, MyGUIItemBoxComponent*>> itemBoxComponents;
        std::vector<std::pair<unsigned long, MyGUIMessageBoxComponent*>> messageBoxComponents;

        for (size_t i = 0; i < gameObjects.size(); i++)
        {
            GameObjectPtr gameObjectPtr = gameObjects[i];
            if (nullptr == gameObjectPtr)
            {
                continue;
            }

            const unsigned long gameObjectId = gameObjectPtr->getId();

            // Attention: the components are walked directly instead of getComponent<MyGUIComponent>(), because that
            // lookup matches the concrete class id - a MyGUIButtonComponent would not be found as MyGUIComponent.
            // Walking them also catches the case that a whole menu sits as a pile of components on ONE game object,
            // which is why the game object itself plays no role in the selection: only isFocusable() does.
            GameObjectComponents* gameObjectComponents = gameObjectPtr->getComponents();

            for (auto it = gameObjectComponents->cbegin(); it != gameObjectComponents->cend(); ++it)
            {
                GameObjectCompPtr gameObjectCompPtr = std::get<COMPONENT>(*it);

                // A message box is no MyGUIComponent. Whether it is shown is decided on the render thread.
                MyGUIMessageBoxComponent* messageBoxComponent = dynamic_cast<MyGUIMessageBoxComponent*>(gameObjectCompPtr.get());
                if (nullptr != messageBoxComponent)
                {
                    messageBoxComponents.emplace_back(gameObjectId, messageBoxComponent);
                    continue;
                }

                MyGUIComponent* myGuiComponent = dynamic_cast<MyGUIComponent*>(gameObjectCompPtr.get());
                if (nullptr == myGuiComponent)
                {
                    continue;
                }

                if (false == myGuiComponent->isFocusable())
                {
                    continue;
                }

                // An item box is not one target but one per slot, so it is kept apart.
                MyGUIItemBoxComponent* itemBoxComponent = dynamic_cast<MyGUIItemBoxComponent*>(myGuiComponent);
                if (nullptr != itemBoxComponent)
                {
                    itemBoxComponents.emplace_back(gameObjectId, itemBoxComponent);
                    continue;
                }

                widgetComponents.emplace_back(gameObjectId, myGuiComponent);
            }
        }

        if (true == widgetComponents.empty() && true == itemBoxComponents.empty() && true == messageBoxComponents.empty())
        {
            // Not logged for the periodic refresh, which would flood the log.
            if (REQUEST_REFRESH != request)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MyGUIPadFocusComponent] Warning: No focus target found. Switch the 'Focusable' "
                                                                                    "property on for the MyGUI components which shall be reachable with the gamepad.");
            }
            this->focusTargets.clear();
            this->focusedIndex = -1;
            this->focusedWidget = nullptr;
            this->focusedSlotIndex = -1;
            return;
        }

        MyGUI::Widget* const previousWidget = this->focusedWidget;
        const int previousSlotIndex = this->focusedSlotIndex;
        int previousCenterX = -1;
        int previousCenterY = -1;
        if (this->focusedIndex >= 0 && this->focusedIndex < static_cast<int>(this->focusTargets.size()))
        {
            previousCenterX = this->focusTargets[this->focusedIndex].centerX;
            previousCenterY = this->focusTargets[this->focusedIndex].centerY;
        }

        std::vector<FocusTarget> targets;
        int newIndex = -1;
        bool snapMouse = false;
        bool callBackClosure = false;
        bool isModal = false;
        // Set, when a click has been injected. It may have destroyed widgets, so no target widget is touched afterwards.
        bool clicked = false;
        // Where the mouse is snapped to, if not to the center of the focused widget (the selected entry of a list box).
        int snapX = -1;
        int snapY = -1;

        // Collecting and acting happen in ONE render command, so no widget can be destroyed in between. enqueueAndWait blocks,
        // hence capturing by reference is safe.
        auto collectAndAct = [&]()
        {
            const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();

            auto isOnScreen = [&viewSize](int centerX, int centerY) -> bool
            {
                return centerX >= 0 && centerX < viewSize.width && centerY >= 0 && centerY < viewSize.height;
            };

            // A shown message box is modal: only its buttons are targets.
            for (size_t i = 0; i < messageBoxComponents.size() && false == isModal; i++)
            {
                MyGUI::Widget* messageBoxWidget = messageBoxComponents[i].second->getMessageBoxWidget();
                if (nullptr == messageBoxWidget || false == messageBoxWidget->getInheritedVisible())
                {
                    continue;
                }

                // getChildCount / getChildAt already go through the client widget of the window. The buttons are added in order,
                // so the last one is the cancel button of MyGUI::Message.
                const size_t childCount = messageBoxWidget->getChildCount();
                for (size_t c = 0; c < childCount; c++)
                {
                    MyGUI::Widget* childWidget = messageBoxWidget->getChildAt(c);
                    if (nullptr == childWidget || nullptr == childWidget->castType<MyGUI::Button>(false))
                    {
                        continue;
                    }

                    if (false == childWidget->getInheritedVisible() || false == childWidget->getInheritedEnabled())
                    {
                        continue;
                    }

                    const MyGUI::IntCoord coord = childWidget->getAbsoluteCoord();

                    FocusTarget focusTarget;
                    focusTarget.gameObjectId = messageBoxComponents[i].first;
                    focusTarget.slotIndex = -1;
                    focusTarget.centerX = coord.left + coord.width / 2;
                    focusTarget.centerY = coord.top + coord.height / 2;
                    focusTarget.left = coord.left;
                    focusTarget.top = coord.top;
                    focusTarget.width = coord.width;
                    focusTarget.height = coord.height;
                    focusTarget.widget = childWidget;
                    focusTarget.component = nullptr;

                    targets.emplace_back(focusTarget);
                }

                isModal = false == targets.empty();
            }

            if (false == isModal)
            {
                for (size_t i = 0; i < widgetComponents.size(); i++)
                {
                    MyGUI::Widget* widget = widgetComponents[i].second->getWidget();
                    if (nullptr == widget)
                    {
                        continue;
                    }

                    // A hidden or disabled widget must not swallow the focus. The inherited variants also cover a hidden parent window.
                    if (false == widget->getInheritedVisible() || false == widget->getInheritedEnabled())
                    {
                        continue;
                    }

                    const MyGUI::IntCoord coord = widget->getAbsoluteCoord();
                    const int centerX = coord.left + coord.width / 2;
                    const int centerY = coord.top + coord.height / 2;

                    // A widget that sits outside of the screen (e.g. a menu button before it slides in) is no target.
                    if (false == isOnScreen(centerX, centerY))
                    {
                        continue;
                    }

                    FocusTarget focusTarget;
                    focusTarget.gameObjectId = widgetComponents[i].first;
                    focusTarget.slotIndex = -1;
                    focusTarget.centerX = centerX;
                    focusTarget.centerY = centerY;
                    focusTarget.left = coord.left;
                    focusTarget.top = coord.top;
                    focusTarget.width = coord.width;
                    focusTarget.height = coord.height;
                    focusTarget.widget = widget;
                    focusTarget.component = widgetComponents[i].second;

                    targets.emplace_back(focusTarget);
                }

                for (size_t i = 0; i < itemBoxComponents.size(); i++)
                {
                    MyGUI::ItemBox* itemBox = itemBoxComponents[i].second->getItemBoxWidget();
                    if (nullptr == itemBox)
                    {
                        continue;
                    }

                    if (false == itemBox->getInheritedVisible() || false == itemBox->getInheritedEnabled())
                    {
                        continue;
                    }

                    const size_t itemCount = itemBox->getItemCount();

                    for (size_t slot = 0; slot < itemCount; slot++)
                    {
                        MyGUI::Widget* cellWidget = itemBox->getWidgetByIndex(slot);
                        if (nullptr == cellWidget)
                        {
                            continue;
                        }

                        const MyGUI::IntCoord coord = cellWidget->getAbsoluteCoord();
                        const int centerX = coord.left + coord.width / 2;
                        const int centerY = coord.top + coord.height / 2;

                        if (false == isOnScreen(centerX, centerY))
                        {
                            continue;
                        }

                        FocusTarget focusTarget;
                        focusTarget.gameObjectId = itemBoxComponents[i].first;
                        focusTarget.slotIndex = static_cast<int>(slot);
                        focusTarget.centerX = centerX;
                        focusTarget.centerY = centerY;
                        focusTarget.left = coord.left;
                        focusTarget.top = coord.top;
                        focusTarget.width = coord.width;
                        focusTarget.height = coord.height;
                        // The item box plus the slot index is the identity, the cell widgets may be recycled by MyGUI.
                        focusTarget.widget = itemBox;
                        focusTarget.component = nullptr;

                        targets.emplace_back(focusTarget);
                    }
                }
            }

            // Where is the focus now? Only the pointer value is compared, the previous widget is never dereferenced.
            int currentIndex = -1;
            for (size_t i = 0; i < targets.size(); i++)
            {
                if (targets[i].widget == previousWidget && targets[i].slotIndex == previousSlotIndex)
                {
                    currentIndex = static_cast<int>(i);
                    break;
                }
            }

            newIndex = currentIndex;

            auto injectClick = [&clicked](int positionX, int positionY)
            {
                if (nullptr == MyGUI::InputManager::getInstancePtr())
                {
                    return;
                }

                clicked = true;

                MyGUI::InputManager::getInstancePtr()->injectMouseMove(positionX, positionY, 0);
                MyGUI::InputManager::getInstancePtr()->injectMousePress(positionX, positionY, MyGUI::MouseButton::Left);
                MyGUI::InputManager::getInstancePtr()->injectMouseRelease(positionX, positionY, MyGUI::MouseButton::Left);
            };

            // The back action is handled before the focus is placed, it does not need a focused widget.
            if (REQUEST_BACK == request)
            {
                if (true == isModal)
                {
                    // The last button is the cancel button (e.g. 'No'). The click destroys the message box, so no widget is touched afterwards.
                    injectClick(targets.back().centerX, targets.back().centerY);
                    targets.clear();
                    newIndex = -1;
                }
                else
                {
                    callBackClosure = true;
                }
                return;
            }

            if (true == targets.empty())
            {
                return;
            }

            // The focused widget vanished or nothing was focused yet. A confirm press in this situation only places the focus and
            // does not click anything the player has not seen focused.
            if (-1 == currentIndex)
            {
                newIndex = 0;

                if (true == isModal)
                {
                    // The last button is the harmless one (e.g. 'No'), so a fast double press can not confirm e.g. a deletion.
                    newIndex = static_cast<int>(targets.size()) - 1;
                }
                else
                {
                    // Back from a message box: the widget which opened it gets the focus again, if it is still there.
                    for (size_t i = 0; i < targets.size(); i++)
                    {
                        if (targets[i].widget == this->focusBeforeModalWidget && targets[i].slotIndex == this->focusBeforeModalSlotIndex)
                        {
                            newIndex = static_cast<int>(i);
                            break;
                        }
                    }
                }

                snapMouse = true;
                return;
            }

            const FocusTarget& currentTarget = targets[currentIndex];

            switch (request)
            {
            case REQUEST_REFRESH:
            {
                // E.g. a window which slides in: the mouse follows the focused widget. But only if the mouse still sits where the
                // pad put it. If the player moved the real mouse in the meantime, the mouse has taken over and is not pulled back.
                if (currentTarget.centerX != previousCenterX || currentTarget.centerY != previousCenterY)
                {
                    if (nullptr != MyGUI::InputManager::getInstancePtr())
                    {
                        const MyGUI::IntPoint mousePosition = MyGUI::InputManager::getInstancePtr()->getMousePosition();
                        if (std::abs(mousePosition.left - previousCenterX) <= 2 && std::abs(mousePosition.top - previousCenterY) <= 2)
                        {
                            snapMouse = true;
                        }
                    }
                }
                break;
            }
            case REQUEST_STEP:
            {
                // A list box or combo box consumes the direction itself as long as it can move its selection.
                if (nullptr != currentTarget.component && true == currentTarget.component->padNavigate(directionX, directionY))
                {
                    // The mouse follows the selected entry of a list box, see below.
                    snapMouse = true;
                    break;
                }

                const int neighbourIndex = MyGUIPadFocusComponent::findNeighbourTarget(targets, currentIndex, directionX, directionY);
                if (-1 != neighbourIndex)
                {
                    newIndex = neighbourIndex;
                    snapMouse = true;
                }
                break;
            }
            case REQUEST_CONFIRM:
            {
                if (nullptr != currentTarget.component && true == currentTarget.component->padConfirm())
                {
                    break;
                }

                // We are on the render thread already, so the click is injected directly. It may destroy widgets
                // (e.g. a message box button), so the targets are not used afterwards.
                const int positionX = currentTarget.centerX;
                const int positionY = currentTarget.centerY;
                injectClick(positionX, positionY);

                // DEBUG: Which widget really got the click?
                MyGUI::Widget* clickedWidget = MyGUI::InputManager::getInstancePtr()->getMouseFocusWidget();
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MyGUIPadFocusComponent] Confirm on: " + currentTarget.widget->getName() + " at " + Ogre::StringConverter::toString(positionX) + ", " +
                                                                                        Ogre::StringConverter::toString(positionY) + " mouse focus: " + (nullptr != clickedWidget ? clickedWidget->getName() : Ogre::String("none")));
                break;
            }
            case REQUEST_NEXT:
            {
                newIndex = currentIndex + 1;
                if (newIndex >= static_cast<int>(targets.size()))
                {
                    newIndex = 0;
                }
                snapMouse = true;
                break;
            }
            case REQUEST_PREVIOUS:
            {
                newIndex = currentIndex - 1;
                if (0 > newIndex)
                {
                    newIndex = static_cast<int>(targets.size()) - 1;
                }
                snapMouse = true;
                break;
            }
            default:
                break;
            }
        };

        NOWA::GraphicsModule::RenderCommand renderCommand = [&]()
        {
            collectAndAct();

            if (true == clicked || -1 == newIndex || newIndex >= static_cast<int>(targets.size()))
            {
                return;
            }

            // A list box: the focus sits on its selected entry and not in its middle. Else the mouse, snapped onto the middle, highlights some entry
            // (e.g. the last save game) which is not the selected one, and the player does not know what A would load.
            FocusTarget& focusTarget = targets[newIndex];
            if (nullptr == focusTarget.component || nullptr == focusTarget.widget)
            {
                return;
            }

            MyGUI::ListBox* listBox = focusTarget.widget->castType<MyGUI::ListBox>(false);
            if (nullptr == listBox || 0 == listBox->getItemCount())
            {
                return;
            }

            // The focus comes to a list box without a selection: its first entry is selected, as if the player had pressed DOWN.
            if (focusTarget.widget != previousWidget && MyGUI::ITEM_NONE == listBox->getIndexSelected())
            {
                focusTarget.component->padNavigate(0, 1);
                snapMouse = true;
            }

            const size_t selectedIndex = listBox->getIndexSelected();
            if (false == snapMouse || MyGUI::ITEM_NONE == selectedIndex)
            {
                return;
            }

            // The lines are children of the client widget, getChildCount / getChildAt go through it. Only the visible lines show an entry.
            // _getItemIndex is public in MyGUI::Widget and gives the entry a line shows (the list may be scrolled).
            MyGUI::Widget* listWidget = listBox;
            const size_t childCount = listBox->getChildCount();
            for (size_t c = 0; c < childCount; c++)
            {
                MyGUI::Widget* lineWidget = listBox->getChildAt(c);
                if (nullptr == lineWidget || false == lineWidget->getVisible())
                {
                    continue;
                }

                if (listWidget->_getItemIndex(lineWidget) != selectedIndex)
                {
                    continue;
                }

                const MyGUI::IntCoord lineCoord = lineWidget->getAbsoluteCoord();
                const MyGUI::IntCoord listCoord = listBox->getAbsoluteCoord();
                snapX = lineCoord.left + lineCoord.width / 2;
                // A line which is only partly visible at the bottom: the mouse stays inside the list box.
                snapY = std::min(lineCoord.top + lineCoord.height / 2, listCoord.top + listCoord.height - 2);
                break;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIPadFocusComponent::processRequest");

        // Back on the logic thread.
        if (true == isModal)
        {
            // Remembered once, when the message box takes over the focus.
            if (REQUEST_BACK != request && nullptr != previousWidget && nullptr == this->focusBeforeModalWidget)
            {
                bool previousWasModalTarget = false;
                for (size_t i = 0; i < targets.size(); i++)
                {
                    if (targets[i].widget == previousWidget)
                    {
                        previousWasModalTarget = true;
                        break;
                    }
                }

                if (false == previousWasModalTarget)
                {
                    this->focusBeforeModalWidget = previousWidget;
                    this->focusBeforeModalSlotIndex = previousSlotIndex;
                }
            }
        }
        else if (-1 != newIndex)
        {
            this->focusBeforeModalWidget = nullptr;
            this->focusBeforeModalSlotIndex = -1;
        }

        this->focusTargets = std::move(targets);
        this->focusedIndex = newIndex;

        if (-1 == newIndex || newIndex >= static_cast<int>(this->focusTargets.size()))
        {
            this->focusedIndex = -1;
            this->focusedWidget = nullptr;
            this->focusedSlotIndex = -1;
        }
        else
        {
            const FocusTarget& focusTarget = this->focusTargets[this->focusedIndex];
            const bool focusChanged = focusTarget.widget != previousWidget || focusTarget.slotIndex != previousSlotIndex;

            this->focusedWidget = focusTarget.widget;
            this->focusedSlotIndex = focusTarget.slotIndex;

            if (true == snapMouse)
            {
                // This is the whole trick: the mouse is snapped onto the widget. MyGUI then draws its hover state itself and a
                // confirm press becomes a real click at this position. setMousePosition moves the OS cursor, synchronizes the
                // OIS absolute position and injects the MyGUI mouse move on the render thread.
                if (-1 != snapX && -1 != snapY)
                {
                    InputDeviceCore::getSingletonPtr()->setMousePosition(snapX, snapY);
                }
                else
                {
                    InputDeviceCore::getSingletonPtr()->setMousePosition(focusTarget.centerX, focusTarget.centerY);
                }
            }

            if (true == focusChanged && true == this->focusChangedClosureFunction.is_valid() && luabind::type(this->focusChangedClosureFunction) == LUA_TFUNCTION)
            {
                try
                {
                    luabind::call_function<void>(this->focusChangedClosureFunction, Ogre::StringConverter::toString(focusTarget.gameObjectId), focusTarget.slotIndex);
                }
                catch (luabind::error& error)
                {
                    luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                    std::stringstream msg;
                    msg << errorMsg;
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIPadFocusComponent] Caught error in 'reactOnFocusChanged' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                }
            }
        }

        if (true == callBackClosure && true == this->backClosureFunction.is_valid() && luabind::type(this->backClosureFunction) == LUA_TFUNCTION)
        {
            try
            {
                luabind::call_function<void>(this->backClosureFunction);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIPadFocusComponent] Caught error in 'reactOnBack' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        }
    }

    int MyGUIPadFocusComponent::findNeighbourTarget(const std::vector<FocusTarget>& targets, int currentIndex, int directionX, int directionY)
    {
        if (true == targets.empty() || 0 > currentIndex || currentIndex >= static_cast<int>(targets.size()))
        {
            return -1;
        }

        if (0 == directionX && 0 == directionY)
        {
            return -1;
        }

        const FocusTarget& currentTarget = targets[currentIndex];
        const int currentRight = currentTarget.left + currentTarget.width;
        const int currentBottom = currentTarget.top + currentTarget.height;

        // A diagonal (stick between two directions) has no edge to measure from, there the centers are used as before.
        const bool isStraight = (0 == directionX || 0 == directionY);

        int bestIndex = -1;
        int bestScore = 0;
        int bestTieBreak = 0;
        // Fallback, if the cone is empty: the nearest target which lies ahead at all.
        int fallbackIndex = -1;
        int fallbackScore = 0;
        int fallbackTieBreak = 0;

        for (size_t i = 0; i < targets.size(); i++)
        {
            if (static_cast<int>(i) == currentIndex)
            {
                continue;
            }

            const FocusTarget& target = targets[i];

            const int deltaX = target.centerX - currentTarget.centerX;
            const int deltaY = target.centerY - currentTarget.centerY;

            // Distance of the centers along the pressed direction and sideways to it. Screen coordinates, so y grows downwards.
            const int centerAlong = deltaX * directionX + deltaY * directionY;
            const int centerSideways = std::abs(deltaX * directionY - deltaY * directionX);

            // Only what lies ahead counts.
            if (0 >= centerAlong)
            {
                continue;
            }

            int along = centerAlong;
            int sideways = centerSideways;

            if (true == isStraight)
            {
                // Attention: measured between the EDGES and not between the centers. The center of a big widget lies far away: in the player
                // dialog the list box directly below the ABC button lost against the Delete button at the very bottom, because the center of
                // the Delete button was nearer. The gap between the edges is what the eye sees.
                const int targetRight = target.left + target.width;
                const int targetBottom = target.top + target.height;

                if (0 != directionY)
                {
                    along = directionY > 0 ? target.top - currentBottom : currentTarget.top - targetBottom;
                    sideways = std::max(target.left - currentRight, currentTarget.left - targetRight);
                }
                else
                {
                    along = directionX > 0 ? target.left - currentRight : currentTarget.left - targetRight;
                    sideways = std::max(target.top - currentBottom, currentTarget.top - targetBottom);
                }

                // Overlapping widgets have no gap.
                along = std::max(0, along);
                sideways = std::max(0, sideways);
            }

            // Sideways offsets weigh double, so the straight neighbour wins against a slightly nearer diagonal one.
            const int score = along + 2 * sideways;
            // Equal gaps (e.g. two buttons side by side below a list box): the one whose center is less to the side wins.
            const int tieBreak = centerSideways;

            if (-1 == fallbackIndex || score < fallbackScore || (score == fallbackScore && tieBreak < fallbackTieBreak))
            {
                fallbackIndex = static_cast<int>(i);
                fallbackScore = score;
                fallbackTieBreak = tieBreak;
            }

            // 45 degree cone: a widget which lies more to the side than ahead belongs to another row or column.
            if (sideways > along)
            {
                continue;
            }

            if (-1 == bestIndex || score < bestScore || (score == bestScore && tieBreak < bestTieBreak))
            {
                bestIndex = static_cast<int>(i);
                bestScore = score;
                bestTieBreak = tieBreak;
            }
        }

        return -1 != bestIndex ? bestIndex : fallbackIndex;
    }

    bool MyGUIPadFocusComponent::readDirection(int& directionX, int& directionY, bool includeKeyboard)
    {
        directionX = 0;
        directionY = 0;

        // Attention: only the state getters are used here, never isActionPressed(). The timed variants rely on
        // InputDeviceModule::update(dt), and that is called for the main keyboard module only. The repeat rate is
        // therefore handled by this component itself, see 'Navigation Delay'.
        InputDeviceModule* keyboardModule = true == includeKeyboard ? InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule() : nullptr;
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

            // Screen coordinates: up is the smaller y.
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

    bool MyGUIPadFocusComponent::isActionDownAnywhere(int action, bool includeKeyboard) const
    {
        const InputDeviceModule::Action inputAction = static_cast<InputDeviceModule::Action>(action);

        InputDeviceModule* keyboardModule = true == includeKeyboard ? InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule() : nullptr;
        if (nullptr != keyboardModule && true == keyboardModule->isActionDown(inputAction))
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

            if (true == joystickModules[i]->isActionDown(inputAction))
            {
                return true;
            }
        }

        return false;
    }

    bool MyGUIPadFocusComponent::readConfirm(bool includeKeyboard)
    {
        return this->isActionDownAnywhere(this->getConfirmActionValue(), includeKeyboard);
    }

    bool MyGUIPadFocusComponent::readBack(bool includeKeyboard)
    {
        const int action = this->getBackActionValue();
        if (-1 == action)
        {
            return false;
        }

        // Attention: If confirm and back share the same action (e.g. an older scene with 'ConfirmAction' = ACTION and no 'BackAction', which then
        // defaults to ACTION too), back would always win and confirm could never be pressed. Confirm is more important, so back is ignored then.
        if (action == this->getConfirmActionValue())
        {
            return false;
        }

        return this->isActionDownAnywhere(action, includeKeyboard);
    }

    bool MyGUIPadFocusComponent::isKeyboardActionDown(void) const
    {
        InputDeviceModule* keyboardModule = InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule();
        if (nullptr == keyboardModule)
        {
            return false;
        }

        if (true == keyboardModule->isActionDown(InputDeviceModule::UP) || true == keyboardModule->isActionDown(InputDeviceModule::DOWN) || true == keyboardModule->isActionDown(InputDeviceModule::LEFT) ||
            true == keyboardModule->isActionDown(InputDeviceModule::RIGHT))
        {
            return true;
        }

        if (true == keyboardModule->isActionDown(static_cast<InputDeviceModule::Action>(this->getConfirmActionValue())))
        {
            return true;
        }

        const int backActionValue = this->getBackActionValue();
        return -1 != backActionValue && true == keyboardModule->isActionDown(static_cast<InputDeviceModule::Action>(backActionValue));
    }

    bool MyGUIPadFocusComponent::isTextInputFocused(void) const
    {
        bool textInputFocused = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [&textInputFocused]()
        {
            if (nullptr == MyGUI::InputManager::getInstancePtr())
            {
                return;
            }

            MyGUI::Widget* keyFocusWidget = MyGUI::InputManager::getInstancePtr()->getKeyFocusWidget();
            if (nullptr == keyFocusWidget)
            {
                return;
            }

            MyGUI::EditBox* editBox = keyFocusWidget->castType<MyGUI::EditBox>(false);
            textInputFocused = nullptr != editBox && false == editBox->getEditReadOnly() && true == editBox->getInheritedVisible();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIPadFocusComponent::isTextInputFocused");

        return textInputFocused;
    }

    int MyGUIPadFocusComponent::getConfirmActionValue(void) const
    {
        const Ogre::String selectedAction = this->confirmAction->getListSelectedValue();

        if ("ATTACK_1" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::ATTACK_1);
        }
        if ("JUMP" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::JUMP);
        }
        if ("SELECT" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::SELECT);
        }
        if ("START" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::START);
        }

        return static_cast<int>(InputDeviceModule::ACTION);
    }

    int MyGUIPadFocusComponent::getBackActionValue(void) const
    {
        const Ogre::String selectedAction = this->backAction->getListSelectedValue();

        if ("NONE" == selectedAction)
        {
            return -1;
        }
        if ("ATTACK_2" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::ATTACK_2);
        }
        if ("INVENTORY" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::INVENTORY);
        }
        if ("SELECT" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::SELECT);
        }
        if ("START" == selectedAction)
        {
            return static_cast<int>(InputDeviceModule::START);
        }

        return static_cast<int>(InputDeviceModule::ACTION);
    }

    void MyGUIPadFocusComponent::focusNext(void)
    {
        this->processRequest(REQUEST_NEXT);
    }

    void MyGUIPadFocusComponent::focusPrevious(void)
    {
        this->processRequest(REQUEST_PREVIOUS);
    }

    void MyGUIPadFocusComponent::confirm(void)
    {
        this->processRequest(REQUEST_CONFIRM);
    }

    void MyGUIPadFocusComponent::back(void)
    {
        this->processRequest(REQUEST_BACK);
    }

    unsigned long MyGUIPadFocusComponent::getFocusedGameObjectId(void) const
    {
        if (-1 == this->focusedIndex || this->focusedIndex >= static_cast<int>(this->focusTargets.size()))
        {
            return 0;
        }

        return this->focusTargets[this->focusedIndex].gameObjectId;
    }

    int MyGUIPadFocusComponent::getFocusedSlotIndex(void) const
    {
        if (-1 == this->focusedIndex || this->focusedIndex >= static_cast<int>(this->focusTargets.size()))
        {
            return -1;
        }

        return this->focusTargets[this->focusedIndex].slotIndex;
    }

    void MyGUIPadFocusComponent::reactOnFocusChanged(luabind::object closureFunction)
    {
        // Attention: A luabind::object without interpreter (never assigned) would crash luabind::type().
        if (false == closureFunction.is_valid() || luabind::type(closureFunction) != LUA_TFUNCTION)
        {
            return;
        }

        this->focusChangedClosureFunction = closureFunction;
    }

    void MyGUIPadFocusComponent::reactOnBack(luabind::object closureFunction)
    {
        // Attention: A luabind::object without interpreter (never assigned) would crash luabind::type().
        if (false == closureFunction.is_valid() || luabind::type(closureFunction) != LUA_TFUNCTION)
        {
            return;
        }

        this->backClosureFunction = closureFunction;
    }

    MyGUIPadFocusComponent* getMyGUIPadFocusComponentComponent(GameObject* gameObject)
    {
        return makeStrongPtr<MyGUIPadFocusComponent>(gameObject->getComponent<MyGUIPadFocusComponent>()).get();
    }

    MyGUIPadFocusComponent* getMyGUIPadFocusComponentComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<MyGUIPadFocusComponent>(gameObject->getComponentFromName<MyGUIPadFocusComponent>(name)).get();
    }

    Ogre::String getFocusedGameObjectIdString(MyGUIPadFocusComponent* instance)
    {
        return Ogre::StringConverter::toString(instance->getFocusedGameObjectId());
    }

    void MyGUIPadFocusComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<MyGUIPadFocusComponent, GameObjectComponent>("MyGUIPadFocusComponent")
                .def("setActivated", &MyGUIPadFocusComponent::setActivated)
                .def("isActivated", &MyGUIPadFocusComponent::isActivated)
                .def("refreshFocusTargets", &MyGUIPadFocusComponent::refreshFocusTargets)
                .def("focusNext", &MyGUIPadFocusComponent::focusNext)
                .def("focusPrevious", &MyGUIPadFocusComponent::focusPrevious)
                .def("confirm", &MyGUIPadFocusComponent::confirm)
                .def("back", &MyGUIPadFocusComponent::back)
                .def("setBackAction", &MyGUIPadFocusComponent::setBackAction)
                .def("getBackAction", &MyGUIPadFocusComponent::getBackAction)
                .def("getFocusedGameObjectId", &getFocusedGameObjectIdString)
                .def("getFocusedSlotIndex", &MyGUIPadFocusComponent::getFocusedSlotIndex)
                .def("reactOnFocusChanged", &MyGUIPadFocusComponent::reactOnFocusChanged)
                .def("reactOnBack", &MyGUIPadFocusComponent::reactOnBack)];

        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "class inherits GameObjectComponent", MyGUIPadFocusComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void setActivated(bool activated)",
            "Switches the pad navigation on or off. Lock the player movement while it is on, because it uses the same UP / DOWN / LEFT / RIGHT actions.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "bool isActivated()", "Gets whether the pad navigation is active.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void refreshFocusTargets()",
            "Forces the focus targets to be collected again in the next update. Usually not necessary, because they are collected on each step and periodically.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void focusNext()", "Steps the focus to the next target, e.g. for a shoulder button.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void focusPrevious()", "Steps the focus to the previous target, e.g. for a shoulder button.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void confirm()", "Clicks the focused widget, exactly as a real mouse click would.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void back()", "Triggers the back action: Presses the last button of a shown message box, otherwise calls the reactOnBack closure.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void setBackAction(string backAction)", "Sets the mapped action for going back. Possible values: 'ACTION', 'ATTACK_2', 'INVENTORY', 'SELECT', 'START', 'NONE'.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "string getBackAction()", "Gets the mapped action for going back.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "string getFocusedGameObjectId()", "Gets the id of the game object the focused widget belongs to, or '0', if nothing is focused.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "int getFocusedSlotIndex()", "Gets the inventory slot index of the focused target, or -1, if the focused widget is no inventory slot.");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void reactOnFocusChanged(func closureFunction, string gameObjectId, int slotIndex)",
            "Sets whether to react if the focus moved to another widget. E.g. getMyGUIPadFocusComponent():reactOnFocusChanged(function(gameObjectId, slotIndex) ... end)");
        LuaScriptApi::getInstance()->addClassToCollection("MyGUIPadFocusComponent", "void reactOnBack(func closureFunction)",
            "Sets whether to react if the back action is pressed and no message box is shown, e.g. to leave a sub menu. E.g. getMyGUIPadFocusComponent():reactOnBack(function() ... end)");

        gameObjectClass.def("getMyGUIPadFocusComponent", &getMyGUIPadFocusComponentComponent);
        gameObjectClass.def("getMyGUIPadFocusComponentFromName", &getMyGUIPadFocusComponentComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "MyGUIPadFocusComponent getMyGUIPadFocusComponent()", "Gets the MyGUI pad focus component.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "MyGUIPadFocusComponent getMyGUIPadFocusComponentFromName(string name)", "Gets the MyGUI pad focus component by name.");

        gameObjectControllerClass.def("castMyGUIPadFocusComponent", &GameObjectController::cast<MyGUIPadFocusComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "MyGUIPadFocusComponent castMyGUIPadFocusComponent(MyGUIPadFocusComponent other)", "Casts for Lua auto completion.");
    }

}; // namespace end
