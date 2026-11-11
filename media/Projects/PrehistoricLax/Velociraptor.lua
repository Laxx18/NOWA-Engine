module("Velociraptor", package.seeall);
-- Scene: NavTest, Level16

require("init");

---------------------------------------------------------------------------------------------------
-- Velociraptor: hunts the player on the navmesh like an EMMI in Metroid Dread (TagName "Velociraptor", see EnemyProfiles.Velociraptor
-- in init.lua). The way, the jumps and the drops are done by the AiNavChaseComponent2D. WHAT it does is decided by goals of the
-- AiLuaGoalComponent (Root Goal Name: FindLaxGoal):
--
--   FindLaxGoal       The main goal, the composite. It always runs and picks the sub goal: it notices the player (sight, noise, very
--                     close) and interrupts patrol or search with RoarGoal. It also runs what every frame needs (energy bar, damage
--                     clip, ducking, last seen position).
--   ProwlGoal         (PROWL true) It smells where the player is and walks there through the whole level, on the long way over the
--                     blocks, slower than hunting. Every PROWL_REPATH_TIME it takes the newest position. Arrived: LookAroundGoal. No way
--                     (the player is in the air, or in a part of the level it can not reach, e.g. above a slide): PatrolGoal once, then
--                     it tries again. Seen, heard or very close: RoarGoal.
--   PatrolGoal        (PROWL false) Walks to the next of two points left and right of the start (PATROL_RANGE). Then LookAroundGoal.
--   LookAroundGoal    Looks around (Look_Back, Scratch, Shake) for LOOK_AROUND_TIME. Then ProwlGoal (or PatrolGoal) again.
--   RoarGoal          Roars at the player (ROAR_TIME, after a search the shorter REALERT_ROAR_TIME). Then ChaseGoal.
--   ChaseGoal         Always Track: it knows where the player is, also far away and behind walls, and runs the long way over the
--                     blocks to him. In reach it bites, claws or strikes with its tail, one after the other (the player's script
--                     starts the attack, see EnemyNearPlayerEvent). Ducks the player out of its sight for HIDE_TIME, it has lost him:
--                     SearchGoal.
--   SearchGoal        Runs to the place where it saw the player last, but stops SEARCH_STOP_SHORT in front of it. Then SniffGoal.
--   SniffGoal         Sniffs there for SEARCH_TIME, then ProwlGoal (or PatrolGoal).
--
-- A hit pauses it for the damage clip (Damage_A, Damage_B) and makes it hunt at once, without the roar. Killed, it falls as ragdoll.
--
-- Attention, how the goal machine of the engine works (ki/GoalComposite.h), the script is built around it:
--   - Only ONE sub goal is in the list at a time. With two or more, a completed front goal is set back to ACTIVE by processSubGoals
--     (it shares its GoalResult with the composite) and never leaves the list. So the next goal is added when the current one is done.
--   - The 'activate' of a sub goal is never called (addSubGoal only checks that it exists). A sub goal starts on its first 'process',
--     there its status is still INACTIVE.
--   - Lua can not clear the sub goals (removeAllSubGoals is not bound on the component). An interrupt sets 'abort', the running sub goal
--     completes on its next process, and FindLaxGoal adds the waiting one.
--   - FAILED is never used: the composite sets a failed result back to INACTIVE, the goal would start again.
--
-- The script is common to all raptors (Has Common Script): everything of one raptor is in 'raptors[id]', the goals get the game object.
--
-- Needs on the game object: AiNavChaseComponent2D (Target Id is set here), AiLuaGoalComponent (Root Goal Name FindLaxGoal),
-- AnimationComponentV2, PhysicsRagDollComponentV2 (or another physics active component), ValueBarComponent, Category "Enemy",
-- TagName "Velociraptor". Optional SimpleSoundComponents named "Roar", "Hurt", "Death".
---------------------------------------------------------------------------------------------------

local VELOCIRAPTOR =
{
    PROWL = true,                -- true: it walks towards the player through the whole level (smell); false: it patrols at its start
    PROWL_SPEED = 3.0,           -- walking speed while prowling
    PROWL_REPATH_TIME = 2.0,     -- while prowling it takes the newest position of the player this often
    PATROL_RANGE = 2.5,          -- distance of both patrol points from the start position (x), keep it inside the start platform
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

-- Everything of one raptor, by game object id.
local raptors = {};
local raptorCount = 0;
local player = nil;
local playerBlender = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

Velociraptor = {}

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
local function registerClip(r, available, animationId, candidates)
    local clipName = findClip(available, candidates);
    if (nil ~= clipName) then
        r.animationBlender:registerAnimation(animationId, clipName);
    end
    return clipName;
end

local function setupAnimations(r)
    local available = {};
    local clipNames = r.animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end

    r.runClip = findClip(available, CLIPS.run);
    r.walkClip = findClip(available, CLIPS.walk) or r.runClip;

    -- Blended by the AiNavChaseComponent2D itself (Auto Animation): ANIM_RUN, ANIM_IDLE_1, ANIM_JUMP_START, ANIM_FALL, ANIM_JUMP_END.
    registerClip(r, available, AnimationBlender.ANIM_IDLE_1, CLIPS.idle);
    if (nil ~= r.runClip) then
        r.animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, r.runClip);
        r.locomotion = r.runClip;
    end
    registerClip(r, available, AnimationBlender.ANIM_JUMP_START, CLIPS.jumpStart);
    registerClip(r, available, AnimationBlender.ANIM_FALL, CLIPS.fall);
    registerClip(r, available, AnimationBlender.ANIM_JUMP_END, CLIPS.land);
    registerClip(r, available, AnimationBlender.ANIM_HIGH_JUMP_END, CLIPS.land);
    -- ANIM_ROAR, ANIM_ATTACK_1 and ANIM_TAKE_DAMAGE belong to lua, the chase component does not blend over them.
    registerClip(r, available, AnimationBlender.ANIM_ROAR, CLIPS.roar);

    -- The looks around.
    local gestureIds = { AnimationBlender.ANIM_IDLE_2, AnimationBlender.ANIM_IDLE_3, AnimationBlender.ANIM_IDLE_4 };
    local gestureClips = { CLIPS.lookBack, CLIPS.scratch, CLIPS.shake };
    r.gestures = {};
    for i = 1, #gestureIds do
        if (nil ~= registerClip(r, available, gestureIds[i], gestureClips[i])) then
            r.gestures[#r.gestures + 1] = gestureIds[i];
        end
    end
    if (0 == #r.gestures) then
        r.gestures[1] = AnimationBlender.ANIM_IDLE_1;
    end

    -- The player's script always blends ANIM_ATTACK_1, so the clip behind it changes after every attack (see updateAttackClip).
    r.attackClips = {};
    local attackCandidates = { CLIPS.bite, CLIPS.claw, CLIPS.tail };
    for i = 1, #attackCandidates do
        local clipName = findClip(available, attackCandidates[i]);
        if (nil ~= clipName) then
            r.attackClips[#r.attackClips + 1] = clipName;
        end
    end
    if (#r.attackClips > 0) then
        r.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, r.attackClips[1]);
    end

    r.damageClips = {};
    local damageCandidates = { CLIPS.damageA, CLIPS.damageB };
    for i = 1, #damageCandidates do
        local clipName = findClip(available, damageCandidates[i]);
        if (nil ~= clipName) then
            r.damageClips[#r.damageClips + 1] = clipName;
        end
    end
    if (#r.damageClips > 0) then
        r.animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, r.damageClips[1]);
    end
end

-- The chase component blends ANIM_RUN for every way it runs. On patrol that is the walk clip, hunting the run clip.
local function setLocomotion(r, clipName)
    if (nil == clipName or clipName == r.locomotion) then
        do return end;
    end
    r.locomotion = clipName;
    r.animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, clipName);
end

local function playSound(sound)
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function showEnergyBar(r, value)
    if (nil == r.energyBar) then
        do return end;
    end
    r.energyBar:setCurrentValue(value);
    r.energyBar:setActivated(true);
    r.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function isPlayerDucking()
    if (nil == playerBlender) then
        return false;
    end
    return true == playerBlender:isAnimationActive(AnimationBlender.ANIM_DUCK);
end

local function isPlayerNear(r, distanceX, distanceY)
    local delta = player:getPosition() - r.raptor:getPosition();
    return math.abs(delta.x) <= distanceX and math.abs(delta.y) <= distanceY;
end

-- Running or jumping close by. Standing still and ducking make no noise.
local function isPlayerHeard(r)
    if (true == r.playerDucking) then
        return false;
    end
    return r.playerSpeed > VELOCIRAPTOR.NOISE_SPEED and true == isPlayerNear(r, VELOCIRAPTOR.NOISE_DISTANCE, VELOCIRAPTOR.NOISE_DISTANCE_Y);
end

local function isPlayerNoticed(r)
    return true == r.chase:canSeeTarget() or true == isPlayerHeard(r) or true == isPlayerNear(r, VELOCIRAPTOR.FIND_DISTANCE, VELOCIRAPTOR.FIND_DISTANCE);
end

-- Bite, claw and tail one after the other: the clip behind ANIM_ATTACK_1 changes as soon as an attack is over.
local function updateAttackClip(r)
    local attacking = true == r.animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1);
    if (true == r.wasAttacking and false == attacking and #r.attackClips > 1) then
        r.attackIndex = r.attackIndex % #r.attackClips + 1;
        r.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, r.attackClips[r.attackIndex]);
    end
    r.wasAttacking = attacking;
end

---------------------------------------------------------------------------------------------------
-- Goal handling (see the attention block at the top)
---------------------------------------------------------------------------------------------------

-- What comes after a goal that completed on its own.
-- The quiet goal: prowling towards the player or patrolling at the start.
local IDLE_GOAL = "PatrolGoal";
if (true == VELOCIRAPTOR.PROWL) then
    IDLE_GOAL = "ProwlGoal";
end

local NEXT_GOAL =
{
    ProwlGoal = "LookAroundGoal",
    PatrolGoal = "LookAroundGoal",
    LookAroundGoal = IDLE_GOAL,
    RoarGoal = "ChaseGoal",
    ChaseGoal = "SearchGoal",
    SearchGoal = "SniffGoal",
    SniffGoal = IDLE_GOAL
};

-- The goal tables by name, filled below.
local GOALS = {};

local function startGoal(r, goalName)
    r.currentGoal = goalName;
    r.abortGoal = false;
    r.aiGoalComponent:addSubGoal(GOALS[goalName]);
end

-- Interrupts the running sub goal: it completes on its next process, then goalName follows.
local function requestGoal(r, goalName)
    if (r.currentGoal == goalName or r.pendingGoal == goalName) then
        do return end;
    end
    r.pendingGoal = goalName;
    r.abortGoal = true;
end

-- A sub goal from three functions of one raptor: enter(r) on the first process, update(r, dt) returns true when done, leave(r) optional.
local function makeGoal(goalName, enter, update, leave)
    local goal = {};

    -- Must exist for addSubGoal, the engine never calls it. The goal starts in process.
    goal["activate"] = function(gameObject, goalResult)
    end

    goal["process"] = function(gameObject, dt, goalResult)
        local r = raptors[gameObject:getId()];
        if (nil == r or true == r.isDead) then
            goalResult:setStatus(GoalResult.COMPLETED);
            do return end;
        end

        if (GoalResult.INACTIVE == goalResult:getStatus()) then
            goalResult:setStatus(GoalResult.ACTIVE);
            enter(r);
        end

        if (true == r.abortGoal) then
            goalResult:setStatus(GoalResult.COMPLETED);
            do return end;
        end

        -- The damage clip runs, the goal waits.
        if (r.damageTimer > 0) then
            do return end;
        end

        if (true == update(r, dt)) then
            goalResult:setStatus(GoalResult.COMPLETED);
        end
    end

    goal["terminate"] = function(gameObject, goalResult)
        local r = raptors[gameObject:getId()];
        if (nil ~= r and nil ~= leave) then
            leave(r);
        end
    end

    GOALS[goalName] = goal;
    return goal;
end

---------------------------------------------------------------------------------------------------
-- Sub goals
---------------------------------------------------------------------------------------------------

local function enterStand(r, duration)
    r.goalTimer = duration;
    r.chase:stop();
    -- Paused, the chase component neither moves nor blends its idle clip over the gesture.
    r.chase:setPaused(true);
    local gesture = r.gestures[math.random(1, #r.gestures)];
    r.animationBlender:blend5(gesture, AnimationBlender.BLEND_WHILE_ANIMATING, VELOCIRAPTOR.STATE_BLEND_TIME, true);
end

local function updateTimer(r, dt)
    r.goalTimer = r.goalTimer - dt;
    return r.goalTimer <= 0;
end

local function leaveStand(r)
    r.chase:setPaused(false);
end

PatrolGoal = makeGoal("PatrolGoal",
    function(r)
        r.arrived = false;
        r.noPath = false;
        r.chase:setPaused(false);
        r.chase:setAlwaysTrack(false);
        r.chase:setChaseSpeed(VELOCIRAPTOR.PATROL_SPEED);
        setLocomotion(r, r.walkClip);
        r.patrolSide = -r.patrolSide;
        r.chase:moveTo(Vector3(r.home.x + r.patrolSide * VELOCIRAPTOR.PATROL_RANGE, r.home.y, r.home.z));
    end,
    function(r, dt)
        -- No way (e.g. the patrol point lies in a wall): it looks around and takes the other point.
        return true == r.arrived or true == r.noPath;
    end,
    nil);

ProwlGoal = makeGoal("ProwlGoal",
    function(r)
        r.arrived = false;
        r.noPath = false;
        r.goalTimer = VELOCIRAPTOR.PROWL_REPATH_TIME;
        r.chase:setPaused(false);
        r.chase:setAlwaysTrack(false);
        r.chase:setChaseSpeed(VELOCIRAPTOR.PROWL_SPEED);
        setLocomotion(r, r.walkClip);
        r.chase:moveTo(player:getPosition());
    end,
    function(r, dt)
        if (true == r.noPath) then
            -- No way to the player: it patrols at its place meanwhile.
            r.pendingGoal = "PatrolGoal";
            return true;
        end
        if (true == r.arrived) then
            return true;
        end
        -- The player moves on: the newest position.
        r.goalTimer = r.goalTimer - dt;
        if (r.goalTimer <= 0) then
            r.goalTimer = VELOCIRAPTOR.PROWL_REPATH_TIME;
            r.chase:moveTo(player:getPosition());
        end
        return false;
    end,
    nil);

LookAroundGoal = makeGoal("LookAroundGoal",
    function(r)
        enterStand(r, VELOCIRAPTOR.LOOK_AROUND_TIME);
    end,
    updateTimer,
    leaveStand);

RoarGoal = makeGoal("RoarGoal",
    function(r)
        r.goalTimer = r.roarTime;
        r.hiddenTimer = 0;
        r.chase:stop();
        r.chase:setPaused(true);
        r.chase:faceTarget();
        if (true == r.animationBlender:hasAnimation(AnimationBlender.ANIM_ROAR)) then
            r.animationBlender:blend5(AnimationBlender.ANIM_ROAR, AnimationBlender.BLEND_WHILE_ANIMATING, VELOCIRAPTOR.STATE_BLEND_TIME, true);
        end
        playSound(r.roarSound);
    end,
    function(r, dt)
        -- Roars at the player: turns towards him.
        r.chase:faceTarget();
        return updateTimer(r, dt);
    end,
    leaveStand);

ChaseGoal = makeGoal("ChaseGoal",
    function(r)
        r.hiddenTimer = 0;
        r.chase:setPaused(false);
        r.chase:setChaseSpeed(VELOCIRAPTOR.CHASE_SPEED);
        setLocomotion(r, r.runClip);
        -- Always Track: the long way to wherever the player is, see the chase component.
        r.chase:setAlwaysTrack(true);
        r.chase:chaseTarget();
    end,
    function(r, dt)
        -- Hidden: ducking, out of sight and not right in front of it. Then it only knows where it saw him last.
        if (true == r.playerDucking and false == r.chase:canSeeTarget() and false == isPlayerNear(r, VELOCIRAPTOR.FIND_DISTANCE, VELOCIRAPTOR.FIND_DISTANCE)) then
            r.hiddenTimer = r.hiddenTimer + dt;
            if (r.hiddenTimer >= VELOCIRAPTOR.HIDE_TIME) then
                return true;
            end
        else
            r.hiddenTimer = 0;
        end

        -- Tells the player's script every frame while the player is within the attack reach. That script decides whether the attack
        -- may start (cooldown, i-frames, trade rule) and blends ANIM_ATTACK_1.
        if (false == r.chase:isJumping() and true == isPlayerNear(r, r.profile.attackReach, r.profile.attackReachVertical)) then
            r.chase:faceTarget();
            local eventData = {};
            eventData["enemyId"] = r.id;
            AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
        end
        return false;
    end,
    function(r)
        r.chase:setAlwaysTrack(false);
    end);

SearchGoal = makeGoal("SearchGoal",
    function(r)
        r.arrived = false;
        r.noPath = false;
        r.chase:setPaused(false);
        r.chase:setAlwaysTrack(false);
        r.chase:setChaseSpeed(VELOCIRAPTOR.SEARCH_SPEED);
        setLocomotion(r, r.runClip);

        local raptorPosition = r.raptor:getPosition();
        local goal = r.lastSeenPosition or raptorPosition;
        local towardsGoal = 1;
        if (goal.x < raptorPosition.x) then
            towardsGoal = -1;
        end
        -- It stops in front of the place, on its own side. Already that close, it sniffs right where it is.
        local stopX = goal.x - towardsGoal * VELOCIRAPTOR.SEARCH_STOP_SHORT;
        if ((stopX - raptorPosition.x) * towardsGoal <= 0) then
            r.chase:stop();
            r.arrived = true;
        else
            r.chase:moveTo(Vector3(stopX, goal.y, goal.z));
        end
    end,
    function(r, dt)
        return true == r.arrived or true == r.noPath;
    end,
    nil);

SniffGoal = makeGoal("SniffGoal",
    function(r)
        enterStand(r, VELOCIRAPTOR.SEARCH_TIME);
    end,
    updateTimer,
    leaveStand);

---------------------------------------------------------------------------------------------------
-- Main goal
---------------------------------------------------------------------------------------------------

FindLaxGoal = {};

FindLaxGoal["activate"] = function(gameObject, goalResult)
    local r = raptors[gameObject:getId()];
    if (nil ~= r and nil == r.currentGoal) then
        startGoal(r, IDLE_GOAL);
    end
end

-- Called every frame AFTER the running sub goal. goalResult is the status of that sub goal (COMPLETED also, if there is none).
FindLaxGoal["process"] = function(gameObject, dt, goalResult)
    local r = raptors[gameObject:getId()];
    if (nil == r) then
        do return end;
    end

    if (r.energyBarTimer > 0) then
        r.energyBarTimer = r.energyBarTimer - dt;
        if (r.energyBarTimer <= 0 and nil ~= r.energyBar) then
            r.energyBar:setActivated(false);
        end
    end

    if (true == r.isDead) then
        do return end;
    end

    -- Normally started in activate. Was the raptor not connected yet at that moment, it starts here.
    if (nil == r.currentGoal) then
        startGoal(r, IDLE_GOAL);
        do return end;
    end

    -- Speed of the player for the noise, from his way since the last frame.
    local playerPosition = player:getPosition();
    if (dt > 0) then
        r.playerSpeed = playerPosition:distance(r.lastPlayerPosition) / dt;
    end
    r.lastPlayerPosition = playerPosition;

    -- Ducking the player is half as high for the line of sight of the chase component: a block in between hides him.
    r.playerDucking = isPlayerDucking();
    r.chase:setTargetDucking(r.playerDucking);
    if (true == r.chase:canSeeTarget()) then
        r.lastSeenPosition = playerPosition;
    end

    updateAttackClip(r);

    -- The damage clip runs its full time, then it goes on.
    if (r.damageTimer > 0) then
        r.damageTimer = r.damageTimer - dt;
        if (r.damageTimer <= 0) then
            r.damageTimer = 0;
            r.chase:setPaused(false);
            endEnemyDamageAnimation(r.animationBlender, r.profile);
        end
        do return end;
    end

    -- Patrolling or searching it notices the player: roar, then hunt.
    if (nil == r.pendingGoal and true == isPlayerNoticed(r)) then
        if ("ProwlGoal" == r.currentGoal or "PatrolGoal" == r.currentGoal or "LookAroundGoal" == r.currentGoal) then
            r.roarTime = VELOCIRAPTOR.ROAR_TIME;
            requestGoal(r, "RoarGoal");
        elseif ("SearchGoal" == r.currentGoal or "SniffGoal" == r.currentGoal) then
            r.roarTime = VELOCIRAPTOR.REALERT_ROAR_TIME;
            requestGoal(r, "RoarGoal");
        end
    end

    -- The sub goal is done (or was interrupted): the next one.
    if (GoalResult.COMPLETED == goalResult:getStatus()) then
        local nextGoal = r.pendingGoal;
        r.pendingGoal = nil;
        if (nil == nextGoal) then
            nextGoal = NEXT_GOAL[r.currentGoal] or IDLE_GOAL;
        end
        startGoal(r, nextGoal);
    end
end

FindLaxGoal["terminate"] = function(gameObject, goalResult)
end

---------------------------------------------------------------------------------------------------
-- Connect / disconnect
---------------------------------------------------------------------------------------------------

Velociraptor["connect"] = function(gameObject)
    local raptor = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local id = raptor:getId();

    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    local playerController = player:getPlayerControllerJumpNRunComponent();
    if (nil ~= playerController) then
        playerBlender = playerController:getAnimationBlender();
    end

    local r = {};
    r.raptor = raptor;
    -- Event handlers and goals compare against this id, never against raptor:getId(): an event can still arrive after the game
    -- object was deleted.
    r.id = id;
    r.profile = getEnemyProfile(raptor:getTagName());
    local position = raptor:getPosition();
    r.home = Vector3(position.x, position.y, position.z);
    r.patrolSide = 1;
    r.lastPlayerPosition = player:getPosition();
    r.playerSpeed = 0;
    r.playerDucking = false;
    r.lastSeenPosition = nil;
    r.hiddenTimer = 0;
    r.goalTimer = 0;
    r.roarTime = VELOCIRAPTOR.ROAR_TIME;
    r.damageTimer = 0;
    r.energyBarTimer = 0;
    r.isDead = false;
    r.currentGoal = nil;
    r.pendingGoal = nil;
    r.abortGoal = false;
    r.arrived = false;
    r.noPath = false;
    r.attackIndex = 1;
    r.wasAttacking = false;
    r.damageIndex = 1;

    r.energyBar = raptor:getValueBarComponent();
    if (nil ~= r.energyBar) then
        setupEnemyEnergyBar(r.energyBar, r.profile);
    end

    r.roarSound = raptor:getSimpleSoundComponentFromName("Roar");
    r.deathSound = raptor:getSimpleSoundComponentFromName("Death");

    r.animationBlender = raptor:getAnimationComponentV2():getAnimationBlender();
    setupAnimations(r);

    r.chase = raptor:getAiNavChaseComponent2D();
    r.chase:setTargetId(player:getId());
    -- The goals decide when it hunts, not the component.
    r.chase:setAutoChase(false);
    r.chase:setAlwaysTrack(false);
    -- It stands still a bit inside its attack reach, so it bites the player instead of pushing him away.
    r.chase:setStopDistance(r.profile.attackReach * 0.8);
    r.chase:reactOnArrived(function()
        local current = raptors[id];
        if (nil ~= current) then
            current.arrived = true;
        end
    end);
    r.chase:reactOnNoPath(function()
        local current = raptors[id];
        if (nil ~= current) then
            current.noPath = true;
        end
    end);

    -- The goal component brings its own MovingBehavior. It must not steer: the chase component moves the body.
    r.aiGoalComponent = raptor:getAiLuaGoalComponent();
    local movingBehavior = r.aiGoalComponent:getMovingBehavior();
    if (nil ~= movingBehavior) then
        movingBehavior:setBehavior(BehaviorType.NONE);
    end

    if (nil == raptors[id]) then
        raptorCount = raptorCount + 1;
    end
    raptors[id] = r;

    -- Once for all raptors of the common script, else every event would arrive once per raptor. Removed and registered again, so that
    -- there is exactly one listener, also if a former simulation left one behind.
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    end
    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Velociraptor["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Velociraptor["onEnemyDead"]);
end

Velociraptor["disconnect"] = function()
    -- Called at simulation stop AND when a raptor is deleted while the simulation runs (killed). The killed ones are dropped, the last
    -- one also removes the listeners.
    local removedDead = false;
    for id, r in pairs(raptors) do
        if (true == r.isDead) then
            raptors[id] = nil;
            raptorCount = raptorCount - 1;
            removedDead = true;
        end
    end

    if (false == removedDead) then
        raptorCount = raptorCount - 1;
    end
    if (raptorCount <= 0) then
        if (nil ~= enemyHitListenerId) then
            AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
            AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        end
        enemyHitListenerId = nil;
        enemyDeadListenerId = nil;
        raptors = {};
        raptorCount = 0;
        player = nil;
        playerBlender = nil;
    end
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- A non lethal hit: it hunts at once, without the roar.
Velociraptor["onEnemyHit"] = function(eventData)
    local r = raptors[eventData["enemyId"]];
    if (nil == r or true == r.isDead) then
        do return end;
    end

    showEnergyBar(r, eventData["remainingEnergy"]);

    if ("ChaseGoal" ~= r.currentGoal) then
        requestGoal(r, "ChaseGoal");
    end

    -- The other damage clip next time. Only between two hits: changing the clip while it plays would cut it off.
    if (r.damageTimer <= 0 and #r.damageClips > 1) then
        r.damageIndex = r.damageIndex % #r.damageClips + 1;
        r.animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, r.damageClips[r.damageIndex]);
    end

    r.chase:setPaused(true);
    -- Restarted on every hit, so a second blow extends the reaction instead of cutting it off.
    r.damageTimer = startEnemyDamageAnimation(r.animationBlender, r.profile, r.raptor);
end

Velociraptor["onEnemyDead"] = function(eventData)
    local r = raptors[eventData["enemyId"]];
    if (nil == r or true == r.isDead) then
        do return end;
    end

    -- Only if the bar is up anyway (hit shortly before). Killed with one blow, the bar is not shown at all.
    if (r.energyBarTimer > 0) then
        showEnergyBar(r, 0);
    end

    r.isDead = true;
    r.chase:setActivated(false);
    r.aiGoalComponent:setActivated(false);

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    playSound(r.deathSound);

    local ragDollComponent = r.raptor:getPhysicsRagDollComponentV2();
    if (nil ~= ragDollComponent) then
        ragDollComponent:setState("Ragdolling");
        -- The heavy blow of the black belt throws further (see getKnockbackFactor in init.lua).
        local knockbackFactor = getKnockbackFactor(eventData);
        ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * r.profile.deathKnockbackHorizontal * knockbackFactor, r.profile.deathKnockbackUp * knockbackFactor, 0));
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(r.id, r.profile.deathDeleteDelay);
end
