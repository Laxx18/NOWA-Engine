module("PlayerWeapons", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- The weapons of the player (club, sword, later more), see WEAPONS in init.lua
--
-- What is in the hand: getEquippedWeaponName (init.lua, part of the save game). All weapon game objects hang at the right hand, only the one
-- in the hand is visible. The damage of a blow is done by WeaponStick.lua for every weapon (it reads getEquippedWeaponName itself).
-- This module does what goes beyond a blow:
--   equip:   'Use' with the item of a weapon, or bought in the shop. 'Use' with the item of the weapon in the hand puts it away (club).
--   deflect: while the damage window of a swing is open, projectiles in front of him fly back (deflect of the weapon).
--   spin:    hold the action key until he sparkles, let go: SpinState of PrehistoricLax.lua (startSpin / updateSpin / endSpin).
--            Costs energy, nothing hits him meanwhile (canPlayerBeHit only in the walking state).
--
-- Attention: this module cannot see the file scope locals of PrehistoricLax.lua. They are handed over in setup().
---------------------------------------------------------------------------------------------------

-- Handed over by setup().
local player = nil;
local playerController = nil;
local inputDeviceComponent = nil;
-- function(): +1 when the player faces right, -1 when he faces left.
local getFacingSign = nil;
-- function(): true while the damage window of a swing is open.
local isAttackHitActive = nil;
-- function(): true while something is in the hand of the player (crate, bomb): no charging then, the action key throws.
local isCarrying = nil;
local getEnergy = nil;
local setEnergy = nil;
-- function(text): the player says something.
local say = nil;
-- function(enemyId): true if the enemy is dead already.
local isEnemyDead = nil;
-- ProjectileHits of PrehistoricLax.lua: tagNames, templateIds, hitIds. A deflected projectile goes into hitIds, it does not hurt any more.
local projectileHits = nil;
-- function(): playerController:requestState("SpinState").
local requestSpin = nil;
-- function(speed): the punch overlay (the arm goes out) at this speed.
local playSpinAnimation = nil;

local state =
{
    -- name -> game object
    objects = {},
    -- The action key was up in the walking state since the last spin / scene start, only then a hold counts (not a B that closed the shop).
    keyArmed = false,
    chargeTime = 0,
    charged = false,
    -- The weapon config of the running spin, its time and the enemies it hit (id -> true).
    spin = nil,
    spinTime = 0,
    spinHits = {}
};

local function weaponLog(text)
    log("[PlayerWeapons] " .. text);
end

-- A weapon with requiresAny is only in the hand while one of its items is in the inventory (an old save game, a test start).
local function isAllowed(name)
    local config = WEAPONS.list[name];
    if (nil == config) then
        return false;
    end
    if (nil == config.requiresAny) then
        return true;
    end
    for i = 1, #config.requiresAny do
        if (getRememberedInventoryQuantity(config.requiresAny[i]) > 0) then
            return true;
        end
    end
    return false;
end

function getEquipped()
    local name = getEquippedWeaponName();
    if (false == isAllowed(name) or nil == state.objects[name]) then
        return WEAPONS.defaultName;
    end
    return name;
end

local function getEquippedConfig()
    return WEAPONS.list[getEquipped()];
end

-- Only the weapon in the hand is visible. Once per change (and in setup), never per frame.
local function showEquipped()
    local equipped = getEquipped();
    for name, weaponObject in pairs(state.objects) do
        weaponObject:setVisible(name == equipped);
    end
end

local function resetCharge()
    state.chargeTime = 0;
    state.charged = false;
end

-- Called in connect of the player script (through initWeapons there).
function setup(context)
    player = context.player;
    playerController = context.playerController;
    inputDeviceComponent = context.inputDevice;
    getFacingSign = context.getFacingSign;
    isAttackHitActive = context.isAttackHitActive;
    isCarrying = context.isCarrying;
    getEnergy = context.getEnergy;
    setEnergy = context.setEnergy;
    say = context.say;
    isEnemyDead = context.isEnemyDead;
    projectileHits = context.projectileHits;
    requestSpin = context.requestSpin;
    playSpinAnimation = context.playSpinAnimation;

    state.objects = {};
    local controller = AppStateManager:getGameObjectController();
    for name, config in pairs(WEAPONS.list) do
        local weaponObject = controller:getGameObjectFromName(config.objectName);
        if (nil ~= weaponObject) then
            state.objects[name] = weaponObject;
        else
            weaponLog("No game object '" .. config.objectName .. "' for the weapon '" .. name .. "' in global.scene.");
        end
    end

    state.keyArmed = false;
    resetCharge();
    state.spin = nil;
    state.spinTime = 0;
    state.spinHits = {};

    -- The saved weapon is not allowed any more (no sword in the inventory): the club, also in the save game.
    if (getEquipped() ~= getEquippedWeaponName()) then
        setEquippedWeaponName(getEquipped());
    end
    showEquipped();
    weaponLog("In the hand: " .. getEquipped());
end

-- 'Use' with the item of a weapon (CLICK2POINT_USE_ON_SELF, weapon = ...), or bought in the shop (silent: Emma is talking).
-- The weapon in the hand once more: put away, the club comes back.
function equip(name, silent)
    if (nil == WEAPONS.list[name]) then
        do return end;
    end

    if (name == getEquipped()) then
        if (name == WEAPONS.defaultName) then
            if (true ~= silent) then
                say(randomLine(WEAPONS.alreadyLines));
            end
            do return end;
        end
        name = WEAPONS.defaultName;
    end

    if (false == isAllowed(name) or nil == state.objects[name]) then
        weaponLog("Can not take '" .. name .. "' into the hand.");
        do return end;
    end

    setEquippedWeaponName(name);
    showEquipped();
    resetCharge();
    if (true ~= silent and nil ~= WEAPONS.list[name].equipLines) then
        say(randomLine(WEAPONS.list[name].equipLines));
    end
    weaponLog("In the hand: " .. name);
end

-- The hit sound of the weapon in the hand, for a deflected projectile.
local function playClang()
    local weaponObject = state.objects[getEquipped()];
    if (nil == weaponObject) then
        do return end;
    end
    local sound = weaponObject:getSimpleSoundComponentFromName("Hit");
    if (nil ~= sound) then
        sound:setActivated(false);
        sound:setActivated(true);
    end
end

-- Sends the flying projectiles near him back. allAround (the spin): within 'radius' on both sides, else only in front of him within
-- deflect.reach. A projectile lying still or held by its thrower (slower than 1 m/s) is left alone.
local function deflectProjectiles(deflect, allAround, radius)
    if (nil == projectileHits or nil == projectileHits.tagNames) then
        do return end;
    end

    local controller = AppStateManager:getGameObjectController();
    local playerPosition = player:getPosition();
    local facing = getFacingSign();

    for i = 1, #projectileHits.tagNames do
        local projectiles = controller:getGameObjectsFromTagName(projectileHits.tagNames[i]);
        if (nil ~= projectiles) then
            for key, projectile in pairs(projectiles) do
                local projectileObject = controller:castGameObject(projectile);
                local projectileId = tostring(projectileObject:getId());
                local isTemplate = nil ~= projectileHits.templateIds and nil ~= projectileHits.templateIds[projectileId];
                local physics = projectileObject:getPhysicsActiveComponent();

                if (false == isTemplate and nil == projectileHits.hitIds[projectileId] and nil ~= physics) then
                    local velocity = physics:getVelocity();
                    local position = projectileObject:getPosition();
                    local dx = position.x - playerPosition.x;
                    local dy = position.y - playerPosition.y;
                    local dz = math.abs(position.z - playerPosition.z);

                    local inZone = false;
                    if (true == allAround) then
                        inZone = math.abs(dx) <= radius;
                    else
                        inZone = dx * facing >= -0.3 and dx * facing <= deflect.reach;
                    end
                    inZone = inZone and dy >= -0.3 and dy <= deflect.height and dz <= 1.5;

                    if (true == inZone and velocity:length() > 1.0) then
                        local directionX = facing;
                        if (true == allAround) then
                            directionX = 1;
                            if (dx < 0) then
                                directionX = -1;
                            end
                        end
                        -- Up only for what falls (egg, rock). A spear flies without gravity, it would rise forever.
                        local up = 0;
                        if (physics:getGravity().y < -0.1) then
                            up = deflect.up;
                        end
                        -- It came towards him: turned around once, so a spear flies tip first.
                        if (velocity.x * directionX < 0) then
                            physics:setOrientation(Quaternion(Degree(180), Vector3(0, 1, 0)) * projectileObject:getOrientation());
                        end
                        physics:setVelocity(Vector3(directionX * deflect.speed, up, 0));
                        projectileHits.hitIds[projectileId] = true;
                        playClang();
                        weaponLog("Deflected " .. projectileObject:getName());
                    end
                end
            end
        end
    end
end

-- Hold the action key, let go: the spin. Energy check here, the spin itself in the SpinState.
local function trySpin(config)
    local cost = config.spin.energyCost or 0;
    if (getEnergy() <= cost) then
        say(randomLine(WEAPONS.tiredLines));
        do return end;
    end
    setEnergy(getEnergy() - cost);
    state.spin = config;
    requestSpin();
end

local function updateCharge(config, dt)
    if (nil == config.spin or true == isCarrying()) then
        resetCharge();
        state.keyArmed = false == inputDeviceComponent:isActionDown(NOWA_A_ACTION);
        do return end;
    end

    if (true == inputDeviceComponent:isActionDown(NOWA_A_ACTION)) then
        if (false == state.keyArmed) then
            do return end;
        end
        state.chargeTime = state.chargeTime + dt;
        if (false == state.charged and state.chargeTime >= config.spin.chargeTime) then
            state.charged = true;
            -- Magic sound and glitter around him: charged.
            playPlayerMagic(true);
        end
        do return end;
    end

    -- Let go.
    state.keyArmed = true;
    if (true == state.charged) then
        resetCharge();
        trySpin(config);
        do return end;
    end
    resetCharge();
end

-- Called every frame in update.
function update(dt)
    if (nil == player or nil == playerController) then
        do return end;
    end

    if (false == playerController:isInState("WalkingStateJumpNRun")) then
        resetCharge();
        state.keyArmed = false;
        do return end;
    end

    local config = getEquippedConfig();
    if (nil == config) then
        do return end;
    end

    if (nil ~= config.deflect and true == isAttackHitActive()) then
        deflectProjectiles(config.deflect, false, 0);
    end

    updateCharge(config, dt);
end

-- SpinState enter: the body turns on the spot (latched omega, set once), the arm goes out.
function startSpin()
    if (nil == state.spin) then
        state.spin = getEquippedConfig();
    end
    state.spinTime = 0;
    state.spinHits = {};
    local spin = state.spin.spin;
    if (nil == spin) then
        do return end;
    end
    local omega = (spin.turns * 2 * math.pi) / spin.duration;
    playerController:getPhysicsComponent():applyOmegaForce(Vector3(0, omega, 0));
    playSpinAnimation(spin.overlaySpeed);
    weaponLog("Spin");
end

-- SpinState execute. true when the spin is over.
function updateSpin(dt)
    if (nil == state.spin or nil == state.spin.spin) then
        return true;
    end
    local config = state.spin;
    local spin = config.spin;
    state.spinTime = state.spinTime + dt;

    -- Every enemy within the radius, once per spin. The damage is done by WeaponStick.lua (onThrownObjectHit), with the factors of the
    -- weapon and the spin.
    local controller = AppStateManager:getGameObjectController();
    local center = player:getPosition() + player:getCenterOffset();
    local enemies = controller:getGameObjectsFromCategory("Enemy");
    -- Attention: the table from C++ starts at index 0, pairs() does not care.
    for key, object in pairs(enemies) do
        local enemy = controller:castGameObject(object);
        local enemyId = enemy:getId();
        if (true ~= state.spinHits[enemyId] and true ~= isEnemyDead(enemyId)) then
            local enemyCenter = enemy:getPosition() + enemy:getCenterOffset();
            local dx = enemyCenter.x - center.x;
            local dy = enemyCenter.y - center.y;
            if (math.sqrt(dx * dx + dy * dy) <= spin.radius) then
                state.spinHits[enemyId] = true;
                local directionX = 1;
                if (dx < 0) then
                    directionX = -1;
                end
                local eventData = {};
                eventData["enemyId"] = enemyId;
                eventData["hitDirection"] = Vector3(directionX, 0, 0);
                eventData["hitPosition"] = enemyCenter;
                eventData["damageFactor"] = (config.damageFactor or 1.0) * spin.damageFactor;
                eventData["knockbackFactor"] = (config.knockbackFactor or 1.0) * spin.knockbackFactor;
                AppStateManager:getScriptEventManager():queueEvent(EventType.ThrownObjectHitEvent, eventData);
            end
        end
    end

    if (nil ~= config.deflect) then
        deflectProjectiles(config.deflect, true, spin.radius);
    end

    return state.spinTime >= spin.duration;
end

-- SpinState exit (the omega is set back to 0 there).
function endSpin()
    state.spin = nil;
    state.spinTime = 0;
    state.spinHits = {};
    state.keyArmed = false;
    resetCharge();
end

-- Called in disconnect: the weapons as in global.scene again (club visible, the others hidden), the editor must not keep the sword.
function reset()
    endSpin();
    for name, weaponObject in pairs(state.objects) do
        weaponObject:setVisible(name == WEAPONS.defaultName);
    end
    state.objects = {};
    player = nil;
    playerController = nil;
end
