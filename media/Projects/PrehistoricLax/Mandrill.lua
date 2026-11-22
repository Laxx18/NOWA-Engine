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
--
-- The stone is spawned STONE_READY_LEAD seconds before the throw, while the mandrill waits for its next throw, so it is already in the hand
-- when the throw clip starts. Attention: formerly it was spawned only when the clip started. The clone comes one spawn interval (100 ms)
-- plus a frame later and is hidden for another 0.25 s after the clone (DelayProcess in GameObjectController::cloneWithCallback), so the
-- stone was thrown before it could be seen, or came after the release and was thrown late. The throw clip only starts when the stone is in
-- the hand (at most MAX_STONE_WAIT seconds late), and the stone leaves the hand exactly at the release of the clip (RELEASE_TIME).
-- It is thrown by setting its velocity directly. The log shows the times of each throw ("[Mandrill] t=").
-- It hurts as soon as it comes within STONE_HIT_EXTRA of the player's body: a swing of the cudgel can not knock it away before.
-- A stone that lands on an "Object" (e.g. a box) stays and bounces off like a normal physics body, only on the ground it is removed.
-- Running into the mandrill hurts at once (TOUCH_REACH_X), and it plays its throw clip as a blow.
---------------------------------------------------------------------------------------------------

-- The release of the Throw clip (frame 13 at 30 fps): the stone leaves the hand.
local RELEASE_TIME = MANDRILL.releaseTime or 0.43;
-- The stone hurts this much before it touches the body of the player (x), so the cudgel can not knock it away first.
local STONE_HIT_EXTRA = MANDRILL.stoneHitExtra or 0.8;
-- Running into the mandrill: closer than this (x, from its middle) the player is hurt at once, at most every TOUCH_COOLDOWN seconds.
local TOUCH_REACH_X = MANDRILL.touchReachX or 0.75;
local TOUCH_COOLDOWN = MANDRILL.touchCooldown or 0.8;
-- Category of the things a stone bounces off (it is not removed when it lands on them).
local BOUNCE_CATEGORIES = MANDRILL.bounceCategories or "Object";
-- The stone is spawned this many seconds before the next throw, so it is in the hand (and visible) when the throw clip starts.
local STONE_READY_LEAD = MANDRILL.stoneReadyLead or 0.8;
-- The throw clip waits at most this long for the stone in the hand, then it throws anyway (the stone is thrown as soon as it comes).
local MAX_STONE_WAIT = MANDRILL.maxStoneWait or 1.0;
-- A requested stone that did not come after this many seconds is requested again.
local MANDRILL_STONE_RETRY = MANDRILL.stoneRetry or 0.6;
-- A thrown stone is removed after this many seconds of GAME time (the ground or a hit usually removes it before).
-- Attention: formerly the SpawnComponent removed it after MANDRILL.stoneLifeTimeMS. Its life time runs on the real clock: with a slow
-- simulation (page heap, a hitch) 4000 ms real time were only about one second of game time, so the stone vanished in the hand or in the
-- air. The spawner now keeps its clones (life time 0), this script removes them.
local STONE_LIFE_TIME = (MANDRILL.stoneLifeTimeMS or 4000) / 1000;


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
local touchCooldown = 0;
-- A throw has spawned its stone and waits for the clone. False: a clone that still comes is not wanted anymore (the throw was broken off).
local stoneWanted = false;
-- The stones: id -> { age, lastVelocityY, hitTimer, held, holdTimer }. held: still in the hand; holdTimer < 0: waits for the release.
local stones = {};
local facingSign = -1;
-- Script time in seconds (sum of dt), only for the log of the throw times.
local clock = 0;
local stoneRequestTime = 0;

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
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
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

-- Attention: The latch of applyRequiredForceForVelocity pulls the body back to the commanded vertical speed in every physics step, gravity only
-- comes on top for one step. Lifted up by Lax, the mandrill sank very slowly to the ground (despite gravity -29.9). While it falls, the latch
-- steers only sideways and gravity acts fully. Called every frame, also in states that do not drive (the old latch stays active there).
local function keepFalling()
    if (physicsComponent:getVelocity().y < -0.1) then
        physicsComponent:setVerticalLatchFree();
    end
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

-- Attention: setPosition on a physics body (teleport) waits for the render thread twice (position and orientation, about one rendered frame
-- each). Called every logic step for the held stone, the whole simulation got slow near a mandrill. So it is set only once when the stone comes
-- (dt nil) or when it is far off, else the velocity carries it to the hand within this step.
local function holdStoneAtHand(stonePhysics, dt)
    local hand = getHandPosition();
    local delta = hand - stonePhysics:getPosition();
    if (nil == dt or dt <= 0 or delta:length() > 1.0) then
        stonePhysics:setPosition(hand);
        stonePhysics:setVelocity(Vector3(0, 0, 0));
    else
        stonePhysics:setVelocity(delta * (1 / dt));
    end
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

local function logTime(text)
    log("[Mandrill] t=" .. string.format("%.3f", clock) .. " " .. mandrill:getName() .. ": " .. text);
end

local function launchStone(stone, stonePhysics)
    local gravity = math.abs(stonePhysics:getGravity().y);
    if (gravity < 0.1) then
        gravity = 20.0;
    end
    -- Attention: formerly applyRequiredForceForJumpVelocity. The stone was held with setVelocity(0) every frame before, and the stone often
    -- only dropped out of the hand (about 30 cm). Its velocity is now set directly, once (not the latched applyRequiredForceForVelocity,
    -- which would hold the stone at that velocity, no arc). Gravity makes the arc.
    local position = getHandPosition();
    stonePhysics:setPosition(position);
    local velocity = getThrowVelocity(position, gravity);
    stonePhysics:setVelocity(velocity);
    stonePhysics:applyOmegaForce(Vector3(0, 0, -facingSign * MANDRILL.stoneSpin));
    --logTime("stone thrown (phase " .. phase .. ") from " .. toString(position) .. " with velocity " .. toString(velocity));

    -- The sound at the release, not when the clone comes (it comes before the throw now).
    local throwSound = mandrill:getSimpleSoundComponentFromName("Throw");
    if (nil ~= throwSound) then
        throwSound:setActivated(false);
        throwSound:setActivated(true);
    end
end

local function launchHeldStones()
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(stones) do
        if (true == entry.held) then
            local stone = controller:getGameObjectFromId(id);
            if (nil ~= stone) then
                entry.held = false;
                entry.age = 0;
                launchStone(stone, stone:getPhysicsActiveComponent());
            end
        end
    end
end

-- The throw is broken off (a hit, a blow, the player ran into it, he left the range): the stone in the hand is removed, and a clone
-- that is still on its way too (see onStoneSpawned).
local function removeHeldStones()
    stoneWanted = false;
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(stones) do
        if (true == entry.held) then
            stones[id] = nil;
            controller:deleteGameObject(id);
        end
    end
end

-- A stone waits in the hand for the release.
local function hasStoneInHand()
    for id, entry in pairs(stones) do
        if (true == entry.held and entry.holdTimer < 0) then
            return true;
        end
    end
    return false;
end

-- One stone per activation (Spawn Count 1). setActivated resets the count, Keep Alive leaves the stones in the air alone.
local function requestStone()
    if (true == hasStoneInHand()) then
        do return end;
    end
    -- Requested, but no clone came: the request is repeated (the spawner is activated again), else the mandrill never had a stone again.
    if (true == stoneWanted) then
        if (clock - stoneRequestTime < MANDRILL_STONE_RETRY) then
            do return end;
        end
        --logTime("no stone came " .. string.format("%.3f", clock - stoneRequestTime) .. " s after the request, requested again (spawner activated: " .. tostring(spawner:isActivated()) .. ")");
    end
    stoneWanted = true;
    stoneRequestTime = clock;
    --logTime("stone requested");
    spawner:setActivated(false);
    spawner:setActivated(true);
end

local function onStoneSpawned(spawnedGameObject, originGameObject)
    if (true == isDead or nil == player or nil == spawnedGameObject) then
        do return end;
    end

    local stone = AppStateManager:getGameObjectController():castGameObject(spawnedGameObject);
    -- The throw was broken off before the clone came.
    if (false == stoneWanted) then
        --logTime("stone came, but is not wanted anymore: deleted");
        AppStateManager:getGameObjectController():deleteGameObject(stone:getId());
        do return end;
    end
    stoneWanted = false;

    local stonePhysics = stone:getPhysicsActiveComponent();
    if (nil == stonePhysics) then
        do return end;
    end

    -- The clone comes a few frames after it was spawned (and is shown 0.25 s after that). It is held in the hand until the release of the
    -- throw clip (releaseStone). Came it only after the release, it is still held for MANDRILL.holdTime (thrown at once, it was already
    -- about a meter away when it was seen first), see updateStones.
    holdStoneAtHand(stonePhysics);

    local holdTimer = -1;
    if ("windup" ~= phase and "idle" ~= phase) then
        holdTimer = MANDRILL.holdTime;
    end
    stones[tostring(stone:getId())] = { age = 0, lastVelocityY = 0, hitTimer = -1, held = true, holdTimer = holdTimer };
    --logTime("stone in the hand, " .. string.format("%.3f", clock - stoneRequestTime) .. " s after the request (phase " .. phase .. ")");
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

            if (true == entry.held) then
                -- Still in the hand: stays there (the mandrill may still move). Waiting for the release (holdTimer < 0), or thrown after
                -- holdTimer.
                if (true == isDead) then
                    entry.held = false;
                elseif (entry.holdTimer < 0) then
                    holdStoneAtHand(stone:getPhysicsActiveComponent(), dt);
                else
                    entry.holdTimer = entry.holdTimer - dt;
                    if (entry.holdTimer > 0) then
                        holdStoneAtHand(stone:getPhysicsActiveComponent(), dt);
                    else
                        entry.held = false;
                        entry.age = 0;
                        launchStone(stone, stone:getPhysicsActiveComponent());
                    end
                end
            elseif (entry.age >= STONE_LIFE_TIME and entry.hitTimer < 0) then
                stones[id] = nil;
                controller:deleteGameObject(id);
            elseif (entry.hitTimer >= 0) then
                entry.hitTimer = entry.hitTimer + dt;
                if (entry.hitTimer >= MANDRILL.removeAfterHitDelay) then
                    stones[id] = nil;
                    controller:deleteGameObject(id);
                end
            else
                local deltaY = position.y - playerPosition.y;
                -- STONE_HIT_EXTRA: it hurts a bit before it touches the body, so a swing of the cudgel can not knock it away first (the
                -- stone stopped by the cudgel was taken as landed and removed without a hit).
                local hitsPlayer = math.abs(position.x - playerPosition.x) <= MANDRILL.playerHalfWidth + MANDRILL.stoneRadius + STONE_HIT_EXTRA
                    and deltaY >= -MANDRILL.stoneRadius and deltaY <= MANDRILL.playerHeight + MANDRILL.stoneRadius;
                -- On the ground: it was falling and is suddenly stopped (or bounces up).
                local landed = entry.age > MANDRILL.minAirTime and entry.lastVelocityY < -MANDRILL.landSpeed and velocity.y > -MANDRILL.landSpeed * 0.3;

                if (true == hitsPlayer) then
                    entry.hitTimer = 0;
                    -- The player's script hurts the player like for any projectile (tryStartEnemyAttack, isProjectile), also when the
                    -- stone is still a little in front of him.
                    local eventData = {};
                    eventData["enemyId"] = stone:getId();
                    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
                elseif (true == landed) then
                    -- On a box (category BOUNCE_CATEGORIES) it stays and bounces off, the spawner removes it after its life time.
                    local below = stone:getPhysicsActiveComponent():getContactBelow2(0, Vector3(0, 0, 0), false, BOUNCE_CATEGORIES, false);
                    local onBounceObject = nil ~= below and nil ~= below:getHitGameObject() and below:getHeight() <= MANDRILL.stoneRadius + 0.3;
                    if (false == onBounceObject) then
                        stones[id] = nil;
                        controller:deleteGameObject(id);
                    end
                end
                entry.lastVelocityY = velocity.y;
            end
        end
    end
end

local function startSwipe()
    stopWalking(false);
    removeHeldStones();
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
    -- Normally the stone is in the hand already (see the idle phase in update). If not (it did not come in time), it is requested now
    -- and thrown as soon as it comes.
    requestStone();
    --logTime("throw clip started, stone in the hand: " .. tostring(hasStoneInHand()));
end

local function releaseStone()
    phase = "throw";
    phaseTimer = 0;
    --logTime("release (RELEASE_TIME " .. RELEASE_TIME .. ")");
    launchHeldStones();
end

-- The player ran into the mandrill: it hurts at once, and the mandrill strikes with its throw clip.
local function isPlayerTouching()
    local delta = player:getPosition() - mandrill:getPosition();
    return math.abs(delta.x) <= TOUCH_REACH_X and delta.y >= -MANDRILL.meleeReachY * 0.5 and delta.y <= MANDRILL.meleeReachY;
end

local function touchPlayer()
    touchCooldown = TOUCH_COOLDOWN;
    facePlayer();
    if ("swipe" ~= phase) then
        startSwipe();
    end
    -- The blow of this swipe is already done.
    swipeStruck = true;
    strikePlayer();
end

local function endThrow()
    -- Broken off before the release (the player left the range): no stone.
    if ("windup" == phase) then
        removeHeldStones();
    end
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
    spawner:setLifeTimeMS(0);
    spawner:setOffsetPosition(MANDRILL.handOffset);
    spawner:setActivated(false);
    spawner:reactOnSpawn(onStoneSpawned);

    phase = "idle";
    phaseTimer = 0;
    -- Not right on arrival in the room.
    cooldown = MANDRILL.firstThrowDelay;
    meleeCooldown = 0;
    touchCooldown = 0;
    stoneWanted = false;
    stoneRequestTime = 0;
    clock = 0;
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
    removeHeldStones();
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

    clock = clock + dt;

    -- The stones still fly while the mandrill is dead.
    updateStones(dt);

    if (true == isDead) then
        do return end;
    end

    keepFalling();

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
    if (touchCooldown > 0) then
        touchCooldown = touchCooldown - dt;
    end

    -- Ran into it: hurts at once (the i-frames of the player space the hits).
    if (touchCooldown <= 0 and true == isPlayerTouching()) then
        touchPlayer();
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
        -- No stone in the hand while it patrols (a clone still on its way is deleted when it comes, see onStoneSpawned).
        removeHeldStones();
        patrol();
        do return end;
    end

    stopWalking(true);
    facePlayer();
    phaseTimer = phaseTimer + dt;

    if ("idle" == phase) then
        cooldown = cooldown - dt;
        -- The stone comes into the hand shortly before the throw, see STONE_READY_LEAD.
        if (cooldown <= STONE_READY_LEAD) then
            requestStone();
        end
        -- The throw clip waits for the stone in the hand, at most MAX_STONE_WAIT seconds.
        if (cooldown <= 0 and blendLockTimer <= 0 and (true == hasStoneInHand() or cooldown <= -MAX_STONE_WAIT)) then
            startThrow();
        end
    elseif ("windup" == phase) then
        if (phaseTimer >= RELEASE_TIME) then
            releaseStone();
        end
    elseif ("throw" == phase) then
        if (phaseTimer >= MANDRILL.followThroughTime) then
            endThrow();
        end
    end
end
