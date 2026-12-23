/*
Copyright (c) 2025 Lukas Kalinowski

GPL v3
*/

#ifndef EXPLORATION_MAP_COMPONENT_PLUGIN_H
#define EXPLORATION_MAP_COMPONENT_PLUGIN_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"
#include "modules/MiniMapModule.h"

#include <functional>

namespace MyGUI
{
    class Widget;
    class ImageBox;
    class TextBox;
    class EditBox;
    struct MouseButton;
    struct KeyCode;
}

namespace NOWA
{
    /**
     * @class	ExplorationMapComponent
     * @brief	A Metroid / Castlevania like exploration map.
     *
     *			- All scenes connected via exits ("doors") with the current scene are laid out on a grid of cells (see MiniMapModule::computeSceneLayout).
     *			  Each scene becomes a room of cells, sized by its bounds and 'Cell Size'.
     *			- Cells the target (the player) walks through are explored and drawn in the room colour. Scenes revealed via revealScene (map station,
     *			  map item) are drawn hatched. Unknown cells are not drawn.
     *			- Room borders, door gaps, a pulsing player cell and markers (save points, teleporters, bosses, items, shops, locked doors, secrets, custom).
     *			- Two views: a small mini map in a corner, which follows the player, and a full map (e.g. for the pause menu) with completion, legend,
     *			  scene names, zoom, panning and clickable markers.
     *			- Scenes whose mysteries are all solved (setSceneCompleted) get a border in 'Completed Color' and an entry in the legend.
     *			- On the full map a cursor walks from cell to cell or from level to level (gamepad via Lua, mouse, touch). There the player sets his
     *			  own markers with a text (presets from 'User Marker Labels' or typed) and removes them again. They are part of the exploration state.
     *			- The exploration state is kept in the MiniMapModule, so it survives scene changes (this component is re-created with every scene).
     *
     *			Place it on a global game object, e.g. the MainGameObject in global.scene. The graphics come from 'ExplorationMap.png'.
     */
    class EXPORTED ExplorationMapComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<ExplorationMapComponent> ExplorationMapCompPtr;

        enum class MapMode
        {
            HIDDEN,
            MINI,
            FULL
        };

    public:
        ExplorationMapComponent();

        virtual ~ExplorationMapComponent();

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

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("ExplorationMapComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "ExplorationMapComponent";
        }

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
         */
        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        /**
         * @see		GameObjectComponent::executeAction
         */
        virtual bool executeAction(const Ogre::String& actionId, NOWA::Variant* attribute) override;

        /////////////////////////////////////////////////////////////////////////////
        // Attributes

        void setTargetId(unsigned long targetId);

        unsigned long getTargetId(void) const;

        void setCellSize(Ogre::Real cellSize);

        Ogre::Real getCellSize(void) const;

        void setMarkerCount(unsigned int markerCount);

        unsigned int getMarkerCount(void) const;

        /////////////////////////////////////////////////////////////////////////////
        // Views

        /**
         * @brief Shows or hides the small mini map in the corner.
         */
        void showMiniMap(bool show);

        bool isMiniMapShown(void) const;

        /**
         * @brief Sets the alpha of the whole mini map (0 = invisible, 1 = normal), e.g. to fade it out while a speech bubble is up behind it.
         *        Unlike showMiniMap nothing is rebuilt and nothing waits for the render thread, so it can be called every frame of a fade.
         */
        void setMiniMapAlpha(Ogre::Real alpha);

        /**
         * @brief Gets the alpha of the mini map set via setMiniMapAlpha.
         */
        Ogre::Real getMiniMapAlpha(void) const;

        /**
         * @brief Shows or hides the full map. Hiding it returns to the mini map, if that is enabled.
         */
        void showFullMap(bool show);

        bool isFullMapShown(void) const;

        void toggleFullMap(void);

        /**
         * @brief Moves the full map by the given pixels.
         */
        void panFullMap(Ogre::Real deltaX, Ogre::Real deltaY);

        /**
         * @brief Zooms the full map, e.g. 1.25 zooms in, 0.8 zooms out.
         */
        void zoomFullMap(Ogre::Real factor);

        /////////////////////////////////////////////////////////////////////////////
        // Markers

        /**
         * @brief Adds (or replaces) a marker at a world position of a scene.
         * @param[in] markerId		Unique id, used for removeMarker, setMarkerState and reactOnMarkerClicked.
         * @param[in] sceneName		The scene the position belongs to. Empty for the current scene.
         * @param[in] position		World position in that scene.
         * @param[in] type			'SavePoint', 'Teleporter', 'Boss', 'Item', 'Shop', 'LockedDoor', 'Secret' or 'Custom'.
         * @param[in] label			Free text, e.g. for the legend or a script.
         */
        void addMarker(const Ogre::String& markerId, const Ogre::String& sceneName, const Ogre::Vector3& position, const Ogre::String& type, const Ogre::String& label);

        void removeMarker(const Ogre::String& markerId);

        /**
         * @brief Sets the marker state: 'normal', 'collected' (item taken, boss defeated) or 'hidden'. Kept across scene changes.
         */
        void setMarkerState(const Ogre::String& markerId, const Ogre::String& state);

        Ogre::String getMarkerState(const Ogre::String& markerId) const;

        /**
         * @brief Sets the text shown in the legend for a marker type, e.g. for localization.
         */
        void setMarkerTypeDisplayName(const Ogre::String& type, const Ogre::String& displayName);

        /**
         * @brief Lua closure function gets called, when a marker is clicked on the full map. Signature: function(markerId).
         */
        void reactOnMarkerClicked(luabind::object closureFunction);

        /////////////////////////////////////////////////////////////////////////////
        // Own markers of the player, on the full map

        /**
         * @brief Moves the cursor of the full map by cells. Positive y is up on the map. E.g. for the left stick.
         */
        void moveMapCursor(int deltaX, int deltaY);

        /**
         * @brief Moves the cursor of the full map into the next known scene in the given direction (positive y is up), e.g. for the D-pad.
         */
        void jumpMapCursor(int directionX, int directionY);

        /**
         * @brief Gets the scene the cursor of the full map is in. Empty, if the cursor is in no scene.
         */
        Ogre::String getMapCursorScene(void) const;

        /**
         * @brief Gets whether the player has set a marker in the cell of the cursor.
         */
        bool hasMarkerAtCursor(void) const;

        /**
         * @brief Opens the marker editor for the cell of the cursor: a new marker, or the one that is there. Only in explored or revealed cells.
         * @return True, if the editor is open.
         */
        bool editMarkerAtCursor(void);

        /**
         * @brief Puts the next (step 1) or previous (step -1) text of 'User Marker Labels' into the marker editor. For the gamepad.
         */
        void cycleMarkerLabel(int step);

        /**
         * @brief Sets the marker with the text of the editor and closes the editor.
         */
        void confirmMarkerEdit(void);

        /**
         * @brief Closes the marker editor without changing anything.
         */
        void cancelMarkerEdit(void);

        bool isMarkerEditOpen(void) const;

        /**
         * @brief Removes the marker of the player in the cell of the cursor.
         */
        void removeMarkerAtCursor(void);

        /**
         * @brief Sets the texts of the buttons of the full map and the marker editor, e.g. for localization.
         */
        void setMarkerEditCaptions(const Ogre::String& setMarkerCaption, const Ogre::String& removeCaption, const Ogre::String& okCaption, const Ogre::String& cancelCaption);

        /**
         * @brief Sets the help text in the top right corner of the full map, e.g. which gamepad button does what. Empty hides it.
         */
        void setFullMapHint(const Ogre::String& hint);

        /**
         * @brief Gets the cell in which a world position of a scene lies, local to the scene: the same cell coordinates the markers of the player
         *        use (0, 0 = bottom left cell of the room). (-1, -1) if the scene is not on the map.
         */
        Ogre::Vector2 getSceneCellOfPosition(const Ogre::String& sceneName, const Ogre::Vector3& position) const;

        /**
         * @brief Gets whether the player has set an own marker in this cell of a scene (cell local to the scene, see getSceneCellOfPosition).
         */
        bool hasUserMarker(const Ogre::String& sceneName, int cellX, int cellY) const;

        /**
         * @brief Lua closure function gets called, after the player has set or changed an own marker. Signature: function(sceneName, cellX, cellY, label),
         *        the cell local to the scene. E.g. for a puzzle whose answer is a cell on the map.
         */
        void reactOnUserMarkerSet(luabind::object closureFunction);

        /////////////////////////////////////////////////////////////////////////////
        // Exploration

        /**
         * @brief Marks a scene as completed, e.g. when all its mysteries (puzzles) are solved. Its room gets a border in 'Completed Color'
         *        and the legend of the full map shows 'Completed Label'. Kept across scene changes and part of the exploration state.
         * @param[in] sceneName	Empty for the current scene.
         */
        void setSceneCompleted(const Ogre::String& sceneName, bool completed);

        bool isSceneCompleted(const Ogre::String& sceneName) const;

        /**
         * @brief Reveals a whole scene without exploring it (map station, map item). Revealed cells are drawn hatched.
         */
        void revealScene(const Ogre::String& sceneName);

        bool isSceneRevealed(const Ogre::String& sceneName) const;

        void revealAllScenes(void);

        /**
         * @brief Gets the explored cells of all scenes on the map in percent (0 .. 100).
         */
        Ogre::Real getCompletionPercent(void) const;

        /**
         * @brief Forgets all explored cells, revealed scenes and marker states, e.g. for a new game.
         */
        void resetExploration(void);

        /**
         * @brief Gets the whole exploration state (visited scenes, explored cells, revealed scenes and marker states) as one string,
         *        e.g. to put it as global string value into the save game.
         * @note  The state lives in the MiniMapModule of the app state, not in this component. So it survives scene changes, but not the end of the game.
         */
        Ogre::String getExplorationState(void) const;

        /**
         * @brief Replaces the whole exploration state by the one given via getExplorationState, e.g. after a save game has been loaded.
         *        An empty string forgets everything, like resetExploration.
         */
        void setExplorationState(const Ogre::String& explorationState);

        /**
         * @brief Sets the room colour of a scene. Without it, each scene gets a colour from a palette.
         */
        void setSceneColor(const Ogre::String& sceneName, const Ogre::Vector3& color);

        /**
         * @brief Sets the name shown on the map for a scene, e.g. 'Crystal Caves'. Optional: default is the scene name. Shown only with 'Show Scene Names'.
         */
        void setSceneDisplayName(const Ogre::String& sceneName, const Ogre::String& displayName);

    public:
        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: A Metroid / Castlevania like exploration map. All scenes connected via exit components (doors) with the current scene are laid out on a grid of cells. "
                   "Cells the target (e.g. the player) walks through are explored, scenes can be revealed via Lua (map station). "
                   "Shows room borders, door gaps, the player and markers (save points, teleporters, bosses, items, shops, locked doors, secrets). "
                   "Two views: a mini map in a corner and a full map with completion, legend, zoom and clickable markers. "
                   "Requirements: Place it on a global game object, e.g. the MainGameObject. Each scene needs saved bounds. The graphics come from 'ExplorationMap.png'.";
        }

        /**
         * @see	GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObject, luabind::class_<GameObjectController>& gameObjectController);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrTargetId(void)
        {
            return "Target Id";
        }
        static const Ogre::String AttrCellSize(void)
        {
            return "Cell Size";
        }
        static const Ogre::String AttrExploreSize(void)
        {
            return "Explore Size";
        }
        static const Ogre::String AttrAxis(void)
        {
            return "Axis";
        }
        static const Ogre::String AttrMiniMapPosition(void)
        {
            return "Mini Map Position";
        }
        static const Ogre::String AttrMiniMapSize(void)
        {
            return "Mini Map Size";
        }
        static const Ogre::String AttrMiniMapCellPixels(void)
        {
            return "Mini Map Cell Pixels";
        }
        static const Ogre::String AttrFullMapCellPixels(void)
        {
            return "Full Map Cell Pixels";
        }
        static const Ogre::String AttrShowMiniMapOnStart(void)
        {
            return "Show Mini Map On Start";
        }
        static const Ogre::String AttrMiniMapRound(void)
        {
            return "Mini Map Round";
        }
        static const Ogre::String AttrLayer(void)
        {
            return "Layer";
        }
        static const Ogre::String AttrShowSceneNames(void)
        {
            return "Show Scene Names";
        }
        static const Ogre::String AttrShowUnexploredMarkers(void)
        {
            return "Show Unexplored Markers";
        }
        static const Ogre::String AttrBackgroundColor(void)
        {
            return "Background Color";
        }
        static const Ogre::String AttrFrameColor(void)
        {
            return "Frame Color";
        }
        static const Ogre::String AttrDoorColor(void)
        {
            return "Door Color";
        }
        static const Ogre::String AttrCompletionLabel(void)
        {
            return "Completion Label";
        }
        static const Ogre::String AttrCompletedColor(void)
        {
            return "Completed Color";
        }
        static const Ogre::String AttrCompletedLabel(void)
        {
            return "Completed Label";
        }
        static const Ogre::String AttrCursorColor(void)
        {
            return "Cursor Color";
        }
        static const Ogre::String AttrUserMarkerLabels(void)
        {
            return "User Marker Labels";
        }
        static const Ogre::String AttrLayoutRootScene(void)
        {
            return "Layout Root Scene";
        }
        static const Ogre::String AttrSceneMapOffsets(void)
        {
            return "Scene Map Offsets";
        }
        static const Ogre::String AttrCheckMap(void)
        {
            return "Check Map";
        }
        static const Ogre::String AttrMapCheckResult(void)
        {
            return "Map Check Result";
        }
        static Ogre::String ActionCheckMap(void)
        {
            return "ExplorationMapCheckMap";
        }
        static const Ogre::String AttrButtonSkin(void)
        {
            return "Button Skin";
        }
        static const Ogre::String AttrEditBoxSkin(void)
        {
            return "Edit Box Skin";
        }
        static const Ogre::String AttrPanelSkin(void)
        {
            return "Panel Skin";
        }
        static const Ogre::String AttrMarkerCount(void)
        {
            return "Marker Count";
        }
        static const Ogre::String AttrMarkerType(void)
        {
            return "Marker Type ";
        }
        static const Ogre::String AttrMarkerTarget(void)
        {
            return "Marker Target ";
        }
        static const Ogre::String AttrMarkerLabel(void)
        {
            return "Marker Label ";
        }

    private:
        /**
         * @brief A scene as a room of cells on the map grid.
         */
        struct MapScene
        {
            Ogre::String sceneName;
            Ogre::Vector2 worldOrigin;
            Ogre::Vector2 worldSize;
            int cellX0;
            int cellY0;
            int cellWidth;
            int cellHeight;
            std::vector<SceneExitInfo> exits;
        };

        struct MapMarker
        {
            Ogre::String id;
            Ogre::String sceneName;
            Ogre::Vector3 worldPosition;
            Ogre::String type;
            Ogre::String label;
        };

        /**
         * @brief Everything needed to draw one cell. Prepared on the logic thread, so the render thread does not touch logic data.
         */
        struct CellDraw
        {
            int cellX;
            int cellY;
            bool explored;
            Ogre::Vector3 color;
            Ogre::Vector3 frameColor;
            Ogre::Vector3 doorColor;
            unsigned int borderMask;
            // Map space directions of the exits within this cell.
            std::vector<Ogre::Vector2> doorDirections;
        };

        struct MarkerDraw
        {
            Ogre::String id;
            Ogre::String type;
            Ogre::String state;
            // Continuous cell coordinates of the marker.
            Ogre::Vector2 cellSpace;
        };

        /**
         * @brief A marker the player set himself, in cells of the map grid.
         */
        struct UserMarkerDraw
        {
            int cellX;
            int cellY;
            Ogre::String label;
        };

        struct OverlayDraw
        {
            std::vector<MarkerDraw> markers;
            std::vector<UserMarkerDraw> userMarkers;
            bool showUnexploredMarkers;
            Ogre::Vector3 cursorColor;
        };

    private:
        // Logic thread

        /**
         * @brief Lays out all scenes connected with the current scene on the cell grid.
         */
        void buildLayout(void);

        /**
         * @brief Builds the layout of all rooms and writes the overlapping rooms and the doors that are not straight into 'Map Check Result' and the log.
         */
        void checkMap(void);

        /**
         * @brief Resolves the markers configured via attributes ('Scene:Id' or 'Id') into world positions.
         */
        void resolveAttributeMarkers(void);

        std::vector<MapMarker> getAllMarkers(void) const;

        /**
         * @brief Explores the cell the target stands in and, with 'Explore Size', all cells of the room whose centre lies in the window around
         *        the target. Returns true, if at least one of them was not explored before; newCells gets these cells (map grid).
         */
        bool exploreCurrentCell(std::vector<std::pair<int, int>>& newCells);

        bool getTargetCellSpace(Ogre::Vector2& cellSpace) const;

        /**
         * @brief Converts a world position of a scene into continuous cell coordinates of the map grid (y up).
         */
        Ogre::Vector2 toCellSpace(size_t sceneIndex, const Ogre::Vector3& worldPosition) const;

        int getCellOwner(int cellX, int cellY) const;

        Ogre::Vector3 getSceneColor(const Ogre::String& sceneName) const;

        /**
         * @brief Prepares the drawing data of a cell. Reads logic data: call on the logic thread, or inside a blocking render command.
         */
        CellDraw prepareCellDraw(size_t sceneIndex, int cellX, int cellY, bool explored) const;

        /**
         * @brief True, if the exit or the exit it leads to (in a scene on the map) is a secret passage (ExitComponent 'Is Secret'): no door gap is drawn.
         */
        bool isSecretExit(const Ogre::String& sceneName, const SceneExitInfo& exitInfo) const;

        /**
         * @brief Prepares the drawing data of all markers. Reads logic data, see prepareCellDraw.
         */
        OverlayDraw prepareOverlayDraw(void) const;

        Ogre::String getCompletionCaption(void) const;

        /**
         * @brief Gets whether a cell of the map grid is explored, or belongs to a revealed scene - i.e. whether it is drawn.
         */
        bool isCellKnown(int cellX, int cellY) const;

        /**
         * @brief Puts the cursor of the full map onto the cell of the target.
         */
        void resetMapCursor(void);

        /**
         * @brief Sets the cursor of the full map and shows, what is there (scene, marker text).
         */
        void setMapCursor(int cellX, int cellY);

        /**
         * @brief Gets the text shown for the cursor cell: the scene name and the text of the marker of the player, if there is one.
         */
        Ogre::String getCursorCaption(void) const;

        /**
         * @brief Sets the marker of the player in the cell of the editor with the given text and closes the editor.
         */
        void applyMarkerEdit(const Ogre::String& label);

        /**
         * @brief Runs the function on the logic thread, as long as this component lives. For MyGUI events, which come on the render thread.
         */
        void runOnLogicThread(std::function<void(void)> function);

        /**
         * @brief Rebuilds the current view on the render thread (blocking - only on mode changes, reveals, attribute changes).
         */
        void rebuildView(void);

        void destroyViewBlocking(void);

        // Render thread

        /**
         * @brief Builds the whole view. Runs inside a blocking render command, so it may read logic data while the logic thread waits.
         */
        void buildView(MapMode mode, const Ogre::Vector2& targetCellSpace, bool targetValid, const Ogre::String& completionCaption);

        void destroyView(void);

        /**
         * @brief Draws one cell (fill, walls, door gaps). Uses only the given data and render thread members.
         */
        void drawCell(const CellDraw& cellDraw);

        /**
         * @brief (Re)creates everything drawn on top of the cells: markers, the player cell and the player. Called after cells were added,
         *		  so they stay on top. Uses only the given data and render thread members.
         */
        void drawOverlays(const OverlayDraw& overlayDraw);

        void destroyOverlays(void);

        void setCompletionCaption(const Ogre::String& completionCaption);

        void setCursorCaption(const Ogre::String& cursorCaption);

        /**
         * @brief Shows or hides the marker editor. Uses only the given data and render thread members.
         */
        void showMarkerEditView(bool show, const Ogre::String& title, const Ogre::String& text);

        void setMarkerEditText(const Ogre::String& text);

        /**
         * @brief Gets the top left pixel position of a cell in the map content (size: viewCellPixels).
         */
        std::pair<int, int> getCellPixelPosition(int cellX, int cellY) const;

        Ogre::Vector2 cellSpaceToPixel(const Ogre::Vector2& cellSpace) const;

        bool isCellRendered(int cellX, int cellY) const;

        void onMarkerClicked(MyGUI::Widget* sender);

        void onContentPressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id);

        void onContentWheel(MyGUI::Widget* sender, int rel);

        // RUNS ON RENDER THREAD! Round mini map: hides the content widgets, which lie outside of the disc.
        void clipContentRound(bool force);

        void onEditButtonClicked(MyGUI::Widget* sender);

        void onMarkerEditAccept(MyGUI::EditBox* sender);

        void onMarkerEditTextChanged(MyGUI::EditBox* sender);

        // Attention: the last parameter is MyGUI::Char, a typedef of unsigned int.
        void onMarkerEditKeyPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, unsigned int character);

        // Render thread, every frame via tracked closure. Uses only captured values and render thread members.
        void updateTargetView(const Ogre::Vector2& targetCellSpace, bool targetValid, const std::pair<int, int>& cursorCell, bool cursorValid, Ogre::Real renderDt);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* targetId;
        Variant* cellSize;
        Variant* exploreSize;
        Variant* axis;
        Variant* miniMapPosition;
        Variant* miniMapSize;
        Variant* miniMapCellPixels;
        Variant* fullMapCellPixels;
        Variant* showMiniMapOnStart;
        Variant* miniMapRound;
        Variant* layer;
        Variant* showSceneNames;
        Variant* showUnexploredMarkers;
        Variant* backgroundColor;
        Variant* frameColor;
        Variant* doorColor;
        Variant* completionLabel;
        Variant* completedColor;
        Variant* completedLabel;
        Variant* cursorColor;
        Variant* userMarkerLabels;
        Variant* layoutRootScene;
        Variant* sceneMapOffsets;
        Variant* checkMapButton;
        Variant* mapCheckResult;
        Variant* buttonSkin;
        Variant* editBoxSkin;
        Variant* panelSkin;
        Variant* markerCount;
        std::vector<Variant*> markerTypes;
        std::vector<Variant*> markerTargets;
        std::vector<Variant*> markerLabels;

        // Logic thread data. The render thread reads it only inside enqueueAndWait commands, while the logic thread waits.
        bool bConnected;
        bool xyAxisUsed;
        std::vector<MapScene> mapScenes;
        std::map<Ogre::String, size_t> sceneIndices;
        std::map<std::pair<int, int>, int> cellOwners;
        int gridMinX;
        int gridMinY;
        int gridMaxX;
        int gridMaxY;
        int currentSceneIndex;
        // Found by buildLayout: overlapping rooms and doors that are not straight, see checkMap.
        std::vector<Ogre::String> layoutProblems;
        size_t layoutDoorCount;
        std::pair<int, int> lastTargetCell;
        bool hasLastTargetCell;
        Ogre::Real exploreTimer;
        MapMode mapMode;
        bool miniMapEnabled;
        std::vector<MapMarker> attributeMarkers;
        std::vector<MapMarker> luaMarkers;
        std::map<Ogre::String, Ogre::Vector3> sceneColors;
        std::map<Ogre::String, Ogre::String> sceneDisplayNames;
        std::map<Ogre::String, Ogre::String> markerTypeDisplayNames;
        luabind::object markerClickedClosureFunction;
        luabind::object userMarkerSetClosureFunction;
        // Cursor of the full map, in cells of the map grid.
        std::pair<int, int> cursorCell;
        bool cursorValid;
        bool markerEditOpen;
        std::pair<int, int> markerEditCell;
        int markerLabelIndex;
        Ogre::String setMarkerCaption;
        Ogre::String removeMarkerCaption;
        Ogre::String okCaption;
        Ogre::String cancelCaption;
        Ogre::String fullMapHint;

        // Render thread data
        MapMode builtMode;
        MyGUI::Widget* viewRoot;
        // Full map only: a second top level widget in the layer "Popup" for the buttons and the marker editor. MyGUI batches the widgets of one
        // top level widget by texture and draws all texts of it after all images, so inside viewRoot the room labels, the cursor and the map
        // background were drawn over the editor and the buttons. A top level widget of its own gets its own layer node, drawn after the map.
        MyGUI::Widget* viewUiRoot;
        MyGUI::Widget* viewContent;
        MyGUI::TextBox* completionTextBox;
        MyGUI::TextBox* cursorTextBox;
        MyGUI::ImageBox* cursorImageBox;
        MyGUI::Widget* markerEditPanel;
        MyGUI::TextBox* markerEditTitle;
        MyGUI::EditBox* markerEditBox;
        // The text typed into the editor, so that a rebuild of the view keeps it.
        Ogre::String renderMarkerEditText;
        bool renderMarkerEditShown;
        // Smoothed point of the content, which is kept in the middle of the view.
        Ogre::Vector2 viewFocus;
        bool viewFocusValid;
        MyGUI::ImageBox* targetCellHighlight;
        MyGUI::ImageBox* targetImageBox;
        std::vector<MyGUI::Widget*> overlayWidgets;
        std::map<std::pair<int, int>, MyGUI::ImageBox*> cellFillWidgets;
        int viewCellPixels;
        int viewGridMinX;
        int viewGridMaxY;
        Ogre::Vector2 fullMapPan;
        Ogre::Real fullMapZoom;
        Ogre::Real pulseTime;
        // Round mini map: radius of the disc in pixels (0 = rectangular view) and what the circular clipping last saw.
        int roundRadius;
        MyGUI::IntPoint roundClipPosition;
        size_t roundClipChildCount;
        // setMiniMapAlpha: the value of the logic thread and the copy of the render thread (buildView applies it to a rebuilt mini map).
        Ogre::Real miniMapAlpha;
        Ogre::Real renderMiniMapAlpha;
    };

}; // namespace end

#endif
