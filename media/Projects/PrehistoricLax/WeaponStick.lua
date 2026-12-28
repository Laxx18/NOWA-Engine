module("WeaponStick", package.seeall);

require("init");

local stick = nil;
-- Only for the global player data (attributes).
local mainGameObject = nil;
local hitParticle = nil;
local hitSound = nil;
-- A blow on a crumble wall (PhysicsCrumbleComponent) sounds like stone instead of the normal hit.
local crumbleSound = nil;
local playerAttackListenerId = nil;
local enemyDeadListenerId = nil;
local enemyHitListenerId = nil;
local enemyVulnerableListenerId = nil;
local thrownObjectHitListenerId = nil;

-- All weapons of the player (WEAPONS in init.lua): name -> { gameObject, config, hitParticle, hitSound, crumbleSound }.
-- This script runs only on the club (WeaponStick), but it does the damage for every weapon: another weapon game object only forwards its
-- kinematic contact with its name (WeaponSword.lua -> onWeaponKinematicContact). 'stick' and hitParticle / hitSound / crumbleSound are
-- always those of the weapon in the hand (useEquippedWeapon). A weapon that is not in the hand still hangs at the hand (hidden), its contacts
-- are ignored.
local weapons = {};
local equippedName = nil;
-- The name of the weapon this script runs on (the club).
local ownWeaponName = nil;

-- Set by the PlayerAttackEvent the player's attack sends. Without it the cudgel would cost an enemy
-- energy just by brushing past him while walking.
local isPlayerAttacking = false;
local currentAttackId = 0;

-- Which way the player swings, +1 = right, -1 = left. The direction of the blow is the knockback
-- direction of a killing hit ("enemy minus stick position" pointed back at the player about half of
-- the time, because the stick is usually already inside the enemy at the moment of the contact).
local attackDirectionX = 1;
-- "up", "down" or "front" (DIRECTIONAL_SWING in init.lua). Only the down swing hits an enemy below the player, see ENEMY_BELOW_HEIGHT.
local swingDirection = "front";

-- Sent along with the PlayerAttackEvent: 1 for the punch, more for the heavy blow of the black belt (see init.lua).
local damageFactor = 1.0;
local knockbackFactor = 1.0;

-- Which enemies were already hit with the CURRENT swing, keyed by game object id. The kinematic
-- contact fires once per physics frame for as long as the bodies overlap.
local alreadyHitThisSwing = {};

-- Runtime energy of every enemy hit so far, keyed by game object id. EnemyProfiles in init.lua is
-- static; an enemy starts with its profile energy on the first hit.
-- The energy is kept in step through events, so another weapon script (a sword later on) continues with what this one left:
-- EnemyDeadEvent sets it to 0 (also for a kill by a stone), EnemyHitEvent carries the energy that is left (onEnemyHit).
local enemyEnergies = {};

-- Enemies that have made themselves defenceless on purpose (EnemyVulnerableEvent), keyed by game object id. Their
-- front armor is off meanwhile (the mammoth while it stands dizzy after ramming the wall).
local vulnerableEnemies = {};

-- Thickness of the cudgel's hit box across the stick, in meters. The hand sits in front of or behind the body
-- depending on the facing (z offset), and the thin convex hull of the stick passed enemy capsules (radius 0.3) by.
-- With a box this thick it hits whatever z the hand has.
-- 1.2 hit enemies the cudgel visibly missed by 20 cm (the box is that thick in the swing direction as well). 0.7 still
-- covers the hand offset in z against a capsule of radius 0.3.
local HIT_BOX_THICKNESS = 0.7;

-- Lax jumped onto a crocodile, ducked and beat it from up there, the cudgel never touched it (the hit box reached down).
-- No blow on an enemy the player stands on, or that is right below him: his feet at least ENEMY_BELOW_HEIGHT above its origin (its feet)
-- and at most ENEMY_BELOW_REACH_X away in x.
local ENEMY_BELOW_HEIGHT = 0.9;
local ENEMY_BELOW_REACH_X = 0.8;

-- Crumble walls: every game object with a PhysicsCrumbleComponent (e.g. the hidden passages top left in Level14), whatever its category
-- (a block keeps its category, e.g. Platform). Every blow costs energy (the heavy blow more, its damage factor), at 0 the wall breaks into
-- pieces. Energy and pieces are set on the component.
-- How far (meters) from the cudgel a crumble wall is still hit, when the damage window of a swing opens. A static wall does not always
-- report the kinematic contact of the cudgel, so the swing checks the distance itself (onKinematicContact counts as well).
local CRUMBLE_REACH = 1.0;

WeaponStick = {};

-- Line of sight of a blow: the cudgel's hit box is 1.2 m thick, so it reached enemies behind a closed door or a thin wall. Before an enemy takes
-- damage, rays go from the player to the enemy. Only the categories below block them; enemies do not, so several enemies standing together are
-- all hit, and the ground the cudgel touches plays no role (the rays run at chest and head height). One free ray is enough.
-- Items block only when they are a door with a key lock (TagName in CLICK2POINT_LOCKS); a coin in between is skipped.
local SIGHT_BLOCKING_CATEGORIES = "Platform+Default+Door+BossAreaDoor+Item+Mechanics+Object+Slider+PuzzleSlider+Conveyor";
-- Heights of the rays above the player's feet (his origin), in meters.
local SIGHT_RAY_HEIGHTS = { 1.0, 1.3 };
-- How many skipped items (coins) one ray steps over at most.
local SIGHT_MAX_SKIPS = 4;
-- Stands the enemy more than this higher than the player, the rays are cast again at the enemy's height (see isEnemyInSight).
local SIGHT_RAISE_MIN = 0.3;
-- Enemies whose blow was blocked by something in between during the CURRENT swing, keyed by game object id. The kinematic contact fires every
-- physics frame while the bodies overlap, the rays are cast only once per swing and enemy.
local blockedThisSwing = {};

-- The hit body of the cudgel: CollisionType Box in global.scene, the length of the stick along its longest axis and
-- HIT_BOX_THICKNESS across it. A Box is centered on its offset position, so it is moved to the center of the mesh
-- (the origin of the cudgel mesh is not its middle). Computed from the mesh, so another weapon mesh fits too.
local function setupHitBox(weaponObject)
    local kinematicComponent = weaponObject:getPhysicsActiveKinematicComponent();
    if (nil == kinematicComponent) then
        do return end;
    end

    local size = weaponObject:getSize();
    local sizeX = HIT_BOX_THICKNESS;
    local sizeY = HIT_BOX_THICKNESS;
    local sizeZ = HIT_BOX_THICKNESS;
    if (size.x >= size.y and size.x >= size.z) then
        sizeX = size.x;
    elseif (size.y >= size.z) then
        sizeY = size.y;
    else
        sizeZ = size.z;
    end

    kinematicComponent:setCollisionPosition(weaponObject:getCenterOffset());
    kinematicComponent:setCollisionSize(Vector3(sizeX, sizeY, sizeZ));
end

-- The strong cudgel (STRONG_CUDGEL in init.lua, the reward of Level35): the stick becomes STRONG_CUDGEL.scale times bigger, so Lax reaches
-- a little further. Done once (connect, and the first swing after the pickup), never per frame: setScale re-creates the collision.
-- Afterwards the hit box is computed again from the bigger mesh.
-- Only the weapon with strongCudgel in WEAPONS (the club), not the sword.
local strongScaleApplied = false;
local function applyStrongCudgelScale()
    if (true == strongScaleApplied or nil == STRONG_CUDGEL or false == isWorldFlagSet(ABILITY_STRONG_CUDGEL)) then
        do return end;
    end
    local club = nil;
    for name, weapon in pairs(weapons) do
        if (true == weapon.config.strongCudgel) then
            club = weapon.gameObject;
        end
    end
    if (nil == club) then
        do return end;
    end
    strongScaleApplied = true;
    local scale = Vector3(STRONG_CUDGEL.scale, STRONG_CUDGEL.scale, STRONG_CUDGEL.scale);
    local kinematicComponent = club:getPhysicsActiveKinematicComponent();
    if (nil ~= kinematicComponent) then
        kinematicComponent:setScale(scale);
    else
        club:getSceneNode():setScale(scale);
    end
    setupHitBox(club);
    log("[PrehistoricLax Weapon] Strong cudgel: stick scaled by " .. toString(STRONG_CUDGEL.scale));
end

-- Whether a single ray at 'height' from the player towards the enemy is free of blocking bodies (see SIGHT_BLOCKING_CATEGORIES).
local function isSightRayFree(playerPhysics, direction, distance, height)
    local from = 0.0;
    for skip = 0, SIGHT_MAX_SKIPS do
        if (from >= distance) then
            return true;
        end
        local contactData = playerPhysics:getContactToDirection2(30 + skip, direction, Vector3(0, height, 0), from, distance, false, SIGHT_BLOCKING_CATEGORIES);
        local hitGameObject = contactData:getHitGameObject();
        if (nil == hitGameObject) then
            -- Attention: a hit without game object (level geometry without one) still reports a height below 500.
            if (contactData:getHeight() < 500.0) then
                return false;
            end
            return true;
        end
        if (hitGameObject:getCategory() ~= "Item" or nil ~= CLICK2POINT_LOCKS[hitGameObject:getTagName()]) then
            return false;
        end
        -- A coin or a pickup: the ray goes on behind it. getHeight is the hit fraction of the ray times 500.
        from = from + (contactData:getHeight() / 500.0) * (distance - from) + 0.05;
    end
    return false;
end

-- Whether the enemy is below the player (he stands on it or right above it), see ENEMY_BELOW_HEIGHT.
local function isEnemyBelowPlayer(enemyGameObject)
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return false;
    end
    local controller = player:getPlayerControllerJumpNRunComponent();
    if (nil ~= controller) then
        local below = controller:getHitGameObjectBelow();
        if (nil ~= below and below:getId() == enemyGameObject:getId()) then
            return true;
        end
    end
    local delta = player:getPosition() - enemyGameObject:getPosition();
    return delta.y >= ENEMY_BELOW_HEIGHT and math.abs(delta.x) <= ENEMY_BELOW_REACH_X;
end

-- Whether the player can reach the enemy with a blow, i.e. no door or wall between them.
local function isEnemyInSight(enemyGameObject)
    local player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return true;
    end
    local playerPhysics = player:getPhysicsActiveComponent();
    if (nil == playerPhysics) then
        return true;
    end

    local delta = enemyGameObject:getPosition() - player:getPosition();
    local direction = Vector3(delta.x, 0, delta.z);
    -- Up to the middle of the enemy: a wall right behind him must not count.
    local distance = direction:length() - 0.1;
    if (distance <= 0.0) then
        return true;
    end

    for i = 1, #SIGHT_RAY_HEIGHTS do
        if (true == isSightRayFree(playerPhysics, direction, distance, SIGHT_RAY_HEIGHTS[i])) then
            return true;
        end
    end
    -- The rays run level (the physics projects them onto the plane across gravity). An enemy higher up on a slope (the hill of Level28):
    -- the level rays at the player's chest ran into the hill between them and the blow was dropped. So the same rays once more at the
    -- enemy's height.
    if (delta.y > SIGHT_RAISE_MIN) then
        for i = 1, #SIGHT_RAY_HEIGHTS do
            if (true == isSightRayFree(playerPhysics, direction, distance, SIGHT_RAY_HEIGHTS[i] + delta.y)) then
                return true;
            end
        end
    end
    return false;
end

-- What the player says. Attention: say() of PrehistoricLax.lua lives in the module of that script, not in the globals, so calling it from
-- here failed ("attempt to call global 'say' (a nil value)") and the rest of the hit was skipped. Same steps on the player's SpeechBubbleComponent.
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

-- Particle and sound of a real hit. Only called for something the swing actually hits (an enemy, a heavy brick): since the cudgel has the
-- thick Box hit body, every swing touches the ground or a wall as well, and the sound came with every swing, hit or not.
-- position: where the hit happened, the cudgel or a thrown object (see onThrownObjectHit).
-- sound: optional, another sound than the normal hit (e.g. crumbleSound), the normal hit when nil.
local function playHitEffect(position, sound)
    hitParticle:setGlobalPosition(position);
    if (hitParticle:isPlaying() == false or hitParticle:isActivated() == false) then
        hitParticle:setActivated(true);
    end
    if (nil == sound) then
        sound = hitSound;
    end
    -- The crumble sound is long (stone breaking): restarted by the next blow it was cut off after a moment and sounded bad. It plays to its end,
    -- a blow meanwhile only shows the particle.
    if (sound == crumbleSound and nil ~= crumbleSound) then
        -- Attention: getSound() is not available in lua (commented out in LuaScriptApi), the error aborted hitCrumbleWall before hitFrom, so
        -- the walls never broke. The play position tells instead: above 0 while the sound plays, 0 once it ended (its source is given back).
        if (crumbleSound:getSecondOffset() > 0) then
            do return end;
        end
    end
    -- Restarted for every hit, so a second enemy right after the first one is heard as well.
    -- Diagnostics (crumble sound heard on an enemy hit, Level25): which sound Lua really starts. If this says Hit2.wav while Crumble1.wav
    -- is heard, OgreAL swapped it; if it says Crumble1.wav, the Lua took the crumble path.
    log("[PrehistoricLax Weapon] Hit sound: " .. sound:getSoundName() .. ", crumble playing offset: " .. string.format("%.2f", crumbleSound and crumbleSound:getSecondOffset() or -1));
    sound:setActivated(false);
    sound:setActivated(true);
end

-- frontArmor in the profile (the mammoth): a blow from the front is blocked. From the front means the blow goes against the way
-- the enemy looks AND the cudgel (or the thrown object) is in front of its middle. So a player on its back that swings towards its
-- rump still hits.
local function isBlockedByFrontArmor(enemyGameObject, profile, directionX, hitPosition)
    if (true ~= profile.frontArmor or true == vulnerableEnemies[enemyGameObject:getId()]) then
        return false;
    end

    local forward = enemyGameObject:getOrientation() * enemyGameObject:getDefaultDirection();
    local facing = 1;
    if (forward.x < 0) then
        facing = -1;
    end

    local hitInFront = (hitPosition.x - enemyGameObject:getPosition().x) * facing > 0;
    return directionX * facing < 0 and true == hitInFront;
end

-- backArmor in the profile (the ankylosaurus): a blow from behind is blocked, there is only its tail. From behind means the cudgel (or the
-- thrown object) is behind its middle, measured along the way it looks. The enemy's script hears about it (blocked = true).
local function isBlockedByBackArmor(enemyGameObject, profile, hitPosition)
    if (true ~= profile.backArmor or true == vulnerableEnemies[enemyGameObject:getId()]) then
        return false;
    end

    local forward = enemyGameObject:getOrientation() * enemyGameObject:getDefaultDirection();
    local facing = 1;
    if (forward.x < 0) then
        facing = -1;
    end

    return (hitPosition.x - enemyGameObject:getPosition().x) * facing < 0;
end

-- headOnlyHeight in the profile (the brachiosaurus of Level30): only a blow on its HEAD counts, the cudgel (or the thrown object) must be
-- at least headOnlyHeight metres above the enemy's feet (its position). Lower blows (legs, belly, tail) are blocked like the front armor.
local function isBlockedByHeadOnly(enemyGameObject, profile, hitPosition)
    if (nil == profile.headOnlyHeight) then
        return false;
    end
    -- The head is down right now (e.g. the brachiosaurus after an attack, see ENEMY_HEAD_OPEN in init.lua): every blow counts.
    if (nil ~= ENEMY_HEAD_OPEN and true == ENEMY_HEAD_OPEN[enemyGameObject:getId()]) then
        return false;
    end
    -- A scene of its own can lower (or raise) the height, e.g. the brachiosaurus of Level31 on dry ground (headOnlyHeightByScene in the profile).
    local headOnlyHeight = profile.headOnlyHeight;
    if (nil ~= profile.headOnlyHeightByScene) then
        local sceneHeight = profile.headOnlyHeightByScene[Core:getSceneName()];
        if (nil ~= sceneHeight) then
            headOnlyHeight = sceneHeight;
        end
    end
    return hitPosition.y < enemyGameObject:getPosition().y + headOnlyHeight;
end

-- The damage of one blow on an enemy, from the cudgel (onKinematicContact) or from a thrown object (onThrownObjectHit). One place,
-- so both share the energy of the enemies (enemyEnergies). Returns false, if the enemy is already dead (a corpse lying around).
--   directionX:  +1 / -1, the direction of the blow (knockback direction)
--   hitPosition: where it hit (particle, front armor)
--   pierceArmor: the blow goes through front, back and head armor (the heavy kick of the black belt), not through ENEMY_SHIELDED
local function damageEnemy(enemyGameObject, directionX, hitPosition, hitDamageFactor, hitKnockbackFactor, pierceArmor)
    local enemyId = enemyGameObject:getId();

    -- With the difficulty applied, see getEnemyProfile in init.lua.
    local profile = getEnemyProfile(enemyGameObject:getTagName());

    local enemyEnergy = enemyEnergies[enemyId];
    if (enemyEnergy == nil) then
        enemyEnergy = profile.energy;
    end

    -- A corpse that is still lying around (it is deleted delayed) must not be killed a second time.
    if (enemyEnergy <= 0) then
        return false;
    end

    playHitEffect(hitPosition);

    -- Blocked by the front armor: spark and sound, but no damage. The enemy's script hears about it (blocked = true), e.g. the
    -- mammoth strikes back at once.
    -- ENEMY_SHIELDED (init.lua): the enemy is covered right now, e.g. a brachio head of Level35 still deep in its pit. Every blow is blocked.
    local shielded = nil ~= ENEMY_SHIELDED and true == ENEMY_SHIELDED[enemyId];
    local armored = true ~= pierceArmor and (true == isBlockedByFrontArmor(enemyGameObject, profile, directionX, hitPosition) or true == isBlockedByHeadOnly(enemyGameObject, profile, hitPosition)
        or true == isBlockedByBackArmor(enemyGameObject, profile, hitPosition));
    if (true == shielded or true == armored) then
        log("[PrehistoricLax Weapon] Blocked by the armor (front, back or head only) of " .. enemyGameObject:getName());
        local eventData = {};
        eventData["enemyId"] = enemyId;
        eventData["hitDirection"] = Vector3(directionX, 0, 0);
        eventData["remainingEnergy"] = enemyEnergy;
        eventData["knockbackFactor"] = 0;
        eventData["blocked"] = true;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyHitEvent, eventData);
        return true;
    end

    -- The attributes live in Lua, see getPlayerAttribute in init.lua.
    local strength = getPlayerAttributeNumber("Strength");
    local damage = math.floor(strength * CUDGEL_DAMAGE_FACTOR * hitDamageFactor + 0.5);

    enemyEnergy = enemyEnergy - damage;
    if (enemyEnergy < 0) then
        enemyEnergy = 0;
    end
    enemyEnergies[enemyId] = enemyEnergy;

    log("[PrehistoricLax Weapon] Hit " .. enemyGameObject:getName() .. " for " .. toString(damage) .. " -> energy: " .. toString(enemyEnergy));

    local hitDirection = Vector3(directionX, 0, 0);

    if (enemyEnergy <= 0) then
        -- Stop the AI right now, before the ragdoll takes over.
        --
        -- Attention: BehaviorType.NONE, not STOP. MovingBehavior::update() only returns early for
        -- NONE. With STOP it keeps running its force branch and latches a horizontal velocity of 0
        -- every frame - that brakes the death knockback. setBehavior(NONE) also clears the latched
        -- walking velocity of the path follow at once.
        --
        -- The path follow component is deliberately NOT deactivated: AiComponent::setActivated(false)
        -- removes the moving behavior 0.25 seconds later, and that removal can reset the agent's
        -- velocity - in the middle of the flight. The corpse is deleted soon anyway.
        -- Attention: a path follow component, which was never activated (the frog only keeps its waypoints in it), has no moving behavior.
        local pathFollowComponent = enemyGameObject:getAiPathFollowComponent();
        if (pathFollowComponent ~= nil) then
            local movingBehavior = pathFollowComponent:getMovingBehavior();
            if (movingBehavior ~= nil) then
                movingBehavior:setBehavior(BehaviorType.NONE);
            end
        end

        -- The enemy's own script does the death visuals (ragdoll, knockback, delayed delete), the
        -- player's script the experience and the kill counter.
        local eventData = {};
        eventData["enemyId"] = enemyId;
        eventData["enemyTagName"] = enemyGameObject:getTagName();
        eventData["hitDirection"] = hitDirection;
        eventData["knockbackFactor"] = hitKnockbackFactor;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyDeadEvent, eventData);
    else
        -- The enemy's own script reacts (e.g. the coyote turns around and runs away).
        local eventData = {};
        eventData["enemyId"] = enemyId;
        eventData["hitDirection"] = hitDirection;
        eventData["remainingEnergy"] = enemyEnergy;
        eventData["knockbackFactor"] = hitKnockbackFactor;
        AppStateManager:getScriptEventManager():queueEvent(EventType.EnemyHitEvent, eventData);
    end
    return true;
end

-- A HeavyBrick: only the strong cudgel smashes it (ABILITY_STRONG_CUDGEL). Category HeavyBrick, or TagName HeavyBrick for a block that has to
-- keep its category (e.g. the crumble block 'Platform Block_21' in Level2 is category Platform, so the player can stand on it).
-- Attention: formerly only the category was checked, and the Platform block of Level2 crumbled with the normal stick.
local function isHeavyBrick(gameObject)
    return gameObject:getCategory() == "HeavyBrick" or gameObject:getTagName() == "HeavyBrick";
end

-- One blow on a crumble wall, at most once per swing (both the distance check and the kinematic contact lead here).
local function hitCrumbleWall(wallGameObject)
    local wallId = wallGameObject:getId();
    if (true == alreadyHitThisSwing[wallId]) then
        do return end;
    end

    local crumbleComponent = wallGameObject:getPhysicsCrumbleComponent();
    if (nil == crumbleComponent or true == crumbleComponent:isCrumbled()) then
        do return end;
    end
    alreadyHitThisSwing[wallId] = true;

    -- A HeavyBrick (category HeavyBrick, e.g. Level2) is a crumble wall too, but only the strong cudgel smashes it.
    -- Attention: crumble walls are found by their component, whatever the category, so the HeavyBrick of Level2 crumbled with the normal stick.
    -- Without the strong cudgel nothing breaks, so there is no crumble sound either (it came before this check), only the normal blow.
    if (true == isHeavyBrick(wallGameObject) and false == isWorldFlagSet(ABILITY_STRONG_CUDGEL)) then
        playHitEffect(stick:getPosition());
        say("Too hard. I need a stronger club for this.");
        do return end;
    end

    -- Every blow sounds like a blow (the normal hit). The crumble sound (stone breaking) only comes, when the wall really breaks.
    -- Attention: formerly every blow played only the crumble sound, and nothing was heard before the wall broke.
    playHitEffect(stick:getPosition());

    local crumbled = crumbleComponent:hitFrom(damageFactor, Vector3(attackDirectionX, 0, 0));
    log("[PrehistoricLax Weapon] Hit crumble wall " .. wallGameObject:getName() .. ", energy left: " .. toString(crumbleComponent:getRemainingEnergy())
        .. ", crumbled: " .. toString(crumbled));

    if (true == crumbled and nil ~= crumbleSound) then
        crumbleSound:setActivated(false);
        crumbleSound:setActivated(true);
    end
end

-- When the damage window of a swing opens: every crumble wall within reach in front of the player is hit.
local function checkCrumbleWalls()
    local walls = AppStateManager:getGameObjectController():getGameObjectsFromComponent("PhysicsCrumbleComponent");
    if (nil == walls) then
        do return end;
    end
    local stickPosition = stick:getPosition();
    -- Diagnostics: the nearest wall that was NOT hit, see the log below.
    local nearestName = nil;
    local nearestDistance = 1000000;
    local nearestInFront = false;
    local nearestPosition = nil;
    for key, wall in pairs(walls) do
        local wallGameObject = AppStateManager:getGameObjectController():castGameObject(wall);
        local crumbleComponent = wallGameObject:getPhysicsCrumbleComponent();
        if (nil ~= crumbleComponent and false == crumbleComponent:isCrumbled()) then
            -- In front: not behind the back of the player (the wall may also be a little behind the middle of the stick).
            local inFront = (wallGameObject:getPosition().x - stickPosition.x) * attackDirectionX > -0.5;
            local distance = crumbleComponent:getDistanceTo(stickPosition);
            if (true == inFront and distance <= CRUMBLE_REACH) then
                hitCrumbleWall(wallGameObject);
            elseif (distance < nearestDistance) then
                nearestName = wallGameObject:getName();
                nearestDistance = distance;
                nearestInFront = inFront;
                nearestPosition = wallGameObject:getPosition();
            end
        end
    end

    -- Attention: diagnostics for walls that do not break (Level3 above the antigravity). A swing close to a wall that misses it says why:
    -- too far away (more than CRUMBLE_REACH from the stick) or not in front.
    if (nil ~= nearestName and nearestDistance <= 3.0) then
        log("[PrehistoricLax Weapon] Crumble wall missed: " .. nearestName .. ", distance to the stick: " .. toString(nearestDistance)
            .. " (reach " .. toString(CRUMBLE_REACH) .. "), in front: " .. toString(nearestInFront) .. ", stick: " .. string.format("%.2f %.2f", stickPosition.x, stickPosition.y)
            .. ", wall: " .. string.format("%.2f %.2f", nearestPosition.x, nearestPosition.y));
    end
end

-- Every weapon of WEAPONS that has its game object in the scene, each with its own hit effect: the particle "HitParticle", the sounds "Hit"
-- and "Crumble" (Crumble1.wav; without it the normal hit sound) of its game object in global.scene.
function collectWeapons(ownObject)
    weapons = {};
    equippedName = nil;
    ownWeaponName = nil;
    stick = nil;
    local controller = AppStateManager:getGameObjectController();
    for name, config in pairs(WEAPONS.list) do
        local weaponObject = nil;
        if (config.objectName == ownObject:getName()) then
            weaponObject = ownObject;
            ownWeaponName = name;
        else
            weaponObject = controller:getGameObjectFromName(config.objectName);
        end
        if (nil ~= weaponObject) then
            weapons[name] =
            {
                gameObject = weaponObject,
                config = config,
                hitParticle = weaponObject:getParticleFxComponentFromName("HitParticle"),
                hitSound = weaponObject:getSimpleSoundComponentFromName("Hit"),
                crumbleSound = weaponObject:getSimpleSoundComponentFromName("Crumble")
            };
            setupHitBox(weaponObject);
        else
            log("[PrehistoricLax Weapon] Weapon '" .. name .. "': no game object '" .. config.objectName .. "' in global.scene");
        end
    end
    -- This script's own game object, should it be missing in WEAPONS.
    if (nil == ownWeaponName) then
        ownWeaponName = WEAPONS.defaultName;
        if (nil == weapons[ownWeaponName]) then
            weapons[ownWeaponName] =
            {
                gameObject = ownObject,
                config = { damageFactor = 1.0, knockbackFactor = 1.0, strongCudgel = true },
                hitParticle = ownObject:getParticleFxComponentFromName("HitParticle"),
                hitSound = ownObject:getSimpleSoundComponentFromName("Hit"),
                crumbleSound = ownObject:getSimpleSoundComponentFromName("Crumble")
            };
            setupHitBox(ownObject);
        end
    end
    useEquippedWeapon();
end

-- 'stick' and the hit effects of the weapon in the hand (getEquippedWeaponName in init.lua). Called at every new swing and every thrown hit,
-- cheap when nothing changed. Should the weapon be missing (no game object), the club.
function useEquippedWeapon()
    local name = getEquippedWeaponName();
    if (nil == weapons[name]) then
        name = ownWeaponName;
    end
    if (name == equippedName and nil ~= stick) then
        do return end;
    end
    local weapon = weapons[name];
    if (nil == weapon) then
        do return end;
    end
    equippedName = name;
    stick = weapon.gameObject;
    hitParticle = weapon.hitParticle;
    hitSound = weapon.hitSound;
    crumbleSound = weapon.crumbleSound;
    log("[PrehistoricLax Weapon] In the hand: " .. name);
end

local function getWeaponFactor(key)
    local weapon = weapons[equippedName];
    if (nil == weapon or nil == weapon.config[key]) then
        return 1.0;
    end
    return weapon.config[key];
end

WeaponStick["connect"] = function(gameObject)
    local ownObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    mainGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(MAIN_GAMEOBJECT_ID);
    collectWeapons(ownObject);
    strongScaleApplied = false;
    applyStrongCudgelScale();
    _G.onWeaponKinematicContact = onWeaponKinematicContact;

    isPlayerAttacking = false;
    currentAttackId = 0;
    attackDirectionX = 1;
    swingDirection = "front";
    damageFactor = 1.0;
    knockbackFactor = 1.0;
    alreadyHitThisSwing = {};
    enemyEnergies = {};
    vulnerableEnemies = {};
    blockedThisSwing = {};

    playerAttackListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.PlayerAttackEvent, WeaponStick["onPlayerAttacking"]);
    enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, WeaponStick["onEnemyDead"]);
    enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, WeaponStick["onEnemyHit"]);
    enemyVulnerableListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyVulnerableEvent, WeaponStick["onEnemyVulnerable"]);
    -- A crate thrown by the player hit an enemy, see CARRY in init.lua.
    thrownObjectHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.ThrownObjectHitEvent, WeaponStick["onThrownObjectHit"]);
end

WeaponStick["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(playerAttackListenerId);
    playerAttackListenerId = nil;
    AppStateManager:getScriptEventManager():removeEventListener(enemyDeadListenerId);
    enemyDeadListenerId = nil;
    AppStateManager:getScriptEventManager():removeEventListener(enemyHitListenerId);
    enemyHitListenerId = nil;
    AppStateManager:getScriptEventManager():removeEventListener(enemyVulnerableListenerId);
    enemyVulnerableListenerId = nil;
    AppStateManager:getScriptEventManager():removeEventListener(thrownObjectHitListenerId);
    thrownObjectHitListenerId = nil;
    _G.onWeaponKinematicContact = nil;
    weapons = {};
    equippedName = nil;
    ownWeaponName = nil;

    isPlayerAttacking = false;
    alreadyHitThisSwing = {};
    enemyEnergies = {};
    vulnerableEnemies = {};
    blockedThisSwing = {};
    strongScaleApplied = false;
    stick = nil;
    mainGameObject = nil;
    hitParticle = nil;
    hitSound = nil;
    crumbleSound = nil;
end

WeaponStick["onPlayerAttacking"] = function(eventData)
    isPlayerAttacking = eventData["isActive"];
    attackDirectionX = eventData["attackDirectionX"];
    swingDirection = eventData["swing"] or "front";
    damageFactor = eventData["damageFactor"] or 1.0;
    knockbackFactor = eventData["knockbackFactor"] or 1.0;

    if (eventData["attackId"] ~= currentAttackId) then
        -- A new swing started: everybody may be hit again. Maybe with another weapon.
        useEquippedWeapon();
        currentAttackId = eventData["attackId"];
        alreadyHitThisSwing = {};
        blockedThisSwing = {};
    end

    if (true == isPlayerAttacking and nil ~= stick) then
        -- Picked up the strong cudgel in this level: the first swing makes the stick bigger.
        applyStrongCudgelScale();
        checkCrumbleWalls();
    end
end

-- An enemy can also be killed without the cudgel (the rolling stone of a trap, see MainGameObject.lua). Its corpse lies
-- around until the delayed delete, and a blow on it must not kill it a second time.
WeaponStick["onEnemyDead"] = function(eventData)
    enemyEnergies[eventData["enemyId"]] = 0;
end

-- Every blow that does not kill sends an EnemyHitEvent with the energy the enemy has left, also the blows of another weapon script.
-- It is only ever taken over when LOWER than what is known: events arrive a little late, and with two quick blows the
-- older event must not put back the energy of the first one.
WeaponStick["onEnemyHit"] = function(eventData)
    local enemyId = eventData["enemyId"];
    local remainingEnergy = eventData["remainingEnergy"];
    if (nil == enemyId or nil == remainingEnergy) then
        do return end;
    end

    local knownEnergy = enemyEnergies[enemyId];
    if (nil == knownEnergy or remainingEnergy < knownEnergy) then
        enemyEnergies[enemyId] = remainingEnergy;
    end
end

WeaponStick["onEnemyVulnerable"] = function(eventData)
    vulnerableEnemies[eventData["enemyId"]] = eventData["isVulnerable"];
end

-- Sent by the player's script once per enemy and throw. The player's script decides WHAT was hit, the damage is done here.
WeaponStick["onThrownObjectHit"] = function(eventData)
    if (nil == stick) then
        do return end;
    end

    local enemyGameObject = AppStateManager:getGameObjectController():getGameObjectFromId(eventData["enemyId"]);
    if (nil == enemyGameObject or enemyGameObject:getCategory() ~= "Enemy") then
        do return end;
    end

    useEquippedWeapon();
    local hitPosition = eventData["hitPosition"] or enemyGameObject:getPosition();
    damageEnemy(enemyGameObject, eventData["hitDirection"].x, hitPosition, eventData["damageFactor"] or 1.0, eventData["knockbackFactor"] or 1.0, true == eventData["pierceArmor"]);
end

-- The kinematic contact of the club (this script's game object).
WeaponStick["onKinematicContact"] = function(otherGameObject)
    onWeaponKinematicContact(otherGameObject, ownWeaponName);
end

-- The kinematic contact of a weapon, also forwarded by the other weapon game objects (WeaponSword.lua) with their name. Only the weapon in
-- the hand counts: the others hang hidden at the same hand.
function onWeaponKinematicContact(otherGameObject, weaponName)
    -- Only a real swing does damage.
    if (false == isPlayerAttacking or nil == stick or weaponName ~= equippedName) then
        do return end;
    end
    
    otherGameObject = AppStateManager:getGameObjectController():castGameObject(otherGameObject);
    if (nil ~= otherGameObject:getPhysicsCrumbleComponent()) then
        hitCrumbleWall(otherGameObject);
        do return end;
    end

    if (otherGameObject:getCategory() == "HeavyBrick") then
        -- The kinematic contact fires every physics frame while the bodies overlap: once per swing is enough.
        local brickId = otherGameObject:getId();
        if (true == alreadyHitThisSwing[brickId]) then
            do return end;
        end
        alreadyHitThisSwing[brickId] = true;
        playHitEffect(stick:getPosition());

        -- Only the strong cudgel smashes a HeavyBrick (ABILITY_STRONG_CUDGEL, see init.lua, the reward of Level35).
        -- Without it the blow only bounces off.
        if (false == isWorldFlagSet(ABILITY_STRONG_CUDGEL)) then
            say("Too hard. I need a stronger club for this.");
            do return end;
        end

        otherGameObject:getJointHingeComponent():releaseJoint(true);

        -- Direction of the blow (from the player's facing), NOT brick minus stick position.
        -- Attention: applyRequiredForceForVelocity latches the velocity and keeps steering the body towards it every physics step
        -- (until clearLatchedValues), so the brick was pushed with full force through the wall. A one-shot velocity is just a kick,
        -- afterwards gravity and collisions take over.
        otherGameObject:getPhysicsActiveComponent():setVelocity(Vector3(attackDirectionX * 6 * knockbackFactor, 4, 0));
        AppStateManager:getGameObjectController():deleteDelayedGameObject(otherGameObject:getId(), 1);
        do return end;
    end
    
    if (otherGameObject:getCategory() ~= "Enemy") then
        do return end;
    end

    local enemyId = otherGameObject:getId();
    if (true == alreadyHitThisSwing[enemyId]) then
        do return end;
    end

    -- A door or a wall between the player and the enemy: the thick hit box reached through it, but the blow does not.
    if (true == blockedThisSwing[enemyId]) then
        do return end;
    end
    -- Standing on it (or right above it) does not count, see ENEMY_BELOW_HEIGHT. The down swing in the air is meant for exactly that.
    if ("down" ~= swingDirection and true == isEnemyBelowPlayer(otherGameObject)) then
        blockedThisSwing[enemyId] = true;
        do return end;
    end
    if (false == isEnemyInSight(otherGameObject)) then
        blockedThisSwing[enemyId] = true;
        log("[PrehistoricLax Weapon] Blow on " .. otherGameObject:getName() .. " blocked: no line of sight");
        do return end;
    end

    -- The weapon in the hand hits harder (or softer) than the club, see WEAPONS.
    if (true == damageEnemy(otherGameObject, attackDirectionX, stick:getPosition(), damageFactor * getWeaponFactor("damageFactor"), knockbackFactor * getWeaponFactor("knockbackFactor"))) then
    alreadyHitThisSwing[enemyId] = true;
    end
end
