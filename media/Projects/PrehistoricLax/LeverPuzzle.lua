module("LeverPuzzle", package.seeall);
-- Scene: Level25

require("init");

---------------------------------------------------------------------------------------------------
-- A lever puzzle with a winch and a bridge (Level25, the way to the lightning), see LEVER_PUZZLES in init.lua.
--
-- The script sits on an empty game object ("LeverPuzzle") of the scene. Both levers are normal levers (TagName Lever, Pull), but they
-- are registered here as puzzle levers (registerPuzzleLever in init.lua): they can be pulled again and again, the pull is not stored
-- as a lever flag and the components of their ReferenceId are not activated. LeverState (PrehistoricLax.lua) calls onLever and says
-- the lines that come back.
--
-- The winch lever: every pull lowers the winch sliders one notch (winchStep). The pull after the last notch lets the ratchet go:
--   everything goes back to the start, the bridge too, and a jammed bridge comes loose.
-- The bridge lever: only while the rope is tight (winch at least one notch) the bridge goes up one step (bridgeStep), after the top
--   (bridgeMax) back to 0. With a slack rope (winch at 0) the bridge sinks (bridgeSabotage) and jams: the bridge lever does nothing
--   until the winch went round once.
--
-- The sliders are JointSliderActuators (DirectionChange and Repeat off). This script only sets their target position:
--   winch sliders: Pin 0 -1 0, target = notch * winchStep (down)
--   bridge slider: Pin 0 1 0, target = bridge (up, negative = down)
-- The state is a global value (flagPrefix + "_Winch" / "_Bridge" / "_Jam"), so it stays the same after a scene change and in the
-- save game, and is gone after a death (startNewRun clears the global values). Once the prize (the lightning) is taken, the levers
-- do nothing anymore.
--
-- Attention: the joints are created in the connect of their game objects, the order of the connects is not known. So the saved state
-- is applied in the first update (fast, restoreRate), not in connect.
---------------------------------------------------------------------------------------------------

local config = nil;
local winchSliders = {};
local bridgeSliders = {};
local winchLever = nil;
local bridgeLever = nil;

local state =
{
    winch = 0,
    bridge = 0,
    jammed = false,
    -- false until the first update moved the sliders to the saved state.
    restored = false,
    -- Seconds until the sliders get their normal linear rate again after the restore.
    restoreTimer = 0
};

local function getObject(name)
    if (nil == name) then
        return nil;
    end
    return AppStateManager:getGameObjectController():getGameObjectFromName(name);
end

local function key(suffix)
    return config.flagPrefix .. "_" .. suffix;
end

local function readNumber(suffix, default)
    if (false == isWorldStateActive()) then
        return default;
    end
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue(key(suffix));
    if (nil == globalValue) then
        return default;
    end
    return globalValue:getValueNumber();
end

local function saveState()
    local gameProgressModule = AppStateManager:getGameProgressModule();
    gameProgressModule:setGlobalNumberValue(key("Winch"), state.winch);
    gameProgressModule:setGlobalNumberValue(key("Bridge"), state.bridge);
    gameProgressModule:setGlobalNumberValue(key("Jam"), (true == state.jammed) and 1 or 0);
end

-- The JointSliderActuatorComponents of the named game objects.
local function collectSliders(names)
    local sliders = {};
    for i = 1, #names do
        local object = getObject(names[i]);
        local joint = nil;
        if (nil ~= object) then
            joint = object:getJointSliderActuatorComponent();
        end
        if (nil == joint) then
            log("[LeverPuzzle] Slider missing or without JointSliderActuatorComponent: " .. names[i]);
        else
            logPuzzleLever("Slider " .. names[i] .. ": target " .. tostring(joint:getTargetPosition()) .. ", min " .. tostring(joint:getMinStopDistance()) .. ", max " .. tostring(joint:getMaxStopDistance()));
            sliders[#sliders + 1] = joint;
        end
    end
    return sliders;
end

local function setRate(rate)
    for i = 1, #winchSliders do
        winchSliders[i]:setLinearRate(rate);
    end
    for i = 1, #bridgeSliders do
        bridgeSliders[i]:setLinearRate(rate);
    end
end

local function applyTargets()
    for i = 1, #winchSliders do
        winchSliders[i]:setTargetPosition(state.winch * config.winchStep);
    end
    for i = 1, #bridgeSliders do
        bridgeSliders[i]:setTargetPosition(state.bridge);
    end
end

-- The lightning is taken: deleted (applyWorldState) or flagged.
local function isPrizeTaken()
    if (nil == config.prize) then
        return false;
    end
    local prize = getObject(config.prize);
    if (nil == prize) then
        return true;
    end
    return true == isItemTaken(prize);
end

local function pullWinch()
    state.winch = state.winch + 1;
    if (state.winch >= config.winchNotches) then
        -- The ratchet lets go: everything back to the start, a jammed bridge comes loose.
        state.winch = 0;
        state.bridge = 0;
        state.jammed = false;
        return config.lines.winchReset;
    end
    return config.lines.winchNotch;
end

local function pullBridge()
    if (true == state.jammed) then
        return config.lines.bridgeJammed;
    end
    if (0 == state.winch) then
        -- Slack rope: the bridge sinks and jams. Pulled in the wrong order.
        state.bridge = config.bridgeSabotage;
        state.jammed = true;
        return config.lines.bridgeSabotage;
    end
    state.bridge = state.bridge + config.bridgeStep;
    if (state.bridge > config.bridgeMax + 0.01) then
        state.bridge = 0;
        return config.lines.bridgeDown;
    end
    return config.lines.bridgeUp;
end

-- Called by LeverState (PrehistoricLax.lua) through pullPuzzleLever. Returns the lines the player says, or nil.
local function onLever(lever)
    if (nil == config) then
        return nil;
    end
    if (true == isPrizeTaken()) then
        return config.lines.solved;
    end

    local lines = nil;
    if (lever:getId() == winchLever:getId()) then
        lines = pullWinch();
    else
        lines = pullBridge();
    end

    applyTargets();
    saveState();
    logPuzzleLever(lever:getName() .. " -> winch " .. tostring(state.winch) .. " (target " .. tostring(state.winch * config.winchStep) .. "), bridge " .. tostring(state.bridge) .. ", jammed " .. tostring(state.jammed));
    return lines;
end

LeverPuzzle = {}

LeverPuzzle["connect"] = function(gameObject)
    config = nil;
    if (nil ~= LEVER_PUZZLES) then
        config = LEVER_PUZZLES[AppStateManager:getGameProgressModule():getCurrentSceneName()];
    end
    if (nil == config) then
        log("[LeverPuzzle] No LEVER_PUZZLES entry for this scene.");
        do return end;
    end

    winchLever = getObject(config.winchLever);
    bridgeLever = getObject(config.bridgeLever);
    if (nil == winchLever or nil == bridgeLever) then
        log("[LeverPuzzle] Lever missing: " .. config.winchLever .. " / " .. config.bridgeLever);
        config = nil;
        do return end;
    end

    winchSliders = collectSliders(config.winchSliders);
    bridgeSliders = collectSliders(config.bridgeSliders);

    state.winch = math.floor(readNumber("Winch", 0) + 0.5);
    state.bridge = readNumber("Bridge", 0);
    state.jammed = readNumber("Jam", 0) > 0.5;
    state.restored = false;
    state.restoreTimer = 0;

    registerPuzzleLever(winchLever, onLever);
    registerPuzzleLever(bridgeLever, onLever);
    logPuzzleLever("Connected: winch " .. tostring(state.winch) .. ", bridge " .. tostring(state.bridge) .. ", jammed " .. tostring(state.jammed) .. ", " .. tostring(#winchSliders) .. " winch sliders, " .. tostring(#bridgeSliders) .. " bridge sliders");
end

LeverPuzzle["disconnect"] = function()
    if (nil ~= winchLever) then
        unregisterPuzzleLever(winchLever);
    end
    if (nil ~= bridgeLever) then
        unregisterPuzzleLever(bridgeLever);
    end
    config = nil;
    winchSliders = {};
    bridgeSliders = {};
    winchLever = nil;
    bridgeLever = nil;
end

LeverPuzzle["update"] = function(dt)
    if (nil == config) then
        do return end;
    end

    if (false == state.restored) then
        state.restored = true;
        -- A saved state: the sliders go there fast, then back to the normal rate.
        if (0 ~= state.winch or 0 ~= state.bridge) then
            setRate(config.restoreRate);
            state.restoreTimer = config.restoreTime;
        end
        applyTargets();
        do return end;
    end

    if (state.restoreTimer > 0) then
        state.restoreTimer = state.restoreTimer - dt;
        if (state.restoreTimer <= 0) then
            setRate(config.linearRate);
        end
    end
end
