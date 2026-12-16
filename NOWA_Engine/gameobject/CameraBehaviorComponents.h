#ifndef CAMERA_BEHAVIOR_COMPONENTS_H
#define CAMERA_BEHAVIOR_COMPONENTS_H

#include "GameObjectComponent.h"
#include "camera/BaseCamera.h"
#include "main/Events.h"

namespace NOWA
{
    class PhysicsActiveComponent;
    class FollowCamera2D;

    class EXPORTED CameraBehaviorComponent : public GameObjectComponent
    {
    public:
        typedef boost::shared_ptr<CameraBehaviorComponent> CameraBehaviorCompPtr;

    public:
        CameraBehaviorComponent();

        virtual ~CameraBehaviorComponent();

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

        /**
         * @see		GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) = 0;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraBehaviorComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraBehaviorComponent";
        }

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Requirements: A kind of player controller component must exist.";
        }

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        virtual bool isActivated(void) const override;

        /**
         * @brief Immediately snaps the camera's transform, spring state, and occlusion
         *        cache to the target scene node's current transform, discarding all
         *        smoothing/interpolation history.
         *
         * Performs the same one-shot hard snap that onSetData() applies at initial
         * camera activation (GraphicsModule::setCameraTransform() to the target node's
         * derived position/orientation), without onSetData()'s other setup-only side
         * effects (it does not call removeTrackedCamera() and does not rebuild the
         * occlusion probe shape).
         *
         * Call this whenever the target's transform has just changed instantaneously
         * by external code -- rather than gradually through normal movement -- and
         * the camera should reflect that change immediately rather than spring-easing
         * toward it over subsequent frames. Without this, moveCamera() eases
         * internalSpringPosition and currentCollisionDistance from their prior
         * (now-stale) values toward the target's new transform, which is visible as
         * the camera lagging or appearing tilted for several frames.
         *
         * Example: UniversumComponent::requestTakeoff() sets the spaceship's
         * orientation directly via actComp->setOrientation(uprightOrient) to snap it
         * upright on liftoff. Calling snapToTarget() right after that keeps the
         * camera's spring/occlusion state consistent with the ship's new orientation
         * instead of visibly catching up to it.
         *
         * @note Resets firstSpringSample, firstOcclusionSample, hasProbedOnce, and
         *       hasFrameOrigin, and restores currentCollisionDistance to
         *       cameraSpringLength. The next moveCamera() call re-reads
         *       internalSpringPosition from the camera's just-snapped position, so no
         *       manual reset of that member is needed by the caller.
         * @warning Does nothing (and logs a warning) if sceneNode is nullptr.
         */
        virtual void snapToTarget(void) const;

        BaseCamera* getBaseCamera(void) const;

        Ogre::Camera* getCamera(void) const;

        void setCameraControlLocked(bool cameraControlLocked);

        bool getCameraControlLocked(void) const;

        /**
         * @brief Sets the camera game object id in order if this camera bevhavior shall be used for an other camera, e.g. Splitscreen.
         * @param[in] cameraGameObjectId The cameraGameObjectId to set.
         * @note: If 0 (not set), the currently active camera is used.
         */
        void setCameraGameObjectId(const unsigned long cameraGameObjectId);

        /**
         * @brief Gets the camera game object id in order if this camera bevhavior shall be used for an other camera, e.g. Splitscreen.
         * @return cameraGameObjectId The cameraGameObjectId to get
         */
        unsigned long getCameraGameObjectId(void) const;

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    protected:
        void acquireActiveCamera(void);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrCameraGameObjectId(void)
        {
            return "Camera GameObject Id";
        }

    private:
        void handleRemoveCameraBehavior(EventDataPtr eventData);

    protected:
        Variant* activated;
        Variant* cameraGameObjectId;
        BaseCamera* baseCamera;
        Ogre::Camera* activeCamera;
        Ogre::Vector3 oldPosition;
        Ogre::Quaternion oldOrientation;
        PhysicsActiveComponent* physicsActiveComponent;
    };

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class EXPORTED CameraBehaviorBaseComponent : public CameraBehaviorComponent
    {
    public:
        typedef boost::shared_ptr<CameraBehaviorBaseComponent> CameraBehaviorBaseCompPtr;

    public:
        CameraBehaviorBaseComponent();

        virtual ~CameraBehaviorBaseComponent();

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraBehaviorBaseComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraBehaviorBaseComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Requirements: A kind of player controller component must exist.";
        }

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        void setMoveSpeed(Ogre::Real moveSpeed);

        Ogre::Real getMoveSpeed(void) const;

        void setRotationSpeed(Ogre::Real rotationSpeed);

        Ogre::Real getRotationSpeed(void) const;

        void setSmoothValue(Ogre::Real smoothValue);

        Ogre::Real getSmoothValue(void) const;

    public:
        static const Ogre::String AttrMoveSpeed(void)
        {
            return "Move Speed";
        }
        static const Ogre::String AttrRotationSpeed(void)
        {
            return "Rotation Speed";
        }
        static const Ogre::String AttrSmoothValue(void)
        {
            return "Smooth Value";
        }

    private:
        Variant* moveSpeed;
        Variant* rotationSpeed;
        Variant* smoothValue;
    };

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class EXPORTED CameraBehaviorFirstPersonComponent : public CameraBehaviorComponent
    {
    public:
        typedef boost::shared_ptr<CameraBehaviorFirstPersonComponent> CameraBehaviorFirstPersonCompPtr;

    public:
        CameraBehaviorFirstPersonComponent();

        virtual ~CameraBehaviorFirstPersonComponent();

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraBehaviorFirstPersonComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraBehaviorFirstPersonComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Requirements: A kind of player controller component must exist.";
        }

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        void setSmoothValue(Ogre::Real smoothValue);

        Ogre::Real getSmoothValue(void) const;

        void setRotationSpeed(Ogre::Real rotationSpeed);

        Ogre::Real getRotationSpeed(void) const;

        void setOffsetPosition(const Ogre::Vector3& offsetPosition);

        Ogre::Vector3 getOffsetPosition(void) const;

    public:
        static const Ogre::String AttrSmoothValue(void)
        {
            return "Smooth Value";
        }
        static const Ogre::String AttrRotationSpeed(void)
        {
            return "Rotation Speed";
        }
        static const Ogre::String AttrOffsetPosition(void)
        {
            return "Offset Position";
        }

    private:
        Variant* smoothValue;
        Variant* rotationSpeed;
        Variant* offsetPosition;
    };

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class EXPORTED CameraBehaviorThirdPersonComponent : public CameraBehaviorComponent
    {
    public:
        typedef boost::shared_ptr<CameraBehaviorThirdPersonComponent> CameraBehaviorThirdPersonCompPtr;

    public:
        CameraBehaviorThirdPersonComponent();

        virtual ~CameraBehaviorThirdPersonComponent();

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraBehaviorThirdPersonComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraBehaviorThirdPersonComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Requirements: A kind of player controller component must exist. Note: If player is not in front of camera, adjust the game object's global mesh direction.";
        }

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        void setOffsetPosition(const Ogre::Vector3& offsetPosition);

        Ogre::Vector3 getOffsetPosition(void) const;

        void setLookAtOffset(const Ogre::Vector3& lookAtOffset);

        const Ogre::Vector3 getLookAtOffset(void) const;

        void setSpringForce(Ogre::Real springForce);

        Ogre::Real getSpringForce(void) const;

        void setFriction(Ogre::Real friction);

        Ogre::Real getFriction(void) const;

        void setSpringLength(Ogre::Real springLength);

        Ogre::Real getSpringLength(void) const;

    public:
        static const Ogre::String AttrOffsetPosition(void)
        {
            return "Offset Position";
        }
        static const Ogre::String AttrLookAtOffset(void)
        {
            return "Look-At Offset";
        }
        static const Ogre::String AttrSpringForce(void)
        {
            return "Spring Force";
        }
        static const Ogre::String AttrFriction(void)
        {
            return "Friction";
        }
        static const Ogre::String AttrSpringLength(void)
        {
            return "Spring Length";
        }

    private:
        Variant* offsetPosition;
        Variant* springForce;
        Variant* friction;
        Variant* springLength;
        Variant* lookAtOffset;
    };

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////

    /**
     * @see CameraBehaviorThirdPersonComponent - structurally identical, wraps
     *      ThirdPersonOcclusionCamera instead of ThirdPersonCamera and exposes the
     *      additional occlusion-cast tuning parameters as Variants. Does not inherit
     *      from CameraBehaviorThirdPersonComponent because its Variant members are
     *      private there, not protected - if that's changed, this can collapse into
     *      a small override instead of duplicating the shared properties.
     */
    class EXPORTED CameraBehaviorThirdPersonOcclusionComponent : public CameraBehaviorComponent
    {
    public:
        typedef boost::shared_ptr<CameraBehaviorThirdPersonOcclusionComponent> CameraBehaviorThirdPersonOcclusionCompPtr;

    public:
        CameraBehaviorThirdPersonOcclusionComponent();

        virtual ~CameraBehaviorThirdPersonOcclusionComponent();

        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        virtual bool postInit(void) override;

        virtual bool connect(void) override;

        virtual bool disconnect(void) override;

        virtual Ogre::String getClassName(void) const override;

        virtual Ogre::String getParentClassName(void) const override;

        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraBehaviorThirdPersonOcclusionComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraBehaviorThirdPersonOcclusionComponent";
        }

        static bool canStaticAddComponent(GameObject* gameObject);

        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        static Ogre::String getStaticInfoText(void)
        {
            return "Requirements: A kind of player controller component must exist. Note: If player is not in front of camera, adjust the game object's global mesh direction. "
                   "Additionally prevents the camera from clipping through level geometry between the player and its ideal spring position.";
        }

        virtual void actualizeValue(Variant* attribute) override;

        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        virtual void setActivated(bool activated) override;

        virtual void snapToTarget(void) const override;

        void setOffsetPosition(const Ogre::Vector3& offsetPosition);
        Ogre::Vector3 getOffsetPosition(void) const;

        void setLookAtOffset(const Ogre::Vector3& lookAtOffset);
        const Ogre::Vector3 getLookAtOffset(void) const;

        void setSpringForce(Ogre::Real springForce);
        Ogre::Real getSpringForce(void) const;

        void setFriction(Ogre::Real friction);
        Ogre::Real getFriction(void) const;

        void setSpringLength(Ogre::Real springLength);
        Ogre::Real getSpringLength(void) const;

        /**
         * @brief Sets the speed threshold above which occlusion probing (sweep + raycasts
         *        against the world) is skipped for the current frame.
         * @param[in] occlusionMaxSpeed The maximum camera-target speed, in world units per
         *        second, at which occlusion probing still runs. Above this value the probe
         *        is bypassed entirely and the occlusion distance is treated as unoccluded
         *        (desiredDistance), letting the existing release-smoothing ease the camera
         *        back out instead of reacting to a probe result.
         * @note Why this exists: at very high closing speeds (e.g. a hyperdrive jump) the
         *       sweep/raycast origin and target differ enormously from one frame to the
         *       next. Each individual probe is still geometrically correct for that one
         *       instant, but its result has no continuity with the previous frame's result
         *       - it can flip between "clear" and "something very close" every frame as the
         *       ship blows past geometry, distant render detail, or its own trailing
         *       effects. That flip-flop is exactly what triggers the hard snap branch in
         *       moveCamera() (targetDistance < currentCollisionDistance - skinMargin * 2),
         *       which bypasses the smoothing lerp entirely - producing the visible jitter.
         *       Since a single-instant probe cannot be trusted at these speeds, this
         *       threshold disables it rather than trying to filter/average unreliable
         *       results.
         * @note Speed is measured from physicsBody->getVelocity() when a physics body is
         *       set (exact, independent of dt), or falls back to a finite difference of
         *       castOrigin over dt otherwise - see moveCamera().
         * @note Default: 50.0f. Tune this above your normal flight speed and below your
         *       hyperdrive/boost speed so normal occlusion behavior is unaffected.
         */
        void setOcclusionMaxSpeed(Ogre::Real occlusionMaxSpeed);

        /**
         * @brief Gets the currently configured occlusion probing speed threshold.
         * @return The threshold in world units per second.
         */
        Ogre::Real getOcclusionMaxSpeed(void) const;

        void setProbeRadius(Ogre::Real probeRadius);
        Ogre::Real getProbeRadius(void) const;

        void setSkinMargin(Ogre::Real skinMargin);
        Ogre::Real getSkinMargin(void) const;

        void setMinDistance(Ogre::Real minDistance);
        Ogre::Real getMinDistance(void) const;

        void setReleaseSmoothValue(Ogre::Real releaseSmoothValue);
        Ogre::Real getReleaseSmoothValue(void) const;

        void setPullInSmoothValue(Ogre::Real pullInSmoothValue);
        Ogre::Real getPullInSmoothValue(void) const;

        /**
         * @brief Sets the vertical lift added to the occlusion probe's cast origin.
         * @param probeOriginLift Vertical offset in world units. If 0.0f (default),
         *        the lift is auto-derived from the target's standing height
         *        (GameObject::getSize().y * 0.281f) each time the camera activates,
         *        instead of requiring per-target manual tuning.
         */
        void setProbeOriginLift(Ogre::Real probeOriginLift);

        /**
         * @brief Gets the configured vertical probe origin lift.
         * @return The raw configured value -- 0.0f means "auto-derive from target
         *         size," not that no lift is applied; query the underlying
         *         ThirdPersonOcclusionCamera for the actually-resolved lift in use.
         */
        Ogre::Real getProbeOriginLift(void) const;

        /**
         * @brief Sets the tag name of GameObjects the occlusion probe looks through.
         * @param ignoreTagName Tag name, e.g. "Minerva" for the walkable rooms and hull of a
         *        big ship whose flight body carries this camera. Empty = nothing ignored.
         */
        void setIgnoreTagName(const Ogre::String& ignoreTagName);

        /**
         * @brief Gets the tag name of GameObjects the occlusion probe looks through.
         */
        Ogre::String getIgnoreTagName(void) const;

    public:
        static const Ogre::String AttrOffsetPosition(void)
        {
            return "Offset Position";
        }
        static const Ogre::String AttrLookAtOffset(void)
        {
            return "Look-At Offset";
        }
        static const Ogre::String AttrSpringForce(void)
        {
            return "Spring Force";
        }
        static const Ogre::String AttrFriction(void)
        {
            return "Friction";
        }
        static const Ogre::String AttrSpringLength(void)
        {
            return "Spring Length";
        }
        static const Ogre::String AttrOcclusionMaxSpeed(void)
        {
            return "Occlusion Max Speed";
        }
        static const Ogre::String AttrProbeRadius(void)
        {
            return "Probe Radius";
        }
        static const Ogre::String AttrSkinMargin(void)
        {
            return "Skin Margin";
        }
        static const Ogre::String AttrMinDistance(void)
        {
            return "Min Distance";
        }
        static const Ogre::String AttrReleaseSmoothValue(void)
        {
            return "Release Smooth Value";
        }
        static const Ogre::String AttrPullInSmoothValue(void)
        {
            return "Pull In Smooth Value";
        }
        static Ogre::String AttrProbeOriginLift(void)
        {
            return "ProbeOriginLift";
        }
        static Ogre::String AttrIgnoreTagName(void)
        {
            return "Ignore Tag Name";
        }

    private:
        Variant* offsetPosition;
        Variant* springForce;
        Variant* friction;
        Variant* springLength;
        Variant* occlusionMaxSpeed;
        Variant* lookAtOffset;
        Variant* probeRadius;
        Variant* skinMargin;
        Variant* minDistance;
        Variant* releaseSmoothValue;
        Variant* pullInSmoothValue;
        Variant* probeOriginLift;
        Variant* ignoreTagName;
    };

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class EXPORTED CameraBehaviorFollow2DComponent : public CameraBehaviorComponent
    {
    public:
        typedef boost::shared_ptr<CameraBehaviorFollow2DComponent> CameraBehaviorFollow2DCompPtr;

    public:
        CameraBehaviorFollow2DComponent();

        virtual ~CameraBehaviorFollow2DComponent();

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraBehaviorFollow2DComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraBehaviorFollow2DComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Requirements: A kind of player controller component must exist.";
        }

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        void setSmoothValue(Ogre::Real smoothValue);

        Ogre::Real getSmoothValue(void) const;

        void setOffsetPosition(const Ogre::Vector3& offsetPosition);

        Ogre::Vector3 getOffsetPosition(void) const;

        void setBorderOffset(const Ogre::Vector3& borderOffset);

        Ogre::Vector3 getBorderOffset(void) const;

        /**
         * @brief Seconds of the player's current velocity the camera leads by, per axis. 0.3 to
         *        0.4 on x reads as anticipation; y is normally 0, because leading a jump upwards
         *        makes the whole screen pump.
         */
        void setLookaheadFactor(const Ogre::Vector2& factor);

        Ogre::Vector2 getLookaheadFactor(void) const;

        /**
         * @brief Hard cap on the lead distance in meters, per axis. Without it the lead grows
         *        with the velocity and has no upper bound, so a dash throws the camera off the
         *        player entirely.
         */
        void setLookaheadMax(const Ogre::Vector2& maximum);

        Ogre::Vector2 getLookaheadMax(void) const;

        void setLookaheadSmooth(Ogre::Real smooth);

        Ogre::Real getLookaheadSmooth(void) const;

        // ── Zoom configuration ───────────────────────────────────────────────────────

        void setZoomBlendTime(Ogre::Real blendTime);

        Ogre::Real getZoomBlendTime(void) const;

        // ── Shake configuration ──────────────────────────────────────────────────────

        void setShakeMaxOffset(const Ogre::Vector2& maxOffset);

        Ogre::Vector2 getShakeMaxOffset(void) const;

        void setShakeFrequency(Ogre::Real frequency);

        Ogre::Real getShakeFrequency(void) const;

        void setShakeDecay(Ogre::Real decay);

        Ogre::Real getShakeDecay(void) const;

        // ── Edge orthographic configuration ──────────────────────────────────────────

        /**
         * @brief Morphs towards an orthographic projection while the camera is clamped against a
         *        horizontal bound and the player walks further out to the side, so a tall wall in
         *        front of the play plane can no longer swallow him.
         *
         *        OFF by default on purpose. The morph is continuous - no projection switch pops
         *        any more - but going orthographic collapses the parallax between depth layers,
         *        so every decor band in front of and behind the play plane visibly slides for the
         *        duration of the blend. Fading the occluder out instead costs nothing visually.
         */
        void setEdgeOrthographic(bool enabled);

        bool getEdgeOrthographic(void) const;

        void setEdgeOrthoBlendTime(Ogre::Real blendTime);

        Ogre::Real getEdgeOrthoBlendTime(void) const;

        /**
         * @brief Orthographic everywhere (e.g. the player switches to 2D for precise jumps), blended in and out like the edge morph.
         *        Works also when the edge morph is disabled. Runtime only, not saved with the scene.
         */
        void setForcedOrthographic(bool forced);

        bool getForcedOrthographic(void) const;

        /**
         * @brief Sets the meters the camera may go below the lower scene bound, so the floor hidden behind
         *        a HUD at the bottom of the screen (statusbar) becomes visible. Only the lower clamp moves.
         * @param[in] bottomHudMargin The extra meters, 0 = off
         */
        void setBottomHudMargin(Ogre::Real bottomHudMargin);

        Ogre::Real getBottomHudMargin(void) const;

        // ── Runtime actions, driven from Lua by game mechanics ───────────────────────

        /**
         * @brief Framing. 1.0 is the authored one, below 1 moves closer, above 1 pulls back.
         *        Scales the DISTANCE to the play plane rather than the field of view, so the
         *        perspective never breathes and only the framing changes.
         */
        void setZoom(Ogre::Real zoom, Ogre::Real blendTime);

        Ogre::Real getZoom(void) const;

        /**
         * @brief The zoom actually in effect this frame: scripted zoom times the zone the player
         *        stands in times the current punch.
         */
        Ogre::Real getAppliedZoom(void) const;

        /**
         * @brief ONE call for a hit, strength 0 to 1. Scales shake, punch zoom and hitstop
         *        together off that single number. Prefer this over the three separate calls:
         *        tuning them per call site is how a light hit ends up shaking harder than a
         *        heavy one.
         */
        void impact(Ogre::Real strength);

        void punchZoom(Ogre::Real amount, Ogre::Real duration);

        void addShake(Ogre::Real strength);

        Ogre::Real getShakeTrauma(void) const;

        void startHitstop(Ogre::Real duration);

        /**
         * @brief Holds the camera where it is until released (no follow), see FollowCamera2D::setFollowHeld.
         */
        void setFollowHeld(bool held);

        bool isFollowHeld(void) const;

        /**
         * @brief Sets the z of the play plane (walking line), see FollowCamera2D::setPlayPlaneZ.
         */
        void setPlayPlaneZ(Ogre::Real playPlaneZ);

        /**
         * @brief Adds or retunes a rectangular zone in the play plane that imposes its own zoom
         *        while the player is inside it: narrow corridors below 1, halls above 1. Takes
         *        plain scalars rather than a Vector2 pair so the call works from Lua regardless
         *        of which Ogre math types a given build registers.
         */
        void addCameraZone(const Ogre::String& zoneId, Ogre::Real minimumX, Ogre::Real minimumY, Ogre::Real maximumX, Ogre::Real maximumY, Ogre::Real zoom);

        void removeCameraZone(const Ogre::String& zoneId);

        void clearCameraZones(void);

    public:
        static const Ogre::String AttrSmoothValue(void)
        {
            return "Smooth Value";
        }
        static const Ogre::String AttrOffsetPosition(void)
        {
            return "Offset Position";
        }
        static const Ogre::String AttrBorderOffset(void)
        {
            return "Border Offset";
        }
        static Ogre::String AttrLookaheadFactor(void)
        {
            return "Lookahead Factor";
        }
        static Ogre::String AttrLookaheadMax(void)
        {
            return "Lookahead Max";
        }
        static Ogre::String AttrLookaheadSmooth(void)
        {
            return "Lookahead Smooth";
        }
        static Ogre::String AttrZoomBlendTime(void)
        {
            return "Zoom Blend Time";
        }
        static Ogre::String AttrShakeMaxOffset(void)
        {
            return "Shake Max Offset";
        }
        static Ogre::String AttrShakeFrequency(void)
        {
            return "Shake Frequency";
        }
        static Ogre::String AttrShakeDecay(void)
        {
            return "Shake Decay";
        }
        static Ogre::String AttrEdgeOrthographic(void)
        {
            return "Edge Orthographic";
        }
        static Ogre::String AttrEdgeOrthoBlendTime(void)
        {
            return "Edge Ortho Blend Time";
        }
        static Ogre::String AttrBottomHudMargin(void)
        {
            return "Bottom HUD Margin";
        }

    private:
        /**
         * @brief The behavior is created lazily in setActivated, so this returns nullptr until
         *        the component has been activated once. Everything reaching through to the camera
         *        has to cope with that - the editor calls the setters while the scene is still
         *        being built.
         */
        FollowCamera2D* getFollowCamera2D(void) const;

        /**
         * @brief Pushes every editor side tuning value into the behavior. Called from
         *        setActivated as well as from the setters, so a scene loaded before the camera
         *        existed still ends up in the same state as one tuned live in the editor.
         */
        void applyTuning(void);

    private:
        Variant* smoothValue;
        Variant* offsetPosition;
        Variant* borderOffset;
        Variant* lookaheadFactor;
        Variant* lookaheadMax;
        Variant* lookaheadSmooth;
        Variant* zoomBlendTime;
        Variant* shakeMaxOffset;
        Variant* shakeFrequency;
        Variant* shakeDecay;
        Variant* edgeOrthographic;
        Variant* edgeOrthoBlendTime;
        Variant* bottomHudMargin;
        // Runtime only (no attribute), see setForcedOrthographic. Kept here, because the FollowCamera2D is created later in setActivated.
        bool forcedOrthographic;
    };

    /////////////////////////////////////////////////////////////////////////////////////////////////////////////

    class EXPORTED CameraBehaviorZoomComponent : public CameraBehaviorComponent
    {
    public:
        typedef boost::shared_ptr<CameraBehaviorZoomComponent> CameraBehaviorZoomCompPtr;

    public:
        CameraBehaviorZoomComponent();

        virtual ~CameraBehaviorZoomComponent();

        /**
         * @see		GameObjectComponent::init
         */
        virtual bool init(rapidxml::xml_node<>*& propertyElement) override;

        /**
         * @see		GameObjectComponent::postInit
         */
        virtual bool postInit(void) override;

        /**
         * @see		GameObjectComponent::connect
         */
        virtual bool connect(void) override;

        /**
         * @see		GameObjectComponent::disconnect
         */
        virtual bool disconnect(void) override;

        /**
         * @see		GameObjectComponent::getClassName
         */
        virtual Ogre::String getClassName(void) const override;

        /**
         * @see		GameObjectComponent::getParentClassName
         */
        virtual Ogre::String getParentClassName(void) const override;

        /**
         * @see		GameObjectComponent::clone
         */
        virtual GameObjectCompPtr clone(GameObjectPtr clonedGameObjectPtr) override;

        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("CameraBehaviorZoomComponent");
        }

        static Ogre::String getStaticClassName(void)
        {
            return "CameraBehaviorZoomComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see  GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Zoom a camera for all game objects of the given category. Note: Camera position and orientation is important! Else scene could be clipped away. A good orientation value for the camera is: -80 -60 0. Requirements: Camera must be "
                   "in orthogonal mode.";
        }

        /**
         * @see		GameObjectComponent::actualizeValue
         */
        virtual void actualizeValue(Variant* attribute) override;

        /**
         * @see		GameObjectComponent::writeXML
         */
        virtual void writeXML(rapidxml::xml_node<>* propertiesXML, rapidxml::xml_document<>& doc) override;

        /**
         * @see		GameObjectComponent::setActivated
         */
        virtual void setActivated(bool activated) override;

        void setCategory(const Ogre::String& category);

        Ogre::String getCategory(void) const;

        void setSmoothValue(Ogre::Real smoothValue);

        Ogre::Real getSmoothValue(void) const;

        void setGrowMultiplicator(Ogre::Real growMultiplicator);

        Ogre::Real getGrowMultiplicator(void) const;

    public:
        static const Ogre::String AttrCategory(void)
        {
            return "Category";
        }
        static const Ogre::String AttrSmoothValue(void)
        {
            return "Smooth Value";
        }
        static const Ogre::String AttrGrowMultiplicator(void)
        {
            return "Grow Multiplicator";
        }

    private:
        Variant* category;
        Variant* smoothValue;
        Variant* growMultiplicator;
    };

}; // namespace end

#endif