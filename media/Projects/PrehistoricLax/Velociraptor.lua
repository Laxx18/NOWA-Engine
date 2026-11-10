module("Velociraptor", package.seeall);
-- Scene: NavTest, Level16

require("init");

---------------------------------------------------------------------------------------------------
-- Velociraptor: hunts the player on the navmesh like an EMMI in Metroid Dread (TagName "Velociraptor", see EnemyProfiles.Velociraptor
-- in init.lua). The way, the jumps and the drops are done by the AiNavChaseComponent2D, this script decides WHAT it does:
--
--   Patrol  Walks between two points left and right of its start (PATROL_RANGE) and looks around at each of them (Look_Back, Scratch,
--           Shake). It notices the player when it sees him (in front of it, line of sight, see the chase component) or hears him
--           (running or jumping within NOISE_DISTANCE).
--   Alert   Roar (ROAR_TIME), turned to the player. Then Chase.
--   Chase   Always Track: it knows where the player is, also far away and behind walls, and runs the long way over the blocks to him.
--           Within the attack reach it bites, claws or strikes with its tail, one after the other (the player's script starts the
--           attack, see EnemyNearPlayerEvent).
--           Hiding: ducks the player and the raptor can not see him (a block in between), it loses him after HIDE_TIME. Then it only
--           knows the place where it saw him last.
--   Search  Runs to that place, but stops SEARCH_STOP_SHORT in front of it (on its own side), sniffs there for SEARCH_TIME and then
--           goes back to Patrol. Stands the player up and it sees him, or he runs or jumps close by: Alert again.
--           Closer than FIND_DISTANCE it always finds him, ducking right in front of it is no trick.
--
-- A hit pauses it for the damage clip (Damage_A, Damage_B) and makes it hunt at once, without the roar. Killed, it falls as ragdoll.
--
-- Needs on the game object: AiNavChaseComponent2D (Target Id is set here), AnimationComponentV2, PhysicsRagDollComponentV2 (or another
-- physics active component), ValueBarComponent (energy bar), Category "Enemy", TagName "Velociraptor". Optional SimpleSoundComponents
-- named "Roar", "Hurt", "Death".
---------------------------------------------------------------------------------------------------

local VELOCIRAPTOR =
{
    PATROL_RANGE = 5.0,          -- distance of both patrol points from the start position (x)
    PATROL_SPEED = 2.5,          -- walking speed on patrol
    CHASE_SPEED = 6.0,           -- running speed while hunting
    SEARCH_SPEED = 4.0,          -- speed on the way to the place where it saw the player last
    LOOK_AROUND_TIME = 2.0,      -- how long it looks around at a patrol point
    ROAR_TIME = 1.5,             -- roar before the first hunt
    REALERT_ROAR_TIME = 0.7,     -- short roar, when it finds the player again while searching
    NOISE_DISTANCE = 7.0,        -- running or jumping closer than this (x) is heard, also behind its back
    NOISE_DISTANCE_Y = 4.0,      -- the same in y
    NOISE_SPEED = 3.5,           -- the player is noisy above this speed (m/s), standing and ducking are silent
    HIDE_TIME = 1.0,             -- the player has to be hidden (ducking, out of sight) this long until it loses him
    FIND_DISTANCE = 1.5,         -- closer than this it always finds the player
    SEARCH_STOP_SHORT = 2.5,     -- it stops this far in front of the place where it saw the player last
    SEARCH_TIME = 4.0,           -- sniffing time at that place, then back to patrol
    STATE_BLEND_TIME = 0.25      -- blend time of the clips started here
};

local STATE_PATROL = "Patrol";
local STATE_LOOK = "LookAround";
local STATE_ALERT = "Alert";
local STATE_CHASE = "Chase";
local STATE_SEARCH = "Search";
local STATE_SNIFF = "Sniff";

-- Candidates for each clip, the first one the skeleton has is taken. An unknown clip name lets Ogre throw on the first blend, so only
-- existing ones are registered. Attention: locomotion must be an *_InPlace clip, a clip with root motion walks away from the node.
local CLIPS =
{
    idle = { "Idle", "Idle_InPlace" },
    run = { "Run_InPlace", "Run_In_Place", "Run" },
    walk = { "Walk_InPlace", "Walk_In_Place", "Walk" },
    jumpStart = { "Jump_Up", "Jump" },
    fall = { "Fall" },
    land = { "Land" },
    roar = { "Roar" },
    lookBack = { "Look_Back" },
    scratch = { "Scratch" },
    shake = { "Shake" },
    bite = { "Bite" },
    claw = { "Claw" },
    tail = { "Tail" },
    damageA = { "Damage_A", "Damage" },
    damageB = { "Damage_B" }
};

-- Everything of the running raptor in one table: the functions below only need this one upvalue (Lua 5.1 allows 60).
local R = {};

Velociraptor = {}

local function resetState()
    R.raptor = nil;
    R.raptorId = nil;
    R.player = nil;
    R.profile = nil;
    R.chase = nil;
    R.animationBlender = nil;
    R.playerBlender = nil;
    R.energyBar = nil;
    R.energyBarTimer = 0;
    R.damageTimer = 0;
    R.isDead = false;
    R.state = STATE_PATROL;
    R.stateTimer = 0;
    R.homeX = 0;
    R.homeY = 0;
    R.homeZ = 0;
    R.patrolSide = 1;
    R.hiddenTimer = 0;
    R.lastSeenPosition = nil;
    R.lastPlayerPosition = nil;
    R.playerSpeed = 0;
    R.clips = {};
    R.attackClips = {};
    R.attackIndex = 1;
    R.wasAttacking = false;
    R.damageClips = {};
    R.damageIndex = 1;
    R.gestures = {};
    R.locomotion = nil;
    R.roarSound = nil;
    R.deathSound = nil;
    R.enemyHitListenerId = nil;
    R.enemyDeadListenerId = nil;
end

resetState();

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function findClip(available, candidates)
    for i = 1, #candidates do
        if (true == available[candidates[i]]) then
            return candidates[i];
        end
    end
    return nil;
end

-- Registers the first existing clip of the candidates for the id. Returns the clip name or nil.
local function registerClip(available, animationId, candidates)
    local clipName = findClip(available, candidates);
    if (nil ~= clipName) then
        R.animationBlender:registerAnimation(animationId, clipName);
    end
    return clipName;
end

local function setupAnimations()
    local available = {};
    local clipNames = R.animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end

    R.clips.run = findClip(available, CLIPS.run);
    R.clips.walk = findClip(available, CLIPS.walk) or R.clips.run;

    -- Blended by the AiNavChaseComponent2D itself (Auto Animation): ANIM_RUN, ANIM_IDLE_1, ANIM_JUMP_START, ANIM_FALL, ANIM_JUMP_END.
    registerClip(available, AnimationBlender.ANIM_IDLE_1, CLIPS.idle);
    if (nil ~= R.clips.run) then
        R.animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, R.clips.run);
        R.locomotion = R.clips.run;
    end
    registerClip(available, AnimationBlender.ANIM_JUMP_START, CLIPS.jumpStart);
    registerClip(available, AnimationBlender.ANIM_FALL, CLIPS.fall);
    registerClip(available, AnimationBlender.ANIM_JUMP_END, CLIPS.land);
    registerClip(available, AnimationBlender.ANIM_HIGH_JUMP_END, CLIPS.land);
    -- ANIM_ROAR, ANIM_ATTACK_1 and ANIM_TAKE_DAMAGE belong to lua, the chase component does not blend over them.
    registerClip(available, AnimationBlender.ANIM_ROAR, CLIPS.roar);

    -- The looks around at a patrol point.
    local gestureIds = { AnimationBlender.ANIM_IDLE_2, AnimationBlender.ANIM_IDLE_3, AnimationBlender.ANIM_IDLE_4 };
    local gestureClips = { CLIPS.lookBack, CLIPS.scratch, CLIPS.shake };
    for i = 1, #gestureIds do
        if (nil ~= registerClip(available, gestureIds[i], gestureClips[i])) then
            R.gestures[#R.gestures + 1] = gestureIds[i];
        end
    end
    if (0 == #R.gestures) then
        R.gestures[1] = AnimationBlender.ANIM_IDLE_1;
    end

    -- The player's script always blends ANIM_ATTACK_1, so the clip behind it changes after every attack (see updateAttackClip).
    local attackCandidates = { CLIPS.bite, CLIPS.claw, CLIPS.tail };
    for i = 1, #attackCandidates do
        local clipName = findClip(available, attackCandidates[i]);
        if (nil ~= clipName) then
            R.attackClips[#R.attackClips + 1] = clipName;
        end
    end
    if (#R.attackClips > 0) then
        R.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, R.attackClips[1]);
    end

    local damageCandidates = { CLIPS.damageA, CLIPS.damageB };
    for i = 1, #damageCandidates do
        local clipName = findClip(available, damageCandidates[i]);
        if (nil ~= clipName) then
            R.damageClips[#R.damageClips + 1] = clipName;
        end
    end
    if (#R.damageClips > 0) then
        R.animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, R.damageClips[1]);
    end
end

-- The chase component blends ANIM_RUN for every way it runs. On patrol that is the walk clip, hunting the run clip.
local function setLocomotion(clipName)
    if (nil == clipName or clipName == R.locomotion) then
        do return end;
    end
    R.locomotion = clipName;
    R.animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, clipName);
end

local function playSound(sound)
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function showEnergyBar(value)
    if (nil == R.energyBar) then
        do return end;
    end
    R.energyBar:setCurrentValue(value);
    R.energyBar:setActivated(true);
    R.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function isPlayerDucking()
    if (nil == R.playerBlender) then
        return false;
    end
    return true == R.playerBlender:isAnimationActive(AnimationBlender.ANIM_DUCK);
end

local function getPlayerDelta()
    return R.player:getPosition() - R.raptor:getPosition();
end

local function isPlayerNear(distanceX, distanceY)
    local delta = getPlayerDelta();
    return math.abs(delta.x) <= distanceX and math.abs(delta.y) <= distanceY;
end

-- Running or jumping close by. Standing still and ducking make no noise.
local function isPlayerHeard()
    if (true == isPlayerDucking()) then
        return false;
    end
    return R.playerSpeed > VELOCIRAPTOR.NOISE_SPEED and true == isPlayerNear(VELOCIRAPTOR.NOISE_DISTANCE, VELOCIRAPTOR.NOISE_DISTANCE_Y);
end

local function isPlayerNoticed()
    return true == R.chase:canSeeTarget() or true == isPlayerHeard() or true == isPlayerNear(VELOCIRAPTOR.FIND_DISTANCE, VELOCIRAPTOR.FIND_DISTANCE);
end

---------------------------------------------------------------------------------------------------
-- States
---------------------------------------------------------------------------------------------------

local function enterPatrol()
    R.state = STATE_PATROL;
    R.stateTimer = 0;
    R.hiddenTimer = 0;

    R.chase:setPaused(false);
    R.chase:setAlwaysTrack(false);
    R.chase:setChaseSpeed(VELOCIRAPTOR.PATROL_SPEED);
    setLocomotion(R.clips.walk);

    R.patrolSide = -R.patrolSide;
    R.chase:moveTo(Vector3(R.homeX + R.patrolSide * VELOCIRAPTOR.PATROL_RANGE, R.homeY, R.homeZ));
end

local function enterLookAround(duration)
    R.state = STATE_LOOK;
    R.stateTimer = duration;

    R.chase:stop();
    -- Paused, the chase component neither moves nor blends its idle clip over the gesture.
    R.chase:setPaused(true);
    local gesture = R.gestures[math.random(1, #R.gestures)];
    R.animationBlender:blend5(gesture, AnimationBlender.BLEND_WHILE_ANIMATING, VELOCIRAPTOR.STATE_BLEND_TIME, true);
end

local function enterAlert(roarTime)
    R.state = STATE_ALERT;
    R.stateTimer = roarTime;
    R.hiddenTimer = 0;

    R.chase:stop();
    R.chase:setPaused(true);
    R.chase:faceTarget();
    if (true == R.animationBlender:hasAnimation(AnimationBlender.ANIM_ROAR)) then
        R.animationBlender:blend5(AnimationBlender.ANIM_ROAR, AnimationBlender.BLEND_WHILE_ANIMATING, VELOCIRAPTOR.STATE_BLEND_TIME, true);
    end
    playSound(R.roarSound);
end

local function enterChase()
    R.state = STATE_CHASE;
    R.stateTimer = 0;
    R.hiddenTimer = 0;

    R.chase:setPaused(false);
    R.chase:setChaseSpeed(VELOCIRAPTOR.CHASE_SPEED);
    setLocomotion(R.clips.run);
    -- Always Track: the long way to wherever the player is, see the chase component.
    R.chase:setAlwaysTrack(true);
    R.chase:chaseTarget();
end

-- Lost: it only knows where it saw the player last and runs there, but stops in front of that place on its own side.
local function enterSearch()
    R.state = STATE_SEARCH;
    R.stateTimer = 0;
    R.hiddenTimer = 0;

    R.chase:setAlwaysTrack(false);
    R.chase:setChaseSpeed(VELOCIRAPTOR.SEARCH_SPEED);
    setLocomotion(R.clips.run);

    local raptorPosition = R.raptor:getPosition();
    local goal = R.lastSeenPosition;
    if (nil == goal) then
        goal = raptorPosition;
    end

    local towardsGoal = 1;
    if (goal.x < raptorPosition.x) then
        towardsGoal = -1;
    end
    local stopX = goal.x - towardsGoal * VELOCIRAPTOR.SEARCH_STOP_SHORT;
    -- Already that close: it sniffs right where it is.
    if ((stopX - raptorPosition.x) * towardsGoal <= 0) then
        enterLookAround(VELOCIRAPTOR.SEARCH_TIME);
        R.state = STATE_SNIFF;
        do return end;
    end

    R.chase:setPaused(false);
    R.chase:moveTo(Vector3(stopX, goal.y, goal.z));
end

local function enterSniff()
    enterLookAround(VELOCIRAPTOR.SEARCH_TIME);
    R.state = STATE_SNIFF;
end

---------------------------------------------------------------------------------------------------
-- Callbacks of the chase component
---------------------------------------------------------------------------------------------------

local function onArrived()
    if (true == R.isDead) then
        do return end;
    end

    if (STATE_PATROL == R.state) then
        enterLookAround(VELOCIRAPTOR.LOOK_AROUND_TIME);
    elseif (STATE_SEARCH == R.state) then
        enterSniff();
    end
end

-- No way to the goal (e.g. a closed gate, the patrol point lies in a wall).
local function onNoPath()
    if (true == R.isDead) then
        do return end;
    end

    if (STATE_PATROL == R.state) then
        enterLookAround(VELOCIRAPTOR.LOOK_AROUND_TIME);
    elseif (STATE_SEARCH == R.state) then
        enterSniff();
    end
    -- Hunting it keeps trying: the gate may open, the player may come out.
end

---------------------------------------------------------------------------------------------------
-- Attack
---------------------------------------------------------------------------------------------------

-- Bite, claw and tail one after the other: the clip behind ANIM_ATTACK_1 changes as soon as an attack is over.
local function updateAttackClip()
    local attacking = true == R.animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1);
    if (true == R.wasAttacking and false == attacking and #R.attackClips > 1) then
        R.attackIndex = R.attackIndex % #R.attackClips + 1;
        R.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, R.attackClips[R.attackIndex]);
    end
    R.wasAttacking = attacking;
end

local function updateAttack()
    if (true == R.chase:isJumping()) then
        do return end;
    end
    -- Tells the player's script every frame while the player is within the attack reach. That script decides whether the attack
    -- may start (cooldown, i-frames, trade rule) and blends ANIM_ATTACK_1.
    if (true == isPlayerNear(R.profile.attackReach, R.profile.attackReachVertical)) then
        R.chase:faceTarget();
        local eventData = {};
        eventData["enemyId"] = R.raptorId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end

---------------------------------------------------------------------------------------------------
-- Connect / disconnect
---------------------------------------------------------------------------------------------------

Velociraptor["connect"] = function(gameObject)
    resetState();

    R.raptor = AppStateManager:getGameObjectController():castGameObject(gameObject);
    R.raptorId = R.raptor:getId();
    R.profile = getEnemyProfile(R.raptor:getTagName());
    R.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);

    local playerController = R.player:getPlayerControllerJumpNRunComponent();
    if (nil ~= playerController) then
        R.playerBlender = playerController:getAnimationBlender();
    end

    local position = R.raptor:getPosition();
    R.homeX = position.x;
    R.homeY = position.y;
    R.homeZ = position.z;
    R.lastPlayerPosition = R.player:getPosition();

    R.energyBar = R.raptor:getValueBarComponent();
    if (nil ~= R.energyBar) then
        setupEnemyEnergyBar(R.energyBar, R.profile);
    end

    R.roarSound = R.raptor:getSimpleSoundComponentFromName("Roar");
    R.deathSound = R.raptor:getSimpleSoundComponentFromName("Death");

    R.animationBlender = R.raptor:getAnimationComponentV2():getAnimationBlender();
    setupAnimations();

    R.chase = R.raptor:getAiNavChaseComponent2D();
    R.chase:setTargetId(R.player:getId());
    -- The script decides when it hunts, not the component.
    R.chase:setAutoChase(false);
    -- It stands still a bit inside its attack reach, so it bites the player instead of pushing him away.
    R.chase:setStopDistance(R.profile.attackReach * 0.8);
    R.chase:reactOnArrived(onArrived);
    R.chase:reactOnNoPath(onNoPath);

    enterPatrol();

    R.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Velociraptor["onEnemyHit"]);
    R.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Velociraptor["onEnemyDead"]);
end

Velociraptor["disconnect"] = function()
    -- Called at simulation stop AND when the raptor is deleted while the simulation runs (killed).
    if (nil ~= R.enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(R.enemyHitListenerId);
    end
    if (nil ~= R.enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(R.enemyDeadListenerId);
    end
    resetState();
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- A non lethal hit: it hunts at once, without the roar.
Velociraptor["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= R.raptorId or true == R.isDead) then
        do return end;
    end

    showEnergyBar(eventData["remainingEnergy"]);

    if (STATE_CHASE ~= R.state) then
        enterChase();
    end

    -- The other damage clip next time. Only between two hits: changing the clip while it plays would cut it off.
    if (R.damageTimer <= 0 and #R.damageClips > 1) then
        R.damageIndex = R.damageIndex % #R.damageClips + 1;
        R.animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, R.damageClips[R.damageIndex]);
    end

    R.chase:setPaused(true);
    -- Restarted on every hit, so a second blow extends the reaction instead of cutting it off.
    R.damageTimer = startEnemyDamageAnimation(R.animationBlender, R.profile, R.raptor);
end

Velociraptor["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= R.raptorId) then
        do return end;
    end

    -- Only if the bar is up anyway (hit shortly before). Killed with one blow, the bar is not shown at all.
    if (R.energyBarTimer > 0) then
        showEnergyBar(0);
    end

    R.isDead = true;
    R.chase:setActivated(false);

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    playSound(R.deathSound);

    local ragDollComponent = R.raptor:getPhysicsRagDollComponentV2();
    if (nil ~= ragDollComponent) then
        ragDollComponent:setState("Ragdolling");
        -- The heavy blow of the black belt throws further (see getKnockbackFactor in init.lua).
        local knockbackFactor = getKnockbackFactor(eventData);
        ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * R.profile.deathKnockbackHorizontal * knockbackFactor, R.profile.deathKnockbackUp * knockbackFactor, 0));
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(R.raptorId, R.profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Velociraptor["update"] = function(dt)
    if (nil == R.raptor) then
        do return end;
    end

    if (R.energyBarTimer > 0) then
        R.energyBarTimer = R.energyBarTimer - dt;
        if (R.energyBarTimer <= 0 and nil ~= R.energyBar) then
            R.energyBar:setActivated(false);
        end
    end

    if (true == R.isDead) then
        do return end;
    end

    -- Speed of the player for the noise, from his way since the last frame.
    local playerPosition = R.player:getPosition();
    if (dt > 0) then
        R.playerSpeed = playerPosition:distance(R.lastPlayerPosition) / dt;
    end
    R.lastPlayerPosition = playerPosition;

    -- Ducking the player is half as high for the line of sight of the chase component: a block in between hides him.
    local ducking = isPlayerDucking();
    R.chase:setTargetDucking(ducking);
    if (true == R.chase:canSeeTarget()) then
        R.lastSeenPosition = playerPosition;
    end

    updateAttackClip();

    -- The damage clip runs its full time, then it goes on.
    if (R.damageTimer > 0) then
        R.damageTimer = R.damageTimer - dt;
        if (R.damageTimer <= 0) then
            R.damageTimer = 0;
            R.chase:setPaused(false);
            endEnemyDamageAnimation(R.animationBlender, R.profile);
        end
        do return end;
    end

    if (STATE_PATROL == R.state or STATE_LOOK == R.state) then
        if (true == isPlayerNoticed()) then
            enterAlert(VELOCIRAPTOR.ROAR_TIME);
            do return end;
        end
        if (STATE_LOOK == R.state) then
            R.stateTimer = R.stateTimer - dt;
            if (R.stateTimer <= 0) then
                enterPatrol();
            end
        end
        do return end;
    end

    if (STATE_ALERT == R.state) then
        -- Roars at the player: turns towards him.
        R.chase:faceTarget();
        R.stateTimer = R.stateTimer - dt;
        if (R.stateTimer <= 0) then
            enterChase();
        end
        do return end;
    end

    if (STATE_CHASE == R.state) then
        -- Hidden: ducking, out of sight and not right in front of it.
        if (true == ducking and false == R.chase:canSeeTarget() and false == isPlayerNear(VELOCIRAPTOR.FIND_DISTANCE, VELOCIRAPTOR.FIND_DISTANCE)) then
            R.hiddenTimer = R.hiddenTimer + dt;
            if (R.hiddenTimer >= VELOCIRAPTOR.HIDE_TIME) then
                enterSearch();
                do return end;
            end
        else
            R.hiddenTimer = 0;
        end
        updateAttack();
        do return end;
    end

    if (STATE_SEARCH == R.state or STATE_SNIFF == R.state) then
        if (true == isPlayerNoticed()) then
            enterAlert(VELOCIRAPTOR.REALERT_ROAR_TIME);
            do return end;
        end
        if (STATE_SNIFF == R.state) then
            R.stateTimer = R.stateTimer - dt;
            if (R.stateTimer <= 0) then
                enterPatrol();
            end
        end
    end
end
