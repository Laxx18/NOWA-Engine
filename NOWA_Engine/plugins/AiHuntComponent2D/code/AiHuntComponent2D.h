/*
Copyright (c) 2025 Lukas Kalinowski

GPL v3
*/

#ifndef AIHUNTCOMPONENT2D_H
#define AIHUNTCOMPONENT2D_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <deque>

namespace NOWA
{
    class PhysicsActiveComponent;
    class AnimationBlenderV2;

    namespace KI
    {
        class MovingBehavior;
    }

    /**
     * @brief   Lets a 2D jump n run enemy hunt a target (usually the player).
     *
     *          The agent walks its waypoints with the AiPathFollowComponent of the same game object (patrol). As soon as it sees the
     *          target, this component switches the path follow off (BehaviorType NONE) and steers the body itself (hunt):
     *          - Every jump of the target is remembered as a jump point (take off position and take off speed). The agent first runs to
     *            the oldest jump point and jumps THERE with the same speed, so it follows the way of the target instead of running into
     *            the wall below it.
     *          - A small wall in front is jumped over, at a ledge it stops, unless the target is down there.
     *          - Close to the target (Stop Distance) it stands and faces it, e.g. for an attack started from lua.
     *          If the target gets too far away, the agent stands and watches (wait). If the target comes back into sight it hunts again,
     *          otherwise it goes back to its path after 'Give Up Time'.
     *
     *          Requirements: a PhysicsActiveComponent (or derived, e.g. PhysicsRagDollComponentV2) and an AiPathFollowComponent.
     *          The default direction of the game object is used for the facing. Turning goes through the omega force, never setOrientation.
     */
    class EXPORTED AiHuntComponent2D : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<AiHuntComponent2D> AiHuntComponent2DPtr;

        enum class HuntState
        {
            Patrol,
            Hunt,
            Wait
        };

    public:
        AiHuntComponent2D();

        virtual ~AiHuntComponent2D();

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
         * @see		GameObjectComponent::onOtherComponentRemoved
         */
        virtual void onOtherComponentRemoved(unsigned int index) override;

        /**
         * @see		GameObjectComponent::onOtherComponentAdded
         */
        virtual void onOtherComponentAdded(unsigned int index) override;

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

    public:
        /**
         * @see		GameObjectComponent::getStaticClassId
         */
        static unsigned int getStaticClassId(void)
        {
            return NOWA::getIdFromName("AiHuntComponent2D");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "AiHuntComponent2D";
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
            return "Usage: Lets a 2D jump n run enemy hunt a target (usually the player). The enemy walks its waypoints (AiPathFollowComponent) until it sees the target, "
                   "then this component steers it: it runs after the target, jumps where the target jumped, jumps over small walls and stops at ledges. "
                   "Too far away, the enemy waits and then goes back to its path. "
                   "Requirements: PhysicsActiveComponent (or derived, e.g. PhysicsRagDollComponentV2) and AiPathFollowComponent. "
                   "Lua: setTargetId, setPaused (e.g. during a hit reaction), isHunting, reactOnHuntStarted, reactOnTargetLost, reactOnHuntEnded, reactOnJump.";
        }

        /**
         * @see	GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        void setTargetId(unsigned long targetId);

        unsigned long getTargetId(void) const;

        void setSightDistance(Ogre::Real sightDistance);

        Ogre::Real getSightDistance(void) const;

        void setSightDistanceVertical(Ogre::Real sightDistanceVertical);

        Ogre::Real getSightDistanceVertical(void) const;

        void setHearDistance(Ogre::Real hearDistance);

        Ogre::Real getHearDistance(void) const;

        void setLoseDistance(Ogre::Real loseDistance);

        Ogre::Real getLoseDistance(void) const;

        void setLoseDistanceVertical(Ogre::Real loseDistanceVertical);

        Ogre::Real getLoseDistanceVertical(void) const;

        void setGiveUpTime(Ogre::Real giveUpTime);

        Ogre::Real getGiveUpTime(void) const;

        void setLoseSightTime(Ogre::Real loseSightTime);

        Ogre::Real getLoseSightTime(void) const;

        void setChaseSpeed(Ogre::Real chaseSpeed);

        Ogre::Real getChaseSpeed(void) const;

        void setTurnStrength(Ogre::Real turnStrength);

        Ogre::Real getTurnStrength(void) const;

        void setStopDistance(Ogre::Real stopDistance);

        Ogre::Real getStopDistance(void) const;

        void setStopDistanceVertical(Ogre::Real stopDistanceVertical);

        Ogre::Real getStopDistanceVertical(void) const;

        void setJumpDetectSpeed(Ogre::Real jumpDetectSpeed);

        Ogre::Real getJumpDetectSpeed(void) const;

        void setMaxJumpPoints(unsigned int maxJumpPoints);

        unsigned int getMaxJumpPoints(void) const;

        void setJumpPointMaxAge(Ogre::Real jumpPointMaxAge);

        Ogre::Real getJumpPointMaxAge(void) const;

        void setJumpTriggerDistance(Ogre::Real jumpTriggerDistance);

        Ogre::Real getJumpTriggerDistance(void) const;

        void setJumpLevelTolerance(Ogre::Real jumpLevelTolerance);

        Ogre::Real getJumpLevelTolerance(void) const;

        void setMinJumpSpeed(Ogre::Real minJumpSpeed);

        Ogre::Real getMinJumpSpeed(void) const;

        void setMaxJumpSpeed(Ogre::Real maxJumpSpeed);

        Ogre::Real getMaxJumpSpeed(void) const;

        void setJumpCooldown(Ogre::Real jumpCooldown);

        Ogre::Real getJumpCooldown(void) const;

        void setWallCheckDistance(Ogre::Real wallCheckDistance);

        Ogre::Real getWallCheckDistance(void) const;

        void setObstacleJumpSpeed(Ogre::Real obstacleJumpSpeed);

        Ogre::Real getObstacleJumpSpeed(void) const;

        void setLedgeCheckDistance(Ogre::Real ledgeCheckDistance);

        Ogre::Real getLedgeCheckDistance(void) const;

        void setLedgeDropHeight(Ogre::Real ledgeDropHeight);

        Ogre::Real getLedgeDropHeight(void) const;

        void setGroundCategories(const Ogre::String& groundCategories);

        Ogre::String getGroundCategories(void) const;

        void setAutoAnimation(bool autoAnimation);

        bool getAutoAnimation(void) const;

        /**
         * @brief Paused, the agent keeps its state but stands still (horizontal velocity 0) and does not blend animations, e.g. during a hit reaction.
         */
        void setPaused(bool paused);

        bool isPaused(void) const;

        /**
         * @brief Starts the hunt at once, e.g. when the agent was hit from behind.
         */
        void startHunt(void);

        /**
         * @brief Ends a hunt or wait at once and sends the agent back to its path.
         */
        void stopHunt(void);

        bool isHunting(void) const;

        /**
         * @brief Turns the agent towards the target (left or right). Works also while the component is deactivated, e.g. for a roar before
         *        the hunt. Must be called every frame until the agent has turned.
         */
        void faceTarget(void);

        /**
         * @brief Turns the agent to the side (left or right) it looks at the most, e.g. while it sleeps. A turn cut off half way (e.g. the
         *        component got deactivated or the moving behavior cleared the turn) would otherwise leave it looking into the screen.
         *        Must be called every frame until the agent has turned.
         */
        void faceNearestSide(void);

        /**
         * @brief Gets whether the agent stands (or rides) on the target, e.g. on the head of the player. The agent then walks down from it by itself.
         */
        bool isOnTarget(void);

        /**
         * @brief "Patrol", "Hunt" or "Wait".
         */
        Ogre::String getHuntState(void) const;

        /**
         * @brief Called once when the hunt starts.
         */
        void reactOnHuntStarted(luabind::object closureFunction);

        /**
         * @brief Called once when the target got too far away and the agent starts to wait.
         */
        void reactOnTargetLost(luabind::object closureFunction);

        /**
         * @brief Called once when the agent gives up and goes back to its path.
         */
        void reactOnHuntEnded(luabind::object closureFunction);

        /**
         * @brief Called at every jump of the agent, with the take off speed (Vector3).
         */
        void reactOnJump(luabind::object closureFunction);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrTargetId(void)
        {
            return "Target Id";
        }
        static const Ogre::String AttrSightDistance(void)
        {
            return "Sight Distance";
        }
        static const Ogre::String AttrSightDistanceVertical(void)
        {
            return "Sight Distance Vertical";
        }
        static const Ogre::String AttrHearDistance(void)
        {
            return "Hear Distance";
        }
        static const Ogre::String AttrLoseDistance(void)
        {
            return "Lose Distance";
        }
        static const Ogre::String AttrLoseDistanceVertical(void)
        {
            return "Lose Distance Vertical";
        }
        static const Ogre::String AttrGiveUpTime(void)
        {
            return "Give Up Time";
        }
        static const Ogre::String AttrLoseSightTime(void)
        {
            return "Lose Sight Time";
        }
        static const Ogre::String AttrChaseSpeed(void)
        {
            return "Chase Speed";
        }
        static const Ogre::String AttrTurnStrength(void)
        {
            return "Turn Strength";
        }
        static const Ogre::String AttrStopDistance(void)
        {
            return "Stop Distance";
        }
        static const Ogre::String AttrStopDistanceVertical(void)
        {
            return "Stop Distance Vertical";
        }
        static const Ogre::String AttrJumpDetectSpeed(void)
        {
            return "Jump Detect Speed";
        }
        static const Ogre::String AttrMaxJumpPoints(void)
        {
            return "Max Jump Points";
        }
        static const Ogre::String AttrJumpPointMaxAge(void)
        {
            return "Jump Point Max Age";
        }
        static const Ogre::String AttrJumpTriggerDistance(void)
        {
            return "Jump Trigger Distance";
        }
        static const Ogre::String AttrJumpLevelTolerance(void)
        {
            return "Jump Level Tolerance";
        }
        static const Ogre::String AttrMinJumpSpeed(void)
        {
            return "Min Jump Speed";
        }
        static const Ogre::String AttrMaxJumpSpeed(void)
        {
            return "Max Jump Speed";
        }
        static const Ogre::String AttrJumpCooldown(void)
        {
            return "Jump Cooldown";
        }
        static const Ogre::String AttrWallCheckDistance(void)
        {
            return "Wall Check Distance";
        }
        static const Ogre::String AttrObstacleJumpSpeed(void)
        {
            return "Obstacle Jump Speed";
        }
        static const Ogre::String AttrLedgeCheckDistance(void)
        {
            return "Ledge Check Distance";
        }
        static const Ogre::String AttrLedgeDropHeight(void)
        {
            return "Ledge Drop Height";
        }
        static const Ogre::String AttrGroundCategories(void)
        {
            return "Ground Categories";
        }
        static const Ogre::String AttrAutoAnimation(void)
        {
            return "Auto Animation";
        }

    private:
        struct JumpPoint
        {
            Ogre::Vector3 position;
            Ogre::Real verticalSpeed;
            Ogre::Real age;
            // The target did not jump here, it walked over a ledge: the agent walks over it too.
            bool isDrop;
            // Horizontal direction the target left in (-1, 1, or 0 for straight up).
            int direction;
        };

        void resolveComponents(void);

        GameObject* getTarget(void) const;

        PhysicsActiveComponent* getTargetPhysics(void) const;

        void enterPatrol(bool notify);

        void enterHunt(void);

        void enterWait(void);

        void updateHunt(Ogre::Real dt, GameObject* target);

        void updateWait(Ogre::Real dt, GameObject* target);

        bool canSeeTarget(GameObject* target) const;

        bool isTargetLost(GameObject* target) const;

        // Ray from the agent to the target: false, if something of the level (Ground Categories) is in between.
        bool hasLineOfSight(GameObject* target) const;

        void recordTargetJumps(Ogre::Real dt);

        int getFacingSign(void) const;

        void face(int direction);

        // Turns the body at once to the given side and releases the omega latch. For a turn that got stuck (see face).
        void snapToSide(int direction);

        // Agent standing sideways (looking into the screen) for too long, in any state: snapped to a side.
        void updateSideways(Ogre::Real dt);

        void moveHorizontally(Ogre::Real velocityX);

        bool isGrounded(void);

        bool isWallAhead(void);

        bool isLedgeAhead(int direction);

        bool isStandingOnTarget(GameObject* target);

        void jump(Ogre::Real verticalSpeed, int direction);

        void playAnimation(int animationId);

        void callClosure(luabind::object& closureFunction, const Ogre::String& functionName);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* targetId;
        Variant* sightDistance;
        Variant* sightDistanceVertical;
        Variant* hearDistance;
        Variant* loseDistance;
        Variant* loseDistanceVertical;
        Variant* giveUpTime;
        Variant* loseSightTime;
        Variant* chaseSpeed;
        Variant* turnStrength;
        Variant* stopDistance;
        Variant* stopDistanceVertical;
        Variant* jumpDetectSpeed;
        Variant* maxJumpPoints;
        Variant* jumpPointMaxAge;
        Variant* jumpTriggerDistance;
        Variant* jumpLevelTolerance;
        Variant* minJumpSpeed;
        Variant* maxJumpSpeed;
        Variant* jumpCooldown;
        Variant* wallCheckDistance;
        Variant* obstacleJumpSpeed;
        Variant* ledgeCheckDistance;
        Variant* ledgeDropHeight;
        Variant* groundCategories;
        Variant* autoAnimation;

        PhysicsActiveComponent* physicsActiveComponent;
        boost::weak_ptr<KI::MovingBehavior> movingBehavior;
        AnimationBlenderV2* animationBlender;

        HuntState huntState;
        bool paused;
        Ogre::Real waitTimer;
        Ogre::Real jumpCooldownTimer;
        Ogre::Real previousX;
        int facingDirection;
        // Ray height of the ground while standing, learned on the way (the smallest one seen while not moving vertically).
        bool hasGroundHeight;
        Ogre::Real groundHeight;

        std::deque<JumpPoint> jumpPoints;
        Ogre::Real previousTargetVerticalSpeed;
        // The newest jump point is still being measured for this many seconds (the take off speed grows for a few frames).
        bool measuringJumpPoint;
        Ogre::Real measuringTime;
        // Where the target last stood and whether it jumped since then, to notice when it walks over a ledge.
        Ogre::Vector3 targetGroundPosition;
        bool targetLeftGroundByJump;
        bool targetDropRecorded;
        // Standing must last a moment, the apex of a jump is no standing.
        Ogre::Real targetStandTime;
        // After reaching a drop point the agent walks on in this direction until it falls.
        Ogre::Real dropTimer;
        int dropDirection;
        // How long the target has not been visible by ray.
        Ogre::Real outOfSightTime;
        // After a jump or drop the agent keeps its horizontal direction in the air. Steering towards the target would pull it back
        // onto the platform it just left, when the target is below that platform.
        bool airCommitted;
        int airDirection;
        Ogre::Real airTime;
        // The auto animation of the path follow before the hunt, restored when the agent goes back to its path.
        bool pathFollowWasAutoAnimated;
        // Time step of the last update, face is also called from lua (faceTarget) outside of update.
        Ogre::Real lastDt;
        // Turn stuck detection in face: the side currently turned to, the smallest yaw error reached so far and how long it did not get smaller.
        int turnWantedDirection;
        Ogre::Real turnBestAngle;
        Ogre::Real turnStuckTime;
        // How long the agent stands sideways (getFacingSign 0).
        Ogre::Real sidewaysTime;

        luabind::object huntStartedClosureFunction;
        luabind::object targetLostClosureFunction;
        luabind::object huntEndedClosureFunction;
        luabind::object jumpClosureFunction;
    };

}; // namespace end

#endif
