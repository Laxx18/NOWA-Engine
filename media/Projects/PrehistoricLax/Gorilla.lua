module("Gorilla", package.seeall);
-- Scene: Level3

require("init");

---------------------------------------------------------------------------------------------------
-- Gorilla: sleeps until the player comes close, then wakes up, beats its chest (Success + "Cry"), and attacks.
--
--   Sleep  Sleep animation, zzz particle and snoring ("Sleep" sound). No AI.
--   Roar   Woken up: Success animation and the "Cry" sound, standing still. Then it hunts.
--   Hunt   The AiHuntComponent2D runs to the player and stands in front of him. The attack is started by the player's
--          script as for every enemy (EnemyNearPlayerEvent -> ANIM_ATTACK_1 = Roll_In_Place). The roll stays in place, and
--          the long attack cooldown in the profile is the window in which the player hits back.
--          Steps the player back a bit, the gorilla follows him. Is he too far away for too long (Lose Distance, Give Up
--          Time of the hunt component), the gorilla lies down where it is and sleeps again.
--
-- A hit wakes a sleeping gorilla at once, without the roar.
---------------------------------------------------------------------------------------------------

-- Distances from the gorilla to the player, at which it wakes up. Y is generous: sleeping up on a ledge or at the top of
-- stairs it should notice the player below it, not only when he is almost up there.
local WAKE_DISTANCE_X = 4.0;
local WAKE_DISTANCE_Y = 4.0;
-- Length of the Success clip: as long the gorilla roars before it attacks.
local ROAR_TIME = 1.67;
-- Speed of the hunt. The Run_In_Place clip fits up to about this speed.
local CHASE_SPEED = 4.0;

local STATE_SLEEP = "Sleep";
local STATE_ROAR = "Roar";
local STATE_HUNT = "Hunt";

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

Gorilla = {}

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    energyBar:setActivated(true);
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

local function isPlayerNear(distanceX, distanceY)
    local delta = player:getPosition() - gorilla:getPosition();
    return math.abs(delta.x) <= distanceX and math.abs(delta.y) <= distanceY;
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
end

Gorilla["disconnect"] = function()
    -- Called at simulation stop AND when the gorilla is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;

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
end

-- A non lethal hit. Asleep or roaring, it attacks at once.
Gorilla["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= gorillaId) then
        do return end;
    end

    showEnergyBar(eventData["remainingEnergy"]);

    if (STATE_HUNT ~= state) then
        setSleepEffects(false);
        enterHunt();
    end

    huntComponent:setPaused(true);
    -- Restarted on every hit, so a second blow extends the reaction instead of cutting it off.
    damageTimer = startEnemyDamageAnimation(animationBlender, profile, gorilla);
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
        if (roarTimer <= 0) then
            enterHunt();
        end
        do return end;
    end

    -- The damage animation runs its full time, then the hunt goes on.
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
    if (true == isPlayerNear(profile.attackReach, profile.attackReachVertical)) then
        local eventData = {};
        eventData["enemyId"] = gorillaId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
