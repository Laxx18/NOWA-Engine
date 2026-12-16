module("MinervaShip", package.seeall);
-- Scene: Scene1 (PlanetTerra)

require("init");

---------------------------------------------------------------------------------------------------
-- Minerva corvette on the planet Eri: cargo ramp and doors are opened with verbs (point and click).
--
-- When the character stands in front of the ramp or a door (a point of interest), the verb HUD appears in the middle of the screen:
-- the buttons Push, Pull, Use, Look, Talk, Read and a text line above them. A mouse click on a verb does what fits:
--   ramp: Pull opens it, Push closes it again.
--   door: Push opens it (sliding), Push again closes it. A door also closes by itself once the character is far enough away.
-- Every other verb gets an answer in the text line and nothing happens (see POI_TEXTS).
--
-- Game object: Minerva_Corridor (TagName Minerva; static, PhysicsArtifactComponent + PlanetSurfaceComponent + this script).
-- The verb HUD widgets sit on Universum_0 (MyGUIButtonComponents Verb<Verb>Button, MyGUITextComponent VerbHudText; layer Popup, top level).
-- All parts (corridor, door leaves, ramp, pistons, glass door) carry the TagName Minerva: they are the ship parts the UniversumComponent
-- hangs under the flying hull (setShipParts in MinervaFlight.lua). Door leaves and ramp parts are therefore found by their game object id.
-- Way in: ramp (Pull) -> airlock -> cargo door (Push) -> cargo bay -> glass door on the right (Push) -> stairs up -> blast door (Push) -> corridor.
-- All poses are computed from the pose of Minerva_Corridor (its origin is the ship origin), so it does not matter where the
-- UniversumComponent puts the ship (PlanetSurfaceComponent, ground fit).
-- Door leaves, the ramp and its pistons are PhysicsActiveKinematicComponent bodies (pistons not collidable): they are only written while
-- they move (or once after the ship was moved). Attention: never move a part without physics with setAttributePosition/Orientation while
-- it animates: each call waits for the render thread (~10 ms), four per frame made the whole simulation crawl while the ramp moved.
--
-- The UniversumComponent deactivates this script together with the ship while Eri is not paused (hideSurfaceObjects).
-- While the ship flies near a planet (MinervaFlight.lua), the UniversumComponent hangs the parts (TagName Minerva) under the hull with
-- their physics off and puts them back as placed in the scene (ramp closed) when it releases them.
---------------------------------------------------------------------------------------------------

MinervaShip = {}

-- The character game object (Player) and the game object with the verb HUD widgets (Universum_0).
local CHARACTER_GO_ID = "1959649159";
local UNIVERSUM_GO_ID = "1061997306";

-- Metres per second of a door leaf.
local DOOR_SPEED = 1.6;
-- Seconds the ramp needs to open or close.
local RAMP_DURATION = 2.5;
-- An open door closes by itself when the character is this many times its reach away.
local DOOR_AUTO_CLOSE_FACTOR = 2.5;
-- Seconds an answer stays in the text line of the verb HUD.
local ANSWER_TIME = 2.5;

-- The verb HUD, all sizes relative to the screen (0..1). The buttons are Verb<Verb>Button on Universum_0.
local VERB_HUD =
{
    layout = { { "Push", "Pull", "Use" }, { "Look", "Talk", "Read" } },
    buttonWidth = 0.1,
    buttonHeight = 0.06,
    buttonSpacing = 0.01,
    -- Middle of the button grid on the screen.
    centerX = 0.5,
    centerY = 0.62,
    -- Text line above the buttons.
    textWidth = 0.5,
    textHeight = 0.05
};

-- Pose of every door leaf in the ship (Ogre axes, ship origin, door closed) and its local opening move (from Minerva_Parts.json).
-- reach: horizontal distance from the door in metres within which the door is a point of interest.
-- Optional: id = found by game object id instead of TagName, poiPosition = point of interest when the pivot is not in the door opening,
-- title = text in the verb HUD (default "Door").
local DOOR_DATA =
{
    { name = "Minerva_BlastDoor", id = "1201368147", localPosition = Vector3(0, 0.75, 0.5), localOrientation = Quaternion(0.00000, -0.00000, -1.00000, 0.00000), openMove = Vector3(2.2129, 0, 0), reach = 2.5 },
    { name = "Minerva_CargoDoor", id = "4031807822", localPosition = Vector3(0, -3.15, -1.2), localOrientation = Quaternion(1.00000, 0.00000, 0.00000, -0.00000), openMove = Vector3(-3.65, 0, 0), reach = 2.5 },
    { name = "Minerva_Door_Bathroom_L", id = "2619443417", localPosition = Vector3(1.5, 0.75, -4.25), localOrientation = Quaternion(0.70711, 0.00000, 0.70711, -0.00000), openMove = Vector3(0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Bathroom_R", id = "1532722745", localPosition = Vector3(1.5, 0.75, -4.25), localOrientation = Quaternion(0.70711, 0.00000, 0.70711, -0.00000), openMove = Vector3(-0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Bridge_L", id = "2141404123", localPosition = Vector3(0, 0.75, 8.25), localOrientation = Quaternion(1.00000, 0.00000, 0.00000, -0.00000), openMove = Vector3(1.0121, 0, 0), reach = 2.2 },
    { name = "Minerva_Door_Bridge_R", id = "2745350731", localPosition = Vector3(0, 0.75, 8.25), localOrientation = Quaternion(1.00000, 0.00000, 0.00000, -0.00000), openMove = Vector3(-1.8747, 0, 0), reach = 2.2 },
    { name = "Minerva_Door_Captain_L", id = "3878424269", localPosition = Vector3(6.5, 0.75, 1.75), localOrientation = Quaternion(0.00000, -0.00000, -1.00000, 0.00000), openMove = Vector3(0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Captain_R", id = "64379096", localPosition = Vector3(6.5, 0.75, 1.75), localOrientation = Quaternion(0.00000, -0.00000, -1.00000, 0.00000), openMove = Vector3(-0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Crew_L", id = "2363188012", localPosition = Vector3(-1.5, 0.75, -1.25), localOrientation = Quaternion(0.70711, 0.00000, -0.70711, -0.00000), openMove = Vector3(0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Crew_R", id = "3742082251", localPosition = Vector3(-1.5, 0.75, -1.25), localOrientation = Quaternion(0.70711, 0.00000, -0.70711, -0.00000), openMove = Vector3(-0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Engineering_L", id = "1494637296", localPosition = Vector3(0, 0.75, -8.75), localOrientation = Quaternion(0.00000, 0.00000, 1.00000, -0.00000), openMove = Vector3(0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Engineering_R", id = "1798001521", localPosition = Vector3(0, 0.75, -8.75), localOrientation = Quaternion(0.00000, 0.00000, 1.00000, -0.00000), openMove = Vector3(-0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Medbay_L", id = "1597972633", localPosition = Vector3(2, 0.75, -7.25), localOrientation = Quaternion(0.70711, 0.00000, 0.70711, -0.00000), openMove = Vector3(0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Medbay_R", id = "2394617733", localPosition = Vector3(2, 0.75, -7.25), localOrientation = Quaternion(0.70711, 0.00000, 0.70711, -0.00000), openMove = Vector3(-0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Storage_L", id = "921440508", localPosition = Vector3(-2, 0.75, -7.25), localOrientation = Quaternion(0.70711, 0.00000, -0.70710, -0.00000), openMove = Vector3(0.7, 0, 0), reach = 1.8 },
    { name = "Minerva_Door_Storage_R", id = "3348659048", localPosition = Vector3(-2, 0.75, -7.25), localOrientation = Quaternion(0.70711, 0.00000, -0.70710, -0.00000), openMove = Vector3(-0.7, 0, 0), reach = 1.8 },
    -- Glass door between cargo bay and the stairs up to the main deck (x 2.2, z -4.3 .. -1.4 in the ship). It has no animation in the asset:
    -- it slides 2.8 m towards the nose into the wall beside the cargo door. Its pivot lies 1.3 m beside the pane, hence poiPosition.
    { name = "Minerva_GlassDoor", id = "657577105", title = "Glass door", localPosition = Vector3(0.8402, -2.8255, 0.374), localOrientation = Quaternion(1.00000, 0.00000, 0.00000, 0.00000), openMove = Vector3(0, 0, 2.8), poiPosition = Vector3(2.2, -3.1, -2.9), reach = 2.2 },
};

-- Height range (ship local, relative to the door pivot) in which the character counts as standing in front of a door.
local DOOR_MIN_HEIGHT = -1.5;
local DOOR_MAX_HEIGHT = 3.0;

-- Cargo ramp and its pistons (from Minerva_Parts.json): closed pose in the ship (as placed in Scene1.scene), opening move in the
-- part's own axes and opening rotation around its own local axis. Open pose = closed pose * rotation(openAngle * t), moved by
-- closedOrientation * openMove * t.
local RAMP_PARTS =
{
    { id = "777745602", name = "Minerva_Ramp", localPosition = Vector3(0, -3.2234, 1.6721), localOrientation = Quaternion(0.99540, -0.09585, 0.00000, 0.00000), openMove = Vector3(0, 0, 0), openAngle = 31.0, openAxis = Vector3(1, 0, 0) },
    { id = "3097149117", name = "Minerva_Ramp_PistinInner", localPosition = Vector3(-2.3475, -1.5939, 7.3956), localOrientation = Quaternion(0.98697, 0.16090, 0.00000, 0.00000), openMove = Vector3(0, -3.009, 1.0307), openAngle = 38.64, openAxis = Vector3(1, 0, 0) },
    { id = "434401481", name = "Minerva_Ramp_PistonOuter", localPosition = Vector3(-2.3475, -0.7257, 4.8034), localOrientation = Quaternion(0.98697, 0.16090, 0.00000, 0.00000), openMove = Vector3(0, 0, 0), openAngle = 38.64, openAxis = Vector3(1, 0, 0) },
};

-- The ramp as point of interest: a point in front of the hinge, from the ground outside up into the airlock.
local RAMP_POI_POSITION = Vector3(0, -3.2, 4.5);
local RAMP_POI_REACH = 4.5;
local RAMP_MIN_HEIGHT = -4.5;
local RAMP_MAX_HEIGHT = 1.5;

-- Title in the text line and the answers of the verbs that do nothing. A verb that opens or closes something is handled in
-- performVerb, the texts here are only for the rest.
local POI_TEXTS =
{
    Ramp =
    {
        title = "Cargo ramp",
        Look = "The cargo ramp of the Minerva.",
        Use = "There is no button. Maybe I can pull it open.",
        Talk = "Hello ship, open up! ... Nothing.",
        Read = "MINERVA - Cargo ramp. Keep clear.",
        alreadyOpen = "The ramp is already open.",
        alreadyClosed = "The ramp is already closed."
    },
    Door =
    {
        title = "Door",
        Look = "A sliding door.",
        Pull = "It is a sliding door. Pushing works better.",
        Use = "I just have to push it.",
        Talk = "Doors do not talk. Not this one, at least.",
        Read = "Authorized personnel only.",
        moving = "It is moving already."
    }
};

local shipGo = nil;
local character = nil;
local universumComp = nil;
-- Door pairs: { key, title, leaves = { { data, go, physics, distance } }, openFactor, target, reach, localPosition }
local doorList = {};
-- { data, go, physics (only the ramp itself) }
local rampParts = {};
local rampOpenFactor = 0.0;
local rampTarget = 0.0;
-- Ship position of the last update. The UniversumComponent puts the ship (and every part, closed) somewhere else whenever Eri's orbit is
-- paused again, then everything counts as closed and is placed closed once.
local lastShipPosition = nil;

-- Verb HUD
local verbButtons = {};
local verbHudText = nil;
-- verbHudVisible: the HUD counts as shown (clicks count, text is updated). The widgets follow one per update (see updateVerbHudWidgets):
-- MyGUIComponent:setActivated waits for the render thread (~10 ms), all seven at once were a hitch of ~70 ms.
local verbHudVisible = false;
-- { component, shown }
local verbHudWidgets = {};
local verbHudCaption = nil;
-- { kind = "Ramp" or "Door", door = door pair (kind Door) }
local currentPoi = nil;
local answerText = "";
local answerTimer = 0.0;
-- A click handler is added again on every connect (MyGUIComponent::reactOnMouseButtonClick appends), so one click may arrive more than
-- once in the same frame: only the first one counts.
local frameCounter = 0;
local lastVerbFrame = -1;

local function getCharacter()
    if (nil == character) then
        character = AppStateManager:getGameObjectController():getGameObjectFromId(CHARACTER_GO_ID);
    end
    return character;
end

-- Door leaf pose in the world for the given opening factor (0 = closed, 1 = open).
local function getDoorWorldPosition(leaf, shipPosition, shipOrientation, openFactor)
    local data = leaf.data;
    local localMove = data.localOrientation * data.openMove;
    local localPosition = data.localPosition + localMove * openFactor;
    return shipPosition + shipOrientation * localPosition;
end

local function placeDoor(door, shipPosition, shipOrientation)
    for index, leaf in ipairs(door.leaves) do
        leaf.physics:setPosition(getDoorWorldPosition(leaf, shipPosition, shipOrientation, door.openFactor));
    end
end

-- Ramp part pose in the world for the given opening factor (0 = closed, 1 = open).
local function placeRampPart(part, shipPosition, shipOrientation, openFactor)
    local data = part.data;
    local localOrientation = data.localOrientation * Quaternion(Degree(data.openAngle * openFactor), data.openAxis);
    local localPosition = data.localPosition + (data.localOrientation * data.openMove) * openFactor;
    local worldPosition = shipPosition + shipOrientation * localPosition;
    local worldOrientation = shipOrientation * localOrientation;
    -- Kinematic body: setPosition and setOrientation each write the full pose, the second one reads back what the first one wrote.
    part.physics:setPosition(worldPosition);
    part.physics:setOrientation(worldOrientation);
end

local function placeRamp(shipPosition, shipOrientation)
    for index, part in ipairs(rampParts) do
        placeRampPart(part, shipPosition, shipOrientation, rampOpenFactor);
    end
end

-- Normalised distance (0 = at the point, 1 = at the edge of its reach) of the character to a point of interest, nil if out of reach.
local function getPoiDistance(characterLocal, poiPosition, reach, minHeight, maxHeight)
    local dy = characterLocal.y - poiPosition.y;
    if (dy < minHeight or dy > maxHeight) then
        return nil;
    end
    local dx = characterLocal.x - poiPosition.x;
    local dz = characterLocal.z - poiPosition.z;
    local distance = math.sqrt(dx * dx + dz * dz);
    if (distance > reach) then
        return nil;
    end
    return distance / reach;
end

local function setVerbHudVisible(visible)
    if (verbHudVisible == visible) then
        do return end;
    end
    verbHudVisible = visible;
    if (true == visible) then
        -- The verbs are clicked with the mouse
        PointerManager:showMouse(true);
    end
end

-- Brings at most one widget per update to the wanted state (see verbHudWidgets). all = true: every widget now (disconnect).
local function updateVerbHudWidgets(all)
    for index, entry in ipairs(verbHudWidgets) do
        if (entry.shown ~= verbHudVisible) then
            entry.shown = verbHudVisible;
            entry.component:setActivated(verbHudVisible);
            if (true ~= all) then
                do return end;
            end
        end
    end
end

local function updateVerbHudText()
    if (nil == verbHudText) then
        do return end;
    end
    local caption = "";
    if (answerTimer > 0.0) then
        caption = answerText;
    elseif (nil ~= currentPoi) then
        caption = POI_TEXTS[currentPoi.kind].title;
        if ("Door" == currentPoi.kind) then
            caption = currentPoi.door.title;
        end
    end
    -- Compared with the last caption set here: getCaption would read the widget from the logic thread
    if (verbHudCaption ~= caption) then
        verbHudCaption = caption;
        verbHudText:setCaption(caption);
    end
end

local function answer(text)
    answerText = text;
    answerTimer = ANSWER_TIME;
    updateVerbHudText();
end

-- Does what the verb does at the current point of interest.
local function performVerb(verb)
    if (nil == currentPoi) then
        do return end;
    end
    local texts = POI_TEXTS[currentPoi.kind];

    if ("Ramp" == currentPoi.kind) then
        if ("Pull" == verb) then
            if (rampTarget >= 1.0) then
                answer(texts.alreadyOpen);
            else
                rampTarget = 1.0;
                answerTimer = 0.0;
                log("[MinervaShip] Ramp opens");
            end
            do return end;
        elseif ("Push" == verb) then
            if (rampTarget <= 0.0) then
                answer(texts.alreadyClosed);
            else
                rampTarget = 0.0;
                answerTimer = 0.0;
                log("[MinervaShip] Ramp closes");
            end
            do return end;
        end
    elseif ("Door" == currentPoi.kind) then
        local door = currentPoi.door;
        if ("Push" == verb) then
            if (door.target >= 1.0) then
                door.target = 0.0;
            else
                door.target = 1.0;
            end
            answerTimer = 0.0;
            log("[MinervaShip] Door " .. door.key .. " -> " .. tostring(door.target));
            do return end;
        end
    end

    local text = texts[verb];
    if (nil == text) then
        text = "That does not work.";
    end
    answer(text);
end

local function onVerbClicked(verb)
    if (nil == shipGo or false == verbHudVisible) then
        do return end;
    end
    if (lastVerbFrame == frameCounter) then
        do return end;
    end
    lastVerbFrame = frameCounter;
    performVerb(verb);
end

local function connectVerbHud()
    verbButtons = {};
    verbHudText = nil;
    verbHudWidgets = {};
    verbHudCaption = nil;
    verbHudVisible = false;

    local universumGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(UNIVERSUM_GO_ID);
    if (nil == universumGameObject) then
        log("[MinervaShip] Universum_0 not found, no verb HUD.");
        do return end;
    end

    local rows = #VERB_HUD.layout;
    local columns = #VERB_HUD.layout[1];
    local width = VERB_HUD.buttonWidth;
    local height = VERB_HUD.buttonHeight;
    local spacing = VERB_HUD.buttonSpacing;
    local left = VERB_HUD.centerX - (columns * width + (columns - 1) * spacing) * 0.5;
    local top = VERB_HUD.centerY - (rows * height + (rows - 1) * spacing) * 0.5;

    for row = 1, rows do
        for column = 1, columns do
            local verb = VERB_HUD.layout[row][column];
            local button = universumGameObject:getMyGUIButtonComponentFromName("Verb" .. verb .. "Button");
            if (nil == button) then
                log("[MinervaShip] Universum_0 has no MyGUIButtonComponent 'Verb" .. verb .. "Button'.");
            else
                button:setRealPosition(Vector2(left + (column - 1) * (width + spacing), top + (row - 1) * (height + spacing)));
                button:setRealSize(Vector2(width, height));
                button:reactOnMouseButtonClick(function(caption)
                    onVerbClicked(verb);
                end);
                verbButtons[verb] = button;
                table.insert(verbHudWidgets, { component = button, shown = false });
            end
        end
    end

    verbHudText = universumGameObject:getMyGUITextComponentFromName("VerbHudText");
    if (nil == verbHudText) then
        log("[MinervaShip] Universum_0 has no MyGUITextComponent 'VerbHudText'.");
    else
        verbHudText:setRealPosition(Vector2(VERB_HUD.centerX - VERB_HUD.textWidth * 0.5, top - VERB_HUD.textHeight - spacing));
        verbHudText:setRealSize(Vector2(VERB_HUD.textWidth, VERB_HUD.textHeight));
        table.insert(verbHudWidgets, 1, { component = verbHudText, shown = false });
    end

    -- Hidden until the character stands in front of something: the widgets are not activated in the scene, disconnect switches them off.
end

MinervaShip["connect"] = function(gameObject)
    shipGo = AppStateManager:getGameObjectController():castGameObject(gameObject);
    character = nil;
    doorList = {};
    rampParts = {};
    rampOpenFactor = 0.0;
    rampTarget = 0.0;
    lastShipPosition = nil;
    currentPoi = nil;
    answerTimer = 0.0;

    universumComp = nil;
    local universumGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(UNIVERSUM_GO_ID);
    if (nil ~= universumGameObject) then
        universumComp = universumGameObject:getUniversumComponent();
    end

    -- Doors: the two leaves of a door share one pose and become one point of interest
    local doorsByKey = {};
    local leafCount = 0;
    for index, data in ipairs(DOOR_DATA) do
        -- Found by its game object id (all ship parts share the TagName Minerva). Without an id by its TagName (= the door name from
        -- Minerva.group), not by its game object name: placing a group renames game objects whose name is already taken.
        local doorGo = nil;
        if (nil ~= data.id) then
            doorGo = AppStateManager:getGameObjectController():getGameObjectFromId(data.id);
        else
            doorGo = AppStateManager:getGameObjectController():getGameObjectsFromTagName(data.name)[0];
        end
        if (nil == doorGo) then
            log("[MinervaShip] Door not found: " .. data.name);
        else
            local physics = doorGo:getPhysicsActiveKinematicComponent();
            if (nil == physics) then
                log("[MinervaShip] Door has no PhysicsActiveKinematicComponent: " .. data.name);
            else
                local key = string.gsub(data.name, "_[LR]$", "");
                local door = doorsByKey[key];
                if (nil == door) then
                    local poiPosition = data.poiPosition;
                    if (nil == poiPosition) then
                        poiPosition = data.localPosition;
                    end
                    local title = data.title;
                    if (nil == title) then
                        title = POI_TEXTS.Door.title;
                    end
                    door = { key = key, title = title, leaves = {}, openFactor = 0.0, target = 0.0, reach = data.reach, localPosition = poiPosition, maxDistance = 0.0 };
                    doorsByKey[key] = door;
                    table.insert(doorList, door);
                end
                local distance = data.openMove:length();
                if (distance > door.maxDistance) then
                    door.maxDistance = distance;
                end
                table.insert(door.leaves, { data = data, go = doorGo, physics = physics });
                leafCount = leafCount + 1;
            end
        end
    end

    -- Ramp and pistons: found by id, their TagName is Minerva like all ship parts
    for index, data in ipairs(RAMP_PARTS) do
        local partGo = AppStateManager:getGameObjectController():getGameObjectFromId(data.id);
        if (nil == partGo) then
            log("[MinervaShip] Ramp part not found: " .. data.name .. " (id " .. data.id .. ")");
        else
            local physics = partGo:getPhysicsActiveKinematicComponent();
            if (nil == physics) then
                log("[MinervaShip] Ramp part has no PhysicsActiveKinematicComponent, it does not move: " .. data.name);
            else
                table.insert(rampParts, { data = data, go = partGo, physics = physics });
            end
        end
    end

    connectVerbHud();
    log("[MinervaShip] Doors: " .. #doorList .. " (" .. leafCount .. " leaves), ramp parts: " .. #rampParts);
end

MinervaShip["disconnect"] = function()
    setVerbHudVisible(false);
    updateVerbHudWidgets(true);
    verbHudWidgets = {};
    verbButtons = {};
    verbHudText = nil;
    doorList = {};
    rampParts = {};
    character = nil;
    shipGo = nil;
    lastShipPosition = nil;
    universumComp = nil;
    currentPoi = nil;
end

MinervaShip["update"] = function(dt)
    frameCounter = frameCounter + 1;

    if (nil == shipGo) then
        do return end;
    end

    -- Parts hang under the flying hull: bodies are off, the release puts them back closed
    if (nil ~= universumComp and true == universumComp:areShipPartsAttached()) then
        for index, door in ipairs(doorList) do
            door.openFactor = 0.0;
            door.target = 0.0;
        end
        rampOpenFactor = 0.0;
        rampTarget = 0.0;
        lastShipPosition = nil;
        currentPoi = nil;
        setVerbHudVisible(false);
        updateVerbHudWidgets(false);
        do return end;
    end

    local shipPosition = shipGo:getPosition();
    local shipOrientation = shipGo:getOrientation();

    -- First update or the ship was moved: everything closed and placed once
    if (nil == lastShipPosition or (shipPosition - lastShipPosition):length() > 0.01) then
        for index, door in ipairs(doorList) do
            door.openFactor = 0.0;
            door.target = 0.0;
            placeDoor(door, shipPosition, shipOrientation);
        end
        rampOpenFactor = 0.0;
        rampTarget = 0.0;
        placeRamp(shipPosition, shipOrientation);
    end
    lastShipPosition = shipPosition;

    -- Where the character stands in the ship. Not while it is hidden (flying the fighter).
    local thePlayer = getCharacter();
    local characterLocal = nil;
    if (nil ~= thePlayer and true == thePlayer:isVisible()) then
        characterLocal = shipOrientation:inverse() * (thePlayer:getPosition() - shipPosition);
    end

    -- Nearest point of interest
    local nearestPoi = nil;
    local nearestDistance = 2.0;
    if (nil ~= characterLocal) then
        if (#rampParts > 0) then
            local distance = getPoiDistance(characterLocal, RAMP_POI_POSITION, RAMP_POI_REACH, RAMP_MIN_HEIGHT, RAMP_MAX_HEIGHT);
            if (nil ~= distance and distance < nearestDistance) then
                nearestDistance = distance;
                nearestPoi = { kind = "Ramp" };
            end
        end
        for index, door in ipairs(doorList) do
            local distance = getPoiDistance(characterLocal, door.localPosition, door.reach, DOOR_MIN_HEIGHT, DOOR_MAX_HEIGHT);
            if (nil ~= distance and distance < nearestDistance) then
                nearestDistance = distance;
                nearestPoi = { kind = "Door", door = door };
            end
        end
    end

    local poiChanged = (nil == nearestPoi) ~= (nil == currentPoi);
    if (false == poiChanged and nil ~= nearestPoi) then
        poiChanged = nearestPoi.kind ~= currentPoi.kind or nearestPoi.door ~= currentPoi.door;
    end
    if (true == poiChanged) then
        currentPoi = nearestPoi;
        answerTimer = 0.0;
    end

    if (answerTimer > 0.0) then
        answerTimer = answerTimer - dt;
    end
    setVerbHudVisible(nil ~= currentPoi);
    if (true == verbHudVisible) then
        updateVerbHudText();
    end
    updateVerbHudWidgets(false);

    -- Doors: an open door closes by itself once the character is far away
    for index, door in ipairs(doorList) do
        if (door.target > 0.0) then
            local far = true;
            if (nil ~= characterLocal) then
                local dx = characterLocal.x - door.localPosition.x;
                local dz = characterLocal.z - door.localPosition.z;
                local autoCloseDistance = door.reach * DOOR_AUTO_CLOSE_FACTOR;
                far = (dx * dx + dz * dz) > (autoCloseDistance * autoCloseDistance);
            end
            if (true == far) then
                door.target = 0.0;
            end
        end

        if (door.openFactor ~= door.target and door.maxDistance > 0.001) then
            local step = DOOR_SPEED * dt / door.maxDistance;
            if (door.openFactor < door.target) then
                door.openFactor = math.min(door.target, door.openFactor + step);
            else
                door.openFactor = math.max(door.target, door.openFactor - step);
            end
            placeDoor(door, shipPosition, shipOrientation);
        end
    end

    -- Ramp
    if (rampOpenFactor ~= rampTarget and #rampParts > 0) then
        local step = dt / RAMP_DURATION;
        if (rampOpenFactor < rampTarget) then
            rampOpenFactor = math.min(rampTarget, rampOpenFactor + step);
        else
            rampOpenFactor = math.max(rampTarget, rampOpenFactor - step);
        end
        placeRamp(shipPosition, shipOrientation);
    end
end
