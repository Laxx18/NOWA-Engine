/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef RIDESLIDERCOMPONENT_H
#define RIDESLIDERCOMPONENT_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

namespace NOWA
{
    class JointSliderActuatorComponent;
    class PhysicsActiveComponent;

    /**
     * @brief		A moving platform the player rides on, like in Super Mario: the slider waits at its home position (actuator position 0) until the player stands on it,
     *				then drives him to its far end, waits there until he has left it for 'Return Delay' seconds and drives back home alone.
     *				The way is set at the JointSliderActuatorComponent of the same game object: the far end is the stop distance (Min or Max Stop Distance) that is further away
     *				from 0, e.g. Min 0 / Max 111 drives 111 m along the pin, Min -112 / Max 0 drives 112 m against it. Its 'Linear Rate' is the speed of the ride.
     *				'Direction Change' and 'Repeat' of the joint must be off.
     *				Sliders with the same 'Group' never start, while another one of the group carries the player or waits at its far end.
     *				'Ping Pong': once started by the player, it drives back and forth on its own (pause 'Return Delay' at both ends) and blocks its group
     *				whenever it is not at home.
     *				'Start Running' (with 'Ping Pong'): it does not wait for the player at all, it drives back and forth from the start of the scene on.
     *				Better than a plain JointSliderActuatorComponent with 'Direction Change' and 'Repeat': the slider keeps the player carried with its own rays
     *				as well (see keepPlayerCarried), so he does not slip on it.
     *				For a compound slider (PhysicsCompoundConnectionComponent) put this component on the root, standing on any part counts.
     *				Waypoints: with 'Waypoints Count' > 0 the slider needs no joint. It drives from its start position through the waypoints (game objects, e.g. with a
     *				NodeComponent) with 'Speed', sideways, up, down, whatever the waypoints say, and back the same way with 'Return Rate'. The origin of the slider
     *				goes through the waypoints (for a ProceduralBlock its lower left corner). It is driven by velocity, never by setting the position, so its
     *				PhysicsActiveComponent must be a normal (dynamic) one with Gravity 0 0 0 and a big mass.
     */
    class EXPORTED RideSliderComponent : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<RideSliderComponent> RideSliderComponentPtr;

        enum class RideState
        {
            HOME,
            OUTBOUND,
            AWAY,
            RETURN
        };

    public:
        RideSliderComponent();

        virtual ~RideSliderComponent();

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

        void setReturnDelay(Ogre::Real returnDelay);

        Ogre::Real getReturnDelay(void) const;

        void setReturnRate(Ogre::Real returnRate);

        Ogre::Real getReturnRate(void) const;

        void setGroup(const Ogre::String& group);

        Ogre::String getGroup(void) const;

        /**
         * @brief Sets whether the slider, once started by the player, drives back and forth on its own.
         */
        void setPingPong(bool pingPong);

        bool getPingPong(void) const;

        /**
         * @brief Sets whether a 'Ping Pong' slider drives back and forth from the start of the scene on, without waiting for the player.
         */
        void setStartRunning(bool startRunning);

        bool getStartRunning(void) const;

        /**
         * @brief Sets the speed (m/s) of the ride along the waypoints. Without waypoints the 'Linear Rate' of the JointSliderActuatorComponent is used.
         */
        void setSpeed(Ogre::Real speed);

        Ogre::Real getSpeed(void) const;

        /**
         * @brief Sets the number of waypoints. 0 = the slider drives along its JointSliderActuatorComponent.
         */
        void setWaypointsCount(unsigned int waypointsCount);

        unsigned int getWaypointsCount(void) const;

        void setWaypointId(unsigned int index, unsigned long id);

        unsigned long getWaypointId(unsigned int index) const;

        /**
         * @brief Gets whether the slider waits at its home position.
         */
        bool isHome(void) const;

        /**
         * @brief Gets whether the slider drives the player to its far end at the moment.
         */
        bool isCarrying(void) const;

        /**
         * @brief Gets whether the slider blocks the other sliders of its group: it carries the player or waits at its far end.
         */
        bool isBlockingGroup(void) const;

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("RideSliderComponent");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "RideSliderComponent";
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
            return "Usage: A moving platform the player rides on. Either along a JointSliderActuatorComponent ('Direction Change' and 'Repeat' off) on the same game object, "
                   "or along waypoints ('Waypoints Count' > 0, then no joint): from its start position through the waypoints with 'Speed' and back the same way. "
                   "The slider waits at its home position until the player stands on it, then drives him to its far end: the stop distance (Min or Max Stop Distance) "
                   "that is further away from 0, with the 'Linear Rate' of the joint. There it waits until the player has left it for 'Return Delay' seconds and drives back "
                   "with 'Return Rate'. Sliders with the same 'Group' never start while another one of the group carries the player or waits at its far end. "
                   "With 'Ping Pong' it drives back and forth on its own after the first start (pause 'Return Delay' at both ends), with 'Start Running' "
                   "from the start of the scene on, without waiting for the player. "
                   "For a compound slider put it on the root. Set the category of the slider to 'Slider' (Carrier material), so that the player is carried. "
                   "With waypoints the slider is driven by velocity: its PhysicsActiveComponent needs Gravity 0 0 0 and a big mass (e.g. 1000).";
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
        static const Ogre::String AttrReturnDelay(void)
        {
            return "Return Delay";
        }
        static const Ogre::String AttrReturnRate(void)
        {
            return "Return Rate";
        }
        static const Ogre::String AttrGroup(void)
        {
            return "Group";
        }
        static const Ogre::String AttrPingPong(void)
        {
            return "Ping Pong";
        }
        static const Ogre::String AttrStartRunning(void)
        {
            return "Start Running";
        }
        static const Ogre::String AttrSpeed(void)
        {
            return "Speed";
        }
        static const Ogre::String AttrWaypointsCount(void)
        {
            return "Waypoints Count";
        }
        static const Ogre::String AttrWaypoint(void)
        {
            return "Waypoint Id ";
        }

    private:
        GameObject* getPlayer(void) const;

        JointSliderActuatorComponent* getSliderJoint(void) const;

        bool isPartOfSlider(GameObject* gameObject) const;

        bool isPlayerOn(void) const;

        bool mayStart(void) const;

        Ogre::Real getActuatorPosition(void) const;

        Ogre::Real getFarEnd(JointSliderActuatorComponent* sliderJoint) const;

        void startOutbound(JointSliderActuatorComponent* sliderJoint);

        void startReturn(JointSliderActuatorComponent* sliderJoint);
        // Joint mode: true, once the slider has stood still along its pin for a while on its way out or back (uses offTimer)
        bool isStalled(Ogre::Real dt);

        PhysicsActiveComponent* getPhysics(void) const;

        bool isUsingWaypoints(void) const;

        void buildPath(void);

        // Drives towards the current path point, returns true, when the last point in the current direction is reached
        bool drivePath(PhysicsActiveComponent* physics, Ogre::Real dt, Ogre::Real speed);

        void updateWaypoints(Ogre::Real dt);

        // Keeps the slider at a path point against the weight of the player
        void holdAt(PhysicsActiveComponent* physics, const Ogre::Vector3& position);

        void keepPlayerCarried(void);

    private:
        Ogre::String name;
        Variant* activated;
        Variant* playerId;
        Variant* returnDelay;
        Variant* returnRate;
        Variant* group;
        Variant* pingPong;
        Variant* startRunning;
        Variant* speed;
        Variant* waypointsCount;
        std::vector<Variant*> waypoints;

        RideState rideState;
        // The player may only start the slider again after he has left it once, else he would ride straight back after an arrival
        bool armed;
        // Ping Pong: started once by the player, from then on it drives back and forth on its own
        bool pingPongRunning;
        Ogre::Real offTimer;
        Ogre::Real farEnd;
        Ogre::Real outboundRate;
        Ogre::Vector3 homePosition;
        Ogre::Vector3 pinDirection;
        // Waypoint mode: the start position followed by the positions of the waypoints, read at connect
        std::vector<Ogre::Vector3> pathPoints;
        int pathIndex;
        int pathStep;
    };

}; // namespace end

#endif
