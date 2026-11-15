#include "NOWAPrecompiled.h"
#include "SonicLoopComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/PhysicsComponent.h"
#include "gameobject/PlayerControllerComponents.h"
#include "main/AppStateManager.h"
#include "modules/LuaScriptApi.h"
#include "utilities/XMLConverter.h"

#include "OgreAbiUtils.h"

namespace NOWA
{
    using namespace rapidxml;
    using namespace luabind;

    namespace
    {
        // The surface ray starts this far above the player's origin, along his own up direction, so it never starts below the surface.
        const Ogre::Real RIDE_RAY_START = 0.5f;
        // The surface may fall away this far below the feet, before the player counts as having lost it (he then falls off).
        const Ogre::Real RIDE_STICK_DISTANCE = 0.6f;
        // The ride ends on ground flatter than this (cosine, about 14 degrees), once the player has been rolled back upright.
        const Ogre::Real RIDE_EXIT_NORMAL_UP = 0.97f;
        // Below this speed the player stalls in the looping and falls off, wherever he is.
        const Ogre::Real RIDE_STALL_SPEED = 0.5f;

        Ogre::Vector3 flatNormalised(Ogre::Vector3 vector)
        {
            vector.z = 0.0f;
            if (vector.squaredLength() < 0.000001f)
            {
                return Ogre::Vector3::ZERO;
            }
            vector.normalise();
            return vector;
        }

        // Signed angle (radians, counter clockwise around +z) from one direction in the x/y plane to another.
        Ogre::Real signedAngleZ(const Ogre::Vector3& from, const Ogre::Vector3& to)
        {
            const Ogre::Real cross = from.x * to.y - from.y * to.x;
            const Ogre::Real dot = from.x * to.x + from.y * to.y;
            return std::atan2(cross, dot);
        }
    }

    SonicLoopComponent::SonicLoopComponent() :
        GameObjectComponent(),
        name("SonicLoopComponent"),
        activated(new Variant(SonicLoopComponent::AttrActivated(), true, this->attributes)),
        playerId(new Variant(SonicLoopComponent::AttrPlayerId(), static_cast<unsigned long>(0), this->attributes, true)),
        otherLaneId(new Variant(SonicLoopComponent::AttrOtherLaneId(), static_cast<unsigned long>(0), this->attributes, true)),
        minSpeed(new Variant(SonicLoopComponent::AttrMinSpeed(), 4.0f, this->attributes)),
        minOverheadSpeed(new Variant(SonicLoopComponent::AttrMinOverheadSpeed(), 5.0f, this->attributes)),
        maxSpeed(new Variant(SonicLoopComponent::AttrMaxSpeed(), 30.0f, this->attributes)),
        startAngle(new Variant(SonicLoopComponent::AttrStartAngle(), 35.0f, this->attributes)),
        runOutDeceleration(new Variant(SonicLoopComponent::AttrRunOutDeceleration(), 25.0f, this->attributes)),
        rideZOffset(new Variant(SonicLoopComponent::AttrRideZOffset(), 0.0f, this->attributes)),
        entrySpeed(new Variant(SonicLoopComponent::AttrEntrySpeed(), 0.0f, this->attributes)),
        activationMargin(new Variant(SonicLoopComponent::AttrActivationMargin(), 2.0f, this->attributes)),
        rideState(RideState::IDLE),
        currentLane(-1),
        overhead(false),
        rideSpeed(0.0f),
        rideTangent(Ogre::Vector3::UNIT_X),
        previousNormal(Ogre::Vector3::UNIT_Y),
        desiredGap(0.05f),
        uprightOrientation(Ogre::Quaternion::IDENTITY),
        recoverTimer(0.0f),
        rayCategories(0xFFFFFFFF),
        rideStartZ(0.0f),
        rideRotation(0.0f),
        rideDirectionSign(1.0f),
        rideTargetZ(0.0f),
        rideZSign(1.0f),
        constraintReleased(false),
        savedConstraintAxis(Ogre::Vector3::ZERO),
        directionReleased(false),
        lastFlatGround(false),
        savedConstraintDirection(Ogre::Vector3::ZERO)
    {
        this->laneCollidable[0] = true;
        this->laneCollidable[1] = true;

        this->activated->setDescription("Whether the looping is active. Deactivated, both lanes collide and the player is never driven.");
        this->playerId->setDescription("Id of the player game object (needs a PlayerControllerJumpNRunComponent with 'Use Sonic' on).");
        this->otherLaneId->setDescription("Id of lane B: the game object (physics artifact) with the arc from the top down the other side and the floor behind the looping. "
                                          "This game object is lane A: the floor in front of the looping and the arc up to the top. Build both flat, without depth offset.");
        this->minSpeed->setDescription("Speed the player must have at least, so that the ride starts on ground steeper than 'Start Angle'.");
        this->minOverheadSpeed->setDescription("Upside down, the player falls off when he gets slower than this.");
        this->maxSpeed->setDescription("Highest speed during the ride. Gravity accelerates the player downhill, this caps it.");
        this->startAngle->setDescription("Angle of the ground (degrees, 0 = flat) from which on the ride takes over the movement.");
        this->runOutDeceleration->setDescription("Deceleration (m/s^2) of the ride on flat ground. The ride hands the player back to the walking state, once he is not faster than "
                                                 "his physics max speed anymore, so the speed of a drop carries him on into the looping and runs out behind it.");
        this->rideZOffset->setDescription("Depth (z) the player wanders during one full looping, so that he follows a visible spiral looping (own ProceduralPlatform with depth nudge, "
                                          "without physics; the lanes are then invisible ghosts). 0 keeps him in his plane. During the ride the 'ConstraintAxis' plane is released and set again at the new depth afterwards.");
        this->entrySpeed->setDescription("Speed the player gets at least when the ride starts (a boost like a dash pad), so that he makes the looping from a normal run. "
                                         "0 = off, then he only has the speed he brings along, e.g. from a drop in front of the looping.");
        this->activationMargin->setDescription("Distance around both lanes in which the lane collision is switched. Further away both lanes always collide.");
    }

    SonicLoopComponent::~SonicLoopComponent(void)
    {
    }

    const Ogre::String& SonicLoopComponent::getName() const
    {
        return this->name;
    }

    void SonicLoopComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<SonicLoopComponent>(SonicLoopComponent::getStaticClassId(), SonicLoopComponent::getStaticClassName());
    }

    void SonicLoopComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool SonicLoopComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PlayerId")
        {
            this->playerId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "OtherLaneId")
        {
            this->otherLaneId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinSpeed")
        {
            this->minSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinOverheadSpeed")
        {
            this->minOverheadSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxSpeed")
        {
            this->maxSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "StartAngle")
        {
            this->startAngle->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RunOutDeceleration")
        {
            this->runOutDeceleration->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RideZOffset")
        {
            this->rideZOffset->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "EntrySpeed")
        {
            this->entrySpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ActivationMargin")
        {
            this->activationMargin->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr SonicLoopComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        SonicLoopComponentPtr clonedCompPtr(boost::make_shared<SonicLoopComponent>());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setPlayerId(this->playerId->getULong());
        clonedCompPtr->setOtherLaneId(this->otherLaneId->getULong());
        clonedCompPtr->setMinSpeed(this->minSpeed->getReal());
        clonedCompPtr->setMinOverheadSpeed(this->minOverheadSpeed->getReal());
        clonedCompPtr->setMaxSpeed(this->maxSpeed->getReal());
        clonedCompPtr->setStartAngle(this->startAngle->getReal());
        clonedCompPtr->setRunOutDeceleration(this->runOutDeceleration->getReal());
        clonedCompPtr->setRideZOffset(this->rideZOffset->getReal());
        clonedCompPtr->setEntrySpeed(this->entrySpeed->getReal());
        clonedCompPtr->setActivationMargin(this->activationMargin->getReal());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool SonicLoopComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[SonicLoopComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool SonicLoopComponent::connect(void)
    {
        this->rideState = RideState::IDLE;
        this->currentLane = -1;
        this->overhead = false;
        this->laneCollidable[0] = true;
        this->laneCollidable[1] = true;
        return true;
    }

    bool SonicLoopComponent::disconnect(void)
    {
        // Never leave the player driven or a lane switched off behind, e.g. when the simulation stops in the middle of the looping.
        if (RideState::IDLE != this->rideState)
        {
            GameObject* player = this->getPlayer();
            if (nullptr != player)
            {
                auto playerControllerCompPtr = NOWA::makeStrongPtr(player->getComponent<PlayerControllerJumpNRunComponent>());
                if (nullptr != playerControllerCompPtr)
                {
                    playerControllerCompPtr->setExternallyDriven(false);
                }
            }
        }
        this->rideState = RideState::IDLE;
        this->currentLane = -1;
        // A released plane or up vector needs nothing here: the PhysicsActiveComponent creates both again from its attributes on the next connect.
        this->constraintReleased = false;
        this->directionReleased = false;
        this->restoreLanes();
        return true;
    }

    bool SonicLoopComponent::onCloned(void)
    {
        // Only the lane may belong to the cloned group, the player is usually not cloned with it, so its id stays.
        GameObjectPtr otherLaneGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getClonedGameObjectFromPriorId(this->otherLaneId->getULong());
        if (nullptr != otherLaneGameObjectPtr)
        {
            this->setOtherLaneId(otherLaneGameObjectPtr->getId());
        }
        return true;
    }

    void SonicLoopComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
    }

    GameObject* SonicLoopComponent::getPlayer(void) const
    {
        if (0 == this->playerId->getULong())
        {
            return nullptr;
        }
        // Looked up every frame by id and never kept: the player may be deleted at any time.
        GameObjectPtr playerGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->playerId->getULong());
        return playerGameObjectPtr.get();
    }

    PhysicsComponent* SonicLoopComponent::getLanePhysics(int lane) const
    {
        GameObject* laneGameObject = nullptr;
        if (0 == lane)
        {
            laneGameObject = this->gameObjectPtr.get();
        }
        else if (1 == lane && 0 != this->otherLaneId->getULong())
        {
            laneGameObject = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->otherLaneId->getULong()).get();
        }

        if (nullptr == laneGameObject)
        {
            return nullptr;
        }

        auto physicsCompPtr = NOWA::makeStrongPtr(laneGameObject->getComponent<PhysicsComponent>());
        return (nullptr != physicsCompPtr) ? physicsCompPtr.get() : nullptr;
    }

    int SonicLoopComponent::getLaneOfGameObject(GameObject* gameObject) const
    {
        if (nullptr == gameObject)
        {
            return -1;
        }
        if (gameObject->getId() == this->gameObjectPtr->getId())
        {
            return 0;
        }
        if (0 != this->otherLaneId->getULong() && gameObject->getId() == this->otherLaneId->getULong())
        {
            return 1;
        }
        return -1;
    }

    void SonicLoopComponent::setLaneCollidable(int lane, bool collidable)
    {
        // Only on a change: the collision mode of the shape is not touched every frame.
        if (lane < 0 || lane > 1 || this->laneCollidable[lane] == collidable)
        {
            return;
        }

        PhysicsComponent* lanePhysics = this->getLanePhysics(lane);
        if (nullptr != lanePhysics)
        {
            lanePhysics->setCollidable(collidable);
        }
        this->laneCollidable[lane] = collidable;
    }

    void SonicLoopComponent::restoreLanes(void)
    {
        this->setLaneCollidable(0, true);
        this->setLaneCollidable(1, true);
    }

    bool SonicLoopComponent::isPlayerNearLoop(PhysicsActiveComponent* playerPhysics) const
    {
        const Ogre::Vector3 playerPosition = playerPhysics->getPosition();
        const Ogre::Real margin = this->activationMargin->getReal();

        for (int lane = 0; lane < 2; lane++)
        {
            PhysicsComponent* lanePhysics = this->getLanePhysics(lane);
            if (nullptr == lanePhysics || nullptr == lanePhysics->getBody())
            {
                continue;
            }

            const Ogre::AxisAlignedBox box = lanePhysics->getBody()->getAABB();
            if (false == box.isFinite())
            {
                continue;
            }

            // Only x and y count, the looping is flat in the player's plane.
            const Ogre::Vector3 minimum = box.getMinimum();
            const Ogre::Vector3 maximum = box.getMaximum();
            if (playerPosition.x >= minimum.x - margin && playerPosition.x <= maximum.x + margin && playerPosition.y >= minimum.y - margin && playerPosition.y <= maximum.y + margin)
            {
                return true;
            }
        }
        return false;
    }

    Ogre::Real SonicLoopComponent::getRollError(PhysicsActiveComponent* playerPhysics, const Ogre::Vector3& targetUp) const
    {
        const Ogre::Vector3 currentUp = flatNormalised(playerPhysics->getOrientation() * Ogre::Vector3::UNIT_Y);
        if (Ogre::Vector3::ZERO == currentUp)
        {
            return 0.0f;
        }
        return signedAngleZ(currentUp, targetUp);
    }

    Ogre::Real SonicLoopComponent::getDepthVelocity(PhysicsActiveComponent* playerPhysics) const
    {
        if (false == this->constraintReleased)
        {
            return 0.0f;
        }
        // Velocity towards the target depth, the body is never placed (see the physics setPosition rule).
        return Ogre::Math::Clamp((this->rideTargetZ - playerPhysics->getPosition().z) * 10.0f, -10.0f, 10.0f);
    }

    void SonicLoopComponent::restoreConstraintAxis(PhysicsActiveComponent* playerPhysics)
    {
        if (true == this->directionReleased)
        {
            // After the orientation is upright again (finishRide), so the up vector joint starts without an error to pull out
            playerPhysics->setConstraintDirection(this->savedConstraintDirection);
            this->directionReleased = false;
        }

        if (true == this->constraintReleased)
        {
            // Creates the plane again at the body's current position, i.e. on the new depth.
            playerPhysics->setConstraintAxis(this->savedConstraintAxis);
            this->constraintReleased = false;
        }
    }

    void SonicLoopComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || dt <= 0.0f)
        {
            return;
        }

        GameObject* player = this->getPlayer();
        PhysicsActiveComponent* playerPhysics = nullptr;
        PlayerControllerJumpNRunComponent* playerController = nullptr;

        if (nullptr != player)
        {
            auto physicsActiveCompPtr = NOWA::makeStrongPtr(player->getComponent<PhysicsActiveComponent>());
            auto playerControllerCompPtr = NOWA::makeStrongPtr(player->getComponent<PlayerControllerJumpNRunComponent>());
            playerPhysics = (nullptr != physicsActiveCompPtr) ? physicsActiveCompPtr.get() : nullptr;
            playerController = (nullptr != playerControllerCompPtr) ? playerControllerCompPtr.get() : nullptr;
        }

        if (nullptr == playerPhysics || nullptr == playerController || nullptr == playerPhysics->getBody())
        {
            this->rideState = RideState::IDLE;
            this->currentLane = -1;
            this->restoreLanes();
            return;
        }

        if (false == this->activated->getBool())
        {
            if (RideState::IDLE != this->rideState)
            {
                this->finishRide(playerPhysics, playerController);
            }
            this->currentLane = -1;
            this->restoreLanes();
            return;
        }

        // The surface ray only sees the two lanes, never the player's own weapon box or anything else in the looping.
        this->rayCategories = this->gameObjectPtr->getCategoryId();
        if (0 != this->otherLaneId->getULong())
        {
            GameObjectPtr otherLaneGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->otherLaneId->getULong());
            if (nullptr != otherLaneGameObjectPtr)
            {
                this->rayCategories |= otherLaneGameObjectPtr->getCategoryId();
            }
        }

        if (RideState::RIDING == this->rideState)
        {
            this->updateRide(dt, playerPhysics, playerController);
        }
        else if (RideState::RECOVERING == this->rideState)
        {
            this->updateRecovering(dt, playerPhysics, playerController);
        }
        else
        {
            if (false == this->isPlayerNearLoop(playerPhysics))
            {
                this->currentLane = -1;
                this->restoreLanes();
                return;
            }

            const bool grounded = playerController->getHeight() - player->getBottomOffset().y <= 0.5f;
            if (true == grounded)
            {
                const int laneBelow = this->getLaneOfGameObject(playerController->getHitGameObjectBelow());
                if (laneBelow >= 0)
                {
                    this->currentLane = laneBelow;
                }
            }

            // The ride only starts on a lane, in sonic mode, fast enough and on ground steeper than the start angle. Below that angle the walking state
            // handles the slope on its own.
            if (true == grounded && this->currentLane >= 0 && true == playerController->getUseSonic() && false == playerController->getExternallyDriven() && false == playerController->getIsFallen())
            {
                Ogre::Vector3 groundNormal = playerController->getNormal();
                groundNormal = flatNormalised(groundNormal);
                const Ogre::Real minNormalUp = Ogre::Math::Cos(Ogre::Degree(this->startAngle->getReal()));

                if (Ogre::Vector3::ZERO != groundNormal && groundNormal.y < minNormalUp)
                {
                    Ogre::Vector3 velocity = playerPhysics->getVelocity();
                    velocity.z = 0.0f;
                    if (velocity.length() >= this->minSpeed->getReal())
                    {
                        this->startRide(playerPhysics, playerController, groundNormal);
                    }
                }
            }
        }

        // Lane switch: near the looping only the lane the player is on collides, so he passes the crossing at the bottom. Upside down (and while falling off)
        // both collide, at the top he moves over from one lane onto the other.
        if (RideState::RECOVERING == this->rideState || (RideState::RIDING == this->rideState && true == this->overhead) || this->currentLane < 0)
        {
            this->restoreLanes();
        }
        else
        {
            this->setLaneCollidable(this->currentLane, true);
            this->setLaneCollidable(1 - this->currentLane, false);
        }
    }

    void SonicLoopComponent::startRide(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController, const Ogre::Vector3& groundNormal)
    {
        Ogre::Vector3 velocity = playerPhysics->getVelocity();
        velocity.z = 0.0f;

        Ogre::Vector3 tangent(-groundNormal.y, groundNormal.x, 0.0f);
        if (tangent.dotProduct(velocity) < 0.0f)
        {
            tangent = -tangent;
        }

        // The player stands upright when the ride starts, so the yaw of his orientation is all he needs again after the ride.
        this->uprightOrientation = Ogre::Quaternion(playerPhysics->getOrientation().getYaw(), Ogre::Vector3::UNIT_Y);
        this->rideTangent = tangent;
        this->rideSpeed = std::min(std::max(velocity.length(), this->entrySpeed->getReal()), this->maxSpeed->getReal());
        this->previousNormal = groundNormal;
        this->overhead = false;

        // The gap between the origin and the surface right now is the one the ride keeps, whatever the player's origin is (feet or center).
        this->desiredGap = 0.05f;
        PhysicsActiveComponent::ContactData contactData = playerPhysics->getContactBelow(7, Ogre::Vector3(0.0f, RIDE_RAY_START, 0.0f), false, this->rayCategories, true);
        if (this->getLaneOfGameObject(contactData.getHitGameObject()) >= 0)
        {
            this->desiredGap = Ogre::Math::Clamp(contactData.getHeight() - RIDE_RAY_START, 0.0f, 0.5f);
        }

        // Depth wandering: only with a 'Ride Z Offset' and a player that is held on a plane at all. The plane is released for the ride and set again afterwards.
        this->rideStartZ = playerPhysics->getPosition().z;
        this->rideTargetZ = this->rideStartZ;
        this->rideRotation = 0.0f;
        this->rideDirectionSign = (tangent.x >= 0.0f) ? 1.0f : -1.0f;
        this->rideZSign = (1 == this->currentLane) ? -1.0f : 1.0f;
        this->constraintReleased = false;
        if (Ogre::Math::Abs(this->rideZOffset->getReal()) > 0.001f)
        {
            this->savedConstraintAxis = playerPhysics->getConstraintAxis();
            if (Ogre::Vector3::ZERO != this->savedConstraintAxis)
            {
                playerPhysics->releaseConstraintAxis();
                this->constraintReleased = true;
            }
        }

        // Attention: the player's up vector joint ('ConstraintDirection' 0 1 0) holds him upright. With it the roll never happened: he stayed upright on the
        // rising arc, lost the surface under his feet at about 45 degrees and was thrown back. Released for the ride, set again afterwards.
        this->directionReleased = false;
        this->savedConstraintDirection = playerPhysics->getConstraintDirection();
        if (Ogre::Vector3::ZERO != this->savedConstraintDirection)
        {
            playerPhysics->releaseConstraintDirection();
            this->directionReleased = true;
        }

        this->lastFlatGround = false;
        playerController->setExternallyDriven(true);
        this->rideState = RideState::RIDING;
    }

    void SonicLoopComponent::updateRide(Ogre::Real dt, PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController)
    {
        // The ray goes along the player's OWN down direction, so it finds the surface under his feet at any angle, upside down included.
        PhysicsActiveComponent::ContactData contactData = playerPhysics->getContactBelow(7, Ogre::Vector3(0.0f, RIDE_RAY_START, 0.0f), false, this->rayCategories, true);

        const int laneBelow = this->getLaneOfGameObject(contactData.getHitGameObject());
        const Ogre::Real gap = contactData.getHeight() - RIDE_RAY_START;
        const Ogre::Vector3 normal = flatNormalised(contactData.getNormal());

        if (laneBelow < 0 || gap > this->desiredGap + RIDE_STICK_DISTANCE || Ogre::Vector3::ZERO == normal)
        {
            if (true == this->lastFlatGround)
            {
                // End of a lane during the run out behind the looping: no fall, the walking state takes over at normal speed. Falling off here
                // kept the full ride speed and the player flew on out of the level.
                this->handBack(playerPhysics, playerController);
                return;
            }
            // Lost the surface in the looping (a jump ramp at the top): fall off
            this->endRide(playerPhysics, playerController, true);
            return;
        }

        this->currentLane = laneBelow;
        this->overhead = normal.y < 0.0f;

        Ogre::Vector3 tangent(-normal.y, normal.x, 0.0f);
        if (tangent.dotProduct(this->rideTangent) < 0.0f)
        {
            tangent = -tangent;
        }
        this->rideTangent = tangent;

        // Gravity along the surface: slower uphill, faster downhill, as for a ball in a half pipe.
        this->rideSpeed += playerPhysics->getGravity().dotProduct(tangent) * dt;

        const bool flatGround = normal.y > RIDE_EXIT_NORMAL_UP;
        this->lastFlatGround = flatGround;
        if (true == flatGround)
        {
            // On flat ground the ride runs out, otherwise the speed of a drop would carry the player on forever (the ride knows no friction).
            this->rideSpeed -= this->runOutDeceleration->getReal() * dt;
        }
        this->rideSpeed = Ogre::Math::Clamp(this->rideSpeed, 0.0f, this->maxSpeed->getReal());

        // The hand back speed: the player's own max speed. Faster than that, the walking state would cut the speed of a drop away at once, also on the flat
        // floor between a drop and the looping.
        const Ogre::Real handBackSpeed = std::max(playerPhysics->getMaxSpeed(), RIDE_STALL_SPEED * 2.0f);

        if ((false == flatGround && this->rideSpeed < RIDE_STALL_SPEED) || (true == this->overhead && this->rideSpeed < this->minOverheadSpeed->getReal()))
        {
            this->endRide(playerPhysics, playerController, true);
            return;
        }

        // How far round the looping the player is: the surface normal turns once by 360 degrees per round, counter clockwise when running to the right.
        // A drop in front of the looping turns it back and forth and adds nothing. Rolling back down the entry takes the progress back again.
        const Ogre::Real normalTurn = signedAngleZ(this->previousNormal, normal);
        this->rideRotation += normalTurn;
        const Ogre::Real progress = Ogre::Math::Clamp(this->rideRotation * this->rideDirectionSign / Ogre::Math::TWO_PI, 0.0f, 1.0f);
        this->rideTargetZ = this->rideStartZ + this->rideZOffset->getReal() * this->rideZSign * progress;

        // Along the surface plus a correction that holds the gap. Velocity only, the body is never placed (see the physics setPosition rule).
        const Ogre::Real gapCorrection = Ogre::Math::Clamp((gap - this->desiredGap) * 15.0f, -6.0f, 6.0f);
        Ogre::Vector3 velocity = tangent * this->rideSpeed - normal * gapCorrection;
        velocity.z = this->getDepthVelocity(playerPhysics);
        playerPhysics->applyRequiredForceForVelocity(velocity);

        // Roll with the surface: how fast the normal turns (feed forward) plus what is still missing. Around world z only, so the player stays in his plane.
        const Ogre::Real normalTurnRate = normalTurn / dt;
        const Ogre::Real rollError = this->getRollError(playerPhysics, normal);
        const Ogre::Real omegaZ = Ogre::Math::Clamp(normalTurnRate + rollError * 12.0f, -30.0f, 30.0f);
        playerPhysics->applyOmegaForce(Ogre::Vector3(0.0f, 0.0f, omegaZ));
        this->previousNormal = normal;

        // Out of the looping (or rolled back down the entry): flat ground, upright again and back at normal speed, the walking state takes over.
        if (true == flatGround && Ogre::Math::Abs(rollError) < Ogre::Degree(5.0f).valueRadians() && this->rideSpeed <= handBackSpeed)
        {
            this->handBack(playerPhysics, playerController);
        }
    }

    void SonicLoopComponent::updateRecovering(Ogre::Real dt, PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController)
    {
        // Falling off: the velocity is free (gravity), only the roll back to upright is driven.
        this->recoverTimer += dt;

        const Ogre::Real rollError = this->getRollError(playerPhysics, Ogre::Vector3::UNIT_Y);
        const bool depthReached = false == this->constraintReleased || Ogre::Math::Abs(this->rideTargetZ - playerPhysics->getPosition().z) < 0.05f;
        if ((Ogre::Math::Abs(rollError) < Ogre::Degree(3.0f).valueRadians() && true == depthReached) || this->recoverTimer > 1.0f)
        {
            this->finishRide(playerPhysics, playerController);
            return;
        }

        if (true == this->constraintReleased)
        {
            // Without the plane the depth must still be driven back onto a lane. That needs a velocity command, and a commanded velocity is latched,
            // so the fall is integrated here (the latch would only let one substep of gravity through per frame).
            Ogre::Vector3 velocity = playerPhysics->getVelocity() + playerPhysics->getGravity() * dt;
            velocity.z = this->getDepthVelocity(playerPhysics);
            playerPhysics->applyRequiredForceForVelocity(velocity);
        }

        playerPhysics->applyOmegaForce(Ogre::Vector3(0.0f, 0.0f, Ogre::Math::Clamp(rollError * 10.0f, -15.0f, 15.0f)));
    }

    void SonicLoopComponent::endRide(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController, bool fallOff)
    {
        if (true == fallOff)
        {
            // Releases the latched ride velocity, else the latch would keep the player flying along the last tangent and gravity would only get one substep per frame.
            playerPhysics->clearLatchedValues();
            // Falling off, the player goes back onto the depth of the nearer end of the looping
            const Ogre::Real progress = Ogre::Math::Clamp(this->rideRotation * this->rideDirectionSign / Ogre::Math::TWO_PI, 0.0f, 1.0f);
            this->rideTargetZ = this->rideStartZ + ((progress >= 0.5f) ? this->rideZOffset->getReal() * this->rideZSign : 0.0f);
            this->rideState = RideState::RECOVERING;
            this->recoverTimer = 0.0f;
            this->overhead = false;
            this->currentLane = -1;
            return;
        }

        this->finishRide(playerPhysics, playerController);
    }

    void SonicLoopComponent::handBack(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController)
    {
        // Hands the player back with at most his normal speed along the last tangent, without any vertical part. The walking state carries the
        // velocity over (also airborne), so a remaining ride speed would push him on until he leaves the level.
        const Ogre::Real handBackSpeed = std::max(playerPhysics->getMaxSpeed(), RIDE_STALL_SPEED * 2.0f);
        Ogre::Vector3 direction = this->rideTangent;
        direction.y = 0.0f;
        direction.z = 0.0f;
        if (direction.squaredLength() > 0.0001f)
        {
            direction.normalise();
            playerPhysics->applyRequiredForceForVelocity(direction * std::min(this->rideSpeed, handBackSpeed));
        }
        this->finishRide(playerPhysics, playerController);
    }

    void SonicLoopComponent::finishRide(PhysicsActiveComponent* playerPhysics, PlayerControllerJumpNRunComponent* playerController)
    {
        playerPhysics->applyOmegaForce(Ogre::Vector3::ZERO);
        // Once per ride, the last few degrees of roll. The walking state only holds the yaw and would never take a roll back.
        playerPhysics->setOrientation(this->uprightOrientation);
        this->restoreConstraintAxis(playerPhysics);
        playerController->setExternallyDriven(false);
        this->rideState = RideState::IDLE;
        this->overhead = false;
    }

    void SonicLoopComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (SonicLoopComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (SonicLoopComponent::AttrPlayerId() == attribute->getName())
        {
            this->setPlayerId(attribute->getULong());
        }
        else if (SonicLoopComponent::AttrOtherLaneId() == attribute->getName())
        {
            this->setOtherLaneId(attribute->getULong());
        }
        else if (SonicLoopComponent::AttrMinSpeed() == attribute->getName())
        {
            this->setMinSpeed(attribute->getReal());
        }
        else if (SonicLoopComponent::AttrMinOverheadSpeed() == attribute->getName())
        {
            this->setMinOverheadSpeed(attribute->getReal());
        }
        else if (SonicLoopComponent::AttrMaxSpeed() == attribute->getName())
        {
            this->setMaxSpeed(attribute->getReal());
        }
        else if (SonicLoopComponent::AttrStartAngle() == attribute->getName())
        {
            this->setStartAngle(attribute->getReal());
        }
        else if (SonicLoopComponent::AttrRunOutDeceleration() == attribute->getName())
        {
            this->setRunOutDeceleration(attribute->getReal());
        }
        else if (SonicLoopComponent::AttrRideZOffset() == attribute->getName())
        {
            this->setRideZOffset(attribute->getReal());
        }
        else if (SonicLoopComponent::AttrEntrySpeed() == attribute->getName())
        {
            this->setEntrySpeed(attribute->getReal());
        }
        else if (SonicLoopComponent::AttrActivationMargin() == attribute->getName())
        {
            this->setActivationMargin(attribute->getReal());
        }
    }

    void SonicLoopComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "PlayerId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->playerId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "OtherLaneId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->otherLaneId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinOverheadSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minOverheadSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MaxSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "StartAngle"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->startAngle->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RunOutDeceleration"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->runOutDeceleration->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RideZOffset"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->rideZOffset->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "EntrySpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->entrySpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ActivationMargin"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->activationMargin->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String SonicLoopComponent::getClassName(void) const
    {
        return "SonicLoopComponent";
    }

    Ogre::String SonicLoopComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void SonicLoopComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool SonicLoopComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void SonicLoopComponent::setPlayerId(unsigned long playerId)
    {
        this->playerId->setValue(playerId);
    }

    unsigned long SonicLoopComponent::getPlayerId(void) const
    {
        return this->playerId->getULong();
    }

    void SonicLoopComponent::setOtherLaneId(unsigned long otherLaneId)
    {
        // A lane switched off by the old id would stay off
        this->restoreLanes();
        this->otherLaneId->setValue(otherLaneId);
    }

    unsigned long SonicLoopComponent::getOtherLaneId(void) const
    {
        return this->otherLaneId->getULong();
    }

    void SonicLoopComponent::setMinSpeed(Ogre::Real minSpeed)
    {
        this->minSpeed->setValue(std::max(0.0f, minSpeed));
    }

    Ogre::Real SonicLoopComponent::getMinSpeed(void) const
    {
        return this->minSpeed->getReal();
    }

    void SonicLoopComponent::setMinOverheadSpeed(Ogre::Real minOverheadSpeed)
    {
        this->minOverheadSpeed->setValue(std::max(0.0f, minOverheadSpeed));
    }

    Ogre::Real SonicLoopComponent::getMinOverheadSpeed(void) const
    {
        return this->minOverheadSpeed->getReal();
    }

    void SonicLoopComponent::setMaxSpeed(Ogre::Real maxSpeed)
    {
        this->maxSpeed->setValue(std::max(1.0f, maxSpeed));
    }

    Ogre::Real SonicLoopComponent::getMaxSpeed(void) const
    {
        return this->maxSpeed->getReal();
    }

    void SonicLoopComponent::setStartAngle(Ogre::Real startAngle)
    {
        this->startAngle->setValue(Ogre::Math::Clamp(startAngle, 5.0f, 85.0f));
    }

    Ogre::Real SonicLoopComponent::getStartAngle(void) const
    {
        return this->startAngle->getReal();
    }

    void SonicLoopComponent::setRunOutDeceleration(Ogre::Real runOutDeceleration)
    {
        this->runOutDeceleration->setValue(std::max(0.0f, runOutDeceleration));
    }

    Ogre::Real SonicLoopComponent::getRunOutDeceleration(void) const
    {
        return this->runOutDeceleration->getReal();
    }

    void SonicLoopComponent::setRideZOffset(Ogre::Real rideZOffset)
    {
        this->rideZOffset->setValue(rideZOffset);
    }

    Ogre::Real SonicLoopComponent::getRideZOffset(void) const
    {
        return this->rideZOffset->getReal();
    }

    void SonicLoopComponent::setEntrySpeed(Ogre::Real entrySpeed)
    {
        this->entrySpeed->setValue(std::max(0.0f, entrySpeed));
    }

    Ogre::Real SonicLoopComponent::getEntrySpeed(void) const
    {
        return this->entrySpeed->getReal();
    }

    void SonicLoopComponent::setActivationMargin(Ogre::Real activationMargin)
    {
        this->activationMargin->setValue(std::max(0.0f, activationMargin));
    }

    Ogre::Real SonicLoopComponent::getActivationMargin(void) const
    {
        return this->activationMargin->getReal();
    }

    bool SonicLoopComponent::isRiding(void) const
    {
        return RideState::RIDING == this->rideState;
    }

    // Lua registration part

    SonicLoopComponent* getSonicLoopComponent(GameObject* gameObject)
    {
        return makeStrongPtr<SonicLoopComponent>(gameObject->getComponent<SonicLoopComponent>()).get();
    }

    SonicLoopComponent* getSonicLoopComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<SonicLoopComponent>(gameObject->getComponentFromName<SonicLoopComponent>(name)).get();
    }

    void SonicLoopComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<SonicLoopComponent, GameObjectComponent>("SonicLoopComponent").def("setActivated", &SonicLoopComponent::setActivated).def("isActivated", &SonicLoopComponent::isActivated).def("isRiding", &SonicLoopComponent::isRiding)];

        LuaScriptApi::getInstance()->addClassToCollection("SonicLoopComponent", "class inherits GameObjectComponent", SonicLoopComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("SonicLoopComponent", "void setActivated(bool activated)", "Sets whether the looping is active. Deactivated, both lanes collide and the player is never driven.");
        LuaScriptApi::getInstance()->addClassToCollection("SonicLoopComponent", "bool isActivated()", "Gets whether the looping is active.");
        LuaScriptApi::getInstance()->addClassToCollection("SonicLoopComponent", "bool isRiding()", "Gets whether the player is riding through the looping at the moment.");

        gameObjectClass.def("getSonicLoopComponent", (SonicLoopComponent * (*)(GameObject*)) & getSonicLoopComponent);
        gameObjectClass.def("getSonicLoopComponentFromName", &getSonicLoopComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SonicLoopComponent getSonicLoopComponent()", "Gets the component. This can be used if the game object has this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SonicLoopComponent getSonicLoopComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castSonicLoopComponent", &GameObjectController::cast<SonicLoopComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "SonicLoopComponent castSonicLoopComponent(SonicLoopComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool SonicLoopComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // The owner is lane A and needs a physics body whose collision can be switched
        auto physicsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsComponent>());
        return nullptr != physicsCompPtr;
    }

}; // namespace end
