module("EmmaLevel38", package.seeall);
-- Scene: Level38

require("init");

-- Emma in the village of Level38, in front of her shop. Like Agathe in Level36 (AgatheLevel36.lua): she turns to the player and waves
-- when he comes near. Talked to with the 'Talk' verb (talkToNpc in PrehistoricLax.lua), her lines are in EMMA_LEVEL38 (init.lua).
-- While nobody talks to her, she plays her idle clips at random one after the other (every clip of her mesh with "Idle" in its name),
-- so she does not stand there like a statue.
-- After her lines (and the answer of the player) her shop opens: openShop with SHOP_EMMA (init.lua), the logic is in PlayerShop.lua, the
-- ShopState in PrehistoricLax.lua. Her shelf (MyGUIItemBoxComponent "Shop") and the answers (SpeechDecisionComponent) are on her in the
-- scene. Every line of the shop in her bubble ends in reactOnSpeechDone too, it is handed to shopSpeechDone.

local emmaLevel38 = nil;
local player = nil;
local emmaSpeechBubble = nil;
local animationBlender = nil;
local waving = false;
local waveTime = 0.0;
local playerNear = false;
-- The phase whose lines are in the bubble now ("first" or "again").
local linesPhase = nil;
-- The idle clips found on her mesh, the one that plays now and how long it plays already.
local idleClips = {};
local currentIdle = nil;
local idleTime = 0.0;
-- Her greeting is through: the shop opens, once the player is out of the talk (his answer).
local shopPending = false;
local shopPendingTime = 0.0;
local SHOP_OPEN_TIMEOUT = 2.0;

local function config()
    return EMMA_LEVEL38;
end

-- Collects every clip with "Idle" in its name. Attention: hasAnimation only knows registered clips, so the names come from
-- getAllAvailableAnimationNames.
local function findIdleClips()
    idleClips = {};
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        if (nil ~= string.find(string.lower(clipName), "idle", 1, true)) then
            idleClips[#idleClips + 1] = clipName;
        end
    end
    if (0 == #idleClips) then
        idleClips[1] = config().idleAnimation;
    end
end

-- Another idle clip than the one before (when there are several), played once. updateIdle takes the next one when it is complete.
local function playRandomIdle()
    if (nil == animationBlender or 0 == #idleClips) then
        do return end;
    end
    local nextIdle = idleClips[math.random(1, #idleClips)];
    if (#idleClips > 1) then
        local tries = 0;
        while (nextIdle == currentIdle and tries < 8) do
            nextIdle = idleClips[math.random(1, #idleClips)];
            tries = tries + 1;
        end
    end
    animationBlender:blend6(nextIdle, AnimationBlender.BLEND_WHILE_ANIMATING, config().blendTime, false);
    currentIdle = nextIdle;
    idleTime = 0.0;
end

local function updateIdle(dt)
    if (true == waving or nil == animationBlender) then
        do return end;
    end
    idleTime = idleTime + dt;
    -- The time check skips the first frames, in which the blender may still report the clip before as complete.
    if (idleTime > config().blendTime and true == animationBlender:isComplete()) then
        playRandomIdle();
    end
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
    if (waveTime > config().blendTime and true == animationBlender:isComplete()) then
        waving = false;
        playRandomIdle();
    end
end

-- Puts the lines of the current phase into her bubble, only when the phase changed. Not while she talks.
local function refreshLines()
    local phase = getEmmaLevel38Phase();
    if (phase == linesPhase) then
        do return end;
    end
    if (nil ~= emmaSpeechBubble and true == emmaSpeechBubble:isActivated()) then
        do return end;
    end
    local lines = getEmmaLevel38Lines(phase);
    setNpcLines(emmaSpeechBubble, lines);
    linesPhase = phase;
end

-- The player answers in his own bubble and stands still until he is through (TalkState in PrehistoricLax.lua).
local function playerAnswers(answer)
    if (nil == player or nil == answer) then
        do return end;
    end
    local playerSpeechBubble = player:getSpeechBubbleComponent();
    playerSpeechBubble:setActivated(false);
    playerSpeechBubble:setCaptionCount(1);
    -- Attention: the captions of the component start at index 0.
    playerSpeechBubble:setCaptionAt(0, answer);
    playerSpeechBubble:setSpeechDurationAt(0, speechDurationFor(answer));
    playerSpeechBubble:restartSequence();
    playerSpeechBubble:setActivated(true);
    if (nil ~= holdTalk) then
        holdTalk(getSpeechSequenceTime(playerSpeechBubble) + 0.6);
    end
end

-- The shop opens after the talk (the player answered). Skipped with B, her lines did not end: no shop then, the next 'Talk' starts again.
-- openShop only works from the walking state: tried for SHOP_OPEN_TIMEOUT seconds, e.g. while the talk state is just being left.
local function updateShopOpen(dt)
    if (false == shopPending or nil == openShop) then
        do return end;
    end
    if (nil ~= isPlayerInTalk and true == isPlayerInTalk()) then
        do return end;
    end
    shopPendingTime = shopPendingTime + dt;
    if (true == openShop(emmaLevel38, SHOP_EMMA) or shopPendingTime > SHOP_OPEN_TIMEOUT) then
        shopPending = false;
    end
end

EmmaLevel38 = {}

EmmaLevel38["connect"] = function(gameObject)
    emmaLevel38 = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName("PrehistoricLax");

    -- The bubble always faces the camera, like the one of the player.
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    emmaSpeechBubble = emmaLevel38:getSpeechBubbleComponent();
    if (nil ~= cameraGameObject) then
        emmaSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    end
    emmaSpeechBubble:setActivated(false);

    animationBlender = emmaLevel38:getAnimationComponentV2():getAnimationBlender();
    waving = false;
    playerNear = false;
    linesPhase = nil;
    currentIdle = nil;
    shopPending = false;
    findIdleClips();
    playRandomIdle();
    refreshLines();

    -- Emma is through with her lines: the flag, she waves and the player answers.
    emmaSpeechBubble:reactOnSpeechDone(function()
        -- A line of the shop (welcome, question, refusal, thanks, goodbye): the shop goes on. Her talk lines are put back afterwards.
        if (nil ~= isShopSpeech and true == isShopSpeech()) then
            linesPhase = nil;
            shopSpeechDone();
            do return end;
        end

        emmaSpeechBubble:setActivated(false);
        wave();

        local phase = getEmmaLevel38Phase();
        local lines, answer = getEmmaLevel38Lines(phase);
        setWorldFlag(config().greetedFlag);
        playerAnswers(answer);
        shopPending = true;
        shopPendingTime = 0.0;
    end);
end

EmmaLevel38["disconnect"] = function()
    -- The closure of reactOnSpeechDone is cleared by the SpeechBubbleComponent itself on disconnect.
    if (nil ~= emmaSpeechBubble) then
        emmaSpeechBubble:setActivated(false);
    end
    emmaSpeechBubble = nil;
    animationBlender = nil;
    waving = false;
    linesPhase = nil;
    currentIdle = nil;
    idleClips = {};
    shopPending = false;
    player = nil;
    emmaLevel38 = nil;
end

EmmaLevel38["update"] = function(dt)
    if (nil == player or nil == emmaLevel38) then
        do return end;
    end

    updateWave(dt);
    updateIdle(dt);
    refreshLines();
    updateShopOpen(dt);

    local c = config();
    local defaultDirection = emmaLevel38:getDefaultDirection();
    local delta = player:getPosition() - emmaLevel38:getPosition();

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

    local resultOrientation = MathHelper:faceDirectionSlerp(emmaLevel38:getOrientation(), direction, defaultDirection, dt, c.turnSpeed);
    emmaLevel38:getSceneNode():setOrientation(resultOrientation);
end
