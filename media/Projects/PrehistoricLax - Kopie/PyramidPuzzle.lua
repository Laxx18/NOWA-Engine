module("PyramidPuzzle", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- The pyramid with the sun wheel and the laser (LevelX1 for now), see PYRAMID_PUZZLES in init.lua
--
-- 1. The blue crystal (CrystalOrbItem) is used on the podest (category PointOfInterest, TagName CrystalPodest): the crystal appears
--    on it and glitters.
-- 2. The coin (GearItem) is used on the socket in the wall (TagName DiskSocket): the sun wheel (a disk with a JointHingeActuator)
--    appears in it.
-- 3. 'Use' on the socket starts the DialState of PrehistoricLax.lua: left / right turn the wheel one notch each, A presses the stone
--    (checks the turns), B lets go. The turns in one direction count as one digit: PI = 3 right, 1 left, 4 right, 1 left, 5 right,
--    9 left (the plate Plate_LevelX1_SunDisk says so). Wrong: the wheel spins back to 0. Right: it turns another quarter and the
--    roof of the pyramid slides open (JointSliderActuators to the left and to the right).
-- 4. Crystal and open roof (in any order): the laser cannon charges and fires a thick beam (ProceduralGeometry cylinders with an
--    unlit additive datablock, particles) up into the rock. After a while the rock plugs (PhysicsCrumbleComponent) crumble and the
--    way up is free. Standing in the beam hurts.
-- Every step is a world flag (PYRAMID_PUZZLES[scene].flagPrefix), a visit later shows the state again in the first update.
--
-- Attention: this module cannot see the file scope locals of PrehistoricLax.lua. They are handed over in setup().
-- Attention: HideOnConnect is applied at the end of the connect of each game object, the order of the connects is not known. So
-- the state is shown in the first update and not in setup.
---------------------------------------------------------------------------------------------------

-- Handed over by setup().
local player = nil;
local inputDeviceComponent = nil;
local sayText = nil;
local sayTextLines = nil;
local hitPlayerFunction = nil;
local cameraImpact = nil;

local state =
{
    config = nil,
    -- false until the first update showed the saved state.
    restored = false,
    -- The sun wheel: the current angle (degrees, before turnSign), the turns since the dial was opened.
    angle = 0,
    groups = {},
    wasDown = {},
    mouseWasDown = false,
    -- true: the DialState has to be left, read by DialState in PrehistoricLax.lua.
    wantsExit = false,
    -- Seconds until the drag sound of the roof stops.
    roofTimer = 0,
    -- The laser: nil (off), "wait" (roof still opening), "charge", "fire", "fade".
    laserPhase = nil,
    laserTimer = 0
};

local function getObject(name)
    if (nil == name) then
        return nil;
    end
    return AppStateManager:getGameObjectController():getGameObjectFromName(name);
end

local function flagKey(suffix)
    return state.config.flagPrefix .. "_" .. suffix;
end

local function isDone(suffix)
    return true == isWorldFlagSet(flagKey(suffix));
end

local function setDone(suffix)
    setWorldFlag(flagKey(suffix));
    log("[PyramidPuzzle] Done: " .. flagKey(suffix));
end

local function showObject(name, visible)
    local object = getObject(name);
    if (nil ~= object) then
        object:setVisible(visible);
    end
end

-- A SimpleSoundComponent by its name. restart: off and on again, so it plays from the start.
local function setSound(objectName, soundName, playing, restart)
    local object = getObject(objectName);
    if (nil == object) then
        do return end;
    end
    local sound = object:getSimpleSoundComponentFromName(soundName);
    if (nil == sound) then
        do return end;
    end
    if (true == restart) then
        sound:setActivated(false);
    end
    sound:setActivated(playing);
end

local function setParticle(name, playing)
    local object = getObject(name);
    if (nil == object) then
        do return end;
    end
    local particle = object:getParticleFxComponent();
    if (nil ~= particle) then
        if (true == playing) then
            particle:setActivated(false);
        end
        particle:setActivated(playing);
    end
end

local function getDiskHinge()
    local disk = getObject(state.config.diskName);
    if (nil == disk) then
        return nil;
    end
    return disk:getJointHingeActuatorComponent();
end

-- The wheel turns to state.angle. The limits of the scene are 0..0 (the actuator goes to MaxAngleLimit when it connects), so they
-- are opened here first.
local function moveDisk(rate)
    local hinge = getDiskHinge();
    if (nil == hinge) then
        do return end;
    end
    local config = state.config;
    hinge:setMinAngleLimit(Degree(-config.maxDiskAngle));
    hinge:setMaxAngleLimit(Degree(config.maxDiskAngle));
    hinge:setAngleRate(Degree(rate));
    hinge:setTargetAngle(Degree(state.angle * config.turnSign));
end

local function openRoof(instantly)
    local config = state.config;
    for i = 1, #config.roofPieces do
        local entry = config.roofPieces[i];
        local piece = getObject(entry.name);
        if (nil ~= piece) then
            local slider = piece:getJointSliderActuatorComponent();
            if (nil ~= slider) then
                if (true == instantly) then
                    slider:setLinearRate(config.roofRestoreRate);
                else
                    slider:setLinearRate(config.roofRate);
                end
                slider:setTargetPosition(entry.target);
            end
        else
            log("[PyramidPuzzle] Roof piece not found: " .. entry.name);
        end
    end

    if (true == instantly) then
        do return end;
    end
    setSound(config.roofSoundObject, config.roofSoundName, true, true);
    state.roofTimer = config.roofOpenTime;
    if (nil ~= cameraImpact) then
        cameraImpact(config.roofImpact);
    end
end

local function showLaser(visible)
    local config = state.config;
    showObject(config.laserFeedName, visible);
    showObject(config.laserBeamName, visible);
    showObject(config.laserGlowName, visible);
end

local function crumblePlugs()
    local config = state.config;
    for i = 1, #config.plugNames do
        local plug = getObject(config.plugNames[i]);
        if (nil ~= plug) then
            local crumble = plug:getPhysicsCrumbleComponent();
            if (nil ~= crumble and false == crumble:isCrumbled()) then
                crumble:crumble();
            end
            -- Also a world flag of its own: applyWorldState (init.lua) removes the plug when the scene is entered again.
            setWallCrumbled(plug);
        else
            log("[PyramidPuzzle] Plug not found: " .. config.plugNames[i]);
        end
    end
end

-- A later visit: the plugs are gone. In the real game applyWorldState deletes them already (isWallCrumbled), in an editor test
-- run (no world state) this does it.
local function removePlugs()
    local config = state.config;
    local controller = AppStateManager:getGameObjectController();
    for i = 1, #config.plugNames do
        local plug = getObject(config.plugNames[i]);
        if (nil ~= plug and false == isWallCrumbled(plug)) then
            controller:deleteGameObject(plug:getId());
        end
    end
end

-- Starts the laser, once the crystal sits on the podest and the roof is open. Called after each of both steps.
local function tryFireLaser(roofJustOpened)
    if (nil ~= state.laserPhase or false == isDone("CrystalPlaced") or false == isDone("DialSolved") or true == isDone("LaserFired")) then
        do return end;
    end
    log("[PyramidPuzzle] The laser starts.");
    state.laserPhase = "wait";
    state.laserTimer = 0.3;
    if (true == roofJustOpened) then
        -- The beam must not go through the roof that is still sliding away.
        state.laserTimer = state.config.roofOpenTime + 0.3;
    end
end

local function updateLaser(dt)
    local config = state.config;
    state.laserTimer = state.laserTimer - dt;

    if ("fire" == state.laserPhase) then
        -- Standing in the beam hurts (canPlayerBeHit inside hitPlayer keeps it to one hit per invulnerable time).
        local position = player:getPosition();
        if (math.abs(position.x - config.beamX) < config.beamHalfWidth and position.y + 1.0 > config.beamMinY and position.y < config.beamMaxY) then
            hitPlayerFunction(Vector3(config.beamX, position.y, position.z), config.beamHit);
        end
    end

    if (state.laserTimer > 0) then
        do return end;
    end

    if ("wait" == state.laserPhase) then
        -- Charging: the crystal feeds the cannon.
        state.laserPhase = "charge";
        state.laserTimer = config.chargeTime;
        showObject(config.laserFeedName, true);
        setSound(config.cannonName, "Beam", true, true);
        if (nil ~= sayText) then
            sayText(config.lines.charge);
        end
    elseif ("charge" == state.laserPhase) then
        state.laserPhase = "fire";
        state.laserTimer = config.burnTime;
        showLaser(true);
        setParticle(config.streaksName, true);
        setParticle(config.impactName, true);
        setParticle(config.impactFireName, true);
        setSound(config.cannonName, "Fire", true, true);
        if (nil ~= cameraImpact) then
            cameraImpact(config.fireImpact);
        end
    elseif ("fire" == state.laserPhase) then
        state.laserPhase = "fade";
        state.laserTimer = config.fadeTime;
        crumblePlugs();
        setSound(config.cannonName, "Crumble", true, true);
        setDone("LaserFired");
        if (nil ~= cameraImpact) then
            cameraImpact(config.crumbleImpact);
        end
    elseif ("fade" == state.laserPhase) then
        state.laserPhase = nil;
        showLaser(false);
        setParticle(config.streaksName, false);
        setParticle(config.impactName, false);
        setParticle(config.impactFireName, false);
        setSound(config.cannonName, "Beam", false, false);
        if (nil ~= sayTextLines) then
            sayTextLines(config.lines.laserDone);
        end
    end
end

-- The saved state of an earlier visit, in the first update.
local function restore()
    local config = state.config;
    state.restored = true;

    if (true == isDone("CrystalPlaced")) then
        showObject(config.crystalName, true);
        setParticle(config.crystalGlitterName, true);
    end
    if (true == isDone("DiskPlaced")) then
        showObject(config.diskName, true);
    end
    if (true == isDone("DialSolved")) then
        state.angle = config.solvedAngle;
        moveDisk(config.diskRestoreRate);
        openRoof(true);
    end
    if (true == isDone("LaserFired")) then
        removePlugs();
    else
        -- E.g. the player left the scene while the laser was charging: it starts again.
        tryFireLaser(false);
    end
    log("[PyramidPuzzle] Restored, crystal: " .. tostring(isDone("CrystalPlaced")) .. ", disk: " .. tostring(isDone("DiskPlaced"))
        .. ", dial: " .. tostring(isDone("DialSolved")) .. ", laser: " .. tostring(isDone("LaserFired")));
end

-- Called in connect of the player. A scene without an entry in PYRAMID_PUZZLES simply has no pyramid.
function setup(context)
    player = context.player;
    inputDeviceComponent = context.inputDevice;
    sayText = context.say;
    sayTextLines = context.sayLines;
    hitPlayerFunction = context.hitPlayer;
    cameraImpact = context.impact;

    state.config = nil;
    state.restored = false;
    state.angle = 0;
    state.groups = {};
    state.wantsExit = false;
    state.roofTimer = 0;
    state.laserPhase = nil;
    state.laserTimer = 0;

    if (nil == PYRAMID_PUZZLES) then
        do return end;
    end
    local sceneName = AppStateManager:getGameProgressModule():getCurrentSceneName() or "";
    state.config = PYRAMID_PUZZLES[sceneName];
    if (nil ~= state.config) then
        log("[PyramidPuzzle] Pyramid in " .. sceneName);
    end
end

function reset()
    state.config = nil;
    state.laserPhase = nil;
    player = nil;
    inputDeviceComponent = nil;
    hitPlayerFunction = nil;
end

-- Called every frame by PrehistoricLax.lua.
function update(dt)
    if (nil == state.config) then
        do return end;
    end
    if (false == state.restored) then
        restore();
    end

    if (state.roofTimer > 0) then
        state.roofTimer = state.roofTimer - dt;
        if (state.roofTimer <= 0) then
            setSound(state.config.roofSoundObject, state.config.roofSoundName, false, false);
        end
    end

    if (nil ~= state.laserPhase) then
        updateLaser(dt);
    end
end

-- The actions of performAction (PrehistoricLax.lua) that belong to the pyramid. Returns "dial", when the DialState has to start,
-- nil otherwise (also for actions that are none of these, see isAction).
function isAction(actionName)
    return "useCrystalPodest" == actionName or "placeCrystal" == actionName or "useDiskSocket" == actionName or "placeDisk" == actionName;
end

function handleAction(actionName)
    local config = state.config;
    if (nil == config) then
        log("[PyramidPuzzle] Action '" .. actionName .. "' in a scene without PYRAMID_PUZZLES entry.");
        return nil;
    end
    local lines = config.lines;

    if ("useCrystalPodest" == actionName) then
        if (true == isDone("CrystalPlaced")) then
            sayText(lines.podestDone);
        else
            sayText(lines.podestEmpty);
        end
        return nil;
    end

    if ("placeCrystal" == actionName) then
        setDone("CrystalPlaced");
        showObject(config.crystalName, true);
        setParticle(config.crystalGlitterName, true);
        playPlayerMagic(false);
        sayText(lines.crystalPlaced);
        tryFireLaser(false);
        return nil;
    end

    if ("useDiskSocket" == actionName) then
        if (false == isDone("DiskPlaced")) then
            sayText(lines.socketEmpty);
            return nil;
        end
        if (true == isDone("DialSolved")) then
            sayText(lines.dialDone);
            return nil;
        end
        return "dial";
    end

    if ("placeDisk" == actionName) then
        setDone("DiskPlaced");
        showObject(config.diskName, true);
        setSound(config.diskName, "Click", true, true);
        sayText(lines.diskPlaced);
        return nil;
    end

    return nil;
end

-- The socket of the sun wheel, the DialState turns the player towards it.
function getDisk()
    if (nil == state.config) then
        return nil;
    end
    return getObject(state.config.diskName);
end

function wantsExit()
    return state.wantsExit;
end

-- Rising edge of a key, a key that is still down from before does nothing.
local function pressed(name, down)
    local result = (true == down and true ~= state.wasDown[name]);
    state.wasDown[name] = down;
    return result;
end

-- One notch to the left (-1) or to the right (+1). Turns in the same direction one after another are one digit.
local function turn(direction)
    local config = state.config;
    local newAngle = state.angle + direction * config.notchDegrees;
    -- The hinge has limits, endless turning only clicks.
    if (math.abs(newAngle) <= config.maxDiskAngle) then
        state.angle = newAngle;
    end
    moveDisk(config.turnRate);
    setSound(config.diskName, "Click", true, true);

    local last = state.groups[#state.groups];
    if (nil ~= last and last.direction == direction) then
        last.count = last.count + 1;
    else
        state.groups[#state.groups + 1] = { direction = direction, count = 1 };
        -- Only the last turns count, as many as the solution has digits.
        while (#state.groups > #config.solution) do
            table.remove(state.groups, 1);
        end
    end
end

local function isSolved()
    local solution = state.config.solution;
    if (#state.groups ~= #solution) then
        return false;
    end
    for i = 1, #solution do
        if (state.groups[i].direction * state.groups[i].count ~= solution[i]) then
            return false;
        end
    end
    return true;
end

-- A pressed the stone: the turns are checked. Either way the dial is left afterwards.
local function confirm()
    local config = state.config;
    local turns = {};
    for i = 1, #state.groups do
        turns[#turns + 1] = tostring(state.groups[i].direction * state.groups[i].count);
    end
    log("[PyramidPuzzle] Stone pressed, turns: " .. table.concat(turns, " "));
    state.wantsExit = true;

    if (true == isSolved()) then
        setDone("DialSolved");
        state.angle = config.solvedAngle;
        moveDisk(config.finalTurnRate);
        setSound(config.diskName, "Grind", true, true);
        playPlayerMagic(true);
        sayTextLines(config.lines.dialSolved);
        openRoof(false);
        tryFireLaser(true);
        do return end;
    end

    -- Wrong: the wheel spins back to the start.
    state.angle = 0;
    state.groups = {};
    moveDisk(config.resetRate);
    setSound(config.diskName, "Grind", true, true);
    sayText(randomLine(config.lines.dialWrong));
end

-- Called by DialState.enter.
function open()
    state.wantsExit = false;
    state.groups = {};
    -- What is down right now (e.g. Use) does not count.
    state.wasDown = {};
    state.wasDown.left = inputDeviceComponent:isActionDown(NOWA_A_LEFT);
    state.wasDown.right = inputDeviceComponent:isActionDown(NOWA_A_RIGHT);
    state.wasDown.a = inputDeviceComponent:isActionDown(NOWA_A_JUMP);
    state.wasDown.b = inputDeviceComponent:isActionDown(NOWA_A_ACTION);
    state.mouseWasDown = InputDeviceCore:getMouse():getMouseState():buttonDown(Mouse.MB_LEFT);
    -- A dial that was left in the middle starts at 0 again, the turns count from the start.
    if (0 ~= state.angle) then
        state.angle = 0;
        moveDisk(state.config.resetRate);
    end
end

-- Called by DialState.exit, also when a hit ends it.
function close()
    state.groups = {};
end

-- Called every frame by DialState.execute.
function updateDial(dt)
    if (nil == state.config) then
        state.wantsExit = true;
        do return end;
    end

    local input = inputDeviceComponent;
    if (true == pressed("left", input:isActionDown(NOWA_A_LEFT))) then
        turn(-1);
    end
    if (true == pressed("right", input:isActionDown(NOWA_A_RIGHT))) then
        turn(1);
    end
    if (true == pressed("a", input:isActionDown(NOWA_A_JUMP))) then
        confirm();
    end
    if (true == pressed("b", input:isActionDown(NOWA_A_ACTION))) then
        state.wantsExit = true;
    end

    -- Mouse and touch (Steam Deck): a tap in the left third turns left, in the right third right, in the middle presses the stone.
    local mouseState = InputDeviceCore:getMouse():getMouseState();
    local mouseDown = mouseState:buttonDown(Mouse.MB_LEFT);
    local tapped = (true == mouseDown and false == state.mouseWasDown);
    state.mouseWasDown = mouseDown;
    if (true == tapped and mouseState.width > 0) then
        local tapX = mouseState.X.abs / mouseState.width;
        if (tapX < 0.33) then
            turn(-1);
        elseif (tapX > 0.67) then
            turn(1);
        else
            confirm();
        end
    end
end
