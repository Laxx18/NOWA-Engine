module("BalconyFan", package.seeall);
-- Scene: Level35

require("init");

-- The spectators on the balcony of Level35 (Pirates_Balcony_01_0, 10 m wide): PrehistoricEmma_0 and PrehistoricAgathe_0 cheer for Lax.
-- Each of them runs its own copy of this script (LuaScriptComponent, common script, like BrachioBoss.lua).
--
--   Follow  the x of the player in the arena (70 m) is mapped proportionally onto the balcony (10 m): player at the left wall of the
--           arena = spectator at the left end of the balcony. Only x is moved (Constraint Axis 0 0 1 holds z), by velocity, never by
--           position. Walking she turns to the side she walks to, Agathe walks slower than Emma, so she lags a bit behind.
--   Wave    is she (nearly) standing still, she turns to the viewer and waves: the cheering.
--   Break   now and then both stop following the player at the same time, turn to the viewer and wave (waveBreak* in COMMON).
--   Yeah    the player hits an enemy (EnemyHitEvent, not blocked) or kills it (EnemyDeadEvent): Yeah1 or Yeah2 by chance.
--           At a kill the fans with a jump clip jump for joy.
--   Oh      the player lost energy (the attribute Energy got smaller): Oh1, the fans stop waving a moment.
--   Gone    the boss is defeated (all heads of EnemyProfiles.BrachioBoss.bossGroup): whoever enters Level35 again finds the balcony
--           empty, the spectators are deleted in connect (Lax 2026-11-30). During the fight they stay until the level is left.
--
-- The sounds are SimpleSoundComponents named like the entries of yeahSounds / ohSounds (Name property, not the file name). They may sit on
-- any of the spectators: one reaction is chosen once for all of them (BALCONY_FANS_SHARED), and the spectator who has that sound plays it,
-- so it never plays twice. A sound that is not in the scene is skipped.

local COMMON =
{
    -- The balcony: its x (position of the game object) is the middle, balconyWidth wide. edgeMargin keeps the bodies off the ends.
    balconyName = "Pirates_Balcony_01_0",
    balconyWidth = 10.0,
    edgeMargin = 0.6,
    -- The arena of the player in x (70 m around the two gates Door_a_i_1 x 18.7 and Door_a_i_0 x 84.7).
    arenaMinX = 16.7,
    arenaMaxX = 86.7,
    -- Velocity towards the target x: (target - x) * followGain, at least minWalkSpeed, at most walkSpeed of the spectator (m/s).
    followGain = 2.5,
    minWalkSpeed = 0.5,
    -- Hysteresis: she starts walking when the target is farther than startWalkDistance, and stops closer than arriveDistance.
    startWalkDistance = 0.35,
    arriveDistance = 0.08,
    -- Slower than this (m/s) for waveDelay seconds: she waves (also when she is pressed against the end of the balcony).
    waveBelowSpeed = 0.25,
    waveDelay = 0.2,
    -- Turning (omega strength) and how much of the walking direction is turned towards the viewer (side view reads better).
    turnStrength = 10.0,
    keepFacingViewer = 0.35,
    blendTime = 0.25,
    -- Walk clip playback speed = speed / clipWalkSpeed of the spectator, clamped to this range.
    minClipSpeed = 0.6,
    maxClipSpeed = 1.5,
    -- The sounds (names of the SimpleSoundComponents) and how often at most (seconds).
    yeahSounds = { "Yeah1", "Yeah2" },
    ohSounds = { "Oh1" },
    yeahCooldown = 0.5,
    ohCooldown = 0.4,
    -- After an Oh the spectators stand idle this long (no waving).
    ohIdleTime = 1.0,
    -- The wave break: every waveBreakIntervalMin..waveBreakIntervalMax seconds all spectators stop following the player for
    -- waveBreakTime seconds and wave together (they follow the player most of the time, so they would hardly ever wave).
    waveBreakIntervalMin = 5.0,
    waveBreakIntervalMax = 10.0,
    waveBreakTime = 2.5
};

-- Per spectator (game object name). Clip names are found by name parts, exact name first (see findClip).
local FANS =
{
    PrehistoricEmma_0 =
    {
        walkSpeed = 2.2,
        clipWalkSpeed = 1.2,
        -- From this speed on she runs (if the mesh has a run clip), clipRunSpeed for its playback speed.
        runAboveSpeed = 1.7,
        clipRunSpeed = 2.5,
        idleClips = { "Girl 1 Idle", "Idle" },
        walkClips = { "Girl 1 Walk", "Walk" },
        runClips = { "Girl 1 Run", "Run" },
        waveClips = { "Girl 1 Wave", "Wave" },
        jumpClips = { "Girl 1 Jump Up1", "Jump" }
    },
    PrehistoricAgathe_0 =
    {
        walkSpeed = 1.3,
        clipWalkSpeed = 1.2,
        runAboveSpeed = nil,
        clipRunSpeed = 2.5,
        idleClips = { "Girl 2 Idle", "Idle" },
        walkClips = { "Girl 2 Walk", "Walk" },
        runClips = {},
        waveClips = { "Girl 2 Wave", "Wave" },
        jumpClips = {}
    }
};

-- Any other spectator that gets this script.
local DEFAULT_FAN =
{
    walkSpeed = 1.8,
    clipWalkSpeed = 1.2,
    runAboveSpeed = nil,
    clipRunSpeed = 2.5,
    idleClips = { "Idle" },
    walkClips = { "Walk" },
    runClips = {},
    waveClips = { "Wave" },
    jumpClips = {}
};

-- Everything of this spectator in one table (Lua 5.1: at most 60 upvalues per function).
local fan = {};
local clips = {};

BalconyFan = {}

---------------------------------------------------------------------------------------------------
-- Shared by all spectators (every one runs its own module, so a global of this module is NOT shared; _G is)
---------------------------------------------------------------------------------------------------

local function getShared()
    local shared = rawget(_G, "BALCONY_FANS_SHARED");
    if (nil == shared) then
        -- warmup: the first second after the start no Oh (the attributes of a save game may come in after the first update).
        shared = { fanIds = {}, fanCount = 0, leaderId = nil, serial = 0, reactions = {}, cooldowns = {}, lastEnergy = nil, warmup = 1.0,
                   waveSerial = 0, waveTimer = nil };
        rawset(_G, "BALCONY_FANS_SHARED", shared);
    end
    return shared;
end

local function pickRandom(list)
    if (nil == list or 0 == #list) then
        return nil;
    end
    return list[math.random(1, #list)];
end

-- Queues one reaction for all spectators ("hit", "kill" or "oh"). The sound is chosen here, once. Each spectator applies it in its update.
local function pushReaction(kind)
    local shared = getShared();
    local cooldownKey = "yeah";
    local cooldown = COMMON.yeahCooldown;
    local soundList = COMMON.yeahSounds;
    if ("oh" == kind) then
        cooldownKey = "oh";
        cooldown = COMMON.ohCooldown;
        soundList = COMMON.ohSounds;
    end
    if ((shared.cooldowns[cooldownKey] or 0) > 0) then
        do return end;
    end
    shared.cooldowns[cooldownKey] = cooldown;
    shared.serial = shared.serial + 1;
    shared.reactions[shared.serial] = { kind = kind, sound = pickRandom(soundList) };
    -- Only the last few are kept.
    shared.reactions[shared.serial - 16] = nil;
end

local function randomWaveInterval()
    return COMMON.waveBreakIntervalMin + math.random() * (COMMON.waveBreakIntervalMax - COMMON.waveBreakIntervalMin);
end

-- Only the leader (the first spectator) counts the cooldowns down, watches the energy of the player and starts the wave breaks, so it
-- happens once per frame.
local function updateLeader(dt)
    local shared = getShared();
    if (nil == shared.waveTimer) then
        shared.waveTimer = randomWaveInterval();
    end
    shared.waveTimer = shared.waveTimer - dt;
    if (shared.waveTimer <= 0) then
        shared.waveSerial = shared.waveSerial + 1;
        shared.waveTimer = COMMON.waveBreakTime + randomWaveInterval();
    end

    for key, value in pairs(shared.cooldowns) do
        if (value > 0) then
            shared.cooldowns[key] = value - dt;
        end
    end

    -- The player lost energy: any hit, fireball, trap. Healing (meat, monk, respawn) makes it bigger and is ignored.
    if (shared.warmup > 0) then
        shared.warmup = shared.warmup - dt;
    end
    local energyNow = getPlayerAttributeNumber("Energy");
    if (nil ~= energyNow) then
        if (shared.warmup <= 0 and nil ~= shared.lastEnergy and energyNow < shared.lastEnergy - 0.001) then
            pushReaction("oh");
        end
        shared.lastEnergy = energyNow;
    end
end

---------------------------------------------------------------------------------------------------
-- Animations
---------------------------------------------------------------------------------------------------

-- The first clip named exactly like one of the parts, else the first whose name contains one of them, else the fallback.
-- Exact first: "Girl 2 Walk" is also part of "Girl 2 Walk Backwards". An unknown clip name lets Ogre throw on the first blend.
local function findClip(clipNames, parts, fallback)
    for i = 1, #parts do
        for key, clipName in pairs(clipNames) do
            if (clipName == parts[i]) then
                return clipName;
            end
        end
    end
    for i = 1, #parts do
        for key, clipName in pairs(clipNames) do
            if (nil ~= string.find(string.lower(clipName), string.lower(parts[i]), 1, true)) then
                return clipName;
            end
        end
    end
    return fallback;
end

local function findClips()
    local clipNames = fan.animationBlender:getAllAvailableAnimationNames(true);
    local allNames = "";
    for key, clipName in pairs(clipNames) do
        allNames = allNames .. clipName .. ", ";
    end
    log("[BalconyFan] Clips of " .. fan.gameObject:getName() .. ": " .. allNames);

    local fanConfig = fan.config;
    clips.idle = findClip(clipNames, fanConfig.idleClips, nil);
    if (nil == clips.idle) then
        -- At least one clip must be there, else nothing is blended at all.
        for key, clipName in pairs(clipNames) do
            clips.idle = clipName;
            break;
        end
    end
    clips.walk = findClip(clipNames, fanConfig.walkClips, clips.idle);
    clips.run = findClip(clipNames, fanConfig.runClips, nil);
    clips.wave = findClip(clipNames, fanConfig.waveClips, clips.idle);
    clips.jump = findClip(clipNames, fanConfig.jumpClips, nil);
end

local function playClip(clipName, loop, speed)
    if (nil == clipName or nil == fan.animationBlender) then
        do return end;
    end
    if (fan.clip ~= clipName or fan.clipLoop ~= loop) then
        fan.clip = clipName;
        fan.clipLoop = loop;
        fan.animationBlender:blend6(clipName, AnimationBlender.BLEND_WHILE_ANIMATING, COMMON.blendTime, loop);
    end
    local clipSpeed = speed or 1.0;
    if (fan.clipSpeed ~= clipSpeed) then
        fan.clipSpeed = clipSpeed;
        fan.animationBlender:setAnimationSpeed(clipSpeed);
    end
end

---------------------------------------------------------------------------------------------------
-- Moving (velocity and omega are latched by the physics: both are set every frame, never the position)
---------------------------------------------------------------------------------------------------

-- The horizontal velocity is latched, the vertical one is left to gravity (like drive in AgatheLevel27.lua). z stays 0 (Constraint Axis).
local function drive(velocityX)
    fan.physics:applyRequiredForceForVelocity(Vector3(velocityX, math.min(fan.physics:getVelocity().y, 0), 0));
    if (fan.physics:getVelocity().y < -0.1) then
        fan.physics:setVerticalLatchFree();
    end
end

-- Turns around the up axis to the given direction (x/z), from her 'Default Direction'.
local function faceDirection(direction)
    local defaultDirection = fan.gameObject:getDefaultDirection();
    local yaw = math.atan2(direction.x, direction.z) - math.atan2(defaultDirection.x, defaultDirection.z);
    fan.physics:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), COMMON.turnStrength);
end

-- Left (-1) or right (+1), a bit of her scene direction keeps her half turned towards the viewer.
local function faceSide(side)
    local homeDirection = fan.homeDirection;
    faceDirection(Vector3(side + homeDirection.x * COMMON.keepFacingViewer, 0, homeDirection.z * COMMON.keepFacingViewer));
end

-- Where on the balcony she belongs: the x of the player in the arena, proportionally.
local function getTargetX()
    local playerX = fan.player:getPosition().x;
    local fraction = (playerX - COMMON.arenaMinX) / (COMMON.arenaMaxX - COMMON.arenaMinX);
    fraction = math.max(0, math.min(1, fraction));
    return fan.minX + fraction * (fan.maxX - fan.minX);
end

---------------------------------------------------------------------------------------------------
-- Reactions
---------------------------------------------------------------------------------------------------

local function playSound(name)
    if (nil == name) then
        do return end;
    end
    local sound = fan.gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        -- Off and on again, so a one-shot restarts.
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function applyReactions()
    local shared = getShared();
    while (fan.lastSerial < shared.serial) do
        fan.lastSerial = fan.lastSerial + 1;
        local reaction = shared.reactions[fan.lastSerial];
        if (nil ~= reaction) then
            playSound(reaction.sound);
            if ("oh" == reaction.kind) then
                fan.ohTimer = COMMON.ohIdleTime;
                fan.jumping = false;
            elseif ("kill" == reaction.kind and nil ~= clips.jump and false == fan.walking) then
                fan.jumping = true;
                playClip(clips.jump, false, 1.0);
            end
        end
    end
end

---------------------------------------------------------------------------------------------------
-- Script
---------------------------------------------------------------------------------------------------

BalconyFan["connect"] = function(gameObject)
    fan = {};
    clips = {};

    -- The fight is over (also from a save game): the show is over too, she went home.
    if (true == isBossGroupDefeated(EnemyProfiles.BrachioBoss)) then
        local spectator = AppStateManager:getGameObjectController():castGameObject(gameObject);
        log("[BalconyFan] Boss defeated, " .. spectator:getName() .. " left the balcony");
        AppStateManager:getGameObjectController():deleteGameObject(spectator:getId());
        do return end;
    end

    fan.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    fan.id = fan.gameObject:getId();
    fan.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    fan.physics = fan.gameObject:getPhysicsActiveComponent();
    fan.config = FANS[fan.gameObject:getName()] or DEFAULT_FAN;
    fan.walking = false;
    fan.jumping = false;
    fan.slowTime = 0;
    fan.ohTimer = 0;
    fan.waveBreak = 0;
    fan.clip = nil;
    fan.clipLoop = nil;
    fan.clipSpeed = nil;

    -- Her direction from the scene (towards the viewer): she waves in it.
    local homeDirection = fan.gameObject:getOrientation() * fan.gameObject:getDefaultDirection();
    fan.homeDirection = Vector3(homeDirection.x, 0, homeDirection.z);

    -- The ends of the balcony. Without the balcony: her start x +- half the width.
    local centerX = fan.gameObject:getPosition().x;
    local balcony = AppStateManager:getGameObjectController():getGameObjectFromName(COMMON.balconyName);
    if (nil ~= balcony) then
        centerX = balcony:getPosition().x;
    else
        log("[BalconyFan] No balcony " .. COMMON.balconyName .. " in the scene, " .. fan.gameObject:getName() .. " walks around her start x");
    end
    local halfWidth = math.max(0, COMMON.balconyWidth * 0.5 - COMMON.edgeMargin);
    fan.minX = centerX - halfWidth;
    fan.maxX = centerX + halfWidth;

    fan.animationBlender = fan.gameObject:getAnimationComponentV2():getAnimationBlender();
    findClips();
    playClip(clips.wave, true, 1.0);

    local shared = getShared();
    if (nil == shared.fanIds[fan.id]) then
        shared.fanIds[fan.id] = true;
        shared.fanCount = shared.fanCount + 1;
    end
    if (nil == shared.leaderId) then
        shared.leaderId = fan.id;
    end
    -- Old reactions (of an earlier run) are not played again.
    fan.lastSerial = shared.serial;
    fan.waveSeen = shared.waveSerial;

    fan.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, BalconyFan["onEnemyHit"]);
    fan.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, BalconyFan["onEnemyDead"]);
end

BalconyFan["disconnect"] = function()
    if (nil ~= fan.enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(fan.enemyHitListenerId);
    end
    if (nil ~= fan.enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(fan.enemyDeadListenerId);
    end

    local shared = getShared();
    if (nil ~= fan.id and true == shared.fanIds[fan.id]) then
        shared.fanIds[fan.id] = nil;
        shared.fanCount = math.max(0, shared.fanCount - 1);
        if (shared.leaderId == fan.id) then
            shared.leaderId = nil;
            for id, present in pairs(shared.fanIds) do
                shared.leaderId = id;
                break;
            end
        end
        -- The last one is gone (simulation stopped or scene left): the next run starts fresh.
        if (0 == shared.fanCount) then
            rawset(_G, "BALCONY_FANS_SHARED", nil);
        end
    end
    fan = {};
    clips = {};
end

-- A blow that hit (not one blocked by armor or a shielded brachio head in its pit).
BalconyFan["onEnemyHit"] = function(eventData)
    if (nil == fan.gameObject or true == eventData["blocked"]) then
        do return end;
    end
    pushReaction("hit");
end

BalconyFan["onEnemyDead"] = function(eventData)
    if (nil == fan.gameObject) then
        do return end;
    end
    pushReaction("kill");
end

BalconyFan["update"] = function(dt)
    if (nil == fan.gameObject or nil == fan.player or nil == fan.physics) then
        do return end;
    end

    if (getShared().leaderId == fan.id) then
        updateLeader(dt);
    end
    applyReactions();

    if (fan.ohTimer > 0) then
        fan.ohTimer = fan.ohTimer - dt;
    end

    -- A new wave break (started by the leader for all).
    local shared = getShared();
    if (fan.waveSeen ~= shared.waveSerial) then
        fan.waveSeen = shared.waveSerial;
        fan.waveBreak = COMMON.waveBreakTime;
    end

    -- The wave break: stand, turn to the viewer and wave. A jump for joy after a kill still runs to its end, after an Oh she stands idle.
    if (fan.waveBreak > 0) then
        fan.waveBreak = fan.waveBreak - dt;
        fan.walking = false;
        fan.slowTime = COMMON.waveDelay;
        drive(0);
        faceDirection(fan.homeDirection);
        if (true == fan.jumping and false == fan.animationBlender:isComplete()) then
            do return end;
        end
        fan.jumping = false;
        if (fan.ohTimer > 0) then
            playClip(clips.idle, true, 1.0);
        else
            playClip(clips.wave, true, 1.0);
        end
        do return end;
    end

    -- Walk or stand (hysteresis, so she does not twitch around the target).
    local deltaX = getTargetX() - fan.gameObject:getPosition().x;
    if (false == fan.walking and math.abs(deltaX) > COMMON.startWalkDistance) then
        fan.walking = true;
        fan.jumping = false;
    elseif (true == fan.walking and math.abs(deltaX) < COMMON.arriveDistance) then
        fan.walking = false;
    end

    local side = 1;
    if (deltaX < 0) then
        side = -1;
    end

    if (true == fan.walking) then
        local speed = math.max(COMMON.minWalkSpeed, math.min(fan.config.walkSpeed, math.abs(deltaX) * COMMON.followGain));
        drive(side * speed);
    else
        drive(0);
    end

    -- What the body really does decides the clip: too slow = waving.
    local measuredSpeed = math.abs(fan.physics:getVelocity().x);
    if (measuredSpeed < COMMON.waveBelowSpeed) then
        fan.slowTime = fan.slowTime + dt;
    else
        fan.slowTime = 0;
    end

    if (fan.slowTime < COMMON.waveDelay) then
        faceSide(side);
        if (nil ~= clips.run and nil ~= fan.config.runAboveSpeed and measuredSpeed >= fan.config.runAboveSpeed) then
            playClip(clips.run, true, math.max(COMMON.minClipSpeed, math.min(COMMON.maxClipSpeed, measuredSpeed / fan.config.clipRunSpeed)));
        else
            playClip(clips.walk, true, math.max(COMMON.minClipSpeed, math.min(COMMON.maxClipSpeed, measuredSpeed / fan.config.clipWalkSpeed)));
        end
        do return end;
    end

    -- Standing: towards the viewer.
    faceDirection(fan.homeDirection);

    -- The jump for joy after a kill runs to its end.
    if (true == fan.jumping) then
        if (false == fan.animationBlender:isComplete()) then
            do return end;
        end
        fan.jumping = false;
    end

    if (fan.ohTimer > 0) then
        playClip(clips.idle, true, 1.0);
    else
        playClip(clips.wave, true, 1.0);
    end
end
