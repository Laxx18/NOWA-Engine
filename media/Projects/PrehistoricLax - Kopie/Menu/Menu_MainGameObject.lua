module("Menu_MainGameObject", package.seeall);

-- Scene: Menu.scene

require("init");

Menu_MainGameObject = {}

mainGameObject = nil;

---------------------------------------------------------------------------------------------------
-- Player selection. Everything below is new, the rest of this script is as it was.
---------------------------------------------------------------------------------------------------
local playerWindow = nil;
local nameEdit = nil;
local playerList = nil;

-- The player who has been chosen. Nil as long as the name entry is shown.
local currentPlayer = nil;
-- The player the message box asks about.
local playerToDelete = nil;
-- The known player picked in the list, nil for a new name. Play takes this name and not the text of the edit box: with the edit
-- box the picked name ended up inside the text that was there before ("LaLaxx", "LLaLaxxaLaxx") and every start added a new player.
local pickedPlayer = nil;

local clickSound = nil;

-- The edit box is a MyGUITextComponent with ReadOnly = false. Both are the only places that know it.
local function getEnteredText()
    return nameEdit:getCaption();
end

local function setEnteredText(text)
    nameEdit:setCaption(text);
end

-- A known player from the list: his name is shown and can not be typed over, Play takes exactly this name. Nil: the edit box is free
-- for a new name (first entry '< New player >', or the virtual keyboard).
local function pickPlayer(playerName)
    pickedPlayer = playerName;
    if (nil ~= playerName) then
        setEnteredText(playerName);
        nameEdit:setReadOnly(true);
    else
        setEnteredText("");
        nameEdit:setReadOnly(false);
    end
end

-- The result of the message box comes in as the second argument of the result function. Is
-- MessageBoxStyle not bound to Lua, nothing is deleted: better a click too little than a lost player.
local function isYes(result)
    if (nil ~= MessageBoxStyle) then
        return result == MessageBoxStyle.Yes;
    end

    log("[Menu] MessageBoxStyle is not bound to Lua - the message box counts as NOT confirmed.");
    return false;
end

-- The first entry of the player list is no player: it empties the name entry, so a new name can be typed in (or with the gamepad, the
-- virtual keyboard opens). Without it a known player had to be chosen and his name deleted letter by letter.
local NEW_PLAYER_INDEX = 0;

local function fillPlayerList()
    local players = readPlayers();
    table.sort(players, function(a, b) return string.lower(a) < string.lower(b); end);

    pickPlayer(nil);
    playerList:setItemCount(0);
    playerList:addItem(tr("< New player >"));
    for i = 1, #players do
        playerList:addItem(players[i]);
    end
end

-- The menu points slide in only now. In the scene the controllers of New, Load, Configuration, Credits and Exit are
-- NOT activated, this does it. The controller of Continue stays as it was: Continue is only for a game that is
-- running and was paused.
-- A game is running (paused) when the menu was pushed over the GameState or over the PrehistoryState (the intro, Escape there
-- opens the menu too). Only checking the GameState asked "Who is playing?" again when the menu was opened in the intro.
local function isGameRunning()
    return true == AppStateManager:hasAppStateStarted("GameState") or true == AppStateManager:hasAppStateStarted("PrehistoryState");
end

-- Continue for a player with a save game (no game running): his newest save game, nil else. Continue in a paused game goes on with it.
local continueSaveName = nil;
-- Where Continue stands. With 'Start (Hard)' at its usual place it moves up above it.
local continueY = 0.2;
local CONTINUE_Y_ABOVE_HARD = 0.08;

-- Continue with the newest save game of the chosen player, exactly like loading it in the load menu.
local function continueSaveGame()
    local gameProgressModule = AppStateManager:getGameProgressModule2("GameState") or AppStateManager:getGameProgressModule();
    if (nil ~= gameProgressModule) then
        gameProgressModule:clearGlobalValues();
    end

    Session.isRespawning = true;
    Core:setCurrentSaveGameName(continueSaveName);
    -- Reads the save game already here, so the GameState starts directly in the scene of the save point, see init.lua.
    prepareGameStart();
    AppStateManager:popAllAndPushAppState("GameState");
end

local function showMenu()
    playerWindow:setActivated(false);

    local controllerNames = { "NewController", "LoadController", "ConfigurationController", "CreditsController", "ExitController" };
    for i = 1, #controllerNames do
        mainGameObject:getMyGUIPositionControllerComponentFromName(controllerNames[i]):setActivated(true);
    end

    -- Finished the game once: HARD is unlocked. Then 'Start (Hard)' slides in at the place of Continue and the label on the left
    -- says what has been unlocked. Not in a paused game, there Continue is at that place. See isHardUnlocked in init.lua.
    local gameIsRunning = isGameRunning();
    if (false == gameIsRunning and true == isHardUnlocked(currentPlayer)) then
        mainGameObject:getMyGUIButtonComponentFromName("HardButton"):setActivated(true);
        mainGameObject:getMyGUIPositionControllerComponentFromName("HardController"):setActivated(true);

        local hardInfoLabel = mainGameObject:getMyGUITextComponentFromName("HardInfoLabel");
        hardInfoLabel:setCaption("You have finished the game!\n\nHARD is unlocked:\nstronger enemies\nthat hit harder.");
        hardInfoLabel:setActivated(true);
    end

    -- A player with a save game: Start begins from the front (intro), Continue takes his newest save game.
    continueSaveName = nil;
    continueY = 0.2;
    if (false == gameIsRunning and nil ~= currentPlayer) then
        continueSaveName = getLatestSaveName(currentPlayer);
    end

    if (nil ~= continueSaveName) then
        if (true == isHardUnlocked(currentPlayer)) then
            continueY = CONTINUE_Y_ABOVE_HARD;
        end
        local continueButton = mainGameObject:getMyGUIButtonComponentFromName("ContinueButton");
        local continueController = mainGameObject:getMyGUIPositionControllerComponentFromName("ContinueController");
        continueController:setActivated(false);
        continueButton:setRealPosition(Vector2(1, continueY));
        continueController:setCoordinate(Vector4(0.4, continueY, 0, 0));
        continueButton:setActivated(true);
        continueController:setActivated(true);
        log("[Menu] Continue with the newest save game of '" .. currentPlayer .. "': " .. continueSaveName);
    end
end

-- The game starts with its own, empty global values. Without this a second game in the same session would think
-- the first one is still running. What is started is handed over in the Core: the name of the player alone
-- means his newest save game, or a new run if he has none, see splitStartName in init.lua.
local function startGame(startName, stateName)
    -- Always the module of the GameState: a new player starts in the PrehistoryState, but the GameState takes over afterwards.
    -- Without a GameState (e.g. the first start of the application) its module does not exist yet, then the one of the menu clears:
    -- the global values are the same for all app states.
    local gameProgressModule = AppStateManager:getGameProgressModule2("GameState") or AppStateManager:getGameProgressModule();
    if (nil ~= gameProgressModule) then
        gameProgressModule:clearGlobalValues();
    end

    -- New and Start (Hard) are always a new run: the start values are set right now, the AttributesComponent in global.scene never counts.
    -- loadGameOnStart does the same again in the first scene, see init.lua.
    applyPlayerStartValues();

    -- A game that is still running below the menu is left now. Its disconnect must not push its attributes into the
    -- cleared global values, see disconnect in MainGameObject.lua and PrehistoricLax.lua. The connect of the new
    -- game sets it back to false.
    Session.isRespawning = true;

    Core:setCurrentSaveGameName(startName or DEFAULT_PLAYER_NAME);
    AppStateManager:popAllAndPushAppState(stateName);
end

-- Called by the message box, its ResultEventName in the scene is "onDeletePlayerResult". Asks whether a player shall be deleted.
Menu_MainGameObject["onDeletePlayerResult"] = function(messageBox, result)
    if (nil ~= playerToDelete and true == isYes(result)) then
        deletePlayer(playerToDelete);
        if (Session.chosenPlayer == playerToDelete) then
            Session.chosenPlayer = nil;
        end
        fillPlayerList();
    end

    playerToDelete = nil;
end

local function setupPlayerSelection(gameIsRunning)
    currentPlayer = nil;
    playerToDelete = nil;
    pickedPlayer = nil;

    playerWindow = mainGameObject:getMyGUIWindowComponentFromName("PlayerWindow");
    nameEdit = mainGameObject:getMyGUITextComponentFromName("PlayerNameEdit");
    playerList = mainGameObject:getMyGUIListBoxComponentFromName("PlayerList");

    -- Picking a player from the list puts his name into the edit box. The first entry empties it for a new player.
    playerList:reactOnSelected(function(index)
        local selectedIndex = playerList:getSelectedIndex();
        if (NEW_PLAYER_INDEX == selectedIndex) then
            pickPlayer(nil);
        elseif (selectedIndex ~= -1) then
            pickPlayer(playerList:getItemText(selectedIndex));
        end
    end);

    -- The virtual keyboard (gamepad / Steam Deck). The pad focus clicks the ABC button like any other button.
    local keyboard = mainGameObject:getVirtualKeyboardComponent();

    local function confirmPlayer()
        local storedName = nil;
        if (nil ~= pickedPlayer) then
            -- Picked in the list: exactly this player, the edit box does not count.
            storedName = findPlayer(pickedPlayer) or addPlayer(pickedPlayer);
            log("[Menu] Player picked in the list: '" .. storedName .. "'");
        else
            local playerName = cleanPlayerName(getEnteredText());
            if ("" == playerName) then
                do return end;
            end

            -- A known name is a returning player, an unknown one a new player.
            storedName = findPlayer(playerName);
            if (nil == storedName) then
                storedName = addPlayer(playerName);
                log("[Menu] New player: '" .. storedName .. "'");
            end
        end

        currentPlayer = storedName;
        -- Remembered for the whole run of the application, see setupPlayerSelection.
        Session.chosenPlayer = storedName;

        -- The load menu and the game read from the Core who is playing.
        Core:setCurrentSaveGameName(storedName);

        showMenu();
        
    end

    mainGameObject:getMyGUIButtonComponentFromName("PlayerPlayButton"):reactOnMouseButtonClick(function()
        confirmPlayer();
    end);
    
    -- Pad A / Enter / double click. The first entry opens the virtual keyboard for the new name.
    -- A known player: with the mouse (double click) he starts at once. With the gamepad he is only picked and the focus goes on to the
    -- Play button, so the player can start him with A or go on to Delete. Else a player could never be deleted with the gamepad.
    -- The pad focus takes its targets in the order of the components, the Play button comes right after the list.
    playerList:reactOnAccept(function(index)
        local selectedIndex = playerList:getSelectedIndex();
        if (NEW_PLAYER_INDEX == selectedIndex) then
            pickPlayer(nil);
            keyboard:open();
        elseif (selectedIndex ~= -1) then
            pickPlayer(playerList:getItemText(selectedIndex));
            if (true == Core:isMouseInUse()) then
                confirmPlayer();
            else
                mainGameObject:getMyGUIPadFocusComponent():focusNext();
            end
        end
    end);

    keyboard:setTargetId(tostring(nameEdit:getId()));
    keyboard:setMaxLength(PLAYER_NAME_MAX_LENGTH);

    -- No spaces in a player name: a typed space is removed again at once. setText fires this callback once more,
    -- but then without a space, so it ends there.
    keyboard:reactOnTextChanged(function(text)
        if (nil ~= string.find(text, "%s")) then
            keyboard:setText((string.gsub(text, "%s", "")));
        end
    end);

    -- OK on the keyboard: the typed text is already in the edit box, so go on like a click on Play. Cancel
    -- restores the old text by itself.
    keyboard:reactOnClosed(function(accepted, text)
        if (true == accepted) then
            confirmPlayer();
        end
    end);

    -- The virtual keyboard always types a new name: a picked player is let go, the edit box starts empty.
    mainGameObject:getMyGUIButtonComponentFromName("PlayerKeyboardButton"):reactOnMouseButtonClick(function()
        pickPlayer(nil);
        keyboard:open();
    end);

    mainGameObject:getMyGUIButtonComponentFromName("PlayerDeleteButton"):reactOnMouseButtonClick(function()
        local storedName = nil;
        if (nil ~= pickedPlayer) then
            storedName = findPlayer(pickedPlayer);
        else
            storedName = findPlayer(cleanPlayerName(getEnteredText()));
        end
        if (nil == storedName) then
            do return end;
        end
        
        playerToDelete = storedName;

        local messageBox = mainGameObject:getMyGUIMessageBoxComponent();
        messageBox:setTitle("Delete player");
        messageBox:setStylesCount(2);
        messageBox:setStyle(0, "Yes");
        messageBox:setStyle(1, "No");
        -- Translated here as a whole, with {name} as place holder for the name of the player
        local message = tr("Delete the player '{name}' and ALL of his save games?\nThis can not be undone.");
        message = string.gsub(message, "{name}", function() return storedName; end);
        messageBox:setMessage(message);
        messageBox:setActivated(true);
    end);

    -- "Who is playing?" is asked only ONCE per start of the application. The chosen player is kept in the Core (C++, survives every
    -- app state and scene change), so the Core is the flag: when the menu comes back (from the configuration, the load menu, a game
    -- that was left), the player is known and no name entry is shown again. The Core is empty only right after the application started.
    local startName = Core:getCurrentSaveGameName();
    local chosenPlayer = nil;
    if (nil ~= startName and "" ~= startName) then
        chosenPlayer = findPlayer((splitStartName(startName)));
    end

    -- The safest flag of all: Session lives in the Lua state, which exists as long as the application runs (init.lua keeps the table when it
    -- runs again at a scene start). Once a player has been chosen, "Who is playing?" never comes again - no matter what the Core holds, whether
    -- the players file can be read or which app state is running.
    if (nil == chosenPlayer and nil ~= Session.chosenPlayer) then
        chosenPlayer = Session.chosenPlayer;
    end

    log("[Menu] Who is playing? startName: '" .. tostring(startName) .. "' chosenPlayer: '" .. tostring(chosenPlayer) .. "' Session.chosenPlayer: '" ..
        tostring(Session.chosenPlayer) .. "' gameIsRunning: " .. tostring(gameIsRunning));

    if (true == gameIsRunning or nil ~= chosenPlayer) then
        -- A game that was only paused or a player that has been chosen before: the player is known, no name entry. The Core still holds
        -- what was handed over when the game was started.
        if (nil ~= startName and "" ~= startName) then
            currentPlayer = chosenPlayer or splitStartName(startName);
        else
            currentPlayer = chosenPlayer;
        end

        if (nil ~= currentPlayer) then
            Session.chosenPlayer = currentPlayer;
            -- The load menu reads the player from the Core, which still holds the full save game name.
            Core:setCurrentSaveGameName(currentPlayer);
        end

        showMenu();
        do return end;
    end

    -- Only now the name entry is shown. In the scene the PlayerWindow is NOT activated: the window is in the layer Popup, above the
    -- black fade screen (layer Back). Activated in the scene it was visible while the menu scene was loaded, also when the menu was
    -- opened in a running game, until connect hid it again.
    playerWindow:setActivated(true);
    fillPlayerList();
end


Menu_MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);

    PointerManager:showMouse(true);
    OgreALModule:setContinue(true);
    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);
    
    clickSound = mainGameObject:getSimpleSoundComponentFromName("Click");
    
    local leftController = mainGameObject:getMyGUIPositionControllerComponentFromName("LeftController");
    local rightController = mainGameObject:getMyGUIPositionControllerComponentFromName("RightController");

    -- The gamepad snaps the mouse from one button directly onto the next one. MyGUI then reports the enter of the new button
    -- BEFORE the leave of the old one. So a controller is only stopped, if it moves the own button.
    local function onMenuButtonEnter(button, coordinateY)
        local buttonId = button:getId();

        -- This button was just moving back: stop that, it moves forward now.
        if (rightController:getSourceId() == buttonId) then
            rightController:setActivated(false);
        end

        leftController:setActivated(false);
        leftController:setSourceId(buttonId);
        leftController:setCoordinate(Vector4(0.37, coordinateY, 0, 0));
        leftController:setActivated(true);

        local clickSound = mainGameObject:getSimpleSoundComponent();
        if clickSound ~= nil then
            clickSound:setActivated(true);
        end
    end

    local function onMenuButtonLeave(button, coordinateY)
        local buttonId = button:getId();

        -- With the gamepad the enter of the next button came first: the left controller belongs to that one already and keeps running.
        local leftBelongsToThisButton = (leftController:getSourceId() == buttonId);
        if (true == leftBelongsToThisButton) then
            leftController:setActivated(false);
        end

        rightController:setActivated(false);
        rightController:setSourceId(buttonId);
        rightController:setCoordinate(Vector4(0.4, coordinateY, 0, 0));
        rightController:setActivated(true);

        -- Same for the sound: it belongs to the next button already.
        if (true == leftBelongsToThisButton) then
            local clickSound = mainGameObject:getSimpleSoundComponent();
            if clickSound ~= nil then
                clickSound:setActivated(false);
            end
        end
    end
    
    local continueButton = mainGameObject:getMyGUIButtonComponentFromName("ContinueButton");
    -- In a paused game Continue goes back to it, for a player with a save game (see showMenu) it loads his newest one.
    continueButton:reactOnMouseButtonClick(function() 
        leftController:setActivated(false);
        rightController:setSourceId(continueButton:getId());
        rightController:setCoordinate(Vector4(0.4, continueY, 0, 0));
        rightController:setActivated(true);
        if (false == isGameRunning() and nil ~= continueSaveName) then
            continueSaveGame();
        else
            AppStateManager:popAppState();
        end
    end);
    
    continueButton:reactOnMouseEnter(function() onMenuButtonEnter(continueButton, continueY); end);
    continueButton:reactOnMouseLeave(function() onMenuButtonLeave(continueButton, continueY); end);
    
    local newButton = mainGameObject:getMyGUIButtonComponentFromName("NewButton");
    newButton:reactOnMouseButtonClick(function() 
        -- Start is always a new run with the intro, also for a player with save games. A save game is only
        -- continued via Load. The suffix keeps loadGameOnStart from taking the newest save game, see splitStartName in init.lua.
        startGame(currentPlayer .. NEW_RUN_SUFFIX, "PrehistoryState");
    end);
    
    newButton:reactOnMouseEnter(function() 
        onMenuButtonEnter(newButton, 0.35); 
        clickSound:setActivated(true);
    end);
    
    newButton:reactOnMouseLeave(function()
        onMenuButtonLeave(newButton, 0.35);
    end);
    
    -- Only shown when HARD is unlocked, see showMenu. A fresh run on HARD, whatever the player has saved. See splitStartName in init.lua.
    local hardButton = mainGameObject:getMyGUIButtonComponentFromName("HardButton");
    hardButton:reactOnMouseButtonClick(function() 
        startGame(currentPlayer .. NEW_HARD_RUN_SUFFIX, "GameState");
    end);
    
    hardButton:reactOnMouseEnter(function()
        onMenuButtonEnter(hardButton, 0.2);
        clickSound:setActivated(true);
    end);
    hardButton:reactOnMouseLeave(function() onMenuButtonLeave(hardButton, 0.2); end);
    
    local loadButton = mainGameObject:getMyGUIButtonComponentFromName("LoadButton");
    loadButton:reactOnMouseButtonClick(function() 
        AppStateManager:pushAppState("LoadMenuState");
    end);
    
    loadButton:reactOnMouseEnter(function()
        onMenuButtonEnter(loadButton, 0.47);
        clickSound:setActivated(true);
    end);
    loadButton:reactOnMouseLeave(function() onMenuButtonLeave(loadButton, 0.47); end);
    
    local configurationButton = mainGameObject:getMyGUIButtonComponentFromName("ConfigurationButton");
    configurationButton:reactOnMouseButtonClick(function() 
        AppStateManager:pushAppState("ConfigurationState");
    end);
    
    configurationButton:reactOnMouseEnter(function()
        onMenuButtonEnter(configurationButton, 0.59);
        clickSound:setActivated(true);
    end);
    configurationButton:reactOnMouseLeave(function() onMenuButtonLeave(configurationButton, 0.59); end);
    
    -- The credits roll, see CreditsState.cpp. Pushed like the ConfigurationState, it goes back to the menu by itself.
    local creditsButton = mainGameObject:getMyGUIButtonComponentFromName("CreditsButton");
    creditsButton:reactOnMouseButtonClick(function() 
        AppStateManager:pushAppState("CreditsState");
    end);
    
    creditsButton:reactOnMouseEnter(function()
        onMenuButtonEnter(creditsButton, 0.71);
        clickSound:setActivated(true);
    end);
    creditsButton:reactOnMouseLeave(function() onMenuButtonLeave(creditsButton, 0.71); end);
    
    local exitButton = mainGameObject:getMyGUIButtonComponentFromName("ExitButton");
    exitButton:reactOnMouseButtonClick(function() 
        AppStateManager:exitGame();
    end);
    
    exitButton:reactOnMouseEnter(function() onMenuButtonEnter(exitButton, 0.83);
        clickSound:setActivated(true);
    end);
    exitButton:reactOnMouseLeave(function() onMenuButtonLeave(exitButton, 0.83); end);
    
    -- If game has already started and was just paused, continue
    local gameIsRunning = isGameRunning();
    if (gameIsRunning == true) then
        continueButton:setActivated(true);
    end
    
    -- Gamepad B: in a paused game it continues, like the Continue button. A shown message box is answered with 'No'
    -- by the pad focus component itself, this closure is not called then.
    mainGameObject:getMyGUIPadFocusComponent():reactOnBack(function()
        if (true == gameIsRunning) then
            leftController:setActivated(false);
            rightController:setSourceId(continueButton:getId());
            rightController:setCoordinate(Vector4(0.4, 0.2, 0, 0));
            rightController:setActivated(true);
            AppStateManager:popAppState();
        end
    end);

    -- Who is playing? Before the menu points slide in the player has to say so.
    setupPlayerSelection(gameIsRunning);
end

Menu_MainGameObject["disconnect"] = function()
    OgreALModule:setContinue(false);
    
    local leftController = mainGameObject:getMyGUIPositionControllerComponentFromName("LeftController");
    local rightController = mainGameObject:getMyGUIPositionControllerComponentFromName("RightController");
    leftController:setSourceId("0");
    rightController:setSourceId("0");
    leftController:setActivated(false);
    rightController:setActivated(false);
    
    AppStateManager:getCameraManager():setMoveCameraWeight(1);
    AppStateManager:getCameraManager():setRotateCameraWeight(1);

    mainGameObject:getMyGUIButtonComponentFromName("ContinueButton"):setActivated(false);
    mainGameObject:getMyGUIButtonComponentFromName("HardButton"):setActivated(false);
    mainGameObject:getMyGUITextComponentFromName("HardInfoLabel"):setActivated(false);
    
    AppStateManager:getGameObjectController():undoAll();
end
