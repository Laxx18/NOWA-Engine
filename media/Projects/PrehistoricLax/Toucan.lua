module("Toucan", package.seeall);
-- Scene: Level6
--
-- Two kinds of toucan, chosen by the TagName in the scene. Both have their profile in EnemyProfiles (init.lua),
-- the flight values of the attacking one are in TOUCAN (init.lua).
--
-- Both are driven by an AiLuaComponent (Start State Name: StartState, Fly Mode on), like the pterodactyl. StartState
-- picks the first real state by the TagName, so changing the TagName is all it takes to turn one kind into the other.
--
--   ToucanUp   PatrolState: flies its waypoints, head first, one after the other and from the last one back to the
--              first one (with two waypoints: back and forth). The waypoints are Node game objects named after it with a
--              number: "<name>_1", "<name>_2", ... (e.g. Toucan_2_4, Toucan_2_5), flown in the order of the numbers.
--              Without numbered nodes: "<name>_Top" and "<name>_Bottom". Without those either it flies TOUCAN.patrolUp
--              above and TOUCAN.patrolDown below its start position.
--              Every touch hurts the player (hurtsOnTouch in its profile, see sendTouchingPlayer). Formerly only the contact of
--              the physics did (onPlayerEnemyContactOnce in PrehistoricLax.lua), which needs a hard bump.
--
--   Toucan     a real bird. It flies around the spot where it was placed and dive-bombs the player as soon as he
--              comes below it:
--                WanderState     short flights back and forth around its home spot
--                WindupState     stops in the air and screeches for a moment: the warning, now the timing counts
--                DiveState       a U shaped swoop through the player and out to the other side. The damage is the
--                                ordinary attack every enemy has (EnemyNearPlayerEvent -> PrehistoricLax.lua).
--                ExhaustedState  hovers low behind the player, at jump height and turned away from him. Defenceless
--                                (EnemyVulnerableEvent), touching it does not hurt.
--                ReturnState     back up to its home spot, then wandering again
--                StunnedState    thrown back by a landed hit, then ReturnState
--                DeadState       does nothing, the ragdoll has taken over
--              Two ways to hit it: swing right when it arrives (trade rule in PrehistoricLax.lua: a swing in its
--              active window beats the dive), or turn around after the dive and club it from behind while it is
--              exhausted.

require("init");

local toucan = nil;
-- Event handlers compare against this id, never against toucan:getId(): an event can still reach this script
-- after the game object was deleted, and then 'toucan' points to freed memory.
local toucanId = nil;
local player = nil;
local profile = nil;
local config = nil;
-- true for the TagName "Toucan", false for "ToucanUp".
local isAttacker = false;

local physicsComponent = nil;
-- Only for reading the position: the game object is just the shell, the physics component is the body that really moves.
local physicsActiveComponent = nil;
local animationBlender = nil;
local aiLuaComponent = nil;
local movingBehavior = nil;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;

local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

-- Runs while the damage animation plays.
local damageTimer = 0;

-- Set by onEnemyDead: a dead toucan is never put to sleep, woken up or flown anywhere again.
local isDead = false;

-- Where it was placed. The attacking toucan wanders around it and comes back to it.
local homePosition = nil;
-- ToucanUp: its waypoints (Vector3), see findPatrolPoints.
local patrolPoints = nil;
-- ToucanUp: the index in patrolPoints it flies to right now.
local patrolIndex = 1;
-- ToucanUp: its orientation in the scene, exactly as set in the editor. It flies with it, only turned half around the
-- up axis when it flies the other way (patrolEditorFacingLeft), see updatePatrolFlight.
local patrolEditorOrientation = nil;
-- ToucanUp: true when the editor orientation looks to the left.
local patrolEditorFacingLeft = false;
-- ToucanUp: the local axis of the toucan that is measured for the turn around the up axis (its DefaultDirection, or another
-- axis when that one points straight up or down), see choosePatrolYawAxis.
local patrolYawAxis = nil;
-- ToucanUp: true while it flies to the left.
local patrolFacingLeft = false;
-- Time left in WindupState / ExhaustedState / StunnedState.
local stateTimer = 0;
-- After coming home: no new dive before this has run out.
local diveCooldownTimer = 0;
-- Safety net for a waypoint it can not reach (e.g. inside a wall): the flight counts as done after TOUCAN.maxFlightTime.
local flightTimer = 0;
-- Flips with every wander leg, so it flies back and forth instead of jittering on one side.
local wanderSide = 1;
local isVulnerable = false;

-- Set by the path goal observer and evaluated one frame later in update, see flyTo.
local hasReachedGoal = false;
-- What the current state wants to do once its path is done. Set by flyTo.
local goalReachedHandler = nil;

Toucan = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- A missing sound component (typo, not added in the editor) is skipped instead of crashing the script.
local function setSound(name, active)
    local sound = toucan:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

-- One-shot sounds: off and on again, so the sound restarts even if the last one is still playing.
local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

local function getToucanPosition()
    return physicsActiveComponent:getPosition();
end

-- Looping on purpose, like the attack clip of every enemy: a non looping clip blocks every other blend until it has
-- played to the end. The timers end the phases, not the clips.
local function blendAnimation(animationId, blendTime)
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime, true);
end

-- The first clip of the mesh whose name contains one of 'nameParts' (in this order, case is ignored), else 'fallback'.
-- So the script works with whatever the clips of the toucan mesh are called, see the log line in registerAnimations.
local function findClip(clipNames, nameParts, fallback)
    for i = 1, #nameParts do
        local part = string.lower(nameParts[i]);
        for key, clipName in pairs(clipNames) do
            if (nil ~= string.find(string.lower(clipName), part, 1, true)) then
                return clipName;
            end
        end
    end
    return fallback;
end

local function registerAnimations()
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);

    local allNames = "";
    for key, clipName in pairs(clipNames) do
        allNames = allNames .. clipName .. ", ";
    end
    log("[Toucan] Clips of the mesh: " .. allNames);

    local flyClip = findClip(clipNames, { "Fly_In_Place", "Fly_InPlace", "Fly", "Flap" }, "Fly_In_Place");
    local diveClip = findClip(clipNames, { "Dive", "Glide" }, flyClip);
    local hoverClip = findClip(clipNames, { "Hover", "Idle" }, flyClip);
    local screechClip = findClip(clipNames, { "Screech", "Roar", "Cry", "Call" }, hoverClip);
    local attackClip = findClip(clipNames, { "Attack", "Peck", "Bite" }, flyClip);
    local damageClip = findClip(clipNames, { "Damage", "Hit", "Hurt" }, flyClip);

    animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, flyClip);
    animationBlender:registerAnimation(AnimationBlender.ANIM_RUN, diveClip);
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, hoverClip);
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, screechClip);
    animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, attackClip);
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, damageClip);
end

-- Starts a flight along 'waypoints'. 'handler' is called from update one frame after the last waypoint was reached.
--
-- Attention: waypoints must NEVER be added from inside the path goal observer. followPath2D calls the observer and
-- clears the path right afterwards, so everything added in there would be wiped. That is why the observer only
-- raises a flag and update does the work.
local function flyTo(waypoints, speed, handler)
    physicsComponent:setSpeed(speed);

    local path = movingBehavior:getPath();
    path:clear();
    for i = 1, #waypoints do
        path:addWayPoint(waypoints[i]);
    end

    hasReachedGoal = false;
    flightTimer = 0;
    goalReachedHandler = handler;
    movingBehavior:setBehavior(BehaviorType.FOLLOW_PATH_2D);
end

-- Holds the toucan on the spot in the air. STOP and not NONE: STOP latches a velocity of zero every frame, so it
-- really stands still - with NONE nothing holds it and it drifts on.
local function hover()
    goalReachedHandler = nil;
    movingBehavior:getPath():clear();
    movingBehavior:setBehavior(BehaviorType.STOP);
end

local function setVulnerable(vulnerable)
    if (vulnerable == isVulnerable) then
        do return end;
    end
    isVulnerable = vulnerable;

    local eventData = {};
    eventData["enemyId"] = toucanId;
    eventData["isVulnerable"] = vulnerable;
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyVulnerableEvent, eventData);
end

-- ToucanUp: as soon as the body of the player overlaps the toucan (positions: the toucan at its middle, the player at his feet), the
-- player's script hurts him (hurtsOnTouch, its i-frames space the hits).
local function sendTouchingPlayer()
    local delta = getToucanPosition() - player:getPosition();
    if (math.abs(delta.x) <= config.touchHalfWidth + config.playerHalfWidth and delta.y >= -config.touchHalfHeight
        and delta.y <= config.playerHeight + config.touchHalfHeight) then
        local eventData = {};
        eventData["enemyId"] = toucanId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end

-- The dive hurts by the touch itself (Lax 2026-12-09, Level40: no toucan hit Lax, they only bounced off him). Since the blows of the
-- enemies have an impact delay and an active window only in FRONT of the enemy (enemy balance, PrehistoricLax.lua), the toucan diving
-- at diveSpeed was already past the player when its window opened. Now it sends the event with touch = true while its body overlaps
-- the player (same box as the ToucanUp), and the player's script hurts him at once (hitPlayerByTouch: no wind-up, no facing, but the
-- trade rule: a swing in its damage window wins).
local function sendDiveTouch()
    local delta = getToucanPosition() - player:getPosition();
    if (math.abs(delta.x) <= config.touchHalfWidth + config.playerHalfWidth and delta.y >= -config.touchHalfHeight
        and delta.y <= config.playerHeight + config.touchHalfHeight) then
        local eventData = {};
        eventData["enemyId"] = toucanId;
        eventData["touch"] = true;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end

-- Tells the player's script that the player is within the attack reach. It decides whether the attack may start
-- (cooldown, i-frames, facing, trade rule).
local function sendNearPlayer()
    local delta = player:getPosition() - getToucanPosition();
    if (math.abs(delta.x) <= profile.attackReach and math.abs(delta.y) <= profile.attackReachVertical) then
        local eventData = {};
        eventData["enemyId"] = toucanId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end

-- true, while the player swims (Water.lua): no toucan dives at him or hurts him in the water (Lax 2026-12-08, Level40: they attacked
-- him even under water).
local function isPlayerSwimming()
    return nil ~= _G.isPlayerSwimming and true == _G.isPlayerSwimming();
end

-- The player is below the toucan and not too far to the side, and not in the water.
local function isPlayerInDiveRange()
    if (true == isPlayerSwimming()) then
        return false;
    end
    local delta = player:getPosition() - getToucanPosition();
    if (math.abs(delta.x) > config.detectRangeX) then
        return false;
    end
    return delta.y <= config.detectRangeAbove and -delta.y <= config.detectRangeBelow;
end

-- One flight leg to the other side of the home spot. Calls itself again when it arrives, as long as the toucan is
-- still wandering (flyTo only ever has ONE handler, a state change replaces it).
local function nextWanderLeg()
    wanderSide = -wanderSide;

    local x = homePosition.x + wanderSide * config.wanderRadiusX * (0.4 + 0.6 * math.random());
    local y = homePosition.y + config.wanderRadiusY * (2 * math.random() - 1);

    flyTo({ Vector3(x, y, homePosition.z) }, config.wanderSpeed, nextWanderLeg);
end

-- The ToucanUp's waypoints: Node game objects placed in the editor and named "<name of the toucan>_<number>", sorted by
-- the number. Without numbered ones "<name>_Top" and "<name>_Bottom", a missing one of those is replaced by the
-- distance from TOUCAN.
-- Attention: getGameObjectsFromNamePrefix is a wildcard match of the WHOLE name, hence the "*". Its table starts at
-- index 0, so pairs() and not a numeric loop.
local function findPatrolPoints()
    local gameObjectController = AppStateManager:getGameObjectController();
    local name = toucan:getName();
    local prefix = name .. "_";

    patrolPoints = {};
    local numbered = {};
    local topPosition = nil;
    local bottomPosition = nil;

    local candidates = gameObjectController:getGameObjectsFromNamePrefix(prefix .. "*");
    for key, object in pairs(candidates) do
        local node = gameObjectController:castGameObject(object);
        local suffix = string.sub(node:getName(), string.len(prefix) + 1);
        local number = tonumber(suffix);
        if (nil ~= number and nil ~= string.match(suffix, "^%d+$")) then
            numbered[#numbered + 1] = { number = number, position = node:getPosition() };
        elseif ("Top" == suffix) then
            topPosition = node:getPosition();
        elseif ("Bottom" == suffix) then
            bottomPosition = node:getPosition();
        end
    end

    if (#numbered > 0) then
        table.sort(numbered, function(a, b) return a.number < b.number; end);
        for i = 1, #numbered do
            patrolPoints[i] = numbered[i].position;
        end
    end

    -- One numbered waypoint alone is no flight: Top / Bottom (or the distances) then.
    if (#patrolPoints < 2) then
        patrolPoints = {};
        patrolPoints[1] = topPosition or Vector3(homePosition.x, homePosition.y + config.patrolUp, homePosition.z);
        patrolPoints[2] = bottomPosition or Vector3(homePosition.x, homePosition.y - config.patrolDown, homePosition.z);
    end

    log("[Toucan] " .. name .. " flies " .. #patrolPoints .. " waypoints");
end

-- Heading of a direction in the x/z plane (radians, turning around +y), nil if it points (almost) straight up or down.
local function getHeading(direction)
    if (direction.x * direction.x + direction.z * direction.z < 0.04) then
        return nil;
    end
    return math.atan2(direction.x, direction.z);
end

-- The local axis whose heading is measured for the turn. Normally the DefaultDirection (the beak). A toucan that looks
-- straight up or down in the editor has no heading there, then the local axis that lies flattest in the x/z plane is taken.
local function choosePatrolYawAxis()
    local candidates = { toucan:getDefaultDirection(), Vector3(1, 0, 0), Vector3(0, 1, 0), Vector3(0, 0, 1) };
    local bestAxis = candidates[1];
    local bestLength = -1;
    for i = 1, #candidates do
        local world = patrolEditorOrientation * candidates[i];
        local length = world.x * world.x + world.z * world.z;
        -- The beak wins as long as it lies clearly sideways.
        if (1 == i and length >= 0.25) then
            return candidates[i];
        end
        if (length > bestLength) then
            bestLength = length;
            bestAxis = candidates[i];
        end
    end
    return bestAxis;
end

-- The ToucanUp is steered here directly and not by the moving behavior (that one stays on NONE).
-- 2026-11-23: it keeps the orientation of the editor (no more tilting into the flight direction, it turned head up). When
-- the flight changes sides at a waypoint it turns half around the up axis, fast: the omega is set here directly
-- (applyOmegaForce, latched) with up to TOUCAN.patrolMaxTurnSpeed rad/s. applyOmegaForceRotateTo caps the turn at 2 rad/s,
-- a half turn took 1.6 seconds. Only the up axis turns, the other two are held at 0, so it never tilts.
local function updatePatrolFlight()
    local delta = patrolPoints[patrolIndex] - getToucanPosition();
    if (delta:length() <= config.goalRadius) then
        patrolIndex = (patrolIndex % #patrolPoints) + 1;
        delta = patrolPoints[patrolIndex] - getToucanPosition();
    end

    local direction = delta:normalisedCopy();
    -- Latched by the physics: it keeps this velocity until the next command. The toucan flies with a gravity of 0.
    physicsComponent:applyRequiredForceForVelocity(direction * config.patrolSpeed);

    -- Only a clear sideways part changes the facing, so a vertical flight does not flip back and forth.
    if (direction.x > 0.2) then
        patrolFacingLeft = false;
    elseif (direction.x < -0.2) then
        patrolFacingLeft = true;
    end

    local targetOrientation = patrolEditorOrientation;
    if (patrolFacingLeft ~= patrolEditorFacingLeft) then
        targetOrientation = Quaternion(Radian(math.pi), Vector3(0, 1, 0)) * patrolEditorOrientation;
    end

    local currentHeading = getHeading(physicsComponent:getOrientation() * patrolYawAxis);
    local targetHeading = getHeading(targetOrientation * patrolYawAxis);
    local omegaY = 0;
    if (nil ~= currentHeading and nil ~= targetHeading) then
        local error = targetHeading - currentHeading;
        while (error > math.pi) do
            error = error - 2 * math.pi;
        end
        while (error < -math.pi) do
            error = error + 2 * math.pi;
        end
        if (math.abs(error) > 0.01) then
            omegaY = math.max(-config.patrolMaxTurnSpeed, math.min(config.patrolMaxTurnSpeed, error * config.patrolTurnStrength));
        end
    end
    physicsComponent:applyOmegaForce(Vector3(0, omegaY, 0));
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

Toucan["connect"] = function(gameObject)
    toucan = AppStateManager:getGameObjectController():castGameObject(gameObject);
    toucanId = toucan:getId();
    profile = getEnemyProfile(toucan:getTagName());
    config = TOUCAN;
    isAttacker = ("Toucan" == toucan:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);

    physicsComponent = toucan:getPhysicsRagDollComponentV2();
    physicsActiveComponent = toucan:getPhysicsActiveComponent();

    energyBar = toucan:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;

    animationBlender = toucan:getAnimationComponentV2():getAnimationBlender();
    registerAnimations();

    damageTimer = 0;
    isDead = false;
    patrolIndex = 1;
    patrolEditorOrientation = nil;
    patrolEditorFacingLeft = false;
    patrolYawAxis = nil;
    patrolFacingLeft = false;
    stateTimer = 0;
    diveCooldownTimer = 0;
    flightTimer = 0;
    wanderSide = 1;
    isVulnerable = false;
    hasReachedGoal = false;
    goalReachedHandler = nil;

    aiLuaComponent = toucan:getAiLuaComponent();
    movingBehavior = aiLuaComponent:getMovingBehavior();
    -- Open air, nothing can wedge it - and the slow approach to a waypoint would look exactly like being stuck.
    movingBehavior:setStuckCheckTime(0);
    movingBehavior:setGoalRadius(config.goalRadius);
    -- Turns the toucan into its flight direction. Attention: needs the DefaultDirection of the game object to be
    -- the direction of the beak.
    movingBehavior:setAutoOrientation(true);
    movingBehavior:setRotationSpeed(config.rotationSpeed);
    -- The wings must keep flapping while it hovers or turns around (auto animation runs the clip with the flight speed).
    movingBehavior:setAutoAnimation(false);
    movingBehavior:getPath():setRepeat(false);
    movingBehavior:getPath():setDirectionChange(false);

    -- The moving behavior clamps the steering velocity against the MaxSpeed of the physics component.
    physicsComponent:setMaxSpeed(math.max(config.diveSpeed, config.wanderSpeed, config.patrolSpeed) + 1);

    homePosition = toucan:getPosition();
    patrolPoints = nil;
    if (false == isAttacker) then
        findPatrolPoints();
    end

    -- ONE observer for all flights. The state that is currently flying puts its continuation into
    -- goalReachedHandler, see flyTo.
    aiLuaComponent:reactOnPathGoalReached(function()
        hasReachedGoal = true;
    end);

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Toucan["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Toucan["onEnemyDead"]);
end

Toucan["disconnect"] = function()
    -- Called at simulation stop AND when the toucan is deleted while the simulation runs (killed).
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyHitListenerId = nil;
    enemyDeadListenerId = nil;

    toucan = nil;
    toucanId = nil;
    player = nil;
    profile = nil;
    config = nil;
    physicsComponent = nil;
    physicsActiveComponent = nil;
    animationBlender = nil;
    aiLuaComponent = nil;
    movingBehavior = nil;
    energyBar = nil;

    damageTimer = 0;
    isDead = false;
    homePosition = nil;
    patrolPoints = nil;
    isVulnerable = false;
    hasReachedGoal = false;
    goalReachedHandler = nil;
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

Toucan["onEnemyHit"] = function(eventData)
    -- The event fires for ANY hit enemy - only react if it's this one.
    if (eventData["enemyId"] ~= toucanId) then
        do return end;
    end

    -- Restarted on every hit, so a second blow extends the reaction instead of cutting it off.
    damageTimer = startEnemyDamageAnimation(animationBlender, profile, toucan);
    showEnergyBar(eventData["remainingEnergy"]);

    -- The ToucanUp simply flies on along its waypoints.
    if (false == isAttacker) then
        do return end;
    end

    -- Thrown back first, then StunnedState holds it until the stun is over. BehaviorType.NONE and not STOP: STOP
    -- would latch a velocity of zero every frame and brake the impulse away at once.
    goalReachedHandler = nil;
    movingBehavior:getPath():clear();
    movingBehavior:setBehavior(BehaviorType.NONE);

    -- The heavy blow of the black belt throws further.
    local knockbackFactor = getKnockbackFactor(eventData);
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(eventData["hitDirection"].x * config.hitKnockbackHorizontal * knockbackFactor, config.hitKnockbackUp * knockbackFactor, 0));

    aiLuaComponent:changeState(StunnedState);
end

Toucan["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= toucanId) then
        do return end;
    end

    isDead = true;
    goalReachedHandler = nil;
    -- Releases the latched turn of the ToucanUp (updatePatrolFlight), the ragdoll would keep spinning.
    physicsComponent:applyOmegaForce(Vector3(0, 0, 0));

    aiLuaComponent:changeState(DeadState);

    -- WeaponStick only switches an AiPathFollowComponent off: the toucan is driven by its AiLuaComponent, without
    -- this the moving behavior would keep pushing the ragdoll around.
    movingBehavior:getPath():clear();
    movingBehavior:setBehavior(BehaviorType.NONE);

    -- Only if the bar is up anyway (the toucan was hit shortly before). Killed with one blow, the bar is not shown at all.
    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    playSound("Death");

    local ragDollComponent = toucan:getPhysicsRagDollComponentV2();
    -- The toucan flies with a gravity of zero, so without this the corpse would hang in the air.
    ragDollComponent:setGravity(Vector3(0, config.deathGravityY, 0));
    ragDollComponent:setState("Ragdolling");
    -- ONE impulse, not the latched applyRequiredForceForVelocity, which would hold the body at a constant velocity.
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    ragDollComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(toucanId, profile.deathDeleteDelay);
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame. The states only set their flight up and run their own timers in
-- execute, this one does what holds for every state.
--
-- No sleeping while the player is far away (updateEnemySleep): it only knows the AiPathFollowComponent, and a toucan
-- costs nearly nothing.
---------------------------------------------------------------------------------------------------
Toucan["update"] = function(dt)
    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    if (true == isDead) then
        do return end;
    end

    if (damageTimer > 0) then
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            endEnemyDamageAnimation(animationBlender, profile);
        end
    end

    if (diveCooldownTimer > 0) then
        diveCooldownTimer = diveCooldownTimer - dt;
    end

    -- One frame after the last waypoint was reached, see flyTo. The handler is taken out BEFORE it is called,
    -- because it usually starts the next flight and sets a new one.
    if (nil ~= goalReachedHandler) then
        flightTimer = flightTimer + dt;
        if (true == hasReachedGoal or flightTimer >= config.maxFlightTime) then
            hasReachedGoal = false;
            local handler = goalReachedHandler;
            goalReachedHandler = nil;
            handler();
        end
    end
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent. The start state in the editor is StartState.
---------------------------------------------------------------------------------------------------

-- Picks the first real state by the TagName. In execute and not in enter: a changeState inside the enter of the
-- start state would run while the state machine is still setting that start state up.
StartState = {}

StartState["execute"] = function(gameObject, dt)
    -- The up vector joint (ConstraintDirection) only lets the body turn around its pin. The attacking toucan turns around
    -- the up axis (facing left / right). Released and created anew, so the joint takes the body's current orientation:
    -- setting the pin of the existing joint would tilt the body until its old pin axis points along the new one.
    -- The ToucanUp gets no joint: it turns around the depth axis (head first into every direction) AND half around the up
    -- axis when it changes sides, one pin can not allow both. Its orientation is held by updatePatrolFlight every frame.
    physicsComponent:releaseConstraintDirection();
    if (true == isAttacker) then
        physicsComponent:setConstraintDirection(Vector3(0, 1, 0));
    end

    if (true == isAttacker) then
        aiLuaComponent:changeState(WanderState);
    else
        aiLuaComponent:changeState(PatrolState);
    end
end

---------------------------------------------------------------------------------------------------

-- ToucanUp: flies its waypoints (patrolPoints) for ever. A hit does not stop it.
PatrolState = {}

PatrolState["enter"] = function(gameObject)
    blendAnimation(AnimationBlender.ANIM_WALK_NORTH, 0.3);
    -- Steered directly, see updatePatrolFlight.
    hover();
    movingBehavior:setBehavior(BehaviorType.NONE);
    patrolIndex = 1;
    patrolEditorOrientation = physicsComponent:getOrientation();
    patrolYawAxis = choosePatrolYawAxis();
    -- The side the editor orientation looks to. Looks it straight up / down or into the depth: the side of the first flight,
    -- so the first leg is flown exactly as placed in the editor.
    local beak = patrolEditorOrientation * toucan:getDefaultDirection();
    if (beak.x > 0.2) then
        patrolEditorFacingLeft = false;
    elseif (beak.x < -0.2) then
        patrolEditorFacingLeft = true;
    else
        patrolEditorFacingLeft = (patrolPoints[patrolIndex].x < getToucanPosition().x);
    end
    patrolFacingLeft = patrolEditorFacingLeft;
end

PatrolState["execute"] = function(gameObject, dt)
    updatePatrolFlight();
    if (false == isPlayerSwimming()) then
        sendTouchingPlayer();
    end
end

---------------------------------------------------------------------------------------------------

WanderState = {}

WanderState["enter"] = function(gameObject)
    blendAnimation(AnimationBlender.ANIM_WALK_NORTH, 0.3);
    nextWanderLeg();
end

WanderState["execute"] = function(gameObject, dt)
    if (diveCooldownTimer <= 0 and true == isPlayerInDiveRange()) then
        aiLuaComponent:changeState(WindupState);
    end
end

---------------------------------------------------------------------------------------------------

WindupState = {}

WindupState["enter"] = function(gameObject)
    hover();
    blendAnimation(AnimationBlender.ANIM_IDLE_2, 0.15);
    playSound("Screech");
    stateTimer = config.windupTime;
end

WindupState["execute"] = function(gameObject, dt)
    -- He fell into the water meanwhile: no dive, back up.
    if (true == isPlayerSwimming()) then
        aiLuaComponent:changeState(ReturnState);
        return;
    end
    stateTimer = stateTimer - dt;
    if (stateTimer <= 0) then
        aiLuaComponent:changeState(DiveState);
    end
end

---------------------------------------------------------------------------------------------------

DiveState = {}

-- The swoop: a U shaped arc through the position the player has RIGHT NOW. Down from where the toucan is, past the
-- player at the lowest point, and out on the other side - only up to jump height, so the exhausted toucan can be
-- reached there.
DiveState["enter"] = function(gameObject)
    blendAnimation(AnimationBlender.ANIM_RUN, 0.15);
    playSound("Dive");

    local playerPosition = player:getPosition();
    local toucanPosition = getToucanPosition();

    -- Travels towards the player and on past him.
    local direction = 1;
    if (playerPosition.x < toucanPosition.x) then
        direction = -1;
    end

    -- At least a few units, so a player standing right below the toucan still gets an arc and not a vertical drop.
    local radius = math.max(math.abs(playerPosition.x - toucanPosition.x), config.diveMinRadius);
    local topY = toucanPosition.y;
    local bottomY = playerPosition.y + config.diveHeightOverPlayer;
    local exitY = playerPosition.y + config.exhaustedHeightOverPlayer;
    local points = config.diveArcPoints;

    local waypoints = {};
    for i = 1, points do
        -- From just after the start (-1) to the exit (+1), the lowest point is at 0 = the player.
        local t = -1 + 2 * i / points;
        if (t <= 0) then
            waypoints[i] = Vector3(playerPosition.x + direction * radius * t, bottomY + (topY - bottomY) * t * t, homePosition.z);
        else
            waypoints[i] = Vector3(playerPosition.x + direction * config.diveExitDistance * t, bottomY + (exitY - bottomY) * t * t, homePosition.z);
        end
    end

    flyTo(waypoints, config.diveSpeed, function()
        aiLuaComponent:changeState(ExhaustedState);
    end);
end

DiveState["execute"] = function(gameObject, dt)
    -- Only the dive hurts from a distance. Otherwise just running into the toucan does (contact). Not in the water: the swoop goes on
    -- over him (it was aimed before he fell in), but it does not hurt.
    if (false == isPlayerSwimming()) then
        sendDiveTouch();
    end
end

DiveState["exit"] = function(gameObject)
    setSound("Dive", false);
end

---------------------------------------------------------------------------------------------------

ExhaustedState = {}

ExhaustedState["enter"] = function(gameObject)
    hover();
    blendAnimation(AnimationBlender.ANIM_IDLE_1, 0.3);
    setVulnerable(true);
    stateTimer = config.exhaustedTime;
end

ExhaustedState["execute"] = function(gameObject, dt)
    stateTimer = stateTimer - dt;
    if (stateTimer <= 0) then
        aiLuaComponent:changeState(ReturnState);
    end
end

ExhaustedState["exit"] = function(gameObject)
    setVulnerable(false);
end

---------------------------------------------------------------------------------------------------

ReturnState = {}

ReturnState["enter"] = function(gameObject)
    blendAnimation(AnimationBlender.ANIM_WALK_NORTH, 0.3);

    flyTo({ homePosition }, config.wanderSpeed, function()
        diveCooldownTimer = config.diveCooldown;
        aiLuaComponent:changeState(WanderState);
    end);
end

---------------------------------------------------------------------------------------------------

-- The knockback impulse was given in onEnemyHit. Nothing drives the body until the stun is over.
StunnedState = {}

StunnedState["enter"] = function(gameObject)
    stateTimer = config.hitStunTime;
end

StunnedState["execute"] = function(gameObject, dt)
    stateTimer = stateTimer - dt;
    if (stateTimer <= 0) then
        aiLuaComponent:changeState(ReturnState);
    end
end

---------------------------------------------------------------------------------------------------

-- The ragdoll has taken over, see onEnemyDead.
DeadState = {}
