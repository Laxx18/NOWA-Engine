module("MindfulnessRing", package.seeall);
-- Scene: Level37

require("init");

---------------------------------------------------------------------------------------------------
-- The green ring of mindfulness, see MINDFULNESS_RING in init.lua. Game object MindfulnessRing_<n>: ProceduralGeometryComponent
-- (Torus, datablock MindfulnessRing), PhysicsTriggerComponent (Categories Player) and this script.
--
-- A monk (ABILITY_MONK) who touches it gets MINDFULNESS_RING.points of his used up inner peace back at once (rechargeMonk in
-- PrehistoricLax.lua). Then the ring rests MINDFULNESS_RING.cooldown seconds of play and is invisible meanwhile. The rest counts on
-- Session.monkClock (play time over all scenes), stored per scene and ring in Session.mindfulnessRingTimes, so leaving the level and
-- coming back does not make it fresh. Nothing used up: nothing happens and it does not rest.
--
-- Attention: one script for all rings (HasCommonScript), so connect runs once per ring and update once per ring and frame. The rings
-- are therefore kept in a table keyed by id, and update only acts on a touch that is still pending.
---------------------------------------------------------------------------------------------------

MindfulnessRing = {}

-- Ring id -> { gameObject, key, pending, visible }
local rings = {};

-- What the player says. say() of PrehistoricLax.lua lives in the module of that script, not in the globals (see WeaponStick.lua).
local function say(text)
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        do return end;
    end
    local bubble = player:getSpeechBubbleComponent();
    if (nil == bubble) then
        do return end;
    end
    bubble:setActivated(false);
    bubble:setCaptionCount(1);
    bubble:setCaption(text);
    bubble:setSpeechDuration(speechDurationFor(text));
    bubble:setActivated(true);
end

local function getRingTimes()
    Session.mindfulnessRingTimes = Session.mindfulnessRingTimes or {};
    return Session.mindfulnessRingTimes;
end

-- Seconds the ring still rests (0: ready). A time from a later clock (e.g. the clock started over) counts as rested.
local function getRestLeft(ring)
    local usedAt = getRingTimes()[ring.key];
    if (nil == usedAt) then
        return 0;
    end
    local elapsed = (Session.monkClock or 0) - usedAt;
    if (elapsed < 0 or elapsed >= MINDFULNESS_RING.cooldown) then
        getRingTimes()[ring.key] = nil;
        return 0;
    end
    return MINDFULNESS_RING.cooldown - elapsed;
end

-- Only on a change: setVisible waits for the render thread.
local function showRing(ring, visible)
    if (visible == ring.visible) then
        do return end;
    end
    ring.visible = visible;
    ring.gameObject:setVisible(visible);
end

local function touchRing(ring)
    if (getRestLeft(ring) > 0) then
        do return end;
    end
    if (false == isWorldFlagSet(ABILITY_MONK) or nil == _G.rechargeMonk) then
        say(MINDFULNESS_RING.notMonkLine);
        do return end;
    end
    local given = _G.rechargeMonk(MINDFULNESS_RING.points);
    if (given <= 0) then
        say(MINDFULNESS_RING.fullLine);
        do return end;
    end
    getRingTimes()[ring.key] = Session.monkClock or 0;
    showRing(ring, false);
    local sound = ring.gameObject:getSimpleSoundComponent();
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
    say(MINDFULNESS_RING.rechargedLine);
end

MindfulnessRing["connect"] = function(gameObject)
    -- Local per connect call: every ring keeps its own game object in its closures.
    local ringGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local ring = { gameObject = ringGameObject, key = Core:getSceneName() .. "_" .. ringGameObject:getName(), pending = false, visible = nil };
    rings[ringGameObject:getId()] = ring;
    showRing(ring, getRestLeft(ring) <= 0);

    -- Only noted here, handled in update (no speech or physics from inside the trigger callback).
    ringGameObject:getPhysicsTriggerComponent():reactOnEnter(function(visitorGameObject)
        visitorGameObject = AppStateManager:getGameObjectController():castGameObject(visitorGameObject);
        if (nil ~= visitorGameObject and PLAYER_NAME == visitorGameObject:getName()) then
            ring.pending = true;
        end
    end);
end

MindfulnessRing["disconnect"] = function()
    rings = {};
end

MindfulnessRing["update"] = function(dt)
    for ringId, ring in pairs(rings) do
        if (true == ring.pending) then
            ring.pending = false;
            touchRing(ring);
        end
        -- Rested: back again.
        if (false == ring.visible and getRestLeft(ring) <= 0) then
            showRing(ring, true);
        end
    end
end
