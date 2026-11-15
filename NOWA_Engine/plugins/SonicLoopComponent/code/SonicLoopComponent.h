/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef SONICLOOPCOMPONENT_H
#define SONICLOOPCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace NOWA
{
    class PhysicsActiveComponent;
    class PhysicsComponent;
    class PlayerControllerJumpNRunComponent;

    /**
     * @brief		Lets the player run through a looping in sonic mode (PlayerControllerJumpNRunComponent 'Use Sonic').
     *				The looping is built FLAT, i.e. without any depth (z) offset, from two lanes, each an own game object with a physics artifact component:
     *				Lane A (the owner of this component): the floor in front of the looping and the arc up to the top.
     *				Lane B ('Other Lane Id'): the arc from the top down the other side and the floor behind the looping.
     *				Since both lanes lie in the player's plane, they cross at the bottom of the looping. This component therefore switches the collision of the lanes
     *				(the classic layer switch): while the player stands on one lane, the other one does not collide. Upside down in the looping both collide, so he can
     *				pass from one lane to the other at the top.
     *				Once the ground below the player is steeper than 'Start Angle' and he is fast enough, the component takes over the movement (the ride): the player follows the
     *				surface along his own down direction, is pressed onto it, rolled with it and gains or loses speed by gravity. Upside down and too slow, he falls off.
     * @note		Only the lanes are switched, so an enemy standing on the switched off lane falls through it while the player is near the looping.
     */
    class EXPORTED SonicLoopComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<SonicLoopComponent> SonicLoopComponentPtr;

    public:
        SonicLoopComponent();

        virtual ~SonicLoopComponent();

        /**
         * @see		Ogre::Plugin::install
         */
        virtual void install(const Ogre::NameValuePairList* options) override;

        /**
         * @see		Ogre::Plugin::initialise
         * @note		Do nothing here, because its called far to early and nothing is there of NOWA-Engine yet!
         */
        virtual void initialise() override {};

        /**
         * @see		Ogre::Plugin::shutdown
         * @note		Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void shutdown() override {};

        /**
         * @see		Ogre::Plugin::uninstall
         * @note		Do nothing here, because its called far to late and nothing is there of NOWA-Engine anymore! Use @onRemoveComponent in order to destroy something.
         */
        virtual void uninstall() override {};

        /**
         * @see		Ogre::Plugin::getName
         */
        virtual const Ogre::String& getName() const override;

        /**
         * @see		Ogre::Plugin::getAbiCookie
         */
        virtual void getAbiCookie(Ogre::AbiCookie& outAbiCookie) override;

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
         * @see		GameObjectComponent::onCloned
         */
        virtual bool onCloned(void) override;

        /**
         * @see		GameObjectComponent::onRemoveComponent
         */
        virtual void onRemoveComponent(void);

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

        /**
         * @see		GameObjectComponent::update
         */
        virtual void update(Ogre::Real dt, bool notSimulating = false) override;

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

        /**
         * @see		GameObjectComponent::isActivated
         */
        virtual bool isActivated(void) const override;

        void setPlayerId(unsigned long playerId);

        unsigned long getPlayerId(void) const;

        void setOtherLaneId(unsigned long otherLaneId);

        unsigned long getOtherLaneId(void) const;

        void setMinSpeed(Ogre::Real minSpeed);

        Ogre::Real getMinSpeed(void) const;

        void setMinOverheadSpeed(Ogre::Real minOverheadSpeed);

        Ogre::Real getMinOverheadSpeed(void) const;

        void setMaxSpeed(Ogre::Real maxSpeed);

        Ogre::Real getMaxSpeed(void) const;

        void setStartAngle(Ogre::Real startAngle);

        Ogre::Real getStartAngle(void) const;

        /**
         * @brief Sets how far (z) the player wanders in depth during one full looping, so that he follows a visible spiral looping (ProceduralPlatformComponent
         *        with depth nudge, without physics). 0 keeps him in his plane. Negative = away from the camera.
         */
        void setRideZOffset(Ogre::Real rideZOffset);

        /**
         * @brief Sets the speed the player gets at least when the ride starts (a boost, like a dash pad). 0 = off, then he only has the speed he brings along
         *        (e.g. from a drop in front of the looping).
         */
        void setEntrySpeed(Ogre::Real entrySpeed);

        Ogre::Real getEntrySpeed(void) const;

        Ogre::Real getRideZOffset(void) const;

        void setRunOutDeceleration(Ogre::Real runOutDeceleration);

        Ogre::Real getRunOutDeceleration(void) const;

        void setActivationMargin(Ogre::Real activationMargin);

        Ogre::Real getActivationMargin(void) const;

        /**
         * @brief Gets whether the player is riding through the looping at the moment.
         */
        bool isRiding(void) const;

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("SonicLoopComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "SonicLoopComponent";
        }

        /**
         * @see		GameObjectComponent::canStaticAddComponent
         */
        static bool canStaticAddComponent(GameObject* gameObject);

        /**
         * @see	GameObjectComponent::getStaticInfoText
         */
        static Ogre::String getStaticInfoText(void)
        {
            return "Usage: Lets the player run through a looping in sonic mode (PlayerControllerJumpNRunComponent 'Use Sonic' must be on). "
                   "Build the looping FLAT (no depth offset, no U nudge) from two game objects with a physics artifact component: "
                   "this game object is lane A (floor in front of the looping + arc up to the top), 'Other Lane Id' is lane B (arc from the top down the other side + floor behind the looping). "
                   "Near the looping only the lane the player stands on collides, upside down both do. "
                   "When the ground is steeper than 'Start Angle' and the player is faster than 'Min Speed', the component drives him along the surface. "
                   "Upside down and slower than 'Min Overhead Speed', he falls off. On flat ground the ride runs out with 'Run Out Deceleration' and hands the player back, "
                   "once he is not faster than his normal max speed anymore. A steep drop in front of the looping gives him the speed for it. "
                   "For a visible spiral looping: build it as own ProceduralPlatform with depth nudge and WITHOUT physics, make both lanes invisible (ghost) and set 'Ride Z Offset' "
                   "to the depth the spiral moves over one round. The player then wanders along in z during the ride and stays on the new depth afterwards.";
        }

        /**
         * @see	GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrPlayerId(void)
        {
            return "Player Id";
        }
        static const Ogre::String AttrOtherLaneId(void)
        {
            return "Other Lane Id";
        }
        static const Ogre::String AttrMinSpeed(void)
        {
            return "Min Speed";
        }
        static const Ogre::String AttrMinOverheadSpeed(void)
        {
            return "Min Overhead Speed";
        }
        static const Ogre::String AttrMaxSpeed(void)
        {
            return "Max Speed";
        }
        static const Ogre::String AttrStartAngle(void)
        {
            return "Start Angle";
        }
        static const Ogre::String AttrRunOutDeceleration(void)
        {
            return "Run Out Deceleration";
        }
        static const Ogre::String AttrRideZOffset(void)
        {
            return "Ride Z Offset";
        }
        static const Ogre::String AttrEntrySpeed(void)
        {
            return "Entry Speed";
        }
        static const Ogre::String AttrActivationMargin(void)
        {
            return "Activation Margin";
        }

    private:
        enum class RideState
        {
            IDLE,
            RIDING,
            RECOVERING
        };

        GameObject* getPlayer(void) const;

        PhysicsComponent* getLanePhysics(int lane) const;

        int getLaneOfGameObject(GameObject* gameObject) const;

        void setLaneCollidable(int lane, bool collidable);

        void restoreLanes(void);

        bool isPlayerNearLoop(PhysicsActiveComponent* playerPhysics) const;

        void startRide(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController, const Ogre::Vector3& groundNormal);

        void updateRide(Ogre::Real dt, PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController);

        void updateRecovering(Ogre::Real dt, PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController);

        void endRide(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController, bool fallOff);

        void finishRide(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController);

        void handBack(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController);

        Ogre::Real getRollError(PhysicsActiveComponent* playerPhysics, const Ogre::Vector3& targetUp) const;

        Ogre::Real getDepthVelocity(PhysicsActiveComponent* playerPhysics) const;

        void restoreConstraintAxis(PhysicsActiveComponent* playerPhysics);

    private:
        Ogre::String name;
        Variant* activated;
        Variant* playerId;
        Variant* otherLaneId;
        Variant* minSpeed;
        Variant* minOverheadSpeed;
        Variant* maxSpeed;
        Variant* startAngle;
        Variant* runOutDeceleration;
        Variant* rideZOffset;
        Variant* entrySpeed;
        Variant* activationMargin;

        RideState rideState;
        // 0 = lane A (owner), 1 = lane B, -1 = none
        int currentLane;
        bool laneCollidable[2];
        bool overhead;
        Ogre::Real rideSpeed;
        Ogre::Vector3 rideTangent;
        Ogre::Vector3 previousNormal;
        Ogre::Real desiredGap;
        Ogre::Quaternion uprightOrientation;
        Ogre::Real recoverTimer;
        unsigned int rayCategories;
        // Depth wandering (Ride Z Offset): z at the start of the ride, summed up roll of the surface normal, direction of the looping and the released plane
        Ogre::Real rideStartZ;
        Ogre::Real rideRotation;
        Ogre::Real rideDirectionSign;
        Ogre::Real rideTargetZ;
        // +1 entered from lane A (the offset is added), -1 entered from lane B (backwards through the looping, the offset is taken back)
        Ogre::Real rideZSign;
        bool constraintReleased;
        Ogre::Vector3 savedConstraintAxis;
        // The up vector joint ('ConstraintDirection') keeps the player upright and would block the roll, so it is released for the ride as well
        bool directionReleased;
        // Whether the ride was on flat ground in the last frame: losing the surface there is the end of the run out (end of a lane), not a fall
        bool lastFlatGround;
        Ogre::Vector3 savedConstraintDirection;
    };

}; // namespace end

#endif
