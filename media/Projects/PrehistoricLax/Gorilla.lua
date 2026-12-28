module("Gorilla", package.seeall);
-- Scene: Level3

require("init");

---------------------------------------------------------------------------------------------------
-- Gorilla: sleeps until the player comes close, then wakes up, beats its chest (Success + "Cry"), and attacks.
--
--   Sleep  Sleep animation, zzz particle and snoring ("Sleep" sound). No AI.
--   Roar   Woken up: Success animation and the "Cry" sound, standing still. Then it hunts.
--   Hunt   The AiHuntComponent2D runs to the player and stands in front of him. The attack is started by the player's
--          script as for every enemy (EnemyNearPlayerEvent -> ANIM_ATTACK_1 = Roll_In_Place), without a wind-up: standing next
--          to it, the player gets the roll at once.
--          Steps the player back a bit, the gorilla follows him. Is he too far away for too long (Lose Distance, Give Up
--          Time of the hunt component), the gorilla lies down where it is and sleeps again.
--   Retreat Hit and run: after every roll (EnemyAttackEndedEvent of the player's script) it runs away from the
--          player for profile.retreatTime, then it turns and hunts him again. Stops early at a wall or an edge. A hit ends the
--          retreat: it stands briefly (flinch), then it chases him.
--
-- A hit wakes a sleeping gorilla at once, without the roar, and it strikes back right away (counter).
--
-- Guard: while it hunts and is not rolling, flinching or open, it guards (ENEMY_FRONT_GUARD, see WeaponStick.lua): a blow from the front
-- is blocked and answered at once with its roll (counter). After a roll it runs off (hit and run, its back is open) or, when it can not
-- (wall, edge), it stands open for GUARD_OPEN_TIME. So the player has to bait its roll, dodge it and then hit.
-- Slam: is the player SLAM_MIN_X to SLAM_MAX_X away, it jumps up and beats the ground with its fists when it lands, at most every
-- SLAM_COOLDOWN seconds. The shock wave hurts only a player on the ground within SLAM_REACH_X (BossStrikeEvent onlyGrounded): jump over it.
-- Optional on the game object: SimpleSoundComponent "Telegraph" (before the jump) and "Slam" (the landing).
-- Counter: when hit it only flinches briefly and then rolls at the player (EnemyNearPlayerEvent with counter = true, see Enemy combat
-- in PrehistoricLax.lua). Formerly every hit restarted the damage reaction, and a player who kept hitting beat it before it did anything.
---------------------------------------------------------------------------------------------------

-- Distances from the gorilla to the player, at which it wakes up. Y is generous: sleeping up on a ledge or at the top of
-- stairs it should notice the player below it, not only when he is almost up there.
-- It wakes early enough that the roar is over before the player can reach it.
local WAKE_DISTANCE_X = 7.0;
local WAKE_DISTANCE_Y = 4.0;
-- How long the gorilla roars (the beginning of the Success clip) before it attacks. Comes the player within its attack reach
-- meanwhile, the roar is cut off and it attacks at once.
local ROAR_TIME = 0.8;
-- Length of the flinch after a hit. Further hits during it do not extend it.
local COUNTER_FLINCH_TIME = 0.25;
-- How long after the flinch it still tries to counter, while the player is within its reach.
local COUNTER_WINDOW = 0.8;
-- Speed of the hunt. The Run_In_Place clip fits up to about this speed.
local CHASE_SPEED = 4.0;
-- Speed of the retreat after a roll (the same clip, Run_In_Place).
local RETREAT_SPEED = 4.0;
-- Strength of the turn away from the player at the start of the retreat (applyOmegaForceRotateTo, like the Turn Strength of the hunt).
local RETREAT_TURN_STRENGTH = 10.0;
-- The retreat stops at a wall or an edge: rays this far in front of its middle. Categories like the Ground Categories of the hunt.
local RETREAT_LOOK_AHEAD_X = 0.9;
local RETREAT_BLOCK_CATEGORIES = "Default+Platform+Conveyor+Door+BossAreaDoor+Object+Slider";
-- After a roll that is not followed by a retreat it stands open this long (no guard).
local GUARD_OPEN_TIME = 1.0;
-- The slam: player distance (x) for it, the pause between two, the crouch before the jump (Idle_2, the warning), the jump speed up,
-- the reach of the shock wave, its strength (times the profile strength) and knockback, the pause after the landing.
local SLAM_MIN_X = 2.6;
local SLAM_MAX_X = 6.0;
local SLAM_MAX_Y = 1.5;
local SLAM_COOLDOWN = 4.0;
local SLAM_CROUCH_TIME = 0.35;
local SLAM_JUMP_VELOCITY = 9.0;
local SLAM_REACH_X = 6.5;
local SLAM_STRENGTH_FACTOR = 0.8;
local SLAM_KNOCKBACK_HORIZONTAL = 6.0;
local SLAM_KNOCKBACK_UP = 6.0;
local SLAM_RECOVER_TIME = 0.6;
-- Landed: at least this long in the air and almost no vertical speed. After SLAM_MAX_AIR_TIME it counts as landed anyway.
local SLAM_MIN_AIR_TIME = 0.25;
local SLAM_MAX_AIR_TIME = 2.0;

local STATE_SLEEP = "Sleep";
local STATE_ROAR = "Roar";
local STATE_HUNT = "Hunt";
local STATE_RETREAT = "Retreat";
local STATE_SLAM = "Slam";

local gorilla = nil;
local player = nil;
-- Event handlers compare against this id, never against gorilla:getId(): an event can still reach this
-- script after the game object was deleted, and then 'gorilla' points to freed memory.
local gorillaId = nil;
local profile = nil;
local huntComponent = nil;
local animationBlender = nil;
local sleepSound = nil;
local crySound = nil;
local sleepParticle = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;
local attackEndedListenerId = nil;
local physicsComponent = nil;
-- Runs while it runs away after a roll, and the side it runs to (+1 / -1).
local retreatTimer = 0;
local retreatSign = 1;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;

-- Runs while the damage animation plays. The hunt is paused meanwhile, so the gorilla stands still.
local damageTimer = 0;

local state = STATE_SLEEP;
local roarTimer = 0;
-- The path follow component may create its moving behavior after this script's connect, so the first update stops it again.
local needsBehaviorStop = true;
local isDead = false;
-- > 0: the gorilla wants to strike back (after the flinch).
local counterTimer = 0;
-- Guard and slam in one table (Lua 5.1 allows at most 60 upvalues per function). openTimer: > 0 no guard. slamPhase: "crouch", "air",
-- "recover".
local fight = { openTimer = 0, slamCooldown = 0, slamPhase = "crouch", slamTimer = 0 };

Gorilla = {}

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- BehaviorType.NONE and not deactivating the path follow, see setEnemyAwake in init.lua.
local function stopPathFollow()
    local pathFollowComponent = gorilla:getAiPathFollowComponent();
    if (nil ~= pathFollowComponent) then
        local movingBehavior = pathFollowComponent:getMovingBehavior();
        if (nil ~= movingBehavior) then
            movingBehavior:setBehavior(BehaviorType.NONE);
            return true;
        end
    end
    return false;
end

local function setSleepEffects(active)
    if (nil ~= sleepSound) then
        sleepSound:setActivated(active);
    end
    if (nil ~= sleepParticle) then
        sleepParticle:setActivated(active);
    end
end

local function enterSleep()
    state = STATE_SLEEP;
    roarTimer = 0;

    huntComponent:setPaused(false);
    huntComponent:setActivated(false);
    -- The hunt component switched the path follow back to FOLLOW_PATH when it gave up, the gorilla must not walk its waypoints.
    stopPathFollow();

    animationBlender:blend5(AnimationBlender.ANIM_IDLE_3, AnimationBlender.BLEND_WHILE_ANIMATING, 0.4, true);
    setSleepEffects(true);
end

local function enterHunt()
    state = STATE_HUNT;
    roarTimer = 0;

    huntComponent:setActivated(true);
    huntComponent:startHunt();
end

local function enterRoar()
    state = STATE_ROAR;
    roarTimer = ROAR_TIME;

    setSleepEffects(false);
    stopPathFollow();

    animationBlender:blend5(AnimationBlender.ANIM_ACTION_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.25, true);
    if (nil ~= crySound) then
        crySound:setActivated(false);
        crySound:setActivated(true);
    end
end

-- A ray of its physics from 'from' to 'to' hits something of RETREAT_BLOCK_CATEGORIES (like isSegmentFree in Ankylosaurus.lua).
local function isSegmentBlocked(from, to)
    local contactData = physicsComponent:getContactOnLine(from, to, RETREAT_BLOCK_CATEGORIES);
    if (nil ~= contactData:getHitGameObject()) then
        return true;
    end
    -- A hit without game object still reports a height below 500, nothing hit reports 500.
    return contactData:getHeight() < 500.0;
end

-- May it run on to 'sign': ground in front of it and no wall.
local function canRetreatTo(sign)
    local position = gorilla:getPosition();
    local groundFrom = position + Vector3(sign * RETREAT_LOOK_AHEAD_X, 0.5, 0);
    local groundTo = position + Vector3(sign * RETREAT_LOOK_AHEAD_X, -1.5, 0);
    if (false == isSegmentBlocked(groundFrom, groundTo)) then
        return false;
    end
    local wallFrom = position + Vector3(0, 0.6, 0);
    local wallTo = position + Vector3(sign * RETREAT_LOOK_AHEAD_X, 0.6, 0);
    return false == isSegmentBlocked(wallFrom, wallTo);
end

-- The horizontal velocity is latched by the physics, the vertical one is left to gravity (see drive in Ankylosaurus.lua).
local function drive(velocityX)
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocityX, math.min(physicsComponent:getVelocity().y, 0), 0));
    if (physicsComponent:getVelocity().y < -0.1) then
        physicsComponent:setVerticalLatchFree();
    end
end

-- Turned towards +x (sign 1) or -x around the up axis, from the 'Default Direction' of the game object. A force, no setOrientation.
local function faceDirection(sign)
    local defaultDirection = gorilla:getDefaultDirection();
    local yaw = math.atan2(sign, 0) - math.atan2(defaultDirection.x, defaultDirection.z);
    physicsComponent:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), RETREAT_TURN_STRENGTH);
end

-- Hit and run: away from the player for profile.retreatTime. The hunt component is off meanwhile, it would steer back to him.
local function enterRetreat()
    retreatSign = 1;
    if (player:getPosition().x > gorilla:getPosition().x) then
        retreatSign = -1;
    end
    counterTimer = 0;
    -- No way out (wall or edge right behind it): it stays and fights on.
    if (nil == physicsComponent or (profile.retreatTime or 0) <= 0 or false == canRetreatTo(retreatSign)) then
        do return end;
    end

    state = STATE_RETREAT;
    retreatTimer = profile.retreatTime;
    huntComponent:setPaused(false);
    huntComponent:setActivated(false);
    animationBlender:blend5(AnimationBlender.ANIM_RUN, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
end

-- Back to the hunt: it stops, the hunt component turns it to the player and runs at him.
local function endRetreat()
    retreatTimer = 0;
    drive(0);
    enterHunt();
end

local function isPlayerNear(distanceX, distanceY)
    local delta = player:getPosition() - gorilla:getPosition();
    return math.abs(delta.x) <= distanceX and math.abs(delta.y) <= distanceY;
end

-- Front guard on or off, read by WeaponStick.lua (isBlockedByFrontArmor).
local function setGuard(on)
    if (nil == gorillaId) then
        do return end;
    end
    if (true == on) then
        ENEMY_FRONT_GUARD[gorillaId] = true;
    else
        ENEMY_FRONT_GUARD[gorillaId] = nil;
    end
end

local function playOptionalSound(name)
    local sound = gorilla:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function getPlayerSign()
    if (player:getPosition().x < gorilla:getPosition().x) then
        return -1;
    end
    return 1;
end

local function canSlam()
    if (fight.slamCooldown > 0 or nil == physicsComponent) then
        return false;
    end
    local delta = player:getPosition() - gorilla:getPosition();
    local distanceX = math.abs(delta.x);
    return distanceX >= SLAM_MIN_X and distanceX <= SLAM_MAX_X and math.abs(delta.y) <= SLAM_MAX_Y;
end

-- Crouches (the warning), then jumps. The hunt is paused meanwhile, it does not steer.
local function enterSlam()
    state = STATE_SLAM;
    fight.slamPhase = "crouch";
    fight.slamTimer = 0;
    setGuard(false);
    huntComponent:setPaused(true);
    drive(0);
    faceDirection(getPlayerSign());
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_2, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, true);
    playOptionalSound("Telegraph");
end

-- The fists hit the ground: the shock wave, only for a player on the ground (onlyGrounded), see onBossStrike in PrehistoricLax.lua.
local function slamGround()
    animationBlender:blend5(AnimationBlender.ANIM_JUMP_END, AnimationBlender.BLEND_WHILE_ANIMATING, 0.05, false);
    playOptionalSound("Slam");
    local slamParticle = gorilla:getParticleFxComponentFromName("Slam");
    if (nil ~= slamParticle) then
        slamParticle:setActivated(false);
        slamParticle:setActivated(true);
    end
    if (true == isPlayerNear(SLAM_REACH_X, SLAM_MAX_Y)) then
        local eventData = {};
        eventData["enemyId"] = gorillaId;
        eventData["sourcePosition"] = gorilla:getPosition();
        eventData["strengthFactor"] = SLAM_STRENGTH_FACTOR;
        eventData["knockbackHorizontal"] = SLAM_KNOCKBACK_HORIZONTAL;
        eventData["knockbackUp"] = SLAM_KNOCKBACK_UP;
        eventData["onlyGrounded"] = true;
        AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
    end
end

local function updateSlam(dt)
    fight.slamTimer = fight.slamTimer + dt;
    if ("crouch" == fight.slamPhase) then
        drive(0);
        faceDirection(getPlayerSign());
        if (fight.slamTimer >= SLAM_CROUCH_TIME) then
            fight.slamPhase = "air";
            fight.slamTimer = 0;
            physicsComponent:applyRequiredForceForJumpVelocity(Vector3(0, SLAM_JUMP_VELOCITY, 0));
            animationBlender:blend5(AnimationBlender.ANIM_JUMP_START, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, false);
        end
    elseif ("air" == fight.slamPhase) then
        drive(0);
        local velocityY = physicsComponent:getVelocity().y;
        if (fight.slamTimer > 0.15 and velocityY < -1.0) then
            animationBlender:blend5(AnimationBlender.ANIM_FALL, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, true);
        end
        if ((fight.slamTimer > SLAM_MIN_AIR_TIME and math.abs(velocityY) < 0.5) or fight.slamTimer > SLAM_MAX_AIR_TIME) then
            fight.slamPhase = "recover";
            fight.slamTimer = 0;
            slamGround();
        end
    else
        drive(0);
        if (fight.slamTimer >= SLAM_RECOVER_TIME) then
            fight.slamCooldown = SLAM_COOLDOWN;
            huntComponent:setPaused(false);
            animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
            enterHunt();
        end
    end
end

Gorilla["connect"] = function(gameObject)
    gorilla = AppStateManager:getGameObjectController():castGameObject(gameObject);
    gorillaId = gorilla:getId();
    profile = getEnemyProfile(gorilla:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);

    energyBar = gorilla:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;

    damageTimer = 0;
    counterTimer = 0;
    fight.openTimer = 0;
    fight.slamCooldown = 0;
    fight.slamPhase = "crouch";
    fight.slamTimer = 0;
    isDead = false;
    needsBehaviorStop = true;

    sleepSound = gorilla:getSimpleSoundComponentFromName("Sleep");
    crySound = gorilla:getSimpleSoundComponentFromName("Cry");
    sleepParticle = gorilla:getParticleFxComponentFromName("Sleep");
    if (nil == sleepParticle) then
        sleepParticle = gorilla:getParticleFxComponent();
    end

    -- Attention: the locomotion clips MUST be the *_In_Place variants. 'Walk', 'Run' and 'Roll' carry root motion: the
    -- mesh walks away from its scene node and snaps back at the end of every loop.
    -- The AiHuntComponent2D blends ANIM_RUN, ANIM_IDLE_1, ANIM_JUMP_START, ANIM_FALL and ANIM_WALK_NORTH by itself.
    -- There is no damage clip: the beginning of Failure is the hit reaction (damageDuration in the profile cuts it off).
    animationBlender = gorilla:getAnimationComponentV2():getAnimationBlender();
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Idle_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Sleep");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_WALK, "Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Roll_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Roll_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Failure");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_1, "Success");
    animationBlender:registerAnimation(AnimationBlender.ANIM_NO_IDEA, "Talk");

    -- The player is the prey. It stands still a bit inside its attack reach, so it rolls at him instead of pushing him away.
    physicsComponent = gorilla:getPhysicsActiveComponent();
    retreatTimer = 0;
    retreatSign = 1;

    huntComponent = gorilla:getAiHuntComponent2D();
    huntComponent:setTargetId(player:getId());
    huntComponent:setStopDistance(profile.attackReach * 0.8);
    huntComponent:setChaseSpeed(CHASE_SPEED);
    -- Given up (player too far away for too long): lie down and sleep again.
    huntComponent:reactOnHuntEnded(function()
        if (false == isDead) then
            enterSleep();
        end
    end);

    enterSleep();
    needsBehaviorStop = false == stopPathFollow();

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Gorilla["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Gorilla["onEnemyDead"]);
    attackEndedListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyAttackEndedEvent, Gorilla["onEnemyAttackEnded"]);
end

Gorilla["disconnect"] = function()
    setGuard(false);
    -- Called at simulation stop AND when the gorilla is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(attackEndedListenerId);
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;
    attackEndedListenerId = nil;

    if (nil ~= sleepSound) then
        sleepSound:setActivated(false);
    end
    if (nil ~= sleepParticle) then
        sleepParticle:setActivated(false);
    end

    gorilla = nil;
    player = nil;
    energyBar = nil;
    gorillaId = nil;
    profile = nil;
    huntComponent = nil;
    animationBlender = nil;
    sleepSound = nil;
    crySound = nil;
    sleepParticle = nil;
    damageTimer = 0;
    state = STATE_SLEEP;
    roarTimer = 0;
    needsBehaviorStop = true;
    isDead = false;
    counterTimer = 0;
    physicsComponent = nil;
    retreatTimer = 0;
    retreatSign = 1;
end

-- A non lethal hit. Asleep or roaring, it attacks at once.
Gorilla["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= gorillaId) then
        do return end;
    end

    showEnergyBar(eventData["remainingEnergy"]);

    -- Blocked by its guard: no flinch, it rolls at the player at once (counter).
    if (true == eventData["blocked"]) then
        playOptionalSound("Telegraph");
        counterTimer = COUNTER_WINDOW;
        do return end;
    end

    -- Hit in the middle of the slam: it is broken off, the hunt goes on.
    if (STATE_SLAM == state) then
        fight.slamCooldown = SLAM_COOLDOWN;
        huntComponent:setPaused(false);
        enterHunt();
    end

    -- Hit while running off: it stops, flinches (below) and chases him.
    if (STATE_RETREAT == state) then
        endRetreat();
    end

    if (STATE_HUNT ~= state) then
        setSleepEffects(false);
        enterHunt();
    end

    -- Already flinching, rolling or about to counter: it takes the damage, but does not stagger again (only the hurt sound).
    if (damageTimer > 0 or counterTimer > 0 or true == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1)) then
        playEnemyHurtSound(gorilla);
        do return end;
    end

    huntComponent:setPaused(true);
    startEnemyDamageAnimation(animationBlender, profile, gorilla);
    damageTimer = COUNTER_FLINCH_TIME;
    counterTimer = COUNTER_WINDOW;
end

-- Its roll is over (sent by the player's script, also after a counter): it runs off. Hit and run.
Gorilla["onEnemyAttackEnded"] = function(eventData)
    if (eventData["enemyId"] ~= gorillaId or true == isDead or STATE_HUNT ~= state or damageTimer > 0) then
        do return end;
    end
    -- After the roll it is open: running off (its back) or standing.
    fight.openTimer = GUARD_OPEN_TIME;
    enterRetreat();
end

Gorilla["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= gorillaId) then
        do return end;
    end

    -- Only if the bar is up anyway (the enemy was hit shortly before). Killed with one blow, the bar is not shown at all.
    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    -- The hunt stops steering. Its velocity is latched by the physics though, and WeaponStick switched the path follow off
    -- before this event arrived - setBehavior(NONE) once more releases the latch, else it brakes the death knockback.
    isDead = true;
    setGuard(false);
    retreatTimer = 0;
    setSleepEffects(false);
    huntComponent:setActivated(false);
    stopPathFollow();

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    gorilla:getSimpleSoundComponentFromName("Death"):setActivated(true);

    local ragDollComponent = gorilla:getPhysicsRagDollComponentV2();
    ragDollComponent:setState("Ragdolling");
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(gorillaId, profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Gorilla["update"] = function(dt)
    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    if (true == isDead) then
        do return end;
    end

    if (true == needsBehaviorStop and STATE_SLEEP == state) then
        needsBehaviorStop = false == stopPathFollow();
    end

    if (STATE_SLEEP == state) then
        -- A turn cut off half way (the hunt gave up mid turn, the path follow cleared the turn) left it sleeping turned into
        -- the screen. It finishes the turn to its nearer side.
        huntComponent:faceNearestSide();
        if (true == isPlayerNear(WAKE_DISTANCE_X, WAKE_DISTANCE_Y)) then
            enterRoar();
        end
        do return end;
    end

    if (STATE_ROAR == state) then
        -- Roars at the player: turns towards him (the hunt component is still off, faceTarget works anyway).
        huntComponent:faceTarget();
        roarTimer = roarTimer - dt;
        -- The player walked right up to it: no more roaring, it attacks.
        if (true == isPlayerNear(profile.attackReach, profile.attackReachVertical)) then
            roarTimer = 0;
            counterTimer = COUNTER_WINDOW;
        end
        if (roarTimer <= 0) then
            enterHunt();
        end
        do return end;
    end

    if (fight.slamCooldown > 0) then
        fight.slamCooldown = fight.slamCooldown - dt;
    end
    if (fight.openTimer > 0) then
        fight.openTimer = fight.openTimer - dt;
    end

    if (STATE_SLAM == state) then
        updateSlam(dt);
        do return end;
    end

    -- Guards while it hunts, except while it rolls, flinches or is open after a roll.
    setGuard(STATE_HUNT == state and damageTimer <= 0 and fight.openTimer <= 0
        and false == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1));

    -- Runs away from the player, then it comes back (hunt). An edge or a wall ends it early.
    if (STATE_RETREAT == state) then
        retreatTimer = retreatTimer - dt;
        if (retreatTimer <= 0 or false == canRetreatTo(retreatSign)) then
            endRetreat();
            do return end;
        end
        faceDirection(retreatSign);
        drive(retreatSign * RETREAT_SPEED);
        do return end;
    end

    -- The short flinch, then the hunt goes on and the counter follows.
    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            huntComponent:setPaused(false);
            endEnemyDamageAnimation(animationBlender, profile);
        end
        do return end;
    end

    -- Tells the player's script every frame while the player is within the attack reach. The player's script decides
    -- whether the attack may start (cooldown, i-frames, trade rule).
    -- The counter is done as soon as the roll runs, or over when the player got away in time.
    if (counterTimer > 0) then
        counterTimer = counterTimer - dt;
        if (true == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1)) then
            counterTimer = 0;
        end
    end

    -- Keeps his distance: the slam (not while it wants to strike back or rolls).
    if (counterTimer <= 0 and false == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1) and true == canSlam()) then
        enterSlam();
        do return end;
    end

    if (true == isPlayerNear(profile.attackReach, profile.attackReachVertical)) then
        local eventData = {};
        eventData["enemyId"] = gorillaId;
        eventData["counter"] = counterTimer > 0;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
