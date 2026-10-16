#ifndef MYGUI_PAD_FOCUS_COMPONENT_H
#define MYGUI_PAD_FOCUS_COMPONENT_H

#include "GameObjectComponent.h"
#include "gameobject/GameObjectComponent.h"

namespace MyGUI
{
    class Widget;
}

namespace NOWA
{
    class MyGUIComponent;

    /**
     * @class 	MyGUIPadFocusComponent
     * @brief 	Gamepad and keyboard navigation for MyGUI widgets, without any pointer emulation.
     *
     *			Instead of moving a free cursor, the focus jumps from widget to widget and the mouse is snapped onto the
     *			center of the focused widget (InputDeviceCore::setMousePosition). Everything else follows for free:
     *			- MyGUI draws its own hover state, so no highlight code is necessary
     *			- A confirm press is injected as a real MyGUI mouse press plus release, so each widget's existing
     *			  'mouseClickEventName' / reactOnMouseButtonClick closure is called, exactly as with a real mouse
     *			- An inventory (MyGUIItemBoxComponent) contributes one focus target per slot, so item boxes behave
     *			  like a grid of buttons, including tool tips and the slot's select/active visuals
     *			- Mouse and gamepad never fight each other, because there is only one cursor. Moving the real mouse
     *			  simply takes over
     *
     *			Which widgets take part is decided by the MyGUI components themselves: everything whose isFocusable()
     *			returns true, that is a MyGUIButtonComponent, MyGUICheckBoxComponent, MyGUIListBoxComponent,
     *			MyGUIComboBoxComponent or MyGUIItemBoxComponent with its 'Focusable' property switched on. The game object
     *			does not matter, so a whole menu may sit as a pile of components on one single global game object.
     *			- The targets are collected anew on every step, every confirm and periodically, inside the same render
     *			  command that uses them. Widgets which appear, vanish or slide in (MyGUIPositionControllerComponent) are
     *			  therefore found without calling refreshFocusTargets()
     *			- A list box changes its selection with UP / DOWN, a combo box with LEFT / RIGHT (see MyGUIComponent::padNavigate)
     *			- While a MyGUIMessageBoxComponent shows its message box, only its buttons are targets. The back action
     *			  presses its last button (e.g. 'No')
     *			- The back action calls the reactOnBack closure otherwise, e.g. to leave a sub menu
     *
     *			The component is a mode: it is switched on and off from lua (setActivated), e.g. when the player stands
     *			at a point of interest or opens the inventory. While it is active, the mapped UP / DOWN / LEFT / RIGHT
     *			actions step the focus, which is why the player movement should be locked by the script in the meantime.
     */
    class EXPORTED MyGUIPadFocusComponent : public GameObjectComponent
    {
    public:
        typedef boost::shared_ptr<MyGUIPadFocusComponent> MyGUIPadFocusCompPtr;

    public:
        MyGUIPadFocusComponent();

        virtual ~MyGUIPadFocusComponent();

        /////////////////////////////////////////////////////////////////////////////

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
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating) override;

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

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

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("MyGUIPadFocusComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "MyGUIPadFocusComponent";
        }

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Gamepad and keyboard navigation for MyGUI widgets. Every MyGUI component with its 'Focusable' property switched on becomes a "
                   "focus target, no matter on which game object it sits. The mapped UP / DOWN / LEFT / RIGHT actions move the focus to the nearest widget "
                   "in that direction, the mouse is snapped onto it, and the confirm action injects a real MyGUI click, so the widget's own click closure "
                   "is called. A MyGUIItemBoxComponent contributes one target per inventory slot.\n"
                   "Note: This component is a mode. Activate it from lua (setActivated(true)) and lock the player movement while it is active, because "
                   "it uses the same UP / DOWN / LEFT / RIGHT actions as the player controller.";
        }

        /////////////////////////////////////////////////////////////////////////////

        /**
         * @brief	Switches the pad navigation on or off. On activation the focus targets are collected again and the
         *			focus is placed on the first one.
         */
        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        void setNavigationDelay(Ogre::Real navigationDelay);

        Ogre::Real getNavigationDelay(void) const;

        void setConfirmAction(const Ogre::String& confirmAction);

        Ogre::String getConfirmAction(void) const;

        void setShowPointer(bool showPointer);

        bool getShowPointer(void) const;

        void setBackAction(const Ogre::String& backAction);

        Ogre::String getBackAction(void) const;

        /////////////////////////////////////////////////////////////////////////////

        /**
         * @brief	Collects the focus targets again. Necessary whenever widgets appeared, vanished or moved, e.g. after
         *			the inventory received its first item.
         */
        void refreshFocusTargets(void);

        /**
         * @brief	Steps the focus to the next target in collection order. Meant for a shoulder button, which cycles
         *			through everything without caring about the geometry.
         */
        void focusNext(void);

        /**
         * @brief	Steps the focus to the previous target in collection order.
         */
        void focusPrevious(void);

        /**
         * @brief	Injects a MyGUI mouse press plus release on the focused widget, which makes it a real click. A list box
         *			or combo box handles the confirm itself (accept the selected entry / step to the next entry).
         */
        void confirm(void);

        /**
         * @brief	Triggers the back action: Presses the last button of a shown message box, otherwise calls the reactOnBack closure.
         */
        void back(void);

        /**
         * @brief	Gets the id of the game object the focused widget belongs to, or 0, if nothing is focused.
         */
        unsigned long getFocusedGameObjectId(void) const;

        /**
         * @brief	Gets the inventory slot index of the focused target, or -1, if the focused widget is not an
         *			inventory slot.
         */
        int getFocusedSlotIndex(void) const;

        /**
         * @brief	Lua closure function gets called each time the focus moved to another widget. It receives the game
         *			object id of the widget (as string) and the inventory slot index (-1 if it is no inventory slot).
         * @param[in] closureFunction The closure function set.
         */
        void reactOnFocusChanged(luabind::object closureFunction);

        /**
         * @brief	Lua closure function gets called, if the back action is pressed and no message box is shown, e.g. to leave a sub menu.
         * @param[in] closureFunction The closure function set.
         */
        void reactOnBack(luabind::object closureFunction);

        /////////////////////////////////////////////////////////////////////////////

        static Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static Ogre::String AttrNavigationDelay(void)
        {
            return "Navigation Delay";
        }
        static Ogre::String AttrConfirmAction(void)
        {
            return "Confirm Action";
        }
        static Ogre::String AttrShowPointer(void)
        {
            return "Show Pointer";
        }
        static Ogre::String AttrBackAction(void)
        {
            return "Back Action";
        }

    private:
        /**
         * @brief	One focusable thing on the screen. A plain widget, or one slot of an inventory.
         */
        struct FocusTarget
        {
            unsigned long gameObjectId;
            int slotIndex;
            int centerX;
            int centerY;
            // The absolute rectangle. The neighbour search measures between the edges, see findNeighbourTarget().
            int left;
            int top;
            int width;
            int height;
            // Identity of the target across rebuilds and the widget to act on. Only dereferenced on the render thread, inside the command which collected it.
            MyGUI::Widget* widget;
            // nullptr for an inventory slot or a message box button.
            MyGUIComponent* component;
        };

        /**
         * @brief	What processRequest() shall do after the targets have been collected.
         */
        enum PadRequest
        {
            REQUEST_REFRESH = 0,
            REQUEST_STEP,
            REQUEST_CONFIRM,
            REQUEST_BACK,
            REQUEST_NEXT,
            REQUEST_PREVIOUS
        };

    private:
        /**
         * @brief	Collects the focus targets (every MyGUI component of the whole scene whose isFocusable() returns true, plus the buttons of a
         *			shown message box) and executes the request on them, all inside ONE render command. Doing both in the same command is what makes
         *			the widget pointers safe: nothing can destroy a widget between collecting and using it.
         */
        void processRequest(PadRequest request, int directionX = 0, int directionY = 0);

        /**
         * @brief	Finds the nearest target in the given screen direction, or -1, if there is none. Targets inside a 45 degree cone around the
         *			direction are preferred, so a row of buttons is not left by accident. If the cone is empty, the nearest target in that direction is taken.
         *			For a straight direction the distance is measured between the edges of the widgets, not between their centers, so a big widget
         *			(e.g. a list box) right next to the current one wins against a small button behind it.
         */
        static int findNeighbourTarget(const std::vector<FocusTarget>& targets, int currentIndex, int directionX, int directionY);

        /**
         * @brief	Reads the mapped UP / DOWN / LEFT / RIGHT actions of every gamepad and, if includeKeyboard is true, of the keyboard.
         * @return	true, if any direction is currently pressed.
         */
        bool readDirection(int& directionX, int& directionY, bool includeKeyboard);

        /**
         * @brief	Reads the configured confirm action of every gamepad and, if includeKeyboard is true, of the keyboard.
         */
        bool readConfirm(bool includeKeyboard);

        /**
         * @brief	Reads the configured back action of every gamepad and, if includeKeyboard is true, of the keyboard.
         */
        bool readBack(bool includeKeyboard);

        /**
         * @brief	Whether the given action is down on any gamepad and, if includeKeyboard is true, on the keyboard.
         */
        bool isActionDownAnywhere(int action, bool includeKeyboard) const;

        /**
         * @brief	Whether any of the actions this component reacts on is down on the keyboard.
         */
        bool isKeyboardActionDown(void) const;

        /**
         * @brief	Whether a writable MyGUI edit box has the key focus. The keyboard is ignored then, so that typing a name with
         *			W, A, S, D, E or space does not move the focus, go back or click. Asks the render thread, hence only called while a key is down.
         */
        bool isTextInputFocused(void) const;

        /**
         * @brief	Maps the 'Confirm Action' list value to the InputDeviceModule action, returned as int, so that this
         *			header does not need to pull in InputDeviceModule.h.
         */
        int getConfirmActionValue(void) const;

        /**
         * @brief	Maps the 'Back Action' list value to the InputDeviceModule action, returned as int.
         */
        int getBackActionValue(void) const;

    private:
        Variant* activated;
        Variant* navigationDelay;
        Variant* confirmAction;
        Variant* showPointer;
        Variant* backAction;

        std::vector<FocusTarget> focusTargets;
        int focusedIndex;
        // Identity of the focused target, survives the rebuild of the targets.
        MyGUI::Widget* focusedWidget;
        int focusedSlotIndex;
        // The focus before a message box was shown, it gets the focus back when the message box is gone.
        MyGUI::Widget* focusBeforeModalWidget;
        int focusBeforeModalSlotIndex;
        Ogre::Real navigationTimer;
        Ogre::Real refreshTimer;
        // Seconds in which the periodic refresh keeps running after the focus changed, so that the mouse follows a widget
        // which is still sliding in. Afterwards the refresh only runs while nothing is focused.
        Ogre::Real focusSettleTimer;
        bool confirmWasDown;
        bool backWasDown;
        bool needsRefresh;
        bool isSimulating;

        luabind::object focusChangedClosureFunction;
        luabind::object backClosureFunction;
    };

}; // namespace end

#endif