module("DarkMachine", package.seeall);
-- Scene: Level39

require("init");

---------------------------------------------------------------------------------------------------
-- DarkMachine: Luizius' day/night machine in Level39 (TagName "DarkMachine", values and lines in DARK_MACHINE in init.lua).
--
--   1. Day. The first HeavyBrick of the scene that crumbles (strong cudgel) starts the sequence. With the weak cudgel the bricks stay.
--   2. Sequence: the player can not move. The camera glides to the machine (VIEW.panTime), only then Luizius (hidden until now) flies in on
--      his NodeTrackComponent "FlyInNodeTrack", plays "fixing" in front of the wheel, the wheel turns (its TransformComponent, ReferenceId =
--      id of this machine) with the squeak, the world gets dark (AtmosphereComponent of the GameCamera runs to DARK_MACHINE.nightTime, the
--      background with it), Luizius mocks Lax (DARK_MACHINE.luiziusLines, his SpeechBubbleComponent), laughs (sound "Laugh", sound file
--      DARK_MACHINE.laughSoundName) and flies away on "LeaveNodeTrack". Flag DARK_MACHINE.darkenedFlag.
--   3. Dark. The invisible wall (DARK_MACHINE.wallName) closes the way down to Level40, near it Lax says he is afraid of the dark.
--   4. 'Use' in front of the machine (CLICK2POINT_INTERACTIONS.DarkMachine -> performAction "useDarkMachine" in PrehistoricLax.lua ->
--      onDarkMachineUse here): Lax turns to the machine and says DARK_MACHINE.lightLine ("There will be light! Haha"), then he turns the
--      wheel with both arms (WheelState in PrehistoricLax.lua, clip "Boy 1 Turn Wheel"), the wheel turns back, the day comes back, the wall
--      is deleted. Flag DARK_MACHINE.restoredFlag: light for ever, Luizius never comes again.
-- A scene load in the middle of it: darkened and not restored = dark at once (no sequence again), restored = day, wall gone.
--
-- Needs: this script on the machine (category PointOfInterest, TagName DarkMachine), SimpleSoundComponent "Squeak" on the machine
-- (SqueakyWheel.wav, RelativeToListener is switched off here: with it the position of the machine counted as distance from the listener,
-- the squeak was far away and not heard). Luizius needs a SpeechBubbleComponent for his mocking (without it he only laughs). The wheel game object with a deactivated TransformComponent (rotation around its axle) whose ReferenceId is the id
-- of the machine. "Luizius" (Mage1.mesh) with AnimationComponentV2, NodeTrackComponents "FlyInNodeTrack" and "LeaveNodeTrack" (both
-- deactivated) and SimpleSoundComponents "Laugh" (Laugh.ogg) and "Whoosh". The GameCamera with AtmosphereComponent (Enable Sky false) and
-- WorkspaceBackgroundComponent. The invisible wall: a static physics game object, not visible.
---------------------------------------------------------------------------------------------------

-- Lax 2026-12-04: the camera stayed on Lax (nothing of the sequence was seen), it did not get really dark (the auto exposure of HDR
-- brightened the dark frame again) and the squeak was hardly heard (one short play). Tune values of this file:
local VIEW =
{
    -- The follow camera of the player pans to this point next to the machine (offset from the machine, x/y) while Luizius is at work ...
    lookOffsetX = 2.0,
    lookOffsetY = 1.0,
    -- ... and zooms out this much (1 = normal, bigger = farther away), blended in this many seconds.
    zoom = 1.35,
    zoomTime = 1.0,
    -- HDR at night: the auto exposure may brighten the dark frame at most this much (log units, the HdrEffectComponent default is 2.5),
    -- and the exposure goes down by this. Both follow the darkness, day = the values of the HdrEffectComponent of the GameCamera.
    -- Lax 2026-12-04: -1.0 / 1.5 was pitch black. Darker = smaller nightMaxAutoExposure / bigger nightExposureDrop.
    -- Lax 2026-12-07: 1.5 / 1.0 was far too dark, without the helmet lamp no chance. Brighter: moon light, the level must stay playable.
    -- Lax 2026-12-07: 2.2 / 0.5 too bright.
    nightMaxAutoExposure = 1.2,
    nightExposureDrop = 0.65,
    -- At most this many seconds the camera waits for Luizius to fly away (end of his LeaveNodeTrack).
    leaveTimeout = 8.0,
    -- Lax 2026-12-07: the camera jumped to the machine at once (a big offset change, the follow smoothing catches it up in a few frames).
    -- Now the offset itself glides there (ease in / out) in panTime seconds, also back to the player. Luizius only starts after the pan.
    panTime = 1.6,
    -- Luizius becomes visible this long after his FlyInNodeTrack started: the first frame he still stood at his editor place and jumped
    -- to the start of the track.
    showDelay = 0.1,
    -- Lax 2026-12-07: at the end of his FlyInNodeTrack he looked away from the camera (AutoOrientation: the direction of the track). While
    -- he mocks and laughs he turns to the camera with this speed.
    faceCameraSpeed = 6.0
};

local machine = nil;
local player = nil;
local playerController = nil;
local luizius = nil;
local luiziusBlender = nil;
local atmosphere = nil;
local background = nil;
local hdr = nil;
local hdrDayMaxAutoExposure = nil;
local hdrDayExposure = nil;
-- Darkness the HDR values were written for last, see applyBackground.
local lastHdrDarkness = nil;
local HDR_STEP = 0.02;
local followCamera = nil;
local cameraDayOffset = nil;
-- The glide of the camera offset: { from, to, time }, nil = no glide.
local cameraPan = nil;
local luiziusShown = false;
local luiziusBubble = nil;
local heavyBricks = {};

-- "day", "panning", "flyIn", "fixing", "turning", "taunting", "laughing", "leaving", "dark", "preparing", "restoring", "restored"
local phase = "day";
local phaseTimer = 0;
-- Progress of the darkness: 0 = day, 1 = night. Drives the background brightness.
local darkness = 0;
local wallTalkTimer = 0;
-- Seconds Luizius mocks Lax before he laughs (phase "taunting").
local tauntTime = 0;
local isLocked = false;

DarkMachine = {}

local function getController()
    return AppStateManager:getGameObjectController();
end

local function playerSays(lines)
    -- Published by PrehistoricLax.lua (its module functions are not global for other modules).
    if (nil ~= _G.playerSayLines) then
        _G.playerSayLines(lines);
    else
        log("[DarkMachine] playerSayLines missing: " .. tostring(lines[1]));
    end
end

local function playSound(gameObject, name)
    if (nil == gameObject) then
        do return end;
    end
    local sound = gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function lockPlayer(lock)
    if (nil == playerController or lock == isLocked) then
        do return end;
    end
    isLocked = lock;
    playerController:lockMovement("darkMachine", lock);
    -- Lax stays in the walking state while he is held: no boredom acts during the sequence (BoredState in PrehistoricLax.lua).
    if (nil ~= _G.setBoredomBlocked) then
        _G.setBoredomBlocked("darkMachine", lock);
    end
end

local function blendLuizius(animationId, loop)
    if (nil == luiziusBlender or false == luiziusBlender:hasAnimation(animationId)) then
        do return end;
    end
    luiziusBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, loop);
end

-- Registers only the clips Mage1.mesh has (an unknown name lets Ogre throw on the blend).
local function registerLuiziusAnimations()
    if (nil == luizius or nil == luizius:getAnimationComponentV2()) then
        do return end;
    end
    luiziusBlender = luizius:getAnimationComponentV2():getAnimationBlender();
    local available = {};
    local clipNames = luiziusBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end
    local clips =
    {
        { AnimationBlender.ANIM_IDLE_1, DARK_MACHINE.clipIdle },
        { AnimationBlender.ANIM_ACTION_1, DARK_MACHINE.clipFixing },
        { AnimationBlender.ANIM_LAUGH, DARK_MACHINE.clipLaugh },
        { AnimationBlender.ANIM_CAST_SPELL_1, DARK_MACHINE.clipCast }
    };
    for i = 1, #clips do
        if (true == available[clips[i][2]]) then
            luiziusBlender:registerAnimation(clips[i][1], clips[i][2]);
        else
            log("[DarkMachine] Luizius has no clip " .. clips[i][2]);
        end
    end
end


-- The background and the HDR exposure follow the darkness (the AtmosphereComponent does the light and the ambient). Without the HDR
-- part the auto exposure brightened the dark frame again, it never got really dark.
local function applyBackground()
    if (nil ~= background) then
        background:setBackgroundBrightness(1.0 + (DARK_MACHINE.darkBackgroundBrightness - 1.0) * darkness);
    end
    -- Attention: every HDR setter is an enqueueAndWait on the render thread. Called every frame during the dusk it gave hitches, so it is
    -- only written when the darkness changed by HDR_STEP (and always exactly at 0 and 1).
    if (nil ~= hdr and nil ~= hdrDayMaxAutoExposure) then
        if (nil == lastHdrDarkness or math.abs(darkness - lastHdrDarkness) >= HDR_STEP or ((0.0 == darkness or 1.0 == darkness) and darkness ~= lastHdrDarkness)) then
            lastHdrDarkness = darkness;
            hdr:setMaxAutoExposure(hdrDayMaxAutoExposure + (VIEW.nightMaxAutoExposure - hdrDayMaxAutoExposure) * darkness);
            hdr:setExposure(hdrDayExposure - VIEW.nightExposureDrop * darkness);
        end
    end
end

-- The follow camera of the player looks at the machine (true) or at the player again (false). Only x/y of the offset change. The offset
-- glides there in VIEW.panTime (updateCameraPan), instant = at once (disconnect).
local function lookAtMachine(look, instant)
    if (nil == followCamera or nil == machine or nil == player) then
        do return end;
    end
    local target = nil;
    if (true == look) then
        if (nil == cameraDayOffset) then
            cameraDayOffset = followCamera:getOffsetPosition();
        end
        local machinePosition = machine:getPosition();
        local playerPosition = player:getPosition();
        target = Vector3(machinePosition.x + VIEW.lookOffsetX - playerPosition.x, machinePosition.y + VIEW.lookOffsetY - playerPosition.y, cameraDayOffset.z);
        followCamera:setZoom(VIEW.zoom, VIEW.panTime);
    elseif (nil ~= cameraDayOffset) then
        target = cameraDayOffset;
        followCamera:setZoom(1.0, VIEW.panTime);
        cameraDayOffset = nil;
    end
    if (nil == target) then
        do return end;
    end
    if (true == instant) then
        cameraPan = nil;
        followCamera:setOffsetPosition(target);
        do return end;
    end
    cameraPan = { from = followCamera:getOffsetPosition(), to = target, time = 0 };
end

-- Every frame: the offset glides (smoothstep) from 'from' to 'to'.
local function updateCameraPan(dt)
    if (nil == cameraPan or nil == followCamera) then
        do return end;
    end
    cameraPan.time = cameraPan.time + dt;
    local t = math.min(1.0, cameraPan.time / VIEW.panTime);
    local eased = t * t * (3.0 - 2.0 * t);
    followCamera:setOffsetPosition(cameraPan.from + (cameraPan.to - cameraPan.from) * eased);
    if (t >= 1.0) then
        cameraPan = nil;
    end
end

-- Luizius mocks Lax (his speech bubble). Returns the seconds it takes, 0 without a bubble.
local function luiziusSays(lines)
    if (nil == luiziusBubble or nil == lines or 0 == #lines) then
        return 0;
    end
    local total = 0;
    luiziusBubble:setActivated(false);
    luiziusBubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        luiziusBubble:setCaptionAt(i - 1, lines[i]);
        luiziusBubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i]));
        total = total + speechDurationFor(lines[i]);
    end
    luiziusBubble:restartSequence();
    luiziusBubble:setActivated(true);
    return total + 0.3;
end

-- Luizius turns to the camera (no physics, so his node is turned directly, like EmmaLevel5.lua).
local function faceLuiziusToCamera(dt)
    if (nil == luizius) then
        do return end;
    end
    local camera = getController():getGameObjectFromName(DARK_MACHINE.cameraName);
    if (nil == camera) then
        do return end;
    end
    local delta = camera:getPosition() - luizius:getPosition();
    local direction = Vector3(delta.x, 0, delta.z);
    if (math.abs(delta.x) + math.abs(delta.z) < 0.01) then
        do return end;
    end
    local orientation = MathHelper:faceDirectionSlerp(luizius:getOrientation(), direction, luizius:getDefaultDirection(), dt, VIEW.faceCameraSpeed);
    luizius:getSceneNode():setOrientation(orientation);
end

-- The squeak runs as long as the wheel turns (looped), not just once.
local function setSqueak(on)
    if (nil == machine) then
        do return end;
    end
    local sound = machine:getSimpleSoundComponentFromName("Squeak");
    if (nil == sound) then
        log("[DarkMachine] No SimpleSoundComponent 'Squeak' on the machine");
        do return end;
    end
    sound:setActivated(false);
    if (true == on) then
        -- Relative to the listener the position of the machine (far from 0,0,0) was taken as the distance to the listener: not heard.
        sound:setRelativeToListener(false);
        sound:setLoop(true);
        sound:setActivated(true);
        -- Diagnostic: if this line is in the log but nothing is heard, the file itself does not load (see "SqueakyWheel" / "wav" in the log).
        log("[DarkMachine] Squeak on: " .. sound:getSoundName() .. " volume " .. tostring(sound:getVolume()));
    end
end

-- The wheel turns while its TransformComponent is active (ReferenceId = id of the machine).
local function setWheelTurning(turning)
    getController():activateGameObjectComponentsFromReferenceId(machine:getId(), turning);
    setSqueak(turning);
end

-- The compass direction of the sun (DARK_MACHINE.sunAzimuth, degrees) in radians for AtmosphereComponent:setAzimuth.
-- Lax 2026-12-07: in the editor the shadows were fine, in play everything lay in shadow. The AtmosphereComponent turns the SunLight while
-- the game runs: with azimuth 0 the sun only moves in the x-y plane, at 12:00 it stands straight above. The ceilings then shadow every floor
-- below them and the walls facing the camera get no direct light. dayTime + sunAzimuth give the editor direction -1 -1 -1 back.
local function getSunAzimuth()
    return math.rad(DARK_MACHINE.sunAzimuth);
end

-- Day or night at once, without running the time (scene load).
local function setTimeAt(isNight)
    if (nil ~= atmosphere) then
        atmosphere:setTimeMultiplicator(0.0);
        atmosphere:setAzimuth(getSunAzimuth());
        if (true == isNight) then
            atmosphere:setStartTime(DARK_MACHINE.nightTime);
        else
            atmosphere:setStartTime(DARK_MACHINE.dayTime);
        end
    end
    if (true == isNight) then
        darkness = 1.0;
    else
        darkness = 0.0;
    end
    applyBackground();
end

-- Lets the time of the AtmosphereComponent run forwards over 'distance' (normalized time of the component) in 'seconds'.
-- The component turns the azimuth of the sun with the time (by the same distance). towardsDay: the run starts that much before
-- sunAzimuth, so the sun arrives exactly at the day direction and setTimeAt(false) at the end does not jump.
local function runTime(distance, seconds, towardsDay)
    if (nil ~= atmosphere) then
        if (true == towardsDay) then
            atmosphere:setAzimuth(getSunAzimuth() - distance);
        else
            atmosphere:setAzimuth(getSunAzimuth());
        end
        atmosphere:setTimeMultiplicator(distance / seconds);
    end
end

-- Lax in front of the machine: WheelState in PrehistoricLax.lua (published via _G, its module functions are not global for other modules).
local function playerStartWheel()
    if (nil ~= _G.startWheelTurn) then
        _G.startWheelTurn(machine);
    end
end

local function playerTurnWheel(turning)
    if (nil ~= _G.setWheelTurning) then
        _G.setWheelTurning(turning);
    end
end

local function playerStopWheel()
    if (nil ~= _G.stopWheelTurn) then
        _G.stopWheelTurn();
    end
end

local function deleteWall()
    local wall = getController():getGameObjectFromName(DARK_MACHINE.wallName);
    if (nil ~= wall) then
        getController():deleteGameObject(wall:getId());
    end
end

local function hideLuizius()
    if (nil ~= luizius) then
        luizius:setVisible(false);
    end
end

-- The first crumbled HeavyBrick of the scene starts the sequence.
local function isAnyHeavyBrickCrumbled()
    for i = 1, #heavyBricks do
        local brick = getController():getGameObjectFromId(heavyBricks[i]);
        if (nil == brick) then
            return true;
        end
        local crumble = brick:getPhysicsCrumbleComponent();
        if (nil ~= crumble and true == crumble:isCrumbled()) then
            return true;
        end
    end
    return false;
end

-- A HeavyBrick has the TagName or the category HeavyBrick (same rule as isHeavyBrick in WeaponStick.lua).
local function collectHeavyBricks()
    heavyBricks = {};
    local known = {};
    local function addFrom(list)
        -- The table from C++ starts at index 0: pairs, not '#'.
        for key, brick in pairs(list) do
            local gameObject = getController():castGameObject(brick);
            if (nil ~= gameObject and nil ~= gameObject:getPhysicsCrumbleComponent() and nil == known[gameObject:getId()]) then
                known[gameObject:getId()] = true;
                heavyBricks[#heavyBricks + 1] = gameObject:getId();
            end
        end
    end
    addFrom(getController():getGameObjectsFromTagName("HeavyBrick"));
    addFrom(getController():getGameObjectsFromCategory("HeavyBrick"));
end

local function setPhase(newPhase)
    log("[DarkMachine] Phase " .. phase .. " -> " .. newPhase);
    phase = newPhase;
    phaseTimer = 0;
end

local function startSequence()
    -- Darkened from now on: a scene change in the middle of it does not start it again.
    setWorldFlag(DARK_MACHINE.darkenedFlag);
    lockPlayer(true);
    -- First the camera glides to the machine, Luizius comes afterwards (see "panning" in update).
    lookAtMachine(true);
    setPhase("panning");
end

local function startFlyIn()
    setPhase("flyIn");
    luiziusShown = false;
    if (nil == luizius) then
        -- Without Luizius the machine turns by itself.
        setPhase("turning");
        setWheelTurning(true);
        runTime(DARK_MACHINE.darkenDistance, DARK_MACHINE.darkenTime, false);
        do return end;
    end
    blendLuizius(AnimationBlender.ANIM_IDLE_1, true);
    playSound(luizius, "Whoosh");
    local flyIn = luizius:getNodeTrackComponentFromName("FlyInNodeTrack");
    if (nil == flyIn) then
        luizius:setVisible(true);
        luiziusShown = true;
        setPhase("fixing");
        blendLuizius(AnimationBlender.ANIM_ACTION_1, false);
        do return end;
    end
    flyIn:reactOnEndOfPathReached(function(trackedGameObject)
        if ("flyIn" == phase) then
            setPhase("fixing");
            blendLuizius(AnimationBlender.ANIM_ACTION_1, false);
        end
    end);
    flyIn:setActivated(true);
end

-- Luizius is gone: camera and control back to the player.
local function endSequence()
    lockPlayer(false);
    lookAtMachine(false);
    setPhase("dark");
    playerSays(DARK_MACHINE.darkLines);
end

local function finishDarkening()
    if (nil ~= luiziusBubble) then
        luiziusBubble:setActivated(false);
    end
    setTimeAt(true);
    setWheelTurning(false);
    if (nil ~= luizius) then
        local leave = luizius:getNodeTrackComponentFromName("LeaveNodeTrack");
        if (nil ~= leave) then
            -- The camera stays at the machine until he has flown away, see "leaving" in update (with a time limit).
            setPhase("leaving");
            leave:reactOnEndOfPathReached(function(trackedGameObject)
                hideLuizius();
                if ("leaving" == phase) then
                    endSequence();
                end
            end);
            playSound(luizius, "Whoosh");
            leave:setActivated(true);
            do return end;
        end
        hideLuizius();
    end
    endSequence();
end

-- Called by performAction "useDarkMachine" (PrehistoricLax.lua).
local function onUse(pointOfInterest)
    if ("dark" == phase) then
        -- First he turns to the machine and says his line, the wheel only turns afterwards (see "preparing" in update).
        lockPlayer(true);
        setPhase("preparing");
        playerStartWheel();
        playerSays({ DARK_MACHINE.lightLine });
    elseif ("day" == phase) then
        playerSays(DARK_MACHINE.useDayLines);
    elseif ("restored" == phase) then
        playerSays(DARK_MACHINE.useRestoredLines);
    end
end

DarkMachine["connect"] = function(gameObject)
    machine = getController():castGameObject(gameObject);
    player = getController():getGameObjectFromName(PLAYER_NAME);
    playerController = nil;
    if (nil ~= player) then
        playerController = player:getPlayerControllerJumpNRunComponent();
    end
    luizius = getController():getGameObjectFromName(DARK_MACHINE.luiziusName);
    luiziusBlender = nil;
    registerLuiziusAnimations();
    hideLuizius();
    luiziusShown = false;
    luiziusBubble = nil;
    if (nil ~= luizius) then
        luiziusBubble = luizius:getSpeechBubbleComponent();
        if (nil ~= luiziusBubble) then
            luiziusBubble:setActivated(false);
            luiziusBubble:setKeepCaption(false);
            -- Lax 2026-12-07: the bubble was missing. In the scene its OffsetOrientation is 0 180 0: on top of the billboard rotation that
            -- turned it around, only its back faced the camera (not drawn). The other speakers (Emma, Agathe, the elder) have 0 0 0.
            luiziusBubble:setOffsetOrientation(Vector3(0, 0, 0));
            local cameraForBubble = getController():getGameObjectFromName(DARK_MACHINE.cameraName);
            if (nil ~= cameraForBubble) then
                luiziusBubble:setOrientationTargetId(cameraForBubble:getId());
            end
        else
            log("[DarkMachine] Luizius has no SpeechBubbleComponent: he only laughs");
        end
        -- The laugh of Lax' own recording (DARK_MACHINE.laughSoundName) instead of the file in the scene.
        local laugh = luizius:getSimpleSoundComponentFromName("Laugh");
        if (nil ~= laugh and nil ~= DARK_MACHINE.laughSoundName and laugh:getSoundName() ~= DARK_MACHINE.laughSoundName) then
            laugh:setSoundName(DARK_MACHINE.laughSoundName);
        end
    end

    atmosphere = nil;
    background = nil;
    hdr = nil;
    hdrDayMaxAutoExposure = nil;
    hdrDayExposure = nil;
    lastHdrDarkness = nil;
    local camera = getController():getGameObjectFromName(DARK_MACHINE.cameraName);
    if (nil ~= camera) then
        atmosphere = camera:getAtmosphereComponent();
        background = camera:getWorkspaceBackgroundComponent();
        hdr = camera:getHdrEffectComponent();
        if (nil ~= hdr) then
            hdrDayMaxAutoExposure = hdr:getMaxAutoExposure();
            hdrDayExposure = hdr:getExposure();
        else
            log("[DarkMachine] No HdrEffectComponent on " .. DARK_MACHINE.cameraName .. ": the auto exposure is not limited at night");
        end
    end

    followCamera = nil;
    cameraDayOffset = nil;
    cameraPan = nil;
    if (nil ~= player) then
        followCamera = player:getCameraBehaviorFollow2DComponent();
    end

    isLocked = false;
    wallTalkTimer = 0;
    phaseTimer = 0;
    collectHeavyBricks();
    setWheelTurning(false);

    if (true == isWorldFlagSet(DARK_MACHINE.restoredFlag)) then
        phase = "restored";
        setTimeAt(false);
        deleteWall();
    elseif (true == isWorldFlagSet(DARK_MACHINE.darkenedFlag)) then
        phase = "dark";
        setTimeAt(true);
    else
        phase = "day";
        setTimeAt(false);
    end
    log("[DarkMachine] Connect, phase " .. phase .. ", heavy bricks: " .. tostring(#heavyBricks));

    _G.onDarkMachineUse = onUse;
end

DarkMachine["disconnect"] = function()
    if ("preparing" == phase or "restoring" == phase) then
        playerStopWheel();
    end
    lockPlayer(false);
    lookAtMachine(false, true);
    setSqueak(false);
    if (nil ~= luiziusBubble) then
        luiziusBubble:setActivated(false);
    end
    luiziusBubble = nil;
    -- The HDR material is the same in every scene: the night exposure must not go with the player into the next one.
    if (nil ~= hdr and nil ~= hdrDayMaxAutoExposure) then
        hdr:setMaxAutoExposure(hdrDayMaxAutoExposure);
        hdr:setExposure(hdrDayExposure);
    end
    hdr = nil;
    hdrDayMaxAutoExposure = nil;
    hdrDayExposure = nil;
    lastHdrDarkness = nil;
    followCamera = nil;
    cameraDayOffset = nil;
    _G.onDarkMachineUse = nil;
    machine = nil;
    player = nil;
    playerController = nil;
    luizius = nil;
    luiziusBlender = nil;
    atmosphere = nil;
    background = nil;
    heavyBricks = {};
end

DarkMachine["update"] = function(dt)
    if (nil == machine or nil == player) then
        do return end;
    end

    phaseTimer = phaseTimer + dt;
    updateCameraPan(dt);

    if ("day" == phase) then
        if (#heavyBricks > 0 and true == isAnyHeavyBrickCrumbled()) then
            startSequence();
        end
    elseif ("panning" == phase) then
        if (phaseTimer >= VIEW.panTime) then
            startFlyIn();
        end
    elseif ("flyIn" == phase) then
        -- Visible only once the track has moved him to its start.
        if (false == luiziusShown and nil ~= luizius and phaseTimer >= VIEW.showDelay) then
            luiziusShown = true;
            luizius:setVisible(true);
        end
    elseif ("fixing" == phase) then
        if (phaseTimer >= DARK_MACHINE.fixingTime) then
            setPhase("turning");
            setWheelTurning(true);
            blendLuizius(AnimationBlender.ANIM_CAST_SPELL_1, true);
            runTime(DARK_MACHINE.darkenDistance, DARK_MACHINE.darkenTime, false);
        end
    elseif ("turning" == phase) then
        darkness = math.min(1.0, phaseTimer / DARK_MACHINE.darkenTime);
        applyBackground();
        if (phaseTimer >= DARK_MACHINE.darkenTime) then
            setTimeAt(true);
            setWheelTurning(false);
            -- First he mocks Lax, then he laughs.
            setPhase("taunting");
            tauntTime = luiziusSays(DARK_MACHINE.luiziusLines);
            blendLuizius(AnimationBlender.ANIM_IDLE_1, true);
        end
    elseif ("taunting" == phase) then
        faceLuiziusToCamera(dt);
        if (phaseTimer >= tauntTime) then
            setPhase("laughing");
            blendLuizius(AnimationBlender.ANIM_LAUGH, false);
            playSound(luizius, "Laugh");
        end
    elseif ("laughing" == phase) then
        faceLuiziusToCamera(dt);
        if (phaseTimer >= DARK_MACHINE.laughTime or nil == luizius) then
            finishDarkening();
        end
    elseif ("leaving" == phase) then
        -- Safety: should the end of the LeaveNodeTrack never be reported, the player gets control back anyway.
        if (phaseTimer >= VIEW.leaveTimeout) then
            hideLuizius();
            endSequence();
        end
    elseif ("dark" == phase) then
        -- The invisible wall: Lax is afraid of the dark.
        if (wallTalkTimer > 0) then
            wallTalkTimer = wallTalkTimer - dt;
        end
        local wall = getController():getGameObjectFromName(DARK_MACHINE.wallName);
        if (nil ~= wall and wallTalkTimer <= 0) then
            local delta = player:getPosition() - wall:getPosition();
            if (math.abs(delta.x) <= DARK_MACHINE.wallTalkDistanceX and math.abs(delta.y) <= DARK_MACHINE.wallTalkDistanceY) then
                wallTalkTimer = DARK_MACHINE.wallTalkCooldown;
                playerSays({ DARK_MACHINE.wallLines[math.random(1, #DARK_MACHINE.wallLines)] });
            end
        end
    elseif ("preparing" == phase) then
        if (phaseTimer >= speechDurationFor(DARK_MACHINE.lightLine) + DARK_MACHINE.lightPause) then
            setPhase("restoring");
            setWheelTurning(true);
            playerTurnWheel(true);
            runTime(DARK_MACHINE.lightenDistance, DARK_MACHINE.lightenTime, true);
            playerSays(DARK_MACHINE.restoreStartLines);
        end
    elseif ("restoring" == phase) then
        darkness = math.max(0.0, 1.0 - phaseTimer / DARK_MACHINE.lightenTime);
        applyBackground();
        if (phaseTimer >= DARK_MACHINE.lightenTime) then
            setTimeAt(false);
            setWheelTurning(false);
            deleteWall();
            setWorldFlag(DARK_MACHINE.restoredFlag);
            playerStopWheel();
            lockPlayer(false);
            setPhase("restored");
            playerSays(DARK_MACHINE.restoredLines);
        end
    end
end
