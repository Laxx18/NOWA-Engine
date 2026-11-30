module("PlayerPiano", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- The playable piano (organ), see PIANO in init.lua
--
-- 'Use' in front of the piano (category PointOfInterest, TagName Piano) starts the PianoState of PrehistoricLax.lua. The player
-- stands still, left / right picks a key (it glows), A presses it: the key tilts down, its note sounds. B leaves the piano.
-- Mouse and touch (Steam Deck) tap a key directly, a tap away from the keys leaves the piano.
-- The last notes are compared with PIANO.solution ("F E E D", the riddle of the note "Feed the organ"). The right melody sets the
-- world flag PIANO.solvedFlag once and unlocks the shack next to the piano (Level27). The second melody PIANO.ducklings (Emma's song of
-- Level12) lets a lightning bolt appear in front of the piano, once.
--
-- The keys are game objects of their own (PianoKey_C ... PianoKey_B, PIANO.keys) without physics. In connect they are put in place
-- relative to the piano body (PIANO.bodyName), so only the body has to be moved in the editor.
--
-- Attention: this module cannot see the file scope locals of PrehistoricLax.lua. They are handed over in setup().
---------------------------------------------------------------------------------------------------

-- Handed over by setup().
local inputDeviceComponent = nil;
local cameraComponent = nil;
-- function(text) / function(lines): the player speaks, see say / sayLines in PrehistoricLax.lua.
local sayText = nil;
local sayTextLines = nil;
-- function(): F E E D was played the first time, see openShackDoor in PrehistoricLax.lua.
local onSolved = nil;
-- function(): Emma's song was played the first time, see showPianoBolt in PrehistoricLax.lua.
local onDucklings = nil;

local state =
{
    body = nil,
    -- { gameObject, note, black, restOrientation, datablock, restDiffuse, sound, pressTimer }
    keys = {},
    selected = 1,
    -- The last notes, newest at the end, as long as the longest melody (longestMelody).
    played = {},
    wasDown = {},
    mouseWasDown = false,
    -- true: the state has to be left (B or a tap away from the keys), read by PianoState in PrehistoricLax.lua.
    wantsExit = false
};

local function setKeyGlow(key, glow)
    if (nil == key.datablock) then
        do return end;
    end
    -- The own colour of the key is remembered the first time, so the tint can be taken back exactly.
    if (nil == key.restDiffuse) then
        key.restDiffuse = key.datablock:getDiffuseColor();
    end
    if (true == glow) then
        key.datablock:setDiffuseColor(PIANO.selectedDiffuse);
        key.datablock:setEmissiveColor(PIANO.selectedEmissive);
    else
        key.datablock:setDiffuseColor(key.restDiffuse);
        key.datablock:setEmissiveColor(Vector3(0, 0, 0));
    end
end

local function setKeyTilt(key, degrees)
    local node = key.gameObject:getSceneNode();
    node:setOrientation(key.restOrientation * Quaternion(Degree(degrees), Vector3(1, 0, 0)));
end

-- The keys sit on the piano body: PIANO.keys[i].offset is relative to the body, scaled and turned with it.
local function placeKeys()
    local bodyNode = state.body:getSceneNode();
    local bodyPosition = bodyNode:getPosition();
    local bodyOrientation = bodyNode:getOrientation();
    local bodyScale = bodyNode:getScale();

    for i = 1, #state.keys do
        local key = state.keys[i];
        local offset = PIANO.keys[i].offset;
        local scaledOffset = Vector3(offset.x * bodyScale.x, offset.y * bodyScale.y, offset.z * bodyScale.z);
        local node = key.gameObject:getSceneNode();
        node:setScale(bodyScale);
        node:setPosition(bodyPosition + bodyOrientation * scaledOffset);
        node:setOrientation(bodyOrientation);
        key.restOrientation = bodyOrientation;
    end
end

-- Called in connect of the player. A scene without a piano simply has none.
function setup(context)
    inputDeviceComponent = context.inputDevice;
    cameraComponent = context.cameraComponent;
    sayText = context.say;
    sayTextLines = context.sayLines;
    onSolved = context.solved;
    onDucklings = context.ducklings;

    state.body = nil;
    state.keys = {};
    state.selected = 1;
    state.played = {};
    state.wasDown = {};
    state.mouseWasDown = false;
    state.wantsExit = false;

    local controller = AppStateManager:getGameObjectController();
    local body = controller:getGameObjectFromName(PIANO.bodyName);
    if (nil == body) then
        do return end;
    end

    for i = 1, #PIANO.keys do
        local entry = PIANO.keys[i];
        local keyObject = controller:getGameObjectFromName(entry.name);
        if (nil == keyObject) then
            log("[Piano] Key not found: " .. entry.name .. ", the piano is not playable.");
            state.keys = {};
            do return end;
        end
        local key = {};
        key.gameObject = keyObject;
        key.note = entry.note;
        key.black = (true == entry.black);
        key.datablock = keyObject:getDatablockPbsComponent();
        key.sound = keyObject:getSimpleSoundComponent();
        key.pressTimer = 0;
        state.keys[#state.keys + 1] = key;
    end

    state.body = body;
    placeKeys();
    log("[Piano] Ready: " .. tostring(#state.keys) .. " keys.");
end

function reset()
    state.body = nil;
    state.keys = {};
    state.played = {};
end

function isPlayable()
    return nil ~= state.body and #state.keys > 0;
end

function wantsExit()
    return state.wantsExit;
end

-- The piano body (PIANO.bodyName), nil in a scene without the piano. PianoState turns the player towards it.
function getBody()
    return state.body;
end

local function selectKey(index)
    if (index < 1 or index > #state.keys) then
        do return end;
    end
    setKeyGlow(state.keys[state.selected], false);
    state.selected = index;
    setKeyGlow(state.keys[state.selected], true);
end

-- Left / right: the next WHITE key in that direction. The black keys only confused while playing (the riddle needs none of them),
-- so they are left out of the selection for now. To take them in again, use the commented line instead of the one above it.
local function stepKey(direction)
    local index = state.selected + direction;
    while (index >= 1 and index <= #state.keys) do
        if (true ~= state.keys[index].black) then
        -- if (true) then
            selectKey(index);
            do return end;
        end
        index = index + direction;
    end
end

-- As many notes as the longest melody are kept.
local function longestMelody()
    local length = #PIANO.solution;
    if (nil ~= PIANO.ducklings and #PIANO.ducklings.notes > length) then
        length = #PIANO.ducklings.notes;
    end
    return length;
end

-- true, if the last notes played are exactly these. Formerly an attempt was exactly as long as the solution and was thrown away
-- afterwards. With two melodies of different length the last notes are compared instead, so a melody counts whenever it is played.
local function endsWith(notes)
    local offset = #state.played - #notes;
    if (offset < 0) then
        return false;
    end
    for i = 1, #notes do
        if (state.played[offset + i] ~= notes[i]) then
            return false;
        end
    end
    return true;
end

local function playBodySound(name)
    if (nil == state.body) then
        do return end;
    end
    local sound = state.body:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        -- Off and on again, so it plays from the start.
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function checkSolution()
    local solution = PIANO.solution;
    if (true == endsWith(solution)) then
        -- Matched: the next notes start a new melody.
        state.played = {};

        log("[Piano] Melody matched, solved before: " .. tostring(isWorldFlagSet(PIANO.solvedFlag)));
        if (true == isWorldFlagSet(PIANO.solvedFlag)) then
            sayText(PIANO.solvedAgainLine);
            do return end;
        end

        log("[Piano] Solved: " .. table.concat(solution, " "));
        setWorldFlag(PIANO.solvedFlag);
        playPlayerMagic(true);
        sayTextLines(PIANO.solvedLines);
        if (nil ~= onSolved) then
            onSolved();
        end
        do return end;
    end

    local ducklings = PIANO.ducklings;
    if (nil == ducklings or false == endsWith(ducklings.notes)) then
        do return end;
    end
    state.played = {};

    log("[Piano] Ducklings matched, played before: " .. tostring(isWorldFlagSet(ducklings.flag)));
    if (true == isWorldFlagSet(ducklings.flag)) then
        sayText(ducklings.againLine);
        do return end;
    end

    setWorldFlag(ducklings.flag);
    -- Part of the mysteries of Level12, see LEVEL_MYSTERIES.
    updateLevelMysteries();
    playBodySound("Flash");
    if (nil ~= onDucklings) then
        onDucklings();
    end
    sayTextLines(ducklings.lines);
end

local function pressKey(index)
    local key = state.keys[index];
    if (nil == key) then
        do return end;
    end
    key.pressTimer = PIANO.pressTime + PIANO.releaseTime;
    setKeyTilt(key, PIANO.pressAngle);
    if (nil ~= key.sound) then
        -- Off and on again, so a key pressed twice plays from the start.
        key.sound:setActivated(false);
        key.sound:setActivated(true);
    end

    state.played[#state.played + 1] = key.note;
    while (#state.played > longestMelody()) do
        table.remove(state.played, 1);
    end
    -- Diagnosis: which key really counted, and the melody so far.
    log("[Piano] Key " .. tostring(index) .. " (" .. key.gameObject:getName() .. ") note: " .. tostring(key.note) .. ", played: " .. table.concat(state.played, " "));
    checkSolution();
end

-- Rising edge of a key, a key that is still down from before does nothing.
local function pressed(name, down)
    local result = (true == down and true ~= state.wasDown[name]);
    state.wasDown[name] = down;
    return result;
end

-- A tap / click: the point on the plane of the key fronts (the camera ray, see MathHelper), compared with the keys in the frame of the body.
local function keyIndexAtScreen(tapX, tapY)
    if (nil == cameraComponent) then
        return -1;
    end
    local camera = cameraComponent:getCamera();
    local bodyNode = state.body:getSceneNode();
    local referenceNode = state.keys[1].gameObject:getSceneNode();
    -- The plane through the fronts of the white keys (offset along -Z of the key, i.e. towards the camera).
    local hit = MathHelper:calibratedFromScreenSpaceToWorldSpace(referenceNode, camera, Vector2(tapX, tapY), -PIANO.whiteKeyLength * bodyNode:getScale().z);
    local localHit = bodyNode:getOrientation():inverse() * (hit - bodyNode:getPosition());
    local scale = bodyNode:getScale();
    localHit = Vector3(localHit.x / scale.x, localHit.y / scale.y, localHit.z / scale.z);

    if (localHit.y < PIANO.tapMinY or localHit.y > PIANO.tapMaxY) then
        return -1;
    end

    -- The black keys are out of the selection for now (see stepKey), a tap on one plays the white key below it.
    -- Black keys first: they lie on top, above the white ones.
    -- if (localHit.y > PIANO.keys[1].offset.y) then
    --     for i = 1, #PIANO.keys do
    --         local entry = PIANO.keys[i];
    --         if (true == entry.black and math.abs(localHit.x - entry.offset.x) <= PIANO.blackKeyWidth * 0.5) then
    --             return i;
    --         end
    --     end
    -- end
    for i = 1, #PIANO.keys do
        local entry = PIANO.keys[i];
        if (true ~= entry.black and math.abs(localHit.x - entry.offset.x) <= PIANO.whiteKeyWidth * 0.5) then
            return i;
        end
    end
    return -1;
end

-- Called by PianoState.enter.
function open()
    state.wantsExit = false;
    state.played = {};
    -- What is down right now (e.g. Use) does not count.
    state.wasDown = {};
    state.wasDown.left = inputDeviceComponent:isActionDown(NOWA_A_LEFT);
    state.wasDown.right = inputDeviceComponent:isActionDown(NOWA_A_RIGHT);
    state.wasDown.a = inputDeviceComponent:isActionDown(NOWA_A_JUMP);
    state.wasDown.b = inputDeviceComponent:isActionDown(NOWA_A_ACTION);
    state.wasDown.select = inputDeviceComponent:isActionDown(NOWA_A_INVENTORY);
    state.mouseWasDown = InputDeviceCore:getMouse():getMouseState():buttonDown(Mouse.MB_LEFT);
    selectKey(state.selected);
end

-- Called by PianoState.exit, also when a hit ends it.
function close()
    for i = 1, #state.keys do
        local key = state.keys[i];
        setKeyGlow(key, false);
        key.pressTimer = 0;
        setKeyTilt(key, 0);
    end
end

-- Called every frame by PianoState.execute.
function update(dt)
    for i = 1, #state.keys do
        local key = state.keys[i];
        if (key.pressTimer > 0) then
            key.pressTimer = key.pressTimer - dt;
            if (key.pressTimer <= 0) then
                key.pressTimer = 0;
                setKeyTilt(key, 0);
            elseif (key.pressTimer < PIANO.releaseTime) then
                -- Springs back up.
                setKeyTilt(key, PIANO.pressAngle * key.pressTimer / PIANO.releaseTime);
            end
        end
    end

    local input = inputDeviceComponent;
    if (true == pressed("left", input:isActionDown(NOWA_A_LEFT))) then
        stepKey(-1);
    end
    if (true == pressed("right", input:isActionDown(NOWA_A_RIGHT))) then
        stepKey(1);
    end
    if (true == pressed("a", input:isActionDown(NOWA_A_JUMP))) then
        pressKey(state.selected);
    end
    if (true == pressed("b", input:isActionDown(NOWA_A_ACTION))) then
        state.wantsExit = true;
    end
    -- Select (the action INVENTORY, the key of the gamepad verb menu Talk / Use ...) ends it too: who came to the piano through that
    -- menu presses Select again to leave.
    if (true == pressed("select", input:isActionDown(NOWA_A_INVENTORY))) then
        state.wantsExit = true;
    end

    local mouseState = InputDeviceCore:getMouse():getMouseState();
    local mouseDown = mouseState:buttonDown(Mouse.MB_LEFT);
    local tapped = (true == mouseDown and false == state.mouseWasDown);
    state.mouseWasDown = mouseDown;
    if (true == tapped and mouseState.width > 0 and mouseState.height > 0) then
        local index = keyIndexAtScreen(mouseState.X.abs / mouseState.width, mouseState.Y.abs / mouseState.height);
        if (index > 0) then
            selectKey(index);
            pressKey(index);
        else
            state.wantsExit = true;
        end
    end
end
