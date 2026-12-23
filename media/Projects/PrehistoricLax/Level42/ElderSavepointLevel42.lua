module("ElderSavepointLevel42", package.seeall);
-- Scene: Level42

require("init");

-- The elder (Villager1.mesh, like in Level4, Level17 and Level40) builds a save point right of the wooden wall SM_PROP_wall_wood_0. The
-- sphere and the elder are placed by the real save point (arrangeAroundSavepoint), so only the save point is moved in the editor. Put this
-- script on the elder game object (Name SavepointElder, category Fellow, SpeechBubbleComponent, AnimationComponentV2). Next to him:
--   ELDER_SAVEPOINT.buildName:     the sphere that grows (uv_sphere.mesh, datablock HollowSphere, MeshConstructionComponent, axis Y). The
--                                  component starts building in its connect, this script holds it at 0 until the player comes.
--   ELDER_SAVEPOINT.savepointName: the real save point (CustomVolumeComponent, SavePoint.lua beats with the music). Hidden and locked
--                                  (SavepointLock) until the sphere is complete.
-- The sequence and the texts: see ELDER_SAVEPOINT in init.lua. The player stands still meanwhile (lockMovement). Only once per run (world
-- flag ELDER_SAVEPOINT.flag, part of the save game). The texts are English, the speech bubbles show them in the language of the player
-- (Translations/German.txt).

-- The SpeechBubbleComponent holds every finished caption this long on top of its duration (typewriter).
local SPEECH_HOLD_AFTER_REVEAL = 3.0;
local LOCK_OWNER = "ElderSavepointLevel42";

local FLY_OUT_START_VELOCITY = Vector3(1.0, 2.0, -0.5);
local FLY_OUT_ACCELERATION = Vector3(4.0, 6.0, -2.0);

local TURN_SPEED = 6.0;
local KEEP_FACING_VIEWER = 0.35;
-- While building he stands turned sideways, his face to the sphere (set in arrangeAroundSavepoint).
local buildDirection = Vector3(-1, 0, 0);
-- x of the real save point: everything is placed by it and the player is stopped by it.
local savepointX = nil;

local ANIM_IDLE = "idle-01";
local ANIM_TALK = { "talk-01", "talk-02" };
local ANIM_JOKE = "joke";
local ANIM_BLEND_TIME = 0.2;

local elder = nil;
local player = nil;
local playerController = nil;
local elderSpeechBubble = nil;
local elderAnimation = nil;
local currentAnimation = nil;
local buildClip = nil;
local buildSphere = nil;
local construction = nil;
local savepoint = nil;

-- start (first update), waiting, building, elderTalk, flyOut, gone
local phase = "start";
local phaseTimer = 0;
local waitTime = 0;
local lineIndex = 0;
local speechDone = false;
local thoughtSaid = false;
local startPosition = nil;
local startOrientation = nil;
local buildStartPosition = nil;
local flyVelocity = Vector3(0, 0, 0);
local movementLocked = false;

local function playAnimation(animationName, loop)
    if (nil == elderAnimation or nil == animationName or currentAnimation == animationName) then
        do return end;
    end
    currentAnimation = animationName;
    elderAnimation:blend6(animationName, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, loop);
end

-- The first clip of ELDER_SAVEPOINT.buildClips his mesh has, else idle.
local function findBuildClip()
    if (nil == elderAnimation) then
        return nil;
    end
    local available = {};
    local clipNames = elderAnimation:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end
    for i = 1, #ELDER_SAVEPOINT.buildClips do
        if (true == available[ELDER_SAVEPOINT.buildClips[i]]) then
            return ELDER_SAVEPOINT.buildClips[i];
        end
    end
    log("[ElderSavepointLevel42] The elder has none of the build clips, he works with " .. ANIM_IDLE);
    return ANIM_IDLE;
end

local function setPhase(newPhase)
    phase = newPhase;
    phaseTimer = 0;
end

local function lockPlayer(lock)
    if (nil == playerController or movementLocked == lock) then
        do return end;
    end
    movementLocked = lock;
    playerController:lockMovement(LOCK_OWNER, lock);
end

local function elderSays(text)
    speechDone = false;
    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setCaptionCount(1);
    elderSpeechBubble:setCaptionAt(0, text);
    elderSpeechBubble:setSpeechDurationAt(0, speechDurationFor(text));
    elderSpeechBubble:restartSequence();
    elderSpeechBubble:setActivated(true);
    -- Fallback, should reactOnSpeechDone not come
    waitTime = speechDurationFor(text) + SPEECH_HOLD_AFTER_REVEAL + 1.0;
end

local function lockSavepoint(lock)
    if (nil ~= SavepointLock) then
        SavepointLock[ELDER_SAVEPOINT.savepointName] = lock;
    end
end

-- The building sphere is replaced by the real save point, it beats with the music from now on.
local function showFinishedSavepoint()
    if (nil ~= construction) then
        construction:setActivated(false);
    end
    if (nil ~= buildSphere) then
        buildSphere:setVisible(false);
    end
    if (nil ~= savepoint) then
        savepoint:setVisible(true);
    end
    lockSavepoint(false);
end

-- Gone for good: invisible and no point of interest any more.
local function vanish()
    setPhase("gone");
    lockPlayer(false);
    if (nil == elder) then
        do return end;
    end
    if (nil ~= elderSpeechBubble) then
        elderSpeechBubble:setActivated(false);
    end
    elder:setVisible(false);
    setNpcAway(elder:getId(), true);
end

local function face(direction, dt)
    local resultOrientation = MathHelper:faceDirectionSlerp(elder:getOrientation(), direction, elder:getDefaultDirection(), dt, TURN_SPEED);
    elder:getSceneNode():setOrientation(resultOrientation);
end

local function faceTowardsPlayer(dt)
    local side = 1.0;
    if (player:getPosition().x < elder:getPosition().x) then
        side = -1.0;
    end
    face(Vector3(side, 0, KEEP_FACING_VIEWER), dt);
end

-- The player came through the wooden wall: triggerDistance m before the save point (so he sees the sphere and the elder).
local function isPlayerThere()
    local position = player:getPosition();
    return nil ~= savepointX and position.x >= savepointX - ELDER_SAVEPOINT.triggerDistance and position.y <= ELDER_SAVEPOINT.triggerMaxY;
end

-- Everything by the real save point, wherever it was moved to in the editor: the sphere grows exactly where the save point appears
-- afterwards, the elder stands elderOffsetX m right of it on the ground (ray down) and faces it. Once in connect, nothing of it has
-- physics, so setPosition is fine. The editor positions come back in disconnect (startPosition).
local function arrangeAroundSavepoint()
    if (nil == savepoint) then
        do return end;
    end
    local savepointPosition = savepoint:getPosition();
    savepointX = savepointPosition.x;
    if (nil ~= buildSphere) then
        buildSphere:getSceneNode():setPosition(savepointPosition);
    end
    local elderPosition = elder:getPosition();
    local elderX = savepointPosition.x + ELDER_SAVEPOINT.elderOffsetX;
    local elderY = elderPosition.y;
    if (nil ~= playerController) then
        local rayTop = savepointPosition.y + 5.0;
        local contactData = playerController:getPhysicsComponent():getContactOnLine(Vector3(elderX, rayTop, elderPosition.z), Vector3(elderX, savepointPosition.y - 10.0, elderPosition.z), "Platform+Default");
        if (nil ~= contactData:getHitGameObject()) then
            elderY = rayTop - contactData:getHeight();
        end
    end
    elder:getSceneNode():setPosition(Vector3(elderX, elderY, elderPosition.z));
    local side = 1.0;
    if (savepointPosition.x < elderX) then
        side = -1.0;
    end
    buildDirection = Vector3(side, 0, 0);
end

local function getBuildProgress()
    if (nil == construction) then
        return 1.0;
    end
    return construction:getConstructionProgress();
end

ElderSavepointLevel42 = {}

ElderSavepointLevel42["connect"] = function(gameObject)
    local controller = AppStateManager:getGameObjectController();
    elder = controller:castGameObject(gameObject);
    player = controller:getGameObjectFromName(PLAYER_NAME);
    playerController = nil;
    if (nil ~= player) then
        playerController = player:getPlayerControllerJumpNRunComponent();
    end
    elderSpeechBubble = elder:getSpeechBubbleComponent();
    elderAnimation = nil;
    local animationComponent = elder:getAnimationComponentV2();
    if (nil ~= animationComponent) then
        elderAnimation = animationComponent:getAnimationBlender();
    end
    currentAnimation = nil;
    buildClip = findBuildClip();
    movementLocked = false;
    lineIndex = 0;
    speechDone = false;
    thoughtSaid = false;
    startPosition = elder:getPosition();
    startOrientation = elder:getOrientation();

    buildSphere = controller:getGameObjectFromName(ELDER_SAVEPOINT.buildName);
    construction = nil;
    buildStartPosition = nil;
    if (nil ~= buildSphere) then
        construction = buildSphere:getMeshConstructionComponent();
        buildStartPosition = buildSphere:getPosition();
    end
    savepoint = controller:getGameObjectFromName(ELDER_SAVEPOINT.savepointName);
    if (nil == buildSphere or nil == construction or nil == savepoint) then
        log("[ElderSavepointLevel42] '" .. ELDER_SAVEPOINT.buildName .. "' with a MeshConstructionComponent or '" .. ELDER_SAVEPOINT.savepointName .. "' is missing.");
    end
    savepointX = nil;

    -- He only builds, nobody talks to him meanwhile.
    setNpcAway(elder:getId(), true);

    if (true == isWorldFlagSet(ELDER_SAVEPOINT.flag) or nil == elderSpeechBubble) then
        if (nil == elderSpeechBubble) then
            log("[ElderSavepointLevel42] " .. elder:getName() .. " has no SpeechBubbleComponent.");
        end
        showFinishedSavepoint();
        vanish();
        do return end;
    end

    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setKeepCaption(false);
    local cameraGameObject = controller:getGameObjectFromName("GameCamera");
    if (nil ~= cameraGameObject) then
        elderSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    end
    elderSpeechBubble:reactOnSpeechDone(function()
        speechDone = true;
    end);

    -- Not finished yet: the real save point is hidden and can not be used.
    if (nil ~= savepoint) then
        savepoint:setVisible(false);
    end
    lockSavepoint(true);
    arrangeAroundSavepoint();
    playAnimation(buildClip, true);
    setPhase("start");
end

ElderSavepointLevel42["disconnect"] = function()
    lockPlayer(false);
    lockSavepoint(false);
    if (nil ~= elderSpeechBubble) then
        elderSpeechBubble:setActivated(false);
    end
    if (nil ~= elder) then
        setNpcAway(elder:getId(), false);
        -- Hidden or moved in this run: back as in the editor.
        elder:setVisible(true);
        if (nil ~= startPosition) then
            elder:getSceneNode():setPosition(startPosition);
        end
        if (nil ~= startOrientation) then
            elder:getSceneNode():setOrientation(startOrientation);
        end
    end
    if (nil ~= buildSphere) then
        buildSphere:setVisible(true);
        if (nil ~= buildStartPosition) then
            buildSphere:getSceneNode():setPosition(buildStartPosition);
        end
    end
    if (nil ~= savepoint) then
        savepoint:setVisible(true);
    end
    buildStartPosition = nil;
    savepointX = nil;
    elderSpeechBubble = nil;
    elderAnimation = nil;
    playerController = nil;
    construction = nil;
    buildSphere = nil;
    savepoint = nil;
    player = nil;
    elder = nil;
    phase = "start";
end

ElderSavepointLevel42["update"] = function(dt)
    if (nil == elder or nil == player or "gone" == phase) then
        do return end;
    end
    phaseTimer = phaseTimer + dt;

    if ("start" == phase) then
        -- The MeshConstructionComponent has built its buffers in its connect and runs: held until the player comes.
        if (nil ~= construction) then
            construction:setConstructionTime(ELDER_SAVEPOINT.buildTime);
            construction:setActivated(false);
        end
        setPhase("waiting");
        do return end;
    end

    if ("waiting" == phase) then
        face(buildDirection, dt);
        if (true == isPlayerThere()) then
            lockPlayer(true);
            if (nil ~= construction) then
                construction:setActivated(true);
            end
            setPhase("building");
        end
        do return end;
    end

    if ("building" == phase) then
        face(buildDirection, dt);
        if (false == thoughtSaid and phaseTimer >= ELDER_SAVEPOINT.laxThoughtDelay) then
            thoughtSaid = true;
            if (nil ~= playerSay) then
                playerSay(ELDER_SAVEPOINT.laxThought);
            end
        end
        -- Fallback: the time, should the sphere be missing.
        if (getBuildProgress() >= 1.0 or phaseTimer >= ELDER_SAVEPOINT.buildTime + 2.0) then
            -- From now on the save point stands there, also if the level is left in the middle of the talk.
            setWorldFlag(ELDER_SAVEPOINT.flag);
            showFinishedSavepoint();
            lineIndex = 1;
            playAnimation(ANIM_TALK[1], true);
            elderSays(ELDER_SAVEPOINT.elderLines[lineIndex]);
            setPhase("elderTalk");
        end
        do return end;
    end

    if ("elderTalk" == phase) then
        faceTowardsPlayer(dt);
        if (true == speechDone or phaseTimer >= waitTime) then
            lineIndex = lineIndex + 1;
            if (lineIndex <= #ELDER_SAVEPOINT.elderLines) then
                playAnimation(ANIM_TALK[(lineIndex % 2) + 1], true);
                elderSays(ELDER_SAVEPOINT.elderLines[lineIndex]);
                setPhase("elderTalk");
            else
                elderSpeechBubble:setActivated(false);
                -- Free again: the save point is ready.
                lockPlayer(false);
                flyVelocity = FLY_OUT_START_VELOCITY;
                playAnimation(ANIM_JOKE, false);
                setPhase("flyOut");
            end
        end
        do return end;
    end

    if ("flyOut" == phase) then
        flyVelocity = flyVelocity + FLY_OUT_ACCELERATION * dt;
        elder:getSceneNode():setPosition(elder:getPosition() + flyVelocity * dt);
        if (phaseTimer >= ELDER_SAVEPOINT.flyOutTime) then
            vanish();
        end
    end
end
