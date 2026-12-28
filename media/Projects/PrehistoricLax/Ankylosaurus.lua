module("Ankylosaurus", package.seeall);
-- Scene: Level39

require("init");

---------------------------------------------------------------------------------------------------
-- Ankylosaurus: the armoured dinosaur of the jungle (area 4, TagName "Ankylosaurus", see ANKYLOSAURUS and EnemyProfiles.Ankylosaurus in
-- init.lua). It is tough (much energy) and does not attack by itself. It patrols slowly between its waypoints; when it sees the player it
-- stops, turns to him and watches him, and walks on only when he is gone. Stands the player right in front of its head, it rams him
-- (Attack_1, ANKYLOSAURUS.front..., every frontCooldown at most). Its answer is the tail: after 1 or 2 hits (random) it strikes back,
-- at random one of two blows:
--   Attack_2  fast turn, tail hit (ANKYLOSAURUS.swipe...), 30 damage
--   Attack_3  strong tail spin, throws the player far away (ANKYLOSAURUS.spin...), 50 damage
-- It only stood there. Now it runs at the player (ChaseState, ANKYLOSAURUS.chase...) as soon as it has seen him and
-- rams him when it is there (Attack_1), often followed by the tail swipe (frontComboChance). It stops at the edge of its platform and at walls.
-- The tail swipe (Attack_2) plays faster (swipeClipSpeed) and lands earlier.
-- It also attacks by itself (hit, jump away, hit was too boring): stands the player a few meters away (chargeMinX ..
-- chargeMaxX) and it has seen him, it snorts (ChargeState, windup = the warning), runs at him and ends with the tail swipe (Attack_2). It runs
-- straight and does not steer during the run: jumping over it or stepping back out of the tail reach dodges it. Hitting its head in the
-- windup stops the run (it flinches). It never runs over the edge of its platform or into a wall.
-- Each blow lands only after its impact time: until then the player can jump up (onlyGrounded, a jumping player is not hit) or away
-- (out of the tail's reach). Running into it never hurts (scriptedAttacksOnly), the blows come as BossStrikeEvent (see onBossStrike in
-- PrehistoricLax.lua).
-- Front armor (frontArmor in its profile): blows on its head are blocked, they count towards the tail blow. After every tail blow it stands
-- open for ANKYLOSAURUS.openTime seconds (EnemyVulnerableEvent, the armor is off, no attack meanwhile): dodge the tail, then hit.
-- From behind it can not be hurt, there is only the tail (backArmor in its profile, see WeaponStick.lua): the blow is blocked, but it
-- counts towards the tail blow like a real hit. Who jumps over it and lands next to it gets the tail at once (ANKYLOSAURUS.jumpOver...),
-- so jumping over it is no trick.
--
-- States: AiLuaComponent (enter / execute / exit, like Pterodactyl.lua and ToonDeer.lua), start state StartState.
--   StartState  -> PatrolState (two waypoints or more) or WatchState (it stands on its spot)
--   PatrolState walks to the next waypoint (only x counts), at a waypoint: PauseState
--   PauseState  stands for ANKYLOSAURUS.waypointPause, then TurnState (turns around, Turn_L / Turn_R) and walks on
--   WatchState  it sees the player: stands, turns to him, roars once per encounter. Lost for lostTime: back to patrolling.
--               Player in front of its head: FrontAttackState (Attack_1), then WatchState or the tail swipe (combo)
--               Player a few meters away and the cooldown over: ChargeState (snort, run, then CounterState with the swipe)
--               Otherwise, the player not close yet: ChaseState
--   ChaseState  runs at the player (steers), there: FrontAttackState. Edge, wall, player lost or too high / low: WatchState
--   ChargeState  windup (chargeWindupTime), then the run towards where the player stood, then the tail swipe (CounterState)
--   CounterState the tail blow (Attack_2 or Attack_3), then WatchState
--   DeadState   Die clip, then deleted
-- The twitch of a hit (Damage_Light, Damage_Heavy for a strong blow) runs in Ankylosaurus["update"] (damageTimer, isBusy). During a tail
-- blow a hit only costs energy, it does not stop the blow (armour).
-- Clips: registered in registerAnimations (like Pterodactyl.lua). With and without the prefix "Ankylosaurus_", an *_In_Place walk is
-- preferred (a walk clip with root motion would walk the mesh away from its body).
--
-- Needs on the game object: PhysicsRagDollComponentV2 (Ankylosaurus.rag, ConstraintAxis 0 0 1), AnimationComponentV2, AiLuaComponent
-- (Start State Name StartState) after the LuaScriptComponent, ValueBarComponent, Category "Enemy", TagName "Ankylosaurus".
-- Optional: AiPathFollowComponent with two waypoints or more (deactivated, it only holds them), SimpleSoundComponents named "Roar"
-- (dino2.wav), "Tail", "Hurt" (hurt8.wav), "Death" (MammothDeath.wav), one-shots: FadeInFadeOut 0 0.
---------------------------------------------------------------------------------------------------

local anky = nil;
local player = nil;
-- Event handlers compare against this id, never against anky:getId() (see Rhino.lua).
local ankyId = nil;
local profile = nil;
local physicsComponent = nil;
local animationBlender = nil;
local aiLuaComponent = nil;
local enemyHitListenerId = nil;
local enemyDeadListenerId = nil;

local energyBar = nil;
local energyBarTimer = 0;
local damageTimer = 0;
local isDead = false;
-- Energy after the last hit, for the strength of the next one (Damage_Heavy).
local lastEnergy = 0;

-- Hits until the next tail blow (1 or 2, random), and whether the blow waits for the end of the hit twitch.
local hitsUntilCounter = 1;
-- The blow of the CounterState: "swipe" (Attack_2) or "spin" (Attack_3), and whether it has landed already.
local counterKind = "swipe";
local counterStruck = false;
-- True once the forward jump of the bite (Attack_1, FrontAttackState) has started, see lungeAtPlayer.
local lungeStarted = false;
-- True while the CounterState runs (own flag, the AiLuaComponent only reports state names).
local isCountering = false;
-- Seconds until the next Attack_1 is allowed.
local frontCooldown = 0;
-- Seconds until the next charge is allowed, the direction of the running charge, and true: the next CounterState is the swipe (end of a charge).
local chargeCooldown = 0;
local chargeSign = 1;
local forceSwipe = false;
-- > 0: the player was above its back a moment ago (jumped over it), see updateJumpOver.
local jumpOverTimer = 0;
-- > 0: open after a tail blow (armor off, no attack), see setOpen.
local openTimer = 0;

-- Seconds in the current state.
local phaseTimer = 0;
-- Seconds the player is out of sight (WatchState).
local lostTimer = 0;
-- Roared at the player in this encounter already (reset when it goes back to patrolling).
local hasRoared = false;
local facingSign = 1;
-- Patrol between the waypoints (x positions). Empty: it stands.
local wayPoints = {};
local targetIndex = 1;
local walkDirection = 1;
local isWalking = false;

Ankylosaurus = {}

local function blendAnimation(animationId, loop, blendTime)
    if (nil == animationBlender or false == animationBlender:hasAnimation(animationId)) then
        do return end;
    end
    animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.2, loop);
end

local function playSound(name)
    local sound = anky:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

-- The first clip of 'candidates' the mesh has, with or without the prefix "Ankylosaurus_" (see findClip in Lion.lua). An unknown clip name
-- lets Ogre throw on the first blend, so only existing ones are registered.
local function findClip(available, candidates)
    for i = 1, #candidates do
        if (true == available["Ankylosaurus_" .. candidates[i]]) then
            return "Ankylosaurus_" .. candidates[i];
        end
        if (true == available[candidates[i]]) then
            return candidates[i];
        end
    end
    return nil;
end

local function registerClip(available, animationId, candidates)
    local clipName = findClip(available, candidates);
    if (nil ~= clipName) then
        animationBlender:registerAnimation(animationId, clipName);
    else
        log("[Ankylosaurus] No clip for " .. candidates[1]);
    end
end

-- The clips of Ankylosaurus.mesh: Attack_1/2/3, Damage_Heavy, Damage_Light, Die, Fall, Get_Up, Idle, Idle_2, Idle_3, Jump_Up, Land, Roar,
-- Run, Run_Turn_Left/Right, Turn_Left/Right, Walk, Walk_Turn_Left/Right.
local function registerAnimations()
    animationBlender = anky:getAnimationComponentV2():getAnimationBlender();
    local available = {};
    local clipNames = animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end
    registerClip(available, AnimationBlender.ANIM_IDLE_1, { "Idle" });
    registerClip(available, AnimationBlender.ANIM_IDLE_2, { "Idle_2", "Idle" });
    registerClip(available, AnimationBlender.ANIM_IDLE_3, { "Idle_3", "Idle" });
    registerClip(available, AnimationBlender.ANIM_WALK_NORTH, { "Walk_In_Place", "Walk_InPlace", "Walk" });
    registerClip(available, AnimationBlender.ANIM_RUN, { "Run_In_Place", "Run_InPlace", "Run" });
    -- The mesh calls them Turn_Left / Turn_Right (Walk_Turn_Left / _Right, Run_Turn_Left / _Right).
    registerClip(available, AnimationBlender.ANIM_ACTION_1, { "Turn_Left", "Walk_Turn_Left", "Turn_L", "Walk_Turn_L" });
    registerClip(available, AnimationBlender.ANIM_ACTION_2, { "Turn_Right", "Walk_Turn_Right", "Turn_R", "Walk_Turn_R" });
    registerClip(available, AnimationBlender.ANIM_ROAR, { "Roar" });
    registerClip(available, AnimationBlender.ANIM_ATTACK_1, { "Attack_1" });
    registerClip(available, AnimationBlender.ANIM_ATTACK_2, { "Attack_2" });
    registerClip(available, AnimationBlender.ANIM_ATTACK_3, { "Attack_3" });
    registerClip(available, AnimationBlender.ANIM_TAKE_DAMAGE, { "Damage_Light", "Damage_Heavy" });
    registerClip(available, AnimationBlender.ANIM_KNOCK_DOWN, { "Damage_Heavy", "Damage_Light" });
    registerClip(available, AnimationBlender.ANIM_DEAD_1, { "Die" });
    registerClip(available, AnimationBlender.ANIM_FALL, { "Fall" });
    registerClip(available, AnimationBlender.ANIM_JUMP_START, { "Jump_Up" });
    registerClip(available, AnimationBlender.ANIM_JUMP_END, { "Land" });
    registerClip(available, AnimationBlender.ANIM_GETUP, { "Get_Up" });
end

local function showEnergyBar(value)
    energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    energyBar:setActivated(canSeeEnemyEnergy());
    energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

-- Turned towards +x (sign 1) or -x around the up axis, from the 'Default Direction' of the game object (like ToonDeer.lua). A force, no
-- setOrientation on the body.
local function faceDirection(sign)
    facingSign = sign;
    local defaultDirection = anky:getDefaultDirection();
    local yaw = math.atan2(sign, 0) - math.atan2(defaultDirection.x, defaultDirection.z);
    physicsComponent:applyOmegaForceRotateTo(Quaternion(Radian(yaw), Vector3(0, 1, 0)), Vector3(0, 1, 0), ANKYLOSAURUS.turnStrength);
end

local function getPlayerSign()
    if (player:getPosition().x < anky:getPosition().x) then
        return -1;
    end
    return 1;
end

-- The horizontal velocity is latched by the physics, the vertical one is left to gravity (see Mandrill.lua).
local function drive(velocityX)
    physicsComponent:applyRequiredForceForVelocity(Vector3(velocityX, math.min(physicsComponent:getVelocity().y, 0), 0));
end

local function keepFalling()
    if (physicsComponent:getVelocity().y < -0.1) then
        physicsComponent:setVerticalLatchFree();
    end
end

-- The x positions of the waypoints of its AiPathFollowComponent (the component itself stays deactivated, it only holds them).
local function readWayPoints()
    wayPoints = {};
    local pathFollow = anky:getAiPathFollowComponent();
    if (nil == pathFollow) then
        do return end;
    end
    for i = 0, pathFollow:getWaypointsCount() - 1 do
        local wayPoint = AppStateManager:getGameObjectController():getGameObjectFromId(pathFollow:getWaypointId(i));
        if (nil ~= wayPoint) then
            wayPoints[#wayPoints + 1] = wayPoint:getPosition().x;
        end
    end
    if (#wayPoints < 2) then
        wayPoints = {};
    end
end

local function stopWalking()
    isWalking = false;
    drive(0);
end

-- Whether a ray of its physics from 'from' to 'to' hits nothing of ANKYLOSAURUS.sightBlockingCategories (getContactOnLine, see
-- isSegmentFree in ToonDeer.lua). Pickups (category Item) do not count.
local function isSegmentFree(from, to)
    if ((to - from):length() < 0.05) then
        return true;
    end
    local contactData = physicsComponent:getContactOnLine(from, to, ANKYLOSAURUS.sightBlockingCategories);
    local hitGameObject = contactData:getHitGameObject();
    if (nil == hitGameObject) then
        -- A hit without game object still reports a height below 500, nothing hit reports 500.
        return contactData:getHeight() >= 500.0;
    end
    return "Item" == hitGameObject:getCategory();
end

-- Does it look at the player (not only turn towards him)?
local function isFacingPlayer()
    local forward = anky:getOrientation() * anky:getDefaultDirection();
    return forward.x * getPlayerSign() >= ANKYLOSAURUS.sightFacingDot;
end

-- It sees the player: within sightRangeX / sightRangeY, a free line from its eyes to his chest, and it looks at him. Closer than
-- noticeDistance it notices him also behind its back (it hears him).
local function seesPlayer()
    local delta = player:getPosition() - anky:getPosition();
    if (math.abs(delta.x) > ANKYLOSAURUS.sightRangeX or math.abs(delta.y) > ANKYLOSAURUS.sightRangeY) then
        return false;
    end
    if (math.abs(delta.x) > ANKYLOSAURUS.noticeDistance and false == isFacingPlayer()) then
        return false;
    end
    local eyes = anky:getPosition() + Vector3(0, ANKYLOSAURUS.eyeHeight, 0);
    local chest = player:getPosition() + Vector3(0, ANKYLOSAURUS.playerChestHeight, 0);
    return isSegmentFree(eyes, chest);
end

-- The player stands in front of its head: on the side it looks to, within frontReachX of its middle, about on its height.
local function isPlayerInFront()
    local delta = player:getPosition() - anky:getPosition();
    if (math.abs(delta.y) > ANKYLOSAURUS.frontReachY) then
        return false;
    end
    return delta.x * facingSign > 0 and math.abs(delta.x) <= ANKYLOSAURUS.frontReachX and true == isFacingPlayer();
end

-- The ram of Attack_1: hits only in front of the head (the side it looks to), also a jumping player within reach.
-- Lax got hurt 20-30 cm in front of its snout. The blow now only lands within frontHitReachX (snout + the half width of
-- the player), the start of the attack (isPlayerInFront, frontReachX) is farther away: the forward jump (lungeAtPlayer) closes the gap.
local function strikeWithHead()
    local delta = player:getPosition() - anky:getPosition();
    if (delta.x * facingSign <= 0 or math.abs(delta.x) > ANKYLOSAURUS.frontHitReachX or math.abs(delta.y) > ANKYLOSAURUS.frontReachY) then
        do return end;
    end
    local eventData = {};
    eventData["enemyId"] = ankyId;
    eventData["sourcePosition"] = anky:getPosition();
    eventData["strengthFactor"] = ANKYLOSAURUS.frontStrengthFactor;
    eventData["knockbackHorizontal"] = ANKYLOSAURUS.frontKnockbackHorizontal;
    eventData["knockbackUp"] = ANKYLOSAURUS.frontKnockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

-- Ground in front of it (sign = running direction): a ray down a little ahead of its body. No ground = the edge of its platform.
local function hasGroundAhead(sign)
    local position = anky:getPosition();
    local from = position + Vector3(sign * ANKYLOSAURUS.chargeLookAheadX, 0.5, 0);
    local to = position + Vector3(sign * ANKYLOSAURUS.chargeLookAheadX, -1.5, 0);
    return false == isSegmentFree(from, to);
end

-- The bite jumps at the player: from lungeStartTime until the impact it hops (lungeUp, once) and runs at him, so its snout
-- reaches him at frontImpactTime. It stops at lungeStopX from him (no pushing into him) and at the edge of its platform.
local function lungeAtPlayer(delta)
    local velocity = physicsComponent:getVelocity();
    local verticalSpeed = math.min(velocity.y, 0);
    if (false == lungeStarted) then
        lungeStarted = true;
        verticalSpeed = ANKYLOSAURUS.lungeUp;
        physicsComponent:setVerticalLatchFree();
    elseif (velocity.y > 0) then
        -- Keeps the hop, drive would cut it off.
        verticalSpeed = velocity.y;
    end

    local speed = 0;
    local gap = math.abs(delta.x) - ANKYLOSAURUS.lungeStopX;
    if (gap > 0 and delta.x * facingSign > 0 and true == hasGroundAhead(facingSign)) then
        local timeLeft = math.max(ANKYLOSAURUS.frontImpactTime - phaseTimer, 0.05);
        speed = math.min(gap / timeLeft, ANKYLOSAURUS.lungeMaxSpeed);
    end
    physicsComponent:applyRequiredForceForVelocity(Vector3(facingSign * speed, verticalSpeed, 0));
end

-- A wall in front of its head.
local function hasWallAhead(sign)
    local position = anky:getPosition();
    local from = position + Vector3(0, ANKYLOSAURUS.eyeHeight * 0.6, 0);
    local to = position + Vector3(sign * ANKYLOSAURUS.chargeLookAheadX, ANKYLOSAURUS.eyeHeight * 0.6, 0);
    return false == isSegmentFree(from, to);
end

-- May it charge now? The player on its height, a few meters away, seen, the way there free (no edge, no wall right in front).
local function canCharge()
    if (chargeCooldown > 0) then
        return false;
    end
    local delta = player:getPosition() - anky:getPosition();
    local distanceX = math.abs(delta.x);
    if (distanceX < ANKYLOSAURUS.chargeMinX or distanceX > ANKYLOSAURUS.chargeMaxX or math.abs(delta.y) > ANKYLOSAURUS.chargeMaxY) then
        return false;
    end
    if (false == seesPlayer()) then
        return false;
    end
    local sign = getPlayerSign();
    return true == hasGroundAhead(sign) and false == hasWallAhead(sign);
end

-- May it run at the player? Seen, about on its height, not close yet (chaseStartX), the way free.
local function canChase()
    local delta = player:getPosition() - anky:getPosition();
    if (math.abs(delta.x) < ANKYLOSAURUS.chaseStartX or math.abs(delta.y) > ANKYLOSAURUS.chaseMaxY) then
        return false;
    end
    if (false == seesPlayer()) then
        return false;
    end
    local sign = getPlayerSign();
    return true == hasGroundAhead(sign) and false == hasWallAhead(sign);
end

local function getIdleState()
    if (#wayPoints >= 2) then
        return PatrolState;
    end
    return WatchState;
end

local function isBusy()
    return true == isDead or damageTimer > 0;
end

local function resetCounter()
    hitsUntilCounter = math.random(ANKYLOSAURUS.minHitsUntilCounter, ANKYLOSAURUS.maxHitsUntilCounter);
end

-- Open (armor off) or closed. WeaponStick.lua and the player's script listen to the EnemyVulnerableEvent.
local function setOpen(open)
    if (true == open) then
        openTimer = ANKYLOSAURUS.openTime;
    else
        openTimer = 0;
    end
    local eventData = {};
    eventData["enemyId"] = ankyId;
    eventData["isVulnerable"] = open;
    AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyVulnerableEvent, eventData);
end

-- The tail blow: the player within the reach of the tail (both sides, the tail sweeps around) and on the ground (onlyGrounded: a jump
-- is the way out). The damage is profile.strength * strengthFactor (onBossStrike in PrehistoricLax.lua).
local function strikeWithTail(reachX, reachY, strengthFactor, knockbackHorizontal, knockbackUp)
    local delta = player:getPosition() - anky:getPosition();
    if (math.abs(delta.x) > reachX or delta.y < -0.5 or delta.y > reachY) then
        do return end;
    end
    local eventData = {};
    eventData["enemyId"] = ankyId;
    eventData["sourcePosition"] = anky:getPosition();
    eventData["strengthFactor"] = strengthFactor;
    eventData["knockbackHorizontal"] = knockbackHorizontal;
    eventData["knockbackUp"] = knockbackUp;
    eventData["onlyGrounded"] = true;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

Ankylosaurus["connect"] = function(gameObject)
    anky = AppStateManager:getGameObjectController():castGameObject(gameObject);
    ankyId = anky:getId();
    profile = getEnemyProfile(anky:getTagName());
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    physicsComponent = anky:getPhysicsActiveComponent();

    energyBar = anky:getValueBarComponent();
    setupEnemyEnergyBar(energyBar, profile);
    energyBarTimer = 0;
    damageTimer = 0;
    isDead = false;
    lastEnergy = profile.energy;
    openTimer = 0;

    registerAnimations();

    aiLuaComponent = anky:getAiLuaComponent();
    aiLuaComponent:getMovingBehavior():setBehavior(BehaviorType.NONE);

    phaseTimer = 0;
    lostTimer = 0;
    hasRoared = false;
    counterKind = "swipe";
    counterStruck = false;
    isCountering = false;
    jumpOverTimer = 0;
    frontCooldown = ANKYLOSAURUS.frontFirstDelay;
    chargeCooldown = ANKYLOSAURUS.chargeFirstDelay;
    chargeSign = 1;
    forceSwipe = false;
    isWalking = false;
    targetIndex = 1;
    walkDirection = 1;
    facingSign = 1;
    resetCounter();
    readWayPoints();

    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, Ankylosaurus["onEnemyHit"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, Ankylosaurus["onEnemyDead"]);
end

Ankylosaurus["disconnect"] = function()
    if (nil ~= enemyHitListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
        enemyHitListenerId = nil;
    end
    if (nil ~= enemyDeadListenerId) then
        AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
        enemyDeadListenerId = nil;
    end

    anky = nil;
    player = nil;
    ankyId = nil;
    profile = nil;
    physicsComponent = nil;
    animationBlender = nil;
    aiLuaComponent = nil;
    energyBar = nil;
    energyBarTimer = 0;
    damageTimer = 0;
    isDead = false;
    openTimer = 0;
    wayPoints = {};
    isWalking = false;
end

Ankylosaurus["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= ankyId or true == isDead) then
        do return end;
    end

    local damage = 0;
    if (nil ~= eventData["remainingEnergy"]) then
        damage = lastEnergy - eventData["remainingEnergy"];
        lastEnergy = eventData["remainingEnergy"];
        showEnergyBar(eventData["remainingEnergy"]);
    end

    -- Open after a tail blow: every blow counts, no twitch (the player may hit again and again), no tail blow.
    if (openTimer > 0) then
        playEnemyHurtSound(anky);
        do return end;
    end

    -- During a tail blow the armour takes the hit: energy only (a blocked blow not even that), the blow goes on.
    if (true == isCountering) then
        if (true ~= eventData["blocked"]) then
            playEnemyHurtSound(anky);
        end
        do return end;
    end

    stopWalking();
    hitsUntilCounter = hitsUntilCounter - 1;
    if (hitsUntilCounter <= 0) then
        -- The answer comes at once, without the twitch: the impact time of the blow is the player's window.
        damageTimer = 0;
        aiLuaComponent:changeState(CounterState);
        do return end;
    end

    -- A blow on its armor: no damage and no twitch, it only turns to the player.
    if (true == eventData["blocked"]) then
        aiLuaComponent:changeState(WatchState);
        do return end;
    end

    if (damage >= ANKYLOSAURUS.heavyHitDamage) then
        playEnemyHurtSound(anky);
        blendAnimation(AnimationBlender.ANIM_KNOCK_DOWN, false, 0.1);
        damageTimer = ANKYLOSAURUS.heavyDamageDuration;
    else
        damageTimer = startEnemyDamageAnimation(animationBlender, profile, anky);
    end
    -- Hit from behind or while patrolling: afterwards it watches the player.
    aiLuaComponent:changeState(WatchState);
end

Ankylosaurus["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= ankyId or true == isDead) then
        do return end;
    end

    isDead = true;
    isWalking = false;
    damageTimer = 0;
    aiLuaComponent:changeState(DeadState);

    if (energyBarTimer > 0) then
        showEnergyBar(0);
    end

    playSound("Death");
    drive(0);
    -- Lax' clip list has a Die clip: it dies with it, no ragdoll throw (heavy armoured body). Then it is deleted.
    blendAnimation(AnimationBlender.ANIM_DEAD_1, false, 0.15);

    -- The tail hulls (PhysicsRagDollComponentV2 state "Animation", AnimationBones in Ankylosaurus.rag) go away at once, like the hit zones
    -- of the brachiosaurus: else the player gets stuck on the tail of the dying body. State "Inactive" = only the ellipsoid of the body.
    local ragDollComponent = anky:getPhysicsRagDollComponentV2();
    if (nil ~= ragDollComponent) then
        ragDollComponent:setState("Inactive");
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(ankyId, profile.deathDeleteDelay);
end

-- The player jumped over it: above its back (within jumpOverReachX, at least jumpOverHeight above its feet) and then down next to it
-- again within jumpOverMemory seconds -> the tail at once (CounterState), wherever he landed within landReachX.
local function updateJumpOver(dt)
    if (true == isCountering or damageTimer > 0 or openTimer > 0) then
        jumpOverTimer = 0;
        do return end;
    end
    local delta = player:getPosition() - anky:getPosition();
    if (math.abs(delta.x) <= ANKYLOSAURUS.jumpOverReachX and delta.y >= ANKYLOSAURUS.jumpOverHeight) then
        jumpOverTimer = ANKYLOSAURUS.jumpOverMemory;
        do return end;
    end
    if (jumpOverTimer <= 0) then
        do return end;
    end
    jumpOverTimer = jumpOverTimer - dt;
    if (delta.y <= ANKYLOSAURUS.landHeight and math.abs(delta.x) <= ANKYLOSAURUS.landReachX) then
        jumpOverTimer = 0;
        stopWalking();
        aiLuaComponent:changeState(CounterState);
    end
end

---------------------------------------------------------------------------------------------------
-- Called by the LuaScriptComponent every frame: what all states share (energy bar, falling, the twitch of a hit). The ankylosaurus itself
-- runs in the 'execute' of its state (AiLuaComponent).
---------------------------------------------------------------------------------------------------
Ankylosaurus["update"] = function(dt)
    if (nil == anky or nil == player) then
        do return end;
    end

    if (energyBarTimer > 0) then
        energyBarTimer = energyBarTimer - dt;
        if (energyBarTimer <= 0) then
            energyBar:setActivated(false);
        end
    end

    if (true == isDead) then
        drive(0);
        do return end;
    end

    if (frontCooldown > 0) then
        frontCooldown = frontCooldown - dt;
    end
    if (chargeCooldown > 0) then
        chargeCooldown = chargeCooldown - dt;
    end

    keepFalling();

    if (damageTimer > 0) then
        drive(0);
        damageTimer = damageTimer - dt;
        if (damageTimer <= 0) then
            blendAnimation(AnimationBlender.ANIM_IDLE_2, true);
        end
    end

    if (openTimer > 0) then
        openTimer = openTimer - dt;
        if (openTimer <= 0) then
            setOpen(false);
            resetCounter();
        end
    end

    updateJumpOver(dt);
end

---------------------------------------------------------------------------------------------------
-- States of the AiLuaComponent (enter / execute / exit, like Pterodactyl.lua). The start state in the editor is StartState.
-- While it twitches after a hit or is dead, 'execute' does nothing (isBusy).
---------------------------------------------------------------------------------------------------

-- Picks the first real state by the waypoints. In execute and not in enter: a changeState inside the enter of the start state would
-- run while the state machine is still setting that start state up (see Toucan.lua).
StartState = {}

StartState["execute"] = function(gameObject, dt)
    aiLuaComponent:changeState(getIdleState());
end

---------------------------------------------------------------------------------------------------
-- Patrol: walks slowly to the next waypoint. Sees the player: WatchState.

PatrolState = {}

PatrolState["enter"] = function(gameObject)
    isWalking = false;
    hasRoared = false;
end

PatrolState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    if (true == seesPlayer()) then
        aiLuaComponent:changeState(WatchState);
        do return end;
    end

    local deltaX = wayPoints[targetIndex] - anky:getPosition().x;
    if (math.abs(deltaX) <= ANKYLOSAURUS.waypointReachX) then
        aiLuaComponent:changeState(PauseState);
        do return end;
    end

    local sign = 1;
    if (deltaX < 0) then
        sign = -1;
    end
    faceDirection(sign);
    drive(sign * ANKYLOSAURUS.walkSpeed);
    if (false == isWalking) then
        isWalking = true;
        blendAnimation(AnimationBlender.ANIM_WALK_NORTH, true);
    end
end

PatrolState["exit"] = function(gameObject)
    stopWalking();
end

---------------------------------------------------------------------------------------------------
-- Pause at a waypoint: stands and looks around, then picks the next waypoint and turns around (TurnState).

PauseState = {}

PauseState["enter"] = function(gameObject)
    phaseTimer = 0;
    stopWalking();
    blendAnimation(AnimationBlender.ANIM_IDLE_3, false);
end

PauseState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    drive(0);
    if (true == seesPlayer()) then
        aiLuaComponent:changeState(WatchState);
        do return end;
    end

    phaseTimer = phaseTimer + dt;
    if (phaseTimer >= ANKYLOSAURUS.waypointPause) then
        if (targetIndex + walkDirection < 1 or targetIndex + walkDirection > #wayPoints) then
            walkDirection = -walkDirection;
        end
        targetIndex = targetIndex + walkDirection;
        aiLuaComponent:changeState(TurnState);
    end
end

---------------------------------------------------------------------------------------------------
-- Turn: turns to the next waypoint with the turn clip (Turn_L to -x, Turn_R to +x), then walks on.

TurnState = {}

TurnState["enter"] = function(gameObject)
    phaseTimer = 0;
    local sign = 1;
    if (wayPoints[targetIndex] < anky:getPosition().x) then
        sign = -1;
    end
    facingSign = sign;
    if (sign < 0) then
        blendAnimation(AnimationBlender.ANIM_ACTION_1, false);
    else
        blendAnimation(AnimationBlender.ANIM_ACTION_2, false);
    end
end

TurnState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    drive(0);
    faceDirection(facingSign);
    phaseTimer = phaseTimer + dt;
    if (phaseTimer >= ANKYLOSAURUS.turnTime) then
        aiLuaComponent:changeState(PatrolState);
    end
end

---------------------------------------------------------------------------------------------------
-- Watch: it has seen the player. Stands, turns to him, roars once per encounter. Does not come closer. When it has not seen him for
-- lostTime, it walks on (or stays, without waypoints).

WatchState = {}

WatchState["enter"] = function(gameObject)
    phaseTimer = 0;
    lostTimer = 0;
    stopWalking();
    if (false == hasRoared and true == seesPlayer()) then
        hasRoared = true;
        playSound("Roar");
        blendAnimation(AnimationBlender.ANIM_ROAR, false);
        phaseTimer = -ANKYLOSAURUS.roarTime;
    elseif (false == isBusy()) then
        blendAnimation(AnimationBlender.ANIM_IDLE_2, true);
    end
end

WatchState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    drive(0);
    -- After the roar: the idle clip.
    if (phaseTimer < 0) then
        phaseTimer = phaseTimer + dt;
        if (phaseTimer >= 0) then
            blendAnimation(AnimationBlender.ANIM_IDLE_2, true);
        end
    end

    local delta = player:getPosition() - anky:getPosition();
    if (math.abs(delta.x) <= ANKYLOSAURUS.sightRangeX and math.abs(delta.y) <= ANKYLOSAURUS.sightRangeY) then
        faceDirection(getPlayerSign());
    end

    -- Open after a tail blow: it only stands and watches.
    if (openTimer > 0) then
        do return end;
    end

    if (frontCooldown <= 0 and true == isPlayerInFront()) then
        aiLuaComponent:changeState(FrontAttackState);
        do return end;
    end

    -- Not while it still roars.
    if (phaseTimer >= 0 and true == canCharge()) then
        aiLuaComponent:changeState(ChargeState);
        do return end;
    end

    if (phaseTimer >= 0 and true == canChase()) then
        aiLuaComponent:changeState(ChaseState);
        do return end;
    end

    if (true == seesPlayer()) then
        lostTimer = 0;
    else
        lostTimer = lostTimer + dt;
        if (lostTimer >= ANKYLOSAURUS.lostTime and #wayPoints >= 2) then
            aiLuaComponent:changeState(PatrolState);
        end
    end
end

---------------------------------------------------------------------------------------------------
-- Front attack: the player stands in front of its head. Attack_1, the ram lands once at frontImpactTime, then back to watching, or (chance
-- frontComboChance, the player still within the reach of the tail) straight on with the tail swipe.
-- Like the tail blow, a hit during the ram costs energy only (isCountering).

FrontAttackState = {}

FrontAttackState["enter"] = function(gameObject)
    isCountering = true;
    phaseTimer = 0;
    counterStruck = false;
    lungeStarted = false;
    stopWalking();
    blendAnimation(AnimationBlender.ANIM_ATTACK_1, false, 0.1);
end

FrontAttackState["execute"] = function(gameObject, dt)
    if (true == isDead) then
        do return end;
    end

    phaseTimer = phaseTimer + dt;
    if (false == counterStruck and phaseTimer >= ANKYLOSAURUS.lungeStartTime) then
        lungeAtPlayer(player:getPosition() - anky:getPosition());
    else
        drive(0);
    end
    if (false == counterStruck and phaseTimer >= ANKYLOSAURUS.frontImpactTime) then
        counterStruck = true;
        strikeWithHead();
    end
    if (phaseTimer >= ANKYLOSAURUS.frontDuration) then
        local delta = player:getPosition() - anky:getPosition();
        if (math.random() < ANKYLOSAURUS.frontComboChance and math.abs(delta.x) <= ANKYLOSAURUS.swipeReachX and math.abs(delta.y) <= ANKYLOSAURUS.swipeReachY) then
            forceSwipe = true;
            aiLuaComponent:changeState(CounterState);
        else
            aiLuaComponent:changeState(WatchState);
        end
    end
end

FrontAttackState["exit"] = function(gameObject)
    isCountering = false;
    frontCooldown = ANKYLOSAURUS.frontCooldown;
end

---------------------------------------------------------------------------------------------------
-- Chase: runs at the player and steers after him (chaseSpeed). Within chaseAttackX: the ram (FrontAttackState) as soon as its cooldown is
-- over, until then it waits in WatchState. The edge of its platform, a wall, the player too high / low or out of sight for lostTime: WatchState.
-- A hit: onEnemyHit takes over (flinch or counter).

ChaseState = {}

ChaseState["enter"] = function(gameObject)
    phaseTimer = 0;
    lostTimer = 0;
    isWalking = false;
end

ChaseState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        isWalking = false;
        do return end;
    end

    if (frontCooldown <= 0 and true == isPlayerInFront()) then
        aiLuaComponent:changeState(FrontAttackState);
        do return end;
    end

    local delta = player:getPosition() - anky:getPosition();
    if (math.abs(delta.x) <= ANKYLOSAURUS.chaseAttackX or math.abs(delta.y) > ANKYLOSAURUS.chaseMaxY) then
        aiLuaComponent:changeState(WatchState);
        do return end;
    end

    if (true == seesPlayer()) then
        lostTimer = 0;
    else
        lostTimer = lostTimer + dt;
        if (lostTimer >= ANKYLOSAURUS.lostTime) then
            aiLuaComponent:changeState(WatchState);
            do return end;
        end
    end

    local sign = getPlayerSign();
    if (false == hasGroundAhead(sign) or true == hasWallAhead(sign)) then
        aiLuaComponent:changeState(WatchState);
        do return end;
    end

    faceDirection(sign);
    drive(sign * ANKYLOSAURUS.chaseSpeed);
    if (false == isWalking) then
        isWalking = true;
        blendAnimation(AnimationBlender.ANIM_RUN, true, 0.15);
    end
end

ChaseState["exit"] = function(gameObject)
    stopWalking();
end

---------------------------------------------------------------------------------------------------
-- Charge: it attacks by itself. Windup (snort, it lowers its head: chargeWindupTime, the warning), then it runs towards the side the player
-- was on when it started, without steering. Close enough (chargeStrikeX), at the edge, at a wall or after chargeMaxTime: the tail swipe
-- (CounterState with forceSwipe). Passed the player (he jumped over it): it stops and swipes too, he must be out of the tail reach by then.
-- A hit in the windup or the run: onEnemyHit takes over (flinch or counter), the run is over.

ChargeState = {}

ChargeState["enter"] = function(gameObject)
    phaseTimer = 0;
    stopWalking();
    chargeSign = getPlayerSign();
    faceDirection(chargeSign);
    playSound("Roar");
    blendAnimation(AnimationBlender.ANIM_IDLE_3, false, 0.1);
end

ChargeState["execute"] = function(gameObject, dt)
    if (true == isBusy()) then
        do return end;
    end

    phaseTimer = phaseTimer + dt;
    faceDirection(chargeSign);

    if (phaseTimer < ANKYLOSAURUS.chargeWindupTime) then
        drive(0);
        do return end;
    end

    if (false == isWalking) then
        isWalking = true;
        blendAnimation(AnimationBlender.ANIM_RUN, true, 0.15);
    end

    local deltaX = player:getPosition().x - anky:getPosition().x;
    local passed = deltaX * chargeSign < -ANKYLOSAURUS.chargeStrikeX;
    local close = math.abs(deltaX) <= ANKYLOSAURUS.chargeStrikeX;
    local blocked = false == hasGroundAhead(chargeSign) or true == hasWallAhead(chargeSign);
    local tooLong = phaseTimer >= ANKYLOSAURUS.chargeWindupTime + ANKYLOSAURUS.chargeMaxTime;
    if (true == close or true == passed or true == blocked or true == tooLong) then
        stopWalking();
        forceSwipe = true;
        aiLuaComponent:changeState(CounterState);
        do return end;
    end

    drive(chargeSign * ANKYLOSAURUS.chargeSpeed);
end

ChargeState["exit"] = function(gameObject)
    stopWalking();
    chargeCooldown = ANKYLOSAURUS.chargeCooldown;
end

---------------------------------------------------------------------------------------------------
-- Counter: the tail blow after 1 or 2 hits. Attack_2 (swipe) or Attack_3 (spin) at random. The blow lands once at its impact time, the
-- state ends after its duration.

CounterState = {}

CounterState["enter"] = function(gameObject)
    isCountering = true;
    phaseTimer = 0;
    counterStruck = false;
    stopWalking();
    faceDirection(getPlayerSign());
    -- The end of a charge is always the swipe (fast, the spin would be unfair after a run).
    if (false == forceSwipe and math.random() < ANKYLOSAURUS.spinChance) then
        counterKind = "spin";
        blendAnimation(AnimationBlender.ANIM_ATTACK_3, false, 0.1);
    else
        counterKind = "swipe";
        blendAnimation(AnimationBlender.ANIM_ATTACK_2, false, 0.1);
        -- The tail came far too late. The clip plays faster, swipeImpactTime / swipeDuration are already in real seconds.
        if (nil ~= animationBlender) then
            animationBlender:setAnimationSpeed(ANKYLOSAURUS.swipeClipSpeed);
        end
    end
    playSound("Tail");
end

CounterState["execute"] = function(gameObject, dt)
    if (true == isDead) then
        do return end;
    end

    drive(0);
    phaseTimer = phaseTimer + dt;
    if ("spin" == counterKind) then
        if (false == counterStruck and phaseTimer >= ANKYLOSAURUS.spinImpactTime) then
            counterStruck = true;
            strikeWithTail(ANKYLOSAURUS.spinReachX, ANKYLOSAURUS.spinReachY, ANKYLOSAURUS.spinStrengthFactor,
                ANKYLOSAURUS.spinKnockbackHorizontal, ANKYLOSAURUS.spinKnockbackUp);
        end
        if (phaseTimer >= ANKYLOSAURUS.spinDuration) then
            aiLuaComponent:changeState(WatchState);
        end
    else
        if (false == counterStruck and phaseTimer >= ANKYLOSAURUS.swipeImpactTime) then
            counterStruck = true;
            strikeWithTail(ANKYLOSAURUS.swipeReachX, ANKYLOSAURUS.swipeReachY, ANKYLOSAURUS.swipeStrengthFactor,
                ANKYLOSAURUS.swipeKnockbackHorizontal, ANKYLOSAURUS.swipeKnockbackUp);
        end
        if (phaseTimer >= ANKYLOSAURUS.swipeDuration) then
            aiLuaComponent:changeState(WatchState);
        end
    end
end

CounterState["exit"] = function(gameObject)
    isCountering = false;
    if (nil ~= animationBlender) then
        animationBlender:setAnimationSpeed(1.0);
    end
    forceSwipe = false;
    resetCounter();
    hasRoared = true;
    -- After the tail it stands open: now the player can hit it.
    if (false == isDead and nil ~= anky) then
        setOpen(true);
        blendAnimation(AnimationBlender.ANIM_IDLE_2, true);
    end
end

---------------------------------------------------------------------------------------------------
-- Dead: onEnemyDead did everything.

DeadState = {}
