module("Mandrill2", package.seeall);
-- Scene: Level19, Level25

require("init");

---------------------------------------------------------------------------------------------------
-- Mandrill2: the mandrill on the hill (TagName "Mandrill", values in MANDRILL2 in init.lua, energy etc. in EnemyProfiles.Mandrill).
--
-- It stands on its spot on top of a hill, faces down the hill (state.direction: MANDRILL2.directionByScene of the scene, else MANDRILL2.direction) and lets a boulder roll down every
-- MANDRILL2.interval seconds, as long as the player is within MANDRILL2.rangeX / rangeY. The player has to jump over the boulders.
-- The boulder is a clone of the hidden game object "Mandrill2Boulder" (GeoidStone.mesh, Category Danger, TagName Boulder), made by the
-- SpawnComponent of the mandrill: one boulder per activation (Spawn Count 1). The hit comes from the player's script
-- (onPlayerDangerContact, BOULDER_HIT): a blow with knockback, only while the boulder rolls towards the player.
--
-- The boulder is requested MANDRILL2.readyLead seconds before the push (the clone comes a few frames later and is only shown 0.25 s
-- after that) and waits in front of the mandrill. The Throw clip is the push: at MANDRILL2.releaseTime the boulder gets its velocity
-- and spin down the hill. While it rolls it is never faster than MANDRILL2.maxSpeed sideways (its velocity is only cut when it is
-- faster, never set every frame). It is removed when it lies still for a while at the bottom, after its life time, or when it fell
-- out of the level.
-- The boulders are used again (pool): a boulder that is done is parked far below the level (no gravity) and put in front of the mandrill
-- for the next push. So after the first pushes no clone and no delete happens anymore (each clone waited 15 to 30 ms for the render
-- thread, 'GameObjectController::cloneWithCallback' plus 'GameObject::applyRuntimeVisibility').
-- Running into the mandrill hurts at once (like Mandrill.lua), a hit of the cudgel interrupts the push, killed it goes into the ragdoll.
---------------------------------------------------------------------------------------------------

local TOUCH_REACH_X = MANDRILL.touchReachX or 0.75;
local TOUCH_COOLDOWN = MANDRILL.touchCooldown or 0.8;
-- A new blend is ignored by the animation blender while the last one still fades in, so the next clip waits this long.
local BLEND_LOCK_TIME = 0.2;
-- A requested boulder that did not come after this many seconds is requested again.
local BOULDER_RETRY = 0.6;
-- How strongly a waiting boulder is pulled to its place in front of the mandrill (1/s).
local HOLD_GAIN = 10.0;
-- The park places of the pool: this far below the start position of the mandrill, PARK_SPACING apart sideways.
local PARK_DROP = -80.0;
local PARK_SPACING = 1.5;

local THROW_CLIP = "Throw";

local mandrill = nil;
local player = nil;
-- Event handlers compare against this id, never against mandrill:getId() (see Rhino.lua).
local mandrillId = nil;
local profile = nil;
local physicsComponent = nil;
local animationBlender = nil;
local spawner = nil;
local energyBar = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

-- All other state in one table (Lua 5.1 allows at most 60 upvalues per function).
local state = {};
-- The boulders: id -> { state, age, restTimer, slot }. state: "waiting" (in front of the mandrill until the push), "rolling" or
-- "parked" (in the pool, see parkBoulder). slot: its park place.
local boulders = {};

Mandrill2 = {}

local function resetState()
    state.energyBarTimer = 0;
    state.damageTimer = 0;
    state.isDead = false;
    -- "idle", "push" (the Throw clip runs, the boulder waits for the release), "follow" (the boulder rolls, the clip ends),
    -- "swipe" (blow with the arm, the player ran into it)
    state.phase = "idle";
    state.phaseTimer = 0;
    state.cooldown = MANDRILL2.firstDelay;
    state.touchCooldown = 0;
    state.swipeStruck = false;
    state.blendLockTimer = 0;
    state.boulderWanted = false;
    state.requestTime = 0;
    state.clock = 0;
    state.nextSlot = 0;
end

local function registerAnimations()
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, THROW_CLIP);
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Failure");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Fall");
end

local function playAnimation(animation, loop)
    animationBlender:blend5(animation, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, loop);
    state.blendLockTimer = BLEND_LOCK_TIME;
end

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    state.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- Turned towards +x (sign 1) or -x around the up axis, from the 'Default Direction' of the game object (like Mandrill.lua).
local function faceDirection(sign)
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

local function isPlayerInRange()
    local delta = player:getPosition() - mandrill:getPosition();
    return math.abs(delta.x) <= MANDRILL2.rangeX and math.abs(delta.y) <= MANDRILL2.rangeY;
end

local function isPlayerTouching()
    local delta = player:getPosition() - mandrill:getPosition();
    return math.abs(delta.x) <= TOUCH_REACH_X and delta.y >= -MANDRILL.meleeReachY * 0.5 and delta.y <= MANDRILL.meleeReachY;
end

local function isPlayerInMeleeReach()
    local delta = player:getPosition() - mandrill:getPosition();
    return math.abs(delta.x) <= MANDRILL.meleeReachX and delta.y >= -MANDRILL.meleeReachY * 0.5 and delta.y <= MANDRILL.meleeReachY;
end

-- Where the boulder waits for the push: in front of the mandrill, down the hill.
local function getBoulderPlace()
    local position = mandrill:getPosition();
    return Vector3(position.x + state.direction * MANDRILL2.boulderOffsetX, position.y + MANDRILL2.boulderOffsetY, position.z);
end

-- Pulled to its place by velocity (never by setting the position every frame).
local function holdBoulder(boulderPhysics)
    local delta = getBoulderPlace() - boulderPhysics:getPosition();
    boulderPhysics:setVelocity(delta * HOLD_GAIN);
    boulderPhysics:setOmegaVelocity(Vector3(0, 0, 0));
end

local function pushBoulder(boulderPhysics)
    local speed = MANDRILL2.pushSpeed;
    boulderPhysics:setVelocity(Vector3(state.direction * speed, 0, 0));
    -- Rolling: v = omega x r. Rolling to -x turns it around +z.
    boulderPhysics:setOmegaVelocity(Vector3(0, 0, -state.direction * speed / MANDRILL2.boulderRadius));

    local throwSound = mandrill:getSimpleSoundComponentFromName("Throw");
    if (nil ~= throwSound) then
        throwSound:setActivated(false);
        throwSound:setActivated(true);
    end
end

local function hasWaitingBoulder()
    for id, entry in pairs(boulders) do
        if ("waiting" == entry.state) then
            return true;
        end
    end
    return false;
end

local function pushWaitingBoulders()
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(boulders) do
        if ("waiting" == entry.state) then
            local boulder = controller:getGameObjectFromId(id);
            if (nil ~= boulder) then
                entry.state = "rolling";
                entry.age = 0;
                entry.restTimer = 0;
                pushBoulder(boulder:getPhysicsActiveComponent());
            end
        end
    end
end

local function getParkPosition(slot)
    return Vector3(state.startPosition.x + slot * PARK_SPACING, state.startPosition.y + PARK_DROP, state.startPosition.z);
end

-- The boulder is done (it lies still, its life time is over, it fell out, the push was broken off): parked, one teleport, no gravity so it
-- stays there. A dead mandrill needs no boulders anymore, they are deleted.
local function parkBoulder(id, entry, boulder)
    if (true == state.isDead or nil == boulder) then
        boulders[id] = nil;
        AppStateManager:getGameObjectController():deleteGameObject(id);
        do return end;
    end
    local boulderPhysics = boulder:getPhysicsActiveComponent();
    entry.state = "parked";
    entry.age = 0;
    entry.restTimer = 0;
    boulderPhysics:setGravity(Vector3(0, 0, 0));
    boulderPhysics:setVelocity(Vector3(0, 0, 0));
    boulderPhysics:setOmegaVelocity(Vector3(0, 0, 0));
    boulderPhysics:setPosition(getParkPosition(entry.slot));
end

-- Put to its place in front of the mandrill, once per boulder (no setPosition per frame), with gravity again.
local function placeBoulder(entry, boulderPhysics)
    entry.state = "waiting";
    entry.age = 0;
    entry.restTimer = 0;
    boulderPhysics:setGravity(Vector3(0, MANDRILL2.gravity, 0));
    boulderPhysics:setVelocity(Vector3(0, 0, 0));
    boulderPhysics:setOmegaVelocity(Vector3(0, 0, 0));
    boulderPhysics:setPosition(getBoulderPlace());
end

local function takeParkedBoulder()
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(boulders) do
        if ("parked" == entry.state) then
            local boulder = controller:getGameObjectFromId(id);
            if (nil == boulder) then
                boulders[id] = nil;
            else
                placeBoulder(entry, boulder:getPhysicsActiveComponent());
                return true;
            end
        end
    end
    return false;
end

-- The push is broken off (a hit, the player left the range): the waiting boulder is parked, a clone still on its way as well when it comes.
local function removeWaitingBoulders()
    state.boulderWanted = false;
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(boulders) do
        if ("waiting" == entry.state) then
            parkBoulder(id, entry, controller:getGameObjectFromId(id));
        end
    end
end

local function deleteParkedBoulders()
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(boulders) do
        if ("parked" == entry.state) then
            boulders[id] = nil;
            controller:deleteGameObject(id);
        end
    end
end

-- A parked boulder if there is one. Only else a new clone: one boulder per activation (Spawn Count 1). setActivated resets the count,
-- Keep Alive leaves the rolling boulders alone.
local function requestBoulder()
    if (true == hasWaitingBoulder()) then
        do return end;
    end
    if (true == takeParkedBoulder()) then
        state.boulderWanted = false;
        do return end;
    end
    if (true == state.boulderWanted and state.clock - state.requestTime < BOULDER_RETRY) then
        do return end;
    end
    state.boulderWanted = true;
    state.requestTime = state.clock;
    spawner:setActivated(false);
    spawner:setActivated(true);
end

local function onBoulderSpawned(spawnedGameObject, originGameObject)
    if (true == state.isDead or nil == player or nil == spawnedGameObject) then
        do return end;
    end

    local boulder = AppStateManager:getGameObjectController():castGameObject(spawnedGameObject);
    local boulderPhysics = boulder:getPhysicsActiveComponent();
    if (nil == boulderPhysics) then
        AppStateManager:getGameObjectController():deleteGameObject(boulder:getId());
        do return end;
    end

    local alreadyWaiting = hasWaitingBoulder();
    local entry = { state = "waiting", age = 0, restTimer = 0, slot = state.nextSlot };
    state.nextSlot = state.nextSlot + 1;
    local id = tostring(boulder:getId());
    boulders[id] = entry;

    if (false == state.boulderWanted or true == alreadyWaiting) then
        -- Came too late or a parked one was taken meanwhile: it waits in the pool for the next push.
        parkBoulder(id, entry, boulder);
        do return end;
    end
    state.boulderWanted = false;

    -- The template hangs without gravity outside of the level. Once per boulder it is put to its place (no setPosition per frame).
    placeBoulder(entry, boulderPhysics);
end

local function updateBoulders(dt)
    local controller = AppStateManager:getGameObjectController();
    local mandrillY = mandrill:getPosition().y;

    for id, entry in pairs(boulders) do
        local boulder = nil;
        if ("parked" ~= entry.state) then
            boulder = controller:getGameObjectFromId(id);
            if (nil == boulder) then
                boulders[id] = nil;
            end
        end
        if (nil ~= boulder) then
            local boulderPhysics = boulder:getPhysicsActiveComponent();
            entry.age = entry.age + dt;

            if ("waiting" == entry.state) then
                if (true == state.isDead) then
                    entry.state = "rolling";
                else
                    holdBoulder(boulderPhysics);
                end
            else
                local velocity = boulderPhysics:getVelocity();
                -- Never faster than maxSpeed sideways, so it can be jumped over on the steep part. Only cut, the vertical speed stays.
                if (math.abs(velocity.x) > MANDRILL2.maxSpeed) then
                    local sign = 1;
                    if (velocity.x < 0) then
                        sign = -1;
                    end
                    boulderPhysics:setVelocity(Vector3(sign * MANDRILL2.maxSpeed, velocity.y, velocity.z));
                end

                if (velocity:length() < MANDRILL2.restSpeed) then
                    entry.restTimer = entry.restTimer + dt;
                else
                    entry.restTimer = 0;
                end

                local fellOut = boulder:getPosition().y < mandrillY - MANDRILL2.fallDepth;
                if (entry.age >= MANDRILL2.lifeTime or entry.restTimer >= MANDRILL2.restTime or true == fellOut) then
                    parkBoulder(id, entry, boulder);
                end
            end
        end
    end
end

-- The blow: the player's script decides about i-frames etc. (onBossStrike), see Mandrill.lua.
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

local function startSwipe()
    removeWaitingBoulders();
    state.phase = "swipe";
    state.phaseTimer = 0;
    state.swipeStruck = false;
    playAnimation(AnimationBlender.ANIM_ATTACK_1, false);
end

local function backToIdle(cooldown)
    state.phase = "idle";
    state.phaseTimer = 0;
    state.cooldown = math.max(state.cooldown, cooldown);
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);
end

local function touchPlayer()
    state.touchCooldown = TOUCH_COOLDOWN;
    facePlayer();
    if ("swipe" ~= state.phase) then
        startSwipe();
    end
    state.swipeStruck = true;
    strikePlayer();
end

local function startPush()
    state.phase = "push";
    state.phaseTimer = 0;
    playAnimation(AnimationBlender.ANIM_ATTACK_1, false);
    -- Normally the boulder already waits (readyLead). If not, it is requested now and pushed as soon as it comes.
    requestBoulder();
end

Mandrill2["connect"] = function(gameObject)
    mandrill = AppStateManager:getGameObjectController():castGameObject(gameObject);
    mandrillId = mandrill:getId();
    profile = getEnemyProfile(mandrill:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    physicsComponent = mandrill:getPhysicsRagDollComponentV2();

    energyBar = mandrill:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);

    resetState();
    boulders = {};
    state.startPosition = mandrill:getPosition();
    -- Down the hill: per scene (Level19 to the left, Level25 to the right), else the default
    state.direction = MANDRILL2.directionByScene[Core:getSceneName() or ""] or MANDRILL2.direction;

    animationBlender = mandrill:getAnimationComponentV2():getAnimationBlender();
    registerAnimations();
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);

    spawner = mandrill:getSpawnComponent();
    spawner:setKeepAliveSpawnedGameObjects(true);
    spawner:setSpawnAtOrigin(false);
    spawner:setCount(1);
    spawner:setIntervalMS(100);
    spawner:setLifeTimeMS(0);
    spawner:setActivated(false);
    spawner:reactOnSpawn(onBoulderSpawned);

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Mandrill2["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Mandrill2["onEnemyDead"]);
end

Mandrill2["disconnect"] = function()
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
    boulders = {};
    resetState();
end

Mandrill2["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= mandrillId or true == state.isDead) then
        do return end;
    end

    if (nil ~= eventData["remainingEnergy"]) then
        showEnergyBar(eventData["remainingEnergy"]);
    end

    -- A blow interrupts the push.
    removeWaitingBoulders();
    state.phase = "idle";
    state.phaseTimer = 0;
    state.cooldown = math.max(state.cooldown, MANDRILL.throwIntervalAfterHit);
    state.damageTimer = startEnemyDamageAnimation(animationBlender, profile, mandrill);
    state.blendLockTimer = BLEND_LOCK_TIME;
end

Mandrill2["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= mandrillId or true == state.isDead) then
        do return end;
    end

    state.isDead = true;
    spawner:setActivated(false);
    removeWaitingBoulders();
    deleteParkedBoulders();

    if (state.energyBarTimer > 0) then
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
    local knockbackFactor = getKnockbackFactor(eventData);
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(mandrillId, profile.deathDeleteDelay);
end

Mandrill2["update"] = function(dt)
    if (nil == mandrill or nil == player) then
        do return end;
    end

    if (state.energyBarTimer > 0) then
        state.energyBarTimer = state.energyBarTimer - dt;
        if (state.energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    state.clock = state.clock + dt;

    -- The boulders still roll while the mandrill is dead.
    updateBoulders(dt);

    if (true == state.isDead) then
        do return end;
    end

    if (state.damageTimer > 0) then
        state.damageTimer = state.damageTimer - dt;
        if (state.damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
            state.blendLockTimer = BLEND_LOCK_TIME;
        end
        do return end;
    end

    if (state.touchCooldown > 0) then
        state.touchCooldown = state.touchCooldown - dt;
    end
    if (state.blendLockTimer > 0) then
        state.blendLockTimer = state.blendLockTimer - dt;
    end

    -- Ran into it: hurts at once (the i-frames of the player space the hits).
    if (state.touchCooldown <= 0 and true == isPlayerTouching()) then
        touchPlayer();
    end

    if ("swipe" == state.phase) then
        facePlayer();
        state.phaseTimer = state.phaseTimer + dt;
        if (false == state.swipeStruck and state.phaseTimer >= MANDRILL.meleeImpactTime) then
            state.swipeStruck = true;
            if (true == isPlayerInMeleeReach()) then
                strikePlayer();
            end
        end
        if (state.phaseTimer >= MANDRILL.meleeDuration) then
            backToIdle(MANDRILL.meleeCooldown);
        end
        do return end;
    end

    -- It always looks down the hill, the boulders roll there.
    faceDirection(state.direction);

    if (false == isPlayerInRange()) then
        if ("push" == state.phase) then
            removeWaitingBoulders();
            backToIdle(MANDRILL2.firstDelay);
        elseif ("idle" == state.phase) then
            removeWaitingBoulders();
            state.cooldown = math.max(state.cooldown, MANDRILL2.firstDelay);
        end
        do return end;
    end

    state.phaseTimer = state.phaseTimer + dt;

    if ("idle" == state.phase) then
        state.cooldown = state.cooldown - dt;
        if (state.cooldown <= MANDRILL2.readyLead) then
            requestBoulder();
        end
        if (state.cooldown <= 0 and state.blendLockTimer <= 0) then
            startPush();
        end
    elseif ("push" == state.phase) then
        -- At the release of the clip, or as soon as a late boulder came.
        if (state.phaseTimer >= MANDRILL2.releaseTime and true == hasWaitingBoulder()) then
            pushWaitingBoulders();
            state.phase = "follow";
            state.phaseTimer = 0;
        elseif (state.phaseTimer >= MANDRILL2.releaseTime + BOULDER_RETRY * 2) then
            -- No boulder came at all: try again with the next push.
            removeWaitingBoulders();
            backToIdle(MANDRILL2.interval);
        end
    elseif ("follow" == state.phase) then
        if (state.phaseTimer >= MANDRILL2.followThroughTime) then
            -- interval counts from push to push.
            state.cooldown = MANDRILL2.interval - MANDRILL2.releaseTime - MANDRILL2.followThroughTime;
            backToIdle(0);
        end
    end
end
