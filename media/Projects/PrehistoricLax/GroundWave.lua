module("GroundWave", package.seeall);

-- Visible shock wave along the ground: an earth hump runs away from a stomp to both sides, dust flies at its front.
-- Referenced by the scripts (local GroundWave = require("GroundWave"), like PyramidPuzzle.lua), no LuaScriptComponent.
--
-- Scene setup per stomping animal:
--   Two game objects, e.g. MammothWaveLeft / MammothWaveRight, each with a ProceduralGeometryComponent (Shape Geoid, Size 1 1 1, Roughness 0.2,
--   datablock of the floor, e.g. blockJungleMoss), a GroundWaveComponent and NO physics. The GroundWaveComponent moves and scales the hump
--   on its own (C++, without blocking the logic thread), this script only starts it once per wave. Attention: never move the humps from here
--   with setAttributePosition / setAttributeScale every frame, each call waits for the render thread (about one frame).
--   On each hump optional ParticleFxComponents "Trail" (e.g. HerdDustTrail, Repeat true, Activated false) = dust while it runs, and
--   "Burst" (e.g. DustImpact, Activated false) = dust when it breaks out of the ground. A particle follows the position of its game
--   object, not its scale, so the dust keeps its size while the hump grows.
-- The hit is done here (passes): the front is pure arithmetic, the same as in the component.
-- Missing game objects, components or particles are skipped, the wave then only hits.

-- Frames after the start until the dust is switched on: the hump node is moved by the render thread, the first frame it may still be at its
-- old place, the burst would come out there.
local PARTICLE_DELAY_FRAMES = 2;

-- The game object of an id, nil if it is gone (scene end, killed): nothing of the wave keeps a game object across frames.
local function getObject(id)
    if (nil == id) then
        return nil;
    end
    return AppStateManager:getGameObjectController():getGameObjectFromId(id);
end

local function startParticles(wave)
    for i = 1, #wave.humps do
        local hump = getObject(wave.humps[i].id);
        if (nil ~= hump) then
            local burst = hump:getParticleFxComponentFromName("Burst");
            if (nil ~= burst) then
                burst:setActivated(false);
                burst:setActivated(true);
            end
            local trail = hump:getParticleFxComponentFromName("Trail");
            if (nil ~= trail) then
                trail:setActivated(true);
            end
        end
    end
end

-- Finds the two humps (left runs to -x, right to +x). Returns the wave table for start / update / passes / stop.
function create(leftName, rightName)
    local wave = { humps = {}, running = false, front = 0, origin = Vector3(0, 0, 0), particleDelay = 0 };
    local controller = AppStateManager:getGameObjectController();
    local names = { leftName, rightName };
    local signs = { -1, 1 };
    for i = 1, 2 do
        local entry = { sign = signs[i] };
        local hump = controller:getGameObjectFromName(names[i]);
        if (nil ~= hump) then
            entry.id = hump:getId();
            if (nil == hump:getGroundWaveComponent()) then
                log("[GroundWave] " .. names[i] .. " has no GroundWaveComponent, the hump stays invisible (the wave still hits).");
            end
        end
        wave.humps[#wave.humps + 1] = entry;
    end
    stop(wave);
    return wave;
end

-- Starts the wave at origin (on the ground). settings: startDistance (where the fronts begin, e.g. the half body length), speed (m/s),
-- reach (m from the origin), height (m of the hump), width (half width along the ground), depth (half depth into the screen).
function start(wave, origin, settings)
    if (nil == wave) then
        do return end;
    end
    wave.origin = origin;
    wave.startDistance = settings.startDistance or 0.5;
    wave.front = wave.startDistance;
    wave.speed = settings.speed or 9.0;
    wave.reach = math.max(wave.startDistance + 1.0, settings.reach or 14.0);
    wave.height = settings.height or 1.0;
    wave.width = settings.width or 1.2;
    wave.depth = settings.depth or 2.5;
    wave.running = true;
    wave.particleDelay = PARTICLE_DELAY_FRAMES;

    for i = 1, #wave.humps do
        local entry = wave.humps[i];
        local hump = getObject(entry.id);
        if (nil ~= hump) then
            local groundWave = hump:getGroundWaveComponent();
            if (nil ~= groundWave) then
                groundWave:start(origin, entry.sign, wave.startDistance, wave.speed, wave.reach, wave.height, wave.width, wave.depth);
            end
        end
    end
end

-- Moves the front on (only numbers, the humps move by themselves). Returns the front distance before and after this frame (both nil if the
-- wave does not run), for passes.
function update(wave, dt)
    if (nil == wave or false == wave.running) then
        return nil, nil;
    end

    if (wave.particleDelay > 0) then
        wave.particleDelay = wave.particleDelay - 1;
        if (0 == wave.particleDelay) then
            startParticles(wave);
        end
    end

    local lastFront = wave.front;
    wave.front = wave.front + wave.speed * dt;
    if (wave.front >= wave.reach) then
        stop(wave);
        return lastFront, wave.reach;
    end
    return lastFront, wave.front;
end

-- True if a front passed the position in this frame (lastFront, front from update) and the position is near the ground of the wave.
function passes(wave, lastFront, front, position, maxDy)
    if (nil == wave or nil == lastFront) then
        return false;
    end
    local distanceX = math.abs(position.x - wave.origin.x);
    return distanceX > lastFront and distanceX <= front and math.abs(position.y - wave.origin.y) <= maxDy;
end

function isRunning(wave)
    return nil ~= wave and true == wave.running;
end

-- Stops the humps (the component hides them) and the dust (the particles already in the air fade out on their own).
function stop(wave)
    if (nil == wave) then
        do return end;
    end
    wave.running = false;
    wave.particleDelay = 0;
    for i = 1, #wave.humps do
        local entry = wave.humps[i];
        local hump = getObject(entry.id);
        if (nil ~= hump) then
            local groundWave = hump:getGroundWaveComponent();
            if (nil ~= groundWave) then
                groundWave:stop();
            end
            local trail = hump:getParticleFxComponentFromName("Trail");
            if (nil ~= trail) then
                trail:setActivated(false);
            end
        end
    end
end
