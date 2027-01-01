module("Pterodactyl", package.seeall);
-- Scene: Level1
--
-- First end boss. The fight is one fixed, readable loop:
--
--   ApproachState    hovers at its start position and ignores the player, until the boss area
--                    trigger sends the BossFightStartEvent.
--   RoarState        one roar, so the player knows what just started.
--   PatrolState      a sweep across the whole arena, starting away from the player. At the end of
--                    the sweep the next attack begins - alternating, never random: a boss the
--                    player can read is a boss the player can beat.
--   DiveState        climbs over the player and swoops down onto him. The damage is the ordinary
--                    contact attack every enemy has (EnemyNearPlayerEvent -> PrehistoricLax.lua).
--   EggState         hovers above the player and drops eggs from its SpawnComponent.
--   VulnerableState  after EVERY attack: drops to jump height beside the player and holds still.
--                    That is the window the player is meant to use, and while it is open the boss
--                    does not attack at all (EnemyVulnerableEvent).
--
-- A landed hit always throws the boss back and stuns it briefly, afterwards it carries on with
-- whatever it was doing.
--
-- All timing and all positions come from PTERODACTYL in init.lua.
--
-- Effects (all optional, a missing component or game object is skipped):
--   ParticleFxComponent "Feathers" on the boss (PteroFeathers, BossEffects.particle2): a burst of flakes at every hit and at the death.
--   ParticleFxComponent "Streaks" on the boss (SpeedWind): wind streaks during the dive arc.
--   ParticleFxComponent "Vortex" on the boss (PteroVortex, BossEffects.particle2): air swirls behind the wings while it flaps (normal flight).
--   SimpleSoundComponent "Throw" on the boss (Throw1.wav): played for every dropped egg.
--   Game object "PteroDowndraft" without physics, with ParticleFxComponents "Downdraft" (PteroDowndraft, Repeat true) and "Burst"
--   (DustImpact): the wind of the wings whirls up dust on the ground while the boss flies lower than downdraftHeight, and a puff when
--   it stops to hover beside the player. Moved every frame to the ground below the boss.

require("init");

local pterodactyl = nil;
-- Event handlers compare against this id, never against pterodactyl:getId(): an event can still
-- reach this script after the game object was deleted, and then 'pterodactyl' points to freed memory.
local pterodactylId = nil;
local player = nil;
local profile = nil;
local config = nil;

local physicsComponent = nil;
-- Only for reading the position: the game object is just the shell, the physics component is the body that really moves.
local physicsActiveComponent = nil;
local animationBlender = nil;
local spawnComponent = nil;
local aiLuaComponent = nil;
local movingBehavior = nil;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;

local bossFightStartListenerId = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

-- From the start of the fight until the boss is dead. Before and after it, the boss does nothing.
local isFightRunning = false;

-- While the boss hovers defencelessly after an attack.
local isVulnerable = false;

-- Set by the path goal observer and evaluated one frame later in update, see connect.
local hasReachedGoal = false;
-- What the state that is currently flying wants to do once its path is done. Set by flyTo.
local goalReachedHandler = nil;

-- The behavior the current state drives the boss with. A landed hit switches to NONE for the
-- knockback and update puts this one back when the stun is over.
local stateBehavior = nil;

-- Only one of these runs at a time, each one belongs to exactly one state.
local roarTimer = 0;
local vulnerableTimer = 0;
local stunTimer = 0;
-- How long the egg attack still drops eggs, see EggState. 0 = not dropping.
local eggTimer = 0;

-- Decides whether the next attack is the dive or the eggs.
local attackCounter = 0;

-- The particle effects, in one table (Lua 5.1 allows 60 upvalues per function): downdraftId, groundY, isDowndraftOn.
local effects = {};

Pterodactyl = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function clampValue(value, minimum, maximum)
    if (value < minimum) then
        return minimum;
    end
    if (value > maximum) then
        return maximum;
    end
    return value;
end

-- Switches one of the boss's sounds on or off. A missing sound component (typo, not added in the
-- editor) is skipped instead of crashing the whole fight.
local function setSound(name, active)
    local sound = pterodactyl:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

-- One-shot sounds (Roar, Dive, Hurt): off and on again, so the sound restarts even if the last one
-- is still playing, e.g. two hits in quick succession.
local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

-- The position of the boss BODY. pterodactyl is only the game object, the ragdoll physics component
-- (derived from PhysicsActiveComponent) is what really moves.
local function getBossPosition()
    return physicsActiveComponent:getPosition();
end

-- Length of the horizontal run-up before the boss arrives somewhere, so that it arrives heading
-- towards the player. The fallback keeps the fight working if the key is missing in init.lua.
local function runUpDistance()
    return config.facingRunUp or 4.0;
end

-- Every flight target goes through here, so none of them can ever leave the arena.
local function arenaPosition(x, y)
    return Vector3(clampValue(x, config.minX, config.maxX), clampValue(y, config.minY, config.maxY), config.z);
end

local function blendAnimation(animationId, blendTime)
    -- Looping on purpose, exactly like the attack clip of the ordinary enemies: a non looping clip
    -- blocks every other blend until it has played to the end, and the MovingBehavior slows the
    -- clip down while the boss stands still - it would get stuck in its pose. The timers end the
    -- phases, not the clips.
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime, true);
end

-- Starts a flight along 'waypoints'. 'handler' is called from update one frame after the last
-- waypoint was reached.
--
-- Attention: waypoints must NEVER be added from inside the path goal observer. MovingBehavior's
-- followPath2D calls the observer and clears the path immediately afterwards, so everything added
-- in there would be wiped. That is why the observer only raises a flag and update does the work.
local function flyTo(waypoints, speed, handler)
    physicsComponent:setSpeed(speed);

    for i = 1, #waypoints do
        movingBehavior:getPath():addWayPoint(waypoints[i]);
    end

    goalReachedHandler = handler;
    stateBehavior = BehaviorType.FOLLOW_PATH_2D;
    movingBehavior:setBehavior(stateBehavior);
end

-- Holds the boss on the spot in the air. STOP and not NONE: STOP keeps latching a velocity of zero
-- every frame, so the boss really stands still - with NONE nothing holds it and it drifts on.
local function hover()
    goalReachedHandler = nil;
    stateBehavior = BehaviorType.STOP;
    movingBehavior:setBehavior(stateBehavior);
end

-- Switches a particle effect of the boss on or off. Missing in the scene: skipped.
local function setParticle(name, active)
    local particle = pterodactyl:getParticleFxComponentFromName(name);
    if (nil ~= particle) then
        particle:setActivated(active);
    end
end

-- Off and on again, so a burst starts anew even if the last one still runs.
local function burstParticle(gameObject, name)
    local particle = gameObject:getParticleFxComponentFromName(name);
    if (nil ~= particle) then
        particle:setActivated(false);
        particle:setActivated(true);
    end
end

-- Flapping flight: the wing sound and the air swirls behind the wings together.
local function setFlying(active)
    setSound("Fly", active);
    setParticle("Vortex", active);
end

local function getDowndraftObject()
    if (nil == effects.downdraftId) then
        return nil;
    end
    return AppStateManager:getGameObjectController():getGameObjectFromId(effects.downdraftId);
end

local function setDowndraft(active)
    effects.isDowndraftOn = active;
    local downdraft = getDowndraftObject();
    if (nil ~= downdraft) then
        local particle = downdraft:getParticleFxComponentFromName("Downdraft");
        if (nil ~= particle) then
            particle:setActivated(active);
        end
    end
end

-- The dust below the boss. The ground is where the player last stood on it (the arena floor), the boss blows the dust up while it
-- flies lower than downdraftHeight above it.
local function updateDowndraft()
    local downdraft = getDowndraftObject();
    if (nil == downdraft) then
        do return end;
    end
    local isAirborne = false;
    if (nil ~= _G.isPlayerAirborne) then
        isAirborne = _G.isPlayerAirborne();
    end
    if (nil == effects.groundY or false == isAirborne) then
        effects.groundY = player:getPosition().y;
    end

    local bossPosition = getBossPosition();
    local height = bossPosition.y - effects.groundY;
    local isLow = height > -0.5 and height < (config.downdraftHeight or 4.5);
    if (true == isLow) then
        -- The game object stays where it is, only the particles are shifted below the boss via their offset: setParticleOffsetPosition is
        -- lock-free (the particle node is interpolated by the render thread). Attention: never setAttributePosition every frame, each call waits
        -- for the render thread (about one frame). The game object has no rotation, so the offset is in world axes.
        local offset = Vector3(bossPosition.x, effects.groundY, config.z) - downdraft:getPosition();
        local names = { "Downdraft", "Burst" };
        for i = 1, #names do
            local particle = downdraft:getParticleFxComponentFromName(names[i]);
            if (nil ~= particle) then
                particle:setParticleOffsetPosition(offset);
            end
        end
    end
    if (isLow ~= effects.isDowndraftOn) then
        setDowndraft(isLow);
    end
end

local function setVulnerable(vulnerable)
    isVulnerable = vulnerable;

    local eventData = {};
    eventData["enemyId"] = pterodactylId;
    eventData["isVulnerable"] = vulnerable;
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyVulnerableEvent, eventData);
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

Pterodactyl["connect"] = function(gameObject)
    pterodactyl = AppStateManager:getGameObjectController():castGameObject(gameObject);
    pterodactylId = pterodactyl:getId();
    profile = getEnemyProfile(pterodactyl:getTagName());
    config = PTERODACTYL;
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);

    physicsComponent = pterodactyl:getPhysicsRagDollComponentV2();
    physicsActiveComponent = pterodactyl:getPhysicsActiveComponent();

    spawnComponent = pterodactyl:getSpawnComponent();
    -- Switching the SpawnComponent off at the end of the egg attack must not delete the eggs that are still
    -- falling - they used to vanish in mid air. They disappear after their life time instead (eggLifeTimeMS, set in EggState).
    -- disconnect of the SpawnComponent still removes them all.
    spawnComponent:setKeepAliveSpawnedGameObjects(true);
    spawnComponent:setActivated(false);
    -- Every dropped egg is thrown with a sound
    spawnComponent:reactOnSpawn(function(spawnedGameObject, originGameObject)
        playSound("Throw");
    end);

    energyBar = pterodactyl:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;

    -- Only "in place" clips for everything the MovingBehavior drives. A clip with root motion would
    -- move the boss a second time and fight the steering.
    animationBlender = pterodactyl:getAnimationComponentV2():getAnimationBlender();
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Hovering");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Look_Side");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Flap_InPlace");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_SOUTH, "Fly_Up_InPlace");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Glide_InPlace");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Glide_InPlace");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Take_Off");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Air_Attack_Claw");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Air_Attack_Bite");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_3, "Air_Roar");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Air_Damage_Light");

    aiLuaComponent = pterodactyl:getAiLuaComponent();
    movingBehavior = aiLuaComponent:getMovingBehavior();
    movingBehavior:setGoalRadius(config.goalRadius);
    -- The boss flies in open air, nothing can wedge it - and the slow approach to a waypoint would
    -- look exactly like being stuck. 0 switches the check off.
    movingBehavior:setStuckCheckTime(0);
    -- Turns the boss into its flight direction, so it faces left when it flies left. The upright
    -- constraint of the physics component (ConstraintDirection 0 1 0) keeps it from pitching over.
    movingBehavior:setAutoOrientation(true);
	movingBehavior:setRotationSpeed(config.rotationSpeed or 10.0);

    -- ONE observer for all states. The state that is currently flying puts its continuation into
    -- goalReachedHandler, see flyTo.
    aiLuaComponent:reactOnPathGoalReached(function()
        hasReachedGoal = true;
    end);

    isFightRunning = false;
    isVulnerable = false;
    hasReachedGoal = false;
    goalReachedHandler = nil;
    roarTimer = 0;
    vulnerableTimer = 0;
    stunTimer = 0;
    eggTimer = 0;
    attackCounter = 0;

    -- The loop must not run before the boss flies.
    setFlying(false);

    effects = {};
    effects.isDowndraftOn = false;
    local downdraft = AppStateManager:getGameObjectController():getGameObjectFromName(config.downdraftName or "PteroDowndraft");
    if (nil ~= downdraft) then
        effects.downdraftId = downdraft:getId();
        setDowndraft(false);
    end
    setParticle("Streaks", false);

    bossFightStartListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.BossFightStartEvent, Pterodactyl["onBossFightStart"]);
    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Pterodactyl["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Pterodactyl["onEnemyDead"]);
end

Pterodactyl["disconnect"] = function()
    -- Called at simulation stop AND when the boss is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(bossFightStartListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    bossFightStartListenerId = nil;
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;

    isFightRunning = false;
    isVulnerable = false;
    goalReachedHandler = nil;
    stateBehavior = nil;
    effects = {};

    pterodactyl = nil;
    pterodactylId = nil;
    player = nil;
    profile = nil;
    config = nil;
    physicsComponent = nil;
    physicsActiveComponent = nil;
    animationBlender = nil;
    spawnComponent = nil;
    aiLuaComponent = nil;
    movingBehavior = nil;
    energyBar = nil;
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- Sent by the boss area trigger as soon as the player has run into the arena and the gates came down.
Pterodactyl["onBossFightStart"] = function(eventData)
    if (true == isFightRunning) then
        do return end;
    end

    log("[Pterodactyl] Boss fight started");
    isFightRunning = true;
    aiLuaComponent:changeState(RoarState);
end

Pterodactyl["onEnemyHit"] = function(eventData)
    -- The event fires for ANY hit enemy - only react if it's this one.
    if (eventData["enemyId"] ~= pterodactylId) then
        do return end;
    end

    showEnergyBar(eventData["remainingEnergy"]);
    blendAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
    playSound("Hurt");
    burstParticle(pterodactyl, "Feathers");

    -- Thrown back. BehaviorType.NONE and not STOP: STOP would latch a velocity of zero every frame
    -- and brake the impulse away at once. update puts the state's behavior back when the stun is
    -- over, so the boss simply continues the flight it was on.
    movingBehavior:setBehavior(BehaviorType.NONE);
    -- The heavy blow of the black belt throws further.
    local knockbackFactor = getKnockbackFactor(eventData);
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(eventData["hitDirection"].x * config.hitKnockbackHorizontal * knockbackFactor, config.hitKnockbackUp * knockbackFactor, 0));
    stunTimer = config.hitStunTime;
end

Pterodactyl["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= pterodactylId) then
        do return end;
    end

    isFightRunning = false;
    setVulnerable(false);
    spawnComponent:setActivated(false);

    -- WeaponStick only switches an AiPathFollowComponent off, the boss is driven by an
    -- AiLuaComponent - without this the moving behavior would keep pushing the ragdoll around.
    movingBehavior:setBehavior(BehaviorType.NONE);

    -- Only if the bar is up anyway (the enemy was hit shortly before). Killed with one blow, the
    -- bar is not shown at all.
    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    -- The loop would otherwise keep running while the corpse lies there.
    setFlying(false);
    playSound("Death");
    burstParticle(pterodactyl, "Feathers");
    setParticle("Streaks", false);
    setDowndraft(false);

    local ragDollComponent = pterodactyl:getPhysicsRagDollComponentV2();
    -- The boss flies with a gravity of zero, so without this the corpse would hang in the air.
    ragDollComponent:setGravity(Vector3(0, -16.9, 0));
    ragDollComponent:setState("Ragdolling");
    -- ONE impulse, not the latched applyRequiredForceForVelocity, which would hold the body at a
    -- constant velocity.
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(pterodactylId, profile.deathDeleteDelay);
	
	-- The fight is won: the player's script plays the victory jingle and pose, then the gates go up (BOSS_VICTORY, VictoryState).
	sendBossDefeated("Pterodactyl");

end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame. ALL timing of the fight runs here, the states only
-- set the flight up and start a timer.
---------------------------------------------------------------------------------------------------
Pterodactyl["update"] = function(dt)
    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    if (false == isFightRunning) then
        do return end;
    end

    updateDowndraft();

    -- Knocked back after a landed hit. Nothing else happens while the boss is flying backwards,
    -- which also pauses the vulnerable window: a hit is always rewarded with a chance at the next.
    if (stunTimer > 0) then
        stunTimer = stunTimer - dt;
        if (stunTimer <= 0) then
            stunTimer = 0;
            if (nil ~= stateBehavior) then
                movingBehavior:setBehavior(stateBehavior);
            end
            blendAnimation(AnimationBlender.ANIM_IDLE_1, 0.2);
        end
        do return end;
    end

    -- One frame after the last waypoint was reached, see the observer in connect. The handler is
    -- taken out BEFORE it is called, because it usually starts the next flight and sets a new one.
    if (true == hasReachedGoal) then
        hasReachedGoal = false;

        local handler = goalReachedHandler;
        goalReachedHandler = nil;
        if (handler ~= nil) then
            handler();
        end
    end

    if (roarTimer > 0) then
        roarTimer = roarTimer - dt;
        if (roarTimer <= 0) then
            roarTimer = 0;
            aiLuaComponent:changeState(PatrolState);
        end
    end

    if (vulnerableTimer > 0) then
        vulnerableTimer = vulnerableTimer - dt;
        if (vulnerableTimer <= 0) then
            vulnerableTimer = 0;
            aiLuaComponent:changeState(PatrolState);
        end
    end

    -- The egg attack ends by time, not at the end of a sweep: as many eggs as fit into eggDropTime.
    if (eggTimer > 0) then
        eggTimer = eggTimer - dt;
        if (eggTimer <= 0) then
            eggTimer = 0;
            spawnComponent:setActivated(false);
            -- The sweep that is still running is dropped, VulnerableState starts its own flight.
            movingBehavior:getPath():clear();
            aiLuaComponent:changeState(VulnerableState);
        end
    end

    -- Tells the player's script every frame while the player is within the attack reach. While the
    -- boss is defenceless only if its profile says it still hurts on contact (hurtsWhileVulnerable).
    if (false == isVulnerable or true == profile.hurtsWhileVulnerable) then
        local delta = player:getPosition() - getBossPosition();
        if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
            local eventData = {};
            eventData["enemyId"] = pterodactylId;
            AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
        end
    end
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent. The start state in the editor is ApproachState.
---------------------------------------------------------------------------------------------------

ApproachState = {}

ApproachState["enter"] = function(gameObject)
    log("[Pterodactyl] Enter ApproachState: " .. gameObject:getName());
    hover();
    blendAnimation(AnimationBlender.ANIM_IDLE_1, 0.3);
end

---------------------------------------------------------------------------------------------------

RoarState = {}

RoarState["enter"] = function(gameObject)
    log("[Pterodactyl] Enter RoarState");
    hover();
    blendAnimation(AnimationBlender.ANIM_ATTACK_3, 0.2);
    roarTimer = config.roarTime;
    playSound("Roar");
end

RoarState["exit"] = function(gameObject)
    roarTimer = 0;
    setSound("Roar", false);
end

---------------------------------------------------------------------------------------------------

PatrolState = {}

PatrolState["enter"] = function(gameObject)
    log("[Pterodactyl] Enter PatrolState");
    blendAnimation(AnimationBlender.ANIM_WALK_NORTH, 0.3);

    local centerX = (config.minX + config.maxX) * 0.5;

    -- Always starts on the side the player is NOT on, so the boss crosses the whole screen once
    -- before it attacks. The raised middle waypoint turns the straight line into an arc.
    local firstX = config.minX;
    local lastX = config.maxX;
    if (player:getPosition().x < centerX) then
        firstX = config.maxX;
        lastX = config.minX;
    end

    setFlying(true);

    local waypoints = {};
    waypoints[1] = arenaPosition(firstX, config.patrolY);
    waypoints[2] = arenaPosition(centerX, config.patrolY + config.patrolAmplitude);
    waypoints[3] = arenaPosition(lastX, config.patrolY);

    flyTo(waypoints, config.cruiseSpeed, function()
        -- Alternating and not random: a pattern the player can learn is what makes a boss fair.
        attackCounter = attackCounter + 1;
        if (attackCounter % 2 == 1) then
            aiLuaComponent:changeState(DiveState);
        else
            aiLuaComponent:changeState(EggState);
        end
    end);
end

PatrolState["exit"] = function(gameObject)
    setFlying(false);
end

---------------------------------------------------------------------------------------------------

-- Like arenaPosition, but the bottom of the dive has to be able to go below the arena floor limit
-- to reach the player, so only x is limited.
local function divePosition(x, y)
    return Vector3(clampValue(x, config.minX, config.maxX), math.min(y, config.maxY), config.z);
end

-- The dive itself: a U shaped arc through the position the player has RIGHT NOW. The boss starts
-- where it is, goes down in a parabola, passes the player at the lowest point and climbs up the
-- other side as high as it started.
local function startDiveArc()
    blendAnimation(AnimationBlender.ANIM_RUN, 0.2);

    -- The flapping stops, the dive sound takes over.
    setFlying(false);
    playSound("Dive");
    setParticle("Streaks", true);

    local playerPosition = player:getPosition();
    local bossPosition = getBossPosition();

    -- Travels towards the player and on past him.
    local direction = 1;
    if (playerPosition.x < bossPosition.x) then
        direction = -1;
    end

    -- At least a few units, so a player standing right below the boss still gets an arc.
    local radius = math.max(math.abs(playerPosition.x - bossPosition.x), 3.0);
    local topY = bossPosition.y;
    local bottomY = playerPosition.y + config.diveHeightOverPlayer;
    local points = config.diveArcPoints;

    local waypoints = {};
    for i = 1, points do
        -- From just after the start (-1) to the exit (+1), the lowest point is at 0 = the player.
        local t = -1 + 2 * i / points;
        waypoints[i] = divePosition(playerPosition.x + direction * radius * t, bottomY + (topY - bottomY) * t * t);
    end

    flyTo(waypoints, config.diveSpeed, function()
        aiLuaComponent:changeState(VulnerableState);
    end);
end

DiveState = {}

DiveState["enter"] = function(gameObject)
    log("[Pterodactyl] Enter DiveState");
    setFlying(true);
    blendAnimation(AnimationBlender.ANIM_WALK_NORTH, 0.2);

    local playerPosition = player:getPosition();
    local side = -1;
    if (getBossPosition().x > playerPosition.x) then
        side = 1;
    end

    local entryX = playerPosition.x + side * config.diveArcRadius;
    local entryY = playerPosition.y + config.diveApproachHeight;

    -- Run-up as in VulnerableState: out first, then horizontally towards the player into the
    -- start of the arc. That way the boss is already facing the right way when the dive begins,
    -- wherever the player stands.
    local waypoints = {};
    waypoints[1] = arenaPosition(entryX + side * runUpDistance(), entryY);
    waypoints[2] = arenaPosition(entryX, entryY);

    flyTo(waypoints, config.cruiseSpeed, startDiveArc);
end

DiveState["exit"] = function(gameObject)
    setParticle("Streaks", false);
    physicsComponent:setSpeed(config.cruiseSpeed);
    setFlying(false);
    setSound("Dive", false);
end

---------------------------------------------------------------------------------------------------

EggState = {}

-- One leg of the egg sweep, then the next one back, until eggTimer ends the attack in update.
local function sweepEggs(fromX, toX)
    flyTo({ arenaPosition(toX, config.eggHeight) }, config.eggSweepSpeed, function()
        sweepEggs(toX, fromX);
    end);
end

-- Milliseconds between two eggs for the current difficulty, see PTERODACTYL.eggIntervalMS in init.lua.
local function eggIntervalMS()
    local intervals = config.eggIntervalMS;
    if (nil == intervals) then
        return 1000;
    end
    return intervals[getDifficulty()] or intervals[DIFFICULTY_NORMAL] or 1000;
end

EggState["enter"] = function(gameObject)
    log("[Pterodactyl] Enter EggState");
    setFlying(true);
    blendAnimation(AnimationBlender.ANIM_WALK_NORTH, 0.2);

    local waypoints = {};
    waypoints[1] = arenaPosition(player:getPosition().x, config.eggHeight);

    flyTo(waypoints, config.cruiseSpeed, function()
        -- Above the player. From here on the boss drops eggs WHILE it sweeps back and forth, so they
        -- land all over the arena. No roar and no hovering: it keeps flying the whole time.
        local halfWidth = config.eggSweepHalfWidth;
        local left = clampValue(player:getPosition().x - halfWidth, config.minX, config.maxX - 2 * halfWidth);
        local right = left + 2 * halfWidth;

        -- Starts at the nearer end, so the first leg is short.
        local first = left;
        local second = right;
        local bossX = getBossPosition().x;
        if (math.abs(bossX - right) < math.abs(bossX - left)) then
            first = right;
            second = left;
        end

        spawnComponent:setIntervalMS(eggIntervalMS());
        -- Overrides the SpawnLifeTime of the scene: the eggs fall down and vanish shortly after, see PTERODACTYL.eggLifeTimeMS.
        spawnComponent:setLifeTimeMS(config.eggLifeTimeMS or 1800);
        spawnComponent:setActivated(true);
        -- A hair longer than the drop time, so the last egg that fits in is still dropped.
        eggTimer = config.eggDropTime + 0.05;

        -- To the near end first, from there back and forth.
        flyTo({ arenaPosition(first, config.eggHeight) }, config.eggSweepSpeed, function()
            sweepEggs(first, second);
        end);
    end);
end

EggState["exit"] = function(gameObject)
    eggTimer = 0;
    spawnComponent:setActivated(false);
    physicsComponent:setSpeed(config.cruiseSpeed);
    setFlying(false);
end

---------------------------------------------------------------------------------------------------

VulnerableState = {}

VulnerableState["enter"] = function(gameObject)
    log("[Pterodactyl] Enter VulnerableState");
    blendAnimation(AnimationBlender.ANIM_IDLE_1, 0.3);

    local playerPosition = player:getPosition();

    -- Beside the player and not on top of him. It keeps the side it is already on, so it does not
    -- fly through the player to get there. side = +1: boss is right of the player.
    local side = 1;
    if (getBossPosition().x < playerPosition.x) then
        side = -1;
    end

    local targetX = playerPosition.x + side * config.vulnerableOffsetX;
    local targetY = playerPosition.y + config.vulnerableHeightOverPlayer;

    -- A run-up: first to a point further out at the same height, then straight towards the
    -- player. The last leg is horizontal and points at the player, so the boss arrives facing him
    -- and not sideways to the screen.
    local waypoints = {};
    waypoints[1] = arenaPosition(targetX + side * runUpDistance(), targetY);
    waypoints[2] = arenaPosition(targetX, targetY);

    setFlying(true);

    flyTo(waypoints, config.cruiseSpeed, function()
        hover();
        setVulnerable(true);
        vulnerableTimer = config.vulnerableTime;
        -- It brakes with a few strong wing beats: a puff of dust on the ground below it.
        local downdraft = getDowndraftObject();
        if (nil ~= downdraft and true == effects.isDowndraftOn) then
            burstParticle(downdraft, "Burst");
        end
    end);
end

VulnerableState["exit"] = function(gameObject)
    setVulnerable(false);
    vulnerableTimer = 0;
    setFlying(false);
end
