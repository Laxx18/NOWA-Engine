#include "NOWAPrecompiled.h"
#include "MyGUIControllerComponents.h"
#include "GameObjectController.h"
#include "LuaScriptComponent.h"
#include "MyGUIComponents.h"
#include "MyGUI_ControllerRepeatClick.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"
#include <chrono>
#include <unordered_map>
#include <vector>

namespace
{
    // -----------------------------------------------------------------------------------
    // File-local helper (no header change needed) shared by connect(), setActivated()
    // and setSourceId(). Searches this component's owning GameObject for the MyGUIComponent
    // whose id matches wantedId and returns its widget + component pointer.
    // -----------------------------------------------------------------------------------
    void resolveMyGUISourceWidget(NOWA::GameObjectPtr gameObjectPtr, unsigned long wantedId, MyGUI::Widget*& outWidget, NOWA::MyGUIComponent*& outComponent)
    {
        outWidget = nullptr;
        outComponent = nullptr;

        if (nullptr == gameObjectPtr)
        {
            return;
        }

        for (unsigned int i = 0; i < gameObjectPtr->getComponents()->size(); i++)
        {
            auto gameObjectCompPtr = NOWA::makeStrongPtr(gameObjectPtr->getComponentByIndex(i));
            if (nullptr == gameObjectCompPtr)
            {
                continue;
            }

            auto myGuiCompPtr = boost::dynamic_pointer_cast<NOWA::MyGUIComponent>(gameObjectCompPtr);
            if (nullptr != myGuiCompPtr && myGuiCompPtr->getId() == wantedId && nullptr != myGuiCompPtr->getWidget())
            {
                outWidget = myGuiCompPtr->getWidget();
                outComponent = myGuiCompPtr.get();
                return;
            }
        }
    }

    // -----------------------------------------------------------------------------------
    // Position animations, one per widget. Attention: Render thread only (every access runs inside a render command or a MyGUI callback).
    //
    // MyGUI allows just ONE ControllerPosition per widget: ControllerManager::addItem() deletes a running one of the same type, and
    // ControllerManager::removeItem(widget) kills every controller of the widget. Formerly each component did removeItem() + addItem() on
    // activation, so a hover controller (LeftController / RightController of the menu) cut off the slide-in of a button the mouse happened
    // to sit on, and deactivating snapped the widget back to where it was before. Now:
    //   - A running animation is never disturbed. A request for a busy widget is remembered (the newest one wins) and started as soon as
    //     the running one has finished.
    //   - setActivated(false) neither stops nor snaps anything. Only disconnect() cleans up.
    //   - The request is a snapshot (target, duration, function, MyGUI component), so a controller that is shared between widgets and gets
    //     a new SourceId / Coordinate in the meantime does not change an animation that is already waiting or running.
    // -----------------------------------------------------------------------------------
    struct PositionAnimationRequest
    {
        NOWA::MyGUIPositionControllerComponent* component = nullptr;
        NOWA::MyGUIComponent* myGuiComponent = nullptr;
        Ogre::Vector4 coordinate = Ogre::Vector4::ZERO;
        Ogre::String function;
        Ogre::Real durationSec = 0.5f;
    };

    struct PositionAnimation
    {
        PositionAnimationRequest running;
        MyGUI::ControllerItem* item = nullptr;
        std::chrono::steady_clock::time_point startTime;
        bool hasPending = false;
        PositionAnimationRequest pending;
    };

    std::unordered_map<MyGUI::Widget*, PositionAnimation> g_positionAnimations;
    // Widgets whose pending request is started at the begin of the next MyGUI frame, see onPositionAnimationFinished.
    std::vector<MyGUI::Widget*> g_positionStartsNextFrame;
    bool g_positionFrameStartSubscribed = false;

    void onPositionAnimationUpdate(MyGUI::Widget* widget, MyGUI::ControllerItem* controller);
    void onPositionAnimationFinished(MyGUI::Widget* widget, MyGUI::ControllerItem* controller);

    // Something else may have removed the MyGUI item (ControllerManager::removeItem(widget) kills every controller of the widget, e.g. a
    // fade controller on the same widget). Its finish callback then never comes, so an animation that is long overdue does not block anymore.
    bool isPositionAnimationRunning(const PositionAnimation& animation)
    {
        if (nullptr == animation.item)
        {
            return false;
        }

        const auto overdue = std::chrono::duration<float>(std::chrono::steady_clock::now() - animation.startTime).count();
        return overdue < animation.running.durationSec + 1.0f;
    }

    // The activated flag of a component goes back to false, as soon as nothing of it is running or waiting anymore.
    void updatePositionActivatedFlag(NOWA::MyGUIPositionControllerComponent* component)
    {
        if (nullptr == component)
        {
            return;
        }

        for (const auto& entry : g_positionAnimations)
        {
            if ((true == isPositionAnimationRunning(entry.second) && entry.second.running.component == component) || (true == entry.second.hasPending && entry.second.pending.component == component))
            {
                return;
            }
        }

        NOWA::Variant* activatedAttribute = component->getAttribute(NOWA::MyGUIControllerComponent::AttrActivated());
        if (nullptr != activatedAttribute)
        {
            activatedAttribute->setValue(false);
        }
    }

    void startPositionAnimation(MyGUI::Widget* widget, const PositionAnimationRequest& request)
    {
        MyGUI::ControllerItem* item = MyGUI::ControllerManager::getInstance().createItem(MyGUI::ControllerPosition::getClassTypeName());
        MyGUI::ControllerPosition* controller = item->castType<MyGUI::ControllerPosition>();

        controller->eventUpdateAction += MyGUI::newDelegate(onPositionAnimationUpdate);
        controller->eventPostAction += MyGUI::newDelegate(onPositionAnimationFinished);

        // MyGUI asserts a time > 0
        controller->setTime(request.durationSec > 0.0f ? request.durationSec : 0.01f);

        if ("Inertional" == request.function)
        {
            controller->setAction(MyGUI::newDelegate(MyGUI::action::inertionalMoveFunction));
        }
        else if ("Accelerated" == request.function)
        {
            controller->setAction(MyGUI::newDelegate(MyGUI::action::acceleratedMoveFunction<30>));
        }
        else if ("Slowed" == request.function)
        {
            controller->setAction(MyGUI::newDelegate(MyGUI::action::acceleratedMoveFunction<4>));
        }
        else
        {
            controller->setAction(MyGUI::newDelegate(MyGUI::action::jumpMoveFunction<5>));
        }

        Ogre::Vector4 tempCoordinate = request.coordinate;
        const MyGUI::FloatSize relWidgetSize = MyGUI::CoordConverter::convertToRelative(widget->getSize(), MyGUI::RenderManager::getInstance().getViewSize());

        if (tempCoordinate.z == 0.0f)
        {
            tempCoordinate.z = relWidgetSize.width;
        }
        if (tempCoordinate.w == 0.0f)
        {
            tempCoordinate.w = relWidgetSize.height;
        }

        const MyGUI::FloatCoord floatCoord(tempCoordinate.x, tempCoordinate.y, tempCoordinate.z, tempCoordinate.w);
        controller->setCoord(MyGUI::CoordConverter::convertFromRelative(floatCoord, MyGUI::RenderManager::getInstance().getViewSize()));

        PositionAnimation& animation = g_positionAnimations[widget];
        animation.running = request;
        animation.item = controller;
        animation.startTime = std::chrono::steady_clock::now();

        MyGUI::ControllerManager::getInstance().addItem(widget, controller);
    }

    void onPositionFrameStart(float timeSinceLastFrame)
    {
        // Attention: Removing the own delegate inside the call is fine, MyGUI only marks it and erases it in its loop.
        MyGUI::Gui::getInstance().eventFrameStart -= MyGUI::newDelegate(onPositionFrameStart);
        g_positionFrameStartSubscribed = false;

        std::vector<MyGUI::Widget*> widgets;
        widgets.swap(g_positionStartsNextFrame);

        for (MyGUI::Widget* widget : widgets)
        {
            auto it = g_positionAnimations.find(widget);
            if (it == g_positionAnimations.end() || false == it->second.hasPending || true == isPositionAnimationRunning(it->second))
            {
                continue;
            }

            const PositionAnimationRequest request = it->second.pending;
            it->second.hasPending = false;
            it->second.pending = PositionAnimationRequest();
            startPositionAnimation(widget, request);
        }
    }

    void onPositionAnimationUpdate(MyGUI::Widget* widget, MyGUI::ControllerItem* controller)
    {
        // Important, so that child widgets remain their transform during parent widget transform
        auto it = g_positionAnimations.find(widget);
        if (it != g_positionAnimations.end() && it->second.item == controller && nullptr != it->second.running.myGuiComponent)
        {
            it->second.running.myGuiComponent->refreshTransform();
        }
    }

    void onPositionAnimationFinished(MyGUI::Widget* widget, MyGUI::ControllerItem* controller)
    {
        auto it = g_positionAnimations.find(widget);
        if (it == g_positionAnimations.end() || it->second.item != controller)
        {
            return;
        }

        // MyGUI deletes the item itself after this callback
        NOWA::MyGUIPositionControllerComponent* finishedComponent = it->second.running.component;
        it->second.item = nullptr;
        it->second.running = PositionAnimationRequest();

        if (true == it->second.hasPending)
        {
            // Attention: Not started here. We are inside ControllerPosition::addTime() of the finishing item: addItem() for the same widget would
            // delete exactly that item (MyGUI replaces a controller of the same type in place), and ControllerManager would then throw the new one
            // away right after this callback. So it starts at the begin of the next MyGUI frame.
            g_positionStartsNextFrame.push_back(widget);
            if (false == g_positionFrameStartSubscribed)
            {
                g_positionFrameStartSubscribed = true;
                MyGUI::Gui::getInstance().eventFrameStart += MyGUI::newDelegate(onPositionFrameStart);
            }
        }
        else
        {
            g_positionAnimations.erase(it);
        }

        updatePositionActivatedFlag(finishedComponent);
    }

    // Everything of a component that is torn down: its running animations are removed, its waiting requests are dropped.
    void removePositionAnimationsOf(NOWA::MyGUIPositionControllerComponent* component)
    {
        for (auto it = g_positionAnimations.begin(); it != g_positionAnimations.end();)
        {
            if (true == it->second.hasPending && it->second.pending.component == component)
            {
                it->second.hasPending = false;
                it->second.pending = PositionAnimationRequest();
            }

            if (nullptr != it->second.item && it->second.running.component == component)
            {
                MyGUI::ControllerManager::getInstance().removeItem(it->first);
                it->second.item = nullptr;
                it->second.running = PositionAnimationRequest();
            }

            if (nullptr == it->second.item && false == it->second.hasPending)
            {
                it = g_positionAnimations.erase(it);
            }
            else
            {
                ++it;
            }
        }
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    MyGUIControllerComponent::MyGUIControllerComponent() :
        GameObjectComponent(),
        controllerItem(nullptr),
        sourceWidget(nullptr),
        sourceMyGUIComponent(nullptr),
        oldCoordinate(Ogre::Vector4::ZERO),
        isSimulating(false),
        activated(new Variant(MyGUIControllerComponent::AttrActivated(), true, this->attributes)),
        sourceId(new Variant(MyGUIControllerComponent::AttrSourceId(), static_cast<unsigned long>(0), this->attributes, true))
    {
    }

    MyGUIControllerComponent::~MyGUIControllerComponent()
    {
    }

    bool MyGUIControllerComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->setActivated(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SourceId")
        {
            this->sourceId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool MyGUIControllerComponent::postInit(void)
    {
        this->setActivated(this->activated->getBool());

        return true;
    }

    bool MyGUIControllerComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->isSimulating = true;

        if (nullptr != this->sourceWidget && nullptr != this->controllerItem)
        {
            // If the controller succeeded, it will be deleted internally!
            this->controllerItem = nullptr;

            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIControllerComponent::connect");
        }

        this->sourceWidget = nullptr;
        this->sourceMyGUIComponent = nullptr;
        resolveMyGUISourceWidget(this->gameObjectPtr, this->sourceId->getULong(), this->sourceWidget, this->sourceMyGUIComponent);

        //  no longer calls activateController() here. That call is Position-controller
        // geometry logic (save/restore oldCoordinate) and was previously invoked for EVERY
        // controller subtype. For Position it was redundant AND thread-unsafe (read
        // sourceWidget->getCoord() on the calling thread instead of the render thread) -
        // MyGUIPositionControllerComponent::onActivatedChanged() already (re-)captures
        // oldCoordinate correctly, on the render thread, every time an animation actually
        // starts. For every other subtype it never made sense at all.
        return true;
    }

    bool MyGUIControllerComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->isSimulating = false;

        //  no longer calls activateController(false) here - see connect() comment.
        // Unconditionally "restoring" oldCoordinate here corrupted the widgets of every
        // NON-Position controller (Alpha/ScrollingMessage/EdgeHide/RepeatClick): if such a
        // controller was only ever activated later via Lua (not already active at connect()),
        // oldCoordinate stayed at the constructor default Vector4::ZERO, so disconnecting
        // forced the widget's coord to (0,0,0,0) - i.e. moved and shrank it to nothing.
        // Position-specific restore now lives exclusively in
        // MyGUIPositionControllerComponent::disconnect(), where it belongs.
        this->sourceWidget = nullptr;
        this->sourceMyGUIComponent = nullptr;

        return true;
    }

    void MyGUIControllerComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        if (nullptr != this->sourceWidget)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIControllerComponent::onRemoveComponent");

            this->sourceWidget = nullptr;
            this->sourceMyGUIComponent = nullptr;
        }
    }

    void MyGUIControllerComponent::onOtherComponentRemoved(unsigned int index)
    {
        GameObjectComponent::onOtherComponentRemoved(index);

        auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(index));
        if (nullptr != gameObjectCompPtr)
        {
            auto myGuiCompPtr = boost::dynamic_pointer_cast<MyGUIComponent>(gameObjectCompPtr);
            if (nullptr != myGuiCompPtr)
            {
                if (this->sourceWidget == myGuiCompPtr->getWidget())
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                    {
                        MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIControllerComponent::onOtherComponentRemoved");

                    this->sourceWidget = nullptr;
                    this->sourceMyGUIComponent = nullptr;
                }
            }
        }
    }

    void MyGUIControllerComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (MyGUIControllerComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (MyGUIControllerComponent::AttrSourceId() == attribute->getName())
        {
            this->setSourceId(attribute->getULong());
        }
    }

    void MyGUIControllerComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "SourceId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sourceId->getULong())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIControllerComponent::getClassName(void) const
    {
        return "MyGUIControllerComponent";
    }

    Ogre::String MyGUIControllerComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void MyGUIControllerComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);

        if (nullptr == this->gameObjectPtr)
        {
            return;
        }

        // In editor mode (not simulating) only store the value - never run any controller
        // or render operations. connect() handles the real startup when simulation begins.
        if (false == this->isSimulating)
        {
            return;
        }

        // Fallback lazy resolution: connect() and setSourceId() now resolve sourceWidget
        // eagerly, so this should normally be a no-op - kept as a defensive guard only.
        if (nullptr == this->sourceWidget)
        {
            resolveMyGUISourceWidget(this->gameObjectPtr, this->sourceId->getULong(), this->sourceWidget, this->sourceMyGUIComponent);
        }

        // Notify subclass - only reached during simulation with a valid sourceWidget
        if (nullptr != this->sourceWidget)
        {
            this->onActivatedChanged(activated);
        }
    }

    void MyGUIControllerComponent::onActivatedChanged(bool activated)
    {
        // Base no-op: subclasses override to start/stop their specific MyGUI controller item
    }

    void MyGUIControllerComponent::activateController(bool bActivate)
    {
        if (nullptr != this->sourceWidget)
        {
            this->sourceMyGUIComponent->refreshTransform();

            if (true == bActivate)
            {
                // Store old coordinate, because widget will be moved
                this->oldCoordinate = Ogre::Vector4(static_cast<Ogre::Real>(this->sourceWidget->getCoord().left), static_cast<Ogre::Real>(this->sourceWidget->getCoord().top), static_cast<Ogre::Real>(this->sourceWidget->getCoord().width),
                    static_cast<Ogre::Real>(this->sourceWidget->getCoord().height));
            }
            else
            {
                MyGUI::IntCoord coord(static_cast<int>(this->oldCoordinate.x), static_cast<int>(this->oldCoordinate.y), static_cast<int>(this->oldCoordinate.z), static_cast<int>(this->oldCoordinate.w));

                if (this->sourceWidget->getCoord() != coord)
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                    {
                        // Set widget to old coordinate
                        this->sourceWidget->setCoord(static_cast<int>(this->oldCoordinate.x), static_cast<int>(this->oldCoordinate.y), static_cast<int>(this->oldCoordinate.z), static_cast<int>(this->oldCoordinate.w));

                        MyGUI::FloatCoord oldRelativeCoord =
                            MyGUI::CoordConverter::convertToRelative(MyGUI::IntCoord(this->oldCoordinate.x, this->oldCoordinate.y, this->oldCoordinate.z, this->oldCoordinate.w), MyGUI::RenderManager::getInstance().getViewSize());

                        // Set widget to old coordinate
                        this->sourceWidget->setRealPosition(oldRelativeCoord.left, oldRelativeCoord.top);
                        this->sourceWidget->setRealSize(oldRelativeCoord.width, oldRelativeCoord.height);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIControllerComponent::activateController");
                }
            }
        }
    }

    bool MyGUIControllerComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void MyGUIControllerComponent::setSourceId(unsigned long sourceId)
    {
        // Nothing to do if it did not actually change (Lua re-applies the same id often,
        // e.g. re-entering the same button) - avoids pointless re-resolves.
        if (this->sourceId->getULong() == sourceId)
        {
            return;
        }

        this->sourceId->setValue(sourceId);

        // Previously only the Variant was
        // updated here, while sourceWidget/sourceMyGUIComponent kept pointing at whatever
        // widget had been resolved before. Since LeftController/RightController are SHARED
        // between all menu buttons (SourceId="0" in Menu.scene, redirected per-button via
        // Lua on hover), the controller kept animating the PREVIOUS button's widget while
        // using the NEW button's target coordinate - "NewButton jumps to LoadButton's spot".
        // We now re-resolve the cached widget/component pointers immediately, so the very
        // next setActivated()/onActivatedChanged() call operates on the correct widget.
        if (nullptr == this->gameObjectPtr || false == this->isSimulating)
        {
            // Not simulating (e.g. editor mode) - just store the value, connect() will
            // resolve it once simulation actually starts.
            this->sourceWidget = nullptr;
            this->sourceMyGUIComponent = nullptr;
            return;
        }

        resolveMyGUISourceWidget(this->gameObjectPtr, sourceId, this->sourceWidget, this->sourceMyGUIComponent);
    }

    unsigned long MyGUIControllerComponent::getSourceId(void) const
    {
        return this->sourceId->getULong();
    }

    MyGUI::ControllerItem* MyGUIControllerComponent::getControllerItem(void) const
    {
        return this->controllerItem;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIPositionControllerComponent::MyGUIPositionControllerComponent() :
        MyGUIControllerComponent(),
        coordinate(new Variant(MyGUIPositionControllerComponent::AttrCoordinate(), {Ogre::Vector4(0.1f, 0.5f, 0.0f, 0.0f)}, this->attributes)),
        function(new Variant(MyGUIPositionControllerComponent::AttrFunction(), {"Inertional", "Accelerated", "Slowed", "Jump"}, this->attributes)),
        durationSec(new Variant(MyGUIPositionControllerComponent::AttrDurationSec(), Ogre::Real(0.5f), this->attributes))
    {
    }

    MyGUIPositionControllerComponent::~MyGUIPositionControllerComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIPositionControllerComponent] Destructor MyGUI position controller component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIPositionControllerComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Coordinate")
        {
            this->coordinate->setValue(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Function")
        {
            this->function->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Duration")
        {
            this->durationSec->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIPositionControllerComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool MyGUIPositionControllerComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIPositionControllerComponent] Init MyGUI position controller component for game object: " + this->gameObjectPtr->getName());

        return MyGUIControllerComponent::postInit();
    }

    bool MyGUIPositionControllerComponent::connect(void)
    {
        MyGUIControllerComponent::connect();

        // The MyGUI item is created per animation, see startPositionAnimation().
        // activated=true at connect time: start immediately. activated=false: Lua triggers later.
        if (true == this->activated->getBool() && nullptr != this->sourceWidget)
        {
            this->onActivatedChanged(true);
        }

        return true;
    }

    bool MyGUIPositionControllerComponent::disconnect(void)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            removePositionAnimationsOf(this);
            this->controllerItem = nullptr;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIPositionControllerComponent::disconnect");

        // Position restore is Position-controller-specific, so it lives here rather than in
        // the generic base class disconnect().
        this->activateController(false);

        // Call the base class disconnect exactly ONCE, and only after we're done using
        // sourceWidget - the base disconnect() clears it.
        return MyGUIControllerComponent::disconnect();
    }

    void MyGUIPositionControllerComponent::onActivatedChanged(bool activated)
    {
        // Attention: Deactivating neither stops a running animation nor snaps the widget back, see the registry at the top of this file.
        if (false == activated || nullptr == this->sourceWidget)
        {
            return;
        }

        // Snapshot on the logic thread: a shared controller may get a new SourceId / Coordinate before the animation actually starts.
        PositionAnimationRequest request;
        request.component = this;
        request.myGuiComponent = this->sourceMyGUIComponent;
        request.coordinate = this->coordinate->getVector4();
        request.function = this->function->getListSelectedValue();
        request.durationSec = this->durationSec->getReal();

        MyGUI::Widget* widget = this->sourceWidget;

        // Fire and forget: no reason to block the logic thread, the render commands keep their order.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, widget, request]()
        {
            auto it = g_positionAnimations.find(widget);
            if (it != g_positionAnimations.end() && true == isPositionAnimationRunning(it->second))
            {
                // Busy: do not disturb, start afterwards. The newest request wins.
                it->second.pending = request;
                it->second.hasPending = true;
                return;
            }

            if (it != g_positionAnimations.end())
            {
                // Overdue item that MyGUI has removed already (see isPositionAnimationRunning), or one that is waiting for the next frame
                it->second.item = nullptr;
                it->second.hasPending = false;
                it->second.pending = PositionAnimationRequest();
            }

            // For the restore in disconnect()
            this->oldCoordinate = Ogre::Vector4(static_cast<Ogre::Real>(widget->getCoord().left), static_cast<Ogre::Real>(widget->getCoord().top), static_cast<Ogre::Real>(widget->getCoord().width), static_cast<Ogre::Real>(widget->getCoord().height));

            startPositionAnimation(widget, request);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIPositionControllerComponent::onActivatedChanged");
    }

    void MyGUIPositionControllerComponent::controllerFinished(MyGUI::Widget* sender, MyGUI::ControllerItem* controller)
    {
        // Not used anymore, see onPositionAnimationFinished() at the top of this file.
    }

    void MyGUIPositionControllerComponent::onFrameUpdate(MyGUI::Widget* widget, MyGUI::ControllerItem* controller)
    {
        // Not used anymore, see onPositionAnimationUpdate() at the top of this file.
    }

    void MyGUIPositionControllerComponent::actualizeValue(Variant* attribute)
    {
        MyGUIControllerComponent::actualizeValue(attribute);

        if (MyGUIPositionControllerComponent::AttrCoordinate() == attribute->getName())
        {
            this->setCoordinate(attribute->getVector4());
        }
        else if (MyGUIPositionControllerComponent::AttrFunction() == attribute->getName())
        {
            this->setFunction(attribute->getListSelectedValue());
        }
        else if (MyGUIPositionControllerComponent::AttrDurationSec() == attribute->getName())
        {
            this->setDurationSec(attribute->getReal());
        }
    }

    void MyGUIPositionControllerComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Coordinate"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->coordinate->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Function"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->function->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Duration"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->durationSec->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIPositionControllerComponent::getClassName(void) const
    {
        return "MyGUIPositionControllerComponent";
    }

    Ogre::String MyGUIPositionControllerComponent::getParentClassName(void) const
    {
        return "MyGUIControllerComponent";
    }

    void MyGUIPositionControllerComponent::setCoordinate(const Ogre::Vector4& coordinate)
    {
        this->coordinate->setValue(coordinate);
    }

    Ogre::Vector4 MyGUIPositionControllerComponent::getCoordinate(void) const
    {
        return this->coordinate->getVector4();
    }

    void MyGUIPositionControllerComponent::setFunction(const Ogre::String& function)
    {
        this->function->setListSelectedValue(function);
    }

    Ogre::String MyGUIPositionControllerComponent::getFunction(void) const
    {
        return this->function->getListSelectedValue();
    }

    void MyGUIPositionControllerComponent::setDurationSec(Ogre::Real durationSec)
    {
        this->durationSec->setValue(durationSec);
    }

    Ogre::Real MyGUIPositionControllerComponent::getDurationSec(void) const
    {
        return this->durationSec->getReal();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIFadeAlphaControllerComponent::MyGUIFadeAlphaControllerComponent() :
        MyGUIControllerComponent(),
        oldAlpha(1.0f),
        alpha(new Variant(MyGUIFadeAlphaControllerComponent::AttrAlpha(), Ogre::Real(1.0f), this->attributes)),
        coefficient(new Variant(MyGUIFadeAlphaControllerComponent::AttrCoefficient(), Ogre::Real(1.0f), this->attributes))
    {
        this->alpha->setDescription("Sets the target alpha. If its desired to start with invisible widget and fade in, set alpha to 0.");
        this->coefficient->setDescription("Controlls the speed of the alpha changes. If its desired to start with invisible widget and fade in, set alpha to 0.");
    }

    MyGUIFadeAlphaControllerComponent::~MyGUIFadeAlphaControllerComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIFadeAlphaControllerComponent] Destructor MyGUI fade alpha controller component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIFadeAlphaControllerComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Alpha")
        {
            this->setAlpha(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Coefficient")
        {
            this->setCoefficient(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIFadeAlphaControllerComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool MyGUIFadeAlphaControllerComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIFadeAlphaControllerComponent] Init MyGUI fade alpha controller component for game object: " + this->gameObjectPtr->getName());

        return MyGUIControllerComponent::postInit();
    }

    bool MyGUIFadeAlphaControllerComponent::connect(void)
    {
        MyGUIControllerComponent::connect();

        if (nullptr == this->controllerItem)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                MyGUI::ControllerItem* item = MyGUI::ControllerManager::getInstance().createItem(MyGUI::ControllerFadeAlpha::getClassTypeName());
                this->controllerItem = item->castType<MyGUI::ControllerFadeAlpha>();

                this->controllerItem->eventPostAction += MyGUI::newDelegate(this, &MyGUIFadeAlphaControllerComponent::controllerFinished);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIFadeAlphaControllerComponent::connect");
        }

        if (nullptr != this->sourceWidget)
        {
            if (true == this->activated->getBool())
            {
                // Start immediately
                this->onActivatedChanged(true);
            }
            else
            {
                // activated=false at connect: source widget must start fully invisible.
                // Store original alpha so disconnect can restore it, then set alpha=0.
                NOWA::GraphicsModule::RenderCommand cmd = [this]()
                {
                    this->oldAlpha = this->sourceWidget->getAlpha();
                    this->sourceWidget->setAlpha(0.0f);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIFadeAlphaControllerComponent::connect_hide");
            }
        }

        return true;
    }

    bool MyGUIFadeAlphaControllerComponent::disconnect(void)
    {
        // Subclass-specific cleanup now runs FIRST, while sourceWidget/controllerItem
        // are still valid. MyGUIControllerComponent::disconnect() (called once, at the very
        // end) now clears both, and it used to be called a second time here too (duplicate
        // GameObjectComponent bookkeeping) - both issues fixed.
        if (nullptr != this->controllerItem)
        {
            // If the controller succeeded, it will be deleted internally!
            this->controllerItem = nullptr;
        }

        if (nullptr != this->sourceWidget)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
                // Restore original alpha
                this->sourceWidget->setAlpha(this->oldAlpha);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIFadeAlphaControllerComponent::disconnect");
        }

        return MyGUIControllerComponent::disconnect();
    }

    void MyGUIFadeAlphaControllerComponent::controllerFinished(MyGUI::Widget* sender, MyGUI::ControllerItem* controller)
    {
        // MyGUI deleted the item internally — null our pointer
        this->controllerItem = nullptr;

        // Always reset so Lua can re-trigger: setAlpha(X); setActivated(true)
        this->activated->setValue(false);

        // If we faded OUT (target alpha == 0): also deactivate the source widget
        // so it does not receive mouse events while invisible.
        // If we faded IN (target alpha > 0): leave the source widget active.
        if (nullptr != this->sourceMyGUIComponent && this->alpha->getReal() < 0.01f)
        {
            this->sourceMyGUIComponent->setActivated(false);
        }
    }

    void MyGUIFadeAlphaControllerComponent::onActivatedChanged(bool activated)
    {
        if (nullptr == this->sourceWidget)
        {
            return;
        }

        if (true == activated)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                // Everything touching controllerItem and MyGUI happens
                // exclusively here — no logic-thread races possible.
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
                this->controllerItem = nullptr; // safe: we're on render thread

                MyGUI::ControllerItem* item = MyGUI::ControllerManager::getInstance().createItem(MyGUI::ControllerFadeAlpha::getClassTypeName());
                this->controllerItem = item->castType<MyGUI::ControllerFadeAlpha>();
                this->controllerItem->eventPostAction += MyGUI::newDelegate(this, &MyGUIFadeAlphaControllerComponent::controllerFinished);

                if (nullptr != this->sourceMyGUIComponent)
                {
                    this->sourceMyGUIComponent->setActivated(true);
                }

                this->oldAlpha = this->sourceWidget->getAlpha();

                Ogre::Real targetAlpha = this->alpha->getReal();
                Ogre::Real currentAlpha = this->sourceWidget->getAlpha();

                if (currentAlpha == targetAlpha)
                {
                    this->sourceWidget->setAlpha((targetAlpha == 1.0f) ? 0.0f : 1.0f);
                }

                this->controllerItem->castType<MyGUI::ControllerFadeAlpha>()->setAlpha(targetAlpha);
                this->controllerItem->castType<MyGUI::ControllerFadeAlpha>()->setCoef(this->coefficient->getReal());

                MyGUI::ControllerManager::getInstance().addItem(this->sourceWidget, this->controllerItem);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIFadeAlphaControllerComponent::onActivatedChanged_start");
        }
        else
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
                this->controllerItem = nullptr;
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIFadeAlphaControllerComponent::onActivatedChanged_cancel");
        }
    }

    void MyGUIFadeAlphaControllerComponent::actualizeValue(Variant* attribute)
    {
        MyGUIControllerComponent::actualizeValue(attribute);

        if (MyGUIFadeAlphaControllerComponent::AttrAlpha() == attribute->getName())
        {
            this->setAlpha(attribute->getReal());
        }
        else if (MyGUIFadeAlphaControllerComponent::AttrCoefficient() == attribute->getName())
        {
            this->setCoefficient(attribute->getReal());
        }
    }

    void MyGUIFadeAlphaControllerComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Alpha"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->alpha->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Coefficient"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->coefficient->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIFadeAlphaControllerComponent::getClassName(void) const
    {
        return "MyGUIFadeAlphaControllerComponent";
    }

    Ogre::String MyGUIFadeAlphaControllerComponent::getParentClassName(void) const
    {
        return "MyGUIControllerComponent";
    }

    void MyGUIFadeAlphaControllerComponent::setAlpha(Ogre::Real alpha)
    {
        this->alpha->setValue(alpha);
    }

    Ogre::Real MyGUIFadeAlphaControllerComponent::getAlpha(void) const
    {
        return this->alpha->getReal();
    }

    void MyGUIFadeAlphaControllerComponent::setCoefficient(Ogre::Real coefficient)
    {
        if (coefficient <= 0.0f)
        {
            coefficient = 0.01f;
        }
        this->coefficient->setValue(coefficient);
    }

    Ogre::Real MyGUIFadeAlphaControllerComponent::getCoefficient(void) const
    {
        return this->coefficient->getReal();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIScrollingMessageControllerComponent::MyGUIScrollingMessageControllerComponent() :
        MyGUIControllerComponent(),
        timeToGo(0.0f),
        justAdded(false),
        editBoxes({nullptr, nullptr}),
        messageCount(new Variant(MyGUIScrollingMessageControllerComponent::AttrMessageCount(), static_cast<unsigned int>(0), this->attributes)),
        durationSec(new Variant(MyGUIScrollingMessageControllerComponent::AttrDurationSec(), Ogre::Real(0.5f), this->attributes))
    {
        this->messageCount->addUserData(GameObject::AttrActionNeedRefresh());
    }

    MyGUIScrollingMessageControllerComponent::~MyGUIScrollingMessageControllerComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIScrollingMessageControllerComponent] Destructor MyGUI scrolling message controller component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIScrollingMessageControllerComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MessageCount")
        {
            this->messageCount->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        if (this->messages.size() < this->messageCount->getUInt())
        {
            this->messages.resize(this->messageCount->getUInt());
            this->editBoxes.resize(this->messageCount->getUInt(), nullptr);
        }

        for (size_t i = 0; i < this->messages.size(); i++)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Message" + Ogre::StringConverter::toString(i))
            {
                if (nullptr == this->messages[i])
                {
                    this->messages[i] = new Variant(MyGUIScrollingMessageControllerComponent::AttrMessage() + Ogre::StringConverter::toString(i), XMLConverter::getAttrib(propertyElement, "data"), this->attributes);
                }
                else
                {
                    this->messages[i]->setValue(XMLConverter::getAttrib(propertyElement, "data"));
                }
                propertyElement = propertyElement->next_sibling("property");
                this->messages[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Duration")
        {
            this->durationSec->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIScrollingMessageControllerComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool MyGUIScrollingMessageControllerComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIScrollingMessageControllerComponent] Init MyGUI scrolling message controller component for game object: " + this->gameObjectPtr->getName());

        return MyGUIControllerComponent::postInit();
    }

    bool MyGUIScrollingMessageControllerComponent::connect(void)
    {
        MyGUIControllerComponent::connect();

        // Start immediately if already activated; Lua triggers later via setActivated(true) otherwise
        if (true == this->activated->getBool() && nullptr != this->sourceWidget)
        {
            this->onActivatedChanged(true);
        }

        return true;
    }

    void MyGUIScrollingMessageControllerComponent::onActivatedChanged(bool activated)
    {
        if (nullptr == this->sourceWidget)
        {
            return;
        }

        if (true == activated)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                // Guard: source widget must be an EditBox — checked on render thread
                // where the widget is valid to touch
                if (nullptr == this->sourceWidget->castType<MyGUI::EditBox>(false))
                {
                    return;
                }

                for (size_t i = 0; i < this->messages.size(); i++)
                {
                    // Destroy any leftover edit box from a previous run
                    if (nullptr != this->editBoxes[i])
                    {
                        MyGUI::Gui::getInstancePtr()->destroyWidget(this->editBoxes[i]);
                        this->editBoxes[i] = nullptr;
                    }

                    MyGUI::FloatCoord coord = MyGUI::CoordConverter::convertToRelative(this->sourceWidget->getCoord(), this->sourceWidget->getParentSize());

                    this->editBoxes[i] =
                        MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::EditBox>("EditBoxEmpty", coord.left, coord.top + 0.1f * i, coord.width, coord.height, this->sourceWidget->getAlign(), this->sourceWidget->getLayer()->getName());

                    this->editBoxes[i]->setColour(MyGUI::Colour(this->sourceMyGUIComponent->getColor().x, this->sourceMyGUIComponent->getColor().y, this->sourceMyGUIComponent->getColor().z, this->sourceMyGUIComponent->getColor().w));
                    this->editBoxes[i]->setAlpha(this->sourceMyGUIComponent->getColor().w);

                    MyGUITextComponent* myGuiTextComponent = static_cast<MyGUITextComponent*>(this->sourceMyGUIComponent);

                    this->editBoxes[i]->setTextColour(MyGUI::Colour(myGuiTextComponent->getTextColor().x, myGuiTextComponent->getTextColor().y, myGuiTextComponent->getTextColor().z, myGuiTextComponent->getTextColor().w));
                    this->editBoxes[i]->setFontHeight(myGuiTextComponent->getFontHeight());
                    this->editBoxes[i]->setTextAlign(myGuiTextComponent->mapStringToAlign(myGuiTextComponent->getAlign()));
                    this->editBoxes[i]->setOnlyText(this->messages[i]->getString());
                }

                this->sourceWidget->setVisible(false);

                // justAdded is only ever read/written from render-thread closures
                // and the tracked closure update, so setting it here is safe
                this->justAdded = true;
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIScrollingMessageControllerComponent::onActivatedChanged_start");

            // Reset the scroll timer — pure logic-thread state, safe to call after
            // the render command has fully completed
            this->setDurationSec(this->durationSec->getReal());
        }
        else
        {
            // Stop the tracked render closure first — removes the per-frame scroll update
            Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
            NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

            // Reset logic-thread state before the render command runs so that
            // any in-flight tracked closure that still fires sees a clean state
            this->timeToGo = 0.0f;
            this->justAdded = false;

            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                if (nullptr != this->sourceWidget)
                {
                    this->sourceWidget->setVisible(true);
                }

                for (size_t i = 0; i < this->messages.size(); i++)
                {
                    if (nullptr != this->editBoxes[i])
                    {
                        MyGUI::Gui::getInstancePtr()->destroyWidget(this->editBoxes[i]);
                        this->editBoxes[i] = nullptr;
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIScrollingMessageControllerComponent::onActivatedChanged_stop");
        }
    }

    bool MyGUIScrollingMessageControllerComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        if (nullptr != this->controllerItem)
        {
            // If the controller succeeded, it will be deleted internally!
            this->controllerItem = nullptr;
        }

        this->timeToGo = 0.0f;
        this->justAdded = false;
        if (nullptr != this->sourceWidget)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->sourceWidget->setVisible(true);

                for (size_t i = 0; i < this->messages.size(); i++)
                {
                    // If the controller succeeded, it will be deleted internally!
                    if (nullptr != this->editBoxes[i])
                    {
                        MyGUI::Gui::getInstancePtr()->destroyWidget(this->editBoxes[i]);
                        this->editBoxes[i] = nullptr;
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIScrollingMessageControllerComponent::disconnect");
        }

        return MyGUIControllerComponent::disconnect();
    }

    void MyGUIScrollingMessageControllerComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == notSimulating)
        {
            if (true == this->justAdded)
            {
                auto closureFunction = [this](Ogre::Real renderDt)
                {
                    this->timeToGo -= renderDt;
                    /*	if (this->timeToGo <= 1.0f)
                            this->editBoxes[0]->setVisible(true);*/
                    if (this->timeToGo < 1e-3f)
                    {
                        this->timeToGo = 0.0f;
                        this->justAdded = false;
                        // Reset so Lua can re-trigger via setActivated(true)
                        this->activated->setValue(false);
                    }

                    // Scroll the textbox by this much..
                    Ogre::Real progress = (this->durationSec->getReal() - this->timeToGo) / this->durationSec->getReal();

                    for (unsigned int i = 0; i < this->messageCount->getUInt(); i++)
                    {
                        MyGUI::FloatCoord relativeCoord = MyGUI::CoordConverter::convertToRelative(this->editBoxes[i]->getCoord(), this->editBoxes[i]->getParentSize());

                        Ogre::Real x = relativeCoord.left;
                        Ogre::Real y = relativeCoord.top + 0.1f * progress;

                        MyGUI::IntPoint absolutePoint = MyGUI::CoordConverter::convertFromRelative(MyGUI::FloatPoint(x, y), this->editBoxes[i]->getParentSize());

                        this->editBoxes[i]->setPosition(absolutePoint.left, absolutePoint.top);
                        this->editBoxes[i]->setColour(MyGUI::Colour(this->editBoxes[i]->getTextColour().red, this->editBoxes[i]->getTextColour().green, this->editBoxes[i]->getTextColour().blue, 1.0f - progress /* / 4*/));
                        this->editBoxes[i]->setAlpha(1.0f - progress /* / 4*/);
                    }
                };
                Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
            }
        }
        /*
        if (mJustAdded) {
            mTimeToGo -= time;
            if (mTimeToGo <= 1.0)
                mTextBox[0]->show();
            if (mTimeToGo < 1e-3) {
                mTimeToGo = 0.0;
                mJustAdded = false;
            }
            // scroll the textbox by this much..
            Real progress = (1.5-mTimeToGo)/1.5;
            Real y = POSITION_TOP_Y+SPACING*progress;
            mTextBox[1]->setPosition(POSITION_TOP_X, y);
            mTextBox[1]->setColour(ColourValue(1,1,1,1.0-progress/4));
            mTextBox[2]->setPosition(POSITION_TOP_X, y+SPACING);
            mTextBox[2]->setColour(ColourValue(1,1,1,1.0-progress*progress));
        }
        */
    }

    void MyGUIScrollingMessageControllerComponent::onRemoveComponent(void)
    {
        MyGUIControllerComponent::onRemoveComponent();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            for (size_t i = 0; i < this->messages.size(); i++)
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->editBoxes[i]);
                if (nullptr != this->editBoxes[i])
                {
                    MyGUI::Gui::getInstancePtr()->destroyWidget(this->editBoxes[i]);
                    this->editBoxes[i] = nullptr;
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIScrollingMessageControllerComponent::onRemoveComponent");
    }

    void MyGUIScrollingMessageControllerComponent::onOtherComponentRemoved(unsigned int index)
    {
        MyGUIControllerComponent::onOtherComponentRemoved(index);

        auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(index));
        if (nullptr != gameObjectCompPtr)
        {
            auto myGuiCompPtr = boost::dynamic_pointer_cast<MyGUIComponent>(gameObjectCompPtr);
            if (nullptr != myGuiCompPtr)
            {
                if (this->sourceWidget == myGuiCompPtr->getWidget())
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                    {
                        for (size_t i = 0; i < this->messages.size(); i++)
                        {
                            MyGUI::ControllerManager::getInstance().removeItem(this->editBoxes[i]);
                            MyGUI::Gui::getInstancePtr()->destroyWidget(this->editBoxes[i]);
                            this->editBoxes[i] = nullptr;
                        }
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIScrollingMessageControllerComponent::onOtherComponentRemoved");
                }
            }
        }
    }

    void MyGUIScrollingMessageControllerComponent::actualizeValue(Variant* attribute)
    {
        MyGUIControllerComponent::actualizeValue(attribute);

        if (MyGUIScrollingMessageControllerComponent::AttrMessageCount() == attribute->getName())
        {
            this->setMessageCount(attribute->getUInt());
        }
        else if (MyGUIScrollingMessageControllerComponent::AttrDurationSec() == attribute->getName())
        {
            this->setDurationSec(attribute->getReal());
        }
        else
        {
            for (unsigned int i = 0; i < static_cast<unsigned int>(this->messages.size()); i++)
            {
                if (MyGUIScrollingMessageControllerComponent::AttrMessage() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->setMessage(i, attribute->getString());
                }
            }
        }
    }

    void MyGUIScrollingMessageControllerComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MessageCount"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->messageCount->getUInt())));
        propertiesXML->append_node(propertyXML);

        for (size_t i = 0; i < this->messages.size(); i++)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "Message" + Ogre::StringConverter::toString(i))));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->messages[i]->getString())));
            propertiesXML->append_node(propertyXML);
        }

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Duration"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->durationSec->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIScrollingMessageControllerComponent::getClassName(void) const
    {
        return "MyGUIScrollingMessageControllerComponent";
    }

    Ogre::String MyGUIScrollingMessageControllerComponent::getParentClassName(void) const
    {
        return "MyGUIControllerComponent";
    }

    void MyGUIScrollingMessageControllerComponent::setMessageCount(unsigned int messageCount)
    {
        size_t oldSize = this->messages.size();
        this->messageCount->setValue(messageCount);

        if (messageCount > oldSize)
        {
            // Resize the array to new count
            this->messages.resize(messageCount);
            this->editBoxes.resize(messageCount, nullptr);

            for (size_t i = oldSize; i < messageCount; i++)
            {
                this->messages[i] = new Variant(MyGUIScrollingMessageControllerComponent::AttrMessage() + Ogre::StringConverter::toString(i), "My message " + Ogre::StringConverter::toString(i), this->attributes);
                this->messages[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }
        else if (messageCount < oldSize)
        {
            this->eraseVariants(this->messages, messageCount);

            NOWA::GraphicsModule::RenderCommand renderCommand = [this, messageCount]()
            {
                for (auto it = this->editBoxes.begin() + messageCount; it != this->editBoxes.end();)
                {
                    MyGUI::ControllerManager::getInstance().removeItem(*it);
                    MyGUI::Gui::getInstancePtr()->destroyWidget(*it);
                    it = this->editBoxes.erase(it);
                    *it = nullptr;
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIScrollingMessageControllerComponent::setMessageCount");
        }
    }

    unsigned int MyGUIScrollingMessageControllerComponent::getMessageCount(void) const
    {
        return this->messageCount->getUInt();
    }

    void MyGUIScrollingMessageControllerComponent::setMessage(unsigned int index, const Ogre::String& message)
    {
        if (index >= this->messages.size())
        {
            index = static_cast<unsigned int>(this->messages.size()) - 1;
        }
        this->messages[index]->setValue(message);
    }

    Ogre::String MyGUIScrollingMessageControllerComponent::getMessage(unsigned int index) const
    {
        if (index >= this->messages.size())
        {
            return "";
        }
        return this->messages[index]->getString();
    }

    void MyGUIScrollingMessageControllerComponent::setDurationSec(Ogre::Real durationSec)
    {
        this->durationSec->setValue(durationSec);
        this->timeToGo = durationSec;
    }

    Ogre::Real MyGUIScrollingMessageControllerComponent::getDurationSec(void) const
    {
        return this->durationSec->getReal();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIEdgeHideControllerComponent::MyGUIEdgeHideControllerComponent() :
        MyGUIControllerComponent(),
        time(new Variant(MyGUIEdgeHideControllerComponent::AttrTime(), Ogre::Real(1.0f), this->attributes)),
        remainPixels(new Variant(MyGUIEdgeHideControllerComponent::AttrRemainPixels(), Ogre::Real(0.0f), this->attributes)),
        shadowSize(new Variant(MyGUIEdgeHideControllerComponent::AttrShadowSize(), Ogre::Real(0.0f), this->attributes))
    {
    }

    MyGUIEdgeHideControllerComponent::~MyGUIEdgeHideControllerComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIEdgeHideControllerComponent] Destructor MyGUI hide edge controller component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIEdgeHideControllerComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Time")
        {
            this->time->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RemainPixels")
        {
            this->remainPixels->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShadowSize")
        {
            this->remainPixels->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIEdgeHideControllerComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool MyGUIEdgeHideControllerComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIEdgeHideControllerComponent] Init MyGUI hide edge controller component for game object: " + this->gameObjectPtr->getName());

        return MyGUIControllerComponent::postInit();
    }

    bool MyGUIEdgeHideControllerComponent::connect(void)
    {
        MyGUIControllerComponent::connect();

        if (nullptr == this->controllerItem)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                MyGUI::ControllerItem* item = MyGUI::ControllerManager::getInstance().createItem(MyGUI::ControllerEdgeHide::getClassTypeName());
                this->controllerItem = item->castType<MyGUI::ControllerEdgeHide>();

                this->controllerItem->eventPostAction += MyGUI::newDelegate(this, &MyGUIEdgeHideControllerComponent::controllerFinished);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIEdgeHideControllerComponent::connect");
        }

        // Start immediately if already activated; Lua triggers later via setActivated(true) otherwise
        if (true == this->activated->getBool() && nullptr != this->sourceWidget)
        {
            this->onActivatedChanged(true);
        }

        return true;
    }

    bool MyGUIEdgeHideControllerComponent::disconnect(void)
    {
        // Widget cleanup now runs BEFORE the (single) base disconnect() call - with
        // the base-class fix, that call nulls sourceWidget immediately, so the block below
        // would otherwise never execute. Also removed the duplicate base disconnect() call.
        if (nullptr != this->controllerItem)
        {
            // If the controller succeeded, it will be deleted internally!
            this->controllerItem = nullptr;
        }
        if (nullptr != this->sourceWidget)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIEdgeHideControllerComponent::disconnect");
        }

        return MyGUIControllerComponent::disconnect();
    }

    void MyGUIEdgeHideControllerComponent::controllerFinished(MyGUI::Widget* sender, MyGUI::ControllerItem* controller)
    {
        // MyGUI deleted the item internally — null our pointer
        this->controllerItem = nullptr;
        // Reset so Lua can re-trigger via setActivated(true)
        this->activated->setValue(false);
    }

    void MyGUIEdgeHideControllerComponent::onActivatedChanged(bool activated)
    {
        if (nullptr == this->sourceWidget)
        {
            return;
        }

        if (true == activated)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                // Always remove first — safe no-op if not currently added,
                // and prevents double-adding if Lua calls setActivated(true) twice
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
                this->controllerItem = nullptr;

                MyGUI::ControllerItem* item = MyGUI::ControllerManager::getInstance().createItem(MyGUI::ControllerEdgeHide::getClassTypeName());
                this->controllerItem = item->castType<MyGUI::ControllerEdgeHide>();
                this->controllerItem->eventPostAction += MyGUI::newDelegate(this, &MyGUIEdgeHideControllerComponent::controllerFinished);

                this->controllerItem->castType<MyGUI::ControllerEdgeHide>()->setTime(this->time->getReal());
                this->controllerItem->castType<MyGUI::ControllerEdgeHide>()->setRemainPixels(this->remainPixels->getUInt());
                this->controllerItem->castType<MyGUI::ControllerEdgeHide>()->setShadowSize(this->shadowSize->getUInt());

                MyGUI::ControllerManager::getInstance().addItem(this->sourceWidget, this->controllerItem);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIEdgeHideControllerComponent::onActivatedChanged_start");
        }
        else
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
                this->controllerItem = nullptr;
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIEdgeHideControllerComponent::onActivatedChanged_stop");
        }
    }

    void MyGUIEdgeHideControllerComponent::actualizeValue(Variant* attribute)
    {
        MyGUIControllerComponent::actualizeValue(attribute);

        if (MyGUIEdgeHideControllerComponent::AttrTime() == attribute->getName())
        {
            this->setTimeSec(attribute->getReal());
        }
        else if (MyGUIEdgeHideControllerComponent::AttrRemainPixels() == attribute->getName())
        {
            this->setRemainPixels(attribute->getUInt());
        }
        else if (MyGUIEdgeHideControllerComponent::AttrShadowSize() == attribute->getName())
        {
            this->setShadowSize(attribute->getUInt());
        }
    }

    void MyGUIEdgeHideControllerComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Time"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->time->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RemainPixels"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->remainPixels->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShadowSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->shadowSize->getUInt())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIEdgeHideControllerComponent::getClassName(void) const
    {
        return "MyGUIEdgeHideControllerComponent";
    }

    Ogre::String MyGUIEdgeHideControllerComponent::getParentClassName(void) const
    {
        return "MyGUIControllerComponent";
    }

    void MyGUIEdgeHideControllerComponent::setTimeSec(Ogre::Real time)
    {
        this->time->setValue(time);
    }

    Ogre::Real MyGUIEdgeHideControllerComponent::getTimeSec(void) const
    {
        return this->time->getReal();
    }

    void MyGUIEdgeHideControllerComponent::setRemainPixels(unsigned int remainPixels)
    {
        this->remainPixels->setValue(remainPixels);
    }

    unsigned int MyGUIEdgeHideControllerComponent::getRemainPixels(void) const
    {
        return this->remainPixels->getUInt();
    }

    void MyGUIEdgeHideControllerComponent::setShadowSize(unsigned int shadowSize)
    {
        this->shadowSize->setValue(shadowSize);
    }

    unsigned int MyGUIEdgeHideControllerComponent::getShadowSize(void) const
    {
        return this->shadowSize->getUInt();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIRepeatClickControllerComponent::MyGUIRepeatClickControllerComponent() :
        MyGUIControllerComponent(),
        timeLeft(new Variant(MyGUIRepeatClickControllerComponent::AttrTimeLeft(), Ogre::Real(0.5f), this->attributes)),
        step(new Variant(MyGUIRepeatClickControllerComponent::AttrStep(), Ogre::Real(0.1f), this->attributes))
    {
    }

    MyGUIRepeatClickControllerComponent::~MyGUIRepeatClickControllerComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIRepeatClickControllerComponent] Destructor MyGUI repeat click controller component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIRepeatClickControllerComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIControllerComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TimeLeft")
        {
            this->timeLeft->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Step")
        {
            this->step->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIRepeatClickControllerComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool MyGUIRepeatClickControllerComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIRepeatClickControllerComponent] Init MyGUI repeat click controller component for game object: " + this->gameObjectPtr->getName());

        return MyGUIControllerComponent::postInit();
    }

    bool MyGUIRepeatClickControllerComponent::connect(void)
    {
        MyGUIControllerComponent::connect();

        if (nullptr == this->controllerItem)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                MyGUI::ControllerItem* item = MyGUI::ControllerManager::getInstance().createItem(MyGUI::ControllerRepeatClick::getClassTypeName());
                this->controllerItem = item->castType<MyGUI::ControllerRepeatClick>();

                this->controllerItem->eventPostAction += MyGUI::newDelegate(this, &MyGUIRepeatClickControllerComponent::controllerFinished);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIRepeatClickControllerComponent::connect");
        }

        // Start immediately if already activated; Lua triggers later via setActivated(true) otherwise
        if (true == this->activated->getBool() && nullptr != this->sourceWidget)
        {
            this->onActivatedChanged(true);
        }

        return true;
    }

    bool MyGUIRepeatClickControllerComponent::disconnect(void)
    {
        // Same reordering/double-base-disconnect issue as the other controllers.
        // Also fixed a pre-existing typo: the controllerItem-null check tested
        // "this->sourceWidget" instead of "this->controllerItem".
        if (nullptr != this->controllerItem)
        {
            // If the controller succeeded, it will be deleted internally!
            this->controllerItem = nullptr;
        }
        if (nullptr != this->sourceWidget)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIRepeatClickControllerComponent::disconnect");
        }

        return MyGUIControllerComponent::disconnect();
    }

    void MyGUIRepeatClickControllerComponent::controllerFinished(MyGUI::Widget* sender, MyGUI::ControllerItem* controller)
    {
        // RepeatClick::eventPostAction fires on EVERY repeat click (it is a continuous controller).
        // Do NOT deactivate here — the controller keeps running until setActivated(false) is called.
    }

    void MyGUIRepeatClickControllerComponent::onActivatedChanged(bool activated)
    {
        if (nullptr == this->sourceWidget)
        {
            return;
        }

        if (true == activated)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                if (nullptr == this->controllerItem)
                {
                    MyGUI::ControllerItem* item = MyGUI::ControllerManager::getInstance().createItem(MyGUI::ControllerRepeatClick::getClassTypeName());
                    this->controllerItem = item->castType<MyGUI::ControllerRepeatClick>();
                    this->controllerItem->eventPostAction += MyGUI::newDelegate(this, &MyGUIRepeatClickControllerComponent::controllerFinished);
                }

                MyGUI::ControllerManager::getInstance().addItem(this->sourceWidget, this->controllerItem);
                this->controllerItem->castType<MyGUI::ControllerRepeatClick>()->setRepeat(this->timeLeft->getReal(), this->step->getReal());
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIRepeatClickControllerComponent::onActivatedChanged_start");
        }
        else
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                MyGUI::ControllerManager::getInstance().removeItem(this->sourceWidget);
                this->controllerItem = nullptr;
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIRepeatClickControllerComponent::onActivatedChanged_stop");
        }
    }

    void MyGUIRepeatClickControllerComponent::actualizeValue(Variant* attribute)
    {
        MyGUIControllerComponent::actualizeValue(attribute);

        if (MyGUIRepeatClickControllerComponent::AttrTimeLeft() == attribute->getName())
        {
            this->setTimeLeftSec(attribute->getReal());
        }
        else if (MyGUIRepeatClickControllerComponent::AttrStep() == attribute->getName())
        {
            this->setStep(attribute->getReal());
        }
    }

    void MyGUIRepeatClickControllerComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIControllerComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TimeLeft"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->timeLeft->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Step"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->step->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIRepeatClickControllerComponent::getClassName(void) const
    {
        return "MyGUIRepeatClickControllerComponent";
    }

    Ogre::String MyGUIRepeatClickControllerComponent::getParentClassName(void) const
    {
        return "MyGUIControllerComponent";
    }

    void MyGUIRepeatClickControllerComponent::setTimeLeftSec(Ogre::Real timeLeft)
    {
        this->timeLeft->setValue(timeLeft);
    }

    Ogre::Real MyGUIRepeatClickControllerComponent::getTimeLeftSec(void) const
    {
        return this->timeLeft->getReal();
    }

    void MyGUIRepeatClickControllerComponent::setStep(Ogre::Real step)
    {
        this->step->setValue(step);
    }

    Ogre::Real MyGUIRepeatClickControllerComponent::getStep(void) const
    {
        return this->step->getReal();
    }

}; // namespace end