module("PlayerFillLight", package.seeall);
-- Scene: global.scene (global game object PlayerFillLight)

require("init");

---------------------------------------------------------------------------------------------------
-- A weak point light that follows the player, so he does not sink into the shadow of walls and stands out against
-- green and brown backgrounds (dark hoodie).
--
-- The light sits a little above his middle and in front of him towards the camera (+Z): a light inside the body
-- would only reach the back sides of the triangles and light nothing. The small radius keeps it on him, walls and
-- floor behind him hardly get any of it. No shadows (performance on the Steam Deck).
--
-- The light has no physics, so its scene node may be set every frame (like the helmet lamp).
---------------------------------------------------------------------------------------------------

local light = nil;
local player = nil;

local FILL_LIGHT =
{
    -- From the feet of the player (his position): up, and towards the camera.
    height = 1.0,
    towardsCamera = 1.2
};

PlayerFillLight = {}

PlayerFillLight["connect"] = function(gameObject)
    light = AppStateManager:getGameObjectController():castGameObject(gameObject);
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        log("[PlayerFillLight] Player '" .. PLAYER_NAME .. "' not found, the fill light stays where it is.");
    end
end

PlayerFillLight["disconnect"] = function()
    light = nil;
    player = nil;
end

PlayerFillLight["update"] = function(dt)
    if (nil == light or nil == player) then
        do return end;
    end
    light:getSceneNode():setPosition(player:getPosition() + Vector3(0, FILL_LIGHT.height, FILL_LIGHT.towardsCamera));
end
