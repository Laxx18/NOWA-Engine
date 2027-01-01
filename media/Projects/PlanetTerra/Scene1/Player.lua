module("Player", package.seeall);
-- Scene: Scene1

require("init");

local playerGo = nil;
local areaOfInterestComp = nil;
local planetMinimapGo = nil;
local mainGo = nil;
local inputDeviceComp = nil;
local flashLightComp = nil;
local toggleFlashLight = false;
local playerController = nil;
local animationBlender = nil;
local stickGo = nil;
local stickVisible = true;

-- The cudgel in Lax's right hand (TagPointComponent "StickInHand" on the player).
local STICK_GO_ID = "1924033038";
-- Swing values as in PrehistoricLax.lua: the punch clip on the upper body, the legs keep walking.
local ATTACK_OVERLAY_BONE = "Boy 1 Spine";
local ATTACK_BLEND_IN = 0.08;
local ATTACK_SPEED = 1.0;
-- How much of the spine chain the punch owns and how far it reaches into pelvis and legs (the body leans into the swing).
local ATTACK_CHAIN_INFLUENCE = 1.0;
local ATTACK_BODY_INFLUENCE = 0.3;

-- Wind streaks behind Lax at full speed, like with the speed shoes in PrehistoricLax.lua (ParticleFxComponent "SpeedWind" on the player).
-- One table instead of single locals because of the Lua 5.1 upvalue limit.
local SpeedWind =
{
    particle = nil,
    isActive = false,
    -- Set by reactOnAccelerationChanged: the speed ramp has reached the top speed.
    isAtTopSpeed = false,
    -- The ramp counts as through at this share of the top speed.
    RAMP_FACTOR = 0.98,
    -- Real movement is needed as well: above this share of the max speed the wind starts, below the lower one it stops again.
    START_FACTOR = 0.8,
    STOP_FACTOR = 0.6
};

-- Standing still: the camera comes closer and can be tilted up and down (camera keys W / S, right stick). Turning Lax on the spot
-- swings it around him. As soon as he walks again, it goes back to the normal occlusion camera values of the scene.
local IdleCamera =
{
    component = nil,
    -- The values of the scene, read in connect.
    walkOffset = nil,
    walkLookAt = nil,
    walkSpringLength = 3,
    -- Distance to the look at point while standing, and the height of that point (about the head).
    distance = 2.6,
    lookAtHeight = 1.3,
    -- Tilt in degrees: 0 = level behind him, positive = from above, negative = looking up into the sky.
    pitch = 15,
    defaultPitch = 15,
    minPitch = -75,
    -- Looking up the camera sinks to this height above his feet (reached at skyLowPitch degrees), and the look at point rises into the sky.
    skyCameraHeight = 0.8,
    skyLowPitch = -30,
    maxPitch = 70,
    pitchSpeed = 70,
    -- He must stand this long before the camera comes closer.
    delay = 0.4,
    -- How fast the camera moves between both modes (share per second).
    blendSpeed = 3,
    -- Above this speed he counts as moving, even without a key (e.g. sliding down).
    moveSpeed = 1.5,
    idleTime = 0,
    blend = 0,
    lastBlend = -1,
    lastPitch = -1000
};

PLANET_MINIMAP_GO_ID = "1527832358";

-- The Viper on Lunos (Viper_0.lua). Next to it the button shows "Start", E / controller B gets Lax out again while the car stands.
-- One table because of the Lua 5.1 upvalue limit.
local Vehicle =
{
    GO_ID = "1524325150",
    go = nil,
    -- The car must stand (Lax's wish: slower than this in m/s), before he can get out.
    exitMaxSpeed = 0.1,
    -- Where Lax stands after getting out: this far to the left of the car (driver side) and this high above its bottom.
    exitSide = 2.2,
    exitUp = 0.5,
    -- Lax stands next to the car (area of interest) and the button shows "Start".
    near = false
};

-- Digging with Lax on planets with a PlanetDigComponent (e.g. Caveon): R digs a hole in front of his feet, X (cower) fills ground
-- in again. Held down it repeats. I (inventory) puts Lax at the next cave entrance (test aid, the entrances are also written to the log).
-- One table because of the Lua 5.1 upvalue limit.
local Dig =
{
    -- All planets with a PlanetDigComponent, found in connect.
    planets = {},
    -- The sphere: this far in front of Lax, its centre this far below his feet, this big. One dig is radius - depth deep
    -- and ends forward - radius in front of his feet, so he does not fall into his own hole.
    forward = 2.0,
    depth = 0.2,
    radius = 1.2,
    -- Filled ground: sphere centre this far above his feet.
    fillHeight = 0.6,
    -- Seconds between two digs while the key is held.
    repeatTime = 0.5,
    -- Index of the cave entrance the next I press jumps to.
    nextCave = 0
};

Player = {}

Player["connect"] = function(gameObject)
    playerGo = AppStateManager:getGameObjectController():castGameObject(gameObject);
    inputDeviceComp = playerGo:getInputDeviceComponent();
    stickGo = AppStateManager:getGameObjectController():getGameObjectFromId(STICK_GO_ID);
    setupLaxAnimations();
    setupSpeedWind();
    setupIdleCamera();
    setupJumpDiag();
    setupDig();
    local flashLightGo = AppStateManager:getGameObjectController():getGameObjectFromId("2467979983");
    flashLightGo:setVisible(toggleFlashLight);
    flashLightComp = flashLightGo:getLightSpotComponent();
    flashLightComp:setActivated(toggleFlashLight);
    
    local universumGameObject = AppStateManager:getGameObjectController():getGameObjectFromId("1061997306");
    local universumComponent = universumGameObject:getUniversumComponent();
    
    local fadeWindowComponent = universumGameObject:getMyGUIFadeAlphaControllerComponent();
    local landStartButton = universumGameObject:getMyGUIButtonComponentFromName("LandStartButton");
    
    local fighterGo = AppStateManager:getGameObjectController():getGameObjectFromId("2599276278");
    
    planetMinimapGo = AppStateManager:getGameObjectController():getGameObjectFromId(PLANET_MINIMAP_GO_ID);
    mainGo = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);

    Vehicle.go = AppStateManager:getGameObjectController():getGameObjectFromId(Vehicle.GO_ID);
    Vehicle.near = false;
    _G.ViperDriven = false;
 
    -- The click-time caption is now passed in as a parameter by
    -- MyGUIButtonComponent::mouseButtonClick, captured ONCE before any
    -- listener runs - so this and Universum_0.lua's handler on the same
    -- button both see the same value regardless of execution order or what
    -- the other handler changes the caption to in response to this same click.
    landStartButton:reactOnMouseButtonClick(function(caption)
        log("[Player] button clicked, received caption='" .. tostring(caption) .. "'");
        if caption == "Take Off" then
            log("[Player] caption matches 'Take Off' -> requestTakeoff()");
            landStartButton:setCaption("Land");
            AppStateManager:getGameObjectController():activatePlayerController(true, fighterGo:getId(), true);
            universumComponent:requestTakeoff();
            fighterGo:getPhysicsActiveComponent():setGravitySourceCategory("");
            fighterGo:getInputDeviceComponent():setActivated(true);
            fighterGo:getPhysicsActiveComponent():setActivated(true);
            fighterGo:getParticleFxComponent():setActivated(true);
            playerGo:setVisible(false);
            playerGo:getPhysicsActiveComponent():setActivated(false);
            
            planetMinimapGo:getPlanetMinimapComponent():setCompassGameObjectId(0, "0");
            planetMinimapGo:getPlanetMinimapComponent():setCompassGameObjectId(1, "0");
            planetMinimapGo:getPlanetMinimapComponent():setActivated(false);
            
            --mainGo:getSimpleSoundComponentFromName("FlyMusic"):setActivated(true);
        elseif caption == "Start" then
            log("[Player] caption matches 'Start' -> enterVehicle()");
            enterVehicle(fadeWindowComponent);
        else
            log("[Player] caption does not match 'Take Off', ignoring");
        end
    end);
    
    areaOfInterestComp = playerGo:getAreaOfInterestComponent();
    areaOfInterestComp:reactOnEnter(function(otherGameObject) 
        otherGameObject = AppStateManager:getGameObjectController():castGameObject(otherGameObject);
        log("[Player] AOI enter: " .. otherGameObject:getName() .. " category " .. otherGameObject:getCategory());
        if (otherGameObject:getCategory() == "Spaceship") then
             if (fadeWindowComponent:getAlpha() ~= 1) then
                fadeWindowComponent:setAlpha(1);
                fadeWindowComponent:setActivated(true);
            end
            landStartButton:setCaption("Take Off");
        elseif (otherGameObject:getId() == Vehicle.GO_ID) then
            -- Only on foot: while driving, the hidden Lax stays where he got in
            if (true == playerGo:isVisible() and false == _G.ViperDriven) then
                Vehicle.near = true;
                if (fadeWindowComponent:getAlpha() ~= 1) then
                    fadeWindowComponent:setAlpha(1);
                    fadeWindowComponent:setActivated(true);
                end
                landStartButton:setCaption("Start");
            end
        elseif (otherGameObject:getCategory() == "Quester") then
            log("->hier in quester");
            local eventData = {};
            eventData["inArea"] = true;
            eventData["playerId"] = playerGo:getId();
            AppStateManager:getScriptEventManager():queueEvent(EventType.QuesterFoundEvent, eventData);
        end
    end);
    
    areaOfInterestComp:reactOnLeave(function(otherGameObject) 
        otherGameObject = AppStateManager:getGameObjectController():castGameObject(otherGameObject);
        log("[Player] AOI leave: " .. otherGameObject:getName() .. " category " .. otherGameObject:getCategory());
        if (otherGameObject:getCategory() == "Spaceship") then
            fadeWindowComponent:setAlpha(0);
            fadeWindowComponent:setActivated(true);
        elseif (otherGameObject:getId() == Vehicle.GO_ID) then
            if (true == Vehicle.near) then
                Vehicle.near = false;
                fadeWindowComponent:setAlpha(0);
                fadeWindowComponent:setActivated(true);
            end
        elseif (otherGameObject:getCategory() == "Quester") then
            local eventData = {};
            eventData["inArea"] = false;
            eventData["playerId"] = "0";
            AppStateManager:getScriptEventManager():queueEvent(EventType.QuesterFoundEvent, eventData);
            log("->quester raus");
        end
    end);
    
end

-- Same clip setup as PrehistoricLax.lua: the component registers the locomotion clips from its attributes, the rest is registered here.
function setupLaxAnimations()
    playerController = playerGo:getPlayerControllerJumpNRunComponent();
    animationBlender = playerController:getAnimationBlender();

    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Boy 1 Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Boy 1 Idle Turn Left");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_3, "Boy 1 Idle Turn Right");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Boy 1 Walk");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_SOUTH, "Boy 1 Walk Backwards");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_WEST, "Boy 1 Walk Turn Left");
    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_EAST, "Boy 1 Walk Turn Right");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Boy 1 Jump Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_WALK, "Boy 1 Jump Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_HIGH_JUMP_END, "Boy 1 Get Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Boy 1 Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Boy 1 Damage");
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, "Boy 1 Run");
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Boy 1 Punch");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Boy 1 Damage");
    animationBlender:registerAnimation(AnimationBlender.ANIM_SALTO, "Boy 1 Air Flip");
    animationBlender:registerAnimation(AnimationBlender.ANIM_DUCK, "Boy 1 Idle Pick Up Item");

    -- The punch runs at its own speed and weighting.
    animationBlender:setOverlaySpeed(ATTACK_SPEED);
    animationBlender:setOverlayInfluence(ATTACK_CHAIN_INFLUENCE, ATTACK_BODY_INFLUENCE);

    -- The attack key swings the cudgel. There is nothing to hit on the planets yet, so it is only the animation.
    playerController:setActionKey(NOWA_A_ATTACK_1);
    playerController:reactOnActionPressed(function(otherGameObject)
        if (false == playerController:isInState("WalkingStateJumpNRun")) then
            do return end;
        end
        -- One swing at a time, it always finishes.
        if (true == animationBlender:isOverlayAnimationActive()) then
            do return end;
        end
        animationBlender:setOverlaySpeed(ATTACK_SPEED);
        animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_ATTACK_1, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
    end);
end

function setupSpeedWind()
    SpeedWind.particle = playerGo:getParticleFxComponentFromName("SpeedWind");
    SpeedWind.isActive = false;
    SpeedWind.isAtTopSpeed = false;
    if (nil ~= SpeedWind.particle) then
        SpeedWind.particle:setActivated(false);
    end
    playerController:reactOnAccelerationChanged(function(tempSpeed, topSpeed)
        SpeedWind.isAtTopSpeed = tempSpeed >= topSpeed * SpeedWind.RAMP_FACTOR;
    end);
end

-- Switched only on a change, so the particle effect is not restarted every frame.
function updateSpeedWind()
    if (nil == SpeedWind.particle) then
        do return end;
    end

    local shouldBlow = false;
    if (true == playerController:getUseAcceleration() and true == SpeedWind.isAtTopSpeed and true == playerGo:isVisible()) then
        local physicsActiveComponent = playerGo:getPhysicsActiveComponent();
        local speed = physicsActiveComponent:getVelocity():length();
        local maxSpeed = physicsActiveComponent:getMaxSpeed();

        if (true == SpeedWind.isActive) then
            shouldBlow = speed >= maxSpeed * SpeedWind.STOP_FACTOR;
        else
            shouldBlow = speed >= maxSpeed * SpeedWind.START_FACTOR;
        end
    end

    if (shouldBlow ~= SpeedWind.isActive) then
        SpeedWind.isActive = shouldBlow;
        SpeedWind.particle:setActivated(shouldBlow);
    end
end

function setupIdleCamera()
    IdleCamera.component = playerGo:getCameraBehaviorThirdPersonOcclusionComponent();
    if (nil == IdleCamera.component) then
        do return end;
    end
    IdleCamera.walkOffset = IdleCamera.component:getOffsetPosition();
    IdleCamera.walkLookAt = IdleCamera.component:getLookAtOffset();
    IdleCamera.walkSpringLength = IdleCamera.component:getSpringLength();
    IdleCamera.idleTime = 0;
    IdleCamera.blend = 0;
    IdleCamera.lastBlend = -1;
    IdleCamera.pitch = IdleCamera.defaultPitch;
end

function updateIdleCamera(dt)
    if (nil == IdleCamera.component or false == playerGo:isVisible()) then
        do return end;
    end

    local moving = false;
    if (false == inputDeviceComp:isDeviceLocked()) then
        moving = true == inputDeviceComp:isActionDown(NOWA_A_UP) or true == inputDeviceComp:isActionDown(NOWA_A_DOWN) or true == inputDeviceComp:isActionDown(NOWA_A_JUMP);
    end
    if (false == moving and playerGo:getPhysicsActiveComponent():getVelocity():length() > IdleCamera.moveSpeed) then
        moving = true;
    end

    if (true == moving) then
        IdleCamera.idleTime = 0;
    else
        IdleCamera.idleTime = IdleCamera.idleTime + dt;
    end

    local target = 0;
    if (IdleCamera.idleTime >= IdleCamera.delay) then
        target = 1;
    end
    IdleCamera.blend = IdleCamera.blend + (target - IdleCamera.blend) * math.min(1, dt * IdleCamera.blendSpeed);
    if (math.abs(target - IdleCamera.blend) < 0.001) then
        IdleCamera.blend = target;
    end

    -- Tilting only while standing. Camera forward (W / right stick up) looks up, so the camera goes down.
    if (1 == target and false == inputDeviceComp:isDeviceLocked()) then
        if (true == inputDeviceComp:isActionDown(NOWA_A_CAMERA_FORWARD)) then
            IdleCamera.pitch = math.max(IdleCamera.minPitch, IdleCamera.pitch - IdleCamera.pitchSpeed * dt);
        elseif (true == inputDeviceComp:isActionDown(NOWA_A_CAMERA_BACKWARD)) then
            IdleCamera.pitch = math.min(IdleCamera.maxPitch, IdleCamera.pitch + IdleCamera.pitchSpeed * dt);
        end
    elseif (0 == IdleCamera.blend) then
        IdleCamera.pitch = IdleCamera.defaultPitch;
    end

    -- Nothing changed: no setters.
    if (IdleCamera.blend == IdleCamera.lastBlend and IdleCamera.pitch == IdleCamera.lastPitch) then
        do return end;
    end
    IdleCamera.lastBlend = IdleCamera.blend;
    IdleCamera.lastPitch = IdleCamera.pitch;

    local b = IdleCamera.blend;
    -- Offset in the camera's right / up / back axes, around the look at point.
    local idleY = 0;
    local idleZ = IdleCamera.distance;
    local idleLookAtHeight = IdleCamera.lookAtHeight;
    if (IdleCamera.pitch >= 0) then
        local radians = math.rad(IdleCamera.pitch);
        idleY = IdleCamera.distance * math.sin(radians);
        idleZ = IdleCamera.distance * math.cos(radians);
    else
        -- Looking up: the camera stays behind him and goes down to about his hips, the look at point goes up above him, so the view
        -- tilts up into the sky. A negative offset y tells the occlusion camera that it may sit below the look at point.
        local sink = math.min(1, IdleCamera.pitch / IdleCamera.skyLowPitch);
        local cameraHeight = IdleCamera.lookAtHeight + (IdleCamera.skyCameraHeight - IdleCamera.lookAtHeight) * sink;
        local rise = IdleCamera.distance * math.tan(math.rad(-IdleCamera.pitch));
        idleLookAtHeight = cameraHeight + rise;
        idleY = -rise;
    end
    local walkOffset = IdleCamera.walkOffset;
    local walkLookAt = IdleCamera.walkLookAt;

    IdleCamera.component:setOffsetPosition(Vector3(walkOffset.x * (1 - b), walkOffset.y + (idleY - walkOffset.y) * b, walkOffset.z + (idleZ - walkOffset.z) * b));
    IdleCamera.component:setLookAtOffset(Vector3(walkLookAt.x * (1 - b), walkLookAt.y + (idleLookAtHeight - walkLookAt.y) * b, walkLookAt.z * (1 - b)));
    IdleCamera.component:setSpringLength(IdleCamera.walkSpringLength * (1 - b));
end

-- Diagnosis of the jump on the planet: logs for a moment after each jump how high the walking state thinks Lax is above the ground
-- (the walking state counts him as in the air above 0.4) and what the ground rays hit. One table because of the Lua 5.1 upvalue limit.
local JumpDiag =
{
    timer = -1,
    duration = 1.5,
    interval = 0.1,
    nextLog = 0
};

function setupJumpDiag()
    playerController:reactOnJump(function(jumpCount)
        JumpDiag.timer = 0;
        JumpDiag.nextLog = 0;
        log("[JumpDiag] jump " .. tostring(jumpCount));
    end);
    playerController:reactOnLand(function(fallTime)
        log("[JumpDiag] land, fallTime " .. tostring(fallTime));
    end);
end

function updateJumpDiag(dt)
    if (JumpDiag.timer < 0) then
        do return end;
    end
    JumpDiag.timer = JumpDiag.timer + dt;
    if (JumpDiag.timer >= JumpDiag.nextLog) then
        JumpDiag.nextLog = JumpDiag.nextLog + JumpDiag.interval;
        local below = playerController:getHitGameObjectBelow();
        local belowName = "nil";
        if (nil ~= below) then
            belowName = below:getName();
        end
        local heightAboveGround = playerController:getHeight() - playerGo:getBottomOffset().y;
        log("[JumpDiag] t " .. string.format("%.2f", JumpDiag.timer) .. " height " .. string.format("%.2f", playerController:getHeight()) .. " bottomOffsetY " .. string.format("%.2f", playerGo:getBottomOffset().y)
            .. " aboveGround " .. string.format("%.2f", heightAboveGround) .. " below " .. belowName .. " speed " .. string.format("%.2f", playerGo:getPhysicsActiveComponent():getVelocity():length()));
    end
    if (JumpDiag.timer >= JumpDiag.duration) then
        JumpDiag.timer = -1;
    end
end

function setupDig()
    Dig.planets = {};
    -- Attention: the table from C++ starts at index 0, so pairs().
    local planets = AppStateManager:getGameObjectController():getGameObjectsFromComponent("PlanetDigComponent");
    for key, object in pairs(planets) do
        local planetGo = AppStateManager:getGameObjectController():castGameObject(object);
        table.insert(Dig.planets, planetGo);
    end
end

-- The PlanetDigComponent of the planet Lax stands on (the nearest planet centre).
function findDigComponent()
    local playerPosition = playerGo:getPosition();
    local bestComponent = nil;
    local bestDistance = math.huge;
    for i = 1, #Dig.planets do
        local planetGo = Dig.planets[i];
        local distance = planetGo:getPosition():distance(playerPosition);
        if (distance < bestDistance) then
            bestDistance = distance;
            bestComponent = planetGo:getPlanetDigComponent();
        end
    end
    return bestComponent;
end

-- All cave entrances of the planet into the log.
function logCaveEntrances(planetGo)
    local caveComponent = planetGo:getPlanetCaveComponent();
    if (nil == caveComponent) then
        do return end;
    end
    local count = caveComponent:getGeneratedCaveCount();
    log("[Player] " .. planetGo:getName() .. ": " .. tostring(count) .. " caves");
    for i = 0, count - 1 do
        log("[Player]   cave " .. tostring(i) .. " entrance " .. tostring(caveComponent:getEntrancePosition(i)));
    end
end

-- Puts Lax at the next cave entrance of the nearest planet with caves (one time position change, test aid).
function jumpToNextCave()
    local playerPosition = playerGo:getPosition();
    local bestPlanet = nil;
    local bestDistance = math.huge;
    for i = 1, #Dig.planets do
        local planetGo = Dig.planets[i];
        local caveComponent = planetGo:getPlanetCaveComponent();
        if (nil ~= caveComponent and caveComponent:getGeneratedCaveCount() > 0) then
            local distance = planetGo:getPosition():distance(playerPosition);
            if (distance < bestDistance) then
                bestDistance = distance;
                bestPlanet = planetGo;
            end
        end
    end
    if (nil == bestPlanet) then
        log("[Player] no generated caves (caves are only built while simulating, near the planet)");
        do return end;
    end

    logCaveEntrances(bestPlanet);
    local caveComponent = bestPlanet:getPlanetCaveComponent();
    local count = caveComponent:getGeneratedCaveCount();
    if (Dig.nextCave >= count) then
        Dig.nextCave = 0;
    end
    local entrance = caveComponent:getEntrancePosition(Dig.nextCave);
    local up = entrance - bestPlanet:getPosition();
    up:normalise();
    local physicsComponent = playerGo:getPhysicsActiveComponent();
    physicsComponent:setVelocity(Vector3.ZERO);
    physicsComponent:setPosition(entrance + up * 1.2);
    log("[Player] jumped to cave " .. tostring(Dig.nextCave) .. " of " .. bestPlanet:getName());
    Dig.nextCave = Dig.nextCave + 1;
end

function updateDig(dt)
    if (0 == #Dig.planets or false == playerGo:isVisible() or true == inputDeviceComp:isDeviceLocked()) then
        do return end;
    end
    if (true == inputDeviceComp:isActionDownPressed(NOWA_A_INVENTORY, dt, 0.5)) then
        jumpToNextCave();
        do return end;
    end
    local dig = inputDeviceComp:isActionDownPressed(NOWA_A_RELOAD, dt, Dig.repeatTime);
    local fill = false;
    if (false == dig) then
        fill = inputDeviceComp:isActionDownPressed(NOWA_A_COWER, dt, Dig.repeatTime);
    end
    if (false == dig and false == fill) then
        do return end;
    end

    local digComponent = findDigComponent();
    if (nil == digComponent) then
        do return end;
    end

    -- Up is the planet's up (gravity), forward the direction Lax looks at.
    local up = playerGo:getPhysicsActiveComponent():getUp();
    local forward = playerGo:getOrientation() * playerGo:getDefaultDirection();
    local centre = playerGo:getPosition() + forward * Dig.forward - up * Dig.depth;
    local changed = false;
    if (true == dig) then
        changed = digComponent:dig(centre, Dig.radius);
    else
        -- Filled ground piles up a little above his feet
        changed = digComponent:fill(centre + up * (Dig.depth + Dig.fillHeight), Dig.radius);
    end

    -- The swing doubles as the dig gesture
    if (true == changed and false == animationBlender:isOverlayAnimationActive()) then
        animationBlender:setOverlaySpeed(ATTACK_SPEED);
        animationBlender:setOverlayAnimationForBoneChain1(AnimationBlender.ANIM_ATTACK_1, ATTACK_OVERLAY_BONE, ATTACK_BLEND_IN, false);
    end
end

-- Lax gets into the Viper: he is hidden, the car gets the controls and the camera, the minimap follows the car.
function enterVehicle(fadeWindowComponent)
    if (nil == Vehicle.go or true == _G.ViperDriven or false == playerGo:isVisible()) then
        do return end;
    end
    _G.ViperDriven = true;
    Vehicle.near = false;
    fadeWindowComponent:setAlpha(0);
    fadeWindowComponent:setActivated(true);

    AppStateManager:getGameObjectController():activatePlayerController(true, Vehicle.go:getId(), true);
    Vehicle.go:getInputDeviceComponent():setActivated(true);
    playerGo:setVisible(false);
    playerGo:getPhysicsActiveComponent():setActivated(false);

    if (nil ~= planetMinimapGo) then
        planetMinimapGo:getPlanetMinimapComponent():setTargetId(Vehicle.go:getId());
    end
end

-- Lax gets out on the driver side (one time position change) and has the controls again.
function exitVehicle()
    local vehiclePhysics = Vehicle.go:getPhysicsActiveVehicleComponentV2();
    local orientation = vehiclePhysics:getOrientation();
    local left = orientation * Vector3(-1, 0, 0);
    local up = orientation * Vector3(0, 1, 0);
    local exitPosition = vehiclePhysics:getPosition() + left * Vehicle.exitSide + up * Vehicle.exitUp;

    _G.ViperDriven = false;
    Vehicle.go:getInputDeviceComponent():setActivated(false);

    local physicsComponent = playerGo:getPhysicsActiveComponent();
    physicsComponent:setActivated(true);
    physicsComponent:setVelocity(Vector3.ZERO);
    physicsComponent:setPosition(exitPosition);
    playerGo:setVisible(true);
    AppStateManager:getGameObjectController():activatePlayerController(true, playerGo:getId(), true);

    if (nil ~= planetMinimapGo) then
        planetMinimapGo:getPlanetMinimapComponent():setTargetId(playerGo:getId());
    end
    log("[Player] got out of the Viper");
end

-- While driving: E / controller B (action) gets Lax out, but only while the car stands.
function updateVehicle(dt)
    if (false == _G.ViperDriven or nil == Vehicle.go) then
        do return end;
    end
    local vehicleInput = Vehicle.go:getInputDeviceComponent();
    if (true == vehicleInput:isDeviceLocked()) then
        do return end;
    end
    if (false == vehicleInput:isActionDownPressed(NOWA_A_ACTION, dt, 0.3)) then
        do return end;
    end
    local speed = Vehicle.go:getPhysicsActiveVehicleComponentV2():getVelocity():length();
    if (speed < Vehicle.exitMaxSpeed) then
        exitVehicle();
    else
        log("[Player] the Viper still moves (" .. string.format("%.2f", speed) .. " m/s), cannot get out");
    end
end

-- The cudgel hangs on Lax's hand bone but is its own game object, so it is hidden with him (e.g. while he sits in the ship).
function updateStickVisibility()
    if (nil == stickGo) then
        do return end;
    end
    local visible = playerGo:isVisible();
    if (visible ~= stickVisible) then
        stickVisible = visible;
        stickGo:setVisible(visible);
    end
end

Player["update"] = function(dt)
    updateStickVisibility();
    updateSpeedWind();
    updateIdleCamera(dt);
    updateJumpDiag(dt);
    updateDig(dt);
    updateVehicle(dt);

    if (inputDeviceComp:isDeviceLocked() == false) then
        if inputDeviceComp:isActionDownPressed(NOWA_A_FLASH_LIGHT, dt, 0.2) then
           toggleFlashLight = not toggleFlashLight;
           flashLightComp:setActivated(toggleFlashLight);
        end
    end
end