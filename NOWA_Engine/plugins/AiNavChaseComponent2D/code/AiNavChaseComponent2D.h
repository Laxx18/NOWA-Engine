/*
Copyright (c) 2026 Lukas Kalinowski

GPL v3
*/

#ifndef AINAVCHASECOMPONENT2D_H
#define AINAVCHASECOMPONENT2D_H

#include "OgrePlugin.h"
#include "gameobject/GameObjectComponent.h"
#include "main/Events.h"

#include <vector>

namespace NOWA
{
    class PhysicsActiveComponent;
    class AnimationBlenderV2;

    /**
     * @brief   Lets a 2D jump n run enemy chase a target on the navigation mesh (OgreRecast), like a hunter in a Metroidvania.
     *
     *          The agent asks the navmesh for the shortest way to the target and runs it. Jump and drop links of the navmesh
     *          (scene <OgreRecast JumpLinks="true" ...>) are jumped with a computed ballistic velocity, so it also reaches the target
     *          on other platforms. A closed gate (dynamic NavMeshComponent obstacle) has no way through, the agent then waits in front of it.
     *
     *          Sight: the target is noticed in front of the agent (Sight Distance) or close behind it (Hear Distance). Two rays from the eyes
     *          of the agent to the chest and the head of the target must not both be blocked by the level (Ground Categories). A ducking target
     *          (setTargetDucking from lua) is lower, so it can hide behind a block. While the target is not visible, the agent runs to the last
     *          known position. Arrived there without seeing it, 'reactOnTargetLost' is called (e.g. search in lua).
     *
     *          The agent does not attack by itself: in reach (Stop Distance) it stands, faces the target and 'reactOnTargetInReach' is called.
     *          Attacks, roar, search and hit reactions belong to the lua script (setPaused, stop, chaseTarget, moveTo).
     *
     *          Requirements: a PhysicsActiveComponent (or derived) and a navigation mesh in the scene (NavMeshComponents + OgreRecast).
     *          The default direction of the game object is used for the facing. Turning goes through the omega force, never setOrientation.
     */
    class EXPORTED AiNavChaseComponent2D : public GameObjectComponent, public Ogre::Plugin
    {
    public:
        typedef boost::shared_ptr<AiNavChaseComponent2D> AiNavChaseComponent2DPtr;

        enum class ChaseState
        {
            Idle,
            Chase,
            MoveTo
        };

    public:
        AiNavChaseComponent2D();

        virtual ~AiNavChaseComponent2D();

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
            return NOWA::getIdFromName("AiNavChaseComponent2D");
        }

        /**
         * @see		GameObjectComponent::getStaticClassName
         */
        static Ogre::String getStaticClassName(void)
        {
            return "AiNavChaseComponent2D";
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
            return "Usage: Lets a 2D jump n run enemy chase a target (usually the player) on the navigation mesh. It runs the shortest way, jumps and drops at the "
                   "jump links of the navmesh (scene OgreRecast JumpLinks), loses a target hidden behind a block (ducking) and runs to its last known position. "
                   "Attacks, roar and search belong to lua. "
                   "Requirements: PhysicsActiveComponent (or derived) and a navigation mesh (NavMeshComponents, OgreRecast with JumpLinks for jumps). "
                   "Lua: setTargetId, chaseTarget, moveTo, stop, setPaused, canSeeTarget, setTargetDucking, notifyNoise, reactOnTargetSeen, reactOnTargetInReach, reactOnTargetLost, "
                   "reactOnArrived, reactOnJump, reactOnLanded, reactOnNoPath.";
        }

        /**
         * @see	GameObjectComponent::createStaticApiForLua
         */
        static void createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass);

    public:
        void setTargetId(unsigned long targetId);

        unsigned long getTargetId(void) const;

        void setAutoChase(bool autoChase);

        bool getAutoChase(void) const;

        void setAlwaysTrack(bool alwaysTrack);

        bool getAlwaysTrack(void) const;

        void setChaseSpeed(Ogre::Real chaseSpeed);

        Ogre::Real getChaseSpeed(void) const;

        void setTurnStrength(Ogre::Real turnStrength);

        Ogre::Real getTurnStrength(void) const;

        void setStopDistance(Ogre::Real stopDistance);

        Ogre::Real getStopDistance(void) const;

        void setSightDistance(Ogre::Real sightDistance);

        Ogre::Real getSightDistance(void) const;

        void setSightDistanceVertical(Ogre::Real sightDistanceVertical);

        Ogre::Real getSightDistanceVertical(void) const;

        void setHearDistance(Ogre::Real hearDistance);

        Ogre::Real getHearDistance(void) const;

        void setLoseSightTime(Ogre::Real loseSightTime);

        Ogre::Real getLoseSightTime(void) const;

        void setRepathInterval(Ogre::Real repathInterval);

        Ogre::Real getRepathInterval(void) const;

        void setWaypointTolerance(Ogre::Real waypointTolerance);

        Ogre::Real getWaypointTolerance(void) const;

        void setJumpClearance(Ogre::Real jumpClearance);

        Ogre::Real getJumpClearance(void) const;

        void setMaxJumpSpeedX(Ogre::Real maxJumpSpeedX);

        Ogre::Real getMaxJumpSpeedX(void) const;

        void setGroundCategories(const Ogre::String& groundCategories);

        Ogre::String getGroundCategories(void) const;

        void setAutoAnimation(bool autoAnimation);

        bool getAutoAnimation(void) const;

        void setDrawPath(bool drawPath);

        bool getDrawPath(void) const;

        /**
         * @brief Chases the target: shortest way while it is visible, else to its last known position.
         */
        void chaseTarget(void);

        /**
         * @brief Runs to the given position on the navmesh (e.g. a search point). 'reactOnArrived' is called there.
         */
        void moveTo(const Ogre::Vector3& position);

        /**
         * @brief Stands still (Idle). A jump in the air is finished first.
         */
        void stop(void);

        /**
         * @brief Paused, the agent keeps its state but stands still and blends no animations, e.g. during an attack or a hit reaction.
         */
        void setPaused(bool paused);

        bool isPaused(void) const;

        /**
         * @brief "Idle", "Chase" or "MoveTo".
         */
        Ogre::String getChaseState(void) const;

        /**
         * @brief Whether the target is visible right now (in sight range, not hidden behind the level). While chasing, also behind the agent.
         */
        bool canSeeTarget(void) const;

        /**
         * @brief Whether the target is within 'Stop Distance' (horizontal) and about the same height.
         */
        bool isTargetInReach(void) const;

        /**
         * @brief The position where the target was seen (or heard) the last time.
         */
        Ogre::Vector3 getLastKnownTargetPosition(void) const;

        /**
         * @brief Tells whether the target ducks. Ducking it is lower (half height), so it can hide behind a block. Call it from the player script.
         */
        void setTargetDucking(bool ducking);

        bool getTargetDucking(void) const;

        /**
         * @brief A noise at the position (e.g. the player landed or broke something): the agent knows this position and chases there.
         */
        void notifyNoise(const Ogre::Vector3& position);

        /**
         * @brief Whether the agent is in the air because of a jump or drop link.
         */
        bool isJumping(void) const;

        /**
         * @brief Whether the agent has a path to follow.
         */
        bool hasPath(void) const;

        /**
         * @brief Turns the agent towards the target (left or right), e.g. during a roar. Call it every frame until it has turned.
         */
        void faceTarget(void);

        /**
         * @brief Called once when the target becomes visible.
         */
        void reactOnTargetSeen(luabind::object closureFunction);

        /**
         * @brief Called once when the target comes into reach (Stop Distance), e.g. to attack.
         */
        void reactOnTargetInReach(luabind::object closureFunction);

        /**
         * @brief Called once when the agent reached the last known position without seeing the target, e.g. to search.
         */
        void reactOnTargetLost(luabind::object closureFunction);

        /**
         * @brief Called once when the position of moveTo has been reached.
         */
        void reactOnArrived(luabind::object closureFunction);

        /**
         * @brief Called at every jump or drop, with the take off velocity (Vector3) and whether it is a drop (bool).
         */
        void reactOnJump(luabind::object closureFunction);

        /**
         * @brief Called when the agent landed after a jump or drop.
         */
        void reactOnLanded(luabind::object closureFunction);

        /**
         * @brief Called once when there is no way to the goal (e.g. a closed gate).
         */
        void reactOnNoPath(luabind::object closureFunction);

    public:
        static const Ogre::String AttrActivated(void)
        {
            return "Activated";
        }
        static const Ogre::String AttrTargetId(void)
        {
            return "Target Id";
        }
        static const Ogre::String AttrAutoChase(void)
        {
            return "Auto Chase";
        }
        static const Ogre::String AttrAlwaysTrack(void)
        {
            return "Always Track";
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
        static const Ogre::String AttrLoseSightTime(void)
        {
            return "Lose Sight Time";
        }
        static const Ogre::String AttrRepathInterval(void)
        {
            return "Repath Interval";
        }
        static const Ogre::String AttrWaypointTolerance(void)
        {
            return "Waypoint Tolerance";
        }
        static const Ogre::String AttrJumpClearance(void)
        {
            return "Jump Clearance";
        }
        static const Ogre::String AttrMaxJumpSpeedX(void)
        {
            return "Max Jump Speed X";
        }
        static const Ogre::String AttrGroundCategories(void)
        {
            return "Ground Categories";
        }
        static const Ogre::String AttrAutoAnimation(void)
        {
            return "Auto Animation";
        }
        static const Ogre::String AttrDrawPath(void)
        {
            return "Draw Path";
        }

    private:
        void resolveComponents(void);

        GameObject* getTarget(void) const;

        void enterState(ChaseState state);

        // Writes to the log, only while Draw Path is on (debug).
        void debugLog(const Ogre::String& text) const;

        // Perception: updates lastKnownTargetPosition and the seen/lost events.
        void updatePerception(GameObject* target);

        bool isTargetVisible(GameObject* target, bool onlyInFront) const;

        bool hasLineOfSight(GameObject* target) const;

        // The point on the ground below the given position (ray against the Ground Categories). The position itself, if nothing is below.
        Ogre::Vector3 projectToGround(const Ogre::Vector3& position) const;

        // The goal of the current state (target, last known position or moveTo position). False, if there is none.
        bool getGoal(Ogre::Vector3& goal) const;

        // Asks the navmesh (async) for a way to the goal.
        void requestPath(const Ogre::Vector3& goal);

        // Collects the result of the last request.
        void collectPath(void);

        void followPath(Ogre::Real dt);

        // Ballistic jump from the current position to the end of the link. Blocked: the body stands against the obstacle in front of the link
        // (it is longer than the navmesh agent), so it first goes straight up and moves over it not before it is above the higher end.
        void jumpTo(const Ogre::Vector3& linkStart, const Ogre::Vector3& linkEnd, bool blocked);

        // Half the length of the body (in x when it faces a side), the head is this far in front of the origin.
        Ogre::Real getBodyHalfLength(void) const;

        // Starts the stuck detection of a new air phase, see updateAir.
        void resetAirStuck(void);

        void updateAir(Ogre::Real dt);

        void arrived(void);

        void clearPath(void);

        // Draws the path, jump links as the arcs the agent flies (a straight line through a block confuses).
        void drawPathLine(bool draw);

        // Short flat link (seam between two navmesh layers on one platform): walked over, no jump.
        bool isWalkLink(size_t index) const;

        // Points of the flight from start to end (same ballistic curve as jumpTo, without the straight up part).
        void appendJumpArc(std::vector<Ogre::Vector3>& points, const Ogre::Vector3& start, const Ogre::Vector3& end) const;

        int getFacingSign(void) const;

        void face(int direction);

        void snapToSide(int direction);

        void moveHorizontally(Ogre::Real velocityX);

        bool isGrounded(void);

        void playAnimation(int animationId);

        void callClosure(luabind::object& closureFunction, const Ogre::String& functionName);

    private:
        Ogre::String name;

        Variant* activated;
        Variant* targetId;
        Variant* autoChase;
        Variant* alwaysTrack;
        Variant* chaseSpeed;
        Variant* turnStrength;
        Variant* stopDistance;
        Variant* sightDistance;
        Variant* sightDistanceVertical;
        Variant* hearDistance;
        Variant* loseSightTime;
        Variant* repathInterval;
        Variant* waypointTolerance;
        Variant* jumpClearance;
        Variant* maxJumpSpeedX;
        Variant* groundCategories;
        Variant* autoAnimation;
        Variant* drawPath;

        PhysicsActiveComponent* physicsActiveComponent;
        AnimationBlenderV2* animationBlender;
        int requestedAnimationId;

        ChaseState chaseState;
        bool paused;
        // Own nav query slot of the OgreRecast module (-1 = none yet), acquired when the navmesh exists.
        int pathSlot;
        bool pathRequested;
        Ogre::Real repathTimer;
        Ogre::Vector3 requestedGoal;
        bool hasRequestedGoal;
        std::vector<Ogre::Vector3> path;
        std::vector<unsigned char> pathFlags;
        size_t waypointIndex;
        bool noPathNotified;

        Ogre::Vector3 moveToPosition;
        Ogre::Vector3 lastKnownTargetPosition;
        bool hasLastKnownTargetPosition;
        bool targetVisible;
        Ogre::Real outOfSightTime;
        bool targetInReach;
        bool targetDucking;

        // Air phase of a jump or drop link.
        bool inAir;
        Ogre::Real airTime;
        Ogre::Real airVelocityX;
        Ogre::Real airHoldTime;
        Ogre::Real airStillTime;
        // A drop has only landed when the body is really below the take off height (airStartY), see updateAir.
        bool airIsDrop;
        Ogre::Real airStartY;
        // Stuck in the air (hangs on a corner or a wall): pushed in its direction, see updateAir.
        Ogre::Vector3 airStuckPosition;
        Ogre::Real airStuckTime;
        Ogre::Real airNudgeTime;
        int airNudgeCount;

        // Running to a link start, but the body does not get closer (it stands against the obstacle).
        Ogre::Real stuckX;
        Ogre::Real stuckTime;

        // Running, but the body does not move (e.g. it hangs with the belly on an edge): it gets a nudge in its direction, see followPath.
        Ogre::Real runStuckX;
        Ogre::Real runStuckTime;
        bool wasRunning;
        bool isRunning;

        // Own path line (debug, Draw Path).
        Ogre::SceneNode* pathLineNode;
        Ogre::ManualObject* pathLineObject;
        // Last path written to the log, so the same path is not logged again on each repath.
        Ogre::String lastPathDump;

        int facingDirection;
        bool hasGroundHeight;
        Ogre::Real groundHeight;
        Ogre::Real lastDt;
        int turnWantedDirection;
        Ogre::Real turnBestAngle;
        Ogre::Real turnStuckTime;

        luabind::object targetSeenClosureFunction;
        luabind::object targetInReachClosureFunction;
        luabind::object targetLostClosureFunction;
        luabind::object arrivedClosureFunction;
        luabind::object jumpClosureFunction;
        luabind::object landedClosureFunction;
        luabind::object noPathClosureFunction;
    };

}; // namespace end

#endif
