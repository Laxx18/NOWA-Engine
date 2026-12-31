module("MinervaFlight", package.seeall);
-- Scene: Scene1 (PlanetTerra)

require("init");

---------------------------------------------------------------------------------------------------
-- Minerva corvette: pilot seat, flying, walking inside the ship.
--
-- Game object: Minerva_Flight, a separate flight body (swap): LightPoint.mesh (0.6 m) between the corridor ceiling and the hull top
-- (visible: the AreaOfInterest sphere query skips invisible items), TagName MinervaFlight, not a surface object, PhysicsActiveComponent
-- (Box 28.2 x 10.4 x 44.6 m around the hull, gravity 0 0 0, Activated FALSE in the scene), InputDeviceComponent, PlayerControllerComponent,
-- CameraBehaviorThirdPersonOcclusionComponent, this script. Its pose in the ship: FLIGHT_BODY_LOCAL, orientation as the ship.
-- Two ParticleFxComponents (Nucleus_Outer, Activated false, offsets +-4.6 -3.85 -20.2 = the engine nozzles): engine exhaust while flying.
-- The walkable ship (all parts with TagName Minerva, incl. the static hull Minerva_16) stays as it is. The UniversumComponent (setShipParts):
--   - piloted near a planet or moon: the part nodes hang under this flight node, their physics is off, the flight body is in the Newton
--     world and collides.
--   - inverse free flight (open space) and after the landing: the parts stand still with physics on, the character can walk around, the
--     flight body is out of the Newton world. Attention: a body that overlaps the room tree collisions is expensive in Newton 4
--     even when it is not collidable (~180 ms per step with the 45 m hull), so it must never be in the world then.
--
-- Pilot seat: walk to the pilot seat on the bridge. The cockpit HUD appears in the middle of the screen (CockpitText, CockpitStartButton,
-- CockpitLightsButton on Universum_0, clicked with the mouse):
--   Start ship: sit down, the engines start (camera goes to the ship). Landed: the takeoff autopilot starts as well.
--   Lights on / off: the two headlights in the nose (Minerva_HeadlightL/R, LightSpotComponent + TagChildNodeComponent on this hull).
-- USE at the seat also sits down. Seated: USE stands up, but only in open space or after the landing; JUMP when landed starts the
-- takeoff autopilot; FLASH_LIGHT (F) switches the headlights.
-- Tab switches between cockpit mode and ship control (Lax 2026-12-16):
--   Cockpit mode (walking, camera on the character): at the pilot seat the HUD offers Hyperdrive on/off and Sublight on / Engines off.
--   The autopilot keeps that drive (straight ahead) until Tab is pressed or the ship reaches the area of a planet (then it stops).
--   Tab anywhere inside the ship: ship control (camera outside), the ship stands still first, flown by hand as before
--   (ACTION thrust, JUMP held = hyperdrive in open space). Tab again (open space or landed): back to the character where he stood,
--   the ship stands still.
-- Landing: as with the fighter, the Land button of the universe window starts the landing autopilot.
---------------------------------------------------------------------------------------------------

local UNIVERSUM_GO_ID = "1061997306";
local PLAYER_GO_ID = "1959649159";
-- The static hull of the walkable ship (Minerva_16, ship origin): the seat and the stand up spot are relative to it.
local HULL_GO_ID = "2200238187";
-- Where the flight body sits in the ship (ship origin = Minerva_16), as placed in Scene1.scene.
local FLIGHT_BODY_LOCAL = Vector3(0.0, 4.45, 0.0);

-- TagName of all ship parts (rooms, doors, props) from Minerva.group.
local SHIP_PARTS_TAG = "Minerva";
-- Height of the flight body above the ground when landed: the feet of the landing gear are 6.06 m below the ship origin and the flight body
-- sits 4.45 m above the ship origin (FLIGHT_BODY_LOCAL).
local LANDING_HEIGHT = 10.65;
-- Landing gear footprint around the flight body origin (Minerva_Parts.json): back feet x +-6.51 z -10.0, front feet z +8.5 .. +10.7.
-- The ship is set down on the ground under these feet (tilted onto a slope, trees/rocks below the belly are ignored).
local LANDING_HALF_WIDTH = 6.5;
local LANDING_HALF_LENGTH = 10.0;

-- Pilot seat (Minerva_PilotSeat_1) in the ship (Ogre axes, ship origin, from Minerva_Parts.json) and where the character stands after getting up.
local PILOT_SEAT_LOCAL = Vector3(0.0, 0.4, 18.4);
local STAND_UP_LOCAL = Vector3(0.0, 1.2, 16.6);
-- Horizontal distance from the seat in metres at which USE sits down.
local SEAT_REACH = 1.8;
-- Gravity of the character inside the ship in open space (the ship stands upright in the world there, so it points along world -Y).
local SHIP_GRAVITY = 16.9;

-- Headlights (spot lights in the nose, children of this hull node by their TagChildNodeComponent).
local HEADLIGHT_GO_IDS = { "3504178821", "1290437716" };

-- Cockpit HUD (sizes relative to the screen, 0..1): text line and two buttons in the middle of the screen.
local COCKPIT_HUD =
{
    buttonWidth = 0.13,
    buttonHeight = 0.06,
    buttonSpacing = 0.01,
    centerX = 0.5,
    centerY = 0.62,
    textWidth = 0.5,
    textHeight = 0.05
};

-- Flight tuning (a corvette turns slower than the fighter)
local THRUST_SPEED     = 70.0;
local BOOST_SPEED      = 150.0;
local JUMP_BOOST_SPEED = 800.0;

local PITCH_RATE       = 0.6;
local YAW_RATE         = 0.7;
local ROLL_RATE        = 1.0;

local MAX_BANK_ANGLE = 0.25;
local BANK_RATE      = 0.8;
local BANK_RETURN    = 1.2;

local THRUST_SMOOTH  = 2.5;

-- Autopilot drives of the cockpit HUD (open space only)
local AUTOPILOT_SUBLIGHT_SPEED = THRUST_SPEED;
local AUTOPILOT_HYPER_SPEED    = JUMP_BOOST_SPEED;

-- Ship local box (relative to the hull origin) in which Tab switches to the ship control (hull: x +-14.1, z -20.9 .. 23.7,
-- feet 6.06 m below the origin).
local SHIP_INTERIOR_MIN = Vector3(-14.5, -7.0, -21.5);
local SHIP_INTERIOR_MAX = Vector3(14.5, 7.0, 24.0);

local SOUND_PITCH_IDLE  = 0.55;
local SOUND_PITCH_MAX   = 1.50;

-- =========================================================================
--  Components and state
-- =========================================================================

local go = nil;
local hullGo = nil;
local physComp = nil;
local shipInput = nil;
local soundComp = nil;
local universumComp = nil;
local playerGo = nil;
local playerPhys = nil;
local playerInput = nil;
local playerGravity = nil;
local mainGo = nil;
local planetMinimapGo = nil;

local initialised = false;
local seated = false;
local useWasDown = false;
local jumpWasDown = false;
local smoothSpeed = 0.0;
local currentBank = 0.0;
-- Autopilot while nobody sits on the pilot seat (open space only): cruiseTarget is the chosen drive (0, sublight, hyperdrive),
-- cruiseSpeed follows it smoothly.
local cruiseSpeed = 0.0;
local cruiseTarget = 0.0;
-- Tab edge (shared by both input devices: the device changes while Tab is still held)
local tabWasDown = false;
-- Where the character stood in the ship (hull local) when Tab switched to the ship control; he comes back there.
local walkLocalPosition = nil;
local walkLocalOrientation = nil;
-- Diagnostic log timer (seated).
local diagTimer = 0.0;

-- Headlights: LightSpotComponents, on or off.
local headlights = {};
local headlightsOn = false;

-- Engine exhaust: two ParticleFxComponents on this GO (offsets at the two engine nozzles, ship local x +-4.6, rear z -19.5).
-- Switched only when the state changes (setActivated goes to the render thread).
local engineFx = {};
local engineFxOn = false;
-- Radial blur (CompositorEffectRadialBlurComponent on Minerva_Flight) while the hyperdrive runs, like FutureFighterJet_0
local hyperBlur = nil;
local hyperBlurOn = false;
-- The character walks slower inside the ship (rooms are small): Speed/MaxSpeed of its PhysicsActiveComponent scaled while inside
local SHIP_WALK_SPEED_FACTOR = 0.45;
local playerShipSpeedOn = false;
local playerNormalSpeed = 0.0;
local playerNormalMaxSpeed = 0.0;

-- Cockpit HUD. cockpitHudVisible: the HUD counts as shown (clicks count). The widgets follow one per update (see updateCockpitHudWidgets):
-- MyGUIComponent:setActivated waits for the render thread (~10 ms each).
local cockpitHudVisible = false;
-- { component, shown }
local cockpitHudWidgets = {};
local cockpitText = nil;
local cockpitLightsButton = nil;
local cockpitStartButton = nil;
local cockpitDriveButton = nil;
-- Captions currently set (setCaption waits for the render thread, so only on a change)
local cockpitCaptions = { text = "", start = "", drive = "" };
-- Requests of the HUD buttons, carried out in update (the click arrives on the logic thread, but in the middle of the frame).
local startRequested = false;
local driveRequested = false;
local lightsToggleRequested = false;
-- A click handler is added again on every connect (MyGUIComponent::reactOnMouseButtonClick appends), so one click may arrive more than
-- once in the same frame: only the first one counts.
local frameCounter = 0;
local lastClickFrame = -1;
-- Forward declaration: sitDown hides the cockpit HUD, the function is defined further down with the HUD.
local setCockpitHudVisible = nil;

MinervaFlight = {}

local function initialise()
    if (true == initialised) then
        return true;
    end

    local controller = AppStateManager:getGameObjectController();
    local universumGameObject = controller:getGameObjectFromId(UNIVERSUM_GO_ID);
    playerGo = controller:getGameObjectFromId(PLAYER_GO_ID);
    if (nil == universumGameObject or nil == playerGo) then
        return false;
    end

    universumComp = universumGameObject:getUniversumComponent();
    playerPhys = playerGo:getPhysicsActiveComponent();
    playerInput = playerGo:getInputDeviceComponent();
    playerGravity = playerPhys:getGravity();
    mainGo = controller:getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    planetMinimapGo = controller:getGameObjectFromId("1527832358");

    -- All Minerva parts follow this hull while it flies near a planet (see UniversumComponent setShipParts)
    universumComp:setShipParts(go, SHIP_PARTS_TAG);
    universumComp:setShipLandingHeight(LANDING_HEIGHT);
    universumComp:setShipLandingFootprint(LANDING_HALF_WIDTH, LANDING_HALF_LENGTH);

    physComp:setGravitySourceCategory("");
    physComp:setGravity(Vector3(0.0, 0.0, 0.0));
    shipInput:setActivated(false);

    initialised = true;
    log("[MinervaFlight] Ship ready: " .. go:getName());
    return true;
end

-- Ship local position of the character, or nil if the character is not walking around.
local function getPlayerLocalPosition()
    if (true == seated or nil == playerGo or false == playerGo:isVisible()) then
        return nil;
    end
    if (nil == hullGo) then
        return nil;
    end
    local shipPosition = hullGo:getPosition();
    local shipOrientation = hullGo:getOrientation();
    return shipOrientation:inverse() * (playerGo:getPosition() - shipPosition);
end

local function isPlayerAtSeat()
    local localPosition = getPlayerLocalPosition();
    if (nil == localPosition) then
        return false;
    end
    local dx = localPosition.x - PILOT_SEAT_LOCAL.x;
    local dz = localPosition.z - PILOT_SEAT_LOCAL.z;
    local dy = localPosition.y - PILOT_SEAT_LOCAL.y;
    if (dy < -1.0 or dy > 2.5) then
        return false;
    end
    return (dx * dx + dz * dz) <= (SEAT_REACH * SEAT_REACH);
end

local function isPlayerInShip()
    local localPosition = getPlayerLocalPosition();
    if (nil == localPosition) then
        return false;
    end
    return localPosition.x >= SHIP_INTERIOR_MIN.x and localPosition.x <= SHIP_INTERIOR_MAX.x
        and localPosition.y >= SHIP_INTERIOR_MIN.y and localPosition.y <= SHIP_INTERIOR_MAX.y
        and localPosition.z >= SHIP_INTERIOR_MIN.z and localPosition.z <= SHIP_INTERIOR_MAX.z;
end

local function sitDown()
    -- Remember where the character stands in the ship, Tab brings him back there
    walkLocalPosition = nil;
    walkLocalOrientation = nil;
    if (nil ~= hullGo and true == isPlayerInShip()) then
        local hullOrientation = hullGo:getOrientation();
        walkLocalPosition = hullOrientation:inverse() * (playerGo:getPosition() - hullGo:getPosition());
        walkLocalOrientation = hullOrientation:inverse() * playerGo:getOrientation();
    end

    -- The flight body jumps (once) to where the walkable ship stands now, the parts are hung under it at their pose in the ship
    if (false == universumComp:areShipPartsAttached() and nil ~= hullGo) then
        local hullOrientation = hullGo:getOrientation();
        physComp:setPosition(hullGo:getPosition() + hullOrientation * FLIGHT_BODY_LOCAL);
        physComp:setOrientation(hullOrientation);
    end

    seated = true;
    setCockpitHudVisible(false);
    -- Ship control starts with everything off: the ship stands still and is flown by hand
    smoothSpeed = 0.0;
    cruiseSpeed = 0.0;
    cruiseTarget = 0.0;
    currentBank = 0.0;

    playerInput:setActivated(false);
    playerPhys:setActivated(false);
    playerGo:setVisible(false);

    universumComp:setPlayerGameObjectId(go:getId());
    universumComp:setShipPiloted(true);

    shipInput:setActivated(true);
    AppStateManager:getGameObjectController():activatePlayerController(true, go:getId(), true);

    if (nil ~= soundComp) then
        soundComp:setLoop(true);
        soundComp:setVolume(70);
        soundComp:setActivated(true);
    end

    log("[MinervaFlight] Pilot seated");
end

local function canStandUp()
    if (true == universumComp:areShipPartsAttached()) then
        return false;
    end
    return true == universumComp:isFreeFlightActive() or "Landed" == universumComp:getLandingStateName();
end

local function standUp()
    seated = false;
    -- The ship stands still; the drive is chosen again at the pilot seat (cockpit HUD)
    cruiseSpeed = 0.0;
    cruiseTarget = 0.0;
    smoothSpeed = 0.0;
    currentBank = 0.0;

    universumComp:setShipPiloted(false);
    shipInput:setActivated(false);

    if (nil ~= soundComp) then
        soundComp:setActivated(false);
    end

    local shipPosition = hullGo:getPosition();
    local shipOrientation = hullGo:getOrientation();
    local standPosition = shipPosition + shipOrientation * STAND_UP_LOCAL;
    -- The character looks along +X (DefaultDirection), turned to look to the back of the ship (bridge door)
    local standOrientation = shipOrientation * Quaternion(Degree(90), Vector3(0.0, 1.0, 0.0));
    -- Tab from somewhere in the ship: back to where he stood
    if (nil ~= walkLocalPosition and nil ~= walkLocalOrientation) then
        standPosition = shipPosition + shipOrientation * walkLocalPosition;
        standOrientation = shipOrientation * walkLocalOrientation;
    end
    walkLocalPosition = nil;
    walkLocalOrientation = nil;

    if (true == universumComp:isFreeFlightActive()) then
        -- Open space: artificial gravity along ship down (the ship stands upright in the world, see UniversumComponent levelShipForFreeFlight)
        playerPhys:setGravitySourceCategory("");
        playerPhys:setGravity(Vector3(0.0, -SHIP_GRAVITY, 0.0));
    else
        playerPhys:setGravitySourceCategory("Planets");
        playerPhys:setGravity(playerGravity);
    end

    playerGo:setVisible(true);
    playerPhys:setActivated(true);
    playerPhys:setPosition(standPosition);
    playerPhys:setOrientation(standOrientation);
    playerInput:setActivated(true);

    AppStateManager:getGameObjectController():activatePlayerController(true, playerGo:getId(), true);

    log("[MinervaFlight] Pilot stood up");
end

local function takeOff()
    universumComp:requestTakeoff();

    if (nil ~= planetMinimapGo) then
        planetMinimapGo:getPlanetMinimapComponent():setCompassGameObjectId(0, "0");
        planetMinimapGo:getPlanetMinimapComponent():setCompassGameObjectId(1, "0");
        planetMinimapGo:getPlanetMinimapComponent():setActivated(false);
    end
    if (nil ~= mainGo) then
        mainGo:getSimpleSoundComponentFromName("FlyMusic"):setActivated(true);
    end

    log("[MinervaFlight] Takeoff requested");
end

-- =========================================================================
--  Headlights
-- =========================================================================

local function connectHeadlights()
    headlights = {};
    headlightsOn = false;
    for index, id in ipairs(HEADLIGHT_GO_IDS) do
        local lightGo = AppStateManager:getGameObjectController():getGameObjectFromId(id);
        if (nil == lightGo) then
            log("[MinervaFlight] Headlight not found: " .. id);
        else
            local lightComp = lightGo:getLightSpotComponent();
            if (nil == lightComp) then
                log("[MinervaFlight] Headlight has no LightSpotComponent: " .. lightGo:getName());
            else
                lightComp:setActivated(false);
                table.insert(headlights, lightComp);
            end
        end
    end
end

local function setHeadlights(on)
    headlightsOn = on;
    for index, lightComp in ipairs(headlights) do
        lightComp:setActivated(on);
    end
    if (nil ~= cockpitLightsButton) then
        -- Only on a click: setCaption of a button waits for the render thread
        if (true == on) then
            cockpitLightsButton:setCaption("Lights off");
        else
            cockpitLightsButton:setCaption("Lights on");
        end
    end
    log("[MinervaFlight] Headlights " .. tostring(on));
end

-- =========================================================================
--  Cockpit HUD
-- =========================================================================

setCockpitHudVisible = function(visible)
    if (cockpitHudVisible == visible) then
        return;
    end
    cockpitHudVisible = visible;
    if (true == visible) then
        -- The buttons are clicked with the mouse
        PointerManager:showMouse(true);
    end
end

-- Brings at most one widget per update to the wanted state. all = true: every widget now (disconnect).
local function updateCockpitHudWidgets(all)
    for index, entry in ipairs(cockpitHudWidgets) do
        if (entry.shown ~= cockpitHudVisible) then
            entry.shown = cockpitHudVisible;
            entry.component:setActivated(cockpitHudVisible);
            if (true ~= all) then
                return;
            end
        end
    end
end

local function onCockpitClicked(action)
    if (false == cockpitHudVisible or lastClickFrame == frameCounter) then
        return;
    end
    lastClickFrame = frameCounter;
    if ("Start" == action) then
        startRequested = true;
    elseif ("Drive" == action) then
        driveRequested = true;
    elseif ("Lights" == action) then
        lightsToggleRequested = true;
    end
end

local function connectCockpitHud()
    cockpitHudWidgets = {};
    cockpitText = nil;
    cockpitLightsButton = nil;
    cockpitStartButton = nil;
    cockpitDriveButton = nil;
    cockpitCaptions = { text = "", start = "", drive = "" };
    cockpitHudVisible = false;

    local universumGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(UNIVERSUM_GO_ID);
    if (nil == universumGameObject) then
        return;
    end

    local width = COCKPIT_HUD.buttonWidth;
    local height = COCKPIT_HUD.buttonHeight;
    local spacing = COCKPIT_HUD.buttonSpacing;
    local left = COCKPIT_HUD.centerX - (3 * width + 2 * spacing) * 0.5;
    local top = COCKPIT_HUD.centerY - height * 0.5;

    cockpitText = universumGameObject:getMyGUITextComponentFromName("CockpitText");
    if (nil == cockpitText) then
        log("[MinervaFlight] Universum_0 has no MyGUITextComponent 'CockpitText'.");
    else
        cockpitText:setRealPosition(Vector2(COCKPIT_HUD.centerX - COCKPIT_HUD.textWidth * 0.5, top - COCKPIT_HUD.textHeight - spacing));
        cockpitText:setRealSize(Vector2(COCKPIT_HUD.textWidth, COCKPIT_HUD.textHeight));
        table.insert(cockpitHudWidgets, { component = cockpitText, shown = false });
    end

    local buttons = { { name = "CockpitStartButton", action = "Start" }, { name = "CockpitDriveButton", action = "Drive" }, { name = "CockpitLightsButton", action = "Lights" } };
    for index, entry in ipairs(buttons) do
        local button = universumGameObject:getMyGUIButtonComponentFromName(entry.name);
        if (nil == button) then
            log("[MinervaFlight] Universum_0 has no MyGUIButtonComponent '" .. entry.name .. "'.");
        else
            button:setRealPosition(Vector2(left + (index - 1) * (width + spacing), top));
            button:setRealSize(Vector2(width, height));
            local action = entry.action;
            button:reactOnMouseButtonClick(function(caption)
                onCockpitClicked(action);
            end);
            if ("Lights" == action) then
                cockpitLightsButton = button;
            elseif ("Start" == action) then
                cockpitStartButton = button;
            elseif ("Drive" == action) then
                cockpitDriveButton = button;
            end
            table.insert(cockpitHudWidgets, { component = button, shown = false });
        end
    end
    -- Hidden until the character stands at the pilot seat: the widgets are not activated in the scene, disconnect switches them off.
end

-- Rising edge of an action on the given input device.
local function connectEngineFx()
    engineFx = {};
    engineFxOn = false;
    local index = 0;
    local particleComp = go:getParticleFxComponentFromIndex(index);
    while (nil ~= particleComp) do
        particleComp:setActivated(false);
        table.insert(engineFx, particleComp);
        index = index + 1;
        particleComp = go:getParticleFxComponentFromIndex(index);
    end
    if (0 == #engineFx) then
        log("[MinervaFlight] No ParticleFxComponent on " .. go:getName() .. ", no engine exhaust");
    end
end

local function connectHyperBlur()
    hyperBlurOn = false;
    hyperBlur = go:getCompositorEffectRadialBlurComponent();
    if (nil ~= hyperBlur) then
        hyperBlur:setActivated(false);
    else
        log("[MinervaFlight] No CompositorEffectRadialBlurComponent on " .. go:getName() .. ", no hyperdrive blur");
    end
end

-- setActivated waits for the render thread: only on change
local function setHyperBlur(on)
    if (on == hyperBlurOn or nil == hyperBlur) then
        return;
    end
    hyperBlurOn = on;
    hyperBlur:setActivated(on);
end

-- Only on change
local function setPlayerShipSpeed(inShip)
    if (inShip == playerShipSpeedOn or nil == playerPhys) then
        return;
    end
    playerShipSpeedOn = inShip;
    if (true == inShip) then
        playerNormalSpeed = playerPhys:getSpeed();
        playerNormalMaxSpeed = playerPhys:getMaxSpeed();
        playerPhys:setSpeed(playerNormalSpeed * SHIP_WALK_SPEED_FACTOR);
        playerPhys:setMaxSpeed(playerNormalMaxSpeed * SHIP_WALK_SPEED_FACTOR);
    else
        playerPhys:setSpeed(playerNormalSpeed);
        playerPhys:setMaxSpeed(playerNormalMaxSpeed);
    end
end

local function setEngineFx(on)
    if (on == engineFxOn) then
        return;
    end
    engineFxOn = on;
    for index, particleComp in ipairs(engineFx) do
        particleComp:setActivated(on);
    end
    log("[MinervaFlight] Engine exhaust " .. tostring(on));
end

-- Captions of the cockpit HUD for the current state. Only changed captions are set (setCaption waits for the render thread).
local function refreshCockpitCaptions(freeFlight, landingState)
    local text = "Near a planet: Tab = fly by hand";
    local start = "Hyperdrive on";
    local drive = "Sublight on";
    if ("Landed" == landingState) then
        text = "Pilot seat: Tab = ship control";
        start = "Start ship";
        drive = "Engines off";
    elseif (true == freeFlight) then
        if (cruiseTarget >= AUTOPILOT_HYPER_SPEED) then
            text = "Hyperdrive - Tab: ship control";
            start = "Hyperdrive off";
            drive = "Engines off";
        elseif (cruiseTarget > 0.0) then
            text = "Sublight - Tab: ship control";
            drive = "Engines off";
        else
            text = "Engines off - Tab: ship control";
        end
    end
    if (nil ~= cockpitText and text ~= cockpitCaptions.text) then
        cockpitCaptions.text = text;
        cockpitText:setCaption(text);
    end
    if (nil ~= cockpitStartButton and start ~= cockpitCaptions.start) then
        cockpitCaptions.start = start;
        cockpitStartButton:setCaption(start);
    end
    if (nil ~= cockpitDriveButton and drive ~= cockpitCaptions.drive) then
        cockpitCaptions.drive = drive;
        cockpitDriveButton:setCaption(drive);
    end
end

local function wasPressed(inputDevice, action, wasDown)
    local isDown = inputDevice:isActionDown(action);
    return (true == isDown and false == wasDown), isDown;
end

local function fly(dt, freeFlight)
    local pitchRaw = 0.0;
    if (shipInput:isActionDown(NOWA_A_UP)) then pitchRaw = -1.0; end
    if (shipInput:isActionDown(NOWA_A_DOWN)) then pitchRaw = 1.0; end

    local yawRaw = 0.0;
    if (shipInput:isActionDown(NOWA_A_LEFT)) then yawRaw = 1.0; end
    if (shipInput:isActionDown(NOWA_A_RIGHT)) then yawRaw = -1.0; end

    local steer = shipInput:getSteerAxis();
    if (math.abs(steer) > 0.10) then
        yawRaw = -steer;
    end

    local rollRaw = 0.0;
    if (shipInput:isActionDown(NOWA_A_ATTACK_1)) then rollRaw = -1.0; end
    if (shipInput:isActionDown(NOWA_A_ATTACK_2)) then rollRaw = 1.0; end

    local actionHeld = shipInput:isActionDown(NOWA_A_ACTION);
    local runHeld = shipInput:isActionDown(NOWA_A_RUN);
    local jumpHeld = shipInput:isActionDown(NOWA_A_JUMP);

    -- Boost only in open space (near a planet the parts hang under the hull, fast flight there means tunneling)
    local targetSpeed = 0.0;
    if (true == jumpHeld and true == freeFlight) then
        targetSpeed = JUMP_BOOST_SPEED;
    elseif (true == actionHeld and true == runHeld and true == freeFlight) then
        targetSpeed = BOOST_SPEED;
    elseif (true == actionHeld or true == jumpHeld) then
        targetSpeed = THRUST_SPEED;
    end

    local ks = 1.0 - math.exp(-THRUST_SMOOTH * dt);
    smoothSpeed = smoothSpeed + (targetSpeed - smoothSpeed) * ks;

    local orient = physComp:getOrientation();
    local forward = orient:zAxis();
    local localX = orient:xAxis();
    local localZ = orient:zAxis();

    -- Yaw around the universe up axis (identity universe frame = world Y)
    local up = universumComp:getUniverseFrameOrientation():yAxis();

    local steerOmega = localX * (pitchRaw * PITCH_RATE) + up * (yawRaw * YAW_RATE) + localZ * (rollRaw * ROLL_RATE);

    if (true == freeFlight) then
        -- The hull stands still (the walkable rooms stand around it), the universe gets the whole motion. No bank: the ship must stay
        -- upright in the world for the gravity of the character.
        currentBank = 0.0;
        physComp:applyRequiredForceForVelocity(Vector3(0.0, 0.0, 0.0));
        physComp:applyOmegaForce(Vector3(0.0, 0.0, 0.0));
        universumComp:setShipMotion(forward * smoothSpeed, steerOmega);
    else
        -- Near a planet: the hull flies, with a slight bank in curves
        local targetBank = -yawRaw * MAX_BANK_ANGLE;
        local bankError = targetBank - currentBank;
        local rate = BANK_RETURN;
        if (yawRaw ~= 0.0) then
            rate = BANK_RATE;
        end
        local maxDelta = rate * dt;
        local bankDelta = bankError;
        if (math.abs(bankError) > maxDelta) then
            if (bankError > 0.0) then
                bankDelta = maxDelta;
            else
                bankDelta = -maxDelta;
            end
        end
        currentBank = currentBank + bankDelta;
        local bankOmega = 0.0;
        if (dt > 0.0001) then
            bankOmega = bankDelta / dt;
        end

        physComp:applyRequiredForceForVelocity(forward * smoothSpeed);
        physComp:applyOmegaForce(steerOmega + localZ * bankOmega);
    end

    if (nil ~= soundComp) then
        local speedRatio = math.abs(smoothSpeed) / BOOST_SPEED;
        if (speedRatio > 1.0) then
            speedRatio = 1.0;
        end
        soundComp:setPitch(SOUND_PITCH_IDLE + speedRatio * (SOUND_PITCH_MAX - SOUND_PITCH_IDLE));
    end
end

-- Nobody on the pilot seat: the ship stops.
local function holdShip(freeFlight, dt)
    smoothSpeed = 0.0;
    currentBank = 0.0;
    if (true == freeFlight) then
        -- Autopilot: straight ahead with the drive chosen at the cockpit HUD (0 = the ship stands still), speeding up smoothly
        local ks = 1.0 - math.exp(-THRUST_SMOOTH * dt);
        cruiseSpeed = cruiseSpeed + (cruiseTarget - cruiseSpeed) * ks;
        if (math.abs(cruiseTarget - cruiseSpeed) < 0.5) then
            cruiseSpeed = cruiseTarget;
        end
        physComp:applyRequiredForceForVelocity(Vector3(0.0, 0.0, 0.0));
        physComp:applyOmegaForce(Vector3(0.0, 0.0, 0.0));
        universumComp:setShipMotion(physComp:getOrientation():zAxis() * cruiseSpeed, Vector3(0.0, 0.0, 0.0));
    else
        -- Near a planet or moon (free flight ended, e.g. the autopilot flew into the area of a planet): the ship stops for good
        cruiseSpeed = 0.0;
        cruiseTarget = 0.0;
    end
end

-- =========================================================================
--  Entry points
-- =========================================================================

MinervaFlight["connect"] = function(gameObject)
    go = AppStateManager:getGameObjectController():castGameObject(gameObject);
    physComp = go:getPhysicsActiveComponent();
    shipInput = go:getInputDeviceComponent();
    soundComp = go:getSimpleSoundComponent();
    hullGo = AppStateManager:getGameObjectController():getGameObjectFromId(HULL_GO_ID);

    initialised = false;
    seated = false;
    useWasDown = false;
    jumpWasDown = false;
    smoothSpeed = 0.0;
    currentBank = 0.0;
    cruiseSpeed = 0.0;
    cruiseTarget = 0.0;
    tabWasDown = false;
    walkLocalPosition = nil;
    walkLocalOrientation = nil;
    startRequested = false;
    driveRequested = false;
    lightsToggleRequested = false;
    frameCounter = 0;
    lastClickFrame = -1;

    connectHeadlights();
    connectCockpitHud();
    connectEngineFx();
    connectHyperBlur();

    initialise();
end

MinervaFlight["disconnect"] = function()
    if (nil ~= soundComp) then
        soundComp:setActivated(false);
    end
    cockpitHudVisible = false;
    updateCockpitHudWidgets(true);
    cockpitHudWidgets = {};
    for index, lightComp in ipairs(headlights) do
        lightComp:setActivated(false);
    end
    headlights = {};
    headlightsOn = false;
    for index, particleComp in ipairs(engineFx) do
        particleComp:setActivated(false);
    end
    engineFx = {};
    engineFxOn = false;
    if (nil ~= hyperBlur) then
        hyperBlur:setActivated(false);
    end
    hyperBlur = nil;
    hyperBlurOn = false;
    setPlayerShipSpeed(false);
    initialised = false;
    seated = false;
end

MinervaFlight["update"] = function(dt)
    frameCounter = frameCounter + 1;
    updateCockpitHudWidgets(false);

    if (false == initialise()) then
        return;
    end

    local freeFlight = universumComp:isFreeFlightActive();
    local landingState = universumComp:getLandingStateName();

    if (true == lightsToggleRequested) then
        lightsToggleRequested = false;
        setHeadlights(not headlightsOn);
    end

    -- Engines run while somebody pilots the ship (not standing on the ground) or the autopilot cruises in open space
    local engineWanted = (true == seated and "Landed" ~= landingState) or (false == seated and true == freeFlight and math.abs(cruiseSpeed) > 0.1);
    setEngineFx(engineWanted);

    -- Hyperdrive blur: seated with JUMP held in open space (manual hyperdrive) or the autopilot cruising with the hyperdrive
    local hyperWanted = false;
    if (true == freeFlight) then
        if (true == seated) then
            hyperWanted = shipInput:isActionDown(NOWA_A_JUMP);
        else
            hyperWanted = cruiseTarget >= AUTOPILOT_HYPER_SPEED and cruiseSpeed > AUTOPILOT_SUBLIGHT_SPEED;
        end
    end
    setHyperBlur(hyperWanted);

    if (false == seated) then
        local atSeat = isPlayerAtSeat();
        setCockpitHudVisible(atSeat);
        setPlayerShipSpeed(isPlayerInShip());

        local start = (true == startRequested and true == atSeat);
        local drive = (true == driveRequested and true == atSeat);
        startRequested = false;
        driveRequested = false;

        -- Cockpit HUD in open space: Hyperdrive on/off (off = sublight), Sublight on / Engines off. The autopilot keeps the drive.
        if (true == freeFlight and "Landed" ~= landingState) then
            if (true == start) then
                if (cruiseTarget >= AUTOPILOT_HYPER_SPEED) then
                    cruiseTarget = AUTOPILOT_SUBLIGHT_SPEED;
                else
                    cruiseTarget = AUTOPILOT_HYPER_SPEED;
                end
                start = false;
                log("[MinervaFlight] Autopilot drive " .. tostring(cruiseTarget));
            elseif (true == drive) then
                if (cruiseTarget > 0.0) then
                    cruiseTarget = 0.0;
                else
                    cruiseTarget = AUTOPILOT_SUBLIGHT_SPEED;
                end
                log("[MinervaFlight] Autopilot drive " .. tostring(cruiseTarget));
            end
        elseif (true == start and "Landed" ~= landingState) then
            -- Near a planet the autopilot cannot fly (no free flight): Tab and fly by hand
            start = false;
        end
        if (true == atSeat) then
            refreshCockpitCaptions(freeFlight, landingState);
        end

        local usePressed = false;
        usePressed, useWasDown = wasPressed(playerInput, NOWA_A_USE, useWasDown);
        local tabDown = playerInput:isKeyDown(KeyEvent.KC_TAB);
        local tabPressed = (true == tabDown and false == tabWasDown);
        tabWasDown = tabDown;

        if (true == start or (true == usePressed and true == atSeat) or (true == tabPressed and true == isPlayerInShip())) then
            sitDown();
            if (true == start and "Landed" == landingState) then
                takeOff();
            end
        else
            holdShip(freeFlight, dt);
        end
        return;
    end

    startRequested = false;
    driveRequested = false;

    -- Diagnostic: what the pilot input does (every 2 seconds while seated)
    diagTimer = diagTimer + dt;
    if (diagTimer >= 2.0) then
        diagTimer = 0.0;
        log("[MinervaFlight] Diag: landingState " .. landingState .. ", freeFlight " .. tostring(freeFlight) .. ", attached " .. tostring(universumComp:areShipPartsAttached())
            .. ", inputActivated " .. tostring(shipInput:isActivated()) .. ", inputLocked " .. tostring(shipInput:isDeviceLocked())
            .. ", ACTION " .. tostring(shipInput:isActionDown(NOWA_A_ACTION)) .. ", JUMP " .. tostring(shipInput:isActionDown(NOWA_A_JUMP))
            .. ", UP " .. tostring(shipInput:isActionDown(NOWA_A_UP)) .. ", LEFT " .. tostring(shipInput:isActionDown(NOWA_A_LEFT))
            .. ", smoothSpeed " .. tostring(smoothSpeed) .. ", position " .. string.format("%.2f %.2f %.2f", physComp:getPosition().x, physComp:getPosition().y, physComp:getPosition().z));
    end

    local usePressed = false;
    usePressed, useWasDown = wasPressed(shipInput, NOWA_A_USE, useWasDown);
    local jumpPressed = false;
    jumpPressed, jumpWasDown = wasPressed(shipInput, NOWA_A_JUMP, jumpWasDown);

    if (true == shipInput:isActionDownPressed(NOWA_A_FLASH_LIGHT, dt, 0.2)) then
        setHeadlights(not headlightsOn);
    end

    local tabDown = shipInput:isKeyDown(KeyEvent.KC_TAB);
    local tabPressed = (true == tabDown and false == tabWasDown);
    tabWasDown = tabDown;

    if ((true == usePressed or true == tabPressed) and true == canStandUp()) then
        standUp();
        return;
    elseif (true == tabPressed) then
        log("[MinervaFlight] Tab: the controls can only be left in open space or after the landing (state " .. landingState .. ")");
    end

    if ("Landed" == landingState) then
        if (true == jumpPressed) then
            takeOff();
        end
        return;
    end

    -- Landing and takeoff are flown by the autopilot of the UniversumComponent
    if ("Landing" == landingState or "TakingOff" == landingState or true == shipInput:isDeviceLocked()) then
        return;
    end

    fly(dt, freeFlight);
end
