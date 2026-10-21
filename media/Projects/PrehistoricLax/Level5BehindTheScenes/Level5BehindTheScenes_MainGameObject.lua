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

-- The villager (Villager1.mesh) has many animations, see the AnimationBlenderV2 log. In the air he hops ('jump-01'), so the flight does not
-- look like a stiff hovering. On the ground he idles. A line can bring its own gesture, it plays once and the villager goes back to the
-- base animation.
local ANIM_AIR = "jump-01";
local ANIM_GROUND = "idle-01";
local ANIM_BLEND_TIME = 0.2;
local ANIM_DROP = "drop-obj";

-- The villager stands on the ground between the landing at the pedestal and the flight up, see villagerBaseAnimation.
local villagerOnGround = false;
-- The gesture that is running, or nil. It plays once, see updateVillagerAnimation.
local villagerGesture = nil;
local villagerGestureTime = 0;
-- The lines that are up in the speech bubble and the caption, whose gesture was played last. -1 = none yet.
local currentLines = nil;
local lastCaptionIndex = -1;

-- Each line: the text and optionally the gesture, which plays once when the line comes up.
local INTRO_LINES =
{
    { text = "Psst! Nobody can see me now. I work behind the scenes." },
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
    if (true == villagerOnGround) then
        return ANIM_GROUND;
    end
    return ANIM_AIR;
end

-- Back to hopping in the air or idling on the ground, e.g. after a gesture or at the landing.
local function playVillagerBaseAnimation()
    villagerGesture = nil;
    villagerAnimation:blend6(villagerBaseAnimation(), AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, true);
end

local function playVillagerGesture(animationName)
    villagerGesture = animationName;
    villagerGestureTime = 0;
    villagerAnimation:blend6(animationName, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, false);
end

-- The captions of the villager, one after another, each as long as its text needs (speechDurationFor in init.lua).
local function villagerSays(lines)
    villagerSpeechBubble:setActivated(false);
    villagerSpeechBubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        villagerSpeechBubble:setCaptionAt(i - 1, lines[i].text);
        villagerSpeechBubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i].text));
    end
    villagerSpeechBubble:restartSequence();
    villagerSpeechBubble:setActivated(true);

    -- The gestures follow the captions, see updateVillagerAnimation.
    currentLines = lines;
    lastCaptionIndex = -1;
end

-- Every frame: the gesture of a caption, that just came up, and back to the base animation, once a gesture is through.
local function updateVillagerAnimation(dt)
    if (nil ~= currentLines and true == villagerSpeechBubble:isActivated()) then
        local captionIndex = villagerSpeechBubble:getCurrentCaptionIndex();
        if (captionIndex ~= lastCaptionIndex) then
            lastCaptionIndex = captionIndex;
            local line = currentLines[captionIndex + 1];
            if (nil ~= line and nil ~= line.gesture) then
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
    villagerOnGround = false;
    currentLines = nil;
    lastCaptionIndex = -1;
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
    currentLines = nil;
    cameraComponent = nil;
    villager = nil;
    shoes = nil;
end

Level5BehindTheScenes_MainGameObject["IntroTimePoint"] = function(timePointSec)
    villagerSays(INTRO_LINES);
end

-- The villager flies to the pedestal with the shoes in his hand, the camera follows. At the end of the track he lands.
Level5BehindTheScenes_MainGameObject["ToShoesTimePoint"] = function(timePointSec)
    startFlight(LOOK_LEFT, function()
        local toShoesTrack = villager:getNodeTrackComponentFromName("ToShoesTrack");
        toShoesTrack:reactOnEndOfPathReached(function(trackedGameObject)
            villagerOnGround = true;
            if (nil == villagerGesture) then
                playVillagerBaseAnimation();
            end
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
    -- A hop into the air right away, while he still turns.
    villagerOnGround = false;
    playVillagerBaseAnimation();
    startFlight(LOOK_RIGHT, function()
        local flyUpTrack = villager:getNodeTrackComponentFromName("FlyUpTrack");
        flyUpTrack:reactOnEndOfPathReached(function(trackedGameObject)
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
    local fadeOutComponent = mainGameObject:getFadeComponentFromIndex(1);
    fadeOutComponent:reactOnFadeCompleted(function()
        leaveCutscene();
    end);
    fadeOutComponent:setActivated(true);
end

Level5BehindTheScenes_MainGameObject["update"] = function(dt)
    if (nil == villager) then
        do return end;
    end

    updateVillagerAnimation(dt);

    if (nil == villagerTargetDirection) then
        do return end;
    end

    local resultOrientation = MathHelper:faceDirectionSlerp(villager:getOrientation(), villagerTargetDirection, villager:getDefaultDirection(), dt, VILLAGER_TURN_SPEED);
    villager:getSceneNode():setOrientation(resultOrientation);
end
