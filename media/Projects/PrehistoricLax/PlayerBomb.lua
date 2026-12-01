module("PlayerBomb", package.seeall);

require("init");

---------------------------------------------------------------------------------------------------
-- The bombs (BombItem, bought in Emma's shop in Level38), see BOMB in init.lua
--
-- There is ONE bomb in the game: the global game object BOMB.objectName in global.scene (Bomb.mesh, PhysicsActiveComponent,
-- PhysicsExplosionComponent, the particles BombFuse / BombBlast / BombSmoke and the sound BombBlast). While nobody needs it, it is
-- hidden, not collidable and without gravity, so it simply hangs somewhere.
--
-- 'Use' with the bomb in the inventory (CLICK2POINT_USE_ON_SELF "useBomb"): the bomb appears in the hand of the player, it is carried
-- like a crate (PlayerCarry.lua). The action key throws it, up + action in a high arc. Only the throw costs a bomb: the count in the
-- inventory goes down, the fuse burns and after BOMB.fuseSeconds (Count Down of the PhysicsExplosionComponent) it goes off.
-- Put down with 'Use', dropped by a hit, a portal ...: the bomb goes back into the pocket, nothing is spent.
--
-- The blast (reactOnExplode): every enemy within BOMB.radius gets a ThrownObjectHitEvent (damage by WeaponStick.lua,
-- Strength * CUDGEL_DAMAGE_FACTOR * BOMB.damageFactor), the player within the radius gets the half of it (BOMB.playerDamageShare,
-- hitPlayer: the lucky star and the i-frames protect him). The camera shakes. The PhysicsExplosionComponent blasts the crates
-- (category Object) away. Only one bomb at a time: the next one comes after the blast.
--
-- The last bomb thrown: the inventory can not show an item with the quantity 0 (MyGUIItemBoxComponent clears such a slot), so the
-- empty bomb (BOMB.emptyResource, a grey bomb) takes its place. A purchase in the shop replaces it with real bombs again (replaces
-- in SHOP_EMMA).
--
-- Attention: this module cannot see the file scope locals of PrehistoricLax.lua. They are handed over in setup().
---------------------------------------------------------------------------------------------------

-- Handed over by setup().
local player = nil;
local inventory = nil;
-- function(): +1 when the player faces right, -1 when he faces left.
local getFacingSign = nil;
-- function(): true while something is in the hand of the player.
local isCarrying = nil;
-- function(object): hangs the object on the hand (PlayerCarry.attachCarriedObject).
local attachToHand = nil;
-- function(): puts down what is in the hand (PlayerCarry.putDownCarriedObject).
local putDown = nil;
-- function(sourcePosition, profile): the hit reaction of the player (hitPlayer of PrehistoricLax.lua).
local hitPlayer = nil;
-- function(enemyId): true if the enemy is dead already.
local isEnemyDead = nil;
-- function(text): the player says something.
local say = nil;

local state =
{
    bomb = nil,
    physics = nil,
    explosion = nil,
    fuse = nil,
    blast = nil,
    smoke = nil,
    sound = nil,
    -- The bomb is in the hand of the player.
    inHand = false,
    -- Thrown, the fuse burns.
    lit = false,
    -- Seconds since the throw, see update (safety, if the explosion never comes).
    litTime = 0,
    -- After the blast: seconds until the next bomb may be taken (the particles still play at the bomb).
    blastTimer = 0
};

local function bombLog(text)
    log("[PlayerBomb] " .. text);
end

function getCount()
    return getRememberedInventoryQuantity(BOMB.resource);
end

local function setParticle(particle, active)
    if (nil == particle) then
        do return end;
    end
    if (true == active) then
        -- Off and on again, so it starts over if the last one is still playing.
        particle:setActivated(false);
    end
    particle:setActivated(active);
end

-- Hidden, not collidable, no gravity, no speed: the bomb hangs where it is, nobody sees or touches it.
local function park()
    if (nil == state.bomb) then
        do return end;
    end
    if (nil ~= state.explosion) then
        state.explosion:setActivated(false);
    end
    setParticle(state.fuse, false);
    state.bomb:setVisible(false);
    if (nil ~= state.physics) then
        state.physics:setVelocity(Vector3(0, 0, 0));
        state.physics:setGravity(Vector3(0, 0, 0));
        state.physics:setCollidable(false);
    end
    state.inHand = false;
    state.lit = false;
    state.litTime = 0;
end

-- One bomb less. At 0 the empty bomb takes its place in the inventory.
local function spendBomb()
    inventory:removeQuantity(BOMB.resource, 1);
    rememberInventoryItem(BOMB.resource, -1);
    if (getCount() <= 0 and getRememberedInventoryQuantity(BOMB.emptyResource) <= 0) then
        inventory:addQuantity(BOMB.emptyResource, 1);
        rememberInventoryItem(BOMB.emptyResource, 1);
    end
    bombLog("Thrown, bombs left: " .. tostring(getCount()));
end

-- The flat distance on the walking plane (x / y), the depth does not count.
local function getDistance(a, b)
    local dx = a.x - b.x;
    local dy = a.y - b.y;
    return math.sqrt(dx * dx + dy * dy);
end

local function getCenter(gameObject)
    return gameObject:getPosition() + gameObject:getCenterOffset();
end

local function hurtEnemies(center)
    local controller = AppStateManager:getGameObjectController();
    local enemies = controller:getGameObjectsFromCategory("Enemy");
    -- Attention: the table from C++ starts at index 0, pairs() does not care.
    for key, object in pairs(enemies) do
        local enemy = controller:castGameObject(object);
        local enemyId = enemy:getId();
        if (true ~= isEnemyDead(enemyId)) then
            local enemyCenter = getCenter(enemy);
            if (getDistance(center, enemyCenter) <= BOMB.radius) then
                local directionX = 1;
                if (enemyCenter.x < center.x) then
                    directionX = -1;
                end
                local eventData = {};
                eventData["enemyId"] = enemyId;
                eventData["hitDirection"] = Vector3(directionX, 0, 0);
                eventData["hitPosition"] = enemyCenter;
                eventData["damageFactor"] = BOMB.damageFactor;
                eventData["knockbackFactor"] = BOMB.knockbackFactor;
                AppStateManager:getScriptEventManager():queueEvent(EventType.ThrownObjectHitEvent, eventData);
                bombLog("Blast hits " .. enemy:getName());
            end
        end
    end
end

-- Too close: half of what an enemy gets.
local function hurtPlayer(center)
    if (getDistance(center, getCenter(player)) > BOMB.radius) then
        do return end;
    end
    local strength = getPlayerAttribute("Strength"):getValueNumber();
    local damage = math.floor(strength * CUDGEL_DAMAGE_FACTOR * BOMB.damageFactor * BOMB.playerDamageShare + 0.5);
    if (damage < 1) then
        damage = 1;
    end
    hitPlayer(center,
    {
        strength = damage,
        playerKnockbackHorizontal = BOMB.playerKnockbackHorizontal,
        playerKnockbackUp = BOMB.playerKnockbackUp,
        playerKnockbackTime = BOMB.playerKnockbackTime
    });
    bombLog("Blast hits the player for " .. tostring(damage));
end

-- BUM! From the reactOnExplode of the PhysicsExplosionComponent (or from update, if it never came).
local function explode()
    if (false == state.lit or nil == state.bomb) then
        do return end;
    end
    state.lit = false;
    state.litTime = 0;

    local center = getCenter(state.bomb);
    bombLog("Explodes at " .. tostring(center));

    setParticle(state.fuse, false);
    -- The particles follow the bomb, which stays where it went off (no gravity, no speed) until the next one is taken.
    setParticle(state.blast, true);
    setParticle(state.smoke, true);
    if (nil ~= state.sound) then
        state.sound:setActivated(false);
        state.sound:setActivated(true);
    end

    local camera = player:getCameraBehaviorFollow2DComponent();
    if (nil ~= camera) then
        camera:addShake(BOMB.shake);
    end

    hurtEnemies(center);
    hurtPlayer(center);

    if (nil ~= state.explosion) then
        state.explosion:setActivated(false);
    end
    state.bomb:setVisible(false);
    if (nil ~= state.physics) then
        state.physics:setVelocity(Vector3(0, 0, 0));
        state.physics:setGravity(Vector3(0, 0, 0));
        state.physics:setCollidable(false);
    end
    state.blastTimer = BOMB.blastTime;
end

-- Called in connect of the player script (through initBomb there).
function setup(context)
    player = context.player;
    inventory = context.inventory;
    getFacingSign = context.getFacingSign;
    isCarrying = context.isCarrying;
    attachToHand = context.attachToHand;
    putDown = context.putDown;
    hitPlayer = context.hitPlayer;
    isEnemyDead = context.isEnemyDead;
    say = context.say;

    state.inHand = false;
    state.lit = false;
    state.litTime = 0;
    state.blastTimer = 0;
    state.physics = nil;
    state.explosion = nil;
    state.fuse = nil;
    state.blast = nil;
    state.smoke = nil;
    state.sound = nil;

    state.bomb = AppStateManager:getGameObjectController():getGameObjectFromName(BOMB.objectName);
    if (nil == state.bomb) then
        bombLog("No game object '" .. BOMB.objectName .. "' in global.scene, no bombs.");
        do return end;
    end

    state.physics = state.bomb:getPhysicsActiveComponent();
    state.explosion = state.bomb:getPhysicsExplosionComponent();
    state.fuse = state.bomb:getParticleFxComponentFromName(BOMB.fuseParticleName);
    state.blast = state.bomb:getParticleFxComponentFromName(BOMB.blastParticleName);
    state.smoke = state.bomb:getParticleFxComponentFromName(BOMB.smokeParticleName);
    state.sound = state.bomb:getSimpleSoundComponentFromName(BOMB.soundName);

    if (nil == state.physics or nil == state.explosion) then
        bombLog("'" .. BOMB.objectName .. "' needs a PhysicsActiveComponent and a PhysicsExplosionComponent, no bombs.");
        state.bomb = nil;
        do return end;
    end

    state.explosion:setExplosionCountDownSec(BOMB.fuseSeconds);
    state.explosion:setExplosionRadius(BOMB.radius);
    state.explosion:reactOnExplode(function(bombGameObject)
        explode();
    end);

    park();
end

-- performAction "useBomb": a bomb into the hand. With the bomb in the hand already: back into the pocket.
function use()
    if (nil == state.bomb) then
        say(randomLine(BOMB.emptyLines));
        do return end;
    end

    if (true == state.inHand) then
        -- PlayerCarry hands it to onReleased, which parks it.
        putDown();
        say(randomLine(BOMB.stowLines));
        do return end;
    end

    if (true == state.lit or state.blastTimer > 0) then
        say(randomLine(BOMB.busyLines));
        do return end;
    end

    if (getCount() <= 0) then
        say(randomLine(BOMB.emptyLines));
        do return end;
    end

    if (true == isCarrying()) then
        say(CARRY.handsFullSpeech);
        do return end;
    end

    -- Next to the hand first, so the joint of the tag point does not pull it through the whole level. Once, not per frame.
    local position = player:getPosition() + Vector3(getFacingSign() * BOMB.handOffsetX, BOMB.handHeight, 0);
    state.physics:setVelocity(Vector3(0, 0, 0));
    state.physics:setPosition(position);
    state.physics:setOrientation(Quaternion(Radian(0), Vector3(0, 1, 0)));
    -- The throw computes its arc from the gravity of the object, see PlayerCarry.throwCarriedObject.
    state.physics:setGravity(BOMB.gravity);
    state.bomb:setVisible(true);
    attachToHand(state.bomb);
    if (false == isCarrying()) then
        bombLog("Could not hang the bomb on the hand.");
        park();
        do return end;
    end
    state.inHand = true;
    say(randomLine(BOMB.takeLines));
end

-- From PlayerCarry: an object was thrown. true for the bomb: it does not wear, the fuse burns.
function onThrown(object)
    if (nil == state.bomb or object:getId() ~= state.bomb:getId()) then
        return false;
    end
    if (false == state.inHand) then
        return true;
    end
    state.inHand = false;
    state.lit = true;
    state.litTime = 0;
    spendBomb();
    setParticle(state.fuse, true);
    -- setActivated resets the count down.
    state.explosion:setActivated(true);
    return true;
end

-- From PlayerCarry: an object left the hand without a throw. The bomb goes back into the pocket, nothing is spent.
function onReleased(object)
    if (nil == state.bomb or object:getId() ~= state.bomb:getId()) then
        return false;
    end
    if (true == state.inHand) then
        park();
    end
    return true;
end

-- Called every frame in update.
function update(dt)
    if (nil == state.bomb) then
        do return end;
    end

    if (state.blastTimer > 0) then
        state.blastTimer = state.blastTimer - dt;
        if (state.blastTimer < 0) then
            state.blastTimer = 0;
        end
    end

    if (true == state.lit) then
        state.litTime = state.litTime + dt;
        -- Safety: the reactOnExplode comes a frame after the count down. Should it never come, the bomb goes off anyway.
        if (state.litTime > BOMB.fuseSeconds + 1.0) then
            bombLog("No reactOnExplode, explodes from update.");
            explode();
        end
    end
end

-- Called in disconnect (after resetCarry): the bomb is parked again. A bomb that burns while the player walks through a door is gone.
function reset()
    if (nil ~= state.bomb) then
        setParticle(state.blast, false);
        setParticle(state.smoke, false);
        park();
    end
    state.bomb = nil;
    state.physics = nil;
    state.explosion = nil;
    state.fuse = nil;
    state.blast = nil;
    state.smoke = nil;
    state.sound = nil;
    state.blastTimer = 0;
end
