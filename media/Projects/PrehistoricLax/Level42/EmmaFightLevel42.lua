module("EmmaFightLevel42", package.seeall);
-- Scene: Level42

require("init");

-- The hypnotized Emma in the pit right of the SlideUp stairs. Put this script on EmmaFight_Level42 (PrehistoricEmma.mesh, Category Enemy,
-- TagName EmmaHypnotized, see EnemyProfiles.EmmaHypnotized). Needs on the game object: PhysicsRagDollComponentV2 (PrehistoricEmma.rag,
-- state Inactive), AnimationComponentV2, AiNavChaseComponent2D (the scene has an OgreRecast navmesh over the arena blocks),
-- SpeechBubbleComponent, a FadeComponent (index 0, it fades out and in again, see fade) and the SimpleSoundComponents "Speech", "Hurt" (Argh.ogg),
-- "Telegraph" (whoosh at the start of every blow, played by the player's script) and "Splash".
-- The sequence, the texts and all values: see EMMA_FIGHT in init.lua.
--
-- Phases:
--   waiting   she stands at her place until Lax comes down to the gate (triggerX)
--   comeIn    she runs towards him, he can still walk. Once she is within greetDistance (on the screen) he stops and greets her
--   approach  Lax stands still, she runs to him
--   dodge     her first blow misses, Lax jumps away (playerDodgeJump)
--   answer    Lax asks what is going on, then he is free
--   fight     she chases him and strikes, a hit pushes her away (push), every pauseInterval she stops (pause)
--   fell      pushed into the pool: splash, she floats and comes to
--   fadeOut   the screen goes dark, Emma and Lax stand on Platform Block_63, the screen comes back
--   revelationPush / revelation  only the first time (LEVEL42_REVELATION in init.lua): in the dark the elder's revelation is pushed
--             (BehindTheScenesLevel42State), the GameState waits paused. When it runs again, the screen comes back and the lesson starts.
--   lesson*   her karate lesson (EMMA_FIGHT.lesson): she shows a kick, Lax has to press the right key, then the next kick, the black belt
--             and her goodbye. Lax can only press keys meanwhile (KarateLesson.active).
--   leaving   the screen goes dark, she is gone, the gate opens, the screen comes back
--   lessonWaiting  the fight is over, but the lesson was left in the middle: it starts again when Lax comes to triggerX
--   done      nothing more

local LOCK_OWNER = "EmmaFightLevel42";
-- The SpeechBubbleComponent holds every finished caption this long on top of its duration (typewriter).
local SPEECH_HOLD_AFTER_REVEAL = 3.0;
local BLEND_TIME = 0.2;
-- Lax is in the pool (also without Water.lua knowing it yet): right of the edge and below the top of Platform Block_63.
local PLAYER_IN_WATER_MAX_Y = 4.5;
-- How quickly she is pulled up to her floating height (1 / s), and the largest velocity of that.
local FLOAT_GAIN = 4.0;
local FLOAT_MAX_SPEED = 3.0;

-- Candidates for each clip, the first one the skeleton has is taken. Missing all of them: a clip whose name ends with the last candidate
-- without the "Girl 1 " prefix (see findClip). Locomotion must be an in place clip, the physics moves her.
local CLIPS =
{
    fightStance = { "Girl 1 Fight Stance", "Girl 1 Idle" },
    idle = { "Girl 1 Idle" },
    run = { "Girl 1 Run In Place", "Girl 1 Run" },
    jumpStart = { "Girl 1 Air Flip", "Girl 1 Jump Up" },
    fall = { "Girl 1 Fall" },
    land = { "Girl 1 Land" },
    damage = { "Girl 1 Damage" },
    lookAround = { "Girl 1 Look Side", "Girl 1 Look Back", "Girl 1 Idle" },
    heavyKick = { "Girl 1 Heavy Kick" },
    lightKick = { "Girl 1 Light Kick" },
    wave = { "Girl 1 Wave", "Girl 1 Idle" }
};

-- Everything of the fight in one table: the module functions would otherwise run into the upvalue limit of Lua 5.1.
local s = {};

local function resetState()
    s.emma = nil;
    s.player = nil;
    s.playerController = nil;
    s.chase = nil;
    s.physics = nil;
    s.animationBlender = nil;
    s.speechBubble = nil;
    s.gate = nil;
    s.gatePhysics = nil;
    s.gateStartPosition = nil;
    s.gateOpen = nil;
    s.hurtSound = nil;
    s.splashSound = nil;
    s.fade = nil;
    s.onFadeDone = nil;
    s.fadeClosureSet = false;
    s.revelationShown = false;
    s.phase = "waiting";
    s.phaseTimer = 0;
    s.fightTimer = 0;
    s.pauseTimer = 0;
    s.pushTimer = 0;
    s.damageTimer = 0;
    s.pushVelocityX = 0;
    s.gateLineTimer = 0;
    s.hintSaid = false;
    s.dodged = false;
    s.answered = false;
    s.splashed = false;
    s.speechDone = false;
    s.waitTime = 0;
    s.lineIndex = 0;
    s.movementLocked = false;
    s.itemsLocked = false;
    s.waitingAtWater = false;
    s.paused = false;
    s.nextPauseTimer = 0;
    s.lineTimer = 0;
    s.profile = nil;
    s.wasAttacking = false;
    s.attackClips = {};
    s.currentAnimation = nil;
    s.originalGravity = nil;
    s.stepIndex = 0;
    s.keysWereDown = {};
    s.laxLineSaid = false;
    s.beltTime = 0;
    s.startPosition = nil;
    s.startOrientation = nil;
end

resetState();

local enemyHitListenerId = nil;

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function log42(text)
    log("[EmmaFightLevel42] " .. text);
end

local function findClip(available, candidates)
    for i = 1, #candidates do
        if (true == available[candidates[i]]) then
            return candidates[i];
        end
    end
    -- The exact name is not there: a clip that ends with the same words, e.g. "Girl 1 Air Flip" for "Air Flip".
    local wanted = string.lower(string.gsub(candidates[#candidates], "^Girl 1 ", ""));
    for clipName, present in pairs(available) do
        local lowerName = string.lower(clipName);
        if (string.len(lowerName) >= string.len(wanted) and wanted == string.sub(lowerName, -string.len(wanted))) then
            return clipName;
        end
    end
    return nil;
end

local function registerClip(available, animationId, candidates)
    local clipName = findClip(available, candidates);
    if (nil ~= clipName) then
        s.animationBlender:registerAnimation(animationId, clipName);
    else
        log42("No clip for " .. candidates[1]);
    end
    return clipName;
end

local function setupAnimations()
    local available = {};
    local clipNames = s.animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end

    -- Blended by the AiNavChaseComponent2D itself (Auto Animation): ANIM_RUN, ANIM_IDLE_1, ANIM_JUMP_START (the salto on every jump),
    -- ANIM_FALL, ANIM_JUMP_END.
    registerClip(available, AnimationBlender.ANIM_IDLE_1, CLIPS.fightStance);
    registerClip(available, AnimationBlender.ANIM_RUN, CLIPS.run);
    registerClip(available, AnimationBlender.ANIM_JUMP_START, CLIPS.jumpStart);
    registerClip(available, AnimationBlender.ANIM_FALL, CLIPS.fall);
    registerClip(available, AnimationBlender.ANIM_JUMP_END, CLIPS.land);
    registerClip(available, AnimationBlender.ANIM_HIGH_JUMP_END, CLIPS.land);
    -- Hers, the chase component does not blend over ANIM_ATTACK_1 and ANIM_TAKE_DAMAGE.
    registerClip(available, AnimationBlender.ANIM_TAKE_DAMAGE, CLIPS.damage);
    registerClip(available, AnimationBlender.ANIM_IDLE_2, CLIPS.idle);
    registerClip(available, AnimationBlender.ANIM_IDLE_3, CLIPS.lookAround);
    -- The lesson: she shows the two kicks and waves goodbye.
    registerClip(available, AnimationBlender.ANIM_ATTACK_2, CLIPS.heavyKick);
    registerClip(available, AnimationBlender.ANIM_ATTACK_3, CLIPS.lightKick);
    registerClip(available, AnimationBlender.ANIM_IDLE_4, CLIPS.wave);

    -- The player's script always blends ANIM_ATTACK_1, the clip behind it is picked at random after every blow (updateAttackClip).
    s.attackClips = {};
    for i = 1, #EMMA_FIGHT.attackClips do
        local clipName = findClip(available, { EMMA_FIGHT.attackClips[i] });
        if (nil ~= clipName) then
            s.attackClips[#s.attackClips + 1] = clipName;
        end
    end
    if (#s.attackClips > 0) then
        s.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, s.attackClips[math.random(#s.attackClips)]);
    else
        log42("None of the attack clips found.");
    end
end

local function playAnimation(animationId, loop)
    s.currentAnimation = animationId;
    s.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, BLEND_TIME, loop);
end

local function updateAttackClip()
    local attacking = true == s.animationBlender:isAnimationActive(AnimationBlender.ANIM_ATTACK_1);
    if (true == s.wasAttacking and false == attacking and #s.attackClips > 1) then
        s.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, s.attackClips[math.random(#s.attackClips)]);
    end
    s.wasAttacking = attacking;
    return attacking;
end

local function setPhase(newPhase)
    s.phase = newPhase;
    s.phaseTimer = 0;
end

local function lockPlayer(lock)
    if (nil == s.playerController or s.movementLocked == lock) then
        do return end;
    end
    s.movementLocked = lock;
    s.playerController:lockMovement(LOCK_OWNER, lock);
end

local function setItemsLocked(lock)
    if (s.itemsLocked == lock) then
        do return end;
    end
    s.itemsLocked = lock;
    if (true == lock) then
        lockItems(EMMA_FIGHT.itemLockLines);
    else
        unlockItems();
    end
end

-- Open = the gate body is moved GATE_OPEN_DROP m down out of the level, closed = back to its place from the editor. setCollidable(false)
-- alone did not free the way: the player still stood in front of the invisible gate (his wall and ground rays hit the body anyway).
-- Moved only when the state changes, so not per frame. Only y changes, the x of the gate stays (updateGateLine).
local GATE_OPEN_DROP = 200.0;

local function setGateClosed(closed)
    if (nil == s.gatePhysics or nil == s.gateStartPosition) then
        do return end;
    end
    local open = not closed;
    if (s.gateOpen == open) then
        do return end;
    end
    s.gateOpen = open;
    s.gatePhysics:setCollidable(closed);
    if (true == closed) then
        s.gatePhysics:setPosition(s.gateStartPosition);
    else
        s.gatePhysics:setPosition(s.gateStartPosition + Vector3(0, -GATE_OPEN_DROP, 0));
    end
end

local function laxSays(text)
    if (nil ~= playerSay) then
        playerSay(text);
    end
end

local function emmaSays(text)
    if (nil == s.speechBubble) then
        do return end;
    end
    s.speechDone = false;
    s.speechBubble:setActivated(false);
    s.speechBubble:setCaptionCount(1);
    s.speechBubble:setCaptionAt(0, text);
    s.speechBubble:setSpeechDurationAt(0, speechDurationFor(text));
    s.speechBubble:restartSequence();
    s.speechBubble:setActivated(true);
    -- Fallback, should reactOnSpeechDone not come
    s.waitTime = speechDurationFor(text) + SPEECH_HOLD_AFTER_REVEAL + 1.0;
end

local function playSound(sound)
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function isPlayerInWater()
    if (nil ~= isPlayerSwimming and true == isPlayerSwimming()) then
        return true;
    end
    local position = s.player:getPosition();
    return position.x > EMMA_FIGHT.waterX and position.y < PLAYER_IN_WATER_MAX_Y;
end

local function isPlayerInReach(profile)
    local delta = s.player:getPosition() - s.emma:getPosition();
    return math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical;
end

local function directionToPlayerX()
    if (s.player:getPosition().x >= s.emma:getPosition().x) then
        return 1;
    end
    return -1;
end

-- The chase component steers again, straight to Lax.
local function resumeChase()
    -- Is Lax still in the water, the fight update stops her at the edge again.
    s.waitingAtWater = false;
    s.chase:setActivated(true);
    s.chase:setPaused(false);
    s.chase:chaseTarget();
end

-- Gone for good: invisible, not hit any more, no AI. Also used at connect, when the fight is over already.
local function removeEmma()
    if (nil ~= s.speechBubble) then
        s.speechBubble:setActivated(false);
    end
    if (nil ~= s.chase) then
        s.chase:setActivated(false);
    end
    if (nil ~= s.physics) then
        s.physics:setGravity(Vector3(0, 0, 0));
        s.physics:applyRequiredForceForVelocity(Vector3(0, 0, 0));
        s.physics:setCollidable(false);
    end
    s.emma:setVisible(false);
end

local function setLessonActive(active)
    if (nil ~= KarateLesson) then
        KarateLesson.active = active;
    end
end

local function finishFight()
    removeEmma();
    setGateClosed(false);
    setItemsLocked(false);
    setLessonActive(false);
    lockPlayer(false);
    setPhase("done");
end

---------------------------------------------------------------------------------------------------
-- Phases
---------------------------------------------------------------------------------------------------

-- Her body: the game object is only the shell, the ragdoll body is what really moves.
local function getEmmaPosition()
    if (nil ~= s.physics) then
        return s.physics:getPosition();
    end
    return s.emma:getPosition();
end

local function updateWaiting(dt)
    local position = s.player:getPosition();
    if (position.x < EMMA_FIGHT.triggerX or position.y > EMMA_FIGHT.triggerMaxY) then
        do return end;
    end
    -- From now on the way back to the SlideUp is closed until Emma is in the water.
    setGateClosed(true);
    setItemsLocked(true);
    s.chase:setChaseSpeed(EMMA_FIGHT.chaseSpeed);
    resumeChase();
    setPhase("comeIn");
end

-- She runs towards him. He greets her only when she is near enough to be seen (greetDistance), at the latest after comeInTimeout.
local function updateComeIn(dt)
    local delta = s.player:getPosition() - getEmmaPosition();
    if (math.abs(delta.x) > EMMA_FIGHT.greetDistance and s.phaseTimer < EMMA_FIGHT.comeInTimeout) then
        do return end;
    end
    lockPlayer(true);
    laxSays(EMMA_FIGHT.introLaxLine);
    setPhase("approach");
end

local function updateApproach(dt)
    local delta = s.player:getPosition() - s.emma:getPosition();
    local arrived = math.abs(delta.x) <= EMMA_FIGHT.dodgeStartDistance and math.abs(delta.y) <= 1.5 and false == s.chase:isJumping();
    if (false == arrived and s.phaseTimer < EMMA_FIGHT.introApproachTimeout) then
        do return end;
    end
    if (false == arrived) then
        -- She did not get to him: the fight starts without the first blow.
        log42("Emma did not reach Lax in time, the fight starts.");
        lockPlayer(false);
        setPhase("fight");
        do return end;
    end
    -- Her first blow: started here, not by the player's script, it misses on purpose.
    s.chase:setPaused(true);
    s.chase:faceTarget();
    playAnimation(AnimationBlender.ANIM_ATTACK_1, true);
    playSound(s.emma:getSimpleSoundComponentFromName("Telegraph"));
    s.dodged = false;
    setPhase("dodge");
end

local function updateDodge(dt)
    if (false == s.dodged and s.phaseTimer >= EMMA_FIGHT.dodgeDelay) then
        s.dodged = true;
        -- Away from her.
        if (nil == playerDodgeJump or false == playerDodgeJump(directionToPlayerX(), EMMA_FIGHT.dodgeVelocityX, EMMA_FIGHT.dodgeVelocityUp, EMMA_FIGHT.dodgeTime)) then
            log42("Lax could not jump away.");
        end
        emmaSays(EMMA_FIGHT.emmaIntroLine);
    end
    if (s.phaseTimer >= EMMA_FIGHT.introAnswerDelay) then
        playAnimation(AnimationBlender.ANIM_IDLE_1, true);
        s.chase:faceTarget();
        laxSays(EMMA_FIGHT.introLaxAnswer);
        setPhase("answer");
    end
end

local function updateAnswer(dt)
    s.chase:faceTarget();
    if (s.phaseTimer < EMMA_FIGHT.introAnswerTime) then
        do return end;
    end
    lockPlayer(false);
    s.fightTimer = 0;
    s.pauseTimer = 0;
    resumeChase();
    setPhase("fight");
end

local function updateGateLine(dt)
    if (s.gateLineTimer > 0) then
        s.gateLineTimer = s.gateLineTimer - dt;
        do return end;
    end
    if (nil == s.gate) then
        do return end;
    end
    -- The gate is one block wide, its position is its left side.
    local gateRight = s.gate:getPosition().x + 1.0;
    if (s.player:getPosition().x <= gateRight + EMMA_FIGHT.gateLineDistance) then
        laxSays(EMMA_FIGHT.gateLines[math.random(#EMMA_FIGHT.gateLines)]);
        s.gateLineTimer = EMMA_FIGHT.gateLineCooldown;
    end
end

-- After a hit: pushed away in pushTime, she flinches until damageTime is over. Returns true while that runs.
local function updatePush(dt)
    if (s.damageTimer <= 0) then
        return false;
    end
    local velocityX = 0;
    if (s.pushTimer > 0) then
        s.pushTimer = s.pushTimer - dt;
        velocityX = s.pushVelocityX;
    end
    s.physics:applyRequiredForceForVelocity(Vector3(velocityX, s.physics:getVelocity().y, 0));
    s.damageTimer = s.damageTimer - dt;
    if (s.damageTimer <= 0) then
        playAnimation(AnimationBlender.ANIM_IDLE_1, true);
        resumeChase();
    end
    return true;
end

-- In the pool: right of its left edge and below the ground of the arena. Read from her body: pushed in at the left edge she sank down there
-- and was not found.
local function hasFallenIntoWater()
    local position = getEmmaPosition();
    return position.x > EMMA_FIGHT.waterX and position.y < EMMA_FIGHT.waterMaxY;
end

local function startFell()
    -- From now on she never appears again, also if the level is left in the middle of the lines.
    setWorldFlag(EMMA_FIGHT.flag);
    s.damageTimer = 0;
    s.pushTimer = 0;
    s.chase:setActivated(false);
    lockPlayer(true);
    s.splashed = false;
    s.lineIndex = 0;
    playAnimation(AnimationBlender.ANIM_IDLE_3, true);
    setPhase("fell");
end

-- The chase component is off meanwhile (its auto animation would blend the fight stance over the normal idle), so she is held here.
local function updatePause(dt)
    s.physics:applyRequiredForceForVelocity(Vector3(0, s.physics:getVelocity().y, 0));
    s.pauseTimer = s.pauseTimer + dt;
    if (s.pauseTimer < EMMA_FIGHT.pauseTime) then
        return true;
    end
    s.pauseTimer = 0;
    s.paused = false;
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);
    resumeChase();
    return false;
end

local function updateFight(dt)
    if (true == hasFallenIntoWater()) then
        startFell();
        do return end;
    end

    -- Near the pool: where she is, so a missed fall can be seen in the log.
    s.waterLogTimer = (s.waterLogTimer or 0) + dt;
    if (s.waterLogTimer >= 2.0) then
        s.waterLogTimer = 0;
        local position = getEmmaPosition();
        if (position.x > EMMA_FIGHT.waterX - 3.0) then
            log42("Near the pool: x " .. string.format("%.2f", position.x) .. " y " .. string.format("%.2f", position.y) .. " (in the water: x > "
                .. EMMA_FIGHT.waterX .. " and y < " .. EMMA_FIGHT.waterMaxY .. ")");
        end
    end

    s.fightTimer = s.fightTimer + dt;
    updateGateLine(dt);

    if (false == s.hintSaid and s.fightTimer >= EMMA_FIGHT.hintTime) then
        s.hintSaid = true;
        laxSays(EMMA_FIGHT.hintLine);
    end

    local attacking = updateAttackClip();

    if (true == updatePush(dt)) then
        do return end;
    end

    if (true == s.paused) then
        if (true == updatePause(dt)) then
            do return end;
        end
    end

    -- Lax swims: she waits at the edge and watches him.
    if (true == isPlayerInWater()) then
        if (false == s.waitingAtWater) then
            s.waitingAtWater = true;
            s.chase:setPaused(true);
            playAnimation(AnimationBlender.ANIM_IDLE_1, true);
        end
        s.chase:faceTarget();
        do return end;
    elseif (true == s.waitingAtWater) then
        s.waitingAtWater = false;
        resumeChase();
    end

    -- Every pauseInterval she stops for a moment, not in the middle of a blow or a jump.
    s.nextPauseTimer = s.nextPauseTimer + dt;
    if (s.nextPauseTimer >= EMMA_FIGHT.pauseInterval and false == attacking and false == s.chase:isJumping()) then
        s.nextPauseTimer = 0;
        s.paused = true;
        s.pauseTimer = 0;
        s.chase:faceTarget();
        s.chase:setActivated(false);
        playAnimation(AnimationBlender.ANIM_IDLE_2, true);
        emmaSays(EMMA_FIGHT.pauseLine);
        do return end;
    end

    -- Tells the player's script every frame while Lax is within her reach. That script decides whether the blow may start (cooldown,
    -- i-frames, trade rule) and blends ANIM_ATTACK_1.
    if (false == s.chase:isJumping() and true == isPlayerInReach(s.profile)) then
        s.chase:faceTarget();
        local eventData = {};
        eventData["enemyId"] = s.emma:getId();
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end

local function updateFell(dt)
    local position = getEmmaPosition();
    if (false == s.splashed and (position.y <= EMMA_FIGHT.surfaceY or s.phaseTimer >= EMMA_FIGHT.splashDelay)) then
        s.splashed = true;
        playSound(s.splashSound);
        -- She floats, the water of the pool only carries the player.
        s.physics:setGravity(Vector3(0, 0, 0));
        s.lineIndex = 1;
        emmaSays(EMMA_FIGHT.waterLines[1]);
        s.lineTimer = 0;
    end

    if (true == s.splashed) then
        local targetY = EMMA_FIGHT.surfaceY - EMMA_FIGHT.floatDepth;
        local velocityY = math.max(-FLOAT_MAX_SPEED, math.min(FLOAT_MAX_SPEED, (targetY - position.y) * FLOAT_GAIN));
        s.physics:applyRequiredForceForVelocity(Vector3(0, velocityY, 0));

        s.lineTimer = s.lineTimer + dt;
        if (true == s.speechDone or s.lineTimer >= s.waitTime) then
            s.lineIndex = s.lineIndex + 1;
            s.lineTimer = 0;
            if (s.lineIndex <= #EMMA_FIGHT.waterLines) then
                emmaSays(EMMA_FIGHT.waterLines[s.lineIndex]);
            else
                s.speechBubble:setActivated(false);
                setPhase("fadeOut");
                if (nil == s.fade) then
                    finishFight();
                    do return end;
                end
                startLessonFade();
            end
        end
    end
end

---------------------------------------------------------------------------------------------------
-- The karate lesson
---------------------------------------------------------------------------------------------------

local function isSpeechOver()
    return true == s.speechDone or s.phaseTimer >= s.waitTime;
end

local function emmaSaysWithButtons(text)
    emmaSays(resolveButtonTags(text, s.player:getInputDeviceComponent()));
end

-- The screen goes dark, onDark runs in the dark. Only ONE FadeComponent, switched between FadeOut and FadeIn: after a fade out its
-- black widget stays up until the same component fades in again. Its closure is registered only once (reactOnFadeCompleted
-- collects closures, it does not replace them) and calls s.onFadeDone. Registered with the first fade, the component is connected then.
local function fadeOutThen(onDark)
    if (nil == s.fade) then
        onDark();
        do return end;
    end
    if (false == s.fadeClosureSet) then
        s.fadeClosureSet = true;
        s.fade:reactOnFadeCompleted(function()
            local onDone = s.onFadeDone;
            s.onFadeDone = nil;
            if (nil ~= onDone) then
                onDone();
            end
        end);
    end
    s.onFadeDone = onDark;
    s.fade:setFadeMode("FadeOut");
    s.fade:setActivated(true);
end

-- The screen comes back.
local function fadeBackIn()
    if (nil == s.fade) then
        do return end;
    end
    s.onFadeDone = nil;
    s.fade:setFadeMode("FadeIn");
    s.fade:setActivated(true);
end

-- The screen goes dark and comes back.
local function fade(onDark)
    fadeOutThen(function()
        onDark();
        fadeBackIn();
    end);
end

-- The elder's revelation comes once, after the fight, before the lesson. Only in the real game, in the editor the lesson comes at once.
local function wantsRevelation()
    if (nil == LEVEL42_REVELATION or false == Core:isGame()) then
        return false;
    end
    return false == isWorldFlagSet(LEVEL42_REVELATION.flag) and nil == Session.cutsceneState;
end

-- In the dark: pushes the revelation (BehindTheScenesLevel42State). The GameState is paused meanwhile, see Session.cutsceneState in
-- PrehistoricLax.lua. Not pushed: the lesson comes at once.
local function updateRevelationPush(dt)
    Session.cutsceneState = "pending";
    Session.cutsceneTimer = 0;
    -- Nobody talks after it, the lesson is started here.
    Session.cutsceneTalkNpcId = nil;
    if (false == AppStateManager:pushAppState(LEVEL42_REVELATION.state)) then
        log42("The state '" .. LEVEL42_REVELATION.state .. "' could not be pushed, the lesson comes without the revelation.");
        Session.cutsceneState = nil;
        fadeBackIn();
        setPhase("lessonFade");
        do return end;
    end
    setWorldFlag(LEVEL42_REVELATION.flag);
    s.revelationShown = true;
    setPhase("revelation");
end

-- The GameState runs again (or the state never came, CUTSCENE_PUSH_TIMEOUT): the screen comes back, Emma starts the lesson a bit later.
local function updateRevelation(dt)
    if ("pending" == Session.cutsceneState) then
        do return end;
    end
    fadeBackIn();
    setPhase("lessonFade");
    s.phaseTimer = -LEVEL42_REVELATION.lessonDelay;
end

-- In the dark: both on Platform Block_63, face to face. One shot, the physics carries on from there.
local function placeForLesson()
    local lesson = EMMA_FIGHT.lesson;
    s.physics:setGravity(s.originalGravity or Vector3(0, -29.9, 0));
    s.physics:setCollidable(true);
    s.physics:setPosition(lesson.emmaPosition);
    s.physics:applyRequiredForceForVelocity(Vector3(0, 0, 0));
    s.emma:setVisible(true);

    local playerPhysics = s.playerController:getPhysicsComponent();
    playerPhysics:setPosition(lesson.laxPosition);
    local forward = s.player:getOrientation() * s.player:getDefaultDirection();
    local towardsEmma = lesson.emmaPosition.x - lesson.laxPosition.x;
    if (forward.x * towardsEmma < 0) then
        playerPhysics:setOrientation(Quaternion(Degree(180), Vector3(0, 1, 0)) * s.player:getOrientation());
    end
    s.chase:faceTarget();
    playAnimation(AnimationBlender.ANIM_IDLE_2, true);
end

function startLessonFade()
    lockPlayer(true);
    setItemsLocked(true);
    setLessonActive(true);
    setPhase("fadeOut");
    fadeOutThen(function()
        placeForLesson();
        if (true == wantsRevelation()) then
            setPhase("revelationPush");
            do return end;
        end
        fadeBackIn();
        setPhase("lessonFade");
    end);
end

local function startDemo(line)
    local step = EMMA_FIGHT.lesson.steps[s.stepIndex];
    if ("heavy" == step.kind) then
        s.animationBlender:blend5(AnimationBlender.ANIM_ATTACK_2, AnimationBlender.BLEND_WHILE_ANIMATING, BLEND_TIME, false);
    else
        s.animationBlender:blend5(AnimationBlender.ANIM_ATTACK_3, AnimationBlender.BLEND_WHILE_ANIMATING, BLEND_TIME, false);
    end
    emmaSaysWithButtons(line);
    setPhase("lessonDemo");
end

-- The keys Lax can press in the lesson. The step's 'action' is right, every other one is wrong.
local function getLessonActions()
    return
    {
        ACTION = NOWA_A_ACTION,
        ATTACK_1 = NOWA_A_ATTACK_1,
        ATTACK_2 = NOWA_A_ATTACK_2,
        JUMP = NOWA_A_JUMP,
        USE = NOWA_A_USE,
        INVENTORY = NOWA_A_INVENTORY,
        MAP = NOWA_A_MAP
    };
end

-- The name of the action pressed in this frame (rising edge), nil if none.
local function readLessonKey()
    local input = s.player:getInputDeviceComponent();
    local pressed = nil;
    for name, action in pairs(getLessonActions()) do
        local down = true == input:isActionDown(action);
        if (true == down and true ~= s.keysWereDown[name] and nil == pressed) then
            pressed = name;
        end
        s.keysWereDown[name] = down;
    end
    return pressed;
end

-- Keys held from before do not count, only a new press.
local function armLessonKeys()
    s.keysWereDown = {};
    local input = s.player:getInputDeviceComponent();
    for name, action in pairs(getLessonActions()) do
        s.keysWereDown[name] = true == input:isActionDown(action);
    end
end

local function updateLesson(dt)
    local lesson = EMMA_FIGHT.lesson;

    if ("lessonFade" == s.phase) then
        if (s.phaseTimer >= lesson.startDelay) then
            -- After the revelation she already promised Lax new tricks.
            if (true == s.revelationShown and nil ~= lesson.introLineAfterRevelation) then
                emmaSays(lesson.introLineAfterRevelation);
            else
                emmaSays(lesson.introLine);
            end
            setPhase("lessonIntro");
        end
    elseif ("lessonIntro" == s.phase) then
        if (true == isSpeechOver()) then
            s.stepIndex = 1;
            startDemo(lesson.steps[1].demoLine);
        end
    elseif ("lessonDemo" == s.phase) then
        if (s.phaseTimer >= lesson.demoTime) then
            playAnimation(AnimationBlender.ANIM_IDLE_2, true);
            armLessonKeys();
            setPhase("lessonInput");
        end
    elseif ("lessonInput" == s.phase) then
        local step = lesson.steps[s.stepIndex];
        local pressed = readLessonKey();
        if (nil == pressed) then
            do return end;
        end
        if (pressed == step.action and nil ~= playerLessonKick and true == playerLessonKick(step.kind)) then
            s.laxLineSaid = false;
            setPhase("lessonLax");
        elseif (pressed ~= step.action) then
            startDemo(lesson.wrongLines[math.random(#lesson.wrongLines)]);
        end
    elseif ("lessonLax" == s.phase) then
        local step = lesson.steps[s.stepIndex];
        if (false == s.laxLineSaid and s.phaseTimer >= lesson.laxLineDelay) then
            s.laxLineSaid = true;
            laxSays(step.laxLine);
        end
        if (s.phaseTimer >= lesson.laxLineDelay + speechDurationFor(step.laxLine) + 0.5) then
            emmaSays(step.explainLine);
            setPhase("lessonExplain");
        end
    elseif ("lessonExplain" == s.phase) then
        if (true == isSpeechOver()) then
            if (s.stepIndex < #lesson.steps) then
                s.stepIndex = s.stepIndex + 1;
                startDemo(lesson.steps[s.stepIndex].demoLine);
            else
                emmaSays(lesson.beltLine);
                setPhase("lessonBelt");
            end
        end
    elseif ("lessonBelt" == s.phase) then
        if (true == isSpeechOver()) then
            s.beltTime = 2.0;
            if (nil ~= giveBlackBelt) then
                s.beltTime = giveBlackBelt() + 1.5;
            end
            setPhase("lessonBeltLax");
        end
    elseif ("lessonBeltLax" == s.phase) then
        if (s.phaseTimer >= s.beltTime) then
            playAnimation(AnimationBlender.ANIM_IDLE_4, true);
            emmaSays(lesson.goodbyeLine);
            setPhase("lessonGoodbye");
        end
    elseif ("lessonGoodbye" == s.phase) then
        if (true == isSpeechOver() or s.phaseTimer >= lesson.goodbyeTime + s.waitTime) then
            if (nil ~= s.speechBubble) then
                s.speechBubble:setActivated(false);
            end
            setPhase("leaving");
            fade(function()
                finishFight();
            end);
        end
    end
end

-- The fight is over, the lesson not (left in the middle): it starts again at the trigger.
local function updateLessonWaiting(dt)
    local position = s.player:getPosition();
    if (position.x < EMMA_FIGHT.triggerX or position.y > EMMA_FIGHT.triggerMaxY) then
        do return end;
    end
    setGateClosed(true);
    startLessonFade();
end

local function setupSpeechBubble(controller)
    if (nil == s.speechBubble) then
        do return end;
    end
    s.speechBubble:setActivated(false);
    s.speechBubble:setKeepCaption(false);
    local cameraGameObject = controller:getGameObjectFromName("GameCamera");
    if (nil ~= cameraGameObject) then
        s.speechBubble:setOrientationTargetId(cameraGameObject:getId());
    end
    s.speechBubble:reactOnSpeechDone(function()
        s.speechDone = true;
    end);
end

EmmaFightLevel42 = {}

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- Every Lax hit (WeaponStick.lua): she is pushed away from him and flinches. She can not be beaten, the energy of her profile does not run
-- out.
EmmaFightLevel42["onEnemyHit"] = function(eventData)
    if (nil == s.emma or eventData["enemyId"] ~= s.emma:getId() or "fight" ~= s.phase) then
        do return end;
    end

    local directionX = 0;
    if (nil ~= eventData["hitDirection"]) then
        directionX = eventData["hitDirection"].x;
    end
    if (0 == directionX) then
        directionX = -directionToPlayerX();
    elseif (directionX > 0) then
        directionX = 1;
    else
        directionX = -1;
    end

    if (nil ~= s.hurtSound) then
        s.hurtSound:setPitch(EMMA_FIGHT.hurtPitchMin + math.random() * (EMMA_FIGHT.hurtPitchMax - EMMA_FIGHT.hurtPitchMin));
        playSound(s.hurtSound);
    end

    -- A hit during her pause ends it.
    s.paused = false;
    s.pauseTimer = 0;
    if (nil ~= s.speechBubble) then
        s.speechBubble:setActivated(false);
    end

    s.chase:setActivated(false);
    s.pushVelocityX = directionX * EMMA_FIGHT.pushDistance / EMMA_FIGHT.pushTime;
    s.pushTimer = EMMA_FIGHT.pushTime;
    s.damageTimer = math.max(EMMA_FIGHT.pushTime, EMMA_FIGHT.damageTime);
    playAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, true);
end

---------------------------------------------------------------------------------------------------
-- Script
---------------------------------------------------------------------------------------------------

EmmaFightLevel42["connect"] = function(gameObject)
    resetState();
    local controller = AppStateManager:getGameObjectController();
    s.emma = controller:castGameObject(gameObject);
    s.player = controller:getGameObjectFromName(PLAYER_NAME);
    if (nil ~= s.player) then
        s.playerController = s.player:getPlayerControllerJumpNRunComponent();
    end
    s.startPosition = s.emma:getPosition();
    s.startOrientation = s.emma:getOrientation();

    s.physics = s.emma:getPhysicsRagDollComponentV2();
    if (nil ~= s.physics) then
        s.originalGravity = s.physics:getGravity();
    end
    s.chase = s.emma:getAiNavChaseComponent2D();
    s.speechBubble = s.emma:getSpeechBubbleComponent();
    s.hurtSound = s.emma:getSimpleSoundComponentFromName("Hurt");
    s.splashSound = s.emma:getSimpleSoundComponentFromName("Splash");
    s.fade = s.emma:getFadeComponentFromIndex(0);

    s.gate = controller:getGameObjectFromName(EMMA_FIGHT.gateName);
    if (nil ~= s.gate) then
        s.gatePhysics = s.gate:getPhysicsArtifactComponent();
        if (nil ~= s.gatePhysics) then
            s.gateStartPosition = s.gatePhysics:getPosition();
        end
    else
        log42("The gate '" .. EMMA_FIGHT.gateName .. "' is missing.");
    end
    -- Open until Lax comes down, so nothing is in his way before. First of all, so the way stays free also when something below is missing.
    setGateClosed(false);

    if (nil == s.player or nil == s.playerController or nil == s.physics or nil == s.chase) then
        log42("The player, the PhysicsRagDollComponentV2 or the AiNavChaseComponent2D is missing.");
        s.phase = "done";
        do return end;
    end

    local animationComponent = s.emma:getAnimationComponentV2();
    if (nil ~= animationComponent) then
        s.animationBlender = animationComponent:getAnimationBlender();
        setupAnimations();
    end

    if (true == isWorldFlagSet(EMMA_FIGHT.flag)) then
        removeEmma();
        if (true == isWorldFlagSet(ABILITY_BLACK_BELT) or nil == s.animationBlender) then
            setPhase("done");
            do return end;
        end
        -- The lesson was not finished: it comes again, see updateLessonWaiting.
        s.chase:setTargetId(s.player:getId());
        s.chase:setActivated(false);
        setupSpeechBubble(controller);
        setPhase("lessonWaiting");
        do return end;
    end

    s.chase:setTargetId(s.player:getId());
    -- This script decides when she runs.
    s.chase:setAutoChase(false);
    s.chase:setAlwaysTrack(true);
    s.chase:setChaseSpeed(EMMA_FIGHT.chaseSpeed);
    -- With the difficulty applied.
    s.profile = getEnemyProfile(s.emma:getTagName());
    -- She stands still a bit inside her reach, so she strikes instead of pushing him away.
    s.chase:setStopDistance(s.profile.attackReach * 0.8);
    -- Off until Lax comes: its auto animation would blend the fight stance over her normal idle.
    s.chase:setActivated(false);

    setupSpeechBubble(controller);

    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    end
    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, EmmaFightLevel42["onEnemyHit"]);

    playAnimation(AnimationBlender.ANIM_IDLE_2, true);
    setPhase("waiting");
end

EmmaFightLevel42["disconnect"] = function()
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        enemyHitListenerId = nil;
    end
    lockPlayer(false);
    setItemsLocked(false);
    setLessonActive(false);
    -- Back as in the editor.
    if (nil ~= s.gatePhysics) then
        s.gatePhysics:setCollidable(true);
        if (nil ~= s.gateStartPosition and true == s.gateOpen) then
            s.gatePhysics:setPosition(s.gateStartPosition);
        end
    end
    if (nil ~= s.speechBubble) then
        s.speechBubble:setActivated(false);
    end
    if (nil ~= s.physics) then
        if (nil ~= s.originalGravity) then
            s.physics:setGravity(s.originalGravity);
        end
        s.physics:setCollidable(true);
    end
    if (nil ~= s.emma) then
        s.emma:setVisible(true);
        if (nil ~= s.startPosition) then
            s.emma:getSceneNode():setPosition(s.startPosition);
        end
        if (nil ~= s.startOrientation) then
            s.emma:getSceneNode():setOrientation(s.startOrientation);
        end
    end
    resetState();
end

EmmaFightLevel42["update"] = function(dt)
    if (nil == s.emma or nil == s.player or "done" == s.phase or "fadeOut" == s.phase) then
        do return end;
    end
    s.phaseTimer = s.phaseTimer + dt;

    if ("waiting" == s.phase) then
        updateWaiting(dt);
    elseif ("comeIn" == s.phase) then
        updateComeIn(dt);
    elseif ("approach" == s.phase) then
        updateApproach(dt);
    elseif ("dodge" == s.phase) then
        updateDodge(dt);
    elseif ("answer" == s.phase) then
        updateAnswer(dt);
    elseif ("fight" == s.phase) then
        updateFight(dt);
    elseif ("fell" == s.phase) then
        updateFell(dt);
    elseif ("revelationPush" == s.phase) then
        updateRevelationPush(dt);
    elseif ("revelation" == s.phase) then
        updateRevelation(dt);
    elseif ("lessonWaiting" == s.phase) then
        updateLessonWaiting(dt);
    elseif ("leaving" ~= s.phase) then
        updateLesson(dt);
    end
end
