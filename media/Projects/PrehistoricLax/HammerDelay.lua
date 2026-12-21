module("HammerDelay", package.seeall);
-- Scene: Level40

require("init");

---------------------------------------------------------------------------------------------------
-- Swing hammers that must not all come at the same time (Level40, HammerHandle_1 .. HammerHandle_5 side by side).
-- Put a LuaScriptComponent with this script (HasCommonScript true) on the game object with the JointHingeActuatorComponent (HammerHandle_N,
-- the root of the hammer compound). The delay of each hammer is in HAMMER_DELAYS[<name of the game object>] (seconds).
--
-- Why a script: every hinge starts at angle 0 at the same moment and swings with the same rate, so all hammers pass the lane of the player
-- together. A negated pin only mirrors the swing, the hammers still cross the middle together. So each hammer is held at angle 0 (target
-- angle 0, the joint stays) until its delay is over, then it gets its max angle limit as target again and swings on its own. With the same
-- angle rate the gap between the hammers stays the same for the whole level.
-- Attention: never setActivated(false) on the hinge for this: JointComponent::setActivated(false) releases the joint and the hammer falls.
--
-- One full swing of a hammer (-35 .. 35 .. -35 degree with 40 degree/s) takes 3.5 s and it crosses the middle every 1.75 s. The delays
-- below are 0.7 s apart, from right (where Lax comes from the sea) to left.
--
-- Attention: whether a common script runs one copy per game object or one shared copy, all hammers are kept in 'hammers' by id and update
-- steps each of them with dt / count of connected hammers, like Boat.lua does. So it works either way.
---------------------------------------------------------------------------------------------------

HAMMER_DELAYS =
{
    HammerHandle_3 = 0.0,
    HammerHandle_2 = 0.7,
    HammerHandle_1 = 1.4,
    HammerHandle_4 = 2.1,
    HammerHandle_5 = 2.8
};

local hammers = {};
local hammerCount = 0;

HammerDelay = {}

local function releaseHammer(hammer)
    hammer.released = true;
    -- The direction the hinge has after connect (see JointHingeActuatorComponent::connect): towards the max angle limit.
    hammer.hinge:setTargetAngle(hammer.hinge:getMaxAngleLimit());
end

local function updateHammer(hammer, dt)
    if (true == hammer.released) then
        do return end;
    end

    -- First update: the joint exists now (it may be created after the connect of this script) and already got its target from its own
    -- connect. It is held where it hangs.
    if (false == hammer.held) then
        hammer.held = true;
        if (hammer.delay <= 0.0) then
            releaseHammer(hammer);
            do return end;
        end
        hammer.hinge:setTargetAngle(Degree(0));
    end

    hammer.time = hammer.time + dt;
    if (hammer.time >= hammer.delay) then
        releaseHammer(hammer);
    end
end

HammerDelay["connect"] = function(gameObject)
    local hammerGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local name = hammerGameObject:getName();
    local delay = HAMMER_DELAYS[name];
    if (nil == delay) then
        log("[HammerDelay] " .. name .. " has no entry in HAMMER_DELAYS, it swings without delay.");
        do return end;
    end
    local hinge = hammerGameObject:getJointHingeActuatorComponent();
    if (nil == hinge) then
        log("[HammerDelay] " .. name .. " has no JointHingeActuatorComponent, it does nothing.");
        do return end;
    end

    local id = hammerGameObject:getId();
    if (nil == hammers[id]) then
        hammerCount = hammerCount + 1;
    end
    hammers[id] =
    {
        name = name,
        hinge = hinge,
        -- The Target Angle attribute is set back on disconnect, so a scene saved after a test run keeps its value.
        targetAngle = hinge:getTargetAngle(),
        delay = delay,
        time = 0.0,
        held = false,
        released = false
    };
end

HammerDelay["disconnect"] = function()
    for id, hammer in pairs(hammers) do
        hammer.hinge:setTargetAngle(hammer.targetAngle);
    end
    hammers = {};
    hammerCount = 0;
end

HammerDelay["update"] = function(dt)
    if (0 == hammerCount) then
        do return end;
    end
    -- Every hammer calls update (common script), see the header.
    local step = dt / hammerCount;
    for id, hammer in pairs(hammers) do
        updateHammer(hammer, step);
    end
end
