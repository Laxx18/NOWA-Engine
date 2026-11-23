/*
Copyright (c) 2025 Lukas Kalinowski

GPL v3
*/

#ifndef VIRTUALNUMPADCOMPONENT_H
#define VIRTUALNUMPADCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"
#include "modules/InputDeviceModule.h"

namespace NOWA
{

    /**
     * @brief		On screen number pad for a code lock (e.g. a treasure chest), which can be operated with a gamepad, the mouse and the keyboard.
     *				The entered digits are shown in a display above the keys. If a 'Code' is set, OK only closes the pad when the digits match it,
     *				a wrong code flashes in the display and is cleared again. Without a 'Code' every input is accepted and reported via lua.
     *
     *				Gamepad controls (with the default button mapping): D-Pad / left stick moves over the keys, A (JUMP) presses the key under the cursor,
     *				B (ACTION) deletes the last digit (on an empty display it cancels), Start (START) is OK and Select (INVENTORY) cancels.
     *				Keyboard: the digit keys (also of the numeric block), Backspace and Return.
     */
    class EXPORTED VirtualNumpadComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<VirtualNumpadComponent> VirtualNumpadComponentPtr;

        enum KeyType
        {
            KEY_DIGIT,
            KEY_BACKSPACE,
            KEY_CANCEL,
            KEY_ACCEPT
        };

        struct KeyEntry
        {
            KeyType type;
            Ogre::String caption;
            int row;
            // Relative to the client area of the window (0..1)
            Ogre::Real left;
            Ogre::Real top;
            Ogre::Real width;
            Ogre::Real height;
            Ogre::Real centerX;
            // Only touched on the render thread
            MyGUI::Button* button;
        };

    public:
        VirtualNumpadComponent();

        virtual ~VirtualNumpadComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         */
        virtual void initialise() override;

        /**
         * @see		Ogre::Plugin::shutdown
         */
        virtual void shutdown() override;

        /**
         * @see		Ogre::Plugin::uninstall
         */
        virtual void uninstall() override;

        /**
         * @see		Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see		Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         * @note		true opens the number pad, false closes it like cancel().
         */
        virtual void setActivated(bool activated) override;

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("VirtualNumpadComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "VirtualNumpadComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see		GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: On screen number pad for a code lock, e.g. a treasure chest. Open it from lua with setActivated(true) or open(). "
                   "If 'Code' is set, OK only closes the pad when the entered digits match, a wrong code flashes and is cleared. "
                   "Gamepad: D-Pad moves, JUMP presses the key, ACTION deletes (on an empty display it cancels), START is OK, INVENTORY cancels. "
                   "Keyboard: digit keys, Backspace, Return. Lock the player movement while it is open, because it uses the same UP / DOWN / LEFT / RIGHT actions.";
        }

        /**
         * @see		GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @brief		Opens the number pad with an empty display.
         */
        void open(void);

        /**
         * @brief		Like pressing OK: closes the pad, if no 'Code' is set or the entered digits match it. A wrong code flashes and the pad stays open.
         */
        void accept(void);

        /**
         * @brief		Closes the pad without accepting.
         */
        void cancel(void);

        /**
         * @brief		Sets the code, which must be entered (digits only). An empty code accepts every input.
         */
        void setCode(const Ogre::String& code);

        Ogre::String getCode(void) const;

        /**
         * @brief		Sets the maximum count of digits, which can be entered.
         */
        void setCodeLength(unsigned long codeLength);

        unsigned long getCodeLength(void) const;

        /**
         * @brief		Sets the caption of the window, e.g. "Code".
         */
        void setCaption(const Ogre::String& caption);

        Ogre::String getCaption(void) const;

        /**
         * @brief		Sets the relative position of the window (0 = top/left, 1 = bottom/right)
         */
        void setRelativePosition(const Ogre::Vector2& relativePosition);

        Ogre::Vector2 getRelativePosition(void) const;

        /**
         * @brief		Sets the maximum size of the window (fraction of the screen). The pad keeps its proportion and fits into this box.
         */
        void setRelativeSize(const Ogre::Vector2& relativeSize);

        Ogre::Vector2 getRelativeSize(void) const;

        void setNavigationDelay(Ogre::Real navigationDelay);

        Ogre::Real getNavigationDelay(void) const;

        void setWrongCodeTime(Ogre::Real wrongCodeTime);

        Ogre::Real getWrongCodeTime(void) const;

        void setSuspendPadFocus(bool suspendPadFocus);

        bool getSuspendPadFocus(void) const;

        /**
         * @brief		Gets the digits entered so far.
         */
        Ogre::String getText(void) const;

        /**
         * @brief		Sets the digits. Everything that is no digit is left out, the text is cut to the code length.
         */
        void setText(const Ogre::String& text);

        /**
         * @brief		Sets a lua closure which is called whenever the digits changed: function(text)
         */
        void reactOnTextChanged(luabind::object closureFunction);

        /**
         * @brief		Sets a lua closure which is called when OK was pressed with a wrong code: function(text). The pad stays open.
         */
        void reactOnWrongCode(luabind::object closureFunction);

        /**
         * @brief		Sets a lua closure which is called when the pad has been closed: function(accepted, text). accepted is only true for the right code
         *				(or for any input, if no 'Code' is set).
         */
        void reactOnClosed(luabind::object closureFunction);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrCode(void)
        {
            return "Code";
        }
        static const Ogre::String AttrCodeLength(void)
        {
            return "Code Length";
        }
        static const Ogre::String AttrCaption(void)
        {
            return "Caption";
        }
        static const Ogre::String AttrRelativePosition(void)
        {
            return "Relative Position";
        }
        static const Ogre::String AttrRelativeSize(void)
        {
            return "Relative Size";
        }
        static const Ogre::String AttrNavigationDelay(void)
        {
            return "Navigation Delay";
        }
        static const Ogre::String AttrWrongCodeTime(void)
        {
            return "Wrong Code Time";
        }
        static const Ogre::String AttrSuspendPadFocus(void)
        {
            return "Suspend Pad Focus";
        }
        static const Ogre::String AttrWindowSkin(void)
        {
            return "Window Skin";
        }
        static const Ogre::String AttrButtonSkin(void)
        {
            return "Button Skin";
        }
        static const Ogre::String AttrEditBoxSkin(void)
        {
            return "Edit Box Skin";
        }

    private:
        // ---- Logic thread -------------------------------------------------------------------
        void buildLayout(void);

        void pressKey(int index);

        void moveCursor(int directionX, int directionY);

        void appendDigit(const Ogre::String& digit);

        void removeLastDigit(void);

        void notifyTextChanged(void);

        void notifyWrongCode(const Ogre::String& wrongText);

        void closeNumpad(bool accepted, bool notifyLua);

        void suspendPadFocus(void);

        void resumePadFocus(void);

        bool readDirection(int& directionX, int& directionY) const;

        bool isActionDownAnywhere(InputDeviceModule::Action action) const;

        // Digit keys of the keyboard: -1 = none, 0..9 = digit, 10 = backspace, 11 = return
        int readKeyboardKey(void) const;

        // The text of the display: the digits and a '_' for every digit still missing, or the wrong code message
        Ogre::String buildDisplayText(void) const;

        // Pushes the current state to the widgets (render thread, fire and forget)
        void refreshVisuals(void);

        // ---- Render thread ------------------------------------------------------------------
        void createWidgets(const Ogre::Vector2& position, const Ogre::Vector2& size, const Ogre::String& caption);

        void destroyWidgets(void);

        void applyVisuals(int cursor, const Ogre::String& displayText, bool wrong);

        // A default constructed luabind::object has no lua state. Calling luabind::type() on it crashes, so it is checked first.
        static bool isLuaFunction(const luabind::object& closureFunction);

        // MyGUI callback, comes from the render thread
        void notifyKeyClicked(MyGUI::Widget* sender);

    private:
        Ogre::String name;
        bool isSimulating;
        bool widgetsCreated;

        // Render thread only
        MyGUI::Window* window;
        MyGUI::EditBox* display;

        // Layout, built on the logic thread. The 'button' pointers are written on the render thread while open() waits.
        std::vector<KeyEntry> keyEntries;
        std::vector<std::vector<int>> keyRows;
        // Height of the display, relative to the client area
        Ogre::Real displayTop;
        Ogre::Real displayHeight;

        // Logic thread state
        int cursorIndex;
        Ogre::String text;
        Ogre::Real navigationTimer;
        // > 0 while a wrong code is shown in the display
        Ogre::Real wrongCodeTimer;
        bool confirmWasDown;
        bool backspaceWasDown;
        bool acceptWasDown;
        bool cancelWasDown;
        int lastKeyboardKey;

        std::vector<unsigned long> suspendedPadFocusGameObjectIds;

        luabind::object textChangedClosureFunction;
        luabind::object wrongCodeClosureFunction;
        luabind::object closedClosureFunction;

        Variant* activated;
        Variant* code;
        Variant* codeLength;
        Variant* caption;
        Variant* relativePosition;
        Variant* relativeSize;
        Variant* navigationDelay;
        Variant* wrongCodeTime;
        Variant* windowSkin;
        Variant* buttonSkin;
        Variant* editBoxSkin;
        Variant* suspendPadFocusVariant;
    };

}; // namespace end

#endif
