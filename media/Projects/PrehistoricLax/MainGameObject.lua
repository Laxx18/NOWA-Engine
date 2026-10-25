module("MainGameObject", package.seeall);
-- Scene: Level1

require("init");

local mainGameObject = nil;
local explorationMap = nil;
local inputDeviceComp = nil;
local playerController = nil;

-- The spring the player stands on, see onPlayerSpringContact. restY is the height of the spring at the first contact, minY the deepest
-- point it was pressed to.
local SpringLaunch = { spring = nil, contactTimer = 0, restY = 0, minY = 0, compressing = false, cooldown = 0 };

local timeSinceLastToggle = 1;

MainGameObject = {}

MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    explorationMap = mainGameObject:getExplorationMapComponent();

    local prehistoricLax = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    inputDeviceComp = prehistoricLax:getInputDeviceComponent();
    playerController = prehistoricLax:getPlayerControllerJumpNRunComponent();
    resetSpringLaunch();
    SpringLaunch.cooldown = 0;

    timeSinceLastToggle = 1;

    -- This script is connected BEFORE PrehistoricLax.lua, so the world is already in its final state when
    -- the player starts and collects its points of interest.
    Session.isRespawning = false;

    -- Once per run, in the real game: the newest save game is loaded. That replaces the scene, so
    -- nothing else is to be done here. The connect of the scene that follows does the rest.
    if (true == loadGameOnStart()) then
        do return end;
    end

    -- After a save game was loaded (or a new run started) the map takes over the explored cells of the global values.
    -- The MiniMapModule is empty after a restart or the menu. See applyExplorationState in init.lua.
    applyExplorationState(explorationMap);

    -- The attributes of the player live on this game object. A global value that is already there wins:
    -- that is the running game or a save game that has just been loaded.
    pullPlayerAttributesFromProgress(mainGameObject:getAttributesComponent());

    -- Taken items are gone for good.
    applyWorldState();

    -- Pulled levers stay pulled. Only in the real game: isLeverPulled is always false in the editor, so
    -- the lever stays switchable while the boss is tested.
    applyPulledLevers();
end

MainGameObject["disconnect"] = function()
    -- Hand the current values over to the next scene. Skipped while the dead player respawns: there the
    -- values either come from the save game or are reset completely, and the dead player must not overwrite
    -- them.
    if (false == Session.isRespawning) then
        pushPlayerAttributesToProgress(mainGameObject:getAttributesComponent());
    end

    AppStateManager:getGameObjectController():undoAll();
end

MainGameObject["update"] = function(dt)
    updateSpringLaunch(dt);

    if (timeSinceLastToggle > 0) then
        timeSinceLastToggle = timeSinceLastToggle - dt;
    elseif inputDeviceComp:isActionDown(NOWA_A_MAP) then
        explorationMap:toggleFullMap();
        timeSinceLastToggle = 1;
    end
end

MainGameObject["onPlayerWaterContact"] = function(gameObject0, gameObject1, contact)
     local player = nil;
    
    gameObject0 = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    gameObject1 = AppStateManager:getGameObjectController():castGameObject(gameObject1);
    
    if (gameObject1:getCategory() == "Player") then
        player = gameObject1;
    else
        player = gameObject0;
    end
    
    local waterParticle = player:getParticleFxComponentFromName("WaterParticle");
    --waterParticle:setGlobalPosition(player:getPosition());
    
    if (player:getPhysicsActiveComponent():getForce().x > 0.1) then
        --if (waterParticle:isPlaying() == false or waterParticle:isActivated() == false) then
            waterParticle:setActivated(true);
        --end
    end
end

-- PhysicsMaterialComponent Player/Spring (global.scene). Only remembers the spring the player stands on, the throw itself is done in
-- updateSpringLaunch: here it is too early, the spring has not been pressed yet. Called for every contact point, so it must stay cheap.
MainGameObject["onPlayerSpringContact"] = function(gameObject0, gameObject1, contact)
    gameObject0 = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    gameObject1 = AppStateManager:getGameObjectController():castGameObject(gameObject1);

    local player = gameObject0;
    local spring = gameObject1;
    if (gameObject0:getCategory() == "Spring") then
        player = gameObject1;
        spring = gameObject0;
    end

    if (player:getName() ~= PLAYER_NAME or SpringLaunch.cooldown > 0) then
        do return end;
    end

    -- Only standing on it counts, not touching it from the side or from below
    if (player:getPosition().y < spring:getPosition().y) then
        do return end;
    end

    if (SpringLaunch.spring ~= spring) then
        SpringLaunch.spring = spring;
        SpringLaunch.restY = spring:getPosition().y;
        SpringLaunch.minY = SpringLaunch.restY;
        SpringLaunch.compressing = false;
    end
    SpringLaunch.contactTimer = SPRING_CONTACT_HOLD;
end

function resetSpringLaunch()
    SpringLaunch.spring = nil;
    SpringLaunch.contactTimer = 0;
    SpringLaunch.compressing = false;
end

-- The spring is pressed down by the landing player (passive slider with spring). As soon as it turns back up, the player is thrown
-- upwards, the deeper it was pressed, the higher. A physics elasticity does not work for the player: the player controller sends its own
-- velocity every frame. The throw goes through applyRequiredForceForJumpVelocity, exactly like a normal jump.
function updateSpringLaunch(dt)
    if (SpringLaunch.cooldown > 0) then
        SpringLaunch.cooldown = SpringLaunch.cooldown - dt;
    end

    local spring = SpringLaunch.spring;
    if (nil == spring) then
        do return end;
    end

    SpringLaunch.contactTimer = SpringLaunch.contactTimer - dt;
    local springPhysics = spring:getPhysicsActiveComponent();
    if (SpringLaunch.contactTimer <= 0 or nil == springPhysics or nil == playerController) then
        resetSpringLaunch();
        do return end;
    end

    local springY = spring:getPosition().y;
    if (springY < SpringLaunch.minY) then
        SpringLaunch.minY = springY;
    end

    local springVelocityY = springPhysics:getVelocity().y;
    if (springVelocityY < -SPRING_MIN_COMPRESS_SPEED) then
        SpringLaunch.compressing = true;
        do return end;
    end

    -- Still going down slowly, or never pressed at all
    if (false == SpringLaunch.compressing or springVelocityY < 0) then
        do return end;
    end

    -- Turned back up: the spring is fully pressed, now the throw.
    local depth = SpringLaunch.restY - SpringLaunch.minY;
    resetSpringLaunch();
    SpringLaunch.cooldown = SPRING_COOLDOWN;

    if (depth < SPRING_MIN_DEPTH or false == playerController:isInState("WalkingStateJumpNRun")) then
        do return end;
    end

    local launchSpeed = SPRING_LAUNCH_SPEED_MIN + depth * SPRING_LAUNCH_SPEED_PER_METER;
    if (launchSpeed > SPRING_LAUNCH_SPEED_MAX) then
        launchSpeed = SPRING_LAUNCH_SPEED_MAX;
    end

    local playerPhysics = playerController:getPhysicsComponent();
    playerPhysics:applyRequiredForceForJumpVelocity(Vector3(playerPhysics:getVelocity().x, launchSpeed, 0));

    -- Optional: a SimpleSoundComponent named "Spring" on the spring game object (e.g. spring.wav)
    local springSound = spring:getSimpleSoundComponentFromName("Spring");
    if (nil ~= springSound) then
        springSound:setActivated(false);
        springSound:setActivated(true);
    end

    log("[MainGameObject] Spring launch, depth: " .. toString(depth) .. " speed: " .. toString(launchSpeed));
end
