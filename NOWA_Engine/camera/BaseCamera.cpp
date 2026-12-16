#include "NOWAPrecompiled.h"
#include "BaseCamera.h"
#include "MyGUI_InputManager.h"
#include "gameobject/GameObjectComponent.h"
#include "main/InputDeviceCore.h"
#include "modules/GraphicsModule.h"
#include "modules/InputDeviceModule.h"
#include "utilities/MathHelper.h"

namespace NOWA
{
    BaseCamera::BaseCamera(unsigned int id, Ogre::Real moveSpeed, Ogre::Real rotateSpeed, Ogre::Real smoothValue, const Ogre::Vector3& defaultDirection) :
        id(id),
        moveSpeed(moveSpeed),
        rotateSpeed(rotateSpeed),
        smoothValue(smoothValue),
        defaultDirection(defaultDirection),
        camera(nullptr),
        cameraNode(nullptr),
        physicsBody(nullptr),
        lastValue(Ogre::Vector2::ZERO),
        lastMoveValue(Ogre::Vector3::ZERO),
        firstTimeValueSet(true),
        firstTimeMoveValueSet(true),
        cameraControlLocked(false),
        moveCameraWeight(1.0f),
        rotateCameraWeight(1.0f),
        gravityDirection(Ogre::Vector3::UNIT_Y),
        currentYaw(Ogre::Radian(0.0f)),
        currentPitch(Ogre::Radian(0.0f)),
        gravityBaseOrientation(Ogre::Quaternion::IDENTITY),
        lastUpVector(Ogre::Vector3::UNIT_Y)
    {
        this->smoothValue = 0.01f;
    }

    BaseCamera::~BaseCamera()
    {
    }

    void BaseCamera::onSetData(void)
    {
        this->firstTimeValueSet = true;
        NOWA::GraphicsModule::getInstance()->removeTrackedCamera(this->camera);
    }

    void BaseCamera::onClearData(void)
    {
        this->physicsBody = nullptr;
        NOWA::GraphicsModule::getInstance()->removeTrackedCamera(this->camera);
    }

    void BaseCamera::postInitialize(Ogre::Camera* camera)
    {
        this->camera = camera;
        // this->camera->setQueryFlags(0);
    }

    void BaseCamera::reset(void)
    {
        this->firstTimeMoveValueSet = true;
        this->lastValue = Ogre::Vector2::ZERO;
        this->lastMoveValue = Ogre::Vector3::ZERO;
        this->firstTimeValueSet = true;
        this->gravityDirection = Ogre::Vector3::ZERO;
        this->physicsBody = nullptr;
    }

    void BaseCamera::snapToTarget(void)
    {
    }

    void BaseCamera::setDefaultDirection(const Ogre::Vector3& defaultDirection)
    {
        this->defaultDirection = defaultDirection;
    }

    void BaseCamera::setPhysicsBody(OgreNewt::Body* body)
    {
        this->physicsBody = body;
    }

    void BaseCamera::setGravityDirection(const Ogre::Vector3& gravityDirection)
    {
        this->gravityDirection = gravityDirection;
    }

    void BaseCamera::moveCamera(Ogre::Real dt)
    {
        if (true == cameraControlLocked)
        {
            return;
        }

        MyGUI::Widget* focusWidget = NOWA::GraphicsModule::getInstance()->getMyGUIFocusWidget();
        if (nullptr != focusWidget)
        {
            return;
        }

        Ogre::Vector3 moveValue = Ogre::Vector3::ZERO;
        bool isMoving = false;

        OIS::JoyStick* joyStick = NOWA::InputDeviceCore::getSingletonPtr()->getJoystick(0);

        if (nullptr != joyStick)
        {
            // First time, somehow from a controller an impulse is sent, ignore it, else camera is moved ab bit each time a scene is started
            if (false == this->firstTimeMoveValueSet)
            {
                Ogre::Real moveHorizontal = 0.0f; // Range is -1.f for full left to +1.f for full right
                Ogre::Real moveVertical = 0.0f;   // -1.f for full down to +1.f for full up.

                const OIS::JoyStickState& joystickState = joyStick->getJoyStickState();

                // We receive the full analog range of the axes, and so have to implement our
                // own dead zone.  This is an empirical value, since some joysticks have more
                // jitter or creep around the center point than others.  We'll use 5% of the
                // range as the dead zone, but generally you would want to give the user the
                // option to change this.
                const Ogre::Real DEAD_ZONE = 0.05f;

                moveVertical = (Ogre::Real)joystickState.mAxes[2].abs / 32767.0f;
                // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: moveHorizontal " + Ogre::StringConverter::toString(moveHorizontal));
                if (Ogre::Math::Abs(moveVertical) < DEAD_ZONE)
                {
                    isMoving = false;
                }
                else
                {
                    isMoving = true;
                }

                moveHorizontal = (Ogre::Real)joystickState.mAxes[3].abs / 32767.0f;
                // Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[DesignState]: moveVertical " + Ogre::StringConverter::toString(moveVertical));
                if (Ogre::Math::Abs(moveHorizontal) < DEAD_ZONE)
                {
                    isMoving = false;
                }
                else
                {
                    isMoving = true;
                }

                moveValue += Ogre::Vector3((this->moveSpeed * moveHorizontal), 0.0f, (this->moveSpeed * moveVertical) * this->moveCameraWeight);
            }
        }

        // Normalize movement speed by frame time
        Ogre::Real normalizedMoveSpeed = this->moveSpeed * this->moveCameraWeight;

        if (NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(NOWA_K_CAMERA_LEFT))
        {
            moveValue += Ogre::Vector3(-normalizedMoveSpeed, 0.0f, 0.0f);
            isMoving = true;
        }
        else if (NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(NOWA_K_CAMERA_RIGHT))
        {
            moveValue += Ogre::Vector3(normalizedMoveSpeed, 0.0f, 0.0f);
            isMoving = true;
        }
        if (NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(NOWA_K_CAMERA_BACKWARD))
        {
            moveValue += Ogre::Vector3(0.0f, 0.0f, normalizedMoveSpeed);
            isMoving = true;
        }
        else if (NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(NOWA_K_CAMERA_FORWARD))
        {
            moveValue += Ogre::Vector3(0.0f, 0.0f, -normalizedMoveSpeed);
            isMoving = true;
        }
        if (NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(NOWA_K_CAMERA_DOWN))
        {
            moveValue += Ogre::Vector3(0.0f, -normalizedMoveSpeed, 0.0f);
            isMoving = true;
        }
        else if (NOWA::InputDeviceCore::getSingletonPtr()->getKeyboard()->isKeyDown(NOWA_K_CAMERA_UP))
        {
            moveValue += Ogre::Vector3(0.0f, normalizedMoveSpeed, 0.0f);
            isMoving = true;
        }

        if (true == this->firstTimeMoveValueSet)
        {
            this->lastMoveValue = moveValue;
            this->firstTimeMoveValueSet = false;
        }

        // Adjust low-pass filter interpolation based on frame time
        Ogre::Real dynamicSmoothValue = this->smoothValue * dt;

        // If not moving, gradually reduce lastMoveValue to zero
        if (false == isMoving)
        {
            moveValue = Ogre::Vector3::ZERO;
            dynamicSmoothValue = this->smoothValue * dt * 1000.0f; // Faster deceleration
        }

        // Apply low-pass filter
        moveValue = NOWA::MathHelper::getInstance()->lowPassFilter(moveValue, this->lastMoveValue, dynamicSmoothValue);

        // Clamp tiny drift, but DO NOT reset the filter state in a way that prevents ramp-up
        const Ogre::Real eps2 = 1e-10f;
        if (moveValue.squaredLength() < eps2)
        {
            moveValue = Ogre::Vector3::ZERO;
            this->lastMoveValue = Ogre::Vector3::ZERO;
        }

        // Always update lastMoveValue so the filter can ramp smoothly
        this->lastMoveValue = moveValue;

        if (this->camera->getProjectionType() == Ogre::PT_ORTHOGRAPHIC)
        {
            // Orthographic: forward / backward zooms (ortho window height) and must NOT move the camera along its view axis. That changes
            // nothing in the image, but runs the scene through the near / far clip planes, so the scene seemed to jump far away.
            const Ogre::Real zoomDelta = moveValue.z;
            moveValue.z = 0.0f;

            if (0.0f != zoomDelta)
            {
                // Capture only the raw Ogre camera and plain values, never 'this'
                Ogre::Camera* camera = this->camera;
                // Relative zoom with dt: the same key press zooms the same visible amount at any window height and frame rate
                const Ogre::Real zoomFactor = std::exp(Ogre::Math::Clamp(zoomDelta * dt * 0.1f, -0.5f, 0.5f));

                auto closureFunction = [camera, zoomFactor](Ogre::Real renderDt)
                {
                    const Ogre::Real height = Ogre::Math::Clamp(camera->getOrthoWindowHeight() * zoomFactor, 1.0f, 100000.0f);
                    // Keeps the aspect ratio of the camera
                    camera->setOrthoWindowHeight(height);
                };

                // Attention: fireAndForget must be true. With false the closure is a PERSISTENT one: called from the logic thread (simulation),
                // the render thread ran the last zoom step again every frame, the view stuttered and zoomed far away.
                Ogre::String id = "BaseCamera::moveCamera_" + Ogre::StringConverter::toString(reinterpret_cast<size_t>(camera));
                NOWA::GraphicsModule::getInstance()->updateTrackedClosure(id, closureFunction, true);
            }
        }

        // Apply movement whenever we actually have something to apply
        if (moveValue != Ogre::Vector3::ZERO)
        {
            Ogre::Vector3 worldMove = this->getOrientation() * moveValue;
            Ogre::Vector3 newPosition = this->getPosition() + worldMove;

            NOWA::GraphicsModule::getInstance()->updateCameraPosition(this->camera, newPosition);
        }
    }

    void BaseCamera::rotateCamera(Ogre::Real dt, bool forJoyStick)
    {
        if (true == cameraControlLocked)
        {
            return;
        }
        Ogre::Vector2 rotationValue = Ogre::Vector2::ZERO;
        // Normalize rotation speed by frame time
        Ogre::Real normalizedRotateSpeed = this->rotateSpeed * this->rotateCameraWeight;
        bool isRotating = false;
        // Input handling remains the same
        if (false == forJoyStick)
        {
            const OIS::MouseState& ms = NOWA::InputDeviceCore::getSingletonPtr()->getMouse()->getMouseState();
            isRotating = ms.X.rel != 0 || ms.Y.rel != 0;
            if (true == isRotating)
            {
                rotationValue.x = -ms.X.rel * normalizedRotateSpeed;
                rotationValue.y = -ms.Y.rel * normalizedRotateSpeed;
            }
        }
        else
        {
            OIS::JoyStick* joyStick = NOWA::InputDeviceCore::getSingletonPtr()->getJoystick(0);
            if (nullptr != joyStick)
            {
                Ogre::Real rotateHorizontal = 0.0f;
                Ogre::Real rotateVertical = 0.0f;
                const OIS::JoyStickState& joystickState = joyStick->getJoyStickState();
                const Ogre::Real DEAD_ZONE = 0.09f;
                rotateVertical = (Ogre::Real)joystickState.mAxes[0].abs / -32767.0f;
                if (Ogre::Math::Abs(rotateVertical) < DEAD_ZONE)
                {
                    rotateVertical = 0.0f;
                    isRotating = false;
                }
                else
                {
                    isRotating = true;
                }
                rotateHorizontal = (Ogre::Real)joystickState.mAxes[1].abs / -32767.0f;
                if (Ogre::Math::Abs(rotateHorizontal) < DEAD_ZONE)
                {
                    rotateHorizontal = 0.0f;
                    isRotating = false;
                }
                else
                {
                    isRotating = true;
                }
                rotationValue.x = normalizedRotateSpeed * 10.0f * rotateHorizontal;
                rotationValue.y = normalizedRotateSpeed * 10.0f * rotateVertical;
            }
        }
        if (this->firstTimeValueSet)
        {
            this->lastValue = rotationValue;
            this->firstTimeValueSet = false;
        }

        // Adjust low-pass filter interpolation based on frame time - exact same approach as moveCamera
        Ogre::Real dynamicSmoothValue = this->smoothValue * 0.01f;

        // Ogre::Real dynamicSmoothValue = 0.001f;

        // If not rotating, gradually reduce lastValue to zero
        if (false == isRotating)
        {
            rotationValue = Ogre::Vector2::ZERO;

            // Clamp dt so load spikes (scene doing heavy calculations) can't blow up the factor.
            // 0.033 corresponds to a ~30 FPS floor for the decay calculation.
            Ogre::Real clampedDt = std::min(dt, 0.033f);
            dynamicSmoothValue = this->smoothValue * clampedDt * 1000.0f;

            // Safety net in case smoothValue itself is already large
            dynamicSmoothValue = Ogre::Math::Clamp(dynamicSmoothValue, 0.0f, 1.0f);
        }

        // Apply low-pass filter exactly as in moveCamera
        rotationValue.x = NOWA::MathHelper::getInstance()->lowPassFilter(rotationValue.x, this->lastValue.x, dynamicSmoothValue);
        rotationValue.y = NOWA::MathHelper::getInstance()->lowPassFilter(rotationValue.y, this->lastValue.y, dynamicSmoothValue);

        if (rotationValue.length() > 0.0001f)
        {
            this->lastValue = Ogre::Vector2::ZERO;
            // Create a local coordinate system based on gravity
            Ogre::Vector3 upVector = -this->gravityDirection;

            // Get current orientation - we need the camera orientation here
            Ogre::Quaternion currentOrientation = this->getOrientation();

            // Attention: yaw around up and pitch around the horizontal right vector never remove a roll. Once the camera had a roll
            // (e.g. after rotating around a rotated game object's up axis in the editor's planet mode), it kept it forever, also in the scene file.
            // So level the camera to the up vector here, but not when it is upside down or looks nearly straight up / down (over the pole stays as it was).
            // Only for world up: with the up axis of a rotated game object (planet mode) the level snapped the camera at once (e.g. 90 degrees around z).
            if (false == upVector.isZeroLength() && upVector.normalisedCopy().dotProduct(Ogre::Vector3::UNIT_Y) > 0.999f)
            {
                Ogre::Vector3 levelUp = upVector.normalisedCopy();
                Ogre::Vector3 levelForward = currentOrientation * Ogre::Vector3::NEGATIVE_UNIT_Z;
                Ogre::Vector3 levelCameraUp = currentOrientation * Ogre::Vector3::UNIT_Y;
                if (levelCameraUp.dotProduct(levelUp) > 0.0f && Ogre::Math::Abs(levelForward.dotProduct(levelUp)) < 0.98f)
                {
                    Ogre::Vector3 levelRight = levelForward.crossProduct(levelUp);
                    levelRight.normalise();
                    Ogre::Vector3 levelNewUp = levelRight.crossProduct(levelForward);
                    levelNewUp.normalise();
                    Ogre::Quaternion levelled;
                    levelled.FromAxes(levelRight, levelNewUp, -levelForward);
                    levelled.normalise();
                    currentOrientation = levelled;
                }
            }

            // Detect whether the camera is currently upside down relative to the
            // gravity-based up vector. If so, yaw input feels inverted to the user,
            // so we flip it to compensate. Use a separate local variable here -
            // rotationValue.x itself must stay unflipped, since it is stored into
            // this->lastValue below and reused as the low-pass filter history for
            // the next frame. Flipping it in place would corrupt that history and
            // make yaw cancel itself out via the filter.
            Ogre::Real yawInput = rotationValue.x;
            Ogre::Vector3 cameraUp = currentOrientation * Ogre::Vector3::UNIT_Y;
            if (cameraUp.dotProduct(upVector) < 0.0f)
            {
                yawInput = -yawInput;
            }

            // Create rotation quaternions for yaw and pitch
            Ogre::Quaternion yawRotation(Ogre::Degree(yawInput), upVector);

            // For pitch, we need the camera's right vector (perpendicular to up)
            Ogre::Vector3 rightVector = currentOrientation * Ogre::Vector3::UNIT_X;

            // Ensure right vector is perpendicular to up vector
            rightVector = rightVector - rightVector.dotProduct(upVector) * upVector;
            rightVector.normalise();

            Ogre::Quaternion pitchRotation(Ogre::Degree(rotationValue.y), rightVector);

            // --- rollRotation based on forward axis, then reset it to identity ---
            Ogre::Vector3 forwardVector = currentOrientation * (-Ogre::Vector3::UNIT_Z);
            forwardVector.normalise();

            // Create roll rotation quaternion (even though we reset it, we define it for clarity)
            Ogre::Quaternion rollRotation(Ogre::Radian(0.0f), forwardVector); // explicitly no roll

            // Combine rotations (yaw * pitch, but NO roll)
            Ogre::Quaternion newOrientation = yawRotation * pitchRotation * rollRotation * currentOrientation;

            // Use the thread-safe update method just like moveCamera does
            NOWA::GraphicsModule::getInstance()->updateCameraOrientation(this->camera, newOrientation);
        }

        this->lastValue = rotationValue;
    }

    void BaseCamera::snapToPosition(const Ogre::Vector3& position)
    {
        this->lastMoveValue = Ogre::Vector3::ZERO;
        this->lastValue = Ogre::Vector2::ZERO;
        this->firstTimeMoveValueSet = true;
        this->firstTimeValueSet = true;

        // Set directly on the camera so getPositionForViewUpdate() returns
        // the correct value immediately on the next moveCamera call.
        // This is safe here because we're on the main thread and snapToPosition
        // is only called when the simulation is stopped (editor mode).
        this->camera->setPosition(position);

        // Also write into GraphicsModule so the render thread interpolates
        // from the correct position and not from stale buffer history.
        NOWA::GraphicsModule::getInstance()->updateCameraPosition(this->camera, position);
    }

    void BaseCamera::snapToOrientation(const Ogre::Quaternion& orientation)
    {
        this->lastMoveValue = Ogre::Vector3::ZERO;
        this->lastValue = Ogre::Vector2::ZERO;
        this->firstTimeMoveValueSet = true;
        this->firstTimeValueSet = true;

        this->camera->setOrientation(orientation);

        // Now write the authoritative position — fireAndForget=true deactivates
        // the tracked entry so updateAllTransforms won't interpolate over it.
        NOWA::GraphicsModule::getInstance()->updateCameraOrientation(this->camera, orientation);
    }

    Ogre::Vector3 BaseCamera::getPosition(void)
    {
        return this->camera->getPositionForViewUpdate();
    }

    Ogre::Quaternion BaseCamera::getOrientation(void)
    {
        return this->camera->getOrientationForViewUpdate();
    }

    void BaseCamera::setMoveSpeed(Ogre::Real moveSpeed)
    {
        this->moveSpeed = moveSpeed;
    }

    void BaseCamera::setRotationSpeed(Ogre::Real rotationSpeed)
    {
        this->rotateSpeed = rotationSpeed;
    }

    unsigned int BaseCamera::getId(void) const
    {
        return this->id;
    }

    Ogre::Camera* BaseCamera::getCamera(void) const
    {
        return this->camera;
    }

    void BaseCamera::setCameraControlLocked(bool cameraControlLocked)
    {
        this->cameraControlLocked = cameraControlLocked;
    }

    bool BaseCamera::getCameraControlLocked(void) const
    {
        return this->cameraControlLocked;
    }

    void BaseCamera::setSmoothValue(Ogre::Real smoothValue)
    {
        this->smoothValue = smoothValue;
    }

    Ogre::Real BaseCamera::getSmoothValue(void) const
    {
        return this->smoothValue;
    }

}; // namespace end