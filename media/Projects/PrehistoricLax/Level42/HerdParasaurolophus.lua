module("HerdParasaurolophus", package.seeall);
-- Scene: Level42

require("init");

---------------------------------------------------------------------------------------------------
-- HerdParasaurolophus: one animal of the herd of the stampede in Level42. TRexChase.lua on the T-Rex directs the scene,
-- the values are in TREX_CHASE (init.lua). This script only moves its own animal:
--   - waits hidden until TRexChaseState.phase leaves "Idle", then runs to -x with the speed of the chase (+- TREX_CHASE.speedJitter)
--   - jumps over every game object with the TagName Obstacle in its lane: a ray in front finds it, rays from above measure its top and
--     width, the jump speed is chosen so the top is cleared by jumpMargin and the highest point is above its middle. So the herd jumps high
--     enough over every pile Lax builds, also over higher ones later. (The herd does not collide with Obstacles at all, category pair
--     Herd/Obstacle, so a jump that is a bit short never gets it stuck.)
--   - hurts Lax in its lane (|z| <= herdReachZ) on contact, unless he hides (TRexChaseState.playerHidden)
--   - calls (dino2.wav) now and then, the animal TREX_CHASE.herdSoundName plays the herd sound (herdMoving.wav, loop)
--   - breaks what it passes (TREX_CHASE.breakableTagNames with a PhysicsCrumbleComponent, e.g. the posts)
--   - Runs a bit slower than Lax (TREX_CHASE.herdSpeedFactor), its yaw is held every frame (the slope turned it like the
--     T-Rex before), and left of herdExitX (before the ice slide) or off the screen behind Lax it turns off into the forest (-z) and
--     is hidden behind herdLeaveZ, then it counts TRexChaseState.herdAlive down
--   - The herd never runs in the lane of Lax (TREX_CHASE.herdLanesZ, the axis is released, the lane is held
--     by velocity), only the T-Rex hurts him. The herd is a bit faster than Lax and passes him in its lanes. Gone far behind Lax it comes
--     again from the right (just off the screen, + 0..herdSpawnSpread m), as long as the T-Rex is not leaving: the herd runs on and on and
--     jumps over every log (the logs have copies in every lane) and over the shelter where Lax hides.
--     A respawned animal waits 0..herdStreamDelayMax s hidden before it comes, so the herd is a steady stream (animals come and go) and
--     not one wave after the other. It goes and comes only off the screen: a lane further back shows more of the level (perspective),
--     see getViewHalfWidth.
--     Lax runs past the hiding place (TRexChaseState.overrun) or on to the right against the herd (TRexChaseState.wrongWay): the deadly
--     chase. All animals turn into his lane, every animal that ran past him comes again at once right of him in his lane, and a hit is
--     deadly (TREX_CHASE.deadlyStrengthFactor). They only turn off at deadlyExitX, while he is alive.
--     Lax stands still too long (TRexChaseState.stall): single animals (stallLaneShare of them) turn into his lane and hurt him, also under
--     a log pile, until he runs again.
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
-- Its lane (z), see TREX_CHASE.herdLanesZ.
local laneZ = -12;
-- Hidden until the next start of the stream (waitTimer s).
local waiting = false;
local waitTimer = 0;
-- Lax stands still: this animal is one of the few that run into his lane (rolled once when the stall starts, and on every respawn).
local stallChosen = false;
local lastStall = false;
-- Dust at the feet (ParticleFxComponent "Dust", template HerdDustTrail), only while it runs on the ground. Optional.
local dust = nil;
local dustOn = false;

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

-- Switched only on a change, setActivated starts or stops the particle system.
local function setDust(on)
    if (nil == dust or on == dustOn) then
        do return end;
    end
    dustOn = on;
    dust:setActivated(on);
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
local function clampValue(value, minimum, maximum)
    if (value < minimum) then
        return minimum;
    elseif (value > maximum) then
        return maximum;
    end
    return value;
end

-- A lane of TREX_CHASE.herdLanesZ: the nearest one to 'z', or a random one (nil).
local function chooseLane(z)
    local lanes = config.herdLanesZ;
    if (nil == z) then
        return lanes[math.random(1, #lanes)];
    end
    local best = lanes[1];
    for i = 2, #lanes do
        if (math.abs(lanes[i] - z) < math.abs(best - z)) then
            best = lanes[i];
        end
    end
    return best;
end

-- New animals come while the T-Rex chases, falls back, throws the tree and roars; once it leaves, the last ones run out.
local function isSpawning()
    local phase = TRexChaseState.phase;
    return "Chase" == phase or "Tree" == phase or "Roar" == phase;
end

-- A ray of its own physics between two points, only against 'categories'. Returns the hit game object and the distance from 'from'.
local function castRay(from, to, categories)
    local contactData = physicsComponent:getContactOnLine(from, to, categories);
    return contactData:getHitGameObject(), contactData:getHeight();
end

-- Half of the visible width in m at the depth z, around Lax. The camera looks along -z from herdViewDistance in front of the lane of Lax,
-- there herdViewHalfWidth m are seen to each side. A lane further back shows proportionally more: at z -18.5 about twice as much, an
-- animal there vanished in the middle of the picture.
local function getViewHalfWidth(z)
    local depth = config.herdViewDistance + (player:getPosition().z - z);
    if (depth < 1.0) then
        depth = 1.0;
    end
    return config.herdViewHalfWidth * depth / config.herdViewDistance;
end

-- How far left or right of Lax an animal at the depth z is off the screen.
local function getOffScreenDistance(z)
    return getViewHalfWidth(z) + config.herdOffScreenMargin;
end

-- Lax ran past the hiding place (overrun) or the wrong way (wrongWay), and lives: the herd runs him down, its hit is deadly.
local function isDeadlyChase()
    return true ~= TRexChaseState.playerDead and (true == TRexChaseState.overrun or true == TRexChaseState.wrongWay);
end

-- Again from the right, off the screen, in a random lane, on the ground. Once (not per frame), so setPosition is fine here.
-- The deadly chase: closer and right in his lane.
local function spawnNow()
    local playerPosition = player:getPosition();
    local x = 0;
    if (true == isDeadlyChase()) then
        laneZ = playerPosition.z;
        x = math.min(playerPosition.x + getOffScreenDistance(laneZ) + randomRange(0, config.deadlySpawnSpread), config.deadlySpawnMaxX);
    else
        laneZ = chooseLane(nil);
        x = math.min(playerPosition.x + getOffScreenDistance(laneZ) + randomRange(0, config.herdSpawnSpread), config.herdSpawnMaxX);
    end
    stallChosen = math.random() < config.stallLaneShare;
    waiting = false;
    waitTimer = 0;
    local rayTop = playerPosition.y + 30.0;
    local hitGameObject, height = castRay(Vector3(x, rayTop, laneZ), Vector3(x, playerPosition.y - 30.0, laneZ), "Platform+Default");
    local y = playerPosition.y + 2.0;
    if (nil ~= hitGameObject) then
        y = rayTop - height + 0.3;
    end
    leaving = false;
    leaveTimer = 0;
    jumping = false;
    landTimer = 0;
    targetMiddleX = nil;
    scanTimer = 0;
    speedFactor = 1.0 + randomRange(-config.speedJitter, config.speedJitter);
    physicsComponent:setActivated(true);
    physicsComponent:setPosition(Vector3(x, y, laneZ));
    physicsComponent:setVelocity(Vector3(0, 0, 0));
    animal:setVisible(true);
    TRexChaseState.herdX[animalId] = x;
    blendAnimation(AnimationBlender.ANIM_RUN, true, 0.2);
end

-- Out of the picture: hidden for a random time, then again from the right (spawnNow). So the animals come one by one. The deadly chase
-- spawns at once. Attention: the body stays in the world and only stands still meanwhile (see the waiting branch in update).
-- setActivated(false/true) takes it out of the world and adds it again (each a Sync of the physics), after that no animal came again.
local function respawn()
    if (true == isDeadlyChase() or config.herdStreamDelayMax <= 0) then
        spawnNow();
        do return end;
    end
    waiting = true;
    waitTimer = randomRange(0, config.herdStreamDelayMax);
    leaving = false;
    jumping = false;
    targetMiddleX = nil;
    TRexChaseState.herdX[animalId] = nil;
    setDust(false);
    animal:setVisible(false);
    physicsComponent:setVelocity(Vector3(0, physicsComponent:getVelocity().y, 0));
end

local function retire()
    -- While the herd keeps coming, the animal is not taken away but comes again from the right.
    if (true == isSpawning()) then
        respawn();
        do return end;
    end
    alive = false;
    if (nil ~= TRexChaseState.herdX) then
        TRexChaseState.herdX[animalId] = nil;
    end
    if (true == hasHerdSound) then
        setSound("Herd", false);
    end
    setDust(false);
    animal:setVisible(false);
    physicsComponent:setVelocity(Vector3(0, 0, 0));
    physicsComponent:setActivated(false);
    TRexChaseState.herdAlive = (TRexChaseState.herdAlive or 1) - 1;
end

-- Looks for an Obstacle in front of it in its lane. Found: its middle (x) and its top (y) for the jump.
-- Rays in front at every height of TREX_CHASE.jumpRayHeights, the nearest hit counts. One ray at 0.4 m passed under the planks of the
-- JumpWood piles (they stand on bars), the herd ran through them.
local function scanForObstacle(position)
    targetMiddleX = nil;
    targetTopY = nil;

    local hitGameObject = nil;
    local distance = nil;
    for i = 1, #config.jumpRayHeights do
        local rayY = position.y + config.jumpRayHeights[i];
        local hit, hitDistance = castRay(Vector3(position.x, rayY, position.z), Vector3(position.x - config.lookAhead, rayY, position.z), "Obstacle");
        if (nil ~= hit and "Obstacle" == hit:getTagName() and (nil == distance or hitDistance < distance)) then
            hitGameObject = hit;
            distance = hitDistance;
        end
    end
    if (nil == hitGameObject) then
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
        physicsComponent:setVelocity(Vector3(-speed, jumpSpeed, physicsComponent:getVelocity().z));
        blendAnimation(AnimationBlender.ANIM_JUMP_START, false, 0.1);
    end
end

-- Hurts Lax as a scripted blow (BossStrikeEvent), see TRexChase.lua.
-- Standing still too long (TRexChaseState.stall) a log pile does not protect him, running the wrong way (TRexChaseState.wrongWay) nothing.
-- The deadly chase (overrun or wrongWay): the hit is deadly and reaches higher (no jumping over it).
local function updateHit(position)
    if (true == TRexChaseState.playerDead) then
        do return end;
    end
    if (true == TRexChaseState.playerHidden and true ~= TRexChaseState.stall and true ~= TRexChaseState.wrongWay) then
        do return end;
    end
    local reachY = config.herdReachY;
    local strengthFactor = 1.0;
    if (true == isDeadlyChase()) then
        reachY = config.deadlyReachY;
        strengthFactor = config.deadlyStrengthFactor;
    end
    local delta = player:getPosition() - position;
    if (math.abs(delta.x) <= config.herdReachX and delta.y >= -1.0 and delta.y <= reachY and math.abs(delta.z) <= config.herdReachZ) then
        local eventData = {};
        eventData["enemyId"] = animalId;
        eventData["sourcePosition"] = position;
        eventData["strengthFactor"] = strengthFactor;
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

local function start()
    started = true;
    -- Its own lane, never the one of Lax; held by velocity (the plane constraint would keep it in the z of the scene).
    physicsComponent:releaseConstraintAxis();
    laneZ = chooseLane(physicsComponent:getPosition().z);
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
    waiting = false;
    waitTimer = 0;
    stallChosen = false;
    lastStall = false;
    dust = animal:getParticleFxComponentFromName("Dust");
    dustOn = false;
    if (nil ~= dust) then
        dust:setActivated(false);
    end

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
    setDust(false);
    dust = nil;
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

    -- Hidden between two runs of the stream.
    if (true == waiting) then
        if (false == isSpawning()) then
            waiting = false;
            alive = false;
            TRexChaseState.herdAlive = (TRexChaseState.herdAlive or 1) - 1;
            if (true == hasHerdSound) then
                setSound("Herd", false);
            end
            physicsComponent:setVelocity(Vector3(0, 0, 0));
            physicsComponent:setActivated(false);
            do return end;
        end
        -- Hidden it stands still where it went off the screen (Herd does not collide with Lax, the obstacles or the herd).
        local waitVelocity = physicsComponent:getVelocity();
        physicsComponent:setVelocity(Vector3(0, waitVelocity.y, 0));
        waitTimer = waitTimer - dt;
        if (waitTimer <= 0 or true == isDeadlyChase()) then
            spawnNow();
        end
        do return end;
    end

    -- Lax just started to stand still: only some animals run into his lane.
    local stall = (true == TRexChaseState.stall);
    if (true == stall and false == lastStall) then
        stallChosen = math.random() < config.stallLaneShare;
    end
    lastStall = stall;

    local position = physicsComponent:getPosition();
    local playerX = player:getPosition().x;
    -- The deadly chase: faster, turns off only at deadlyExitX.
    local deadly = isDeadlyChase();
    local speed = (TRexChaseState.speed or 0) * config.herdSpeedFactor * speedFactor;
    local exitX = config.herdExitX;
    if (true == deadly) then
        speed = speed * config.overrunSpeedFactor;
        exitX = config.deadlyExitX;
    end
    local velocity = physicsComponent:getVelocity();

    -- Before the ice slide (exitX) or far behind Lax it turns off into the forest (-z) in herdTurnTime and is gone
    -- behind herdLeaveZ.
    -- Behind Lax off the screen (in its depth) while the herd keeps coming: again from the right.
    local offScreenDistance = getOffScreenDistance(position.z);
    if (false == leaving and position.x < playerX - offScreenDistance and position.x >= exitX and true == isSpawning()) then
        respawn();
        do return end;
    end
    -- The T-Rex is gone: an animal still off the screen right of Lax never comes. Before, the whole rest of the herd ran past him first,
    -- and his relief line (TRexChase.lua waits for the herd) came much too late.
    if (false == leaving and false == isSpawning() and position.x > playerX + offScreenDistance) then
        retire();
        do return end;
    end
    if (false == leaving and (position.x < exitX or position.x < playerX - offScreenDistance)) then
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
        setDust(true);
        updateHit(position);
        if (position.z < config.herdLeaveZ or leaveTimer > config.herdLeaveMaxTime) then
            retire();
        end
        do return end;
    end

    -- The herd may pass Lax (in its own lanes), it is a bit faster than him (herdSpeedFactor) and comes again and again.
    local playerPosition = player:getPosition();

    -- Its lane; the deadly chase, or Lax stands still and it is one of the chosen (stallChosen): the lane of Lax.
    local targetZ = laneZ;
    if (true == deadly or (true == stall and true == stallChosen)) then
        targetZ = playerPosition.z;
    end
    local laneMaxSpeed = config.herdLaneMaxSpeed;
    if (true == deadly) then
        laneMaxSpeed = config.deadlyLaneMaxSpeed;
    end
    local velocityZ = clampValue((targetZ - position.z) * config.herdLaneGain, -laneMaxSpeed, laneMaxSpeed);

    -- Off the screen behind Lax (right of him, in its depth) it runs herdCatchUpFactor faster: only a bit faster than Lax it
    -- needed far too long until it came into the picture, the next animals came very late.
    if (position.x > playerPosition.x + offScreenDistance and false == jumping) then
        speed = speed * config.herdCatchUpFactor;
    end

    TRexChaseState.herdX[animalId] = position.x;
    physicsComponent:setVelocity(Vector3(-speed, velocity.y, velocityZ));
    -- Nothing held its yaw, it turned on the slope like the T-Rex did.
    faceDirection(-1, 0);

    updateJump(position, speed, dt);
    updateHit(position);
    updateBreak(position);
    -- No dust in the air over an obstacle.
    setDust(false == jumping);

    callTimer = callTimer - dt;
    if (callTimer <= 0) then
        callTimer = randomRange(config.callMin, config.callMax);
        playSound("Call");
    end
end
