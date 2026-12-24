module("TRexChase", package.seeall);
-- Scene: Level42

require("init");

---------------------------------------------------------------------------------------------------
-- TRexChase: the stampede of Level42. On the T-Rex (TREX_CHASE.trexName), it directs the whole scene. The values and the
-- flow are described at TREX_CHASE in init.lua. Every animal of the herd moves itself (HerdParasaurolophus.lua), both share TRexChaseState:
--   phase          "Idle" (waits for the trigger), "Chase", "Tree" (pushes the tree over), "Roar", "Leave", "Gone" (T-Rex away),
--                  "Done" (over, or already survived before: nothing happens)
--   speed          m/s of the chase (max speed of Lax * TREX_CHASE.speedFactor)
--   playerHidden   true while Lax hides ducked at an Obstacle, then nothing hurts him
--   herdAlive      how many animals still run (HerdParasaurolophus.lua counts itself down)
--   playerDead     Lax died: no relief, no flag, the next visit plays it again
--   herdX          x of every animal that still runs to -x (key: its id), the T-Rex waits at the tree until all are past it
--   wrongWay       Lax ran on to the right against the herd (TREX_CHASE.wrongWayDistance past the trigger): the herd runs him down
--
-- During the chase the T-Rex runs BESIDE Lax in the background (TREX_CHASE.trexLaneZ), so it is on screen, and bites in from
-- the side now and then: warning (roar), lunge into the lane of Lax, bite. Ducking or running back out of the bite dodges it. From
-- TREX_CHASE.biteEndX on it falls back, waits at the tree until the herd has passed it and then pushes it over.
-- Lax ducked too long (TREX_CHASE.eatTime) before that: the T-Rex eats him (killPlayerSwallowed in PrehistoricLax.lua, he is gone).
-- Its clip follows its speed: Idle standing or only turning, Walk slow, Run fast.
--
-- Needs on the T-Rex: PhysicsActiveComponent (Category Herd, ConstraintAxis 0 0 1, ConstraintDirection 0 1 0), AnimationComponentV2, the
-- SimpleSoundComponents "StepsFar" (dinosteps1.wav, DistanceVolume off), "Steps" (dinosteps1.wav, DistanceVolume on), "Call" (trexCall.ogg),
-- all one-shots with FadeInFadeOut 0 0. On the tree (TREX_CHASE.treeName): PhysicsActiveComponent + JointHingeComponent (pin 0 0 1) and the
-- SimpleSoundComponent "Crash" (explode2.wav).
---------------------------------------------------------------------------------------------------

local trex = nil;
local trexId = nil;
local physicsComponent = nil;
local animationBlender = nil;
local player = nil;
local playerController = nil;
local playerPhysics = nil;
local playerBlender = nil;
local followCamera = nil;
local tree = nil;
local treePhysics = nil;
local config = nil;

local farStepTimer = 0;
local stepTimer = 0;
local stepCount = 0;
local phaseTimer = 0;
local treeOmega = 0;
local shiverTimer = 0;
local shiverSign = 1;
local shiverFlipTimer = 0;
local reliefStarted = false;
local playerDeadListenerId = nil;
-- The music of the stampede (TREX_CHASE.musicStartX) runs.
local musicStarted = false;
-- The level music is held off until the stampede is survived. levelMusicFadeTimer: a fade out of it is running (not started again meanwhile).
local holdLevelMusic = false;
local levelMusicFadeTimer = 0;

-- The side bites: "Pace" (runs beside Lax), "Warn", "Lunge", "Bite", "Recover". biteX: x of the bite. While Lax runs on in his running
-- direction of the warning (biteDirX) it follows where he will be at the bite, turned back or stopped it stays where it was.
local biteState = "Pace";
local biteTimer = 0;
local biteX = 0;
local biteDirX = 0;
local biteHit = false;
local dropBack = false;
-- At the tree: how long Lax has been hidden / not hidden while the T-Rex waits there.
local treeHiddenTimer = 0;
local treeWaitTimer = 0;
local faceSignX = -1;
local axisReleased = false;
-- The looping clip that plays now (blendAnimation does not start it again).
local currentLoopAnimationId = nil;
-- The ram at the tree: running at it (treeRamming), the head hit the tree (treeHit).
local treeRamming = false;
local treeHit = false;
-- Standing still during the chase: how long Lax has stood (stallTimer) / runs again (stallMoveTimer), see updateStall.
local stallTimer = 0;
local stallMoveTimer = 0;
-- How long Lax has been ducked during the chase, the T-Rex eats him after TREX_CHASE.eatTime.
local eatTimer = 0;
-- Dust: at the feet of the T-Rex (ParticleFxComponent "Dust") and the brown cloud over the herd lanes (TREX_CHASE.dustCloudName,
-- FogCloudComponent). Both optional.
local trexDust = nil;
local trexDustOn = false;
local dustCloud = nil;
local dustCloudComponent = nil;
local dustCloudOn = false;
-- How long the herd runs already (the cloud comes only after dustCloudDelay), and the x of the cloud box (it follows the herd).
local dustHerdTime = 0;
local dustCloudX = nil;

-- The obstacles (TagName Obstacle): Lax hides at them. And everything that breaks when the T-Rex passes (TREX_CHASE.breakableTagNames).
local obstacleIds = {};
local breakableIds = {};
local brokenIds = {};

TRexChase = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function playSound(gameObject, name)
    if (nil == gameObject) then
        do return end;
    end
    local sound = gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

-- The music of the stampede (TREX_CHASE.musicSoundName on the T-Rex): on (fades in) or off (fades out, see FadeInFadeOut in the scene).
local function setChaseMusic(on)
    if (nil == trex) then
        do return end;
    end
    local music = trex:getSimpleSoundComponentFromName(config.musicSoundName);
    if (nil == music) then
        log("[TRexChase] No SimpleSound '" .. config.musicSoundName .. "' on the T-Rex");
        do return end;
    end
    if (true == on) then
        if (music:getSoundName() ~= config.musicFileName) then
            music:setSoundName(config.musicFileName);
        end
        music:setActivated(false);
        music:setActivated(true);
        musicStarted = true;
        log("[TRexChase] Music of the stampede starts");
    elseif (true == musicStarted) then
        music:setActivated(false);
        musicStarted = false;
    end
end

-- The level music (LEVEL_MUSIC, played by the game state; getLevelMusic only exists in the game, not in the editor).
local function getCurrentLevelMusic()
    if (nil == getLevelMusic) then
        return nil;
    end
    return getLevelMusic();
end

-- Every frame until the stampede is survived: the level music is faded out (it also comes on again from Level41 or after the menu).
local function updateHoldLevelMusic(dt)
    if (false == holdLevelMusic) then
        do return end;
    end
    if (levelMusicFadeTimer > 0) then
        levelMusicFadeTimer = levelMusicFadeTimer - dt;
        do return end;
    end
    local music = getCurrentLevelMusic();
    if (nil ~= music and true == music:isPlaying()) then
        music:fadeOut(config.levelMusicFadeOutTime);
        levelMusicFadeTimer = config.levelMusicFadeOutTime + 0.2;
    end
end

-- The stampede is over (or the scene is left): the level music comes back.
local function releaseLevelMusic(fadeInTime)
    if (false == holdLevelMusic) then
        do return end;
    end
    holdLevelMusic = false;
    levelMusicFadeTimer = 0;
    local music = getCurrentLevelMusic();
    if (nil ~= music and false == music:isPlaying()) then
        music:fadeIn(fadeInTime);
        music:play();
    end
end

-- Same steps as say() of PrehistoricLax.lua (that one lives in its module, see WeaponStick.lua), for one or more captions.
local function sayLines(lines)
    if (nil == player or nil == lines or 0 == #lines) then
        do return end;
    end
    local bubble = player:getSpeechBubbleComponent();
    if (nil == bubble) then
        do return end;
    end
    bubble:setActivated(false);
    bubble:setCaptionCount(#lines);
    for i = 1, #lines do
        -- Attention: the captions of the component start at index 0.
        bubble:setCaptionAt(i - 1, lines[i]);
        bubble:setSpeechDurationAt(i - 1, speechDurationFor(lines[i]));
    end
    bubble:restartSequence();
    bubble:setActivated(true);
end

local function shake(strength)
    if (nil ~= followCamera and strength > 0) then
        followCamera:addShake(strength);
    end
end

-- A looping clip that already plays is not blended again: every blend starts the clip at 0, called every frame (Idle at the tree, Walk
-- before it) the T-Rex twitched.
local function blendAnimation(animationId, loop, blendTime)
    if (nil == animationBlender or false == animationBlender:hasAnimation(animationId)) then
        do return end;
    end
    if (true == loop and animationId == currentLoopAnimationId) then
        do return end;
    end
    if (true == loop) then
        currentLoopAnimationId = animationId;
    else
        currentLoopAnimationId = nil;
    end
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.2, loop);
end

-- The first clip of 'candidates' the mesh has, see Ankylosaurus.lua.
local function registerClip(available, animationId, candidates)
    for i = 1, #candidates do
        if (true == available[candidates[i]]) then
            animationBlender:registerAnimation(animationId, candidates[i]);
            do return end;
        end
    end
    log("[TRexChase] No clip for " .. candidates[1]);
end

-- The clips of TRex.mesh: Bite, Damage_A/B, Die, Fall, Get_Up, Idle, Jump_Up, Land, Look_Back, Look_Side, Roar, Run, Run_Turn_Left/Right,
-- Stomp, Tail, Turn_Left/Right, Walk, Walk_InPlace, Walk_Turn_Left/Right(_InPlace).
local function registerAnimations()
    animationBlender = trex:getAnimationComponentV2():getAnimationBlender();
    local available = {};
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end
    registerClip(available, AnimationBlender.ANIM_IDLE_1, { "Idle" });
    registerClip(available, AnimationBlender.ANIM_RUN, { "Run_InPlace", "Run" });
    registerClip(available, AnimationBlender.ANIM_WALK_NORTH, { "Walk_InPlace", "Walk" });
    registerClip(available, AnimationBlender.ANIM_ROAR, { "Roar" });
    -- The ram at the tree (TREX_CHASE.treeRamClip: "Bite" = with the head, "Stomp" = a kick).
    registerClip(available, AnimationBlender.ANIM_ATTACK_1, { config.treeRamClip, "Bite", "Stomp" });
    registerClip(available, AnimationBlender.ANIM_ATTACK_2, { "Bite" });
    -- Eating the ducked Lax (TREX_CHASE.eatClip, a bite low to the ground, if the mesh has it; else the normal bite).
    registerClip(available, AnimationBlender.ANIM_ATTACK_3, { config.eatClip, "Bite" });
    -- From -x to -z is a turn to the RIGHT (seen from above). The Turn_Left clip turned the feet the other way, that looked like twitching.
    -- The in place clip has no root motion, so it can loop while the body turns.
    registerClip(available, AnimationBlender.ANIM_ACTION_1, { "Walk_Turn_Right_InPlace", "Walk_Turn_Right", "Turn_Right" });
end

-- All game objects of the given TagName, as ids.
local function collectIds(tagName, ids)
    local gameObjects = AppStateManager:getGameObjectController():getGameObjectsFromTagName(tagName);
    -- Attention: the table from C++ starts at index 0, pairs() does not care.
    for key, object in pairs(gameObjects) do
        local gameObject = AppStateManager:getGameObjectController():castGameObject(object);
        ids[#ids + 1] = gameObject:getId();
    end
end

-- Hides a game object and takes its body out of the world (the herd and the T-Rex after the scene, or when it was survived before).
local function retire(gameObject)
    if (nil == gameObject) then
        do return end;
    end
    gameObject:setVisible(false);
    local physics = gameObject:getPhysicsActiveComponent();
    if (nil ~= physics) then
        physics:setVelocity(Vector3(0, 0, 0));
        physics:setActivated(false);
    end
end

local function retireHerd()
    local herd = AppStateManager:getGameObjectController():getGameObjectsFromTagName(config.herdTagName);
    for key, object in pairs(herd) do
        retire(AppStateManager:getGameObjectController():castGameObject(object));
    end
end

local function setHerdVisible(visible)
    local herd = AppStateManager:getGameObjectController():getGameObjectsFromTagName(config.herdTagName);
    local count = 0;
    for key, object in pairs(herd) do
        AppStateManager:getGameObjectController():castGameObject(object):setVisible(visible);
        count = count + 1;
    end
    return count;
end

-- Turned towards the direction (x, z) around the up axis, from the 'Default Direction' of the T-Rex (like Ankylosaurus.lua). A force.
local function faceDirection(directionX, directionZ)
    local defaultDirection = trex:getDefaultDirection();
    local yaw = math.atan2(directionX, directionZ) - math.atan2(defaultDirection.x, defaultDirection.z);
    physicsComponent:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), config.turnStrength);
end

-- Ducked: the duck pose, or the sneak clip of the crouched walk.
local function isPlayerDucked()
    if (nil == playerBlender) then
        return false;
    end
    return true == playerBlender:isAnimationActive(AnimationBlender.ANIM_DUCK) or true == playerBlender:isAnimationActive(AnimationBlender.ANIM_SNEAK);
end

-- Lax hides: ducked and an Obstacle right above him, or its middle very close.
local function isPlayerHidden()
    if (false == isPlayerDucked()) then
        return false;
    end

    local playerPosition = player:getPosition();
    local from = Vector3(playerPosition.x, playerPosition.y + 0.3, playerPosition.z);
    local to = Vector3(playerPosition.x, playerPosition.y + config.hideRayUp, playerPosition.z);
    local contactData = playerPhysics:getContactOnLine(from, to, "Obstacle");
    local hitGameObject = contactData:getHitGameObject();
    if (nil ~= hitGameObject and "Obstacle" == hitGameObject:getTagName()) then
        return true;
    end

    local controller = AppStateManager:getGameObjectController();
    for i = 1, #obstacleIds do
        local obstacle = controller:getGameObjectFromId(obstacleIds[i]);
        if (nil ~= obstacle) then
            local delta = obstacle:getPosition() - playerPosition;
            if (math.abs(delta.x) <= config.hideReachX and math.abs(delta.z) <= config.hideReachZ) then
                return true;
            end
        end
    end
    return false;
end

-- Hurts Lax as a scripted blow (BossStrikeEvent): no parry by the cudgel, i-frames and ragdoll are checked by PrehistoricLax.lua.
local function strikePlayer(source, profile)
    local eventData = {};
    eventData["enemyId"] = source:getId();
    eventData["sourcePosition"] = source:getPosition();
    eventData["strengthFactor"] = 1.0;
    eventData["knockbackHorizontal"] = profile.playerKnockbackHorizontal;
    eventData["knockbackUp"] = profile.playerKnockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

-- Everything breakable the T-Rex passes crumbles once (its PhysicsCrumbleComponent), the pieces fly to -x.
local function breakPassedObjects()
    local controller = AppStateManager:getGameObjectController();
    local position = trex:getPosition();
    for i = 1, #breakableIds do
        local id = breakableIds[i];
        if (true ~= brokenIds[id]) then
            local gameObject = controller:getGameObjectFromId(id);
            if (nil ~= gameObject) then
                local delta = gameObject:getPosition() - position;
                if (math.abs(delta.x) <= config.breakReachX + config.trexReachX and math.abs(delta.z) <= config.breakReachZ + config.trexReachZ) then
                    brokenIds[id] = true;
                    -- PhysicsCrumbleComponent (Voronoi pieces) instead of the old MeshSplitter of PhysicsActiveDestructableComponent.
                    local crumble = gameObject:getPhysicsCrumbleComponent();
                    if (nil ~= crumble and false == crumble:isCrumbled()) then
                        crumble:hitFrom(crumble:getRemainingEnergy() + 1, Vector3(-config.breakImpulse, config.breakImpulse * 0.5, 0));
                    end
                end
            end
        end
    end
end

-- The steps of the running T-Rex: shake by the distance to Lax, the sound every second step. Standing or only turning (slower than
-- trexIdleSpeed, the Idle clip) there are no steps: the ground shook while it stood beside the ducked Lax.
local function updateSteps(dt)
    local velocity = physicsComponent:getVelocity();
    if (math.sqrt(velocity.x * velocity.x + velocity.z * velocity.z) < config.trexIdleSpeed) then
        stepTimer = 0;
        do return end;
    end
    stepTimer = stepTimer - dt;
    if (stepTimer > 0) then
        do return end;
    end
    stepTimer = config.stepInterval;
    stepCount = stepCount + 1;
    local distance = math.abs(trex:getPosition().x - player:getPosition().x);
    local nearness = 1.0 - distance / config.stepShakeDistance;
    if (nearness > 0) then
        shake(config.stepShakeMax * nearness);
    end
    if (0 == stepCount % 2) then
        playSound(trex, "Steps");
    end
end

-- The dust of the stampede. The T-Rex kicks up dust while it walks or runs (like its steps). The cloud comes only after the herd ran
-- dustCloudDelay s in its lanes (TRexChaseState.herdX), fades in slowly and fades out when the last one is gone. Its box hangs behind the
-- running animals and follows them (no physics, so setPosition per frame is fine), the herd runs through it and stirs it (Categories Herd).
local function updateDust(phase, dt)
    local active = ("Idle" ~= phase and "Done" ~= phase);
    if (nil ~= trexDust) then
        local moving = false;
        if (true == active and nil ~= physicsComponent) then
            local velocity = physicsComponent:getVelocity();
            moving = math.sqrt(velocity.x * velocity.x + velocity.z * velocity.z) >= config.trexIdleSpeed;
        end
        if (moving ~= trexDustOn) then
            trexDustOn = moving;
            trexDust:setActivated(moving);
        end
    end
    if (nil == dustCloudComponent) then
        do return end;
    end
    local herdRunning = (true == active and nil ~= TRexChaseState.herdX and nil ~= next(TRexChaseState.herdX));
    -- The herd has to run a while, before it stirs up a cloud.
    if (true == herdRunning) then
        dustHerdTime = dustHerdTime + dt;
    else
        dustHerdTime = 0;
    end
    local cloudWanted = (true == herdRunning and dustHerdTime >= config.dustCloudDelay);
    if (cloudWanted ~= dustCloudOn) then
        dustCloudOn = cloudWanted;
        if (true == cloudWanted) then
            dustCloudComponent:fadeDensity(config.dustCloudDensity, config.dustCloudFadeInTime);
        else
            dustCloudComponent:fadeDensity(0, config.dustCloudFadeOutTime);
        end
    end

    -- The box hangs behind the running animals (they run to -x, the dust stays right of them), it follows them smoothly. Without
    -- running animals it stays where it is and fades out there.
    local playerPosition = player:getPosition();
    if (true == herdRunning) then
        local sumX = 0;
        local count = 0;
        for key, herdX in pairs(TRexChaseState.herdX) do
            sumX = sumX + herdX;
            count = count + 1;
        end
        local targetX = sumX / count + config.dustCloudTrailX;
        if (nil == dustCloudX or false == dustCloudOn) then
            dustCloudX = targetX;
        else
            dustCloudX = dustCloudX + (targetX - dustCloudX) * math.min(1, config.dustCloudFollowSpeed * dt);
        end
    elseif (nil == dustCloudX) then
        dustCloudX = playerPosition.x;
    end
    dustCloud:getSceneNode():setPosition(Vector3(dustCloudX, playerPosition.y + config.dustCloudOffsetY, config.dustCloudZ));
end

-- The tilt of the tree from the up axis in degrees.
local function getTreeAngle()
    local up = treePhysics:getUp();
    local cosAngle = up.y;
    if (cosAngle > 1) then
        cosAngle = 1;
    elseif (cosAngle < -1) then
        cosAngle = -1;
    end
    return math.deg(math.acos(cosAngle));
end

local function clamp(value, minimum, maximum)
    if (value < minimum) then
        return minimum;
    elseif (value > maximum) then
        return maximum;
    end
    return value;
end

-- Velocity on x to hold the place 'targetX' that moves with 'targetVelocityX', at most 'maxSpeed'. Without the velocity of the place the
-- T-Rex lagged velocity / trexPaceGain behind it (8 / 2 = 4 m when Lax runs), so it was never within biteStartRange and never bit.
local function velocityXFollow(targetX, targetVelocityX, maxSpeed)
    return clamp(targetVelocityX + (targetX - trex:getPosition().x) * config.trexPaceGain, -maxSpeed, maxSpeed);
end

-- Bite x: where Lax will be when the bite comes ('timeToBite' s), as long as he runs on in the direction of the warning.
-- Returns the velocity of the bite x (0 when it stays).
local function updateBiteX(timeToBite)
    local playerVelocityX = playerPhysics:getVelocity().x;
    if (0 ~= biteDirX and playerVelocityX * biteDirX > 1.0) then
        biteX = player:getPosition().x + playerVelocityX * math.max(timeToBite, 0);
        return playerVelocityX;
    end
    -- Turned back or stopped: the bite x stays, from now on for this bite.
    biteDirX = 0;
    return 0;
end

-- Velocity on z towards 'targetZ', at most 'maxSpeed'.
local function velocityZTowards(targetZ, maxSpeed)
    return clamp((targetZ - trex:getPosition().z) * config.trexLaneGain, -maxSpeed, maxSpeed);
end

-- Runs along x: turned into its running direction, standing it keeps the last one.
local function faceRun(velocityX)
    if (velocityX < -1.0) then
        faceSignX = -1;
    elseif (velocityX > 1.0) then
        faceSignX = 1;
    end
    faceDirection(faceSignX, 0);
end


local function blendRun()
    blendAnimation(AnimationBlender.ANIM_RUN, true, 0.3);
    animationBlender:setAnimationSpeed(config.trexAnimationSpeed);
end

-- The clip by its speed on x: standing or only turning Idle (it ran on the spot when Lax stood ducked), slow Walk, fast Run.
local function blendLocomotion(velocityX)
    local speed = math.abs(velocityX);
    if (speed < config.trexIdleSpeed) then
        blendAnimation(AnimationBlender.ANIM_IDLE_1, true, 0.3);
        animationBlender:setAnimationSpeed(1.0);
    elseif (speed < config.trexWalkSpeed) then
        blendAnimation(AnimationBlender.ANIM_WALK_NORTH, true, 0.3);
        animationBlender:setAnimationSpeed(1.0);
    else
        blendRun();
    end
end

local function nextBiteDelay()
    return config.biteIntervalMin + math.random() * (config.biteIntervalMax - config.biteIntervalMin);
end

-- The bite reaches Lax: not ducked, not hidden, near the locked bite x, and not far above or below.
local function canBitePlayer()
    if (true == TRexChaseState.playerHidden or true == isPlayerDucked()) then
        return false;
    end
    local playerPosition = player:getPosition();
    local deltaY = playerPosition.y - trex:getPosition().y;
    return math.abs(playerPosition.x - biteX) <= config.biteReachX and deltaY >= -2.0 and deltaY <= config.trexReachY;
end

---------------------------------------------------------------------------------------------------
-- Phases
---------------------------------------------------------------------------------------------------

local function startChase()
    TRexChaseState.phase = "Chase";
    TRexChaseState.speed = playerPhysics:getMaxSpeed() * config.speedFactor;
    TRexChaseState.herdAlive = setHerdVisible(true);
    trex:setVisible(true);
    sayLines(config.sightLines);
    -- No lucky star and no bomb in this scene.
    lockItems(config.itemLockLines);
    if (nil ~= cancelLuckyStar) then
        cancelLuckyStar();
    end
    playSound(trex, "Call");
    blendAnimation(AnimationBlender.ANIM_RUN, true, 0.2);
    animationBlender:setAnimationSpeed(config.trexAnimationSpeed);
    stepTimer = 0;
    -- Off the plane of the level: it runs in its own lane behind Lax (trexLaneZ) and lunges into his lane for a bite.
    physicsComponent:releaseConstraintAxis();
    axisReleased = true;
    biteState = "Pace";
    biteTimer = config.biteFirstDelay;
    biteHit = false;
    dropBack = false;
    TRexChaseState.dropBack = false;
    faceSignX = -1;
    log("[TRexChase] Chase started with " .. toString(TRexChaseState.speed) .. " m/s, herd: " .. toString(TRexChaseState.herdAlive));
end

-- Falls back from biteEndX on: to the lane of the tree, slower than Lax, so he reaches the hiding place first. It waits treeRamDistance
-- in front of the contact point of the tree (treeContactDistance), from there it rams the tree.
local function updateDropBack(dt)
    local position = trex:getPosition();
    local distanceToTree = 1000;
    local laneZ = config.trexLaneZ;
    if (nil ~= tree) then
        distanceToTree = position.x - tree:getPosition().x;
        laneZ = tree:getPosition().z;
    end
    local waitDistance = config.treeContactDistance + config.treeRamDistance;

    local speed = TRexChaseState.speed * config.trexDropBackFactor;
    if (distanceToTree <= waitDistance) then
        speed = 0;
        blendAnimation(AnimationBlender.ANIM_IDLE_1, true, 0.3);
        animationBlender:setAnimationSpeed(1.0);
    elseif (distanceToTree <= config.treeSlowDistance) then
        speed = config.treePushSpeed;
        blendAnimation(AnimationBlender.ANIM_WALK_NORTH, true, 0.3);
        animationBlender:setAnimationSpeed(1.0);
    else
        updateSteps(dt);
    end

    local velocity = physicsComponent:getVelocity();
    physicsComponent:setVelocity(Vector3(-speed, velocity.y, velocityZTowards(laneZ, config.trexLaneMaxSpeed)));
    faceDirection(-1, 0);
    breakPassedObjects();

    -- The herd now runs on and on (HerdParasaurolophus.lua spawns it again), so the T-Rex no longer waits for it. At the
    -- tree it waits for Lax: hidden for treeHiddenTime, it throws the tree over him (the herd jumps over the shelter meanwhile). Not hidden
    -- for treeWaitMax, the herd turns into his lane and runs him over (TRexChaseState.overrun).
    local atTree = distanceToTree <= waitDistance;
    if (true == atTree and true == TRexChaseState.playerHidden) then
        treeHiddenTimer = treeHiddenTimer + dt;
    else
        treeHiddenTimer = 0;
    end
    if (true == atTree and false == TRexChaseState.playerHidden) then
        treeWaitTimer = treeWaitTimer + dt;
        if (treeWaitTimer >= config.treeWaitMax and false == TRexChaseState.overrun) then
            TRexChaseState.overrun = true;
            log("[TRexChase] Lax did not hide, the herd runs him over");
        end
    end
    if (true == atTree and treeHiddenTimer >= config.treeHiddenTime) then
        -- The ram: it runs the last treeRamDistance at the tree with the ram clip, the tree falls when its head hits it.
        TRexChaseState.phase = "Tree";
        phaseTimer = 0;
        treeRamming = true;
        treeHit = false;
        blendAnimation(AnimationBlender.ANIM_ATTACK_1, false, 0.15);
        animationBlender:setAnimationSpeed(1.0);
        playSound(trex, "Call");
    elseif (nil ~= treePhysics and getTreeAngle() > 3) then
        -- Something else pushed the tree over: it falls at once.
        TRexChaseState.phase = "Tree";
        phaseTimer = 0;
        treeRamming = false;
        treeHit = true;
        treeOmega = config.treeStartOmega;
        physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
        blendAnimation(AnimationBlender.ANIM_IDLE_1, true, 0.3);
    end
end

-- Standing still (or ducked) beside the herd made Lax safe for good: the T-Rex bite misses a ducked Lax. Stands he stallTime s (slower than
-- stallSpeed on x), the herd turns into his lane and runs him over (TRexChaseState.stall, HerdParasaurolophus.lua), even when he hides
-- under a log pile. Runs he again for stallReleaseTime s, the herd goes back into its own lanes. Not while the T-Rex falls back to the
-- tree: there hiding is the plan (treeWaitMax handles it).
local function updateStall(dt)
    if (true == dropBack) then
        stallTimer = 0;
        stallMoveTimer = 0;
        TRexChaseState.stall = false;
        do return end;
    end
    if (math.abs(playerPhysics:getVelocity().x) < config.stallSpeed) then
        stallTimer = stallTimer + dt;
        stallMoveTimer = 0;
        if (false == TRexChaseState.stall and stallTimer >= config.stallTime) then
            TRexChaseState.stall = true;
            log("[TRexChase] Lax stands still, the herd runs into his lane");
        end
    else
        stallTimer = 0;
        stallMoveTimer = stallMoveTimer + dt;
        if (true == TRexChaseState.stall and stallMoveTimer >= config.stallReleaseTime) then
            TRexChaseState.stall = false;
            log("[TRexChase] Lax runs again, the herd goes back into its lanes");
        end
    end
end

local function updateChase(dt)
    updateStall(dt);
    local playerPosition = player:getPosition();
    -- Only between two bites it falls back.
    if (false == dropBack and "Pace" == biteState and playerPosition.x < config.biteEndX) then
        dropBack = true;
        TRexChaseState.dropBack = true;
        treeHiddenTimer = 0;
        treeWaitTimer = 0;
        blendRun();
        log("[TRexChase] Lax is near the hiding place, the T-Rex falls back to the tree");
    end
    if (true == dropBack) then
        updateDropBack(dt);
        do return end;
    end

    local chaseSpeed = TRexChaseState.speed;
    local maxSpeed = chaseSpeed * config.trexCatchUpFactor;
    local paceX = playerPosition.x + config.trexPaceOffsetX;
    local playerVelocityX = playerPhysics:getVelocity().x;
    local velocity = physicsComponent:getVelocity();
    biteTimer = biteTimer - dt;

    -- Ducked too long: it eats him. Warning (roar), lunge into his lane, then he is gone. Only between two bites.
    if (true == isPlayerDucked() and true ~= TRexChaseState.playerDead) then
        eatTimer = eatTimer + dt;
    else
        eatTimer = 0;
    end
    if (eatTimer >= config.eatTime and ("Pace" == biteState or "Recover" == biteState)) then
        biteState = "EatWarn";
        biteTimer = config.eatWarnTime;
        biteX = playerPosition.x;
        playSound(trex, "Call");
        blendAnimation(AnimationBlender.ANIM_ROAR, false, 0.2);
        animationBlender:setAnimationSpeed(1.0);
        log("[TRexChase] Lax ducked too long, the T-Rex eats him");
    end

    if ("EatWarn" == biteState) then
        biteX = playerPosition.x;
        physicsComponent:setVelocity(Vector3(velocityXFollow(biteX, 0, maxSpeed), velocity.y, velocityZTowards(config.trexLaneZ, config.trexLaneMaxSpeed)));
        faceDirection(0, 1);
        if (biteTimer <= 0) then
            biteState = "EatLunge";
            biteTimer = config.biteLungeTime;
            blendAnimation(AnimationBlender.ANIM_ATTACK_3, false, 0.1);
            animationBlender:setAnimationSpeed(1.0);
        end
    elseif ("EatLunge" == biteState) then
        -- Into his lane like the bite, but it follows him to the end: he can not dodge it anymore.
        biteX = playerPosition.x;
        local targetZ = playerPosition.z - config.biteHeadOffsetZ;
        local timeLeft = math.max(biteTimer, 0.05);
        local velocityZ = clamp((targetZ - trex:getPosition().z) / timeLeft, -config.biteLungeMaxSpeed, config.biteLungeMaxSpeed);
        physicsComponent:setVelocity(Vector3(velocityXFollow(biteX, playerVelocityX, maxSpeed), velocity.y, velocityZ));
        faceDirection(0, 1);
        if (biteTimer <= 0) then
            physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
            if (nil ~= killPlayerSwallowed and true == killPlayerSwallowed()) then
                TRexChaseState.playerDead = true;
                biteState = "Ate";
                shake(config.crashShake);
                -- Lax's own recording (SimpleSoundComponent "Eat"), without it the call.
                if (nil ~= trex:getSimpleSoundComponentFromName("Eat")) then
                    playSound(trex, "Eat");
                else
                    playSound(trex, "Call");
                end
                blendAnimation(AnimationBlender.ANIM_ROAR, false, 0.2);
            else
                -- He could not be eaten now (e.g. the lucky star): back to its lane, the next try comes soon.
                biteState = "Recover";
                biteTimer = config.biteRecoverTime;
                eatTimer = config.eatTime - config.eatRetryTime;
            end
        end
    elseif ("Ate" == biteState) then
        -- Full. It stays where it ate him until the scene starts again at the save point.
        physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
        faceDirection(0, 1);
    elseif ("Pace" == biteState) then
        local velocityX = velocityXFollow(paceX, playerVelocityX, maxSpeed);
        physicsComponent:setVelocity(Vector3(velocityX, velocity.y, velocityZTowards(config.trexLaneZ, config.trexLaneMaxSpeed)));
        faceRun(velocityX);
        blendLocomotion(velocityX);
        updateSteps(dt);
        if (biteTimer <= 0 and math.abs(trex:getPosition().x - paceX) <= config.biteStartRange and false == TRexChaseState.playerHidden) then
            -- The warning: it roars and turns to Lax. Running on dodges nothing (the bite x follows him), turning back or stopping does.
            biteState = "Warn";
            biteTimer = config.biteWarnTime;
            biteDirX = 0;
            if (math.abs(playerVelocityX) > 1.0) then
                biteDirX = playerVelocityX > 0 and 1 or -1;
            end
            biteX = playerPosition.x;
            updateBiteX(config.biteWarnTime + config.biteLungeTime);
            biteHit = false;
            playSound(trex, "Call");
            blendAnimation(AnimationBlender.ANIM_ROAR, false, 0.2);
            animationBlender:setAnimationSpeed(1.0);
        end
    elseif ("Warn" == biteState) then
        local biteVelocityX = updateBiteX(math.max(biteTimer, 0) + config.biteLungeTime);
        physicsComponent:setVelocity(Vector3(velocityXFollow(biteX, biteVelocityX, maxSpeed), velocity.y, velocityZTowards(config.trexLaneZ, config.trexLaneMaxSpeed)));
        faceDirection(0, 1);
        if (biteTimer <= 0) then
            biteState = "Lunge";
            biteTimer = config.biteLungeTime;
            blendAnimation(AnimationBlender.ANIM_ATTACK_2, false, 0.1);
            animationBlender:setAnimationSpeed(1.0);
        end
    elseif ("Lunge" == biteState) then
        -- Into the lane of Lax: its middle stays biteHeadOffsetZ behind his lane, the head reaches in.
        local targetZ = playerPosition.z - config.biteHeadOffsetZ;
        local timeLeft = math.max(biteTimer, 0.05);
        local velocityZ = clamp((targetZ - trex:getPosition().z) / timeLeft, -config.biteLungeMaxSpeed, config.biteLungeMaxSpeed);
        local biteVelocityX = updateBiteX(math.max(biteTimer, 0));
        physicsComponent:setVelocity(Vector3(velocityXFollow(biteX, biteVelocityX, maxSpeed), velocity.y, velocityZ));
        faceDirection(0, 1);
        if (biteTimer <= 0) then
            biteState = "Bite";
            biteTimer = config.biteActiveTime;
        end
    elseif ("Bite" == biteState) then
        physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
        faceDirection(0, 1);
        if (false == biteHit and true == canBitePlayer()) then
            biteHit = true;
            strikePlayer(trex, getEnemyProfile(trex:getTagName()));
        end
        if (biteTimer <= 0) then
            biteState = "Recover";
            biteTimer = config.biteRecoverTime;
        end
    elseif ("Recover" == biteState) then
        local velocityX = velocityXFollow(paceX, playerVelocityX, maxSpeed);
        physicsComponent:setVelocity(Vector3(velocityX, velocity.y, velocityZTowards(config.trexLaneZ, config.trexLaneMaxSpeed)));
        faceRun(velocityX);
        blendLocomotion(velocityX);
        if (biteTimer <= 0) then
            biteState = "Pace";
            biteTimer = nextBiteDelay();
        end
    end

    breakPassedObjects();
end

-- The tree falls like a pole about its foot (hinge pin z): towards -x, so the omega about +z is positive. Driven by velocity, never by
-- setOrientation (see physics-setposition-per-frame).
local function updateTree(dt)
    local velocity = physicsComponent:getVelocity();
    faceDirection(-1, 0);

    -- The ram: treeRamDistance in treeRamTime towards the tree, the hit when it reached the contact point (or the time is over).
    if (true == treeRamming) then
        phaseTimer = phaseTimer + dt;
        local distanceToTree = 0;
        if (nil ~= tree) then
            distanceToTree = trex:getPosition().x - tree:getPosition().x;
        end
        if (distanceToTree > config.treeContactDistance and phaseTimer < config.treeRamTime) then
            physicsComponent:setVelocity(Vector3(-config.treeRamDistance / config.treeRamTime, velocity.y, 0));
            do return end;
        end
        treeRamming = false;
        treeHit = true;
        treeOmega = config.treeStartOmega;
        phaseTimer = 0;
        physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
        shake(config.treeRamShake);
        playSound(tree, "Crash");
        blendAnimation(AnimationBlender.ANIM_IDLE_1, true, 0.4);
        do return end;
    end

    physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
    if (nil == treePhysics) then
        TRexChaseState.phase = "Roar";
        phaseTimer = 0;
        do return end;
    end

    local angle = getTreeAngle();
    phaseTimer = phaseTimer + dt;
    -- The tree did not fall (its collision was stuck in the ground at the foot). Should it still be blocked by something (a
    -- slope in front of it), it is down after treeFallTimeout seconds anyway, so the scene goes on.
    if (angle < config.treeFallAngle and phaseTimer < config.treeFallTimeout) then
        local gravity = math.abs(treePhysics:getGravity().y);
        treeOmega = treeOmega + (1.5 * gravity / config.treeLength) * math.sin(math.rad(angle)) * dt;
        treePhysics:setOmegaVelocity(Vector3(0, 0, treeOmega));
        do return end;
    end

    treePhysics:setOmegaVelocity(Vector3(0, 0, 0));
    log("[TRexChase] Tree down at " .. toString(angle) .. " degrees after " .. toString(phaseTimer) .. " s");
    playSound(tree, "Crash");
    shake(config.crashShake);
    if (nil ~= followCamera) then
        followCamera:startHitstop(config.crashHitstop);
    end
    TRexChaseState.phase = "Roar";
    phaseTimer = 0;
    blendAnimation(AnimationBlender.ANIM_ROAR, true, 0.3);
    playSound(trex, "Call");
end

local function updateRoar(dt)
    local velocity = physicsComponent:getVelocity();
    physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
    faceDirection(-1, 0);
    phaseTimer = phaseTimer + dt;
    if (phaseTimer < config.roarTime) then
        do return end;
    end
    -- Off the plane of the level, it runs away behind the trees.
    if (false == axisReleased) then
        physicsComponent:releaseConstraintAxis();
        axisReleased = true;
    end
    TRexChaseState.phase = "Leave";
    phaseTimer = 0;
    blendAnimation(AnimationBlender.ANIM_ACTION_1, true, 0.3);
end

-- The run turns from -x (where it came) to -z (into the forest) in turnTime.
local function updateLeave(dt)
    -- The turn was hard. It ran its quarter circle at full speed and started towards -x, into the fallen tree and the
    -- shelter. Now it turns on the spot towards -z (away from the camera, Turn clip), and only then speeds up (leaveSpeed after turnTime).
    local wasTurning = phaseTimer < config.turnTime;
    phaseTimer = phaseTimer + dt;
    local turn = math.min(phaseTimer / config.turnTime, 1.0);
    if (true == wasTurning and turn >= 1.0) then
        blendAnimation(AnimationBlender.ANIM_RUN, true, 0.3);
    end
    local speed = config.leaveSpeed * turn * turn;
    local velocity = physicsComponent:getVelocity();
    physicsComponent:setVelocity(Vector3(0, velocity.y, -speed));
    faceDirection(0, -1);
    if (turn >= 1.0) then
        updateSteps(dt);
    end

    if (trex:getPosition().z < config.leaveZ) then
        retire(trex);
        TRexChaseState.phase = "Gone";
        log("[TRexChase] T-Rex gone");
    end
end

-- T-Rex away and the herd past: Lax shakes and says it, then the flag.
local function updateGone(dt)
    if (true == TRexChaseState.playerDead) then
        do return end;
    end
    if (false == reliefStarted) then
        -- Only the animals near Lax count (TRexChaseState.herdX: x of every animal that still runs in its lane, the ones turning off into the
        -- forest are not in it): none within reliefClearDistance m, he shakes and speaks.
        local playerX = player:getPosition().x;
        for key, herdX in pairs(TRexChaseState.herdX) do
            if (math.abs(herdX - playerX) < config.reliefClearDistance) then
                do return end;
            end
        end
        reliefStarted = true;
        shiverTimer = config.shiverTime;
        shiverFlipTimer = 0;
        playerController:lockMovement("TRexChase", true);
        sayLines(config.reliefLines);
        do return end;
    end

    if (shiverTimer > 0) then
        shiverTimer = shiverTimer - dt;
        shiverFlipTimer = shiverFlipTimer - dt;
        if (shiverFlipTimer <= 0) then
            shiverFlipTimer = 1.0 / config.shiverFrequency;
            shiverSign = -shiverSign;
        end
        local velocity = playerPhysics:getVelocity();
        playerPhysics:setVelocity(Vector3(shiverSign * config.shiverSpeed, velocity.y, 0));
        if (shiverTimer <= 0) then
            local stillVelocity = playerPhysics:getVelocity();
            playerPhysics:setVelocity(Vector3(0, stillVelocity.y, 0));
            playerController:lockMovement("TRexChase", false);
            setWorldFlag(config.doneFlag);
            unlockItems();
            setChaseMusic(false);
            releaseLevelMusic(config.levelMusicFadeInTime);
            TRexChaseState.phase = "Done";
            log("[TRexChase] Survived, flag " .. config.doneFlag .. " set");
        end
    end
end

---------------------------------------------------------------------------------------------------
-- Lifecycle
---------------------------------------------------------------------------------------------------

TRexChase["onPlayerDead"] = function(eventData)
    TRexChaseState.playerDead = true;
end

TRexChase["connect"] = function(gameObject)
    config = TREX_CHASE;
    trex = AppStateManager:getGameObjectController():castGameObject(gameObject);
    trexId = trex:getId();
    physicsComponent = trex:getPhysicsActiveComponent();
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    playerController = player:getPlayerControllerJumpNRunComponent();
    playerPhysics = playerController:getPhysicsComponent();
    playerBlender = playerController:getAnimationBlender();
    followCamera = player:getCameraBehaviorFollow2DComponent();
    tree = AppStateManager:getGameObjectController():getGameObjectFromName(config.treeName);
    treePhysics = nil;
    if (nil ~= tree) then
        treePhysics = tree:getPhysicsActiveComponent();
    end

    TRexChaseState.phase = "Idle";
    TRexChaseState.speed = 0;
    TRexChaseState.playerHidden = false;
    TRexChaseState.herdAlive = 0;
    TRexChaseState.playerDead = false;
    TRexChaseState.overrun = false;
    TRexChaseState.dropBack = false;
    TRexChaseState.stall = false;
    TRexChaseState.wrongWay = false;
    TRexChaseState.herdX = {};

    farStepTimer = config.farStepInterval;
    stepTimer = 0;
    stepCount = 0;
    phaseTimer = 0;
    treeOmega = 0;
    shiverTimer = 0;
    shiverSign = 1;
    reliefStarted = false;
    musicStarted = false;
    holdLevelMusic = false;
    levelMusicFadeTimer = 0;
    biteState = "Pace";
    biteTimer = 0;
    biteX = 0;
    biteHit = false;
    dropBack = false;
    treeHiddenTimer = 0;
    treeWaitTimer = 0;
    faceSignX = -1;
    axisReleased = false;
    currentLoopAnimationId = nil;
    treeRamming = false;
    treeHit = false;
    stallTimer = 0;
    stallMoveTimer = 0;
    eatTimer = 0;
    trexDust = trex:getParticleFxComponentFromName("Dust");
    trexDustOn = false;
    if (nil ~= trexDust) then
        trexDust:setActivated(false);
    end
    dustCloud = AppStateManager:getGameObjectController():getGameObjectFromName(config.dustCloudName);
    dustCloudComponent = nil;
    dustCloudOn = false;
    dustHerdTime = 0;
    dustCloudX = nil;
    if (nil ~= dustCloud) then
        dustCloudComponent = dustCloud:getFogCloudComponent();
        if (nil ~= dustCloudComponent) then
            dustCloudComponent:setDensity(0);
        end
    end
    obstacleIds = {};
    breakableIds = {};
    brokenIds = {};
    collectIds("Obstacle", obstacleIds);
    for i = 1, #config.breakableTagNames do
        collectIds(config.breakableTagNames[i], breakableIds);
    end

    registerAnimations();
    blendAnimation(AnimationBlender.ANIM_IDLE_1, true, 0.1);

    if (true == isWorldFlagSet(config.doneFlag)) then
        -- Survived before: the scene never comes again.
        TRexChaseState.phase = "Done";
        retire(trex);
        retireHerd();
        do return end;
    end

    trex:setVisible(false);
    setHerdVisible(false);
    -- No level music until the stampede is survived.
    holdLevelMusic = true;

    playerDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.PlayerDeadEvent, TRexChase["onPlayerDead"]);
end

TRexChase["disconnect"] = function()
    if (nil ~= playerDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(playerDeadListenerId);
        playerDeadListenerId = nil;
    end
    -- The editor stops the simulation in the middle of the shiver: the player must not stay locked.
    if (true == reliefStarted and shiverTimer > 0 and nil ~= playerController) then
        playerController:lockMovement("TRexChase", false);
    end
    unlockItems();
    setChaseMusic(false);
    -- Left the scene (or the editor stops): the level music must not stay off, the next scene may go on with the same piece.
    releaseLevelMusic(0.5);
    TRexChaseState.phase = "Done";
    if (nil ~= trexDust and true == trexDustOn) then
        trexDust:setActivated(false);
    end
    trexDust = nil;
    trexDustOn = false;
    if (nil ~= dustCloudComponent) then
        dustCloudComponent:setDensity(0);
    end
    dustCloud = nil;
    dustCloudComponent = nil;
    dustCloudOn = false;
    trex = nil;
    trexId = nil;
    physicsComponent = nil;
    animationBlender = nil;
    player = nil;
    playerController = nil;
    playerPhysics = nil;
    playerBlender = nil;
    followCamera = nil;
    tree = nil;
    treePhysics = nil;
    obstacleIds = {};
    breakableIds = {};
    brokenIds = {};
end

TRexChase["update"] = function(dt)
    if (nil == trex or nil == player) then
        do return end;
    end

    updateHoldLevelMusic(dt);

    local phase = TRexChaseState.phase;
    updateDust(phase, dt);
    if ("Done" == phase) then
        do return end;
    end

    TRexChaseState.playerHidden = isPlayerHidden();

    -- He ran past the hiding place to the left: the herd gets faster and runs him over (HerdParasaurolophus.lua), so he
    -- never reaches the left edge of the level.
    if ("Idle" ~= phase and false == TRexChaseState.overrun and false == TRexChaseState.playerHidden and player:getPosition().x < config.overrunX) then
        TRexChaseState.overrun = true;
        log("[TRexChase] Lax ran past the hiding place, the herd runs him over");
    end

    -- He ran on to the right against the herd instead of back to the hiding place: the herd runs him down at once and its hit is deadly
    -- (HerdParasaurolophus.lua), so he never reaches the elder with the T-Rex still behind him.
    if ("Chase" == phase and true ~= TRexChaseState.wrongWay and player:getPosition().x > config.triggerX + config.wrongWayDistance) then
        TRexChaseState.wrongWay = true;
        log("[TRexChase] Lax runs the wrong way (to the right), the herd runs him down");
    end

    if ("Idle" == phase) then
        -- Standing hidden behind the hill, it holds still.
        local velocity = physicsComponent:getVelocity();
        physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
        farStepTimer = farStepTimer - dt;
        if (farStepTimer <= 0) then
            farStepTimer = config.farStepInterval;
            playSound(trex, "StepsFar");
            shake(config.farStepShake);
        end
        -- The music begins well before the herd comes, only once per visit.
        if (false == musicStarted and player:getPosition().x >= config.musicStartX) then
            setChaseMusic(true);
        end
        if (player:getPosition().x >= config.triggerX) then
            startChase();
        end
    elseif ("Chase" == phase) then
        updateChase(dt);
    elseif ("Tree" == phase) then
        updateTree(dt);
    elseif ("Roar" == phase) then
        updateRoar(dt);
    elseif ("Leave" == phase) then
        updateLeave(dt);
    elseif ("Gone" == phase) then
        updateGone(dt);
    end
end
