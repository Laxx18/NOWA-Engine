module("Brachiosaurus", package.seeall);
-- Scene: Level30
--
-- The brachiosaurus stands down in the water of the canyon, its neck so long that the head sticks out. Slow and sluggish, not hard:
-- watch it, keep away while it attacks, then jump up and hit its HEAD. Blows on the body (legs, belly, tail) are blocked
-- (headOnlyHeight in EnemyProfiles.Brachiosaurus, see WeaponStick.lua).
--
--   Sleep      stands at its place and idles, until the player comes within wakeDistanceX / wakeDistanceY.
--   Roar       once, when it notices the player.
--   Follow     walks slowly after the player, but never leaves its stretch of the basin (its start x +- rangeHalfWidth). Turning
--              around takes long (Turn_Left / Turn_Right), that is the chance to get behind it.
--   Telegraph  stands still and lowers its head a moment: the warning.
--   Attack     one of three, alternating 1, 2, 1, 3 (a pattern the player can learn):
--                Attack_1  rears up and stomps down with the front legs in front of it. The ground shakes: a player on the ground
--                          within BRACHIOSAURUS.stompDazeReachX is dazed for a moment (dazePlayer), jump!
--                Attack_2  turns around and sweeps the tail from below: only a player on the ground (or just above it) is hit. Jump!
--                Attack_3  turns around and kicks with the hind legs (absurd, but it hurts).
--              The blow lands at hitTime of the attack, when the player is in its zone (BRACHIOSAURUS.attacks in init.lua).
--   Recover    stands with lowered head after every attack: the window for the blow on the head.
--   HeadToss   anti-air (enemy balance 2026-12-07): after antiAirAfter blows on its head in one recover it tosses its head up (Roar clip). It
--              only hits a player in the air, so the third jump in a row is punished, landing and waiting is safe. The recover is over.
--   Dead       plays Die and is deleted after deathDeleteDelay. It drops out of the collision at once (the player got stuck on it).
--
-- It was boring, the player jumped up and hit its head three times without it ever attacking. Now:
--   - a blow OUTSIDE the recover window is answered at once (counter): a player in the air gets the head toss, one on the ground a short
--     warning (counterTelegraphTime) and the next attack. No flinch then.
--   - a player in the air in front of its head (headToss zone) while it follows gets the head toss too (airTossCooldown between two).
--   So the free blows are only in the recover after its own attack.
--
-- Body: PhysicsRagDollComponentV2 in the state "Animation" with Brachiosaurus.rag. The body itself is a box (trunk and
-- legs), neck, head and tail are kinematic capsules that FOLLOW the animation. Formerly a compound hull: its head box stayed up while the
-- head went down in an attack, the player hit it in the air above the head. Not "PartialRagdolling": that hands the bones to the physics.
--
-- Its blows come from this script (BossStrikeEvent -> onBossStrike in PrehistoricLax.lua, scriptedAttacksOnly in the profile), so
-- touching the body alone does not hurt.
-- All values come from BRACHIOSAURUS in init.lua, energy and damage from EnemyProfiles.Brachiosaurus.
-- Every brachiosaurus runs its own copy of this script (common script, own module per game object), like Sabertooth.lua.
-- The states are the states of the AiLuaComponent (enter / execute / exit), start state SleepState. MovingBehavior stays NONE.

require("init");

local STATE_SLEEP = "Sleep";
local STATE_ROAR = "Roar";
local STATE_FOLLOW = "Follow";
local STATE_TELEGRAPH = "Telegraph";
local STATE_ATTACK = "Attack";
local STATE_RECOVER = "Recover";
local STATE_HEAD_TOSS = "HeadToss";
local STATE_DEAD = "Dead";

-- Everything of this animal lives in this one table, the functions only see 'dino' and 'config' as upvalues (Lua 5.1: 60 per function).
local dino = {};
local config = nil;

Brachiosaurus = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function setSound(name, active)
    local sound = dino.gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

-- One-shot sounds: off and on again, so they restart. A sound that is not in the scene is simply skipped.
local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

local function setStepSound(active)
    if (dino.stepSoundOn == active) then
        return;
    end
    dino.stepSoundOn = active;
    setSound("Step", active);
end

-- Only clips that were found in the skeleton are blended (an unknown clip lets Ogre throw). Looping on purpose, as for every enemy:
-- the state timers end the phases, not the clips.
local function blend(animationId, blendTime, loop)
    if (nil == dino.animationBlender or true ~= dino.registeredClips[animationId]) then
        return;
    end
    if (dino.currentClip == animationId) then
        return;
    end
    dino.currentClip = animationId;
    dino.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.25, false ~= loop);
    dino.animationBlender:setAnimationSpeed(config.clipSpeeds[dino.clipNames[animationId]] or 1.0);
end

local function getPosition()
    return dino.physics:getPosition();
end

local function getFacingOrientation()
    local defaultDirection = dino.gameObject:getDefaultDirection();
    local from = Vector3(defaultDirection.x, 0, defaultDirection.z):normalisedCopy();
    return from:getRotationTo(Vector3(dino.facingDir, 0, 0), Vector3(0, 1, 0));
end

local function getFacingSign()
    local forward = dino.gameObject:getOrientation() * dino.gameObject:getDefaultDirection();
    if (forward.x >= 0) then
        return 1;
    end
    return -1;
end

-- Called EVERY frame, the omega is latched by the physics (see Mammoth.lua). A slow turn: it is a sluggish giant.
local function holdFacing()
    dino.physics:applyOmegaForceRotateTo(getFacingOrientation(), Vector3(0, 1, 0), config.turnStrength);
end

-- Horizontal velocity latched, the vertical one ALWAYS left to gravity and the ground. Before, the vertical latch was only freed while it
-- was falling (vy < -0.1): standing, the latch held vy at 0 and ate gravity (see Sabertooth.lua), so every small push upwards (water,
-- the contact with the floor or the mesa slopes) stayed, and it slowly climbed up to the surface of the water.
local function drive(velocityX)
    dino.physics:applyRequiredForceForVelocity(Vector3(velocityX, math.min(dino.physics:getVelocity().y, 0), 0));
    dino.physics:setVerticalLatchFree();
end

-- Player relative to the animal: 'front' > 0 is in front of it (along dino.facingDir), dy is the height of his feet above its feet.
local function playerRelative()
    local delta = dino.player:getPosition() - getPosition();
    return delta.x * dino.facingDir, delta.y, delta.x;
end

local function directionToPlayer()
    if (dino.player:getPosition().x < getPosition().x) then
        return -1;
    end
    return 1;
end

local function isPlayerNear(distanceX, distanceY)
    local front, dy, deltaX = playerRelative();
    return math.abs(deltaX) <= distanceX and math.abs(dy) <= distanceY;
end

local function clampToRange(x)
    return math.max(dino.minX, math.min(dino.maxX, x));
end

-- Damage to the player. The player's script decides whether it lands (i-frames, ragdoll, onlyGrounded).
local function strike(attack)
    local eventData = {};
    eventData["enemyId"] = dino.id;
    eventData["sourcePosition"] = getPosition();
    eventData["strengthFactor"] = attack.strength;
    eventData["knockbackHorizontal"] = attack.knockbackHorizontal;
    eventData["knockbackUp"] = attack.knockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

local function showEnergyBar(value)
    dino.energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    dino.energyBar:setActivated(canSeeEnemyEnergy());
    dino.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent (enter / execute / exit). The start state in the editor is SleepState.
-- While it twitches after a hit or is dead, 'execute' does nothing (isBusy).
---------------------------------------------------------------------------------------------------

local function changeState(state)
    dino.ai:changeState(state);
end

local function isPlayerAirborne()
    return nil ~= _G.isPlayerAirborne and true == _G.isPlayerAirborne();
end

-- The player is in the zone of the head toss (in front of its head, above its feet).
local function isPlayerInTossZone()
    local front, dy = playerRelative();
    local toss = config.headToss;
    return front >= toss.frontMin and front <= toss.frontMax and dy >= toss.minDy and dy <= toss.maxDy;
end

local function isBusy()
    return true == dino.isDead or dino.flinchTimer > 0;
end

local function beginState(name)
    dino.state = name;
    dino.stateTime = 0;
end

-- The turn clip while the body turns around (holdFacing rotates the physics body).
local function turnTo(direction)
    if (direction == dino.facingDir) then
        return;
    end
    if (direction < 0) then
        blend(AnimationBlender.ANIM_WALK_WEST, 0.2);
    else
        blend(AnimationBlender.ANIM_WALK_EAST, 0.2);
    end
    dino.facingDir = direction;
    dino.turnTimer = config.turnTime;
end

---------------------------------------------------------------------------------------------------
-- Sleep: idles at its place until the player comes close.

SleepState = {}

SleepState["enter"] = function(gameObject)
    beginState(STATE_SLEEP);
    blend(AnimationBlender.ANIM_IDLE_1, 0.3);
    dino.idleTimer = config.idleSwitchTime;
end

SleepState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    setStepSound(false);

    -- Now and then another idle clip, so it does not stand like a statue.
    dino.idleTimer = dino.idleTimer - dt;
    if (dino.idleTimer <= 0) then
        dino.idleTimer = config.idleSwitchTime;
        dino.idleIndex = dino.idleIndex % 3 + 1;
        local idles = { AnimationBlender.ANIM_IDLE_1, AnimationBlender.ANIM_IDLE_2, AnimationBlender.ANIM_IDLE_3 };
        blend(idles[dino.idleIndex], 0.4);
    end

    if (true == isPlayerNear(config.wakeDistanceX, config.wakeDistanceY)) then
        changeState(RoarState);
    end
end

---------------------------------------------------------------------------------------------------
-- Roar: notices the player once.

RoarState = {}

RoarState["enter"] = function(gameObject)
    beginState(STATE_ROAR);
    drive(0);
    setStepSound(false);
    dino.facingDir = directionToPlayer();
    blend(AnimationBlender.ANIM_ACTION_1, 0.3);
    playSound("Roar");
end

RoarState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    if (dino.stateTime >= config.roarTime) then
        changeState(FollowState);
    end
end

---------------------------------------------------------------------------------------------------
-- Follow: walks slowly after the player within its stretch of the basin, attacks when he is in front of it and close enough.

FollowState = {}

FollowState["enter"] = function(gameObject)
    beginState(STATE_FOLLOW);
    dino.currentClip = nil;
    blend(AnimationBlender.ANIM_IDLE_1, 0.3);
end

FollowState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    -- Too far away: back to sleep (idle).
    if (false == isPlayerNear(config.sleepDistanceX, config.sleepDistanceY)) then
        drive(0);
        setStepSound(false);
        changeState(SleepState);
        do return end;
    end

    -- Still turning around: stands and turns.
    if (dino.turnTimer > 0) then
        dino.turnTimer = dino.turnTimer - dt;
        drive(0);
        setStepSound(false);
        if (dino.turnTimer <= 0) then
            dino.currentClip = nil;
        end
        do return end;
    end

    local front, dy = playerRelative();

    -- The player is behind it: it turns around (slowly).
    if (front < -config.turnBehindDistance) then
        turnTo(directionToPlayer());
        do return end;
    end

    -- The player jumps at its head: it tosses the head up at him.
    if (dino.airTossCooldown <= 0 and true == isPlayerAirborne() and true == isPlayerInTossZone()) then
        drive(0);
        setStepSound(false);
        changeState(HeadTossState);
        do return end;
    end

    -- Close enough and the pause after the last attack is over: the warning.
    if (front <= config.attackDistance and dino.attackCooldown <= 0 and dy < config.attackMaxDy) then
        drive(0);
        setStepSound(false);
        changeState(TelegraphState);
        do return end;
    end

    -- Walks towards the player until followDistance in front of him, but never out of its stretch.
    local x = getPosition().x;
    local targetX = clampToRange(dino.player:getPosition().x - dino.facingDir * config.followDistance);
    if (math.abs(targetX - x) > 0.3) then
        local direction = 1;
        if (targetX < x) then
            direction = -1;
        end
        drive(direction * config.walkSpeed);
        blend(AnimationBlender.ANIM_WALK_NORTH, 0.3);
        setStepSound(true);
    else
        drive(0);
        blend(AnimationBlender.ANIM_IDLE_1, 0.3);
        setStepSound(false);
    end
end

FollowState["exit"] = function(gameObject)
    setStepSound(false);
end

---------------------------------------------------------------------------------------------------
-- Telegraph: stands still a moment, the warning before the attack.

TelegraphState = {}

TelegraphState["enter"] = function(gameObject)
    beginState(STATE_TELEGRAPH);
    drive(0);
    -- The plain idle: Idle_2 moves the tail, it looked like the attack and the blow came 1 to 2 seconds later.
    blend(AnimationBlender.ANIM_IDLE_1, 0.2);
end

TelegraphState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    -- A counter (see onEnemyHit) warns shorter.
    local telegraphTime = dino.telegraphTime or config.telegraphTime;
    if (dino.stateTime >= telegraphTime) then
        dino.telegraphTime = nil;
        changeState(AttackState);
    end
end

---------------------------------------------------------------------------------------------------
-- Attack: one of the three, alternating 1, 2, 1, 3. The blow lands once, at hitTime, if the player is in its zone.

AttackState = {}

AttackState["enter"] = function(gameObject)
    beginState(STATE_ATTACK);
    drive(0);
    dino.attackCounter = dino.attackCounter + 1;
    local order = config.attackOrder;
    dino.attack = config.attacks[order[(dino.attackCounter - 1) % #order + 1]];
    dino.hasStruck = false;
    dino.currentClip = nil;
    local attackClips = { AnimationBlender.ANIM_ATTACK_1, AnimationBlender.ANIM_ATTACK_2, AnimationBlender.ANIM_ATTACK_3 };
    dino.attackClipPlaying = (true == dino.registeredClips[attackClips[dino.attack.clip]]);
    if (false == dino.attackClipPlaying) then
        log("[Brachiosaurus] Attack " .. tostring(dino.attack.clip) .. " skipped: its clip is missing in the skeleton");
    end
    blend(attackClips[dino.attack.clip], 0.15);
    if (nil ~= dino.attack.sound) then
        playSound(dino.attack.sound);
    end
end

AttackState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);

    local attack = dino.attack;
    if (false == dino.hasStruck and dino.stateTime >= attack.hitTime) then
        dino.hasStruck = true;
        local front, dy = playerRelative();
        -- No blow without its clip: without the animation the player would be hit by an attack he never sees.
        if (true == dino.attackClipPlaying and front >= attack.frontMin and front <= attack.frontMax and dy >= attack.minDy and dy <= attack.maxDy) then
            strike(attack);
        end
        -- The stomp of the front legs shakes the ground.
        if (true == dino.attackClipPlaying and 1 == attack.clip and nil ~= _G.dazePlayer and nil ~= config.stompDazeTime) then
            local delta = dino.player:getPosition() - getPosition();
            if (math.abs(delta.x) <= config.stompDazeReachX and math.abs(delta.y) <= config.stompDazeMaxDy) then
                _G.dazePlayer(config.stompDazeTime);
            end
        end
    end

    if (dino.stateTime >= attack.time) then
        changeState(RecoverState);
    end
end

---------------------------------------------------------------------------------------------------
-- Recover: stands with lowered head after every attack. The window for the blow on the head.

RecoverState = {}

RecoverState["enter"] = function(gameObject)
    beginState(STATE_RECOVER);
    drive(0);
    dino.currentClip = nil;
    blend(AnimationBlender.ANIM_IDLE_3, 0.3);
    dino.attackCooldown = config.attackCooldown;
    -- The blows on its head in THIS recover, see HeadTossState.
    dino.recoverHits = 0;
    -- The head is down: every blow counts (see ENEMY_HEAD_OPEN in init.lua).
    ENEMY_HEAD_OPEN[dino.id] = true;
end

RecoverState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    if (dino.stateTime >= config.recoverTime) then
        changeState(FollowState);
    end
end

RecoverState["exit"] = function(gameObject)
    ENEMY_HEAD_OPEN[dino.id] = nil;
end

---------------------------------------------------------------------------------------------------
-- HeadToss: the anti-air. Tosses its head up (Roar clip) and hits a player in the air above / in front of its head (config.headToss).
-- The head is up, so no blow counts during it (ENEMY_HEAD_OPEN is cleared by the recover).

HeadTossState = {}

HeadTossState["enter"] = function(gameObject)
    beginState(STATE_HEAD_TOSS);
    drive(0);
    dino.hasStruck = false;
    dino.currentClip = nil;
    blend(AnimationBlender.ANIM_ACTION_1, 0.1);
    playSound("Roar");
end

HeadTossState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);

    local toss = config.headToss;
    if (false == dino.hasStruck and dino.stateTime >= toss.hitTime) then
        dino.hasStruck = true;
        local front, dy = playerRelative();
        -- Only a player in the air: who landed and waits is not hit. Without the player's script (no isPlayerAirborne) the zone alone.
        local airborne = nil == _G.isPlayerAirborne or true == _G.isPlayerAirborne();
        if (true == airborne and front >= toss.frontMin and front <= toss.frontMax and dy >= toss.minDy and dy <= toss.maxDy) then
            strike(toss);
        end
    end

    if (dino.stateTime >= toss.time) then
        dino.attackCooldown = config.attackCooldown;
        dino.airTossCooldown = config.airTossCooldown;
        changeState(FollowState);
    end
end

---------------------------------------------------------------------------------------------------
-- Dead: Die, then it is deleted (onEnemyDead).

DeadState = {}

DeadState["enter"] = function(gameObject)
    beginState(STATE_DEAD);
    setStepSound(false);
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

local function resetDino()
    dino = {};
    dino.state = STATE_SLEEP;
    dino.stateTime = 0;
    dino.facingDir = 1;
    dino.attackCounter = 0;
    dino.attackCooldown = 0;
    dino.airTossCooldown = 0;
    dino.telegraphTime = nil;
    dino.flinchTimer = 0;
    dino.turnTimer = 0;
    dino.idleTimer = 0;
    dino.idleIndex = 1;
    dino.energyBarTimer = 0;
    dino.hasStruck = false;
    dino.recoverHits = 0;
    dino.attackClipPlaying = false;
    dino.isDead = false;
    dino.stepSoundOn = false;
    dino.registeredClips = {};
    dino.clipNames = {};
    dino.currentClip = nil;
    dino.ai = nil;
end

-- The clips of Brachiosaurus.mesh. Run is not used: it is a sluggish giant.
-- Attention: AnimationBlender:hasAnimation(name) only knows clips that are already REGISTERED (it maps the name to an animation id), so
-- it was false for every clip, nothing was registered, blend() did nothing and only the Idle of the AnimationComponentV2 played: no walk,
-- and every attack was skipped as "clip missing". The clips of the skeleton come from getAllAvailableAnimationNames (like Lion.lua).
local function registerAnimations()
    dino.animationBlender = dino.gameObject:getAnimationComponentV2():getAnimationBlender();
    local available = {};
    local availableText = "";
    local clipNames = dino.animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
        availableText = availableText .. " " .. clipName;
    end
    local clips =
    {
        { AnimationBlender.ANIM_IDLE_1, "Idle" },
        { AnimationBlender.ANIM_IDLE_2, "Idle_2" },
        { AnimationBlender.ANIM_IDLE_3, "Idle_3" },
        { AnimationBlender.ANIM_WALK_NORTH, "Walk" },
        { AnimationBlender.ANIM_WALK_WEST, "Turn_Left" },
        { AnimationBlender.ANIM_WALK_EAST, "Turn_Right" },
        { AnimationBlender.ANIM_ATTACK_1, "Attack_1" },
        { AnimationBlender.ANIM_ATTACK_2, "Attack_2" },
        { AnimationBlender.ANIM_ATTACK_3, "Attack_3" },
        { AnimationBlender.ANIM_ACTION_1, "Roar" },
        { AnimationBlender.ANIM_TAKE_DAMAGE, "Damage_Light" },
        { AnimationBlender.ANIM_DEAD_1, "Die" }
    };
    for i = 1, #clips do
        if (true == available[clips[i][2]]) then
            dino.animationBlender:registerAnimation(clips[i][1], clips[i][2]);
            dino.registeredClips[clips[i][1]] = true;
            dino.clipNames[clips[i][1]] = clips[i][2];
        else
            log("[Brachiosaurus] Clip missing in the skeleton: " .. clips[i][2] .. " (available:" .. availableText .. ")");
        end
    end
end

Brachiosaurus["connect"] = function(gameObject)
    resetDino();
    config = BRACHIOSAURUS;

    dino.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    dino.id = dino.gameObject:getId();
    dino.profile = getEnemyProfile(dino.gameObject:getTagName());
    dino.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    dino.physics = dino.gameObject:getPhysicsActiveComponent();

    -- Its stretch of the basin: around where it stands in the editor.
    local startX = dino.gameObject:getPosition().x;
    dino.minX = startX - config.rangeHalfWidth;
    dino.maxX = startX + config.rangeHalfWidth;
    dino.facingDir = getFacingSign();

    dino.energyBar = dino.gameObject:getValueBarComponent();
    setupEnemyEnergyBar(dino.energyBar, dino.profile);

    registerAnimations();

    -- The AiLuaComponent only runs the states. Its MovingBehavior must stay NONE: the animal moves itself (drive).
    dino.ai = dino.gameObject:getAiLuaComponent();
    dino.ai:getMovingBehavior():setBehavior(BehaviorType.NONE);
    setSound("Step", false);

    dino.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Brachiosaurus["onEnemyHit"]);
    dino.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Brachiosaurus["onEnemyDead"]);
end

Brachiosaurus["disconnect"] = function()
    if (nil ~= dino.id) then
        ENEMY_HEAD_OPEN[dino.id] = nil;
    end
    -- Called at simulation stop AND when the animal is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(dino.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(dino.enemyDeadListenerId);
    if (nil ~= dino.gameObject) then
        setSound("Step", false);
    end
    resetDino();
    config = nil;
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

Brachiosaurus["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= dino.id or true == dino.isDead) then
        do return end;
    end

    -- A blow on the body (headOnlyHeight): only a dull sound, no twitch.
    if (true == eventData["blocked"]) then
        do return end;
    end

    if (nil ~= eventData["remainingEnergy"]) then
        showEnergyBar(eventData["remainingEnergy"]);
    end
    playSound("Hurt");

    -- Hit while it still sleeps: it wakes up at once.
    if (STATE_SLEEP == dino.state) then
        dino.facingDir = directionToPlayer();
        changeState(FollowState);
    end

    -- During an attack, the head toss or the warning it does not flinch (the attack would be cut off and the window comes anyway; a blow
    -- in the warning must not restart it, else quick blows would hold it off forever).
    if (STATE_ATTACK == dino.state or STATE_HEAD_TOSS == dino.state or STATE_TELEGRAPH == dino.state) then
        do return end;
    end

    -- A blow outside the recover window is answered at once, if the player is in front of it (behind it, it flinches and
    -- turns as before). In the air: the head toss. On the ground: a short warning, then its next attack.
    if (STATE_RECOVER ~= dino.state) then
        local front = playerRelative();
        if (front >= -config.turnBehindDistance) then
            dino.flinchTimer = 0;
            dino.turnTimer = 0;
            if (true == isPlayerAirborne() and true == isPlayerInTossZone()) then
                changeState(HeadTossState);
            else
                dino.telegraphTime = config.counterTelegraphTime;
                changeState(TelegraphState);
            end
            do return end;
        end
    end

    -- Anti-air: the antiAirAfter-th blow on its head in this recover, it tosses its head instead of flinching.
    if (STATE_RECOVER == dino.state) then
        dino.recoverHits = dino.recoverHits + 1;
        if (dino.recoverHits >= config.antiAirAfter) then
            dino.flinchTimer = 0;
            changeState(HeadTossState);
            do return end;
        end
    end

    dino.flinchTimer = config.flinchTime;
    dino.currentClip = nil;
    blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
end

Brachiosaurus["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= dino.id or true == dino.isDead) then
        do return end;
    end

    dino.isDead = true;
    ENEMY_HEAD_OPEN[dino.id] = nil;
    changeState(DeadState);
    showEnergyBar(0);
    setStepSound(false);
    playSound("Death");

    -- The Die clip, once, not looping: it lies there until it is deleted. No ragdoll throw (Brachiosaurus.rag has only neck, head and
    -- tail, no joints). From now on nothing drives the body (no drive()).
    dino.currentClip = nil;
    blend(AnimationBlender.ANIM_DEAD_1, 0.15, false);

    -- The player got stuck on the big hull of the dying body. Out of the collision at once: the capsules of neck, head and
    -- tail go (state "Inactive" = only the body), then no gravity and no motion (else it falls through the ground while it dies) and not
    -- collidable.
    local ragDollComponent = dino.gameObject:getPhysicsRagDollComponentV2();
    if (nil ~= ragDollComponent) then
        ragDollComponent:setState("Inactive");
    end
    if (nil ~= dino.physics) then
        dino.physics:setGravity(Vector3(0, 0, 0));
        dino.physics:applyRequiredForceForVelocity(Vector3(0, 0, 0));
        dino.physics:setCollidable(false);
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(dino.id, dino.profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame: what all states share. The state itself runs in its 'execute' (AiLuaComponent).
---------------------------------------------------------------------------------------------------
Brachiosaurus["update"] = function(dt)
    if (nil == dino.gameObject) then
        do return end;
    end

    if (dino.energyBarTimer > 0) then
        dino.energyBarTimer = dino.energyBarTimer - dt;
        if (dino.energyBarTimer <= 0) then
            dino.energyBar:setActivated(false);
        end
    end

    if (true == dino.isDead) then
        do return end;
    end

    dino.stateTime = dino.stateTime + dt;
    if (dino.attackCooldown > 0) then
        dino.attackCooldown = dino.attackCooldown - dt;
    end
    if (dino.airTossCooldown > 0) then
        dino.airTossCooldown = dino.airTossCooldown - dt;
    end

    -- The twitch of a landed hit: the state waits.
    if (dino.flinchTimer > 0) then
        dino.flinchTimer = dino.flinchTimer - dt;
        drive(0);
        if (dino.flinchTimer <= 0) then
            dino.flinchTimer = 0;
            dino.currentClip = nil;
        end
    end

    holdFacing();
end
