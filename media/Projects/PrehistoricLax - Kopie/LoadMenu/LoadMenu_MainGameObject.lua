module("LoadMenu_MainGameObject", package.seeall);

-- Scene: LoadMenu.scene

require("init");

LoadMenu_MainGameObject = {}

mainGameObject = nil;
listBox = nil;
loadButton = nil;
screenshotImage = nil;

-- The save game names in the order of the list, so the list can show a readable date.
local saveNames = {};

-- The menu has put the name of the player into the Core, see showMenu in the script of the menu.
local playerName = nil;

local GAME_STATE_NAME = "GameState";

-- "Max_2026-10-09_16-33-31" -> "09.10.2026  16:33"
local function formatSaveName(saveName)
    local y, mo, d, h, mi = string.match(saveName, "(%d%d%d%d)%-(%d%d)%-(%d%d)_(%d%d)%-(%d%d)%-%d%d$");
    if (nil == y) then
        return saveName;
    end
    return d .. "." .. mo .. "." .. y .. "  " .. h .. ":" .. mi;
end

-- The save game that is selected in the list, or nil. The list index is 0 based, -1 = nothing.
local function getSelectedSaveName()
    local index = listBox:getSelectedIndex();
    if (index < 0) then
        return nil;
    end
    return saveNames[index + 1];
end

-- The screenshot that was taken together with the save game. Without one the image box is hidden.
local function showScreenshot(saveName)
    local filePathName = getSavePath(saveName, SCREENSHOT_ENDING);

    local file = io.open(filePathName, "rb");
    if (nil == file) then
        screenshotImage:setActivated(false);
        do return end;
    end
    file:close();

    -- The FULL path: the save game folder is no resource location, the image box loads a path from disk directly.
    screenshotImage:setImageFileName(filePathName);
    screenshotImage:setActivated(true);
end

-- The save games of the player, the newest first. They are named "<Player>_<date>_<time>".
function loadListItems()
    listBox:setItemCount(0);
    saveNames = {};

    local names = readSaveIndex(playerName);
    for i = #names, 1, -1 do
        if (true == AppStateManager:getGameProgressModule():hasSaveGame(names[i])) then
            saveNames[#saveNames + 1] = names[i];
            -- Two lines: date and play time, then where the player was with his level and experience. An older
            -- save game without them only shows what it has.
            local label = formatSaveName(names[i]);
            local info = readSaveInfo(names[i]);
            if (nil ~= info.playTime) then
                label = label .. "     " .. tr("Time:") .. " " .. formatPlayTime(info.playTime);
            end

            local details = {};
            if (nil ~= info.scene and "" ~= info.scene) then
                details[#details + 1] = info.scene;
            end
            if (nil ~= info.level) then
                details[#details + 1] = tr("Lv") .. " " .. tostring(info.level);
            end
            if (nil ~= info.experience) then
                details[#details + 1] = "XP " .. tostring(info.experience);
            end
            if (#details > 0) then
                label = label .. "\n" .. table.concat(details, "   ");
            end
            listBox:addItem(label);
        end
    end
end

-- Loads the save game that is selected in the list. The game sees that it is exactly one and loads that one.
function loadSelectedSaveGame()
    local saveGameName = getSelectedSaveName();
    if (nil == saveGameName) then
        do return end;
    end

    -- The game starts with its own, empty global values.
    local gameProgressModule = AppStateManager:getGameProgressModule2(GAME_STATE_NAME);
    if (nil ~= gameProgressModule) then
        gameProgressModule:clearGlobalValues();
    end

    Core:setCurrentSaveGameName(saveGameName);
    -- Reads the save game already here, so the GameState starts directly in the scene of the save point, see init.lua.
    prepareGameStart();
    AppStateManager:popAllAndPushAppState(GAME_STATE_NAME);
end

function goBack()
    AppStateManager:popAppState();
end

LoadMenu_MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    -- Whatever the Core holds (player or full save game name), the player is the part in front.
    playerName = (splitStartName(Core:getCurrentSaveGameName() or DEFAULT_PLAYER_NAME));

    listBox = mainGameObject:getMyGUIListBoxComponent();
    screenshotImage = mainGameObject:getMyGUIImageBoxComponentFromName("ScreenshotImage");
    screenshotImage:setActivated(false);

    listBox:reactOnSelected(function(index)
        local saveName = getSelectedSaveName();
        if (nil ~= saveName) then
            loadButton:setEnabled(true);
            showScreenshot(saveName);
        end
    end);

    -- Confirm on a list entry (pad A / Enter / double click) loads it directly.
    listBox:reactOnAccept(function(index)
        loadSelectedSaveGame();
    end);

    loadButton = mainGameObject:getMyGUIButtonComponentFromName("LoadButton");
    loadButton:reactOnMouseButtonClick(function()
        loadSelectedSaveGame();
    end);

    local buttonComponent = gameObject:getMyGUIButtonComponent();
    buttonComponent:reactOnMouseButtonClick(function()
        goBack();
    end);

    -- Pad B (BackAction of the MyGUIPadFocusComponent) leaves the menu, no matter which widget has the focus.
    local padFocusComponent = mainGameObject:getMyGUIPadFocusComponent();
    if (nil ~= padFocusComponent) then
        padFocusComponent:reactOnBack(function()
            goBack();
        end);
    end

    loadListItems();
end

LoadMenu_MainGameObject["disconnect"] = function()
    loadButton:setEnabled(false);
end