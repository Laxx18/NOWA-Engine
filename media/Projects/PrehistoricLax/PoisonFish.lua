module("PoisonFish", package.seeall);
-- Scene: Level40

require("init");

---------------------------------------------------------------------------------------------------
-- The poison fish of the sea of Level40 (PoisonFish.mesh, 2 bones, animation "Swim"). Put a LuaScriptComponent with this script
-- (HasCommonScript true) and an AnimationComponentV2 (AnimationName Swim, Repeat true) on every fish, plus a SimpleSoundComponent named
-- "Splash" and a ParticleFxComponent named POISON_FISH.bubbleParticleName ("Warn": template PoisonFishBubbling, Activated false,
-- Repeat false, OffsetPosition 0 <bubbleDepth> 0, see PoisonFish.particle2). No physics: the fish is only moved by this script, so it can never push or block a boat. All values are in POISON_FISH (init.lua).
--
--   Hidden   Under water and invisible. As soon as the player is within POISON_FISH.zoneHalfWidth of the place where the fish was put and
--            the pause is over, it comes up ahead of him.
--   Bubble   Still invisible, bubbleDepth under the place where it will come up: the water bubbles there (particles) for bubbleTime
--            seconds, so the player sees in time where the next one comes from (Lax 2026-12-08: "they come out of nowhere").
--   Warn     Its back shows at the surface for warnTime seconds and it wriggles (splash): the warning, now the timing counts.
--   Jump     A leap in an arc over the water. The top of the arc is where the player will be at that time (his speed is taken into account,
--            the boat carries him), peakAbovePlayer over his feet: chest height. Only a jump lets it fly past: when he ducks, the top of the
--            arc follows him down (peakWhenDucking, at most peakFollowSpeed m/s), so ducking in the boat no longer helps (Lax 2026-12-09).
--            If he is in the water, it snaps lower (peakInWater). A touch costs POISON_FISH.damage energy (hurtPlayerByPoison, PrehistoricLax.lua).
--   Dive     Splash, under water again, then the pause (interval + a random part).
--
-- Whether a common script runs one copy per game object or one shared copy, all fishes are kept in 'fishes' by id and update steps each
-- of them with dt / count of connected fishes (like Boat.lua and Water.lua).
---------------------------------------------------------------------------------------------------

local fishes = {};
local fishCount = 0;

local player = nil;
local playerController = nil;
-- Velocity of the player along X, measured from frame to frame (the boat carries him, so his physics velocity alone does not say it).
local playerVelocityX = 0;
local lastPlayerX = nil;

PoisonFish = {}

local function findPlayer()
    if (nil ~= player) then
        return true;
    end
    player = AppStateManager:getGameObjectController():getGameObjectFromName(PLAYER_NAME);
    if (nil == player) then
        return false;
    end
    playerController = player:getPlayerControllerJumpNRunComponent();
    if (nil == playerController) then
        player = nil;
        return false;
    end
    lastPlayerX = nil;
    playerVelocityX = 0;
    return true;
end

local function isPlayerDucking()
    local animationBlender = playerController:getAnimationBlender();
    if (nil == animationBlender) then
        return false;
    end
    return true == animationBlender:isAnimationActive(AnimationBlender.ANIM_DUCK);
end

local function playSplash(fish)
    if (nil == fish.splash) then
        return;
    end
    fish.splash:setActivated(false);
    fish.splash:setActivated(true);
end

local function setFishPosition(fish, x, y)
    fish.gameObject:getSceneNode():setPosition(Vector3(x, y, fish.z));
end

-- Nose along the flight: turned to the side it swims to (yaw) and tilted up or down by the slope of the arc (pitch).
-- The mesh looks along +Z (DefaultDirection 0 0 1).
local function setFishHeading(fish, velocityX, velocityY)
    local yaw = math.pi * 0.5;
    if (velocityX < 0) then
        yaw = -math.pi * 0.5;
    end
    local pitch = math.atan(velocityY / math.max(0.01, math.abs(velocityX)));
    local orientation = Quaternion(Radian(yaw), Vector3(0, 1, 0)) * Quaternion(Radian(-pitch), Vector3(1, 0, 0));
    fish.gameObject:getSceneNode():setOrientation(orientation);
end

local function hide(fish)
    fish.state = "Hidden";
    fish.timer = POISON_FISH.interval + math.random() * POISON_FISH.intervalRandom;
    fish.gameObject:setVisible(false);
    setFishPosition(fish, fish.homeX, POISON_FISH.waterY - 2.0);
end

-- Where the player will be in 'time' seconds (along X).
local function predictPlayerX(time)
    return player:getPosition().x + playerVelocityX * time;
end

local function setBubbles(fish, active)
    if (nil == fish.bubbles) then
        return;
    end
    fish.bubbles:setActivated(false);
    if (true == active) then
        fish.bubbles:setActivated(true);
    end
end

-- The place where it will come up is chosen now, when the water starts to bubble: ahead of the player, where he will be when the fish
-- is at the top of its leap (bubbleTime + warnTime + half the jump from now).
local function startBubble(fish)
    local playerX = player:getPosition().x;
    -- It comes up ahead of him (in the direction he travels), else from the side of its home.
    local side = 1.0;
    if (playerVelocityX < -0.3) then
        side = -1.0;
    elseif (playerVelocityX <= 0.3 and fish.homeX < playerX) then
        side = -1.0;
    end
    local meetX = predictPlayerX(POISON_FISH.bubbleTime + POISON_FISH.warnTime + POISON_FISH.jumpTime * 0.5);
    fish.startX = meetX + side * POISON_FISH.jumpLength * 0.5;
    fish.side = side;
    fish.state = "Bubble";
    fish.timer = POISON_FISH.bubbleTime;
    -- Pitch 0, so the particle offset (0 bubbleDepth 0) points straight up to the surface.
    setFishHeading(fish, -side, 0);
    setFishPosition(fish, fish.startX, POISON_FISH.waterY - POISON_FISH.bubbleDepth);
    setBubbles(fish, true);
end

local function startWarn(fish)
    fish.state = "Warn";
    fish.timer = POISON_FISH.warnTime;
    fish.gameObject:setVisible(true);
    setFishPosition(fish, fish.startX, POISON_FISH.waterY - 0.15);
    setFishHeading(fish, -fish.side, 0);
    playSplash(fish);
end

-- The top of the arc for the player with his feet at feetY: chest height, lower in the water and when he ducks.
-- Never lower than minPeakAboveWater over the surface, never higher than maxPeak over the water.
local function getPeakY(feetY)
    local peakY = feetY + POISON_FISH.peakAbovePlayer;
    if (feetY < POISON_FISH.waterY - 0.3) then
        peakY = feetY + POISON_FISH.peakInWater;
    elseif (true == isPlayerDucking()) then
        peakY = feetY + POISON_FISH.peakWhenDucking;
    end
    return math.max(POISON_FISH.waterY + POISON_FISH.minPeakAboveWater, math.min(POISON_FISH.waterY + POISON_FISH.maxPeak, peakY));
end

local function startJump(fish)
    local feetY = player:getPosition().y;
    local meetX = predictPlayerX(POISON_FISH.jumpTime * 0.5);
    fish.endX = meetX + (meetX - fish.startX);
    fish.baseY = POISON_FISH.waterY - 0.6;
    -- The feet at the start of the leap: a jump of the player lets it fly below him, only ducking is followed (updateFish).
    fish.feetY = feetY;
    fish.peakY = getPeakY(feetY);
    fish.state = "Jump";
    fish.timer = 0;
    fish.hasHit = false;
    setBubbles(fish, false);
    playSplash(fish);
end

-- true, if the fish at x, y touches the player (his body is a column from his feet up to his height, half as high when ducking).
local function touchesPlayer(x, y)
    local position = player:getPosition();
    if (math.abs(x - position.x) > POISON_FISH.hitHalfWidth) then
        return false;
    end
    local height = POISON_FISH.playerHeight;
    if (true == isPlayerDucking()) then
        height = POISON_FISH.playerDuckHeight;
    end
    return y > position.y - POISON_FISH.hitRadius and y < position.y + height + POISON_FISH.hitRadius;
end

local function updateFish(fish, dt)
    local playerX = player:getPosition().x;

    if ("Hidden" == fish.state) then
        fish.timer = fish.timer - dt;
        if (fish.timer <= 0 and math.abs(playerX - fish.homeX) <= POISON_FISH.zoneHalfWidth) then
            startBubble(fish);
        end
        return;
    end

    if ("Bubble" == fish.state) then
        fish.timer = fish.timer - dt;
        if (fish.timer <= 0) then
            startWarn(fish);
        end
        return;
    end

    if ("Warn" == fish.state) then
        fish.timer = fish.timer - dt;
        -- Wriggling at the surface
        local wobble = math.sin(fish.timer * 25.0) * 0.06;
        setFishPosition(fish, fish.startX, POISON_FISH.waterY - 0.15 + wobble);
        if (fish.timer <= 0) then
            startJump(fish);
        end
        return;
    end

    if ("Jump" == fish.state) then
        fish.timer = fish.timer + dt;
        -- Ducking (or standing up again) moves the top of the arc softly, so the fish does not jump in its flight.
        local wantedPeakY = getPeakY(fish.feetY);
        local maxStep = POISON_FISH.peakFollowSpeed * dt;
        fish.peakY = fish.peakY + math.max(-maxStep, math.min(maxStep, wantedPeakY - fish.peakY));
        local s = math.min(1.0, fish.timer / POISON_FISH.jumpTime);
        local x = fish.startX + (fish.endX - fish.startX) * s;
        local y = fish.baseY + (fish.peakY - fish.baseY) * 4.0 * s * (1.0 - s);
        setFishPosition(fish, x, y);
        local velocityX = (fish.endX - fish.startX) / POISON_FISH.jumpTime;
        local velocityY = (fish.peakY - fish.baseY) * 4.0 * (1.0 - 2.0 * s) / POISON_FISH.jumpTime;
        setFishHeading(fish, velocityX, velocityY);

        if (false == fish.hasHit and true == touchesPlayer(x, y)) then
            fish.hasHit = true;
            if (nil ~= hurtPlayerByPoison) then
                hurtPlayerByPoison(POISON_FISH.damage);
            end
        end

        if (s >= 1.0) then
            playSplash(fish);
            hide(fish);
        end
    end
end

PoisonFish["connect"] = function(gameObject)
    local fishGameObject = AppStateManager:getGameObjectController():castGameObject(gameObject);
    local fish =
    {
        id = fishGameObject:getId(),
        name = fishGameObject:getName(),
        gameObject = fishGameObject,
        homeX = fishGameObject:getPosition().x,
        homePosition = fishGameObject:getPosition(),
        homeOrientation = fishGameObject:getOrientation(),
        z = fishGameObject:getPosition().z,
        splash = fishGameObject:getSimpleSoundComponentFromName("Splash"),
        bubbles = fishGameObject:getParticleFxComponentFromName(POISON_FISH.bubbleParticleName),
        side = 1.0,
        state = "Hidden",
        timer = 0,
        startX = 0,
        endX = 0,
        baseY = 0,
        peakY = 0,
        hasHit = false
    };
    if (nil ~= fish.splash) then
        fish.splash:setActivated(false);
    end
    setBubbles(fish, false);
    if (nil == fishes[fish.id]) then
        fishCount = fishCount + 1;
    end
    fishes[fish.id] = fish;
    hide(fish);
    -- The first one comes a little earlier, but not all at once.
    fish.timer = 0.5 + math.random() * POISON_FISH.intervalRandom;
    log("[PoisonFish] " .. fish.name .. " connected at x " .. string.format("%.2f", fish.homeX) .. ", splash sound: " .. (nil ~= fish.splash and "yes" or "no")
        .. ", bubbles: " .. (nil ~= fish.bubbles and "yes" or "no"));
end

PoisonFish["disconnect"] = function()
    for id, fish in pairs(fishes) do
        setBubbles(fish, false);
        -- Back to where it was put, visible for the editor.
        fish.gameObject:getSceneNode():setPosition(fish.homePosition);
        fish.gameObject:getSceneNode():setOrientation(fish.homeOrientation);
        fish.gameObject:setVisible(true);
    end
    fishes = {};
    fishCount = 0;
    player = nil;
    playerController = nil;
    lastPlayerX = nil;
    playerVelocityX = 0;
end

PoisonFish["update"] = function(dt)
    if (0 == fishCount or false == findPlayer()) then
        do return end;
    end
    -- Every fish calls update (common script), see the header.
    local step = dt / fishCount;
    if (step > 0) then
        local playerX = player:getPosition().x;
        if (nil ~= lastPlayerX) then
            local measured = (playerX - lastPlayerX) / step;
            -- Smoothed, and a teleport (respawn) does not count.
            if (math.abs(measured) < 30.0) then
                playerVelocityX = playerVelocityX + (measured - playerVelocityX) * math.min(1.0, step * 6.0);
            end
        end
        lastPlayerX = playerX;
    end
    for id, fish in pairs(fishes) do
        updateFish(fish, step);
    end
end
