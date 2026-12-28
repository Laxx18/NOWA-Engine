#ifndef MAIN_MENU_BAR
#define MAIN_MENU_BAR

#include "BaseLayout/BaseLayout.h"
#include "ConfigPanel.h"
#include "HyperTextBox/HyperTextBox.h"
#include "LuaWikiPanel.h"
#include "MyGUI.h"
#include "TreeControl/TreeControl.h"
#include "TreeControl/TreeControlItem.h"

#include "utilities/CPlusPlusComponentGenerator.h"

class ProjectManager;

class MainMenuBar : public wraps::BaseLayout
{
public:
    MainMenuBar(ProjectManager* projectManager, MyGUI::Widget* _parent = nullptr);
    virtual ~MainMenuBar();

    void enableMenuEntries(bool enable);

    void enableFileMenu(bool enable);

    void setVisible(bool visible);

    void callNewProject(void);

    void clearLuaErrors(void);

    bool hasLuaErrors(void);

    void showAnalysisWindow(void);

    void showDeployWindow(void);

    void showLuaAnalysisWindow(void);

    void showLuaApiWindow(void);

    void refreshLuaApi(const Ogre::String& filter);

    void openAllLuaScripts(void);

    void refreshMeshes(const Ogre::String& filter);

    void showMeshToolWindow(void);

    void showAboutWindow(void);

    void showSceneDescriptionWindow(void);

    void showComponentPlugin(void);

    void activateTestSelectedGameObjects(bool bActivated);

    void drawNavigationMap(bool bDraw);

    void drawCollisionLines(bool bDraw);

    void toggleMyGUIComponents(bool bToggleMyGUIComponents);

    void showLuaWikiWindow(void);

    // Opens the "Add Meshes" dialog: lists all mesh resource groups, loads every mesh of the checked groups as game object into a grid.
    void showAddMeshesWindow(void);

private:
    void notifyPopupMenuAccept(MyGUI::MenuControl* sender, MyGUI::MenuItem* item);

    void buttonHit(MyGUI::Widget* sender);

    void editTextChange(MyGUI::Widget* sender);

    void createLuaAnalysisWindow(void);

    void createLuaApiWindow(void);

    void createMeshToolWindow(void);

    void applyMeshToolOperations(void);

    void updateRecentFilesMenu(void);

    // Creates the Engine-Warnings window (lazy, idempotent, render-thread-safe).
    void createOgreLogWindow(void);

    // Makes the window visible (creates it first if needed).
    void showOgreLogWindow(void);

    // Clears accumulated warnings and resets the simulationWindow caption colour.
    void clearOgreLogErrors(void);

    // --- Private helper to declare ---
    // Updates the simulationWindow caption to reflect both Lua-error and Ogre-log counts.
    // Must be called from inside a render command (all MyGUI access is render-thread-only).
    void updateSimulationWindowCaption(void);

    // --- Add Meshes window ---
    // Creates the window once (render thread).
    void createAddMeshesWindow(void);

    // Fills the check box list with all resource groups that contain meshes (render thread).
    void refreshAddMeshesGroups(void);

    void addMeshesButtonHit(MyGUI::Widget* sender);

    void notifyAddMeshesWindowButtonPressed(MyGUI::Window* sender, const std::string& button);

    // Loads all meshes of the given resource groups as game objects and lays them out in a grid (logic thread).
    void addMeshesOfGroups(const std::vector<Ogre::String>& resourceGroupNames);

    // Deletes every game object created by addMeshesOfGroups (logic thread).
    void deleteAddedMeshes(void);

    // Shows a message in the result label of the Add Meshes window (thread safe).
    void setAddMeshesResult(const Ogre::String& text, bool positive);

    // Checks whether the sub item can render its datablock. A PBS datablock with a normal map (or detail normal maps) needs
    // normals plus tangents or QTangents in the mesh, else Ogre throws in HlmsPbs::calculateHashForPreCreate whenever the
    // datablock changes (e.g. when its textures finished streaming). Returns false in that case and fills outDatablockName (render thread).
    static bool subItemSupportsDatablock(Ogre::SubItem* subItem, Ogre::String& outDatablockName);

    // Creates an item of Missing.mesh (question mark) as replacement for a mesh that could not be loaded or rendered.
    // Returns nullptr if even Missing.mesh can not be loaded (render thread).
    static Ogre::Item* createMissingMeshItem(Ogre::SceneManager* sceneManager);

private:
    void handleProjectManipulation(NOWA::EventDataPtr eventData);
    void handleSceneValid(NOWA::EventDataPtr eventData);
    void handleProjectEncoded(NOWA::EventDataPtr eventData);
    void handleLuaError(NOWA::EventDataPtr eventData);
    void handleSceneInvalid(NOWA::EventDataPtr eventData);
    void handleNavMeshBusy(NOWA::EventDataPtr eventData);
    void handleOgreLog(NOWA::EventDataPtr eventData);
    void notifyInsideKeyButtonPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, MyGUI::Char ch, const std::string& selectedText);
    void onClickUrl(MyGUI::HyperTextBox* sender, const std::string& url);

    enum FileMenuId
    {
        NEW = 0,
        OPEN = 1,
        SAVE = 2,
        SAVE_AS = 3,
        SETTINGS = 4,
        CREATE_COMPONENT_PLUGIN = 5,
        CREATE_CPLUS_PLUS_PROJECT = 6,
        OPEN_LOG = 7,
        COPY_SCENE = 8
    };

    enum EditMenuId
    {
        SAVE_GROUP = 0,
        LOAD_GROUP,
        LOAD_MESH_RESOURCE,
        OPEN_PROJECT_FOLDER,
        START_GAME,
        SEPARATOR,
        UNDO,
        REDO,
        SELECTION_UNDO,
        SELECTION_REDO
    };

private:
    ProjectManager* projectManager;
    ConfigPanel* configPanel;
    MyGUI::MenuBar* mainMenuBar;
    MyGUI::MenuItem* fileMenuItem;
    MyGUI::MenuItem* editMenuItem;
    MyGUI::MenuItem* cameraMenuItem;
    MyGUI::MenuItem* utilitiesMenuItem;
    MyGUI::MenuItem* simulationMenuItem;
    MyGUI::MenuItem* helpMenuItem;

    MyGUI::VectorWidgetPtr analysisWidgets;
    MyGUI::Window* analysisWindow;
    MyGUI::VectorWidgetPtr deployWidgets;
    MyGUI::Window* deployWindow;
    MyGUI::VectorWidgetPtr luaAnalysisWidgets;
    MyGUI::Window* luaAnalysisWindow;
    MyGUI::VectorWidgetPtr aboutWindowWidgets;
    MyGUI::Window* aboutWindow;
    MyGUI::VectorWidgetPtr sceneDescriptionWindowWidgets;
    MyGUI::Window* sceneDescriptionWindow;
    MyGUI::VectorWidgetPtr createComponentPluginWindowWidgets;
    MyGUI::Window* createComponentPluginWindow;
    MyGUI::VectorWidgetPtr componentPluginWindowWidgets;
    NOWA::CPlusPlusComponentGenerator* cPlusPlusComponentGenerator;
    MyGUI::VectorWidgetPtr luaApiWidgets;
    MyGUI::Window* luaApiWindow;
    MyGUI::VectorWidgetPtr meshToolWidgets;
    MyGUI::Window* meshToolWindow;

    MyGUI::EditBox* keyEdit;

    MyGUI::HyperTextBox* luaErrorEdit;
    MyGUI::Button* luaAnalysisButton;
    Ogre::String luaErrors;
    unsigned int errorCount;
    bool luaErrorFirstTime;

    MyGUI::EditBox* luaApiSearchEdit;
    NOWA::AutoCompleteSearch luaApiAutoCompleteSearch;
    MyGUI::TreeControl* luaApiTree;
    MyGUI::Button* luaApiButton;

    MyGUI::ComboBox* meshSearchCombo;
    NOWA::AutoCompleteSearch meshAutoCompleteSearch;

    MyGUI::Window* simulationWindow;

    MyGUI::TextBox* resultLabel;

    MyGUI::EditBox* pluginNameEdit;

    MyGUI::MenuItem* recentFileItem[10];
    bool bDrawNavigationMesh;
    bool bDrawCollisionLines;
    bool bTestSelectedGameObjects;

    bool bToggleMyGUIComponents;
    // Map to store the visibility state of each MyGUIComponent
    std::unordered_map<NOWA::MyGUIComponent*, bool> componentVisibilityMap;

    // --- Engine Warnings window ---
    MyGUI::Window* ogreLogWindow;
    MyGUI::HyperTextBox* ogreLogEdit;
    MyGUI::Button* ogreLogButton;
    MyGUI::VectorWidgetPtr ogreLogWidgets;
    Ogre::String ogreLogErrors;
    Ogre::String ogreLogPlainText;

    // Running count of LML_CRITICAL messages since last clear
    unsigned int ogreLogCount;

    // True until the first critical log arrives (lazy window creation flag)
    bool ogreLogFirstTime;

    // --- Add Meshes window ---
    MyGUI::Window* addMeshesWindow;
    MyGUI::ScrollView* addMeshesScrollView;
    MyGUI::TextBox* addMeshesResultLabel;
    std::vector<MyGUI::Button*> addMeshesGroupCheckBoxes;
    // Ids of the game objects the dialog created, so that they can be deleted again. Logic thread only.
    std::vector<unsigned long> addedMeshGameObjectIds;
};

#endif
