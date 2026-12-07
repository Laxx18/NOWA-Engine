#include "NOWAPrecompiled.h"
#include "AiNavChaseComponent2D.h"
#include "OgreManualObject2.h"
#include "OgreNewt_RayCast.h"
#include "RenderQueueEnums.h"
#include "gameobject/AnimationComponentV2.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/GraphicsModule.h"
#include "modules/LuaScriptApi.h"
#include "modules/OgreRecastModule.h"
#include "utilities/AnimationBlenderV2.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

namespace
{
    // Height of the collision of the body above its origin (feet): the top of the physics AABB. The mesh (getSize) can be much taller than
    // the collision (e.g. the raised tail and the mane of the lion), the head room of a jump was then measured for a body that does not exist.
    // Without a valid body the mesh height is taken.
    Ogre::Real getCollisionHeight(NOWA::PhysicsActiveComponent* physicsActiveComponent, const Ogre::Vector3& position, Ogre::Real meshHeight)
    {
        if (nullptr == physicsActiveComponent || nullptr == physicsActiveComponent->getBody())
        {
            return meshHeight;
        }
        const Ogre::AxisAlignedBox box = physicsActiveComponent->getBody()->getAABB();
        if (true == box.isNull() || true == box.isInfinite())
        {
            return meshHeight;
        }
        const Ogre::Real height = box.getMaximum().y - position.y;
        if (height < 0.2f || height > meshHeight * 2.0f + 1.0f)
        {
            return meshHeight;
        }
        return height;
    }
}

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    AiNavChaseComponent2D::AiNavChaseComponent2D() :
        GameObjectComponent(),
        name("AiNavChaseComponent2D"),
        activated(new Variant(AiNavChaseComponent2D::AttrActivated(), true, this->attributes)),
        targetId(new Variant(AiNavChaseComponent2D::AttrTargetId(), static_cast<unsigned long>(0), this->attributes, true)),
        autoChase(new Variant(AiNavChaseComponent2D::AttrAutoChase(), true, this->attributes)),
        alwaysTrack(new Variant(AiNavChaseComponent2D::AttrAlwaysTrack(), true, this->attributes)),
        chaseSpeed(new Variant(AiNavChaseComponent2D::AttrChaseSpeed(), Ogre::Real(6.0), this->attributes)),
        turnStrength(new Variant(AiNavChaseComponent2D::AttrTurnStrength(), Ogre::Real(10.0), this->attributes)),
        stopDistance(new Variant(AiNavChaseComponent2D::AttrStopDistance(), Ogre::Real(1.8), this->attributes)),
        sightDistance(new Variant(AiNavChaseComponent2D::AttrSightDistance(), Ogre::Real(14.0), this->attributes)),
        sightDistanceVertical(new Variant(AiNavChaseComponent2D::AttrSightDistanceVertical(), Ogre::Real(8.0), this->attributes)),
        hearDistance(new Variant(AiNavChaseComponent2D::AttrHearDistance(), Ogre::Real(3.0), this->attributes)),
        loseSightTime(new Variant(AiNavChaseComponent2D::AttrLoseSightTime(), Ogre::Real(2.0), this->attributes)),
        repathInterval(new Variant(AiNavChaseComponent2D::AttrRepathInterval(), Ogre::Real(0.4), this->attributes)),
        waypointTolerance(new Variant(AiNavChaseComponent2D::AttrWaypointTolerance(), Ogre::Real(0.3), this->attributes)),
        jumpClearance(new Variant(AiNavChaseComponent2D::AttrJumpClearance(), Ogre::Real(1.0), this->attributes)),
        maxJumpSpeedX(new Variant(AiNavChaseComponent2D::AttrMaxJumpSpeedX(), Ogre::Real(12.0), this->attributes)),
        landingInset(new Variant(AiNavChaseComponent2D::AttrLandingInset(), Ogre::Real(0.0), this->attributes)),
        groundCategories(new Variant(AiNavChaseComponent2D::AttrGroundCategories(), Ogre::String("Default+Platform+Conveyor"), this->attributes)),
        autoAnimation(new Variant(AiNavChaseComponent2D::AttrAutoAnimation(), true, this->attributes)),
        drawPath(new Variant(AiNavChaseComponent2D::AttrDrawPath(), false, this->attributes)),
        physicsActiveComponent(nullptr),
        animationBlender(nullptr),
        requestedAnimationId(-1),
        chaseState(ChaseState::Idle),
        paused(false),
        pathSlot(-1),
        pathRequested(false),
        repathTimer(0.0f),
        requestedGoal(Ogre::Vector3::ZERO),
        hasRequestedGoal(false),
        waypointIndex(0),
        noPathNotified(false),
        moveToPosition(Ogre::Vector3::ZERO),
        lastKnownTargetPosition(Ogre::Vector3::ZERO),
        hasLastKnownTargetPosition(false),
        targetVisible(false),
        outOfSightTime(0.0f),
        targetInReach(false),
        targetDucking(false),
        inAir(false),
        airTime(0.0f),
        airVelocityX(0.0f),
        airHoldTime(0.0f),
        airStillTime(0.0f),
        airIsDrop(false),
        airStartY(0.0f),
        stuckX(0.0f),
        stuckTime(0.0f),
        runStuckX(0.0f),
        runStuckTime(0.0f),
        wasRunning(false),
        isRunning(false),
        pathLineNode(nullptr),
        pathLineObject(nullptr),
        facingDirection(1),
        hasGroundHeight(false),
        groundHeight(0.0f),
        lastDt(1.0f / 60.0f),
        turnWantedDirection(0),
        turnBestAngle(0.0f),
        turnStuckTime(0.0f)
    {
        this->activated->setDescription("Whether the chase AI is active. Deactivated, the component does not steer at all.");
        this->targetId->setDescription("Id of the game object to chase, usually the player. Can also be set in lua via setTargetId.");
        this->autoChase->setDescription("Starts the chase by itself when the target is seen and goes idle when it is lost. Off: lua decides (chaseTarget, moveTo, stop).");
        this->chaseSpeed->setDescription("Horizontal speed while running. Should stay below the MaxSpeed of the physics component.");
        this->chaseSpeed->setConstraints(0.0f, 50.0f);
        this->turnStrength->setDescription("How hard the agent is turned to its running direction (omega force).");
        this->turnStrength->setConstraints(0.1f, 100.0f);
        this->stopDistance->setDescription("Horizontal distance to the target at which the agent stands and faces it (attack reach). reactOnTargetInReach is called.");
        this->stopDistance->setConstraints(0.0f, 50.0f);
        this->sightDistance->setDescription("Horizontal distance at which the target is seen, in front of the agent (while chasing also behind it).");
        this->sightDistance->setConstraints(0.0f, 200.0f);
        this->sightDistanceVertical->setDescription("Vertical distance at which the target can still be seen.");
        this->sightDistanceVertical->setConstraints(0.0f, 200.0f);
        this->alwaysTrack->setDescription("On: the agent always knows where the target is and chases it from anywhere in the level (path to the target, also when far away or "
                                          "behind a wall). Off: only what it sees or hears (Sight Distance, Hear Distance, line of sight, ducking), the target can hide.");
        this->hearDistance->setDescription("Closer than this the target is noticed from behind and without line of sight.");
        this->hearDistance->setConstraints(0.0f, 100.0f);
        this->loseSightTime->setDescription("Seconds the agent still follows the target after it went out of sight (e.g. jumped over a wall): it saw where the target went. Afterwards it runs to the last known position and loses the target there. 0 "
                                            "= only the last seen position.");
        this->loseSightTime->setConstraints(0.0f, 60.0f);
        this->repathInterval->setDescription("Seconds between two path searches while running.");
        this->repathInterval->setConstraints(0.05f, 10.0f);
        this->waypointTolerance->setDescription("Horizontal distance at which a waypoint (or the start of a jump link) counts as reached.");
        this->waypointTolerance->setConstraints(0.05f, 5.0f);
        this->jumpClearance->setDescription("Extra height of a jump above the higher end of the jump link (head room over the edge).");
        this->jumpClearance->setConstraints(0.0f, 20.0f);
        this->maxJumpSpeedX->setDescription("Maximum horizontal speed of a jump.");
        this->maxJumpSpeedX->setConstraints(0.5f, 100.0f);
        this->landingInset->setDescription("Jump up: the landing point lies this many metres further onto the upper block than the end of the jump link. "
                                           "The link ends the navmesh agent radius behind the edge; a body with a wider hull (e.g. the lion, capsule radius 0.4) lands with "
                                           "half its hull over the edge and hangs on the corner. 0 = the end of the link (as before).");
        this->landingInset->setConstraints(0.0f, 3.0f);
        this->groundCategories->setDescription("Categories of the level for the ground and the sight rays.");
        this->autoAnimation->setDescription("Blends the registered animations of the AnimationComponentV2: ANIM_RUN, ANIM_IDLE_1, ANIM_JUMP_START, ANIM_FALL, ANIM_JUMP_END. Never while ANIM_ATTACK_1..4, ANIM_TAKE_DAMAGE or ANIM_ROAR is active.");
        this->drawPath->setDescription("Draws the current path (debug).");
    }

    AiNavChaseComponent2D::~AiNavChaseComponent2D(void)
    {
    }

    const Ogre::String& AiNavChaseComponent2D::getName() const
    {
        return this->name;
    }

    void AiNavChaseComponent2D::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<AiNavChaseComponent2D>(AiNavChaseComponent2D::getStaticClassId(), AiNavChaseComponent2D::getStaticClassName());
    }

    void AiNavChaseComponent2D::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool AiNavChaseComponent2D::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TargetId")
        {
            this->targetId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AutoChase")
        {
            this->autoChase->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AlwaysTrack")
        {
            this->alwaysTrack->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ChaseSpeed")
        {
            this->chaseSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "TurnStrength")
        {
            this->turnStrength->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "StopDistance")
        {
            this->stopDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SightDistance")
        {
            this->sightDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SightDistanceVertical")
        {
            this->sightDistanceVertical->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "HearDistance")
        {
            this->hearDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LoseSightTime")
        {
            this->loseSightTime->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RepathInterval")
        {
            this->repathInterval->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaypointTolerance")
        {
            this->waypointTolerance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JumpClearance")
        {
            this->jumpClearance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxJumpSpeedX")
        {
            this->maxJumpSpeedX->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LandingInset")
        {
            this->landingInset->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "GroundCategories")
        {
            this->groundCategories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "AutoAnimation")
        {
            this->autoAnimation->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "DrawPath")
        {
            this->drawPath->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr AiNavChaseComponent2D::clone(GameObjectPtr clonedGameObjectPtr)
    {
        AiNavChaseComponent2DPtr clonedCompPtr(boost::make_shared<AiNavChaseComponent2D>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setTargetId(this->targetId->getULong());
        clonedCompPtr->setAutoChase(this->autoChase->getBool());
        clonedCompPtr->setAlwaysTrack(this->alwaysTrack->getBool());
        clonedCompPtr->setChaseSpeed(this->chaseSpeed->getReal());
        clonedCompPtr->setTurnStrength(this->turnStrength->getReal());
        clonedCompPtr->setStopDistance(this->stopDistance->getReal());
        clonedCompPtr->setSightDistance(this->sightDistance->getReal());
        clonedCompPtr->setSightDistanceVertical(this->sightDistanceVertical->getReal());
        clonedCompPtr->setHearDistance(this->hearDistance->getReal());
        clonedCompPtr->setLoseSightTime(this->loseSightTime->getReal());
        clonedCompPtr->setRepathInterval(this->repathInterval->getReal());
        clonedCompPtr->setWaypointTolerance(this->waypointTolerance->getReal());
        clonedCompPtr->setJumpClearance(this->jumpClearance->getReal());
        clonedCompPtr->setMaxJumpSpeedX(this->maxJumpSpeedX->getReal());
        clonedCompPtr->setLandingInset(this->landingInset->getReal());
        clonedCompPtr->setGroundCategories(this->groundCategories->getString());
        clonedCompPtr->setAutoAnimation(this->autoAnimation->getBool());
        clonedCompPtr->setDrawPath(this->drawPath->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool AiNavChaseComponent2D::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[AiNavChaseComponent2D] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool AiNavChaseComponent2D::connect(void)
    {
        GameObjectComponent::connect();

        this->chaseState = ChaseState::Idle;
        this->paused = false;
        this->pathRequested = false;
        this->repathTimer = 0.0f;
        this->hasRequestedGoal = false;
        this->noPathNotified = false;
        this->hasLastKnownTargetPosition = false;
        this->targetVisible = false;
        this->targetInReach = false;
        this->targetDucking = false;
        this->inAir = false;
        this->airTime = 0.0f;
        this->hasGroundHeight = false;
        this->groundHeight = 0.0f;
        this->path.clear();
        this->pathFlags.clear();
        this->waypointIndex = 0;

        this->resolveComponents();

        if (nullptr != this->physicsActiveComponent)
        {
            this->facingDirection = this->getFacingSign();
        }
        if (0 == this->facingDirection)
        {
            this->facingDirection = 1;
        }

        return true;
    }

    bool AiNavChaseComponent2D::disconnect(void)
    {
        GameObjectComponent::disconnect();

        OgreRecastModule* ogreRecastModule = AppStateManager::getSingletonPtr()->getOgreRecastModule();

        // A path search may still run on its own thread with the nav query of this slot: wait for it, before the query is destroyed.
        if (true == this->pathRequested && nullptr != ogreRecastModule)
        {
            ogreRecastModule->waitForPath(this->pathSlot);
        }
        this->pathRequested = false;

        this->drawPathLine(false);
        if (nullptr != this->pathLineObject)
        {
            Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
            Ogre::SceneNode* lineNode = this->pathLineNode;
            Ogre::ManualObject* lineObject = this->pathLineObject;
            NOWA::GraphicsModule::RenderCommand renderCommand = [sceneManager, lineNode, lineObject]()
            {
                lineNode->detachAllObjects();
                sceneManager->destroyManualObject(lineObject);
                sceneManager->destroySceneNode(lineNode);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(renderCommand), "AiNavChaseComponent2D::destroyPathLine");
            this->pathLineNode = nullptr;
            this->pathLineObject = nullptr;
        }
        this->lastPathDump.clear();

        if (this->pathSlot >= 0 && nullptr != ogreRecastModule && nullptr != ogreRecastModule->getOgreRecast())
        {
            ogreRecastModule->getOgreRecast()->destroyNavQueryForSlot(this->pathSlot);
        }
        this->pathSlot = -1;

        this->chaseState = ChaseState::Idle;
        this->path.clear();
        this->pathFlags.clear();
        this->inAir = false;
        this->physicsActiveComponent = nullptr;
        this->animationBlender = nullptr;

        // The closures belong to the lua script, which is gone after the simulation stopped.
        this->targetSeenClosureFunction = luabind::object();
        this->targetInReachClosureFunction = luabind::object();
        this->targetLostClosureFunction = luabind::object();
        this->arrivedClosureFunction = luabind::object();
        this->jumpClosureFunction = luabind::object();
        this->landedClosureFunction = luabind::object();
        this->noPathClosureFunction = luabind::object();
        return true;
    }

    bool AiNavChaseComponent2D::onCloned(void)
    {
        return true;
    }

    void AiNavChaseComponent2D::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
    }

    void AiNavChaseComponent2D::onOtherComponentRemoved(unsigned int index)
    {
        // A removed physics or animation component must never be used again.
        this->physicsActiveComponent = nullptr;
        this->animationBlender = nullptr;
    }

    void AiNavChaseComponent2D::onOtherComponentAdded(unsigned int index)
    {
    }

    void AiNavChaseComponent2D::resolveComponents(void)
    {
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
        this->physicsActiveComponent = (nullptr != physicsActiveCompPtr) ? physicsActiveCompPtr.get() : nullptr;

        auto animationCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AnimationComponentV2>());
        this->animationBlender = (nullptr != animationCompPtr) ? animationCompPtr->getAnimationBlender() : nullptr;
        this->requestedAnimationId = -1;
    }

    GameObject* AiNavChaseComponent2D::getTarget(void) const
    {
        if (0 == this->targetId->getULong())
        {
            return nullptr;
        }
        // Looked up every frame by id and never kept: the target may be deleted at any time.
        GameObjectPtr targetGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->targetId->getULong());
        return targetGameObjectPtr.get();
    }

    void AiNavChaseComponent2D::update(Ogre::Real dt, bool notSimulating)
    {
        if (dt > 0.0f)
        {
            this->lastDt = dt;
        }

        if (true == notSimulating || false == this->activated->getBool())
        {
            return;
        }

        if (nullptr == this->physicsActiveComponent)
        {
            this->resolveComponents();
            if (nullptr == this->physicsActiveComponent)
            {
                return;
            }
        }

        GameObject* target = this->getTarget();
        this->updatePerception(target);

        // Walked off an edge without a jump link (e.g. a step down the navmesh connects directly): it falls like after a drop, with the fall
        // clip, and the landing ends it. Before, it kept running in the air with the run clip and the latched vertical speed slowed the fall.
        // The cheap speed check first, the ground ray only while it really falls.
        if (false == this->inAir && this->physicsActiveComponent->getVelocity().y < -2.0f && false == this->isGrounded())
        {
            this->inAir = true;
            this->airTime = 0.0f;
            this->airVelocityX = this->physicsActiveComponent->getVelocity().x;
            this->airHoldTime = 0.0f;
            this->airStillTime = 0.0f;
            this->airIsDrop = false;
            this->airStartY = this->physicsActiveComponent->getPosition().y;
            this->playAnimation(AnimationBlenderV2::ANIM_FALL);
            this->debugLog("Falls off an edge at " + Ogre::StringConverter::toString(this->physicsActiveComponent->getPosition()));
        }

        // Only the frame in which followPath really runs sets it again, so a stuck time from an earlier run does not carry over.
        this->wasRunning = this->isRunning;
        this->isRunning = false;

        // A jump is always finished, also when paused or stopped: the body is in the air anyway.
        if (true == this->inAir)
        {
            this->updateAir(dt);
            return;
        }

        if (true == this->paused)
        {
            // The steering is latched by the physics, it would carry the agent on during e.g. an attack.
            this->moveHorizontally(0.0f);
            return;
        }

        if (true == this->autoChase->getBool() && ChaseState::Idle == this->chaseState && (true == this->targetVisible || (true == this->alwaysTrack->getBool() && nullptr != target)))
        {
            this->enterState(ChaseState::Chase);
        }

        // The result of the path search started last frame.
        this->collectPath();

        if (ChaseState::Idle == this->chaseState)
        {
            this->moveHorizontally(0.0f);
            this->playAnimation(AnimationBlenderV2::ANIM_IDLE_1);
            return;
        }

        // In reach: stand and face the target, attacking is up to lua.
        if (ChaseState::Chase == this->chaseState && true == this->targetInReach)
        {
            this->moveHorizontally(0.0f);
            this->faceTarget();
            this->playAnimation(AnimationBlenderV2::ANIM_IDLE_1);
            return;
        }

        Ogre::Vector3 goal = Ogre::Vector3::ZERO;
        if (true == this->getGoal(goal))
        {
            this->repathTimer -= dt;
            // A new search in the interval, at once if the goal moved a lot (the target ran away or a new moveTo position).
            const bool goalMoved = false == this->hasRequestedGoal || goal.squaredDistance(this->requestedGoal) > 4.0f;
            if (false == this->pathRequested && (this->repathTimer <= 0.0f || true == goalMoved))
            {
                this->requestPath(goal);
            }
        }

        this->followPath(dt);
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // States
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    void AiNavChaseComponent2D::debugLog(const Ogre::String& text) const
    {
        if (true == this->drawPath->getBool())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[AiNavChaseComponent2D] " + this->gameObjectPtr->getName() + ": " + text);
        }
    }

    void AiNavChaseComponent2D::enterState(ChaseState state)
    {
        if (state != this->chaseState)
        {
            const char* names[] = {"Idle", "Chase", "MoveTo"};
            this->debugLog(Ogre::String("State ") + names[static_cast<int>(this->chaseState)] + " -> " + names[static_cast<int>(state)]);
        }
        this->chaseState = state;
        this->repathTimer = 0.0f;
        this->hasRequestedGoal = false;
        this->noPathNotified = false;
        this->outOfSightTime = 0.0f;
        if (ChaseState::Idle == state)
        {
            this->clearPath();
        }
    }

    void AiNavChaseComponent2D::arrived(void)
    {
        this->clearPath();
        this->moveHorizontally(0.0f);

        if (ChaseState::MoveTo == this->chaseState)
        {
            this->enterState(ChaseState::Idle);
            this->callClosure(this->arrivedClosureFunction, "reactOnArrived");
        }
        else if (ChaseState::Chase == this->chaseState && false == this->alwaysTrack->getBool() && false == this->targetVisible && this->outOfSightTime >= this->loseSightTime->getReal())
        {
            // At the last known position, but the target is gone (e.g. it hides behind a block, ducking).
            this->hasLastKnownTargetPosition = false;
            this->enterState(ChaseState::Idle);
            this->callClosure(this->targetLostClosureFunction, "reactOnTargetLost");
        }
        // Chase with a visible target: the path ended below or beside it (e.g. the target stands on a box), the next search goes on.
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Perception
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    void AiNavChaseComponent2D::updatePerception(GameObject* target)
    {
        if (nullptr == target)
        {
            this->targetVisible = false;
            this->targetInReach = false;
            return;
        }

        // Once it hunts, it knows the target and watches both sides.
        const bool visible = this->isTargetVisible(target, ChaseState::Idle == this->chaseState);

        if (true == visible)
        {
            this->outOfSightTime = 0.0f;
        }
        else
        {
            this->outOfSightTime += this->lastDt;
        }

        // Seen, or just out of sight while chasing (e.g. the target jumped over a wall right in front of the agent): the agent knows where
        // it went. The position is projected to the ground, so that also a target in the air (jumping) gives a goal on the navmesh.
        // Always Track: it knows the position all the time, also far away and behind walls.
        const bool tracked = true == visible || true == this->alwaysTrack->getBool() || (ChaseState::Chase == this->chaseState && this->outOfSightTime < this->loseSightTime->getReal());
        if (true == tracked)
        {
            this->lastKnownTargetPosition = this->projectToGround(target->getPosition());
            this->hasLastKnownTargetPosition = true;
        }

        const bool wasVisible = this->targetVisible;
        this->targetVisible = visible;
        if (true == visible && false == wasVisible)
        {
            this->callClosure(this->targetSeenClosureFunction, "reactOnTargetSeen");
        }

        const bool inReach = (true == visible || true == this->alwaysTrack->getBool()) && true == this->isTargetInReach();
        const bool wasInReach = this->targetInReach;
        this->targetInReach = inReach;
        if (true == inReach && false == wasInReach)
        {
            this->callClosure(this->targetInReachClosureFunction, "reactOnTargetInReach");
        }
    }

    Ogre::Vector3 AiNavChaseComponent2D::projectToGround(const Ogre::Vector3& position) const
    {
        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());
        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();

        const Ogre::Vector3 start = position + Ogre::Vector3(0.0f, 0.2f, 0.0f);
        const Ogre::Vector3 end = position - Ogre::Vector3(0.0f, 50.0f, 0.0f);

        OgreNewt::BasicRaycast ray;
        if (nullptr != this->physicsActiveComponent && nullptr != this->physicsActiveComponent->getBody())
        {
            ray.setIgnoreBody(this->physicsActiveComponent->getBody());
        }
        ray.go(ogreNewt, start, end, true);

        // Sorted by distance: the first hit of the level counts, the target itself and other objects are skipped.
        for (int i = 0; i < ray.getHitCount(); i++)
        {
            const OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getInfoAt(static_cast<unsigned int>(i));
            if (nullptr == info.mBody)
            {
                continue;
            }
            const unsigned int type = info.mBody->getType();
            if (0 == type || type != (type & categoryIds))
            {
                continue;
            }
            return start + (end - start) * info.mDistance;
        }
        return position;
    }

    bool AiNavChaseComponent2D::isTargetVisible(GameObject* target, bool onlyInFront) const
    {
        const Ogre::Vector3 delta = target->getPosition() - this->gameObjectPtr->getPosition();
        if (Ogre::Math::Abs(delta.y) > this->sightDistanceVertical->getReal())
        {
            return false;
        }
        // Heard: close enough, no matter where it looks or what is in between.
        if (Ogre::Math::Abs(delta.x) <= this->hearDistance->getReal())
        {
            return true;
        }
        if (Ogre::Math::Abs(delta.x) > this->sightDistance->getReal())
        {
            return false;
        }
        if (true == onlyInFront)
        {
            const int facingSign = this->getFacingSign();
            if (0 != facingSign && delta.x * static_cast<Ogre::Real>(facingSign) <= 0.0f)
            {
                return false;
            }
        }
        return this->hasLineOfSight(target);
    }

    bool AiNavChaseComponent2D::hasLineOfSight(GameObject* target) const
    {
        if (nullptr == this->physicsActiveComponent || nullptr == this->physicsActiveComponent->getBody())
        {
            return true;
        }

        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());
        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();

        const auto isRayFree = [this, ogreNewt, categoryIds](const Ogre::Vector3& from, const Ogre::Vector3& to) -> bool
        {
            OgreNewt::BasicRaycast ray;
            ray.setIgnoreBody(this->physicsActiveComponent->getBody());
            ray.go(ogreNewt, from, to, true);
            OgreNewt::BasicRaycast::BasicRaycastInfo info = ray.getFirstHit();
            if (nullptr == info.mBody)
            {
                return true;
            }

            const unsigned int type = info.mBody->getType();
            // The first thing hit is not part of the level (e.g. the target itself): visible.
            return type != (type & categoryIds);
        };

        // From the eyes of the agent to the chest and the head of the target. Ducking, the target is about half as high, so a block in
        // between hides both points (Metroid Dread like hiding).
        const Ogre::Vector3 eye = this->physicsActiveComponent->getPosition() + Ogre::Vector3(0.0f, this->gameObjectPtr->getSize().y * 0.8f, 0.0f);
        const Ogre::Real targetHeight = target->getSize().y * ((true == this->targetDucking) ? 0.5f : 1.0f);
        const Ogre::Vector3 chest = target->getPosition() + Ogre::Vector3(0.0f, targetHeight * 0.5f, 0.0f);
        const Ogre::Vector3 head = target->getPosition() + Ogre::Vector3(0.0f, targetHeight * 0.85f, 0.0f);

        return true == isRayFree(eye, head) || true == isRayFree(eye, chest);
    }

    bool AiNavChaseComponent2D::isTargetInReach(void) const
    {
        GameObject* target = this->getTarget();
        if (nullptr == target)
        {
            return false;
        }
        const Ogre::Vector3 delta = target->getPosition() - this->gameObjectPtr->getPosition();
        const Ogre::Real verticalReach = (std::max)(1.0f, this->gameObjectPtr->getSize().y * 0.5f);
        return Ogre::Math::Abs(delta.x) <= this->stopDistance->getReal() && Ogre::Math::Abs(delta.y) <= verticalReach;
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Path
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    bool AiNavChaseComponent2D::getGoal(Ogre::Vector3& goal) const
    {
        if (ChaseState::Chase == this->chaseState)
        {
            if (false == this->hasLastKnownTargetPosition)
            {
                return false;
            }
            goal = this->lastKnownTargetPosition;
            return true;
        }
        else if (ChaseState::MoveTo == this->chaseState)
        {
            goal = this->moveToPosition;
            return true;
        }
        return false;
    }

    void AiNavChaseComponent2D::requestPath(const Ogre::Vector3& goal)
    {
        OgreRecastModule* ogreRecastModule = AppStateManager::getSingletonPtr()->getOgreRecastModule();
        if (nullptr == ogreRecastModule || nullptr == ogreRecastModule->getOgreRecast() || false == ogreRecastModule->getHasValidNavMesh())
        {
            this->debugLog("No valid navigation mesh");
            this->repathTimer = 0.5f;
            return;
        }

        // Own nav query, so several agents can search at the same time. Acquired not before the navmesh exists, the query is bound to it.
        if (this->pathSlot < 0)
        {
            this->pathSlot = ogreRecastModule->getOgreRecast()->acquireNextFreeSlot();
        }

        if (true == ogreRecastModule->findPath(this->physicsActiveComponent->getPosition(), goal, this->pathSlot, this->pathSlot, false))
        {
            this->pathRequested = true;
            this->requestedGoal = goal;
            this->hasRequestedGoal = true;
            this->repathTimer = this->repathInterval->getReal();
        }
        else
        {
            // Deferred (obstacle tiles are being rebuilt, e.g. a gate just closed): try again soon.
            this->repathTimer = 0.1f;
        }
    }

    void AiNavChaseComponent2D::collectPath(void)
    {
        if (false == this->pathRequested)
        {
            return;
        }
        this->pathRequested = false;

        OgreRecastModule* ogreRecastModule = AppStateManager::getSingletonPtr()->getOgreRecastModule();
        if (nullptr == ogreRecastModule || nullptr == ogreRecastModule->getOgreRecast())
        {
            return;
        }

        // Started last frame, so it is usually done. If not, this waits the rest of the search (a few ms at most).
        if (true == ogreRecastModule->waitForPath(this->pathSlot))
        {
            this->path = ogreRecastModule->getOgreRecast()->getPath(this->pathSlot);
            this->pathFlags = ogreRecastModule->getOgreRecast()->getPathFlags(this->pathSlot);
            this->waypointIndex = 0;
            this->noPathNotified = false;
            this->drawPathLine(true);

            if (true == this->drawPath->getBool())
            {
                unsigned int links = 0;
                for (const unsigned char flags : this->pathFlags)
                {
                    if (0 != (flags & DT_STRAIGHTPATH_OFFMESH_CONNECTION))
                    {
                        ++links;
                    }
                }
                this->debugLog("Path with " + Ogre::StringConverter::toString(this->path.size()) + " points and " + Ogre::StringConverter::toString(links) + " jump links to " + Ogre::StringConverter::toString(this->requestedGoal));

                // The points (rounded, J = start of a jump link), only when the way changed.
                Ogre::String dump;
                for (size_t i = 0; i < this->path.size(); i++)
                {
                    const bool linkStart = i < this->pathFlags.size() && 0 != (this->pathFlags[i] & DT_STRAIGHTPATH_OFFMESH_CONNECTION);
                    dump +=
                        " (" + Ogre::StringConverter::toString(Ogre::Math::Floor(this->path[i].x * 10.0f + 0.5f) * 0.1f) + " " + Ogre::StringConverter::toString(Ogre::Math::Floor(this->path[i].y * 10.0f + 0.5f) * 0.1f) + ")" + (linkStart ? "J" : "");
                }
                // The first and last point move with agent and target, so only the inner points decide whether the way changed.
                Ogre::String key;
                for (size_t i = 1; i + 1 < this->path.size(); i++)
                {
                    key += Ogre::StringConverter::toString(Ogre::Math::Floor(this->path[i].x + 0.5f)) + "/" + Ogre::StringConverter::toString(Ogre::Math::Floor(this->path[i].y + 0.5f)) + " ";
                }
                if (key != this->lastPathDump)
                {
                    this->lastPathDump = key;
                    this->debugLog("Path points:" + dump);
                }
            }
        }
        else
        {
            // No way, e.g. a closed gate or the goal is on a platform without a jump link.
            this->clearPath();
            if (false == this->noPathNotified)
            {
                this->debugLog("No path from " + Ogre::StringConverter::toString(this->physicsActiveComponent->getPosition()) + " to " + Ogre::StringConverter::toString(this->requestedGoal));

                // Diagnostic: Is start and goal on the navmesh at all (within the Point Extends)?
                Ogre::Vector3 snappedStart = Ogre::Vector3::ZERO;
                Ogre::Vector3 snappedGoal = Ogre::Vector3::ZERO;
                dtPolyRef startPoly = 0;
                dtPolyRef goalPoly = 0;
                const bool startOk = ogreRecastModule->getOgreRecast()->findNearestPolyOnNavmesh(this->physicsActiveComponent->getPosition(), snappedStart, startPoly) && 0 != startPoly;
                const bool goalOk = ogreRecastModule->getOgreRecast()->findNearestPolyOnNavmesh(this->requestedGoal, snappedGoal, goalPoly) && 0 != goalPoly;
                this->debugLog("No path diagnostic: start on navmesh: " + Ogre::String(startOk ? "yes " + Ogre::StringConverter::toString(snappedStart) : "NO") +
                               ", goal on navmesh: " + Ogre::String(goalOk ? "yes " + Ogre::StringConverter::toString(snappedGoal) : "NO") + (startOk && goalOk ? " -> both on navmesh, but not connected (missing jump link?)" : ""));
                this->noPathNotified = true;
                this->callClosure(this->noPathClosureFunction, "reactOnNoPath");
            }
        }
    }

    void AiNavChaseComponent2D::followPath(Ogre::Real dt)
    {
        const Ogre::Real tolerance = this->waypointTolerance->getReal();
        const Ogre::Vector3 position = this->physicsActiveComponent->getPosition();

        if (true == this->path.empty())
        {
            this->moveHorizontally(0.0f);
            this->playAnimation(AnimationBlenderV2::ANIM_IDLE_1);
            if (ChaseState::Chase == this->chaseState && true == this->targetVisible)
            {
                this->faceTarget();
            }
            return;
        }

        Ogre::Real deltaX = 0.0f;
        while (this->waypointIndex < this->path.size())
        {
            const Ogre::Vector3& waypoint = this->path[this->waypointIndex];
            bool isLinkStart =
                this->waypointIndex < this->pathFlags.size() && 0 != (this->pathFlags[this->waypointIndex] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) && this->waypointIndex + 1 < this->path.size() && false == this->isWalkLink(this->waypointIndex);

            // Standing right on the start of a drop link, Detour marks the first point only as start, the link flag is lost. A step down that is
            // steeper than walkable (more than 1 m and steeper than 45 degrees) can only be a drop: else it walks off the edge and hangs there.
            if (false == isLinkStart && this->waypointIndex + 1 < this->path.size())
            {
                const Ogre::Vector3& next = this->path[this->waypointIndex + 1];
                const Ogre::Real down = waypoint.y - next.y;
                if (down > 1.0f && down > Ogre::Math::Abs(next.x - waypoint.x))
                {
                    isLinkStart = true;
                }
            }

            deltaX = waypoint.x - position.x;

            if (true == isLinkStart)
            {
                // Take off point of a jump up: the link starts 0.9 m beside the upper edge, which is fine for the navmesh agent (radius), but a
                // long body has its head about half its length in front of the origin. Under an overhanging platform the head would hit the
                // bottom of the platform, at a wall it rubs along the wall. So it takes off at least half its length plus a bit away from the
                // edge, and walks back there, if it stands closer.
                Ogre::Vector3 jumpPoint = waypoint;
                const Ogre::Vector3& linkEnd = this->path[this->waypointIndex + 1];
                if (linkEnd.y - waypoint.y > 0.5f && Ogre::Math::Abs(linkEnd.x - waypoint.x) > 0.01f)
                {
                    const Ogre::Real side = (linkEnd.x > waypoint.x) ? 1.0f : -1.0f;
                    Ogre::Real agentRadius = 0.3f;
                    OgreRecastModule* ogreRecastModule = AppStateManager::getSingletonPtr()->getOgreRecastModule();
                    if (nullptr != ogreRecastModule && nullptr != ogreRecastModule->getOgreRecast())
                    {
                        agentRadius = ogreRecastModule->getOgreRecast()->getAgentRadius();
                    }
                    // The navmesh on top ends the agent radius before the real edge.
                    const Ogre::Real edgeX = linkEnd.x - side * agentRadius;
                    Ogre::Real takeOffX = edgeX - side * (this->getBodyHalfLength() + 0.3f);
                    if ((waypoint.x - takeOffX) * side > 0.0f)
                    {
                        // Head room over the take off point: stepping back from the wall can put the body under an overhang, which it hits
                        // while it rises (Level33, Lax 2026-11-25: ledge face at x 35.9, overhang from x 37 with its bottom at y 40; the lion
                        // took off at 36.9 below the overhang, jumped against it and fell back, again and again). If the space above the take
                        // off point is lower than the upper end plus the height of the body, the take off moves back towards the wall in 0.1 m
                        // steps until it is free, at most to the start of the link. The ray is cast at the far side of the body (away from the
                        // wall), its width taken as half its length, at most 0.5. Without an overhang (e.g. Level16) nothing changes.
                        const unsigned int ceilingCategoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());
                        // The height of the collision, not of the mesh (see getCollisionHeight).
                        const Ogre::Real neededY = linkEnd.y + getCollisionHeight(this->physicsActiveComponent, position, this->gameObjectPtr->getSize().y);
                        const Ogre::Real bodyHalfWidth = (std::min)(this->getBodyHalfLength(), 0.5f);
                        const Ogre::Quaternion inverseOrientation = this->physicsActiveComponent->getOrientation().Inverse();
                        const Ogre::Real rayStartHeight = 0.5f;
                        Ogre::Real candidateX = takeOffX;
                        while ((waypoint.x - candidateX) * side > 0.0f)
                        {
                            const Ogre::Vector3 worldOffset(candidateX - side * bodyHalfWidth - position.x, rayStartHeight, 0.0f);
                            const PhysicsActiveComponent::ContactData above = this->physicsActiveComponent->getContactAbove(1, inverseOrientation * worldOffset, false, ceilingCategoryIds, false);
                            const Ogre::Real ceilingY = position.y + rayStartHeight + above.getHeight();
                            if (above.getHeight() >= 100.0f || ceilingY >= neededY)
                            {
                                break;
                            }
                            candidateX += side * 0.1f;
                        }
                        if ((waypoint.x - candidateX) * side <= 0.0f)
                        {
                            candidateX = waypoint.x;
                        }
                        if (Ogre::Math::Abs(candidateX - takeOffX) > 0.01f)
                        {
                            this->debugLog("Take off point moved from " + Ogre::StringConverter::toString(takeOffX) + " to " + Ogre::StringConverter::toString(candidateX) + " (overhang above)");
                        }
                        takeOffX = candidateX;
                        jumpPoint.x = takeOffX;
                    }
                }
                deltaX = jumpPoint.x - position.x;

                // The navmesh only knows the agent radius, but a long body (e.g. a raptor, origin in the middle) stands with its head against
                // a wall, before the origin reaches the start of the jump link in front of it. So if it does not get closer to the link start
                // for a moment, but is within half its body length, it jumps from there.
                bool blocked = false;
                const Ogre::Real reach = tolerance + this->getBodyHalfLength();
                const Ogre::Real distance = Ogre::Math::Abs(deltaX);
                if (distance > tolerance && distance <= reach)
                {
                    if (Ogre::Math::Abs(position.x - this->stuckX) > 0.05f)
                    {
                        this->stuckX = position.x;
                        this->stuckTime = 0.0f;
                    }
                    else
                    {
                        this->stuckTime += dt;
                    }
                    blocked = this->stuckTime >= 0.2f;
                }
                else
                {
                    this->stuckX = position.x;
                    this->stuckTime = 0.0f;
                }

                if (distance <= tolerance || true == blocked)
                {
                    if (true == blocked)
                    {
                        this->debugLog("Blocked " + Ogre::StringConverter::toString(distance) + " m before the take off point " + Ogre::StringConverter::toString(jumpPoint) + ", jumps from here");
                    }
                    this->stuckTime = 0.0f;
                    this->jumpTo(jumpPoint, this->path[this->waypointIndex + 1], blocked);
                    // The path goes on behind the end of the link.
                    this->waypointIndex += 2;
                    return;
                }
                break;
            }

            // Only x counts, the agent stays in its lane (z) and the height comes from the ground.
            if (Ogre::Math::Abs(deltaX) <= tolerance)
            {
                ++this->waypointIndex;
                continue;
            }
            break;
        }

        if (this->waypointIndex >= this->path.size())
        {
            this->arrived();
            return;
        }

        const int direction = deltaX > 0.0f ? 1 : -1;
        this->face(direction);

        // Stuck while running: e.g. it hangs with the belly on the corner of a block, the front legs in the air (Level16). The latch into that
        // contact is limited (PhysicsActiveComponent::limitLatchIntoContacts), so it neither walks on nor falls. If it does not move for half a
        // second, it gets a nudge in its running direction, a bit up and forward, and lands like after a jump (new path from there).
        this->isRunning = true;
        if (false == this->wasRunning || Ogre::Math::Abs(position.x - this->runStuckX) > 0.1f)
        {
            this->runStuckX = position.x;
            this->runStuckTime = 0.0f;
        }
        else
        {
            this->runStuckTime += dt;
        }

        if (this->runStuckTime >= 0.5f)
        {
            this->runStuckX = position.x;
            this->runStuckTime = 0.0f;

            Ogre::Real gravity = -this->physicsActiveComponent->getGravity().y;
            if (gravity < 0.1f)
            {
                gravity = 9.81f;
            }
            // About 0.4 m up, enough to lift the belly over the corner.
            const Ogre::Real nudgeUp = Ogre::Math::Sqrt(2.0f * gravity * 0.4f);
            const Ogre::Real nudgeX = static_cast<Ogre::Real>(direction) * (std::max)(this->chaseSpeed->getReal() * 0.5f, 2.0f);
            const Ogre::Vector3 nudgeVelocity(nudgeX, nudgeUp, 0.0f);

            this->physicsActiveComponent->applyRequiredForceForJumpVelocity(nudgeVelocity);
            // Latched too, else the steering velocity latched before pulls it back, see jumpTo.
            this->physicsActiveComponent->applyRequiredForceForVelocity(nudgeVelocity);

            this->debugLog("Stuck at " + Ogre::StringConverter::toString(position) + ", nudged with velocity " + Ogre::StringConverter::toString(nudgeVelocity));

            this->inAir = true;
            this->airTime = 0.0f;
            this->airVelocityX = nudgeX;
            this->airHoldTime = 0.0f;
            this->airStillTime = 0.0f;
            this->airIsDrop = false;
            this->airStartY = position.y;
            this->isRunning = false;
            this->playAnimation(AnimationBlenderV2::ANIM_JUMP_START);
            return;
        }

        this->moveHorizontally(static_cast<Ogre::Real>(direction) * this->chaseSpeed->getReal());
        this->playAnimation(AnimationBlenderV2::ANIM_RUN);
    }

    Ogre::Real AiNavChaseComponent2D::getBodyHalfLength(void) const
    {
        // The size of the mesh, the body turns about y, so the longer side of x and z is its length.
        const Ogre::Vector3 size = this->gameObjectPtr->getSize();
        return Ogre::Math::Clamp((std::max)(size.x, size.z) * 0.5f, 0.0f, 3.0f);
    }

    void AiNavChaseComponent2D::jumpTo(const Ogre::Vector3& linkStart, const Ogre::Vector3& navLinkEnd, bool blocked)
    {
        // Landing Inset: a jump up aims this much further onto the upper block (only up, a drop and a jump on the same level stay as they are).
        // The edge itself (navLinkEnd minus the agent radius) is still taken from the real end of the link, see the hold time below.
        Ogre::Vector3 linkEnd = navLinkEnd;
        if (this->landingInset->getReal() > 0.0f && navLinkEnd.y - linkStart.y > 0.5f && Ogre::Math::Abs(navLinkEnd.x - linkStart.x) > 0.01f)
        {
            linkEnd.x += ((navLinkEnd.x > linkStart.x) ? 1.0f : -1.0f) * this->landingInset->getReal();
        }

        Ogre::Real gravity = -this->physicsActiveComponent->getGravity().y;
        if (gravity < 0.1f)
        {
            gravity = 9.81f;
        }

        const Ogre::Vector3 position = this->physicsActiveComponent->getPosition();
        // Height of the ground the body really stands on (the navmesh start point may be a different level, e.g. a platform below), the
        // origin of the body may sit anywhere.
        Ogre::Real startY = linkStart.y;
        const Ogre::Vector3 ground = this->projectToGround(position);
        if (ground != position)
        {
            startY = ground.y;
        }
        const Ogre::Real deltaY = linkEnd.y - startY;
        const Ogre::Real deltaX = linkEnd.x - position.x;

        Ogre::Real verticalSpeed = 0.0f;
        Ogre::Real flightTime = 0.0f;
        bool isDrop = false;

        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());

        if (deltaY > -0.5f)
        {
            // Up (or a gap on the same level): apex 'Jump Clearance' above the higher end.
            Ogre::Real apex = (std::max)(deltaY, 0.0f) + this->jumpClearance->getReal();

            // Head room: a platform above (e.g. a ramp over stairs). The full apex would bump the head against it, the body falls back on
            // the same spot and jumps again and again. So never higher than the ceiling allows, but at least a bit above the upper end.
            //
            // Attention (Level33, Lax 2026-12-07: the lions did not get onto blocks in the low corridors of the labyrinth, although there was
            // plenty of room above the block): formerly only the ceiling straight above the take off point was measured, minus the height of
            // the MESH. In a corridor that ceiling is low, so the apex was cut down to about 0.3 m above the upper end, although the apex of a
            // jump up is reached above the block, not above the take off point. Now:
            //   - the body height is the height of the collision (getCollisionHeight), not the one of the mesh,
            //   - the ceiling above the take off point only has to let the body rise until its feet are just above the upper end (that is
            //     what happens there, the hold phase), then the body moves over the block,
            //   - the apex is limited by the ceiling above the upper end of the link (the landing point).
            // A ceiling that is low above the take off point too (lower than the upper end plus the body) limits the apex as before.
            const Ogre::Real rayStart = 0.5f;
            const Ogre::Real bodyHeight = getCollisionHeight(this->physicsActiveComponent, position, this->gameObjectPtr->getSize().y);
            const Ogre::Real noLimit = 10000.0f;
            const Ogre::Real minimumApex = (std::max)(deltaY, 0.0f) + 0.3f;

            Ogre::Real takeOffLimit = noLimit;
            Ogre::Real takeOffCeilingY = noLimit;
            const PhysicsActiveComponent::ContactData aboveTakeOff = this->physicsActiveComponent->getContactAbove(0, Ogre::Vector3(0.0f, rayStart, 0.0f), false, categoryIds, false);
            if (aboveTakeOff.getHeight() < 100.0f)
            {
                takeOffCeilingY = position.y + rayStart + aboveTakeOff.getHeight();
                takeOffLimit = takeOffCeilingY - (startY + bodyHeight) - 0.05f;
            }

            Ogre::Real landingLimit = noLimit;
            Ogre::Real landingCeilingY = noLimit;
            if (deltaY > 0.2f)
            {
                // The ray starts above the upper end of the link (world offset, turned into the local space of the body).
                const Ogre::Quaternion inverseOrientation = this->physicsActiveComponent->getOrientation().Inverse();
                const Ogre::Vector3 worldOffset(linkEnd.x - position.x, linkEnd.y + rayStart - position.y, 0.0f);
                const PhysicsActiveComponent::ContactData aboveLanding = this->physicsActiveComponent->getContactAbove(1, inverseOrientation * worldOffset, false, categoryIds, false);
                if (aboveLanding.getHeight() < 100.0f)
                {
                    landingCeilingY = linkEnd.y + rayStart + aboveLanding.getHeight();
                    landingLimit = landingCeilingY - (startY + bodyHeight) - 0.05f;
                }
            }

            Ogre::Real apexLimit = takeOffLimit;
            if (deltaY > 0.2f && takeOffLimit >= deltaY + 0.1f)
            {
                // Room enough above the take off point for the hold phase: the ceiling above the block decides.
                apexLimit = landingLimit;
            }
            else
            {
                apexLimit = (std::min)(takeOffLimit, landingLimit);
            }

            if (apexLimit < apex)
            {
                apex = (std::max)(apexLimit, minimumApex);
                this->debugLog("Jump apex limited to " + Ogre::StringConverter::toString(apex) + " (body height " + Ogre::StringConverter::toString(bodyHeight) + ", ceiling above take off " + Ogre::StringConverter::toString(takeOffCeilingY) +
                               ", above landing " + Ogre::StringConverter::toString(landingCeilingY) + ")");
            }
            verticalSpeed = Ogre::Math::Sqrt(2.0f * gravity * apex);
            flightTime = verticalSpeed / gravity + Ogre::Math::Sqrt(2.0f * (apex - deltaY) / gravity);
        }
        else
        {
            // Down: a small hop off the edge, then falling.
            // Attention: Was 1.5 m/s up. Together with the slowed fall (see updateAir) the raptor floated over the edge first. Getting off the
            // edge is done by the horizontal speed below and by the landing check (isDown), the hop only lifts the feet over the corner.
            isDrop = true;
            verticalSpeed = 0.75f;
            flightTime = (verticalSpeed + Ogre::Math::Sqrt(verticalSpeed * verticalSpeed + 2.0f * gravity * (-deltaY))) / gravity;
        }

        // Up: the front of the long body (head) must not reach the upper edge, before the feet are above it, else it rubs along the wall or
        // hits an overhanging platform from below. So it rises straight up for a moment (holdTime) and moves over afterwards. Only as long as
        // needed: a platform above its back (e.g. a block above) is left as early as possible.
        Ogre::Real holdTime = 0.0f;
        if (false == isDrop && deltaY > 0.2f)
        {
            const Ogre::Real side = (deltaX >= 0.0f) ? 1.0f : -1.0f;
            Ogre::Real agentRadius = 0.3f;
            OgreRecastModule* ogreRecastModule = AppStateManager::getSingletonPtr()->getOgreRecastModule();
            if (nullptr != ogreRecastModule && nullptr != ogreRecastModule->getOgreRecast())
            {
                agentRadius = ogreRecastModule->getOgreRecast()->getAgentRadius();
            }
            const Ogre::Real edgeX = navLinkEnd.x - side * agentRadius;
            const Ogre::Real frontDistance = (edgeX - (position.x + side * this->getBodyHalfLength())) * side;
            const Ogre::Real distance = Ogre::Math::Abs(deltaX);

            // Time until the feet are 0.1 above the upper end.
            const Ogre::Real climb = deltaY + 0.1f;
            const Ogre::Real root = Ogre::Math::Sqrt((std::max)(verticalSpeed * verticalSpeed - 2.0f * gravity * climb, 0.0f));
            const Ogre::Real topTime = (verticalSpeed - root) / gravity;

            if (true == blocked || frontDistance <= 0.0f)
            {
                holdTime = topTime;
            }
            else if (distance > frontDistance)
            {
                // Moving with distance / (flightTime - holdTime) after the hold, the front reaches the edge at topTime.
                holdTime = (distance * topTime - frontDistance * flightTime) / (distance - frontDistance);
                holdTime = Ogre::Math::Clamp(holdTime, 0.0f, topTime);
            }
            holdTime = (std::min)(holdTime, flightTime * 0.75f);
        }

        Ogre::Real horizontalSpeed = (flightTime - holdTime > 0.0f) ? deltaX / (flightTime - holdTime) : 0.0f;
        const Ogre::Real maxSpeedX = this->maxJumpSpeedX->getReal();
        horizontalSpeed = Ogre::Math::Clamp(horizontalSpeed, -maxSpeedX, maxSpeedX);
        // Enough speed to get the body clear of the edge it drops from: it runs off the edge (at most with its chase speed), it does not
        // step off slowly.
        const Ogre::Real minimumDropSpeedX = (std::min)((std::max)(this->chaseSpeed->getReal() * 0.5f, 1.5f), (std::max)(maxSpeedX, 1.5f));
        if (true == isDrop && Ogre::Math::Abs(horizontalSpeed) < minimumDropSpeedX)
        {
            const int direction = (Ogre::Math::Abs(deltaX) > 0.01f) ? (deltaX > 0.0f ? 1 : -1) : this->facingDirection;
            horizontalSpeed = static_cast<Ogre::Real>(direction) * minimumDropSpeedX;
        }

        if (Ogre::Math::Abs(horizontalSpeed) > 0.01f)
        {
            this->face(horizontalSpeed > 0.0f ? 1 : -1);
        }

        // Distance of the ground ray while standing, the landing is detected against it (the agent stands on the ground right now).
        const Ogre::Real takeOffHeight = this->physicsActiveComponent->getContactBelow(0, Ogre::Vector3(0.0f, 0.5f, 0.0f), false, categoryIds, false).getHeight();
        this->groundHeight = (std::min)(takeOffHeight, 1.5f);
        this->hasGroundHeight = true;

        const Ogre::Vector3 jumpVelocity((holdTime > 0.0f) ? 0.0f : horizontalSpeed, verticalSpeed, 0.0f);
        this->physicsActiveComponent->applyRequiredForceForJumpVelocity(jumpVelocity);
        // Attention: the jump velocity must be latched too, else the steering velocity latched before pulls the body down in the next substeps.
        this->physicsActiveComponent->applyRequiredForceForVelocity(jumpVelocity);

        this->debugLog(Ogre::String((true == isDrop) ? "Drop" : "Jump") + " from " + Ogre::StringConverter::toString(position) + " with velocity " + Ogre::StringConverter::toString(jumpVelocity) + " to " + Ogre::StringConverter::toString(linkEnd) +
                       ((holdTime > 0.0f) ? ", over the obstacle after " + Ogre::StringConverter::toString(holdTime) + " s with " + Ogre::StringConverter::toString(horizontalSpeed) + " m/s" : Ogre::String()));

        this->inAir = true;
        this->airTime = 0.0f;
        this->airVelocityX = horizontalSpeed;
        this->airHoldTime = holdTime;
        this->airStillTime = 0.0f;
        this->airIsDrop = isDrop;
        this->airStartY = position.y;
        this->playAnimation(true == isDrop ? AnimationBlenderV2::ANIM_FALL : AnimationBlenderV2::ANIM_JUMP_START);

        if (this->jumpClosureFunction.is_valid())
        {
            try
            {
                luabind::call_function<void>(this->jumpClosureFunction, jumpVelocity, isDrop);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[AiNavChaseComponent2D] Caught error in 'reactOnJump' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        }
    }

    void AiNavChaseComponent2D::updateAir(Ogre::Real dt)
    {
        this->airTime += dt;

        // Keeps the horizontal speed of the jump, the vertical one is left to gravity. After a blocked take off it first rises straight up,
        // else it would rub along the obstacle.
        this->moveHorizontally((this->airTime < this->airHoldTime) ? 0.0f : this->airVelocityX);
        // Attention: moveHorizontally latches the CURRENT vertical speed, the physics pulls the body back to it in every substep and adds only one
        // substep of gravity on top. That made it fall very slowly (unnatural, see the drops in Level16). While it comes down, the latch steers
        // only sideways, gravity acts fully. Not while rising: the jump arcs are tuned with the latched take off and stay as they are.
        if (this->physicsActiveComponent->getVelocity().y < 0.0f)
        {
            this->physicsActiveComponent->setVerticalLatchFree();
        }
        // Keeps turning to the jump direction (it may have walked back to the take off point, facing away).
        if (Ogre::Math::Abs(this->airVelocityX) > 0.01f)
        {
            this->face(this->airVelocityX > 0.0f ? 1 : -1);
        }

        if (this->physicsActiveComponent->getVelocity().y < -0.5f)
        {
            this->playAnimation(AnimationBlenderV2::ANIM_FALL);
        }

        // Caught on an edge (e.g. the body hangs with the belly on a corner): it neither rises nor falls any more.
        if (this->airTime > 0.3f && Ogre::Math::Abs(this->physicsActiveComponent->getVelocity().y) < 0.1f)
        {
            this->airStillTime += dt;
        }
        else
        {
            this->airStillTime = 0.0f;
        }

        // Attention: a drop is only a small hop (1.5 m/s up) with 1.5 m/s sideways. After 0.15 s the long body was still on the edge it drops
        // from, so the ground ray said "landed" (or the belly lay still on the corner, airStillTime). The new path from there led back to the
        // start of the drop link, it walked back and dropped again: the log showed "Drop from 40.88 16.88 ... to 41.5 9.1" over and over, the
        // raptor never got off the platform. So a drop has only landed (or is caught) once the body is really below the take off height,
        // until then it keeps moving off the edge. The time limit is shorter for a drop, in case something really holds it on the edge.
        const Ogre::Real dropLandedDepth = 0.5f;
        const bool isDown = false == this->airIsDrop || this->physicsActiveComponent->getPosition().y < this->airStartY - dropLandedDepth;
        const Ogre::Real maxAirTime = (true == this->airIsDrop) ? 2.0f : 5.0f;

        // Not right after the take off, the body is still at the ground height then.
        const bool landed = this->airTime > 0.15f && true == isDown && true == this->isGrounded();
        if (true == landed || (true == isDown && this->airStillTime > 0.3f) || this->airTime > maxAirTime)
        {
            if (true == this->airIsDrop && false == isDown)
            {
                this->debugLog("Drop did not get off the edge at " + Ogre::StringConverter::toString(this->physicsActiveComponent->getPosition()));
            }
            this->inAir = false;
            this->airVelocityX = 0.0f;
            this->airHoldTime = 0.0f;
            this->airStillTime = 0.0f;
            this->airIsDrop = false;
            // From where it landed: if the jump fell short, the new path leads back to the link.
            this->repathTimer = 0.0f;
            this->hasRequestedGoal = false;
            this->playAnimation(AnimationBlenderV2::ANIM_JUMP_END);
            this->callClosure(this->landedClosureFunction, "reactOnLanded");
        }
    }

    void AiNavChaseComponent2D::clearPath(void)
    {
        if (false == this->path.empty())
        {
            this->drawPathLine(false);
        }
        this->path.clear();
        this->pathFlags.clear();
        this->waypointIndex = 0;
    }

    void AiNavChaseComponent2D::drawPathLine(bool draw)
    {
        if (false == this->drawPath->getBool() || nullptr == this->gameObjectPtr)
        {
            return;
        }

        std::vector<Ogre::Vector3> points;
        if (true == draw)
        {
            points.reserve(this->path.size() * 4);
            for (size_t i = 0; i < this->path.size(); i++)
            {
                const bool linkStart = i < this->pathFlags.size() && 0 != (this->pathFlags[i] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) && i + 1 < this->path.size() && false == this->isWalkLink(i);
                points.emplace_back(this->path[i]);
                if (true == linkStart)
                {
                    this->appendJumpArc(points, this->path[i], this->path[i + 1]);
                }
            }
        }

        Ogre::SceneManager* sceneManager = this->gameObjectPtr->getSceneManager();
        if (nullptr == this->pathLineObject)
        {
            if (points.size() < 2)
            {
                return;
            }
            // Created once, afterwards only the points are replaced.
            Ogre::SceneNode* lineNode = nullptr;
            Ogre::ManualObject* lineObject = nullptr;
            NOWA::GraphicsModule::RenderCommand createCommand = [sceneManager, &lineNode, &lineObject]()
            {
                lineNode = sceneManager->getRootSceneNode()->createChildSceneNode();
                lineObject = sceneManager->createManualObject();
                lineObject->setQueryFlags(0 << 0);
                lineObject->setRenderQueueGroup(NOWA::RENDER_QUEUE_V2_MESH);
                lineObject->setCastShadows(false);
                lineNode->attachObject(lineObject);
            };
            NOWA::GraphicsModule::getInstance()->enqueueAndWait(std::move(createCommand), "AiNavChaseComponent2D::createPathLine");
            this->pathLineNode = lineNode;
            this->pathLineObject = lineObject;
        }

        // Attention: the pointer is captured, never this.
        Ogre::ManualObject* lineObject = this->pathLineObject;
        NOWA::GraphicsModule::RenderCommand renderCommand = [lineObject, points]()
        {
            lineObject->clear();
            if (points.size() < 2)
            {
                return;
            }
            lineObject->begin("GreenNoLighting", Ogre::OperationType::OT_LINE_STRIP);
            for (size_t i = 0; i < points.size(); i++)
            {
                // A bit above the ground, else the line flickers in the floor.
                lineObject->position(points[i] + Ogre::Vector3(0.0f, 0.1f, 0.0f));
                lineObject->index(static_cast<Ogre::uint32>(i));
            }
            lineObject->end();
        };
        NOWA::GraphicsModule::getInstance()->enqueue(std::move(renderCommand), "AiNavChaseComponent2D::drawPathLine");
    }

    bool AiNavChaseComponent2D::isWalkLink(size_t index) const
    {
        // A seam link (two height layers of the navmesh meet on one platform): short and flat, the agent just walks over it.
        if (index + 1 >= this->path.size())
        {
            return false;
        }
        const Ogre::Vector3& start = this->path[index];
        const Ogre::Vector3& end = this->path[index + 1];
        return Ogre::Math::Abs(end.y - start.y) < 0.5f && Ogre::Math::Abs(end.x - start.x) < 1.0f;
    }

    void AiNavChaseComponent2D::appendJumpArc(std::vector<Ogre::Vector3>& points, const Ogre::Vector3& start, const Ogre::Vector3& end) const
    {
        Ogre::Real gravity = 9.81f;
        if (nullptr != this->physicsActiveComponent && -this->physicsActiveComponent->getGravity().y > 0.1f)
        {
            gravity = -this->physicsActiveComponent->getGravity().y;
        }

        const Ogre::Real deltaY = end.y - start.y;
        Ogre::Real verticalSpeed = 1.5f;
        Ogre::Real flightTime = 0.0f;
        if (deltaY > -0.5f)
        {
            const Ogre::Real apex = (std::max)(deltaY, 0.0f) + this->jumpClearance->getReal();
            verticalSpeed = Ogre::Math::Sqrt(2.0f * gravity * apex);
            flightTime = verticalSpeed / gravity + Ogre::Math::Sqrt(2.0f * (apex - deltaY) / gravity);
        }
        else
        {
            flightTime = (verticalSpeed + Ogre::Math::Sqrt(verticalSpeed * verticalSpeed + 2.0f * gravity * (-deltaY))) / gravity;
        }

        // The end point itself follows as the next path point.
        const int steps = 12;
        for (int i = 1; i < steps; i++)
        {
            const Ogre::Real t = flightTime * static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(steps);
            const Ogre::Real f = static_cast<Ogre::Real>(i) / static_cast<Ogre::Real>(steps);
            points.emplace_back(start.x + (end.x - start.x) * f, start.y + verticalSpeed * t - 0.5f * gravity * t * t, start.z + (end.z - start.z) * f);
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Body
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    int AiNavChaseComponent2D::getFacingSign(void) const
    {
        const Ogre::Vector3 forward = this->gameObjectPtr->getOrientation() * this->gameObjectPtr->getDefaultDirection();
        if (forward.x > 0.1f)
        {
            return 1;
        }
        else if (forward.x < -0.1f)
        {
            return -1;
        }
        return 0;
    }

    void AiNavChaseComponent2D::face(int direction)
    {
        if (0 != direction)
        {
            this->facingDirection = direction;
        }

        // The yaw that turns the default direction to +X or -X.
        const Ogre::Vector3 defaultDirection = this->gameObjectPtr->getDefaultDirection();
        const Ogre::Vector3 wanted(static_cast<Ogre::Real>(this->facingDirection), 0.0f, 0.0f);
        const Ogre::Quaternion targetOrientation = Ogre::Vector3(defaultDirection.x, 0.0f, defaultDirection.z).normalisedCopy().getRotationTo(wanted, Ogre::Vector3::UNIT_Y);

        // Yaw error between the current forward direction and the wanted side.
        const Ogre::Vector3 forward = this->physicsActiveComponent->getOrientation() * defaultDirection;
        Ogre::Vector3 forwardFlat(forward.x, 0.0f, forward.z);
        Ogre::Real angle = 0.0f;
        if (forwardFlat.squaredLength() > 0.0001f)
        {
            forwardFlat.normalise();
            angle = Ogre::Math::ACos(Ogre::Math::Clamp(forwardFlat.dotProduct(wanted), -1.0f, 1.0f)).valueDegrees();
        }

        // Turn stuck detection (as in AiHuntComponent2D): a long body sweeps through the depth while turning and contacts can stop the
        // turn at about 90 degrees. If the yaw error does not get smaller for a moment, the agent is snapped to the side.
        const Ogre::Real STUCK_ANGLE = 5.0f;
        const Ogre::Real PROGRESS_ANGLE = 2.0f;
        const Ogre::Real STUCK_TIME = 0.3f;
        if (this->turnWantedDirection != this->facingDirection || angle <= STUCK_ANGLE)
        {
            this->turnWantedDirection = this->facingDirection;
            this->turnBestAngle = angle;
            this->turnStuckTime = 0.0f;
        }
        else if (angle < this->turnBestAngle - PROGRESS_ANGLE || angle > this->turnBestAngle + 10.0f)
        {
            this->turnBestAngle = angle;
            this->turnStuckTime = 0.0f;
        }
        else
        {
            this->turnStuckTime += this->lastDt;
            if (this->turnStuckTime >= STUCK_TIME)
            {
                this->snapToSide(this->facingDirection);
                return;
            }
        }

        // Called every frame: the omega is latched by the physics and only applyOmegaForceRotateTo releases it again.
        this->physicsActiveComponent->applyOmegaForceRotateTo(targetOrientation, Ogre::Vector3(0.0f, 1.0f, 0.0f), this->turnStrength->getReal());
    }

    void AiNavChaseComponent2D::snapToSide(int direction)
    {
        if (0 == direction)
        {
            return;
        }

        this->facingDirection = direction;

        const Ogre::Vector3 defaultDirection = this->gameObjectPtr->getDefaultDirection();
        const Ogre::Vector3 wanted(static_cast<Ogre::Real>(direction), 0.0f, 0.0f);
        const Ogre::Quaternion targetOrientation = Ogre::Vector3(defaultDirection.x, 0.0f, defaultDirection.z).normalisedCopy().getRotationTo(wanted, Ogre::Vector3::UNIT_Y);

        this->physicsActiveComponent->applyOmegaForce(Ogre::Vector3::ZERO);
        this->physicsActiveComponent->setOrientation(targetOrientation);

        this->turnWantedDirection = direction;
        this->turnBestAngle = 0.0f;
        this->turnStuckTime = 0.0f;
    }

    void AiNavChaseComponent2D::moveHorizontally(Ogre::Real velocityX)
    {
        // The horizontal velocity is latched by the physics, the vertical one is left to gravity and jumps. z = 0 keeps the agent in its lane.
        this->physicsActiveComponent->applyRequiredForceForVelocity(Ogre::Vector3(velocityX, this->physicsActiveComponent->getVelocity().y, 0.0f));
    }

    bool AiNavChaseComponent2D::isGrounded(void)
    {
        const Ogre::Real verticalSpeed = this->physicsActiveComponent->getVelocity().y;
        // Rising is never standing.
        if (verticalSpeed > 1.0f)
        {
            return false;
        }

        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());

        // Ray from half a meter above the origin straight down, compared with the same ray at the take off. So it does not depend on where
        // the origin of the body sits.
        // Attention: the height is not learned from a vertical speed near 0 any more: the log showed landings right at the apex of the jumps
        // (the fall back 'vertical speed < 0.3' is true there), so the agent stopped in the air and fell down in front of the block.
        const Ogre::Real height = this->physicsActiveComponent->getContactBelow(0, Ogre::Vector3(0.0f, 0.5f, 0.0f), false, categoryIds, false).getHeight();
        const Ogre::Real standHeight = (true == this->hasGroundHeight) ? this->groundHeight : 0.5f;
        return height <= standHeight + 0.3f;
    }

    void AiNavChaseComponent2D::playAnimation(int animationId)
    {
        if (true == this->paused || false == this->autoAnimation->getBool() || nullptr == this->animationBlender)
        {
            return;
        }

        const AnimationBlenderV2::AnimID id = static_cast<AnimationBlenderV2::AnimID>(animationId);

        // Attacks, hit reactions and the roar (started from lua) own the animation while they run.
        const AnimationBlenderV2::AnimID luaOwned[] = {AnimationBlenderV2::ANIM_ATTACK_1, AnimationBlenderV2::ANIM_ATTACK_2, AnimationBlenderV2::ANIM_ATTACK_3, AnimationBlenderV2::ANIM_ATTACK_4, AnimationBlenderV2::ANIM_TAKE_DAMAGE,
            AnimationBlenderV2::ANIM_ROAR};
        for (const auto ownedId : luaOwned)
        {
            if (true == this->animationBlender->hasAnimation(ownedId) && true == this->animationBlender->isAnimationActive(ownedId))
            {
                // Afterwards the own clip has to be blended again.
                this->requestedAnimationId = -1;
                return;
            }
        }

        if (false == this->animationBlender->hasAnimation(id))
        {
            return;
        }

        // isAnimationActive alone cannot tell, which clip really plays: during a cross fade both clips are enabled. So the requested clip is
        // remembered and the blender is only asked as a fall back (e.g. lua blended something else over it in the meantime).
        if (this->requestedAnimationId != animationId || false == this->animationBlender->isAnimationActive(id))
        {
            this->requestedAnimationId = animationId;
            // A landing clip plays once, the others loop.
            const bool loop = AnimationBlenderV2::ANIM_JUMP_END != id && AnimationBlenderV2::ANIM_JUMP_START != id;
            this->animationBlender->blend(id, AnimationBlenderV2::BlendWhileAnimating, 0.15f, loop);
        }
    }

    void AiNavChaseComponent2D::callClosure(luabind::object& closureFunction, const Ogre::String& functionName)
    {
        // Called from update, which runs on the logic thread, so the closure can be called right away.
        if (false == closureFunction.is_valid())
        {
            return;
        }

        try
        {
            luabind::call_function<void>(closureFunction);
        }
        catch (luabind::error& error)
        {
            luabind::object errorMsg(luabind::from_stack(error.state(), -1));
            std::stringstream msg;
            msg << errorMsg;
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[AiNavChaseComponent2D] Caught error in '" + functionName + "' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Attributes
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    void AiNavChaseComponent2D::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (AiNavChaseComponent2D::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (AiNavChaseComponent2D::AttrTargetId() == attribute->getName())
        {
            this->setTargetId(attribute->getULong());
        }
        else if (AiNavChaseComponent2D::AttrAutoChase() == attribute->getName())
        {
            this->setAutoChase(attribute->getBool());
        }
        else if (AiNavChaseComponent2D::AttrAlwaysTrack() == attribute->getName())
        {
            this->setAlwaysTrack(attribute->getBool());
        }
        else if (AiNavChaseComponent2D::AttrChaseSpeed() == attribute->getName())
        {
            this->setChaseSpeed(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrTurnStrength() == attribute->getName())
        {
            this->setTurnStrength(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrStopDistance() == attribute->getName())
        {
            this->setStopDistance(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrSightDistance() == attribute->getName())
        {
            this->setSightDistance(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrSightDistanceVertical() == attribute->getName())
        {
            this->setSightDistanceVertical(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrHearDistance() == attribute->getName())
        {
            this->setHearDistance(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrLoseSightTime() == attribute->getName())
        {
            this->setLoseSightTime(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrRepathInterval() == attribute->getName())
        {
            this->setRepathInterval(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrWaypointTolerance() == attribute->getName())
        {
            this->setWaypointTolerance(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrJumpClearance() == attribute->getName())
        {
            this->setJumpClearance(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrMaxJumpSpeedX() == attribute->getName())
        {
            this->setMaxJumpSpeedX(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrLandingInset() == attribute->getName())
        {
            this->setLandingInset(attribute->getReal());
        }
        else if (AiNavChaseComponent2D::AttrGroundCategories() == attribute->getName())
        {
            this->setGroundCategories(attribute->getString());
        }
        else if (AiNavChaseComponent2D::AttrAutoAnimation() == attribute->getName())
        {
            this->setAutoAnimation(attribute->getBool());
        }
        else if (AiNavChaseComponent2D::AttrDrawPath() == attribute->getName())
        {
            this->setDrawPath(attribute->getBool());
        }
    }

    void AiNavChaseComponent2D::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
    {
        // 2 = int
        // 6 = real
        // 7 = string
        // 8 = vector2
        // 9 = vector3
        // 10 = vector4 -> also quaternion
        // 12 = bool
        GameObjectComponent::writeXML(propertiesXML, doc);

        xml_node<>* propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Activated"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activated->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TargetId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->targetId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AutoChase"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->autoChase->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AlwaysTrack"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->alwaysTrack->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ChaseSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->chaseSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "TurnStrength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->turnStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "StopDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stopDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SightDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sightDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SightDistanceVertical"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->sightDistanceVertical->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "HearDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->hearDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LoseSightTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->loseSightTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RepathInterval"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->repathInterval->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaypointTolerance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waypointTolerance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "JumpClearance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->jumpClearance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MaxJumpSpeedX"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxJumpSpeedX->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LandingInset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->landingInset->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "GroundCategories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->groundCategories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "AutoAnimation"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->autoAnimation->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "DrawPath"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->drawPath->getBool())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String AiNavChaseComponent2D::getClassName(void) const
    {
        return "AiNavChaseComponent2D";
    }

    Ogre::String AiNavChaseComponent2D::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void AiNavChaseComponent2D::setActivated(bool activated)
    {
        // Switched off (e.g. the agent died): it simply stops steering, whoever deactivates it decides what happens to the agent.
        if (false == activated && ChaseState::Idle != this->chaseState)
        {
            this->chaseState = ChaseState::Idle;
            this->clearPath();
        }
        this->activated->setValue(activated);
    }

    bool AiNavChaseComponent2D::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void AiNavChaseComponent2D::setTargetId(unsigned long targetId)
    {
        this->targetId->setValue(targetId);
    }

    unsigned long AiNavChaseComponent2D::getTargetId(void) const
    {
        return this->targetId->getULong();
    }

    void AiNavChaseComponent2D::setAutoChase(bool autoChase)
    {
        this->autoChase->setValue(autoChase);
    }

    bool AiNavChaseComponent2D::getAutoChase(void) const
    {
        return this->autoChase->getBool();
    }

    void AiNavChaseComponent2D::setAlwaysTrack(bool alwaysTrack)
    {
        this->alwaysTrack->setValue(alwaysTrack);
    }

    bool AiNavChaseComponent2D::getAlwaysTrack(void) const
    {
        return this->alwaysTrack->getBool();
    }

    void AiNavChaseComponent2D::setChaseSpeed(Ogre::Real chaseSpeed)
    {
        if (chaseSpeed < 0.0f)
        {
            chaseSpeed = 0.0f;
        }
        this->chaseSpeed->setValue(chaseSpeed);
    }

    Ogre::Real AiNavChaseComponent2D::getChaseSpeed(void) const
    {
        return this->chaseSpeed->getReal();
    }

    void AiNavChaseComponent2D::setTurnStrength(Ogre::Real turnStrength)
    {
        if (turnStrength < 0.1f)
        {
            turnStrength = 0.1f;
        }
        this->turnStrength->setValue(turnStrength);
    }

    Ogre::Real AiNavChaseComponent2D::getTurnStrength(void) const
    {
        return this->turnStrength->getReal();
    }

    void AiNavChaseComponent2D::setStopDistance(Ogre::Real stopDistance)
    {
        if (stopDistance < 0.0f)
        {
            stopDistance = 0.0f;
        }
        this->stopDistance->setValue(stopDistance);
    }

    Ogre::Real AiNavChaseComponent2D::getStopDistance(void) const
    {
        return this->stopDistance->getReal();
    }

    void AiNavChaseComponent2D::setSightDistance(Ogre::Real sightDistance)
    {
        if (sightDistance < 0.0f)
        {
            sightDistance = 0.0f;
        }
        this->sightDistance->setValue(sightDistance);
    }

    Ogre::Real AiNavChaseComponent2D::getSightDistance(void) const
    {
        return this->sightDistance->getReal();
    }

    void AiNavChaseComponent2D::setSightDistanceVertical(Ogre::Real sightDistanceVertical)
    {
        if (sightDistanceVertical < 0.0f)
        {
            sightDistanceVertical = 0.0f;
        }
        this->sightDistanceVertical->setValue(sightDistanceVertical);
    }

    Ogre::Real AiNavChaseComponent2D::getSightDistanceVertical(void) const
    {
        return this->sightDistanceVertical->getReal();
    }

    void AiNavChaseComponent2D::setHearDistance(Ogre::Real hearDistance)
    {
        if (hearDistance < 0.0f)
        {
            hearDistance = 0.0f;
        }
        this->hearDistance->setValue(hearDistance);
    }

    Ogre::Real AiNavChaseComponent2D::getHearDistance(void) const
    {
        return this->hearDistance->getReal();
    }

    void AiNavChaseComponent2D::setLoseSightTime(Ogre::Real loseSightTime)
    {
        if (loseSightTime < 0.0f)
        {
            loseSightTime = 0.0f;
        }
        this->loseSightTime->setValue(loseSightTime);
    }

    Ogre::Real AiNavChaseComponent2D::getLoseSightTime(void) const
    {
        return this->loseSightTime->getReal();
    }

    void AiNavChaseComponent2D::setRepathInterval(Ogre::Real repathInterval)
    {
        if (repathInterval < 0.05f)
        {
            repathInterval = 0.05f;
        }
        this->repathInterval->setValue(repathInterval);
    }

    Ogre::Real AiNavChaseComponent2D::getRepathInterval(void) const
    {
        return this->repathInterval->getReal();
    }

    void AiNavChaseComponent2D::setWaypointTolerance(Ogre::Real waypointTolerance)
    {
        if (waypointTolerance < 0.05f)
        {
            waypointTolerance = 0.05f;
        }
        this->waypointTolerance->setValue(waypointTolerance);
    }

    Ogre::Real AiNavChaseComponent2D::getWaypointTolerance(void) const
    {
        return this->waypointTolerance->getReal();
    }

    void AiNavChaseComponent2D::setJumpClearance(Ogre::Real jumpClearance)
    {
        if (jumpClearance < 0.0f)
        {
            jumpClearance = 0.0f;
        }
        this->jumpClearance->setValue(jumpClearance);
    }

    Ogre::Real AiNavChaseComponent2D::getJumpClearance(void) const
    {
        return this->jumpClearance->getReal();
    }

    void AiNavChaseComponent2D::setMaxJumpSpeedX(Ogre::Real maxJumpSpeedX)
    {
        if (maxJumpSpeedX < 0.5f)
        {
            maxJumpSpeedX = 0.5f;
        }
        this->maxJumpSpeedX->setValue(maxJumpSpeedX);
    }

    Ogre::Real AiNavChaseComponent2D::getMaxJumpSpeedX(void) const
    {
        return this->maxJumpSpeedX->getReal();
    }

    void AiNavChaseComponent2D::setLandingInset(Ogre::Real landingInset)
    {
        this->landingInset->setValue(Ogre::Math::Clamp(landingInset, 0.0f, 3.0f));
    }

    Ogre::Real AiNavChaseComponent2D::getLandingInset(void) const
    {
        return this->landingInset->getReal();
    }

    void AiNavChaseComponent2D::setGroundCategories(const Ogre::String& groundCategories)
    {
        this->groundCategories->setValue(groundCategories);
    }

    Ogre::String AiNavChaseComponent2D::getGroundCategories(void) const
    {
        return this->groundCategories->getString();
    }

    void AiNavChaseComponent2D::setAutoAnimation(bool autoAnimation)
    {
        this->autoAnimation->setValue(autoAnimation);
    }

    bool AiNavChaseComponent2D::getAutoAnimation(void) const
    {
        return this->autoAnimation->getBool();
    }

    void AiNavChaseComponent2D::setDrawPath(bool drawPath)
    {
        if (drawPath == this->drawPath->getBool())
        {
            return;
        }

        // Switched off at runtime (e.g. from Lua): the line has to go away. drawPathLine does nothing once the attribute is false,
        // so it is cleared while the attribute is still true.
        if (false == drawPath)
        {
            this->drawPathLine(false);
        }

        this->drawPath->setValue(drawPath);

        // Switched on while the agent already follows a path: show it at once, not only with the next path search.
        if (true == drawPath && false == this->path.empty())
        {
            this->drawPathLine(true);
        }
    }

    bool AiNavChaseComponent2D::getDrawPath(void) const
    {
        return this->drawPath->getBool();
    }

    void AiNavChaseComponent2D::chaseTarget(void)
    {
        GameObject* target = this->getTarget();
        if (nullptr != target && false == this->hasLastKnownTargetPosition)
        {
            // Told by lua (e.g. after a roar): it knows where the target is.
            this->lastKnownTargetPosition = target->getPosition();
            this->hasLastKnownTargetPosition = true;
        }
        this->enterState(ChaseState::Chase);
    }

    void AiNavChaseComponent2D::moveTo(const Ogre::Vector3& position)
    {
        this->moveToPosition = position;
        this->enterState(ChaseState::MoveTo);
    }

    void AiNavChaseComponent2D::stop(void)
    {
        this->enterState(ChaseState::Idle);
        if (nullptr != this->physicsActiveComponent && false == this->inAir)
        {
            this->moveHorizontally(0.0f);
        }
    }

    void AiNavChaseComponent2D::setPaused(bool paused)
    {
        this->paused = paused;
    }

    bool AiNavChaseComponent2D::isPaused(void) const
    {
        return this->paused;
    }

    Ogre::String AiNavChaseComponent2D::getChaseState(void) const
    {
        switch (this->chaseState)
        {
        case ChaseState::Chase:
            return "Chase";
        case ChaseState::MoveTo:
            return "MoveTo";
        default:
            return "Idle";
        }
    }

    bool AiNavChaseComponent2D::canSeeTarget(void) const
    {
        return this->targetVisible;
    }

    Ogre::Vector3 AiNavChaseComponent2D::getLastKnownTargetPosition(void) const
    {
        return this->lastKnownTargetPosition;
    }

    void AiNavChaseComponent2D::setTargetDucking(bool ducking)
    {
        this->targetDucking = ducking;
    }

    bool AiNavChaseComponent2D::getTargetDucking(void) const
    {
        return this->targetDucking;
    }

    void AiNavChaseComponent2D::notifyNoise(const Ogre::Vector3& position)
    {
        this->lastKnownTargetPosition = position;
        this->hasLastKnownTargetPosition = true;
        if (ChaseState::Chase != this->chaseState)
        {
            this->enterState(ChaseState::Chase);
        }
        else
        {
            // Already chasing: search the new position at once.
            this->repathTimer = 0.0f;
        }
    }

    bool AiNavChaseComponent2D::isJumping(void) const
    {
        return this->inAir;
    }

    bool AiNavChaseComponent2D::hasPath(void) const
    {
        return false == this->path.empty();
    }

    void AiNavChaseComponent2D::faceTarget(void)
    {
        if (nullptr == this->physicsActiveComponent)
        {
            this->resolveComponents();
            if (nullptr == this->physicsActiveComponent)
            {
                return;
            }
        }

        GameObject* target = this->getTarget();
        if (nullptr == target)
        {
            return;
        }

        const Ogre::Real deltaX = target->getPosition().x - this->physicsActiveComponent->getPosition().x;
        if (deltaX > 0.0f)
        {
            this->face(1);
        }
        else if (deltaX < 0.0f)
        {
            this->face(-1);
        }
        else
        {
            this->face(0);
        }
    }

    void AiNavChaseComponent2D::reactOnTargetSeen(luabind::object closureFunction)
    {
        this->targetSeenClosureFunction = closureFunction;
    }

    void AiNavChaseComponent2D::reactOnTargetInReach(luabind::object closureFunction)
    {
        this->targetInReachClosureFunction = closureFunction;
    }

    void AiNavChaseComponent2D::reactOnTargetLost(luabind::object closureFunction)
    {
        this->targetLostClosureFunction = closureFunction;
    }

    void AiNavChaseComponent2D::reactOnArrived(luabind::object closureFunction)
    {
        this->arrivedClosureFunction = closureFunction;
    }

    void AiNavChaseComponent2D::reactOnJump(luabind::object closureFunction)
    {
        this->jumpClosureFunction = closureFunction;
    }

    void AiNavChaseComponent2D::reactOnLanded(luabind::object closureFunction)
    {
        this->landedClosureFunction = closureFunction;
    }

    void AiNavChaseComponent2D::reactOnNoPath(luabind::object closureFunction)
    {
        this->noPathClosureFunction = closureFunction;
    }

    // Lua registration part

    AiNavChaseComponent2D* getAiNavChaseComponent2DFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<AiNavChaseComponent2D>(gameObject->getComponentWithOccurrence<AiNavChaseComponent2D>(occurrenceIndex)).get();
    }

    AiNavChaseComponent2D* getAiNavChaseComponent2D(GameObject* gameObject)
    {
        return makeStrongPtr<AiNavChaseComponent2D>(gameObject->getComponent<AiNavChaseComponent2D>()).get();
    }

    AiNavChaseComponent2D* getAiNavChaseComponent2DFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<AiNavChaseComponent2D>(gameObject->getComponentFromName<AiNavChaseComponent2D>(name)).get();
    }

    void setAiNavChaseComponent2DTargetId(AiNavChaseComponent2D* instance, const Ogre::String& targetId)
    {
        instance->setTargetId(Ogre::StringConverter::parseUnsignedLong(targetId));
    }

    Ogre::String getAiNavChaseComponent2DTargetId(AiNavChaseComponent2D* instance)
    {
        return Ogre::StringConverter::toString(instance->getTargetId());
    }

    void AiNavChaseComponent2D::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<AiNavChaseComponent2D, GameObjectComponent>("AiNavChaseComponent2D")
                .def("setActivated", &AiNavChaseComponent2D::setActivated)
                .def("isActivated", &AiNavChaseComponent2D::isActivated)
                .def("setTargetId", &setAiNavChaseComponent2DTargetId)
                .def("getTargetId", &getAiNavChaseComponent2DTargetId)
                .def("setAutoChase", &AiNavChaseComponent2D::setAutoChase)
                .def("getAutoChase", &AiNavChaseComponent2D::getAutoChase)
                .def("setAlwaysTrack", &AiNavChaseComponent2D::setAlwaysTrack)
                .def("setDrawPath", &AiNavChaseComponent2D::setDrawPath)
                .def("getDrawPath", &AiNavChaseComponent2D::getDrawPath)
                .def("getAlwaysTrack", &AiNavChaseComponent2D::getAlwaysTrack)
                .def("setChaseSpeed", &AiNavChaseComponent2D::setChaseSpeed)
                .def("getChaseSpeed", &AiNavChaseComponent2D::getChaseSpeed)
                .def("setStopDistance", &AiNavChaseComponent2D::setStopDistance)
                .def("getStopDistance", &AiNavChaseComponent2D::getStopDistance)
                .def("chaseTarget", &AiNavChaseComponent2D::chaseTarget)
                .def("moveTo", &AiNavChaseComponent2D::moveTo)
                .def("stop", &AiNavChaseComponent2D::stop)
                .def("setPaused", &AiNavChaseComponent2D::setPaused)
                .def("isPaused", &AiNavChaseComponent2D::isPaused)
                .def("getChaseState", &AiNavChaseComponent2D::getChaseState)
                .def("canSeeTarget", &AiNavChaseComponent2D::canSeeTarget)
                .def("isTargetInReach", &AiNavChaseComponent2D::isTargetInReach)
                .def("getLastKnownTargetPosition", &AiNavChaseComponent2D::getLastKnownTargetPosition)
                .def("setTargetDucking", &AiNavChaseComponent2D::setTargetDucking)
                .def("getTargetDucking", &AiNavChaseComponent2D::getTargetDucking)
                .def("notifyNoise", &AiNavChaseComponent2D::notifyNoise)
                .def("isJumping", &AiNavChaseComponent2D::isJumping)
                .def("hasPath", &AiNavChaseComponent2D::hasPath)
                .def("faceTarget", &AiNavChaseComponent2D::faceTarget)
                .def("reactOnTargetSeen", &AiNavChaseComponent2D::reactOnTargetSeen)
                .def("reactOnTargetInReach", &AiNavChaseComponent2D::reactOnTargetInReach)
                .def("reactOnTargetLost", &AiNavChaseComponent2D::reactOnTargetLost)
                .def("reactOnArrived", &AiNavChaseComponent2D::reactOnArrived)
                .def("reactOnJump", &AiNavChaseComponent2D::reactOnJump)
                .def("reactOnLanded", &AiNavChaseComponent2D::reactOnLanded)
                .def("reactOnNoPath", &AiNavChaseComponent2D::reactOnNoPath)];

        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "class inherits GameObjectComponent", AiNavChaseComponent2D::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setActivated(bool activated)", "Sets whether the chase AI is active. Deactivated, it simply stops steering.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool isActivated()", "Gets whether the chase AI is active.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setTargetId(string id)", "Sets the id of the game object to chase, e.g. player:getId().");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "string getTargetId()", "Gets the id of the game object to chase.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setAutoChase(bool autoChase)", "On: chases by itself when the target is seen and goes idle when lost. Off: lua decides.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool getAutoChase()", "Gets whether the agent chases by itself.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setAlwaysTrack(bool alwaysTrack)", "On: always knows where the target is and chases it from anywhere. Off: only what it sees or hears, the target can hide.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool getAlwaysTrack()", "Gets whether the agent always knows where the target is.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setDrawPath(bool drawPath)",
            "Shows or hides the line of the current path, e.g. as a hint for the player who is chased. Switched on, the path is drawn at once.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool getDrawPath()", "Gets whether the line of the current path is drawn.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setChaseSpeed(float speed)", "Sets the horizontal running speed, e.g. slower while searching.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "float getChaseSpeed()", "Gets the horizontal running speed.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setStopDistance(float distance)", "Sets the horizontal distance to the target at which the agent stands, e.g. the attack reach.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "float getStopDistance()", "Gets the stop distance.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void chaseTarget()", "Chases the target: shortest way while it is visible, else to its last known position.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void moveTo(Vector3 position)", "Runs to the position on the navmesh (e.g. a search point). reactOnArrived is called there.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void stop()", "Stands still (Idle). A jump in the air is finished first.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setPaused(bool paused)", "Paused, the agent keeps its state but stands still and blends no animations, e.g. during an attack.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool isPaused()", "Gets whether the agent is paused.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "string getChaseState()", "Gets the state: 'Idle', 'Chase' or 'MoveTo'.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool canSeeTarget()", "Gets whether the target is visible right now (in sight range and not hidden behind the level).");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool isTargetInReach()", "Gets whether the target is within the stop distance and about the same height.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "Vector3 getLastKnownTargetPosition()", "Gets the position where the target was seen the last time.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void setTargetDucking(bool ducking)", "Tells whether the target ducks. Ducking, it is half as high and can hide behind a block. Call it from the player script.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool getTargetDucking()", "Gets whether the target ducks.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void notifyNoise(Vector3 position)", "A noise at the position: the agent knows this position and chases there.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool isJumping()", "Gets whether the agent is in the air because of a jump or drop link.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "bool hasPath()", "Gets whether the agent has a path to follow.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void faceTarget()", "Turns the agent towards the target (left or right), e.g. during a roar. Call it every frame until it has turned.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void reactOnTargetSeen(func closure)", "Called once when the target becomes visible.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void reactOnTargetInReach(func closure)", "Called once when the target comes into reach (stop distance), e.g. to attack.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void reactOnTargetLost(func closure)", "Called once when the agent reached the last known position without seeing the target, e.g. to search.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void reactOnArrived(func closure)", "Called once when the position of moveTo has been reached.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void reactOnJump(func closure(Vector3 velocity, bool isDrop))", "Called at every jump or drop with the take off velocity.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void reactOnLanded(func closure)", "Called when the agent landed after a jump or drop.");
        LuaScriptApi::getInstance()->addClassToCollection("AiNavChaseComponent2D", "void reactOnNoPath(func closure)", "Called once when there is no way to the goal, e.g. a closed gate.");

        gameObjectClass.def("getAiNavChaseComponent2DFromName", &getAiNavChaseComponent2DFromName);
        gameObjectClass.def("getAiNavChaseComponent2D", (AiNavChaseComponent2D * (*)(GameObject*)) & getAiNavChaseComponent2D);
        gameObjectClass.def("getAiNavChaseComponent2DFromIndex", (AiNavChaseComponent2D * (*)(GameObject*, unsigned int)) & getAiNavChaseComponent2DFromIndex);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AiNavChaseComponent2D getAiNavChaseComponent2DFromIndex(unsigned int occurrenceIndex)",
            "Gets the component by the given occurence index, since a game object may this component maybe several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AiNavChaseComponent2D getAiNavChaseComponent2D()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AiNavChaseComponent2D getAiNavChaseComponent2DFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castAiNavChaseComponent2D", &GameObjectController::cast<AiNavChaseComponent2D>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "AiNavChaseComponent2D castAiNavChaseComponent2D(AiNavChaseComponent2D other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool AiNavChaseComponent2D::canStaticAddComponent(GameObject* gameObject)
    {
        // Needs a body to steer, the navmesh is checked at runtime.
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsActiveComponent>());
        return nullptr != physicsActiveCompPtr && gameObject->getComponentCount<AiNavChaseComponent2D>() < 1;
    }

}; // namespace end
