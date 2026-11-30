module("Sabertooth", package.seeall);
-- Scene: Level28
--
-- Third end boss: TWO sabertooth cats that hunt as a pack (TagName "Sabertooth" and "Sabertooth2", both isBoss, so every cat has its
-- own boss flag). They never get tired and never stand dizzy like the mammoth. They come from both sides and they jump: the player has to
-- keep moving, dodge and hit them again and again, mostly in the short moment after a landing.
--
--   Wait       stands at its place, until the boss area trigger sends the BossFightStartEvent.
--   Roar       growls once, the fight starts. Again when the partner has died: the survivor is enraged (faster, shorter pauses).
--   Stalk      runs to its side of the player and keeps a few metres away (standoffDistance). The two cats keep the player between them:
--              is the partner on the same side and closer to the player, this cat leaps over the player to the other side (Flank).
--              From its place it attacks, but only one cat at a time (the pack gives the turn, see attackGap): the attacks come
--              alternately from left and right.
--   Crouch     ducks low and wiggles its rump: the warning for the pounce.
--   Pounce     a leap in a high arc to where the player WILL be (his speed times the flight time). Touching it in the air hurts.
--              Dodge: run under it or away. After the landing it needs a moment (Recover): the time to hit it.
--   Telegraph  lowers its head and scratches the ground: the warning for the lunge.
--   Lunge      a flat, very fast dash along the ground through the player. Only jumping over it helps.
--   Flank      a high leap over the player to the other side (also hurts, if the player jumps into it).
--   Swipe      the player is right in front of it: a blow with the right paw (Attack_1) or a bite (Attack_2), in turn.
--   Frenzy     every frenzyEvery-th close attack: it rears up on its hind legs and strikes left and right in turn (Attack_3), several
--              blows (frenzyHitTimes). Get out of its reach or behind it.
--   Backoff    took hitsBeforeBackoff blows: jumps back, away from the player. No juggling it in the corner.
--   ShakeOff   the player stands on its back: it jumps up and throws him off.
--
-- The cats are hit normally (no armor). Their blows come from this script (BossStrikeEvent -> onBossStrike in PrehistoricLax.lua,
-- scriptedAttacksOnly in the profile), so touching the body alone does not hurt.
-- When the last cat dies, the gates go up (Category BossAreaDoor, like the mammoth in Level11): the way to the pedestal with the red key.
--
-- All values come from SABERTOOTH in init.lua, energy and damage from EnemyProfiles.Sabertooth.
-- Every cat runs its own copy of this script (common script, own module per game object). What the two of them share lives in the
-- global SABERTOOTH_PACK (init.lua).
-- The states above are the states of the AiLuaComponent (enter / execute / exit, like Pterodactyl.lua), start state WaitState.
-- Clips: registered in registerAnimations (like Pterodactyl.lua), SABERTOOTH.clipSpeeds the playback speed per id.
-- Sabertooth_Run is not seamless (it jumps back at the end of the loop): running is Sabertooth_Walk played faster.
-- On death it goes limp (PhysicsRagDollComponentV2, Sabertooth.rag).

require("init");

local STATE_WAIT = "Wait";
local STATE_ROAR = "Roar";
local STATE_STALK = "Stalk";
local STATE_CROUCH = "Crouch";
local STATE_POUNCE = "Pounce";
local STATE_RECOVER = "Recover";
local STATE_TELEGRAPH = "Telegraph";
local STATE_LUNGE = "Lunge";
local STATE_SKID = "Skid";
local STATE_FLANK = "Flank";
local STATE_SWIPE = "Swipe";
local STATE_FRENZY = "Frenzy";
local STATE_BACKOFF = "Backoff";
local STATE_SHAKEOFF = "ShakeOff";
local STATE_DEAD = "Dead";

-- Everything of this cat lives in this one table, the functions only see 'cat' and 'config' as upvalues (Lua 5.1: 60 per function).
local cat = {};
local config = nil;

Sabertooth = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function byDifficulty(value)
    if ("table" ~= type(value)) then
        return value;
    end
    return value[getDifficulty()] or value[DIFFICULTY_NORMAL];
end

-- The survivor is faster.
local function speedFactor()
    if (true == cat.isRaging) then
        return config.rageSpeedFactor;
    end
    return 1.0;
end

local function pauseFactor()
    if (true == cat.isRaging) then
        return config.ragePauseFactor;
    end
    return 1.0;
end

local function setSound(name, active)
    local sound = cat.gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

-- One-shot sounds: off and on again, so they restart. A sound that is not in the scene yet is simply skipped.
local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

local function setLoopSound(name)
    if (cat.loopSound == name) then
        return;
    end
    if (nil ~= cat.loopSound) then
        setSound(cat.loopSound, false);
    end
    cat.loopSound = name;
    if (nil ~= name) then
        setSound(name, true);
    end
end

-- Only clips that were found in the skeleton are blended (an unknown clip lets Ogre throw). Looping on purpose, as for every enemy:
-- the state timers end the phases, not the clips.
local function blend(animationId, blendTime)
    if (nil == cat.animationBlender or true ~= cat.registeredClips[animationId]) then
        return;
    end
    if (cat.currentClip == animationId) then
        return;
    end
    cat.currentClip = animationId;
    cat.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.15, true);
    -- Walk and run share one clip, only the speed differs.
    cat.animationBlender:setAnimationSpeed(cat.clipSpeeds[animationId] or 1.0);
end

local function shakeCamera(strength)
    if (nil ~= cat.camera) then
        cat.camera:addShake(strength);
    end
end

local function getPosition()
    return cat.physics:getPosition();
end

-- Its look along x (yaw), then leaned around z by cat.tiltAngle (the hill under it or its flight arc, see updateTilt).
local function getFacingOrientation()
    local defaultDirection = cat.gameObject:getDefaultDirection();
    local from = Vector3(defaultDirection.x, 0, defaultDirection.z):normalisedCopy();
    local yaw = from:getRotationTo(Vector3(cat.facingDir, 0, 0), Vector3(0, 1, 0));
    return Quaternion(Radian(cat.tiltAngle), Vector3(0, 0, 1)) * yaw;
end

local function clampAngle(angle, maxDegrees)
    local maxAngle = math.rad(maxDegrees);
    return math.max(-maxAngle, math.min(maxAngle, angle));
end

-- The angle of the ground under it around z (radians, > 0: the ground rises towards +x), nil when a paw has no ground under it.
local function measureGroundAngle()
    local d = cat.halfLength * config.slopeRayFactor;
    local front = cat.physics:getContactBelow2(0, Vector3(d, config.slopeRayUp, 0), false, config.slopeRayCategories, false);
    local back = cat.physics:getContactBelow2(1, Vector3(-d, config.slopeRayUp, 0), false, config.slopeRayCategories, false);
    local frontHeight = front:getHeight();
    local backHeight = back:getHeight();
    local maxHeight = config.slopeRayUp + config.slopeGroundGap;
    if (frontHeight > maxHeight or backHeight > maxHeight) then
        return nil;
    end
    return math.atan2(backHeight - frontHeight, 2 * d);
end

-- Formerly yaw only and the up vector joint (ConstraintDirection 0 1 0) held it level: on the hill of Level28 it stood straight, the front
-- paws in the air. Now on the ground it leans with the hill under it, in the air with its arc (nose up while rising, down while falling).
-- Only the target of holdFacing changes (angular velocity latch), never setOrientation.
local function updateTilt(dt)
    local targetAngle = nil;
    if (true == cat.hasLanded) then
        targetAngle = measureGroundAngle();
        if (nil ~= targetAngle) then
            targetAngle = clampAngle(targetAngle, config.maxSlopeTilt);
        end
    end
    if (nil == targetAngle) then
        local velocity = cat.physics:getVelocity();
        targetAngle = cat.facingDir * math.atan2(velocity.y, math.max(math.abs(velocity.x), 2.0)) * config.airPitchFactor;
        targetAngle = clampAngle(targetAngle, config.maxAirPitch);
    end
    cat.tiltAngle = cat.tiltAngle + (targetAngle - cat.tiltAngle) * math.min(1.0, dt * config.tiltFollow);
end

local function getFacingSign()
    local forward = cat.gameObject:getOrientation() * cat.gameObject:getDefaultDirection();
    if (forward.x >= 0) then
        return 1;
    end
    return -1;
end

-- Called EVERY frame, the omega is latched by the physics (see Mammoth.lua). All three axes: yaw (its look), z (the lean) and x (no roll
-- towards the camera, which the up vector joint held before, see connect).
local function holdFacing()
    cat.physics:applyOmegaForceRotateTo(getFacingOrientation(), Vector3(1, 1, 1), config.turnStrength);
end

-- On the ground: the horizontal velocity is latched, the vertical one is left to gravity and to the ground. Upwards only as much as a
-- slope can give (the hill of Level28): the old 'never upwards' (as in Mammoth.lua) latched 0 every substep, so the cat ground
-- against the slope and crawled up the hill.
local function drive(velocityX)
    local maxUp = math.abs(velocityX) * config.slopeClimbFactor;
    cat.physics:applyRequiredForceForVelocity(Vector3(velocityX, math.min(cat.physics:getVelocity().y, maxUp), 0));
    if (cat.physics:getVelocity().y < -0.1) then
        cat.physics:setVerticalLatchFree();
    end
end

-- In the air: the latch holds the sideways speed of the jump and the vertical speed of the throw parabola at this moment. So even
-- substeps without a free vertical latch follow the arc instead of pulling the cat back to the ground speed.
local function airDrive()
    local expectedVelocityY = cat.jumpVelocityY - cat.gravity * cat.airTime;
    cat.physics:applyRequiredForceForVelocity(Vector3(cat.jumpVelocityX, expectedVelocityY, 0));
    cat.physics:setVerticalLatchFree();
end

-- ONE impulse (like the frog), then airDrive every frame until the landing.
local function jump(velocityX, velocityY)
    cat.jumpVelocityX = velocityX;
    cat.jumpVelocityY = velocityY;
    cat.airTime = 0;
    cat.hasLanded = false;
    cat.hasImpacted = false;
    cat.physics:applyRequiredForceForJumpVelocity(Vector3(velocityX, velocityY, 0));
    -- The latched ground velocity would pull the body back down in the next substep: the same velocity as target.
    cat.physics:applyRequiredForceForVelocity(Vector3(velocityX, velocityY, 0));
    cat.physics:setVerticalLatchFree();
    if (velocityX > 0.5) then
        cat.facingDir = 1;
    elseif (velocityX < -0.5) then
        cat.facingDir = -1;
    end
    blend(AnimationBlender.ANIM_JUMP_START, 0.08);
    setLoopSound(nil);
    playSound("Jump");
end

-- Landed: the body falls no more although the arc says it should (the ground holds it). No fixed ground height any more: on the hill
-- of Level28 the cat takes off and lands at any height.
local function updateAir(dt)
    cat.airTime = cat.airTime + dt;
    local expectedVelocityY = cat.jumpVelocityY - cat.gravity * cat.airTime;
    local velocityY = cat.physics:getVelocity().y;

    if (expectedVelocityY < -1.0 and cat.airTime > 0.25) then
        blend(AnimationBlender.ANIM_FALL, 0.15);
    end

    if (cat.airTime > 0.12 and expectedVelocityY < 0) then
        local blockedFromBelow = velocityY - expectedVelocityY > config.landVelocityDelta;
        if (true == blockedFromBelow or cat.airTime > config.maxAirTime) then
            cat.hasLanded = true;
            drive(0);
            blend(AnimationBlender.ANIM_JUMP_END, 0.08);
            playSound("Land");
            return true;
        end
    end

    airDrive();
    return false;
end

-- Not in a jump and not falling. The vertical speed alone (|vy| < 0.6) is not enough: running on the hill it is never 0, so the cat
-- on the slope never attacked.
local function isGrounded()
    return true == cat.hasLanded and cat.physics:getVelocity().y > -config.groundedFallSpeed;
end

local function getPlayerVelocityX()
    if (nil == cat.playerPhysics) then
        return 0;
    end
    return cat.playerPhysics:getVelocity().x;
end

-- Player relative to the cat: 'front' > 0 is in front of it (along cat.facingDir), dy is the height of his feet above the cat's feet.
local function playerRelative()
    local delta = cat.player:getPosition() - getPosition();
    return delta.x * cat.facingDir, delta.y, delta.x;
end

-- -1: the player is left of the cat, 1: right.
local function directionToPlayer()
    if (cat.player:getPosition().x < getPosition().x) then
        return -1;
    end
    return 1;
end

local function isPlayerOnBack()
    local front, dy = playerRelative();
    return dy > cat.height * 0.6 and dy < cat.height + 0.8 and math.abs(front) < cat.halfLength;
end

-- Overlaps the player: his body is about playerHeight tall above his feet, the cat cat.height above its feet.
-- Only from its middle forward (front >= -behindTouchReach): formerly both sides counted (|deltaX|), so running into its tail cost energy.
local function isTouchingPlayer(extraReach, maxDy)
    local front, dy = playerRelative();
    return front >= -config.behindTouchReach and front <= cat.halfLength + extraReach and dy > -config.playerHeight and dy < (maxDy or cat.height);
end

local function clampToArena(x)
    return math.max(config.minX + cat.halfLength, math.min(config.maxX - cat.halfLength, x));
end

-- Damage to the player. The player's script decides whether it lands (i-frames, ragdoll, onlyGrounded).
local function strike(strengthFactor, knockbackHorizontal, knockbackUp)
    local eventData = {};
    eventData["enemyId"] = cat.id;
    eventData["sourcePosition"] = getPosition();
    eventData["strengthFactor"] = strengthFactor;
    eventData["knockbackHorizontal"] = knockbackHorizontal;
    eventData["knockbackUp"] = knockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

local function showEnergyBar(value)
    cat.energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    cat.energyBar:setActivated(canSeeEnemyEnergy());
end

---------------------------------------------------------------------------------------------------
-- The pack (SABERTOOTH_PACK in init.lua): which cats live, where they are, whose turn the next attack is.
---------------------------------------------------------------------------------------------------

local function getPack()
    if (nil == SABERTOOTH_PACK.members) then
        SABERTOOTH_PACK.members = {};
    end
    return SABERTOOTH_PACK;
end

local function getMember()
    return getPack().members[cat.key];
end

local function getAliveCount()
    local count = 0;
    for key, member in pairs(getPack().members) do
        if (true == member.alive) then
            count = count + 1;
        end
    end
    return count;
end

local function getPartner()
    for key, member in pairs(getPack().members) do
        if (key ~= cat.key and true == member.alive) then
            return member;
        end
    end
    return nil;
end

-- The attack pause of the pack is counted down by ONE cat only (the living one with the smallest key), else it ran twice as fast.
local function isPackLeader()
    local leaderKey = nil;
    for key, member in pairs(getPack().members) do
        if (true == member.alive and (nil == leaderKey or key < leaderKey)) then
            leaderKey = key;
        end
    end
    return leaderKey == cat.key;
end

local function isAttackTurnFree()
    return getPack().attackLock <= 0;
end

-- Takes the turn: the partner waits attackGap seconds before its own attack.
local function claimAttackTurn()
    getPack().attackLock = byDifficulty(config.attackGap) * pauseFactor();
end

local function updateMember()
    local member = getMember();
    if (nil == member) then
        return;
    end
    local x = getPosition().x;
    member.x = x;
    member.side = 1;
    if (x < cat.player:getPosition().x) then
        member.side = -1;
    end
    member.distance = math.abs(x - cat.player:getPosition().x);
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent (enter / execute / exit). The start state in the editor is WaitState.
--
-- The AiLuaComponent calls 'execute' every frame. Everything all states share runs in Sabertooth["update"]: the pack, the
-- cooldowns, the rage roar, the twitch of a landed hit and the throw off the back. While the cat twitches (flinchTimer), waits for the
-- fight or is dead, 'execute' does nothing (isBusy), so the state simply waits.
-- cat.state holds the name of the current state for the checks that are about several states (AIR_STATES, onEnemyHit).
---------------------------------------------------------------------------------------------------

local function changeState(state)
    cat.ai:changeState(state);
end

local function isBusy()
    return true == cat.isDead or false == cat.isFightRunning or cat.flinchTimer > 0;
end

-- Sets the name and starts the time of the state. Called at the top of every enter.
local function beginState(name)
    cat.state = name;
    cat.stateTime = 0;
end

-- States in the air: no flinch, no facing change, no throw off the back.
local AIR_STATES = { [STATE_POUNCE] = true, [STATE_FLANK] = true, [STATE_BACKOFF] = true, [STATE_SHAKEOFF] = true };

-- delay: the second cat waits until the first one has roared (one after the other at the start of the fight).
-- isRage: the partner has died, the survivor gets faster.
local function startRoar(isRage, delay)
    cat.nextRoarRage = isRage;
    cat.nextRoarDelay = delay or 0;
    changeState(RoarState);
end

local function startRecover(recoverTime)
    cat.recoverTime = recoverTime;
    changeState(RecoverState);
end

-- Close up: the paw and the bite in turn, every frenzyEvery-th time the frenzy on the hind legs.
local function startCloseAttack()
    cat.closeAttackCounter = cat.closeAttackCounter + 1;
    if (0 == cat.closeAttackCounter % config.frenzyEvery) then
        changeState(FrenzyState);
    else
        changeState(SwipeState);
    end
end

-- The next attack from its place. Alternating and not random, so the player can learn the pattern. A player in the air is not
-- hit by the flat lunge, so then the pounce comes.
local function chooseAttack()
    cat.attackCounter = cat.attackCounter + 1;
    local front, dy = playerRelative();
    if (dy > 1.0 or cat.attackCounter % 2 == 1) then
        changeState(CrouchState);
    else
        changeState(TelegraphState);
    end
end

---------------------------------------------------------------------------------------------------
-- Wait: stands at its place, until the boss area trigger sends the BossFightStartEvent (onBossFightStart).

WaitState = {}

WaitState["enter"] = function(gameObject)
    beginState(STATE_WAIT);
    blend(AnimationBlender.ANIM_IDLE_1, 0.2);
end

---------------------------------------------------------------------------------------------------
-- Roar: growls once (at the start of the fight, or enraged when the partner died), then it stalks.

RoarState = {}

RoarState["enter"] = function(gameObject)
    beginState(STATE_ROAR);
    cat.roarDelay = cat.nextRoarDelay or 0;
    cat.hasRoared = false;
    drive(0);
    setLoopSound(nil);
    blend(AnimationBlender.ANIM_IDLE_1, 0.2);
    if (true == cat.nextRoarRage) then
        cat.isRaging = true;
        cat.roarTime = config.rageRoarTime;
    else
        cat.roarTime = config.roarTime;
    end
end

RoarState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    if (false == cat.hasRoared and cat.stateTime >= cat.roarDelay) then
        cat.hasRoared = true;
        blend(AnimationBlender.ANIM_ACTION_1, 0.2);
        playSound("Roar");
        shakeCamera(config.roarShake);
    end
    if (cat.stateTime >= cat.roarDelay + cat.roarTime) then
        changeState(StalkState);
    end
end

---------------------------------------------------------------------------------------------------
-- Stalk: runs to its side of the player, keeps standoffDistance, leaps over him (Flank) or attacks when it is its turn.

StalkState = {}

StalkState["enter"] = function(gameObject)
    beginState(STATE_STALK);
end

StalkState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    local playerX = cat.player:getPosition().x;
    local x = getPosition().x;
    local front, dy = playerRelative();
    local member = getMember();
    local side = member.side;
    local partner = getPartner();

    cat.facingDir = directionToPlayer();

    -- Right in front of it: claws.
    if (cat.swipeCooldown <= 0 and front > -0.2 and front <= cat.halfLength + config.paw.reach and dy > -0.8 and dy < config.swipeHeight) then
        startCloseAttack();
        do return end;
    end

    -- Both on the same side: the one further away leaps over the player, so they come from two directions.
    local isOuter = nil ~= partner and partner.side == side and member.distance > partner.distance + 0.5;
    -- Not at once: the player who runs past them would make them leapfrog all the time.
    if (true == isOuter) then
        cat.outerTime = cat.outerTime + dt;
    else
        cat.outerTime = 0;
    end
    local otherSideFree = clampToArena(playerX - side * config.flankDistance) * side < playerX * side;
    if (true == isOuter and cat.outerTime >= config.flankDelay and cat.flankCooldown <= 0 and true == otherSideFree and true == isAttackTurnFree()
        and member.distance < config.flankMaxDistance and true == isGrounded()) then
        changeState(FlankState);
        do return end;
    end

    -- Its place: standoffDistance away on its side. The outer one keeps further back, the partner attacks first.
    local standoff = config.standoffDistance;
    if (true == isOuter) then
        standoff = standoff + config.outerExtraDistance;
    end
    local targetX = clampToArena(playerX + side * standoff);
    local deltaX = targetX - x;

    if (math.abs(deltaX) > config.arriveDistance) then
        local speed = config.stalkSpeed;
        if (math.abs(deltaX) > config.runDistance) then
            speed = config.runSpeed;
            blend(AnimationBlender.ANIM_RUN, 0.15);
            setLoopSound("Run");
        else
            blend(AnimationBlender.ANIM_WALK_NORTH, 0.15);
            setLoopSound("Walk");
        end
        local direction = 1;
        if (deltaX < 0) then
            direction = -1;
        end
        drive(direction * speed * speedFactor());
    else
        drive(0);
        blend(AnimationBlender.ANIM_IDLE_1, 0.2);
        setLoopSound(nil);
    end

    -- Close enough for an attack, and it is its turn.
    if (cat.attackCooldown <= 0 and true == isAttackTurnFree() and true == isGrounded() and math.abs(x - playerX) <= config.attackDistance) then
        drive(0);
        chooseAttack();
    end
end

StalkState["exit"] = function(gameObject)
    setLoopSound(nil);
end

---------------------------------------------------------------------------------------------------
-- Crouch: ducks low and wiggles its rump, the warning for the pounce.

CrouchState = {}

CrouchState["enter"] = function(gameObject)
    beginState(STATE_CROUCH);
    cat.facingDir = directionToPlayer();
    drive(0);
    claimAttackTurn();
    blend(AnimationBlender.ANIM_IDLE_2, 0.1);
    setLoopSound(nil);
    playSound("Growl");
end

CrouchState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    cat.facingDir = directionToPlayer();
    if (cat.stateTime >= byDifficulty(config.crouchTime) / speedFactor()) then
        changeState(PounceState);
    end
end

---------------------------------------------------------------------------------------------------
-- Pounce: up with pounceUpVelocity, sideways so the arc ends where the player will be after the flight time. After the landing the
-- window (Recover).

PounceState = {}

PounceState["enter"] = function(gameObject)
    beginState(STATE_POUNCE);
    local flightTime = 2.0 * config.pounceUpVelocity / cat.gravity;
    local targetX = cat.player:getPosition().x + getPlayerVelocityX() * flightTime * config.pounceLead;
    targetX = clampToArena(targetX);
    local velocityX = (targetX - getPosition().x) / flightTime;
    local maxSpeed = config.pounceMaxSpeed * speedFactor();
    velocityX = math.max(-maxSpeed, math.min(maxSpeed, velocityX));
    jump(velocityX, config.pounceUpVelocity);
end

PounceState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    if (false == cat.hasImpacted and true == isTouchingPlayer(config.pounceHitReach)) then
        cat.hasImpacted = true;
        strike(config.pounceStrength, config.pounceKnockbackHorizontal, config.pounceKnockbackUp);
    end
    if (true == updateAir(dt)) then
        shakeCamera(config.landShake);
        cat.attackCooldown = config.attackCooldown * pauseFactor();
        -- The window: it lands and needs a moment.
        startRecover(byDifficulty(config.pounceRecoverTime) * pauseFactor());
    end
end

---------------------------------------------------------------------------------------------------
-- Flank: over the player to the other side, higher than the pounce, lands flankDistance behind him.

FlankState = {}

FlankState["enter"] = function(gameObject)
    beginState(STATE_FLANK);
    cat.outerTime = 0;
    cat.flankCooldown = config.flankCooldown * pauseFactor();
    claimAttackTurn();
    local side = 1;
    if (getPosition().x < cat.player:getPosition().x) then
        side = -1;
    end
    local flightTime = 2.0 * config.flankUpVelocity / cat.gravity;
    local targetX = clampToArena(cat.player:getPosition().x - side * config.flankDistance);
    local velocityX = (targetX - getPosition().x) / flightTime;
    local maxSpeed = config.flankMaxSpeed * speedFactor();
    velocityX = math.max(-maxSpeed, math.min(maxSpeed, velocityX));
    jump(velocityX, config.flankUpVelocity);
end

FlankState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    if (false == cat.hasImpacted and true == isTouchingPlayer(config.pounceHitReach)) then
        cat.hasImpacted = true;
        strike(config.pounceStrength, config.pounceKnockbackHorizontal, config.pounceKnockbackUp);
    end
    if (true == updateAir(dt)) then
        cat.attackCooldown = config.attackCooldown * 0.5 * pauseFactor();
        cat.facingDir = directionToPlayer();
        startRecover(config.flankRecoverTime * pauseFactor());
    end
end

---------------------------------------------------------------------------------------------------
-- Recover: stands still for cat.recoverTime (set by startRecover), the moment to hit it.

RecoverState = {}

RecoverState["enter"] = function(gameObject)
    beginState(STATE_RECOVER);
    drive(0);
    blend(AnimationBlender.ANIM_IDLE_1, 0.15);
    setLoopSound(nil);
end

RecoverState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    if (cat.stateTime >= cat.recoverTime) then
        changeState(StalkState);
    end
end

---------------------------------------------------------------------------------------------------
-- Telegraph: lowers its head and scratches the ground, the warning for the lunge.

TelegraphState = {}

TelegraphState["enter"] = function(gameObject)
    beginState(STATE_TELEGRAPH);
    cat.facingDir = directionToPlayer();
    drive(0);
    claimAttackTurn();
    blend(AnimationBlender.ANIM_IDLE_3, 0.1);
    setLoopSound(nil);
    playSound("Growl");
end

TelegraphState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    cat.facingDir = directionToPlayer();
    if (cat.stateTime >= byDifficulty(config.telegraphTime) / speedFactor()) then
        changeState(LungeState);
    end
end

---------------------------------------------------------------------------------------------------
-- Lunge: a flat, very fast dash along the ground through the player. Only jumping over it helps.

LungeState = {}

LungeState["enter"] = function(gameObject)
    beginState(STATE_LUNGE);
    cat.lungeDir = cat.facingDir;
    cat.lungeStartX = getPosition().x;
    cat.hasImpacted = false;
    blend(AnimationBlender.ANIM_RUN, 0.08);
    setLoopSound("Run");
    playSound("Roar");
end

LungeState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    local speed = config.lungeSpeed * speedFactor();
    drive(cat.lungeDir * speed);

    -- Low and fast: only a player on the ground (or just above it) is hit. Jumping over it is the dodge.
    if (false == cat.hasImpacted and true == isTouchingPlayer(config.lungeHitReach, cat.height * config.lungeHitHeightFactor)) then
        cat.hasImpacted = true;
        strike(config.lungeStrength, config.lungeKnockbackHorizontal, config.lungeKnockbackUp);
    end

    local x = getPosition().x;
    local travelled = math.abs(x - cat.lungeStartX);
    local front = playerRelative();
    local atWall = (cat.lungeDir > 0 and x + cat.halfLength >= config.maxX - 0.4) or (cat.lungeDir < 0 and x - cat.halfLength <= config.minX + 0.4);
    -- Ends at the wall, after lungeDistance, or lungeOvershoot behind the player.
    if (true == atWall or travelled >= config.lungeDistance or (front < -config.lungeOvershoot and travelled > 2.0)) then
        drive(0);
        cat.attackCooldown = config.attackCooldown * pauseFactor();
        changeState(SkidState);
    end
end

LungeState["exit"] = function(gameObject)
    setLoopSound(nil);
end

---------------------------------------------------------------------------------------------------
-- Skid: brakes after the lunge.

SkidState = {}

SkidState["enter"] = function(gameObject)
    beginState(STATE_SKID);
    blend(AnimationBlender.ANIM_IDLE_1, 0.15);
    setLoopSound(nil);
end

SkidState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    if (cat.stateTime >= byDifficulty(config.skidTime) * pauseFactor()) then
        changeState(StalkState);
    end
end

---------------------------------------------------------------------------------------------------
-- Swipe: the player is right in front of it, a blow with the right paw (Attack_1) or a bite (Attack_2), in turn.

SwipeState = {}

SwipeState["enter"] = function(gameObject)
    beginState(STATE_SWIPE);
    cat.hasImpacted = false;
    cat.facingDir = directionToPlayer();
    drive(0);
    cat.swipe = config.paw;
    cat.currentClip = nil;
    if (0 == cat.closeAttackCounter % 2) then
        cat.swipe = config.bite;
        blend(AnimationBlender.ANIM_ATTACK_2, 0.08);
    else
        blend(AnimationBlender.ANIM_ATTACK_1, 0.08);
    end
    setLoopSound(nil);
    playSound("Swipe");
end

SwipeState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    local swipe = cat.swipe;
    if (false == cat.hasImpacted and cat.stateTime >= swipe.impactTime / speedFactor()) then
        cat.hasImpacted = true;
        local front, dy = playerRelative();
        if (front >= -0.3 and front <= cat.halfLength + swipe.reach + 0.3 and dy > -0.8 and dy < config.swipeHeight) then
            strike(swipe.strength, swipe.knockbackHorizontal, swipe.knockbackUp);
        end
    end
    if (cat.stateTime >= swipe.time / speedFactor()) then
        cat.swipeCooldown = config.swipeCooldown * pauseFactor();
        changeState(StalkState);
    end
end

---------------------------------------------------------------------------------------------------
-- Frenzy: on its hind legs, a blow at every time of frenzyHitTimes, left and right in turn. It turns after the player in between.

FrenzyState = {}

FrenzyState["enter"] = function(gameObject)
    beginState(STATE_FRENZY);
    cat.frenzyHitIndex = 1;
    cat.facingDir = directionToPlayer();
    drive(0);
    cat.currentClip = nil;
    blend(AnimationBlender.ANIM_ATTACK_3, 0.08);
    setLoopSound(nil);
    playSound("Swipe");
end

FrenzyState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    drive(0);
    local frenzy = config.frenzy;
    local hitTime = frenzy.hitTimes[cat.frenzyHitIndex];
    if (nil ~= hitTime and cat.stateTime >= hitTime / speedFactor()) then
        cat.frenzyHitIndex = cat.frenzyHitIndex + 1;
        cat.facingDir = directionToPlayer();
        local front, dy = playerRelative();
        if (front >= -0.3 and front <= cat.halfLength + frenzy.reach and dy > -0.8 and dy < frenzy.height) then
            strike(frenzy.strength, frenzy.knockbackHorizontal, frenzy.knockbackUp);
        end
        playSound("Swipe");
    end
    if (cat.stateTime >= frenzy.time / speedFactor()) then
        cat.swipeCooldown = config.swipeCooldown * pauseFactor();
        cat.attackCooldown = math.max(cat.attackCooldown, config.attackCooldown * 0.5);
        changeState(StalkState);
    end
end

---------------------------------------------------------------------------------------------------
-- Backoff: took hitsBeforeBackoff blows, jumps back away from the player. No juggling it in the corner.

BackoffState = {}

BackoffState["enter"] = function(gameObject)
    beginState(STATE_BACKOFF);
    cat.hitsTaken = 0;
    local away = -directionToPlayer();
    jump(away * config.backoffHorizontal, config.backoffUp);
    -- It looks at the player while it jumps back.
    cat.facingDir = -away;
end

BackoffState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    if (true == updateAir(dt)) then
        startRecover(config.backoffRecoverTime);
    end
end

---------------------------------------------------------------------------------------------------
-- ShakeOff: the player stands on its back, it jumps up and throws him off.

ShakeOffState = {}

ShakeOffState["enter"] = function(gameObject)
    beginState(STATE_SHAKEOFF);
    cat.onBackTime = 0;
    jump(0, config.shakeOffUp);
    if (true == isPlayerOnBack()) then
        strike(config.shakeOffStrength, config.shakeOffKnockbackHorizontal, config.shakeOffKnockbackUp);
    end
end

ShakeOffState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end
    if (true == updateAir(dt)) then
        changeState(StalkState);
    end
end

---------------------------------------------------------------------------------------------------
-- Dead: lies there (ragdoll), onEnemyDead did everything.

DeadState = {}

DeadState["enter"] = function(gameObject)
    beginState(STATE_DEAD);
    setLoopSound(nil);
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

local function resetCat()
    cat = {};
    cat.state = STATE_WAIT;
    cat.stateTime = 0;
    cat.facingDir = -1;
    cat.attackCounter = 0;
    cat.attackCooldown = 0;
    cat.swipeCooldown = 0;
    cat.flankCooldown = 0;
    cat.outerTime = 0;
    cat.flinchTimer = 0;
    cat.hitsTaken = 0;
    cat.onBackTime = 0;
    cat.airTime = 0;
    cat.jumpVelocityX = 0;
    cat.jumpVelocityY = 0;
    cat.hasLanded = true;
    cat.hasImpacted = false;
    cat.isRaging = false;
    cat.isFightRunning = false;
    cat.isDead = false;
    cat.loopSound = nil;
    cat.registeredClips = {};
    cat.clipSpeeds = {};
    cat.closeAttackCounter = 0;
    cat.frenzyHitIndex = 1;
    cat.roarDelay = 0;
    cat.hasRoared = false;
    cat.currentClip = nil;
    cat.roarTime = 1;
    cat.recoverTime = 0;
    cat.nextRoarRage = false;
    cat.nextRoarDelay = 0;
    cat.tiltAngle = 0;
    cat.ai = nil;
end

-- The clips of Sabertooth.mesh, like in Pterodactyl.lua. Sabertooth_Run is not seamless (it jumps back at the end of the loop): running
-- and the lunge use Sabertooth_Walk faster (SABERTOOTH.clipSpeeds). The crouch before the pounce is the start of Sabertooth_Jump_Up
-- played slowly, the warning before the lunge a short Sabertooth_Roar.
local function registerAnimations()
    cat.animationBlender = cat.gameObject:getAnimationComponentV2():getAnimationBlender();
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Sabertooth_Idle");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Sabertooth_Jump_Up");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Sabertooth_Roar");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Sabertooth_Walk");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Sabertooth_Walk");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Sabertooth_Jump_Up");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Sabertooth_Fall");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Sabertooth_Land");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Sabertooth_Attack_1");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Sabertooth_Attack_2");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_3, "Sabertooth_Attack_3");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_1, "Sabertooth_Roar");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Sabertooth_Damage_Light");
    cat.animationBlender:registerAnimation(AnimationBlender.ANIM_DEAD_1, "Sabertooth_Die");

    local animationIds = { "ANIM_IDLE_1", "ANIM_IDLE_2", "ANIM_IDLE_3", "ANIM_WALK_NORTH", "ANIM_RUN", "ANIM_JUMP_START", "ANIM_FALL",
        "ANIM_JUMP_END", "ANIM_ATTACK_1", "ANIM_ATTACK_2", "ANIM_ATTACK_3", "ANIM_ACTION_1", "ANIM_TAKE_DAMAGE", "ANIM_DEAD_1" };
    for i = 1, #animationIds do
        local animationId = AnimationBlender[animationIds[i]];
        cat.registeredClips[animationId] = true;
        if (nil ~= config.clipSpeeds) then
            cat.clipSpeeds[animationId] = config.clipSpeeds[animationIds[i]];
        end
    end
end

Sabertooth["connect"] = function(gameObject)
    resetCat();
    config = SABERTOOTH;

    cat.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    cat.id = cat.gameObject:getId();
    cat.key = tostring(cat.id);
    cat.profile = getEnemyProfile(cat.gameObject:getTagName());
    cat.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    cat.playerPhysics = cat.player:getPhysicsActiveComponent();
    cat.camera = cat.player:getCameraBehaviorFollow2DComponent();
    cat.physics = cat.gameObject:getPhysicsActiveComponent();
    -- No up vector joint (ConstraintDirection): it held the cat level on the hill. holdFacing holds all three axes now (look, lean, no roll),
    -- see updateTilt. Set to zero, not only released: the ragdoll component creates its body again from this value (state Inactive).
    cat.physics:setConstraintDirection(Vector3(0, 0, 0));

    cat.gravity = math.abs(cat.physics:getGravity().y);
    if (cat.gravity < 0.1) then
        cat.gravity = 29.9;
    end

    local size = cat.gameObject:getSize();
    cat.halfLength = math.max(size.x, size.z) * 0.5;
    cat.height = size.y;
    if (cat.halfLength < 0.3) then
        cat.halfLength = config.fallbackHalfLength;
        cat.height = config.fallbackHeight;
    end

    cat.facingDir = getFacingSign();

    cat.energyBar = cat.gameObject:getValueBarComponent();
    setupEnemyEnergyBar(cat.energyBar, cat.profile);
    cat.energyBar:setWidth(config.energyBarWidth);

    registerAnimations();

    -- The AiLuaComponent only runs the states (WaitState is the start state in the editor). Its MovingBehavior must stay NONE: the cat
    -- moves itself (drive, jump), any other behavior would latch its own velocity on the body and blend the clips a second time.
    cat.ai = cat.gameObject:getAiLuaComponent();
    cat.ai:getMovingBehavior():setBehavior(BehaviorType.NONE);
    setSound("Walk", false);
    setSound("Run", false);

    -- Into the pack. A pack without a living cat starts fresh (a new start of the simulation).
    local pack = getPack();
    if (0 == getAliveCount()) then
        pack.members = {};
        pack.attackLock = 0;
        pack.fightSize = 0;
        pack.roarOrder = 0;
    end
    pack.members[cat.key] = { key = cat.key, alive = true, x = cat.gameObject:getPosition().x, side = 1, distance = 100 };

    cat.bossFightStartListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.BossFightStartEvent, Sabertooth["onBossFightStart"]);
    cat.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Sabertooth["onEnemyHit"]);
    cat.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Sabertooth["onEnemyDead"]);
end

Sabertooth["disconnect"] = function()
    -- Called at simulation stop AND when the cat is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(cat.bossFightStartListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(cat.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(cat.enemyDeadListenerId);

    if (nil ~= cat.gameObject) then
        setSound("Walk", false);
        setSound("Run", false);
    end

    -- Out of the pack. A dead cat stays in it as dead (the survivor needs to know it fights alone).
    if (nil ~= cat.key and nil ~= SABERTOOTH_PACK.members and nil ~= SABERTOOTH_PACK.members[cat.key] and true == SABERTOOTH_PACK.members[cat.key].alive) then
        SABERTOOTH_PACK.members[cat.key] = nil;
    end

    resetCat();
    config = nil;
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- Sent by the boss area trigger as soon as the player has run into the arena and the gates came down.
Sabertooth["onBossFightStart"] = function(eventData)
    if (true == cat.isFightRunning or true == cat.isDead) then
        do return end;
    end

    log("[Sabertooth] Fight started: " .. cat.gameObject:getName());
    cat.isFightRunning = true;
    getPack().fightSize = math.max(getPack().fightSize or 0, getAliveCount());
    showEnergyBar(cat.profile.energy);
    -- One after the other: the first cat that gets the event roars at once, the next one after it.
    local pack = getPack();
    pack.roarOrder = (pack.roarOrder or 0) + 1;
    startRoar(false, (pack.roarOrder - 1) * config.roarTime);
end

Sabertooth["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= cat.id or true == cat.isDead) then
        do return end;
    end

    if (nil ~= eventData["remainingEnergy"]) then
        showEnergyBar(eventData["remainingEnergy"]);
    end
    playSound("Hurt");

    -- A hit wakes it up, if the player got in some other way.
    if (false == cat.isFightRunning) then
        Sabertooth["onBossFightStart"](nil);
        do return end;
    end

    -- In the air it flies on. On its hind legs it does not flinch either.
    if (true == AIR_STATES[cat.state] or STATE_FRENZY == cat.state) then
        do return end;
    end

    cat.hitsTaken = cat.hitsTaken + 1;

    -- A blow during the warning breaks the attack off: the reward for running at it instead of away.
    if (STATE_CROUCH == cat.state or STATE_TELEGRAPH == cat.state) then
        cat.attackCooldown = config.attackCooldown * 0.5;
        changeState(StalkState);
    end

    -- The short twitch. The state waits meanwhile.
    cat.flinchTimer = config.flinchTime;
    cat.currentClip = nil;
    blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.05);
end

Sabertooth["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= cat.id or true == cat.isDead) then
        do return end;
    end

    cat.isDead = true;
    cat.isFightRunning = false;
    changeState(DeadState);
    showEnergyBar(0);
    cat.energyBarTimer = ENEMY_ENERGY_BAR_TIME;

    local member = getMember();
    if (nil ~= member) then
        member.alive = false;
    end

    local directionX = 1;
    if (nil ~= eventData["hitDirection"] and eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    playSound("Death");
    shakeCamera(config.deathShake);
    cat.currentClip = nil;
    blend(AnimationBlender.ANIM_DEAD_1, 0.1);

    -- Thrown away: ONE impulse. With a ragdoll (if the cat gets one later) it goes limp, else the body may tumble.
    local knockbackFactor = getKnockbackFactor(eventData);
    local velocity = Vector3(directionX * cat.profile.deathKnockbackHorizontal * knockbackFactor, cat.profile.deathKnockbackUp * knockbackFactor, 0);
    local ragDollComponent = cat.gameObject:getPhysicsRagDollComponentV2();
    if (nil ~= ragDollComponent) then
        ragDollComponent:setState("Ragdolling");
        ragDollComponent:applyRequiredForceForJumpVelocity(velocity);
    else
        cat.physics:releaseConstraintDirection();
        cat.physics:applyRequiredForceForJumpVelocity(velocity);
        cat.physics:applyOmegaForce(Vector3(0, 0, -directionX * config.deathSpin));
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(cat.id, cat.profile.deathDeleteDelay);

    -- The last cat: the gates go up, the way to the pedestal with the red key and back (see BossAreaMechanics.lua).
    if (0 == getAliveCount()) then
        local areaDoors = AppStateManager:getGameObjectController():getGameObjectsFromCategory("BossAreaDoor");
        for key, areaDoor in pairs(areaDoors) do
            local areaDoorGameObject = AppStateManager:getGameObjectController():castGameObject(areaDoor);
            areaDoorGameObject:getJointSliderActuatorComponent():setLinearRate(2);
            areaDoorGameObject:getJointSliderActuatorComponent():setTargetPosition(5);
        end
    end
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame: what all states share. The state itself runs in its 'execute' (AiLuaComponent).
---------------------------------------------------------------------------------------------------
Sabertooth["update"] = function(dt)
    if (nil == cat.gameObject) then
        do return end;
    end

    if (true == cat.isDead) then
        if (nil ~= cat.energyBarTimer and cat.energyBarTimer > 0) then
            cat.energyBarTimer = cat.energyBarTimer - dt;
            if (cat.energyBarTimer <= 0) then
                cat.energyBar:setActivated(false);
            end
        end
        do return end;
    end

    updateTilt(dt);

    if (false == cat.isFightRunning) then
        drive(0);
        holdFacing();
        do return end;
    end

    updateMember();

    if (true == isPackLeader() and getPack().attackLock > 0) then
        getPack().attackLock = getPack().attackLock - dt;
    end
    if (cat.attackCooldown > 0) then
        cat.attackCooldown = cat.attackCooldown - dt;
    end
    if (cat.swipeCooldown > 0) then
        cat.swipeCooldown = cat.swipeCooldown - dt;
    end
    if (cat.flankCooldown > 0) then
        cat.flankCooldown = cat.flankCooldown - dt;
    end

    -- The partner is dead: the survivor roars and gets faster. Once, after its current action.
    if (false == cat.isRaging and (getPack().fightSize or 0) >= 2 and 1 == getAliveCount() and nil == AIR_STATES[cat.state]
        and STATE_ROAR ~= cat.state) then
        startRoar(true);
    end

    -- The twitch of a landed hit: the state waits. Too many blows in a row: it jumps back.
    if (cat.flinchTimer > 0) then
        cat.flinchTimer = cat.flinchTimer - dt;
        drive(0);
        holdFacing();
        if (cat.flinchTimer <= 0) then
            cat.flinchTimer = 0;
            cat.currentClip = nil;
            if (cat.hitsTaken >= config.hitsBeforeBackoff) then
                changeState(BackoffState);
            elseif (STATE_RECOVER == cat.state or STATE_SKID == cat.state) then
                blend(AnimationBlender.ANIM_IDLE_1, 0.1);
            end
        end
        do return end;
    end

    cat.stateTime = cat.stateTime + dt;

    -- Somebody standing on its back is thrown off.
    if (nil == AIR_STATES[cat.state] and STATE_ROAR ~= cat.state and true == isPlayerOnBack()) then
        cat.onBackTime = cat.onBackTime + dt;
        if (cat.onBackTime >= config.onBackTime) then
            changeState(ShakeOffState);
            do return end;
        end
    else
        cat.onBackTime = 0;
    end

    -- Back at its side after a recovery: the hits counted for the backoff start anew.
    if (STATE_STALK == cat.state and cat.stateTime > config.hitMemoryTime) then
        cat.hitsTaken = 0;
    end

    -- The rest is done by the 'execute' of the current state (AiLuaComponent).
    holdFacing();
end
