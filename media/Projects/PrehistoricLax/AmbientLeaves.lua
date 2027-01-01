module("AmbientLeaves", package.seeall);
-- Scenes: Level4, Level6, Level8, Level9, Level10, Level11, Level12, Level27, Level39, Level42
--
-- Falling leaves behind the player in levels of any size. Put this script (LuaScriptComponent, HasCommonScript true) on a game object
-- without physics behind the play plane (z -11) with a ParticleFxComponent "Leaves" (template AmbientLeavesFollow, Activated true,
-- Repeat false, PlayTime 0). The emitter box goes along with the player: the script only changes the particle offset, which is lock-free
-- (the game object itself is never moved, setPosition every frame would block the logic thread). The leaves stay in the world.
-- Every game object with this script runs its own copy (common script, own module per game object).

require("init");

-- Centre of the emitter box above the player's feet (the box is 26 m high)
local LEAVES_HEIGHT_ABOVE_PLAYER = 6;
-- The offset is only set again when the player moved more than this
local LEAVES_UPDATE_STEP = 0.25;

local leaves = {};

AmbientLeaves = {}

AmbientLeaves["connect"] = function(gameObject)
    leaves = {};
    leaves.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    leaves.particle = leaves.gameObject:getParticleFxComponentFromName("Leaves");
    if (nil == leaves.particle) then
        log("[AmbientLeaves] " .. leaves.gameObject:getName() .. " has no ParticleFxComponent 'Leaves'.");
        do return end;
    end
    leaves.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
end

AmbientLeaves["disconnect"] = function()
    leaves = {};
end

AmbientLeaves["update"] = function(dt)
    if (nil == leaves.particle) then
        do return end;
    end
    if (nil == leaves.player) then
        leaves.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
        if (nil == leaves.player) then
            do return end;
        end
    end

    local playerPosition = leaves.player:getPosition();
    local x = playerPosition.x;
    local y = playerPosition.y + LEAVES_HEIGHT_ABOVE_PLAYER;
    if (nil == leaves.lastX or math.abs(x - leaves.lastX) > LEAVES_UPDATE_STEP or math.abs(y - leaves.lastY) > LEAVES_UPDATE_STEP) then
        leaves.lastX = x;
        leaves.lastY = y;
        local origin = leaves.gameObject:getPosition();
        leaves.particle:setParticleOffsetPosition(Vector3(x - origin.x, y - origin.y, 0));
    end
end
