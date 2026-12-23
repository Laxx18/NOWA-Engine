#include "NOWAPrecompiled.h"
#include "ExplorationMapComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "main/AppStateManager.h"
#include "main/Core.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "modules/MiniMapModule.h"
#include "modules/TranslationModule.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

#include "MyGUI_TextIterator.h"
#include "MyGUI_TextureUtility.h"
#include <MyGUI.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <sstream>

namespace
{
    // The atlas with all map graphics. Layout (pixels):
    //   (0,0) white, (32,0) cell fill, (64,0) hatched fill, (96,0) cell highlight
    //   (x,32) and (x,64): 16 border variants (bit 1 left, 2 right, 4 top, 8 bottom), 32x32 each
    //   (x,96) and (x,128): icons 32x32
    //   (256,0) disc 256x256 (round mini map background), (256,256) ring 256x256 (round mini map frame). The atlas is 512x512.
    const Ogre::String ATLAS_TEXTURE = "ExplorationMap.png";

    struct AtlasRect
    {
        int x;
        int y;
        int width;
        int height;
    };

    const AtlasRect ATLAS_WHITE = {0, 0, 8, 8};
    const AtlasRect ATLAS_DISC = {256, 0, 256, 256};
    const AtlasRect ATLAS_RING = {256, 256, 256, 256};
    const AtlasRect ATLAS_FILL = {32, 0, 32, 32};
    const AtlasRect ATLAS_FILL_KNOWN = {64, 0, 32, 32};
    const AtlasRect ATLAS_HIGHLIGHT = {96, 0, 32, 32};

    const AtlasRect ATLAS_ICON_PLAYER = {0, 96, 32, 32};
    const AtlasRect ATLAS_ICON_SAVE = {32, 96, 32, 32};
    const AtlasRect ATLAS_ICON_TELEPORTER = {64, 96, 32, 32};
    const AtlasRect ATLAS_ICON_BOSS = {96, 96, 32, 32};
    const AtlasRect ATLAS_ICON_ITEM = {128, 96, 32, 32};
    const AtlasRect ATLAS_ICON_ITEM_COLLECTED = {160, 96, 32, 32};
    const AtlasRect ATLAS_ICON_SHOP = {192, 96, 32, 32};
    const AtlasRect ATLAS_ICON_LOCKED = {224, 96, 32, 32};
    const AtlasRect ATLAS_ICON_SECRET = {0, 128, 32, 32};
    const AtlasRect ATLAS_ICON_CUSTOM = {32, 128, 32, 32};
    const AtlasRect ATLAS_ICON_BOSS_DEFEATED = {64, 128, 32, 32};

    const unsigned int BORDER_LEFT = 1;
    const unsigned int BORDER_RIGHT = 2;
    const unsigned int BORDER_TOP = 4;
    const unsigned int BORDER_BOTTOM = 8;

    // How often the cell of the target is checked, in seconds.
    const Ogre::Real EXPLORE_INTERVAL = 0.1f;

    // Revealed but not explored cells: room colour times this factor.
    const Ogre::Real REVEALED_COLOR_FACTOR = 0.55f;

    const Ogre::Real FULL_MAP_MIN_ZOOM = 0.25f;
    const Ogre::Real FULL_MAP_MAX_ZOOM = 4.0f;

    // Room colours for scenes without setSceneColor.
    const Ogre::Vector3 ROOM_PALETTE[] = {Ogre::Vector3(0.67f, 0.31f, 0.78f), Ogre::Vector3(0.24f, 0.55f, 0.86f), Ogre::Vector3(0.27f, 0.75f, 0.47f), Ogre::Vector3(0.90f, 0.55f, 0.24f), Ogre::Vector3(0.85f, 0.30f, 0.40f),
        Ogre::Vector3(0.20f, 0.70f, 0.75f), Ogre::Vector3(0.80f, 0.72f, 0.28f), Ogre::Vector3(0.45f, 0.40f, 0.85f)};
    const size_t ROOM_PALETTE_COUNT = sizeof(ROOM_PALETTE) / sizeof(ROOM_PALETTE[0]);

    const std::vector<Ogre::String> MARKER_TYPES = {"SavePoint", "Teleporter", "Boss", "Item", "Shop", "LockedDoor", "Secret", "Custom"};

    void setAtlasImage(MyGUI::ImageBox* imageBox, const AtlasRect& rect)
    {
        imageBox->setImageInfo(ATLAS_TEXTURE, MyGUI::IntCoord(rect.x, rect.y, rect.width, rect.height), MyGUI::IntSize(rect.width, rect.height));
        // Attention: setImageInfo only defines the image tiles. The selected index stays ITEM_NONE, and then MyGUI draws nothing at all -
        // the reason why the first version showed no background, no frame and no cells.
        imageBox->setImageIndex(0);
    }

    AtlasRect getBorderRect(unsigned int mask)
    {
        AtlasRect rect = {static_cast<int>(mask % 8) * 32, 32 + static_cast<int>(mask / 8) * 32, 32, 32};
        return rect;
    }

    AtlasRect getMarkerIconRect(const Ogre::String& type, const Ogre::String& state)
    {
        const bool collected = "collected" == state;

        if ("SavePoint" == type)
        {
            return ATLAS_ICON_SAVE;
        }
        if ("Teleporter" == type)
        {
            return ATLAS_ICON_TELEPORTER;
        }
        if ("Boss" == type)
        {
            if (true == collected)
            {
                return ATLAS_ICON_BOSS_DEFEATED;
            }
            return ATLAS_ICON_BOSS;
        }
        if ("Item" == type)
        {
            if (true == collected)
            {
                return ATLAS_ICON_ITEM_COLLECTED;
            }
            return ATLAS_ICON_ITEM;
        }
        if ("Shop" == type)
        {
            return ATLAS_ICON_SHOP;
        }
        if ("LockedDoor" == type)
        {
            return ATLAS_ICON_LOCKED;
        }
        if ("Secret" == type)
        {
            return ATLAS_ICON_SECRET;
        }
        return ATLAS_ICON_CUSTOM;
    }

    MyGUI::ImageBox* createAtlasImageBox(MyGUI::Widget* parent, const MyGUI::IntCoord& coord, const AtlasRect& rect)
    {
        MyGUI::ImageBox* imageBox = parent->createWidget<MyGUI::ImageBox>("ImageBox", coord, MyGUI::Align::Default);
        setAtlasImage(imageBox, rect);
        imageBox->setNeedMouseFocus(false);
        return imageBox;
    }

    int clampInt(int value, int minValue, int maxValue)
    {
        return std::max(minValue, std::min(value, maxValue));
    }

    // Map offset (in world units) -> first cell. Attention: formerly std::round, which rounds .5 AWAY FROM ZERO. Room offsets are relative to
    // the scene the layout starts from, so the same room edge was a positive x.5 in one level and a negative x.5 in another and was rounded
    // once up and once down. E.g. from Level24: Level20 spans -90..-65, Level25 -65..-35 (they touch exactly). Level25 starts at cell
    // round(-6.5) = -7, but Level20 has 3 rows (2.5 rounded up) from -9 to -7: one whole row overlapped. Level25 then counted as "rendered" by
    // the explored cells of Level20 (its name appeared although never visited) and both rooms seemed to lie on top of each other.
    // Always rounding .5 up keeps two touching rooms on the same side of the edge, from wherever the layout starts.
    int toCellIndex(Ogre::Real value)
    {
        return static_cast<int>(std::floor(value + 0.5f));
    }

    // Number of cells a room covers: rounded half down (2.5 -> 2), see buildLayout.
    int toCellCount(Ogre::Real value)
    {
        return static_cast<int>(std::ceil(value - 0.5f));
    }

    // Cell of a position within a room, local to the room (0 .. cellCount - 1). Proportional like toCellSpace, so the exits land in the same
    // cells as their door gaps.
    int toLocalCell(Ogre::Real localPosition, Ogre::Real worldSize, int cellCount)
    {
        if (worldSize <= 0.0f)
        {
            return 0;
        }
        return clampInt(static_cast<int>(std::floor(localPosition / worldSize * static_cast<Ogre::Real>(cellCount))), 0, cellCount - 1);
    }

    // 'Level25:0 1; Level26:-1 0' -> scene name -> cells
    std::map<Ogre::String, Ogre::Vector2> parseSceneMapOffsets(const Ogre::String& text)
    {
        std::map<Ogre::String, Ogre::Vector2> offsets;
        for (Ogre::String entry : Ogre::StringUtil::split(text, ";"))
        {
            Ogre::StringUtil::trim(entry);
            const size_t found = entry.find(':');
            if (true == entry.empty() || Ogre::String::npos == found)
            {
                continue;
            }

            Ogre::String sceneName = entry.substr(0, found);
            Ogre::StringUtil::trim(sceneName);
            const Ogre::StringVector values = Ogre::StringUtil::split(entry.substr(found + 1), " ,");
            if (true == sceneName.empty() || values.size() < 2)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] Invalid Scene Map Offsets entry: '" + entry + "'. Expected e.g. 'Level25:0 1'.");
                continue;
            }
            offsets[sceneName] = Ogre::Vector2(Ogre::StringConverter::parseReal(values[0]), Ogre::StringConverter::parseReal(values[1]));
        }
        return offsets;
    }

    // Separators of the exploration state, see getExplorationState. Example:
    //   "V>Level1,Level2|R>Level3|E>Level1:0_0,1_0;Level2:3_4|M>Boss1:collected"
    // Attention: the state is written as global string value into the save game, one line "Name=String=Value". So neither '=', nor '[' (starts the
    // next section of the file), nor a line break may occur in it. None of the separators below is one of them.
    const Ogre::String STATE_FORBIDDEN_CHARACTERS = "=[]\r\n|;:,>";

    bool isValidStateToken(const Ogre::String& token)
    {
        return false == token.empty() && Ogre::String::npos == token.find_first_of(STATE_FORBIDDEN_CHARACTERS);
    }

    // The texts of the markers of the player may contain anything. In the exploration state every separator, '%', space, control character
    // and every byte that is not ASCII (umlauts in UTF-8) is written as %XX.
    Ogre::String encodeStateText(const Ogre::String& text)
    {
        const char* hexDigits = "0123456789ABCDEF";
        Ogre::String result;
        for (const char character : text)
        {
            const unsigned char byte = static_cast<unsigned char>(character);
            if (byte <= 0x20 || byte >= 0x7F || '%' == character || Ogre::String::npos != STATE_FORBIDDEN_CHARACTERS.find(character))
            {
                result += '%';
                result += hexDigits[byte >> 4];
                result += hexDigits[byte & 0x0F];
            }
            else
            {
                result += character;
            }
        }
        return result;
    }

    int getHexValue(char character)
    {
        if (character >= '0' && character <= '9')
        {
            return character - '0';
        }
        if (character >= 'A' && character <= 'F')
        {
            return character - 'A' + 10;
        }
        if (character >= 'a' && character <= 'f')
        {
            return character - 'a' + 10;
        }
        return -1;
    }

    Ogre::String decodeStateText(const Ogre::String& text)
    {
        Ogre::String result;
        for (size_t i = 0; i < text.size(); i++)
        {
            if ('%' == text[i] && i + 2 < text.size())
            {
                const int high = getHexValue(text[i + 1]);
                const int low = getHexValue(text[i + 2]);
                if (high >= 0 && low >= 0)
                {
                    result += static_cast<char>(high * 16 + low);
                    i += 2;
                    continue;
                }
            }
            result += text[i];
        }
        return result;
    }

    // Tint of the markers the player set himself.
    const Ogre::Vector3 USER_MARKER_COLOR(1.0f, 0.82f, 0.25f);

    // How fast the full map follows the cursor, the higher the faster.
    const Ogre::Real CURSOR_FOLLOW_SPEED = 12.0f;

    // Longest text of a marker of the player.
    const size_t USER_MARKER_MAX_TEXT_LENGTH = 48;
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    ExplorationMapComponent::ExplorationMapComponent() :
        GameObjectComponent(),
        name("ExplorationMapComponent"),
        activated(new Variant(ExplorationMapComponent::AttrActivated(), true, this->attributes)),
        targetId(new Variant(ExplorationMapComponent::AttrTargetId(), static_cast<unsigned long>(0), this->attributes, true)),
        cellSize(new Variant(ExplorationMapComponent::AttrCellSize(), 10.0f, this->attributes)),
        exploreSize(new Variant(ExplorationMapComponent::AttrExploreSize(), Ogre::Vector2::ZERO, this->attributes)),
        axis(new Variant(ExplorationMapComponent::AttrAxis(), std::vector<Ogre::String>{"X,Y", "X,Z"}, this->attributes)),
        miniMapPosition(new Variant(ExplorationMapComponent::AttrMiniMapPosition(), Ogre::Vector2(0.77f, 0.03f), this->attributes)),
        miniMapSize(new Variant(ExplorationMapComponent::AttrMiniMapSize(), Ogre::Vector2(0.2f, 0.24f), this->attributes)),
        miniMapCellPixels(new Variant(ExplorationMapComponent::AttrMiniMapCellPixels(), 14, this->attributes)),
        fullMapCellPixels(new Variant(ExplorationMapComponent::AttrFullMapCellPixels(), 28, this->attributes)),
        showMiniMapOnStart(new Variant(ExplorationMapComponent::AttrShowMiniMapOnStart(), true, this->attributes)),
        miniMapRound(new Variant(ExplorationMapComponent::AttrMiniMapRound(), false, this->attributes)),
        layer(new Variant(ExplorationMapComponent::AttrLayer(), std::vector<Ogre::String>{"Overlapped", "Back", "Middle", "Main", "Popup"}, this->attributes)),
        showSceneNames(new Variant(ExplorationMapComponent::AttrShowSceneNames(), true, this->attributes)),
        showUnexploredMarkers(new Variant(ExplorationMapComponent::AttrShowUnexploredMarkers(), false, this->attributes)),
        backgroundColor(new Variant(ExplorationMapComponent::AttrBackgroundColor(), Ogre::Vector4(0.05f, 0.06f, 0.12f, 0.85f), this->attributes)),
        frameColor(new Variant(ExplorationMapComponent::AttrFrameColor(), Ogre::Vector3(0.85f, 0.9f, 1.0f), this->attributes)),
        doorColor(new Variant(ExplorationMapComponent::AttrDoorColor(), Ogre::Vector3(0.45f, 0.85f, 1.0f), this->attributes)),
        completionLabel(new Variant(ExplorationMapComponent::AttrCompletionLabel(), Ogre::String("Map"), this->attributes)),
        completedColor(new Variant(ExplorationMapComponent::AttrCompletedColor(), Ogre::Vector3(0.3f, 0.95f, 0.4f), this->attributes)),
        completedLabel(new Variant(ExplorationMapComponent::AttrCompletedLabel(), Ogre::String("All Mysteries Solved"), this->attributes)),
        cursorColor(new Variant(ExplorationMapComponent::AttrCursorColor(), Ogre::Vector3(1.0f, 0.85f, 0.2f), this->attributes)),
        userMarkerLabels(new Variant(ExplorationMapComponent::AttrUserMarkerLabels(), Ogre::String("Locked Door;Come Back Later;Secret?;Treasure;Danger"), this->attributes)),
        layoutRootScene(new Variant(ExplorationMapComponent::AttrLayoutRootScene(), Ogre::String(""), this->attributes)),
        sceneMapOffsets(new Variant(ExplorationMapComponent::AttrSceneMapOffsets(), Ogre::String(""), this->attributes)),
        checkMapButton(new Variant(ExplorationMapComponent::AttrCheckMap(), Ogre::String("Check Map"), this->attributes)),
        mapCheckResult(new Variant(ExplorationMapComponent::AttrMapCheckResult(), Ogre::String(""), this->attributes)),
        buttonSkin(new Variant(ExplorationMapComponent::AttrButtonSkin(), Ogre::String("WoodButton"), this->attributes)),
        editBoxSkin(new Variant(ExplorationMapComponent::AttrEditBoxSkin(), Ogre::String("WoodEditBox"), this->attributes)),
        panelSkin(new Variant(ExplorationMapComponent::AttrPanelSkin(), Ogre::String("WoodWindow"), this->attributes)),
        markerCount(new Variant(ExplorationMapComponent::AttrMarkerCount(), 0, this->attributes)),
        bConnected(false),
        xyAxisUsed(true),
        gridMinX(0),
        gridMinY(0),
        gridMaxX(0),
        gridMaxY(0),
        currentSceneIndex(-1),
        layoutDoorCount(0),
        lastTargetCell(0, 0),
        hasLastTargetCell(false),
        exploreTimer(0.0f),
        mapMode(MapMode::HIDDEN),
        miniMapEnabled(true),
        cursorCell(0, 0),
        cursorValid(false),
        markerEditOpen(false),
        markerEditCell(0, 0),
        markerLabelIndex(-1),
        setMarkerCaption("Set Marker"),
        removeMarkerCaption("Remove Marker"),
        okCaption("OK"),
        cancelCaption("Cancel"),
        builtMode(MapMode::HIDDEN),
        viewRoot(nullptr),
        viewUiRoot(nullptr),
        viewContent(nullptr),
        completionTextBox(nullptr),
        cursorTextBox(nullptr),
        cursorImageBox(nullptr),
        markerEditPanel(nullptr),
        markerEditTitle(nullptr),
        markerEditBox(nullptr),
        renderMarkerEditShown(false),
        viewFocus(Ogre::Vector2::ZERO),
        viewFocusValid(false),
        targetCellHighlight(nullptr),
        targetImageBox(nullptr),
        viewCellPixels(14),
        viewGridMinX(0),
        viewGridMaxY(0),
        fullMapPan(Ogre::Vector2::ZERO),
        fullMapZoom(1.0f),
        pulseTime(0.0f),
        roundRadius(0),
        roundClipPosition(0, 0),
        roundClipChildCount(0),
        miniMapAlpha(1.0f),
        renderMiniMapAlpha(1.0f)
    {
        this->targetId->setDescription("The id of the game object that explores the map, e.g. the global player.");
        this->cellSize->setDescription("The size of one map cell in world units. A scene becomes a room of 'bounds size / cell size' cells.");
        this->exploreSize->setDescription("Width and height of the window around the target in world units, in which cells are explored: every cell of the current room, "
                                          "whose centre lies in the window. E.g. twice the cell size (20 20 at cell size 10) explores always the 2 x 2 cells nearest "
                                          "to the target, also while jumping through a cell corner or a shaft. 0 0: only the cell the target stands in.");
        this->axis->setDescription("'X,Y' for a side view (Jump'n'Run), 'X,Z' for a top view (-Z is up on the map).");
        this->miniMapPosition->setDescription("Relative screen position of the mini map (top left corner).");
        this->miniMapSize->setDescription("Relative screen size of the mini map.");
        this->miniMapCellPixels->setDescription("Size of one cell on the mini map in pixels.");
        this->fullMapCellPixels->setDescription("Size of one cell on the full map in pixels, before zooming.");
        this->showMiniMapOnStart->setDescription("Shows the mini map when the simulation starts.");
        this->miniMapRound->setDescription("Round mini map with a ring as frame. The diameter is the smaller side of 'Mini Map Size'; the disc sticks to the screen side, which the rectangle is nearer to (e.g. right). "
                                           "Needs the 512x512 'ExplorationMap.png' with disc and ring.");
        this->layer->setDescription("The MyGUI layer of the map.");
        this->showSceneNames->setDescription("Shows the scene names on the mini map and the full map, e.g. for debugging. The name is the scene name, unless set via setSceneDisplayName.");
        this->showUnexploredMarkers->setDescription("Shows markers also in cells, which are neither explored nor revealed.");
        this->backgroundColor->setDescription("Background colour of the map, the fourth component is the opacity.");
        this->frameColor->setDescription("Colour of the frame around the map.");
        this->doorColor->setDescription("Colour of the door gaps.");
        this->completionLabel->setDescription("Text in front of the completion percentage on the full map, e.g. 'Map' or 'Karte'.");
        this->completedColor->setDescription("Border colour of the rooms of scenes, whose mysteries are all solved (setSceneCompleted via Lua).");
        this->completedLabel->setDescription("Legend text for the rooms of scenes, whose mysteries are all solved, e.g. 'All Mysteries Solved'.");
        this->cursorColor->setDescription("Colour of the cursor of the full map, with which the player sets his own markers.");
        this->userMarkerLabels->setDescription("Texts the player can choose for his own markers without a keyboard (gamepad), separated by ';'. Typed texts work too.");
        this->layoutRootScene->setDescription("Scene from which all rooms are placed, e.g. 'Level1'. Then the map looks the same in every level and the Scene Map Offsets always "
                                              "move the same rooms. Empty: from the current scene (as before), the map then may differ a bit from level to level, "
                                              "because the levels do not form an exact grid. A scene that cannot be reached from the root uses its own scene as root.");
        this->sceneMapOffsets->setDescription("Moves rooms on the map by whole cells, e.g. 'Level25:0 1; Level26:-1 0'. Normally not needed: every room snaps with its door "
                                              "straight to the door of the room it is reached from. A room reached through a moved room moves along. For rooms that still "
                                              "overlap, see the log line '[ExplorationMapComponent] Map overlap'.");
        this->checkMapButton->addUserData(GameObject::AttrActionExec());
        this->checkMapButton->addUserData(GameObject::AttrActionExecId(), ExplorationMapComponent::ActionCheckMap());
        this->checkMapButton->addUserData(GameObject::AttrActionNeedRefresh());
        this->checkMapButton->setDescription("Checks the whole map from the saved scene files (save the level first): rooms that overlap and doors that are not straight "
                                             "(diagonal or a cell apart). The result is shown in 'Map Check Result' and every problem is written to the log.");
        this->mapCheckResult->addUserData(GameObject::AttrActionReadOnly());
        this->mapCheckResult->setDescription("Result of 'Check Map'. Not saved.");
        this->buttonSkin->setDescription("MyGUI skin of the buttons of the full map and the marker editor, e.g. WoodButton like the menus. 'Button' = MyGUI default.");
        this->editBoxSkin->setDescription("MyGUI skin of the text field of the marker editor, e.g. WoodEditBox. 'EditBox' = MyGUI default.");
        this->panelSkin->setDescription("MyGUI skin of the background of the marker editor, e.g. WoodWindow. Empty: the dark panel with the cursor coloured frame.");
        this->markerCount->setDescription("Count of markers configured here. Markers can also be added via Lua (addMarker).");

        this->frameColor->addUserData(GameObject::AttrActionColorDialog());
        this->doorColor->addUserData(GameObject::AttrActionColorDialog());
        this->completedColor->addUserData(GameObject::AttrActionColorDialog());
        this->cursorColor->addUserData(GameObject::AttrActionColorDialog());
        this->markerCount->addUserData(GameObject::AttrActionNeedRefresh());

        this->markerTypeDisplayNames["SavePoint"] = "Save Point";
        this->markerTypeDisplayNames["Teleporter"] = "Teleporter";
        this->markerTypeDisplayNames["Boss"] = "Boss";
        this->markerTypeDisplayNames["Item"] = "Item";
        this->markerTypeDisplayNames["Shop"] = "Shop";
        this->markerTypeDisplayNames["LockedDoor"] = "Locked Door";
        this->markerTypeDisplayNames["Secret"] = "Secret";
        this->markerTypeDisplayNames["Custom"] = "Marker";
        this->markerTypeDisplayNames["User"] = "My Marker";
    }

    ExplorationMapComponent::~ExplorationMapComponent(void)
    {
        if (nullptr != this->viewRoot)
        {
            this->destroyViewBlocking();
        }
    }

    void ExplorationMapComponent::initialise()
    {
    }

    const Ogre::String& ExplorationMapComponent::getName() const
    {
        return this->name;
    }

    void ExplorationMapComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<ExplorationMapComponent>(ExplorationMapComponent::getStaticClassId(), ExplorationMapComponent::getStaticClassName());
    }

    void ExplorationMapComponent::shutdown()
    {
    }

    void ExplorationMapComponent::uninstall()
    {
    }

    void ExplorationMapComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool ExplorationMapComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TargetId")
        {
            this->targetId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CellSize")
        {
            this->cellSize->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ExploreSize")
        {
            this->exploreSize->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Axis")
        {
            this->axis->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MiniMapPosition")
        {
            this->miniMapPosition->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MiniMapSize")
        {
            this->miniMapSize->setValue(XMLConverter::getAttribVector2(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MiniMapCellPixels")
        {
            this->miniMapCellPixels->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 14));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FullMapCellPixels")
        {
            this->fullMapCellPixels->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 28));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShowMiniMapOnStart")
        {
            this->showMiniMapOnStart->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MiniMapRound")
        {
            this->miniMapRound->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Layer")
        {
            this->layer->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShowSceneNames")
        {
            this->showSceneNames->setValue(XMLConverter::getAttribBool(propertyElement, "data", true));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ShowUnexploredMarkers")
        {
            this->showUnexploredMarkers->setValue(XMLConverter::getAttribBool(propertyElement, "data", false));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BackgroundColor")
        {
            this->backgroundColor->setValue(XMLConverter::getAttribVector4(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "FrameColor")
        {
            this->frameColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DoorColor")
        {
            this->doorColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CompletionLabel")
        {
            this->completionLabel->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CompletedColor")
        {
            this->completedColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CompletedLabel")
        {
            this->completedLabel->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "CursorColor")
        {
            this->cursorColor->setValue(XMLConverter::getAttribVector3(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "UserMarkerLabels")
        {
            this->userMarkerLabels->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LayoutRootScene")
        {
            this->layoutRootScene->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SceneMapOffsets")
        {
            this->sceneMapOffsets->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ButtonSkin")
        {
            this->buttonSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "EditBoxSkin")
        {
            this->editBoxSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PanelSkin")
        {
            this->panelSkin->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        unsigned int count = 0;
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MarkerCount")
        {
            count = XMLConverter::getAttribUnsignedInt(propertyElement, "data", 0);
            propertyElement = propertyElement->next_sibling("property");
        }
        this->setMarkerCount(count);

        for (unsigned int i = 0; i < count; i++)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MarkerType" + Ogre::StringConverter::toString(i))
            {
                this->markerTypes[i]->setListSelectedValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MarkerTarget" + Ogre::StringConverter::toString(i))
            {
                this->markerTargets[i]->setValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MarkerLabel" + Ogre::StringConverter::toString(i))
            {
                this->markerLabels[i]->setValue(XMLConverter::getAttrib(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
        }

        return true;
    }

    GameObjectCompPtr ExplorationMapComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        // A map exists once, on a global game object.
        return nullptr;
    }

    bool ExplorationMapComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[ExplorationMapComponent] Init exploration map component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool ExplorationMapComponent::connect(void)
    {
        this->bConnected = true;
        this->hasLastTargetCell = false;
        this->exploreTimer = 0.0f;
        this->fullMapZoom = 1.0f;
        this->cursorValid = false;
        this->markerEditOpen = false;

        this->buildLayout();
        this->resolveAttributeMarkers();

        // The cells around the target are explored right away.
        std::vector<std::pair<int, int>> newCells;
        this->exploreCurrentCell(newCells);

        this->miniMapEnabled = this->showMiniMapOnStart->getBool();
        this->mapMode = MapMode::HIDDEN;
        if (true == this->activated->getBool() && true == this->miniMapEnabled)
        {
            this->mapMode = MapMode::MINI;
        }

        this->rebuildView();
        return true;
    }

    bool ExplorationMapComponent::disconnect(void)
    {
        this->bConnected = false;

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        this->mapMode = MapMode::HIDDEN;
        this->cursorValid = false;
        this->markerEditOpen = false;
        this->destroyViewBlocking();

        this->luaMarkers.clear();
        this->markerClickedClosureFunction = luabind::object();
        this->userMarkerSetClosureFunction = luabind::object();
        return true;
    }

    bool ExplorationMapComponent::onCloned(void)
    {
        return true;
    }

    void ExplorationMapComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();

        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->removeTrackedClosure(id);

        this->destroyViewBlocking();
    }

    void ExplorationMapComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->activated->getBool() || false == this->bConnected || this->currentSceneIndex < 0)
        {
            return;
        }

        // Exploration runs also while the map is hidden.
        this->exploreTimer -= dt;
        if (this->exploreTimer <= 0.0f)
        {
            this->exploreTimer = EXPLORE_INTERVAL;

            std::vector<std::pair<int, int>> newCells;
            if (true == this->exploreCurrentCell(newCells) && MapMode::HIDDEN != this->mapMode)
            {
                // Attention: NOT enqueueAndWait. A blocking round trip waits for the running frame (several ms) and made the picture stutter,
                // see GameObjectController::deleteGameObjectImmediately. Everything the render thread needs is prepared here and copied.
                std::vector<CellDraw> cellDraws;
                cellDraws.reserve(newCells.size());
                for (const std::pair<int, int>& cell : newCells)
                {
                    cellDraws.push_back(this->prepareCellDraw(static_cast<size_t>(this->currentSceneIndex), cell.first, cell.second, true));
                }
                const OverlayDraw overlayDraw = this->prepareOverlayDraw();
                const Ogre::String completionCaption = this->getCompletionCaption();

                NOWA::GraphicsModule::RenderCommand renderCommand = [this, cellDraws, overlayDraw, completionCaption]()
                {
                    for (const CellDraw& cellDraw : cellDraws)
                    {
                        this->drawCell(cellDraw);
                    }
                    this->drawOverlays(overlayDraw);
                    this->setCompletionCaption(completionCaption);
                };
                NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ExplorationMapComponent::update drawCell");
            }
        }

        if (MapMode::HIDDEN == this->mapMode)
        {
            return;
        }

        Ogre::Vector2 targetCellSpace = Ogre::Vector2::ZERO;
        const bool targetValid = this->getTargetCellSpace(targetCellSpace);
        const std::pair<int, int> cursorCell = this->cursorCell;
        const bool cursorValid = MapMode::FULL == this->mapMode && true == this->cursorValid;

        auto closureFunction = [this, targetCellSpace, targetValid, cursorCell, cursorValid](Ogre::Real renderDt)
        {
            this->updateTargetView(targetCellSpace, targetValid, cursorCell, cursorValid, renderDt);
        };
        Ogre::String id = this->gameObjectPtr->getName() + this->getClassName() + "::update" + Ogre::StringConverter::toString(this->index);
        NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, false);
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Logic thread

    void ExplorationMapComponent::buildLayout(void)
    {
        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();

        // In NOWA-Design levels may have been edited since the last simulation. In the game the scene files never change.
        if (false == Core::getSingletonPtr()->getIsGame())
        {
            miniMapModule->clearSceneCache();
        }

        this->mapScenes.clear();
        this->sceneIndices.clear();
        this->cellOwners.clear();
        this->currentSceneIndex = -1;
        this->layoutProblems.clear();
        this->layoutDoorCount = 0;
        this->gridMinX = 0;
        this->gridMinY = 0;
        this->gridMaxX = 0;
        this->gridMaxY = 0;

        this->xyAxisUsed = "X,Y" == this->axis->getListSelectedValue();

        const Ogre::String currentSceneName = Core::getSingletonPtr()->getSceneName();

        // A fixed root makes the map the same in every level. The current scene must be reachable from it, else it is the root itself.
        std::vector<MiniMapModule::SceneLayout> sceneLayouts;
        const Ogre::String rootSceneName = this->layoutRootScene->getString();
        if (false == rootSceneName.empty() && rootSceneName != currentSceneName)
        {
            sceneLayouts = miniMapModule->computeSceneLayout(rootSceneName, this->xyAxisUsed);
            bool containsCurrentScene = false;
            for (const MiniMapModule::SceneLayout& sceneLayout : sceneLayouts)
            {
                if (sceneLayout.sceneName == currentSceneName)
                {
                    containsCurrentScene = true;
                    break;
                }
            }
            if (false == containsCurrentScene)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                    "[ExplorationMapComponent] Scene: '" + currentSceneName + "' cannot be reached from the Layout Root Scene: '" + rootSceneName + "'. The map starts from the current scene.");
                sceneLayouts.clear();
            }
        }
        if (true == sceneLayouts.empty())
        {
            sceneLayouts = miniMapModule->computeSceneLayout(currentSceneName, this->xyAxisUsed);
        }

        if (true == sceneLayouts.empty())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] No map for scene: '" + currentSceneName + "'. Does the scene have saved bounds?");
            return;
        }

        const Ogre::Real cellSizeValue = std::max(this->cellSize->getReal(), 0.1f);

        // Scene Map Offsets in whole cells, added after the door snapping below. A room reached through a moved room moves along, because it
        // snaps to the door of that room.
        const std::map<Ogre::String, Ogre::Vector2> mapOffsets = parseSceneMapOffsets(this->sceneMapOffsets->getString());

        // Map offset of each placed room (world units, as placed by MiniMapModule::computeSceneLayout), for the door snapping and the touch test below
        std::vector<Ogre::Vector2> placedMapOffsets;
        placedMapOffsets.reserve(sceneLayouts.size());

        bool firstScene = true;
        for (const MiniMapModule::SceneLayout& sceneLayout : sceneLayouts)
        {
            MapScene mapScene;
            mapScene.sceneName = sceneLayout.sceneName;
            mapScene.worldOrigin = sceneLayout.worldOrigin;
            mapScene.worldSize = sceneLayout.worldSize;
            mapScene.exits = sceneLayout.exits;
            // Rounded half DOWN: a room of 25 m with 10 m cells gets 2 rows, not 3. std::round made every x.5 room one cell bigger than
            // its share, so stacked rooms (e.g. Level20 / Level21 / Level30, Level12 / Level18) no longer fitted their neighbours.
            mapScene.cellWidth = std::max(1, toCellCount(sceneLayout.worldSize.x / cellSizeValue));
            mapScene.cellHeight = std::max(1, toCellCount(sceneLayout.worldSize.y / cellSizeValue));
            mapScene.cellX0 = toCellIndex(sceneLayout.mapOffset.x / cellSizeValue);
            mapScene.cellY0 = toCellIndex(sceneLayout.mapOffset.y / cellSizeValue);

            // Door snapping: the room is placed in whole cells so that the cell of the exit in the room it is reached from and the cell where
            // the player arrives lie straight next to each other, on the side of the exit. Before, the cells came from the world placement and
            // were rounded on their own, so a door often ended up diagonal (e.g. Level19 -> Level20) or a cell apart.
            // The arrival is the exit of this room that the exit of the parent names as 'Target Location Name' (the door back). Else it is the
            // point where MiniMapModule::computeSceneLayout let both rooms meet (e.g. a PlayerStart, Level3 -> Level5).
            // Rooms reached by several ways (loops like Level20 / Level22 / Level23 / Level25) only fit, if the levels fit in whole cells: a door
            // in such a loop that is still diagonal is logged below.
            bool snapped = false;
            auto parentIt = this->sceneIndices.find(sceneLayout.parentSceneName);
            if (this->sceneIndices.end() != parentIt)
            {
                const MapScene& parent = this->mapScenes[parentIt->second];
                const Ogre::Vector2& parentMapOffset = placedMapOffsets[parentIt->second];

                // The first exit of the parent to this room, as in MiniMapModule::computeSceneLayout.
                const SceneExitInfo* parentExit = nullptr;
                for (const SceneExitInfo& exitInfo : parent.exits)
                {
                    if (exitInfo.targetSceneName == mapScene.sceneName)
                    {
                        parentExit = &exitInfo;
                        break;
                    }
                }

                if (nullptr != parentExit)
                {
                    const Ogre::Vector2 exitLocal = MiniMapModule::toMapPlane(parentExit->position, this->xyAxisUsed) - parent.worldOrigin;

                    Ogre::Vector2 arrivalLocal = (parentMapOffset + exitLocal) - sceneLayout.mapOffset;
                    if (false == parentExit->targetLocationName.empty())
                    {
                        for (const SceneExitInfo& exitInfo : sceneLayout.exits)
                        {
                            if (exitInfo.name == parentExit->targetLocationName)
                            {
                                arrivalLocal = MiniMapModule::toMapPlane(exitInfo.position, this->xyAxisUsed) - sceneLayout.worldOrigin;
                                break;
                            }
                        }
                    }

                    const int exitCellX = parent.cellX0 + toLocalCell(exitLocal.x, parent.worldSize.x, parent.cellWidth);
                    const int exitCellY = parent.cellY0 + toLocalCell(exitLocal.y, parent.worldSize.y, parent.cellHeight);
                    const int arrivalCellX = toLocalCell(arrivalLocal.x, mapScene.worldSize.x, mapScene.cellWidth);
                    const int arrivalCellY = toLocalCell(arrivalLocal.y, mapScene.worldSize.y, mapScene.cellHeight);

                    Ogre::Vector2 direction = sceneLayout.entryDirection;
                    if (true == direction.isZeroLength())
                    {
                        direction = Ogre::Vector2::UNIT_X;
                    }

                    if (Ogre::Math::Abs(direction.x) >= Ogre::Math::Abs(direction.y))
                    {
                        mapScene.cellX0 = exitCellX + (direction.x > 0.0f ? 1 : -1) - arrivalCellX;
                        mapScene.cellY0 = exitCellY - arrivalCellY;
                    }
                    else
                    {
                        mapScene.cellX0 = exitCellX - arrivalCellX;
                        mapScene.cellY0 = exitCellY + (direction.y > 0.0f ? 1 : -1) - arrivalCellY;
                    }
                    snapped = true;
                }
            }

            // Without a door to snap to (no exit of the parent leads here): door to door placement lets neighbouring rooms overlap by a little,
            // which becomes a whole cell after rounding. Keep the room clear of the room it was entered from, on the side of the exit.
            if (false == snapped && this->sceneIndices.end() != parentIt)
            {
                const MapScene& parent = this->mapScenes[parentIt->second];
                const Ogre::Vector2& direction = sceneLayout.entryDirection;

                if (Ogre::Math::Abs(direction.x) >= Ogre::Math::Abs(direction.y) && 0.0f != direction.x)
                {
                    if (direction.x > 0.0f && mapScene.cellX0 < parent.cellX0 + parent.cellWidth)
                    {
                        mapScene.cellX0 = parent.cellX0 + parent.cellWidth;
                    }
                    else if (direction.x < 0.0f && mapScene.cellX0 + mapScene.cellWidth > parent.cellX0)
                    {
                        mapScene.cellX0 = parent.cellX0 - mapScene.cellWidth;
                    }
                }
                else if (0.0f != direction.y)
                {
                    if (direction.y > 0.0f && mapScene.cellY0 < parent.cellY0 + parent.cellHeight)
                    {
                        mapScene.cellY0 = parent.cellY0 + parent.cellHeight;
                    }
                    else if (direction.y < 0.0f && mapScene.cellY0 + mapScene.cellHeight > parent.cellY0)
                    {
                        mapScene.cellY0 = parent.cellY0 - mapScene.cellHeight;
                    }
                }
            }

            // Rooms which only TOUCH in the world (they share an edge, or overlap by less than half a cell, like two rooms meeting at a door)
            // must not share a cell. The rule above only knew the room it was entered from, but rounding also lets a room run into any other
            // neighbour (e.g. Level25 lies on top of Level20, but is entered from Level23). It is moved off along the axis on which the two
            // only touch. Rooms that really overlap in the world (the levels do not form an exact grid) are left alone and logged below,
            // they can be moved with 'Scene Map Offsets'. Only for rooms without door snapping, a snapped room keeps its door.
            for (int pass = 0; false == snapped && pass < 4; pass++)
            {
                bool moved = false;
                for (size_t i = 0; i < this->mapScenes.size(); i++)
                {
                    const MapScene& other = this->mapScenes[i];
                    const int overlapCellsX = std::min(mapScene.cellX0 + mapScene.cellWidth, other.cellX0 + other.cellWidth) - std::max(mapScene.cellX0, other.cellX0);
                    const int overlapCellsY = std::min(mapScene.cellY0 + mapScene.cellHeight, other.cellY0 + other.cellHeight) - std::max(mapScene.cellY0, other.cellY0);
                    if (overlapCellsX <= 0 || overlapCellsY <= 0)
                    {
                        continue;
                    }

                    const Ogre::Vector2& otherOffset = placedMapOffsets[i];
                    const Ogre::Real worldOverlapX = std::min(sceneLayout.mapOffset.x + sceneLayout.worldSize.x, otherOffset.x + other.worldSize.x) - std::max(sceneLayout.mapOffset.x, otherOffset.x);
                    const Ogre::Real worldOverlapY = std::min(sceneLayout.mapOffset.y + sceneLayout.worldSize.y, otherOffset.y + other.worldSize.y) - std::max(sceneLayout.mapOffset.y, otherOffset.y);
                    if (worldOverlapX > 0.5f * cellSizeValue && worldOverlapY > 0.5f * cellSizeValue)
                    {
                        continue;
                    }

                    if (worldOverlapX <= worldOverlapY)
                    {
                        if (sceneLayout.mapOffset.x + 0.5f * sceneLayout.worldSize.x >= otherOffset.x + 0.5f * other.worldSize.x)
                        {
                            mapScene.cellX0 = other.cellX0 + other.cellWidth;
                        }
                        else
                        {
                            mapScene.cellX0 = other.cellX0 - mapScene.cellWidth;
                        }
                    }
                    else
                    {
                        if (sceneLayout.mapOffset.y + 0.5f * sceneLayout.worldSize.y >= otherOffset.y + 0.5f * other.worldSize.y)
                        {
                            mapScene.cellY0 = other.cellY0 + other.cellHeight;
                        }
                        else
                        {
                            mapScene.cellY0 = other.cellY0 - mapScene.cellHeight;
                        }
                    }
                    moved = true;
                }
                if (false == moved)
                {
                    break;
                }
            }

            auto offsetIt = mapOffsets.find(mapScene.sceneName);
            if (mapOffsets.end() != offsetIt)
            {
                mapScene.cellX0 += static_cast<int>(std::lround(offsetIt->second.x));
                mapScene.cellY0 += static_cast<int>(std::lround(offsetIt->second.y));
            }

            const int sceneIndex = static_cast<int>(this->mapScenes.size());

            // A cell belongs to the first room that claims it.
            for (int y = mapScene.cellY0; y < mapScene.cellY0 + mapScene.cellHeight; y++)
            {
                for (int x = mapScene.cellX0; x < mapScene.cellX0 + mapScene.cellWidth; x++)
                {
                    this->cellOwners.emplace(std::make_pair(x, y), sceneIndex);
                }
            }

            if (true == firstScene)
            {
                this->gridMinX = mapScene.cellX0;
                this->gridMinY = mapScene.cellY0;
                this->gridMaxX = mapScene.cellX0 + mapScene.cellWidth - 1;
                this->gridMaxY = mapScene.cellY0 + mapScene.cellHeight - 1;
                firstScene = false;
            }
            else
            {
                this->gridMinX = std::min(this->gridMinX, mapScene.cellX0);
                this->gridMinY = std::min(this->gridMinY, mapScene.cellY0);
                this->gridMaxX = std::max(this->gridMaxX, mapScene.cellX0 + mapScene.cellWidth - 1);
                this->gridMaxY = std::max(this->gridMaxY, mapScene.cellY0 + mapScene.cellHeight - 1);
            }

            if (mapScene.sceneName == currentSceneName)
            {
                this->currentSceneIndex = sceneIndex;
            }

            this->sceneIndices.emplace(mapScene.sceneName, static_cast<size_t>(sceneIndex));
            this->mapScenes.emplace_back(mapScene);
            placedMapOffsets.emplace_back(sceneLayout.mapOffset);
        }

        // Rooms that still share cells (the first one placed owns them for the cursor and the names). Logged, so they can be moved with 'Scene Map Offsets'.
        for (size_t i = 0; i < this->mapScenes.size(); i++)
        {
            for (size_t j = i + 1; j < this->mapScenes.size(); j++)
            {
                const MapScene& a = this->mapScenes[i];
                const MapScene& b = this->mapScenes[j];
                const int overlapCellsX = std::min(a.cellX0 + a.cellWidth, b.cellX0 + b.cellWidth) - std::max(a.cellX0, b.cellX0);
                const int overlapCellsY = std::min(a.cellY0 + a.cellHeight, b.cellY0 + b.cellHeight) - std::max(a.cellY0, b.cellY0);
                if (overlapCellsX > 0 && overlapCellsY > 0)
                {
                    this->layoutProblems.emplace_back("Overlap " + a.sceneName + " / " + b.sceneName + " (" + Ogre::StringConverter::toString(overlapCellsX) + " x " + Ogre::StringConverter::toString(overlapCellsY) + " cells)");
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[ExplorationMapComponent] Map overlap: '" + a.sceneName + "' (cells " + Ogre::StringConverter::toString(a.cellX0) + " " +
                                                                                          Ogre::StringConverter::toString(a.cellY0) + ") and '" + b.sceneName + "' (cells " + Ogre::StringConverter::toString(b.cellX0) + " " +
                                                                                          Ogre::StringConverter::toString(b.cellY0) + "): " + Ogre::StringConverter::toString(overlapCellsX) + " x " + Ogre::StringConverter::toString(overlapCellsY) +
                                                                                          " cells. Both are drawn there, move one with 'Scene Map Offsets'.");
                }
            }
        }

        // Doors whose two cells do not lie straight next to each other (diagonal or apart). Only possible for doors that close a loop, see the
        // door snapping above. The level must be changed so that the exits fit in whole cells (an exit height or the bounds).
        for (const MapScene& mapScene : this->mapScenes)
        {
            for (const SceneExitInfo& exitInfo : mapScene.exits)
            {
                auto targetIt = this->sceneIndices.find(exitInfo.targetSceneName);
                if (this->sceneIndices.end() == targetIt || true == exitInfo.targetLocationName.empty())
                {
                    continue;
                }

                const MapScene& targetScene = this->mapScenes[targetIt->second];
                for (const SceneExitInfo& targetExitInfo : targetScene.exits)
                {
                    if (targetExitInfo.name != exitInfo.targetLocationName)
                    {
                        continue;
                    }

                    const Ogre::Vector2 exitLocal = MiniMapModule::toMapPlane(exitInfo.position, this->xyAxisUsed) - mapScene.worldOrigin;
                    const Ogre::Vector2 targetLocal = MiniMapModule::toMapPlane(targetExitInfo.position, this->xyAxisUsed) - targetScene.worldOrigin;
                    const int exitCellX = mapScene.cellX0 + toLocalCell(exitLocal.x, mapScene.worldSize.x, mapScene.cellWidth);
                    const int exitCellY = mapScene.cellY0 + toLocalCell(exitLocal.y, mapScene.worldSize.y, mapScene.cellHeight);
                    const int targetCellX = targetScene.cellX0 + toLocalCell(targetLocal.x, targetScene.worldSize.x, targetScene.cellWidth);
                    const int targetCellY = targetScene.cellY0 + toLocalCell(targetLocal.y, targetScene.worldSize.y, targetScene.cellHeight);
                    this->layoutDoorCount++;
                    if (std::abs(exitCellX - targetCellX) + std::abs(exitCellY - targetCellY) != 1)
                    {
                        this->layoutProblems.emplace_back("Door " + exitInfo.name + " -> " + targetExitInfo.name + " not straight");
                        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[ExplorationMapComponent] Door not straight on the map: '" + mapScene.sceneName + "' exit '" + exitInfo.name + "' (cell " +
                                                                                              Ogre::StringConverter::toString(exitCellX) + " " + Ogre::StringConverter::toString(exitCellY) + ") -> '" + targetScene.sceneName + "' exit '" +
                                                                                              targetExitInfo.name + "' (cell " + Ogre::StringConverter::toString(targetCellX) + " " + Ogre::StringConverter::toString(targetCellY) +
                                                                                              "). Move one of the exits in its level, so both fit in whole cells.");
                    }
                    break;
                }
            }
        }
    }

    bool ExplorationMapComponent::executeAction(const Ogre::String& actionId, NOWA::Variant* attribute)
    {
        if (ExplorationMapComponent::ActionCheckMap() == actionId)
        {
            this->checkMap();
            return true;
        }
        return false;
    }

    void ExplorationMapComponent::checkMap(void)
    {
        // While simulating, the layout of connect is used (it is logic thread data). In the editor the layout is built here from the saved scene files.
        if (false == this->bConnected)
        {
            this->buildLayout();
        }

        Ogre::String result;
        if (true == this->mapScenes.empty())
        {
            result = "No map: the current scene has no saved bounds or no exits.";
        }
        else if (true == this->layoutProblems.empty())
        {
            result = "OK: " + Ogre::StringConverter::toString(this->mapScenes.size()) + " rooms, " + Ogre::StringConverter::toString(this->layoutDoorCount) + " doors straight, no overlaps.";
        }
        else
        {
            result = Ogre::StringConverter::toString(this->layoutProblems.size()) + " problems: ";
            for (size_t i = 0; i < this->layoutProblems.size(); i++)
            {
                if (i > 0)
                {
                    result += "; ";
                }
                result += this->layoutProblems[i];
            }
        }

        this->mapCheckResult->setValue(result);
        this->mapCheckResult->setDescription("Result of 'Check Map'. Not saved. " + result);
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] Check Map: " + result);
    }

    void ExplorationMapComponent::resolveAttributeMarkers(void)
    {
        this->attributeMarkers.clear();

        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();
        const Ogre::String currentSceneName = Core::getSingletonPtr()->getSceneName();

        for (size_t i = 0; i < this->markerTargets.size(); i++)
        {
            // 'Level4:2341435213' - a game object stored in another scene, or '2341435213' - a game object of the current scene.
            const Ogre::String target = this->markerTargets[i]->getString();
            if (true == target.empty())
            {
                continue;
            }

            Ogre::String sceneName = currentSceneName;
            Ogre::String strId = target;
            const size_t found = target.find(":");
            if (Ogre::String::npos != found)
            {
                sceneName = target.substr(0, found);
                strId = target.substr(found + 1);
            }

            const unsigned long id = Ogre::StringConverter::parseUnsignedLong(strId);
            if (0 == id)
            {
                continue;
            }

            MapMarker mapMarker;
            // The target is the id: it is unique and stays the same, when the marker list is edited.
            mapMarker.id = target;
            mapMarker.sceneName = sceneName;
            mapMarker.type = this->markerTypes[i]->getListSelectedValue();
            mapMarker.label = this->markerLabels[i]->getString();

            bool found3dPosition = false;
            if (sceneName == currentSceneName)
            {
                GameObjectPtr gameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(id);
                if (nullptr != gameObjectPtr)
                {
                    mapMarker.worldPosition = gameObjectPtr->getPosition();
                    found3dPosition = true;
                }
            }

            if (false == found3dPosition)
            {
                std::pair<bool, Ogre::Vector3> positionData = miniMapModule->getGameObjectPositionInScene(sceneName, id);
                if (true == positionData.first)
                {
                    mapMarker.worldPosition = positionData.second;
                    found3dPosition = true;
                }
            }

            if (false == found3dPosition)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] Marker target: '" + target + "' not found. Check the scene name and the id.");
                continue;
            }

            this->attributeMarkers.emplace_back(mapMarker);
        }
    }

    std::vector<ExplorationMapComponent::MapMarker> ExplorationMapComponent::getAllMarkers(void) const
    {
        std::vector<MapMarker> markers = this->attributeMarkers;
        markers.insert(markers.end(), this->luaMarkers.begin(), this->luaMarkers.end());
        return markers;
    }

    bool ExplorationMapComponent::getTargetCellSpace(Ogre::Vector2& cellSpace) const
    {
        if (this->currentSceneIndex < 0)
        {
            return false;
        }

        GameObjectPtr targetGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->targetId->getULong());
        if (nullptr == targetGameObjectPtr)
        {
            return false;
        }

        cellSpace = this->toCellSpace(static_cast<size_t>(this->currentSceneIndex), targetGameObjectPtr->getPosition());
        return true;
    }

    bool ExplorationMapComponent::exploreCurrentCell(std::vector<std::pair<int, int>>& newCells)
    {
        newCells.clear();

        Ogre::Vector2 cellSpace = Ogre::Vector2::ZERO;
        if (false == this->getTargetCellSpace(cellSpace))
        {
            return false;
        }

        const MapScene& mapScene = this->mapScenes[static_cast<size_t>(this->currentSceneIndex)];
        const int maxCellX = mapScene.cellX0 + mapScene.cellWidth - 1;
        const int maxCellY = mapScene.cellY0 + mapScene.cellHeight - 1;

        // Clamped into the room: the target may stand a little outside the bounds, e.g. while leaving through an exit.
        const int cellX = clampInt(static_cast<int>(std::floor(cellSpace.x)), mapScene.cellX0, maxCellX);
        const int cellY = clampInt(static_cast<int>(std::floor(cellSpace.y)), mapScene.cellY0, maxCellY);

        // Window around the target in cells. Cells map proportionally into the room (see toCellSpace), so the world size is scaled the same way.
        const Ogre::Vector2 exploreSize = this->exploreSize->getVector2();
        Ogre::Real halfX = 0.0f;
        Ogre::Real halfY = 0.0f;
        if (exploreSize.x > 0.0f && mapScene.worldSize.x > 0.0f)
        {
            halfX = 0.5f * exploreSize.x * static_cast<Ogre::Real>(mapScene.cellWidth) / mapScene.worldSize.x;
        }
        if (exploreSize.y > 0.0f && mapScene.worldSize.y > 0.0f)
        {
            halfY = 0.5f * exploreSize.y * static_cast<Ogre::Real>(mapScene.cellHeight) / mapScene.worldSize.y;
        }

        // A cell belongs to the window, if its centre (cell + 0.5) lies in it. The cell the target stands in always belongs to it.
        int minX = clampInt(static_cast<int>(std::ceil(cellSpace.x - halfX - 0.5f)), mapScene.cellX0, maxCellX);
        int maxX = clampInt(static_cast<int>(std::floor(cellSpace.x + halfX - 0.5f)), mapScene.cellX0, maxCellX);
        int minY = clampInt(static_cast<int>(std::ceil(cellSpace.y - halfY - 0.5f)), mapScene.cellY0, maxCellY);
        int maxY = clampInt(static_cast<int>(std::floor(cellSpace.y + halfY - 0.5f)), mapScene.cellY0, maxCellY);
        minX = std::min(minX, cellX);
        maxX = std::max(maxX, cellX);
        minY = std::min(minY, cellY);
        maxY = std::max(maxY, cellY);

        // Without a window nothing can change, while the target stays in its cell.
        const std::pair<int, int> cell(cellX, cellY);
        const bool withWindow = minX != maxX || minY != maxY;
        if (false == withWindow && true == this->hasLastTargetCell && cell == this->lastTargetCell)
        {
            return false;
        }
        this->lastTargetCell = cell;
        this->hasLastTargetCell = true;

        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();
        for (int y = minY; y <= maxY; y++)
        {
            for (int x = minX; x <= maxX; x++)
            {
                const int localX = x - mapScene.cellX0;
                const int localY = y - mapScene.cellY0;
                if (false == miniMapModule->getIsCellExplored(mapScene.sceneName, localX, localY))
                {
                    miniMapModule->setCellExplored(mapScene.sceneName, localX, localY);
                    newCells.emplace_back(x, y);
                }
            }
        }
        return false == newCells.empty();
    }

    Ogre::Vector2 ExplorationMapComponent::toCellSpace(size_t sceneIndex, const Ogre::Vector3& worldPosition) const
    {
        const MapScene& mapScene = this->mapScenes[sceneIndex];
        const Ogre::Vector2 local = MiniMapModule::toMapPlane(worldPosition, this->xyAxisUsed) - mapScene.worldOrigin;

        // Proportional within the room, so a position inside the bounds always lands in a cell of that room, even if the bounds are no
        // multiple of the cell size.
        Ogre::Vector2 cellSpace(static_cast<Ogre::Real>(mapScene.cellX0) + 0.5f * mapScene.cellWidth, static_cast<Ogre::Real>(mapScene.cellY0) + 0.5f * mapScene.cellHeight);
        if (mapScene.worldSize.x > 0.0f)
        {
            cellSpace.x = static_cast<Ogre::Real>(mapScene.cellX0) + (local.x / mapScene.worldSize.x) * static_cast<Ogre::Real>(mapScene.cellWidth);
        }
        if (mapScene.worldSize.y > 0.0f)
        {
            cellSpace.y = static_cast<Ogre::Real>(mapScene.cellY0) + (local.y / mapScene.worldSize.y) * static_cast<Ogre::Real>(mapScene.cellHeight);
        }
        return cellSpace;
    }

    int ExplorationMapComponent::getCellOwner(int cellX, int cellY) const
    {
        auto it = this->cellOwners.find(std::make_pair(cellX, cellY));
        if (this->cellOwners.end() == it)
        {
            return -1;
        }
        return it->second;
    }

    Ogre::Vector3 ExplorationMapComponent::getSceneColor(const Ogre::String& sceneName) const
    {
        auto it = this->sceneColors.find(sceneName);
        if (this->sceneColors.end() != it)
        {
            return it->second;
        }
        return ROOM_PALETTE[std::hash<std::string>()(sceneName) % ROOM_PALETTE_COUNT];
    }

    Ogre::Real ExplorationMapComponent::getCompletionPercent(void) const
    {
        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();
        const auto& exploredCells = miniMapModule->getExploredCells();

        size_t totalCells = 0;
        size_t exploredCount = 0;
        for (const MapScene& mapScene : this->mapScenes)
        {
            totalCells += static_cast<size_t>(mapScene.cellWidth) * static_cast<size_t>(mapScene.cellHeight);

            auto it = exploredCells.find(mapScene.sceneName);
            if (exploredCells.end() == it)
            {
                continue;
            }
            for (const std::pair<int, int>& cell : it->second)
            {
                if (cell.first >= 0 && cell.first < mapScene.cellWidth && cell.second >= 0 && cell.second < mapScene.cellHeight)
                {
                    exploredCount++;
                }
            }
        }

        if (0 == totalCells)
        {
            return 0.0f;
        }
        return 100.0f * static_cast<Ogre::Real>(exploredCount) / static_cast<Ogre::Real>(totalCells);
    }

    Ogre::String ExplorationMapComponent::getCompletionCaption(void) const
    {
        // Rounded, not floored: one explored cell of a hundred is shown as 1%, not as 0%.
        return NOWA::TranslationModule::getInstance()->translate(this->completionLabel->getString()) + " " + Ogre::StringConverter::toString(static_cast<int>(std::round(this->getCompletionPercent()))) + "%";
    }

    ExplorationMapComponent::CellDraw ExplorationMapComponent::prepareCellDraw(size_t sceneIndex, int cellX, int cellY, bool explored) const
    {
        const MapScene& mapScene = this->mapScenes[sceneIndex];

        CellDraw cellDraw;
        cellDraw.cellX = cellX;
        cellDraw.cellY = cellY;
        cellDraw.explored = explored;
        cellDraw.color = this->getSceneColor(mapScene.sceneName);
        cellDraw.frameColor = this->frameColor->getVector3();
        // All mysteries of the scene solved: the walls of its room in the completed colour.
        if (true == AppStateManager::getSingletonPtr()->getMiniMapModule()->getIsSceneCompleted(mapScene.sceneName))
        {
            cellDraw.frameColor = this->completedColor->getVector3();
        }
        cellDraw.doorColor = this->doorColor->getVector3();

        // Walls where the neighbour belongs to another room or to no room at all.
        const int owner = static_cast<int>(sceneIndex);
        cellDraw.borderMask = 0;
        if (owner != this->getCellOwner(cellX - 1, cellY))
        {
            cellDraw.borderMask |= BORDER_LEFT;
        }
        if (owner != this->getCellOwner(cellX + 1, cellY))
        {
            cellDraw.borderMask |= BORDER_RIGHT;
        }
        if (owner != this->getCellOwner(cellX, cellY + 1))
        {
            cellDraw.borderMask |= BORDER_TOP;
        }
        if (owner != this->getCellOwner(cellX, cellY - 1))
        {
            cellDraw.borderMask |= BORDER_BOTTOM;
        }

        // Door gaps of the exits in this cell.
        for (const SceneExitInfo& exitInfo : mapScene.exits)
        {
            const Ogre::Vector2 exitCellSpace = this->toCellSpace(sceneIndex, exitInfo.position);
            const int exitCellX = clampInt(static_cast<int>(std::floor(exitCellSpace.x)), mapScene.cellX0, mapScene.cellX0 + mapScene.cellWidth - 1);
            const int exitCellY = clampInt(static_cast<int>(std::floor(exitCellSpace.y)), mapScene.cellY0, mapScene.cellY0 + mapScene.cellHeight - 1);
            if (exitCellX != cellX || exitCellY != cellY)
            {
                continue;
            }

            // A secret passage (ExitComponent 'Is Secret') shows no door gap, also when only the exit on the other side is marked.
            if (true == this->isSecretExit(mapScene.sceneName, exitInfo))
            {
                continue;
            }

            const Ogre::Vector2 direction = MiniMapModule::toMapDirection(exitInfo.exitDirection, this->xyAxisUsed);
            if (false == direction.isZeroLength())
            {
                cellDraw.doorDirections.emplace_back(direction);
            }
        }

        return cellDraw;
    }

    bool ExplorationMapComponent::isSecretExit(const Ogre::String& sceneName, const SceneExitInfo& exitInfo) const
    {
        if (true == exitInfo.isSecret)
        {
            return true;
        }
        if (true == exitInfo.targetSceneName.empty() || true == exitInfo.targetLocationName.empty())
        {
            return false;
        }
        // The exit it leads to, if that scene is on the map.
        for (const MapScene& otherScene : this->mapScenes)
        {
            if (otherScene.sceneName != exitInfo.targetSceneName)
            {
                continue;
            }
            for (const SceneExitInfo& otherExitInfo : otherScene.exits)
            {
                if (otherExitInfo.name == exitInfo.targetLocationName && true == otherExitInfo.isSecret)
                {
                    return true;
                }
            }
        }
        return false;
    }

    ExplorationMapComponent::OverlayDraw ExplorationMapComponent::prepareOverlayDraw(void) const
    {
        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();

        OverlayDraw overlayDraw;
        overlayDraw.showUnexploredMarkers = this->showUnexploredMarkers->getBool();

        for (const MapMarker& mapMarker : this->getAllMarkers())
        {
            auto sceneIt = this->sceneIndices.find(mapMarker.sceneName);
            if (this->sceneIndices.end() == sceneIt)
            {
                continue;
            }

            MarkerDraw markerDraw;
            markerDraw.id = mapMarker.id;
            markerDraw.type = mapMarker.type;
            markerDraw.state = miniMapModule->getMapMarkerState(mapMarker.id);
            markerDraw.cellSpace = this->toCellSpace(sceneIt->second, mapMarker.worldPosition);
            overlayDraw.markers.emplace_back(markerDraw);
        }

        // The markers of the player, stored with cells local to their scene.
        for (const auto& userMarker : miniMapModule->getUserMapMarkers())
        {
            auto sceneIt = this->sceneIndices.find(userMarker.first.first);
            if (this->sceneIndices.end() == sceneIt)
            {
                continue;
            }

            const MapScene& mapScene = this->mapScenes[sceneIt->second];
            UserMarkerDraw userMarkerDraw;
            userMarkerDraw.cellX = mapScene.cellX0 + userMarker.first.second.first;
            userMarkerDraw.cellY = mapScene.cellY0 + userMarker.first.second.second;
            userMarkerDraw.label = userMarker.second;
            overlayDraw.userMarkers.emplace_back(userMarkerDraw);
        }

        overlayDraw.cursorColor = this->cursorColor->getVector3();

        return overlayDraw;
    }

    void ExplorationMapComponent::rebuildView(void)
    {
        if (false == this->bConnected)
        {
            return;
        }

        Ogre::Vector2 targetCellSpace = Ogre::Vector2::ZERO;
        const bool targetValid = this->getTargetCellSpace(targetCellSpace);
        const Ogre::String completionCaption = this->getCompletionCaption();
        const MapMode mode = this->mapMode;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, mode, targetCellSpace, targetValid, completionCaption]()
        {
            this->buildView(mode, targetCellSpace, targetValid, completionCaption);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ExplorationMapComponent::rebuildView");
    }

    void ExplorationMapComponent::destroyViewBlocking(void)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->destroyView();
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ExplorationMapComponent::destroyView");
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Render thread

    void ExplorationMapComponent::destroyView(void)
    {
        if (nullptr != this->viewUiRoot)
        {
            // Buttons and marker editor of the full map, destroys all children as well.
            MyGUI::Gui::getInstancePtr()->destroyWidget(this->viewUiRoot);
        }
        if (nullptr != this->viewRoot)
        {
            // Destroys all children as well.
            MyGUI::Gui::getInstancePtr()->destroyWidget(this->viewRoot);
        }

        this->viewUiRoot = nullptr;
        this->viewRoot = nullptr;
        this->viewContent = nullptr;
        this->completionTextBox = nullptr;
        this->cursorTextBox = nullptr;
        this->cursorImageBox = nullptr;
        this->markerEditPanel = nullptr;
        this->markerEditTitle = nullptr;
        this->markerEditBox = nullptr;
        this->renderMarkerEditShown = false;
        this->viewFocusValid = false;
        this->targetCellHighlight = nullptr;
        this->targetImageBox = nullptr;
        this->roundRadius = 0;
        this->roundClipChildCount = 0;
        this->overlayWidgets.clear();
        this->cellFillWidgets.clear();
        this->builtMode = MapMode::HIDDEN;
    }

    std::pair<int, int> ExplorationMapComponent::getCellPixelPosition(int cellX, int cellY) const
    {
        // Map y grows upwards, widget y downwards.
        return std::make_pair((cellX - this->viewGridMinX) * this->viewCellPixels, (this->viewGridMaxY - cellY) * this->viewCellPixels);
    }

    Ogre::Vector2 ExplorationMapComponent::cellSpaceToPixel(const Ogre::Vector2& cellSpace) const
    {
        const Ogre::Real cellPixels = static_cast<Ogre::Real>(this->viewCellPixels);
        return Ogre::Vector2((cellSpace.x - static_cast<Ogre::Real>(this->viewGridMinX)) * cellPixels, (static_cast<Ogre::Real>(this->viewGridMaxY + 1) - cellSpace.y) * cellPixels);
    }

    bool ExplorationMapComponent::isCellRendered(int cellX, int cellY) const
    {
        return this->cellFillWidgets.end() != this->cellFillWidgets.find(std::make_pair(cellX, cellY));
    }

    void ExplorationMapComponent::buildView(MapMode mode, const Ogre::Vector2& targetCellSpace, bool targetValid, const Ogre::String& completionCaption)
    {
        this->destroyView();

        if (MapMode::HIDDEN == mode || true == this->mapScenes.empty())
        {
            return;
        }

        this->builtMode = mode;
        this->viewGridMinX = this->gridMinX;
        this->viewGridMaxY = this->gridMaxY;

        const MyGUI::IntSize viewSize = MyGUI::RenderManager::getInstance().getViewSize();
        const Ogre::Real viewWidth = static_cast<Ogre::Real>(viewSize.width);
        const Ogre::Real viewHeight = static_cast<Ogre::Real>(viewSize.height);

        MyGUI::IntCoord rootCoord;
        if (MapMode::MINI == mode)
        {
            const Ogre::Vector2 position = this->miniMapPosition->getVector2();
            const Ogre::Vector2 size = this->miniMapSize->getVector2();
            rootCoord = MyGUI::IntCoord(static_cast<int>(position.x * viewWidth), static_cast<int>(position.y * viewHeight), static_cast<int>(size.x * viewWidth), static_cast<int>(size.y * viewHeight));
            this->viewCellPixels = std::max(4, static_cast<int>(this->miniMapCellPixels->getUInt()));

            if (true == this->miniMapRound->getBool())
            {
                // Square inside the configured rectangle, at its top. Horizontally it sticks to the screen side the rectangle is nearer to.
                const int diameter = std::max(16, std::min(rootCoord.width, rootCoord.height));
                int left = rootCoord.left;
                if (position.x + size.x * 0.5f > 0.5f)
                {
                    left = rootCoord.left + rootCoord.width - diameter;
                }
                rootCoord = MyGUI::IntCoord(left, rootCoord.top, diameter, diameter);
                this->roundRadius = diameter / 2;
            }
        }
        else
        {
            // Ends at 90 % of the height: the HUD at the bottom (energy, inventory) must not lie under the buttons of the map.
            rootCoord = MyGUI::IntCoord(static_cast<int>(0.05f * viewWidth), static_cast<int>(0.07f * viewHeight), static_cast<int>(0.9f * viewWidth), static_cast<int>(0.83f * viewHeight));
            this->viewCellPixels = std::max(4, static_cast<int>(static_cast<Ogre::Real>(this->fullMapCellPixels->getUInt()) * this->fullMapZoom));
        }

        const bool fullMap = MapMode::FULL == mode;

        // Root without an image: a plain container. Attention: the background is a separate child, because a widget's alpha is inherited by
        // all its children.
        // Attention: without 'inherits pick' MyGUI does not even ask the children of a widget without mouse focus. That is why the markers
        // of the full map were never clickable.
        MyGUI::ImageBox* root = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::ImageBox>("ImageBox", rootCoord, MyGUI::Align::Default, this->layer->getListSelectedValue());
        root->setNeedMouseFocus(false);
        root->setInheritsPick(true);
        this->viewRoot = root;
        // A mini map faded via setMiniMapAlpha stays faded when it is rebuilt meanwhile (scene change, marker, full map closed). The alpha of a
        // widget is inherited by all its children, so the root fades everything.
        if (MapMode::MINI == mode)
        {
            root->setAlpha(this->renderMiniMapAlpha);
        }

        const Ogre::Vector4 background = this->backgroundColor->getVector4();
        const bool roundView = this->roundRadius > 0;
        MyGUI::ImageBox* backgroundImageBox = createAtlasImageBox(root, MyGUI::IntCoord(0, 0, rootCoord.width, rootCoord.height), true == roundView ? ATLAS_DISC : ATLAS_WHITE);
        backgroundImageBox->setColour(MyGUI::Colour(background.x, background.y, background.z));
        backgroundImageBox->setAlpha(background.w);

        // The content holds all cells; it is moved to follow the target. Children are clipped by the root.
        const int contentWidth = (this->gridMaxX - this->gridMinX + 1) * this->viewCellPixels;
        const int contentHeight = (this->gridMaxY - this->gridMinY + 1) * this->viewCellPixels;
        MyGUI::ImageBox* content = root->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord(0, 0, contentWidth, contentHeight), MyGUI::Align::Default);
        if (true == fullMap)
        {
            // Mouse and touch: a click selects the cell under it, a double click opens the marker editor, the wheel zooms.
            content->setNeedMouseFocus(true);
            content->eventMouseButtonPressed += MyGUI::newDelegate(this, &ExplorationMapComponent::onContentPressed);
            content->eventMouseButtonDoubleClick += MyGUI::newDelegate(this, &ExplorationMapComponent::onEditButtonClicked);
            content->setUserString("Command", "set");
            content->eventMouseWheel += MyGUI::newDelegate(this, &ExplorationMapComponent::onContentWheel);
        }
        else
        {
            content->setNeedMouseFocus(false);
        }
        this->viewContent = content;

        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();

        // Cells
        for (size_t sceneIndex = 0; sceneIndex < this->mapScenes.size(); sceneIndex++)
        {
            const MapScene& mapScene = this->mapScenes[sceneIndex];
            const bool sceneRevealed = miniMapModule->getIsSceneRevealed(mapScene.sceneName);

            for (int y = 0; y < mapScene.cellHeight; y++)
            {
                for (int x = 0; x < mapScene.cellWidth; x++)
                {
                    const bool explored = miniMapModule->getIsCellExplored(mapScene.sceneName, x, y);
                    if (true == explored || true == sceneRevealed)
                    {
                        this->drawCell(this->prepareCellDraw(sceneIndex, mapScene.cellX0 + x, mapScene.cellY0 + y, explored));
                    }
                }
            }
        }

        // Only the cells this room owns: a cell of an overlapping neighbour that is drawn (explored there) must not show the name of a room
        // that was never visited (Level25 appeared in Level20 that way).
        auto isAnySceneCellRendered = [this](const MapScene& mapScene) -> bool
        {
            auto indexIt = this->sceneIndices.find(mapScene.sceneName);
            if (this->sceneIndices.end() == indexIt)
            {
                return false;
            }
            const int sceneIndex = static_cast<int>(indexIt->second);

            for (int y = mapScene.cellY0; y < mapScene.cellY0 + mapScene.cellHeight; y++)
            {
                for (int x = mapScene.cellX0; x < mapScene.cellX0 + mapScene.cellWidth; x++)
                {
                    if (sceneIndex == this->getCellOwner(x, y) && true == this->isCellRendered(x, y))
                    {
                        return true;
                    }
                }
            }
            return false;
        };

        // Scene names, e.g. for debugging which level lies where. Default is the scene name, see setSceneDisplayName.
        if (true == this->showSceneNames->getBool())
        {
            for (const MapScene& mapScene : this->mapScenes)
            {
                if (false == isAnySceneCellRendered(mapScene))
                {
                    continue;
                }

                Ogre::String displayName = mapScene.sceneName;
                auto nameIt = this->sceneDisplayNames.find(mapScene.sceneName);
                if (this->sceneDisplayNames.end() != nameIt)
                {
                    displayName = nameIt->second;
                }

                const std::pair<int, int> topLeft = this->getCellPixelPosition(mapScene.cellX0, mapScene.cellY0 + mapScene.cellHeight - 1);
                MyGUI::TextBox* nameTextBox =
                    content->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(topLeft.first, topLeft.second, mapScene.cellWidth * this->viewCellPixels, mapScene.cellHeight * this->viewCellPixels), MyGUI::Align::Default);
                nameTextBox->setTextAlign(MyGUI::Align::Center);
                nameTextBox->setTextColour(MyGUI::Colour(1.0f, 1.0f, 1.0f, 0.9f));
                nameTextBox->setCaption(MyGUI::TextIterator::toTagsString(NOWA::TranslationModule::getInstance()->translate(displayName)));
                nameTextBox->setNeedMouseFocus(false);
            }
        }

        // Frame, drawn above the content (created after it).
        const Ogre::Vector3 frame = this->frameColor->getVector3();
        const MyGUI::Colour frameColour(frame.x, frame.y, frame.z);
        auto createFrame = [](MyGUI::Widget* parent, const MyGUI::IntSize& size, const MyGUI::Colour& colour, int thickness)
        {
            MyGUI::ImageBox* frameTop = createAtlasImageBox(parent, MyGUI::IntCoord(0, 0, size.width, thickness), ATLAS_WHITE);
            MyGUI::ImageBox* frameBottom = createAtlasImageBox(parent, MyGUI::IntCoord(0, size.height - thickness, size.width, thickness), ATLAS_WHITE);
            MyGUI::ImageBox* frameLeft = createAtlasImageBox(parent, MyGUI::IntCoord(0, 0, thickness, size.height), ATLAS_WHITE);
            MyGUI::ImageBox* frameRight = createAtlasImageBox(parent, MyGUI::IntCoord(size.width - thickness, 0, thickness, size.height), ATLAS_WHITE);
            frameTop->setColour(colour);
            frameBottom->setColour(colour);
            frameLeft->setColour(colour);
            frameRight->setColour(colour);
        };
        if (true == roundView)
        {
            MyGUI::ImageBox* ringImageBox = createAtlasImageBox(root, MyGUI::IntCoord(0, 0, rootCoord.width, rootCoord.height), ATLAS_RING);
            ringImageBox->setColour(frameColour);
        }
        else
        {
            createFrame(root, rootCoord.size(), frameColour, 2);
        }

        const OverlayDraw overlayDraw = this->prepareOverlayDraw();

        if (true == fullMap)
        {
            // Completion
            this->completionTextBox = root->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(14, 10, 400, 28), MyGUI::Align::Default);
            this->completionTextBox->setTextColour(MyGUI::Colour(1.0f, 1.0f, 1.0f));
            this->completionTextBox->setNeedMouseFocus(false);
            this->setCompletionCaption(completionCaption);

            // What is under the cursor: scene and text of the marker of the player.
            this->cursorTextBox = root->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(14, 38, rootCoord.width / 2, 26), MyGUI::Align::Default);
            this->cursorTextBox->setTextColour(MyGUI::Colour(1.0f, 0.92f, 0.6f));
            this->cursorTextBox->setNeedMouseFocus(false);
            this->setCursorCaption(this->getCursorCaption());

            // Help text, e.g. the gamepad buttons.
            if (false == this->fullMapHint.empty())
            {
                MyGUI::TextBox* hintTextBox = root->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(rootCoord.width / 2, 10, rootCoord.width / 2 - 14, 28), MyGUI::Align::Default);
                hintTextBox->setTextAlign(MyGUI::Align::Right | MyGUI::Align::VCenter);
                hintTextBox->setTextColour(MyGUI::Colour(0.8f, 0.82f, 0.9f));
                hintTextBox->setCaption(MyGUI::TextIterator::toTagsString(NOWA::TranslationModule::getInstance()->translate(this->fullMapHint)));
                hintTextBox->setNeedMouseFocus(false);
            }

            // Legend at the bottom left: only what can be seen on the map right now.
            const int legendRight = rootCoord.width - 300;
            int legendX = 14;
            int legendY = rootCoord.height - 34;
            auto addLegendEntry = [&](const AtlasRect& iconRect, const MyGUI::Colour& iconColour, const Ogre::String& text)
            {
                MyGUI::TextBox* legendTextBox = root->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(0, legendY, 400, 24), MyGUI::Align::Default);
                legendTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                legendTextBox->setTextColour(MyGUI::Colour(0.9f, 0.9f, 0.95f));
                legendTextBox->setCaption(MyGUI::TextIterator::toTagsString(NOWA::TranslationModule::getInstance()->translate(text)));
                legendTextBox->setNeedMouseFocus(false);

                const int entryWidth = 28 + std::max(40, legendTextBox->getTextSize().width) + 24;
                if (legendX > 14 && legendX + entryWidth > legendRight)
                {
                    // Next row, above.
                    legendX = 14;
                    legendY -= 30;
                }

                MyGUI::ImageBox* iconImageBox = createAtlasImageBox(root, MyGUI::IntCoord(legendX, legendY, 24, 24), iconRect);
                iconImageBox->setColour(iconColour);
                legendTextBox->setCoord(MyGUI::IntCoord(legendX + 28, legendY, entryWidth - 28, 24));
                legendX += entryWidth;
            };

            // All mysteries of a scene solved.
            bool completedShown = false;
            for (const MapScene& mapScene : this->mapScenes)
            {
                if (true == miniMapModule->getIsSceneCompleted(mapScene.sceneName) && true == isAnySceneCellRendered(mapScene))
                {
                    completedShown = true;
                    break;
                }
            }
            if (true == completedShown)
            {
                const Ogre::Vector3 completed = this->completedColor->getVector3();
                addLegendEntry(getBorderRect(BORDER_LEFT | BORDER_RIGHT | BORDER_TOP | BORDER_BOTTOM), MyGUI::Colour(completed.x, completed.y, completed.z), this->completedLabel->getString());
            }

            // One entry per marker type, that is shown on the map, in the order of MARKER_TYPES.
            for (const Ogre::String& type : MARKER_TYPES)
            {
                bool typeShown = false;
                for (const MarkerDraw& markerDraw : overlayDraw.markers)
                {
                    if (markerDraw.type != type || "hidden" == markerDraw.state)
                    {
                        continue;
                    }
                    if (true == overlayDraw.showUnexploredMarkers || true == this->isCellRendered(static_cast<int>(std::floor(markerDraw.cellSpace.x)), static_cast<int>(std::floor(markerDraw.cellSpace.y))))
                    {
                        typeShown = true;
                        break;
                    }
                }
                if (false == typeShown)
                {
                    continue;
                }

                Ogre::String displayName = type;
                auto nameIt = this->markerTypeDisplayNames.find(type);
                if (this->markerTypeDisplayNames.end() != nameIt)
                {
                    displayName = nameIt->second;
                }
                addLegendEntry(getMarkerIconRect(type, ""), MyGUI::Colour::White, displayName);
            }

            // The markers of the player.
            bool userMarkerShown = false;
            for (const UserMarkerDraw& userMarkerDraw : overlayDraw.userMarkers)
            {
                if (true == this->isCellRendered(userMarkerDraw.cellX, userMarkerDraw.cellY))
                {
                    userMarkerShown = true;
                    break;
                }
            }
            if (true == userMarkerShown)
            {
                addLegendEntry(ATLAS_ICON_CUSTOM, MyGUI::Colour(USER_MARKER_COLOR.x, USER_MARKER_COLOR.y, USER_MARKER_COLOR.z), this->markerTypeDisplayNames["User"]);
            }

            // Buttons for mouse and touch, bottom right.
            const Ogre::String buttonSkinName = true == this->buttonSkin->getString().empty() ? Ogre::String("Button") : this->buttonSkin->getString();
            const Ogre::String editBoxSkinName = true == this->editBoxSkin->getString().empty() ? Ogre::String("EditBox") : this->editBoxSkin->getString();
            const Ogre::String panelSkinName = this->panelSkin->getString();
            auto createButton = [this, buttonSkinName](MyGUI::Widget* parent, const MyGUI::IntCoord& coord, const Ogre::String& caption, const Ogre::String& command) -> MyGUI::Button*
            {
                MyGUI::Button* button = parent->createWidget<MyGUI::Button>(buttonSkinName, coord, MyGUI::Align::Default);
                button->setCaption(MyGUI::TextIterator::toTagsString(NOWA::TranslationModule::getInstance()->translate(caption)));
                button->setUserString("Command", command);
                button->eventMouseButtonClick += MyGUI::newDelegate(this, &ExplorationMapComponent::onEditButtonClicked);
                return button;
            };
            // Buttons and editor in a top level widget of their own (layer "Popup", same rectangle as the map), see viewUiRoot in the header:
            // as children of the map root they were drawn under the map background (faint buttons) and under its texts and icons (room name and
            // cursor over the editor). Without mouse focus but with inherits pick, so only its children take the clicks, the map below the rest.
            MyGUI::ImageBox* uiRoot = MyGUI::Gui::getInstancePtr()->createWidget<MyGUI::ImageBox>("ImageBox", rootCoord, MyGUI::Align::Default, "Popup");
            uiRoot->setNeedMouseFocus(false);
            uiRoot->setInheritsPick(true);
            this->viewUiRoot = uiRoot;

            createButton(uiRoot, MyGUI::IntCoord(rootCoord.width - 14 - 130, rootCoord.height - 42, 130, 32), this->removeMarkerCaption, "remove");
            createButton(uiRoot, MyGUI::IntCoord(rootCoord.width - 14 - 270, rootCoord.height - 42, 130, 32), this->setMarkerCaption, "set");

            // Marker editor in the middle, hidden until a marker is set.
            const int panelWidth = 460;
            const int panelHeight = 170;
            MyGUI::ImageBox* panel = uiRoot->createWidget<MyGUI::ImageBox>("ImageBox", MyGUI::IntCoord((rootCoord.width - panelWidth) / 2, (rootCoord.height - panelHeight) / 2, panelWidth, panelHeight), MyGUI::Align::Default);
            // Takes the clicks on its background, so they do not move the cursor below it.
            panel->setNeedMouseFocus(true);
            this->markerEditPanel = panel;

            if (false == panelSkinName.empty())
            {
                // Like the other menus (e.g. WoodWindow). Does not take the clicks, the panel itself does.
                MyGUI::Widget* panelBackground = panel->createWidget<MyGUI::Widget>(panelSkinName, MyGUI::IntCoord(0, 0, panelWidth, panelHeight), MyGUI::Align::Default);
                panelBackground->setNeedMouseFocus(false);
            }
            else
            {
                MyGUI::ImageBox* panelBackground = createAtlasImageBox(panel, MyGUI::IntCoord(0, 0, panelWidth, panelHeight), ATLAS_WHITE);
                panelBackground->setColour(MyGUI::Colour(0.07f, 0.08f, 0.15f));
                panelBackground->setAlpha(0.96f);
                const Ogre::Vector3 cursor = this->cursorColor->getVector3();
                createFrame(panel, MyGUI::IntSize(panelWidth, panelHeight), MyGUI::Colour(cursor.x, cursor.y, cursor.z), 2);
            }

            this->markerEditTitle = panel->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(16, 10, panelWidth - 32, 28), MyGUI::Align::Default);
            this->markerEditTitle->setTextAlign(MyGUI::Align::Center);
            this->markerEditTitle->setTextColour(MyGUI::Colour(1.0f, 0.92f, 0.6f));
            this->markerEditTitle->setNeedMouseFocus(false);

            createButton(panel, MyGUI::IntCoord(16, 50, 40, 34), "<", "previous");
            this->markerEditBox = panel->createWidget<MyGUI::EditBox>(editBoxSkinName, MyGUI::IntCoord(62, 50, panelWidth - 124, 34), MyGUI::Align::Default);
            this->markerEditBox->setEditMultiLine(false);
            this->markerEditBox->setMaxTextLength(USER_MARKER_MAX_TEXT_LENGTH);
            this->markerEditBox->eventEditSelectAccept += MyGUI::newDelegate(this, &ExplorationMapComponent::onMarkerEditAccept);
            this->markerEditBox->eventEditTextChange += MyGUI::newDelegate(this, &ExplorationMapComponent::onMarkerEditTextChanged);
            this->markerEditBox->eventKeyButtonPressed += MyGUI::newDelegate(this, &ExplorationMapComponent::onMarkerEditKeyPressed);
            createButton(panel, MyGUI::IntCoord(panelWidth - 56, 50, 40, 34), ">", "next");

            createButton(panel, MyGUI::IntCoord(panelWidth / 2 - 150, 112, 140, 36), this->okCaption, "ok");
            createButton(panel, MyGUI::IntCoord(panelWidth / 2 + 10, 112, 140, 36), this->cancelCaption, "cancel");

            panel->setVisible(false);
            if (true == this->markerEditOpen)
            {
                // Rebuilt while the editor is open (e.g. zoom): keeps what was typed.
                this->showMarkerEditView(true, this->getCursorCaption(), this->renderMarkerEditText);
            }
        }

        this->drawOverlays(overlayDraw);

        // Initial placement, afterwards updateTargetView keeps the target (or on the full map the cursor) in the middle.
        Ogre::Vector2 focus(static_cast<Ogre::Real>(contentWidth) * 0.5f, static_cast<Ogre::Real>(contentHeight) * 0.5f);
        if (true == fullMap && true == this->cursorValid)
        {
            focus = this->cellSpaceToPixel(Ogre::Vector2(static_cast<Ogre::Real>(this->cursorCell.first) + 0.5f, static_cast<Ogre::Real>(this->cursorCell.second) + 0.5f));
        }
        else if (true == targetValid)
        {
            focus = this->cellSpaceToPixel(targetCellSpace);
        }
        this->viewFocus = focus;
        this->viewFocusValid = true;

        Ogre::Vector2 contentPosition(static_cast<Ogre::Real>(rootCoord.width) * 0.5f - focus.x, static_cast<Ogre::Real>(rootCoord.height) * 0.5f - focus.y);
        if (true == fullMap)
        {
            contentPosition += this->fullMapPan;
        }
        content->setPosition(static_cast<int>(contentPosition.x), static_cast<int>(contentPosition.y));
        this->clipContentRound(true);

        // One line per build (builds are rare: simulation start, mode changes, reveals, markers), so no throttling needed.
        const MyGUI::IntSize atlasSize = MyGUI::texture_utility::getTextureSize(ATLAS_TEXTURE);
        Ogre::String modeName = "full";
        if (MapMode::MINI == mode)
        {
            modeName = "mini";
        }
        /*Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
            "[ExplorationMapComponent] View built. Mode: " + modeName + ", scenes: " + Ogre::StringConverter::toString(this->mapScenes.size()) + ", grid: " + Ogre::StringConverter::toString(this->gridMinX) + ".." +
                Ogre::StringConverter::toString(this->gridMaxX) + " x " + Ogre::StringConverter::toString(this->gridMinY) + ".." + Ogre::StringConverter::toString(this->gridMaxY) +
                ", cell pixels: " + Ogre::StringConverter::toString(this->viewCellPixels) + ", drawn cells: " + Ogre::StringConverter::toString(this->cellFillWidgets.size()) + ", target found: " + Ogre::StringConverter::toString(targetValid) +
                ", atlas size: " + Ogre::StringConverter::toString(atlasSize.width) + "x" + Ogre::StringConverter::toString(atlasSize.height));*/
        if (0 == atlasSize.width || 0 == atlasSize.height)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] Error: '" + ATLAS_TEXTURE + "' not found. Put it into the MyGUI media folder (where e.g. ProgressValueBar.png is).");
        }
        if (false == targetValid)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] Warning: 'Target Id' does not point to an existing game object - nothing is explored.");
        }
    }

    void ExplorationMapComponent::drawCell(const CellDraw& cellDraw)
    {
        if (nullptr == this->viewContent)
        {
            return;
        }

        const std::pair<int, int> cellKey(cellDraw.cellX, cellDraw.cellY);
        Ogre::Vector3 color = cellDraw.color;

        auto existingIt = this->cellFillWidgets.find(cellKey);
        if (this->cellFillWidgets.end() != existingIt)
        {
            // A revealed cell that is explored now: from hatched to filled.
            if (true == cellDraw.explored)
            {
                setAtlasImage(existingIt->second, ATLAS_FILL);
                existingIt->second->setColour(MyGUI::Colour(color.x, color.y, color.z));
            }
            return;
        }

        const int cellPixels = this->viewCellPixels;
        const std::pair<int, int> pixelPosition = this->getCellPixelPosition(cellDraw.cellX, cellDraw.cellY);
        const MyGUI::IntCoord coord(pixelPosition.first, pixelPosition.second, cellPixels, cellPixels);

        MyGUI::ImageBox* fillImageBox = nullptr;
        if (true == cellDraw.explored)
        {
            fillImageBox = createAtlasImageBox(this->viewContent, coord, ATLAS_FILL);
        }
        else
        {
            fillImageBox = createAtlasImageBox(this->viewContent, coord, ATLAS_FILL_KNOWN);
            color *= REVEALED_COLOR_FACTOR;
        }
        fillImageBox->setColour(MyGUI::Colour(color.x, color.y, color.z));
        this->cellFillWidgets.emplace(cellKey, fillImageBox);

        if (0 != cellDraw.borderMask)
        {
            MyGUI::ImageBox* borderImageBox = createAtlasImageBox(this->viewContent, coord, getBorderRect(cellDraw.borderMask));
            borderImageBox->setColour(MyGUI::Colour(cellDraw.frameColor.x, cellDraw.frameColor.y, cellDraw.frameColor.z));
        }

        // A bar across the wall on the side of each exit.
        const int longSide = std::max(3, cellPixels / 2);
        const int shortSide = std::max(2, cellPixels / 5);
        for (const Ogre::Vector2& direction : cellDraw.doorDirections)
        {
            MyGUI::IntCoord doorCoord;
            if (Ogre::Math::Abs(direction.x) >= Ogre::Math::Abs(direction.y))
            {
                int left = coord.left - shortSide / 2;
                if (direction.x > 0.0f)
                {
                    left = coord.left + cellPixels - shortSide / 2;
                }
                doorCoord = MyGUI::IntCoord(left, coord.top + (cellPixels - longSide) / 2, shortSide, longSide);
            }
            else
            {
                // Map up is widget up.
                int top = coord.top + cellPixels - shortSide / 2;
                if (direction.y > 0.0f)
                {
                    top = coord.top - shortSide / 2;
                }
                doorCoord = MyGUI::IntCoord(coord.left + (cellPixels - longSide) / 2, top, longSide, shortSide);
            }

            MyGUI::ImageBox* doorImageBox = createAtlasImageBox(this->viewContent, doorCoord, ATLAS_WHITE);
            doorImageBox->setColour(MyGUI::Colour(cellDraw.doorColor.x, cellDraw.doorColor.y, cellDraw.doorColor.z));
        }
    }

    void ExplorationMapComponent::destroyOverlays(void)
    {
        for (MyGUI::Widget* widget : this->overlayWidgets)
        {
            MyGUI::Gui::getInstancePtr()->destroyWidget(widget);
        }
        this->overlayWidgets.clear();
        this->targetCellHighlight = nullptr;
        this->targetImageBox = nullptr;
        this->cursorImageBox = nullptr;
    }

    void ExplorationMapComponent::drawOverlays(const OverlayDraw& overlayDraw)
    {
        if (nullptr == this->viewContent)
        {
            return;
        }

        // Recreated so that they stay on top of cells added later.
        this->destroyOverlays();

        const bool fullMap = MapMode::FULL == this->builtMode;

        int iconSize = std::max(10, std::min(24, static_cast<int>(static_cast<Ogre::Real>(this->viewCellPixels) * 0.9f)));
        if (true == fullMap)
        {
            iconSize = std::max(14, std::min(32, static_cast<int>(static_cast<Ogre::Real>(this->viewCellPixels) * 0.8f)));
        }

        for (const MarkerDraw& markerDraw : overlayDraw.markers)
        {
            if ("hidden" == markerDraw.state)
            {
                continue;
            }

            const int cellX = static_cast<int>(std::floor(markerDraw.cellSpace.x));
            const int cellY = static_cast<int>(std::floor(markerDraw.cellSpace.y));
            if (false == overlayDraw.showUnexploredMarkers && false == this->isCellRendered(cellX, cellY))
            {
                continue;
            }

            const Ogre::Vector2 pixel = this->cellSpaceToPixel(markerDraw.cellSpace);
            MyGUI::ImageBox* iconImageBox =
                createAtlasImageBox(this->viewContent, MyGUI::IntCoord(static_cast<int>(pixel.x) - iconSize / 2, static_cast<int>(pixel.y) - iconSize / 2, iconSize, iconSize), getMarkerIconRect(markerDraw.type, markerDraw.state));

            if ("collected" == markerDraw.state && "Item" != markerDraw.type && "Boss" != markerDraw.type)
            {
                iconImageBox->setAlpha(0.45f);
            }

            if (true == fullMap)
            {
                iconImageBox->setNeedMouseFocus(true);
                iconImageBox->setUserString("MarkerId", markerDraw.id);
                iconImageBox->eventMouseButtonClick += MyGUI::newDelegate(this, &ExplorationMapComponent::onMarkerClicked);
            }

            this->overlayWidgets.emplace_back(iconImageBox);
        }

        // The markers of the player, in the middle of their cell. Without mouse focus: a click goes through to the cell (cursor).
        for (const UserMarkerDraw& userMarkerDraw : overlayDraw.userMarkers)
        {
            if (false == this->isCellRendered(userMarkerDraw.cellX, userMarkerDraw.cellY))
            {
                continue;
            }

            const Ogre::Vector2 pixel = this->cellSpaceToPixel(Ogre::Vector2(static_cast<Ogre::Real>(userMarkerDraw.cellX) + 0.5f, static_cast<Ogre::Real>(userMarkerDraw.cellY) + 0.5f));
            MyGUI::ImageBox* iconImageBox = createAtlasImageBox(this->viewContent, MyGUI::IntCoord(static_cast<int>(pixel.x) - iconSize / 2, static_cast<int>(pixel.y) - iconSize / 2, iconSize, iconSize), ATLAS_ICON_CUSTOM);
            iconImageBox->setColour(MyGUI::Colour(USER_MARKER_COLOR.x, USER_MARKER_COLOR.y, USER_MARKER_COLOR.z));
            this->overlayWidgets.emplace_back(iconImageBox);

            if (true == fullMap && false == userMarkerDraw.label.empty())
            {
                MyGUI::TextBox* labelTextBox = this->viewContent->createWidget<MyGUI::TextBox>("TextBox", MyGUI::IntCoord(static_cast<int>(pixel.x) + iconSize / 2 + 2, static_cast<int>(pixel.y) - 11, 260, 22), MyGUI::Align::Default);
                labelTextBox->setTextAlign(MyGUI::Align::Left | MyGUI::Align::VCenter);
                labelTextBox->setTextColour(MyGUI::Colour(USER_MARKER_COLOR.x, USER_MARKER_COLOR.y, USER_MARKER_COLOR.z));
                labelTextBox->setTextShadow(true);
                labelTextBox->setCaption(MyGUI::TextIterator::toTagsString(NOWA::TranslationModule::getInstance()->translate(userMarkerDraw.label)));
                labelTextBox->setNeedMouseFocus(false);
                this->overlayWidgets.emplace_back(labelTextBox);
            }
        }

        // The cell of the target (pulsing) and the target itself, on top of everything.
        this->targetCellHighlight = createAtlasImageBox(this->viewContent, MyGUI::IntCoord(0, 0, this->viewCellPixels, this->viewCellPixels), ATLAS_HIGHLIGHT);
        this->overlayWidgets.emplace_back(this->targetCellHighlight);

        const int targetSize = std::max(8, static_cast<int>(static_cast<Ogre::Real>(iconSize) * 0.85f));
        this->targetImageBox = createAtlasImageBox(this->viewContent, MyGUI::IntCoord(0, 0, targetSize, targetSize), ATLAS_ICON_PLAYER);
        this->overlayWidgets.emplace_back(this->targetImageBox);

        // The cursor of the full map, a bit bigger than a cell, so it can be seen on a coloured room too.
        if (true == fullMap)
        {
            const int cursorSize = this->viewCellPixels + 6;
            this->cursorImageBox = createAtlasImageBox(this->viewContent, MyGUI::IntCoord(0, 0, cursorSize, cursorSize), getBorderRect(BORDER_LEFT | BORDER_RIGHT | BORDER_TOP | BORDER_BOTTOM));
            this->cursorImageBox->setColour(MyGUI::Colour(overlayDraw.cursorColor.x, overlayDraw.cursorColor.y, overlayDraw.cursorColor.z));
            this->cursorImageBox->setVisible(false);
            this->overlayWidgets.emplace_back(this->cursorImageBox);
        }
    }

    void ExplorationMapComponent::setCompletionCaption(const Ogre::String& completionCaption)
    {
        if (nullptr == this->completionTextBox)
        {
            return;
        }
        this->completionTextBox->setCaption(MyGUI::TextIterator::toTagsString(completionCaption));
    }

    void ExplorationMapComponent::setCursorCaption(const Ogre::String& cursorCaption)
    {
        if (nullptr == this->cursorTextBox)
        {
            return;
        }
        this->cursorTextBox->setCaption(MyGUI::TextIterator::toTagsString(cursorCaption));
    }

    void ExplorationMapComponent::showMarkerEditView(bool show, const Ogre::String& title, const Ogre::String& text)
    {
        if (nullptr == this->markerEditPanel || nullptr == this->markerEditBox)
        {
            return;
        }

        this->markerEditPanel->setVisible(show);
        this->renderMarkerEditShown = show;

        MyGUI::InputManager& inputManager = MyGUI::InputManager::getInstance();
        if (true == show)
        {
            if (nullptr != this->markerEditTitle)
            {
                this->markerEditTitle->setCaption(MyGUI::TextIterator::toTagsString(NOWA::TranslationModule::getInstance()->translate(title)));
            }
            this->setMarkerEditText(text);
            // Keyboard (and the on-screen keyboard of the Steam Deck) types right into it.
            inputManager.setKeyFocusWidget(this->markerEditBox);
        }
        else if (this->markerEditBox == inputManager.getKeyFocusWidget())
        {
            inputManager.resetKeyFocusWidget();
        }
    }

    void ExplorationMapComponent::setMarkerEditText(const Ogre::String& text)
    {
        this->renderMarkerEditText = text;
        if (nullptr == this->markerEditBox)
        {
            return;
        }
        this->markerEditBox->setOnlyText(text);
        this->markerEditBox->setTextCursor(this->markerEditBox->getTextLength());
    }

    void ExplorationMapComponent::updateTargetView(const Ogre::Vector2& targetCellSpace, bool targetValid, const std::pair<int, int>& cursorCell, bool cursorValid, Ogre::Real renderDt)
    {
        if (nullptr == this->viewRoot || nullptr == this->viewContent)
        {
            return;
        }

        this->pulseTime += renderDt;

        const Ogre::Vector2 pixel = this->cellSpaceToPixel(targetCellSpace);

        if (nullptr != this->targetImageBox)
        {
            this->targetImageBox->setVisible(targetValid);
            const MyGUI::IntSize size = this->targetImageBox->getSize();
            this->targetImageBox->setPosition(static_cast<int>(pixel.x) - size.width / 2, static_cast<int>(pixel.y) - size.height / 2);
        }

        if (nullptr != this->targetCellHighlight)
        {
            this->targetCellHighlight->setVisible(targetValid);
            const std::pair<int, int> cellPosition = this->getCellPixelPosition(static_cast<int>(std::floor(targetCellSpace.x)), static_cast<int>(std::floor(targetCellSpace.y)));
            this->targetCellHighlight->setPosition(cellPosition.first, cellPosition.second);
            this->targetCellHighlight->setAlpha(0.35f + 0.65f * (0.5f + 0.5f * std::sin(this->pulseTime * 5.0f)));
        }

        const bool fullMap = MapMode::FULL == this->builtMode;
        const bool showCursor = true == fullMap && true == cursorValid;

        if (nullptr != this->cursorImageBox)
        {
            this->cursorImageBox->setVisible(showCursor);
            if (true == showCursor)
            {
                const std::pair<int, int> cellPosition = this->getCellPixelPosition(cursorCell.first, cursorCell.second);
                this->cursorImageBox->setPosition(cellPosition.first - 3, cellPosition.second - 3);
                this->cursorImageBox->setAlpha(0.6f + 0.4f * (0.5f + 0.5f * std::sin(this->pulseTime * 3.0f)));
            }
        }

        // The point kept in the middle: on the full map the cursor (gliding), else the target.
        Ogre::Vector2 goal = pixel;
        bool hasGoal = targetValid;
        if (true == showCursor)
        {
            goal = this->cellSpaceToPixel(Ogre::Vector2(static_cast<Ogre::Real>(cursorCell.first) + 0.5f, static_cast<Ogre::Real>(cursorCell.second) + 0.5f));
            hasGoal = true;
        }

        if (true == hasGoal)
        {
            if (true == fullMap && true == this->viewFocusValid)
            {
                const Ogre::Real blend = std::min(1.0f, renderDt * CURSOR_FOLLOW_SPEED);
                this->viewFocus += (goal - this->viewFocus) * blend;
            }
            else
            {
                this->viewFocus = goal;
            }
            this->viewFocusValid = true;

            const MyGUI::IntSize rootSize = this->viewRoot->getSize();
            Ogre::Vector2 contentPosition(static_cast<Ogre::Real>(rootSize.width) * 0.5f - this->viewFocus.x, static_cast<Ogre::Real>(rootSize.height) * 0.5f - this->viewFocus.y);
            if (true == fullMap)
            {
                contentPosition += this->fullMapPan;
            }
            this->viewContent->setPosition(static_cast<int>(contentPosition.x), static_cast<int>(contentPosition.y));
        }

        // Cells drawn in between (exploring) are new children, so the clipping notices them via the child count.
        this->clipContentRound(false);
    }

    void ExplorationMapComponent::clipContentRound(bool force)
    {
        if (this->roundRadius <= 0 || nullptr == this->viewContent || nullptr == this->viewRoot)
        {
            return;
        }

        const MyGUI::IntPoint contentPosition = this->viewContent->getPosition();
        const size_t childCount = this->viewContent->getChildCount();
        if (false == force && contentPosition == this->roundClipPosition && childCount == this->roundClipChildCount)
        {
            return;
        }
        this->roundClipPosition = contentPosition;
        this->roundClipChildCount = childCount;

        const MyGUI::IntSize rootSize = this->viewRoot->getSize();
        const Ogre::Real centerX = static_cast<Ogre::Real>(rootSize.width) * 0.5f;
        const Ogre::Real centerY = static_cast<Ogre::Real>(rootSize.height) * 0.5f;
        // Inside of the ring (the ring is 1/32 of the diameter wide in the atlas).
        const Ogre::Real innerRadius = static_cast<Ogre::Real>(this->roundRadius) * (1.0f - 2.0f / 32.0f);
        const Ogre::Real maxHalf = static_cast<Ogre::Real>(this->viewCellPixels) * 0.5f;

        for (size_t i = 0; i < childCount; i++)
        {
            MyGUI::Widget* child = this->viewContent->getChildAt(i);
            // These are shown and hidden by updateTargetView. The target is always in the middle anyway.
            if (child == this->targetImageBox || child == this->targetCellHighlight || child == this->cursorImageBox)
            {
                continue;
            }

            const MyGUI::IntCoord coord = child->getCoord();
            const Ogre::Real halfWidth = std::min(static_cast<Ogre::Real>(coord.width) * 0.5f, maxHalf);
            const Ogre::Real halfHeight = std::min(static_cast<Ogre::Real>(coord.height) * 0.5f, maxHalf);
            const Ogre::Real dx = static_cast<Ogre::Real>(contentPosition.left + coord.left) + static_cast<Ogre::Real>(coord.width) * 0.5f - centerX;
            const Ogre::Real dy = static_cast<Ogre::Real>(contentPosition.top + coord.top) + static_cast<Ogre::Real>(coord.height) * 0.5f - centerY;
            // Farthest corner of the (at most one cell big) box must lie inside the ring.
            const Ogre::Real farX = std::abs(dx) + halfWidth;
            const Ogre::Real farY = std::abs(dy) + halfHeight;
            const bool inside = farX * farX + farY * farY <= innerRadius * innerRadius;
            if (inside != child->getVisible())
            {
                child->setVisible(inside);
            }
        }
    }

    void ExplorationMapComponent::onMarkerClicked(MyGUI::Widget* sender)
    {
        // MyGUI calls this on the render thread; the Lua closure must run on the logic thread.
        const Ogre::String markerId = sender->getUserString("MarkerId");

        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();
        NOWA::AppStateManager::LogicCommand logicCommand = [this, weakThis, markerId]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }

            if (false == this->markerClickedClosureFunction.is_valid())
            {
                return;
            }

            try
            {
                luabind::call_function<void>(this->markerClickedClosureFunction, markerId);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] Caught error in 'reactOnMarkerClicked' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void ExplorationMapComponent::runOnLogicThread(std::function<void(void)> function)
    {
        boost::weak_ptr<GameObjectComponent> weakThis = this->shared_from_this();
        NOWA::AppStateManager::LogicCommand logicCommand = [weakThis, function]()
        {
            boost::shared_ptr<GameObjectComponent> strongThis = weakThis.lock();
            if (nullptr == strongThis)
            {
                return;
            }
            function();
        };
        NOWA::AppStateManager::getSingletonPtr()->enqueue(std::move(logicCommand));
    }

    void ExplorationMapComponent::onContentPressed(MyGUI::Widget* sender, int left, int top, MyGUI::MouseButton id)
    {
        if (MyGUI::MouseButton::Left != id || nullptr == this->viewContent || this->viewCellPixels <= 0)
        {
            return;
        }

        // Absolute pixel -> cell of the map grid. Map y grows upwards, widget y downwards.
        const MyGUI::IntPoint contentPosition = this->viewContent->getAbsolutePosition();
        const Ogre::Real cellPixels = static_cast<Ogre::Real>(this->viewCellPixels);
        const int cellX = this->viewGridMinX + static_cast<int>(std::floor(static_cast<Ogre::Real>(left - contentPosition.left) / cellPixels));
        const int cellY = this->viewGridMaxY - static_cast<int>(std::floor(static_cast<Ogre::Real>(top - contentPosition.top) / cellPixels));

        this->runOnLogicThread(
            [this, cellX, cellY]()
            {
                if (MapMode::FULL == this->mapMode && false == this->markerEditOpen)
                {
                    this->setMapCursor(cellX, cellY);
                }
            });
    }

    void ExplorationMapComponent::onContentWheel(MyGUI::Widget* sender, int rel)
    {
        const Ogre::Real factor = rel > 0 ? 1.25f : 0.8f;
        this->runOnLogicThread(
            [this, factor]()
            {
                this->zoomFullMap(factor);
            });
    }

    void ExplorationMapComponent::onEditButtonClicked(MyGUI::Widget* sender)
    {
        const Ogre::String command = sender->getUserString("Command");

        if ("ok" == command)
        {
            // The text is read here, on the render thread, and handed over.
            const Ogre::String label = this->renderMarkerEditText;
            this->runOnLogicThread(
                [this, label]()
                {
                    this->applyMarkerEdit(label);
                });
            return;
        }

        this->runOnLogicThread(
            [this, command]()
            {
                if ("set" == command)
                {
                    this->editMarkerAtCursor();
                }
                else if ("remove" == command)
                {
                    this->removeMarkerAtCursor();
                }
                else if ("cancel" == command)
                {
                    this->cancelMarkerEdit();
                }
                else if ("previous" == command)
                {
                    this->cycleMarkerLabel(-1);
                }
                else if ("next" == command)
                {
                    this->cycleMarkerLabel(1);
                }
            });
    }

    void ExplorationMapComponent::onMarkerEditAccept(MyGUI::EditBox* sender)
    {
        // Enter
        const Ogre::String label = sender->getOnlyText().asUTF8();
        this->renderMarkerEditText = label;
        this->runOnLogicThread(
            [this, label]()
            {
                this->applyMarkerEdit(label);
            });
    }

    void ExplorationMapComponent::onMarkerEditTextChanged(MyGUI::EditBox* sender)
    {
        this->renderMarkerEditText = sender->getOnlyText().asUTF8();
    }

    void ExplorationMapComponent::onMarkerEditKeyPressed(MyGUI::Widget* sender, MyGUI::KeyCode key, unsigned int character)
    {
        if (MyGUI::KeyCode::Escape == key)
        {
            this->runOnLogicThread(
                [this]()
                {
                    this->cancelMarkerEdit();
                });
        }
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Attributes

    void ExplorationMapComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (ExplorationMapComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
            return;
        }
        if (ExplorationMapComponent::AttrMarkerCount() == attribute->getName())
        {
            this->setMarkerCount(attribute->getUInt());
            return;
        }

        bool layoutChanged = false;
        bool markersChanged = false;

        if (ExplorationMapComponent::AttrTargetId() == attribute->getName())
        {
            this->targetId->setValue(attribute->getULong());
        }
        else if (ExplorationMapComponent::AttrCellSize() == attribute->getName())
        {
            this->setCellSize(attribute->getReal());
            layoutChanged = true;
        }
        else if (ExplorationMapComponent::AttrExploreSize() == attribute->getName())
        {
            Ogre::Vector2 size = attribute->getVector2();
            size.x = std::max(size.x, 0.0f);
            size.y = std::max(size.y, 0.0f);
            this->exploreSize->setValue(size);
            this->hasLastTargetCell = false;
        }
        else if (ExplorationMapComponent::AttrAxis() == attribute->getName())
        {
            this->axis->setListSelectedValue(attribute->getListSelectedValue());
            layoutChanged = true;
        }
        else if (ExplorationMapComponent::AttrMiniMapPosition() == attribute->getName())
        {
            this->miniMapPosition->setValue(attribute->getVector2());
        }
        else if (ExplorationMapComponent::AttrMiniMapSize() == attribute->getName())
        {
            this->miniMapSize->setValue(attribute->getVector2());
        }
        else if (ExplorationMapComponent::AttrMiniMapCellPixels() == attribute->getName())
        {
            this->miniMapCellPixels->setValue(attribute->getUInt());
        }
        else if (ExplorationMapComponent::AttrFullMapCellPixels() == attribute->getName())
        {
            this->fullMapCellPixels->setValue(attribute->getUInt());
        }
        else if (ExplorationMapComponent::AttrShowMiniMapOnStart() == attribute->getName())
        {
            this->showMiniMapOnStart->setValue(attribute->getBool());
        }
        else if (ExplorationMapComponent::AttrMiniMapRound() == attribute->getName())
        {
            this->miniMapRound->setValue(attribute->getBool());
        }
        else if (ExplorationMapComponent::AttrLayer() == attribute->getName())
        {
            this->layer->setListSelectedValue(attribute->getListSelectedValue());
        }
        else if (ExplorationMapComponent::AttrShowSceneNames() == attribute->getName())
        {
            this->showSceneNames->setValue(attribute->getBool());
        }
        else if (ExplorationMapComponent::AttrShowUnexploredMarkers() == attribute->getName())
        {
            this->showUnexploredMarkers->setValue(attribute->getBool());
        }
        else if (ExplorationMapComponent::AttrBackgroundColor() == attribute->getName())
        {
            this->backgroundColor->setValue(attribute->getVector4());
        }
        else if (ExplorationMapComponent::AttrFrameColor() == attribute->getName())
        {
            this->frameColor->setValue(attribute->getVector3());
        }
        else if (ExplorationMapComponent::AttrDoorColor() == attribute->getName())
        {
            this->doorColor->setValue(attribute->getVector3());
        }
        else if (ExplorationMapComponent::AttrCompletionLabel() == attribute->getName())
        {
            this->completionLabel->setValue(attribute->getString());
        }
        else if (ExplorationMapComponent::AttrCompletedColor() == attribute->getName())
        {
            this->completedColor->setValue(attribute->getVector3());
        }
        else if (ExplorationMapComponent::AttrCompletedLabel() == attribute->getName())
        {
            this->completedLabel->setValue(attribute->getString());
        }
        else if (ExplorationMapComponent::AttrCursorColor() == attribute->getName())
        {
            this->cursorColor->setValue(attribute->getVector3());
        }
        else if (ExplorationMapComponent::AttrLayoutRootScene() == attribute->getName())
        {
            this->layoutRootScene->setValue(attribute->getString());
            layoutChanged = true;
        }
        else if (ExplorationMapComponent::AttrSceneMapOffsets() == attribute->getName())
        {
            this->sceneMapOffsets->setValue(attribute->getString());
            layoutChanged = true;
        }
        else if (ExplorationMapComponent::AttrButtonSkin() == attribute->getName())
        {
            this->buttonSkin->setValue(attribute->getString());
            this->rebuildView();
        }
        else if (ExplorationMapComponent::AttrEditBoxSkin() == attribute->getName())
        {
            this->editBoxSkin->setValue(attribute->getString());
            this->rebuildView();
        }
        else if (ExplorationMapComponent::AttrPanelSkin() == attribute->getName())
        {
            this->panelSkin->setValue(attribute->getString());
            this->rebuildView();
        }
        else if (ExplorationMapComponent::AttrUserMarkerLabels() == attribute->getName())
        {
            this->userMarkerLabels->setValue(attribute->getString());
        }
        else
        {
            for (size_t i = 0; i < this->markerTypes.size(); i++)
            {
                if (ExplorationMapComponent::AttrMarkerType() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->markerTypes[i]->setListSelectedValue(attribute->getListSelectedValue());
                    markersChanged = true;
                    break;
                }
                if (ExplorationMapComponent::AttrMarkerTarget() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->markerTargets[i]->setValue(attribute->getString());
                    markersChanged = true;
                    break;
                }
                if (ExplorationMapComponent::AttrMarkerLabel() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->markerLabels[i]->setValue(attribute->getString());
                    markersChanged = true;
                    break;
                }
            }
        }

        if (false == this->bConnected)
        {
            return;
        }

        if (true == layoutChanged)
        {
            this->buildLayout();
            this->hasLastTargetCell = false;
        }
        if (true == markersChanged)
        {
            this->resolveAttributeMarkers();
        }
        this->rebuildView();
    }

    void ExplorationMapComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TargetId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->targetId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CellSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cellSize->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ExploreSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->exploreSize->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Axis"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->axis->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MiniMapPosition"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->miniMapPosition->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "8"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MiniMapSize"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->miniMapSize->getVector2())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MiniMapCellPixels"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->miniMapCellPixels->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FullMapCellPixels"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->fullMapCellPixels->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShowMiniMapOnStart"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->showMiniMapOnStart->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MiniMapRound"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->miniMapRound->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Layer"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->layer->getListSelectedValue())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShowSceneNames"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->showSceneNames->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ShowUnexploredMarkers"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->showUnexploredMarkers->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "10"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "BackgroundColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->backgroundColor->getVector4())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "FrameColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->frameColor->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DoorColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->doorColor->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CompletionLabel"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->completionLabel->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CompletedColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->completedColor->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CompletedLabel"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->completedLabel->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "9"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "CursorColor"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->cursorColor->getVector3())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "UserMarkerLabels"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->userMarkerLabels->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LayoutRootScene"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->layoutRootScene->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SceneMapOffsets"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sceneMapOffsets->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ButtonSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->buttonSkin->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "EditBoxSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->editBoxSkin->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PanelSkin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->panelSkin->getString())));
        propertiesXML->append_node(propertyXML);

        const unsigned int count = static_cast<unsigned int>(this->markerTargets.size());
        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MarkerCount"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, count)));
        propertiesXML->append_node(propertyXML);

        for (unsigned int i = 0; i < count; i++)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(("MarkerType" + Ogre::StringConverter::toString(i)).c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->markerTypes[i]->getListSelectedValue())));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(("MarkerTarget" + Ogre::StringConverter::toString(i)).c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->markerTargets[i]->getString())));
            propertiesXML->append_node(propertyXML);

            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
            propertyXML->append_attribute(doc.allocate_attribute("name", doc.allocate_string(("MarkerLabel" + Ogre::StringConverter::toString(i)).c_str())));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->markerLabels[i]->getString())));
            propertiesXML->append_node(propertyXML);
        }
    }

    Ogre::String ExplorationMapComponent::getClassName(void) const
    {
        return "ExplorationMapComponent";
    }

    Ogre::String ExplorationMapComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void ExplorationMapComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);

        if (false == this->bConnected)
        {
            return;
        }

        if (false == activated)
        {
            this->mapMode = MapMode::HIDDEN;
        }
        else if (MapMode::HIDDEN == this->mapMode && true == this->miniMapEnabled)
        {
            this->mapMode = MapMode::MINI;
        }
        this->rebuildView();
    }

    bool ExplorationMapComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void ExplorationMapComponent::setTargetId(unsigned long targetId)
    {
        this->targetId->setValue(targetId);
    }

    unsigned long ExplorationMapComponent::getTargetId(void) const
    {
        return this->targetId->getULong();
    }

    void ExplorationMapComponent::setCellSize(Ogre::Real cellSize)
    {
        if (cellSize < 0.1f)
        {
            cellSize = 0.1f;
        }
        this->cellSize->setValue(cellSize);
    }

    Ogre::Real ExplorationMapComponent::getCellSize(void) const
    {
        return this->cellSize->getReal();
    }

    void ExplorationMapComponent::setMarkerCount(unsigned int markerCount)
    {
        this->markerCount->setValue(markerCount);
        const size_t oldSize = this->markerTargets.size();

        if (markerCount > oldSize)
        {
            this->markerTypes.resize(markerCount);
            this->markerTargets.resize(markerCount);
            this->markerLabels.resize(markerCount);

            for (size_t i = oldSize; i < markerCount; i++)
            {
                this->markerTypes[i] = new Variant(ExplorationMapComponent::AttrMarkerType() + Ogre::StringConverter::toString(i), MARKER_TYPES, this->attributes);
                this->markerTypes[i]->setDescription("What the marker shows.");

                this->markerTargets[i] = new Variant(ExplorationMapComponent::AttrMarkerTarget() + Ogre::StringConverter::toString(i), Ogre::String(""), this->attributes);
                this->markerTargets[i]->setDescription("The game object the marker stands for: 'SceneName:Id' for a game object in another scene, or just the 'Id' for one of the current scene.");

                this->markerLabels[i] = new Variant(ExplorationMapComponent::AttrMarkerLabel() + Ogre::StringConverter::toString(i), Ogre::String(""), this->attributes);
                this->markerLabels[i]->setDescription("Free text for the marker.");
                this->markerLabels[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }
        else if (markerCount < oldSize)
        {
            this->eraseVariants(this->markerTypes, markerCount);
            this->eraseVariants(this->markerTargets, markerCount);
            this->eraseVariants(this->markerLabels, markerCount);
        }
    }

    unsigned int ExplorationMapComponent::getMarkerCount(void) const
    {
        return this->markerCount->getUInt();
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Views

    void ExplorationMapComponent::showMiniMap(bool show)
    {
        this->miniMapEnabled = show;

        if (MapMode::FULL == this->mapMode)
        {
            // Takes effect when the full map is closed.
            return;
        }

        this->mapMode = MapMode::HIDDEN;
        if (true == show && true == this->activated->getBool())
        {
            this->mapMode = MapMode::MINI;
        }
        this->rebuildView();
    }

    bool ExplorationMapComponent::isMiniMapShown(void) const
    {
        return MapMode::MINI == this->mapMode;
    }

    void ExplorationMapComponent::setMiniMapAlpha(Ogre::Real alpha)
    {
        alpha = std::max(0.0f, std::min(1.0f, alpha));
        if (alpha == this->miniMapAlpha)
        {
            return;
        }
        this->miniMapAlpha = alpha;

        // Attention: NOT enqueueAndWait and no rebuildView, a fade calls this in every frame. Only the alpha of the root widget changes.
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, alpha]()
        {
            this->renderMiniMapAlpha = alpha;
            if (nullptr != this->viewRoot && MapMode::MINI == this->builtMode)
            {
                this->viewRoot->setAlpha(alpha);
            }
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ExplorationMapComponent::setMiniMapAlpha");
    }

    Ogre::Real ExplorationMapComponent::getMiniMapAlpha(void) const
    {
        return this->miniMapAlpha;
    }

    void ExplorationMapComponent::showFullMap(bool show)
    {
        if (true == show)
        {
            if (false == this->activated->getBool())
            {
                return;
            }
            this->mapMode = MapMode::FULL;
            this->markerEditOpen = false;

            // Each opening starts centered on the target, the cursor stands on it.
            NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
            {
                this->fullMapPan = Ogre::Vector2::ZERO;
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ExplorationMapComponent::showFullMap");
            this->resetMapCursor();
        }
        else
        {
            this->markerEditOpen = false;
            this->cursorValid = false;
            this->mapMode = MapMode::HIDDEN;
            if (true == this->miniMapEnabled && true == this->activated->getBool())
            {
                this->mapMode = MapMode::MINI;
            }
        }
        this->rebuildView();
    }

    bool ExplorationMapComponent::isFullMapShown(void) const
    {
        return MapMode::FULL == this->mapMode;
    }

    void ExplorationMapComponent::toggleFullMap(void)
    {
        this->showFullMap(MapMode::FULL != this->mapMode);
    }

    void ExplorationMapComponent::panFullMap(Ogre::Real deltaX, Ogre::Real deltaY)
    {
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, deltaX, deltaY]()
        {
            this->fullMapPan += Ogre::Vector2(deltaX, deltaY);
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ExplorationMapComponent::panFullMap");
    }

    void ExplorationMapComponent::zoomFullMap(Ogre::Real factor)
    {
        if (factor <= 0.0f)
        {
            return;
        }

        this->fullMapZoom = std::max(FULL_MAP_MIN_ZOOM, std::min(FULL_MAP_MAX_ZOOM, this->fullMapZoom * factor));

        if (MapMode::FULL == this->mapMode)
        {
            this->rebuildView();
        }
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Markers

    void ExplorationMapComponent::addMarker(const Ogre::String& markerId, const Ogre::String& sceneName, const Ogre::Vector3& position, const Ogre::String& type, const Ogre::String& label)
    {
        MapMarker mapMarker;
        mapMarker.id = markerId;
        mapMarker.sceneName = sceneName;
        if (true == mapMarker.sceneName.empty())
        {
            mapMarker.sceneName = Core::getSingletonPtr()->getSceneName();
        }
        mapMarker.worldPosition = position;
        mapMarker.type = type;
        mapMarker.label = label;

        auto it = std::find_if(this->luaMarkers.begin(), this->luaMarkers.end(),
            [&markerId](const MapMarker& other)
            {
                return other.id == markerId;
            });
        if (this->luaMarkers.end() != it)
        {
            *it = mapMarker;
        }
        else
        {
            this->luaMarkers.emplace_back(mapMarker);
        }

        this->rebuildView();
    }

    void ExplorationMapComponent::removeMarker(const Ogre::String& markerId)
    {
        this->luaMarkers.erase(std::remove_if(this->luaMarkers.begin(), this->luaMarkers.end(),
                                   [&markerId](const MapMarker& other)
                                   {
                                       return other.id == markerId;
                                   }),
            this->luaMarkers.end());
        this->rebuildView();
    }

    void ExplorationMapComponent::setMarkerState(const Ogre::String& markerId, const Ogre::String& state)
    {
        Ogre::String storedState = state;
        if ("normal" == storedState)
        {
            storedState = "";
        }
        AppStateManager::getSingletonPtr()->getMiniMapModule()->setMapMarkerState(markerId, storedState);
        this->rebuildView();
    }

    Ogre::String ExplorationMapComponent::getMarkerState(const Ogre::String& markerId) const
    {
        const Ogre::String state = AppStateManager::getSingletonPtr()->getMiniMapModule()->getMapMarkerState(markerId);
        if (true == state.empty())
        {
            return "normal";
        }
        return state;
    }

    void ExplorationMapComponent::setMarkerTypeDisplayName(const Ogre::String& type, const Ogre::String& displayName)
    {
        this->markerTypeDisplayNames[type] = displayName;
        if (MapMode::FULL == this->mapMode)
        {
            this->rebuildView();
        }
    }

    void ExplorationMapComponent::reactOnMarkerClicked(luabind::object closureFunction)
    {
        this->markerClickedClosureFunction = closureFunction;
    }

    void ExplorationMapComponent::reactOnUserMarkerSet(luabind::object closureFunction)
    {
        this->userMarkerSetClosureFunction = closureFunction;
    }

    Ogre::Vector2 ExplorationMapComponent::getSceneCellOfPosition(const Ogre::String& sceneName, const Ogre::Vector3& position) const
    {
        auto it = this->sceneIndices.find(sceneName);
        if (this->sceneIndices.end() == it)
        {
            return Ogre::Vector2(-1.0f, -1.0f);
        }

        // Exactly like exploreCurrentCell: clamped into the room, then local to the scene like the markers of the player.
        const MapScene& mapScene = this->mapScenes[it->second];
        const Ogre::Vector2 cellSpace = this->toCellSpace(it->second, position);
        const int cellX = clampInt(static_cast<int>(std::floor(cellSpace.x)), mapScene.cellX0, mapScene.cellX0 + mapScene.cellWidth - 1);
        const int cellY = clampInt(static_cast<int>(std::floor(cellSpace.y)), mapScene.cellY0, mapScene.cellY0 + mapScene.cellHeight - 1);
        return Ogre::Vector2(static_cast<Ogre::Real>(cellX - mapScene.cellX0), static_cast<Ogre::Real>(cellY - mapScene.cellY0));
    }

    bool ExplorationMapComponent::hasUserMarker(const Ogre::String& sceneName, int cellX, int cellY) const
    {
        Ogre::String label;
        return AppStateManager::getSingletonPtr()->getMiniMapModule()->getUserMapMarker(sceneName, cellX, cellY, label);
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Own markers of the player

    bool ExplorationMapComponent::isCellKnown(int cellX, int cellY) const
    {
        const int owner = this->getCellOwner(cellX, cellY);
        if (owner < 0)
        {
            return false;
        }

        const MapScene& mapScene = this->mapScenes[static_cast<size_t>(owner)];
        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();
        return true == miniMapModule->getIsSceneRevealed(mapScene.sceneName) || true == miniMapModule->getIsCellExplored(mapScene.sceneName, cellX - mapScene.cellX0, cellY - mapScene.cellY0);
    }

    void ExplorationMapComponent::resetMapCursor(void)
    {
        if (true == this->mapScenes.empty())
        {
            this->cursorValid = false;
            return;
        }

        std::pair<int, int> cell(this->gridMinX, this->gridMinY);
        if (true == this->hasLastTargetCell)
        {
            cell = this->lastTargetCell;
        }
        else if (this->currentSceneIndex >= 0)
        {
            const MapScene& mapScene = this->mapScenes[static_cast<size_t>(this->currentSceneIndex)];
            cell = std::make_pair(mapScene.cellX0 + mapScene.cellWidth / 2, mapScene.cellY0 + mapScene.cellHeight / 2);
        }
        this->setMapCursor(cell.first, cell.second);
    }

    void ExplorationMapComponent::setMapCursor(int cellX, int cellY)
    {
        this->cursorCell = std::make_pair(clampInt(cellX, this->gridMinX, this->gridMaxX), clampInt(cellY, this->gridMinY, this->gridMaxY));
        this->cursorValid = true;

        const Ogre::String cursorCaption = this->getCursorCaption();
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, cursorCaption]()
        {
            this->setCursorCaption(cursorCaption);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ExplorationMapComponent::setMapCursor");
    }

    Ogre::String ExplorationMapComponent::getCursorCaption(void) const
    {
        if (false == this->cursorValid || false == this->isCellKnown(this->cursorCell.first, this->cursorCell.second))
        {
            return "";
        }

        const MapScene& mapScene = this->mapScenes[static_cast<size_t>(this->getCellOwner(this->cursorCell.first, this->cursorCell.second))];
        Ogre::String caption = mapScene.sceneName;
        auto nameIt = this->sceneDisplayNames.find(mapScene.sceneName);
        if (this->sceneDisplayNames.end() != nameIt)
        {
            caption = nameIt->second;
        }
        caption = NOWA::TranslationModule::getInstance()->translate(caption);

        Ogre::String label;
        if (true == AppStateManager::getSingletonPtr()->getMiniMapModule()->getUserMapMarker(mapScene.sceneName, this->cursorCell.first - mapScene.cellX0, this->cursorCell.second - mapScene.cellY0, label) && false == label.empty())
        {
            caption += ": " + NOWA::TranslationModule::getInstance()->translate(label);
        }
        return caption;
    }

    void ExplorationMapComponent::moveMapCursor(int deltaX, int deltaY)
    {
        if (MapMode::FULL != this->mapMode || true == this->markerEditOpen)
        {
            return;
        }
        if (false == this->cursorValid)
        {
            this->resetMapCursor();
        }
        this->setMapCursor(this->cursorCell.first + deltaX, this->cursorCell.second + deltaY);
    }

    void ExplorationMapComponent::jumpMapCursor(int directionX, int directionY)
    {
        if (MapMode::FULL != this->mapMode || true == this->markerEditOpen || (0 == directionX && 0 == directionY))
        {
            return;
        }
        if (false == this->cursorValid)
        {
            this->resetMapCursor();
        }

        Ogre::Vector2 direction(static_cast<Ogre::Real>(directionX), static_cast<Ogre::Real>(directionY));
        direction.normalise();

        const int currentOwner = this->getCellOwner(this->cursorCell.first, this->cursorCell.second);
        const Ogre::Vector2 from(static_cast<Ogre::Real>(this->cursorCell.first), static_cast<Ogre::Real>(this->cursorCell.second));

        // The next known room in that direction: for each room its known cell nearest to the cursor. It must lie in the direction (not
        // more than about 60 degrees off), nearer and straighter wins.
        bool found = false;
        Ogre::Real bestScore = 0.0f;
        std::pair<int, int> bestCell(0, 0);

        for (size_t sceneIndex = 0; sceneIndex < this->mapScenes.size(); sceneIndex++)
        {
            if (static_cast<int>(sceneIndex) == currentOwner)
            {
                continue;
            }

            const MapScene& mapScene = this->mapScenes[sceneIndex];
            bool hasCell = false;
            Ogre::Real nearestDistance = 0.0f;
            std::pair<int, int> nearestCell(0, 0);
            for (int y = mapScene.cellY0; y < mapScene.cellY0 + mapScene.cellHeight; y++)
            {
                for (int x = mapScene.cellX0; x < mapScene.cellX0 + mapScene.cellWidth; x++)
                {
                    if (static_cast<int>(sceneIndex) != this->getCellOwner(x, y) || false == this->isCellKnown(x, y))
                    {
                        continue;
                    }
                    const Ogre::Real distance = Ogre::Vector2(static_cast<Ogre::Real>(x), static_cast<Ogre::Real>(y)).squaredDistance(from);
                    if (false == hasCell || distance < nearestDistance)
                    {
                        hasCell = true;
                        nearestDistance = distance;
                        nearestCell = std::make_pair(x, y);
                    }
                }
            }
            if (false == hasCell)
            {
                continue;
            }

            const Ogre::Vector2 delta(static_cast<Ogre::Real>(nearestCell.first) - from.x, static_cast<Ogre::Real>(nearestCell.second) - from.y);
            const Ogre::Real along = delta.dotProduct(direction);
            const Ogre::Real across = Ogre::Math::Abs(delta.crossProduct(direction));
            if (along <= 0.0f || across > along * 1.8f)
            {
                continue;
            }

            const Ogre::Real score = along + 2.0f * across;
            if (false == found || score < bestScore)
            {
                found = true;
                bestScore = score;
                bestCell = nearestCell;
            }
        }

        if (true == found)
        {
            this->setMapCursor(bestCell.first, bestCell.second);
        }
    }

    Ogre::String ExplorationMapComponent::getMapCursorScene(void) const
    {
        if (false == this->cursorValid)
        {
            return "";
        }
        const int owner = this->getCellOwner(this->cursorCell.first, this->cursorCell.second);
        if (owner < 0)
        {
            return "";
        }
        return this->mapScenes[static_cast<size_t>(owner)].sceneName;
    }

    bool ExplorationMapComponent::hasMarkerAtCursor(void) const
    {
        const int owner = this->cursorValid ? this->getCellOwner(this->cursorCell.first, this->cursorCell.second) : -1;
        if (owner < 0)
        {
            return false;
        }
        const MapScene& mapScene = this->mapScenes[static_cast<size_t>(owner)];
        Ogre::String label;
        return AppStateManager::getSingletonPtr()->getMiniMapModule()->getUserMapMarker(mapScene.sceneName, this->cursorCell.first - mapScene.cellX0, this->cursorCell.second - mapScene.cellY0, label);
    }

    bool ExplorationMapComponent::editMarkerAtCursor(void)
    {
        if (true == this->markerEditOpen)
        {
            return true;
        }
        if (MapMode::FULL != this->mapMode || false == this->cursorValid || false == this->isCellKnown(this->cursorCell.first, this->cursorCell.second))
        {
            return false;
        }

        const MapScene& mapScene = this->mapScenes[static_cast<size_t>(this->getCellOwner(this->cursorCell.first, this->cursorCell.second))];
        const Ogre::StringVector labels = Ogre::StringUtil::split(this->userMarkerLabels->getString(), ";");

        Ogre::String label;
        const bool existing = AppStateManager::getSingletonPtr()->getMiniMapModule()->getUserMapMarker(mapScene.sceneName, this->cursorCell.first - mapScene.cellX0, this->cursorCell.second - mapScene.cellY0, label);
        this->markerLabelIndex = -1;
        if (false == existing && false == labels.empty())
        {
            // A new marker starts with the first text, so the gamepad only has to confirm.
            label = labels[0];
            Ogre::StringUtil::trim(label);
            // The player sees and keeps the text in his language
            label = NOWA::TranslationModule::getInstance()->translate(label);
            this->markerLabelIndex = 0;
        }

        this->markerEditOpen = true;
        this->markerEditCell = this->cursorCell;

        Ogre::String title = mapScene.sceneName;
        auto nameIt = this->sceneDisplayNames.find(mapScene.sceneName);
        if (this->sceneDisplayNames.end() != nameIt)
        {
            title = nameIt->second;
        }

        NOWA::GraphicsModule::RenderCommand renderCommand = [this, title, label]()
        {
            this->showMarkerEditView(true, title, label);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ExplorationMapComponent::editMarkerAtCursor");
        return true;
    }

    void ExplorationMapComponent::cycleMarkerLabel(int step)
    {
        if (false == this->markerEditOpen || 0 == step)
        {
            return;
        }

        Ogre::StringVector labels;
        for (Ogre::String label : Ogre::StringUtil::split(this->userMarkerLabels->getString(), ";"))
        {
            Ogre::StringUtil::trim(label);
            if (false == label.empty())
            {
                // The player sees and keeps the text in his language
                labels.emplace_back(NOWA::TranslationModule::getInstance()->translate(label));
            }
        }
        if (true == labels.empty())
        {
            return;
        }

        const int count = static_cast<int>(labels.size());
        if (this->markerLabelIndex < 0)
        {
            this->markerLabelIndex = step > 0 ? 0 : count - 1;
        }
        else
        {
            this->markerLabelIndex = ((this->markerLabelIndex + step) % count + count) % count;
        }

        const Ogre::String label = labels[static_cast<size_t>(this->markerLabelIndex)];
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, label]()
        {
            this->setMarkerEditText(label);
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ExplorationMapComponent::cycleMarkerLabel");
    }

    void ExplorationMapComponent::confirmMarkerEdit(void)
    {
        if (false == this->markerEditOpen)
        {
            return;
        }

        // The text lives in the edit box on the render thread. Comes after every text set before, the queue keeps the order.
        Ogre::String label;
        NOWA::GraphicsModule::RenderCommand renderCommand = [this, &label]()
        {
            label = this->renderMarkerEditText;
        };
        NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "ExplorationMapComponent::confirmMarkerEdit");

        this->applyMarkerEdit(label);
    }

    void ExplorationMapComponent::applyMarkerEdit(const Ogre::String& label)
    {
        if (false == this->markerEditOpen)
        {
            return;
        }
        this->markerEditOpen = false;

        const int owner = this->getCellOwner(this->markerEditCell.first, this->markerEditCell.second);
        if (owner >= 0)
        {
            Ogre::String text = label;
            Ogre::StringUtil::trim(text);
            if (text.size() > USER_MARKER_MAX_TEXT_LENGTH)
            {
                text = text.substr(0, USER_MARKER_MAX_TEXT_LENGTH);
            }

            const MapScene& mapScene = this->mapScenes[static_cast<size_t>(owner)];
            const Ogre::String sceneName = mapScene.sceneName;
            const int localCellX = this->markerEditCell.first - mapScene.cellX0;
            const int localCellY = this->markerEditCell.second - mapScene.cellY0;
            AppStateManager::getSingletonPtr()->getMiniMapModule()->setUserMapMarker(sceneName, localCellX, localCellY, text);

            // Also hides the editor. Before the closure, so a script that reacts on the marker sees the map as it is now.
            this->rebuildView();

            // Always on the logic thread here: confirmMarkerEdit comes from Lua, the MyGUI callbacks go through runOnLogicThread.
            if (true == this->userMarkerSetClosureFunction.is_valid())
            {
                try
                {
                    luabind::call_function<void>(this->userMarkerSetClosureFunction, sceneName, localCellX, localCellY, text);
                }
                catch (luabind::error& error)
                {
                    luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                    std::stringstream msg;
                    msg << errorMsg;
                    Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[ExplorationMapComponent] Caught error in 'reactOnUserMarkerSet' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
                }
            }
            return;
        }

        // Also hides the editor.
        this->rebuildView();
    }

    void ExplorationMapComponent::cancelMarkerEdit(void)
    {
        if (false == this->markerEditOpen)
        {
            return;
        }
        this->markerEditOpen = false;

        NOWA::GraphicsModule::RenderCommand renderCommand = [this]()
        {
            this->showMarkerEditView(false, "", "");
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "ExplorationMapComponent::cancelMarkerEdit");
    }

    bool ExplorationMapComponent::isMarkerEditOpen(void) const
    {
        return this->markerEditOpen;
    }

    void ExplorationMapComponent::removeMarkerAtCursor(void)
    {
        if (MapMode::FULL != this->mapMode || false == this->cursorValid)
        {
            return;
        }

        const int owner = this->getCellOwner(this->cursorCell.first, this->cursorCell.second);
        if (owner < 0)
        {
            return;
        }

        const MapScene& mapScene = this->mapScenes[static_cast<size_t>(owner)];
        AppStateManager::getSingletonPtr()->getMiniMapModule()->removeUserMapMarker(mapScene.sceneName, this->cursorCell.first - mapScene.cellX0, this->cursorCell.second - mapScene.cellY0);

        if (true == this->markerEditOpen && this->markerEditCell == this->cursorCell)
        {
            this->markerEditOpen = false;
        }
        this->rebuildView();
    }

    void ExplorationMapComponent::setMarkerEditCaptions(const Ogre::String& setMarkerCaption, const Ogre::String& removeCaption, const Ogre::String& okCaption, const Ogre::String& cancelCaption)
    {
        this->setMarkerCaption = setMarkerCaption;
        this->removeMarkerCaption = removeCaption;
        this->okCaption = okCaption;
        this->cancelCaption = cancelCaption;
        if (MapMode::FULL == this->mapMode)
        {
            this->rebuildView();
        }
    }

    void ExplorationMapComponent::setFullMapHint(const Ogre::String& hint)
    {
        this->fullMapHint = hint;
        if (MapMode::FULL == this->mapMode)
        {
            this->rebuildView();
        }
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Exploration

    void ExplorationMapComponent::revealScene(const Ogre::String& sceneName)
    {
        AppStateManager::getSingletonPtr()->getMiniMapModule()->setSceneRevealed(sceneName, true);
        this->rebuildView();
    }

    bool ExplorationMapComponent::isSceneRevealed(const Ogre::String& sceneName) const
    {
        return AppStateManager::getSingletonPtr()->getMiniMapModule()->getIsSceneRevealed(sceneName);
    }

    void ExplorationMapComponent::setSceneCompleted(const Ogre::String& sceneName, bool completed)
    {
        Ogre::String name = sceneName;
        if (true == name.empty())
        {
            name = Core::getSingletonPtr()->getSceneName();
        }
        AppStateManager::getSingletonPtr()->getMiniMapModule()->setSceneCompleted(name, completed);
        this->rebuildView();
    }

    bool ExplorationMapComponent::isSceneCompleted(const Ogre::String& sceneName) const
    {
        Ogre::String name = sceneName;
        if (true == name.empty())
        {
            name = Core::getSingletonPtr()->getSceneName();
        }
        return AppStateManager::getSingletonPtr()->getMiniMapModule()->getIsSceneCompleted(name);
    }

    void ExplorationMapComponent::revealAllScenes(void)
    {
        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();
        for (const MapScene& mapScene : this->mapScenes)
        {
            miniMapModule->setSceneRevealed(mapScene.sceneName, true);
        }
        this->rebuildView();
    }

    void ExplorationMapComponent::resetExploration(void)
    {
        AppStateManager::getSingletonPtr()->getMiniMapModule()->clearExploration();
        this->hasLastTargetCell = false;

        std::vector<std::pair<int, int>> newCells;
        this->exploreCurrentCell(newCells);
        this->rebuildView();
    }

    Ogre::String ExplorationMapComponent::getExplorationState(void) const
    {
        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();
        std::ostringstream stream;

        // Visited scenes
        stream << "V>";
        bool first = true;
        for (const Ogre::String& sceneName : miniMapModule->getVisitedScenes())
        {
            if (false == isValidStateToken(sceneName))
            {
                continue;
            }
            stream << (true == first ? "" : ",") << sceneName;
            first = false;
        }

        // Revealed scenes
        stream << "|R>";
        first = true;
        for (const Ogre::String& sceneName : miniMapModule->getRevealedScenes())
        {
            if (false == isValidStateToken(sceneName))
            {
                continue;
            }
            stream << (true == first ? "" : ",") << sceneName;
            first = false;
        }

        // Cell size the cells below were counted with. Loaded with another 'Cell Size' they are converted, see setExplorationState.
        stream << "|S>" << Ogre::StringConverter::toString(std::max(this->cellSize->getReal(), 0.1f));

        // Explored cells, by scene
        stream << "|E>";
        first = true;
        for (const auto& sceneCells : miniMapModule->getExploredCells())
        {
            if (false == isValidStateToken(sceneCells.first) || true == sceneCells.second.empty())
            {
                continue;
            }
            stream << (true == first ? "" : ";") << sceneCells.first << ":";
            first = false;

            bool firstCell = true;
            for (const std::pair<int, int>& cell : sceneCells.second)
            {
                stream << (true == firstCell ? "" : ",") << cell.first << "_" << cell.second;
                firstCell = false;
            }
        }

        // Marker states
        stream << "|M>";
        first = true;
        for (const auto& markerState : miniMapModule->getMapMarkerStates())
        {
            if (false == isValidStateToken(markerState.first) || false == isValidStateToken(markerState.second))
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                    "[ExplorationMapComponent] Warning: The state of the marker '" + markerState.first + "' can not be saved, the marker id or state contains one of the characters = [ ] | ; : , > or a line break.");
                continue;
            }
            stream << (true == first ? "" : ";") << markerState.first << ":" << markerState.second;
            first = false;
        }

        // Completed scenes (all mysteries solved)
        stream << "|C>";
        first = true;
        for (const Ogre::String& sceneName : miniMapModule->getCompletedScenes())
        {
            if (false == isValidStateToken(sceneName))
            {
                continue;
            }
            stream << (true == first ? "" : ",") << sceneName;
            first = false;
        }

        // Markers of the player: scene, cell and the text (encoded, it may contain anything)
        stream << "|U>";
        first = true;
        for (const auto& userMarker : miniMapModule->getUserMapMarkers())
        {
            if (false == isValidStateToken(userMarker.first.first))
            {
                continue;
            }
            stream << (true == first ? "" : ";") << userMarker.first.first << ":" << userMarker.first.second.first << "_" << userMarker.first.second.second << ":" << encodeStateText(userMarker.second);
            first = false;
        }

        return stream.str();
    }

    void ExplorationMapComponent::setExplorationState(const Ogre::String& explorationState)
    {
        MiniMapModule* miniMapModule = AppStateManager::getSingletonPtr()->getMiniMapModule();
        miniMapModule->clearExploration();

        const Ogre::StringVector sections = Ogre::StringUtil::split(explorationState, "|");

        // The cells are counted in 'Cell Size' units. A state saved with another cell size (2026-11-23: PrehistoricLax 10 -> 5, at 10 the rooms
        // did not fit, e.g. Level24 between Level26 and Level28) is converted: every saved cell becomes all cells it covers now. A state without
        // 'S>' is from before and was counted with the old default 10.
        Ogre::Real savedCellSize = 10.0f;
        for (const Ogre::String& section : sections)
        {
            if (section.size() > 2 && 'S' == section[0] && '>' == section[1])
            {
                savedCellSize = std::max(Ogre::StringConverter::parseReal(section.substr(2), 10.0f), 0.1f);
            }
        }
        const Ogre::Real cellScale = savedCellSize / std::max(this->cellSize->getReal(), 0.1f);
        const bool convertCells = Ogre::Math::Abs(cellScale - 1.0f) > 0.001f;
        // [first, last] of the current cells covered by one saved cell index.
        auto convertCellRange = [cellScale](int savedIndex, int& first, int& last)
        {
            first = static_cast<int>(std::floor(static_cast<Ogre::Real>(savedIndex) * cellScale + 0.001f));
            last = std::max(first, static_cast<int>(std::ceil(static_cast<Ogre::Real>(savedIndex + 1) * cellScale - 0.001f)) - 1);
        };
        if (true == convertCells)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                "[ExplorationMapComponent] Exploration state was saved with cell size " + Ogre::StringConverter::toString(savedCellSize) + ", converted to " + Ogre::StringConverter::toString(this->cellSize->getReal()) + ".");
        }

        for (const Ogre::String& section : sections)
        {
            if (section.size() < 2 || '>' != section[1])
            {
                continue;
            }

            const char kind = section[0];
            const Ogre::String content = section.substr(2);

            if ('V' == kind)
            {
                for (const Ogre::String& sceneName : Ogre::StringUtil::split(content, ","))
                {
                    miniMapModule->setSceneVisited(sceneName, true);
                }
            }
            else if ('R' == kind)
            {
                for (const Ogre::String& sceneName : Ogre::StringUtil::split(content, ","))
                {
                    miniMapModule->setSceneRevealed(sceneName, true);
                }
            }
            else if ('E' == kind)
            {
                for (const Ogre::String& sceneCells : Ogre::StringUtil::split(content, ";"))
                {
                    const Ogre::StringVector sceneAndCells = Ogre::StringUtil::split(sceneCells, ":");
                    if (2 != sceneAndCells.size())
                    {
                        continue;
                    }

                    for (const Ogre::String& cell : Ogre::StringUtil::split(sceneAndCells[1], ","))
                    {
                        const Ogre::StringVector cellXY = Ogre::StringUtil::split(cell, "_");
                        if (2 != cellXY.size())
                        {
                            continue;
                        }
                        const int savedX = Ogre::StringConverter::parseInt(cellXY[0]);
                        const int savedY = Ogre::StringConverter::parseInt(cellXY[1]);
                        if (false == convertCells)
                        {
                            miniMapModule->setCellExplored(sceneAndCells[0], savedX, savedY);
                            continue;
                        }
                        int firstX = 0, lastX = 0, firstY = 0, lastY = 0;
                        convertCellRange(savedX, firstX, lastX);
                        convertCellRange(savedY, firstY, lastY);
                        for (int y = firstY; y <= lastY; y++)
                        {
                            for (int x = firstX; x <= lastX; x++)
                            {
                                miniMapModule->setCellExplored(sceneAndCells[0], x, y);
                            }
                        }
                    }
                }
            }
            else if ('M' == kind)
            {
                for (const Ogre::String& markerState : Ogre::StringUtil::split(content, ";"))
                {
                    const Ogre::StringVector idAndState = Ogre::StringUtil::split(markerState, ":");
                    if (2 != idAndState.size())
                    {
                        continue;
                    }
                    miniMapModule->setMapMarkerState(idAndState[0], idAndState[1]);
                }
            }
            else if ('C' == kind)
            {
                for (const Ogre::String& sceneName : Ogre::StringUtil::split(content, ","))
                {
                    miniMapModule->setSceneCompleted(sceneName, true);
                }
            }
            else if ('U' == kind)
            {
                for (const Ogre::String& userMarker : Ogre::StringUtil::split(content, ";"))
                {
                    // Attention: not split, an empty text would vanish. 'Level7:3_1:' is a marker without text.
                    const size_t firstColon = userMarker.find(':');
                    const size_t secondColon = Ogre::String::npos == firstColon ? Ogre::String::npos : userMarker.find(':', firstColon + 1);
                    if (Ogre::String::npos == secondColon)
                    {
                        continue;
                    }

                    const Ogre::StringVector cellXY = Ogre::StringUtil::split(userMarker.substr(firstColon + 1, secondColon - firstColon - 1), "_");
                    if (2 != cellXY.size())
                    {
                        continue;
                    }
                    int markerX = Ogre::StringConverter::parseInt(cellXY[0]);
                    int markerY = Ogre::StringConverter::parseInt(cellXY[1]);
                    if (true == convertCells)
                    {
                        // The first cell the saved cell covers now.
                        int lastX = 0, lastY = 0;
                        convertCellRange(markerX, markerX, lastX);
                        convertCellRange(markerY, markerY, lastY);
                    }
                    miniMapModule->setUserMapMarker(userMarker.substr(0, firstColon), markerX, markerY, decodeStateText(userMarker.substr(secondColon + 1)));
                }
            }
        }

        // The cell the target stands in right now is explored again, exactly like in connect.
        this->hasLastTargetCell = false;
        if (true == this->bConnected)
        {
            std::vector<std::pair<int, int>> newCells;
            this->exploreCurrentCell(newCells);
        }
        this->rebuildView();
    }

    void ExplorationMapComponent::setSceneColor(const Ogre::String& sceneName, const Ogre::Vector3& color)
    {
        this->sceneColors[sceneName] = color;
        this->rebuildView();
    }

    void ExplorationMapComponent::setSceneDisplayName(const Ogre::String& sceneName, const Ogre::String& displayName)
    {
        this->sceneDisplayNames[sceneName] = displayName;
        if (MapMode::FULL == this->mapMode)
        {
            this->rebuildView();
        }
    }

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Lua registration part

    ExplorationMapComponent* getExplorationMapComponentFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<ExplorationMapComponent>(gameObject->getComponentWithOccurrence<ExplorationMapComponent>(occurrenceIndex)).get();
    }

    ExplorationMapComponent* getExplorationMapComponent(GameObject* gameObject)
    {
        return makeStrongPtr<ExplorationMapComponent>(gameObject->getComponent<ExplorationMapComponent>()).get();
    }

    ExplorationMapComponent* getExplorationMapComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<ExplorationMapComponent>(gameObject->getComponentFromName<ExplorationMapComponent>(name)).get();
    }

    void ExplorationMapComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectController)
    {
        module(lua)[class_<ExplorationMapComponent, GameObjectComponent>("ExplorationMapComponent")
                .def("setActivated", &ExplorationMapComponent::setActivated)
                .def("isActivated", &ExplorationMapComponent::isActivated)
                .def("showMiniMap", &ExplorationMapComponent::showMiniMap)
                .def("isMiniMapShown", &ExplorationMapComponent::isMiniMapShown)
                .def("setMiniMapAlpha", &ExplorationMapComponent::setMiniMapAlpha)
                .def("getMiniMapAlpha", &ExplorationMapComponent::getMiniMapAlpha)
                .def("showFullMap", &ExplorationMapComponent::showFullMap)
                .def("isFullMapShown", &ExplorationMapComponent::isFullMapShown)
                .def("toggleFullMap", &ExplorationMapComponent::toggleFullMap)
                .def("panFullMap", &ExplorationMapComponent::panFullMap)
                .def("zoomFullMap", &ExplorationMapComponent::zoomFullMap)
                .def("addMarker", &ExplorationMapComponent::addMarker)
                .def("removeMarker", &ExplorationMapComponent::removeMarker)
                .def("setMarkerState", &ExplorationMapComponent::setMarkerState)
                .def("getMarkerState", &ExplorationMapComponent::getMarkerState)
                .def("setMarkerTypeDisplayName", &ExplorationMapComponent::setMarkerTypeDisplayName)
                .def("reactOnMarkerClicked", &ExplorationMapComponent::reactOnMarkerClicked)
                .def("revealScene", &ExplorationMapComponent::revealScene)
                .def("isSceneRevealed", &ExplorationMapComponent::isSceneRevealed)
                .def("revealAllScenes", &ExplorationMapComponent::revealAllScenes)
                .def("getCompletionPercent", &ExplorationMapComponent::getCompletionPercent)
                .def("resetExploration", &ExplorationMapComponent::resetExploration)
                .def("getExplorationState", &ExplorationMapComponent::getExplorationState)
                .def("setExplorationState", &ExplorationMapComponent::setExplorationState)
                .def("setSceneColor", &ExplorationMapComponent::setSceneColor)
                .def("setSceneDisplayName", &ExplorationMapComponent::setSceneDisplayName)
                .def("setSceneCompleted", &ExplorationMapComponent::setSceneCompleted)
                .def("isSceneCompleted", &ExplorationMapComponent::isSceneCompleted)
                .def("moveMapCursor", &ExplorationMapComponent::moveMapCursor)
                .def("jumpMapCursor", &ExplorationMapComponent::jumpMapCursor)
                .def("getMapCursorScene", &ExplorationMapComponent::getMapCursorScene)
                .def("hasMarkerAtCursor", &ExplorationMapComponent::hasMarkerAtCursor)
                .def("editMarkerAtCursor", &ExplorationMapComponent::editMarkerAtCursor)
                .def("cycleMarkerLabel", &ExplorationMapComponent::cycleMarkerLabel)
                .def("confirmMarkerEdit", &ExplorationMapComponent::confirmMarkerEdit)
                .def("cancelMarkerEdit", &ExplorationMapComponent::cancelMarkerEdit)
                .def("isMarkerEditOpen", &ExplorationMapComponent::isMarkerEditOpen)
                .def("removeMarkerAtCursor", &ExplorationMapComponent::removeMarkerAtCursor)
                .def("setMarkerEditCaptions", &ExplorationMapComponent::setMarkerEditCaptions)
                .def("setFullMapHint", &ExplorationMapComponent::setFullMapHint)
                .def("getSceneCellOfPosition", &ExplorationMapComponent::getSceneCellOfPosition)
                .def("hasUserMarker", &ExplorationMapComponent::hasUserMarker)
                .def("reactOnUserMarkerSet", &ExplorationMapComponent::reactOnUserMarkerSet)];

        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "class inherits GameObjectComponent", ExplorationMapComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setActivated(bool activated)", "Sets whether the map is active. Deactivated, nothing is shown.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool isActivated()", "Gets whether the map is active.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void showMiniMap(bool show)", "Shows or hides the mini map in the corner.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool isMiniMapShown()", "Gets whether the mini map is shown.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setMiniMapAlpha(float alpha)",
            "Sets the alpha of the whole mini map (0 = invisible, 1 = normal), e.g. to fade it out while a speech bubble is up behind it. Cheap, can be called every frame.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "float getMiniMapAlpha()", "Gets the alpha of the mini map set via setMiniMapAlpha.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void showFullMap(bool show)", "Shows or hides the full map. Hiding it returns to the mini map, if that is enabled.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool isFullMapShown()", "Gets whether the full map is shown.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void toggleFullMap()", "Toggles the full map.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void panFullMap(float deltaX, float deltaY)", "Moves the full map by the given pixels.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void zoomFullMap(float factor)", "Zooms the full map, e.g. 1.25 zooms in, 0.8 zooms out.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void addMarker(String markerId, String sceneName, Vector3 position, String type, String label)",
            "Adds or replaces a marker. Scene name empty = current scene. Types: 'SavePoint', 'Teleporter', 'Boss', 'Item', 'Shop', 'LockedDoor', 'Secret', 'Custom'.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void removeMarker(String markerId)", "Removes a marker added via addMarker.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setMarkerState(String markerId, String state)",
            "Sets the marker state: 'normal', 'collected' (item taken, boss defeated) or 'hidden'. Kept across scene changes. For markers configured as attribute, the id is their 'Marker Target'.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "String getMarkerState(String markerId)", "Gets the marker state.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setMarkerTypeDisplayName(String type, String displayName)", "Sets the legend text for a marker type, e.g. for localization.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void reactOnMarkerClicked(func closure, markerId)", "Called when a marker is clicked on the full map, e.g. for fast travel via teleporters.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void revealScene(String sceneName)", "Reveals a whole scene without exploring it (map station, map item). Drawn hatched.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool isSceneRevealed(String sceneName)", "Gets whether a scene is revealed.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void revealAllScenes()", "Reveals all scenes on the map.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "float getCompletionPercent()", "Gets the explored cells of all scenes on the map in percent (0 - 100).");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void resetExploration()", "Forgets explored cells, revealed scenes and marker states, e.g. for a new game.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "String getExplorationState()",
            "Gets visited scenes, explored cells, revealed scenes, marker states, completed scenes and the markers of the player as one string, e.g. to store it as global string value in the save game.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setExplorationState(String explorationState)",
            "Replaces the whole exploration state by one from getExplorationState, e.g. after loading a save game. An empty string forgets everything.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setSceneColor(String sceneName, Vector3 color)", "Sets the room colour of a scene.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setSceneDisplayName(String sceneName, String displayName)", "Sets the name shown on the full map for a scene.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setSceneCompleted(String sceneName, bool completed)",
            "Marks a scene as completed, e.g. when all its mysteries are solved: its room gets a border in 'Completed Color', the legend shows 'Completed Label'. Scene name empty = current scene. Part of the exploration state.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool isSceneCompleted(String sceneName)", "Gets whether a scene is completed. Scene name empty = current scene.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void moveMapCursor(int deltaX, int deltaY)", "Moves the cursor of the full map by cells, positive y is up. E.g. for the left stick.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void jumpMapCursor(int directionX, int directionY)",
            "Moves the cursor of the full map into the next known scene in that direction, positive y is up. E.g. for the D-pad.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "String getMapCursorScene()", "Gets the scene the cursor of the full map is in, empty if none.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool hasMarkerAtCursor()", "Gets whether the player has set a marker in the cell of the cursor.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool editMarkerAtCursor()",
            "Opens the marker editor for the cell of the cursor (a new marker or the one that is there). Only in explored or revealed cells. Returns whether the editor is open.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void cycleMarkerLabel(int step)", "Puts the next (1) or previous (-1) text of 'User Marker Labels' into the marker editor. For the gamepad.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void confirmMarkerEdit()", "Sets the marker with the text of the editor and closes it.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void cancelMarkerEdit()", "Closes the marker editor without changes.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool isMarkerEditOpen()", "Gets whether the marker editor is open. Then the keyboard types into it.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void removeMarkerAtCursor()", "Removes the marker of the player in the cell of the cursor.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setMarkerEditCaptions(String setMarker, String remove, String ok, String cancel)", "Sets the button texts of the full map and the marker editor.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void setFullMapHint(String hint)", "Sets the help text top right on the full map, e.g. the gamepad buttons. Empty hides it.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "Vector2 getSceneCellOfPosition(String sceneName, Vector3 position)",
            "Gets the cell of a world position of a scene, local to the scene like the markers of the player (0, 0 = bottom left). (-1, -1) if the scene is not on the map.");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "bool hasUserMarker(String sceneName, int cellX, int cellY)", "Gets whether the player has set an own marker in this cell of a scene (local cell).");
        LuaScriptApi::getInstance()->addClassToCollection("ExplorationMapComponent", "void reactOnUserMarkerSet(func closure, sceneName, cellX, cellY, label)",
            "Called after the player has set or changed an own marker (local cell of the scene). E.g. for a puzzle whose answer is a cell on the map.");

        gameObjectClass.def("getExplorationMapComponent", (ExplorationMapComponent * (*)(GameObject*)) & getExplorationMapComponent);
        gameObjectClass.def("getExplorationMapComponentFromIndex", (ExplorationMapComponent * (*)(GameObject*, unsigned int)) & getExplorationMapComponentFromIndex);
        gameObjectClass.def("getExplorationMapComponentFromName", &getExplorationMapComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ExplorationMapComponent getExplorationMapComponentFromIndex(unsigned int occurrenceIndex)", "Gets the exploration map component by the given occurence index.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ExplorationMapComponent getExplorationMapComponent()", "Gets the exploration map component.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "ExplorationMapComponent getExplorationMapComponentFromName(String name)", "Gets the exploration map component.");

        gameObjectController.def("castExplorationMapComponent", &GameObjectController::cast<ExplorationMapComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "ExplorationMapComponent castExplorationMapComponent(ExplorationMapComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool ExplorationMapComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Only once per game object.
        return nullptr == makeStrongPtr<ExplorationMapComponent>(gameObject->getComponent<ExplorationMapComponent>());
    }

}; // namespace end
