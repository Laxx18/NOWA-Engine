module("Elephant", package.seeall);
-- Scene: Level2

require("init");

local elephant = nil;
local player = nil;
-- Event handlers compare against this id, never against elephant:getId(): an event can still reach this
-- script after the game object was deleted, and then 'elephant' points to freed memory.
local elephantId = nil;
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

-- Runs while the damage animation plays. The elephant does not attack during that time, so the animation is never
-- cut short by its own attack.
local damageTimer = 0;

-- Asleep while the player is far away, see updateEnemySleep in init.lua.
local isAwake = true;
-- Set by onEnemyDead: a dead enemy is never put to sleep or woken up again.
local isDead = false;

Elephant = {}

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

Elephant["connect"] = function(gameObject)
    elephant = AppStateManager:getGameObjectController():castGameObject(gameObject);
    elephantId = elephant:getId();
    profile = EnemyProfiles[elephant:getTagName()];
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);

    energyBar = elephant:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;

    damageTimer = 0;
    isAwake = true;
    isDead = false;

    animationBlender = elephant:getAnimationComponentV2():getAnimationBlender();
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Elephant_Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Elephant_Idle_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Elephant_Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Elephant_Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_WALK, "Elephant_Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Elephant_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Elephant_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Elephant_Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Elephant_Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Elephant_Kick");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Elephant_Roll_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Elephant_Damage");

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Elephant["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Elephant["onEnemyDead"]);
end

Elephant["disconnect"] = function()
    -- Called at simulation stop AND when the elephant is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;

    elephant = nil;
    player = nil;
    energyBar = nil;
    elephantId = nil;
    profile = nil;
    animationBlender = nil;
    damageTimer = 0;
    isAwake = true;
    isDead = false;
end

Elephant["onEnemyHit"] = function(eventData)
    -- The event fires for ANY hit enemy - only react if it's this one.
    if (eventData["enemyId"] ~= elephantId) then
        do return end;
    end
	
    -- Hit from the front (profile.frontCounter): no flinch, it strikes back at once (onEnemyHitForBalance in PrehistoricLax.lua). The flinch
    -- would blend its locomotion over the counter blow when it ends. Only the hurt sound.
    local hitFromFront = nil ~= profile.frontCounter and nil ~= isEnemyFacingPlayer and true == isEnemyFacingPlayer(elephant);
    -- Only the first hit flinches it (Lax 2026-12-20: every hit restarted the flinch, three free hits in a row).
    if (damageTimer <= 0 and false == hitFromFront) then
        damageTimer = startEnemyDamageAnimation(animationBlender, profile, elephant);
    else
        playEnemyHurtSound(elephant);
    end

    showEnergyBar(eventData["remainingEnergy"]);
end

Elephant["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= elephantId) then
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
	
	elephant:getSimpleSoundComponentFromName("Death"):setActivated(true);

    local ragDollComponent = elephant:getPhysicsRagDollComponentV2();
    ragDollComponent:setState("Ragdolling");
    -- ONE impulse, not the latched applyRequiredForceForVelocity, which would hold the body at a
    -- constant velocity.
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    isDead = true;
    AppStateManager:getGameObjectController():deleteDelayedGameObject(elephantId, profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Elephant["update"] = function(dt)
    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    -- The damage animation runs its full time, then the elephant goes back to its locomotion. While it runs no
    -- EnemyNearPlayerEvent is sent, so the player's script does not start an attack that would blend over it.
    -- Far away from the player: no AI, no animation and nothing else of this update.
    isAwake = updateEnemySleep(elephant, player, isAwake, isDead, profile);
    if (false == isAwake) then
        do return end;
    end

    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
        end
        do return end;
    end

    -- Tells the player's script every frame while the player is within the attack reach. The
    -- player's script decides whether the attack may start (cooldown, i-frames, trade rule).
    local delta = player:getPosition() - elephant:getPosition();
    if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
        local eventData = {};
        eventData["enemyId"] = elephantId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
