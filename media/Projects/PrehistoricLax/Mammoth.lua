module("Mammoth", package.seeall);
-- Scene: Level11
--
-- Second end boss. A heavy animal that can not be beaten from the front: its tusks and its skull block every blow
-- (WeaponStick.lua, frontArmor in its profile). The player has to get BEHIND it - jump over its head, slide down its
-- back and club its rump - or wait until it has rammed a wall and stands there dizzy.
--
--   Wait       stands at its place and ignores the player, until the boss area trigger sends the BossFightStartEvent.
--   Roar       trumpets once, the fight starts. Later again as the rage at half energy (phase 2: faster, rocks fall).
--   Stalk      walks towards the player. Close in front of it: Tusk. After a while: Charge or Stomp, alternating.
--   Tusk       swipes with the tusks in front of it (Attack_1 / Attack_2 alternating).
--   Stomp      rears up and slams the ground (Attack_3): an earth hump runs along the floor to both sides (GroundWave.lua, game objects
--              MammothWaveLeft / MammothWaveRight). It hits the player when it arrives at him: only a player in the air is safe.
--   Windup     trumpets and lowers the head towards the player: the warning for the charge.
--   Charge     runs straight ahead until it hits the wall. A player in the way is thrown away (and the charge ends there).
--              Jumped over it, the mammoth rams the wall:
--   Stunned    dizzy after the crash. The only time it can be hit from the front too. In the rage rocks fall from the ceiling.
--   Turn       the player is behind it: it looks over its shoulder first and turns slowly. This is the window to hit its back.
--   Buck       too many blows on its back, or the player stands on it: it bucks and throws him off.
--
-- All values come from MAMMOTH in init.lua, the energy and the damage from EnemyProfiles.Mammoth.
-- A mammoth with another TagName (MAMMOTH_BY_TAG, e.g. "MammothWild" in Level26) is a normal enemy: its own arena and values, no boss
-- area trigger (it starts as soon as the player is inside its arena, see wakeOnApproach), no boss flag and no gates to open.
-- The damage is dealt by the player's script (BossStrikeEvent -> PrehistoricLax.lua), so it respects the i-frames like every hit.

require("init");
local GroundWave = require("GroundWave");

local STATE_WAIT = "Wait";
local STATE_ROAR = "Roar";
local STATE_STALK = "Stalk";
local STATE_TUSK = "Tusk";
local STATE_STOMP = "Stomp";
local STATE_WINDUP = "Windup";
local STATE_CHARGE = "Charge";
local STATE_BRAKE = "Brake";
local STATE_STUNNED = "Stunned";
local STATE_TURN = "Turn";
local STATE_BUCK = "Buck";
local STATE_DEAD = "Dead";

-- Everything of the running fight lives in this one table. The functions below only see 'boss' and 'config' as
-- upvalues, Lua 5.1 allows 60 per function (see lua-upvalue-limit).
local boss = {};
local config = nil;

Mammoth = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function byDifficulty(value)
    if ("table" ~= type(value)) then
        return value;
    end
    return value[getDifficulty()] or value[DIFFICULTY_NORMAL];
end

-- Speeds and times that the rage (phase 2) makes faster.
local function speedFactor()
    if (true == boss.isRaging) then
        return config.rageSpeedFactor;
    end
    return 1.0;
end

local function setSound(name, active)
    local sound = boss.gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

-- One-shot sounds: off and on again, so they restart even if the last one is still playing.
local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

-- The looping step sound: "Walk", "Run" or nil for silence. Only switched when it changes.
local function setLoopSound(name)
    if (boss.loopSound == name) then
        return;
    end
    if (nil ~= boss.loopSound) then
        setSound(boss.loopSound, false);
    end
    boss.loopSound = name;
    if (nil ~= name) then
        setSound(name, true);
    end
end

-- Looping on purpose, as for every enemy: a non looping clip blocks every other blend until it has played to the end.
-- The timers of the states end the phases, not the clips.
local function blend(animationId, blendTime)
    boss.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.2, true);
end

local function shakeCamera(strength)
    if (nil ~= boss.camera) then
        boss.camera:addShake(strength);
    end
end

local function getPosition()
    return boss.physics:getPosition();
end

-- +1 = the mammoth looks to the right (+X), -1 = to the left. No dead zone: while it turns it is one or the other.
local function getFacingSign()
    local forward = boss.gameObject:getOrientation() * boss.gameObject:getDefaultDirection();
    if (forward.x >= 0) then
        return 1;
    end
    return -1;
end

-- Turns the body towards boss.facingDir. Called EVERY frame: the omega is latched by the physics and only released
-- once the body is aligned (same as AiHuntComponent2D::face).
local function getFacingOrientation()
    local defaultDirection = boss.gameObject:getDefaultDirection();
    local from = Vector3(defaultDirection.x, 0, defaultDirection.z):normalisedCopy();
    return from:getRotationTo(Vector3(boss.facingDir, 0, 0), Vector3(0, 1, 0));
end

local function holdFacing(turnStrength)
    boss.physics:applyOmegaForceRotateTo(getFacingOrientation(), Vector3(0, 1, 0), turnStrength or config.turnStrength);
end

-- A turn that does not get done (the body is wedged between the wall and the player, the contacts stop the rotation): it is set directly.
local function snapFacing()
    boss.physics:applyOmegaForce(Vector3(0, 0, 0));
    boss.physics:setOrientation(getFacingOrientation());
end

-- The horizontal velocity is latched by the physics, the vertical one is left to gravity.
-- Attention: never upwards. The latch holds the vertical velocity it is given, so a push from below (the player running into it) was kept
-- and the mammoth rose on and on until it sat on the player in mid air. It does not jump, so only falling is taken over.
local function drive(velocityX)
    boss.physics:applyRequiredForceForVelocity(Vector3(velocityX, math.min(boss.physics:getVelocity().y, 0), 0));
    -- Attention: The latch pulls the body back to that vertical speed in every physics step, gravity only comes on top for one step, so it sank
    -- very slowly after being lifted. While it falls, the latch steers only sideways and gravity acts fully.
    if (boss.physics:getVelocity().y < -0.1) then
        boss.physics:setVerticalLatchFree();
    end
end

-- Player relative to the mammoth: 'front' > 0 is in front of it (along boss.facingDir), dy is the height above its feet.
local function playerRelative()
    local delta = boss.player:getPosition() - getPosition();
    return delta.x * boss.facingDir, delta.y, delta.x;
end

local function isPlayerBehind()
    local front, dy = playerRelative();
    return front < -0.3 and dy < boss.height;
end

local function isPlayerOnBack()
    local front, dy = playerRelative();
    return dy > boss.height * 0.6 and math.abs(front) < boss.halfLength;
end

-- A mammoth without boss area trigger (wakeOnApproach): the player stands between its arena walls, not too far above or below.
local function isPlayerInArena()
    local playerPosition = boss.player:getPosition();
    return playerPosition.x >= config.minX and playerPosition.x <= config.maxX and math.abs(playerPosition.y - getPosition().y) <= config.wakeRangeY;
end

-- How far the front of the mammoth is from the arena wall it is heading to.
local function distanceToWall(direction)
    local front = getPosition().x + direction * boss.halfLength;
    if (direction > 0) then
        return config.maxX - front;
    end
    return front - config.minX;
end

local function setVulnerable(vulnerable)
    if (boss.isVulnerable == vulnerable) then
        return;
    end
    boss.isVulnerable = vulnerable;

    -- The player's script and WeaponStick listen: no contact attack meanwhile, and the front armor is off.
    local eventData = {};
    eventData["enemyId"] = boss.id;
    eventData["isVulnerable"] = vulnerable;
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyVulnerableEvent, eventData);
end

-- Damage to the player. The player's script decides whether it lands (i-frames, ragdoll, onlyGrounded).
local function strike(strengthFactor, knockbackHorizontal, knockbackUp, onlyGrounded)
    local eventData = {};
    eventData["enemyId"] = boss.id;
    eventData["sourcePosition"] = getPosition();
    eventData["strengthFactor"] = strengthFactor;
    eventData["knockbackHorizontal"] = knockbackHorizontal;
    eventData["knockbackUp"] = knockbackUp;
    eventData["onlyGrounded"] = onlyGrounded;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

-- Rocks from the ceiling (RockSpawner in the scene, its SpawnComponent clones FallingRock). In the rage while it roars, stomps and
-- stands dizzy. evenWithoutRage: the stomp shakes rocks off the ceiling in both phases, see updateStomp.
local function startRockfall(seconds, trackPlayer, evenWithoutRage)
    if (nil == boss.rockSpawner or (false == boss.isRaging and true ~= evenWithoutRage)) then
        return;
    end

    boss.rockSpawner:setIntervalMS(byDifficulty(config.rockIntervalMS));
    boss.rockSpawner:setLifeTimeMS(config.rockLifeTimeMS);

    boss.rockTargetX = boss.player:getPosition().x;
    boss.rockTracksPlayer = (true == trackPlayer);

    boss.rockSpawner:setActivated(true);
    boss.rockTimer = math.max(boss.rockTimer, seconds);
end

local function updateRockfall(dt)
    if (boss.rockTimer <= 0) then
        return;
    end

    boss.rockTimer = boss.rockTimer - dt;

    if (boss.rockTimer <= 0) then
        boss.rockTimer = 0;
        boss.rockSpawner:setActivated(false);
        return;
    end

    if (nil == boss.rockSpawnerGameObject or nil == boss.player) then
        return;
    end

    -- Current world positions
    local playerPosition = boss.player:getPosition();
    local spawnerPosition = boss.rockSpawnerGameObject:getPosition();

    -- The SpawnComponent takes the offset of the frame in which it spawns, so each rock lands somewhere else around the player. Squared:
    -- most rocks come down close to him, some further away.
    local random = math.random();
    local scatterX = random * random * config.rockScatterRadius;
    if (math.random() < 0.5) then
        scatterX = -scatterX;
    end

    -- Only inside the arena: a rock next to the gate fell into the wall or behind it.
    local targetX = math.max(config.minX + 0.5, math.min(config.maxX - 0.5, playerPosition.x + scatterX));

    -- Attention: the height of the spawner, NOT above the player. Formerly the player height + rockSpawnHeight: with the spawner at
    -- y 8.4 and the ceiling at 9 the rocks were born in the ceiling - some got stuck, some were pushed out somewhere else, some never came.
    -- The z of the player, so the rock falls in his plane.
    local offset = Vector3(targetX - spawnerPosition.x, 0, playerPosition.z - spawnerPosition.z);

    boss.rockSpawner:setOffsetPosition(offset);
end

local function showEnergyBar(value)
    boss.energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    boss.energyBar:setActivated(canSeeEnemyEnergy());
end

---------------------------------------------------------------------------------------------------
-- States: enter functions. The per frame part is in the update functions further below.
---------------------------------------------------------------------------------------------------

local enterState = nil;

local function enterStalk()
    boss.state = STATE_STALK;
    boss.stateTime = 0;
    boss.stalkTime = config.stalkTime / speedFactor();
    blend(AnimationBlender.ANIM_WALK_NORTH, 0.3);
    setLoopSound("Walk");
end

local function enterTusk()
    boss.state = STATE_TUSK;
    boss.stateTime = 0;
    boss.hasImpacted = false;
    boss.tuskCounter = boss.tuskCounter + 1;
    if (boss.tuskCounter % 2 == 1) then
        blend(AnimationBlender.ANIM_ATTACK_1, 0.15);
    else
        blend(AnimationBlender.ANIM_ATTACK_2, 0.15);
    end
    setLoopSound(nil);
end

local function enterStomp()
    boss.state = STATE_STOMP;
    boss.stateTime = 0;
    boss.hasImpacted = false;
    blend(AnimationBlender.ANIM_ATTACK_3, 0.2);
    setLoopSound(nil);
    -- The rocks come with the slam (updateStomp), not already when it rears up: before, a second start at the slam reset the spawner,
    -- and outside the rage nothing fell at all.
end

local function enterWindup()
    boss.state = STATE_WINDUP;
    boss.stateTime = 0;
    -- Turns towards the player during the windup, the charge goes the way it faces then.
    local front, dy, deltaX = playerRelative();
    if (deltaX >= 0) then
        boss.facingDir = 1;
    else
        boss.facingDir = -1;
    end
    blend(AnimationBlender.ANIM_ACTION_1, 0.2);
    setLoopSound(nil);
    playSound("Roar");
end

local function enterCharge()
    boss.state = STATE_CHARGE;
    boss.stateTime = 0;
    boss.slowTime = 0;
    boss.chargeDir = boss.facingDir;
    blend(AnimationBlender.ANIM_RUN, 0.15);
    setLoopSound("Run");
end

local function enterBrake()
    boss.state = STATE_BRAKE;
    boss.stateTime = 0;
    blend(AnimationBlender.ANIM_IDLE_1, 0.3);
    setLoopSound(nil);
end

local function enterStunned()
    boss.state = STATE_STUNNED;
    boss.stateTime = 0;
    boss.stunTime = byDifficulty(config.stunTime);
    setLoopSound(nil);
    playSound("Quake");
    shakeCamera(config.crashShake);
    -- Staggers back first, then shakes its dizzy head.
    blend(AnimationBlender.ANIM_IDLE_3, 0.1);
    setVulnerable(true);
    startRockfall(boss.stunTime, false);
end

local function enterTurn(skipLook)
    boss.state = STATE_TURN;
    boss.stateTime = 0;
    boss.isTurning = (true == skipLook);
    setLoopSound(nil);
    if (true == boss.isTurning) then
        boss.facingDir = -boss.facingDir;
        if (boss.facingDir > 0) then
            blend(AnimationBlender.ANIM_WALK_EAST, 0.2);
        else
            blend(AnimationBlender.ANIM_WALK_WEST, 0.2);
        end
    else
        -- Looks over its shoulder first: that is the time the player has for its back.
        blend(AnimationBlender.ANIM_IDLE_2, 0.25);
    end
end

-- The buck has to be seen coming: before, it used Mammoth_Shake (the same as dizzy) and the player lost energy without any visible
-- attack. Now it looks over its shoulder first (buckWarnTime, with a snort), then it hops up with its hind legs (Mammoth_Jump_Up) and
-- the landing throws the player off (Quake + shake). Blows during the buck do not count.
local function enterBuck()
    boss.state = STATE_BUCK;
    boss.stateTime = 0;
    boss.hasImpacted = false;
    boss.buckRearing = false;
    boss.backHits = 0;
    boss.onBackTime = 0;
    blend(AnimationBlender.ANIM_IDLE_2, 0.15);
    setLoopSound(nil);
end

-- Too many blows on its back: it whips around at once (no slow turn, no look over the shoulder) and swipes with its tusks
-- straight away. Formerly it bucked (a hop on the spot) and then turned slowly: the player stayed behind it and kept clubbing,
-- in the corner it never got free. Now the player who was behind it is in front of the tusks.
local function whipAround()
    boss.backHits = 0;
    boss.onBackTime = 0;
    boss.isTurning = false;
    setVulnerable(false);
    local front, dy, deltaX = playerRelative();
    if (deltaX >= 0) then
        boss.facingDir = 1;
    else
        boss.facingDir = -1;
    end
    snapFacing();
    playSound("Roar");
    shakeCamera(config.buckShake);
    enterTusk();
end

local function enterRoar(isRage)
    boss.state = STATE_ROAR;
    boss.stateTime = 0;
    boss.roarIsRage = (true == isRage);
    blend(AnimationBlender.ANIM_ACTION_1, 0.2);
    setLoopSound(nil);
    playSound("Roar");
    shakeCamera(config.roarShake);
    if (true == isRage) then
        boss.isRaging = true;
        boss.ragePending = false;
        startRockfall(config.roarTime, true);
    end
end

-- The next attack after stalking. Alternating and not random: a pattern the player can learn is what makes a boss fair.
local function chooseAttack()
    boss.attackCounter = boss.attackCounter + 1;
    if (boss.attackCounter % 2 == 1) then
        enterWindup();
    else
        enterStomp();
    end
end

-- Where the fight goes on after an action: the rage first (if half the energy is gone), the back, or stalking.
local function continueFight()
    setVulnerable(false);
    if (true == boss.ragePending) then
        enterRoar(true);
    elseif (true == isPlayerBehind()) then
        enterTurn(false);
    else
        enterStalk();
    end
end

---------------------------------------------------------------------------------------------------
-- States: per frame
---------------------------------------------------------------------------------------------------

local function updateStalk(dt)
    local front, dy = playerRelative();

    if (true == isPlayerBehind()) then
        enterTurn(false);
        return;
    end

    if (front <= boss.halfLength + config.tuskReach * 0.8 and math.abs(dy) < boss.height) then
        drive(0);
        enterTusk();
        return;
    end

    -- Walks to the player, but not into the wall.
    local velocity = config.walkSpeed * speedFactor() * boss.facingDir;
    if (distanceToWall(boss.facingDir) < 0.3) then
        velocity = 0;
    end
    drive(velocity);

    if (boss.stateTime >= boss.stalkTime) then
        drive(0);
        chooseAttack();
    end
end

local function updateTusk(dt)
    drive(0);
    if (false == boss.hasImpacted and boss.stateTime >= config.tuskImpactTime / speedFactor()) then
        boss.hasImpacted = true;
        local front, dy = playerRelative();
        if (front >= -0.2 and front <= boss.halfLength + config.tuskReach and math.abs(dy) < boss.height * 0.7) then
            strike(config.tuskStrength, config.tuskKnockbackHorizontal, config.tuskKnockbackUp, false);
        end
    end
    if (boss.stateTime >= config.tuskTime / speedFactor()) then
        continueFight();
    end
end

-- The earth hump of the stomp: starts under the front feet and runs to both sides along the floor of the mammoth.
local function startStompWave()
    if (nil == boss.wave) then
        do return end;
    end
    local position = boss.gameObject:getPosition();
    local settings = {};
    settings.startDistance = boss.halfLength * 0.5;
    settings.speed = config.waveSpeed or 9.0;
    settings.reach = config.waveReach or config.stompRadius * 2.0;
    settings.height = config.waveHeight or 0.9;
    settings.width = config.waveWidth or 1.0;
    settings.depth = config.waveDepth or 2.5;
    boss.waveHasHit = false;
    GroundWave.start(boss.wave, Vector3(position.x, position.y + (config.waveGroundOffset or 0), position.z), settings);
end

-- Runs in every state (also while it flinches): the hump hits once, when its front passes the player. Only a player on the ground
-- is hit, see onlyGrounded in PrehistoricLax.lua: jumping over the hump is the dodge.
local function updateStompWave(dt)
    local lastFront, front = GroundWave.update(boss.wave, dt);
    if (nil == lastFront or true == boss.waveHasHit or nil == boss.player) then
        do return end;
    end
    if (true == GroundWave.passes(boss.wave, lastFront, front, boss.player:getPosition(), 1.5)) then
        boss.waveHasHit = true;
        strike(config.stompStrength, config.stompKnockbackHorizontal, config.stompKnockbackUp, true);
    end
end

local function updateStomp(dt)
    drive(0);
    if (false == boss.hasImpacted and boss.stateTime >= config.stompImpactTime) then
        boss.hasImpacted = true;
        playSound("Quake");
        shakeCamera(config.stompShake);
        if (nil ~= boss.wave) then
            startStompWave();
        else
            -- No humps in the scene: the old shock wave, at once within stompRadius.
            local front, dy, deltaX = playerRelative();
            if (math.abs(deltaX) <= config.stompRadius and dy < 1.5) then
                strike(config.stompStrength, config.stompKnockbackHorizontal, config.stompKnockbackUp, true);
            end
        end
        -- Every slam shakes rocks off the ceiling, in the rage for longer.
        if (true == boss.isRaging) then
            startRockfall(config.stompRockTime, true, true);
        else
            startRockfall(config.stompRockTimeCalm, true, true);
        end
    end
    if (boss.stateTime >= config.stompTime) then
        continueFight();
    end
end

local function updateWindup(dt)
    drive(0);
    holdFacing(config.windupTurnStrength);
    if (boss.stateTime >= config.windupTime / speedFactor()) then
        enterCharge();
    end
end

local function updateCharge(dt)
    local speed = config.chargeSpeed * speedFactor();
    drive(boss.chargeDir * speed);

    -- A player in the way: thrown away, and the charge ends there (no crash, no window - he did not dodge).
    local front, dy = playerRelative();
    if (front > -boss.halfLength * 0.3 and front < boss.halfLength + 0.4 and dy > -1.0 and dy < boss.height * 0.7) then
        strike(config.chargeStrength, config.chargeKnockbackHorizontal, config.chargeKnockbackUp, false);
        enterBrake();
        return;
    end

    -- At the wall: rammed it.
    if (distanceToWall(boss.chargeDir) <= config.crashDistance) then
        drive(0);
        enterStunned();
        return;
    end

    -- Blocked by something else (does not get its speed for a moment): counts as a crash as well.
    if (boss.stateTime > 0.5 and math.abs(boss.physics:getVelocity().x) < speed * 0.25) then
        boss.slowTime = boss.slowTime + dt;
        if (boss.slowTime > 0.3) then
            drive(0);
            enterStunned();
        end
    else
        boss.slowTime = 0;
    end
end

local function updateBrake(dt)
    drive(0);
    if (boss.stateTime >= config.brakeTime) then
        continueFight();
    end
end

local function updateStunned(dt)
    drive(0);

    if (boss.stateTime >= config.staggerTime and false == boss.isDizzy) then
        boss.isDizzy = true;
        blend(AnimationBlender.ANIM_ACTION_2, 0.2);
    end

    if (boss.stateTime >= boss.stunTime) then
        boss.isDizzy = false;

        -- The mammoth recovers immediately. A player close behind it (e.g. it rammed into the corner and he clubs its rump) is thrown off
        -- with a buck first: formerly it only tried to turn, the player stood in the way and kept hitting, and it never got free.
        setVulnerable(false);

        local front = playerRelative();
        if (true == isPlayerBehind() and front > -(boss.halfLength + config.buckReach)) then
            whipAround();
        elseif (true == isPlayerBehind()) then
            enterTurn(true);
        else
            enterStalk();
        end
    end
end

local function updateTurn(dt)
    drive(0);
    if (false == boss.isTurning) then
        if (boss.stateTime >= config.lookTime / speedFactor()) then
            -- The player is in front again (jumped back over it): no turn needed.
            if (false == isPlayerBehind()) then
                continueFight();
                return;
            end
            enterTurn(true);
        end
        return;
    end

    holdFacing(config.turnStrength * speedFactor());
    if (getFacingSign() == boss.facingDir) then
        continueFight();
    elseif (boss.stateTime >= config.maxTurnTime) then
        -- Wedged: formerly the fight went on with the wrong facing, the player was still behind it and the next turn started - for ever.
        snapFacing();
        continueFight();
    end
end

local function updateBuck(dt)
    drive(0);
    if (false == boss.buckRearing and boss.stateTime >= config.buckWarnTime) then
        boss.buckRearing = true;
        blend(AnimationBlender.ANIM_JUMP_START, 0.1);
    end
    if (false == boss.hasImpacted and boss.stateTime >= config.buckWarnTime + config.buckImpactTime) then
        boss.hasImpacted = true;
        blend(AnimationBlender.ANIM_JUMP_END, 0.1);
        playSound("Quake");
        shakeCamera(config.buckShake);
        local front, dy = playerRelative();
        if ((front < 0 and front > -(boss.halfLength + config.buckReach) and dy < boss.height) or true == isPlayerOnBack()) then
            strike(config.buckStrength, config.buckKnockbackHorizontal, config.buckKnockbackUp, false);
        end
    end
    if (boss.stateTime >= config.buckWarnTime + config.buckTime) then
        if (true == isPlayerBehind()) then
            enterTurn(true);
        else
            continueFight();
        end
    end
end

local function updateRoar(dt)
    drive(0);
    if (boss.stateTime >= config.roarTime) then
        if (false == boss.roarIsRage) then
            -- The first attack of the fight is the charge: it shows at once what the arena is for.
            boss.attackCounter = 0;
            chooseAttack();
        else
            continueFight();
        end
    end
end

local STATE_UPDATES =
{
    [STATE_STALK] = updateStalk,
    [STATE_TUSK] = updateTusk,
    [STATE_STOMP] = updateStomp,
    [STATE_WINDUP] = updateWindup,
    [STATE_CHARGE] = updateCharge,
    [STATE_BRAKE] = updateBrake,
    [STATE_STUNNED] = updateStunned,
    [STATE_TURN] = updateTurn,
    [STATE_BUCK] = updateBuck,
    [STATE_ROAR] = updateRoar
};

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

local function resetBoss()
    boss = {};
    boss.state = STATE_WAIT;
    boss.stateTime = 0;
    boss.facingDir = -1;
    boss.chargeDir = -1;
    boss.attackCounter = 0;
    boss.tuskCounter = 0;
    boss.backHits = 0;
    boss.onBackTime = 0;
    boss.flinchTimer = 0;
    boss.rockTimer = 0;
    boss.slowTime = 0;
    boss.hasImpacted = false;
    boss.isTurning = false;
    boss.isDizzy = false;
    boss.isVulnerable = false;
    boss.isRaging = false;
    boss.ragePending = false;
    boss.roarIsRage = false;
    boss.isFightRunning = false;
    boss.isDead = false;
    boss.loopSound = nil;
end

local function registerAnimations()
    -- Attention: the Mammoth clips have no *_In_Place variants. If a clip carries root motion, the mesh walks away
    -- from its body and snaps back at the end of every loop.
    local animationBlender = boss.animationBlender;
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Mammoth_Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Mammoth_Look_Side");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Mammoth_Damage_Heavy");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Mammoth_Walk");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_EAST, "Mammoth_Walk_Turn_Right");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_WEST, "Mammoth_Walk_Turn_Left");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Mammoth_Run");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Mammoth_Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Mammoth_Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Mammoth_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Mammoth_Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Mammoth_Attack_1");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_2, "Mammoth_Attack_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_3, "Mammoth_Attack_3");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Mammoth_Damage_Light");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_1, "Mammoth_Roar");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ACTION_2, "Mammoth_Shake");
    animationBlender:registerAnimation(AnimationBlender.ANIM_DEAD_1, "Mammoth_Die");
    animationBlender:registerAnimation(AnimationBlender.ANIM_GETUP, "Mammoth_Get_Up");
end

Mammoth["connect"] = function(gameObject)
    resetBoss();

    boss.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    boss.id = boss.gameObject:getId();
    boss.profile = getEnemyProfile(boss.gameObject:getTagName());
    -- The boss of Level11 uses MAMMOTH, every other mammoth the values of its TagName (MAMMOTH_BY_TAG in init.lua).
    config = MAMMOTH;
    if (nil ~= MAMMOTH_BY_TAG and nil ~= MAMMOTH_BY_TAG[boss.gameObject:getTagName()]) then
        config = MAMMOTH_BY_TAG[boss.gameObject:getTagName()];
    end
    boss.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    boss.camera = boss.player:getCameraBehaviorFollow2DComponent();
    boss.physics = boss.gameObject:getPhysicsActiveComponent();
    boss.animationBlender = boss.gameObject:getAnimationComponentV2():getAnimationBlender();

    -- Its size, for every reach. The mesh's local depth axis is its length.
    local size = boss.gameObject:getSize();
    boss.halfLength = math.max(size.x, size.z) * 0.5;
    boss.height = size.y;
    if (boss.halfLength < 0.5) then
        boss.halfLength = config.fallbackHalfLength;
        boss.height = config.fallbackHeight;
    end

    boss.facingDir = getFacingSign();
    boss.chargeDir = boss.facingDir;

    boss.energyBar = boss.gameObject:getValueBarComponent();
    setupEnemyEnergyBar(boss.energyBar, boss.profile);
    -- A boss bar: wider, and shown the whole fight.
    boss.energyBar:setWidth(config.energyBarWidth);

    local spawner = AppStateManager:getGameObjectController():getGameObjectFromName("RockSpawner");
    if (nil ~= spawner) then
        boss.rockSpawnerGameObject = spawner;
        boss.rockSpawner = spawner:getSpawnComponent();
    
        boss.rockSpawner:setKeepAliveSpawnedGameObjects(true);
        boss.rockSpawner:setSpawnAtOrigin(false);
        boss.rockSpawner:setActivated(false);
    end
    if (nil ~= spawner) then
        boss.rockSpawner = spawner:getSpawnComponent();
        -- Switching the spawner off must not delete the rocks still falling, they vanish after their life time.
        boss.rockSpawner:setKeepAliveSpawnedGameObjects(true);
        boss.rockSpawner:setActivated(false);
    end

    -- The earth humps of the stomp, only if the scene has them (MammothWaveLeft / MammothWaveRight, see GroundWave.lua).
    local waveLeftName = config.waveLeftName or "MammothWaveLeft";
    local waveRightName = config.waveRightName or "MammothWaveRight";
    if (nil ~= AppStateManager:getGameObjectController():getGameObjectFromName(waveLeftName)) then
        boss.wave = GroundWave.create(waveLeftName, waveRightName);
    end

    registerAnimations();
    blend(AnimationBlender.ANIM_IDLE_1, 0.2);
    setSound("Walk", false);
    setSound("Run", false);

    boss.bossFightStartListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.BossFightStartEvent, Mammoth["onBossFightStart"]);
    boss.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Mammoth["onEnemyHit"]);
    boss.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Mammoth["onEnemyDead"]);
end

Mammoth["disconnect"] = function()
    -- Called at simulation stop AND when the boss is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(boss.bossFightStartListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(boss.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(boss.enemyDeadListenerId);

    if (nil ~= boss.gameObject) then
        setSound("Walk", false);
        setSound("Run", false);
    end
    if (nil ~= boss.rockSpawner) then
        boss.rockSpawner:setActivated(false);
    end
    GroundWave.stop(boss.wave);

    resetBoss();
    config = nil;
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- Sent by the boss area trigger as soon as the player has run into the arena and the gates came down.
Mammoth["onBossFightStart"] = function(eventData)
    if (true == boss.isFightRunning or true == boss.isDead) then
        do return end;
    end

    log("[Mammoth] Fight started");
    boss.isFightRunning = true;
    showEnergyBar(boss.profile.energy);
    enterRoar(false);
end

Mammoth["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= boss.id or true == boss.isDead) then
        do return end;
    end

    -- Hit in the face: the tusks blocked it (WeaponStick, frontArmor). No damage, and it strikes back at once.
    if (true == eventData["blocked"]) then
        playSound("Block");
        if (true == boss.isFightRunning and (STATE_STALK == boss.state or STATE_BRAKE == boss.state)) then
            enterTusk();
        end
        do return end;
    end

    showEnergyBar(eventData["remainingEnergy"]);
    playSound("Hurt");

    -- A hit wakes it up, if the player got in some other way.
    if (false == boss.isFightRunning) then
        boss.isFightRunning = true;
        enterRoar(false);
    end

    -- Half the energy gone: the rage comes after the current action.
    if (false == boss.isRaging and eventData["remainingEnergy"] <= boss.profile.energy * config.rageEnergyFactor) then
        boss.ragePending = true;
    end

    -- The flinch: Damage_Light, only while it walks or stands dizzy. The state timers wait meanwhile, only the stun goes on.
    -- Attention: formerly every hit stopped every state. Hits in quick succession froze the turn and the buck, so the mammoth could be
    -- beaten almost to death without ever turning around. Turning, bucking and its attacks now go on (the heavy animal does not flinch).
    if (STATE_STALK == boss.state) then
        boss.flinchTimer = config.flinchTime;
        blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.08);
    elseif (STATE_STUNNED == boss.state) then
        blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.08);
        boss.flinchTimer = config.flinchTime;
    end

    -- A blow on the back (the cudgel swung in the direction the mammoth looks). After backHitsBeforeBuck of them it whips around
    -- and swipes with its tusks (whipAround). Not during the buck (the player on its back) and not during the charge.
    if (eventData["hitDirection"].x * getFacingSign() > 0 and false == boss.isVulnerable and STATE_BUCK ~= boss.state and STATE_CHARGE ~= boss.state) then
        boss.backHits = boss.backHits + 1;
        if (boss.backHits >= config.backHitsBeforeBuck) then
            whipAround();
        elseif (STATE_STALK == boss.state) then
            enterTurn(false);
        end
    end
end

Mammoth["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= boss.id) then
        do return end;
    end

    boss.isDead = true;
    boss.isFightRunning = false;
    boss.state = STATE_DEAD;
    GroundWave.stop(boss.wave);
    setVulnerable(false);
    setLoopSound(nil);
    if (nil ~= boss.rockSpawner) then
        boss.rockSpawner:setActivated(false);
    end
    boss.rockTimer = 0;
    showEnergyBar(0);
    boss.energyBarTimer = ENEMY_ENERGY_BAR_TIME;

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    playSound("Death");
    shakeCamera(config.crashShake);

    local ragDollComponent = boss.gameObject:getPhysicsRagDollComponentV2();
    ragDollComponent:setState("Ragdolling");
    -- ONE impulse, not the latched applyRequiredForceForVelocity. The heavy blow of the black belt throws further.
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * boss.profile.deathKnockbackHorizontal * knockbackFactor, boss.profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(boss.id, boss.profile.deathDeleteDelay);

    -- The fight is won: victory jingle and pose of the player, then the gates open (the way to the pedestal with the yellow key and back),
    -- see BOSS_VICTORY and VictoryState in PrehistoricLax.lua. Only the boss: a normal mammoth (MammothWild) has no gates.
    if (true == boss.profile.isBoss) then
        sendBossDefeated("Mammoth");
    end
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame.
---------------------------------------------------------------------------------------------------
Mammoth["update"] = function(dt)
    if (true == boss.isDead) then
        if (nil ~= boss.energyBarTimer and boss.energyBarTimer > 0) then
            boss.energyBarTimer = boss.energyBarTimer - dt;
            if (boss.energyBarTimer <= 0) then
                boss.energyBar:setActivated(false);
            end
        end
        do return end;
    end

    updateRockfall(dt);
    updateStompWave(dt);

    if (false == boss.isFightRunning) then
        -- No boss area: the player came into its arena, the fight starts like after the BossFightStartEvent.
        if (true == config.wakeOnApproach and nil ~= boss.player and true == isPlayerInArena()) then
            Mammoth["onBossFightStart"](nil);
            do return end;
        end
        drive(0);
        holdFacing();
        do return end;
    end

    -- The flinch of a landed hit: the state waits, only a running stun goes on.
    if (boss.flinchTimer > 0) then
        boss.flinchTimer = boss.flinchTimer - dt;
        drive(0);
        if (STATE_STUNNED == boss.state) then
            boss.stateTime = boss.stateTime + dt;
        end
        if (boss.flinchTimer <= 0) then
            boss.flinchTimer = 0;
            -- Back to the clip of the state it is in.
            if (STATE_STUNNED == boss.state) then
                blend(AnimationBlender.ANIM_ACTION_2, 0.2);
            elseif (STATE_TURN == boss.state and false == boss.isTurning) then
                blend(AnimationBlender.ANIM_IDLE_2, 0.2);
            elseif (STATE_TURN == boss.state and boss.facingDir > 0) then
                blend(AnimationBlender.ANIM_WALK_EAST, 0.2);
            elseif (STATE_TURN == boss.state) then
                blend(AnimationBlender.ANIM_WALK_WEST, 0.2);
            elseif (STATE_STALK == boss.state) then
                blend(AnimationBlender.ANIM_WALK_NORTH, 0.2);
            elseif (STATE_BUCK == boss.state) then
                blend(AnimationBlender.ANIM_ACTION_2, 0.2);
            else
                continueFight();
            end
        end
        do return end;
    end

    boss.stateTime = boss.stateTime + dt;

    -- Somebody standing on its back is thrown off. Not while it runs or is dizzy: there it is a free ride resp. the window.
    if (STATE_CHARGE ~= boss.state and STATE_STUNNED ~= boss.state and STATE_BUCK ~= boss.state and true == isPlayerOnBack()) then
        boss.onBackTime = boss.onBackTime + dt;
        if (boss.onBackTime >= config.onBackTime) then
            enterBuck();
            return;
        end
    else
        boss.onBackTime = 0;
    end

    -- The charge holds its direction, the turn steers itself, everything else keeps looking where it looks.
    if (STATE_TURN ~= boss.state and STATE_WINDUP ~= boss.state) then
        holdFacing();
    end

    local stateUpdate = STATE_UPDATES[boss.state];
    if (nil ~= stateUpdate) then
        stateUpdate(dt);
    end
end
