module("Level38BehindTheScenes_MainGameObject", package.seeall);
-- Scene: Level38BehindTheScenes

require("init");

-- Behind the scenes of Level38. Pushed by PrehistoricLax.lua on top of the GameState (BehindTheScenesLevel38State), the first time the
-- player talks to Emma at her shop (CUTSCENES_BEFORE_TALK in init.lua). The elder stands at the shop, Emma puts a bomb onto the shelf
-- and the elder tells her, why they help Lax with a few items - but not for free. Emma has the last word. At the end the scene fades
-- out and the state is popped, then Emma greets the player in the GameState (EmmaLevel38.lua).
--
-- Attention: the module has an own name on purpose. There is only ONE Lua state for the whole game, a second 'MainGameObject' module
-- would replace the one of the paused GameState.
-- The bomb: "BombInHand" hangs in the right hand of Emma (TagPointComponent "BombInHand" on Emma, bone "Girl 1 R Hand"). "Bomb_0" is the
-- bomb on the shelf, hidden at the start. When Emma bends down to the shelf (her pick up clip, played as 'putting down'), the bomb in
-- her hand is hidden and the one on the shelf is shown - so its place on the shelf is simply where Bomb_0 stands in the scene.
-- To change how she holds it, move BombInHand in the editor and press 'Bake Offset Now' on her TagPointComponent.
-- The phases come from the TimeLineComponent of this game object. Every phase only queues its lines (says), so they come one after the
-- other, whoever talks and however long the captions take.

mainGameObject = nil;

local cameraComponent = nil;
local villager = nil;
local emma = nil;
local bombInHand = nil;
local bombOnShelf = nil;
-- Set once the state is popped, so the fade out and a skip do not pop twice.
local leaving = false;

-- Both speakers: the game object, its speech bubble, its animation blender and the state of its talk.
--   idle:      the base animation while silent, talk: the base animations while talking (one per caption, by turns, may be empty).
--   target:    while set, the speaker turns smoothly into this direction, see updateTurn.
local speakers = {};

local TURN_SPEED = 6.0;
local ANIM_BLEND_TIME = 0.2;

-- The villager (Villager1.mesh, DefaultDirection 1 0 0) looks to the viewer, or half to Emma on his right side.
local VILLAGER_LOOK_AT_VIEWER = Vector3(0, 0, 1);
local VILLAGER_LOOK_AT_EMMA = Vector3(1, 0, -0.35);
-- Emma (PrehistoricEmma.mesh, DefaultDirection 0 0 1) looks to the viewer (and to the shelf in front of her), or half to the villager.
local EMMA_LOOK_AT_VIEWER = Vector3(0, 0, 1);
local EMMA_LOOK_AT_VILLAGER = Vector3(-1, 0, 0.6);

-- Emma's clips. The pick up clip (she bends down) is used to put the bomb onto the low shelf. Found by name on her mesh, see findClip.
local EMMA_IDLE_CLIP = "Girl 1 Idle";
local EMMA_PUT_DOWN_CLIP = "Girl 1 Idle Pick Up Item";
local EMMA_WAVE_CLIP = "Girl 1 Wave";
-- Part of the pick up clip (0..1), at which her hand is down at the shelf and the bomb changes from her hand onto the shelf.
local EMMA_PUT_DOWN_RELEASE = 0.5;

-- Each line: the text and optionally the gesture, which plays once when the line comes up.
local VILLAGER_LINES =
{
    { text = "We will help Lax with a few items." },
    { text = "The poor boy really has a hard time in this primitive prehistoric world." },
    { text = "But not for free, hehe. It will cost him gold coins.", gesture = "joke" },
    { text = "And first of all he has to find the shop." },
    { text = "Everything serves to prepare him, so that Lax can face Luizius as an equal.", gesture = "joy-01" }
};

local EMMA_LINES =
{
    { text = "And his guardian will be a tough nut to crack, too." }
};

-- Lines, that came while somebody still talked: { speaker = ..., lines = ..., onStart = function or nil }. They start in update, once
-- nobody talks any more.
local pendingSpeeches = {};
-- The fade out waits as well, until everybody is through.
local fadeOutWaiting = false;
-- Emma puts the bomb down: the time in her clip and whether the bomb is already on the shelf.
local puttingDown = false;
local putDownTime = 0;

-- The clip of the mesh with this name (also when only the case differs), or nil. Attention: hasAnimation only knows registered clips,
-- so the names come from getAllAvailableAnimationNames.
local function findClip(blender, clipName)
    if (nil == blender) then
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

local function newSpeaker(gameObject, cameraGameObject, idle, talk)
    local speaker = {};
    speaker.gameObject = gameObject;
    speaker.bubble = gameObject:getSpeechBubbleComponent();
    -- The bubble always faces the camera
    speaker.bubble:setOrientationTargetId(cameraGameObject:getId());
    speaker.bubble:setActivated(false);
    speaker.blender = gameObject:getAnimationComponentV2():getAnimationBlender();
    speaker.idle = idle;
    speaker.talk = talk;
    speaker.talking = false;
    speaker.base = nil;
    speaker.gesture = nil;
    speaker.gestureTime = 0;
    speaker.lines = nil;
    speaker.lastCaptionIndex = -1;
    speaker.target = nil;
    return speaker;
end

local function baseAnimation(speaker)
    if (true == speaker.talking and #speaker.talk > 0) then
        local captionIndex = math.max(speaker.lastCaptionIndex, 0);
        return speaker.talk[(captionIndex % #speaker.talk) + 1];
    end
    return speaker.idle;
end

-- Back to the base animation, e.g. after a gesture or when a caption comes up.
local function playBaseAnimation(speaker)
    speaker.gesture = nil;
    speaker.base = baseAnimation(speaker);
    if (nil ~= speaker.base) then
        speaker.blender:blend6(speaker.base, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, true);
    end
end

local function playGesture(speaker, animationName)
    if (nil == animationName) then
        do return end;
    end
    speaker.gesture = animationName;
    speaker.gestureTime = 0;
    speaker.blender:blend6(animationName, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, false);
end

local function anybodyTalks()
    for key, speaker in pairs(speakers) do
        if (true == speaker.talking) then
            return true;
        end
    end
    return false;
end

-- The captions of a speaker, one after another, each as long as its text needs (speechDurationFor in init.lua).
local function startSpeech(speaker, lines, onStart)
    speaker.bubble:setActivated(false);
    speaker.bubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        speaker.bubble:setCaptionAt(i - 1, lines[i].text);
        speaker.bubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i].text));
    end
    -- Attention: the bubble stays activated after the last caption, only this tells, that the speaker is through. Hidden then, so
    -- only one bubble is up at a time.
    -- Attention: the next lines are not started in here, but in update. Starting them here would replace this closure, while it runs.
    speaker.bubble:reactOnSpeechDone(function()
        speaker.talking = false;
        if (nil ~= speaker.bubble) then
            speaker.bubble:setActivated(false);
        end
    end);
    speaker.bubble:restartSequence();
    speaker.bubble:setActivated(true);

    -- The gestures and the talk animations follow the captions, see updateSpeakerAnimation.
    speaker.lines = lines;
    speaker.lastCaptionIndex = -1;
    speaker.talking = true;

    if (nil ~= onStart) then
        onStart();
    end
end

-- Lines while somebody still talks wait, until everybody is through, see pendingSpeeches. onStart (optional) runs, when the lines come up.
local function says(speaker, lines, onStart)
    if (nil == speaker) then
        do return end;
    end
    if (true == anybodyTalks() or #pendingSpeeches > 0) then
        table.insert(pendingSpeeches, { speaker = speaker, lines = lines, onStart = onStart });
        do return end;
    end
    startSpeech(speaker, lines, onStart);
end

-- Every frame: the gesture of a caption, that just came up, back to the base animation, once a gesture is through, and a new base
-- animation, when the speaker starts or ends talking or the next caption comes up.
local function updateSpeakerAnimation(speaker, dt)
    if (nil ~= speaker.lines and true == speaker.talking) then
        local captionIndex = speaker.bubble:getCurrentCaptionIndex();
        if (captionIndex ~= speaker.lastCaptionIndex) then
            speaker.lastCaptionIndex = captionIndex;
            local line = speaker.lines[captionIndex + 1];
            -- A gesture that is still running (e.g. Emma putting the bomb down) is not cut off.
            if (nil ~= line and nil ~= line.gesture and nil == speaker.gesture) then
                playGesture(speaker, line.gesture);
            end
        end
    end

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
    local resultOrientation = MathHelper:faceDirectionSlerp(gameObject:getOrientation(), speaker.target, gameObject:getDefaultDirection(), dt, TURN_SPEED);
    gameObject:getSceneNode():setOrientation(resultOrientation);
end

-- The bomb changes from Emma's hand onto the shelf.
local function releaseBomb()
    puttingDown = false;
    if (nil ~= bombInHand) then
        bombInHand:setVisible(false);
    end
    if (nil ~= bombOnShelf) then
        bombOnShelf:setVisible(true);
    end
end

-- Emma bends down to the shelf in front of her. Without the clip, the bomb is simply on the shelf.
local function putBombDown()
    local emmaSpeaker = speakers.emma;
    if (nil == emmaSpeaker) then
        do return end;
    end
    emmaSpeaker.target = EMMA_LOOK_AT_VIEWER;
    local clip = findClip(emmaSpeaker.blender, EMMA_PUT_DOWN_CLIP);
    if (nil == clip) then
        log("[Level38BehindTheScenes] Emma has no clip '" .. EMMA_PUT_DOWN_CLIP .. "', the bomb is put onto the shelf without it.");
        releaseBomb();
        do return end;
    end
    playGesture(emmaSpeaker, clip);
    puttingDown = true;
    putDownTime = 0;
end

-- While Emma bends down: the bomb changes, once her clip is at EMMA_PUT_DOWN_RELEASE. Should the clip end before (or report no length),
-- the bomb changes then.
local function updatePutDown(dt)
    if (false == puttingDown) then
        do return end;
    end
    putDownTime = putDownTime + dt;
    local emmaSpeaker = speakers.emma;
    if (putDownTime <= ANIM_BLEND_TIME) then
        do return end;
    end
    local length = emmaSpeaker.blender:getLength();
    if (nil == emmaSpeaker.gesture or (length > 0 and emmaSpeaker.blender:getTimePosition() >= length * EMMA_PUT_DOWN_RELEASE) or putDownTime > 4.0) then
        releaseBomb();
    end
end

-- Back to the GameState. The BehindTheScenesLevel38State pops on a skip as well, the AppStateManager ignores the second pop.
local function leaveCutscene()
    if (true == leaving) then
        do return end;
    end
    leaving = true;
    AppStateManager:popAppState();
end

local function startFadeOut()
    fadeOutWaiting = false;
    local fadeOutComponent = mainGameObject:getFadeComponentFromIndex(1);
    fadeOutComponent:reactOnFadeCompleted(function()
        leaveCutscene();
    end);
    fadeOutComponent:setActivated(true);
end

-- Every frame: the next waiting lines, once nobody talks any more, and the waiting fade out after the last of them.
local function updateSpeeches()
    if (true == anybodyTalks() or true == leaving) then
        do return end;
    end
    if (#pendingSpeeches > 0) then
        local speech = table.remove(pendingSpeeches, 1);
        startSpeech(speech.speaker, speech.lines, speech.onStart);
    elseif (true == fadeOutWaiting) then
        startFadeOut();
    end
end

Level38BehindTheScenes_MainGameObject = {}

Level38BehindTheScenes_MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    PointerManager:showMouse(false);
    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);

    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    cameraComponent = cameraGameObject:getCameraComponent();
    -- Important: Camera switch
    cameraComponent:setActivated(true);

    villager = AppStateManager:getGameObjectController():getGameObjectFromName("Villager1_0");
    emma = AppStateManager:getGameObjectController():getGameObjectFromName("Emma");
    bombInHand = AppStateManager:getGameObjectController():getGameObjectFromName("BombInHand");
    bombOnShelf = AppStateManager:getGameObjectController():getGameObjectFromName("Bomb_0");

    speakers = {};
    speakers.villager = newSpeaker(villager, cameraGameObject, "idle-01", { "talk-01", "talk-02" });
    -- Emma has no talk clip: she stays in her idle while she talks.
    local emmaBlender = emma:getAnimationComponentV2():getAnimationBlender();
    speakers.emma = newSpeaker(emma, cameraGameObject, findClip(emmaBlender, EMMA_IDLE_CLIP), {});

    -- The bomb is in her hand, the shelf waits for it.
    if (nil ~= bombInHand) then
        bombInHand:setVisible(true);
    end
    if (nil ~= bombOnShelf) then
        bombOnShelf:setVisible(false);
    end

    leaving = false;
    pendingSpeeches = {};
    fadeOutWaiting = false;
    puttingDown = false;
    putDownTime = 0;
    playBaseAnimation(speakers.villager);
    playBaseAnimation(speakers.emma);

    -- The GameState below waits for this, see updateCutsceneReturn in PrehistoricLax.lua
    Session.cutsceneState = "running";
end

Level38BehindTheScenes_MainGameObject["disconnect"] = function()
    -- Also on a skip: the GameState continues and Emma talks.
    Session.cutsceneState = "done";

    for key, speaker in pairs(speakers) do
        if (nil ~= speaker.bubble) then
            speaker.bubble:setActivated(false);
        end
        speaker.bubble = nil;
        speaker.blender = nil;
        speaker.gameObject = nil;
    end
    if (nil ~= cameraComponent) then
        cameraComponent:setActivated(false);
    end
    AppStateManager:getCameraManager():setMoveCameraWeight(1);
    AppStateManager:getCameraManager():setRotateCameraWeight(1);

    speakers = {};
    pendingSpeeches = {};
    fadeOutWaiting = false;
    puttingDown = false;
    cameraComponent = nil;
    villager = nil;
    emma = nil;
    bombInHand = nil;
    bombOnShelf = nil;
end

Level38BehindTheScenes_MainGameObject["PlaceBombTimePoint"] = function(timePointSec)
    putBombDown();
end

Level38BehindTheScenes_MainGameObject["VillagerTimePoint"] = function(timePointSec)
    says(speakers.villager, VILLAGER_LINES, function()
        speakers.villager.target = VILLAGER_LOOK_AT_EMMA;
        speakers.emma.target = EMMA_LOOK_AT_VILLAGER;
    end);
end

Level38BehindTheScenes_MainGameObject["EmmaTimePoint"] = function(timePointSec)
    says(speakers.emma, EMMA_LINES, function()
        -- She says it to the viewer, the villager looks at her.
        speakers.emma.target = EMMA_LOOK_AT_VIEWER;
        local clip = findClip(speakers.emma.blender, EMMA_WAVE_CLIP);
        if (nil ~= clip) then
            playGesture(speakers.emma, clip);
        end
    end);
end

Level38BehindTheScenes_MainGameObject["FadeOutTimePoint"] = function(timePointSec)
    -- Not through yet: the fade out comes after the last line, see updateSpeeches.
    if (true == anybodyTalks() or #pendingSpeeches > 0) then
        fadeOutWaiting = true;
        do return end;
    end
    startFadeOut();
end

Level38BehindTheScenes_MainGameObject["update"] = function(dt)
    if (nil == villager or nil == emma) then
        do return end;
    end

    updateSpeeches();
    updatePutDown(dt);
    for key, speaker in pairs(speakers) do
        updateSpeakerAnimation(speaker, dt);
        updateTurn(speaker, dt);
    end
end
