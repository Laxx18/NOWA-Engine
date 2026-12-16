module("FutureFighterJet_0", package.seeall);
-- Scene: Scene1

require("init");

-- =========================================================================
--  Components
-- =========================================================================

local go            = nil
local inputDeviceComp = nil;
local physComp      = nil
local particleComp  = nil
local soundComp     = nil
local attribComp    = nil
local universumComp = nil

-- =========================================================================
--  Flight tuning
-- =========================================================================

local THRUST_SPEED     = 80.0
local BOOST_SPEED      = 180.0
local BRAKE_SPEED      = 0.0
local JUMP_BOOST_SPEED = 1000.0

local PITCH_RATE       = 1.2
local YAW_RATE         = 1.4
local ROLL_RATE        = 2.0

local MAX_BANK_ANGLE = 0.44
local BANK_RATE      = 1.6
local BANK_RETURN    = 2.5

local THRUST_SMOOTH  = 8.0
-- Low pass for the steering (pitch, yaw, roll): 1/s, smaller = softer. At 4 the turn rate reaches ~63 % after 0.25 s and fades out the same way,
-- so the universe does not start or stop turning abruptly in the inverse free flight.
local STEER_SMOOTH   = 4.0

local SOUND_PITCH_IDLE  = 0.55
local SOUND_PITCH_MAX   = 1.80
local SOUND_PITCH_BOOST = 2.50

-- =========================================================================
--  Runtime state
-- =========================================================================

local boostActive     = false
local boostBlurActive = false
local smoothSpeed     = 0.0
local isOnPlanet      = false
local maxSpeed        = 1000.0
local currentBank     = 0.0
local smoothPitch     = 0.0
local smoothYaw       = 0.0
local smoothRoll      = 0.0

-- =========================================================================
--  Entry points
-- =========================================================================

FutureFighterJet_0 = {}

FutureFighterJet_0["connect"] = function(gameObject)

    go = AppStateManager:getGameObjectController():castGameObject(gameObject)
    AppStateManager:getGameObjectController():activatePlayerController(true, go:getId(), true)

    inputDeviceComp     = go:getInputDeviceComponent();
    physComp     = go:getPhysicsActiveComponent()
    particleComp = go:getParticleFxComponentFromIndex(0)
    soundComp    = go:getSimpleSoundComponent()
    attribComp   = go:getAttributesComponent();

    -- Universe: in inverse free flight the ship body stays still and the universe is moved around it
    universumComp = nil
    local universumGameObject = AppStateManager:getGameObjectController():getGameObjectFromId("1061997306")
    if universumGameObject ~= nil then
        universumComp = universumGameObject:getUniversumComponent()
    end

    physComp:setGravitySourceCategory("")

    maxSpeed = physComp:getMaxSpeed()
    if maxSpeed <= 0.0 then
        maxSpeed = JUMP_BOOST_SPEED
    end
    if JUMP_BOOST_SPEED > maxSpeed then
        JUMP_BOOST_SPEED = maxSpeed
    end

    if attribComp ~= nil then
       attribComp:reactOnAttributeChanged(function(attributeName, attribute)
        if attributeName == "isOnPlanet" then
            isOnPlanet = attribute:getValueBool()
            log("reactOnAttributeChanged: " .. toString(isOnPlanet));
            if isOnPlanet then
                boostActive = false
                if boostBlurActive then
                    boostBlurActive = false
                    go:getCompositorEffectRadialBlurComponent():setActivated(false)
                end
            else
                physComp:setGravity(Vector3(0, 0, 0))
            end
        end
    end)
    end

    physComp:setGravity(Vector3(0, 0, 0))

    if particleComp ~= nil then
        particleComp:setActivated(true)
    end
    if soundComp ~= nil then
        soundComp:setLoop(true)
        soundComp:setVolume(70)
        soundComp:setActivated(true)
    end

    smoothSpeed   = 0.0
    isOnPlanet    = false
    currentBank   = 0.0
    smoothPitch   = 0.0
    smoothYaw     = 0.0
    smoothRoll    = 0.0
    boostBlurActive = false
    go:getCompositorEffectRadialBlurComponent():setActivated(false)
end

FutureFighterJet_0["disconnect"] = function()
    particleComp:setActivated(false)
    soundComp:setActivated(false)
    if boostBlurActive then
        boostBlurActive = false
        go:getCompositorEffectRadialBlurComponent():setActivated(false)
    end
    physComp:setGravitySourceCategory("")
end

-- =========================================================================
--  Main flight loop
-- =========================================================================

FutureFighterJet_0["update"] = function(dt)

    if (inputDeviceComp:isDeviceLocked()) then
       return;
    end

    -- ----------------------------------------------------------------
    --  1. INPUT
    -- ----------------------------------------------------------------

    local pitchRaw = 0.0
    if inputDeviceComp:isActionDown(NOWA_A_UP)   then pitchRaw = -1.0 end
    if inputDeviceComp:isActionDown(NOWA_A_DOWN) then pitchRaw =  1.0 end

    local yawRaw = 0.0
    if inputDeviceComp:isActionDown(NOWA_A_LEFT)  then yawRaw =  1.0 end
    if inputDeviceComp:isActionDown(NOWA_A_RIGHT) then yawRaw = -1.0 end

    local steer = inputDeviceComp:getSteerAxis()
    if math.abs(steer) > 0.10 then
        yawRaw = -steer
    end

    local rollRaw = 0.0
    if inputDeviceComp:isActionDown(NOWA_A_ATTACK_1) then rollRaw = -1.0 end
    if inputDeviceComp:isActionDown(NOWA_A_ATTACK_2) then rollRaw =  1.0 end

    local actionHeld = inputDeviceComp:isActionDown(NOWA_A_ACTION)
    local runHeld    = inputDeviceComp:isActionDown(NOWA_A_RUN)
    local jumpHeld   = inputDeviceComp:isActionDown(NOWA_A_JUMP)

    -- Steering through a low pass: the input is 0 or 1, the turn rate eases in and out
    local kr = 1.0 - math.exp(-STEER_SMOOTH * dt)
    smoothPitch = smoothPitch + (pitchRaw - smoothPitch) * kr
    smoothYaw   = smoothYaw   + (yawRaw   - smoothYaw)   * kr
    smoothRoll  = smoothRoll  + (rollRaw  - smoothRoll)  * kr
    if math.abs(smoothPitch) < 0.001 then smoothPitch = 0.0 end
    if math.abs(smoothYaw)   < 0.001 then smoothYaw   = 0.0 end
    if math.abs(smoothRoll)  < 0.001 then smoothRoll  = 0.0 end

    local anyRotInput = (smoothPitch ~= 0.0) or (smoothYaw ~= 0.0) or (smoothRoll ~= 0.0)

    -- ----------------------------------------------------------------
    --  2. TARGET SPEED
    -- ----------------------------------------------------------------
    
    local targetSpeed = 0.0
    
    if jumpHeld and not isOnPlanet then
        targetSpeed = JUMP_BOOST_SPEED
        boostActive = true
        if not boostBlurActive then
            boostBlurActive = true
            go:getCompositorEffectRadialBlurComponent():setActivated(true)
        end
    elseif jumpHeld and isOnPlanet then
        -- Space still held but we are in planet proximity: treat exactly like
        -- the E-key (THRUST_SPEED) so there is no abrupt stop.
        -- This prevents Newton tunneling while keeping smooth deceleration.
        targetSpeed = THRUST_SPEED
        boostActive = false
        if boostBlurActive then
            boostBlurActive = false
            go:getCompositorEffectRadialBlurComponent():setActivated(false)
        end
    elseif actionHeld and runHeld and not isOnPlanet then
        targetSpeed = BOOST_SPEED
        boostActive = true
        if boostBlurActive then
            boostBlurActive = false
            go:getCompositorEffectRadialBlurComponent():setActivated(false)
        end
    elseif actionHeld then
        targetSpeed = THRUST_SPEED
        boostActive = false
        if boostBlurActive then
            boostBlurActive = false
            go:getCompositorEffectRadialBlurComponent():setActivated(false)
        end
    elseif runHeld then
        targetSpeed = BRAKE_SPEED
        boostActive = false
        if boostBlurActive then
            boostBlurActive = false
            go:getCompositorEffectRadialBlurComponent():setActivated(false)
        end
    else
        targetSpeed = 0.0
        boostActive = false
        if boostBlurActive then
            boostBlurActive = false
            go:getCompositorEffectRadialBlurComponent():setActivated(false)
        end
    end

    -- ----------------------------------------------------------------
    --  3. SPEED SMOOTHING + FORWARD FORCE
    -- ----------------------------------------------------------------

    local ks = 1.0 - math.exp(-THRUST_SMOOTH * dt)
    smoothSpeed = smoothSpeed + (targetSpeed - smoothSpeed) * ks

    local orient  = physComp:getOrientation()
    local forward = orient:zAxis()

    -- Inverse free flight: the ship body stays where it is, the universe moves (see UniversumComponent "Inverse Free Flight")
    local freeFlight = (universumComp ~= nil) and universumComp:isFreeFlightActive()

    -- ----------------------------------------------------------------
    --  4. AUTO-BANK STATE MACHINE
    -- ----------------------------------------------------------------

    local targetBank
    if yawRaw ~= 0.0 then
        targetBank = -yawRaw * MAX_BANK_ANGLE
    else
        targetBank = 0.0
    end

    local bankError = targetBank - currentBank
    local rate = (yawRaw ~= 0.0) and BANK_RATE or BANK_RETURN
    local maxDelta = rate * dt

    local bankDelta
    if math.abs(bankError) <= maxDelta then
        bankDelta   = bankError
        currentBank = targetBank
    else
        bankDelta   = maxDelta * (bankError > 0 and 1.0 or -1.0)
        currentBank = currentBank + bankDelta
    end

    local bankOmega = (dt > 0.0001) and (bankDelta / dt) or 0.0

    -- ----------------------------------------------------------------
    --  5. ROTATION
    -- ----------------------------------------------------------------

    local localX = orient:xAxis()
    local localZ = orient:zAxis()

    -- Yaw around the universe up axis (identity universe frame = world Y as before)
    local up = Vector3(0.0, 1.0, 0.0)
    if universumComp ~= nil then
        up = universumComp:getUniverseFrameOrientation():yAxis()
    end

    local px = localX.x * smoothPitch * PITCH_RATE
    local py = localX.y * smoothPitch * PITCH_RATE
    local pz = localX.z * smoothPitch * PITCH_RATE

    local yx = up.x * smoothYaw * YAW_RATE
    local yy = up.y * smoothYaw * YAW_RATE
    local yz = up.z * smoothYaw * YAW_RATE

    local rx = localZ.x * smoothRoll * ROLL_RATE
    local ry = localZ.y * smoothRoll * ROLL_RATE
    local rz = localZ.z * smoothRoll * ROLL_RATE

    local bx = localZ.x * bankOmega
    local by = localZ.y * bankOmega
    local bz = localZ.z * bankOmega

    local omega = Vector3(0.0, 0.0, 0.0)
    if anyRotInput or math.abs(bankOmega) > 0.001 then
        omega = Vector3(
            px + yx + rx + bx,
            py + yy + ry + by,
            pz + yz + rz + bz
        )
    end

    if freeFlight then
        -- Body stays in place, the universe gets the motion (moved by -velocity, rotated by -omega around the ship).
        -- The auto-bank is only the look of the ship in a curve: it tilts the ship body itself (around its forward axis,
        -- so the flight direction does not change) and is NOT handed to the universe, otherwise every planet tilts with it.
        local steerOmega = Vector3(0.0, 0.0, 0.0)
        if anyRotInput then
            steerOmega = Vector3(px + yx + rx, py + yy + ry, pz + yz + rz)
        end
        physComp:applyRequiredForceForVelocity(Vector3(0.0, 0.0, 0.0))
        physComp:applyOmegaForce(Vector3(bx, by, bz))
        universumComp:setShipMotion(forward * smoothSpeed, steerOmega)
    else
        physComp:applyRequiredForceForVelocity(forward * smoothSpeed)
        physComp:applyOmegaForce(omega)
    end

    -- ----------------------------------------------------------------
    --  6. EFFECTS
    -- ----------------------------------------------------------------

    if soundComp ~= nil then
        local effectiveMax = isOnPlanet and BOOST_SPEED or JUMP_BOOST_SPEED
        local pitchMax     = (jumpHeld and not isOnPlanet) and SOUND_PITCH_BOOST or SOUND_PITCH_MAX
        local speedRatio   = math.abs(smoothSpeed) / effectiveMax
        if speedRatio > 1.0 then speedRatio = 1.0 end
        soundComp:setPitch(SOUND_PITCH_IDLE + speedRatio * (pitchMax - SOUND_PITCH_IDLE))
    end

end