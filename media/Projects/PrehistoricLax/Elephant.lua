module("Elephant", package.seeall);
-- Scene: Level2 (three elephants: they stomp together, see ELEPHANT in init.lua)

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

-- The stomp (ELEPHANT in init.lua) in one table (Lua 5.1 allows at most 60 upvalues per function). phase: nil (walks its path), "rear"
-- (rears up, the warning), "recover" (stands after the stomp). timer counts down the phase. cooldown: no new stomp of its own before it
-- is 0. wave: the shock wave on the ground after the stomp (originX, originY, front = distance it ran so far, hasHit), nil = none.
local stomp = { phase = nil, timer = 0, cooldown = 0, wave = nil };

Elephant = {}

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

---------------------------------------------------------------------------------------------------
-- The stomp of the herd: an elephant that sees the player within ELEPHANT.stompRangeX starts it, every awake elephant within
-- ELEPHANT.herdRadius of it joins in. All of them rear up together and stomp at the same moment, every stomp sends a shock wave along
-- the ground in both directions. Jumping over each wave is the dodge, a player on the ground is hit (BossStrikeEvent, onlyGrounded).
-- The herd lives in a global table: all elephants of the scene share it (ElephantHerd.stompRemaining is the time left until the
-- stomp, counted down by the elephant that started it, ElephantHerd.leaderId).
---------------------------------------------------------------------------------------------------

ElephantHerd = ElephantHerd or { leaderId = nil, stompRemaining = 0, originX = 0, originY = 0 };

local function playOptionalSound(name)
    local sound = elephant:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function setPathWalking(walking)
    local pathFollowComponent = elephant:getAiPathFollowComponent();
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

local function startRear(remaining)
    stomp.phase = "rear";
    stomp.timer = remaining;
    setPathWalking(false);
    animationBlender:blend5(AnimationBlender.ANIM_JUMP_START, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, false);
    playEnemyTelegraphSound(elephant);
end

local function stompGround()
    stomp.phase = "recover";
    stomp.timer = ELEPHANT.recoverTime;
    stomp.cooldown = ELEPHANT.stompCooldown;
    animationBlender:blend5(AnimationBlender.ANIM_JUMP_END, AnimationBlender.BLEND_WHILE_ANIMATING, 0.05, false);
    playOptionalSound("Stomp");
    local stompParticle = elephant:getParticleFxComponentFromName("Stomp");
    if (nil ~= stompParticle) then
        stompParticle:setActivated(false);
        stompParticle:setActivated(true);
    end
    local position = elephant:getPosition();
    stomp.wave = { originX = position.x, originY = position.y, z = position.z, front = 0, hasHit = false, nextDust = ELEPHANT.waveDustStep, pending = nil };
    -- The ground shakes: the camera of the player, when he is within the reach of the wave. Several elephants of the herd stomp at the same
    -- moment, each adds its share (ELEPHANT.stompShake, without it 0.3).
    if (nil ~= player and math.abs(player:getPosition().x - position.x) <= ELEPHANT.waveReach) then
        local camera = player:getCameraBehaviorFollow2DComponent();
        if (nil ~= camera) then
            camera:addShake(ELEPHANT.stompShake or 0.3);
        end
    end
end

-- A puff of dust where the front of the wave is (ParticleFxComponents "WaveLeft" / "WaveRight", optional). Restarted at every
-- waveDustStep; its particles stay in the world, so a trail of dust runs along the ground. The position is set again one frame later,
-- the restarted effect may only exist then.
local function puffWaveDust(wave)
    local names = { "WaveLeft", "WaveRight" };
    local signs = { -1, 1 };
    wave.pending = {};
    for i = 1, 2 do
        local particle = elephant:getParticleFxComponentFromName(names[i]);
        if (nil ~= particle) then
            local position = Vector3(wave.originX + signs[i] * wave.nextDust, wave.originY + 0.05, wave.z);
            particle:setActivated(false);
            particle:setActivated(true);
            particle:setGlobalPosition(position);
            wave.pending[#wave.pending + 1] = { particle = particle, position = position };
        end
    end
end

-- Ends a stomp at once (hit, death, disconnect). The elephant that leads the herd hands the herd over: the stomp of the others still comes.
local function cancelStomp()
    if (ElephantHerd.leaderId == elephantId) then
        ElephantHerd.leaderId = nil;
    end
    local wasStomping = nil ~= stomp.phase;
    stomp.phase = nil;
    stomp.timer = 0;
    if (true == wasStomping and false == isDead and nil ~= elephant) then
        setPathWalking(true);
    end
end

-- The wave runs along the ground: it hits the player once, the moment its front passes his x, if he stands on the ground near its height.
local function updateWave(dt)
    local wave = stomp.wave;
    if (nil == wave) then
        do return end;
    end
    if (nil ~= wave.pending) then
        for i = 1, #wave.pending do
            wave.pending[i].particle:setGlobalPosition(wave.pending[i].position);
        end
        wave.pending = nil;
    end
    local lastFront = wave.front;
    wave.front = wave.front + ELEPHANT.waveSpeed * dt;
    if (wave.front >= wave.nextDust and wave.nextDust <= ELEPHANT.waveReach) then
        puffWaveDust(wave);
        wave.nextDust = wave.nextDust + ELEPHANT.waveDustStep;
    end
    if (false == wave.hasHit) then
        local playerPosition = player:getPosition();
        local distanceX = math.abs(playerPosition.x - wave.originX);
        if (distanceX > lastFront and distanceX <= wave.front and math.abs(playerPosition.y - wave.originY) <= ELEPHANT.waveMaxDy) then
            wave.hasHit = true;
            local eventData = {};
            eventData["enemyId"] = elephantId;
            eventData["sourcePosition"] = Vector3(wave.originX, wave.originY, playerPosition.z);
            eventData["strengthFactor"] = ELEPHANT.waveStrengthFactor;
            eventData["knockbackHorizontal"] = ELEPHANT.waveKnockbackHorizontal;
            eventData["knockbackUp"] = ELEPHANT.waveKnockbackUp;
            eventData["onlyGrounded"] = true;
            AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
        end
    end
    if (wave.front >= ELEPHANT.waveReach) then
        stomp.wave = nil;
    end
end

-- Returns true while the stomp runs (the update does nothing else then).
local function updateStomp(dt)
    if (stomp.cooldown > 0) then
        stomp.cooldown = stomp.cooldown - dt;
    end
    -- The elephant that started the stomp counts the time of the herd down.
    if (ElephantHerd.leaderId == elephantId and ElephantHerd.stompRemaining > 0) then
        ElephantHerd.stompRemaining = ElephantHerd.stompRemaining - dt;
        if (ElephantHerd.stompRemaining <= 0) then
            ElephantHerd.leaderId = nil;
        end
    end

    if (nil == stomp.phase) then
        local position = elephant:getPosition();
        local delta = player:getPosition() - position;
        if (nil ~= ElephantHerd.leaderId and ElephantHerd.stompRemaining > 0.1) then
            -- The herd stomps: it joins in, if it is near enough.
            if (math.abs(position.x - ElephantHerd.originX) <= ELEPHANT.herdRadius and math.abs(position.y - ElephantHerd.originY) <= ELEPHANT.herdMaxDy) then
                startRear(ElephantHerd.stompRemaining);
                return true;
            end
        elseif (stomp.cooldown <= 0 and math.abs(delta.x) > profile.attackReach and math.abs(delta.x) <= ELEPHANT.stompRangeX and math.abs(delta.y) <= ELEPHANT.waveMaxDy) then
            ElephantHerd.leaderId = elephantId;
            ElephantHerd.stompRemaining = ELEPHANT.rearTime;
            ElephantHerd.originX = position.x;
            ElephantHerd.originY = position.y;
            startRear(ELEPHANT.rearTime);
            return true;
        end
        return false;
    end

    stomp.timer = stomp.timer - dt;
    if ("rear" == stomp.phase) then
        if (stomp.timer <= 0) then
            stompGround();
        end
    elseif (stomp.timer <= 0) then
        stomp.phase = nil;
        setPathWalking(true);
        endEnemyDamageAnimation(animationBlender, profile);
        return false;
    end
    return true;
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
    stomp.phase = nil;
    stomp.timer = 0;
    stomp.cooldown = ELEPHANT.firstStompDelay;
    stomp.wave = nil;
    ElephantHerd.leaderId = nil;
    ElephantHerd.stompRemaining = 0;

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

    if (ElephantHerd.leaderId == elephantId) then
        ElephantHerd.leaderId = nil;
    end
    stomp.phase = nil;
    stomp.timer = 0;
    stomp.wave = nil;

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
    -- Hit while it rears up: the stomp is broken off (only its own, the others of the herd still stomp).
    if ("rear" == stomp.phase) then
        cancelStomp();
        stomp.cooldown = ELEPHANT.stompCooldown;
    end
    -- Only the first hit flinches it (every hit restarted the flinch, three free hits in a row).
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
    cancelStomp();
    stomp.wave = nil;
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

    updateWave(dt);

    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
        end
        do return end;
    end

    if (true == updateStomp(dt)) then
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
