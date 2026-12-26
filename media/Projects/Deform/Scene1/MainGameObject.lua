module("MainGameObject", package.seeall);
-- Scene: Scene1

require("init");

mainGameObject = nil;

MainGameObject = {}

-- Name of the car, which is pressed by the scrap press
local PRESS_VICTIM_NAME = "Viper_1";
-- Category of the two press walls
local PRESS_CATEGORY = "ScrapPress";

local pressVictimDeform = nil;
local pressWalls = {};
local lastLoggedPressDamage = 0.0;

MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);

    pressVictimDeform = nil;
    pressWalls = {};
    lastLoggedPressDamage = 0.0;

    local vehicles = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Vehicle");
    for key, vehicleGameObject in pairs(vehicles) do
        local crashDeform = vehicleGameObject:getCrashDeformComponent();
        if (crashDeform ~= nil) then
            log("[MainGameObject] CrashDeformComponent ready on: " .. vehicleGameObject:getName());
        end
    end

    local victim = AppStateManager:getGameObjectController():getGameObjectFromName(PRESS_VICTIM_NAME);
    if (victim ~= nil) then
        pressVictimDeform = victim:getCrashDeformComponent();
    end
    if (pressVictimDeform == nil) then
        log("[MainGameObject] WARNING: " .. PRESS_VICTIM_NAME .. " has no CrashDeformComponent, the scrap press will not crush");
    end

    local walls = AppStateManager:getGameObjectController():getGameObjectsFromCategory(PRESS_CATEGORY);
    for key, wallGameObject in pairs(walls) do
        pressWalls[#pressWalls + 1] = wallGameObject;
    end
    log("[MainGameObject] Scrap press walls: " .. tostring(#pressWalls));
end

MainGameObject["disconnect"] = function()
    pressVictimDeform = nil;
    pressWalls = {};
end

MainGameObject["update"] = function(dt)
    if (pressVictimDeform == nil) then
        return;
    end

    -- The press walls do not collide with the car, each wall face squeezes the car visually where it reaches into it
    for i = 1, #pressWalls do
        pressVictimDeform:crushWithGameObject(pressWalls[i]);
    end

    local damage = pressVictimDeform:getDamage();
    if (damage - lastLoggedPressDamage >= 0.1) then
        lastLoggedPressDamage = damage;
        log("[MainGameObject] " .. PRESS_VICTIM_NAME .. " pressed: " .. tostring(math.floor(damage * 100)) .. "%");
    end
end

MainGameObject["onContactOnce"] = function(gameObject0, gameObject1, contact)
    if (contact == nil) then
        return;
    end

    gameObject0 = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    gameObject1 = AppStateManager:getGameObjectController():castGameObject(gameObject1);

    local vehicleGameObject = nil;
    if (gameObject0 ~= nil and gameObject0:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject0;
    elseif (gameObject1 ~= nil and gameObject1:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject1;
    else
        return;
    end

    -- Tires are also in the category Vehicle, but have no CrashDeformComponent
    local crashDeform = vehicleGameObject:getCrashDeformComponent();
    if (crashDeform == nil) then
        return;
    end

    local data = contact:getPositionAndNormal();
    local impactSpeed = contact:getNormalSpeed();

    -- The dent goes into the car, the sign of the normal does not matter. Too slow contacts are ignored by the component (Min Impact Speed)
    crashDeform:applyImpact(data[0], data[1], impactSpeed);

    log("[MainGameObject] " .. vehicleGameObject:getName() .. " impact speed: " .. tostring(impactSpeed)
        .. " front: " .. tostring(math.floor(crashDeform:getZoneDamage("Front") * 100)) .. "%"
        .. " total: " .. tostring(math.floor(crashDeform:getDamage() * 100)) .. "%");
end
