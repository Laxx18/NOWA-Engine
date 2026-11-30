module("Frog", package.seeall);
-- Scene: Level13

require("init");

-- The acid frog (TagName "Frog", see FROG and EnemyProfiles.Frog in init.lua).
--
-- It hops back and forth between the two waypoints of its AiPathFollowComponent. The component only holds the waypoints
-- (Activated false in the scene): the frog is driven here, with one jump impulse per hop. Every hop goes higher than the
-- player can jump, so the player has to catch it in the moment it sits on the ground between two hops.
--
-- Acid: every touch hurts, also jumping on it (hurtsOnTouch in its profile, see tryStartEnemyAttack in PrehistoricLax.lua).
-- A blow of the cudgel costs it energy (energy bar) and makes it turn around and hop the other way. Without energy it dies:
-- it falls into its ragdoll (Frog.rag), is thrown away and deleted, like the crocodile.
-- Sounds of the game object: "Jump" (Frog.wav, every hop), "Hurt", "Death".

local frog = nil;
local player = nil;
-- Event handlers compare against this id, never against frog:getId() (see Rhino.lua).
local frogId = nil;
local profile = nil;
local physicsComponent = nil;
local animationBlender = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

-- Shown for ENEMY_ENERGY_BAR_TIME seconds after every hit.
local energyBar = nil;
local energyBarTimer = 0;
local isDead = false;

-- The two ends of the way, x only. targetIndex: the end the frog hops to now.
local wayPoints = {};
local targetIndex = 2;

-- "ground": sits and waits for the next hop, "air": in the air.
local phase = "ground";
local phaseTimer = 0;
-- Half the width of the body and its height (bounding box of Frog.mesh: 0.63 x 0.62 x 0.44), read in connect.
local bodyHalfWidth = 0.3;
local bodyHeight = 0.6;
-- x where the last hop started: hops that do not get anywhere (wall, edge) turn the frog around.
local hopStartX = 0;
local stuckHops = 0;
local facingSign = 1;

Frog = {}

-- The clips of Frog.mesh (Lax, 2026-11-03): Failure, Fall, Idle, Idle_2, Jump_Up, Land, Roll, Roll_In_Place, Run, Run_In_Place, Sleep,
-- Success, Talk, Walk, Walk_In_Place. There is no damage clip, the beginning of Failure is the hit reaction (like the gorilla).
local function registerAnimations()
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Idle");
    animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_2, "Idle_2");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Jump_Up");
    animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Fall");
    animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_END, "Land");
    animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Failure");
end

local function playAnimation(animation, loop)
    animationBlender:blend5(animation, AnimationBlender.BLEND_WHILE_ANIMATING, 0.1, loop);
end

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- The x of both waypoints. Without waypoints the frog hops around its start position.
local function readWayPoints()
    wayPoints = {};
    local pathFollow = frog:getAiPathFollowComponent();
    if (nil ~= pathFollow) then
        for i = 0, pathFollow:getWaypointsCount() - 1 do
            local wayPoint = AppStateManager:getGameObjectController():getGameObjectFromId(pathFollow:getWaypointId(i));
            if (nil ~= wayPoint) then
                wayPoints[#wayPoints + 1] = wayPoint:getPosition().x;
            end
        end
    end

    if (#wayPoints < 2) then
        local x = frog:getPosition().x;
        wayPoints = { x - FROG.fallbackRange, x + FROG.fallbackRange };
        log("[Frog] " .. frog:getName() .. " has no two waypoints, it hops around its start position.");
    end
end

local function turnAround()
    if (1 == targetIndex) then
        targetIndex = 2;
    else
        targetIndex = 1;
    end
end

-- Turned towards the hop direction around the up axis, from the 'Default Direction' of the game object.
local function faceDirection(sign)
    facingSign = sign;
    local defaultDirection = frog:getDefaultDirection();
    local yaw = math.atan2(sign, 0) - math.atan2(defaultDirection.x, defaultDirection.z);
    local targetOrientation = Quaternion(Radian(yaw), Vector3(0, 1, 0));
    physicsComponent:applyOmegaForceRotateTo(targetOrientation, Vector3(0, 1, 0), FROG.turnStrength);
end

local function startHop()
    local targetX = wayPoints[targetIndex];
    local deltaX = targetX - frog:getPosition().x;
    if (math.abs(deltaX) <= FROG.goalRadius) then
        turnAround();
        targetX = wayPoints[targetIndex];
        deltaX = targetX - frog:getPosition().x;
    end

    local sign = 1;
    if (deltaX < 0) then
        sign = -1;
    end
    faceDirection(sign);

    -- Time in the air of a hop up and back down to the same height, the sideways speed is chosen so the hop ends at the waypoint at the latest.
    local gravity = math.abs(physicsComponent:getGravity().y);
    if (gravity < 0.1) then
        gravity = 29.9;
    end
    local flightTime = 2.0 * FROG.hopUpVelocity / gravity;
    local distance = math.min(math.abs(deltaX), FROG.maxHopDistance);
    local speedX = sign * distance / flightTime;

    hopStartX = frog:getPosition().x;
    -- ONE impulse, not the latched applyRequiredForceForVelocity, which would hold the body at that velocity (no gravity arc).
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(speedX, FROG.hopUpVelocity, 0));

    local jumpSound = frog:getSimpleSoundComponentFromName("Jump");
    if (nil ~= jumpSound) then
        jumpSound:setActivated(false);
        jumpSound:setActivated(true);
    end

    playAnimation(AnimationBlender.ANIM_JUMP_START, false);
    phase = "air";
    phaseTimer = 0;
end

local function land()
    phase = "ground";
    phaseTimer = 0;
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);

    -- A hop that did not get anywhere: something is in the way. The frog turns around instead of hopping against it forever.
    if (math.abs(frog:getPosition().x - hopStartX) < FROG.stuckDistance) then
        stuckHops = stuckHops + 1;
        if (stuckHops >= 2) then
            stuckHops = 0;
            turnAround();
        end
    else
        stuckHops = 0;
    end
end

Frog["connect"] = function(gameObject)
    frog = AppStateManager:getGameObjectController():castGameObject(gameObject);
    frogId = frog:getId();
    profile = getEnemyProfile(frog:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    physicsComponent = frog:getPhysicsRagDollComponentV2();

    energyBar = frog:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;
    isDead = false;

    animationBlender = frog:getAnimationComponentV2():getAnimationBlender();
    registerAnimations();
    playAnimation(AnimationBlender.ANIM_IDLE_1, true);

    -- The size of the frog for the acid touch from FROG, not from getSize: the player could push the frog away without being hurt.
    bodyHalfWidth = FROG.bodyHalfWidth;
    bodyHeight = FROG.bodyHeight;

    readWayPoints();
    targetIndex = 2;
    phase = "ground";
    -- Not all frogs hop in the same rhythm.
    phaseTimer = math.random() * FROG.groundTime;
    stuckHops = 0;
    hopStartX = frog:getPosition().x;

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Frog["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Frog["onEnemyDead"]);
end

Frog["disconnect"] = function()
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        enemyHitListenerId = nil;
    end
    if (nil ~= enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        enemyDeadListenerId = nil;
    end

    frog = nil;
    player = nil;
    frogId = nil;
    profile = nil;
    physicsComponent = nil;
    animationBlender = nil;
    energyBar = nil;
    energyBarTimer = 0;
    isDead = false;
    wayPoints = {};
end

-- A blow of the cudgel (or a thrown stone) that does not kill: the frog turns around and hops the other way. The hit direction
-- decides: it hops away from the player.
Frog["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= frogId or true == isDead) then
        do return end;
    end

    -- Blocked hits (front armor) do not exist for the frog, but the event carries the energy anyway.
    if (nil ~= eventData["remainingEnergy"]) then
        showEnergyBar(eventData["remainingEnergy"]);
    end

    local hitDirectionX = facingSign;
    if (nil ~= eventData["hitDirection"]) then
        hitDirectionX = eventData["hitDirection"].x;
    end
    -- The waypoint that lies in the direction of the blow.
    if (wayPoints[1] < wayPoints[2]) == (hitDirectionX > 0) then
        targetIndex = 2;
    else
        targetIndex = 1;
    end

    playEnemyHurtSound(frog);
    playAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, false);

    -- On the ground it hops away right after the short shock, in the air it lands first.
    if ("ground" == phase) then
        phaseTimer = FROG.groundTime - FROG.hitHopDelay;
    end
end

-- The last blow: ragdoll, thrown away in the direction of the blow, deleted after profile.deathDeleteDelay.
Frog["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= frogId or true == isDead) then
        do return end;
    end

    isDead = true;

    -- Only if the bar is up anyway (the frog was hit shortly before). Killed with one blow, the bar is not shown at all.
    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    local directionX = 1;
    if (nil ~= eventData["hitDirection"] and eventData["hitDirection"].x < 0) then
        directionX = -1;
    end

    local deathSound = frog:getSimpleSoundComponentFromName("Death");
    if (nil ~= deathSound) then
        deathSound:setActivated(true);
    end

    -- Formerly only the Failure clip and a jump impulse: the frog simply flew away stiff, the clip was hardly to see.
    physicsComponent:applyOmegaForce(Vector3(0, 0, 0));
    physicsComponent:setState("Ragdolling");
    -- The heavy blow of the black belt throws further (knockbackFactor, see getKnockbackFactor in init.lua).
    local knockbackFactor = getKnockbackFactor(eventData);
    physicsComponent:applyRequiredForceForJumpVelocity(Vector3(directionX * profile.deathKnockbackHorizontal * knockbackFactor, profile.deathKnockbackUp * knockbackFactor, 0));

    AppStateManager:getGameObjectController():deleteDelayedGameObject(frogId, profile.deathDeleteDelay);
end

Frog["update"] = function(dt)
    if (nil == frog or nil == player) then
        do return end;
    end

    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    -- Dead: no acid anymore, no hops, it only flies away until it is deleted.
    if (true == isDead) then
        do return end;
    end

    -- Far away from the player: nothing to do. The frog keeps its place, its body rests on the ground.
    local delta = player:getPosition() - frog:getPosition();
    if (math.abs(delta.x) > FROG.activeDistanceX or math.abs(delta.y) > FROG.activeDistanceY) then
        do return end;
    end

    -- Acid: the player's script hurts him as soon as his body overlaps the frog's body, see hurtsOnTouch. Both positions are at the feet:
    -- the player is hurt from standing on the frog (delta.y up to its height) down to the frog touching his head (delta.y down to -his height).
    -- The tolerance also sideways: pushing the frog (both bodies only touching) has to hurt as well.
    if (math.abs(delta.x) <= bodyHalfWidth + FROG.playerHalfWidth + FROG.touchTolerance and delta.y <= bodyHeight + FROG.touchTolerance
        and delta.y >= -(FROG.playerHeight + FROG.touchTolerance)) then
        local eventData = {};
        eventData["enemyId"] = frogId;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end

    phaseTimer = phaseTimer + dt;

    if ("ground" == phase) then
        if (phaseTimer >= FROG.groundTime) then
            startHop();
        end
        do return end;
    end

    -- In the air: landed when it does not move up or down anymore (after a short moment, the jump impulse needs a frame).
    local velocityY = physicsComponent:getVelocity().y;
    if (phaseTimer > 0.15 and velocityY < -1.0) then
        playAnimation(AnimationBlender.ANIM_FALL, true);
    end
    if (phaseTimer > FROG.minAirTime and math.abs(velocityY) < FROG.landVelocity) then
        land();
    elseif (phaseTimer > FROG.maxAirTime) then
        -- Stuck somewhere in the air (e.g. on an edge): counts as landed.
        land();
    end
end
