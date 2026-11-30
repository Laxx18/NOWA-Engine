module("Pterodactyl2", package.seeall);
-- Scene: Level30, Level31
--
-- The RED pterodactyl (datablock Pterodactyl2, TagName Pterodactyl2): smaller and weaker than the boss of Level1. A bomber:
--
--   PatrolState    flies its waypoints for ever, one after the other and from the last one back to the first one (with two
--                  waypoints: back and forth). The waypoints are Node game objects placed in the editor and named after it with a
--                  number: "Pterodactyl2_0_0", "Pterodactyl2_0_1", ... (like the ToucanUp). Without them: its start x
--                  +- PTERODACTYL2.patrolHalfWidth at its start height.
--                  When the player is BELOW it (eggDropHalfWidth to the side, eggDropMinHeight..eggDropMaxHeight below), it slows
--                  down to eggDropSpeed and drops eggs (its SpawnComponent, the hidden "Egg" of the scene). Then it flies on.
--
-- One blow is enough (EnemyProfiles.Pterodactyl2, energy below one hit): it falls down (ragdoll). It does not hurt by touch, only
-- its eggs do (EnemyProfiles.Egg). It does not fly away any more: before, it flew out over the edge of the level and got stuck in
-- the corner up right.
-- All values come from PTERODACTYL2 in init.lua. Every red pterodactyl runs its own copy of this script (common script, own module per
-- game object). The states are the states of the AiLuaComponent (FlyMode true), start state PatrolState (WaitState still works).

require("init");

-- Everything of this bird lives in this one table (Lua 5.1: at most 60 upvalues per function).
local bird = {};
local config = nil;

Pterodactyl2 = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function clampValue(value, minimum, maximum)
    return math.max(minimum, math.min(maximum, value));
end

local function setSound(name, active)
    local sound = bird.gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

local function getPosition()
    return bird.physicsActive:getPosition();
end

-- Every flight target goes through here, so it never ends up inside the walls.
local function arenaPosition(x, y)
    return Vector3(clampValue(x, config.minX, config.maxX), clampValue(y, config.minY, config.maxY), config.z);
end

local function blend(animationId, blendTime)
    if (true ~= bird.registeredClips[animationId] or bird.currentClip == animationId) then
        return;
    end
    bird.currentClip = animationId;
    bird.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.2, true);
end

-- See flyTo in Pterodactyl.lua: the observer only raises a flag, update calls the handler one frame later.
local function flyTo(waypoints, speed, handler)
    bird.ragDoll:setSpeed(speed);
    bird.currentSpeed = speed;
    bird.movingBehavior:getPath():clear();
    for i = 1, #waypoints do
        bird.movingBehavior:getPath():addWayPoint(waypoints[i]);
    end
    bird.goalReachedHandler = handler;
    bird.stateBehavior = BehaviorType.FOLLOW_PATH_2D;
    bird.movingBehavior:setBehavior(bird.stateBehavior);
end

-- The speed only, the path stays as it is.
local function setFlightSpeed(speed)
    if (bird.currentSpeed ~= speed) then
        bird.currentSpeed = speed;
        bird.ragDoll:setSpeed(speed);
    end
end

-- The player is below it: eggDropHalfWidth to the side and eggDropMinHeight..eggDropMaxHeight lower.
local function isPlayerBelow()
    local delta = getPosition() - bird.player:getPosition();
    return math.abs(delta.x) <= config.eggDropHalfWidth and delta.y >= config.eggDropMinHeight and delta.y <= config.eggDropMaxHeight;
end

local function setDropping(active)
    if (bird.isDropping == active) then
        return;
    end
    bird.isDropping = active;
    if (true == active) then
        local intervals = config.eggIntervalMS;
        bird.spawn:setIntervalMS(intervals[getDifficulty()] or intervals[DIFFICULTY_NORMAL] or 700);
        bird.spawn:setLifeTimeMS(config.eggLifeTimeMS);
        setFlightSpeed(config.eggDropSpeed);
    else
        setFlightSpeed(config.patrolSpeed);
    end
    bird.spawn:setActivated(active);
end

-- Its waypoints: Node game objects named "<name of the bird>_<number>", sorted by the number (see findPatrolPoints in Toucan.lua).
-- Attention: getGameObjectsFromNamePrefix is a wildcard match of the WHOLE name, hence the "*". Its table starts at index 0, so
-- pairs() and not a numeric loop.
local function findPatrolPoints()
    local gameObjectController = AppStateManager:getGameObjectController();
    local name = bird.gameObject:getName();
    local prefix = name .. "_";
    local numbered = {};

    local candidates = gameObjectController:getGameObjectsFromNamePrefix(prefix .. "*");
    for key, object in pairs(candidates) do
        local node = gameObjectController:castGameObject(object);
        local suffix = string.sub(node:getName(), string.len(prefix) + 1);
        if (nil ~= string.match(suffix, "^%d+$")) then
            local position = node:getPosition();
            numbered[#numbered + 1] = { number = tonumber(suffix), position = arenaPosition(position.x, position.y) };
        end
    end
    table.sort(numbered, function(a, b) return a.number < b.number; end);

    bird.patrolPoints = {};
    for i = 1, #numbered do
        bird.patrolPoints[i] = numbered[i].position;
    end

    -- One waypoint alone is no flight: the distances then.
    if (#bird.patrolPoints < 2) then
        local startPosition = bird.gameObject:getPosition();
        bird.patrolPoints = {};
        bird.patrolPoints[1] = arenaPosition(startPosition.x - config.patrolHalfWidth, startPosition.y);
        bird.patrolPoints[2] = arenaPosition(startPosition.x + config.patrolHalfWidth, startPosition.y);
    end

    log("[Pterodactyl2] " .. name .. " flies " .. #bird.patrolPoints .. " waypoints");
end

-- One round over all waypoints, starting at the waypoint after patrolIndex. It ends at patrolIndex again, then the next round.
local function patrolRound()
    local points = bird.patrolPoints;
    local count = #points;
    local waypoints = {};
    for i = 1, count do
        waypoints[i] = points[(bird.patrolIndex + i - 1) % count + 1];
    end
    local speed = config.patrolSpeed;
    if (true == bird.isDropping) then
        speed = config.eggDropSpeed;
    end
    flyTo(waypoints, speed, function()
        patrolRound();
    end);
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent. Start state PatrolState.
---------------------------------------------------------------------------------------------------

PatrolState = {}

PatrolState["enter"] = function(gameObject)
    setSound("Fly", true);
    blend(AnimationBlender.ANIM_WALK_NORTH, 0.2);
    -- Starts with the waypoint nearest to it.
    local position = getPosition();
    local nearest = 1;
    local nearestDistance = nil;
    for i = 1, #bird.patrolPoints do
        local distance = bird.patrolPoints[i]:distance(position);
        if (nil == nearestDistance or distance < nearestDistance) then
            nearest = i;
            nearestDistance = distance;
        end
    end
    bird.patrolIndex = nearest - 1;
    patrolRound();
end

PatrolState["execute"] = function(gameObject, dt)
    if (true == bird.isDead or bird.stunTimer > 0) then
        setDropping(false);
        do return end;
    end
    local playerBelow = isPlayerBelow();
    if (true == playerBelow and false == bird.isDropping) then
        playSound("Roar");
    end
    setDropping(playerBelow);
end

PatrolState["exit"] = function(gameObject)
    setDropping(false);
end

-- Older scenes start in WaitState: it only hands over to PatrolState (never change the state in the enter of the start state).
WaitState = {}

WaitState["execute"] = function(gameObject, dt)
    if (true == bird.isDead or bird.stunTimer > 0) then
        do return end;
    end
    bird.ai:changeState(PatrolState);
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

local function resetBird()
    bird = {};
    bird.isDead = false;
    bird.stunTimer = 0;
    bird.isDropping = false;
    bird.currentSpeed = nil;
    bird.patrolPoints = {};
    bird.patrolIndex = 0;
    bird.hasReachedGoal = false;
    bird.goalReachedHandler = nil;
    bird.stateBehavior = nil;
    bird.registeredClips = {};
    bird.currentClip = nil;
end

-- PTERODACTYL2 with the box of the current scene (PTERODACTYL2.arenas), if it has one. A copy, the table in init.lua stays as it is.
local function buildConfig()
    local arena = nil;
    if (nil ~= PTERODACTYL2.arenas) then
        arena = PTERODACTYL2.arenas[Core:getSceneName() or ""];
    end
    if (nil == arena) then
        return PTERODACTYL2;
    end

    local result = {};
    for key, value in pairs(PTERODACTYL2) do
        result[key] = value;
    end
    for key, value in pairs(arena) do
        result[key] = value;
    end
    return result;
end

Pterodactyl2["connect"] = function(gameObject)
    resetBird();
    config = buildConfig();

    bird.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    bird.id = bird.gameObject:getId();
    bird.profile = getEnemyProfile(bird.gameObject:getTagName());
    bird.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    bird.ragDoll = bird.gameObject:getPhysicsRagDollComponentV2();
    bird.physicsActive = bird.gameObject:getPhysicsActiveComponent();

    -- The eggs that still fall when it dies must not vanish in mid air, see Pterodactyl.lua.
    bird.spawn = bird.gameObject:getSpawnComponent();
    bird.spawn:setKeepAliveSpawnedGameObjects(true);
    bird.spawn:setActivated(false);

    bird.energyBar = bird.gameObject:getValueBarComponent();
    setupEnemyEnergyBar(bird.energyBar, bird.profile);

    bird.animationBlender = bird.gameObject:getAnimationComponentV2():getAnimationBlender();
    local clips =
    {
        { AnimationBlender.ANIM_IDLE_1, "Hovering" },
        { AnimationBlender.ANIM_WALK_NORTH, "Flap_InPlace" },
        { AnimationBlender.ANIM_WALK_SOUTH, "Fly_Up_InPlace" },
        { AnimationBlender.ANIM_RUN, "Glide_InPlace" },
        { AnimationBlender.ANIM_TAKE_DAMAGE, "Air_Damage_Light" }
    };
    for i = 1, #clips do
        bird.animationBlender:registerAnimation(clips[i][1], clips[i][2]);
        bird.registeredClips[clips[i][1]] = true;
    end

    bird.ai = bird.gameObject:getAiLuaComponent();
    bird.movingBehavior = bird.ai:getMovingBehavior();
    bird.movingBehavior:setGoalRadius(config.goalRadius);
    bird.movingBehavior:setStuckCheckTime(0);
    bird.movingBehavior:setAutoOrientation(true);
    bird.movingBehavior:setRotationSpeed(config.rotationSpeed);
    bird.ai:reactOnPathGoalReached(function()
        bird.hasReachedGoal = true;
    end);

    findPatrolPoints();

    setSound("Fly", false);

    bird.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Pterodactyl2["onEnemyHit"]);
    bird.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Pterodactyl2["onEnemyDead"]);
end

Pterodactyl2["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyDeadListenerId);
    if (nil ~= bird.gameObject) then
        setSound("Fly", false);
        bird.spawn:setActivated(false);
    end
    resetBird();
    config = nil;
end

-- Only if a stronger player profile ever lets it survive a blow: thrown back, then it patrols on.
Pterodactyl2["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= bird.id or true == bird.isDead) then
        do return end;
    end
    playSound("Hurt");
    blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
    setDropping(false);
    bird.movingBehavior:setBehavior(BehaviorType.NONE);
    bird.ragDoll:applyRequiredForceForJumpVelocity(Vector3(eventData["hitDirection"].x * config.hitKnockbackHorizontal, config.hitKnockbackUp, 0));
    bird.stunTimer = config.hitStunTime;
end

Pterodactyl2["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= bird.id or true == bird.isDead) then
        do return end;
    end
    bird.isDead = true;
    bird.spawn:setActivated(false);
    bird.movingBehavior:setBehavior(BehaviorType.NONE);
    setSound("Fly", false);
    playSound("Death");

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end
    -- It flies with a gravity of zero: the corpse would hang in the air.
    bird.ragDoll:setGravity(Vector3(0, -16.9, 0));
    bird.ragDoll:setState("Ragdolling");
    local knockbackFactor = getKnockbackFactor(eventData);
    bird.ragDoll:applyRequiredForceForJumpVelocity(Vector3(directionX * bird.profile.deathKnockbackHorizontal * knockbackFactor, bird.profile.deathKnockbackUp * knockbackFactor, 0));
    AppStateManager:getGameObjectController():deleteDelayedGameObject(bird.id, bird.profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Pterodactyl2["update"] = function(dt)
    if (nil == bird.gameObject or true == bird.isDead) then
        do return end;
    end

    -- After a knockback it starts its round again.
    if (bird.stunTimer > 0) then
        bird.stunTimer = bird.stunTimer - dt;
        if (bird.stunTimer <= 0) then
            bird.stunTimer = 0;
            bird.currentClip = nil;
            blend(AnimationBlender.ANIM_WALK_NORTH, 0.2);
            patrolRound();
        end
        do return end;
    end

    if (true == bird.hasReachedGoal) then
        bird.hasReachedGoal = false;
        local handler = bird.goalReachedHandler;
        bird.goalReachedHandler = nil;
        if (nil ~= handler) then
            handler();
        end
    end
end
