#include "NOWAPrecompiled.h"
#include "AiHuntComponent2D.h"
#include "OgreNewt_RayCast.h"
#include "gameobject/AiComponents.h"
#include "gameobject/AnimationComponentV2.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "ki/MovingBehavior.h"
#include "main/AppStateManager.h"
#include "main/EventManager.h"
#include "modules/LuaScriptApi.h"
#include "utilities/AnimationBlenderV2.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    AiHuntComponent2D::AiHuntComponent2D() :
        GameObjectComponent(),
        name("AiHuntComponent2D"),
        activated(new Variant(AiHuntComponent2D::AttrActivated(), true, this->attributes)),
        targetId(new Variant(AiHuntComponent2D::AttrTargetId(), static_cast<unsigned long>(0), this->attributes, true)),
        sightDistance(new Variant(AiHuntComponent2D::AttrSightDistance(), Ogre::Real(9.0), this->attributes)),
        sightDistanceVertical(new Variant(AiHuntComponent2D::AttrSightDistanceVertical(), Ogre::Real(3.0), this->attributes)),
        hearDistance(new Variant(AiHuntComponent2D::AttrHearDistance(), Ogre::Real(2.5), this->attributes)),
        loseDistance(new Variant(AiHuntComponent2D::AttrLoseDistance(), Ogre::Real(14.0), this->attributes)),
        loseDistanceVertical(new Variant(AiHuntComponent2D::AttrLoseDistanceVertical(), Ogre::Real(7.0), this->attributes)),
        giveUpTime(new Variant(AiHuntComponent2D::AttrGiveUpTime(), Ogre::Real(3.0), this->attributes)),
        loseSightTime(new Variant(AiHuntComponent2D::AttrLoseSightTime(), Ogre::Real(2.0), this->attributes)),
        chaseSpeed(new Variant(AiHuntComponent2D::AttrChaseSpeed(), Ogre::Real(4.5), this->attributes)),
        turnStrength(new Variant(AiHuntComponent2D::AttrTurnStrength(), Ogre::Real(10.0), this->attributes)),
        stopDistance(new Variant(AiHuntComponent2D::AttrStopDistance(), Ogre::Real(1.4), this->attributes)),
        stopDistanceVertical(new Variant(AiHuntComponent2D::AttrStopDistanceVertical(), Ogre::Real(1.0), this->attributes)),
        jumpDetectSpeed(new Variant(AiHuntComponent2D::AttrJumpDetectSpeed(), Ogre::Real(3.5), this->attributes)),
        maxJumpPoints(new Variant(AiHuntComponent2D::AttrMaxJumpPoints(), static_cast<unsigned int>(8), this->attributes)),
        jumpPointMaxAge(new Variant(AiHuntComponent2D::AttrJumpPointMaxAge(), Ogre::Real(8.0), this->attributes)),
        jumpTriggerDistance(new Variant(AiHuntComponent2D::AttrJumpTriggerDistance(), Ogre::Real(0.35), this->attributes)),
        jumpLevelTolerance(new Variant(AiHuntComponent2D::AttrJumpLevelTolerance(), Ogre::Real(1.0), this->attributes)),
        minJumpSpeed(new Variant(AiHuntComponent2D::AttrMinJumpSpeed(), Ogre::Real(6.0), this->attributes)),
        maxJumpSpeed(new Variant(AiHuntComponent2D::AttrMaxJumpSpeed(), Ogre::Real(16.0), this->attributes)),
        jumpCooldown(new Variant(AiHuntComponent2D::AttrJumpCooldown(), Ogre::Real(0.3), this->attributes)),
        wallCheckDistance(new Variant(AiHuntComponent2D::AttrWallCheckDistance(), Ogre::Real(0.9), this->attributes)),
        obstacleJumpSpeed(new Variant(AiHuntComponent2D::AttrObstacleJumpSpeed(), Ogre::Real(10.0), this->attributes)),
        ledgeCheckDistance(new Variant(AiHuntComponent2D::AttrLedgeCheckDistance(), Ogre::Real(1.0), this->attributes)),
        ledgeDropHeight(new Variant(AiHuntComponent2D::AttrLedgeDropHeight(), Ogre::Real(2.5), this->attributes)),
        groundCategories(new Variant(AiHuntComponent2D::AttrGroundCategories(), Ogre::String("Default+Platform+Conveyor"), this->attributes)),
        autoAnimation(new Variant(AiHuntComponent2D::AttrAutoAnimation(), true, this->attributes)),
        physicsActiveComponent(nullptr),
        animationBlender(nullptr),
        huntState(HuntState::Patrol),
        paused(false),
        waitTimer(0.0f),
        jumpCooldownTimer(0.0f),
        previousX(0.0f),
        facingDirection(1),
        hasGroundHeight(false),
        groundHeight(0.0f),
        previousTargetVerticalSpeed(0.0f),
        measuringJumpPoint(false),
        measuringTime(0.0f),
        targetGroundPosition(Ogre::Vector3::ZERO),
        targetLeftGroundByJump(false),
        targetDropRecorded(false),
        targetStandTime(0.0f),
        dropTimer(0.0f),
        dropDirection(0),
        outOfSightTime(0.0f),
        airCommitted(false),
        airDirection(0),
        airTime(0.0f),
        pathFollowWasAutoAnimated(true),
        lastDt(1.0f / 60.0f),
        turnWantedDirection(0),
        turnBestAngle(0.0f),
        turnStuckTime(0.0f),
        sidewaysTime(0.0f)
    {
        this->activated->setDescription("Whether the hunt AI is active. Deactivated, the component does not steer at all.");
        this->targetId->setDescription("Id of the game object to hunt, usually the player. Can also be set in lua via setTargetId.");
        this->sightDistance->setDescription("Horizontal distance at which the target is seen, only in front of the agent.");
        this->sightDistance->setConstraints(0.0f, 100.0f);
        this->sightDistanceVertical->setDescription("Vertical distance at which the target can still be seen or heard.");
        this->sightDistanceVertical->setConstraints(0.0f, 100.0f);
        this->hearDistance->setDescription("Closer than this the target is noticed from behind too.");
        this->hearDistance->setConstraints(0.0f, 100.0f);
        this->loseDistance->setDescription("Horizontal distance at which the target is lost. The agent stands and watches (wait) for 'Give Up Time' seconds.");
        this->loseDistance->setConstraints(0.0f, 200.0f);
        this->loseDistanceVertical->setDescription("Vertical distance at which the target is lost.");
        this->loseDistanceVertical->setConstraints(0.0f, 200.0f);
        this->giveUpTime->setDescription("Seconds the agent waits for the lost target, then it goes back to its path (AiPathFollowComponent).");
        this->giveUpTime->setConstraints(0.0f, 60.0f);
        this->loseSightTime->setDescription("Seconds the target may be hidden behind the level (ray from the agent to the target) before the agent loses it. "
                                            "Not counted while the agent still follows recorded jump or drop points. 0 = never lost by sight.");
        this->loseSightTime->setConstraints(0.0f, 60.0f);
        this->chaseSpeed->setDescription("Horizontal speed while hunting. Should stay below the MaxSpeed of the physics component.");
        this->chaseSpeed->setConstraints(0.0f, 50.0f);
        this->turnStrength->setDescription("How hard the agent is turned to its running direction (omega force).");
        this->turnStrength->setConstraints(0.1f, 100.0f);
        this->stopDistance->setDescription("Horizontal distance to the target at which the agent stands still, e.g. to attack, so it does not push the target away.");
        this->stopDistance->setConstraints(0.0f, 50.0f);
        this->stopDistanceVertical->setDescription("Vertical distance to the target within which 'Stop Distance' applies.");
        this->stopDistanceVertical->setConstraints(0.0f, 50.0f);
        this->jumpDetectSpeed->setDescription("The target jumped, when its vertical speed goes from about 0 to above this value. Its take off point becomes a jump point the agent jumps at too.");
        this->jumpDetectSpeed->setConstraints(0.1f, 100.0f);
        this->maxJumpPoints->setDescription("Maximum number of remembered jump points.");
        this->jumpPointMaxAge->setDescription("Seconds after which a jump point is forgotten.");
        this->jumpPointMaxAge->setConstraints(0.1f, 120.0f);
        this->jumpTriggerDistance->setDescription("The agent jumps, when it is this close to a jump point (or ran over it).");
        this->jumpTriggerDistance->setConstraints(0.01f, 10.0f);
        this->jumpLevelTolerance->setDescription("A jump point is only used, if it lies within this height of the agent. Else it is dropped.");
        this->jumpLevelTolerance->setConstraints(0.0f, 20.0f);
        this->minJumpSpeed->setDescription("The take off speed of the target is clamped into min/max jump speed.");
        this->minJumpSpeed->setConstraints(0.0f, 100.0f);
        this->maxJumpSpeed->setDescription("The take off speed of the target is clamped into min/max jump speed.");
        this->maxJumpSpeed->setConstraints(0.0f, 100.0f);
        this->jumpCooldown->setDescription("Minimum seconds between two jumps.");
        this->jumpCooldown->setConstraints(0.0f, 10.0f);
        this->wallCheckDistance->setDescription("A wall in front at knee height closer than this is jumped over with 'Obstacle Jump Speed'. 0 = never.");
        this->wallCheckDistance->setConstraints(0.0f, 10.0f);
        this->obstacleJumpSpeed->setDescription("Vertical take off speed for jumping over a wall.");
        this->obstacleJumpSpeed->setConstraints(0.0f, 100.0f);
        this->ledgeCheckDistance->setDescription("How far ahead the ground is checked. 0 = never stop at ledges.");
        this->ledgeCheckDistance->setConstraints(0.0f, 10.0f);
        this->ledgeDropHeight->setDescription("No ground within this height ahead is a ledge: the agent stops there, unless the target is below.");
        this->ledgeDropHeight->setConstraints(0.1f, 100.0f);
        this->groundCategories->setDescription("Categories the rays (ground, wall, ledge) look for.");
        this->autoAnimation->setDescription("Blends the registered animations of the AnimationComponentV2 while hunting: ANIM_RUN, ANIM_IDLE_1, ANIM_JUMP_START, ANIM_FALL and ANIM_WALK_NORTH back on the path. Never while ANIM_ATTACK_1 or "
                                            "ANIM_TAKE_DAMAGE is active.");
    }

    AiHuntComponent2D::~AiHuntComponent2D(void)
    {
    }

    const Ogre::String& AiHuntComponent2D::getName() const
    {
        return this->name;
    }

    void AiHuntComponent2D::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<AiHuntComponent2D>(AiHuntComponent2D::getStaticClassId(), AiHuntComponent2D::getStaticClassName());
    }

    void AiHuntComponent2D::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool AiHuntComponent2D::init(rapidxml::xml_node<>*& propertyElement)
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
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LoseDistance")
        {
            this->loseDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LoseDistanceVertical")
        {
            this->loseDistanceVertical->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "GiveUpTime")
        {
            this->giveUpTime->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LoseSightTime")
        {
            this->loseSightTime->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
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
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "StopDistanceVertical")
        {
            this->stopDistanceVertical->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JumpDetectSpeed")
        {
            this->jumpDetectSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxJumpPoints")
        {
            this->maxJumpPoints->setValue(XMLConverter::getAttribUnsignedInt(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JumpPointMaxAge")
        {
            this->jumpPointMaxAge->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JumpTriggerDistance")
        {
            this->jumpTriggerDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JumpLevelTolerance")
        {
            this->jumpLevelTolerance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinJumpSpeed")
        {
            this->minJumpSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxJumpSpeed")
        {
            this->maxJumpSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "JumpCooldown")
        {
            this->jumpCooldown->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WallCheckDistance")
        {
            this->wallCheckDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ObstacleJumpSpeed")
        {
            this->obstacleJumpSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LedgeCheckDistance")
        {
            this->ledgeCheckDistance->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LedgeDropHeight")
        {
            this->ledgeDropHeight->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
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

        return true;
    }

    GameObjectCompPtr AiHuntComponent2D::clone(GameObjectPtr clonedGameObjectPtr)
    {
        AiHuntComponent2DPtr clonedCompPtr(boost::make_shared<AiHuntComponent2D>());

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setTargetId(this->targetId->getULong());
        clonedCompPtr->setSightDistance(this->sightDistance->getReal());
        clonedCompPtr->setSightDistanceVertical(this->sightDistanceVertical->getReal());
        clonedCompPtr->setHearDistance(this->hearDistance->getReal());
        clonedCompPtr->setLoseDistance(this->loseDistance->getReal());
        clonedCompPtr->setLoseDistanceVertical(this->loseDistanceVertical->getReal());
        clonedCompPtr->setGiveUpTime(this->giveUpTime->getReal());
        clonedCompPtr->setLoseSightTime(this->loseSightTime->getReal());
        clonedCompPtr->setChaseSpeed(this->chaseSpeed->getReal());
        clonedCompPtr->setTurnStrength(this->turnStrength->getReal());
        clonedCompPtr->setStopDistance(this->stopDistance->getReal());
        clonedCompPtr->setStopDistanceVertical(this->stopDistanceVertical->getReal());
        clonedCompPtr->setJumpDetectSpeed(this->jumpDetectSpeed->getReal());
        clonedCompPtr->setMaxJumpPoints(this->maxJumpPoints->getUInt());
        clonedCompPtr->setJumpPointMaxAge(this->jumpPointMaxAge->getReal());
        clonedCompPtr->setJumpTriggerDistance(this->jumpTriggerDistance->getReal());
        clonedCompPtr->setJumpLevelTolerance(this->jumpLevelTolerance->getReal());
        clonedCompPtr->setMinJumpSpeed(this->minJumpSpeed->getReal());
        clonedCompPtr->setMaxJumpSpeed(this->maxJumpSpeed->getReal());
        clonedCompPtr->setJumpCooldown(this->jumpCooldown->getReal());
        clonedCompPtr->setWallCheckDistance(this->wallCheckDistance->getReal());
        clonedCompPtr->setObstacleJumpSpeed(this->obstacleJumpSpeed->getReal());
        clonedCompPtr->setLedgeCheckDistance(this->ledgeCheckDistance->getReal());
        clonedCompPtr->setLedgeDropHeight(this->ledgeDropHeight->getReal());
        clonedCompPtr->setGroundCategories(this->groundCategories->getString());
        clonedCompPtr->setAutoAnimation(this->autoAnimation->getBool());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool AiHuntComponent2D::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[AiHuntComponent2D] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool AiHuntComponent2D::connect(void)
    {
        GameObjectComponent::connect();

        this->huntState = HuntState::Patrol;
        this->paused = false;
        this->waitTimer = 0.0f;
        this->jumpCooldownTimer = 0.0f;
        this->hasGroundHeight = false;
        this->groundHeight = 0.0f;
        this->jumpPoints.clear();
        this->measuringJumpPoint = false;
        this->measuringTime = 0.0f;
        this->previousTargetVerticalSpeed = 0.0f;

        this->resolveComponents();

        this->facingDirection = this->getFacingSign();
        if (0 == this->facingDirection)
        {
            this->facingDirection = 1;
        }

        return true;
    }

    bool AiHuntComponent2D::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->huntState = HuntState::Patrol;
        this->jumpPoints.clear();
        this->physicsActiveComponent = nullptr;
        this->animationBlender = nullptr;
        this->movingBehavior.reset();

        // The closures belong to the lua script, which is gone after the simulation stopped.
        this->huntStartedClosureFunction = luabind::object();
        this->targetLostClosureFunction = luabind::object();
        this->huntEndedClosureFunction = luabind::object();
        this->jumpClosureFunction = luabind::object();
        return true;
    }

    bool AiHuntComponent2D::onCloned(void)
    {
        return true;
    }

    void AiHuntComponent2D::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
    }

    void AiHuntComponent2D::onOtherComponentRemoved(unsigned int index)
    {
        // A removed physics or animation component must never be used again.
        this->physicsActiveComponent = nullptr;
        this->animationBlender = nullptr;
        this->movingBehavior.reset();
    }

    void AiHuntComponent2D::onOtherComponentAdded(unsigned int index)
    {
    }

    void AiHuntComponent2D::resolveComponents(void)
    {
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
        this->physicsActiveComponent = (nullptr != physicsActiveCompPtr) ? physicsActiveCompPtr.get() : nullptr;

        auto animationCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AnimationComponentV2>());
        this->animationBlender = (nullptr != animationCompPtr) ? animationCompPtr->getAnimationBlender() : nullptr;

        // Attention: the moving behavior is created by the AiPathFollowComponent itself and may not exist yet at connect, hence it is
        // looked up again in update as long as it is missing.
        auto pathFollowCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<AiPathFollowComponent>());
        if (nullptr != pathFollowCompPtr)
        {
            this->movingBehavior = pathFollowCompPtr->getMovingBehavior();
        }
    }

    GameObject* AiHuntComponent2D::getTarget(void) const
    {
        if (0 == this->targetId->getULong())
        {
            return nullptr;
        }
        // Looked up every frame by id and never kept: the target may be deleted at any time.
        GameObjectPtr targetGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->targetId->getULong());
        return targetGameObjectPtr.get();
    }

    PhysicsActiveComponent* AiHuntComponent2D::getTargetPhysics(void) const
    {
        GameObject* target = this->getTarget();
        if (nullptr == target)
        {
            return nullptr;
        }
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(target->getComponent<PhysicsActiveComponent>());
        return (nullptr != physicsActiveCompPtr) ? physicsActiveCompPtr.get() : nullptr;
    }

    void AiHuntComponent2D::update(Ogre::Real dt, bool notSimulating)
    {
        // Also while deactivated: lua may turn the agent via faceTarget, e.g. during a roar.
        if (dt > 0.0f)
        {
            this->lastDt = dt;
        }

        if (true == notSimulating || false == this->activated->getBool())
        {
            return;
        }

        if (nullptr == this->physicsActiveComponent || true == this->movingBehavior.expired())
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
            if (HuntState::Patrol != this->huntState)
            {
                this->enterPatrol(true);
            }
            return;
        }

        if (this->jumpCooldownTimer > 0.0f)
        {
            this->jumpCooldownTimer -= dt;
        }

        this->updateSideways(dt);

        if (true == this->paused)
        {
            // The steering is latched by the physics, it would carry the agent on during e.g. a hit reaction.
            if (HuntState::Patrol != this->huntState)
            {
                this->moveHorizontally(0.0f);
                // Attention: before, nothing turned the agent while paused. A turn that was half way when the hit came stopped there and the
                // agent stood looking into the screen during the whole reaction.
                this->faceTarget();
            }
            return;
        }

        switch (this->huntState)
        {
        case HuntState::Patrol:
        {
            if (true == this->canSeeTarget(target))
            {
                this->enterHunt();
            }
            else if (true == this->movingBehavior.expired())
            {
                // Without an AiPathFollowComponent there is no patrol: nothing walked and nothing animated, the agent stood frozen in
                // its bind pose. It stands guard on the spot instead.
                this->playAnimation(AnimationBlenderV2::ANIM_IDLE_1);
            }
            break;
        }
        case HuntState::Hunt:
        {
            this->updateHunt(dt, target);
            break;
        }
        case HuntState::Wait:
        {
            this->updateWait(dt, target);
            break;
        }
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // States
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    void AiHuntComponent2D::enterPatrol(bool notify)
    {
        const bool wasHunting = HuntState::Patrol != this->huntState;

        this->huntState = HuntState::Patrol;
        this->jumpPoints.clear();
        this->measuringJumpPoint = false;
        this->dropTimer = 0.0f;
        this->airCommitted = false;

        // The path and the current waypoint survived the hunt, FOLLOW_PATH continues from there.
        auto movingBehaviorPtr = NOWA::makeStrongPtr(this->movingBehavior);
        if (nullptr != movingBehaviorPtr)
        {
            movingBehaviorPtr->setAutoAnimation(this->pathFollowWasAutoAnimated);
            movingBehaviorPtr->setBehavior(KI::MovingBehavior::FOLLOW_PATH);
            this->playAnimation(AnimationBlenderV2::ANIM_WALK_NORTH);
        }
        else if (nullptr != this->physicsActiveComponent)
        {
            // No path to go back to: it stops where the hunt ended, else the latched hunt velocity carries it on.
            this->moveHorizontally(0.0f);
            this->playAnimation(AnimationBlenderV2::ANIM_IDLE_1);
        }

        if (true == notify && true == wasHunting)
        {
            this->callClosure(this->huntEndedClosureFunction, "reactOnHuntEnded");
        }
    }

    void AiHuntComponent2D::enterHunt(void)
    {
        const bool wasPatrolling = HuntState::Patrol == this->huntState;

        this->huntState = HuntState::Hunt;
        this->jumpPoints.clear();
        this->measuringJumpPoint = false;
        this->dropTimer = 0.0f;
        this->outOfSightTime = 0.0f;
        this->airCommitted = false;
        this->previousX = this->physicsActiveComponent->getPosition().x;

        PhysicsActiveComponent* targetPhysics = this->getTargetPhysics();
        this->previousTargetVerticalSpeed = (nullptr != targetPhysics) ? targetPhysics->getVelocity().y : 0.0f;
        this->targetGroundPosition = (nullptr != targetPhysics) ? targetPhysics->getPosition() : Ogre::Vector3::ZERO;
        this->targetLeftGroundByJump = false;
        this->targetDropRecorded = false;
        this->targetStandTime = 0.0f;

        this->facingDirection = this->getFacingSign();
        if (0 == this->facingDirection)
        {
            this->facingDirection = 1;
        }

        // NONE and not STOP: STOP would latch a velocity of 0 every frame against the steering of this component. The auto animation is
        // switched off, it drives the clips by the movement of the path follow, which is idle now.
        auto movingBehaviorPtr = NOWA::makeStrongPtr(this->movingBehavior);
        if (nullptr != movingBehaviorPtr)
        {
            if (true == wasPatrolling)
            {
                this->pathFollowWasAutoAnimated = movingBehaviorPtr->getIsAutoAnimated();
            }
            movingBehaviorPtr->setBehavior(KI::MovingBehavior::NONE);
            movingBehaviorPtr->setAutoAnimation(false);
        }

        if (true == wasPatrolling)
        {
            this->callClosure(this->huntStartedClosureFunction, "reactOnHuntStarted");
        }
    }

    void AiHuntComponent2D::enterWait(void)
    {
        this->huntState = HuntState::Wait;
        this->waitTimer = this->giveUpTime->getReal();
        this->moveHorizontally(0.0f);

        this->callClosure(this->targetLostClosureFunction, "reactOnTargetLost");
    }

    void AiHuntComponent2D::updateHunt(Ogre::Real dt, GameObject* target)
    {
        if (true == this->isTargetLost(target))
        {
            this->enterWait();
            return;
        }

        this->recordTargetJumps(dt);

        // Hidden behind the level for too long: lost. Not while the agent still follows the way of the target, then the target is
        // usually behind a platform the agent just has to get around.
        if (this->loseSightTime->getReal() > 0.0f && true == this->jumpPoints.empty() && this->dropTimer <= 0.0f)
        {
            if (true == this->hasLineOfSight(target))
            {
                this->outOfSightTime = 0.0f;
            }
            else
            {
                this->outOfSightTime += dt;
                if (this->outOfSightTime >= this->loseSightTime->getReal())
                {
                    this->enterWait();
                    return;
                }
            }
        }
        else
        {
            this->outOfSightTime = 0.0f;
        }

        const Ogre::Vector3 position = this->physicsActiveComponent->getPosition();
        const Ogre::Vector3 targetPosition = target->getPosition();
        const Ogre::Vector3 delta = targetPosition - position;
        const bool grounded = this->isGrounded();

        // Reached a drop point: walk on over the ledge, until the agent falls.
        if (this->dropTimer > 0.0f)
        {
            this->dropTimer -= dt;
            if (false == grounded)
            {
                this->dropTimer = 0.0f;
                this->airCommitted = true;
                this->airDirection = this->dropDirection;
                this->airTime = 0.0f;
            }
            else
            {
                this->moveHorizontally(static_cast<Ogre::Real>(this->dropDirection) * this->chaseSpeed->getReal());
                this->face(this->dropDirection);
                this->playAnimation(AnimationBlenderV2::ANIM_RUN);
                this->previousX = position.x;
                return;
            }
        }

        // Landed on the head of the target (after a jump towards it, or the target walked in under the agent): walk down from it, away from
        // its middle. Formerly the agent stood up there for good: the target is below the stop distance, so the agent stopped and latched a
        // horizontal speed of 0, which held it on the round top of the capsule, and the ground ray (ground categories only) did not see the
        // target, so it counted as in the air and never jumped or walked off.
        if (true == this->isStandingOnTarget(target))
        {
            int awayDirection = this->facingDirection;
            if (position.x > targetPosition.x)
            {
                awayDirection = 1;
            }
            else if (position.x < targetPosition.x)
            {
                awayDirection = -1;
            }
            if (0 == awayDirection)
            {
                awayDirection = 1;
            }
            this->jumpPoints.clear();
            this->measuringJumpPoint = false;
            this->airCommitted = false;
            this->moveHorizontally(static_cast<Ogre::Real>(awayDirection) * this->chaseSpeed->getReal());
            this->face(awayDirection);
            this->playAnimation(AnimationBlenderV2::ANIM_RUN);
            this->previousX = position.x;
            return;
        }

        // The way of the target: first to its oldest jump point, then to the target itself.
        // The point that is still being measured is not used yet, its take off speed is not complete.
        const bool hasJumpPoint = false == this->jumpPoints.empty() && false == (true == this->measuringJumpPoint && 1 == this->jumpPoints.size());
        Ogre::Real targetX = targetPosition.x;
        if (true == hasJumpPoint)
        {
            targetX = this->jumpPoints.front().position.x;
        }

        int direction = 0;
        if (targetX - position.x > 0.1f)
        {
            direction = 1;
        }
        else if (targetX - position.x < -0.1f)
        {
            direction = -1;
        }

        // Reached (or just ran over) a drop point: the target walked over a ledge there, so does the agent. On another level it is dropped.
        if (true == hasJumpPoint && true == grounded && true == this->jumpPoints.front().isDrop)
        {
            const JumpPoint dropPoint = this->jumpPoints.front();
            const bool crossed = (this->previousX - dropPoint.position.x) * (position.x - dropPoint.position.x) <= 0.0f;
            if (Ogre::Math::Abs(position.x - dropPoint.position.x) <= this->jumpTriggerDistance->getReal() || true == crossed)
            {
                this->jumpPoints.pop_front();
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[AiHuntComponent2D] " + this->gameObjectPtr->getName() + ": drop point reached, agent y " + Ogre::StringConverter::toString(position.y) + " point y " + Ogre::StringConverter::toString(dropPoint.position.y));
                if (Ogre::Math::Abs(position.y - dropPoint.position.y) <= this->jumpLevelTolerance->getReal())
                {
                    // On in the direction the target went over the ledge, else in the direction it came from.
                    this->dropDirection = (0 != dropPoint.direction) ? dropPoint.direction : ((0 != direction) ? direction : this->facingDirection);
                    if (0 == this->dropDirection)
                    {
                        this->dropDirection = 1;
                    }
                    this->dropTimer = 1.0f;
                    this->moveHorizontally(static_cast<Ogre::Real>(this->dropDirection) * this->chaseSpeed->getReal());
                    this->face(this->dropDirection);
                    this->previousX = position.x;
                    return;
                }
            }
        }

        // Reached (or just ran over) the jump point: jump there like the target did, if it is on the same level. A point on another level
        // (the target jumped up somewhere the agent came from below) is dropped.
        if (true == hasJumpPoint && true == grounded && this->jumpCooldownTimer <= 0.0f && false == this->jumpPoints.front().isDrop)
        {
            const JumpPoint jumpPoint = this->jumpPoints.front();
            const bool crossed = (this->previousX - jumpPoint.position.x) * (position.x - jumpPoint.position.x) <= 0.0f;
            if (Ogre::Math::Abs(position.x - jumpPoint.position.x) <= this->jumpTriggerDistance->getReal() || true == crossed)
            {
                this->jumpPoints.pop_front();
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[AiHuntComponent2D] " + this->gameObjectPtr->getName() + ": jump point reached, agent y " + Ogre::StringConverter::toString(position.y) + " point y " +
                                                                                       Ogre::StringConverter::toString(jumpPoint.position.y) + " direction " + Ogre::StringConverter::toString(jumpPoint.direction));
                if (Ogre::Math::Abs(position.y - jumpPoint.position.y) <= this->jumpLevelTolerance->getReal())
                {
                    // Jumps like the target did. Only a target that jumped straight up gives no direction, then towards where it has to go next.
                    int jumpDirection = jumpPoint.direction;
                    if (0 == jumpDirection)
                    {
                        Ogre::Real nextX = targetPosition.x;
                        if (false == this->jumpPoints.empty())
                        {
                            nextX = this->jumpPoints.front().position.x;
                        }
                        jumpDirection = direction;
                        if (nextX > position.x)
                        {
                            jumpDirection = 1;
                        }
                        else if (nextX < position.x)
                        {
                            jumpDirection = -1;
                        }
                    }
                    this->jump(jumpPoint.verticalSpeed, jumpDirection);
                    this->face(jumpDirection);
                    this->airCommitted = (0 != jumpDirection);
                    this->airDirection = jumpDirection;
                    this->airTime = 0.0f;
                    this->previousX = position.x;
                    return;
                }
            }
        }

        // In the air after a jump or drop: keep the direction until landed. Landed is only checked after a moment, right after the
        // take off the body may still count as standing.
        if (true == this->airCommitted)
        {
            this->airTime += dt;
            if (true == grounded && this->airTime > 0.2f)
            {
                this->airCommitted = false;
            }
            else
            {
                direction = this->airDirection;
            }
        }

        // Close to the target: stand and face it, the attack itself is up to lua.
        if (false == this->airCommitted && false == hasJumpPoint && Ogre::Math::Abs(delta.x) <= this->stopDistance->getReal() && Ogre::Math::Abs(delta.y) <= this->stopDistanceVertical->getReal())
        {
            direction = 0;
            this->face(delta.x > 0.0f ? 1 : -1);
        }

        // In the air against a wall: no push into it. The pressed body hangs at the wall by friction and loses its jump, it only moves on, once it is above the wall.
        if (false == grounded && 0 != direction && this->getFacingSign() == direction && true == this->isWallAhead())
        {
            direction = 0;
        }

        if (true == grounded && 0 != direction)
        {
            // A small wall in the way: over it.
            if (this->jumpCooldownTimer <= 0.0f && this->getFacingSign() == direction && true == this->isWallAhead())
            {
                this->jump(this->obstacleJumpSpeed->getReal(), direction);
                this->previousX = position.x;
                return;
            }

            // A ledge: only down, if the target is down there.
            if (false == hasJumpPoint && delta.y > -1.0f && true == this->isLedgeAhead(direction))
            {
                direction = 0;
            }
        }

        this->moveHorizontally(static_cast<Ogre::Real>(direction) * this->chaseSpeed->getReal());
        this->face(direction);

        if (false == grounded)
        {
            if (this->physicsActiveComponent->getVelocity().y > 0.5f)
            {
                this->playAnimation(AnimationBlenderV2::ANIM_JUMP_START);
            }
            else
            {
                this->playAnimation(AnimationBlenderV2::ANIM_FALL);
            }
        }
        else
        {
            // Lax 2026-12-22: crocodiles below the player (he stood above them) ran on the spot: the direction was set, but a wall, the
            // ledge in front or the player above held them, and the run clip followed the wanted direction, not the real movement. Now the
            // real speed in x decides (previousX = position of the last frame), with a gap between the two limits so it does not flicker.
            const Ogre::Real idleBelowSpeed = 0.15f;
            const Ogre::Real runAboveSpeed = 0.5f;
            const Ogre::Real realSpeedX = (dt > 0.0f) ? Ogre::Math::Abs(position.x - this->previousX) / dt : 0.0f;
            if (0 == direction || realSpeedX < idleBelowSpeed)
            {
                this->playAnimation(AnimationBlenderV2::ANIM_IDLE_1);
            }
            else if (realSpeedX > runAboveSpeed)
            {
                this->playAnimation(AnimationBlenderV2::ANIM_RUN);
            }
        }

        this->previousX = position.x;
    }

    void AiHuntComponent2D::updateWait(Ogre::Real dt, GameObject* target)
    {
        this->moveHorizontally(0.0f);
        this->playAnimation(AnimationBlenderV2::ANIM_IDLE_1);

        const Ogre::Vector3 delta = target->getPosition() - this->physicsActiveComponent->getPosition();
        if (delta.x > 0.0f)
        {
            this->face(1);
        }
        else if (delta.x < 0.0f)
        {
            this->face(-1);
        }
        else
        {
            this->face(0);
        }

        // It knows the target now, so it does not have to look at it to notice it again. But it must be visible, else the agent lost by
        // sight would start hunting again right away.
        if (Ogre::Math::Abs(delta.x) <= this->sightDistance->getReal() && Ogre::Math::Abs(delta.y) <= this->sightDistanceVertical->getReal() && (this->loseSightTime->getReal() <= 0.0f || true == this->hasLineOfSight(target)))
        {
            this->enterHunt();
            return;
        }

        this->waitTimer -= dt;
        if (this->waitTimer <= 0.0f)
        {
            this->enterPatrol(true);
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Target
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    bool AiHuntComponent2D::canSeeTarget(GameObject* target) const
    {
        const Ogre::Vector3 delta = target->getPosition() - this->gameObjectPtr->getPosition();
        if (Ogre::Math::Abs(delta.y) > this->sightDistanceVertical->getReal())
        {
            return false;
        }
        if (Ogre::Math::Abs(delta.x) <= this->hearDistance->getReal())
        {
            return true;
        }
        if (Ogre::Math::Abs(delta.x) > this->sightDistance->getReal())
        {
            return false;
        }
        // Only what is in front of it and not behind the level. A guard without an AiPathFollowComponent has no walking direction that
        // would be its front, it watches both sides: else it stood with its back to the player and never noticed him.
        // Attention: an agent standing sideways (facing sign 0) sees both sides. Before, delta.x * 0 <= 0 made it blind, a croc whose turn
        // got stuck at 90 degrees never saw the player again and hence never hunted or jumped.
        const int facingSign = this->getFacingSign();
        if (false == this->movingBehavior.expired() && 0 != facingSign && delta.x * static_cast<Ogre::Real>(facingSign) <= 0.0f)
        {
            return false;
        }
        return this->loseSightTime->getReal() <= 0.0f || true == this->hasLineOfSight(target);
    }

    bool AiHuntComponent2D::hasLineOfSight(GameObject* target) const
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
            // The first thing hit is not part of the level (e.g. the target itself or another enemy): visible.
            return type != (type & categoryIds);
        };

        // Low: a bit above the origins (which may sit at the feet).
        if (true == isRayFree(this->physicsActiveComponent->getPosition() + Ogre::Vector3(0.0f, 0.5f, 0.0f), target->getPosition() + Ogre::Vector3(0.0f, 0.5f, 0.0f)))
        {
            return true;
        }

        // High: from the head of the agent to the head of the target. On a hill that bulges upwards (Level3, the gorilla at the foot of the
        // slope, the player further up) the low ray runs through the hill, although both stand on the same free surface. The gorilla lost the
        // player after 'Lose Sight Time', waited and lay down to sleep, while the player stood right in front of it.
        const Ogre::Real agentEyeHeight = this->gameObjectPtr->getSize().y * 0.85f;
        const Ogre::Real targetEyeHeight = target->getSize().y * 0.85f;
        return true == isRayFree(this->physicsActiveComponent->getPosition() + Ogre::Vector3(0.0f, agentEyeHeight, 0.0f), target->getPosition() + Ogre::Vector3(0.0f, targetEyeHeight, 0.0f));
    }

    bool AiHuntComponent2D::isTargetLost(GameObject* target) const
    {
        const Ogre::Vector3 delta = target->getPosition() - this->gameObjectPtr->getPosition();
        return Ogre::Math::Abs(delta.x) > this->loseDistance->getReal() || Ogre::Math::Abs(delta.y) > this->loseDistanceVertical->getReal();
    }

    void AiHuntComponent2D::recordTargetJumps(Ogre::Real dt)
    {
        GameObject* target = this->getTarget();
        PhysicsActiveComponent* targetPhysics = this->getTargetPhysics();
        if (nullptr == target || nullptr == targetPhysics)
        {
            return;
        }

        const Ogre::Vector3 targetPosition = target->getPosition();
        const Ogre::Real verticalSpeed = targetPhysics->getVelocity().y;

        // The take off speed is reached only after the jump command went through the physics, so it is measured for a few frames.
        if (true == this->measuringJumpPoint && false == this->jumpPoints.empty())
        {
            this->measuringTime += dt;
            JumpPoint& newest = this->jumpPoints.back();
            if (verticalSpeed > newest.verticalSpeed)
            {
                newest.verticalSpeed = verticalSpeed;
            }
            // The run up may start a moment after the take off.
            if (0 == newest.direction)
            {
                const Ogre::Real horizontalSpeed = targetPhysics->getVelocity().x;
                newest.direction = (horizontalSpeed > 0.5f) ? 1 : ((horizontalSpeed < -0.5f) ? -1 : 0);
            }
            if (this->measuringTime >= 0.15f)
            {
                this->measuringJumpPoint = false;
            }
        }

        // Standing: remember where. The ledge of a later fall is there. The apex of a jump also has no vertical speed, but only for a frame.
        if (Ogre::Math::Abs(verticalSpeed) < 0.3f)
        {
            this->targetStandTime += dt;
            if (this->targetStandTime >= 0.1f)
            {
                this->targetGroundPosition = targetPosition;
                this->targetLeftGroundByJump = false;
                this->targetDropRecorded = false;
            }
        }
        else
        {
            this->targetStandTime = 0.0f;
        }

        // Falling without a jump before: the target walked over a ledge. The agent has to walk over it at the same place.
        if (verticalSpeed < -3.0f && false == this->targetLeftGroundByJump && false == this->targetDropRecorded)
        {
            this->targetDropRecorded = true;
            if (this->jumpPoints.size() < static_cast<size_t>(this->maxJumpPoints->getUInt()))
            {
                JumpPoint dropPoint;
                dropPoint.position = this->targetGroundPosition;
                dropPoint.verticalSpeed = 0.0f;
                dropPoint.age = 0.0f;
                dropPoint.isDrop = true;
                const Ogre::Real horizontalSpeed = targetPhysics->getVelocity().x;
                dropPoint.direction = (horizontalSpeed > 0.5f) ? 1 : ((horizontalSpeed < -0.5f) ? -1 : 0);
                this->jumpPoints.push_back(dropPoint);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL,
                    "[AiHuntComponent2D] " + this->gameObjectPtr->getName() + ": drop point recorded at " + Ogre::StringConverter::toString(dropPoint.position) + " direction " + Ogre::StringConverter::toString(dropPoint.direction));
            }
        }

        // A jump is a take off from (nearly) no vertical speed to clearly rising.
        if (verticalSpeed > this->jumpDetectSpeed->getReal() && this->previousTargetVerticalSpeed <= 1.0f && false == this->measuringJumpPoint)
        {
            this->targetLeftGroundByJump = true;
            bool isRepeat = false;
            if (false == this->jumpPoints.empty())
            {
                // Hopping on the spot is one jump point, not ten.
                const JumpPoint& last = this->jumpPoints.back();
                isRepeat = Ogre::Math::Abs(last.position.x - targetPosition.x) < 0.5f && Ogre::Math::Abs(last.position.y - targetPosition.y) < 0.5f;
            }
            if (false == isRepeat && this->jumpPoints.size() < static_cast<size_t>(this->maxJumpPoints->getUInt()))
            {
                JumpPoint jumpPoint;
                jumpPoint.position = targetPosition;
                jumpPoint.verticalSpeed = verticalSpeed;
                jumpPoint.age = 0.0f;
                jumpPoint.isDrop = false;
                const Ogre::Real horizontalSpeed = targetPhysics->getVelocity().x;
                jumpPoint.direction = (horizontalSpeed > 0.5f) ? 1 : ((horizontalSpeed < -0.5f) ? -1 : 0);
                this->jumpPoints.push_back(jumpPoint);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[AiHuntComponent2D] " + this->gameObjectPtr->getName() + ": jump point recorded at " + Ogre::StringConverter::toString(jumpPoint.position));
                this->measuringJumpPoint = true;
                this->measuringTime = 0.0f;
            }
        }
        this->previousTargetVerticalSpeed = verticalSpeed;

        // Old points are forgotten, the agent would only jump into the air somewhere.
        for (auto& jumpPoint : this->jumpPoints)
        {
            jumpPoint.age += dt;
        }
        while (false == this->jumpPoints.empty() && this->jumpPoints.front().age > this->jumpPointMaxAge->getReal())
        {
            this->jumpPoints.pop_front();
            if (true == this->jumpPoints.empty())
            {
                this->measuringJumpPoint = false;
            }
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Body
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    int AiHuntComponent2D::getFacingSign(void) const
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

    void AiHuntComponent2D::face(int direction)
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

        // Turn stuck detection: the omega latch sets the angular velocity, but contacts still stop the turn. The croc is 2 m long, turning
        // it sweeps its nose and tail through the depth (z) and a wall, the player or geometry behind the level blocks it. It then stood at
        // about 90 degrees, looking into the screen. If the yaw error does not get smaller for a moment, the agent is snapped to the side:
        // the body is symmetric left/right, so the turned body takes the same space as before the turn.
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
            // Got closer, or something else turned it away meanwhile (the path follow in patrol, a hit): a new start.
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

        // Attention: called EVERY frame of the hunt, also when the agent already looks the right way. The omega is latched by the physics
        // and only applyOmegaForceRotateTo releases it again, once the angle is below half a degree.
        this->physicsActiveComponent->applyOmegaForceRotateTo(targetOrientation, Ogre::Vector3(0.0f, 1.0f, 0.0f), this->turnStrength->getReal());
    }

    void AiHuntComponent2D::snapToSide(int direction)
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
        this->sidewaysTime = 0.0f;
    }

    void AiHuntComponent2D::updateSideways(Ogre::Real dt)
    {
        // A normal turn passes the sideways zone (forward.x within +-0.1, about +-6 degrees) in a tenth of a second. In patrol the path
        // follow turns the agent and face never runs, so a turn blocked there is caught here.
        if (0 != this->getFacingSign())
        {
            this->sidewaysTime = 0.0f;
            return;
        }

        this->sidewaysTime += dt;
        if (this->sidewaysTime < 0.5f)
        {
            return;
        }

        int direction = 0;
        if (HuntState::Patrol == this->huntState)
        {
            // The side it walks to.
            const Ogre::Real velocityX = this->physicsActiveComponent->getVelocity().x;
            if (Ogre::Math::Abs(velocityX) > 0.1f)
            {
                direction = velocityX > 0.0f ? 1 : -1;
            }
        }
        else
        {
            direction = this->facingDirection;
        }

        if (0 == direction)
        {
            const Ogre::Vector3 forward = this->gameObjectPtr->getOrientation() * this->gameObjectPtr->getDefaultDirection();
            direction = forward.x >= 0.0f ? 1 : -1;
        }

        this->snapToSide(direction);
    }

    void AiHuntComponent2D::moveHorizontally(Ogre::Real velocityX)
    {
        // The horizontal velocity is latched by the physics, the vertical one is left to gravity and jumps.
        this->physicsActiveComponent->applyRequiredForceForVelocity(Ogre::Vector3(velocityX, this->physicsActiveComponent->getVelocity().y, 0.0f));
        // Attention: The latch pulls the body back to that vertical speed in every physics step, gravity only comes on top for one step, so a
        // falling agent sank very slowly. While it falls, the latch steers only sideways and gravity acts fully.
        if (this->physicsActiveComponent->getVelocity().y < -0.1f)
        {
            this->physicsActiveComponent->setVerticalLatchFree();
        }
    }

    bool AiHuntComponent2D::isGrounded(void)
    {
        const Ogre::Real verticalSpeed = this->physicsActiveComponent->getVelocity().y;
        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());

        // Ray from half a meter above the origin straight down. The height while standing is learned on the way, so it does not depend on
        // where the origin of the body sits.
        const Ogre::Real height = this->physicsActiveComponent->getContactBelow(0, Ogre::Vector3(0.0f, 0.5f, 0.0f), false, categoryIds, false).getHeight();

        if (Ogre::Math::Abs(verticalSpeed) < 0.05f && (false == this->hasGroundHeight || height < this->groundHeight))
        {
            this->groundHeight = height;
            this->hasGroundHeight = true;
        }

        if (false == this->hasGroundHeight)
        {
            return Ogre::Math::Abs(verticalSpeed) < 0.3f;
        }
        // Rising is never standing: right after the take off the body is still within the tolerance.
        return height <= this->groundHeight + 0.25f && verticalSpeed < 1.0f;
    }

    bool AiHuntComponent2D::isWallAhead(void)
    {
        if (this->wallCheckDistance->getReal() <= 0.0f)
        {
            return false;
        }
        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());
        // Something of the level right in front, at knee height.
        const PhysicsActiveComponent::ContactData contactAhead = this->physicsActiveComponent->getContactAhead(1, Ogre::Vector3(0.0f, 0.4f, 0.0f), this->wallCheckDistance->getReal(), false, categoryIds);
        if (nullptr == contactAhead.getHitGameObject())
        {
            return false;
        }
        // A slope the agent can walk up is no wall. At the foot of a steep hill the knee ray already hits the ground ahead, and the agent
        // jumped straight up there again and again (no horizontal speed at a wall, see jump) instead of walking up.
        const Ogre::Real maxWalkableSlopeDegrees = 50.0f;
        return contactAhead.getSlope() > maxWalkableSlopeDegrees;
    }

    bool AiHuntComponent2D::isLedgeAhead(int direction)
    {
        if (this->ledgeCheckDistance->getReal() <= 0.0f)
        {
            return false;
        }
        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->groundCategories->getString());
        const Ogre::Vector3 offset(static_cast<Ogre::Real>(direction) * this->ledgeCheckDistance->getReal(), 0.5f, 0.0f);
        const Ogre::Real height = this->physicsActiveComponent->getContactBelow(2, offset, false, categoryIds, false).getHeight();
        const Ogre::Real standingHeight = (true == this->hasGroundHeight) ? this->groundHeight : 0.5f;
        return height > standingHeight + this->ledgeDropHeight->getReal();
    }

    bool AiHuntComponent2D::isStandingOnTarget(GameObject* target)
    {
        if (nullptr == target)
        {
            return false;
        }
        // Attention: no velocity check any more. It was meant to ignore an agent jumping over the target, but an agent riding on the head of a
        // jumping target moves up and down with it: it was never seen as standing on it, stayed up there and was thrown up again and again.
        // The ray below only hits the target that close under the agent anyway.
        // Same ray as isGrounded, but it only sees the category of the target.
        const unsigned int categoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(target->getCategory());
        const PhysicsActiveComponent::ContactData contactBelow = this->physicsActiveComponent->getContactBelow(3, Ogre::Vector3(0.0f, 0.5f, 0.0f), false, categoryIds, false);
        if (contactBelow.getHitGameObject() != target)
        {
            return false;
        }
        const Ogre::Real standingHeight = (true == this->hasGroundHeight) ? this->groundHeight : 0.5f;
        return contactBelow.getHeight() <= standingHeight + 0.3f;
    }

    void AiHuntComponent2D::jump(Ogre::Real verticalSpeed, int direction)
    {
        verticalSpeed = Ogre::Math::Clamp(verticalSpeed, this->minJumpSpeed->getReal(), this->maxJumpSpeed->getReal());

        // Straight up at a wall, pressed against it the friction eats the jump
        const bool wallAhead = this->getFacingSign() == direction && true == this->isWallAhead();
        const Ogre::Real horizontalSpeed = (true == wallAhead) ? 0.0f : static_cast<Ogre::Real>(direction) * this->chaseSpeed->getReal();

        const Ogre::Vector3 jumpVelocity(horizontalSpeed, verticalSpeed, 0.0f);
        this->physicsActiveComponent->applyRequiredForceForJumpVelocity(jumpVelocity);
        // Attention: the jump velocity must be latched too. The steering velocity latched before (vertical speed about 0) stays active for the other substeps
        // of this frame and pulled the body back down right after the take off, the agent barely got up one block.
        this->physicsActiveComponent->applyRequiredForceForVelocity(jumpVelocity);
        this->jumpCooldownTimer = this->jumpCooldown->getReal();
        this->playAnimation(AnimationBlenderV2::ANIM_JUMP_START);

        if (this->jumpClosureFunction.is_valid())
        {
            try
            {
                luabind::call_function<void>(this->jumpClosureFunction, jumpVelocity);
            }
            catch (luabind::error& error)
            {
                luabind::object errorMsg(luabind::from_stack(error.state(), -1));
                std::stringstream msg;
                msg << errorMsg;
                Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[AiHuntComponent2D] Caught error in 'reactOnJump' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
            }
        }
    }

    void AiHuntComponent2D::playAnimation(int animationId)
    {
        if (false == this->autoAnimation->getBool() || nullptr == this->animationBlender)
        {
            return;
        }

        const AnimationBlenderV2::AnimID id = static_cast<AnimationBlenderV2::AnimID>(animationId);

        // An attack and a hit reaction (started from lua) own the animation while they run.
        if ((true == this->animationBlender->hasAnimation(AnimationBlenderV2::ANIM_ATTACK_1) && true == this->animationBlender->isAnimationActive(AnimationBlenderV2::ANIM_ATTACK_1)) ||
            (true == this->animationBlender->hasAnimation(AnimationBlenderV2::ANIM_TAKE_DAMAGE) && true == this->animationBlender->isAnimationActive(AnimationBlenderV2::ANIM_TAKE_DAMAGE)))
        {
            return;
        }

        if (false == this->animationBlender->hasAnimation(id))
        {
            return;
        }

        if (false == this->animationBlender->isAnimationActive(id))
        {
            this->animationBlender->blend(id, AnimationBlenderV2::BlendWhileAnimating, 0.15f, true);
        }
    }

    void AiHuntComponent2D::callClosure(luabind::object& closureFunction, const Ogre::String& functionName)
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
            Ogre::LogManager::getSingleton().logMessage(Ogre::LML_CRITICAL, "[AiHuntComponent2D] Caught error in '" + functionName + "' Error: " + Ogre::String(error.what()) + " details: " + msg.str());
        }
    }

    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////
    // Attributes
    ///////////////////////////////////////////////////////////////////////////////////////////////////////////////////////////

    void AiHuntComponent2D::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (AiHuntComponent2D::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (AiHuntComponent2D::AttrTargetId() == attribute->getName())
        {
            this->setTargetId(attribute->getULong());
        }
        else if (AiHuntComponent2D::AttrSightDistance() == attribute->getName())
        {
            this->setSightDistance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrSightDistanceVertical() == attribute->getName())
        {
            this->setSightDistanceVertical(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrHearDistance() == attribute->getName())
        {
            this->setHearDistance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrLoseDistance() == attribute->getName())
        {
            this->setLoseDistance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrLoseDistanceVertical() == attribute->getName())
        {
            this->setLoseDistanceVertical(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrGiveUpTime() == attribute->getName())
        {
            this->setGiveUpTime(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrLoseSightTime() == attribute->getName())
        {
            this->setLoseSightTime(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrChaseSpeed() == attribute->getName())
        {
            this->setChaseSpeed(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrTurnStrength() == attribute->getName())
        {
            this->setTurnStrength(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrStopDistance() == attribute->getName())
        {
            this->setStopDistance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrStopDistanceVertical() == attribute->getName())
        {
            this->setStopDistanceVertical(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrJumpDetectSpeed() == attribute->getName())
        {
            this->setJumpDetectSpeed(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrMaxJumpPoints() == attribute->getName())
        {
            this->setMaxJumpPoints(attribute->getUInt());
        }
        else if (AiHuntComponent2D::AttrJumpPointMaxAge() == attribute->getName())
        {
            this->setJumpPointMaxAge(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrJumpTriggerDistance() == attribute->getName())
        {
            this->setJumpTriggerDistance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrJumpLevelTolerance() == attribute->getName())
        {
            this->setJumpLevelTolerance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrMinJumpSpeed() == attribute->getName())
        {
            this->setMinJumpSpeed(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrMaxJumpSpeed() == attribute->getName())
        {
            this->setMaxJumpSpeed(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrJumpCooldown() == attribute->getName())
        {
            this->setJumpCooldown(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrWallCheckDistance() == attribute->getName())
        {
            this->setWallCheckDistance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrObstacleJumpSpeed() == attribute->getName())
        {
            this->setObstacleJumpSpeed(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrLedgeCheckDistance() == attribute->getName())
        {
            this->setLedgeCheckDistance(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrLedgeDropHeight() == attribute->getName())
        {
            this->setLedgeDropHeight(attribute->getReal());
        }
        else if (AiHuntComponent2D::AttrGroundCategories() == attribute->getName())
        {
            this->setGroundCategories(attribute->getString());
        }
        else if (AiHuntComponent2D::AttrAutoAnimation() == attribute->getName())
        {
            this->setAutoAnimation(attribute->getBool());
        }
    }

    void AiHuntComponent2D::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "LoseDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->loseDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LoseDistanceVertical"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->loseDistanceVertical->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "GiveUpTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->giveUpTime->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LoseSightTime"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->loseSightTime->getReal())));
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "StopDistanceVertical"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->stopDistanceVertical->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "JumpDetectSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->jumpDetectSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MaxJumpPoints"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxJumpPoints->getUInt())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "JumpPointMaxAge"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->jumpPointMaxAge->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "JumpTriggerDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->jumpTriggerDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "JumpLevelTolerance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->jumpLevelTolerance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinJumpSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minJumpSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MaxJumpSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxJumpSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "JumpCooldown"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->jumpCooldown->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WallCheckDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->wallCheckDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ObstacleJumpSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->obstacleJumpSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LedgeCheckDistance"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->ledgeCheckDistance->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LedgeDropHeight"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->ledgeDropHeight->getReal())));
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
    }

    Ogre::String AiHuntComponent2D::getClassName(void) const
    {
        return "AiHuntComponent2D";
    }

    Ogre::String AiHuntComponent2D::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void AiHuntComponent2D::setActivated(bool activated)
    {
        // Switched off while hunting (e.g. the agent died): the component simply stops steering. The path follow is NOT switched back on,
        // whoever deactivates it decides what happens to the agent.
        if (false == activated && HuntState::Patrol != this->huntState)
        {
            this->huntState = HuntState::Patrol;
            this->jumpPoints.clear();
            this->measuringJumpPoint = false;
        }
        this->activated->setValue(activated);
    }

    bool AiHuntComponent2D::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void AiHuntComponent2D::setTargetId(unsigned long targetId)
    {
        this->targetId->setValue(targetId);
    }

    unsigned long AiHuntComponent2D::getTargetId(void) const
    {
        return this->targetId->getULong();
    }

    void AiHuntComponent2D::setSightDistance(Ogre::Real sightDistance)
    {
        if (sightDistance < 0.0f)
        {
            sightDistance = 0.0f;
        }
        this->sightDistance->setValue(sightDistance);
    }

    Ogre::Real AiHuntComponent2D::getSightDistance(void) const
    {
        return this->sightDistance->getReal();
    }

    void AiHuntComponent2D::setSightDistanceVertical(Ogre::Real sightDistanceVertical)
    {
        if (sightDistanceVertical < 0.0f)
        {
            sightDistanceVertical = 0.0f;
        }
        this->sightDistanceVertical->setValue(sightDistanceVertical);
    }

    Ogre::Real AiHuntComponent2D::getSightDistanceVertical(void) const
    {
        return this->sightDistanceVertical->getReal();
    }

    void AiHuntComponent2D::setHearDistance(Ogre::Real hearDistance)
    {
        if (hearDistance < 0.0f)
        {
            hearDistance = 0.0f;
        }
        this->hearDistance->setValue(hearDistance);
    }

    Ogre::Real AiHuntComponent2D::getHearDistance(void) const
    {
        return this->hearDistance->getReal();
    }

    void AiHuntComponent2D::setLoseDistance(Ogre::Real loseDistance)
    {
        if (loseDistance < 0.0f)
        {
            loseDistance = 0.0f;
        }
        this->loseDistance->setValue(loseDistance);
    }

    Ogre::Real AiHuntComponent2D::getLoseDistance(void) const
    {
        return this->loseDistance->getReal();
    }

    void AiHuntComponent2D::setLoseDistanceVertical(Ogre::Real loseDistanceVertical)
    {
        if (loseDistanceVertical < 0.0f)
        {
            loseDistanceVertical = 0.0f;
        }
        this->loseDistanceVertical->setValue(loseDistanceVertical);
    }

    Ogre::Real AiHuntComponent2D::getLoseDistanceVertical(void) const
    {
        return this->loseDistanceVertical->getReal();
    }

    void AiHuntComponent2D::setGiveUpTime(Ogre::Real giveUpTime)
    {
        if (giveUpTime < 0.0f)
        {
            giveUpTime = 0.0f;
        }
        this->giveUpTime->setValue(giveUpTime);
    }

    Ogre::Real AiHuntComponent2D::getGiveUpTime(void) const
    {
        return this->giveUpTime->getReal();
    }

    void AiHuntComponent2D::setLoseSightTime(Ogre::Real loseSightTime)
    {
        if (loseSightTime < 0.0f)
        {
            loseSightTime = 0.0f;
        }
        this->loseSightTime->setValue(loseSightTime);
    }

    Ogre::Real AiHuntComponent2D::getLoseSightTime(void) const
    {
        return this->loseSightTime->getReal();
    }

    void AiHuntComponent2D::setChaseSpeed(Ogre::Real chaseSpeed)
    {
        if (chaseSpeed < 0.0f)
        {
            chaseSpeed = 0.0f;
        }
        this->chaseSpeed->setValue(chaseSpeed);
    }

    Ogre::Real AiHuntComponent2D::getChaseSpeed(void) const
    {
        return this->chaseSpeed->getReal();
    }

    void AiHuntComponent2D::setTurnStrength(Ogre::Real turnStrength)
    {
        if (turnStrength < 0.1f)
        {
            turnStrength = 0.1f;
        }
        this->turnStrength->setValue(turnStrength);
    }

    Ogre::Real AiHuntComponent2D::getTurnStrength(void) const
    {
        return this->turnStrength->getReal();
    }

    void AiHuntComponent2D::setStopDistance(Ogre::Real stopDistance)
    {
        if (stopDistance < 0.0f)
        {
            stopDistance = 0.0f;
        }
        this->stopDistance->setValue(stopDistance);
    }

    Ogre::Real AiHuntComponent2D::getStopDistance(void) const
    {
        return this->stopDistance->getReal();
    }

    void AiHuntComponent2D::setStopDistanceVertical(Ogre::Real stopDistanceVertical)
    {
        if (stopDistanceVertical < 0.0f)
        {
            stopDistanceVertical = 0.0f;
        }
        this->stopDistanceVertical->setValue(stopDistanceVertical);
    }

    Ogre::Real AiHuntComponent2D::getStopDistanceVertical(void) const
    {
        return this->stopDistanceVertical->getReal();
    }

    void AiHuntComponent2D::setJumpDetectSpeed(Ogre::Real jumpDetectSpeed)
    {
        if (jumpDetectSpeed < 0.1f)
        {
            jumpDetectSpeed = 0.1f;
        }
        this->jumpDetectSpeed->setValue(jumpDetectSpeed);
    }

    Ogre::Real AiHuntComponent2D::getJumpDetectSpeed(void) const
    {
        return this->jumpDetectSpeed->getReal();
    }

    void AiHuntComponent2D::setMaxJumpPoints(unsigned int maxJumpPoints)
    {
        this->maxJumpPoints->setValue(maxJumpPoints);
    }

    unsigned int AiHuntComponent2D::getMaxJumpPoints(void) const
    {
        return this->maxJumpPoints->getUInt();
    }

    void AiHuntComponent2D::setJumpPointMaxAge(Ogre::Real jumpPointMaxAge)
    {
        if (jumpPointMaxAge < 0.1f)
        {
            jumpPointMaxAge = 0.1f;
        }
        this->jumpPointMaxAge->setValue(jumpPointMaxAge);
    }

    Ogre::Real AiHuntComponent2D::getJumpPointMaxAge(void) const
    {
        return this->jumpPointMaxAge->getReal();
    }

    void AiHuntComponent2D::setJumpTriggerDistance(Ogre::Real jumpTriggerDistance)
    {
        if (jumpTriggerDistance < 0.01f)
        {
            jumpTriggerDistance = 0.01f;
        }
        this->jumpTriggerDistance->setValue(jumpTriggerDistance);
    }

    Ogre::Real AiHuntComponent2D::getJumpTriggerDistance(void) const
    {
        return this->jumpTriggerDistance->getReal();
    }

    void AiHuntComponent2D::setJumpLevelTolerance(Ogre::Real jumpLevelTolerance)
    {
        if (jumpLevelTolerance < 0.0f)
        {
            jumpLevelTolerance = 0.0f;
        }
        this->jumpLevelTolerance->setValue(jumpLevelTolerance);
    }

    Ogre::Real AiHuntComponent2D::getJumpLevelTolerance(void) const
    {
        return this->jumpLevelTolerance->getReal();
    }

    void AiHuntComponent2D::setMinJumpSpeed(Ogre::Real minJumpSpeed)
    {
        if (minJumpSpeed < 0.0f)
        {
            minJumpSpeed = 0.0f;
        }
        this->minJumpSpeed->setValue(minJumpSpeed);
    }

    Ogre::Real AiHuntComponent2D::getMinJumpSpeed(void) const
    {
        return this->minJumpSpeed->getReal();
    }

    void AiHuntComponent2D::setMaxJumpSpeed(Ogre::Real maxJumpSpeed)
    {
        if (maxJumpSpeed < 0.0f)
        {
            maxJumpSpeed = 0.0f;
        }
        this->maxJumpSpeed->setValue(maxJumpSpeed);
    }

    Ogre::Real AiHuntComponent2D::getMaxJumpSpeed(void) const
    {
        return this->maxJumpSpeed->getReal();
    }

    void AiHuntComponent2D::setJumpCooldown(Ogre::Real jumpCooldown)
    {
        if (jumpCooldown < 0.0f)
        {
            jumpCooldown = 0.0f;
        }
        this->jumpCooldown->setValue(jumpCooldown);
    }

    Ogre::Real AiHuntComponent2D::getJumpCooldown(void) const
    {
        return this->jumpCooldown->getReal();
    }

    void AiHuntComponent2D::setWallCheckDistance(Ogre::Real wallCheckDistance)
    {
        if (wallCheckDistance < 0.0f)
        {
            wallCheckDistance = 0.0f;
        }
        this->wallCheckDistance->setValue(wallCheckDistance);
    }

    Ogre::Real AiHuntComponent2D::getWallCheckDistance(void) const
    {
        return this->wallCheckDistance->getReal();
    }

    void AiHuntComponent2D::setObstacleJumpSpeed(Ogre::Real obstacleJumpSpeed)
    {
        if (obstacleJumpSpeed < 0.0f)
        {
            obstacleJumpSpeed = 0.0f;
        }
        this->obstacleJumpSpeed->setValue(obstacleJumpSpeed);
    }

    Ogre::Real AiHuntComponent2D::getObstacleJumpSpeed(void) const
    {
        return this->obstacleJumpSpeed->getReal();
    }

    void AiHuntComponent2D::setLedgeCheckDistance(Ogre::Real ledgeCheckDistance)
    {
        if (ledgeCheckDistance < 0.0f)
        {
            ledgeCheckDistance = 0.0f;
        }
        this->ledgeCheckDistance->setValue(ledgeCheckDistance);
    }

    Ogre::Real AiHuntComponent2D::getLedgeCheckDistance(void) const
    {
        return this->ledgeCheckDistance->getReal();
    }

    void AiHuntComponent2D::setLedgeDropHeight(Ogre::Real ledgeDropHeight)
    {
        if (ledgeDropHeight < 0.1f)
        {
            ledgeDropHeight = 0.1f;
        }
        this->ledgeDropHeight->setValue(ledgeDropHeight);
    }

    Ogre::Real AiHuntComponent2D::getLedgeDropHeight(void) const
    {
        return this->ledgeDropHeight->getReal();
    }

    void AiHuntComponent2D::setGroundCategories(const Ogre::String& groundCategories)
    {
        this->groundCategories->setValue(groundCategories);
    }

    Ogre::String AiHuntComponent2D::getGroundCategories(void) const
    {
        return this->groundCategories->getString();
    }

    void AiHuntComponent2D::setAutoAnimation(bool autoAnimation)
    {
        this->autoAnimation->setValue(autoAnimation);
    }

    bool AiHuntComponent2D::getAutoAnimation(void) const
    {
        return this->autoAnimation->getBool();
    }

    void AiHuntComponent2D::setPaused(bool paused)
    {
        this->paused = paused;
    }

    bool AiHuntComponent2D::isPaused(void) const
    {
        return this->paused;
    }

    void AiHuntComponent2D::startHunt(void)
    {
        if (nullptr == this->physicsActiveComponent || HuntState::Hunt == this->huntState)
        {
            return;
        }
        this->enterHunt();
    }

    void AiHuntComponent2D::stopHunt(void)
    {
        if (HuntState::Patrol == this->huntState)
        {
            return;
        }
        this->enterPatrol(true);
    }

    bool AiHuntComponent2D::isHunting(void) const
    {
        return HuntState::Patrol != this->huntState;
    }

    void AiHuntComponent2D::faceTarget(void)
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

    bool AiHuntComponent2D::isOnTarget(void)
    {
        if (nullptr == this->physicsActiveComponent)
        {
            this->resolveComponents();
            if (nullptr == this->physicsActiveComponent)
            {
                return false;
            }
        }
        return this->isStandingOnTarget(this->getTarget());
    }

    void AiHuntComponent2D::faceNearestSide(void)
    {
        if (nullptr == this->physicsActiveComponent)
        {
            this->resolveComponents();
            if (nullptr == this->physicsActiveComponent)
            {
                return;
            }
        }

        // No dead zone like getFacingSign: also an agent turned almost exactly into the screen gets a side.
        const Ogre::Vector3 forward = this->gameObjectPtr->getOrientation() * this->gameObjectPtr->getDefaultDirection();
        this->face(forward.x >= 0.0f ? 1 : -1);
    }

    Ogre::String AiHuntComponent2D::getHuntState(void) const
    {
        switch (this->huntState)
        {
        case HuntState::Hunt:
            return "Hunt";
        case HuntState::Wait:
            return "Wait";
        default:
            return "Patrol";
        }
    }

    void AiHuntComponent2D::reactOnHuntStarted(luabind::object closureFunction)
    {
        this->huntStartedClosureFunction = closureFunction;
    }

    void AiHuntComponent2D::reactOnTargetLost(luabind::object closureFunction)
    {
        this->targetLostClosureFunction = closureFunction;
    }

    void AiHuntComponent2D::reactOnHuntEnded(luabind::object closureFunction)
    {
        this->huntEndedClosureFunction = closureFunction;
    }

    void AiHuntComponent2D::reactOnJump(luabind::object closureFunction)
    {
        this->jumpClosureFunction = closureFunction;
    }

    // Lua registration part

    AiHuntComponent2D* getAiHuntComponent2DFromIndex(GameObject* gameObject, unsigned int occurrenceIndex)
    {
        return makeStrongPtr<AiHuntComponent2D>(gameObject->getComponentWithOccurrence<AiHuntComponent2D>(occurrenceIndex)).get();
    }

    AiHuntComponent2D* getAiHuntComponent2D(GameObject* gameObject)
    {
        return makeStrongPtr<AiHuntComponent2D>(gameObject->getComponent<AiHuntComponent2D>()).get();
    }

    AiHuntComponent2D* getAiHuntComponent2DFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<AiHuntComponent2D>(gameObject->getComponentFromName<AiHuntComponent2D>(name)).get();
    }

    void setAiHuntComponent2DTargetId(AiHuntComponent2D* instance, const Ogre::String& targetId)
    {
        instance->setTargetId(Ogre::StringConverter::parseUnsignedLong(targetId));
    }

    Ogre::String getAiHuntComponent2DTargetId(AiHuntComponent2D* instance)
    {
        return Ogre::StringConverter::toString(instance->getTargetId());
    }

    void AiHuntComponent2D::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<AiHuntComponent2D, GameObjectComponent>("AiHuntComponent2D")
                .def("setActivated", &AiHuntComponent2D::setActivated)
                .def("isActivated", &AiHuntComponent2D::isActivated)
                .def("setTargetId", &setAiHuntComponent2DTargetId)
                .def("getTargetId", &getAiHuntComponent2DTargetId)
                .def("setChaseSpeed", &AiHuntComponent2D::setChaseSpeed)
                .def("getChaseSpeed", &AiHuntComponent2D::getChaseSpeed)
                .def("setStopDistance", &AiHuntComponent2D::setStopDistance)
                .def("getStopDistance", &AiHuntComponent2D::getStopDistance)
                .def("setPaused", &AiHuntComponent2D::setPaused)
                .def("isPaused", &AiHuntComponent2D::isPaused)
                .def("startHunt", &AiHuntComponent2D::startHunt)
                .def("stopHunt", &AiHuntComponent2D::stopHunt)
                .def("isHunting", &AiHuntComponent2D::isHunting)
                .def("faceTarget", &AiHuntComponent2D::faceTarget)
                .def("faceNearestSide", &AiHuntComponent2D::faceNearestSide)
                .def("isOnTarget", &AiHuntComponent2D::isOnTarget)
                .def("getHuntState", &AiHuntComponent2D::getHuntState)
                .def("reactOnHuntStarted", &AiHuntComponent2D::reactOnHuntStarted)
                .def("reactOnTargetLost", &AiHuntComponent2D::reactOnTargetLost)
                .def("reactOnHuntEnded", &AiHuntComponent2D::reactOnHuntEnded)
                .def("reactOnJump", &AiHuntComponent2D::reactOnJump)];

        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "class inherits GameObjectComponent", AiHuntComponent2D::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void setActivated(bool activated)", "Sets whether the hunt AI is active. Deactivated while hunting, it simply stops steering.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "bool isActivated()", "Gets whether the hunt AI is active.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void setTargetId(string id)", "Sets the id of the game object to hunt, e.g. player:getId().");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "string getTargetId()", "Gets the id of the game object to hunt.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void setChaseSpeed(float speed)", "Sets the horizontal speed while hunting.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "float getChaseSpeed()", "Gets the horizontal speed while hunting.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void setStopDistance(float distance)", "Sets the horizontal distance to the target at which the agent stands still, e.g. the attack reach.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "float getStopDistance()", "Gets the stop distance.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void setPaused(bool paused)", "Paused, the agent keeps its state but stands still and blends no animations, e.g. during a hit reaction.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "bool isPaused()", "Gets whether the hunt is paused.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void startHunt()", "Starts the hunt at once, e.g. when the agent was hit from behind.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void stopHunt()", "Ends a hunt at once and sends the agent back to its path.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "bool isHunting()", "Gets whether the agent is hunting or waiting for the lost target (not on its path).");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "string getHuntState()", "Gets the state: 'Patrol', 'Hunt' or 'Wait'.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void faceTarget()", "Turns the agent towards the target (left or right), also while deactivated, e.g. during a roar. Call it every frame until it has turned.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void faceNearestSide()", "Turns the agent to the side it looks at the most, e.g. while it sleeps. Call it every frame until it has turned.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "bool isOnTarget()", "Gets whether the agent stands or rides on the target, e.g. on the head of the player.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void reactOnHuntStarted(func closure)", "Called once when the hunt starts.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void reactOnTargetLost(func closure)", "Called once when the target got too far away and the agent starts to wait.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void reactOnHuntEnded(func closure)", "Called once when the agent gives up and goes back to its path.");
        LuaScriptApi::getInstance()->addClassToCollection("AiHuntComponent2D", "void reactOnJump(func closure(Vector3 velocity))", "Called at every jump of the agent with its take off velocity.");

        gameObjectClass.def("getAiHuntComponent2DFromName", &getAiHuntComponent2DFromName);
        gameObjectClass.def("getAiHuntComponent2D", (AiHuntComponent2D * (*)(GameObject*)) & getAiHuntComponent2D);
        gameObjectClass.def("getAiHuntComponent2DFromIndex", (AiHuntComponent2D * (*)(GameObject*, unsigned int)) & getAiHuntComponent2DFromIndex);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AiHuntComponent2D getAiHuntComponent2DFromIndex(unsigned int occurrenceIndex)",
            "Gets the component by the given occurence index, since a game object may this component maybe several times.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AiHuntComponent2D getAiHuntComponent2D()", "Gets the component. This can be used if the game object this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "AiHuntComponent2D getAiHuntComponent2DFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castAiHuntComponent2D", &GameObjectController::cast<AiHuntComponent2D>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "AiHuntComponent2D castAiHuntComponent2D(AiHuntComponent2D other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool AiHuntComponent2D::canStaticAddComponent(GameObject* gameObject)
    {
        // Needs a body to steer and the path follow for the patrol.
        auto physicsActiveCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsActiveComponent>());
        auto pathFollowCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<AiPathFollowComponent>());
        return nullptr != physicsActiveCompPtr && nullptr != pathFollowCompPtr && gameObject->getComponentCount<AiHuntComponent2D>() < 1;
    }

}; // namespace end
