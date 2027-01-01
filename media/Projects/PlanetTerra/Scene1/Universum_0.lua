module("Universum_0", package.seeall);
-- Scene: Scene1

require("init");

-- =========================================================================
-- Universum_0 Lua controller
--
-- Connects the FutureFighterJet (id 2599276278) to the UniversumComponent
-- AOI detection system. When the fighter enters a planet's atmosphere zone
-- (radius = planet_radius * 2), orbital motion pauses automatically and
-- the reactOnPlanetEntered callback fires. On exit, orbit resumes and
-- reactOnPlanetLeft fires.
-- =========================================================================

FIGHTER_GO_ID = "2599276278";
PLAYER_GO_ID       = "1959649159";
PLANET_MINIMAP_GO_ID = "1527832358";
-- Walkable ship Minerva (Minerva_Exterior = Minerva_16) standing on Eri: own compass marker on the minimap (slot 2)
MINERVA_GO_ID = "2200238187";
MINERVA_COMPASS_INDEX = 2;
-- The Viper stands on Lunos (Viper_0.lua): its own marker there
VIPER_GO_ID = "1524325150";
VIPER_COMPASS_INDEX = 3;

local universumGameObject    = nil;
local universumComp  = nil;
local window = nil;
local landDegreeText = nil;
local playerGo = nil;
local fighterGo = nil;
local planetMinimapGo = nil;
local mainGo = nil;
local landStartButton = nil;

-- Planet name label: a left click on a sun, planet or moon shows its name in the SpeechBubbleComponent of this game object
-- (Surface Label mode: sits on the surface of the clicked body towards the camera, constant size on the screen).
PLANET_LABEL_DURATION = 4.0;
local planetLabel = nil;
local planetLabelMouseWasDown = false;

Universum_0 = {}

local function activatePlayer(planetGameObject)

    local spawnPos   = nil;
    local spawnOrient = Quaternion.IDENTITY;
 
    if fighterGo ~= nil then
        local shipPos    = fighterGo:getPosition();
        local shipOrient = fighterGo:getOrientation();
        -- Deactivate, so that physics are not processed
        fighterGo:getPhysicsActiveComponent():setGhost(true);
        fighterGo:getPhysicsActiveComponent():setGravitySourceCategory("Planets");
        fighterGo:getParticleFxComponent():setActivated(false);
        
        -- Place the player 5 units to the right of the ship and a bit above it, along the planet's radial up.
        -- Attention: this used world Y as up (shipPos.y + 1, right without its y part). On the side of a planet that is sideways or
        -- even down, the player was spawned inside the terrain and fell through the planet.
        local up = Vector3(0.0, 1.0, 0.0);
        if (planetGameObject ~= nil) then
            local fromCentre = shipPos - planetGameObject:getPosition();
            if (fromCentre:isZeroLength() == false) then
                up = fromCentre:normalisedCopy();
            end
        end
        local shipRight = shipOrient:xAxis();
        -- Right along the ground (tangent plane), so the side offset does not push the spawn into or above the terrain
        local tangentRight = shipRight - up * shipRight:dotProduct(up);
        if (tangentRight:isZeroLength() == true) then
            tangentRight = up:perpendicular();
        end
        tangentRight = tangentRight:normalisedCopy();
        -- The ship origin stands ~2 m above the ground, 1.5 m more keeps the player out of a slope beside the ship (and out of the coarse planet collision)
        spawnPos = shipPos + tangentRight * 5.0 + up * 1.5;
        -- Face the same direction as the ship.
        spawnOrient = shipOrient;
    elseif lastContactPos ~= nil and lastContactNorm ~= nil then
        -- Fallback: no ship reference, use contact data directly.
        spawnPos = Vector3(lastContactPos.x + lastContactNorm.x * PLAYER_STAND_HEIGHT, lastContactPos.y + lastContactNorm.y * PLAYER_STAND_HEIGHT, lastContactPos.z + lastContactNorm.z * PLAYER_STAND_HEIGHT);
    else
        log("[Universum_0] landPlayer: no position reference available");
        return;
    end
 
    -- Make player visible and move them to the spawn point.
    playerGo:setVisible(true);
    playerGo:getAreaOfInterestComponent():setActivated(true);
 
    local physComp = playerGo:getPhysicsActiveComponent();
    if physComp ~= nil then
        -- setPosition/setOrientation move both the physics body and the scene node.
        physComp:setActivated(true);
        physComp:setPosition(spawnPos);
        physComp:setOrientation(spawnOrient);
    end
 
    playerGo:getPhysicsActiveComponent():setGravitySourceCategory("Planets");
    playerGo:getInputDeviceComponent():setActivated(true);
    
    AppStateManager:getGameObjectController():activatePlayerController(true, playerGo:getId(), true);
   
    log("[Universum_0] Player spawned beside ship at " .. tostring(spawnPos));
end

Universum_0["connect"] = function(gameObject)
 
    universumGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
 
    universumComp = universumGameObject:getUniversumComponent();
    if universumComp == nil then
        log("[Universum_0] ERROR: UniversumComponent not found on " .. universum_0:getName());
        return;
    end
 
    universumComp:setPlayerGameObjectId(FIGHTER_GO_ID);
    universumComp:setAutoPauseOrbit(true);
    
    fighterGo = AppStateManager:getGameObjectController():getGameObjectFromId(FIGHTER_GO_ID);
    playerGo = AppStateManager:getGameObjectController():getGameObjectFromId(PLAYER_GO_ID);
    playerGo:getPhysicsActiveComponent():setActivated(false);
    
    planetMinimapGo = AppStateManager:getGameObjectController():getGameObjectFromId(PLANET_MINIMAP_GO_ID);
    
    mainGo = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    
    local fadeWindowComponent = universumGameObject:getMyGUIFadeAlphaControllerComponent();
    landStartButton     = universumGameObject:getMyGUIButtonComponentFromName("LandStartButton");
    window                         = universumGameObject:getMyGUIWindowComponent();
    landDegreeText             = universumGameObject:getMyGUITextComponentFromName("LandDegreeText");
    local cannotLandText     = universumGameObject:getMyGUITextComponentFromName("CannotLandText");
 
    -- The click-time caption is now passed in as a parameter by
    -- MyGUIButtonComponent::mouseButtonClick, captured ONCE before any
    -- listener runs - so this and any other script's handler on the same
    -- button all see the same value regardless of execution order or what
    -- another handler changes the caption to in response to this same click.
    planetLabel = universumGameObject:getSpeechBubbleComponent();
    if (planetLabel ~= nil) then
        planetLabel:setSurfaceLabel(true);
        planetLabel:setActivated(false);
    else
        log("[Universum_0] No SpeechBubbleComponent on " .. universumGameObject:getName() .. ", clicked planets show no name.");
    end

    landStartButton:reactOnMouseButtonClick(function(caption)
        log("[Universum_0] button clicked, received caption='" .. tostring(caption) .. "'");
        if caption == "Land" then
            log("[Universum_0] caption matches 'Land' -> requestLanding()");
            universumComp:requestLanding();
        else
            log("[Universum_0] caption does not match 'Land', ignoring");
        end
    end);
 
    universumComp:reactOnPlanetEntered(function(planetGameObject, enteredGameObject)
        planetGameObject  = AppStateManager:getGameObjectController():castGameObject(planetGameObject);
        enteredGameObject = AppStateManager:getGameObjectController():castGameObject(enteredGameObject);
        local attrib = enteredGameObject:getAttributesComponent();
        if attrib ~= nil then
            attrib:changeValueBool("isOnPlanet", true);
        end
        
        log("[Universum] " .. enteredGameObject:getName() .. " entered planet " .. planetGameObject:getName());
    end)
 
    universumComp:reactOnPlanetLeft(function(planetGameObject, enteredGameObject)
        planetGameObject  = AppStateManager:getGameObjectController():castGameObject(planetGameObject);
        enteredGameObject = AppStateManager:getGameObjectController():castGameObject(enteredGameObject);
        
        log("[Universum] " .. enteredGameObject:getName() .. " entered planet " .. planetGameObject:getName());
        window:setWindowCaption("Planet: " .. planetGameObject:getName());
        
        local attrib = enteredGameObject:getAttributesComponent();
        if attrib ~= nil then
            attrib:changeValueBool("isOnPlanet", false);
        end
        
        landStartButton:setCaption("Land");
        
        if fadeWindowComponent ~= nil then
            fadeWindowComponent:setAlpha(0);
            fadeWindowComponent:setActivated(true);
        end
    end)
    
     universumComp:reactOnCannotLand(function(planetGO, shipGO)
        cannotLandText:setActivated(true);
        
        log("[Universum] reactOnCannotLand fired");
    end)
    
    
 
    -- Fired when ship is close enough to land (within landingAltitudeThreshold).
    -- Show "Land" button here, or auto-trigger for testing.
    universumComp:reactOnLanding(function(planetGameObject, shipGameObject)
        cannotLandText:setActivated(false);
        if fadeWindowComponent ~= nil then
            fadeWindowComponent:setAlpha(1);
            fadeWindowComponent:setActivated(true);
        end
        
        log("[Universum] reactOnLanding fired");
    end)
 
    -- Fired when autopilot has fully settled the ship.
    universumComp:reactOnLanded(function(planetGameObject, shipGameObject)
        planetGameObject = AppStateManager:getGameObjectController():castGameObject(planetGameObject);
        shipGameObject = AppStateManager:getGameObjectController():castGameObject(shipGameObject);
        local landedShipGo = fighterGo;
        if (shipGameObject:getId() == FIGHTER_GO_ID) then
            log("[Universum] reactOnLanded fired -- spawning player");
            activatePlayer(planetGameObject);
        else
            -- Walkable ship (Minerva, MinervaFlight.lua): the character stays on the pilot seat and stands up with USE
            log("[Universum] reactOnLanded fired -- " .. shipGameObject:getName() .. " landed, pilot stays seated");
            landedShipGo = shipGameObject;
        end
        fadeWindowComponent:setAlpha(0);
        fadeWindowComponent:setActivated(true);
        
        planetMinimapGo:getPlanetMinimapComponent():setPlanetId(planetGameObject:getId());
        planetMinimapGo:getPlanetMinimapComponent():setTargetId(playerGo:getId());
        planetMinimapGo:getPlanetMinimapComponent():setCompassGameObjectId(0, landedShipGo:getId());
        
        planetMinimapGo:getPlanetMinimapComponent():setCompassToolTipText(0, "Spaceship");
        
        -- The Minerva stands on Eri: its own marker, unless it is the ship that just landed (then slot 0 shows it already)
        local minimapComp = planetMinimapGo:getPlanetMinimapComponent();
        if (minimapComp:getCompassObjectCount() < VIPER_COMPASS_INDEX + 1) then
            minimapComp:setCompassObjectCount(VIPER_COMPASS_INDEX + 1);
        end
        if (planetGameObject:getName() == "Eri" and landedShipGo:getId() ~= MINERVA_GO_ID) then
            minimapComp:setCompassGameObjectId(MINERVA_COMPASS_INDEX, MINERVA_GO_ID);
            minimapComp:setCompassImage(MINERVA_COMPASS_INDEX, "CompassGold.png");
            minimapComp:setCompassToolTipText(MINERVA_COMPASS_INDEX, "Minerva");
        else
            minimapComp:setCompassGameObjectId(MINERVA_COMPASS_INDEX, "0");
        end
        if (planetGameObject:getName() == "Lunos") then
            minimapComp:setCompassGameObjectId(VIPER_COMPASS_INDEX, VIPER_GO_ID);
            minimapComp:setCompassImage(VIPER_COMPASS_INDEX, "MarkerPointOfInterest.png");
            minimapComp:setCompassToolTipText(VIPER_COMPASS_INDEX, "Viper");
        else
            minimapComp:setCompassGameObjectId(VIPER_COMPASS_INDEX, "0");
        end
        
         if (planetGameObject:getName() == "Corba") then
            -- Quester
            planetMinimapGo:getPlanetMinimapComponent():setCompassGameObjectId(1, "1033683321");
            planetMinimapGo:getPlanetMinimapComponent():setCompassToolTipText(1, "Quest: Go to Alfred, he needs help.");
        elseif (planetGameObject:getName() == "Eri") then
            -- Dungeon
            planetMinimapGo:getPlanetMinimapComponent():setCompassGameObjectId(1, "3288953531");
            local hasQuest = mainGo:getAttributesComponentFromName("Quest1"):getAttributeValueBool2("BringStoneTable");
            if (hasQuest) then
               planetMinimapGo:getPlanetMinimapComponent():setCompassToolTipText(1, "Quest: Find relict");
            end
        end
        
        planetMinimapGo:getPlanetMinimapComponent():setActivated(true);
        
        mainGo:getSimpleSoundComponentFromName("FlyMusic"):setActivated(false);
    end)
 
end

Universum_0["disconnect"] = function()
    AppStateManager:getGameObjectController():undoAll();
end

-- Left click (rising edge) on a sun, planet or moon: shows its name as surface label for PLANET_LABEL_DURATION seconds.
local function updatePlanetLabel()
    if (planetLabel == nil) then
        return;
    end

    local mouseState = InputDeviceCore:getMouse():getMouseState();
    local isDown = mouseState:buttonDown(Mouse.MB_LEFT);
    local pressed = (isDown == true and planetLabelMouseWasDown == false);
    planetLabelMouseWasDown = isDown;
    if (pressed == false) then
        return;
    end

    local body = universumComp:getCelestialBodyAtScreenPosition(mouseState.X.abs, mouseState.Y.abs);
    if (body == nil) then
        return;
    end
    body = AppStateManager:getGameObjectController():castGameObject(body);

    planetLabel:setActivated(false);
    planetLabel:setSurfaceTargetId(body:getId());
    planetLabel:setSurfaceRadius(universumComp:getCelestialBodyRadius(body));
    planetLabel:setCaptionCount(1);
    planetLabel:setCaption(body:getName());
    planetLabel:setSpeechDuration(PLANET_LABEL_DURATION);
    planetLabel:setActivated(true);
end

Universum_0["update"] = function(dt)
   if (window:isActivated() == true) then
       landDegreeText:setCaption("Landing Degree: " .. universumComp:getCurrentLandingPlanetGradient());
   end

   updatePlanetLabel();
end

-- No per-frame logic needed here -- the UniversumComponent handles
-- orbital motion, far-clip adaptation, and sun steering in its own update().