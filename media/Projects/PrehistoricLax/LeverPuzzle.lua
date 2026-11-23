module("LeverPuzzle", package.seeall);
-- Scene: Level25

---------------------------------------------------------------------------------------------------
-- Lever puzzles: levers that must be pulled in the right order (Level25: right, left, right, the way to the lightning), see
-- LEVER_PUZZLES in init.lua.
--
-- Referenced by PrehistoricLax.lua (local LeverPuzzle = require("LeverPuzzle"), like PyramidPuzzle.lua), so no LuaScriptComponent
-- and no game object is needed: initLeverPuzzle (connect) calls setup, resetLeverPuzzle (disconnect) reset, updateLeverPuzzle
-- (update) update, isPuzzleLever (performAction 'pullLever') isLever and pullPuzzleLever (LeverState enter) pull.
-- The globals of init.lua are reachable through package.seeall (no require("init") here: it would run init.lua once more).
--
-- Every right pull is one step further: the gates (sliders) move to the targets of that step. A wrong pull lets everything rattle
-- back to the start. A puzzle lever can be pulled again and again: the pull is not stored as a lever flag, the components of its
-- ReferenceId are not activated and the lever swings back to the middle (LeverState exit).
--
-- The step is a global value (flagPrefix + "_Step"), so it stays the same after a scene change and in the save game, and is gone
-- after a death (startNewRun clears the global values). Once the prize (the lightning) is taken, the levers do nothing anymore.
--
-- Attention: the scene name. GameProgressModule:getCurrentSceneName() is NOT the plain scene name ("PrehistoricLax/Level25", set by
-- the ExitComponents), so LEVER_PUZZLES["Level25"] was never found and the levers stayed normal levers. Core:getSceneName() is used.
-- Attention: the joints are created after the connect of all scripts (connectJoints). So the sliders are looked up and the saved
-- step is applied in the first update (fast, restoreRate), not in setup.
---------------------------------------------------------------------------------------------------

local state =
{
    config = nil,
    sceneName = "",
    -- { joint = JointSliderActuatorComponent, targets = { ... } } per gate.
    gates = {},
    -- 0 = start, n = n right pulls.
    step = 0,
    -- false until the first update found the sliders and moved them to the saved step.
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

-- The plain scene name ("Level25"). getCurrentSceneName() of the GameProgressModule has the project in front.
local function getSceneName()
    local sceneName = Core:getSceneName() or "";
    if ("" == sceneName) then
        sceneName = AppStateManager:getGameProgressModule():getCurrentSceneName() or "";
    end
    local slash = string.find(sceneName, "/[^/]*$");
    if (nil ~= slash) then
        sceneName = string.sub(sceneName, slash + 1);
    end
    return sceneName;
end

local function key(suffix)
    return state.config.flagPrefix .. "_" .. suffix;
end

local function readStep()
    if (false == isWorldStateActive()) then
        return 0;
    end
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue(key("Step"));
    if (nil == globalValue) then
        return 0;
    end
    local step = math.floor(globalValue:getValueNumber() + 0.5);
    if (step < 0 or step > #state.config.sequence) then
        return 0;
    end
    return step;
end

local function saveStep()
    AppStateManager:getGameProgressModule():setGlobalNumberValue(key("Step"), state.step);
end

local function logStep(text)
    logPuzzleLever(text .. ": step " .. tostring(state.step) .. " of " .. tostring(#state.config.sequence));
end

-- The JointSliderActuatorComponents of the gates.
local function collectGates()
    local gates = {};
    for i = 1, #state.config.gates do
        local gate = state.config.gates[i];
        local object = getObject(gate.slider);
        local joint = nil;
        if (nil ~= object) then
            joint = object:getJointSliderActuatorComponent();
        end
        if (nil == joint) then
            logPuzzleLever("Slider missing or without JointSliderActuatorComponent: " .. gate.slider);
        else
            logPuzzleLever("Slider " .. gate.slider .. ": min " .. tostring(joint:getMinStopDistance()) .. ", max " .. tostring(joint:getMaxStopDistance()));
            gates[#gates + 1] = { joint = joint, targets = gate.targets };
        end
    end
    return gates;
end

local function setRate(rate)
    for i = 1, #state.gates do
        state.gates[i].joint:setLinearRate(rate);
    end
end

local function applyTargets()
    for i = 1, #state.gates do
        local target = state.gates[i].targets[state.step + 1] or 0;
        state.gates[i].joint:setTargetPosition(target);
    end
end

-- Looks up the sliders and moves them to the saved step. Called in the first update (or by the first pull, if that comes first).
local function restore()
    state.restored = true;
    state.gates = collectGates();
    -- A saved step: the sliders go there fast, then back to the normal rate.
    if (state.step > 0) then
        setRate(state.config.restoreRate);
        state.restoreTimer = state.config.restoreTime;
    end
    applyTargets();
    logStep("Restored");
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

-- Called in the connect of PrehistoricLax.lua. Reads the entry of the current scene and the saved step.
function setup()
    state.config = nil;
    state.gates = {};
    state.step = 0;
    state.restored = false;
    state.restoreTimer = 0;

    state.sceneName = getSceneName();
    if (nil == LEVER_PUZZLES or nil == LEVER_PUZZLES[state.sceneName]) then
        logPuzzleLever("No lever puzzle in scene '" .. state.sceneName .. "'");
        do return end;
    end
    state.config = LEVER_PUZZLES[state.sceneName];
    state.step = readStep();
    logStep("Setup " .. state.sceneName);
end

-- Called in the disconnect of PrehistoricLax.lua.
function reset()
    state.config = nil;
    state.gates = {};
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

-- true: the lever is one of the levers of the puzzle of this scene.
function isLever(lever)
    if (nil == lever) then
        return false;
    end
    if (nil == state.config) then
        -- setup ran before the scene name was known: try again.
        setup();
        if (nil == state.config) then
            return false;
        end
    end
    local name = lever:getName();
    for i = 1, #state.config.sequence do
        if (name == state.config.sequence[i]) then
            return true;
        end
    end
    return false;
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
    local expected = state.config.sequence[state.step + 1];
    if (nil ~= expected and lever:getName() == expected) then
        state.step = state.step + 1;
        lines = state.config.lines.steps[state.step];
    else
        -- Wrong lever (or pulled again after the last step): everything back to the start.
        state.step = 0;
        lines = state.config.lines.wrong;
    end

    applyTargets();
    saveStep();
    logStep("Pull " .. lever:getName() .. " (expected " .. tostring(expected) .. ")");
    return lines;
end
