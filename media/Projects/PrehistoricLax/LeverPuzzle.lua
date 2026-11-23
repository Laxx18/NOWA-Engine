module("LeverPuzzle", package.seeall);
-- Scene: Level25

---------------------------------------------------------------------------------------------------
-- A lever puzzle with a winch and a bridge (Level25, the way to the lightning), see LEVER_PUZZLES in init.lua.
--
-- No LuaScriptComponent: this is a module like PyramidPuzzle.lua. PrehistoricLax.lua requires it and calls setup (connect), reset
-- (disconnect), update (every frame), isLever (performAction 'pullLever') and pull (LeverState enter). The levers are known by
-- their names in LEVER_PUZZLES of the current scene. A scene without an entry simply has no lever puzzle.
-- The globals of init.lua are reachable through package.seeall (no require("init") here: it would run init.lua once more).
--
-- Both levers are normal levers (TagName Lever, Pull), but a puzzle lever can be pulled again and again: the pull is not stored as a
-- lever flag, the components of its ReferenceId are not activated and the lever swings back to the middle (LeverState exit).
--
-- The winch lever: every pull lowers the winch sliders one notch (winchStep). The pull after the last notch lets the ratchet go:
--   everything goes back to the start, the bridge too, and a jammed bridge comes loose.
-- The bridge lever: only while the rope is tight (winch at least one notch) the bridge goes up one step (bridgeStep), after the top
--   (bridgeMax) back to 0. With a slack rope (winch at 0) the bridge sinks (bridgeSabotage) and jams: the bridge lever does nothing
--   until the winch went round once.
--
-- The sliders are JointSliderActuators (DirectionChange and Repeat off). This module only sets their target position:
--   winch sliders: Pin 0 -1 0, target = notch * winchStep (down)
--   bridge slider: Pin 0 1 0, target = bridge (up, negative = down)
-- The state is a global value (flagPrefix + "_Winch" / "_Bridge" / "_Jam"), so it stays the same after a scene change and in the
-- save game, and is gone after a death (startNewRun clears the global values). Once the prize (the lightning) is taken, the levers
-- do nothing anymore.
--
-- Attention: the joints are created after the connect of all scripts (connectJoints). So the sliders are looked up and the saved
-- state is applied in the first update (fast, restoreRate), not in setup.
---------------------------------------------------------------------------------------------------

local state =
{
    config = nil,
    winchSliders = {},
    bridgeSliders = {},
    winch = 0,
    bridge = 0,
    jammed = false,
    -- false until the first update found the sliders and moved them to the saved state.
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
    return state.config.flagPrefix .. "_" .. suffix;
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

local function logState(text)
    logPuzzleLever(text .. ": winch " .. tostring(state.winch) .. ", bridge " .. tostring(state.bridge) .. ", jammed " .. tostring(state.jammed));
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
            logPuzzleLever("Slider missing or without JointSliderActuatorComponent: " .. names[i]);
        else
            logPuzzleLever("Slider " .. names[i] .. ": target " .. tostring(joint:getTargetPosition()) .. ", min " .. tostring(joint:getMinStopDistance()) .. ", max " .. tostring(joint:getMaxStopDistance()));
            sliders[#sliders + 1] = joint;
        end
    end
    return sliders;
end

local function setRate(rate)
    for i = 1, #state.winchSliders do
        state.winchSliders[i]:setLinearRate(rate);
    end
    for i = 1, #state.bridgeSliders do
        state.bridgeSliders[i]:setLinearRate(rate);
    end
end

local function applyTargets()
    for i = 1, #state.winchSliders do
        state.winchSliders[i]:setTargetPosition(state.winch * state.config.winchStep);
    end
    for i = 1, #state.bridgeSliders do
        state.bridgeSliders[i]:setTargetPosition(state.bridge);
    end
end

-- Looks up the sliders and moves them to the saved state. Called in the first update (or by the first pull, if that comes first).
local function restore()
    state.restored = true;
    state.winchSliders = collectSliders(state.config.winchSliders);
    state.bridgeSliders = collectSliders(state.config.bridgeSliders);
    -- A saved state: the sliders go there fast, then back to the normal rate.
    if (0 ~= state.winch or 0 ~= state.bridge) then
        setRate(state.config.restoreRate);
        state.restoreTimer = state.config.restoreTime;
    end
    applyTargets();
    logState("Restored");
end

-- The lightning is taken: deleted (applyWorldState) or flagged.
local function isPrizeTaken()
    if (nil == state.config.prize) then
        return false;
    end
    local prize = getObject(state.config.prize);
    if (nil == prize) then
        return true;
    end
    return true == isItemTaken(prize);
end

local function pullWinch()
    state.winch = state.winch + 1;
    if (state.winch >= state.config.winchNotches) then
        -- The ratchet lets go: everything back to the start, a jammed bridge comes loose.
        state.winch = 0;
        state.bridge = 0;
        state.jammed = false;
        return state.config.lines.winchReset;
    end
    return state.config.lines.winchNotch;
end

local function pullBridge()
    if (true == state.jammed) then
        return state.config.lines.bridgeJammed;
    end
    if (0 == state.winch) then
        -- Slack rope: the bridge sinks and jams. Pulled in the wrong order.
        state.bridge = state.config.bridgeSabotage;
        state.jammed = true;
        return state.config.lines.bridgeSabotage;
    end
    state.bridge = state.bridge + state.config.bridgeStep;
    if (state.bridge > state.config.bridgeMax + 0.01) then
        state.bridge = 0;
        return state.config.lines.bridgeDown;
    end
    return state.config.lines.bridgeUp;
end

-- Called in the connect of PrehistoricLax.lua. Reads the entry of the current scene and the saved state.
function setup()
    state.config = nil;
    state.winchSliders = {};
    state.bridgeSliders = {};
    state.restored = false;
    state.restoreTimer = 0;

    local sceneName = AppStateManager:getGameProgressModule():getCurrentSceneName();
    if (nil == LEVER_PUZZLES or nil == LEVER_PUZZLES[sceneName]) then
        do return end;
    end
    state.config = LEVER_PUZZLES[sceneName];

    state.winch = math.floor(readNumber("Winch", 0) + 0.5);
    state.bridge = readNumber("Bridge", 0);
    state.jammed = readNumber("Jam", 0) > 0.5;
    logState("Setup " .. sceneName .. " (levers " .. state.config.winchLever .. " / " .. state.config.bridgeLever .. ")");
end

-- Called in the disconnect of PrehistoricLax.lua.
function reset()
    state.config = nil;
    state.winchSliders = {};
    state.bridgeSliders = {};
    state.restored = false;
    state.restoreTimer = 0;
end

-- Called every frame by PrehistoricLax.lua.
function update(dt)
    if (nil == state.config) then
        do return end;
    end

    if (false == state.restored) then
        restore();
        do return end;
    end

    if (state.restoreTimer > 0) then
        state.restoreTimer = state.restoreTimer - dt;
        if (state.restoreTimer <= 0) then
            setRate(state.config.linearRate);
        end
    end
end

-- true: the lever is one of the two levers of the puzzle of this scene.
function isLever(lever)
    if (nil == state.config or nil == lever) then
        return false;
    end
    local name = lever:getName();
    return name == state.config.winchLever or name == state.config.bridgeLever;
end

-- Called by LeverState (PrehistoricLax.lua). Returns the lines the player says, or nil.
function pull(lever)
    if (false == isLever(lever)) then
        return nil;
    end
    if (false == state.restored) then
        restore();
    end
    if (true == isPrizeTaken()) then
        return state.config.lines.solved;
    end

    local lines = nil;
    if (lever:getName() == state.config.winchLever) then
        lines = pullWinch();
    else
        lines = pullBridge();
    end

    applyTargets();
    saveState();
    logState("Pull " .. lever:getName());
    return lines;
end
