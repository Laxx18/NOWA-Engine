module("AgatheLevel10", package.seeall);
-- Scene: Level10

require("init");

-- Agathe in Level10, a friend of Emma. Same behaviour as Emma in Level5 (EmmaLevel5.lua): she turns to the player and
-- waves when he comes near. Talked to with the 'Talk' verb (talkToNpc in PrehistoricLax.lua). Before the first talk the
-- cutscene Level10BehindTheScenes runs once (CUTSCENES_BEFORE_TALK in init.lua).
-- Her riddle is in the scene (her SpeechBubbleComponent), so the texts can be changed in the editor. It leads to the
-- geocache of this level: the three numbers of the mirror in Level4 give a cell on the exploration map. A marker of the
-- player in that cell makes the treasure chest appear, see GEOCACHES in init.lua.

-- Horizontal distance from which Agathe turns to the player, and back to her own direction when he leaves.
local TURN_DISTANCE = 7.0;
-- Vertical distance, so the player on another floor does not count.
local TURN_HEIGHT = 2.5;
-- How fast she turns (passed to MathHelper:faceDirectionSlerp).
local TURN_SPEED = 6.0;
-- 0 = Agathe turns completely to the side towards the player (profile). A bit of her own direction keeps her
-- half turned towards the viewer, which reads better in a side view.
local KEEP_FACING_VIEWER = 0.35;

-- The answer of the player after the riddle. A different one, once the treasure has been found.
local PLAYER_ANSWER = "Numbers, a mirror and math. I liked it better when girls just said hello.";
local PLAYER_ANSWER_FOUND = "Already found it. Who is the cleverest caveman in the whole land? Exactly.";

local IDLE_ANIMATION = "Girl 2 Idle";
local WAVE_ANIMATION = "Girl 2 Wave";
local BLEND_TIME = 0.2;
-- The player has to go this much further away than TURN_DISTANCE, before Agathe waves again when he comes back.
-- So she does not wave all the time when he stands at the border.
local WAVE_REARM_DISTANCE = 3.0;

local agatheLevel10 = nil;
local player = nil;
local agatheSpeechBubble = nil;
local animationBlender = nil;
local waving = false;
local waveTime = 0.0;
local playerNear = false;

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

AgatheLevel10 = {}

AgatheLevel10["connect"] = function(gameObject)
    agatheLevel10 = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName("PrehistoricLax");

    -- The bubble always faces the camera, like the one of the player.
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    agatheSpeechBubble = agatheLevel10:getSpeechBubbleComponent();
    if (nil ~= cameraGameObject) then
        agatheSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    end
    agatheSpeechBubble:setActivated(false);

    animationBlender = agatheLevel10:getAnimationComponentV2():getAnimationBlender();
    waving = false;
    playerNear = false;

    -- Agathe is done with her riddle: she waves and the player answers.
    agatheSpeechBubble:reactOnSpeechDone(function()
        agatheSpeechBubble:setActivated(false);
        wave();

        if (nil == player) then
            do return end;
        end

        local answer = PLAYER_ANSWER;
        if (true == isGeocacheFound("Level10")) then
            answer = PLAYER_ANSWER_FOUND;
        end

        local playerSpeechBubble = player:getSpeechBubbleComponent();
        playerSpeechBubble:setActivated(false);
        -- Back to one caption, a sequence the player said before would go on after the answer (see say in PrehistoricLax.lua).
        playerSpeechBubble:setCaptionCount(1);
        playerSpeechBubble:setCaption(answer);
        playerSpeechBubble:setSpeechDuration(speechDurationFor(answer));
        playerSpeechBubble:setActivated(true);

        -- The player stands still while Agathe talks (TalkState in PrehistoricLax.lua). He stays so, until his answer is through.
        if (nil ~= holdTalk) then
            holdTalk(getSpeechSequenceTime(playerSpeechBubble));
        end
    end);
end

AgatheLevel10["disconnect"] = function()
    -- The closure of reactOnSpeechDone is cleared by the SpeechBubbleComponent itself on disconnect.
    if (nil ~= agatheSpeechBubble) then
        agatheSpeechBubble:setActivated(false);
    end
    agatheSpeechBubble = nil;
    animationBlender = nil;
    waving = false;
    player = nil;
    agatheLevel10 = nil;
end

AgatheLevel10["update"] = function(dt)
    if (nil == player or nil == agatheLevel10) then
        do return end;
    end

    updateWave(dt);

    local defaultDirection = agatheLevel10:getDefaultDirection();
    local delta = player:getPosition() - agatheLevel10:getPosition();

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

    local resultOrientation = MathHelper:faceDirectionSlerp(agatheLevel10:getOrientation(), direction, defaultDirection, dt, TURN_SPEED);
    agatheLevel10:getSceneNode():setOrientation(resultOrientation);
end
