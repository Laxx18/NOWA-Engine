module("PlayerTeleport", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- The teleporters ("Stargate"), see TELEPORTERS and TELEPORT in init.lua
--
-- 'Use' in front of a portal (category PointOfInterest, TagName Teleporter) starts the TeleportState of PrehistoricLax.lua:
--   1. choose:      the list of the other teleporters the player has been to (SpeechDecisionComponent "Teleport" of the player).
--                   The last line ("Stay here", also B) ends it.
--   2. hesitate:    Lax is not sure about this. He looks at the portal and says one of TELEPORT.departureLines.
--   3. walkIn:      his constraint axis is released (0 0 0), he is the agent of his own AiPathFollowComponent and walks to
--                   TeleporterFront (walking line) and on to TeleporterInside (in the portal).
--   4. travel:      the wormhole (CompositorEffectStargateTravelComponent on the GameCamera) for TELEPORT.travelTime seconds,
--                   then the scene of the target. Session.teleportArrival tells the new scene, that he comes out of its portal.
-- In the target scene the ExitComponent of TeleporterFront places him (setRequestedTargetLocationName), then:
--   5. arrive:      axis released again, he is put into the portal (TeleporterInside), the end of the tunnel is seen for a moment.
--   6. walkOut:     he walks out to TeleporterFront, there the axis is set back to 0 0 1 (exactly on the walking line).
--   7. look/vomit:  he looks into the camera, bends over, the ParticleFxComponent and the SimpleSoundComponent "Vomit" of the player,
--                   then one of TELEPORT.arrivalLines. Back to the walking state.
-- A teleporter is a target once the player has been in its level (world flag Teleporter_<scene>, set in setup). In the editor every
-- teleporter of the list is a target, the global values are empty there.
--
-- Attention: this module cannot see the file scope locals of PrehistoricLax.lua. They are handed over in setup().
---------------------------------------------------------------------------------------------------

-- Handed over by setup().
local player = nil;
local playerController = nil;
local animationBlender = nil;
local inputDevice = nil;
local sayText = nil;
local sayTextLines = nil;
-- Found in setup().
local physics = nil;
local pathFollow = nil;
local decision = nil;
local stargate = nil;
local vomitSound = nil;
local vomitParticle = nil;

local state =
{
    -- "depart" or "arrive", set before the state is requested
    mode = nil,
    -- see the steps above
    phase = "idle",
    timer = 0,
    portal = nil,
    -- The TELEPORTERS entries in the list, in the order of the options.
    targets = {},
    target = nil,
    decisionOpen = false,
    decided = false,
    decidedIndex = -1,
    hesitateTime = 0,
    -- Walking along the waypoints
    walking = false,
    pathDone = false,
    walkGoal = nil,
    oldSpeed = nil,
    axisReleased = false,
    -- The walking line (z) the player arrived on, the axis is set there again.
    lineZ = -7,
    travelDone = false,
    travelStarted = false,
    vomited = false,
    -- true: back to the walking state, read by TeleportState in PrehistoricLax.lua
    wantsExit = false
};

local function getGameObject(name)
    return AppStateManager:getGameObjectController():getGameObjectFromName(name);
end

local function randomEntry(list)
    return list[math.random(1, #list)];
end

-- The velocity command of the walking state is latched by the physics: horizontal 0 every frame, gravity stays.
local function holdInPlace()
    physics:applyRequiredForceForVelocity(Vector3(0, physics:getVelocity().y, 0));
end

-- Turns him around the up axis only, a bit more each frame (like reading a plate).
local function turnTo(orientation)
    physics:applyOmegaForceRotateTo(orientation, Vector3(0, 1, 0), TELEPORT.turnStrength);
end

-- His default direction is +Z: yaw 0 looks into the camera, 180 degrees into the portal.
local LOOK_AT_CAMERA = Quaternion(Radian(0), Vector3(0, 1, 0));
local LOOK_INTO_PORTAL = Quaternion(Radian(math.pi), Vector3(0, 1, 0));

local function playAnimation(animationId, loop)
    if (false == animationBlender:isAnimationActive(animationId)) then
        animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.2, loop);
    end
end

local function addAnimationTime(dt)
    animationBlender:addTime(dt * playerController:getAnimationSpeed() / animationBlender:getLength(), "PlayerControllerJumpNRunComponent");
end

local function releaseAxis()
    if (false == state.axisReleased) then
        physics:setConstraintAxis(Vector3(0, 0, 0));
        state.axisReleased = true;
    end
end

-- Back on the walking line: exactly on it (the waypoint is only reached within a few centimetres), then the plane constraint again.
local function restoreAxis()
    if (true == state.axisReleased) then
        local position = physics:getPosition();
        physics:setPosition(Vector3(position.x, position.y, state.lineZ));
        physics:setConstraintAxis(Vector3(0, 0, 1));
        state.axisReleased = false;
    end
end

-- The player walks along the given waypoints (names of game objects with a NodeComponent), he is the agent of his own path follow.
local function startWalk(waypointNames)
    state.walking = false;
    state.pathDone = false;
    state.walkGoal = nil;
    if (nil == pathFollow) then
        log("[PlayerTeleport] The player has no AiPathFollowComponent, see global.scene.");
        do return end;
    end

    pathFollow:setWaypointsCount(#waypointNames);
    for i = 1, #waypointNames do
        local waypoint = getGameObject(waypointNames[i]);
        if (nil == waypoint) then
            log("[PlayerTeleport] Waypoint '" .. waypointNames[i] .. "' is missing in this scene.");
            do return end;
        end
        -- Attention: the waypoints of the component start at index 0.
        pathFollow:setWaypointId(i - 1, tostring(waypoint:getId()));
        state.walkGoal = waypoint:getPosition();
    end
    pathFollow:setRepeat(false);
    pathFollow:setDirectionChange(false);
    pathFollow:setGoalRadius(TELEPORT.reachDistance * 0.7);

    state.oldSpeed = physics:getSpeed();
    physics:setSpeed(TELEPORT.walkSpeed);

    -- Creates the moving behavior of the player and fills in the waypoints (connect of the component).
    pathFollow:setActivated(true);
    pathFollow:reactOnPathGoalReached(function()
        state.pathDone = true;
    end);
    state.walking = true;
    state.timer = 0;
end

local function stopWalk()
    if (false == state.walking) then
        do return end;
    end
    state.walking = false;
    -- The behavior stops at once, the component removes it a moment later by itself.
    local movingBehavior = pathFollow:getMovingBehavior();
    if (nil ~= movingBehavior) then
        movingBehavior:setBehavior(BehaviorType.NONE);
    end
    pathFollow:setActivated(false);
    if (nil ~= state.oldSpeed) then
        physics:setSpeed(state.oldSpeed);
        state.oldSpeed = nil;
    end
    physics:applyOmegaForce(Vector3(0, 0, 0));
end

-- true, when the walk is through: the path goal of the behavior, close enough to the last waypoint (x/z) or the safety timeout.
local function updateWalk(dt)
    if (false == state.walking) then
        return true;
    end
    state.timer = state.timer + dt;

    playAnimation(AnimationBlender.ANIM_WALK_NORTH, true);
    addAnimationTime(dt);

    local done = state.pathDone or state.timer >= TELEPORT.walkTimeout;
    if (false == done and nil ~= state.walkGoal) then
        local position = player:getPosition();
        local dx = position.x - state.walkGoal.x;
        local dz = position.z - state.walkGoal.z;
        done = (dx * dx + dz * dz) <= TELEPORT.reachDistance * TELEPORT.reachDistance;
    end
    if (true == done) then
        if (state.timer >= TELEPORT.walkTimeout) then
            log("[PlayerTeleport] The walk took too long, it is cut short.");
        end
        stopWalk();
    end
    return done;
end

local function startStargate(seconds)
    state.travelDone = false;
    state.travelStarted = false;
    if (nil == stargate) then
        log("[PlayerTeleport] The GameCamera has no CompositorEffectStargateTravelComponent, the trip has no tunnel.");
        do return end;
    end
    stargate:setDuration(seconds);
    stargate:setActivated(true);
    stargate:startTravel();
    state.travelStarted = true;
end

local function stopStargate()
    if (nil ~= stargate and true == state.travelStarted) then
        stargate:stopTravel();
        stargate:setActivated(false);
    end
    state.travelStarted = false;
end

-- The targets for this scene: every other teleporter the player has been to (in the editor: every other one).
local function collectTargets(sceneName)
    local targets = {};
    for i = 1, #TELEPORTERS do
        local entry = TELEPORTERS[i];
        if (entry.scene ~= sceneName and (false == Core:isGame() or true == isWorldFlagSet(makeTeleporterFlagKey(entry.scene)))) then
            targets[#targets + 1] = entry;
        end
    end
    return targets;
end

---------------------------------------------------------------------------------------------------
-- Called by PrehistoricLax.lua
---------------------------------------------------------------------------------------------------

-- In connect.
function setup(context)
    player = context.player;
    playerController = context.playerController;
    animationBlender = context.animationBlender;
    inputDevice = context.inputDevice;
    sayText = context.say;
    sayTextLines = context.sayLines;

    physics = playerController:getPhysicsComponent();
    pathFollow = player:getAiPathFollowComponent();
    decision = player:getSpeechDecisionComponentFromName("Teleport");
    vomitSound = player:getSimpleSoundComponentFromName("Vomit");
    vomitParticle = player:getParticleFxComponentFromName("Vomit");
    stargate = nil;
    local cameraGameObject = getGameObject("GameCamera");
    if (nil ~= cameraGameObject) then
        stargate = cameraGameObject:getCompositorEffectStargateTravelComponent();
    end

    if (nil ~= decision) then
        decision:reactOnDecision(function(index, option)
            state.decided = true;
            state.decidedIndex = index;
        end);
    end
    if (nil ~= stargate) then
        stargate:reactOnComplete(function()
            state.travelDone = true;
        end);
    end

    -- This level has a teleporter: from now on it is a target everywhere.
    local sceneName = Core:getSceneName();
    local teleporter = getTeleporterOfScene(sceneName);
    if (nil ~= teleporter and nil ~= getGameObject(teleporter.portal)) then
        setWorldFlag(makeTeleporterFlagKey(sceneName));
    end

    state.mode = nil;
    state.phase = "idle";
    state.wantsExit = false;
    state.walking = false;
    state.axisReleased = false;
end

-- In disconnect. The state may still run (the scene changes in the middle of the trip), its exit comes after this.
function reset()
    if (nil ~= decision and true == decision:isActivated()) then
        decision:close();
    end
    player = nil;
    playerController = nil;
    animationBlender = nil;
    inputDevice = nil;
    physics = nil;
    pathFollow = nil;
    decision = nil;
    stargate = nil;
    vomitSound = nil;
    vomitParticle = nil;
    state.mode = nil;
    state.phase = "idle";
    state.portal = nil;
    state.target = nil;
    state.targets = {};
    state.walking = false;
    state.axisReleased = false;
end

function isTeleporter(gameObject)
    return nil ~= gameObject and "Teleporter" == gameObject:getTagName();
end

-- 'Use' at a portal (performAction "useTeleporter"). Returns true, if the TeleportState has to be requested.
function startDeparture(portal)
    if (nil == decision or nil == physics) then
        log("[PlayerTeleport] The player has no SpeechDecisionComponent 'Teleport', see global.scene.");
        return false;
    end

    local sceneName = Core:getSceneName();
    state.targets = collectTargets(sceneName);
    if (0 == #state.targets) then
        sayText(TELEPORT.noTargetLine);
        return false;
    end

    -- The list: the targets, then "Stay here" (also B).
    local options = "";
    for i = 1, #state.targets do
        options = options .. state.targets[i].label .. ";";
    end
    options = options .. TELEPORT.stayOption;
    decision:setOptions(options);
    decision:setDefaultOption(0);
    decision:setCancelOption(#state.targets);

    state.mode = "depart";
    state.portal = portal;
    state.target = nil;
    return true;
end

-- Every frame in the update of PrehistoricLax.lua: true, if the player has just come out of a teleporter in this scene and the
-- TeleportState has to be requested.
function checkArrival()
    if (nil == Session.teleportArrival or nil == physics) then
        return false;
    end
    if (false == playerController:isInState("WalkingStateJumpNRun")) then
        return false;
    end

    local arrivalScene = Session.teleportArrival;
    Session.teleportArrival = nil;
    if (arrivalScene ~= Core:getSceneName() or nil == getGameObject(TELEPORT.insideName)) then
        return false;
    end

    state.mode = "arrive";
    return true;
end

function wantsExit()
    return state.wantsExit;
end

---------------------------------------------------------------------------------------------------
-- TeleportState
---------------------------------------------------------------------------------------------------

function enter()
    state.wantsExit = false;
    state.timer = 0;
    state.decided = false;
    state.decidedIndex = -1;
    state.decisionOpen = false;
    state.travelDone = false;
    state.vomited = false;
    physics:applyOmegaForce(Vector3(0, 0, 0));
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);

    if ("arrive" == state.mode) then
        state.phase = "arrive";
    else
        state.phase = "choose";
    end
end

local function executeDeparture(dt)
    if ("choose" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        -- Opened only once A is up: with the gamepad 'Use' is confirmed with A, the list must not take that press as its answer.
        if (false == state.decisionOpen) then
            if (state.timer >= 0.15 and false == inputDevice:isActionDown(NOWA_A_JUMP)) then
                decision:open();
                state.decisionOpen = true;
            end
            do return end;
        end
        if (false == state.decided) then
            do return end;
        end

        local index = state.decidedIndex;
        if (index < 0 or index >= #state.targets) then
            sayText(TELEPORT.cancelLine);
            state.wantsExit = true;
            do return end;
        end

        state.target = state.targets[index + 1];
        local lines = randomEntry(TELEPORT.departureLines);
        sayTextLines(lines);
        state.hesitateTime = 0.8;
        for i = 1, #lines do
            state.hesitateTime = state.hesitateTime + speechDurationFor(lines[i]);
        end
        state.phase = "hesitate";
        state.timer = 0;
        do return end;
    end

    if ("hesitate" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        turnTo(LOOK_INTO_PORTAL);
        if (state.timer >= state.hesitateTime) then
            physics:applyOmegaForce(Vector3(0, 0, 0));
            state.lineZ = player:getPosition().z;
            releaseAxis();
            startWalk({ TELEPORT.frontName, TELEPORT.insideName });
            state.phase = "walkIn";
        end
        do return end;
    end

    if ("walkIn" == state.phase) then
        if (true == updateWalk(dt)) then
            state.phase = "travel";
            state.timer = 0;
            playAnimation(AnimationBlender.ANIM_IDLE_1, true);
            sayText(TELEPORT.travelLine);
            startStargate(TELEPORT.travelTime);
        end
        do return end;
    end

    if ("travel" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        -- Without the effect (or should its callback not come) the time decides.
        if (true == state.travelDone or state.timer >= TELEPORT.travelTime + 0.5) then
            state.phase = "leaving";
            Session.teleportArrival = state.target.scene;
            log("[PlayerTeleport] Teleport to: " .. state.target.scene);
            AppStateManager:getGameProgressModule():setRequestedTargetLocationName(TELEPORT.frontName);
            AppStateManager:getGameProgressModule():changeScene(state.target.scene);
        end
        do return end;
    end

    -- "leaving": the scene changes, nothing to do anymore
    holdInPlace();
end

local function executeArrival(dt)
    if ("arrive" == state.phase) then
        -- The ExitComponent of TeleporterFront has put him on the walking line, from there into the portal.
        state.lineZ = player:getPosition().z;
        releaseAxis();
        local inside = getGameObject(TELEPORT.insideName);
        physics:setPosition(inside:getPosition());
        physics:setOrientation(LOOK_AT_CAMERA);
        startStargate(TELEPORT.arrivalTime);
        state.phase = "materialize";
        state.timer = 0;
        do return end;
    end

    if ("materialize" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        if (state.timer >= TELEPORT.arrivalTime) then
            stopStargate();
            startWalk({ TELEPORT.frontName });
            state.phase = "walkOut";
        end
        do return end;
    end

    if ("walkOut" == state.phase) then
        if (true == updateWalk(dt)) then
            restoreAxis();
            state.phase = "look";
            state.timer = 0;
            playAnimation(AnimationBlender.ANIM_IDLE_1, true);
        end
        do return end;
    end

    if ("look" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        turnTo(LOOK_AT_CAMERA);
        if (state.timer >= 0.7) then
            state.phase = "vomit";
            state.timer = 0;
            animationBlender:blend5(AnimationBlender.ANIM_PICKUP_1, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, false);
        end
        do return end;
    end

    if ("vomit" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        turnTo(LOOK_AT_CAMERA);
        if (false == state.vomited and state.timer >= TELEPORT.vomitDelay) then
            state.vomited = true;
            -- Off and on again, so it starts over each time.
            if (nil ~= vomitParticle) then
                vomitParticle:setActivated(false);
                vomitParticle:setActivated(true);
            end
            if (nil ~= vomitSound) then
                vomitSound:setActivated(false);
                vomitSound:setActivated(true);
            end
        end
        if (state.timer >= TELEPORT.vomitTime) then
            sayTextLines(randomEntry(TELEPORT.arrivalLines));
            state.wantsExit = true;
        end
        do return end;
    end
end

function execute(dt)
    if (nil == physics) then
        do return end;
    end
    state.timer = state.timer + dt;

    if ("arrive" == state.mode) then
        executeArrival(dt);
    else
        executeDeparture(dt);
    end
end

function exit()
    -- On a scene change the state is left after reset (the disconnect of PrehistoricLax.lua): nothing left to clean up.
    if (nil == physics) then
        do return end;
    end

    if (true == state.decisionOpen and nil ~= decision and true == decision:isActivated()) then
        decision:close();
    end
    state.decisionOpen = false;
    stopWalk();
    restoreAxis();
    if ("arrive" == state.mode) then
        stopStargate();
    end
    physics:applyOmegaForce(Vector3(0, 0, 0));
    state.mode = nil;
    state.phase = "idle";
end
