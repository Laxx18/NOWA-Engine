module("Viper_0", package.seeall);
-- Scene: Scene1

require("init");

-- The Viper on Lunos. Player.lua lets Lax get in (button "Start" next to the car) and out again (E / controller B while the car stands),
-- and sets the global ViperDriven. As long as nobody drives, no key reaches the car and the hand brake holds it.

-- Crash: speed in m/s, that is lost along the driving direction within one frame (a hit on a house, tree or wall)
local CRASH_MIN_SPEED_LOSS = 4.0;
-- Pause between two crash sounds, so that one crash with several contacts plays the sound only once
local CRASH_COOLDOWN = 0.5;
-- Half size of the Viper body (Viper.mesh), used to put the dent on the hit side
local BODY_HALF_LENGTH = 2.1;
local BODY_HALF_WIDTH = 0.95;
local BODY_IMPACT_HEIGHT = 0.6;

-- Engine sound: pitch from idle to full speed
local ENGINE_IDLE_PITCH = 0.8;
local ENGINE_MAX_PITCH = 2.0;
local ENGINE_FULL_PITCH_SPEED = 25.0;
-- Pitch follows the speed smoothly instead of jumping
local ENGINE_PITCH_RESPONSE = 6.0;

-- Brake sound only when braking at a noticeable speed
local BRAKE_SOUND_MIN_SPEED = 5.0;

-- Hand brake while nobody sits in the car, so that it does not roll away on a slope
local PARK_HAND_BRAKE = 5.5;

local viperGo = nil;
local physicsActiveVehicleComponent = nil;
local inputDeviceComp = nil;
local steerAmount = 0;

local crashDeform = nil;
local engineSound = nil;
local brakeSound = nil;
local crashSound = nil;

local lastHorizontalVelocity = Vector3(0, 0, 0);
local lastHorizontalSpeed = 0.0;
local crashCooldown = 0.0;
local enginePitch = ENGINE_IDLE_PITCH;
local braking = false;
local engineRunning = false;

-- Global ViperDriven: set by Player.lua when Lax gets in or out
local function isDriven()
    return true == _G.ViperDriven;
end

-- Velocity without the part along the car up axis (jumps and landings are no crash)
local function getHorizontalVelocity()
    local velocity = physicsActiveVehicleComponent:getVelocity();
    local up = physicsActiveVehicleComponent:getOrientation() * Vector3(0, 1, 0);
    return velocity - up * velocity:dotProduct(up);
end

local function playCrash(direction, speedLoss)
    if (crashSound ~= nil) then
        local volume = 40 + speedLoss * 4;
        if (volume > 100) then
            volume = 100;
        end
        crashSound:setVolume(volume);
        crashSound:setActivated(false);
        crashSound:setActivated(true);
    end

    if (crashDeform == nil) then
        return;
    end

    -- The dent is put on the side of the body, that points into the old driving direction (front, rear or side)
    local orientation = physicsActiveVehicleComponent:getOrientation();
    local forward = orientation * Vector3(0, 0, 1);
    local right = orientation * Vector3(1, 0, 0);
    local up = orientation * Vector3(0, 1, 0);

    local extent = BODY_HALF_LENGTH * math.abs(direction:dotProduct(forward)) + BODY_HALF_WIDTH * math.abs(direction:dotProduct(right));
    local impactPosition = physicsActiveVehicleComponent:getPosition() + up * BODY_IMPACT_HEIGHT + direction * extent;

    -- Too slow impacts are ignored by the component (Min Impact Speed)
    crashDeform:applyImpact(impactPosition, direction * -1.0, speedLoss);

    log("[Viper_0] crash speed loss: " .. tostring(speedLoss) .. " damage: " .. tostring(math.floor(crashDeform:getDamage() * 100)) .. "%");
end

local function updateCrash(dt)
    local horizontalVelocity = getHorizontalVelocity();
    local horizontalSpeed = horizontalVelocity:length();

    if (crashCooldown > 0.0) then
        crashCooldown = crashCooldown - dt;
    end

    if (lastHorizontalSpeed > CRASH_MIN_SPEED_LOSS and crashCooldown <= 0.0) then
        local lastDirection = lastHorizontalVelocity * (1.0 / lastHorizontalSpeed);
        local speedLoss = lastHorizontalSpeed - horizontalVelocity:dotProduct(lastDirection);
        if (speedLoss >= CRASH_MIN_SPEED_LOSS) then
            crashCooldown = CRASH_COOLDOWN;
            playCrash(lastDirection, speedLoss);
        end
    end

    lastHorizontalVelocity = horizontalVelocity;
    lastHorizontalSpeed = horizontalSpeed;
end

-- Engine runs only while Lax sits in the car, switched only on a change
local function updateEngineState()
    local driven = isDriven();
    if (driven == engineRunning) then
        return;
    end
    engineRunning = driven;
    if (engineSound ~= nil) then
        if (true == driven) then
            enginePitch = ENGINE_IDLE_PITCH;
            engineSound:setPitch(enginePitch);
        end
        engineSound:setActivated(driven);
    end
    if (false == driven and brakeSound ~= nil) then
        braking = false;
        brakeSound:setActivated(false);
    end
end

local function updateEngineSound(dt)
    if (engineSound == nil or false == engineRunning) then
        return;
    end

    local factor = lastHorizontalSpeed / ENGINE_FULL_PITCH_SPEED;
    if (factor > 1.0) then
        factor = 1.0;
    end

    local targetPitch = ENGINE_IDLE_PITCH + (ENGINE_MAX_PITCH - ENGINE_IDLE_PITCH) * factor;
    enginePitch = enginePitch + (targetPitch - enginePitch) * (1.0 - math.exp(-ENGINE_PITCH_RESPONSE * dt));
    engineSound:setPitch(enginePitch);
end

local function updateBrakeSound()
    if (brakeSound == nil or false == isDriven()) then
        return;
    end

    local brakeDown = inputDeviceComp:isActionDown(NOWA_A_COWER) or inputDeviceComp:isActionDown(NOWA_A_JUMP);

    if (brakeDown == true and braking == false and lastHorizontalSpeed >= BRAKE_SOUND_MIN_SPEED) then
        braking = true;
        brakeSound:setActivated(false);
        brakeSound:setActivated(true);
    elseif (braking == true and (brakeDown == false or lastHorizontalSpeed < 1.0)) then
        braking = false;
        brakeSound:setActivated(false);
    end
end

Viper_0 = {}

Viper_0["connect"] = function(gameObject)
    viperGo = AppStateManager:getGameObjectController():castGameObject(gameObject);
    physicsActiveVehicleComponent = viperGo:getPhysicsActiveVehicleComponentV2();
    inputDeviceComp = viperGo:getInputDeviceComponent();

    crashDeform = viperGo:getCrashDeformComponent();
    engineSound = viperGo:getSimpleSoundComponentFromName("Engine");
    brakeSound = viperGo:getSimpleSoundComponentFromName("Brake");
    crashSound = viperGo:getSimpleSoundComponentFromName("Crash");

    _G.ViperDriven = false;
    steerAmount = 0;
    lastHorizontalVelocity = Vector3(0, 0, 0);
    lastHorizontalSpeed = 0.0;
    crashCooldown = 0.0;
    enginePitch = ENGINE_IDLE_PITCH;
    braking = false;
    engineRunning = false;

    if (engineSound ~= nil) then
        engineSound:setActivated(false);
    end

    inputDeviceComp:setAnalogActionThreshold(0.55);
end

Viper_0["disconnect"] = function()
    _G.ViperDriven = false;
    if (engineSound ~= nil) then
        engineSound:setActivated(false);
    end
    if (brakeSound ~= nil) then
        brakeSound:setActivated(false);
    end
    crashDeform = nil;
    engineSound = nil;
    brakeSound = nil;
    crashSound = nil;
end

Viper_0["update"] = function(dt)
    updateCrash(dt);
    updateEngineState();
    updateEngineSound(dt);
    updateBrakeSound();
end

Viper_0["onSteeringAngleChanged"] = function(vehicleDrivingManipulation, dt)
    local maxAngle = 45.0 -- degrees

    local axis = 0.0;
    if (true == isDriven()) then
        -- unified analog axis from keyboard OR left stick: [-1..1]
        axis = inputDeviceComp:getSteerAxis();
    end

    if axis > 1.0 then axis = 1.0 end
    if axis < -1.0 then axis = -1.0 end

    -- Small deadzone on Lua side
    local dz = 0.10
    if math.abs(axis) < dz then
        axis = 0.0
    end

    -- Smooth steering to feel vehicle-like (not twitchy). Higher response = faster steering, lower = more stable
    local response = 10.0
    local targetAngle = -axis * maxAngle
    steerAmount = steerAmount + (targetAngle - steerAmount) * (1.0 - math.exp(-response * dt))

    vehicleDrivingManipulation:setSteerAngle(steerAmount)
end

Viper_0["onMotorForceChanged"] = function(vehicleDrivingManipulation, dt)
    if (false == isDriven()) then
        return;
    end
    if inputDeviceComp:isActionDown(NOWA_A_UP) then
        vehicleDrivingManipulation:setMotorForce(500 * 120 * dt);
    elseif inputDeviceComp:isActionDown(NOWA_A_DOWN) then
        vehicleDrivingManipulation:setMotorForce(-250 * 120 * dt);
    end
end

Viper_0["onHandBrakeChanged"] = function(vehicleDrivingManipulation, dt)
    if (false == isDriven()) then
        vehicleDrivingManipulation:setHandBrake(PARK_HAND_BRAKE);
        return;
    end
    -- Jump: Space
    if inputDeviceComp:isActionDown(NOWA_A_JUMP) then
        vehicleDrivingManipulation:setHandBrake(5.5);
    end
end

Viper_0["onBrakeChanged"] = function(vehicleDrivingManipulation, dt)
    if (false == isDriven()) then
        return;
    end
    -- Cover: x
    if inputDeviceComp:isActionDown(NOWA_A_COWER) then
        vehicleDrivingManipulation:setBrake(7.5);
    end
end
