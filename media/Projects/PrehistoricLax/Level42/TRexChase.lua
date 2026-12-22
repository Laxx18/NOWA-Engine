module("TRexChase", package.seeall);
-- Scene: Level42

require("init");

---------------------------------------------------------------------------------------------------
-- TRexChase: the stampede of Level42 (Lax 2026-12-21). On the T-Rex (TREX_CHASE.trexName), it directs the whole scene. The values and the
-- flow are described at TREX_CHASE in init.lua. Every animal of the herd moves itself (HerdParasaurolophus.lua), both share TRexChaseState:
--   phase          "Idle" (waits for the trigger), "Chase", "Tree" (pushes the tree over), "Roar", "Leave", "Gone" (T-Rex away),
--                  "Done" (over, or already survived before: nothing happens)
--   speed          m/s of the chase (max speed of Lax * TREX_CHASE.speedFactor)
--   playerHidden   true while Lax hides ducked at an Obstacle, then nothing hurts him
--   herdAlive      how many animals still run (HerdParasaurolophus.lua counts itself down)
--   playerDead     Lax died: no relief, no flag, the next visit plays it again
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

local function blendAnimation(animationId, loop, blendTime)
    if (nil == animationBlender or false == animationBlender:hasAnimation(animationId)) then
        do return end;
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
    registerClip(available, AnimationBlender.ANIM_ATTACK_1, { "Stomp" });
    registerClip(available, AnimationBlender.ANIM_ACTION_1, { "Run_Turn_Left", "Turn_Left" });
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

-- Lax hides: ducked (the duck pose, or the sneak clip of the crouched walk) and an Obstacle right above him, or its middle very close.
local function isPlayerHidden()
    if (nil == playerBlender) then
        return false;
    end
    if (false == playerBlender:isAnimationActive(AnimationBlender.ANIM_DUCK) and false == playerBlender:isAnimationActive(AnimationBlender.ANIM_SNEAK)) then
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
                    -- Lax 2026-12-22: PhysicsCrumbleComponent (Voronoi pieces) instead of the old MeshSplitter of PhysicsActiveDestructableComponent.
                    local crumble = gameObject:getPhysicsCrumbleComponent();
                    if (nil ~= crumble and false == crumble:isCrumbled()) then
                        crumble:hitFrom(crumble:getRemainingEnergy() + 1, Vector3(-config.breakImpulse, config.breakImpulse * 0.5, 0));
                    end
                end
            end
        end
    end
end

-- The steps of the running T-Rex: shake by the distance to Lax, the sound every second step.
local function updateSteps(dt)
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

---------------------------------------------------------------------------------------------------
-- Phases
---------------------------------------------------------------------------------------------------

local function startChase()
    TRexChaseState.phase = "Chase";
    TRexChaseState.speed = playerPhysics:getMaxSpeed() * config.speedFactor;
    TRexChaseState.herdAlive = setHerdVisible(true);
    trex:setVisible(true);
    sayLines(config.sightLines);
    -- No lucky star and no bomb in this scene (Lax 2026-12-22).
    lockItems(config.itemLockLines);
    if (nil ~= cancelLuckyStar) then
        cancelLuckyStar();
    end
    playSound(trex, "Call");
    blendAnimation(AnimationBlender.ANIM_RUN, true, 0.2);
    animationBlender:setAnimationSpeed(config.trexAnimationSpeed);
    stepTimer = 0;
    log("[TRexChase] Chase started with " .. toString(TRexChaseState.speed) .. " m/s, herd: " .. toString(TRexChaseState.herdAlive));
end

local function updateChase(dt)
    local position = trex:getPosition();
    local distanceToTree = 1000;
    if (nil ~= tree) then
        distanceToTree = position.x - tree:getPosition().x;
    end

    local speed = TRexChaseState.speed;
    if (distanceToTree <= config.treeSlowDistance) then
        speed = config.treePushSpeed;
        blendAnimation(AnimationBlender.ANIM_ATTACK_1, true, 0.3);
        animationBlender:setAnimationSpeed(1.0);
    else
        updateSteps(dt);
    end

    local velocity = physicsComponent:getVelocity();
    physicsComponent:setVelocity(Vector3(-speed, velocity.y, 0));
    -- Lax 2026-12-22: nothing held its yaw, the contacts on the slope turned it slowly to the right until it ran backwards. Every frame,
    -- applyOmegaForceRotateTo lets go only when aligned.
    faceDirection(-1, 0);
    breakPassedObjects();

    -- Lax caught.
    if (false == TRexChaseState.playerHidden) then
        local delta = player:getPosition() - position;
        if (math.abs(delta.x) <= config.trexReachX and delta.y >= -1.0 and delta.y <= config.trexReachY and math.abs(delta.z) <= config.trexReachZ) then
            strikePlayer(trex, getEnemyProfile(trex:getTagName()));
        end
    end

    if (distanceToTree <= config.treeContactDistance or (nil ~= treePhysics and getTreeAngle() > 3)) then
        TRexChaseState.phase = "Tree";
        treeOmega = config.treeStartOmega;
        phaseTimer = 0;
        physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
    end
end

-- The tree falls like a pole about its foot (hinge pin z): towards -x, so the omega about +z is positive. Driven by velocity, never by
-- setOrientation (see physics-setposition-per-frame).
local function updateTree(dt)
    local velocity = physicsComponent:getVelocity();
    physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
    faceDirection(-1, 0);
    if (nil == treePhysics) then
        TRexChaseState.phase = "Roar";
        phaseTimer = 0;
        do return end;
    end

    local angle = getTreeAngle();
    if (angle < config.treeFallAngle) then
        local gravity = math.abs(treePhysics:getGravity().y);
        treeOmega = treeOmega + (1.5 * gravity / config.treeLength) * math.sin(math.rad(angle)) * dt;
        treePhysics:setOmegaVelocity(Vector3(0, 0, treeOmega));
        do return end;
    end

    treePhysics:setOmegaVelocity(Vector3(0, 0, 0));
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
    physicsComponent:releaseConstraintAxis();
    TRexChaseState.phase = "Leave";
    phaseTimer = 0;
    blendAnimation(AnimationBlender.ANIM_ACTION_1, true, 0.3);
end

-- The run turns from -x (where it came) to -z (into the forest) in turnTime.
local function updateLeave(dt)
    phaseTimer = phaseTimer + dt;
    local turn = phaseTimer / config.turnTime;
    if (turn > 1) then
        turn = 1;
        blendAnimation(AnimationBlender.ANIM_RUN, true, 0.3);
    end
    local angle = turn * math.pi * 0.5;
    local directionX = -math.cos(angle);
    local directionZ = -math.sin(angle);
    local velocity = physicsComponent:getVelocity();
    physicsComponent:setVelocity(Vector3(directionX * config.leaveSpeed, velocity.y, directionZ * config.leaveSpeed));
    faceDirection(directionX, directionZ);
    updateSteps(dt);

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
        if ((TRexChaseState.herdAlive or 0) > 0) then
            do return end;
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

    farStepTimer = config.farStepInterval;
    stepTimer = 0;
    stepCount = 0;
    phaseTimer = 0;
    treeOmega = 0;
    shiverTimer = 0;
    shiverSign = 1;
    reliefStarted = false;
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
    TRexChaseState.phase = "Done";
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

    local phase = TRexChaseState.phase;
    if ("Done" == phase) then
        do return end;
    end

    TRexChaseState.playerHidden = isPlayerHidden();

    -- Lax 2026-12-22: he ran past the hiding place to the left: the herd gets faster and runs him over (HerdParasaurolophus.lua), so he
    -- never reaches the left edge of the level.
    if ("Idle" ~= phase and false == TRexChaseState.overrun and false == TRexChaseState.playerHidden and player:getPosition().x < config.overrunX) then
        TRexChaseState.overrun = true;
        log("[TRexChase] Lax ran past the hiding place, the herd runs him over");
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
