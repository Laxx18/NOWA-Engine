module("AgatheLevel27", package.seeall);
-- Scene: Level27

require("init");

-- Agathe in Level27, next to the piano. She has a pike in her right hand (monster_item_pike_0, TagPointComponent "Girl 2 R Hand").
-- Texts and tuning in AGATHE_LEVEL27 in init.lua. Talked to with the 'Talk' verb (startNpcTalk in PrehistoricLax.lua): her speech bubble
-- shows whatever captions this script set last, depending on the rhino (Rhino_0, patrols left of her):
--   busy:   the rhino lives, first talk. She has to flatten it first. When her bubble is gone (read or skipped), she goes hunting.
--   hunt:   she walks to the end of the rhino's path that is nearest to her (AGATHE_LEVEL27.waitWaypointName) and waits there,
--           until the rhino comes within her reach. Then the rhino stands still (its AI is stopped) and one blow with the pike
--           always hits (EnemyDeadEvent, killedBy "Agathe": no experience for the player). Comes the rhino not within waitTimeout,
--           she walks to it.
--   return: back to where she stood, then she talks on by herself as soon as the player is near (the piano riddle).
--   home:   done. The rhino killed by the player before the talk: she thanks him. During her hunt: he stole her rhino.
-- The rhino stays dead (world flag AGATHE_LEVEL27.rhinoDeadFlag): in the real game it is deleted when the level loads.

local agathe = nil;
local agatheId = nil;
local player = nil;
local physics = nil;
local speechBubble = nil;
local animationBlender = nil;
local enemyDeadListenerId = nil;

-- Everything else in one table (Lua 5.1 allows at most 60 upvalues per function).
local state = {};

-- Clip names of the mesh, found by name parts (the skeleton is not in git, see findClip).
local clips = {};

-- She stands at home at z -8 (scene), behind the player. The trunk of GiantTree_0 (x 9.5, radius 1.2 at z -9) reaches into z -8, so she
-- first steps forward to the plane of the player and the rhino (z -7), walks along it and steps back at home.
local PATH = { z = -7, arriveDistance = 0.05, stepSpeed = 1.5 };

AgatheLevel27 = {}

local function config()
    return AGATHE_LEVEL27;
end

---------------------------------------------------------------------------------------------------
-- Animations
---------------------------------------------------------------------------------------------------

-- The first clip named exactly like one of the parts, else the first whose name contains one of them, else the fallback.
-- Exact first: "Girl 2 Walk" is also part of "Girl 2 Walk Backwards". An unknown clip name lets Ogre throw on the first blend.
local function findClip(clipNames, parts, fallback)
    for i = 1, #parts do
        for key, clipName in pairs(clipNames) do
            if (clipName == parts[i]) then
                return clipName;
            end
        end
    end
    for i = 1, #parts do
        for key, clipName in pairs(clipNames) do
            if (nil ~= string.find(string.lower(clipName), string.lower(parts[i]), 1, true)) then
                return clipName;
            end
        end
    end
    return fallback;
end

local function findClips()
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);
    local allNames = "";
    for key, clipName in pairs(clipNames) do
        allNames = allNames .. clipName .. ", ";
    end
    log("[AgatheLevel27] Clips of the mesh: " .. allNames);

    clips.idle = findClip(clipNames, config().idleClips, "Girl 2 Idle");
    clips.walk = findClip(clipNames, config().walkClips, clips.idle);
    clips.attack = findClip(clipNames, config().attackClips, clips.idle);
    clips.wave = findClip(clipNames, config().waveClips, clips.idle);
end

local function playClip(clipName, loop)
    if (state.clip == clipName and true == loop) then
        do return end;
    end
    state.clip = clipName;
    animationBlender:blend6(clipName, AnimationBlender.BLEND_WHILE_ANIMATING, config().blendTime, loop);
end

---------------------------------------------------------------------------------------------------
-- Moving (velocity and omega are latched by the physics: both are set every frame, never the position)
---------------------------------------------------------------------------------------------------

-- On the ground: the horizontal velocity is latched, the vertical one is left to gravity (see drive in Sabertooth.lua).
-- velocityZ only for the step between her home (z -8) and the path (z -7), else 0: that holds her z (no Constraint Axis any more).
local function drive(velocityX, velocityZ)
    physics:applyRequiredForceForVelocity(Vector3(velocityX, math.min(physics:getVelocity().y, 0), velocityZ or 0));
    if (physics:getVelocity().y < -0.1) then
        physics:setVerticalLatchFree();
    end
end

-- Turns around the up axis to the given direction (x/z), from her 'Default Direction'.
local function faceDirection(direction)
    local defaultDirection = agathe:getDefaultDirection();
    local yaw = math.atan2(direction.x, direction.z) - math.atan2(defaultDirection.x, defaultDirection.z);
    physics:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), config().turnStrength);
end

-- Left (-1) or right (+1), a bit of her own direction keeps her half turned towards the viewer (reads better in the side view).
local function faceSide(side)
    local homeDirection = state.homeDirection;
    faceDirection(Vector3(side + homeDirection.x * config().keepFacingViewer, 0, homeDirection.z * config().keepFacingViewer));
end

-- Steps forward or back to targetZ (only z). Returns true, once she is there.
local function stepTo(targetZ)
    local deltaZ = targetZ - agathe:getPosition().z;
    if (math.abs(deltaZ) <= PATH.arriveDistance) then
        drive(0, 0);
        return true;
    end
    local side = 1;
    if (deltaZ < 0) then
        side = -1;
    end
    drive(0, side * PATH.stepSpeed);
    faceDirection(Vector3(0, 0, side));
    playClip(clips.walk, true);
    return false;
end

-- Walks towards targetX. Returns true, once she is there.
local function walkTo(targetX)
    local deltaX = targetX - agathe:getPosition().x;
    if (math.abs(deltaX) <= config().arriveDistance) then
        drive(0);
        return true;
    end
    local side = 1;
    if (deltaX < 0) then
        side = -1;
    end
    drive(side * config().walkSpeed);
    faceDirection(Vector3(side, 0, 0));
    playClip(clips.walk, true);
    return false;
end

---------------------------------------------------------------------------------------------------
-- Talking
---------------------------------------------------------------------------------------------------

-- Appends all lines of 'from' to 'to'.
local function addLines(to, from)
    for i = 1, #from do
        to[#to + 1] = from[i];
    end
end

-- What she says about the piano, depending on how far the player got with it (PIANO in init.lua).
local function addPianoLines(lines)
    if (true == isWorldFlagSet(PIANO.solvedFlag)) then
        addLines(lines, config().pianoSolvedLines);
        do return end;
    end
    addLines(lines, config().pianoLines);
    if (false == isWorldFlagSet(PIANO.sheetFlag)) then
        addLines(lines, config().sheetLines);
    end
    addLines(lines, config().shackLines);
end

-- Sets the captions of her bubble. The 'Talk' verb shows them (startNpcTalk restarts the sequence).
local function setLines(lines)
    speechBubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        speechBubble:setCaptionAt(i - 1, lines[i]);
        speechBubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i]));
    end
end

-- She says it right now, without the 'Talk' verb (e.g. the battle cry). The player is not held.
local function speakNow(lines)
    setLines(lines);
    speechBubble:restartSequence();
    speechBubble:setActivated(true);
end

-- The piano riddle with the given introduction. withAnswer: the player answers at the end (reactOnSpeechDone).
local function setRiddleLines(introLines)
    local lines = {};
    addLines(lines, introLines);
    addPianoLines(lines);
    setLines(lines);
    state.answerAfterSpeech = true;
end

local function playerAnswers()
    if (nil == player) then
        do return end;
    end
    local answer = config().playerAnswer;
    if (true == isWorldFlagSet(PIANO.solvedFlag)) then
        answer = config().playerAnswerSolved;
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

---------------------------------------------------------------------------------------------------
-- The rhino
---------------------------------------------------------------------------------------------------

local function getRhino()
    if (nil == state.rhinoId) then
        return nil;
    end
    return AppStateManager:getGameObjectController():getGameObjectFromId(state.rhinoId);
end

-- Where she waits for the rhino: the end of its path nearest to her, a pike's length towards her home.
local function getWaitX()
    local waypoint = AppStateManager:getGameObjectController():getGameObjectFromName(config().waitWaypointName);
    if (nil == waypoint) then
        local rhino = getRhino();
        if (nil ~= rhino) then
            return rhino:getPosition().x + config().strikeReach;
        end
        return state.homeX;
    end
    local side = 1;
    if (state.homeX < waypoint:getPosition().x) then
        side = -1;
    end
    return waypoint:getPosition().x + side * config().strikeReach;
end

local function isRhinoInReach(rhino)
    local delta = rhino:getPosition() - agathe:getPosition();
    return math.abs(delta.x) <= config().strikeReach + config().strikeTolerance and math.abs(delta.y) <= config().strikeReachVertical;
end

-- Stops the AI of the rhino (see damageEnemy in WeaponStick.lua: NONE, not STOP). Done when she starts her blow: before, the rhino
-- trotted on during the swing, was out of reach at the hit, she missed and started the next blow at once, over and over.
local function stopRhino(rhino)
    local pathFollowComponent = rhino:getAiPathFollowComponent();
    if (nil ~= pathFollowComponent) then
        local movingBehavior = pathFollowComponent:getMovingBehavior();
        if (nil ~= movingBehavior) then
            movingBehavior:setBehavior(BehaviorType.NONE);
        end
    end
end

-- One blow with the pike. The rhino's own script does the ragdoll and the delete (Rhino.lua onEnemyDead).
local function killRhino(rhino)
    local directionX = 1;
    if (rhino:getPosition().x < agathe:getPosition().x) then
        directionX = -1;
    end

    stopRhino(rhino);

    state.killedByAgathe = true;
    local eventData = {};
    eventData["enemyId"] = rhino:getId();
    eventData["enemyTagName"] = rhino:getTagName();
    eventData["hitDirection"] = Vector3(directionX, 0, 0);
    eventData["knockbackFactor"] = config().knockbackFactor;
    -- The player gets no experience and no kill for it, see onEnemyDead in PrehistoricLax.lua.
    eventData["killedBy"] = "Agathe";
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyDeadEvent, eventData);
end

---------------------------------------------------------------------------------------------------
-- States
---------------------------------------------------------------------------------------------------

-- Restarts one of her SimpleSoundComponents ("Whoosh" whoosh1.wav, "Beat" Hit2.wav like the cudgel of the player), if it is there.
local function playSound(sound)
    if (nil == sound) then
        do return end;
    end
    sound:setActivated(false);
    sound:setActivated(true);
end

local function enterState(name)
    state.name = name;
    state.timer = 0;
end

local function startHunt()
    speechBubble:setActivated(false);
    setLines(config().notNowLines);
    state.answerAfterSpeech = false;
    state.waitTimer = 0;
    enterState("huntGo");
end

-- Back home. 'outcome' decides what she says there: "hunted", "stolen", "thanks" or "again".
local function finishHunt(outcome)
    state.outcome = outcome;
    if ("hunted" == outcome) then
        setRiddleLines(config().afterHuntLines);
    elseif ("stolen" == outcome) then
        setRiddleLines(config().stolenLines);
    elseif ("thanks" == outcome) then
        setRiddleLines(config().thanksLines);
    else
        setRiddleLines(config().againLines);
    end
end

-- Player near: she looks at him (only left or right, this is a side view), else back to her own direction. Returns whether he is near.
local function lookAtPlayer()
    local delta = player:getPosition() - agathe:getPosition();
    local playerNear = math.abs(delta.x) <= config().turnDistance and math.abs(delta.y) <= config().turnHeight;
    if (true == playerNear and math.abs(delta.x) > 0.05) then
        local side = 1;
        if (delta.x < 0) then
            side = -1;
        end
        faceSide(side);
    else
        faceDirection(state.homeDirection);
    end
    return playerNear;
end

local function updateBusy(dt)
    drive(0);
    playClip(clips.idle, true);
    lookAtPlayer();

    -- The 'Talk' verb shows her busy lines. As soon as the bubble is gone again (read to the end or skipped with B), she goes.
    if (true == speechBubble:isActivated()) then
        state.busyTalkSeen = true;
    elseif (true == state.busyTalkSeen) then
        startHunt();
    end
end

local function updateHuntGo(dt)
    local rhino = getRhino();
    if (nil == rhino) then
        enterState("return");
        do return end;
    end
    -- First a step forward onto the path, past the trunk.
    if (false == stepTo(PATH.z)) then
        do return end;
    end
    if (true == isRhinoInReach(rhino)) then
        state.strikeStarted = false;
        enterState("strike");
        do return end;
    end
    -- Comes the rhino not within waitTimeout, she goes to it.
    local targetX = getWaitX();
    if (state.waitTimer >= config().waitTimeout) then
        targetX = rhino:getPosition().x + config().strikeReach * (agathe:getPosition().x >= rhino:getPosition().x and 1 or -1);
    end
    if (true == walkTo(targetX)) then
        state.waitTimer = state.waitTimer + dt;
        playClip(clips.idle, true);
        local side = 1;
        if (rhino:getPosition().x < agathe:getPosition().x) then
            side = -1;
        end
        faceSide(side);
    end
end

local function updateStrike(dt)
    drive(0);
    local rhino = getRhino();
    if (nil ~= rhino) then
        local side = 1;
        if (rhino:getPosition().x < agathe:getPosition().x) then
            side = -1;
        end
        faceDirection(Vector3(side, 0, 0));
    end

    if (false == state.strikeStarted) then
        state.strikeStarted = true;
        state.hitDone = false;
        -- The rhino stands still from now on, so the blow always hits.
        if (nil ~= rhino and false == state.rhinoDead) then
            stopRhino(rhino);
        end
        playClip(clips.attack, false);
        playSound(state.whooshSound);
        speakNow({ config().strikeLine });
        state.answerAfterSpeech = false;
    end
    state.timer = state.timer + dt;

    if (false == state.hitDone and state.timer >= config().hitTime) then
        state.hitDone = true;
        -- No second reach test: it was in reach when she started, and it stands still since then.
        if (nil ~= rhino and false == state.rhinoDead) then
            playSound(state.beatSound);
            killRhino(rhino);
        end
    end

    -- Always back home after the one blow. The rhino is dead (onEnemyDead sets the outcome) or already gone.
    if (state.timer >= config().strikeDuration) then
        enterState("return");
    end
end

local function updateReturn(dt)
    if (false == walkTo(state.homeX)) then
        do return end;
    end
    -- At home a step back, behind the player.
    if (false == stepTo(state.homeZ)) then
        do return end;
    end
    faceDirection(state.homeDirection);
    -- Her battle cry (or the cry about the stolen rhino) may still be up: she waits for it, then the captions for at home.
    if (true == speechBubble:isActivated()) then
        playClip(clips.idle, true);
        do return end;
    end
    finishHunt(state.pendingOutcome or "again");
    state.pendingOutcome = nil;
    enterState("home");
    state.talkPending = true;
    if (clips.wave ~= clips.idle) then
        playClip(clips.wave, false);
    else
        playClip(clips.idle, true);
    end
end

local function updateHome(dt)
    drive(0);
    local playerNear = lookAtPlayer();

    -- Back from the hunt: she talks on by herself, as soon as the player is near.
    if (true == state.talkPending and true == playerNear and false == speechBubble:isActivated()) then
        state.talkPending = false;
        speechBubble:restartSequence();
        speechBubble:setActivated(true);
    end

    -- The wave clip is over: back to idle.
    if (state.clip ~= clips.idle and true == animationBlender:isComplete()) then
        playClip(clips.idle, true);
    end
end

---------------------------------------------------------------------------------------------------
-- Script
---------------------------------------------------------------------------------------------------

AgatheLevel27["connect"] = function(gameObject)
    agathe = AppStateManager:getGameObjectController():castGameObject(gameObject);
    agatheId = agathe:getId();
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    physics = agathe:getPhysicsActiveComponent();

    state = {};
    state.clip = nil;
    state.timer = 0;
    state.waitTimer = 0;
    state.busyTalkSeen = false;
    state.talkPending = false;
    state.answerAfterSpeech = false;
    state.killedByAgathe = false;
    state.hitDone = false;
    state.strikeStarted = false;
    state.pendingOutcome = nil;
    state.homeX = agathe:getPosition().x;
    state.homeZ = agathe:getPosition().z;
    -- Her own direction from the scene (half towards the viewer), she turns back to it at home.
    local homeDirection = agathe:getOrientation() * agathe:getDefaultDirection();
    state.homeDirection = Vector3(homeDirection.x, 0, homeDirection.z);
    state.deleteRhinoPending = false;
    -- Sounds of her blow, see playSound.
    state.whooshSound = agathe:getSimpleSoundComponentFromName("Whoosh");
    state.beatSound = agathe:getSimpleSoundComponentFromName("Beat");

    -- The bubble always faces the camera, like the one of the player.
    local cameraGameObject = AppStateManager:getGameObjectController():getGameObjectFromName("GameCamera");
    speechBubble = agathe:getSpeechBubbleComponent();
    if (nil ~= cameraGameObject) then
        speechBubble:setOrientationTargetId(cameraGameObject:getId());
    end
    speechBubble:setActivated(false);

    animationBlender = agathe:getAnimationComponentV2():getAnimationBlender();
    findClips();
    playClip(clips.idle, true);

    local rhino = AppStateManager:getGameObjectController():getGameObjectFromName(config().rhinoName);
    state.rhinoId = nil;
    if (nil ~= rhino) then
        state.rhinoId = rhino:getId();
    end

    -- Killed in an earlier visit: it does not come back. Deleted in the first update, not in the middle of the connects.
    -- In the editor the world stays as authored (isWorldStateActive in init.lua): the rhino is there every time.
    state.rhinoDead = true == isWorldStateActive() and true == isWorldFlagSet(config().rhinoDeadFlag);
    if (true == state.rhinoDead or nil == rhino) then
        state.rhinoDead = true;
        state.deleteRhinoPending = nil ~= rhino;
        enterState("home");
        finishHunt("again");
    else
        enterState("busy");
        setLines(config().busyLines);
    end

    -- Her bubble is through: switched off, and after the riddle the player answers.
    speechBubble:reactOnSpeechDone(function()
        speechBubble:setActivated(false);
        if (true == state.answerAfterSpeech) then
            playerAnswers();
        end
    end);

    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, AgatheLevel27["onEnemyDead"]);
end

AgatheLevel27["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyDeadListenerId = nil;
    -- The closure of reactOnSpeechDone is cleared by the SpeechBubbleComponent itself on disconnect.
    if (nil ~= speechBubble) then
        speechBubble:setActivated(false);
    end
    speechBubble = nil;
    animationBlender = nil;
    physics = nil;
    player = nil;
    agathe = nil;
    agatheId = nil;
    state = {};
    clips = {};
end

-- Every kill of the rhino counts, by the player, by Agathe or by a trap.
AgatheLevel27["onEnemyDead"] = function(eventData)
    if (nil == state.rhinoId or eventData["enemyId"] ~= state.rhinoId or true == state.rhinoDead) then
        do return end;
    end
    state.rhinoDead = true;
    setWorldFlag(config().rhinoDeadFlag);

    if ("Agathe" == eventData["killedBy"]) then
        -- The captions for at home are set when she is back (the battle cry is still up now).
        state.pendingOutcome = "hunted";
    elseif ("busy" == state.name) then
        -- The player was quicker, before she even asked: she thanks him.
        speechBubble:setActivated(false);
        enterState("home");
        finishHunt("thanks");
    else
        -- During her hunt: he stole her rhino. She says it at once, the rest at home.
        speakNow(config().stolenCryLines);
        state.answerAfterSpeech = false;
        state.pendingOutcome = "stolen";
        enterState("return");
    end
end

AgatheLevel27["update"] = function(dt)
    if (nil == agathe or nil == player or nil == physics) then
        do return end;
    end

    if (true == state.deleteRhinoPending) then
        state.deleteRhinoPending = false;
        AppStateManager:getGameObjectController():deleteGameObject(state.rhinoId);
        state.rhinoId = nil;
    end

    if ("busy" == state.name) then
        updateBusy(dt);
    elseif ("huntGo" == state.name) then
        updateHuntGo(dt);
    elseif ("strike" == state.name) then
        updateStrike(dt);
    elseif ("return" == state.name) then
        updateReturn(dt);
    else
        updateHome(dt);
    end
end
