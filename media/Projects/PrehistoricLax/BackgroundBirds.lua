module("BackgroundBirds", package.seeall);
-- Scene: Level1
--
-- A bird far behind the play plane that flies across the sky now and then. Put this script (LuaScriptComponent, HasCommonScript
-- true) on a game object with the toucan mesh (Toucan.mesh), an AnimationComponentV2 with the fly clip (Fly_In_Place, repeat
-- true) and NO physics component: the bird is only scenery, it is moved with setAttributePosition. Every game object with this
-- script runs its own copy (common script, own module per game object), so several birds fly independently.
--
-- After a random pause the bird appears beside the visible part of the level (left or right of the player, at random), flies
-- across at a random height above the player and disappears on the other side. Hidden while it waits.
-- The depth (z) of the bird is the z of its game object in the scene, its size the scale of the game object.

require("init");

-- Pauses in seconds between two flights, the first flight comes after firstPause at the earliest.
-- sideDistance: how far left / right of the player the flight starts and ends (outside of the picture at the depth of the bird).
-- heightMin / heightMax: height of the flight above the player. speedMin / speedMax: metres per second.
-- bobHeight / bobSpeed: slow up and down while flying. climb: height difference between start and end of a flight (random +/-).
-- yawOffset: degrees around the world up axis added to the scene orientation of the bird when it flies to the right (+X).
--            To the left it is turned by 180 degrees more. If the birds fly backwards, set it to 180 or -90 / 90.
BACKGROUND_BIRDS = BACKGROUND_BIRDS or {
    firstPause = 2.0,
    minPause = 6.0,
    maxPause = 16.0,
    sideDistance = 20.0,
    heightMin = 4.0,
    heightMax = 8.0,
    speedMin = 3.5,
    speedMax = 5.5,
    bobHeight = 0.35,
    bobSpeed = 1.6,
    climb = 1.5,
    yawOffset = 90.0
};

local bird = {};

BackgroundBirds = {}

local function randomRange(minimum, maximum)
    return minimum + math.random() * (maximum - minimum);
end

local function hideBird()
    bird.flying = false;
    bird.timer = randomRange(BACKGROUND_BIRDS.minPause, BACKGROUND_BIRDS.maxPause);
    bird.gameObject:setVisible(false);
end

local function startFlight()
    local playerPosition = bird.player:getPosition();
    local config = BACKGROUND_BIRDS;

    bird.direction = 1;
    if (math.random() < 0.5) then
        bird.direction = -1;
    end

    bird.x = playerPosition.x - bird.direction * config.sideDistance;
    bird.startY = playerPosition.y + randomRange(config.heightMin, config.heightMax);
    bird.endY = bird.startY + randomRange(-config.climb, config.climb);
    bird.speed = randomRange(config.speedMin, config.speedMax);
    bird.bobPhase = math.random() * math.pi * 2.0;
    bird.flightTime = 0;
    bird.flightDuration = (2.0 * config.sideDistance) / bird.speed;

    local yaw = config.yawOffset;
    if (bird.direction < 0) then
        yaw = yaw + 180.0;
    end
    bird.gameObject:setAttributeOrientation(Quaternion(Degree(yaw), Vector3(0, 1, 0)) * bird.baseOrientation);
    bird.gameObject:setAttributePosition(Vector3(bird.x, bird.startY, bird.z));
    bird.gameObject:setVisible(true);
    bird.flying = true;
end

BackgroundBirds["connect"] = function(gameObject)
    bird = {};
    bird.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    bird.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == bird.player) then
        log("[BackgroundBirds] " .. bird.gameObject:getName() .. ": no player '" .. PLAYER_NAME .. "' found.");
        bird.gameObject = nil;
        do return end;
    end

    bird.baseOrientation = bird.gameObject:getOrientation();
    bird.z = bird.gameObject:getPosition().z;
    bird.flying = false;
    bird.gameObject:setVisible(false);
    bird.timer = randomRange(BACKGROUND_BIRDS.firstPause, BACKGROUND_BIRDS.maxPause);
end

BackgroundBirds["disconnect"] = function()
    if (nil ~= bird.gameObject) then
        bird.gameObject:setVisible(false);
    end
    bird = {};
end

BackgroundBirds["update"] = function(dt)
    if (nil == bird.gameObject) then
        do return end;
    end

    if (false == bird.flying) then
        bird.timer = bird.timer - dt;
        if (bird.timer <= 0) then
            startFlight();
        end
        do return end;
    end

    bird.flightTime = bird.flightTime + dt;
    local progress = bird.flightTime / bird.flightDuration;
    if (progress >= 1.0) then
        hideBird();
        do return end;
    end

    bird.x = bird.x + bird.direction * bird.speed * dt;
    local y = bird.startY + (bird.endY - bird.startY) * progress
        + math.sin(bird.flightTime * BACKGROUND_BIRDS.bobSpeed + bird.bobPhase) * BACKGROUND_BIRDS.bobHeight;
    bird.gameObject:setAttributePosition(Vector3(bird.x, y, bird.z));
end
