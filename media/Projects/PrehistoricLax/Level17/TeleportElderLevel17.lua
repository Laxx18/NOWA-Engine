module("TeleportElderLevel17", package.seeall);
-- Scene: Level17

require("init");

-- The elder (Villager1.mesh) next to the teleporter in Level17. 'Talk' (talkToNpc in PrehistoricLax.lua starts his speech bubble with
-- the caption of the scene) starts a little talk between him and Lax about the "Stargate": the elder in his bubble, Lax in his own.
-- The first time the whole talk (FULL_TALK), afterwards only one of SHORT_LINES. Whether the whole talk was heard is a world flag
-- (TELEPORT_ELDER_FLAG, part of the save game).
-- The player stands still meanwhile (TalkState in PrehistoricLax.lua, kept by holdTalk). B skips the talk, the next 'Talk' starts
-- it from the beginning.
-- The texts are English, the speech bubbles show them in the language of the player (Translations/German.txt).

local TELEPORT_ELDER_FLAG = "TeleportElder_Level17";
-- Set as soon as Lax has talked to him (also when the talk was skipped with B). The next time the scene is entered (through an exit or a
-- portal) the elder is gone, see connect (Lax 2026-12-02). Part of the save game like every world flag.
-- Attention: the key is "Gone_<Scene>_<game object name>". PrehistoricLax.lua (isPointOfInterestGone) leaves a game object with such a flag
-- out of its points of interest: deleteGameObject only deletes at the end of the frame, its connect still found him and kept the pointer
-- (crash in GameObject::getName in its update). Keep the name of the game object (TeleportElder) and this key the same.
local TELEPORT_ELDER_MET_FLAG = "Gone_Level17_TeleportElder";

-- who: "elder" or "lax". The first line is the caption of the scene (TeleportElder in Level17.scene), keep them the same.
local FULL_TALK =
{
    { who = "elder", text = "Hi Lax! Good to see you, my boy. This is the stone ring of the ancestors. I call it... the Stargate." },
    { who = "lax",   text = "A star... what?" },
    { who = "elder", text = "Stand in front of it and press 'Use'. Pick where you want to go. It takes you apart here and puts you back together over there." },
    { who = "lax",   text = "It takes me APART?!" },
    { who = "elder", text = "Only a little. Molecule by molecule. Mostly in the right order." },
    { who = "lax",   text = "Mostly?!" },
    { who = "elder", text = "Relax. In ten thousand years somebody will tell whole stories about rings like this one. Ten seasons long!" },
    { who = "elder", text = "One more tip: do not eat before you travel. Trust me." },
    { who = "lax",   text = "...I already had breakfast." }
};

-- Every further talk: one of these.
local SHORT_LINES =
{
    "Chevron seven... locked! Ha, I always wanted to say that.",
    "Indeed.",
    "It only takes you to rings you have already seen. Even the ancestors had rules.",
    "Do not stare into the ring for too long. It stares back.",
    "Remember: nothing to eat before you travel."
};

-- Horizontal distance from which the elder turns to the player.
local TURN_DISTANCE = 7.0;
local TURN_HEIGHT = 3.0;
local TURN_SPEED = 6.0;
local KEEP_FACING_VIEWER = 0.35;
local LOOK_AT_VIEWER = Vector3(0, 0, 1);

-- The SpeechBubbleComponent holds every finished caption this long on top of its duration (typewriter).
local SPEECH_HOLD_AFTER_REVEAL = 3.0;
-- Lax says his line this long plus the typewriter time, then the elder goes on.
local LAX_PAUSE = 1.2;
local TALK_HOLD_EXTRA = 1.0;

local ANIM_IDLE = "idle-01";
local ANIM_TALK = { "talk-01", "talk-02" };
local ANIM_JOKE = "joke";
local ANIM_BLEND_TIME = 0.2;

local elder = nil;
local player = nil;
local elderSpeechBubble = nil;
local elderAnimation = nil;
local currentAnimation = nil;

-- The talk of this time: FULL_TALK or one short line.
local talk = {};
local isFullTalk = false;
-- idle, talking
local phase = "idle";
local step = 1;
local stepTimer = 0;
-- Set by reactOnSpeechDone, handled in update (the next line is not started in the closure, see SpeedrunElderLevel4.lua).
local speechDone = false;

local function playAnimation(animationName, loop)
    if (nil == elderAnimation or currentAnimation == animationName) then
        do return end;
    end
    currentAnimation = animationName;
    elderAnimation:blend6(animationName, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, loop);
end

local function lineTime(entry)
    if ("elder" == entry.who) then
        return speechDurationFor(entry.text) + SPEECH_HOLD_AFTER_REVEAL;
    end
    return speechDurationFor(entry.text) + LAX_PAUSE;
end

-- Keeps the player standing (TalkState) for the rest of the talk. holdTalk lives in PrehistoricLax.lua.
local function holdPlayerForRest()
    local seconds = 0;
    for i = step, #talk do
        seconds = seconds + lineTime(talk[i]);
    end
    if (nil ~= holdTalk) then
        holdTalk(seconds + TALK_HOLD_EXTRA);
    end
end

-- The caption the next 'Talk' starts with, see startNpcTalk in PrehistoricLax.lua.
local function prepareTalk()
    if (true == isWorldFlagSet(TELEPORT_ELDER_FLAG)) then
        talk = { { who = "elder", text = SHORT_LINES[math.random(1, #SHORT_LINES)] } };
        isFullTalk = false;
    else
        talk = FULL_TALK;
        isFullTalk = true;
    end
    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setKeepCaption(false);
    elderSpeechBubble:setCaptionCount(1);
    elderSpeechBubble:setCaptionAt(0, talk[1].text);
    elderSpeechBubble:setSpeechDurationAt(0, speechDurationFor(talk[1].text));
    phase = "idle";
    step = 1;
    stepTimer = 0;
    speechDone = false;
    playAnimation(ANIM_IDLE, true);
end

local function elderSays(text)
    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setCaptionCount(1);
    elderSpeechBubble:setCaptionAt(0, text);
    elderSpeechBubble:setSpeechDurationAt(0, speechDurationFor(text));
    elderSpeechBubble:restartSequence();
    elderSpeechBubble:setActivated(true);
end

local function playerSays(text)
    if (nil == player) then
        do return end;
    end
    local playerSpeechBubble = player:getSpeechBubbleComponent();
    playerSpeechBubble:setActivated(false);
    playerSpeechBubble:setCaptionCount(1);
    playerSpeechBubble:setCaption(text);
    playerSpeechBubble:setSpeechDuration(speechDurationFor(text));
    playerSpeechBubble:setActivated(true);
end

-- Starts line 'step' (the first one is started by 'Talk' itself).
local function startStep()
    stepTimer = 0;
    speechDone = false;
    local entry = talk[step];
    if ("elder" == entry.who) then
        if (nil ~= player) then
            player:getSpeechBubbleComponent():setActivated(false);
        end
        -- The joke of the ten seasons gets a laugh.
        if (step == #talk or string.find(entry.text, "seasons", 1, true)) then
            currentAnimation = nil;
            playAnimation(ANIM_JOKE, false);
        else
            playAnimation(ANIM_TALK[(step % 2) + 1], true);
        end
        elderSays(entry.text);
    else
        -- The bubble of the elder stays activated (only its caption is gone), so the player is still held by the talk.
        playAnimation(ANIM_IDLE, true);
        playerSays(entry.text);
    end
    holdPlayerForRest();
end

local function finishTalk()
    if (true == isFullTalk) then
        setWorldFlag(TELEPORT_ELDER_FLAG);
    end
    prepareTalk();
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

TeleportElderLevel17 = {}

TeleportElderLevel17["connect"] = function(gameObject)
    -- Already talked to him in an earlier visit: he has left. deleteGameObject deletes at the end of the frame, like applyWorldState does it.
    if (true == isWorldFlagSet(TELEPORT_ELDER_MET_FLAG)) then
        local goneElder = AppStateManager:getGameObjectController():castGameObject(gameObject);
        elder = nil;
        player = nil;
        elderSpeechBubble = nil;
        elderAnimation = nil;
        phase = "idle";
        AppStateManager:getGameObjectController():deleteGameObject(goneElder:getId());
        do return end;
    end

    elder = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName("PrehistoricLax");
    elderSpeechBubble = elder:getSpeechBubbleComponent();
    elderAnimation = elder:getAnimationComponentV2():getAnimationBlender();
    currentAnimation = nil;

    prepareTalk();

    -- The bubble always faces the camera, like the one of the player.
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    if (nil ~= cameraGameObject) then
        elderSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    end

    elderSpeechBubble:reactOnSpeechDone(function()
        speechDone = true;
    end);
end

TeleportElderLevel17["disconnect"] = function()
    -- The closure of reactOnSpeechDone is cleared by the component itself on disconnect.
    if (nil ~= elderSpeechBubble) then
        elderSpeechBubble:setActivated(false);
        elderSpeechBubble:setKeepCaption(false);
        -- The first line of the whole talk again for the editor.
        elderSpeechBubble:setCaptionCount(1);
        elderSpeechBubble:setCaptionAt(0, FULL_TALK[1].text);
        elderSpeechBubble:setSpeechDurationAt(0, speechDurationFor(FULL_TALK[1].text));
    end
    elderSpeechBubble = nil;
    elderAnimation = nil;
    player = nil;
    elder = nil;
    phase = "idle";
end

TeleportElderLevel17["update"] = function(dt)
    if (nil == elder or nil == player) then
        do return end;
    end

    updateTurning(dt);

    if ("idle" == phase) then
        -- 'Talk' started his bubble (startNpcTalk in PrehistoricLax.lua).
        if (true == elderSpeechBubble:isActivated()) then
            -- He was talked to: at the next visit of the scene he is gone.
            setWorldFlag(TELEPORT_ELDER_MET_FLAG);
            phase = "talking";
            step = 1;
            stepTimer = 0;
            speechDone = false;
            currentAnimation = nil;
            playAnimation(ANIM_TALK[1], true);
            holdPlayerForRest();
        end
        do return end;
    end

    -- B skipped the talk (TalkState switches the bubble off): the next 'Talk' starts from the beginning.
    if (false == elderSpeechBubble:isActivated()) then
        if (nil ~= player) then
            player:getSpeechBubbleComponent():setActivated(false);
        end
        prepareTalk();
        do return end;
    end

    stepTimer = stepTimer + dt;
    local entry = talk[step];
    local stepOver = false;
    if ("elder" == entry.who) then
        stepOver = speechDone;
    else
        stepOver = stepTimer >= lineTime(entry);
    end

    if (true == stepOver) then
        if (step >= #talk) then
            finishTalk();
        else
            step = step + 1;
            startStep();
        end
    end
end
