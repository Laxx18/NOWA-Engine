module("Level5BehindTheScenes_MainGameObject", package.seeall);
-- Scene: Level5BehindTheScenes

require("init");

-- Behind the scenes of Level5. Pushed by PrehistoricLax.lua on top of the GameState (BehindTheScenesLevel5State), the first time the
-- player talks to Emma there. The villager of the intro brings the speed shoes to their pedestal, flies up to the Pterodactyl and
-- explains, why he can not help against it. At the end the scene fades out and the state is popped, then Emma talks in the GameState.
--
-- Attention: the module has an own name on purpose. There is only ONE Lua state for the whole game, a second 'MainGameObject' module
-- would replace the one of the paused GameState.
-- The flight is done by NodeTrackComponents (villager, the carried shoes and the camera use the same time positions, so they move
-- together). The waypoints are the VillagerNode_, ShoesNode_ and CameraNode_ game objects in the scene, the phases come from the
-- TimeLineComponent of this game object.

mainGameObject = nil;

local cameraComponent = nil;
local villager = nil;
local villagerSpeechBubble = nil;
local shoes = nil;
-- Set once the state is popped, so the fade out and a skip do not pop twice.
local leaving = false;
-- While set, the villager turns smoothly into this direction, see update. Only used while no node track moves him, the tracks set
-- the orientation of every keyframe themselves.
local villagerTargetDirection = nil;

local VILLAGER_TURN_SPEED = 4.0;
-- Half to the Pterodactyl, half to the viewer, reads better in a side view (like Emma in Level5).
local LOOK_AT_PTERODACTYL = Vector3(1, 0, 0.6);
local LOOK_AT_VIEWER = Vector3(0, 0, 1);

local INTRO_LINES =
{
    "Psst! Nobody can see me now. I work behind the scenes.",
    "I want to support Lax. But all the abilities at once would overwhelm him.",
    "So I help him step by step. A little gift here, a little magic there.",
    "These shoes will make him fast. I put them where he will find them."
};

local PLACE_LINES =
{
    "There! Placed with love, right where Lax will find them."
};

local PTERODACTYL_LINES =
{
    "Damn Luizius and his silly creatures. Look at the Pterodactyl!",
    "I do not have the power to crush him. He is immune against magic.",
    "But Lax can beat him with his stick!"
};

local FINAL_LINES =
{
    "Finally the shoes are placed and the savepoint is created with magic.",
    "Next we need a Stargate portal! Oh, what fun, hahaha!"
};

-- The captions of the villager, one after another, each as long as its text needs (speechDurationFor in init.lua).
local function villagerSays(lines)
    villagerSpeechBubble:setActivated(false);
    villagerSpeechBubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        villagerSpeechBubble:setCaptionAt(i - 1, lines[i]);
        villagerSpeechBubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i]));
    end
    villagerSpeechBubble:restartSequence();
    villagerSpeechBubble:setActivated(true);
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

    leaving = false;
    villagerTargetDirection = nil;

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
    cameraComponent = nil;
    villager = nil;
    shoes = nil;
end

Level5BehindTheScenes_MainGameObject["IntroTimePoint"] = function(timePointSec)
    villagerSays(INTRO_LINES);
end

-- The villager flies to the pedestal with the shoes in front of him, the camera follows.
Level5BehindTheScenes_MainGameObject["ToShoesTimePoint"] = function(timePointSec)
    villager:getNodeTrackComponentFromName("ToShoesTrack"):setActivated(true);
    shoes:getNodeTrackComponentFromName("ShoesToPlaceTrack"):setActivated(true);
    cameraComponent:getOwner():getNodeTrackComponentFromName("CameraToShoesTrack"):setActivated(true);
end

Level5BehindTheScenes_MainGameObject["PlaceShoesTimePoint"] = function(timePointSec)
    villagerSays(PLACE_LINES);
end

-- Up to the Pterodactyl. The camera moves back a bit, so both are in the picture.
Level5BehindTheScenes_MainGameObject["FlyUpTimePoint"] = function(timePointSec)
    local flyUpTrack = villager:getNodeTrackComponentFromName("FlyUpTrack");
    flyUpTrack:reactOnEndOfPathReached(function(trackedGameObject)
        villagerTargetDirection = LOOK_AT_PTERODACTYL;
    end);
    flyUpTrack:setActivated(true);
    cameraComponent:getOwner():getNodeTrackComponentFromName("CameraFlyUpTrack"):setActivated(true);
end

Level5BehindTheScenes_MainGameObject["PterodactylTimePoint"] = function(timePointSec)
    villagerSays(PTERODACTYL_LINES);
end

Level5BehindTheScenes_MainGameObject["FinalTimePoint"] = function(timePointSec)
    villagerTargetDirection = LOOK_AT_VIEWER;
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
    if (nil == villager or nil == villagerTargetDirection) then
        do return end;
    end

    local resultOrientation = MathHelper:faceDirectionSlerp(villager:getOrientation(), villagerTargetDirection, villager:getDefaultDirection(), dt, VILLAGER_TURN_SPEED);
    villager:getSceneNode():setOrientation(resultOrientation);
end
