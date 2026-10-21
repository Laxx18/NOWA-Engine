module("Level5BehindTheScenes_MainGameObject", package.seeall);
-- Scene: Level5BehindTheScenes

require("init");

-- Behind the scenes of Level5. Pushed by PrehistoricLax.lua on top of the GameState (BehindTheScenesLevel5State), the first time the
-- player talks to Emma there. The villager of the intro brings the speed shoes to their pedestal, flies up to the Pterodactyl and
-- explains, why he can not help against it. At the end the scene fades out and the state is popped, then Emma talks in the GameState.
--
-- Attention: the module has an own name on purpose. There is only ONE Lua state for the whole game, a second 'MainGameObject' module
-- would replace the one of the paused GameState.
-- The flight is done by NodeTrackComponents (villager and camera use the same time positions, so they move together). The waypoints
-- are the VillagerNode_ and CameraNode_ game objects in the scene, the phases come from the TimeLineComponent of this game object.
-- The shoes hang in the right hand of the villager (TagPointComponent "ShoesInHand" on the villager) until he puts them down.

mainGameObject = nil;

local cameraComponent = nil;
local villager = nil;
local villagerSpeechBubble = nil;
local villagerAnimation = nil;
local shoes = nil;
-- Set once the state is popped, so the fade out and a skip do not pop twice.
local leaving = false;
-- While set, the villager turns smoothly into this direction, see update. Only used while no node track moves him, the tracks set
-- the orientation of every keyframe themselves.
local villagerTargetDirection = nil;

local VILLAGER_TURN_SPEED = 6.0;
-- Seconds the villager turns into the flight direction, before a track starts.
local TURN_BEFORE_FLIGHT_TIME = 0.6;
-- Half to the Pterodactyl, half to the viewer, reads better in a side view (like Emma in Level5).
local LOOK_AT_PTERODACTYL = Vector3(1, 0, 0.6);
-- At the pedestal: to the shoes, a bit to the viewer.
local LOOK_AT_SHOES = Vector3(-1, 0, 0.6);
local LOOK_LEFT = Vector3(-1, 0, 0);
local LOOK_RIGHT = Vector3(1, 0, 0);

-- Where the shoes stand in Level5, the villager puts them exactly there.
local SHOES_PLACE_POSITION = Vector3(10.1022, 2.29246, -6.78036);
-- Seconds into the 'drop-obj' animation, when the hand is down and lets the shoes go.
local SHOES_RELEASE_TIME = 0.4;

-- The villager (Villager1.mesh) has many animations, see the AnimationBlenderV2 log. Only while a node track carries him from waypoint to
-- waypoint he hops ('idle-02'), so the flight does not look like a stiff hovering. Otherwise he hovers ('idle-01', his idle is a hovering)
-- and talks ('talk-01' and 'talk-02' by turns, one per caption) while a caption is up. A line can bring its own gesture, it plays once and
-- the villager goes back to the base animation, see villagerBaseAnimation.
local ANIM_FLY = "idle-02";
local ANIM_IDLE = "idle-01";
local ANIM_TALK = { "talk-01", "talk-02" };
local ANIM_BLEND_TIME = 0.2;
local ANIM_DROP = "drop-obj";

-- Set while a node track moves the villager, see startFlight.
local villagerFlying = false;
-- Set while his speech bubble runs, until reactOnSpeechDone, see villagerSays.
local villagerTalking = false;
-- The base animation that is blended in, so a change (flight, talk, next caption) blends only once.
local villagerBase = nil;
-- The gesture that is running, or nil. It plays once, see updateVillagerAnimation.
local villagerGesture = nil;
local villagerGestureTime = 0;
-- The lines that are up in the speech bubble and the caption, whose gesture was played last. -1 = none yet.
local currentLines = nil;
local lastCaptionIndex = -1;
-- Lines, that came while the villager still talked. With the typewriter every caption stays its duration plus a reading pause, so
-- a time point of the TimeLine can come, before the lines before are through. Then the new lines wait here instead of replacing the
-- running ones (that is how "But Lax can beat him with his stick!" got lost). They start in update, once he is through.
local pendingSpeeches = {};
-- The fade out waits as well, until the villager is through with everything.
local fadeOutWaiting = false;

-- Each line: the text and optionally the gesture, which plays once when the line comes up.
local INTRO_LINES =
{
    { text = "Psst! Nobody can see me now. I work behind the scenes.", gesture = "joke" },
    { text = "I want to support Lax. But all the abilities at once would overwhelm him." },
    { text = "So I help him step by step. A little gift here, a little magic there.", gesture = "cast-01" },
    { text = "These shoes will make him fast. I put them where he will find them." }
};

local PLACE_LINES =
{
    { text = "There! Placed with love, right where Lax will find them.", gesture = "joy-01" }
};

local PTERODACTYL_LINES =
{
    { text = "Damn Luizius and his silly creatures. Look at the Pterodactyl!", gesture = "warcry-01" },
    { text = "I do not have the power to crush him. He is immune against magic.", gesture = "no" },
    { text = "But Lax can beat him with his stick!", gesture = "attack-01" }
};

local FINAL_LINES =
{
    { text = "Finally the shoes are placed and the savepoint is created with magic.", gesture = "spell-01" },
    { text = "Next we need a Stargate portal! Oh, what fun, hahaha!", gesture = "joke" }
};

local function villagerBaseAnimation()
    if (true == villagerFlying) then
        return ANIM_FLY;
    end
    if (true == villagerTalking) then
        local captionIndex = math.max(lastCaptionIndex, 0);
        return ANIM_TALK[(captionIndex % #ANIM_TALK) + 1];
    end
    return ANIM_IDLE;
end

-- Back to the base animation, e.g. after a gesture, at the start or end of a flight or when a caption comes up.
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
local function startVillagerSpeech(lines)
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
end

-- Every frame: the gesture of a caption, that just came up, back to the base animation, once a gesture is through, and a new base
-- animation, when the villager starts or ends a flight, starts or ends talking or the next caption comes up.
local function updateVillagerAnimation(dt)
    if (nil ~= currentLines and true == villagerTalking) then
        local captionIndex = villagerSpeechBubble:getCurrentCaptionIndex();
        if (captionIndex ~= lastCaptionIndex) then
            lastCaptionIndex = captionIndex;
            local line = currentLines[captionIndex + 1];
            -- In the flight he only hops.
            if (nil ~= line and nil ~= line.gesture and false == villagerFlying) then
                playVillagerGesture(line.gesture);
            end
        end
    end

    if (nil ~= villagerGesture) then
        villagerGestureTime = villagerGestureTime + dt;
        -- A flight starts: the gesture is cut off, he hops.
        if (true == villagerFlying) then
            playVillagerBaseAnimation();
        -- The time check skips the first frames, in which the blender may still report the previous animation as complete.
        elseif (villagerGestureTime > ANIM_BLEND_TIME and true == villagerAnimation:isComplete()) then
            playVillagerBaseAnimation();
        end
        do return end;
    end

    if (villagerBaseAnimation() ~= villagerBase) then
        playVillagerBaseAnimation();
    end
end

-- The villager lets the shoes go: the tag point gets no source any more (the shoes are back on their own scene node), then they are put
-- where they stand in Level5.
local function releaseShoes()
    if (nil == villager or nil == shoes or true == leaving) then
        do return end;
    end
    villager:getTagPointComponentFromName("ShoesInHand"):setSourceId("0");
    shoes:getSceneNode():setPosition(SHOES_PLACE_POSITION);
    shoes:getSceneNode():setOrientation(Quaternion.IDENTITY);
end

-- The villager turns into the flight direction first, then the tracks start.
-- Attention: the villager tracks have AutoOrientation on. It faces left or right RELATIVE to the orientation the villager has, when the
-- track is built (setActivated). So the villager is set to his own direction (DefaultDirection 1 0 0, identity) right before: a leg to
-- the right keeps it, a leg to the left turns him by 180 degrees. Because he already looks that way after the turn, nothing snaps.
local function startFlight(lookDirection, startTracks)
    villagerTargetDirection = lookDirection;
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        -- Skipped meanwhile
        if (nil == villager or true == leaving) then
            do return end;
        end
        villagerTargetDirection = nil;
        villager:getSceneNode():setOrientation(Quaternion.IDENTITY);
        -- From here until the end of the track he hops, see updateVillagerAnimation.
        villagerFlying = true;
        startTracks();
    end, TURN_BEFORE_FLIGHT_TIME);
end

-- Back to the GameState. The BehindTheScenesLevel5State pops on a skip as well, the AppStateManager ignores the second pop.
local function leaveCutscene()
    if (true == leaving) then
        do return end;
    end
    leaving = true;
    AppStateManager:popAppState();
end

-- Lines while he still talks wait, until he is through, see pendingSpeeches.
local function villagerSays(lines)
    if (true == villagerTalking or #pendingSpeeches > 0) then
        table.insert(pendingSpeeches, lines);
        do return end;
    end
    startVillagerSpeech(lines);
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
        startVillagerSpeech(table.remove(pendingSpeeches, 1));
    elseif (true == fadeOutWaiting) then
        startFadeOut();
    end
end

Level5BehindTheScenes_MainGameObject = {}

Level5BehindTheScenes_MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    PointerManager:showMouse(false);
    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);

    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    cameraComponent = cameraGameObject:getCameraComponent();
    -- Important: Camera switch
    cameraComponent:setActivated(true);

    villager = AppStateManager:getGameObjectController():getGameObjectFromName("Villager1_0");
    shoes = AppStateManager:getGameObjectController():getGameObjectFromName("ShoesSpeed");

    villagerSpeechBubble = villager:getSpeechBubbleComponent();
    -- The bubble always faces the camera
    villagerSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    villagerSpeechBubble:setActivated(false);

    villagerAnimation = villager:getAnimationComponentV2():getAnimationBlender();

    leaving = false;
    villagerTargetDirection = nil;
    villagerFlying = false;
    villagerTalking = false;
    currentLines = nil;
    lastCaptionIndex = -1;
    pendingSpeeches = {};
    fadeOutWaiting = false;
    playVillagerBaseAnimation();

    -- The GameState below waits for this, see updateCutsceneReturn in PrehistoricLax.lua
    Session.cutsceneState = "running";
end

Level5BehindTheScenes_MainGameObject["disconnect"] = function()
    -- Also on a skip: the GameState continues and Emma talks.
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
    villagerFlying = false;
    villagerTalking = false;
    currentLines = nil;
    pendingSpeeches = {};
    fadeOutWaiting = false;
    cameraComponent = nil;
    villager = nil;
    shoes = nil;
end

Level5BehindTheScenes_MainGameObject["IntroTimePoint"] = function(timePointSec)
    villagerSays(INTRO_LINES);
end

-- The villager flies to the pedestal with the shoes in his hand, the camera follows. At the end of the track he hovers again.
Level5BehindTheScenes_MainGameObject["ToShoesTimePoint"] = function(timePointSec)
    startFlight(LOOK_LEFT, function()
        local toShoesTrack = villager:getNodeTrackComponentFromName("ToShoesTrack");
        toShoesTrack:reactOnEndOfPathReached(function(trackedGameObject)
            villagerFlying = false;
        end);
        toShoesTrack:setActivated(true);
        cameraComponent:getOwner():getNodeTrackComponentFromName("CameraToShoesTrack"):setActivated(true);
    end);
end

-- He puts the shoes down (drop-obj), lets them go when the hand is down, then he is happy about it.
Level5BehindTheScenes_MainGameObject["PlaceShoesTimePoint"] = function(timePointSec)
    villagerTargetDirection = LOOK_AT_SHOES;
    playVillagerGesture(ANIM_DROP);
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        releaseShoes();
    end, SHOES_RELEASE_TIME);
    mainGameObject:getLuaScriptComponent():callDelayedMethod(function()
        if (nil == villager or true == leaving) then
            do return end;
        end
        villagerSays(PLACE_LINES);
    end, SHOES_RELEASE_TIME + 0.3);
end

-- Up to the Pterodactyl. The camera moves back a bit, so both are in the picture.
Level5BehindTheScenes_MainGameObject["FlyUpTimePoint"] = function(timePointSec)
    startFlight(LOOK_RIGHT, function()
        local flyUpTrack = villager:getNodeTrackComponentFromName("FlyUpTrack");
        flyUpTrack:reactOnEndOfPathReached(function(trackedGameObject)
            villagerFlying = false;
            villagerTargetDirection = LOOK_AT_PTERODACTYL;
        end);
        flyUpTrack:setActivated(true);
        cameraComponent:getOwner():getNodeTrackComponentFromName("CameraFlyUpTrack"):setActivated(true);
    end);
end

Level5BehindTheScenes_MainGameObject["PterodactylTimePoint"] = function(timePointSec)
    villagerSays(PTERODACTYL_LINES);
end

Level5BehindTheScenes_MainGameObject["FinalTimePoint"] = function(timePointSec)
    villagerSays(FINAL_LINES);
end

Level5BehindTheScenes_MainGameObject["FadeOutTimePoint"] = function(timePointSec)
    -- He is not through yet: the fade out comes after his last line, see updateVillagerSpeech.
    if (true == villagerTalking or #pendingSpeeches > 0) then
        fadeOutWaiting = true;
        do return end;
    end
    startFadeOut();
end

Level5BehindTheScenes_MainGameObject["update"] = function(dt)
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
