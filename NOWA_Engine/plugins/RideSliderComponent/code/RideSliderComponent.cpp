#include "NOWAPrecompiled.h"
#include "RideSliderComponent.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/JointComponents.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/PhysicsCompoundConnectionComponent.h"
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
        // Meters to the target, that count as arrived.
        const Ogre::Real ARRIVE_TOLERANCE = 0.15f;
        // Max. height of the feet above the slider, that counts as touching it: the slider starts at the first touch (landing on it),
        // the player does not have to stand still on it first.
        const Ogre::Real TOUCH_HEIGHT = 0.5f;
        // Waypoint mode: how strongly a waiting slider is pulled back to its point (1/s), e.g. when the player lands on it.
        const Ogre::Real HOLD_GAIN = 4.0f;
        // Joint mode: below this speed along the pin (m/s) the slider counts as standing still. If it stands still that long (s) on its way
        // out or back, it counts as arrived there. Otherwise a slider that the joint stops a little before its target (stop distance, stiffness,
        // something in the way) stayed in its state for ever: it never drove back to the player.
        const Ogre::Real STALL_SPEED = 0.05f;
        const Ogre::Real STALL_TIME = 0.75f;

        // All connected sliders, for the group rule. Only touched on the logic thread (connect, disconnect, update).
        std::vector<RideSliderComponent*>& getConnectedSliders(void)
        {
            static std::vector<RideSliderComponent*> connectedSliders;
            return connectedSliders;
        }

        void removeConnectedSlider(RideSliderComponent* slider)
        {
            std::vector<RideSliderComponent*>& connectedSliders = getConnectedSliders();
            connectedSliders.erase(std::remove(connectedSliders.begin(), connectedSliders.end(), slider), connectedSliders.end());
        }
    }

    RideSliderComponent::RideSliderComponent() :
        GameObjectComponent(),
        name("RideSliderComponent"),
        activated(new Variant(RideSliderComponent::AttrActivated(), true, this->attributes)),
        playerId(new Variant(RideSliderComponent::AttrPlayerId(), static_cast<unsigned long>(0), this->attributes, true)),
        returnDelay(new Variant(RideSliderComponent::AttrReturnDelay(), 1.5f, this->attributes)),
        returnRate(new Variant(RideSliderComponent::AttrReturnRate(), 8.0f, this->attributes)),
        group(new Variant(RideSliderComponent::AttrGroup(), Ogre::String(""), this->attributes)),
        pingPong(new Variant(RideSliderComponent::AttrPingPong(), false, this->attributes)),
        startRunning(new Variant(RideSliderComponent::AttrStartRunning(), false, this->attributes)),
        speed(new Variant(RideSliderComponent::AttrSpeed(), 4.0f, this->attributes)),
        waypointsCount(new Variant(RideSliderComponent::AttrWaypointsCount(), static_cast<unsigned int>(0), this->attributes)),
        rideState(RideState::HOME),
        armed(true),
        pingPongRunning(false),
        offTimer(0.0f),
        farEnd(0.0f),
        outboundRate(1.0f),
        homePosition(Ogre::Vector3::ZERO),
        pinDirection(Ogre::Vector3::UNIT_X),
        pathIndex(0),
        pathStep(1)
    {
        this->activated->setDescription("Whether the slider reacts on the player. Deactivated, it stays where it is.");
        this->playerId->setDescription("Id of the player game object (needs a PlayerControllerJumpNRunComponent). The slider starts, when he stands on it.");
        this->returnDelay->setDescription("Seconds the player must be off the slider at its far end, until it drives back home.");
        this->returnRate->setDescription("Speed (m/s) of the way back home without the player. The way out uses the 'Linear Rate' of the JointSliderActuatorComponent.");
        this->group->setDescription("Sliders with the same group (e.g. 'Level20') never start, while another one of the group carries the player or waits at its far end. "
                                    "Empty = no group, the slider always starts.");
        this->pingPong->setDescription("Once the player has started the slider, it never waits for him again: it drives back and forth between home and its far end on its own, "
                                       "with a pause of 'Return Delay' seconds at both ends, out with the 'Linear Rate' of the joint (or 'Speed'), back with 'Return Rate'. "
                                       "It blocks its group whenever it is not at home, and leaves home only when no other slider of the group blocks.");
        this->startRunning->setDescription("Only with 'Ping Pong': the slider does not wait for the player, it drives back and forth from the start of the scene on "
                                           "(first pause 'Return Delay' at home). Unlike a joint with 'Direction Change' and 'Repeat' it keeps the player carried, so he does not slip.");
        this->speed->setDescription("Speed (m/s) of the ride along the waypoints. Without waypoints the 'Linear Rate' of the JointSliderActuatorComponent is used.");
        this->waypointsCount->setDescription("Number of waypoints. 0 = the slider drives along its JointSliderActuatorComponent. Else it needs no joint and drives from its start position "
                                             "through the waypoints (e.g. game objects with a NodeComponent), sideways, up or down, and back the same way. "
                                             "Its origin goes through the waypoints (for a ProceduralBlock the lower left corner). Its PhysicsActiveComponent needs Gravity 0 0 0 and a big mass.");
        // When the waypoints count is changed, the properties must be refreshed, so that the fields for the waypoints come
        this->waypointsCount->addUserData(GameObject::AttrActionNeedRefresh());
    }

    RideSliderComponent::~RideSliderComponent(void)
    {
        removeConnectedSlider(this);
    }

    const Ogre::String& RideSliderComponent::getName() const
    {
        return this->name;
    }

    void RideSliderComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<RideSliderComponent>(RideSliderComponent::getStaticClassId(), RideSliderComponent::getStaticClassName());
    }

    void RideSliderComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool RideSliderComponent::init(rapidxml::xml_node<>*& propertyElement)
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
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ReturnDelay")
        {
            this->returnDelay->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "ReturnRate")
        {
            this->returnRate->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Group")
        {
            this->group->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional: scenes saved before Ping Pong existed have no such property, then it stays false.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "PingPong")
        {
            this->pingPong->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        // Optional: scenes saved before Start Running existed have no such property, then it stays false.
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "StartRunning")
        {
            this->startRunning->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Speed")
        {
            this->speed->setValue(XMLConverter::getAttribReal(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "WaypointsCount")
        {
            this->setWaypointsCount(XMLConverter::getAttribUnsignedInt(propertyElement, "data", 0));
            propertyElement = propertyElement->next_sibling("property");
        }
        for (size_t i = 0; i < this->waypoints.size(); i++)
        {
            if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Waypoint" + Ogre::StringConverter::toString(i))
            {
                this->waypoints[i]->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
                propertyElement = propertyElement->next_sibling("property");
            }
        }

        return true;
    }

    GameObjectCompPtr RideSliderComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        RideSliderComponentPtr clonedCompPtr(boost::make_shared<RideSliderComponent>());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setPlayerId(this->playerId->getULong());
        clonedCompPtr->setReturnDelay(this->returnDelay->getReal());
        clonedCompPtr->setReturnRate(this->returnRate->getReal());
        clonedCompPtr->setGroup(this->group->getString());
        clonedCompPtr->setPingPong(this->pingPong->getBool());
        clonedCompPtr->setStartRunning(this->startRunning->getBool());
        clonedCompPtr->setSpeed(this->speed->getReal());
        clonedCompPtr->setWaypointsCount(this->waypointsCount->getUInt());
        for (unsigned int i = 0; i < static_cast<unsigned int>(this->waypoints.size()); i++)
        {
            clonedCompPtr->setWaypointId(i, this->waypoints[i]->getULong());
        }

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool RideSliderComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[RideSliderComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool RideSliderComponent::connect(void)
    {
        this->rideState = RideState::HOME;
        this->armed = true;
        // Start Running: the Ping Pong runs at once, the first start comes after 'Return Delay' at home (see update, HOME)
        this->pingPongRunning = true == this->pingPong->getBool() && true == this->startRunning->getBool();
        this->offTimer = 0.0f;

        // The scene is loaded with the slider at home, so this is the actuator position 0
        this->homePosition = this->gameObjectPtr->getPosition();

        std::vector<RideSliderComponent*>& connectedSliders = getConnectedSliders();
        if (connectedSliders.end() == std::find(connectedSliders.begin(), connectedSliders.end(), this))
        {
            connectedSliders.push_back(this);
        }

        if (true == this->isUsingWaypoints())
        {
            this->buildPath();
            return true;
        }

        JointSliderActuatorComponent* sliderJoint = this->getSliderJoint();
        if (nullptr == sliderJoint)
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RideSliderComponent] No JointSliderActuatorComponent at game object: " + this->gameObjectPtr->getName());
            return true;
        }

        this->pinDirection = this->gameObjectPtr->getOrientation() * sliderJoint->getPin();
        if (this->pinDirection.squaredLength() > 0.0001f)
        {
            this->pinDirection.normalise();
        }
        else
        {
            this->pinDirection = Ogre::Vector3::UNIT_X;
        }

        this->farEnd = this->getFarEnd(sliderJoint);
        this->outboundRate = Ogre::Math::Abs(sliderJoint->getLinearRate());
        return true;
    }

    bool RideSliderComponent::disconnect(void)
    {
        removeConnectedSlider(this);

        // The joint is created again on the next connect, but the attributes of the joint must be left as they were in the scene
        if (true == this->isUsingWaypoints())
        {
            // The physics component sets the body back to its start, the steering must not go on
            PhysicsActiveComponent* physics = this->getPhysics();
            if (nullptr != physics)
            {
                physics->clearLatchedValues();
            }
        }

        JointSliderActuatorComponent* sliderJoint = this->getSliderJoint();
        if (false == this->isUsingWaypoints() && nullptr != sliderJoint && RideState::HOME != this->rideState)
        {
            sliderJoint->setLinearRate(this->outboundRate);
            sliderJoint->setTargetPosition(0.0f);
        }

        this->rideState = RideState::HOME;
        this->armed = true;
        this->pingPongRunning = false;
        this->offTimer = 0.0f;
        return true;
    }

    bool RideSliderComponent::onCloned(void)
    {
        // The player is usually not cloned with the slider, so its id stays. Waypoints cloned with it are taken over.
        for (size_t i = 0; i < this->waypoints.size(); i++)
        {
            GameObjectPtr waypointGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getClonedGameObjectFromPriorId(this->waypoints[i]->getULong());
            if (nullptr != waypointGameObjectPtr)
            {
                this->waypoints[i]->setValue(waypointGameObjectPtr->getId());
            }
        }
        return true;
    }

    void RideSliderComponent::onRemoveComponent(void)
    {
        removeConnectedSlider(this);
        GameObjectComponent::onRemoveComponent();
    }

    GameObject* RideSliderComponent::getPlayer(void) const
    {
        if (0 == this->playerId->getULong())
        {
            return nullptr;
        }
        // Looked up every frame by id and never kept: the player may be deleted at any time.
        GameObjectPtr playerGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->playerId->getULong());
        return playerGameObjectPtr.get();
    }

    JointSliderActuatorComponent* RideSliderComponent::getSliderJoint(void) const
    {
        auto sliderJointCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<JointSliderActuatorComponent>());
        return (nullptr != sliderJointCompPtr) ? sliderJointCompPtr.get() : nullptr;
    }

    bool RideSliderComponent::isPartOfSlider(GameObject* gameObject) const
    {
        if (nullptr == gameObject)
        {
            return false;
        }
        if (gameObject->getId() == this->gameObjectPtr->getId())
        {
            return true;
        }

        // A part of a compound slider: the ray may report the part instead of the root
        auto compoundCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsCompoundConnectionComponent>());
        return nullptr != compoundCompPtr && compoundCompPtr->getRootId() == this->gameObjectPtr->getId();
    }

    bool RideSliderComponent::isPlayerOn(void) const
    {
        GameObject* player = this->getPlayer();
        if (nullptr == player)
        {
            return false;
        }

        auto playerControllerCompPtr = NOWA::makeStrongPtr(player->getComponent<PlayerControllerJumpNRunComponent>());
        if (nullptr == playerControllerCompPtr)
        {
            return false;
        }

        if (false == this->isPartOfSlider(playerControllerCompPtr->getHitGameObjectBelow()))
        {
            return false;
        }

        const Ogre::Real heightAboveGround = playerControllerCompPtr->getHeight() - player->getBottomOffset().y;
        return heightAboveGround <= TOUCH_HEIGHT;
    }

    bool RideSliderComponent::mayStart(void) const
    {
        const Ogre::String& ownGroup = this->group->getString();
        if (true == ownGroup.empty())
        {
            return true;
        }

        for (RideSliderComponent* other : getConnectedSliders())
        {
            if (other == this || other->group->getString() != ownGroup)
            {
                continue;
            }
            if (true == other->isBlockingGroup())
            {
                return false;
            }
        }
        return true;
    }

    Ogre::Real RideSliderComponent::getActuatorPosition(void) const
    {
        return (this->gameObjectPtr->getPosition() - this->homePosition).dotProduct(this->pinDirection);
    }

    Ogre::Real RideSliderComponent::getFarEnd(JointSliderActuatorComponent* sliderJoint) const
    {
        const Ogre::Real minStop = sliderJoint->getMinStopDistance();
        const Ogre::Real maxStop = sliderJoint->getMaxStopDistance();
        return (Ogre::Math::Abs(maxStop) >= Ogre::Math::Abs(minStop)) ? maxStop : minStop;
    }

    void RideSliderComponent::startOutbound(JointSliderActuatorComponent* sliderJoint)
    {
        // Read again, the stop distances may have been changed in the editor or via lua since connect
        this->farEnd = this->getFarEnd(sliderJoint);
        this->rideState = RideState::OUTBOUND;
        this->armed = false;
        this->offTimer = 0.0f;
        // Ping Pong: from now on it drives back and forth on its own
        if (true == this->pingPong->getBool())
        {
            this->pingPongRunning = true;
        }
        sliderJoint->setLinearRate(this->outboundRate);
        sliderJoint->setTargetPosition(this->farEnd);
    }

    void RideSliderComponent::startReturn(JointSliderActuatorComponent* sliderJoint)
    {
        this->rideState = RideState::RETURN;
        // Counts the standing still on the way back from now on
        this->offTimer = 0.0f;
        sliderJoint->setLinearRate(this->returnRate->getReal());
        sliderJoint->setTargetPosition(0.0f);
    }

    PhysicsActiveComponent* RideSliderComponent::getPhysics(void) const
    {
        auto physicsCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveComponent>());
        return (nullptr != physicsCompPtr) ? physicsCompPtr.get() : nullptr;
    }

    bool RideSliderComponent::isUsingWaypoints(void) const
    {
        return this->waypointsCount->getUInt() > 0;
    }

    void RideSliderComponent::buildPath(void)
    {
        // Read once at connect: the waypoints are placed in the editor and do not move during the simulation
        this->pathPoints.clear();
        this->pathPoints.push_back(this->homePosition);

        for (size_t i = 0; i < this->waypoints.size(); i++)
        {
            GameObjectPtr waypointGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->waypoints[i]->getULong());
            if (nullptr == waypointGameObjectPtr)
            {
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[RideSliderComponent] Waypoint " + Ogre::StringConverter::toString(i) + " of game object: " + this->gameObjectPtr->getName() + " does not exist, it is skipped.");
                continue;
            }
            this->pathPoints.push_back(waypointGameObjectPtr->getPosition());
        }

        this->pathIndex = 0;
        this->pathStep = 1;
    }

    bool RideSliderComponent::drivePath(PhysicsActiveComponent* physics, Ogre::Real dt, Ogre::Real speed)
    {
        const int lastIndex = (this->pathStep > 0) ? static_cast<int>(this->pathPoints.size()) - 1 : 0;
        const Ogre::Vector3 position = physics->getPosition();

        Ogre::Vector3 delta = this->pathPoints[this->pathIndex] - position;
        Ogre::Real distance = delta.length();

        // A point on the way is passed at full speed, the next one is taken as soon as the slider would reach it in this frame
        if (this->pathIndex != lastIndex && distance <= std::max(speed * dt, ARRIVE_TOLERANCE))
        {
            this->pathIndex += this->pathStep;
            delta = this->pathPoints[this->pathIndex] - position;
            distance = delta.length();
        }

        if (this->pathIndex == lastIndex && distance <= ARRIVE_TOLERANCE)
        {
            this->holdAt(physics, this->pathPoints[this->pathIndex]);
            return true;
        }

        Ogre::Real currentSpeed = speed;
        // At the last point it slows down, so that it does not shoot over it
        if (this->pathIndex == lastIndex && dt > 0.0f)
        {
            currentSpeed = std::min(speed, distance / dt);
        }

        Ogre::Vector3 velocity = Ogre::Vector3::ZERO;
        if (distance > 0.0001f)
        {
            velocity = delta / distance * currentSpeed;
        }

        // Steered by velocity (latched for every physics substep), never by setting the position
        physics->applyRequiredForceForVelocity(velocity);
        // The player landing on an edge must not turn it
        physics->applyOmegaForce(Ogre::Vector3::ZERO);
        return false;
    }

    void RideSliderComponent::holdAt(PhysicsActiveComponent* physics, const Ogre::Vector3& position)
    {
        Ogre::Vector3 velocity = (position - physics->getPosition()) * HOLD_GAIN;
        const Ogre::Real maximumSpeed = std::max(1.0f, this->speed->getReal());
        if (velocity.squaredLength() > maximumSpeed * maximumSpeed)
        {
            velocity = velocity.normalisedCopy() * maximumSpeed;
        }
        physics->applyRequiredForceForVelocity(velocity);
        physics->applyOmegaForce(Ogre::Vector3::ZERO);
    }

    void RideSliderComponent::keepPlayerCarried(void)
    {
        // Second way to keep the player carried, independent of the contact callback of the material pair: the slider knows from its own rays
        // (isPlayerOn) that he stands on it. The carry of the physics component runs out after a few substeps, if the contact callback does not
        // refresh it (e.g. when the physics or the render thread hangs for a moment), and the velocity latch of the player then pulls him back to
        // zero, while the slider drives on. Same rule as CarrierContactCallback: only the part across the gravity axis.
        GameObject* player = this->getPlayer();
        PhysicsActiveComponent* sliderPhysics = this->getPhysics();
        if (nullptr == player || nullptr == sliderPhysics)
        {
            return;
        }

        auto playerPhysicsCompPtr = NOWA::makeStrongPtr(player->getComponent<PhysicsActiveComponent>());
        if (nullptr == playerPhysicsCompPtr || false == playerPhysicsCompPtr->hasActiveVelocityLatch())
        {
            return;
        }

        Ogre::Vector3 carrierVelocity = sliderPhysics->getVelocity();
        if (true == carrierVelocity.isNaN())
        {
            return;
        }
        carrierVelocity.y = 0.0f;
        if (carrierVelocity.squaredLength() < 0.01f)
        {
            return;
        }

        playerPhysicsCompPtr->setCarrierVelocity(carrierVelocity);
    }

    void RideSliderComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->activated->getBool())
        {
            return;
        }

        if (true == this->isUsingWaypoints())
        {
            this->updateWaypoints(dt);
            return;
        }

        JointSliderActuatorComponent* sliderJoint = this->getSliderJoint();
        if (nullptr == sliderJoint)
        {
            return;
        }

        const bool playerOn = this->isPlayerOn();
        if (true == playerOn && (RideState::OUTBOUND == this->rideState || RideState::RETURN == this->rideState))
        {
            this->keepPlayerCarried();
        }

        switch (this->rideState)
        {
        case RideState::HOME:
        {
            // Ping Pong: once started, it leaves home again after 'Return Delay', with or without the player
            if (true == this->pingPongRunning)
            {
                this->offTimer += dt;
                if (this->offTimer >= this->returnDelay->getReal() && true == this->mayStart())
                {
                    this->startOutbound(sliderJoint);
                }
                break;
            }
            if (false == playerOn)
            {
                this->armed = true;
            }
            else if (true == this->armed && true == this->mayStart())
            {
                this->startOutbound(sliderJoint);
            }
            break;
        }
        case RideState::OUTBOUND:
        {
            const bool arrived = Ogre::Math::Abs(this->getActuatorPosition() - this->farEnd) <= ARRIVE_TOLERANCE;
            if (true == arrived || true == this->isStalled(dt))
            {
                if (false == arrived)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL, "[RideSliderComponent] " + this->gameObjectPtr->getName() + " stopped at " + Ogre::StringConverter::toString(this->getActuatorPosition()) + " instead of " +
                                                                                          Ogre::StringConverter::toString(this->farEnd) + ", counts as arrived at the far end");
                }
                this->rideState = RideState::AWAY;
                this->offTimer = 0.0f;
            }
            break;
        }
        case RideState::AWAY:
        {
            // Ping Pong: it does not wait for the player to leave, only the pause at the far end
            if (true == playerOn && false == this->pingPongRunning)
            {
                this->offTimer = 0.0f;
            }
            else
            {
                this->offTimer += dt;
                if (this->offTimer >= this->returnDelay->getReal())
                {
                    this->startReturn(sliderJoint);
                }
            }
            break;
        }
        case RideState::RETURN:
        {
            const bool arrived = Ogre::Math::Abs(this->getActuatorPosition()) <= ARRIVE_TOLERANCE;
            if (true == arrived || true == this->isStalled(dt))
            {
                if (false == arrived)
                {
                    Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_NORMAL,
                        "[RideSliderComponent] " + this->gameObjectPtr->getName() + " stopped at " + Ogre::StringConverter::toString(this->getActuatorPosition()) + " on the way back, counts as home");
                }
                this->rideState = RideState::HOME;
                // The player jumped on it during the way back: he must step off once, before it starts again
                this->armed = false == playerOn;
                // Ping Pong: the pause at home starts now
                this->offTimer = 0.0f;
                sliderJoint->setLinearRate(this->outboundRate);
            }
            break;
        }
        }
    }

    bool RideSliderComponent::isStalled(Ogre::Real dt)
    {
        // Joint mode, OUTBOUND and RETURN: offTimer counts how long the slider has stood still along its pin
        PhysicsActiveComponent* physics = this->getPhysics();
        if (nullptr == physics)
        {
            return false;
        }
        const Ogre::Vector3 velocity = physics->getVelocity();
        if (true == velocity.isNaN() || Ogre::Math::Abs(velocity.dotProduct(this->pinDirection)) > STALL_SPEED)
        {
            this->offTimer = 0.0f;
            return false;
        }
        this->offTimer += dt;
        return this->offTimer >= STALL_TIME;
    }

    void RideSliderComponent::updateWaypoints(Ogre::Real dt)
    {
        PhysicsActiveComponent* physics = this->getPhysics();
        if (nullptr == physics || this->pathPoints.size() < 2)
        {
            return;
        }

        const bool playerOn = this->isPlayerOn();

        switch (this->rideState)
        {
        case RideState::HOME:
        {
            this->holdAt(physics, this->pathPoints.front());
            // Ping Pong: once started, it leaves home again after 'Return Delay', with or without the player
            bool startNow = false;
            if (true == this->pingPongRunning)
            {
                this->offTimer += dt;
                startNow = this->offTimer >= this->returnDelay->getReal() && true == this->mayStart();
            }
            else if (false == playerOn)
            {
                this->armed = true;
            }
            else if (true == this->armed && true == this->mayStart())
            {
                startNow = true;
            }
            if (true == startNow)
            {
                if (true == this->pingPong->getBool())
                {
                    this->pingPongRunning = true;
                }
                this->rideState = RideState::OUTBOUND;
                this->armed = false;
                this->offTimer = 0.0f;
                this->pathIndex = 1;
                this->pathStep = 1;
            }
            break;
        }
        case RideState::OUTBOUND:
        {
            if (true == this->drivePath(physics, dt, this->speed->getReal()))
            {
                this->rideState = RideState::AWAY;
                this->offTimer = 0.0f;
            }
            break;
        }
        case RideState::AWAY:
        {
            this->holdAt(physics, this->pathPoints.back());
            // Ping Pong: it does not wait for the player to leave, only the pause at the far end
            if (true == playerOn && false == this->pingPongRunning)
            {
                this->offTimer = 0.0f;
            }
            else
            {
                this->offTimer += dt;
                if (this->offTimer >= this->returnDelay->getReal())
                {
                    this->rideState = RideState::RETURN;
                    this->pathIndex = static_cast<int>(this->pathPoints.size()) - 2;
                    this->pathStep = -1;
                }
            }
            break;
        }
        case RideState::RETURN:
        {
            if (true == this->drivePath(physics, dt, this->returnRate->getReal()))
            {
                this->rideState = RideState::HOME;
                // The player jumped on it during the way back: he must step off once, before it starts again
                this->armed = false == playerOn;
                // Ping Pong: the pause at home starts now
                this->offTimer = 0.0f;
            }
            break;
        }
        }
    }

    void RideSliderComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (RideSliderComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (RideSliderComponent::AttrPlayerId() == attribute->getName())
        {
            this->setPlayerId(attribute->getULong());
        }
        else if (RideSliderComponent::AttrReturnDelay() == attribute->getName())
        {
            this->setReturnDelay(attribute->getReal());
        }
        else if (RideSliderComponent::AttrReturnRate() == attribute->getName())
        {
            this->setReturnRate(attribute->getReal());
        }
        else if (RideSliderComponent::AttrGroup() == attribute->getName())
        {
            this->setGroup(attribute->getString());
        }
        else if (RideSliderComponent::AttrPingPong() == attribute->getName())
        {
            this->setPingPong(attribute->getBool());
        }
        else if (RideSliderComponent::AttrStartRunning() == attribute->getName())
        {
            this->setStartRunning(attribute->getBool());
        }
        else if (RideSliderComponent::AttrSpeed() == attribute->getName())
        {
            this->setSpeed(attribute->getReal());
        }
        else if (RideSliderComponent::AttrWaypointsCount() == attribute->getName())
        {
            this->setWaypointsCount(attribute->getUInt());
        }
        else
        {
            for (unsigned int i = 0; i < static_cast<unsigned int>(this->waypoints.size()); i++)
            {
                if (RideSliderComponent::AttrWaypoint() + Ogre::StringConverter::toString(i) == attribute->getName())
                {
                    this->setWaypointId(i, attribute->getULong());
                }
            }
        }
    }

    void RideSliderComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReturnDelay"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->returnDelay->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "ReturnRate"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->returnRate->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Group"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->group->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "PingPong"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->pingPong->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "12"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "StartRunning"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->startRunning->getBool())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "Speed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->speed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "WaypointsCount"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waypointsCount->getUInt())));
        propertiesXML->append_node(propertyXML);

        for (size_t i = 0; i < this->waypoints.size(); i++)
        {
            propertyXML = doc.allocate_node(node_element, "property");
            propertyXML->append_attribute(doc.allocate_attribute("type", "2"));
            propertyXML->append_attribute(doc.allocate_attribute("name", XMLConverter::ConvertString(doc, "Waypoint" + Ogre::StringConverter::toString(i))));
            propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->waypoints[i]->getULong())));
            propertiesXML->append_node(propertyXML);
        }
    }

    Ogre::String RideSliderComponent::getClassName(void) const
    {
        return "RideSliderComponent";
    }

    Ogre::String RideSliderComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void RideSliderComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool RideSliderComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void RideSliderComponent::setPlayerId(unsigned long playerId)
    {
        this->playerId->setValue(playerId);
    }

    unsigned long RideSliderComponent::getPlayerId(void) const
    {
        return this->playerId->getULong();
    }

    void RideSliderComponent::setReturnDelay(Ogre::Real returnDelay)
    {
        if (returnDelay < 0.0f)
        {
            returnDelay = 0.0f;
        }
        this->returnDelay->setValue(returnDelay);
    }

    Ogre::Real RideSliderComponent::getReturnDelay(void) const
    {
        return this->returnDelay->getReal();
    }

    void RideSliderComponent::setReturnRate(Ogre::Real returnRate)
    {
        returnRate = Ogre::Math::Abs(returnRate);
        if (returnRate < 0.1f)
        {
            returnRate = 0.1f;
        }
        this->returnRate->setValue(returnRate);
    }

    Ogre::Real RideSliderComponent::getReturnRate(void) const
    {
        return this->returnRate->getReal();
    }

    void RideSliderComponent::setGroup(const Ogre::String& group)
    {
        this->group->setValue(group);
    }

    Ogre::String RideSliderComponent::getGroup(void) const
    {
        return this->group->getString();
    }

    void RideSliderComponent::setPingPong(bool pingPong)
    {
        this->pingPong->setValue(pingPong);
        // Switched off: it goes on as a normal ride slider from where it is
        if (false == pingPong)
        {
            this->pingPongRunning = false;
        }
    }

    bool RideSliderComponent::getPingPong(void) const
    {
        return this->pingPong->getBool();
    }

    void RideSliderComponent::setStartRunning(bool startRunning)
    {
        this->startRunning->setValue(startRunning);
    }

    bool RideSliderComponent::getStartRunning(void) const
    {
        return this->startRunning->getBool();
    }

    void RideSliderComponent::setSpeed(Ogre::Real speed)
    {
        speed = Ogre::Math::Abs(speed);
        if (speed < 0.1f)
        {
            speed = 0.1f;
        }
        this->speed->setValue(speed);
    }

    Ogre::Real RideSliderComponent::getSpeed(void) const
    {
        return this->speed->getReal();
    }

    void RideSliderComponent::setWaypointsCount(unsigned int waypointsCount)
    {
        this->waypointsCount->setValue(waypointsCount);

        const size_t oldSize = this->waypoints.size();
        if (waypointsCount > oldSize)
        {
            this->waypoints.resize(waypointsCount);
            for (size_t i = oldSize; i < this->waypoints.size(); i++)
            {
                this->waypoints[i] = new Variant(RideSliderComponent::AttrWaypoint() + Ogre::StringConverter::toString(i), static_cast<unsigned long>(0), this->attributes, true);
                this->waypoints[i]->addUserData(GameObject::AttrActionSeparator());
            }
        }
        else if (waypointsCount < oldSize)
        {
            this->eraseVariants(this->waypoints, waypointsCount);
        }
    }

    unsigned int RideSliderComponent::getWaypointsCount(void) const
    {
        return this->waypointsCount->getUInt();
    }

    void RideSliderComponent::setWaypointId(unsigned int index, unsigned long id)
    {
        if (index >= this->waypoints.size())
        {
            return;
        }
        this->waypoints[index]->setValue(id);
    }

    unsigned long RideSliderComponent::getWaypointId(unsigned int index) const
    {
        if (index >= this->waypoints.size())
        {
            return 0;
        }
        return this->waypoints[index]->getULong();
    }

    bool RideSliderComponent::isHome(void) const
    {
        return RideState::HOME == this->rideState;
    }

    bool RideSliderComponent::isCarrying(void) const
    {
        return RideState::OUTBOUND == this->rideState;
    }

    bool RideSliderComponent::isBlockingGroup(void) const
    {
        // Ping Pong: on its way back it may still meet the others, so it blocks everywhere but at home
        if (true == this->pingPongRunning)
        {
            return RideState::HOME != this->rideState;
        }
        return RideState::OUTBOUND == this->rideState || RideState::AWAY == this->rideState;
    }

    // Lua registration part

    RideSliderComponent* getRideSliderComponent(GameObject* gameObject)
    {
        return makeStrongPtr<RideSliderComponent>(gameObject->getComponent<RideSliderComponent>()).get();
    }

    RideSliderComponent* getRideSliderComponentFromName(GameObject* gameObject, const Ogre::String& name)
    {
        return makeStrongPtr<RideSliderComponent>(gameObject->getComponentFromName<RideSliderComponent>(name)).get();
    }

    void RideSliderComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<RideSliderComponent, GameObjectComponent>("RideSliderComponent")
                .def("setActivated", &RideSliderComponent::setActivated)
                .def("isActivated", &RideSliderComponent::isActivated)
                .def("isHome", &RideSliderComponent::isHome)
                .def("isCarrying", &RideSliderComponent::isCarrying)];

        LuaScriptApi::getInstance()->addClassToCollection("RideSliderComponent", "class inherits GameObjectComponent", RideSliderComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("RideSliderComponent", "void setActivated(bool activated)", "Sets whether the slider reacts on the player.");
        LuaScriptApi::getInstance()->addClassToCollection("RideSliderComponent", "bool isActivated()", "Gets whether the slider reacts on the player.");
        LuaScriptApi::getInstance()->addClassToCollection("RideSliderComponent", "bool isHome()", "Gets whether the slider waits at its home position.");
        LuaScriptApi::getInstance()->addClassToCollection("RideSliderComponent", "bool isCarrying()", "Gets whether the slider drives the player to its far end at the moment.");

        gameObjectClass.def("getRideSliderComponent", (RideSliderComponent * (*)(GameObject*)) & getRideSliderComponent);
        gameObjectClass.def("getRideSliderComponentFromName", &getRideSliderComponentFromName);

        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RideSliderComponent getRideSliderComponent()", "Gets the component. This can be used if the game object has this component just once.");
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "RideSliderComponent getRideSliderComponentFromName(String name)", "Gets the component from name.");

        gameObjectControllerClass.def("castRideSliderComponent", &GameObjectController::cast<RideSliderComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "RideSliderComponent castRideSliderComponent(RideSliderComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool RideSliderComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // Either a JointSliderActuatorComponent or waypoints, both need the physics body
        auto physicsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsActiveComponent>());
        return nullptr != physicsCompPtr;
    }

}; // namespace end
