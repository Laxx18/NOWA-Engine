module("WheelPuzzle", package.seeall);
-- Scene: Level40

require("init");

---------------------------------------------------------------------------------------------------
-- WheelPuzzle: Agathe's wheel riddle (Level40, "Raetsel 1"). Values and lines in WHEEL_PUZZLES[<scene>] in init.lua.
--
--   Three stone wheels in a box (WHEEL_PUZZLES.wheels). Each wheel has 6 positions of 60 degrees, position k = k * 60 degrees
--   clockwise away from the picture of the box. The wheels are coupled: turning wheel i by d (+1 clockwise, -1 counter clockwise)
--   turns every wheel j by d * coupling[i][j]. Solved: all positions 0, the cuts on the wheels match the picture on the box.
--
--   1. 'Use' on a wheel (category PointOfInterest, TagName WheelPuzzle -> performAction "useWheelPuzzle" in PrehistoricLax.lua ->
--      onUse here). Only when Lax stands right in front of it (|x| <= useReachX), else he says so. He turns to the wheel and holds it
--      (WheelState in PrehistoricLax.lua, _G.startWheelTurn).
--   2. Left / right turn the wheel one notch (60 degrees), with the clip "Boy 1 Turn Wheel" and the squeak (SimpleSoundComponent
--      "Squeak" on the box). B lets go. Mouse / touch (Steam Deck): a tap in the left third turns left, right third right, middle lets go.
--   3. All at 0: Lax says "Done it! Neat.", the chest (WHEEL_PUZZLES.chest, hidden until now) appears with its glitter. Flag solvedFlag.
--      The wheels are no points of interest anymore (isWheelPuzzleObjectHidden).
--   4. 'Use' on the chest (TagName WheelChest, also "useWheelPuzzle"): the lid opens, the item (slide shoes) appears and is taken
--      with 'Take' like every item (ITEM_ABILITIES: ShoesSlide = ABILITY_CAN_SLIDE). Flag openedFlag.
--   5. The reset lever (WHEEL_PUZZLES.leverName, TagName Lever): turns all wheels back to the start positions (start), with the squeak.
--      PrehistoricLax.lua asks isPuzzleLever / pullPuzzleLever, they ask _G.isWheelPuzzleLever / _G.pullWheelPuzzleLever here.
-- A scene load: solved = wheels at 0 and the chest is there (open, if it was opened), else the wheels start scrambled again.
--
-- Needs: this script as LuaScriptComponent on the box (WHEEL_PUZZLES.boxName), the SimpleSoundComponent "Squeak" (SqueakyWheel.wav,
-- Loop, Activated false, RelativeToListener false) on the box. The wheels without physics (their orientation is set directly). The
-- chest, its lid and the item with HideOnConnect true, the chest and lid with Collidable false (like the chest of Level10).
---------------------------------------------------------------------------------------------------

local config = nil;
local box = nil;
local player = nil;
local playerController = nil;
local inputDevice = nil;

local wheels = {};
-- Per wheel: the orientation in the scene (= solved, position 0).
local solvedOrientations = {};
-- Logical positions 0 .. steps - 1.
local positions = {};
-- The angle (degrees, around world z) that is shown right now, not wrapped, so an animation always takes the short way.
local shownAngles = {};
-- The running animation: { from = { }, to = { }, time, duration } or nil.
local animation = nil;
-- "start" when the animation is a reset (lever).
local animationKind = nil;

-- Lax holds a wheel: index of the wheel, or 0.
local heldWheel = 0;
-- true once WheelState was reached after startWheelTurn, so a hit (state left) can be told from "not entered yet".
local heldEntered = false;
local heldWaitTime = 0;
local wasDown = {};
local mouseWasDown = false;

-- The chest is solid only once Lax stands away from it (WHEEL_PUZZLES.chestSolidDistanceX), see updateChestSolid.
local chestSolidPending = false;

-- The first update shows the restored state: HideOnConnect is applied at the end of connect and would hide the chest again.
local firstUpdate = true;

WheelPuzzle = {}

local function getController()
    return AppStateManager:getGameObjectController();
end

local function getObject(name)
    if (nil == name or "" == name) then
        return nil;
    end
    return getController():getGameObjectFromName(name);
end

local function playerSays(lines)
    -- Published by PrehistoricLax.lua (its module functions are not global for other modules).
    if (nil ~= _G.playerSayLines) then
        _G.playerSayLines(lines);
    else
        log("[WheelPuzzle] playerSayLines missing: " .. tostring(lines[1]));
    end
end

local function setSqueak(playing)
    if (nil == box) then
        do return end;
    end
    local sound = box:getSimpleSoundComponentFromName(config.squeakSoundName);
    if (nil == sound) then
        do return end;
    end
    if (true == playing) then
        if (false == sound:isActivated()) then
            sound:setActivated(true);
        end
    else
        sound:setActivated(false);
    end
end

local function playSoundOf(gameObject)
    if (nil == gameObject) then
        do return end;
    end
    local sound = gameObject:getSimpleSoundComponent();
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function wrap(position)
    local steps = config.steps;
    return ((position % steps) + steps) % steps;
end

-- Position k is k * stepAngle clockwise. Seen from the camera (looking along -z) clockwise is a negative turn around +z.
local function angleOfPosition(position)
    return -config.stepAngle * position;
end

local function applyWheelAngle(index, angleDegrees)
    local wheel = wheels[index];
    if (nil == wheel or nil == solvedOrientations[index]) then
        do return end;
    end
    local turn = Quaternion(Radian(math.rad(angleDegrees)), Vector3(0, 0, 1));
    wheel:setAttributeOrientation(turn * solvedOrientations[index]);
end

-- Shows every wheel at its logical position at once.
local function showPositionsInstantly()
    for i = 1, #wheels do
        shownAngles[i] = angleOfPosition(positions[i]);
        applyWheelAngle(i, shownAngles[i]);
    end
end

-- The shown angle of the nearest turn that ends at 'position' (short way, from the angle shown now).
local function nearestAngle(fromAngle, position)
    local target = angleOfPosition(position);
    local full = config.stepAngle * config.steps;
    local delta = (target - fromAngle) % full;
    if (delta > full * 0.5) then
        delta = delta - full;
    end
    return fromAngle + delta;
end

local function startAnimation(targetAngles, duration, kind)
    local from = {};
    for i = 1, #wheels do
        from[i] = shownAngles[i];
    end
    animation = { from = from, to = targetAngles, time = 0, duration = math.max(0.01, duration) };
    animationKind = kind;
    setSqueak(true);
    if (0 ~= heldWheel and nil ~= _G.setWheelTurning) then
        _G.setWheelTurning(true);
    end
end

local function isSolvedPositions()
    for i = 1, #positions do
        if (0 ~= positions[i]) then
            return false;
        end
    end
    return true;
end

local function isSolved()
    return true == isWorldFlagSet(config.solvedFlag);
end

local function isOpened()
    return true == isWorldFlagSet(config.openedFlag);
end

local function getLidHinge()
    local lid = getObject(config.lid);
    if (nil == lid) then
        return nil;
    end
    return lid:getJointHingeActuatorComponent();
end

-- Holds the lid shut (the hinge turns to its MaxAngleLimit on every connect, see closeGeocacheLid in init.lua).
local function closeLid()
    local hinge = getLidHinge();
    if (nil ~= hinge) then
        hinge:setAngleRate(Degree(GEOCACHE_LID_INSTANT_RATE));
        hinge:setTargetAngle(Degree(0));
    end
end

local function openLid(instant)
    local hinge = getLidHinge();
    if (nil == hinge) then
        do return end;
    end
    if (true == instant) then
        hinge:setAngleRate(Degree(GEOCACHE_LID_INSTANT_RATE));
    else
        hinge:setAngleRate(Degree(config.lidOpenRate));
    end
    hinge:setTargetAngle(Degree(config.lidOpenAngle));
end

local function showItem()
    local item = getObject(config.item);
    if (nil ~= item and false == isItemTaken(item)) then
        item:setVisible(true);
    end
end

-- Shows the chest and its lid (still not collidable, Lax walks through it like through the chest of Level10 before it is found).
local function showChest()
    local chest = getObject(config.chest);
    if (nil ~= chest) then
        chest:setVisible(true);
        local glitter = chest:getParticleFxComponentFromName(config.glitterName);
        if (nil ~= glitter) then
            glitter:setActivated(true);
        end
    else
        log("[WheelPuzzle] Chest not found: " .. tostring(config.chest));
    end
    local lid = getObject(config.lid);
    if (nil ~= lid) then
        lid:setVisible(true);
    end
    chestSolidPending = true;
end

-- Only the chest itself. The lid stays without collision (Lax 2026-12-22): the hit box of the cudgel knocked it, so it never stayed shut.
local function setChestCollidable(collidable)
    local names = { config.chest };
    for i = 1, #names do
        local object = getObject(names[i]);
        if (nil ~= object) then
            local physicsComponent = object:getPhysicsComponent();
            if (nil ~= physicsComponent) then
                physicsComponent:setCollidable(collidable);
            end
        end
    end
end

-- Lax walked through the chest (Lax 2026-12-10). Like the chest of Level10 (revealGeocache in init.lua) it becomes collidable once it is
-- there, but only when Lax does not stand in it: it appears at the middle wheel, right where he turns.
local function updateChestSolid()
    if (false == chestSolidPending) then
        do return end;
    end
    local chest = getObject(config.chest);
    if (nil == chest) then
        chestSolidPending = false;
        do return end;
    end
    if (math.abs(player:getPosition().x - chest:getPosition().x) >= (config.chestSolidDistanceX or 1.0)) then
        chestSolidPending = false;
        setChestCollidable(true);
    end
end

local function hideChestAndItem()
    local names = { config.chest, config.lid, config.item };
    for i = 1, #names do
        local object = getObject(names[i]);
        if (nil ~= object) then
            object:setVisible(false);
        end
    end
end

---------------------------------------------------------------------------------------------------
-- Holding a wheel
---------------------------------------------------------------------------------------------------

local function releaseWheel()
    if (0 == heldWheel) then
        do return end;
    end
    heldWheel = 0;
    heldEntered = false;
    PointerManager:showMouse(false);
    if (nil ~= _G.stopWheelTurn) then
        _G.stopWheelTurn();
    end
end

local function holdWheel(index)
    heldWheel = index;
    heldEntered = false;
    heldWaitTime = 0;
    wasDown.left = inputDevice:isActionDown(NOWA_A_LEFT);
    wasDown.right = inputDevice:isActionDown(NOWA_A_RIGHT);
    wasDown.b = inputDevice:isActionDown(NOWA_A_ACTION);
    mouseWasDown = InputDeviceCore:getMouse():getMouseState():buttonDown(Mouse.MB_LEFT);
    PointerManager:showMouse(true);
    if (nil ~= _G.startWheelTurn) then
        _G.startWheelTurn(wheels[index]);
    end
end

-- Rising edge of a button.
local function pressed(name, down)
    local result = (true == down and true ~= wasDown[name]);
    wasDown[name] = down;
    return result;
end

-- Turns the held wheel one notch: d = +1 clockwise, -1 counter clockwise. Every coupled wheel turns along.
local function turnHeldWheel(direction)
    if (0 == heldWheel or nil ~= animation or true == isSolved()) then
        do return end;
    end
    local coupling = config.coupling[heldWheel];
    local targets = {};
    for j = 1, #wheels do
        local step = direction * coupling[j];
        positions[j] = wrap(positions[j] + step);
        -- The shown angle turns exactly the step (no wrap), so the animation shows the real turn.
        targets[j] = shownAngles[j] - config.stepAngle * step;
    end
    log("[WheelPuzzle] Turn " .. config.wheels[heldWheel] .. " " .. tostring(direction) .. " -> " .. table.concat(positions, " "));
    startAnimation(targets, config.turnTime, "turn");
end

local function onSolved()
    setWorldFlag(config.solvedFlag);
    log("[WheelPuzzle] Solved");
    releaseWheel();
    playerSays(config.lines.solved);
    showChest();
    if (nil ~= playPlayerMagic) then
        playPlayerMagic(false);
    end
    -- The lid stays shut until 'Use'.
    closeLid();
end

local function updateHeldWheel(dt)
    if (0 == heldWheel) then
        do return end;
    end

    local inState = nil ~= playerController and true == playerController:isInState("WheelState");
    if (false == heldEntered) then
        if (true == inState) then
            heldEntered = true;
        else
            heldWaitTime = heldWaitTime + dt;
            if (heldWaitTime > 1.0) then
                -- The state never came (e.g. hit in the same moment).
                heldWheel = 0;
                PointerManager:showMouse(false);
            end
            do return end;
        end
    elseif (false == inState) then
        -- Left by a hit (KnockbackState) or anything else: let go.
        heldWheel = 0;
        heldEntered = false;
        PointerManager:showMouse(false);
        do return end;
    end

    if (true == pressed("left", inputDevice:isActionDown(NOWA_A_LEFT))) then
        turnHeldWheel(-1);
    end
    if (true == pressed("right", inputDevice:isActionDown(NOWA_A_RIGHT))) then
        turnHeldWheel(1);
    end
    if (true == pressed("b", inputDevice:isActionDown(NOWA_A_ACTION))) then
        if (nil == animation) then
            releaseWheel();
            do return end;
        end
    end

    -- Mouse and touch (Steam Deck): left third turns left, right third right, the middle lets go.
    local mouseState = InputDeviceCore:getMouse():getMouseState();
    local mouseDown = mouseState:buttonDown(Mouse.MB_LEFT);
    local tapped = (true == mouseDown and false == mouseWasDown);
    mouseWasDown = mouseDown;
    if (true == tapped and mouseState.width > 0) then
        local tapX = mouseState.X.abs / mouseState.width;
        if (tapX < 0.33) then
            turnHeldWheel(-1);
        elseif (tapX > 0.67) then
            turnHeldWheel(1);
        elseif (nil == animation) then
            releaseWheel();
        end
    end
end

local function updateAnimation(dt)
    if (nil == animation) then
        do return end;
    end
    animation.time = animation.time + dt;
    local t = math.min(1.0, animation.time / animation.duration);
    -- Ease in / out: a heavy stone wheel.
    local eased = t * t * (3.0 - 2.0 * t);
    for i = 1, #wheels do
        shownAngles[i] = animation.from[i] + (animation.to[i] - animation.from[i]) * eased;
        applyWheelAngle(i, shownAngles[i]);
    end
    if (t < 1.0) then
        do return end;
    end

    local kind = animationKind;
    animation = nil;
    animationKind = nil;
    setSqueak(false);
    if (0 ~= heldWheel and nil ~= _G.setWheelTurning) then
        _G.setWheelTurning(false);
    end
    if ("turn" == kind and true == isSolvedPositions() and false == isSolved()) then
        onSolved();
    end
end

---------------------------------------------------------------------------------------------------
-- Hooks for PrehistoricLax.lua
---------------------------------------------------------------------------------------------------

local function wheelIndexOf(name)
    for i = 1, #config.wheels do
        if (config.wheels[i] == name) then
            return i;
        end
    end
    return 0;
end

local function useChest()
    if (false == isSolved()) then
        do return end;
    end
    if (false == isOpened()) then
        setWorldFlag(config.openedFlag);
        log("[WheelPuzzle] Chest opened");
        openLid(false);
        showItem();
        playSoundOf(getObject(config.chest));
        playerSays(config.lines.chestOpen);
        do return end;
    end
    local item = getObject(config.item);
    if (nil ~= item and false == isItemTaken(item)) then
        playerSays(config.lines.chestItemLeft);
    else
        playerSays(config.lines.chestEmpty);
    end
end

-- Called by performAction "useWheelPuzzle" (PrehistoricLax.lua): a wheel or the chest.
local function onUse(pointOfInterest)
    if (nil == config or nil == pointOfInterest) then
        do return end;
    end
    local name = pointOfInterest:getName();
    if (name == config.chest) then
        useChest();
        do return end;
    end

    local index = wheelIndexOf(name);
    if (0 == index) then
        do return end;
    end
    if (true == isSolved()) then
        playerSays(config.lines.alreadySolved);
        do return end;
    end
    if (nil ~= animation) then
        do return end;
    end
    if (nil == player or math.abs(player:getPosition().x - wheels[index]:getPosition().x) > config.useReachX) then
        playerSays(config.lines.notInFront);
        do return end;
    end
    holdWheel(index);
    -- The hint only the very first time (Lax 2026-12-10: every time was annoying).
    if (nil ~= config.turnHintFlag and false == isWorldFlagSet(config.turnHintFlag)) then
        setWorldFlag(config.turnHintFlag);
        playerSays(config.lines.turnHint);
    end
end

-- getPointOfInterestDistance (PrehistoricLax.lua): the chest and the item before they are there, the wheels once solved.
local function isObjectHidden(objectName)
    if (nil == config) then
        return false;
    end
    if (objectName == config.chest or objectName == config.lid) then
        return false == isSolved();
    end
    if (objectName == config.item) then
        return false == isOpened();
    end
    if (wheelIndexOf(objectName) > 0) then
        return true == isSolved();
    end
    return false;
end

local function isResetLever(lever)
    return nil ~= config and nil ~= lever and lever:getName() == config.leverName;
end

-- LeverState enter (pullPuzzleLever in PrehistoricLax.lua): all wheels back to the start. Returns the lines Lax says.
local function pullResetLever(lever)
    if (true == isSolved()) then
        return config.lines.leverSolved;
    end
    if (nil ~= animation) then
        return nil;
    end
    local targets = {};
    local changed = false;
    for i = 1, #wheels do
        if (positions[i] ~= config.start[i]) then
            changed = true;
        end
        positions[i] = wrap(config.start[i]);
        targets[i] = nearestAngle(shownAngles[i], positions[i]);
    end
    if (false == changed) then
        return config.lines.leverNothing;
    end
    log("[WheelPuzzle] Reset -> " .. table.concat(positions, " "));
    startAnimation(targets, config.resetTime, "start");
    return config.lines.leverReset;
end

---------------------------------------------------------------------------------------------------

WheelPuzzle["connect"] = function(gameObject)
    box = getController():castGameObject(gameObject);
    config = WHEEL_PUZZLES[Core:getSceneName()];
    if (nil == config) then
        log("[WheelPuzzle] No WHEEL_PUZZLES entry for " .. tostring(Core:getSceneName()));
        do return end;
    end

    player = getController():getGameObjectFromName(PLAYER_NAME);
    playerController = nil;
    inputDevice = nil;
    if (nil ~= player) then
        playerController = player:getPlayerControllerJumpNRunComponent();
        inputDevice = player:getInputDeviceComponent();
    end

    wheels = {};
    solvedOrientations = {};
    positions = {};
    shownAngles = {};
    for i = 1, #config.wheels do
        local wheel = getObject(config.wheels[i]);
        if (nil == wheel) then
            log("[WheelPuzzle] Wheel not found: " .. config.wheels[i]);
        else
            wheels[#wheels + 1] = wheel;
            -- The orientation in the scene is the solved one (the cut matches the picture of the box).
            solvedOrientations[#wheels] = wheel:getOrientation();
        end
    end
    if (#wheels ~= #config.wheels) then
        config = nil;
        do return end;
    end

    for i = 1, #wheels do
        if (true == isSolved()) then
            positions[i] = 0;
        else
            positions[i] = wrap(config.start[i]);
        end
    end
    showPositionsInstantly();

    animation = nil;
    animationKind = nil;
    heldWheel = 0;
    heldEntered = false;
    wasDown = {};
    mouseWasDown = false;
    firstUpdate = true;
    chestSolidPending = false;
    setSqueak(false);

    _G.onWheelPuzzleUse = onUse;
    _G.isWheelPuzzleObjectHidden = isObjectHidden;
    _G.isWheelPuzzleLever = isResetLever;
    _G.pullWheelPuzzleLever = pullResetLever;
    log("[WheelPuzzle] Connect, solved: " .. tostring(isSolved()) .. ", opened: " .. tostring(isOpened()) .. ", positions " .. table.concat(positions, " "));
end

WheelPuzzle["disconnect"] = function()
    if (nil ~= config) then
        setSqueak(false);
        if (0 ~= heldWheel) then
            heldWheel = 0;
            PointerManager:showMouse(false);
        end
        -- Back to the editor state: the wheels as they stand in the scene.
        for i = 1, #wheels do
            if (nil ~= solvedOrientations[i]) then
                wheels[i]:setAttributeOrientation(solvedOrientations[i]);
            end
        end
    end
    _G.onWheelPuzzleUse = nil;
    _G.isWheelPuzzleObjectHidden = nil;
    _G.isWheelPuzzleLever = nil;
    _G.pullWheelPuzzleLever = nil;
    animation = nil;
    wheels = {};
    solvedOrientations = {};
    box = nil;
    player = nil;
    playerController = nil;
    inputDevice = nil;
    config = nil;
end

WheelPuzzle["update"] = function(dt)
    if (nil == config or nil == player) then
        do return end;
    end

    if (true == firstUpdate) then
        firstUpdate = false;
        if (true == isSolved()) then
            showChest();
            if (true == isOpened()) then
                openLid(true);
                showItem();
            else
                closeLid();
            end
        else
            hideChestAndItem();
            closeLid();
        end
    end

    updateAnimation(dt);
    updateHeldWheel(dt);
    updateChestSolid();
end
