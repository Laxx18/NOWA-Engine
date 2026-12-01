module("ConveyorLever", package.seeall);

---------------------------------------------------------------------------------------------------
-- Conveyor levers: every pull turns the conveyor belts around, so they run the other way, see CONVEYOR_LEVER in init.lua. Works in every
-- scene, nothing to register per level:
--   - the lever: a normal lever (TagName Lever, JointHingeActuatorComponent) whose NAME starts with CONVEYOR_LEVER.leverNamePrefix
--     ("ConveyorLever_0", "ConveyorLever_1" ...)
--   - the belts: every game object of the scene with the TagName CONVEYOR_LEVER.conveyorTagName ("ConveyorMechanics"). Each of them
--     negates its OWN direction, so one belt to the left and one to the right swap both.
--
-- Referenced by PrehistoricLax.lua (local ConveyorLever = require("ConveyorLever"), like LeverPuzzle.lua), so no LuaScriptComponent and
-- no game object is needed: initLeverPuzzle (connect) calls setup, resetLeverPuzzle (disconnect) reset, updateLeverPuzzle (update)
-- update, isPuzzleLever (performAction 'pullLever') isLever and pullPuzzleLever (LeverState enter) pull. Like a puzzle lever it can be
-- pulled again and again and swings back to the middle afterwards.
-- The globals of init.lua are reachable through package.seeall (no require("init") here: it would run init.lua once more).
--
-- How a belt is turned: the push of the conveyor (global.scene, PhysicsMaterialComponents Conveyor/Player, Enemy, Object with
-- ContactDirection 1 0 0) is turned by the orientation of the belt's body, and the scrolling texture of the
-- ProceduralConveyorLoopComponent runs in the space of its mesh. So the belt is turned by 180 degrees around Y (like the belts that run
-- to the left in Level6/9/10). Its mesh starts at the origin and goes 'Belt Length' along local X, so it is moved by the belt length
-- as well: it lies exactly where it was, only the other way round. Once per pull, no per frame setPosition.
-- Attention: the belts are static game objects. Turning the body turns the push, but the static scene node is not drawn again (a static
-- node needs notifyStaticDirty), so the belt was drawn as before and its texture still ran the old way. The mesh looks the same both ways
-- round, so the picture is fixed by the sign of 'Belt Speed' instead: it is negated while the body is turned against the direction it had
-- when the scene was loaded, and set back to the scene value on disconnect (so the editor never saves a negated speed).
--
-- The direction is stored per belt as the world direction of the push (global value "ConveyorLever_<Scene>_<Belt name>": 1 = to the
-- right, -1 = to the left), not as 'turned or not'. So a scene that comes back with a belt that is already turned (scene snapshot) is not
-- turned twice: the belt is only turned when its direction differs from the stored one. A death clears the global values.
-- Attention: the bodies are complete in the first update, so the stored directions are applied there, not in setup.
---------------------------------------------------------------------------------------------------

local state =
{
    sceneName = "",
    -- false until the first update applied the stored directions.
    restored = false,
    -- Per belt name: { direction, speed } as loaded with the scene (the direction the drawn belt has, and its 'Belt Speed').
    loaded = {}
};

-- The plain scene name ("Level37"). getCurrentSceneName() of the GameProgressModule has the project in front.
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

local function key(conveyor)
    return "ConveyorLever_" .. state.sceneName .. "_" .. conveyor:getName();
end

-- All belts of the scene: { object, loop, physics }. Belts without the components are skipped (with a log line).
-- Attention: the table of getGameObjectsFromTagName starts at index 0, so pairs and not ipairs.
local function collectBelts()
    local belts = {};
    local objects = AppStateManager:getGameObjectController():getGameObjectsFromTagName(CONVEYOR_LEVER.conveyorTagName);
    for _, conveyor in pairs(objects) do
        local loop = conveyor:getProceduralConveyorLoopComponent();
        local physics = conveyor:getPhysicsArtifactComponent();
        if (nil == loop or nil == physics) then
            logPuzzleLever("Conveyor " .. conveyor:getName() .. " needs a ProceduralConveyorLoopComponent and a PhysicsArtifactComponent");
        else
            belts[#belts + 1] = { object = conveyor, loop = loop, physics = physics };
        end
    end
    return belts;
end

-- 1: the belt pushes to the right (+X), -1: to the left.
local function getDirection(belt)
    local along = belt.physics:getOrientation() * Vector3(1, 0, 0);
    if (along.x < 0) then
        return -1;
    end
    return 1;
end

-- The stored direction, or nil if no lever turned the belt in this run.
local function readDirection(belt)
    if (false == isWorldStateActive()) then
        return nil;
    end
    local globalValue = AppStateManager:getGameProgressModule():getGlobalValue(key(belt.object));
    if (nil == globalValue) then
        return nil;
    end
    if (globalValue:getValueNumber() < 0) then
        return -1;
    end
    return 1;
end

-- 180 degrees around Y, moved by the belt length along its old X: the same spot, the other direction.
local function turnBelt(belt)
    local orientation = belt.physics:getOrientation();
    local position = belt.physics:getPosition();
    local along = orientation * Vector3(1, 0, 0);
    belt.physics:setPosition(position + along * belt.loop:getBeltLength());
    belt.physics:setOrientation(orientation * Quaternion(Radian(math.pi), Vector3(0, 1, 0)));
end

-- The scrolling texture runs with the push: the scene 'Belt Speed' while the body has its loaded direction, negated while it is turned.
local function syncBeltSpeed(belt)
    local loaded = state.loaded[belt.object:getName()];
    if (nil == loaded) then
        do return end;
    end
    if (getDirection(belt) == loaded.direction) then
        belt.loop:setBeltSpeed(loaded.speed);
    else
        belt.loop:setBeltSpeed(-loaded.speed);
    end
end

-- Remembers direction and 'Belt Speed' of every belt as loaded with the scene, before anything is turned.
local function rememberLoaded(belts)
    for i = 1, #belts do
        local name = belts[i].object:getName();
        if (nil == state.loaded[name]) then
            state.loaded[name] = { direction = getDirection(belts[i]), speed = belts[i].loop:getBeltSpeed() };
        end
    end
end

-- Brings every belt of the scene to its stored direction. Called in the first update (or by the first pull, if that comes first).
local function restore()
    state.restored = true;
    local belts = collectBelts();
    rememberLoaded(belts);
    for i = 1, #belts do
        local wanted = readDirection(belts[i]);
        if (nil ~= wanted and wanted ~= getDirection(belts[i])) then
            turnBelt(belts[i]);
            logPuzzleLever("Restored conveyor " .. belts[i].object:getName() .. ": direction " .. tostring(wanted));
        end
        syncBeltSpeed(belts[i]);
    end
end

-- Called in the connect of PrehistoricLax.lua.
function setup()
    state.sceneName = getSceneName();
    state.restored = false;
    state.loaded = {};
end

-- Called in the disconnect of PrehistoricLax.lua.
function reset()
    -- 'Belt Speed' back to the scene value, the editor must not save a negated one.
    local belts = collectBelts();
    for i = 1, #belts do
        local loaded = state.loaded[belts[i].object:getName()];
        if (nil ~= loaded) then
            belts[i].loop:setBeltSpeed(loaded.speed);
        end
    end
    state.restored = false;
    state.loaded = {};
end

-- Called every frame by PrehistoricLax.lua. Only the first update does something.
function update(dt)
    if (true == state.restored) then
        do return end;
    end
    restore();
end

-- true: the lever turns the conveyors (its name starts with CONVEYOR_LEVER.leverNamePrefix).
function isLever(lever)
    if (nil == lever) then
        return false;
    end
    local prefix = CONVEYOR_LEVER.leverNamePrefix;
    return string.sub(lever:getName(), 1, string.len(prefix)) == prefix;
end

-- Called by LeverState (PrehistoricLax.lua). Turns every belt of the scene and returns the lines the player says, or nil.
function pull(lever)
    if (false == isLever(lever)) then
        return nil;
    end
    if ("" == state.sceneName) then
        setup();
    end
    if (false == state.restored) then
        restore();
    end

    local belts = collectBelts();
    if (0 == #belts) then
        logPuzzleLever("Pull " .. lever:getName() .. ": no game object with TagName " .. CONVEYOR_LEVER.conveyorTagName .. " in this scene");
        return CONVEYOR_LEVER.noConveyorLines;
    end

    for i = 1, #belts do
        -- The new direction is the opposite of the old one, taken before the turn.
        local direction = -getDirection(belts[i]);
        turnBelt(belts[i]);
        syncBeltSpeed(belts[i]);
        AppStateManager:getGameProgressModule():setGlobalNumberValue(key(belts[i].object), direction);
        logPuzzleLever("Pull " .. lever:getName() .. ": conveyor " .. belts[i].object:getName() .. " now runs " .. (direction > 0 and "right" or "left"));
    end
    return CONVEYOR_LEVER.lines;
end
