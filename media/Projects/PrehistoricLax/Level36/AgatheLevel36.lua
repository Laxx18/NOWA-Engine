module("AgatheLevel36", package.seeall);
-- Scene: Level36

require("init");

-- Agathe in Level36, in front of the wall with the upper HeavyBrick. Like Agathe in Level10 (AgatheLevel10.lua): she turns to the player
-- and waves when he comes near. Talked to with the 'Talk' verb (talkToNpc in PrehistoricLax.lua).
-- Her lines depend on how far the player got (AGATHE_LEVEL36 and getAgatheLevel36Phase in init.lua):
--   first talk:      small talk about Valentine's Day and the missing flowers, then the riddle of the diving goggles.
--   flowers given:   ('Use' with the FlowerItem in front of her, giveAgatheFlowers in PrehistoricLax.lua) thanks and the riddle of the
--                    secret way under the world.
-- The flags are set, when she is through with her lines (reactOnSpeechDone), so a talk broken off is told again.

local agatheLevel36 = nil;
local player = nil;
local agatheSpeechBubble = nil;
local animationBlender = nil;
local waving = false;
local waveTime = 0.0;
local playerNear = false;
-- The phase whose lines are in the bubble now. Changes (e.g. the flowers) set the lines again.
local linesPhase = nil;

local function config()
    return AGATHE_LEVEL36;
end

local function wave()
    if (nil == animationBlender) then
        do return end;
    end
    animationBlender:blend6(config().waveAnimation, AnimationBlender.BLEND_WHILE_ANIMATING, config().blendTime, false);
    waving = true;
    waveTime = 0.0;
end

local function updateWave(dt)
    if (false == waving) then
        do return end;
    end
    waveTime = waveTime + dt;
    -- The time check skips the first frames, in which the blender may still report the idle as complete.
    if (waveTime > config().blendTime and true == animationBlender:isComplete()) then
        animationBlender:blend6(config().idleAnimation, AnimationBlender.BLEND_WHILE_ANIMATING, config().blendTime, true);
        waving = false;
    end
end

-- Puts the lines of the current phase into her bubble, only when the phase changed. Not while she talks.
local function refreshLines()
    local phase = getAgatheLevel36Phase();
    if (phase == linesPhase) then
        do return end;
    end
    if (nil ~= agatheSpeechBubble and true == agatheSpeechBubble:isActivated()) then
        do return end;
    end
    local lines = getAgatheLevel36Lines(phase);
    setNpcLines(agatheSpeechBubble, lines);
    linesPhase = phase;
end

local function playerAnswers(answer)
    if (nil == player or nil == answer) then
        do return end;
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
end

AgatheLevel36 = {}

AgatheLevel36["connect"] = function(gameObject)
    agatheLevel36 = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName("PrehistoricLax");

    -- The bubble always faces the camera, like the one of the player.
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    agatheSpeechBubble = agatheLevel36:getSpeechBubbleComponent();
    if (nil ~= cameraGameObject) then
        agatheSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    end
    agatheSpeechBubble:setActivated(false);

    animationBlender = agatheLevel36:getAnimationComponentV2():getAnimationBlender();
    waving = false;
    playerNear = false;
    linesPhase = nil;
    refreshLines();

    -- Agathe is through with her lines: the flags of what she told, she waves and the player answers.
    agatheSpeechBubble:reactOnSpeechDone(function()
        agatheSpeechBubble:setActivated(false);
        wave();

        local phase = getAgatheLevel36Phase();
        local lines, answer = getAgatheLevel36Lines(phase);
        if ("first" == phase or "riddle1Again" == phase) then
            setWorldFlag(config().riddle1Flag);
        else
            -- "riddle2Again" also tells the riddle of the goggles, if the flowers came before the first talk.
            setWorldFlag(config().riddle1Flag);
            setWorldFlag(config().riddle2Flag);
        end

        playerAnswers(answer);
    end);
end

AgatheLevel36["disconnect"] = function()
    -- The closure of reactOnSpeechDone is cleared by the SpeechBubbleComponent itself on disconnect.
    if (nil ~= agatheSpeechBubble) then
        agatheSpeechBubble:setActivated(false);
    end
    agatheSpeechBubble = nil;
    animationBlender = nil;
    waving = false;
    linesPhase = nil;
    player = nil;
    agatheLevel36 = nil;
end

AgatheLevel36["update"] = function(dt)
    if (nil == player or nil == agatheLevel36) then
        do return end;
    end

    updateWave(dt);
    refreshLines();

    local c = config();
    local defaultDirection = agatheLevel36:getDefaultDirection();
    local delta = player:getPosition() - agatheLevel36:getPosition();

    -- Player near: look at him (only left or right, this is a side view), else back to her own direction.
    local direction = defaultDirection;
    if (math.abs(delta.x) <= c.turnDistance and math.abs(delta.y) <= c.turnHeight and math.abs(delta.x) > 0.05) then
        local side = 1.0;
        if (delta.x < 0) then
            side = -1.0;
        end
        direction = Vector3(side + defaultDirection.x * c.keepFacingViewer, 0, defaultDirection.z * c.keepFacingViewer);

        -- Greeting, once each time he comes near
        if (false == playerNear) then
            playerNear = true;
            wave();
        end
    elseif (math.abs(delta.x) > c.turnDistance + c.waveRearmDistance or math.abs(delta.y) > c.turnHeight) then
        playerNear = false;
    end

    local resultOrientation = MathHelper:faceDirectionSlerp(agatheLevel36:getOrientation(), direction, defaultDirection, dt, c.turnSpeed);
    agatheLevel36:getSceneNode():setOrientation(resultOrientation);
end
