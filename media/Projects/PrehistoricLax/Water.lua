module("Water", package.seeall);
-- Generic water for every level. Put a LuaScriptComponent with this script (HasCommonScript = true) on each game
-- object that has a PhysicsBuoyancyComponent and a WaterVolumeComponent (for pools also a WaterSurface2DComponent).
--
-- Two modes, chosen by the 'Flow Speed' of the WaterVolumeComponent:
--   Waterfall ('Flow Speed' > 0):
--     The player moves leisurely: slower walking, lower gravity, floaty jumps. The buoyancy damping
--     ('Viscosity') makes the falling and jumping soft.
--   Pool ('Flow Speed' = 0):
--     The player floats half above the water like a spring on the surface, moves slower and can jump out.
--     While he moves, the SimpleSoundComponent named "Swim" (e.g. Swim1.wav, Loop = true) of the water object plays.
--     Later the anchor item lets him walk under water instead.
--   Sea (TagName SEA.tagName ("Sea") on the water object, Level40):
--     Poisoned by Luizius. The player floats like in a pool, however deep the water is (no diving, no DIVING air), swims a bit
--     faster and jumps out higher (SEA.swimSpeedFactor, SEA.jumpSpeed), so he gets back onto the boat quickly. Every SEA.biteInterval
--     seconds in the water costs SEA.biteDamage energy (hurtPlayerByPoison in PrehistoricLax.lua). The boat waits meanwhile (Boat.lua).
--     The water object for the player has Buoyancy Gravity 0 0 0 like a pool, the boats float on an own volume (see Level40_Scene.md).
--     He floats at the VISIBLE sea (SEA.surfaceY, SEA.floatDepth), not at the top of the Sea trigger: there he was under the ocean surface
--     and under the hull of the boat. Near a boat the jump is the boarding of Boat.lua (_G.boatBoardingReachable), not the jump here.
--     The player controller itself does not jump in the sea (jump force 0): near the boat its ground rays hit the hull, and its jump came on
--     top of the boarding (Lax 2026-12-09: catapulted 5-10 m up). Left the sea with the jump key still held (boarding), the land jump force
--     only comes back once the key is released (seaJumpLock), else he jumped again right in the boat.
--   Deep pool ('Flow Speed' = 0 and the water object at least DEEP_POOL_MIN_HEIGHT high, e.g. Level25):
--     The player sinks and walks under water, slower. With a 'Buoyancy Gravity' (Level30/31/33/38) nothing here changes his gravity:
--     the sinking and the drag come from the PhysicsBuoyancyComponent, the stronger jump (PLAYER_WATER_JUMP_FORCE) works against the drag.
--     Without one (Buoyancy Gravity 0 0 0, Level25 Pool_0) there is no drag, the stronger jump shot him up very high and fast (Lax
--     2026-12-02). There the water itself makes it slow: lower gravity (DEEP_POOL_GRAVITY_FACTOR) and a weaker jump
--     (DEEP_POOL_JUMP_FACTOR) as soon as the feet are under water -> a slow, somewhat higher jump, slow sinking.
--     An AntiGravityComponent in the water (the lift up to the surface) works as everywhere else, see WATER_GRAVITY. The air under water:
--     DIVING in init.lua, updateDiving in PrehistoricLax.lua.
-- Both: no air salto in the water. The SimpleSoundComponent named "Splash" of the water object is played when a body
-- comes in. With a WaterSurface2DComponent too: it only splashes for bodies that fall in fast enough, walking into the
-- pool from its edge would stay silent. Leaving the water restores everything exactly.
-- The waves where bodies move (also enemies and thrown objects) come from the WaterSurface2DComponent ('Categories'),
-- the drag of thrown objects from the buoyancy ('Viscosity', 'Categories' with Object).
-- The wet look comes from the WaterVolumeComponent or the WaterSurface2DComponent ('Wetness'), not from here.
--
-- Attention: The script never steers the velocity every physics step (that blocks the player controller and makes
-- the player slide). Only gravity and speed are changed, jumps out of the pool are single commands.
--
-- Attention: Several water objects share this script (common script), so nothing here may be stored per water
-- object in file scope. The closures capture their own water object, the swimmer state is per visiting body.

require("init");

-- Names of the SimpleSoundComponents on the water object
local SPLASH_SOUND_NAME = "Splash";
local SWIM_SOUND_NAME = "Swim";

-- Waterfall: share of the normal gravity, walk speed and run speed
local WATERFALL_GRAVITY_FACTOR = 0.5;
local WATERFALL_SPEED_FACTOR = 0.55;

-- Pool: speed factor while floating
local POOL_SPEED_FACTOR = 0.6;
-- Pool: depth of the body's center below the surface, at which it floats (body about half above the water)
local POOL_FLOAT_DEPTH = 0.1;
-- Pool: how strong the water pushes back per meter away from the float depth (in multiples of the normal gravity)
local POOL_FLOAT_SPRING = 3.0;
-- Pool: vertical speed of the jump out of the water
local POOL_JUMP_SPEED = 11.0;
-- Pool: a jump is possible, while the body's center is at most this far away from the float depth
local POOL_JUMP_RANGE = 0.5;
-- Deep pool: from this height (m, the size of the water object) a pool is deep, and the speed factor down there
local DEEP_POOL_MIN_HEIGHT = 2.5;
local DEEP_POOL_SPEED_FACTOR = 0.45;
-- Deep pool: the stronger jump only while the feet are at least this deep below the surface (m). Standing on a ledge at the height of
-- the surface (Level30: the ground beside Pool_0 at y 4 still touches the volume) he jumps normal. Before, he kept the 1.5 times jump there.
local DEEP_POOL_SUBMERGED_DEPTH = 1.0;
-- Deep pool: the slow walking (DEEP_POOL_SPEED_FACTOR) as soon as the body center is below the surface. Formerly also only from 1 m
-- depth of the feet: in water up to the chest he walked at full speed.
-- Deep pool without buoyancy (Buoyancy Gravity 0 0 0): share of the land gravity and of the land jump force while the feet are under
-- water. Jump height = (factor jump)^2 / factor gravity = 0.64 / 0.45 = about 1.4 times the land jump (3.7 m -> 5.3 m), but about 1.8 times
-- slower up and down.
local DEEP_POOL_GRAVITY_FACTOR = 0.45;
local DEEP_POOL_JUMP_FACTOR = 0.8;
-- Deep pool: at most this upward speed (m/s) when the body comes up to the surface, as the jump out of a pool (POOL_JUMP_SPEED).
-- The 1.5 times jump from the ground of a low pool (Level30 Pool_0 is 3 m high) plus the lift of the water shot him far out.
local DEEP_POOL_EXIT_SPEED = 11.0;
-- Deep pool: the exit speed is limited while the body center is higher than this below the surface (m).
local DEEP_POOL_EXIT_RANGE = 1.0;
-- Pool: horizontal speed from which the swim sound plays
local POOL_SWIM_SOUND_SPEED = 0.5;

-- Height of the body's center above its position (the position is at the feet)
local BODY_CENTER_HEIGHT = 0.8;
-- Salto time while in the water, high enough to never trigger
local NO_SALTO_TIME = 1000.0;
-- A splash sound is played at most this often per water object (seconds), so a body bobbing at the edge does not spam it
local SPLASH_SOUND_COOLDOWN = 0.4;
-- Watchdog: a swimmer for whom no water volume called reactOnInside for WATCHDOG_TIME seconds is restored, also when the leave
-- callback never came (two touching volumes, a lift out of the water, a teleport). Formerly it compared the body with the box of the
-- water game object (position +- size / 2). The position of a water object is not always its center (origin of the mesh), so the
-- watchdog restored the player in the middle of the water: full speed again, and reactOnInside found no swimmer any more.
local WATCHDOG_TIME = 0.5;

-- State per swimming body, by game object id. Also holds the SET of water volumes the body is in (swimmer.waters, by water id), so that two
-- touching volumes do not restore the values while the body is still in the second one. Formerly a counter: an enter that came twice for
-- the same volume (e.g. at the border of Pool_Shaft and Pool_Top in Level33) left it at 1 after the last leave, the swimmer was never
-- restored, and the player kept the slow water speed for the rest of the level.
local swimmers = {};
-- Last splash sound time per water object id
local lastSplashTimes = {};
-- true, while the player left the sea with the jump key held (see the header), the land jump force waits for the release.
local seaJumpLock = false;
-- The jump forces of the player come from init.lua (PLAYER_JUMP_FORCE on land, PLAYER_WATER_JUMP_FORCE under water), never from the
-- value read when he came in: read while it was still raised, he kept the high jump on land.
local function getLandJumpForce()
    return PLAYER_JUMP_FORCE or 15.0;
end

local function getWaterJumpForce()
    return PLAYER_WATER_JUMP_FORCE or 22.5;
end

local function getLandGravity()
    return Vector3(0, PLAYER_GRAVITY_Y or -29.9, 0);
end
-- Listener of the PlayerDeadEvent, registered once by the first water object that connects (see connect).
local playerDeadListenerId = nil;
-- Running time for the splash cooldown, advanced in update. Several water objects call update, so it runs too fast
-- by that factor, which only shortens the cooldown a bit.
local totalTime = 0.0;
-- Number of connected water objects. Each one calls update, the watchdog advances by dt / waterCount per call, so once per frame.
local waterCount = 0;
-- Bodies that died in the water (onPlayerDead): reactOnInside does not pick up the ragdoll again, until a new reactOnEnter.
local deadVisitors = {};

Water = {}

-- The way the player is in the water right now: "pool", "sea", "deep", "waterfall", or nil (not in the water). For other scripts (Boat.lua:
-- climbing back in, Toucan.lua: no dives at a swimmer).
_G.getPlayerSwimMode = function()
    for id, swimmer in pairs(swimmers) do
        if (PLAYER_NAME == swimmer.name) then
            return swimmer.mode;
        end
    end
    return nil;
end

-- true, while the player swims or walks under water (not under a waterfall, there he only stands in the spray).
_G.isPlayerSwimming = function()
    local mode = _G.getPlayerSwimMode();
    return "pool" == mode or "sea" == mode or "deep" == mode;
end

-- The poisoned sea of Level40, see SEA in init.lua.
local function isSea(waterGameObject)
    return nil ~= SEA and waterGameObject:getTagName() == SEA.tagName;
end

local function getFlowSpeed(waterGameObject)
    local waterVolume = waterGameObject:getWaterVolumeComponent();
    if (nil ~= waterVolume) then
        return waterVolume:getFlowSpeed();
    end
    return 0.0;
end

-- World Y of the water surface at the given X. Uses the moving WaterSurface2D surface if there is one, else the
-- top of the water object.
local function getSurfaceY(waterGameObject, x)
    local waterSurface = waterGameObject:getWaterSurface2DComponent();
    if (nil ~= waterSurface) then
        return waterSurface:getSurfaceHeightAt(x);
    end
    return waterGameObject:getPosition().y + waterGameObject:getSize().y * 0.5;
end

local function playSplashSound(waterGameObject)
    -- Attention: also with a WaterSurface2DComponent. It plays the same sound for hard splashes (fall in), but not below its
    -- minimum strength, so walking in was silent. Both restart the same SimpleSoundComponent, so nothing sounds twice.
    local splashSound = waterGameObject:getSimpleSoundComponentFromName(SPLASH_SOUND_NAME);
    if (nil == splashSound) then
        do return end;
    end

    local id = waterGameObject:getId();
    local lastTime = lastSplashTimes[id];
    if (nil ~= lastTime and totalTime - lastTime < SPLASH_SOUND_COOLDOWN) then
        do return end;
    end
    lastSplashTimes[id] = totalTime;

    splashSound:setActivated(false);
    splashSound:setActivated(true);
end

local function setSwimSound(swimmer, playing)
    if (swimmer.swimSoundPlaying == playing) then
        return;
    end
    swimmer.swimSoundPlaying = playing;

    local swimSound = swimmer.water:getSimpleSoundComponentFromName(SWIM_SOUND_NAME);
    if (nil ~= swimSound) then
        swimSound:setActivated(playing);
    end
end

-- The gravity the water has given a body right now (by id), nil = none (land gravity). Read by AntiGravity.lua: a lift that is left after
-- the water (Level25: the lift carries him out of the pool) must not give back the water gravity it captured when he came in.
-- Global and 'X = X or {}', see init.lua: this script is loaded several times.
WATER_GRAVITY = WATER_GRAVITY or {};

local function setGravityFactor(swimmer, factor)
    -- Only noticeable changes, every call goes to the physics
    if (nil ~= swimmer.gravityFactor and math.abs(swimmer.gravityFactor - factor) < 0.05) then
        return;
    end
    swimmer.gravityFactor = factor;

    local gravity = swimmer.originalGravity;
    local waterGravity = Vector3(gravity.x * factor, gravity.y * factor, gravity.z * factor);
    swimmer.physicsComponent:setGravity(waterGravity);
    if (math.abs(factor - 1.0) < 0.01) then
        WATER_GRAVITY[swimmer.visitor:getId()] = nil;
    else
        WATER_GRAVITY[swimmer.visitor:getId()] = waterGravity;
    end
end

-- true, if the water object has no buoyancy (Buoyancy Gravity 0 0 0): no lift and no drag from the physics.
local function hasNoBuoyancy(waterGameObject)
    local buoyancy = waterGameObject:getPhysicsBuoyancyComponent();
    if (nil == buoyancy) then
        return true;
    end
    local buoyancyGravity = buoyancy:getBuoyancyGravity();
    if (type(buoyancyGravity) == "number") then
        return math.abs(buoyancyGravity) < 0.01;
    end
    return math.abs(buoyancyGravity.x) + math.abs(buoyancyGravity.y) + math.abs(buoyancyGravity.z) < 0.01;
end

local function setSpeedFactor(swimmer, factor)
    swimmer.speedFactor = factor;
    swimmer.physicsComponent:setSpeed(swimmer.originalSpeed * factor);
    swimmer.physicsComponent:setMaxSpeed(swimmer.originalMaxSpeed * factor);
end

-- Called every inside call: if anything else set the speed of the swimmer in the meantime (Lax 2026-11-25: in Level31 he walked
-- fast in the water again, in Level30 not), the water speed is set again. Only a cheap compare per frame, set only on a difference.
local function enforceSpeedFactor(swimmer)
    if (nil == swimmer.speedFactor) then
        return;
    end
    local wantedSpeed = swimmer.originalSpeed * swimmer.speedFactor;
    local wantedMaxSpeed = swimmer.originalMaxSpeed * swimmer.speedFactor;
    if (math.abs(swimmer.physicsComponent:getSpeed() - wantedSpeed) > 0.01 or math.abs(swimmer.physicsComponent:getMaxSpeed() - wantedMaxSpeed) > 0.01) then
        setSpeedFactor(swimmer, swimmer.speedFactor);
    end
end

local function restoreSwimmer(id)
    local swimmer = swimmers[id];
    if (nil == swimmer) then
        return;
    end
    swimmers[id] = nil;
    WATER_GRAVITY[id] = nil;
    local leftSeaJumping = "sea" == swimmer.mode and true == swimmer.inputDevice:isActionDown(NOWA_A_JUMP);
    setSwimSound(swimmer, false);
    swimmer.physicsComponent:setGravity(swimmer.originalGravity);
    swimmer.physicsComponent:setSpeed(swimmer.originalSpeed);
    swimmer.physicsComponent:setMaxSpeed(swimmer.originalMaxSpeed);
    swimmer.playerController:setJumpForce(getLandJumpForce());
    swimmer.playerController:setFallSaltoTime(swimmer.originalFallSaltoTime);
    -- The player: his speed comes from the speed shoes (applySpeedShoes in init.lua), not from what was captured when he came in. The
    -- captured value may already have been a water speed (entered again before the leave of the last volume), then he stayed slow.
    if (PLAYER_NAME == swimmer.name and nil ~= applySpeedShoes) then
        applySpeedShoes(swimmer.visitor);
    end
    swimmer.playerController:setJumpForce(getLandJumpForce());
    if (true == leftSeaJumping) then
        seaJumpLock = true;
        swimmer.playerController:setJumpForce(0);
    end
end

local function countWaters(swimmer)
    local count = 0;
    for waterId, water in pairs(swimmer.waters) do
        count = count + 1;
    end
    return count;
end

-- The player dies in the water: the ragdoll takes over and reactOnLeave is not reliably called for it, so the gravity, the speed and
-- the salto time of the swimmer would stay changed until the level ends. restoreSwimmer is safe to call for a body that is
-- restored already, and the ragdoll in the water is not picked up again (no swimmer entry any more).
Water["onPlayerDead"] = function(eventData)
    for id, _ in pairs(swimmers) do
        deadVisitors[id] = true;
        restoreSwimmer(id);
    end
end

-- Called whenever the body is in water of another kind than before (also on the first inside call)
local function enterMode(swimmer, mode)
    swimmer.mode = mode;
    swimmer.gravityFactor = nil;
    -- Only the deep pool jumps higher, see below.
    swimmer.playerController:setJumpForce(getLandJumpForce());

    if ("waterfall" == mode) then
        setSwimSound(swimmer, false);
        setSpeedFactor(swimmer, WATERFALL_SPEED_FACTOR);
        setGravityFactor(swimmer, WATERFALL_GRAVITY_FACTOR);
    elseif ("sea" == mode) then
        setSpeedFactor(swimmer, SEA.swimSpeedFactor);
        -- The jump out of the sea is the one of updatePool or the boarding (Boat.lua), never the one of the player controller.
        swimmer.playerController:setJumpForce(0);
        -- The first nip comes a moment after falling in, every further one after SEA.biteInterval (Water["update"]).
        swimmer.biteTimer = SEA.firstBiteDelay;
        -- The first nip is the fall out of the boat: SEA.fallDamage (Lax 2026-12-09: 25), then SEA.biteDamage.
        swimmer.fallBitePending = true;
    elseif ("deep" == mode) then
        -- The gravity stays as it is (see the header): the buoyancy lets him sink slowly, an anti gravity field may lift him.
        -- Speed and jump are set in updateDeep, depending on how deep he is.
        setSwimSound(swimmer, false);
        swimmer.submerged = nil;
        swimmer.slowed = nil;
        swimmer.noBuoyancy = hasNoBuoyancy(swimmer.water);
        -- Back from a waterfall or a pool before: the land gravity, updateDeep sets the water gravity again if needed.
        setGravityFactor(swimmer, 1.0);
    else
        setSpeedFactor(swimmer, POOL_SPEED_FACTOR);
    end
end

-- Pool: floats on the surface like a spring, jumps out with jump, swim sound while moving. The sea jumps out higher (jumpSpeed), floats
-- at its own surface (surfaceY, floatDepth) and leaves the jump to the boat while one is in reach (boardingByBoat).
local function updatePool(swimmer, visitor, jumpSpeed, surfaceY, floatDepth, boardingByBoat)
    local position = visitor:getPosition();
    local depth = (surfaceY or getSurfaceY(swimmer.water, position.x)) - (position.y + BODY_CENTER_HEIGHT);
    local depthError = depth - (floatDepth or POOL_FLOAT_DEPTH);

    -- Too deep: the gravity turns upwards, too high (e.g. just jumped in): up to the normal gravity. At the float depth there is none.
    local factor = math.max(-1.0, math.min(1.0, -depthError * POOL_FLOAT_SPRING));
    setGravityFactor(swimmer, factor);

    local floating = math.abs(depthError) < POOL_JUMP_RANGE;

    local jumpDown = swimmer.inputDevice:isActionDown(NOWA_A_JUMP);
    if (true == jumpDown and false == swimmer.jumpWasDown and true == floating and true ~= boardingByBoat) then
        -- A single command, the player controller cannot jump without ground
        local velocity = swimmer.physicsComponent:getVelocity();
        swimmer.physicsComponent:applyRequiredForceForJumpVelocity(Vector3(velocity.x, jumpSpeed or POOL_JUMP_SPEED, 0));
    end
    swimmer.jumpWasDown = jumpDown;

    local velocity = swimmer.physicsComponent:getVelocity();
    setSwimSound(swimmer, floating and math.abs(velocity.x) > POOL_SWIM_SOUND_SPEED);
end

-- Deep pool: slower as soon as the body center is below the surface, the stronger jump (the drag of the water eats most of a normal
-- one) only with the feet DEEP_POOL_SUBMERGED_DEPTH below the surface. On a ledge beside it normal. Coming up, the upward speed is
-- limited to DEEP_POOL_EXIT_SPEED.
local function updateDeep(swimmer, visitor)
    local position = visitor:getPosition();
    local surfaceY = getSurfaceY(swimmer.water, position.x);

    -- The feet below the surface: slow. Formerly the body center: in Level31 he still walked fast. Standing on a ledge at the height of
    -- the surface (feet at the surface) he walks normal.
    local slowed = position.y < surfaceY - 0.1;
    if (slowed ~= swimmer.slowed) then
        swimmer.slowed = slowed;
        setSpeedFactor(swimmer, true == slowed and DEEP_POOL_SPEED_FACTOR or 1.0);
        -- No buoyancy: the water itself is slow (see the header). Gravity and jump together, with the feet under water.
        if (true == swimmer.noBuoyancy) then
            setGravityFactor(swimmer, true == slowed and DEEP_POOL_GRAVITY_FACTOR or 1.0);
            swimmer.playerController:setJumpForce(true == slowed and getLandJumpForce() * DEEP_POOL_JUMP_FACTOR or getLandJumpForce());
        end
    end

    -- With buoyancy: the stronger jump against the drag, only deep enough under water.
    local submerged = surfaceY - position.y >= DEEP_POOL_SUBMERGED_DEPTH;
    if (submerged ~= swimmer.submerged) then
        swimmer.submerged = submerged;
        if (true ~= swimmer.noBuoyancy) then
            swimmer.playerController:setJumpForce(true == submerged and getWaterJumpForce() or getLandJumpForce());
        end
    end

    -- A single command, only while he is too fast.
    local velocity = swimmer.physicsComponent:getVelocity();
    if (velocity.y > DEEP_POOL_EXIT_SPEED and position.y + BODY_CENTER_HEIGHT > surfaceY - DEEP_POOL_EXIT_RANGE) then
        swimmer.physicsComponent:applyRequiredForceForJumpVelocity(Vector3(velocity.x, DEEP_POOL_EXIT_SPEED, 0));
    end
end

-- Creates the swimmer entry (if not there yet) and adds the water volume to it. Called by reactOnEnter, and by reactOnInside when the
-- body is in the water without an entry (restored by the watchdog while a callback was missing), so he never walks at full speed in it.
local function addSwimmer(visitor, playerController, inputDevice, water)
    local id = visitor:getId();
    local swimmer = swimmers[id];
    if (nil == swimmer) then
        local physicsComponent = playerController:getPhysicsComponent();
        -- The player: the speed of the speed shoes (applySpeedShoes in init.lua), not a speed that may still be a water speed.
        if (PLAYER_NAME == visitor:getName() and nil ~= applySpeedShoes) then
            applySpeedShoes(visitor);
        end
        swimmer = {
            name = visitor:getName(),
            visitor = visitor,
            waters = {},
            outsideTime = 0.0,
            physicsComponent = physicsComponent,
            playerController = playerController,
            inputDevice = inputDevice,
            originalGravity = getLandGravity(),
            originalSpeed = physicsComponent:getSpeed(),
            originalMaxSpeed = physicsComponent:getMaxSpeed(),
            originalFallSaltoTime = playerController:getFallSaltoTime(),
            jumpWasDown = inputDevice:isActionDown(NOWA_A_JUMP),
            swimSoundPlaying = false,
            water = water
        };
        swimmers[id] = swimmer;
        playerController:setFallSaltoTime(NO_SALTO_TIME);
    end
    swimmer.waters[water:getId()] = water;
    swimmer.outsideTime = 0.0;
    -- The water entered last is the one the body is in
    swimmer.water = water;
    swimmer.mode = nil;
    return swimmer;
end

Water["connect"] = function(gameObject)
    -- The first water of a new scene: nobody may still swim in the water of the last one (a leave that never came).
    if (0 == waterCount) then
        for id, _ in pairs(swimmers) do
            restoreSwimmer(id);
        end
    end
    waterCount = waterCount + 1;
    local water = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local buoyancy = water:getPhysicsBuoyancyComponent();
    if (nil == buoyancy) then
        log("[Water] Game object '" .. water:getName() .. "' has no PhysicsBuoyancyComponent, so there is no swimming.");
        do return end;
    end

    -- One listener for all water objects of the level (common script), removed in disconnect.
    if (nil == playerDeadListenerId) then
        playerDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.PlayerDeadEvent, Water["onPlayerDead"]);
    end

    buoyancy:reactOnEnter(function(visitorGameObject)
        local visitor = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);
        playSplashSound(water);

        local playerController = visitor:getPlayerControllerJumpNRunComponent();
        local inputDevice = visitor:getInputDeviceComponent();

        -- The water spray of the player (ParticleFxComponent "WaterParticle" in global.scene). Formerly only started by the
        -- contact Player <-> WaterSurface (onPlayerWaterContact in MainGameObject.lua), but no water has the category
        -- WaterSurface, and a buoyancy volume is a trigger without contacts anyway - so it never played.
        local waterParticle = visitor:getParticleFxComponentFromName("WaterParticle");
        if (nil ~= waterParticle) then
            waterParticle:setActivated(false);
            waterParticle:setActivated(true);
        end

        if (nil == playerController or nil == inputDevice) then
            do return end;
        end

        deadVisitors[visitor:getId()] = nil;
        addSwimmer(visitor, playerController, inputDevice, water);

        --log("[Water] '" .. visitor:getName() .. "' entered '" .. water:getName() .. "', gravity y: " .. toString(swimmer.originalGravity.y)
         --   .. ", speed: " .. toString(swimmer.originalSpeed) .. ", in " .. toString(countWaters(swimmer)) .. " water volume(s).");
    end);

    buoyancy:reactOnInside(function(visitorGameObject)
        local visitor = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);
        local id = visitor:getId();
        local swimmer = swimmers[id];
        if (nil == swimmer) then
            if (true == deadVisitors[id]) then
                do return end;
            end
            local playerController = visitor:getPlayerControllerJumpNRunComponent();
            local inputDevice = visitor:getInputDeviceComponent();
            if (nil == playerController or nil == inputDevice) then
                do return end;
            end
            swimmer = addSwimmer(visitor, playerController, inputDevice, water);
        end
        -- Alive for the watchdog
        swimmer.outsideTime = 0.0;
        if (nil == swimmer.waters[water:getId()]) then
            swimmer.waters[water:getId()] = water;
        end

        local mode = "pool";
        if (true == isSea(swimmer.water)) then
            mode = "sea";
        elseif (getFlowSpeed(swimmer.water) > 0.0) then
            mode = "waterfall";
        elseif (swimmer.water:getSize().y >= DEEP_POOL_MIN_HEIGHT) then
            mode = "deep";
        end
        if (swimmer.mode ~= mode) then
            enterMode(swimmer, mode);
        end

        if ("pool" == mode) then
            updatePool(swimmer, visitor);
        elseif ("sea" == mode) then
            updatePool(swimmer, visitor, SEA.jumpSpeed, SEA.surfaceY, SEA.floatDepth, true == _G.boatBoardingReachable);
        elseif ("deep" == mode) then
            updateDeep(swimmer, visitor);
        end
        enforceSpeedFactor(swimmer);
    end);

    buoyancy:reactOnLeave(function(visitorGameObject)
        local visitor = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);
        local id = visitor:getId();
        local swimmer = swimmers[id];
        if (nil == swimmer) then
            do return end;
        end

        swimmer.waters[water:getId()] = nil;
        --log("[Water] '" .. visitor:getName() .. "' left '" .. water:getName() .. "', still in " .. toString(countWaters(swimmer)) .. " water volume(s).");
        if (0 == countWaters(swimmer)) then
            restoreSwimmer(id);
        else
            -- Still in the other volume: that one is the water now.
            for waterId, otherWater in pairs(swimmer.waters) do
                swimmer.water = otherWater;
                swimmer.mode = nil;
                break;
            end
        end
    end);
end

Water["disconnect"] = function()
    -- The player lives in the global scene and survives the level, so nothing of the water may stick to him
    for id, _ in pairs(swimmers) do
        restoreSwimmer(id);
    end
    lastSplashTimes = {};
    deadVisitors = {};
    seaJumpLock = false;
    waterCount = math.max(0, waterCount - 1);

    if (nil ~= playerDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(playerDeadListenerId);
        playerDeadListenerId = nil;
    end
end

Water["update"] = function(dt)
    totalTime = totalTime + dt;

    -- Out of the water the player always jumps with PLAYER_JUMP_FORCE (a single command, only if it differs). The gravity is not checked
    -- here: the lifts (AntiGravity.lua) change it too.
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil ~= player and nil == swimmers[player:getId()]) then
        local playerController = player:getPlayerControllerJumpNRunComponent();
        if (true == seaJumpLock) then
            local inputDevice = player:getInputDeviceComponent();
            if (nil == inputDevice or false == inputDevice:isActionDown(NOWA_A_JUMP)) then
                seaJumpLock = false;
            end
        end
        local wantedJumpForce = getLandJumpForce();
        if (true == seaJumpLock) then
            wantedJumpForce = 0;
        end
        if (nil ~= playerController and math.abs(playerController:getJumpForce() - wantedJumpForce) > 0.01) then
            playerController:setJumpForce(wantedJumpForce);
        end
    end

    -- The watchdog (see WATCHDOG_TIME): reactOnInside sets outsideTime to 0. Every water object calls update, hence dt / waterCount.
    local step = dt / math.max(1, waterCount);
    local goneSwimmerIds = {};
    for id, swimmer in pairs(swimmers) do
        -- Lax 2026-12-07: a water volume that does not exist any more (the last scene: he left Level29 through its exit under water) never
        -- calls leave. Without any volume left he is out of the water at once.
        for waterId, water in pairs(swimmer.waters) do
            if (nil == AppStateManager:getGameObjectController():getGameObjectFromId(waterId)) then
                swimmer.waters[waterId] = nil;
            end
        end
        if (0 == countWaters(swimmer)) then
            table.insert(goneSwimmerIds, id);
        end
    end
    for i = 1, #goneSwimmerIds do
        restoreSwimmer(goneSwimmerIds[i]);
    end
    for id, swimmer in pairs(swimmers) do
        -- The poisoned sea nips the player (hurtPlayerByPoison lives in PrehistoricLax.lua). Not counted while he can not be hurt: the
        -- next nip comes then right after the i-frames.
        if ("sea" == swimmer.mode and PLAYER_NAME == swimmer.name and nil ~= swimmer.biteTimer) then
            swimmer.biteTimer = swimmer.biteTimer - step;
            if (swimmer.biteTimer <= 0 and nil ~= hurtPlayerByPoison) then
                local damage = SEA.biteDamage;
                if (true == swimmer.fallBitePending and nil ~= SEA.fallDamage) then
                    damage = SEA.fallDamage;
                end
                if (true == hurtPlayerByPoison(damage)) then
                    swimmer.fallBitePending = false;
                    swimmer.biteTimer = SEA.biteInterval;
                    local biteSound = swimmer.water:getSimpleSoundComponentFromName(SEA.biteSoundName);
                    if (nil ~= biteSound) then
                        biteSound:setActivated(false);
                        biteSound:setActivated(true);
                    end
                end
            end
        end
        swimmer.outsideTime = swimmer.outsideTime + step;
        if (swimmer.outsideTime >= WATCHDOG_TIME) then
            restoreSwimmer(id);
        end
    end
end
