module("Level42BehindTheScenes_MainGameObject", package.seeall);
-- Scene: Level42BehindTheScenes

require("init");

-- The elder's revelation after the fight against the hypnotized Emma. Pushed by EmmaFightLevel42.lua on top of the GameState
-- (BehindTheScenesLevel42State), in the dark after Emma fell into the pool. The scene is a copy of the right part of Level42 (Platform
-- Block_63 at the pool), Lax and Emma stand on it, the elder floats down to them. All lines and values: LEVEL42_REVELATION in init.lua.
--   partOne  Lax, the elder and Emma talk, then the screen goes dark and BehindTheScenesLevel42SpaceState is pushed on top (the planet and
--            the spaceship, Level42Space). This state is paused meanwhile, Session.level42Space tells when it is back.
--   partTwo  the rest of the talk, then the screen goes dark and this state pops. Emma starts her lesson in the GameState.
--
-- Attention: the module has an own name on purpose. There is only ONE Lua state for the whole game, a second 'MainGameObject' module
-- would replace the one of the paused GameState.
-- Attention: only the FadeComponent with index 0 is used, switched between FadeIn and FadeOut. After a fade out its black widget stays
-- up until the same component fades in again (a second component would fade in its own widget below the black one).

mainGameObject = nil;

-- Everything in one table: the module functions would otherwise run into the upvalue limit of Lua 5.1.
local s = {};

local ANIM_BLEND_TIME = 0.2;
-- The speakers by the names of LEVEL42_REVELATION: the game object name, the idle clip and the talk clips (by turns, may be empty).
local SPEAKER_SETUP =
{
    elder = { name = "Elder", idle = "idle-01", talk = { "talk-01", "talk-02" } },
    lax = { name = "Lax", idle = "Boy 1 Idle", talk = {} },
    emma = { name = "Emma", idle = "Girl 1 Idle", talk = {} }
};
-- Towards the camera (the characters stand at z -7, the camera at z -0.6).
local TO_VIEWER = Vector3(0, 0, 1);
-- Loading the space scene can take a while, only after this time without it the talk goes on.
local SPACE_PUSH_TIMEOUT = 10.0;

local function resetState()
    s.camera = nil;
    s.fade = nil;
    s.fadeClosureSet = false;
    s.onFadeDone = nil;
    s.speakers = {};
    s.queue = {};
    s.current = nil;
    s.phase = "start";
    s.timer = 0;
    s.leaving = false;
    s.elderLanding = nil;
    s.elderTimer = 0;
end

resetState();

-- The clip of the mesh with this name (also when only the case differs), or nil. Attention: hasAnimation only knows registered clips,
-- so the names come from getAllAvailableAnimationNames.
local function findClip(blender, clipName)
    if (nil == blender or nil == clipName) then
        return nil;
    end
    local wanted = string.lower(clipName);
    local clipNames = blender:getAllAvailableAnimationNames(true);
    for key, name in pairs(clipNames) do
        if (string.lower(name) == wanted) then
            return name;
        end
    end
    return nil;
end

local function newSpeaker(gameObject, cameraGameObject, setup)
    local speaker = {};
    speaker.gameObject = gameObject;
    speaker.bubble = gameObject:getSpeechBubbleComponent();
    -- The bubble always faces the camera
    speaker.bubble:setOrientationTargetId(cameraGameObject:getId());
    speaker.bubble:setActivated(false);
    speaker.blender = gameObject:getAnimationComponentV2():getAnimationBlender();
    speaker.idle = findClip(speaker.blender, setup.idle);
    speaker.talk = {};
    for i = 1, #setup.talk do
        local clip = findClip(speaker.blender, setup.talk[i]);
        if (nil ~= clip) then
            table.insert(speaker.talk, clip);
        end
    end
    speaker.talking = false;
    speaker.talkIndex = 0;
    speaker.base = nil;
    speaker.gesture = nil;
    speaker.gestureTime = 0;
    speaker.target = nil;
    return speaker;
end

local function baseAnimation(speaker)
    if (true == speaker.talking and #speaker.talk > 0) then
        return speaker.talk[(speaker.talkIndex % #speaker.talk) + 1];
    end
    return speaker.idle;
end

-- Back to the base animation, e.g. after a gesture or when the speaker starts or ends talking.
local function playBaseAnimation(speaker)
    speaker.gesture = nil;
    speaker.base = baseAnimation(speaker);
    if (nil ~= speaker.base) then
        speaker.blender:blend6(speaker.base, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, true);
    end
end

local function playGesture(speaker, clipName)
    local clip = findClip(speaker.blender, clipName);
    if (nil == clip) then
        do return end;
    end
    speaker.gesture = clip;
    speaker.gestureTime = 0;
    speaker.blender:blend6(clip, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, false);
end

-- The direction from one speaker to another on the ground, a bit towards the viewer (LEVEL42_REVELATION.lookToViewer).
local function lookDirection(from, to)
    local direction = TO_VIEWER;
    if (nil ~= to) then
        local delta = to.gameObject:getPosition() - from.gameObject:getPosition();
        delta.y = 0;
        if (delta:length() > 0.01) then
            direction = delta:normalisedCopy() + TO_VIEWER * LEVEL42_REVELATION.lookToViewer;
        end
    end
    return direction:normalisedCopy();
end

-- The speaker looks at whoever he talks to (or to the viewer), the others look at the speaker.
local function setLookTargets(speakerName, toName)
    local speaker = s.speakers[speakerName];
    for name, other in pairs(s.speakers) do
        if (name == speakerName) then
            other.target = lookDirection(other, s.speakers[toName]);
        else
            other.target = lookDirection(other, speaker);
        end
    end
end

-- One line of LEVEL42_REVELATION: one caption, as long as its text needs (speechDurationFor in init.lua).
local function startLine(line)
    local speaker = s.speakers[line.speaker];
    if (nil == speaker) then
        do return end;
    end
    speaker.bubble:setActivated(false);
    speaker.bubble:setCaptionCount(1);
    -- Attention: the captions of the component start at index 0.
    speaker.bubble:setCaptionAt(0, line.text);
    speaker.bubble:setSpeechDurationAt(0, speechDurationFor(line.text));
    -- Attention: the bubble stays activated after the last caption, only this tells, that the speaker is through. Hidden then, so
    -- only one bubble is up at a time. The next line is started in update, not in here (that would replace this closure, while it runs).
    speaker.bubble:reactOnSpeechDone(function()
        speaker.talking = false;
        if (nil ~= speaker.bubble) then
            speaker.bubble:setActivated(false);
        end
    end);
    speaker.bubble:restartSequence();
    speaker.bubble:setActivated(true);

    speaker.talking = true;
    speaker.talkIndex = speaker.talkIndex + 1;
    s.current = speaker;
    setLookTargets(line.speaker, line.to);
    if (nil ~= line.gesture) then
        playGesture(speaker, line.gesture);
    end
end

-- The lines of one part, one after the other.
local function queueLines(lines)
    s.queue = {};
    for i = 1, #lines do
        table.insert(s.queue, lines[i]);
    end
end

local function anybodyTalks()
    for key, speaker in pairs(s.speakers) do
        if (true == speaker.talking) then
            return true;
        end
    end
    return false;
end

-- Every frame: the next line, once nobody talks any more. Returns true, once all lines are through.
local function updateLines()
    if (true == anybodyTalks()) then
        return false;
    end
    if (#s.queue > 0) then
        startLine(table.remove(s.queue, 1));
        return false;
    end
    return true;
end

-- Every frame: back to the base animation, once a gesture is through, and a new base animation, when the speaker starts or ends talking.
local function updateSpeakerAnimation(speaker, dt)
    if (nil ~= speaker.gesture) then
        speaker.gestureTime = speaker.gestureTime + dt;
        -- The time check skips the first frames, in which the blender may still report the previous animation as complete.
        if (speaker.gestureTime > ANIM_BLEND_TIME and true == speaker.blender:isComplete()) then
            playBaseAnimation(speaker);
        end
        do return end;
    end
    if (baseAnimation(speaker) ~= speaker.base) then
        playBaseAnimation(speaker);
    end
end

local function updateTurn(speaker, dt)
    if (nil == speaker.target) then
        do return end;
    end
    local gameObject = speaker.gameObject;
    local resultOrientation = MathHelper:faceDirectionSlerp(gameObject:getOrientation(), speaker.target, gameObject:getDefaultDirection(), dt, LEVEL42_REVELATION.turnSpeed);
    gameObject:getSceneNode():setOrientation(resultOrientation);
end

-- The elder floats down onto his place of the scene (no physics on him), slowing down at the end.
local function updateElderDescend(dt)
    local elder = s.speakers.elder;
    if (nil == elder or nil == s.elderLanding) then
        do return end;
    end
    s.elderTimer = s.elderTimer + dt;
    local t = (s.elderTimer - LEVEL42_REVELATION.elderDescendDelay) / LEVEL42_REVELATION.elderDescendTime;
    t = math.max(0, math.min(1, t));
    local ease = 1 - (1 - t) * (1 - t) * (1 - t);
    local height = LEVEL42_REVELATION.elderStartHeight * (1 - ease);
    elder.gameObject:getSceneNode():setPosition(Vector3(s.elderLanding.x, s.elderLanding.y + height, s.elderLanding.z));
    if (t >= 1) then
        s.elderLanding = nil;
    end
end

-- The screen goes dark, onDark runs in the dark. The closure of the FadeComponent is registered once (reactOnFadeCompleted collects
-- closures) and calls s.onFadeDone. Registered with the first fade out, the component is connected then.
local function fadeOutThen(onDark)
    if (nil == s.fade) then
        onDark();
        do return end;
    end
    if (false == s.fadeClosureSet) then
        s.fadeClosureSet = true;
        s.fade:reactOnFadeCompleted(function()
            local onDone = s.onFadeDone;
            s.onFadeDone = nil;
            if (nil ~= onDone) then
                onDone();
            end
        end);
    end
    s.onFadeDone = onDark;
    s.fade:setFadeMode("FadeOut");
    s.fade:setActivated(true);
end

local function fadeBackIn()
    if (nil == s.fade) then
        do return end;
    end
    s.onFadeDone = nil;
    s.fade:setFadeMode("FadeIn");
    s.fade:setActivated(true);
end

local function setPhase(phase)
    s.phase = phase;
    s.timer = 0;
end

-- Back to the GameState. The BehindTheScenesLevel42State pops on a skip as well, the AppStateManager ignores the second pop.
local function leaveCutscene()
    if (true == s.leaving) then
        do return end;
    end
    s.leaving = true;
    AppStateManager:popAppState();
end

-- In the dark: the planet and the spaceship on top. Should the state not come, the talk goes on here.
local function pushSpace()
    Session.level42Space = "pending";
    if (false == AppStateManager:pushAppState(LEVEL42_REVELATION.spaceState)) then
        log("[Level42BehindTheScenes] The state '" .. LEVEL42_REVELATION.spaceState .. "' could not be pushed, the talk goes on without it.");
        Session.level42Space = nil;
    end
    setPhase("space");
end

-- This state runs again: its camera back on, the screen comes back, the second part of the talk.
local function startPartTwo()
    Session.level42Space = nil;
    if (nil ~= s.camera) then
        s.camera:setActivated(true);
    end
    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);
    fadeBackIn();
    queueLines(LEVEL42_REVELATION.partTwo);
    setPhase("partTwoWait");
end

Level42BehindTheScenes_MainGameObject = {}

Level42BehindTheScenes_MainGameObject["connect"] = function(gameObject)
    resetState();
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    PointerManager:showMouse(false);
    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);

    local controller = AppStateManager:getGameObjectController();
    local cameraGameObject = controller:getGameObjectFromName("GameCamera");
    s.camera = cameraGameObject:getCameraComponent();
    -- Important: Camera switch
    s.camera:setActivated(true);
    -- Index 0 starts as FadeIn (activated in the scene), see the attention at the top.
    s.fade = mainGameObject:getFadeComponentFromIndex(0);

    for key, setup in pairs(SPEAKER_SETUP) do
        local character = controller:getGameObjectFromName(setup.name);
        if (nil ~= character) then
            s.speakers[key] = newSpeaker(character, cameraGameObject, setup);
            playBaseAnimation(s.speakers[key]);
        else
            log("[Level42BehindTheScenes] The game object '" .. setup.name .. "' is missing.");
        end
    end

    -- The elder lands where he stands in the scene, he starts above it.
    if (nil ~= s.speakers.elder) then
        s.elderLanding = s.speakers.elder.gameObject:getPosition();
        updateElderDescend(0);
    end

    Session.level42Space = nil;
    setPhase("start");

    -- The GameState below waits for this, see updateCutsceneReturn in PrehistoricLax.lua
    Session.cutsceneState = "running";
end

Level42BehindTheScenes_MainGameObject["disconnect"] = function()
    -- Also on a skip: the GameState continues and Emma starts her lesson.
    Session.cutsceneState = "done";
    Session.level42Space = nil;

    for key, speaker in pairs(s.speakers) do
        if (nil ~= speaker.bubble) then
            speaker.bubble:setActivated(false);
        end
        speaker.bubble = nil;
        speaker.blender = nil;
        speaker.gameObject = nil;
    end
    if (nil ~= s.camera) then
        s.camera:setActivated(false);
    end
    AppStateManager:getCameraManager():setMoveCameraWeight(1);
    AppStateManager:getCameraManager():setRotateCameraWeight(1);
    resetState();
    mainGameObject = nil;
end

Level42BehindTheScenes_MainGameObject["update"] = function(dt)
    if (nil == mainGameObject or true == s.leaving) then
        do return end;
    end
    s.timer = s.timer + dt;

    updateElderDescend(dt);

    if ("start" == s.phase) then
        if (s.timer >= LEVEL42_REVELATION.firstLineDelay) then
            queueLines(LEVEL42_REVELATION.partOne);
            setPhase("partOne");
        end
    elseif ("partOne" == s.phase) then
        if (true == updateLines()) then
            setPhase("partOneEnd");
        end
    elseif ("partOneEnd" == s.phase) then
        if (s.timer >= LEVEL42_REVELATION.lineEndHold) then
            setPhase("darkOne");
            fadeOutThen(function()
                pushSpace();
            end);
        end
    elseif ("space" == s.phase) then
        -- Only runs, when this state is on top again (or the space state never came).
        if ("pending" ~= Session.level42Space or s.timer >= SPACE_PUSH_TIMEOUT) then
            startPartTwo();
        end
    elseif ("partTwoWait" == s.phase) then
        if (s.timer >= LEVEL42_REVELATION.firstLineDelay) then
            setPhase("partTwo");
        end
    elseif ("partTwo" == s.phase) then
        if (true == updateLines()) then
            setPhase("partTwoEnd");
        end
    elseif ("partTwoEnd" == s.phase) then
        if (s.timer >= LEVEL42_REVELATION.lineEndHold) then
            setPhase("darkTwo");
            fadeOutThen(function()
                leaveCutscene();
            end);
        end
    end

    for key, speaker in pairs(s.speakers) do
        updateSpeakerAnimation(speaker, dt);
        updateTurn(speaker, dt);
    end
end
