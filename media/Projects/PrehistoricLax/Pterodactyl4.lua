module("Pterodactyl4", package.seeall);
-- Scene: (to be placed)
--
-- The VIOLET pterodactyl (datablock Pterodactyl4, TagName Pterodactyl4, scale 1.1): the grabber. Like the red one (Pterodactyl2.lua)
-- it flies its waypoints, but it drops no eggs, it takes the player:
--
--   PatrolState    flies its waypoints for ever, one after the other and from the last one back to the first one (with two
--                  waypoints: back and forth). The waypoints are Node game objects placed in the editor and named after it with a
--                  number: "Pterodactyl4_0_0", "Pterodactyl4_0_1", ... Without them: its start x +- PTERODACTYL4.patrolHalfWidth at
--                  its start height.
--   GrabState      the player stands below it on the ground (grabHalfWidth to the side, grabMinHeight..grabMaxHeight lower) and
--                  the pause since the last grab is over: it screams and swoops down to him. Reaches it him, it grabs him.
--   CarryState     lifts him (carryHeight over the ground he stood on) and holds him there. He can only swing: after
--                  grabSwingsToRelease swings it lets go, dazed it sinks to jump height and hovers for releaseTime (one blow
--                  kills it then), then it patrols on. While it carries him it is shielded (ENEMY_SHIELDED): a blow only counts.
--
-- It does not hurt by touch. All values come from PTERODACTYL4 in init.lua. Every violet pterodactyl runs its own copy of this script
-- (common script, own module per game object). The states are the states of the AiLuaComponent (FlyMode true), start state PatrolState.

require("init");

-- Everything of this bird lives in this one table (Lua 5.1: at most 60 upvalues per function).
local bird = {};
local config = nil;

Pterodactyl4 = {}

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


-- The player stands below it on the ground: the grab.
local function canGrab()
    if (bird.grabCooldown > 0 or nil == _G.grabPlayer or (nil ~= _G.isPlayerAirborne and true == _G.isPlayerAirborne())) then
        return false;
    end
    local delta = getPosition() - bird.player:getPosition();
    return math.abs(delta.x) <= config.grabHalfWidth and delta.y >= config.grabMinHeight and delta.y <= config.grabMaxHeight;
end

-- Where its body must be so that the feet of the player hang at 'feet'.
local function holdPositionOver(feet)
    return feet + Vector3(0, config.carryHangDistance, 0);
end

local function setShielded(shielded)
    ENEMY_SHIELDED = ENEMY_SHIELDED or {};
    if (true == shielded) then
        ENEMY_SHIELDED[bird.id] = true;
    else
        ENEMY_SHIELDED[bird.id] = nil;
    end
end

-- Lets the player fall (if it still holds him) and takes the shield away.
local function letGo()
    if (nil ~= _G.releasePlayer) then
        _G.releasePlayer(bird.id);
    end
    setShielded(false);
end

local function hover()
    bird.goalReachedHandler = nil;
    bird.stateBehavior = BehaviorType.NONE;
    bird.movingBehavior:setBehavior(BehaviorType.NONE);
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

    log("[Pterodactyl4] " .. name .. " flies " .. #bird.patrolPoints .. " waypoints");
end

-- One round over all waypoints, starting at the waypoint after patrolIndex. It ends at patrolIndex again, then the next round.
local function patrolRound()
    local points = bird.patrolPoints;
    local count = #points;
    local waypoints = {};
    for i = 1, count do
        waypoints[i] = points[(bird.patrolIndex + i - 1) % count + 1];
    end
    flyTo(waypoints, config.patrolSpeed, function()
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
        do return end;
    end
    if (true == canGrab()) then
        bird.ai:changeState(GrabState);
    end
end

-- Swoops down to the player. Every retargetTime it aims at where he is now. Too slow (grabDiveTime) or he jumped away: back to patrol.
GrabState = {}

GrabState["enter"] = function(gameObject)
    playSound("Roar");
    blend(AnimationBlender.ANIM_RUN, 0.1);
    bird.grabTimer = 0;
    bird.retargetTimer = 0;
    local feet = bird.player:getPosition();
    local target = holdPositionOver(feet);
    flyTo({ Vector3(target.x, target.y, config.z) }, config.grabDiveSpeed, nil);
end

GrabState["execute"] = function(gameObject, dt)
    if (true == bird.isDead or bird.stunTimer > 0) then
        do return end;
    end
    bird.grabTimer = bird.grabTimer + dt;
    bird.retargetTimer = bird.retargetTimer + dt;
    local feet = bird.player:getPosition();
    local target = holdPositionOver(feet);
    local position = getPosition();
    if (math.abs(position.x - target.x) <= config.grabRadius and math.abs(position.y - target.y) <= config.grabRadius) then
        if (true == _G.grabPlayer(bird.id)) then
            bird.grabGroundY = feet.y;
            bird.ai:changeState(CarryState);
        else
            bird.grabCooldown = config.grabCooldown;
            bird.ai:changeState(PatrolState);
        end
        do return end;
    end
    if (bird.grabTimer >= config.grabDiveTime) then
        bird.grabCooldown = config.grabCooldown;
        bird.ai:changeState(PatrolState);
        do return end;
    end
    if (bird.retargetTimer >= config.retargetTime) then
        bird.retargetTimer = 0;
        flyTo({ Vector3(target.x, target.y, config.z) }, config.grabDiveSpeed, nil);
    end
end

-- phase "lift": up to carryHeight with him. "hold": hovers and holds him until enough swings. "dazed": he is free, it sinks to jump
-- height and is open for releaseTime.
CarryState = {}

CarryState["enter"] = function(gameObject)
    bird.carryPhase = "lift";
    bird.carryTimer = 0;
    bird.flinchTimer = 0;
    bird.swingsAtGrab = _G.getGrabSwingCount();
    setShielded(true);
    playSound("Roar");
    blend(AnimationBlender.ANIM_WALK_SOUTH, 0.15);
    local position = getPosition();
    local target = arenaPosition(position.x, bird.grabGroundY + config.carryHeight);
    flyTo({ target }, config.carrySpeed, function()
        hover();
        bird.carryPhase = "hold";
        blend(AnimationBlender.ANIM_WALK_NORTH, 0.2);
    end);
end

CarryState["execute"] = function(gameObject, dt)
    if (true == bird.isDead) then
        do return end;
    end
    bird.carryTimer = bird.carryTimer + dt;

    if ("dazed" == bird.carryPhase) then
        if (bird.carryTimer >= config.releaseTime) then
            bird.grabCooldown = config.grabCooldown;
            bird.ai:changeState(PatrolState);
        end
        do return end;
    end

    -- He got free some other way (a hit threw him off): it flies on.
    if (false == _G.isPlayerGrabbedBy(bird.id)) then
        setShielded(false);
        bird.grabCooldown = config.grabCooldown;
        bird.ai:changeState(PatrolState);
        do return end;
    end

    -- His feet hang below its body.
    _G.holdGrabbedPlayer(bird.id, getPosition() - Vector3(0, config.carryHangDistance, 0));

    if (bird.flinchTimer > 0) then
        bird.flinchTimer = bird.flinchTimer - dt;
        if (bird.flinchTimer <= 0) then
            bird.currentClip = nil;
            blend(AnimationBlender.ANIM_WALK_NORTH, 0.15);
        end
    end

    local swings = _G.getGrabSwingCount() - bird.swingsAtGrab;
    if (swings > bird.carrySwings) then
        bird.carrySwings = swings;
        playSound("Hurt");
        bird.currentClip = nil;
        blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.05);
        bird.flinchTimer = config.carryFlinchTime;
        if (swings >= config.grabSwingsToRelease) then
            letGo();
            bird.carryPhase = "dazed";
            bird.carryTimer = 0;
            local position = getPosition();
            flyTo({ arenaPosition(position.x, bird.grabGroundY + config.dazedHeight) }, config.carrySpeed, function()
                hover();
            end);
        end
    end
end

CarryState["exit"] = function(gameObject)
    letGo();
    bird.carrySwings = 0;
    bird.carryPhase = nil;
    bird.currentClip = nil;
end

-- A scene may start it in WaitState: it only hands over to PatrolState (never change the state in the enter of the start state).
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
    bird.currentSpeed = nil;
    bird.patrolPoints = {};
    bird.patrolIndex = 0;
    bird.hasReachedGoal = false;
    bird.goalReachedHandler = nil;
    bird.stateBehavior = nil;
    bird.registeredClips = {};
    bird.currentClip = nil;
    bird.grabCooldown = 0;
    bird.grabTimer = 0;
    bird.retargetTimer = 0;
    bird.grabGroundY = 0;
    bird.carryPhase = nil;
    bird.carryTimer = 0;
    bird.carrySwings = 0;
    bird.swingsAtGrab = 0;
    bird.flinchTimer = 0;
end

-- PTERODACTYL4 with the box of the current scene (PTERODACTYL4.arenas), if it has one. A copy, the table in init.lua stays as it is.
local function buildConfig()
    local arena = nil;
    if (nil ~= PTERODACTYL4.arenas) then
        arena = PTERODACTYL4.arenas[Core:getSceneName() or ""];
    end
    if (nil == arena) then
        return PTERODACTYL4;
    end

    local result = {};
    for key, value in pairs(PTERODACTYL4) do
        result[key] = value;
    end
    for key, value in pairs(arena) do
        result[key] = value;
    end
    return result;
end

Pterodactyl4["connect"] = function(gameObject)
    resetBird();
    config = buildConfig();

    bird.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    bird.id = bird.gameObject:getId();
    bird.profile = getEnemyProfile(bird.gameObject:getTagName());
    bird.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    bird.ragDoll = bird.gameObject:getPhysicsRagDollComponentV2();
    bird.physicsActive = bird.gameObject:getPhysicsActiveComponent();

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

    bird.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Pterodactyl4["onEnemyHit"]);
    bird.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Pterodactyl4["onEnemyDead"]);
end

Pterodactyl4["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyDeadListenerId);
    if (nil ~= bird.id) then
        letGo();
    end
    if (nil ~= bird.gameObject) then
        setSound("Fly", false);
    end
    resetBird();
    config = nil;
end

-- Only if a stronger player profile ever lets it survive a blow: thrown back, then it patrols on.
Pterodactyl4["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= bird.id or true == bird.isDead) then
        do return end;
    end
    -- While it carries him a blow only counts as a swing (CarryState), no knockback: it would tear him out of its claws.
    if (nil ~= bird.carryPhase and "dazed" ~= bird.carryPhase) then
        do return end;
    end
    playSound("Hurt");
    blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
    bird.movingBehavior:setBehavior(BehaviorType.NONE);
    bird.ragDoll:applyRequiredForceForJumpVelocity(Vector3(eventData["hitDirection"].x * config.hitKnockbackHorizontal, config.hitKnockbackUp, 0));
    bird.stunTimer = config.hitStunTime;
end

Pterodactyl4["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= bird.id or true == bird.isDead) then
        do return end;
    end
    bird.isDead = true;
    letGo();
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
Pterodactyl4["update"] = function(dt)
    if (nil == bird.gameObject or true == bird.isDead) then
        do return end;
    end

    if (bird.grabCooldown > 0) then
        bird.grabCooldown = bird.grabCooldown - dt;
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
