module("BrachioBoss", package.seeall);
-- Scene: Level35
--
-- The boss of the canyon: several brachiosaurs live in pits under the floor of the arena. Only the long neck and the head come out of a
-- pit, the body stays hidden below the floor (behind the cover blocks in front of the pits). Like whack-a-mole:
--
--   Hidden     waits at the bottom of its pit for a random time. Shielded: blows do nothing (ENEMY_SHIELDED, see WeaponStick.lua).
--              Then it picks a free pit by chance (not the one right under the player) and is moved there while nobody sees it.
--              It also picks how far it comes out: LOW (only the neck, hit from the floor) or HIGH (the whole body, the head is only
--              reachable with a jump or from the ledges). The higher the phase, the more often high (phases[].highChance).
--   Warning    still at the bottom of the new pit: dust (low) or fire (high) at the hole, a rumble and a little camera shake. The player
--              sees where it comes and how high, and can walk there or get away (warningTime). The rumble only comes with the shot.
--   Rise       the neck comes out of the pit.
--   Telegraph  stands up a moment and roars: the warning.
--   Spit       low: spits fireCount fireballs at the player (aimed at his chest, fanned out by 'spread' degrees). Jump, duck behind the
--              ledges or walk away!
--              high: a fire wave along the floor to both sides (jump over it or onto a ledge), from phase 2 on one aimed fireball more.
--   Walk       (instead of Spit, phases[].walkChance) the whole body comes out, turns to the side and walks over the floor of the arena to
--              another free pit, there it turns back and goes down (Sink). Its body hurts the player (BossStrikeEvent): jump over it.
--              It walks in the play plane (walkZ, -7): while it turns, its plane (Constraint Axis) is released, it moves there by velocity
--              and the plane is set again at the new z. Before it goes down, the same back to its pit z.
--              Only one walker at a time, it walks only over free pits (no other head under its way) and reserves them (no head
--              pops up under it). A blow lets it flinch a moment, it walks on. While one walks, the others spit one fireball less.
--   Exposed    stays up a moment: the window for the blows on the head.
--   Sink       goes down again, back to Hidden.
--   Hit        a blow on the head: it flinches and sinks at once (and stays down a bit longer).
--   Dead       plays Die, sinks and is deleted. The last one opens the gates (Category BossAreaDoor).
--
-- The finale (BRACHIO_BOSS.finale): the last head with at most finale.energyFactor of its energy breaks out. A long roar high in the middle,
-- then it hunts the player: always high, it comes up in the pit nearest to where the player will be (also right under him: the eruption
-- throws him away), short warnings, fire wave + aimed fireballs, and goes down again at once. Every finale.restEvery hunts it is tired and
-- stays up longer: the window for the blows. It hunts through the pits (under the floor) and does not walk over the floor, because the
-- ledges of the arena reach through the whole depth (z) and would block the long body.
--
-- The fewer heads are left, the faster the rest (BRACHIO_BOSS.phases): shorter waits, more and faster fireballs. Now and then all heads
-- come up at the same time (chorus).
-- The pits are Node game objects "BrachioPit_<n>" at the TOP of each pit (x = middle of the pit, y = top of the floor). The fireballs are
-- game objects "BrachioFire_<n>" (no gravity, Category Projectile, Collidable false), parked below the level and shared by all heads: one
-- is moved to the mouth (once), gets its velocity (once) and is parked again after a hit on the player, too many bounces or its life time.
-- Never moved every frame. They bounce like ping pong: a ray along the flight (getContactOnLine) finds walls and ledges, the velocity is
-- mirrored at the surface (the angle is negated), the box of the arena (BRACHIO_BOSS.fireBounds) catches the rest (floor over the pits).
-- While a head is up, it turns its head towards the player (yaw, at most lookMaxYaw degrees).
-- The floor and the ledges of the arena are Category PitLid (Enemy|PitLid does not collide, see global.scene): the long body can never
-- get stuck on the edge of a hole. Is a head still up when it should change the pit, it is moved anyway after stuckTeleportTime.
-- Every head runs its own copy of this script (common script, own module per game object). What they share is BRACHIO_ARENA in init.lua.
-- Its blows come from this script (BossStrikeEvent -> onBossStrike in PrehistoricLax.lua, scriptedAttacksOnly in the profile).
-- All values come from BRACHIO_BOSS in init.lua, energy and damage from EnemyProfiles.BrachioBoss.

require("init");

local STATE_HIDDEN = "Hidden";
local STATE_WARNING = "Warning";
local STATE_RISE = "Rise";
local STATE_TELEGRAPH = "Telegraph";
local STATE_SPIT = "Spit";
local STATE_EXPOSED = "Exposed";
local STATE_SINK = "Sink";
local STATE_WALK = "Walk";
local STATE_DEAD = "Dead";

-- Everything of this head lives in this one table, the functions only see 'head' and 'config' as upvalues (Lua 5.1: 60 per function).
local head = {};
local config = nil;

BrachioBoss = {}

---------------------------------------------------------------------------------------------------
-- Helpers
---------------------------------------------------------------------------------------------------

local function setSound(name, active)
    local sound = head.gameObject:getSimpleSoundComponentFromName(name);
    if (nil ~= sound) then
        sound:setActivated(active);
    end
end

-- One-shot sounds: off and on again, so they restart. A sound that is not in the scene is simply skipped.
local function playSound(name)
    setSound(name, false);
    setSound(name, true);
end

-- Only clips that were found in the skeleton are blended (an unknown clip lets Ogre throw).
local function blend(animationId, blendTime, loop)
    if (nil == head.animationBlender or true ~= head.registeredClips[animationId]) then
        return;
    end
    if (head.currentClip == animationId) then
        return;
    end
    head.currentClip = animationId;
    head.animationBlender:blend5(animationId, AnimationBlender.BLEND_WHILE_ANIMATING, blendTime or 0.25, false ~= loop);
    head.animationBlender:setAnimationSpeed(config.clipSpeeds[head.clipNames[animationId]] or 1.0);
end

local function getPosition()
    return head.physics:getPosition();
end

local function clamp(value, minValue, maxValue)
    return math.max(minValue, math.min(maxValue, value));
end

local function randomRange(minValue, maxValue)
    return minValue + math.random() * (maxValue - minValue);
end

-- The values of the current phase: the more heads are defeated, the faster the rest.
local function getPhase()
    local defeated = BRACHIO_ARENA.totalHeads - BRACHIO_ARENA.aliveHeads;
    local index = clamp(defeated + 1, 1, #config.phases);
    return config.phases[index];
end

local function isUp()
    return STATE_RISE == head.state or STATE_TELEGRAPH == head.state or STATE_SPIT == head.state or STATE_EXPOSED == head.state or
           STATE_WALK == head.state;
end

-- The head looks at the camera (+z): the neck comes out of the pit towards the play plane. While it is up, it turns towards the player
-- (yaw around the up axis, at most lookMaxYaw degrees, full turn when the player is lookRange m to the side). Small angles, so the head
-- stays near the play plane (z -7) and can be hit. Called every frame (omega, no teleport).
local function holdFacing(dt)
    local targetYaw = 0;
    if (STATE_WALK == head.state) then
        -- Walking: to the side (+-90) and back to the camera (0) before it goes down.
        targetYaw = head.walkYaw;
    elseif (false == head.isDead and true == isUp()) then
        local deltaX = head.player:getPosition().x - getPosition().x;
        targetYaw = config.lookMaxYaw * clamp(deltaX / config.lookRange, -1, 1);
    end
    head.yaw = head.yaw + (targetYaw - head.yaw) * math.min(1, dt * config.lookSpeed);
    local yaw = math.rad(head.yaw);
    local direction = Vector3(math.sin(yaw), 0, math.cos(yaw));
    local defaultDirection = head.gameObject:getDefaultDirection();
    local from = Vector3(defaultDirection.x, 0, defaultDirection.z):normalisedCopy();
    head.physics:applyOmegaForceRotateTo(from:getRotationTo(direction, Vector3(0, 1, 0)), Vector3(0, 1, 0), config.turnStrength);
end

-- Where the mouth is: above the feet, and to the side by the turn of the head.
local function getMouth()
    local position = getPosition();
    return Vector3(position.x + math.sin(math.rad(head.yaw)) * config.headForward, position.y + config.mouthHeight, config.fireZ);
end

-- Moves the body towards targetY in its pit with at most maxSpeed, and keeps it in the middle of the pit. A latched velocity every frame
-- (it also holds it against gravity while it is up), never setPosition.
local function driveTo(targetY, maxSpeed)
    local position = getPosition();
    local velocityY = clamp((targetY - position.y) * config.followGain, -maxSpeed, maxSpeed);
    local velocityX = clamp((head.pit.x - position.x) * config.followGain, -config.maxSideSpeed, config.maxSideSpeed);
    head.physics:applyRequiredForceForVelocity(Vector3(velocityX, velocityY, 0));
end

local function getDownY()
    return head.pit.floorY - config.downDepth;
end

-- Up: low (only the neck) or high (the whole body), chosen per cycle, see chooseHeight.
local function getUpY()
    return head.pit.floorY - (head.upDepth or config.upDepth);
end

-- The camera of the player shakes (0.15 light, 0.35 solid, 0.7 explosion).
local function shake(amount)
    if (nil == amount or amount <= 0) then
        return;
    end
    local camera = head.player:getCameraBehaviorFollow2DComponent();
    if (nil ~= camera) then
        camera:addShake(amount);
    end
end

local function setParticle(name, active)
    local particle = head.gameObject:getParticleFxComponentFromName(name);
    if (nil ~= particle and particle:isActivated() ~= active) then
        particle:setActivated(active);
    end
end

-- The warning at the hole: dust for a low head, fire for a high one. ParticleFxComponents of the head (offset up to the floor).
local function setWarning(active)
    if (false == active) then
        if (true == head.warningOn) then
            setParticle(config.warningLowName, false);
            setParticle(config.warningHighName, false);
        end
        head.warningOn = false;
        return;
    end
    head.warningOn = true;
    if (true == head.high) then
        setParticle(config.warningHighName, true);
    else
        setParticle(config.warningLowName, true);
    end
end

-- The pits sorted by x (the walk goes from pit to pit).
local function getPitsByX()
    local pits = {};
    for i = 1, #BRACHIO_ARENA.pits do
        pits[#pits + 1] = BRACHIO_ARENA.pits[i];
    end
    table.sort(pits, function(a, b) return a.x < b.x; end);
    return pits;
end

-- Where a walk can go from the pit of this head: a pit at least walkMinDistance away, and every pit on the way (start and target too)
-- free. Better one where the walk crosses the player. Returns the target pit and the pits of the way, or nil.
local function pickWalkTarget()
    local pits = getPitsByX();
    local startIndex = nil;
    for i = 1, #pits do
        if (pits[i] == head.pit) then
            startIndex = i;
        end
    end
    if (nil == startIndex) then
        return nil, nil;
    end
    local playerX = head.player:getPosition().x;
    local crossing = {};
    local others = {};
    for direction = -1, 1, 2 do
        local path = { head.pit };
        local index = startIndex + direction;
        while (index >= 1 and index <= #pits) do
            local pit = pits[index];
            local occupant = BRACHIO_ARENA.occupant[pit.index];
            if (nil ~= occupant and occupant ~= head.id) then
                break;
            end
            path[#path + 1] = pit;
            if (math.abs(pit.x - head.pit.x) >= config.walkMinDistance) then
                local candidate = { target = pit, path = {} };
                for k = 1, #path do
                    candidate.path[k] = path[k];
                end
                if ((playerX - head.pit.x) * (pit.x - playerX) > 0) then
                    crossing[#crossing + 1] = candidate;
                else
                    others[#others + 1] = candidate;
                end
            end
            index = index + direction;
        end
    end
    local list = crossing;
    if (0 == #list) then
        list = others;
    end
    if (0 == #list) then
        return nil, nil;
    end
    local chosen = list[math.random(1, #list)];
    return chosen.target, chosen.path;
end

-- Frees the reserved pits of the walk, except keepPit (where it stands now).
local function releaseWalkPath(keepPit)
    if (nil ~= head.walkPath and nil ~= BRACHIO_ARENA.occupant) then
        for i = 1, #head.walkPath do
            local pit = head.walkPath[i];
            if (pit ~= keepPit and BRACHIO_ARENA.occupant[pit.index] == head.id) then
                BRACHIO_ARENA.occupant[pit.index] = nil;
            end
        end
    end
    head.walkPath = nil;
    if (BRACHIO_ARENA.walkerId == head.id) then
        BRACHIO_ARENA.walkerId = nil;
    end
end

-- Low, high or walk for this cycle. In the finale always high (it hunts through the pits).
local function chooseHeight(phase)
    head.walk = false;
    if (true ~= head.finale and nil == BRACHIO_ARENA.walkerId and math.random() < (phase.walkChance or 0)) then
        local target, path = pickWalkTarget();
        if (nil ~= target) then
            head.walk = true;
            head.walkTarget = target;
            head.walkPath = path;
            BRACHIO_ARENA.walkerId = head.id;
            for i = 1, #path do
                BRACHIO_ARENA.occupant[path[i].index] = head.id;
            end
        end
    end
    head.high = true == head.walk or true == head.finale or math.random() < (phase.highChance or 0);
    if (true == head.high) then
        head.upDepth = config.highUpDepth;
    else
        head.upDepth = config.upDepth;
    end
end

local function getFinale()
    return config.finale;
end

-- Hidden below the floor: no blow counts (the cudgel could reach the top of the head through the hole).
local function updateShield()
    local headCenterY = getPosition().y + config.headCenterHeight;
    local shielded = true == head.isDead or headCenterY < head.pit.floorY + config.shieldMargin;
    if (shielded ~= head.shielded) then
        head.shielded = shielded;
        if (true == shielded) then
            ENEMY_SHIELDED[head.id] = true;
        else
            ENEMY_SHIELDED[head.id] = nil;
        end
    end
end

local function showEnergyBar(value)
    head.energyBar:setCurrentValue(value);
    -- Only with the amulet of perception, see canSeeEnemyEnergy in init.lua.
    head.energyBar:setActivated(canSeeEnemyEnergy());
    head.energyBarTimer = ENEMY_ENERGY_BAR_TIME;
end

local function changeState(state)
    head.state = state;
    head.stateTime = 0;
end

---------------------------------------------------------------------------------------------------
-- The arena: pits and fireballs, shared by all heads (BRACHIO_ARENA in init.lua)
---------------------------------------------------------------------------------------------------

-- Once per simulation run (the first head that connects): the pits and the fireballs of the scene.
local function setupArena()
    local arena = BRACHIO_ARENA;
    if (arena.headCount > 0 and nil ~= arena.pits) then
        return;
    end

    arena.pits = {};
    arena.occupant = {};
    arena.fires = {};
    arena.fightStarted = false;
    arena.chorusTimer = randomRange(config.chorusIntervalMin, config.chorusIntervalMax);
    arena.totalHeads = 0;
    arena.aliveHeads = 0;
    arena.leaderId = nil;
    arena.walkerId = nil;

    local controller = AppStateManager:getGameObjectController();
    for i = 0, 63 do
        local pitGameObject = controller:getGameObjectFromName(config.pitPrefix .. tostring(i));
        if (nil == pitGameObject) then
            break;
        end
        local position = pitGameObject:getPosition();
        arena.pits[#arena.pits + 1] = { x = position.x, floorY = position.y, index = #arena.pits + 1 };
    end

    for i = 0, 63 do
        local fireGameObject = controller:getGameObjectFromName(config.firePrefix .. tostring(i));
        if (nil == fireGameObject) then
            break;
        end
        -- Where it lies in the scene (below the level) is its park place.
        arena.fires[#arena.fires + 1] = { gameObject = fireGameObject, physics = fireGameObject:getPhysicsActiveComponent(), park = fireGameObject:getPosition(),
                                          flying = false, ownerId = nil, age = 0 };
    end

    log("[BrachioBoss] Arena: " .. tostring(#arena.pits) .. " pits, " .. tostring(#arena.fires) .. " fireballs");
end

-- The pit nearest to x (the start pit of a head, where it stands in the editor).
local function findNearestPit(x)
    local best = nil;
    local bestDistance = 1000000;
    for i = 1, #BRACHIO_ARENA.pits do
        local distance = math.abs(BRACHIO_ARENA.pits[i].x - x);
        if (distance < bestDistance) then
            bestDistance = distance;
            best = BRACHIO_ARENA.pits[i];
        end
    end
    return best;
end

-- A free pit by chance, not the one of this head (it should pop up somewhere else) and not right under the player (it would lift him).
local function pickFreePit()
    local candidates = {};
    local playerX = head.player:getPosition().x;
    for i = 1, #BRACHIO_ARENA.pits do
        local pit = BRACHIO_ARENA.pits[i];
        local occupant = BRACHIO_ARENA.occupant[pit.index];
        if ((nil == occupant or occupant == head.id) and pit ~= head.pit and math.abs(pit.x - playerX) > config.playerKeepAway) then
            candidates[#candidates + 1] = pit;
        end
    end
    if (0 == #candidates) then
        return head.pit;
    end
    return candidates[math.random(1, #candidates)];
end

-- Finale: the pit nearest to where the player will be after the warning (his speed is measured in update). Also right under him.
local function pickHuntPit()
    local predictedX = head.player:getPosition().x + (head.playerVelocityX or 0) * getFinale().leadTime;
    local best = head.pit;
    local bestDistance = 1000000;
    for i = 1, #BRACHIO_ARENA.pits do
        local pit = BRACHIO_ARENA.pits[i];
        local occupant = BRACHIO_ARENA.occupant[pit.index];
        local distance = math.abs(pit.x - predictedX);
        if ((nil == occupant or occupant == head.id) and distance < bestDistance) then
            bestDistance = distance;
            best = pit;
        end
    end
    return best;
end

local function occupyPit(pit)
    if (nil ~= head.pit and BRACHIO_ARENA.occupant[head.pit.index] == head.id) then
        BRACHIO_ARENA.occupant[head.pit.index] = nil;
    end
    head.pit = pit;
    BRACHIO_ARENA.occupant[pit.index] = head.id;
end

-- Moves the hidden head into another pit: ONE teleport, below the floor where nobody sees it. force: also into the same pit (a head that
-- is still up, see updateHidden).
local function moveToPit(pit, force)
    if (pit == head.pit and true ~= force) then
        return;
    end
    occupyPit(pit);
    head.physics:setPosition(Vector3(pit.x, getDownY(), head.z));
    head.physics:setVelocity(Vector3(0, 0, 0));
end

local function parkFire(fire)
    fire.flying = false;
    fire.ownerId = nil;
    fire.age = 0;
    fire.bounces = 0;
    fire.physics:setPosition(fire.park);
    fire.physics:setVelocity(Vector3(0, 0, 0));
end

local function findFreeFire()
    for i = 1, #BRACHIO_ARENA.fires do
        if (false == BRACHIO_ARENA.fires[i].flying) then
            return BRACHIO_ARENA.fires[i];
        end
    end
    return nil;
end

-- One fireball from 'start' along 'direction' (normalised, in the x/y plane). One teleport and one velocity, never per frame. It lives
-- lifeTime seconds (bouncing around).
local function launchFireFrom(start, direction, speed, lifeTime)
    local fire = findFreeFire();
    if (nil == fire) then
        log("[BrachioBoss] No free fireball (add more BrachioFire_<n> to the scene)");
        return;
    end
    fire.flying = true;
    fire.ownerId = head.id;
    fire.age = 0;
    fire.bounces = 0;
    fire.lifeTime = lifeTime;
    fire.velocity = direction * speed;
    fire.lastPosition = start;
    fire.physics:setPosition(start);
    fire.physics:setVelocity(fire.velocity);
end

-- One fireball from the mouth along 'direction'.
local function launchFire(direction, speed)
    launchFireFrom(getMouth() + direction * config.mouthForward, direction, speed, config.fireLifeTime);
end

-- Spits 'count' fireballs at the player's chest, fanned out by 'spread' degrees.
local function spitAt(count, spread, speed)
    local mouth = getMouth();
    local target = head.player:getPosition() + Vector3(0, config.aimHeight, 0);
    local delta = Vector3(target.x - mouth.x, target.y - mouth.y, 0);
    if (delta:length() < 0.1) then
        delta = Vector3(1, 0, 0);
    end
    local baseAngle = math.atan2(delta.y, delta.x);
    -- Not only straight: a random tilt (aimJitter degrees), and a shot flatter than aimMinSlope degrees is turned up or down to that
    -- slope, so it bounces off the floor, the ledges or the ceiling and comes in at an angle.
    baseAngle = baseAngle + math.rad(randomRange(-config.aimJitter, config.aimJitter));
    local slope = math.deg(math.atan2(math.sin(baseAngle), math.abs(math.cos(baseAngle))));
    if (math.abs(slope) < config.aimMinSlope) then
        local sign = 1;
        if (slope < 0 or (0 == slope and math.random() < 0.5)) then
            sign = -1;
        end
        local newSlope = math.rad(sign * config.aimMinSlope);
        if (math.cos(baseAngle) >= 0) then
            baseAngle = newSlope;
        else
            baseAngle = math.pi - newSlope;
        end
    end

    for i = 1, count do
        local offset = 0;
        if (count > 1) then
            offset = (i - 1 - (count - 1) * 0.5) * spread;
        end
        local angle = baseAngle + math.rad(offset);
        launchFire(Vector3(math.cos(angle), math.sin(angle), 0), speed);
    end
end

-- The fire wave of a high head: one fireball per side along the floor (groundFireHeight above it), the player jumps over it or stands on
-- a ledge. Starts groundFireOffset beside the pit, so it does not touch the own body.
local function groundFire(speed)
    local floorY = head.pit.floorY;
    for side = -1, 1, 2 do
        local start = Vector3(head.pit.x + side * config.groundFireOffset, floorY + config.groundFireHeight, config.fireZ);
        launchFireFrom(start, Vector3(side, 0, 0), speed, config.groundFireLifeTime);
    end
end

-- One fireball less while another head walks over the floor (at least one).
local function balanceCount(count)
    if (nil ~= BRACHIO_ARENA.walkerId and BRACHIO_ARENA.walkerId ~= head.id) then
        return math.max(1, count - 1);
    end
    return count;
end

-- The attack of this cycle, see the description at the top.
local function attack()
    local phase = getPhase();
    if (true == head.finale) then
        local finale = getFinale();
        groundFire(finale.groundFireSpeed);
        spitAt(finale.fireCount, finale.spread, finale.fireSpeed);
        shake(finale.attackShake);
    elseif (true == head.high) then
        groundFire(config.groundFireSpeed);
        if ((phase.highAimedCount or 0) > 0) then
            spitAt(balanceCount(phase.highAimedCount), phase.spread, phase.fireSpeed);
        end
    else
        spitAt(balanceCount(phase.fireCount), phase.spread, phase.fireSpeed);
    end
    playSound("Roar");
    -- The bang only with the shot (the warning before is the smoke/fire at the hole and a little shake).
    playSound("Rumble");
end

-- Finale: comes it up right under the player, the eruption throws him away (before the body is there, so it never lifts him).
local function eruptStrike()
    local finale = getFinale();
    local playerPosition = head.player:getPosition();
    if (math.abs(playerPosition.x - head.pit.x) > finale.eruptReach or playerPosition.y > head.pit.floorY + finale.eruptHeight) then
        return;
    end
    local eventData = {};
    eventData["enemyId"] = head.id;
    eventData["sourcePosition"] = Vector3(head.pit.x, head.pit.floorY, playerPosition.z);
    eventData["strengthFactor"] = finale.eruptStrength;
    eventData["knockbackHorizontal"] = finale.eruptKnockbackHorizontal;
    eventData["knockbackUp"] = finale.eruptKnockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

-- The velocity mirrored at the surface with the normal (x/y plane): the angle is negated, the speed stays. nil when the ball already flies
-- away from the surface (it bounced last frame and is still inside the radius).
local function reflect(velocity, normal)
    local normalX = normal.x;
    local normalY = normal.y;
    local length = math.sqrt(normalX * normalX + normalY * normalY);
    if (length < 0.001) then
        return nil;
    end
    normalX = normalX / length;
    normalY = normalY / length;
    local dot = velocity.x * normalX + velocity.y * normalY;
    if (dot >= 0) then
        return nil;
    end
    return Vector3(velocity.x - 2 * dot * normalX, velocity.y - 2 * dot * normalY, 0);
end

-- Ping pong: a ray from where the ball was last frame to fireRadius ahead of where it is now. A wall or a ledge on the way mirrors the
-- velocity. The box of the arena (fireBounds) mirrors too: the floor over the pits (open holes in the play plane), the gates, the ceiling.
-- A step longer than fireMaxStep is the teleport of the launch (the new position may come one frame late): no ray, no bounce.
local function bounceFire(fire, position)
    local step = position - fire.lastPosition;
    fire.lastPosition = position;
    if (step:length() > config.fireMaxStep) then
        return;
    end

    local velocity = fire.velocity;
    local speed = velocity:length();
    if (speed < 0.01) then
        return;
    end
    local radius = config.fireRadius;
    local bounced = nil;
    local ahead = position + velocity * (radius / speed);
    local contactData = fire.physics:getContactOnLine(position - step, ahead, config.fireBounceCategories);
    if (contactData:getHeight() < 500.0) then
        bounced = reflect(velocity, contactData:getNormal());
    end

    local newVelocity = bounced or velocity;
    local velocityX = newVelocity.x;
    local velocityY = newVelocity.y;
    local bounds = config.fireBounds;
    if ((position.x < bounds.minX + radius and velocityX < 0) or (position.x > bounds.maxX - radius and velocityX > 0)) then
        velocityX = -velocityX;
    end
    if ((position.y < bounds.minY + radius and velocityY < 0) or (position.y > bounds.maxY - radius and velocityY > 0)) then
        velocityY = -velocityY;
    end

    if (nil ~= bounced or velocityX ~= velocity.x or velocityY ~= velocity.y) then
        fire.velocity = Vector3(velocityX, velocityY, 0);
        fire.physics:setVelocity(fire.velocity);
        fire.bounces = fire.bounces + 1;
    end
end

-- Moves nothing: the fireballs fly with their velocity. Here only the bounces, the hit on the player and the end of the life time.
local function updateFires(dt)
    local playerPosition = head.player:getPosition();
    for i = 1, #BRACHIO_ARENA.fires do
        local fire = BRACHIO_ARENA.fires[i];
        if (true == fire.flying and fire.ownerId == head.id) then
            fire.age = fire.age + dt;
            local position = fire.physics:getPosition();
            local dx = math.abs(position.x - playerPosition.x);
            local dy = position.y - playerPosition.y;

            if (dx <= config.playerHalfWidth + config.fireHitRadius and dy >= -config.fireHitRadius and dy <= config.playerHeight + config.fireHitRadius) then
                local eventData = {};
                eventData["enemyId"] = head.id;
                eventData["sourcePosition"] = position;
                eventData["strengthFactor"] = config.fireStrength;
                eventData["knockbackHorizontal"] = config.fireKnockbackHorizontal;
                eventData["knockbackUp"] = config.fireKnockbackUp;
                eventData["onlyGrounded"] = false;
                AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
                parkFire(fire);
            elseif (fire.age > (fire.lifeTime or config.fireLifeTime) or fire.bounces > config.fireMaxBounces) then
                parkFire(fire);
            else
                bounceFire(fire, position);
            end
        end
    end
end

local function parkOwnFires()
    for i = 1, #BRACHIO_ARENA.fires do
        local fire = BRACHIO_ARENA.fires[i];
        if (true == fire.flying and fire.ownerId == head.id) then
            parkFire(fire);
        end
    end
end

---------------------------------------------------------------------------------------------------
-- States (run in BrachioBoss["update"])
---------------------------------------------------------------------------------------------------

local function enterHidden(extraTime)
    changeState(STATE_HIDDEN);
    setWarning(false);
    -- A walk that never started (hit or held before it walked): its reserved pits are free again.
    if (nil ~= head.walkPath) then
        releaseWalkPath(head.pit);
    end
    head.walk = false;
    if (true == head.finale) then
        local finale = getFinale();
        head.hideTimer = randomRange(finale.hideMin, finale.hideMax) + (extraTime or 0) * finale.hitHideFactor;
    else
        local phase = getPhase();
        head.hideTimer = randomRange(phase.hideMin, phase.hideMax) + (extraTime or 0);
    end
    blend(AnimationBlender.ANIM_IDLE_1, 0.3);
end

-- The last head, weak enough: the finale starts with its next rise.
local function checkFinale()
    local finale = getFinale();
    if (nil == finale or true == head.finale or true == head.finalePending or true == head.isDead) then
        return;
    end
    if (BRACHIO_ARENA.aliveHeads == 1 and head.energy <= head.profile.energy * finale.energyFactor) then
        head.finalePending = true;
        log("[BrachioBoss] Finale: " .. head.gameObject:getName() .. " breaks out");
    end
end

local function updateHidden(dt)
    driveTo(getDownY(), config.sinkSpeed);
    if (false == BRACHIO_ARENA.fightStarted) then
        return;
    end

    head.hideTimer = head.hideTimer - dt;
    if (head.hideTimer > 0) then
        return;
    end

    -- Only from the bottom of the pit: there nobody sees the teleport. Still up after stuckTeleportTime (held by something): moved anyway,
    -- a head must never stay up.
    if (getPosition().y > getDownY() + 0.3) then
        head.stuckTime = head.stuckTime + dt;
        if (head.stuckTime < config.stuckTeleportTime) then
            return;
        end
        log("[BrachioBoss] " .. head.gameObject:getName() .. " did not get down, moved to the bottom of a pit");
        moveToPit(head.pit, true);
    end
    head.stuckTime = 0;

    if (true == head.finalePending) then
        -- The break-out: the first rise of the finale comes in a free pit away from the player, with a long roar.
        head.finalePending = false;
        head.finale = true;
        head.announce = true;
        head.huntCount = 0;
        moveToPit(pickFreePit());
    elseif (true == head.finale) then
        head.huntCount = head.huntCount + 1;
        moveToPit(pickHuntPit());
    else
        moveToPit(pickFreePit());
    end
    chooseHeight(getPhase());

    changeState(STATE_WARNING);
    setWarning(true);
    if (true == head.finale) then
        shake(getFinale().warningShake);
    elseif (true == head.high) then
        shake(config.warningShakeHigh);
    else
        shake(config.warningShakeLow);
    end
end

local function getRiseSpeed()
    if (true == head.finale) then
        return getFinale().riseSpeed;
    end
    return config.riseSpeed;
end

local function updateWarning(dt)
    driveTo(getDownY(), config.sinkSpeed);
    local warningTime = config.warningTime;
    if (true == head.finale) then
        warningTime = getFinale().warningTime;
        if (true == head.announce) then
            warningTime = getFinale().announceWarningTime;
        end
    end
    if (head.stateTime < warningTime) then
        return;
    end
    setWarning(false);
    if (true == head.finale and false == head.announce) then
        eruptStrike();
    end
    changeState(STATE_RISE);
    blend(AnimationBlender.ANIM_IDLE_1, 0.2);
end

local function updateRise(dt)
    driveTo(getUpY(), getRiseSpeed());
    -- Did not get up in time (something held it, e.g. the player in the hole): no attack from inside the pit, down again.
    if (getPosition().y < getUpY() - config.upTolerance and head.stateTime > config.maxMoveTime) then
        log("[BrachioBoss] " .. head.gameObject:getName() .. " did not get up, no attack");
        changeState(STATE_SINK);
        head.sinkSpeed = config.sinkSpeed;
        head.sinkExtraHide = 0;
        head.announce = false;
        return;
    end
    if (getPosition().y >= getUpY() - 0.1 or head.stateTime > config.maxMoveTime) then
        changeState(STATE_TELEGRAPH);
        blend(AnimationBlender.ANIM_IDLE_2, 0.2);
        if (true == head.announce) then
            -- The break-out roar.
            blend(AnimationBlender.ANIM_ACTION_1, 0.15);
            playSound("Roar");
            shake(getFinale().announceShake);
        end
    end
end

local function updateTelegraph(dt)
    driveTo(getUpY(), getRiseSpeed());
    local telegraphTime = config.telegraphTime;
    if (true == head.finale) then
        telegraphTime = getFinale().telegraphTime;
        if (true == head.announce) then
            telegraphTime = getFinale().announceTime;
        end
    end
    if (head.stateTime >= telegraphTime) then
        -- Pushed down again meanwhile: no fireballs out of the pit.
        if (getPosition().y < getUpY() - config.upTolerance) then
            changeState(STATE_SINK);
            head.sinkSpeed = config.sinkSpeed;
            head.sinkExtraHide = 0;
            head.announce = false;
            return;
        end
        if (true == head.walk) then
            -- The walk instead of the fireballs: roar, turn to the side, walk.
            changeState(STATE_WALK);
            head.walkPhase = "turn";
            head.walkStun = 0;
            head.walkStrikeCooldown = 0;
            local side = 1;
            if (head.walkTarget.x < head.pit.x) then
                side = -1;
            end
            head.walkSide = side;
            head.walkYaw = side * 90;
            head.walkMaxTime = math.abs(head.walkTarget.x - head.pit.x) / config.walkSpeed + 3.0;
            moveToZ(config.walkZ);
            head.currentClip = nil;
            blend(AnimationBlender.ANIM_ACTION_1, 0.15);
            playSound("Roar");
            return;
        end
        changeState(STATE_SPIT);
        head.currentClip = nil;
        blend(AnimationBlender.ANIM_ACTION_1, 0.15);
        attack();
        head.announce = false;
    end
end

local function updateSpit(dt)
    driveTo(getUpY(), getRiseSpeed());
    if (head.stateTime >= config.spitTime) then
        changeState(STATE_EXPOSED);
        blend(AnimationBlender.ANIM_IDLE_1, 0.3);
    end
end

-- How long the head stays up after the attack. In the finale short, every restEvery hunts it is tired and stays long.
local function getExposedTime()
    if (true == head.finale) then
        local finale = getFinale();
        if (head.huntCount > 0 and 0 == head.huntCount % finale.restEvery) then
            return finale.restTime;
        end
        return finale.exposedTime;
    end
    return getPhase().exposedTime;
end

local function updateExposed(dt)
    driveTo(getUpY(), config.riseSpeed);
    if (head.stateTime >= getExposedTime()) then
        changeState(STATE_SINK);
        head.sinkSpeed = config.sinkSpeed;
        head.sinkExtraHide = 0;
    end
end

-- Holds the body at height y and moves it towards x with at most maxSpeedX (latched velocity, never setPosition). The floor of the arena
-- does not carry it (Category PitLid), the velocity holds it up.
local function holdAt(x, y, maxSpeedX)
    local position = getPosition();
    local velocityY = clamp((y - position.y) * config.followGain, -config.riseSpeed, config.riseSpeed);
    local velocityX = clamp((x - position.x) * config.followGain, -maxSpeedX, maxSpeedX);
    local velocityZ = 0;
    if (nil ~= head.zTarget) then
        -- Its plane is released: towards the new z, there the plane (Constraint Axis 0 0 1) is set again at the reached position.
        local deltaZ = head.zTarget - position.z;
        if (math.abs(deltaZ) <= config.walkZTolerance) then
            head.zTarget = nil;
            head.physics:setConstraintAxis(Vector3(0, 0, 1));
        else
            velocityZ = clamp(deltaZ * config.followGain, -config.walkZSpeed, config.walkZSpeed);
        end
    end
    head.physics:applyRequiredForceForVelocity(Vector3(velocityX, velocityY, velocityZ));
end

-- Moves it to another z (the plane is released until it is there, see holdAt).
local function moveToZ(z)
    if (math.abs(getPosition().z - z) <= config.walkZTolerance) then
        return;
    end
    head.physics:releaseConstraintAxis();
    head.zTarget = z;
end

-- The body of the walker hurts: the player inside its length (walkHitBack..walkHitFront along the walking direction, from its feet)
-- and lower than walkHitHeight above its feet. The body is in z behind the play plane, so this is checked here, not by the physics.
-- The player is thrown in the walking direction.
local function updateWalkStrike(dt)
    if (head.walkStrikeCooldown > 0) then
        head.walkStrikeCooldown = head.walkStrikeCooldown - dt;
        return;
    end
    local position = getPosition();
    local playerPosition = head.player:getPosition();
    local forward = math.sin(math.rad(head.yaw));
    local a = position.x + forward * config.walkHitBack;
    local b = position.x + forward * config.walkHitFront;
    local minX = math.min(a, b) - config.playerHalfWidth;
    local maxX = math.max(a, b) + config.playerHalfWidth;
    if (playerPosition.x < minX or playerPosition.x > maxX) then
        return;
    end
    if (playerPosition.y >= position.y + config.walkHitHeight or playerPosition.y + config.playerHeight <= position.y) then
        return;
    end
    head.walkStrikeCooldown = config.walkStrikeCooldown;
    local eventData = {};
    eventData["enemyId"] = head.id;
    eventData["sourcePosition"] = Vector3(playerPosition.x - head.walkSide, playerPosition.y, playerPosition.z);
    eventData["strengthFactor"] = config.walkStrength;
    eventData["knockbackHorizontal"] = config.walkKnockbackHorizontal;
    eventData["knockbackUp"] = config.walkKnockbackUp;
    eventData["onlyGrounded"] = false;
    AppStateManager:getScriptEventManager():queueEvent(EventType.BossStrikeEvent, eventData);
end

local function updateWalk(dt)
    local upY = getUpY();
    if (head.walkStun > 0) then
        -- A blow: it flinches a moment, then walks on.
        head.walkStun = head.walkStun - dt;
        holdAt(getPosition().x, upY, 0);
        if (head.walkStun <= 0 and "move" == head.walkPhase) then
            head.currentClip = nil;
            blend(AnimationBlender.ANIM_WALK_NORTH, 0.2);
        end
        return;
    end

    if ("turn" == head.walkPhase) then
        holdAt(head.pit.x, upY, config.maxSideSpeed);
        if (head.stateTime >= config.walkTurnTime and nil == head.zTarget) then
            head.walkPhase = "move";
            head.stateTime = 0;
            head.currentClip = nil;
            blend(AnimationBlender.ANIM_WALK_NORTH, 0.25);
        end
    elseif ("move" == head.walkPhase) then
        holdAt(head.walkTarget.x, upY, config.walkSpeed);
        updateWalkStrike(dt);
        if (math.abs(getPosition().x - head.walkTarget.x) < config.walkArriveDistance or head.stateTime > head.walkMaxTime) then
            -- Arrived: this is its pit now, the other pits of the way are free again. Turn back to the camera, then down.
            head.pit = head.walkTarget;
            BRACHIO_ARENA.occupant[head.pit.index] = head.id;
            releaseWalkPath(head.pit);
            head.walkPhase = "turnBack";
            head.walkYaw = 0;
            moveToZ(head.z);
            head.stateTime = 0;
            head.currentClip = nil;
            blend(AnimationBlender.ANIM_IDLE_1, 0.25);
        end
    else
        holdAt(head.pit.x, upY, config.maxSideSpeed);
        if (head.stateTime >= config.walkTurnTime and nil == head.zTarget) then
            head.walk = false;
            changeState(STATE_SINK);
            head.sinkSpeed = config.sinkSpeed;
            head.sinkExtraHide = 0;
        end
    end
end

local function updateSink(dt)
    driveTo(getDownY(), head.sinkSpeed);
    if (getPosition().y <= getDownY() + 0.15 or head.stateTime > config.maxMoveTime) then
        enterHidden(head.sinkExtraHide);
    end
end

local function updateDeadFirst()
    setWarning(false);
end

local function updateDead(dt)
    if (nil ~= head.walkDeadX) then
        -- Died on its walk, away from a pit: it lies down on the floor (Die), no sinking through the floor.
        holdAt(head.walkDeadX, getUpY(), config.maxSideSpeed);
        return;
    end
    driveTo(getDownY(), config.deathSinkSpeed);
end

-- Now and then all hidden heads come up at nearly the same time. Counted down by one head only (the leader).
local function updateChorus(dt)
    local arena = BRACHIO_ARENA;
    if (false == arena.fightStarted or arena.leaderId ~= head.id) then
        return;
    end
    arena.chorusTimer = arena.chorusTimer - dt;
    if (arena.chorusTimer > 0) then
        return;
    end
    arena.chorusTimer = randomRange(config.chorusIntervalMin, config.chorusIntervalMax);
    arena.chorusId = (arena.chorusId or 0) + 1;
end

local function followChorus()
    local chorusId = BRACHIO_ARENA.chorusId or 0;
    if (chorusId == head.chorusSeen) then
        return;
    end
    head.chorusSeen = chorusId;
    if (STATE_HIDDEN == head.state and false == head.finale and head.hideTimer > config.chorusSpread) then
        head.hideTimer = math.random() * config.chorusSpread;
    end
end

---------------------------------------------------------------------------------------------------
-- Life cycle
---------------------------------------------------------------------------------------------------

local function resetHead()
    head = {};
    head.state = STATE_HIDDEN;
    head.stateTime = 0;
    head.hideTimer = 0;
    head.sinkSpeed = 0;
    head.sinkExtraHide = 0;
    head.energyBarTimer = 0;
    head.isDead = false;
    head.shielded = nil;
    head.registeredClips = {};
    head.clipNames = {};
    head.currentClip = nil;
    head.chorusSeen = 0;
    head.upDepth = nil;
    head.high = false;
    head.warningOn = false;
    head.finale = false;
    head.finalePending = false;
    head.announce = false;
    head.huntCount = 0;
    head.energy = 0;
    head.lastPlayerX = nil;
    head.playerVelocityX = 0;
    head.yaw = 0;
    head.stuckTime = 0;
    head.walk = false;
    head.walkTarget = nil;
    head.walkPath = nil;
    head.walkPhase = nil;
    head.walkYaw = 0;
    head.walkSide = 1;
    head.walkStun = 0;
    head.walkStrikeCooldown = 0;
    head.walkMaxTime = 0;
    head.walkDeadX = nil;
    head.zTarget = nil;
end

-- The clips of Brachiosaurus.mesh (see Brachiosaurus.lua: hasAnimation only knows registered clips, the names come from
-- getAllAvailableAnimationNames).
local function registerAnimations()
    head.animationBlender = head.gameObject:getAnimationComponentV2():getAnimationBlender();
    local available = {};
    local clipNames = head.animationBlender:getAllAvailableAnimationNames(true);
    for key, clipName in pairs(clipNames) do
        available[clipName] = true;
    end
    local clips =
    {
        { AnimationBlender.ANIM_IDLE_1, "Idle" },
        { AnimationBlender.ANIM_IDLE_2, "Idle_2" },
        { AnimationBlender.ANIM_WALK_NORTH, "Walk" },
        { AnimationBlender.ANIM_ACTION_1, "Roar" },
        { AnimationBlender.ANIM_TAKE_DAMAGE, "Damage_Light" },
        { AnimationBlender.ANIM_DEAD_1, "Die" }
    };
    for i = 1, #clips do
        if (true == available[clips[i][2]]) then
            head.animationBlender:registerAnimation(clips[i][1], clips[i][2]);
            head.registeredClips[clips[i][1]] = true;
            head.clipNames[clips[i][1]] = clips[i][2];
        else
            log("[BrachioBoss] Clip missing in the skeleton: " .. clips[i][2]);
        end
    end
end

BrachioBoss["connect"] = function(gameObject)
    resetHead();
    config = BRACHIO_BOSS;

    head.gameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    head.id = head.gameObject:getId();
    head.profile = getEnemyProfile(head.gameObject:getTagName());
    head.player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    head.physics = head.gameObject:getPhysicsActiveComponent();
    head.z = head.gameObject:getPosition().z;

    setupArena();
    local arena = BRACHIO_ARENA;
    arena.heads[head.id] = true;
    arena.headCount = arena.headCount + 1;
    arena.totalHeads = arena.totalHeads + 1;
    arena.aliveHeads = arena.aliveHeads + 1;
    if (nil == arena.leaderId) then
        arena.leaderId = head.id;
    end

    local startPit = findNearestPit(head.gameObject:getPosition().x);
    if (nil == startPit) then
        log("[BrachioBoss] No pits " .. config.pitPrefix .. "<n> in the scene, " .. head.gameObject:getName() .. " does nothing");
    else
        occupyPit(startPit);
    end

    head.energy = head.profile.energy;
    head.energyBar = head.gameObject:getValueBarComponent();
    setupEnemyEnergyBar(head.energyBar, head.profile);

    registerAnimations();
    -- The first heads come up one after the other, not all at once.
    enterHidden(randomRange(config.startDelayMin, config.startDelayMax));
    ENEMY_SHIELDED[head.id] = true;
    head.shielded = true;

    head.enemyHitListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyHitEvent, BrachioBoss["onEnemyHit"]);
    head.enemyDeadListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.EnemyDeadEvent, BrachioBoss["onEnemyDead"]);
    head.fightStartListenerId = AppStateManager:getScriptEventManager():registerEventListener(EventType.BossFightStartEvent, BrachioBoss["onBossFightStart"]);
end

BrachioBoss["disconnect"] = function()
    AppStateManager:getScriptEventManager():removeEventListener(head.enemyHitListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(head.enemyDeadListenerId);
    AppStateManager:getScriptEventManager():removeEventListener(head.fightStartListenerId);

    if (nil ~= head.gameObject) then
        setWarning(false);
    end
    if (nil ~= head.id) then
        ENEMY_SHIELDED[head.id] = nil;
        local arena = BRACHIO_ARENA;
        if (true == arena.heads[head.id]) then
            arena.heads[head.id] = nil;
            arena.headCount = math.max(0, arena.headCount - 1);
            if (false == head.isDead) then
                arena.aliveHeads = math.max(0, arena.aliveHeads - 1);
            end
        end
        if (nil ~= head.pit and arena.occupant[head.pit.index] == head.id) then
            arena.occupant[head.pit.index] = nil;
        end
        releaseWalkPath(nil);
        if (arena.leaderId == head.id) then
            arena.leaderId = nil;
            for id, alive in pairs(arena.heads) do
                arena.leaderId = id;
                break;
            end
        end
        -- The last head is gone (simulation stopped or scene left): the next run sets the arena up again.
        if (0 == arena.headCount) then
            arena.pits = nil;
            arena.fires = nil;
        end
    end
    resetHead();
    config = nil;
end

BrachioBoss["update"] = function(dt)
    if (nil == head.gameObject or nil == head.pit) then
        do return end;
    end

    head.stateTime = head.stateTime + dt;

    -- The speed of the player in x (for the hunt of the finale), smoothed. Measured, so it needs no access to his physics.
    local playerX = head.player:getPosition().x;
    if (nil ~= head.lastPlayerX and dt > 0) then
        local velocityX = (playerX - head.lastPlayerX) / dt;
        head.playerVelocityX = head.playerVelocityX + (velocityX - head.playerVelocityX) * math.min(1, dt * 5);
    end
    head.lastPlayerX = playerX;

    holdFacing(dt);
    updateShield();
    updateChorus(dt);
    followChorus();
    updateFires(dt);

    if (head.energyBarTimer > 0) then
        head.energyBarTimer = head.energyBarTimer - dt;
        if (head.energyBarTimer <= 0) then
            head.energyBar:setActivated(false);
        end
    end

    if (STATE_HIDDEN == head.state) then
        checkFinale();
        updateHidden(dt);
    elseif (STATE_WARNING == head.state) then
        updateWarning(dt);
    elseif (STATE_RISE == head.state) then
        updateRise(dt);
    elseif (STATE_TELEGRAPH == head.state) then
        updateTelegraph(dt);
    elseif (STATE_SPIT == head.state) then
        updateSpit(dt);
    elseif (STATE_EXPOSED == head.state) then
        updateExposed(dt);
    elseif (STATE_WALK == head.state) then
        updateWalk(dt);
    elseif (STATE_SINK == head.state) then
        updateSink(dt);
    elseif (STATE_DEAD == head.state) then
        updateDead(dt);
    end
end

---------------------------------------------------------------------------------------------------
-- Events
---------------------------------------------------------------------------------------------------

-- Sent by BossAreaMechanics.lua when the player walks into the arena (and the boss is still alive).
BrachioBoss["onBossFightStart"] = function(eventData)
    if (nil == head.gameObject) then
        do return end;
    end
    BRACHIO_ARENA.fightStarted = true;
end

BrachioBoss["onEnemyHit"] = function(eventData)
    if (eventData["enemyId"] ~= head.id or true == head.isDead) then
        do return end;
    end

    -- A blow on the hidden head or on the neck below headOnlyHeight: nothing happens.
    if (true == eventData["blocked"]) then
        do return end;
    end

    if (nil ~= eventData["remainingEnergy"]) then
        head.energy = eventData["remainingEnergy"];
        showEnergyBar(eventData["remainingEnergy"]);
    end
    checkFinale();
    playSound("Hurt");
    -- Hit before the fight started (the player walked around the trigger): it starts now.
    BRACHIO_ARENA.fightStarted = true;

    -- On its walk: it flinches a moment and walks on (it can not go down beside a pit).
    if (STATE_WALK == head.state) then
        head.walkStun = config.walkHitStun;
        head.currentClip = nil;
        blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
        do return end;
    end

    -- Whack-a-mole: a blow on the head and it is gone at once, and stays down a bit longer.
    head.currentClip = nil;
    blend(AnimationBlender.ANIM_TAKE_DAMAGE, 0.1);
    changeState(STATE_SINK);
    head.sinkSpeed = config.hitSinkSpeed;
    head.sinkExtraHide = config.hitHideBonus;
end

BrachioBoss["onEnemyDead"] = function(eventData)
    if (eventData["enemyId"] ~= head.id or true == head.isDead) then
        do return end;
    end

    if (STATE_WALK == head.state) then
        head.walkDeadX = getPosition().x;
    end
    head.isDead = true;
    updateDeadFirst();
    ENEMY_SHIELDED[head.id] = true;
    head.shielded = true;
    changeState(STATE_DEAD);
    showEnergyBar(0);
    playSound("Death");
    parkOwnFires();

    head.currentClip = nil;
    blend(AnimationBlender.ANIM_DEAD_1, 0.15, false);

    local arena = BRACHIO_ARENA;
    releaseWalkPath(nil);
    arena.aliveHeads = math.max(0, arena.aliveHeads - 1);
    if (nil ~= head.pit and arena.occupant[head.pit.index] == head.id) then
        arena.occupant[head.pit.index] = nil;
    end
    if (arena.leaderId == head.id) then
        arena.leaderId = nil;
        for id, alive in pairs(arena.heads) do
            if (id ~= head.id) then
                arena.leaderId = id;
                break;
            end
        end
    end

    AppStateManager:getGameObjectController():deleteDelayedGameObject(head.id, head.profile.deathDeleteDelay);

    -- The last head: the gates go up, the way to the strong club under the waterfall and back (see BossAreaMechanics.lua).
    if (0 == arena.aliveHeads) then
        local areaDoors = AppStateManager:getGameObjectController():getGameObjectsFromCategory("BossAreaDoor");
        for key, areaDoor in pairs(areaDoors) do
            local areaDoorGameObject = AppStateManager:getGameObjectController():castGameObject(areaDoor);
            areaDoorGameObject:getJointSliderActuatorComponent():setLinearRate(2);
            areaDoorGameObject:getJointSliderActuatorComponent():setTargetPosition(5);
        end
    end
end
