module("MainGameObject", package.seeall);
-- Scene: Scene1

require("init");

mainGameObject = nil;

MainGameObject = {}

local MIN_IMPACT_FOR_DEFORM = 5.0;     -- ignore very light touches
local MAX_IMPACT_FOR_FULL_DEFORM = 30.0;

MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local vehicles = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Vehicle");
    for key, vehicleGameObject in pairs(vehicles) do
        local meshModify = vehicleGameObject:getMeshModifyComponent();
        if meshModify ~= nil then
            -- Configure brush for collision deformation
            meshModify:setBrushMode("Push");       -- push vertices inward on impact
            meshModify:setBrushSize(1);           -- adjust to car mesh scale
            meshModify:setBrushIntensity(0.6);      -- base intensity (scaled by force)
            meshModify:setBrushFalloff(2.0);        -- smooth falloff from center
            -- meshModify:setMaxDamage(0.7);
            log("MeshModifyComponent ready on Vehicle");
        else
            log("WARNING: No MeshModifyComponent on Vehicle!");
        end
    end
end

MainGameObject["disconnect"] = function()
   

end

--MainGameObject["update"] = function(dt)
    --physicsActiveComponent:applyOmegaForce(Vector3(0, 10, 0));
--end

MainGameObject["onContactOnce"] = function(gameObject0, gameObject1, contact)
    log("[onContactOnce] called")

    gameObject0 = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    gameObject1 = AppStateManager:getGameObjectController():castGameObject(gameObject1);

    log("[onContactOnce] go0=" .. tostring(gameObject0) ..
        ", name=" .. (gameObject0 and gameObject0.getName and tostring(gameObject0:getName()) or "n/a") ..
        ", id="   .. (gameObject0 and gameObject0.getId   and tostring(gameObject0:getId())   or "n/a") ..
        ", cat="  .. (gameObject0 and gameObject0.getCategory and tostring(gameObject0:getCategory()) or "n/a"))

    log("[onContactOnce] go1=" .. tostring(gameObject1) ..
        ", name=" .. (gameObject1 and gameObject1.getName and tostring(gameObject1:getName()) or "n/a") ..
        ", id="   .. (gameObject1 and gameObject1.getId   and tostring(gameObject1:getId())   or "n/a") ..
        ", cat="  .. (gameObject1 and gameObject1.getCategory and tostring(gameObject1:getCategory()) or "n/a"))

    if (contact == nil) then
        log("[onContactOnce] WARNING: contact is nil -> return")
        return
    end

    local vehicleGameObject = nil;
    if (gameObject0 ~= nil and gameObject0:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject0;
        log("[onContactOnce] vehicle chosen: go0")
    elseif (gameObject1 ~= nil and gameObject1:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject1;
        log("[onContactOnce] vehicle chosen: go1")
    else
        log("[onContactOnce] WARNING: none is Vehicle -> return")
        return
    end

    local meshModify = vehicleGameObject:getMeshModifyComponent();
    log("[onContactOnce] meshModify=" .. tostring(meshModify) .. ", type=" .. type(meshModify))

    if (meshModify == nil) then
        log("[onContactOnce] WARNING: MeshModifyComponent is nil -> return")
        return;
    end

    -- Get contact position and normal
    local data = contact:getPositionAndNormal();
    log("[onContactOnce] data=" .. tostring(data) .. ", type=" .. type(data))

    -- NOTE: Lua tables are usually 1-based. If your binding is 0-based, keep [0]/[1].
    local contactWorldPos = data[0];
    local contactNormal   = data[1];

    log("[onContactOnce] pos=" .. tostring(contactWorldPos) .. ", normal=" .. tostring(contactNormal))

    -- Use max normal impact as impact strength proxy
    --local impactForce = contact:getContactMaxNormalImpact();
    local impactForce = contact:getNormalSpeed();
    log("[onContactOnce] impactForce=" .. tostring(impactForce))

    log("[onContactOnce] Car-Wall collision! force=" .. tostring(impactForce) .. " at " .. tostring(contactWorldPos))

    -- meshModify:deformAtWorldPositionByForce(contactWorldPos, impactForce, MAX_IMPACT_FOR_FULL_DEFORM, true);
    meshModify:deformAtWorldPositionByForceAndNormal(contactWorldPos, contactNormal, impactForce, MAX_IMPACT_FOR_FULL_DEFORM, false);
    log("[onContactOnce] deformAtWorldPositionByForce done")
    
    -- Rebuild collision only if impact was significant enough to matter
    if impactForce > 20.0 then
        meshModify:rebuildCollision()
    end
end