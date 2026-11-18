module("Level10BehindTheScenes_MainGameObject", package.seeall);
-- Scene: Level10BehindTheScenes

require("init");

-- Behind the scenes of Level10. Pushed by PrehistoricLax.lua on top of the GameState (BehindTheScenesLevel10State), the first time the
-- player talks to Agathe there. The villager of the intro brings the treasure chest of the geocache, puts it down where it belongs,
-- explains what such treasures are good for and makes the chest vanish with magic. Only the riddle of Agathe brings it back, see
-- GEOCACHES in init.lua. At the end the scene fades out and the state is popped, then Agathe talks in the GameState.
--
-- Attention: the module has an own name on purpose. There is only ONE Lua state for the whole game, a second 'MainGameObject' module
-- would replace the one of the paused GameState.
-- The chest and its lid hang in the right hand of the villager (TagPointComponents "ChestInHand" and "LidInHand" on the villager)
-- until he puts them down. Both use 'Use Baked Offset' with an empty offset, so they keep the place they have in the scene relative
-- to the hand. To change how he holds them, move Treasure and TreasureTop in the editor and press 'Bake Offset Now'.
-- The phases come from the TimeLineComponent of this game object. Every phase only queues its lines (villagerSays), so they come one
-- after the other, however long the captions take. A phase may bring a function, that runs when its lines come up.

mainGameObject = nil;

local cameraComponent = nil;
local villager = nil;
local villagerSpeechBubble = nil;
local villagerAnimation = nil;
local chest = nil;
local chestLid = nil;
local chestMagic = nil;
-- Set once the state is popped, so the fade out and a skip do not pop twice.
local leaving = false;
-- While set, the villager turns smoothly into this direction, see update.
local villagerTargetDirection = nil;

local VILLAGER_TURN_SPEED = 6.0;
-- To the viewer (his own orientation in the scene) and half to the chest on his right side, as seen from the viewer the left.
local LOOK_AT_VIEWER = Vector3(0, 0, 1);
local LOOK_AT_CHEST = Vector3(-1, 0, 0.6);

-- Where the villager puts the chest and its lid down: where Treasure and TreasureTop stand in THIS scene (Level10BehindTheScenes.scene).
-- Attention: formerly the positions of Level10 (x 3.5, y 7.2). The cutscene was moved to x 45 since, so letting the chest go teleported
-- it 41 m to the left out of the picture - the chest seemed to vanish right after he put it down, long before "Hocus pocus".
-- Moving the chest in the scene means changing these values too (the tag points hold chest and lid in the hand from the start, so
-- their scene positions can not be read back at runtime).
local CHEST_PLACE_POSITION = Vector3(45.0891, 11.3391, -6.7);
local CHEST_PLACE_ORIENTATION = Quaternion(Degree(180), Vector3.UNIT_Y);
local LID_PLACE_POSITION = Vector3(45.0825, 11.5819, -6.76664);
-- Seconds into the 'drop-obj' animation, when the hand is down and lets the chest go.
local CHEST_RELEASE_TIME = 0.4;
-- Seconds of the spell before the chest is gone. The glitter goes on a little longer.
-- Attention: the chest vanishes, when "Hocus pocus, chest be gone!" is typed out in the bubble (see vanishChest), formerly it vanished
-- CHEST_VANISH_TIME after the start of the lines, long before he said the words.
local CHEST_VANISH_TIME = 1.2;
local MAGIC_AFTER_VANISH_TIME = 1.0;
-- The spell sound "Magic" (Magic1.wav on ChestMagic) starts this many seconds before the chest is gone.
local MAGIC_SOUND_BEFORE_VANISH = 0.3;

-- The villager (Villager1.mesh) hovers ('idle-01') and talks ('talk-01' and 'talk-02' by turns, one per caption) while a caption
-- is up. A line can bring its own gesture, it plays once and the villager goes back to the base animation.
local ANIM_IDLE = "idle-01";
local ANIM_TALK = { "talk-01", "talk-02" };
local ANIM_BLEND_TIME = 0.2;
local ANIM_DROP = "drop-obj";
local ANIM_SPELL = "spell-01";

-- Set while his speech bubble runs, until reactOnSpeechDone, see villagerSays.
local villagerTalking = false;
-- The base animation that is blended in, so a change (talk, next caption) blends only once.
local villagerBase = nil;
-- The gesture that is running, or nil. It plays once, see updateVillagerAnimation.
local villagerGesture = nil;
local villagerGestureTime = 0;
-- The lines that are up in the speech bubble and the caption, whose gesture was played last. -1 = none yet.
local currentLines = nil;
local lastCaptionIndex = -1;
-- Lines, that came while the villager still talked: { lines = ..., onStart = function or nil }. They start in update, once he is through.
local pendingSpeeches = {};
-- The fade out waits as well, until the villager is through with everything.
local fadeOutWaiting = false;

-- Each line: the text and optionally the gesture, which plays once when the line comes up.
local INTRO_LINES =
{
    { text = "Psst! It is me again. Still working behind the scenes.", gesture = "joke" },
    { text = "Do you see this chest? I carried it all the way up here. My back says hello." }
};

local PLACE_LINES =
{
    { text = "Some things Lax gets after a boss fight are essential. They give him abilities he really needs." },
    { text = "Others, like this geocache, are not. A little treasure hunt, nothing more.", gesture = "joy-01" },
    { text = "But they make him more skillful and more clever." },
    { text = "And with that he will have an easier time fighting his way through this stupid prehistoric world." }
};

-- onShow: runs when the caption comes up (with the line), see updateVillagerAnimation. Defined below, set in connect.
local VANISH_LINES =
{
    { text = "But too easy is boring." },
    { text = "Hocus pocus, chest be gone!" },
    { text = "Only a clever head brings it back. Agathe knows how. She loves riddles.", gesture = "joke" }
};

local FINAL_LINES =
{
    { text = "Good luck, Lax. And look into the mirror more often. Hahaha!", gesture = "joy-01" }
};

local function villagerBaseAnimation()
    if (true == villagerTalking) then
        local captionIndex = math.max(lastCaptionIndex, 0);
        return ANIM_TALK[(captionIndex % #ANIM_TALK) + 1];
    end
    return ANIM_IDLE;
end

-- Back to the base animation, e.g. after a gesture or when a caption comes up.
local function playVillagerBaseAnimation()
    villagerGesture = nil;
    villagerBase = villagerBaseAnimation();
    villagerAnimation:blend6(villagerBase, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, true);
end

local function playVillagerGesture(animationName)
    villagerGesture = animationName;
    villagerGestureTime = 0;
    villagerAnimation:blend6(animationName, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, false);
end

-- The captions of the villager, one after another, each as long as its text needs (speechDurationFor in init.lua).
local function startVillagerSpeech(lines, onStart)
    villagerSpeechBubble:setActivated(false);
    villagerSpeechBubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        villagerSpeechBubble:setCaptionAt(i - 1, lines[i].text);
        villagerSpeechBubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i].text));
    end
    -- Attention: the bubble stays activated after the last caption, only this tells, that he is through.
    -- Attention: the next lines are not started in here, but in update. Starting them here would replace this closure, while it runs.
    villagerSpeechBubble:reactOnSpeechDone(function()
        villagerTalking = false;
    end);
    villagerSpeechBubble:restartSequence();
    villagerSpeechBubble:setActivated(true);

    -- The gestures and the talk animations follow the captions, see updateVillagerAnimation.
    currentLines = lines;
    lastCaptionIndex = -1;
    villagerTalking = true;

    if (nil ~= onStart) then
        onStart();
    end
end

-- Every frame: the gesture of a caption, that just came up, back to the base animation, once a gesture is through, and a new base
-- animation, when the villager starts or ends talking or the next caption comes up.
local function updateVillagerAnimation(dt)
    if (nil ~= currentLines and true == villagerTalking) then
        local captionIndex = villagerSpeechBubble:getCurrentCaptionIndex();
        if (captionIndex ~= lastCaptionIndex) then
            lastCaptionIndex = captionIndex;
            local line = currentLines[captionIndex + 1];
            if (nil ~= line and nil ~= line.onShow) then
                line.onShow(line);
            end
            -- A gesture of the phase (drop, spell) that is still running is not cut off.
            if (nil ~= line and nil ~= line.gesture and nil == villagerGesture) then
                playVillagerGesture(line.gesture);
            end
        end
    end

    if (nil ~= villagerGesture) then
        villagerGestureTime = villagerGestureTime + dt;
        -- The time check skips the first frames, in which the blender may still report the previous animation as complete.
        if (villagerGestureTime > ANIM_BLEND_TIME and true == villagerAnimation:isComplete()) then
            playVillagerBaseAnimation();
        end
        do return end;
    end

    if (villagerBaseAnimation() ~= villagerBase) then
        playVillagerBaseAnimation();
    end
end

-- The villager lets the chest go: the tag points get no source any more (chest and lid are back on their own scene nodes), then they
-- are put where they stand in Level10. The chest glitters there.
local function releaseChest()
    if (nil == villager or true == leaving) then
        do return end;
    end
    villager:getTagPointComponentFromName("ChestInHand"):setSourceId("0");
    villager:getTagPointComponentFromName("LidInHand"):setSourceId("0");
    if (nil ~= chest) then
        chest:getSceneNode():setPosition(CHEST_PLACE_POSITION);
        chest:getSceneNode():setOrientation(CHEST_PLACE_ORIENTATION);
    end
    if (nil ~= chestLid) then
        chestLid:getSceneNode():setPosition(LID_PLACE_POSITION);
        chestLid:getSceneNode():setOrientation(Quaternion.IDENTITY);
    end
    if (nil ~= chestMagic) then
        chestMagic:getParticleFxComponent():setActivated(true);
    end
end

-- He puts the chest down (drop-obj) and lets it go, when the hand is down.
local function placeChest()
    villagerTargetDirection = LOOK_AT_CHEST;
    playVillagerGesture(ANIM_DROP);
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        releaseChest();
        villagerTargetDirection = LOOK_AT_VIEWER;
    end, CHEST_RELEASE_TIME);
end

-- The spell, started when the caption "Hocus pocus, chest be gone!" comes up: the chest is gone, as soon as the words are typed out in
-- the bubble (the caption types its text in speechDurationFor(text), whatever the language). The spell gesture starts CHEST_VANISH_TIME
-- before, the glitter fades a moment later.
local function vanishChest(line)
    local vanishTime = speechDurationFor(line.text);
    villagerTargetDirection = LOOK_AT_CHEST;
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        if (nil == villager or true == leaving) then
            do return end;
        end
        playVillagerGesture(ANIM_SPELL);
    end, math.max(0, vanishTime - CHEST_VANISH_TIME));
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        if (nil == chestMagic or true == leaving) then
            do return end;
        end
        local magicSound = chestMagic:getSimpleSoundComponentFromName("Magic");
        if (nil ~= magicSound) then
            -- setActivated(false) first, so it plays again, if it was already activated
            magicSound:setActivated(false);
            magicSound:setActivated(true);
        end
    end, math.max(0, vanishTime - MAGIC_SOUND_BEFORE_VANISH));
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        if (nil == villager or true == leaving) then
            do return end;
        end
        if (nil ~= chest) then
            chest:setVisible(false);
        end
        if (nil ~= chestLid) then
            chestLid:setVisible(false);
        end
        villagerTargetDirection = LOOK_AT_VIEWER;
    end, vanishTime);
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        if (nil == chestMagic or true == leaving) then
            do return end;
        end
        chestMagic:getParticleFxComponent():setActivated(false);
    end, vanishTime + MAGIC_AFTER_VANISH_TIME);
end

VANISH_LINES[2].onShow = vanishChest;

-- Back to the GameState. The BehindTheScenesLevel10State pops on a skip as well, the AppStateManager ignores the second pop.
local function leaveCutscene()
    if (true == leaving) then
        do return end;
    end
    leaving = true;
    AppStateManager:popAppState();
end

-- Lines while he still talks wait, until he is through, see pendingSpeeches. onStart (optional) runs, when the lines come up.
local function villagerSays(lines, onStart)
    if (true == villagerTalking or #pendingSpeeches > 0) then
        table.insert(pendingSpeeches, { lines = lines, onStart = onStart });
        do return end;
    end
    startVillagerSpeech(lines, onStart);
end

local function startFadeOut()
    fadeOutWaiting = false;
    local fadeOutComponent = mainGameObject:getFadeComponentFromIndex(1);
    fadeOutComponent:reactOnFadeCompleted(function()
        leaveCutscene();
    end);
    fadeOutComponent:setActivated(true);
end

-- Every frame: the next waiting lines, once the villager is through, and the waiting fade out after the last of them.
local function updateVillagerSpeech()
    if (true == villagerTalking or true == leaving) then
        do return end;
    end
    if (#pendingSpeeches > 0) then
        local speech = table.remove(pendingSpeeches, 1);
        startVillagerSpeech(speech.lines, speech.onStart);
    elseif (true == fadeOutWaiting) then
        startFadeOut();
    end
end

Level10BehindTheScenes_MainGameObject = {}

Level10BehindTheScenes_MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    PointerManager:showMouse(false);
    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);

    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    cameraComponent = cameraGameObject:getCameraComponent();
    -- Important: Camera switch
    cameraComponent:setActivated(true);

    villager = AppStateManager:getGameObjectController():getGameObjectFromName("Villager1_0");
    chest = AppStateManager:getGameObjectController():getGameObjectFromName("Treasure");
    chestLid = AppStateManager:getGameObjectController():getGameObjectFromName("TreasureTop");
    chestMagic = AppStateManager:getGameObjectController():getGameObjectFromName("ChestMagic");

    villagerSpeechBubble = villager:getSpeechBubbleComponent();
    -- The bubble always faces the camera
    villagerSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    villagerSpeechBubble:setActivated(false);

    villagerAnimation = villager:getAnimationComponentV2():getAnimationBlender();

    leaving = false;
    villagerTargetDirection = nil;
    villagerTalking = false;
    villagerGesture = nil;
    currentLines = nil;
    lastCaptionIndex = -1;
    pendingSpeeches = {};
    fadeOutWaiting = false;
    playVillagerBaseAnimation();

    -- The GameState below waits for this, see updateCutsceneReturn in PrehistoricLax.lua
    Session.cutsceneState = "running";
end

Level10BehindTheScenes_MainGameObject["disconnect"] = function()
    -- Also on a skip: the GameState continues and Agathe talks.
    Session.cutsceneState = "done";

    if (nil ~= villagerSpeechBubble) then
        villagerSpeechBubble:setActivated(false);
    end
    if (nil ~= cameraComponent) then
        cameraComponent:setActivated(false);
    end
    AppStateManager:getCameraManager():setMoveCameraWeight(1);
    AppStateManager:getCameraManager():setRotateCameraWeight(1);

    villagerTargetDirection = nil;
    villagerSpeechBubble = nil;
    villagerAnimation = nil;
    villagerGesture = nil;
    villagerBase = nil;
    villagerTalking = false;
    currentLines = nil;
    pendingSpeeches = {};
    fadeOutWaiting = false;
    cameraComponent = nil;
    villager = nil;
    chest = nil;
    chestLid = nil;
    chestMagic = nil;
end

Level10BehindTheScenes_MainGameObject["IntroTimePoint"] = function(timePointSec)
    villagerSays(INTRO_LINES);
end

Level10BehindTheScenes_MainGameObject["PlaceChestTimePoint"] = function(timePointSec)
    villagerSays(PLACE_LINES, placeChest);
end

Level10BehindTheScenes_MainGameObject["VanishTimePoint"] = function(timePointSec)
    villagerSays(VANISH_LINES);
end

Level10BehindTheScenes_MainGameObject["FinalTimePoint"] = function(timePointSec)
    villagerSays(FINAL_LINES);
end

Level10BehindTheScenes_MainGameObject["FadeOutTimePoint"] = function(timePointSec)
    -- He is not through yet: the fade out comes after his last line, see updateVillagerSpeech.
    if (true == villagerTalking or #pendingSpeeches > 0) then
        fadeOutWaiting = true;
        do return end;
    end
    startFadeOut();
end

Level10BehindTheScenes_MainGameObject["update"] = function(dt)
    if (nil == villager) then
        do return end;
    end

    updateVillagerSpeech();
    updateVillagerAnimation(dt);

    if (nil == villagerTargetDirection) then
        do return end;
    end

    local resultOrientation = MathHelper:faceDirectionSlerp(villager:getOrientation(), villagerTargetDirection, villager:getDefaultDirection(), dt, VILLAGER_TURN_SPEED);
    villager:getSceneNode():setOrientation(resultOrientation);
end
