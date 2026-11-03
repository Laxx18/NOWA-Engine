module("OrbitStone", package.seeall);
-- Scene: Level14

require("init");

---------------------------------------------------------------------------------------------------
-- A stone that circles slowly around a stone block and spins around its own axis (TagName "OrbitStone", see ORBIT_STONE and
-- EnemyProfiles.OrbitStone in init.lua).
--
-- The stone "OrbitStone_<n>" circles around the game object "OrbitCenter_<n>", starting where it stands in the scene. The radius is
-- ORBIT_STONE.radius (not the distance in the scene), so it never cuts through the corners of its block. Every second stone block
-- turns the other way round.
--
-- It is a kinematic body without collision (Collidable false): it is moved here every frame and nothing can push it. Every touch
-- hurts (hurtsOnTouch, like the acid frog): this script sends the EnemyNearPlayerEvent while the player's body overlaps the stone,
-- the i-frames of the player space the hits. It can not be destroyed.
---------------------------------------------------------------------------------------------------

local stone = nil;
local player = nil;
local stoneId = nil;
local kinematic = nil;
local center = nil;

local angle = 0;
local direction = 1;
local spinAngle = 0;
local restOrientation = nil;

OrbitStone = {}

OrbitStone["connect"] = function(gameObject)
    stone = AppStateManager:getGameObjectController():castGameObject(gameObject);
    stoneId = stone:getId();
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    kinematic = stone:getPhysicsActiveKinematicComponent();

    local name = stone:getName();
    local number = string.match(name, "_(%d+)$");
    center = nil;
    if (nil ~= number) then
        center = AppStateManager:getGameObjectController():getGameObjectFromName("OrbitCenter_" .. number);
    end
    if (nil == center or nil == kinematic) then
        log("[OrbitStone] '" .. name .. "' has no OrbitCenter_<n> or no PhysicsActiveKinematicComponent, it stays where it is.");
        center = nil;
        do return end;
    end

    -- The center of the block: its position is its lower left corner (ProceduralBlockComponent), one cell is 1 x 1.
    local delta = stone:getPosition() - getOrbitCenterPosition(center);
    angle = math.atan2(delta.y, delta.x);
    direction = 1;
    if (0 == tonumber(number) % 2) then
        direction = -1;
    end
    spinAngle = 0;
    restOrientation = stone:getOrientation();
end

OrbitStone["disconnect"] = function()
    stone = nil;
    player = nil;
    stoneId = nil;
    kinematic = nil;
    center = nil;
end

OrbitStone["update"] = function(dt)
    if (nil == center or nil == player) then
        do return end;
    end

    angle = angle + direction * ORBIT_STONE.angularSpeed * dt;
    spinAngle = spinAngle + direction * ORBIT_STONE.spinSpeed * dt;
    -- Keep the angles small, they run for the whole time in the level.
    if (angle > math.pi * 2) then
        angle = angle - math.pi * 2;
    elseif (angle < -math.pi * 2) then
        angle = angle + math.pi * 2;
    end
    if (spinAngle > math.pi * 2) then
        spinAngle = spinAngle - math.pi * 2;
    elseif (spinAngle < -math.pi * 2) then
        spinAngle = spinAngle + math.pi * 2;
    end

    local middle = getOrbitCenterPosition(center);
    local position = Vector3(middle.x + math.cos(angle) * ORBIT_STONE.radius, middle.y + math.sin(angle) * ORBIT_STONE.radius, middle.z);
    -- Rolls along its way: spin around z, a little tilted, so it does not look like a wheel.
    local orientation = restOrientation * Quaternion(Radian(-spinAngle), Vector3(0.2, 0.3, 1).normalisedCopy());
    kinematic:setPosition(position);
    kinematic:setOrientation(orientation);

    -- The body of the player: about 0.3 to each side, from the feet (position) 1.4 up, see the capsule in global.scene.
    local playerPosition = player:getPosition();
    local deltaY = position.y - playerPosition.y;
    if (math.abs(position.x - playerPosition.x) <= ORBIT_STONE.playerHalfWidth + ORBIT_STONE.stoneRadius
        and deltaY >= -ORBIT_STONE.stoneRadius and deltaY <= ORBIT_STONE.playerHeight + ORBIT_STONE.stoneRadius) then
        local eventData = {};
        eventData["enemyId"] = stoneId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end
