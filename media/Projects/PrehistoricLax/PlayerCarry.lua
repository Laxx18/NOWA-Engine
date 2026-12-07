module("PlayerCarry", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- Carrying and throwing objects (category Object, e.g. the crates), see CARRY in init.lua
--
-- Moved out of PrehistoricLax.lua. The logic is unchanged; PrehistoricLax.lua keeps thin forwarders with the old
-- function names (isCarrying, tryThrowCarriedObject, ...) and hands over what this module needs in setup().
--
-- Unlocked with the crate from the treasure chest of Level10 (ABILITY_CARRY). 'Use' in front of an object: the player bends down
-- (PickupState) and the object is hung on the TagPointComponent CARRY.tagPointName of the left hand. The player stays in the walking
-- state, walks and jumps as always. The carried object is not collidable, so it neither blocks him nor pushes enemies.
-- The action key throws it (the punch overlay is the throw), up + action in a high arc. 'Use' with nothing to use puts it down.
-- A hit, the ragdoll, a portal or a lever drop it.
-- In flight it damages the first enemies it touches: ThrownObjectHitEvent, the damage is dealt by WeaponStick.lua.
--
-- Attention: this module cannot see the file scope locals of PrehistoricLax.lua. They are handed over in setup(): the player
-- objects as values (set once in connect, never replaced afterwards) and everything that changes at runtime as functions.
---------------------------------------------------------------------------------------------------

-- Handed over by setup().
local prehistoricLax = nil;
local playerController = nil;
local inputDeviceComponent = nil;
local animationBlender = nil;
-- function(): +1 when the player faces right, -1 when he faces left.
local getFacingSign = nil;
-- function(): true while the player's punch is running.
local isPlayerAttacking = nil;
-- function(enemyId): true if the enemy is dead already (killed by the cudgel or a stone).
local isEnemyDead = nil;
-- function(): called when an object was hung on the hand.
local onAttached = nil;
-- function(): plays the punch overlay, which is also the throw animation.
local playThrowAnimation = nil;
-- function(objectId): called when a worn out object broke and is deleted.
local onBroken = nil;
-- function(object): called when an object left the hand by a throw. true: the object does not wear (the bomb, see PlayerBomb.lua).
local onThrown = nil;
-- function(object): called when an object left the hand without a throw (put down, dropped by a hit, the ragdoll, a portal, a lever).
-- true: the object was taken care of (the bomb goes back into the pocket, see PlayerBomb.lua).
local onReleased = nil;

-- A table, as before in PrehistoricLax.lua.
local state =
{
    -- TagPointComponent CARRY.tagPointName at the left hand of the player
    tagPoint = nil,
    -- Id of the carried object, nil if the hands are free
    objectId = nil,
    -- Seconds since it was lifted, no throw right away (CARRY.minCarryTime)
    carryTime = 0,
    -- The action key was pressed, the object leaves the hand after CARRY.releaseDelay
    throwPending = false,
    throwHigh = false,
    throwTimer = 0,
    -- The thrown object while it flies: it damages each enemy it touches once
    flyingId = nil,
    flightTime = 0,
    flightDirectionX = 1,
    enemyIds = {},
    hitEnemies = {},
    -- Throws per object (id -> count), see CARRY.maxUses. Cleared in reset, so a level starts with fresh objects.
    useCounts = {}
};

local function getCarryObject(id)
    if (nil == id) then
        return nil;
    end
    return AppStateManager:getGameObjectController():getGameObjectFromId(id);
end

-- Called in connect of the player script (through initCarry there), with everything this module needs from it.
function setup(context)
    prehistoricLax = context.player;
    playerController = context.playerController;
    inputDeviceComponent = context.inputDevice;
    animationBlender = context.animationBlender;
    getFacingSign = context.getFacingSign;
    isPlayerAttacking = context.isAttacking;
    isEnemyDead = context.isEnemyDead;
    onAttached = context.onAttached;
    playThrowAnimation = context.playThrowAnimation;
    onBroken = context.onBroken;
    onThrown = context.onThrown;
    onReleased = context.onReleased;

    state.tagPoint = prehistoricLax:getTagPointComponentFromName(CARRY.tagPointName);
    state.objectId = nil;
    state.carryTime = 0;
    state.throwPending = false;
    state.throwHigh = false;
    state.throwTimer = 0;
    state.flyingId = nil;
    state.flightTime = 0;
    state.flightDirectionX = 1;
    state.enemyIds = {};
    state.hitEnemies = {};

    if (nil == state.tagPoint) then
        log("[PrehistoricLax] No TagPointComponent '" .. CARRY.tagPointName .. "' on the player, carrying is not possible.");
    end
end

function isCarrying()
    return nil ~= state.objectId;
end

function getCarriedObjectId()
    return state.objectId;
end

local function endCarryFlight()
    state.flyingId = nil;
    state.flightTime = 0;
    state.enemyIds = {};
    state.hitEnemies = {};
end

-- The bomb (PlayerBomb.lua, BOMB.objectName): its own hand offset, and its flight does no damage, only its blast.
function isBombObject(object)
    return nil ~= object and nil ~= BOMB and object:getName() == BOMB.objectName;
end

-- Called by PickupState in the middle of the pickup animation (see performAction "carryObject").
function attachCarriedObject(object)
    if (nil == state.tagPoint or true == isCarrying()) then
        do return end;
    end

    -- Picked up again while it was still flying.
    if (state.flyingId == object:getId()) then
        endCarryFlight();
    end

    local physicsActiveComponent = object:getPhysicsActiveComponent();
    if (nil ~= physicsActiveComponent) then
        physicsActiveComponent:setVelocity(Vector3(0, 0, 0));
        physicsActiveComponent:setCollidable(false);
    else
        local physicsComponent = object:getPhysicsComponent();
        if (nil ~= physicsComponent) then
            physicsComponent:setCollidable(false);
        end
    end

    -- Only stored, they are applied when the source is connected (setSourceId).
    -- Lax 2026-12-07: the bomb hung in the air beside the hand. The crate offset is made for a crate (origin at its bottom), the bomb
    -- (origin in its middle, much smaller) has its own (BOMB.carryOffsetPosition / carryOffsetOrientation in init.lua).
    local offsetPosition = CARRY.offsetPosition;
    local offsetOrientation = CARRY.offsetOrientation;
    if (true == isBombObject(object) and nil ~= BOMB.carryOffsetPosition) then
        offsetPosition = BOMB.carryOffsetPosition;
        offsetOrientation = BOMB.carryOffsetOrientation or CARRY.offsetOrientation;
    end
    state.tagPoint:setOffsetPosition(offsetPosition);
    state.tagPoint:setOffsetOrientation(offsetOrientation);
    state.tagPoint:setUseBakedOffset(true);
    state.tagPoint:setSourceId(object:getId());

    state.objectId = object:getId();
    state.carryTime = 0;
    state.throwPending = false;
    -- The object in the hand is no point of interest any more, the player script forgets its selection.
    if (nil ~= onAttached) then
        onAttached();
    end
end

-- Takes the object out of the hand: in front of the player (out of his capsule), upright, collidable again, with the given
-- velocity. Returns the object or nil.
local function releaseCarriedObject(velocity)
    local object = getCarryObject(state.objectId);
    state.objectId = nil;
    state.throwPending = false;
    state.throwTimer = 0;

    -- Removes the joint that drove the object to the hand, see TagPointComponent::resetTagPoint.
    if (nil ~= state.tagPoint) then
        state.tagPoint:setSourceId("0");
    end

    if (nil == object) then
        return nil;
    end

    local sign = getFacingSign();
    local playerPosition = prehistoricLax:getPosition();
    local playerSize = prehistoricLax:getSize();
    local objectSize = object:getSize();
    local objectPosition = object:getPosition();

    local x = playerPosition.x + sign * (math.min(playerSize.x, playerSize.z) * 0.5 + objectSize.x * 0.5 + CARRY.releaseGap);
    -- At the height of the hand, but never below the feet. On the walking line of the player, so it meets the enemies there.
    local y = math.max(objectPosition.y, playerPosition.y);
    local position = Vector3(x, y, playerPosition.z);
    local orientation = Quaternion(Radian(0), Vector3(0, 1, 0));

    local physicsActiveComponent = object:getPhysicsActiveComponent();
    if (nil ~= physicsActiveComponent) then
        physicsActiveComponent:setPosition(position);
        physicsActiveComponent:setOrientation(orientation);
        physicsActiveComponent:setCollidable(true);
        physicsActiveComponent:setVelocity(velocity);
    else
        local physicsComponent = object:getPhysicsComponent();
        if (nil ~= physicsComponent) then
            physicsComponent:setPosition(position);
            physicsComponent:setOrientation(orientation);
            physicsComponent:setCollidable(true);
        end
    end
    return object;
end

-- Remembers the enemies of the scene for the flight. Ids, not objects: an enemy may be deleted while the object flies.
local function startCarryFlight(object)
    endCarryFlight();
    state.flyingId = object:getId();
    state.flightDirectionX = getFacingSign();

    local controller = AppStateManager:getGameObjectController();
    local enemies = controller:getGameObjectsFromCategory("Enemy");
    -- Attention: the table from C++ starts at index 0, see collectPointsOfInterest.
    for key, enemy in pairs(enemies) do
        state.enemyIds[#state.enemyIds + 1] = controller:castGameObject(enemy):getId();
    end
end

function throwCarriedObject()
    local object = getCarryObject(state.objectId);
    if (nil == object) then
        releaseCarriedObject(Vector3(0, 0, 0));
        do return end;
    end

    local speed = CARRY.throwSpeed;
    local height = CARRY.throwHeight;
    if (true == state.throwHigh) then
        speed = CARRY.highThrowSpeed;
        height = CARRY.highThrowHeight;
    end

    -- The vertical speed for the wanted height of the arc: v = sqrt(2 * g * h), with the gravity of the object itself.
    local gravity = 9.81;
    local physicsActiveComponent = object:getPhysicsActiveComponent();
    if (nil ~= physicsActiveComponent) then
        local objectGravity = math.abs(physicsActiveComponent:getGravity().y);
        if (objectGravity > 0.001) then
            gravity = objectGravity;
        end
    end

    local playerVelocityX = playerController:getPhysicsComponent():getVelocity().x;
    local velocity = Vector3(getFacingSign() * speed + playerVelocityX * CARRY.carrySpeedFactor, math.sqrt(2 * gravity * height), 0);

    local thrown = releaseCarriedObject(velocity);
    if (nil ~= thrown) then
        -- The bomb does not wear, it explodes.
        if (nil == onThrown or true ~= onThrown(thrown)) then
            state.useCounts[thrown:getId()] = (state.useCounts[thrown:getId()] or 0) + 1;
        end
        startCarryFlight(thrown);
    end
end

-- Worn out (CARRY.maxUses throws): the object breaks where it landed, with the break sound of the player, and is deleted.
local function breakIfWornOut(object)
    if (nil == object or nil == CARRY.maxUses or CARRY.maxUses <= 0) then
        do return end;
    end

    local objectId = object:getId();
    if ((state.useCounts[objectId] or 0) < CARRY.maxUses) then
        do return end;
    end
    state.useCounts[objectId] = nil;

    local breakSound = prehistoricLax:getSimpleSoundComponentFromName(CARRY.breakSoundName);
    if (nil ~= breakSound) then
        -- Off and on again, so it starts over if the last one is still playing.
        breakSound:setActivated(false);
        breakSound:setActivated(true);
    end

    AppStateManager:getGameObjectController():deleteGameObject(objectId);
    if (nil ~= onBroken) then
        onBroken(objectId);
    end
end

-- Called by the action key (reactOnActionPressed). true: the key was used for the carried object, no punch.
function tryThrowCarriedObject()
    if (false == isCarrying()) then
        return false;
    end

    -- Right after lifting, or a throw already on its way: the key does nothing, but no punch either.
    if (true == state.throwPending or state.carryTime < CARRY.minCarryTime) then
        return true;
    end

    state.throwPending = true;
    state.throwHigh = inputDeviceComponent:isActionDown(NOWA_A_UP);
    state.throwTimer = CARRY.releaseDelay;

    -- The punch is the throw animation. Only the overlay, no swing: the cudgel must not hit anything.
    if (false == isPlayerAttacking()) then
        playThrowAnimation();
    end
    return true;
end

-- 'Use' with nothing to use: puts it down in front of the player.
function putDownCarriedObject()
    if (false == isCarrying()) then
        do return end;
    end
    local object = releaseCarriedObject(Vector3(getFacingSign() * CARRY.putDownSpeed, 0, 0));
    if (nil ~= object and nil ~= onReleased) then
        onReleased(object);
    end
end

-- A hit, the ragdoll, a portal: the object simply falls.
function dropCarriedObject()
    if (false == isCarrying()) then
        do return end;
    end
    local object = releaseCarriedObject(Vector3(0, 0, 0));
    if (nil ~= object and nil ~= onReleased) then
        onReleased(object);
    end
end

local function isCarryEnemyHit(objectCenter, objectSize, enemy)
    local enemyCenter = enemy:getPosition() + enemy:getCenterOffset();
    local enemySize = enemy:getSize();
    local reachX = (objectSize.x + enemySize.x) * 0.5 * CARRY.hitSlack;
    local reachY = (objectSize.y + enemySize.y) * 0.5 * CARRY.hitSlack;
    return math.abs(enemyCenter.x - objectCenter.x) <= reachX and math.abs(enemyCenter.y - objectCenter.y) <= reachY;
end

-- The thrown object hits each enemy once. The hit is checked here (bounding boxes), not with a contact callback, because a crate
-- has no script of its own and any object of the category Object can be thrown.
local function updateCarryFlight(dt)
    if (nil == state.flyingId) then
        do return end;
    end

    local object = getCarryObject(state.flyingId);
    if (nil == object) then
        endCarryFlight();
        do return end;
    end

    state.flightTime = state.flightTime + dt;

    local physicsActiveComponent = object:getPhysicsActiveComponent();
    local velocity = Vector3(0, 0, 0);
    if (nil ~= physicsActiveComponent) then
        velocity = physicsActiveComponent:getVelocity();
    end

    local speed = math.sqrt(velocity.x * velocity.x + velocity.y * velocity.y);
    if (state.flightTime >= CARRY.maxFlightTime or (state.flightTime >= CARRY.minFlightTime and speed < CARRY.restSpeed)) then
        endCarryFlight();
        -- Landed: the last throw of a worn out object breaks it.
        breakIfWornOut(object);
        do return end;
    end

    if (math.abs(velocity.x) > 0.1) then
        if (velocity.x > 0) then
            state.flightDirectionX = 1;
        else
            state.flightDirectionX = -1;
        end
    end

    local objectCenter = object:getPosition() + object:getCenterOffset();
    local objectSize = object:getSize();
    local controller = AppStateManager:getGameObjectController();
    -- Lax 2026-12-07: the bomb killed the enemy already by flying into it, the blast came too late. It only bounces off now, the damage
    -- comes from the blast (PlayerBomb.lua).
    local isBomb = isBombObject(object);

    for i = 1, #state.enemyIds do
        local enemyId = state.enemyIds[i];
        if (true ~= state.hitEnemies[enemyId] and true ~= isEnemyDead(enemyId)) then
            local enemy = controller:getGameObjectFromId(enemyId);
            if (nil ~= enemy and true == isCarryEnemyHit(objectCenter, objectSize, enemy)) then
                state.hitEnemies[enemyId] = true;

                if (false == isBomb) then
                    local eventData = {};
                    eventData["enemyId"] = enemyId;
                    eventData["hitDirection"] = Vector3(state.flightDirectionX, 0, 0);
                    eventData["hitPosition"] = objectCenter;
                    eventData["damageFactor"] = CARRY.damageFactor;
                    eventData["knockbackFactor"] = CARRY.knockbackFactor;
                    AppStateManager:getScriptEventManager():queueEvent(EventType.ThrownObjectHitEvent, eventData);
                end

                -- Bounces off the enemy, a little back and up.
                if (nil ~= physicsActiveComponent) then
                    physicsActiveComponent:setVelocity(Vector3(-state.flightDirectionX * math.abs(velocity.x) * CARRY.bounceBack, CARRY.bounceUp, 0));
                end
            end
        end
    end
end

-- Called every frame in update.
function update(dt)
    updateCarryFlight(dt);

    if (false == isCarrying()) then
        do return end;
    end

    -- Deleted while carried (e.g. a scene script): the hand is free again.
    if (nil == getCarryObject(state.objectId)) then
        state.objectId = nil;
        state.throwPending = false;
        if (nil ~= state.tagPoint) then
            state.tagPoint:setSourceId("0");
        end
        do return end;
    end

    if (true == playerController:isInState("KnockbackState") or true == playerController:isInState("RagDollState")
        or true == playerController:isInState("PortalState") or true == playerController:isInState("LeverState")) then
        dropCarriedObject();
        do return end;
    end

    state.carryTime = state.carryTime + dt;

    if (true == state.throwPending) then
        state.throwTimer = state.throwTimer - dt;
        if (state.throwTimer <= 0) then
            throwCarriedObject();
        end
    end
end

-- Called in disconnect: the object is set free, so it is not saved hanging at the hand (editor) and is collidable again.
function reset()
    local object = getCarryObject(state.objectId);
    if (nil ~= state.tagPoint and nil ~= state.objectId) then
        state.tagPoint:setSourceId("0");
    end

    if (nil ~= object) then
        local physicsComponent = object:getPhysicsComponent();
        if (nil ~= physicsComponent) then
            physicsComponent:setCollidable(true);
        end
    end

    state.tagPoint = nil;
    state.objectId = nil;
    state.throwPending = false;
    state.useCounts = {};
    endCarryFlight();
end
