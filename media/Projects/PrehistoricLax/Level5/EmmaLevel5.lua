module("EmmaLevel5", package.seeall);
-- Scene: Level5

require("init");

-- Emma in Level5. Turns to the player and waves to him when he comes near. After she explained the savepoint (her
-- speech bubble, started by the 'Talk' verb, see talkToNpc in PrehistoricLax.lua), she waves again and the player
-- answers in his own speech bubble.
-- The captions of Emma are in the scene (her SpeechBubbleComponent), so the texts can be changed in the editor.

-- Horizontal distance from which Emma turns to the player, and back to her own direction when he leaves.
local TURN_DISTANCE = 7.0;
-- Vertical distance, so the player on another floor does not count.
local TURN_HEIGHT = 2.5;
-- How fast she turns (passed to MathHelper:faceDirectionSlerp).
local TURN_SPEED = 6.0;
-- 0 = Emma turns completely to the side towards the player (profile). A bit of her own direction keeps her
-- half turned towards the viewer, which reads better in a side view.
local KEEP_FACING_VIEWER = 0.35;

local PLAYER_ANSWER = "Whoa! I absolutely have to try that!";

local IDLE_ANIMATION = "Girl 1 Idle";
local WAVE_ANIMATION = "Girl 1 Wave";
local BLEND_TIME = 0.2;
-- The player has to go this much further away than TURN_DISTANCE, before Emma waves again when he comes back.
-- So she does not wave all the time when he stands at the border.
local WAVE_REARM_DISTANCE = 3.0;

local emmaLevel5 = nil;
local player = nil;
local emmaSpeechBubble = nil;
local animationBlender = nil;
local waving = false;
local waveTime = 0.0;
local playerNear = false;
-- Counts down the answer of the player after the talk. At 0 he may move again, see releasePlayer.
local releaseTimer = 0;

local function releasePlayer()
    releaseTimer = 0;
    if (nil == player) then
        do return end;
    end
    -- Releases only, if 'talk' is the owner of the lock (startConversation in PrehistoricLax.lua).
    player:getPlayerControllerJumpNRunComponent():lockMovement("talk", false);
end

local function updateRelease(dt)
    if (releaseTimer <= 0) then
        do return end;
    end
    releaseTimer = releaseTimer - dt;
    if (releaseTimer <= 0) then
        releasePlayer();
    end
end

local function wave()
    if (nil == animationBlender) then
        do return end;
    end
    animationBlender:blend6(WAVE_ANIMATION, AnimationBlender.BLEND_WHILE_ANIMATING, BLEND_TIME, false);
    waving = true;
    waveTime = 0.0;
end

local function updateWave(dt)
    if (false == waving) then
        do return end;
    end
    waveTime = waveTime + dt;
    -- The time check skips the first frames, in which the blender may still report the idle as complete.
    if (waveTime > BLEND_TIME and true == animationBlender:isComplete()) then
        animationBlender:blend6(IDLE_ANIMATION, AnimationBlender.BLEND_WHILE_ANIMATING, BLEND_TIME, true);
        waving = false;
    end
end

EmmaLevel5 = {}

EmmaLevel5["connect"] = function(gameObject)
    emmaLevel5 = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName("PrehistoricLax");

    -- The bubble always faces the camera, like the one of the player.
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    emmaSpeechBubble = emmaLevel5:getSpeechBubbleComponent();
    emmaSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    emmaSpeechBubble:setActivated(false);

    animationBlender = emmaLevel5:getAnimationComponentV2():getAnimationBlender();
    waving = false;
    playerNear = false;
    releaseTimer = 0;

    -- Emma is done with her explanation: she waves and the player answers.
    emmaSpeechBubble:reactOnSpeechDone(function()
        emmaSpeechBubble:setActivated(false);
        wave();

        if (nil == player) then
            do return end;
        end

        local playerSpeechBubble = player:getSpeechBubbleComponent();
        playerSpeechBubble:setActivated(false);
        playerSpeechBubble:setCaption(PLAYER_ANSWER);
        playerSpeechBubble:setSpeechDuration(speechDurationFor(PLAYER_ANSWER));
        playerSpeechBubble:setActivated(true);

        -- The player was locked by 'Talk' (startConversation in PrehistoricLax.lua). He may move again, once his answer is said.
        releaseTimer = speechDurationFor(PLAYER_ANSWER);
    end);
end

EmmaLevel5["disconnect"] = function()
    -- A scene change in the middle of the talk must not leave the player locked.
    if (releaseTimer > 0) then
        releasePlayer();
    end
    -- The closure of reactOnSpeechDone is cleared by the SpeechBubbleComponent itself on disconnect.
    if (nil ~= emmaSpeechBubble) then
        emmaSpeechBubble:setActivated(false);
    end
    emmaSpeechBubble = nil;
    animationBlender = nil;
    waving = false;
    player = nil;
    emmaLevel5 = nil;
end

EmmaLevel5["update"] = function(dt)
    if (nil == player or nil == emmaLevel5) then
        do return end;
    end

    updateWave(dt);
    updateRelease(dt);

    local defaultDirection = emmaLevel5:getDefaultDirection();
    local delta = player:getPosition() - emmaLevel5:getPosition();

    -- Player near: look at him (only left or right, this is a side view), else back to her own direction.
    local direction = defaultDirection;
    if (math.abs(delta.x) <= TURN_DISTANCE and math.abs(delta.y) <= TURN_HEIGHT and math.abs(delta.x) > 0.05) then
        local side = 1.0;
        if (delta.x < 0) then
            side = -1.0;
        end
        direction = Vector3(side + defaultDirection.x * KEEP_FACING_VIEWER, 0, defaultDirection.z * KEEP_FACING_VIEWER);

        -- Greeting, once each time he comes near
        if (false == playerNear) then
            playerNear = true;
            wave();
        end
    elseif (math.abs(delta.x) > TURN_DISTANCE + WAVE_REARM_DISTANCE or math.abs(delta.y) > TURN_HEIGHT) then
        playerNear = false;
    end

    local resultOrientation = MathHelper:faceDirectionSlerp(emmaLevel5:getOrientation(), direction, defaultDirection, dt, TURN_SPEED);
    emmaLevel5:getSceneNode():setOrientation(resultOrientation);
end
