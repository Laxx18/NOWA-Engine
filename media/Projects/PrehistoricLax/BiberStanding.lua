module("BiberStanding", package.seeall);
-- Scene: Level41 (on the ice ramps, instead of the rhinos that could not walk up and down the ramps)

require("init");

-- A beaver that does not move (Lax 2026-12-22). It stands on its spot with the idle clip, also on a steep ice ramp: its gravity is switched
-- off while it lives and its velocity is held at zero, so it neither slides down nor is pushed away. At the start it sinks straight down
-- onto the ground first, so it does not hover where it was placed. It is strong (EnemyProfiles.Beaver,
-- the same TagName "Beaver" as Beaver.lua): coming too close, it slaps with its tail and takes energy (EnemyNearPlayerEvent, the player's
-- script does the attack). The way past it: the slide shoes, sliding ducked Lax mows it down (SlideShoes.lua). While he slides it does
-- not attack, so the slide always wins.
-- Turn it in the scene to look up the ramp (the side the player comes from), it never turns by itself.

local beaver = nil;
local player = nil;
local playerController = nil;
local physicsComponent = nil;
local animationBlender;
-- Event handlers compare against this id, never against beaver:getId(): an event can still reach this script after the game object was
-- deleted, and then 'beaver' points to freed memory.
local beaverId = nil;
local profile = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;
-- The gravity of the scene, given back at the death (the ragdoll falls down then).
local originalGravity = nil;

-- Lax 2026-12-22: the beavers hovered over the ramps. The hold started where they were placed in the editor, often a bit above the ground.
-- Now it first sinks straight down (no gravity, so it does not slide down the ice) until it stands, then the hold starts.
-- settleTimer > 0: still sinking. settleTime: time since the start of the sinking.
local SETTLE_SPEED = 3.0;
local SETTLE_MAX_TIME = 1.5;
-- The ground ray starts SETTLE_RAY_UP above the feet. Standing: hit at most SETTLE_RAY_UP + SETTLE_GROUND_TOLERANCE below the start
-- (on a slope the round capsule end stands a bit above the ground under its middle).
local SETTLE_RAY_UP = 0.5;
local SETTLE_GROUND_TOLERANCE = 0.12;
local SETTLE_RAY_CATEGORIES = "All-Danger-Cart-Player-Enemy-Weapon-Item";
local settleTimer = 0;
local settleTime = 0;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;

-- Runs while the damage animation plays. The beaver does not attack during that time.
local damageTimer = 0;

-- Asleep while the player is far away, see updateEnemySleep in init.lua.
local isAwake = true;
-- Set by onEnemyDead: a dead enemy is never put to sleep or woken up again.
local isDead = false;

BiberStanding = {}

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- Holds it on its spot: no gravity, the velocity latched at zero. Once (connect, after a hit), never per frame.
local function holdInPlace()
    if (nil == physicsComponent or true == isDead) then
        do return end;
    end
    physicsComponent:setGravity(Vector3(0, 0, 0));
    physicsComponent:applyRequiredForceForVelocity(Vector3(0, 0, 0));
end

-- Starts the sinking onto the ground, see updateSettle.
local function startSettle()
    if (nil == physicsComponent or true == isDead) then
        do return end;
    end
    settleTimer = SETTLE_MAX_TIME;
    settleTime = 0;
    physicsComponent:setGravity(Vector3(0, 0, 0));
    physicsComponent:applyRequiredForceForVelocity(Vector3(0, -SETTLE_SPEED, 0));
end

-- Sinks until the ground is under the feet or the sinking was stopped by something (its velocity down is gone), then holds it.
local function updateSettle(dt)
    settleTimer = settleTimer - dt;
    settleTime = settleTime + dt;
    local standing = settleTimer <= 0;
    if (false == standing) then
        local contact = physicsComponent:getContactBelow2(0, Vector3(0, SETTLE_RAY_UP, 0), false, SETTLE_RAY_CATEGORIES, false);
        if (nil ~= contact and nil ~= contact:getHitGameObject() and contact:getHeight() <= SETTLE_RAY_UP + SETTLE_GROUND_TOLERANCE) then
            standing = true;
        elseif (settleTime > 0.15 and physicsComponent:getVelocity().y > -0.3 * SETTLE_SPEED) then
            standing = true;
        end
    end
    if (true == standing) then
        settleTimer = 0;
        holdInPlace();
    end
end

-- true while Lax slides with the slide shoes (like isSliding in SlideShoes.lua): then the slide mows the beaver down, it does not attack.
local function isPlayerSliding()
    if (nil == playerController or nil == SLIDE_SHOES or false == playerController:getCanSlide()) then
        return false;
    end
    local playerBlender = playerController:getAnimationBlender();
    if (nil == playerBlender or false == playerBlender:isAnimationActive(AnimationBlender.ANIM_DUCK)) then
        return false;
    end
    return math.abs(playerController:getPhysicsComponent():getVelocity().x) >= SLIDE_SHOES.minSpeed;
end

BiberStanding["connect"] = function(gameObject)
    beaver = AppStateManager:getGameObjectController():castGameObject(gameObject);
    beaverId = beaver:getId();
    profile = EnemyProfiles[beaver:getTagName()];
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    playerController = nil;
    if (nil ~= player) then
        playerController = player:getPlayerControllerJumpNRunComponent();
    end

    energyBar = beaver:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;
    damageTimer = 0;
    isAwake = true;
    isDead = false;

    animationBlender = beaver:getAnimationComponentV2():getAnimationBlender();
    -- ANIM_IDLE_1 is the clip it goes back to after an attack or a hit (profile.locomotionAnimation), here the plain idle (Beaver.lua: Talk).
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Beaver Idle 2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Beaver Idle 2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Beaver Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Beaver Kick");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Beaver Roll In Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Beaver Damage");
    animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, true);

    physicsComponent = beaver:getPhysicsRagDollComponentV2();
    originalGravity = physicsComponent:getGravity();
    startSettle();

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, BiberStanding["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, BiberStanding["onEnemyDead"]);
end

BiberStanding["disconnect"] = function()
    -- Called at simulation stop AND when the beaver is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;

    -- The scene gravity back for the editor (the snapshot restores the component, this keeps it clean anyway).
    if (nil ~= physicsComponent and nil ~= originalGravity and false == isDead) then
        physicsComponent:setGravity(originalGravity);
    end

    beaver = nil;
    player = nil;
    playerController = nil;
    physicsComponent = nil;
    originalGravity = nil;
    energyBar = nil;
    beaverId = nil;
    profile = nil;
    damageTimer = 0;
    settleTimer = 0;
    settleTime = 0;
    isAwake = true;
    isDead = false;
end

BiberStanding["onEnemyHit"] = function(eventData)
    -- The event fires for ANY hit enemy - only react if it's this one.
    if (eventData["enemyId"] ~= beaverId) then
        do return end;
    end

    -- Restarted on every hit, so a second blow extends the reaction instead of cutting it off.
    damageTimer = startEnemyDamageAnimation(animationBlender, profile, beaver);

    showEnergyBar(eventData["remainingEnergy"]);
end

BiberStanding["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= beaverId) then
        do return end;
    end

    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    beaver:getSimpleSoundComponentFromName("Death"):setActivated(true);

    isDead = true;

    local ragDollComponent = beaver:getPhysicsRagDollComponentV2();
    -- Its gravity back first, the ragdoll has to fall down the ramp.
    if (nil ~= originalGravity) then
        ragDollComponent:setGravity(originalGravity);
    end
    ragDollComponent:setState("Ragdolling");
    -- ONE impulse, not the latched applyRequiredForceForVelocity, which would hold the body at a constant velocity.
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(beaverId, profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
BiberStanding["update"] = function(dt)
    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    if (true == isDead) then
        do return end;
    end

    -- Sinking onto the ground first (connect, after a knockback), also while asleep.
    if (settleTimer > 0) then
        updateSettle(dt);
    end

    -- Far away from the player: no AI, no animation and nothing else of this update.
    isAwake = updateEnemySleep(beaver, player, isAwake, isDead, profile);
    if (false == isAwake) then
        do return end;
    end

    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
            -- The knockback of the hit moved it (maybe off the ground): down onto the ground again, then held.
            startSettle();
        end
        do return end;
    end

    if (true == isPlayerSliding()) then
        do return end;
    end

    -- Tells the player's script every frame while the player is within the attack reach. The player's script decides whether the attack
    -- may start (cooldown, i-frames, trade rule).
    local delta = player:getPosition() - beaver:getPosition();
    if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
        local eventData = {};
        eventData["enemyId"] = beaverId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
