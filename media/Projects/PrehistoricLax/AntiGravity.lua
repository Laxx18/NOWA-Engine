module("AntiGravity", package.seeall);
-- Scene: Level2, Level6

require("init");

---------------------------------------------------------------------------------------------------
-- Anti gravity field: carries the player (and enemies) upwards at a steady speed, see ANTI_GRAVITY in init.lua.
--
-- Formerly the gravity of a visitor was simply turned around (-0.5 * gravity) on enter and doubled back on leave.
-- That had two problems:
--
--   - The walking state commands a velocity every frame and the physics LATCHES it: every physics substep pulls
--     the body back to that velocity, only gravity is added on top. So within one logic frame a body gains the
--     gravity of ONE substep, not of the whole frame. The upward pull built up slowly, a player falling into the
--     field from above dropped almost down to the bottom before it turned him around, and in a long field he ran
--     out of speed before the top.
--   - Every additional enter without a leave in between (trigger jitter at the border, two fields) flipped the
--     gravity again relative to its CURRENT value, so it drifted and the field became weaker and weaker.
--
-- Now the original gravity is remembered once per visitor and restored exactly on the last leave. In between the
-- field steers the vertical speed of the visitor towards ANTI_GRAVITY.liftSpeed every frame: the further the speed
-- is off, the stronger the gravity that pulls it there. A player falling in from above is braked hard at once,
-- a rising one is carried at a constant speed all the way up, however long the field is.
--
-- Attention: one script for all fields (HasCommonScript), so connect runs once per field and update once per field
-- and frame. The visitors are therefore shared, keyed by id, and update only SETS values that are computed from the
-- current velocity - running it twice per frame changes nothing.
---------------------------------------------------------------------------------------------------

AntiGravity = {}

-- Visitor id -> { originalGravity, fieldCount }. fieldCount: in how many fields the visitor is right now.
local visitors = {};

-- Field id -> number of visitors inside, for the sound of that field.
local fieldVisitorCounts = {};

-- The gravity a visitor gets back when he leaves the last field. Formerly always the gravity captured on enter. Lax 2026-12-02 (Level25): he
-- came into the lift under water with the lower water gravity (Water.lua), the lift carried him out of the pool, the water gave him his land
-- gravity back, and then the lift restored the captured water gravity -> slow and floaty on land. Now: the water gravity while he is still
-- in the water (WATER_GRAVITY of Water.lua), else for the player always the land gravity of init.lua.
local function getGravityAfterField(visitorId, visitor)
    if (nil ~= WATER_GRAVITY and nil ~= WATER_GRAVITY[visitorId]) then
        return WATER_GRAVITY[visitorId];
    end
    local visitorGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(visitorId);
    if (nil ~= visitorGameObject and PLAYER_NAME == visitorGameObject:getName() and nil ~= PLAYER_GRAVITY_Y) then
        return Vector3(visitor.originalGravity.x, PLAYER_GRAVITY_Y, visitor.originalGravity.z);
    end
    return visitor.originalGravity;
end

local function getVisitorPhysics(visitorId)
    local visitorGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(visitorId);
    if (nil == visitorGameObject) then
        return nil;
    end
    return visitorGameObject:getPhysicsActiveComponent();
end

local function enterField(field, visitorGameObject)
    local physicsComponent = visitorGameObject:getPhysicsActiveComponent();
    if (nil == physicsComponent) then
        do return end;
    end

    local visitorId = visitorGameObject:getId();
    local visitor = visitors[visitorId];
    if (nil == visitor) then
        visitor = {};
        visitor.originalGravity = physicsComponent:getGravity();
        visitor.fieldCount = 0;
        visitor.fields = {};
        visitors[visitorId] = visitor;
    end
    visitor.fieldCount = visitor.fieldCount + 1;
    visitor.fields[field:getId()] = true;

    local fieldId = field:getId();
    fieldVisitorCounts[fieldId] = (fieldVisitorCounts[fieldId] or 0) + 1;
    field:getSimpleSoundComponent():setActivated(true);
end

local function leaveField(field, visitorGameObject)
    local visitorId = visitorGameObject:getId();
    local visitor = visitors[visitorId];
    if (nil ~= visitor) then
        visitor.fieldCount = visitor.fieldCount - 1;
        visitor.fields[field:getId()] = nil;
        if (visitor.fieldCount <= 0) then
            local physicsComponent = visitorGameObject:getPhysicsActiveComponent();
            if (nil ~= physicsComponent) then
                physicsComponent:setGravity(getGravityAfterField(visitorId, visitor));
            end
            visitors[visitorId] = nil;
        end
    end

    local fieldId = field:getId();
    local count = (fieldVisitorCounts[fieldId] or 1) - 1;
    if (count <= 0) then
        count = 0;
        field:getSimpleSoundComponent():setActivated(false);
    end
    fieldVisitorCounts[fieldId] = count;
end

AntiGravity["connect"] = function(gameObject)
    -- Local per connect call: every field keeps its own game object in its closures.
    local field = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local physicsTriggerComponent = field:getPhysicsTriggerComponent();
    fieldVisitorCounts[field:getId()] = 0;
	
    physicsTriggerComponent:reactOnEnter(function(visitorGameObject)
          visitorGameObject = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);
        enterField(field, visitorGameObject);
    end);
    
    physicsTriggerComponent:reactOnLeave(function(visitorGameObject)
          visitorGameObject = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);
        leaveField(field, visitorGameObject);
    end);
          end
        
AntiGravity["disconnect"] = function()
    -- Simulation stop: everybody gets his own gravity back.
    for visitorId, visitor in pairs(visitors) do
        local physicsComponent = getVisitorPhysics(visitorId);
        if (nil ~= physicsComponent) then
            physicsComponent:setGravity(getGravityAfterField(visitorId, visitor));
        end
    end
    visitors = {};
    fieldVisitorCounts = {};
end

AntiGravity["update"] = function(dt)
    local goneVisitorIds = {};

    for visitorId, visitor in pairs(visitors) do
        local physicsComponent = getVisitorPhysics(visitorId);
        -- Lax 2026-12-07: a field that does not exist any more (the last scene, left through an exit inside the lift) never calls leave. With
        -- no field left the visitor gets his gravity back, else the lift would go on carrying him in the next scene.
        local inField = false;
        for fieldId, _ in pairs(visitor.fields) do
            if (nil == AppStateManager:getGameObjectController():getGameObjectFromId(fieldId)) then
                visitor.fields[fieldId] = nil;
            else
                inField = true;
            end
        end
        if (nil == physicsComponent) then
            -- Deleted inside the field (e.g. a killed enemy), no leave will come any more.
            table.insert(goneVisitorIds, visitorId);
        elseif (false == inField) then
            log("[AntiGravity] Visitor " .. tostring(visitorId) .. " was still in a field that is gone (last scene), gravity restored.");
            physicsComponent:setGravity(getGravityAfterField(visitorId, visitor));
            table.insert(goneVisitorIds, visitorId);
        else
            local verticalSpeed = physicsComponent:getVelocity().y;
            local acceleration = (ANTI_GRAVITY.liftSpeed - verticalSpeed) * ANTI_GRAVITY.gain;
            if (acceleration > ANTI_GRAVITY.maxAcceleration) then
                acceleration = ANTI_GRAVITY.maxAcceleration;
            elseif (acceleration < -ANTI_GRAVITY.maxAcceleration) then
                acceleration = -ANTI_GRAVITY.maxAcceleration;
            end
            physicsComponent:setGravity(Vector3(visitor.originalGravity.x, acceleration, visitor.originalGravity.z));
        end
end

    for i = 1, #goneVisitorIds do
        visitors[goneVisitorIds[i]] = nil;
    end
end
