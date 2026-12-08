module("Boat", package.seeall);
-- Scene: Level40

require("init");

---------------------------------------------------------------------------------------------------
-- The boats over the poisoned sea of Level40. Put a LuaScriptComponent with this script (HasCommonScript true) on every boat game object
-- (SM_PROP_rowboat, PhysicsActiveMeshCompoundComponent 'Surface Shell', see Level40_Scene.md). Its values are in BOATS[<name of the boat>]
-- and BOAT_COMMON (init.lua).
--
--   Wait     The boat lies at its start and does not drift away (held at its X), until the player stands in it.
--   Sail     The player stands in it (or jumps above it, BOAT_COMMON.airTime): it sails in 'direction' with cruiseSpeed. The walking key in
--            the sailing direction pushes it faster (pushSpeed), the other one brakes it down to minSpeed. The player himself only leans
--            into it: his walk speed is BOAT_COMMON.walkFactor of the normal one, so he does not walk off. Jumping and ducking stay free.
--   Stopped  The player fell into the water (or left it otherwise): the boat brakes and waits where it is. As soon as he stands in it
--            again, it sails on.
--   Docked   At stopX (or the X of a game object named "<boat name>_Stop"): it brakes before and then lies still there.
--
-- Floating (Lax 2026-12-08: it lay far too deep and did not move): the script steers X AND Y. The vertical speed holds the keel (lowest
-- point of the mesh) at BOAT_COMMON.waterY - draft, bobbing with the waves (bobAmplitude, bobFrequency, own phase per boat) and a little
-- deeper while the player stands in it (riderDip). A lasting offset (the gravity of the boat against the buoyancy of SeaLift) is caught up
-- (floatCatchUp). The boat rocks along its length (rockAngleDeg, rockFrequency), the turning velocity around z also levels it again after
-- a jump on the bow (uprightStiffness). Only velocities, never setPosition per frame.
-- Climbing back in: the player swims in the sea (Water.lua) within boardReach of the boat and presses jump: he is put into the boat (one
-- single setPosition), dropped from just over the gunwale, boardInset inside from bow / stern. Meanwhile _G.boatBoardingReachable is
-- true and Water.lua does not do its own jump out of the water.
-- Carrying the player: no Lua. The PhysicsMaterialComponent 'Boat' / 'Player' with ContactBehavior 'Carrier' hands the velocity of the
-- boat to the player.
--
-- Attention: whether a common script runs one copy per game object or one shared copy, all boats are kept in 'boats' by id and update
-- steps each of them with dt / count of connected boats, like Water.lua does. So it works either way.
---------------------------------------------------------------------------------------------------

local boats = {};
local boatCount = 0;

-- The player, looked up again when needed (he lives in the global scene).
local player = nil;
local playerController = nil;
local playerPhysics = nil;
local inputDevice = nil;
-- The boat the player stands in right now (its id), its walk speed factor is applied.
local walkFactorBoatId = nil;
local walkBaseSpeed = nil;
local walkBaseMaxSpeed = nil;
-- The jump key in the last update (climbing back in on a NEW press only).
local jumpWasDown = true;

Boat = {}

local function boatLog(boat, text)
    log("[Boat] " .. boat.name .. ": " .. text);
end

local function clamp(value, minimum, maximum)
    if (value < minimum) then
        return minimum;
    elseif (value > maximum) then
        return maximum;
    end
    return value;
end

local function findPlayer()
    if (nil ~= player) then
        return true;
    end
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return false;
    end
    playerController = player:getPlayerControllerJumpNRunComponent();
    inputDevice = player:getInputDeviceComponent();
    if (nil == playerController or nil == inputDevice) then
        player = nil;
        return false;
    end
    playerPhysics = playerController:getPhysicsComponent();
    return true;
end

-- The player leans into the boat instead of walking: a share of his land speed (speed shoes included, see applySpeedShoes in init.lua).
-- Checked every frame while he stands in it: the water (Water.lua) or the speed shoes may have set the speed in the meantime.
local function applyWalkFactor(boat)
    if (walkFactorBoatId ~= boat.id) then
        if (nil ~= applySpeedShoes) then
            applySpeedShoes(player);
        end
        walkBaseSpeed = playerPhysics:getSpeed();
        walkBaseMaxSpeed = playerPhysics:getMaxSpeed();
        walkFactorBoatId = boat.id;
    end
    local wantedSpeed = walkBaseSpeed * BOAT_COMMON.walkFactor;
    local wantedMaxSpeed = walkBaseMaxSpeed * BOAT_COMMON.walkFactor;
    if (math.abs(playerPhysics:getSpeed() - wantedSpeed) > 0.01 or math.abs(playerPhysics:getMaxSpeed() - wantedMaxSpeed) > 0.01) then
        playerPhysics:setSpeed(wantedSpeed);
        playerPhysics:setMaxSpeed(wantedMaxSpeed);
    end
end

local function releaseWalkFactor(boat)
    if (walkFactorBoatId ~= boat.id) then
        return;
    end
    walkFactorBoatId = nil;
    if (nil ~= player and nil ~= applySpeedShoes) then
        applySpeedShoes(player);
    end
end

-- true, if the player stands in this boat right now.
local function isPlayerStandingIn(boat)
    local below = playerController:getHitGameObjectBelow();
    if (nil == below or below:getId() ~= boat.id) then
        return false;
    end
    local heightAboveGround = playerController:getHeight() - player:getBottomOffset().y;
    return heightAboveGround < 0.4;
end

-- true, if the player is in the air above the boat (jumped up in it, e.g. over a log or a bird).
local function isPlayerAboveBoat(boat)
    local delta = player:getPosition() - boat.gameObject:getPosition();
    return math.abs(delta.x) <= boat.halfLength + 1.0 and delta.y > -0.5 and delta.y < 8.0;
end

local function setState(boat, state)
    if (boat.state == state) then
        return;
    end
    boatLog(boat, boat.state .. " -> " .. state .. " at x " .. string.format("%.2f", boat.gameObject:getPosition().x));
    boat.state = state;
end

local function setSound(boat, playing)
    if (nil == boat.sound or boat.soundPlaying == playing) then
        return;
    end
    boat.soundPlaying = playing;
    boat.sound:setActivated(playing);
end

-- The speed along the sailing direction, the player wants right now (walking keys).
local function getWantedSailSpeed(direction)
    local wanted = BOAT_COMMON.cruiseSpeed;
    local forwardAction = NOWA_A_RIGHT;
    local backAction = NOWA_A_LEFT;
    if (direction < 0) then
        forwardAction = NOWA_A_LEFT;
        backAction = NOWA_A_RIGHT;
    end
    if (true == inputDevice:isActionDown(forwardAction)) then
        wanted = wanted + BOAT_COMMON.pushSpeed;
    elseif (true == inputDevice:isActionDown(backAction)) then
        wanted = math.max(BOAT_COMMON.minSpeed, wanted - BOAT_COMMON.pushSpeed);
    end
    return wanted;
end

-- World Y of the keel (lowest point of the mesh).
local function getKeelY(boat)
    return boat.gameObject:getPosition().y - boat.bottomOffset;
end

-- The vertical speed that holds the keel at the wanted height: waterY - draft, plus the bobbing, minus the dip of the rider.
local function getFloatVelocityY(boat, dt, riderOn)
    local wantedDip = 0;
    if (true == riderOn) then
        wantedDip = BOAT_COMMON.riderDip;
    end
    -- The dip comes and goes softly, not as a jump.
    boat.dip = boat.dip + clamp(wantedDip - boat.dip, -0.3 * dt, 0.3 * dt);

    local omega = 2.0 * math.pi * BOAT_COMMON.bobFrequency;
    local wave = omega * boat.time + boat.bobPhase;
    local wantedKeelY = BOAT_COMMON.waterY - BOAT_COMMON.draft - boat.dip + BOAT_COMMON.bobAmplitude * math.sin(wave);
    -- The speed of the bobbing itself, so the boat does not lag behind it.
    local wantedVelocityY = BOAT_COMMON.bobAmplitude * omega * math.cos(wave);

    local heightError = wantedKeelY - getKeelY(boat);
    if (BOAT_COMMON.floatCatchUp > 0) then
        boat.floatBias = clamp(boat.floatBias + heightError * BOAT_COMMON.floatStiffness * BOAT_COMMON.floatCatchUp * dt,
            -BOAT_COMMON.maxFloatSpeed, BOAT_COMMON.maxFloatSpeed);
    end
    return clamp(heightError * BOAT_COMMON.floatStiffness + wantedVelocityY + boat.floatBias, -BOAT_COMMON.maxFloatSpeed, BOAT_COMMON.maxFloatSpeed);
end

-- Rocking along its length and level again: a turning velocity around z towards the wanted tilt (formerly only towards level).
local function rock(boat)
    local forward = boat.gameObject:getOrientation() * boat.gameObject:getDefaultDirection();
    local pitch = math.asin(clamp(forward.y, -1.0, 1.0));
    local side = 1.0;
    if (forward.x < 0) then
        side = -1.0;
    end
    local omega = 2.0 * math.pi * BOAT_COMMON.rockFrequency;
    local amplitude = math.rad(BOAT_COMMON.rockAngleDeg);
    local wave = omega * boat.time + boat.rockPhase;
    local wantedPitch = amplitude * math.sin(wave);
    local wantedPitchSpeed = amplitude * omega * math.cos(wave);
    local pitchSpeed = BOAT_COMMON.uprightStiffness * (wantedPitch - pitch) + wantedPitchSpeed;
    boat.physics:setOmegaVelocity(Vector3(0, 0, pitchSpeed * side));
end

-- true, if the swimming player is close enough to climb into this boat (at its bow, its stern, beside or under it).
local function canBoard(boat)
    local delta = player:getPosition() - boat.gameObject:getPosition();
    if (math.abs(delta.x) > boat.halfLength + BOAT_COMMON.boardReach) then
        return false;
    end
    -- Not from far below (he floats at the surface in the sea, this only guards odd cases)
    return player:getPosition().y > getKeelY(boat) - 2.5;
end

-- Into the boat: one single teleport over the gunwale (inside from bow / stern), he drops onto the floor of the boat. Then he moves with the
-- boat along X. Water.lua restores him as soon as he is out of the Sea volume.
local function board(boat)
    local boatPosition = boat.gameObject:getPosition();
    local inset = math.min(BOAT_COMMON.boardInset, boat.halfLength * 0.5);
    local x = clamp(player:getPosition().x, boatPosition.x - boat.halfLength + inset, boatPosition.x + boat.halfLength - inset);
    local y = getKeelY(boat) + boat.height + BOAT_COMMON.boardDrop;
    playerPhysics:setPosition(Vector3(x, y, player:getPosition().z));
    playerPhysics:applyRequiredForceForJumpVelocity(Vector3(boat.physics:getVelocity().x, 0, 0));
    boatLog(boat, "the player climbs back in at x " .. string.format("%.2f", x));
end

local function updateBoat(boat, dt)
    boat.time = boat.time + dt;
    local position = boat.gameObject:getPosition();
    local playerPosition = player:getPosition();
    local direction = boat.direction;

    -- 1. Where is the player?
    local standing = isPlayerStandingIn(boat);
    local inWater = playerPosition.y < BOAT_COMMON.waterY - 0.3;
    if (nil ~= _G.isPlayerSwimming) then
        inWater = true == _G.isPlayerSwimming();
    end
    if (true == standing) then
        boat.airTimer = 0;
        boat.riding = true;
        applyWalkFactor(boat);
    else
        releaseWalkFactor(boat);
        if (true == boat.riding) then
            boat.airTimer = boat.airTimer + dt;
            if (true == inWater or boat.airTimer > BOAT_COMMON.airTime or false == isPlayerAboveBoat(boat)) then
                boat.riding = false;
                if (true == inWater) then
                    boatLog(boat, "the player fell into the water, the boat waits");
                end
            end
        end
    end

    -- 2. The wanted speed along the sailing direction
    local remaining = (boat.stopX - position.x) * direction;
    local wantedSpeed = 0;
    if ("Docked" ~= boat.state) then
        if (remaining <= 0.05) then
            setState(boat, "Docked");
        elseif (true == boat.riding) then
            setState(boat, "Sail");
            wantedSpeed = getWantedSailSpeed(direction);
            -- Not back behind the start
            local behindStart = (position.x - boat.startX) * direction;
            if (wantedSpeed < 0 and behindStart <= 0.2) then
                wantedSpeed = 0;
            end
            -- Slow down before the dock, a crawl at the end
            if (remaining < BOAT_COMMON.stopDistance) then
                wantedSpeed = math.min(wantedSpeed, math.max(0.4, BOAT_COMMON.cruiseSpeed * remaining / BOAT_COMMON.stopDistance));
            end
        elseif ("Wait" ~= boat.state) then
            setState(boat, "Stopped");
        end
    end

    -- 3. Towards the wanted speed: accelerating with 'acceleration', braking with 'brake'
    local rate = BOAT_COMMON.acceleration;
    if (math.abs(wantedSpeed) < math.abs(boat.speed)) then
        rate = BOAT_COMMON.brake;
    end
    boat.speed = boat.speed + clamp(wantedSpeed - boat.speed, -rate * dt, rate * dt);

    local velocityX = boat.speed * direction;
    -- Lying still (waiting, stopped, docked): held at its place, so the landing of the player or the waves do not push it away.
    if ((math.abs(boat.speed) < 0.01 and false == boat.riding) or "Docked" == boat.state) then
        if (nil == boat.anchorX or "Docked" == boat.state) then
            boat.anchorX = ("Docked" == boat.state) and boat.stopX or position.x;
        end
        velocityX = clamp((boat.anchorX - position.x) * 1.5, -1.0, 1.0);
        boat.speed = 0;
    else
        boat.anchorX = nil;
    end

    boat.physics:setVelocity(Vector3(velocityX, getFloatVelocityY(boat, dt, standing), 0));
    rock(boat);

    setSound(boat, math.abs(boat.speed) > 0.3);
end

Boat["connect"] = function(gameObject)
    local boatGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local name = boatGameObject:getName();
    local config = BOATS[name];
    if (nil == config) then
        log("[Boat] " .. name .. " has no entry in BOATS (init.lua), it does nothing.");
        do return end;
    end
    local physics = boatGameObject:getPhysicsActiveComponent();
    if (nil == physics) then
        log("[Boat] " .. name .. " has no physics active component (PhysicsActiveMeshCompoundComponent), it does nothing.");
        do return end;
    end

    local stopX = config.stopX;
    local stopNode = AppStateManager:getGameObjectController():getGameObjectFromName(name .. "_Stop");
    if (nil ~= stopNode) then
        stopX = stopNode:getPosition().x;
    end

    local boat =
    {
        id = boatGameObject:getId(),
        name = name,
        gameObject = boatGameObject,
        physics = physics,
        direction = config.direction or -1,
        startX = boatGameObject:getPosition().x,
        stopX = stopX,
        -- The boat is turned so its length lies along X: the length is the larger of the two horizontal sizes.
        halfLength = math.max(boatGameObject:getSize().x, boatGameObject:getSize().z) * 0.5,
        -- From the origin down to the keel, and the height up to the gunwale
        bottomOffset = boatGameObject:getBottomOffset().y,
        height = boatGameObject:getSize().y,
        time = 0,
        bobPhase = math.random() * 2.0 * math.pi,
        rockPhase = math.random() * 2.0 * math.pi,
        floatBias = 0,
        dip = 0,
        sound = boatGameObject:getSimpleSoundComponentFromName(BOAT_COMMON.soundName),
        soundPlaying = false,
        state = "Wait",
        speed = 0,
        riding = false,
        airTimer = 0,
        anchorX = nil
    };
    if (nil ~= boat.sound) then
        boat.sound:setActivated(false);
    end

    if (nil == boats[boat.id]) then
        boatCount = boatCount + 1;
    end
    boats[boat.id] = boat;
    boatLog(boat, "connected, start x " .. string.format("%.2f", boat.startX) .. ", stop x " .. string.format("%.2f", boat.stopX)
        .. ", half length " .. string.format("%.2f", boat.halfLength) .. ", keel y " .. string.format("%.2f", getKeelY(boat))
        .. ", height " .. string.format("%.2f", boat.height) .. ", sound: " .. (nil ~= boat.sound and "yes" or "no"));
end

Boat["disconnect"] = function()
    for id, boat in pairs(boats) do
        setSound(boat, false);
        releaseWalkFactor(boat);
    end
    boats = {};
    boatCount = 0;
    walkFactorBoatId = nil;
    _G.boatBoardingReachable = false;
    jumpWasDown = true;
    player = nil;
    playerController = nil;
    playerPhysics = nil;
    inputDevice = nil;
end

Boat["update"] = function(dt)
    if (0 == boatCount or false == findPlayer()) then
        do return end;
    end
    -- Every boat calls update (common script), see the header.
    local step = dt / boatCount;
    for id, boat in pairs(boats) do
        updateBoat(boat, step);
    end

    -- Climbing back in (see the header). Only in the sea, not while he stands somewhere.
    local boardBoat = nil;
    if (nil ~= _G.getPlayerSwimMode and "sea" == _G.getPlayerSwimMode()) then
        for id, boat in pairs(boats) do
            if (true == canBoard(boat)) then
                boardBoat = boat;
                break;
            end
        end
    end
    _G.boatBoardingReachable = nil ~= boardBoat;
    local jumpDown = inputDevice:isActionDown(NOWA_A_JUMP);
    if (nil ~= boardBoat and true == jumpDown and false == jumpWasDown) then
        board(boardBoat);
    end
    jumpWasDown = jumpDown;
end
