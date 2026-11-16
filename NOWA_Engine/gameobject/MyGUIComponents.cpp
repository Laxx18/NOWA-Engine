#include "NOWAPrecompiled.h"
#include "MyGUIComponents.h"
#include "CameraComponent.h"
#include "LuaScriptComponent.h"
#include "MyGUI_LayerManager.h"
#include "MyGUI_ResourceTrueTypeFont.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "main/InputDeviceCore.h"
#include "modules/LuaScriptApi.h"
#include "modules/TranslationModule.h"
#include "utilities/MathHelper.h"
#include "utilities/MyGUIUtilities.h"
#include "utilities/XMLConverter.h"

// Attention: When defined, setRealPosition, setRealSize and refreshTransform do NOT wait for the render thread anymore (enqueue instead of enqueueAndWait).
// The render queue is FIFO, so the order of all widget changes stays the same. Each wait cost about one render frame, during scene loading that summed up to
// about 0.2 seconds (around 30 calls). The stored position/size (getRealPosition, getRealSize) is set immediately on the logic thread as before.
// Only code, which reads the MyGUI widget coordinates directly after setting them on the logic thread, could see the old values for one frame.
// Comment out to get the old blocking behavior back.
#define NOWA_MYGUI_ASYNC_TRANSFORM

namespace
{
    void enqueueMyGUITransformCommand(NOWA::GraphicsModule::RenderCommand&& renderCommand, const char* commandName)
    {
#ifdef NOWA_MYGUI_ASYNC_TRANSFORM
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), commandName);
#else
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), commandName);
#endif
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        // Calls the function for each item line of the list box. Attention: Must be called on the render thread!
        // MyGUI creates the line widgets lazily, only as many as are visible, hence getWidgetByIndex() delivers nullptr for all others.
        // The lines are Buttons and children of the client widget (getChildAt() goes to the client widget), so the TextBox cast is valid.
        template <class Function> void forEachListBoxLine(MyGUI::ListBox* listBox, Function function)
        {
            if (nullptr == listBox)
            {
                return;
            }

            for (size_t i = 0; i < listBox->getChildCount(); i++)
            {
                MyGUI::TextBox* line = listBox->getChildAt(i)->castType<MyGUI::TextBox>(false);
                if (nullptr != line)
                {
                    function(line);
                }
            }
        }

        // The drop down list of a combo box has no height until it is shown the first time, so it has just one or two lines.
        // The other lines would be created when showing the list and would have the default font. Hence the list gets its shown height already here,
        // so that all lines exist. Attention: Must be called on the render thread! The list is hidden and ComboBox::showList() sets the coordinates anyway.
        MyGUI::ListBox* prepareComboBoxList(MyGUI::ComboBox* comboBox)
        {
            if (nullptr == comboBox)
            {
                return nullptr;
            }

            MyGUI::ListBox* list = comboBox->getList();
            if (nullptr == list)
            {
                return nullptr;
            }

            int length = list->getOptimalHeight();
            if (comboBox->getMaxListLength() > 0 && length > comboBox->getMaxListLength())
            {
                length = comboBox->getMaxListLength();
            }

            if (length > list->getHeight())
            {
                list->setSize(list->getWidth(), length);
            }
            return list;
        }

        // Render thread only. Loads an image from a path on disk into an Ogre texture whose NAME is the full path. MyGUI looks a texture up in
        // the Ogre texture manager by its name (Ogre2RenderManager::getTexture), so setImageTexture(path) finds it afterwards.
        bool createImageTextureFromFile(const Ogre::String& filePathName)
        {
            Ogre::TextureGpuManager* textureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();

            // Already loaded, e.g. the same save game was selected before.
            if (nullptr != textureManager->findTextureNoThrow(filePathName))
            {
                return true;
            }

            std::ifstream* fileStream = OGRE_NEW_T(std::ifstream, Ogre::MEMCATEGORY_GENERAL)(filePathName.c_str(), std::ios::in | std::ios::binary);
            // freeOnClose: the data stream deletes the file stream, also on every early return below.
            Ogre::DataStreamPtr dataStream(OGRE_NEW Ogre::FileStreamDataStream(filePathName, fileStream, true));
            if (false == fileStream->is_open())
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MyGUIImageBoxComponent] Error: Could not open the image: '" + filePathName + "'");
                return false;
            }

            // Attention: plain new, Ogre deletes the image with delete once it has been uploaded (autoDeleteImage).
            Ogre::Image2* image = new Ogre::Image2();
            try
            {
                // The codec is found by the magic number of the file.
                image->load(dataStream);
            }
            catch (const Ogre::Exception& exception)
            {
                delete image;
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MyGUIImageBoxComponent] Error: Could not load the image: '" + filePathName + "': " + exception.getDescription());
                return false;
            }

            // No resource group: the file is no resource, the image is already in memory. Same flag as MyGUI uses for its textures (Ogre2Texture::loadFromFile).
            Ogre::TextureGpu* texture = textureManager->createOrRetrieveTexture(filePathName, Ogre::GpuPageOutStrategy::Discard, Ogre::TextureFlags::PrefersLoadingFromFileAsSRGB, Ogre::TextureTypes::Type2D, Ogre::BLANKSTRING);
            if (nullptr == texture)
            {
                delete image;
                return false;
            }

            texture->scheduleTransitionTo(Ogre::GpuResidency::Resident, image, true);
            // MyGUI reads the size of the texture in setImageTexture, so it has to be there.
            texture->waitForData();
            return true;
        }
    }

    CustomPickingMask::CustomPickingMask() : width(0), height(0)
    {
    }

    bool CustomPickingMask::loadFromAlpha(const Ogre::String& filename, int resizeWidth, int resizeHeight)
    {
        if (true == filename.empty())
        {
            return false;
        }

        // Performance optimization, do not load for the same image the mask x-times
        this->newImageFileName = filename;
        this->oldImageFileName = this->newImageFileName;

        if (this->oldImageFileName == this->newImageFileName)
        {
            return false == this->mask.empty();
        }
        else
        {
            this->mask.clear();
        }

        try
        {
            // Load the image using Ogre::Image2
            Ogre::Image2 image;
            image.load(filename, Ogre::ResourceGroupManager::DEFAULT_RESOURCE_GROUP_NAME);

            // Optionally resize the image
            if (resizeWidth > 0 && resizeHeight > 0)
            {
                image.resize(resizeWidth, resizeHeight);
            }

            this->width = image.getWidth();
            this->height = image.getHeight();

            this->mask.clear();
            this->mask.resize(this->width * this->height, false);

            // Get the color value (RGBA) of each pixel and check the alpha channel
            for (Ogre::uint32 y = 0; y < this->height; ++y)
            {
                for (Ogre::uint32 x = 0; x < this->width; ++x)
                {
                    Ogre::ColourValue pixelColor = image.getColourAt(x, y, 0);
                    if (pixelColor.a > 0.0f)
                    {
                        // Checks if alpha > 0
                        this->mask[y * this->width + x] = true; // Mark as clickable
                    }
                }
            }

            return true;
        }
        catch (const Ogre::Exception& e)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Failed to load image for image mask: " + e.getDescription());
            return false;
        }
    }

    // Checks if the given point is clickable
    bool CustomPickingMask::pick(const MyGUI::IntPoint& point) const
    {
        if (point.left < 0 || point.top < 0 || point.left >= this->width || point.top >= this->height)
        {
            return false;
        }
        return this->mask[point.top * this->width + point.left];
    }

    bool CustomPickingMask::empty() const
    {
        return this->mask.empty();
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIComponent::MyGUIComponent() :
        GameObjectComponent(),
        widget(nullptr),
        isSimulating(false),
        hasParent(false),
        createWidgetInParent(true),
        oldActivated(true),
        priorId(0),
        oldCoordinate(Ogre::Vector4::ZERO),
        bIsCloning(false),
        bInitiallyCalled(true),
        activated(new Variant(MyGUIComponent::AttrActivated(), true, this->attributes)),
        position(new Variant(MyGUIComponent::AttrPosition(), Ogre::Vector2(0.5f, 0.5f), this->attributes)),
        size(new Variant(MyGUIComponent::AttrSize(), Ogre::Vector2(0.2f, 0.1f), this->attributes)),
        align(new Variant(MyGUIComponent::AttrAlign(), {"HCenter", "Center", "Left", "Right", "HStretch", "Top", "Bottom", "VStretch", "Stretch", "Default"}, this->attributes)),
        layer(new Variant(MyGUIComponent::AttrLayer(), {"Wallpaper", "Info", "FadeMiddle", "Popup", "Main", "Modal", "Middle", "Overlapped", "Back", "DragAndDrop", "FadeBusy", "Pointer", "Fade", "Statistic"}, this->attributes)),
        color(new Variant(MyGUIComponent::AttrColor(), Ogre::Vector4(0.5f, 0.5f, 0.5, 1.0f), this->attributes)),
        enabled(new Variant(MyGUIComponent::AttrEnabled(), true, this->attributes)),
        id(new Variant(MyGUIComponent::AttrId(), makeUniqueID(), this->attributes, true)),
        parentId(new Variant(MyGUIComponent::AttrParentId(), static_cast<unsigned long>(0), this->attributes, true)),
        commonWidget(new Variant(MyGUIComponent::AttrCommonWidget(), false, this->attributes))
    {
        this->id->setReadOnly(true);
        this->layer->setListSelectedValue("Back");
        this->color->addUserData(GameObject::AttrActionColorDialog());
        this->skin = nullptr; // Is created in each derived MyGUI Component
        this->style = nullptr;

        this->commonWidget->setDescription("If true, all instances of the same component type + tagName share one "
                                           "MyGUI widget. Only the activated instance drives it. Use for RTS units where "
                                           "many instances exist but at most one is visible at a time (e.g. 1000 workers "
                                           "sharing one inventory panel). In order to work properly, for the given MyGUIWidgetComponent kind, a tagName via GameObject should be used for proper sharing!");

        // Note:  "ToolTip" removed, because else hittests for mygui layer stuff to detect e.g. if mouse is over a widget will not be detected and also for any Widget kind component, no events would work.
    }

    MyGUIComponent::~MyGUIComponent()
    {
    }

    bool MyGUIComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Id")
        {
            this->id->setReadOnly(false);
            this->id->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            this->id->setReadOnly(true);
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Position")
        {
            this->setRealPosition(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Size")
        {
            this->setRealSize(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Align")
        {
            this->setAlign(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Layer")
        {
            this->setLayer(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Color")
        {
            this->setColor(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Enabled")
        {
            this->setEnabled(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ParentId")
        {
            this->parentId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (nullptr != this->skin)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Skin")
            {
                this->skin->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
        }
        if (nullptr != this->style)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Style")
            {
                this->style->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CommonWidget")
        {
            this->commonWidget->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CommonWidget")
        {
            this->commonWidget->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool MyGUIComponent::postInit(void)
    {
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MyGUIComponent::handleWindowChangedDelegate), NOWA::EventDataWindowChanged::getStaticEventType());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MyGUIComponent::handleTagNameChangedDelegate), NOWA::EventDataTagNameChanged::getStaticEventType());

        this->bIsCloning = false;

        if (nullptr != this->widget)
        {
            // Attention: attaching delegates mutates the widget's event lists, which the render
            // thread reads while dispatching input - this must not happen concurrently, so it
            // goes through a render command like every other MyGUI mutation in this file.
            NOWA::GraphicsModule::RenderCommand delegateCommand = [this]()
            {
                this->widget->eventMouseButtonClick += MyGUI::newDelegate(this, &MyGUIComponent::mouseButtonClick);
                this->widget->eventMouseButtonPressed += MyGUI::newDelegate(this, &MyGUIComponent::baseMouseButtonPressed);
                this->widget->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &MyGUIComponent::baseMouseButtonDoubleClick);
                this->widget->eventRootMouseChangeFocus += MyGUI::newDelegate(this, &MyGUIComponent::rootMouseChangeFocus);
                this->widget->eventChangeCoord += MyGUI::newDelegate(this, &MyGUIComponent::changeCoord);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(delegateCommand), "MyGUIComponent::postInit delegates");
        }

        if (nullptr != this->skin)
        {
            this->setSkin(this->skin->getListSelectedValue());
        }
        if (nullptr != this->style)
        {
            this->setStyle(this->style->getListSelectedValue());
        }
        this->setActivated(this->activated->getBool());
        this->setRealPosition(this->position->getVector2());
        this->setRealSize(this->size->getVector2());
        this->setAlign(this->align->getListSelectedValue());
        this->setLayer(this->layer->getListSelectedValue());
        this->setColor(this->color->getVector4());
        this->setEnabled(this->enabled->getBool());
        this->setParentId(this->parentId->getULong());

        this->bInitiallyCalled = false;

        // Guard: shared data-only instances (activated=false) have no widget yet
        if (nullptr != this->widget)
        {
            // Attention: setUserData() is a MyGUI call, so it goes through the render thread.
            NOWA::GraphicsModule::RenderCommand userDataCommand = [this]()
            {
                this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(userDataCommand), "MyGUIComponent::postInit userData");
        }
        return true;
    }

    void MyGUIComponent::baseMouseButtonPressed(MyGUI::Widget* _sender, int _left, int _top, MyGUI::MouseButton _id)
    {
        if (false == this->isSimulating)
        {
            if (MyGUI::MouseButton::Left == _id)
            {
                this->onWidgetSelected(_sender);
            }
        }
        else
        {
            this->mouseButtonPressed(_sender, _left, _top, _id);
        }
    }

    void MyGUIComponent::baseMouseButtonDoubleClick(MyGUI::Widget* sender)
    {
        if (false == this->isSimulating)
        {
            // Recursively search for a widget to select (for demonstration)
            MyGUI::Widget* selectedWidget = this->findWidgetAtPosition(sender, MyGUI::InputManager::getInstance().getMousePosition());

            if (nullptr != selectedWidget)
            {
                // Highlight the selected widget
                this->onWidgetSelected(selectedWidget);
            }
            else
            {
            }
        }
        else
        {
            this->mouseButtonDoubleClick(sender);
        }
    }

    void MyGUIComponent::mouseButtonPressed(MyGUI::Widget* _sender, int _left, int _top, MyGUI::MouseButton _id)
    {
    }

    void MyGUIComponent::mouseButtonDoubleClick(MyGUI::Widget* sender)
    {
    }

    void MyGUIComponent::rootMouseChangeFocus(MyGUI::Widget* sender, bool focus)
    {
        if (false == this->isSimulating)
        {
            return;
        }

        if (sender != this->widget)
        {
            return;
        }

        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->enabled->getBool())
        {
            return;
        }

        // Deliberately NOT copying the closure objects into the commands below.
        //
        // The whole teardown protection relies on re-reading the MEMBER at execution time:
        // disconnect() clears mouseEnterClosureFunction / mouseLeaveClosureFunction, and the
        // is_valid() check inside the command is what notices that. A copied closure would
        // stay valid regardless and fire after the state has already been torn down - exactly
        // the crash this guard exists to prevent.
        //
        // What the old code did NOT cover is the component being DESTROYED rather than just
        // disconnected. Then 'this->isSimulating' already touches freed memory, before any
        // check can run. A weak pointer closes that gap: the command resolves it first and
        // simply does nothing if the component is gone, and holds it alive for the duration
        // of the Lua call if it is not.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        if (true == focus)
        {
            if (false == this->mouseEnterClosureFunction.is_valid())
            {
                return;
            }

            NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis]()
            {
                // Keeps the component alive while the closure runs.
                boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
                if (nullptr == strongThis)
                {
                    return;
                }

                // Attention: re-check everything here, not only before enqueueing. This command
                // runs one or more frames later on the logic thread. A mouse enter/leave that
                // happens while a MyGUI button triggers an app state change is enqueued while the
                // state is still simulating, but executed after the state has been torn down.
                // isSimulating and getLuaScript() can still look fine at that moment, while the
                // game object's components are already gone - calls like
                // mainGameObject:getSimpleSoundComponent() then return nil inside lua and the
                // closure fails with "attempt to index local 'clickSound' (a nil value)".
                // disconnect() clears the closure objects, so this is_valid() check is what
                // actually catches the case.
                if (false == this->isSimulating)
                {
                    return;
                }

                if (false == this->mouseEnterClosureFunction.is_valid())
                {
                    return;
                }

                try
                {
                    luabind::call_function<void>(this->mouseEnterClosureFunction);
                }
                catch (luabind::error& error)
                {
                    luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                    std::stringstream msg;
                    msg << errorMsg;

                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIComponent] Caught error in 'reactOnMouseEnter' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                }
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
        }
        else
        {
            if (false == this->mouseLeaveClosureFunction.is_valid())
            {
                return;
            }

            NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis]()
            {
                boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
                if (nullptr == strongThis)
                {
                    return;
                }

                // Same re-check as above: the state may have been torn down in between.
                if (false == this->isSimulating)
                {
                    return;
                }

                if (false == this->mouseLeaveClosureFunction.is_valid())
                {
                    return;
                }

                try
                {
                    luabind::call_function<void>(this->mouseLeaveClosureFunction);
                }
                catch (luabind::error& error)
                {
                    luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                    std::stringstream msg;
                    msg << errorMsg;

                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIComponent] Caught error in 'reactOnMouseLeave' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                }
            };
            NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
        }
    }

    void MyGUIComponent::changeCoord(MyGUI::Widget* sender)
    {
        // Causes really a mess if a widget has a parent and is inside, hence manually resizing widgets in editor mode, will not be possible
#if 0
		if (false == this->isSimulating)
		{
			// If size has changed somehow, actualize the attributes
			auto viewSize = MyGUI::RenderManager::getInstance().getViewSize();
			if (nullptr != this->widget->getParent())
			{
				viewSize = this->widget->getParent()->getSize();
			}

			MyGUI::FloatCoord relativeCoord = MyGUI::CoordConverter::convertToRelative(sender->getAbsoluteCoord(), viewSize);

			// Set widget to old coordinate
			this->position->setValue(Ogre::Vector2(relativeCoord.left, relativeCoord.top));
			this->size->setValue(Ogre::Vector2(relativeCoord.width, relativeCoord.height));
		}
#endif
    }

    void MyGUIComponent::update(Ogre::Real dt, bool notSimulating)
    {
    }

    bool MyGUIComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->isSimulating = true;

        // Data-only shared instances have no widget until setActivated(true) claims it.
        // Skip coordinate/position setup — it will be applied in setActivated(true)
        // when the shared widget is claimed and onActivated() runs.
        if (nullptr == this->widget)
        {
            return true;
        }

        this->oldCoordinate = Ogre::Vector4(static_cast<Ogre::Real>(this->widget->getCoord().left), static_cast<Ogre::Real>(this->widget->getCoord().top), static_cast<Ogre::Real>(this->widget->getCoord().width),
            static_cast<Ogre::Real>(this->widget->getCoord().height));

        this->setRealPosition(this->position->getVector2());
        this->setRealSize(this->size->getVector2());

        return true;
    }

    bool MyGUIComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->mouseButtonClickClosureFunctions.clear();

        this->isSimulating = false;

        // Causes wrong position if position was one time wrong
#if 0
		// Reset transform as precaution
		if (nullptr != this->widget)
		{
			this->widget->setCoord(static_cast<int>(this->oldCoordinate.x), static_cast<int>(this->oldCoordinate.y),
			 					   static_cast<int>(this->oldCoordinate.z), static_cast<int>(this->oldCoordinate.w));

			// Note: Important relative coordinates always need a context view. If its root, then its the render manager, if the widget is a child, then its the parent size.
			auto viewSize = MyGUI::RenderManager::getInstance().getViewSize();
			if (nullptr != this->widget->getParent())
			{
				viewSize = this->widget->getParent()->getSize();
			}

			MyGUI::FloatCoord oldRelativeCoord = MyGUI::CoordConverter::convertToRelative(MyGUI::IntCoord(this->oldCoordinate.x, this->oldCoordinate.y, this->oldCoordinate.z, this->oldCoordinate.w), viewSize);

			// Set widget to old coordinate
			this->setRealPosition(Ogre::Vector2(oldRelativeCoord.left, oldRelativeCoord.top));
			this->setRealSize(Ogre::Vector2(oldRelativeCoord.width, oldRelativeCoord.height));
		}
#endif

        return true;
    }

    void MyGUIComponent::pause(void)
    {
        // Note: When an appstate is changed, all widgets from the previous AppState remain active (visible), hence hide them
        this->oldActivated = this->activated->getBool();
        this->setActivated(false);
    }

    void MyGUIComponent::resume(void)
    {
        // Set the activated state, to the old stored activated state again
        this->setActivated(this->oldActivated);
    }

    void MyGUIComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (MyGUIComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (MyGUIComponent::AttrPosition() == attribute->getName())
        {
            this->setRealPosition(attribute->getVector2());
        }
        else if (MyGUIComponent::AttrSize() == attribute->getName())
        {
            this->setRealSize(attribute->getVector2());
        }
        else if (MyGUIComponent::AttrAlign() == attribute->getName())
        {
            this->setAlign(attribute->getListSelectedValue());
        }
        else if (MyGUIComponent::AttrLayer() == attribute->getName())
        {
            this->setLayer(attribute->getListSelectedValue());
        }
        else if (MyGUIComponent::AttrColor() == attribute->getName())
        {
            this->setColor(attribute->getVector4());
        }
        else if (MyGUIComponent::AttrEnabled() == attribute->getName())
        {
            this->setEnabled(attribute->getBool());
        }
        else if (MyGUIComponent::AttrParentId() == attribute->getName())
        {
            this->setParentId(attribute->getULong());
        }
        else if (MyGUIComponent::AttrSkin() == attribute->getName())
        {
            this->setSkin(attribute->getListSelectedValue());
        }
        else if (MyGUIComponent::AttrStyle() == attribute->getName())
        {
            this->setStyle(attribute->getListSelectedValue());
        }
        else if (MyGUIComponent::AttrCommonWidget() == attribute->getName())
        {
            this->setCommonWidget(attribute->getBool());
        }
    }

    void MyGUIComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Id"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->id->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Position"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->position->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Size"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->size->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Align"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->align->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Layer"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->layer->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Color"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->color->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Enabled"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->enabled->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ParentId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->parentId->getULong())));
        propertiesXML->append_node(propertyXML);

        if (nullptr != this->skin)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", "Skin"));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->skin->getListSelectedValue())));
            propertiesXML->append_node(propertyXML);
        }

        if (nullptr != this->style)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", "Style"));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->style->getListSelectedValue())));
            propertiesXML->append_node(propertyXML);
        }
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CommonWidget"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->commonWidget->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIComponent::getClassName(void) const
    {
        return "MyGUIComponent";
    }

    Ogre::String MyGUIComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void MyGUIComponent::setActivated(bool activated)
    {
        if (this->activated->getBool() == activated && false == this->bInitiallyCalled)
        {
            return;
        }
        this->activated->setValue(activated);

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            if (nullptr == goc)
            {
                return;
            }

            // ALWAYS use getSharedWidgetKey() — never skin/style directly
            const Ogre::String key = this->getSharedWidgetKey();
            MyGUI::Widget* shared = goc->getSharedWidget(this->getClassName(), key);

            if (nullptr == shared)
            {
                return;
            }

            if (true == activated)
            {
                goc->setSharedWidgetOwner(this->getClassName(), key, this);
                this->widget = shared;

                NOWA::GraphicsModule::RenderCommand cmd = [this, shared]()
                {
                    shared->setRealPosition(this->position->getVector2().x, this->position->getVector2().y);
                    shared->setRealSize(this->size->getVector2().x, this->size->getVector2().y);
                    Ogre::Vector4 c = this->color->getVector4();
                    shared->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
                    shared->setInheritsAlpha(true);
                    shared->setVisible(true);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::setActivated shared show");

                this->onActivated();
            }
            else
            {
                void* owner = goc->getSharedWidgetOwner(this->getClassName(), key);
                if (owner == this)
                {
                    NOWA::GraphicsModule::RenderCommand cmd = [shared]()
                    {
                        shared->setVisible(false);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::setActivated shared hide");

                    goc->setSharedWidgetOwner(this->getClassName(), key, nullptr);
                    this->widget = nullptr;
                }
            }
            return;
        }

        // Normal path — own widget
        if (nullptr != this->widget)
        {
            NOWA::GraphicsModule::RenderCommand cmd = [this, activated]()
            {
                this->widget->setVisible(activated);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::setActivated");

            // Notify child components — they manage their own widget visibility
            if (nullptr != this->gameObjectPtr)
            {
                for (unsigned int i = 0; i < this->gameObjectPtr->getComponents()->size(); i++)
                {
                    auto compPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(i));
                    if (nullptr == compPtr)
                    {
                        continue;
                    }

                    auto childGuiComp = boost::dynamic_pointer_cast<MyGUIComponent>(compPtr);
                    if (nullptr == childGuiComp || childGuiComp.get() == this)
                    {
                        continue;
                    }

                    // Only affect direct children of this component
                    if (childGuiComp->getParentId() == this->getId())
                    {
                        if (nullptr != childGuiComp->getWidget())
                        {
                            childGuiComp->getWidget()->setVisible(activated && childGuiComp->isActivated());
                        }
                    }
                }
            }
        }
    }

    bool MyGUIComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    Ogre::String MyGUIComponent::getSharedWidgetKey(void) const
    {
        const Ogre::String tagName = this->gameObjectPtr->getTagName();
        if (false == tagName.empty())
        {
            return tagName;
        }

        return "";
    }

    void MyGUIComponent::handleWindowChangedDelegate(NOWA::EventDataPtr eventData)
    {
        // Re-applying the configured coordinates used to fight a running position controller in
        // simulation mode, which is why this was switched off completely. It is only needed in editor
        // mode anyway, where nothing else moves the widget - and that is exactly the mode in which a
        // collapsed layout would otherwise be saved into the scene.
        if (true == this->isSimulating)
        {
            return;
        }

        if (nullptr == this->widget)
        {
            return;
        }

        this->setRealPosition(this->position->getVector2());
        this->setRealSize(this->size->getVector2());
    }

    void MyGUIComponent::handleTagNameChangedDelegate(EventDataPtr eventData)
    {
        auto castEventData = boost::static_pointer_cast<EventDataTagNameChanged>(eventData);

        // Only react if this event is for our own game object
        if (castEventData->getGameObjectId() != this->gameObjectPtr->getId())
        {
            return;
        }

        // Only matters for components participating in shared widget groups
        if (false == this->commonWidget->getBool())
        {
            return;
        }

        auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
        if (nullptr == goc)
        {
            return;
        }

        const Ogre::String& oldTagName = castEventData->getOldTagName();

        // Build old key the same way getSharedWidgetKey() does, but using oldTagName.
        // getSharedWidgetKey() now returns the new key because tagName is already updated.
        const Ogre::String skinOrStyle = (nullptr != this->style) ? this->style->getListSelectedValue() : this->skin->getListSelectedValue();

        const Ogre::String oldKey = oldTagName.empty() ? skinOrStyle : oldTagName + "_" + skinOrStyle;

        const Ogre::String newKey = this->getSharedWidgetKey(); // uses updated tagName

        if (oldKey == newKey)
        {
            return;
        }

        // Was this instance currently driving the old shared widget?
        const bool wasOwner = (goc->getSharedWidgetOwner(this->getClassName(), oldKey) == this);

        // Release ownership and hide old shared widget
        if (wasOwner)
        {
            MyGUI::Widget* oldWidget = goc->getSharedWidget(this->getClassName(), oldKey);
            if (nullptr != oldWidget)
            {
                NOWA::GraphicsModule::RenderCommand cmd = [oldWidget]()
                {
                    oldWidget->setVisible(false);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::handleTagNameChangedDelegate hide old");
            }
            goc->setSharedWidgetOwner(this->getClassName(), oldKey, nullptr);
            this->widget = nullptr;
        }

        // Unregister from old key (destroys shared widget if this was the last instance)
        goc->unregisterSharedWidget(this->getClassName(), oldKey);

        // Register with new key
        if (false == goc->hasSharedWidget(this->getClassName(), newKey))
        {
            // First instance for the new key — create the shared widget
            this->createAndRegisterSharedWidgetImpl(goc, newKey);
        }
        else
        {
            // Shared widget already exists for new key — bump refcount only
            goc->registerSharedWidget(this->getClassName(), newKey, goc->getSharedWidget(this->getClassName(), newKey));
        }

        // If this instance was driving the old widget, claim the new one
        if (wasOwner)
        {
            this->setActivated(true);
        }
    }

    void MyGUIComponent::setRealPosition(const Ogre::Vector2& position)
    {
        this->position->setValue(position);
        if (nullptr != this->widget)
        {
            // auto closureFunction = [this, position](Ogre::Real renderDt)
            GraphicsModule::RenderCommand renderCommand = [this, position]()
            {
                // Checked here again, because the command may run later (NOWA_MYGUI_ASYNC_TRANSFORM)
                if (nullptr == this->widget)
                {
                    return;
                }
                this->widget->setRealPosition(position.x, position.y);
            };
            enqueueMyGUITransformCommand(std::move(renderCommand), "MyGUIComponent::setRealPosition");

            // Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::setRealPosition" + Ogre::StringConverter::toString(this->index);
            // NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction);

            this->refreshTransform();
        }
    }

    Ogre::Vector2 MyGUIComponent::getRealPosition(void) const
    {
        return this->position->getVector2();
    }

    void MyGUIComponent::setRealSize(const Ogre::Vector2& size)
    {
        this->size->setValue(size);
        if (nullptr != this->widget)
        {
            // auto closureFunction = [this, size](Ogre::Real renderDt)
            GraphicsModule::RenderCommand renderCommand = [this, size]()
            {
                // Checked here again, because the command may run later (NOWA_MYGUI_ASYNC_TRANSFORM)
                if (nullptr == this->widget)
                {
                    return;
                }

                // Attention: The two extra setRealSize() calls with -0.001f and +0.001f that used to
                // follow here were removed. They were meant as a "jiggle" to force MyGUI to refresh,
                // but the LAST call wins, so the widget permanently ended up 0.001 relative units
                // LARGER than what was configured and than what this->size reports. On a 2560 pixel
                // wide view that is 2.5 pixels of silent drift, and it makes the widget's real size
                // never match the stored size, which in turn makes every measurement of the widget
                // useless. MyGUI::Widget::setSize() already triggers _setAlign() on all children and
                // _updateView(), so no jiggle is needed at all.
                this->widget->setRealSize(size.x, size.y);

                // Attention: Throttled diagnostics for the "widget does not reach the screen edge"
                // problem. Only every 10th call is written, so the log stays readable.
                // What to look for in the log:
                // - viewSize must be the real render window client size. If it is smaller, then
                //   MyGUI was never told about the final window size and even a relative size of
                //   1.0 can never reach the edge.
                // - expected vs. absolute tells whether MyGUI applied the requested size at all.
                // - relative size is what the scene file / properties panel actually stores. If it
                //   is not exactly 1.0, the gap is simply the configured value.
                static std::atomic<unsigned int> setRealSizeLogCounter{0};
                const unsigned int currentLogCount = setRealSizeLogCounter.fetch_add(1);
                if (0 == (currentLogCount % 10))
                {
                    const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();
                    MyGUI::IntSize referenceSize = viewSize;
                    if (nullptr != this->widget->getParent())
                    {
                        referenceSize = this->widget->getParent()->getSize();
                    }
                    const MyGUI::IntCoord absoluteCoord = this->widget->getAbsoluteCoord();

                    Ogre::String objectName = "<no game object>";
                    if (nullptr != this->gameObjectPtr)
                    {
                        objectName = this->gameObjectPtr->getName();
                    }

                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                        "[MyGUIComponent] setRealSize #" + Ogre::StringConverter::toString(currentLogCount) + " class: " + this->getClassName() + " object: " + objectName + " relative: (" + Ogre::StringConverter::toString(size.x) + ", " +
                            Ogre::StringConverter::toString(size.y) + ") viewSize: (" + Ogre::StringConverter::toString(viewSize.width) + ", " + Ogre::StringConverter::toString(viewSize.height) + ") referenceSize: (" +
                            Ogre::StringConverter::toString(referenceSize.width) + ", " + Ogre::StringConverter::toString(referenceSize.height) + ") expected: (" + Ogre::StringConverter::toString(static_cast<int>(referenceSize.width * size.x)) +
                            ", " + Ogre::StringConverter::toString(static_cast<int>(referenceSize.height * size.y)) + ") absolute: (" + Ogre::StringConverter::toString(absoluteCoord.left) + ", " + Ogre::StringConverter::toString(absoluteCoord.top) +
                            ", " + Ogre::StringConverter::toString(absoluteCoord.width) + ", " + Ogre::StringConverter::toString(absoluteCoord.height) + ")");
                }
            };
            enqueueMyGUITransformCommand(std::move(renderCommand), "MyGUIComponent::setRealSize");

            // Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::setRealSize" + Ogre::StringConverter::toString(this->index);
            // NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction);

            this->refreshTransform();
        }
    }

    Ogre::Vector2 MyGUIComponent::getRealSize(void) const
    {
        return this->size->getVector2();
    }

    void MyGUIComponent::refreshTransform(void)
    {
        // Prevent recursion, only if its a root, go through all children, that have this my gui widget as parent
        if (0 == this->parentId->getULong())
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                // Refresh positions and sizes
                for (unsigned int i = 0; i < this->gameObjectPtr->getComponents()->size(); i++)
                {
                    auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(i));
                    if (nullptr != gameObjectCompPtr)
                    {
                        auto myGuiCompPtr = boost::dynamic_pointer_cast<MyGUIComponent>(gameObjectCompPtr);
                        if (nullptr != myGuiCompPtr && true == myGuiCompPtr->hasParent && myGuiCompPtr->getId() != this->id->getULong())
                        {
                            if (nullptr != this->widget && nullptr != myGuiCompPtr->getWidget())
                            {
                                myGuiCompPtr->getWidget()->setRealPosition(myGuiCompPtr->getRealPosition().x, myGuiCompPtr->getRealPosition().y);
                                myGuiCompPtr->getWidget()->setRealSize(myGuiCompPtr->getRealSize().x, myGuiCompPtr->getRealSize().y);
                            }
                        }
                    }
                }
            };
            enqueueMyGUITransformCommand(std::move(renderCommand), "MyGUIComponent::refreshTransform");
        }
    }

    MyGUI::Widget* MyGUIComponent::findWidgetAtPosition(MyGUI::Widget* root, const MyGUI::IntPoint& position)
    {
        // Check if the position is within the root widget
        if (true == root->getClientCoord().inside(position))
        {
            // Iterate over all children
            for (size_t i = 0; i < root->getChildCount(); ++i)
            {
                MyGUI::Widget* child = root->getChildAt(i);
                if (child->getClientCoord().inside(position))
                {
                    // Recursive search in child widget
                    MyGUI::Widget* found = this->findWidgetAtPosition(child, position);
                    if (nullptr != found)
                    {
                        return found;
                    }

                    // If no widget found deeper, return the child itself
                    return child;
                }
            }
        }
        return nullptr;
    }

    void MyGUIComponent::onWidgetSelected(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating || nullptr == sender)
        {
            return;
        }

        // Retrieve the component associated with the clicked button
        std::pair<unsigned long, unsigned int>* userData = sender->getUserData<std::pair<unsigned long, unsigned int>>(false);
        if (nullptr == userData)
        {
            boost::shared_ptr<NOWA::EventDataMyGUIWidgetSelected> eventDataMyGUIWidgetSelected(new NOWA::EventDataMyGUIWidgetSelected());
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataMyGUIWidgetSelected);
            return;
        }

        boost::shared_ptr<NOWA::EventDataMyGUIWidgetSelected> eventDataMyGUIWidgetSelected(new NOWA::EventDataMyGUIWidgetSelected(this->gameObjectPtr->getId(), this->getIndex()));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataMyGUIWidgetSelected);
    }

    MyGUI::Align MyGUIComponent::mapStringToAlign(const Ogre::String& strAlign)
    {
        if ("HCenter" == strAlign)
        {
            return MyGUI::Align::HCenter;
        }
        else if ("VCenter" == strAlign)
        {
            return MyGUI::Align::VCenter;
        }
        else if ("Center" == strAlign)
        {
            return MyGUI::Align::Center;
        }
        else if ("Left" == strAlign)
        {
            return MyGUI::Align::Left;
        }
        else if ("Right" == strAlign)
        {
            return MyGUI::Align::Right;
        }
        else if ("HStretch" == strAlign)
        {
            return MyGUI::Align::HStretch;
        }
        else if ("Top" == strAlign)
        {
            return MyGUI::Align::Top;
        }
        else if ("Bottom" == strAlign)
        {
            return MyGUI::Align::Bottom;
        }
        else if ("VStretch" == strAlign)
        {
            return MyGUI::Align::VStretch;
        }
        else if ("Stretch" == strAlign)
        {
            return MyGUI::Align::Stretch;
        }

        return MyGUI::Align::Default;
    }

    Ogre::String MyGUIComponent::mapAlignToString(MyGUI::Align align)
    {
        if (MyGUI::Align::HCenter == align)
        {
            return "HCenter";
        }
        else if (MyGUI::Align::VCenter == align)
        {
            return "VCenter";
        }
        if (MyGUI::Align::Center == align)
        {
            return "Center";
        }
        if (MyGUI::Align::Left == align)
        {
            return "Left";
        }
        if (MyGUI::Align::Right == align)
        {
            return "Right";
        }
        if (MyGUI::Align::HStretch == align)
        {
            return "HStretch";
        }
        if (MyGUI::Align::Top == align)
        {
            return "Top";
        }
        if (MyGUI::Align::Bottom == align)
        {
            return "Bottom";
        }
        if (MyGUI::Align::VStretch == align)
        {
            return "VStretch";
        }
        if (MyGUI::Align::Stretch == align)
        {
            return "Stretch";
        }

        return "Default";
    }

    void MyGUIComponent::setAlign(const Ogre::String& align)
    {
        this->align->setListSelectedValue(align);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, align]()
            {
                this->widget->setAlign(this->mapStringToAlign(align));
                // this->widget->_setAlign(this->widget->getSize(), this->widget->getSize());
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComponent::setAlign");
        }
    }

    Ogre::String MyGUIComponent::getAlign(void) const
    {
        return this->align->getListSelectedValue();
    }

    void MyGUIComponent::setLayer(const Ogre::String& layer)
    {
        this->layer->setListSelectedValue(layer);
        if (nullptr != this->widget)
        {
            // Attention: isRootWidget() is itself a MyGUI read and was evaluated on the logic
            // thread, deciding whether to queue the command at all - it has to move INSIDE the
            // command, so the decision is made on the same thread that acts on it. Otherwise the
            // widget can be re-parented between the check and the execution.
            {
                GraphicsModule::RenderCommand renderCommand = [this, layer]()
                {
                    if (false == this->widget->isRootWidget())
                    {
                        return;
                    }

                    MyGUI::LayerManager::getInstance().detachFromLayer(this->widget);
                    MyGUI::LayerManager::getInstance().attachToLayerNode(layer, this->widget);
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComponent::setAlign");
            }
        }
    }

    Ogre::String MyGUIComponent::getLayer(void) const
    {
        return this->layer->getListSelectedValue();
    }

    void MyGUIComponent::setColor(const Ogre::Vector4& color)
    {
        this->color->setValue(color);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, color]()
            {
                this->widget->setColour(MyGUI::Colour(color.x, color.y, color.z, color.w));
                this->widget->setAlpha(color.w);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComponent::setColor");
        }
    }

    Ogre::Vector4 MyGUIComponent::getColor(void) const
    {
        return this->color->getVector4();
    }

    void MyGUIComponent::setEnabled(bool enabled)
    {
        this->enabled->setValue(enabled);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, enabled]()
            {
                this->widget->setEnabled(enabled);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComponent::setEnabled");
        }
    }

    bool MyGUIComponent::getEnabled(void) const
    {
        return this->enabled->getBool();
    }

    unsigned long MyGUIComponent::getId(void) const
    {
        return this->id->getULong();
    }

    void MyGUIComponent::onRemoveComponent(void)
    {
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MyGUIComponent::handleWindowChangedDelegate), NOWA::EventDataWindowChanged::getStaticEventType());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MyGUIComponent::handleTagNameChangedDelegate), NOWA::EventDataTagNameChanged::getStaticEventType());

        GameObjectComponent::onRemoveComponent();

        if (true == this->commonWidget->getBool())
        {
            // Shared widget — unregister from GOC. GOC destroys the widget
            // when the last instance unregisters (refCount reaches 0).
            // Do NOT call MyGUI::Gui::destroyWidget here.
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            if (nullptr != goc)
            {
                // Release ownership if we are the current driver
                void* owner = goc->getSharedWidgetOwner(this->getClassName(), this->getSharedWidgetKey());
                if (owner == this)
                {
                    goc->setSharedWidgetOwner(this->getClassName(), this->getSharedWidgetKey(), nullptr);
                    // Hide the shared widget — next owner will show it
                    NOWA::GraphicsModule::RenderCommand cmd = [this]()
                    {
                        MyGUI::Widget* w = AppStateManager::getSingletonPtr()->getGameObjectController()->getSharedWidget(this->getClassName(), this->getSharedWidgetKey());
                        if (nullptr != w)
                        {
                            w->setVisible(false);
                        }
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::onRemoveComponent shared hide");
                }
                goc->unregisterSharedWidget(this->getClassName(), this->getSharedWidgetKey());
            }
            this->widget = nullptr;
        }
        else
        {
            // Own widget — existing destruction logic
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                if (nullptr != this->widget)
                {
                    this->widget->detachFromWidget();
                    this->hasParent = false;
                    if (false == this->hasParent)
                    {
                        MyGUI::Gui::getInstancePtr()->destroyWidget(this->widget);
                        this->widget = nullptr;
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComponent::onRemoveComponent");
        }
    }

    void MyGUIComponent::onOtherComponentRemoved(unsigned int index)
    {
        GameObjectComponent::onOtherComponentRemoved(index);

        // For identification
        if (nullptr != this->widget)
        {
            // Attention: setUserData() is a MyGUI call, so it goes through the render thread.
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComponent::onOtherComponentRemoved");
        }
    }

    void MyGUIComponent::onOtherComponentAdded(unsigned int index)
    {
        GameObjectComponent::onOtherComponentAdded(index);
        // For identification
        if (nullptr != this->widget)
        {
            // Attention: setUserData() is a MyGUI call, so it goes through the render thread.
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComponent::onOtherComponentAdded");
        }
    }

    void MyGUIComponent::onReordered(unsigned int index)
    {
        GameObjectComponent::onReordered(index);
        // For identification
        if (nullptr != this->widget)
        {
            // Attention: setUserData() is a MyGUI call, so it goes through the render thread.
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComponent::onReordered");
        }
    }

    void MyGUIComponent::setParentId(unsigned long parentId)
    {
        // Attention: Remove Item is missing, when id has changed or onRemoveComponent

        // Somehow it can happen between a cloning process and value actualisation, that the id and predecessor id may become the same, so prevent it!
        if (this->id->getULong() != parentId /* && 0 != parentId*/)
        {
            this->parentId->setValue(parentId);

            GraphicsModule::RenderCommand renderCommand = [this, parentId]()
            {
                if (0 == parentId)
                {
                    this->layer->setVisible(true);
                }
                else
                {
                    this->layer->setVisible(false);
                }

                if (nullptr != this->gameObjectPtr)
                {
                    for (unsigned int i = 0; i < this->gameObjectPtr->getComponents()->size(); i++)
                    {
                        auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(i));
                        if (nullptr != gameObjectCompPtr)
                        {
                            auto myGuiCompPtr = boost::dynamic_pointer_cast<MyGUIComponent>(gameObjectCompPtr);
                            if (nullptr != myGuiCompPtr && myGuiCompPtr->getId() != this->id->getULong() && this->parentId->getULong() == myGuiCompPtr->getId())
                            {
                                if (nullptr != this->widget && nullptr != myGuiCompPtr->getWidget())
                                {
                                    this->widget->attachToWidget(myGuiCompPtr->getWidget());
                                    // Attention: MyGUI's attachToWidget does not update the inherited visibility (only the alpha). The widget was created as a
                                    // root widget, so it still thinks it is visible, although the new parent is hidden. A child widget that is activated, attached
                                    // to a parent that is not activated (e.g. PlayerWindow in the menu) would be rendered without its parent, until the parent is
                                    // toggled once. So refresh the visibility after attaching.
                                    this->refreshInheritedVisibility();
                                    this->setRealPosition(this->position->getVector2());
                                    this->setRealSize(this->size->getVector2());
                                    this->hasParent = true;
                                    // Hide the layer if the widget is part of a parent, because it uses the layer from the parent
                                    this->layer->setVisible(false);
                                    break;
                                }
                            }
                        }
                        else
                        {
                            this->widget->detachFromWidget();
                            // The same as above: after detaching, the widget is a root widget again and must not keep the inherited visibility of the old parent
                            this->refreshInheritedVisibility();
                            this->hasParent = false;
                            // Show the layer again
                            this->layer->setVisible(true);
                        }
                    }
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComponent::setParentId");
        }
        assert(this->id->getULong() != parentId && "Id and parentId are the same!");
    }

    void MyGUIComponent::refreshInheritedVisibility(void)
    {
        // Must be called on the render thread. Widget::_updateVisible() is private in MyGUI, but setVisible() calls it whenever the value changes.
        // Toggling twice recalculates the inherited visibility of this widget and of all its children, the own visible flag stays the same.
        if (nullptr == this->widget)
        {
            return;
        }
        const bool visible = this->widget->getVisible();
        this->widget->setVisible(!visible);
        this->widget->setVisible(visible);
    }

    unsigned long MyGUIComponent::getParentId(void) const
    {
        return parentId->getULong();
    }

    void MyGUIComponent::setSkin(const Ogre::String& skin)
    {
        if (GameObject::AttrCustomDataSkipCreation() == this->gameObjectPtr->getCustomDataString())
        {
            return;
        }
        // Attention: MyGUI::Widget::changeWidgetSkin() is far from free and it is also the
        // trigger for the MyGUI::ProgressBar::updateTrack() crash (see the long note in
        // MyGUIProgressBarComponent::setValue()). changeWidgetSkin() calls shutdownOverride()
        // and then shutdownWidgetSkinBase(), which destroys every skin child widget and,
        // recursively, all of its children. So it must only run when the skin really changes.
        // During deserialization and property actualization this setter is called with the
        // value that is already active, which rebuilt the whole skin for nothing.
        const Ogre::String oldSkin = this->skin->getListSelectedValue();
        const bool skinHasChanged = (oldSkin != skin);

        this->skin->setListSelectedValue(skin);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, skin, skinHasChanged]()
            {
                if (true == skinHasChanged)
                {
                    this->widget->changeWidgetSkin(skin);
                }
                // onChangeSkin() is called in both cases on purpose, so derived components keep
                // re-applying their content exactly as before.
                this->onChangeSkin();
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComponent::setSkin");
        }
    }

    Ogre::String MyGUIComponent::getSkin(void) const
    {
        return this->skin->getListSelectedValue();
    }

    void MyGUIComponent::setStyle(const Ogre::String& style)
    {
        // Base no-op: just store the value if the variant exists.
        // Derived classes that actually use style override this.
        if (nullptr != this->style)
        {
            this->style->setListSelectedValue(style);
        }
    }

    Ogre::String MyGUIComponent::getStyle(void) const
    {
        if (nullptr != this->style)
        {
            return this->style->getListSelectedValue();
        }
        return Ogre::String();
    }

    void MyGUIComponent::setCommonWidget(bool enable)
    {
        if (this->commonWidget->getBool() == enable)
        {
            return;
        }

        auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
        if (nullptr == goc)
        {
            return;
        }
        // Do here set new value and not in derived component, because else the check above does fail!
        // if (this->commonWidget->getBool() == enable)
        this->commonWidget->setValue(enabled);

        const Ogre::String key = this->getSharedWidgetKey();

        if (true == enable)
        {
            // ── Transitioning: own widget → shared ────────────────────────────

            // Step 1: Destroy existing own widget (if postInit has already run)
            if (nullptr != this->widget)
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this]()
                {
                    if (nullptr != this->widget)
                    {
                        this->widget->detachFromWidget();
                        if (false == this->hasParent)
                        {
                            MyGUI::Gui::getInstancePtr()->destroyWidget(this->widget);
                        }
                        this->widget = nullptr;
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::setCommonWidget destroy own");
            }

            // Step 2: Register with GOC
            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                // First instance for this tag+skin group — create the shared widget.
                // Implemented per component type via virtual.
                this->createAndRegisterSharedWidgetImpl(goc, key);
            }
            else
            {
                // Subsequent instance — bump refcount only; widget already exists
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            // Step 3: Data-only until activated
            this->widget = nullptr;

            // Step 4: Claim shared widget if this instance is activated
            if (true == this->activated->getBool())
            {
                this->setActivated(true);
            }
        }
        else
        {
            // ── Transitioning: shared → own widget ───────────────────────────

            // Step 1: Release ownership and unregister from GOC
            void* owner = goc->getSharedWidgetOwner(this->getClassName(), key);
            if (owner == this)
            {
                MyGUI::Widget* sharedWidget = goc->getSharedWidget(this->getClassName(), key);
                if (nullptr != sharedWidget)
                {
                    NOWA::GraphicsModule::RenderCommand cmd = [sharedWidget]()
                    {
                        sharedWidget->setVisible(false);
                    };
                    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::setCommonWidget hide shared");
                }
                goc->setSharedWidgetOwner(this->getClassName(), key, nullptr);
            }

            this->widget = nullptr;
            goc->unregisterSharedWidget(this->getClassName(), key);

            // Step 2: Create own private widget from current variant values.
            // Implemented per component type via virtual.
            this->createOwnWidgetImpl();

            // Step 3: Show if activated
            if (true == this->activated->getBool() && nullptr != this->widget)
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this]()
                {
                    this->widget->setVisible(true);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComponent::setCommonWidget show own");
            }
        }
    }

    bool MyGUIComponent::getCommonWidget(void) const
    {
        return this->commonWidget->getBool();
    }

    MyGUI::Widget* MyGUIComponent::getWidget(void) const
    {
        return this->widget;
    }

    void MyGUIComponent::internalSetPriorId(unsigned long priorId)
    {
        this->priorId = priorId;
    }

    unsigned long MyGUIComponent::getPriorId(void) const
    {
        return this->priorId;
    }

    void MyGUIComponent::reactOnMouseButtonClick(luabind::object closureFunction)
    {
        this->mouseButtonClickClosureFunctions.push_back(closureFunction);
    }

    void MyGUIComponent::reactOnMouseEnter(luabind::object closureFunction)
    {
        this->mouseEnterClosureFunction = closureFunction;
    }

    void MyGUIComponent::reactOnMouseLeave(luabind::object closureFunction)
    {
        this->mouseLeaveClosureFunction = closureFunction;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIWindowComponent::MyGUIWindowComponent() : MyGUIComponent(), movable(new Variant(MyGUIWindowComponent::AttrMovable(), false, this->attributes)), windowCaption(new Variant(MyGUIWindowComponent::AttrWindowCaption(), "", this->attributes))
    {
        this->skin = new Variant(MyGUIComponent::AttrSkin(), {"WindowCSX", "Window", "WindowC", "WindowCX", "WindowCS", "WindowCX2_Dark", "WindowCXS2_Dark", "Back1Skin_Dark", "PanelSkin", "WoodPanel", "WoodWindow"}, this->attributes);
    }

    MyGUIWindowComponent::~MyGUIWindowComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIWindowComponent] Destructor MyGUI window component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIWindowComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Movable")
        {
            this->setMovable(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WindowCaption")
        {
            this->setWindowCaption(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr MyGUIWindowComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUIWindowCompPtr clonedCompPtr(boost::make_shared<MyGUIWindowComponent>());

        // All setters called below must only copy variant values — no widget operations.
        // postInit() on the cloned game object will create the widget from those values.
        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setMovable(this->movable->getBool());
        clonedCompPtr->setWindowCaption(this->windowCaption->getString());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUIWindowComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIWindowComponent] Init MyGUI window component for game object: " + this->gameObjectPtr->getName());

        // Force initial visibility state, bypassing the guard in setActivated
        // because the default value may equal the current value (e.g. false==false)
        if (nullptr != this->widget)
        {
            // Attention: setVisible()/getChildCount()/getChildAt() are MyGUI calls and walk the
            // widget's child list, which the render thread also walks while drawing - this must
            // go through a render command.
            const bool initialActivated = this->activated->getBool();

            NOWA::GraphicsModule::RenderCommand visibilityCommand = [this, initialActivated]()
            {
                this->widget->setVisible(initialActivated);
                for (size_t i = 0; i < this->widget->getChildCount(); i++)
                {
                    this->widget->getChildAt(i)->setVisible(initialActivated);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(visibilityCommand), "MyGUIWindowComponent::postInit visibility");
        }

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey(); // returns skin value

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                // First instance — create the shared widget on the render thread
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Window>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);
                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIWindowComponent::postInit shared create");
            }
            else
            {
                // Subsequent instances — bump refcount only; widget already exists
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            // Data-only until setActivated(true) is called
            this->widget = nullptr;

            // MyGUIComponent::postInit calls setActivated(this->activated->getBool()),
            // which will claim the shared widget if activated=true
            return MyGUIComponent::postInit();
        }

        // ── Normal (own widget) path — unchanged original code ────────────────
        if (true == createWidgetInParent)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Window>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                    this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIWindowComponent::postInit");
        }
        else
        {
            this->setRealPosition(this->position->getVector2());
            this->setRealSize(this->size->getVector2());
            this->setAlign(this->align->getListSelectedValue());
            this->setLayer(this->layer->getListSelectedValue());
        }

        if (true == createWidgetInParent)
        {
            this->setMovable(this->movable->getBool());
            this->setWindowCaption(this->windowCaption->getString());
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 tempColor = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(tempColor.x, tempColor.y, tempColor.z, tempColor.w));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIWindowComponent::postInit color");

        return MyGUIComponent::postInit();
    }

    void MyGUIWindowComponent::onActivated(void)
    {
        // Re-apply Window-specific content after claiming shared widget.
        // this->widget is valid at this point.
        this->setMovable(this->movable->getBool());
        this->setWindowCaption(this->windowCaption->getString());
    }

    // -----------------------------------------------------------------------------
    // createAndRegisterSharedWidgetImpl
    // Called by the base setCommonWidget when this is the first instance for a key.
    // Creates the shared MyGUI::Window and registers it in GOC.
    // -----------------------------------------------------------------------------
    void MyGUIWindowComponent::createAndRegisterSharedWidgetImpl(GameObjectController* goc, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
        {
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Window>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);
            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            goc->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIWindowComponent::createAndRegisterSharedWidgetImpl");
    }

    // -----------------------------------------------------------------------------
    // createOwnWidgetImpl
    // Called by the base setCommonWidget when switching back to private mode.
    // Creates a fresh private MyGUI::Window from current variant values.
    // -----------------------------------------------------------------------------
    void MyGUIWindowComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Window>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            MyGUI::Window* asWindow = this->widget->castType<MyGUI::Window>(false);
            if (nullptr != asWindow)
            {
                asWindow->setMovable(this->movable->getBool());
                this->widget->setProperty("Caption", MyGUI::LanguageManager::getInstancePtr()->replaceTags(this->windowCaption->getString()));
            }

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIWindowComponent::createOwnWidgetImpl");
    }

    void MyGUIWindowComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating)
        {
            MyGUI::Window* window = sender->castType<MyGUI::Window>();
            if (nullptr != window)
            {
                if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
                {
                    auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

                    if (false == closureListPtr->empty())
                    {
                        NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr]()
                        {
                            if (false == this->isSimulating)
                            {
                                return;
                            }

                            // Copy happens HERE on the logic thread — safe for luabind::object
                            auto closures = *closureListPtr;

                            for (const auto& closure : closures)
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
                                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIWindowComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                                }
                            }
                        };
                        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                    }
                }
            }
        }
    }

    bool MyGUIWindowComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUIWindowComponent::disconnect(void)
    {
        /*this->setSkin(this->skin->getListSelectedValue());
        this->setMovable(this->movable->getBool());*/

        return MyGUIComponent::disconnect();
    }

    void MyGUIWindowComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUIWindowComponent::AttrMovable() == attribute->getName())
        {
            this->setMovable(attribute->getBool());
        }
        else if (MyGUIWindowComponent::AttrWindowCaption() == attribute->getName())
        {
            this->setWindowCaption(attribute->getString());
        }
    }

    void MyGUIWindowComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Movable"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->movable->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WindowCaption"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->windowCaption->getString())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIWindowComponent::getClassName(void) const
    {
        return "MyGUIWindowComponent";
    }

    Ogre::String MyGUIWindowComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUIWindowComponent::onChangeSkin(void)
    {
        // Threadsafe from the outside
        this->setMovable(this->movable->getBool());
        this->setWindowCaption(this->windowCaption->getString());
        this->widget->setInheritsAlpha(true);
        Ogre::Vector4 tempColor = this->color->getVector4();
        this->widget->setColour(MyGUI::Colour(tempColor.x, tempColor.y, tempColor.z, tempColor.w));
    }

    void MyGUIWindowComponent::setMovable(bool movable)
    {
        this->movable->setValue(movable);
        if (nullptr != this->widget)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, movable]()
            {
                // Guard: only cast if widget actually is a Window
                MyGUI::Window* window = this->widget->castType<MyGUI::Window>(false);
                if (nullptr != window)
                {
                    window->setMovable(movable);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIWindowComponent::setMovable");
        }
    }

    bool MyGUIWindowComponent::getMovable(void) const
    {
        return this->movable->getBool();
    }

    void MyGUIWindowComponent::setWindowCaption(const Ogre::String& windowCaption)
    {
        this->windowCaption->setValue(windowCaption);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, windowCaption]()
            {
                this->widget->setProperty("Caption", MyGUI::LanguageManager::getInstancePtr()->replaceTags(windowCaption));
                // this->widget->setProperty("CaptionWithReplacing", windowCaption); // Test if that does work
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIWindowComponent::setWindowCaption");
        }
    }

    Ogre::String MyGUIWindowComponent::getWindowCaption(void) const
    {
        return this->windowCaption->getString();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUITextComponent::MyGUITextComponent() :
        MyGUIComponent(),
        caption(new Variant(MyGUITextComponent::AttrCaption(), "My Text", this->attributes)),
        fontHeight(new Variant(MyGUITextComponent::AttrFontHeight(), static_cast<unsigned int>(21), this->attributes)),
        textAlign(new Variant(MyGUITextComponent::AttrTextAlign(), {"HCenter", "Center", "Left", "Right", "HStretch", "Top", "Bottom", "VStretch", "Stretch", "Default"}, this->attributes)),
        textOffset(new Variant(MyGUITextComponent::AttrTextOffset(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        textColor(new Variant(MyGUITextComponent::AttrTextColor(), Ogre::Vector4(0.0f, 0.0f, 0.0, 1.0f), this->attributes)),
        readOnly(new Variant(MyGUITextComponent::AttrReadOnly(), true, this->attributes)),
        multiLine(new Variant(MyGUITextComponent::AttrMultiLine(), false, this->attributes)),
        wordWrap(new Variant(MyGUITextComponent::AttrWordWrap(), false, this->attributes))
    {
        this->skin = new Variant(MyGUIComponent::AttrSkin(), {"EditBox", "TextBox", "EditBoxEmpty", "EditBoxStretch", "WordWrapEmpty", "WoodEditBox"}, this->attributes);
        this->textColor->addUserData(GameObject::AttrActionColorDialog());
    }

    MyGUITextComponent::~MyGUITextComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUITextComponent] Destructor MyGUI text component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUITextComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Caption")
        {
            this->setCaption(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FontHeight")
        {
            this->setFontHeight(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextAlign")
        {
            this->setTextAlign(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextOffset")
        {
            this->setTextOffset(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextColor")
        {
            this->setTextColor(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ReadOnly")
        {
            this->setReadOnly(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MultiLine")
        {
            this->setMultiLine(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WordWrap")
        {
            this->setWordWrap(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr MyGUITextComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUITextCompPtr clonedCompPtr(boost::make_shared<MyGUITextComponent>());

        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setCaption(this->caption->getString());
        clonedCompPtr->setFontHeight(this->fontHeight->getUInt());
        clonedCompPtr->setTextAlign(this->align->getListSelectedValue());
        clonedCompPtr->setTextOffset(this->textOffset->getVector2());
        clonedCompPtr->setTextColor(this->textColor->getVector4());
        clonedCompPtr->setReadOnly(this->readOnly->getBool());
        clonedCompPtr->setMultiLine(this->multiLine->getBool());
        clonedCompPtr->setWordWrap(this->wordWrap->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUITextComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUITextComponent] Init MyGUI text component for game object: " + this->gameObjectPtr->getName());

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey();

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::EditBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

                    w->castType<MyGUI::EditBox>(false)->eventEditTextChange += MyGUI::newDelegate(this, &MyGUITextComponent::onEditTextChanged);
                    w->castType<MyGUI::EditBox>(false)->eventEditSelectAccept += MyGUI::newDelegate(this, &MyGUITextComponent::onEditAccepted);

                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUITextComponent::postInit shared create");
            }
            else
            {
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            this->widget = nullptr;
            return MyGUIComponent::postInit();
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (true == this->createWidgetInParent)
            {
                this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::EditBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                    this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            }

            this->widget->castType<MyGUI::EditBox>(false)->eventEditTextChange += MyGUI::newDelegate(this, &MyGUITextComponent::onEditTextChanged);
            this->widget->castType<MyGUI::EditBox>(false)->eventEditSelectAccept += MyGUI::newDelegate(this, &MyGUITextComponent::onEditAccepted);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUITextComponent::postInit");

        this->initTextAttributes();
        return MyGUIComponent::postInit();
    }

    void MyGUITextComponent::onActivated(void)
    {
        // Re-apply all text attributes to the shared widget (this->widget is valid here)
        this->initTextAttributes();
    }

    void MyGUITextComponent::createAndRegisterSharedWidgetImpl(GameObjectController* gameObjectController, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, gameObjectController, key]()
        {
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::EditBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

            // Wire events to this first instance; re-wired on each activation via onActivated
            w->castType<MyGUI::EditBox>()->eventEditTextChange += MyGUI::newDelegate(this, &MyGUITextComponent::onEditTextChanged);
            w->castType<MyGUI::EditBox>()->eventEditSelectAccept += MyGUI::newDelegate(this, &MyGUITextComponent::onEditAccepted);

            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            gameObjectController->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUITextComponent::createAndRegisterSharedWidgetImpl");
    }

    void MyGUITextComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::EditBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            this->widget->castType<MyGUI::EditBox>()->eventEditTextChange += MyGUI::newDelegate(this, &MyGUITextComponent::onEditTextChanged);
            this->widget->castType<MyGUI::EditBox>()->eventEditSelectAccept += MyGUI::newDelegate(this, &MyGUITextComponent::onEditAccepted);

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUITextComponent::createOwnWidgetImpl");

        // Apply all text attributes using existing setters
        // (all guard nullptr != this->widget so safe to call after widget is created)
        this->initTextAttributes();
    }

    void MyGUITextComponent::initTextAttributes(void)
    {
        this->setActivated(this->activated->getBool());

        this->setColor(this->color->getVector4());
        this->setCaption(this->caption->getString());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
        this->setReadOnly(this->readOnly->getBool());
        this->setMultiLine(this->multiLine->getBool());
        this->setWordWrap(this->wordWrap->getBool());
        // widget->castType<MyGUI::EditBox>()->setAlign
        // widget->castType<MyGUI::EditBox>()->setCaptionWithReplacing
        // widget->castType<MyGUI::EditBox>()->setEditMultiLine
        // widget->castType<MyGUI::EditBox>()->setOnlyText
        // widget->castType<MyGUI::EditBox>()->setTextAlign(MyGUI::Align::Left);
        // widget->castType<MyGUI::EditBox>()->setEditPassword
    }

    void MyGUITextComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating)
        {
            // Note: Does only work, if user clicked the border of the text box
            MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>();
            if (nullptr != editBox)
            {
                // Call also function in lua script, if it does exist in the lua script component
                if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
                {
                    auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

                    if (false == closureListPtr->empty())
                    {
                        NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr]()
                        {
                            if (false == this->isSimulating)
                            {
                                return;
                            }
                            // Copy happens HERE on the logic thread — safe for luabind::object
                            auto closures = *closureListPtr;

                            for (const auto& closure : closures)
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
                                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUITextBoxComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                                }
                            }
                        };
                        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                    }
                }
            }
        }
    }

    bool MyGUITextComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUITextComponent::disconnect(void)
    {
        /*this->setCaption(this->caption->getString());
        this->setReadOnly(this->readOnly->getBool());*/

        return MyGUIComponent::disconnect();
    }

    void MyGUITextComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUITextComponent::AttrCaption() == attribute->getName())
        {
            this->setCaption(attribute->getString());
        }
        else if (MyGUITextComponent::AttrFontHeight() == attribute->getName())
        {
            this->setFontHeight(attribute->getUInt());
        }
        else if (MyGUITextComponent::AttrTextAlign() == attribute->getName())
        {
            this->setTextAlign(attribute->getListSelectedValue());
        }
        else if (MyGUITextComponent::AttrTextOffset() == attribute->getName())
        {
            this->setTextOffset(attribute->getVector2());
        }
        else if (MyGUITextComponent::AttrTextColor() == attribute->getName())
        {
            this->setTextColor(attribute->getVector4());
        }
        else if (MyGUITextComponent::AttrReadOnly() == attribute->getName())
        {
            this->setReadOnly(attribute->getBool());
        }
        else if (MyGUITextComponent::AttrMultiLine() == attribute->getName())
        {
            this->setMultiLine(attribute->getBool());
        }
        else if (MyGUITextComponent::AttrWordWrap() == attribute->getName())
        {
            this->setWordWrap(attribute->getBool());
        }
    }

    void MyGUITextComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Caption"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->caption->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FontHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fontHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextAlign"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textAlign->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textOffset->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReadOnly"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->readOnly->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MultiLine"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->multiLine->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WordWrap"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wordWrap->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUITextComponent::getClassName(void) const
    {
        return "MyGUITextComponent";
    }

    Ogre::String MyGUITextComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUITextComponent::onChangeSkin(void)
    {
        // Actualize caption, else its not visible
        this->initTextAttributes();
    }

    void MyGUITextComponent::onKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode code, MyGUI::Char c)
    {
        if (this->widget == sender)
        {
            if (true == InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(OIS::KC_LSHIFT) || true == InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(OIS::KC_RSHIFT))
            {
                if (code == MyGUI::KeyCode::Return)
                {
                    widget->castType<MyGUI::EditBox>()->addText("\\n");
                }
                else if (code == MyGUI::KeyCode::Tab)
                {
                    widget->castType<MyGUI::EditBox>()->addText("\\t");
                }
            }
        }
    }

    void MyGUITextComponent::onEditTextChanged(MyGUI::EditBox* sender)
    {
        if (false == this->isSimulating)
        {
            return;
        }

        // Note: Does only work, if user clicked the border of the text box
        MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>();
        if (nullptr == editBox)
        {
            return;
        }

        // Call also function in lua script, if it does exist in the lua script component
        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->enabled->getBool())
        {
            return;
        }

        // Early out added: the closure was only checked INSIDE the command, so an edit box
        // without a registered reaction still queued one logic command per keystroke.
        if (false == this->editTextChangedClosureFunction.is_valid())
        {
            return;
        }

        // The closure object is deliberately NOT copied into the command. Teardown protection
        // relies on re-reading the MEMBER at execution time: disconnect() clears the closure,
        // and the is_valid() check below is what notices that. A copy would stay valid and
        // fire after the app state has already been torn down.
        //
        // What that does not cover is the component being DESTROYED rather than merely
        // disconnected - then 'this->isSimulating' already touches freed memory before any
        // check can run. The weak pointer closes that gap and additionally keeps the component
        // alive for the duration of the Lua call.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            // Re-check everything here, not only before enqueueing: this command runs one or
            // more frames later on the logic thread, by which time the app state may have been
            // torn down while isSimulating and getLuaScript() still looked fine at enqueue time.
            if (false == this->isSimulating)
            {
                return;
            }

            if (false == this->editTextChangedClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                luabind::call_function<void>(this->editTextChangedClosureFunction);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUITextComponent] Caught error in 'reactOnEditTextChanged' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void MyGUITextComponent::onEditAccepted(MyGUI::EditBox* sender)
    {
        if (false == this->isSimulating)
        {
            return;
        }

        // Note: Does only work, if user clicked the border of the text box
        MyGUI::EditBox* editBox = sender->castType<MyGUI::EditBox>();
        if (nullptr == editBox)
        {
            return;
        }

        // Call also function in lua script, if it does exist in the lua script component
        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->enabled->getBool())
        {
            return;
        }

        // Early out added: the closure was only checked INSIDE the command, so a logic command
        // was queued even when no reaction had been registered at all.
        if (false == this->editAcceptedClosureFunction.is_valid())
        {
            return;
        }

        // The closure object is deliberately NOT copied into the command. Teardown protection
        // relies on re-reading the MEMBER at execution time: disconnect() clears the closure,
        // and the is_valid() check below is what notices that. A copy would stay valid and
        // fire after the app state has already been torn down.
        //
        // What that does not cover is the component being DESTROYED rather than merely
        // disconnected - then 'this->isSimulating' already touches freed memory before any
        // check can run. The weak pointer closes that gap and additionally keeps the component
        // alive for the duration of the Lua call.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            // Re-check everything here, not only before enqueueing: this command runs one or
            // more frames later on the logic thread, by which time the app state may have been
            // torn down while isSimulating and getLuaScript() still looked fine at enqueue time.
            if (false == this->isSimulating)
            {
                return;
            }

            if (false == this->editAcceptedClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                luabind::call_function<void>(this->editAcceptedClosureFunction);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUITextComponent] Caught error in 'reactOnEditAccepted' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void MyGUITextComponent::setCaption(const Ogre::String& caption)
    {
        // The shown text is translated (TranslationModule), the caption attribute stays English
        const Ogre::String shownCaption = TranslationModule::getInstance()->translate(caption);
        const bool translated = shownCaption != caption;

        // https://stackoverflow.com/questions/12103445/using-in-a-string-as-literal-instead-of-an-escape
        Ogre::String tempString = shownCaption;
        size_t found = tempString.find("\n");
        size_t found2 = tempString.find("\\n");
        if (Ogre::String::npos != found && Ogre::String::npos == found2)
        {
            tempString.erase(found, 1);
            // Add second backslash, so that my gui can detect it (\\n)
            tempString.insert(found, "\\n");
        }

        // Attention: a translated text must not land in the attribute, else the scene would be saved in German
        if (false == translated)
        {
        this->caption->setValue(tempString);
        }
        else
        {
            this->caption->setValue(caption);
        }

        if (nullptr != this->widget)
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, tempString, translated]()
            {
                widget->castType<MyGUI::EditBox>()->setCaptionWithReplacing(tempString);
                if (false == translated)
                {
                this->caption->setValue(widget->castType<MyGUI::EditBox>()->getCaption());
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setCaption");
        }
    }

    Ogre::String MyGUITextComponent::getCaption(void) const
    {
        if (nullptr != this->widget)
        {
            return widget->castType<MyGUI::EditBox>()->getCaption();
        }
        return this->caption->getString();
    }

    void MyGUITextComponent::setFontHeight(unsigned int fontHeight)
    {
        this->fontHeight->setValue(fontHeight);
        if (nullptr == this->widget)
        {
            return;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, fontHeight]()
        {
            this->fontHeight->setValue(MyGUIUtilities::getInstance()->setFontSize(this->widget->castType<MyGUI::EditBox>(false), fontHeight));
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setFontHeight");
    }

    // widget->castType<MyGUI::EditBox>()->setEditMultiLine
    // widget->castType<MyGUI::EditBox>()-setCaptionWithReplacing(...) for button, checkbox too

    unsigned int MyGUITextComponent::getFontHeight(void) const
    {
        return this->fontHeight->getUInt();
    }

    void MyGUITextComponent::setTextAlign(const Ogre::String& align)
    {
        this->textAlign->setListSelectedValue(align);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, align]()
            {
                this->widget->castType<MyGUI::EditBox>()->setTextAlign(this->mapStringToAlign(align));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setTextAlign");
        }
    }

    Ogre::String MyGUITextComponent::getTextAlign(void) const
    {
        return this->textAlign->getListSelectedValue();
    }

    void MyGUITextComponent::setTextOffset(const Ogre::Vector2& textOffset)
    {
        this->textOffset->setValue(textOffset);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textOffset]()
            {
                this->widget->castType<MyGUI::EditBox>()->setTextOffset(MyGUIUtilities::getInstance()->getScaledTextOffset(textOffset));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setTextOffset");
        }
    }

    Ogre::Vector2 MyGUITextComponent::getTextOffset(void) const
    {
        return this->textOffset->getVector2();
    }

    void MyGUITextComponent::setTextColor(const Ogre::Vector4& textColor)
    {
        this->textColor->setValue(textColor);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textColor]()
            {
                this->widget->castType<MyGUI::EditBox>()->setTextColour(MyGUI::Colour(textColor.x, textColor.y, textColor.z, textColor.w));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setTextColor");
        }
    }

    Ogre::Vector4 MyGUITextComponent::getTextColor(void) const
    {
        return this->textColor->getVector4();
    }

    void MyGUITextComponent::setReadOnly(bool readOnly)
    {
        this->readOnly->setValue(readOnly);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, readOnly]()
            {
                // setEditStatic: ReadOnly and text cannot be selected
                this->widget->castType<MyGUI::EditBox>()->setEditStatic(readOnly);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setReadOnly");
        }
    }

    bool MyGUITextComponent::getReadOnly(void) const
    {
        return this->readOnly->getBool();
    }

    void MyGUITextComponent::setMultiLine(bool multiLine)
    {
        this->multiLine->setValue(multiLine);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, multiLine]()
            {
                this->widget->castType<MyGUI::EditBox>()->setEditMultiLine(multiLine);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setMultiLine");

            this->multiLine->addUserData(GameObject::AttrActionNeedRefresh());
            if (true == multiLine)
            {
                this->caption->addUserData(GameObject::AttrActionMultiLine());
            }
        }
    }

    bool MyGUITextComponent::getMultiLine(void) const
    {
        return this->multiLine->getBool();
    }

    void MyGUITextComponent::setWordWrap(bool wordWrap)
    {
        this->wordWrap->setValue(wordWrap);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, wordWrap]()
            {
                this->widget->castType<MyGUI::EditBox>()->setEditWordWrap(wordWrap);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setWordWrap");
        }
    }

    bool MyGUITextComponent::getWordWrap(void) const
    {
        return this->wordWrap->getBool();
    }

    void MyGUITextComponent::reactOnEditTextChanged(luabind::object closureFunction)
    {
        this->editTextChangedClosureFunction = closureFunction;
    }

    void MyGUITextComponent::reactOnEditAccepted(luabind::object closureFunction)
    {
        this->editAcceptedClosureFunction = closureFunction;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIButtonComponent::MyGUIButtonComponent() :
        MyGUIComponent(),
        caption(new Variant(MyGUIButtonComponent::AttrCaption(), "My Text", this->attributes)),
        fontHeight(new Variant(MyGUIButtonComponent::AttrFontHeight(), static_cast<unsigned int>(21), this->attributes)),
        textAlign(new Variant(MyGUIButtonComponent::AttrTextAlign(), {"HCenter", "Center", "Left", "Right", "HStretch", "Top", "Bottom", "VStretch", "Stretch", "Default"}, this->attributes)),
        textOffset(new Variant(MyGUIButtonComponent::AttrTextOffset(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        textColor(new Variant(MyGUIButtonComponent::AttrTextColor(), Ogre::Vector4(0.0f, 0.0f, 0.0, 1.0f), this->attributes)),
        focusable(new Variant(MyGUIButtonComponent::AttrFocusable(), false, this->attributes))
    {
        std::vector<Ogre::String> skins({"Button", "ButtonExpandSkin", "ButtonAcceptSkin", "ButtonLeftSkin", "ButtonRightSkin", "ButtonUpSkin", "ButtonDownSkin", "WoodButton"});
        this->skin = new Variant(MyGUIComponent::AttrSkin(), skins, this->attributes);
        this->textColor->addUserData(GameObject::AttrActionColorDialog());
        this->focusable->setDescription("Whether this button can be reached with the gamepad or the keyboard. A MyGUIPadFocusComponent collects all focusable widgets "
                                        "and steps the focus from one to the next.");
    }

    MyGUIButtonComponent::~MyGUIButtonComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIButtonComponent] Destructor MyGUI button component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIButtonComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Caption")
        {
            this->setCaption(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FontHeight")
        {
            this->setFontHeight(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextAlign")
        {
            this->setTextAlign(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextOffset")
        {
            this->setTextOffset(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextColor")
        {
            this->setTextColor(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Focusable")
        {
            this->setFocusable(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIButtonComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUIButtonCompPtr clonedCompPtr(boost::make_shared<MyGUIButtonComponent>());

        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setCaption(this->caption->getString());
        clonedCompPtr->setFontHeight(this->fontHeight->getUInt());
        clonedCompPtr->setTextAlign(this->align->getListSelectedValue());
        clonedCompPtr->setTextOffset(this->textOffset->getVector2());
        clonedCompPtr->setTextColor(this->textColor->getVector4());
        clonedCompPtr->setFocusable(this->focusable->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUIButtonComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIButtonComponent] Init MyGUI button component for game object: " + this->gameObjectPtr->getName());

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey();

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);
                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIButtonComponent::postInit shared create");
            }
            else
            {
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            this->widget = nullptr;
            return MyGUIComponent::postInit();
        }

        if (true == this->createWidgetInParent)
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                    this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIButtonComponent::postInit");
        }

        this->setCaption(this->caption->getString());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());

        return MyGUIComponent::postInit();
    }

    void MyGUIButtonComponent::onActivated(void)
    {
        this->setCaption(this->caption->getString());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
    }

    void MyGUIButtonComponent::createAndRegisterSharedWidgetImpl(GameObjectController* gameObjectController, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, gameObjectController, key]()
        {
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            gameObjectController->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIButtonComponent::createAndRegisterSharedWidgetImpl");
    }

    void MyGUIButtonComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIButtonComponent::createOwnWidgetImpl");

        this->setCaption(this->caption->getString());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
    }

    void MyGUIButtonComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating)
        {
            MyGUI::Button* button = sender->castType<MyGUI::Button>();
            if (nullptr != button)
            {
                // Call also function in lua script, if it does exist in the lua script component
                if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
                {
                    auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

                    if (false == closureListPtr->empty())
                    {
                        // Capture the caption ONCE, right here, before any closure runs -
                        // not inside the loop below. Multiple Lua scripts can each
                        // register their own closure on the same button and each
                        // independently check the caption to decide whether THIS click
                        // is "theirs" (e.g. "Land" vs "Take Off"). If every closure
                        // instead re-queried button->getCaption() live, a closure that
                        // runs first and changes the caption as a side effect would
                        // make the NEXT closure - for this SAME click - see the NEW
                        // caption instead of the one that was actually showing when the
                        // user clicked, causing it to fire when it shouldn't (or not
                        // fire when it should). Snapshotting once and handing the same
                        // value to every closure removes the execution-order dependency
                        // entirely: every listener for this click agrees on what state
                        // the button was in when it was clicked, regardless of what any
                        // other listener does in response.
                        const Ogre::String clickedCaption = button->getCaption().asUTF8();

                        NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr, clickedCaption]()
                        {
                            if (false == this->isSimulating)
                            {
                                return;
                            }
                            // Copy happens HERE on the logic thread — safe for luabind::object
                            auto closures = *closureListPtr;

                            for (const auto& closure : closures)
                            {
                                if (false == closure.is_valid())
                                {
                                    continue;
                                }
                                try
                                {
                                    luabind::call_function<void>(closure, clickedCaption);
                                }
                                catch (luabind::error& error)
                                {
                                    luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                                    std::stringstream msg;
                                    msg << errorMsg;
                                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIButtonComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                                }
                            }
                        };
                        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                    }
                }
                else
                {
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[LuaScript] Could not process 'reactOnMouseButtonClick' because the given game object: " + this->gameObjectPtr->getName() + " has no lua script component!");
                }
            }
        }
    }

    bool MyGUIButtonComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUIButtonComponent::disconnect(void)
    {
        // this->setCaption(this->caption->getString());

        return MyGUIComponent::disconnect();
    }

    void MyGUIButtonComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUIButtonComponent::AttrCaption() == attribute->getName())
        {
            this->setCaption(attribute->getString());
        }
        else if (MyGUIButtonComponent::AttrFontHeight() == attribute->getName())
        {
            this->setFontHeight(attribute->getUInt());
        }
        else if (MyGUIButtonComponent::AttrTextAlign() == attribute->getName())
        {
            this->setTextAlign(attribute->getListSelectedValue());
        }
        else if (MyGUIButtonComponent::AttrTextOffset() == attribute->getName())
        {
            this->setTextOffset(attribute->getVector2());
        }
        else if (MyGUIButtonComponent::AttrTextColor() == attribute->getName())
        {
            this->setTextColor(attribute->getVector4());
        }
        else if (MyGUIButtonComponent::AttrFocusable() == attribute->getName())
        {
            this->setFocusable(attribute->getBool());
        }
    }

    void MyGUIButtonComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Caption"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->caption->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FontHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fontHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextAlign"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textAlign->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textOffset->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Focusable"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->focusable->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIButtonComponent::getClassName(void) const
    {
        return "MyGUIButtonComponent";
    }

    Ogre::String MyGUIButtonComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUIButtonComponent::onChangeSkin(void)
    {
        this->setCaption(this->caption->getString());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextColor(this->textColor->getVector4());
    }

    void MyGUIButtonComponent::setCaption(const Ogre::String& caption)
    {
        this->caption->setValue(caption);
        if (nullptr != this->widget)
        {
            // The shown text is translated (TranslationModule), the caption attribute stays English
            const Ogre::String shownCaption = TranslationModule::getInstance()->translate(caption);
            GraphicsModule::RenderCommand renderCommand = [this, shownCaption]()
            {
                this->widget->castType<MyGUI::Button>()->setCaptionWithReplacing(shownCaption);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIButtonComponent::setCaption");
        }
    }

    Ogre::String MyGUIButtonComponent::getCaption(void) const
    {
        return this->caption->getString();
    }

    void MyGUIButtonComponent::setFontHeight(unsigned int fontHeight)
    {
        this->fontHeight->setValue(fontHeight);
        if (nullptr == this->widget)
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this, fontHeight]()
        {
            this->fontHeight->setValue(MyGUIUtilities::getInstance()->setFontSize(this->widget->castType<MyGUI::Button>(false), fontHeight));
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setFontHeight");
    }

    unsigned int MyGUIButtonComponent::getFontHeight(void) const
    {
        return this->fontHeight->getUInt();
    }

    void MyGUIButtonComponent::setTextAlign(const Ogre::String& align)
    {
        this->textAlign->setListSelectedValue(align);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, align]()
            {
                this->widget->castType<MyGUI::TextBox>()->setTextAlign(this->mapStringToAlign(align));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setTextAlign");
        }
    }

    Ogre::String MyGUIButtonComponent::getTextAlign(void) const
    {
        return this->textAlign->getListSelectedValue();
    }

    void MyGUIButtonComponent::setTextOffset(const Ogre::Vector2& textOffset)
    {
        this->textOffset->setValue(textOffset);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textOffset]()
            {
                this->widget->castType<MyGUI::TextBox>()->setTextOffset(MyGUIUtilities::getInstance()->getScaledTextOffset(textOffset));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setTextOffset");
        }
    }

    Ogre::Vector2 MyGUIButtonComponent::getTextOffset(void) const
    {
        return this->textOffset->getVector2();
    }

    void MyGUIButtonComponent::setTextColor(const Ogre::Vector4& textColor)
    {
        this->textColor->setValue(textColor);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textColor]()
            {
                this->widget->castType<MyGUI::TextBox>()->setTextColour(MyGUI::Colour(textColor.x, textColor.y, textColor.z, textColor.w));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUITextComponent::setTextColor");
        }
    }

    Ogre::Vector4 MyGUIButtonComponent::getTextColor(void) const
    {
        return this->textColor->getVector4();
    }

    void MyGUIButtonComponent::setFocusable(bool focusable)
    {
        this->focusable->setValue(focusable);
    }

    bool MyGUIButtonComponent::getFocusable(void) const
    {
        return this->focusable->getBool();
    }

    bool MyGUIButtonComponent::isFocusable(void) const
    {
        return this->focusable->getBool();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUICheckBoxComponent::MyGUICheckBoxComponent() :
        MyGUIComponent(),
        caption(new Variant(MyGUICheckBoxComponent::AttrCaption(), "My Text", this->attributes)),
        checked(new Variant(MyGUICheckBoxComponent::AttrChecked(), false, this->attributes)),
        fontHeight(new Variant(MyGUICheckBoxComponent::AttrFontHeight(), static_cast<unsigned int>(21), this->attributes)),
        textAlign(new Variant(MyGUICheckBoxComponent::AttrTextAlign(), {"HCenter", "Center", "Left", "Right", "HStretch", "Top", "Bottom", "VStretch", "Stretch", "Default"}, this->attributes)),
        textOffset(new Variant(MyGUICheckBoxComponent::AttrTextOffset(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        textColor(new Variant(MyGUICheckBoxComponent::AttrTextColor(), Ogre::Vector4(0.0f, 0.0f, 0.0, 1.0f), this->attributes)),
        focusable(new Variant(MyGUICheckBoxComponent::AttrFocusable(), false, this->attributes))
    {
        std::vector<Ogre::String> skins({"CheckBox", "WoodCheckBox"});

        this->skin = new Variant(MyGUIComponent::AttrSkin(), skins, this->attributes);
        this->textColor->addUserData(GameObject::AttrActionColorDialog());
        this->focusable->setDescription("Whether this check box can be reached with the gamepad or the keyboard. A MyGUIPadFocusComponent collects all focusable widgets "
                                        "and steps the focus from one to the next. Confirm toggles the check box.");
    }

    MyGUICheckBoxComponent::~MyGUICheckBoxComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUICheckBoxComponent] Destructor MyGUI checkbox component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUICheckBoxComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Caption")
        {
            this->setCaption(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Checked")
        {
            this->setChecked(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FontHeight")
        {
            this->setFontHeight(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextAlign")
        {
            this->setTextAlign(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextOffset")
        {
            this->setTextOffset(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextColor")
        {
            this->setTextColor(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional and the last property, so that older scenes without it still load.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Focusable")
        {
            this->setFocusable(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUICheckBoxComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUICheckBoxCompPtr clonedCompPtr(boost::make_shared<MyGUICheckBoxComponent>());

        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setCaption(this->caption->getString());
        clonedCompPtr->setChecked(this->checked->getBool());
        clonedCompPtr->setFontHeight(this->fontHeight->getUInt());
        clonedCompPtr->setTextAlign(this->align->getListSelectedValue());
        clonedCompPtr->setTextOffset(this->textOffset->getVector2());
        clonedCompPtr->setTextColor(this->textColor->getVector4());
        clonedCompPtr->setFocusable(this->focusable->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUICheckBoxComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUICheckBoxComponent] Init MyGUI checkbox component for game object: " + this->gameObjectPtr->getName());

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey();

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);
                    // CheckBox uses Button with state-check enabled
                    w->castType<MyGUI::Button>()->setStateCheck(false);
                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUICheckBoxComponent::postInit shared create");
            }
            else
            {
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            this->widget = nullptr;
            return MyGUIComponent::postInit();
        }

        if (true == this->createWidgetInParent)
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                    this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUICheckBoxComponent::postInit");
        }

        this->setCaption(this->caption->getString());
        this->setChecked(this->checked->getBool());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());

        return MyGUIComponent::postInit();
    }

    void MyGUICheckBoxComponent::onActivated(void)
    {
        this->setCaption(this->caption->getString());
        this->setChecked(this->checked->getBool());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
    }

    void MyGUICheckBoxComponent::createAndRegisterSharedWidgetImpl(GameObjectController* gameObjectController, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, gameObjectController, key]()
        {
            // CheckBox is a MyGUI::Button with StateCheck=true
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

            w->castType<MyGUI::Button>()->setStateCheck(this->checked->getBool());
            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            gameObjectController->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUICheckBoxComponent::createAndRegisterSharedWidgetImpl");
    }

    void MyGUICheckBoxComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Button>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUICheckBoxComponent::createOwnWidgetImpl");

        this->setCaption(this->caption->getString());
        this->setChecked(this->checked->getBool());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
    }

    void MyGUICheckBoxComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating)
        {
            MyGUI::Button* button = sender->castType<MyGUI::Button>();
            if (nullptr != button)
            {
                // A MyGUI button does not toggle its check state by itself, so a click never changed the check box. It is toggled here,
                // on the render thread, where this callback runs. The variant follows on the logic thread, before the closures are called,
                // so that getChecked() in a closure already returns the new state.
                const bool newChecked = !button->getStateCheck();
                button->setStateCheck(newChecked);

                NOWA::AppStateManager::LogicCommand checkedCommand = [this, newChecked]()
                {
                    if (false == this->isSimulating)
                    {
                        return;
                    }
                    this->checked->setValue(newChecked);
                };
                NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(checkedCommand));

                // Call also function in lua script, if it does exist in the lua script component
                if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
                {
                    auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

                    if (false == closureListPtr->empty())
                    {
                        NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr]()
                        {
                            if (false == this->isSimulating)
                            {
                                return;
                            }
                            // Copy happens HERE on the logic thread — safe for luabind::object
                            auto closures = *closureListPtr;

                            for (const auto& closure : closures)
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
                                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUICheckBoxComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                                }
                            }
                        };
                        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                    }
                }
            }
        }
    }

    bool MyGUICheckBoxComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUICheckBoxComponent::disconnect(void)
    {
        // this->setCaption(this->caption->getString());

        return MyGUIComponent::disconnect();
    }

    void MyGUICheckBoxComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUICheckBoxComponent::AttrCaption() == attribute->getName())
        {
            this->setCaption(attribute->getString());
        }
        else if (MyGUICheckBoxComponent::AttrChecked() == attribute->getName())
        {
            this->setChecked(attribute->getBool());
        }
        else if (MyGUICheckBoxComponent::AttrFontHeight() == attribute->getName())
        {
            this->setFontHeight(attribute->getUInt());
        }
        else if (MyGUICheckBoxComponent::AttrTextAlign() == attribute->getName())
        {
            this->setTextAlign(attribute->getListSelectedValue());
        }
        else if (MyGUICheckBoxComponent::AttrTextOffset() == attribute->getName())
        {
            this->setTextOffset(attribute->getVector2());
        }
        else if (MyGUICheckBoxComponent::AttrTextColor() == attribute->getName())
        {
            this->setTextColor(attribute->getVector4());
        }
        else if (MyGUICheckBoxComponent::AttrFocusable() == attribute->getName())
        {
            this->setFocusable(attribute->getBool());
        }
    }

    void MyGUICheckBoxComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Caption"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->caption->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Checked"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->checked->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FontHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fontHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextAlign"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textAlign->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textOffset->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Focusable"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->focusable->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUICheckBoxComponent::getClassName(void) const
    {
        return "MyGUICheckBoxComponent";
    }

    Ogre::String MyGUICheckBoxComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUICheckBoxComponent::onChangeSkin(void)
    {
        this->setCaption(this->caption->getString());
        this->setChecked(this->checked->getBool());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextColor(this->textColor->getVector4());
    }

    void MyGUICheckBoxComponent::setCaption(const Ogre::String& caption)
    {
        this->caption->setValue(caption);
        if (nullptr != this->widget)
        {
            // The shown text is translated (TranslationModule), the caption attribute stays English
            const Ogre::String shownCaption = TranslationModule::getInstance()->translate(caption);
            GraphicsModule::RenderCommand renderCommand = [this, shownCaption]()
            {
                this->widget->castType<MyGUI::Button>()->setCaptionWithReplacing(shownCaption);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUICheckBoxComponent::setCaption");
        }
    }

    Ogre::String MyGUICheckBoxComponent::getCaption(void) const
    {
        return this->caption->getString();
    }

    void MyGUICheckBoxComponent::setChecked(bool checked)
    {
        this->checked->setValue(checked);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, checked]()
            {
                this->widget->castType<MyGUI::Button>()->setStateCheck(checked);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUICheckBoxComponent::setChecked");
        }
    }

    bool MyGUICheckBoxComponent::getChecked(void) const
    {
        return this->checked->getBool();
    }

    void MyGUICheckBoxComponent::setFontHeight(unsigned int fontHeight)
    {
        this->fontHeight->setValue(fontHeight);
        if (nullptr == this->widget)
        {
            return;
        }

        GraphicsModule::RenderCommand renderCommand = [this, fontHeight]()
        {
            this->fontHeight->setValue(MyGUIUtilities::getInstance()->setFontSize(this->widget->castType<MyGUI::TextBox>(false), fontHeight));
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUICheckBoxComponent::setFontHeight");
    }

    unsigned int MyGUICheckBoxComponent::getFontHeight(void) const
    {
        return this->fontHeight->getUInt();
    }

    void MyGUICheckBoxComponent::setTextAlign(const Ogre::String& align)
    {
        this->textAlign->setListSelectedValue(align);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, align]()
            {
                this->widget->castType<MyGUI::TextBox>()->setTextAlign(this->mapStringToAlign(align));
                // this->widget->_setAlign(this->widget->getSize(), this->widget->getSize());
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUICheckBoxComponent::setTextAlign");
        }
    }

    Ogre::String MyGUICheckBoxComponent::getTextAlign(void) const
    {
        return this->textAlign->getListSelectedValue();
    }

    void MyGUICheckBoxComponent::setTextOffset(const Ogre::Vector2& textOffset)
    {
        this->textOffset->setValue(textOffset);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textOffset]()
            {
                this->widget->castType<MyGUI::TextBox>()->setTextOffset(MyGUIUtilities::getInstance()->getScaledTextOffset(textOffset));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUICheckBoxComponent::setTextOffset");
        }
    }

    Ogre::Vector2 MyGUICheckBoxComponent::getTextOffset(void) const
    {
        return this->textOffset->getVector2();
    }

    void MyGUICheckBoxComponent::setTextColor(const Ogre::Vector4& textColor)
    {
        this->textColor->setValue(textColor);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textColor]()
            {
                this->widget->castType<MyGUI::TextBox>()->setTextColour(MyGUI::Colour(textColor.x, textColor.y, textColor.z, textColor.w));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUICheckBoxComponent::setTextColor");
        }
    }

    Ogre::Vector4 MyGUICheckBoxComponent::getTextColor(void) const
    {
        return this->textColor->getVector4();
    }

    void MyGUICheckBoxComponent::setFocusable(bool focusable)
    {
        this->focusable->setValue(focusable);
    }

    bool MyGUICheckBoxComponent::getFocusable(void) const
    {
        return this->focusable->getBool();
    }

    bool MyGUICheckBoxComponent::isFocusable(void) const
    {
        return this->focusable->getBool();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIImageBoxComponent::MyGUIImageBoxComponent() :
        MyGUIComponent(),
        rotatingSkin(nullptr),
        pickingMask(nullptr),
        imageFileName(new Variant(MyGUIImageBoxComponent::AttrImageFileName(), "NOWA_1D.png", this->attributes)),
        center(new Variant(MyGUIImageBoxComponent::AttrCenter(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        angle(new Variant(MyGUIImageBoxComponent::AttrAngle(), 0.0f, this->attributes)),
        rotationSpeed(new Variant(MyGUIImageBoxComponent::AttrRotationSpeed(), 0.0f, this->attributes)),
        usePickingMask(new Variant(MyGUIImageBoxComponent::AttrUsePickingMask(), true, this->attributes))
    {
        std::vector<Ogre::String> skins({"ImageBox", "RotatingSkin"});
        this->skin = new Variant(MyGUIComponent::AttrSkin(), {skins}, this->attributes);

        this->imageFileName->addUserData(GameObject::AttrActionFileOpenDialog(), "images");
        this->imageFileName->setDescription("Sets the image.");

        this->usePickingMask->setDescription("Sets whether to use pixel exact picking mask for mouse events or not. If set to true, transparent areas will not be clickable.");

        this->layer->setListSelectedValue("Back");
    }

    MyGUIImageBoxComponent::~MyGUIImageBoxComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIImageBoxComponent] Destructor MyGUI image box component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIImageBoxComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ImageFileName")
        {
            this->setImageFileName(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Center")
        {
            this->setCenter(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Angle")
        {
            this->setAngle(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RotationSpeed")
        {
            this->setRotationSpeed(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == MyGUIImageBoxComponent::AttrUsePickingMask())
        {
            this->usePickingMask->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return success;
    }

    GameObjectCompPtr MyGUIImageBoxComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUIImageBoxCompPtr clonedCompPtr(boost::make_shared<MyGUIImageBoxComponent>());

        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setUsePickingMask(this->usePickingMask->getBool());
        clonedCompPtr->setImageFileName(this->imageFileName->getString());
        clonedCompPtr->setCenter(this->center->getVector2());
        clonedCompPtr->setAngle(this->angle->getReal());
        clonedCompPtr->setRotationSpeed(this->rotationSpeed->getReal());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUIImageBoxComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIImageBoxComponent] Init MyGUI image box component for game object: " + this->gameObjectPtr->getName());

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey();

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ImageBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

                    // Set up rotatingSkin if applicable
                    MyGUI::ISubWidget* main = w->getSubWidgetMain();
                    if (nullptr != main && "RotatingSkin" == this->skin->getListSelectedValue())
                    {
                        this->rotatingSkin = main->castType<MyGUI::RotatingSkin>();
                    }

                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIImageBoxComponent::postInit shared create");
            }
            else
            {
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            this->widget = nullptr;
            return MyGUIComponent::postInit();
        }

        if (true == this->createWidgetInParent)
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ImageBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                    this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIImageBoxComponent::postInit");
        }

        // Attention: getSubWidgetMain() and castType() are MyGUI calls and belong on the render
        // thread. Also, the old code logged the nullptr case and then dereferenced 'main' anyway
        // on the next line - a guaranteed null dereference whenever MyGUI_Media is missing from
        // resources.cfg, i.e. exactly in the situation the log message warns about.
        NOWA::GraphicsModule::RenderCommand subWidgetCommand = [this]()
        {
            MyGUI::ISubWidget* main = this->widget->getSubWidgetMain();
            if (nullptr == main)
            {
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIImageBoxComponent] Error: Could not get MyGUI sub widget. Check resources.cfg for MyGUI_Media.");
                return;
            }

            if ("RotatingSkin" == this->skin->getListSelectedValue())
            {
                this->rotatingSkin = main->castType<MyGUI::RotatingSkin>();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(subWidgetCommand), "MyGUIImageBoxComponent::postInit subWidget");

        this->setUsePickingMask(this->usePickingMask->getBool());
        this->setImageFileName(this->imageFileName->getString());
        this->setCenter(this->center->getVector2());
        this->setAngle(this->angle->getReal());
        this->setRotationSpeed(this->rotationSpeed->getReal());

        return MyGUIComponent::postInit();
    }

    void MyGUIImageBoxComponent::onActivated(void)
    {
        // Re-apply image-specific content to the shared widget (this->widget is valid here)
        this->setUsePickingMask(this->usePickingMask->getBool());
        this->setImageFileName(this->imageFileName->getString());
        this->setCenter(this->center->getVector2());
        this->setAngle(this->angle->getReal());
        this->setRotationSpeed(this->rotationSpeed->getReal());
    }

    void MyGUIImageBoxComponent::createAndRegisterSharedWidgetImpl(GameObjectController* gameObjectController, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, gameObjectController, key]()
        {
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ImageBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

            MyGUI::ISubWidget* main = w->getSubWidgetMain();
            if (nullptr != main && "RotatingSkin" == this->skin->getListSelectedValue())
            {
                this->rotatingSkin = main->castType<MyGUI::RotatingSkin>();
            }

            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            gameObjectController->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIImageBoxComponent::createAndRegisterSharedWidgetImpl");
    }

    void MyGUIImageBoxComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ImageBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            MyGUI::ISubWidget* main = this->widget->getSubWidgetMain();
            if (nullptr != main && "RotatingSkin" == this->skin->getListSelectedValue())
            {
                this->rotatingSkin = main->castType<MyGUI::RotatingSkin>();
            }

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIImageBoxComponent::createOwnWidgetImpl");

        this->setUsePickingMask(this->usePickingMask->getBool());
        this->setImageFileName(this->imageFileName->getString());
        this->setCenter(this->center->getVector2());
        this->setAngle(this->angle->getReal());
        this->setRotationSpeed(this->rotationSpeed->getReal());
    }

    void MyGUIImageBoxComponent::update(Ogre::Real dt, bool notSimulating)
    {
        MyGUIComponent::update(dt, notSimulating);

        if (false == notSimulating)
        {
            if (nullptr == this->rotatingSkin)
            {
                return;
            }

            Ogre::Real tempRotationSpeed = this->rotationSpeed->getReal();
            if (0.0f != tempRotationSpeed)
            {
                this->angle->setValue(0.0f);

                Ogre::Real tempRadian = this->rotatingSkin->getAngle() + (MathHelper::getInstance()->degreeAngleToRadian(tempRotationSpeed) * dt);
                if (tempRadian >= Ogre::Math::TWO_PI)
                {
                    tempRadian = 0.0f;
                }
                auto closureFunction = [this, tempRadian](Ogre::Real renderDt)
                {
                    this->rotatingSkin->setAngle(tempRadian);
                };
                Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
            }
        }
    }

    void MyGUIImageBoxComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
#if 0
		if (true == this->isSimulating)
		{
			MyGUI::ImageBox* imageBox = sender->castType<MyGUI::ImageBox>();
			if (nullptr != imageBox)
			{
				this->callMousePressLuaFunction();
			}
		}
#endif
    }

    void MyGUIImageBoxComponent::callMousePressLuaFunction(void)
    {
        // Call also function in lua script, if it does exist in the lua script component
        if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
        {
            auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

            if (false == closureListPtr->empty())
            {
                NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr]()
                {
                    if (false == this->isSimulating)
                    {
                        return;
                    }
                    // Copy happens HERE on the logic thread — safe for luabind::object
                    auto closures = *closureListPtr;

                    for (const auto& closure : closures)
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
                            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIImageBoxComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                        }
                    }
                };
                NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
            }
        }
    }

    void MyGUIImageBoxComponent::mouseButtonPressed(MyGUI::Widget* _sender, int _left, int _top, MyGUI::MouseButton _id)
    {
        MyGUIComponent::mouseButtonPressed(_sender, _left, _top, _id);

        if (true == this->isSimulating)
        {
            if (true == this->usePickingMask->getBool())
            {
                MyGUI::IntPoint mousePosition(_left, _top);
                MyGUI::IntCoord imageCoord = _sender->castType<MyGUI::ImageBox>()->getAbsoluteCoord();

                // Get the size of the widget and image
                int widgetWidth = imageCoord.width;
                int widgetHeight = imageCoord.height;
                int imageWidth = this->widget->castType<MyGUI::ImageBox>()->getImageSize().width;
                int imageHeight = this->widget->castType<MyGUI::ImageBox>()->getImageSize().height;

                // Scale the mouse position to match the image's size
                int scaledX = (mousePosition.left - imageCoord.left) * imageWidth / widgetWidth;
                int scaledY = (mousePosition.top - imageCoord.top) * imageHeight / widgetHeight;

                // Attention: pickingMask is allocated only by setUsePickingMask(true), so the
                // variant being true does not guarantee the pointer is valid - check it.
                // Check the picking mask using the scaled coordinates
                if (nullptr != this->pickingMask && true == this->pickingMask->pick(MyGUI::IntPoint(scaledX, scaledY)))
                {
                    // std::cout << "Clickable area clicked!" << std::endl;
                    this->callMousePressLuaFunction();
                }
                else
                {
                    // TODO: What here?
                    // std::cout << "Clicked on a transparent area!" << std::endl;
                }
            }
            else
            {
                this->callMousePressLuaFunction();
            }
        }
    }

    bool MyGUIImageBoxComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUIImageBoxComponent::disconnect(void)
    {
        // this->setImageFileName(this->imageFileName->getString());

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        return MyGUIComponent::disconnect();
    }

    void MyGUIImageBoxComponent::onRemoveComponent(void)
    {
        MyGUIComponent::onRemoveComponent();

        if (nullptr != this->pickingMask)
        {
            delete this->pickingMask;
            this->pickingMask = nullptr;
        }
    }

    void MyGUIImageBoxComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUIImageBoxComponent::AttrImageFileName() == attribute->getName())
        {
            this->setImageFileName(attribute->getString());
        }
        else if (MyGUIImageBoxComponent::AttrCenter() == attribute->getName())
        {
            this->setCenter(attribute->getVector2());
        }
        else if (MyGUIImageBoxComponent::AttrAngle() == attribute->getName())
        {
            this->setAngle(attribute->getReal());
        }
        else if (MyGUIImageBoxComponent::AttrRotationSpeed() == attribute->getName())
        {
            this->setRotationSpeed(attribute->getReal());
        }
        else if (MyGUIImageBoxComponent::AttrUsePickingMask() == attribute->getName())
        {
            this->setUsePickingMask(attribute->getBool());
        }
    }

    void MyGUIImageBoxComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ImageFileName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->imageFileName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Center"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->center->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Angle"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->angle->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RotationSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rotationSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UsePickingMask"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->usePickingMask->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIImageBoxComponent::getClassName(void) const
    {
        return "MyGUIImageBoxComponent";
    }

    Ogre::String MyGUIImageBoxComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUIImageBoxComponent::onChangeSkin(void)
    {
        MyGUI::ISubWidget* main = this->widget->getSubWidgetMain();
        if (nullptr == main)
        {
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[EngineResourceListener] Error: Could not get MyGUI object. Check the resources.cfg, whether 'FileSystem=../../media/MyGUI_Media' is missing!");
            // throw Ogre::Exception(Ogre::Exception::ERR_ITEM_NOT_FOUND, "[EngineResourceListener] Error: Could not get MyGUI object. Check the resources.cfg, whether 'FileSystem=../../media/MyGUI_Media' is missing!\n", "NOWA");
        }

        if ("RotatingSkin" == this->skin->getListSelectedValue())
        {
            this->rotatingSkin = main->castType<MyGUI::RotatingSkin>();
        }

        this->setImageFileName(this->imageFileName->getString());
        this->setCenter(this->center->getVector2());
        this->setAngle(this->angle->getReal());
        this->setRotationSpeed(this->rotationSpeed->getReal());
    }

    void MyGUIImageBoxComponent::setCommonWidget(bool enable)
    {
        if (false == enable)
        {
            // Clear rotatingSkin pointer before base destroys the widget
            this->rotatingSkin = nullptr;
        }
        MyGUIComponent::setCommonWidget(enable);
    }

    void MyGUIImageBoxComponent::setImageFileName(const Ogre::String& imageFileName)
    {
        this->imageFileName->setValue(imageFileName);
        if (nullptr != this->widget)
        {
            // A path on disk (e.g. the screenshot of a save game) is no resource name. The save game folder is no resource location, MyGUI
            // would not find the file there and the image box stayed empty. Such a file is loaded directly.
            bool isFileOnDisk = false;
            if (Ogre::String::npos != imageFileName.find_first_of("/\\"))
            {
                std::ifstream file(imageFileName.c_str(), std::ios::in | std::ios::binary);
                isFileOnDisk = file.good();
            }

            // Attention: setImageTexture() is a MyGUI call and must not run on the logic thread
            // - same class of race as MyGUIProgressBarComponent::setValue(), see the long
            // comment there.
            GraphicsModule::RenderCommand renderCommand = [this, imageFileName, isFileOnDisk]()
            {
                if (true == isFileOnDisk && false == createImageTextureFromFile(imageFileName))
                {
                    return;
                }
                this->widget->castType<MyGUI::ImageBox>()->setImageTexture(imageFileName);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIImageBoxComponent::setImageFileName");

            // The picking mask is pure CPU work on an Ogre::Image2 and touches no MyGUI state,
            // so it stays on the calling thread.
            // Attention: pickingMask is allocated only by setUsePickingMask(true). The variant
            // can be true while the pointer is still null (e.g. set through the variant rather
            // than through the setter), so it has to be checked here.
            // A file on disk gets no picking mask: loadFromAlpha looks the name up in a resource group and would only log an error.
            if (false == isFileOnDisk && true == this->usePickingMask->getBool() && nullptr != this->pickingMask)
            {
                // Create a custom picking mask based on the alpha channel using Ogre::Image2
                if (this->pickingMask->loadFromAlpha(imageFileName))
                {
                }
            }
        }
    }

    Ogre::String MyGUIImageBoxComponent::getImageFileName(void) const
    {
        return this->imageFileName->getString();
    }

    void MyGUIImageBoxComponent::setCenter(const Ogre::Vector2& center)
    {
        this->center->setValue(center);
        if (nullptr != this->rotatingSkin)
        {
            GraphicsModule::RenderCommand renderCommand = [this, center]()
            {
                // Attention: Here better this->rotatingSkin->getWidth()  * center.x etc. ?
                this->rotatingSkin->setCenter(MyGUI::IntPoint(static_cast<int>(center.x), static_cast<int>(center.y)));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIImageBoxComponent::setCenter");
        }
    }

    Ogre::Vector2 MyGUIImageBoxComponent::getCenter(void) const
    {
        return this->center->getVector2();
    }

    void MyGUIImageBoxComponent::setAngle(Ogre::Real angle)
    {
        this->angle->setValue(angle);
        if (nullptr != this->rotatingSkin)
        {
            GraphicsModule::RenderCommand renderCommand = [this, angle]()
            {
                // Attention: Here better this->rotatingSkin->getWidth()  * center.x etc. ?
                this->rotatingSkin->setAngle(MathHelper::getInstance()->degreeAngleToRadian(angle));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIImageBoxComponent::setAngle");
        }
    }

    Ogre::Real MyGUIImageBoxComponent::getAngle(void) const
    {
        return this->angle->getReal();
    }

    void MyGUIImageBoxComponent::setRotationSpeed(Ogre::Real rotationSpeed)
    {
        this->rotationSpeed->setValue(rotationSpeed);
    }

    Ogre::Real MyGUIImageBoxComponent::getRotationSpeed(void) const
    {
        return this->rotationSpeed->getReal();
    }

    void MyGUIImageBoxComponent::setUsePickingMask(bool usePickingMask)
    {
        this->usePickingMask->setValue(usePickingMask);

        if (true == usePickingMask)
        {
            if (nullptr == this->pickingMask)
            {
                pickingMask = new CustomPickingMask();
            }
        }
        else
        {
            if (nullptr != this->pickingMask)
            {
                delete this->pickingMask;
                this->pickingMask = nullptr;
            }
        }
    }

    bool MyGUIImageBoxComponent::getUsePickingMask(void) const
    {
        return this->usePickingMask->getBool();
    }

    MyGUI::RotatingSkin* MyGUIImageBoxComponent::getRotatingSkin(void) const
    {
        return this->rotatingSkin;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIProgressBarComponent::MyGUIProgressBarComponent() :
        MyGUIComponent(),
        value(new Variant(MyGUIProgressBarComponent::AttrValue(), static_cast<unsigned int>(0), this->attributes)),
        range(new Variant(MyGUIProgressBarComponent::AttrRange(), static_cast<unsigned int>(100), this->attributes)),
        flowDirection(new Variant(MyGUIProgressBarComponent::AttrFlowDirection(), {"LeftToRight", "RightToLeft", "TopToBottom", "BottomToTop"}, this->attributes))
    {
        std::vector<Ogre::String> skins({"ProgressBar", "ProgressBarFill", "ProgressValueBar", "ProgressValueBarTrail"});
        this->skin = new Variant(MyGUIComponent::AttrSkin(), skins, this->attributes);
    }

    MyGUIProgressBarComponent::~MyGUIProgressBarComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIProgressBarComponent] Destructor MyGUI progress bar component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIProgressBarComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Value")
        {
            this->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Range")
        {
            this->setRange(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FlowDirection")
        {
            this->setFlowDirection(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIProgressBarComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUIProgressBarCompPtr clonedCompPtr(boost::make_shared<MyGUIProgressBarComponent>());

        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setValue(this->value->getUInt());
        clonedCompPtr->setRange(this->range->getUInt());
        clonedCompPtr->setFlowDirection(this->flowDirection->getListSelectedValue());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUIProgressBarComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIProgressBarComponent] Init MyGUI progress bar component for game object: " + this->gameObjectPtr->getName());

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey();

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ProgressBar>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

                    // Order matters: range before value
                    w->castType<MyGUI::ProgressBar>()->setProgressRange(this->range->getUInt());
                    w->castType<MyGUI::ProgressBar>()->setProgressPosition(this->value->getUInt());

                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIProgressBarComponent::postInit shared create");
            }
            else
            {
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            this->widget = nullptr;
            return MyGUIComponent::postInit();
        }

        if (true == this->createWidgetInParent)
        {
            GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->widget =
                    MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ProgressBar>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                        this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIProgressBarComponent::postInit");
        }

        // Order is important: range before value
        this->setRange(this->range->getUInt());
        this->setValue(this->value->getUInt());
        this->setFlowDirection(this->flowDirection->getListSelectedValue());

        return MyGUIComponent::postInit();
    }

    void MyGUIProgressBarComponent::onActivated(void)
    {
        // Re-apply progress bar content to shared widget.
        // Order matters: range before value.
        this->setRange(this->range->getUInt());
        this->setValue(this->value->getUInt());
        this->setFlowDirection(this->flowDirection->getListSelectedValue());
    }

    void MyGUIProgressBarComponent::createAndRegisterSharedWidgetImpl(GameObjectController* gameObjectController, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, gameObjectController, key]()
        {
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ProgressBar>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

            // Range must be set before value
            w->castType<MyGUI::ProgressBar>()->setProgressRange(this->range->getUInt());
            w->castType<MyGUI::ProgressBar>()->setProgressPosition(this->value->getUInt());

            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            gameObjectController->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIProgressBarComponent::createAndRegisterSharedWidgetImpl");
    }

    void MyGUIProgressBarComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ProgressBar>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIProgressBarComponent::createOwnWidgetImpl");

        // Order matters: range before value
        this->setRange(this->range->getUInt());
        this->setValue(this->value->getUInt());
        this->setFlowDirection(this->flowDirection->getListSelectedValue());
    }

    void MyGUIProgressBarComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating)
        {
            MyGUI::ProgressBar* progressBar = sender->castType<MyGUI::ProgressBar>();
            if (nullptr != progressBar)
            {
                // Call also function in lua script, if it does exist in the lua script component
                if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
                {
                    auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

                    if (false == closureListPtr->empty())
                    {
                        NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr]()
                        {
                            if (false == this->isSimulating)
                            {
                                return;
                            }
                            // Copy happens HERE on the logic thread — safe for luabind::object
                            auto closures = *closureListPtr;

                            for (const auto& closure : closures)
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
                                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIProgressBarComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                                }
                            }
                        };
                        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                    }
                }
            }
        }
    }

    bool MyGUIProgressBarComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUIProgressBarComponent::disconnect(void)
    {
        // this->setCaption(this->caption->getString());

        return MyGUIComponent::disconnect();
    }

    void MyGUIProgressBarComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUIProgressBarComponent::AttrValue() == attribute->getName())
        {
            this->setValue(attribute->getUInt());
        }
        else if (MyGUIProgressBarComponent::AttrRange() == attribute->getName())
        {
            this->setRange(attribute->getUInt());
        }
        else if (MyGUIProgressBarComponent::AttrFlowDirection() == attribute->getName())
        {
            this->setFlowDirection(attribute->getListSelectedValue());
        }
    }

    void MyGUIProgressBarComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Value"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->value->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Range"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->range->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FlowDirection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flowDirection->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIProgressBarComponent::getClassName(void) const
    {
        return "MyGUIProgressBarComponent";
    }

    Ogre::String MyGUIProgressBarComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUIProgressBarComponent::onChangeSkin(void)
    {
        this->setRange(this->range->getUInt());
        this->setValue(this->value->getUInt());
        this->setFlowDirection(this->flowDirection->getListSelectedValue());
    }

    void MyGUIProgressBarComponent::setValue(unsigned int value)
    {
        if (value > this->range->getUInt())
        {
            if (nullptr != this->gameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIProgressBarComponent] Warning value: '" + Ogre::StringConverter::toString(value) + "' is higher as range: '" +
                                                                                       Ogre::StringConverter::toString(this->range->getUInt()) + "' for game object: " + this->gameObjectPtr->getName());
            }
        }
        this->value->setValue(value);
        if (nullptr != this->widget)
        {
            // Attention: The render command here is correct and stays, because every MyGUI call
            // has to happen on the render thread. But it is NOT what caused the crash inside
            // MyGUI::ProgressBar::updateTrack(). The real cause is a bug in MyGUI itself:
            //
            //   ProgressBar keeps its track child widgets in ProgressBar::mVectorTrack and
            //   creates them with mTrackPlace->createWidget<Widget>(). mTrackPlace is the skin
            //   child named "TrackPlace" (or the obsolete "Client").
            //   MyGUI::Widget::changeWidgetSkin() calls ProgressBar::shutdownOverride(), which
            //   only does "mTrackPlace = nullptr", and immediately afterwards
            //   Widget::shutdownWidgetSkinBase(), which destroys every skin child widget and
            //   recursively all of its children - so all track widgets die.
            //   mVectorTrack is NEVER cleared, by nobody, anywhere in MyGUI.
            //
            // The very next updateTrack() therefore walks a vector full of freed pointers and
            // calls a virtual method on them. With mEndPosition still 0 it takes the
            // "if ((0 == mRange) || (0 == mEndPosition))" branch and dies in
            // "iter->setVisible(false)" with an access violation while EXECUTING, because the
            // vtable pointer of the recycled heap block is garbage (0xcdcdcdcd fill).
            //
            // The fix belongs in MyGUI: MyGUI_ProgressBar.cpp, ProgressBar::shutdownOverride()
            // must destroy the widgets in mVectorTrack and clear the vector. On the NOWA side
            // MyGUIComponent::setSkin() no longer re-skins when the skin did not change, which
            // removes most of the occasions on which the MyGUI bug can be hit at all.
            //
            // enqueue (not enqueueAndWait) on purpose: this is typically driven per frame from
            // lua (e.g. an energy bar), so it must not block the logic thread. The queue is FIFO
            // and enqueue() executes inline when the caller already IS the render thread, so
            // onChangeSkin() - which runs inside MyGUIComponent::setSkin()'s render command and
            // calls setRange/setValue/setFlowDirection in that order - keeps its ordering.
            GraphicsModule::RenderCommand renderCommand = [this, value]()
            {
                this->widget->castType<MyGUI::ProgressBar>()->setProgressPosition(value);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIProgressBarComponent::setValue");
        }
    }

    unsigned int MyGUIProgressBarComponent::getValue(void) const
    {
        return this->value->getUInt();
    }

    void MyGUIProgressBarComponent::setRange(unsigned int range)
    {
        this->range->setValue(range);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, range]()
            {
                this->widget->castType<MyGUI::ProgressBar>()->setProgressRange(range);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIProgressBarComponent::setRange");
        }
    }

    unsigned int MyGUIProgressBarComponent::getRange(void) const
    {
        return this->range->getUInt();
    }

    void MyGUIProgressBarComponent::setFlowDirection(const Ogre::String& flowDirection)
    {
        this->flowDirection->setListSelectedValue(flowDirection);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, flowDirection]()
            {
                if ("LeftToRight" == flowDirection)
                {
                    widget->castType<MyGUI::ProgressBar>()->setFlowDirection(MyGUI::FlowDirection::LeftToRight);
                }
                else if ("RightToLeft" == flowDirection)
                {
                    widget->castType<MyGUI::ProgressBar>()->setFlowDirection(MyGUI::FlowDirection::RightToLeft);
                }
                else if ("TopToBottom" == flowDirection)
                {
                    widget->castType<MyGUI::ProgressBar>()->setFlowDirection(MyGUI::FlowDirection::TopToBottom);
                }
                else if ("BottomToTop" == flowDirection)
                {
                    widget->castType<MyGUI::ProgressBar>()->setFlowDirection(MyGUI::FlowDirection::BottomToTop);
                }

                /*widget->castType<MyGUI::ListBox>()->addItem(Ogre::String("Hallo"));
                widget->castType<MyGUI::ListBox>()->deleteItem(size_t index);
                widget->castType<MyGUI::ListBox>()->setItemNameAt(size_t index, string);
                widget->castType<MyGUI::ListBox>()->setRenderItemTexture(myguitexture);*/
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIProgressBarComponent::setFlowDirection");
        }
    }

    Ogre::String MyGUIProgressBarComponent::getFlowDirection(void) const
    {
        return this->flowDirection->getListSelectedValue();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIListBoxComponent::MyGUIListBoxComponent() :
        MyGUIComponent(),
        itemHeight(new Variant(MyGUIListBoxComponent::AttrItemHeight(), static_cast<unsigned int>(21), this->attributes)),
        fontHeight(new Variant(MyGUIListBoxComponent::AttrFontHeight(), static_cast<unsigned int>(20), this->attributes)),
        textAlign(new Variant(MyGUIListBoxComponent::AttrTextAlign(), {"HCenter", "Center", "Left", "Right", "HStretch", "Top", "Bottom", "VStretch", "Stretch", "Default"}, this->attributes)),
        textOffset(new Variant(MyGUIListBoxComponent::AttrTextOffset(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        textColor(new Variant(MyGUIListBoxComponent::AttrTextColor(), Ogre::Vector4(0.0f, 0.0f, 0.0, 1.0f), this->attributes)),
        itemCount(new Variant(MyGUIListBoxComponent::AttrItemCount(), 0, this->attributes)),
        focusable(new Variant(MyGUIListBoxComponent::AttrFocusable(), false, this->attributes))
    {
        std::vector<Ogre::String> skins({"ListBox", "ListBox_Dark", "ListBox2_Dark", "ListBox3_Dark", "WoodListBox"});
        // ATTENTION: ListBox3_Dark has no textbox, hence no items are shown
        this->skin = new Variant(MyGUIComponent::AttrSkin(), skins, this->attributes);

        this->textColor->addUserData(GameObject::AttrActionColorDialog());
        this->itemCount->addUserData(GameObject::AttrActionNeedRefresh());
        this->focusable->setDescription("Whether this list box can be reached with the gamepad or the keyboard. While it has the focus, UP / DOWN select the "
                                        "previous / next entry (reactOnSelected), at the first / last entry the focus moves on. Confirm accepts the selected entry (reactOnAccept).");
    }

    MyGUIListBoxComponent::~MyGUIListBoxComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIListBoxComponent] Destructor MyGUI list box component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIListBoxComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ItemHeight")
        {
            this->setItemHeight(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FontHeight")
        {
            this->setFontHeight(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextAlign")
        {
            this->setTextAlign(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextOffset")
        {
            this->setTextOffset(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextColor")
        {
            this->setTextColor(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ItemCount")
        {
            this->itemCount->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 1));
            propertyElement = propertyElement->next_sibling("property");
        }

        if (this->items.size() < this->itemCount->getUInt())
        {
            this->items.resize(this->itemCount->getUInt());
        }

        for (size_t i = 0; i < this->items.size(); i++)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Item" + Ogre::StringConverter::toString(i))
            {
                if (nullptr == this->items[i])
                {
                    this->items[i] = new Variant(MyGUIListBoxComponent::AttrItem() + Ogre::StringConverter::toString(i), XMLConverter::getAttrib(propertyElement, "data"), this->attributes);
                }
                else
                {
                    this->items[i]->setValue(XMLConverter::getAttrib(propertyElement, "data"));
                }
                propertyElement = propertyElement->next_sibling("property");
                this->items[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }

        // Optional and the last property, so that older scenes without it still load.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Focusable")
        {
            this->setFocusable(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIListBoxComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUIListBoxCompPtr clonedCompPtr(boost::make_shared<MyGUIListBoxComponent>());

        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setItemCount(this->itemCount->getUInt());
        for (unsigned int i = 0; i < this->itemCount->getUInt(); i++)
        {
            clonedCompPtr->setItemText(i, this->items[i]->getString());
        }

        clonedCompPtr->setItemHeight(this->itemHeight->getUInt());
        clonedCompPtr->setFontHeight(this->fontHeight->getUInt());
        clonedCompPtr->setTextAlign(this->align->getListSelectedValue());
        clonedCompPtr->setTextOffset(this->textOffset->getVector2());
        clonedCompPtr->setTextColor(this->textColor->getVector4());
        clonedCompPtr->setFocusable(this->focusable->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUIListBoxComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIListBoxComponent] Init MyGUI list box component for game object: " + this->gameObjectPtr->getName());

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey();

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ListBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

                    w->castType<MyGUI::ListBox>()->eventListMouseItemActivate += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listSelectAccept);
                    w->castType<MyGUI::ListBox>()->eventListSelectAccept += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listAccept);

                    for (size_t i = 0; i < this->itemCount->getUInt(); i++)
                    {
                        if (nullptr != this->items[i])
                        {
                            w->castType<MyGUI::ListBox>()->addItem(this->items[i]->getString());
                        }
                    }

                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIListBoxComponent::postInit shared create");
            }
            else
            {
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            this->widget = nullptr;
            return MyGUIComponent::postInit();
        }

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (true == this->createWidgetInParent)
            {
                this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ListBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                    this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            }

            if (nullptr != this->widget)
            {
                this->widget->castType<MyGUI::ListBox>()->eventListMouseItemActivate += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listSelectAccept);
                this->widget->castType<MyGUI::ListBox>()->eventListSelectAccept += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listAccept);
            }

            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                widget->castType<MyGUI::ListBox>()->addItem(this->items[i]->getString());
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIListBoxComponent::postInit");

        this->setColor(this->color->getVector4());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
        this->setItemHeight(this->itemHeight->getUInt());

        return MyGUIComponent::postInit();
    }

    void MyGUIListBoxComponent::onActivated(void)
    {
        // Re-wire events to this instance and repopulate items on the shared widget
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            if (nullptr == this->widget)
            {
                return;
            }

            // Re-wire events to current owner so callbacks go to the right component
            this->widget->castType<MyGUI::ListBox>()->eventListMouseItemActivate = MyGUI::newDelegate(this, &MyGUIListBoxComponent::listSelectAccept);
            this->widget->castType<MyGUI::ListBox>()->eventListSelectAccept = MyGUI::newDelegate(this, &MyGUIListBoxComponent::listAccept);

            // Clear existing items and repopulate from this instance's data
            this->widget->castType<MyGUI::ListBox>()->removeAllItems();
            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                if (nullptr != this->items[i])
                {
                    this->widget->castType<MyGUI::ListBox>()->addItem(this->items[i]->getString());
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIListBoxComponent::onActivated repopulate");

        // Apply styling
        this->setColor(this->color->getVector4());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
        this->setItemHeight(this->itemHeight->getUInt());
    }

    void MyGUIListBoxComponent::createAndRegisterSharedWidgetImpl(GameObjectController* gameObjectController, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, gameObjectController, key]()
        {
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ListBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

            // Wire events to first instance; re-wired on each activation via onActivated
            w->castType<MyGUI::ListBox>()->eventListMouseItemActivate += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listSelectAccept);
            w->castType<MyGUI::ListBox>()->eventListSelectAccept += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listAccept);

            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                if (nullptr != this->items[i])
                {
                    w->castType<MyGUI::ListBox>()->addItem(this->items[i]->getString());
                }
            }

            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            gameObjectController->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIListBoxComponent::createAndRegisterSharedWidgetImpl");
    }

    void MyGUIListBoxComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ListBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            this->widget->castType<MyGUI::ListBox>()->eventListMouseItemActivate += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listSelectAccept);
            this->widget->castType<MyGUI::ListBox>()->eventListSelectAccept += MyGUI::newDelegate(this, &MyGUIListBoxComponent::listAccept);

            this->widget->castType<MyGUI::ListBox>()->removeAllItems();
            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                if (nullptr != this->items[i])
                {
                    this->widget->castType<MyGUI::ListBox>()->addItem(this->items[i]->getString());
                }
            }

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIListBoxComponent::createOwnWidgetImpl");

        this->setColor(this->color->getVector4());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
        this->setItemHeight(this->itemHeight->getUInt());
    }

    void MyGUIListBoxComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating)
        {
            MyGUI::Button* button = sender->castType<MyGUI::Button>();
            if (nullptr != button)
            {
                // Call also function in lua script, if it does exist in the lua script component
                if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
                {
                    auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

                    if (false == closureListPtr->empty())
                    {
                        NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr]()
                        {
                            if (false == this->isSimulating)
                            {
                                return;
                            }
                            // Copy happens HERE on the logic thread — safe for luabind::object
                            auto closures = *closureListPtr;

                            for (const auto& closure : closures)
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
                                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIListBoxComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                                }
                            }
                        };
                        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                    }
                }
            }
        }
    }

    void MyGUIListBoxComponent::listSelectAccept(MyGUI::ListBox* sender, size_t index)
    {
        if (false == this->isSimulating)
        {
            return;
        }

        MyGUI::ListBox* listBox = sender->castType<MyGUI::ListBox>();
        if (nullptr == listBox)
        {
            return;
        }

        // Call also function in lua script, if it does exist in the lua script component
        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->enabled->getBool())
        {
            return;
        }

        // Early out added: the closure was only checked INSIDE the command, so a list without
        // a registered reaction still queued one logic command per selection.
        if (false == this->selectedClosureFunction.is_valid())
        {
            return;
        }

        // The closure object is deliberately NOT copied into the command. Teardown protection
        // relies on re-reading the MEMBER at execution time: disconnect() clears the closure,
        // and the is_valid() check below is what notices that. A copy would stay valid and
        // fire after the app state has already been torn down.
        //
        // What that does not cover is the component being DESTROYED rather than merely
        // disconnected - then 'this->isSimulating' on the command's first line already touches
        // freed memory before any check can run. The weak pointer closes that gap and keeps
        // the component alive for the duration of the Lua call.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, index]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->isSimulating)
            {
                return;
            }

            if (false == this->selectedClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                luabind::call_function<void>(this->selectedClosureFunction, index);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIListBoxComponent] Caught error in 'reactOnSelected' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void MyGUIListBoxComponent::listAccept(MyGUI::ListBox* sender, size_t index)
    {
        if (false == this->isSimulating)
        {
            return;
        }

        MyGUI::ListBox* listBox = sender->castType<MyGUI::ListBox>();
        if (nullptr == listBox)
        {
            return;
        }

        // Call also function in lua script, if it does exist in the lua script component
        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->enabled->getBool())
        {
            return;
        }

        if (false == this->acceptClosureFunction.is_valid())
        {
            return;
        }

        // See listSelectAccept() for why the closure is re-read rather than copied, and why
        // the weak pointer is needed on top of that.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, index]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->isSimulating)
            {
                return;
            }

            if (false == this->acceptClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                luabind::call_function<void>(this->acceptClosureFunction, index);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIListBoxComponent] Caught error in 'reactOnAccept' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    bool MyGUIListBoxComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUIListBoxComponent::disconnect(void)
    {
        // this->setCaption(this->caption->getString());

        this->setItemCount(0);

        return MyGUIComponent::disconnect();
    }

    void MyGUIListBoxComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUIListBoxComponent::AttrItemHeight() == attribute->getName())
        {
            this->setItemHeight(attribute->getUInt());
        }
        else if (MyGUIListBoxComponent::AttrFontHeight() == attribute->getName())
        {
            this->setFontHeight(attribute->getUInt());
        }
        else if (MyGUIListBoxComponent::AttrTextAlign() == attribute->getName())
        {
            this->setTextAlign(attribute->getListSelectedValue());
        }
        else if (MyGUIListBoxComponent::AttrTextOffset() == attribute->getName())
        {
            this->setTextOffset(attribute->getVector2());
        }
        else if (MyGUIListBoxComponent::AttrTextColor() == attribute->getName())
        {
            this->setTextColor(attribute->getVector4());
        }
        else if (MyGUIListBoxComponent::AttrItemCount() == attribute->getName())
        {
            this->setItemCount(attribute->getUInt());
        }
        else if (MyGUIListBoxComponent::AttrFocusable() == attribute->getName())
        {
            this->setFocusable(attribute->getBool());
        }
        else
        {
            for (size_t i = 0; i < this->items.size(); i++)
            {
                if (MyGUIListBoxComponent::AttrItem() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->items[i]->setValue(attribute->getString());
                }
            }
        }
    }

    void MyGUIListBoxComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ItemHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->itemHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FontHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fontHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextAlign"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textAlign->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textOffset->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ItemCount"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->itemCount->getUInt())));
        propertiesXML->append_node(propertyXML);

        for (size_t i = 0; i < this->items.size(); i++)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "Item" + Ogre::StringConverter::toString(i))));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->items[i]->getString())));
            propertiesXML->append_node(propertyXML);
        }

        // After the items on purpose, see init().

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Focusable"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->focusable->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIListBoxComponent::getClassName(void) const
    {
        return "MyGUIListBoxComponent";
    }

    Ogre::String MyGUIListBoxComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUIListBoxComponent::onChangeSkin(void)
    {
        // this->setItemCount(this->itemCount->getUInt());
    }

    void MyGUIListBoxComponent::setItemHeight(unsigned int itemHeight)
    {
        this->itemHeight->setValue(itemHeight);
        if (nullptr != this->widget)
        {
            // Is the default
            if (itemHeight != 21)
            {
                GraphicsModule::RenderCommand renderCommand = [this, itemHeight]()
                {
                    MyGUI::ListBox* listBox = widget->castType<MyGUI::ListBox>();
                    listBox->setItemHeight(itemHeight);
                    // Note: Everything will be reset
                    this->widget->changeWidgetSkin(skin->getListSelectedValue());

                    for (size_t i = 0; i < this->items.size(); i++)
                    {
                        widget->castType<MyGUI::ListBox>()->addItem(this->items[i]->getString());
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIListBoxComponent::setItemHeight");

                this->setActivated(this->activated->getBool());
                this->setColor(this->color->getVector4());
                this->setFontHeight(this->fontHeight->getUInt());
                this->setTextAlign(this->textAlign->getListSelectedValue());
                this->setTextOffset(this->textOffset->getVector2());
                this->setTextColor(this->textColor->getVector4());
            }
        }
    }

    unsigned int MyGUIListBoxComponent::getItemHeight(void) const
    {
        return this->itemHeight->getUInt();
    }

    void MyGUIListBoxComponent::setFontHeight(unsigned int fontHeight)
    {
        this->fontHeight->setValue(fontHeight);

        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, fontHeight]()
            {
                unsigned int usedFontHeight = fontHeight;
                forEachListBoxLine(this->widget->castType<MyGUI::ListBox>(false),
                    [&usedFontHeight, fontHeight](MyGUI::TextBox* line)
                    {
                        usedFontHeight = MyGUIUtilities::getInstance()->setFontSize(line, fontHeight);
                    });
                this->fontHeight->setValue(usedFontHeight);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIListBoxComponent::setFontHeight");
        }
    }

    unsigned int MyGUIListBoxComponent::getFontHeight(void) const
    {
        return this->fontHeight->getUInt();
    }

    void MyGUIListBoxComponent::setTextAlign(const Ogre::String& align)
    {
        this->textAlign->setListSelectedValue(align);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, align]()
            {
                forEachListBoxLine(this->widget->castType<MyGUI::ListBox>(false),
                    [this, align](MyGUI::TextBox* line)
                    {
                        line->setTextAlign(this->mapStringToAlign(align));
                    });
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIListBoxComponent::setTextAlign");
        }
    }

    Ogre::String MyGUIListBoxComponent::getTextAlign(void) const
    {
        return this->textAlign->getListSelectedValue();
    }

    void MyGUIListBoxComponent::setTextOffset(const Ogre::Vector2& textOffset)
    {
        this->textOffset->setValue(textOffset);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textOffset]()
            {
                const MyGUI::IntPoint scaledOffset = MyGUIUtilities::getInstance()->getScaledTextOffset(textOffset);
                forEachListBoxLine(this->widget->castType<MyGUI::ListBox>(false),
                    [scaledOffset](MyGUI::TextBox* line)
                    {
                        line->setTextOffset(scaledOffset);
                    });
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIListBoxComponent::setTextOffset");
        }
    }

    Ogre::Vector2 MyGUIListBoxComponent::getTextOffset(void) const
    {
        return this->textOffset->getVector2();
    }

    void MyGUIListBoxComponent::setTextColor(const Ogre::Vector4& textColor)
    {
        this->textColor->setValue(textColor);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textColor]()
            {
                forEachListBoxLine(this->widget->castType<MyGUI::ListBox>(false),
                    [textColor](MyGUI::TextBox* line)
                    {
                        line->setTextColour(MyGUI::Colour(textColor.x, textColor.y, textColor.z, textColor.w));
                    });
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIListBoxComponent::setTextColor");
        }
    }

    Ogre::Vector4 MyGUIListBoxComponent::getTextColor(void) const
    {
        return this->textColor->getVector4();
    }

    void MyGUIListBoxComponent::reactOnSelected(luabind::object closureFunction)
    {
        this->selectedClosureFunction = closureFunction;
    }

    void MyGUIListBoxComponent::reactOnAccept(luabind::object closureFunction)
    {
        this->acceptClosureFunction = closureFunction;
    }

    void MyGUIListBoxComponent::setItemCount(unsigned int itemCount)
    {
        this->itemCount->setValue(itemCount);

        size_t oldSize = this->items.size();

        if (itemCount > oldSize)
        {
            this->items.resize(itemCount);

            for (size_t i = oldSize; i < this->items.size(); i++)
            {
                this->items[i] = new Variant(MyGUIListBoxComponent::AttrItem() + Ogre::StringConverter::toString(i), "", this->attributes);
                this->items[i]->addUserData(GameObject::AttrActionSeparator());

                if (nullptr != this->widget)
                {
                    // Attention: addItem() is a MyGUI call and must go through the render thread.
                    GraphicsModule::RenderCommand renderCommand = [this]()
                    {
                        this->widget->castType<MyGUI::ListBox>()->addItem("");
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIListBoxComponent::setItemCount addItem");
                }
            }

            this->setColor(this->color->getVector4());
            this->setItemHeight(this->itemHeight->getUInt());
            this->setFontHeight(this->fontHeight->getUInt());
            this->setTextAlign(this->textAlign->getListSelectedValue());
            this->setTextOffset(this->textOffset->getVector2());
            this->setTextColor(this->textColor->getVector4());
        }
        else if (itemCount < oldSize)
        {
            this->eraseVariants(this->items, itemCount);
            if (nullptr != this->widget)
            {
                GraphicsModule::RenderCommand renderCommand = [this, itemCount, oldSize]()
                {
                    for (size_t i = itemCount; i < oldSize; i++)
                    {
                        // 0 is correct! MyGUI removes each time the 0-th index.
                        widget->castType<MyGUI::ListBox>()->removeItemAt(0);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIListBoxComponent::setItemCount");
            }
        }
    }

    unsigned int MyGUIListBoxComponent::getItemCount(void) const
    {
        return this->itemCount->getUInt();
    }

    void MyGUIListBoxComponent::setItemText(unsigned int index, const Ogre::String& itemText)
    {
        if (index >= this->items.size())
        {
            index = static_cast<unsigned int>(this->items.size()) - 1;
        }
        this->items[index]->setValue(itemText);

        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, index, itemText]()
            {
                this->widget->castType<MyGUI::ListBox>()->setItemNameAt(index, MyGUI::LanguageManager::getInstancePtr()->replaceTags(itemText));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIListBoxComponent::setItemText");
        }
    }

    Ogre::String MyGUIListBoxComponent::getItemText(unsigned int index) const
    {
        if (index >= this->items.size())
        {
            return "";
        }
        return this->items[index]->getString();
    }

    void MyGUIListBoxComponent::addItem(const Ogre::String& itemText)
    {
        this->itemCount->setValue(this->itemCount->getUInt() + 1);
        unsigned int count = this->itemCount->getUInt();

        this->items.resize(count);
        this->items[count - 1] = new Variant(MyGUIListBoxComponent::AttrItem() + Ogre::StringConverter::toString(count - 1), itemText, this->attributes);
        this->items[count - 1]->addUserData(GameObject::AttrActionSeparator());

        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, itemText]()
            {
                this->widget->castType<MyGUI::ListBox>()->addItem(itemText);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIListBoxComponent::addItem");

            this->setColor(this->color->getVector4());
            this->setItemHeight(this->itemHeight->getUInt());
            this->setFontHeight(this->fontHeight->getUInt());
            this->setTextAlign(this->textAlign->getListSelectedValue());
            this->setTextOffset(this->textOffset->getVector2());
            this->setTextColor(this->textColor->getVector4());
        }
    }

    void MyGUIListBoxComponent::insertItem(int index, const Ogre::String& itemText)
    {
        if (index >= this->items.size())
        {
            index = static_cast<unsigned int>(this->items.size()) - 1;
        }

        this->itemCount->setValue(this->itemCount->getUInt() + 1);

        Variant* newItem = new Variant(MyGUIListBoxComponent::AttrItem() + Ogre::StringConverter::toString(index), itemText, this->attributes);

        this->items.insert(this->items.begin() + index, newItem);
        this->items[this->items.size() - 1]->addUserData(GameObject::AttrActionSeparator());

        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, index, itemText]()
            {
                this->widget->castType<MyGUI::ListBox>()->insertItemAt(index, itemText);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIListBoxComponent::insertItem");

            this->setColor(this->color->getVector4());
            this->setItemHeight(this->itemHeight->getUInt());
            this->setFontHeight(this->fontHeight->getUInt());
            this->setTextAlign(this->textAlign->getListSelectedValue());
            this->setTextOffset(this->textOffset->getVector2());
            this->setTextColor(this->textColor->getVector4());
        }
    }

    void MyGUIListBoxComponent::removeItem(unsigned int index)
    {
        if (index > 0 && index < this->itemCount->getUInt())
        {
            this->eraseVariant(this->items, index);
            this->itemCount->setValue(this->itemCount->getUInt() - 1);
            if (nullptr != this->widget)
            {
                GraphicsModule::RenderCommand renderCommand = [this, index]()
                {
                    this->widget->castType<MyGUI::ListBox>()->removeItemAt(index);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIListBoxComponent::insertItem");
            }
        }
    }

    int MyGUIListBoxComponent::getSelectedIndex(void) const
    {
        if (nullptr != this->widget)
        {
            size_t index = widget->castType<MyGUI::ListBox>()->getIndexSelected();
            // Lua would not understand size_t max, because it would convert this to scientific number with e, so set to -1
            if (MyGUI::ITEM_NONE == index)
            {
                return -1;
            }
            return static_cast<int>(index);
        }
        return -1;
    }

    void MyGUIListBoxComponent::setFocusable(bool focusable)
    {
        this->focusable->setValue(focusable);
    }

    bool MyGUIListBoxComponent::getFocusable(void) const
    {
        return this->focusable->getBool();
    }

    bool MyGUIListBoxComponent::isFocusable(void) const
    {
        return this->focusable->getBool();
    }

    bool MyGUIListBoxComponent::padNavigate(int directionX, int directionY)
    {
        // Render thread, called by the MyGUIPadFocusComponent.
        if (0 == directionY || nullptr == this->widget)
        {
            return false;
        }

        MyGUI::ListBox* listBox = this->widget->castType<MyGUI::ListBox>(false);
        if (nullptr == listBox)
        {
            return false;
        }

        const size_t count = listBox->getItemCount();
        if (0 == count)
        {
            return false;
        }

        const size_t selectedIndex = listBox->getIndexSelected();
        size_t newIndex = 0;

        if (MyGUI::ITEM_NONE == selectedIndex)
        {
            // Nothing selected yet: DOWN enters the list at the first entry, UP leaves it.
            if (directionY < 0)
            {
                return false;
            }
            newIndex = 0;
        }
        else
        {
            // At the first / last entry the focus moves on to the neighbour widget.
            if (directionY < 0 && 0 == selectedIndex)
            {
                return false;
            }
            if (directionY > 0 && selectedIndex + 1 >= count)
            {
                return false;
            }
            newIndex = directionY > 0 ? selectedIndex + 1 : selectedIndex - 1;
        }

        listBox->setIndexSelected(newIndex);
        listBox->beginToItemSelected();
        // The same reaction as a mouse click on the entry.
        this->listSelectAccept(listBox, newIndex);
        return true;
    }

    bool MyGUIListBoxComponent::padConfirm(void)
    {
        // Render thread, called by the MyGUIPadFocusComponent.
        if (nullptr == this->widget)
        {
            return false;
        }

        MyGUI::ListBox* listBox = this->widget->castType<MyGUI::ListBox>(false);
        if (nullptr == listBox)
        {
            return false;
        }

        // Consumed in any case, a click into the middle of the list would select a random entry.
        if (0 == listBox->getItemCount())
        {
            return true;
        }

        const size_t selectedIndex = listBox->getIndexSelected();
        if (MyGUI::ITEM_NONE == selectedIndex)
        {
            // Only select, so that nothing is accepted the player has not seen selected.
            listBox->setIndexSelected(0);
            listBox->beginToItemSelected();
            this->listSelectAccept(listBox, 0);
            return true;
        }

        // The same reaction as a double click or enter.
        this->listAccept(listBox, selectedIndex);
        return true;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIComboBoxComponent::MyGUIComboBoxComponent() :
        MyGUIComponent(),
        itemHeight(new Variant(MyGUIComboBoxComponent::AttrItemHeight(), static_cast<unsigned int>(21), this->attributes)),
        fontHeight(new Variant(MyGUIComboBoxComponent::AttrFontHeight(), static_cast<unsigned int>(20), this->attributes)),
        textAlign(new Variant(MyGUIComboBoxComponent::AttrTextAlign(), {"HCenter", "Center", "Left", "Right", "HStretch", "Top", "Bottom", "VStretch", "Stretch", "Default"}, this->attributes)),
        textOffset(new Variant(MyGUIComboBoxComponent::AttrTextOffset(), Ogre::Vector2(0.0f, 0.0f), this->attributes)),
        textColor(new Variant(MyGUIComboBoxComponent::AttrTextColor(), Ogre::Vector4(0.0f, 0.0f, 0.0, 1.0f), this->attributes)),
        modeDrop(new Variant(MyGUIComboBoxComponent::AttrModeDrop(), true, this->attributes)),
        smooth(new Variant(MyGUIComboBoxComponent::AttrSmooth(), true, this->attributes)),
        flowDirection(new Variant(MyGUIComboBoxComponent::AttrFlowDirection(), {"TopToBottom", "BottomToTop", "LeftToRight", "RightToLeft"}, this->attributes)),
        itemCount(new Variant(MyGUIComboBoxComponent::AttrItemCount(), 0, this->attributes)),
        focusable(new Variant(MyGUIComboBoxComponent::AttrFocusable(), false, this->attributes))
    {
        std::vector<Ogre::String> skins({"ComboBox", "WoodComboBox"});
        this->skin = new Variant(MyGUIComponent::AttrSkin(), skins, this->attributes);
        this->skin->setVisible(false);

        this->textColor->addUserData(GameObject::AttrActionColorDialog());
        this->itemCount->addUserData(GameObject::AttrActionNeedRefresh());
        this->focusable->setDescription("Whether this combo box can be reached with the gamepad or the keyboard. While it has the focus, LEFT / RIGHT select the "
                                        "previous / next entry, confirm steps to the next entry (both call reactOnSelected).");
    }

    MyGUIComboBoxComponent::~MyGUIComboBoxComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIComboBoxComponent] Destructor MyGUI combo box component for game object: " + this->gameObjectPtr->getName());
    }

    bool MyGUIComboBoxComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = MyGUIComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ItemHeight")
        {
            this->setItemHeight(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FontHeight")
        {
            this->setFontHeight(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextAlign")
        {
            this->setTextAlign(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextOffset")
        {
            this->setTextOffset(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TextColor")
        {
            this->setTextColor(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ModeDrop")
        {
            this->modeDrop->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Smooth")
        {
            this->smooth->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FlowDirection")
        {
            this->flowDirection->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ItemCount")
        {
            this->itemCount->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        this->items.resize(this->itemCount->getUInt());

        for (size_t i = 0; i < this->items.size(); i++)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Item" + Ogre::StringConverter::toString(i))
            {
                this->items[i] = new Variant(MyGUIComboBoxComponent::AttrItem() + Ogre::StringConverter::toString(i), XMLConverter::getAttrib(propertyElement, "data"), this->attributes);
                propertyElement = propertyElement->next_sibling("property");
                this->items[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }

        // Optional and the last property, so that older scenes without it still load.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Focusable")
        {
            this->setFocusable(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }

        return success;
    }

    GameObjectCompPtr MyGUIComboBoxComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUIComboBoxCompPtr clonedCompPtr(boost::make_shared<MyGUIComboBoxComponent>());

        clonedCompPtr->bIsCloning = true;

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setRealPosition(this->position->getVector2());
        clonedCompPtr->setRealSize(this->size->getVector2());
        clonedCompPtr->setAlign(this->align->getListSelectedValue());
        clonedCompPtr->setLayer(this->layer->getListSelectedValue());
        clonedCompPtr->setColor(this->color->getVector4());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->setEnabled(this->enabled->getBool());
        clonedCompPtr->internalSetPriorId(this->id->getULong());
        clonedCompPtr->setParentId(this->parentId->getULong()); // Attention
        clonedCompPtr->setSkin(this->skin->getListSelectedValue());

        clonedCompPtr->setItemCount(this->itemCount->getUInt());
        for (unsigned int i = 0; i < this->itemCount->getUInt(); i++)
        {
            clonedCompPtr->setItemText(i, this->items[i]->getString());
        }

        clonedCompPtr->setItemHeight(this->itemHeight->getUInt());
        clonedCompPtr->setFontHeight(this->fontHeight->getUInt());
        clonedCompPtr->setTextAlign(this->align->getListSelectedValue());
        clonedCompPtr->setTextOffset(this->textOffset->getVector2());
        clonedCompPtr->setTextColor(this->textColor->getVector4());
        clonedCompPtr->setSmooth(this->smooth->getBool());
        clonedCompPtr->setModeDrop(this->modeDrop->getBool());
        clonedCompPtr->setFlowDirection(this->flowDirection->getListSelectedValue());
        clonedCompPtr->setFocusable(this->focusable->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setCommonWidget(this->commonWidget->getBool());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool MyGUIComboBoxComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIComboBoxComponent] Init MyGUI combo box component for game object: " + this->gameObjectPtr->getName());

        if (true == this->commonWidget->getBool())
        {
            auto* goc = AppStateManager::getSingletonPtr()->getGameObjectController();
            const Ogre::String key = this->getSharedWidgetKey(); // skin value ("ComboBox")

            if (false == goc->hasSharedWidget(this->getClassName(), key))
            {
                // First instance — create the shared ComboBox on the render thread
                NOWA::GraphicsModule::RenderCommand cmd = [this, goc, key]()
                {
                    MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ComboBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x,
                        this->size->getVector2().y, this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

                    // Wire comboAccept to this (first) instance; re-wired on each activation
                    w->castType<MyGUI::ComboBox>()->eventComboAccept += MyGUI::newDelegate(this, &MyGUIComboBoxComponent::comboAccept);

                    // Populate with first instance's items
                    for (size_t i = 0; i < this->itemCount->getUInt(); i++)
                    {
                        if (nullptr != this->items[i])
                        {
                            w->castType<MyGUI::ComboBox>()->addItem(this->items[i]->getString());
                        }
                    }

                    w->setInheritsAlpha(true);
                    w->setVisible(false);
                    goc->registerSharedWidget(this->getClassName(), key, w);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComboBoxComponent::postInit shared create");
            }
            else
            {
                // Subsequent instances — bump refcount only; widget already exists
                goc->registerSharedWidget(this->getClassName(), key, goc->getSharedWidget(this->getClassName(), key));
            }

            // Data-only until setActivated(true) is called
            this->widget = nullptr;

            // MyGUIComponent::postInit calls setActivated(this->activated->getBool()),
            // which will claim the shared widget and call onActivated() if activated=true
            return MyGUIComponent::postInit();
        }

        // ── Normal (own widget) path — unchanged original code ────────────────
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (true == this->createWidgetInParent)
            {
                this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ComboBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                    this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));
            }

            if (nullptr != this->widget)
            {
                this->widget->castType<MyGUI::ComboBox>()->eventComboAccept += MyGUI::newDelegate(this, &MyGUIComboBoxComponent::comboAccept);
            }

            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                widget->castType<MyGUI::ComboBox>()->addItem(this->items[i]->getString());
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::postInit");

        this->setColor(this->color->getVector4());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
        this->setModeDrop(this->modeDrop->getBool());
        this->setSmooth(this->smooth->getBool());
        this->setFlowDirection(this->flowDirection->getListSelectedValue());
        this->setItemHeight(this->itemHeight->getUInt());

        return MyGUIComponent::postInit();
    }

    void MyGUIComboBoxComponent::onActivated(void)
    {
        // Re-wire event to this instance and repopulate items on the shared widget.
        // this->widget is valid here (set by MyGUIComponent::setActivated before calling onActivated).
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            if (nullptr == this->widget)
            {
                return;
            }

            // Re-wire comboAccept to the current owner so selection callbacks fire correctly
            this->widget->castType<MyGUI::ComboBox>()->eventComboAccept = MyGUI::newDelegate(this, &MyGUIComboBoxComponent::comboAccept);

            // Clear and repopulate from this instance's item data
            this->widget->castType<MyGUI::ComboBox>()->removeAllItems();
            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                if (nullptr != this->items[i])
                {
                    this->widget->castType<MyGUI::ComboBox>()->addItem(this->items[i]->getString());
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComboBoxComponent::onActivated repopulate");

        // Re-apply styling using existing setters (all check this->widget != nullptr)
        this->setColor(this->color->getVector4());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
        this->setModeDrop(this->modeDrop->getBool());
        this->setSmooth(this->smooth->getBool());
        this->setFlowDirection(this->flowDirection->getListSelectedValue());
        this->setItemHeight(this->itemHeight->getUInt());
    }

    void MyGUIComboBoxComponent::createAndRegisterSharedWidgetImpl(GameObjectController* gameObjectController, const Ogre::String& key)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this, gameObjectController, key]()
        {
            MyGUI::Widget* w = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ComboBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_shared_" + key);

            // Wire eventComboAccept to first instance; re-wired on each activation via onActivated
            w->castType<MyGUI::ComboBox>()->eventComboAccept += MyGUI::newDelegate(this, &MyGUIComboBoxComponent::comboAccept);

            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                if (nullptr != this->items[i])
                {
                    w->castType<MyGUI::ComboBox>()->addItem(this->items[i]->getString());
                }
            }

            w->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            w->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));
            w->setVisible(false);
            gameObjectController->registerSharedWidget(this->getClassName(), key, w);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComboBoxComponent::createAndRegisterSharedWidgetImpl");
    }

    void MyGUIComboBoxComponent::createOwnWidgetImpl(void)
    {
        NOWA::GraphicsModule::RenderCommand cmd = [this]()
        {
            this->widget = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::ComboBox>(this->skin->getListSelectedValue(), this->position->getVector2().x, this->position->getVector2().y, this->size->getVector2().x, this->size->getVector2().y,
                this->mapStringToAlign(this->align->getListSelectedValue()), this->layer->getListSelectedValue(), this->getClassName() + "_" + this->gameObjectPtr->getName() + Ogre::StringConverter::toString(this->index));

            this->widget->castType<MyGUI::ComboBox>()->eventComboAccept += MyGUI::newDelegate(this, &MyGUIComboBoxComponent::comboAccept);

            this->widget->castType<MyGUI::ComboBox>()->removeAllItems();
            for (size_t i = 0; i < this->itemCount->getUInt(); i++)
            {
                if (nullptr != this->items[i])
                {
                    this->widget->castType<MyGUI::ComboBox>()->addItem(this->items[i]->getString());
                }
            }

            this->widget->setInheritsAlpha(true);
            Ogre::Vector4 c = this->color->getVector4();
            this->widget->setColour(MyGUI::Colour(c.x, c.y, c.z, c.w));

            this->widget->setUserData(std::make_pair<unsigned long, unsigned int>(this->gameObjectPtr->getId(), this->getIndex()));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(cmd), "MyGUIComboBoxComponent::createOwnWidgetImpl");

        this->setColor(this->color->getVector4());
        this->setFontHeight(this->fontHeight->getUInt());
        this->setTextAlign(this->textAlign->getListSelectedValue());
        this->setTextOffset(this->textOffset->getVector2());
        this->setTextColor(this->textColor->getVector4());
        this->setModeDrop(this->modeDrop->getBool());
        this->setSmooth(this->smooth->getBool());
        this->setFlowDirection(this->flowDirection->getListSelectedValue());
        this->setItemHeight(this->itemHeight->getUInt());
    }

    void MyGUIComboBoxComponent::mouseButtonClick(MyGUI::Widget* sender)
    {
        if (true == this->isSimulating)
        {
            MyGUI::Button* button = sender->castType<MyGUI::Button>(false);
            if (nullptr != button)
            {
                // Call also function in lua script, if it does exist in the lua script component
                if (nullptr != this->gameObjectPtr->getLuaScript() && true == this->enabled->getBool())
                {
                    auto* closureListPtr = &this->mouseButtonClickClosureFunctions;

                    if (false == closureListPtr->empty())
                    {
                        NOWA::AppStateManager::LogicCommand logicCommand = [this, closureListPtr]()
                        {
                            if (false == this->isSimulating)
                            {
                                return;
                            }
                            // Copy happens HERE on the logic thread — safe for luabind::object
                            auto closures = *closureListPtr;

                            for (const auto& closure : closures)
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
                                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIComboBoxComponent] Caught error in 'reactOnMouseButtonClick' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                                }
                            }
                        };
                        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
                    }
                }
            }
        }
    }

    void MyGUIComboBoxComponent::comboAccept(MyGUI::ComboBox* sender, size_t index)
    {
        if (false == this->isSimulating)
        {
            return;
        }

        MyGUI::ComboBox* comboBox = sender->castType<MyGUI::ComboBox>();
        if (nullptr == comboBox)
        {
            return;
        }

        // Call also function in lua script, if it does exist in the lua script component
        if (nullptr == this->gameObjectPtr->getLuaScript() || false == this->enabled->getBool())
        {
            return;
        }

        // Early out added: the closure was only checked INSIDE the command, so a combo box
        // without a registered reaction still queued one logic command per selection.
        if (false == this->selectedClosureFunction.is_valid())
        {
            return;
        }

        // The closure object is deliberately NOT copied into the command. Teardown protection
        // relies on re-reading the MEMBER at execution time: disconnect() clears the closure,
        // and the is_valid() check below is what notices that. A copy would stay valid and
        // fire after the app state has already been torn down.
        //
        // What that does not cover is the component being DESTROYED rather than merely
        // disconnected - then 'this->isSimulating' on the command's first line already touches
        // freed memory before any check can run. The weak pointer closes that gap and keeps
        // the component alive for the duration of the Lua call.
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, index]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->isSimulating)
            {
                return;
            }

            if (false == this->selectedClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                luabind::call_function<void>(this->selectedClosureFunction, index);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;

                // Was 'reactOnMouseButtonClick', copied from another component - it would have
                // pointed you at the wrong reaction while debugging.
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[MyGUIComboBoxComponent] Caught error in 'reactOnSelected' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    bool MyGUIComboBoxComponent::connect(void)
    {
        bool success = MyGUIComponent::connect();

        return success;
    }

    bool MyGUIComboBoxComponent::disconnect(void)
    {
        // this->setCaption(this->caption->getString());
        this->setItemCount(0);

        return MyGUIComponent::disconnect();
    }

    void MyGUIComboBoxComponent::actualizeValue(Variant* attribute)
    {
        MyGUIComponent::actualizeValue(attribute);

        if (MyGUIComboBoxComponent::AttrItemHeight() == attribute->getName())
        {
            this->setItemHeight(attribute->getUInt());
        }
        else if (MyGUIComboBoxComponent::AttrFontHeight() == attribute->getName())
        {
            this->setFontHeight(attribute->getUInt());
        }
        else if (MyGUIComboBoxComponent::AttrTextAlign() == attribute->getName())
        {
            this->setTextAlign(attribute->getListSelectedValue());
        }
        else if (MyGUIComboBoxComponent::AttrTextOffset() == attribute->getName())
        {
            this->setTextOffset(attribute->getVector2());
        }
        else if (MyGUIComboBoxComponent::AttrTextColor() == attribute->getName())
        {
            this->setTextColor(attribute->getVector4());
        }
        if (MyGUIComboBoxComponent::AttrModeDrop() == attribute->getName())
        {
            this->setModeDrop(attribute->getBool());
        }
        else if (MyGUIComboBoxComponent::AttrSmooth() == attribute->getName())
        {
            this->setSmooth(attribute->getBool());
        }
        else if (MyGUIComboBoxComponent::AttrFlowDirection() == attribute->getName())
        {
            this->setFlowDirection(attribute->getListSelectedValue());
        }
        else if (MyGUIComboBoxComponent::AttrItemCount() == attribute->getName())
        {
            this->setItemCount(attribute->getUInt());
        }
        else if (MyGUIComboBoxComponent::AttrFocusable() == attribute->getName())
        {
            this->setFocusable(attribute->getBool());
        }
        else
        {
            for (size_t i = 0; i < this->items.size(); i++)
            {
                if (MyGUIComboBoxComponent::AttrItem() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->items[i]->setValue(attribute->getString());
                }
            }
        }
    }

    void MyGUIComboBoxComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        MyGUIComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ItemHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->itemHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FontHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fontHeight->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextAlign"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textAlign->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textOffset->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TextColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->textColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ModeDrop"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->modeDrop->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Smooth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->smooth->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FlowDirection"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->flowDirection->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ItemCount"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->itemCount->getUInt())));
        propertiesXML->append_node(propertyXML);

        for (size_t i = 0; i < this->items.size(); i++)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "Item" + Ogre::StringConverter::toString(i))));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->items[i]->getString())));
            propertiesXML->append_node(propertyXML);
        }

        // After the items on purpose, see init().

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Focusable"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->focusable->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUIComboBoxComponent::getClassName(void) const
    {
        return "MyGUIComboBoxComponent";
    }

    Ogre::String MyGUIComboBoxComponent::getParentClassName(void) const
    {
        return "MyGUIComponent";
    }

    void MyGUIComboBoxComponent::onChangeSkin(void)
    {
    }

    void MyGUIComboBoxComponent::setItemHeight(unsigned int itemHeight)
    {
        this->itemHeight->setValue(itemHeight);
        if (nullptr != this->widget)
        {
            // Is the default
            if (itemHeight != 21)
            {
                GraphicsModule::RenderCommand renderCommand = [this, itemHeight]()
                {
                    MyGUI::ComboBox* comboBox = widget->castType<MyGUI::ComboBox>();
                    comboBox->setItemHeight(itemHeight);
                    // Note: Everything will be reset
                    this->widget->changeWidgetSkin(skin->getListSelectedValue());
                    for (size_t i = 0; i < this->items.size(); i++)
                    {
                        widget->castType<MyGUI::ComboBox>()->addItem(this->items[i]->getString());
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::setItemHeight");

                this->setActivated(this->activated->getBool());
                this->setColor(this->color->getVector4());
                this->setFontHeight(this->fontHeight->getUInt());
                this->setTextAlign(this->textAlign->getListSelectedValue());
                this->setTextOffset(this->textOffset->getVector2());
                this->setTextColor(this->textColor->getVector4());
                this->setModeDrop(this->modeDrop->getBool());
                this->setSmooth(this->smooth->getBool());
                this->setFlowDirection(this->flowDirection->getListSelectedValue());
                this->setItemCount(this->itemCount->getUInt());
            }
        }
    }

    unsigned int MyGUIComboBoxComponent::getItemHeight(void) const
    {
        return this->itemHeight->getUInt();
    }

    void MyGUIComboBoxComponent::setFontHeight(unsigned int fontHeight)
    {
        this->fontHeight->setValue(fontHeight);

        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, fontHeight]()
            {
                MyGUI::ComboBox* comboBox = this->widget->castType<MyGUI::ComboBox>(false);
                // The text of the combo box itself (ComboBox is an EditBox) and the lines of the drop down list.
                unsigned int usedFontHeight = MyGUIUtilities::getInstance()->setFontSize(comboBox, fontHeight);
                forEachListBoxLine(prepareComboBoxList(comboBox),
                    [fontHeight](MyGUI::TextBox* line)
                    {
                        MyGUIUtilities::getInstance()->setFontSize(line, fontHeight);
                    });
                this->fontHeight->setValue(usedFontHeight);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setFontHeight");
        }
    }

    unsigned int MyGUIComboBoxComponent::getFontHeight(void) const
    {
        return this->fontHeight->getUInt();
    }

    void MyGUIComboBoxComponent::setTextAlign(const Ogre::String& align)
    {
        this->textAlign->setListSelectedValue(align);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, align]()
            {
                forEachListBoxLine(prepareComboBoxList(this->widget->castType<MyGUI::ComboBox>(false)),
                    [this, align](MyGUI::TextBox* line)
                    {
                        line->setTextAlign(this->mapStringToAlign(align));
                    });
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setTextAlign");
        }
    }

    Ogre::String MyGUIComboBoxComponent::getTextAlign(void) const
    {
        return this->textAlign->getListSelectedValue();
    }

    void MyGUIComboBoxComponent::setTextOffset(const Ogre::Vector2& textOffset)
    {
        this->textOffset->setValue(textOffset);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textOffset]()
            {
                const MyGUI::IntPoint scaledOffset = MyGUIUtilities::getInstance()->getScaledTextOffset(textOffset);
                forEachListBoxLine(prepareComboBoxList(this->widget->castType<MyGUI::ComboBox>(false)),
                    [scaledOffset](MyGUI::TextBox* line)
                    {
                        line->setTextOffset(scaledOffset);
                    });
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setTextOffset");
        }
    }

    Ogre::Vector2 MyGUIComboBoxComponent::getTextOffset(void) const
    {
        return this->textOffset->getVector2();
    }

    void MyGUIComboBoxComponent::setTextColor(const Ogre::Vector4& textColor)
    {
        this->textColor->setValue(textColor);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, textColor]()
            {
                forEachListBoxLine(prepareComboBoxList(this->widget->castType<MyGUI::ComboBox>(false)),
                    [textColor](MyGUI::TextBox* line)
                    {
                        line->setTextColour(MyGUI::Colour(textColor.x, textColor.y, textColor.z, textColor.w));
                    });
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setTextColor");
        }
    }

    Ogre::Vector4 MyGUIComboBoxComponent::getTextColor(void) const
    {
        return this->textColor->getVector4();
    }

    void MyGUIComboBoxComponent::setModeDrop(bool modeDrop)
    {
        this->modeDrop->setValue(modeDrop);
        if (nullptr != this->widget)
        {
            // Attention: MyGUI call, must go through the render thread - see
            // MyGUIProgressBarComponent::setValue() for why a direct call here races.
            GraphicsModule::RenderCommand renderCommand = [this, modeDrop]()
            {
                this->widget->castType<MyGUI::ComboBox>(false)->setComboModeDrop(modeDrop);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setModeDrop");
        }
    }

    bool MyGUIComboBoxComponent::getModeDrop(void) const
    {
        return this->modeDrop->getBool();
    }

    void MyGUIComboBoxComponent::setSmooth(bool smooth)
    {
        this->smooth->setValue(smooth);
        if (nullptr != this->widget)
        {
            // Attention: MyGUI call, must go through the render thread.
            GraphicsModule::RenderCommand renderCommand = [this, smooth]()
            {
                this->widget->castType<MyGUI::ComboBox>(false)->setSmoothShow(smooth);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setSmooth");
        }
    }

    bool MyGUIComboBoxComponent::getSmooth(void) const
    {
        return this->smooth->getBool();
    }

    void MyGUIComboBoxComponent::setFlowDirection(const Ogre::String& flowDirection)
    {
        this->flowDirection->setListSelectedValue(flowDirection);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, flowDirection]()
            {
                if ("LeftToRight" == flowDirection)
                {
                    widget->castType<MyGUI::ComboBox>()->setFlowDirection(MyGUI::FlowDirection::LeftToRight);
                }
                else if ("RightToLeft" == flowDirection)
                {
                    widget->castType<MyGUI::ComboBox>()->setFlowDirection(MyGUI::FlowDirection::RightToLeft);
                }
                else if ("TopToBottom" == flowDirection)
                {
                    widget->castType<MyGUI::ComboBox>()->setFlowDirection(MyGUI::FlowDirection::TopToBottom);
                }
                else if ("BottomToTop" == flowDirection)
                {
                    widget->castType<MyGUI::ComboBox>()->setFlowDirection(MyGUI::FlowDirection::BottomToTop);
                }
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setFlowDirection");
        }
    }

    Ogre::String MyGUIComboBoxComponent::getFlowDirection(void) const
    {
        return this->flowDirection->getListSelectedValue();
    }

    void MyGUIComboBoxComponent::setCaption(const Ogre::String& caption)
    {
        // Attention: the nullptr check was missing entirely - this is reachable from lua, and a
        // shared-widget instance that is not currently the owner has this->widget == nullptr by
        // design (see createAndRegisterSharedWidgetImpl / onActivated).
        if (nullptr == this->widget)
        {
            return;
        }

        // Attention: MyGUI call, must go through the render thread.
        GraphicsModule::RenderCommand renderCommand = [this, caption]()
        {
            this->widget->castType<MyGUI::ComboBox>()->setOnlyText(caption);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setCaption");
    }

    void MyGUIComboBoxComponent::setItemCount(unsigned int itemCount)
    {
        this->itemCount->setValue(itemCount);

        size_t oldSize = this->items.size();

        if (itemCount > oldSize)
        {
            this->items.resize(itemCount);

            for (size_t i = oldSize; i < this->items.size(); i++)
            {
                this->items[i] = new Variant(MyGUIComboBoxComponent::AttrItem() + Ogre::StringConverter::toString(i), "", this->attributes);
                this->items[i]->addUserData(GameObject::AttrActionSeparator());

                if (nullptr != this->widget)
                {
                    // Attention: addItem() is a MyGUI call and must go through the render thread.
                    GraphicsModule::RenderCommand renderCommand = [this]()
                    {
                        this->widget->castType<MyGUI::ComboBox>()->addItem("");
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setItemCount addItem");
                }
            }

            if (nullptr != this->widget)
            {
                // New list lines have the default font.
                this->setFontHeight(this->fontHeight->getUInt());
                this->setTextAlign(this->textAlign->getListSelectedValue());
                this->setTextOffset(this->textOffset->getVector2());
                this->setTextColor(this->textColor->getVector4());
            }
        }
        else if (itemCount < oldSize)
        {
            this->eraseVariants(this->items, itemCount);
            if (nullptr != this->widget)
            {
                GraphicsModule::RenderCommand renderCommand = [this, itemCount, oldSize]()
                {
                    for (size_t i = itemCount; i < oldSize; i++)
                    {
                        // 0 is correct! MyGUI removes each time the 0-th index.
                        this->widget->castType<MyGUI::ComboBox>()->removeItemAt(0);
                    }
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::setItemCount");
            }
        }
    }

    unsigned int MyGUIComboBoxComponent::getItemCount(void) const
    {
        return this->itemCount->getUInt();
    }

    void MyGUIComboBoxComponent::setItemText(unsigned int index, const Ogre::String& itemText)
    {
        if (index >= this->items.size())
        {
            index = static_cast<unsigned int>(this->items.size()) - 1;
        }

        this->items[index]->setValue(itemText);
        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, index, itemText]()
            {
                this->widget->castType<MyGUI::ComboBox>()->setItemNameAt(index, MyGUI::LanguageManager::getInstancePtr()->replaceTags(itemText));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MyGUIComboBoxComponent::setItemText");
        }
    }

    Ogre::String MyGUIComboBoxComponent::getItemText(unsigned int index) const
    {
        if (index >= this->items.size())
        {
            return "";
        }
        return this->items[index]->getString();
    }

    void MyGUIComboBoxComponent::addItem(const Ogre::String& itemText)
    {
        this->itemCount->setValue(this->itemCount->getUInt() + 1);
        unsigned int count = this->itemCount->getUInt();

        this->items.resize(count);
        this->items[count - 1] = new Variant(MyGUIComboBoxComponent::AttrItem() + Ogre::StringConverter::toString(count - 1), itemText, this->attributes);
        this->items[count - 1]->addUserData(GameObject::AttrActionSeparator());

        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, itemText]()
            {
                this->widget->castType<MyGUI::ComboBox>()->addItem(itemText);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::addItem");

            // New list lines have the default font.
            this->setFontHeight(this->fontHeight->getUInt());
            this->setTextAlign(this->textAlign->getListSelectedValue());
            this->setTextOffset(this->textOffset->getVector2());
            this->setTextColor(this->textColor->getVector4());
        }
    }

    void MyGUIComboBoxComponent::insertItem(int index, const Ogre::String& itemText)
    {
        if (index >= this->items.size())
        {
            index = static_cast<unsigned int>(this->items.size()) - 1;
        }

        this->itemCount->setValue(this->itemCount->getUInt() + 1);

        Variant* newItem = new Variant(MyGUIComboBoxComponent::AttrItem() + Ogre::StringConverter::toString(index), itemText, this->attributes);

        this->items.insert(this->items.begin() + index, newItem);
        this->items[this->items.size() - 1]->addUserData(GameObject::AttrActionSeparator());

        if (nullptr != this->widget)
        {
            GraphicsModule::RenderCommand renderCommand = [this, index, itemText]()
            {
                this->widget->castType<MyGUI::ComboBox>()->insertItemAt(index, itemText);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::insertItem");

            this->setColor(this->color->getVector4());
            this->setItemHeight(this->itemHeight->getUInt());
            this->setFontHeight(this->fontHeight->getUInt());
            this->setTextAlign(this->textAlign->getListSelectedValue());
            this->setTextOffset(this->textOffset->getVector2());
            this->setTextColor(this->textColor->getVector4());
        }
    }

    void MyGUIComboBoxComponent::removeItem(unsigned int index)
    {
        if (index > 0 && index < this->itemCount->getUInt())
        {
            this->eraseVariant(this->items, index);
            this->itemCount->setValue(this->itemCount->getUInt() - 1);
            if (nullptr != this->widget)
            {
                GraphicsModule::RenderCommand renderCommand = [this, index]()
                {
                    this->widget->castType<MyGUI::ComboBox>()->removeItemAt(index);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::removeItem");
            }
        }
    }

    int MyGUIComboBoxComponent::getSelectedIndex(void) const
    {
        if (nullptr != this->widget)
        {
            size_t index = widget->castType<MyGUI::ComboBox>()->getIndexSelected();
            // Lua would not understand size_t max, because it would convert this to scientific number with e, so set to -1
            if (MyGUI::ITEM_NONE == index)
            {
                return -1;
            }
            return static_cast<int>(index);
        }
        return -1;
    }

    void MyGUIComboBoxComponent::reactOnSelected(luabind::object closureFunction)
    {
        this->selectedClosureFunction = closureFunction;
    }

    void MyGUIComboBoxComponent::setFocusable(bool focusable)
    {
        this->focusable->setValue(focusable);
    }

    bool MyGUIComboBoxComponent::getFocusable(void) const
    {
        return this->focusable->getBool();
    }

    bool MyGUIComboBoxComponent::isFocusable(void) const
    {
        return this->focusable->getBool();
    }

    bool MyGUIComboBoxComponent::padNavigate(int directionX, int directionY)
    {
        // Render thread, called by the MyGUIPadFocusComponent. UP / DOWN are not consumed, they move the focus on.
        if (0 == directionX || nullptr == this->widget)
        {
            return false;
        }

        MyGUI::ComboBox* comboBox = this->widget->castType<MyGUI::ComboBox>(false);
        if (nullptr == comboBox)
        {
            return false;
        }

        const size_t count = comboBox->getItemCount();
        if (0 == count)
        {
            return false;
        }

        const size_t selectedIndex = comboBox->getIndexSelected();
        size_t newIndex = 0;

        if (MyGUI::ITEM_NONE == selectedIndex)
        {
            newIndex = directionX > 0 ? 0 : count - 1;
        }
        else
        {
            // Clamped at the first / last entry. Still consumed, so that LEFT / RIGHT do not jump away from the combo box.
            if ((directionX < 0 && 0 == selectedIndex) || (directionX > 0 && selectedIndex + 1 >= count))
            {
                return true;
            }
            newIndex = directionX > 0 ? selectedIndex + 1 : selectedIndex - 1;
        }

        comboBox->setIndexSelected(newIndex);
        // The same reaction as choosing the entry with the mouse.
        this->comboAccept(comboBox, newIndex);
        return true;
    }

    bool MyGUIComboBoxComponent::padConfirm(void)
    {
        // Render thread, called by the MyGUIPadFocusComponent. Steps to the next entry with wrap around, the drop down list is not opened.
        if (nullptr == this->widget)
        {
            return false;
        }

        MyGUI::ComboBox* comboBox = this->widget->castType<MyGUI::ComboBox>(false);
        if (nullptr == comboBox)
        {
            return false;
        }

        const size_t count = comboBox->getItemCount();
        if (0 == count)
        {
            return true;
        }

        const size_t selectedIndex = comboBox->getIndexSelected();
        const size_t newIndex = (MyGUI::ITEM_NONE == selectedIndex || selectedIndex + 1 >= count) ? 0 : selectedIndex + 1;

        comboBox->setIndexSelected(newIndex);
        this->comboAccept(comboBox, newIndex);
        return true;
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUIMessageBoxComponent::MyGUIMessageBoxComponent() : GameObjectComponent(), messageBox(nullptr), isSimulating(false)
    {
        this->activated = new Variant(MyGUIMessageBoxComponent::AttrActivated(), false, this->attributes);
        this->title = new Variant(MyGUIMessageBoxComponent::AttrTitle(), "My Title", this->attributes);
        this->message = new Variant(MyGUIMessageBoxComponent::AttrMessage(), "My Message", this->attributes);
        this->resultEventName = new Variant(MyGUIMessageBoxComponent::AttrResultEventName(), Ogre::String(""), this->attributes);
        this->stylesCount = new Variant(MyGUIMessageBoxComponent::AttrStylesCount(), 0, this->attributes);
        // std::vector<Ogre::String> skins({ });
        // this->skin = new Variant(MyGUIComponent::AttrSkin(), skins, this->attributes);

        this->stylesCount->addUserData(GameObject::AttrActionNeedRefresh());
        this->resultEventName->setDescription("Sets the message box end function name, because several MyGUI Components can have an event in the same lua script, so name is necessary. E.g. onMessageBoxOverwriteEnd(myGUIMessageBoxComponent, result)."
                                              "result can be used as follows: if (result == MessageBoxStyle.Yes) then ...");
    }

    MyGUIMessageBoxComponent::~MyGUIMessageBoxComponent()
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIMessageBoxComponent] Destructor MyGUI message box component for game object: " + this->gameObjectPtr->getName());

        if (nullptr != this->messageBox)
        {
            this->messageBox->endMessage();
            this->messageBox = nullptr;
        }
    }

    bool MyGUIMessageBoxComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        bool success = GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Title")
        {
            this->title->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Message")
        {
            this->message->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ResultEventName")
        {
            this->setResultEventName(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "StylesCount")
        {
            this->stylesCount->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        this->styles.resize(this->stylesCount->getUInt());

        for (size_t i = 0; i < this->styles.size(); i++)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Style" + Ogre::StringConverter::toString(i))
            {
                Ogre::String stylesName = XMLConverter::getAttrib(propertyElement, "data");

                this->styles[i] = new Variant(MyGUIMessageBoxComponent::AttrStyle() + Ogre::StringConverter::toString(i), std::vector<Ogre::String>(), this->attributes);
                this->styles[i]->setListSelectedValue(stylesName);
                propertyElement = propertyElement->next_sibling("property");

                this->styles[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }

        return success;
    }

    GameObjectCompPtr MyGUIMessageBoxComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        return nullptr;
    }

    bool MyGUIMessageBoxComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUIMessageBoxComponent] Init MyGUI combo box component for game object: " + this->gameObjectPtr->getName());

        std::vector<Ogre::String> stylesNames = {"Ok", "Yes", "No", "Abord", "Retry", "Ignore", "Cancel", "Try", "Continue", "IconInfo", "IconQuest", "IconError", "IconWarning"};

        for (size_t i = 0; i < this->styles.size(); i++)
        {
            // First get selected style name
            Ogre::String selectedStyleName = this->styles[i]->getListSelectedValue();
            // Fill list
            this->styles[i]->setValue(stylesNames);
            // Reset selected style name
            this->styles[i]->setListSelectedValue(selectedStyleName);
        }

        return true;
    }

    void MyGUIMessageBoxComponent::update(Ogre::Real dt, bool notSimulating)
    {
        this->isSimulating = !notSimulating;
    }

    bool MyGUIMessageBoxComponent::connect(void)
    {
        bool success = GameObjectComponent::connect();

        this->setActivated(this->activated->getBool());

        return success;
    }

    bool MyGUIMessageBoxComponent::disconnect(void)
    {
        this->setActivated(false);

        return GameObjectComponent::disconnect();
    }

    void MyGUIMessageBoxComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (MyGUIMessageBoxComponent::AttrActivated() == attribute->getName())
        {
            this->activated->setValue(attribute->getBool());
        }
        else if (MyGUIMessageBoxComponent::AttrTitle() == attribute->getName())
        {
            this->title->setValue(attribute->getString());
        }
        else if (MyGUIMessageBoxComponent::AttrMessage() == attribute->getName())
        {
            this->message->setValue(attribute->getString());
        }
        else if (MyGUIMessageBoxComponent::AttrResultEventName() == attribute->getName())
        {
            this->setResultEventName(attribute->getString());
        }
        else if (MyGUIMessageBoxComponent::AttrStylesCount() == attribute->getName())
        {
            this->setStylesCount(attribute->getUInt());
        }
        else
        {
            for (size_t i = 0; i < this->styles.size(); i++)
            {
                if (MyGUIMessageBoxComponent::AttrStyle() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->styles[i]->setValue(attribute->getListSelectedValue());
                }
            }
        }
    }

    void MyGUIMessageBoxComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Title"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->title->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Message"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->message->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ResultEventName"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->resultEventName->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "StylesCount"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stylesCount->getUInt())));
        propertiesXML->append_node(propertyXML);

        for (size_t i = 0; i < this->styles.size(); i++)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "Style" + Ogre::StringConverter::toString(i))));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->styles[i]->getListSelectedValue())));
            propertiesXML->append_node(propertyXML);
        }
    }

    void MyGUIMessageBoxComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
        if (true == this->isSimulating)
        {
            if (true == activated)
            {
                MyGUI::MessageBoxStyle tempStyle;

                for (size_t i = 0; i < this->styles.size(); i++)
                {
                    Ogre::String style = this->styles[i]->getListSelectedValue();
                    if ("Ok" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Ok;
                    }
                    else if ("Yes" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Yes;
                    }
                    else if ("No" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::No;
                    }
                    else if ("Abort" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Abort;
                    }
                    else if ("Retry" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Retry;
                    }
                    else if ("Ignore" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Ignore;
                    }
                    else if ("Cancel" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Cancel;
                    }
                    else if ("Try" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Try;
                    }
                    else if ("Continue" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::Continue;
                    }

                    else if ("IconInfo" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::IconInfo;
                    }
                    else if ("IconQuest" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::IconQuest;
                    }
                    else if ("IconError" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::IconError;
                    }
                    else if ("IconWarning" == style)
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::IconWarning;
                    }
                    else
                    {
                        tempStyle |= MyGUI::MessageBoxStyle::IconDefault;
                    }
                }

                GraphicsModule::RenderCommand renderCommand = [this, tempStyle]()
                {
                    this->messageBox =
                        MyGUI::Message::createMessageBox(MyGUI::LanguageManager::getInstancePtr()->replaceTags(TranslationModule::getInstance()->translate(this->title->getString())),
                            MyGUI::LanguageManager::getInstancePtr()->replaceTags(TranslationModule::getInstance()->translate(this->message->getString())), tempStyle, "Popup", true);

                    this->messageBox->eventMessageBoxResult += MyGUI::newDelegate(this, &MyGUIMessageBoxComponent::notifyMessageBoxEnd);
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::setActivated");
            }
        }

        if (false == activated)
        {
            if (nullptr != this->messageBox)
            {
                GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    this->messageBox->endMessage();
                };
                NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MyGUIComboBoxComponent::setActivated2");
            }
        }
    }

    bool MyGUIMessageBoxComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    Ogre::String MyGUIMessageBoxComponent::getClassName(void) const
    {
        return "MyGUIMessageBoxComponent";
    }

    Ogre::String MyGUIMessageBoxComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void MyGUIMessageBoxComponent::setTitle(const Ogre::String& title)
    {
        this->title->setValue(title);
    }

    Ogre::String MyGUIMessageBoxComponent::getTitle(void) const
    {
        return this->title->getString();
    }

    void MyGUIMessageBoxComponent::setMessage(const Ogre::String& message)
    {
        this->message->setValue(message);
    }

    Ogre::String MyGUIMessageBoxComponent::getMessage(void) const
    {
        return this->message->getString();
    }

    void MyGUIMessageBoxComponent::setResultEventName(const Ogre::String& resultEventName)
    {
        this->resultEventName->setValue(resultEventName);
        this->resultEventName->addUserData(GameObject::AttrActionGenerateLuaFunction(), resultEventName + "(thisComponent, result)=" + this->getClassName());
    }

    Ogre::String MyGUIMessageBoxComponent::getResultEventName(void) const
    {
        return this->resultEventName->getString();
    }

    void MyGUIMessageBoxComponent::setStylesCount(unsigned int stylesCount)
    {
        this->stylesCount->setValue(stylesCount);

        size_t oldSize = this->styles.size();

        if (stylesCount > oldSize)
        {
            this->styles.resize(stylesCount);

            std::vector<Ogre::String> stylesNames = {"Ok", "Yes", "No", "Abord", "Retry", "Ignore", "Cancel", "Try", "Continue", "IconInfo", "IconQuest", "IconError", "IconWarning"};

            for (size_t i = oldSize; i < this->styles.size(); i++)
            {
                this->styles[i] = new Variant(MyGUIMessageBoxComponent::AttrStyle() + Ogre::StringConverter::toString(i), stylesNames, this->attributes);
                this->styles[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }
        else if (stylesCount < oldSize)
        {
            this->eraseVariants(this->styles, stylesCount);
        }
    }

    unsigned int MyGUIMessageBoxComponent::getStylesCount(void) const
    {
        return this->stylesCount->getUInt();
    }

    void MyGUIMessageBoxComponent::setStyle(unsigned int index, const Ogre::String& style)
    {
        if (index >= this->styles.size())
        {
            index = static_cast<unsigned int>(this->styles.size()) - 1;
        }
        this->styles[index]->setListSelectedValue(style);
    }

    Ogre::String MyGUIMessageBoxComponent::getStyle(unsigned int index) const
    {
        if (index >= this->styles.size())
        {
            return "";
        }
        return this->styles[index]->getListSelectedValue();
    }

        void MyGUIMessageBoxComponent::notifyMessageBoxEnd(MyGUI::Message* sender, MyGUI::MessageBoxStyle result)
    {
        if (true == this->isSimulating)
        {
            // Call also function in lua script, if it does exist in the lua script component
            if (nullptr != this->gameObjectPtr->getLuaScript() && false == this->resultEventName->getString().empty())
            {
                // Resolved NOW rather than inside the command: the variant is read at trigger
                // time, not one or more frames later when its value may already differ.
                const Ogre::String capturedEventName = this->resultEventName->getString();

                // Lua gets the pressed button as a plain number (the value of MessageBoxStyle.Yes, .No ... in Lua). The MyGUI::MessageBoxStyle object
                // itself arrived in Lua as userdata, and 'result == MessageBoxStyle.Yes' (a number) was never true: e.g. deleting a player in the
                // menu did nothing after "Yes".
                int resultValue = static_cast<int>(MyGUI::MessageBoxStyle::None);
                const MyGUI::MessageBoxStyle::Enum buttons[] = {MyGUI::MessageBoxStyle::Ok, MyGUI::MessageBoxStyle::Yes, MyGUI::MessageBoxStyle::No, MyGUI::MessageBoxStyle::Abort, MyGUI::MessageBoxStyle::Retry, MyGUI::MessageBoxStyle::Ignore,
                    MyGUI::MessageBoxStyle::Cancel, MyGUI::MessageBoxStyle::Try, MyGUI::MessageBoxStyle::Continue, MyGUI::MessageBoxStyle::Button1, MyGUI::MessageBoxStyle::Button2, MyGUI::MessageBoxStyle::Button3, MyGUI::MessageBoxStyle::Button4};
                for (const MyGUI::MessageBoxStyle::Enum button : buttons)
                {
                    if (result == MyGUI::MessageBoxStyle(button))
                    {
                        resultValue = static_cast<int>(button);
                        break;
                    }
                }

                // The weak pointer covers this component being destroyed between enqueueing and
                // execution. It matters more here than in the other MyGUI callbacks, because
                // 'this' is not merely used internally - it is handed to lua as an argument
                // below, so the command must not run at all once the component is gone.
                boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();

                NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, capturedEventName, resultValue]()
                {
                    boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
                    if (nullptr == strongThis)
                    {
                        return;
                    }

                    // The other MyGUI components re-check both of these inside their commands;
                    // this one had no checks at all, even though it runs just as deferred.
                    if (false == this->isSimulating)
                    {
                        return;
                    }

                    LuaScript* luaScript = this->gameObjectPtr->getLuaScript();
                    if (nullptr == luaScript)
                    {
                        return;
                    }

                    luaScript->callTableFunction(capturedEventName, this, resultValue);
                };
                NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
            }
        }
        // Note: Internally in MyGUI MessageBox, after event handled, the message box will be destroyed, hence its sufficient, to just reset the pointer.
        this->messageBox = nullptr;
    }


    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    MyGUITrackComponent::MyGUITrackComponent() :
        GameObjectComponent(),
        activated(new Variant(MyGUITrackComponent::AttrActivated(), true, this->attributes)),
        cameraId(new Variant(MyGUITrackComponent::AttrCameraId(), static_cast<unsigned long>(0), this->attributes, true)),
        widgetId(new Variant(MyGUITrackComponent::AttrWidgetId(), static_cast<unsigned long>(0), this->attributes, true)),
        offsetPosition(new Variant(MyGUITrackComponent::AttrOffsetPosition(), Ogre::Vector2::ZERO, this->attributes)),
        oldActivated(false),
        camera(nullptr),
        widget(nullptr),
        isSimulating(false)
    {
    }

    MyGUITrackComponent::~MyGUITrackComponent()
    {
    }

    bool MyGUITrackComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->setActivated(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CameraId")
        {
            this->setCameraId(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WidgetId")
        {
            this->setWidgetId(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OffsetPosition")
        {
            this->setOffsetPosition(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        return true;
    }

    bool MyGUITrackComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[MyGUITrackComponent] Init mygui track component for game object: " + this->gameObjectPtr->getName());

        return true;
    }

    GameObjectCompPtr MyGUITrackComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        MyGUITrackCompPtr clonedCompPtr(boost::make_shared<MyGUITrackComponent>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setCameraId(this->cameraId->getULong());
        clonedCompPtr->setWidgetId(this->widgetId->getULong());
        clonedCompPtr->setOffsetPosition(this->offsetPosition->getVector2());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    void MyGUITrackComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (false == notSimulating)
        {
            if (nullptr != this->camera && nullptr != this->widget)
            {
                const Ogre::Aabb& aaBB = this->gameObjectPtr->getMovableObject()->getLocalAabb();

                Ogre::Vector3 minimum = aaBB.getMinimum();
                Ogre::Vector3 maximum = aaBB.getMaximum();
                Ogre::Vector3 corners[8];
                // Ogre::Vector3 mMinimum(-1,-1,-1);
                // Ogre::Vector3 mMaximum(1,1,1);
                // mMinimum*=100.0f;
                // mMaximum*=100.0f;
                corners[0] = minimum;
                corners[1] = Ogre::Vector3(minimum.x, maximum.y, minimum.z);
                corners[2] = Ogre::Vector3(maximum.x, maximum.y, minimum.z);
                corners[3] = Ogre::Vector3(maximum.x, minimum.y, minimum.z);
                corners[4] = maximum;
                corners[5] = Ogre::Vector3(minimum.x, maximum.y, maximum.z);
                corners[6] = Ogre::Vector3(minimum.x, minimum.y, maximum.z);
                corners[7] = Ogre::Vector3(maximum.x, minimum.y, maximum.z);

                Ogre::Vector3 point = (corners[0] + corners[2] + corners[4] + corners[6]) / 4.0f;

                // Just show widget when camera points to it
                Ogre::Plane cameraPlane = Ogre::Plane(Ogre::Vector3(camera->getDerivedOrientation().zAxis()), camera->getDerivedPosition());
                /*if (cameraPlane.getSide(point) != Ogre::Plane::NEGATIVE_SIDE)
                {
                    this->pOverlay->hide();
                    return;
                }*/

                // Get 2D display coordinates for point
                point = camera->getProjectionMatrix() * (camera->getViewMatrix() * point);
                // point.y = point.y + 0.25f;

                // Calibrate in overlay coordinate system [-1, 1] to [0, 1]
                Ogre::Real x = ((point.x / 2) + 0.5f) + this->offsetPosition->getVector2().x;
                Ogre::Real y = (1 - ((point.y / 2) + 0.5f)) + this->offsetPosition->getVector2().y;

                // Actualize position and set at widget center
                // Attention: Width must be real und re-calculated?
                auto closureFunction = [this, x, y](Ogre::Real renderDt)
                {
                    this->widget->setRealPosition(x - static_cast<Ogre::Real>(this->widget->getWidth() / 2), y);
                };
                Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);

                // this->widget->setVisible(true);
            }
        }
    }

    bool MyGUITrackComponent::connect(void)
    {
        GameObjectComponent::connect();

        GameObjectPtr cameraGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->cameraId->getULong());
        if (nullptr != cameraGameObjectPtr)
        {
            auto cameraCompPtr = NOWA::makeStrongPtr(cameraGameObjectPtr->getComponent<CameraComponent>());
            if (nullptr != cameraCompPtr)
            {
                this->camera = cameraCompPtr->getCamera();
            }
        }

        for (unsigned int i = 0; i < this->gameObjectPtr->getComponents()->size(); i++)
        {
            auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(i));
            if (nullptr != gameObjectCompPtr)
            {
                auto myGuiCompPtr = boost::dynamic_pointer_cast<MyGUIComponent>(gameObjectCompPtr);
                if (nullptr != myGuiCompPtr && myGuiCompPtr->getId() == this->widgetId->getULong())
                {
                    this->widget = myGuiCompPtr->getWidget();
                    break;
                }
            }
        }

        return true;
    }

    bool MyGUITrackComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        this->camera = nullptr;
        this->widget = nullptr;

        return true;
    }

    void MyGUITrackComponent::pause(void)
    {
        // Note: When an appstate is changed, all widgets from the previous AppState remain active (visible), hence hide them
        this->oldActivated = this->activated->getBool();
        this->setActivated(false);
    }

    void MyGUITrackComponent::resume(void)
    {
        // Set the activated state, to the old stored activated state again
        this->setActivated(this->oldActivated);
    }

    bool MyGUITrackComponent::onCloned(void)
    {
        // Search for the prior id of the cloned game object and set the new id and set the new id, if not found set better 0, else the game objects may be corrupt!
        // Attention: How about parent id etc. because when a widget is cloned, its internal id will be re-generated, so the parent id from another widget that should point to this widget is no more valid!
        GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getClonedGameObjectFromPriorId(this->cameraId->getULong());
        if (nullptr != gameObjectPtr)
        {
            this->cameraId->setValue(gameObjectPtr->getId());
        }
        else
        {
            this->cameraId->setValue(static_cast<unsigned long>(0));
        }

        this->widgetId->setValue(static_cast<unsigned long>(0));

        for (unsigned int i = 0; i < this->gameObjectPtr->getComponents()->size(); i++)
        {
            auto gameObjectCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponentByIndex(i));
            if (nullptr != gameObjectCompPtr)
            {
                auto myGuiCompPtr = boost::dynamic_pointer_cast<MyGUIComponent>(gameObjectCompPtr);
                if (nullptr != myGuiCompPtr && (myGuiCompPtr->getId() == this->widgetId->getULong() || myGuiCompPtr->getPriorId() == this->widgetId->getULong()))
                {
                    // blur the trace --> No do not blur the trace, else other game objects with joints, that are referring to this id, would not able to set this joint as predecessor!
                    // For example a catapult with 4 wheels, where each wheel does reference the catapult!
                    // it->second->internalSetPriorId(0);
                    this->widgetId->setValue(myGuiCompPtr->getId());
                    break;
                }
            }
        }
        // Since connect is called during cloning process, it does not make sense to process furher here, but only when simulation started!
        return true;
    }

    void MyGUITrackComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
    }

    void MyGUITrackComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (MyGUITrackComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (MyGUITrackComponent::AttrCameraId() == attribute->getName())
        {
            this->setCameraId(attribute->getULong());
        }
        else if (MyGUITrackComponent::AttrWidgetId() == attribute->getName())
        {
            this->setWidgetId(attribute->getULong());
        }
        else if (MyGUITrackComponent::AttrOffsetPosition() == attribute->getName())
        {
            this->setOffsetPosition(attribute->getVector2());
        }
    }

    void MyGUITrackComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CameraId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cameraId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WidgetId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->widgetId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OffsetPosition"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->offsetPosition->getVector2())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String MyGUITrackComponent::getClassName(void) const
    {
        return "MyGUITrackComponent";
    }

    Ogre::String MyGUITrackComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void MyGUITrackComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool MyGUITrackComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void MyGUITrackComponent::setCameraId(unsigned long cameraId)
    {
        this->cameraId->setValue(cameraId);
    }

    unsigned long MyGUITrackComponent::setCameraId(void) const
    {
        return this->cameraId->getULong();
    }

    void MyGUITrackComponent::setWidgetId(unsigned long widgetId)
    {
        this->widgetId->setValue(widgetId);
    }

    unsigned long MyGUITrackComponent::getWidgetId(void) const
    {
        return this->widgetId->getULong();
    }

    void MyGUITrackComponent::setOffsetPosition(const Ogre::Vector2& offsetPosition)
    {
        this->offsetPosition->setValue(offsetPosition);
    }

    Ogre::Vector2 MyGUITrackComponent::getOffsetPosition(void) const
    {
        return this->offsetPosition->getVector2();
    }

}; // namespace end