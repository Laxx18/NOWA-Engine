#ifndef DESIGN_STATE_H
#define DESIGN_STATE_H

#include "ComponentsPanel.h"
#include "MainMenuBar.h"
#include "NOWA.h"
#include "ProjectManager.h"
#include "PropertiesPanel.h"
#include "ResourcesPanel.h"

class DesignState : public NOWA::AppState
{
public:
    DECLARE_APPSTATE_CLASS(DesignState)

    DesignState();

    virtual ~DesignState()
    {
    }

    virtual void enter(void) override;

    virtual void exit(void) override;

    virtual void update(Ogre::Real dt) override;

    virtual void renderUpdate(Ogre::Real dt) override;

    virtual bool keyPressed(const OIS::KeyEvent& keyEventRef) override;

    virtual bool keyReleased(const OIS::KeyEvent& keyEventRef) override;

    void processUnbufferedKeyInput(Ogre::Real dt);

    void processUnbufferedMouseInput(Ogre::Real dt);

    virtual bool mousePressed(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

    virtual bool mouseReleased(const OIS::MouseEvent& evt, OIS::MouseButtonID id) override;

    virtual bool mouseMoved(const OIS::MouseEvent& evt) override;

    virtual bool axisMoved(const OIS::JoyStickEvent& evt, int axis) override;

    virtual bool buttonPressed(const OIS::JoyStickEvent& evt, int button) override;

    virtual bool buttonReleased(const OIS::JoyStickEvent& evt, int button) override;

    virtual bool sliderMoved(const OIS::JoyStickEvent& evt, int index) override;

    virtual bool povMoved(const OIS::JoyStickEvent& evt, int pov) override;

    virtual bool vector3Moved(const OIS::JoyStickEvent& evt, int index) override;

private:
    void createScene(void);

    void setupMyGUIWidgets(void);

    void itemSelected(MyGUI::ComboBox* sender, size_t index);
    void buttonHit(MyGUI::Widget* sender);
    void mouseClicked(MyGUI::Widget* sender);
    void notifyEditSelectAccept(MyGUI::EditBox* sender);
    void notifyToolTip(MyGUI::Widget* sender, const MyGUI::ToolTipInfo& info);
    void notifyMessageBoxEnd(MyGUI::Message* sender, MyGUI::MessageBoxStyle result);
    void notifyMessageBoxEndExit(MyGUI::Message* sender, MyGUI::MessageBoxStyle result);
    void setFocus(MyGUI::Widget* sender, MyGUI::Widget* oldWidget);
    void simulate(bool pause, bool withUndo);
    void generateCategories(void);
    void updateInfo(Ogre::Real dt);
    void orbitCamera(Ogre::Real dt);
    void removeGameObjects(void);
    void cloneGameObjects(void);
    void enableWidgets(bool enable);
    void showDebugCollisionLines(bool show);

    void showContextMenu(int mouseX, int mouseY);

    // Builds the properties panel for the current selection (double click on a game object, key P, context menu 'Show properties').
    void showSelectedProperties(void);

    // Empties the properties panel, when the selection changed (cheap, the panel is only built on request, see showSelectedProperties).
    void clearPropertiesForNewSelection(void);
    void onMenuItemSelected(MyGUI::MenuCtrl* menu, MyGUI::MenuItem* item);

    void toggleGuiVisibility(bool visible);

    /**
     * @brief Toggles the visibility of the status bar (manipulationWindow's info caption showing FPS, selection, camera pos etc.) on/off. Bound to ALT+O.
     */
    void toggleStatusBar(void);

    /**
     * @brief Sets the editor camera speed in percent of cameraBaseSpeed (100 % = base speed, 10 units per second or the speed suggested by a universe scene).
     *        Updates the camera behavior and the percent edit box in the simulation window.
     */
    void setCameraSpeedPercent(Ogre::Real percent);

    /**
     * @brief Steps the camera speed along the fixed percent ladder (1 % ... 10000 %), positive steps = faster. Used by the +/- buttons, numpad +/- and Ctrl/Shift + mouse wheel.
     */
    void stepCameraSpeed(int steps);

    /**
     * @brief Planet camera on/off (button 'Planet' or Ctrl + Shift + G). On: the current camera orientation is baked as the editor coordinate system,
     *        as if the camera rotation were 0 0 0 now. The up axis of the camera at that moment is the up axis for rotating, until the mode is switched off.
     *        So e.g. on the side or below a planet everything can be placed and navigated like on flat ground. The camera is not turned when switching on.
     */
    void togglePlanetCamera(void);

    /**
     * @brief Per render frame in planet camera mode: keeps the baked up axis on the active camera behavior (a new behavior, e.g. after a scene change, starts with world up).
     */
    void updatePlanetCamera(void);

    /**
     * @brief Applies the camera speed again, if the active camera behavior has changed (new scene, simulation stopped, camera re-created).
     *        A new behavior starts with its default speed, so the speed buttons seemed to do nothing.
     */
    void updateCameraSpeedTarget(void);

private:
    // Event delegates
    void handleGenerateCategoriesDelegate(NOWA::EventDataPtr eventData);
    void handleStopSimulation(NOWA::EventDataPtr eventData);
    void handleExit(NOWA::EventDataPtr eventData);
    void handleProjectManipulation(NOWA::EventDataPtr eventData);
    void handleEditorMode(NOWA::EventDataPtr eventData);
    void handleSceneValid(NOWA::EventDataPtr eventData);
    void handleFeedback(NOWA::EventDataPtr eventData);
    void handlePlayerInControl(NOWA::EventDataPtr eventData);
    void handleSceneLoaded(NOWA::EventDataPtr eventData);
    void handleTestSelectedGameObjects(NOWA::EventDataPtr eventData);
    void handleMyGUIWidgetSelected(NOWA::EventDataPtr eventData);
    void handleSceneModified(NOWA::EventDataPtr eventData);
    void handleGeometryChanged(NOWA::EventDataPtr eventData);
    void handleEventDataGameObjectMadeGlobal(NOWA::EventDataPtr eventData);
    void handleGameObjectDeleted(NOWA::EventDataPtr eventData);

private:
    ProjectManager* projectManager;
    OgreNewt::World* ogreNewt;

    NOWA::EditorManager* editorManager;
    MyGUI::VectorWidgetPtr widgetsSimulation;
    MyGUI::VectorWidgetPtr widgetsManipulation;
    MyGUI::Window* manipulationWindow;
    MyGUI::Window* simulationWindow;
    MyGUI::Button* gridButton;
    MyGUI::ComboBox* gridValueComboBox;
    MyGUI::ComboBox* categoriesComboBox;
    MyGUI::Button* selectModeCheck;
    MyGUI::Button* placeModeCheck;
    MyGUI::PopupMenu* placeModePopupMenu;
    MyGUI::PopupMenu* translateModePopupMenu;
    MyGUI::MenuCtrl* editPopupMenu;
    MyGUI::Button* translateModeCheck;
    MyGUI::Button* pickModeCheck;
    MyGUI::Button* scaleModeCheck;
    MyGUI::Button* rotate1ModeCheck;
    MyGUI::Button* rotate2ModeCheck;
    MyGUI::Button* terrainModifyModeCheck;
    MyGUI::Button* terrainSmoothModeCheck;
    MyGUI::Button* terrainPaintModeCheck;
    MyGUI::Button* meshModifyModeCheck;
    MyGUI::Button* removeButton;
    MyGUI::Button* copyButton;
    MyGUI::Button* focusButton;
    MyGUI::Button* undoButton;
    MyGUI::Button* redoButton;
    MyGUI::Button* cameraUndoButton;
    MyGUI::Button* cameraRedoButton;
    MyGUI::Button* selectUndoButton;
    MyGUI::Button* selectRedoButton;
    MyGUI::Button* cameraSpeedUpButton;
    MyGUI::Button* cameraSpeedDownButton;
    // Camera speed in percent of cameraBaseSpeed, editable (Enter applies)
    MyGUI::EditBox* cameraSpeedEdit = nullptr;
    // Planet camera on / off, see togglePlanetCamera
    MyGUI::Button* planetCameraButton = nullptr;
    MyGUI::Button* playButton;
    MyGUI::EditBox* findObjectEdit;
    MyGUI::Button* cameraResetButton;
    MyGUI::EditBox* constraintAxisEdit;
    Ogre::String activeCategory;

    PropertiesPanel* propertiesPanel;
    ResourcesPanel* resourcesPanel;
    ComponentsPanel* componentsPanel;
    Ogre::Real nextInfoUpdate;

    MainMenuBar* mainMenuBar;

    bool validScene;
    bool hasSceneChanges;
    Ogre::Real cameraMoveSpeed;
    // 100 % camera speed in units per second. 10 by default, a universe scene sets its suggested speed here.
    Ogre::Real cameraBaseSpeed = 10.0f;
    Ogre::Real cameraSpeedPercent = 100.0f;
    Ogre::String description;

    Ogre::Vector2 lastOrbitValue;
    bool firstTimeValueSet;

    bool playerInControl;
    bool undoPressed;

    std::set<unsigned long> oldSelectedGameObjectIds;
    Ogre::RaySceneQuery* selectQuery;
    Ogre::String selectedMovableObjectInfo;

    bool isMouseAtTop;
    bool guiVisible;
    Ogre::Real mouseTopTimer;
    const Ogre::Real MOUSE_TOP_DELAY = 1.0f; // 1 second delay
    const int TOP_THRESHOLD = 10;            // pixels from top to trigger

    NOWA::GameObject* selectedGameObject;
    // Id of selectedGameObject. The delete event can arrive when the game object is already destroyed (e.g. destroyContent at a scene change),
    // so it is compared by this id and the pointer is never touched there.
    unsigned long selectedGameObjectId;

    // Camera rotation around the up axis of the selected game object (e.g. planets). Toggled with Ctrl + Shift + G only, never by Alt
    // (Alt is grid snapping and switched this mode on unnoticed).
    bool targetCoordinateSystemModeActive = false;
    // Not used anymore since the planet camera bakes the camera orientation (kept, so that nothing else changes)
    Ogre::Vector3 planetCenter = Ogre::Vector3::ZERO;
    // Up axis baked when the planet camera was switched on (the camera up at that moment)
    Ogre::Vector3 planetLastUp = Ogre::Vector3::UNIT_Y;
    bool planetLastUpValid = false;
    // Camera behavior, that got the camera speed last time (see updateCameraSpeedTarget)
    NOWA::BaseCamera* cameraSpeedBehavior = nullptr;
    bool statusBarVisible = true;

    // Sorted ids of the selection right after the last left mouse press. The properties panel is only rebuilt, if the selection changed.
    std::vector<unsigned long> selectionIdsAfterPress;
    // True, if the last left mouse press grabbed a gizmo axis or used the picker. The properties panel is then rebuilt once on release.
    bool refreshPropertiesOnRelease = false;

    // Double click detection for showSelectedProperties: the game object of the last left click in the scene, when (steady clock ms) and where.
    unsigned long lastClickGameObjectId = 0;
    long long lastClickTimeMs = 0;
    int lastClickX = 0;
    int lastClickY = 0;
};

#endif
