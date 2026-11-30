module("OneWayGate", package.seeall);
-- Scene: Level36 (and every other level with a one-way wall)

require("init");

---------------------------------------------------------------------------------------------------
-- The arrows of a one-way wall (physics block with Category OneWayRight / OneWayLeft, half transparent datablock OneWayGate).
-- Game object: ProceduralFlowCurtainComponent (Flow Datablock OneWayArrows, Foam off) + this script, TagName OneWayRight or
-- OneWayLeft. The curtain is turned by 90 degrees around Z, so its texture does not fall down but runs in the direction one may pass:
--   OneWayRight: rotation +90 (qw 0.7071 qz 0.7071), the node sits on the RIGHT edge of the wall, the curtain reaches 'Height' to the left.
--   OneWayLeft:  rotation -90 (qw 0.7071 qz -0.7071), the node sits on the LEFT edge, the curtain reaches 'Height' to the right.
-- 'Width' is the height of the wall in the world (centred on the node's y).
--
-- Comes the player from the wrong side up to the wall, the arrows flash red once (FLASH_COLOUR, back to the normal colour within
-- FLASH_TIME seconds). Again only after he stepped back REARM_DISTANCE metres. The colour runs over setFlowColour (cheap, no new clone).
--
-- Attention: one script for all gates (HasCommonScript), so connect runs once per gate and update once per gate and frame. The gates
-- are therefore kept in a list, and every update call works on the next gate in turn.
---------------------------------------------------------------------------------------------------

OneWayGate = {}

-- Red of the flash and its duration in seconds.
local FLASH_COLOUR = Vector3(1.0, 0.15, 0.1);
local FLASH_TIME = 0.6;
-- Metres in front of the blocked face of the wall at which the flash comes (the player's position is his middle, about 0.4 m from
-- his front), and from which on it is armed again.
local FLASH_DISTANCE = 0.9;
local REARM_DISTANCE = 1.5;

-- { curtain, minX, maxX, minY, maxY, blockedRight, baseColour, baseOpacity, armed, flashTimer }, one per gate, and the gate of the
-- next update call.
local gateList = {};
local nextGate = 0;
local player = nil;

local function getPlayer()
    if (nil == player) then
        player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    end
    return player;
end

-- Distance of the player in front of the blocked face (negative: not on the blocked side), nil: not at the height of the wall.
local function getBlockedSideDistance(gate)
    local thePlayer = getPlayer();
    if (nil == thePlayer) then
        return nil;
    end
    local position = thePlayer:getPosition();
    -- Feet plus half a metre: the middle of his body is what has to be at the height of the wall.
    local middleY = position.y + 0.5;
    if (middleY < gate.minY - 0.2 or middleY > gate.maxY + 0.2) then
        return nil;
    end
    if (true == gate.blockedRight) then
        return position.x - gate.maxX;
    end
    return gate.minX - position.x;
end

local function setGateColour(gate, strength)
    local base = gate.baseColour;
    local colour = Vector3(base.x + (FLASH_COLOUR.x - base.x) * strength, base.y + (FLASH_COLOUR.y - base.y) * strength,
                           base.z + (FLASH_COLOUR.z - base.z) * strength);
    gate.curtain:setFlowColour(colour, gate.baseOpacity + (1.0 - gate.baseOpacity) * strength);
end

local function updateGate(gate, dt)
    local distance = getBlockedSideDistance(gate);
    if (nil == distance or distance < 0 or distance > REARM_DISTANCE) then
        gate.armed = true;
    elseif (true == gate.armed and distance <= FLASH_DISTANCE) then
        gate.armed = false;
        gate.flashTimer = FLASH_TIME;
        setGateColour(gate, 1.0);
        do return end;
    end

    if (gate.flashTimer > 0) then
        gate.flashTimer = gate.flashTimer - dt;
        if (gate.flashTimer <= 0) then
            gate.flashTimer = 0;
            setGateColour(gate, 0.0);
        else
            local strength = gate.flashTimer / FLASH_TIME;
            setGateColour(gate, strength * strength);
        end
    end
end

OneWayGate["connect"] = function(gameObject)
    local gateGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local curtain = gateGameObject:getProceduralFlowCurtainComponent();
    if (nil == curtain) then
        log("[OneWayGate] " .. gateGameObject:getName() .. " has no ProceduralFlowCurtainComponent.");
        do return end;
    end
    player = nil;

    local position = gateGameObject:getPosition();
    local length = curtain:getHeight();
    local halfWidth = curtain:getWidth() * 0.5;
    local gate =
    {
        curtain = curtain,
        minY = position.y - halfWidth,
        maxY = position.y + halfWidth,
        blockedRight = "OneWayLeft" ~= gateGameObject:getTagName(),
        baseColour = Vector3(curtain:getFlowColourRed(), curtain:getFlowColourGreen(), curtain:getFlowColourBlue()),
        baseOpacity = curtain:getFlowOpacity(),
        armed = true,
        flashTimer = 0
    };
    if (true == gate.blockedRight) then
        gate.minX = position.x - length;
        gate.maxX = position.x;
    else
        gate.minX = position.x;
        gate.maxX = position.x + length;
    end
    table.insert(gateList, gate);
end

OneWayGate["disconnect"] = function()
    -- Back to the normal colour, in case it was flashing.
    for index, gate in ipairs(gateList) do
        if (gate.flashTimer > 0) then
            setGateColour(gate, 0.0);
        end
    end
    gateList = {};
    nextGate = 0;
    player = nil;
end

OneWayGate["update"] = function(dt)
    -- Called once per gate and frame (HasCommonScript): every call takes the next gate in turn, so each gate gets exactly one dt per frame.
    if (0 == #gateList) then
        do return end;
    end
    nextGate = nextGate % #gateList + 1;
    updateGate(gateList[nextGate], dt);
end
