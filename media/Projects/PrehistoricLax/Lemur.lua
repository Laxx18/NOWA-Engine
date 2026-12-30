module("Lemur", package.seeall);
-- Scenes: Level10, Level23

require("init");

-- The lemur on the ceiling (TagName "Lemur", see LEMUR and EnemyProfiles.Lemur in init.lua).
--
-- It hangs upside down under a ceiling: its gravity points up, so it is pressed against the ceiling and walks there to and fro between
-- the two waypoints of its AiPathFollowComponent (the component only holds the waypoints, Activated false in the scene). When the player
-- will be below it, it chatters (Idle_2 and the "Telegraph" sound), lets go and falls on him with a somersault: the fall hurts by the
-- touch itself. A player who stops or turns at the chatter is missed.
--
-- On the ground it is a small fighter: it runs to the player and strikes with Roll_In_Place (the normal enemy attack of the player's
-- script). After LEMUR.groundTime or after LEMUR.climbAfterHits hits it jumps back up to the ceiling above it, if there is one.
-- A blow while it hangs knocks it down. Without energy it dies: ragdoll (Lemur.rag), thrown away and deleted, like the frog.
--
-- Its game object has no up vector (PhysicsRagDollComponentV2 ConstraintDirection 0 0 0), the orientation is held here on all axes.
-- Sounds of the game object: "Telegraph" (the chatter before the drop), "Hurt", "Death".

local lemur = nil;
local player = nil;
local playerPhysics = nil;
-- Event handlers compare against this id, never against lemur:getId() (see Rhino.lua).
local lemurId = nil;
local profile = nil;
local physicsComponent = nil;
local animationBlender = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;
local attackEndedListenerId = nil;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;
local isDead = false;

-- The gravity of the scene (down) and its strength. On the ceiling the lemur gets the same strength upwards.
local originalGravity = nil;
local gravityStrength = 29.9;
local gravityUp = false;

-- The two ends of the way on the ceiling, x only. targetIndex: the end it walks to now.
local wayPoints = {};
local targetIndex = 2;
local endPauseTimer = 0;

-- "ceiling": hangs and walks, "telegraph": chatters before the drop, "drop": falls, "ground": fights on the ground, "climb": jumps back up.
local phase = "ceiling";
local phaseTimer = 0;
local dropCooldownTimer = 0;
local touchedPlayer = false;
local flipDone = false;
local groundTimer = 0;
local groundHits = 0;
local damageTimer = 0;
local facingSign = 1;
local currentAnimation = nil;

Lemur = {}

-- The clips of Lemur.mesh: Failure, Fall, Idle, Idle_2, Jump_Up, Land, Roll, Roll_In_Place, Run, Run_In_Place, Sleep, Success, Talk,
-- Walk, Walk_In_Place. Only the _In_Place clips move it, the body is driven here. There is no damage clip, Failure is the hit reaction.
local function registerAnimations()
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Idle_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Roll_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Failure");
end

-- Blends only when the clip changes, so a looping clip is not restarted every frame.
local function playAnimation(animation, loop)
    if (currentAnimation == animation) then
        do return end;
    end
    currentAnimation = animation;
    animationBlender:blend5(animation, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, loop);
end

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function setGravityUp(up)
    gravityUp = up;
    if (true == up) then
        physicsComponent:setGravity(Vector3(0, gravityStrength, 0));
    else
        physicsComponent:setGravity(originalGravity);
    end
end

-- The horizontal velocity is latched by the physics, the vertical one is left to gravity (see Mandrill.lua). On the ceiling gravity
-- points up, so there the speed towards the ceiling is left free.
local function drive(velocityX)
    local velocityY = physicsComponent:getVelocity().y;
    if (true == gravityUp) then
        velocityY = math.max(velocityY, 0);
    else
        velocityY = math.min(velocityY, 0);
    end
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocityX, velocityY, 0));
end

-- While it flies along its gravity the latched vertical speed must not brake it, see setVerticalLatchFree.
local function keepFlying()
    local velocityY = physicsComponent:getVelocity().y;
    if ((true == gravityUp and velocityY > 0.1) or (false == gravityUp and velocityY < -0.1)) then
        physicsComponent:setVerticalLatchFree();
    end
end

local function getYaw(sign)
    local defaultDirection = lemur:getDefaultDirection();
    return math.atan2(sign, 0) - math.atan2(defaultDirection.x, defaultDirection.z);
end

-- Upright, looking towards +x (sign 1) or -x.
local function getGroundOrientation(sign)
    return Quaternion(Radian(getYaw(sign)), Vector3(0, 1, 0));
end

-- Upside down (half a turn around z), looking towards +x (sign 1) or -x. The half turn around z also flips the view, so the yaw is
-- the one of the other side.
local function getCeilingOrientation(sign)
    return Quaternion(Radian(math.pi), Vector3(0, 0, 1)) * Quaternion(Radian(getYaw(-sign)), Vector3(0, 1, 0));
end

-- Held every frame (a force, no setOrientation on the body).
local function holdOrientation()
    local targetOrientation = nil;
    if (true == gravityUp) then
        targetOrientation = getCeilingOrientation(facingSign);
    else
        targetOrientation = getGroundOrientation(facingSign);
    end
    physicsComponent:applyOmegaForceRotateTo(targetOrientation, Vector3(1, 1, 1), LEMUR.turnStrength);
end

-- The world up of its body: (0, 1, 0) upright, (0, -1, 0) upside down.
local function getBodyUp()
    return lemur:getOrientation() * Vector3(0, 1, 0);
end

-- The somersault: a turning speed around z until the body points the wanted way (up for the drop, down for the climb), then the normal hold.
local function updateFlip(wantUp)
    if (true == flipDone) then
        holdOrientation();
        do return end;
    end
    local upY = getBodyUp().y;
    if ((true == wantUp and upY > 0.85) or (false == wantUp and upY < -0.85)) then
        flipDone = true;
        holdOrientation();
        do return end;
    end
    local spin = facingSign * math.pi / LEMUR.flipTime;
    if (false == wantUp) then
        spin = -spin;
    end
    physicsComponent:applyOmegaForce(Vector3(0, 0, spin));
end

-- Whether a ray of its physics from 'from' to 'to' hits nothing of LEMUR.sightBlockingCategories (see isSegmentFree in Ankylosaurus.lua).
local function isSegmentFree(from, to)
    if ((to - from):length() < 0.05) then
        return true;
    end
    local contactData = physicsComponent:getContactOnLine(from, to, LEMUR.sightBlockingCategories);
    local hitGameObject = contactData:getHitGameObject();
    if (nil == hitGameObject) then
        -- A hit without game object still reports a height below 500, nothing hit reports 500.
        return contactData:getHeight() >= 500.0;
    end
    return "Item" == hitGameObject:getCategory();
end

-- A ceiling above it within LEMUR.climbMaxHeight, measured from above its head.
local function hasCeilingAbove()
    local from = lemur:getPosition() + Vector3(0, 1.2, 0);
    local to = lemur:getPosition() + Vector3(0, LEMUR.climbMaxHeight, 0);
    return false == isSegmentFree(from, to);
end

-- The x of both waypoints. Without waypoints it walks around its start position.
local function readWayPoints()
    wayPoints = {};
    local pathFollow = lemur:getAiPathFollowComponent();
    if (nil ~= pathFollow) then
        for i = 0, pathFollow:getWaypointsCount() - 1 do
            local wayPoint = AppStateManager:getGameObjectController():getGameObjectFromId(pathFollow:getWaypointId(i));
            if (nil ~= wayPoint) then
                wayPoints[#wayPoints + 1] = wayPoint:getPosition().x;
            end
        end
    end

    if (#wayPoints < 2) then
        local x = lemur:getPosition().x;
        wayPoints = { x - LEMUR.fallbackRange, x + LEMUR.fallbackRange };
        log("[Lemur] " .. lemur:getName() .. " has no two waypoints, it walks around its start position.");
    end
end

local function getPlayerSign()
    if (player:getPosition().x < lemur:getPosition().x) then
        return -1;
    end
    return 1;
end

local function enterPhase(newPhase)
    phase = newPhase;
    phaseTimer = 0;
end

local function startDrop()
    enterPhase("drop");
    touchedPlayer = false;
    flipDone = false;
    setGravityUp(false);
    -- Released, so the turning speed of the somersault is not fought by the last hold.
    physicsComponent:applyOmegaForce(Vector3(0, 0, 0));
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(0, -LEMUR.dropPushVelocity, 0));
    playAnimation(AnimationBlender.ANIM_FALL, true);
end

local function startClimb()
    enterPhase("climb");
    flipDone = false;
    setGravityUp(true);
    physicsComponent:applyOmegaForce(Vector3(0, 0, 0));
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(0, LEMUR.climbJumpVelocity, 0));
    playAnimation(AnimationBlender.ANIM_JUMP_START, false);
end

local function landOnGround()
    enterPhase("ground");
    groundTimer = 0;
    groundHits = 0;
    dropCooldownTimer = LEMUR.dropCooldown;
    currentAnimation = nil;
    playAnimation(AnimationBlender.ANIM_JUMP_END, false);
end

local function landOnCeiling()
    enterPhase("ceiling");
    endPauseTimer = LEMUR.endPauseTime;
    currentAnimation = nil;
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);
end

-- Whether the player will be below it after the wind-up and the fall, with a free view down to him.
local function isPlayerBelow()
    if (dropCooldownTimer > 0) then
        return false;
    end
    local lemurPosition = lemur:getPosition();
    local playerPosition = player:getPosition();
    local height = lemurPosition.y - playerPosition.y;
    if (height <= 0.5 or height > LEMUR.dropMaxHeight) then
        return false;
    end

    local fallTime = math.sqrt(2.0 * LEMUR.fallEstimateHeight / gravityStrength);
    local playerVelocityX = 0;
    if (nil ~= playerPhysics) then
        playerVelocityX = playerPhysics:getVelocity().x;
    end
    local predictedX = playerPosition.x + playerVelocityX * (LEMUR.telegraphTime + fallTime);
    if (math.abs(predictedX - lemurPosition.x) > LEMUR.dropTriggerX) then
        return false;
    end

    return isSegmentFree(lemurPosition - Vector3(0, 1.2, 0), playerPosition + Vector3(0, 1.0, 0));
end

local function updateCeiling(dt)
    if (true == isPlayerBelow()) then
        enterPhase("telegraph");
        drive(0);
        currentAnimation = nil;
        playAnimation(AnimationBlender.ANIM_IDLE_2, true);
        playEnemyTelegraphSound(lemur);
        do return end;
    end

    if (endPauseTimer > 0) then
        endPauseTimer = endPauseTimer - dt;
        drive(0);
        playAnimation(AnimationBlender.ANIM_IDLE_1, true);
        do return end;
    end

    local deltaX = wayPoints[targetIndex] - lemur:getPosition().x;
    if (math.abs(deltaX) <= LEMUR.goalRadius) then
        if (1 == targetIndex) then
            targetIndex = 2;
        else
            targetIndex = 1;
        end
        endPauseTimer = LEMUR.endPauseTime;
        drive(0);
        do return end;
    end

    if (deltaX < 0) then
        facingSign = -1;
    else
        facingSign = 1;
    end
    drive(facingSign * LEMUR.ceilingWalkSpeed);
    playAnimation(AnimationBlender.ANIM_WALK_NORTH, true);
end

local function sendNearPlayer(touch)
    local eventData = {};
    eventData["enemyId"] = lemurId;
    if (true == touch) then
        eventData["touch"] = true;
    end
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
end

-- The fall hurts by the touch itself (hitPlayerByTouch), once per drop.
local function updateDropTouch()
    if (true == touchedPlayer or physicsComponent:getVelocity().y > -1.0) then
        do return end;
    end
    local center = lemur:getPosition() + getBodyUp() * LEMUR.bodyCenterHeight;
    local playerCenter = player:getPosition() + Vector3(0, 0.7, 0);
    if (math.abs(center.x - playerCenter.x) <= LEMUR.touchHalfWidth and math.abs(center.y - playerCenter.y) <= LEMUR.touchHalfHeight) then
        touchedPlayer = true;
        sendNearPlayer(true);
    end
end

local function hasLanded()
    if (phaseTimer > LEMUR.maxAirTime) then
        return true;
    end
    return phaseTimer > LEMUR.minAirTime and math.abs(physicsComponent:getVelocity().y) < LEMUR.landVelocity;
end

local function updateGround(dt)
    groundTimer = groundTimer + dt;

    -- Its blow runs (the player's script plays ANIM_ATTACK_1): it stands still and is not turned.
    if (true == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1)) then
        drive(0);
        currentAnimation = nil;
        do return end;
    end

    if (groundTimer >= LEMUR.groundTime and true == hasCeilingAbove()) then
        startClimb();
        do return end;
    end

    local delta = player:getPosition() - lemur:getPosition();
    if (math.abs(delta.x) > LEMUR.activeDistanceX or math.abs(delta.y) > LEMUR.activeDistanceY) then
        drive(0);
        playAnimation(AnimationBlender.ANIM_IDLE_1, true);
        do return end;
    end

    facingSign = getPlayerSign();
    if (math.abs(delta.x) > profile.attackReach * 0.8) then
        drive(facingSign * LEMUR.groundRunSpeed);
        playAnimation(AnimationBlender.ANIM_RUN, true);
    else
        drive(0);
        playAnimation(AnimationBlender.ANIM_IDLE_1, true);
    end

    if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
        sendNearPlayer(false);
    end
end

Lemur["connect"] = function(gameObject)
    lemur = AppStateManager:getGameObjectController():castGameObject(gameObject);
    lemurId = lemur:getId();
    profile = getEnemyProfile(lemur:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    playerPhysics = nil;
    if (nil ~= player) then
        playerPhysics = player:getPhysicsActiveComponent();
    end
    physicsComponent = lemur:getPhysicsRagDollComponentV2();

    energyBar = lemur:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;
    isDead = false;

    animationBlender = lemur:getAnimationComponentV2():getAnimationBlender();
    registerAnimations();
    currentAnimation = nil;
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);

    originalGravity = physicsComponent:getGravity();
    gravityStrength = math.abs(originalGravity.y);
    if (gravityStrength < 0.1) then
        gravityStrength = 29.9;
        originalGravity = Vector3(0, -gravityStrength, 0);
    end

    readWayPoints();
    targetIndex = 2;
    facingSign = 1;
    if (wayPoints[2] < lemur:getPosition().x) then
        facingSign = -1;
    end

    -- Hangs from the start: upside down (only here, at the start, never per frame), its gravity up.
    physicsComponent:setOrientation(getCeilingOrientation(facingSign));
    setGravityUp(true);
    enterPhase("ceiling");
    -- Not all lemurs walk in the same rhythm.
    endPauseTimer = math.random() * LEMUR.endPauseTime;
    dropCooldownTimer = 0;
    groundTimer = 0;
    groundHits = 0;
    damageTimer = 0;
    touchedPlayer = false;
    flipDone = true;

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Lemur["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Lemur["onEnemyDead"]);
    attackEndedListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyAttackEndedEvent, Lemur["onEnemyAttackEnded"]);
end

Lemur["disconnect"] = function()
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        enemyHitListenerId = nil;
    end
    if (nil ~= enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        enemyDeadListenerId = nil;
    end
    if (nil ~= attackEndedListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(attackEndedListenerId);
        attackEndedListenerId = nil;
    end

    -- The scene gravity back for the editor (the snapshot restores the component, this keeps it clean anyway).
    if (nil ~= physicsComponent and nil ~= originalGravity and false == isDead) then
        physicsComponent:setGravity(originalGravity);
    end

    lemur = nil;
    player = nil;
    playerPhysics = nil;
    lemurId = nil;
    profile = nil;
    physicsComponent = nil;
    animationBlender = nil;
    energyBar = nil;
    energyBarTimer = 0;
    isDead = false;
    originalGravity = nil;
    gravityUp = false;
    wayPoints = {};
    currentAnimation = nil;
end

-- A blow that does not kill. Hanging: it is knocked down. On the ground: the flinch, and after LEMUR.climbAfterHits hits it flees up.
Lemur["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= lemurId or true == isDead) then
        do return end;
    end

    if (nil ~= eventData["remainingEnergy"]) then
        showEnergyBar(eventData["remainingEnergy"]);
    end

    if ("ceiling" == phase or "telegraph" == phase) then
        playEnemyHurtSound(lemur);
        startDrop();
        do return end;
    end

    if ("ground" == phase) then
        groundHits = groundHits + 1;
        currentAnimation = AnimationBlender.ANIM_TAKE_DAMAGE;
        damageTimer = startEnemyDamageAnimation(animationBlender, profile, lemur);
        if (groundHits >= LEMUR.climbAfterHits) then
            -- Flees up right after the flinch.
            groundTimer = LEMUR.groundTime;
        end
        do return end;
    end

    playEnemyHurtSound(lemur);
end

-- Its blow is over: the player's script blended its locomotion clip, the next clip of the lemur has to be blended again.
Lemur["onEnemyAttackEnded"] = function(eventData)
    if (eventData["enemyId"] ~= lemurId) then
        do return end;
    end
    currentAnimation = nil;
end

-- The last blow: ragdoll, thrown away in the direction of the blow, deleted after profile.deathDeleteDelay.
Lemur["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= lemurId or true == isDead) then
        do return end;
    end

    isDead = true;

    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    local directionX = 1;
    if (nil ~= eventData["hitDirection"] and eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    local deathSound = lemur:getSimpleSoundComponentFromName("Death");
    if (nil ~= deathSound) then
        deathSound:setActivated(true);
    end

    -- Killed on the ceiling it falls down like everything else.
    physicsComponent:setGravity(originalGravity);
    gravityUp = false;
    physicsComponent:applyOmegaForce(Vector3(0, 0, 0));
    physicsComponent:setState("Ragdolling");
    local knockbackFactor = getKnockbackFactor(eventData);
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(lemurId, profile.deathDeleteDelay);
end

Lemur["update"] = function(dt)
    if (nil == lemur or nil == player) then
        do return end;
    end

    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    if (true == isDead) then
        do return end;
    end

    phaseTimer = phaseTimer + dt;
    if (dropCooldownTimer > 0) then
        dropCooldownTimer = dropCooldownTimer - dt;
    end

    if ("drop" == phase) then
        drive(0);
        keepFlying();
        updateFlip(true);
        updateDropTouch();
        if (true == hasLanded()) then
            landOnGround();
        end
        do return end;
    end

    if ("climb" == phase) then
        drive(0);
        keepFlying();
        updateFlip(false);
        if (true == hasLanded()) then
            landOnCeiling();
        end
        do return end;
    end

    holdOrientation();

    if ("telegraph" == phase) then
        drive(0);
        if (phaseTimer >= LEMUR.telegraphTime) then
            startDrop();
        end
        do return end;
    end

    if ("ceiling" == phase) then
        -- The player jumped against it and its blow runs (the player's script plays ANIM_ATTACK_1): it holds still.
        if (true == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1)) then
            drive(0);
            currentAnimation = nil;
            do return end;
        end
        local delta = player:getPosition() - lemur:getPosition();
        if (math.abs(delta.x) > LEMUR.activeDistanceX or math.abs(delta.y) > LEMUR.activeDistanceY) then
            drive(0);
            do return end;
        end
        updateCeiling(dt);
        do return end;
    end

    -- On the ground.
    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        drive(0);
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
            currentAnimation = nil;
        end
        do return end;
    end

    updateGround(dt);
end
