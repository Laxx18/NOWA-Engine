/*
Copyright (c) 2025 Lukas Kalinowski

GPL v3
*/

#ifndef SPEECHDECISIONCOMPONENT_H
#define SPEECHDECISIONCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"
#include "modules/InputDeviceModule.h"

namespace NOWA
{

    /**
     * @brief		A dialogue choice like in Gothic: the answers the player can give an NPC, one line below the other above the status bar.
     *				Any count of answers, e.g. "Oh, cool!" and "No, thanks. I will just keep going." The line under the cursor is highlighted,
     *				the player picks one and the choice is reported via lua (reactOnDecision). The answers are English in the attribute and shown
     *				in the language of the player (TranslationModule).
     *
     *				Gamepad controls (with the default button mapping): D-Pad / left stick up and down moves over the answers, A (JUMP) picks the
     *				answer under the cursor, B (ACTION) picks the 'Cancel Option' (if set). Keyboard: the arrow keys and Return. The mouse and touch
     *				point at and click the answers.
     */
    class EXPORTED SpeechDecisionComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<SpeechDecisionComponent> SpeechDecisionComponentPtr;

    public:
        SpeechDecisionComponent();

        virtual ~SpeechDecisionComponent();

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
         * @note		true shows the answers, false hides them again without a decision (like close()).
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
            return NOWA::getIdFromName("SpeechDecisionComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "SpeechDecisionComponent";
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
            return "Usage: A dialogue choice like in Gothic: the answers the player can give an NPC, one line below the other above the status bar. Open it from lua "
                   "with open(), e.g. when the speech bubble of the NPC has asked the question, and get the answer with reactOnDecision(function(index, option) ... end). "
                   "'Options' are separated by ';' and English, they are shown translated, any count. Gamepad: up / down moves, JUMP picks the answer, ACTION picks the "
                   "'Cancel Option'. Keyboard: arrow keys and Return. Lock the player movement while it is open, because it uses the same actions.";
        }

        /**
         * @see		GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @brief		Shows the answers. The cursor starts on the 'Default Option'.
         */
        void open(void);

        /**
         * @brief		Hides the answers without a decision, reactOnDecision is not called.
         */
        void close(void);

        /**
         * @brief		Picks the answer with the given index (0 = the first one) as if the player had chosen it: the answers go away and reactOnDecision is called.
         */
        void decide(int index);

        /**
         * @brief		Sets the answers, separated by ';', e.g. "Yes;No". English, they are shown translated.
         */
        void setOptions(const Ogre::String& options);

        Ogre::String getOptions(void) const;

        /**
         * @brief		Gets the count of answers.
         */
        unsigned int getOptionCount(void) const;

        /**
         * @brief		Gets the answer with the given index (English, as set), or an empty string.
         */
        Ogre::String getOptionAt(unsigned int index) const;

        /**
         * @brief		Sets the index of the answer the cursor starts on.
         */
        void setDefaultOption(unsigned int defaultOption);

        unsigned int getDefaultOption(void) const;

        /**
         * @brief		Sets the index of the answer the cancel button (gamepad B) picks. -1: the cancel button does nothing.
         */
        void setCancelOption(int cancelOption);

        int getCancelOption(void) const;

        /**
         * @brief		Gets the index of the answer under the cursor.
         */
        int getSelectedIndex(void) const;

        /**
         * @brief		Sets the relative position of the list: x = left edge, y = BOTTOM edge (0 = top/left, 1 = bottom/right). The list grows upwards
         *				with the count of answers.
         */
        void setRelativePosition(const Ogre::Vector2& relativePosition);

        Ogre::Vector2 getRelativePosition(void) const;

        /**
         * @brief		Sets the relative size: x = width of the list, y = height of ONE answer line (fraction of the screen).
         */
        void setRelativeSize(const Ogre::Vector2& relativeSize);

        Ogre::Vector2 getRelativeSize(void) const;

        void setWindowSkin(const Ogre::String& windowSkin);

        Ogre::String getWindowSkin(void) const;

        /**
         * @brief		Sets the MyGUI skin of one answer line, e.g. TextBox for plain text like in Gothic.
         */
        void setOptionSkin(const Ogre::String& optionSkin);

        Ogre::String getOptionSkin(void) const;

        /**
         * @brief		Sets the colour of the answers which are not under the cursor.
         */
        void setTextColour(const Ogre::Vector3& textColour);

        Ogre::Vector3 getTextColour(void) const;

        /**
         * @brief		Sets the colour of the answer under the cursor.
         */
        void setSelectedColour(const Ogre::Vector3& selectedColour);

        Ogre::Vector3 getSelectedColour(void) const;

        /**
         * @brief		Sets the font height of the answers in pixels. 0 = from the height of one answer line.
         */
        void setFontHeight(unsigned int fontHeight);

        unsigned int getFontHeight(void) const;

        void setNavigationDelay(Ogre::Real navigationDelay);

        Ogre::Real getNavigationDelay(void) const;

        void setSuspendPadFocus(bool suspendPadFocus);

        bool getSuspendPadFocus(void) const;

        /**
         * @brief		Sets a lua closure which is called when the player has picked an answer: function(index, option). index starts at 0, option is the English text.
         */
        void reactOnDecision(luabind::object closureFunction);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrOptions(void)
        {
            return "Options";
        }
        static const Ogre::String AttrDefaultOption(void)
        {
            return "Default Option";
        }
        static const Ogre::String AttrCancelOption(void)
        {
            return "Cancel Option";
        }
        static const Ogre::String AttrRelativePosition(void)
        {
            return "Relative Position";
        }
        static const Ogre::String AttrRelativeSize(void)
        {
            return "Relative Size";
        }
        static const Ogre::String AttrWindowSkin(void)
        {
            return "Window Skin";
        }
        static const Ogre::String AttrOptionSkin(void)
        {
            return "Option Skin";
        }
        static const Ogre::String AttrTextColour(void)
        {
            return "Text Colour";
        }
        static const Ogre::String AttrSelectedColour(void)
        {
            return "Selected Colour";
        }
        static const Ogre::String AttrFontHeight(void)
        {
            return "Font Height";
        }
        static const Ogre::String AttrNavigationDelay(void)
        {
            return "Navigation Delay";
        }
        static const Ogre::String AttrSuspendPadFocus(void)
        {
            return "Suspend Pad Focus";
        }

    private:
        // ---- Logic thread -------------------------------------------------------------------
        std::vector<Ogre::String> splitOptions(void) const;

        void moveCursor(int direction);

        void closeDecision(int decidedIndex, bool notifyLua);

        void suspendPadFocus(void);

        void resumePadFocus(void);

        int readDirection(void) const;

        bool isActionDownAnywhere(InputDeviceModule::Action action) const;

        bool isReturnDown(void) const;

        // Pushes the cursor to the answer lines (render thread, fire and forget)
        void refreshVisuals(void);

        // ---- Render thread ------------------------------------------------------------------
        void createWidgets(const Ogre::Vector2& position, const Ogre::Vector2& size, const std::vector<Ogre::String>& shownOptions, const Ogre::String& windowSkin, const Ogre::String& optionSkin, unsigned int fontHeight);

        void destroyWidgets(void);

        void applyVisuals(int cursor, const Ogre::Vector3& normalColour, const Ogre::Vector3& cursorColour);

        // A default constructed luabind::object has no lua state. Calling luabind::type() on it crashes, so it is checked first.
        static bool isLuaFunction(const luabind::object& closureFunction);

        // Index of the answer line, -1 if the widget is none of them. Render thread.
        int findOptionIndex(MyGUI::Widget* widget) const;

        // MyGUI callbacks, come from the render thread
        void notifyOptionClicked(MyGUI::Widget* sender);

        void notifyOptionFocused(MyGUI::Widget* sender, MyGUI::Widget* oldWidget);

    private:
        Ogre::String name;
        bool isSimulating;
        bool widgetsCreated;

        // Render thread only
        MyGUI::Widget* window;
        std::vector<MyGUI::TextBox*> optionLines;

        // Logic thread state
        std::vector<Ogre::String> options;
        int cursorIndex;
        Ogre::Real navigationTimer;
        bool confirmWasDown;
        bool cancelWasDown;
        bool returnWasDown;

        std::vector<unsigned long> suspendedPadFocusGameObjectIds;

        luabind::object decisionClosureFunction;

        Variant* activated;
        Variant* optionsVariant;
        Variant* defaultOption;
        Variant* cancelOption;
        Variant* relativePosition;
        Variant* relativeSize;
        Variant* windowSkin;
        Variant* optionSkin;
        Variant* textColour;
        Variant* selectedColour;
        Variant* fontHeight;
        Variant* navigationDelay;
        Variant* suspendPadFocusVariant;
    };

}; // namespace end

#endif
