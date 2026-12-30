module("CrocodileWater", package.seeall);
-- Scene: Level13 (Pool_0)

require("init");

---------------------------------------------------------------------------------------------------
-- The red crocodile in the water (TagName CrocodileRed, datablock CrocodileRed). It lurks: only its eyes are above the surface
-- and it follows the player along the pool. Then it shoots up out of the water and kicks, stays up for a moment (the window to
-- hit it) and sinks again. All values in CROC_WATER (init.lua), the pool of each scene in CROC_WATER.pools.
--
--   lurk     eyes at the surface (eyeHeight above its feet), swims to the x of the player (inside the pool), shielded:
--            a blow on the eyes only splashes (ENEMY_SHIELDED).
--   warn     the player is within lungeReachX: it sinks a bit (sinkDepth) for warnTime, the "Telegraph" sound.
--   lunge    up until its feet are riseHeight below the surface, kicks (EnemyNearPlayerEvent, the normal attack of the
--            profile), open to blows for upTime.
--   sink     back down to the lurk height, then at least lungeCooldown until the next lunge.
--
-- It has no gravity (its body is held at its height by its velocity), the ragdoll falls when it dies.
---------------------------------------------------------------------------------------------------

local croc = {};

CrocodileWater = {}

local function showEnergyBar(value)
    croc.energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    croc.energyBar:setActivated(canSeeEnemyEnergy());
    croc.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function setShielded(shielded)
    ENEMY_SHIELDED = ENEMY_SHIELDED or {};
    if (true == shielded) then
        ENEMY_SHIELDED[croc.id] = true;
    else
        ENEMY_SHIELDED[croc.id] = nil;
    end
end

local function playOptionalSound(name)
    local sound = croc.gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

local function blend(animationId, loop)
    if (croc.currentClip == animationId) then
        do return end;
    end
    croc.currentClip = animationId;
    croc.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, 0.15, loop);
end

-- The pool of this scene: surface height and x range. Without an entry: its start height + eyeHeight, start x +- 4.
local function readPool()
    local start = croc.gameObject:getPosition();
    local pool = CROC_WATER.pools[Core:getSceneName() or ""];
    if (nil == pool) then
        croc.surfaceY = start.y + CROC_WATER.eyeHeight;
        croc.minX = start.x - 4.0;
        croc.maxX = start.x + 4.0;
    else
        croc.surfaceY = pool.surfaceY;
        croc.minX = pool.minX;
        croc.maxX = pool.maxX;
    end
end

-- Velocity to its target: x towards targetX (at most speedX), y towards targetY (at most speedY).
local function drive(targetX, speedX, targetY, speedY)
    local position = croc.physics:getPosition();
    local velocityX = math.max(-speedX, math.min(speedX, (targetX - position.x) * 4.0));
    local velocityY = math.max(-speedY, math.min(speedY, (targetY - position.y) * 6.0));
    croc.physics:applyRequiredForceForVelocity(Vector3(velocityX, velocityY, 0));
end

local function getYaw(sign)
    local defaultDirection = croc.gameObject:getDefaultDirection();
    return math.atan2(sign, 0) - math.atan2(defaultDirection.x, defaultDirection.z);
end

local function facePlayer()
    local sign = 1;
    if (croc.player:getPosition().x < croc.physics:getPosition().x) then
        sign = -1;
    end
    croc.physics:applyOmegaForceRotateTo(Quaternion(Radian(getYaw(sign)), Vector3(0, 1, 0)), Vector3(0, 1, 0), CROC_WATER.turnStrength);
end

local function clampX(x)
    return math.max(croc.minX, math.min(croc.maxX, x));
end

local function vecText(v)
    return string.format("%.2f %.2f %.2f", v.x, v.y, v.z);
end

local function enterPhase(phase, time)
    log("[CrocodileWater] phase " .. tostring(croc.phase) .. " -> " .. phase);
    croc.phase = phase;
    croc.timer = time or 0;
end

local function lurkY()
    return croc.surfaceY - CROC_WATER.eyeHeight;
end

local function startLurk()
    enterPhase("lurk");
    setShielded(true);
    blend(AnimationBlender.ANIM_IDLE_1, true);
end

-- The player near enough above or in the water for a lunge.
local function isPlayerInReach()
    local playerPosition = croc.player:getPosition();
    local position = croc.physics:getPosition();
    return math.abs(playerPosition.x - position.x) <= CROC_WATER.lungeReachX and playerPosition.y <= croc.surfaceY + CROC_WATER.lungeMaxHeight
        and playerPosition.y >= croc.surfaceY - CROC_WATER.lungeMaxDepth;
end

local function sendNearPlayer()
    local delta = croc.player:getPosition() - croc.physics:getPosition();
    if (math.abs(delta.x) <= croc.profile.attackReach and math.abs(delta.y) <= CROC_WATER.attackReachVertical) then
        local eventData = {};
        eventData["enemyId"] = croc.id;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyNearPlayerEvent, eventData);
    end
end

local function updateWater(dt)
    croc.timer = croc.timer - dt;
    if (croc.cooldown > 0) then
        croc.cooldown = croc.cooldown - dt;
    end
    local position = croc.physics:getPosition();
    local playerX = croc.player:getPosition().x;

    if ("lurk" == croc.phase) then
        local targetX = clampX(playerX);
        local moving = math.abs(targetX - position.x) > 0.2;
        drive(targetX, CROC_WATER.lurkSpeed, lurkY(), CROC_WATER.sinkSpeed);
        facePlayer();
        if (true == moving) then
            blend(AnimationBlender.ANIM_WALK_NORTH, true);
        else
            blend(AnimationBlender.ANIM_IDLE_1, true);
        end
        if (croc.cooldown <= 0 and true == isPlayerInReach()) then
            enterPhase("warn", CROC_WATER.warnTime);
            playEnemyTelegraphSound(croc.gameObject);
        end
    elseif ("warn" == croc.phase) then
        drive(position.x, CROC_WATER.lurkSpeed, lurkY() - CROC_WATER.sinkDepth, CROC_WATER.sinkSpeed);
        facePlayer();
        if (croc.timer <= 0) then
            enterPhase("lunge", CROC_WATER.upTime);
            setShielded(false);
            playOptionalSound("Splash");
            blend(AnimationBlender.ANIM_JUMP_START, false);
        end
    elseif ("lunge" == croc.phase) then
        drive(clampX(playerX), CROC_WATER.lungeSpeedX, croc.surfaceY - CROC_WATER.riseHeight, CROC_WATER.riseSpeed);
        facePlayer();
        sendNearPlayer();
        if (croc.timer <= 0) then
            enterPhase("sink");
            blend(AnimationBlender.ANIM_FALL, true);
        end
    else
        drive(position.x, CROC_WATER.lurkSpeed, lurkY(), CROC_WATER.sinkSpeed);
        if (math.abs(position.y - lurkY()) < 0.1) then
            croc.cooldown = CROC_WATER.lungeCooldown;
            startLurk();
        end
    end
end

CrocodileWater["connect"] = function(gameObject)
    croc = {};
    croc.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    croc.id = croc.gameObject:getId();
    croc.profile = getEnemyProfile(croc.gameObject:getTagName());
    croc.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    croc.physics = croc.gameObject:getPhysicsRagDollComponentV2();
    croc.physics:setGravity(Vector3(0, 0, 0));
    croc.isDead = false;
    croc.damageTimer = 0;
    croc.cooldown = CROC_WATER.firstLungeDelay;
    croc.currentClip = nil;

    croc.energyBar = croc.gameObject:getValueBarComponent();
    setupEnemyEnergyBar(croc.energyBar, croc.profile);
    croc.energyBarTimer = 0;

    croc.animationBlender = croc.gameObject:getAnimationComponentV2():getAnimationBlender();
    croc.animationBlender:registerAnimation(AnimationBlender.ANIM_IDLE_1, "Crocodile_Idle");
    croc.animationBlender:registerAnimation(AnimationBlender.ANIM_WALK_NORTH, "Crocodile_Walk_In_Place");
    croc.animationBlender:registerAnimation(AnimationBlender.ANIM_JUMP_START, "Crocodile_Jump_Up");
    croc.animationBlender:registerAnimation(AnimationBlender.ANIM_FALL, "Crocodile_Fall");
    croc.animationBlender:registerAnimation(AnimationBlender.ANIM_ATTACK_1, "Crocodile_Kick");
    croc.animationBlender:registerAnimation(AnimationBlender.ANIM_TAKE_DAMAGE, "Crocodile_Damage");

    readPool();
    startLurk();
    croc.diagTimer = 0;
    log("[CrocodileWater] connect: surfaceY " .. tostring(croc.surfaceY) .. " x " .. tostring(croc.minX) .. ".." .. tostring(croc.maxX)
        .. " physics " .. vecText(croc.physics:getPosition()) .. " node " .. vecText(croc.gameObject:getPosition()) .. " player found " .. tostring(nil ~= croc.player));

    croc.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, CrocodileWater["onEnemyHit"]);
    croc.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, CrocodileWater["onEnemyDead"]);
end

CrocodileWater["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(croc.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(croc.enemyDeadListenerId);
    if (nil ~= croc.id and nil ~= ENEMY_SHIELDED) then
        ENEMY_SHIELDED[croc.id] = nil;
    end
    croc = {};
end

CrocodileWater["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= croc.id or true == croc.isDead) then
        do return end;
    end
    -- A blow on the eyes: a splash, no damage.
    if (true == eventData["blocked"]) then
        playOptionalSound("Splash");
        do return end;
    end
    croc.damageTimer = startEnemyDamageAnimation(croc.animationBlender, croc.profile, croc.gameObject);
    croc.currentClip = nil;
    showEnergyBar(eventData["remainingEnergy"]);
    -- Hit while it is up: it dives at once.
    if ("lunge" == croc.phase) then
        enterPhase("sink");
    end
end

CrocodileWater["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= croc.id or true == croc.isDead) then
        do return end;
    end
    croc.isDead = true;
    setShielded(false);
    if (croc.energyBarTimer > 0) then
        showEnergyBar(0);
    end
    local sound = croc.gameObject:getSimpleSoundComponentFromName("Death");
    if (nil ~= sound) then
        sound:setActivated(true);
    end
    local directionX = 1;
    if (eventData["hitDirection"].x < 0) then
        directionX = -1;
    end
    croc.physics:setGravity(Vector3(0, -29.9, 0));
    croc.physics:setState("Ragdolling");
    local knockbackFactor = getKnockbackFactor(eventData);
    croc.physics:applyRequiredForceForJumpVelocity(Vector3(directionX * croc.profile.deathKnockbackHorizontal * knockbackFactor, croc.profile.deathKnockbackUp * knockbackFactor, 0));
    AppStateManager:getGameObjectController():deleteDelayedGameObject(croc.id, croc.profile.deathDeleteDelay);
end

CrocodileWater["update"] = function(dt)
    if (nil == croc.gameObject or true == croc.isDead) then
        do return end;
    end
    croc.diagTimer = croc.diagTimer - dt;
    if (croc.diagTimer <= 0) then
        croc.diagTimer = 1.0;
        log("[CrocodileWater] update: phase " .. tostring(croc.phase) .. " cooldown " .. string.format("%.2f", croc.cooldown) .. " damageTimer " .. tostring(croc.damageTimer)
            .. " physics " .. vecText(croc.physics:getPosition()) .. " node " .. vecText(croc.gameObject:getPosition()) .. " player " .. vecText(croc.player:getPosition())
            .. " inReach " .. tostring(isPlayerInReach()) .. " clip " .. tostring(croc.currentClip) .. " clipActive " .. tostring(croc.animationBlender:isAnimationActive(croc.currentClip or AnimationBlender.ANIM_IDLE_1)));
    end
    if (croc.energyBarTimer > 0) then
        croc.energyBarTimer = croc.energyBarTimer - dt;
        if (croc.energyBarTimer <= 0) then
            croc.energyBar:setActivated(false);
        end
    end
    if (croc.damageTimer > 0) then
        croc.damageTimer = croc.damageTimer - dt;
        local position = croc.physics:getPosition();
        drive(position.x, 0, position.y, CROC_WATER.sinkSpeed);
        if (croc.damageTimer <= 0) then
            croc.currentClip = nil;
            blend(AnimationBlender.ANIM_IDLE_1, true);
        end
        do return end;
    end
    updateWater(dt);
end
