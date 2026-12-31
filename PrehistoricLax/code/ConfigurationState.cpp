#include "NOWAPrecompiled.h"
#include "ConfigurationState.h"
#include "GameState.h"
#include "MyGUI_InputManager.h"
#include "modules/TranslationModule.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>

using namespace NOWA;

// Which InputDeviceModule::Action each row of the controls tab stands for, and its label.
// Attention: Never derive the action from the row index via static_cast<InputDeviceModule::Action>(i).
// The enum has other entries between the rows (e.g. RUN and COWER sit between JUMP and ATTACK_1), which once made
// "Action 2" rebind COWER instead of ATTACK_2. This table is the ONE place that says what a row is: createControlsTab (label),
// populateControlsOptions (read the current bindings) and applyControlsSettings (write them back) all use it, so they cannot drift apart.
// The row count comes from the table itself, so a new action is a single new line here.
// (ConfigurationState::ACTION_COUNT is private to the class and is not used anymore.)
namespace
{
    struct ActionRow
    {
        InputDeviceModule::Action action;
        const char* label;
    };

    // Only the actions PrehistoricLax really uses (PrehistoricLax.lua, PlayerCarry.lua, PyramidPuzzle.lua, PlayerPiano.lua, the player controller
    // WalkingStateJumpNRun, GameState). Engine actions without a meaning in the game (camera, console, save / load keys, weapons, reload, cower,
    // flash light, grid, select, pause) are not shown: they only confused the player. Their bindings stay as they are, Apply does not touch them.
    const ActionRow actionRows[] = {
        { InputDeviceModule::UP, "Move up:" },
        { InputDeviceModule::DOWN, "Move down:" },
        { InputDeviceModule::LEFT, "Move left:" },
        { InputDeviceModule::RIGHT, "Move right:" },
        { InputDeviceModule::JUMP, "Jump:" },
        { InputDeviceModule::RUN, "Run:" },
        { InputDeviceModule::DUCK, "Duck:" },
        { InputDeviceModule::SNEAK, "Sneak:" },
        { InputDeviceModule::ATTACK_1, "Attack:" },
        // The light kick of the black belt (PrehistoricLax.lua, updateKarateKeys)
        { InputDeviceModule::ATTACK_2, "Light kick:" },
        { InputDeviceModule::USE, "Use:" },
        // Tapped: the detail camera closer to Lax, held: 3D / 2D (PrehistoricLax.lua, updateCameraModeKey)
        { InputDeviceModule::CAMERA_MODE, "Camera near / 2D:" },
        // B: tapped the heavy kick of the black belt, held the spin of the sword. Closes the map, a plate, the piano and the pyramid dial
        { InputDeviceModule::ACTION, "Heavy kick / back:" },
        { InputDeviceModule::INVENTORY, "Point & click:" },
        { InputDeviceModule::MAP, "Map:" },
        // Shares the Start button with PAUSE (not shown, the game does not use it)
        { InputDeviceModule::START, "Menu:" }
    };

    const unsigned short ACTION_ROW_COUNT = static_cast<unsigned short>(sizeof(actionRows) / sizeof(actionRows[0]));

    // Rows of the "Buttons" tab: what each action does in PrehistoricLax, checked against the game code (PrehistoricLax.lua, PlayerCarry.lua, Map state).
    // kind:
    //  HELP_SINGLE:   the binding of first.
    //  HELP_PAIR:     first and second together, e.g. left / right = walk ("Left stick" for two directions of the same stick).
    //  HELP_FALLBACK: first, or second if first has no binding. Duck: the action DUCK has no gamepad button by default,
    //                 the player ducks with the stick down (WalkingStateJumpNRun), so the row showed "None" although ducking works.
    //  HELP_PLUS:     second while first is held, e.g. up + attack = throw high.
    // fixedKey / fixedButton: hard coded in the game and not part of the mapping (Escape opens the menu in GameState::keyPressed,
    // the map reads the D-pad, Y, LT and RT buttons directly in isMapKeyDown). extraButton is appended to the mapped button.
    enum HelpKind
    {
        HELP_SINGLE,
        HELP_PAIR,
        HELP_FALLBACK,
        HELP_PLUS
    };

    struct HelpRow
    {
        const char* label;
        InputDeviceModule::Action first;
        InputDeviceModule::Action second;
        HelpKind kind;
        const char* fixedKey;
        const char* fixedButton;
        const char* extraButton;
    };

    const HelpRow helpRows[] = {
        { "Walk:", InputDeviceModule::LEFT, InputDeviceModule::RIGHT, HELP_PAIR, nullptr, nullptr, nullptr },
        { "Run (hold):", InputDeviceModule::RUN, InputDeviceModule::RUN, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Jump:", InputDeviceModule::JUMP, InputDeviceModule::JUMP, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Duck:", InputDeviceModule::DUCK, InputDeviceModule::DOWN, HELP_FALLBACK, nullptr, nullptr, nullptr },
        { "Attack / use:", InputDeviceModule::ATTACK_1, InputDeviceModule::ATTACK_1, HELP_SINGLE, nullptr, nullptr, nullptr },
        // PrehistoricLax.lua getSwingDirectionFromInput: up / down held at the moment of the attack key (DIRECTIONAL_SWING)
        { "Swing up:", InputDeviceModule::UP, InputDeviceModule::ATTACK_1, HELP_PLUS, nullptr, nullptr, nullptr },
        { "Swing down (in the air):", InputDeviceModule::DOWN, InputDeviceModule::ATTACK_1, HELP_PLUS, nullptr, nullptr, nullptr },
        // PrehistoricLax.lua updateKarateKeys (KARATE): the action key tapped, the second attack key
        { "Heavy kick (black belt, tap):", InputDeviceModule::ACTION, InputDeviceModule::ACTION, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Light kick (black belt):", InputDeviceModule::ATTACK_2, InputDeviceModule::ATTACK_2, HELP_SINGLE, nullptr, nullptr, nullptr },
        // PlayerWeapons.lua: the action key held with the sword in the hand
        { "Sword: spin (hold):", InputDeviceModule::ACTION, InputDeviceModule::ACTION, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Use / lift / put down:", InputDeviceModule::USE, InputDeviceModule::USE, HELP_SINGLE, nullptr, nullptr, nullptr },
        // PrehistoricLax.lua updateCameraModeKey: tapped the detail camera (closer to Lax), held 3D (perspective) <-> 2D (orthographic)
        { "Camera closer (tap):", InputDeviceModule::CAMERA_MODE, InputDeviceModule::CAMERA_MODE, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Camera 3D / 2D (hold):", InputDeviceModule::CAMERA_MODE, InputDeviceModule::CAMERA_MODE, HELP_SINGLE, nullptr, nullptr, nullptr },
        // PlayerCarry.lua tryThrowCarriedObject: the punch key throws, held up throws high
        { "Throw high (while carrying):", InputDeviceModule::UP, InputDeviceModule::ATTACK_1, HELP_PLUS, nullptr, nullptr, nullptr },
        // B (ACTION) closes the map too
        { "Map open / close:", InputDeviceModule::MAP, InputDeviceModule::MAP, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Map: move cursor:", InputDeviceModule::LEFT, InputDeviceModule::RIGHT, HELP_SINGLE, "Arrow keys", "Left stick, D-pad: level", nullptr },
        // A is the JUMP action, Y is read directly
        { "Map: set / remove marker:", InputDeviceModule::JUMP, InputDeviceModule::JUMP, HELP_SINGLE, nullptr, nullptr, "Y" },
        { "Map: zoom:", InputDeviceModule::MAP, InputDeviceModule::MAP, HELP_SINGLE, "Mouse wheel", "L2 / R2", nullptr },
        { "Point & click mode on / off:", InputDeviceModule::INVENTORY, InputDeviceModule::INVENTORY, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Point & click: choose:", InputDeviceModule::LEFT, InputDeviceModule::RIGHT, HELP_PAIR, nullptr, "Left stick / D-pad", nullptr },
        // Must be the ConfirmAction of the MyGUIPadFocusComponent in global.scene (JUMP = A). It said ACTION (B), which does not click.
        { "Point & click: confirm:", InputDeviceModule::JUMP, InputDeviceModule::JUMP, HELP_SINGLE, nullptr, nullptr, nullptr },
        { "Menu / pause:", InputDeviceModule::START, InputDeviceModule::START, HELP_SINGLE, "Esc", nullptr, nullptr }
    };

    const unsigned short HELP_ROW_COUNT = static_cast<unsigned short>(sizeof(helpRows) / sizeof(helpRows[0]));

    // UP / DOWN / LEFT / RIGHT are hard wired to the left stick (and the D-pad) for every gamepad in InputDeviceModule::isActionDownOwnDevice,
    // whatever the mapping says. DUCK too: the player controller ducks with the stick down (WalkingStateJumpNRun, movingDown), the DUCK action had
    // no gamepad button and showed "None", which looked broken. So their gamepad boxes in the Controls tab are fixed: they cannot be armed, never lose their button to a
    // take over (that once made "Move up" / "Move down" show None) and Apply writes the stick direction back.
    // Returns BUTTON_NONE for every other action.
    InputDeviceModule::JoyStickButton getFixedPadButton(InputDeviceModule::Action action)
    {
        switch (action)
        {
        case InputDeviceModule::UP:
            return InputDeviceModule::BUTTON_LEFT_STICK_UP;
        case InputDeviceModule::DOWN:
            return InputDeviceModule::BUTTON_LEFT_STICK_DOWN;
        case InputDeviceModule::LEFT:
            return InputDeviceModule::BUTTON_LEFT_STICK_LEFT;
        case InputDeviceModule::RIGHT:
            return InputDeviceModule::BUTTON_LEFT_STICK_RIGHT;
        case InputDeviceModule::DUCK:
            return InputDeviceModule::BUTTON_LEFT_STICK_DOWN;
        default:
            return InputDeviceModule::BUTTON_NONE;
        }
    }

    bool isFixedPadRow(size_t rowIndex)
    {
        return rowIndex < ACTION_ROW_COUNT && InputDeviceModule::BUTTON_NONE != getFixedPadButton(actionRows[rowIndex].action);
    }

    // The English text in the language of the player (Translations/<Language>.txt in the project folder, see TranslationModule)
    Ogre::String translateText(const Ogre::String& text)
    {
        return TranslationModule::getInstance()->translate(text);
    }

    // Choices of the language combo box: the name, as the TranslationModule knows it, and how it is shown (always in its own language)
    struct LanguageChoice
    {
        const char* language;
        const char* caption;
    };

    const LanguageChoice languageChoices[] = {
        { "English", "English" },
        { "German", "Deutsch" }
    };

    const unsigned short LANGUAGE_CHOICE_COUNT = static_cast<unsigned short>(sizeof(languageChoices) / sizeof(languageChoices[0]));

    // The engine names the buttons like an Xbox pad. On the Steam Deck some of them are labelled differently,
    // e.g. Select is the small View button at the top left - hard to find, if the menu only says "Select".
    Ogre::String toDeckButtonName(const Ogre::String& buttonName)
    {
        if ("Select" == buttonName)
        {
            return translateText("View (top left)");
        }
        if ("Start" == buttonName)
        {
            return translateText("Menu (top right)");
        }
        if ("LB" == buttonName)
        {
            return "L1";
        }
        if ("RB" == buttonName)
        {
            return "R1";
        }
        if ("LT" == buttonName)
        {
            return "L2";
        }
        if ("RT" == buttonName)
        {
            return "R2";
        }
        if ("Left Stick" == buttonName)
        {
            return translateText("L3 (press left stick)");
        }
        if ("Right Stick" == buttonName)
        {
            return translateText("R3 (press right stick)");
        }
        // E.g. "Left Stick Down", "D-Pad Up", "None"
        return translateText(buttonName);
    }

    // Two directions of the same stick or d-pad are shown as one entry, e.g. "Left Stick Left" + "Left Stick Right" = "Left stick".
    Ogre::String combineButtonNames(const Ogre::String& first, const Ogre::String& second)
    {
        const char* prefixes[][2] = { { "Left Stick ", "Left stick" },{ "Right Stick ", "Right stick" },{ "D-Pad ", "D-pad" } };
        for (const auto& prefix : prefixes)
        {
            const Ogre::String start = prefix[0];
            if (0 == first.compare(0, start.size(), start) && 0 == second.compare(0, start.size(), start))
            {
                return translateText(prefix[1]);
            }
        }
        return first + " / " + second;
    }
}

namespace
{
    // Binds the given caption to the currently active (focused) textbox.
    // Used for gamepad buttons and triggers (keyboard keys are handled directly in keyPressed).
    // A gamepad has only a handful of physical buttons, so a button which is already used by another action is TAKEN OVER: that other action becomes "None".
    // Refusing it (as before) would make it impossible to ever move e.g. Select to another action, because no free button would be left to move the old action to.
    template <class TextboxVector, class ActiveVector>
    void bindCaptionToActiveTextbox(TextboxVector& textboxes, ActiveVector& textboxActive, const Ogre::String& caption)
    {
        for (size_t i = 0; i < textboxes.size(); i++)
        {
            if (true == textboxActive[i])
            {
                if (false == caption.empty())
                {
                    for (size_t j = 0; j < textboxes.size(); j++)
                    {
                        // A fixed direction row (left stick) is never taken over, see isFixedPadRow
                        if (j != i && false == isFixedPadRow(j) && textboxes[j]->getCaption() == caption)
                        {
                            textboxes[j]->setCaption("None");
                        }
                    }

                    textboxes[i]->setCaption(caption);
                }

                textboxActive[i] = false;
                textboxes[i]->setTextShadow(false);
                break;
            }
        }
    }
}

namespace
{
    // =============================================================================
    // Gamepad navigation
    //
    // Same idea as MyGUIPadFocusComponent, but for the widgets which are created directly in this state: the mouse pointer is snapped onto
    // the focused widget (MyGUI then draws its own hover state) and a confirm press becomes a real click there.
    // Three things differ from the component, because this screen is not only made of buttons:
    //  - combo boxes and sliders are changed with LEFT / RIGHT (a click in their middle would be useless),
    //  - the rows of the controls tab live in a scroll view, which is scrolled so that the focused row stays visible,
    //  - a rebinding text box is NOT armed by the hover (see notifyKeyEditFocus), the confirm button arms it explicitly.
    // Everything is file local on purpose: no member is added, so ConfigurationState.h does not have to change.
    // =============================================================================

    struct PadNavigation
    {
        // Logic thread only
        float navigationTimer;
        bool confirmWasDown;
        bool backWasDown;
        bool engaged;
        bool armedByPad;
        float armedTimer;
        bool soundSliderChanged;

        // Render thread only
        MyGUI::Widget* focused;

        // Written by the logic thread, read by the MyGUI hover events (render thread)
        std::atomic<long long> suppressHoverUntilMs;

        PadNavigation()
        {
            this->reset();
        }

        void reset(void)
        {
            this->navigationTimer = 0.0f;
            this->confirmWasDown = false;
            // Treated as held, so that a B which is still down while this screen opens does not leave it at once.
            this->backWasDown = true;
            this->engaged = false;
            this->armedByPad = false;
            this->armedTimer = 0.0f;
            this->soundSliderChanged = false;
            this->focused = nullptr;
            this->suppressHoverUntilMs.store(0);
        }
    };

    PadNavigation padNav;

    struct PadResult
    {
        bool snap = false;
        bool click = false;
        bool armed = false;
        bool soundSliderAdjusted = false;
        int x = 0;
        int y = 0;
        float repeatDelay = 0.25f;
    };

    const float PAD_SLIDER_DELAY = 0.08f;
    const float PAD_ARMED_TIMEOUT = 6.0f;
    const long long PAD_HOVER_SUPPRESS_MS = 1000;

    long long nowMilliseconds(void)
    {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    // True shortly after the gamepad moved the pointer: such a hover must not arm a rebinding box.
    bool isHoverArmingSuppressed(void)
    {
        return nowMilliseconds() < padNav.suppressHoverUntilMs.load();
    }

    // Only the gamepads, never the keyboard: the arrow keys would otherwise also be bound to an armed textbox.
    bool readPadDirection(int& directionX, int& directionY)
    {
        directionX = 0;
        directionY = 0;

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

        // A diagonal stick: up / down wins, so a slider is only changed by a clear left / right.
        if (0 != directionY)
        {
            directionX = 0;
        }

        return (0 != directionX || 0 != directionY);
    }

    // JUMP, the same button the virtual keyboard uses to press a key.
    bool readPadConfirm(void)
    {
        std::vector<InputDeviceModule*> joystickModules = InputDeviceCore::getSingletonPtr()->getJoystickInputDeviceModules();

        for (size_t i = 0; i < joystickModules.size(); i++)
        {
            if (nullptr != joystickModules[i] && true == joystickModules[i]->isActionDown(InputDeviceModule::JUMP))
            {
                return true;
            }
        }

        return false;
    }

    // ACTION, gamepad B: goes back, the same as the Cancel button. The same button as 'Back Action' of the MyGUIPadFocusComponent.
    bool readPadBack(void)
    {
        std::vector<InputDeviceModule*> joystickModules = InputDeviceCore::getSingletonPtr()->getJoystickInputDeviceModules();

        for (size_t i = 0; i < joystickModules.size(); i++)
        {
            if (nullptr != joystickModules[i] && true == joystickModules[i]->isActionDown(InputDeviceModule::ACTION))
            {
                return true;
            }
        }

        return false;
    }

    // Render thread. Live coordinates, because a scroll view moves its rows.
    MyGUI::IntPoint centerOf(MyGUI::Widget* widget)
    {
        const MyGUI::IntCoord coord = widget->getAbsoluteCoord();
        return MyGUI::IntPoint(coord.left + coord.width / 2, coord.top + coord.height / 2);
    }

    // Render thread. 45 degree cone like in the component. If nothing lies in the cone (e.g. from the last combo box down to the
    // Apply button, which sits far to the left), the nearest widget in that direction is taken instead of getting stuck.
    MyGUI::Widget* findNeighbour(const std::vector<MyGUI::Widget*>& targets, MyGUI::Widget* current, int directionX, int directionY)
    {
        const MyGUI::IntPoint currentCenter = centerOf(current);

        MyGUI::Widget* bestInCone = nullptr;
        int bestInConeScore = 0;
        MyGUI::Widget* bestAny = nullptr;
        int bestAnyScore = 0;

        for (size_t i = 0; i < targets.size(); i++)
        {
            if (targets[i] == current)
            {
                continue;
            }

            const MyGUI::IntPoint center = centerOf(targets[i]);
            const int deltaX = center.left - currentCenter.left;
            const int deltaY = center.top - currentCenter.top;

            const int along = deltaX * directionX + deltaY * directionY;
            const int sideways = std::abs(deltaX * directionY - deltaY * directionX);

            if (0 >= along)
            {
                continue;
            }

            const int score = along + 2 * sideways;

            if (sideways <= along && (nullptr == bestInCone || score < bestInConeScore))
            {
                bestInCone = targets[i];
                bestInConeScore = score;
            }

            if (nullptr == bestAny || score < bestAnyScore)
            {
                bestAny = targets[i];
                bestAnyScore = score;
            }
        }

        return (nullptr != bestInCone) ? bestInCone : bestAny;
    }

    // Render thread. If the widget sits inside a scroll view (the rows of the controls tab), the view is scrolled until the widget is visible.
    void scrollIntoView(MyGUI::Widget* widget)
    {
        MyGUI::ScrollView* scrollView = nullptr;
        for (MyGUI::Widget* parent = widget->getParent(); nullptr != parent; parent = parent->getParent())
        {
            scrollView = parent->castType<MyGUI::ScrollView>(false);
            if (nullptr != scrollView)
            {
                break;
            }
        }

        if (nullptr == scrollView)
        {
            return;
        }

        // > 0: the widget is above the view and the content has to move down, < 0: below it and the content has to move up.
        auto missingShift = [scrollView, widget]() -> int
        {
            const MyGUI::IntCoord view = scrollView->getAbsoluteCoord();
            const int top = widget->getAbsoluteTop();
            const int bottom = top + widget->getHeight();

            if (top < view.top)
            {
                return view.top - top;
            }
            if (bottom > view.top + view.height)
            {
                return (view.top + view.height) - bottom;
            }
            return 0;
        };

        const int shift = missingShift();
        if (0 == shift)
        {
            return;
        }

        const MyGUI::IntPoint offset = scrollView->getViewOffset();

        // The sign convention of the view offset is not relied on: try one direction, and if the widget did not come closer, the other one.
        scrollView->setViewOffset(MyGUI::IntPoint(offset.left, offset.top + shift));
        if (std::abs(missingShift()) >= std::abs(shift))
        {
            scrollView->setViewOffset(MyGUI::IntPoint(offset.left, offset.top - shift));
            if (std::abs(missingShift()) >= std::abs(shift))
            {
                scrollView->setViewOffset(offset);
            }
        }
    }
}

ConfigurationState::ConfigurationState()
    : AppState()
{
    // Do not init anything here
}

void ConfigurationState::enter(void)
{
    this->rootWindow = nullptr;
    this->tabGraphicsButton = nullptr;
    this->tabSoundButton = nullptr;
    this->tabControlsButton = nullptr;
    this->tabHelpButton = nullptr;
    this->graphicsPanel = nullptr;
    this->soundPanel = nullptr;
    this->controlsPanel = nullptr;
    this->helpPanel = nullptr;
    this->helpKeyLabels.clear();
    this->helpButtonLabels.clear();
    this->restartRequiredLabel = nullptr;
    this->applyButton = nullptr;
    this->okButton = nullptr;
    this->cancelButton = nullptr;
    this->currentTabIndex = 0;

    this->resolutionCombo = nullptr;
    this->fullscreenCheck = nullptr;
    this->fsaaCombo = nullptr;
    this->shadowQualityCombo = nullptr;
    this->hdrCheck = nullptr;
    this->cameraModeCombo = nullptr;
    this->graphicsRestartRequired = false;
    this->initialHdr = true;
    this->initialDynamicCamera = true;

    this->soundSlider = nullptr;
    this->musicSlider = nullptr;
    this->soundLabel = nullptr;
    this->musicLabel = nullptr;
    this->languageCombo = nullptr;
    this->voiceCheck = nullptr;
    this->menuMusic = nullptr;
    this->soundMusic = nullptr;

    this->hasJoystick = false;
    padNav.reset();

    Ogre::LogManager::getSingletonPtr()->logMessage("Entering ConfigurationState...");

    // Attention: currentSceneName is intentionally left empty. AppState::enter() then takes
    // the scene-less branch: it calls this->initializeModules(true, true) directly from the
    // LOGIC thread (which internally issues its own enqueueAndWait calls for scene manager,
    // camera and workspace creation - that is safe, because it runs on the logic thread).
    // It then calls this->start(sceneParameter) synchronously, still on the logic thread.
    //
    // Previously this function created the scene manager/camera/workspace itself INSIDE a
    // RenderCommand that was already running on the render thread via enqueueAndWait, and
    // additionally called this->initializeModules(false, false) from within that same
    // render-thread lambda. initializeModules() issues its OWN enqueueAndWait calls
    // internally, so calling it from the render thread caused a nested enqueueAndWait onto
    // the same thread - the render thread ends up waiting on itself, which either hangs it
    // completely or silently drops the inner commands (workspace creation, render queue
    // setup, MyGUI scene manager assignment). That is why nothing was rendered at all.
    NOWA::AppState::enter();
}

void ConfigurationState::start(const NOWA::SceneParameter& sceneParameter)
{
    // sceneManager and camera were already created by AppState::initializeModules(true, true)
    // and are handed back here via sceneParameter - do not create them again.
    this->sceneManager = sceneParameter.sceneManager;
    this->camera = sceneParameter.mainCamera;

    ProcessManager::getInstance()->attachProcess(ProcessPtr(new FaderProcess(FaderProcess::FadeOperation::FADE_IN, 3.5f)));

    // This is the ONLY render-thread hop needed here, called directly from the logic thread
    // (start() itself runs on the logic thread), so no nesting occurs.
    GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->setupWidgets();
        this->createScene();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ConfigurationState::start");

    this->createBackgroundMusic();
}

void ConfigurationState::exit(void)
{
    ProcessManager::getInstance()->attachProcess(ProcessPtr(new FaderProcess(FaderProcess::FadeOperation::FADE_OUT, 2.5f)));

    this->canUpdate = false;

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ConfigurationState] Leaving...");

    GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (nullptr != MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::ImageBox>("ConfigurationStateBackground"))
        {
            MyGUI::Gui::getInstancePtr()->destroyWidget(MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::ImageBox>("ConfigurationStateBackground"));
        }
        if (nullptr != this->rootWindow)
        {
            MyGUI::Gui::getInstancePtr()->destroyWidget(this->rootWindow);
            this->rootWindow = nullptr;
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ConfigurationState::exit");

    this->keyConfigTextboxes.clear();
    this->oldKeyValue.clear();
    this->keyTextboxActive.clear();
    this->buttonConfigTextboxes.clear();
    this->oldButtonValue.clear();
    this->buttonTextboxActive.clear();
    padNav.reset();

    OgreALModule::getInstance()->deleteSound(this->sceneManager, this->soundMusic);

    this->menuMusic = nullptr;
    this->soundMusic = nullptr;

    NOWA::AppState::exit();
}

void ConfigurationState::createBackgroundMusic(void)
{
    OgreALModule::getInstance()->init(this->sceneManager);
    // Use scenemanager from menu state in which the music has been created and setContinue(true) was set to play to manipulate that music with volume here
    AppState* menuState = AppStateManager::getSingletonPtr()->findByName("MenuState");
    Ogre::SceneManager* menuSceneManager = menuState->getSceneManager();
    // this->menuMusic = OgreALModule::getInstance()->getSound(menuSceneManager, "MainGameObject_Menu - Mossgate Sanctuary.ogg");
    this->menuMusic = OgreALModule::getInstance()->getSound(menuSceneManager, "MainGameObject_AJ_HotLoops_CartoonFunnyComedy.ogg");
    this->soundMusic = OgreALModule::getInstance()->createSound(this->sceneManager, "Click", "Click.wav");
}

void ConfigurationState::createScene(void)
{
}

// =============================================================================
// Widget setup
// =============================================================================

void ConfigurationState::setupWidgets(void)
{
    Core::getSingletonPtr()->setSceneManagerForMyGuiPlatform(this->sceneManager);

    MyGUI::Gui::getInstancePtr()
        ->createWidget<MyGUI::ImageBox>("RotatingSkin", MyGUI::IntCoord(0, 0, Core::getSingletonPtr()->getOgreRenderWindow()->getWidth(), Core::getSingletonPtr()->getOgreRenderWindow()->getHeight()), MyGUI::Align::Default, "Overlapped",
        "ConfigurationStateBackground")
        ->setImageTexture("BackgroundShadeBlue.png");

    // The layer MUST receive mouse picking (e.g. 'Overlapped'). Layers reserved for
    // passive overlays never route mouse focus to their widgets, so nothing would
    // respond — not even MyGUI's own native widget behaviour (dropdown, checkbox).
    this->rootWindow = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::Window>("WoodWindow", 0.15f, 0.10f, 0.70f, 0.80f, MyGUI::Align::Left | MyGUI::Align::Top, "Overlapped", "ConfigurationStateWindow");
    this->rootWindow->setCaption(translateText("Configuration"));
    this->rootWindow->setMovable(true);

    this->createTabButtons();
    this->createGraphicsTab();
    this->createSoundTab();
    this->createControlsTab();
    this->createHelpTab();

    // ── Restart hint + bottom buttons, shared by all tabs ──────────────────
    this->restartRequiredLabel = this->rootWindow->createWidgetReal<MyGUI::EditBox>("WoodEditBox", 0.04f, 0.83f, 0.90f, 0.05f, MyGUI::Align::Left | MyGUI::Align::Top);
    this->restartRequiredLabel->setCaption(translateText("Restart required for anti-aliasing"));
    this->restartRequiredLabel->setTextColour(MyGUI::Colour::Red);
    this->restartRequiredLabel->setEditReadOnly(true);
    this->restartRequiredLabel->setEditStatic(true);
    this->restartRequiredLabel->setVisible(false);

    this->applyButton = this->rootWindow->createWidgetReal<MyGUI::Button>("WoodButton", 0.04f, 0.90f, 0.26f, 0.07f, MyGUI::Align::Left | MyGUI::Align::Bottom, "configApplyButton");
    this->applyButton->setFontHeight(20);
    MyGUIUtilities::getInstance()->setFontSize(this->applyButton->castType<MyGUI::Button>(false), 20);
    this->applyButton->setCaption(translateText("Apply"));
    this->applyButton->setTextColour(MyGUI::Colour(0.85f, 0.85f, 0.85f, 1.0f));
    this->applyButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::buttonHit);

    this->okButton = this->rootWindow->createWidgetReal<MyGUI::Button>("WoodButton", 0.36f, 0.90f, 0.26f, 0.07f, MyGUI::Align::Left | MyGUI::Align::Bottom, "configOkButton");
    MyGUIUtilities::getInstance()->setFontSize(this->okButton->castType<MyGUI::Button>(false), 20);
    this->okButton->setCaptionWithReplacing(translateText("Ok"));
    this->okButton->setTextColour(MyGUI::Colour(0.85f, 0.85f, 0.85f, 1.0f));
    this->okButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::buttonHit);

    this->cancelButton = this->rootWindow->createWidgetReal<MyGUI::Button>("WoodButton", 0.68f, 0.90f, 0.26f, 0.07f, MyGUI::Align::Left | MyGUI::Align::Bottom, "configCancelButton");
    MyGUIUtilities::getInstance()->setFontSize(this->cancelButton->castType<MyGUI::Button>(false), 20);
    this->cancelButton->setCaption(translateText("Cancel"));
    this->cancelButton->setTextColour(MyGUI::Colour(0.85f, 0.85f, 0.85f, 1.0f));
    this->cancelButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::buttonHit);

    this->populateGraphicsOptions();
    this->populateSoundOptions();
    this->populateControlsOptions();

    this->showTab(0);
}

void ConfigurationState::createTabButtons(void)
{
    // Four tabs side by side: 4 * 0.225 + 3 gaps of 0.02 = 0.96, like the panels below
    const Ogre::Real tabWidth = 0.225f;
    const Ogre::Real tabHeight = 0.06f;

    this->tabGraphicsButton = this->rootWindow->createWidgetReal<MyGUI::Button>("WoodButton", 0.02f, 0.06f, tabWidth, tabHeight, MyGUI::Align::Left | MyGUI::Align::Top, "tabGraphicsButton");
    this->tabGraphicsButton->setCaption(translateText("Graphics"));
    this->tabGraphicsButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonClick);
    this->tabGraphicsButton->eventMouseButtonPressed += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonPressed);

    this->tabSoundButton = this->rootWindow->createWidgetReal<MyGUI::Button>("WoodButton", 0.265f, 0.06f, tabWidth, tabHeight, MyGUI::Align::Left | MyGUI::Align::Top, "tabSoundButton");
    // The language is chosen in this tab too
    this->tabSoundButton->setCaption(translateText("Sound & Language"));
    this->tabSoundButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonClick);
    this->tabSoundButton->eventMouseButtonPressed += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonPressed);

    this->tabControlsButton = this->rootWindow->createWidgetReal<MyGUI::Button>("WoodButton", 0.51f, 0.06f, tabWidth, tabHeight, MyGUI::Align::Left | MyGUI::Align::Top, "tabControlsButton");
    this->tabControlsButton->setCaption(translateText("Controls"));
    this->tabControlsButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonClick);
    this->tabControlsButton->eventMouseButtonPressed += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonPressed);

    this->tabHelpButton = this->rootWindow->createWidgetReal<MyGUI::Button>("WoodButton", 0.755f, 0.06f, tabWidth, tabHeight, MyGUI::Align::Left | MyGUI::Align::Top, "tabHelpButton");
    this->tabHelpButton->setCaption(translateText("Buttons"));
    this->tabHelpButton->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonClick);
    this->tabHelpButton->eventMouseButtonPressed += MyGUI::newDelegate(this, &ConfigurationState::notifyTabButtonPressed);
}

void ConfigurationState::notifyTabButtonClick(MyGUI::Widget* sender)
{
    if (sender == this->tabGraphicsButton)
    {
        this->showTab(0);
    }
    else if (sender == this->tabSoundButton)
    {
        this->showTab(1);
    }
    else if (sender == this->tabControlsButton)
    {
        this->showTab(2);
    }
    else if (sender == this->tabHelpButton)
    {
        this->showTab(3);
    }
}

void ConfigurationState::notifyTabButtonPressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
{
    // Steam Deck touch: the tab was drawn as pressed, but no click came, because MyGUI only clicks if the finger is released over the very
    // widget that had the mouse focus at the press (a slightly moving finger or a focus that was still on the old widget loses it).
    // So a tab switches already on the press. The click afterwards shows the same tab again, which changes nothing.
    if (MyGUI::MouseButton::Left == id)
    {
        this->notifyTabButtonClick(sender);
    }
}

void ConfigurationState::showTab(unsigned short tabIndex)
{
    this->currentTabIndex = tabIndex;

    this->graphicsPanel->setVisible(0 == tabIndex);
    this->soundPanel->setVisible(1 == tabIndex);
    this->controlsPanel->setVisible(2 == tabIndex);
    this->helpPanel->setVisible(3 == tabIndex);

    this->tabGraphicsButton->setStateSelected(0 == tabIndex);
    this->tabSoundButton->setStateSelected(1 == tabIndex);
    this->tabControlsButton->setStateSelected(2 == tabIndex);
    this->tabHelpButton->setStateSelected(3 == tabIndex);

    if (3 == tabIndex)
    {
        // Always the applied mapping, i.e. what the game really does (see getHelpCaption)
        this->populateHelpTab();
    }
}

MyGUI::EditBox* ConfigurationState::createLabel(MyGUI::Widget* parent, const Ogre::String& caption, Ogre::Real posY, Ogre::Real posX, Ogre::Real width)
{
    // Height matches the controls in the same row (0.07f), so that "Left VCenter" really
    // centers the text against its combo box / check box instead of sitting above it.
    MyGUI::EditBox* label = parent->createWidgetReal<MyGUI::EditBox>("WoodEditBox", posX, posY, width, 0.07f, MyGUI::Align::Left | MyGUI::Align::Top);
    label->setCaption(translateText(caption));
    label->setEditReadOnly(true);
    label->setEditStatic(true);
    label->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);

    // The default TextBox skin draws almost black text, which is unreadable on the dark
    // wood panel. Force a light parchment tone plus a dark shadow for contrast.
    label->setTextColour(MyGUI::Colour(0.93f, 0.88f, 0.76f));
    label->setTextShadow(true);
    label->setTextShadowColour(MyGUI::Colour(0.05f, 0.03f, 0.01f));

    return label;
}

// =============================================================================
// Graphics tab
// =============================================================================

void ConfigurationState::createGraphicsTab(void)
{
    this->graphicsPanel = this->rootWindow->createWidgetReal<MyGUI::Widget>("WoodPanel", 0.02f, 0.14f, 0.96f, 0.66f, MyGUI::Align::Left | MyGUI::Align::Top);

    const Ogre::Real rowHeight = 0.10f;
    const Ogre::Real controlX = 0.50f;
    const Ogre::Real controlWidth = 0.46f;
    const Ogre::Real controlHeight = 0.07f;
    Ogre::Real posY = 0.09f;

    this->createLabel(this->graphicsPanel, "Resolution:", posY);
    this->resolutionCombo = this->graphicsPanel->createWidgetReal<MyGUI::ComboBox>("WoodComboBox", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->resolutionCombo->setComboModeDrop(true);
    this->resolutionCombo->setEditReadOnly(true);
    this->resolutionCombo->eventComboAccept += MyGUI::newDelegate(this, &ConfigurationState::notifyGraphicsComboAccept);
    posY += rowHeight;

    this->createLabel(this->graphicsPanel, "Fullscreen:", posY);
    this->fullscreenCheck = this->graphicsPanel->createWidgetReal<MyGUI::Button>("WoodCheckBox", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    // MyGUI::Button does not toggle setStateCheck on click by itself — must be done manually
    this->fullscreenCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyCheckBoxClick);
    posY += rowHeight;

    // Note: No VSync option anymore. VSync made camera rides judder, the GraphicsModule paces the frames itself (monitor refresh rate).
    // It can only be switched on by hand in the graphics cfg ("VSync" = "Yes").

    this->createLabel(this->graphicsPanel, "Anti-aliasing:", posY);
    this->fsaaCombo = this->graphicsPanel->createWidgetReal<MyGUI::ComboBox>("WoodComboBox", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->fsaaCombo->setComboModeDrop(true);
    this->fsaaCombo->setEditReadOnly(true);
    this->fsaaCombo->eventComboAccept += MyGUI::newDelegate(this, &ConfigurationState::notifyGraphicsComboAccept);
    posY += rowHeight;

    this->createLabel(this->graphicsPanel, "Shadow quality:", posY);
    this->shadowQualityCombo = this->graphicsPanel->createWidgetReal<MyGUI::ComboBox>("WoodComboBox", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->shadowQualityCombo->setComboModeDrop(true);
    this->shadowQualityCombo->setEditReadOnly(true);
    // Index 0 maps to -1 (scene default), index 1..4 map to shadow filter 0..3.
    this->shadowQualityCombo->addItem(translateText("Scene default"));
    this->shadowQualityCombo->addItem(translateText("Low"));
    this->shadowQualityCombo->addItem(translateText("Medium"));
    this->shadowQualityCombo->addItem(translateText("High"));
    this->shadowQualityCombo->addItem(translateText("Ultra"));
    this->shadowQualityCombo->eventComboAccept += MyGUI::newDelegate(this, &ConfigurationState::notifyGraphicsComboAccept);
    posY += rowHeight;

    // HDR needs no restart: GameState switches the component of the "GameCamera" when the game goes on and in every level.
    this->createLabel(this->graphicsPanel, "HDR:", posY);
    this->hdrCheck = this->graphicsPanel->createWidgetReal<MyGUI::Button>("WoodCheckBox", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->hdrCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyCheckBoxClick);
    posY += rowHeight;

    // Camera mode, no restart either: GameState switches the edge morph of the follow camera like HDR. "Dynamic" = orthographic at the left / right
    // edge of a level, "2.5D" = always perspective. The player can switch to 2D at any time anyway (CAMERA_MODE key).
    this->createLabel(this->graphicsPanel, "Camera:", posY);
    this->cameraModeCombo = this->graphicsPanel->createWidgetReal<MyGUI::ComboBox>("WoodComboBox", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->cameraModeCombo->setComboModeDrop(true);
    this->cameraModeCombo->setEditReadOnly(true);
    this->cameraModeCombo->addItem(translateText("Dynamic"));
    this->cameraModeCombo->addItem(translateText("2.5D"));
    this->cameraModeCombo->eventComboAccept += MyGUI::newDelegate(this, &ConfigurationState::notifyGraphicsComboAccept);
    posY += rowHeight;
}

void ConfigurationState::populateGraphicsOptions(void)
{
    Core* core = Core::getSingletonPtr();

    std::pair<unsigned int, unsigned int> resolution = core->getCurrentVideoModeResolution();
    this->initialWidth = resolution.first;
    this->initialHeight = resolution.second;
    this->initialFullscreen = core->getIsFullscreen();
    this->initialFsaa = core->getCurrentFSAA();
    this->initialShadowQuality = core->getShadowQuality();
    this->graphicsRestartRequired = false;

    std::vector<Ogre::String> videoModes = core->getAvailableVideoModes();
    std::vector<Ogre::String> fsaaModes = core->getAvailableFSAAModes();
    Ogre::String currentVideoMode = core->getCurrentVideoMode();

    this->resolutionCombo->removeAllItems();
    size_t selectedResolutionIndex = 0;
    for (size_t i = 0; i < videoModes.size(); i++)
    {
        this->resolutionCombo->addItem(videoModes[i]);
        if (videoModes[i] == currentVideoMode)
        {
            selectedResolutionIndex = i;
        }
    }
    if (this->resolutionCombo->getItemCount() > 0)
    {
        this->resolutionCombo->setIndexSelected(selectedResolutionIndex);
    }

    this->fullscreenCheck->setStateCheck(this->initialFullscreen);

    this->fsaaCombo->removeAllItems();
    size_t selectedFsaaIndex = 0;
    for (size_t i = 0; i < fsaaModes.size(); i++)
    {
        this->fsaaCombo->addItem(fsaaModes[i]);
        if (fsaaModes[i] == this->initialFsaa)
        {
            selectedFsaaIndex = i;
        }
    }
    if (this->fsaaCombo->getItemCount() > 0)
    {
        this->fsaaCombo->setIndexSelected(selectedFsaaIndex);
    }

    // Index 0 is the scene default (-1), index 1..4 map to 0..3
    this->shadowQualityCombo->setIndexSelected(static_cast<size_t>(this->initialShadowQuality + 1));

    GameState::loadEffectSettings(this->initialHdr, this->initialDynamicCamera);
    this->hdrCheck->setStateCheck(this->initialHdr);
    this->cameraModeCombo->setIndexSelected(true == this->initialDynamicCamera ? 0 : 1);

    this->restartRequiredLabel->setVisible(false);
}

bool ConfigurationState::parseResolution(const Ogre::String& videoMode, unsigned int& outWidth, unsigned int& outHeight) const
{
    // Format is: "1920 x 1080 @ 32-bit colour"
    Ogre::String::size_type separatorPosition = videoMode.find('x');
    if (Ogre::String::npos == separatorPosition)
    {
        return false;
    }

    outWidth = static_cast<unsigned int>(Ogre::StringConverter::parseInt(videoMode.substr(0, separatorPosition)));
    outHeight = static_cast<unsigned int>(Ogre::StringConverter::parseInt(videoMode.substr(separatorPosition + 1)));

    if (0 == outWidth || 0 == outHeight)
    {
        return false;
    }

    return true;
}

void ConfigurationState::notifyGraphicsComboAccept(MyGUI::ComboBox* sender, size_t index)
{
    if (sender == this->fsaaCombo)
    {
        Ogre::String selectedFsaa = this->fsaaCombo->getItemNameAt(this->fsaaCombo->getIndexSelected());
        if (selectedFsaa != this->initialFsaa)
        {
            this->graphicsRestartRequired = true;
            this->restartRequiredLabel->setVisible(true);
        }
        else
        {
            this->graphicsRestartRequired = false;
            this->restartRequiredLabel->setVisible(false);
        }
    }
}

void ConfigurationState::notifyCheckBoxClick(MyGUI::Widget* sender)
{
    // MyGUI::Button (used as CheckBox skin) does not invert its own check state on click,
    // that must be done explicitly, same as in PropertiesPanelComponent::buttonHit.
    MyGUI::Button* button = sender->castType<MyGUI::Button>(false);
    if (nullptr != button)
    {
        button->setStateCheck(!button->getStateCheck());
    }
}

void ConfigurationState::readGraphicsSettingsFromWidgets(void)
{
    // Only reads into local state via applyGraphicsSettings — kept here for symmetry
    // with GraphicsConfigurationComponent's approach; values are read directly there.
}

void ConfigurationState::applyGraphicsSettings(void)
{
    Core* core = Core::getSingletonPtr();

    unsigned int width = this->initialWidth;
    unsigned int height = this->initialHeight;
    if (MyGUI::ITEM_NONE != this->resolutionCombo->getIndexSelected())
    {
        Ogre::String selectedVideoMode = this->resolutionCombo->getItemNameAt(this->resolutionCombo->getIndexSelected());
        this->parseResolution(selectedVideoMode, width, height);
    }

    bool fullscreen = this->fullscreenCheck->getStateCheck();
    Ogre::String fsaa = this->initialFsaa;
    if (MyGUI::ITEM_NONE != this->fsaaCombo->getIndexSelected())
    {
        fsaa = this->fsaaCombo->getItemNameAt(this->fsaaCombo->getIndexSelected());
    }
    short shadowQuality = this->initialShadowQuality;
    if (MyGUI::ITEM_NONE != this->shadowQualityCombo->getIndexSelected())
    {
        shadowQuality = static_cast<short>(this->shadowQualityCombo->getIndexSelected()) - 1;
    }

    std::pair<unsigned int, unsigned int> currentResolution = core->getCurrentVideoModeResolution();
    if (currentResolution.first != width || currentResolution.second != height)
    {
        core->setVideoMode(width, height);
    }

    if (core->getIsFullscreen() != fullscreen)
    {
        core->setFullscreen(fullscreen, 0);
    }

    if (core->getCurrentFSAA() != fsaa)
    {
        core->setFSAA(fsaa);
    }

    if (core->getShadowQuality() != shadowQuality)
    {
        core->setShadowQuality(shadowQuality);
    }

    core->saveGraphicsConfig();

    // Own file, GameState reads it when the game goes on and in every level
    bool dynamicCamera = this->initialDynamicCamera;
    if (MyGUI::ITEM_NONE != this->cameraModeCombo->getIndexSelected())
    {
        dynamicCamera = (0 == this->cameraModeCombo->getIndexSelected());
    }
    GameState::saveEffectSettings(this->hdrCheck->getStateCheck(), dynamicCamera);

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ConfigurationState] Applied graphics settings.");
}

// =============================================================================
// Sound tab
// =============================================================================

void ConfigurationState::createSoundTab(void)
{
    this->soundPanel = this->rootWindow->createWidgetReal<MyGUI::Widget>("WoodPanel", 0.02f, 0.14f, 0.96f, 0.66f, MyGUI::Align::Left | MyGUI::Align::Top);
    this->soundPanel->setVisible(false);

    const Ogre::Real controlX = 0.50f;
    const Ogre::Real controlWidth = 0.44f;
    const Ogre::Real controlHeight = 0.06f;
    Ogre::Real posY = 0.09f;

    this->musicLabel = this->createLabel(this->soundPanel, "Music volume:", posY);
    this->musicSlider = this->soundPanel->createWidgetReal<MyGUI::ScrollBar>("SliderHWood", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->musicSlider->setScrollRange(101);
    this->musicSlider->setScrollPage(5);
    this->musicSlider->eventScrollChangePosition += MyGUI::newDelegate(this, &ConfigurationState::notifySoundSliderChangePosition);
    posY += 0.10f;

    this->soundLabel = this->createLabel(this->soundPanel, "Sound volume:", posY);
    this->soundSlider = this->soundPanel->createWidgetReal<MyGUI::ScrollBar>("SliderHWood", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->soundSlider->setScrollRange(101);
    this->soundSlider->setScrollPage(5);
    this->soundSlider->eventScrollChangePosition += MyGUI::newDelegate(this, &ConfigurationState::notifySoundSliderChangePosition);
    this->soundSlider->eventMouseButtonReleased += MyGUI::newDelegate(this, &ConfigurationState::notifySliderMouseRelease);
    posY += 0.10f;

    // Default on the first start is the language of Windows, see TranslationModule
    this->createLabel(this->soundPanel, "Language:", posY);
    this->languageCombo = this->soundPanel->createWidgetReal<MyGUI::ComboBox>("WoodComboBox", controlX, posY, controlWidth, 0.07f, MyGUI::Align::Left | MyGUI::Align::Top);
    this->languageCombo->setComboModeDrop(true);
    this->languageCombo->setEditReadOnly(true);
    for (unsigned short i = 0; i < LANGUAGE_CHOICE_COUNT; i++)
    {
        this->languageCombo->addItem(languageChoices[i].caption);
    }
    posY += 0.10f;

    // Spoken lines of the speech bubbles in the chosen language. Off: the babble sound as before.
    this->createLabel(this->soundPanel, "Voice output:", posY);
    this->voiceCheck = this->soundPanel->createWidgetReal<MyGUI::Button>("WoodCheckBox", controlX, posY, controlWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
    this->voiceCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyCheckBoxClick);
}

void ConfigurationState::populateSoundOptions(void)
{
    this->musicSlider->setScrollPosition(static_cast<size_t>(Core::getSingletonPtr()->getOptionMusicVolume()));
    this->soundSlider->setScrollPosition(static_cast<size_t>(Core::getSingletonPtr()->getOptionSoundVolume()));

    OgreALModule::getInstance()->setupVolumes(static_cast<int>(this->soundSlider->getScrollPosition()), static_cast<int>(this->musicSlider->getScrollPosition()));

    this->musicLabel->setCaption(translateText("Music volume:") + " (" + Ogre::StringConverter::toString(this->musicSlider->getScrollPosition()) + " %)");
    this->soundLabel->setCaption(translateText("Sound volume:") + " (" + Ogre::StringConverter::toString(this->soundSlider->getScrollPosition()) + " %)");

    this->voiceCheck->setStateCheck(Core::getSingletonPtr()->getOptionVoiceEnabled());

    const Ogre::String currentLanguage = TranslationModule::getInstance()->getLanguage();
    this->languageCombo->setIndexSelected(0);
    for (unsigned short i = 0; i < LANGUAGE_CHOICE_COUNT; i++)
    {
        if (currentLanguage == languageChoices[i].language)
        {
            this->languageCombo->setIndexSelected(i);
            break;
        }
    }
}

void ConfigurationState::notifySoundSliderChangePosition(MyGUI::ScrollBar* sender, size_t position)
{
    if (sender == this->musicSlider)
    {
        if (nullptr != this->menuMusic)
        {
            this->menuMusic->setGain(this->musicSlider->getScrollPosition() / 100.0f);
            NOWA::OgreALModule::getInstance()->setMusicVolume(static_cast<int>(this->musicSlider->getScrollPosition()));
        }
        this->musicLabel->setCaption(translateText("Music volume:") + " (" + Ogre::StringConverter::toString(this->musicSlider->getScrollPosition()) + " %)");
    }
    else if (sender == this->soundSlider)
    {
        this->soundMusic->setGain(this->soundSlider->getScrollPosition() / 100.0f);
        this->soundLabel->setCaption(translateText("Sound volume:") + " (" + Ogre::StringConverter::toString(this->soundSlider->getScrollPosition()) + " %)");
        NOWA::OgreALModule::getInstance()->setSoundVolume(static_cast<int>(this->soundSlider->getScrollPosition()));
    }
}

void ConfigurationState::notifySliderMouseRelease(MyGUI::Widget* sender, int x, int y, MyGUI::MouseButton button)
{
    if (sender == this->soundSlider)
    {
        if (nullptr != this->soundMusic)
        {
            this->soundMusic->play();
        }
        this->soundLabel->setCaption(translateText("Sound volume:") + " (" + Ogre::StringConverter::toString(this->soundSlider->getScrollPosition()) + " %)");
        NOWA::OgreALModule::getInstance()->setSoundVolume(static_cast<int>(this->soundSlider->getScrollPosition()));
    }
}

void ConfigurationState::applySoundSettings(void)
{
    Core::getSingletonPtr()->setOptionMusicVolume(static_cast<int>(this->musicSlider->getScrollPosition()));
    Core::getSingletonPtr()->setOptionSoundVolume(static_cast<int>(this->soundSlider->getScrollPosition()));
    Core::getSingletonPtr()->setOptionVoiceEnabled(this->voiceCheck->getStateCheck());

    OgreALModule::getInstance()->setupVolumes(static_cast<int>(this->soundSlider->getScrollPosition()), static_cast<int>(this->musicSlider->getScrollPosition()));

    Core::getSingletonPtr()->saveCustomConfiguration();

    // A new language: Apply reloads this state (all texts new), Ok pops it and AppState::resume shows the menu texts in the new language
    const size_t languageIndex = this->languageCombo->getIndexSelected();
    if (languageIndex < LANGUAGE_CHOICE_COUNT&& TranslationModule::getInstance()->getLanguage() != languageChoices[languageIndex].language)
    {
        TranslationModule::getInstance()->setLanguage(languageChoices[languageIndex].language);
    }

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ConfigurationState] Applied sound settings.");
}

// =============================================================================
// Controls tab
// =============================================================================

void ConfigurationState::createControlsTab(void)
{
    this->controlsPanel = this->rootWindow->createWidgetReal<MyGUI::Widget>("WoodPanel", 0.02f, 0.14f, 0.96f, 0.66f, MyGUI::Align::Left | MyGUI::Align::Top);
    this->controlsPanel->setVisible(false);

    // Note: Previously the main keyboard module was asked, which is not a gamepad. Now: Is any gamepad connected?
    this->hasJoystick = InputDeviceCore::getSingletonPtr()->getJoyStickCount() > 0;

    // The scroll view stays inside the frame of the wood panel. Formerly it was placed at 0 / 1.0 and covered the frame, so it stuck out at the sides.
    const Ogre::Real scrollViewX = 0.03f;
    const Ogre::Real scrollViewY = 0.13f;
    const Ogre::Real scrollViewWidth = 0.94f;
    const Ogre::Real scrollViewHeight = 0.83f;

    // Columns, relative to the scroll view. The label ends before the key column, formerly it was 0.42 wide and ran into the key text box.
    const Ogre::Real labelX = 0.02f;
    const Ogre::Real labelWidth = 0.36f;
    const Ogre::Real keyEditX = 0.41f;
    const Ogre::Real keyEditWidth = 0.25f;
    const Ogre::Real buttonEditX = 0.69f;
    const Ogre::Real buttonEditWidth = 0.25f;

    // Row values are relative to the scroll view below, not to the panel
    const Ogre::Real firstRowY = 0.01f;
    const Ogre::Real rowHeight = 0.10f;
    // Same as the label height in createLabel (0.07f), so that label and textboxes line up
    const Ogre::Real controlHeight = 0.07f;

    this->keyConfigTextboxes.resize(ACTION_ROW_COUNT);
    this->oldKeyValue.resize(ACTION_ROW_COUNT);
    this->keyTextboxActive.resize(ACTION_ROW_COUNT, false);

    if (true == this->hasJoystick)
    {
        this->buttonConfigTextboxes.resize(ACTION_ROW_COUNT);
        this->oldButtonValue.resize(ACTION_ROW_COUNT);
        this->buttonTextboxActive.resize(ACTION_ROW_COUNT, false);

        // The headers are children of the panel, the columns are relative to the scroll view. So the header columns are converted, so that they are exactly above
        // their text boxes. They also start a bit below the top frame of the panel instead of lying on it.
        this->createLabel(this->controlsPanel, "Keyboard", 0.03f, scrollViewX + keyEditX * scrollViewWidth, keyEditWidth * scrollViewWidth);
        this->createLabel(this->controlsPanel, "Joystick", 0.03f, scrollViewX + buttonEditX * scrollViewWidth, buttonEditWidth * scrollViewWidth);
    }

    // All actions do not fit into the panel, so the rows live in a scroll view below the column headers.
    // Note: "WoodScrollView" is defined in WoodControlsSkin.xml (dark wood frame and wood scroll bar). Formerly the grey MyGUI core skin "ScrollView" was used.
    MyGUI::ScrollView* scrollView = this->controlsPanel->createWidgetReal<MyGUI::ScrollView>("WoodScrollView", scrollViewX, scrollViewY, scrollViewWidth, scrollViewHeight, MyGUI::Align::Stretch);
    scrollView->setVisibleHScroll(false);
    scrollView->setVisibleVScroll(true);

    // Rows are placed with real coordinates (relative to the scroll view), the canvas just has to be as high as the last row ends
    const int viewHeight = scrollView->getHeight();
    int canvasHeight = static_cast<int>((firstRowY + rowHeight * static_cast<Ogre::Real>(ACTION_ROW_COUNT)) * static_cast<Ogre::Real>(viewHeight));
    if (canvasHeight < viewHeight)
    {
        canvasHeight = viewHeight;
    }
    scrollView->setCanvasSize(scrollView->getWidth(), canvasHeight);

    Ogre::Real posY = firstRowY;
    for (unsigned short i = 0; i < ACTION_ROW_COUNT; i++)
    {
        this->createLabel(scrollView, actionRows[i].label, posY, labelX, labelWidth);

        this->keyConfigTextboxes[i] = scrollView->createWidgetReal<MyGUI::EditBox>("WoodEditBox", keyEditX, posY, keyEditWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
        this->keyConfigTextboxes[i]->setEditReadOnly(true);
        this->keyConfigTextboxes[i]->setNeedMouseFocus(true);
        this->keyConfigTextboxes[i]->eventMouseSetFocus += MyGUI::newDelegate(this, &ConfigurationState::notifyKeyEditFocus);
        // A tap / click arms the box too. The mouse focus of an EditBox lies on its client widget, so the click arrives there.
        // A touch drag that scrolls the list does not click (InputDeviceCore), so scrolling never arms a box.
        if (nullptr != this->keyConfigTextboxes[i]->getClientWidget())
        {
            this->keyConfigTextboxes[i]->getClientWidget()->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyRebindBoxClick);
        }

        if (true == this->hasJoystick)
        {
            this->buttonConfigTextboxes[i] = scrollView->createWidgetReal<MyGUI::EditBox>("WoodEditBox", buttonEditX, posY, buttonEditWidth, controlHeight, MyGUI::Align::Left | MyGUI::Align::Top);
            this->buttonConfigTextboxes[i]->setEditReadOnly(true);
            this->buttonConfigTextboxes[i]->setNeedMouseFocus(true);
            if (true == isFixedPadRow(i))
            {
                // The left stick, see isFixedPadRow: shown, but not rebindable
                this->buttonConfigTextboxes[i]->setEnabled(false);
            }
            else
            {
                this->buttonConfigTextboxes[i]->eventMouseSetFocus += MyGUI::newDelegate(this, &ConfigurationState::notifyButtonEditFocus);
                if (nullptr != this->buttonConfigTextboxes[i]->getClientWidget())
                {
                    this->buttonConfigTextboxes[i]->getClientWidget()->eventMouseButtonClick += MyGUI::newDelegate(this, &ConfigurationState::notifyRebindBoxClick);
                }
            }
        }

        posY += rowHeight;
    }
}

// =============================================================================
// Buttons tab: read only overview, which key / gamepad button does what in the game
// =============================================================================

void ConfigurationState::createHelpTab(void)
{
    this->helpPanel = this->rootWindow->createWidgetReal<MyGUI::Widget>("WoodPanel", 0.02f, 0.14f, 0.96f, 0.66f, MyGUI::Align::Left | MyGUI::Align::Top);
    this->helpPanel->setVisible(false);

    const Ogre::Real labelX = 0.03f;
    const Ogre::Real labelWidth = 0.40f;
    const Ogre::Real keyX = 0.44f;
    const Ogre::Real keyWidth = 0.20f;
    const Ogre::Real buttonX = 0.65f;
    const Ogre::Real buttonWidth = 0.33f;

    // All rows + header + hint fit into the panel without scrolling, so the labels are made lower than in createLabel (0.07f).
    // Attention: the WoodEditBox draws its text in a client area 10 pixels lower than the box. In such a low row the text was cut in half,
    // so fitHelpText gives the text the whole row and a font that fits its pixel height.
    // At most 0.050, lower for more rows: header, rows and hint share 90 % of the panel, so the hint at the bottom still ends inside it
    // (22 rows: 0.0375).
    const Ogre::Real rowHeight = std::min(0.050f, 0.90f / static_cast<Ogre::Real>(HELP_ROW_COUNT + 2));

    // fontFactor: font height relative to the box height. 0.62 leaves air above and below the letters, the long hint gets less.
    auto fitHelpText = [](MyGUI::EditBox* box, float fontFactor)
    {
        const int height = box->getHeight();
        MyGUI::Widget* client = box->getClientWidget();
        if (nullptr != client)
        {
            client->setCoord(4, 0, std::max(1, box->getWidth() - 8), height);
        }
        // Even sizes only (NOWA_10_Font .. NOWA_28_Font)
        int fontSize = static_cast<int>(static_cast<float>(height) * fontFactor);
        fontSize -= fontSize % 2;
        fontSize = std::max(10, std::min(28, fontSize));
        box->setFontName("NOWA_" + Ogre::StringConverter::toString(fontSize) + "_Font");
    };
    Ogre::Real posY = 0.02f;

    this->createLabel(this->helpPanel, "Keyboard", posY, keyX, keyWidth);
    this->createLabel(this->helpPanel, "Steam Deck / Gamepad", posY, buttonX, buttonWidth);
    posY += rowHeight + 0.01f;

    this->helpKeyLabels.resize(HELP_ROW_COUNT, nullptr);
    this->helpButtonLabels.resize(HELP_ROW_COUNT, nullptr);

    for (unsigned short i = 0; i < HELP_ROW_COUNT; i++)
    {
        MyGUI::EditBox* label = this->createLabel(this->helpPanel, helpRows[i].label, posY, labelX, labelWidth);
        this->helpKeyLabels[i] = this->createLabel(this->helpPanel, "", posY, keyX, keyWidth);
        this->helpButtonLabels[i] = this->createLabel(this->helpPanel, "", posY, buttonX, buttonWidth);

        // The boxes are a bit lower than the row, so a small gap separates them
        label->setRealSize(labelWidth, rowHeight * 0.88f);
        this->helpKeyLabels[i]->setRealSize(keyWidth, rowHeight * 0.88f);
        this->helpButtonLabels[i]->setRealSize(buttonWidth, rowHeight * 0.88f);
        fitHelpText(label, 0.62f);
        fitHelpText(this->helpKeyLabels[i], 0.62f);
        fitHelpText(this->helpButtonLabels[i], 0.62f);
        posY += rowHeight;
    }

    MyGUI::EditBox* hint = this->createLabel(this->helpPanel, "Steam Deck: View and Menu are the small buttons left and right above the sticks.", posY + 0.005f, labelX, 0.95f);
    hint->setRealSize(0.95f, rowHeight);
    fitHelpText(hint, 0.5f);
    hint->setTextColour(MyGUI::Colour(0.75f, 0.70f, 0.60f));
}

Ogre::String ConfigurationState::getHelpCaption(InputDeviceModule::Action action, bool keyboard) const
{
    // Always the APPLIED mapping. Formerly the text boxes of the Controls tab were read first: a box that was armed by a touch hover on the
    // Steam Deck took a button over (e.g. Map: R1 -> None) without anything being applied, and the overview then showed None, although R1
    // still opened the map. The gamepad profile lives in the main keyboard module, also if no gamepad is connected.
    auto keyboardModule = InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule();
    if (nullptr == keyboardModule)
    {
        return "";
    }
    if (true == keyboard)
    {
        return keyboardModule->getStringFromMappedKey(keyboardModule->getMappedKey(action));
    }

    // The directions are the left stick in any case, see getFixedPadButton
    InputDeviceModule::JoyStickButton button = getFixedPadButton(action);
    if (InputDeviceModule::BUTTON_NONE == button)
    {
        button = keyboardModule->getMappedButton(action);
    }
    return keyboardModule->getStringFromMappedButton(button);
}

void ConfigurationState::populateHelpTab(void)
{
    auto isUnbound = [](const Ogre::String& caption) -> bool
    {
        return true == caption.empty() || "None" == caption;
    };

    for (unsigned short i = 0; i < HELP_ROW_COUNT && i < this->helpKeyLabels.size(); i++)
    {
        const HelpRow& row = helpRows[i];

        Ogre::String keyCaption;
        Ogre::String buttonCaption;

        if (HELP_PAIR == row.kind)
        {
            keyCaption = this->getHelpCaption(row.first, true) + " / " + this->getHelpCaption(row.second, true);
            buttonCaption = combineButtonNames(this->getHelpCaption(row.first, false), this->getHelpCaption(row.second, false));
        }
        else if (HELP_FALLBACK == row.kind)
        {
            // Both, if the first one has an own binding: e.g. duck with C or with the stick down
            const Ogre::String firstKey = this->getHelpCaption(row.first, true);
            const Ogre::String secondKey = this->getHelpCaption(row.second, true);
            keyCaption = (true == isUnbound(firstKey)) ? secondKey : firstKey + " / " + secondKey;

            const Ogre::String firstButton = this->getHelpCaption(row.first, false);
            const Ogre::String secondButton = toDeckButtonName(this->getHelpCaption(row.second, false));
            // Duck: DUCK is the stick down itself now (fixed pad row), so it is shown only once
            buttonCaption = (true == isUnbound(firstButton) || toDeckButtonName(firstButton) == secondButton) ? secondButton : toDeckButtonName(firstButton) + " / " + secondButton;
        }
        else if (HELP_PLUS == row.kind)
        {
            keyCaption = this->getHelpCaption(row.first, true) + " + " + this->getHelpCaption(row.second, true);
            buttonCaption = toDeckButtonName(this->getHelpCaption(row.first, false)) + " + " + toDeckButtonName(this->getHelpCaption(row.second, false));
        }
        else
        {
            keyCaption = this->getHelpCaption(row.first, true);
            buttonCaption = toDeckButtonName(this->getHelpCaption(row.first, false));
        }

        if (nullptr != row.extraButton)
        {
            buttonCaption += " / " + Ogre::String(row.extraButton);
        }

        if (nullptr != row.fixedKey)
        {
            keyCaption = translateText(row.fixedKey);
        }
        if (nullptr != row.fixedButton)
        {
            buttonCaption = translateText(row.fixedButton);
        }

        this->helpKeyLabels[i]->setCaption(keyCaption);
        this->helpButtonLabels[i]->setCaption(buttonCaption);
    }
}

void ConfigurationState::populateControlsOptions(void)
{
    auto keyboardModule = InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule();

    for (unsigned short i = 0; i < ACTION_ROW_COUNT; i++)
    {
        auto keyCode = keyboardModule->getMappedKey(actionRows[i].action);
        Ogre::String strKeyCode = keyboardModule->getStringFromMappedKey(keyCode);
        this->oldKeyValue[i] = strKeyCode;
        this->keyConfigTextboxes[i]->setCaption(strKeyCode);
    }

    if (true == this->hasJoystick)
    {
        // The gamepad profile (shared by all gamepads) is stored in the main keyboard module, so it is also available and saved if no gamepad is connected.
        // Note: Previously getJoystickInputDeviceModule(0) was used, which searches for the module OCCUPIED by game object id 0 (not the first gamepad) and could deliver null.
        for (unsigned short i = 0; i < ACTION_ROW_COUNT; i++)
        {
            auto button = keyboardModule->getMappedButton(actionRows[i].action);
            if (true == isFixedPadRow(i))
            {
                // Also heals a profile in which an old take over set a direction to None
                button = getFixedPadButton(actionRows[i].action);
            }
            Ogre::String strButton = keyboardModule->getStringFromMappedButton(button);
            this->oldButtonValue[i] = strButton;
            this->buttonConfigTextboxes[i]->setCaption(strButton);
        }
    }
}

void ConfigurationState::notifyKeyEditFocus(MyGUI::Widget* sender, MyGUI::Widget* old)
{
    // The gamepad navigation snaps the pointer onto the boxes. That hover must not arm the rebinding, otherwise the confirm
    // button press itself would be bound at once. The gamepad arms a box explicitly (see update).
    // Steam Deck: never by hover. A touch leaves the pointer where the finger was, so the box under it stayed armed, and the next gamepad
    // button (e.g. B to leave, R1) was bound to it and taken away from its own action: Duck / Map showed None. There a tap arms (notifyRebindBoxClick).
    if (true == isHoverArmingSuppressed() || true == Core::getSingletonPtr()->isSteamDeck())
    {
        return;
    }

    for (unsigned short i = 0; i < this->keyConfigTextboxes.size(); i++)
    {
        this->keyConfigTextboxes[i]->setTextShadow(false);
        this->keyTextboxActive[i] = false;
        if (sender == this->keyConfigTextboxes[i])
        {
            this->keyTextboxActive[i] = true;
            this->keyConfigTextboxes[i]->setTextShadow(true);
        }
    }
}

void ConfigurationState::notifyButtonEditFocus(MyGUI::Widget* sender, MyGUI::Widget* old)
{
    // See notifyKeyEditFocus.
    if (true == isHoverArmingSuppressed() || true == Core::getSingletonPtr()->isSteamDeck())
    {
        return;
    }

    for (unsigned short i = 0; i < this->buttonConfigTextboxes.size(); i++)
    {
        this->buttonConfigTextboxes[i]->setTextShadow(false);
        this->buttonTextboxActive[i] = false;
        if (sender == this->buttonConfigTextboxes[i])
        {
            this->buttonTextboxActive[i] = true;
            this->buttonConfigTextboxes[i]->setTextShadow(true);
        }
    }
}

void ConfigurationState::notifyRebindBoxClick(MyGUI::Widget* sender)
{
    // sender is the client widget of the EditBox (it has the mouse focus). Exactly one box is armed afterwards, in both columns together,
    // so a key and a button box are never waiting at the same time.
    for (size_t i = 0; i < this->keyConfigTextboxes.size(); i++)
    {
        const bool isHit = (sender == this->keyConfigTextboxes[i] || sender == this->keyConfigTextboxes[i]->getClientWidget());
        this->keyTextboxActive[i] = isHit;
        this->keyConfigTextboxes[i]->setTextShadow(isHit);
    }
    for (size_t i = 0; i < this->buttonConfigTextboxes.size(); i++)
    {
        const bool isHit = (false == isFixedPadRow(i) && (sender == this->buttonConfigTextboxes[i] || sender == this->buttonConfigTextboxes[i]->getClientWidget()));
        this->buttonTextboxActive[i] = isHit;
        this->buttonConfigTextboxes[i]->setTextShadow(isHit);
    }
}

void ConfigurationState::applyControlsSettings(void)
{
    auto keyboardModule = InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule();

    for (unsigned short i = 0; i < ACTION_ROW_COUNT; i++)
    {
        OIS::KeyCode key = keyboardModule->getMappedKeyFromString(this->keyConfigTextboxes[i]->getCaption());
        // Never destroy a binding because a caption could not be parsed
        if (OIS::KC_UNASSIGNED != key)
        {
            keyboardModule->remapKey(actionRows[i].action, key);
        }
    }
    // The main keyboard module is the one the players use, other keyboards get the same mapping
    InputDeviceCore::getSingletonPtr()->applyKeyboardMappingToAllKeyboards();

    if (true == this->hasJoystick)
    {
        for (unsigned short i = 0; i < ACTION_ROW_COUNT; i++)
        {
            if (true == isFixedPadRow(i))
            {
                // Always the left stick, see isFixedPadRow
                InputDeviceCore::getSingletonPtr()->remapGamepadButton(static_cast<unsigned short>(actionRows[i].action), static_cast<unsigned short>(getFixedPadButton(actionRows[i].action)));
                continue;
            }

            const Ogre::String caption = this->buttonConfigTextboxes[i]->getCaption();
            auto button = keyboardModule->getMappedButtonFromString(caption);
            if (InputDeviceModule::BUTTON_NONE != button)
            {
                // Stores the button in the gamepad profile and applies it to all connected gamepads
                InputDeviceCore::getSingletonPtr()->remapGamepadButton(static_cast<unsigned short>(actionRows[i].action), static_cast<unsigned short>(button));
            }
            else if ("None" == caption && "None" != this->oldButtonValue[i])
            {
                // The user took this button over for another action, so this action really becomes unbound.
                // Only done for such an explicit change: a caption which merely could not be parsed must never destroy a binding.
                InputDeviceCore::getSingletonPtr()->remapGamepadButton(static_cast<unsigned short>(actionRows[i].action), static_cast<unsigned short>(InputDeviceModule::BUTTON_NONE));
            }
        }
    }

    Core::getSingletonPtr()->saveCustomConfiguration();

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ConfigurationState] Applied controls settings.");
}

// =============================================================================
// Bottom buttons
// =============================================================================

void ConfigurationState::buttonHit(MyGUI::Widget* sender)
{
    if ("configApplyButton" == sender->getName())
    {
        this->applyGraphicsSettings();
        this->applySoundSettings();
        this->applyControlsSettings();
        AppStateManager::getSingletonPtr()->reloadCurrentState();
    }
    if ("configOkButton" == sender->getName())
    {
        this->applyGraphicsSettings();
        this->applySoundSettings();
        this->applyControlsSettings();

        // The ConfigurationState is pushed by the menu (Menu_MainGameObject.lua), so it must be popped again. changeAppState(MenuState) would
        // put the MenuState a second time on the stack ([GameState, MenuState, MenuState]): Continue then pops the upper one, exits it and
        // resumes the very same, now exited object below with sceneManager == nullptr -> crash in OgreALModule::init.
        // Popping resumes the paused menu (and the GameState below it later calls applyEffectSettings in its resume, so HDR is applied there).
        this->popAppState();
    }
    else if ("configCancelButton" == sender->getName())
    {
        // Revert widgets to the values captured when the menu was opened
        this->populateGraphicsOptions();
        this->populateSoundOptions();
        this->populateControlsOptions();

        // Pushed by the menu, so popped again, see configOkButton
        this->popAppState();
    }
}

void ConfigurationState::notifyMessageBoxEnd(MyGUI::Message* sender, MyGUI::MessageBoxStyle result)
{
    if (result == MyGUI::MessageBoxStyle::Yes)
    {
        this->shutdown();
    }
}

// =============================================================================
// AppState overrides
// =============================================================================

void ConfigurationState::update(Ogre::Real dt)
{
    if (this->bQuit)
    {
        this->shutdown();
    }

    // ── Gamepad navigation ────────────────────────────────────────────────────
    // Asked live instead of this->hasJoystick, which is only set once when the controls tab is created. So a gamepad which is
    // plugged in while this screen is open works too.
    const bool joystickConnected = InputDeviceCore::getSingletonPtr()->getJoyStickCount() > 0;
    if (false == joystickConnected || nullptr == this->rootWindow)
    {
        return;
    }

    int directionX = 0;
    int directionY = 0;
    const bool directionHeld = readPadDirection(directionX, directionY);

    const bool confirmIsDown = readPadConfirm();
    // Only the flank counts, otherwise a held button would click every frame.
    const bool confirmPressed = (true == confirmIsDown && false == padNav.confirmWasDown);
    padNav.confirmWasDown = confirmIsDown;

    // Tracked before the armed check, so that B, when it is bound to an armed box, does not go back after the box is disarmed.
    const bool backIsDown = readPadBack();
    const bool backPressed = (true == backIsDown && false == padNav.backWasDown);
    padNav.backWasDown = backIsDown;

    // A rebinding box waits for the next button: every button belongs to the binding now, so nothing is navigated.
    bool anyArmed = false;
    for (size_t i = 0; i < this->keyTextboxActive.size() && false == anyArmed; i++)
    {
        anyArmed = this->keyTextboxActive[i];
    }
    for (size_t i = 0; i < this->buttonTextboxActive.size() && false == anyArmed; i++)
    {
        anyArmed = this->buttonTextboxActive[i];
    }

    if (true == anyArmed)
    {
        padNav.navigationTimer = 0.0f;

        // A gamepad has no Escape, so a box armed by the gamepad disarms itself after a while. One armed by the mouse hover stays as before.
        if (true == padNav.armedByPad)
        {
            padNav.armedTimer -= dt;
            if (padNav.armedTimer <= 0.0f)
            {
                padNav.armedByPad = false;

                GraphicsModule::RenderCommand renderCommand = [this]()
                {
                    for (size_t i = 0; i < this->keyConfigTextboxes.size(); i++)
                    {
                        this->keyTextboxActive[i] = false;
                        this->keyConfigTextboxes[i]->setTextShadow(false);
                    }
                    for (size_t i = 0; i < this->buttonConfigTextboxes.size(); i++)
                    {
                        this->buttonTextboxActive[i] = false;
                        this->buttonConfigTextboxes[i]->setTextShadow(false);
                    }
                };
                GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ConfigurationState::padDisarm");
            }
        }
        return;
    }
    padNav.armedByPad = false;

    // B goes back, exactly as a click on Cancel. buttonHit is a MyGUI callback, hence it is called on the render thread.
    if (true == backPressed)
    {
        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->cancelButton)
            {
                this->buttonHit(this->cancelButton);
            }
        };
        GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ConfigurationState::padBack");
        return;
    }

    // The sound slider plays its test sound when the mouse button is released. For the gamepad that is: the direction is released.
    if (false == directionHeld && true == padNav.soundSliderChanged)
    {
        padNav.soundSliderChanged = false;

        GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (nullptr != this->soundSlider)
            {
                this->notifySliderMouseRelease(this->soundSlider, 0, 0, MyGUI::MouseButton::Left);
            }
        };
        GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ConfigurationState::padSliderRelease");
    }

    bool doStep = false;
    if (true == directionHeld)
    {
        padNav.navigationTimer -= dt;
        if (padNav.navigationTimer <= 0.0f)
        {
            doStep = true;
        }
    }
    else
    {
        // Released: the next press steps immediately instead of waiting for the delay.
        padNav.navigationTimer = 0.0f;
    }

    if (false == doStep && false == confirmPressed)
    {
        return;
    }

    PadResult result;
    const bool engagedBefore = padNav.engaged;

    // Attention: the targets are collected anew for every step, on the render thread, so tab changes and scrolling need no refresh.
    GraphicsModule::RenderCommand renderCommand = [this, &result, directionX, directionY, doStep, confirmPressed, engagedBefore]()
    {
        std::vector<MyGUI::Widget*> targets;

        // A hidden widget (the panel of another tab) must not swallow the focus. getInheritedVisible also covers a hidden parent.
        auto addTarget = [&targets](MyGUI::Widget* widget)
        {
            if (nullptr != widget && true == widget->getInheritedVisible())
            {
                targets.push_back(widget);
            }
        };

        addTarget(this->tabGraphicsButton);
        addTarget(this->tabSoundButton);
        addTarget(this->tabControlsButton);
        addTarget(this->tabHelpButton);
        addTarget(this->applyButton);
        addTarget(this->okButton);
        addTarget(this->cancelButton);

        addTarget(this->resolutionCombo);
        addTarget(this->fullscreenCheck);
        addTarget(this->fsaaCombo);
        addTarget(this->shadowQualityCombo);
        addTarget(this->hdrCheck);
        addTarget(this->cameraModeCombo);

        addTarget(this->musicSlider);
        addTarget(this->soundSlider);
        // Was missing: the language combo box could not be reached with the gamepad. LEFT / RIGHT or confirm change it like the other combo boxes,
        // Apply / Ok take the language over (applySoundSettings).
        addTarget(this->languageCombo);
        addTarget(this->voiceCheck);

        for (size_t i = 0; i < this->keyConfigTextboxes.size(); i++)
        {
            addTarget(this->keyConfigTextboxes[i]);
        }
        for (size_t i = 0; i < this->buttonConfigTextboxes.size(); i++)
        {
            // The left stick rows are fixed (disabled), see isFixedPadRow
            if (false == isFixedPadRow(i))
            {
                addTarget(this->buttonConfigTextboxes[i]);
            }
        }

        if (true == targets.empty())
        {
            return;
        }

        // The first input only shows where the focus is: on the button of the current tab.
        const bool focusIsValid = (nullptr != padNav.focused && targets.end() != std::find(targets.begin(), targets.end(), padNav.focused));
        if (false == engagedBefore || false == focusIsValid)
        {
            MyGUI::Widget* tabButton = this->tabGraphicsButton;
            if (1 == this->currentTabIndex)
            {
                tabButton = this->tabSoundButton;
            }
            else if (2 == this->currentTabIndex)
            {
                tabButton = this->tabControlsButton;
            }
            else if (3 == this->currentTabIndex)
            {
                tabButton = this->tabHelpButton;
            }

            padNav.focused = tabButton;

            const MyGUI::IntPoint center = centerOf(padNav.focused);
            result.snap = true;
            result.x = center.left;
            result.y = center.top;
            return;
        }

        MyGUI::Widget* focused = padNav.focused;
        MyGUI::ComboBox* combo = focused->castType<MyGUI::ComboBox>(false);
        MyGUI::ScrollBar* slider = focused->castType<MyGUI::ScrollBar>(false);

        if (true == confirmPressed)
        {
            // A rebinding box: arm it, the next gamepad button (or keyboard key) is bound.
            bool isRebindingBox = false;
            for (size_t i = 0; i < this->keyConfigTextboxes.size(); i++)
            {
                if (focused == this->keyConfigTextboxes[i])
                {
                    isRebindingBox = true;
                }
            }
            for (size_t i = 0; i < this->buttonConfigTextboxes.size(); i++)
            {
                if (focused == this->buttonConfigTextboxes[i])
                {
                    isRebindingBox = true;
                }
            }

            if (true == isRebindingBox)
            {
                for (size_t i = 0; i < this->keyConfigTextboxes.size(); i++)
                {
                    const bool isFocused = (focused == this->keyConfigTextboxes[i]);
                    this->keyTextboxActive[i] = isFocused;
                    this->keyConfigTextboxes[i]->setTextShadow(isFocused);
                }
                for (size_t i = 0; i < this->buttonConfigTextboxes.size(); i++)
                {
                    const bool isFocused = (focused == this->buttonConfigTextboxes[i]);
                    this->buttonTextboxActive[i] = isFocused;
                    this->buttonConfigTextboxes[i]->setTextShadow(isFocused);
                }
                result.armed = true;
            }
            else if (nullptr != combo)
            {
                // Confirm steps to the next entry (wraps around), LEFT / RIGHT steps both ways.
                const size_t count = combo->getItemCount();
                if (count > 0)
                {
                    const size_t selected = combo->getIndexSelected();
                    const size_t next = (MyGUI::ITEM_NONE == selected || selected + 1 >= count) ? 0 : selected + 1;
                    combo->setIndexSelected(next);
                    this->notifyGraphicsComboAccept(combo, next);
                }
            }
            else if (nullptr == slider)
            {
                // A button or a check box: a real click, so the handlers and the pressed look behave exactly as with the mouse.
                const MyGUI::IntPoint center = centerOf(focused);
                result.click = true;
                result.x = center.left;
                result.y = center.top;
            }
        }
        else if (true == doStep)
        {
            if (0 != directionX && nullptr != combo)
            {
                const size_t count = combo->getItemCount();
                if (count > 0)
                {
                    const size_t selected = combo->getIndexSelected();
                    int index = (MyGUI::ITEM_NONE == selected) ? 0 : static_cast<int>(selected) + directionX;
                    index = std::max(0, std::min(index, static_cast<int>(count) - 1));

                    if (MyGUI::ITEM_NONE == selected || static_cast<size_t>(index) != selected)
                    {
                        combo->setIndexSelected(static_cast<size_t>(index));
                        this->notifyGraphicsComboAccept(combo, static_cast<size_t>(index));
                    }
                }
            }
            else if (0 != directionX && nullptr != slider)
            {
                const int maxPosition = static_cast<int>(slider->getScrollRange()) - 1;
                const int current = static_cast<int>(slider->getScrollPosition());
                const int position = std::max(0, std::min(current + directionX * 5, maxPosition));

                if (position != current)
                {
                    slider->setScrollPosition(static_cast<size_t>(position));
                    this->notifySoundSliderChangePosition(slider, static_cast<size_t>(position));

                    if (slider == this->soundSlider)
                    {
                        result.soundSliderAdjusted = true;
                    }
                }
                result.repeatDelay = PAD_SLIDER_DELAY;
            }
            else
            {
                // The screen has three zones: the tab buttons at the top, the controls of the active tab and Apply / Ok / Cancel at the bottom.
                // A free search over everything jumps e.g. from a tab straight down to Apply, because the controls sit in the right half of the
                // window and the 45 degree cone only finds the button below. So the zones are walked explicitly:
                //  - LEFT / RIGHT stays inside the zone. On the tabs it also switches the tab, like a click
                //  - UP / DOWN moves inside the zone and only leaves it, if there is nothing more in that direction
                std::vector<MyGUI::Widget*> tabTargets;
                std::vector<MyGUI::Widget*> bottomTargets;
                std::vector<MyGUI::Widget*> contentTargets;

                for (size_t i = 0; i < targets.size(); i++)
                {
                    MyGUI::Widget* target = targets[i];
                    if (target == this->tabGraphicsButton || target == this->tabSoundButton || target == this->tabControlsButton || target == this->tabHelpButton)
                    {
                        tabTargets.push_back(target);
                    }
                    else if (target == this->applyButton || target == this->okButton || target == this->cancelButton)
                    {
                        bottomTargets.push_back(target);
                    }
                    else
                    {
                        contentTargets.push_back(target);
                    }
                }

                auto contains = [](const std::vector<MyGUI::Widget*>& widgets, MyGUI::Widget* widget) -> bool
                {
                    return widgets.end() != std::find(widgets.begin(), widgets.end(), widget);
                };

                // The first control is the top most one, left most on a tie. The last one the other way round.
                auto firstOrLast = [](const std::vector<MyGUI::Widget*>& widgets, bool first) -> MyGUI::Widget*
                {
                    MyGUI::Widget* best = nullptr;
                    MyGUI::IntPoint bestCenter;
                    for (size_t i = 0; i < widgets.size(); i++)
                    {
                        const MyGUI::IntPoint center = centerOf(widgets[i]);
                        const bool better = (nullptr == best) ||
                            (true == first ? (center.top < bestCenter.top || (center.top == bestCenter.top && center.left < bestCenter.left))
                            : (center.top > bestCenter.top || (center.top == bestCenter.top && center.left < bestCenter.left)));
                        if (true == better)
                        {
                            best = widgets[i];
                            bestCenter = center;
                        }
                    }
                    return best;
                };

                MyGUI::Widget* activeTab = this->tabGraphicsButton;
                if (1 == this->currentTabIndex)
                {
                    activeTab = this->tabSoundButton;
                }
                else if (2 == this->currentTabIndex)
                {
                    activeTab = this->tabControlsButton;
                }
                else if (3 == this->currentTabIndex)
                {
                    activeTab = this->tabHelpButton;
                }

                MyGUI::Widget* neighbour = nullptr;

                if (true == contains(tabTargets, focused))
                {
                    if (0 != directionX)
                    {
                        neighbour = findNeighbour(tabTargets, focused, directionX, 0);
                        if (nullptr != neighbour)
                        {
                            // Console style: the focused tab is the shown tab.
                            this->notifyTabButtonClick(neighbour);
                        }
                    }
                    else if (directionY > 0)
                    {
                        // Into the controls of the shown tab, at its first control. Without controls straight to the bottom buttons.
                        neighbour = firstOrLast(contentTargets, true);
                        if (nullptr == neighbour)
                        {
                            neighbour = findNeighbour(bottomTargets, focused, 0, 1);
                        }
                    }
                }
                else if (true == contains(bottomTargets, focused))
                {
                    if (0 != directionX)
                    {
                        neighbour = findNeighbour(bottomTargets, focused, directionX, 0);
                    }
                    else if (directionY < 0)
                    {
                        // Back into the controls at the last one, without controls up to the shown tab.
                        neighbour = firstOrLast(contentTargets, false);
                        if (nullptr == neighbour)
                        {
                            neighbour = activeTab;
                        }
                    }
                }
                else
                {
                    neighbour = findNeighbour(contentTargets, focused, directionX, directionY);

                    // Nothing more above / below inside the controls: the zone is left. LEFT / RIGHT never leaves it.
                    if (nullptr == neighbour && directionY < 0)
                    {
                        neighbour = activeTab;
                    }
                    else if (nullptr == neighbour && directionY > 0)
                    {
                        neighbour = findNeighbour(bottomTargets, focused, 0, 1);
                    }
                }

                if (nullptr != neighbour)
                {
                    padNav.focused = neighbour;
                    scrollIntoView(neighbour);

                    const MyGUI::IntPoint center = centerOf(neighbour);
                    result.snap = true;
                    result.x = center.left;
                    result.y = center.top;
                }
            }
        }
    };
    GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ConfigurationState::padNavigation");

    padNav.engaged = true;
    padNav.navigationTimer = result.repeatDelay;

    if (true == result.soundSliderAdjusted)
    {
        padNav.soundSliderChanged = true;
    }

    if (true == result.armed)
    {
        padNav.armedByPad = true;
        padNav.armedTimer = PAD_ARMED_TIMEOUT;
    }

    if (true == result.snap || true == result.click)
    {
        // Before the pointer is moved, because the hover event arrives right after.
        padNav.suppressHoverUntilMs.store(nowMilliseconds() + PAD_HOVER_SUPPRESS_MS);
    }

    if (true == result.snap)
    {
        InputDeviceCore::getSingletonPtr()->setMousePosition(result.x, result.y);
    }

    if (true == result.click)
    {
        const int positionX = result.x;
        const int positionY = result.y;

        // Fire and forget, only plain values are captured. The move is repeated, so MyGUI surely has its mouse focus on the widget.
        GraphicsModule::RenderCommand clickCommand = [positionX, positionY]()
        {
            if (nullptr == MyGUI::InputManager::getInstancePtr())
            {
                return;
            }

            MyGUI::InputManager::getInstancePtr()->injectMouseMove(positionX, positionY, 0);
            MyGUI::InputManager::getInstancePtr()->injectMousePress(positionX, positionY, MyGUI::MouseButton::Left);
            MyGUI::InputManager::getInstancePtr()->injectMouseRelease(positionX, positionY, MyGUI::MouseButton::Left);
        };
        GraphicsModule::getInstance()->enqueue(std::move(clickCommand), "ConfigurationState::padClick");
    }
}

bool ConfigurationState::keyPressed(const OIS::KeyEvent& keyEventRef)
{
    NOWA::Core::getSingletonPtr()->keyPressed(keyEventRef);

    if (OIS::KC_ESCAPE == keyEventRef.key)
    {
        // Escape while waiting for a key/button just cancels the rebinding, instead of quitting
        bool wasRebinding = false;
        for (unsigned short i = 0; i < this->keyConfigTextboxes.size(); i++)
        {
            if (true == this->keyTextboxActive[i])
            {
                this->keyTextboxActive[i] = false;
                this->keyConfigTextboxes[i]->setTextShadow(false);
                wasRebinding = true;
            }
        }
        for (unsigned short i = 0; i < this->buttonConfigTextboxes.size(); i++)
        {
            if (true == this->buttonTextboxActive[i])
            {
                this->buttonTextboxActive[i] = false;
                this->buttonConfigTextboxes[i]->setTextShadow(false);
                wasRebinding = true;
            }
        }

        if (false == wasRebinding)
        {
            this->bQuit = true;
        }
        return true;
    }

#if defined(_WIN32)
    if (keyEventRef.key == OIS::KC_TAB)
    {
        if (GetAsyncKeyState(KF_ALTDOWN))
        {
            NOWA::Core::getSingletonPtr()->moveWindowToTaskbar();
            return true;
        }
    }
#endif

    auto keyboardModule = InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule();

    for (unsigned short i = 0; i < this->keyConfigTextboxes.size(); i++)
    {
        if (true == this->keyTextboxActive[i])
        {
            Ogre::String strKeyCode = keyboardModule->getStringFromMappedKey(keyEventRef.key);

            // Refuse a key already used by another action
            bool alreadyExisting = false;
            for (unsigned short j = 0; j < this->keyConfigTextboxes.size(); j++)
            {
                if (j != i && this->keyConfigTextboxes[j]->getCaption() == strKeyCode)
                {
                    alreadyExisting = true;
                    break;
                }
            }

            if (false == alreadyExisting && false == strKeyCode.empty())
            {
                this->keyConfigTextboxes[i]->setCaption(strKeyCode);
            }

            this->keyTextboxActive[i] = false;
            this->keyConfigTextboxes[i]->setTextShadow(false);
            break;
        }
    }

    return true;
}

bool ConfigurationState::keyReleased(const OIS::KeyEvent& keyEventRef)
{
    NOWA::Core::getSingletonPtr()->keyReleased(keyEventRef);
    return true;
}

bool ConfigurationState::mouseMoved(const OIS::MouseEvent& evt)
{
    NOWA::Core::getSingletonPtr()->mouseMoved(evt);
    return true;
}

bool ConfigurationState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
    NOWA::Core::getSingletonPtr()->mousePressed(evt, id);
    return true;
}

bool ConfigurationState::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
    NOWA::Core::getSingletonPtr()->mouseReleased(evt, id);
    return true;
}

bool ConfigurationState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{
    if (false == this->hasJoystick || axis < 0 || axis >= static_cast<int>(evt.state.mAxes.size()))
    {
        return true;
    }

    // XInput / Linux deliver the triggers as axes, so LT/RT can only be bound here
    InputDeviceModule* joystickModule = InputDeviceCore::getSingletonPtr()->getInputDeviceModuleFromDeviceObject(evt.device);
    if (nullptr == joystickModule)
    {
        return true;
    }

    InputDeviceModule::JoyStickButton button = joystickModule->translateRawAxis(axis, evt.state.mAxes[axis].abs);
    if (InputDeviceModule::BUTTON_LT == button || InputDeviceModule::BUTTON_RT == button)
    {
        bindCaptionToActiveTextbox(this->buttonConfigTextboxes, this->buttonTextboxActive, joystickModule->getStringFromMappedButton(button));
    }
    return true;
}

bool ConfigurationState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
    if (false == this->hasJoystick)
    {
        return true;
    }

    // The event carries the device, so the raw button index can be translated with the layout of THAT gamepad
    // (previously the raw index was casted directly, which is wrong e.g. for Xbox pads / Steam Deck: raw 0 is Start there, not X).
    InputDeviceModule* joystickModule = InputDeviceCore::getSingletonPtr()->getInputDeviceModuleFromDeviceObject(evt.device);
    if (nullptr == joystickModule)
    {
        return true;
    }

    InputDeviceModule::JoyStickButton logicalButton = joystickModule->translateRawButton(button);
    if (InputDeviceModule::BUTTON_NONE == logicalButton)
    {
        return true;
    }

    bindCaptionToActiveTextbox(this->buttonConfigTextboxes, this->buttonTextboxActive, joystickModule->getStringFromMappedButton(logicalButton));

    return true;
}

bool ConfigurationState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
    return true;
}
