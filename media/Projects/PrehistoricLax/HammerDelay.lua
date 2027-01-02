module("HammerDelay", package.seeall);
-- Scene: Level15, Level40

require("init");

---------------------------------------------------------------------------------------------------
-- Swing hammers: start delay and swing sound (Level15 HammerHandle_0, Level40 HammerHandle_0 .. HammerHandle_9).
-- Put a LuaScriptComponent with this script (HasCommonScript true) on the game object with the JointHingeActuatorComponent (HammerHandle_N,
-- the root of the hammer compound).
--
-- 1) Start delay: hammers that must not all come at the same time (Level40, HammerHandle_1 .. HammerHandle_5 side by side). The delay of
-- each hammer is in HAMMER_DELAYS[<name of the game object>] (seconds). Hammers without an entry swing at once.
-- Why a script: every hinge starts at angle 0 at the same moment and swings with the same rate, so all hammers pass the lane of the player
-- together. A negated pin only mirrors the swing, the hammers still cross the middle together. So each hammer is held at angle 0 (target
-- angle 0, the joint stays) until its delay is over, then it gets its max angle limit as target again and swings on its own. With the same
-- angle rate the gap between the hammers stays the same for the whole level.
-- Attention: never setActivated(false) on the hinge for this: JointComponent::setActivated(false) releases the joint and the hammer falls.
--
-- One full swing of a hammer (-35 .. 35 .. -35 degree with 40 degree/s) takes 3.5 s and it crosses the middle every 1.75 s. The delays
-- below are 0.7 s apart, from right (where Lax comes from the sea) to left.
--
-- 2) Swing sound: the whoosh (SimpleSoundComponent of the hammer, Loop false, Activated false) is played once each time the hammer passes
-- the middle, no matter how fast the hinge swings. A looped whoosh (0.43 s) repeated itself several times per swing.
-- The middle is where the hammer hangs at connect. The body velocity tells when the hammer will get there: the sound is started
-- HAMMER_WHOOSH_LEAD seconds before, so the loudest part of the whoosh is at the lowest point of the swing. After the hammer passed the
-- middle (it moves away from it again) the next pass may play the sound again.
-- The reactOnTargetAngleReached callback of the hinge can not be used for this: with Repeat true it is never called.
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

-- Half the length of whoosh2.wav (0.43 s): the sound starts this long before the hammer passes the middle.
local HAMMER_WHOOSH_LEAD = 0.2;
-- The hammer must be this far (meter, horizontal) from the middle once, so that the direction of the swing is known.
local HAMMER_SWING_AXIS_DISTANCE = 0.1;

local hammers = {};
local hammerCount = 0;

HammerDelay = {}

local function releaseHammer(hammer)
    hammer.released = true;
    -- The direction the hinge has after connect (see JointHingeActuatorComponent::connect): towards the max angle limit.
    hammer.hinge:setTargetAngle(hammer.hinge:getMaxAngleLimit());
end

local function updateWhoosh(hammer)
    if (nil == hammer.sound or nil == hammer.physics) then
        do return end;
    end

    local position = hammer.physics:getPosition();
    if (nil == hammer.middle) then
        -- First update: the body exists now and the hammer still hangs in the middle.
        hammer.middle = position;
        do return end;
    end

    local offset = position - hammer.middle;
    offset.y = 0.0;

    if (nil == hammer.axis) then
        if (offset:length() < HAMMER_SWING_AXIS_DISTANCE) then
            do return end;
        end
        hammer.axis = offset:normalisedCopy();
    end

    local distance = offset:dotProduct(hammer.axis);
    local speed = hammer.physics:getVelocity():dotProduct(hammer.axis);

    -- Moving away from the middle (or standing): the pass is over, the next one may whoosh again.
    if (distance * speed >= 0.0) then
        hammer.whooshed = false;
        do return end;
    end

    if (true == hammer.whooshed) then
        do return end;
    end

    -- Moving towards the middle: time until the hammer is there.
    local timeToMiddle = -distance / speed;
    if (timeToMiddle <= HAMMER_WHOOSH_LEAD) then
        hammer.whooshed = true;
        hammer.sound:setActivated(true);
    end
end

local function updateHammer(hammer, dt)
    if (false == hammer.released) then
        -- First update: the joint exists now (it may be created after the connect of this script) and already got its target from its own
        -- connect. It is held where it hangs.
        if (false == hammer.held) then
            hammer.held = true;
            if (hammer.delay <= 0.0) then
                releaseHammer(hammer);
            else
                hammer.hinge:setTargetAngle(Degree(0));
            end
        else
            hammer.time = hammer.time + dt;
            if (hammer.time >= hammer.delay) then
                releaseHammer(hammer);
            end
        end
    end

    updateWhoosh(hammer);
end

HammerDelay["connect"] = function(gameObject)
    local hammerGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local name = hammerGameObject:getName();
    local hinge = hammerGameObject:getJointHingeActuatorComponent();
    if (nil == hinge) then
        log("[HammerDelay] " .. name .. " has no JointHingeActuatorComponent, it does nothing.");
        do return end;
    end

    local delay = HAMMER_DELAYS[name];
    if (nil == delay) then
        delay = 0.0;
    end

    local sound = hammerGameObject:getSimpleSoundComponent();
    if (nil == sound) then
        log("[HammerDelay] " .. name .. " has no SimpleSoundComponent, it swings without sound.");
    end

    local id = hammerGameObject:getId();
    if (nil == hammers[id]) then
        hammerCount = hammerCount + 1;
    end
    hammers[id] =
    {
        name = name,
        hinge = hinge,
        physics = hammerGameObject:getPhysicsActiveComponent(),
        sound = sound,
        -- The Target Angle attribute is set back on disconnect, so a scene saved after a test run keeps its value.
        targetAngle = hinge:getTargetAngle(),
        delay = delay,
        time = 0.0,
        held = false,
        released = false,
        middle = nil,
        axis = nil,
        whooshed = false
    };
end

HammerDelay["disconnect"] = function()
    for id, hammer in pairs(hammers) do
        hammer.hinge:setTargetAngle(hammer.targetAngle);
        if (nil ~= hammer.sound) then
            hammer.sound:setActivated(false);
        end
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
