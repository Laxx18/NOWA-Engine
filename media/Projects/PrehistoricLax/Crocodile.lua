module("Crocodile", package.seeall);
-- Scene: Level6

require("init");

---------------------------------------------------------------------------------------------------
-- Crocodile: as strong as the coyote, more energy, and it hunts.
--
-- The hunt itself (seeing the player, running after him, jumping where he jumped, walls, ledges, giving up and
-- going back to the waypoints) is the AiHuntComponent2D on the same game object, tuned with its attributes.
-- This script only does what is special about the crocodile: animations, energy bar, hit and death.
---------------------------------------------------------------------------------------------------

-- Counter: the crocodile only flinches briefly when hit and then kicks back (EnemyNearPlayerEvent with counter = true,
-- see Enemy combat in PrehistoricLax.lua). The player hits once or twice and has to step away, else he takes the kick.
-- Lax 2026-12-21: hit from the FRONT it does not flinch at all, it kicks back at once (profile.frontCounter, onEnemyHitForBalance in
-- PrehistoricLax.lua): the player hits and has to get away right after. The flinch below is only for hits from behind.
-- Length of the flinch. Further hits during it do not extend it, so hammering on does not keep it stunned. Formerly 0.3.
local COUNTER_FLINCH_TIME = 0.15;
-- How long after the flinch it still tries to counter, while the player is within its reach.
local COUNTER_WINDOW = 0.8;

local crocodile = nil;
local player = nil;
-- Event handlers compare against this id, never against crocodile:getId(): an event can still reach
-- this script after the game object was deleted, and then 'crocodile' points to freed memory.
local crocodileId = nil;
local profile = nil;
local huntComponent = nil;
local animationBlender = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;

-- Runs while the damage animation plays. The hunt is paused meanwhile, so the crocodile stands still.
local damageTimer = 0;

-- Asleep while the player is far away, see updateEnemySleep in init.lua.
local isAwake = true;
local isDead = false;
-- The hunt is paused while the kick runs: the crocodile commits to its attack and does not slide after a player who
-- runs away, so stepping out of the reach in time really dodges (see resolveEnemyImpact in PrehistoricLax.lua).
local attackPaused = false;
-- > 0: the crocodile wants to strike back (after the flinch).
local counterTimer = 0;
-- x of the last frame, for the speed on its path (idle or walk while it does not hunt).
local lastPositionX = nil;

Crocodile = {}

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

Crocodile["connect"] = function(gameObject)
    crocodile = AppStateManager:getGameObjectController():castGameObject(gameObject);
    crocodileId = crocodile:getId();
    profile = getEnemyProfile(crocodile:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);

    energyBar = crocodile:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;

    damageTimer = 0;
    counterTimer = 0;
    lastPositionX = nil;
    isAwake = true;
    isDead = false;

    -- Attention: the locomotion clips MUST be the *_In_Place variants. 'Walk', 'Run' and 'Roll' carry root motion: the
    -- mesh walks away from its scene node and snaps back at the end of every loop.
    -- The AiHuntComponent2D blends ANIM_RUN, ANIM_IDLE_1, ANIM_JUMP_START, ANIM_FALL and ANIM_WALK_NORTH by itself.
    -- There is no bite clip, the kick (1 s) is the attack, see attackDuration in the profile.
    animationBlender = crocodile:getAnimationComponentV2():getAnimationBlender();
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Crocodile_Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Crocodile_Idle_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Crocodile_Sleep");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Crocodile_Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Crocodile_Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Crocodile_Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_WALK, "Crocodile_Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Crocodile_Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Crocodile_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Crocodile_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Crocodile_Kick");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Crocodile_Roll_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Crocodile_Damage");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_1, "Crocodile_Failure");
    animationBlender:registerAnimation(AnimationBlender.ANIM_NO_IDEA, "Crocodile_Talk");

    -- The player is the prey. It stands still a bit inside its attack reach, so it bites instead of pushing him away.
    huntComponent = crocodile:getAiHuntComponent2D();
    huntComponent:setTargetId(player:getId());
    huntComponent:setStopDistance(profile.attackReach * 0.8);

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Crocodile["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Crocodile["onEnemyDead"]);
end

Crocodile["disconnect"] = function()
    -- Called at simulation stop AND when the crocodile is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;

    crocodile = nil;
    player = nil;
    energyBar = nil;
    crocodileId = nil;
    profile = nil;
    huntComponent = nil;
    animationBlender = nil;
    damageTimer = 0;
    isAwake = true;
    isDead = false;
    attackPaused = false;
    counterTimer = 0;
    lastPositionX = nil;
end

-- A non lethal hit: unlike the coyote it does not run away, it turns to the attacker and hunts him.
Crocodile["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= crocodileId) then
        do return end;
    end

    showEnergyBar(eventData["remainingEnergy"]);

    huntComponent:startHunt();

    -- Already flinching, kicking or about to counter: it takes the damage, but does not stagger again (only the hurt sound).
    -- Formerly every hit restarted the 1 s damage animation and the crocodile never got to attack.
    if (damageTimer > 0 or counterTimer > 0 or true == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1)) then
        playEnemyHurtSound(crocodile);
        do return end;
    end

    -- Hit from the front: no flinch, PrehistoricLax.lua starts the counter kick (frontCounter). A flinch here would cut that kick off.
    if (nil ~= profile.frontCounter and nil ~= isEnemyFacingPlayer and true == isEnemyFacingPlayer(crocodile)) then
        playEnemyHurtSound(crocodile);
        do return end;
    end

    huntComponent:setPaused(true);
    startEnemyDamageAnimation(animationBlender, profile, crocodile);
    damageTimer = COUNTER_FLINCH_TIME;
    counterTimer = COUNTER_WINDOW;
end

Crocodile["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= crocodileId) then
        do return end;
    end

    -- Only if the bar is up anyway (the enemy was hit shortly before). Killed with one blow, the bar is not shown at all.
    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    -- The hunt stops steering. Its velocity is latched by the physics though, and WeaponStick switched the path follow off
    -- before this event arrived - setBehavior(NONE) once more releases the latch, else it brakes the death knockback.
    isDead = true;
    huntComponent:setActivated(false);
    local pathFollowComponent = crocodile:getAiPathFollowComponent();
    if (pathFollowComponent) then
        pathFollowComponent:getMovingBehavior():setBehavior(BehaviorType.NONE);
    end

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    crocodile:getSimpleSoundComponentFromName("Death"):setActivated(true);

    local ragDollComponent = crocodile:getPhysicsRagDollComponentV2();
    ragDollComponent:setState("Ragdolling");
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(crocodileId, profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Crocodile["update"] = function(dt)
    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    if (true == isDead) then
        do return end;
    end

    -- Only on its path it may fall asleep. Hunting, the player is close anyway, and the sleep would switch the
    -- path follow back on in the middle of the hunt.
    if (false == huntComponent:isHunting()) then
        isAwake = updateEnemySleep(crocodile, player, isAwake, isDead, profile);
        if (false == isAwake) then
            do return end;
        end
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

    -- The player's script blends ANIM_ATTACK_1 for the length of the attack (startEnemyAttack). Standing still during it,
    -- else the hunt keeps running after the player at full speed and he can never get out of the reach.
    local attacking = true == animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1);
    if (attacking ~= attackPaused) then
        attackPaused = attacking;
        huntComponent:setPaused(attacking);
    end

    -- Not hunting (it has not seen the player): idle when it stands, walk on its path. Formerly the run clip stayed after a kick or a hit
    -- (the attack and the flinch end with profile.locomotionAnimation = ANIM_RUN) and it walked or stood with running legs.
    local positionX = crocodile:getPosition().x;
    if (false == huntComponent:isHunting() and false == attacking and damageTimer <= 0
        and false == animationBlender:isAnimationActive(AnimationBlender.ANIM_TAKE_DAMAGE)) then
        local speedX = 0;
        if (nil ~= lastPositionX and dt > 0) then
            speedX = math.abs(positionX - lastPositionX) / dt;
        end
        local wanted = AnimationBlender.ANIM_IDLE_1;
        if (speedX > 0.3) then
            wanted = AnimationBlender.ANIM_WALK_NORTH;
        end
        if (false == animationBlender:isAnimationActive(wanted)) then
            animationBlender:blend5(wanted, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);
        end
    end
    lastPositionX = positionX;

    -- Tells the player's script every frame while the player is within the attack reach. The player's script decides
    -- whether the attack may start (cooldown, i-frames, trade rule).
    -- The counter is done as soon as the kick runs, or over when the player got away in time.
    if (counterTimer > 0) then
        counterTimer = counterTimer - dt;
        if (true == attacking) then
            counterTimer = 0;
        end
    end

    local delta = player:getPosition() - crocodile:getPosition();
    if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
        local eventData = {};
        eventData["enemyId"] = crocodileId;
        eventData["counter"] = counterTimer > 0;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
