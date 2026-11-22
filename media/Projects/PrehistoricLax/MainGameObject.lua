module("MainGameObject", package.seeall);
-- Scene: Global!

require("init");

local mainGameObject = nil;
local explorationMap = nil;
local enemyDeadListenerId = nil;

-- Danger steps that have already released their trap in this scene, keyed by game object id. The trap is set again
-- every time the scene is loaded (the stone is back on its platform then).
local releasedDangerSteps = {};

-- Enemies that are dead already (stone or cudgel), keyed by game object id. A stone rolling over a corpse must not
-- kill it a second time.
local deadEnemies = {};

-- Diagnosis of the trap: after the release the angle of the platform is logged for a few seconds ("[Trap]" in the log).
local trapWatchPlatform = nil;
local trapWatchTimer = 0;
local trapWatchLogTimer = 0;

-- An already found geocache of this scene is shown in the first update, see revealFoundGeocaches in init.lua.
local geocacheRevealPending = false;

MainGameObject = {}

MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    explorationMap = mainGameObject:getExplorationMapComponent();
    releasedDangerSteps = {};
    deadEnemies = {};
    trapWatchPlatform = nil;
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, MainGameObject["onEnemyDead"]);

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

    -- Levels whose mysteries are all solved get their green border, also after loading a save game. See LEVEL_MYSTERIES in init.lua.
    updateLevelMysteries();

    -- A marker of the player in the right cell of the map reveals a geocache (GEOCACHES in init.lua). The map calls this on the
    -- logic thread, whenever an own marker has been set or changed.
    explorationMap:reactOnUserMarkerSet(function(sceneName, cellX, cellY, label)
        checkGeocacheMarker(explorationMap, sceneName, cellX, cellY, label);
    end);
    geocacheRevealPending = true;

    -- The attributes of the player live in Lua, the running game keeps them. A new run, a loaded save game or a test start in the editor
    -- puts them in place, see pullPlayerAttributesFromProgress in init.lua.
    pullPlayerAttributesFromProgress();

    -- Taken items are gone for good.
    applyWorldState();

    -- Pulled levers stay pulled. Only in the real game: isLeverPulled is always false in the editor, so
    -- the lever stays switchable while the boss is tested.
    applyPulledLevers();
end

MainGameObject["disconnect"] = function()
    if (nil ~= enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        enemyDeadListenerId = nil;
    end
    releasedDangerSteps = {};
    deadEnemies = {};
    trapWatchPlatform = nil;
    geocacheRevealPending = false;
    GeocacheRevealRequested = false;

    -- The attributes are not handed over anymore: they live in Lua and go on in the next scene by themselves, see init.lua.

    AppStateManager:getGameObjectController():undoAll();
end

MainGameObject["update"] = function(dt)
    -- The full map is opened and operated by the player, see MapState in PrehistoricLax.lua.

    -- GeocacheRevealRequested (global, init.lua): a geocache of this scene has just been found on the map, see checkGeocacheMarker.
    if (true == geocacheRevealPending or true == GeocacheRevealRequested) then
        geocacheRevealPending = false;
        GeocacheRevealRequested = false;
        revealFoundGeocaches();
    end

    if (nil ~= trapWatchPlatform) then
        trapWatchTimer = trapWatchTimer - dt;
        trapWatchLogTimer = trapWatchLogTimer - dt;
        if (trapWatchLogTimer <= 0) then
            trapWatchLogTimer = 0.25;
            local roll = trapWatchPlatform:getOrientation():getRoll(true):valueDegrees();
            local position = trapWatchPlatform:getPosition();
            log("[Trap] " .. trapWatchPlatform:getName() .. " roll: " .. toString(roll) .. " position: " .. toString(position.x) .. ", " .. toString(position.y));
        end
        if (trapWatchTimer <= 0) then
            trapWatchPlatform = nil;
        end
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
    waterParticle:setGlobalPosition(player:getPosition());
    
    if (player:getPhysicsActiveComponent():getForce().x > 0.1) then
        if (waterParticle:isPlaying() == false or waterParticle:isActivated() == false) then
            waterParticle:setActivated(true);
        end
    end
end

MainGameObject["onEnemyDead"] = function(eventData)
    deadEnemies[eventData["enemyId"]] = true;
end

-- The player steps on a trap step (Category Trap). Attention: not Category Mechanics, Player/Mechanics is not collideable
-- (the player walks through levers), so Newton never reports a contact there.
-- Attention: ContactFunctionName, not ContactOnceFunctionName. "Contact once" is an IMPACT callback, GenericContactCallback only
-- calls it above a normal speed of 3 m/s - walking onto the step never reaches that. The contact callback comes every time the
-- contact is recalculated, releasedDangerSteps makes the release happen once.
-- The step's game object ReferenceId is the Id of the TiltPlatform. Its hinge is active from the start with limits
-- 0..0 - an inactive joint would leave a free body, and the heavy stone would push it down. See the trap in init.lua.
MainGameObject["onPlayerTrapContact"] = function(gameObject0, gameObject1, contact)
    local step = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    if (step:getCategory() == "Player") then
        step = AppStateManager:getGameObjectController():castGameObject(gameObject1);
    end

    if (step:getTagName() ~= DANGER_STEP_TAG_NAME) then
        do return end;
    end

    local stepId = step:getId();
    if (true == releasedDangerSteps[stepId]) then
        do return end;
    end
    releasedDangerSteps[stepId] = true;

    -- Attention: getReferenceId() and getId() already return strings (Lua would mangle 10 digit numbers), toString() has no
    -- overload for a string and the error ended this function before the platform was released.
    log("[Trap] Player stepped on " .. step:getName() .. " (ReferenceId " .. step:getReferenceId() .. ")");

    local stepSound = step:getSimpleSoundComponent();
    if (nil ~= stepSound) then
        stepSound:setActivated(true);
    end

    local platform = AppStateManager:getGameObjectController():getGameObjectFromId(step:getReferenceId());
    if (nil == platform) then
        log("[MainGameObject] Danger step " .. step:getName() .. " has no platform: its ReferenceId must be the Id of the TiltPlatform.");
        do return end;
    end

    local hinge = platform:getJointHingeComponent();
    if (nil ~= hinge) then
        hinge:setLimitsEnabled(true);
        hinge:setMinMaxAngleLimit(Degree(-TILT_PLATFORM_ANGLE), Degree(TILT_PLATFORM_ANGLE));
        log("[Trap] Released " .. platform:getName() .. ", hinge limits now: " .. toString(hinge:getMinAngleLimit():valueDegrees()) .. " .. " .. toString(hinge:getMaxAngleLimit():valueDegrees()));
    else
        log("[Trap] " .. platform:getName() .. " has no JointHingeComponent!");
    end
    trapWatchPlatform = platform;
    trapWatchTimer = 3.0;
    trapWatchLogTimer = 0;

    -- Platform and stone lie still and Newton has put them to sleep: new limits alone do not wake a body. One single omega
    -- (not latched, unlike applyOmegaForce) wakes the platform and tips it, the stone wakes up through the contact.
    local platformPhysics = platform:getPhysicsActiveComponent();
    if (nil ~= platformPhysics) then
        platformPhysics:setOmegaVelocity(Vector3(0, 0, TILT_PLATFORM_KICK));
    end
end

-- The rolling stone hits an enemy: dead at once, like the last blow of the cudgel (see WeaponStick.lua). Bosses are not
-- killed by a trap, the stone just bounces off. The same for the mine cart (TagName Cart, Level23), when it races into the enemy fast
-- enough, see isDeadlyCart in init.lua.
MainGameObject["onDangerEnemyContact"] = function(gameObject0, gameObject1, contact)
    local stone = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    local enemy = AppStateManager:getGameObjectController():castGameObject(gameObject1);
    if (stone:getCategory() == "Enemy") then
        stone, enemy = enemy, stone;
    end

    if (false == isDeadlyStone(stone, enemy) and false == isDeadlyCart(stone, enemy)) then
        do return end;
    end

    local enemyId = enemy:getId();
    if (true == deadEnemies[enemyId] or true == isBossTagName(enemy:getTagName())) then
        do return end;
    end
    -- Right away, not only when the event arrives: the contact fires again in the next physics frames.
    deadEnemies[enemyId] = true;

    -- BehaviorType.NONE, not STOP, see WeaponStick.lua.
    -- Attention: a path follow component, which was never activated (the frog only keeps its waypoints in it), has no moving behavior.
    local pathFollowComponent = enemy:getAiPathFollowComponent();
    if (nil ~= pathFollowComponent) then
        local movingBehavior = pathFollowComponent:getMovingBehavior();
        if (nil ~= movingBehavior) then
            movingBehavior:setBehavior(BehaviorType.NONE);
        end
    end

    local directionX = 1;
    if (stone:getPhysicsActiveComponent():getVelocity().x < 0) then
        directionX = -1;
    end

    log("[MainGameObject] " .. enemy:getName() .. " crushed by " .. stone:getName() .. " (" .. stone:getTagName() .. ")");

    local eventData = {};
    eventData["enemyId"] = enemyId;
    eventData["enemyTagName"] = enemy:getTagName();
    eventData["hitDirection"] = Vector3(directionX, 0, 0);
    eventData["knockbackFactor"] = 1.0;
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyDeadEvent, eventData);
end
