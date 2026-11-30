module("SabertoothWatcher", package.seeall);
-- Scene: Level28

require("init");

---------------------------------------------------------------------------------------------------
-- SabertoothWatcher: the third sabertooth of Level28 (TagName "SabertoothWatcher", Category Default). It stands on the sandstone ledge
-- behind the hill (WatcherLedge_0) and only watches the fight: it walks along the ledge to where Lax is and looks down at him. It never
-- attacks, can not be hit and is not part of the pack (SABERTOOTH_PACK) or of the boss group.
-- All values come from SABERTOOTH_WATCHER in init.lua.
-- States: AiLuaComponent (enter / execute / exit, like Pterodactyl.lua), start state StartState -> WatchState <-> FollowState.
-- Clips: registered in registerAnimations (like Pterodactyl.lua). Sabertooth_Run is not seamless, so running is Sabertooth_Walk faster
-- (as in Sabertooth.lua).
-- It moves with velocity only (never setPosition per frame), like the other cats.
---------------------------------------------------------------------------------------------------

local watcher = nil;
local player = nil;
local physicsComponent = nil;
local animationBlender = nil;
local aiLuaComponent = nil;
local config = nil;

-- The clip that is blended right now (blend only on a change).
local currentClip = nil;
-- Seconds until the next look around, and how long the current one still lasts.
local lookTimer = 0;
local lookTime = 0;

SabertoothWatcher = {}

local function blendAnimation(animationId, speed)
    if (nil == animationBlender or currentClip == animationId) then
        do return end;
    end
    currentClip = animationId;
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
    animationBlender:setAnimationSpeed(speed or 1.0);
end

-- The clips of Sabertooth.mesh, like in Pterodactyl.lua.
local function registerAnimations()
    animationBlender = watcher:getAnimationComponentV2():getAnimationBlender();
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Sabertooth_Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Sabertooth_Look_Side");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Sabertooth_Look_Back");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Sabertooth_Walk");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Sabertooth_Walk");
end

local function getTargetX()
    return math.max(config.minX, math.min(config.maxX, player:getPosition().x));
end

-- Turned towards the point (x, z) around the up axis, from the 'Default Direction' of the game object. Every frame, the omega is latched
-- by the physics (see Mammoth.lua).
local function faceTowards(deltaX, deltaZ)
    local defaultDirection = watcher:getDefaultDirection();
    local yaw = math.atan2(deltaX, deltaZ) - math.atan2(defaultDirection.x, defaultDirection.z);
    physicsComponent:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), config.turnStrength);
end

-- Looks at Lax: down from the ledge towards the arena.
local function facePlayer()
    local delta = player:getPosition() - physicsComponent:getPosition();
    faceTowards(delta.x, delta.z);
end

-- The horizontal velocity is latched by the physics, the vertical one is left to gravity (see Sabertooth.lua).
local function drive(velocityX)
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocityX, math.min(physicsComponent:getVelocity().y, 0), 0));
    if (physicsComponent:getVelocity().y < -0.1) then
        physicsComponent:setVerticalLatchFree();
    end
end

local function startLookTimer()
    lookTimer = config.lookIntervalMin + math.random() * (config.lookIntervalMax - config.lookIntervalMin);
    lookTime = 0;
end

SabertoothWatcher["connect"] = function(gameObject)
    config = SABERTOOTH_WATCHER;
    watcher = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    physicsComponent = watcher:getPhysicsActiveComponent();
    currentClip = nil;

    registerAnimations();

    -- The AiLuaComponent only runs the states. Its MovingBehavior must stay NONE: the cat moves itself (drive).
    aiLuaComponent = watcher:getAiLuaComponent();
    aiLuaComponent:getMovingBehavior():setBehavior(BehaviorType.NONE);

    startLookTimer();
end

SabertoothWatcher["disconnect"] = function()
    watcher = nil;
    player = nil;
    physicsComponent = nil;
    animationBlender = nil;
    aiLuaComponent = nil;
    currentClip = nil;
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent (enter / execute / exit, like Pterodactyl.lua). The start state in the editor is StartState.
---------------------------------------------------------------------------------------------------

-- In execute and not in enter: a changeState inside the enter of the start state would run while the state machine is still setting
-- that start state up (see Toucan.lua).
StartState = {}

StartState["execute"] = function(gameObject, dt)
    aiLuaComponent:changeState(WatchState);
end

---------------------------------------------------------------------------------------------------
-- Watch: stands, looks down at Lax and now and then looks around. Walks after him once he is more than startDistance away.

WatchState = {}

WatchState["enter"] = function(gameObject)
    drive(0);
    blendAnimation(AnimationBlender.ANIM_IDLE_1);
    startLookTimer();
end

WatchState["execute"] = function(gameObject, dt)
    if (nil == watcher or nil == player) then
        do return end;
    end

    drive(0);

    if (math.abs(getTargetX() - physicsComponent:getPosition().x) > config.startDistance) then
        aiLuaComponent:changeState(FollowState);
        do return end;
    end

    if (lookTime > 0) then
        -- Looks to the side / back (the clip turns the head), the body stays as it is.
        lookTime = lookTime - dt;
        if (lookTime <= 0) then
            blendAnimation(AnimationBlender.ANIM_IDLE_1);
            startLookTimer();
        end
        do return end;
    end

    facePlayer();

    lookTimer = lookTimer - dt;
    if (lookTimer <= 0) then
        lookTime = config.lookTime;
        if (math.random() < 0.5) then
            blendAnimation(AnimationBlender.ANIM_IDLE_2);
        else
            blendAnimation(AnimationBlender.ANIM_IDLE_3);
        end
    end
end

---------------------------------------------------------------------------------------------------
-- Follow: walks (far away: runs) along the ledge to where Lax is, then watches again.

FollowState = {}

FollowState["enter"] = function(gameObject)
    lookTime = 0;
end

FollowState["execute"] = function(gameObject, dt)
    if (nil == watcher or nil == player) then
        do return end;
    end

    local deltaX = getTargetX() - physicsComponent:getPosition().x;
    if (math.abs(deltaX) <= config.arriveDistance) then
        aiLuaComponent:changeState(WatchState);
        do return end;
    end

    local direction = 1;
    if (deltaX < 0) then
        direction = -1;
    end

    if (math.abs(deltaX) > config.runDistance) then
        blendAnimation(AnimationBlender.ANIM_RUN, config.runClipSpeed);
        drive(direction * config.runSpeed);
    else
        blendAnimation(AnimationBlender.ANIM_WALK_NORTH, config.walkClipSpeed);
        drive(direction * config.walkSpeed);
    end
    faceTowards(direction, 0);
end

FollowState["exit"] = function(gameObject)
    drive(0);
end
