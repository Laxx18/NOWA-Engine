module("ToonDeer", package.seeall);
-- Scene: Level25

require("init");

---------------------------------------------------------------------------------------------------
-- ToonDeer: throws spears at the player (TagName "ToonDeer", see TOON_DEER and EnemyProfiles.ToonDeer in init.lua).
--
-- The spear flies straight and fast (its game object has no gravity) and is aimed where the player WILL be: his sideways speed times the
-- flight time is added to his position (anticipation). Only sideways: a jump in the last moment lets the spear fly below him.
-- The spear is a clone of the hidden game object "ToonDeerSpear" (LexyArrow.mesh, TagName ToonDeerSpear), made by the SpawnComponent of
-- the deer: one spear per activation (Spawn Count 1). It is held in front of the deer until the throw and then gets its velocity once.
-- The spears are used again (pool, at most SPEAR_POOL_SIZE per deer): a spear that is done is parked below the level and taken into the
-- hand for the next throw. So after the first throws no clone and no delete happens anymore (each clone waited for the render thread).
-- The damage comes from the player's script like for the stones of the mandrill (EnemyProfiles.ToonDeerSpear isProjectile,
-- updateProjectileHits in PrehistoricLax.lua). This script removes a spear after a hit, when it got stuck (in a wall) or after its life time.
--
-- Two kinds, chosen by the waypoints:
--   Without waypoints it stands on its spot, turns towards the player and throws while he is within TOON_DEER.rangeX / rangeY.
--   With an AiPathFollowComponent and at least two waypoints it patrols between them (only x counts) and throws only when it LOOKS at the
--   player (it walks towards him). It stops for the throw and walks on afterwards.
-- Running into it hurts (BossStrikeEvent, see onBossStrike in PrehistoricLax.lua). It can be killed: energy bar, hurt sound, on death it
-- is thrown away and deleted.
-- States: AiLuaComponent (enter / execute / exit, like Pterodactyl.lua), start state StartState -> GuardState (no waypoints) or PatrolState,
-- then WindupState -> ThrowState -> back, DeadState. Spears, the twitch of a hit and running into it run in ToonDeer["update"].
-- Clips: registered in registerAnimations (like Pterodactyl.lua). The throw is the clip "Throw" (Blender script create_deer_throw_action.py,
-- release at 0.5 s = TOON_DEER.windupTime), as long as the mesh does not have it Idle_2.
-- Death: with a PhysicsRagDollComponentV2 (and its .rag file) it ragdolls like the rhino, else it tumbles.
-- The spears only fly and hit with a free line between the player and the deer / the spear (no throw and no hit through a block).
---------------------------------------------------------------------------------------------------

local deer = nil;
local player = nil;
-- Event handlers compare against this id, never against deer:getId() (see Rhino.lua).
local deerId = nil;
local profile = nil;
local physicsComponent = nil;
local playerPhysics = nil;
local animationBlender = nil;
local spawner = nil;
local aiLuaComponent = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

local energyBar = nil;
local energyBarTimer = 0;
local damageTimer = 0;
local isDead = false;

-- Seconds in the current state (WindupState, ThrowState).
local phaseTimer = 0;
local cooldown = 0;
local touchCooldown = 0;
-- A spear was requested and the clone is still on its way. False: a clone that still comes is not wanted anymore.
local spearWanted = false;
local spearRequestTime = 0;
-- The spears: id -> { state ("held", "flying", "parked"), age, hitTimer, slot (its park place), placedTime (last teleport) }
local spears = {};
-- Next free park place, and the start position of the deer (the park places are below it).
local nextSpearSlot = 0;
local startPosition = Vector3(0, 0, 0);

-- The spear pool: at most this many spears per deer (one in the hand, the others still fly or wait).
local SPEAR_POOL_SIZE = 3;
-- The park places: this far below the start position of the deer, SPEAR_PARK_SPACING apart (the spears have no gravity, they stay there).
local SPEAR_PARK_DROP = -80.0;
local SPEAR_PARK_SPACING = 2.0;
-- The spear in the hand turns towards the aim with at most this angular speed (rad/s), below SPEAR_ANGLE_TOLERANCE (rad) it holds still.
local SPEAR_MAX_OMEGA = 30.0;
local SPEAR_ANGLE_TOLERANCE = 0.01;
-- After a teleport no second one for this long (the hand may have moved a bit, the velocity catches up).
local SPEAR_TELEPORT_GUARD = 0.25;
local facingSign = -1;
-- Where the spear is held, local to the deer (x side, y up, z forward along its 'Default Direction'), from its height, see computeHandOffset.
local handOffset = nil;
local clock = 0;
-- Patrol between the waypoints (x positions). Empty: it stands.
local wayPoints = {};
local targetIndex = 1;
local walkDirection = 1;
local isWalking = false;

ToonDeer = {}

local function blendAnimation(animationId, loop)
    if (nil == animationBlender) then
        do return end;
    end
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, loop);
end

-- The clips of ToonDeer.mesh, like in Pterodactyl.lua. The mesh has: Failure, Fall, Idle, Idle_2, Jump_Up, Land, Roll, Roll_In_Place, Run,
-- Run_In_Place, Sleep, Success, Talk, Walk, Walk_In_Place. In place clips for everything the physics moves (a clip with root motion
-- would walk the mesh away from its body). The throw: "Throw" if the mesh has it (an unknown name lets Ogre throw on the blend, so it is looked
-- up in getAllAvailableAnimationNames first), else Idle_2. No death clip: the deer ragdolls (ToonDeer.rag).
local function registerAnimations()
    animationBlender = deer:getAnimationComponentV2():getAnimationBlender();
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Walk_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Run_In_Place");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Land");
    local throwClip = "Idle_2";
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        if (TOON_DEER.throwClip == clipName) then
            throwClip = clipName;
        end
    end
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, throwClip);
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Failure");
end

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- Turned towards +x (sign 1) or -x around the up axis, from the 'Default Direction' of the game object (like Mandrill.lua).
local function faceDirection(sign)
    facingSign = sign;
    local defaultDirection = deer:getDefaultDirection();
    local yaw = math.atan2(sign, 0) - math.atan2(defaultDirection.x, defaultDirection.z);
    physicsComponent:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), TOON_DEER.turnStrength);
end

local function getPlayerSign()
    if (player:getPosition().x < deer:getPosition().x) then
        return -1;
    end
    return 1;
end

-- The horizontal velocity is latched by the physics, the vertical one is left to gravity (see Mandrill.lua).
local function drive(velocityX)
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocityX, math.min(physicsComponent:getVelocity().y, 0), 0));
end

local function keepFalling()
    if (physicsComponent:getVelocity().y < -0.1) then
        physicsComponent:setVerticalLatchFree();
    end
end

-- The x positions of the waypoints of its AiPathFollowComponent (the component itself stays deactivated, it only holds them).
local function readWayPoints()
    wayPoints = {};
    local pathFollow = deer:getAiPathFollowComponent();
    if (nil == pathFollow) then
        do return end;
    end
    for i = 0, pathFollow:getWaypointsCount() - 1 do
        local wayPoint = AppStateManager:getGameObjectController():getGameObjectFromId(pathFollow:getWaypointId(i));
        if (nil ~= wayPoint) then
            wayPoints[#wayPoints + 1] = wayPoint:getPosition().x;
        end
    end
    if (#wayPoints < 2) then
        wayPoints = {};
    end
end

local function stopWalking()
    if (false == isWalking) then
        do return end;
    end
    isWalking = false;
    drive(0);
    blendAnimation(AnimationBlender.ANIM_IDLE_1, true);
end

local function patrol()
    local deltaX = wayPoints[targetIndex] - deer:getPosition().x;
    if (math.abs(deltaX) <= TOON_DEER.waypointReachX) then
        if (targetIndex + walkDirection < 1 or targetIndex + walkDirection > #wayPoints) then
            walkDirection = -walkDirection;
        end
        targetIndex = targetIndex + walkDirection;
        deltaX = wayPoints[targetIndex] - deer:getPosition().x;
    end

    local sign = 1;
    if (deltaX < 0) then
        sign = -1;
    end
    faceDirection(sign);
    drive(sign * TOON_DEER.walkSpeed);
    if (false == isWalking) then
        isWalking = true;
        blendAnimation(AnimationBlender.ANIM_WALK_NORTH, true);
    end
end

local function isPlayerInRange()
    local delta = player:getPosition() - deer:getPosition();
    return math.abs(delta.x) <= TOON_DEER.rangeX and math.abs(delta.y) <= TOON_DEER.rangeY;
end

-- Whether a ray of 'physics' exactly from 'from' to 'to' hits nothing of TOON_DEER.sightBlockingCategories. getContactOnLine, not
-- getContactToDirection2: that one projects the direction perpendicular to the gravity, so it always shot horizontally, and a line up to the
-- deer on a ledge or down from it never saw the block in between (the spear hit through the ProceduralBlocks in Level31).
-- Pickups (category Item) do not count.
local function isSegmentFree(physics, from, to)
    if (nil == physics) then
        return true;
    end
    if ((to - from):length() < 0.05) then
        return true;
    end
    local contactData = physics:getContactOnLine(from, to, TOON_DEER.sightBlockingCategories);
    local hitGameObject = contactData:getHitGameObject();
    if (nil == hitGameObject) then
        -- A hit without game object still reports a height below 500, nothing hit reports 500.
        return contactData:getHeight() >= 500.0;
    end
    return "Item" == hitGameObject:getCategory();
end

-- Whether nothing blocks the line from the player's chest to 'target' (like the line of sight of the stick, see SIGHT_BLOCKING_CATEGORIES in
-- WeaponStick.lua).
local function isLineFromPlayerFree(target)
    if (nil == playerPhysics) then
        return true;
    end
    return isSegmentFree(playerPhysics, player:getPosition() + Vector3(0, TOON_DEER.aimHeight, 0), target);
end

-- The right hand raised above the shoulder, as in the windup of the Throw clip: TOON_DEER.hand*Factor times the height of the deer. The
-- right side of a mesh that looks along +z is -x. If the size can not be read, TOON_DEER.handOffset is taken.
local function computeHandOffset()
    local height = deer:getSize().y;
    if (height < 0.3) then
        return TOON_DEER.handOffset;
    end
    return Vector3(-TOON_DEER.handSideFactor * height, TOON_DEER.handHeightFactor * height, TOON_DEER.handForwardFactor * height);
end

-- Where the spear is held and leaves the hand: turned with the REAL orientation of the deer (like the offset of its SpawnComponent).
-- Formerly it was put in front of facingSign, the side the deer turns TO: while it still looked away, the spear hung at its back.
local function getHandPosition()
    return deer:getPosition() + deer:getOrientation() * handOffset;
end

-- Does it really look at the player (not only turn towards him)? Only then a spear comes into the hand and is thrown.
local function isFacingPlayer()
    local forward = deer:getOrientation() * deer:getDefaultDirection();
    return forward.x * getPlayerSign() >= TOON_DEER.throwFacingDot;
end

-- Where the spear has to fly to: the player's chest plus his sideways speed times the flight time (twice, the flight time depends on the
-- target), at most TOON_DEER.maxLead meters ahead. Only sideways: a jump is the way out.
local function getAimPoint(from)
    local position = player:getPosition() + Vector3(0, TOON_DEER.aimHeight, 0);
    local velocityX = 0;
    if (nil ~= playerPhysics) then
        velocityX = playerPhysics:getVelocity().x;
    end
    local target = position;
    for i = 1, 2 do
        local flightTime = (target - from):length() / TOON_DEER.spearSpeed;
        local lead = velocityX * flightTime * TOON_DEER.leadFactor;
        lead = math.max(-TOON_DEER.maxLead, math.min(TOON_DEER.maxLead, lead));
        target = position + Vector3(lead, 0, 0);
    end
    return target;
end

-- The orientation of a spear that flies along 'direction': the mesh axis (TOON_DEER.spearBaseOrientation turns it to +x) turned around z.
local function getSpearOrientation(direction)
    local angle = math.atan2(direction.y, direction.x);
    return Quaternion(Radian(angle), Vector3(0, 0, 1)) * TOON_DEER.spearBaseOrientation;
end

-- Where the spear in the hand points to: where it will fly to, else straight ahead.
local function getHoldDirection(from)
    local direction = getAimPoint(from) - from;
    if (direction:length() < 0.01) then
        direction = Vector3(facingSign, 0, 0);
    end
    direction:normalise();
    return direction;
end

-- In the hand: the velocity carries it to the hand within this step (setPosition only when it is far off, see holdStoneAtHand in Mandrill.lua).
-- Attention: setPosition / setOrientation on a physics body is a teleport and waits for the render thread (HITCH-WAIT
-- 'GraphicsModule::setNodePosition' / 'setNodeOrientation'). Formerly every spear was turned with setOrientation once at the spawn and once
-- at the throw, and put with setPosition at the throw again: four waits per spear. Now the angular velocity turns it towards the aim while it
-- is held (it aims with the deer), and the throw only gives it its velocity, no teleport at all.
-- The hand grips the spear behind its middle: its centre sits TOON_DEER.spearGripForward further along the aim, so the spear lies in the hand
-- and points forward instead of sticking through the head.
local function holdSpearAtHand(spearPhysics, entry, dt)
    local grip = getHandPosition();
    local aimDirection = getHoldDirection(grip);
    local hand = grip + aimDirection * TOON_DEER.spearGripForward;
    local delta = hand - spearPhysics:getPosition();
    if (nil == dt or dt <= 0) then
        do return end;
    end
    if (delta:length() > 1.0 and clock - entry.placedTime > SPEAR_TELEPORT_GUARD) then
        entry.placedTime = clock;
        spearPhysics:setPosition(hand);
        spearPhysics:setVelocity(Vector3(0, 0, 0));
    else
        spearPhysics:setVelocity(delta * (1 / dt));
    end

    -- The turn that is still missing (shortest way), as angular velocity: all of it within this step, at most SPEAR_MAX_OMEGA.
    local target = getSpearOrientation(aimDirection);
    local diff = target * spearPhysics:getOrientation():inverse();
    if (diff.w < 0) then
        diff = Quaternion(-diff.w, -diff.x, -diff.y, -diff.z);
    end
    local sinHalf = math.sqrt(diff.x * diff.x + diff.y * diff.y + diff.z * diff.z);
    local angle = 2 * math.atan2(sinHalf, diff.w);
    if (angle < SPEAR_ANGLE_TOLERANCE or sinHalf < 0.0001) then
        spearPhysics:setOmegaVelocity(Vector3(0, 0, 0));
    else
        local speed = math.min(angle / dt, SPEAR_MAX_OMEGA);
        spearPhysics:setOmegaVelocity(Vector3(diff.x, diff.y, diff.z) * (speed / sinHalf));
    end
end

-- Where a spear waits until it is used again: far below the level (gravity 0, so it stays there), one place per slot. The start position
-- of the deer keeps the places of the deer apart.
local function getParkPosition(slot)
    return Vector3(startPosition.x, startPosition.y + SPEAR_PARK_DROP - slot * SPEAR_PARK_SPACING, startPosition.z);
end

-- The spear is done (hit, stuck, life time over, throw broken off). Formerly it was deleted and the next throw cloned a new one: every clone
-- waited 15 to 60 ms for the render thread ('GameObjectController::cloneWithCallback', plus 10 ms 'GameObject::applyRuntimeVisibility'),
-- and in NOWA-Design each new and deleted game object rebuilt the resources panel. Now it is parked (one teleport) and used again.
-- A dead deer needs no spears anymore, they are deleted.
local function finishSpear(id, entry, spear)
    if (true == isDead or nil == spear) then
        spears[id] = nil;
        AppStateManager:getGameObjectController():deleteGameObject(id);
        do return end;
    end
    local spearPhysics = spear:getPhysicsActiveComponent();
    entry.state = "parked";
    entry.hitTimer = -1;
    entry.age = 0;
    spearPhysics:setVelocity(Vector3(0, 0, 0));
    spearPhysics:setOmegaVelocity(Vector3(0, 0, 0));
    spearPhysics:setPosition(getParkPosition(entry.slot));
end

local function launchSpear(spear)
    local spearPhysics = spear:getPhysicsActiveComponent();
    local from = spearPhysics:getPosition();
    local direction = getAimPoint(from) - from;
    if (direction:length() < 0.01) then
        direction = Vector3(facingSign, 0, 0);
    end
    direction:normalise();
    -- It already points there (holdSpearAtHand), so no setPosition / setOrientation here.
    spearPhysics:setOmegaVelocity(Vector3(0, 0, 0));
    spearPhysics:setVelocity(direction * TOON_DEER.spearSpeed);

    local throwSound = deer:getSimpleSoundComponentFromName("Throw");
    if (nil ~= throwSound) then
        throwSound:setActivated(false);
        throwSound:setActivated(true);
    end
end

local function hasSpearInHand()
    for id, entry in pairs(spears) do
        if ("held" == entry.state) then
            return true;
        end
    end
    return false;
end

-- The throw is broken off (a hit, the player left the range): the spear in the hand is parked, a clone still on its way is parked as well
-- when it comes (onSpearSpawned).
local function removeHeldSpears()
    spearWanted = false;
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(spears) do
        if ("held" == entry.state) then
            finishSpear(id, entry, controller:getGameObjectFromId(id));
        end
    end
end

-- A parked spear is taken into the hand: one teleport, its orientation follows by the angular velocity (holdSpearAtHand).
local function takeParkedSpear()
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(spears) do
        if ("parked" == entry.state) then
            local spear = controller:getGameObjectFromId(id);
            if (nil == spear) then
                spears[id] = nil;
            else
                local spearPhysics = spear:getPhysicsActiveComponent();
                entry.state = "held";
                entry.age = 0;
                entry.hitTimer = -1;
                entry.placedTime = clock;
                spearPhysics:setVelocity(Vector3(0, 0, 0));
                spearPhysics:setOmegaVelocity(Vector3(0, 0, 0));
                spearPhysics:setPosition(getHandPosition());
                return true;
            end
        end
    end
    return false;
end

-- The deer died: the waiting spears are not needed anymore.
local function deleteParkedSpears()
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(spears) do
        if ("parked" == entry.state) then
            spears[id] = nil;
            controller:deleteGameObject(id);
        end
    end
end

local function getSpearCount()
    local count = 0;
    for id, entry in pairs(spears) do
        count = count + 1;
    end
    return count;
end

-- A parked spear if there is one. Only else a new clone: one spear per activation (Spawn Count 1), at most SPEAR_POOL_SIZE per deer.
-- A request without a clone after TOON_DEER.spearRetry seconds is repeated.
local function requestSpear()
    if (true == hasSpearInHand()) then
        do return end;
    end
    if (true == takeParkedSpear()) then
        spearWanted = false;
        do return end;
    end
    if (getSpearCount() >= SPEAR_POOL_SIZE) then
        -- All of them still fly: the throw waits (maxSpearWait) or comes with the next one.
        do return end;
    end
    if (true == spearWanted and clock - spearRequestTime < TOON_DEER.spearRetry) then
        do return end;
    end
    spearWanted = true;
    spearRequestTime = clock;
    spawner:setActivated(false);
    spawner:setActivated(true);
end

local function onSpearSpawned(spawnedGameObject, originGameObject)
    if (nil == player or nil == spawnedGameObject) then
        do return end;
    end

    local spear = AppStateManager:getGameObjectController():castGameObject(spawnedGameObject);
    local spearPhysics = spear:getPhysicsActiveComponent();
    if (true == isDead or nil == spearPhysics) then
        AppStateManager:getGameObjectController():deleteGameObject(spear:getId());
        do return end;
    end

    local alreadyHeld = hasSpearInHand();
    local entry = { state = "held", age = 0, hitTimer = -1, slot = nextSpearSlot, placedTime = clock };
    nextSpearSlot = nextSpearSlot + 1;
    spears[tostring(spear:getId())] = entry;

    if (false == spearWanted or true == alreadyHeld) then
        -- Came too late or a parked one was taken meanwhile: it waits in the pool for the next throw.
        finishSpear(tostring(spear:getId()), entry, spear);
        do return end;
    end
    spearWanted = false;
    -- The clone appears at the offset of the SpawnComponent (the hand), the velocity does the rest.
    spearPhysics:setVelocity(Vector3(0, 0, 0));
end

local function throwHeldSpears()
    local controller = AppStateManager:getGameObjectController();
    for id, entry in pairs(spears) do
        if ("held" == entry.state) then
            local spear = controller:getGameObjectFromId(id);
            if (nil ~= spear) then
                entry.state = "flying";
                entry.age = 0;
                entry.lastPosition = spear:getPosition();
                launchSpear(spear);
            end
        end
    end
end

-- Spears in the hand follow the hand. Flying ones are parked after a hit (a moment later, so the player's script surely got it first),
-- when they got stuck (in a wall, slower than stuckSpeedFactor of the throw) or after their life time. Parked ones cost nothing.
local function updateSpears(dt)
    local controller = AppStateManager:getGameObjectController();
    local playerPosition = player:getPosition();

    for id, entry in pairs(spears) do
        if ("parked" ~= entry.state) then
            local spear = controller:getGameObjectFromId(id);
            if (nil == spear) then
                spears[id] = nil;
            else
                entry.age = entry.age + dt;
                local spearPhysics = spear:getPhysicsActiveComponent();
                if ("held" == entry.state) then
                    if (true == isDead) then
                        finishSpear(id, entry, spear);
                    else
                        holdSpearAtHand(spearPhysics, entry, dt);
                    end
                elseif (entry.hitTimer >= 0) then
                    entry.hitTimer = entry.hitTimer + dt;
                    if (entry.hitTimer >= TOON_DEER.removeAfterHitDelay) then
                        finishSpear(id, entry, spear);
                    end
                elseif (entry.age >= TOON_DEER.spearLifeTime) then
                    finishSpear(id, entry, spear);
                else
                    local position = spear:getPosition();
                    -- The spear does not collide with the blocks, it flies through them. So the way it flew since the last frame is swept:
                    -- a block on it stops the spear there, before it can come out on the other side and hit the player.
                    local lastPosition = entry.lastPosition or position;
                    entry.lastPosition = position;
                    local blocked = false == isSegmentFree(spearPhysics, lastPosition, position);
                    local deltaY = position.y - playerPosition.y;
                    local hitsPlayer = false == blocked and math.abs(position.x - playerPosition.x) <= TOON_DEER.playerHalfWidth + TOON_DEER.spearHitRadius
                        and deltaY >= -TOON_DEER.spearHitRadius and deltaY <= TOON_DEER.playerHeight + TOON_DEER.spearHitRadius;
                    local stuck = true == blocked or entry.age > TOON_DEER.minFlightTime and spearPhysics:getVelocity():length() < TOON_DEER.spearSpeed * TOON_DEER.stuckSpeedFactor;
                    -- A spear on the other side of a block (the box test above is only a distance) is stopped there.
                    if (true == hitsPlayer and false == isLineFromPlayerFree(position)) then
                        hitsPlayer = false;
                        stuck = true;
                    end
                    if (true == hitsPlayer) then
                        entry.hitTimer = 0;
                        local eventData = {};
                        eventData["enemyId"] = spear:getId();
                        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
                    elseif (true == stuck) then
                        finishSpear(id, entry, spear);
                    end
                end
            end
        end
    end
end

-- Running into it: the player's script decides about i-frames etc. (onBossStrike).
local function strikePlayer()
    local eventData = {};
    eventData["enemyId"] = deerId;
    eventData["sourcePosition"] = deer:getPosition();
    eventData["strengthFactor"] = TOON_DEER.touchStrengthFactor;
    eventData["knockbackHorizontal"] = TOON_DEER.touchKnockbackHorizontal;
    eventData["knockbackUp"] = TOON_DEER.touchKnockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

local function isPlayerTouching()
    local delta = player:getPosition() - deer:getPosition();
    return math.abs(delta.x) <= TOON_DEER.touchReachX and delta.y >= -TOON_DEER.touchReachY * 0.5 and delta.y <= TOON_DEER.touchReachY;
end

-- The state without a throw: patrolling between the waypoints or standing.
local function getIdleState()
    if (#wayPoints >= 2) then
        return PatrolState;
    end
    return GuardState;
end

-- The throw is over or broken off: the spear still in the hand is parked, the pause until the next throw starts.
-- pause: seconds until the next try (default throwInterval).
local function endThrow(pause)
    removeHeldSpears();
    cooldown = pause or TOON_DEER.throwInterval;
    aiLuaComponent:changeState(getIdleState());
end

local function isBusy()
    return true == isDead or damageTimer > 0;
end

-- May it throw now? The standing deer turns to the player, the patrolling one only throws when it already looks at him.
local function wantsToThrow()
    if (false == isPlayerInRange()) then
        return false;
    end
    -- Never over its shoulder: the standing deer first turns (GuardState), the patrolling one throws only when it walks towards him.
    if (false == isFacingPlayer()) then
        return false;
    end
    -- No throw through a block: the spear would start in it or fly through it.
    return isLineFromPlayerFree(getHandPosition());
end

ToonDeer["connect"] = function(gameObject)
    deer = AppStateManager:getGameObjectController():castGameObject(gameObject);
    deerId = deer:getId();
    profile = getEnemyProfile(deer:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    physicsComponent = deer:getPhysicsActiveComponent();
    playerPhysics = nil;
    if (nil ~= player) then
        playerPhysics = player:getPhysicsActiveComponent();
    end

    energyBar = deer:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;
    damageTimer = 0;
    isDead = false;
    spears = {};
    nextSpearSlot = 0;
    startPosition = deer:getPosition();

    registerAnimations();

    spawner = deer:getSpawnComponent();
    spawner:setKeepAliveSpawnedGameObjects(true);
    spawner:setSpawnAtOrigin(false);
    spawner:setCount(1);
    spawner:setIntervalMS(100);
    spawner:setLifeTimeMS(0);
    handOffset = computeHandOffset();
    spawner:setOffsetPosition(handOffset);
    spawner:setActivated(false);
    spawner:reactOnSpawn(onSpearSpawned);

    -- The AiLuaComponent only runs the states (StartState is the start state in the editor). Its MovingBehavior must stay NONE: the deer
    -- moves itself (drive), any other behavior would latch its own velocity on the body and blend the clips a second time.
    aiLuaComponent = deer:getAiLuaComponent();
    aiLuaComponent:getMovingBehavior():setBehavior(BehaviorType.NONE);

    phaseTimer = 0;
    cooldown = TOON_DEER.firstThrowDelay;
    touchCooldown = 0;
    spearWanted = false;
    spearRequestTime = 0;
    clock = 0;
    isWalking = false;
    targetIndex = 1;
    walkDirection = 1;
    facingSign = -1;
    readWayPoints();

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, ToonDeer["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, ToonDeer["onEnemyDead"]);
end

ToonDeer["disconnect"] = function()
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        enemyHitListenerId = nil;
    end
    if (nil ~= enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        enemyDeadListenerId = nil;
    end

    deer = nil;
    player = nil;
    deerId = nil;
    profile = nil;
    physicsComponent = nil;
    playerPhysics = nil;
    animationBlender = nil;
    spawner = nil;
    aiLuaComponent = nil;
    energyBar = nil;
    energyBarTimer = 0;
    damageTimer = 0;
    isDead = false;
    spears = {};
    wayPoints = {};
    isWalking = false;
end

ToonDeer["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= deerId or true == isDead) then
        do return end;
    end

    if (nil ~= eventData["remainingEnergy"]) then
        showEnergyBar(eventData["remainingEnergy"]);
    end

    -- A blow breaks the throw (and the walk) off.
    removeHeldSpears();
    if (true == isWalking) then
        isWalking = false;
        drive(0);
    end
    cooldown = math.max(cooldown, TOON_DEER.throwIntervalAfterHit);
    aiLuaComponent:changeState(getIdleState());
    -- The state waits until the twitch is over (isBusy).
    damageTimer = startEnemyDamageAnimation(animationBlender, profile, deer);
end

ToonDeer["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= deerId or true == isDead) then
        do return end;
    end

    isDead = true;
    aiLuaComponent:changeState(DeadState);
    spawner:setActivated(false);
    removeHeldSpears();
    deleteParkedSpears();
    isWalking = false;

    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    local directionX = 1;
    if (nil ~= eventData["hitDirection"] and eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    local deathSound = deer:getSimpleSoundComponentFromName("Death");
    if (nil ~= deathSound) then
        deathSound:setActivated(true);
    end

    local knockbackFactor = getKnockbackFactor(eventData);
    local knockback = Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0);
    local ragDollComponent = deer:getPhysicsRagDollComponentV2();
    if (nil ~= ragDollComponent) then
        -- Like the rhino: the ragdoll takes over, one impulse.
        ragDollComponent:setState("Ragdolling");
        ragDollComponent:applyRequiredForceForJumpVelocity(knockback);
    else
        -- No ragdoll: it tumbles and is thrown away.
        physicsComponent:releaseConstraintDirection();
        physicsComponent:applyRequiredForceForJumpVelocity(knockback);
        physicsComponent:applyOmegaForce(Vector3(0, 0, -directionX * TOON_DEER.deathSpin));
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(deerId, profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame: what all states share (energy bar, spears, falling, the twitch of a hit, running into
-- it). The deer itself runs in the 'execute' of its state (AiLuaComponent).
---------------------------------------------------------------------------------------------------
ToonDeer["update"] = function(dt)
    if (nil == deer or nil == player) then
        do return end;
    end

    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    clock = clock + dt;

    -- The spears still fly while the deer is dead.
    updateSpears(dt);

    if (true == isDead) then
        do return end;
    end

    keepFalling();

    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
        end
        do return end;
    end

    if (touchCooldown > 0) then
        touchCooldown = touchCooldown - dt;
    end
    if (touchCooldown <= 0 and true == isPlayerTouching()) then
        touchCooldown = TOON_DEER.touchCooldown;
        strikePlayer();
    end
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent (enter / execute / exit, like Pterodactyl.lua). The start state in the editor is StartState.
-- While the deer twitches after a hit or is dead, 'execute' does nothing (isBusy).
---------------------------------------------------------------------------------------------------

-- Picks the first real state by the waypoints. In execute and not in enter: a changeState inside the enter of the start state would
-- run while the state machine is still setting that start state up (see Toucan.lua).
StartState = {}

StartState["execute"] = function(gameObject, dt)
    aiLuaComponent:changeState(getIdleState());
end

---------------------------------------------------------------------------------------------------
-- Guard: no waypoints. Stands on its spot, turns towards the player in range and throws.

GuardState = {}

GuardState["enter"] = function(gameObject)
    isWalking = false;
    drive(0);
    blendAnimation(AnimationBlender.ANIM_IDLE_1, true);
end

GuardState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    if (cooldown > 0) then
        cooldown = cooldown - dt;
    end

    if (true == isPlayerInRange()) then
        faceDirection(getPlayerSign());
    end
    drive(0);

    if (cooldown <= 0 and true == wantsToThrow()) then
        aiLuaComponent:changeState(WindupState);
    end
end

---------------------------------------------------------------------------------------------------
-- Patrol: walks between the waypoints and throws only when it looks at the player.

PatrolState = {}

PatrolState["enter"] = function(gameObject)
    -- patrol() starts the walk clip.
    isWalking = false;
end

PatrolState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    if (cooldown > 0) then
        cooldown = cooldown - dt;
    end

    if (cooldown <= 0 and true == wantsToThrow()) then
        aiLuaComponent:changeState(WindupState);
        do return end;
    end

    patrol();
end

PatrolState["exit"] = function(gameObject)
    stopWalking();
end

---------------------------------------------------------------------------------------------------
-- Windup: the spear comes into the hand (pool or clone), the deer aims. Throws after windupTime, gives up when the player left the range
-- or no spear came.

WindupState = {}

WindupState["enter"] = function(gameObject)
    stopWalking();
    drive(0);
    phaseTimer = 0;
    if (#wayPoints < 2) then
        faceDirection(getPlayerSign());
    end
    blendAnimation(AnimationBlender.ANIM_ATTACK_1, false);
    requestSpear();
end

WindupState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    drive(0);
    phaseTimer = phaseTimer + dt;
    -- The standing deer keeps looking at the player while it aims.
    if (#wayPoints < 2) then
        faceDirection(getPlayerSign());
    end
    if (false == isPlayerInRange()) then
        endThrow();
    elseif (false == isFacingPlayer()) then
        -- The player jumped over it: no throw from behind. The spear goes away, it turns around (GuardState) and starts again.
        endThrow(TOON_DEER.turnRetryDelay);
    elseif (phaseTimer >= TOON_DEER.windupTime and true == hasSpearInHand()) then
        throwHeldSpears();
        aiLuaComponent:changeState(ThrowState);
    elseif (phaseTimer >= TOON_DEER.windupTime + TOON_DEER.maxSpearWait) then
        -- No spear came: try again later.
        endThrow();
    else
        requestSpear();
    end
end

---------------------------------------------------------------------------------------------------
-- Throw: the spear is out, a short pause, then back to guarding or patrolling.

ThrowState = {}

ThrowState["enter"] = function(gameObject)
    phaseTimer = 0;
end

ThrowState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    drive(0);
    phaseTimer = phaseTimer + dt;
    if (phaseTimer >= TOON_DEER.followThroughTime) then
        endThrow();
    end
end

ThrowState["exit"] = function(gameObject)
    blendAnimation(AnimationBlender.ANIM_IDLE_1, true);
end

---------------------------------------------------------------------------------------------------
-- Dead: onEnemyDead did everything, the spears still flying are handled in update.

DeadState = {}
