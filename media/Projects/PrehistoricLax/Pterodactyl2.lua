module("Pterodactyl2", package.seeall);
-- Scene: Level30
--
-- The RED pterodactyl (datablock Pterodactyl2, TagName Pterodactyl2): smaller and weaker than the boss of Level1. A bomber:
--
--   WaitState      hovers at its place, until the player comes within triggerDistanceX / triggerDistanceY.
--   ApproachState  flies over the player.
--   BombState      sweeps back and forth above the player and drops eggs (its SpawnComponent, the hidden "Egg" of the scene) for
--                  eggDropTime seconds.
--   FleeState      flies away out of the level and is gone (deleted). It does not come back.
--
-- One blow is enough (EnemyProfiles.Pterodactyl2, energy below one hit): it falls down (ragdoll). It does not hurt by touch, only
-- its eggs do (EnemyProfiles.Egg).
-- All values come from PTERODACTYL2 in init.lua. Every red pterodactyl runs its own copy of this script (common script, own module per
-- game object). The states are the states of the AiLuaComponent (FlyMode true), start state WaitState, like Pterodactyl.lua.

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

-- Every flight target goes through here, so it never ends up inside the walls (the flight out of the level does not, see FleeState).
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
    bird.movingBehavior:getPath():clear();
    for i = 1, #waypoints do
        bird.movingBehavior:getPath():addWayPoint(waypoints[i]);
    end
    bird.goalReachedHandler = handler;
    bird.stateBehavior = BehaviorType.FOLLOW_PATH_2D;
    bird.movingBehavior:setBehavior(bird.stateBehavior);
end

-- STOP latches a velocity of zero, so it really stands still in the air.
local function hover()
    bird.goalReachedHandler = nil;
    bird.stateBehavior = BehaviorType.STOP;
    bird.movingBehavior:setBehavior(bird.stateBehavior);
end

local function isPlayerNear(distanceX, distanceY)
    local delta = bird.player:getPosition() - getPosition();
    return math.abs(delta.x) <= distanceX and math.abs(delta.y) <= distanceY;
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent. Start state WaitState.
---------------------------------------------------------------------------------------------------

WaitState = {}

WaitState["enter"] = function(gameObject)
    hover();
    blend(AnimationBlender.ANIM_IDLE_1, 0.3);
end

WaitState["execute"] = function(gameObject, dt)
    if (true == bird.isDead or bird.stunTimer > 0) then
        do return end;
    end
    if (true == isPlayerNear(config.triggerDistanceX, config.triggerDistanceY)) then
        bird.ai:changeState(ApproachState);
    end
end

---------------------------------------------------------------------------------------------------

ApproachState = {}

ApproachState["enter"] = function(gameObject)
    playSound("Roar");
    setSound("Fly", true);
    blend(AnimationBlender.ANIM_WALK_NORTH, 0.2);
    local playerPosition = bird.player:getPosition();
    flyTo({ arenaPosition(playerPosition.x, playerPosition.y + config.eggHeightOverPlayer) }, config.cruiseSpeed, function()
        bird.ai:changeState(BombState);
    end);
end

---------------------------------------------------------------------------------------------------

BombState = {}

-- One leg of the sweep around the player's CURRENT position, then the next one back, until eggTimer ends the attack in update.
local function sweepEggs(direction)
    local playerPosition = bird.player:getPosition();
    local target = arenaPosition(playerPosition.x + direction * config.eggSweepHalfWidth, playerPosition.y + config.eggHeightOverPlayer);
    flyTo({ target }, config.eggSweepSpeed, function()
        sweepEggs(-direction);
    end);
end

BombState["enter"] = function(gameObject)
    local intervals = config.eggIntervalMS;
    bird.spawn:setIntervalMS(intervals[getDifficulty()] or intervals[DIFFICULTY_NORMAL] or 600);
    bird.spawn:setLifeTimeMS(config.eggLifeTimeMS);
    bird.spawn:setActivated(true);
    bird.eggTimer = config.eggDropTime;
    local direction = 1;
    if (getPosition().x > bird.player:getPosition().x) then
        direction = -1;
    end
    sweepEggs(direction);
end

BombState["exit"] = function(gameObject)
    bird.eggTimer = 0;
    bird.spawn:setActivated(false);
end

---------------------------------------------------------------------------------------------------

FleeState = {}

-- Away from the player, up and out over the edge of the level. Not clamped: it leaves the arena on purpose. Then it is deleted.
FleeState["enter"] = function(gameObject)
    local position = getPosition();
    local direction = 1;
    if (bird.player:getPosition().x > position.x) then
        direction = -1;
    end
    local exitX = config.minX - config.fleeBeyond;
    if (direction > 0) then
        exitX = config.maxX + config.fleeBeyond;
    end
    blend(AnimationBlender.ANIM_WALK_SOUTH, 0.2);
    local waypoints = {};
    waypoints[1] = Vector3(position.x + direction * 3.0, position.y + 3.0, config.z);
    waypoints[2] = Vector3(exitX, config.maxY + config.fleeBeyond, config.z);
    flyTo(waypoints, config.fleeSpeed, function()
        setSound("Fly", false);
        hover();
        AppStateManager:getGameObjectController():deleteDelayedGameObject(bird.id, 0);
    end);
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

local function resetBird()
    bird = {};
    bird.isDead = false;
    bird.stunTimer = 0;
    bird.eggTimer = 0;
    bird.hasReachedGoal = false;
    bird.goalReachedHandler = nil;
    bird.stateBehavior = nil;
    bird.registeredClips = {};
    bird.currentClip = nil;
end

Pterodactyl2["connect"] = function(gameObject)
    resetBird();
    config = PTERODACTYL2;

    bird.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    bird.id = bird.gameObject:getId();
    bird.profile = getEnemyProfile(bird.gameObject:getTagName());
    bird.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    bird.ragDoll = bird.gameObject:getPhysicsRagDollComponentV2();
    bird.physicsActive = bird.gameObject:getPhysicsActiveComponent();

    -- The eggs that still fall when it flies away must not vanish in mid air, see Pterodactyl.lua.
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

    setSound("Fly", false);

    bird.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Pterodactyl2["onEnemyHit"]);
    bird.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Pterodactyl2["onEnemyDead"]);
end

Pterodactyl2["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyDeadListenerId);
    if (nil ~= bird.gameObject) then
        setSound("Fly", false);
    end
    resetBird();
    config = nil;
end

-- Only if a stronger player profile ever lets it survive a blow: thrown back, then it flies away at once.
Pterodactyl2["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= bird.id or true == bird.isDead) then
        do return end;
    end
    playSound("Hurt");
    blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
    bird.movingBehavior:setBehavior(BehaviorType.NONE);
    bird.ragDoll:applyRequiredForceForJumpVelocity(Vector3(eventData["hitDirection"].x * config.hitKnockbackHorizontal, config.hitKnockbackUp, 0));
    bird.stunTimer = config.hitStunTime;
    bird.fleeAfterStun = true;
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

    if (bird.stunTimer > 0) then
        bird.stunTimer = bird.stunTimer - dt;
        if (bird.stunTimer <= 0) then
            bird.stunTimer = 0;
            bird.currentClip = nil;
            if (true == bird.fleeAfterStun) then
                bird.fleeAfterStun = false;
                bird.ai:changeState(FleeState);
            elseif (nil ~= bird.stateBehavior) then
                bird.movingBehavior:setBehavior(bird.stateBehavior);
            end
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

    -- The egg attack ends by time: then it flies away.
    if (bird.eggTimer > 0) then
        bird.eggTimer = bird.eggTimer - dt;
        if (bird.eggTimer <= 0) then
            bird.eggTimer = 0;
            bird.ai:changeState(FleeState);
        end
    end
end
