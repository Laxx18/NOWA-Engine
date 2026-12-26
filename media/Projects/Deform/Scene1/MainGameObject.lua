module("MainGameObject", package.seeall);
-- Scene: Scene1

require("init");

mainGameObject = nil;

MainGameObject = {}

local MIN_IMPACT_FOR_DEFORM = 5.0;     -- ignore very light touches
local MAX_IMPACT_FOR_FULL_DEFORM = 30.0;
local forceToCreateMesh = 5.0;

MainGameObject["connect"] = function(gameObject)
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local vehicles = AppStateManager:getGameObjectController():getGameObjectsFromCategory("Vehicle");
    for key, vehicleGameObject in pairs(vehicles) do
        local meshModify = vehicleGameObject:getMeshModifyComponent();
        if meshModify ~= nil then
            -- Configure brush for collision deformation
            meshModify:setBrushMode("Push");       -- push vertices inward on impact
            --meshModify:setBrushSize(1);           -- adjust to car mesh scale
            --meshModify:setBrushIntensity(0.6);      -- base intensity (scaled by force)
            meshModify:setBrushSize(2.0);   -- cuts 2 units deep — more vertices crushed per contact
            meshModify:setBrushIntensity(0.8);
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

MainGameObject["onContact"] = function(gameObject0, gameObject1, contact)
    log("[onContactOnce] called")

    gameObject0 = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    gameObject1 = AppStateManager:getGameObjectController():castGameObject(gameObject1);
    
    if (contact == nil) then
        log("[onContactOnce] WARNING: contact is nil -> return")
        return
    end

    local vehicleGameObject = nil;
    if (gameObject0 ~= nil and gameObject0:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject0;
    elseif (gameObject1 ~= nil and gameObject1:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject1;
    else
        log("[onContactOnce] WARNING: none is Vehicle -> return")
        return
    end

    local meshModify = vehicleGameObject:getMeshModifyComponent();

    if (meshModify == nil) then
        log("[onContactOnce] WARNING: MeshModifyComponent is nil -> return")
        return;
    end

    -- Get contact position and normal
    local data = contact:getPositionAndNormal();

    -- NOTE: Lua tables are usually 1-based. If your binding is 0-based, keep [0]/[1].
    local contactWorldPos = data[0];
    local contactNormal   = data[1];


    -- Use max normal impact as impact strength proxy
    --local impactForce = contact:getContactMaxNormalImpact();
    local impactForce = contact:getNormalSpeed();

    --meshModify:deformAtWorldPositionByForce(contactWorldPos, impactForce, MAX_IMPACT_FOR_FULL_DEFORM, true);
    
    -- In onContactOnce — deformation automatically stops at 70%
    meshModify:deformAtWorldPositionByForceAndNormal(contactWorldPos, contactNormal, impactForce, MAX_IMPACT_FOR_FULL_DEFORM, false);
    log("[onContactOnce] deformAtWorldPositionByForce done")
    
    -- Rebuild collision only if impact was significant enough to matter
    if impactForce > 20.0 then
        meshModify:rebuildCollision()
        log("Vehicle rebuilding collision");
    end
    
    -- React to damage level
    local damage = meshModify:getCurrentDamage();
    if damage > 0.5 then
        log("Vehicle heavily damaged: " .. tostring(damage * 100) .. "%")
    end
end

MainGameObject["onScrapPressContact"] = function(gameObject0, gameObject1, contact)
    gameObject0 = AppStateManager:getGameObjectController():castGameObject(gameObject0);
    gameObject1 = AppStateManager:getGameObjectController():castGameObject(gameObject1);

    if (contact == nil) then return end

    local vehicleGameObject = nil;
    if (gameObject0 ~= nil and gameObject0:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject0;
    elseif (gameObject1 ~= nil and gameObject1:getCategory() == "Vehicle") then
        vehicleGameObject = gameObject1;
    else
        return
    end

    local meshModify = vehicleGameObject:getMeshModifyComponent();
    if (meshModify == nil) then return end

    local data = contact:getPositionAndNormal();
    local contactWorldPos = data[0];
    local contactNormal = data[1];

    local impactForce = contact:getNormalSpeed();
    forceToCreateMesh = forceToCreateMesh + math.abs(impactForce);
    
     log("forceToCreateMesh: " .. tostring(forceToCreateMesh))
    --local impactForce = 5.0;

    -- crushPlaneOffset is now computed internally in C++ in local space
    -- just pass 0 — the real offset is derived from worldPos inside crushAtWorldPosition
    meshModify:crushAtWorldPosition(contactWorldPos, contactNormal);

    -- Directional dent for surface detail
    meshModify:deformAtWorldPositionByForceAndNormal(contactWorldPos, contactNormal, impactForce, MAX_IMPACT_FOR_FULL_DEFORM, false);

    if (forceToCreateMesh >= 2.0) then
        forceToCreateMesh = 0.0;
        meshModify:rebuildCollision();
         log("rebuildCollision: ")
    end
end