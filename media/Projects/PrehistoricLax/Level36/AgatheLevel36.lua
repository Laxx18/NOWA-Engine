module("AgatheLevel36", package.seeall);
-- Scene: Level36

require("init");

-- Agathe in Level36, in front of the wall with the upper HeavyBrick. Like Agathe in Level10 (AgatheLevel10.lua): she turns to the player
-- and waves when he comes near. Talked to with the 'Talk' verb (talkToNpc in PrehistoricLax.lua).
-- Her lines depend on how far the player got (AGATHE_LEVEL36 and getAgatheLevel36Phase in init.lua):
--   first talk:      small talk about Valentine's Day and the missing flowers, then the riddle of the diving goggles. Lax answers and
--                    then notices that he forgot Valentine's Day (forgotLine).
--   flowers given:   ('Use' with the FlowerItem in front of her, giveAgatheFlowers in PrehistoricLax.lua) Lax gives them, then the
--                    exchange of getAgatheLevel36ThanksDialog (init.lua) runs here step by step: her bubble and his bubble take turns,
--                    she ends with the riddle of the secret way under the world.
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
-- The exchange after the flowers (startAgatheLevel36Thanks): { steps, index, waitTimer, waitingForAgathe }, nil when none runs.
local dialog = nil;
-- A breath between two speakers, and how much longer the player is held than a line needs.
local DIALOG_PAUSE = 0.2;
local DIALOG_HOLD_EXTRA = 0.6;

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
    -- The exchange sets her lines itself.
    if (nil ~= dialog) then
        do return end;
    end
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

-- The player says one or more lines (one caption each). Returns the seconds he needs for them.
local function playerSays(lines)
    if (nil == player or nil == lines or 0 == #lines) then
        return 0;
    end

    local playerSpeechBubble = player:getSpeechBubbleComponent();
    playerSpeechBubble:setActivated(false);
    -- Exactly these captions, a sequence the player said before would go on after them (see say in PrehistoricLax.lua).
    playerSpeechBubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        playerSpeechBubble:setCaptionAt(i - 1, lines[i]);
        playerSpeechBubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i]));
    end
    playerSpeechBubble:restartSequence();
    playerSpeechBubble:setActivated(true);

    -- The player stands still while Agathe talks (TalkState in PrehistoricLax.lua). He stays so, until his lines are through.
    local seconds = getSpeechSequenceTime(playerSpeechBubble);
    if (nil ~= holdTalk) then
        holdTalk(seconds + DIALOG_HOLD_EXTRA);
    end
    return seconds;
end

local function playerAnswers(answer)
    if (nil == answer) then
        do return end;
    end
    playerSays({ answer });
end

-- The exchange after the flowers is through or broken off: from now on her second riddle counts as told only when it was through.
local function endDialog(complete)
    if (true == complete) then
        setWorldFlag(config().riddle2Flag);
    end
    dialog = nil;
end

-- The next step of the exchange: her bubble (on to the next step when she is through, reactOnSpeechDone) or his bubble (on after
-- his lines, waitTimer).
local function runDialogStep()
    dialog.index = dialog.index + 1;
    local step = dialog.steps[dialog.index];
    if (nil == step) then
        endDialog(true);
        do return end;
    end
    -- B pressed (or the talk ran out): no more lines, the next 'Talk' tells the thanks and the riddle in one go.
    if (nil ~= isPlayerInTalk and false == isPlayerInTalk()) then
        endDialog(false);
        do return end;
    end

    if ("Agathe" == step.who) then
        setNpcLines(agatheSpeechBubble, step.lines);
        agatheSpeechBubble:restartSequence();
        agatheSpeechBubble:setActivated(true);
        if (nil ~= holdTalk) then
            holdTalk(getSpeechSequenceTime(agatheSpeechBubble) + DIALOG_HOLD_EXTRA);
        end
        dialog.waitingForAgathe = true;
        dialog.waitTimer = 0;
        wave();
    else
        dialog.waitingForAgathe = false;
        dialog.waitTimer = playerSays(step.lines) + DIALOG_PAUSE;
    end
end

-- From giveAgatheFlowers (PrehistoricLax.lua), right after Lax said giveLine. Published, this script is a module of its own.
function startAgatheLevel36Thanks()
    if (nil == agatheLevel36 or nil == agatheSpeechBubble) then
        do return end;
    end
    dialog = { steps = getAgatheLevel36ThanksDialog(), index = 0, waitingForAgathe = false,
               waitTimer = speechDurationFor(config().giveLine) + DIALOG_PAUSE };
end
_G.startAgatheLevel36Thanks = startAgatheLevel36Thanks;

local function updateDialog(dt)
    if (nil == dialog or true == dialog.waitingForAgathe) then
        do return end;
    end
    dialog.waitTimer = dialog.waitTimer - dt;
    if (dialog.waitTimer <= 0) then
        runDialogStep();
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
    dialog = nil;
    refreshLines();

    -- Agathe is through with her lines: the flags of what she told, she waves and the player answers.
    agatheSpeechBubble:reactOnSpeechDone(function()
        agatheSpeechBubble:setActivated(false);
        wave();

        -- Within the exchange after the flowers: on to his next lines.
        if (nil ~= dialog) then
            if (true == dialog.waitingForAgathe) then
                dialog.waitingForAgathe = false;
                dialog.waitTimer = DIALOG_PAUSE;
            end
            do return end;
        end

        local phase = getAgatheLevel36Phase();
        local lines, answer = getAgatheLevel36Lines(phase);
        if ("first" == phase) then
            setWorldFlag(config().riddle1Flag);
            -- His answer, then it dawns on him: Valentine's Day.
            playerSays({ answer, config().forgotLine });
            do return end;
        elseif ("riddle1Again" == phase) then
            setWorldFlag(config().riddle1Flag);
        elseif ("thanks" == phase) then
            setWorldFlag(config().riddle2Flag);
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
    dialog = nil;
    player = nil;
    agatheLevel36 = nil;
end

AgatheLevel36["update"] = function(dt)
    if (nil == player or nil == agatheLevel36) then
        do return end;
    end

    updateWave(dt);
    updateDialog(dt);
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
