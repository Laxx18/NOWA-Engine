module("Cart", package.seeall);
-- Scene: Level23

require("init");

---------------------------------------------------------------------------------------------------
-- Rolling sound of the mine cart (LuaScriptComponent of SM_PROP_cart_01_0). Speed dependent: it starts silent and deep, volume and
-- pitch follow the speed, below CART_ROLL.minSpeed it stops. See CART_ROLL in init.lua. The cart needs a SimpleSoundComponent named
-- CART_ROLL.soundName (roll2.wav, Loop true, Activated false, FadeInFadeOut 0 0).
-- It also keeps the cart from tipping over: on the ground its turn around z follows the slope under it, see CART_TILT in init.lua.
---------------------------------------------------------------------------------------------------

local cart = nil;
local physics = nil;
local sound = nil;
local speed = 0;
local playing = false;
local lastVolume = -1;
local lastPitch = -1;
-- Tilt: the local axis that points along +x at the start, the angle between the cart and the ground at the start, the ray height at rest.
local tilt = {};

Cart = {}

local function resetTilt()
    tilt.longAxis = nil;
    tilt.angleOffset = nil;
    tilt.restHeight = nil;
    tilt.holding = false;
end

local function wrapAngle(angle)
    while (angle > math.pi) do
        angle = angle - 2 * math.pi;
    end
    while (angle < -math.pi) do
        angle = angle + 2 * math.pi;
    end
    return angle;
end

-- Its turn around z: the angle of its start x axis in the xy plane.
local function getCartAngle()
    local axis = physics:getOrientation() * tilt.longAxis;
    return math.atan2(axis.y, axis.x);
end

-- The physics turns it freely again (a zero omega holds still for one step and releases the latch).
local function releaseTilt()
    if (true == tilt.holding) then
        tilt.holding = false;
        physics:applyOmegaForce(Vector3(0, 0, 0));
    end
end

-- Formerly nothing held it: jumped on its front end it flipped forward over the front axle. Now on the ground the angle around z is driven
-- to the slope under it (angular velocity latch, applyOmegaForce, so the solver can not tip it within the steps of a frame). Velocity only,
-- never setOrientation (that would wait for the render thread every frame).
local function updateTilt()
    local d = CART_TILT.rayHalfDistance;
    local front = physics:getContactBelow2(0, Vector3(d, CART_TILT.rayUp, 0), false, CART_TILT.rayCategories, false);
    local back = physics:getContactBelow2(1, Vector3(-d, CART_TILT.rayUp, 0), false, CART_TILT.rayCategories, false);
    local frontHeight = front:getHeight();
    local backHeight = back:getHeight();
    if (frontHeight >= 500 or backHeight >= 500) then
        releaseTilt();
        do return end;
    end

    local height = (frontHeight + backHeight) * 0.5;
    -- The ground rises towards +x when the front ray is shorter.
    local groundAngle = math.atan2(backHeight - frontHeight, 2 * d);

    if (nil == tilt.restHeight) then
        -- At the start it stands as placed: that is "on the ground" and its angle to the ground (the mesh may be a bit tilted).
        tilt.restHeight = height;
        tilt.angleOffset = wrapAngle(getCartAngle() - groundAngle);
        if (math.abs(tilt.angleOffset) > 0.2) then
            tilt.angleOffset = 0;
        end
    end

    if (height > tilt.restHeight + CART_TILT.airGap) then
        releaseTilt();
        do return end;
    end

    local angleError = wrapAngle(groundAngle + tilt.angleOffset - getCartAngle());
    local omegaZ = angleError * CART_TILT.gain;
    if (omegaZ > CART_TILT.maxOmega) then
        omegaZ = CART_TILT.maxOmega;
    elseif (omegaZ < -CART_TILT.maxOmega) then
        omegaZ = -CART_TILT.maxOmega;
    end
    tilt.holding = true;
    physics:applyOmegaForce(Vector3(0, 0, omegaZ));
end

Cart["connect"] = function(gameObject)
    cart = AppStateManager:getGameObjectController():castGameObject(gameObject);
    physics = cart:getPhysicsActiveComponent();
    sound = cart:getSimpleSoundComponentFromName(CART_ROLL.soundName);
    speed = 0;
    playing = false;
    lastVolume = -1;
    lastPitch = -1;
    resetTilt();
    if (nil ~= physics) then
        tilt.longAxis = physics:getOrientation():inverse() * Vector3(1, 0, 0);
    end
    if (nil ~= sound) then
        sound:setActivated(false);
    else
        log("[Cart] " .. cart:getName() .. " has no SimpleSoundComponent named " .. CART_ROLL.soundName);
    end
end

Cart["disconnect"] = function()
    if (nil ~= sound) then
        sound:setActivated(false);
    end
    cart = nil;
    physics = nil;
    sound = nil;
    resetTilt();
end

Cart["update"] = function(dt)
    if (nil == physics) then
        do return end;
    end

    if (nil ~= tilt.longAxis) then
        updateTilt();
    end

    if (nil == sound) then
        do return end;
    end

    -- Exponential smoothing, independent of the frame rate, so bumps of the wheels do not wobble the sound
    local blend = 1.0 - math.exp(-CART_ROLL.smoothing * dt);
    speed = speed + (physics:getVelocity():length() - speed) * blend;

    if (false == playing) then
        if (speed < CART_ROLL.startSpeed) then
            do return end;
        end
        playing = true;
        lastVolume = -1;
        lastPitch = -1;
        sound:setActivated(true);
    elseif (speed < CART_ROLL.minSpeed) then
        playing = false;
        sound:setActivated(false);
        do return end;
    end

    local factor = (speed - CART_ROLL.minSpeed) / (CART_ROLL.maxSpeed - CART_ROLL.minSpeed);
    if (factor < 0) then
        factor = 0;
    elseif (factor > 1) then
        factor = 1;
    end

    -- Only when it really changed: setVolume also writes the attribute
    local volume = CART_ROLL.minVolume + (CART_ROLL.maxVolume - CART_ROLL.minVolume) * factor;
    if (math.abs(volume - lastVolume) >= 1.0) then
        lastVolume = volume;
        sound:setVolume(volume);
    end
    local pitch = CART_ROLL.minPitch + (CART_ROLL.maxPitch - CART_ROLL.minPitch) * factor;
    if (math.abs(pitch - lastPitch) >= 0.01) then
        lastPitch = pitch;
        sound:setPitch(pitch);
    end
end
