module("Pterodactyl3", package.seeall);
-- Scene: Level30
--
-- The YELLOW pterodactyl (datablock Pterodactyl3, TagName Pterodactyl3): smaller and weaker than the boss of Level1. A diver:
--
--   PatrolState  flies back and forth around its place (its start x +- patrolHalfWidth, at its start height).
--   DiveState    the player is within triggerDistanceX / triggerDistanceY and the pause is over: it climbs over the player and swoops
--                down in a U shaped arc through the position the player has RIGHT NOW (like the DiveState of Pterodactyl.lua).
--                Touching it in the dive hurts (EnemyNearPlayerEvent, the ordinary contact attack, EnemyProfiles.Pterodactyl3).
--   ClimbState   back up to its patrol height, then the pause (diveCooldown) and patrol again.
--
-- On a rope bridge (TagName RopeBridge) the dive tears the planks under the player (both joints of the plank under him): the halves of the
-- bridge swing down and the player falls into the water. RopeBridge.lua on the bridge hangs it in again once the player is away.
--
-- A landed blow throws it back and stuns it briefly. Two blows (energy) and it falls down (ragdoll).
-- All values come from PTERODACTYL3 in init.lua. Every yellow pterodactyl runs its own copy of this script (common script). The states
-- are the states of the AiLuaComponent (FlyMode true), start state PatrolState.

require("init");

local bird = {};
local config = nil;
-- minX / maxX / minY / maxY of the flight: PTERODACTYL3.arenas[<scene name>] if there is one (Level40), else the ones of PTERODACTYL3 (Level30).
local arena = nil;

Pterodactyl3 = {}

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

-- The plain scene name ("Level40"), like in ConveyorLever.lua.
local function getSceneName()
    local sceneName = Core:getSceneName() or "";
    if ("" == sceneName) then
        sceneName = AppStateManager:getGameProgressModule():getCurrentSceneName() or "";
    end
    local slash = string.find(sceneName, "/[^/]*$");
    if (nil ~= slash) then
        sceneName = string.sub(sceneName, slash + 1);
    end
    return sceneName;
end

local function arenaPosition(x, y)
    return Vector3(clampValue(x, arena.minX, arena.maxX), clampValue(y, arena.minY, arena.maxY), config.z);
end

-- The bottom of the dive may go below minY to reach the player, only x and the top are limited.
local function divePosition(x, y)
    return Vector3(clampValue(x, arena.minX, arena.maxX), math.min(y, arena.maxY), config.z);
end

local function blend(animationId, blendTime)
    if (true ~= bird.registeredClips[animationId] or bird.currentClip == animationId) then
        return;
    end
    bird.currentClip = animationId;
    bird.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.2, true);
end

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

local function isPlayerNear(distanceX, distanceY)
    local delta = bird.player:getPosition() - getPosition();
    return math.abs(delta.x) <= distanceX and math.abs(delta.y) <= distanceY;
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent. Start state PatrolState.
---------------------------------------------------------------------------------------------------

PatrolState = {}

-- One leg of the patrol, then the next one back. The leg is ended early by update when the dive starts.
local function patrolLeg(direction)
    flyTo({ arenaPosition(bird.startX + direction * config.patrolHalfWidth, bird.startY) }, config.cruiseSpeed, function()
        patrolLeg(-direction);
    end);
end

PatrolState["enter"] = function(gameObject)
    bird.isDiving = false;
    setSound("Fly", true);
    blend(AnimationBlender.ANIM_WALK_NORTH, 0.3);
    local direction = 1;
    if (getPosition().x > bird.startX) then
        direction = -1;
    end
    patrolLeg(direction);
end

PatrolState["execute"] = function(gameObject, dt)
    if (true == bird.isDead or bird.stunTimer > 0) then
        do return end;
    end
    if (bird.diveCooldown <= 0 and true == isPlayerNear(config.triggerDistanceX, config.triggerDistanceY)) then
        bird.ai:changeState(DiveState);
    end
end

PatrolState["exit"] = function(gameObject)
    setSound("Fly", false);
end

---------------------------------------------------------------------------------------------------

DiveState = {}

-- The player stands on a rope bridge: tears both joints of the plank under him, the halves swing down and he falls. Once per dive.
local function tearBridgeUnderPlayer()
    local playerPosition = bird.player:getPosition();
    for i = 1, #bird.bridges do
        local component = bird.bridges[i].component;
        local count = component:getPlankCount();
        local index = component:getNearestPlankIndex(playerPosition);
        if (index < count) then
            local delta = playerPosition - component:getPlankPosition(index);
            if (math.abs(delta.x) <= config.tearReachX and delta.y >= -config.tearReachBelow and delta.y <= config.tearReachAbove) then
                component:breakJoint(index);
                component:breakJoint(index + 1);
                -- The rope tears (SimpleSoundComponent 'Tear' on the bridge, CutRope1.wav)
                local tearSound = bird.bridges[i].gameObject:getSimpleSoundComponentFromName("Tear");
                if (nil ~= tearSound) then
                    tearSound:setActivated(false);
                    tearSound:setActivated(true);
                end
                do return true end;
            end
        end
    end
    return false;
end

-- The arc itself, see startDiveArc in Pterodactyl.lua.
local function startDiveArc()
    blend(AnimationBlender.ANIM_RUN, 0.2);
    setSound("Fly", false);
    playSound("Dive");
    bird.isDiving = true;
    bird.hasTornBridge = false;

    local playerPosition = bird.player:getPosition();
    local position = getPosition();
    local direction = 1;
    if (playerPosition.x < position.x) then
        direction = -1;
    end
    local radius = math.max(math.abs(playerPosition.x - position.x), 3.0);
    local topY = position.y;
    local bottomY = playerPosition.y + config.diveHeightOverPlayer;
    -- Around the lowest point it slows down to diveBottomSpeed (see update), so the player has time to hit it.
    bird.diveBottomX = playerPosition.x;
    bird.diveCurrentSpeed = config.diveSpeed;
    local points = config.diveArcPoints;
    local waypoints = {};
    for i = 1, points do
        local t = -1 + 2 * i / points;
        waypoints[i] = divePosition(playerPosition.x + direction * radius * t, bottomY + (topY - bottomY) * t * t);
    end
    flyTo(waypoints, config.diveSpeed, function()
        bird.ai:changeState(ClimbState);
    end);
end

DiveState["enter"] = function(gameObject)
    setSound("Fly", true);
    blend(AnimationBlender.ANIM_WALK_NORTH, 0.2);
    local playerPosition = bird.player:getPosition();
    local side = -1;
    if (getPosition().x > playerPosition.x) then
        side = 1;
    end
    local entryX = playerPosition.x + side * config.diveArcRadius;
    local entryY = playerPosition.y + config.diveApproachHeight;
    -- Run-up out first, then towards the player: it faces the right way when the dive begins.
    flyTo({ arenaPosition(entryX + side * config.runUpDistance, entryY), arenaPosition(entryX, entryY) }, config.cruiseSpeed, startDiveArc);
end

DiveState["exit"] = function(gameObject)
    bird.isDiving = false;
    setSound("Dive", false);
    setSound("Fly", false);
end

---------------------------------------------------------------------------------------------------

ClimbState = {}

ClimbState["enter"] = function(gameObject)
    setSound("Fly", true);
    blend(AnimationBlender.ANIM_WALK_SOUTH, 0.2);
    local position = getPosition();
    flyTo({ arenaPosition(position.x, bird.startY) }, config.cruiseSpeed, function()
        bird.diveCooldown = config.diveCooldown;
        bird.ai:changeState(PatrolState);
    end);
end

ClimbState["exit"] = function(gameObject)
    setSound("Fly", false);
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

local function resetBird()
    bird = {};
    bird.isDead = false;
    bird.isDiving = false;
    bird.hasTornBridge = false;
    bird.bridges = {};
    bird.stunTimer = 0;
    bird.diveCooldown = 0;
    bird.energyBarTimer = 0;
    bird.hasReachedGoal = false;
    bird.goalReachedHandler = nil;
    bird.stateBehavior = nil;
    bird.registeredClips = {};
    bird.currentClip = nil;
end

Pterodactyl3["connect"] = function(gameObject)
    resetBird();
    config = PTERODACTYL3;
    arena = config;
    if (nil ~= config.arenas and nil ~= config.arenas[getSceneName()]) then
        arena = config.arenas[getSceneName()];
    end

    bird.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    bird.id = bird.gameObject:getId();
    bird.profile = getEnemyProfile(bird.gameObject:getTagName());
    bird.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    bird.ragDoll = bird.gameObject:getPhysicsRagDollComponentV2();
    bird.physicsActive = bird.gameObject:getPhysicsActiveComponent();
    bird.startX = bird.gameObject:getPosition().x;
    bird.startY = bird.gameObject:getPosition().y;

    -- The rope bridges of the scene, collected once (the table from C++ starts at index 0, so pairs())
    local bridgeObjects = AppStateManager:getGameObjectController():getGameObjectsFromTagName("RopeBridge");
    for key, object in pairs(bridgeObjects) do
        local bridgeObject = AppStateManager:getGameObjectController():castGameObject(object);
        local component = bridgeObject:getRopeBridgeComponent();
        if (nil ~= component) then
            bird.bridges[#bird.bridges + 1] = { gameObject = bridgeObject, component = component };
        end
    end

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

    bird.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Pterodactyl3["onEnemyHit"]);
    bird.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Pterodactyl3["onEnemyDead"]);
end

Pterodactyl3["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(bird.enemyDeadListenerId);
    if (nil ~= bird.gameObject) then
        setSound("Fly", false);
        setSound("Dive", false);
    end
    resetBird();
    config = nil;
end

Pterodactyl3["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= bird.id or true == bird.isDead) then
        do return end;
    end
    bird.energyBar:setCurrentValue(eventData["remainingEnergy"]);
    bird.energyBar:setActivated(canSeeEnemyEnergy());
    bird.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
    playSound("Hurt");
    bird.currentClip = nil;
    blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
    -- Thrown back (NONE, not STOP: STOP would brake the impulse at once), then it climbs back up.
    bird.movingBehavior:setBehavior(BehaviorType.NONE);
    local knockbackFactor = getKnockbackFactor(eventData);
    bird.ragDoll:applyRequiredForceForJumpVelocity(Vector3(eventData["hitDirection"].x * config.hitKnockbackHorizontal * knockbackFactor, config.hitKnockbackUp * knockbackFactor, 0));
    bird.stunTimer = config.hitStunTime;
end

Pterodactyl3["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= bird.id or true == bird.isDead) then
        do return end;
    end
    bird.isDead = true;
    bird.isDiving = false;
    bird.movingBehavior:setBehavior(BehaviorType.NONE);
    setSound("Fly", false);
    setSound("Dive", false);
    playSound("Death");
    if (bird.energyBarTimer > 0) then
        bird.energyBar:setCurrentValue(0);
    end

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end
    bird.ragDoll:setGravity(Vector3(0, -16.9, 0));
    bird.ragDoll:setState("Ragdolling");
    local knockbackFactor = getKnockbackFactor(eventData);
    bird.ragDoll:applyRequiredForceForJumpVelocity(Vector3(directionX * bird.profile.deathKnockbackHorizontal * knockbackFactor, bird.profile.deathKnockbackUp * knockbackFactor, 0));
    AppStateManager:getGameObjectController():deleteDelayedGameObject(bird.id, bird.profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Pterodactyl3["update"] = function(dt)
    if (nil == bird.gameObject) then
        do return end;
    end

    if (bird.energyBarTimer > 0) then
        bird.energyBarTimer = bird.energyBarTimer - dt;
        if (bird.energyBarTimer <= 0) then
            bird.energyBar:setActivated(false);
        end
    end

    if (true == bird.isDead) then
        do return end;
    end

    if (bird.diveCooldown > 0) then
        bird.diveCooldown = bird.diveCooldown - dt;
    end

    -- Knocked back: after the stun it climbs back up to its patrol height.
    if (bird.stunTimer > 0) then
        bird.stunTimer = bird.stunTimer - dt;
        if (bird.stunTimer <= 0) then
            bird.stunTimer = 0;
            bird.currentClip = nil;
            bird.diveCooldown = config.diveCooldown;
            bird.ai:changeState(ClimbState);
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

    -- In the dive: the ordinary contact attack, every frame while the player is within reach.
    if (true == bird.isDiving) then
        -- Slow near the bottom of the arc (within diveSlowRange of the player's x at the start of the dive), fast on the way down and up.
        local wantedSpeed = config.diveSpeed;
        if (nil ~= bird.diveBottomX and math.abs(getPosition().x - bird.diveBottomX) < config.diveSlowRange) then
            wantedSpeed = config.diveBottomSpeed;
        end
        if (wantedSpeed ~= bird.diveCurrentSpeed) then
            bird.diveCurrentSpeed = wantedSpeed;
            bird.ragDoll:setSpeed(wantedSpeed);
        end
        local delta = bird.player:getPosition() - getPosition();
        if (math.abs(delta.x) <= bird.profile.attackReach and math.abs(delta.y) <= bird.profile.attackReachVertical) then
            if (false == bird.hasTornBridge) then
                bird.hasTornBridge = true;
                tearBridgeUnderPlayer();
            end
            local eventData = {};
            eventData["enemyId"] = bird.id;
            AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
        end
    end
end
