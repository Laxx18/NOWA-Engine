module("Mandrill", package.seeall);
-- Scene: Level14

require("init");

---------------------------------------------------------------------------------------------------
-- Mandrill: stays on its spot and throws stones at the player (TagName "Mandrill", see MANDRILL and EnemyProfiles.Mandrill in init.lua).
--
-- It turns towards the player, and while he is within MANDRILL.rangeX / rangeY it throws a stone every MANDRILL.throwInterval seconds.
-- The stone is a clone of the hidden game object "MandrillStone" (Geoid, TagName MandrillStone), made by the SpawnComponent of the
-- mandrill: one stone per activation (Spawn Count 1). In reactOnSpawn it gets the velocity of a throw that lands on the player.
-- The damage comes from the player's script like for the eggs (EnemyProfiles.MandrillStone isProjectile, updateProjectileHits in
-- PrehistoricLax.lua). This script removes a stone as soon as it hit the player or touched the ground.
--
-- Close up (MANDRILL.meleeReachX / meleeReachY) it strikes with its arm instead (Throw clip without a stone): the blow is a
-- BossStrikeEvent (see onBossStrike in PrehistoricLax.lua), so touching its body still does not hurt (scriptedAttacksOnly).
-- With an AiPathFollowComponent and at least two waypoints it walks between them (only x counts, Walk_InPlace) as long as the player
-- is out of its throw range. Without waypoints it stays on its spot.
-- It can be killed: energy bar, Failure clip on a hit, ragdoll (Mandrill.rag) on death.
---------------------------------------------------------------------------------------------------

local mandrill = nil;
local player = nil;
-- Event handlers compare against this id, never against mandrill:getId() (see Rhino.lua).
local mandrillId = nil;
local profile = nil;
local physicsComponent = nil;
local animationBlender = nil;
local spawner = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

local energyBar = nil;
local energyBarTimer = 0;
local damageTimer = 0;
local isDead = false;

-- "idle", "windup" (the throw clip runs, the stone is not out yet), "throw" (the stone is out, the clip ends),
-- "swipe" (blow with the arm close up, no stone)
local phase = "idle";
local meleeCooldown = 0;
local swipeStruck = false;
-- Patrol between the waypoints (x positions), see readWayPoints. Empty: it stands.
local wayPoints = {};
local targetIndex = 1;
local walkDirection = 1;
local isWalking = false;
-- A new blend is ignored by the animation blender while the last one still fades in, so the next clip waits this long (seconds left).
local BLEND_LOCK_TIME = 0.2;
local blendLockTimer = 0;
local phaseTimer = 0;
local cooldown = 0;
-- The stones in the air: id -> { age, lastVelocityY, hitTimer }
local stones = {};
local facingSign = -1;

Mandrill = {}

-- Seconds after connect, when it is checked once whether any clip plays at all (see update).
local animationCheckTimer = 0;
-- The throw clip. "Throw" is made with create_throw_action.py in Blender. Attention: a clip name that Mandrill.mesh does not have
-- makes Ogre throw an exception when it is blended, so as long as the mesh has no Throw clip, put "Success" here.
local THROW_CLIP = "Throw";

-- The clips of Mandrill.mesh (Lax, 2026-11-03): Failure, Fall, Idle, Idle_2, Jump_Up, Land, Roll, Roll_InPlace, Run, Run_InPlace, Sleep,
-- Success, Talk, Walk, Walk_InPlace, plus Throw (THROW_CLIP). No damage clip: the beginning of Failure is the hit reaction (like the gorilla).
local function registerAnimations()
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Idle_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, THROW_CLIP);
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Failure");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Walk_InPlace");
end

local function playAnimation(animation, loop)
    animationBlender:blend5(animation, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, loop);
    blendLockTimer = BLEND_LOCK_TIME;
end

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    energyBar:setActivated(true);
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- Turned towards +x (sign 1) or -x around the up axis, from the 'Default Direction' of the game object (like Frog.lua).
local function faceDirection(sign)
    facingSign = sign;
    local defaultDirection = mandrill:getDefaultDirection();
    local yaw = math.atan2(sign, 0) - math.atan2(defaultDirection.x, defaultDirection.z);
    physicsComponent:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), MANDRILL.turnStrength);
end

local function facePlayer()
    local sign = 1;
    if (player:getPosition().x < mandrill:getPosition().x) then
        sign = -1;
    end
    faceDirection(sign);
end

-- The horizontal velocity is latched by the physics, the vertical one is left to gravity (never upwards, see drive in Mammoth.lua).
local function drive(velocityX)
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocityX, math.min(physicsComponent:getVelocity().y, 0), 0));
end

-- The x positions of the waypoints of its AiPathFollowComponent (the component itself stays deactivated, it only holds them).
local function readWayPoints()
    wayPoints = {};
    local pathFollow = mandrill:getAiPathFollowComponent();
    if (nil == pathFollow) then
        do return end;
    end
    for i = 0, pathFollow:getWaypointsCount() - 1 do
        local wayPoint = AppStateManager:getGameObjectController():getGameObjectFromId(pathFollow:getWaypointId(i));
        if (nil ~= wayPoint) then
            wayPoints[#wayPoints + 1] = wayPoint:getPosition().x;
        end
    end
    if (#wayPoints < 2) then
        wayPoints = {};
    end
end

-- Stops walking. blendIdle false: an attack clip follows in this frame (a second blend right after the first one is ignored by the
-- animation blender while the first one still fades in).
local function stopWalking(blendIdle)
    if (false == isWalking) then
        do return end;
    end
    isWalking = false;
    drive(0);
    if (true == blendIdle) then
        -- The next attack only after the idle blend is through (blendLockTimer).
        playAnimation(AnimationBlender.ANIM_IDLE_1, true);
    end
end

-- Walks between the waypoints back and forth (only x). Without waypoints it stands.
local function patrol()
    if (#wayPoints < 2) then
        do return end;
    end

    local deltaX = wayPoints[targetIndex] - mandrill:getPosition().x;
    if (math.abs(deltaX) <= MANDRILL.waypointReachX) then
        -- Back and forth along the list.
        if (targetIndex + walkDirection < 1 or targetIndex + walkDirection > #wayPoints) then
            walkDirection = -walkDirection;
        end
        targetIndex = targetIndex + walkDirection;
        deltaX = wayPoints[targetIndex] - mandrill:getPosition().x;
    end

    -- The walk clip can not start yet: wait a moment.
    if (false == isWalking and blendLockTimer > 0) then
        do return end;
    end

    local sign = 1;
    if (deltaX < 0) then
        sign = -1;
    end
    faceDirection(sign);
    drive(sign * MANDRILL.walkSpeed);
    if (false == isWalking) then
        isWalking = true;
        playAnimation(AnimationBlender.ANIM_WALK_NORTH, true);
    end
end

local function isPlayerInMeleeReach()
    local delta = player:getPosition() - mandrill:getPosition();
    return math.abs(delta.x) <= MANDRILL.meleeReachX and delta.y >= -MANDRILL.meleeReachY * 0.5 and delta.y <= MANDRILL.meleeReachY;
end

local function isPlayerInRange()
    local delta = player:getPosition() - mandrill:getPosition();
    return math.abs(delta.x) <= MANDRILL.rangeX and math.abs(delta.y) <= MANDRILL.rangeY;
end

-- The velocity of a throw from 'from' that comes down on the player. The flight time grows with the distance, so near throws are flat
-- and far ones high arcs.
-- Where the stone leaves the hand: in front of the mandrill in the direction it faces (facingSign), so a turn still running does not
-- put the stone somewhere else.
local function getHandPosition()
    return mandrill:getPosition() + Vector3(facingSign * MANDRILL.handOffset.z, MANDRILL.handOffset.y, 0);
end

local function holdStoneAtHand(stonePhysics)
    stonePhysics:setPosition(getHandPosition());
    stonePhysics:setVelocity(Vector3(0, 0, 0));
end

local function getThrowVelocity(from, gravity)
    local target = player:getPosition() + Vector3(0, MANDRILL.aimHeight, 0);
    local deltaX = target.x - from.x;
    local deltaY = target.y - from.y;
    local flightTime = math.max(MANDRILL.minFlightTime, math.min(MANDRILL.maxFlightTime, math.abs(deltaX) / MANDRILL.throwSpeedX));
    local velocityX = deltaX / flightTime;
    local velocityY = (deltaY + 0.5 * gravity * flightTime * flightTime) / flightTime;
    return Vector3(velocityX, velocityY, 0);
end

local function launchStone(stone, stonePhysics)
    local gravity = math.abs(stonePhysics:getGravity().y);
    if (gravity < 0.1) then
        gravity = 20.0;
    end
    -- ONE impulse, not the latched applyRequiredForceForVelocity, which would hold the stone at that velocity (no arc).
    stonePhysics:applyRequiredForceForJumpVelocity(getThrowVelocity(stone:getPosition(), gravity));
    stonePhysics:applyOmegaForce(Vector3(0, 0, -facingSign * MANDRILL.stoneSpin));
end

local function onStoneSpawned(spawnedGameObject, originGameObject)
    if (true == isDead or nil == player or nil == spawnedGameObject) then
        do return end;
    end

    local stone = AppStateManager:getGameObjectController():castGameObject(spawnedGameObject);
    local stonePhysics = stone:getPhysicsActiveComponent();
    if (nil == stonePhysics) then
        do return end;
    end

    -- The clone appears a few frames after it was spawned. Thrown at once, it was already about a meter away when it was seen first.
    -- So it is held in the hand for MANDRILL.holdTime and thrown from there, see updateStones.
    holdStoneAtHand(stonePhysics);

    stones[tostring(stone:getId())] = { age = 0, lastVelocityY = 0, hitTimer = -1, holdTimer = MANDRILL.holdTime };

    local throwSound = mandrill:getSimpleSoundComponentFromName("Throw");
    if (nil ~= throwSound) then
        throwSound:setActivated(false);
        throwSound:setActivated(true);
    end
end

-- Stones that hit the player or touched the ground are removed. A hit is removed a moment later, so the player's script (it checks
-- the same overlap in its update) surely gets it first.
local function updateStones(dt)
    local controller = AppStateManager:getGameObjectController();
    local playerPosition = player:getPosition();

    for id, entry in pairs(stones) do
        local stone = controller:getGameObjectFromId(id);
        if (nil == stone) then
            -- Gone already (life time of the spawner, or deleted below).
            stones[id] = nil;
        else
            entry.age = entry.age + dt;
            local position = stone:getPosition();
            local velocity = stone:getPhysicsActiveComponent():getVelocity();

            if (entry.holdTimer > 0) then
                -- Still in the hand: stays there (the mandrill may still move), then it is thrown.
                entry.holdTimer = entry.holdTimer - dt;
                if (entry.holdTimer > 0 and false == isDead) then
                    holdStoneAtHand(stone:getPhysicsActiveComponent());
                else
                    entry.holdTimer = 0;
                    entry.age = 0;
                    launchStone(stone, stone:getPhysicsActiveComponent());
                end
            elseif (entry.hitTimer >= 0) then
                entry.hitTimer = entry.hitTimer + dt;
                if (entry.hitTimer >= MANDRILL.removeAfterHitDelay) then
                    stones[id] = nil;
                    controller:deleteGameObject(id);
                end
            else
                local deltaY = position.y - playerPosition.y;
                local hitsPlayer = math.abs(position.x - playerPosition.x) <= MANDRILL.playerHalfWidth + MANDRILL.stoneRadius
                    and deltaY >= -MANDRILL.stoneRadius and deltaY <= MANDRILL.playerHeight + MANDRILL.stoneRadius;
                -- On the ground: it was falling and is suddenly stopped (or bounces up).
                local landed = entry.age > MANDRILL.minAirTime and entry.lastVelocityY < -MANDRILL.landSpeed and velocity.y > -MANDRILL.landSpeed * 0.3;

                if (true == hitsPlayer) then
                    entry.hitTimer = 0;
                elseif (true == landed) then
                    stones[id] = nil;
                    controller:deleteGameObject(id);
                end
                entry.lastVelocityY = velocity.y;
            end
        end
    end
end

local function startSwipe()
    stopWalking(false);
    phase = "swipe";
    phaseTimer = 0;
    swipeStruck = false;
    playAnimation(AnimationBlender.ANIM_ATTACK_1, false);
end

-- The blow lands: the player's script decides about i-frames etc. (onBossStrike), the reach is checked here.
local function strikePlayer()
    local eventData = {};
    eventData["enemyId"] = mandrillId;
    eventData["sourcePosition"] = mandrill:getPosition();
    eventData["strengthFactor"] = MANDRILL.meleeStrengthFactor;
    eventData["knockbackHorizontal"] = MANDRILL.meleeKnockbackHorizontal;
    eventData["knockbackUp"] = MANDRILL.meleeKnockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

local function endSwipe()
    phase = "idle";
    phaseTimer = 0;
    meleeCooldown = MANDRILL.meleeCooldown;
    -- No stone right after the blow.
    cooldown = math.max(cooldown, MANDRILL.meleeCooldown);
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);
end

local function startThrow()
    stopWalking(false);
    phase = "windup";
    phaseTimer = 0;
    playAnimation(AnimationBlender.ANIM_ATTACK_1, false);
end

local function releaseStone()
    phase = "throw";
    phaseTimer = 0;
    -- One stone per activation (Spawn Count 1). setActivated resets the count, Keep Alive leaves the stones in the air alone.
    spawner:setActivated(false);
    spawner:setActivated(true);
end

local function endThrow()
    phase = "idle";
    phaseTimer = 0;
    cooldown = MANDRILL.throwInterval;
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);
end

Mandrill["connect"] = function(gameObject)
    mandrill = AppStateManager:getGameObjectController():castGameObject(gameObject);
    mandrillId = mandrill:getId();
    profile = getEnemyProfile(mandrill:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    physicsComponent = mandrill:getPhysicsRagDollComponentV2();

    energyBar = mandrill:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;
    damageTimer = 0;
    isDead = false;
    stones = {};

    animationBlender = mandrill:getAnimationComponentV2():getAnimationBlender();
    registerAnimations();
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);
    animationCheckTimer = 1.0;

    spawner = mandrill:getSpawnComponent();
    spawner:setKeepAliveSpawnedGameObjects(true);
    spawner:setSpawnAtOrigin(false);
    spawner:setCount(1);
    spawner:setIntervalMS(100);
    spawner:setLifeTimeMS(MANDRILL.stoneLifeTimeMS);
    spawner:setOffsetPosition(MANDRILL.handOffset);
    spawner:setActivated(false);
    spawner:reactOnSpawn(onStoneSpawned);

    phase = "idle";
    phaseTimer = 0;
    -- Not right on arrival in the room.
    cooldown = MANDRILL.firstThrowDelay;
    meleeCooldown = 0;
    swipeStruck = false;
    isWalking = false;
    targetIndex = 1;
    walkDirection = 1;
    readWayPoints();

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Mandrill["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Mandrill["onEnemyDead"]);
end

Mandrill["disconnect"] = function()
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        enemyHitListenerId = nil;
    end
    if (nil ~= enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        enemyDeadListenerId = nil;
    end

    mandrill = nil;
    player = nil;
    mandrillId = nil;
    profile = nil;
    physicsComponent = nil;
    animationBlender = nil;
    spawner = nil;
    energyBar = nil;
    energyBarTimer = 0;
    damageTimer = 0;
    isDead = false;
    stones = {};
    wayPoints = {};
    isWalking = false;
end

Mandrill["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= mandrillId or true == isDead) then
        do return end;
    end

    if (nil ~= eventData["remainingEnergy"]) then
        showEnergyBar(eventData["remainingEnergy"]);
    end

    -- A blow interrupts the throw (and the walk). Restarted on every hit, so a second blow extends the reaction.
    if (true == isWalking) then
        isWalking = false;
        drive(0);
    end
    phase = "idle";
    phaseTimer = 0;
    cooldown = math.max(cooldown, MANDRILL.throwIntervalAfterHit);
    damageTimer = startEnemyDamageAnimation(animationBlender, profile, mandrill);
    blendLockTimer = BLEND_LOCK_TIME;
end

Mandrill["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= mandrillId or true == isDead) then
        do return end;
    end

    isDead = true;
    spawner:setActivated(false);
    if (true == isWalking) then
        isWalking = false;
        drive(0);
    end

    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    local directionX = 1;
    if (nil ~= eventData["hitDirection"] and eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    local deathSound = mandrill:getSimpleSoundComponentFromName("Death");
    if (nil ~= deathSound) then
        deathSound:setActivated(true);
    end

    physicsComponent:applyOmegaForce(Vector3(0, 0, 0));
    physicsComponent:setState("Ragdolling");
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(mandrillId, profile.deathDeleteDelay);
end

Mandrill["update"] = function(dt)
    if (nil == mandrill or nil == player) then
        do return end;
    end

    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    -- The stones still fly while the mandrill is dead.
    updateStones(dt);

    if (true == isDead) then
        do return end;
    end

    -- Once: does a clip play at all? If not, the clip names above do not match Mandrill.mesh (or it has no skeleton).
    if (animationCheckTimer > 0) then
        animationCheckTimer = animationCheckTimer - dt;
        if (animationCheckTimer <= 0 and false == animationBlender:isAnyAnimationActive()) then
            log("[Mandrill] No clip plays on " .. mandrill:getName() .. ": the clip names in registerAnimations (Idle, Throw, Failure, Fall) do not match Mandrill.mesh, or it has no skeleton.");
        end
    end

    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
            blendLockTimer = BLEND_LOCK_TIME;
        end
        do return end;
    end

    if (meleeCooldown > 0) then
        meleeCooldown = meleeCooldown - dt;
    end
    if (blendLockTimer > 0) then
        blendLockTimer = blendLockTimer - dt;
    end

    -- The blow with the arm close up: it lands at meleeImpactTime, if the player is still within reach.
    if ("swipe" == phase) then
        facePlayer();
        phaseTimer = phaseTimer + dt;
        if (false == swipeStruck and phaseTimer >= MANDRILL.meleeImpactTime) then
            swipeStruck = true;
            if (true == isPlayerInMeleeReach()) then
                strikePlayer();
            end
        end
        if (phaseTimer >= MANDRILL.meleeDuration) then
            endSwipe();
        end
        do return end;
    end

    if ("idle" == phase and meleeCooldown <= 0 and blendLockTimer <= 0 and true == isPlayerInMeleeReach()) then
        facePlayer();
        startSwipe();
        do return end;
    end

    if (false == isPlayerInRange()) then
        if ("idle" ~= phase) then
            -- Walks on only after the idle blend is through (blendLockTimer).
            endThrow();
            do return end;
        end
        patrol();
        do return end;
    end

    stopWalking(true);
    facePlayer();
    phaseTimer = phaseTimer + dt;

    if ("idle" == phase) then
        cooldown = cooldown - dt;
        if (cooldown <= 0 and blendLockTimer <= 0) then
            startThrow();
        end
    elseif ("windup" == phase) then
        if (phaseTimer >= MANDRILL.windupTime) then
            releaseStone();
        end
    elseif ("throw" == phase) then
        if (phaseTimer >= MANDRILL.followThroughTime) then
            endThrow();
        end
    end
end
