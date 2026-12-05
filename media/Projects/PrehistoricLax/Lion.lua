module("Lion", package.seeall);
-- Scene: Level33

require("init");

---------------------------------------------------------------------------------------------------
-- Lion: hunts the player on the navmesh like the velociraptor (AiNavChaseComponent2D, OgreRecast), but it is much weaker (TagName "Lion",
-- see EnemyProfiles.Lion in init.lua). It does NOT know where the player is from the start: it waits at its place until it sees or hears
-- him. Then it has its full attention on him, like the raptor (Always Track): it runs straight to him and does not lose him anymore, until
-- he is far away (FORGET_DISTANCE). Its trick: a hit makes it run back to its place, lick its wounds and come again. It keeps coming back
-- until it is beaten.
-- The way, the jumps and the drops are done by the AiNavChaseComponent2D. WHAT it does is decided by goals of the AiLuaGoalComponent
-- (Root Goal Name: FindLaxGoal):
--
--   FindLaxGoal       The main goal, the composite. It always runs and picks the sub goal. It also runs what every frame needs (energy
--                     bar, damage clip, ducking).
--   HomeGoal          It stands at its place and looks around (a new gesture every HOME_LOOK_TIME). Seen, heard or within
--                     NOTICE_DISTANCE: RoarGoal.
--   RoarGoal          Roars at the player (ROAR_TIME). Then ChaseGoal.
--   ChaseGoal         Runs straight to the player (Always Track like the raptor, ducking does not help). In reach it kicks or rolls into
--                     him, one after the other (the player's script starts the attack, see EnemyNearPlayerEvent).
--                     Only when he is further away than FORGET_DISTANCE: ReturnHomeGoal. No way to the player or it does not get on:
--                     StuckGoal.
--   RetreatGoal       After a hit: it runs back to its place (RETREAT_SPEED), whatever the player does. Is it at its place already, it runs
--                     RETREAT_DISTANCE away from the player. Then RestGoal.
--                     A hit does not stun it (no damage clip, no pause): it only cries (Hurt). Is the player within its reach, it strikes
--                     back at once (counter, see COUNTER_WINDOW) and runs off after the strike, else it runs off at once.
--   RestGoal          Licks its wounds (Failure clip) for REST_TIME. Then it comes again: ChaseGoal with r.comeback.
--   StuckGoal         Stands and looks around for STUCK_RETRY_TIME. Then ChaseGoal again.
--   ReturnHomeGoal    It lost the player and walks back to its place. Then HomeGoal.
--
-- Killed, it falls as ragdoll.
--
-- Attention, how the goal machine of the engine works (ki/GoalComposite.h), see the same block in Velociraptor.lua:
--   - Only ONE sub goal is in the list at a time, the next goal is added when the current one is done.
--   - The 'activate' of a sub goal is never called. A sub goal starts on its first 'process', there its status is still INACTIVE.
--   - Lua can not clear the sub goals. An interrupt sets 'abort', the running sub goal completes on its next process, and FindLaxGoal adds
--     the waiting one.
--   - FAILED is never used: the composite sets a failed result back to INACTIVE, the goal would start again.
--
-- The script is common to all lions (Has Common Script): everything of one lion is in 'lions[id]', the goals get the game object.
--
-- Needs on the game object: AiNavChaseComponent2D (Target Id is set here), AiLuaGoalComponent (Root Goal Name FindLaxGoal),
-- AnimationComponentV2, PhysicsRagDollComponentV2 (Lion.rag), ValueBarComponent, Category "Enemy", TagName "Lion".
-- Optional SimpleSoundComponents named "Roar", "Hurt", "Death".
---------------------------------------------------------------------------------------------------

local LION =
{
    CHASE_SPEED = 5.5,           -- running speed while hunting (the raptor: 6)
    RETREAT_SPEED = 10.5,         -- running speed of the retreat after a hit
    RETREAT_DISTANCE = 6.0,      -- hit at its place: it runs this far away from the player
    REST_TIME = 3.5,             -- licks its wounds this long after the retreat, then it comes again
    COUNTER_WINDOW = 0.6,        -- after a hit with the player in reach: this long it tries to strike back, then it runs off anyway
    COUNTER_MAX_TIME = 1.6,      -- the counter (waiting for the strike plus the strike itself) never holds it longer than this
    RETURN_SPEED = 2.5,          -- walking speed on the way back to its place, when it lost the player
    NO_PATH_TIME = 0.8,          -- no way to the player this long: stuck
    STUCK_TIME = 2.0,            -- it moved less than STUCK_MOVE in this time and is not at the player: stuck
    STUCK_MOVE = 0.5,
    STUCK_RETRY_TIME = 3.0,      -- stuck: it stands this long, then it tries to hunt again
    HOME_REACHED = 0.8,          -- closer than this (x) to its place it is at home
    ROAR_TIME = 1.0,             -- roar, when it finds the player
    NOISE_DISTANCE = 6.0,        -- running or jumping closer than this (x) is heard, also behind its back
    NOISE_DISTANCE_Y = 3.0,      -- the same in y
    NOISE_SPEED = 3.5,           -- the player is noisy above this speed (m/s), standing and ducking are silent
    FIND_DISTANCE = 2.5,         -- closer than this it always finds the player
    NOTICE_DISTANCE_X = 32.0,    -- closer than this (x and y) it notices the player, also through walls: full attention like the raptor
    NOTICE_DISTANCE_Y = 22.0,
    FORGET_DISTANCE_X = 80.0,    -- further away than this (x or y) while it hunts: it gives up and walks home
    FORGET_DISTANCE_Y = 50.0,
    PERCEPTION_CHECK_TIME = 1.0, -- how often it looks whether the player has the amulet of perception (path line)
    HOME_LOOK_TIME = 3.0,        -- at home: a new look around gesture after this time
    STATE_BLEND_TIME = 0.25      -- blend time of the clips started here
};

-- Candidates for each clip, the first one the skeleton has is taken (with and without the "Lion_" prefix, see setupAnimations). An unknown
-- clip name lets Ogre throw on the first blend, so only existing ones are registered. Locomotion must be an *_In_Place clip.
local CLIPS =
{
    idle = { "Idle" },
    run = { "Run_In_Place", "Run_InPlace", "Run" },
    walk = { "Walk_In_Place", "Walk_InPlace", "Walk" },
    jumpStart = { "Jump_Up", "Jump" },
    fall = { "Fall" },
    land = { "Land" },
    roar = { "Talk", "Success" },
    rest = { "Failure", "Idle_2", "Idle" },
    idle2 = { "Idle_2" },
    success = { "Success" },
    kick = { "Kick" },
    roll = { "Roll_In_Place", "Roll_InPlace", "Roll" },
    damage = { "Damage" }
};

-- Everything of one lion, by game object id.
local lions = {};
local lionCount = 0;
local player = nil;
local playerBlender = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

Lion = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

-- The clips of the lion are called Lion_Run_In_Place etc. Both spellings are tried, the prefixed one first.
local function findClip(available, candidates)
    for i = 1, #candidates do
        if (true == available["Lion_" .. candidates[i]]) then
            return "Lion_" .. candidates[i];
        end
        if (true == available[candidates[i]]) then
            return candidates[i];
        end
    end
    return nil;
end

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
    -- Licking its wounds after the retreat.
    r.hasRest = nil ~= registerClip(r, available, AnimationBlender.ANIM_IDLE_4, CLIPS.rest);

    -- The looks around at home.
    local gestureIds = { AnimationBlender.ANIM_IDLE_2, AnimationBlender.ANIM_IDLE_3 };
    local gestureClips = { CLIPS.idle2, CLIPS.success };
    r.gestures = { AnimationBlender.ANIM_IDLE_1 };
    for i = 1, #gestureIds do
        if (nil ~= registerClip(r, available, gestureIds[i], gestureClips[i])) then
            r.gestures[#r.gestures + 1] = gestureIds[i];
        end
    end

    -- The player's script always blends ANIM_ATTACK_1, so the clip behind it changes after every attack (see updateAttackClip).
    r.attackClips = {};
    local attackCandidates = { CLIPS.kick, CLIPS.roll };
    for i = 1, #attackCandidates do
        local clipName = findClip(available, attackCandidates[i]);
        if (nil ~= clipName) then
            r.attackClips[#r.attackClips + 1] = clipName;
        end
    end
    if (#r.attackClips > 0) then
        r.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, r.attackClips[1]);
    end

    registerClip(r, available, AnimationBlender.ANIM_TAKE_DAMAGE, CLIPS.damage);
end

-- The chase component blends ANIM_RUN for every way it runs: walking home, running while hunting and on the retreat.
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
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    r.energyBar:setActivated(canSeeEnemyEnergy());
    r.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function isPlayerDucking()
    if (nil == playerBlender) then
        return false;
    end
    return true == playerBlender:isAnimationActive(AnimationBlender.ANIM_DUCK);
end

local function isPlayerNear(r, distanceX, distanceY)
    local delta = player:getPosition() - r.lion:getPosition();
    return math.abs(delta.x) <= distanceX and math.abs(delta.y) <= distanceY;
end

-- Running or jumping close by. Standing still and ducking make no noise.
local function isPlayerHeard(r)
    if (true == r.playerDucking) then
        return false;
    end
    return r.playerSpeed > LION.NOISE_SPEED and true == isPlayerNear(r, LION.NOISE_DISTANCE, LION.NOISE_DISTANCE_Y);
end

local function isPlayerNoticed(r)
    return true == isPlayerNear(r, LION.NOTICE_DISTANCE_X, LION.NOTICE_DISTANCE_Y) or true == r.chase:canSeeTarget() or true == isPlayerHeard(r)
        or true == isPlayerNear(r, LION.FIND_DISTANCE, LION.FIND_DISTANCE);
end

-- The roar (ANIM_ROAR, looping) belongs to lua: while it is active, the chase component never blends its own clips (see playAnimation in
-- AiNavChaseComponent2D.cpp). It was never blended out, so after the first roar the lion slid over the ground in the roar or idle pose
-- without its run clip. Here the idle is blended over it, after the cross fade the chase component takes over again.
local function endRoar(r)
    if (true == r.animationBlender:hasAnimation(AnimationBlender.ANIM_ROAR) and true == r.animationBlender:isAnimationActive(AnimationBlender.ANIM_ROAR)) then
        r.animationBlender:blend5(AnimationBlender.ANIM_IDLE_1, AnimationBlender.BLEND_WHILE_ANIMATING, LION.STATE_BLEND_TIME, true);
    end
end

-- With the amulet of perception the player sees the path every hunter takes towards him (like the raptor). Checked again and again, not
-- only at connect: the flag may come later (taken in the level, or the save loaded after the scene connected).
local function updatePerception(r, dt)
    r.perceptionTimer = r.perceptionTimer - dt;
    if (r.perceptionTimer > 0) then
        do return end;
    end
    r.perceptionTimer = LION.PERCEPTION_CHECK_TIME;
    r.chase:setDrawPath(true == isWorldFlagSet(ABILITY_PERCEPTION));
end

-- Kick and roll one after the other: the clip behind ANIM_ATTACK_1 changes as soon as an attack is over.
local function updateAttackClip(r)
    local attacking = true == r.animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1);
    if (true == r.wasAttacking and false == attacking and #r.attackClips > 1) then
        r.attackIndex = r.attackIndex % #r.attackClips + 1;
        r.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, r.attackClips[r.attackIndex]);
    end
    r.wasAttacking = attacking;
end

-- Ends the counter after a hit (see onEnemyHit), the chase component steers again.
local function endCounter(r)
    r.counterTimer = 0;
    r.counterTime = 0;
    r.counterStarted = false;
    r.chase:setPaused(false);
end

local function logLion(r, text)
    log("[Lion] " .. r.lion:getName() .. ": " .. text);
end

---------------------------------------------------------------------------------------------------
-- Goal handling (see the attention block at the top)
---------------------------------------------------------------------------------------------------

-- It waits at its place until it finds the player.
local IDLE_GOAL = "HomeGoal";

local NEXT_GOAL =
{
    RoarGoal = "ChaseGoal",
    ChaseGoal = "ReturnHomeGoal",
    StuckGoal = "ChaseGoal",
    ReturnHomeGoal = "HomeGoal",
    -- HomeGoal never completes on its own: only finding the player (RoarGoal) or a hit (RetreatGoal) ends it.
    HomeGoal = "HomeGoal",
    RetreatGoal = "RestGoal",
    RestGoal = "ChaseGoal"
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

-- A sub goal from three functions of one lion: enter(r) on the first process, update(r, dt) returns true when done, leave(r) optional.
local function makeGoal(goalName, enter, update, leave)
    local goal = {};

    -- Must exist for addSubGoal, the engine never calls it. The goal starts in process.
    goal["activate"] = function(gameObject, goalResult)
    end

    goal["process"] = function(gameObject, dt, goalResult)
        local r = lions[gameObject:getId()];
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

        -- The counter after a hit runs (see FindLaxGoal process), the goal waits.
        if (r.counterTimer > 0) then
            do return end;
        end

        if (true == update(r, dt)) then
            goalResult:setStatus(GoalResult.COMPLETED);
        end
    end

    goal["terminate"] = function(gameObject, goalResult)
        local r = lions[gameObject:getId()];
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

local function enterStand(r, duration, animationId)
    r.goalTimer = duration;
    r.chase:stop();
    -- Paused, the chase component neither moves nor blends its idle clip over the gesture.
    r.chase:setPaused(true);
    local clip = animationId or r.gestures[math.random(1, #r.gestures)];
    r.animationBlender:blend5(clip, AnimationBlender.BLEND_WHILE_ANIMATING, LION.STATE_BLEND_TIME, true);
end

local function updateTimer(r, dt)
    r.goalTimer = r.goalTimer - dt;
    return r.goalTimer <= 0;
end

local function leaveStand(r)
    r.chase:setPaused(false);
end

local function resetStuckCheck(r)
    local position = r.lion:getPosition();
    r.stuckCheckPosition = Vector3(position.x, position.y, position.z);
    r.stuckTimer = 0;
    r.noPathTimer = 0;
end

-- true, when it moved less than STUCK_MOVE within STUCK_TIME (checked every STUCK_TIME).
local function isStuck(r, dt)
    r.stuckTimer = r.stuckTimer + dt;
    if (r.stuckTimer < LION.STUCK_TIME) then
        return false;
    end
    local stuck = r.lion:getPosition():distance(r.stuckCheckPosition) < LION.STUCK_MOVE;
    resetStuckCheck(r);
    return stuck;
end

-- Runs or walks to the position. Returns false, when it is already there (x).
local function startMoveTo(r, position, speed, clipName)
    r.arrived = false;
    r.noPath = false;
    resetStuckCheck(r);
    r.chase:setPaused(false);
    r.chase:setAlwaysTrack(false);
    r.chase:setChaseSpeed(speed);
    setLocomotion(r, clipName);
    if (math.abs(position.x - r.lion:getPosition().x) <= LION.HOME_REACHED) then
        r.chase:stop();
        r.arrived = true;
        return false;
    end
    r.chase:moveTo(position);
    return true;
end

-- Walking or running to a position: done when arrived, no way or stuck.
local function updateMoveTo(r, dt)
    if (true == r.arrived or true == r.noPath) then
        return true;
    end
    if (true == r.chase:isJumping()) then
        resetStuckCheck(r);
        return false;
    end
    return true == isStuck(r, dt);
end

StuckGoal = makeGoal("StuckGoal",
    function(r)
        enterStand(r, LION.STUCK_RETRY_TIME, nil);
    end,
    updateTimer,
    leaveStand);

RoarGoal = makeGoal("RoarGoal",
    function(r)
        r.goalTimer = LION.ROAR_TIME;
        r.hiddenTimer = 0;
        r.chase:stop();
        r.chase:setPaused(true);
        r.chase:faceTarget();
        if (true == r.animationBlender:hasAnimation(AnimationBlender.ANIM_ROAR)) then
            r.animationBlender:blend5(AnimationBlender.ANIM_ROAR, AnimationBlender.BLEND_WHILE_ANIMATING, LION.STATE_BLEND_TIME, true);
        end
        playSound(r.roarSound);
    end,
    function(r, dt)
        r.chase:faceTarget();
        return updateTimer(r, dt);
    end,
    function(r)
        endRoar(r);
        leaveStand(r);
    end);

ChaseGoal = makeGoal("ChaseGoal",
    function(r)
        r.hiddenTimer = 0;
        r.noPath = false;
        r.lost = false;
        resetStuckCheck(r);
        r.chase:setPaused(false);
        r.chase:setChaseSpeed(LION.CHASE_SPEED);
        setLocomotion(r, r.runClip);
        -- Full attention like the raptor: it always knows where the player is and runs straight to him.
        r.chase:setAlwaysTrack(true);
        if (true == r.comeback) then
            r.comeback = false;
            logLion(r, "comes back");
        end
        endRoar(r);
        r.chase:chaseTarget();
    end,
    function(r, dt)
        -- Only far away it gives up.
        if (false == isPlayerNear(r, LION.FORGET_DISTANCE_X, LION.FORGET_DISTANCE_Y)) then
            logLion(r, "the player is far away, goes back to " .. toString(r.home));
            return true;
        end
        r.lost = false;

        local inReach = true == isPlayerNear(r, r.profile.attackReach, r.profile.attackReachVertical);

        -- Tells the player's script every frame while the player is within the attack reach. That script decides whether the attack
        -- may start (cooldown, i-frames, trade rule) and blends ANIM_ATTACK_1.
        if (false == r.chase:isJumping() and true == inReach) then
            r.chase:faceTarget();
            local eventData = {};
            eventData["enemyId"] = r.id;
            AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
        end

        if (true == r.chase:isJumping() or true == inReach or true == r.chase:isTargetInReach()) then
            resetStuckCheck(r);
            return false;
        end

        -- No way to the player (he stands where it can not get to).
        if (true == r.chase:hasPath()) then
            r.noPath = false;
            r.noPathTimer = 0;
        elseif (true == r.noPath) then
            r.noPathTimer = r.noPathTimer + dt;
            if (r.noPathTimer >= LION.NO_PATH_TIME) then
                logLion(r, "no way to the player, waits for " .. LION.STUCK_RETRY_TIME .. " s");
                r.pendingGoal = "StuckGoal";
                return true;
            end
        end

        if (true == isStuck(r, dt)) then
            logLion(r, "stuck at " .. toString(r.lion:getPosition()) .. ", waits for " .. LION.STUCK_RETRY_TIME .. " s");
            r.pendingGoal = "StuckGoal";
            return true;
        end
        return false;
    end,
    function(r)
        r.chase:setAlwaysTrack(false);
    end);

RetreatGoal = makeGoal("RetreatGoal",
    function(r)
        r.comeback = false;
        local position = r.lion:getPosition();
        local target = r.home;
        -- Hit at its place: away from the player instead.
        if (math.abs(r.home.x - position.x) <= LION.RETREAT_DISTANCE * 0.5) then
            local side = 1;
            if (player:getPosition().x > position.x) then
                side = -1;
            end
            target = Vector3(position.x + side * LION.RETREAT_DISTANCE, position.y, position.z);
        end
        logLion(r, "retreats to " .. toString(target));
        startMoveTo(r, target, LION.RETREAT_SPEED, r.runClip);
    end,
    updateMoveTo,
    nil);

RestGoal = makeGoal("RestGoal",
    function(r)
        local animationId = nil;
        if (true == r.hasRest) then
            animationId = AnimationBlender.ANIM_IDLE_4;
        end
        enterStand(r, LION.REST_TIME, animationId);
    end,
    function(r, dt)
        if (true == updateTimer(r, dt)) then
            -- Then it comes again, see ChaseGoal.
            r.comeback = true;
            playSound(r.roarSound);
            return true;
        end
        return false;
    end,
    leaveStand);

ReturnHomeGoal = makeGoal("ReturnHomeGoal",
    function(r)
        startMoveTo(r, r.home, LION.RETURN_SPEED, r.walkClip);
    end,
    updateMoveTo,
    nil);

HomeGoal = makeGoal("HomeGoal",
    function(r)
        enterStand(r, LION.HOME_LOOK_TIME, nil);
    end,
    function(r, dt)
        -- Looks around, every time another gesture. It waits here until it finds the player (see FindLaxGoal process).
        if (true == updateTimer(r, dt)) then
            enterStand(r, LION.HOME_LOOK_TIME, nil);
        end
        return false;
    end,
    leaveStand);

---------------------------------------------------------------------------------------------------
-- Main goal
---------------------------------------------------------------------------------------------------

FindLaxGoal = {};

FindLaxGoal["activate"] = function(gameObject, goalResult)
    local r = lions[gameObject:getId()];
    if (nil ~= r and nil == r.currentGoal) then
        startGoal(r, IDLE_GOAL);
    end
end

-- Called every frame AFTER the running sub goal. goalResult is the status of that sub goal (COMPLETED also, if there is none).
FindLaxGoal["process"] = function(gameObject, dt, goalResult)
    local r = lions[gameObject:getId()];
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

    updatePerception(r, dt);

    -- Normally started in activate. Was the lion not connected yet at that moment, it starts here.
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

    updateAttackClip(r);

    -- Counter after a hit (see onEnemyHit): it stands, strikes back once and runs off afterwards. Formerly the damage clip ran here and every
    -- further hit started it again: the lion stood stunned, never struck back and could not run off.
    if (r.counterTimer > 0) then
        r.counterTime = r.counterTime + dt;
        local attacking = true == r.animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1);
        if (true == attacking) then
            r.counterStarted = true;
        else
            r.counterTimer = r.counterTimer - dt;
        end
        -- The strike is over, nothing came in time, or it took too long: off it goes.
        if ((true == r.counterStarted and false == attacking) or (false == r.counterStarted and r.counterTimer <= 0) or r.counterTime >= LION.COUNTER_MAX_TIME) then
            endCounter(r);
            requestGoal(r, "RetreatGoal");
        elseif (false == r.counterStarted) then
            -- Asks the player's script for the strike every frame, as a counter (no trade rule, no cooldown), see EnemyNearPlayerEvent.
            r.chase:faceTarget();
            local eventData = {};
            eventData["enemyId"] = r.id;
            eventData["counter"] = true;
            AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
        end
        do return end;
    end

    -- On the way home or at home it finds the player: roar, then it hunts.
    if (nil == r.pendingGoal and ("ReturnHomeGoal" == r.currentGoal or "HomeGoal" == r.currentGoal) and true == isPlayerNoticed(r)) then
        requestGoal(r, "RoarGoal");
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

Lion["connect"] = function(gameObject)
    local lion = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local id = lion:getId();

    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    local playerController = player:getPlayerControllerJumpNRunComponent();
    if (nil ~= playerController) then
        playerBlender = playerController:getAnimationBlender();
    end

    local r = {};
    r.lion = lion;
    -- Event handlers and goals compare against this id, never against lion:getId(): an event can still arrive after the game object was
    -- deleted.
    r.id = id;
    r.profile = getEnemyProfile(lion:getTagName());
    local position = lion:getPosition();
    r.home = Vector3(position.x, position.y, position.z);
    r.lastPlayerPosition = player:getPosition();
    r.playerSpeed = 0;
    r.playerDucking = false;
    r.hiddenTimer = 0;
    r.goalTimer = 0;
    r.stuckTimer = 0;
    r.noPathTimer = 0;
    r.stuckCheckPosition = Vector3(position.x, position.y, position.z);
    r.counterTimer = 0;
    r.counterTime = 0;
    r.counterStarted = false;
    r.energyBarTimer = 0;
    r.isDead = false;
    r.currentGoal = nil;
    r.pendingGoal = nil;
    r.abortGoal = false;
    r.arrived = false;
    r.noPath = false;
    r.lost = false;
    r.comeback = false;
    r.comebackTimer = 0;
    r.attackIndex = 1;
    r.wasAttacking = false;

    r.energyBar = lion:getValueBarComponent();
    if (nil ~= r.energyBar) then
        setupEnemyEnergyBar(r.energyBar, r.profile);
    end

    r.roarSound = lion:getSimpleSoundComponentFromName("Roar");
    r.deathSound = lion:getSimpleSoundComponentFromName("Death");

    r.animationBlender = lion:getAnimationComponentV2():getAnimationBlender();
    setupAnimations(r);

    r.chase = lion:getAiNavChaseComponent2D();
    r.chase:setTargetId(player:getId());
    -- The goals decide when it hunts, not the component.
    r.chase:setAutoChase(false);
    r.chase:setAlwaysTrack(false);
    -- It stands still a bit inside its attack reach, so it kicks the player instead of pushing him away.
    r.chase:setStopDistance(r.profile.attackReach * 0.8);
    -- With the amulet of perception the player sees the path every hunter takes towards him (like the raptor), see updatePerception.
    r.perceptionTimer = 0;
    r.chase:setDrawPath(true == isWorldFlagSet(ABILITY_PERCEPTION));
    r.chase:reactOnArrived(function()
        local current = lions[id];
        if (nil ~= current) then
            current.arrived = true;
        end
    end);
    r.chase:reactOnNoPath(function()
        local current = lions[id];
        if (nil ~= current) then
            current.noPath = true;
        end
    end);
    r.chase:reactOnTargetLost(function()
        local current = lions[id];
        if (nil ~= current) then
            current.lost = true;
        end
    end);

    -- The goal component brings its own MovingBehavior. It must not steer: the chase component moves the body.
    r.aiGoalComponent = lion:getAiLuaGoalComponent();
    local movingBehavior = r.aiGoalComponent:getMovingBehavior();
    if (nil ~= movingBehavior) then
        movingBehavior:setBehavior(BehaviorType.NONE);
    end

    if (nil == lions[id]) then
        lionCount = lionCount + 1;
    end
    lions[id] = r;

    -- Once for all lions of the common script, else every event would arrive once per lion. Removed and registered again, so that there
    -- is exactly one listener, also if a former simulation left one behind.
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    end
    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Lion["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Lion["onEnemyDead"]);
end

Lion["disconnect"] = function()
    -- Called at simulation stop AND when a lion is deleted while the simulation runs (killed). The killed ones are dropped, the last one
    -- also removes the listeners.
    local removedDead = false;
    for id, r in pairs(lions) do
        if (true == r.isDead) then
            lions[id] = nil;
            lionCount = lionCount - 1;
            removedDead = true;
        end
    end

    if (false == removedDead) then
        lionCount = lionCount - 1;
    end
    if (lionCount <= 0) then
        if (nil ~= enemyHitListenerId) then
            AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
            AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        end
        enemyHitListenerId = nil;
        enemyDeadListenerId = nil;
        lions = {};
        lionCount = 0;
        player = nil;
        playerBlender = nil;
    end
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- A non lethal hit: no stun. It cries (Hurt), strikes back if the player is within its reach (counter, see FindLaxGoal process) and runs back
-- to its place (RetreatGoal). A hit on the retreat or during the counter only makes it cry.
-- Attention: formerly every hit started the damage clip with a paused chase (damageDuration), and the next hit started it again: the lion
-- stood stunned, did not strike back and could not run off (Lax 2026-12-01).
Lion["onEnemyHit"] = function(eventData)
    local r = lions[eventData["enemyId"]];
    if (nil == r or true == r.isDead) then
        do return end;
    end

    showEnergyBar(r, eventData["remainingEnergy"]);
    playEnemyHurtSound(r.lion);

    if (r.counterTimer > 0 or "RetreatGoal" == r.currentGoal or "RetreatGoal" == r.pendingGoal) then
        do return end;
    end

    local attacking = true == r.animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1);
    if (false == attacking and true == isPlayerNear(r, r.profile.attackReach, r.profile.attackReachVertical)) then
        -- It stands for the strike, the retreat follows in FindLaxGoal process.
        r.counterTimer = LION.COUNTER_WINDOW;
        r.counterTime = 0;
        r.counterStarted = false;
        r.chase:setPaused(true);
        logLion(r, "hit, strikes back");
    else
        requestGoal(r, "RetreatGoal");
    end
end

Lion["onEnemyDead"] = function(eventData)
    local r = lions[eventData["enemyId"]];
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

    local ragDollComponent = r.lion:getPhysicsRagDollComponentV2();
    if (nil ~= ragDollComponent) then
        ragDollComponent:setState("Ragdolling");
        -- The heavy blow of the black belt throws further (see getKnockbackFactor in init.lua).
        local knockbackFactor = getKnockbackFactor(eventData);
        ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * r.profile.deathKnockbackHorizontal * knockbackFactor, r.profile.deathKnockbackUp * knockbackFactor, 0));
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(r.id, r.profile.deathDeleteDelay);
end
