module("Cart", package.seeall);
-- Scene: Level23

require("init");

---------------------------------------------------------------------------------------------------
-- Rolling sound of the mine cart (LuaScriptComponent of SM_PROP_cart_01_0). Speed dependent: it starts silent and deep, volume and
-- pitch follow the speed, below CART_ROLL.minSpeed it stops. See CART_ROLL in init.lua. The cart needs a SimpleSoundComponent named
-- CART_ROLL.soundName (roll2.wav, Loop true, Activated false, FadeInFadeOut 0 0).
-- Tipping over: that is no Lua anymore, the GroundAlignComponent of the cart does it in every physics step (Level23.scene).
---------------------------------------------------------------------------------------------------

local cart = nil;
local physics = nil;
local sound = nil;
local speed = 0;
local playing = false;
local lastVolume = -1;
local lastPitch = -1;

Cart = {}

Cart["connect"] = function(gameObject)
    cart = AppStateManager:getGameObjectController():castGameObject(gameObject);
    physics = cart:getPhysicsActiveComponent();
    sound = cart:getSimpleSoundComponentFromName(CART_ROLL.soundName);
    speed = 0;
    playing = false;
    lastVolume = -1;
    lastPitch = -1;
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
end

Cart["update"] = function(dt)
    if (nil == physics) then
        do return end;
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
