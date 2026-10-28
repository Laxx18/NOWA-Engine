#include "NOWAPrecompiled.h"
#include "SpringPlatformComponent.h"
#include "OgreNewt_BodyNotify.h"
#include "gameobject/GameObjectController.h"
#include "gameobject/GameObjectFactory.h"
#include "gameobject/PhysicsActiveComponent.h"
#include "gameobject/PhysicsActiveKinematicComponent.h"
#include "gameobject/SimpleSoundComponent.h"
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
        // The feet of a body may be this far above the top of the lid and it still stands on it
        const Ogre::Real RIDER_CONTACT_TOLERANCE = 0.08f;
        // Height above the lid in which bodies are watched, so their speed before a landing is known
        const Ogre::Real WATCH_HEIGHT = 3.0f;
        // A body that moves up this much faster than the lid leaves it (thrown or jumped off), it does not press any more
        const Ogre::Real LEAVING_SPEED = 2.0f;
        // Below this landing speed a body just stepped on, its weight alone presses the spring
        const Ogre::Real MIN_LANDING_SPEED = 1.0f;
        // Never let the upper lid touch the base: the kinematic lid would press it into the ground with infinite force
        const Ogre::Real LID_GAP_MARGIN = 0.02f;
        // A spring pushed at the upper lid slides at most this fast, see forwardSidePushes
        const Ogre::Real MAX_PUSH_SPEED = 2.5f;
        // Speed in m/s, from which on the lid going down counts as being pressed (a throw needs a press first)
        const Ogre::Real MIN_COMPRESS_SPEED = 0.3f;
        // Seconds without a second throw after a throw
        const Ogre::Real LAUNCH_COOLDOWN = 0.5f;
    }

    SpringPlatformComponent::SpringPlatformComponent() :
        GameObjectComponent(),
        name("SpringPlatformComponent"),
        lidPhysics(nullptr),
        restOffset(Ogre::Vector3::ZERO),
        restOrientation(Ogre::Quaternion::IDENTITY),
        usableCompression(0.0f),
        compression(0.0f),
        compressionVelocity(0.0f),
        hasRest(false),
        pressing(false),
        pressDepth(0.0f),
        launchCooldown(0.0f),
        activated(new Variant(SpringPlatformComponent::AttrActivated(), true, this->attributes)),
        baseId(new Variant(SpringPlatformComponent::AttrBaseId(), static_cast<unsigned long>(0), this->attributes, true)),
        springStrength(new Variant(SpringPlatformComponent::AttrSpringStrength(), Ogre::Real(8000.0f), this->attributes)),
        springDamping(new Variant(SpringPlatformComponent::AttrSpringDamping(), Ogre::Real(120.0f), this->attributes)),
        maxCompression(new Variant(SpringPlatformComponent::AttrMaxCompression(), Ogre::Real(0.3f), this->attributes)),
        riderCategories(new Variant(SpringPlatformComponent::AttrRiderCategories(), Ogre::String("Player+Enemy+Object"), this->attributes)),
        minLaunchSpeed(new Variant(SpringPlatformComponent::AttrMinLaunchSpeed(), Ogre::Real(15.0f), this->attributes)),
        launchSpeedPerMeter(new Variant(SpringPlatformComponent::AttrLaunchSpeedPerMeter(), Ogre::Real(20.0f), this->attributes)),
        maxLaunchSpeed(new Variant(SpringPlatformComponent::AttrMaxLaunchSpeed(), Ogre::Real(24.0f), this->attributes)),
        minDepth(new Variant(SpringPlatformComponent::AttrMinDepth(), Ogre::Real(0.05f), this->attributes))
    {
        this->baseId->setDescription("Id of the lower lid (the base). It needs an ordinary PhysicsActiveComponent, so it can be pushed and fall down like a crate. "
                                     "The upper lid (this game object) is kept above it at the distance it has in the editor.");
        this->springStrength->setDescription("Strength of the spring in N/m. The higher, the less it gives way under what stands on it. E.g. 8000.");
        this->springDamping->setDescription("Damping of the spring in Ns/m. The higher, the sooner it comes to rest. E.g. 120.");
        this->maxCompression->setDescription("How far in meters the upper lid can be pressed down. It is limited to the gap between both lids automatically, "
                                             "the lids must never touch.");
        this->riderCategories->setDescription("Categories, which press the spring down when standing on it, e.g. Player+Enemy+Object.");
        this->minLaunchSpeed->setDescription("Upward speed in m/s of a throw from the smallest press (Min Depth).");
        this->launchSpeedPerMeter->setDescription("How much faster in m/s the throw gets per meter the spring was pressed down.");
        this->maxLaunchSpeed->setDescription("Highest upward speed in m/s of a throw.");
        this->minDepth->setDescription("How far in meters the spring must be pressed down at least, so that it throws. A spring pressed less only gives way.");
    }

    SpringPlatformComponent::~SpringPlatformComponent(void)
    {
    }

    const Ogre::String& SpringPlatformComponent::getName() const
    {
        return this->name;
    }

    void SpringPlatformComponent::install(const Ogre::NameValuePairList* options)
    {
        GameObjectFactory::getInstance()->getComponentFactory()->registerPluginComponentClass<SpringPlatformComponent>(SpringPlatformComponent::getStaticClassId(), SpringPlatformComponent::getStaticClassName());
    }

    void SpringPlatformComponent::getAbiCookie(Ogre::AbiCookie& outAbiCookie)
    {
        outAbiCookie = Ogre::generateAbiCookie();
    }

    bool SpringPlatformComponent::init(rapidxml::xml_node<>*& propertyElement)
    {
        GameObjectComponent::init(propertyElement);

        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "Activated")
        {
            this->activated->setValue(XMLConverter::getAttribBool(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "BaseId")
        {
            this->baseId->setValue(XMLConverter::getAttribUnsignedLong(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SpringStrength")
        {
            this->springStrength->setValue(XMLConverter::getAttribReal(propertyElement, "data", 8000.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "SpringDamping")
        {
            this->springDamping->setValue(XMLConverter::getAttribReal(propertyElement, "data", 120.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxCompression")
        {
            this->maxCompression->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.3f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "RiderCategories")
        {
            this->riderCategories->setValue(XMLConverter::getAttrib(propertyElement, "data"));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinLaunchSpeed")
        {
            this->minLaunchSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 15.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "LaunchSpeedPerMeter")
        {
            this->launchSpeedPerMeter->setValue(XMLConverter::getAttribReal(propertyElement, "data", 20.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MaxLaunchSpeed")
        {
            this->maxLaunchSpeed->setValue(XMLConverter::getAttribReal(propertyElement, "data", 24.0f));
            propertyElement = propertyElement->next_sibling("property");
        }
        if (propertyElement && XMLConverter::getAttrib(propertyElement, "name") == "MinDepth")
        {
            this->minDepth->setValue(XMLConverter::getAttribReal(propertyElement, "data", 0.05f));
            propertyElement = propertyElement->next_sibling("property");
        }

        return true;
    }

    GameObjectCompPtr SpringPlatformComponent::clone(GameObjectPtr clonedGameObjectPtr)
    {
        SpringPlatformComponentPtr clonedCompPtr(boost::make_shared<SpringPlatformComponent>());

        clonedGameObjectPtr->addComponent(clonedCompPtr);
        clonedCompPtr->setOwner(clonedGameObjectPtr);

        clonedCompPtr->setActivated(this->activated->getBool());
        clonedCompPtr->setBaseId(this->baseId->getULong());
        clonedCompPtr->setSpringStrength(this->springStrength->getReal());
        clonedCompPtr->setSpringDamping(this->springDamping->getReal());
        clonedCompPtr->setMaxCompression(this->maxCompression->getReal());
        clonedCompPtr->setRiderCategories(this->riderCategories->getString());
        clonedCompPtr->setMinLaunchSpeed(this->minLaunchSpeed->getReal());
        clonedCompPtr->setLaunchSpeedPerMeter(this->launchSpeedPerMeter->getReal());
        clonedCompPtr->setMaxLaunchSpeed(this->maxLaunchSpeed->getReal());
        clonedCompPtr->setMinDepth(this->minDepth->getReal());

        GameObjectComponent::cloneBase(boost::static_pointer_cast<GameObjectComponent>(clonedCompPtr));
        return clonedCompPtr;
    }

    bool SpringPlatformComponent::postInit(void)
    {
        Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_TRIVIAL, "[SpringPlatformComponent] Init component for game object: " + this->gameObjectPtr->getName());
        return true;
    }

    bool SpringPlatformComponent::connect(void)
    {
        GameObjectComponent::connect();

        this->compression = 0.0f;
        this->compressionVelocity = 0.0f;
        this->hasRest = false;
        this->pressing = false;
        this->pressDepth = 0.0f;
        this->launchCooldown = 0.0f;
        this->previousRiders.clear();
        this->previousVerticalSpeeds.clear();

        auto lidPhysicsCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<PhysicsActiveKinematicComponent>());
        this->lidPhysics = (nullptr != lidPhysicsCompPtr) ? lidPhysicsCompPtr.get() : nullptr;

        PhysicsActiveComponent* basePhysics = this->getBasePhysics();
        if (nullptr == this->lidPhysics || nullptr == this->lidPhysics->getBody() || nullptr == basePhysics || nullptr == basePhysics->getBody())
        {
            Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL,
                "[SpringPlatformComponent] " + this->gameObjectPtr->getName() + ": needs a PhysicsActiveKinematicComponent on this game object and a base (Base Id) with a PhysicsActiveComponent.");
            return true;
        }

        // The rest pose is the one from the editor, kept in the space of the base: the spring stays upright on the base when it is pushed or falls.
        const Ogre::Quaternion baseOrientation = basePhysics->getOrientation();
        this->restOffset = baseOrientation.Inverse() * (this->lidPhysics->getPosition() - basePhysics->getPosition());
        this->restOrientation = baseOrientation.Inverse() * this->lidPhysics->getOrientation();

        // The lids must never touch, see LID_GAP_MARGIN.
        // Attention: measured with the mesh bounds, not with the newton AABBs. Newton pads every AABB by 1/16 m on each side, so the gap
        // between the two AABBs was 0.125 m smaller than the real one. With the lids close together nothing was left: Max Compression became 0,
        // the lid could not move at all and the spring did nothing.
        this->usableCompression = this->maxCompression->getReal();
        GameObjectPtr baseGameObjectPtr = basePhysics->getOwner();
        Ogre::MovableObject* lidMovable = this->gameObjectPtr->getMovableObject();
        Ogre::MovableObject* baseMovable = (nullptr != baseGameObjectPtr) ? baseGameObjectPtr->getMovableObject() : nullptr;
        if (nullptr != lidMovable && nullptr != baseMovable)
        {
            const Ogre::Aabb lidAabb = lidMovable->getLocalAabb();
            const Ogre::Aabb baseAabb = baseMovable->getLocalAabb();
            const Ogre::Vector3 lidScale = this->gameObjectPtr->getScale();
            const Ogre::Vector3 baseScale = baseGameObjectPtr->getScale();

            // Along the up axis of the base, both lids stand upright on it
            const Ogre::Real lidBottom = this->restOffset.y + (lidAabb.mCenter.y - lidAabb.mHalfSize.y) * lidScale.y;
            const Ogre::Real baseTop = (baseAabb.mCenter.y + baseAabb.mHalfSize.y) * baseScale.y;
            const Ogre::Real gap = lidBottom - baseTop - LID_GAP_MARGIN;

            if (gap < this->usableCompression)
            {
                this->usableCompression = std::max(0.0f, gap);
                Ogre::LogManager::getSingletonPtr()->logMessage(Ogre::LML_CRITICAL, "[SpringPlatformComponent] " + this->gameObjectPtr->getName() + ": Max Compression " + Ogre::StringConverter::toString(this->maxCompression->getReal()) +
                                                                                        " limited to the gap between the lids: " + Ogre::StringConverter::toString(this->usableCompression) +
                                                                                        ". For a deeper spring, place the upper lid higher above the base.");
            }
        }

        this->hasRest = true;
        return true;
    }

    bool SpringPlatformComponent::disconnect(void)
    {
        GameObjectComponent::disconnect();

        this->lidPhysics = nullptr;
        this->hasRest = false;
        this->compression = 0.0f;
        this->compressionVelocity = 0.0f;
        this->previousRiders.clear();
        this->previousVerticalSpeeds.clear();
        return true;
    }

    bool SpringPlatformComponent::onCloned(void)
    {
        // Search for the prior id of the cloned game object and set the new id, if not found set better 0, else the game objects may be corrupt!
        GameObjectPtr baseGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getClonedGameObjectFromPriorId(this->baseId->getULong());
        if (nullptr != baseGameObjectPtr)
        {
            this->setBaseId(baseGameObjectPtr->getId());
        }
        else
        {
            this->setBaseId(0);
        }
        return true;
    }

    void SpringPlatformComponent::onRemoveComponent(void)
    {
        GameObjectComponent::onRemoveComponent();
    }

    void SpringPlatformComponent::onOtherComponentRemoved(unsigned int index)
    {
        // The kinematic component may be gone, it is looked up again at the next connect
        this->lidPhysics = nullptr;
        this->hasRest = false;
    }

    void SpringPlatformComponent::onOtherComponentAdded(unsigned int index)
    {
    }

    PhysicsActiveComponent* SpringPlatformComponent::getBasePhysics(void) const
    {
        if (0 == this->baseId->getULong())
        {
            return nullptr;
        }
        GameObjectPtr baseGameObjectPtr = AppStateManager::getSingletonPtr()->getGameObjectController()->getGameObjectFromId(this->baseId->getULong());
        if (nullptr == baseGameObjectPtr)
        {
            return nullptr;
        }
        auto basePhysicsCompPtr = NOWA::makeStrongPtr(baseGameObjectPtr->getComponent<PhysicsActiveComponent>());
        return (nullptr != basePhysicsCompPtr) ? basePhysicsCompPtr.get() : nullptr;
    }

    void SpringPlatformComponent::placeLid(PhysicsActiveComponent* basePhysics)
    {
        const Ogre::Quaternion baseOrientation = basePhysics->getOrientation();
        const Ogre::Vector3 up = baseOrientation * Ogre::Vector3::UNIT_Y;

        // Attention: this only sets the matrix of the kinematic body, its velocity stays 0. So the contact behavior 'Spring' of a PhysicsMaterialComponent
        // never sees the lid move and never throws: the throw is done in update (launchRiders part).
        this->lidPhysics->setPositionOrientation(basePhysics->getPosition() + baseOrientation * this->restOffset - up * this->compression, baseOrientation * this->restOrientation);
    }

    void SpringPlatformComponent::forwardSidePushes(PhysicsActiveComponent* basePhysics, const Ogre::Vector3& up, Ogre::Real dt)
    {
        // Attention: the upper lid is kinematic, so for the solver it is infinitely heavy. Whoever walked into it from the side (player, crocodile)
        // was stopped dead and the spring could not be pushed any more. The force the lid had to take is handed to the base instead, the lid
        // follows the base anyway (placeLid).
        ndBodyKinematic* const lidNewtonBody = this->lidPhysics->getBody()->getNewtonBody();
        ndBodyKinematic* const baseNewtonBody = basePhysics->getBody()->getNewtonBody();
        if (nullptr == lidNewtonBody || nullptr == baseNewtonBody)
        {
            return;
        }

        const ndVector lidPosition(lidNewtonBody->GetMatrix().m_posit);
        Ogre::Vector3 pushForce = Ogre::Vector3::ZERO;

        ndBodyKinematic::ndContactMap& contacts = lidNewtonBody->GetContactMap();
        ndBodyKinematic::ndContactMap::Iterator it(contacts);
        for (it.Begin(); it; it++)
        {
            ndContact* const contact = *it;
            if (nullptr == contact || false == contact->IsActive())
            {
                continue;
            }
            ndBodyKinematic* const other = (contact->GetBody0() == lidNewtonBody) ? contact->GetBody1() : contact->GetBody0();
            // Only a body that can move pushes: no level geometry, not the base, no other kinematic body
            if (nullptr == other || other == baseNewtonBody || nullptr == other->GetAsBodyDynamic() || other->GetInvMass() <= 0.0f)
            {
                continue;
            }

            Ogre::Vector3 towardsLid(lidPosition.m_x - other->GetMatrix().m_posit.m_x, lidPosition.m_y - other->GetMatrix().m_posit.m_y, lidPosition.m_z - other->GetMatrix().m_posit.m_z);
            towardsLid -= up * towardsLid.dotProduct(up);

            ndContactPointList& points = contact->GetContactPoints();
            for (ndContactPointList::ndNode* node = points.GetFirst(); nullptr != node; node = node->GetNext())
            {
                const ndContactMaterial& point = node->GetInfo();
                Ogre::Vector3 normal(point.m_normal.m_x, point.m_normal.m_y, point.m_normal.m_z);
                // Standing on it presses the spring, that is update's business
                if (Ogre::Math::Abs(normal.dotProduct(up)) > 0.5f)
                {
                    continue;
                }
                normal -= up * normal.dotProduct(up);
                if (normal.squaredLength() < 0.0001f)
                {
                    continue;
                }
                normal.normalise();
                // The sign of a newton contact normal depends on the body order, the geometry decides: the push goes from the pusher to the lid
                if (normal.dotProduct(towardsLid) < 0.0f)
                {
                    normal = -normal;
                }
                pushForce += normal * point.m_normal_Force.m_force;
            }
        }

        if (pushForce.squaredLength() < 0.0001f)
        {
            return;
        }

        // The lid force of a self steering body (velocity latch) can be huge, it pushed against something it took for a wall. So the push changes the
        // velocity of the whole spring like a force would, but never faster than MAX_PUSH_SPEED.
        const Ogre::Real springMass = std::max(basePhysics->getMass() + this->lidPhysics->getMass(), 1.0f);
        const Ogre::Vector3 velocity = basePhysics->getVelocity();
        const Ogre::Vector3 verticalVelocity = up * velocity.dotProduct(up);
        Ogre::Vector3 horizontalVelocity = velocity - verticalVelocity + (pushForce / springMass) * dt;
        if (horizontalVelocity.squaredLength() > MAX_PUSH_SPEED * MAX_PUSH_SPEED)
        {
            horizontalVelocity = horizontalVelocity.normalisedCopy() * MAX_PUSH_SPEED;
        }
        basePhysics->setVelocity(horizontalVelocity + verticalVelocity);
    }

    void SpringPlatformComponent::update(Ogre::Real dt, bool notSimulating)
    {
        if (true == notSimulating || false == this->activated->getBool() || false == this->hasRest || nullptr == this->lidPhysics || dt <= 0.0f)
        {
            return;
        }

        PhysicsActiveComponent* basePhysics = this->getBasePhysics();
        OgreNewt::Body* lidBody = this->lidPhysics->getBody();
        if (nullptr == basePhysics || nullptr == basePhysics->getBody() || nullptr == lidBody)
        {
            return;
        }
        const OgreNewt::Body* baseBody = basePhysics->getBody();

        if (this->launchCooldown > 0.0f)
        {
            this->launchCooldown -= dt;
        }

        const Ogre::Vector3 up = basePhysics->getOrientation() * Ogre::Vector3::UNIT_Y;
        const Ogre::AxisAlignedBox lidBox = lidBody->getAABB();
        if (true == lidBox.isNull())
        {
            return;
        }
        const Ogre::Real lidTop = lidBox.getMaximum().y;
        const Ogre::Real lidCenterY = lidBox.getCenter().y;
        // Upward speed of the lid
        const Ogre::Real lidUpSpeed = -this->compressionVelocity;

        const unsigned int riderCategoryIds = AppStateManager::getSingletonPtr()->getGameObjectController()->generateCategoryId(this->riderCategories->getString());

        // Everything above the lid, see previousVerticalSpeeds
        ndBodiesInAabbNotify notify;
        const ndVector boxMin(lidBox.getMinimum().x, lidCenterY, lidBox.getMinimum().z, 0.0f);
        const ndVector boxMax(lidBox.getMaximum().x, lidTop + WATCH_HEIGHT, lidBox.getMaximum().z, 0.0f);
        OgreNewt::World* ogreNewt = AppStateManager::getSingletonPtr()->getOgreNewtModule()->getOgreNewt();
        ogreNewt->getNewtonWorld()->BodiesInAabb(notify, boxMin, boxMax);

        std::vector<Rider> riders;
        std::unordered_map<const OgreNewt::Body*, Ogre::Real> verticalSpeeds;

        const int count = notify.m_bodyArray.GetCount();
        for (int i = 0; i < count; ++i)
        {
            const ndBody* newtonBody = notify.m_bodyArray[i];
            if (nullptr == newtonBody)
            {
                continue;
            }
            auto& notifyPtr = const_cast<ndBody*>(newtonBody)->GetNotifyCallback();
            if (!notifyPtr)
            {
                continue;
            }
            OgreNewt::BodyNotify* bodyNotify = dynamic_cast<OgreNewt::BodyNotify*>(*notifyPtr);
            if (nullptr == bodyNotify)
            {
                continue;
            }
            OgreNewt::Body* body = bodyNotify->GetOgreNewtBody();
            if (nullptr == body || body == lidBody || body == baseBody)
            {
                continue;
            }

            const unsigned int type = body->getType();
            if (type != (type & riderCategoryIds))
            {
                continue;
            }

            // Only bodies of game objects, which can be moved: no level geometry, no other kinematic body (e.g. a weapon)
            PhysicsActiveComponent* physics = dynamic_cast<PhysicsActiveComponent*>(OgreNewt::any_cast<PhysicsComponent*>(body->getUserData()));
            if (nullptr == physics || nullptr != dynamic_cast<PhysicsActiveKinematicComponent*>(physics))
            {
                continue;
            }

            const Ogre::Real verticalSpeed = body->getVelocity().dotProduct(up);
            verticalSpeeds[body] = verticalSpeed;

            // Standing on it: the feet at the top of the lid, the body above the lid, and not on the way up and away
            const Ogre::AxisAlignedBox bodyBox = body->getAABB();
            if (true == bodyBox.isNull() || bodyBox.getMinimum().y > lidTop + RIDER_CONTACT_TOLERANCE || bodyBox.getCenter().y < lidCenterY)
            {
                continue;
            }
            if (verticalSpeed > lidUpSpeed + LEAVING_SPEED)
            {
                continue;
            }

            Rider rider;
            rider.body = body;
            rider.physics = physics;
            rider.mass = body->getMass();
            rider.gravity = body->getGravity().length();
            rider.landed = (this->previousRiders.end() == this->previousRiders.find(body));
            riders.push_back(rider);
        }

        // Landing: the kinematic lid stopped the body in the physics step of the impact, the speed it came with is the one from the frame before.
        // Body and lid then move down together (inelastic impact), the heavier and faster the body, the faster the lid goes down.
        const Ogre::Real lidMass = std::max(this->lidPhysics->getMass(), 0.1f);
        Ogre::Real movedMass = lidMass;
        for (const Rider& rider : riders)
        {
            if (true == rider.landed)
            {
                const auto foundSpeed = this->previousVerticalSpeeds.find(rider.body);
                const Ogre::Real speedBeforeImpact = (this->previousVerticalSpeeds.end() != foundSpeed) ? foundSpeed->second : rider.body->getVelocity().dotProduct(up);
                const Ogre::Real landingSpeed = -speedBeforeImpact;
                if (landingSpeed > MIN_LANDING_SPEED)
                {
                    this->compressionVelocity = (movedMass * this->compressionVelocity + rider.mass * landingSpeed) / (movedMass + rider.mass);
                }
            }
            movedMass += rider.mass;
        }

        // Spring: the weight of the riders presses down, the spring and the damping push up.
        Ogre::Real load = 0.0f;
        for (const Rider& rider : riders)
        {
            load += rider.mass * rider.gravity;
        }
        const Ogre::Real force = load - this->springStrength->getReal() * this->compression - this->springDamping->getReal() * this->compressionVelocity;
        this->compressionVelocity += (force / movedMass) * dt;
        this->compression += this->compressionVelocity * dt;

        // Pressed down completely: the lid stops dead. It is kinematic, so this is a real stop for what stands on it, and the base does not feel it.
        if (this->compression >= this->usableCompression)
        {
            this->compression = this->usableCompression;
            if (this->compressionVelocity > 0.0f)
            {
                this->compressionVelocity = 0.0f;
            }
        }
        // Back at the top: whatever still flies up keeps its speed, the lid stays.
        else if (this->compression <= 0.0f)
        {
            this->compression = 0.0f;
            if (this->compressionVelocity < 0.0f)
            {
                this->compressionVelocity = 0.0f;
            }
        }

        // The throw: the lid was pressed (faster than MIN_COMPRESS_SPEED) and turns back up now - or stopped dead at the bottom. The deeper it was pressed,
        // the higher it throws. Like the former contact behavior 'Spring', a body that only walks onto the spring is thrown too, as soon as it presses it enough.
        bool launch = false;
        Ogre::Real launchSpeed = 0.0f;
        if (this->compressionVelocity > MIN_COMPRESS_SPEED)
        {
            this->pressing = true;
        }
        if (true == this->pressing)
        {
            this->pressDepth = std::max(this->pressDepth, this->compression);

            if (this->compressionVelocity <= 0.0f)
            {
                this->pressing = false;
                const Ogre::Real depth = this->pressDepth;
                this->pressDepth = 0.0f;

                if (depth >= this->minDepth->getReal() && this->launchCooldown <= 0.0f && false == riders.empty())
                {
                    launch = true;
                    launchSpeed = std::min(this->minLaunchSpeed->getReal() + depth * this->launchSpeedPerMeter->getReal(), this->maxLaunchSpeed->getReal());
                    this->launchCooldown = LAUNCH_COOLDOWN;
                }
            }
        }

        for (const Rider& rider : riders)
        {
            // A self steering body (player, enemy) would hold its vertical speed against the lid, see PhysicsActiveComponent::setVerticalLatchFree
            rider.physics->setVerticalLatchFree();

            if (true == launch)
            {
                // The horizontal velocity stays, only the vertical part is replaced. The command is applied in the next force callback of the body.
                const Ogre::Vector3 velocity = rider.body->getVelocity();
                const Ogre::Vector3 launchVelocity = velocity - up * velocity.dotProduct(up) + up * launchSpeed;
                rider.physics->applyRequiredForceForJumpVelocity(launchVelocity);
                // A body steered by a velocity latch (player, enemy hunt AI) gets the launch latched too, else the latched vertical speed from before
                // pulls it back down in the remaining substeps. Only for a body that has a latch: a crate would be held at that velocity for good.
                if (true == rider.physics->hasActiveVelocityLatch())
                {
                    rider.physics->applyRequiredForceForVelocity(launchVelocity);
                }
                continue;
            }

            // A landed body goes down with the lid instead of hanging in the air above it, until gravity has caught up.
            if (true == rider.landed && this->compressionVelocity > MIN_LANDING_SPEED)
            {
                const Ogre::Vector3 velocity = rider.body->getVelocity();
                rider.physics->applyRequiredForceForJumpVelocity(velocity - up * velocity.dotProduct(up) - up * this->compressionVelocity);
            }
        }

        if (true == launch)
        {
            this->playLaunchSound();
        }

        this->forwardSidePushes(basePhysics, up, dt);

        this->placeLid(basePhysics);

        this->previousRiders.clear();
        for (const Rider& rider : riders)
        {
            this->previousRiders.insert(rider.body);
        }
        this->previousVerticalSpeeds = std::move(verticalSpeeds);
    }

    void SpringPlatformComponent::playLaunchSound(void)
    {
        // update runs on the logic thread, like every setActivated of a component
        auto simpleSoundCompPtr = NOWA::makeStrongPtr(this->gameObjectPtr->getComponent<SimpleSoundComponent>());
        if (nullptr == simpleSoundCompPtr)
        {
            return;
        }
        // Off first, so every throw plays the sound from the start again: setActivated(true) alone does nothing while it is still playing.
        simpleSoundCompPtr->setActivated(false);
        simpleSoundCompPtr->setActivated(true);
    }

    void SpringPlatformComponent::actualizeValue(Variant* attribute)
    {
        GameObjectComponent::actualizeValue(attribute);

        if (SpringPlatformComponent::AttrActivated() == attribute->getName())
        {
            this->setActivated(attribute->getBool());
        }
        else if (SpringPlatformComponent::AttrBaseId() == attribute->getName())
        {
            this->setBaseId(attribute->getULong());
        }
        else if (SpringPlatformComponent::AttrSpringStrength() == attribute->getName())
        {
            this->setSpringStrength(attribute->getReal());
        }
        else if (SpringPlatformComponent::AttrSpringDamping() == attribute->getName())
        {
            this->setSpringDamping(attribute->getReal());
        }
        else if (SpringPlatformComponent::AttrMaxCompression() == attribute->getName())
        {
            this->setMaxCompression(attribute->getReal());
        }
        else if (SpringPlatformComponent::AttrRiderCategories() == attribute->getName())
        {
            this->setRiderCategories(attribute->getString());
        }
        else if (SpringPlatformComponent::AttrMinLaunchSpeed() == attribute->getName())
        {
            this->setMinLaunchSpeed(attribute->getReal());
        }
        else if (SpringPlatformComponent::AttrLaunchSpeedPerMeter() == attribute->getName())
        {
            this->setLaunchSpeedPerMeter(attribute->getReal());
        }
        else if (SpringPlatformComponent::AttrMaxLaunchSpeed() == attribute->getName())
        {
            this->setMaxLaunchSpeed(attribute->getReal());
        }
        else if (SpringPlatformComponent::AttrMinDepth() == attribute->getName())
        {
            this->setMinDepth(attribute->getReal());
        }
    }

    void SpringPlatformComponent::writeXML(xml_node<>* propertiesXML, xml_document<>& doc)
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
        propertyXML->append_attribute(doc.allocate_attribute("name", "BaseId"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->baseId->getULong())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SpringStrength"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->springStrength->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "SpringDamping"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->springDamping->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MaxCompression"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxCompression->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "7"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "RiderCategories"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->riderCategories->getString())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinLaunchSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minLaunchSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "LaunchSpeedPerMeter"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->launchSpeedPerMeter->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MaxLaunchSpeed"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->maxLaunchSpeed->getReal())));
        propertiesXML->append_node(propertyXML);

        propertyXML = doc.allocate_node(node_element, "property");
        propertyXML->append_attribute(doc.allocate_attribute("type", "6"));
        propertyXML->append_attribute(doc.allocate_attribute("name", "MinDepth"));
        propertyXML->append_attribute(doc.allocate_attribute("data", XMLConverter::ConvertString(doc, this->minDepth->getReal())));
        propertiesXML->append_node(propertyXML);
    }

    Ogre::String SpringPlatformComponent::getClassName(void) const
    {
        return "SpringPlatformComponent";
    }

    Ogre::String SpringPlatformComponent::getParentClassName(void) const
    {
        return "GameObjectComponent";
    }

    void SpringPlatformComponent::setActivated(bool activated)
    {
        this->activated->setValue(activated);
    }

    bool SpringPlatformComponent::isActivated(void) const
    {
        return this->activated->getBool();
    }

    void SpringPlatformComponent::setBaseId(unsigned long baseId)
    {
        this->baseId->setValue(baseId);
    }

    unsigned long SpringPlatformComponent::getBaseId(void) const
    {
        return this->baseId->getULong();
    }

    void SpringPlatformComponent::setSpringStrength(Ogre::Real springStrength)
    {
        if (springStrength < 1.0f)
        {
            springStrength = 1.0f;
        }
        this->springStrength->setValue(springStrength);
    }

    Ogre::Real SpringPlatformComponent::getSpringStrength(void) const
    {
        return this->springStrength->getReal();
    }

    void SpringPlatformComponent::setSpringDamping(Ogre::Real springDamping)
    {
        if (springDamping < 0.0f)
        {
            springDamping = 0.0f;
        }
        this->springDamping->setValue(springDamping);
    }

    Ogre::Real SpringPlatformComponent::getSpringDamping(void) const
    {
        return this->springDamping->getReal();
    }

    void SpringPlatformComponent::setMaxCompression(Ogre::Real maxCompression)
    {
        if (maxCompression < 0.0f)
        {
            maxCompression = 0.0f;
        }
        this->maxCompression->setValue(maxCompression);
    }

    Ogre::Real SpringPlatformComponent::getMaxCompression(void) const
    {
        return this->maxCompression->getReal();
    }

    void SpringPlatformComponent::setRiderCategories(const Ogre::String& riderCategories)
    {
        this->riderCategories->setValue(riderCategories);
    }

    Ogre::String SpringPlatformComponent::getRiderCategories(void) const
    {
        return this->riderCategories->getString();
    }

    void SpringPlatformComponent::setMinLaunchSpeed(Ogre::Real minLaunchSpeed)
    {
        if (minLaunchSpeed < 0.0f)
        {
            minLaunchSpeed = 0.0f;
        }
        this->minLaunchSpeed->setValue(minLaunchSpeed);
    }

    Ogre::Real SpringPlatformComponent::getMinLaunchSpeed(void) const
    {
        return this->minLaunchSpeed->getReal();
    }

    void SpringPlatformComponent::setLaunchSpeedPerMeter(Ogre::Real launchSpeedPerMeter)
    {
        if (launchSpeedPerMeter < 0.0f)
        {
            launchSpeedPerMeter = 0.0f;
        }
        this->launchSpeedPerMeter->setValue(launchSpeedPerMeter);
    }

    Ogre::Real SpringPlatformComponent::getLaunchSpeedPerMeter(void) const
    {
        return this->launchSpeedPerMeter->getReal();
    }

    void SpringPlatformComponent::setMaxLaunchSpeed(Ogre::Real maxLaunchSpeed)
    {
        if (maxLaunchSpeed < 0.0f)
        {
            maxLaunchSpeed = 0.0f;
        }
        this->maxLaunchSpeed->setValue(maxLaunchSpeed);
    }

    Ogre::Real SpringPlatformComponent::getMaxLaunchSpeed(void) const
    {
        return this->maxLaunchSpeed->getReal();
    }

    void SpringPlatformComponent::setMinDepth(Ogre::Real minDepth)
    {
        if (minDepth < 0.0f)
        {
            minDepth = 0.0f;
        }
        this->minDepth->setValue(minDepth);
    }

    Ogre::Real SpringPlatformComponent::getMinDepth(void) const
    {
        return this->minDepth->getReal();
    }

    Ogre::Real SpringPlatformComponent::getCompression(void) const
    {
        return this->compression;
    }

    // Lua registration part

    SpringPlatformComponent* getSpringPlatformComponent(GameObject* gameObject)
    {
        return makeStrongPtr<SpringPlatformComponent>(gameObject->getComponent<SpringPlatformComponent>()).get();
    }

    void setBaseId(SpringPlatformComponent* instance, const Ogre::String& baseId)
    {
        instance->setBaseId(Ogre::StringConverter::parseUnsignedLong(baseId));
    }

    Ogre::String getBaseId(SpringPlatformComponent* instance)
    {
        return Ogre::StringConverter::toString(instance->getBaseId());
    }

    void SpringPlatformComponent::createStaticApiForLua(lua_State* lua, luabind::class_<GameObject>& gameObjectClass, luabind::class_<GameObjectController>& gameObjectControllerClass)
    {
        module(lua)[class_<SpringPlatformComponent, GameObjectComponent>("SpringPlatformComponent")
                .def("setActivated", &SpringPlatformComponent::setActivated)
                .def("isActivated", &SpringPlatformComponent::isActivated)
                .def("setBaseId", &setBaseId)
                .def("getBaseId", &getBaseId)
                .def("setSpringStrength", &SpringPlatformComponent::setSpringStrength)
                .def("getSpringStrength", &SpringPlatformComponent::getSpringStrength)
                .def("setSpringDamping", &SpringPlatformComponent::setSpringDamping)
                .def("getSpringDamping", &SpringPlatformComponent::getSpringDamping)
                .def("setMaxCompression", &SpringPlatformComponent::setMaxCompression)
                .def("getMaxCompression", &SpringPlatformComponent::getMaxCompression)
                .def("setRiderCategories", &SpringPlatformComponent::setRiderCategories)
                .def("getRiderCategories", &SpringPlatformComponent::getRiderCategories)
                .def("setMinLaunchSpeed", &SpringPlatformComponent::setMinLaunchSpeed)
                .def("getMinLaunchSpeed", &SpringPlatformComponent::getMinLaunchSpeed)
                .def("setLaunchSpeedPerMeter", &SpringPlatformComponent::setLaunchSpeedPerMeter)
                .def("getLaunchSpeedPerMeter", &SpringPlatformComponent::getLaunchSpeedPerMeter)
                .def("setMaxLaunchSpeed", &SpringPlatformComponent::setMaxLaunchSpeed)
                .def("getMaxLaunchSpeed", &SpringPlatformComponent::getMaxLaunchSpeed)
                .def("setMinDepth", &SpringPlatformComponent::setMinDepth)
                .def("getMinDepth", &SpringPlatformComponent::getMinDepth)
                .def("getCompression", &SpringPlatformComponent::getCompression)];

        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "class inherits GameObjectComponent", SpringPlatformComponent::getStaticInfoText());
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setActivated(bool activated)", "Activates the spring. Deactivated, the upper lid stays where it is.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "bool isActivated()", "Gets whether the spring is activated.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setBaseId(string baseId)", "Sets the id of the base game object (the lower lid).");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "string getBaseId()", "Gets the id of the base game object (the lower lid).");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setSpringStrength(float springStrength)", "Sets the strength of the spring in N/m.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getSpringStrength()", "Gets the strength of the spring in N/m.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setSpringDamping(float springDamping)", "Sets the damping of the spring in Ns/m.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getSpringDamping()", "Gets the damping of the spring in Ns/m.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setMaxCompression(float maxCompression)", "Sets how far in meters the upper lid can be pressed down. Takes effect at the next connect.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getMaxCompression()", "Gets how far in meters the upper lid can be pressed down.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setRiderCategories(string riderCategories)", "Sets the categories, which press the spring down, e.g. 'Player+Enemy+Object'.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "string getRiderCategories()", "Gets the categories, which press the spring down.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setMinLaunchSpeed(float minLaunchSpeed)", "Sets the upward speed in m/s of a throw from the smallest press.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getMinLaunchSpeed()", "Gets the upward speed in m/s of a throw from the smallest press.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setLaunchSpeedPerMeter(float launchSpeedPerMeter)", "Sets how much faster in m/s the throw gets per meter of press.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getLaunchSpeedPerMeter()", "Gets how much faster in m/s the throw gets per meter of press.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setMaxLaunchSpeed(float maxLaunchSpeed)", "Sets the highest upward speed in m/s of a throw.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getMaxLaunchSpeed()", "Gets the highest upward speed in m/s of a throw.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "void setMinDepth(float minDepth)", "Sets how far in meters the spring must be pressed down at least, so that it throws.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getMinDepth()", "Gets how far in meters the spring must be pressed down at least, so that it throws.");
        LuaScriptApi::getInstance()->addClassToCollection("SpringPlatformComponent", "float getCompression()", "Gets how far in meters the upper lid is pressed down at the moment.");

        gameObjectClass.def("getSpringPlatformComponent", (SpringPlatformComponent * (*)(GameObject*)) & getSpringPlatformComponent);
        LuaScriptApi::getInstance()->addClassToCollection("GameObject", "SpringPlatformComponent getSpringPlatformComponent()", "Gets the component.");

        gameObjectControllerClass.def("castSpringPlatformComponent", &GameObjectController::cast<SpringPlatformComponent>);
        LuaScriptApi::getInstance()->addClassToCollection("GameObjectController", "SpringPlatformComponent castSpringPlatformComponent(SpringPlatformComponent other)", "Casts an incoming type from function for lua auto completion.");
    }

    bool SpringPlatformComponent::canStaticAddComponent(GameObject* gameObject)
    {
        // The upper lid must be kinematic, see the class description
        auto lidPhysicsCompPtr = NOWA::makeStrongPtr(gameObject->getComponent<PhysicsActiveKinematicComponent>());
        return nullptr != lidPhysicsCompPtr && gameObject->getComponentCount<SpringPlatformComponent>() < 1;
    }

}; // namespace end
