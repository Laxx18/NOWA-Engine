module("RopeBridge", package.seeall);
-- Scene: Level30
--
-- Puts a torn rope bridge back (RopeBridgeComponent, TagName RopeBridge). The yellow pterodactyl (Pterodactyl3.lua) tears the planks under
-- the player in its dive (breakJoint), the player falls into the water. This script notices the torn joints and, after ROPE_BRIDGE.repairDelay
-- seconds, hangs the bridge in again (repair), but only while the player is not on or right at the bridge: the planks jump back into place.
-- Put this script (LuaScriptComponent, HasCommonScript true) on every rope bridge game object. All values come from ROPE_BRIDGE in init.lua.

require("init");

local bridge = {};

RopeBridge = {}

local function isTorn()
    local count = bridge.component:getJointCount();
    for i = 0, count - 1 do
        if (true == bridge.component:isJointBroken(i)) then
            return true;
        end
    end
    return false;
end

-- The player stands on the bridge or right at it: within its x range (plus margin) and close to its height.
local function isPlayerAtBridge()
    if (nil == bridge.player) then
        return false;
    end
    local position = bridge.player:getPosition();
    local margin = ROPE_BRIDGE.clearDistance;
    if (position.x < bridge.minX - margin or position.x > bridge.maxX + margin) then
        return false;
    end
    return position.y > bridge.minY - margin and position.y < bridge.maxY + margin;
end

RopeBridge["connect"] = function(gameObject)
    bridge = {};
    bridge.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    bridge.component = bridge.gameObject:getRopeBridgeComponent();
    bridge.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == bridge.component or bridge.component:getPlankCount() < 1) then
        log("[RopeBridge] " .. bridge.gameObject:getName() .. " has no simulated RopeBridgeComponent.");
        bridge.component = nil;
        do return end;
    end

    -- The span of the bridge from its first and last plank (rest pose at connect)
    local first = bridge.component:getPlankPosition(0);
    local last = bridge.component:getPlankPosition(bridge.component:getPlankCount() - 1);
    bridge.minX = math.min(first.x, last.x);
    bridge.maxX = math.max(first.x, last.x);
    bridge.minY = math.min(first.y, last.y);
    bridge.maxY = math.max(first.y, last.y);
    for i = 0, bridge.component:getPlankCount() - 1 do
        local y = bridge.component:getPlankPosition(i).y;
        bridge.minY = math.min(bridge.minY, y);
    end

    bridge.checkTimer = 0;
    bridge.tornTime = -1;
end

RopeBridge["disconnect"] = function()
    bridge = {};
end

RopeBridge["update"] = function(dt)
    if (nil == bridge.component) then
        do return end;
    end

    -- Torn: count the time, then repair as soon as the player is away from it
    if (bridge.tornTime >= 0) then
        bridge.tornTime = bridge.tornTime + dt;
        if (bridge.tornTime >= ROPE_BRIDGE.repairDelay and false == isPlayerAtBridge()) then
            bridge.component:repair();
            bridge.tornTime = -1;
        end
        do return end;
    end

    -- Not every frame: a look at all joints now and then is enough
    bridge.checkTimer = bridge.checkTimer - dt;
    if (bridge.checkTimer > 0) then
        do return end;
    end
    bridge.checkTimer = ROPE_BRIDGE.checkInterval;
    if (true == isTorn()) then
        bridge.tornTime = 0;
    end
end
