module("Rhino", package.seeall);
-- Scene: Level1 (and many more). Charges when it sees the player straight ahead, see RHINO in init.lua.

require("init");

local rhino = nil;
local player = nil;
-- Event handlers compare against this id, never against rhino:getId(): an event can still reach this
-- script after the game object was deleted, and then 'rhino' points to freed memory.
local rhinoId = nil;
local profile = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;

-- Attention: must be file local, not local in connect. onEnemyHit used 'animationBlender' while it only existed
-- inside connect, so it read an undefined global (nil) and the script errored before the damage animation
-- and the energy bar.
local animationBlender = nil;

-- Runs while the damage animation plays. The rhino does not attack during that time, so the animation is never
-- cut short by its own attack.
local damageTimer = 0;

-- Asleep while the player is far away, see updateEnemySleep in init.lua.
local isAwake = true;
-- Set by onEnemyDead: a dead enemy is never put to sleep or woken up again.
local isDead = false;

-- Enemy balance 2026-12-07: after a hit the rhino turns away and walks off for profile.backoffTime (its path turned around), then it turns
-- back. Its back is open to the player then. Not again while it backs off.
local backoffTimer = 0;

-- The charge (RHINO in init.lua): it only looks straight ahead. Sees it the player in front of it (ray of sight), it scrapes (windup),
-- runs at him at full speed (run) and brakes (brake) when it reaches him, runs past him, has a wall or an edge in front of it or the
-- time is up. Then it goes back to its path, which turns it round. One table (Lua 5.1 allows at most 60 upvalues per function).
-- phase: nil = walks its path. sign: +1 runs to +x, -1 to -x. cooldown: no new charge before it is 0.
local charge = { phase = nil, timer = 0, cooldown = 0, sign = 1 };
local physicsComponent = nil;

Rhino = {}

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function setPathWalking(walking)
    local pathFollowComponent = rhino:getAiPathFollowComponent();
    if (nil == pathFollowComponent) then
        do return end;
    end
    local movingBehavior = pathFollowComponent:getMovingBehavior();
    if (nil == movingBehavior) then
        do return end;
    end
    if (true == walking) then
        movingBehavior:setBehavior(BehaviorType.FOLLOW_PATH);
    else
        movingBehavior:setBehavior(BehaviorType.NONE);
    end
end

-- Only gravity pulls it down, the latched velocity never holds it up.
local function drive(velocityX)
    local velocityY = math.min(physicsComponent:getVelocity().y, 0);
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocityX, velocityY, 0));
end

local function getFacingSign()
    local forward = rhino:getOrientation() * rhino:getDefaultDirection();
    if (forward.x < 0) then
        return -1;
    end
    return 1;
end

-- Whether a ray from 'from' to 'to' hits nothing of RHINO.sightBlockingCategories (see isSegmentFree in Ankylosaurus.lua).
local function isSegmentFree(from, to)
    local contactData = physicsComponent:getContactOnLine(from, to, RHINO.sightBlockingCategories);
    local hitGameObject = contactData:getHitGameObject();
    if (nil == hitGameObject) then
        -- A hit without game object still reports a height below 500, nothing hit reports 500.
        return contactData:getHeight() >= 500.0;
    end
    return "Item" == hitGameObject:getCategory();
end

-- The player straight ahead, not further than RHINO.sightDistance, about at its height and nothing in between.
local function canSeePlayer()
    local sign = getFacingSign();
    local position = rhino:getPosition();
    local playerPosition = player:getPosition();
    local ahead = (playerPosition.x - position.x) * sign;
    if (ahead <= 0 or ahead > RHINO.sightDistance or math.abs(playerPosition.y - position.y) > RHINO.sightMaxDy) then
        return false;
    end
    local eye = position + Vector3(0, RHINO.eyeHeight, 0);
    local target = Vector3(playerPosition.x, playerPosition.y + RHINO.eyeHeight, position.z);
    return true == isSegmentFree(eye, target);
end

-- A wall in front of it or no ground ahead (an edge): the run stops there.
local function isBlockedAhead(sign)
    local position = rhino:getPosition();
    local wallFrom = position + Vector3(0, RHINO.eyeHeight, 0);
    local wallTo = wallFrom + Vector3(sign * RHINO.wallCheckDistance, 0, 0);
    if (false == isSegmentFree(wallFrom, wallTo)) then
        return true;
    end
    local groundFrom = position + Vector3(sign * RHINO.edgeCheckDistance, 0.5, 0);
    local groundTo = position + Vector3(sign * RHINO.edgeCheckDistance, -RHINO.edgeCheckDepth, 0);
    return true == isSegmentFree(groundFrom, groundTo);
end

local function startWindup()
    charge.phase = "windup";
    charge.timer = RHINO.windupTime;
    charge.sign = getFacingSign();
    setPathWalking(false);
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_2, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, true);
    playEnemyTelegraphSound(rhino);
end

local function startBrake()
    charge.phase = "brake";
    charge.timer = RHINO.brakeTime;
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, true);
end

-- Back to its path (also after a hit, death or sleep). withPath false: the path stays as it is (asleep or dead).
local function endCharge(withPath)
    local wasCharging = nil ~= charge.phase;
    charge.phase = nil;
    charge.timer = 0;
    charge.cooldown = RHINO.chargeCooldown;
    if (true == wasCharging and true == withPath) then
        setPathWalking(true);
    end
end

-- Returns true while the charge runs (the update does nothing else then).
local function updateCharge(dt)
    if (charge.cooldown > 0) then
        charge.cooldown = charge.cooldown - dt;
    end

    if (nil == charge.phase) then
        if (charge.cooldown <= 0 and backoffTimer <= 0 and nil ~= physicsComponent and false == isEnemyStunned(rhinoId) and true == canSeePlayer()) then
            startWindup();
            return true;
        end
        return false;
    end

    charge.timer = charge.timer - dt;
    if ("windup" == charge.phase) then
        drive(0);
        if (charge.timer <= 0) then
            charge.phase = "run";
            charge.timer = RHINO.maxRunTime;
            animationBlender:blend5(AnimationBlender.ANIM_RUN, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, true);
        end
    elseif ("run" == charge.phase) then
        local delta = player:getPosition() - rhino:getPosition();
        if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
            -- Runs into him: the blow at once (touch), see onEnemyNearPlayer in PrehistoricLax.lua.
            local eventData = {};
            eventData["enemyId"] = rhinoId;
            eventData["touch"] = true;
            AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
            startBrake();
        elseif (charge.timer <= 0 or delta.x * charge.sign < -RHINO.overshootDistance or true == isBlockedAhead(charge.sign) or true == isEnemyStunned(rhinoId)) then
            startBrake();
        else
            drive(charge.sign * RHINO.runSpeed);
        end
    else
        drive(0);
        if (charge.timer <= 0) then
            endCharge(true);
            endEnemyDamageAnimation(animationBlender, profile);
            return false;
        end
    end
    return true;
end

Rhino["connect"] = function(gameObject)
    rhino = AppStateManager:getGameObjectController():castGameObject(gameObject);
    rhinoId = rhino:getId();
    profile = getEnemyProfile(rhino:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);

    energyBar = rhino:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;

    damageTimer = 0;
    backoffTimer = 0;
    isAwake = true;
    isDead = false;
    physicsComponent = rhino:getPhysicsRagDollComponentV2();
    charge.phase = nil;
    charge.timer = 0;
    charge.cooldown = RHINO.firstChargeDelay;

    animationBlender = rhino:getAnimationComponentV2():getAnimationBlender();
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Rhino_Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Rhino_Idle_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Rhino_Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Rhino_Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_WALK, "Rhino_Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Rhino_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Rhino_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Rhino_Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Rhino_Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Rhino_Kick");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Rhino_Roll_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Rhino_Damage");

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Rhino["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Rhino["onEnemyDead"]);
end

Rhino["disconnect"] = function()
    -- Called at simulation stop AND when the rhino is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;

    rhino = nil;
    player = nil;
    energyBar = nil;
    rhinoId = nil;
    profile = nil;
    animationBlender = nil;
    physicsComponent = nil;
    charge.phase = nil;
    charge.timer = 0;
    damageTimer = 0;
    backoffTimer = 0;
    isAwake = true;
    isDead = false;
end

Rhino["onEnemyHit"] = function(eventData)
    -- The event fires for ANY hit enemy - only react if it's this one.
    if (eventData["enemyId"] ~= rhinoId) then
        do return end;
    end
    
    -- A hit ends the charge: back on its path, then the back-off below turns it round.
    endCharge(true);

    -- Restarted on every hit, so a second blow extends the reaction instead of cutting it off.
    damageTimer = startEnemyDamageAnimation(animationBlender, profile, rhino);

    -- Backs off: turns its path around, see update.
    if (backoffTimer <= 0 and nil ~= profile.backoffTime and profile.backoffTime > 0) then
        local pathFollowComponent = rhino:getAiPathFollowComponent();
        if (nil ~= pathFollowComponent) then
            pathFollowComponent:turnAround();
            backoffTimer = profile.backoffTime;
        end
    end

    showEnergyBar(eventData["remainingEnergy"]);
end

Rhino["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= rhinoId) then
        do return end;
    end

    -- Only if the bar is up anyway (the enemy was hit shortly before). Killed with one blow, the
    -- bar is not shown at all.
    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    -- WeaponStick already switched the AI off (BehaviorType.NONE), so nothing drives the body
    -- anymore and the ragdoll can take over in this very frame - no waiting.
    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end
    
    rhino:getSimpleSoundComponentFromName("Death"):setActivated(true);

    local ragDollComponent = rhino:getPhysicsRagDollComponentV2();
    ragDollComponent:setState("Ragdolling");
    -- ONE impulse, not the latched applyRequiredForceForVelocity, which would hold the body at a
    -- constant velocity.
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    isDead = true;
    endCharge(false);
    AppStateManager:getGameObjectController():deleteDelayedGameObject(rhinoId, profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Rhino["update"] = function(dt)
    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    -- The damage animation runs its full time, then the rhino goes back to its locomotion. While it runs no
    -- EnemyNearPlayerEvent is sent, so the player's script does not start an attack that would blend over it.
    -- Far away from the player: no AI, no animation and nothing else of this update.
    isAwake = updateEnemySleep(rhino, player, isAwake, isDead, profile);
    if (false == isAwake) then
        -- Fell asleep in the middle of a charge: the sleep already stopped its path, waking up starts it again.
        endCharge(false);
        do return end;
    end

    -- The back-off is over: it turns back to the player.
    if (backoffTimer > 0) then
        backoffTimer = backoffTimer - dt;
        if (backoffTimer <= 0) then
            backoffTimer = 0;
            local pathFollowComponent = rhino:getAiPathFollowComponent();
            if (nil ~= pathFollowComponent) then
                pathFollowComponent:turnAround();
            end
        end
    end

    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
        end
        do return end;
    end

    if (true == updateCharge(dt)) then
        do return end;
    end

    -- Tells the player's script every frame while the player is within the attack reach. The
    -- player's script decides whether the attack may start (cooldown, i-frames, trade rule).
    local delta = player:getPosition() - rhino:getPosition();
    if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
        local eventData = {};
        eventData["enemyId"] = rhinoId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
