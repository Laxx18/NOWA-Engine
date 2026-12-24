module("Level42Space_MainGameObject", package.seeall);
-- Scene: Level42Space

require("init");

-- The planet part of the elder's revelation. Pushed by Level42BehindTheScenes_MainGameObject.lua (BehindTheScenesLevel42SpaceState) on
-- top of the paused Level42BehindTheScenes, in the dark. All lines and values: LEVEL42_REVELATION.space in init.lua.
--   planet  shot 1: the planet of the elder (Eri, turned by the UniversumComponent) from far away, his words as subtitles.
--   ship    shot 2: his spaceship (the hull parts of the Minerva, TagName shipTagName, pure scenery without physics) lifts off and flies
--           away. The ship and the camera move in the frame of the turning planet, so the ground stays under them.
-- At the end the screen goes dark and the state pops, the talk at the pool goes on (Session.level42Space).
--
-- Attention: the module has an own name on purpose. There is only ONE Lua state for the whole game, a second 'MainGameObject' module
-- would replace the one of a paused state.
-- Attention: only the FadeComponent with index 0 is used, switched between FadeIn and FadeOut. After a fade out its black widget stays
-- up until the same component fades in again.

mainGameObject = nil;

-- Everything in one table: the module functions would otherwise run into the upvalue limit of Lua 5.1.
local s = {};

local function resetState()
    s.camera = nil;
    s.fade = nil;
    s.fadeClosureSet = false;
    s.onFadeDone = nil;
    s.subtitle = nil;
    s.planet = nil;
    s.planetPosition = nil;
    s.parts = {};
    s.shipLocalPosition = nil;
    s.shipUp = nil;
    s.shipForward = nil;
    s.shipSide = nil;
    s.lines = {};
    s.lineIndex = 0;
    s.lineTimer = 0;
    s.lineDuration = 0;
    s.phase = "start";
    s.timer = 0;
    s.shipTimer = 0;
    s.flightDistance = 0;
    s.flightSpeed = 0;
    s.leaving = false;
end

resetState();

local function setPhase(phase)
    s.phase = phase;
    s.timer = 0;
end

-- The orientation of a camera at position, that looks at target (Ogre cameras look along -z), its up as close to up as possible.
local function lookOrientation(position, target, up)
    local zAxis = (position - target):normalisedCopy();
    local xAxis = up:crossProduct(zAxis);
    if (xAxis:length() < 0.0001) then
        xAxis = Vector3(1, 0, 0);
    end
    xAxis = xAxis:normalisedCopy();
    local yAxis = zAxis:crossProduct(xAxis);
    return Quaternion(xAxis, yAxis, zAxis);
end

local function placeCamera(position, target, up)
    s.camera:setCameraPosition(position);
    s.camera:setCameraDegreeOrientation(MathHelper:quatToDegrees(lookOrientation(position, target, up)));
end

local function showSubtitle(text)
    if (nil == s.subtitle) then
        do return end;
    end
    s.subtitle:setCaption(tr(text));
    s.subtitle:setActivated(true);
end

local function hideSubtitle()
    if (nil ~= s.subtitle) then
        s.subtitle:setActivated(false);
    end
end

-- The lines of a shot as subtitles, one after the other. Returns true, once all are through.
local function startLines(lines)
    s.lines = lines;
    s.lineIndex = 0;
    s.lineTimer = 0;
    s.lineDuration = 0;
end

local function updateLines(dt)
    s.lineTimer = s.lineTimer + dt;
    if (s.lineTimer < s.lineDuration) then
        return false;
    end
    s.lineIndex = s.lineIndex + 1;
    if (s.lineIndex > #s.lines) then
        hideSubtitle();
        return true;
    end
    local text = s.lines[s.lineIndex];
    showSubtitle(text);
    s.lineTimer = 0;
    s.lineDuration = speechDurationFor(tr(text)) + LEVEL42_REVELATION.space.subtitleHold;
    return false;
end

-- The screen goes dark, onDark runs in the dark. The closure of the FadeComponent is registered once (reactOnFadeCompleted collects
-- closures) and calls s.onFadeDone. Registered with the first fade out, the component is connected then.
local function fadeOutThen(onDark)
    if (nil == s.fade) then
        onDark();
        do return end;
    end
    if (false == s.fadeClosureSet) then
        s.fadeClosureSet = true;
        s.fade:reactOnFadeCompleted(function()
            local onDone = s.onFadeDone;
            s.onFadeDone = nil;
            if (nil ~= onDone) then
                onDone();
            end
        end);
    end
    s.onFadeDone = onDark;
    s.fade:setFadeMode("FadeOut");
    s.fade:setActivated(true);
end

local function fadeBackIn()
    if (nil == s.fade) then
        do return end;
    end
    s.onFadeDone = nil;
    s.fade:setFadeMode("FadeIn");
    s.fade:setActivated(true);
end

local function setShipVisible(visible)
    for i = 1, #s.parts do
        s.parts[i].gameObject:setVisible(visible);
    end
end

-- Shot 1: the camera looks at the planet from the side of the sun, turned a bit, so the day/night border is in the picture.
local function placePlanetCamera()
    local space = LEVEL42_REVELATION.space;
    local toSun = Vector3(0, 0, 0) - s.planetPosition;
    toSun.y = 0;
    toSun = toSun:normalisedCopy();
    local direction = Quaternion(Degree(space.planetCameraSunAngle), Vector3(0, 1, 0)) * toSun;
    local position = s.planetPosition + direction * space.planetCameraDistance + Vector3(0, space.planetCameraHeight, 0);
    placeCamera(position, s.planetPosition, Vector3(0, 1, 0));
end

-- The ship lifts off (shipLiftTime), then it speeds up.
local function advanceShip(dt)
    local space = LEVEL42_REVELATION.space;
    s.shipTimer = s.shipTimer + dt;
    if (s.shipTimer > space.shipLiftTime) then
        s.flightSpeed = s.flightSpeed + space.shipAcceleration * dt;
        s.flightDistance = s.flightDistance + s.flightSpeed * dt;
    end
end

-- Shot 2, every frame: the ship parts and the camera in the frame of the turning planet. The ship rises along its up, then flies forward
-- and up. The camera stays where the ship stood (beside and behind it) and follows it with its look.
local function updateShipShot()
    local space = LEVEL42_REVELATION.space;
    local planetOrientation = s.planet:getOrientation();
    local center = s.planet:getPosition();

    local liftT = math.max(0, math.min(1, s.shipTimer / space.shipLiftTime));
    local lift = space.shipLiftHeight * liftT * liftT * (3 - 2 * liftT);
    local flight = (s.shipForward + s.shipUp * space.shipClimb):normalisedCopy() * s.flightDistance;
    local offset = s.shipUp * lift + flight;

    for i = 1, #s.parts do
        local part = s.parts[i];
        local node = part.gameObject:getSceneNode();
        node:setPosition(center + planetOrientation * (part.localPosition + offset));
        node:setOrientation(planetOrientation * part.localOrientation);
    end

    local shipLocal = s.shipLocalPosition + offset;
    local cameraLocal = s.shipLocalPosition + s.shipSide * space.shipCameraSide + s.shipUp * space.shipCameraUp - s.shipForward * space.shipCameraBack;
    placeCamera(center + planetOrientation * cameraLocal, center + planetOrientation * shipLocal, planetOrientation * s.shipUp);
end

local function startShipShot()
    setShipVisible(true);
    s.shipTimer = 0;
    s.flightDistance = 0;
    s.flightSpeed = LEVEL42_REVELATION.space.shipStartSpeed;
    setPhase("shipDark");
    updateShipShot();
end

-- Back to the talk at the pool. The state pops on a skip as well, the AppStateManager ignores the second pop.
local function leaveSpace()
    if (true == s.leaving) then
        do return end;
    end
    s.leaving = true;
    AppStateManager:popAppState();
end

Level42Space_MainGameObject = {}

Level42Space_MainGameObject["connect"] = function(gameObject)
    resetState();
    mainGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    PointerManager:showMouse(false);
    AppStateManager:getCameraManager():setMoveCameraWeight(0);
    AppStateManager:getCameraManager():setRotateCameraWeight(0);

    local controller = AppStateManager:getGameObjectController();
    local space = LEVEL42_REVELATION.space;
    local cameraGameObject = controller:getGameObjectFromName("MainCamera");
    s.camera = cameraGameObject:getCameraComponent();
    -- Important: Camera switch
    s.camera:setActivated(true);
    s.fade = mainGameObject:getFadeComponentFromIndex(0);
    s.subtitle = mainGameObject:getMyGUITextComponentFromName("Subtitle");
    hideSubtitle();

    s.planet = controller:getGameObjectFromName(space.planetName);
    if (nil == s.planet) then
        log("[Level42Space] The planet '" .. space.planetName .. "' is missing, back to the talk.");
        setPhase("end");
        do return end;
    end
    s.planetPosition = s.planet:getPosition();

    -- Every part relative to the planet (position and orientation in its frame), the ship's axes from its hull (front +z, up +y).
    local planetInverse = s.planet:getOrientation():inverse();
    local shipParts = controller:getGameObjectsFromTagName(space.shipTagName);
    local shipCenter = Vector3(0, 0, 0);
    for key, part in pairs(shipParts) do
        local entry = {};
        entry.gameObject = part;
        entry.localPosition = planetInverse * (part:getPosition() - s.planetPosition);
        entry.localOrientation = planetInverse * part:getOrientation();
        table.insert(s.parts, entry);
        shipCenter = shipCenter + entry.localPosition;
    end
    if (#s.parts > 0) then
        s.shipLocalPosition = shipCenter / #s.parts;
        local hull = s.parts[1].localOrientation;
        for i = 1, #s.parts do
            if ("MinervaHull" == s.parts[i].gameObject:getName()) then
                hull = s.parts[i].localOrientation;
                s.shipLocalPosition = s.parts[i].localPosition;
            end
        end
        s.shipUp = hull * Vector3(0, 1, 0);
        s.shipForward = hull * Vector3(0, 0, 1);
        s.shipSide = hull * Vector3(1, 0, 0);
    else
        log("[Level42Space] No ship parts with the TagName '" .. space.shipTagName .. "', only the planet is shown.");
    end

    setShipVisible(false);
    placePlanetCamera();
    startLines(space.planetLines);
    setPhase("start");

    -- The talk at the pool waits for this, see Level42BehindTheScenes_MainGameObject.lua
    Session.level42Space = "running";
end

Level42Space_MainGameObject["disconnect"] = function()
    -- Also on a skip: the talk at the pool goes on.
    Session.level42Space = "done";
    hideSubtitle();
    if (nil ~= s.camera) then
        s.camera:setActivated(false);
    end
    AppStateManager:getCameraManager():setMoveCameraWeight(1);
    AppStateManager:getCameraManager():setRotateCameraWeight(1);
    resetState();
    mainGameObject = nil;
end

Level42Space_MainGameObject["update"] = function(dt)
    if (nil == mainGameObject or true == s.leaving) then
        do return end;
    end
    local space = LEVEL42_REVELATION.space;
    s.timer = s.timer + dt;

    if ("start" == s.phase) then
        -- The scene fades in by itself (FadeComponent index 0 starts as FadeIn).
        if (s.timer >= space.firstLineDelay) then
            setPhase("planet");
        end
    elseif ("planet" == s.phase) then
        if (true == updateLines(dt)) then
            if (#s.parts == 0) then
                setPhase("end");
            else
                setPhase("planetDark");
                fadeOutThen(function()
                    startShipShot();
                end);
            end
        end
    elseif ("shipDark" == s.phase) then
        -- The planet surface around the ship gets its detail meanwhile.
        updateShipShot();
        if (s.timer >= space.shipDarkTime) then
            setPhase("ship");
            fadeBackIn();
            startLines(space.shipLines);
        end
    elseif ("ship" == s.phase) then
        advanceShip(dt);
        updateShipShot();
        local linesDone = updateLines(dt);
        if (true == linesDone and s.timer >= space.shipShotTime) then
            setPhase("end");
        end
    elseif ("end" == s.phase) then
        setPhase("leaving");
        fadeOutThen(function()
            leaveSpace();
        end);
    elseif ("leaving" == s.phase) then
        -- The ship keeps flying in the fade out.
        if (#s.parts > 0 and s.shipTimer > 0) then
            advanceShip(dt);
            updateShipShot();
        end
    end
end
