#include "NOWAPrecompiled.h"
#include "MainMenuBar.h"
#include "FileSystemInfo/FileSystemInfo.h"
// #include "FileSystemInfo/SettingsManager.h"

#include "GuiEvents.h"
#include "MyGUIHelper.h"
#include "ProjectManager.h"
#include "main/EventManager.h"

#include "gameobject/PlayerControllerComponents.h"
#include "modules/OgreNewtModule.h"
#include "modules/OgreRecastModule.h"

#include "Animation/OgreSkeletonInstance.h"
#include "OgreHlmsPbsDatablock.h"
#include "OgreSubItem.h"
#include "OgreSubMesh2.h"
#include "Vao/OgreVertexArrayObject.h"
#include "Vao/OgreVertexBufferPacked.h"

#include "../res/resource.h"
#include "RecentFilesManager.h"
#include <set>
#include <shellapi.h>
#include <windows.h>

namespace
{
    const short START_INDEX = 20;
    // Own id outside of the running menu ids, so that no other menu id moves
    const short ADD_MESHES_MENU_ID = 100;
}

MainMenuBar::MainMenuBar(ProjectManager* projectManager, MyGUI::Widget* _parent) :
    wraps::BaseLayout("MainMenu.layout", _parent),
    projectManager(projectManager),
    configPanel(nullptr),
    mainMenuBar(nullptr),
    fileMenuItem(nullptr),
    editMenuItem(nullptr),
    cameraMenuItem(nullptr),
    utilitiesMenuItem(nullptr),
    simulationMenuItem(nullptr),
    helpMenuItem(nullptr),
    analysisWindow(nullptr),
    deployWindow(nullptr),
    luaAnalysisWindow(nullptr),
    keyEdit(nullptr),
    resultLabel(nullptr),
    luaErrorEdit(nullptr),
    errorCount(0),
    luaAnalysisButton(nullptr),
    luaErrorFirstTime(true),
    luaApiButton(nullptr),
    luaApiWindow(nullptr),
    luaApiTree(nullptr),
    luaApiSearchEdit(nullptr),
    meshSearchCombo(nullptr),
    simulationWindow(nullptr),
    aboutWindow(nullptr),
    sceneDescriptionWindow(nullptr),
    createComponentPluginWindow(nullptr),
    cPlusPlusComponentGenerator(nullptr),
    bDrawNavigationMesh(false),
    bDrawCollisionLines(false),
    bTestSelectedGameObjects(false),
    pluginNameEdit(nullptr),
    ogreLogWindow(nullptr),
    ogreLogEdit(nullptr),
    ogreLogButton(nullptr),
    ogreLogCount(0),
    ogreLogFirstTime(true),
    addMeshesWindow(nullptr),
    addMeshesScrollView(nullptr),
    addMeshesResultLabel(nullptr)
{
    assignWidget(this->mainMenuBar, "mainMenuBar");
    assignWidget(this->fileMenuItem, "fileMenuItem");
    assignWidget(this->editMenuItem, "editMenuItem");
    assignWidget(this->cameraMenuItem, "cameraMenuItem");
    assignWidget(this->utilitiesMenuItem, "utilitiesMenuItem");
    assignWidget(this->simulationMenuItem, "simulationMenuItem");
    assignWidget(this->helpMenuItem, "helpMenuItem");

    // Init recent files manager
    new RecentFilesManager();
    RecentFilesManager::getInstance().initialise();

    unsigned int id = 0;

    // Create file items
    {
        MyGUI::MenuControl* fileMenuControl = this->fileMenuItem->createItemChild();
        MyGUI::MenuItem* menuItem = fileMenuControl->addItem("newMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{New}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("openMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{Open}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("saveMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{Save}");
        menuItem->setEnabled(false);
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("saveAsMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{SaveAs}");
        menuItem->setEnabled(false);
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("settingsMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{Settings}");
        menuItem->setEnabled(false);
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("createComponentPluginMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{CreateComponentPlugin}");
        menuItem->setEnabled(true);
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("createCPlusPlusMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{CreateCPlusPlusProject}");
        menuItem->setEnabled(true);
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("openLogMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{OpenLog}");
        menuItem->setEnabled(true);
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("copySceneMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{CopyScene}");
        menuItem->setEnabled(true);
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("Separator", MyGUI::MenuItemType::Separator);

        this->recentFileItem[0] = fileMenuControl->addItem("recentFileMenuItem1", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[0]->setCaption("--");
        this->recentFileItem[0]->hideItemChild();
        this->recentFileItem[0]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[1] = fileMenuControl->addItem("recentFileMenuItem2", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[1]->setCaption("--");
        this->recentFileItem[1]->hideItemChild();
        this->recentFileItem[1]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[2] = fileMenuControl->addItem("recentFileMenuItem3", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[2]->setCaption("--");
        this->recentFileItem[2]->hideItemChild();
        this->recentFileItem[2]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[3] = fileMenuControl->addItem("recentFileMenuItem4", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[3]->setCaption("--");
        this->recentFileItem[3]->hideItemChild();
        this->recentFileItem[3]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[4] = fileMenuControl->addItem("recentFileMenuItem5", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[4]->setCaption("--");
        this->recentFileItem[4]->hideItemChild();
        this->recentFileItem[4]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[5] = fileMenuControl->addItem("recentFileMenuItem6", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[5]->setCaption("--");
        this->recentFileItem[5]->hideItemChild();
        this->recentFileItem[5]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[6] = fileMenuControl->addItem("recentFileMenuItem7", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[6]->setCaption("--");
        this->recentFileItem[6]->hideItemChild();
        this->recentFileItem[6]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[7] = fileMenuControl->addItem("recentFileMenuItem8", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[7]->setCaption("--");
        this->recentFileItem[7]->hideItemChild();
        this->recentFileItem[7]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[8] = fileMenuControl->addItem("recentFileMenuItem9", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[8]->setCaption("--");
        this->recentFileItem[8]->hideItemChild();
        this->recentFileItem[8]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        this->recentFileItem[9] = fileMenuControl->addItem("recentFileMenuItem10", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        this->recentFileItem[9]->setCaption("--");
        this->recentFileItem[9]->hideItemChild();
        this->recentFileItem[9]->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = fileMenuControl->addItem("Separator", MyGUI::MenuItemType::Separator);

        menuItem = fileMenuControl->addItem("closeMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{Close}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
    }

    // Create Edit items
    {
        MyGUI::MenuControl* editMenuControl = this->editMenuItem->createItemChild();
        MyGUI::MenuItem* menuItem = editMenuControl->addItem("saveGroupMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{SaveGroup}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("loadGroupMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{LoadGroup}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("loadMeshResourcesMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{AddMeshResources}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("openProjectFolderMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{OpenProjectFolder}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("startGameMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{StartGame}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("Separator", MyGUI::MenuItemType::Separator, Ogre::StringConverter::toString(id++));

        menuItem = editMenuControl->addItem("undoMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{Undo}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("redoMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{Redo}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("selectionUndoMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{SelectionUndo}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = editMenuControl->addItem("selectionRedoMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{SelectionRedo}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
    }

    // Create Camera items
    {
        MyGUI::MenuControl* cameraMenuControl = this->cameraMenuItem->createItemChild();
        MyGUI::MenuItem* menuItem = cameraMenuControl->addItem("frontViewMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{FrontView}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("topViewMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{TopView}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("backViewMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{BackView}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("bottomViewMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{BottomView}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("leftViewMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{LeftView}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("rightViewMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{RightView}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("Separator", MyGUI::MenuItemType::Separator);

        menuItem = cameraMenuControl->addItem("cameraUndoMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{CameraUndo}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("cameraRedoMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{CameraRedo}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("Separator", MyGUI::MenuItemType::Separator);

        menuItem = cameraMenuControl->addItem("rendeSolidMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{RenderSolid}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("renderWireFrameMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{RenderWireframe}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = cameraMenuControl->addItem("renterPointsMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{RenderPoints}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
    }

    // Create Utilities items
    {
        MyGUI::MenuControl* utilitiesMenuControl = this->utilitiesMenuItem->createItemChild();
        MyGUI::MenuItem* menuItem = utilitiesMenuControl->addItem("sceneAnalysisMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{SceneAnalysis}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("deployMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{Deploy}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("luaAnalysisMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("Lua Errors");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("luaApiMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("Lua Api");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("openAllLuaScripts", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{OpenAllLuaScripts}");
        menuItem->hideItemChild();
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("drawNavigationMeshMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{DrawNavigationMesh}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("drawCollisionLinesMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{DrawCollisionLines}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("optimizeSceneMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{OptimizeScene}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("toggleMyGuiVisibilityMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{ToggleMyGuiComponents}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = utilitiesMenuControl->addItem("ogreLogMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{EngineWarnings}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        // Fixed id, not id++: the ids of the simulation and help menu stay as they are
        menuItem = utilitiesMenuControl->addItem("addMeshesMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(ADD_MESHES_MENU_ID));
        menuItem->setCaption("Add Meshes");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
    }

    // Create Simulation items
    {
        MyGUI::MenuControl* simulationMenuControl = this->simulationMenuItem->createItemChild();

        MyGUI::MenuItem* menuItem = simulationMenuControl->addItem("controlSelectedPlayerMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{ControlSelectedPlayer}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = simulationMenuControl->addItem("testSelectedGameObjectsMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->setCaptionWithReplacing("#{TestSelectedGameObjects}");
        menuItem->hideItemChild();
        menuItem->setEnabled(false);
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
    }

    // Create Help items
    {
        MyGUI::MenuControl* helpMenuControl = this->helpMenuItem->createItemChild();
        MyGUI::MenuItem* menuItem = helpMenuControl->addItem("aboutMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->hideItemChild();
        menuItem->setCaptionWithReplacing("#{About}");
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = helpMenuControl->addItem("sceneDescriptionMenuItem", MyGUI::MenuItemType::Normal, Ogre::StringConverter::toString(id++));
        menuItem->hideItemChild();
        menuItem->setCaptionWithReplacing("#{SceneDescription}");
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

        menuItem = helpMenuControl->addItem("luaWikiMenuItem", MyGUI::MenuItemType::Normal,
            Ogre::StringConverter::toString(id++)); // id becomes 55
        menuItem->hideItemChild();
        menuItem->setCaption("Lua Wiki"); // or use a locale key
        menuItem->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
    }

    this->updateRecentFilesMenu();

    this->mainMenuBar->eventMenuCtrlAccept += newDelegate(this, &MainMenuBar::notifyPopupMenuAccept);
    this->fileMenuItem->eventMouseButtonClick += newDelegate(this, &MainMenuBar::buttonHit);
    this->editMenuItem->eventMouseButtonClick += newDelegate(this, &MainMenuBar::buttonHit);

    this->configPanel = new ConfigPanel(this->projectManager, MyGUI::FloatCoord(0.0f, 0.03f, 0.2f, 0.93f));
    this->configPanel->setVisible(false);

    this->enableMenuEntries(false);

    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleProjectManipulation), EventDataProjectManipulation::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleSceneValid), EventDataSceneValid::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleProjectEncoded), NOWA::EventDataProjectEncoded::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleLuaError), NOWA::EventDataPrintLuaError::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleSceneInvalid), EventDataSceneInvalid::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleNavMeshBusy), NOWA::EventDataNavMeshBusy::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->addListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleOgreLog), NOWA::EventDataPrintOgreLog::getStaticEventType());
}

MainMenuBar::~MainMenuBar()
{
    // Threadsafe from the outside
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleProjectManipulation), EventDataProjectManipulation::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleSceneValid), EventDataSceneValid::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleProjectEncoded), NOWA::EventDataProjectEncoded::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleLuaError), NOWA::EventDataPrintLuaError::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleSceneInvalid), EventDataSceneInvalid::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleNavMeshBusy), NOWA::EventDataNavMeshBusy::getStaticEventType());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->removeListener(fastdelegate::MakeDelegate(this, &MainMenuBar::handleOgreLog), NOWA::EventDataPrintOgreLog::getStaticEventType());

    MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->analysisWidgets);
    MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->deployWidgets);
    MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->luaAnalysisWidgets);
    MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->aboutWindowWidgets);
    MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->sceneDescriptionWindowWidgets);
    MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->createComponentPluginWindowWidgets);
    MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->ogreLogWidgets);

    if (nullptr != this->addMeshesWindow)
    {
        // The children go with the window
        MyGUI::Gui::getInstancePtr()->destroyWidget(this->addMeshesWindow);
        this->addMeshesWindow = nullptr;
    }

    if (nullptr != this->cPlusPlusComponentGenerator)
    {
        MyGUI::LayoutManager::getInstancePtr()->unloadLayout(this->componentPluginWindowWidgets);

        delete this->cPlusPlusComponentGenerator;
        this->cPlusPlusComponentGenerator = nullptr;
    }

    if (nullptr != this->configPanel)
    {
        this->configPanel->destroyContent();
        delete this->configPanel;
        this->configPanel = nullptr;
    }

    RecentFilesManager::getInstance().shutdown();
    delete RecentFilesManager::getInstancePtr();
}

void MainMenuBar::enableMenuEntries(bool enable)
{
    if (true == NOWA::Core::getSingletonPtr()->isProjectEncoded())
    {
        boost::shared_ptr<NOWA::EventDataFeedback> eventDataFeedback(new NOWA::EventDataFeedback(false, "#{EncodedReadonly}"));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataFeedback);
    }

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, enable]()
    {
        this->fileMenuItem->getItemChild()->getItemAt(SAVE)->setEnabled(enable && !NOWA::Core::getSingletonPtr()->isProjectEncoded());    // save
        this->fileMenuItem->getItemChild()->getItemAt(SAVE_AS)->setEnabled(enable && !NOWA::Core::getSingletonPtr()->isProjectEncoded()); // save as
        this->fileMenuItem->getItemChild()->getItemAt(SETTINGS)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(COPY_SCENE)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(COPY_SCENE)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(CREATE_CPLUS_PLUS_PROJECT)->setEnabled(enable);

        this->editMenuItem->getItemChild()->getItemAt(SAVE_GROUP)->setEnabled(enable);          // save group
        this->editMenuItem->getItemChild()->getItemAt(LOAD_GROUP)->setEnabled(enable);          // load group
        this->editMenuItem->getItemChild()->getItemAt(LOAD_MESH_RESOURCE)->setEnabled(enable);  // load mesh resource
        this->editMenuItem->getItemChild()->getItemAt(OPEN_PROJECT_FOLDER)->setEnabled(enable); // open project folder
        this->editMenuItem->getItemChild()->getItemAt(START_GAME)->setEnabled(enable);          // start game

        this->editMenuItem->getItemChild()->getItemAt(UNDO)->setEnabled(enable);           // undo
        this->editMenuItem->getItemChild()->getItemAt(REDO)->setEnabled(enable);           // redo
        this->editMenuItem->getItemChild()->getItemAt(SELECTION_UNDO)->setEnabled(enable); // selection undo
        this->editMenuItem->getItemChild()->getItemAt(SELECTION_REDO)->setEnabled(enable); // selection redo

        this->cameraMenuItem->getItemChild()->getItemAt(0)->setEnabled(enable); // camera views
        this->cameraMenuItem->getItemChild()->getItemAt(1)->setEnabled(enable); // camera views
        this->cameraMenuItem->getItemChild()->getItemAt(2)->setEnabled(enable); // camera views
        this->cameraMenuItem->getItemChild()->getItemAt(3)->setEnabled(enable); // camera views
        this->cameraMenuItem->getItemChild()->getItemAt(4)->setEnabled(enable); // camera views
        this->cameraMenuItem->getItemChild()->getItemAt(5)->setEnabled(enable); // camera views
        this->cameraMenuItem->getItemChild()->getItemAt(7)->setEnabled(enable); // camera undo
        this->cameraMenuItem->getItemChild()->getItemAt(8)->setEnabled(enable); // camera redo

        this->utilitiesMenuItem->getItemChild()->getItemAt(0)->setEnabled(enable); // scene analysis
        this->utilitiesMenuItem->getItemChild()->getItemAt(1)->setEnabled(enable); // deploy
        this->utilitiesMenuItem->getItemChild()->getItemAt(2)->setEnabled(enable); // lua analysis
        this->utilitiesMenuItem->getItemChild()->getItemAt(3)->setEnabled(enable); // lua api
        this->utilitiesMenuItem->getItemChild()->getItemAt(4)->setEnabled(enable); // open all lua scripts                                                                                              // mesh utils
        this->utilitiesMenuItem->getItemChild()->getItemAt(5)->setEnabled(enable && nullptr != NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->getOgreRecast()); // Draw navigation mesh
        this->utilitiesMenuItem->getItemChild()->getItemAt(6)->setEnabled(enable);                                                                                                // Draw Collision Lines
        this->utilitiesMenuItem->getItemChild()->getItemAt(7)->setEnabled(enable);                                                                                                // Optimize scene
        this->utilitiesMenuItem->getItemChild()->getItemAt(8)->setEnabled(enable);                                                                                                // Toggle MyGUI Components
        this->utilitiesMenuItem->getItemChild()->getItemAt(9)->setEnabled(enable);                                                                                                // Engine Warnings
        this->utilitiesMenuItem->getItemChild()->getItemAt(10)->setEnabled(enable);                                                                                               // Add Meshes

        this->simulationMenuItem->getItemChild()->getItemAt(0)->setEnabled(enable); // control selected player
        this->simulationMenuItem->getItemChild()->getItemAt(1)->setEnabled(enable); // test selected game objects
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::enableMenuEntries");
}

void MainMenuBar::enableFileMenu(bool enable)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, enable]()
    {
        this->fileMenuItem->getItemChild()->getItemAt(NEW)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(OPEN)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(SAVE)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(SAVE_AS)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(SETTINGS)->setEnabled(enable);
        this->fileMenuItem->getItemChild()->getItemAt(COPY_SCENE)->setEnabled(enable);

        const RecentFilesManager::VectorUString& recentFiles = RecentFilesManager::getInstance().getRecentFiles();
        if (!recentFiles.empty())
        {
            size_t index = 0;
            for (RecentFilesManager::VectorUString::const_iterator iter = recentFiles.begin(); iter != recentFiles.end(); ++iter, ++index)
            {
                this->recentFileItem[index]->setEnabled(enable);
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::enableFileMenu");
}

void MainMenuBar::setVisible(bool visible)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, visible]()
    {
        this->mainMenuBar->setVisible(visible);
        this->fileMenuItem->setVisible(visible);
        this->editMenuItem->setVisible(visible);
        this->cameraMenuItem->setVisible(visible);
        this->utilitiesMenuItem->setVisible(visible);
        this->simulationMenuItem->setVisible(visible);
        this->helpMenuItem->setVisible(visible);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::setVisible");
}

void MainMenuBar::callNewProject(void)
{
    boost::shared_ptr<EventDataSceneValid> eventDataSceneInvalid(new EventDataSceneValid(false));
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneInvalid);

    this->configPanel->callForSettings(false);
    this->configPanel->setVisible(true);
}

void MainMenuBar::clearLuaErrors(void)
{
    this->luaErrors.clear();
    this->luaErrorFirstTime = true;
    this->errorCount = 0;

    if (nullptr != this->simulationWindow)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->updateSimulationWindowCaption();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::clearLuaErrors");
    }
}

bool MainMenuBar::hasLuaErrors(void)
{
    return this->errorCount > 0;
}

void MainMenuBar::notifyPopupMenuAccept(MyGUI::MenuControl* sender, MyGUI::MenuItem* item)
{
    Ogre::String id = item->getItemId();
    unsigned int index = Ogre::StringConverter::parseUnsignedInt(id);

    switch (index)
    {
    case 0: // New
    {
        this->callNewProject();
        break;
    }
    case 1: // Open
    {
        this->projectManager->showFileOpenDialog("LoadProject", "*.scene");
        break;
    }
    case SAVE: // Save
    {
        this->projectManager->saveProject();
        this->updateRecentFilesMenu();
        break;
    }
    case SAVE_AS: // Save As
    {
        this->projectManager->showFileSaveDialog("SaveProject", "*.scene", NOWA::Core::getSingletonPtr()->getCurrentProjectPath());
        this->updateRecentFilesMenu();
        break;
    }
    case SETTINGS: // Settings
    {
        this->drawCollisionLines(false);
        this->drawNavigationMap(false);

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->configPanel->setVisible(true);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::notifyPopupMenuAccept configpanel visible");

        this->configPanel->callForSettings(true);
        // Apply settings from loaded project
        this->configPanel->applySettings();
        break;
    }
    case CREATE_COMPONENT_PLUGIN:
    {
        this->showComponentPlugin();
        break;
    }
    case CREATE_CPLUS_PLUS_PROJECT:
    {
        NOWA::DeployResourceModule::getInstance()->createCPlusPlusProject(this->projectManager->getProjectParameter().projectName, this->projectManager->getProjectParameter().sceneName);
        break;
    }
    case OPEN_LOG:
    {
        NOWA::DeployResourceModule::getInstance()->openLog();
        break;
    }
    case COPY_SCENE:
    {
        this->projectManager->showFileSaveDialog("CopyScene", "*.scene", this->projectManager->getProjectParameter().projectName);
        break;
    }
    case 9:  // Recent file 1
    case 10: // Recent file 2
    case 11: // Recent file 3
    case 12: // Recent file 4
    case 13: // Recent file 5
    case 14: // Recent file 6
    case 15: // Recent file 7
    case 16: // Recent file 8
    case 17: // Recent file 9
    case 18: // Recent file 10
    {
        if (Ogre::String("--") != item->getCaption().asUTF8())
        {
            boost::shared_ptr<EventDataSceneValid> eventDataSceneValid(new EventDataSceneValid(false));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataSceneValid);
            Ogre::String name = item->getCaption();
            this->projectManager->loadProject(name, index - 9);
            RecentFilesManager::getInstance().setActiveFile(name);
            this->updateRecentFilesMenu();
        }
        break;
    }

    case 19: // Close
    {
        boost::shared_ptr<EventDataExit> eventDataExit(new EventDataExit());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataExit);
        break;
    }
    case SAVE_GROUP + START_INDEX: // Save Group
    {
        this->projectManager->showFileSaveDialog("SaveGroup", "*.group");
        break;
    }
    case LOAD_GROUP + START_INDEX: // Load Group
    {
        this->projectManager->showFileOpenDialog("LoadGroup", "*.group");
        break;
    }
    case LOAD_MESH_RESOURCE + START_INDEX: // Add Mesh Resources
    {
        this->projectManager->showFileOpenDialog("AddMeshResources", "");
        break;
    }
    case OPEN_PROJECT_FOLDER + START_INDEX: // Open project folder
    {
        NOWA::Core::getSingletonPtr()->openFolder(NOWA::Core::getSingletonPtr()->getCurrentProjectPath());
        break;
    }
    case START_GAME + START_INDEX: // Start game
    {
        if (NOWA::DeployResourceModule::getInstance()->startGame(NOWA::Core::getSingletonPtr()->getProjectName()))
        {
            NOWA::Core::getSingletonPtr()->moveWindowToTaskbar();
        }
        else
        {
            boost::shared_ptr<NOWA::EventDataFeedback> eventDataFeedback(new NOWA::EventDataFeedback(false, "#{StartGameFailed}"));
            NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataFeedback);
        }
        break;
    }
    case UNDO + START_INDEX: // Undo
    {
        this->projectManager->getEditorManager()->undo();

        boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);
        break;
    }
    case REDO + START_INDEX: // Redo
    {
        this->projectManager->getEditorManager()->redo();

        boost::shared_ptr<NOWA::EventDataRefreshGui> eventDataRefreshPropertiesPanel(new NOWA::EventDataRefreshGui());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshPropertiesPanel);

        boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);
        break;
    }
    case SELECTION_UNDO + START_INDEX: // Selection Undo
    {
        this->projectManager->getEditorManager()->getSelectionManager()->selectionUndo();
        break;
    }
    case SELECTION_REDO + START_INDEX: // Selection Redo
    {
        this->projectManager->getEditorManager()->getSelectionManager()->selectionRedo();
        break;
    }
    case 30: // Front View
    {
        this->projectManager->getEditorManager()->setCameraView(NOWA::EditorManager::EDITOR_CAMERA_VIEW_FRONT);
        break;
    }
    case 31: // TOP View
    {
        this->projectManager->getEditorManager()->setCameraView(NOWA::EditorManager::EDITOR_CAMERA_VIEW_TOP);
        break;
    }
    case 32: // Back View
    {
        this->projectManager->getEditorManager()->setCameraView(NOWA::EditorManager::EDITOR_CAMERA_VIEW_BACK);
        break;
    }
    case 33: // Bottom View
    {
        this->projectManager->getEditorManager()->setCameraView(NOWA::EditorManager::EDITOR_CAMERA_VIEW_BOTTOM);
        break;
    }
    case 34: // Left View
    {
        this->projectManager->getEditorManager()->setCameraView(NOWA::EditorManager::EDITOR_CAMERA_VIEW_LEFT);
        break;
    }
    case 35: // Right View
    {
        this->projectManager->getEditorManager()->setCameraView(NOWA::EditorManager::EDITOR_CAMERA_VIEW_RIGHT);
        break;
    }
    case 36: // Camera Undo
    {
        this->projectManager->getEditorManager()->cameraUndo();
        break;
    }
    case 37: // Camera Redo
    {
        this->projectManager->getEditorManager()->cameraRedo();
        break;
    }
    case 38: // Render Solid
    {
        NOWA::Core::getSingletonPtr()->setPolygonMode(3);
        break;
    }
    case 39: // Render Wireframe
    {
        NOWA::Core::getSingletonPtr()->setPolygonMode(2);
        break;
    }
    case 40: // Render Points
    {
        // Does not work, do not know why
        NOWA::Core::getSingletonPtr()->setPolygonMode(1);
        break;
    }
    case 41: // Scene analysis
    {
        this->showAnalysisWindow();
        break;
    }
    case 42: // Deploy
    {
        this->showDeployWindow();
        break;
    }
    case 43: // Lua Analysis
    {
        this->showLuaAnalysisWindow();
        break;
    }
    case 44: // Lua Api
    {
        this->showLuaApiWindow();
        break;
    }
    case 45: // Open all lua scripts
    {
        this->openAllLuaScripts();
        break;
    }
    case 46: // Draw Navigation Mesh
    {
        this->bDrawNavigationMesh = !this->bDrawNavigationMesh;
        this->drawNavigationMap(this->bDrawNavigationMesh);
        break;
    }
    case 47: // Draw Collision Lines
    {
        this->bDrawCollisionLines = !this->bDrawCollisionLines;
        this->drawCollisionLines(this->bDrawCollisionLines);
        break;
    }
    case 48: // Optimize scene
    {
        this->projectManager->getEditorManager()->optimizeScene();
        break;
    }
    case 49: // Toggle MyGUI Components
    {
        this->bToggleMyGUIComponents = !this->bToggleMyGUIComponents;
        this->toggleMyGUIComponents(this->bToggleMyGUIComponents);
        break;
    }
    case 50: // Engine Warnings
    {
        this->showOgreLogWindow();
        break;
    }
    case 51: // Control selected player
    {
        for (auto it = this->projectManager->getEditorManager()->getSelectionManager()->getSelectedGameObjects().begin(); it != this->projectManager->getEditorManager()->getSelectionManager()->getSelectedGameObjects().end(); ++it)
        {
            auto PlayerControllerComponent = NOWA::makeStrongPtr(it->second.gameObject->getComponent<NOWA::PlayerControllerComponent>());
            if (nullptr != PlayerControllerComponent)
            {
                NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->activatePlayerController(true, it->second.gameObject->getId(), true);
            }
        }
        break;
    }
    case 52: // Test selected game objects
    {
        this->bTestSelectedGameObjects = !this->bTestSelectedGameObjects;
        this->activateTestSelectedGameObjects(this->bTestSelectedGameObjects);
        boost::shared_ptr<EventDataTestSelectedGameObjects> eventDataTestSelectedGameObjects(new EventDataTestSelectedGameObjects(this->bTestSelectedGameObjects));
        NOWA::AppStateManager::getSingletonPtr()->getEventManager()->triggerEvent(eventDataTestSelectedGameObjects);
        break;
    }
    case 53: // About
    {
        this->showAboutWindow();
        break;
    }
    case 54: // Scene description
    {
        this->showSceneDescriptionWindow();
        break;
    }
    case 55: // Lua Wiki
    {
        this->showLuaWikiWindow();
        break;
    }
    case ADD_MESHES_MENU_ID: // Add Meshes
    {
        this->showAddMeshesWindow();
        break;
    }
    }
}

void MainMenuBar::buttonHit(MyGUI::Widget* sender)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, sender]()
    {
        if ("analysisOkButton" == sender->getName())
        {
            this->analysisWindow->setVisible(false);
        }
        else if ("deployCloseButton" == sender->getName())
        {
            this->deployWindow->setVisible(false);
        }
        else if (this->luaAnalysisButton == sender)
        {
            this->luaAnalysisWindow->setVisible(false);
        }
        else if (this->luaApiButton == sender)
        {
            this->luaApiWindow->setVisible(false);
        }
        else if ("aboutOkButton" == sender->getName())
        {
            this->aboutWindow->setVisible(false);
        }
        else if ("sceneDescriptionOkButton" == sender->getName())
        {
            this->sceneDescriptionWindow->setVisible(false);
        }
        else if (this->ogreLogButton == sender)
        {
            this->ogreLogWindow->setVisible(false);
        }
        else if ("pluginOkButton" == sender->getName())
        {
            Ogre::String componentName = this->pluginNameEdit->getOnlyText();
            if (false == componentName.empty())
            {
                NOWA::DeployResourceModule::getInstance()->createCPlusPlusComponentPluginProject(componentName);
            }
            this->createComponentPluginWindow->setVisible(false);
        }
        else if ("pluginAbordButton" == sender->getName())
        {
            this->createComponentPluginWindow->setVisible(false);
        }
        else if ("deployOkButton" == sender->getName())
        {
            // Lua scripts and scene files are encrypted in the deploy output automatically (built-in engine key), the project itself stays readable
            Ogre::String projectFilePathName = NOWA::Core::getSingletonPtr()->getCurrentProjectPath();
            bool success = NOWA::DeployResourceModule::getInstance()->deployProject(NOWA::Core::getSingletonPtr()->getProjectName(), projectFilePathName);

            this->resultLabel->setVisible(true);
            if (true == success)
            {
                this->resultLabel->setCaptionWithReplacing("#{Success}");
                this->resultLabel->setTextColour(MyGUI::Colour::Green);
            }
            else
            {
                this->resultLabel->setCaption("Deploy failed, see log.");
                this->resultLabel->setTextColour(MyGUI::Colour::Red);
            }
        }
        else if (this->fileMenuItem == sender)
        {
            MyGUI::MenuControl* fileMenuControl = fileMenuItem->getItemChild();
            fileMenuControl->showMenu();
        }
        else if ("ogreLogCopyAllButton" == sender->getName())
        {
            if (false == this->ogreLogPlainText.empty())
            {
                NOWA::Core::getSingletonPtr()->copyTextToClipboard(this->ogreLogPlainText);
            }
        }
        else if ("ogreLogClearButton" == sender->getName())
        {
            this->ogreLogErrors.clear();
            this->ogreLogPlainText.clear();
            this->ogreLogCount = 0;
            this->ogreLogEdit->setCaption("No engine warnings.");
            this->ogreLogEdit->updateContent();

            if (nullptr != NOWA::LuaConsole::getSingletonPtr())
            {
                NOWA::LuaConsole::getSingletonPtr()->clearCriticalLogs();
            }

            this->updateSimulationWindowCaption();
        }

        if (nullptr != this->projectManager->getEditorManager())
        {
            this->editMenuItem->getItemChild()->getItemAt(UNDO)->setEnabled(this->projectManager->getEditorManager()->canUndo());
            this->editMenuItem->getItemChild()->getItemAt(REDO)->setEnabled(this->projectManager->getEditorManager()->canRedo());
            this->editMenuItem->getItemChild()->getItemAt(SELECTION_UNDO)->setEnabled(this->projectManager->getEditorManager()->getSelectionManager()->canSelectionUndo());
            this->editMenuItem->getItemChild()->getItemAt(SELECTION_REDO)->setEnabled(this->projectManager->getEditorManager()->getSelectionManager()->canSelectionRedo());
            this->editMenuItem->getItemChild()->getItemAt(OPEN_PROJECT_FOLDER)->setEnabled(true);

            this->cameraMenuItem->getItemChild()->getItemAt(7)->setEnabled(this->projectManager->getEditorManager()->canCameraUndo());
            this->cameraMenuItem->getItemChild()->getItemAt(8)->setEnabled(this->projectManager->getEditorManager()->canCameraRedo());

            this->simulationMenuItem->getItemChild()->getItemAt(1)->setEnabled(true);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::buttonHit");
}

void MainMenuBar::editTextChange(MyGUI::Widget* sender)
{
    MyGUI::EditBox* editBox = static_cast<MyGUI::EditBox*>(sender);

    if (sender->getName() == "luaApiSearchEdit")
    {
        // Start a new search each time for data that do match the search caption string
        this->luaApiAutoCompleteSearch.reset();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, editBox]()
        {
            this->refreshLuaApi(editBox->getOnlyText());
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::refreshLuaApi");
    }
    else if (sender->getName() == "meshSearchCombo")
    {
        // Start a new search each time for data that do match the search caption string for meshes
        this->meshAutoCompleteSearch.reset();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, editBox]()
        {
            this->refreshMeshes(editBox->getOnlyText());
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::refreshMeshes");
    }
}

void MainMenuBar::updateRecentFilesMenu()
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        const RecentFilesManager::VectorUString& recentFiles = RecentFilesManager::getInstance().getRecentFiles();

        // First reset
        for (size_t i = 0; i < RecentFilesManager::maxRecentFiles; i++)
        {
            this->recentFileItem[i]->setCaption("--");
        }

        // Then fill
        for (size_t i = 0; i < recentFiles.size(); i++)
        {
            Ogre::String file = recentFiles[i];
            this->recentFileItem[i]->setCaption(file);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::updateRecentFilesMenu");
}

void MainMenuBar::createOgreLogWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (0 == this->ogreLogWidgets.size())
        {
            this->ogreLogWindow = MyGUI::Gui::getInstance().createWidget<MyGUI::Window>("WindowCS", MyGUI::IntCoord(10, 10, 800, 600), MyGUI::Align::Default, "Popup");
            this->ogreLogWindow->setMinSize(400, 300);
            MyGUI::IntCoord coord = this->ogreLogWindow->getClientCoord();

            // HyperTextBox: rich colours + selectable for Ctrl+C on selection
            this->ogreLogEdit = this->ogreLogWindow->createWidget<MyGUI::HyperTextBox>("HyperTextBox", MyGUI::IntCoord(0, 0, coord.width, coord.height - 55), MyGUI::Align::Stretch);
            this->ogreLogEdit->setTextSelectable(true);
            this->ogreLogEdit->eventNotifyInsideKeyButtonPressed += newDelegate(this, &MainMenuBar::notifyInsideKeyButtonPressed);
            this->ogreLogEdit->setCaption("No engine warnings.");

            // Three-button row - all 100px wide, 10px gaps, centred.
            // Clear: left
            MyGUI::Button* clearButton = this->ogreLogWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(coord.width * 0.5f - 160.0f, coord.height - 50, 100, 40), MyGUI::Align::Default, "ogreLogClearButton");
            clearButton->setCaption("Clear");
            clearButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

            // Copy All: centre
            MyGUI::Button* copyAllButton = this->ogreLogWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(coord.width * 0.5f - 50.0f, coord.height - 50, 100, 40), MyGUI::Align::Default, "ogreLogCopyAllButton");
            copyAllButton->setCaption("Copy All");
            copyAllButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

            // Ok: right
            this->ogreLogButton = this->ogreLogWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(coord.width * 0.5f + 60.0f, coord.height - 50, 100, 40), MyGUI::Align::Default);
            this->ogreLogButton->setCaption("Ok");
            this->ogreLogButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

            // Force layout refresh.
            this->ogreLogWindow->setSize(this->ogreLogWindow->getSize().width - 1, this->ogreLogWindow->getSize().height - 1);
            this->ogreLogWindow->setSize(this->ogreLogWindow->getSize().width + 1, this->ogreLogWindow->getSize().height + 1);
            this->ogreLogWindow->setCaption("Engine Warnings");

            this->ogreLogWidgets.push_back(this->ogreLogWindow);
            this->ogreLogWidgets.push_back(this->ogreLogEdit);
            this->ogreLogWidgets.push_back(clearButton);
            this->ogreLogWidgets.push_back(copyAllButton);
            this->ogreLogWidgets.push_back(this->ogreLogButton);

            if (nullptr == this->simulationWindow)
            {
                this->simulationWindow = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Window>("simulationWindow");
            }
        }

        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.32f;
        windowPosition.top = 0.32f;
        this->ogreLogWindow->setRealPosition(windowPosition);
        this->ogreLogWindow->setVisible(false);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::createOgreLogWindow");
}

void MainMenuBar::showOgreLogWindow(void)
{
    this->createOgreLogWindow();
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->ogreLogWindow->setVisible(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showOgreLogWindow");
}

void MainMenuBar::clearOgreLogErrors(void)
{
    this->ogreLogErrors.clear();
    this->ogreLogPlainText.clear();
    this->ogreLogFirstTime = true;
    this->ogreLogCount = 0;

    if (nullptr != NOWA::LuaConsole::getSingletonPtr())
    {
        NOWA::LuaConsole::getSingletonPtr()->clearCriticalLogs();
    }

    if (nullptr != this->simulationWindow)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->updateSimulationWindowCaption();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::clearOgreLogErrors");
    }
}

void MainMenuBar::updateSimulationWindowCaption(void)
{
    if (nullptr == this->simulationWindow)
    {
        return;
    }

    Ogre::String caption = NOWA::Core::getSingletonPtr()->getProjectName() + "/" + NOWA::Core::getSingletonPtr()->getSceneName();
    MyGUI::Colour captionColour = MyGUIHelper::getInstance()->getImportantTextColour();

    const bool hasLuaErrors = (this->errorCount > 0);
    const bool hasOgreErrors = (this->ogreLogCount > 0);

    if (hasLuaErrors)
    {
        caption += ", Lua Errors: (" + Ogre::StringConverter::toString(this->errorCount) + ")";
    }
    if (hasOgreErrors)
    {
        caption += ", Engine Warnings: (" + Ogre::StringConverter::toString(this->ogreLogCount) + ")";
    }

    if (hasLuaErrors)
    {
        captionColour = MyGUI::Colour::Red; // Script errors - red
    }
    else if (hasOgreErrors)
    {
        captionColour = MyGUI::Colour(1.0f, 0.6f, 0.0f, 1.0f); // Engine warnings only - orange
    }

    this->simulationWindow->getCaptionWidget()->setTextColour(captionColour);
    this->simulationWindow->setCaption(caption);
}

void MainMenuBar::handleOgreLog(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataPrintOgreLog> castEventData = boost::static_pointer_cast<NOWA::EventDataPrintOgreLog>(eventData);

    if (false == castEventData->getMessage().empty())
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, castEventData]()
        {
            if (true == this->ogreLogFirstTime)
            {
                MyGUI::PointerManager::getInstancePtr()->setVisible(true);
                this->createOgreLogWindow();
                this->ogreLogFirstTime = false;
            }

            const Ogre::String& msg = castEventData->getMessage();
            const Ogre::String counter = "[" + Ogre::StringConverter::toString(castEventData->getLogCount()) + "] ";
            const bool important = (msg.find("[IMPORTANT]") != Ogre::String::npos);

            // --- Markup for HyperTextBox ---
            if (important)
            {
                // Blue, h2 (bigger) for important notices
                this->ogreLogErrors += "<p align='left'>"
                                       "<color value='#4499FF'><h2>" +
                                       counter + msg +
                                       "</h2></color>"
                                       "</p><br/>";
            }
            else
            {
                // Orange, h3 for plain engine warnings
                this->ogreLogErrors += "<p align='left'>"
                                       "<color value='#FF8800'><h3>" +
                                       counter + msg +
                                       "</h3></color>"
                                       "</p><br/>";
            }

            // --- Plain text for Copy All ---
            this->ogreLogPlainText += counter + msg + "\n";

            if (nullptr != this->ogreLogEdit)
            {
                this->ogreLogEdit->setCaption(this->ogreLogErrors);
                this->ogreLogEdit->updateContent();
            }

            this->ogreLogCount++;
            this->updateSimulationWindowCaption();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::handleOgreLog");
    }
}

void MainMenuBar::handleProjectManipulation(NOWA::EventDataPtr eventData)
{
    // Called after project has been opened successfully
    boost::shared_ptr<EventDataProjectManipulation> castEventData = boost::static_pointer_cast<EventDataProjectManipulation>(eventData);

    ProjectManager::eProjectMode projectMode = static_cast<ProjectManager::eProjectMode>(castEventData->getMode());
    // When not save scene
    if (ProjectManager::eProjectMode::LOAD == projectMode)
    {
        this->updateRecentFilesMenu();

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, castEventData]()
        {
            this->bTestSelectedGameObjects = false;
            this->simulationMenuItem->getItemChild()->getItemAt(1)->setStateCheck(this->bTestSelectedGameObjects);
            this->projectManager->getEditorManager()->activateTestSelectedGameObjects(this->bTestSelectedGameObjects);

            this->bDrawCollisionLines = false;
            this->utilitiesMenuItem->getItemChild()->getItemAt(5)->setStateCheck(this->bDrawCollisionLines);
            NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->debugDrawNavMesh(this->bDrawCollisionLines);

            this->bDrawNavigationMesh = false;
            this->utilitiesMenuItem->getItemChild()->getItemAt(6)->setStateCheck(this->bDrawNavigationMesh);
            NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->showOgreNewtCollisionLines(this->bDrawNavigationMesh);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MainMenuBar::handleProjectManipulation");
    }
}

void MainMenuBar::handleSceneValid(NOWA::EventDataPtr eventData)
{
    // Called after save as dialog has been closed
    this->updateRecentFilesMenu();
}

void MainMenuBar::handleProjectEncoded(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataProjectEncoded> castEventData = boost::static_pointer_cast<NOWA::EventDataProjectEncoded>(eventData);

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, castEventData]()
    {
        this->fileMenuItem->getItemChild()->getItemAt(SAVE)->setEnabled(!castEventData->getIsEncoded());
        this->fileMenuItem->getItemChild()->getItemAt(SAVE_AS)->setEnabled(!castEventData->getIsEncoded());
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MainMenuBar::handleProjectEncoded");
}

void MainMenuBar::handleLuaError(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<NOWA::EventDataPrintLuaError> castEventData = boost::static_pointer_cast<NOWA::EventDataPrintLuaError>(eventData);

    if (false == castEventData->getErrorMessage().empty())
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, castEventData]()
        {
            if (true == this->luaErrorFirstTime)
            {
                MyGUI::PointerManager::getInstancePtr()->setVisible(true);
                this->createLuaAnalysisWindow();
                this->luaErrorFirstTime = false;
            }

            this->luaErrors += "<p align='center'><color value='#000088'><h1>Script: " + castEventData->getScriptName() +
                               "</h1><color></p><br/><br/>"
                               "<p align='left'><color value='#880000'><h2>Line: " +
                               Ogre::StringConverter::toString(castEventData->getLine()) +
                               "</h2></color></p><br/>"
                               "<p align='left'><color value='#FFFFFF'><h3>" +
                               castEventData->getErrorMessage() + "</h3></color></p><br/><br/>";
            this->luaErrorEdit->setCaption(this->luaErrors);
            this->luaErrorEdit->updateContent();
            this->errorCount++;

            this->updateSimulationWindowCaption();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::handleLuaError");
    }
}

void MainMenuBar::handleSceneInvalid(NOWA::EventDataPtr eventData)
{
    boost::shared_ptr<EventDataSceneInvalid> castEventData = boost::static_pointer_cast<EventDataSceneInvalid>(eventData);
    if (-1 != castEventData->getRecentFileIndex())
    {
        RecentFilesManager::getInstance().removeRecentFile(castEventData->getRecentFileIndex());
        this->updateRecentFilesMenu();
    }
}

void MainMenuBar::handleNavMeshBusy(NOWA::EventDataPtr eventData)
{
    auto castEvent = boost::static_pointer_cast<NOWA::EventDataNavMeshBusy>(eventData);
    bool busy = castEvent->getIsBusy();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this, busy]()
    {
        MyGUI::MenuItem* item = this->utilitiesMenuItem->getItemChild()->getItemAt(5);
        if (busy)
        {
            item->setCaption("Generating NavMesh...");
            item->setEnabled(false);
        }
        else
        {
            item->setCaptionWithReplacing("#{DrawNavigationMesh}");
            item->setEnabled(true);
            item->setStateCheck(this->bDrawNavigationMesh);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::handleNavMeshBusy");
}

void MainMenuBar::showAnalysisWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (0 == this->analysisWidgets.size())
        {
            this->analysisWidgets = MyGUI::LayoutManager::getInstancePtr()->loadLayout("AnalysisWindow.layout");

            MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("analysisOkButton")->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
        }

        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.4f;
        windowPosition.top = 0.4f;
        this->analysisWindow = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Window>("analysisWindow");
        this->analysisWindow->setRealPosition(windowPosition);
        this->analysisWindow->setVisible(true);

        MyGUI::Gui::getInstancePtr()
            ->findWidget<MyGUI::EditBox>("gameObjectsCountLabel")
            ->setCaptionWithReplacing("#{GameObjectsCount}: " + Ogre::StringConverter::toString(NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects()->size()));

        const auto overlappingGameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getOverlappingGameObjects();
        MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("overlappingGameObjectsCountLabel")->setCaptionWithReplacing("#{OverlappingGameObjectsCount}: " + Ogre::StringConverter::toString(overlappingGameObjects.size()));

        auto comboBox = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::ComboBox>("overlappingGameObjectsCombo");
        comboBox->removeAllItems();
        for (size_t i = 0; i < overlappingGameObjects.size(); i++)
        {
            comboBox->addItem(overlappingGameObjects[i]->getName());
        }

        size_t componentsCount = 0;
        unsigned int dynamicGameObjectsCount = 0;
        unsigned int lightsCount = 0;

        const auto gameObjects = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjects();
        for (auto it = gameObjects->begin(); it != gameObjects->end(); it++)
        {
            componentsCount += it->second->getComponents()->size();
            if (true == it->second->isDynamic())
            {
                dynamicGameObjectsCount++;
            }
            if (nullptr != NOWA::makeStrongPtr(it->second->getComponent<NOWA::LightAreaComponent>()) || nullptr != NOWA::makeStrongPtr(it->second->getComponent<NOWA::LightPointComponent>()) ||
                nullptr != NOWA::makeStrongPtr(it->second->getComponent<NOWA::LightSpotComponent>()) || nullptr != NOWA::makeStrongPtr(it->second->getComponent<NOWA::LightDirectionalComponent>()))
            {
                lightsCount++;
            }
        }
        MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("dynamicGameObjectsCountLabel")->setCaptionWithReplacing("#{DynamicGameObjectsCount}: " + Ogre::StringConverter::toString(dynamicGameObjectsCount));
        MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("componentsCountLabel")->setCaptionWithReplacing("#{ComponentsCount}: " + Ogre::StringConverter::toString(componentsCount));

        MyGUI::Gui::getInstancePtr()
            ->findWidget<MyGUI::EditBox>("physicsBodyCountLabel")
            ->setCaptionWithReplacing("#{PhysicsBodyCount}: " + Ogre::StringConverter::toString(NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt()->getBodyCount()));
        MyGUI::Gui::getInstancePtr()
            ->findWidget<MyGUI::EditBox>("physicsConstraintsCountLabel")
            ->setCaptionWithReplacing("#{PhysicsConstraintsCount}: " + Ogre::StringConverter::toString(NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt()->getConstraintCount()));
        MyGUI::Gui::getInstancePtr()
            ->findWidget<MyGUI::EditBox>("physicsMemoryLabel")
            ->setCaptionWithReplacing("#{PhysicsMemory}: " + Ogre::StringConverter::toString(NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt()->getMemoryUsed() / 1000) + " KB");
        MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("threadCountLabel")->setCaptionWithReplacing("#{ThreadCount}: " + Ogre::StringConverter::toString(NOWA::Core::getSingletonPtr()->getCurrentThreadCount()));

        MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("lightsCountLabel")->setCaptionWithReplacing("#{LightsCount}: " + Ogre::StringConverter::toString(lightsCount));
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showAnalysisWindow");
}

void MainMenuBar::showDeployWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (0 == this->deployWidgets.size())
        {
            this->deployWidgets = MyGUI::LayoutManager::getInstancePtr()->loadLayout("DeployWindow.layout");

            MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("deployCloseButton")->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
            MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Button>("deployOkButton")->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
        }

        // Shows where the game is deployed to (same folder as DeployResourceModule::deployProject: <NOWA root>/deploy/<ProjectName>)
        const Ogre::String projectName = NOWA::Core::getSingletonPtr()->getProjectName();
        Ogre::String deployFolder = "../../deploy/" + projectName;
        char fullPath[MAX_PATH];
        if (0 != GetFullPathNameA(deployFolder.c_str(), MAX_PATH, fullPath, nullptr))
        {
            deployFolder = fullPath;
        }

        MyGUI::EditBox* deployInfoLabel = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::EditBox>("deployInfoLabel");
        deployInfoLabel->setTextColour(MyGUI::Colour(0.98f, 0.98f, 0.98f, 1.0f));
        deployInfoLabel->setOnlyText("Target: " + deployFolder +
                                     "\n\n"
                                     "bin/Release: exe, dlls, plugins.cfg. bin/resources: resources cfg without editor sections. "
                                     "media: only the resources used by all scenes, their Lua scripts, the game's C++ sources and DeployAdditional.txt. "
                                     "Lua scripts and scenes are encrypted. License files are copied too.");

        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.4f;
        windowPosition.top = 0.4f;
        this->deployWindow = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Window>("deployWindow");
        this->deployWindow->setRealPosition(windowPosition);
        this->deployWindow->setVisible(true);

        this->resultLabel = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::TextBox>("resultLabel");
        this->resultLabel->setVisible(false);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showDeployWindow");
}

void MainMenuBar::createLuaAnalysisWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (0 == this->luaAnalysisWidgets.size())
        {
            this->luaAnalysisWindow = MyGUI::Gui::getInstance().createWidget<MyGUI::Window>("WindowCS", MyGUI::IntCoord(10, 10, 800, 600), MyGUI::Align::Default, "Popup");
            this->luaAnalysisWindow->setMinSize(400, 400);
            MyGUI::IntCoord coord = this->luaAnalysisWindow->getClientCoord();

            this->luaErrorEdit = this->luaAnalysisWindow->createWidget<MyGUI::HyperTextBox>("HyperTextBox", MyGUI::IntCoord(0, 0, coord.width, coord.height - 55), MyGUI::Align::Stretch);
            this->luaErrorEdit->setTextSelectable(true);
            this->luaErrorEdit->eventNotifyInsideKeyButtonPressed += newDelegate(this, &MainMenuBar::notifyInsideKeyButtonPressed);
            this->luaErrorEdit->setCaption("No errors.");

            this->luaAnalysisButton = this->luaAnalysisWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(0, coord.height - 40, 100, 40), MyGUI::Align::Bottom | MyGUI::Align::HCenter);
            this->luaAnalysisButton->setCaption("Ok");
            this->luaAnalysisButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

            // Force update layout
            this->luaAnalysisWindow->setSize(this->luaAnalysisWindow->getSize().width - 1, this->luaAnalysisWindow->getSize().height - 1);
            this->luaAnalysisWindow->setSize(this->luaAnalysisWindow->getSize().width + 1, this->luaAnalysisWindow->getSize().height + 1);
            this->luaAnalysisWindow->setCaption("Lua Errors");

            this->luaAnalysisWidgets.push_back(this->luaAnalysisWindow);
            this->luaApiWidgets.push_back(this->luaErrorEdit);
            this->luaApiWidgets.push_back(this->luaAnalysisButton);

            this->simulationWindow = MyGUI::Gui::getInstancePtr()->findWidget<MyGUI::Window>("simulationWindow");
        }

        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.3f;
        windowPosition.top = 0.3f;

        this->luaAnalysisWindow->setRealPosition(windowPosition);
        this->luaAnalysisWindow->setVisible(false);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::createLuaAnalysisWindow");
}

void MainMenuBar::createLuaApiWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (0 == this->luaApiWidgets.size() || nullptr == this->luaApiWindow)
        {
            this->luaApiWindow = MyGUI::Gui::getInstance().createWidget<MyGUI::Window>("WindowCS", MyGUI::IntCoord(10, 10, 1280, 768), MyGUI::Align::Default, "Popup");
            this->luaApiWindow->setMinSize(400, 400);
            MyGUI::IntCoord coord = this->luaApiWindow->getClientCoord();

            this->luaApiSearchEdit = this->luaApiWindow->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(0, 0, coord.width, 24), MyGUI::Align::Top | MyGUI::Align::HStretch, "luaApiSearchEdit");
            this->luaApiSearchEdit->setTextAlign(MyGUI::Align::Left | MyGUI::Align::Top);
            this->luaApiSearchEdit->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
            this->luaApiSearchEdit->setEditStatic(false);
            this->luaApiSearchEdit->setEditReadOnly(false);
            this->luaApiSearchEdit->eventEditTextChange += MyGUI::newDelegate(this, &MainMenuBar::editTextChange);

            this->luaApiTree = this->luaApiWindow->createWidget<MyGUI::TreeControl>("Tree", MyGUI::IntCoord(0, 24, coord.width, coord.height - 70), MyGUI::Align::Stretch);

            this->luaApiButton = this->luaApiWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(0, coord.height - 40, 100, 40), MyGUI::Align::Bottom | MyGUI::Align::HCenter);
            this->luaApiButton->setCaption("Ok");
            this->luaApiButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

            // Force update layout
            this->luaApiWindow->setSize(this->luaApiWindow->getSize().width - 1, this->luaApiWindow->getSize().height - 1);
            this->luaApiWindow->setSize(this->luaApiWindow->getSize().width + 1, this->luaApiWindow->getSize().height + 1);
            this->luaApiWindow->setCaption("Lua Api");

            this->luaApiWidgets.push_back(this->luaApiWindow);
            this->luaApiWidgets.push_back(this->luaApiSearchEdit);
            this->luaApiWidgets.push_back(this->luaApiButton);

            this->refreshLuaApi("");
        }

        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.3f;
        windowPosition.top = 0.3f;

        this->luaApiWindow->setRealPosition(windowPosition);
        this->luaApiWindow->setVisible(false);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::createLuaApiWindow");
}

void MainMenuBar::showLuaAnalysisWindow(void)
{
    this->createLuaAnalysisWindow();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->luaAnalysisWindow->setVisible(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showLuaAnalysisWindow");
}

void MainMenuBar::showLuaApiWindow(void)
{
    this->createLuaApiWindow();

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->luaApiWindow->setVisible(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showLuaApiWindow");
}

void MainMenuBar::refreshLuaApi(const Ogre::String& filter)
{
    // Threadsafity outside

    MyGUI::TreeControl::Node* root = this->luaApiTree->getRoot();
    root->removeAll();

    // extract to refreshLuaApi function with bool filter, see resources panel

    //			   ClassName                           function,     description
    const std::map<Ogre::String, std::vector<std::pair<Ogre::String, Ogre::String>>>& classCollection = NOWA::LuaScriptApi::getInstance()->getClassCollection();

    for (std::map<Ogre::String, std::vector<std::pair<Ogre::String, Ogre::String>>>::const_iterator it = classCollection.cbegin(); it != classCollection.cend(); ++it)
    {
        MyGUI::TreeControl::Node* classNode = nullptr;
        if (true == filter.empty())
        {
            classNode = new MyGUI::TreeControl::Node(it->first, "Data");
        }
        else
        {
            // Add resource to the search
            this->luaApiAutoCompleteSearch.addSearchText(it->first);
        }

        if (true == filter.empty())
        {
            root->add(classNode);
        }

        for (size_t i = 0; i < it->second.size(); i++)
        {
            if (true == filter.empty())
            {
                MyGUI::TreeControl::Node* functionNode = new MyGUI::TreeControl::Node(it->second[i].first, "Data");
                classNode->add(functionNode);

                MyGUI::TreeControl::Node* descriptionNode = new MyGUI::TreeControl::Node(it->second[i].second, "Data");
                functionNode->add(descriptionNode);
            }
            else
            {
                // Add resource to the search and corresponding description node
                this->luaApiAutoCompleteSearch.addSearchText(it->second[i].first, it->first + "|" + it->second[i].second);
            }
        }
    }

    if (false == filter.empty())
    {
        MyGUI::TreeControl::Node* child = nullptr;
        // Get the matched results and add to tree
        auto matchedResources = this->luaApiAutoCompleteSearch.findMatchedItemWithInText(filter);

        for (size_t i = 0; i < matchedResources.getResults().size(); i++)
        {
            Ogre::String data = matchedResources.getResults()[i].getMatchedItemText();
            Ogre::String userData = matchedResources.getResults()[i].getUserData();
            child = new MyGUI::TreeControl::Node(data, "Data");
            if (false == userData.empty())
            {
                Ogre::String className;
                Ogre::String description;
                size_t found = userData.find("|");
                if (Ogre::String::npos != found)
                {
                    className = userData.substr(0, found);
                    description = userData.substr(found + 1);
                }
                else
                {
                    description = userData;
                }

                MyGUI::TreeControl::Node* childClassName = nullptr;

                if (false == className.empty())
                {
                    childClassName = new MyGUI::TreeControl::Node(className, "Data");
                }

                MyGUI::TreeControl::Node* childDescription = new MyGUI::TreeControl::Node(description, "Data");
                if (nullptr != childClassName)
                {
                    childClassName->add(child);
                    childClassName->setExpanded(true);
                    child->add(childDescription);
                    root->add(childClassName);
                }
                else
                {
                    child->add(childDescription);
                    root->add(child);
                }
            }
        }
    }

    root->setExpanded(true);
}

void MainMenuBar::openAllLuaScripts(void)
{
    auto luaScriptComponents = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectComponents<NOWA::LuaScriptComponent>();

    if (false == luaScriptComponents.empty())
    {
        if (nullptr != luaScriptComponents[0]->getLuaScript())
        {
            Ogre::String absoluteLuaScriptFilePathName = luaScriptComponents[0]->getLuaScript()->getScriptFilePathName();
            NOWA::DeployResourceModule::getInstance()->openNOWALuaScriptEditor(absoluteLuaScriptFilePathName);
        }

        NOWA::ProcessPtr delayProcess(new NOWA::DelayProcess(3.0f));
        auto ptrFunction = [this, luaScriptComponents]()
        {
            for (size_t i = 1; i < luaScriptComponents.size(); i++)
            {
                if (nullptr != luaScriptComponents[i]->getLuaScript())
                {
                    Ogre::String absoluteLuaScriptFilePathName = luaScriptComponents[i]->getLuaScript()->getScriptFilePathName();
                    NOWA::DeployResourceModule::getInstance()->openNOWALuaScriptEditor(absoluteLuaScriptFilePathName);
                }
            }
        };

        NOWA::ProcessPtr closureProcess(new NOWA::ClosureProcess(ptrFunction));
        delayProcess->attachChild(closureProcess);
        NOWA::ProcessManager::getInstance()->attachProcess(delayProcess);
    }
}

void MainMenuBar::refreshMeshes(const Ogre::String& filter)
{
    // Threadsafity outside
    this->meshSearchCombo->removeAllItems();

    Ogre::StringVector groups = Ogre::ResourceGroupManager::getSingletonPtr()->getResourceGroups();
    std::vector<Ogre::String>::iterator groupIt = groups.begin();
    while (groupIt != groups.end())
    {
        Ogre::String groupName = (*groupIt);
        if (groupName != "Essential" && groupName != "General" && groupName != "PostProcessing" && groupName != "Hlms" && groupName != "NOWA" && groupName != "Internal" && groupName != "AutoDetect" && groupName != "Lua")
        {
            Ogre::StringVectorPtr dirs = Ogre::ResourceGroupManager::getSingletonPtr()->findResourceNames((*groupIt), "*.mesh");
            std::vector<Ogre::String>::iterator meshIt = dirs->begin();

            while (meshIt != dirs->end())
            {
                // Add resource to the search
                this->luaApiAutoCompleteSearch.addSearchText(*meshIt);
                ++meshIt;
            }
        }
        ++groupIt;
    }

    auto matchedResources = this->luaApiAutoCompleteSearch.findMatchedItemWithInText(filter);

    for (size_t i = 0; i < matchedResources.getResults().size(); i++)
    {
        Ogre::String data = matchedResources.getResults()[i].getMatchedItemText();
        // Ogre::String userData = matchedResources.getResults()[i].getUserData();

        this->meshSearchCombo->addItem(data);
    }
    // Steals the focus from input
    // this->meshSearchCombo->showList();
}

void MainMenuBar::notifyInsideKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch, const std::string& selectedText)
{
    MyGUI::HyperTextBox* textBox = sender->castType<MyGUI::HyperTextBox>(false);
    if (nullptr != textBox)
    {
        if (GetAsyncKeyState(VK_LCONTROL) && key == MyGUI::KeyCode::C)
        {
            if (false == selectedText.empty())
            {
                NOWA::Core::getSingletonPtr()->copyTextToClipboard(selectedText);
            }
        }
    }
}

void MainMenuBar::showAboutWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (0 == this->aboutWindowWidgets.size())
        {
            this->aboutWindow = MyGUI::Gui::getInstance().createWidget<MyGUI::Window>("WindowC", MyGUI::IntCoord(10, 10, 650, 500), MyGUI::Align::Default, "Popup");
            MyGUI::IntCoord coord = this->aboutWindow->getClientCoord();

            MyGUI::HyperTextBox* hyperTextBox = this->aboutWindow->createWidget<MyGUI::HyperTextBox>("HyperTextBox", MyGUI::IntCoord(0, 0, coord.width, coord.height - 50), MyGUI::Align::Stretch);
            hyperTextBox->setUrlColour(MyGUI::Colour::White);

            hyperTextBox->setCaption("<p float='left'><img width='260' height='159'>pic_NOWA</img> </p><br/>"
                                     "<p align='center'><color value='#1D6EA7'><h2>" +
                                     Ogre::String(NOWA_DESIGN_INTERNALNAME_STR) +
                                     "</h2></color></p><br/>"
                                     "<p align='center'><color value='#FFFFFF'><h3>" +
                                     Ogre::String(NOWA_DESIGN_PRODUCTVERSION_STR) +
                                     "</h3></color></p><br/>"
                                     "<p align='center'><color value='#FFFFFF'>Developed by <b>Lukas Kalinowski</b></color></p><br/>"
                                     "<p align='center'><color value='#FFFFFF'>" +
                                     Ogre::String(NOWA_LEGALCOPYRIGHT_STR) +
                                     "</color></p><br/>"
                                     "<p align='center'><color value='#FFFFFF'>" +
                                     Ogre::String(NOWA_LEGALTRADEMARKS2_STR) +
                                     "</color></p><br/>"
                                     "<p align='center'><color value='#FFFFFF'><url value='" +
                                     Ogre::String(NOWA_COMPANYDOMAIN_STR) + "'>" + Ogre::String(NOWA_COMPANYDOMAIN_STR) +
                                     "</url></color></p><br/><br/>"

                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_1) + "<url value='" + Ogre::String(NOWA_LICENSE_STR_2) + "'>" + Ogre::String(NOWA_LICENSE_STR_2) + "</url>" + Ogre::String(NOWA_LICENSE_STR_3) +
                                     "</color></p>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_4) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_5) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_6) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_7) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_8) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_9) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_10) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_11) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_12) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_13) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_14) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_15) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_16) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_17) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_18) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_19) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_20) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_21) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_22) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_23) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_24) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_25) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_26) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_27) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_28) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_29) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_30) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_31) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_32) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_33) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_34) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_35) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_36) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_37) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_38) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_39) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_40) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_41) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_42) +
                                     "</color></p><br/>"
                                     "<p><color value='#1D6EA7'>" +
                                     Ogre::String(NOWA_LICENSE_STR_43) +
                                     "</color></p><br/>"

                                     "<p><color value='#FFFFFF'> - Ogre3D: MIT <url value='https://www.ogre3d.org/licensing'>https://www.ogre3d.org/licensing</url></color></p>"
                                     "<p><color value='#FFFFFF'> - fparser: LGPL <url value='https://github.com/TheComet/ik/blob/master/LICENSE'>https://github.com/TheComet/ik/blob/master/LICENSE</url></color></p>"
                                     "<p><color value='#FFFFFF'> - kiss-fft: BSD <url value='https://github.com/berndporr/kiss-fft/blob/master/LICENSE'>https://github.com/berndporr/kiss-fft/blob/master/LICENSE</url></color></p>"
                                     "<p><color value='#FFFFFF'> - lua: MIT <url value='https://www.lua.org/source/'>https://www.lua.org/source/</url></color></p>"
                                     "<p><color value='#FFFFFF'> - luabind: MIT <url value='http://luabind.sourceforge.net/docs.html'>http://luabind.sourceforge.net/docs.html</url></color></p>"
                                     "<p><color value='#FFFFFF'> - MyGUI: MIT <url value='http://mygui.info/pages/license.html'>http://mygui.info/pages/license.html</url></color></p>"
                                     "<p><color value='#FFFFFF'> - newton dynamics: ZLIB (compatible to LGPL) <url value='http://www.gzip.org/zlib/zlib_license.html'>http://www.gzip.org/zlib/zlib_license.html</url></color></p>"
                                     "<p><color value='#FFFFFF'> - ogg: BSD <url value='http://www.xiph.org'>http://www.xiph.org</url></color></p>"
                                     "<p><color value='#FFFFFF'> - vorbis: BSD <url value='http://www.xiph.org'>http://www.xiph.org</url></color></p>"
                                     "<p><color value='#FFFFFF'> - Raknet: BSD <url value='https://github.com/facebookarchive/RakNet/blob/master/LICENSE'>https://github.com/facebookarchive/RakNet/blob/master/LICENSE</url></color></p>"
                                     "<p><color value='#FFFFFF'> - OpenAL: LGPL <url value='https://en.wikipedia.org/wiki/OpenAL'>https://en.wikipedia.org/wiki/OpenAL</url></color></p>"
                                     "<p><color value='#FFFFFF'> - OgreAL: LGPL</color></p>"
                                     "<p><color value='#FFFFFF'> - OgreNewt: LGPL</color></p>"
                                     "<p><color value='#FFFFFF'> - OgreProzedural: MIT</color></p>"
                                     "<p><color value='#FFFFFF'> - OgreRecast: MIT</color></p>"
                                     "<p><color value='#FFFFFF'> - TinyXML: ZLIB</color></p>");

            hyperTextBox->eventUrlClick += MyGUI::newDelegate(this, &MainMenuBar::onClickUrl);

            MyGUI::Button* aboutOkButton = this->aboutWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(0, coord.height - 40, 100, 40), MyGUI::Align::Bottom | MyGUI::Align::HCenter, "aboutOkButton");
            aboutOkButton->setCaption("Ok");
            aboutOkButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
            // Force update layout
            this->aboutWindow->setSize(this->aboutWindow->getSize().width - 1, this->aboutWindow->getSize().height - 1);
            this->aboutWindow->setSize(this->aboutWindow->getSize().width + 1, this->aboutWindow->getSize().height + 1);

            this->aboutWindowWidgets.push_back(hyperTextBox);
            this->aboutWindowWidgets.push_back(aboutOkButton);
            this->aboutWindowWidgets.push_back(this->aboutWindow);
        }

        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.3f;
        windowPosition.top = 0.2f;

        this->aboutWindow->setRealPosition(windowPosition);
        this->aboutWindow->setVisible(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showAboutWindow");
}

void MainMenuBar::showSceneDescriptionWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (0 == this->sceneDescriptionWindowWidgets.size())
        {
            this->sceneDescriptionWindow = MyGUI::Gui::getInstance().createWidget<MyGUI::Window>("WindowC", MyGUI::IntCoord(10, 10, 650, 500), MyGUI::Align::Default, "Popup");
            MyGUI::IntCoord coord = this->sceneDescriptionWindow->getClientCoord();

            MyGUI::HyperTextBox* hyperTextBox = this->sceneDescriptionWindow->createWidget<MyGUI::HyperTextBox>("HyperTextBox", MyGUI::IntCoord(0, 0, coord.width, coord.height - 50), MyGUI::Align::Stretch);
            hyperTextBox->setUrlColour(MyGUI::Colour::White);

            const auto mainGameObjectPtr = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(NOWA::GameObjectController::MAIN_GAMEOBJECT_ID);
            if (nullptr != mainGameObjectPtr)
            {
                // Can only be added once
                auto descriptionCompPtr = NOWA::makeStrongPtr(mainGameObjectPtr->getComponent<NOWA::DescriptionComponent>());
                if (nullptr != descriptionCompPtr)
                {
                    hyperTextBox->setCaption(descriptionCompPtr->getDescription());
                }
            }

            hyperTextBox->eventUrlClick += MyGUI::newDelegate(this, &MainMenuBar::onClickUrl);

            MyGUI::Button* sceneDescriptionOkButton = this->sceneDescriptionWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(0, coord.height - 40, 100, 40), MyGUI::Align::Bottom | MyGUI::Align::HCenter, "sceneDescriptionOkButton");
            sceneDescriptionOkButton->setCaption("Ok");
            sceneDescriptionOkButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);
            // Force update layout
            this->sceneDescriptionWindow->setSize(this->sceneDescriptionWindow->getSize().width - 1, this->sceneDescriptionWindow->getSize().height - 1);
            this->sceneDescriptionWindow->setSize(this->sceneDescriptionWindow->getSize().width + 1, this->sceneDescriptionWindow->getSize().height + 1);

            this->sceneDescriptionWindowWidgets.push_back(hyperTextBox);
            this->sceneDescriptionWindowWidgets.push_back(sceneDescriptionOkButton);
            this->sceneDescriptionWindowWidgets.push_back(this->sceneDescriptionWindow);
        }

        MyGUI::FloatPoint windowPosition;
        windowPosition.left = 0.3f;
        windowPosition.top = 0.2f;

        this->sceneDescriptionWindow->setRealPosition(windowPosition);
        this->sceneDescriptionWindow->setVisible(true);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showSceneDescriptionWindow");
}

void MainMenuBar::onClickUrl(MyGUI::HyperTextBox* sender, const std::string& url)
{
    if (Ogre::String(NOWA_COMPANYDOMAIN_STR) == url)
    {
        ShellExecute(0, 0, NOWA_COMPANYDOMAIN_STR, 0, 0, SW_SHOW);
    }
    else if (Ogre::String(NOWA_LICENSE_STR_2) == url)
    {
        ShellExecute(0, 0, NOWA_LICENSE_STR_2, 0, 0, SW_SHOW);
    }
    else if ("https://github.com/TheComet/ik/blob/master/LICENSE" == url)
    {
        ShellExecute(0, 0, "https://github.com/TheComet/ik/blob/master/LICENSE", 0, 0, SW_SHOW);
    }
    else if ("https://github.com/berndporr/kiss-fft/blob/master/LICENSE" == url)
    {
        ShellExecute(0, 0, "https://github.com/berndporr/kiss-fft/blob/master/LICENSE", 0, 0, SW_SHOW);
    }
    else if ("https://www.lua.org/source/" == url)
    {
        ShellExecute(0, 0, "https://www.lua.org/source/", 0, 0, SW_SHOW);
    }
    else if ("http://luabind.sourceforge.net/docs.html" == url)
    {
        ShellExecute(0, 0, "http://luabind.sourceforge.net/docs.html", 0, 0, SW_SHOW);
    }
    else if ("http://mygui.info/pages/license.html" == url)
    {
        ShellExecute(0, 0, "http://mygui.info/pages/license.html", 0, 0, SW_SHOW);
    }
    else if ("http://www.gzip.org/zlib/zlib_license.html" == url)
    {
        ShellExecute(0, 0, "http://www.gzip.org/zlib/zlib_license.html", 0, 0, SW_SHOW);
    }
    else if ("http://www.xiph.org" == url)
    {
        ShellExecute(0, 0, "http://www.xiph.org", 0, 0, SW_SHOW);
    }
    else if ("https://github.com/facebookarchive/RakNet/blob/master/LICENSE" == url)
    {
        ShellExecute(0, 0, "https://github.com/facebookarchive/RakNet/blob/master/LICENSE", 0, 0, SW_SHOW);
    }
    else if ("https://en.wikipedia.org/wiki/OpenAL" == url)
    {
        ShellExecute(0, 0, "https://en.wikipedia.org/wiki/OpenAL", 0, 0, SW_SHOW);
    }
    else
    {
        ShellExecute(0, 0, url.data(), 0, 0, SW_SHOW);
    }
}

#if 0
void MainMenuBar::showComponentPlugin(void)
{
	if (0 == this->createComponentPluginWindowWidgets.size())
	{
		this->createComponentPluginWindow = MyGUI::Gui::getInstance().createWidget<MyGUI::Window>("WindowC", MyGUI::IntCoord(10, 10, 650, 300), MyGUI::Align::Default, "Popup");
		MyGUI::IntCoord coord = this->createComponentPluginWindow->getClientCoord();

		this->createComponentPluginWindow->setCaptionWithReplacing("#{CreateComponentPlugin}");

		MyGUI::TextBox* pluginNameLabel = this->createComponentPluginWindow->createWidget<MyGUI::EditBox>("TextBox", MyGUI::IntCoord(10, 20, 150, 40), MyGUI::Align::Default);
		pluginNameLabel->setCaptionWithReplacing("#{ComponentName}");

		this->pluginNameEdit = this->createComponentPluginWindow->createWidget<MyGUI::EditBox>("EditBox", MyGUI::IntCoord(180, 10, 300, 40), MyGUI::Align::Default);
		this->pluginNameEdit->setOnlyText("MyTestComponent");

		MyGUI::Button* pluginOkButton = this->createComponentPluginWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(coord.width * 0.5 - 110.0f, coord.height - 50, 100, 40), MyGUI::Align::Default, "pluginOkButton");
		pluginOkButton->setCaption("Ok");
		pluginOkButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

		MyGUI::Button* pluginAbordButton = this->createComponentPluginWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(coord.width * 0.5 + 10.0f, coord.height - 50, 100, 40), MyGUI::Align::Default, "pluginAbordButton");
		pluginAbordButton->setCaptionWithReplacing("#{Abord}");
		pluginAbordButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::buttonHit);

		// Force update layout
		this->createComponentPluginWindow->setSize(this->createComponentPluginWindow->getSize().width - 1, this->createComponentPluginWindow->getSize().height - 1);
		this->createComponentPluginWindow->setSize(this->createComponentPluginWindow->getSize().width + 1, this->createComponentPluginWindow->getSize().height + 1);

		this->createComponentPluginWindowWidgets.push_back(pluginNameLabel);
		this->createComponentPluginWindowWidgets.push_back(this->pluginNameEdit);
		this->createComponentPluginWindowWidgets.push_back(pluginOkButton);
		this->createComponentPluginWindowWidgets.push_back(pluginAbordButton);

		this->createComponentPluginWindowWidgets.push_back(this->createComponentPluginWindow);
	}

	MyGUI::FloatPoint windowPosition;
	windowPosition.left = 0.3f;
	windowPosition.top = 0.2f;
	
	this->createComponentPluginWindow->setRealPosition(windowPosition);
	this->createComponentPluginWindow->setVisible(true);
}
#else
void MainMenuBar::showComponentPlugin(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        if (nullptr == this->cPlusPlusComponentGenerator)
        {
            // Load the layout and get the root widget
            this->componentPluginWindowWidgets = MyGUI::LayoutManager::getInstancePtr()->loadLayout("ComponentGenerator.layout");

            // Assuming the root widget is the first widget in the layout
            MyGUI::Widget* rootWidget = this->componentPluginWindowWidgets.at(0);

            this->cPlusPlusComponentGenerator = new NOWA::CPlusPlusComponentGenerator(rootWidget);
        }
        else
        {
            this->cPlusPlusComponentGenerator->getMainWidget()->setVisible(true);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showComponentPlugin");
}
#endif

void MainMenuBar::activateTestSelectedGameObjects(bool bActivated)
{
    this->bTestSelectedGameObjects = bActivated;

    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->simulationMenuItem->getItemChild()->getItemAt(1)->setStateCheck(this->bTestSelectedGameObjects);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::activateTestSelectedGameObjects");

    this->projectManager->getEditorManager()->activateTestSelectedGameObjects(this->bTestSelectedGameObjects);
}

void MainMenuBar::drawNavigationMap(bool bDraw)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, bDraw]()
    {
        // Do not allow toggling while a build is in progress
        if (NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->isBuildInProgress())
        {
            return;
        }

        this->utilitiesMenuItem->getItemChild()->getItemAt(5)->setStateCheck(bDraw);
        NOWA::AppStateManager::getSingletonPtr()->getOgreRecastModule()->debugDrawNavMesh(bDraw);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::drawNavigationMap");
}

void MainMenuBar::drawCollisionLines(bool bDraw)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, bDraw]()
    {
        this->utilitiesMenuItem->getItemChild()->getItemAt(6)->setStateCheck(bDraw);
        NOWA::AppStateManager::getSingletonPtr()->getOgreNewtModule()->showOgreNewtCollisionLines(bDraw);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::drawNavigationMap");
}

void MainMenuBar::toggleMyGUIComponents(bool bToggleMyGUIComponents)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, bToggleMyGUIComponents]()
    {
        const auto& allMyGuiComponents = NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectComponents<NOWA::MyGUIComponent>();

        // Iterate through all MyGUI components
        for (const auto& myGuiComponent : allMyGuiComponents)
        {
            // Check if the component visibility has been stored before
            auto it = this->componentVisibilityMap.find(myGuiComponent.get());
            if (it == this->componentVisibilityMap.end())
            {
                // If not found, store the current visibility state of the component
                this->componentVisibilityMap[myGuiComponent.get()] = myGuiComponent->isActivated();
            }

            bool wasVisible = this->componentVisibilityMap[myGuiComponent.get()];
            if (true == bToggleMyGUIComponents)
            {
                if (true == wasVisible)
                {
                    myGuiComponent->setActivated(true);
                }
            }
            else
            {
                myGuiComponent->setActivated(false);
            }
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::toggleMyGUIComponents");
}

void MainMenuBar::showLuaWikiWindow(void)
{
    LuaWikiPanel::getInstance()->show();
}

///////////////////////////////////////////////////////////////////////////////////////////////
// Add Meshes window
///////////////////////////////////////////////////////////////////////////////////////////////

namespace
{
    // Resource groups of the engine itself, they hold no project meshes worth looking at
    bool isInternalResourceGroup(const Ogre::String& resourceGroupName)
    {
        return "Essential" == resourceGroupName || "General" == resourceGroupName || "PostProcessing" == resourceGroupName || "Hlms" == resourceGroupName || "NOWA" == resourceGroupName || "Internal" == resourceGroupName ||
               "AutoDetect" == resourceGroupName || "Lua" == resourceGroupName || Ogre::ResourceGroupManager::INTERNAL_RESOURCE_GROUP_NAME == resourceGroupName || Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME == resourceGroupName;
    }
}

void MainMenuBar::showAddMeshesWindow(void)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
    {
        this->createAddMeshesWindow();
        this->refreshAddMeshesGroups();
        this->addMeshesResultLabel->setCaption("");
        this->addMeshesWindow->setVisible(true);
        MyGUI::LayerManager::getInstancePtr()->upLayerItem(this->addMeshesWindow);
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::showAddMeshesWindow");
}

void MainMenuBar::createAddMeshesWindow(void)
{
    if (nullptr != this->addMeshesWindow)
    {
        return;
    }

    this->addMeshesWindow = MyGUI::Gui::getInstance().createWidget<MyGUI::Window>("WindowCSX", MyGUI::IntCoord(10, 10, 460, 560), MyGUI::Align::Default, "Popup", "addMeshesWindow");
    this->addMeshesWindow->setMinSize(360, 300);
    this->addMeshesWindow->setCaption("Add Meshes");
    this->addMeshesWindow->eventWindowButtonPressed += MyGUI::newDelegate(this, &MainMenuBar::notifyAddMeshesWindowButtonPressed);

    const MyGUI::IntCoord coord = this->addMeshesWindow->getClientCoord();

    MyGUI::TextBox* infoLabel = this->addMeshesWindow->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(10, 5, coord.width - 20, 24), MyGUI::Align::HStretch | MyGUI::Align::Top);
    infoLabel->setCaption("Resource groups with meshes:");
    infoLabel->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());

    this->addMeshesScrollView = this->addMeshesWindow->createWidget<MyGUI::ScrollView>("ScrollView", MyGUI::IntCoord(10, 32, coord.width - 20, coord.height - 160), MyGUI::Align::Stretch);
    this->addMeshesScrollView->setVisibleHScroll(false);

    const int buttonTop = coord.height - 120;
    const int halfWidth = (coord.width - 30) / 2;

    MyGUI::Button* selectAllButton = this->addMeshesWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(10, buttonTop, halfWidth, 30), MyGUI::Align::Left | MyGUI::Align::Bottom, "addMeshesSelectAllButton");
    selectAllButton->setCaption("Select All");
    selectAllButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::addMeshesButtonHit);

    MyGUI::Button* selectNoneButton = this->addMeshesWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(20 + halfWidth, buttonTop, halfWidth, 30), MyGUI::Align::Right | MyGUI::Align::Bottom, "addMeshesSelectNoneButton");
    selectNoneButton->setCaption("Select None");
    selectNoneButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::addMeshesButtonHit);

    MyGUI::Button* addButton = this->addMeshesWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(10, buttonTop + 40, halfWidth, 30), MyGUI::Align::Left | MyGUI::Align::Bottom, "addMeshesAddButton");
    addButton->setCaption("Add Meshes");
    addButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::addMeshesButtonHit);

    MyGUI::Button* deleteButton = this->addMeshesWindow->createWidget<MyGUI::Button>("Button", MyGUI::IntCoord(20 + halfWidth, buttonTop + 40, halfWidth, 30), MyGUI::Align::Right | MyGUI::Align::Bottom, "addMeshesDeleteButton");
    deleteButton->setCaption("Delete All Added");
    deleteButton->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::addMeshesButtonHit);

    this->addMeshesResultLabel = this->addMeshesWindow->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(10, buttonTop + 80, coord.width - 20, 24), MyGUI::Align::HStretch | MyGUI::Align::Bottom);
    this->addMeshesResultLabel->setCaption("");

    MyGUI::FloatPoint windowPosition;
    windowPosition.left = 0.35f;
    windowPosition.top = 0.2f;
    this->addMeshesWindow->setRealPosition(windowPosition);
    this->addMeshesWindow->setVisible(false);
}

void MainMenuBar::refreshAddMeshesGroups(void)
{
    // Remember which groups were unchecked, so a second opening keeps the choice
    std::set<Ogre::String> uncheckedGroups;
    for (MyGUI::Button* checkBox : this->addMeshesGroupCheckBoxes)
    {
        if (false == checkBox->getStateCheck())
        {
            uncheckedGroups.insert(checkBox->getUserString("ResourceGroup"));
        }
        MyGUI::Gui::getInstancePtr()->destroyWidget(checkBox);
    }
    this->addMeshesGroupCheckBoxes.clear();

    // Attention: not getClientCoord(): the client of a ScrollView is its canvas, which is 0 x 0 until setCanvasSize. The check boxes got a
    // width of -8 and were invisible. The view coord is the visible area inside the scroll bars.
    const int width = std::max(50, this->addMeshesScrollView->getViewCoord().width);
    const int rowHeight = 26;
    int top = 0;

    Ogre::StringVector groups = Ogre::ResourceGroupManager::getSingletonPtr()->getResourceGroups();
    std::sort(groups.begin(), groups.end());

    for (const Ogre::String& resourceGroupName : groups)
    {
        if (true == isInternalResourceGroup(resourceGroupName))
        {
            continue;
        }

        Ogre::StringVectorPtr meshNames = Ogre::ResourceGroupManager::getSingletonPtr()->findResourceNames(resourceGroupName, "*.mesh");
        if (meshNames.isNull() || true == meshNames->empty())
        {
            continue;
        }

        MyGUI::Button* checkBox = this->addMeshesScrollView->createWidget<MyGUI::Button>("CheckBox", MyGUI::IntCoord(4, top, width - 8, rowHeight - 2), MyGUI::Align::HStretch | MyGUI::Align::Top);
        // The caption carries the mesh count, the group name itself is kept in the user string
        checkBox->setCaption(resourceGroupName + "  (" + Ogre::StringConverter::toString(meshNames->size()) + ")");
        checkBox->setUserString("ResourceGroup", resourceGroupName);
        checkBox->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        checkBox->setStateCheck(uncheckedGroups.end() == uncheckedGroups.find(resourceGroupName));
        checkBox->eventMouseButtonClick += MyGUI::newDelegate(this, &MainMenuBar::addMeshesButtonHit);
        this->addMeshesGroupCheckBoxes.push_back(checkBox);

        top += rowHeight;
    }

    this->addMeshesScrollView->setCanvasSize(width, std::max(top, 1));
}

void MainMenuBar::notifyAddMeshesWindowButtonPressed(MyGUI::Window* sender, const std::string& button)
{
    if ("close" == button)
    {
        sender->setVisible(false);
    }
}

void MainMenuBar::addMeshesButtonHit(MyGUI::Widget* sender)
{
    // MyGUI callback: render thread
    const Ogre::String name = sender->getName();

    if ("addMeshesSelectAllButton" == name || "addMeshesSelectNoneButton" == name)
    {
        const bool check = "addMeshesSelectAllButton" == name;
        for (MyGUI::Button* checkBox : this->addMeshesGroupCheckBoxes)
        {
            checkBox->setStateCheck(check);
        }
    }
    else if ("addMeshesAddButton" == name)
    {
        std::vector<Ogre::String> resourceGroupNames;
        for (MyGUI::Button* checkBox : this->addMeshesGroupCheckBoxes)
        {
            if (true == checkBox->getStateCheck())
            {
                resourceGroupNames.push_back(checkBox->getUserString("ResourceGroup"));
            }
        }

        if (true == resourceGroupNames.empty())
        {
            this->addMeshesResultLabel->setTextColour(MyGUI::Colour::Red);
            this->addMeshesResultLabel->setCaption("No resource group selected.");
            return;
        }

        this->addMeshesResultLabel->setTextColour(MyGUIHelper::getInstance()->getDefaultTextColour());
        this->addMeshesResultLabel->setCaption("Loading meshes...");

        // Game objects are created on the logic thread, never wait for it from here
        NOWA::AppStateManager::LogicCommand logicCommand = [this, resourceGroupNames]()
        {
            this->addMeshesOfGroups(resourceGroupNames);
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }
    else if ("addMeshesDeleteButton" == name)
    {
        NOWA::AppStateManager::LogicCommand logicCommand = [this]()
        {
            this->deleteAddedMeshes();
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }
    else
    {
        // A group check box
        MyGUI::Button* checkBox = sender->castType<MyGUI::Button>(false);
        if (nullptr != checkBox)
        {
            checkBox->setStateCheck(!checkBox->getStateCheck());
        }
    }
}

void MainMenuBar::setAddMeshesResult(const Ogre::String& text, bool positive)
{
    NOWA::GraphicsModule::RenderCommand renderCommand = [this, text, positive]()
    {
        if (nullptr != this->addMeshesResultLabel)
        {
            this->addMeshesResultLabel->setTextColour(true == positive ? MyGUI::Colour::Green : MyGUI::Colour::Red);
            this->addMeshesResultLabel->setCaption(text);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "MainMenuBar::setAddMeshesResult");
}

void MainMenuBar::addMeshesOfGroups(const std::vector<Ogre::String>& resourceGroupNames)
{
    // Logic thread
    Ogre::SceneManager* sceneManager = nullptr;
    if (nullptr != this->projectManager->getEditorManager())
    {
        sceneManager = this->projectManager->getEditorManager()->getSceneManager();
    }
    if (nullptr == sceneManager)
    {
        this->setAddMeshesResult("No scene loaded.", false);
        return;
    }

    struct MeshEntry
    {
        Ogre::String meshName;
        Ogre::String resourceGroupName;
        Ogre::String gameObjectName;
        bool firstOfGroup = false;
        Ogre::SceneNode* node = nullptr;
        Ogre::Item* item = nullptr;
    };

    // Names are validated here on the logic thread, where the game objects live. A local set keeps the new ones apart from each other too.
    std::vector<MeshEntry> entries;
    std::set<Ogre::String> usedNames;
    for (const Ogre::String& resourceGroupName : resourceGroupNames)
    {
        Ogre::StringVectorPtr meshNames = Ogre::ResourceGroupManager::getSingletonPtr()->findResourceNames(resourceGroupName, "*.mesh");
        if (meshNames.isNull())
        {
            continue;
        }

        std::sort(meshNames->begin(), meshNames->end());

        bool firstOfGroup = true;
        for (const Ogre::String& meshName : *meshNames)
        {
            MeshEntry entry;
            entry.meshName = meshName;
            entry.resourceGroupName = resourceGroupName;
            entry.firstOfGroup = firstOfGroup;
            firstOfGroup = false;

            Ogre::String baseName = meshName;
            const size_t dotPos = baseName.find('.');
            if (Ogre::String::npos != dotPos)
            {
                baseName = baseName.substr(0, dotPos);
            }

            Ogre::String gameObjectName = baseName + "_0";
            NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(gameObjectName);
            int suffix = 1;
            while (usedNames.end() != usedNames.find(gameObjectName))
            {
                gameObjectName = baseName + "_" + Ogre::StringConverter::toString(suffix++);
                NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getValidatedGameObjectName(gameObjectName);
            }
            usedNames.insert(gameObjectName);
            entry.gameObjectName = gameObjectName;

            entries.push_back(entry);
        }
    }

    if (true == entries.empty())
    {
        this->setAddMeshesResult("No meshes found.", false);
        return;
    }

    // All Ogre work in one render command: create the items, measure them and lay them out as a grid.
    // Shelf packing: row after row, each mesh as wide as its bounding box plus a gap. The row width is the square root of the summed
    // areas, so the grid ends up roughly square, big and small meshes side by side without overlapping. Every resource group starts in a new row.
    unsigned int failedCount = 0;
    NOWA::GraphicsModule::RenderCommand renderCommand = [&entries, &failedCount, sceneManager]()
    {
        std::vector<Ogre::Aabb> boxes(entries.size());
        Ogre::Real summedArea = 0.0f;

        for (size_t i = 0; i < entries.size(); ++i)
        {
            MeshEntry& entry = entries[i];
            try
            {
                // Attention: dynamic, because createGameObject below creates the game objects as dynamic and would switch static nodes and items
                // to dynamic one by one, with frames rendered in between. That memory migration crashed the shadow caster pass in
                // HlmsPbs::fillBuffersFor. Whoever wants them static can set 'Dynamic' to false in the editor afterwards.
                entry.item = sceneManager->createItem(entry.meshName, entry.resourceGroupName, Ogre::SCENE_DYNAMIC);
            }
            catch (Ogre::Exception& e)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MainMenuBar] Add Meshes: could not load mesh '" + entry.meshName + "': " + e.getDescription() + " Showing Missing.mesh instead.");
                entry.item = nullptr;
            }

            // A mesh without tangents whose datablock uses normal maps would throw later, as soon as the datablock changes.
            // So it is replaced by Missing.mesh right away and the reason is written to the log.
            if (nullptr != entry.item)
            {
                for (size_t subItemIndex = 0; subItemIndex < entry.item->getNumSubItems(); ++subItemIndex)
                {
                    Ogre::String datablockName;
                    if (false == MainMenuBar::subItemSupportsDatablock(entry.item->getSubItem(subItemIndex), datablockName))
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MainMenuBar] Add Meshes: mesh '" + entry.meshName + "' (sub mesh " + Ogre::StringConverter::toString(subItemIndex) +
                                                                                                ") has no tangents, but its datablock '" + datablockName +
                                                                                                "' uses normal maps. Showing Missing.mesh instead. Export the mesh with tangents (OgreMeshTool -t) or give it a datablock without normal maps.");
                        sceneManager->destroyItem(entry.item);
                        entry.item = nullptr;
                        break;
                    }
                }
            }

            // A skinned mesh whose skeleton could not be loaded (missing .skeleton in the resource group) or does not fit (fewer bones than the mesh
            // references) crashes the render thread: Ogre marks the sub items as skeletally animated as soon as the sub mesh has bone weights, even
            // without a skeleton instance, and HlmsPbs::fillBuffersFor then reads the bone matrices of a nullptr skeleton (crash in streamTo4x3).
            // So such a mesh is replaced by Missing.mesh as well and the reason is written to the log.
            if (nullptr != entry.item)
            {
                Ogre::SkeletonInstance* skeletonInstance = entry.item->getSkeletonInstance();
                const size_t numBones = nullptr != skeletonInstance ? skeletonInstance->getNumBones() : 0;

                for (size_t subItemIndex = 0; subItemIndex < entry.item->getNumSubItems(); ++subItemIndex)
                {
                    Ogre::SubItem* subItem = entry.item->getSubItem(subItemIndex);
                    if (false == subItem->hasSkeletonAnimation())
                    {
                        continue;
                    }

                    Ogre::String reason;
                    if (nullptr == skeletonInstance)
                    {
                        reason = "has bone weights, but its skeleton '" + entry.item->getMesh()->getSkeletonName() + "' could not be loaded (missing in resource group '" + entry.resourceGroupName + "'?)";
                    }
                    else
                    {
                        const Ogre::RenderableAnimated::IndexMap* indexMap = subItem->getBlendIndexToBoneIndexMap();
                        if (nullptr != indexMap)
                        {
                            for (size_t boneIndex = 0; boneIndex < indexMap->size(); ++boneIndex)
                            {
                                if ((*indexMap)[boneIndex] >= numBones)
                                {
                                    reason = "references bone index " + Ogre::StringConverter::toString((*indexMap)[boneIndex]) + ", but its skeleton '" + entry.item->getMesh()->getSkeletonName() + "' has only " +
                                             Ogre::StringConverter::toString(numBones) + " bones";
                                    break;
                                }
                            }
                        }
                    }

                    if (false == reason.empty())
                    {
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                            "[MainMenuBar] Add Meshes: mesh '" + entry.meshName + "' (sub mesh " + Ogre::StringConverter::toString(subItemIndex) + ") " + reason + ". Showing Missing.mesh instead.");
                        sceneManager->destroyItem(entry.item);
                        entry.item = nullptr;
                        break;
                    }
                }
            }

            if (nullptr == entry.item)
            {
                failedCount++;
                entry.item = MainMenuBar::createMissingMeshItem(sceneManager);
                if (nullptr == entry.item)
                {
                    continue;
                }
            }

            boxes[i] = entry.item->getMesh()->getAabb();
            const Ogre::Vector3 size = boxes[i].getSize();
            const Ogre::Real gap = std::max(0.5f, std::max(size.x, size.z) * 0.15f);
            summedArea += (size.x + gap) * (size.z + gap);
        }

        const Ogre::Real rowWidth = std::max(5.0f, std::sqrt(summedArea));

        Ogre::Real cursorX = 0.0f;
        Ogre::Real rowZ = 0.0f;
        Ogre::Real rowDepth = 0.0f;

        for (size_t i = 0; i < entries.size(); ++i)
        {
            MeshEntry& entry = entries[i];
            if (nullptr == entry.item)
            {
                continue;
            }

            const Ogre::Vector3 size = boxes[i].getSize();
            const Ogre::Vector3 centre = boxes[i].mCenter;
            const Ogre::Real gap = std::max(0.5f, std::max(size.x, size.z) * 0.15f);

            // New row when the row is full, and for every new resource group (with a bigger gap in between)
            if (cursorX > 0.0f && (cursorX + size.x > rowWidth || true == entry.firstOfGroup))
            {
                rowZ += rowDepth + (true == entry.firstOfGroup ? 3.0f : 0.0f);
                cursorX = 0.0f;
                rowDepth = 0.0f;
            }

            entry.node = sceneManager->getRootSceneNode()->createChildSceneNode(Ogre::SCENE_DYNAMIC);
            // The bounding box lands at the cursor and stands on y = 0
            entry.node->setPosition(Ogre::Vector3(cursorX + size.x * 0.5f - centre.x, size.y * 0.5f - centre.y, rowZ + size.z * 0.5f - centre.z));
            entry.node->attachObject(entry.item);

            entry.item->setName(entry.gameObjectName);
            entry.node->setName(entry.gameObjectName);

            cursorX += size.x + gap;
            rowDepth = std::max(rowDepth, size.z + gap);
        }
    };
    NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "MainMenuBar::addMeshesOfGroups");

    // The game objects themselves are made here on the logic thread
    unsigned int createdCount = 0;
    for (const MeshEntry& entry : entries)
    {
        if (nullptr == entry.item || nullptr == entry.node)
        {
            continue;
        }

        NOWA::GameObjectPtr gameObjectPtr = NOWA::GameObjectFactory::getInstance()->createGameObject(sceneManager, entry.node, entry.item, NOWA::ITEM);
        if (nullptr == gameObjectPtr)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MainMenuBar] Add Meshes: could not create game object for mesh '" + entry.meshName + "'");
            failedCount++;
            continue;
        }

        this->addedMeshGameObjectIds.push_back(gameObjectPtr->getId());
        createdCount++;
    }

    boost::shared_ptr<NOWA::EventDataGeometryModified> eventDataGeometryModified(new NOWA::EventDataGeometryModified());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataGeometryModified);

    boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);

    Ogre::String result = Ogre::StringConverter::toString(createdCount) + " meshes added";
    if (failedCount > 0)
    {
        result += ", " + Ogre::StringConverter::toString(failedCount) + " failed (see log)";
    }
    this->setAddMeshesResult(result + ".", 0 == failedCount);
}

bool MainMenuBar::subItemSupportsDatablock(Ogre::SubItem* subItem, Ogre::String& outDatablockName)
{
    Ogre::HlmsPbsDatablock* pbsDatablock = dynamic_cast<Ogre::HlmsPbsDatablock*>(subItem->getDatablock());
    if (nullptr == pbsDatablock)
    {
        return true;
    }

    // Same rule as HlmsPbs::calculateHashForPreCreate: the normal map or any detail normal map counts, loaded or not,
    // because a texture that is still streaming throws as soon as it is ready.
    bool wantsNormalMaps = nullptr != pbsDatablock->getTexture(Ogre::PBSM_NORMAL);
    for (Ogre::uint8 i = Ogre::PBSM_DETAIL0_NM; i <= Ogre::PBSM_DETAIL3_NM && false == wantsNormalMaps; ++i)
    {
        wantsNormalMaps = nullptr != pbsDatablock->getTexture(i);
    }

    if (false == wantsNormalMaps)
    {
        return true;
    }

    const Ogre::VertexArrayObjectArray& vaos = subItem->getSubMesh()->mVao[Ogre::VpNormal];
    if (true == vaos.empty())
    {
        return true;
    }

    // A normal with 4 components is a QTangent (normal and tangent in one), see Hlms::calculateHashForSemantic
    bool hasNormal = false;
    bool hasTangent = false;
    bool hasQTangent = false;
    for (const Ogre::VertexBufferPacked* vertexBuffer : vaos[0]->getVertexBuffers())
    {
        for (const Ogre::VertexElement2& vertexElement : vertexBuffer->getVertexElements())
        {
            if (Ogre::VES_NORMAL == vertexElement.mSemantic)
            {
                if (Ogre::v1::VertexElement::getTypeCount(vertexElement.mType) < 4)
                {
                    hasNormal = true;
                }
                else
                {
                    hasQTangent = true;
                }
            }
            else if (Ogre::VES_TANGENT == vertexElement.mSemantic)
            {
                hasTangent = true;
            }
        }
    }

    if ((true == hasNormal && true == hasTangent) || true == hasQTangent)
    {
        return true;
    }

    outDatablockName = pbsDatablock->getName().getFriendlyText();
    return false;
}

Ogre::Item* MainMenuBar::createMissingMeshItem(Ogre::SceneManager* sceneManager)
{
    try
    {
        return sceneManager->createItem("Missing.mesh", Ogre::ResourceGroupManager::AUTODETECT_RESOURCE_GROUP_NAME, Ogre::SCENE_DYNAMIC);
    }
    catch (Ogre::Exception& e)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[MainMenuBar] Add Meshes: could not load Missing.mesh either: " + e.getDescription());
        return nullptr;
    }
}

void MainMenuBar::deleteAddedMeshes(void)
{
    // Logic thread
    if (true == this->addedMeshGameObjectIds.empty())
    {
        this->setAddMeshesResult("Nothing to delete.", false);
        return;
    }

    // No clearSelection here: the selection belongs to the render thread, SelectionManager::handleDeleteGameObject takes deleted game objects out of it

    const size_t count = this->addedMeshGameObjectIds.size();
    for (const unsigned long id : this->addedMeshGameObjectIds)
    {
        // Already deleted by hand: deleteGameObject ignores unknown ids
        if (nullptr != NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(id))
        {
            NOWA::AppStateManager::getSingletonPtr()->getGameObjectController()->deleteGameObject(id);
        }
    }
    this->addedMeshGameObjectIds.clear();

    boost::shared_ptr<EventDataRefreshResourcesPanel> eventDataRefreshResourcesPanel(new EventDataRefreshResourcesPanel());
    NOWA::AppStateManager::getSingletonPtr()->getEventManager()->queueEvent(eventDataRefreshResourcesPanel);

    this->setAddMeshesResult(Ogre::StringConverter::toString(count) + " meshes deleted.", true);
}
