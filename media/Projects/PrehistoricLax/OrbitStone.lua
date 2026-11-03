module("OrbitStone", package.seeall);
-- Scene: Level14

require("init");

---------------------------------------------------------------------------------------------------
-- A stone that circles around a stone block (TagName "OrbitStone", see ORBIT_STONE and EnemyProfiles.OrbitStone in init.lua).
--
-- The movement is NOT done here: the MoveMathFunctionComponent of the stone moves its kinematic body on a circle around its start
-- position (the middle of the block "OrbitCenter_<n>") and spins it around its own axis. Radius, speed and direction are its
-- functions, see the info text of the component.
--
-- This script only does the touch. The stone has no collision (Collidable false), so every touch hurts (hurtsOnTouch, like the acid
-- frog): the EnemyNearPlayerEvent is sent while the player's body overlaps the stone, the i-frames of the player space the hits.
---------------------------------------------------------------------------------------------------

local stone = nil;
local player = nil;
local stoneId = nil;

OrbitStone = {}

OrbitStone["connect"] = function(gameObject)
    stone = AppStateManager:getGameObjectController():castGameObject(gameObject);
    stoneId = stone:getId();
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
end

OrbitStone["disconnect"] = function()
    stone = nil;
    player = nil;
    stoneId = nil;
end

OrbitStone["update"] = function(dt)
    if (nil == stone or nil == player) then
        do return end;
    end

    -- The body of the player: about 0.3 to each side, from the feet (position) 1.4 up, see the capsule in global.scene.
    local position = stone:getPosition();
    local playerPosition = player:getPosition();
    local deltaY = position.y - playerPosition.y;
    if (math.abs(position.x - playerPosition.x) <= ORBIT_STONE.playerHalfWidth + ORBIT_STONE.stoneRadius
        and deltaY >= -ORBIT_STONE.stoneRadius and deltaY <= ORBIT_STONE.playerHeight + ORBIT_STONE.stoneRadius) then
        local eventData = {};
        eventData["enemyId"] = stoneId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
