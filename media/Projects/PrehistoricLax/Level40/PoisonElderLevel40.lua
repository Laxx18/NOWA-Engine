module("PoisonElderLevel40", package.seeall);
-- Scene: Level40

require("init");

-- The elder (Villager1.mesh, like in Level4 and Level17) warns Lax about the sea, that Luizius has poisoned. Put this script on the elder game
-- object (Name PoisonElder, category Npc like the other elders, SpeechBubbleComponent, AnimationComponentV2). Place him somewhere high up and
-- out of the picture above the jetty: he starts from there and flies back there.
--
-- The first time the player reaches the jetty (POISON_ELDER.triggerMinX .. triggerMaxX, below triggerMaxY, see init.lua):
--   1. Lax:   laxLine ("Phew! What stinks like acid here? ...")
--   2. The elder flies in and hovers beside Lax (hoverOffset).
--   3. Elder: elderLines, one after the other.
--   4. Lax:   laxAnswer
--   5. The elder flies up and away (like the speedrun elder in Level4), then he is gone.
-- The player stands still meanwhile (lockMovement). Only once per run (world flag POISON_ELDER.flag, part of the save game).
-- The texts are English, the speech bubbles show them in the language of the player (Translations/German.txt).

-- The SpeechBubbleComponent holds every finished caption this long on top of its duration (typewriter).
local SPEECH_HOLD_AFTER_REVEAL = 3.0;
-- Lax says his line this long plus the typewriter time, before it goes on.
local LAX_PAUSE = 0.8;
local LOCK_OWNER = "PoisonElderLevel40";

local FLY_OUT_START_VELOCITY = Vector3(1.0, 2.0, -0.5);
local FLY_OUT_ACCELERATION = Vector3(4.0, 6.0, -2.0);

local TURN_SPEED = 6.0;
local KEEP_FACING_VIEWER = 0.35;

local ANIM_IDLE = "idle-01";
local ANIM_TALK = { "talk-01", "talk-02" };
local ANIM_JOKE = "joke";
local ANIM_BLEND_TIME = 0.2;

local elder = nil;
local player = nil;
local playerController = nil;
local elderSpeechBubble = nil;
local elderAnimation = nil;
local currentAnimation = nil;

-- waiting, laxSmell, flyIn, elderTalk, laxAnswer, flyOut, gone
local phase = "waiting";
local phaseTimer = 0;
local waitTime = 0;
local lineIndex = 0;
local speechDone = false;
local startPosition = nil;
local flyFrom = nil;
local flyVelocity = Vector3(0, 0, 0);
local movementLocked = false;

local function playAnimation(animationName, loop)
    if (nil == elderAnimation or currentAnimation == animationName) then
        do return end;
    end
    currentAnimation = animationName;
    elderAnimation:blend6(animationName, AnimationBlender.BLEND_WHILE_ANIMATING, ANIM_BLEND_TIME, loop);
end

local function setPhase(newPhase)
    phase = newPhase;
    phaseTimer = 0;
end

local function lockPlayer(lock)
    if (nil == playerController or movementLocked == lock) then
        do return end;
    end
    movementLocked = lock;
    playerController:lockMovement(LOCK_OWNER, lock);
end

local function laxSays(text)
    if (nil ~= playerSay) then
        playerSay(text);
    end
    waitTime = speechDurationFor(text) + LAX_PAUSE;
end

local function elderSays(text)
    speechDone = false;
    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setCaptionCount(1);
    elderSpeechBubble:setCaptionAt(0, text);
    elderSpeechBubble:setSpeechDurationAt(0, speechDurationFor(text));
    elderSpeechBubble:restartSequence();
    elderSpeechBubble:setActivated(true);
    -- Fallback, should reactOnSpeechDone not come
    waitTime = speechDurationFor(text) + SPEECH_HOLD_AFTER_REVEAL + 1.0;
end

-- Gone for good: invisible and no point of interest any more.
local function vanish()
    setPhase("gone");
    lockPlayer(false);
    if (nil == elder) then
        do return end;
    end
    elderSpeechBubble:setActivated(false);
    elder:setVisible(false);
    setNpcAway(elder:getId(), true);
end

local function getHoverPosition()
    return player:getPosition() + POISON_ELDER.hoverOffset;
end

local function faceTowardsPlayer(dt)
    local side = 1.0;
    if (player:getPosition().x < elder:getPosition().x) then
        side = -1.0;
    end
    local resultOrientation = MathHelper:faceDirectionSlerp(elder:getOrientation(), Vector3(side, 0, KEEP_FACING_VIEWER), elder:getDefaultDirection(), dt, TURN_SPEED);
    elder:getSceneNode():setOrientation(resultOrientation);
end

local function isPlayerAtJetty()
    local position = player:getPosition();
    return position.x >= POISON_ELDER.triggerMinX and position.x <= POISON_ELDER.triggerMaxX and position.y <= POISON_ELDER.triggerMaxY;
end

PoisonElderLevel40 = {}

PoisonElderLevel40["connect"] = function(gameObject)
    elder = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    playerController = nil;
    if (nil ~= player) then
        playerController = player:getPlayerControllerJumpNRunComponent();
    end
    elderSpeechBubble = elder:getSpeechBubbleComponent();
    elderAnimation = nil;
    local animationComponent = elder:getAnimationComponentV2();
    if (nil ~= animationComponent) then
        elderAnimation = animationComponent:getAnimationBlender();
    end
    currentAnimation = nil;
    movementLocked = false;
    lineIndex = 0;
    speechDone = false;
    startPosition = elder:getPosition();

    if (nil == elderSpeechBubble) then
        log("[PoisonElderLevel40] " .. elder:getName() .. " has no SpeechBubbleComponent.");
        vanish();
        do return end;
    end
    elderSpeechBubble:setActivated(false);
    elderSpeechBubble:setKeepCaption(false);

    -- Hidden until he flies in, and never again after the warning.
    elder:setVisible(false);
    setNpcAway(elder:getId(), true);
    if (true == isWorldFlagSet(POISON_ELDER.flag)) then
        vanish();
        do return end;
    end

    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    if (nil ~= cameraGameObject) then
        elderSpeechBubble:setOrientationTargetId(cameraGameObject:getId());
    end
    elderSpeechBubble:reactOnSpeechDone(function()
        speechDone = true;
    end);

    setPhase("waiting");
end

PoisonElderLevel40["disconnect"] = function()
    lockPlayer(false);
    if (nil ~= elderSpeechBubble) then
        elderSpeechBubble:setActivated(false);
    end
    if (nil ~= elder) then
        setNpcAway(elder:getId(), false);
        -- Hidden in this run: visible again for the editor.
        elder:setVisible(true);
        if (nil ~= startPosition) then
            elder:getSceneNode():setPosition(startPosition);
        end
    end
    elderSpeechBubble = nil;
    elderAnimation = nil;
    playerController = nil;
    player = nil;
    elder = nil;
    phase = "waiting";
end

PoisonElderLevel40["update"] = function(dt)
    if (nil == elder or nil == player or "gone" == phase) then
        do return end;
    end
    phaseTimer = phaseTimer + dt;

    if ("waiting" == phase) then
        if (true == isPlayerAtJetty()) then
            -- From now on he is gone in this run, also if the level is left in the middle of it.
            setWorldFlag(POISON_ELDER.flag);
            lockPlayer(true);
            laxSays(POISON_ELDER.laxLine);
            setPhase("laxSmell");
        end
        do return end;
    end

    if ("laxSmell" == phase) then
        if (phaseTimer >= waitTime) then
            flyFrom = elder:getPosition();
            elder:setVisible(true);
            playAnimation(ANIM_IDLE, true);
            setPhase("flyIn");
        end
        do return end;
    end

    if ("flyIn" == phase) then
        local t = math.min(1.0, phaseTimer / POISON_ELDER.flyInTime);
        -- Smooth start and landing
        local smooth = t * t * (3.0 - 2.0 * t);
        local target = getHoverPosition();
        elder:getSceneNode():setPosition(flyFrom + (target - flyFrom) * smooth);
        faceTowardsPlayer(dt);
        if (t >= 1.0) then
            lineIndex = 1;
            playAnimation(ANIM_TALK[1], true);
            elderSays(POISON_ELDER.elderLines[lineIndex]);
            setPhase("elderTalk");
        end
        do return end;
    end

    if ("elderTalk" == phase) then
        faceTowardsPlayer(dt);
        if (true == speechDone or phaseTimer >= waitTime) then
            lineIndex = lineIndex + 1;
            if (lineIndex <= #POISON_ELDER.elderLines) then
                playAnimation(ANIM_TALK[(lineIndex % 2) + 1], true);
                elderSays(POISON_ELDER.elderLines[lineIndex]);
                setPhase("elderTalk");
            else
                elderSpeechBubble:setActivated(false);
                playAnimation(ANIM_IDLE, true);
                laxSays(POISON_ELDER.laxAnswer);
                setPhase("laxAnswer");
            end
        end
        do return end;
    end

    if ("laxAnswer" == phase) then
        faceTowardsPlayer(dt);
        if (phaseTimer >= waitTime) then
            lockPlayer(false);
            flyVelocity = FLY_OUT_START_VELOCITY;
            playAnimation(ANIM_JOKE, false);
            setPhase("flyOut");
        end
        do return end;
    end

    if ("flyOut" == phase) then
        flyVelocity = flyVelocity + FLY_OUT_ACCELERATION * dt;
        elder:getSceneNode():setPosition(elder:getPosition() + flyVelocity * dt);
        if (phaseTimer >= POISON_ELDER.flyOutTime) then
            vanish();
        end
    end
end
