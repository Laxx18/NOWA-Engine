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
--   4. travel:      the wormhole (CompositorEffectStargateTravelComponent on the GameCamera) for TELEPORT.travelTime seconds, with the
--                   SimpleSoundComponent "Stargate" of the player, then the scene of the target. Session.teleportArrival tells the new
--                   scene, that he comes out of its portal. The player and the glass of the portal are hidden while the tunnel is shown
--                   (they were drawn on top of the effect).
-- In the target scene the ExitComponent of TeleporterFront places him (setRequestedTargetLocationName), then:
--   5. arrive:      axis released again, he is put into the portal (TeleporterInside), the end of the tunnel is seen for a moment.
--   6. walkOut:     he walks out to TeleporterFront and on to TeleporterExit (left of the portal), there the axis is set back to
--                   0 0 1 (exactly on the walking line). Until then the follow camera is held (setFollowHeld), it only follows
--                   again now. Its play plane is set to the walking line (setPlayPlaneZ): he starts deeper in z, in the portal.
--   7. stand/sick:  he stands and turns to the right. The first trip of a game always makes him sick, later only by chance
--                   (TELEPORT.vomitChance). Sick: he says TELEPORT.sickLine. Not sick: one of TELEPORT.arrivalLines, then 9.
--   8. vomit:       he stands idle, the ParticleFxComponent and the SimpleSoundComponent "Vomit" of the player, then
--                   TELEPORT.afterVomitLine.
--   9.              Back to the walking state (the player can move again).
-- A teleporter is a target once the player has been in its level (visited scene of the exploration map, or world flag Teleporter_<scene>, set in setup). In the editor every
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
local stargateSound = nil;
local speechBubble = nil;
local followCamera = nil;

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
    travelLineDone = false,
    hidden = false,
    sickTime = 0,
    vomited = false,
    -- This arrival makes him sick (decided when he is out of the portal).
    willVomit = false,
    -- true: back to the walking state, read by TeleportState in PrehistoricLax.lua
    wantsExit = false,
    -- The scene the player is in, taken in setup (see getCurrentScene). Never offered as a target.
    sceneName = nil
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
-- Lax: not into the camera, he turns to the right (+X) and vomits there.
local LOOK_RIGHT = Quaternion(Radian(math.pi * 0.5), Vector3(0, 1, 0));

-- The world flag: he has been sick once already (the first trip of a game always makes him sick).
local VOMITED_FLAG = "Teleport_Vomited";

-- The follow camera only follows again, when he is back on the walking line.
local function holdCamera(held)
    if (nil ~= followCamera) then
        followCamera:setFollowHeld(held);
    end
end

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

local function playSound(sound)
    if (nil ~= sound) then
        -- Off and on again, so it starts over each time.
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function stopSound(sound)
    if (nil ~= sound and true == sound:isActivated()) then
        sound:setActivated(false);
    end
end

-- The Stargate sound runs in a loop for the whole trip, the level music is silent meanwhile.
local function playStargateSound()
    if (nil ~= stargateSound) then
        stargateSound:setLoop(true);
        playSound(stargateSound);
    end
end

-- The level music of the GameState (getLevelMusic only exists in the game, not in the editor). Called every frame during the trip:
-- in the target scene the GameState starts its music a moment after loading, that one is paused as well.
local function pauseLevelMusic()
    if (nil == getLevelMusic) then
        do return end;
    end
    local music = getLevelMusic();
    if (nil ~= music and true == music:isPlaying()) then
        music:pause();
    end
end

-- At the target. Also when the music of the old scene goes on in the new one: the GameState leaves it paused.
local function resumeLevelMusic()
    if (nil == getLevelMusic) then
        do return end;
    end
    local music = getLevelMusic();
    if (nil ~= music and true == music:isPaused()) then
        music:play();
    end
end

-- The player and the glass of the portal are drawn on top of the tunnel effect, so they are hidden while it is shown.
local function setHiddenInTunnel(hidden)
    state.hidden = hidden;
    player:setVisible(not hidden);
    -- The cudgel is a game object of its own (global.scene), it stayed in the portal. It gets back the visibility it had.
    local weaponStick = getGameObject("WeaponStick");
    if (nil ~= weaponStick) then
        if (true == hidden) then
            if (nil == state.stickWasVisible) then
                state.stickWasVisible = weaponStick:isVisible();
            end
            weaponStick:setVisible(false);
        elseif (nil ~= state.stickWasVisible) then
            weaponStick:setVisible(state.stickWasVisible);
            state.stickWasVisible = nil;
        end
    end
    local teleporter = getTeleporterOfScene(Core:getSceneName());
    if (nil ~= teleporter and nil ~= teleporter.glass) then
        local glass = getGameObject(teleporter.glass);
        if (nil ~= glass) then
            glass:setVisible(not hidden);
        end
    end
end

-- The effects of the player are part of global.scene: a component that stays activated starts again with every scene (he vomited at
-- every level start). So they are switched off again, once they are done.
local function switchOffEffects()
    if (nil ~= vomitParticle and true == vomitParticle:isActivated()) then
        vomitParticle:setActivated(false);
    end
    stopSound(vomitSound);
    stopSound(stargateSound);
end

-- The scene the player is in now. Taken once in setup (connect of the scene): when he came through a portal, it is the scene that was asked for
-- in changeScene (Session.teleportArrival), else Core:getSceneName(). Lax 2026-12-02: Level26 -> portal -> Level17 -> portal -> Level26, and at the
-- portal of Level26 the list offered Level26 itself. Both names are therefore left out of the list, and a difference is logged.
local function getCurrentScene()
    local coreSceneName = Core:getSceneName();
    if (nil == state.sceneName) then
        return coreSceneName;
    end
    if (state.sceneName ~= coreSceneName) then
        log("[PlayerTeleport] Scene names differ: Core:getSceneName() '" .. tostring(coreSceneName) .. "', teleport target '" .. tostring(state.sceneName) .. "'");
    end
    return state.sceneName;
end

-- The levels the player has been in, as the exploration map knows them (part of the save game, also from before the teleporters existed).
-- Its state starts with "V>Level1,Level2,...|", see ExplorationMapComponent::getExplorationState.
local function collectVisitedScenes()
    local visited = {};
    local mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    if (nil == mainGameObject) then
        return visited;
    end
    local explorationMap = mainGameObject:getExplorationMapComponent();
    if (nil == explorationMap) then
        return visited;
    end
    local list = string.match(explorationMap:getExplorationState(), "V>([^|]*)");
    if (nil ~= list) then
        for sceneName in string.gmatch(list, "[^,]+") do
            visited[sceneName] = true;
        end
    end
    return visited;
end

-- The targets for this scene: every other teleporter whose level the player has been in (in the editor: every other one). The level
-- counts, not the portal itself (in Level7 the portal is behind the red door). The level the player is in is never in the list.
local function collectTargets(sceneName)
    local targets = {};
    local visited = collectVisitedScenes();
    local coreSceneName = Core:getSceneName();
    for i = 1, #TELEPORTERS do
        local entry = TELEPORTERS[i];
        local known = (false == Core:isGame() or true == visited[entry.scene] or true == isWorldFlagSet(makeTeleporterFlagKey(entry.scene)));
        local isHere = (entry.scene == sceneName or entry.scene == coreSceneName);
        if (false == isHere and true == known) then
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
    stargateSound = player:getSimpleSoundComponentFromName("Stargate");
    speechBubble = player:getSpeechBubbleComponent();
    followCamera = player:getCameraBehaviorFollow2DComponent();
    holdCamera(false);
    switchOffEffects();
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

    -- The scene of this connect. Came he through a portal, it is the scene the trip asked for (Session.teleportArrival, still set here,
    -- checkArrival clears it later).
    state.sceneName = nil;
    local sceneName = Core:getSceneName();
    if (nil ~= Session.teleportArrival and "" ~= Session.teleportArrival) then
        sceneName = Session.teleportArrival;
    end
    state.sceneName = sceneName;
    sceneName = getCurrentScene();

    -- This level has a teleporter: from now on it is a target everywhere.
    local teleporter = getTeleporterOfScene(sceneName);
    if (nil ~= teleporter and nil ~= getGameObject(teleporter.portal)) then
        setWorldFlag(makeTeleporterFlagKey(sceneName));
    end

    state.mode = nil;
    state.phase = "idle";
    state.wantsExit = false;
    state.walking = false;
    state.axisReleased = false;
    -- The player is a global game object: hidden in the tunnel of the last scene. He stays hidden only when he comes out of the portal
    -- of this scene (the arrival shows him again), else he is shown.
    state.hidden = false;
    -- The cudgel of this scene is a new game object, its visibility is taken again when he is hidden.
    state.stickWasVisible = nil;
    if (Session.teleportArrival ~= sceneName) then
        player:setVisible(true);
    end
end

-- In disconnect. The state may still run (the scene changes in the middle of the trip), its exit comes after this.
function reset()
    if (nil ~= decision and true == decision:isActivated()) then
        decision:close();
    end
    if (nil ~= player) then
        switchOffEffects();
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
    stargateSound = nil;
    speechBubble = nil;
    followCamera = nil;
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

    local sceneName = getCurrentScene();
    state.targets = collectTargets(sceneName);
    if (0 == #state.targets) then
        sayText(TELEPORT.noTargetLine);
        return false;
    end

    -- A list that is still open (e.g. from before the last trip) would keep its old lines: open() of the SpeechDecisionComponent does nothing
    -- while its widgets exist. Closed first, so the new options are shown.
    if (true == decision:isActivated()) then
        decision:close();
    end

    -- The list: the targets, then "Stay here" (also B).
    local options = "";
    for i = 1, #state.targets do
        options = options .. state.targets[i].label .. ";";
    end
    options = options .. TELEPORT.stayOption;
    log("[PlayerTeleport] Targets in " .. tostring(sceneName) .. ": " .. options);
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
    if (arrivalScene ~= getCurrentScene() or nil == getGameObject(TELEPORT.insideName)) then
        -- Hidden since the tunnel of the last scene.
        player:setVisible(true);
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
    state.travelLineDone = false;
    state.vomited = false;
    state.willVomit = false;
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
        -- 2 s more than before after his departure lines: the text duration (speechDurationFor) is shorter than the spoken line (wav),
        -- he walked into the portal while the bubble and the voice were not through. A number here, not a local: no new upvalue.
        state.hesitateTime = 2.8;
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
            playStargateSound();
            pauseLevelMusic();
            setHiddenInTunnel(true);
        end
        do return end;
    end

    if ("travel" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        pauseLevelMusic();
        -- The cry goes away, the bubble would stay for the whole trip.
        if (false == state.travelLineDone and state.timer >= TELEPORT.travelLineTime) then
            state.travelLineDone = true;
            if (nil ~= speechBubble) then
                speechBubble:setActivated(false);
            end
        end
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
        -- The camera keeps its distance to the walking line and stays where it is, until he walked out of the portal.
        if (nil ~= followCamera) then
            followCamera:setPlayPlaneZ(state.lineZ);
        end
        holdCamera(true);
        releaseAxis();
        local inside = getGameObject(TELEPORT.insideName);
        physics:setPosition(inside:getPosition());
        physics:setOrientation(LOOK_AT_CAMERA);
        setHiddenInTunnel(true);
        startStargate(TELEPORT.arrivalTime);
        playStargateSound();
        pauseLevelMusic();
        state.phase = "materialize";
        state.timer = 0;
        do return end;
    end

    if ("materialize" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        pauseLevelMusic();
        -- Shown again, when the tunnel fades out.
        if (true == state.hidden and state.timer >= TELEPORT.arrivalTime * 0.85) then
            setHiddenInTunnel(false);
        end
        if (state.timer >= TELEPORT.arrivalTime) then
            stopStargate();
            stopSound(stargateSound);
            resumeLevelMusic();
            setHiddenInTunnel(false);
            -- Out of the portal and a few steps to the left of it. Without TeleporterExit only out to the walking line.
            if (nil ~= getGameObject(TELEPORT.exitName)) then
                startWalk({ TELEPORT.frontName, TELEPORT.exitName });
            else
                log("[PlayerTeleport] Waypoint '" .. TELEPORT.exitName .. "' is missing in this scene, he only walks out to " .. TELEPORT.frontName .. ".");
                startWalk({ TELEPORT.frontName });
            end
            state.phase = "walkOut";
        end
        do return end;
    end

    if ("walkOut" == state.phase) then
        if (true == updateWalk(dt)) then
            restoreAxis();
            -- Back on the walking line: the camera follows again (it glides to him).
            holdCamera(false);
            state.phase = "stand";
            state.timer = 0;
            playAnimation(AnimationBlender.ANIM_IDLE_1, true);
            -- The first trip always makes him sick, later only by chance.
            state.willVomit = false == isWorldFlagSet(VOMITED_FLAG) or math.random() < TELEPORT.vomitChance;
        end
        do return end;
    end

    -- He stands still a moment and turns to the right.
    if ("stand" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        turnTo(LOOK_RIGHT);
        if (state.timer >= 0.7) then
            if (true == state.willVomit) then
                sayText(TELEPORT.sickLine);
                state.sickTime = speechDurationFor(TELEPORT.sickLine) + TELEPORT.sickPause;
                state.phase = "sick";
                state.timer = 0;
            else
                -- Not sick this time.
                sayTextLines(randomEntry(TELEPORT.arrivalLines));
                state.wantsExit = true;
            end
        end
        do return end;
    end

    -- "Oh no... I feel sick." Only after it he bends over.
    if ("sick" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        turnTo(LOOK_RIGHT);
        if (state.timer >= state.sickTime) then
            if (nil ~= speechBubble) then
                speechBubble:setActivated(false);
            end
            state.phase = "vomit";
            state.timer = 0;
            state.vomitLogged = false;
            -- He bends over ("Boy 1 Vomit", ANIM_ACTION_2, registered in PrehistoricLax.lua only if the skeleton has it): bent at 0.3 s,
            -- held with the gushes, upright again at 2 s. Without the clip he stands idle and the vomit falls out of his mouth.
            if (true == animationBlender:hasAnimation(AnimationBlender.ANIM_ACTION_2)) then
                animationBlender:blend5(AnimationBlender.ANIM_ACTION_2, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, false);
            else
                playAnimation(AnimationBlender.ANIM_IDLE_1, true);
            end
        end
        do return end;
    end

    if ("vomit" == state.phase) then
        holdInPlace();
        addAnimationTime(dt);
        turnTo(LOOK_RIGHT);
        if (false == state.vomited and state.timer >= TELEPORT.vomitDelay) then
            state.vomited = true;
            setWorldFlag(VOMITED_FLAG);
            if (nil ~= vomitParticle) then
                -- Attention: formerly setActivated(false) and right away true. With Fade Out an existing instance only starts to fade
                -- and the play keeps that instance running, whose burst emitter (duration 0.9 s) does not emit again. Only false
                -- when it is still on.
                if (true == vomitParticle:isActivated()) then
                    vomitParticle:setActivated(false);
                end
                vomitParticle:setActivated(true);
            else
                log("[PlayerTeleport] Vomit: the player has no ParticleFxComponent 'Vomit'");
            end
            playSound(vomitSound);
        end
        -- Diagnostics, once a moment after the gush started: does the effect emit at all and where.
        if (true == state.vomited and false == state.vomitLogged and state.timer >= TELEPORT.vomitDelay + 0.3 and nil ~= vomitParticle) then
            state.vomitLogged = true;
            log("[PlayerTeleport] Vomit: activated " .. toString(vomitParticle:isActivated()) .. ", playing " .. toString(vomitParticle:isPlaying())
                .. ", active particles " .. toString(vomitParticle:getNumActiveParticles()) .. " of " .. toString(vomitParticle:getParticleQuota())
                .. ", offset " .. toString(vomitParticle:getParticleOffsetPosition()) .. ", player at " .. toString(player:getPosition())
                .. ", visible " .. toString(player:isVisible()));
        end
        -- The particle effect is through: only now the player can move again.
        if (state.timer >= TELEPORT.vomitDelay + TELEPORT.vomitTime) then
            if (nil ~= vomitParticle) then
                vomitParticle:setActivated(false);
            end
            sayText(TELEPORT.afterVomitLine);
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
    holdCamera(false);
    if ("arrive" == state.mode) then
        stopStargate();
        stopSound(stargateSound);
        resumeLevelMusic();
    end
    if (true == state.hidden) then
        setHiddenInTunnel(false);
    end
    physics:applyOmegaForce(Vector3(0, 0, 0));
    state.mode = nil;
    state.phase = "idle";
end
