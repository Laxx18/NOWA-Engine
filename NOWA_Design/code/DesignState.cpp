#include "NOWAPrecompiled.h"
#include "DesignState.h"
#include "GuiEvents.h"
#include "MyGUIHelper.h"
#include "MyGUI_InputManager.h"
#include "OgreFrameStats.h"

#include <algorithm>
#include <chrono>

// Attention: TEMPORARY diagnostic for the slow selection in NOWA-Design. Comment out when done.
// Logs how long the parts of a left mouse press take (only when slower than 5 ms):
// [SELECT-TIMING] handleMousePress = raycast + selection + bounding box + gizmo, showProperties = rebuild of the properties panel.
// Note: The mouse callbacks run on the render thread (InputDeviceCore::capture), so every millisecond here is a frozen frame.
// #define NOWA_DESIGN_SELECT_TIMING

namespace
{
#ifdef NOWA_DESIGN_SELECT_TIMING
    class SelectTimingScope
    {
    public:
        explicit SelectTimingScope(const char* name) : name(name), start(std::chrono::steady_clock::now())
        {
        }

        ~SelectTimingScope()
        {
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - this->start).count();
            if (ms > 5.0)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SELECT-TIMING] " + Ogre::String(this->name) + ": " + Ogre::StringConverter::toString(static_cast<Ogre::Real>(ms)) + " ms");
            }
        }

    private:
        const char* name;
        std::chrono::steady_clock::time_point start;
    };
#define NOWA_SELECT_TIMING_SCOPE(name) SelectTimingScope selectTimingScope(name)
#else
#define NOWA_SELECT_TIMING_SCOPE(name)
#endif
}

// Compile directly into project
#include "HyperTextBox/HyperTextBox.cpp"
#include "HyperTextBox/Panel.cpp"
#include "HyperTextBox/ScrollViewPanel.cpp"
#include "HyperTextBox/StackPanel.cpp"
#include "HyperTextBox/WrapPanel.cpp"
#include "Slider/Slider.cpp"
#include "TreeControl/TreeControl.cpp"
#include "TreeControl/TreeControlItem.cpp"

class SelectionObserver : public NOWA::SelectionManager::ISelectionObserver
{
public:
    SelectionObserver(NOWA::EditorManager* editorManager) :
        selectionStrategy(new NOWA::DefaultOutLine()), // = new NOWA::RimEffectOutLine();
        editorManager(editorManager)
    {
    }

    virtual ~SelectionObserver()
    {
        if (this->selectionStrategy)
        {
            delete this->selectionStrategy;
            this->selectionStrategy = nullptr;
        }
    }

    virtual void onHandleSelection(NOWA::GameObject* gameObject, bool selected) override
    {
        if (true == selected && NOWA::EditorManager::EDITOR_PICKER_MODE != this->editorManager->getManipulationMode())
        {
            this->selectionStrategy->highlight(gameObject);
        }
        else
        {
            this->selectionStrategy->unHighlight(gameObject);
        }
    }

private:
    NOWA::DefaultOutLine* selectionStrategy;
    NOWA::EditorManager* editorManager;
};

//////////////////////////////////////////////////////////////////////

DesignState::DesignState() : NOWA::AppState()
{
}

void DesignState::enter(void)
{
    this->hasStarted = true;
    this->canUpdate = true;

    this->projectManager = nullptr;
    this->editorManager = nullptr;
    this->propertiesPanel = nullptr;
    this->componentsPanel = nullptr;
    this->resourcesPanel = nullptr;
    this->mainMenuBar = nullptr;
    this->nextInfoUpdate = 1.0f;
    this->validScene = false;
    this->hasSceneChanges = false;
    this->activeCategory = "All";
    this->cameraMoveSpeed = 10.0f;
    this->lastOrbitValue = Ogre::Vector2::ZERO;
    this->firstTimeValueSet = true;
    this->playerInControl = false;
    this->ogreNewt = nullptr;
    this->selectQuery = nullptr;
    this->undoPressed = false;
    this->editPopupMenu = nullptr;
    this->isMouseAtTop = false;
    this->guiVisible = true;
    this->statusBarVisible = true;
    this->mouseTopTimer = 0.0f;
    this->selectedGameObject = nullptr;
    this->selectedGameObjectId = 0;
    this->targetCoordinateSystemModeActive = false;
    this->planetLastUpValid = false;

    NOWA::GraphicsModule::RenderCommand renderCommand = []()
    {
        // Register the tree control
        MyGUI::FactoryManager& factory = MyGUI::FactoryManager::getInstance();
        std::string widgetCategory = MyGUI::WidgetManager::getInstance().getCategoryName();

        // MyGUI::ResourceManager::getInstance().load("FrameworkFonts.xml");
        // MyGUI::ResourceManager::getInstance().load("NOWA_Design_Font.xml"); // does crash
        MyGUI::ResourceManager::getInstance().load("TreeControlSkin.xml");
        MyGUI::ResourceManager::getInstance().load("TreeControlTemplate.xml");
        factory.registerFactory<MyGUI::TreeControl>(widgetCategory);
        factory.registerFactory<MyGUI::TreeControlItem>(widgetCategory);

        // MyGUI::ResourceManager::getInstance().load("HyperTextFonts.xml");
        MyGUI::ResourceManager::getInstance().load("HyperTextSkins.xml");
        factory.registerFactory<MyGUI::HyperTextBox>(widgetCategory);
        factory.registerFactory<MyGUI::WrapPanel>(widgetCategory);
        factory.registerFactory<MyGUI::StackPanel>(widgetCategory);
        factory.registerFactory<MyGUI::ScrollViewPanel>(widgetCategory);

        MyGUI::ResourceManager::getInstance().load("SliderTemplate.xml");
        factory.registerFactory<MyGUI::Slider>(widgetCategory);

        MyGUIHelper::getInstance()->initToolTipData();

        // TODO: Just for testing, deactivate again!
        // NOWA::GraphicsModule::getInstance()->enableDebugVisualization(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::enter");

    this->createScene();
}

void DesignState::exit(void)
{
    this->canUpdate = false;
    this->hasStarted = false;

    Ogre::String id = "DesignState::updateInfo";
    NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleGenerateCategoriesDelegate), NOWA::EventDataGenerateCategories::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleStopSimulation), NOWA::EventDataStopSimulation::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleExit), EventDataExit::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleProjectManipulation), EventDataProjectManipulation::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleEditorMode), NOWA::EventDataEditorMode::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleSceneValid), EventDataSceneValid::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleFeedback), NOWA::EventDataFeedback::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handlePlayerInControl), NOWA::EventDataActivatePlayerController::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleSceneLoaded), NOWA::EventDataSceneLoaded::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleTestSelectedGameObjects), EventDataTestSelectedGameObjects::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleMyGUIWidgetSelected), NOWA::EventDataMyGUIWidgetSelected::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleSceneModified), NOWA::EventDataSceneModified::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleGeometryChanged), NOWA::EventDataGeometryChanged::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleEventDataGameObjectMadeGlobal), NOWA::EventDataGameObjectMadeGlobal::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->removeListener(fastdelegate::MakeDelegate(this, &DesignState::handleGameObjectDeleted), NOWA::EventDataDeleteGameObject::getStaticEventType());

    NOWA::Core::getSingletonPtr()->switchFullscreen(false, 0, 0, 0);

    bool isSimulating = this->gameObjectController->getIsSimulating();
    if (nullptr != this->editorManager && true == isSimulating)
    {
        // Stop simulation, since there can be tag-point components involved which changed the scene node owner ship, so a crash may occur if a movable object is detached from its
        // origin node, but the object is attached to another one
        this->editorManager->stopSimulation();
    }

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->sceneManager->destroyQuery(this->selectQuery);
        this->selectQuery = nullptr;

        MyGUI::FactoryManager& factory = MyGUI::FactoryManager::getInstance();
        std::string widgetCategory = MyGUI::WidgetManager::getInstance().getCategoryName();
        factory.unregisterFactory<MyGUI::TreeControl>(widgetCategory);
        factory.unregisterFactory<MyGUI::TreeControlItem>(widgetCategory);
        factory.unregisterFactory<MyGUI::Slider>(widgetCategory);
        factory.unregisterFactory<MyGUI::HyperTextBox>(widgetCategory);
        factory.unregisterFactory<MyGUI::WrapPanel>(widgetCategory);
        factory.unregisterFactory<MyGUI::StackPanel>(widgetCategory);
        factory.unregisterFactory<MyGUI::ScrollViewPanel>(widgetCategory);

        // Panels first — each one's shutdown()/destroyContent() tears down its
        // OWN nested widgets (BaseLayout::shutdown() -> unloadLayout of that
        // panel's mListWindowRoot). This must happen BEFORE the two top-level
        // unloadLayout() calls below, which would otherwise destroy the same
        // nested widgets first and leave the panels' later shutdown() calls
        // double-destroying already-freed widgets (MyGUI::WidgetManager's
        // deferred-delete batch corrupts and crashes on this).
        ColourPanelManager::getInstance()->destroyContent();

        if (this->editorManager)
        {
            delete this->editorManager;
            this->editorManager = nullptr;
        }

        if (this->propertiesPanel)
        {
            this->propertiesPanel->destroyContent();
            delete this->propertiesPanel;
            this->propertiesPanel = nullptr;
        }

        if (this->resourcesPanel)
        {
            this->resourcesPanel->destroyContent();
            delete this->resourcesPanel;
            this->resourcesPanel = nullptr;
        }

        if (this->componentsPanel)
        {
            this->componentsPanel->destroyContent();
            delete this->componentsPanel;
            this->componentsPanel = nullptr;
        }

        if (this->mainMenuBar)
        {
            delete this->mainMenuBar;
            this->mainMenuBar = nullptr;
        }

        // Top-level unload LAST — only cleans up whatever the panels above
        // didn't already destroy individually (root containers etc.).
        MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->widgetsSimulation);
        MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->widgetsManipulation);

        if (this->projectManager)
        {
            delete this->projectManager;
            this->projectManager = nullptr;
        }

        AppState::destroyModules();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::exit");
}

void DesignState::createScene(void)
{
    size_t numThreads = 1;
#ifdef _DEBUG
    // Debugging multithreaded code is a PITA, disable it.
    numThreads = 1;
#else
    // getNumLogicalCores() may return 0 if couldn't detect
    numThreads = std::max<size_t>(1, Ogre::PlatformInformation::getNumLogicalCores());
#endif

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, numThreads]()
    {
        // Loads textures in background in multiple threads
        Ogre::TextureGpuManager* hlmsTextureManager = Ogre::Root::getSingletonPtr()->getRenderSystem()->getTextureGpuManager();
        hlmsTextureManager->setMultiLoadPool(numThreads);

        // Create the SceneManager, in this case a generic one
        this->sceneManager = NOWA::Core::getSingletonPtr()->getOgreRoot()->createSceneManager(Ogre::ST_GENERIC, numThreads, "NOWA_SceneManager");
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Using " + Ogre::StringConverter::toString(numThreads) + " threads.");
        this->camera = this->sceneManager->createCamera("GamePlayCamera");
        Ogre::Vector3 position = this->camera->getParentSceneNode()->convertLocalToWorldPositionUpdated(Ogre::Vector3(0.0f, 5.0f, -2.0f));
        this->camera->setPosition(position);

        this->camera->setNearClipDistance(0.1f);
        this->camera->setFarClipDistance(500.0f);
        this->camera->setQueryFlags(0 << 0);

        NOWA::FaderProcess::showBlackScreenImmediate();
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::createScene");

    this->initializeModules(false, false);

    // Enable metrics!
    Ogre::Root::getSingletonPtr()->getRenderSystem()->setMetricsRecordingEnabled(true);

    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleGenerateCategoriesDelegate), NOWA::EventDataGenerateCategories::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleStopSimulation), NOWA::EventDataStopSimulation::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleExit), EventDataExit::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleProjectManipulation), EventDataProjectManipulation::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleEditorMode), NOWA::EventDataEditorMode::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleSceneValid), EventDataSceneValid::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleFeedback), NOWA::EventDataFeedback::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handlePlayerInControl), NOWA::EventDataActivatePlayerController::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleSceneLoaded), NOWA::EventDataSceneLoaded::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleTestSelectedGameObjects), EventDataTestSelectedGameObjects::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleMyGUIWidgetSelected), NOWA::EventDataMyGUIWidgetSelected::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleSceneModified), NOWA::EventDataSceneModified::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleGeometryChanged), NOWA::EventDataGeometryChanged::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleEventDataGameObjectMadeGlobal), NOWA::EventDataGameObjectMadeGlobal::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager(this->appStateName)->addListener(fastdelegate::MakeDelegate(this, &DesignState::handleGameObjectDeleted), NOWA::EventDataDeleteGameObject::getStaticEventType());

    // this->sceneManager->setAmbientLight(Ogre::ColourValue(0.3f, 0.5f, 0.7f) * 0.1f * 0.75f, Ogre::ColourValue(0.6f, 0.45f, 0.3f) * 0.065f * 0.75f, Ogre::Vector3(-1, -1, -1).normalisedCopy());
    ////Set sane defaults for proper shadow mapping
    // this->sceneManager->setShadowDirectionalLightExtrusionDistance(500.0f);
    // this->sceneManager->setShadowFarDistance(500.0f);
    //  http://www.ogre3d.org/forums/viewtopic.php?f=25&t=83081#p518819
    //  http://www.ogre3d.org/forums/viewtopic.php?f=25&t=82878#p515450
    //  this->sceneManager->setFog(Ogre::FogMode::FOG_LINEAR);
    //  this->sceneManager->setFog(Ogre::FOG_EXP, Ogre::ColourValue::White, 0.1f);

    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->init("CameraManager1", this->camera);
    auto baseCamera = new NOWA::BaseCamera(NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getCameraBehaviorId());
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->addCamera(this->camera, baseCamera);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setActiveCameraBehavior(this->camera, baseCamera->getBehaviorType());

    this->projectManager = new ProjectManager(this->sceneManager);

    NOWA::GraphicsModule::RenderCommand renderCommand2 = [this]()
    {
        // Setup all MyGUI widgets
        this->setupMyGUIWidgets();
        this->selectQuery = this->sceneManager->createRayQuery(Ogre::Ray(), NOWA::GameObjectController::ALL_CATEGORIES_ID);
        this->selectQuery->setSortByDistance(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand2), "DesignState::setupMyGUI");
}

void DesignState::setupMyGUIWidgets(void)
{
    // Creates the manipulation window
    {
        this->widgetsManipulation = MyGUI::LayoutManager::getInstancePtr()->loadLayout("ManipulationWindow.layout");
        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.0f;
        windowPosition.top = 0.93f;

        this->manipulationWindow = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Window>("manipulationWindow");
        this->manipulationWindow->setRealCoord(MyGUI::FloatCoord(0.0f, 0.93f, 1.0f, 0.1f));
        this->manipulationWindow->setTextAlign(MyGUI::Align::Left);
        this->manipulationWindow->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

        this->gridButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("gridButton");
        this->gridButton->setNeedToolTip(true);
        this->gridButton->setUserString("tooltip", "Shows a grid");
        this->gridButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->gridValueComboBox = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::ComboBox>("gridValueComboBox");
        this->gridValueComboBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        this->gridValueComboBox->setNeedToolTip(true);
        this->gridValueComboBox->setUserString("tooltip", "Sets a grid value (meters) to move game objects in grid steps.");
        this->gridValueComboBox->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->categoriesComboBox = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::ComboBox>("categoriesComboBox");
        this->categoriesComboBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        this->categoriesComboBox->setNeedToolTip(true);
        this->categoriesComboBox->setUserString("tooltip", "Sets a category (or several combined) in the scene, so that only game objects, which do belong to those categories can be selected and manipulated.");
        this->categoriesComboBox->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->selectModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("selectModeCheck");
        this->selectModeCheck->setNeedToolTip(true);
        this->selectModeCheck->setUserString("tooltip", "Sets the game objects selection mode.");
        this->selectModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->placeModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("placeModeCheck");
        this->placeModeCheck->setNeedToolTip(true);
        this->placeModeCheck->setUserString("tooltip", "Sets a mode to place new game objects.");
        this->placeModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->translateModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("translateModeCheck");
        this->translateModeCheck->setNeedToolTip(true);
        this->translateModeCheck->setUserString("tooltip", "Sets the Gizmo to translation mode for game objects translation.");
        this->translateModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->pickModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("pickModeCheck");
        this->pickModeCheck->setNeedToolTip(true);
        this->pickModeCheck->setUserString("tooltip", "Starts the simulation with a physics picker mode, in which game objects with physics active components can be dragged by a spring picker.");
        this->pickModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->scaleModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("scaleModeCheck");
        this->scaleModeCheck->setNeedToolTip(true);
        this->scaleModeCheck->setUserString("tooltip", "Sets the Gizmo to scale mode for game objects scale.");
        this->scaleModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->rotate1ModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("rotate1ModeCheck");
        this->rotate1ModeCheck->setNeedToolTip(true);
        this->rotate1ModeCheck->setUserString("tooltip", "Sets the Gizmo to orientation mode 1 for game objects rotation. Mode 1 means, that each game object is rotated individually.");
        this->rotate1ModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->rotate2ModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("rotate2ModeCheck");
        this->rotate2ModeCheck->setNeedToolTip(true);
        this->rotate2ModeCheck->setUserString("tooltip", "Sets the Gizmo to orientation mode 2 for game objects rotation. Mode 2 means, that if several game objects are selected, they are rotated around the center of all game objects.");
        this->rotate2ModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->terrainModifyModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("terrainModifyModeCheck");
        this->terrainModifyModeCheck->setNeedToolTip(true);
        this->terrainModifyModeCheck->setUserString("tooltip", "If a terra component is involved, please specify a brush and then if this mode is activated, the user may modify the terrain height by mouse with the selected brush.");
        this->terrainModifyModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->terrainSmoothModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("terrainSmoothModeCheck");
        this->terrainSmoothModeCheck->setNeedToolTip(true);
        this->terrainSmoothModeCheck->setUserString("tooltip", "If a terra component is involved, please specify a brush and then if this mode is activated, the user may smooth a modified the terrain by mouse with the selected brush.");
        this->terrainSmoothModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->terrainPaintModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("terrainPaintModeCheck");
        this->terrainPaintModeCheck->setNeedToolTip(true);
        this->terrainPaintModeCheck->setUserString("tooltip",
            "If a terra component is involved, please specify a brush and layer id (layer image) and then if this mode is activated, the user may point on the terrain by mouse with the selected brush.");
        this->terrainPaintModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->meshModifyModeCheck = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("meshModifyModeCheck");
        this->meshModifyModeCheck->setNeedToolTip(true);
        this->meshModifyModeCheck->setUserString("tooltip", "If a mesh modify, wall, road etc. component is involved, then with this mode the corresponding selected GameObject with that component can be modified..");
        this->meshModifyModeCheck->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);

        this->removeButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("removeButton");
        this->removeButton->setNeedToolTip(true);
        this->removeButton->setUserString("tooltip", "Removes the selected game objects from the scene.");
        this->removeButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->copyButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("copyButton");
        this->copyButton->setNeedToolTip(true);
        this->copyButton->setUserString("tooltip", "Copies the selected game objects and afterwards switches to Gizmo translation mode, so that the copied game objects can be moved to another place.");
        this->copyButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->focusButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("focusButton");
        this->focusButton->setNeedToolTip(true);
        this->focusButton->setUserString("tooltip",
            "Teleports the camera to the given selected game object. This is useful: E.g. if a game object is not visible or the user cannot find it in the 3D scene, but has found it in the game objects menu.");
        this->focusButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);

        MyGUI::TextBox* findTextBox = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::TextBox>("findObjectTextBox");
        findTextBox->setNeedToolTip(true);
        findTextBox->setUserString("tooltip",
            "Teleports the camera to the given selected game object. This is useful: E.g. if a game object is not visible or the user cannot find it in the 3D scene, but the user has the game object id in clipboard.");
        findTextBox->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);

        this->findObjectEdit = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("findObjectEdit");
        this->findObjectEdit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        this->findObjectEdit->setNeedKeyFocus(true);
        this->findObjectEdit->setNeedMouseFocus(true);

        MyGUI::TextBox* constraintAxesTextBox = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::TextBox>("constraintAxesTextBox");
        constraintAxesTextBox->setNeedToolTip(true);
        constraintAxesTextBox->setUserString("tooltip", "This mode is useful if the user wants to create a 2.5 Jump'n'Run game, in order to e.g. constraint the z-axis a the set distance value (meters), "
                                                        "so that all game objects can only be placed at that z-distance, but freely on x- and y-axis.");
        constraintAxesTextBox->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);

        this->constraintAxisEdit = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("constraintAxisEdit");
        this->constraintAxisEdit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        this->constraintAxisEdit->setNeedKeyFocus(true);
        this->constraintAxisEdit->setNeedMouseFocus(true);

        this->cameraResetButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("cameraResetButton");
        this->cameraResetButton->setNeedToolTip(true);
        this->cameraResetButton->setUserString("tooltip", "Resets the camera translation and orientation to origin in the scene.");
        this->cameraResetButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);

        this->gridButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->gridButton->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->categoriesComboBox->eventComboChangePosition += MyGUI::newDelegate(this, &DesignState::itemSelected);
        this->categoriesComboBox->eventEditSelectAccept += MyGUI::newDelegate(this, &DesignState::notifyEditSelectAccept);
        this->categoriesComboBox->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->gridValueComboBox->eventComboChangePosition += MyGUI::newDelegate(this, &DesignState::itemSelected);
        this->gridValueComboBox->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->selectModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->selectModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->translateModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->translateModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->placeModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->placeModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->pickModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->pickModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->scaleModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->scaleModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->rotate1ModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->rotate1ModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->rotate2ModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->rotate2ModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->terrainModifyModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->terrainModifyModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->terrainSmoothModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->terrainSmoothModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->terrainPaintModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->terrainPaintModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->meshModifyModeCheck->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->meshModifyModeCheck->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->removeButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->removeButton->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->copyButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->copyButton->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->focusButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->focusButton->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->findObjectEdit->eventEditSelectAccept += MyGUI::newDelegate(this, &DesignState::notifyEditSelectAccept);
        this->findObjectEdit->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);
        this->constraintAxisEdit->eventEditSelectAccept += MyGUI::newDelegate(this, &DesignState::notifyEditSelectAccept);
        this->constraintAxisEdit->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);

        this->cameraResetButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->cameraResetButton->eventMouseSetFocus += MyGUI::newDelegate(this, &DesignState::setFocus);

        this->gridButton->setUserString("Description", "Show grid");
        this->gridValueComboBox->setUserString("Description", "Set grid value");
        this->categoriesComboBox->setUserString("Description", "Selectable category. Its possible to combine categories.");
        this->selectModeCheck->setUserString("Description", "Select objects");
        this->translateModeCheck->setUserString("Description", "Translate selectedobjects");
        this->placeModeCheck->setUserString("Description", "Place object");
        this->pickModeCheck->setUserString("Description", "Pick object physically (simulation will be activated)");
        this->scaleModeCheck->setUserString("Description", "Scale selectedobjects");
        this->rotate1ModeCheck->setUserString("Description", "Each object own rotation");
        this->rotate2ModeCheck->setUserString("Description", "All object rotation around center");
        this->terrainModifyModeCheck->setUserString("Description", "Modifies the terrain");
        this->terrainSmoothModeCheck->setUserString("Description", "Smooths the terrain");
        this->terrainPaintModeCheck->setUserString("Description", "Paints on the terrain");
        this->meshModifyModeCheck->setUserString("Description", "Modifies a mesh");
        this->removeButton->setUserString("Description", "Remove selectedobjects");
        this->copyButton->setUserString("Description", "Copy selected objects");
        this->focusButton->setUserString("Description", "Focus selectedobject");
        this->findObjectEdit->setUserString("Description", "Find object");
        this->constraintAxisEdit->setUserString("Description", "Constraint axes, any axe that is not 0, will be constraint to that value");
        this->cameraResetButton->setUserString("Description", "Reset camera pos and orient (holding shift will only reset orient");
    }

    // Creates the simulation window
    {
        MyGUI::IntPoint windowPosition;
        this->widgetsSimulation = MyGUI::LayoutManager::getInstancePtr()->loadLayout("SimulationWindow.layout");
        windowPosition.left = (NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->getWidth() * 0.5f) - 150;
        windowPosition.top = 0;
        this->simulationWindow = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Window>("simulationWindow");
        this->simulationWindow->setPosition(windowPosition);
        this->simulationWindow->getCaptionWidget()->setTextColour(MyGUIHelper::getInstance()->getImportantTextColour());
        this->simulationWindow->getCaptionWidget()->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::mouseClicked);

        this->playButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("playButton");
        this->playButton->setStateSelected(true);
        this->undoButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("undoButton");
        this->undoButton->setEnabled(false);
        this->redoButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("redoButton");
        this->redoButton->setEnabled(false);
        this->cameraUndoButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("cameraUndoButton");
        this->cameraUndoButton->setEnabled(false);
        this->cameraUndoButton->setNeedToolTip(true);
        this->cameraUndoButton->setUserString("tooltip", "Undo the camera transform");
        this->cameraUndoButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->cameraRedoButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("cameraRedoButton");
        this->cameraRedoButton->setEnabled(false);
        this->cameraRedoButton->setNeedToolTip(true);
        this->cameraRedoButton->setUserString("tooltip", "Redo the camera transform");
        this->cameraRedoButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->selectUndoButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("selectUndoButton");
        this->selectUndoButton->setEnabled(false);
        this->selectUndoButton->setNeedToolTip(true);
        this->selectUndoButton->setUserString("tooltip", "Undo the last selection");
        this->selectUndoButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->selectRedoButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("selectRedoButton");
        this->selectRedoButton->setEnabled(false);
        this->selectRedoButton->setNeedToolTip(true);
        this->selectRedoButton->setUserString("tooltip", "Redo the last selection");
        this->cameraSpeedUpButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("cameraSpeedUpButton");
        this->cameraSpeedUpButton->setEnabled(false);
        this->cameraSpeedUpButton->setNeedToolTip(true);
        this->cameraSpeedUpButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->cameraSpeedDownButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("cameraSpeedDownButton");
        this->cameraSpeedDownButton->setEnabled(false);
        this->cameraSpeedDownButton->setNeedToolTip(true);
        this->cameraSpeedDownButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
        this->cameraSpeedUpButton->setUserString("tooltip", "Camera faster (also Ctrl/Shift + mouse wheel, numpad +)");
        this->cameraSpeedDownButton->setUserString("tooltip", "Camera slower (also Ctrl/Shift + mouse wheel, numpad -)");

        this->cameraSpeedEdit = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("cameraSpeedEdit", false);
        if (nullptr != this->cameraSpeedEdit)
        {
            this->cameraSpeedEdit->setOnlyText("100 %");
            this->cameraSpeedEdit->setEnabled(false);
            this->cameraSpeedEdit->setNeedToolTip(true);
            this->cameraSpeedEdit->setUserString("tooltip", "Camera speed in percent, type a value and press Enter (100 % = 10 units per second, in a universe scene its suggested speed)");
            this->cameraSpeedEdit->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
            this->cameraSpeedEdit->eventEditSelectAccept += MyGUI::newDelegate(this, &DesignState::notifyEditSelectAccept);
        }

        this->planetCameraButton = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("planetCameraButton", false);
        if (nullptr != this->planetCameraButton)
        {
            this->planetCameraButton->setStateSelected(false);
            this->planetCameraButton->setNeedToolTip(true);
            this->planetCameraButton->setUserString("tooltip", "Planet camera (Ctrl + Shift + G): select the planet (or look at it) and switch on. Up is then always away from the planet center, "
                                                               "so the camera stays level on every side of the planet. Use place mode 'Stack orientated' to align objects to the surface.");
            this->planetCameraButton->eventToolTip += MyGUI::newDelegate(MyGUIHelper::getInstance(), &MyGUIHelper::notifyToolTip);
            this->planetCameraButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        }

        this->playButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->undoButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->redoButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->cameraUndoButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->cameraRedoButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->selectUndoButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->selectRedoButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->cameraSpeedUpButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        this->cameraSpeedDownButton->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
    }

    // MyGUI::EditPtr actionLabel = MyGUI::Gui::getInstancePtr()->createWidgetReal<MyGUI::EditBox>("EditBoxEmpty", 0.6f, 0.9f, 0.3f, 0.05f, MyGUI::Align::Default, "Main", "DebugLabel");

    // Creates the popup menu for place modes
    {
        this->placeModePopupMenu =
            MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::PopupMenu>(/*MyGUI::WidgetStyle::Popup, */ "PopupMenu", this->placeModeCheck->getAbsoluteCoord() + MyGUI::IntCoord(0, -100, 0, 0), MyGUI::Align::Default, "Popup", "placePopupMenu");
        MyGUI::MenuItem* placeItem1 = this->placeModePopupMenu->addItem("placeItem1" /*, MyGUI::MenuItemType::Popup*/);
        placeItem1->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        placeItem1->setCaption("Normal");
        placeItem1->setStateCheck(false);
        placeItem1->setStateSelected(false);
        placeItem1->hideItemChild();
        placeItem1->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        MyGUI::MenuItem* placeItem2 = this->placeModePopupMenu->addItem("placeItem2" /*, MyGUI::MenuItemType::Popup*/);
        placeItem2->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        placeItem2->setCaptionWithReplacing("#{Stack}");
        placeItem2->setStateCheck(false);
        placeItem2->setStateSelected(false);
        placeItem2->hideItemChild();
        placeItem2->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        MyGUI::MenuItem* placeItem3 = this->placeModePopupMenu->addItem("placeItem3" /*, MyGUI::MenuItemType::Popup*/);
        placeItem3->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        placeItem3->setCaptionWithReplacing("#{StackOrientated}");
        placeItem3->setStateCheck(true);
        placeItem3->setStateSelected(true);
        placeItem3->hideItemChild();
        placeItem3->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);

        // Set at button pos, but below the button
        this->placeModePopupMenu->hideMenu();
    }

    // Creates the popup menu for translate modes
    {
        this->translateModePopupMenu = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::PopupMenu>(/*MyGUI::WidgetStyle::Popup, */ "PopupMenu", this->translateModeCheck->getAbsoluteCoord() + MyGUI::IntCoord(0, -100, 0, 0), MyGUI::Align::Default,
            "Popup", "translatePopupMenu");
        MyGUI::MenuItem* translateItem1 = this->translateModePopupMenu->addItem("translateItem1" /*, MyGUI::MenuItemType::Popup*/);
        translateItem1->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        translateItem1->setCaption("Normal");
        translateItem1->hideItemChild();
        translateItem1->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        MyGUI::MenuItem* translateItem2 = this->translateModePopupMenu->addItem("translateItem2" /*, MyGUI::MenuItemType::Popup*/);
        translateItem2->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        translateItem2->setCaptionWithReplacing("#{Stack}");
        translateItem2->hideItemChild();
        translateItem2->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);
        MyGUI::MenuItem* translateItem3 = this->translateModePopupMenu->addItem("translateItem3" /*, MyGUI::MenuItemType::Popup*/);
        translateItem3->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        translateItem3->setCaptionWithReplacing("#{StackOrientated}");
        translateItem3->hideItemChild();
        translateItem3->eventMouseButtonClick += MyGUI::newDelegate(this, &DesignState::buttonHit);

        // Set at button pos, but below the button
        this->translateModePopupMenu->hideMenu();
    }

    ColourPanelManager::getInstance()->init();

    // Creates the main menu bar
    {
        this->mainMenuBar = new MainMenuBar(this->projectManager);
    }

    // Disable everything
    this->enableWidgets(false);
    this->simulationWindow->setVisible(false);
    this->manipulationWindow->setVisible(false);
}

void DesignState::enableWidgets(bool enable)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, enable]()
    {
        this->playButton->setStateSelected(enable);
        this->undoButton->setEnabled(enable);
        this->redoButton->setEnabled(enable);
        this->cameraUndoButton->setEnabled(enable);
        this->cameraRedoButton->setEnabled(enable);
        this->selectUndoButton->setEnabled(enable);
        this->selectRedoButton->setEnabled(enable);
        this->gridButton->setEnabled(enable);
        this->selectModeCheck->setEnabled(enable);
        this->placeModeCheck->setEnabled(enable);
        this->removeButton->setEnabled(enable);
        this->copyButton->setEnabled(enable);

        if (nullptr != this->propertiesPanel)
        {
            this->propertiesPanel->setVisible(enable);
        }
        if (nullptr != this->resourcesPanel)
        {
            this->resourcesPanel->setVisible(enable);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::enableWidgets");
}

void DesignState::toggleStatusBar(void)
{
    // Flip our own tracked state on the calling (logic) thread and capture the resulting target value by copy,
    // instead of reading manipulationWindow->getVisible() from inside the render-thread lambda. Reading the live
    // widget state there raced with other code that also sets its visibility (e.g. simulate()), and depending on
    // enqueue timing, one key press could see a still-stale value - hence needing to press twice to actually flip it.
    this->statusBarVisible = !this->statusBarVisible;
    bool targetVisible = this->statusBarVisible;

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, targetVisible]()
    {
        if (nullptr != this->manipulationWindow)
        {
            this->manipulationWindow->setVisible(targetVisible);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::toggleStatusBar");
}

void DesignState::simulate(bool pause, bool withUndo)
{
    // NOWA::Core::getSingletonPtr()->switchFullscreen(!pause, 0, 0, 0);

    if (false == pause)
    {
        if (false == NOWA::Core::getSingletonPtr()->getIsGame())
        {
            // withUndo false = scene change while simulating: the global game objects keep the values of the start, see snapshotGameObjects
            NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->snapshotGameObjects(withUndo);
        }

        // Attention: the global values live in the AppStateManager and survived stopping the simulation. Scripts push their state into them
        // in disconnect (e.g. the player attributes), so the next test run started with the values of the last one (43 energy, 17 coins...).
        // A simulation started by the user is a new run, like a new game in the real game. withUndo is false for a scene change while
        // simulating, there the values must survive.
        if (true == withUndo)
        {
            NOWA::AppStateManager::getSingletonPtr()->getGameProgressModule()->clearGlobalValues();
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, pause]()
        {
            this->mainMenuBar->enableFileMenu(pause);
            MyGUI::LayerManager::getInstance().detachFromLayer(this->manipulationWindow);
            MyGUI::LayerManager::getInstance().attachToLayerNode("Back", this->manipulationWindow);
            this->mainMenuBar->clearLuaErrors();
            // Internally a snapshot is made before anything is changed in simulation, to get the state back, when stopping the simulation
            // this->editorManager->stopSimulation(); Never do this!!!! Else because of internal undo, all set values are reset and fancy behavior will start!
            this->playButton->setImageResource("StopImage");
            this->enableWidgets(false);

            // The status bar (manipulationWindow's info caption) shall not be visible by default while simulating; can be toggled back on via ALT+O.
            this->statusBarVisible = false;
            this->manipulationWindow->setVisible(this->statusBarVisible);

            if (nullptr != this->editorManager)
            {
                this->editorManager->setViewportGridEnabled(false);
                this->editorManager->getGizmo()->setEnabled(false);
                this->editorManager->startSimulation();
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::simulate_1");
    }
    else
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, pause, withUndo]()
        {
            this->mainMenuBar->enableFileMenu(pause);
            MyGUI::LayerManager::getInstance().detachFromLayer(this->manipulationWindow);
            MyGUI::LayerManager::getInstance().attachToLayerNode("Popup", this->manipulationWindow);

            // Back to edit mode: the status bar is shown again by default (regardless of whether it was toggled off during simulation).
            this->statusBarVisible = true;
            this->manipulationWindow->setVisible(this->statusBarVisible);

            if (nullptr != editorManager)
            {
                // Show panels
                this->playButton->setImageResource("PlayImage");
                this->playButton->setStateSelected(true);
                // this->simulationButton->setCaptionWithReplacing(MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Pause}"));
                this->enableWidgets(true);

                this->mainMenuBar->activateTestSelectedGameObjects(false);
            }

            if (nullptr != editorManager)
            {
                // FIX: this was commented out, which left getManipulationMode() stuck on
                // whatever mode was active when the simulation stopped (e.g. EDITOR_PICKER_MODE).
                // The pickModeCheck click-handler guards against re-entering picker mode with
                // `if (EDITOR_PICKER_MODE != getManipulationMode())`, so once the mode never got
                // reset, that guard stayed permanently closed after the first stop - clicking
                // pickModeCheck again silently did nothing. Restoring EDITOR_SELECT_MODE here
                // also re-fires EventDataEditorMode, which handleEditorMode() already listens to
                // and uses to reset all the mode checkbox UI states (including pickModeCheck).
                this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_SELECT_MODE);
                // Set the state before the simulation began
                this->editorManager->stopSimulation(withUndo);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::simulate_2");

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);
    }
}

void DesignState::generateCategories(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->categoriesComboBox->deleteAllItems();
        std::vector<Ogre::String> allCategories = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getAllCategoriesSoFar();
        for (const auto& category : allCategories)
        {
            this->categoriesComboBox->addItem(category);
        }
        this->categoriesComboBox->addItem("All");
        Ogre::String selectedCategory = this->categoriesComboBox->getItemNameAt(this->categoriesComboBox->findItemIndexWith("All"));
        this->categoriesComboBox->setCaption(selectedCategory);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::generateCategories");
}

// Delegates handling

void DesignState::handleGenerateCategoriesDelegate(NOWA::EventDataPtr eventData)
{
    this->generateCategories();
}

void DesignState::handleExit(NOWA::EventDataPtr eventData)
{
    if (true == this->hasSceneChanges)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            MyGUI::Message* messageBox =
                MyGUI::Message::createMessageBox("Menue", MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{SceneModified}"), MyGUI::MessageBoxStyle::IconWarning | MyGUI::MessageBoxStyle::Yes | MyGUI::MessageBoxStyle::No, "Popup", true);

            // Register delegate to handle button clicks, and enqueue to render thread.

            messageBox->eventMessageBoxResult += MyGUI::newDelegate(this, &DesignState::notifyMessageBoxEnd);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleExit1");
    }
    else
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            MyGUI::Message* messageBox =
                MyGUI::Message::createMessageBox("Menue", MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Quit_Application}"), MyGUI::MessageBoxStyle::IconWarning | MyGUI::MessageBoxStyle::Yes | MyGUI::MessageBoxStyle::No, "Popup", true);

            messageBox->eventMessageBoxResult += MyGUI::newDelegate(this, &DesignState::notifyMessageBoxEndExit);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleExit2");
    }
}

void DesignState::handleStopSimulation(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataStopSimulation> castEventData = boost::static_pointer_cast<NOWA::EventDataStopSimulation>(eventData);

    if (NOWA::AppStateManager::getSingletonPtr()->getAppStatesCount() > 0)
    {
        this->simulate(true, true);
    }
}

void DesignState::handleProjectManipulation(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<EventDataProjectManipulation> castEventData = boost::static_pointer_cast<EventDataProjectManipulation>(eventData);

    ProjectManager::eProjectMode projectMode = static_cast<ProjectManager::eProjectMode>(castEventData->getMode());
    // When not save scene
    if (ProjectManager::eProjectMode::SAVE != projectMode)
    {
        this->camera = NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCamera();
        this->ogreNewt = NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        this->validScene = true;

        NOWA::ProcessManager::getInstance()->attachProcess(NOWA::ProcessPtr(new NOWA::FaderProcess(NOWA::FaderProcess::FadeOperation::FADE_IN, 5.0f, NOWA::Interpolator::Linear, 1.0f, 0.0f, 1.0f)));

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->mainMenuBar->enableMenuEntries(this->validScene);
            this->mainMenuBar->drawNavigationMap(false);
            NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->enableOgreNewtCollisionLines(this->sceneManager, false);

            if (nullptr != this->editorManager)
            {
                delete this->editorManager;
            }

            // Editor manager init
            this->editorManager = new NOWA::EditorManager();
            this->editorManager->init(this->sceneManager, this->camera, Ogre::String("All"), OIS::MB_Left, new SelectionObserver(this->editorManager));
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_SELECT_MODE);
            // Do not push commands for picker mode, since a simulation is active
            this->editorManager->setUseUndoRedoForPicker(false);
            this->generateCategories();

            this->projectManager->setEditorManager(this->editorManager);
            // When a new scene has been loaded e.g. via GameProgressModule, the project manager must get the new ogre newt and must not work with the old one!
            this->projectManager->setOgreNewt(this->ogreNewt);

            // Creates the properties panel
            {
                if (nullptr == this->propertiesPanel)
                {
                    this->propertiesPanel = new PropertiesPanel(MyGUI::FloatCoord(0.78f, 0.0f, 0.23f, 0.93f));
                }
                this->propertiesPanel->clearProperties();
                // Actualize the editor manager pointer, because e.g. when a new scene is created, the editor manager will be destroyed first, so the pointer is no more valid
                this->propertiesPanel->setEditorManager(this->editorManager);
            }

            // Creates the resources panel
            {
                if (nullptr == this->resourcesPanel)
                {
                    this->resourcesPanel = new ResourcesPanel(MyGUI::FloatCoord(0.0f, 0.03f, 0.18f, 0.90f));
                }
                this->resourcesPanel->clear();
                // Actualize the editor manager pointer, because e.g. when a new scene is created, the editor manager will be destroyed first, so the pointer is no more valid
                this->resourcesPanel->setEditorManager(this->editorManager);
                this->resourcesPanel->setProjectManager(this->projectManager);
            }

            // Creates the components panel
            {
                if (nullptr == this->componentsPanel)
                {
                    this->componentsPanel = new ComponentsPanel(MyGUI::FloatCoord(0.6f, 0.03f, 0.18f, 0.90f));
                }
                // Actualize the editor manager pointer, because e.g. when a new scene is created, the editor manager will be destroyed first, so the pointer is no more valid
                this->componentsPanel->setEditorManager(this->editorManager);
                this->componentsPanel->setVisible(false);
            }

            this->enableWidgets(true);
            this->simulationWindow->setVisible(true);
            this->manipulationWindow->setVisible(true);
            this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName());

            this->cameraSpeedUpButton->setEnabled(true);
            this->cameraSpeedDownButton->setEnabled(true);
            if (nullptr != this->cameraSpeedEdit)
            {
                this->cameraSpeedEdit->setEnabled(true);
            }

            auto sceneBoundsLeftNear = NOWA::Core::getSingletonPtr()->getCurrentSceneBoundLeftNear();
            auto sceneBoundsRightFar = NOWA::Core::getSingletonPtr()->getCurrentSceneBoundRightFar();
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[NOWADesign]: Scene bounds left near: " + Ogre::StringConverter::toString(sceneBoundsLeftNear) + " right far: " + Ogre::StringConverter::toString(sceneBoundsRightFar));
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::handleProjectManipulation");

        this->hasSceneChanges = false;

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, NOWA::Core::getSingletonPtr()->dumpGraphicsMemory());
    }
    else if (ProjectManager::eProjectMode::SAVE == projectMode)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName());
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::simulationWindow_setCaption");

        this->hasSceneChanges = false;
    }
}

void DesignState::handleEditorMode(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataEditorMode> castEventData = boost::static_pointer_cast<NOWA::EventDataEditorMode>(eventData);

    if (NOWA::EditorManager::EDITOR_SELECT_MODE == castEventData->getManipulationMode())
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->selectModeCheck->setStateSelected(true);
            this->placeModeCheck->setStateSelected(false);
            this->translateModeCheck->setStateSelected(false);
            this->pickModeCheck->setStateSelected(false);
            this->scaleModeCheck->setStateSelected(false);
            this->rotate1ModeCheck->setStateSelected(false);
            this->rotate2ModeCheck->setStateSelected(false);
            this->terrainSmoothModeCheck->setStateSelected(false);
            this->terrainModifyModeCheck->setStateSelected(false);
            this->terrainPaintModeCheck->setStateSelected(false);
            this->meshModifyModeCheck->setStateSelected(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleEditorMode_select");
    }
    else if (NOWA::EditorManager::EDITOR_PLACE_MODE == castEventData->getManipulationMode())
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->selectModeCheck->setStateSelected(false);
            this->placeModeCheck->setStateSelected(true);
            this->translateModeCheck->setStateSelected(false);
            this->pickModeCheck->setStateSelected(false);
            this->scaleModeCheck->setStateSelected(false);
            this->rotate1ModeCheck->setStateSelected(false);
            this->rotate2ModeCheck->setStateSelected(false);
            this->terrainSmoothModeCheck->setStateSelected(false);
            this->terrainModifyModeCheck->setStateSelected(false);
            this->terrainPaintModeCheck->setStateSelected(false);
            this->meshModifyModeCheck->setStateSelected(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleEditorMode_place");
    }
}

void DesignState::handleSceneValid(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<EventDataSceneValid> castEventData = boost::static_pointer_cast<EventDataSceneValid>(eventData);
    this->validScene = castEventData->getSceneValid();
}

void DesignState::handleFeedback(NOWA::EventDataPtr eventData)
{
    if (nullptr == this->editorManager)
    {
        return;
    }

    boost::shared_ptr<NOWA::EventDataFeedback> castEventData = boost::static_pointer_cast<NOWA::EventDataFeedback>(eventData);

    if (false == castEventData->isPositive())
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, castEventData]()
        {
            MyGUI::Message* messageBox =
                MyGUI::Message::createMessageBox("Feedback", MyGUI::LanguageManager::getInstancePtr()->replaceTags(castEventData->getFeedbackMessage()), MyGUI::MessageBoxStyle::IconWarning | MyGUI::MessageBoxStyle::Ok, "Popup", true);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleFeedback::createMessageBox");
    }

    Ogre::String feedbackMessage = castEventData->getFeedbackMessage();

    // In your feedback event handler in DesignState:
    if (Ogre::StringUtil::startsWith(feedbackMessage, "[UNIVERSUM_CAMSPEED:"))
    {
        // Extract the speed value between ':' and ']'
        size_t colonPos = feedbackMessage.find(':');
        size_t bracketPos = feedbackMessage.find(']');
        if (colonPos != Ogre::String::npos && bracketPos != Ogre::String::npos)
        {
            Ogre::String speedStr = feedbackMessage.substr(colonPos + 1, bracketPos - colonPos - 1);
            float suggestedSpeed = Ogre::StringConverter::parseReal(speedStr);

            // The suggested speed of the universe is the new 100 %, the percent buttons scale from there
            if (suggestedSpeed > 0.0f)
            {
                this->cameraBaseSpeed = suggestedSpeed;
                }
            this->setCameraSpeedPercent(100.0f);
        }
        return; // Don't display this in the status bar
    }
}

void DesignState::handlePlayerInControl(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataActivatePlayerController> castEventData = boost::static_pointer_cast<NOWA::EventDataActivatePlayerController>(eventData);

    this->playerInControl = castEventData->getIsActive();
}

// Only called from GameProgressModule
void DesignState::handleSceneLoaded(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataSceneLoaded> castEventData = boost::static_pointer_cast<NOWA::EventDataSceneLoaded>(eventData);

    this->selectedGameObject = nullptr;
    this->selectedGameObjectId = 0;

    // Event not for this state
    if (castEventData->getSceneParameter().appStateName != this->appStateName)
    {
        return;
    }

    // The planet center of the old scene means nothing in the new one
    this->targetCoordinateSystemModeActive = false;
    this->planetLastUpValid = false;
    if (nullptr != this->planetCameraButton)
    {
        MyGUI::Button* planetCameraButton = this->planetCameraButton;
        NOWA::GraphicsModule::RenderCommand renderCommand = [planetCameraButton]()
        {
            planetCameraButton->setStateSelected(false);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleSceneLoaded planet camera");
    }
    // A new scene creates a new camera behavior, which still has its default speed
    this->setCameraSpeedPercent(this->cameraSpeedPercent);

    boost::shared_ptr<EventDataProjectManipulation> eventDataProjectManipulation(new EventDataProjectManipulation(ProjectManager::eProjectMode::NEW));
    this->handleProjectManipulation(eventDataProjectManipulation);

    // Note: When scene has been changed, send that flag. E.g. in DesignState, if true, also call GameObjectController::start, so that when in simulation
    // and the scene has been changed, remain in simulation and maybe activate player controller, so that the player may continue his game play
    if (true == castEventData->getSceneChanged())
    {
        auto projectParameter = castEventData->getProjectParameter();

        // Attention: must NOT run inline here. This handler runs on the logic thread, and simulate() waits for render commands, which in turn
        // wait for the logic thread - a deadlock (the "Level2 is loaded, then everything hangs" bug). Non-blocking, so this handler returns at once.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, projectParameter]()
        {
            this->simulate(false, false); // With undo false, how to solve this: when stopping, that the old scene is loaded?

            // Set project parameter for project manager when a new scene has been loaded in running simulation
            if (nullptr != this->projectManager)
            {
                this->projectManager->setProjectParameter(projectParameter);
            }

            // Note: no GameProgressModule::determinePlayerStartLocation() anymore. The player has already been placed while the scene was parsed
            // (DotSceneImportModule::postInitData): by the exit ("door") whose name the previous scene's exit requested (ExitComponent::applyArrival),
            // or by the PlayerStartComponent otherwise. A second placement here caused a visible jump.

            NOWA::GameObjectPtr player = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromName(NOWA::AppStateManager::getSingletonPtr()->getGameProgressModule()->getPlayerName());
            if (nullptr != player)
            {
                NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->activatePlayerController(true, player->getId(), true);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleSceneLoaded simulate");
    }
}

void DesignState::handleTestSelectedGameObjects(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<EventDataTestSelectedGameObjects> castEventData = boost::static_pointer_cast<EventDataTestSelectedGameObjects>(eventData);
    this->simulate(!castEventData->isActive(), true);
}

void DesignState::handleMyGUIWidgetSelected(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataMyGUIWidgetSelected> castEventData = boost::static_pointer_cast<NOWA::EventDataMyGUIWidgetSelected>(eventData);

    // Event not for this state
    if (0 != castEventData->getGameObjectId())
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, castEventData]()
        {
            MyGUI::Widget* widget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();
            if (nullptr != widget && false == this->gameObjectController->getIsSimulating())
            {
                // Prevents reseleciton of the same game object
                const auto selectedGameObjects = this->editorManager->getSelectionManager()->getSelectedGameObjects();
                const auto found = selectedGameObjects.find(castEventData->getGameObjectId());
                // Prevents reseleciton of the same game object
                // Deactivated, because its not possible to select widgets within widgets, because they belong to the same game object
                // if (true == selectedGameObjects.empty() || found == selectedGameObjects.cend())
                {
                    this->editorManager->getSelectionManager()->clearSelection();
                    this->editorManager->getSelectionManager()->select(castEventData->getGameObjectId());

                    this->propertiesPanel->showProperties(castEventData->getGameObjectComponentIndex());

                    MyGUIHelper::getInstance()->setCanMousePress(false);
                }
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleMyGUIWidgetSelected");
    }
}

void DesignState::handleSceneModified(NOWA::EventDataPtr eventData)
{
    this->hasSceneChanges = true;

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName() + "*");
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleSceneModified");
}

void DesignState::handleGeometryChanged(NOWA::EventDataPtr eventData)
{
    // Do not set changes, if undo button has pressed, because things for terra have been made back, so not changes
    if (false == this->undoPressed)
    {
        this->hasSceneChanges = true;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName() + "*");
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleGeometryChanged");
    }
    else
    {
        this->undoPressed = false;
    }
}

void DesignState::handleEventDataGameObjectMadeGlobal(NOWA::EventDataPtr eventData)
{
    // Changed game object global state, scene must be stored!
    if (nullptr != this->projectManager)
    {
        this->projectManager->saveProject();
    }

    this->hasSceneChanges = false;

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName());
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::handleEventDataGameObjectMadeGlobal");
}

void DesignState::handleGameObjectDeleted(NOWA::EventDataPtr eventData)
{
    // Attention: the event is queued (e.g. GameObjectController::destroyContent at a level change) and arrives when the game object may already
    // be destroyed. selectedGameObject->getId() read freed memory then. Only the remembered id is compared, the pointer is never dereferenced here.
    // No early return for isSafeToDispatchEvents or the simulation either: the pointer must be dropped in any case, otherwise it dangles.
    if (nullptr == this->selectedGameObject)
    {
        return;
    }

    boost::shared_ptr<NOWA::EventDataDeleteGameObject> castEventData = boost::static_pointer_cast<NOWA::EventDataDeleteGameObject>(eventData);

    if (this->selectedGameObjectId == castEventData->getGameObjectId())
    {
        this->selectedGameObject = nullptr;
        this->selectedGameObjectId = 0;
    }
}

void DesignState::itemSelected(MyGUI::ComboBox* sender, size_t index)
{
    if (this->categoriesComboBox == sender)
    {
        if (index <= categoriesComboBox->getItemCount())
        {
            this->activeCategory = this->categoriesComboBox->getItemNameAt(index);

            // Enqueue the filtering logic to the render thread to interact with the editorManager
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->editorManager->getSelectionManager()->filterCategories(this->activeCategory);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::itemSelected1");
        }
    }
    else if (this->gridValueComboBox == sender)
    {
        if (index <= gridValueComboBox->getItemCount())
        {
            Ogre::String selectedGridValue = this->gridValueComboBox->getItemNameAt(index);

            // Enqueue the logic to update the grid step in the render thread
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, selectedGridValue]()
            {
                this->editorManager->setGridStep(Ogre::StringConverter::parseReal(selectedGridValue));
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::itemSelected2");
        }
    }
}
void DesignState::notifyEditSelectAccept(MyGUI::EditBox* sender)
{
    if (nullptr != this->cameraSpeedEdit && sender == this->cameraSpeedEdit)
    {
        // Accepts "250", "250 %" or "250%"
        Ogre::String text = sender->getOnlyText();
        Ogre::StringUtil::trim(text);
        const size_t percentPos = text.find('%');
        if (Ogre::String::npos != percentPos)
        {
            text = text.substr(0, percentPos);
            Ogre::StringUtil::trim(text);
        }
        const Ogre::Real percent = Ogre::StringConverter::parseReal(text, -1.0f);
        if (percent > 0.0f)
        {
            this->setCameraSpeedPercent(percent);
        }
        else
        {
            // Invalid input: show the current value again
            this->setCameraSpeedPercent(this->cameraSpeedPercent);
        }
        // Give the key focus back to the scene, else the camera does not move (moveCamera is blocked while a widget has the focus)
        MyGUI::InputManager::getInstancePtr()->resetKeyFocusWidget();
        return;
    }

    // Its possible to create a custom complex combination of categories, so set the text for selections
    if (sender == this->categoriesComboBox)
    {
        this->activeCategory = this->categoriesComboBox->getOnlyText();
        // Wrap editorManager access in render command for thread safety
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->editorManager->getSelectionManager()->filterCategories(this->activeCategory);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::notifyEditSelectAccept_categories");
    }
    else if (sender == this->findObjectEdit)
    {
        // Find game object for guid and focus it
        Ogre::String text = sender->getOnlyText();

        text.erase(std::remove(text.begin(), text.end(), '#'), text.end());
        NOWA::GameObjectPtr gameObjectPtr = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(Ogre::StringConverter::parseUnsignedLong(text));
        if (nullptr == gameObjectPtr)
        {
            NOWA::JointCompPtr jointCompPtr = NOWA::makeStrongPtr(NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getJointComponent(Ogre::StringConverter::parseUnsignedLong(text)));
            if (nullptr != jointCompPtr)
            {
                gameObjectPtr = jointCompPtr->getOwner();
            }
        }
        if (nullptr != gameObjectPtr)
        {
            /*
            * Benefits of Centralizing Logic in EditorManager:
                Encapsulation: By moving everything into EditorManager, you're centralizing the logic that interacts with the game objects, selections, and camera.
                This makes your code more modular and maintainable. You could create a function in EditorManager that handles all of these operations at once, reducing the need to enqueue multiple commands from the outside.

                Abstraction of Render Thread Interactions: EditorManager could abstract away the complexities of ensuring thread safety by having its own internal mechanisms for pushing commands to the render thread.
                This would make it easier to work with UI elements and other game objects without having to worry about threading issues in each individual part of your game.

                Consistency: If you centralize the logic in EditorManager, it can be easier to maintain consistency in how various components interact with the render thread.
                For example, you could ensure that every modification to the game state (like camera focus, selection changes, or other actions) follows a uniform pattern of handling operations safely on the correct thread.

                Drawbacks of Centralizing Everything in EditorManager:
                Monolithic EditorManager: The downside is that EditorManager could grow too large and become too complex if you add too many responsibilities to it.
                You want to avoid making it a "god class" that handles everything, as this could lead to difficulties in debugging and maintaining the system.
                It�s important to keep the responsibilities of EditorManager focused on editor-related operations and not everything in your game.

                Potential Lack of Flexibility: Moving everything into EditorManager could make the code harder to extend in the future. For instance,
                if you wanted to change how selection or camera focus works (e.g., for a new feature or modification), you might find yourself modifying a large
                complex EditorManager class instead of adjusting smaller, more focused pieces of code.

                Harder to Optimize: If the logic for interacting with the render thread is centralized in EditorManager,
                you might inadvertently introduce unnecessary complexity or inefficiency when trying to optimize the performance of specific parts of your game (e.g., if certain tasks don't need to be handled on the render thread).

                Suggested Approach:
                Instead of moving everything into EditorManager, you could refactor some of the repeated logic into helper methods within EditorManager that handle the render thread interaction,
                but still keep EditorManager focused on managing editor-related tasks. You could also consider the following:

                Command Queues within EditorManager: You could add command queueing directly inside EditorManager for certain operations that require thread-safe interaction with the render thread.
                This would centralize the logic but keep the interaction points clean.

                Event-driven System: Instead of pushing logic directly into the EditorManager, consider having it listen for specific events or requests
                (such as camera focus, game object selection, etc.) and then enqueue commands as needed.
                This would allow EditorManager to be more reactive to the game state rather than being a catch-all for every operation.

                Fazit: make the queue from the outside, if a class, has mix of logic and graphics!

                It's a good idea to centralize the logic in EditorManager to some extent, but it�s also important to keep EditorManager from becoming overly complex. Encapsulating render thread operations in EditorManager
            */

            // Wrap editorManager access in render command for thread safety
            unsigned long gameObjectId = gameObjectPtr->getId();

            // Attention: the selection belongs to the render thread (all editor input runs there, see SelectionManager::handleDeleteGameObject).
            NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObjectId]()
            {
                auto gameObjectToFocus = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(gameObjectId);
                if (nullptr == gameObjectToFocus)
                {
                    return;
                }
                this->editorManager->getSelectionManager()->snapshotGameObjectSelection();
                this->editorManager->focusCameraGameObject(gameObjectToFocus.get());
                this->editorManager->getSelectionManager()->clearSelection();
                this->editorManager->getSelectionManager()->select(gameObjectId);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::notifyEditSelectAccept_focus");
        }
    }
    else if (sender == this->constraintAxisEdit)
    {
        Ogre::Vector3 constraintAxis = Ogre::StringConverter::parseVector3(sender->getOnlyText());
        // Wrap editorManager access in render command for thread safety
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, constraintAxis]()
        {
            this->editorManager->setConstraintAxis(constraintAxis);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::notifyEditSelectAccept_constraint");
    }
}

void DesignState::buttonHit(MyGUI::Widget* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->selectModeCheck->setStateSelected(false);
        this->placeModeCheck->setStateSelected(false);
        this->translateModeCheck->setStateSelected(false);
        this->pickModeCheck->setStateSelected(false);
        this->scaleModeCheck->setStateSelected(false);
        this->rotate1ModeCheck->setStateSelected(false);
        this->rotate2ModeCheck->setStateSelected(false);
        this->terrainModifyModeCheck->setStateSelected(false);
        this->terrainSmoothModeCheck->setStateSelected(false);
        this->terrainPaintModeCheck->setStateSelected(false);
        this->meshModifyModeCheck->setStateSelected(false);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::buttonHit1");

    if (this->playButton == sender)
    {
        this->simulate(false == this->playButton->getStateSelected(), true);
    }

    if (this->gridButton == sender)
    {
        // Wrap editorManager access in render command for thread safety
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->editorManager->setViewportGridEnabled(!this->editorManager->getViewportGridEnabled());
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::buttonHit_grid");
    }

    if (this->focusButton == sender)
    {
        // Wrap editorManager access in render command for thread safety
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            if (this->editorManager->getSelectionManager()->getSelectedGameObjects().size() > 0)
            {
                // Focus the first selected object no matter how many objects are selected
                this->editorManager->focusCameraGameObject(this->editorManager->getSelectionManager()->getSelectedGameObjects().begin()->second.gameObject);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::buttonHit_focus");
    }

    if (this->selectModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->selectModeCheck->setStateSelected(true);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_SELECT_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::buttonHit2");
    }
    else if (this->placeModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->placeModeCheck->setStateSelected(true);
            this->placeModePopupMenu->showMenu();
            for (size_t i = 0; i < this->placeModePopupMenu->getChildCount(); i++)
            {
                MyGUI::MenuItem* placeModeItem = this->placeModePopupMenu->getChildAt(i)->castType<MyGUI::MenuItem>();
                if (nullptr != placeModeItem)
                {
                    placeModeItem->showItemChild();
                }
            }
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_PLACE_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit3");
    }
    else if (this->translateModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->translateModeCheck->setStateSelected(true);
            this->translateModePopupMenu->showMenu();
            for (size_t i = 0; i < this->translateModePopupMenu->getChildCount(); i++)
            {
                MyGUI::MenuItem* translateModeItem = this->translateModePopupMenu->getChildAt(i)->castType<MyGUI::MenuItem>();
                if (nullptr != translateModeItem)
                {
                    translateModeItem->showItemChild();
                }
            }
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_TRANSLATE_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit4");
    }
    else if (this->pickModeCheck == sender)
    {
        // If already in picker mode, to not re-start simulation again, since another undo command is pushed, so when stopped, the first undo is gone (2x undo would be required)
        if (NOWA::EditorManager::EDITOR_PICKER_MODE != this->editorManager->getManipulationMode())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->pickModeCheck->setStateSelected(true);
                this->propertiesPanel->clearProperties();
                this->playButton->setStateSelected(false);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit5");

            this->simulate(false, true);
            NOWA::GraphicsModule::RenderCommand renderCommand2 = [this]()
            {
                this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_PICKER_MODE);
                this->editorManager->getGizmo()->setEnabled(false);
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand2), "DesignState::buttonHit5_mode");
        }
    }
    else if (this->scaleModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->scaleModeCheck->setStateSelected(true);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_SCALE_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit6");
    }
    else if (this->rotate1ModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->rotate1ModeCheck->setStateSelected(true);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_ROTATE_MODE1);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit7");
    }
    else if (this->rotate2ModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->rotate2ModeCheck->setStateSelected(true);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_ROTATE_MODE2);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit8");
    }
    else if (this->terrainModifyModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->terrainSmoothModeCheck->setStateSelected(false);
            this->terrainModifyModeCheck->setStateSelected(true);
            this->terrainPaintModeCheck->setStateSelected(false);
            this->meshModifyModeCheck->setStateSelected(false);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_TERRAIN_MODIFY_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit9");
    }
    else if (this->terrainSmoothModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->terrainSmoothModeCheck->setStateSelected(true);
            this->terrainModifyModeCheck->setStateSelected(false);
            this->terrainPaintModeCheck->setStateSelected(false);
            this->meshModifyModeCheck->setStateSelected(false);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_TERRAIN_SMOOTH_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit10");
    }
    else if (this->terrainPaintModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->terrainSmoothModeCheck->setStateSelected(false);
            this->terrainModifyModeCheck->setStateSelected(false);
            this->terrainPaintModeCheck->setStateSelected(true);
            this->meshModifyModeCheck->setStateSelected(false);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_TERRAIN_PAINT_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit11");
    }
    else if (this->meshModifyModeCheck == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->terrainSmoothModeCheck->setStateSelected(false);
            this->terrainModifyModeCheck->setStateSelected(false);
            this->terrainPaintModeCheck->setStateSelected(false);
            this->meshModifyModeCheck->setStateSelected(true);
            this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit12");
    }
    else if (this->undoButton == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // Show properties
            this->propertiesPanel->showProperties();
            this->resourcesPanel->refresh();

            if (false == this->editorManager->canUndo())
            {
                this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName());
                this->hasSceneChanges = false;
                this->undoPressed = true;
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit13");

        this->editorManager->undo();
    }
    else if (this->redoButton == sender)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName() + "*");
            this->hasSceneChanges = true;
            // Show properties
            this->propertiesPanel->showProperties();
            this->resourcesPanel->refresh();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::buttonHit14");

        this->editorManager->redo();
    }
    else if (this->cameraUndoButton == sender)
    {
        this->editorManager->cameraUndo();
    }
    else if (this->cameraRedoButton == sender)
    {
        this->editorManager->cameraRedo();
    }
    else if (this->selectUndoButton == sender)
    {
        this->editorManager->getSelectionManager()->selectionUndo();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // Show properties
            this->propertiesPanel->showProperties();
            this->resourcesPanel->refresh();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::buttonHit15");
    }
    else if (this->selectRedoButton == sender)
    {
        this->editorManager->getSelectionManager()->selectionRedo();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            // Show properties
            this->propertiesPanel->showProperties();
            this->resourcesPanel->refresh();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::buttonHit16");
    }
    else if (this->cameraSpeedUpButton == sender)
    {
        this->stepCameraSpeed(1);
    }
    else if (this->cameraSpeedDownButton == sender)
    {
        this->stepCameraSpeed(-1);
        }
    else if (nullptr != this->planetCameraButton && this->planetCameraButton == sender)
        {
        this->togglePlanetCamera();
    }
    else if (this->removeButton == sender)
    {
        this->removeGameObjects();
    }
    else if (this->copyButton == sender)
    {
        this->cloneGameObjects();
    }
    else if (this->cameraResetButton == sender)
    {
        if (!GetAsyncKeyState(VK_LSHIFT))
        {
            /*NOWA::GraphicsModule::getInstance()->setCameraPosition(this->camera, Ogre::Vector3(0.0f, 5.0f, -2.0f));
            NOWA::GraphicsModule::getInstance()->setCameraOrientation(this->camera, Ogre::Quaternion::IDENTITY);*/

            NOWA::GraphicsModule::getInstance()->updateCameraPosition(this->camera, Ogre::Vector3(0.0f, 5.0f, -2.0f));
            NOWA::GraphicsModule::getInstance()->updateCameraOrientation(this->camera, Ogre::Quaternion::IDENTITY);
        }

        auto cameraBehavior = NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
        if (nullptr != cameraBehavior)
        {
            cameraBehavior->reset();
        }
        // Back to 100 % (of the base speed, which a universe scene may have set)
        this->setCameraSpeedPercent(100.0f);
    }

    NOWA::GraphicsModule::RenderCommand renderCommand2 = [this, sender]()
    {
        // Check if some place mode has been pressed
        for (size_t i = 0; i < this->placeModePopupMenu->getChildCount(); i++)
        {
            MyGUI::MenuItem* placeModeItem = this->placeModePopupMenu->getChildAt(i)->castType<MyGUI::MenuItem>();
            placeModeItem->setStateSelected(false);
            placeModeItem->setStateCheck(false);
            if (placeModeItem == sender)
            {
                this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_PLACE_MODE);
                size_t index = placeModeItem->getItemIndex();
                if (0 == index)
                {
                    this->editorManager->setPlaceMode(NOWA::EditorManager::EDITOR_PLACE_MODE_NORMAL);
                    placeModeItem->setStateSelected(true);
                    placeModeItem->setStateCheck(true);
                }
                else if (1 == index)
                {
                    this->editorManager->setPlaceMode(NOWA::EditorManager::EDITOR_PLACE_MODE_STACK);
                    placeModeItem->setStateSelected(true);
                    placeModeItem->setStateCheck(true);
                }
                else if (2 == index)
                {
                    this->editorManager->setPlaceMode(NOWA::EditorManager::EDITOR_PLACE_MODE_STACK_ORIENTATED);
                    placeModeItem->setStateSelected(true);
                    placeModeItem->setStateCheck(true);
                }
                placeModeItem->hideItemChild();
                break;
            }
        }

        // Check if some translate mode has been pressed
        for (size_t i = 0; i < this->translateModePopupMenu->getChildCount(); i++)
        {
            MyGUI::MenuItem* translateModeItem = this->translateModePopupMenu->getChildAt(i)->castType<MyGUI::MenuItem>();
            translateModeItem->setStateSelected(false);
            translateModeItem->setStateCheck(false);
            if (translateModeItem == sender)
            {
                this->editorManager->setManipulationMode(NOWA::EditorManager::EDITOR_TRANSLATE_MODE);
                size_t index = translateModeItem->getItemIndex();
                if (0 == index)
                {
                    this->editorManager->setTranslateMode(NOWA::EditorManager::EDITOR_TRANSLATE_MODE_NORMAL);
                    translateModeItem->setStateSelected(true);
                    translateModeItem->setStateCheck(true);
                }
                else if (1 == index)
                {
                    this->editorManager->setTranslateMode(NOWA::EditorManager::EDITOR_TRANSLATE_MODE_STACK);
                    translateModeItem->setStateSelected(true);
                    translateModeItem->setStateCheck(true);
                }
                else if (2 == index)
                {
                    this->editorManager->setTranslateMode(NOWA::EditorManager::EDITOR_TRANSLATE_MODE_STACK_ORIENTATED);
                    translateModeItem->setStateSelected(true);
                    translateModeItem->setStateCheck(true);
                }
                translateModeItem->hideItemChild();
                break;
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand2), "DesignState::buttonHit17");
}

void DesignState::mouseClicked(MyGUI::Widget* sender)
{
    if (this->simulationWindow->getCaptionWidget() == sender)
    {
        if (true == this->mainMenuBar->hasLuaErrors())
        {
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->mainMenuBar->showLuaAnalysisWindow();
            };
            NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::mouseClicked");
        }
    }
}

void DesignState::notifyToolTip(MyGUI::Widget* sender, const MyGUI::ToolTipInfo& info)
{
}

void DesignState::notifyMessageBoxEnd(MyGUI::Message* _sender, MyGUI::MessageBoxStyle result)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, result]()
    {
        if (result == MyGUI::MessageBoxStyle::Yes)
        {
            if (nullptr != this->projectManager)
            {
                this->projectManager->saveProject();
            }
        }

        this->hasSceneChanges = false;
        this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName());

        MyGUI::Message* messageBox =
            MyGUI::Message::createMessageBox("Menue", MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Quit_Application}"), MyGUI::MessageBoxStyle::IconWarning | MyGUI::MessageBoxStyle::Yes | MyGUI::MessageBoxStyle::No, "Popup", true);

        messageBox->eventMessageBoxResult += MyGUI::newDelegate(this, &DesignState::notifyMessageBoxEndExit);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::notifyMessageBoxEnd");
}

void DesignState::notifyMessageBoxEndExit(MyGUI::Message* sender, MyGUI::MessageBoxStyle result)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, result]()
    {
        if (result == MyGUI::MessageBoxStyle::Yes)
        {
            this->bQuit = true;
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::notifyMessageBoxEndExit");
}

void DesignState::setFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget)
{
    this->description.clear();
    // Send the text box change to the game object and internally actualize the data
    Ogre::String description = sender->getUserString("Description");
    this->description = description;
}

void DesignState::updateInfo(Ogre::Real dt)
{
    // Attention: the selection is read inside the closure, on the render thread, which owns it (see SelectionManager::handleDeleteGameObject).
    auto closureFunction = [this](Ogre::Real renderDt)
    {
        if (this->nextInfoUpdate <= 0.0f)
        {
            if (nullptr == this->editorManager)
            {
                return;
            }

            const auto& selectedGameObjects = this->editorManager->getSelectionManager()->getSelectedGameObjects();

            Ogre::String info = "Selected : " + Ogre::StringConverter::toString(selectedGameObjects.size());

            if (false == this->selectedMovableObjectInfo.empty())
            {
                info += " " + this->selectedMovableObjectInfo;
            }

            if (1 == selectedGameObjects.size())
            {
                NOWA::GameObject* gameObject = selectedGameObjects.cbegin()->second.gameObject;
                if (nullptr != gameObject)
                {
                    info += " Object Pos: " + Ogre::StringConverter::toString(gameObject->getPosition());
                }
            }

            info += " Camera pos: " + Ogre::StringConverter::toString(NOWA::MathHelper::getInstance()->round(NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getPosition(), 2));
            info += " orient: " + Ogre::StringConverter::toString(NOWA::MathHelper::getInstance()->round(NOWA::MathHelper::getInstance()->quatToDegrees(NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getOrientation()), 2));
            info += " speed: " + Ogre::StringConverter::toString(static_cast<int>(this->cameraSpeedPercent + 0.5f)) + "% (" + Ogre::StringConverter::toString(this->cameraMoveSpeed) + "/s)";
            if (true == this->targetCoordinateSystemModeActive)
            {
                info += " Planet cam";
            }

            if (NOWA::EditorManager::EDITOR_PLACE_MODE == this->editorManager->getManipulationMode())
            {
                info += " Place rotation: " + Ogre::StringConverter::toString(static_cast<int>(this->editorManager->getPlaceRotateAngle() + 0.5f)) + " deg";
            }

            if (NOWA::EditorManager::EDITOR_PICKER_MODE == this->editorManager->getManipulationMode())
            {
                info += " Pick force: " + Ogre::StringConverter::toString(this->editorManager->getPickForce());
            }

            // Do it with tooltips etc.
            /*if (false == this->description.empty())
            {
                info += " | " + this->description;
            }*/

            const Ogre::FrameStats* frameStats = NOWA::Core::getSingletonPtr()->getOgreRoot()->getFrameStats();
            const Ogre::RenderingMetrics& metrics = Ogre::Root::getSingletonPtr()->getRenderSystem()->getMetrics();

            float avgTime = frameStats->getAvgTime();
            char m[64];                              // Increase buffer size
            if (avgTime > 0.0f && avgTime < 1000.0f) // Prevent division by zero and extreme values
            {
                snprintf(m, sizeof(m), "%.2fms - %.2ffps", avgTime, 1000.0f / avgTime);
            }
            else
            {
                snprintf(m, sizeof(m), "FPS: Invalid");
            }
            info += " FPS: " + Ogre::String(m);
            // Is always 0??
            info += " Faces: " + Ogre::StringConverter::toString(metrics.mFaceCount);
            info += " Batches: " + Ogre::StringConverter::toString(metrics.mBatchCount);
            info += " Vertices: " + Ogre::StringConverter::toString(metrics.mVertexCount);
            info += " Drawings: " + Ogre::StringConverter::toString(metrics.mDrawCount);
            info += " Instances: " + Ogre::StringConverter::toString(metrics.mInstanceCount);
            // info += " Threadcount: " + Ogre::StringConverter::toString(NOWA::Core::getSingletonPtr()->getCurrentThreadCount());

            this->manipulationWindow->setCaption(info);

            bool isSimulating = this->gameObjectController->getIsSimulating();
            if (false == isSimulating)
            {
                this->undoButton->setEnabled(this->editorManager->canUndo());
                this->redoButton->setEnabled(this->editorManager->canRedo());
                this->cameraUndoButton->setEnabled(this->editorManager->canCameraUndo());
                this->cameraRedoButton->setEnabled(this->editorManager->canCameraRedo());
                this->selectUndoButton->setEnabled(this->editorManager->getSelectionManager()->canSelectionUndo());
                this->selectRedoButton->setEnabled(this->editorManager->getSelectionManager()->canSelectionRedo());
            }

            this->nextInfoUpdate = 1.0f;
        }
        else
        {
            this->nextInfoUpdate -= renderDt;
        }
    };
    NOWA::GraphicsModule::getInstance()->updateTrackedClosure("DesignState::updateInfo", closureFunction, false);
}

void DesignState::removeGameObjects(void)
{
    if (true == this->gameObjectController->getIsSimulating())
    {
        return;
    }
    std::vector<unsigned long> gameObjectIds;
    // Do not delete directly via selection manager, because when internally deleted, an event is sent out to selection manager to remove from map
    for (auto it = this->editorManager->getSelectionManager()->getSelectedGameObjects().begin(); it != this->editorManager->getSelectionManager()->getSelectedGameObjects().end(); ++it)
    {
        // SunLight must not be deleted by the user!
        if (it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_LIGHT_ID && it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_CAMERA_ID &&
            it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_GAMEOBJECT_ID)
        {
            gameObjectIds.emplace_back(it->second.gameObject->getId());
        }
    }
    if (gameObjectIds.size() > 0)
    {
        this->editorManager->deleteGameObjects(gameObjectIds);
        this->editorManager->getSelectionManager()->clearSelection();
        boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);

        this->generateCategories();
    }
}

void DesignState::cloneGameObjects(void)
{
    if (true == this->gameObjectController->getIsSimulating())
    {
        return;
    }
    std::vector<unsigned long> gameObjectIds(this->editorManager->getSelectionManager()->getSelectedGameObjects().size());
    size_t i = 0;
    // Do not delete directly via selection manager, because when internally deleted, an event is sent out to selection manager to remove from map
    for (auto it = this->editorManager->getSelectionManager()->getSelectedGameObjects().begin(); it != this->editorManager->getSelectionManager()->getSelectedGameObjects().end(); ++it)
    {
        // Prohibit cloning of mandatory game objects
        if (it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_GAMEOBJECT_ID && it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_CAMERA_ID &&
            it->second.gameObject->getId() != NOWA::GameObjectController::MAIN_LIGHT_ID)
        {
            gameObjectIds[i++] = it->second.gameObject->getId();
        }
    }
    if (0 == gameObjectIds.size())
    {
        return;
    }

    this->editorManager->cloneGameObjects(gameObjectIds);
    // The copies are the new selection: like every new selection the panel is only cleared, properties come via double click, P or the context menu.
    this->clearPropertiesForNewSelection();
}

// Diagnostic (Lax 2026-12-07: Level39 in NOWA-Design only ~55 logic steps a second): once a second the time of each stage of the logic step
// while simulating. Comment out to switch it off.
// #define NOWA_DESIGN_STEP_DIAG

#ifdef NOWA_DESIGN_STEP_DIAG
namespace
{
    struct DesignStepDiag
    {
        std::chrono::steady_clock::time_point windowStart = std::chrono::steady_clock::now();
        unsigned int steps = 0;
        // recast + particles, game objects (Lua included), Newton, camera, editor manager, whole step
        double ms[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
        double maxStepMs = 0.0;
    };
    DesignStepDiag g_designStepDiag;

    double designDiagMs(const std::chrono::steady_clock::time_point& start, const std::chrono::steady_clock::time_point& end)
    {
        return std::chrono::duration<double, std::milli>(end - start).count();
    }
}
#endif

void DesignState::update(Ogre::Real dt)
{
    if (true == this->validScene && false == NOWA::AppStateManager::getSingletonPtr()->getGameProgressModule()->bSceneLoading)
    {
        bool isSimulating = this->gameObjectController->getIsSimulating();

#ifdef NOWA_DESIGN_STEP_DIAG
        const auto diagT0 = std::chrono::steady_clock::now();
        auto diagT1 = diagT0;
        auto diagT2 = diagT0;
        auto diagT3 = diagT0;
        auto diagT4 = diagT0;
#endif

        if (true == isSimulating)
        {
            NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule(this->appStateName)->update(dt);
            NOWA::AppStateManager::getSingletonPtr()->getParticleFxModule(this->appStateName)->update(dt);
        }
#ifdef NOWA_DESIGN_STEP_DIAG
        diagT1 = std::chrono::steady_clock::now();
#endif

        // Update GameObjects (includes Lua scripts) FIRST.
        // Lua reads m_curRotation via physComp:getOrientation() here.
        // At this point m_curRotation reflects the result of the PREVIOUS
        // Newton step — one frame behind, but consistent.
        NOWA::AppStateManager::getSingletonPtr()->getGameObjectController(this->appStateName)->update(dt);
#ifdef NOWA_DESIGN_STEP_DIAG
        diagT2 = std::chrono::steady_clock::now();
        diagT3 = diagT2;
#endif

        if (true == isSimulating)
        {
            // Run Newton AFTER Lua so that the force/velocity commands written
            // by Lua this frame are consumed by Newton in the same frame.
            // OnTransform fires here and writes the NEW m_curRotation —
            // Lua will read it next frame, which is the correct order.
            this->ogreNewt->update(dt);
            // this->ogreNewt->updateFixed(dt);
#ifdef NOWA_DESIGN_STEP_DIAG
            diagT3 = std::chrono::steady_clock::now();
#endif

            // Newton has stepped, interalPostUpdate has set m_nodePosit.
            // Camera reads the correct interpolated position and writes
            // into the transform buffer. Render thread lerps it at 400fps.
            // So if simulating (almost in any case a physics object is involved for tracking, so it must be done on max 144hz updaterate to stay in sync with physics).
            NOWA::AppStateManager::getSingletonPtr()->getCameraManager(this->appStateName)->moveCamera(dt);
        }
#ifdef NOWA_DESIGN_STEP_DIAG
        diagT4 = std::chrono::steady_clock::now();
#endif

        if (nullptr != this->editorManager)
        {
            this->editorManager->update(dt);
        }

#ifdef NOWA_DESIGN_STEP_DIAG
        if (true == isSimulating)
        {
            const auto diagT5 = std::chrono::steady_clock::now();
            g_designStepDiag.steps++;
            g_designStepDiag.ms[0] += designDiagMs(diagT0, diagT1);
            g_designStepDiag.ms[1] += designDiagMs(diagT1, diagT2);
            g_designStepDiag.ms[2] += designDiagMs(diagT2, diagT3);
            g_designStepDiag.ms[3] += designDiagMs(diagT3, diagT4);
            g_designStepDiag.ms[4] += designDiagMs(diagT4, diagT5);
            const double stepMs = designDiagMs(diagT0, diagT5);
            g_designStepDiag.ms[5] += stepMs;
            g_designStepDiag.maxStepMs = std::max(g_designStepDiag.maxStepMs, stepMs);

            if (diagT5 - g_designStepDiag.windowStart >= std::chrono::seconds(1))
            {
                auto toText = [](double value)
                {
                    return Ogre::StringConverter::toString(static_cast<Ogre::Real>(value));
                };
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DESIGN-STEP] last second: steps=" + Ogre::StringConverter::toString(g_designStepDiag.steps) + " sum ms: recast+particles=" + toText(g_designStepDiag.ms[0]) +
                                                                                        " gameObjects(Lua)=" + toText(g_designStepDiag.ms[1]) + " newton=" + toText(g_designStepDiag.ms[2]) + " camera=" + toText(g_designStepDiag.ms[3]) +
                                                                                        " editorManager=" + toText(g_designStepDiag.ms[4]) + " whole=" + toText(g_designStepDiag.ms[5]) + " max step=" + toText(g_designStepDiag.maxStepMs));

                g_designStepDiag = DesignStepDiag();
                g_designStepDiag.windowStart = diagT5;
            }
        }
        else
        {
            g_designStepDiag = DesignStepDiag();
        }
#endif
    }

    if (true == this->bQuit)
    {
        this->shutdown();
    }

    if (true == this->isMouseAtTop)
    {
        this->mouseTopTimer += dt;
        if (this->mouseTopTimer >= MOUSE_TOP_DELAY)
        {
            this->mouseTopTimer = 0.0f;
            this->guiVisible = !this->guiVisible;
            this->toggleGuiVisibility(this->guiVisible);
            this->isMouseAtTop = false;
        }
    }

    if (true == this->validScene && false == NOWA::AppStateManager::getSingletonPtr()->getGameProgressModule()->bSceneLoading)
    {
        this->updateInfo(dt);
    }
}

/*
renderUpdate (render frequency, ~400fps)
├── Free-fly editor camera (no physics, mouse-driven)
├── Input capture (OIS mouse/keyboard state)
├── MyGUI / UI updates
└── Editor orbit camera

update (fixed frequency, 144hz)
├── Lua scripts
├── Physics (Newton)
├── Physics-attached cameras  ← AttachCamera, follow cam, etc.
├── Game logic
└── Animations driven by physics state
*/

void DesignState::renderUpdate(Ogre::Real dt)
{
    this->processUnbufferedKeyInput(dt);
    this->processUnbufferedMouseInput(dt);

    NOWA::InputDeviceCore::getSingletonPtr()->getMainKeyboardInputDeviceModule()->update(dt);

    const OIS::MouseState& ms = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();

    MyGUI::Widget* focusWidget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();

    auto* cameraManager = NOWA::AppStateManager::getSingletonPtr()->getCameraManager();

    bool isSimulating = this->gameObjectController->getIsSimulating();

    if (false == isSimulating && nullptr != focusWidget && false == ms.buttonDown(OIS::MB_Right))
    {
        return;
    }
    if (false == isSimulating)
    {
        // So if not simulating (no physics object is involved for tracking, so it can stay in max fps render update function).
        cameraManager->moveCamera(dt);

        // Planet camera: keep the camera level to the local up while flying around the planet (not while rotating, rotateCamera owns the orientation then)
        if (true == this->targetCoordinateSystemModeActive && false == ms.buttonDown(OIS::MB_Right))
        {
            this->updatePlanetCamera();
        }
    }

    // Prevent rotation, when user does something in GUI, or control is pressed
    if (true == validScene && 0 == GetAsyncKeyState(VK_LCONTROL) /* && false == this->playerInControl*/)
    {
        if (ms.buttonDown(OIS::MB_Right) && GetAsyncKeyState(VK_LSHIFT) && this->editorManager->getSelectionManager()->getSelectedGameObjects().size() > 0)
        {
            this->orbitCamera(dt);
        }
        else if (ms.buttonDown(OIS::MB_Right))
        {
            this->firstTimeValueSet = true;

            auto* cameraManager = NOWA::AppStateManager::getSingletonPtr()->getCameraManager();
            auto* behavior = cameraManager->getActiveCameraBehavior(cameraManager->getActiveCamera());

            if (true == this->targetCoordinateSystemModeActive)
            {
                // Planet camera: up is the direction from the baked planet center to the camera. Before, the up axis of the SELECTED game object was used:
                // wrong on the side of a sphere, and it changed with every newly placed (selected) object.
                Ogre::Vector3 localUp = this->camera->getPositionForViewUpdate() - this->planetCenter;
                if (localUp.squaredLength() > 1e-8f)
                {
                    localUp.normalise();
                    this->planetLastUp = localUp;
                    this->planetLastUpValid = true;
                }
                behavior->setGravityDirection(-this->planetLastUp);
            }
            else
            {
                behavior->setGravityDirection(Ogre::Vector3::NEGATIVE_UNIT_Y);
            }

            cameraManager->rotateCamera(dt, false);
        }
        else if (nullptr != NOWA::InputDeviceCore::getSingletonPtr()->getJoystick(0))
        {
            this->firstTimeValueSet = true;
            NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->rotateCamera(dt, true);
        }

        // Attention: Shift + mouse wheel camera speed was polled here (Z.rel / 200 added to the speed per render frame). It is handled per mouse event
        // in mouseMoved now and steps along a percent ladder, see stepCameraSpeed.
    }
}

void DesignState::setCameraSpeedPercent(Ogre::Real percent)
{
    percent = Ogre::Math::Clamp(percent, 1.0f, 100000.0f);
    this->cameraSpeedPercent = percent;
    this->cameraMoveSpeed = this->cameraBaseSpeed * percent / 100.0f;

    auto cameraBehavior = NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
    if (nullptr != cameraBehavior)
    {
        cameraBehavior->setMoveSpeed(this->cameraMoveSpeed);
    }

    Ogre::String caption;
    if (percent < 10.0f)
    {
        caption = Ogre::StringConverter::toString(percent, 2) + " %";
    }
    else
    {
        caption = Ogre::StringConverter::toString(static_cast<int>(percent + 0.5f)) + " %";
    }
    const Ogre::String speedText = "Camera speed: " + caption + " (" + Ogre::StringConverter::toString(this->cameraMoveSpeed) + " units per second)";

    MyGUI::EditBox* cameraSpeedEdit = this->cameraSpeedEdit;
    MyGUI::Button* cameraSpeedUpButton = this->cameraSpeedUpButton;
    MyGUI::Button* cameraSpeedDownButton = this->cameraSpeedDownButton;
    NOWA::GraphicsModule::RenderCommand renderCommand = [cameraSpeedEdit, cameraSpeedUpButton, cameraSpeedDownButton, caption, speedText, percent]()
    {
        if (nullptr != cameraSpeedEdit)
        {
            cameraSpeedEdit->setOnlyText(caption);
        }
        if (nullptr != cameraSpeedUpButton)
        {
            cameraSpeedUpButton->setEnabled(percent < 100000.0f);
            cameraSpeedUpButton->setUserString("tooltip", "Faster. " + speedText);
        }
        if (nullptr != cameraSpeedDownButton)
        {
            cameraSpeedDownButton->setEnabled(percent > 1.0f);
            cameraSpeedDownButton->setUserString("tooltip", "Slower. " + speedText);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::setCameraSpeedPercent");
}

void DesignState::stepCameraSpeed(int steps)
{
    // Fixed ladder instead of adding a value: every step feels the same, from crawling close to an object up to crossing a planet
    static const Ogre::Real ladder[] = {1.0f, 2.0f, 5.0f, 10.0f, 25.0f, 50.0f, 75.0f, 100.0f, 125.0f, 150.0f, 200.0f, 300.0f, 500.0f, 750.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f};
    const size_t ladderSize = sizeof(ladder) / sizeof(ladder[0]);

    Ogre::Real percent = this->cameraSpeedPercent;

    while (steps > 0)
    {
        Ogre::Real next = percent * 2.0f;
        for (size_t i = 0; i < ladderSize; i++)
        {
            if (ladder[i] > percent * 1.001f)
            {
                next = ladder[i];
                break;
            }
        }
        percent = next;
        steps--;
    }

    while (steps < 0)
    {
        Ogre::Real next = percent * 0.5f;
        for (size_t i = ladderSize; i > 0; i--)
        {
            if (ladder[i - 1] < percent * 0.999f)
            {
                next = ladder[i - 1];
                break;
            }
        }
        percent = next;
        steps++;
    }

    this->setCameraSpeedPercent(percent);
}

void DesignState::togglePlanetCamera(void)
{
    auto* cameraManager = NOWA::AppStateManager::getSingletonPtr()->getCameraManager();
    auto* behavior = cameraManager->getActiveCameraBehavior(this->camera);

    MyGUI::Button* planetCameraButton = this->planetCameraButton;

    if (true == this->targetCoordinateSystemModeActive)
    {
        this->targetCoordinateSystemModeActive = false;
        this->planetLastUpValid = false;
        if (nullptr != behavior)
        {
            behavior->setGravityDirection(Ogre::Vector3::NEGATIVE_UNIT_Y);
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [planetCameraButton]()
        {
            if (nullptr != planetCameraButton)
            {
                planetCameraButton->setStateSelected(false);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::togglePlanetCamera off");

        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState] Planet camera: off");
        return;
    }

    // Bake the planet center: the selected game object, else the game object in the middle of the screen
    bool centerFound = false;
    Ogre::Vector3 center = Ogre::Vector3::ZERO;
    Ogre::String centerName;

    if (nullptr != this->editorManager)
    {
        const auto& selectedGameObjects = this->editorManager->getSelectionManager()->getSelectedGameObjects();
        if (false == selectedGameObjects.empty() && nullptr != selectedGameObjects.cbegin()->second.gameObject)
        {
            center = selectedGameObjects.cbegin()->second.gameObject->getPosition();
            centerName = selectedGameObjects.cbegin()->second.gameObject->getName();
            centerFound = true;
        }
    }

    if (false == centerFound && nullptr != this->selectQuery)
    {
        Ogre::Window* renderWindow = NOWA::Core::getSingletonPtr()->getOgreRenderWindow();
        const int mX = static_cast<int>(renderWindow->getWidth() / 2);
        const int mY = static_cast<int>(renderWindow->getHeight() / 2);

        Ogre::MovableObject* movableObject = nullptr;
        Ogre::Vector3 result = Ogre::Vector3::ZERO;
        Ogre::Real closestDistance = 0.0f;
        Ogre::Vector3 normal = Ogre::Vector3::ZERO;

        if (true == NOWA::MathHelper::getInstance()->getRaycastFromPoint(mX, mY, this->camera, renderWindow, this->selectQuery, result, (size_t&)movableObject, closestDistance, normal, nullptr, false))
        {
            if (nullptr != movableObject && nullptr != movableObject->getParentNode())
            {
                center = movableObject->getParentNode()->_getDerivedPositionUpdated();
                centerName = movableObject->getName();
                centerFound = true;
            }
        }
    }

    if (false == centerFound)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DesignState] Planet camera: no planet found. Select the planet or look at it, then switch the planet camera on.");
        return;
    }

    Ogre::Vector3 up = this->camera->getPositionForViewUpdate() - center;
    if (up.squaredLength() < 1e-8f)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DesignState] Planet camera: the camera is in the planet center, move it out first.");
        return;
    }
    up.normalise();

    this->planetCenter = center;
    this->planetLastUp = up;
    this->planetLastUpValid = true;
    this->targetCoordinateSystemModeActive = true;

    // Level the camera to the local up once (remove the roll), keeping the view direction.
    const Ogre::Quaternion orientation = this->camera->getOrientationForViewUpdate();
    const Ogre::Vector3 forward = (orientation * Ogre::Vector3::NEGATIVE_UNIT_Z).normalisedCopy();
    Ogre::Vector3 right = forward.crossProduct(up);
    if (right.squaredLength() < 1e-4f)
        {
        // Looking straight down (top down) or up: keep the current right vector, only flattened onto the local horizon
        right = orientation * Ogre::Vector3::UNIT_X;
        right = right - up * up.dotProduct(right);
    }
    if (right.squaredLength() > 1e-8f)
            {
        right.normalise();
        Ogre::Vector3 cameraUp = right.crossProduct(forward);
        cameraUp.normalise();
        Ogre::Quaternion levelled;
        levelled.FromAxes(right, cameraUp, -forward);
        levelled.normalise();
        NOWA::GraphicsModule::getInstance()->updateCameraOrientation(this->camera, levelled);
            }

    if (nullptr != behavior)
            {
        behavior->setGravityDirection(-up);
            }

    NOWA::GraphicsModule::RenderCommand renderCommand = [planetCameraButton]()
    {
        if (nullptr != planetCameraButton)
            {
            planetCameraButton->setStateSelected(true);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::togglePlanetCamera on");

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState] Planet camera: on, center: " + Ogre::StringConverter::toString(center) + " (" + centerName + ")");
            }

void DesignState::updatePlanetCamera(void)
{
    if (false == this->targetCoordinateSystemModeActive || false == this->planetLastUpValid)
    {
        return;
        }

    Ogre::Vector3 up = this->camera->getPositionForViewUpdate() - this->planetCenter;
    if (up.squaredLength() < 1e-8f)
    {
        return;
    }
    up.normalise();

    // Parallel transport: rotate the camera by the same rotation, that turned the local up since the last frame. So looking down stays looking down,
    // looking at the horizon stays at the horizon, wherever the camera flies around the planet - like navigating over a flat level.
    const Ogre::Quaternion delta = this->planetLastUp.getRotationTo(up);
    if (Ogre::Math::Abs(delta.w) < 0.9999999f)
    {
        Ogre::Quaternion newOrientation = delta * this->camera->getOrientationForViewUpdate();
        newOrientation.normalise();
        NOWA::GraphicsModule::getInstance()->updateCameraOrientation(this->camera, newOrientation);
    }

    this->planetLastUp = up;

    auto* behavior = NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->getActiveCameraBehavior(this->camera);
    if (nullptr != behavior)
    {
        behavior->setGravityDirection(-up);
    }
}

void DesignState::orbitCamera(Ogre::Real dt)
{
    const OIS::MouseState& ms = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();

    Ogre::Vector2 rotationValue;
    rotationValue.x = -ms.X.rel;
    rotationValue.y = ms.Y.rel;

    if (this->firstTimeValueSet)
    {
        this->lastOrbitValue = rotationValue;
        this->firstTimeValueSet = false;
    }

    rotationValue.x = NOWA::MathHelper::getInstance()->lowPassFilter(rotationValue.x, this->lastOrbitValue.x, 0.01f);
    rotationValue.y = NOWA::MathHelper::getInstance()->lowPassFilter(rotationValue.y, this->lastOrbitValue.y, 0.01f);

    // Start orbit mode
    // Same as camera->moveRelative
    Ogre::Vector3 trans = this->camera->getOrientation() * Ogre::Vector3(rotationValue.x, rotationValue.y, 0.0f);

    Ogre::Quaternion resultOrientation = NOWA::MathHelper::getInstance()->computeDirectionQuaternion(this->editorManager->getGizmo()->getSelectedNode()->getPosition() - this->camera->getPosition());
    NOWA::GraphicsModule::getInstance()->updateCameraOrientation(this->camera, resultOrientation);

    NOWA::GraphicsModule::getInstance()->updateCameraPosition(this->camera, this->camera->getPosition() + trans);

    this->lastOrbitValue = rotationValue;
}

void DesignState::showDebugCollisionLines(bool show)
{
    const auto gameObjects = this->editorManager->getSelectionManager()->getSelectedGameObjects();
    for (auto it = gameObjects.begin(); it != gameObjects.end(); it++)
    {
        auto gameObject = it->second.gameObject;
        // Issue here: PhysicsRagDollComponent is derived from PhysicsActiveComponent, and PhysicsActiveComponent is derived from GameObjectComponent, but the link from
        // PhysicsRagDollComponent to GameObjectComponent is somehow missing ?!?
        auto gameObjectComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::GameObjectComponent>());
        if (nullptr != gameObjectComponent)
        {
            gameObjectComponent->showDebugData();
        }
        else
        {
            auto physicsActiveComponent = NOWA::makeStrongPtr(gameObject->getComponent<NOWA::PhysicsActiveComponent>());
            if (nullptr != physicsActiveComponent)
            {
                physicsActiveComponent->showDebugData();
            }
        }
    }
}

void DesignState::showContextMenu(int mouseX, int mouseY)
{
    if (this->editorManager->getManipulationMode() == NOWA::EditorManager::EDITOR_PLACE_MODE || this->editorManager->getManipulationMode() == NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE)
    {
        return;
    }

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, mouseX, mouseY]()
    {
        this->editPopupMenu = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::MenuCtrl>("PopupMenu", mouseX, mouseY, 150, 0, MyGUI::Align::Default, "Popup", "ContextMenu");

        auto item1 = this->editPopupMenu->addItem("Select_Same_Mesh");
        item1->setCaptionWithReplacing("#{Select_Same_Mesh}");
        auto item2 = this->editPopupMenu->addItem("Select_Same_Datablock");
        item2->setCaptionWithReplacing("#{Select_Same_Datablock}");
        auto item3 = this->editPopupMenu->addItem("Show_Properties");
        item3->setCaptionWithReplacing("#{Show_Properties}");

        this->editPopupMenu->eventMenuCtrlAccept += MyGUI::newDelegate(this, &DesignState::onMenuItemSelected);
        this->editPopupMenu->setPopupAccept(true);
        this->editPopupMenu->setVisible(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::showContextMenu");
}

void DesignState::showSelectedProperties(void)
{
    if (nullptr == this->propertiesPanel || nullptr == this->editorManager || true == this->editorManager->getSelectionManager()->getSelectedGameObjects().empty())
    {
        return;
    }

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        NOWA_SELECT_TIMING_SCOPE("showProperties (requested)");
        this->propertiesPanel->showProperties();
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::showSelectedProperties");
}

void DesignState::clearPropertiesForNewSelection(void)
{
    if (nullptr == this->propertiesPanel)
    {
        return;
    }

    // The panel must not keep showing the game object selected before: editing a value there would change the wrong game object.
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->propertiesPanel->clearProperties();
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::clearPropertiesForNewSelection");
}

void DesignState::onMenuItemSelected(MyGUI::MenuCtrl* menu, MyGUI::MenuItem* item)
{
    MyGUI::UString itemName = item->getCaption();
    const bool selectSameMesh = itemName == MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Select_Same_Mesh}");
    const bool selectSameDatablock = itemName == MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Select_Same_Datablock}");
    const bool showPropertiesItem = itemName == MyGUI::LanguageManager::getInstancePtr()->replaceTags("#{Show_Properties}");

    if (true == showPropertiesItem)
    {
        this->showSelectedProperties();
    }
    else if (true == selectSameMesh || true == selectSameDatablock)
    {
        // A new selection: the panel is built on request only (double click, P, 'Show properties').
        this->clearPropertiesForNewSelection();
    }

    // Attention: MyGUI callback on the render thread, which owns the selection (see SelectionManager::handleDeleteGameObject), so it runs inline.
    NOWA::GraphicsModule::RenderCommand selectCommand = [this, selectSameMesh, selectSameDatablock]()
    {
        // Handle the selected item
        if (true == selectSameMesh)
        {
            Ogre::String meshName;
            if (this->editorManager->getSelectionManager()->getSelectedGameObjects().size() > 0)
            {
                Ogre::Item* item = this->editorManager->getSelectionManager()->getSelectedGameObjects().cbegin()->second.gameObject->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr != item)
                {
                    meshName = item->getMesh()->getName();
                }
            }

            auto affectedGameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromMeshName(meshName);
            this->editorManager->getSelectionManager()->clearSelection();

            for (size_t i = 0; i < affectedGameObjects.size(); i++)
            {
                this->editorManager->getSelectionManager()->select(affectedGameObjects[i]->getId());
            }
        }
        else if (true == selectSameDatablock)
        {
            Ogre::String datablockName;
            if (this->editorManager->getSelectionManager()->getSelectedGameObjects().size() > 0)
            {
                Ogre::Item* item = this->editorManager->getSelectionManager()->getSelectedGameObjects().cbegin()->second.gameObject->getMovableObjectUnsafe<Ogre::Item>();
                if (nullptr != item)
                {
                    // Later check, if the entity has maybe a different type of data block as PBS, such as Toon, Unlit etc.
                    for (size_t i = 0; i < item->getNumSubItems(); i++)
                    {
                        auto datablock = item->getSubItem(i)->getDatablock();
                        Ogre::String tempDatablockName;
                        if (nullptr != datablock)
                        {
                            tempDatablockName = *datablock->getNameStr();
                        }
                        datablockName = tempDatablockName;
                        break;
                    }
                }
            }

            auto affectedGameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromDatablockName(datablockName);
            this->editorManager->getSelectionManager()->clearSelection();
            for (size_t i = 0; i < affectedGameObjects.size(); i++)
            {
                this->editorManager->getSelectionManager()->select(affectedGameObjects[i]->getId());
            }
        }
        /*else if (itemName == "Option 3")
        {
            Ogre::LogManager::getSingleton().logMessage("Option 3 selected");
        }*/
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(selectCommand), "DesignState::onMenuItemSelected_select");

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, menu]()
    {
        // Close (destroy) the menu after selection
        MyGUI::Gui::getInstancePtr()->destroyWidget(menu);
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "DesignState::closeContextMenu");
}

void DesignState::toggleGuiVisibility(bool visible)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, visible]()
    {
        if (nullptr != this->propertiesPanel)
        {
            this->propertiesPanel->setVisible(visible);
        }
        if (nullptr != this->resourcesPanel)
        {
            this->resourcesPanel->setVisible(visible);
        }
        if (nullptr != this->simulationWindow)
        {
            this->simulationWindow->setVisible(visible);
        }
        if (nullptr != this->manipulationWindow)
        {
            this->manipulationWindow->setVisible(visible);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::toggleGuiVisibility");
}

bool DesignState::keyPressed(const OIS::KeyEvent& keyEventRef)
{
    bool isSimulating = this->gameObjectController->getIsSimulating();
    ;
    if (false == isSimulating)
    {
        if (GetAsyncKeyState(VK_LCONTROL) && keyEventRef.key == MyGUI::KeyCode::C)
        {
            if (false == this->selectedMovableObjectInfo.empty())
            {
                Ogre::String toFind = "local pos: ";
                size_t foundStart = this->selectedMovableObjectInfo.find(toFind);
                if (foundStart != Ogre::String::npos)
                {
                    size_t foundEnd = this->selectedMovableObjectInfo.find(" normal: ", foundStart + toFind.length());
                    if (foundEnd != Ogre::String::npos)
                    {
                        Ogre::String strPosition = this->selectedMovableObjectInfo.substr(foundStart + toFind.length(), foundEnd - (foundStart + toFind.length()));
                        NOWA::Core::getSingletonPtr()->copyTextToClipboard(strPosition);
                    }
                }

                size_t foundPos = this->selectedMovableObjectInfo.find("pos: ");
                if (foundPos != Ogre::String::npos)
                {
                }
            }
        }

        if (keyEventRef.key == MyGUI::KeyCode::Add)
        {
            this->stepCameraSpeed(1);
        }
        else if (keyEventRef.key == MyGUI::KeyCode::Subtract)
        {
            this->stepCameraSpeed(-1);
        }
    }

    if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
    {
        return true;
    }

    bool handled = false;

    if (true == validScene && nullptr != this->editorManager)
    {
        handled = this->editorManager->handleKeyPress(keyEventRef);
    }

    if (false == handled)
    {
        switch (keyEventRef.key)
        {
        case OIS::KC_ESCAPE:
        {
            // Stop simulation if simulating
            if (true == isSimulating)
            {
                // Attention: GetAsyncKeyState also sets its lowest bit, if the key was pressed at ANY time since the last call ("pressed since"), not only
                // if it is held now. One Ctrl press during the test run (and no mouse move, which calls it too, see mouseMoved) and the next Escape stopped
                // WITHOUT undo: every runtime value (player position, activated particles, visible goggles...) stayed and the next save wrote it into
                // the scene files. Only the high bit (held down right now) counts.
                if (0 != (GetAsyncKeyState(VK_LCONTROL) & 0x8000))
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[DesignState] Simulation stopped WITHOUT undo (Ctrl + Escape): runtime values stay, do not save the scene.");
                    this->simulate(true, false); // Stop without undo
                }
                else
                {
                    this->simulate(true, true);
                }
            }
            else
            {
                this->handleExit(nullptr);
            }
            return true;
        }
        /*case OIS::KC_N:
        {
            if (GetAsyncKeyState(VK_LCONTROL) && nullptr != this->projectManager)
            {
                this->mainMenuBar->callNewProject();
            }
            return true;
        }*/
        case OIS::KC_O:
        {
            // ALT+O toggles the status bar - checked first and independent of any focused MyGUI widget.
            if (GetAsyncKeyState(VK_MENU))
            {
                this->toggleStatusBar();
                return true;
            }

            MyGUI::Widget* widget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();
            if (nullptr == widget)
            {
                if (GetAsyncKeyState(VK_LCONTROL) && nullptr != this->projectManager)
                {
                    this->projectManager->showFileOpenDialog("LoadProject", "*.scene");
                }
                return true;
            }
            break;
        }
        case OIS::KC_F5:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->createAllGameObjectsForShaderCacheGeneration(this->sceneManager);
            }
            NOWA::Core::getSingletonPtr()->getOgreRoot()->getRenderSystem()->validateDevice(true);

            return true;
        }
        case OIS::KC_F6:
        {
            NOWA::Core::getSingletonPtr()->dumpNodes(this->sceneManager->getRootSceneNode());
            return true;
        }
        case OIS::KC_F7:
        {
            NOWA::DeployResourceModule::getInstance()->createAndStartExecutable(NOWA::Core::getSingletonPtr()->getProjectName(), NOWA::Core::getSingletonPtr()->getSceneName());
            // NOWA::AppStateManager::getSingletonPtr()->pause();
            NOWA::Core::getSingletonPtr()->moveWindowToTaskbar();
            return true;
        }
        }
    }

    // Show components should work from anywhere on the screen, but clone objects etc. not if mouse is over a widget, because copy text would clone also a game object else...
    if (false == handled && true == validScene)
    {
        switch (keyEventRef.key)
        {
        case OIS::KC_C:
        {
            if (GetAsyncKeyState(VK_LCONTROL) && GetAsyncKeyState(VK_LSHIFT))
            {
                if (nullptr != this->componentsPanel)
                {
                    if (false == this->editorManager->getSelectionManager()->getSelectedGameObjects().empty())
                    {
                        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                        {
                            this->componentsPanel->showComponents(-1);
                        };
                        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::ShowComponents");
                    }
                }
                return true;
            }
            break;
        }
        }
    }

    MyGUI::Widget* widget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();
    if (false == handled && nullptr == widget && true == validScene)
    {
        switch (keyEventRef.key)
        {
        case OIS::KC_A: // Select all that matching the filter
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                auto affectedGameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectsFromCategory(this->activeCategory);
                for (size_t i = 0; i < affectedGameObjects.size(); i++)
                {
                    this->editorManager->getSelectionManager()->select(affectedGameObjects[i]->getId());
                }
                // Many game objects: the panel is only built on request (P), see mousePressed.
                this->clearPropertiesForNewSelection();

                return true;
            }
            break;
        }
        case OIS::KC_C:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                // Only clone if the mouse is in the scene and not in a property, that may be also copied
                this->cloneGameObjects();
                return true;
            }
            break;
        }
        case OIS::KC_T:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                this->buttonHit(this->translateModeCheck);
                return true;
            }
            break;
        }
        case OIS::KC_S:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                if (false == GetAsyncKeyState(VK_LSHIFT))
                {
                    this->buttonHit(this->scaleModeCheck);
                }
                else
                {
                    if (nullptr != this->projectManager)
                    {
                        this->projectManager->saveProject();
                        this->simulationWindow->setCaption(NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName());
                    }
                }
                return true;
            }
            break;
        }
        case OIS::KC_R:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                if (GetAsyncKeyState(VK_LSHIFT))
                {
                    this->buttonHit(this->rotate2ModeCheck);
                }
                else
                {
                    this->buttonHit(this->rotate1ModeCheck);
                }
                return true;
            }
            break;
        }
        case OIS::KC_Y:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                this->buttonHit(this->undoButton);
                return true;
            }
            break;
        }
        case OIS::KC_Z:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                this->buttonHit(this->redoButton);
                return true;
            }
            break;
        }
        case OIS::KC_SPACE:
        {
            if (GetAsyncKeyState(VK_LCONTROL))
            {
                this->buttonHit(this->playButton);
                return true;
            }
            break;
        }
        case OIS::KC_DELETE:
        {
            if (true == validScene)
            {
                this->removeGameObjects();
                return true;
            }
            break;
        }
        case OIS::KC_G:
        {
            // Camera rotation around the up axis of the selected game object (planets) on / off.
            // Attention: this was toggled by left Alt before. Alt is grid snapping while moving, so the mode got switched on unnoticed and the camera
            // suddenly rolled (e.g. 90 degrees around z for a game object rotated that way).
            if (GetAsyncKeyState(VK_LCONTROL) && GetAsyncKeyState(VK_LSHIFT))
            {
                this->togglePlanetCamera();
                return true;
            }
            break;
        }
        case OIS::KC_P:
        {
            // Properties of the selection (one or several game objects), see mousePressed.
            if (0 == GetAsyncKeyState(VK_LCONTROL))
            {
                this->showSelectedProperties();
                return true;
            }
            break;
        }
        case OIS::KC_TAB:
        {
            if (GetAsyncKeyState(KF_ALTDOWN))
            {
                NOWA::Core::getSingletonPtr()->moveWindowToTaskbar();
                return true;
            }
            break;
        }
        case OIS::KC_7:
        {
            // NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->showOgreNewtCollisionLines(true);
            this->showDebugCollisionLines(true);
            return true;
        }
        case OIS::KC_8:
        {
            // NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->showOgreNewtCollisionLines(false);
            this->showDebugCollisionLines(false);
            return true;
        }
        case OIS::KC_F9:
        {
            NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->debugDrawNavMesh(true);
            return true;
        }
        case OIS::KC_F10:
        {
            NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->debugDrawNavMesh(false);
            return true;
        }
        case OIS::KC_F11:
        {
            // NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->showOgreNewtCollisionLines(true);
            NOWA::Core::getSingletonPtr()->getOgreRenderWindow()->requestFullscreenSwitch(true, false, 0, 1920, 1080, 0, 0);
            return true;
        }
        }

        // Snapshot camera position when used pressed a camera key
        if (NOWA_K_CAMERA_LEFT == keyEventRef.key || NOWA_K_CAMERA_RIGHT == keyEventRef.key || NOWA_K_CAMERA_BACKWARD == keyEventRef.key || NOWA_K_CAMERA_FORWARD == keyEventRef.key || NOWA_K_CAMERA_UP == keyEventRef.key ||
            NOWA_K_CAMERA_DOWN == keyEventRef.key && (false == this->playerInControl))
        {
            this->editorManager->snapshotCameraPosition();
        }
    }

    return true;
}

bool DesignState::keyReleased(const OIS::KeyEvent& keyEventRef)
{
    // Prevent scene manipulation, when user does something in GUI
    /*
    MyGUI::Widget* widget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();
    if (nullptr != widget)
    {
        return true;
    }*/

    if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
    {
        return true;
    }
    switch (keyEventRef.key)
    {
    case OIS::KC_F4:
    {
        NOWA::Core::getSingletonPtr()->setPolygonMode(3);
        // this->camera->setPolygonMode(Ogre::PM_SOLID);
        break;
    }
    }

    if (true == validScene && nullptr != this->editorManager)
    {
        this->editorManager->handleKeyRelease(keyEventRef);
    }
    return true;
}

void DesignState::processUnbufferedKeyInput(Ogre::Real dt)
{
    const auto keyboard = NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard();

    if (keyboard->isKeyDown(OIS::KC_F4) && keyboard->isKeyDown(OIS::KC_LMENU))
    {
        bQuit = true;
        return;
    }

    if (NOWA::LuaConsole::getSingletonPtr() && NOWA::LuaConsole::getSingletonPtr()->isVisible())
    {
        return;
    }
}

void DesignState::processUnbufferedMouseInput(Ogre::Real dt)
{
}

bool DesignState::mouseMoved(const OIS::MouseEvent& evt)
{
    // Prevent scene manipulation, when user does something in GUI
    MyGUI::Widget* widget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();

    if (nullptr == widget)
    {
        // Check if mouse is at the top of the screen
        bool isNowAtTop = (evt.state.Y.abs <= TOP_THRESHOLD);

        // If mouse just entered or left the top region, reset timer
        if (isNowAtTop != this->isMouseAtTop && evt.state.buttonDown(OIS::MB_Left))
        {
            this->mouseTopTimer = 0.0f;
            this->isMouseAtTop = isNowAtTop;
        }
    }

    bool isSimulating = this->gameObjectController->getIsSimulating();
    if (false == isSimulating)
    {
        if (evt.state.buttonDown(OIS::MB_Middle))
        {
            int mX = evt.state.X.abs;
            int mY = evt.state.Y.abs;

            Ogre::MovableObject* movableObject = nullptr;
            Ogre::Item* item = nullptr;
            Ogre::Vector3 result = Ogre::Vector3::ZERO;
            Ogre::Real closestDistance = 0.0f;
            Ogre::Vector3 normal = Ogre::Vector3::ZERO;

            if (NOWA::MathHelper::getInstance()->getRaycastFromPoint(mX, mY, this->camera, NOWA::Core::getSingletonPtr()->getOgreRenderWindow(), this->selectQuery, result, (size_t&)movableObject, closestDistance, normal, nullptr, false))
            {
                this->selectedMovableObjectInfo = "GameObject: " + movableObject->getName() + " global pos: " + Ogre::StringConverter::toString(result) +
                                                  " local pos: " + Ogre::StringConverter::toString(result - movableObject->getParentNode()->_getDerivedPositionUpdated()) + " normal: " + Ogre::StringConverter::toString(normal);
            }
        }
    }

    if (nullptr != widget && false == isSimulating)
    {
        // If mouse wheel has been pressed, search for the scroll view in panel view parenting and simulate scrolling manually, because it does not work in MyGUI :(
        if (evt.state.Z.rel != 0)
        {
            // If the user was inside an editbox and scroll away, erase possible text selection
            /*MyGUI::TextBox* textBox = widget->castType<MyGUI::TextBox>(false);
            if (nullptr != textBox)
            {
                textBox->getSubWidgetText()->setTextSelection(0, 0);
            }*/

            MyGUI::ComboBox* comboBox = MyGUIHelper::getInstance()->findParentWidgetByType<MyGUI::ComboBox>(widget);
            if (nullptr != comboBox)
            {
                // If its a combo box, scrolling here would effect, that listbox list is scrolled and the panel
                // Note: widget->parent->parent->listbox->combobox
                return true;
            }
            MyGUI::TreeControl* treeControl = MyGUIHelper::getInstance()->findParentWidgetByType<MyGUI::TreeControl>(widget);
            if (nullptr != treeControl)
            {
                // If its a tree, scrolling here would effect, that tree list is scrolled and the panel
                return true;
            }
            MyGUI::ItemBox* itemBox = MyGUIHelper::getInstance()->findParentWidgetByType<MyGUI::ItemBox>(widget);
            if (nullptr != itemBox)
            {
                // If its an item, scrolling here would effect, that item list is scrolled and the panel
                return true;
            }

            MyGUI::ScrollView* scrollView = MyGUIHelper::getInstance()->findParentWidgetByType<MyGUI::ScrollView>(widget);

            if (nullptr != scrollView && nullptr != this->editorManager)
            {
                int scrollAmount = scrollView->getViewOffset().top + evt.state.Z.rel;

                NOWA::GraphicsModule::RenderCommand renderCommand = [this, scrollAmount, scrollView]()
                {
                    scrollView->setViewOffset(MyGUI::IntPoint(scrollView->getViewOffset().left, scrollAmount));
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::scroll");

                unsigned long id = -1;

                if (this->editorManager->getSelectionManager()->getSelectedGameObjects().size() > 0)
                {
                    id = this->editorManager->getSelectionManager()->getSelectedGameObjects().cbegin()->first;
                }

                MyGUIHelper::getInstance()->setScrollPosition(id, scrollAmount);
            }
        }
        return true;
    }

    if (true == validScene)
    {
        // Ctrl or Shift + mouse wheel: camera speed one step on the percent ladder per wheel event (counted per event, not polled per frame).
        // Not Ctrl in picker mode, there the wheel is the pick force of the Ctrl spring picker.
        if (0 != evt.state.Z.rel && nullptr != this->editorManager)
        {
            const bool shiftDown = 0 != GetAsyncKeyState(VK_LSHIFT);
            const bool ctrlDown = 0 != GetAsyncKeyState(VK_LCONTROL);
            if (true == shiftDown || (true == ctrlDown && NOWA::EditorManager::EDITOR_PICKER_MODE != this->editorManager->getManipulationMode()))
            {
                this->stepCameraSpeed(evt.state.Z.rel > 0 ? 1 : -1);
            }
        }

        if (nullptr != this->editorManager)
        {
            this->editorManager->handleMouseMove(evt);
        }
    }
    return true;
}

namespace
{
    // Sorted ids of the currently selected game objects. The selection is an unordered_map, so the ids are sorted to make two snapshots comparable.
    std::vector<unsigned long> getSortedSelectionIds(NOWA::EditorManager* editorManager)
    {
        std::vector<unsigned long> ids;
        if (nullptr == editorManager || nullptr == editorManager->getSelectionManager())
        {
            return ids;
        }

        const auto& selectedGameObjects = editorManager->getSelectionManager()->getSelectedGameObjects();
        ids.reserve(selectedGameObjects.size());
        for (const auto& entry : selectedGameObjects)
        {
            ids.push_back(entry.first);
        }
        std::sort(ids.begin(), ids.end());
        return ids;
    }
}

bool DesignState::mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
    NOWA_SELECT_TIMING_SCOPE("mousePressed total");
    if (OIS::MB_Left == id || OIS::MB_Right == id)
    {
        if (nullptr != this->editPopupMenu)
        {
            MyGUI::Widget* focusedWidget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();

            // Check if the focused widget is inside popupMenu
            bool isInsidePopup = false;
            while (focusedWidget)
            {
                if (focusedWidget == this->editPopupMenu)
                {
                    isInsidePopup = true;
                    break;
                }
                focusedWidget = focusedWidget->getParent();
            }

            // If no menu item has focus, hide the menu
            if (false == isInsidePopup)
            {
                this->editPopupMenu = nullptr;
            }
        }
    }

    bool isSimulating = this->gameObjectController->getIsSimulating();

    // Prevent scene manipulation, when user does something in GUI
    if (nullptr != NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget() /* && false == this->gameObjectController->getIsSimulating()*/)
    {
        if (true == MyGUIHelper::getInstance()->getCanMousePress())
        {

            // Gets the selected mygui widget and checks if it has some user data (with game object id and component index)
            const auto gameObjectData = MyGUIHelper::getInstance()->findWidgetGameObject(evt.state.X.abs, evt.state.Y.abs);

            if (false == isSimulating && OIS::MB_Left == id && true == std::get<0>(gameObjectData))
            {
                const auto selectedGameObjects = this->editorManager->getSelectionManager()->getSelectedGameObjects();
                const auto found = selectedGameObjects.find(std::get<1>(gameObjectData));
                // Prevents reseleciton of the same game object
                // if (true == selectedGameObjects.empty() || found == selectedGameObjects.cend())
                {
                    this->editorManager->getSelectionManager()->clearSelection();
                    this->editorManager->getSelectionManager()->select(std::get<1>(gameObjectData));

                    // Also scrolls down to component
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this, gameObjectData]()
                    {
                        this->propertiesPanel->showProperties(std::get<2>(gameObjectData));
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::mousePressed_showProperties");
                }
            }
        }
        else
        {
            MyGUIHelper::getInstance()->setCanMousePress(true);
        }

        if (false == this->gameObjectController->getIsSimulating())
        {
            NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(0.0f);
            NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(0.0f);
        }
        return true;
    }

    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);

    if (true == validScene)
    {
        // Attention: showProperties() rebuilds every widget of the properties panel and is the most expensive part of a mouse press.
        // It must only run when the selection really changed. Grabbing a gizmo axis (translate, rotate, scale) or clicking the already
        // selected game object again keeps the selection, but the former unconditional enqueueAndWait froze graphics and logic on every press.
        const std::vector<unsigned long> selectionIdsBeforePress = getSortedSelectionIds(this->editorManager);
        this->refreshPropertiesOnRelease = false;

        if (nullptr != this->editorManager)
        {
            // Snapshot camera orientation when used pressed the right mouse key
            if (evt.state.buttonDown(OIS::MB_Right))
            {
                this->editorManager->snapshotCameraOrientation();
            }

            // Same condition as in EditorManager::handleMousePress: A gizmo axis is grabbed, or the picker moves objects. The transform changes during the drag,
            // so the properties panel is refreshed once on release instead of on press.
            if (OIS::MB_Left == id && false == isSimulating)
            {
                const NOWA::EditorManager::eManipulationMode manipulationMode = this->editorManager->getManipulationMode();
                const bool gizmoGrabbed = NOWA::EditorManager::EDITOR_SELECT_MODE < manipulationMode && NOWA::EditorManager::EDITOR_ROTATE_MODE2 >= manipulationMode && NOWA::EditorManager::EDITOR_PICKER_MODE != manipulationMode &&
                                          NOWA::Gizmo::GIZMO_NONE < this->editorManager->getGizmo()->getState();
                this->refreshPropertiesOnRelease = true == gizmoGrabbed || NOWA::EditorManager::EDITOR_PICKER_MODE == manipulationMode;
            }

            {
                NOWA_SELECT_TIMING_SCOPE("handleMousePress");
                this->editorManager->handleMousePress(evt, id);
            }
        }

        this->selectionIdsAfterPress = getSortedSelectionIds(this->editorManager);

        if (this->editorManager->getSelectionManager()->getSelectedGameObjects().size() == 1)
        {
            this->selectedGameObject = this->editorManager->getSelectionManager()->getSelectedGameObjects().cbegin()->second.gameObject;
            this->selectedGameObjectId = this->editorManager->getSelectionManager()->getSelectedGameObjects().cbegin()->first;
        }
        else
        {
            this->selectedGameObject = nullptr;
            this->selectedGameObjectId = 0;
        }

        if (false == isSimulating)
        {
            if (id == OIS::MB_Middle)
            {
                if (this->editorManager->getSelectionManager()->getSelectedGameObjects().size() > 0)
                {
                    this->showContextMenu(evt.state.X.abs, evt.state.Y.abs);
                }
            }
        }

        if (false == this->gameObjectController->getIsSimulating() && false == this->bQuit && true == validScene)
        {
            if (id == OIS::MB_Left && nullptr != editorManager && this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_TERRAIN_MODIFY_MODE &&
                this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_TERRAIN_SMOOTH_MODE && this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_TERRAIN_PAINT_MODE)
            {
                // Attention: the properties panel was rebuilt on every new selection. showProperties is the heaviest part of a click, so selecting a
                // game object just to move it hung first. Now a new selection only empties the panel, it is built on a double click on the game object,
                // with the key P (also for several game objects, e.g. after a selection rectangle) or with 'Show properties' in the context menu.
                if (this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE)
                {
                    if (selectionIdsBeforePress != this->selectionIdsAfterPress)
                    {
                        this->clearPropertiesForNewSelection();
                    }

                    // Double click: the second click on the same single selected game object, quickly and at about the same place.
                    if (1 == this->selectionIdsAfterPress.size())
                    {
                        const long long nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
                        const unsigned long clickedId = this->selectionIdsAfterPress.front();
                        const bool isDoubleClick = clickedId == this->lastClickGameObjectId && nowMs - this->lastClickTimeMs <= 400 && std::abs(evt.state.X.abs - this->lastClickX) <= 6 && std::abs(evt.state.Y.abs - this->lastClickY) <= 6;
                        if (true == isDoubleClick)
                        {
                            this->showSelectedProperties();
                            // A third click starts a new double click
                            this->lastClickGameObjectId = 0;
                        }
                        else
                        {
                            this->lastClickGameObjectId = clickedId;
                            this->lastClickTimeMs = nowMs;
                            this->lastClickX = evt.state.X.abs;
                            this->lastClickY = evt.state.Y.abs;
                        }
                    }
                    else
                    {
                        this->lastClickGameObjectId = 0;
                    }
                }
            }
        }
    }

    return true;
}

bool DesignState::mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id)
{
    NOWA_SELECT_TIMING_SCOPE("mouseReleased total");
    this->selectedMovableObjectInfo.clear();

    // Prevent scene manipulation, when user does something in GUI
    MyGUI::Widget* widget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();
    if (nullptr != widget)
    {
        return true;
    }

    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setMoveCameraWeight(1.0f);
    NOWA::AppStateManager::getSingletonPtr()->getCameraManager()->setRotateCameraWeight(1.0f);

    if (nullptr != this->editorManager)
    {
        this->editorManager->handleMouseRelease(evt, id);
    }

    if (false == this->gameObjectController->getIsSimulating() && false == this->bQuit && true == validScene)
    {
        const bool isRelevantMouseButton = id == OIS::MB_Left && nullptr != this->editorManager && this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_TERRAIN_MODIFY_MODE &&
                                           this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_TERRAIN_SMOOTH_MODE && this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_TERRAIN_PAINT_MODE;

        if (true == isRelevantMouseButton)
        {
            // Rebuild the properties panel only, if the selection changed on release (selection rectangle). Only when no mesh is modified, same as in mousePressed.
            // Attention: A gizmo drag or picker drag changes only the transform of the selection. Rebuilding every widget of the panel for that hang on each release.
            // Instead only the position, orientation and scale edit boxes get the new values. Several selected game objects show the transform relative ("0 0 0"),
            // so there is nothing to update for them.
            if (this->editorManager->getManipulationMode() != NOWA::EditorManager::EDITOR_MESH_MODIFY_MODE)
            {
                const std::vector<unsigned long> selectionIdsAfterRelease = getSortedSelectionIds(this->editorManager);
                if (selectionIdsAfterRelease != this->selectionIdsAfterPress)
                {
                    // Selection rectangle: the panel is only emptied, P shows the properties of all selected game objects.
                    this->clearPropertiesForNewSelection();
                }
                else if (true == this->refreshPropertiesOnRelease)
                {
                    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
                    {
                        this->propertiesPanel->refreshTransformValues();
                    };
                    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "DesignState::mouseReleased_refreshTransformValues");
                }
                this->selectionIdsAfterPress = selectionIdsAfterRelease;
            }
            this->refreshPropertiesOnRelease = false;

            if (true == MyGUIHelper::getInstance()->isIdPairingActive())
            {
                // When id to edit box pairing is active, pair the id
                auto& selectedGameObjects = this->editorManager->getSelectionManager()->getSelectedGameObjects();
                if (1 == selectedGameObjects.size())
                {
                    const unsigned long gameObjectId = selectedGameObjects.cbegin()->first;
                    MyGUIHelper::getInstance()->pairIdWithEditBox(Ogre::StringConverter::toString(gameObjectId));
                }
            }

            MyGUIHelper::getInstance()->clearIdPairing();
        }
    }
    return true;
}

bool DesignState::axisMoved(const OIS::JoyStickEvent& evt, int axis)
{
    // int abs = evt.state.mAxes[axis].abs;
    // int rel = evt.state.mAxes[axis].rel; // is always 0
    // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Axis " + Ogre::StringConverter::toString(axis));

    // switch (axis)
    //{
    // case 0: //Forward/Back pitch up + /pitch down -
    //	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Pitch Abs " + Ogre::StringConverter::toString(abs));
    //	break;
    // case 1: //Turn right + /left -
    //	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Yaw Abs " + Ogre::StringConverter::toString(abs));
    //	break;
    // case 2: //Swivel right + / left -
    //	Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Swivel Abs " + Ogre::StringConverter::toString(abs));
    //	break;
    //	//case 3: //Left
    //		//joyAxes.swivelL=x;
    //	//break;
    // }

    return true;
}

bool DesignState::povMoved(const OIS::JoyStickEvent& evt, int pov)
{
    // this code goes in the function calls of the joysticks, axisMoved, buttonPressed, buttonReleassed, etc.
    // the variable joyID gets the id number as follows, 0 - for the first input device(joystick one), 1 - second device(joystick two), an so on..
    // const OIS::Object* mJoyObj = evt.device;
    // unsigned int joyID = mJoyObj->getID();
    // Identfy which joystick has been handled

    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Vendor: " + evt.device->vendor() + ". POV" + Ogre::StringConverter::toString(pov));

    if (evt.state.mPOV[pov].direction & OIS::Pov::North) // Going up
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: North");
    }
    else if (evt.state.mPOV[pov].direction & OIS::Pov::South) // Going down
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: South");
    }

    if (evt.state.mPOV[pov].direction & OIS::Pov::East) // Going right
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: East");
    }
    else if (evt.state.mPOV[pov].direction & OIS::Pov::West) // Going left
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: West");
    }

    if (evt.state.mPOV[pov].direction == OIS::Pov::Centered) // stopped/centered out
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Centered");
    }

    if (evt.state.mPOV[pov].direction & OIS::Pov::NorthEast) // Going right
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: North-East");
    }
    else if (evt.state.mPOV[pov].direction & OIS::Pov::SouthEast) // Going left
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: South-East");
    }

    if (evt.state.mPOV[pov].direction & OIS::Pov::NorthWest) // Going right
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: North-West");
    }
    else if (evt.state.mPOV[pov].direction & OIS::Pov::SouthWest) // Going left
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: South-West");
    }

    return true;
}

bool DesignState::vector3Moved(const OIS::JoyStickEvent& evt, int index)
{
    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
        "[DesignState]: vector3Moved Vendor: " + evt.device->vendor() + ". Orientation" + Ogre::StringConverter::toString(Ogre::Vector3(evt.state.mVectors[index].x, evt.state.mVectors[index].y, evt.state.mVectors[index].z)));

    return false;
}

bool DesignState::buttonPressed(const OIS::JoyStickEvent& evt, int button)
{
    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: Button " + Ogre::StringConverter::toString(button) + " pressed");

    switch (button)
    {
    case 0:

        break;

    case 2:

        break;
    }

    return true;
}

bool DesignState::buttonReleased(const OIS::JoyStickEvent& evt, int button)
{
    return true;
}

bool DesignState::sliderMoved(const OIS::JoyStickEvent& evt, int index)
{
    return true;
}
