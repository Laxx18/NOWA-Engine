module("HerdParasaurolophus", package.seeall);
-- Scene: Level42

require("init");

---------------------------------------------------------------------------------------------------
-- HerdParasaurolophus: one animal of the herd of the stampede in Level42 (Lax 2026-12-21). TRexChase.lua on the T-Rex directs the scene,
-- the values are in TREX_CHASE (init.lua). This script only moves its own animal:
--   - waits hidden until TRexChaseState.phase leaves "Idle", then runs to -x with the speed of the chase (+- TREX_CHASE.speedJitter)
--   - jumps over every game object with the TagName Obstacle in its lane: a ray in front finds it, rays from above measure its top and
--     width, the jump speed is chosen so the top is cleared by jumpMargin and the highest point is above its middle. So the herd jumps high
--     enough over every pile Lax builds, also over higher ones later. (The herd does not collide with Obstacles at all, category pair
--     Herd/Obstacle, so a jump that is a bit short never gets it stuck.)
--   - hurts Lax in its lane (|z| <= herdReachZ) on contact, unless he hides (TRexChaseState.playerHidden)
--   - calls (dino2.wav) now and then, the animal TREX_CHASE.herdSoundName plays the herd sound (herdMoving.wav, loop)
--   - breaks what it passes (TREX_CHASE.breakableTagNames with a PhysicsCrumbleComponent, e.g. the posts)
--   - Lax 2026-12-22: runs a bit slower than Lax (TREX_CHASE.herdSpeedFactor), its yaw is held every frame (the slope turned it like the
--     T-Rex before), and left of herdExitX (before the ice slide) or far behind Lax (despawnBehind) it turns off into the forest (-z) and
--     is hidden behind herdLeaveZ, then it counts TRexChaseState.herdAlive down
--
-- Needs: PhysicsActiveComponent (Category Herd, TagName Parasaurolophus, ConstraintAxis 0 0 1, ConstraintDirection 0 1 0),
-- AnimationComponentV2, SimpleSoundComponent "Call" (dino2.wav) and on the one animal "Herd" (herdMoving.wav, Loop).
---------------------------------------------------------------------------------------------------

local animal = nil;
local animalId = nil;
local physicsComponent = nil;
local animationBlender = nil;
local player = nil;
local config = nil;
local profile = nil;

local started = false;
local alive = true;
local speedFactor = 1.0;
local hasHerdSound = false;
local callTimer = 0;

-- Jump: the obstacle found in front (its middle x, top y), and the flight.
local scanTimer = 0;
local targetMiddleX = nil;
local targetTopY = nil;
local jumping = false;
local jumpTimer = 0;
local landTimer = 0;

local breakableIds = {};
local brokenIds = {};

-- Off into the forest: the time since the turn started.
local leaving = false;
local leaveTimer = 0;

HerdParasaurolophus = {}

local function setSound(name, active)
    local sound = animal:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

local function blendAnimation(animationId, loop, blendTime)
    if (nil == animationBlender or false == animationBlender:hasAnimation(animationId)) then
        do return end;
    end
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.2, loop);
end

local function registerClip(available, animationId, candidates)
    for i = 1, #candidates do
        if (true == available[candidates[i]]) then
            animationBlender:registerAnimation(animationId, candidates[i]);
            do return end;
        end
    end
    log("[HerdParasaurolophus] No clip for " .. candidates[1]);
end

-- The clips of Parasaurolophus.mesh: Attack_1/2/3, Damage_Heavy/Light, Die, Fall, Get_Up, Idle, Idle_2, Idle_3, Jump_Up, Land, Roar, Run,
-- Run_Turn_Left/Right, Turn_Left/Right, Walk, Walk_Turn_Left/Right.
local function registerAnimations()
    animationBlender = animal:getAnimationComponentV2():getAnimationBlender();
    local available = {};
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end
    registerClip(available, AnimationBlender.ANIM_IDLE_1, { "Idle" });
    registerClip(available, AnimationBlender.ANIM_RUN, { "Run_InPlace", "Run" });
    registerClip(available, AnimationBlender.ANIM_JUMP_START, { "Jump_Up" });
    registerClip(available, AnimationBlender.ANIM_JUMP_END, { "Land" });
end

local function randomRange(minimum, maximum)
    return minimum + math.random() * (maximum - minimum);
end

-- Turned towards the direction (x, z) around the up axis, from the 'Default Direction' of the animal (like TRexChase.lua). A force, it lets
-- go when aligned.
local function faceDirection(directionX, directionZ)
    local defaultDirection = animal:getDefaultDirection();
    local yaw = math.atan2(directionX, directionZ) - math.atan2(defaultDirection.x, defaultDirection.z);
    physicsComponent:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), config.herdTurnStrength);
end

-- Hidden and out of the world, one animal less in the herd.
local function retire()
    alive = false;
    if (nil ~= TRexChaseState.herdX) then
        TRexChaseState.herdX[animalId] = nil;
    end
    if (true == hasHerdSound) then
        setSound("Herd", false);
    end
    animal:setVisible(false);
    physicsComponent:setVelocity(Vector3(0, 0, 0));
    physicsComponent:setActivated(false);
    TRexChaseState.herdAlive = (TRexChaseState.herdAlive or 1) - 1;
end

-- A ray of its own physics between two points, only against 'categories'. Returns the hit game object and the distance from 'from'.
local function castRay(from, to, categories)
    local contactData = physicsComponent:getContactOnLine(from, to, categories);
    return contactData:getHitGameObject(), contactData:getHeight();
end

-- Looks for an Obstacle in front of it in its lane. Found: its middle (x) and its top (y) for the jump.
local function scanForObstacle(position)
    targetMiddleX = nil;
    targetTopY = nil;

    local rayY = position.y + config.jumpRayHeight;
    local hitGameObject, distance = castRay(Vector3(position.x, rayY, position.z), Vector3(position.x - config.lookAhead, rayY, position.z), "Obstacle");
    if (nil == hitGameObject or "Obstacle" ~= hitGameObject:getTagName()) then
        do return end;
    end

    -- From the front edge on to the left: rays from above, every half meter, until nothing is hit anymore (the back edge).
    local frontX = position.x - distance;
    local rayTop = position.y + 15.0;
    local topY = nil;
    local width = 0;
    for step = 1, 16 do
        local sampleX = frontX - (step - 0.5) * 0.5;
        local hitAbove, height = castRay(Vector3(sampleX, rayTop, position.z), Vector3(sampleX, position.y - 3.0, position.z), "Obstacle");
        if (nil == hitAbove) then
            break;
        end
        local y = rayTop - height;
        if (nil == topY or y > topY) then
            topY = y;
        end
        width = step * 0.5;
    end
    if (nil == topY) then
        do return end;
    end
    targetMiddleX = frontX - width * 0.5;
    targetTopY = topY;
end

-- The jump: high enough for the top plus the margin, off so early that the highest point is above the middle of the obstacle.
local function updateJump(position, speed, dt)
    if (true == jumping) then
        jumpTimer = jumpTimer + dt;
        local velocity = physicsComponent:getVelocity();
        if (jumpTimer > 0.25 and velocity.y <= 0.5) then
            local below = castRay(Vector3(position.x, position.y + 0.5, position.z), Vector3(position.x, position.y - 0.6, position.z), "Platform+Default");
            if (nil ~= below) then
                jumping = false;
                landTimer = 0.25;
                blendAnimation(AnimationBlender.ANIM_JUMP_END, false, 0.1);
            end
        end
        do return end;
    end

    if (landTimer > 0) then
        landTimer = landTimer - dt;
        if (landTimer <= 0) then
            blendAnimation(AnimationBlender.ANIM_RUN, true, 0.2);
        end
    end

    scanTimer = scanTimer - dt;
    if (scanTimer <= 0) then
        scanTimer = 0.1;
        scanForObstacle(position);
    end
    if (nil == targetMiddleX) then
        do return end;
    end

    local gravity = math.abs(physicsComponent:getGravity().y);
    local rise = targetTopY + config.jumpMargin - position.y;
    if (rise < 0.3) then
        rise = 0.3;
    end
    local jumpSpeed = math.sqrt(2 * gravity * rise);
    if (jumpSpeed > config.maxJumpSpeed) then
        jumpSpeed = config.maxJumpSpeed;
    end
    local timeUp = jumpSpeed / gravity;
    if (position.x - targetMiddleX <= speed * timeUp) then
        jumping = true;
        jumpTimer = 0;
        targetMiddleX = nil;
        physicsComponent:setVelocity(Vector3(-speed, jumpSpeed, 0));
        blendAnimation(AnimationBlender.ANIM_JUMP_START, false, 0.1);
    end
end

-- Hurts Lax as a scripted blow (BossStrikeEvent), see TRexChase.lua.
local function updateHit(position)
    if (true == TRexChaseState.playerHidden or true == TRexChaseState.playerDead) then
        do return end;
    end
    local delta = player:getPosition() - position;
    if (math.abs(delta.x) <= config.herdReachX and delta.y >= -1.0 and delta.y <= config.herdReachY and math.abs(delta.z) <= config.herdReachZ) then
        local eventData = {};
        eventData["enemyId"] = animalId;
        eventData["sourcePosition"] = position;
        eventData["strengthFactor"] = 1.0;
        eventData["knockbackHorizontal"] = profile.playerKnockbackHorizontal;
        eventData["knockbackUp"] = profile.playerKnockbackUp;
        eventData["onlyGrounded"] = false;
        AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
    end
end

local function updateBreak(position)
    local controller = AppStateManager:getGameObjectController();
    for i = 1, #breakableIds do
        local id = breakableIds[i];
        if (true ~= brokenIds[id]) then
            local gameObject = controller:getGameObjectFromId(id);
            if (nil ~= gameObject) then
                local delta = gameObject:getPosition() - position;
                if (math.abs(delta.x) <= config.breakReachX and math.abs(delta.z) <= config.breakReachZ) then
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

local function start()
    started = true;
    TRexChaseState.herdX = TRexChaseState.herdX or {};
    blendAnimation(AnimationBlender.ANIM_RUN, true, 0.2);
    animationBlender:setAnimationSpeed(config.herdAnimationSpeed);
    callTimer = randomRange(config.callFirstMin, config.callFirstMax);
    if (true == hasHerdSound) then
        setSound("Herd", true);
    end

    breakableIds = {};
    brokenIds = {};
    local controller = AppStateManager:getGameObjectController();
    for i = 1, #config.breakableTagNames do
        local gameObjects = controller:getGameObjectsFromTagName(config.breakableTagNames[i]);
        -- Attention: the table from C++ starts at index 0, pairs() does not care.
        for key, object in pairs(gameObjects) do
            local gameObject = controller:castGameObject(object);
            if (nil ~= gameObject:getPhysicsCrumbleComponent()) then
                breakableIds[#breakableIds + 1] = gameObject:getId();
            end
        end
    end
end

HerdParasaurolophus["connect"] = function(gameObject)
    config = TREX_CHASE;
    animal = AppStateManager:getGameObjectController():castGameObject(gameObject);
    animalId = animal:getId();
    physicsComponent = animal:getPhysicsActiveComponent();
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    profile = getEnemyProfile(animal:getTagName());

    started = false;
    alive = true;
    speedFactor = 1.0 + randomRange(-config.speedJitter, config.speedJitter);
    hasHerdSound = (config.herdSoundName == animal:getName());
    callTimer = 0;
    scanTimer = 0;
    targetMiddleX = nil;
    targetTopY = nil;
    jumping = false;
    jumpTimer = 0;
    landTimer = 0;
    leaving = false;
    leaveTimer = 0;

    registerAnimations();
    blendAnimation(AnimationBlender.ANIM_IDLE_1, true, 0.1);
end

HerdParasaurolophus["disconnect"] = function()
    if (nil ~= animalId and nil ~= TRexChaseState.herdX) then
        TRexChaseState.herdX[animalId] = nil;
    end
    if (nil ~= animal and true == hasHerdSound) then
        setSound("Herd", false);
    end
    animal = nil;
    animalId = nil;
    physicsComponent = nil;
    animationBlender = nil;
    player = nil;
    profile = nil;
    breakableIds = {};
    brokenIds = {};
end

HerdParasaurolophus["update"] = function(dt)
    if (nil == animal or nil == player or false == alive) then
        do return end;
    end

    local phase = TRexChaseState.phase;
    if (false == started) then
        -- Before the trigger (or when the scene was survived before, then TRexChase.lua has retired it already): it holds still.
        if ("Done" == phase) then
            do return end;
        end
        if (nil == phase or "Idle" == phase) then
            local velocity = physicsComponent:getVelocity();
            physicsComponent:setVelocity(Vector3(0, velocity.y, 0));
            do return end;
        end
        start();
    end

    local position = physicsComponent:getPosition();
    local playerX = player:getPosition().x;
    -- Lax ran past the hiding place (TRexChaseState.overrun, TRexChase.lua): faster.
    local overrun = (true == TRexChaseState.overrun);
    local speed = (TRexChaseState.speed or 0) * config.herdSpeedFactor * speedFactor;
    if (true == overrun) then
        speed = speed * config.overrunSpeedFactor;
    end
    local velocity = physicsComponent:getVelocity();

    -- Lax 2026-12-22: before the ice slide (herdExitX) or far behind Lax it turns off into the forest (-z) in herdTurnTime and is gone
    -- behind herdLeaveZ.
    if (false == leaving and (position.x < config.herdExitX or position.x < playerX - config.despawnBehind)) then
        leaving = true;
        leaveTimer = 0;
        jumping = false;
        TRexChaseState.herdX[animalId] = nil;
        physicsComponent:releaseConstraintAxis();
        blendAnimation(AnimationBlender.ANIM_RUN, true, 0.2);
    end
    if (true == leaving) then
        leaveTimer = leaveTimer + dt;
        local turn = math.min(leaveTimer / config.herdTurnTime, 1.0);
        local angle = turn * math.pi * 0.5;
        local directionX = -math.cos(angle);
        local directionZ = -math.sin(angle);
        physicsComponent:setVelocity(Vector3(directionX * speed, velocity.y, directionZ * speed));
        faceDirection(directionX, directionZ);
        updateHit(position);
        if (position.z < config.herdLeaveZ or leaveTimer > config.herdLeaveMaxTime) then
            retire();
        end
        do return end;
    end

    TRexChaseState.herdX[animalId] = position.x;
    physicsComponent:setVelocity(Vector3(-speed, velocity.y, 0));
    -- Lax 2026-12-22: nothing held its yaw, it turned on the slope like the T-Rex did.
    faceDirection(-1, 0);

    updateJump(position, speed, dt);
    updateHit(position);
    updateBreak(position);

    callTimer = callTimer - dt;
    if (callTimer <= 0) then
        callTimer = randomRange(config.callMin, config.callMax);
        playSound("Call");
    end
end
