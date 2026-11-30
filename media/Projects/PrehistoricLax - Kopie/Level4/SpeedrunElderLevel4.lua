module("SpeedrunElderLevel4", package.seeall);
-- Scene: Level4

require("init");

-- The elder (Villager1.mesh, the same one who works behind the scenes) in Level4. He is only there for a speedrunner: whoever reaches
-- Level4 within SPEEDRUN_ELDER.maxPlayTime seconds of play time (Session.playTime) finds him standing on the ground behind the thorns. Else he is
-- hidden and no point of interest (setNpcAway in init.lua).
--
-- The talk ('Talk' verb, talkToNpc in PrehistoricLax.lua starts his speech bubble with the caption of the scene):
--   1. Elder: "What? You are already here? Are you a speedrunner?"   (caption of the scene)
--   2. Lax:   "Beep beep!"                                           (the speech bubble of the player)
--   3. Elder: OFFER_LINE, the bubble stays up (Keep Caption) ...
--   4. ... and the SpeechDecisionComponent shows the answers of Lax one below the other above the status bar (like in Gothic).
--   5. Lax says the picked answer in his bubble, then:
--      "Oh, cool!":                  a spell, the player is set to SPEEDRUN_ELDER.targetLevel (Session.pendingPlayerLevel, applied by
--                                    PrehistoricLax.lua), the elder vanishes.
--      "No, thanks. I will just ...": nothing happens, the elder flies out of the picture.
-- Either way he is gone for good in this run (world flag SPEEDRUN_ELDER.flag, part of the save game).
-- The player stands still meanwhile (TalkState in PrehistoricLax.lua), it waits while the answers are shown. B skips the talk before
-- the answers are up, he then starts from the beginning with the next 'Talk'.
-- The texts are English, the speech bubbles and the answers show them in the language of the player (Translations/German.txt).

-- Horizontal distance from which the elder turns to the player.
local TURN_DISTANCE = 7.0;
-- Vertical distance, so the player on another floor does not count.
local TURN_HEIGHT = 3.0;
-- How fast he turns (passed to MathHelper:faceDirectionSlerp).
local TURN_SPEED = 6.0;
-- 0 = he turns completely to the side towards the player (profile). A bit of the view direction keeps him half turned towards the viewer.
local KEEP_FACING_VIEWER = 0.35;
-- To the viewer. Attention: not his default direction, that is the direction his mesh looks at without rotation (1 0 0).
local LOOK_AT_VIEWER = Vector3(0, 0, 1);

local PLAYER_ANSWER = "Beep beep!";
local OFFER_LINE = "Ok, do not tell anyone, but I can give you tons of experience with my magic. Is that fine?";

-- The answers are the 'Options' of the SpeechDecisionComponent in Level4.scene: the first one ("Oh, cool!") takes the offer.
local ANSWER_TAKE = 0;

-- The SpeechBubbleComponent holds every finished caption this long on top of its duration (typewriter, CAPTION_HOLD_AFTER_REVEAL_SECONDS).
local SPEECH_HOLD_AFTER_REVEAL = 3.0;
-- A little extra, so the player is not let go between two lines.
local TALK_HOLD_EXTRA = 1.0;

-- Lax says the picked answer this long (typewriter plus a short pause), before the elder reacts.
local REPLY_PAUSE = 0.8;

-- Taken: seconds into the spell until the level up lands, and until the elder is gone.
local SPELL_LAND_TIME = 0.8;
local SPELL_VANISH_TIME = 1.8;
-- Not taken: he flies up and away, faster and faster, and is gone after this time.
local FLY_TIME = 2.5;
local FLY_START_VELOCITY = Vector3(1.0, 2.0, -0.5);
local FLY_ACCELERATION = Vector3(4.0, 6.0, -2.0);

local ANIM_IDLE = "idle-01";
local ANIM_TALK = { "talk-01", "talk-02" };
local ANIM_SPELL = "spell-01";
local ANIM_JOKE = "joke";
local ANIM_BLEND_TIME = 0.2;

local elder = nil;
local player = nil;
local elderSpeechBubble = nil;
local elderDecision = nil;
local elderAnimation = nil;
-- The caption of the scene (the question). Put back when the talk is skipped, so the next 'Talk' starts from the beginning.
local questionCaption = nil;
local questionDuration = 4.0;

-- idle, question, answer, offer, deciding, reply, spell, flying, gone
local phase = "idle";
-- The answer the player picked, the elder reacts on it after the reply.
local chosenIndex = -1;
local replyTime = 0;
local phaseTimer = 0;
-- Set by reactOnSpeechDone, handled in update. Attention: the next lines are not started in the closure, that would replace the closure
-- while it runs (see Level10BehindTheScenes_MainGameObject.lua).
local speechDone = false;
local levelGranted = false;
local flyVelocity = Vector3(0, 0, 0);
local currentAnimation = nil;

local function playAnimation(animationName, loop)
    if (nil == elderAnimation or currentAnimation == animationName) then
        do return end;
    end
    currentAnimation = animationName;
    elderAnimation:blend6(animationName, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, loop);
end

-- Seconds a speech bubble needs for the given text (typewriter plus the hold after it).
local function speechTime(text)
    return speechDurationFor(text) + SPEECH_HOLD_AFTER_REVEAL;
end

-- Keeps the player standing (TalkState) for the given seconds from now on. holdTalk lives in PrehistoricLax.lua.
local function holdPlayer(seconds)
    if (nil ~= holdTalk) then
        holdTalk(seconds + TALK_HOLD_EXTRA);
    end
end

local function shouldAppear()
    if (true == isWorldFlagSet(SPEEDRUN_ELDER.flag)) then
        return false;
    end
    return (Session.playTime or 0) <= SPEEDRUN_ELDER.maxPlayTime;
end

-- Gone for good: invisible and no point of interest any more.
local function vanish()
    phase = "gone";
    if (nil == elder) then
        do return end;
    end
    elderSpeechBubble:setActivated(false);
    elder:setVisible(false);
    setNpcAway(elder:getId(), true);
end

-- The talk was skipped (B) before the answers came: back to the start, the next 'Talk' asks the question again.
local function resetTalk()
    if (nil ~= elderDecision and true == elderDecision:isActivated()) then
        elderDecision:close();
    end
    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setKeepCaption(false);
    elderSpeechBubble:setCaptionCount(1);
    elderSpeechBubble:setCaptionAt(0, questionCaption);
    elderSpeechBubble:setSpeechDurationAt(0, questionDuration);
    phase = "idle";
    phaseTimer = 0;
    speechDone = false;
    playAnimation(ANIM_IDLE, true);
end

-- The player says a line in his own bubble.
local function playerSays(text)
    if (nil == player) then
        do return end;
    end

    local playerSpeechBubble = player:getSpeechBubbleComponent();
    playerSpeechBubble:setActivated(false);
    -- Back to one caption, a sequence the player said before would go on after the answer (see say in PrehistoricLax.lua).
    playerSpeechBubble:setCaptionCount(1);
    playerSpeechBubble:setCaption(text);
    playerSpeechBubble:setSpeechDuration(speechDurationFor(text));
    playerSpeechBubble:setActivated(true);
end

-- 2. The player answers in his own bubble. The bubble of the elder stays activated (only its caption is gone), so the player is still
-- held by the talk.
local function startPlayerAnswer()
    phase = "answer";
    phaseTimer = 0;
    playAnimation(ANIM_IDLE, true);

    if (nil == player) then
        do return end;
    end

    playerSays(PLAYER_ANSWER);

    holdPlayer(speechTime(PLAYER_ANSWER) + speechTime(OFFER_LINE));
end

-- 3. The offer. Keep Caption: the question stays up while the player picks the answer.
local function startOffer()
    phase = "offer";
    phaseTimer = 0;
    speechDone = false;

    if (nil ~= player) then
        player:getSpeechBubbleComponent():setActivated(false);
    end

    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setCaptionCount(1);
    elderSpeechBubble:setCaptionAt(0, OFFER_LINE);
    elderSpeechBubble:setSpeechDurationAt(0, speechDurationFor(OFFER_LINE));
    elderSpeechBubble:setKeepCaption(true);
    elderSpeechBubble:restartSequence();
    elderSpeechBubble:setActivated(true);

    playAnimation(ANIM_TALK[2], true);
    holdPlayer(speechTime(OFFER_LINE));
end

-- 6. The elder reacts on the answer, after Lax has said it.
local function startReaction()
    if (nil ~= player) then
        player:getSpeechBubbleComponent():setActivated(false);
    end

    phaseTimer = 0;
    if (ANSWER_TAKE == chosenIndex) then
        phase = "spell";
        levelGranted = false;
        playAnimation(ANIM_SPELL, false);
        -- Magic4.wav and the golden sparkles of the treasure chest (Level10) around Lax, see playPlayerMagic in init.lua.
        playPlayerMagic(true);
    else
        phase = "flying";
        flyVelocity = FLY_START_VELOCITY;
        playAnimation(ANIM_JOKE, false);
    end
end

-- 4. The answer of the player (SpeechDecisionComponent, logic thread). 5. Lax says it, like in Gothic.
local function onDecision(index, option)
    elderSpeechBubble:setKeepCaption(false);
    elderSpeechBubble:setActivated(false);
    -- Whatever he answered, the elder does not come back in this run. No point of interest any more, while he casts or flies away.
    setWorldFlag(SPEEDRUN_ELDER.flag);
    setNpcAway(elder:getId(), true);

    chosenIndex = index;
    phase = "reply";
    phaseTimer = 0;
    -- option is the English text, the bubble shows it in the language of the player
    replyTime = speechDurationFor(option) + REPLY_PAUSE;
    playerSays(option);
    holdPlayer(replyTime);
end

local function updateTurning(dt)
    local direction = LOOK_AT_VIEWER;
    local delta = player:getPosition() - elder:getPosition();
    if (math.abs(delta.x) <= TURN_DISTANCE and math.abs(delta.y) <= TURN_HEIGHT and math.abs(delta.x) > 0.05) then
        local side = 1.0;
        if (delta.x < 0) then
            side = -1.0;
        end
        direction = Vector3(side, 0, KEEP_FACING_VIEWER);
    end

    local resultOrientation = MathHelper:faceDirectionSlerp(elder:getOrientation(), direction, elder:getDefaultDirection(), dt, TURN_SPEED);
    elder:getSceneNode():setOrientation(resultOrientation);
end

SpeedrunElderLevel4 = {}

SpeedrunElderLevel4["connect"] = function(gameObject)
    elder = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName("PrehistoricLax");
    elderSpeechBubble = elder:getSpeechBubbleComponent();
    elderDecision = elder:getSpeechDecisionComponent();
    elderAnimation = elder:getAnimationComponentV2():getAnimationBlender();

    phase = "idle";
    phaseTimer = 0;
    speechDone = false;
    levelGranted = false;
    currentAnimation = nil;
    chosenIndex = -1;
    replyTime = 0;

    questionCaption = elderSpeechBubble:getCaptionAt(0);
    questionDuration = elderSpeechBubble:getSpeechDurationAt(0);

    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setKeepCaption(false);

    if (false == shouldAppear()) then
        vanish();
        do return end;
    end

    elder:setVisible(true);
    setNpcAway(elder:getId(), false);

    -- The bubble always faces the camera, like the one of the player.
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    if (nil ~= cameraGameObject) then
        elderSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    end

    elderSpeechBubble:reactOnSpeechDone(function()
        speechDone = true;
    end);

    elderDecision:reactOnDecision(function(index, option)
        onDecision(index, option);
    end);

    playAnimation(ANIM_IDLE, true);
    log("[SpeedrunElderLevel4] The elder is there, play time: " .. tostring(math.floor(Session.playTime or 0)) .. " s.");
end

SpeedrunElderLevel4["disconnect"] = function()
    -- The closures of reactOnSpeechDone and reactOnDecision are cleared by the components themselves on disconnect.
    if (nil ~= elderDecision) then
        elderDecision:close();
    end
    if (nil ~= elderSpeechBubble) then
        elderSpeechBubble:setActivated(false);
        elderSpeechBubble:setKeepCaption(false);
        if (nil ~= questionCaption) then
            elderSpeechBubble:setCaptionCount(1);
            elderSpeechBubble:setCaptionAt(0, questionCaption);
            elderSpeechBubble:setSpeechDurationAt(0, questionDuration);
        end
    end
    if (nil ~= elder) then
        setNpcAway(elder:getId(), false);
        -- Hidden in this run: visible again for the editor.
        elder:setVisible(true);
    end
    elderSpeechBubble = nil;
    elderDecision = nil;
    elderAnimation = nil;
    player = nil;
    elder = nil;
    phase = "idle";
end

SpeedrunElderLevel4["update"] = function(dt)
    if (nil == elder or nil == player or "gone" == phase) then
        do return end;
    end

    phaseTimer = phaseTimer + dt;

    if ("reply" == phase) then
        updateTurning(dt);
        if (phaseTimer >= replyTime) then
            startReaction();
        end
        do return end;
    end

    if ("flying" == phase) then
        flyVelocity = flyVelocity + FLY_ACCELERATION * dt;
        elder:getSceneNode():setPosition(elder:getPosition() + flyVelocity * dt);
        if (phaseTimer >= FLY_TIME) then
            vanish();
        end
        do return end;
    end

    if ("spell" == phase) then
        if (false == levelGranted and phaseTimer >= SPELL_LAND_TIME) then
            levelGranted = true;
            -- Applied by PrehistoricLax.lua (level up sound, camera, status bar), see applyPendingPlayerLevel.
            Session.pendingPlayerLevel = SPEEDRUN_ELDER.targetLevel;
        end
        if (phaseTimer >= SPELL_VANISH_TIME) then
            vanish();
        end
        do return end;
    end

    updateTurning(dt);

    if ("idle" == phase) then
        -- 'Talk' started his bubble (startNpcTalk in PrehistoricLax.lua).
        if (true == elderSpeechBubble:isActivated()) then
            phase = "question";
            phaseTimer = 0;
            speechDone = false;
            playAnimation(ANIM_TALK[1], true);
        end
        do return end;
    end

    -- B skipped the talk (TalkState switches the bubble off). While the answers are shown, B is the 'Cancel Option' ("No, thanks ...") instead.
    if (false == elderSpeechBubble:isActivated()) then
        resetTalk();
        do return end;
    end

    if ("question" == phase and true == speechDone) then
        startPlayerAnswer();
    elseif ("answer" == phase and phaseTimer >= speechTime(PLAYER_ANSWER)) then
        startOffer();
    elseif ("offer" == phase and true == speechDone) then
        phase = "deciding";
        playAnimation(ANIM_IDLE, true);
        elderDecision:open();
    end
end
